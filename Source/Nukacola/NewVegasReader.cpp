#include "NewVegasReader.h"
#include "GameFiles.h"
#include "NewVegasBinary.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/Compression.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Internationalization/Regex.h"

namespace NvRead
{
static bool Fields(const uint8* Data, int64 Size, TArray<FNvField>& Out, FString& Error)
{
    int64 P=0; uint32 Extended=0; bool HasExtended=false;
    while (P<Size)
    {
        if (Size-P<6) { Error=TEXT("Truncated subrecord header"); return false; }
        const FString Sig=Sig4(Data+P); int64 N=U16(Data+P+4); P+=6;
        if (HasExtended) { N=Extended; HasExtended=false; }
        if (N>Size-P) { Error=TEXT("Subrecord outside its record: ")+Sig; return false; }
        if (Sig==TEXT("XXXX"))
        {
            if (N!=4) { Error=TEXT("Invalid extended subrecord length"); return false; }
            Extended=U32(Data+P); HasExtended=true;
        }
        else { FNvField& F=Out.AddDefaulted_GetRef(); F.Signature=Sig; F.Bytes.Append(Data+P,int32(N)); }
        P+=N;
    }
    if (HasExtended) { Error=TEXT("Unconsumed extended subrecord length"); return false; }
    return true;
}
static bool Relative(FString& Path)
{
    Path.ReplaceInline(TEXT("\\"),TEXT("/"));
    if (Path.IsEmpty() || !FPaths::IsRelative(Path) || Path.Contains(TEXT(":"))) return false;
    TArray<FString> Bits; Path.ParseIntoArray(Bits,TEXT("/"));
    if (Bits.Contains(TEXT(".."))) return false;
    Path=FString::Join(Bits,TEXT("/")).ToLower();
    return true;
}
}

struct FNvStore
{
    struct FPlugin
    {
        FString Name,Path; TArray<FString> MasterNames; TArray<int32> Masters;
        TArray<uint8> Initial; FDateTime Time; int64 Size=0;
    };
    struct FEntry
    {
        FString Sig; int32 Plugin=0; int64 Offset=0; uint32 Size=0,Flags=0,World=0,Cell=0,Topic=0;
    };
    FString Root;
    TArray<FPlugin> Files;
    TMap<uint32,FEntry> Records;
    TArray<FEntry> NavInfos;
    TArray<TSharedPtr<FBsa>> Archives;
    TMap<FString,int32> Assets;
    TMap<FString,TPair<FDateTime,int64>> Watched;

    uint32 Global(int32 Plugin,uint32 Id) const
    {
        if (!Id || !Files.IsValidIndex(Plugin)) return 0;
        const FPlugin& P=Files[Plugin]; const uint32 Slot=Id>>24;
        const int32 Owner=Slot==uint32(P.Masters.Num()) ? Plugin :
            (P.Masters.IsValidIndex(Slot) ? P.Masters[Slot] : -1);
        return Owner<0 ? 0 : (uint32(Owner)<<24)|(Id&0xffffff);
    }
    void Watch(const FString& Path)
    {
        Watched.Add(Path, {IFileManager::Get().GetTimeStamp(*Path),IFileManager::Get().FileSize(*Path)});
    }
    bool Walk(const uint8* D,int64 N,int64 Offset,int32 Plugin,uint32 World,uint32 Cell,uint32 Topic,FString& Error,int32 Depth=0)
    {
        using namespace NvRead;
        if (Depth>32) { Error=TEXT("Plugin nesting exceeds 32 groups"); return false; }
        for (int64 P=0;P<N;)
        {
            if (N-P<24) { Error=TEXT("Truncated plugin record header"); return false; }
            const FString Sig=Sig4(D+P); const uint32 Size=U32(D+P+4);
            if (Sig==TEXT("GRUP"))
            {
                if (Size<24 || Size>N-P) { Error=TEXT("Invalid plugin group length"); return false; }
                const uint32 Type=U32(D+P+12),Label=Global(Plugin,U32(D+P+8));
                uint32 W=World,C=Cell,T=Topic;
                if (Type==1) { W=Label; C=0; T=0; }
                else if (Type==2) { W=0; C=0; }
                else if (Type==6 || Type==8 || Type==9 || Type==10) C=Label;
                else if (Type==7) T=Label;
                if (!Walk(D+P+24,Size-24,Offset+P+24,Plugin,W,C,T,Error,Depth+1)) return false;
                P+=Size;
            }
            else
            {
                if (Size>N-P-24) { Error=TEXT("Record extends outside plugin group"); return false; }
                const uint32 Id=Global(Plugin,U32(D+P+12));
                if (Id) Records.Add(Id,{Sig,Plugin,Offset+P+24,Size,U32(D+P+8),World,Sig==TEXT("CELL")?Id:Cell,Topic});
                if (Id && Sig==TEXT("NAVI")) NavInfos.Add({Sig,Plugin,Offset+P+24,Size,U32(D+P+8),World,Cell,Topic});   // every plugin's own NAVI: the game merges them (NavMeshInfoMap::LoadNavMeshInfoMap, once per file)
                P+=24+Size;
            }
        }
        return true;
    }
    bool Load(const FString& Directory,const TArray<FString>& Order,FString& Error)
    {
        using namespace NvRead;
        Root=FPaths::ConvertRelativePathToFull(Directory); FPaths::NormalizeDirectoryName(Root);
        if (!FPaths::FileExists(Root/TEXT("FalloutNV.esm"))) { Error=TEXT("Data folder has no FalloutNV.esm: ")+Root; return false; }
        TArray<FString> Names=Order;
        if (!Names.Num())
        {
            IFileManager::Get().FindFiles(Names,*(Root/TEXT("*.esm")),true,false);
            TArray<FString> Esp; IFileManager::Get().FindFiles(Esp,*(Root/TEXT("*.esp")),true,false);
            Names.Append(Esp); Names.Sort();
        }
        if (!Names.ContainsByPredicate([](const FString& N){return N.Equals(TEXT("FalloutNV.esm"),ESearchCase::IgnoreCase);})) Names.Insert(TEXT("FalloutNV.esm"),0);
        if (Names.Num()>255) { Error=TEXT("Too many regular plugins"); return false; }
        TArray<FPlugin> Pending; TMap<FString,int32> ByName;
        for (FString Name:Names)
        {
            Name.TrimStartAndEndInline(); Name.RemoveFromStart(TEXT("*"));
            if (Name.IsEmpty() || Name!=FPaths::GetCleanFilename(Name)) { Error=TEXT("Invalid plugin name"); return false; }
            if (ByName.Contains(Name.ToLower())) { Error=TEXT("Duplicate plugin: ")+Name; return false; }
            FPlugin P; P.Name=Name; P.Path=Root/Name;
            if (!FFileHelper::LoadFileToArray(P.Initial,*P.Path) || P.Initial.Num()<24 || Sig4(P.Initial.GetData())!=TEXT("TES4"))
            { Error=TEXT("Cannot read plugin: ")+P.Path; return false; }
            const uint32 Head=U32(P.Initial.GetData()+4);
            if (Head>uint32(P.Initial.Num()-24)) { Error=TEXT("Invalid plugin TES4 header length"); return false; }
            TArray<FNvField> H;
            if (!NvRead::Fields(P.Initial.GetData()+24,Head,H,Error)) return false;
            for (const FNvField& F:H) if (F.Signature==TEXT("MAST")) P.MasterNames.Add(Cp1252(F.Bytes.GetData(),F.Bytes.Num()));
            ByName.Add(Name.ToLower(),Pending.Num()); Pending.Add(MoveTemp(P));
        }
        TArray<uint8> State; State.SetNumZeroed(Pending.Num());
        TFunction<bool(int32)> Visit=[&](int32 I)
        {
            if (State[I]==2) return true;
            if (State[I]==1) { Error=TEXT("Cyclic plugin master dependency"); return false; }
            State[I]=1;
            for (const FString& M:Pending[I].MasterNames)
            {
                const int32* J=ByName.Find(M.ToLower());
                if (!J) { Error=Pending[I].Name+TEXT(" needs missing master ")+M; return false; }
                if (!Visit(*J)) return false;
            }
            State[I]=2; Files.Add(MoveTemp(Pending[I])); return true;
        };
        for (int32 I=0;I<Pending.Num();++I) if (!Visit(I)) return false;
        ByName.Reset(); for (int32 I=0;I<Files.Num();++I) ByName.Add(Files[I].Name.ToLower(),I);
        for (FPlugin& P:Files) for (const FString& M:P.MasterNames) P.Masters.Add(ByName.FindChecked(M.ToLower()));
        for (int32 I=0;I<Files.Num();++I)
        {
            FPlugin& P=Files[I]; const int64 Head=24+U32(P.Initial.GetData()+4);
            if (!Walk(P.Initial.GetData()+Head,P.Initial.Num()-Head,Head,I,0,0,0,Error)) { Error=P.Name+TEXT(": ")+Error; return false; }
            P.Initial.Empty(); Watch(P.Path);
        }
        TArray<FString> All,ArchiveOrder; IFileManager::Get().FindFiles(All,*(Root/TEXT("*.bsa")),true,false); All.Sort();
        auto AddArchive=[&](const FString& N)
        {
            if (const FString* Actual=All.FindByPredicate([&](const FString& X){return X.Equals(N,ESearchCase::IgnoreCase);}))
            { ArchiveOrder.Remove(*Actual); ArchiveOrder.Add(*Actual); }
        };
        ArchiveOrder=All;
        FConfigFile Ini; Ini.Read(*(FPaths::GetPath(Root)/TEXT("Fallout_default.ini")));
        FString BaseArchives; Ini.GetString(TEXT("Archive"),TEXT("sArchiveList"),BaseArchives);
        TArray<FString> BaseNames; BaseArchives.ParseIntoArray(BaseNames,TEXT(","));
        for (FString N:BaseNames) { N.TrimStartAndEndInline(); AddArchive(N); }
        for (const FPlugin& P:Files) for (const FString& N:All)
            if (N.StartsWith(FPaths::GetBaseFilename(P.Name)+TEXT(" -"),ESearchCase::IgnoreCase)) AddArchive(N);
        for (const FString& Name:ArchiveOrder)
        {
            TSharedPtr<FBsa> A=MakeShared<FBsa>();
            if (!A->Open(Root/Name)) { Error=TEXT("Cannot open BSA: ")+Name; return false; }
            for (FString Path:A->Names) { Path.ReplaceInline(TEXT("\\"),TEXT("/")); Assets.Add(Path,Archives.Num()); }
            Archives.Add(A); Watch(Root/Name);
        }
        Watch(FPaths::GetPath(Root)/TEXT("Fallout_default.ini"));
        return true;
    }
};

void UNvGameReader::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection); FString Error;
    if (!OpenConfiguredGame(Error)) UE_LOG(LogTemp,Warning,TEXT("New Vegas reader: %s"),*Error);
    TickHandle=FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateWeakLambda(this,[this](float)
    {
        bool Changed=false; FString E; RefreshIfChanged(Changed,E);
        if (Changed && TrackedId) { FNvLocation L; if (ReadLocation(TrackedId,L,E)) OnLocationChanged.Broadcast(L); }
        return true;
    }),1.0f);
}
void UNvGameReader::Deinitialize()
{
    FTSTicker::GetCoreTicker().RemoveTicker(TickHandle); Store.Reset(); Super::Deinitialize();
}
bool UNvGameReader::OpenConfiguredGame(FString& Error)
{
    FString Data=FPlatformMisc::GetEnvironmentVariable(TEXT("NV_GAME_DATA"));
    if (Data.IsEmpty()) GConfig->GetString(TEXT("NewVegas"),TEXT("DataDirectory"),Data,GGameIni);
    TArray<FString> Order; GConfig->GetArray(TEXT("NewVegas"),TEXT("Plugins"),Order,GGameIni);
    return OpenGame(Data,Order,Error);
}
bool UNvGameReader::OpenGame(const FString& Directory,const TArray<FString>& Order,FString& Error)
{
    Error.Empty(); TSharedPtr<FNvStore> Next=MakeShared<FNvStore>();
    if (!Next->Load(Directory,Order,Error)) { LastError=Error; return false; }
    Store=Next; DataRoot=Next->Root; RequestedOrder=Order; Plugins.Reset();
    for (const auto& P:Next->Files) Plugins.Add(P.Name);
    LastError.Empty(); ++Generation; OnReloaded.Broadcast(Generation); return true;
}
bool UNvGameReader::RefreshIfChanged(bool& Changed,FString& Error)
{
    Changed=false; Error.Empty(); if (!Store) { Error=TEXT("Game is not open"); return false; }
    for (const auto& W:Store->Watched)
        if (IFileManager::Get().GetTimeStamp(*W.Key)!=W.Value.Key || IFileManager::Get().FileSize(*W.Key)!=W.Value.Value)
        { Changed=OpenGame(DataRoot,RequestedOrder,Error); return Changed; }
    return true;
}
TArray<int64> UNvGameReader::ListRecords(const FString& Signature) const
{
    TArray<int64> Out; if (Store) for (const auto& P:Store->Records)
        if ((Signature.IsEmpty() || P.Value.Sig.Equals(Signature,ESearchCase::IgnoreCase)) && !(P.Value.Flags&0x20)) Out.Add(P.Key);
    Out.Sort(); return Out;
}
TMap<FString,int32> UNvGameReader::RecordCounts() const
{
    TMap<FString,int32> Out; if (Store) for (const auto& P:Store->Records) if (!(P.Value.Flags&0x20)) ++Out.FindOrAdd(P.Value.Sig); return Out;
}
bool UNvGameReader::ReadRecord(int64 FormId,FNvRecord& R,FString& Error) const
{
    using namespace NvRead;
    R=FNvRecord(); Error.Empty();
    const FNvStore::FEntry* E=Store && FormId>0 && FormId<=MAX_uint32 ? Store->Records.Find(uint32(FormId)):nullptr;
    if (!E) { Error=TEXT("Form not found"); return false; }
    return ReadEntry(E,FormId,R,Error);
}
TArray<FNvRecord> UNvGameReader::ReadNavInfos() const
{
    TArray<FNvRecord> Out; if (!Store) return Out;
    for (const FNvStore::FEntry& E:Store->NavInfos) { FNvRecord R; FString Error; if (ReadEntry(&E,0x00014B92,R,Error)) Out.Add(MoveTemp(R)); }
    return Out;
}
bool UNvGameReader::ReadEntry(const void* Entry,int64 FormId,FNvRecord& R,FString& Error) const
{
    using namespace NvRead;
    const FNvStore::FEntry* E=static_cast<const FNvStore::FEntry*>(Entry);
    const auto& P=Store->Files[E->Plugin];
    TUniquePtr<IFileHandle> H(FPlatformFileManager::Get().GetPlatformFile().OpenRead(*P.Path));
    TArray<uint8> Bytes; Bytes.SetNumUninitialized(E->Size);
    if (!H || !H->Seek(E->Offset) || !H->Read(Bytes.GetData(),Bytes.Num())) { Error=TEXT("Record read failed: ")+P.Name; return false; }
    if (E->Flags&0x40000)
    {
        if (Bytes.Num()<4 || U32(Bytes.GetData())>128*1024*1024) { Error=TEXT("Invalid compressed record size"); return false; }
        TArray<uint8> Plain; Plain.SetNumUninitialized(U32(Bytes.GetData()));
        if (!FCompression::UncompressMemory(NAME_Zlib,Plain.GetData(),Plain.Num(),Bytes.GetData()+4,Bytes.Num()-4))
        { Error=FString::Printf(TEXT("%s %s %08X: compressed payload failed integrity validation"),*P.Name,*E->Sig,uint32(FormId)); return false; }
        Bytes=MoveTemp(Plain);
    }
    R.FormId=FormId; R.Signature=E->Sig; R.Plugin=P.Name; R.Flags=E->Flags;
    R.WorldId=E->World; R.CellId=E->Cell; R.TopicId=E->Topic;
    if (!NvRead::Fields(Bytes.GetData(),Bytes.Num(),R.Fields,Error)) return false;
    R.EditorId=TextField(R,TEXT("EDID")); R.Name=TextField(R,TEXT("FULL")); return true;
}
FString UNvGameReader::TextField(const FNvRecord& R,const FString& Signature,int32 Occurrence)
{
    if (Occurrence<0) return FString();
    for (const FNvField& F:R.Fields) if (F.Signature==Signature && Occurrence--==0)
        return NvRead::Cp1252(F.Bytes.GetData(),F.Bytes.Num());
    return FString();
}
int64 UNvGameReader::ResolveReference(const FNvRecord& R,int64 Raw) const
{
    if (!Store || Raw<0 || Raw>MAX_uint32) return 0;
    const auto* E=Store->Records.Find(uint32(R.FormId));
    if (!E) return 0;
    int32 Plugin=E->Plugin;
    // A record read from a plugin that is not the winning one (ReadNavInfos): its ids are relative to the plugin it came from.
    if (Store->Files[Plugin].Name!=R.Plugin) Plugin=Store->Files.IndexOfByPredicate([&](const FNvStore::FPlugin& P){return P.Name==R.Plugin;});
    return Plugin>=0 ? Store->Global(Plugin,uint32(Raw)):0;
}
TArray<FNvQuestEntry> UNvGameReader::QuestEntries(const FNvRecord& R)
{
    using namespace NvRead;
    TArray<FNvQuestEntry> Out; if (R.Signature!=TEXT("QUST")) return Out;
    int32 Stage=-1,Objective=-1;
    for (const FNvField& F:R.Fields)
    {
        if (F.Signature==TEXT("INDX") && F.Bytes.Num()>=2) { Stage=int16(U16(F.Bytes.GetData())); Objective=-1; Out.Add({Stage,TEXT(""),false}); }
        else if (F.Signature==TEXT("QOBJ") && F.Bytes.Num()>=4) { Objective=int32(U32(F.Bytes.GetData())); Stage=-1; Out.Add({Objective,TEXT(""),true}); }
        else if (F.Signature==TEXT("CNAM") && Stage>=0) Out.Add({Stage,Cp1252(F.Bytes.GetData(),F.Bytes.Num()),false});
        else if (F.Signature==TEXT("NNAM") && Objective>=0) Out.Add({Objective,Cp1252(F.Bytes.GetData(),F.Bytes.Num()),true});
    }
    return Out;
}
TArray<FNvScript> UNvGameReader::ReadScripts(const FNvRecord& R) const
{
    using namespace NvRead;
    TArray<FNvScript> Out; FNvScript* Current=nullptr; int32 Stage=-1,Objective=-1;
    for (const FNvField& F:R.Fields)
    {
        if (F.Signature==TEXT("INDX") && F.Bytes.Num()>=2) { Stage=int16(U16(F.Bytes.GetData())); Objective=-1; }
        else if (F.Signature==TEXT("QOBJ") && F.Bytes.Num()>=4) { Objective=int32(U32(F.Bytes.GetData())); Stage=-1; }
        else if (F.Signature==TEXT("SCHR"))
        {
            Current=&Out.AddDefaulted_GetRef(); Current->Stage=Stage; Current->Objective=Objective;
            if (F.Bytes.Num()>=20) Current->Type=U16(F.Bytes.GetData()+16);
        }
        else if (F.Signature==TEXT("SCDA") || F.Signature==TEXT("SCTX") || F.Signature==TEXT("SCRO"))
        {
            if (!Current) { Current=&Out.AddDefaulted_GetRef(); Current->Stage=Stage; Current->Objective=Objective; }
            if (F.Signature==TEXT("SCTX")) Current->Source=Cp1252(F.Bytes.GetData(),F.Bytes.Num());
            else if (F.Signature==TEXT("SCDA")) Current->Bytecode=F.Bytes;
            else if (F.Bytes.Num()>=4) Current->References.Add(ResolveReference(R,U32(F.Bytes.GetData())));
        }
    }
    return Out;
}
bool UNvGameReader::ReadLocation(int64 Id,FNvLocation& L,FString& Error) const
{
    using namespace NvRead;
    L=FNvLocation(); FNvRecord R; if (!ReadRecord(Id,R,Error)) return false;
    const bool IsRef=R.Signature==TEXT("REFR") || R.Signature==TEXT("ACHR") || R.Signature==TEXT("ACRE") ||
        R.Signature==TEXT("PGRE") || R.Signature==TEXT("PMIS") || R.Signature==TEXT("PBEA") || R.Signature==TEXT("PFLA");
    if (!IsRef && R.Signature!=TEXT("CELL") && R.Signature!=TEXT("WRLD")) { Error=TEXT("Form is not a location or placed reference"); return false; }
    L.ReferenceId=IsRef?Id:0; L.CellId=R.CellId; L.WorldId=R.Signature==TEXT("WRLD")?Id:R.WorldId;
    if (IsRef) for (const FNvField& F:R.Fields)
    {
        if (F.Signature==TEXT("NAME") && F.Bytes.Num()>=4) L.BaseId=ResolveReference(R,U32(F.Bytes.GetData()));
        if (F.Signature==TEXT("DATA") && F.Bytes.Num()>=24)
        {
            L.GamePosition=FVector(F32(F.Bytes.GetData()),F32(F.Bytes.GetData()+4),F32(F.Bytes.GetData()+8));
            L.RotationRadians=FVector(F32(F.Bytes.GetData()+12),F32(F.Bytes.GetData()+16),F32(F.Bytes.GetData()+20)); L.HasPosition=true;
        }
    }
    FNvRecord Cell,World; FString Ignore;
    if (L.CellId && ReadRecord(L.CellId,Cell,Ignore))
    {
        L.CellEditorId=Cell.EditorId; L.CellName=Cell.Name;
        for (const FNvField& F:Cell.Fields) if (F.Signature==TEXT("XCLC") && F.Bytes.Num()>=8)
        { L.ExteriorGrid=FIntPoint(int32(U32(F.Bytes.GetData())),int32(U32(F.Bytes.GetData()+4))); L.HasExteriorGrid=true; }
    }
    if (L.WorldId && ReadRecord(L.WorldId,World,Ignore)) { L.WorldEditorId=World.EditorId; L.WorldName=World.Name; }
    return true;
}
void UNvGameReader::TrackReference(int64 Id)
{
    TrackedId=Id; FNvLocation L; FString E; if (ReadLocation(Id,L,E)) OnLocationChanged.Broadcast(L);
}
bool UNvGameReader::ReadConfiguredWorld(FNvRecord& World,FString& Error) const
{
    FString Wanted; GConfig->GetString(TEXT("NewVegas"),TEXT("WorldEditorId"),Wanted,GGameIni);
    World=FNvRecord();
    if (Wanted.IsEmpty()) { Error=TEXT("NewVegas WorldEditorId is not configured"); return false; }
    for (int64 Id:ListRecords(TEXT("WRLD")))
    {
        FNvRecord R; if (!ReadRecord(Id,R,Error)) return false;
        if (R.EditorId.Equals(Wanted,ESearchCase::IgnoreCase)) { World=MoveTemp(R); return true; }
    }
    Error=TEXT("Configured world was not found: ")+Wanted; return false;
}
TArray<int64> UNvGameReader::ListWorldCells(int64 WorldId) const
{
    TArray<int64> Out; if (Store) for (const auto& E:Store->Records)
        if (E.Value.Sig==TEXT("CELL") && E.Value.World==WorldId && !(E.Value.Flags&0x20)) Out.Add(E.Key);
    Out.Sort(); return Out;
}
TArray<int64> UNvGameReader::ListCellReferences(int64 CellId) const
{
    TArray<int64> Out; if (Store) for (const auto& E:Store->Records)
        if (E.Value.Cell==CellId && E.Key!=CellId && !(E.Value.Flags&0x20) &&
            (E.Value.Sig==TEXT("REFR") || E.Value.Sig==TEXT("ACHR") || E.Value.Sig==TEXT("ACRE") ||
             E.Value.Sig==TEXT("PGRE") || E.Value.Sig==TEXT("PMIS") || E.Value.Sig==TEXT("PBEA") || E.Value.Sig==TEXT("PFLA"))) Out.Add(E.Key);
    Out.Sort(); return Out;
}
bool UNvGameReader::ReadAsset(const FString& RelativePath,TArray<uint8>& Bytes,FString& Error) const
{
    Bytes.Reset(); Error.Empty(); FString Path=RelativePath;
    if (!Store || !NvRead::Relative(Path)) { Error=TEXT("Invalid game-relative asset path"); return false; }
    if (FPaths::FileExists(Store->Root/Path))
    {
        if (FFileHelper::LoadFileToArray(Bytes,*(Store->Root/Path))) return true;
        Error=TEXT("Could not read loose asset: ")+Path; return false;
    }
    const int32* I=Store->Assets.Find(Path);
    FString ArchivePath=Path.Replace(TEXT("/"),TEXT("\\"));
    if (I && Store->Archives[*I]->Read(ArchivePath,Bytes)) return true;
    Error=TEXT("Asset not found: ")+Path; return false;
}
TArray<FString> UNvGameReader::ListAssets(const FString& Prefix) const
{
    TSet<FString> Found; if (!Store) return {};
    const FString Start=Prefix.Replace(TEXT("\\"),TEXT("/")).ToLower();
    for (const auto& A:Store->Assets) if (A.Key.StartsWith(Start)) Found.Add(A.Key);
    TArray<FString> Loose; IFileManager::Get().FindFilesRecursive(Loose,*Store->Root,TEXT("*"),true,false);
    for (FString Path:Loose)
    { FPaths::NormalizeFilename(Path); if (FPaths::MakePathRelativeTo(Path,*(Store->Root+TEXT("/")))) { Path=Path.ToLower(); if (Path.StartsWith(Start) && Path.Contains(TEXT("/"))) Found.Add(Path); } }
    TArray<FString> Out=Found.Array(); Out.Sort(); return Out;
}
bool UNvGameReader::ReadMenu(const FString& Path,FString& Xml,TArray<FString>& Includes,FString& Error) const
{
    if (!Path.EndsWith(TEXT(".xml"),ESearchCase::IgnoreCase)) { Error=TEXT("Menu reader requires an XML asset"); return false; }
    TArray<uint8> Bytes; Xml.Empty(); Includes.Reset(); if (!ReadAsset(Path,Bytes,Error)) return false;
    Xml=NvRead::Cp1252(Bytes.GetData(),Bytes.Num());
    FRegexMatcher M(FRegexPattern(TEXT("<include\\s+src\\s*=\\s*[\"']([^\"']+)[\"']")),Xml);
    while (M.FindNext()) Includes.Add(M.GetCaptureGroup(1));
    return true;
}
bool UNvFormReader::Read(UNvGameReader* Reader,FNvRecord& R,FString& Error) const
{
    if (!Reader) { Error=TEXT("New Vegas reader is not available"); return false; }
    return Reader->ReadRecord(FormId,R,Error);
}
