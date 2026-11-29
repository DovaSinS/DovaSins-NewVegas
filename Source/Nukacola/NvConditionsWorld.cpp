// Live answers for the condition system: the FNvValueLookup that NvConditions.cpp calls for everything that needs the
// running game, and the "Generic" condition functions answered from UNvGame state. A function we cannot answer
// from state (animation, AI, VATS, physics) returns false: the evaluator then reports it as unknown, never as a
// made-up true/false. Condition functions are also script commands, so NvScriptWorld.cpp routes the commands that
// are marked as condition functions through NvGameAnswer too.
#include "NvGame.h"
#include "NvPackages.h"
#include "NewVegasReader.h"
#include "NvForms.h"
#include "NvRules.h"
#include "NvConditions.h"
bool GNvMenuStackQuery = false;   // DAT_011cab24 (NvGame.h)

using namespace NvScr;

namespace
{
using FAnswer = TFunction<bool(UNvGame&, int64 Who, int64 A, int64 B, double&)>;

bool IsActorSig(const FString& S) { return S == TEXT("NPC_") || S == TEXT("CREA"); }
bool IsActorRef(UNvGame& G, int64 Id) { if (Id == NvPlayerRef) return true; FNvRefState& S = G.Ref(Id); return S.bLoaded && IsActorSig(S.BaseSig); }
int32 AxisOf(int64 A) { return A == 'X' ? 0 : A == 'Y' ? 1 : A == 'Z' ? 2 : -1; }   // the switch of 0x0059c0c0 / 0x0059c170: other bytes answer nothing
const FNvRefState* Loaded(UNvGame& G, int64 Id) { if (!Id) return nullptr; FNvRefState& S = G.Ref(Id); return S.bLoaded ? &S : nullptr; }


bool LiveQuery(UNvGame& G, const FNvCondQuery& Q, double& Out);

const TMap<FString, FAnswer>& Table()
{
    static TMap<FString, FAnswer> M;
    if (M.Num()) return M;
    auto Flag = [](bool b, double& O) { O = b ? 1.0 : 0.0; return true; };
    // ---- cells and worlds
    // port: 0x0059ef60 Cmd_Shared_Eval_59ef60 full (GetInCellParam; GetInCell 0x005c7530 passes no second reference): the parameter must be a CELL (0x39);
    // the reference is parameter 2 when that is a reference type, else the run-on one; 1 when its parent cell's editor id begins with the given cell's
    // (strnicmp over the given name's length: a cell with no editor id matches every cell). The one-entry cache does not change the answer.
    auto InCell = [](UNvGame& G, int64 Ref, int64 Cell, double& O)
    {
        const FNvRefState* S = Loaded(G, Ref); if (!S) return false;
        O = 0.0;
        if (!Cell || G.FormSig(Cell) != TEXT("CELL") || !S->Cell) return true;
        FNvRecord Mine, Want; FString E;
        if (!G.Reader->ReadRecord(S->Cell, Mine, E) || !G.Reader->ReadRecord(Cell, Want, E)) return true;
        O = Mine.EditorId.StartsWith(Want.EditorId, ESearchCase::IgnoreCase) ? 1.0 : 0.0; return true;
    };
    M.Add(TEXT("GetInCell"), [InCell](UNvGame& G, int64 W, int64 A, int64, double& O) { return InCell(G, W, A, O); });
    M.Add(TEXT("GetInCellParam"), [InCell](UNvGame& G, int64 W, int64 A, int64 B, double& O) { return InCell(G, B ? B : W, A, O); });
    // port: 0x0059ee80 Script_GetInSameCellConditionFunction full: the parameter must be a reference type; 1 when both parent cells exist and are the same
    M.Add(TEXT("GetInSameCell"), [Flag](UNvGame& G, int64 W, int64 A, int64, double& O) { const FNvRefState* X = Loaded(G, W); const FNvRefState* Y = Loaded(G, A); return (X && Y) ? Flag(X->Cell && X->Cell == Y->Cell, O) : false; });
    // port: 0x0059f0c0 Script_GetInWorldspaceConditionFunction full: the parameter must be a WRLD (0x41); the reference is parameter 2 when that is a
    // reference type, else the run-on one; 1 when its own worldspace (GetParentWorldSpace: the cell's) is that one. A child worldspace does not count
    // as its parent (the old parent-chain walk is removed).
    M.Add(TEXT("GetInWorldspace"), [Flag](UNvGame& G, int64 W, int64 A, int64 B, double& O)
    {
        const FNvRefState* S = Loaded(G, B ? B : W); if (!S) return false;
        return Flag(A && G.FormSig(A) == TEXT("WRLD") && S->World == A, O);
    });
    // port: 0x005a3270 IsInInterior full: the ref's parent cell is an interior (0x00425fd0 IsCellInterior)
    M.Add(TEXT("IsInInterior"), [Flag](UNvGame& G, int64 W, int64, int64, double& O) { const FNvRefState* S = Loaded(G, W); return S ? Flag(S->Cell && G.IsInteriorCell(S->Cell), O) : false; });
    // port: 0x005a6280 Cmd_PlayerInRegion_Eval part, 0x005cf490 Script_IsPlayerInRegion part: 1 when the region is in the player's occupied-region list.
    // Left out: that list (PlayerCharacter +0x764, filled by the region update, not read): here the regions of the player's cell (XCLR).
    M.Add(TEXT("PlayerInRegion"), [Flag](UNvGame& G, int64, int64 A, int64, double& O)
    {
        const FNvRefState* P = Loaded(G, NvPlayerRef); if (!P || !P->Cell) return false;
        FNvRecord R; FString Err; NvForms::FCell C;
        if (!G.Reader->ReadRecord(P->Cell, R, Err) || !NvForms::NvReadCell(*G.Reader, R, C, Err)) return false;
        return Flag(C.Regions.Contains(A), O);
    });
    // port: 0x0059bfa0 GetDistanceCondition full -> 0x005723b0 TESObjectREFR_GetDistanceFromReference(other, allowDisabled true, ignoreCell false):
    // either cell interior -> only the same cell; both exterior -> only the same worldspace; else FLT_MAX. (A deleted target is FLT_MAX in the game;
    // UNvGame drops deleted references, so it is not loaded here: no answer.)
    M.Add(TEXT("GetDistance"), [](UNvGame& G, int64 W, int64 A, int64, double& O)
    {
        const FNvRefState* X = Loaded(G, W); const FNvRefState* Y = Loaded(G, A); if (!X || !Y) return false;
        // different cells / worldspaces are far apart; the game gives a very large distance there
        O = (X->Cell == Y->Cell || (X->World && X->World == Y->World)) ? FVector::Dist(X->Pos, Y->Pos) : 3.4e38;
        return true;
    });
    // port: 0x0059c0c0 GetPositionComponent full, 0x0059c170 Script_GetAngleConditionFunction full (radians * 57.2957763671875, DAT_0102f248)
    M.Add(TEXT("GetPos"), [](UNvGame& G, int64 W, int64 A, int64, double& O) { const FNvRefState* S = Loaded(G, W); if (!S) return false; const int32 Ax = AxisOf(A); O = Ax == 0 ? S->Pos.X : Ax == 1 ? S->Pos.Y : Ax == 2 ? S->Pos.Z : 0.0; return true; });
    M.Add(TEXT("GetAngle"), [](UNvGame& G, int64 W, int64 A, int64, double& O) { const FNvRefState* S = Loaded(G, W); if (!S) return false; const int32 Ax = AxisOf(A); O = Ax < 0 ? 0.0 : (Ax == 0 ? S->Rot.X : Ax == 1 ? S->Rot.Y : S->Rot.Z) * 57.2957763671875; return true; });
    // port: 0x005a0410 Script_GetHeadingAngleConditionFunction full (mobile object = an actor here: projectiles are not refs)
    // port: 0x004b13c0 GetDirectionAngle full (the decompile names the call _logf; the quadrant steps are atan's), 0x004b1480 WrapAngle full
    M.Add(TEXT("GetHeadingAngle"), [](UNvGame& G, int64 W, int64 A, int64, double& O)
    {
        O = 0; if (!IsActorRef(G, W) || !A) return true;
        const FNvRefState* S = Loaded(G, W); const FNvRefState* T = Loaded(G, A); if (!S || !T) return true;
        const float Dx = float(T->Pos.X - S->Pos.X), Dy = float(T->Pos.Y - S->Pos.Y);
        float Dir = Dy != 0.f ? FMath::Atan(Dx / Dy) + (Dy < 0.f ? 3.1415927f : 0.f) : (Dx > 0.f ? 1.5707963705062866f : 4.71238899230957f);
        if (Dir < 0.f) Dir = FMath::Fmod(Dir + 6.2831855f, 6.2831855f); else if (Dir >= 6.2831855f) Dir = FMath::Fmod(Dir, 6.2831855f);
        O = Dir - S->Rot.Z;   // the virtual call the decompile names GetCurrentTargetDistance(false) = the ref's heading
        while (O < -3.14159274101257) O += 6.2831855f;   // src: DAT_0101ff58 = -pi (exe .rdata double)
        while (O > 3.1415927f) O -= 6.2831855f;
        O *= 57.2957763671875;   // src: DAT_0102f248 (exe .rdata double)
        return true;
    });
    M.Add(TEXT("GetScale"), [](UNvGame& G, int64 W, int64, int64, double& O) { const FNvRefState* S = Loaded(G, W); if (!S) return false; O = S->Scale; return true; });
    // port: 0x0059c4c0 Cmd_HasLoaded3D_Eval part: the ref's 3D is loaded (vtable 0x1d0 call). Here: streamed in and enabled.
    M.Add(TEXT("HasLoaded3D"), [Flag](UNvGame& G, int64 W, int64, int64, double& O) { return Flag(G.GetActiveRefs().Contains(W) && G.IsEnabled(W), O); });
    // ---- life and state flags
    M.Add(TEXT("GetDead"), [Flag](UNvGame& G, int64 W, int64, int64, double& O) { const FNvRefState* S = Loaded(G, W); return S ? Flag(S->bDead, O) : false; });   // @fnv 0x0059b890
    // port: 0x005a01f0 Script_GetDeadCountConditionFunction full: 0 with no actor base, else the dead count of that base (UNvGame::Kill counts them)
    M.Add(TEXT("GetDeadCount"), [](UNvGame& G, int64, int64 A, int64, double& O) { O = G.DeadCounts.FindRef(A); return true; });
    M.Add(TEXT("GetDisabled"), [Flag](UNvGame& G, int64 W, int64, int64, double& O) { const FNvRefState* S = Loaded(G, W); return S ? Flag(!G.IsEnabled(W), O) : false; });
    // port: 0x0059fee0 Script_GetUnconsciousConditionFunction full (actors only; 0 for anything else)
    M.Add(TEXT("GetUnconscious"), [Flag](UNvGame& G, int64 W, int64, int64, double& O) { const FNvRefState* S = Loaded(G, W); return S ? Flag(IsActorRef(G, W) && S->bUnconscious, O) : false; });
    // port: 0x0059ff90 Script_GetRestrainedConditionFunction full, 0x005a2a60 Cmd_GetIsGhost_Eval full: actors only
    M.Add(TEXT("GetRestrained"), [Flag](UNvGame& G, int64 W, int64, int64, double& O) { const FNvRefState* S = Loaded(G, W); return S ? Flag(IsActorRef(G, W) && S->bRestrained, O) : false; });
    M.Add(TEXT("GetIsGhost"), [Flag](UNvGame& G, int64 W, int64, int64, double& O) { const FNvRefState* S = Loaded(G, W); return S ? Flag(IsActorRef(G, W) && S->bGhost, O) : false; });
    // port: 0x005a0260 Cmd_GetIsAlerted_Eval full: an actor only, IsCurrentlyAlerted (our alert flag, set by SetAlert)
    M.Add(TEXT("GetIsAlerted"), [Flag](UNvGame& G, int64 W, int64, int64, double& O) { const FNvRefState* S = Loaded(G, W); return S ? Flag(IsActorRef(G, W) && S->bAlerted, O) : false; });
    // port: 0x005a3180 GetActorInCombat full: an actor only, its in-combat byte (Actor_IsInCombat 0x00493bb0); the player: PlayerCharacter_IsPlayerCharacterInCombat
    // 0x00953c50 = the flag PlayerCharacter_UpdatePlayerCombat 0x009444d0 keeps (some group that targets the player has members). Left out: the debug print.
    M.Add(TEXT("IsInCombat"), [Flag](UNvGame& G, int64 W, int64, int64, double& O) { const FNvRefState* S = Loaded(G, W); return S ? Flag(IsActorRef(G, W) && (W == NvPlayerRef ? G.bPlayerInCombat : S->bInCombat), O) : false; });
    M.Add(TEXT("IsEssential"), [Flag](UNvGame& G, int64 W, int64, int64, double& O) { const FNvRefState* S = Loaded(G, W); return S ? Flag(S->bEssential, O) : false; });
    M.Add(TEXT("IsActor"), [Flag](UNvGame& G, int64 W, int64, int64, double& O) { return Flag(IsActorRef(G, W), O); });
    M.Add(TEXT("GetIsCreature"), [Flag](UNvGame& G, int64 W, int64, int64, double& O) { const FNvRefState* S = Loaded(G, W); return S ? Flag(S->BaseSig == TEXT("CREA"), O) : false; });
    // port: 0x005a2f60 Script_IsSneakingConditionFunction part: an actor only, Actor::IsSneaking 0x004997b0 (read: actor state flag 0x400 set and 0x800
    // clear). Left out: state flag 0x800 (its setter is not read; no such state here), so the sneak flag alone answers.
    M.Add(TEXT("IsSneaking"), [Flag](UNvGame& G, int64 W, int64, int64, double& O) { const FNvRefState* S = Loaded(G, W); return S ? Flag(IsActorRef(G, W) && S->bSneaking, O) : false; });
    // port: 0x0059e0f0 Cmd_Shared_Eval_59e0f0 full: GetTalkedToPC = an actor that has talked to the player. GetTalkedToPCParam (0x005c6f50) runs it
    // with no subject, so the actor param is used (it is a script command only: not usable in conditions).
    M.Add(TEXT("GetTalkedToPC"), [Flag](UNvGame& G, int64 W, int64, int64, double& O) { const FNvRefState* S = Loaded(G, W); return S ? Flag(IsActorRef(G, W) && S->bTalkedToPC, O) : false; });
    M.Add(TEXT("GetTalkedToPCParam"), [Flag](UNvGame& G, int64, int64 A, int64, double& O) { const FNvRefState* S = Loaded(G, A); return Flag(S && S->bTalkedToPC, O); });
    // port: 0x005a0b60 Script_GetCurrentAIPackageConditionFunction part: an actor with a process and a current package: the package type mapped by the
    // switch below (type -> answer), any other type -1; no package 0. Left out: the engine-made packages (combat, alarm, dialogue ...): here only the
    // record package the picker chose (PKDT type).
    M.Add(TEXT("GetCurrentAIPackage"), [](UNvGame& G, int64 W, int64, int64, double& O)
    {
        const FNvRefState* S = Loaded(G, W); if (!S) return false; O = 0;
        if (!IsActorRef(G, W) || !S->CurrentPackage) return true;
        FNvRecord R; FString E; NvForms::FPackage K;
        if (!G.Reader->ReadRecord(S->CurrentPackage, R, E) || !NvForms::NvReadPackage(*G.Reader, R, K, E)) return false;
        static const int8 Map[32] = { 0, 1, 2, 3, 4, 13, 14, 15, 16, 17, 18, 19, 36, 37, 35, 34, 33, -1, 5, 20, 7, 8, 10, 11, 9, 12, 21, 24, 6, 28, 29, 32 };
        O = K.PackageType < 32 ? Map[K.PackageType] : -1;   // src: the switch of 0x005a0b60 (17 is not a case: -1)
        return true;
    });
    // port: 0x005a3f00 Cmd_IsKiller_Eval full: a dead actor whose killer (+0xc0) is the param
    M.Add(TEXT("IsKiller"), [Flag](UNvGame& G, int64 W, int64 A, int64, double& O) { const FNvRefState* S = Loaded(G, W); return S ? Flag(IsActorRef(G, W) && S->bDead && A && S->Killer == A, O) : false; });
    // port: 0x0059dc90 Script_GetSleepingConditionFunction full: an actor; sit / sleep state 6 -> 1, 7 / 8 -> 2, 9 -> 3, 10 -> 4 (the switch falls through)
    M.Add(TEXT("GetSleeping"), [](UNvGame& G, int64 W, int64, int64, double& O)
    {
        const FNvRefState* S = Loaded(G, W); if (!S) return false; O = 0; if (!IsActorRef(G, W)) return true;
        switch (S->SitSleepState) { case 6: O = 1; break; case 7: case 8: O = 2; break; case 9: O = 3; break; case 10: O = 4; break; default: break; }
        return true;
    });
    // port: 0x005a53e0 Script_IsCombatTargetConditionFunction full -> 0x008bc700 Actor_IsInCombatWithActor part: in combat and the param is in the actor's
    // combat-target array (Actor +0x12c) = the targets of its combat group (src: doc xNVSE GameObjects.h Actor::combatTargets, not confirmed in the game code).
    M.Add(TEXT("IsCombatTarget"), [Flag](UNvGame& G, int64 W, int64 A, int64, double& O) { const FNvRefState* S = Loaded(G, W); return S ? Flag(IsActorRef(G, W) && A && S->bInCombat && NvCombat::IsTargetOf(G, W, A), O) : false; });
    // port: 0x005a4820 Script_GetPlayerTeammateConditionFunction full: an actor only, its teammate flag
    M.Add(TEXT("GetPlayerTeammate"), [Flag](UNvGame& G, int64 W, int64, int64, double& O) { const FNvRefState* S = Loaded(G, W); return S ? Flag(IsActorRef(G, W) && S->bTeammate, O) : false; });
    M.Add(TEXT("IsChild"), [Flag](UNvGame& G, int64 W, int64, int64, double& O)
    {
        const FNvRefState* S = Loaded(G, W); if (!S || !IsActorSig(S->BaseSig)) return S ? Flag(false, O) : false;
        FNvRecord B; FString Err; NvForms::FActor A;
        if (!G.Reader->ReadRecord(S->Base, B, Err) || !NvForms::NvReadActor(*G.Reader, B, A, Err)) return false;
        if (A.IsCreature() || !A.Race) return Flag(false, O);
        FNvRecord RR; NvForms::FRace Race;
        if (!G.Reader->ReadRecord(A.Race, RR, Err) || !NvForms::NvReadRace(*G.Reader, RR, Race, Err)) return false;
        return Flag((Race.Flags & 4) != 0, O);   // RACE DATA flags: bit 2 = child
    });
    // ---- doors, containers, destruction
    // GetLocked: Script_GetLockedConditionFunction 0x0059d010. A reference with lock data answers 2 when its lock difficulty field reaches the minimum (1; 2 when a perk
    // entry point 0x20 adds something: perk entry points are not evaluated here) else 1 when the lock flag (bit 0) is set, else 0. A reference with no lock data gives 0;
    // a terminal answers from its own hacking state (not modelled).
    // GetLockLevel: pLock->GetLevel(ref) 0x00430a10 = the lock level byte, plus (int)fLeveledLockMult * the reference's level (capped at 99) when the leveled flag (bit 2) is set.
    // The reference's level (TESObjectREFR::GetReferenceLevel) is taken as the player's level here: unproven for a non-actor reference.
    // port: 0x0059d010 Script_GetLockedConditionFunction part: a lock: 2 when 0x00430ae0 MeetsMinimumLockLevel (difficulty >= 1), else 1 when locked
    // (0x005021a0 flag 1). Left out: perk entry point 0x20 (it raises that bar to 2; no perk entry points yet) and the terminal branch (TERM with no
    // lock: 2 when the player hacked it, 1 when not unlocked).
    M.Add(TEXT("GetLocked"), [](UNvGame& G, int64 W, int64, int64, double& O)
    {
        const FNvRefState* S = Loaded(G, W); if (!S) return false;
        O = 0; if (!S->bHasLock) return true;
        O = S->LockDifficulty >= 1u ? 2.0 : ((S->LockFlags & 1) ? 1.0 : 0.0); return true;
    });
    // port: 0x0059d100 Script_GetLockLevelConditionFunction part -> 0x00430a10 LockExtraData::GetLevel part: the lock level; a leveled lock (flag 4) adds
    // (int)fLeveledLockMult x level, capped at 99. Left out: the level is the ref's own GetReferenceLevel (here the player's), the terminal branch.
    M.Add(TEXT("GetLockLevel"), [](UNvGame& G, int64 W, int64, int64, double& O)
    {
        const FNvRefState* S = Loaded(G, W); if (!S) return false;
        O = 0; if (!S->bHasLock) return true;
        int32 L = S->LockLevel;
        if (S->LockFlags & 4) { L += int32(G.Rules().G(TEXT("fLeveledLockMult"))) * G.PlayerLevel(); if (L > 99) L = 99; }
        O = L; return true;
    });
    // port: 0x0059d1d0 Script_GetIsLockBrokenConditionFunction part: a lock: 0x00430ae0 MeetsMinimumLockLevel (the XLOC break count >= 1), the same test
    // GetLocked answers 2 for. Left out: perk entry point 0x20 (raises the bar to 2). Was: a Misc value nothing sets.
    M.Add(TEXT("GetIsLockBroken"), [](UNvGame& G, int64 W, int64, int64, double& O) { const FNvRefState* S = Loaded(G, W); if (!S) return false; O = (S->bHasLock && S->LockDifficulty >= 1u) ? 1 : 0; return true; });
    // port: 0x0047b250 BGSOpenCloseForm::GetOpenState part (second read 2026-11-15): left out: OPENING / CLOSING from the running Open / Close sequence.
    // GetOpenState: BGSOpenCloseForm::GetOpenState 0x0047b250: 0 for a reference whose base has no open/close part (only ACTI, TERM, CONT, DOOR have one), else
    // 1 open, 3 closed; 2 opening / 4 closing come from the running open / close animation sequence (no animation here, so those two are never answered).
    // enum: CLOSED_UNKNOWN 0, OPEN 1, OPENING 2, CLOSED 3, CLOSING 4 (include/BGSOpenCloseForm.h).
    M.Add(TEXT("GetOpenState"), [](UNvGame& G, int64 W, int64, int64, double& O)
    {
        const FNvRefState* S = Loaded(G, W); if (!S) return false;
        const FString& B = S->BaseSig; const bool bPart = B == TEXT("ACTI") || B == TEXT("TERM") || B == TEXT("CONT") || B == TEXT("DOOR");
        O = !bPart ? 0 : (S->bOpen ? 1 : 3); return true;
    });
    // port: 0x005a2330 Script_GetDestroyedConditionFunction full (0x00477ba0 IsDestroyed)
    M.Add(TEXT("GetDestroyed"), [Flag](UNvGame& G, int64 W, int64, int64, double& O) { const FNvRefState* S = Loaded(G, W); return S ? Flag(S->bDestroyed, O) : false; });
    // port: 0x005a4c60 Script_GetDestructionStageConditionFunction part: -1 with no ref, else the stage index (FUN_00477430 body not read): here the
    // stage DamageObject keeps.
    M.Add(TEXT("GetDestructionStage"), [](UNvGame& G, int64 W, int64, int64, double& O) { const FNvRefState* S = Loaded(G, W); if (!S) return false; O = S->Misc.FindRef(TEXT("DestructionStage")); return true; });
    M.Add(TEXT("IsInList"), [Flag](UNvGame& G, int64 W, int64 A, int64, double& O)
    {
        const FNvRefState* S = Loaded(G, W); if (!S) return false;
        FNvRecord R; FString Err; NvForms::FFormList L;
        if (!G.Reader->ReadRecord(A, R, Err) || !NvForms::NvReadFormList(*G.Reader, R, L, Err)) return false;
        for (int64 E : G.FormListAdds.FindRef(A)) L.Forms.Add(E);
        return Flag(L.Forms.Contains(S->Base) || L.Forms.Contains(W), O);
    });
    // port: 0x005a05e0 Script_IsWeaponInListConditionFunction part: an actor (with a process) and a form list: 1 when its active weapon is in the list
    // (the record's entries and script-added ones). Left out: the fallback form used when it has no weapon (g_uiConditionFunctionState, not named):
    // no weapon = 0 here; the active weapon = the WEAP it has equipped.
    M.Add(TEXT("IsWeaponInList"), [Flag](UNvGame& G, int64 W, int64 A, int64, double& O)
    {
        const FNvRefState* S = Loaded(G, W); if (!S) return false;
        if (!IsActorRef(G, W) || !A) return Flag(false, O);
        int64 Weap = 0; for (int64 E : S->Equipped) if (G.FormSig(E) == TEXT("WEAP")) { Weap = E; break; }
        if (!Weap) return Flag(false, O);
        FNvRecord R; FString Err; NvForms::FFormList L;
        if (!G.Reader->ReadRecord(A, R, Err) || !NvForms::NvReadFormList(*G.Reader, R, L, Err)) return false;
        for (int64 E : G.FormListAdds.FindRef(A)) L.Forms.Add(E);
        return Flag(L.Forms.Contains(Weap), O);
    });
    // port: 0x005a09b0 Script_GetWeaponAnimTypeConditionFunction part: an actor with a process and a WEAP in hand: the exe table DAT_0118a838 (ints
    // 1,2,3,4,4,5,6,5,7,8,9,10,11,9) at the weapon's type (0x00446390 GetWeaponType = DNAM eType as a signed byte); else 0. Left out: the hand item
    // (process item change): here the WEAP it has equipped.
    M.Add(TEXT("GetWeaponAnimType"), [](UNvGame& G, int64 W, int64, int64, double& O)
    {
        const FNvRefState* S = Loaded(G, W); if (!S) return false; O = 0; if (!IsActorRef(G, W)) return true;
        int64 Weap = 0; for (int64 E : S->Equipped) if (G.FormSig(E) == TEXT("WEAP")) { Weap = E; break; }
        if (!Weap) return true;
        FNvRecord R; FString Err; NvForms::FWeapon K; if (!G.Reader->ReadRecord(Weap, R, Err) || !NvForms::NvReadWeapon(*G.Reader, R, K, Err)) return false;
        static const int32 Table[14] = { 1, 2, 3, 4, 4, 5, 6, 5, 7, 8, 9, 10, 11, 9 };   // src: exe .data DAT_0118a838
        const int32 Type = int32(int8(K.Dnam.AnimationType & 0xff));
        if (Type < 0 || Type > 13) return false;
        O = Table[Type]; return true;
    });
    // port: 0x005a0ab0 IsWeaponSkillType full: the subject's base is a WEAP: 1 when its skill (DNAM m_eWeaponSkill; a non-skill loads as 45, TESObjectWEAP
    // Load) is the param; no WEAP: 1 for 45 (Unarmed), else no answer.
    M.Add(TEXT("IsWeaponSkillType"), [](UNvGame& G, int64 W, int64 A, int64, double& O)
    {
        O = 0; if (!W) return false;
        const int64 Base = G.FormSig(W) == TEXT("WEAP") ? W : G.Ref(W).Base;
        FNvRecord R; FString Err; NvForms::FWeapon K;
        if (!Base || G.FormSig(Base) != TEXT("WEAP") || !G.Reader->ReadRecord(Base, R, Err) || !NvForms::NvReadWeapon(*G.Reader, R, K, Err)) { if (A == 45) { O = 1; return true; } return false; }
        int32 Skill = K.Dnam.Skill; if (Skill < 0x20 || Skill >= 0x2e) Skill = 45;
        O = Skill == A ? 1 : 0; return true;
    });
    // port: 0x005a43b0 Cmd_IsActorTalkingThroughActivator_Eval full -> 0x00973d50 ProcessLists::IsActorTalkingThroughActivator part: an actor; 1 when a
    // talking activator in the high process list has it as its base's temp ref. Left out: the high process list: here the refs streamed in.
    // port: 0x005a3b90 Cmd_IsTalkingActivatorActor_Eval full: the subject's base is a TACT whose temp ref is the param
    M.Add(TEXT("IsTalkingActivatorActor"), [Flag](UNvGame& G, int64 W, int64 A, int64, double& O)
    {
        if (!W) return Flag(false, O); const int64 B = G.Ref(W).Base;
        return Flag(B && G.FormSig(B) == TEXT("TACT") && G.TalkingActivatorActor.FindRef(B) == A, O);
    });
    M.Add(TEXT("IsActorTalkingThroughActivator"), [Flag](UNvGame& G, int64 W, int64, int64, double& O)
    {
        if (!IsActorRef(G, W)) return Flag(false, O);
        for (const int64 R : G.GetActiveRefs()) { const int64 B = G.Ref(R).Base; if (B && G.TalkingActivatorActor.FindRef(B) == W && G.FormSig(B) == TEXT("TACT")) return Flag(true, O); }
        return Flag(false, O);
    });
    // ---- packages (only the script package stack is known; the base package needs the AI)
    // port: 0x005a1c90 Script_GetIsCurrentPackageConditionFunction full: an actor and a PACK; its current package, except that a must-complete one
    // (0x00674d40 IsMustComplete: PKDT flag 0x800) gives way to the package override (here the top AddScriptPackage package) when there is one.
    M.Add(TEXT("GetIsCurrentPackage"), [Flag](UNvGame& G, int64 W, int64 A, int64, double& O)
    {
        const FNvRefState* S = Loaded(G, W); if (!S) return false;
        if (!IsActorRef(G, W) || !A || G.FormSig(A) != TEXT("PACK")) return Flag(false, O);
        int64 P = S->CurrentPackage;
        if (P && S->ScriptPackages.Num())
        {
            FNvRecord R; FString E; NvForms::FPackage K;
            if (G.Reader->ReadRecord(P, R, E) && NvForms::NvReadPackage(*G.Reader, R, K, E) && (K.GeneralFlags & 0x800)) P = S->ScriptPackages.Last();
        }
        return Flag(P == A, O);
    });
    // port: 0x0059dd90 Script_GetSittingConditionFunction full: an actor only; sit / sleep state 1 -> 1, 2 / 3 -> 2, 4 -> 3, 5 -> 4 (the switch falls through)
    M.Add(TEXT("GetSitting"), [](UNvGame& G,int64 W,int64,int64,double& O){ O = IsActorRef(G, W) ? NvGetSitting(G.Ref(W)) : 0; return true; }); // src: Script_GetSittingConditionFunction 0059dd90.
    // port: 0x0059de90 Script_GetFurnitureMarkerIDConditionFunction full, 0x0059df40 Script_IsCurrentFurnitureRefConditionFunction full: actors only
    M.Add(TEXT("GetFurnitureMarkerID"), [](UNvGame& G,int64 W,int64,int64,double& O){ O = IsActorRef(G, W) ? G.Ref(W).FurnitureNumber : 0; return true; }); // src: Script_GetFurnitureMarkerIDConditionFunction 0059de90.
    M.Add(TEXT("IsCurrentFurnitureRef"), [](UNvGame& G,int64 W,int64 A,int64,double& O){ O = IsActorRef(G, W) && G.Ref(W).FurnitureRef==A ? 1:0; return true; }); // src: Script_IsCurrentFurnitureRefConditionFunction 0059df40.
    M.Add(TEXT("IsCurrentFurnitureObj"), [](UNvGame& G,int64 W,int64 A,int64,double& O){ const auto& S=G.Ref(W); O=S.FurnitureRef && G.Ref(S.FurnitureRef).Base==A ? 1:0; return true; }); // src: Script_IsCurrentFurnitureObjConditionFunction 0059dfe0.
    // ---- speech
    M.Add(TEXT("IsTalking"), [Flag](UNvGame& G, int64 W, int64, int64, double& O) { return Flag(G.LastDialogueSpeaker == W && G.IsSpeaking(W), O); });
    // ---- player flags
    M.Add(TEXT("GetPCEnemyofFaction"), [](UNvGame& G, int64, int64 A, int64, double& O) { O = G.Player().Misc.FindRef(FString::Printf(TEXT("PCEnemy:%llx"), uint64(A))); return true; });
    // port: 0x005a02f0 Script_GetPlayerControlsDisabledConditionFunction full: parameter 1 is a mask of the game's control bits; 1 when any of them is
    // disabled (TestConditionFlags 0x005a03f0: flags & mask). A mask of 0 answers 0.
    M.Add(TEXT("GetPlayerControlsDisabled"), [](UNvGame& G, int64, int64 A, int64, double& O) { O = (NvNativeControlFlags(G.DisabledControls) & int32(A)) != 0 ? 1.0 : 0.0; return true; });
    M.Add(TEXT("IsPlayerMovingIntoNewSpace"), [](UNvGame&, int64, int64, int64, double& O) { O = 0; return true; });   // no cell change is in progress between frames
    static FNvUnproven U_Pc1st(TEXT("Cond"), TEXT("IsPC1stPerson: which player field the condition tests"),
        TEXT("todo: 0x005a3d00 Script_IsPC1stPersonConditionFunction: returns 1 unless a player check whose decompile name (IsDisabledForConditions) is a guess and whose address is not given; taken as 'not in third person' (byte +0x64a, PlayerCharacter_Is3rdPerson 0x004eaf60, set by ForceTemp3rdPerson 0x00950340 -> SetFirstPerson(false)); NvPlayer PlaceEye writes it"));
    M.Add(TEXT("IsPC1stPerson"), [](UNvGame& G, int64, int64, int64, double& O) { const float* V = G.Player().Misc.Find(TEXT("FirstPerson")); O = V ? *V : 1.0; return true; });   // the player agent writes Misc["FirstPerson"]
    M.Add(TEXT("IsXBox"), [](UNvGame&, int64, int64, int64, double& O) { O = 0; return true; });
    M.Add(TEXT("IsWin32"), [](UNvGame&, int64, int64, int64, double& O) { O = 1; return true; });
    // port: 0x005a5a50 Script_IsGoreDisabledConditionFunction full: 1 when ini [General] bDisableAllGore is 1
    M.Add(TEXT("IsGoreDisabled"), [](UNvGame& G, int64, int64, int64, double& O) { O = G.bDisableAllGore ? 1 : 0; return true; });
    M.Add(TEXT("GetVATSMode"), [](UNvGame&, int64, int64, int64, double& O) { O = 0; return true; });   // VATS never runs in the logic layer
    // port: 0x005a60f0 Script_GetChallengeCompletedConditionFunction part -> 0x005a6150 TESChallenge_GetCompleted (flag 2 at +0x70). Left out: who sets
    // that flag; here: the count kept for the challenge reached its threshold.
    M.Add(TEXT("GetChallengeCompleted"), [](UNvGame& G, int64, int64 A, int64, double& O)
    {
        FNvRecord R; FString Err; NvForms::FChallenge C;
        if (!G.Reader->ReadRecord(A, R, Err) || !NvForms::NvReadChallenge(*G.Reader, R, C, Err)) return false;
        O = G.Player().Misc.FindRef(FString::Printf(TEXT("Chal:%llx"), uint64(A))) >= float(C.Threshold) ? 1 : 0; return true;
    });
    // ---- values the evaluator asks through the lookup (the same names are script commands: GetItemCount, GetActorValue, ...)
    auto Query = [](ENvQ K) -> FAnswer { return [K](UNvGame& G, int64 W, int64 A, int64 B, double& O) { FNvCondQuery Q; Q.Kind = K; Q.Who = W; Q.A = A; Q.B = B; return LiveQuery(G, Q, O); }; };
    M.Add(TEXT("GetActorValue"), Query(ENvQ::ActorValue));
    M.Add(TEXT("GetBaseActorValue"), Query(ENvQ::BaseActorValue));
    M.Add(TEXT("GetPermanentActorValue"), Query(ENvQ::PermanentActorValue));
    M.Add(TEXT("GetLevel"), Query(ENvQ::Level));
    M.Add(TEXT("GetHealthPercentage"), Query(ENvQ::HealthPercent));
    M.Add(TEXT("GetFatiguePercentage"), Query(ENvQ::FatiguePercent));
    M.Add(TEXT("GetItemCount"), Query(ENvQ::ItemCount));
    M.Add(TEXT("GetEquipped"), Query(ENvQ::Equipped));
    M.Add(TEXT("GetHasNote"), [](UNvGame& G, int64, int64 A, int64, double& O) { O = G.Notes.Contains(A); return true; });
    M.Add(TEXT("GetMapMarkerVisible"), Query(ENvQ::MapMarkerVisible));
    M.Add(TEXT("GetPCMiscStat"), [](UNvGame& G, int64, int64 A, int64, double& O) { O = G.PCMiscStats.FindRef(int32(A)); return true; });
    M.Add(TEXT("IsPlayerTagSkill"), [](UNvGame& G, int64, int64 A, int64, double& O) { O = G.TagSkills.Contains(int32(A)); return true; });
    M.Add(TEXT("GetDayOfWeek"), Query(ENvQ::DayOfWeek));
    M.Add(TEXT("IsHardcore"), Query(ENvQ::IsHardcore));
    // src: Script_GetWeaponHealthPercConditionFunction (tesconditionfunctions.cpp ~4337): an actor with no weapon (or only its fists) answers 100; with a weapon it is that item's condition percent,
    // which needs per-item health (not kept here): no answer then.
    M.Add(TEXT("GetWeaponHealthPerc"), [](UNvGame& G, int64 W, int64, int64, double& O) { const FNvRefState* S = Loaded(G, W); if (!S) return false; for (int64 Id : S->Equipped) if (G.FormSig(Id) == TEXT("WEAP")) return false; O = 100.0; return true; });
    // port: 0x0059c380 GetMenuModeValue part: menu id 0 = the any-menu test (the decompile names it IsSaveLoadActive), else that menu is open.
    //   While DAT_011cab24 is set (GNvMenuStackQuery) it is GetSelectedTargetIndex(id): that entry is on the menu stack. The only entry then is the Pip-Boy's 1
    //   (UpdatePipboyWaiver state 1: PushMenuStackEntry(1); it opens over no other menu), so id 1 answers 1.
    M.Add(TEXT("MenuMode"), [](UNvGame& G, int64, int64 A, int64, double& O) { O = GNvMenuStackQuery ? A == 1 : (A ? G.MenuModeCode == A : G.MenuModeCode != 0); return true; });
    // port: 0x0059f630 Script_GetInFactionConditionFunction full: the param counts only when it is a FACT; an actor only; HasFaction (rank -1 = not a
    // member). The one-entry cache (last ref, faction, answer) is left out: it only saves time.
    M.Add(TEXT("GetInFaction"), [](UNvGame& G, int64 W, int64 A, int64, double& O) { const FNvRefState* S = Loaded(G, W); if (!S) return false; O = IsActorRef(G, W) && A && G.FormSig(A) == TEXT("FACT") && G.FactionRank(W, A) >= 0; return true; });
    M.Add(TEXT("HasPerk"), [](UNvGame& G, int64 W, int64 A, int64 B, double& O) { const FNvRefState* S = Loaded(G, W); if (!S) return false; O = (B ? S->TeamPerks : S->Perks).FindRef(A) > 0; return true; });
    M.Add(TEXT("GetReputation"), [](UNvGame& G, int64, int64 A, int64 B, double& O) { O = (B ? G.ReputationFame : G.ReputationInfamy).FindRef(A); return true; });
    M.Add(TEXT("GetIsID"), [Flag](UNvGame& G, int64 W, int64 A, int64, double& O) { const FNvRefState* S = Loaded(G, W); return S ? Flag(S->Base == A, O) : false; });
    // port: 0x0059f9b0 Script_GetIsUsedItemConditionFunction full: an item param equal to the idle manager's used item (0x006008f0), or a form list that holds it.
    M.Add(TEXT("GetIsUsedItem"), [Flag](UNvGame& G, int64, int64 A, int64, double& O)
    {
        if (!A || !G.UsedItem) return Flag(false, O);
        if (A == G.UsedItem) return Flag(true, O);
        if (G.FormSig(A) != TEXT("FLST")) return Flag(false, O);
        FNvRecord R; FString Err; NvForms::FFormList L;
        if (!G.Reader->ReadRecord(A, R, Err) || !NvForms::NvReadFormList(*G.Reader, R, L, Err)) return false;
        return Flag(L.Forms.Contains(G.UsedItem) || G.FormListAdds.FindRef(A).Contains(G.UsedItem), O);
    });
    // port: 0x0059fa90 Script_GetIsUsedItemTypeConditionFunction full: a form type param equal to the used item's form type.
    M.Add(TEXT("GetIsUsedItemType"), [Flag](UNvGame& G, int64, int64 A, int64, double& O) { return Flag(A > 0 && A < 121 && G.UsedItem && G.FormSig(G.UsedItem) == GNvFormTypeNames[A], O); });
    M.Add(TEXT("GetCurrentAIProcedure"), [](UNvGame& G, int64 W, int64, int64, double& O) { return Loaded(G, W) ? NvCurrentAIProcedure(G, W, O) : false; });   // NvPackages.cpp
    M.Add(TEXT("GetIsReference"), [Flag](UNvGame&, int64 W, int64 A, int64, double& O) { return Flag(W == A, O); });
    M.Add(TEXT("GetIsSex"), [Flag](UNvGame& G, int64 W, int64 A, int64, double& O)
    {   // ACBS flag bit 0 = female (creatures have a sex flag too)
        if (W == NvPlayerRef && G.PlayerLook.bSet) return Flag((G.PlayerLook.bFemale ? 1 : 0) == A, O);   // the Reflectron's sex
        const FNvRefState* S = Loaded(G, W); if (!S || !IsActorSig(S->BaseSig)) return false;
        FNvRecord B; FString Err; NvForms::FActor Ac; if (!G.Reader->ReadRecord(S->Base, B, Err) || !NvForms::NvReadActor(*G.Reader, B, Ac, Err)) return false;
        return Flag(((Ac.ConfigFlags & 1) ? 1 : 0) == A, O);
    });
    M.Add(TEXT("GetPCIsSex"), [Flag](UNvGame& G, int64, int64 A, int64, double& O)
    {
        if (G.PlayerLook.bSet) return Flag((G.PlayerLook.bFemale ? 1 : 0) == A, O);    // the Reflectron's sex (RaceSexMenu writes the player's TESNPC)
        FNvRecord B; FString Err; NvForms::FActor Ac; if (!G.Reader->ReadRecord(NvPlayerBase, B, Err) || !NvForms::NvReadActor(*G.Reader, B, Ac, Err)) return false;
        return Flag(((Ac.ConfigFlags & 1) ? 1 : 0) == A, O);
    });
    M.Add(TEXT("GetXPForNextLevel"), [](UNvGame& G, int64, int64, int64, double& O) { const int32 L = G.PlayerLevel(); O = L >= G.Rules().MaxLevel() ? 0 : G.Rules().XpForLevel(L + 1) - G.Av(NvPlayerRef, NvAv::ExperiencePoints); return true; });
    M.Add(TEXT("GetReputationThreshold"), [](UNvGame& G, int64, int64 A, int64 B, double& O)
    {   // ranks of both values through the GMST thresholds, combined by the mode in B (tesreputation.cpp)
        FNvRecord R; FString Err; NvForms::FReputation Rp; if (!G.Reader->ReadRecord(A, R, Err) || !NvForms::NvReadReputation(*G.Reader, R, Rp, Err)) return false;
        const double Max = Rp.Value; const double Pos = Max > 0 ? G.ReputationFame.FindRef(A) / Max : 0, Neg = Max > 0 ? G.ReputationInfamy.FindRef(A) / Max : 0;
        O = FNvRules::ReputationThreshold(int32(B), G.Rules().ReputationRank(Pos), G.Rules().ReputationRank(Neg)); return true;
    });
    // ---- weather: only a weather the scripts forced (SetWeather / ForceWeather) is known; natural weather needs the sky system
    auto ForcedWeather = [](UNvGame& G) -> int64 { for (const TPair<FString, float>& P : G.Player().Misc) if (P.Key.StartsWith(TEXT("Weather:"))) return int64(FCString::Strtoui64(*P.Key.Mid(8), nullptr, 16)); return 0; };
    M.Add(TEXT("IsRaining"), [ForcedWeather, Flag](UNvGame& G, int64, int64, int64, double& O)
    {
        const int64 W = ForcedWeather(G); if (!W) return false;
        FNvRecord R; FString Err; NvForms::FWeather Wt; if (!G.Reader->ReadRecord(W, R, Err) || !NvForms::NvReadWeather(*G.Reader, R, Wt, Err)) return false;
        return Flag((Wt.Flags & 4) != 0, O);   // WTHR classification flag: rainy
    });
    M.Add(TEXT("GetIsCurrentWeather"), [ForcedWeather, Flag](UNvGame& G, int64, int64 A, int64, double& O) { const int64 W = ForcedWeather(G); return W ? Flag(W == A, O) : false; });
    M.Add(TEXT("IsPlayerInRegion"), [](UNvGame& G, int64, int64 A, int64 B, double& O) { return NvGameAnswer(G, TEXT("PlayerInRegion"), 0, A, B, O); });
    return M;
}

// The lookup the evaluator calls for everything that needs the live game.
bool LiveQuery(UNvGame& G, const FNvCondQuery& Q, double& Out)
{
    auto Actor = [&]() -> FNvRefState* { if (!Q.Who) return nullptr; FNvRefState& S = G.Ref(Q.Who); return S.bLoaded ? &S : nullptr; };
    switch (Q.Kind)
    {
    // port: 0x0059c4f0 Script_GetActorValueConditionFunction part: an actor; enabled = its current value; disabled = the value of its base form's
    // owner (here the base we hold, no damage / modifiers). Left out: a SetActorValue on the reference also shows in that base here.
    case ENvQ::ActorValue: { FNvRefState* S = Actor(); if (!S) return false; Out = G.IsEnabled(Q.Who) ? G.Av(Q.Who, int32(Q.A)) : S->ValueBase.FindRef(int32(Q.A)); return true; }
    // src: 0x0059c680 GetPermanentActorValue: a disabled actor (FUN_00440da0 = TESForm::GetDisabled) reads its base form's owner, as GetActorValue above
    case ENvQ::BaseActorValue: case ENvQ::PermanentActorValue: { FNvRefState* S = Actor(); if (!S) return false; Out = S->ValueBase.FindRef(int32(Q.A)) + (Q.Kind == ENvQ::PermanentActorValue && G.IsEnabled(Q.Who) ? S->ValueMod.FindRef(int32(Q.A)) : 0.f); return true; }
    case ENvQ::Level: { FNvRefState* S = Actor(); if (!S) return false; Out = Q.Who == NvPlayerRef ? G.PlayerLevel() : S->Level; return true; }
    case ENvQ::HealthPercent: case ENvQ::FatiguePercent:
    {
        FNvRefState* S = Actor(); if (!S) return false;
        const int32 Av = Q.Kind == ENvQ::HealthPercent ? NvAv::Health : NvAv::Fatigue;
        const double Max = S->ValueBase.FindRef(Av) + S->ValueMod.FindRef(Av);
        Out = Max > 0 ? FMath::Clamp(S->Value(Av) / Max, 0.0, 1.0) : 0.0; return true;   // GetHealthPercentage is a 0..1 fraction
    }
    case ENvQ::ItemCount: { FNvRefState* S = Actor(); if (!S) return false; Out = G.ItemCount(Q.Who, Q.A); return true; }
    case ENvQ::Equipped:
    {   // port: 0x0059da90 Script_GetEquippedConditionFunction full (with H_GetEquipped): an actor and a form; a form list (0x55): any entry (the record's
        // and the script-added ones, one list in the game) worn; else that form worn
        FNvRefState* S = Actor(); if (!S) return false;
        if (G.FormSig(Q.A) == TEXT("FLST"))
        {
            TArray<int64> All = G.FormListAdds.FindRef(Q.A);
            FNvRecord R; FString E; NvForms::FFormList L; if (G.Reader->ReadRecord(Q.A, R, E) && NvForms::NvReadFormList(*G.Reader, R, L, E)) All.Append(L.Forms);
            Out = 0.0; for (int64 F : All) if (S->Equipped.Contains(F)) { Out = 1.0; break; }
            return true;
        }
        Out = S->Equipped.Contains(Q.A) ? 1.0 : 0.0; return true;
    }
    case ENvQ::QuestRunning: Out = G.Script.Quest(Q.A).bRunning; return true;
    case ENvQ::QuestStage: Out = G.Script.Quest(Q.A).CurrentStage; return true;
    case ENvQ::QuestCompleted: Out = G.Script.Quest(Q.A).bCompleted; return true;
    case ENvQ::StageDone: Out = G.Script.Quest(Q.A).StagesDone.Contains(int32(Q.B)); return true;
    case ENvQ::QuestVariable: case ENvQ::ScriptVariable:
    {   // port: 0x0059e1a0 Cmd_Shared_Eval_59e1a0 part: only parameter 1 counts (the run-on reference is not used): a reference (form types 0x3a..0x40, 0x69)
        // gives its own locals, a quest (0x47) its quest locals, anything else 0; no locals or no owner script: 0. Left out: a reference held in a
        // container (GetReplacementReference: the item's own locals), not kept here.
        Out = 0.0;
        if (!Q.A) return true;
        const FString Sig = G.FormSig(Q.A);
        const bool bRef = Q.A == NvPlayerRef || Sig == TEXT("REFR") || Sig == TEXT("ACHR") || Sig == TEXT("ACRE") || Sig == TEXT("PMIS") || Sig == TEXT("PGRE") || Sig == TEXT("PBEA") || Sig == TEXT("PFLA") || Sig == TEXT("PCBE") || (Sig.IsEmpty() && G.Ref(Q.A).bLoaded);
        if (!bRef && Sig != TEXT("QUST")) return true;
        FInstance* I = G.Script.InstanceFor(Q.A);
        const double* V = I ? I->Vars.Find(int32(Q.B)) : nullptr;
        Out = V ? *V : 0.0; return true;   // no script / variable: the game's variable read gives 0
    }
    case ENvQ::ObjectiveDisplayed: case ENvQ::ObjectiveCompleted:
    {
        const uint8* O = G.Script.Quest(Q.A).Objectives.Find(int32(Q.B));
        Out = (O && (*O & (Q.Kind == ENvQ::ObjectiveDisplayed ? 1 : 2))) ? 1.0 : 0.0; return true;
    }
    case ENvQ::GlobalValue: { bool bF = false; const double V = G.Script.GetGlobal(Q.A, bF); if (!bF) return false; Out = V; return true; }
    case ENvQ::PerkRank: { FNvRefState* S = Actor(); if (!S) return false; Out = (Q.B ? S->TeamPerks : S->Perks).FindRef(Q.A); return true; }   // src: 0x009639e0: B = the companion list
    case ENvQ::FactionRank: { FNvRefState* S = Actor(); if (!S) return false; Out = G.FactionRank(Q.Who, Q.A); return true; }
    case ENvQ::GameTime: Out = G.GameHour; return true;
    case ENvQ::DayOfWeek: Out = int32(G.GameDaysPassed) % 7; return true;   // Calendar::GetGameDayOfWeek @fnv 0x00867ef0
    case ENvQ::Random100: Out = G.Script.Random.RandRange(0, 99); return true;
    case ENvQ::ReputationValue: Out = (Q.B ? G.ReputationFame : G.ReputationInfamy).FindRef(Q.A); return true;
    case ENvQ::PCMiscStat: Out = G.PCMiscStats.FindRef(int32(Q.A)); return true;
    case ENvQ::TagSkill: Out = G.TagSkills.Contains(int32(Q.A)); return true;
    case ENvQ::HasNote: Out = G.Notes.Contains(Q.A); return true;
    // port: 0x005a51e0 Script_GetMapMarkerVisibleConditionFunction full: 0 = no marker or hidden; 1 = visible (flag 1); 2 = visible and a travel
    // location (flag 2). 0x00438ed0 GetVisible / 0x00438ef0 IsTravelLocation full.
    case ENvQ::MapMarkerVisible: { uint8 F = 0; Out = (G.MarkerFlags(Q.Who, F) && (F & 1)) ? ((F & 2) ? 2.0 : 1.0) : 0.0; return true; }
    case ENvQ::IsHardcore: Out = G.bHardcore; return true;
    case ENvQ::MenuMode: Out = GNvMenuStackQuery ? Q.A == 1 : (Q.A ? G.MenuModeCode == Q.A : G.MenuModeCode != 0); return true;   // the stack branch: see the MenuMode lambda
    case ENvQ::PlayerFlag: return false;
    case ENvQ::ListAdded: Out = G.FormListAdds.FindRef(Q.A).Contains(Q.B) ? 1.0 : 0.0; return true;
    case ENvQ::PlayerLook: if (!G.PlayerLook.bSet) return false; Out = Q.A == 0 ? (G.PlayerLook.bFemale ? 1.0 : 0.0) : double(G.PlayerLook.Race); return true;   // RaceSexMenu writes the player's TESNPC
    case ENvQ::Generic:
    {
        const FNvCondFuncInfo* F = NvFindCondFunc(Q.Func);
        return F && NvGameAnswer(G, F->Name, Q.Who, Q.A, Q.B, Out);
    }
    }
    return false;
}
}

bool NvGameAnswer(UNvGame& G, const FString& Name, int64 Who, int64 A, int64 B, double& Out)
{
    const FAnswer* F = Table().Find(Name);
    return F && (*F)(G, Who, A, B, Out);
}
bool NvGameCanAnswer(const FString& Name) { return Table().Contains(Name); }

FNvCondContext NvLiveCondContext(UNvGame& Game, int64 Subject, int64 Target)
{
    FNvCondContext C;
    C.Reader = Game.Reader; C.Rules = &Game.Rules();
    C.Subject = Subject; C.Target = Target;
    if (FNvRefState* S = Game.FindLoaded(Subject)) { C.CombatTarget = S->CombatTarget; C.LinkedRef = S->LinkedRef; }
    UNvGame* G = &Game;
    C.Lookup = [G](const FNvCondQuery& Q, double& Out) { return LiveQuery(*G, Q, Out); };
    return C;
}

// ------------------------------------------------------------------------------------------------ coverage tiers
// FULL = the game's condition function was read in the decompile and what it answers is answered the same here. PARTIAL = an answer exists but it is built from
// state that lacks something (animation, AI, perks ...) or the function was not yet compared with the game's body. NONE = no answer (the condition stays unknown).
NvScr::ENvTier NvCondTier(int32 Func, FString* Why)
{
    const FNvCondFuncInfo* F = NvFindCondFunc(Func); const FString N = F ? FString(F->Name) : FString();
    if (!NvCondHandlerImplemented(Func) && !NvGameCanAnswer(N)) { if (Why) *Why = TEXT("no answer"); return NvScr::ENvTier::None; }
    static const TCHAR* const Full[] = { TEXT("GetStage"), TEXT("GetStageDone"), TEXT("GetQuestRunning"), TEXT("GetQuestCompleted"), TEXT("GetRandomPercent"),
        TEXT("GetGlobalValue"), TEXT("GetDayOfWeek"), TEXT("GetObjectiveDisplayed"), TEXT("GetObjectiveCompleted"),
        // compared line by line 2026-11-15 (NvConditions.cpp port tags): 0x0059f3c0 / 0x0059f770 / 0x0059f240 / 0x0059f750 / 0x0059f450 / 0x0059fbb0
        TEXT("GetIsSex"), TEXT("GetPCIsSex"), TEXT("GetIsRace"), TEXT("GetPCIsRace"), TEXT("GetIsVoiceType"), TEXT("GetIsReference"), TEXT("GetLevel"), TEXT("GetItemCount"), TEXT("GetEquipped"),
        // compared 2026-11-15 07:55: 0x0059c7e0 (actor -> health fraction), 0x0059c8e0 (game time), 0x005a3bf0 (player HasNote), 0x005a5f90 (player hardcore),
        // 0x0059f180 / 0x0059f730 (NPC_ + CLAS param), 0x0059f300 (CREA + type): the handlers in NvConditions.cpp answer the same
        TEXT("GetHealthPercentage"), TEXT("GetCurrentTime"), TEXT("GetHasNote"), TEXT("IsHardcore"), TEXT("GetIsClass"), TEXT("GetPCIsClass"), TEXT("GetIsCreatureType"),
        TEXT("GetInCell"), TEXT("GetInCellParam"), TEXT("GetDistance"),   // 0x0059ef60 (editor id prefix match), 0x0059bfa0
        TEXT("GetReputation"),   // 0x005a5bd0 -> TESReputation 0x006155c0: kind 1 (positive) = the first value, else the second
        TEXT("GetDead"), TEXT("GetInWorldspace"), TEXT("GetInSameCell"),   // 0x0059f0c0 (exact worldspace), 0x0059ee80
        TEXT("GetReputationThreshold"),
        TEXT("GetHeadingAngle"), TEXT("GetUnconscious"), TEXT("IsPS3"), TEXT("GetInFaction"), TEXT("GetDeadCount"), TEXT("GetMapMarkerVisible"), TEXT("GetPlayerTeammate"), TEXT("IsInInterior"), TEXT("GetDestroyed"), TEXT("IsPlayerTagSkill"), TEXT("GetSitting"), TEXT("GetIsCurrentPackage"), TEXT("GetPos"), TEXT("GetAngle"), TEXT("GetTalkedToPC"), TEXT("GetTalkedToPCParam"), TEXT("GetBaseActorValue"), TEXT("IsGoreDisabled"), TEXT("GetRestrained"), TEXT("GetIsGhost"), TEXT("IsKiller"), TEXT("GetSleeping"), TEXT("IsTalkingActivatorActor"), TEXT("IsWeaponSkillType") };   // 0x005a0410, 0x0059fee0, 0x005a3820 (always 0)   // 0x005a5cb0 -> 0x00616a90: the mode table matches FNvRules::ReputationThreshold row by row (ranks of value 1 / value 0)       // 0x0059d840: an actor (vtable 0x100) and IsDead(true): dying counts; UNvGame::Kill sets bDead when death starts; a non-actor has none
    for (const TCHAR* T : Full) if (N == T) { if (Why) *Why = TEXT("function body read and matched"); return NvScr::ENvTier::Full; }
    if (Why) *Why = TEXT("answered, not yet compared with the game's function body, or built from state that lacks AI / animation / perks");
    return NvScr::ENvTier::Partial;
}

