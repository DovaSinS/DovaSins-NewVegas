#include "NewVegasReadCommandlet.h"
#include "NewVegasReader.h"
#include "Engine/GameInstance.h"
#include "UObject/StrongObjectPtr.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/PackageName.h"
#include "Serialization/JsonSerializer.h"
#include "Dom/JsonObject.h"
#include "GameFiles.h"
#include "NewVegasBinary.h"
#if WITH_EDITOR
#include "Kismet2/KismetEditorUtilities.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "UObject/SavePackage.h"
#include "AssetRegistry/AssetRegistryModule.h"
#endif

namespace
{
bool MakeReaderBlueprint(uint32 Id,const FString& Signature,FString& Out,FString& Error)
{
#if WITH_EDITOR
    const FString Name=FString::Printf(TEXT("BP_NV_%s_%08X"),*Signature,Id);
    const FString PackageName=TEXT("/Game/NewVegas/Readers/")+Name;
    const FString ObjectPath=PackageName+TEXT(".")+Name;
    if (FPackageName::DoesPackageExist(PackageName) && LoadObject<UBlueprint>(nullptr,*ObjectPath)) { Out=ObjectPath; return true; }
    UPackage* Package=CreatePackage(*PackageName);
    UBlueprint* BP=FKismetEditorUtilities::CreateBlueprint(UNvFormReader::StaticClass(),Package,*Name,BPTYPE_Normal,UBlueprint::StaticClass(),UBlueprintGeneratedClass::StaticClass());
    if (!BP) { Error=TEXT("Could not create reader Blueprint"); return false; }
    FKismetEditorUtilities::CompileBlueprint(BP);
    if (BP->Status==BS_Error || !BP->GeneratedClass) { Error=TEXT("Reader Blueprint failed to compile"); return false; }
    CastChecked<UNvFormReader>(BP->GeneratedClass->GetDefaultObject())->FormId=Id;
    FAssetRegistryModule::AssetCreated(BP); Package->MarkPackageDirty();
    const FString File=FPackageName::LongPackageNameToFilename(PackageName,FPackageName::GetAssetPackageExtension());
    FSavePackageArgs Args; Args.TopLevelFlags=RF_Public|RF_Standalone; Args.SaveFlags=SAVE_NoError;
    if (!UPackage::SavePackage(Package,BP,*File,Args)) { Error=TEXT("Could not save reader Blueprint"); return false; }
    Out=ObjectPath; return true;
#else
    Error=TEXT("Blueprint creation needs an editor build"); return false;
#endif
}

// A real file-change check, isolated in this project's Saved folder.
bool CheckLocationRefresh(FString& Error)
{
    using namespace NvRead;
    const FString Root=FPaths::ProjectSavedDir()/TEXT("ReaderFixture"); IFileManager::Get().MakeDirectory(*Root,true);
    auto U32Out=[](TArray<uint8>& B,uint32 V) { B.Append(reinterpret_cast<uint8*>(&V),4); };
    auto Field=[](const ANSICHAR* Sig,const TArray<uint8>& Data)
    {
        TArray<uint8> B; B.Append(reinterpret_cast<const uint8*>(Sig),4); uint16 N=Data.Num();
        B.Append(reinterpret_cast<uint8*>(&N),2); B.Append(Data); return B;
    };
    auto String=[&](const ANSICHAR* Sig,const ANSICHAR* Text)
    { TArray<uint8> D; D.Append(reinterpret_cast<const uint8*>(Text),FCStringAnsi::Strlen(Text)+1); return Field(Sig,D); };
    auto Record=[&](const ANSICHAR* Sig,uint32 Id,const TArray<uint8>& Data)
    {
        TArray<uint8> B; B.Append(reinterpret_cast<const uint8*>(Sig),4); U32Out(B,Data.Num());
        U32Out(B,0); U32Out(B,Id); U32Out(B,0); U32Out(B,0); B.Append(Data); return B;
    };
    auto Group=[&](uint32 Label,uint32 Type,const TArray<uint8>& Data)
    {
        TArray<uint8> B; B.Append(reinterpret_cast<const uint8*>("GRUP"),4); U32Out(B,Data.Num()+24);
        U32Out(B,Label); U32Out(B,Type); U32Out(B,0); U32Out(B,0); B.Append(Data); return B;
    };
    auto Fixture=[&](float X)
    {
        TArray<uint8> RefData; uint32 Base=7; TArray<uint8> BaseBytes;
        BaseBytes.Append(reinterpret_cast<uint8*>(&Base),4); RefData.Append(Field("NAME",BaseBytes));
        float Transform[6]={X,20,30,0,0,0}; TArray<uint8> Position;
        Position.Append(reinterpret_cast<uint8*>(Transform),sizeof(Transform)); RefData.Append(Field("DATA",Position));
        const TArray<uint8> Ref=Record("REFR",3,RefData);
        TArray<uint8> CellData=String("EDID","NVFixtureCell"); int32 Grid[2]={-2,4}; TArray<uint8> GridBytes;
        GridBytes.Append(reinterpret_cast<uint8*>(Grid),sizeof(Grid)); CellData.Append(Field("XCLC",GridBytes));
        TArray<uint8> Children=Record("CELL",2,CellData); Children.Append(Group(2,6,Group(2,10,Ref)));
        TArray<uint8> B=Record("TES4",0,{}); B.Append(Record("WRLD",1,String("EDID","NVFixtureWorld")));
        B.Append(Group(1,1,Children)); return B;
    };
    const FString File=Root/TEXT("FalloutNV.esm");
    if (!FFileHelper::SaveArrayToFile(Fixture(10),*File)) { Error=TEXT("Could not create isolated reader fixture"); return false; }
    UNvGameReader* R=NewObject<UNvGameReader>(NewObject<UGameInstance>());
    if (!R->OpenGame(Root,{},Error)) return false;
    FNvLocation Before,After;
    if (!R->ReadLocation(3,Before,Error) || Before.GamePosition.X!=10 || Before.WorldEditorId!=TEXT("NVFixtureWorld") ||
        Before.CellEditorId!=TEXT("NVFixtureCell") || Before.ExteriorGrid!=FIntPoint(-2,4))
    { Error=TEXT("Initial New Vegas location mapping failed"); return false; }
    FFileHelper::SaveArrayToFile(Fixture(99),*File);
    IFileManager::Get().SetTimeStamp(*File,FDateTime::UtcNow()+FTimespan::FromSeconds(5));
    bool Changed=false;
    if (!R->RefreshIfChanged(Changed,Error) || !Changed || !R->ReadLocation(3,After,Error) || After.GamePosition.X!=99 || R->Generation!=2)
    { Error=TEXT("Live file change did not refresh the location"); return false; }
    TArray<uint8> Unsafe; FString Expected;
    if (R->ReadAsset(TEXT("../outside.txt"),Unsafe,Expected)) { Error=TEXT("Asset path traversal was accepted"); return false; }
    return true;
}
}

static bool UnprovenCheck(UNvGameReader&, const FString&, FString& Report)
{
    FNvUnproven::All().StableSort([](const FNvUnproven::FRow& A, const FNvUnproven::FRow& B) { return A.Area < B.Area; });
    // Unproven rows: "searched:" = no source after the full search list, "todo:" = found, not ported yet. Any other row is old style.
    static const int32 MaxOldRows = 59;   // old-style rows on 2026-11-15. Only goes down: fix a row, then lower this.
    int32 Searched = 0, Todo = 0, Old = 0;
    for (const FNvUnproven::FRow& R : FNvUnproven::All()) ++(R.Searched.StartsWith(TEXT("searched:")) ? Searched : R.Searched.StartsWith(TEXT("todo:")) ? Todo : Old);
    Report = FString::Printf(TEXT("UNPROVEN: %d rows = %d searched (no source) + %d todo (found, not ported) + %d old style (limit %d). Each is OFF or raw, never invented.\n"), FNvUnproven::All().Num(), Searched, Todo, Old, MaxOldRows);
    if (Old > MaxOldRows) Report += FString::Printf(TEXT("FAIL: %d old-style rows, limit %d. A new row starts with \"searched:\" or \"todo: 0xADDR Name\".\n"), Old, MaxOldRows);
    for (const FNvUnproven::FRow& R : FNvUnproven::All()) Report += FString::Printf(TEXT("[%s] %s\n    %s\n"), *R.Area, *R.What, *R.Searched);
    return Old <= MaxOldRows;
}
static FNvCheck GUnprovenCheck(TEXT("Unproven"), &UnprovenCheck);

UNewVegasReadCommandlet::UNewVegasReadCommandlet()
{
    IsClient=false; IsServer=false; IsEditor=true; LogToConsole=true;
}
int32 UNewVegasReadCommandlet::Main(const FString& Params)
{
    const double Start=FPlatformTime::Seconds(); FString Error;
    if (!CheckLocationRefresh(Error)) { UE_LOG(LogTemp,Error,TEXT("New Vegas fixture FAIL: %s"),*Error); return 1; }
    TStrongObjectPtr<UNvGameReader> ReaderObject(NewObject<UNvGameReader>(NewObject<UGameInstance>()));
    UNvGameReader* Reader=ReaderObject.Get();
    FString Data; FParse::Value(*Params,TEXT("Data="),Data);
    if (!(Data.IsEmpty()?Reader->OpenConfiguredGame(Error):Reader->OpenGame(Data,{},Error)))
    { UE_LOG(LogTemp,Error,TEXT("New Vegas open failed: %s"),*Error); return 1; }
    FString Check;
    if (FParse::Value(*Params,TEXT("Check="),Check))
    {
        const FNvCheck::FRun* Run=FNvCheck::All().Find(Check); FString Text;
        if (!Run) { UE_LOG(LogTemp,Error,TEXT("No New Vegas check named %s"),*Check); return 1; }
        const bool Ok=(*Run)(*Reader,Params,Text);
        FFileHelper::SaveStringToFile(Text,*(FPaths::ProjectSavedDir()/(TEXT("nv-check-")+Check+TEXT(".txt"))));
        UE_LOG(LogTemp,Display,TEXT("NEW VEGAS CHECK %s %s (%.1fs)"),*Check,Ok?TEXT("PASS"):TEXT("FAIL"),FPlatformTime::Seconds()-Start);
        return Ok?0:1;
    }
    const TMap<FString,int32> Counts=Reader->RecordCounts(); TSharedRef<FJsonObject> CountJson=MakeShared<FJsonObject>();
    int32 Total=0,Checked=0,ScriptBlocks=0,ScriptBytes=0,QuestText=0;
    TArray<TSharedPtr<FJsonValue>> Bps,Locations,Menus,Worlds,Unreadable;
    int32 BlueprintChecks=0;
    const TSet<FString> Deep={TEXT("QUST"),TEXT("DIAL"),TEXT("INFO"),TEXT("SCPT"),TEXT("PERK"),TEXT("SPEL"),TEXT("TERM"),TEXT("MESG")};
    const TSet<FString> BlueprintTypes={TEXT("QUST"),TEXT("SCPT"),TEXT("PERK"),TEXT("SPEL"),TEXT("WEAP"),TEXT("ARMO"),TEXT("NPC_"),TEXT("CELL"),TEXT("WRLD"),TEXT("DIAL")};
    TArray<FString> Sigs; Counts.GetKeys(Sigs); Sigs.Sort();
    for (const FString& Sig:Sigs)
    {
        const int32 Count=Counts[Sig]; Total+=Count; CountJson->SetNumberField(Sig,Count);
        const TArray<int64> Ids=Reader->ListRecords(Sig);
        const int32 Limit=(Deep.Contains(Sig) || FParse::Param(*Params,TEXT("AllRecords"))) ? Ids.Num():FMath::Min(8,Ids.Num());
        for (int32 I=0;I<Limit;++I)
        {
            FNvRecord R;
            if (!Reader->ReadRecord(Ids[I],R,Error))
            {
                TSharedRef<FJsonObject> Bad=MakeShared<FJsonObject>();
                Bad->SetStringField(TEXT("form_id"),FString::Printf(TEXT("%08X"),uint32(Ids[I])));
                Bad->SetStringField(TEXT("signature"),Sig); Bad->SetStringField(TEXT("error"),Error);
                Unreadable.Add(MakeShared<FJsonValueObject>(Bad));
                UE_LOG(LogTemp,Warning,TEXT("Unreadable source record %08X: %s"),uint32(Ids[I]),*Error); continue;
            }
            ++Checked; QuestText+=UNvGameReader::QuestEntries(R).Num();
            for (const FNvScript& S:Reader->ReadScripts(R)) { ++ScriptBlocks; ScriptBytes+=S.Bytecode.Num(); }
            if (I==0 && BlueprintTypes.Contains(Sig) && FParse::Param(*Params,TEXT("MakeBlueprints")))
            {
                FString Asset;
                if (!MakeReaderBlueprint(uint32(Ids[I]),Sig,Asset,Error)) { UE_LOG(LogTemp,Error,TEXT("Blueprint: %s"),*Error); return 1; }
                UBlueprint* BP=LoadObject<UBlueprint>(nullptr,*Asset);
                UNvFormReader* Bound=BP && BP->GeneratedClass ? NewObject<UNvFormReader>(GetTransientPackage(),BP->GeneratedClass):nullptr;
                FNvRecord BoundRecord;
                if (!Bound || Bound->FormId!=Ids[I] || !Bound->Read(Reader,BoundRecord,Error) || BoundRecord.FormId!=Ids[I])
                { UE_LOG(LogTemp,Error,TEXT("Saved Blueprint did not read its bound New Vegas form")); return 1; }
                ++BlueprintChecks;
                Bps.Add(MakeShared<FJsonValueString>(Asset));
            }
        }
        UE_LOG(LogTemp,Display,TEXT("New Vegas %s: %d records, %d payloads checked"),*Sig,Count,Limit);
    }
    for (int64 Id:Reader->ListRecords(TEXT("WRLD")))
    {
        FNvRecord R; if (!Reader->ReadRecord(Id,R,Error)) return 1;
        TSharedRef<FJsonObject> J=MakeShared<FJsonObject>();
        J->SetStringField(TEXT("form_id"),FString::Printf(TEXT("%08X"),uint32(Id)));
        J->SetStringField(TEXT("editor_id"),R.EditorId); J->SetStringField(TEXT("name"),R.Name);
        Worlds.Add(MakeShared<FJsonValueObject>(J));
    }
    bool GotInterior=false,GotExterior=false;
    FNvRecord ConfiguredWorld;
    if (!Reader->ReadConfiguredWorld(ConfiguredWorld,Error)) { UE_LOG(LogTemp,Error,TEXT("World selection: %s"),*Error); return 1; }
    const TArray<int64> WorldCells=Reader->ListWorldCells(ConfiguredWorld.FormId);
    int64 WorldReference=0;
    for (int64 CellId:WorldCells)
    {
        const TArray<int64> Refs=Reader->ListCellReferences(CellId);
        if (Refs.Num())
        {
            FNvLocation L;
            if (!Reader->ReadLocation(Refs[0],L,Error) || L.WorldId!=ConfiguredWorld.FormId || L.CellId!=CellId)
            { UE_LOG(LogTemp,Error,TEXT("Configured world/cell/reference hierarchy did not resolve")); return 1; }
            WorldReference=Refs[0]; break;
        }
    }
    if (!WorldCells.Num() || !WorldReference) { UE_LOG(LogTemp,Error,TEXT("Configured New Vegas world has no resolvable cells/references")); return 1; }
    for (int64 Id:Reader->ListRecords(TEXT("REFR")))
    {
        FNvLocation L; if (!Reader->ReadLocation(Id,L,Error)) return 1;
        if ((L.WorldId && GotExterior) || (!L.WorldId && GotInterior) || !L.HasPosition) continue;
        if (L.WorldId) GotExterior=true; else GotInterior=true;
        TSharedRef<FJsonObject> J=MakeShared<FJsonObject>();
        J->SetStringField(TEXT("reference"),FString::Printf(TEXT("%08X"),uint32(Id)));
        J->SetStringField(TEXT("cell"),L.CellEditorId); J->SetStringField(TEXT("world"),L.WorldEditorId);
        J->SetStringField(TEXT("cell_name"),L.CellName); J->SetStringField(TEXT("world_name"),L.WorldName);
        J->SetStringField(TEXT("game_position"),L.GamePosition.ToString()); Locations.Add(MakeShared<FJsonValueObject>(J));
        if (GotInterior && GotExterior) break;
    }
    for (const FString& Path:Reader->ListAssets(TEXT("menus/"))) if (Path.EndsWith(TEXT(".xml")))
    {
        FString Xml; TArray<FString> Includes;
        if (!Reader->ReadMenu(Path,Xml,Includes,Error)) { UE_LOG(LogTemp,Error,TEXT("Menu %s: %s"),*Path,*Error); return 1; }
        Menus.Add(MakeShared<FJsonValueString>(Path));
    }
    TSharedRef<FJsonObject> Report=MakeShared<FJsonObject>();
    Report->SetStringField(TEXT("data_directory"),Reader->DataRoot);
    TArray<TSharedPtr<FJsonValue>> Plugins; for (const FString& P:Reader->Plugins) Plugins.Add(MakeShared<FJsonValueString>(P));
    Report->SetArrayField(TEXT("plugins"),Plugins); Report->SetObjectField(TEXT("record_counts"),CountJson);
    Report->SetNumberField(TEXT("indexed_records"),Total); Report->SetNumberField(TEXT("checked_record_payloads"),Checked);
    Report->SetNumberField(TEXT("script_blocks_read"),ScriptBlocks); Report->SetNumberField(TEXT("script_bytecode_bytes_preserved"),ScriptBytes);
    Report->SetNumberField(TEXT("quest_entries_read"),QuestText); Report->SetArrayField(TEXT("location_samples"),Locations);
    Report->SetArrayField(TEXT("menu_xml_read"),Menus); Report->SetArrayField(TEXT("blueprint_reader_assets"),Bps);
    Report->SetArrayField(TEXT("worlds"),Worlds);
    Report->SetStringField(TEXT("configured_world"),ConfiguredWorld.EditorId);
    Report->SetStringField(TEXT("configured_world_name"),ConfiguredWorld.Name);
    Report->SetNumberField(TEXT("configured_world_cells"),WorldCells.Num());
    Report->SetStringField(TEXT("configured_world_reference_test"),FString::Printf(TEXT("%08X"),uint32(WorldReference)));
    Report->SetNumberField(TEXT("blueprint_bound_record_checks"),BlueprintChecks);
    Report->SetArrayField(TEXT("unreadable_records"),Unreadable);
    Report->SetBoolField(TEXT("live_location_refresh_fixture_passed"),true);
    Report->SetBoolField(TEXT("legacy_script_execution_implemented"),false);
    Report->SetBoolField(TEXT("xml_menu_rendering_implemented"),false);
    const bool Passed=Total>0 && Counts.Contains(TEXT("QUST")) && Counts.Contains(TEXT("SCPT")) && Menus.Num()>0 && GotInterior && GotExterior;
    Report->SetNumberField(TEXT("seconds"),FPlatformTime::Seconds()-Start);
    Report->SetStringField(TEXT("status"),!Passed?TEXT("failed"):(Unreadable.Num()?TEXT("completed_with_source_data_errors"):TEXT("passed")));
    FString Json; FJsonSerializer::Serialize(Report,TJsonWriterFactory<>::Create(&Json));
    FString Output=FPaths::ProjectSavedDir()/TEXT("NewVegasReaderReport.json"); FParse::Value(*Params,TEXT("Report="),Output);
    if (!FFileHelper::SaveStringToFile(Json,*Output)) { UE_LOG(LogTemp,Error,TEXT("Could not save reader report")); return 1; }
    UE_LOG(LogTemp,Display,TEXT("NEW VEGAS READER %s: %d forms indexed; %d payloads checked; %d unreadable; %d menu XMLs; %.1fs"),
        Passed?(Unreadable.Num()?TEXT("COMPLETED WITH SOURCE DATA ERRORS"):TEXT("PASS")):TEXT("FAIL"),Total,Checked,Unreadable.Num(),Menus.Num(),FPlatformTime::Seconds()-Start);
    return !Passed?1:(Unreadable.Num()?2:0);
}
