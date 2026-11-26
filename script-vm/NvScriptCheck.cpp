// SPDX-FileCopyrightText: 2026 the DovahKin authors
// SPDX-License-Identifier: GPL-3.0-or-later
// Headless check "Script": decodes every script block of the game, reports totals, unknown opcodes,
// command usage with handler coverage, and runs three small self-tests of the runner on real scripts.
// Run: Check-Reader.ps1 -Check Script   (report: Saved/nv-check-Script.txt)
// Params: -ScriptFast (only SCPT QUST INFO PACK TERM PERK REFR), -ScriptSigs=A,B,C
#include "NvScript.h"
#include "NewVegasReader.h"
#include "HAL/PlatformTime.h"
#include "Misc/Parse.h"

namespace NvScr
{
namespace
{
struct FSigStat { int32 Records = 0, Slots = 0, Blocks = 0, Failed = 0; };
struct FRow { const FCommand* C; int32 N; FRow(const FCommand* InC, int32 InN) : C(InC), N(InN) {} };
FString Id8(int64 Id) { return FString::Printf(TEXT("%08X"), uint32(Id)); }

FString Digitless(const FString& S)
{
    FString O; bool bPrev = false;
    for (TCHAR C : S) { const bool bD = FChar::IsDigit(C); if (bD) { if (!bPrev) O.AppendChar('#'); } else O.AppendChar(C); bPrev = bD; }
    return O;
}

bool IsPure(const FProgram& P)
{
    if (!P.bCanRun) return false;
    for (uint16 Op : P.UsedOpcodes) if (!HasHandler(Op)) return false;
    return true;
}
int32 Score(const FProgram& P)
{
    int32 S = 0; for (const FLine& L : P.Lines) { if (L.Op == OpSet || L.Op == OpIf) S += 2; else if (L.Call.Cmd) S += 1; }
    return S;
}
int32 CountLines(const FProgram& P, uint16 Op) { int32 N = 0; for (const FLine& L : P.Lines) if (L.Op == Op) ++N; return N; }

FString Head(const FString& Text, int32 MaxLines)
{
    TArray<FString> Lines; Text.ParseIntoArrayLines(Lines, false);
    FString Out; for (int32 I = 0; I < Lines.Num() && I < MaxLines; ++I) Out += TEXT("    ") + Lines[I] + TEXT("\n");
    if (Lines.Num() > MaxLines) Out += FString::Printf(TEXT("    ... (%d more lines)\n"), Lines.Num() - MaxLines);
    return Out;
}

FString Vars(const FInstance& In)
{
    TArray<int32> Keys; In.Vars.GetKeys(Keys); Keys.Sort();
    FString S; for (int32 K : Keys) S += FString::Printf(TEXT("%s=%g "), *In.Prog->VarText(K), In.Vars[K]);
    return S.IsEmpty() ? FString(TEXT("(no locals)")) : S;
}

void PrintRun(FString& R, const FRun& Run)
{
    R += FString::Printf(TEXT("    lines run %d, commands run %d, skipped (not implemented) %d, aborted %s\n"), Run.LinesRun, Run.CallsRun, Run.CallsSkipped, Run.bAborted ? TEXT("yes") : TEXT("no"));
    for (const FString& T : Run.Trace) R += TEXT("      trace: ") + T + TEXT("\n");
    for (const FString& N : Run.NotImplemented) R += FString::Printf(TEXT("      not implemented: %s (x%d)\n"), *N, Run.NotImplementedCount[N]);
    for (const FString& E : Run.Errors) R += TEXT("      error: ") + E + TEXT("\n");
    for (const FString& W : Run.Warnings) R += TEXT("      warning: ") + W + TEXT("\n");
}

void QuestSummary(FString& R, FWorld& W, int64 Q)
{
    const FQuestState& S = W.Quest(Q);
    FString Done; TArray<int32> D = S.StagesDone.Array(); D.Sort(); for (int32 X : D) Done += FString::Printf(TEXT("%d "), X);
    FString Ob; TArray<int32> K; S.Objectives.GetKeys(K); K.Sort();
    for (int32 O : K) if (S.Objectives[O]) Ob += FString::Printf(TEXT("%d:%s%s "), O, (S.Objectives[O] & 1) ? TEXT("shown") : TEXT(""), (S.Objectives[O] & 2) ? TEXT("+done") : TEXT(""));
    R += FString::Printf(TEXT("    quest %s: running %d, completed %d, stage %d, stages done [%s], objectives [%s]\n"), *Id8(Q), S.bRunning, S.bCompleted, S.CurrentStage, *Done, *Ob);
}
}

bool CheckScript(UNvGameReader& Reader, const FString& Params, FString& Report)
{
    const double T0 = FPlatformTime::Seconds();
    TArray<FString> Sigs; FString Only;
    if (FParse::Value(*Params, TEXT("ScriptSigs="), Only, false)) Only.ParseIntoArray(Sigs, TEXT(","));
    else if (FParse::Param(*Params, TEXT("ScriptFast"))) Sigs = { TEXT("SCPT"), TEXT("QUST"), TEXT("INFO"), TEXT("PACK"), TEXT("TERM"), TEXT("PERK"), TEXT("REFR") };
    else { TMap<FString, int32> C = Reader.RecordCounts(); C.GetKeys(Sigs); Sigs.Sort(); }

    int64 Records = 0, Slots = 0, Empty = 0, Decoded = 0, Failed = 0, CanRun = 0, BytesPresent = 0, BytesConsumed = 0, Unknown = 0, ReadFail = 0;
    TMap<uint16, int32> Use, UnknownOps; TMap<int32, int32> BlockUse; TMap<FString, int32> WarnKinds, ProblemKinds;
    int32 Lines[32] = {}; int64 Calls = 0;
    TMap<FString, FSigStat> PerSig;
    TArray<FString> FailList, ReadFailList;
    TSharedPtr<FProgram> BestStage, BestEvent, BestResult, Sample; int32 SStage = -1, SEvent = -1, SResult = -1;

    for (const FString& Sig : Sigs)
    {
        FSigStat& SS = PerSig.FindOrAdd(Sig);
        for (int64 Id : Reader.ListRecords(Sig))
        {
            FNvRecord R; FString Err;
            if (!Reader.ReadRecord(Id, R, Err)) { ++ReadFail; if (ReadFailList.Num() < 10) ReadFailList.Add(FString::Printf(TEXT("%s %s: %s"), *Sig, *Id8(Id), *Err)); continue; }
            ++Records; ++SS.Records;
            bool bAny = false; for (const FNvField& F : R.Fields) if (F.Signature == TEXT("SCHR") || F.Signature == TEXT("SCDA")) { bAny = true; break; }
            if (!bAny) continue;
            for (const TSharedPtr<FProgram>& P : ProgramsFromRecord(Reader, R))
            {
                ++Slots; ++SS.Slots;
                if (P->IsEmpty()) { ++Empty; continue; }
                ++Decoded; ++SS.Blocks;
                BytesPresent += P->Bytes.Num(); BytesConsumed += P->BytesConsumed; Unknown += P->UnknownOpcodes;
                if (P->bCanRun) ++CanRun;
                for (const FString& W : P->Warnings) ++WarnKinds.FindOrAdd(Digitless(W));
                for (uint16 Op : P->UsedOpcodes) { ++Use.FindOrAdd(Op); ++Calls; }
                for (uint16 Op : P->UnknownList) ++UnknownOps.FindOrAdd(Op);
                for (int32 B : P->UsedBlocks) ++BlockUse.FindOrAdd(B);
                for (const FLine& L : P->Lines) if (L.Op < 32) ++Lines[L.Op];
                const bool bBad = !P->bCanRun;
                if (bBad)
                {
                    ++Failed; ++SS.Failed;
                    const FString Why = P->Problems.Num() ? P->Problems[0] : FString(TEXT("not runnable"));
                    ++ProblemKinds.FindOrAdd(Digitless(Why));
                    if (FailList.Num() < 50) FailList.Add(FString::Printf(TEXT("%s %s (%s slot %d stage %d): %s"), *Sig, *Id8(Id), *P->Name, P->Slot, P->Stage, *Why));
                }
                if (!bBad && !Sample && P->RecordSig == TEXT("SCPT") && P->Lines.Num() > 12 && CountLines(*P, OpIf) > 1 && CountLines(*P, OpSet) > 1) Sample = P;
                if (IsPure(*P) && P->UsedOpcodes.Num())
                {
                    const int32 S = Score(*P);
                    if (P->RecordSig == TEXT("QUST") && P->Stage >= 0 && S > SStage) { SStage = S; BestStage = P; }
                    else if (P->RecordSig == TEXT("SCPT") && !P->IsResultScript() && CountLines(*P, OpIf) + CountLines(*P, OpSet) > 0 && S > SEvent) { SEvent = S; BestEvent = P; }
                    else if (P->RecordSig != TEXT("QUST") && P->RecordSig != TEXT("SCPT") && P->IsResultScript() && CountLines(*P, OpSet) + CountLines(*P, OpIf) > 0 && S > SResult) { SResult = S; BestResult = P; }
                }
            }
        }
    }

    const bool bPass = Failed == 0 && BytesConsumed == BytesPresent && Unknown == 0 && Decoded > 0;
    FString R;
    R += FString::Printf(TEXT("SCRIPT CHECK %s  (%.1fs)\n"), bPass ? TEXT("PASS") : TEXT("FAIL"), FPlatformTime::Seconds() - T0);
    R += FString::Printf(TEXT("signatures scanned %d, records read %lld (read failures %lld)\n"), Sigs.Num(), Records, ReadFail);
    R += FString::Printf(TEXT("script slots (SCHR) %lld: empty %lld, with bytecode %lld\n"), Slots, Empty, Decoded);
    R += FString::Printf(TEXT("blocks decoded %lld, failed %lld, runnable (CanRun) %lld\n"), Decoded, Failed, CanRun);
    R += FString::Printf(TEXT("bytes consumed %lld of %lld present  %s\n"), BytesConsumed, BytesPresent, BytesConsumed == BytesPresent ? TEXT("(equal)") : TEXT("(NOT equal)"));
    R += FString::Printf(TEXT("unknown opcodes %lld  %s\n"), Unknown, Unknown == 0 ? TEXT("(none)") : TEXT(""));
    for (const TPair<uint16, int32>& U : UnknownOps) R += FString::Printf(TEXT("  unknown opcode 0x%04X x%d\n"), U.Key, U.Value);
    R += FString::Printf(TEXT("command calls decoded (nested included) %lld; handlers registered %d\n"), Calls, Handlers().Num());
    R += TEXT("\nBy record signature (records scanned, script slots, blocks with bytecode, failed):\n");
    { TArray<FString> K; PerSig.GetKeys(K); K.Sort(); for (const FString& S : K) { const FSigStat& X = PerSig[S]; if (X.Slots || X.Blocks) R += FString::Printf(TEXT("  %-5s records %7d slots %6d blocks %6d failed %d\n"), *S, X.Records, X.Slots, X.Blocks, X.Failed); } }
    R += TEXT("\nStatement lines by flow opcode: ");
    { const TCHAR* N[] = { TEXT("Begin"), TEXT("End"), TEXT("Short"), TEXT("Long"), TEXT("Float"), TEXT("Set"), TEXT("If"), TEXT("Else"), TEXT("ElseIf"), TEXT("EndIf"), TEXT("While"), TEXT("EndWhile"), TEXT("RefCall"), TEXT("ScriptName"), TEXT("Return"), TEXT("Ref") };
      for (int32 I = 0; I < 16; ++I) if (Lines[16 + I]) R += FString::Printf(TEXT("%s %d, "), N[I], Lines[16 + I]); }
    R += TEXT("\nBegin blocks by type: ");
    { TArray<int32> K; BlockUse.GetKeys(K); K.Sort(); for (int32 B : K) { const FBlockType* T = FindBlockType(B); R += FString::Printf(TEXT("%s %d, "), T ? *T->Name : TEXT("?"), BlockUse[B]); } }
    R += TEXT("\n");
    if (WarnKinds.Num()) { R += TEXT("\nWarnings (soft, bytes are fine):\n"); for (const TPair<FString, int32>& W : WarnKinds) R += FString::Printf(TEXT("  x%d %s\n"), W.Value, *W.Key); }
    if (FailList.Num())
    {
        R += FString::Printf(TEXT("\nFirst %d failed blocks:\n"), FailList.Num());
        for (const FString& F : FailList) R += TEXT("  ") + F + TEXT("\n");
        R += TEXT("Failure kinds:\n"); for (const TPair<FString, int32>& P : ProblemKinds) R += FString::Printf(TEXT("  x%d %s\n"), P.Value, *P.Key);
    }

    // Command table: used commands, sorted by use
    {
        TArray<FRow> Rows; int32 UsedCmds = 0, UsedWithHandler = 0, TableTotal = AllCommands().Num();
        for (const FCommand& C : AllCommands()) { const int32* N = Use.Find(C.Opcode); if (N) { Rows.Add(FRow(&C, *N)); ++UsedCmds; if (HasHandler(C.Opcode)) ++UsedWithHandler; } }
        Rows.Sort([](const FRow& A, const FRow& B) { return A.N != B.N ? A.N > B.N : A.C->Opcode < B.C->Opcode; });
        int32 CondN = 0, ExecN = 0; for (const FCommand& C : AllCommands()) { CondN += C.bCondition; ExecN += C.bHasExecute; }
        R += FString::Printf(TEXT("\nCommand table: %d commands (%d condition functions, %d with a script executor); %d used by scripts, %d of those have a handler\n"), TableTotal, CondN, ExecN, UsedCmds, UsedWithHandler);
        R += TEXT("\nCommands used by scripts, sorted by use (opcode, name, uses, handler, needs-ref, condition, params):\n");
        for (const FRow& W : Rows)
        {
            FString P; for (const FParam& X : W.C->Params) P += FString::Printf(TEXT("%s%s "), ParamTypeName(X.Type), X.bOptional ? TEXT("?") : TEXT(""));
            R += FString::Printf(TEXT("  %04X %-34s %6d  %-3s ref=%d cond=%d  %s\n"), W.C->Opcode, *W.C->Name, W.N, HasHandler(W.C->Opcode) ? TEXT("yes") : TEXT("no"), W.C->bNeedsRef, W.C->bCondition, *P);
        }
        R += TEXT("\nTop 30 used commands WITHOUT a handler (most used first):\n");
        int32 Shown = 0; for (const FRow& W : Rows) if (!HasHandler(W.C->Opcode) && Shown++ < 30) R += FString::Printf(TEXT("  %2d. %-34s %6d\n"), Shown, *W.C->Name, W.N);
        R += TEXT("\nHandlers registered: ");
        { TArray<uint16> K; Handlers().GetKeys(K); K.Sort(); for (uint16 Op : K) { const FCommand* C = FindCommand(Op); R += FString::Printf(TEXT("%s, "), C ? *C->Name : TEXT("?")); } }
        R += TEXT("\n");
    }

    // Self-tests of the runner on real scripts that use only commands with handlers
    R += TEXT("\n=== Runner self-tests (real scripts, pure commands only) ===\n");
    FWorld W; W.Reader = &Reader; W.Random.Initialize(7);
    auto Names = [&](int64 Form) -> FString { FNvRecord Rec; FString E; return (Reader.ReadRecord(Form, Rec, E) && !Rec.EditorId.IsEmpty()) ? Rec.EditorId : FString(); };
    if (Sample) R += FString::Printf(TEXT("\nDecoder sample (%s, %d bytes, printed back from bytecode):\n%s"), *Sample->Name, Sample->Bytes.Num(), *Head(Sample->ToText(Names), 40));
    bool bTestFail = false;
    if (BestStage)
    {
        const FProgram& P = *BestStage;
        R += FString::Printf(TEXT("\nTest 1: quest stage result script, quest %s (%s) stage %d, run through SetQuestStage\n%s"), *Id8(P.RecordId), *Names(P.RecordId), P.Stage, *Head(P.ToText(Names), 14));
        FRun Run; Run.bTrace = true;
        const bool bOk = SetQuestStage(W, P.RecordId, P.Stage, Run);
        PrintRun(R, Run); QuestSummary(R, W, P.RecordId);
        // second SetStage of the same stage must do nothing unless the quest allows repeats
        FRun Run2; Run2.bTrace = true; SetQuestStage(W, P.RecordId, P.Stage, Run2);
        R += FString::Printf(TEXT("    second SetStage of the same stage: commands run %d (%s)\n"), Run2.CallsRun, W.Quest(P.RecordId).Flags & 8 ? TEXT("quest allows repeated stages") : TEXT("ignored, as the game does"));
        if (!bOk || Run.Errors.Num() || P.Stage != W.Quest(P.RecordId).CurrentStage || !W.Quest(P.RecordId).StagesDone.Contains(P.Stage)) bTestFail = true;
    }
    else R += TEXT("\nTest 1: no quest stage script with pure commands only was found\n");
    if (BestEvent)
    {
        const FProgram& P = *BestEvent;
        R += FString::Printf(TEXT("\nTest 2: object script %s (%s), Begin blocks run per event\n%s"), *P.Name, *Id8(P.RecordId), *Head(P.ToText(Names), 30));
        FInstance Inst; Inst.Init(BestEvent, P.RecordId);
        TArray<int64> Quests; for (int64 F : P.Refs) { if (!F) continue; FNvRecord Rec; FString E; if (Reader.ReadRecord(F, Rec, E) && Rec.Signature == TEXT("QUST")) Quests.AddUnique(F); }
        const int32 Stages[3] = { -1, 10, 100 };
        for (int32 Round = 0; Round < 3; ++Round)
        {
            if (Round == 1) for (TPair<int32, double>& V : Inst.Vars) V.Value = 1.0;   // flip every local on to reach the branches
            if (Stages[Round] >= 0) for (int64 Q : Quests) { FQuestState& S = W.Quest(Q); S.bRunning = true; S.CurrentStage = Stages[Round]; S.StagesDone.Add(Stages[Round]); }
            FRun Run; Run.bTrace = true; FEvent E; E.Block = BlockGameMode;
            const FBlockType* Blk = nullptr;
            for (const FLine& L : P.Lines) if (L.Op == OpBegin && (!Blk || L.BlockType == BlockGameMode)) { Blk = FindBlockType(L.BlockType); E.Block = L.BlockType; }
            R += FString::Printf(TEXT("  round %d (%s; event %s):\n"), Round + 1, Stages[Round] < 0 ? TEXT("default state") : *FString::Printf(TEXT("referenced quests running, stage %d"), Stages[Round]), Blk ? *Blk->Name : TEXT("?"));
            FEvent Ev = E; Ev.bHasForm = false;
            const bool bOk = RunEvent(W, Inst, Run, Ev, 0);
            PrintRun(R, Run); R += FString::Printf(TEXT("    locals: %s\n"), *Vars(Inst));
            if (!bOk && Run.Errors.Num() && !Run.Errors[0].Contains(TEXT("requires a reference"))) bTestFail = true;
        }
    }
    else R += TEXT("\nTest 2: no object script with pure commands only was found\n");
    if (BestResult)
    {
        const FProgram& P = *BestResult;
        R += FString::Printf(TEXT("\nTest 3: %s result script %s slot %d (%s), run once\n%s"), *P.RecordSig, *Id8(P.RecordId), P.Slot, *P.Name, *Head(P.ToText(Names), 20));
        FInstance Inst; Inst.Init(BestResult, P.RecordId); FRun Run; Run.bTrace = true;
        const bool bOk = RunOnce(W, Inst, Run, 0);
        PrintRun(R, Run); R += FString::Printf(TEXT("    locals: %s\n"), *Vars(Inst));
        if (!bOk && Run.Errors.Num()) bTestFail = true;
    }
    else R += TEXT("\nTest 3: no INFO/PACK/TERM result script with pure commands only was found\n");
    R += FString::Printf(TEXT("\nself-tests: %s\n"), bTestFail ? TEXT("FAILED") : TEXT("ok"));
    Report = R;
    return bPass && !bTestFail;
}
}

static FNvCheck GScriptCheck(TEXT("Script"), &NvScr::CheckScript);
