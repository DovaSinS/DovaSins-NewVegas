// SPDX-FileCopyrightText: 2026 the DovahKin authors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "CoreMinimal.h"
#include "Math/RandomStream.h"

// New Vegas legacy script engine (SCPT / embedded SCHR+SCDA scripts).
//  * command table  : NvScriptCommands.cpp (opcode, name, params, needs-ref, condition flag)
//  * decoder        : NvScript.cpp (walks any SCDA block, prints it back as text)
//  * runner         : NvScriptRun.cpp (locals, expressions, control flow, Begin-block events, handler table,
//                     simple quest state). Commands that need the live world have NO handler: the runner
//                     records "not implemented: <name>" per run and returns the default (0).
//  * check          : NvScriptCheck.cpp ("Script" check)
// Only depends on NewVegasReader.h and UE. Script bytes are never altered.

class UNvGameReader;
struct FNvRecord;

namespace NvScr
{
// Flow statements (SCRIPT_OUTPUT_FLOW_*)
enum EFlow : uint16
{
    OpBegin = 0x10, OpEnd = 0x11, OpShort = 0x12, OpLong = 0x13, OpFloat = 0x14, OpSet = 0x15, OpIf = 0x16,
    OpElse = 0x17, OpElseIf = 0x18, OpEndIf = 0x19, OpWhile = 0x1A, OpEndWhile = 0x1B, OpRefCall = 0x1C,
    OpScriptName = 0x1D, OpReturn = 0x1E, OpRef = 0x1F
};

// Begin-block types (index into the block table)
enum EBlock : int32
{
    BlockGameMode = 0, BlockMenuMode = 1, BlockOnActivate = 2, BlockOnAdd = 3, BlockOnEquip = 4, BlockOnUnequip = 5,
    BlockOnDrop = 6, BlockSayToDone = 7, BlockOnHit = 8, BlockOnHitWith = 9, BlockOnDeath = 10, BlockOnMurder = 11,
    BlockOnCombatEnd = 12, BlockOnPackageStart = 15, BlockOnPackageDone = 16, BlockScriptEffectStart = 17,
    BlockScriptEffectFinish = 18, BlockScriptEffectUpdate = 19, BlockOnPackageChange = 20, BlockOnLoad = 21,
    BlockOnMagicEffectHit = 22, BlockOnSell = 23, BlockOnTrigger = 24, BlockOnStartCombat = 25,
    BlockOnTriggerEnter = 26, BlockOnTriggerLeave = 27, BlockOnActorEquip = 28, BlockOnActorUnequip = 29,
    BlockOnReset = 30, BlockOnOpen = 31, BlockOnClose = 32, BlockOnGrab = 33, BlockOnRelease = 34,
    BlockOnDestructionStageChange = 35, BlockOnFire = 36, BlockOnNPCActivate = 37
};

// Parameter type ids used by the command table
enum EParamType : uint8
{
    PString = 0, PInt = 1, PFloat = 2, PActorValue = 5, PAxis = 8, PAnimGroup = 10, PQuest = 14, PSex = 18,
    PGlobal = 19, PStage = 23, PCrimeType = 28, PFormType = 32, PMiscStat = 41, PAlignment = 51, PEquipType = 52,
    PCriticalStage = 55
};

struct FParam { uint8 Type = 0; bool bOptional = false; };

struct FCommand
{
    uint16 Opcode = 0;
    FString Name, Short;
    bool bNeedsRef = false;   // needs a calling reference
    bool bCondition = false;  // also usable as a condition function
    bool bHasExecute = false; // has a script-side executor (false = condition-only)
    uint16 Flags = 0;
    TArray<FParam> Params;
    bool IsConsole() const { return Opcode < 0x1000; }
};

struct FBlockType
{
    int32 Id = 0;
    FString Name, Short;
    bool bNeedsRef = false;
    TArray<FParam> Params;
};

const FCommand* FindCommand(uint16 Opcode);
const FCommand* FindCommandByName(const FString& NameOrShort);   // case-insensitive
const TArray<FCommand>& AllCommands();                           // sorted by opcode
// Coverage: how much of the command's own executor is done (see NvScriptCommands.cpp). Why = the reason text.
enum class ENvTier : uint8 { None, Partial, Full };
ENvTier NvCommandTier(uint16 Opcode, FString* Why = nullptr);
const FBlockType* FindBlockType(int32 Id);
const FBlockType* FindBlockTypeByName(const FString& Name);
const TArray<FBlockType>& AllBlockTypes();
const TCHAR* ParamTypeName(uint8 Type);
bool ParamTypeIsReference(uint8 Type);                           // encoded as 'r' + ref-list index

// ---------------------------------------------------------------------------------------------------------
// Decoded script
// ---------------------------------------------------------------------------------------------------------
struct FArg
{
    enum EKind : uint8 { KRef, KStr, KValue, KByte, KShort, KRaw };
    uint8 Type = 0;
    EKind Kind = KRaw;
    int32 Ref = 0;      // Ref: 1-based entry of the script's reference list
    int32 Number = 0;   // Byte / Short
    FString Text;       // Str
    int32 Offset = 0;   // Value: value token bytes inside FProgram::Bytes
    int32 Size = 0;
};

struct FCall
{
    uint16 Opcode = 0;
    int32 RefIndex = 0;                // calling reference (1-based, 0 = none)
    const FCommand* Cmd = nullptr;     // null for Begin-block parameters
    int32 Start = 0, End = 0;          // payload bytes
    TArray<FArg> Args;
    TArray<TPair<int32, int32>> Format; // value tokens after the parameters (ShowMessage etc.): offset,size
    int32 FormatTail = 0;              // trailing bytes after the format values
    int32 Parsed = 0;                  // payload bytes understood
    bool bOk = false;
};

struct FLine
{
    int32 Offset = 0, End = 0;         // whole line (prefix + payload)
    uint16 Op = 0;
    int32 RefIndex = 0;                // reference prefix (0x1C)
    int32 PayStart = 0, PayEnd = 0;
    int32 Parsed = 0;                  // payload bytes understood
    bool bOk = true;
    // Begin
    int32 BlockType = -1;
    uint32 BlockSize = 0;
    int32 BlockEndLine = 0;            // first line after the block's End
    // Set
    TCHAR VarKind = 0;                 // 's','l','f' local/remote variable, 'G' global
    int32 VarRef = 0;                  // ref-list entry for remote variable / global (0 = local)
    int32 VarIndex = 0;
    // Set / If / ElseIf
    int32 ExprOffset = 0, ExprSize = 0;
    // If / ElseIf / Else: number of following lines skipped when the branch is not taken
    int32 Skip = 0;
    // function call, or Begin-block parameters
    FCall Call;
};

struct FLocal { int32 Index = 0; uint8 Type = 0; FString Name; };

// One token of an expression (postfix)
struct FExprTok
{
    bool bOperator = false;
    uint8 OpIndex = 0;       // 2..15 (see GExprOps), 15 = unary minus
    bool bBinary = false;    // operand encoded as a binary value token (variable, call, ...)
    FString Text;            // ASCII literal
    int32 Start = 0, End = 0;
};

struct FValTok
{
    TCHAR Kind = 0;          // 'n','z','s','l','f','G','Z','r','X'
    int32 Index = 0;         // variable id / ref entry
    TCHAR VarKind = 0;       // 'r' tokens: 's','l','f' or 'X'
    int32 VarIndex = 0;      // 'r' + variable
    uint16 Opcode = 0;       // 'X' (also 'r'+'X')
    int32 CallOffset = 0;    // offset of the 'X' token
    double Number = 0;       // 'n','z'
    int32 Size = 0;
};

struct FProgram
{
    // From the record
    int64 RecordId = 0;
    FString RecordSig;
    FString Name;                 // editor id of the record (SCPT) or "<sig>:<id>"
    int32 Stage = -1, Objective = -1, Slot = 0;   // Slot: INFO begin(0)/end(1) result script, PACK 0..2 ...
    int32 SchrType = 0;           // 0 object, 1 quest, 0x100 effect
    uint32 SchrRefCount = 0, SchrSize = 0, SchrVarCount = 0;
    bool bHasSchr = false;
    TArray<uint8> Bytes;          // SCDA, untouched
    FString Source;               // SCTX
    TArray<int64> Refs;           // resolved form ids (0 for variable entries), index = entry-1
    TArray<int32> RefVars;        // SCRV variable index (0 for form entries)
    TArray<FLocal> Locals;

    // Decode results
    TArray<FLine> Lines;
    TArray<uint16> UsedOpcodes;   // every command decoded (nested ones too), in order
    TArray<int32> UsedBlocks;
    TArray<FString> Problems;     // hard problems: structure / opcode / parameters / references
    TArray<FString> Warnings;     // soft: expression depth, if-jump targets, schr size
    int32 BytesConsumed = 0;
    int32 UnknownOpcodes = 0;
    TArray<uint16> UnknownList;   // the unknown opcodes themselves
    bool bDecoded = false;
    bool bCanRun = false;         // decoded completely, every byte understood, no unknown opcode

    bool IsEmpty() const { return Bytes.Num() == 0; }
    bool IsResultScript() const;  // no Begin block: statements run top to bottom

    void Decode();
    FString ToText(TFunction<FString(int64)> FormName = nullptr) const;

    // Low level (decoder and runner). Err (optional) receives the reason of a failure; Rec (optional)
    // receives every command opcode met, nested ones included.
    bool Tokenize(int32 Off, int32 Size, TArray<FExprTok>& Out, FString* Err = nullptr) const;
    bool ReadValueToken(int32 Off, int32 End, FValTok& Out, TArray<uint16>* Rec = nullptr, FString* Err = nullptr) const;
    bool ParseCallAt(int32 XOffset, FCall& Out, TArray<uint16>* Rec = nullptr, FString* Err = nullptr, int32 Limit = -1) const;
    FString ValueToText(int32 Off, const TFunction<FString(int64)>& FormName) const;
    FString ExprToText(int32 Off, int32 Size, const TFunction<FString(int64)>& FormName) const;
    FString CallToText(const FCall& C, const TFunction<FString(int64)>& FormName) const;
    FString RefText(int32 Ref, const TFunction<FString(int64)>& FormName) const;
    FString VarText(int32 Index) const;

    uint16 U16At(int32 Off) const { uint16 V = 0; if (Off >= 0 && Off + 2 <= Bytes.Num()) FMemory::Memcpy(&V, Bytes.GetData() + Off, 2); return V; }
    uint32 U32At(int32 Off) const { uint32 V = 0; if (Off >= 0 && Off + 4 <= Bytes.Num()) FMemory::Memcpy(&V, Bytes.GetData() + Off, 4); return V; }

private:
    bool ParseParams(int32 Start, int32 End, const FCommand* Cmd, const TArray<FParam>& Types, FCall& C, TArray<uint16>* Rec, FString* Err) const;
    void ParseLine(FLine& L);
    bool CheckExpr(int32 Off, int32 Size, FString* Err);
};

// Programs of one record: one per SCHR (INFO has 2, PACK 3, QUST one per stage log entry, ...).
// Empty slots (SCHR without SCDA) are returned too (IsEmpty()).
TArray<TSharedPtr<FProgram>> ProgramsFromRecord(const UNvGameReader& Reader, const FNvRecord& Record);

// ---------------------------------------------------------------------------------------------------------
// Runner
// ---------------------------------------------------------------------------------------------------------
struct FWorld;
struct FRun;
struct FCtx;

// Handler table: opcode -> function. Return false = execution error (script stops). Result = value of the
// command (what an expression sees). The world side fills handlers in by opcode.
using FHandler = bool (*)(FCtx& Ctx, const FCall& Call, double& Result);
TMap<uint16, FHandler>& Handlers();
struct FRegisterHandler { FRegisterHandler(uint16 Opcode, FHandler Fn) { Handlers().Add(Opcode, Fn); } };
bool HasHandler(uint16 Opcode);

struct FInstance
{
    TSharedPtr<const FProgram> Prog;
    int64 Owner = 0;                // form the locals belong to (quest, reference, ...)
    TMap<int32, double> Vars;       // local variables by SLSD index (ints are stored as whole numbers)
    float Timer = 0.f, Accum = 0.f; // quest script delay bookkeeping (Script::Run)
    void Init(const TSharedPtr<const FProgram>& InProg, int64 InOwner);
};

struct FEvent
{
    int32 Block = BlockGameMode;
    bool bHasForm = false; int64 Form = 0;   // OnActivate/OnHit/... actor, OnHitWith object, OnPackage... package
    bool bHasInt = false;  int32 Int = 0;    // MenuMode code, OnDestructionStageChange stage
};

struct FRun
{
    TArray<FString> NotImplemented;          // unique command names that were reached but have no handler
    TMap<FString, int32> NotImplementedCount;
    TArray<FString> Errors;
    TArray<FString> Warnings;
    TArray<FString> Trace;                   // executed set/handled commands (kept short)
    int32 LinesRun = 0, CallsRun = 0, CallsSkipped = 0;
    bool bAborted = false;
    bool bTrace = false;
    void NotImpl(const FString& Name);
    void Error(const FString& Text) { Errors.Add(Text); bAborted = true; }
    void Warn(const FString& Text) { if (Warnings.Num() < 50) Warnings.Add(Text); }
    void Log(const FString& Text) { if (bTrace && Trace.Num() < 400) Trace.Add(Text); }
};

struct FQuestState
{
    bool bLoaded = false;
    bool bRunning = false, bCompleted = false;
    bool bFailed = false, bNameShown = false; // src: TESQuest::SetFailed 0x0060caf0; BGSQuestObjective::SetState 0x005ec5d0 (owner flag 0x20)
    int32 CurrentStage = 0;
    int32 Flags = 0;                    // QUST DATA flags (0x01 start game enabled, 0x08 allow repeated stages)
    float Delay = -1.f;                 // -1 = world default
    int64 ScriptForm = 0;               // SCRI
    TSet<int32> StagesDone;
    TMap<int32, uint8> Objectives;      // bit0 displayed, bit1 completed
    TMap<int32, uint8> StageFlags;      // QSDT flags per stage (1 = completes the quest)
    TSet<int32> ItemsDone;              // stage log entries that ran: stage * 1000 + entry number
    bool bKnownFromRecord = false;
};

// Everything the runner owns: globals, quest bookkeeping, script programs/instances, time, random.
struct FWorld
{
    UNvGameReader* Reader = nullptr;     // optional: lets quests/globals/scripts load from the game files
    double DeltaSeconds = 1.0 / 30.0;    // GetSecondsPassed (frame time)
    double GameHour = 0.0;               // GetCurrentTime
    float QuestDelayDefault = 5.f;       // src: g_011cac68 initializer args: exe VA01037400 "fQuestScriptDelayTime:MAIN", VA0101712c float5; Fallout_default.ini [MAIN]
    FRandomStream Random;
    int64 ActiveQuest = 0;
    TArray<TPair<int64, int32>> QuestNotices; // UE bridge: 0 first displayed objective, 1 completed, 2 failed; separate from general state changes
    TMap<int64, double> Globals;
    TMap<int64, TSharedPtr<FQuestState>> Quests;
    TMap<int64, TSharedPtr<FProgram>> Programs;        // by SCPT form id
    TMap<int64, TSharedPtr<FInstance>> Instances;      // by owner form id (quest / reference)
    TMap<FString, double> GameSettings;
    // Scripts the game stopped for good: an expression error (syntax, stack underflow, divide by zero) makes ScriptRunner write dataSize = 0 into the script
    // (tesscriptrunmanager.cpp ParseBlock 0x005e1550: SET / IF / ELSEIF), so it never runs again. Key = record id * 4096 + program slot.
    TSet<int64> KilledScripts;
    bool bGameSettingsLoaded = false;
    int32 MaxStageDepth = 8;

    FWorld() { Random.Initialize(1234); }
    double GetGlobal(int64 Form, bool& bFound);
    void SetGlobal(int64 Form, double Value) { Globals.Add(Form, double(float(Value))); }
    FQuestState& Quest(int64 Form);                    // loads from the record on first use
    TSharedPtr<FProgram> LoadScript(int64 ScriptForm);
    FInstance* InstanceFor(int64 Form);                // quest / form with a SCRI script; null if none
    FInstance* NewInstance(const TSharedPtr<const FProgram>& Prog, int64 Owner);
    bool GameSetting(const FString& Name, double& Value);
};

struct FCtx
{
    FWorld& World;
    FRun& Run;
    const FProgram& Prog;
    FInstance& Inst;
    int64 Self = 0;                // calling reference of the script (0 = none)
    int64 CallRef = 0;             // calling reference of the command being executed
    int32 Depth = 0;               // nesting of stage-result runs (SetStage inside a stage script)

    FCtx(FWorld& W, FRun& R, FInstance& I, int64 InSelf, int32 InDepth = 0) : World(W), Run(R), Prog(*I.Prog), Inst(I), Self(InSelf), Depth(InDepth) {}
    int64 ResolveRef(int32 RefEntry) const;                 // ref-list entry -> form id (0 if unresolved)
    bool ArgNumber(const FCall& C, int32 Index, double& Out, double Default = 0.0);
    int64 ArgForm(const FCall& C, int32 Index);             // reference parameter -> form id
    bool EvalExpr(int32 Off, int32 Size, double& Out);
    bool EvalValue(int32 Off, int32 Size, double& Out);
    bool ExecCall(const FCall& C, double& Result);
};

// Run every Begin block of the script that matches the event (GameMode, OnActivate, ...).
bool RunEvent(FWorld& World, FInstance& Inst, FRun& Run, const FEvent& Event, int64 Self = 0, int32 Depth = 0);
// Result scripts (quest stage, dialogue result, package, terminal): statements top to bottom, once.
bool RunOnce(FWorld& World, FInstance& Inst, FRun& Run, int64 Self = 0, int32 Depth = 0);
// Quest script tick: honours the quest delay, then runs the GameMode block (Script::Run).
bool RunQuestTick(FWorld& World, FInstance& Inst, FRun& Run, float DeltaSeconds, int32 MenuCode = 0);   // MenuCode != 0: the game is in that menu, the MenuMode blocks run instead of GameMode
// SetStage: marks the stage done, runs that stage's result scripts, completes the quest when flagged.
bool SetQuestStage(FWorld& World, int64 QuestId, int32 Stage, FRun& Run, int32 Depth = 0);
}
