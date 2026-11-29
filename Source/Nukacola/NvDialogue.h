#pragma once
// New Vegas dialogue: how the game picks what an NPC says and what the player may answer.
// Ported from the FNV decompile (fnv_decomp): TESTopic::FindMatchingTopicInfo 0x0061a7d0, TESTopicInfo::IsInfoValidForDialogue 0x0061e600,
// TopicMenuController (menutopic.cpp 0x0083e620 .. 0x0083ed50), MenuTopic 0x0083db00, DialogMenu (dialogmenu.cpp 0x00761a20 ..).
// The live state (player topics, quests, conditions, result scripts) is the UNvGame of NvGame.h.
#include "CoreMinimal.h"
#include "NewVegasReader.h"
#include "NvForms.h"
#include "NvConditions.h"
#include "NvScript.h"
#include "NvGame.h"
#include "NvMenu.h"
#include "NvPlayer.h"   // FNvHud: the menu painter with the game's fonts and own-alpha rule

namespace NvDlg
{
// INFO DATA flag bits, each settled from the game code that tests it (TopicInfoData = type, next speaker, flags, flags2):
//   flags 0x02 random        src: TESTopicInfo_IsRandom 0x00619410 / SetRandom 0x0061cdc0
//   flags 0x04 say once      src: TESTopicInfo_IsSayOnce 0x00619b20
//   flags 0x08 run immediately src: TESTopicInfo_IsRunImmediately 0x00579200
//   flags 0x20 random end    src: IsFlag20Set 0x0061aed0 (testopic.cpp), used as IsRandomEnd in FindMatchingTopicInfo
//   flags 0x40 run for rumors src: TESTopicInfo::IsRunForRumors 0x0083ec10
//   flags 0x80 speech challenge src: TESTopicInfo::IsChallengeFlagSet 0x007627c0
//   flags2 0x01 say once a day src: TESTopicInfo_IsSayOnceADay 0x0061aef0
//   flags2 0x02 always darkened src: TESTopicInfo::IsFlagSet 0x00763fd0 (dimmed in the list, DialogMenu::LoadTopicsList)
//   flags2 0x10 / 0x20 dumb-only / smart-only src: TESTopicInfo_GetDummyNodeState 0x0061e720 (1 = 0x10, 3 = 0x20, else 2)
// NOT readable in the decompile (accessor bodies missing): 0x01 goodbye (IsGoodbye) and 0x10 info refusal (IsRefusal); their meaning is
// "documented" only (xEdit wbDefinitionsFNV.pas INFO DATA flags). The runtime byte the decompile calls m_bGoodbye (+0x22) is the saved
// "said once" mark (set from change flag 0x80000000 = CHANGE_TOPIC_SAIDONCE, bgschangeflags.cpp), not the goodbye flag.
constexpr uint8 FGoodbye = 0x01, FRandom = 0x02, FSayOnce = 0x04, FRunImmediately = 0x08, FInfoRefusal = 0x10, FRandomEnd = 0x20, FRunForRumors = 0x40, FSpeechChallenge = 0x80;
constexpr uint8 F2SayOnceADay = 0x01, F2AlwaysDarkened = 0x02, F2DumbOnly = 0x10, F2SmartOnly = 0x20;
constexpr int64 AnyPreviousTopic = 0xD3;      // kAnyPreviousTopicFormID (game_constants.h): the stock "ANY" topic in a link-from list

// One INFO, loaded once.
struct FInfoData
{
    int64 Id = 0, Topic = 0;
    NvForms::FInfo I;
    TArray<FNvCondition> Cond;
    bool bHasPnam = false;
    FString OriginPlugin;                      // the plugin the form id belongs to (the game's GetFile(0)): voice folder
    uint32 LocalId = 0;                        // form id as written in its own plugin (voice file name)
    bool Has(uint8 F) const { return (I.Flags1 & F) != 0; }
    bool Has2(uint8 F) const { return (I.Flags2 & F) != 0; }
    TArray<TSharedPtr<NvScr::FProgram>> Scripts;   // begin (slot 0) and end (slot 1) result scripts, loaded on first use
    bool bScriptsLoaded = false;
};

struct FQuestInfos { int64 Quest = 0; TArray<int64> Infos; TArray<TPair<int64, int32>> Links; };   // Infos in the game's order; Links = shared INFOs and their wanted index
struct FTopicData
{
    int64 Id = 0; NvForms::FTopic T; FString Edid, Name;
    TArray<FQuestInfos> Quests;
    bool IsRumors() const { return (T.TopicFlags & 1) != 0; }      // TESTopic_IsRemappedRumors 0x00619df0 (flags byte bit 0)
    uint8 TypeId() const { return T.TopicType; }
};
struct FQuestData { bool bLoaded = false, bFound = false; int32 Priority = 0; TArray<FNvCondition> Cond; int32 UnreadableCond = 0; };

// The whole game's dialogue records, indexed once per reader generation.
class FData
{
public:
    explicit FData(UNvGameReader& R) : Reader(R) {}
    UNvGameReader& Reader;
    int32 Generation = -1;
    TMap<int64, TSharedPtr<FInfoData>> Infos;
    TMap<int64, TSharedPtr<FTopicData>> Topics;
    TMap<FString, int64> TopicByEdid;                  // lower case editor id
    TMap<int64, FQuestData> Quests;
    TMap<int64, FString> EdidCache;
    FString EdidOf(int64 Id);                          // editor id of any record ("" when none)
    int32 TopicsWithChangedQuestOrder = 0;             // topics where TESTopic::SortQuests (0x0061ba90) moves a quest
    int32 OrderWarnings = 0;                           // "could not find previous info" cases met while replaying the plugin load (TopicMethods::AddTopicInfo 0x00619820)
    bool bOrderFromPlugins = false;                    // the INFO order came from replaying the plugin files (false = files unreadable, order is by id)
    TArray<FString> BuildNotes;

    void EnsureBuilt();
    const FInfoData* Info(int64 Id) { EnsureBuilt(); const TSharedPtr<FInfoData>* P = Infos.Find(Id); return P ? P->Get() : nullptr; }
    const FTopicData* Topic(int64 Id) { EnsureBuilt(); const TSharedPtr<FTopicData>* P = Topics.Find(Id); return P ? P->Get() : nullptr; }
    int64 StockTopic(const TCHAR* EditorId);           // stock topics (GREETING, GOODBYE, INFOGENERAL ...) by editor id; 0 = none
    const FQuestData& Quest(int64 Id);
    const TArray<TSharedPtr<NvScr::FProgram>>& Scripts(FInfoData& D);
};
FData& DataFor(UNvGameReader& Reader);                 // one per reader, rebuilt when the reader reloads

// The game's saved dialogue memory ("said" flags on INFOs, say-once-a-day lists of an actor).
struct FSayOnceRecord { int64 Info = 0; int32 Date = 0; float Hour = 0; };   // TopicInfoVisitRecord {pInfo, iDate = month<<9 | day | year<<13, fHour} (mobileobject.cpp 0x00935ae0)
struct FDlgMemory
{
    TSet<int64> Said;                                  // INFO ids said at least once: the CHANGE_TOPIC_SAIDONCE mark on the form (RunResultScript 0x0061f170)
    TMap<int64, TArray<FSayOnceRecord>> SayOnceADay;   // speaker ref -> the say-once-a-day records on that actor (ExtraSayTopicInfoOnceADay)
    TMap<int64, int64> RumorInfo;                      // speaker -> INFO of the rumor the speaker already told (ExtraInfoGeneralTopic)
};
FDlgMemory& MemoryFor(UNvGame& Game);
}

// ---------------------------------------------------------------------------------------------------------------------------
// What the menu shows.
struct FNvLine
{
    FString Text;                  // response text (NAM1)
    uint32 EmotionType = 0; int32 EmotionValue = 0;   // TRDT: 0 neutral 1 anger 2 disgust 3 fear 4 sad 5 happy 6 surprise 7 pained
    int32 Number = 0;              // response number (the _n of the voice file)
    FString VoicePath;             // game-relative path ("sound/voice/falloutnv.esm/maleadult01/....ogg"), empty = no voice type known
    FString LipPath;               // same with .lip (noted, not used yet)
    bool bVoiceFound = false;      // the .ogg exists in a BSA or loose
    int64 Info = 0;
    int64 SpeakerIdle = 0, ListenerIdle = 0;   // the response's SNAM / LNAM idles (NvSpeakIdles)
};

struct FNvTopicEntry               // one row of the topic list (the game's MenuTopic)
{
    int64 Topic = 0, Info = 0, Quest = 0;
    FString Prompt;                // INFO prompt, else the topic name, curly parts removed
    FString Tag;                   // "[Speech, 55%]  " / "[Strength 7]  " / "" in front of the prompt (DialogMenu::LoadTopicsList)
    bool bRefusal = false;         // the topic is shown but answered by the stock refusal (conditions failed on disposition)
    bool bChallenge = false;       // speech challenge (flag 0x80)
    int32 ChancePercent = -1;      // challenge: ComputeWeightedValue; -1 = none (also when the speaker's disposition cannot be computed: see NvDialogue.cpp)
    bool bDisabled = false;        // skill check the player cannot meet (grey)
    bool bSeen = false;            // the INFO was said before (the list dims it to alpha 128)
    bool bChoice = false;          // the INFO links to answers (TCLT)
    bool bDarkened = false;        // flags2 "always darkened": dimmed even when unsaid (TESTopicInfo::IsFlagSet 0x00763fd0)
    FString Display() const { return Tag + Prompt; }
};

enum class ENvDlgState : uint8 { Idle, Speaking, Choosing, Closed };

DECLARE_MULTICAST_DELEGATE_OneParam(FNvConversationEvent, int64 /*Speaker ref*/);
struct FNvDialogueEvents                                   // the player pawn freezes and frees camera/controls on these
{
    FNvConversationEvent OnConversationBegin, OnConversationEnd;
};
FNvDialogueEvents& NvDialogueEvents();

// One conversation between the player and a speaker (TopicMenuController + DialogMenu state).
class FNvConversation
{
public:
    FNvConversation(UNvGame& InGame, int64 InSpeakerRef, int64 InPlayerRef = NvPlayerRef);
    // Greeting: picks the GREETING INFO, runs its begin script, adds its topics to the player. False = no greeting found (Error says why).
    bool Begin(FString* Error = nullptr);
    ENvDlgState State() const { return Phase; }
    const TArray<FNvTopicEntry>& Topics() const { return TopicList; }     // valid in Choosing
    const TArray<FNvLine>& Lines() const { return CurLines; }              // the INFO being spoken (Speaking)
    const FNvTopicEntry& Current() const { return CurEntry; }
    // The player picks a row. Runs the speech check (a roll), the begin script, marks the INFO said. Lines() then holds the answer.
    bool Choose(int32 Index);
    // The lines of Lines() were all spoken: runs the end script, follows a follow-up INFO, else builds the next topic list or closes.
    // Returns true while there is something to speak (new Lines()) or to choose (Topics()); false once closed.
    bool Continue();
    void End();                    // closes at once (runs the end script of an INFO that was cut short, as DialogMenu::Close 0x00762160 does)
    UNvGame& GameRef() { return Game; }
    int64 Speaker() const { return SpeakerRef; }
    int64 SpeakerBase() const { return SpeakerBaseId; }
    // Counters for the check.
    int32 ConditionsUnknown = 0;
    TArray<FString> UnknownFunctions;
    TArray<FString> ScriptEffects; // what result scripts did, as text (for the printed script)
    int32 PlayerAv(int32 Av);
    // Preview: picks and lists exactly as Begin/Continue would but changes nothing (no result scripts, no said flags, no player topics).
    bool bDryRun = false;
    TSet<int64> DryTopics;         // topics the previewed lines would have added

private:
    UNvGame& Game; int64 SpeakerRef = 0, SpeakerBaseId = 0, PlayerRef = 0;
    ENvDlgState Phase = ENvDlgState::Idle;
    FNvTopicEntry CurEntry; TArray<FNvLine> CurLines; TArray<FNvTopicEntry> TopicList;
    TArray<TArray<FNvTopicEntry>> ListStack;               // m_kTopicListStack: a failed challenge returns to the list it came from
    enum class EGoodbye : uint8 { InDialogue, Natural, Force, InvalidChoiceList } GoodbyeState = EGoodbye::InDialogue;
    int64 LastInfo = 0;                                    // DAT_011d9518: the INFO whose end script is still to run
    bool bEndScriptDone = true, bBeginScriptDone = true;
    bool bFailedChallenge = false;
    int64 PreviousTopic = 0;
    NvDlg::FData& Data;
    NvDlg::FDlgMemory& Mem;

    const NvDlg::FInfoData* FindMatching(int64 TopicId, bool bFilter, int64 PrevTopic, bool& bDeferred);
    bool InfoValid(const NvDlg::FInfoData& D, bool& bDeferred);
    bool CondsPass(const TArray<FNvCondition>& C, bool& bDeferred);
    bool MakeEntry(FNvTopicEntry& Out, int64 Quest, int64 Topic, const NvDlg::FInfoData& Info, bool bSubstituteRefusal);
    void BuildTopicList(const TArray<int64>& Topics, bool bChoice, int64 PrevTopic, TArray<FNvTopicEntry>& Out);
    void FillLines(const NvDlg::FInfoData& Info, const NvDlg::FTopicData* Topic);
    void RunScript(const NvDlg::FInfoData& Info, int32 Slot);
    void MarkSaid(const NvDlg::FInfoData& Info);
    void AddTopics(const NvDlg::FInfoData& Info);
    void SetCurrentTopic(int64 Topic);
    int32 ChancePercent(const NvDlg::FInfoData& Info);
    bool PlayerDumb();
    bool HasNoRumors();
    bool SaidOnADay(const NvDlg::FInfoData& Info);
    const NvDlg::FInfoData* FindFollowUp(const NvDlg::FInfoData& From);
    bool RollChallenge(const NvDlg::FInfoData& D, bool& bFailed, int32& Xp);
    void CountChoice(const NvDlg::FInfoData& D, bool bChallenge, int32 Xp, bool bWasNew);
    void Start(const FNvTopicEntry& E);                    // speak an entry: scripts, said flags, lines
    void CloseNow();

public:
    // Say / SayTo / barks: first INFO of the topic whose conditions pass. Returns the INFO id or 0.
    int64 SayTopic(int64 TopicId, TArray<FNvLine>* Out, bool bRunScripts);
};

// ---------------------------------------------------------------------------------------------------------------------------
// Seams for the lead.
void NvResetSaidOnce(UNvGame& Game, int64 QuestId);            // ResetQuest: clears the said mark of the say-once INFOs of a quest (TESTopic_ClearAllSaidOnceInfosForQuest 0x00619b60)
bool NvStartConversation(UNvGame& Game, int64 SpeakerRef);     // activating an NPC: greeting, menu, delegates. False = nothing to say
FNvConversation* NvActiveConversation(UNvGame& Game);          // the open conversation or null
void NvEndConversation(UNvGame& Game);

// Say / SayTo / combat barks: the first INFO of the topic whose conditions pass (speaker = subject, listener = target), result script run,
// said flags set, UNvGame::OnSay broadcast with the voice path. Returns the INFO id (0 = nothing passed) and fills OutLines.
int64 NvSayTopic(UNvGame& Game, int64 SpeakerRef, int64 TopicId, int64 ListenerRef, TArray<FNvLine>* OutLines = nullptr, bool bRunScripts = true);
int64 NvStockTopic(UNvGame& Game, const TCHAR* EditorId);      // "GREETING", "Attack", "Hit", "Death", "Hello", "Goodbye" ... by editor id
void NvSpeakIdles(UNvGame& Game, int64 SpeakerRef, int64 ListenerRef, const FNvLine& Line);   // a line starts: its speaker idle on the speaker, its listener idle on the listener (0x008a20d0)

// Voice file of one response of an INFO, built the way the game's files are named (see NvDialogue.cpp NvVoiceName).
// VoiceTypeEditorId empty = take the INFO's speaker, else the base actor's voice type.
FString NvVoicePath(UNvGameReader& Reader, int64 InfoId, int32 ResponseNumber, int64 SpeakerBaseId, const FString& VoiceTypeEditorId = FString(), const TCHAR* Ext = TEXT("ogg"));
FString NvVoiceTypeOf(UNvGameReader& Reader, int64 ActorBaseId);   // editor id of the actor's voice type (template and race fallback), empty = none
bool NvAssetExists(UNvGameReader& Reader, const FString& RelativePath);   // fast existence test against the archive and loose file index

// The dialogue menu (game XML dialog_menu.xml through the tile system), painted by FNvHud's SNvHudWidget.
class FNvDialogueMenu
{
public:
    bool Load(UNvGameReader& Reader, FString& Error);            // loads menus/dialog/dialog_menu.xml
    // Writes what DialogMenu::LoadTopicsList / BeginDialogueResponse write: speaker name tile, subtitle tile, topic list items, the three user traits.
    void Fill(FNvConversation& Conv, int32 LineIndex);
    FNvTile* Tile(const TCHAR* Name) const;
    void HighlightRow(int32 Index);                              // move the list highlight box to row Index (ListBox_ItemChange_UpdateHighlightBoxPos 0x0071a740)
    FNvHud Hud; FNvMenuStats& Stats = Hud.Stats; FNvTile* Root = nullptr;   // painted by SNvHudWidget (Hud.MakeWidget), as the character screens are
    FString Report;                                              // what Fill wrote last (for the check)
    int32 Highlight = 0;
    TArray<FNvTile*> Items;
};
