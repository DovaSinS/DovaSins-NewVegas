#pragma once
#include "CoreMinimal.h"
#include "NewVegasReader.h"
#include "NvRules.h"

// New Vegas condition system (CTDA subrecords). Ported from the FNV decompile (fnv_decomp):
// TESConditionItem (tesconditionitem.cpp), PerkEntryConditionSet::ContainsTrait (tescondition.cpp, the AND/OR
// grouping) and the condition functions in tesconditionfunctions.cpp. Decompile addresses are in NvConditions.cpp.
//
// A function that needs the live world and has no answer gives ENvTri::Unknown and its name is returned in the
// result. It never returns a made-up true/false.

enum class ENvParam : uint8
{
    None, Float, Integer, QuestObjective, QuestStage, VariableName, VATSValueParam, ActorValue, Alignment, Axis,
    BodyLocation, CreatureType, CrimeType, CriticalStage, EquipType, FormType, MenuMode, MiscStat, PlayerAction, Sex,
    VATSValueFunction, Form, Actor, ActorBase, Armor, BaseEffect, BaseObject, Casino, Cell, Challenge, Class,
    EffectItem, EncounterZone, Faction, FormList, Furniture, Global, IdleForm, InventoryObject, Note, Owner, Package,
    Perk, Quest, Race, Reference, Region, Reputation, VoiceType, Weapon, Weather, Worldspace
};

// One row of the function table (NvConditionsTable.cpp): the number stored in CTDA, its name and parameter kinds.
struct FNvCondFuncInfo
{
    int32 Index;
    const TCHAR* Name;
    ENvParam P1;
    ENvParam P2;
    uint8 NumParams;     // parameter count in the exe table (optional ones included)
    bool bNeedsRef;      // the game skips the function (result false) when it has no reference to run on
};
extern const FNvCondFuncInfo GNvCondFuncs[];
extern const int32 GNvCondFuncCount;
extern const TCHAR* const GNvFormTypeNames[121];

const FNvCondFuncInfo* NvFindCondFunc(int32 Index);          // null when the index is not in the game's table
bool NvIsFormParam(ENvParam P);                              // parameter holds a form id (file-relative in CTDA)
bool NvCondHandlerImplemented(int32 Index);

enum class ENvCmp : uint8 { Equal, NotEqual, Greater, GreaterEqual, Less, LessEqual };   // CompareFloatsByCondition 0x00681050
enum class ENvRunOn : uint8 { Subject, Target, Reference, CombatTarget, LinkedReference };
enum class ENvTri : uint8 { False, True, Unknown };

// A decoded CTDA. Form parameters are resolved to load-order form ids when the owning record is known.
struct FNvCondition
{
    uint8 RawType = 0;           // first byte: operator in bits 5..7, bit0 OR, bit2 use global
    ENvCmp Op = ENvCmp::Equal;
    bool bOr = false;            // IsFlagSet 0x005ec040: joins this condition to the next with OR
    bool bUseGlobal = false;     // comparison value is a GLOB form (GetValueIsGlobal 0x006814e0)
    float Value = 0.f;           // comparison value when not a global
    int64 GlobalId = 0;          // resolved GLOB id when bUseGlobal
    int32 Function = 0;
    uint32 Param1Raw = 0, Param2Raw = 0;
    int64 Param1Id = 0, Param2Id = 0;   // resolved form ids when the parameter kind is a form (else 0)
    ENvRunOn RunOn = ENvRunOn::Subject;
    uint32 RunOnRaw = 0;
    int64 RefId = 0;             // resolved reference when RunOn == Reference
    int32 ByteSize = 0;          // 20 or 28 (older records have no run-on / reference)
    FString Name() const;
};

// Asks the live game (or a test) for a value. Return false when it does not know.
enum class ENvQ : uint8
{
    ActorValue, BaseActorValue, PermanentActorValue, Level, HealthPercent, FatiguePercent,
    ItemCount,        // Who, A = item (not a list; lists are summed by the evaluator)
    Equipped,         // Who, A = item
    QuestRunning, QuestStage, QuestCompleted,   // A = quest
    StageDone,        // A = quest, B = stage
    QuestVariable,    // A = quest, B = variable index
    ScriptVariable,   // A = reference, B = variable index
    ObjectiveDisplayed, ObjectiveCompleted,     // A = quest, B = objective index
    GlobalValue,      // A = global
    PerkRank,         // Who, A = perk
    FactionRank,      // Who, A = faction (runtime changes); -1 = not a member
    GameTime, DayOfWeek, Random100,
    ReputationValue,  // A = reputation, B = 1 positive / 0 negative
    PCMiscStat, TagSkill, HasNote, MapMarkerVisible, IsHardcore, MenuMode, PlayerFlag,
    ListAdded,        // A = form list, B = form: 1 when a script added it (AddFormToFormList: BGSListForm::IncludeForm puts it in the same list)
    PlayerLook,       // A = 0: 1 when the player is female, A = 1: the player's race (the look the Reflectron set; false = not set, use the NPC_ record)
    Generic          // any other function: Func = index, Who = run-on reference, A = param1, B = param2
};
struct FNvCondQuery
{
    ENvQ Kind = ENvQ::Generic;
    int64 Who = 0;
    int64 A = 0;
    int64 B = 0;
    int32 Func = 0;
};
using FNvValueLookup = TFunction<bool(const FNvCondQuery&, double&)>;

struct FNvCondContext
{
    UNvGameReader* Reader = nullptr;
    FNvRules* Rules = nullptr;       // optional: needed for GMST based functions (XP, alignment, reputation ranks)
    int64 Subject = 0;               // reference or actor base the conditions run on
    int64 Target = 0;                // other party (dialogue target, etc.)
    int64 CombatTarget = 0;
    int64 LinkedRef = 0;
    int64 PlayerRef = 0x14;          // the player's reference: a special form with no record of its own
    int64 PlayerBase = 7;            // the player's NPC_ record in FalloutNV.esm (checked by the Cond check)
    FNvValueLookup Lookup;           // live values; may be empty
    TSharedPtr<struct FNvCondCache> Cache; // filled by the evaluator (records read once)
};

struct FNvCondResult
{
    ENvTri Result = ENvTri::False;   // True only when the whole set is true
    TArray<FString> UnknownFunctions; // names of functions that could not be answered
    int32 Evaluated = 0;
};

// Decode every CTDA of a record (in order). Failures are appended to Errors; a failed field is skipped.
bool NvDecodeCtda(UNvGameReader& Reader, const FNvRecord& Record, const TArray<uint8>& Bytes, FNvCondition& Out, FString& Error);
TArray<FNvCondition> NvReadConditions(UNvGameReader& Reader, const FNvRecord& Record, TArray<FString>* Errors = nullptr);

// One condition. OutValue gets the function result when it was computed.
ENvTri NvEvaluateCondition(const FNvCondition& C, FNvCondContext& Ctx, double* OutValue = nullptr, FString* UnknownName = nullptr);
// The whole list with the game's AND/OR grouping (PerkEntryConditionSet::ContainsTrait 0x00680c60).
// An empty list passes (the game returns true there).
FNvCondResult NvEvaluateConditions(const TArray<FNvCondition>& List, FNvCondContext& Ctx);
