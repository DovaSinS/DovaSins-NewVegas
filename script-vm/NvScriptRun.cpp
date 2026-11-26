// SPDX-FileCopyrightText: 2026 the DovahKin authors
// SPDX-License-Identifier: GPL-3.0-or-later
// Parts of this file follow functions of FalloutNV.exe 1.4.0.525 as rebuilt by the fnv_decomp project
// (github.com/momusdigital/fnv_decomp, CC0-1.0); the @fnv / port: tags name each one. The game logic
// they describe belongs to its owners (Bethesda Softworks / ZeniMax); no rights in it are claimed here.
// New Vegas script runner: local variables, expression evaluation, control flow, Begin-block events,
// one-shot result scripts, a simple quest state map, and the ONE handler table (opcode -> function).
// Commands with no handler are recorded per run as "not implemented: <name>" and answer 0; they are never
// reported as executed. Ported from the game's script runner, see the @fnv comments.
#include "NvScript.h"
#include "NewVegasReader.h"
#include "NvGame.h"
#include "NvConditions.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Engine/GameInstance.h"

namespace NvScr
{
TMap<uint16, FHandler>& Handlers() { static TMap<uint16, FHandler> M; return M; }
bool HasHandler(uint16 Opcode) { return Handlers().Contains(Opcode); }

void FRun::NotImpl(const FString& Name)
{
    int32& C = NotImplementedCount.FindOrAdd(Name);
    if (C++ == 0) NotImplemented.Add(Name);
    ++CallsSkipped;
}

void FInstance::Init(const TSharedPtr<const FProgram>& InProg, int64 InOwner)
{
    Prog = InProg; Owner = InOwner; Vars.Reset(); Timer = 0.f; Accum = 0.f;
    if (Prog) for (const FLocal& L : Prog->Locals) Vars.Add(L.Index, 0.0);
}

// ------------------------------------------------------------------------------------------------ world
namespace
{
uint32 U32Of(const TArray<uint8>& B, int32 O = 0) { uint32 V = 0; if (B.Num() >= O + 4) FMemory::Memcpy(&V, B.GetData() + O, 4); return V; }
float F32Of(const TArray<uint8>& B, int32 O = 0) { float V = 0; if (B.Num() >= O + 4) FMemory::Memcpy(&V, B.GetData() + O, 4); return V; }
double FormToDouble(int64 Form) { double V = 0; const uint32 Id = uint32(Form); FMemory::Memcpy(&V, &Id, 4); return V; }
int64 DoubleToForm(double V) { uint32 Id = 0; FMemory::Memcpy(&Id, &V, 4); return Id; }
int32 ToInt(double V) { return V >= 2147483647.0 ? MAX_int32 : (V <= -2147483648.0 ? MIN_int32 : int32(V)); }
struct FVal { bool bFloat; double V; };
// @fnv 0x004b1230: an ASCII literal made only of digits (and a leading '-') is an int, anything else a float
bool IsIntLiteral(const FString& S)
{
    for (int32 I = 0; I < S.Len(); ++I) if (!(FChar::IsDigit(S[I]) || (I == 0 && S[I] == '-'))) return false;
    return !S.IsEmpty();
}
}

double FWorld::GetGlobal(int64 Form, bool& bFound)
{
    bFound = true;
    if (const double* V = Globals.Find(Form)) return *V;
    FNvRecord R; FString Err;
    if (Reader && Reader->ReadRecord(Form, R, Err) && R.Signature == TEXT("GLOB"))
        for (const FNvField& F : R.Fields)
            if (F.Signature == TEXT("FLTV")) { const double V = F32Of(F.Bytes); Globals.Add(Form, V); return V; }
    bFound = false; return 0.0;
}

FQuestState& FWorld::Quest(int64 Form)
{
    TSharedPtr<FQuestState>& Slot = Quests.FindOrAdd(Form);
    if (!Slot) Slot = MakeShared<FQuestState>();
    FQuestState& Q = *Slot;
    if (Q.bLoaded) return Q;
    Q.bLoaded = true;
    FNvRecord R; FString Err;
    if (!Reader || !Reader->ReadRecord(Form, R, Err) || R.Signature != TEXT("QUST")) return Q;
    Q.bKnownFromRecord = true; int32 Stage = -1;
    for (const FNvField& F : R.Fields)
    {
        if (F.Signature == TEXT("DATA") && F.Bytes.Num() >= 8) { Q.Flags = F.Bytes[0]; const float D = F32Of(F.Bytes, 4); if (D > 0) Q.Delay = D; }
        else if (F.Signature == TEXT("SCRI") && F.Bytes.Num() >= 4) Q.ScriptForm = Reader->ResolveReference(R, U32Of(F.Bytes));
        else if (F.Signature == TEXT("INDX") && F.Bytes.Num() >= 2) { uint16 V; FMemory::Memcpy(&V, F.Bytes.GetData(), 2); Stage = int16(V); }
        else if (F.Signature == TEXT("QSDT") && F.Bytes.Num() >= 1 && Stage >= 0) Q.StageFlags.Add(Stage, F.Bytes[0]);
        else if (F.Signature == TEXT("QOBJ") && F.Bytes.Num() >= 4) Q.Objectives.Add(int32(U32Of(F.Bytes)), 0);
    }
    Q.bRunning = (Q.Flags & 1) != 0;
    return Q;
}

TSharedPtr<FProgram> FWorld::LoadScript(int64 ScriptForm)
{
    if (const TSharedPtr<FProgram>* P = Programs.Find(ScriptForm)) return *P;
    TSharedPtr<FProgram> Prog;
    FNvRecord R; FString Err;
    if (Reader && Reader->ReadRecord(ScriptForm, R, Err) && R.Signature == TEXT("SCPT"))
    {
        TArray<TSharedPtr<FProgram>> All = ProgramsFromRecord(*Reader, R);
        if (All.Num()) Prog = All[0];
    }
    Programs.Add(ScriptForm, Prog);
    return Prog;
}

FInstance* FWorld::NewInstance(const TSharedPtr<const FProgram>& Prog, int64 Owner)
{
    TSharedPtr<FInstance> I = MakeShared<FInstance>(); I->Init(Prog, Owner);
    Instances.Add(Owner, I);
    return I.Get();
}

FInstance* FWorld::InstanceFor(int64 Form)
{
    if (const TSharedPtr<FInstance>* I = Instances.Find(Form)) return I->Get();
    if (!Reader || Form <= 0) return nullptr;
    FNvRecord R; FString Err;
    if (!Reader->ReadRecord(Form, R, Err)) return nullptr;
    if (R.Signature == TEXT("REFR") || R.Signature == TEXT("ACHR") || R.Signature == TEXT("ACRE"))
    {   // a placed reference runs the script of its base object
        int64 Base = 0;
        for (const FNvField& F : R.Fields) if (F.Signature == TEXT("NAME") && F.Bytes.Num() >= 4) { Base = Reader->ResolveReference(R, U32Of(F.Bytes)); break; }
        if (!Base || !Reader->ReadRecord(Base, R, Err)) return nullptr;
    }
    int64 Script = 0;
    if (R.Signature == TEXT("QUST")) Script = Quest(Form).ScriptForm;
    else for (const FNvField& F : R.Fields) if (F.Signature == TEXT("SCRI") && F.Bytes.Num() >= 4) { Script = Reader->ResolveReference(R, U32Of(F.Bytes)); break; }
    if (!Script) return nullptr;
    TSharedPtr<FProgram> Prog = LoadScript(Script);
    return Prog ? NewInstance(Prog, Form) : nullptr;
}

bool FWorld::GameSetting(const FString& Name, double& Value)
{
    if (!bGameSettingsLoaded && Reader)
    {
        bGameSettingsLoaded = true;
        for (int64 Id : Reader->ListRecords(TEXT("GMST")))
        {
            FNvRecord R; FString Err;
            if (!Reader->ReadRecord(Id, R, Err) || R.EditorId.IsEmpty()) continue;
            for (const FNvField& F : R.Fields)
                if (F.Signature == TEXT("DATA") && F.Bytes.Num() >= 4)
                {
                    const TCHAR K = R.EditorId[0];
                    if (K == 'f') GameSettings.Add(R.EditorId.ToLower(), F32Of(F.Bytes));
                    else if (K == 'i') GameSettings.Add(R.EditorId.ToLower(), double(int32(U32Of(F.Bytes))));
                }
        }
    }
    if (const double* V = GameSettings.Find(Name.ToLower())) { Value = *V; return true; }     // a plugin's record wins
    return NvGmstDefault(Name, Value);                                                          // else the engine's built-in default (read from the exe, NvRules.cpp)
}

// ------------------------------------------------------------------------------------------------ context
int64 FCtx::ResolveRef(int32 Entry) const
{
    if (Entry < 1 || Entry > Prog.Refs.Num()) return 0;
    if (Prog.RefVars[Entry - 1] != 0)
    {
        const double* V = Inst.Vars.Find(Prog.RefVars[Entry - 1]);
        return V ? DoubleToForm(*V) : 0;
    }
    return Prog.Refs[Entry - 1];
}

bool FCtx::ArgNumber(const FCall& C, int32 Index, double& Out, double Default)
{
    if (!C.Args.IsValidIndex(Index)) { Out = Default; return true; }
    const FArg& A = C.Args[Index];
    if (A.Kind == FArg::KValue) return EvalValue(A.Offset, A.Size, Out);
    if (A.Kind == FArg::KByte || A.Kind == FArg::KShort) { Out = A.Number; return true; }
    Out = Default; return false;
}

int64 FCtx::ArgForm(const FCall& C, int32 Index)
{
    return (C.Args.IsValidIndex(Index) && C.Args[Index].Kind == FArg::KRef) ? ResolveRef(C.Args[Index].Ref) : 0;
}

// One value token (ReadScriptValue).
// @fnv 0x005ac7a0
bool FCtx::EvalValue(int32 Off, int32 Size, double& Out)
{
    FValTok T; FString Err;
    if (!Prog.ReadValueToken(Off, Off + Size, T, nullptr, &Err)) { Run.Error(FString::Printf(TEXT("%s: bad value token: %s"), *Prog.Name, *Err)); return false; }
    auto LocalVar = [&](FInstance& In, int32 Index, double& V)
    {
        if (const double* P = In.Vars.Find(Index)) { V = *P; return true; }
        Run.Warn(FString::Printf(TEXT("%s: variable id %d not found"), *Prog.Name, Index)); V = 0.0; return true;
    };
    switch (T.Kind)
    {
    case 'n': case 'z': Out = T.Number; return true;
    case 's': case 'l': case 'f': return LocalVar(Inst, T.Index, Out);
    case 'G':
    {
        bool bFound = false; const int64 Form = Prog.RefVars[T.Index - 1] ? ResolveRef(T.Index) : Prog.Refs[T.Index - 1];
        Out = World.GetGlobal(Form, bFound);
        if (!bFound) { Run.Error(FString::Printf(TEXT("%s: global %08X not found"), *Prog.Name, uint32(Form))); return false; }
        return true;
    }
    case 'Z': Out = FormToDouble(ResolveRef(T.Index)); return true;
    case 'r':
    {
        const int64 Form = ResolveRef(T.Index);
        if (!Form)
        {
            if (Prog.RefVars[T.Index - 1] != 0) { Out = 0.0; return true; }   // unset reference variable
            Run.Error(FString::Printf(TEXT("%s: unresolved reference in expression"), *Prog.Name)); return false;
        }
        if (T.VarKind == 'X')
        {
            FCall Sub; if (!Prog.ParseCallAt(T.CallOffset, Sub)) return false;
            Sub.RefIndex = T.Index; return ExecCall(Sub, Out);
        }
        FInstance* Target = (Form == Inst.Owner) ? &Inst : World.InstanceFor(Form);
        if (!Target) { Run.Error(FString::Printf(TEXT("%s: form %08X has no script variables"), *Prog.Name, uint32(Form))); return false; }
        return LocalVar(*Target, T.VarIndex, Out);
    }
    case 'X':
    {
        FCall Sub; if (!Prog.ParseCallAt(T.CallOffset, Sub)) return false;
        return ExecCall(Sub, Out);
    }
    default: break;
    }
    return false;
}

// Expression evaluator (postfix). Integer literals are ints, everything read from a variable is a float;
// comparisons and logic give ints; int/int divides as ints. src: ExpressionEvaluator::Eval 0x00593db0 (idvspline.cpp): the end of the expression must leave exactly one
// value on the stack, else EXPRESSION_ERROR_SYNTAX (so the 3 expressions the decoder warns about stop their script here, as in the game).
// The if-jumps that land oddly (5) and the SCHR variable counts that differ from SLSD (310) need nothing: ScriptRunner::ParseBlock 0x005e1550 just skips `skipCount` lines
// (lineOffset += skipCount) wherever that lands, and the locals come from the SLSD list (a SET of an id not in it only warns).
// @fnv 0x00593db0
bool FCtx::EvalExpr(int32 Off, int32 Size, double& Out)
{
    Out = 0.0;
    if (!Size) return true;
    TArray<FExprTok> Toks; FString Err;
    const int64 Key = Prog.RecordId * 4096 + Prog.Slot;
    // An expression error: the game warns and writes dataSize = 0 into the script (it never runs again), then stops the run.
    if (!Prog.Tokenize(Off, Size, Toks, &Err)) { World.KilledScripts.Add(Key); Run.Error(FString::Printf(TEXT("%s: expression: %s"), *Prog.Name, *Err)); return false; }
    TArray<FVal, TInlineAllocator<16>> St;
    auto Fail = [&](const TCHAR* Why) { World.KilledScripts.Add(Key); Run.Error(FString::Printf(TEXT("%s: expression error: %s"), *Prog.Name, Why)); return false; };
    for (const FExprTok& T : Toks)
    {
        if (!T.bOperator)
        {
            FVal V; V.bFloat = true; V.V = 0;
            if (T.bBinary) { if (!EvalValue(T.Start, T.End - T.Start, V.V)) return false; }
            else if (IsIntLiteral(T.Text)) { V.bFloat = false; V.V = double(ToInt(double(FCString::Atoi64(*T.Text)))); }
            else V.V = FCString::Atod(*T.Text);
            St.Add(V); continue;
        }
        if (St.Num() < 1) return Fail(TEXT("stack underflow"));
        const FVal R = St.Pop();
        if (T.OpIndex == 15) { FVal N; N.bFloat = R.bFloat; N.V = R.bFloat ? -R.V : double(int32(0u - uint32(int32(R.V)))); St.Add(N); continue; }
        if (St.Num() < 1) return Fail(TEXT("stack underflow"));
        const FVal L = St.Pop();
        const bool bInts = !L.bFloat && !R.bFloat;
        FVal Res; Res.bFloat = false; Res.V = 0;
        switch (T.OpIndex)
        {
        case 2: Res.V = (L.V != 0 && R.V != 0) ? 1 : 0; break;
        case 3: Res.V = (L.V != 0 || R.V != 0) ? 1 : 0; break;
        case 4: Res.V = L.V <= R.V; break;
        case 5: Res.V = L.V < R.V; break;
        case 6: Res.V = L.V >= R.V; break;
        case 7: Res.V = L.V > R.V; break;
        case 8: Res.V = L.V == R.V; break;
        case 9: Res.V = L.V != R.V; break;
        case 10: case 11: case 12:
            if (bInts)
            {
                const uint32 A = uint32(int32(L.V)), B = uint32(int32(R.V));
                Res.V = double(int32(T.OpIndex == 10 ? A - B : (T.OpIndex == 11 ? A + B : A * B)));
            }
            else { Res.bFloat = true; Res.V = T.OpIndex == 10 ? L.V - R.V : (T.OpIndex == 11 ? L.V + R.V : L.V * R.V); }
            break;
        case 13: case 14:
            if (T.OpIndex == 14 ? ToInt(R.V) == 0 : R.V == 0) return Fail(TEXT("divide by zero"));
            if (bInts)
            {
                const int32 A = int32(L.V), B = int32(R.V);
                Res.V = (B == -1) ? (T.OpIndex == 13 ? double(int32(0u - uint32(A))) : 0.0) : double(T.OpIndex == 13 ? A / B : A % B);
            }
            else
            {
                Res.bFloat = true;
                if (T.OpIndex == 13) Res.V = L.V / R.V;
                else { const int32 B = ToInt(R.V); Res.V = (B == -1) ? 0.0 : double(ToInt(L.V) % B); }
            }
            break;
        default: return Fail(TEXT("unhandled operator"));
        }
        St.Add(Res);
    }
    if (St.Num() != 1) return Fail(TEXT("syntax (stack does not end with one value)"));
    Out = St[0].V; return true;
}

// Execute one command through the handler table.
// @fnv 0x005e1550
bool FCtx::ExecCall(const FCall& C, double& Result)
{
    Result = 0.0;
    if (!C.Cmd) { Run.Error(TEXT("unknown command")); return false; }
    const FHandler* H = Handlers().Find(C.Opcode);
    if (!H) { Run.NotImpl(C.Cmd->Name); return true; }    // documented default: 0, never "executed"
    int64 Ref = C.RefIndex ? ResolveRef(C.RefIndex) : Self;
    if (C.RefIndex && !Ref && Prog.RefVars.IsValidIndex(C.RefIndex - 1) && Prog.RefVars[C.RefIndex - 1] == 0)
    { Run.Error(FString::Printf(TEXT("Unknown reference object for function '%s'. Execution of script '%s' stopped."), *C.Cmd->Name, *Prog.Name)); return false; }
    if (C.Cmd->bNeedsRef && !Ref)
    { Run.Error(FString::Printf(TEXT("Script '%s': Function '%s' requires a reference."), *Prog.Name, *C.Cmd->Name)); return false; }
    const int64 Saved = CallRef; CallRef = Ref;
    // Diagnostic only: retain provenance before a message reaches the HUD; does not change script execution.
    if ((C.Opcode == 0x1059 || C.Opcode == 0x11B9) && FParse::Param(FCommandLine::Get(), TEXT("NvTrace")))
        UE_LOG(LogTemp, Display, TEXT("NVTRACE message-call script=%08X name=%s self=%08X ref=%08X command=%s"), uint32(Prog.RecordId), *Prog.Name, uint32(Self), uint32(Ref), *Prog.CallToText(C, nullptr));
    const bool bOk = (*H)(*this, C, Result);
    CallRef = Saved;
    if (!bOk) { Run.Error(FString::Printf(TEXT("Failed to execute function '%s' of script '%s'."), *C.Cmd->Name, *Prog.Name)); return false; }
    ++Run.CallsRun;
    if (Run.bTrace) Run.Log(FString::Printf(TEXT("%s -> %g"), *Prog.CallToText(C, nullptr), Result));
    return true;
}

namespace
{
const int32 IfActive = 1, IfPassed = 2;

// Lines [First, Last) of the script. Returns false on Return or error.
// @fnv 0x005e1160
bool ExecRange(FCtx& C, int32 First, int32 Last)
{
    const FProgram& P = C.Prog; FRun& Run = C.Run;
    int32 IfStack[10] = {}; int32 IfDepth = 0; int32 Skip = 0;
    Last = FMath::Min(Last, P.Lines.Num());
    for (int32 I = First; I < Last; ++I)
    {
        if (Skip > 0) { --Skip; continue; }
        const FLine& L = P.Lines[I];
        ++Run.LinesRun;
        if (Run.LinesRun > 200000) { Run.Error(TEXT("line limit exceeded")); return false; }
        switch (L.Op)
        {
        case OpScriptName: case OpEnd: break;
        case OpBegin: I = FMath::Max(I, L.BlockEndLine - 1); break;
        case OpReturn: return false;
        case OpSet:
        {
            double V = 0;
            if (!C.EvalExpr(L.ExprOffset, L.ExprSize, V)) return false;
            if (L.VarKind == 'G')
            {
                const int64 Form = P.Refs.IsValidIndex(L.VarRef - 1) ? (P.RefVars[L.VarRef - 1] ? C.ResolveRef(L.VarRef) : P.Refs[L.VarRef - 1]) : 0;
                if (!Form) { Run.Error(FString::Printf(TEXT("%s: Invalid variable type for SET"), *P.Name)); return false; }
                C.World.SetGlobal(Form, V);
                Run.Log(FString::Printf(TEXT("set global %08X = %g"), uint32(Form), double(float(V))));
                break;
            }
            FInstance* Target = &C.Inst;
            if (L.VarRef)
            {
                const int64 Form = C.ResolveRef(L.VarRef);
                Target = (Form && Form == C.Inst.Owner) ? &C.Inst : (Form ? C.World.InstanceFor(Form) : nullptr);
                if (!Target) { Run.Error(FString::Printf(TEXT("%s: Missing script variables on object for SET"), *P.Name)); return false; }
            }
            double* Slot = Target->Vars.Find(L.VarIndex);
            if (!Slot) { Run.Warn(FString::Printf(TEXT("%s: Trying to set variable id %d -- variable not found"), *P.Name, L.VarIndex)); break; }
            *Slot = (L.VarKind == 'f') ? V : double(ToInt(V));
            if (Run.bTrace) Run.Log(FString::Printf(TEXT("set %s%s = %g"), L.VarRef ? TEXT("remote ") : TEXT(""), *P.VarText(L.VarIndex), *Slot));
            break;
        }
        case OpIf: case OpElseIf:
        {
            if (L.Op == OpIf)
            {
                if (IfStack[IfDepth] && IfDepth < 9) ++IfDepth;
                IfStack[IfDepth] = IfActive;
            }
            double V = 0; bool bTake = false;
            if (!(IfStack[IfDepth] & IfPassed)) { if (!C.EvalExpr(L.ExprOffset, L.ExprSize, V)) return false; bTake = V != 0; }
            if (bTake) IfStack[IfDepth] |= IfPassed; else Skip += L.Skip;
            break;
        }
        case OpElse:
            if (!(IfStack[IfDepth] & IfPassed)) IfStack[IfDepth] |= IfPassed; else Skip += L.Skip;
            break;
        case OpEndIf:
            IfStack[IfDepth] = 0; if (IfDepth) --IfDepth;
            break;
        default:
        {
            double R = 0;
            if (!C.ExecCall(L.Call, R)) return false;
            break;
        }
        }
        if (Run.bAborted) return false;
    }
    return true;
}

bool BlockMatches(FCtx& C, const FLine& L, const FEvent& E)
{
    if (L.BlockType != E.Block) return false;
    if (!L.Call.Args.Num()) return true;
    const FArg& A = L.Call.Args[0];
    if (A.Kind == FArg::KRef) return E.bHasForm && C.ResolveRef(A.Ref) == E.Form;
    if (A.Kind == FArg::KValue) { double V = 0; return E.bHasInt && C.EvalValue(A.Offset, A.Size, V) && ToInt(V) == E.Int; }
    return true;
}
}

bool RunEvent(FWorld& World, FInstance& Inst, FRun& Run, const FEvent& Event, int64 Self, int32 Depth)
{
    if (!Inst.Prog || !Inst.Prog->bCanRun) { Run.Error(TEXT("script is not runnable")); return false; }
    if (World.KilledScripts.Contains(Inst.Prog->RecordId * 4096 + Inst.Prog->Slot)) return false;   // stopped for good by an earlier expression error
    FCtx C(World, Run, Inst, Self, Depth); const FProgram& P = *Inst.Prog;
    for (int32 I = 0; I < P.Lines.Num();)
    {
        const FLine& L = P.Lines[I];
        if (L.Op != OpBegin || L.BlockType < 0) { ++I; continue; }
        const int32 EndLine = FMath::Max(L.BlockEndLine, I + 1);
        if (BlockMatches(C, L, Event) && !ExecRange(C, I + 1, EndLine)) break;   // Return / error ends the run
        if (Run.bAborted) break;
        I = EndLine;
    }
    return !Run.bAborted;
}

bool RunOnce(FWorld& World, FInstance& Inst, FRun& Run, int64 Self, int32 Depth)
{
    if (!Inst.Prog || !Inst.Prog->bCanRun) { Run.Error(TEXT("script is not runnable")); return false; }
    if (World.KilledScripts.Contains(Inst.Prog->RecordId * 4096 + Inst.Prog->Slot)) return false;   // stopped for good by an earlier expression error
    FCtx C(World, Run, Inst, Self, Depth);
    ExecRange(C, 0, Inst.Prog->Lines.Num());
    return !Run.bAborted;
}

static FNvUnproven U_ResetQuestName(TEXT("Script"), TEXT("ResetQuest clearing the already-announced quest-name flag"), TEXT("todo: 0x0060d720 TESQuest::ProcessEntries_0060d720: tesquest.cpp ProcessEntries_0060d720 ends in SetFlag20(false), but that body is explicitly marked GUESS, confidence low; no confirmed implementation found. The notice flag is not cleared by ResetQuest until verified"));
// @fnv 0x005ac1e0
bool RunQuestTick(FWorld& World, FInstance& Inst, FRun& Run, float DeltaSeconds, int32 MenuCode)
{
    if (!Inst.Prog || Inst.Prog->Bytes.Num() <= 4) return false;
    const bool bQuest = Inst.Prog->SchrType == 1;
    if (bQuest && Inst.Timer > 0.f)
    {
        Inst.Timer -= DeltaSeconds; Inst.Accum += DeltaSeconds;
        if (Inst.Timer > 0.f) return false;
    }
    World.DeltaSeconds = DeltaSeconds;
    // src: the MenuMode block executor 0x005c4240 answers through the MenuMode condition with the block's menu id; the same Script::Run 0x005ac1e0 runs in both modes
    FEvent E; E.Block = MenuCode ? BlockMenuMode : BlockGameMode; E.bHasInt = MenuCode != 0; E.Int = MenuCode;
    const bool bOk = RunEvent(World, Inst, Run, E, 0);
    // src: Script::Run 0x005ac1e0: delay is added only when g_011cac68 >0. Its initializer uses
    // exe VA01037400 "fQuestScriptDelayTime:MAIN" and VA0101712c float5 (units.json/global_object_initializers.cpp).
    // the quest's own delay value, when above 0, replaces the setting's value as the amount added. Then the "time since the last run" starts again.
    if (bQuest)
    {
        if (World.QuestDelayDefault > 0.f)
        {
            float Delay = World.QuestDelayDefault;
            if (Inst.Owner) { const float D = World.Quest(Inst.Owner).Delay; if (D > 0.f) Delay = D; }
            Inst.Timer += Delay; Inst.Accum = 0.f;
        }
    }
    return bOk;
}

// SetStage. The game's TESQuest::IsStageComplete (0x0060d510, the name is wrong: it is the stage setter the SetStage command uses):
//   - no stage with that index in the quest -> nothing happens;
//   - the quest is started (SetEnabled(true)) unless it is completed and "allow repeated stages" (flag 0x08) is off;
//   - the quest's current stage becomes the larger of the old one and this one;
//   - the stage is marked done (TESQuestStage_SetDone 0x0060f4a0) only when it was not done yet, or repeats are allowed; then every log entry (item)
//     of the stage runs QuestStage::MarkDone 0x0060fb60: the entry's conditions (player as subject) must pass; it then ends the quest (QSDT flag 1,
//     TESQuest::SetCompleted) or fails it (flag 2, TESQuest::SetFailed, which also sets "completed"), and runs its result script.
// src: tesquest.cpp 0x0060d510 / 0x0060c9c0 / 0x0060ca30 / 0x0060caf0, tesqueststage.cpp 0x0060f4a0 / 0x0060fb60.
// Not done: the HUD quest-name pop-up and the quests-completed stat on completion (SetCompleted), objective completion flag of the entry.
static void CompleteQuest(FWorld& World, int64 Id, bool bFailed)
{
    FQuestState& Q = World.Quest(Id);
    if (Q.bCompleted) return; // src: TESQuest::SetFailed 0x0060caf0 and SetCompleted 0x0060ca30
    Q.bCompleted = true; Q.bFailed = bFailed;
    World.QuestNotices.Emplace(Id, bFailed ? 2 : 1);
}

bool SetQuestStage(FWorld& World, int64 QuestId, int32 Stage, FRun& Run, int32 Depth)
{
    FQuestState& Q = World.Quest(QuestId);
    FNvRecord R; FString Err;
    if (!World.Reader || !World.Reader->ReadRecord(QuestId, R, Err) || R.Signature != TEXT("QUST"))
    {   // no record to read the stage list from (only the plain script check gets here with made-up quests)
        Run.Warn(FString::Printf(TEXT("SetStage %08X %d: no quest record"), uint32(QuestId), Stage)); return true;
    }
    struct FItem { int32 Stage = -1; uint8 Flags = 0; TArray<TArray<uint8>> Ctda; int32 Prog = -1; };
    TArray<FItem> Items; bool bStageExists = false; int32 CurStage = -1, Schr = 0;
    for (const FNvField& F : R.Fields)
    {
        if (F.Signature == TEXT("INDX") && F.Bytes.Num() >= 2) { uint16 V; FMemory::Memcpy(&V, F.Bytes.GetData(), 2); CurStage = int16(V); if (CurStage == Stage) bStageExists = true; }
        else if (F.Signature == TEXT("QOBJ")) CurStage = -1;
        else if (F.Signature == TEXT("QSDT") && CurStage >= 0 && F.Bytes.Num() >= 1) { FItem& I = Items.AddDefaulted_GetRef(); I.Stage = CurStage; I.Flags = F.Bytes[0]; }
        else if (F.Signature == TEXT("CTDA") && Items.Num() && Items.Last().Stage == CurStage) Items.Last().Ctda.Add(F.Bytes);
        else if (F.Signature == TEXT("SCHR")) { if (Items.Num() && Items.Last().Stage == CurStage && Items.Last().Prog < 0) Items.Last().Prog = Schr; ++Schr; }
    }
    if (!bStageExists) { Run.Log(FString::Printf(TEXT("SetStage %08X %d ignored: the quest has no such stage"), uint32(QuestId), Stage)); return true; }
    const bool bRepeat = (Q.Flags & 8) != 0;
    if (!Q.bCompleted || bRepeat) Q.bRunning = true;
    Q.CurrentStage = FMath::Max(Q.CurrentStage, Stage);
    Run.Log(FString::Printf(TEXT("quest %08X stage -> %d"), uint32(QuestId), Stage));
    if (Q.StagesDone.Contains(Stage) && !bRepeat) { Run.Log(FString::Printf(TEXT("SetStage %08X %d: already done, entries not run again"), uint32(QuestId), Stage)); return true; }
    Q.StagesDone.Add(Stage);
    bool bOk = true;
    TArray<TSharedPtr<FProgram>> Progs;
    if (World.Reader && Depth < World.MaxStageDepth) Progs = ProgramsFromRecord(*World.Reader, R);
    else if (World.Reader) Run.Warn(TEXT("SetStage nesting limit reached"));
    UNvGame* Game = NvGameFor(World);
    int32 ItemNo = 0;
    for (const FItem& I : Items)
    {
        if (I.Stage != Stage) continue;
        const int32 Key = Stage * 1000 + ItemNo++;
        if (Q.ItemsDone.Contains(Key) && !bRepeat) { Run.Warn(FString::Printf(TEXT("quest %08X stage %d entry already done"), uint32(QuestId), Stage)); continue; }   // QuestStage::MarkDone: warning and return
        TArray<FNvCondition> Conds;
        for (const TArray<uint8>& B : I.Ctda) { FNvCondition C; FString E; if (NvDecodeCtda(*World.Reader, R, B, C, E)) Conds.Add(C); }
        FNvCondContext Ctx = Game ? NvLiveCondContext(*Game, NvPlayerRef, 0) : FNvCondContext();
        if (!Game) { Ctx.Reader = World.Reader; Ctx.Subject = NvPlayerRef; }
        const FNvCondResult Res = NvEvaluateConditions(Conds, Ctx);
        if (Res.Result == ENvTri::Unknown) { for (const FString& U : Res.UnknownFunctions) Run.NotImpl(FString::Printf(TEXT("stage entry condition %s"), *U)); continue; }
        if (Res.Result != ENvTri::True) continue;
        Q.ItemsDone.Add(Key);
        if (I.Flags & 1) { CompleteQuest(World, QuestId, false); Run.Log(FString::Printf(TEXT("quest %08X completed by stage %d"), uint32(QuestId), Stage)); }
        if (I.Flags & 2) { CompleteQuest(World, QuestId, true); Run.Log(FString::Printf(TEXT("quest %08X failed by stage %d"), uint32(QuestId), Stage)); }
        if (!Progs.IsValidIndex(I.Prog)) continue;
        const TSharedPtr<FProgram>& P = Progs[I.Prog];
        if (P->IsEmpty()) continue;
        if (!P->bCanRun) { Run.Warn(FString::Printf(TEXT("%s stage %d: result script cannot run"), *P->Name, Stage)); continue; }
        // Result scripts use the quest script's variables as their locals.
        FInstance* QI = World.InstanceFor(QuestId);
        FInstance Tmp; Tmp.Init(P, QuestId);
        if (QI) Tmp.Vars = QI->Vars;
        if (!RunOnce(World, Tmp, Run, 0, Depth + 1)) bOk = false;
        if (QI) for (const TPair<int32, double>& V : Tmp.Vars) if (double* D = QI->Vars.Find(V.Key)) *D = V.Value;
    }
    return bOk;
}

// ------------------------------------------------------------------------------------------------ handlers
// Only commands that need nothing from the live world. Everything else stays unregistered on purpose.
namespace
{
#define NV_HANDLER(Op, Name) bool Name(FCtx& C, const FCall& Call, double& Result); static FRegisterHandler Reg_##Name(Op, &Name); bool Name(FCtx& C, const FCall& Call, double& Result)

// @fnv 0x005dc350
NV_HANDLER(0x121F, Cmd_Sqrt) { double V; if (!C.ArgNumber(Call, 0, V)) return false; Result = FMath::Sqrt(float(V)); return true; }
// @fnv 0x005dc480
NV_HANDLER(0x1221, Cmd_Abs) { double V; if (!C.ArgNumber(Call, 0, V)) return false; Result = FMath::Abs(float(V)); return true; }
// @fnv 0x005dc3b0 (default base is e)
NV_HANDLER(0x1220, Cmd_Log)
{
    double V, B; if (!C.ArgNumber(Call, 0, V) || !C.ArgNumber(Call, 1, B, 2.7182817459106445)) return false;
    Result = (float(B) == 1.f) ? 0.0 : double(FMath::Loge(float(V)) / FMath::Loge(float(B)));
    return true;
}
// Sin / Cos / Tan are left OFF (no handler: every call is reported as not implemented). Their executors 0x005dc0f0 / 0x005dc1b0 / 0x005dc290 have no body in the
// decompile and no script of the game uses them; whether the angle is degrees and what the optional second argument does is unproven.
static FNvUnproven U_Trig(TEXT("Script"), TEXT("Sin / Cos / Tan script commands (angle unit, optional 2nd argument)"), TEXT("searched: decompile (Cmd_Sin/Cos/Tan_Execute not present, table executors 0x005dc0f0/1b0/290 have no @fnv body); 0 uses in the game's scripts"));

// GetGlobalValue: Script_GetGlobalValueConditionFunction 0x0059fd30: -1 when the form is not a GLOB, else its value
// src: tesconditionfunctions.cpp 0x0059fd30 (the script command's executor is the same condition body)
// @fnv 0x0059fd30 (condition function body)
NV_HANDLER(0x104A, Cmd_GetGlobalValue)
{
    bool bFound = false; const int64 Form = C.ArgForm(Call, 0);
    const double V = Form ? C.World.GetGlobal(Form, bFound) : 0.0;
    Result = bFound ? V : -1.0; return true;
}
// src: tesconditionfunctions.cpp Script_GetRandomPercentConditionFunction 0x005a0040 -> MersenneTwister::GetRandomUInt(100) 0x00aa5230 = a value reduced modulo 100 (0..99)
// @fnv 0x005a0040
NV_HANDLER(0x104D, Cmd_GetRandomPercent) { Result = double(C.World.Random.RandRange(0, 99)); return true; }
// src: Script_GetSecondsPassedConditionFunction 0x0059c430: a quest script (header quest flag) with a positive stored interval gets that interval, everything else the global frame time
// @fnv 0x0059c430
NV_HANDLER(0x100C, Cmd_GetSecondsPassed) { Result = (C.Prog.SchrType == 1 && C.Inst.Accum > 0.f) ? double(C.Inst.Accum) : C.World.DeltaSeconds; return true; }
// @fnv 0x0059c8e0
NV_HANDLER(0x1012, Cmd_GetCurrentTime) { Result = C.World.GameHour; return true; }

// ---- quest bookkeeping ----
bool QuestArg(FCtx& C, const FCall& Call, int64& Form)
{
    Form = C.ArgForm(Call, 0);
    if (!Form) C.Run.Warn(FString::Printf(TEXT("%s: quest reference is not set"), *Call.Cmd->Name));
    return Form != 0;
}
// StartQuest / StopQuest: executors 0x005c71c0 / 0x005c7220 call TESQuest::SetEnabled(true / false) 0x0060c9c0 (QUST flag bit 0 = running): the whole of what they do.
// @fnv 0x005c71c0
NV_HANDLER(0x1036, Cmd_StartQuest) { int64 Q; if (QuestArg(C, Call, Q)) { C.World.Quest(Q).bRunning = true; C.Run.Log(FString::Printf(TEXT("StartQuest %08X"), uint32(Q))); } return true; }
// @fnv 0x005c7220
NV_HANDLER(0x1037, Cmd_StopQuest) { int64 Q; if (QuestArg(C, Call, Q)) { C.World.Quest(Q).bRunning = false; C.Run.Log(FString::Printf(TEXT("StopQuest %08X"), uint32(Q))); } return true; }
// @fnv 0x0059e320
NV_HANDLER(0x1038, Cmd_GetQuestRunning) { int64 Q; Result = (QuestArg(C, Call, Q) && C.World.Quest(Q).bRunning) ? 1.0 : 0.0; return true; }
// CompleteQuest: 0x005c7280 -> TESQuest::SetCompleted(true) 0x0060ca30: sets completed (flag 2) once; also counts the quests-completed stat and shows the quest name on the HUD (not done here).
// @fnv 0x005c7280
NV_HANDLER(0x1071, Cmd_CompleteQuest) { int64 Q; if (QuestArg(C, Call, Q)) { CompleteQuest(C.World, Q, false); C.Run.Log(FString::Printf(TEXT("CompleteQuest %08X"), uint32(Q))); } return true; }
// @fnv 0x0059e390
NV_HANDLER(0x1222, Cmd_GetQuestCompleted) { int64 Q; Result = (QuestArg(C, Call, Q) && C.World.Quest(Q).bCompleted) ? 1.0 : 0.0; return true; }
// @fnv 0x005c7140
NV_HANDLER(0x1039, Cmd_SetStage)
{
    int64 Q; double S; if (!C.ArgNumber(Call, 1, S)) return false;
    if (!QuestArg(C, Call, Q)) return true;
    SetQuestStage(C.World, Q, ToInt(S), C.Run, C.Depth);
    Result = C.World.Quest(Q).StagesDone.Contains(ToInt(S)) ? 1.0 : 0.0;   // the executor's result: 1 when the quest has the stage (TESQuest::IsStageComplete 0x0060d510 returns true)
    return !C.Run.bAborted;
}
// @fnv 0x0059e420
NV_HANDLER(0x103A, Cmd_GetStage) { int64 Q; Result = QuestArg(C, Call, Q) ? double(C.World.Quest(Q).CurrentStage) : 0.0; return true; }
// @fnv 0x0059e490
NV_HANDLER(0x103B, Cmd_GetStageDone)
{
    int64 Q; double S; if (!C.ArgNumber(Call, 1, S)) return false;
    Result = (QuestArg(C, Call, Q) && C.World.Quest(Q).StagesDone.Contains(ToInt(S))) ? 1.0 : 0.0; return true;
}

// Objective flags: bit0 displayed, bit1 completed. Unknown objective numbers of a quest read from the file are ignored.
bool ObjectiveArgs(FCtx& C, const FCall& Call, int64& Q, int32& Index, bool bState, int32& State)
{
    double I = 0, S = 0;
    if (!C.ArgNumber(Call, 1, I) || (bState && !C.ArgNumber(Call, 2, S))) return false;
    Index = ToInt(I); State = ToInt(S);
    return QuestArg(C, Call, Q);
}
// SetObjectiveDisplayed / SetObjectiveCompleted: Cmd_SetObjectiveDisplayed_Execute 0x005d7d30 and Cmd_SetObjectiveCompleted_Execute 0x005d7c20.
// Nothing happens when the quest is completed (TESQuest::GetCompleted 0x0059e400, flag 2). The objective state is 0 dormant, 1 displayed, 2 completed,
// 3 completed + displayed (BGSQuestObjective, the same numbers as the two bits kept here). Displayed: set -> state 1 unless already displayed;
// clear -> state 0. Completed: set -> state 2 (+1 when displayed) unless already completed; clear -> state 0.
// BGSQuestObjective::SetState 0x005ec5d0: moving to "displayed" starts the quest (SetEnabled(true)) and makes it the player's active quest when there is none.
// The HUD's objective / quest-name messages are shown by the HUD side from the quest-state change broadcast.
void SetObjective(FCtx& C, const FCall& Call, bool bDisplayedCommand)
{
    int64 Q; int32 Index, State;
    if (!ObjectiveArgs(C, Call, Q, Index, true, State)) return;
    FQuestState& S = C.World.Quest(Q);
    uint8* O = S.Objectives.Find(Index);
    if (!O) { if (S.bKnownFromRecord) { C.Run.Warn(FString::Printf(TEXT("Script error: objective %d does not exist in quest %08X"), Index, uint32(Q))); return; } O = &S.Objectives.Add(Index, 0); }
    if (S.bCompleted) return;
    uint8 New;
    if (bDisplayedCommand) { if (State) { if (*O & 1) return; New = 1; } else New = 0; }
    else { if (State) { if (*O > 1) return; New = 2 + ((*O & 1) ? 1 : 0); } else New = 0; }
    if (New == 1)
    {
        S.bRunning = true; if (!C.World.ActiveQuest) C.World.ActiveQuest = Q;
        if (!S.bNameShown) { S.bNameShown = true; C.World.QuestNotices.Emplace(Q, 0); } // src: BGSQuestObjective::SetState 0x005ec5d0: first displayed objective queues the name, SetEnabled alone does not
    }
    *O = New;
    C.Run.Log(FString::Printf(TEXT("%s %08X %d %d"), *Call.Cmd->Name, uint32(Q), Index, State));
}
double GetObjective(FCtx& C, const FCall& Call, uint8 Bit)
{
    int64 Q; int32 Index, State;
    if (!ObjectiveArgs(C, Call, Q, Index, false, State)) return 0.0;
    const uint8* O = C.World.Quest(Q).Objectives.Find(Index);
    return (O && (*O & Bit)) ? 1.0 : 0.0;
}
// @fnv 0x005d7d30
NV_HANDLER(0x11A3, Cmd_SetObjectiveDisplayed) { SetObjective(C, Call, true); return true; }
// @fnv 0x005d7c20
NV_HANDLER(0x11A2, Cmd_SetObjectiveCompleted) { SetObjective(C, Call, false); return true; }
// @fnv 0x005a5de0
NV_HANDLER(0x11A5, Cmd_GetObjectiveDisplayed) { Result = GetObjective(C, Call, 1); return true; }
// @fnv 0x005a5d30
NV_HANDLER(0x11A4, Cmd_GetObjectiveCompleted) { Result = GetObjective(C, Call, 2); return true; }
// @fnv 0x005c9740
NV_HANDLER(0x11AD, Cmd_CompleteAllObjectives)
{
    int64 Q; if (!QuestArg(C, Call, Q)) return true;
    for (TPair<int32, uint8>& O : C.World.Quest(Q).Objectives) O.Value |= 2;
    C.Run.Log(FString::Printf(TEXT("CompleteAllObjectives %08X"), uint32(Q))); return true;
}
// ResetQuest: Cmd_ResetQuest_Execute 0x005da180 -> TESQuest::ProcessEntries_0060d720: every stage and log entry is marked not done, the current stage is 0,
// every objective goes back to dormant, the quest script's variables are made fresh (all 0), the "said once" dialogue flags of the quest are cleared, the quest runs
// again only if it started enabled (flag 0x10 = the QUST "start game enabled" bit it was loaded with), and completed / failed are cleared.
// The cleared "said once" flags live in the dialogue side and are not touched here (listed as partial).
// @fnv 0x005da180
NV_HANDLER(0x11DB, Cmd_ResetQuest)
{
    int64 Q; if (!QuestArg(C, Call, Q)) return true;
    FQuestState& S = C.World.Quest(Q); S.StagesDone.Reset(); S.ItemsDone.Reset(); S.CurrentStage = 0; S.bCompleted = false; S.bFailed = false; S.bRunning = (S.Flags & 1) != 0;
    for (TPair<int32, uint8>& O : S.Objectives) O.Value = 0;
    if (FInstance* I = C.World.InstanceFor(Q)) I->Init(I->Prog, I->Owner);
    if (UNvGame* G = NvGameFor(C.World)) G->NotePartial(Call.Cmd->Name, TEXT("partial: the quest's said-once dialogue flags are not cleared"));
    C.Run.Log(FString::Printf(TEXT("ResetQuest %08X"), uint32(Q))); return true;
}
// port: 0x005da1e0 Cmd_SetQuestDelay_Execute full: a quest -> TESQuest_SetScriptProcessingDelay 0x00444020 (the delay at +0x40) + changed flag 4
NV_HANDLER(0x11DC, Cmd_SetQuestDelay)
{
    int64 Q; double D; if (!C.ArgNumber(Call, 1, D)) return false;
    if (QuestArg(C, Call, Q)) C.World.Quest(Q).Delay = float(D);
    return true;
}
// @fnv 0x005d9ac0
NV_HANDLER(0x11DD, Cmd_ForceActiveQuest) { int64 Q; if (QuestArg(C, Call, Q)) C.World.ActiveQuest = Q; return true; }

static bool CheckQuestNotices(UNvGameReader&, const FString&, FString& Report)
{
    FWorld W; FRun R; TSharedPtr<FProgram> P = MakeShared<FProgram>();
    P->Refs.Add(1); P->RefVars.Add(0);
    FInstance I; I.Init(P, 1); FCtx C(W, R, I, 0);
    bool bPass = true;
    auto Call = [&](uint16 Op, int32 Objective = -1, int32 State = 1)
    {
        FCall F; F.Opcode = Op; F.Cmd = FindCommand(Op);
        FArg Q; Q.Kind = FArg::KRef; Q.Ref = 1; F.Args.Add(Q);
        if (Objective >= 0) { FArg A; A.Kind = FArg::KShort; A.Number = Objective; F.Args.Add(A); A.Number = State; F.Args.Add(A); }
        double Out = 0; bPass &= C.ExecCall(F, Out);
    };
    Call(0x1036); // StartQuest alone must not produce a name banner.
    bPass &= W.Quest(1).bRunning && W.QuestNotices.IsEmpty();
    Call(0x11A3, 10); Call(0x11A3, 10); Call(0x11A3, 20);
    bPass &= W.QuestNotices.Num() == 1 && W.QuestNotices[0].Value == 0;
    Call(0x1071); Call(0x1071);
    bPass &= W.QuestNotices.Num() == 2 && W.QuestNotices[1].Value == 1;
    W.Quest(1).bCompleted = false; CompleteQuest(W, 1, true); CompleteQuest(W, 1, true);
    bPass &= W.QuestNotices.Num() == 3 && W.QuestNotices[2].Value == 2 && W.Quest(1).bFailed;
    Report = FString::Printf(TEXT("QuestNotices %s: start alone silent; first displayed objective announces once; completion once; failure once.\nSources: BGSQuestObjective::SetState 005ec5d0; TESQuest::SetCompleted 0060ca30 / SetFailed 0060caf0. ResetQuest name-flag reset remains unproven (decompile body marked GUESS).\n"), bPass ? TEXT("PASS") : TEXT("FAIL"));
    return bPass;
}
static FNvCheck GQuestNoticesCheck(TEXT("QuestNotices"), &CheckQuestNotices);
static bool CheckCanteen(UNvGameReader& Reader, const FString&, FString& Report)
{
    FNvRecord R; FString Error;
    if (!Reader.ReadRecord(0x00174091, R, Error)) { Report = Error; return false; }
    for (const TSharedPtr<FProgram>& P : ProgramsFromRecord(Reader, R))
    {
        Report += TEXT("SCTX:\n") + P->Source + TEXT("\nDECODED:\n") + P->ToText(nullptr);
        for (int32 N = 0; N < P->Lines.Num(); ++N) { const FLine& L = P->Lines[N]; Report += FString::Printf(TEXT("line %d off=%d op=%04x skip=%d var=%c:%d expr=%d:%d\n"), N, L.Offset, L.Op, L.Skip, L.VarKind ? L.VarKind : '-', L.VarIndex, L.ExprOffset, L.ExprSize); }
    }
    TStrongObjectPtr<UGameInstance> GI(NewObject<UGameInstance>());
    TStrongObjectPtr<UNvGame> GP(NewObject<UNvGame>(GI.Get()));
    UNvGame& G = *GP; G.Reader = &Reader;
    if (!G.StartNewGame(Error)) { Report += Error; return false; }
    const int64 Quest = G.FormByEditorId(TEXT("QUST"), TEXT("PreordVault13CanteenQuest"));
    const int64 Item = G.FormByEditorId(TEXT("MISC"), TEXT("PreordVaultCanteen"));
    FInstance* I = G.Script.InstanceFor(Quest);
    if (!Quest || !Item || !I) { Report += TEXT("Canteen FAIL: actual quest/item/script unavailable\n"); return false; }
    G.AddItem(NvPlayerRef, Item, 1);
    int32 Messages = 0;
    G.OnMessage.AddLambda([&](const FString&, int64 Form) { if (Form == 0x00174096) ++Messages; });
    I->Timer = 0; I->Accum = 0; FRun Run;
    RunQuestTick(G.Script, *I, Run, 0.f); const int32 First = Messages; const float Interval = I->Timer;
    RunQuestTick(G.Script, *I, Run, 299.f); const int32 Before = Messages;
    RunQuestTick(G.Script, *I, Run, 1.f); const int32 After = Messages;
    const bool bPass = G.Script.QuestDelayDefault > 0.f && G.Script.Quest(Quest).Delay == 300.f && Interval == 300.f && First == 1 && Before == 1 && After == 2;
    Report += FString::Printf(TEXT("Canteen %s: actual quest=%08X item=%08X INI guard=%g own delay=%g first timer=%g messages at t0/t299/t300=%d/%d/%d. No message filtering; actual VM and message handler executed.\n"), bPass ? TEXT("PASS") : TEXT("FAIL"), uint32(Quest), uint32(Item), G.Script.QuestDelayDefault, G.Script.Quest(Quest).Delay, Interval, First, Before, After);
    return bPass;
}
static FNvCheck GCanteenCheck(TEXT("Canteen"), &CheckCanteen);
#undef NV_HANDLER
}
}
