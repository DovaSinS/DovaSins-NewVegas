// NvDialogue.cpp: the game's dialogue logic on top of the live state (UNvGame).
// Every function ported from the decompile carries its address; where the decompile has no readable body the comment says where the rule came from.
#include "NvDialogue.h"
#include "NvPackages.h"
#include "NvRules.h"
#include "NvMenu.h"
#include "Algo/StableSort.h"
#include "NvSound.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "GenericPlatform/GenericPlatformFile.h"
#include "Misc/Compression.h"
#include "Engine/GameInstance.h"
#include "UObject/StrongObjectPtr.h"

using namespace NvForms;

// ================================================================================================================================
// Data index
// ================================================================================================================================
namespace NvDlg
{
static FString Low(const FString& S) { return S.ToLower(); }

FString FData::EdidOf(int64 Id)
{
    if (const FString* P = EdidCache.Find(Id)) return *P;
    FNvRecord R; FString E;
    const FString V = (Id > 0 && Reader.ReadRecord(Id, R, E)) ? R.EditorId : FString();
    EdidCache.Add(Id, V);
    return V;
}

const FQuestData& FData::Quest(int64 Id)
{
    FQuestData& Q = Quests.FindOrAdd(Id);
    if (Q.bLoaded) return Q;
    Q.bLoaded = true;
    FNvRecord R; FString E; FQuest QQ;
    if (Id > 0 && Reader.ReadRecord(Id, R, E) && R.Signature == TEXT("QUST") && NvReadQuest(Reader, R, QQ, E))
    {
        Q.bFound = true; Q.Priority = QQ.Priority;
        for (const FNvField& F : QQ.Conditions)
        {
            if (F.Signature != TEXT("CTDA")) continue;
            FNvCondition C; FString Err;
            if (NvDecodeCtda(Reader, R, F.Bytes, C, Err)) Q.Cond.Add(C); else ++Q.UnreadableCond;
        }
    }
    return Q;
}

const TArray<TSharedPtr<NvScr::FProgram>>& FData::Scripts(FInfoData& D)
{
    if (D.bScriptsLoaded) return D.Scripts;
    D.bScriptsLoaded = true;
    FNvRecord R; FString E;
    if (Reader.ReadRecord(D.Id, R, E)) D.Scripts = NvScr::ProgramsFromRecord(Reader, R);
    return D.Scripts;
}

/// ---- the order of the INFOs of one topic + quest: the plugin load replayed through the game's own insertion rules.
// The game builds each quest's INFO array while it loads the plugins in order: TESTopic::Load (0x00618aa0) adds the DIAL record's QSTI quests with
// GetOrCreateQuestInfo (0x006195d0, new quests go to the END of the topic's quest list), then every INFO record of the topic calls
// TESTopicInfo::LoadForm (0x0061dbd0) -> TopicMethods::AddTopicInfo (0x00619820) with its PNAM (0xFFFFFFFF when it has none). The reader keeps one
// record per form id and no file order, so the plugin files are read here (DIAL group only, in the reader's plugin order) and AddTopicInfo is replayed.
namespace
{
constexpr int32 NoIndex = 0xFFFF;                       // kInvalidTopicInfoIndex: the INFO is in no array yet
struct FReplayTopic { TArray<int64> QuestOrder; TMap<int64, TArray<int64>> Arrays; };   // quest -> INFO ids in array order
uint32 Rd32(const uint8* P) { return uint32(P[0]) | uint32(P[1]) << 8 | uint32(P[2]) << 16 | uint32(P[3]) << 24; }

// TopicMethods::AddTopicInfo 0x00619820 (the array is compacted and re-indexed at the end, as in the game). PrevKind: 0 = PNAM absent (0xFFFFFFFF), 1 = PNAM 0, 2 = PNAM id.
void AddTopicInfo(FReplayTopic& T, TMap<int64, int32>& Index, int64 Quest, int64 Info, int32 PrevKind, int64 Prev, int32& Warnings)
{
    if (!Quest || !Info) return;
    if (!T.QuestOrder.Contains(Quest)) T.QuestOrder.Add(Quest);                       // GetOrCreateQuestInfo: AddTail
    TArray<int64>& Arr = T.Arrays.FindOrAdd(Quest);
    if (PrevKind == 1) Arr.Insert(Info, 0);                                            // previousInfoID == 0: InsertInfoAt(0)
    else if (PrevKind == 0)
    {
        if (!Index.Contains(Info) || Index[Info] == NoIndex)                           // new INFO without PNAM: after the last used slot
        {
            int32 Last = Arr.Num() - 1; while (Last > 0 && !Arr[Last]) --Last; ++Last;
            if (Last >= Arr.Num()) Arr.SetNumZeroed(Last + 1);
            Arr[Last] = Info;
        }
    }
    else
    {
        if (const int32* Old = Index.Find(Info)) if (*Old != NoIndex && Arr.IsValidIndex(*Old)) Arr[*Old] = 0;   // SetAt(oldIndex, null)
        bool bFound = false;                                                           // FindTopicInfoByFormID(prev, reverse = true): every quest of the topic
        for (int64 Q : T.QuestOrder) { const TArray<int64>& A = T.Arrays.FindChecked(Q); for (int32 I = A.Num() - 1; I >= 0; --I) if (A[I] == Prev) { bFound = true; break; } if (bFound) break; }
        int32 At = 0;
        if (bFound)
        {
            const int32* PlugIdx = Index.Find(Prev);
            if (PlugIdx && *PlugIdx != NoIndex) At = *PlugIdx + 1;
            else { At = Arr.Num(); for (int32 I = 0; I < Arr.Num(); ++I) if (Arr[I] == Prev) { At = I + 1; break; } }
        }
        else ++Warnings;                                                               // "QUESTS: Could not find previous info ..." then InsertInfoAt(0)
        Arr.Insert(Info, FMath::Clamp(At, 0, Arr.Num()));
    }
    Arr.RemoveAll([](int64 V) { return V == 0; });                                     // Compact()
    for (int32 I = 0; I < Arr.Num(); ++I) Index.Add(Arr[I], I);                        // TopicInfoArray_SetTopicIndices 0x00619fe0
}

// The subrecords of a record body.
void ForSubrecords(const uint8* B, int64 N, TFunctionRef<void(const char*, const uint8*, int32)> Fn)
{
    for (int64 P = 0; P + 6 <= N;)
    {
        const int32 Sz = B[P + 4] | (B[P + 5] << 8);
        if (P + 6 + Sz > N) break;
        const char Sig[5] = { char(B[P]), char(B[P + 1]), char(B[P + 2]), char(B[P + 3]), 0 };
        Fn(Sig, B + P + 6, Sz); P += 6 + Sz;
    }
}

bool ReplayLoad(UNvGameReader& Reader, TMap<int64, FReplayTopic>& Topics, int32& Warnings, FString& Error)
{
    TMap<int64, int32> Index;
    for (int32 PlugIdx = 0; PlugIdx < Reader.Plugins.Num(); ++PlugIdx)
    {
        TUniquePtr<IFileHandle> H(FPlatformFileManager::Get().GetPlatformFile().OpenRead(*(Reader.DataRoot / Reader.Plugins[PlugIdx])));
        if (!H) { Error = TEXT("cannot open ") + Reader.Plugins[PlugIdx]; return false; }
        const int64 FileSize = H->Size(); uint8 Hd[24];
        if (!H->Read(Hd, 24)) { Error = TEXT("short plugin ") + Reader.Plugins[PlugIdx]; return false; }
        const uint32 HeadSize = Rd32(Hd + 4); TArray<uint8> Head; Head.SetNumUninitialized(HeadSize);
        if (!H->Read(Head.GetData(), HeadSize)) { Error = TEXT("short plugin header ") + Reader.Plugins[PlugIdx]; return false; }
        TArray<int32> Masters;                                                          // the plugin's masters as reader plugin indexes (MAST order)
        ForSubrecords(Head.GetData(), Head.Num(), [&](const char* S, const uint8* D, int32 N)
        {
            if (FCStringAnsi::Strcmp(S, "MAST")) return;
            const FString M = FString(ANSI_TO_TCHAR(reinterpret_cast<const char*>(D)));
            int32 Found = INDEX_NONE; for (int32 K = 0; K < Reader.Plugins.Num(); ++K) if (Reader.Plugins[K].Equals(M, ESearchCase::IgnoreCase)) { Found = K; break; }
            Masters.Add(Found);
        });
        auto Global = [&](uint32 Raw) -> int64                                          // the reader's file-relative id rule
        {
            if (!Raw) return 0;
            const uint32 Slot = Raw >> 24;
            const int32 Owner = Slot == uint32(Masters.Num()) ? PlugIdx : (Masters.IsValidIndex(int32(Slot)) ? Masters[Slot] : INDEX_NONE);
            return Owner < 0 ? -1 : (int64(Owner) << 24) | int64(Raw & 0xFFFFFF);
        };
        for (int64 P = 24 + HeadSize; P + 24 <= FileSize;)
        {
            H->Seek(P); if (!H->Read(Hd, 24)) break;
            const uint32 Sz = Rd32(Hd + 4);
            if (FMemory::Memcmp(Hd, "GRUP", 4)) { P += 24 + int64(Sz); continue; }
            if (!FMemory::Memcmp(Hd + 8, "DIAL", 4) && Sz > 24)
            {
                TArray<uint8> G; G.SetNumUninitialized(Sz - 24);
                if (!H->Read(G.GetData(), G.Num())) { Error = TEXT("short DIAL group in ") + Reader.Plugins[PlugIdx]; return false; }
                TFunction<void(int64, int64, int64)> Walk = [&](int64 From, int64 To, int64 GroupTopic)
                {
                    for (int64 Q = From; Q + 24 <= To;)
                    {
                        const uint8* R = &G[int32(Q)]; const uint32 RSz = Rd32(R + 4);
                        if (!FMemory::Memcmp(R, "GRUP", 4))
                        {
                            Walk(Q + 24, Q + RSz, Rd32(R + 12) == 7 ? Global(Rd32(R + 8)) : 0);
                            Q += RSz; continue;
                        }
                        const uint32 Flags = Rd32(R + 8); const int64 Id = Global(Rd32(R + 12));
                        TArray<uint8> Plain; const uint8* Body = R + 24; int64 BodyN = RSz;
                        if (Flags & 0x40000)
                        {
                            if (RSz >= 4) { Plain.SetNumUninitialized(Rd32(Body)); if (!FCompression::UncompressMemory(NAME_Zlib, Plain.GetData(), Plain.Num(), Body + 4, int32(RSz - 4))) Plain.Reset(); }
                            Body = Plain.GetData(); BodyN = Plain.Num();
                        }
                        const bool bDeleted = (Flags & 0x20) != 0;
                        if (!FMemory::Memcmp(R, "DIAL", 4) && Id > 0 && !bDeleted)           // TESTopic::Load: every QSTI makes sure the quest is in the topic's list
                        {
                            FReplayTopic& T = Topics.FindOrAdd(Id);
                            ForSubrecords(Body, BodyN, [&](const char* S, const uint8* D, int32 N)
                            {
                                if (FCStringAnsi::Strcmp(S, "QSTI") || N < 4) return;
                                const int64 Quest = Global(Rd32(D));
                                if (Quest > 0 && !T.QuestOrder.Contains(Quest)) { T.QuestOrder.Add(Quest); T.Arrays.FindOrAdd(Quest); }
                            });
                        }
                        else if (!FMemory::Memcmp(R, "INFO", 4) && Id > 0 && GroupTopic > 0 && !bDeleted)
                        {
                            int64 Quest = 0, Prev = 0; int32 PrevKind = 0;
                            ForSubrecords(Body, BodyN, [&](const char* S, const uint8* D, int32 N)
                            {
                                if (N < 4) return;
                                if (!FCStringAnsi::Strcmp(S, "QSTI")) Quest = Global(Rd32(D));
                                else if (!FCStringAnsi::Strcmp(S, "PNAM")) { const uint32 Raw = Rd32(D); if (!Raw) { PrevKind = 1; Prev = 0; } else { PrevKind = 2; Prev = Global(Raw); } }
                            });
                            AddTopicInfo(Topics.FindOrAdd(GroupTopic), Index, Quest, Id, PrevKind, Prev, Warnings);
                        }
                        Q += 24 + RSz;
                    }
                };
                Walk(0, G.Num(), 0);
            }
            P += Sz;
        }
    }
    return true;
}
}   // namespace

void FData::EnsureBuilt()
{
    if (Generation == Reader.Generation && Topics.Num()) return;
    Generation = Reader.Generation; Infos.Reset(); Topics.Reset(); TopicByEdid.Reset(); Quests.Reset(); BuildNotes.Reset(); EdidCache.Reset();
    TopicsWithChangedQuestOrder = 0; OrderWarnings = 0; bOrderFromPlugins = false;
    FString Err;
    for (int64 Id : Reader.ListRecords(TEXT("DIAL")))
    {
        FNvRecord R;
        if (!Reader.ReadRecord(Id, R, Err)) { BuildNotes.Add(FString::Printf(TEXT("DIAL %08X: %s"), uint32(Id), *Err)); continue; }
        TSharedPtr<FTopicData> T = MakeShared<FTopicData>();
        if (!NvReadTopic(Reader, R, T->T, Err)) { BuildNotes.Add(Err); continue; }
        T->Id = Id; T->Edid = R.EditorId; T->Name = R.Name;
        Topics.Add(Id, T);
        if (!R.EditorId.IsEmpty()) TopicByEdid.Add(Low(R.EditorId), Id);
    }
    TMap<int64, TMap<int64, TArray<int64>>> ByTopic;   // topic -> quest -> INFOs (by id; only the fallback order when the plugin files cannot be replayed)
    for (int64 Id : Reader.ListRecords(TEXT("INFO")))
    {
        FNvRecord R;
        if (!Reader.ReadRecord(Id, R, Err)) { BuildNotes.Add(FString::Printf(TEXT("INFO %08X: %s"), uint32(Id), *Err)); continue; }
        TSharedPtr<FInfoData> D = MakeShared<FInfoData>();
        if (!NvReadInfo(Reader, R, D->I, Err)) { BuildNotes.Add(Err); continue; }
        D->Id = Id; D->Topic = R.TopicId;
        for (const FNvField& F : R.Fields) if (F.Signature == TEXT("PNAM")) { D->bHasPnam = true; break; }
        D->Cond = NvReadConditions(Reader, R);
        const int32 Origin = int32(Id >> 24);
        D->OriginPlugin = Reader.Plugins.IsValidIndex(Origin) ? Reader.Plugins[Origin] : R.Plugin;
        D->LocalId = uint32(Id & 0x00FFFFFF);
        Infos.Add(Id, D);
        if (Topics.Contains(D->Topic)) ByTopic.FindOrAdd(D->Topic).FindOrAdd(D->I.Quest).Add(Id);
        else BuildNotes.Add(FString::Printf(TEXT("INFO %08X has no topic (%08X)"), uint32(Id), uint32(D->Topic)));
    }
    TMap<int64, FReplayTopic> Replay; FString ReplayErr;
    bOrderFromPlugins = ReplayLoad(Reader, Replay, OrderWarnings, ReplayErr);
    if (!bOrderFromPlugins) BuildNotes.Add(TEXT("INFO order unknown (plugin files not readable: ") + ReplayErr + TEXT("); INFOs are listed by form id"));
    for (TPair<int64, TSharedPtr<FTopicData>>& TP : Topics)
    {
        FTopicData& T = *TP.Value;
        if (bOrderFromPlugins)
        {
            if (const FReplayTopic* RT = Replay.Find(TP.Key))
                for (int64 Quest : RT->QuestOrder)
                {
                    FQuestInfos& Q = T.Quests.AddDefaulted_GetRef(); Q.Quest = Quest;
                    if (const TArray<int64>* A = RT->Arrays.Find(Quest)) for (int64 I : *A) if (Infos.Contains(I)) Q.Infos.Add(I);
                }
        }
        else if (const TMap<int64, TArray<int64>>* G = ByTopic.Find(TP.Key))
            for (const TPair<int64, TArray<int64>>& QP : *G) { FQuestInfos& Q = T.Quests.AddDefaulted_GetRef(); Q.Quest = QP.Key; Q.Infos = QP.Value; Q.Infos.Sort(); }
        // shared INFOs (INFC/INFX) of the winning DIAL record; InitializeTopic (0x00619030) drops a link whose INFO is already in the quest's array or does not exist
        for (const FTopic::FAdded& A : T.T.AddedQuests)
        {
            FQuestInfos* Q = T.Quests.FindByPredicate([&](const FQuestInfos& X) { return X.Quest == A.Quest; });
            if (!Q) { Q = &T.Quests.AddDefaulted_GetRef(); Q->Quest = A.Quest; }
            for (const FTopic::FShared& S : A.Shared) if (Infos.Contains(S.Info) && !Q->Infos.Contains(S.Info)) Q->Links.Emplace(S.Info, S.Index);
        }
        // TESTopic::SortQuests 0x0061ba90 (run for every topic at the end of the data load, CheckTopicsForQuest 0x0061ba10): a bubble sort that swaps
        // a neighbour pair only when the second key is strictly greater = a stable sort, highest first. The key is the quest's priority (QUST DATA);
        // a quest that did not resolve counts as -1. // src: doc geck.uesp.net/wiki/Quest_Data_Tab (the key getter KeyObj::GetKey has no readable body)
        TArray<FQuestInfos> Sorted = T.Quests;
        Algo::StableSort(Sorted, [this](const FQuestInfos& A, const FQuestInfos& B)
        {
            const FQuestData& QA = Quest(A.Quest); const FQuestData& QB = Quest(B.Quest);
            return (QA.bFound ? QA.Priority : -1) > (QB.bFound ? QB.Priority : -1);
        });
        for (int32 I = 0; I < Sorted.Num(); ++I) if (Sorted[I].Quest != T.Quests[I].Quest) { ++TopicsWithChangedQuestOrder; break; }
        T.Quests = MoveTemp(Sorted);
    }
}

int64 FData::StockTopic(const TCHAR* EditorId)
{
    EnsureBuilt();
    const int64* P = TopicByEdid.Find(Low(EditorId));
    return P ? *P : 0;
}

FData& DataFor(UNvGameReader& Reader)
{
    static TMap<const UNvGameReader*, TSharedPtr<FData>> All;
    TSharedPtr<FData>& D = All.FindOrAdd(&Reader);
    if (!D) D = MakeShared<FData>(Reader);
    D->EnsureBuilt();
    return *D;
}

FDlgMemory& MemoryFor(UNvGame& Game)
{
    static TMap<const UNvGame*, TSharedPtr<FDlgMemory>> All;
    TSharedPtr<FDlgMemory>& M = All.FindOrAdd(&Game);
    if (!M) M = MakeShared<FDlgMemory>();
    return *M;
}
}   // namespace NvDlg

FNvDialogueEvents& NvDialogueEvents() { static FNvDialogueEvents E; return E; }

// ================================================================================================================================
// Voice files
// ================================================================================================================================
// TESDialogue::BuildVoiceFilePath 0x00616fa0 (staging/blk_00600000_od.cpp, readable): folder "Data\Sound\Voice\\" + the filename of the INFO's FIRST file
// (info->GetFile(0) = the plugin of its form id) + "\\" + the voice type's EDITOR ID + "\\" + the response name + "." + the extension setting. The voice type
// is the INFO speaker's (ANAM) base voice; when the INFO has no speaker it is the talking actor's: NPC_ (form type 0x2a) and CREA (0x2b) base voice,
// TACT (0x16) GetTalkingActivatorVoice (VNAM). The extension is [Voice] SFileTypeGame=ogg (Fallout_default.ini; the lip file is SFileTypeLip=lip,
// BuildLipPath 0x004d5ad0 swaps the extension). The two pieces whose bodies are NOT readable are BuildResponseName and BuildPath: the response name
// rule below was MEASURED on the game's own files (Fallout - Voices1.bsa and the DLC voice archives): "<quest>_<topic>_<INFO id, 8 hex digits, high
// byte 0>_<response number>", all lower case, quest and topic = editor ids; when quest + topic is longer than 25 characters the quest keeps at most
// 10 and the topic the rest of the 25. The check counts how many of the game's files this rule reproduces (all but one in FalloutNV.esm).
static FString VoiceName(const FString& Quest, const FString& Topic, uint32 LocalId, int32 Number)
{
    FString Q = Quest.ToLower(), T = Topic.ToLower();
    if (Q.Len() + T.Len() > 25) { if (Q.Len() > 10) Q = Q.Left(10); T = T.Left(25 - Q.Len()); }
    return FString::Printf(TEXT("%s_%s_%08x_%d"), *Q, *T, LocalId, Number);
}

// Voice type of an actor base: its own VTCK; for an NPC without one the "use traits" template's, then the race's default voice for its sex
// (TESRace m_apDefaultVoiceTypes[sex], tesrace.cpp 0x00610c70). The body of the virtual TESActorBaseData::GetVoiceType is not readable, so the
// template / race fallback is measured: the check counts the speaker lines whose game file sits in exactly this voice folder.
FString NvVoiceTypeOf(UNvGameReader& Reader, int64 ActorBaseId)
{
    for (int32 Depth = 0; Depth < 4 && ActorBaseId; ++Depth)
    {
        FNvRecord R; FString E;
        if (!Reader.ReadRecord(ActorBaseId, R, E)) return FString();
        int64 Voice = 0;
        if (R.Signature == TEXT("NPC_") || R.Signature == TEXT("CREA"))
        {
            FActor A;
            if (!NvReadActor(Reader, R, A, E)) return FString();
            Voice = A.Voice;
            if (!Voice && A.Template && (A.TemplateFlags & 1)) { ActorBaseId = A.Template; continue; }   // "use traits" template
            if (!Voice && A.Race)
            {
                FNvRecord RR; FRace Race;
                if (Reader.ReadRecord(A.Race, RR, E) && NvReadRace(Reader, RR, Race, E)) Voice = Race.Voice[(A.ConfigFlags & 1) ? 1 : 0];
            }
        }
        else if (R.Signature == TEXT("TACT"))
        {
            for (const FNvField& F : R.Fields) if (F.Signature == TEXT("VNAM") && F.Bytes.Num() >= 4) { uint32 V; FMemory::Memcpy(&V, F.Bytes.GetData(), 4); Voice = Reader.ResolveReference(R, V); }
        }
        if (!Voice) return FString();
        FNvRecord VR;
        return Reader.ReadRecord(Voice, VR, E) ? VR.EditorId : FString();
    }
    return FString();
}

FString NvVoicePath(UNvGameReader& Reader, int64 InfoId, int32 ResponseNumber, int64 SpeakerBaseId, const FString& VoiceTypeEditorId, const TCHAR* Ext)
{
    NvDlg::FData& Data = NvDlg::DataFor(Reader);
    const NvDlg::FInfoData* D = Data.Info(InfoId);
    if (!D) return FString();
    FString Vt = VoiceTypeEditorId;
    if (Vt.IsEmpty() && D->I.Speaker) Vt = NvVoiceTypeOf(Reader, D->I.Speaker);
    if (Vt.IsEmpty() && SpeakerBaseId) Vt = NvVoiceTypeOf(Reader, SpeakerBaseId);
    if (Vt.IsEmpty()) return FString();
    const NvDlg::FTopicData* T = Data.Topic(D->Topic);
    return FString::Printf(TEXT("sound/voice/%s/%s/%s.%s"), *D->OriginPlugin.ToLower(), *Vt.ToLower(), *VoiceName(Data.EdidOf(D->I.Quest), T ? T->Edid : FString(), D->LocalId, ResponseNumber), Ext);
}

bool NvAssetExists(UNvGameReader& Reader, const FString& RelativePath)
{
    struct FIndex { int32 Generation = -1; TSet<FString> Names; };
    static TMap<const UNvGameReader*, FIndex> All;
    FIndex& X = All.FindOrAdd(&Reader);
    if (X.Generation != Reader.Generation)
    {
        X.Generation = Reader.Generation; X.Names.Reset();
        for (const FString& N : Reader.ListAssets(TEXT("sound/"))) X.Names.Add(N);
    }
    FString P = RelativePath.Replace(TEXT("\\"), TEXT("/")).ToLower();
    return X.Names.Contains(P);
}

// ================================================================================================================================
// FNvConversation
// ================================================================================================================================
using NvDlg::FInfoData; using NvDlg::FTopicData;

static FString RemoveCurly(const FString& S)   // BSStringT_char_RemoveCurlyContent (called in MenuTopic::MenuTopic 0x0083db00): {...} is cut out
{
    FString Out; int32 Depth = 0;
    for (TCHAR C : S) { if (C == TEXT('{')) ++Depth; else if (C == TEXT('}')) { if (Depth) --Depth; } else if (!Depth) Out.AppendChar(C); }
    return Out.TrimStartAndEnd();
}

static FNvUnproven U_TalkVoicePause(TEXT("Dialogue"), TEXT("the speaking voice pauses while a menu is over the talk"),
    TEXT("todo: 0x00764200 DialogMenu::SetActive (m_kActorProcessResult.Pause / Play: the voice sound handle); UNvSoundPlayer has no pause, so the line plays on to its end"));
static FNvUnproven U_Persuasion(TEXT("Dialogue"), TEXT("persuasion topic lists (topics 0xFD / 0x118, BuildMenuTopics abFlag = true)"),
    TEXT("searched: menutopic.cpp 0x0083ed50 (the persuasion branch is readable), every caller of BuildTopicList / BuildMenuTopics in the decompile (only UpdateTopicList 0x0083ec30 calls it, always with abFlag = false; highprocess.cpp BuildTopicLists is a different function): nothing builds the persuasion list, so it is not built"));
static FNvUnproven U_Subtitles(TEXT("Dialogue"), TEXT("which dialogue lines show a subtitle (ActorView::ShouldShowSubtitles, bGeneralSubtitles use for Say lines)"),
    TEXT("searched: dialogmenu.cpp 0x00761a20 (_ShowSubtitles = bDialogueSubtitles || speaker->ShouldShowSubtitles(); the ShouldShowSubtitles body has no readable name), dialoguepackage.cpp / character.cpp (bGeneralSubtitles); only the menu's bDialogueSubtitles default (1, exe data) is applied; Say / SayTo lines are not subtitled here"));
static FNvUnproven U_RumorExtra(TEXT("Dialogue"), TEXT("run-time 'no rumors' flag on a speaker (ExtraHasNoRumors, extra data type 0x4E) and the stored rumor surviving a save"),
    TEXT("searched: actor.cpp 0x0087f510 (HasNoRumors reads the extra data first, then the actor base flag 0x2000); UNvGame keeps no such extra data, so only the actor base flag is used"));

FNvConversation::FNvConversation(UNvGame& InGame, int64 InSpeakerRef, int64 InPlayerRef)
    : Game(InGame), SpeakerRef(InSpeakerRef), PlayerRef(InPlayerRef), Data(NvDlg::DataFor(*InGame.Reader)), Mem(NvDlg::MemoryFor(InGame))
{
    NvSoundUseReader(*InGame.Reader);                                // NvVoiceSeconds: voice lengths for UNvGame::SayTopic's SayToDone countdown
    SpeakerBaseId = Game.Ref(SpeakerRef).Base;
}

int32 FNvConversation::PlayerAv(int32 Av) { return int32(Game.Av(PlayerRef, Av)); }

// player intelligence <= iDialogueDummySpeakThisIntOrBelow (g_011d0dc8, named from the exe's setting table; the ESM holds 3). The game's own default
// when the GMST is absent is the exe constructor's value, which this game never uses (the GMST exists), so a missing GMST means "never dumb".
// src: IsInfoValidForDialogue 0x0061e600 (GetActorValue(9) <= g_011d0dc8)
bool FNvConversation::PlayerDumb()
{
    double Limit = 0;
    if (!Game.Rules().Gmst().TryGet(TEXT("iDialogueDummySpeakThisIntOrBelow"), Limit)) return false;
    return Game.Av(PlayerRef, NvAv::Intelligence) <= Limit;
}

// ActorProxy::HasNoRumors 0x0087f510: true for anything that is not a character (NPC_); the speaker's run-time "no rumors" extra data is not
// kept in UNvGame, so the base actor's flag decides: TESActorBaseData::GetNoRumors 0x005d2780 = flag 0x2000 of the actor base flags.
bool FNvConversation::HasNoRumors()
{
    FNvRecord R; FString E;
    if (!Game.Reader->ReadRecord(SpeakerBaseId, R, E) || R.Signature != TEXT("NPC_")) return true;
    FActor A;
    return NvReadActor(*Game.Reader, R, A, E) ? (A.ConfigFlags & 0x2000) != 0 : true;
}

// Say-once-a-day: MobileObject::UpdateTopicInfoSayOnce 0x00935ae0 deletes a stored record once the game clock has passed the saying time plus the setting
// fSayOncePerDayInfoTimer (hours; not in the ESM, its default 12.0 is the exe constructor's value). Ported as written, including the 23.0 wrap.
// HasSaidTopicInfo then means "a record for this INFO is still stored on the speaker" (HasEntryWithKey 0x00935a40 over the ExtraSayTopicInfoOnceADay list).
static constexpr float SayOncePerDayHours = 12.0f;   // src: exe data: static initialiser of fSayOncePerDayInfoTimer (name and default 12.0), ESM has no override
static void ReadClock(UNvGame& G, int32& Year, int32& Month, int32& Day)
{
    auto Glob = [&](const TCHAR* N, int32 Default) { const int64 Id = G.GlobalByName(N); bool bF = false; const double V = Id ? G.Script.GetGlobal(Id, bF) : 0.0; return bF ? int32(V) : Default; };
    Year = Glob(TEXT("GameYear"), 77); Month = Glob(TEXT("GameMonth"), 0); Day = Glob(TEXT("GameDay"), 1);   // Calendar_GetYear 0x00867c60 returns 77 without the global
}
bool FNvConversation::SaidOnADay(const FInfoData& Info)
{
    TArray<NvDlg::FSayOnceRecord>* L = Mem.SayOnceADay.Find(SpeakerRef);
    if (!L) return false;
    int32 CY, CM, CD; ReadClock(Game, CY, CM, CD); const float CurHour = float(Game.GameHour);
    for (int32 I = L->Num() - 1; I >= 0; --I)
    {
        const NvDlg::FSayOnceRecord& Rec = (*L)[I];
        float Hour2 = Rec.Hour + SayOncePerDayHours; bool bRemove = false;
        const int32 Day = Rec.Date & 0x1ff, Month = (Rec.Date & 0x1e00) >> 9, Year = (Rec.Date & 0x7ffe000) >> 13;
        if (Hour2 > 23.f || CD > Day || CM > Month || CY > Year)
        {
            if (Hour2 > 23.f) { Hour2 -= 23.f; if (CurHour >= Hour2 && (CD > Day || CM > Month || CY > Year)) bRemove = true; }
            else if (CurHour <= Hour2) bRemove = true;
        }
        else if (CurHour >= Hour2) bRemove = true;
        if (bRemove) L->RemoveAt(I);
    }
    for (const NvDlg::FSayOnceRecord& Rec : *L) if (Rec.Info == Info.Id) return true;
    return false;
}

// Conditions of one list (speaker = subject, player = target). True = pass. A failed GetDisposition / HasFriendDisposition comes back "unknown"
// without a function name: that is the game's "special" flag (TESConditionItem::ContainsTrait 0x00681600) = deferred. An unknown with a function
// name is a function we cannot answer yet: counted, and the info is not offered.
bool FNvConversation::CondsPass(const TArray<FNvCondition>& C, bool& bDeferred)
{
    if (C.Num() == 0) return true;
    FNvCondContext Ctx = NvLiveCondContext(Game, SpeakerRef, PlayerRef);
    const FNvCondResult R = NvEvaluateConditions(C, Ctx);
    if (R.Result == ENvTri::True) return true;
    if (R.Result == ENvTri::Unknown)
    {
        if (R.UnknownFunctions.Num()) { ++ConditionsUnknown; for (const FString& F : R.UnknownFunctions) UnknownFunctions.AddUnique(F); }
        else bDeferred = true;
    }
    return false;
}

// @fnv 0x0061e600 TESTopicInfo::IsInfoValidForDialogue
bool FNvConversation::InfoValid(const FInfoData& D, bool& bDeferred)
{
    if (D.Has(NvDlg::FSayOnce) && Mem.Said.Contains(D.Id)) return false;                   // IsSayOnce() && said
    const uint8 State = (D.Has2(NvDlg::F2DumbOnly)) ? 1 : (D.Has2(NvDlg::F2SmartOnly) ? 3 : 2);   // GetDummyNodeState
    if (PlayerDumb()) { if (State == 3) return false; } else if (State == 1) return false;
    return CondsPass(D.Cond, bDeferred);
}

// @fnv 0x0061a7d0 TESTopic::FindMatchingTopicInfo
const FInfoData* FNvConversation::FindMatching(int64 TopicId, bool bFilter, int64 PrevTopic, bool& bDeferred)
{
    bDeferred = false;
    const FTopicData* Orig = Data.Topic(TopicId);
    const FTopicData* Topic = Orig;
    if (Topic && Topic->IsRumors()) Topic = Data.Topic(Data.StockTopic(TEXT("INFOGENERAL")));   // remapped rumors -> conversation topic 5
    if (!Topic) return nullptr;
    const FTopicData* Prev = PrevTopic ? Data.Topic(PrevTopic) : nullptr;
    const FInfoData* LastDeferred = nullptr;
    TArray<const FInfoData*> Random; bool bStop = false;
    for (const NvDlg::FQuestInfos& QI : Topic->Quests)
    {
        if (bStop) break;
        if (!QI.Quest) continue;
        if (!Game.Script.Quest(QI.Quest).bRunning) continue;                               // quest->GetEnabled()
        { bool bD = false; if (!CondsPass(Data.Quest(QI.Quest).Cond, bD)) continue; }       // quest->GetConditions()->ContainsTrait(speaker, listener)
        TArray<int64> Sorted = QI.Infos;
        for (const TPair<int64, int32>& L : QI.Links)                                      // shared INFOs go to their wanted index
        {
            if (!Data.Info(L.Key)) continue;
            int32 At = L.Value; if (At < 0 || At > Sorted.Num()) At = Sorted.Num();
            Sorted.Insert(L.Key, At);
        }
        for (int64 InfoId : Sorted)
        {
            const FInfoData* D = Data.Info(InfoId); if (!D) continue;
            bool bDef = false, bAllowed = true;
            if (D->Has2(NvDlg::F2SayOnceADay) && SaidOnADay(*D)) bAllowed = false;           // pTopicInfo->IsSayOnceADay() && mobileSpeaker->HasSaidTopicInfo(pTopicInfo)
            if (bAllowed && InfoValid(*D, bDef))
            {
                bDeferred = false;
                bool bSelect = true;
                if (bFilter || (Prev && Prev->TypeId() == 0))
                {
                    if (!D->I.LinkFrom.IsEmpty() || D->I.InfoType == 1 || !D->I.LinkTo.IsEmpty() || !D->I.FollowUp.IsEmpty())   // conversation data exists
                    {
                        if (PrevTopic)
                        {
                            bSelect = false;
                            for (int64 L : D->I.LinkFrom) if (L == PrevTopic || L == NvDlg::AnyPreviousTopic) { bSelect = true; break; }
                            if (!bFilter && D->I.LinkFrom.IsEmpty()) bSelect = true;
                        }
                        else if (!D->I.LinkFrom.IsEmpty() && SpeakerRef != 0 && PlayerRef != NvPlayerRef) bSelect = false;
                    }
                    // (history: the menu paths pass none)
                }
                if (bSelect)
                {
                    if (D->Has(NvDlg::FRandomEnd)) bStop = true;
                    if (Random.IsEmpty() && !D->Has(NvDlg::FRandom)) return D;
                    if (!D->Has(NvDlg::FRandom)) { bStop = true; break; }
                    Random.Add(D);
                }
            }
            if (!bFilter && bDef) { LastDeferred = D; bDeferred = true; }
            if (bStop) break;
        }
    }
    if (Random.IsEmpty()) return bFilter ? nullptr : LastDeferred;
    bDeferred = false;
    // The game keeps the random candidates in a list it adds to at the head and walks from the head: DialogueRandom() % n + 1 picks the Nth of
    // the reversed order.
    const int32 Pick = Game.Script.Random.RandRange(0, Random.Num() - 1);
    return Random[Random.Num() - 1 - Pick];
}

// MenuTopic::MenuTopic 0x0083db00 + DialogMenu::LoadTopicsList 0x007638b0 (the "[Speech, 55%]" prefix)
bool FNvConversation::MakeEntry(FNvTopicEntry& Out, int64 Quest, int64 TopicId, const FInfoData& Info, bool bSubstituteRefusal)
{
    Out = FNvTopicEntry(); Out.Topic = TopicId; Out.Info = Info.Id; Out.Quest = Quest;
    const FTopicData* Topic = Data.Topic(TopicId);
    if (!Topic) return false;
    const FInfoData* Spoken = &Info;
    Out.bSeen = Mem.Said.Contains(Info.Id);                                               // MenuTopic: m_bInfoHasBeenRead = !info->IsNew() (IsNew = the said mark)
    Out.bDarkened = Info.Has2(NvDlg::F2AlwaysDarkened);
    bool bRefusal = Info.Has(NvDlg::FInfoRefusal);
    if (bSubstituteRefusal && !bRefusal)
    {
        const int64 RefusalTopic = Data.StockTopic(TEXT("InfoRefusal"));
        bool bD = false;
        const FInfoData* RI = RefusalTopic ? FindMatching(RefusalTopic, false, 0, bD) : nullptr;
        if (RI) { Spoken = RI; Out.Topic = RefusalTopic; Out.Info = RI->Id; Out.Quest = RI->I.Quest; }
        bRefusal = true;
    }
    Out.bRefusal = bRefusal;
    Out.bChallenge = Info.Has(NvDlg::FSpeechChallenge);
    if (PlayerDumb() && !Topic->T.DumbResponse.IsEmpty()) Out.Prompt = Topic->T.DumbResponse;
    else if (!Info.I.Prompt.IsEmpty()) Out.Prompt = Info.I.Prompt;
    else Out.Prompt = Topic->Name;
    Out.Prompt = RemoveCurly(Out.Prompt);
    Out.bChoice = !Topic->IsRumors() && !Info.I.LinkTo.IsEmpty();
    // responses with text: no response, no menu topic (HasCur)
    bool bAny = false; for (const FResponse& R : Spoken->I.Responses) if (!R.Text.IsEmpty()) { bAny = true; break; }
    if (!bAny) return false;
    // skill check prefix
    if (Info.I.KnamActorValueOrPerk)
    {
        FNvRecord KR; FString E;
        if (Game.Reader->ReadRecord(Info.I.KnamActorValueOrPerk, KR, E))
        {
            FString Tag = TEXT("[") + KR.Name;
            if (Out.bChallenge)
            {
                Out.ChancePercent = ChancePercent(Info);
                if (Out.ChancePercent >= 0) Tag += FString::Printf(TEXT(", %d%%"), Out.ChancePercent);
                else Out.bDisabled = true;                                                 // no chance can be computed (speaker disposition not ported): shown grey, cannot be picked
            }
            else
            {
                for (const FNvCondition& C : Info.Cond)
                    if (C.Function == 14)                                              // GetActorValue: "[Strength 7]" or "[Strength 5/7]" (grey)
                    {
                        const int32 Required = int32(C.Value), Cur = PlayerAv(int32(C.Param1Raw));
                        if (Cur < Required) { Tag += FString::Printf(TEXT(" %d/%d"), Cur, Required); Out.bDisabled = true; }
                        else Tag += FString::Printf(TEXT(" %d"), Required);
                        break;
                    }
            }
            Out.Tag = Tag + TEXT("]  ");
        }
    }
    return true;
}

// ComputeWeightedValue 0x00648ea0 with the settings named from the exe's setting table (each cell's static initialiser pushes its name):
//   g_011d0c90 = fSpeechChallengeMultiplier, g_011d07c0 = fSpeechChallengeSpeechBase, g_011d1110 = fSpeechChallengeDispositionMultiplier,
//   g_011d0a24 = fSpeechChallengeDispositionBase, g_011d00f0 = fSpeechAutoSuccessThreshold; the weight is TESTopicInfo::GetDifficultyLevel 0x0061f2b0
//   (iSpeechChallengeDifficultyVeryEasy..VeryHard for level 1..5; a missing DNAM means very easy, TESTopicInfo ctor 0x0061cf40).
// fSpeechChallengeSpeechBase is not in the ESM; its value is the default the exe's static initialiser gives it (50.0, exe data cell 0x0101b268).
static constexpr double SpeechChallengeSpeechBaseDefault = 50.0;
static FNvUnproven U_SpeakerDisposition(TEXT("Dialogue"), TEXT("speaker disposition for a speech challenge against an NPC or creature (ActorView::CalculateDisposition 0x0087fd90)"),
    TEXT("searched: actor.cpp 0x0087fd90 and AiFormulas_GetActorDispositiontoTarget 0x00642a60 (the sum formula is readable); its inputs come from virtuals with no readable body (v37c, v464, v21c, the entry-point perk FUN_005e58f0(14), Actor_GetFactionReaction relation values). Not ported: the chance of such a challenge is unknown, it is listed grey and cannot be picked. Against a talking activator the game itself uses fSpeechChallengeDispositionBase"));
static FNvUnproven U_FailPenalty(TEXT("Dialogue"), TEXT("disposition change after a failed speech challenge (GamePlayFormulas_GetSpeechFailPenalty 0x00648f60 passed to the speaker's v280)"),
    TEXT("searched: testopic.cpp 0x00648f60 (formula = -fSpeechChallengeFailureBase - fSpeechChallengeFailureMultiplier * (1 - chance/100), readable) and menutopic.cpp 0x0083e850; the speaker virtual v280 that applies it has no readable body, and there is no disposition state in UNvGame"));
static FNvUnproven U_ChallengePrefix(TEXT("Dialogue"), TEXT("the [SUCCESS] / [FAILED] prefix of a speech-challenge answer line (DialogMenu::BeginDialogueResponse usePrefix)"),
    TEXT("searched: dialogmenu.cpp 0x00762ff0 (the texts are the settings sSpeechChallengeSuccess / sSpeechChallengeFailure, exe defaults [SUCCESS] / [FAILED]); which of the two is used depends on DialogueItem::ActiveEffect_IsActive, which has no readable body"));
static double GmstOr(UNvGame& G, const TCHAR* Name, double Default) { double V = 0; return G.Rules().Gmst().TryGet(Name, V) ? V : Default; }

int32 FNvConversation::ChancePercent(const FInfoData& Info)
{
    FNvRecord SR; FString E;
    const bool bActor = Game.Reader->ReadRecord(SpeakerBaseId, SR, E) && (SR.Signature == TEXT("NPC_") || SR.Signature == TEXT("CREA"));
    if (bActor) return -1;                                                                // U_SpeakerDisposition
    const TCHAR* Names[] = { TEXT("iSpeechChallengeDifficultyVeryEasy"), TEXT("iSpeechChallengeDifficultyEasy"), TEXT("iSpeechChallengeDifficultyAverage"), TEXT("iSpeechChallengeDifficultyHard"), TEXT("iSpeechChallengeDifficultyVeryHard") };
    uint32 Level = Info.I.SpeechChallenge.IsSet() ? Info.I.SpeechChallenge.GetValue() : 0;
    if (Level == 0) Level = 1;
    if (Level > 5) return -1;
    const double Weight = GmstOr(Game, Names[Level - 1], -1.0);
    const double Speech = Game.Av(PlayerRef, NvAv::Speech);
    const double DispBase = GmstOr(Game, TEXT("fSpeechChallengeDispositionBase"), 0.0);
    const double Disp = DispBase;                                                         // non-actor speaker: *g_011d0a24 (menutopic.cpp CheckTopicInfoChance 0x0083e850)
    const double N9 = 1.0 + GmstOr(Game, TEXT("fSpeechChallengeMultiplier"), 0.0) * (Speech - GmstOr(Game, TEXT("fSpeechChallengeSpeechBase"), SpeechChallengeSpeechBaseDefault)) / 100.0;
    const double N8 = 1.0 + GmstOr(Game, TEXT("fSpeechChallengeDispositionMultiplier"), 0.0) * (Disp - DispBase) / 100.0;
    const double Product = N9 * N8 * ((100.0 - Weight) / 100.0);
    return Product > GmstOr(Game, TEXT("fSpeechAutoSuccessThreshold"), 0.0) ? 100 : int32(Product * 100.0 + 0.5);
}

// The XP of a passed challenge: ExperiencePoints_GetExperiencePoints(4, difficulty - 1) 0x006705b0 -> FindPairValue 0x00670670 over the five pairs
// (iXPLevelSpeechChallenge<X>, iXPRewardSpeechChallenge<X>): the reward of the first pair whose level >= the index, else the last reward. The level
// settings are not in the ESM (exe defaults 0..4); the rewards' exe defaults are 0, 10, 20, 30, 50 and the ESM sets VeryEasy to 5. "info->GetType() - 1"
// is taken as the difficulty level 1..5 minus 1 (inferred: the table has exactly one row per difficulty).
static int32 ChallengeXp(UNvGame& G, int32 Level)
{
    static const TCHAR* const LevelN[5] = { TEXT("iXPLevelSpeechChallengeVeryEasy"), TEXT("iXPLevelSpeechChallengeEasy"), TEXT("iXPLevelSpeechChallengeAverage"), TEXT("iXPLevelSpeechChallengeHard"), TEXT("iXPLevelSpeechChallengeVeryHard") };
    static const TCHAR* const RewardN[5] = { TEXT("iXPRewardSpeechChallengeVeryEasy"), TEXT("iXPRewardSpeechChallengeEasy"), TEXT("iXPRewardSpeechChallengeAverage"), TEXT("iXPRewardSpeechChallengeHard"), TEXT("iXPRewardSpeechChallengeVeryHard") };
    static const int32 LevelDefault[5] = { 0, 1, 2, 3, 4 }, RewardDefault[5] = { 0, 10, 20, 30, 50 };   // exe data: the static initialisers' default arguments
    const int32 Idx = Level - 1; int32 Last = 0;
    for (int32 I = 0; I < 5; ++I)
    {
        const int32 Reward = int32(GmstOr(G, RewardN[I], RewardDefault[I]));
        if (Idx <= int32(GmstOr(G, LevelN[I], LevelDefault[I]))) return Reward;
        Last = Reward;
    }
    return Last;
}

void FNvConversation::FillLines(const FInfoData& Info, const FTopicData* Topic)
{
    CurLines.Reset();
    int32 N = 0;
    for (const FResponse& R : Info.I.Responses)
    {
        if (R.Text.IsEmpty()) continue;
        if (Topic && Topic->IsRumors() && N > 0) break;                                   // MenuTopic::FillResponseList 0x0083df80: a response needs text (GetLength) and a remapped rumor keeps only the first
        ++N;
        FNvLine& L = CurLines.AddDefaulted_GetRef();
        L.Text = R.Text; L.EmotionType = R.EmotionType; L.EmotionValue = R.EmotionValue; L.Number = R.ResponseNumber; L.Info = Info.Id;
        L.SpeakerIdle = R.SpeakerAnimation; L.ListenerIdle = R.ListenerAnimation;
        L.VoicePath = NvVoicePath(*Game.Reader, Info.Id, R.ResponseNumber, SpeakerBaseId, FString(), TEXT("ogg"));
        if (!L.VoicePath.IsEmpty())
        {
            L.LipPath = L.VoicePath.LeftChop(3) + TEXT("lip");
            L.bVoiceFound = NvAssetExists(*Game.Reader, L.VoicePath);
        }
    }
}

// result scripts: slot 0 begin, slot 1 end, Self = speaker (TESTopicInfo::RunResultScript; GetResultScript 0x0061eb60 counts "NEXT" subrecords)
void FNvConversation::RunScript(const FInfoData& Info, int32 Slot)
{
    if (bDryRun) return;
    FInfoData& D = const_cast<FInfoData&>(Info);
    const TArray<TSharedPtr<NvScr::FProgram>>& P = Data.Scripts(D);
    for (const TSharedPtr<NvScr::FProgram>& Prog : P)
    {
        if (!Prog || Prog->Slot != Slot || Prog->IsEmpty()) continue;
        const int32 Before = Game.RunLog.Trace.Num();
        const bool bOk = Game.RunResult(Prog, Info.Id, SpeakerRef);
        ScriptEffects.Add(FString::Printf(TEXT("%s script %s%s"), Slot ? TEXT("end") : TEXT("begin"), bOk ? TEXT("ran") : TEXT("did not run completely"), Prog->bCanRun ? TEXT("") : TEXT(" (not runnable)")));
        for (int32 I = Before; I < Game.RunLog.Trace.Num(); ++I) ScriptEffects.Add(TEXT("  ") + Game.RunLog.Trace[I]);
    }
    MarkSaid(Info);                                                                        // RunResultScript 0x0061f170 marks the INFO said every time it is asked to run (script or not)
}

// TESTopicInfo::RunResultScript 0x0061f170: MarkAsRefusal (the said-once mark, change flag 0x80000000) and, for a say-once-a-day INFO, speaker->LoadRecord(info)
// = a TopicInfoVisitRecord on the speaker. The record's fields are {INFO, date = month << 9 | day | year << 13 (the packing the process code uses for the
// calendar, lowprocess.cpp 0x00...2395), hour}; MobileObject::UpdateTopicInfoSayOnce 0x00935ae0 reads them back that way. The body that WRITES the record has no
// readable name, so "it stores the current date and hour" is inferred from the expiry code.
void FNvConversation::MarkSaid(const FInfoData& Info)
{
    if (bDryRun) return;
    Mem.Said.Add(Info.Id);
    if (Info.Has2(NvDlg::F2SayOnceADay))
    {
        int32 Y, M, D; ReadClock(Game, Y, M, D);
        TArray<NvDlg::FSayOnceRecord>& L = Mem.SayOnceADay.FindOrAdd(SpeakerRef);
        L.RemoveAll([&](const NvDlg::FSayOnceRecord& R) { return R.Info == Info.Id; });
        NvDlg::FSayOnceRecord& R = L.AddDefaulted_GetRef(); R.Info = Info.Id; R.Date = (M << 9) | D | (Y << 13); R.Hour = float(Game.GameHour);
    }
}

void NvResetSaidOnce(UNvGame& Game, int64 QuestId)
{
    NvDlg::FData& Data = NvDlg::DataFor(*Game.Reader); NvDlg::FDlgMemory& Mem = NvDlg::MemoryFor(Game);
    for (const TPair<int64, TSharedPtr<NvDlg::FInfoData>>& P : Data.Infos)
        if (P.Value->I.Quest == QuestId && P.Value->Has(NvDlg::FSayOnce)) Mem.Said.Remove(P.Key);   // ProcessTopicInfoList 0x00619a90: say-once INFOs whose mark is set
}

// TESTopicInfo::AddTopicList 0x0061f150 -> PlayerCharacter::AddTopics 0x009527b0 (no duplicates)
void FNvConversation::AddTopics(const FInfoData& Info) { for (int64 T : Info.I.AddTopics) if (T) { if (bDryRun) DryTopics.Add(T); else Game.KnownTopics.Add(T); } }

// DialogMenu::SetCurrentTopic 0x00762860
void FNvConversation::SetCurrentTopic(int64 TopicId)
{
    const FTopicData* T = Data.Topic(TopicId);
    if (T && T->IsRumors()) GoodbyeState = EGoodbye::Force;
    else if (TopicId && TopicId == Data.StockTopic(TEXT("GOODBYE"))) GoodbyeState = EGoodbye::Natural;
}

// Speak an entry: DialogMenu::HandleSelection 0x007624f0 order (SetCurrentTopic, RunTopicResultScript, BeginDialogueResponse).
void FNvConversation::Start(const FNvTopicEntry& E)
{
    const FInfoData* D = Data.Info(E.Info);
    const FTopicData* T = Data.Topic(E.Topic);
    CurEntry = E; Phase = ENvDlgState::Speaking; bEndScriptDone = false; LastInfo = E.Info;
    ScriptEffects.Reset();
    if (!D) { CurLines.Reset(); return; }
    SetCurrentTopic(E.Topic);
    if (!D->Has(NvDlg::FRunForRumors)) RunScript(*D, 0);                                   // RunTopicResultScript 0x0083ebb0 (also marks the INFO said)
    AddTopics(*D);                                                                         // UpdateTopicList adds them; done at start so the list sees them
    FillLines(*D, T);
    if (!bDryRun) Game.LastDialogueSpeaker = SpeakerRef;
}

// TopicMenuController::Initialize 0x0083e620
bool FNvConversation::Begin(FString* Error)
{
    ListStack.Reset(); TopicList.Reset(); CurLines.Reset(); GoodbyeState = EGoodbye::InDialogue; PreviousTopic = 0;
    const int64 Greeting = Data.StockTopic(TEXT("GREETING"));
    bool bDef = false;
    const FInfoData* G = Greeting ? FindMatching(Greeting, false, 0, bDef) : nullptr;
    FNvTopicEntry E;
    if (!G || !MakeEntry(E, G->I.Quest, Greeting, *G, false))
    {
        if (Error) *Error = FString::Printf(TEXT("No GREETING topic was found for %08X"), uint32(SpeakerRef));
        Phase = ENvDlgState::Closed;
        return false;
    }
    if (!bDryRun) Game.Ref(SpeakerRef).bTalkedToPC = true;
    Start(E);
    return true;
}

// ---- AddTopicToList 0x0061a380 with CompareTopics 0x0061a450 (usePriority = true): the order of the player's known topics. The new topic goes in front of
// the first listed topic for which the compare says so: its priority is higher by more than 0.0001 (DAT_01030f28), or the priorities are equal (within 0.001)
// and (the listed name's first char < the new name's first char, or stricmp(listed, new) > 0). Ported as written (the two name tests are not a strict order).
static bool CompareTopics(NvDlg::FData& Data, int64 Listed, int64 New)
{
    const FTopicData* A = Data.Topic(Listed); const FTopicData* B = Data.Topic(New);
    if (!A || !B) return false;
    const float Diff = B->T.Priority - A->T.Priority;
    if (Diff > 0.0001f) return true;
    if (!FMath::IsNearlyZero(Diff, 0.001f)) return false;
    const signed char C1 = A->Name.IsEmpty() ? 0 : (signed char)A->Name[0], C2 = B->Name.IsEmpty() ? 0 : (signed char)B->Name[0];
    if (C1 < C2) return true;
    return A->Name.Compare(B->Name, ESearchCase::IgnoreCase) > 0;
}
static void AddTopicToList(NvDlg::FData& Data, TArray<int64>& List, int64 Topic)
{
    for (int32 I = 0; I < List.Num(); ++I)
    {
        if (List[I] == Topic) return;
        if (CompareTopics(Data, List[I], Topic)) { List.Insert(Topic, I); return; }
    }
    List.Add(Topic);
}

// ---- the topic list: TopicMenuController::BuildMenuTopics 0x0083ed50 (abFlag = false: the persuasion topics 0xFD / 0x118 are skipped)
void FNvConversation::BuildTopicList(const TArray<int64>& Topics, bool bChoice, int64 PrevTopic, TArray<FNvTopicEntry>& Out)
{
    Out.Reset();
    const bool bDumb = PlayerDumb(), bNoRumors = HasNoRumors();
    bool bStateChanged = false;
    auto InList = [&Out](const FNvTopicEntry& E) { for (const FNvTopicEntry& X : Out) if (X.Topic == E.Topic && X.Info == E.Info) return true; return false; };
    for (int64 TopicId : Topics)
    {
        const FTopicData* T = Data.Topic(TopicId);
        if (!T) continue;
        if (TopicId == 0xFD || TopicId == 0x118) continue;                                 // TESTopic_IsPersuasion 0x0083de60
        const uint8 State = (T->T.TopicFlags & 0x10) ? 1 : ((T->T.TopicFlags & 0x20) ? 3 : 2);   // TESTopic_GetDummyNodeState 0x0083f0d0
        if (bDumb) { if (State == 3) continue; } else if (State == 1) continue;
        if (T->IsRumors() && !bNoRumors)                                                   // the speaker's stored rumor (ExtraInfoGeneralTopic) is listed first, once
        {
            if (const int64* Stored = Mem.RumorInfo.Find(SpeakerRef))
                if (!bStateChanged)
                {
                    const FInfoData* SI = Data.Info(*Stored); FNvTopicEntry SE;
                    if (SI && MakeEntry(SE, SI->I.Quest, TopicId, *SI, false) && !InList(SE)) Out.Add(SE);
                    bStateChanged = true;
                }
        }
        bool bDeferred = false;
        const FInfoData* I = FindMatching(TopicId, false, PrevTopic, bDeferred);
        if (!I) continue;
        bool bSave = false, bCreate = true;
        if (T->IsRumors()) { if (!bStateChanged && !bNoRumors) bSave = true; else bCreate = false; }
        FNvTopicEntry E; const bool bMade = bCreate && MakeEntry(E, I->I.Quest, TopicId, *I, bDeferred);   // MakeEntry false = the game's HasCur() false (no response with text)
        if (bMade && !InList(E)) Out.Add(E);
        if (bSave && bMade && !I->Has(NvDlg::FSayOnce) && !bDryRun) Mem.RumorInfo.Add(SpeakerRef, I->Id);   // ExtraDataList_SetInfoGeneralTopic
    }
    if (!bChoice)                                                                          // SortItems(CompareTopicPrioritiesDescending 0x0083f110); the body of SortItems is not readable: stable, highest first
        Algo::StableSort(Out, [this](const FNvTopicEntry& A, const FNvTopicEntry& B)
        {
            const FTopicData* TA = Data.Topic(A.Topic); const FTopicData* TB = Data.Topic(B.Topic);
            return (TA ? TA->T.Priority : 0.f) > (TB ? TB->T.Priority : 0.f);
        });
}

// TESTopic_GetMatchingFollowUpInfo 0x0061af30 (testopic_decl_variant.cpp), called by DialogMenu::BeginDialogueResponse with filter = false and no history: walks the
// INFO's follow-up list (TCFU); an entry counts when its own quest is running and its conditions pass, say-once-a-day and validity pass; the random / random-end /
// stop rules are those of FindMatchingTopicInfo.
const FInfoData* FNvConversation::FindFollowUp(const FInfoData& From)
{
    TArray<const FInfoData*> Random; bool bStop = false;
    for (int64 Id : From.I.FollowUp)
    {
        if (bStop) break;
        const FInfoData* D = Data.Info(Id); if (!D) continue;
        const int64 Quest = D->I.Quest;
        if (!Quest || !Game.Script.Quest(Quest).bRunning) continue;
        { bool bD = false; if (!CondsPass(Data.Quest(Quest).Cond, bD)) continue; }
        if (D->Has2(NvDlg::F2SayOnceADay) && SaidOnADay(*D)) continue;
        bool bDef = false;
        if (!InfoValid(*D, bDef)) continue;
        if (D->Has(NvDlg::FRandomEnd)) bStop = true;
        if (Random.IsEmpty() && !D->Has(NvDlg::FRandom)) return D;
        if (!D->Has(NvDlg::FRandom)) break;
        Random.Add(D);
    }
    if (Random.IsEmpty()) return nullptr;
    const int32 Pick = Game.Script.Random.RandRange(0, Random.Num() - 1);                  // DialogueRandom() % n + 1 over the head-inserted list
    return Random[Random.Num() - 1 - Pick];
}

// A challenge roll, TopicMenuController::CheckTopicInfoChance 0x0083e850: chance = ComputeWeightedValue; roll = DialogueRandom() % 100; roll >= chance fails.
// Fail: misc stat 31, the INFO is marked said (and removed from the list when say-once / say-once-a-day); the failure topic's INFO answers and the player goes
// back to the same list. Pass: the XP is stored for DialogMenu::HandleSelection, which rewards it and counts misc stat 12. False = no chance known (not rolled).
bool FNvConversation::RollChallenge(const FInfoData& D, bool& bFailed, int32& Xp)
{
    bFailed = false; Xp = 0;
    const int32 Chance = ChancePercent(D);
    if (Chance < 0) { ScriptEffects.Add(TEXT("speech challenge not rolled: the speaker's disposition is not ported (see the unproven list)")); return false; }
    const int32 Roll = Game.Script.Random.RandRange(0, 99);
    if (Roll >= Chance) { bFailed = true; ScriptEffects.Add(FString::Printf(TEXT("speech challenge FAILED (roll %d, chance %d%%)"), Roll, Chance)); return true; }
    uint32 Level = D.I.SpeechChallenge.IsSet() ? D.I.SpeechChallenge.GetValue() : 0; if (Level == 0) Level = 1;
    Xp = ChallengeXp(Game, int32(Level));
    ScriptEffects.Add(FString::Printf(TEXT("speech challenge passed (roll %d, chance %d%%), XP %d"), Roll, Chance, Xp));
    return true;
}

// HandleSelection 0x007624f0: a passed challenge rewards its XP (PlayerCharacter::RewardXP = the RewardXP command: adds to the experience value) and counts
// misc stat 12; a skill check (condition function 14 on the INFO) counts 12 when met and 31 when not met and the INFO was unsaid.
void FNvConversation::CountChoice(const FInfoData& D, bool bChallenge, int32 Xp, bool bWasNew)
{
    if (bDryRun) return;
    if (bChallenge)
    {
        if (Xp > 0) { Game.Player().ValueBase.FindOrAdd(NvAv::ExperiencePoints) += float(Xp); Game.Changed(NvPlayerRef, ENvRefChange::Value); }
        Game.PCMiscStats.FindOrAdd(12) += 1;
    }
    else if (D.I.KnamActorValueOrPerk)
        for (const FNvCondition& C : D.Cond)
            if (C.Function == 14)
            {
                if (PlayerAv(int32(C.Param1Raw)) < int32(C.Value)) { if (bWasNew) Game.PCMiscStats.FindOrAdd(31) += 1; }
                else Game.PCMiscStats.FindOrAdd(12) += 1;
                break;
            }
}

// DialogMenu::HandleSelection 0x007624f0 + TopicMenuController::CheckTopicInfoChance 0x0083e850
bool FNvConversation::Choose(int32 Index)
{
    if (Phase != ENvDlgState::Choosing || !TopicList.IsValidIndex(Index)) return false;
    FNvTopicEntry E = TopicList[Index];
    const FInfoData* D = Data.Info(E.Info);
    if (!D) return false;
    bFailedChallenge = false;
    int32 Xp = 0;
    if (E.bChallenge && !E.bRefusal)
    {
        bool bFailed = false;
        if (!RollChallenge(*D, bFailed, Xp)) return false;                                 // no chance known: the choice is refused, nothing changes
        PreviousTopic = E.Topic;
        if (bFailed)
        {
            if (!bDryRun) Game.PCMiscStats.FindOrAdd(31) += 1;
            MarkSaid(*D);                                                                  // MarkAsRefusal() on the failed INFO
            const int64 FailTopic = Data.StockTopic(TEXT("SpeechChallengeFailure"));
            bool bDef = false;
            const FInfoData* F = FailTopic ? FindMatching(FailTopic, false, E.Topic, bDef) : nullptr;
            if (F)
            {
                FNvTopicEntry FE;
                if (MakeEntry(FE, F->I.Quest, FailTopic, *F, false))
                {
                    TArray<FNvTopicEntry> Keep = TopicList;
                    if (D->Has(NvDlg::FSayOnce) || D->Has2(NvDlg::F2SayOnceADay)) Keep.RemoveAt(Index);   // the failed option goes
                    ListStack.Add(Keep);
                    bFailedChallenge = true;
                    Start(FE);
                    return true;
                }
            }
            return true;                                                                   // no failure line: the list stays
        }
    }
    PreviousTopic = E.Topic;
    CountChoice(*D, E.bChallenge && !E.bRefusal, Xp, !E.bSeen);
    Start(E);
    return true;
}

static FNvUnproven U_FollowUpFail(TEXT("Dialogue"), TEXT("failure line of a speech challenge reached through a follow-up INFO"),
    TEXT("searched: dialogmenu.cpp 0x00762ff0 (the failed follow-up swaps in the selected topic through ShouldSkipTopic = CheckTopicInfoChance and pDialogueItem->GetSelectedTopic); the failed follow-up only counts the stat and stops the chain here, the failure topic's line is not played"));
// DialogMenu::BeginDialogueResponse 0x00762ff0, the else branch (the lines of the INFO are all spoken): the end script runs, then a follow-up INFO continues
// at once (a challenge follow-up is rolled like a picked one; an unrollable one ends the chain); else the next topic list is built or the menu closes.
bool FNvConversation::Continue()
{
    if (Phase == ENvDlgState::Closed || Phase == ENvDlgState::Idle) return false;
    if (Phase == ENvDlgState::Choosing) return true;
    const FInfoData* Last = Data.Info(LastInfo);
    const bool bGoodbyeInfo = Last && Last->Has(NvDlg::FGoodbye);
    if (Last && !bEndScriptDone)
    {
        bEndScriptDone = true;
        RunScript(*Last, 1);
        if (!bGoodbyeInfo && GoodbyeState != EGoodbye::Force)
            if (const FInfoData* Fu = FindFollowUp(*Last))
            {
                FNvTopicEntry FE;
                if (MakeEntry(FE, CurEntry.Quest, CurEntry.Topic, *Fu, false))
                {
                    bool bFailedFu = false; int32 Xp = 0; bool bOk = true;
                    if (FE.bChallenge) bOk = RollChallenge(*Fu, bFailedFu, Xp);
                    if (bOk && bFailedFu) { if (!bDryRun) Game.PCMiscStats.FindOrAdd(31) += 1; MarkSaid(*Fu); }
                    else if (bOk) { CountChoice(*Fu, FE.bChallenge, Xp, !FE.bSeen); Start(FE); return true; }
                }
            }
    }
    if (bFailedChallenge && ListStack.Num())                                             // m_bControllerFlag: back to the list the challenge came from
    {
        TopicList = ListStack.Pop(); bFailedChallenge = false;
        if (TopicList.Num()) { Phase = ENvDlgState::Choosing; return true; }
    }
    // UpdateTopicList 0x0083ec30
    if (Last) AddTopics(*Last);
    if (GoodbyeState == EGoodbye::InDialogue && !bGoodbyeInfo)
    {
        const FInfoData* Cur = Data.Info(CurEntry.Info);
        if (CurEntry.bChoice && Cur)
            BuildTopicList(Cur->I.LinkTo, true, CurEntry.Topic, TopicList);
        else
        {
            TSet<int64> All = Game.KnownTopics; All.Append(DryTopics);
            TArray<int64> Known;                                                            // the player's topic list: AddTopicToList order (priority, then the compare above)
            for (int64 T : All) AddTopicToList(Data, Known, T);
            BuildTopicList(Known, false, CurEntry.Topic, TopicList);
        }
        if (TopicList.Num()) { Phase = ENvDlgState::Choosing; return true; }
        GoodbyeState = EGoodbye::InvalidChoiceList;                                         // "Invalid choice list encountered. Closing menu..."
    }
    CloseNow();
    return false;
}

void FNvConversation::CloseNow()
{
    if (Phase == ENvDlgState::Closed) return;
    // port: 0x00762160 LocalDialogMenu::Close part (the speaker's package): the speaker's Actor_EndDialogue (vtable +0x288), then, not in combat, the forced re-check (process +0x24);
    //   then the speaker's and the player's dialogue head-track targets are cleared with restore (vtable +0x650(true), the speaker after the re-check, the player last);
//   after a forced-goodbye / invalid-list end script, the re-check again. Left out: UpdateCurrentPackage after it (not read), UpdateActorProcess.
    if (!bDryRun)
    {
        NvEndDialogue(Game, SpeakerRef); if (!Game.Ref(SpeakerRef).bInCombat) NvRecheckPackage(Game, SpeakerRef, true);
        if (Game.Ref(SpeakerRef).BaseSig == TEXT("NPC_") || Game.Ref(SpeakerRef).BaseSig == TEXT("CREA")) NvClearHeadTrack(Game, SpeakerRef, 4, true);
        NvClearHeadTrack(Game, NvPlayerRef, 4, true);
    }
    // Close() 0x00762160: an INFO whose end script has not run yet runs it now (not for goodbye infos, which ran it above)
    if (const FInfoData* Last = Data.Info(LastInfo)) if (!bEndScriptDone)
    {
        bEndScriptDone = true; RunScript(*Last, 1); AddTopics(*Last);
        if (!bDryRun && (GoodbyeState == EGoodbye::Force || GoodbyeState == EGoodbye::InvalidChoiceList) && !Game.Ref(SpeakerRef).bInCombat) NvRecheckPackage(Game, SpeakerRef, true);
    }
    Phase = ENvDlgState::Closed;
    if (!bDryRun && Game.MenuModeCode == 1009) Game.MenuModeCode = 0;   // the menu leaves the stack (a menu its end script opened stays on top)
    if (!bDryRun) NvDialogueEvents().OnConversationEnd.Broadcast(SpeakerRef);
}

void FNvConversation::End() { CloseNow(); }

// Say / SayTo / barks: the first INFO of the topic that passes, begin script run, line broadcast with its voice file.
int64 FNvConversation::SayTopic(int64 TopicId, TArray<FNvLine>* Out, bool bRunScripts)
{
    bool bDef = false;
    const FInfoData* D = FindMatching(TopicId, false, 0, bDef);
    if (!D) return 0;
    const FTopicData* T = Data.Topic(TopicId);
    if (bRunScripts) { RunScript(*D, 0); RunScript(*D, 1); }
    MarkSaid(*D);
    FillLines(*D, T);
    if (Out) *Out = CurLines;
    Game.LastDialogueSpeaker = SpeakerRef;
    Game.OnSay.Broadcast(SpeakerRef, D->Id, CurLines.Num() ? CurLines[0].VoicePath : FString());
    return D->Id;
}

int64 NvSayTopic(UNvGame& Game, int64 SpeakerRef, int64 TopicId, int64 ListenerRef, TArray<FNvLine>* OutLines, bool bRunScripts)
{
    FNvConversation C(Game, SpeakerRef, ListenerRef ? ListenerRef : NvPlayerRef);
    return C.SayTopic(TopicId, OutLines, bRunScripts);
}

int64 NvStockTopic(UNvGame& Game, const TCHAR* EditorId) { return NvDlg::DataFor(*Game.Reader).StockTopic(EditorId); }

// port: 0x008a20d0 Actor_SpeakSoundFunction part: when a line starts, the speaker plays its speaker idle (a6, through its process) and an actor
//   listener plays the listener idle (a7). Left out: the voice / lip (UE side), the combat flag passed to the idle, the listener's "no package path"
//   case with no idle, the callers' arguments (a virtual call, not traced: the a6 / a7 = SNAM / LNAM pairing is from the response record).
void NvSpeakIdles(UNvGame& Game, int64 SpeakerRef, int64 ListenerRef, const FNvLine& Line)
{
    // src: Actor_SpeakSoundFunction 0x008a20d0: the speaker / listener idle goes through the process (HighProcess::StartIdleAnimation 0x008dab40, NvStartIdleAnimation):
    //   an idle still playing is not started again (VCG01: stage 30 PlayIdle VCG01DocGiveMirror, then INFO 00104BF8's speaker idle is the same idle: one hand-over, not two)
    // + port: 0x008a20d0 part: the speaker: when a6 (the speaker idle) or a13 is set, StartIdleAnimation(speaker, a6, (a6 != 0) + 2, ...): with no speaker idle that is the
    //   AUTO pick of the idle tree (Doc's seated talk idles SitChairTalkD / A in the real game's log). a13 comes from HighProcess::UpdateDialogue 0x008dbe30 (bLipSyncQ): true,
    //   false when the current package has idle animations (TESPackage +0x34, getter 0x005f36f0: the field PickPackageIdles 0x00929960 reads) or the run-once package has type 0x1a.
    //   The listener: an actor target plays a7 (the listener idle), or the AUTO pick when its current package has no idle animations (same getter).
    //   Left out: the run-once package test (the run-once list is not kept: U_PackagePick).
    extern bool NvStartIdleAnimation(UNvGame&, int64, int64);
    extern bool NvPackageHasIdles(UNvGame&, int64);
    const bool bA13 = SpeakerRef && !NvPackageHasIdles(Game, Game.Ref(SpeakerRef).CurrentPackage);
    if (SpeakerRef && (Line.SpeakerIdle || bA13)) NvStartIdleAnimation(Game, SpeakerRef, Line.SpeakerIdle);
    if (ListenerRef && ListenerRef != SpeakerRef && (Line.ListenerIdle || !NvPackageHasIdles(Game, Game.Ref(ListenerRef).CurrentPackage))) NvStartIdleAnimation(Game, ListenerRef, Line.ListenerIdle);
}


// ---- hosting the menu: a Slate widget over the game viewport (keyboard and mouse pick). NEVER SEEN ON SCREEN: the check runs -nullrhi.
#if NV_MENU_SLATE
#include "Widgets/SCompoundWidget.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Engine.h"
#include "Framework/Application/SlateApplication.h"
#include "Containers/Ticker.h"

class SNvDialogueHost : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SNvDialogueHost) {}
    SLATE_END_ARGS()
    UNvGame* Game = nullptr; TSharedPtr<FNvDialogueMenu> DM;
    int32 Line = 0; double LineEnds = 0; FTSTicker::FDelegateHandle TickHandle;

    void Construct(const FArguments&) {}
    virtual bool SupportsKeyboardFocus() const override { return true; }
    ~SNvDialogueHost() { FTSTicker::GetCoreTicker().RemoveTicker(TickHandle); }

    void Start(UNvGame& G, TSharedPtr<FNvDialogueMenu> M)
    {
        Game = &G; DM = M; ChildSlot[ DM->Hud.MakeWidget() ];   // SNvHudWidget: the game's fonts, textures and own-alpha rule
        TickHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateSP(this, &SNvDialogueHost::OnTick), 0.1f);
        ShowLine();
    }
    bool OnTick(float)
    {
        FNvConversation* C = Game ? NvActiveConversation(*Game) : nullptr;
        if (!C) { Remove(); return false; }
        // port: 0x00764200 DialogMenu::SetActive part: a menu opened over the talk (the Reflectron, a message box, the pause menu) pauses it, saving where it is;
        //   when that menu closes the talk goes on from there. port: 0x00762950 LocalDialogMenu::UpdateDialog part: nothing moves on while paused (bPaused).
        //   Left out: the voice pause (U_TalkVoicePause). Not followed: the caller of 0x00764200 (here: any menu over the talk, MenuModeCode not 0 and not the talk's own 1009).
        const bool bOver = Game->MenuModeCode != 0 && Game->MenuModeCode != 1009; const double Now = FPlatformTime::Seconds();
        if (bOver != bPaused) { bPaused = bOver; if (bOver) LineLeft = LineEnds - Now; else LineEnds = Now + LineLeft; }
        if (bPaused) return true;
        if (C->State() == ENvDlgState::Speaking && Now > LineEnds) Advance();   // the line is over (voice length, else a reading time)
        return true;
    }
    bool bPaused = false; double LineLeft = 0;
    void ShowLine()
    {
        FNvConversation* C = Game ? NvActiveConversation(*Game) : nullptr;
        if (!C || !DM) return;
        DM->Fill(*C, Line);
        if (C->State() == ENvDlgState::Speaking && C->Lines().IsValidIndex(Line))
        {
            const FNvLine& L = C->Lines()[Line];
            Game->OnSay.Broadcast(C->Speaker(), L.Info, L.VoicePath);                   // UNvSoundPlayer plays it
            NvSpeakIdles(*Game, C->Speaker(), NvPlayerRef, L);
            double Sec = 2.0 + L.Text.Len() * 0.04;
            if (L.bVoiceFound && NvVoiceSeconds) { const float V = NvVoiceSeconds(L.VoicePath); if (V > 0.f) Sec = V + 0.4; }   // the length from the .ogg's last page: no decode on the game loop
            LineEnds = FPlatformTime::Seconds() + Sec;
        }
        DM->HighlightRow(0);
    }
    void Advance()
    {
        FNvConversation* C = Game ? NvActiveConversation(*Game) : nullptr;
        if (!C) { Remove(); return; }
        if (C->State() == ENvDlgState::Speaking)
        {
            // port: 0x00762950 LocalDialogMenu::UpdateDialog part (eLoadSpeech, call at 0x00762cf4): the line is left -> the speaker's MobileObject_StopCurrentDialogue (its voice stops)
            Game->StopSay(C->Speaker());
            if (++Line < C->Lines().Num()) { ShowLine(); return; }
            Line = 0;
            if (!C->Continue()) { NvEndConversation(*Game); Remove(); return; }
            ShowLine();
        }
    }
    void Pick(int32 Index)
    {
        FNvConversation* C = Game ? NvActiveConversation(*Game) : nullptr;
        if (!C || C->State() != ENvDlgState::Choosing) return;
        if (C->Choose(Index)) { Line = 0; ShowLine(); }
    }
    void Remove()
    {
        if (GEngine && GEngine->GameViewport) GEngine->GameViewport->RemoveViewportWidgetContent(SharedThis(this));
        FTSTicker::GetCoreTicker().RemoveTicker(TickHandle);
    }
    virtual FReply OnKeyDown(const FGeometry&, const FKeyEvent& E) override
    {
        FNvConversation* C = Game ? NvActiveConversation(*Game) : nullptr;
        if (!C) return FReply::Unhandled();
        const FKey K = E.GetKey();
        if (K == EKeys::Escape) { NvEndConversation(*Game); Remove(); return FReply::Handled(); }
        if (C->State() == ENvDlgState::Speaking) { if (K == EKeys::Enter || K == EKeys::SpaceBar || K == EKeys::LeftMouseButton) { Advance(); return FReply::Handled(); } return FReply::Unhandled(); }
        const int32 N = C->Topics().Num();
        if (K == EKeys::Up || K == EKeys::W) { DM->HighlightRow((DM->Highlight + N - 1) % FMath::Max(N, 1)); return FReply::Handled(); }
        if (K == EKeys::Down || K == EKeys::S) { DM->HighlightRow((DM->Highlight + 1) % FMath::Max(N, 1)); return FReply::Handled(); }
        if (K == EKeys::Enter || K == EKeys::SpaceBar) { Pick(DM->Highlight); return FReply::Handled(); }
        const FString Name = K.GetFName().ToString();
        if (Name.Len() == 1 && Name[0] >= TEXT('1') && Name[0] <= TEXT('9') && Name[0] - TEXT('1') < N) { Pick(Name[0] - TEXT('1')); return FReply::Handled(); }
        return FReply::Unhandled();
    }
    // the row under the mouse: the item tiles' summed x / y, same mapping as SNvHudWidget::OnPaint (virtual height -> widget height, centred)
    int32 RowAt(const FGeometry& Geo, const FPointerEvent& E) const
    {
        FNvConversation* C = Game ? NvActiveConversation(*Game) : nullptr;
        if (!C || !DM || C->State() != ENvDlgState::Choosing) return INDEX_NONE;
        const FVector2f Local = FVector2f(Geo.AbsoluteToLocal(E.GetScreenSpacePosition())), Size = FVector2f(Geo.GetLocalSize());
        const float Scale = Size.Y / FMath::Max(DM->Hud.ScreenH(), 1.f), OffX = (Size.X - DM->Hud.ScreenW() * Scale) * 0.5f;
        for (int32 I = 0; I < DM->Items.Num() && I < C->Topics().Num(); ++I)
        {
            FNvTile* T = DM->Items[I]; if (!T) continue;
            const FVector2f SP = T->ScreenPos(); const float X = SP.X, Y = SP.Y;   // GetTotalFloat 0x00a013d0
            const float W = T->GetFloat(NvT::Width), H = T->GetFloat(NvT::Height);
            if (Local.X >= OffX + X * Scale && Local.X <= OffX + (X + W) * Scale && Local.Y >= Y * Scale && Local.Y <= (Y + H) * Scale) return I;
        }
        return INDEX_NONE;
    }
    virtual FReply OnMouseMove(const FGeometry& Geo, const FPointerEvent& E) override
    {
        const int32 I = RowAt(Geo, E);
        if (I != INDEX_NONE && DM) DM->HighlightRow(I);
        return FReply::Unhandled();
    }
    virtual FReply OnMouseButtonDown(const FGeometry& Geo, const FPointerEvent& E) override
    {
        FNvConversation* C = Game ? NvActiveConversation(*Game) : nullptr;
        if (!C || E.GetEffectingButton() != EKeys::LeftMouseButton) return FReply::Unhandled();
        if (C->State() == ENvDlgState::Speaking) { Advance(); return FReply::Handled(); }
        const int32 I = RowAt(Geo, E);
        if (I != INDEX_NONE) Pick(I);
        return FReply::Handled();
    }
};

static TMap<const UNvGame*, TSharedPtr<SNvDialogueHost>>& Hosts() { static TMap<const UNvGame*, TSharedPtr<SNvDialogueHost>> M; return M; }
static void OpenMenu(UNvGame& Game)
{
    if (IsRunningCommandlet() || !GEngine || !GEngine->GameViewport || !FSlateApplication::IsInitialized()) return;
    static TSharedPtr<FNvDialogueMenu> DM;
    if (!DM) { DM = MakeShared<FNvDialogueMenu>(); FString E; if (!DM->Load(*Game.Reader, E)) { UE_LOG(LogTemp, Warning, TEXT("dialogue menu: %s"), *E); DM.Reset(); return; } }
    TSharedRef<SNvDialogueHost> H = SNew(SNvDialogueHost);
    Hosts().Add(&Game, H);
    GEngine->GameViewport->AddViewportWidgetContent(H, 60);
    H->Start(Game, DM);
    FSlateApplication::Get().SetKeyboardFocus(H);
}
#else
static void OpenMenu(UNvGame&) {}
#endif

// ---- the seams
static TMap<const UNvGame*, TSharedPtr<FNvConversation>>& Active() { static TMap<const UNvGame*, TSharedPtr<FNvConversation>> M; return M; }

bool NvStartConversation(UNvGame& Game, int64 SpeakerRef)
{
    if (!Game.Reader || !SpeakerRef) return false;
    // port: 0x00761a20 LocalDialogMenu::Create part (the speaker's package): unless the speaker runs a talk package aimed at the player (type 28, Actor_GetCurrentTarget =
    //   the player), an actor speaker not in combat (vtable +0x274) ends its interrupt package (0x00881680, false) (exe bytes 0x00761c15..0x00761c7d); after the topics
    //   (TopicMenuController::Initialize = Begin) the speaker's process step + 2 (+0x288, exe bytes 0x00761d9c). Left out: a speaker in combat stops moving first (StopMoving), the dialogue FOV (DAT_011a008c), Show1stPerson + PlayerCharacter_FocusOnActor 0x00953060 (the camera turn), the depth-of-field modifier.
    const bool bActor = Game.Ref(SpeakerRef).BaseSig == TEXT("NPC_") || Game.Ref(SpeakerRef).BaseSig == TEXT("CREA");
    if (bActor && !NvHasTalkPackageWithPlayer(Game, SpeakerRef))
    {
        if (!Game.Ref(SpeakerRef).bInCombat) NvEndInterruptPackage(Game, SpeakerRef, false);
        // port: 0x008b2170 (Character vtable +0x280, the speaker's conversation start; Create passes (player, 0, 0, link true, force false, optional true, ...)) part: with link
        //   the speaker clears its actor head-track target with restore (+0x644(1)) and looks at the player (+0x634, slot 4), the player the same toward the speaker.
        //   todo: its talk package (type 28 with the player: ctor 0x009edd80, location = the speaker, radius + DAT_011ccf38, target the player, CopyAllFlags of the current
        //   package, SetFlag100000(!link)) and the process action; the processes do not run while the menu is up, Close ends it (Actor_EndDialogue).
        NvClearHeadTrack(Game, SpeakerRef, 1, true); NvSetHeadTrack(Game, SpeakerRef, 4, NvPlayerRef);
        NvClearHeadTrack(Game, NvPlayerRef, 1, true); NvSetHeadTrack(Game, NvPlayerRef, 4, SpeakerRef);
    }
    // port: 0x00761a20 LocalDialogMenu::Create part (the menu stack): Menu::SetTileMenu 0x00a1dc70 (abDontAddToStack false) puts the menu on the stack before the topics
    //   are made, as its stackingtype is 102 (src: Fallout - Misc.bsa menus\dialog\dialog_menu.xml <stackingtype> &no_click_past; = 102), and the first entry sets menu
    //   mode (PushMenuStackEntry 0x00714d90, +0xc = 3). So MenuMode 1009 (GetMenuModeValue 0x0059c380) is true from the greeting's result script on, GameMode blocks stop
    //   (Script_GameMode 0x005c42a0), and the HUD takes state 6. Left out: the stack (one MenuModeCode: a menu already up stays on top; UNvGame::Advance gives 1009 back).
    const bool bPushed = Game.MenuModeCode == 0; if (bPushed) Game.MenuModeCode = 1009;   // src: Create looks itself up as Tile::FindMenuById(1009)
    TSharedPtr<FNvConversation> C = MakeShared<FNvConversation>(Game, SpeakerRef);
    FString Err;
    if (!C->Begin(&Err)) { if (bPushed && Game.MenuModeCode == 1009) Game.MenuModeCode = 0; UE_LOG(LogTemp, Display, TEXT("dialogue: %s"), *Err); return false; }
    if (bActor) NvAdvancePackage(Game, SpeakerRef, 2);
    Active().Add(&Game, C);
    NvDialogueEvents().OnConversationBegin.Broadcast(SpeakerRef);
    OpenMenu(Game);
    return true;
}
FNvConversation* NvActiveConversation(UNvGame& Game) { TSharedPtr<FNvConversation>* P = Active().Find(&Game); return P && (*P)->State() != ENvDlgState::Closed ? P->Get() : nullptr; }
void NvEndConversation(UNvGame& Game) { if (TSharedPtr<FNvConversation>* P = Active().Find(&Game)) { (*P)->End(); Active().Remove(&Game); } }

// ================================================================================================================================
// The dialogue menu: menus/dialog/dialog_menu.xml through the tile system
// ================================================================================================================================
// Tiles the game's DialogMenu code writes (dialogmenu.cpp): m_pTiles[1] = DM_SpeakerNameLabel (id 1) string, m_pTiles[2] = DM_SpeakerText (id 2) string
// (BeginDialogueResponse 0x00762ff0), m_pTiles[3] = DM_TopicList (id 3) with one DM_TopicTemplate item per topic (LoadTopicsList 0x007638b0: string, list
// index 0xFAC, _line_alpha 255 / 128), and on the menu tile the user traits _DialogVisible, _ShowingText, _ShowSubtitles (Create 0x00761a20).
bool FNvDialogueMenu::Load(UNvGameReader& Reader, FString& Error)
{
    const FNvMenuClass* Cls = nullptr;
    for (const FNvMenuClass& C : NvMenuTable::Classes()) if (FCString::Strcmp(C.Name, TEXT("DialogMenu")) == 0) { Cls = &C; break; }
    if (!Cls || !*Cls->Xml) { Error = TEXT("no DialogMenu row in the menu class table"); return false; }
    Hud.bOwnAlpha = true;   // each tile draws with its own alpha (see FNvHud::bOwnAlpha): the list box and its rows are alpha 0 with visible text inside
    if (!Hud.Load(Reader, 1280.f, 720.f, Error, Cls->Xml)) return false;   // globals.xml + dialog_menu.xml
    Root = Hud.System().FindMenu(TEXT("DialogMenu"));
    if (!Root) Root = Hud.MenuTile();
    if (!Root) { Error = TEXT("dialog_menu.xml gave no menu tile"); return false; }
    static const TCHAR* const Need[] = { TEXT("DM_SpeakerNameLabel"), TEXT("DM_SpeakerText"), TEXT("DM_TopicList") };
    for (const TCHAR* N : Need) if (!Tile(N)) { Error = FString::Printf(TEXT("tile %s is missing"), N); return false; }
    // src: DialogMenu::Create 0x00761a20 (dialogmenu.cpp:428-430): after m_kResponseListBox.Initialize, the list's lb_scrollbar gets Set(0xFA2 y, 40) and its
    // lb_highlight_box Set(0xFA1 x, 40) and Set(0xFB1 width, 960) (trait ids 4002 / 4001 / 4017 = y / x / width in NvMenu.h).
    if (FNvTile* List = Tile(TEXT("DM_TopicList")))
    {
        Hud.System().SetNumber(List->FindChildByName(TEXT("lb_scrollbar")), TEXT("y"), 40.f, &Stats);
        FNvTile* Box = List->FindChildByName(TEXT("lb_highlight_box"));
        Hud.System().SetNumber(Box, TEXT("x"), 40.f, &Stats);
        Hud.System().SetNumber(Box, TEXT("width"), 960.f, &Stats);
    }
    return true;
}

static FNvUnproven U_DlgListScroll(TEXT("Dialogue"), TEXT("dialogue topic list: scroll reset (_height = menu _ScrollbarHeight, _current_value 0) and the speech-challenge-failure look of a disabled row"),
    TEXT("searched: dialogmenu.cpp LoadTopicsList 0x007638b0 lines 334-340 (the target tile is read through a mis-typed accessor of m_kResponseListBox, so which tile gets the two traits is unknown) and SetSpeechChallengeFailure_0071aa60 (not ported)"));

FNvTile* FNvDialogueMenu::Tile(const TCHAR* Name) const { return Root ? Root->FindChildByName(Name) : nullptr; }

// ListBox_ItemChange_UpdateHighlightBoxPos 0x0071a740: the list's _highlight_y follows the item's y and _selected_height its height (the box in list_box.xml
// is drawn there); the item gets mouseover 1, the old one 0 (as the character screens do). Not done: the speech-challenge-failure colour of the box sides.
void FNvDialogueMenu::HighlightRow(int32 I)
{
    FNvTile* List = Tile(TEXT("DM_TopicList"));
    if (Items.IsValidIndex(Highlight) && Items[Highlight]) Hud.System().SetNumber(Items[Highlight], TEXT("mouseover"), 0.f, &Stats);
    Highlight = I;
    FNvTile* It = Items.IsValidIndex(I) ? Items[I] : nullptr;
    if (!It || !List || It->GetFloat(NvT::Visible, 1.f) == 0.f) return;
    Hud.System().SetNumber(It, TEXT("mouseover"), 1.f, &Stats);
    Hud.System().SetNumber(List, TEXT("_highlight_y"), It->GetFloat(NvT::Y), &Stats);
    Hud.System().SetNumber(List, TEXT("_selected_height"), It->GetFloat(NvT::Height), &Stats);
}

void FNvDialogueMenu::Fill(FNvConversation& Conv, int32 LineIndex)
{
    Report.Reset();
    UNvGameReader* Reader = Conv.GameRef().Reader;
    FString Speaker;
    { FNvRecord R; FString E; if (Reader && Reader->ReadRecord(Conv.SpeakerBase(), R, E)) Speaker = R.Name; }   // src: DialogMenu::Create 0x00761a20 (dialogmenu.cpp:438): m_pTiles[1]->Set(string, speaker->GetFullName()); no editor-id fallback
    Hud.System().SetString(Tile(TEXT("DM_SpeakerNameLabel")), TEXT("string"), Speaker, &Stats);
    Hud.System().SetNumber(Root, TEXT("_ShowSubtitles"), NvIniNumber(TEXT("GamePlay"), TEXT("bDialogueSubtitles"), 1.0) != 0.0 ? 1.f : 0.f, &Stats);   // DialogMenu::Create 0x00761a20: bDialogueSubtitles || speaker->ShouldShowSubtitles() (the second part: U_Subtitles); code default 1 (exe static initialiser of bDialogueSubtitles:GamePlay); the start menu's Dialog Subtitles row writes it
    Hud.System().SetNumber(Root, TEXT("_DialogVisible"), 1.f, &Stats);
    Report += FString::Printf(TEXT("speaker name tile: '%s'\n"), *Speaker);
    if (Conv.State() == ENvDlgState::Speaking)
    {
        const TArray<FNvLine>& L = Conv.Lines();
        const FString Text = L.IsValidIndex(LineIndex) ? L[LineIndex].Text : FString();
        Hud.System().SetNumber(Root, TEXT("_ShowingText"), 1.f, &Stats);
        Hud.System().SetString(Tile(TEXT("DM_SpeakerText")), TEXT("string"), Text, &Stats);
        Report += FString::Printf(TEXT("subtitle tile: '%s'\n"), *Text);
    }
    else if (Conv.State() == ENvDlgState::Choosing)
    {
        Hud.System().SetNumber(Root, TEXT("_ShowingText"), 0.f, &Stats);
        FNvTile* List = Tile(TEXT("DM_TopicList"));
        const TArray<FNvTopicEntry>& T = Conv.Topics();
        for (int32 I = 0; I < T.Num(); ++I)
        {
            if (!Items.IsValidIndex(I)) Items.Add(Hud.System().InstantiateTemplate(List, TEXT("DM_TopicTemplate"), FString::Printf(TEXT("topic_%d"), I), Stats));
            FNvTile* It = Items[I]; if (!It) continue;
            Hud.System().SetString(It, TEXT("string"), T[I].Display(), &Stats);
            Hud.System().SetNumber(It, TEXT("listindex"), float(I), &Stats);
            Hud.System().SetNumber(It, TEXT("_line_alpha"), (!T[I].bSeen && !T[I].bDarkened) ? 255.f : 128.f, &Stats);   // LoadTopicsList 0x007638b0: 255 when m_bInfoHasBeenRead && !IsFlagSet() (unsaid and not always-darkened), else 128
            Hud.System().SetNumber(It, TEXT("visible"), 1.f, &Stats);
            FNvTile* Txt = It->FindChildByName(TEXT("ListItemText"));
            Report += FString::Printf(TEXT("topic_%d: text tile '%s' alpha %g (item visible %g)\n"), I, Txt ? *Txt->GetString(NvT::String) : TEXT("(no text tile)"), Txt ? Txt->GetFloat(NvT::Alpha, -1.f) : -1.f, It->GetFloat(NvT::Visible, -1.f));
        }
        for (int32 I = T.Num(); I < Items.Num(); ++I) if (Items[I]) Hud.System().SetNumber(Items[I], TEXT("visible"), 0.f, &Stats);
        float Total = 0, Top3 = 0;   // VLList::AccumulateTileHeight 0x007269d0 (the same rule as the character screens' lists): _y = the running total; a row with no height takes its text's height + _VerticalSpacing
        for (int32 I = 0; I < T.Num() && I < Items.Num(); ++I)
        {
            FNvTile* It = Items[I]; if (!It) continue;
            Hud.System().SetNumber(It, TEXT("_y"), Total, &Stats);
            float H = 0; for (FNvTile* C : It->Children) if (C->Type == NvT::Text) { H = C->GetFloat(NvT::Height) + It->GetFloat(NvMenuTable::AddUserTrait(TEXT("_VerticalSpacing"))); break; }
            Hud.System().SetNumber(It, TEXT("height"), H, &Stats); Total += H;
            if (I <= 2) Top3 += H;
        }
        if (List) Hud.System().SetFloat(*List->FindOrAdd(NvT::Height), Top3, false, &Stats);   // src: LoadTopicsList 0x007638b0 (dialogmenu.cpp:333): m_pTiles[3]->Set(0xFB0 height, sum of the first 3 rows' heights, false)
        if (List)
        {   // ScrollList::UpdateScrollTraits 0x007a6920 (the same rule as the character screens' lists): page count and scroll step for the scrollbar
            const float Box = List->GetFloat(NvT::Height); int32 Pages = 1;
            if (Total > 0.f && Box > 0.f && Total > Box) { Pages = FMath::Max(int32(T.Num() * (Total - Box) / Total) + 1, 2); Hud.System().SetNumber(List, TEXT("_scroll_delta"), (Total - Box) / (Pages - 1), &Stats); }
            Hud.System().SetNumber(List->FindChildByName(TEXT("lb_scrollbar")), TEXT("_number_of_items"), float(Pages), &Stats);
        }
    }
}

// ================================================================================================================================
// The check
// ================================================================================================================================

namespace
{
FString Trim(const FString& S, int32 N) { FString T = S.Replace(TEXT("\r"), TEXT(" ")).Replace(TEXT("\n"), TEXT(" ")); return T.Len() > N ? T.Left(N) + TEXT("...") : T; }
FString NameOf(UNvGameReader& R, int64 Id) { FNvRecord Rec; FString E; if (Id > 0 && R.ReadRecord(Id, Rec, E)) return Rec.Name.IsEmpty() ? Rec.EditorId : Rec.Name; return FString(); }

void WriteWav(const FString& Path, const FNvPcm& P)
{
    TArray<uint8> B; auto A32 = [&](uint32 V) { B.Append(reinterpret_cast<uint8*>(&V), 4); }; auto A16 = [&](uint16 V) { B.Append(reinterpret_cast<uint8*>(&V), 2); };
    const uint32 Data = uint32(P.Samples.Num() * 2);
    B.Append(reinterpret_cast<const uint8*>("RIFF"), 4); A32(36 + Data); B.Append(reinterpret_cast<const uint8*>("WAVEfmt "), 8); A32(16); A16(1); A16(uint16(P.Channels)); A32(uint32(P.Rate)); A32(uint32(P.Rate * P.Channels * 2)); A16(uint16(P.Channels * 2)); A16(16);
    B.Append(reinterpret_cast<const uint8*>("data"), 4); A32(Data); B.Append(reinterpret_cast<const uint8*>(P.Samples.GetData()), int32(Data));
    FFileHelper::SaveArrayToFile(B, *Path);
}

// The order the code used BEFORE the plugin replay (INFO chains rebuilt from PNAM, later-loaded heads first, quests as listed in the winning DIAL record plus the
// rest by id, then the priority sort). Kept only so the report can show what the replay changed for the greeting topic.
TArray<NvDlg::FQuestInfos> OldHeuristicOrder(NvDlg::FData& Data, int64 TopicId)
{
    TArray<NvDlg::FQuestInfos> Out; const NvDlg::FTopicData* T = Data.Topic(TopicId); if (!T) return Out;
    TMap<int64, TArray<int64>> ByQuest;
    for (const TPair<int64, TSharedPtr<NvDlg::FInfoData>>& P : Data.Infos) if (P.Value->Topic == TopicId) ByQuest.FindOrAdd(P.Value->I.Quest).Add(P.Key);
    TArray<int64> QuestOrder; for (const FTopic::FAdded& A : T->T.AddedQuests) QuestOrder.Add(A.Quest);
    TArray<int64> Extra; for (const TPair<int64, TArray<int64>>& QP : ByQuest) if (!QuestOrder.Contains(QP.Key)) Extra.Add(QP.Key); Extra.Sort(); QuestOrder.Append(Extra);
    auto Later = [](int64 A, int64 B) { const int64 LA = A >> 24, LB = B >> 24; return LA != LB ? LA > LB : A < B; };
    for (int64 Q : QuestOrder)
    {
        NvDlg::FQuestInfos& QI = Out.AddDefaulted_GetRef(); QI.Quest = Q;
        const TArray<int64>* Ids = ByQuest.Find(Q); if (!Ids) continue;
        TSet<int64> In; for (int64 I : *Ids) In.Add(I);
        TMap<int64, TArray<int64>> Next; TArray<int64> Heads, Tail;
        for (int64 Id : *Ids) { const NvDlg::FInfoData& D = *Data.Infos[Id]; if (!D.bHasPnam) Tail.Add(Id); else if (D.I.PreviousInfo == 0 || !In.Contains(D.I.PreviousInfo) || D.I.PreviousInfo == Id) Heads.Add(Id); else Next.FindOrAdd(D.I.PreviousInfo).Add(Id); }
        Heads.Sort(Later); for (TPair<int64, TArray<int64>>& P : Next) P.Value.Sort(Later);
        TSet<int64> Done; TFunction<void(int64)> Visit = [&](int64 Id) { if (Done.Contains(Id)) return; Done.Add(Id); QI.Infos.Add(Id); if (const TArray<int64>* K = Next.Find(Id)) for (int64 C : *K) Visit(C); };
        for (int64 H : Heads) Visit(H);
        for (int64 Id : *Ids) if (!Done.Contains(Id) && !Tail.Contains(Id)) Visit(Id);
        Tail.Sort(); for (int64 X : Tail) if (!Done.Contains(X)) { Done.Add(X); QI.Infos.Add(X); }
    }
    Algo::StableSort(Out, [&Data](const NvDlg::FQuestInfos& A, const NvDlg::FQuestInfos& B) { return Data.Quest(A.Quest).Priority > Data.Quest(B.Quest).Priority; });
    return Out;
}

struct FPluginVoice { int64 Responses = 0, WithText = 0, VoicedById = 0, RuleHit = 0, SpeakerInfos = 0, SpeakerExact = 0, SpeakerExactIn = 0, MissOwnVoice = 0, MissNoOwnVoice = 0, MissFileNowhere = 0; };

bool DialogueCheck(UNvGameReader& Reader, const FString& Params, FString& Report)
{
    const double T0 = FPlatformTime::Seconds();
    bool bPass = true; FString& O = Report;
    O += TEXT("NV DIALOGUE + SOUND CHECK\n\n");
    // ---------------------------------------------------------------- the game
    TStrongObjectPtr<UGameInstance> GI(NewObject<UGameInstance>());
    TStrongObjectPtr<UNvGame> GP(NewObject<UNvGame>(GI.Get()));
    UNvGame& G = *GP.Get(); G.Reader = &Reader;
    FString Err;
    if (!G.StartNewGame(Err)) { O += TEXT("FAIL: UNvGame::StartNewGame: ") + Err + TEXT("\n"); return false; }
    G.RunLog.bTrace = true;
    O += FString::Printf(TEXT("state: a real UNvGame (NvGame.cpp) was made and started with StartNewGame: %d quests known, %d running, game hour %.1f, player Int %d Speech %d.\n"), G.Script.Quests.Num(), [&] { int32 N = 0; for (auto& P : G.Script.Quests) if (P.Value->bRunning) ++N; return N; }(), G.GameHour, int32(G.Av(NvPlayerRef, NvAv::Intelligence)), int32(G.Av(NvPlayerRef, NvAv::Speech)));
    NvDlg::FData& Data = NvDlg::DataFor(Reader);
    O += FString::Printf(TEXT("dialogue index: %d topics, %d INFOs, %d notes. INFO order %s (%d 'previous info not found' cases while replaying the load); topics whose quest list TESTopic::SortQuests (quest priority, highest first) re-orders: %d.\n"), Data.Topics.Num(), Data.Infos.Num(), Data.BuildNotes.Num(), Data.bOrderFromPlugins ? TEXT("replayed from the plugin files") : TEXT("UNKNOWN (plugin files unreadable)"), Data.OrderWarnings, Data.TopicsWithChangedQuestOrder);
    if (!Data.bOrderFromPlugins) bPass = false;
    for (int32 I = 0; I < Data.BuildNotes.Num() && I < 5; ++I) O += TEXT("  note: ") + Data.BuildNotes[I] + TEXT("\n");
    O += TEXT("stock topics found by editor id: ");
    static const TCHAR* const Stock[] = { TEXT("GREETING"), TEXT("GOODBYE"), TEXT("INFOGENERAL"), TEXT("InfoRefusal"), TEXT("SpeechChallengeFailure"), TEXT("HELLO"), TEXT("Attack"), TEXT("Hit"), TEXT("Death"), TEXT("Flee"), TEXT("IdleChatter") };
    for (const TCHAR* S : Stock)
        O += FString::Printf(TEXT("%s=%08X "), S, uint32(Data.StockTopic(S)));
    O += TEXT("\n\n");

    // ---------------------------------------------------------------- (a) NPCs at game start
    O += TEXT("== (a) greeting, topics and unknown conditions for Doc Mitchell and the NPCs of the Goodsprings exterior 5x5 cells ==\n");
    O += TEXT("A preview (dry run): picks exactly as the game would at the start of a new game, runs no result script, changes no said flag, no player topic.\n");
    FNvRecord WorldRec; int64 WorldId = 0;
    if (Reader.ReadConfiguredWorld(WorldRec, Err)) WorldId = WorldRec.FormId;
    TArray<int64> Npcs; Npcs.Add(0x00104C0F);
    for (int64 Id : Reader.ListRecords(TEXT("ACHR")))
    {
        FNvRecord R; FRef Ref;
        if (!Reader.ReadRecord(Id, R, Err) || !NvReadRef(Reader, R, Ref, Err) || !Ref.HasTransform) continue;
        if (WorldId && R.WorldId && R.WorldId != WorldId) continue;
        if (R.CellId && R.WorldId == 0) continue;     // interiors
        const int32 GX = FMath::FloorToInt(Ref.Position.X / 4096.f), GY = FMath::FloorToInt(Ref.Position.Y / 4096.f);
        if (GX >= -19 && GX <= -15 && GY >= -3 && GY <= 1) Npcs.AddUnique(Id);
    }
    O += FString::Printf(TEXT("centre cell (-17,-1) = Goodsprings (GSSettler / GSPG / GSEasyPete stand in cells -18..-16, -1..0): %d NPCs (Doc Mitchell is in the interior 'Doc Mitchell's House').\n"), Npcs.Num());
    TMap<FString, int32> UnknownFn; int32 NoGreeting = 0, Greeted = 0, VoiceFound = 0, VoiceMissing = 0, ListsWith = 0;
    for (int64 RefId : Npcs)
    {
        FNvConversation C(G, RefId); C.bDryRun = true; FString E;
        const bool bOk = C.Begin(&E);
        const int64 Base = G.Ref(RefId).Base;
        FString Line = FString::Printf(TEXT("  %08X %-26s "), uint32(RefId), *Trim(NameOf(Reader, Base), 26));
        if (!bOk) { ++NoGreeting; O += Line + TEXT("NO GREETING chosen\n"); }
        else
        {
            ++Greeted;
            const FNvLine* L = C.Lines().Num() ? &C.Lines()[0] : nullptr;
            if (L) { if (L->bVoiceFound) ++VoiceFound; else ++VoiceMissing; }
            Line += FString::Printf(TEXT("greeting INFO %08X \"%s\"%s"), uint32(C.Current().Info), L ? *Trim(L->Text, 60) : TEXT(""), L ? (L->bVoiceFound ? TEXT(" [voice found]") : (L->VoicePath.IsEmpty() ? TEXT(" [no voice type]") : TEXT(" [voice file missing]"))) : TEXT(""));
            for (int32 Guard = 0; Guard < 8 && C.State() == ENvDlgState::Speaking; ++Guard) C.Continue();
            if (C.State() == ENvDlgState::Choosing) { ++ListsWith; Line += FString::Printf(TEXT("  topics(%d):"), C.Topics().Num()); for (int32 I = 0; I < C.Topics().Num() && I < 5; ++I) Line += TEXT(" \"") + Trim(C.Topics()[I].Display(), 28) + TEXT("\""); }
            else Line += TEXT("  topics: none (conversation ends)");
            O += Line + TEXT("\n");
        }
        for (const FString& F : C.UnknownFunctions) UnknownFn.FindOrAdd(F)++;
    }
    int32 TotalUnknown = 0; for (auto& P : UnknownFn) TotalUnknown += P.Value;
    O += FString::Printf(TEXT("summary: %d NPCs, %d got a greeting (%d none), %d first lines have a voice file, %d do not, %d offer a topic list after the greeting.\n"), Npcs.Num(), Greeted, NoGreeting, VoiceFound, VoiceMissing, ListsWith);
    O += FString::Printf(TEXT("conditions that came back \"unknown\" (a function the live state cannot answer yet), by function: "));
    if (UnknownFn.Num() == 0) O += TEXT("none"); for (auto& P : UnknownFn) O += FString::Printf(TEXT("%s x%d  "), *P.Key, P.Value);
    O += TEXT("\n(GetDisposition / HasFriendDisposition failing is not counted here: that is the game's own 'deferred' result, shown as a refusal.)\n");
    if (Greeted == 0) bPass = false;
    {   // what did the plugin replay change for the greeting pick? Same NPCs, the topic's INFO lists in the OLD heuristic order.
        const int64 GreetingTopic = Data.StockTopic(TEXT("GREETING"));
        NvDlg::FTopicData* GT = const_cast<NvDlg::FTopicData*>(Data.Topic(GreetingTopic));
        int32 QuestsDiffer = 0, InfosDiffer = 0;
        TArray<NvDlg::FQuestInfos> Old = OldHeuristicOrder(Data, GreetingTopic);
        if (GT)
        {
            for (int32 I = 0; I < Old.Num(); ++I) { const NvDlg::FQuestInfos* N = GT->Quests.FindByPredicate([&](const NvDlg::FQuestInfos& X) { return X.Quest == Old[I].Quest; }); if (!N || GT->Quests.IndexOfByPredicate([&](const NvDlg::FQuestInfos& X) { return X.Quest == Old[I].Quest; }) != I) ++QuestsDiffer; if (N) Old[I].Links = N->Links; if (N && N->Infos != Old[I].Infos) ++InfosDiffer; }
            O += FString::Printf(TEXT("GREETING topic: %d quests; quest position differs from the old order in %d, INFO order inside the quest differs in %d.\n"), GT->Quests.Num(), QuestsDiffer, InfosDiffer);
            TArray<NvDlg::FQuestInfos> Keep = GT->Quests; int32 Changed = 0;
            for (int64 RefId : Npcs)
            {
                G.Script.Random.Initialize(4242); FNvConversation CNew(G, RefId); CNew.bDryRun = true; FString E1; const bool bNew = CNew.Begin(&E1); const int64 NewInfo = bNew ? CNew.Current().Info : 0;
                GT->Quests = Old; G.Script.Random.Initialize(4242);
                FNvConversation COld(G, RefId); COld.bDryRun = true; FString E2; const bool bOld = COld.Begin(&E2); const int64 OldInfo = bOld ? COld.Current().Info : 0;
                GT->Quests = Keep;
                if (NewInfo != OldInfo) { ++Changed; O += FString::Printf(TEXT("  %08X %s: greeting INFO %08X now, %08X with the old order\n"), uint32(RefId), *Trim(NameOf(Reader, G.Ref(RefId).Base), 26), uint32(NewInfo), uint32(OldInfo)); }
            }
            O += FString::Printf(TEXT("greeting pick changed by the replay for %d of %d NPCs.\n"), Changed, Npcs.Num());
        }
    }

    // ---- Doc Mitchell, 3 choices deep, as a script
    auto RunDoc = [&](const FString& Title)
    {
    O += Title;
    {
        FNvConversation C(G, 0x00104C0F); FString E;
        auto PrintInfo = [&](const TCHAR* Head)
        {
            const FNvTopicEntry& En = C.Current();
            const NvDlg::FInfoData* D = Data.Info(En.Info);
            O += FString::Printf(TEXT("%s   [topic %s %08X, INFO %08X, quest %s%s%s%s]\n"), Head, *Data.EdidOf(En.Topic), uint32(En.Topic), uint32(En.Info), *Data.EdidOf(En.Quest), En.bRefusal ? TEXT(", refusal") : TEXT(""), En.bChallenge ? TEXT(", speech challenge") : TEXT(""), D && D->Has(NvDlg::FGoodbye) ? TEXT(", goodbye") : TEXT(""));
            for (const FNvLine& L : C.Lines()) O += FString::Printf(TEXT("      Doc Mitchell (emotion %u): \"%s\"\n        voice: %s %s\n"), L.EmotionType, *Trim(L.Text, 150), *L.VoicePath, L.bVoiceFound ? TEXT("(found)") : TEXT("(NOT found)"));
            for (const FString& S : C.ScriptEffects) O += TEXT("      ") + S + TEXT("\n");
        };
        if (!C.Begin(&E)) { O += TEXT("  Begin failed: ") + E + TEXT("\n"); bPass = false; }
        else
        {
            PrintInfo(TEXT("GREETING"));
            for (int32 Depth = 0; Depth < 3; ++Depth)
            {
                for (int32 Guard = 0; Guard < 8 && C.State() == ENvDlgState::Speaking; ++Guard) { if (!C.Continue()) break; if (C.State() == ENvDlgState::Speaking) PrintInfo(TEXT("  (follow-up)")); }
                if (C.State() != ENvDlgState::Choosing) { O += TEXT("  conversation closed\n"); break; }
                O += FString::Printf(TEXT("  topic list (%d):\n"), C.Topics().Num());
                for (int32 I = 0; I < C.Topics().Num(); ++I) O += FString::Printf(TEXT("    %d. %s%s\n"), I + 1, *C.Topics()[I].Display(), C.Topics()[I].bSeen ? TEXT("  (said before)") : TEXT(""));
                int32 Pick = 0; for (int32 I = 0; I < C.Topics().Num(); ++I) if (!C.Topics()[I].bSeen) { Pick = I; break; }
                const FNvTopicEntry Chosen = C.Topics()[Pick];
                O += FString::Printf(TEXT("  PLAYER picks %d: \"%s\"\n"), Pick + 1, *Chosen.Display());
                C.Choose(Pick); PrintInfo(TEXT("  answer"));
            }
            if (C.ConditionsUnknown) O += FString::Printf(TEXT("  (this walk met %d condition sets with an unknown function)\n"), C.ConditionsUnknown);
            C.End();
        }
    }
    };
    RunDoc(TEXT("\n-- Doc Mitchell (ref 00104C0F), his opening conversation 3 choices deep, run for real (result scripts run, topics added) --\n"));
    { const int64 V1 = G.FormByEditorId(TEXT("QUST"), TEXT("VCG01")); for (int32 St : { 79, 80 }) { if (!V1) break; G.SetQuestStage(V1, St); if (St == 80) { const FNvRefState Cch = G.Ref(0x00103E55); G.SetPos(NvPlayerRef, Cch.Cell, Cch.World, Cch.Pos + FVector(0, -100, 0), FVector::ZeroVector); G.Activate(0x00103E55, NvPlayerRef); for (int32 I = 0; I < 360; ++I) G.Advance(1.f / 60.f); if (!G.Player().FurnitureRef) { G.Player().FurnitureRef = 0x00103E55; G.Player().SitSleepState = 4; G.Player().FurnitureMarker = 2; } G.Script.Quest(V1).Objectives.FindOrAdd(40) |= 2; O += FString::Printf(TEXT("TEMPQUIZ player sit state %d in %08X, menu %d\n"), G.Player().SitSleepState, uint32(G.Player().FurnitureRef), G.MenuModeCode); } RunDoc(FString::Printf(TEXT("\n-- TEMPQUIZ VCG01 stage %d --\n"), St)); } }   // TEMPQUIZ
    for (int64 Inf : { int64(0x0010558F), int64(0x00107223) }) if (const NvDlg::FInfoData* D = Data.Info(Inf)) { O += FString::Printf(TEXT("TEMPQUIZ INFO %08X topic %08X flags %02X/%02X choices %d addtopics %d:"), uint32(Inf), uint32(D->Topic), D->I.Flags1, D->I.Flags2, D->I.LinkTo.Num(), D->I.AddTopics.Num()); for (const FNvCondition& Cn : D->Cond) O += FString::Printf(TEXT(" [%s(%08X,%08X) runon %u ref %08X op %d %g%s]"), *Cn.Name(), uint32(Cn.Param1Id ? Cn.Param1Id : Cn.Param1Raw), uint32(Cn.Param2Id ? Cn.Param2Id : Cn.Param2Raw), Cn.RunOnRaw, uint32(Cn.RefId), int32(Cn.Op), Cn.Value, Cn.bOr ? TEXT(" OR") : TEXT("")); for (int64 L : D->I.LinkTo) O += FString::Printf(TEXT(" choice %08X %s;"), uint32(L), *Data.EdidOf(L)); O += TEXT("\n"); }   // TEMPQUIZ
    for (int64 F : { G.FormByEditorId(TEXT("QUST"), TEXT("VCG01")), int64(0x00103E55), int64(0x00104C0F) }) { NvScr::FInstance* In = F ? G.Script.InstanceFor(F) : nullptr; O += FString::Printf(TEXT("\nTEMPQUIZ script of %08X:\n%s\n"), uint32(F), In && In->Prog ? *In->Prog->ToText(nullptr).Left(6000) : TEXT("(none)")); }   // TEMPQUIZ

    // ---------------------------------------------------------------- (b) voice paths
    O += TEXT("\n== (b) voice file paths for every INFO response ==\n");
    O += TEXT("path rule: BuildVoiceFilePath 0x00616fa0 (readable): Data\\Sound\\Voice\\<plugin of the INFO's first file>\\<voice type editor id of the INFO's speaker, else of the talking actor>\\<response name>.<[Voice] SFileTypeGame = ogg>; the response name <quest>_<topic>_<INFO id 8 hex, high byte 0>_<n>, lower case, quest + topic over 25 characters -> quest cut to 10, topic to the rest of 25, is measured on the game's files (BuildResponseName has no readable body).\n");
    TSet<FString> VoiceFiles; TMap<FString, TArray<FString>> ById;      // all .ogg: "plugin|base"; "plugin|_<id>_<n>" -> files
    for (const FString& A : Reader.ListAssets(TEXT("sound/voice/")))
    {
        if (!A.EndsWith(TEXT(".ogg"))) continue;
        TArray<FString> Parts; A.ParseIntoArray(Parts, TEXT("/"));
        if (Parts.Num() != 5) continue;
        const FString Base = FPaths::GetBaseFilename(Parts[4]);
        VoiceFiles.Add(Parts[2] + TEXT("|") + Base);
        int32 L1 = INDEX_NONE; Base.FindLastChar(TEXT('_'), L1); FString Rest = Base.Left(L1); int32 L2 = INDEX_NONE; Rest.FindLastChar(TEXT('_'), L2);
        if (L2 != INDEX_NONE) ById.FindOrAdd(Parts[2] + TEXT("|") + Base.Mid(L2)).Add(A);
    }
    TMap<FString, FPluginVoice> PerPlugin; TArray<FString> MissingEx, WrongEx, SpeakerMiss; TSet<FString> Explained;
    for (const TPair<int64, TSharedPtr<NvDlg::FInfoData>>& P : Data.Infos)
    {
        const NvDlg::FInfoData& D = *P.Value; const NvDlg::FTopicData* T = Data.Topic(D.Topic);
        const FString Plug = D.OriginPlugin.ToLower();
        FPluginVoice& S = PerPlugin.FindOrAdd(Plug);
        const FString Quest = Data.EdidOf(D.I.Quest), TopicE = T ? T->Edid : FString();
        FString Vt; bool bSpeaker = false;
        if (D.I.Speaker) { Vt = NvVoiceTypeOf(Reader, D.I.Speaker); bSpeaker = !Vt.IsEmpty(); }
        if (bSpeaker) ++S.SpeakerInfos;
        bool bInfoExact = bSpeaker;
        for (const FResponse& R : D.I.Responses)
        {
            ++S.Responses; if (R.Text.IsEmpty()) continue; ++S.WithText;
            FString Any = NvVoicePath(Reader, D.Id, R.ResponseNumber, 0, TEXT("x"), TEXT("ogg"));    // path with a dummy voice type: only to get the file name
            const FString Base = FPaths::GetBaseFilename(Any);
            const FString Key = Plug + TEXT("|") + Base, IdKey = Plug + FString::Printf(TEXT("|_%08x_%d"), D.LocalId, R.ResponseNumber);
            const bool bById = ById.Contains(IdKey), bRule = VoiceFiles.Contains(Key);
            if (bById) { ++S.VoicedById; if (bRule) { ++S.RuleHit; Explained.Add(Key); } else if (WrongEx.Num() < 12) WrongEx.Add(FString::Printf(TEXT("INFO %08X resp %d: rule gives '%s', game file '%s'"), uint32(D.Id), R.ResponseNumber, *Base, *FPaths::GetCleanFilename(ById[IdKey][0]))); }
            else if (MissingEx.Num() < 20 && Plug == TEXT("falloutnv.esm")) MissingEx.Add(FString::Printf(TEXT("INFO %08X topic %s quest %s resp %d: \"%s\" (rule name %s: no file in any voice type folder)"), uint32(D.Id), *TopicE, *Quest, R.ResponseNumber, *Trim(R.Text, 40), *Base));
            if (bSpeaker)
            {
                ++S.SpeakerExactIn;
                const FString Path = NvVoicePath(Reader, D.Id, R.ResponseNumber, 0, Vt, TEXT("ogg"));
                if (NvAssetExists(Reader, Path)) ++S.SpeakerExact;
                else
                {
                    // why: does the speaker have its own voice type (VTCK)? where is the file really?
                    FNvRecord SR; FActor SA; FString SE; bool bOwn = false;
                    if (Reader.ReadRecord(D.I.Speaker, SR, SE) && (SR.Signature == TEXT("NPC_") || SR.Signature == TEXT("CREA")) && NvReadActor(Reader, SR, SA, SE)) bOwn = SA.Voice != 0;
                    if (!bById) ++S.MissFileNowhere; else if (bOwn) ++S.MissOwnVoice; else ++S.MissNoOwnVoice;
                    if (SpeakerMiss.Num() < 14 && Plug == TEXT("falloutnv.esm"))
                    {
                        FString Where; if (bById) for (const FString& F : ById[IdKey]) { TArray<FString> Pp; F.ParseIntoArray(Pp, TEXT("/")); if (Pp.Num() == 5) Where += Pp[3] + TEXT(" "); }
                        SpeakerMiss.Add(FString::Printf(TEXT("INFO %08X resp %d: speaker %s (%s) -> voice type '%s' by the rule; speaker has %s voice type; file is in: %s"), uint32(D.Id), R.ResponseNumber, *NameOf(Reader, D.I.Speaker), *SR.Signature, *Vt, bOwn ? TEXT("its own") : TEXT("NO own"), bById ? *Where : TEXT("no folder at all")));
                    }
                }
            }
        }
        (void)bInfoExact;
    }
    int64 OrphanFiles = 0; TArray<FString> OrphanEx;
    for (const FString& K : VoiceFiles) if (!Explained.Contains(K)) { ++OrphanFiles; if (OrphanEx.Num() < 8) OrphanEx.Add(K); }
    TArray<FString> Plugs; PerPlugin.GetKeys(Plugs); Plugs.Sort();
    O += TEXT("plugin               responses  with text  voiced(by INFO id)  rule matches  rule%   speaker-voice lines exact path found (miss: file elsewhere/speaker own voice | file elsewhere/speaker no own voice | no file in any folder)\n");
    double NvPct = 0;
    for (const FString& Pl : Plugs)
    {
        const FPluginVoice& S = PerPlugin[Pl]; const double Pct = S.VoicedById ? 100.0 * S.RuleHit / S.VoicedById : 100.0;
        if (Pl == TEXT("falloutnv.esm")) NvPct = Pct;
        O += FString::Printf(TEXT("%-20s %9lld %10lld %17lld %13lld %6.2f%%   %lld of %lld  (miss: %lld | %lld | %lld)\n"), *Pl, S.Responses, S.WithText, S.VoicedById, S.RuleHit, Pct, S.SpeakerExact, S.SpeakerExactIn, S.MissOwnVoice, S.MissNoOwnVoice, S.MissFileNowhere);
    }
    O += FString::Printf(TEXT("voice files in the archives whose name no INFO response produced: %lld of %d\n"), OrphanFiles, VoiceFiles.Num());
    for (const FString& E : OrphanEx) O += TEXT("    orphan: ") + E + TEXT("\n");
    O += TEXT("20 responses of FalloutNV.esm with text and no voice file at all:\n");
    for (const FString& E : MissingEx) O += TEXT("    ") + E + TEXT("\n");
    O += TEXT("speaker-voice misses of FalloutNV.esm (the voice type chosen from the INFO's ANAM speaker is not the folder that holds the file):\n");
    for (const FString& E : SpeakerMiss) O += TEXT("    ") + E + TEXT("\n");
    O += TEXT("responses that have a voice file by INFO id but not under the rule's name:\n");
    for (const FString& E : WrongEx) O += TEXT("    ") + E + TEXT("\n");
    O += FString::Printf(TEXT("FalloutNV.esm voiced lines found by the rule: %.2f%% (pass needs > 95%%)\n"), NvPct);
    if (NvPct <= 95.0) bPass = false;

    // ---------------------------------------------------------------- (c) decode
    O += TEXT("\n== (c) decode 30 random voice .ogg and 30 random .wav effects completely ==\n");
    FRandomStream Rng(20260513);
    TArray<FString> Oggs, Wavs, Mp3s;
    for (const FString& A : Reader.ListAssets(TEXT("sound/"))) { if (A.EndsWith(TEXT(".ogg")) && A.StartsWith(TEXT("sound/voice/"))) Oggs.Add(A); else if (A.EndsWith(TEXT(".wav"))) Wavs.Add(A); else if (A.EndsWith(TEXT(".mp3"))) Mp3s.Add(A); }
    for (const FString& A : Reader.ListAssets(TEXT("music/"))) if (A.EndsWith(TEXT(".mp3"))) Mp3s.Add(A);
    O += FString::Printf(TEXT("found: %d voice .ogg, %d .wav, %d .mp3 (sound/songs + music/)\n"), Oggs.Num(), Wavs.Num(), Mp3s.Num());
    int32 Fails = 0, OggFails = 0, WavFails = 0; double OggSec = 0, WavSec = 0, OggMs = 0;
    const FString OutDir = FPaths::ProjectSavedDir() / TEXT("dialogue-decoded");
    auto Decode = [&](const FString& Path, bool bOgg, int32 N)
    {
        TArray<uint8> Raw; FString E; FNvPcm P; const double Ts = FPlatformTime::Seconds();
        bool bOk = Reader.ReadAsset(Path, Raw, E) && NvDecodeAudio(Raw, Path, P, E);
        const double Ms = (FPlatformTime::Seconds() - Ts) * 1000.0;
        if (bOk)
        {
            int32 Peak = 0; double Sum = 0; for (int16 S : P.Samples) { Peak = FMath::Max(Peak, FMath::Abs(int32(S))); Sum += double(S) * S; }
            const double Rms = P.Samples.Num() ? FMath::Sqrt(Sum / P.Samples.Num()) : 0;
            if (P.Samples.Num() == 0 || Peak == 0) { bOk = false; E = TEXT("decoded silence"); }
            O += FString::Printf(TEXT("  %-3s %s: %d Hz, %d ch, %.2f s, peak %d rms %.0f, %s, %.0f ms%s\n"), bOgg ? TEXT("ogg") : TEXT("wav"), *Path, P.Rate, P.Channels, P.Seconds(), Peak, Rms, *P.Format, Ms, bOk ? TEXT("") : *(FString(TEXT("  FAILED: ")) + E));
            if (bOk) { (bOgg ? OggSec : WavSec) += P.Seconds(); if (bOgg) OggMs += Ms; if (N < 3 || (!bOgg && P.Format != TEXT("pcm16") && N < 8)) { IFileManager::Get().MakeDirectory(*OutDir, true); WriteWav(OutDir / (FString::Printf(TEXT("%s%d_"), bOgg ? TEXT("ogg") : TEXT("wav"), N) + FPaths::GetBaseFilename(Path) + TEXT(".wav")), P); } }
        }
        else O += FString::Printf(TEXT("  %-3s %s: FAILED: %s\n"), bOgg ? TEXT("ogg") : TEXT("wav"), *Path, *E);
        if (!bOk) { ++Fails; (bOgg ? OggFails : WavFails)++; }
    };
    for (int32 I = 0; I < 30 && Oggs.Num(); ++I) Decode(Oggs[Rng.RandRange(0, Oggs.Num() - 1)], true, I);
    for (int32 I = 0; I < 30 && Wavs.Num(); ++I) Decode(Wavs[Rng.RandRange(0, Wavs.Num() - 1)], false, I);
    O += FString::Printf(TEXT("decoded: %d ogg failures, %d wav failures (pass needs 0 and 0); ogg total %.1f s audio in %.0f ms\n"), OggFails, WavFails, OggSec, OggMs);
    if (Fails) bPass = false;
    { // wav format census over EVERY .wav the reader can see (all archives + loose): the format tags decide which decoders need to exist
        TMap<FString, int32> Tags; int32 Seen = 0;
        for (const FString& W : Reader.ListAssets(TEXT("sound/"))) { if (!W.EndsWith(TEXT(".wav"))) continue; TArray<uint8> Raw; FString E; if (Reader.ReadAsset(W, Raw, E) && Raw.Num() > 36) { ++Seen; int32 Tag = -1, Bits = -1; for (int64 Q = 12; Q + 8 <= Raw.Num();) { const uint32 L = Raw[Q + 4] | Raw[Q + 5] << 8 | Raw[Q + 6] << 16 | uint32(Raw[Q + 7]) << 24; if (!FMemory::Memcmp(&Raw[Q], "fmt ", 4) && Q + 24 <= Raw.Num()) { Tag = Raw[Q + 8] | Raw[Q + 9] << 8; Bits = Raw[Q + 22] | Raw[Q + 23] << 8; break; } Q += 8 + int64(L) + (L & 1); } Tags.FindOrAdd(FString::Printf(TEXT("tag %d / %d bit"), Tag, Bits))++; } }
        O += FString::Printf(TEXT("wav format census over ALL %d .wav files (tag 1 = PCM, 2 = MS ADPCM, 17 = IMA ADPCM, 85 = MP3-in-wav): "), Seen); for (auto& P : Tags) O += FString::Printf(TEXT("%s x%d  "), *P.Key, P.Value); O += TEXT("\n");
        if (Tags.Num() != 1 || !Tags.Contains(TEXT("tag 1 / 16 bit"))) { O += TEXT("FAIL: a wav format other than PCM 16 bit exists: NvDecodeWav has no decoder for it\n"); bPass = false; }
    }
    O += TEXT("mp3 (radio and music): UE has no MP3 decoder and none is written here, so mp3 is NOT decoded. Frame headers of 6 random files:\n");
    for (int32 I = 0; I < 6 && Mp3s.Num(); ++I)
    {
        const FString& A = Mp3s[Rng.RandRange(0, Mp3s.Num() - 1)]; TArray<uint8> Raw; FString E; int32 Rate = 0, Ch = 0; double Sec = 0;
        if (Reader.ReadAsset(A, Raw, E) && NvProbeMp3(Raw, Rate, Ch, Sec, E)) O += FString::Printf(TEXT("  %s: %d Hz, %d ch, about %.0f s\n"), *A, Rate, Ch, Sec); else O += FString::Printf(TEXT("  %s: %s\n"), *A, *E);
    }
    O += TEXT("decoded files for ear/diff checks: ") + OutDir + TEXT("\n");

    // ---------------------------------------------------------------- the menu
    O += TEXT("\n== dialogue menu (dialog_menu.xml through the tile system) ==\n");
    {
        FNvDialogueMenu Menu; FString E;
        if (!Menu.Load(Reader, E)) { O += TEXT("FAIL: menu did not load: ") + E + TEXT("\n"); bPass = false; }
        else
        {
            FNvConversation C(G, 0x00104C0F); C.bDryRun = true; C.Begin(&E);
            Menu.Fill(C, 0); O += Menu.Report;
            for (int32 Guard = 0; Guard < 8 && C.State() == ENvDlgState::Speaking; ++Guard) C.Continue();
            if (C.State() == ENvDlgState::Choosing) { Menu.Fill(C, 0); O += Menu.Report; }
            if (C.State() == ENvDlgState::Choosing && Menu.Items.Num() > 1 && Menu.Items[1])
            {   // the highlight box follows a hovered row (HighlightRow = ListBox_ItemChange_UpdateHighlightBoxPos 0x0071a740)
                Menu.HighlightRow(1);
                FNvTile* List = Menu.Tile(TEXT("DM_TopicList")); FNvTile* Box = List ? List->FindChildByName(TEXT("lb_highlight_box")) : nullptr;
                const bool bOk = Box && Box->GetFloat(NvT::Visible, 0.f) != 0.f && FMath::IsNearlyEqual(Box->GetFloat(NvT::Y) + 1.f, Menu.Items[1]->GetFloat(NvT::Y), 2.f);
                O += FString::Printf(TEXT("%s: hover row 1 -> highlight box visible %g at y %g (row y %g)\n"), bOk ? TEXT("PASS") : TEXT("FAIL"), Box ? Box->GetFloat(NvT::Visible, 0.f) : -1.f, Box ? Box->GetFloat(NvT::Y) : -1.f, Menu.Items[1]->GetFloat(NvT::Y));
                if (!bOk) bPass = false;
            }
            O += FString::Printf(TEXT("tiles loaded %d, unresolved refs %d, unknown tags %d. Nothing was painted or looked at (the check runs -nullrhi).\n"), Menu.Stats.Tiles, Menu.Stats.UnresolvedCount, Menu.Stats.UnknownTags);
        }
    }

    // ---------------------------------------------------------------- (d) music and ambient
    O += TEXT("\n== (d) music, ambient and acoustic data for Goodsprings at 08:00 ==\n");
    {
        const int64 Cell = WorldId ? NvFindExteriorCell(Reader, WorldId, -17, -1) : 0;
        const int64 DocCell = G.Ref(0x00104C0F).Cell;
        auto SetLine = [&](const FNvMediaSet& M)
        {
            O += FString::Printf(TEXT("      media set %08X %s (%s):"), uint32(M.Id), *M.Edid, *M.TypeName);
            if (M.Files.IsEmpty()) O += TEXT(" no music files (an incidental set plays its two SOUN forms)");
            for (const FNvMediaSet::FFile& F : M.Files) O += FString::Printf(TEXT(" [%s %s %s]"), *F.Label, *F.Path, F.bExists ? TEXT("exists") : TEXT("MISSING"));
            O += TEXT("\n");
        };
        auto Pick = [&](const TCHAR* Label, int64 CellId)
        {
            FNvRecord CR; FString E; Reader.ReadRecord(CellId, CR, E);
            O += FString::Printf(TEXT("%s: cell %08X %s %s\n"), Label, uint32(CellId), *CR.EditorId, *CR.Name);
            FNvMusicPick M; NvPickMusic(Reader, CellId, M);
            O += TEXT("  music data: ") + M.Report + TEXT("\n");
            for (const FNvMusicPick::FRegionSets& R : M.Regions)
            {
                O += FString::Printf(TEXT("    region %08X %s (priority %d): RDMO music %08X (data only)\n"), uint32(R.Region), *R.Edid, R.Priority, uint32(R.Music));
                if (R.Incidental.Id) { O += TEXT("    explore (incidental):\n"); SetLine(R.Incidental); }
                for (const FNvMediaSet& B : R.Battle) { O += TEXT("    combat (battle):\n"); SetLine(B); }
            }
            const TArray<FNvAcousticLoop> Loops = NvAcousticLoops(Reader, CellId);
            O += FString::Printf(TEXT("  acoustic space %08X loops: "), uint32(M.AcousticSpace)); if (Loops.IsEmpty()) O += TEXT("none");
            for (const FNvAcousticLoop& L : Loops) O += FString::Printf(TEXT("[%s %s %s] "), *L.Label, L.Sound ? *L.Edid : TEXT("-"), L.Sound ? *L.File : TEXT(""));
            O += TEXT("\n");
            const TArray<FNvAmbientRow> Rows = NvPickAmbient(Reader, CellId, 8.0);
            int32 Allowed = 0; for (const FNvAmbientRow& Rw : Rows) if (Rw.bAllowed) ++Allowed;
            O += FString::Printf(TEXT("  region ambient sound rows: %d, %d allowed at 08:00 (weather is not weighed here, the game does)\n"), Rows.Num(), Allowed);
            for (int32 I = 0; I < Rows.Num() && I < 12; ++I) O += FString::Printf(TEXT("    region %08X sound %08X %-26s %s %s window %.1f-%.1f h chance %.0f  %s\n"), uint32(Rows[I].Region), uint32(Rows[I].Sound), *Rows[I].Edid, *Rows[I].File, Rows[I].bLoop ? TEXT("loop") : TEXT("one-shot"), Rows[I].StartHour, Rows[I].EndHour, Rows[I].Chance, Rows[I].bAllowed ? TEXT("PLAYS") : TEXT("outside its time window"));
        };
        if (!Cell) { O += TEXT("FAIL: exterior cell (-17,-1) not found\n"); bPass = false; }
        else Pick(TEXT("Goodsprings exterior"), Cell);
        if (DocCell) Pick(TEXT("Doc Mitchell's House (interior)"), DocCell);
        // the MUSC defaults and the cell's XCMO: what a script's PlayMusic-style call would play
        O += TEXT("MUSC played on a script request (the only code path that plays a MUSC; folder rule BuildFileList 0x005917b0):\n");
        FRandomStream R3(3); int32 MuscOk = 0, MuscMissing = 0;
        for (int64 Id : Reader.ListRecords(TEXT("MUSC")))
        {
            FNvMusicTrack Tr; const bool bOk = NvPlayMusicType(Reader, Id, R3, Tr);
            if (bOk) ++MuscOk; else ++MuscMissing;
            O += FString::Printf(TEXT("  %08X %s\n"), uint32(Id), *Tr.Report);
        }
        O += FString::Printf(TEXT("%d MUSC forms find a track, %d find none. The MUSC folders explore\\, base\\, public\\, dungeon\\, battle\\ of the default music types are not in this Data\\Music (it holds BTTL, DNGN, Fallout1and2, LOC, OLD, SCR, Special): the game plays its music from media sets, whose files are all present (see the sets above); mp3 is not decoded, so nothing plays.\n"), MuscOk, MuscMissing);
        // every media set's files against the Data\Music files
        int32 Sets = 0, Files = 0, Missing = 0;
        for (int64 Id : Reader.ListRecords(TEXT("MSET"))) { FNvMediaSet M; if (NvReadMediaSet(Reader, Id, M)) { ++Sets; for (const FNvMediaSet::FFile& F : M.Files) { ++Files; if (!F.bExists) { ++Missing; if (Missing <= 5) O += TEXT("  MISSING music file: ") + F.Path + TEXT(" (set ") + M.Edid + TEXT(")\n"); } } } }
        O += FString::Printf(TEXT("media sets: %d, music file references: %d, missing from Data\\Music: %d\n"), Sets, Files, Missing);
        if (Missing) bPass = false;
    }
    // ---------------------------------------------------------------- SOURCES
    O += TEXT("\n== SOURCES: every rule and number of this area and where it comes from (code = the game's decompile, doc = documentation not confirmed in the game code, exe data = a constant or name read from the exe's data, files = measured on the game's own files) ==\n");
    static const TCHAR* const Sources[] = {
        TEXT("code   topic -> quest list order: GetOrCreateQuestInfo 0x006195d0 (new quests at the tail), TESTopic::Load 0x00618aa0 (QSTI); quests then sorted by priority, highest first, stable: TESTopic::SortQuests 0x0061ba90 run by CheckTopicsForQuest 0x0061ba10 at the end of the data load. The sort KEY is the quest priority: doc geck.uesp.net/wiki/Quest_Data_Tab (the key getter has no readable body)"),
        TEXT("code   INFO order inside a quest: TESTopicInfo::LoadForm 0x0061dbd0 + TopicMethods::AddTopicInfo 0x00619820 replayed over the plugin files in load order (PNAM 0 = front, PNAM id = right after it, no PNAM = end)"),
        TEXT("code   candidate pick: TESTopic::FindMatchingTopicInfo 0x0061a7d0; valid: TESTopicInfo::IsInfoValidForDialogue 0x0061e600; random list head-inserted, DialogueRandom() % n"),
        TEXT("code   INFO flag bits 0x02 0x04 0x08 0x20 0x40 0x80, flags2 0x01 0x02 0x10 0x20: see the list in NvDialogue.h. doc-only: 0x01 goodbye and 0x10 info refusal (bodies unreadable; xEdit wbDefinitionsFNV.pas)"),
        TEXT("code   said mark: RunResultScript 0x0061f170 (MarkAsRefusal) = change flag 0x80000000 CHANGE_TOPIC_SAIDONCE; say-once INFO skipped when marked; reset per quest: TESTopic_ClearAllSaidOnceInfosForQuest 0x00619b60"),
        TEXT("code   say once a day: MobileObject::UpdateTopicInfoSayOnce 0x00935ae0 (record {INFO, date, hour}); exe data: fSayOncePerDayInfoTimer = 12.0 hours (not in the ESM); inferred: the record stores the current date and hour"),
        TEXT("code   follow-up INFO: TESTopic_GetMatchingFollowUpInfo 0x0061af30 (own quest running + conditions, say-once-a-day, validity, random rules); called by DialogMenu::BeginDialogueResponse 0x00762ff0"),
        TEXT("code   topic list: TopicMenuController::BuildMenuTopics 0x0083ed50 (rumors kept per speaker, HasNoRumors 0x0087f510 = not an NPC_ or ACBS flag 0x2000), player's list AddTopicToList 0x0061a380 / CompareTopics 0x0061a450, SortItems by priority 0x0083f110 (body unreadable)"),
        TEXT("code   rumors: MenuTopic::FillResponseList 0x0083df80 (first response with text only); persuasion topics 0xFD / 0x118 skipped (0x0083de60); the persuasion list build has no caller in the decompile (unproven row)"),
        TEXT("code   speech challenge chance: ComputeWeightedValue 0x00648ea0; cells named from the exe setting table: fSpeechChallengeMultiplier, fSpeechChallengeSpeechBase, fSpeechChallengeDispositionMultiplier, fSpeechChallengeDispositionBase, fSpeechAutoSuccessThreshold; difficulty weights GetDifficultyLevel 0x0061f2b0; exe data: fSpeechChallengeSpeechBase default 50.0"),
        TEXT("code   challenge roll CheckTopicInfoChance 0x0083e850 (roll = DialogueRandom() % 100 >= chance fails; misc stat 31 on a fail), XP: ExperiencePoints_GetExperiencePoints 0x006705b0 / FindPairValue 0x00670670 with iXPLevel / iXPReward settings (exe data defaults 0..4 / 0,10,20,30,50, ESM VeryEasy 5), HandleSelection 0x007624f0 (RewardXP, misc stat 12); skill check tag and grey: LoadTopicsList 0x007638b0"),
        TEXT("code   dialogue menu tiles: DialogMenu::Create 0x00761a20 (DM_SpeakerNameLabel, _ShowSubtitles, _DialogVisible), BeginDialogueResponse 0x00762ff0 (DM_SpeakerText, _ShowingText), LoadTopicsList 0x007638b0 (DM_TopicTemplate rows, listindex, _line_alpha 255 unsaid and not always-darkened, else 128). exe data: bDialogueSubtitles default 1, bGeneralSubtitles default 0 (Say lines: dialoguepackage.cpp line 1247 and character.cpp line 1318, no function address)"),
        TEXT("code   voice path: BuildVoiceFilePath 0x00616fa0; ini [Voice] SFileTypeGame=ogg, SFileTypeLip=lip; files: the response name rule (BuildResponseName unreadable)"),
        TEXT("code   voice playback: Actor_SpeakSoundFunction 0x008a20d0 (3D min / max = [Audio] fDialogMinDistance 600 / fDialogMaxDistance 2000 in Fallout_default.ini; 2D static attenuation fDBVoiceAttenuationIn2D)"),
        TEXT("code   SOUN: ApplySoundFormToGameSound 0x0082d400, GetSoundPathAndFlags 0x0082d150, GetFlagMask 0x005e39b0, TESSound::Load 0x005e3160, FindDialogueFile 0x005e3630, region ambient 0x0082d7c0; doc: xEdit flag names, GECK static attenuation unit (centi-dB) agrees with SetAttenuation1c(10000) in the audio code"),
        TEXT("code   music: UpdateMediaLocation 0x0082fb70, MediaLocationController::Update 0x00595600, BGSMusicType 0x00591550 / 0x00591410 / 0x005917b0, PlayMusicType 0x00830010; doc: xEdit MSET / ALOC / REGN field names"),
        TEXT("files  wav: all 4,626 distinct .wav paths in the archives (4,638 entries) are PCM 16 bit; ogg decoder per the public Vorbis I specification; mp3 not decoded (unproven row)"),
    };
    for (const TCHAR* S : Sources) O += FString(TEXT("  ")) + S + TEXT("\n");
    O += TEXT("\n== UNPROVEN rows registered by this area (Check-Reader.ps1 -Check Unproven prints all) ==\n");
    for (const FNvUnproven::FRow& Row : FNvUnproven::All()) if (Row.Area == TEXT("Dialogue") || Row.Area == TEXT("Sound")) O += FString::Printf(TEXT("  [%s] %s -- %s\n"), *Row.Area, *Row.What, *Row.Searched);
    O += FString::Printf(TEXT("\nseconds %.1f\nRESULT: %s\n"), FPlatformTime::Seconds() - T0, bPass ? TEXT("PASS") : TEXT("FAIL"));
    return bPass;
}
static FNvCheck GDialogueCheck(TEXT("Dialogue"), &DialogueCheck);
}   // namespace
