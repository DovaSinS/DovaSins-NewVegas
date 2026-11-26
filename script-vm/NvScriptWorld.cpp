// SPDX-FileCopyrightText: 2026 the DovahKin authors
// SPDX-License-Identifier: GPL-3.0-or-later
// Parts of this file follow functions of FalloutNV.exe 1.4.0.525 as rebuilt by the fnv_decomp project
// (github.com/momusdigital/fnv_decomp, CC0-1.0); the @fnv / port: tags name each one. The game logic
// they describe belongs to its owners (Bethesda Softworks / ZeniMax); no rights in it are claimed here.
// Script commands that act on the live world (handlers registered with NvScr::FRegisterHandler). Each handler runs
// against the UNvGame that owns the script world (NvGameFor); with no game bound (the plain script check) it records
// "not implemented" and answers 0, so nothing is ever reported as executed that was not.
// A command whose real effect lives in a system that does not exist yet (AI packages, combat, animation, menus,
// sky) changes the state it can and is listed through UNvGame::NotePartial, e.g. "AddScriptPackage (partial: no AI yet)".
// The // @fnv line above a handler is the executor in the decompile (tesscriptfunctions.cpp and friends).
#include "NvGame.h"
#include "NewVegasReader.h"
#include "NvForms.h"
#include "NvRules.h"
#include "NvConditions.h"
#include "NvIntroMovie.h"
#include "NvPackages.h"
#include "NvEffects.h"
#include "NvCharGen.h"
#include "NvDialogue.h"

using namespace NvScr;

namespace
{
// reference values travel through expressions as the low 4 bytes of a double (same as the runner)
double RefD(int64 F) { double V = 0; const uint32 Id = uint32(F); FMemory::Memcpy(&V, &Id, 4); return V; }
int32 ToI(double V) { return V >= 2147483647.0 ? MAX_int32 : (V <= -2147483648.0 ? MIN_int32 : int32(V)); }
int64 Tgt(FCtx& C) { return C.CallRef ? C.CallRef : C.Self; }
int32 IArg(FCtx& C, const FCall& Call, int32 I, int32 Def = 0) { double V = Def; C.ArgNumber(Call, I, V, Def); return ToI(V); }
float FltArg(FCtx& C, const FCall& Call, int32 I, float Def = 0.f) { double V = Def; C.ArgNumber(Call, I, V, Def); return float(V); }
FString SArg(const FCall& Call, int32 I) { return Call.Args.IsValidIndex(I) ? Call.Args[I].Text : FString(); }
bool HasArg(const FCall& Call, int32 I) { return Call.Args.IsValidIndex(I); }
bool IsActorSig(const FString& S) { return S == TEXT("NPC_") || S == TEXT("CREA"); }
// port: 0x00572c80 TESObjectREFR_CanBeMoved part: a reference made at run time may always move; else a SCOL / TREE / FLOR / FURN base (form types
// 0x21, 0x25-0x27) may not. Left out: a STAT (0x20) may only move when TESObjectREFR_IsMarker (not read): statics are let through here.
bool CanBeMoved(UNvGame& G, int64 R)
{
    const FNvRefState& S = G.Ref(R);
    if (S.bDynamic) return true;                                                          // src: g_dataHandler->FUN_00469860(id): a run-time id
    const FString& B = S.BaseSig;
    return !(B == TEXT("SCOL") || B == TEXT("TREE") || B == TEXT("FLOR") || B == TEXT("FURN"));
}
// ShowMessage 0x005b4630 / GetButtonPressed 0x005b4a80: the reference when it is not a temporary (run-time) one, else the script; 0 = neither
int64 ScriptOwnerId(UNvGame& G, const FCtx& C)
{
    if (C.Self && !G.Ref(C.Self).bDynamic) return C.Self;
    return C.Prog.RecordId;
}
// TESObjectREFR::IsActor: the reference itself is an actor (ACHR / ACRE, the player, or a run-time actor) - a leveled actor's base is a LVLN / LVLC
bool IsActorRef(UNvGame& G, int64 R)
{
    if (!R) return false;
    if (R == NvPlayerRef) return true;
    const FString Sig = G.FormSig(R);
    return Sig == TEXT("ACHR") || Sig == TEXT("ACRE") || (Sig.IsEmpty() && IsActorSig(G.Ref(R).BaseSig));
}
bool Partial(UNvGame& G, const FCall& Call, const TCHAR* Why) { G.NotePartial(Call.Cmd->Name, Why); return true; }
// one form kept as a Misc key "Prefix:hexid" (floats cannot hold a form id); a new value replaces the old one
void SetMiscForm(FNvRefState& S, const FString& Prefix, int64 Form)
{
    TArray<FString> Del; for (const TPair<FString, float>& P : S.Misc) if (P.Key.StartsWith(Prefix + TEXT(":"))) Del.Add(P.Key);
    for (const FString& K : Del) S.Misc.Remove(K);
    if (Form) S.Misc.Add(FString::Printf(TEXT("%s:%llx"), *Prefix, uint64(Form)), 1.f);
}

#define NV_H(Op, Fn) \
    static bool Fn##_I(UNvGame& G, FCtx& C, const FCall& Call, double& Result); \
    static bool Fn##_W(FCtx& C, const FCall& Call, double& Result) { UNvGame* G = NvGameFor(C.World); if (!G) { C.Run.NotImpl(Call.Cmd->Name); return true; } return Fn##_I(*G, C, Call, Result); } \
    static FRegisterHandler Reg_##Fn(Op, &Fn##_W); \
    static bool Fn##_I(UNvGame& G, FCtx& C, const FCall& Call, double& Result)
// a command whose effect needs a system that does not exist yet and that changes no state we keep
#define NV_PARTIAL(Op, Fn, Why) NV_H(Op, Fn) { (void)C; (void)Result; return Partial(G, Call, TEXT(Why)); }

// %.0f / %.2f / %g / %d in message text, filled from the ShowMessage values
FString FormatMessageText(const FString& In, const TArray<double>& Vals)
{
    FString Out; int32 N = 0;
    for (int32 I = 0; I < In.Len(); ++I)
    {
        if (In[I] != '%') { Out.AppendChar(In[I]); continue; }
        int32 J = I + 1; FString Spec;
        while (J < In.Len() && (FChar::IsDigit(In[J]) || In[J] == '.' || In[J] == '-')) Spec.AppendChar(In[J++]);
        if (J >= In.Len()) { Out.AppendChar('%'); continue; }
        const TCHAR T = In[J];
        if (T == '%') { Out.AppendChar('%'); I = J; continue; }
        if (T != 'f' && T != 'g' && T != 'd' && T != 'i') { Out.AppendChar('%'); continue; }
        const double V = Vals.IsValidIndex(N) ? Vals[N] : 0.0; ++N;
        if (T == 'd' || T == 'i') Out += FString::Printf(TEXT("%d"), ToI(V));
        else if (T == 'g') Out += FString::SanitizeFloat(V);
        else { int32 Prec = 6; const int32 Dot = Spec.Find(TEXT(".")); if (Dot != INDEX_NONE) Prec = FCString::Atoi(*Spec.Mid(Dot + 1)); Out += FString::Printf(TEXT("%.*f"), Prec, V); }
        I = J;
    }
    return Out;
}

// REPU DATA = the maximum value of the reputation (ReputationLimitData)
float RepMax(UNvGame& G, int64 Rep)
{
    FNvRecord R; FString Err; NvForms::FReputation Rp;
    if (G.Reader->ReadRecord(Rep, R, Err) && NvForms::NvReadReputation(*G.Reader, R, Rp, Err)) return Rp.Value;
    return 0.f;
}
TMap<int64, float>& RepSide(UNvGame& G, int32 Kind) { return Kind == 1 ? G.ReputationFame : G.ReputationInfamy; }   // kind 1 = the "first" (positive) value
// ApplyReputationChange @fnv 0x00615c90: amount 1..5 maps to fReputationBump VeryMinor..VeryMajor
double RepBump(UNvGame& G, int32 Amount)
{
    static const TCHAR* K[5] = { TEXT("fReputationBumpVeryMinor"), TEXT("fReputationBumpMinor"), TEXT("fReputationBumpAverage"), TEXT("fReputationBumpMajor"), TEXT("fReputationBumpVeryMajor") };
    return (Amount >= 1 && Amount <= 5) ? G.Rules().G(K[Amount - 1]) : 0.0;
}
void RepChanged(UNvGame& G, int64 Rep) { G.Changed(NvPlayerRef, ENvRefChange::Value); (void)Rep; }
// the corner message of ApplyReputationChange 0x00615c90 / AddReputationValue 0x00615730 / RemoveReputation 0x00615fa0: "%s\n%s" = the REPU's name and
// sRepPositiveGain / sRepNegativeGain / sRepPositiveLoss / sRepNegativeLoss, 2 s (settings named through build/units.json: g_011cbac0, g_011cba58,
// g_011cbb98, g_011cba94) with its sRep...Icon. Left out: the rank-change box (ShowMessageBox 0x006155f0) and its queue while in combat / dialogue
void RepMessage(UNvGame& G, int64 Rep, int32 Kind, bool bLoss)
{   // src: text / icon settings per call: add 1 = g_011cbac0 / g_011cbd5c, add 0 = g_011cba58 / g_011cbad0, remove 1 = g_011cbb98 / g_011cbc34, remove 0 = g_011cba94 / g_011cbad0
    const TCHAR* Text = bLoss ? (Kind == 1 ? TEXT("sRepPositiveLoss") : TEXT("sRepNegativeLoss")) : (Kind == 1 ? TEXT("sRepPositiveGain") : TEXT("sRepNegativeGain"));
    const TCHAR* Icon = bLoss && Kind == 1 ? TEXT("sRepPositiveLossIcon") : Kind == 1 ? TEXT("sRepPositiveGainIcon") : TEXT("sRepNegativeGainIcon");
    FNvRecord R; FString E; const FString Name = G.Reader->ReadRecord(Rep, R, E) ? R.Name : FString();
    G.ShowMessage(FString::Printf(TEXT("%s\n%s"), *Name, *NvRsText(G, Text)), 0, NvRsText(G, Icon));
}
}

// =====================================================================================================================
// References: enable, disable, delete, move, state flags
// =====================================================================================================================
// Disable: Cmd_Disable_Execute 0x005c45e0: optional fade argument; nothing for a run-time-created (temporary) form or one already disabled; a reference with an enable-state parent only warns;
// otherwise it is queued to be disabled at the end of the frame (Script_AddPendingDisabledReference) and the script's action flag bit 0 is set.
// @fnv 0x005c45e0
NV_H(0x1022, Disable)
{
    const int64 R = Tgt(C); FNvRefState& S = G.Ref(R);
    if (!S.bLoaded || S.bDisabled || S.bDynamic) return true;
    if (S.EnableParent) { C.Run.Warn(FString::Printf(TEXT("Disable on %08X ignored: it has an enable state parent"), uint32(R))); return true; }
    const int32 Fade = IArg(C, Call, 0);
    G.QueueDisable(R, Fade != 0);                  // Script_AddPendingDisabledReference(ref, iFade != 0); iFade > 0 sets the fade node fading (LOD type 9) and the reference invisible
    if (Fade < 0) NvFxFadeHold(G, R);
    return Partial(G, Call, TEXT("partial: the fade is timed (the reference is disabled when it ends) but the fading alpha is not drawn"));
}
// Enable: Script_EnableFunction 0x005c43d0: an optional fade argument (0 = no fade); a reference with an enable-state parent only warns; otherwise the delayed disable is cancelled and,
// when disabled, the reference is queued to be enabled; the 3D node's LOD and invisible flags are reset. State and queue are done; the fade flag and the 3D side are not.
// @fnv 0x005c43d0
NV_H(0x1021, Enable)
{
    const int64 R = Tgt(C); FNvRefState& S = G.Ref(R);
    if (!S.bLoaded) return true;
    if (S.EnableParent) { C.Run.Warn(FString::Printf(TEXT("Enable on %08X ignored: it has an enable state parent"), uint32(R))); return true; }
    G.CancelPending(R); NvFxFadeCancel(G, R);      // a running fade-out is stopped: the node's LOD type goes back from 9
    if (S.bDisabled) { G.QueueEnable(R); if (IArg(C, Call, 0, 1) != 0) NvFxFadeIn(G, R); }   // fade argument default 1; 0 = no fade (TESForm_SetDisableFade)
    return Partial(G, Call, TEXT("partial: the fade-in is timed but the fading alpha is not drawn"));
}
// @fnv 0x005d8e20
// port: 0x005d8e20 Cmd_MarkForDelete_Execute part: no reference / the player -> nothing; else queued (g_011cacb8, deleted by the delayed-actions flush).
// Left out: the TESForm::IsDeleted 0x00440d80 test (UNvGame keeps no deleted flag before the flush) and the FUN_00484e60 test before queueing.
NV_H(0x11BB, MarkForDelete) { const int64 R = Tgt(C); if (R && R != NvPlayerRef) G.QueueDelete(R); return true; }
// @fnv 0x005c48c0
// port: 0x005c48c0 Cmd_GetDisabled_Execute full -> port: 0x0059cf50 Script_GetDisabledConditionFunction part: a reference is disabled when it is
// (and no enable is pending: Script_IsPendingEnabledReference 0x005aa680, list g_011caca8) or a plain disable is pending (0x005aa630, list g_011cac98;
// the fade-disable list is not in that test). Left out: no reference -> the locals' action flag bit 0 (not kept here: 0).
NV_H(0x1023, GetDisabled)
{
    const int64 R = Tgt(C); Result = 0.0;
    if (R) Result = ((!G.IsEnabled(R) && !G.IsPendingEnable(R)) || G.IsPendingPlainDisable(R)) ? 1.0 : 0.0;
    return true;
}
// MoveToMarker: Script_MoveToFunctionBase 0x005ccb20 adds (x,y,z) to the marker's position in world axes (positionSlot4.x += dx ...),
// takes the marker's z angle (and, for the player, its x angle), and for an actor stops combat and the alarm, leaves furniture, resets AI.
// Not done here: the CanBeMoved refusal (TESObjectREFR_CanBeMoved 0x00572c80: no SCOL/TREE/FLOR/FURN, STAT only when a marker, unless the id was created at run time), the AI side effects.
// src: tesscriptfunctions.cpp Cmd_MoveToMarker_Execute 0x005ccf50, Script_MoveToFunctionBase 0x005ccb20
// @fnv 0x005ccf50
NV_H(0x109E, MoveToMarker)
{
    if (!CanBeMoved(G, Tgt(C))) return true;                                              // src: Script_MoveToFunctionBase 0x005ccb20 -> TESObjectREFR_CanBeMoved
    G.MoveTo(Tgt(C), C.ArgForm(Call, 0), FVector(FltArg(C, Call, 1), FltArg(C, Call, 2), FltArg(C, Call, 3)));
    return Partial(G, Call, TEXT("partial: the actor's stop-combat / leave-furniture / AI reset are not done; a static that is not a marker is still moved"));
}
// @fnv 0x005cd0e0
NV_H(0x124F, MoveToMarkerWithFade) { if (IsActorSig(G.Ref(Tgt(C)).BaseSig)) G.Ref(Tgt(C)).bFadeMove = true; G.MoveTo(Tgt(C), C.ArgForm(Call, 0), FVector(FltArg(C, Call, 1), FltArg(C, Call, 2), FltArg(C, Call, 3))); return Partial(G, Call, TEXT("partial: the screen fade (HighProcess_FadeOutAndMove), CanBeMoved refusal and AI side effects are not done")); }
// @fnv 0x005c05f0
// port: 0x005c05f0 Cmd_SetPos_Execute part: a reference that cannot be moved (CanBeMoved) is left where it is (true); else Script_SetPosBase (the
// axis set, the rest kept). Left out: the queued call when the task threads are on (g_011c3ea4 > 1: the same result one frame later).
NV_H(0x1007, SetPos)
{
    FNvRefState& S = G.Ref(Tgt(C)); if (!S.bLoaded) return true;
    if (!CanBeMoved(G, S.Id)) return true;
    const int32 Ax = HasArg(Call, 0) ? Call.Args[0].Number : 0; const float V = FltArg(C, Call, 1);
    FVector P = S.Pos;
    if (Ax == 'X' || Ax == 'x' || Ax == 0) P.X = V; else if (Ax == 'Y' || Ax == 'y' || Ax == 1) P.Y = V; else P.Z = V;
    G.SetPos(S.Id, S.Cell, S.World, P, S.Rot); return true;
}
// @fnv 0x005c09c0
NV_H(0x1009, SetAngle)
{
    // port: 0x005c09c0 Cmd_SetAngle_Execute part + 0x005c0b10 Script_SetAngleBase full: a ref that cannot be moved is left alone; the axis byte 'X' / 'Y'
    // / 'Z' sets that angle (degrees * 0.01745329238474369); any other byte changes nothing. Left out: the task-queue path when threads > 1 (same result).
    FNvRefState& S = G.Ref(Tgt(C)); if (!S.bLoaded) return true;
    if (!CanBeMoved(G, S.Id)) return true;
    const int32 Ax = HasArg(Call, 0) ? Call.Args[0].Number : 0; const float V = FltArg(C, Call, 1) * 0.01745329238474369f;
    FVector R = S.Rot;
    if (Ax == 'X') R.X = V; else if (Ax == 'Y') R.Y = V; else if (Ax == 'Z') R.Z = V; else return true;
    G.SetPos(S.Id, S.Cell, S.World, S.Pos, R); return true;
}
// @fnv 0x005c1b80
// port: 0x005c1b80 Cmd_SetScale_Execute full + 0x005c1c10 Script::SetReferenceScale full: the scale is set as given (no clamp); the task-queue path is the same.
NV_H(0x113C, SetScale) { FNvRefState& S = G.Ref(Tgt(C)); if (S.bLoaded) { S.Scale = FltArg(C, Call, 0, 1.f); G.Changed(S.Id, ENvRefChange::Moved); } return true; }
// @fnv 0x005c03d0
NV_H(0x1004, Rotate) { (void)C; return Partial(G, Call, TEXT("partial: no per-frame rotation yet")); }
// src: tesscriptfunctions.cpp Script::SetDestroyedFunction 0x005ce2f0 -> TESForm::SetDestroyed 0x00484650 (form flag 0x00800000 + modified mark)
// @fnv 0x005ce2f0
NV_H(0x10CC, SetDestroyed) { FNvRefState& S = G.Ref(Tgt(C)); if (S.bLoaded) { S.bDestroyed = IArg(C, Call, 0) != 0; G.Changed(S.Id, ENvRefChange::Destroyed); } return true; }
// @fnv 0x005d4b90
NV_H(0x116C, DamageObject) { FNvRefState& S = G.Ref(Tgt(C)); S.Misc.FindOrAdd(TEXT("ObjectDamage")) += FltArg(C, Call, 0); return Partial(G, Call, TEXT("partial: damage stored, no destruction stages yet")); }
// @fnv 0x005da260
NV_H(0x11D8, ClearDestruction) { FNvRefState& S = G.Ref(Tgt(C)); S.Misc.Remove(TEXT("ObjectDamage")); S.Misc.Remove(TEXT("DestructionStage")); S.bDestroyed = false; return true; }
// SetOpenState: Cmd_SetOpenState_Execute 0x005ced30: open requested and the reference not open -> TESObjectREFR::Activate(0, false, 0, 1); close requested and not closed -> Activate;
// then the "Open" / "Close" animation sequence name is stored. Only the state flag and the OnOpen / OnClose blocks are done here (no activation, no animation).
// @fnv 0x005ced30
NV_H(0x10DD, SetOpenState) { FNvRefState& S = G.Ref(Tgt(C)); if (S.bLoaded) { S.bOpen = IArg(C, Call, 0) != 0; G.Changed(S.Id, ENvRefChange::Open); G.RunBlock(S.Id, S.bOpen ? BlockOnOpen : BlockOnClose); } return Partial(G, Call, TEXT("partial: the state flag only: no activation or open / close animation")); }
// Lock: Script_LockFunction 0x005cbf80. An open reference is closed first (action 4 = open: BGSOpenCloseForm::SetOpenState(false, immediate)); a non-zero level
// is stored as the lock level byte; the lock's flag bit 0 is set (LockExtraData::SetLocked 0x00430a90). A reference with no lock data gets lock data made
// (CreateLockData); a terminal sets its difficulty instead. The "as owner" argument (ExtraLock) and terminals are not modelled.
// @fnv 0x005cbf80
NV_H(0x1072, Lock)
{
    FNvRefState& S = G.Ref(Tgt(C)); if (!S.bLoaded) return true;
    const int32 Level = IArg(C, Call, 0);
    if (S.bOpen) { S.bOpen = false; G.Changed(S.Id, ENvRefChange::Open); }
    if (Level) S.LockLevel = int32(uint8(Level));
    S.bHasLock = true; S.bLocked = true; S.LockFlags |= 1;
    G.Changed(S.Id, ENvRefChange::Lock);
    return Partial(G, Call, TEXT("partial: the lock-as-owner argument and terminals are not modelled"));
}
// UnLock: Cmd_UnLock_Execute 0x005cc120 -> LockExtraData::SetLocked(false) 0x00430a90 = clear flag bit 0 and the difficulty field. Terminals / unlock-as-owner not modelled.
// @fnv 0x005cc120
NV_H(0x1073, UnLock)
{
    FNvRefState& S = G.Ref(Tgt(C)); if (!S.bLoaded) return true;
    S.bLocked = false; S.LockFlags &= ~1; S.LockDifficulty = 0;
    G.Changed(S.Id, ENvRefChange::Lock);
    return Partial(G, Call, TEXT("partial: unlock-as-owner and terminals are not modelled"));
}
// @fnv 0x005b57e0
// port: 0x005b57e0 Cmd_SetOwnership_Execute full: no argument -> the player's base form (g_thePlayer->GetNext(): NPC_ 0x7), not the player reference;
// the owner goes into the reference's extra data (V18(0x40) = the save's changed flag)
NV_H(0x1117, SetOwnership) { const int64 R = Tgt(C); if (!R) return true; FNvRefState& S = G.Ref(R); const int64 O = C.ArgForm(Call, 0); S.Owner = O ? O : NvPlayerBase; return true; }
// @fnv 0x005d6d10
NV_H(0x118C, ClearOwnership) { G.Ref(Tgt(C)).Owner = 0; return true; }
// @fnv 0x005d17f0
// port: 0x005d17f0 Cmd_SetCellOwnership_Execute full: (cell, owner); no owner = the player (as SetOwnership); no cell = nothing
NV_H(0x1119, SetCellOwnership) { const int64 Cell = C.ArgForm(Call, 0), O = C.ArgForm(Call, 1); if (Cell) G.CellOwners.Add(Cell, O ? O : NvPlayerBase); return true; }
// @fnv 0x005c7660
// port: 0x005c7660 Cmd_SetCellPublicFlag_Execute full: a cell is set public when the flag > 0, else not public
NV_H(0x10BB, SetCellPublicFlag) { const int64 Cell = C.ArgForm(Call, 0); if (Cell) G.CellPublic.Add(Cell, IArg(C, Call, 1) > 0 ? 1 : 0); return true; }
// port: 0x005ce6b0 Script_GetLinkedRefFunction full: the reference's linked reference id, else 0
NV_H(0x116B, GetLinkedRef) { Result = RefD(G.Ref(Tgt(C)).LinkedRef); return true; }
// @fnv 0x005ce630
NV_H(0x1113, GetParentRef) { Result = RefD(G.Ref(Tgt(C)).EnableParent); return true; }
// @fnv 0x005ce3e0
// port: 0x005ce3e0 Script_GetSelfFunction full: the reference's id, but 0 for a reference that is not persistent and whose base is an item type
// (TESContainer::IsValidContainerType 0x00481f30: form types 0x18-0x1a, 0x1d-0x1f, 0x28, 0x29, 0x2e, 0x2f, 0x31, 0x32, 0x34, 0x67, 0x6c, 0x73, 0x74)
NV_H(0x10CE, GetSelf)
{
    const int64 R = Tgt(C); Result = 0.0;
    if (!R) return true;
    const FNvRefState& S = G.Ref(R);
    static const uint8 ItemTypes[] = { 0x18, 0x19, 0x1a, 0x1d, 0x1e, 0x1f, 0x28, 0x29, 0x2e, 0x2f, 0x31, 0x32, 0x34, 0x67, 0x6c, 0x73, 0x74 };
    bool bItem = false; for (uint8 T : ItemTypes) bItem |= S.BaseSig == GNvFormTypeNames[T];
    if (S.bPersistent || R == NvPlayerRef || !bItem) Result = RefD(R);
    return true;
}
// @fnv 0x005ce360
// port: 0x005ce360 Script_GetActionRefFunction full: the reference's action reference id, else 0
NV_H(0x10CD, GetActionRef) { Result = RefD(G.Ref(Tgt(C)).ActionRef); return true; }
// @fnv 0x005b5950
// port: 0x005b5950 Script_IsActionRefFunction full: 1 when the parameter is the reference's action reference
NV_H(0x1069, IsActionRef) { const int64 T = C.ArgForm(Call, 0); Result = (T && T == G.Ref(Tgt(C)).ActionRef) ? 1.0 : 0.0; return true; }
// @fnv 0x005ce480
// port: 0x005ce480 Script_GetCombatTargetFunction part: 0 unless an actor; else its combat target (the vtable 0x42c call). Left out: how the target is picked.
NV_H(0x10E8, GetCombatTarget) { const int64 R = Tgt(C); Result = IsActorRef(G, R) ? RefD(G.Ref(R).CombatTarget) : 0.0; return true; }
// @fnv 0x005ce5c0
NV_H(0x10CF, GetContainer) { Result = 0.0; return Partial(G, Call, TEXT("partial: the container of a carried item is not tracked")); }
// @fnv 0x005d8cf0
// port: 0x005d8cf0 Cmd_EnterTrigger_Execute part: a ref; the form gets both the OnTriggerEnter (0x20000000) and OnTrigger (0x10000000) event flags,
// becomes the action ref, and the ref's script runs once while the activate depth is under 5. Left out: one run in script order (here the two block
// types run one after the other).
NV_H(0x11BA, EnterTrigger)
{
    const int64 R = Tgt(C), T = C.ArgForm(Call, 0); if (!R) return true;
    static int32 TrigDepth = 0;                                                           // src: g_activateTls_5d8cf0.iActivateDepth < 5
    G.Ref(R).ActionRef = T;
    if (TrigDepth < 5) { ++TrigDepth; G.RunBlock(R, BlockOnTriggerEnter, T, true); G.RunBlock(R, BlockOnTrigger, T, true); --TrigDepth; }
    return true;
}
// PlaceAtMe: Cmd_PlaceAtMe_Execute 0x005c4a70 reads (form, count = 1, distance, direction) and calls PlaceAtMe(ref, form, count, distance, direction, 1.0f).
// That inner function has no body in the decompile, so what distance and direction do is unproven: the object is placed at the reference.
// @fnv 0x005c4a70
NV_H(0x1025, PlaceAtMe)
{
    FNvRefState& At = G.Ref(Tgt(C));
    Result = RefD(G.PlaceAtMe(At.Id, C.ArgForm(Call, 0), FMath::Max(1, IArg(C, Call, 1, 1)), FVector::ZeroVector));
    if (FltArg(C, Call, 2) != 0.f || IArg(C, Call, 3) != 0) C.Run.NotImpl(TEXT("PlaceAtMe (distance / direction)"));
    return true;
}
// @fnv 0x005d9810
NV_H(0x11D1, PlaceLeveledActorAtMe) { Result = RefD(G.PlaceAtMe(Tgt(C), C.ArgForm(Call, 0), 1)); return true; }
// @fnv 0x005df040
NV_H(0x1263, PlaceAtReticle) { Result = 0.0; return Partial(G, Call, TEXT("partial: no crosshair target yet")); }
// port: 0x005de600 Cmd_AddFormToFormList_Execute full: result 0; list and form -> BGSListForm::IncludeForm 0x00590010: only when the form is not in the
// list yet (the record's own entries count too), added at the head (AddHead); the form count and MarkAsModified are the save side.
NV_H(0x1233, AddFormToFormList)
{
    Result = 0.0;
    const int64 L = C.ArgForm(Call, 0), F = C.ArgForm(Call, 1);
    if (!L || !F) return true;
    TArray<int64>& A = G.FormListAdds.FindOrAdd(L);
    if (A.Contains(F)) return true;
    FNvRecord R; FString Err; NvForms::FFormList Rec;
    if (G.Reader->ReadRecord(L, R, Err) && NvForms::NvReadFormList(*G.Reader, R, Rec, Err) && Rec.Forms.Contains(F)) return true;   // src: GetList()->IsInList(form)
    A.Insert(F, 0);                                                                     // src: AddHead
    return true;
}
// @fnv 0x005de700
// port: 0x005de700 Cmd_AddItemToLeveledList_Execute part: (list, item, level, count, health %): a list, an item and a non-zero count add the entry
// (level and count as unsigned shorts; the defaults are 0). Left out: the entry's health (health / 100 on a container extra): item health is not kept.
NV_H(0x1236, AddItemToLeveledList)
{
    FNvLeveledAdd A; A.Item = C.ArgForm(Call, 1); A.Level = uint16(IArg(C, Call, 2, 0)); A.Count = uint16(IArg(C, Call, 3, 0));
    const int64 L = C.ArgForm(Call, 0);
    if (L && A.Item && A.Count) G.LeveledAdds.FindOrAdd(L).Add(A);
    return true;
}
// @fnv 0x005cd910
// port: 0x005cd910 Cmd_SetQuestObject_Execute full: result 0; the form's quest-item flag = n > 0 (v51)
NV_H(0x110D, SetQuestObject) { Result = 0.0; const int64 F = C.ArgForm(Call, 0); if (F) G.Player().Misc.Add(FString::Printf(TEXT("QuestObject:%llx"), uint64(F)), IArg(C, Call, 1) > 0 ? 1.f : 0.f); return true; }
// @fnv 0x005d3e30
NV_H(0x1155, SetItemValue) { G.Ref(Tgt(C)).Misc.Add(TEXT("ItemValue"), float(IArg(C, Call, 0))); return true; }
// @fnv 0x005dae10
NV_H(0x11F5, SetWeaponHealthPerc) { G.Ref(Tgt(C)).Misc.Add(TEXT("WeaponHealthPerc"), FltArg(C, Call, 0)); return true; }
// @fnv 0x005daf90
NV_H(0x11F6, ModWeaponHealthPerc) { G.Ref(Tgt(C)).Misc.FindOrAdd(TEXT("WeaponHealthPerc")) += FltArg(C, Call, 0); return true; }
// @fnv 0x005dc5e0
NV_H(0x1228, SetMinimalUse) { G.Ref(Tgt(C)).Misc.Add(TEXT("MinimalUse"), float(IArg(C, Call, 0))); return true; }
// @fnv 0x005d8220
NV_H(0x11D5, SetBroadcastState) { G.Ref(Tgt(C)).Misc.Add(TEXT("Broadcast"), float(IArg(C, Call, 0))); return Partial(G, Call, TEXT("partial: no radio yet")); }
// @fnv 0x005d81b0
// port: 0x005d81b0 Script_GetBroadcastState full -> 0x00835b90 FalloutRadio_GetBroadcastState part: 1 when the ref's radio station broadcasts.
// Left out: the radio station list (no radio yet): here the Broadcast value SetBroadcastState keeps.
NV_H(0x11D4, GetBroadcastState) { Result = G.Ref(Tgt(C)).Misc.FindRef(TEXT("Broadcast")); return true; }

// =====================================================================================================================
// Inventory
// =====================================================================================================================
// port: 0x008adcf0 Actor_GetPickUpSoundName full: not a use: the item's own pick-up (YNAM) / put-down (ZNAM) sound when it has one; else by form type: a used
// ALCH (0x2f) = its consume sound (ENIT) or none; a WEAP (0x28) by its equip type (BGSEquipType::GetEquipType 0x00479430 = the weapon's ETYP): 0 big guns,
// 2 small guns, 3 melee; anything else UIItemGenericUp / Down. The game returns the sound's editor id; here its SOUN form (0 = none).
static int64 PickUpSound(UNvGame& G, int64 Item, bool bPickUp, bool bUse)
{
    FNvRecord R; FString E; if (!Item || !G.Reader->ReadRecord(Item, R, E)) return 0;
    NvForms::FWeapon W; NvForms::FArmor A; NvForms::FAmmo M; NvForms::FItemForm I; const NvForms::FObject* O = nullptr;
    if (R.Signature == TEXT("WEAP")) { if (NvForms::NvReadWeapon(*G.Reader, R, W, E)) O = &W; }
    else if (R.Signature == TEXT("ARMO")) { if (NvForms::NvReadArmor(*G.Reader, R, A, E)) O = &A; }
    else if (R.Signature == TEXT("AMMO")) { if (NvForms::NvReadAmmo(*G.Reader, R, M, E)) O = &M; }
    else if (NvForms::NvReadItemForm(*G.Reader, R, I, E)) O = &I;
    if (!bUse && O && (bPickUp ? O->SoundPickup : O->SoundDrop)) return bPickUp ? O->SoundPickup : O->SoundDrop;
    const TCHAR* Name = bPickUp ? TEXT("UIItemGenericUp") : TEXT("UIItemGenericDown");
    if (R.Signature == TEXT("ALCH")) { if (bUse) return O == &I ? I.SoundConsume : 0; }
    else if (R.Signature == TEXT("WEAP"))
        switch (O == &W && W.HasEquipType ? W.EquipType : -1)   // src: BGSEquipType.h ET_NONE = -1 (a WEAP with no ETYP; InitializeComponent not read)
        {
        case 0: Name = bPickUp ? TEXT("UIItemGunsBigUp") : TEXT("UIItemGunsBigDown"); break;
        case 2: Name = bPickUp ? TEXT("UIItemGunsSmallUp") : TEXT("UIItemGunsSmallDown"); break;
        case 3: Name = bPickUp ? TEXT("UIItemMeleeUp") : TEXT("UIItemMeleeDown"); break;
        default: break;
        }
    return G.FormByEditorId(TEXT("SOUN"), Name);
}
// AddItem: Cmd_AddItem_Execute 0x005b4be0. Leveled list -> rolled with the target's calc level; form list -> every entry added `count` times; anything else is
// added as is; a weapon gets the "new weapon health" percent (container.ApplyHealthPercentToContainer); the silent argument decides the item-added message;
// an NPC target gets its parts re-initialised (equipped look). Condition percent, the message and the look are not modelled.
// AddItem and AddItemHealthPercent share these steps (same temporary container, then AddContainerToReference); SilentArg = the silent argument's index.
static bool AddItemSteps(UNvGame& G, FCtx& C, const FCall& Call, int32 SilentArg)
{
    const int64 R = Tgt(C), Form = C.ArgForm(Call, 0); const int32 Count = IArg(C, Call, 1);
    if (!Form || Count <= 0) { C.Run.Warn(TEXT("AddItem: no item or count <= 0")); return true; }
    const FString Sig = G.FormSig(Form);
    int64 LastItem = 0; int32 LastCount = 0;                                               // the temporary container's last entry (its note)
    if (Sig == TEXT("LVLI")) { TMap<int64, int32> Out; G.RollLeveled(Form, G.Ref(R).Level > 0 && R != NvPlayerRef ? G.Ref(R).Level : G.PlayerLevel(), Count, Out); for (const TPair<int64, int32>& P : Out) { G.AddItem(R, P.Key, P.Value); LastItem = P.Key; LastCount = P.Value; } }
    else if (Sig == TEXT("FLST"))
    {
        FNvRecord Rec; FString Err; NvForms::FFormList L;
        if (G.Reader->ReadRecord(Form, Rec, Err) && NvForms::NvReadFormList(*G.Reader, Rec, L, Err)) for (int64 E : L.Forms) { G.AddItem(R, E, Count); LastItem = E; LastCount = Count; }
        for (int64 E : G.FormListAdds.FindRef(Form)) { G.AddItem(R, E, Count); LastItem = E; LastCount = Count; }
    }
    else { G.AddItem(R, Form, Count); LastItem = Form; LastCount = Count; }
    // port: 0x004821a0 TESContainer::AddContainerToReference part (the note): the player, not silent (AddItem's 3rd argument 1), one note for the last
    // entry added: "%i %s%s %s" (count, name, sPlural, sAddItemtoInventory) or "%s %s", item form types 24, 25, 30, 31, 40, 41, 46, 47, 50, 103, 108, 115,
    // 116, icon glow_message_giftbox.dds, 2 s, with the sound Actor_GetPickUpSoundName(item, 1, 0) (tescontainer.cpp:886). Left out: per-item scripts /
    // extra data, the list order of a rolled leveled list (TMap order here).
    if (R == NvPlayerRef && LastItem && IArg(C, Call, SilentArg) != 1)
    {
        static const uint8 NoteTypes[] = { 24, 25, 30, 31, 40, 41, 46, 47, 50, 103, 108, 115, 116 };
        const FString IS = G.FormSig(LastItem); bool bNote = false; for (uint8 T : NoteTypes) bNote |= IS == GNvFormTypeNames[T];
        FNvRecord IR; FString IE; const FString Name = G.Reader->ReadRecord(LastItem, IR, IE) ? IR.Name : FString();
        const FString Verb = NvRsText(G, TEXT("sAddItemtoInventory"));
        if (bNote)
        {
            G.ShowMessage(LastCount > 1 ? FString::Printf(TEXT("%i %s%s %s"), LastCount, *Name, *NvRsText(G, TEXT("sPlural")), *Verb) : FString::Printf(TEXT("%s %s"), *Name, *Verb), 0,
                TEXT("Interface\\Icons\\Message Icons\\glow_message_giftbox.dds"));
            if (const int64 Snd = PickUpSound(G, LastItem, true, false)) G.OnSound.Broadcast(Snd, 0);
        }
    }
    if (Sig == TEXT("WEAP") || SilentArg == 3) return Partial(G, Call, TEXT("partial: the item's health percent is not tracked"));
    return true;
}
// @fnv 0x005b4be0
NV_H(0x1002, AddItem) { return AddItemSteps(G, C, Call, 2); }
// port: 0x005d8e80 Cmd_AddItemHealthPercent_Execute part: (item, count, health, silent): the same steps as AddItem (leveled list rolled at the target's
// level, form list entries, else the item), then AddContainerToReference with silent == 1. Left out: ApplyHealthPercentToContainer (item health).
// @fnv 0x005d8e80
NV_H(0x11BC, AddItemHealthPercent) { return AddItemSteps(G, C, Call, 3); }
// port: 0x005b4e90 Cmd_RemoveItem_Execute part: a bound object is removed as is; a form list (0x55) removes every bound-object entry (the record's and the
// script-added ones) the same count; an actor wearing the item loses the worn one first (the worn stack's extra is passed, Dispel(item)): it is taken off.
// Left out: a leveled item (0x34: InventoryChanges_GetLeveledCalculatedBaseObject, the base it rolled is not kept), Script::HandleScriptLocals (an item's
// own script can cap the count), Interface_UpdateInventory, a re-picked package after an NPC
// loses a worn item.
NV_H(0x1052, RemoveItem)
{
    const int64 R = Tgt(C), Form = C.ArgForm(Call, 0); const int32 Count = IArg(C, Call, 1, 1);
    if (!R || !Form) return true;
    TArray<int64> Items;
    const FString Sig = G.FormSig(Form);
    if (Sig == TEXT("FLST"))
    {
        FNvRecord Rec; FString Err; NvForms::FFormList L;
        TArray<int64> All = G.FormListAdds.FindRef(Form);
        if (G.Reader->ReadRecord(Form, Rec, Err) && NvForms::NvReadFormList(*G.Reader, Rec, L, Err)) All.Append(L.Forms);
        for (int64 E : All) if (G.FormSig(E) != TEXT("FLST") && G.FormSig(E) != TEXT("LVLI")) Items.Add(E);   // IsActor_InEditor (bound objects); a nested list is not one
    }
    else if (Sig != TEXT("LVLI")) Items.Add(Form);
    for (int64 Item : Items)
    {
        if (Count <= 0) continue;                                                             // src: if (iRemove > 0) for an actor; a container removes nothing
        FNvRefState& S = G.Ref(R);
        const bool bWorn = IsActorRef(G, R) && S.Equipped.Contains(Item);
        const int32 Have = G.ItemCount(R, Item);
        if (Have > 0) G.AddItem(R, Item, -FMath::Min(Count, Have));
        const int32 Removed = Count;                                                          // src: the message names the asked count (iRemove), had or not
        if (bWorn && G.Ref(R).Equipped.Contains(Item)) { G.Ref(R).Equipped.Remove(Item); G.Changed(R, ENvRefChange::Equipped); }
        if (R == NvPlayerRef && !IArg(C, Call, 2))
        {   // src: the player, no "no message" flag, one of twelve item form types: "%i %s%s %s" (count, name, sPlural, sRemoveItemfromInventory) or "%s %s"
            static const uint8 MsgTypes[] = { 0x18, 0x19, 0x1e, 0x1f, 0x28, 0x29, 0x2e, 0x2f, 0x32, 0x67, 0x6c, 0x73, 0x74 };
            const FString IS = G.FormSig(Item); bool bMsg = false; for (uint8 T : MsgTypes) bMsg |= IS == GNvFormTypeNames[T];
            FNvRecord IR; FString IE; const FString Name = G.Reader->ReadRecord(Item, IR, IE) ? IR.Name : FString();
            const FString Verb = NvRsText(G, TEXT("sRemoveItemfromInventory"));
            if (bMsg)
            {
                G.ShowMessage(Removed > 1 ? FString::Printf(TEXT("%i %s%s %s"), Removed, *Name, *NvRsText(G, TEXT("sPlural")), *Verb) : FString::Printf(TEXT("%s %s"), *Name, *Verb), 0,
                    TEXT("Interface\\Icons\\Message Icons\\glow_message_vaultboy_neutral.dds"));   // QueueUIMessage(.., the exe string 0x010208e0, .., 2.0 s)
                if (const int64 Snd = PickUpSound(G, Item, false, false)) G.OnSound.Broadcast(Snd, 0);   // src: inventorychanges.cpp:17896 Actor_GetPickUpSoundName(pObject, 0, 0)
            }
        }
    }
    return Sig == TEXT("LVLI") ? Partial(G, Call, TEXT("partial: a leveled item's rolled base is not kept")) : true;
}
// @fnv 0x005b5690
// port: 0x005b5690 Cmd_RemoveAllItems_Execute -> 0x004ce380 InventoryChanges_RemoveAllItems part: (destination, retain ownership = 2nd arg given,
// 3rd arg != 0) with no type and no exception list: every item moves to the destination (or is dropped). Left out: the same as RemoveAllTypedItems
// below (player quest items, non-playable biped items, ownership), the quest-target update.
NV_H(0x10AD, RemoveAllItems)
{
    const int64 R = Tgt(C), To = C.ArgForm(Call, 0); FNvRefState& S = G.Ref(R);
    const TMap<int64, int32> All = S.Items;
    for (const TPair<int64, int32>& P : All) { G.AddItem(R, P.Key, -P.Value); if (To) G.AddItem(To, P.Key, P.Value); }
    return true;
}
// @fnv 0x005b55a0
// port: 0x005b55a0 Cmd_RemoveAllTypedItems_Execute -> 0x004ce340 -> port: 0x004ce380 InventoryChanges_RemoveAllItems part: arguments (destination,
// retain ownership, silent, type = -1, exception list); an item in the exception list (the record's entries and script-added ones) stays; a type >= 0
// moves only items of that form type; everything else moves to the destination (or is dropped when there is none).
// Left out: the player's quest items (they stay; a worn one is only taken off), non-playable biped items (they stay), leveled base entries, ownership.
NV_H(0x1249, RemoveAllTypedItems)
{
    const int64 R = Tgt(C), To = C.ArgForm(Call, 0), ListId = C.ArgForm(Call, 4); FNvRefState& S = G.Ref(R);
    const int32 Type = Call.Args.Num() > 3 ? IArg(C, Call, 3) : -1;
    TSet<int64> Except;
    if (ListId)
    {
        FNvRecord Rec; FString Err; NvForms::FFormList L; if (G.Reader->ReadRecord(ListId, Rec, Err) && NvForms::NvReadFormList(*G.Reader, Rec, L, Err)) for (int64 E : L.Forms) Except.Add(E);
        for (int64 E : G.FormListAdds.FindRef(ListId)) Except.Add(E);
    }
    const TMap<int64, int32> All = S.Items;
    for (const TPair<int64, int32>& P : All)
    {
        if (Except.Contains(P.Key)) continue;                                                  // src: filter->IsInList(form) -> skip
        if (Type > -1 && (Type >= 121 || G.FormSig(P.Key) != GNvFormTypeNames[Type])) continue;   // src: type > -1 && form type != type -> skip
        G.AddItem(R, P.Key, -P.Value); if (To) G.AddItem(To, P.Key, P.Value);
    }
    return true;
}
// @fnv 0x005dac60
// port: 0x005dac60 Cmd_ResetInventory_Execute part: any ref, its vtable 0x208 call (ref, 0) - here UNvGame::ResetInventory (back to the record).
NV_H(0x11ED, ResetInventory) { G.ResetInventory(Tgt(C)); return true; }
// @fnv 0x005b53d0
NV_H(0x10A5, RemoveMe) { Tgt(C); return Partial(G, Call, TEXT("partial: the container of a carried item is not tracked")); }
// @fnv 0x005b5860
NV_H(0x10A6, DropMe) { Tgt(C); return Partial(G, Call, TEXT("partial: the container of a carried item is not tracked")); }
// @fnv 0x005b58d0
NV_H(0x1057, Drop)
{
    const int64 R = Tgt(C), Item = C.ArgForm(Call, 0); const int32 N = FMath::Min(IArg(C, Call, 1, 1), G.ItemCount(R, Item));
    if (!Item || N <= 0) return true;
    G.AddItem(R, Item, -N); G.RunBlock(Item, BlockOnDrop, R, true);
    const int64 New = G.PlaceAtMe(R, Item, 1); if (New) G.Ref(New).Misc.Add(TEXT("Count"), float(N));
    return true;
}
// @fnv 0x005d0060
// port: 0x005d0060 Cmd_EquipItem_Execute part: no item -> warning; an actor only; an item already worn is not equipped again (only its "can not
// wear" lock changes); else Actor_QueueEquipObject, and for the player (not silent) "<name> sEquipItemOnPlayer." with the neutral vault boy icon.
// Left out: the lock flag (argument 2: the player can't unequip it, not kept), Actor_QueueEquipObject's own rules (slots; an item not carried is not
// added here), PlayerCharacter_UpdatePlayer3d / UpdateActorAppearance (the UE side redraws on the Equipped change).
NV_H(0x10EE, EquipItem)
{
    const int64 R = Tgt(C), Item = C.ArgForm(Call, 0);
    if (!Item) { C.Run.Warn(TEXT("SCRIPTS: EquipItem failed to generate an item.")); return true; }
    if (!R || !IsActorRef(G, R)) return true;
    FNvRefState& S = G.Ref(R);
    if (S.Equipped.Contains(Item)) return true;                                           // src: a worn stack -> SetCanNotWear(lock), no equip
    if (G.ItemCount(R, Item) <= 0) return true;
    S.Equipped.Add(Item); G.Changed(R, ENvRefChange::Equipped);
    G.RunBlock(Item, BlockOnEquip, R, true); G.RunBlock(R, BlockOnActorEquip, Item, true);
    if (R == NvPlayerRef && !IArg(C, Call, 2))
    {
        FNvRecord IR; FString IE; const FString Name = G.Reader->ReadRecord(Item, IR, IE) ? IR.Name : FString();
        G.ShowMessage(FString::Printf(TEXT("%s %s."), *Name, *NvRsText(G, TEXT("sEquipItemOnPlayer"))), 0, TEXT("Interface\\Icons\\Message Icons\\glow_message_vaultboy_neutral.dds"));
    }
    return true;
}
// @fnv 0x005d0300
// port: 0x005d0300 Cmd_UnequipItem_Execute part: an actor with the item worn: QueueUnEquipObject, and for the player (3rd argument 0)
// "<name> sUnequipItemOnPlayer." with the neutral vault boy icon. Left out: the "can not wear" lock (argument 2) and the no-item branch that only sets it.
NV_H(0x10EF, UnequipItem)
{
    const int64 R = Tgt(C), Item = C.ArgForm(Call, 0);
    if (!R || !Item || !IsActorRef(G, R)) return true;
    FNvRefState& S = G.Ref(R);
    if (!S.Equipped.Contains(Item)) return true;
    S.Equipped.Remove(Item); G.Changed(R, ENvRefChange::Equipped);
    G.RunBlock(Item, BlockOnUnequip, R, true); G.RunBlock(R, BlockOnActorUnequip, Item, true);
    if (R == NvPlayerRef && IArg(C, Call, 2) == 0)
    {
        FNvRecord IR; FString IE; const FString Name = G.Reader->ReadRecord(Item, IR, IE) ? IR.Name : FString();
        G.ShowMessage(FString::Printf(TEXT("%s %s."), *Name, *NvRsText(G, TEXT("sUnequipItemOnPlayer"))), 0, TEXT("Interface\\Icons\\Message Icons\\glow_message_vaultboy_neutral.dds"));
    }
    return true;
}
// @fnv 0x005b59f0
NV_H(0x100D, Activate)
{
    // port: 0x005b59f0 Script_ActivateFunction part: the player may not activate (warning, false); no reference -> nothing; depth over 5 -> nothing;
    // the activator is the argument, else the reference's action reference; a disabled activator -> nothing; argument 2 = 0 (the default) -> the
    // reference's default action, its OnActivate block skipped (OBJECT_ACTION_USE_DEFAULT); 1 -> a normal activation (the block runs).
    // Left out: the OBJECT_ACTION_ACTIVATE action flag and CloseReference (they only bracket the call); a reference re-activated from inside its own
    // OnActivate block still does its default action here (UNvGame::Activate's guard), the game would run the block again up to depth 5.
    const int64 R = Tgt(C);
    if (R == NvPlayerRef) { C.Run.Warn(TEXT("SCRIPTS: Never have the player character activate something in a script very Bad")); return false; }
    if (!R) return true;
    static int32 Depth = 0;                                                               // src: _tls_uActivateDepth
    if (Depth > 5) return true;
    int64 By = C.ArgForm(Call, 0); if (!By) By = G.Ref(R).ActionRef;
    ++Depth;
    if (By && G.IsEnabled(By)) G.Activate(R, By, IArg(C, Call, 1) == 0);
    --Depth;
    return true;
}

// =====================================================================================================================
// Actors: values, life, factions, perks, spells
// =====================================================================================================================
// @fnv 0x005bdcd0
// port: 0x005bdcd0 Cmd_SetActorValue_Execute part: only an actor (the cast to its value owner); a value with actor value flag 0x4000 is refused
// ("cannot be modified in scripts or the console"); else the value is set. Left out: what the owner's Apply does past setting the base (UNvGame::SetAv).
NV_H(0x100F, SetActorValue)
{
    const int64 R = Tgt(C); const int32 Av = IArg(C, Call, 0);
    if (!IsActorRef(G, R)) return true;
    if (const FNvAvInfo* I = NvAvInfo(Av)) if (I->Flags & 0x4000) return true;          // src: ActorValue_IsFlagSet(uiA, 0x4000)
    G.SetAv(R, Av, FltArg(C, Call, 1)); return true;
}
// @fnv 0x005bde40
// port: 0x005bde40 Cmd_ModActorValue_Execute part: an actor only; flag 0x4000 refused, else the actor's vtable 0x3a8 call (av, value, 0).
// Left out: which of Actor_ModActorValue 0x00880ad0 / Actor_ForceActorValue 0x00880e00 sits at 0x3a8 (vtable not read): kept as a change of the base.
NV_H(0x1010, ModActorValue)
{
    const int64 R = Tgt(C); const int32 Av = IArg(C, Call, 0);
    if (!IsActorRef(G, R)) return true;
    if (const FNvAvInfo* I = NvAvInfo(Av)) if (I->Flags & 0x4000) return true;          // src: ActorValue::GetFlag(actorValue, 0x4000)
    G.SetAv(R, Av, G.Ref(R).ValueBase.FindRef(Av) + FltArg(C, Call, 1)); return true;
}
// @fnv 0x005be190
// port: 0x005be190 Cmd_ForceActorValue_Execute part: an actor only; flag 0x4000 refused; the modifier moves by (new - current), so the current value
// becomes the new value (Base + Mod - Damage). Left out: what Actor_ForceActorValue 0x00880e00 does past that (difficulty scaling of a Health change,
// the value-changed callbacks, skill level check).
NV_H(0x110E, ForceActorValue)
{
    if (!IsActorRef(G, Tgt(C))) return true;
    FNvRefState& S = G.Ref(Tgt(C)); const int32 Av = IArg(C, Call, 0); const float V = FltArg(C, Call, 1);
    if (const FNvAvInfo* I = NvAvInfo(Av)) if (I->Flags & 0x4000) return true;                // src: ActorValue_IsFlagSet(actorValue, 0x4000)
    S.ValueMod.Add(Av, V - S.ValueBase.FindRef(Av) + S.ValueDamage.FindRef(Av)); G.Changed(S.Id, ENvRefChange::Value); return true;
}
// @fnv 0x005bdf20
// port: 0x005bdf20 Cmd_DamageActorValue_Execute part: an actor only; flag 0x4000 refused; the change is -|value|, or +value for a value with flag 0x200
// (ModActorValue: here a damage of |value|, or minus the value). Left out: Health (16) while the actor is in combat goes through another call
// (decompiled as ModRadiation(0, -value), body not read): handled as plain damage.
NV_H(0x1181, DamageActorValue)
{
    const int64 R = Tgt(C); const int32 Av = IArg(C, Call, 0); const float V = FltArg(C, Call, 1);
    if (!IsActorRef(G, R)) return true;
    const FNvAvInfo* I = NvAvInfo(Av);
    if (I && (I->Flags & 0x4000)) return true;
    G.DamageAv(R, Av, (I && (I->Flags & 0x200)) ? -V : FMath::Abs(V), 0); return true;
}
// @fnv 0x005be080
// port: 0x005be080 Cmd_RestoreActorValue_Execute part: an actor only; a value with flag 0x4000 is refused; the amount is |value|, or -value for a value
// with flag 0x200; Actor_RestoreActorValue lowers the damage by it (UNvGame::DamageAv with minus the amount). Left out: the body of Actor_RestoreActorValue.
NV_H(0x1182, RestoreActorValue)
{
    const int64 R = Tgt(C); const int32 Av = IArg(C, Call, 0); const float V = FltArg(C, Call, 1);
    if (!IsActorRef(G, R)) return true;
    const FNvAvInfo* I = NvAvInfo(Av);
    if (I && (I->Flags & 0x4000)) return true;                                             // src: ActorValue::GetFlag(eAV, 0x4000)
    const float Amount = (I && (I->Flags & 0x200)) ? -V : FMath::Abs(V);                   // src: GetFlag(eAV, 0x200) ? -fValue : abs(fValue)
    G.DamageAv(R, Av, -Amount, 0); return true;
}
// @fnv 0x005c6b60
// port: 0x005c6b60 Cmd_ResetHealth_Execute full: an actor only; Health (16) is restored by (base - current) = all its damage; then the limb
// conditions 29, 30, 27, 28, 25, 26, 31 are restored by 999 each.
NV_H(0x1150, ResetHealth)
{
    const int64 R = Tgt(C); if (!IsActorRef(G, R)) return true;
    FNvRefState& S = G.Ref(R); S.ValueDamage.Remove(NvAv::Health); G.Changed(S.Id, ENvRefChange::Value);
    for (const int32 Av : { 29, 30, 27, 28, 25, 26, 31 }) G.DamageAv(R, Av, -999.f, 0);   // src: DAT_0103b2d0 = 999.0f (exe .rdata float)
    return true;
}
// @fnv 0x005be2a0
// port: 0x005be2a0 Cmd_KillActor_Execute part: an actor only, killed by the killer arg. Left out: the already-handled test (magicTarget virtual 4, no body
// read), the XP a player kill gives (ExperiencePoints_GetExperiencePoints 0x006705b0 is called with arguments that do not fit its table, so it is not
// clear which XP is given), the limb gib (body part / dismember args), the queued kill while 3D loads.
NV_H(0x108B, KillActor) { const int64 R = Tgt(C); if (IsActorRef(G, R)) G.Kill(R, C.ArgForm(Call, 0)); return true; }
// @fnv 0x005be5e0
// port: 0x005be5e0 Cmd_ResurrectActor_Execute part: an actor only; Actor_Resurrect 0x0089f780 with (true, ref type != 0, arg == 1). arg 1 = get up
// in place (Health restored by base - current, 3D node reset, process state 3); else a fresh process and a reload in its cell. Neither resets the
// inventory (the old code did on any arg). Left out: the 3D / process reset itself (UE side).
NV_H(0x108C, ResurrectActor) { const int64 R = Tgt(C); if (IsActorRef(G, R)) G.Resurrect(R); return true; }
// @fnv 0x005d0760
// port: 0x005d0760 Cmd_SetUnconscious_Execute part: an actor only; flag != 0 -> unconscious (Actor_SetUnconscious(true)), 0 -> not. Left out: the AI
// process calls around it (Unk_10D, Slot614 / 71c / 338, Actor_EndMovement: no AI process here)
NV_H(0x10F1, SetUnconscious) { const int64 R = Tgt(C); if (!R || !IsActorRef(G, R)) return true; FNvRefState& S = G.Ref(R); S.bUnconscious = IArg(C, Call, 0) != 0; G.Changed(S.Id, ENvRefChange::Dead); return true; }
// @fnv 0x005cffb0
// port: 0x005cffb0 Cmd_SetGhost_Execute full: an actor only; ghost = value > 0 (a negative value clears it)
NV_H(0x10EC, SetGhost) { if (IsActorRef(G, Tgt(C))) G.Ref(Tgt(C)).bGhost = IArg(C, Call, 0) > 0; return true; }
// @fnv 0x005d0920
// port: 0x005d0920 Cmd_SetRestrained_Execute part: an actor only; restrained = value != 0. Left out: Actor_EndMovement (no AI movement)
NV_H(0x10F3, SetRestrained) { if (!IsActorRef(G, Tgt(C))) return true; G.Ref(Tgt(C)).bRestrained = IArg(C, Call, 0) != 0; return Partial(G, Call, TEXT("partial: flag stored, no AI yet")); }
// port: 0x005cd870 Cmd_SetEssential_Execute full: result 0; the actor base's essential flag = value > 0 (value defaults to 0); live references of
// that base follow (they read the base's flag in the game)
NV_H(0x1003, SetEssential)
{
    Result = 0.0;
    const int64 Base = C.ArgForm(Call, 0); const bool b = IArg(C, Call, 1, 0) > 0; if (!Base) return true;
    G.EssentialOverride.Add(Base, b);
    TSet<int64> Done;
    for (int64 Id : G.GetActiveRefs()) if (FNvRefState* S = G.FindLoaded(Id)) if (S->Base == Base) S->bEssential = b;
    return true;
}
// @fnv 0x005dfd30
// port: 0x005dfd30 Cmd_SetActorRefEssential_Execute full: an actor only (else a console line); essential = value > 0
NV_H(0x1273, SetActorRefEssential) { if (!IsActorRef(G, Tgt(C))) return true; G.Ref(Tgt(C)).bEssential = IArg(C, Call, 0) > 0; return true; }
// @fnv 0x005dfc70
NV_H(0x1272, IsActorRefEssential) { Result = G.Ref(Tgt(C)).bEssential ? 1.0 : 0.0; return true; }
// @fnv 0x005d9370
// port: 0x005d9370 Cmd_SetPlayerTeammate_Execute part: an actor only; teammate = value != 0. Left out: Actor_SetPlayerTeammate's follower side (no AI)
NV_H(0x11C5, SetPlayerTeammate) { if (!IsActorRef(G, Tgt(C))) return true; G.Ref(Tgt(C)).bTeammate = IArg(C, Call, 0) != 0; return Partial(G, Call, TEXT("partial: flag stored, no follower AI yet")); }
// SetLevel: Cmd_SetLevel_Execute 0x005d0e30: the player changes the progression level; any other actor gets the base level, the "PC level mult" flag when
// the 2nd argument is set, optional min / max, then its leveled inventory is rolled again. Only the level number is kept here.
// @fnv 0x005d0e30
NV_H(0x1133, SetLevel) { FNvRefState& S = G.Ref(Tgt(C)); S.Level = int32(uint16(IArg(C, Call, 0))); return Partial(G, Call, TEXT("partial: level number only (player progression, PC-level-mult flag, min/max, inventory re-roll not done)")); }
// @fnv 0x005d5390
// port: 0x005d5390 Cmd_AddToFaction_Execute full: faction and an actor reference -> Actor_AddFaction 0x008b8e20 -> ExtraFactionChanges::SetFactionRank
// 0x00436f80: the rank is stored as given (one byte, no clamp; -1 when the rank argument is missing).
NV_H(0x117F, AddToFaction) { const int64 F = C.ArgForm(Call, 0); if (F && IsActorRef(G, Tgt(C))) G.SetFactionRank(Tgt(C), F, int32(int8(Call.Args.Num() > 1 ? IArg(C, Call, 1) : -1))); return true; }
// port: 0x005d5420 Cmd_RemoveFromFaction_Execute full: faction and an actor reference -> Actor_RemoveFaction 0x008b8f20 -> rank -1 (ExtraFactionChanges::RemoveFaction 0x00436e10)
NV_H(0x1180, RemoveFromFaction) { const int64 F = C.ArgForm(Call, 0); if (F && IsActorRef(G, Tgt(C))) G.SetFactionRank(Tgt(C), F, -1); return true; }
// @fnv 0x005c7e60
// port: 0x005c7e60 Cmd_SetFactionRank_Execute full -> 0x008b8580 Actor_SetFactionRank part: an actor only (dynamic cast); the rank is a signed byte;
// -1 on a faction it has takes the change out (here: not a member), else the rank is set / added. Left out: the change-list helpers' bodies.
NV_H(0x1089, SetFactionRank) { const int64 R = Tgt(C), F = C.ArgForm(Call, 0); if (F && IsActorRef(G, R)) G.SetFactionRank(R, F, int8(IArg(C, Call, 1))); return true; }
// @fnv 0x005c8340
// port: 0x005c8340 Cmd_RemoveFromAllFactions_Execute part: an actor only; its faction changes are set so it is in no faction (its base's too).
// Left out: the change-list helper 0x004370f0 body (not read).
NV_H(0x1214, RemoveFromAllFactions) { const int64 R = Tgt(C); if (!IsActorRef(G, R)) return true; FNvRefState& S = G.Ref(R); S.Factions.Reset(); G.Changed(S.Id, ENvRefChange::Faction); return true; }
// @fnv 0x005c81f0
NV_H(0x1078, SetEnemy)
{
    const int64 A = C.ArgForm(Call, 0), B = C.ArgForm(Call, 1); if (!A || !B) return true;
    G.FactionRelOverride.Add(G.NextFactionKey(A, B), IArg(C, Call, 2) ? 0 : 1); G.FactionRelOverride.Add(G.NextFactionKey(B, A), IArg(C, Call, 3) ? 0 : 1); return true;
}
// SetAlly: Script::SetAllyFunction 0x005c8120: faction1 -> faction2 reaction = ALLY (2), or FRIEND (3) when arg 3 is set; faction2 -> faction1 the same with arg 4.
// _FightReaction: NEUTRAL 0, ENEMY 1, ALLY 2, FRIEND 3 (include/TESFaction.h). SetEnemy 0x005c81f0 is the same with ENEMY / NEUTRAL.
// @fnv 0x005c8120
NV_H(0x1079, SetAlly)
{
    const int64 A = C.ArgForm(Call, 0), B = C.ArgForm(Call, 1); if (!A || !B) return true;
    G.FactionRelOverride.Add(G.NextFactionKey(A, B), IArg(C, Call, 2) ? 3 : 2); G.FactionRelOverride.Add(G.NextFactionKey(B, A), IArg(C, Call, 3) ? 3 : 2); return true;
}
// @fnv 0x005ce190
// port: 0x005ce190 Cmd_SetPCEnemyofFaction_Execute full: (faction, flag) sets / clears the faction's flag 0x10 (0x0047eb90 -> FUN_005fc970(0x10, v);
// that helper is a low-confidence decompile) - kept here as PCEnemy:<faction>.
NV_H(0x10C6, SetPCEnemyofFaction) { G.Player().Misc.Add(FString::Printf(TEXT("PCEnemy:%llx"), uint64(C.ArgForm(Call, 0))), float(IArg(C, Call, 1))); return true; }
// @fnv 0x005d9500
// port: 0x005d9500 Cmd_ClearFactionPlayerEnemyFlag_Execute full: the faction's flag 0x10 off (0x0047eb90 with 0) = PCEnemy:<faction> removed
NV_H(0x11C9, ClearFactionPlayerEnemyFlag) { G.Player().Misc.Remove(FString::Printf(TEXT("PCEnemy:%llx"), uint64(C.ArgForm(Call, 0)))); return true; }
// @fnv 0x005d4d90
// port: 0x005d4d90 Script_AddPerkFunction part: (perk, teammate flag) on an actor: its rank of the perk in the list the flag picks (0x009639e0
//   PlayerCharacter_GetPerkRank full: the perk list, or the companion list); under the perk's rank count -> rank + 1 (the result), else the result = the rank
//   it has. Left out: the perk's effects (BGSPerk 0x005eb6a0 in SetPerkRank 0x00963790).
NV_H(0x1176, AddPerk)
{
    const int64 P = C.ArgForm(Call, 0); const bool bTeam = IArg(C, Call, 1) != 0;
    if (P && IsActorRef(G, Tgt(C)))
    {
        FNvRefState& S = G.Ref(Tgt(C)); TMap<int64, int32>& L = bTeam ? S.TeamPerks : S.Perks; const int32 Rank = L.FindRef(P);
        FNvRecord R; FString E; NvForms::FPerk K; const int32 Ranks = G.Reader->ReadRecord(P, R, E) && NvForms::NvReadPerk(*G.Reader, R, K, E) ? K.NumRanks : 0;
        if (Ranks > Rank) { L.Add(P, Rank + 1); G.Changed(Tgt(C), ENvRefChange::Value); Result = Rank + 1; } else Result = Rank;
    }
    return Partial(G, Call, TEXT("partial: perk effects not applied yet"));
}
// @fnv 0x005d4f00
// port: 0x005d4f00 Cmd_RemovePerk_Execute full -> 0x00963900 RemovePerk part: a perk and an actor (v064 = IsActor): the perk leaves the perk list, or the
//   companion list when argument 2 is not 0. Left out: the perk's effects taken off (BGSPerk 0x005eb800), Actor_SetReloadSpeed.
NV_H(0x11A8, RemovePerk)
{
    const int64 P = C.ArgForm(Call, 0);
    if (P && IsActorRef(G, Tgt(C))) { FNvRefState& S = G.Ref(Tgt(C)); (IArg(C, Call, 1) != 0 ? S.TeamPerks : S.Perks).Remove(P); G.Changed(Tgt(C), ENvRefChange::Value); }
    return Partial(G, Call, TEXT("partial: perk effects not applied yet"));
}
// @fnv 0x005c1d40
NV_H(0x101C, AddSpell) { const int64 P = C.ArgForm(Call, 0); if (P) G.Ref(Tgt(C)).Spells.Add(P); return Partial(G, Call, TEXT("partial: no magic effects yet")); }
// @fnv 0x005c1f00
NV_H(0x101D, RemoveSpell) { const int64 P = C.ArgForm(Call, 0); if (P) G.Ref(Tgt(C)).Spells.Remove(P); return Partial(G, Call, TEXT("partial: no magic effects yet")); }
// @fnv 0x005c20e0
NV_PARTIAL(0x1142, Dispel, "partial: no magic effects yet")
// @fnv 0x005c2190
NV_PARTIAL(0x1148, DispelAllSpells, "partial: no magic effects yet")
// @fnv 0x005c1fe0
NV_PARTIAL(0x11D9, CastImmediateOnSelf, "partial: no magic effects yet")
// @fnv 0x005d1b80
// Cmd_PlayMagicShaderVisuals_Execute 0x005d1b80: no reference = the player; nothing when the reference's cell is not loaded or it has no 3D; else a MagicShaderHitEffect(ref, shader, duration; default -1 = until stopped).
NV_H(0x1123, PlayMagicShaderVisuals)
{
    const int64 R = C.CallRef ? C.CallRef : (C.Self ? C.Self : NvPlayerRef);
    if (R != NvPlayerRef && !G.GetActiveRefs().Contains(R)) return true;
    if (!NvFxPlayShader(G, R, C.ArgForm(Call, 0), FltArg(C, Call, 1, -1.f))) return true;
    return Partial(G, Call, TEXT("partial: the membrane (fill / edge) runs and is drawn; particles and addon models are not built"));
}
// @fnv 0x005d2130
// Cmd_StopMagicShaderVisuals_Execute 0x005d2130: ProcessLists_FinishMagicShaderHitEffect(ref or the player, shader): the effect is told to finish (it fades out by its own fade-out time).
NV_H(0x1125, StopMagicShaderVisuals) { NvFxStopShader(G, C.CallRef ? C.CallRef : (C.Self ? C.Self : NvPlayerRef), C.ArgForm(Call, 0)); return true; }
// @fnv 0x005d22d0
NV_PARTIAL(0x1163, PreloadMagicEffect, "partial: no magic effects yet")
// @fnv 0x005c43a0
NV_H(0x10BA, ScriptEffectElapsedSeconds) { Result = 0.0; return Partial(G, Call, TEXT("partial: no magic effect timing yet")); }

// =====================================================================================================================
// AI, combat, animation (state only: there is no AI, combat or animation system yet)
// =====================================================================================================================
// @fnv 0x005cc4f0
// port: 0x005cc4f0 Cmd_AddScriptPackage_Execute part: an actor with a package argument -> NvAddScriptPackage (NvPackages.cpp names what is left out)
NV_H(0x1097, AddScriptPackage) { const int64 P = C.ArgForm(Call, 0); if (P && IsActorRef(G, Tgt(C))) NvAddScriptPackage(G, Tgt(C), P); return true; }
// @fnv 0x005cc7c0
// port: 0x005cc7c0 Cmd_RemoveScriptPackage_Execute part: an actor -> NvRemoveScriptPackage (NvPackages.cpp)
NV_H(0x1098, RemoveScriptPackage) { if (IsActorRef(G, Tgt(C))) NvRemoveScriptPackage(G, Tgt(C)); return true; }
// @fnv 0x005c95a0
// port: 0x005c95a0 Cmd_EvaluatePackage_Execute full: an actor that is not disabled or deleted (vfn +0x360 on a Character = 0x0047c850: false) -> Actor_EvaluatePackage(0, 0)
NV_H(0x105E, EvaluatePackage) { const int64 R = Tgt(C); if (IsActorRef(G, R) && !G.Ref(R).bDisabled && !G.Ref(R).bDeleted) NvBufferEvaluatePackage(G, R, false); return true; }
// @fnv 0x005c9530
// port: 0x005c9530 Cmd_ResetAI_Execute full: the same tests -> Actor_EvaluatePackage(0, 1) (the reset runs in the actor's next update: NvPackages.cpp EvaluateNow)
NV_H(0x11FA, ResetAI) { const int64 R = Tgt(C); if (IsActorRef(G, R) && !G.Ref(R).bDisabled && !G.Ref(R).bDeleted) NvBufferEvaluatePackage(G, R, true); return true; }
// @fnv 0x005c1750
// port: 0x005c1750 Script_StartCombatFunction part: actor and target both alive and loaded (each has a process); an actor whose current package is the dialogue one
//   (type 28, MobileObject 0x009336c0) does not start combat unless the target is the player (the game's warning); then, not in combat yet or the target not yet a
//   target of its group, the process call TryStartCombatAction 0x00916880 (actor, target, 1, 1, no group, 0, 0, force, 0, 1, 0, 1, 0).
// Left out: waking a sleeping / resting player, "force" (= the actor is not a guard, Character::GetActorGuard 0x008d1ed0) with the guard's branch
//   (PlayerCharacter_SetBeingChased 0x005c1a30 + the process call +0x340 0x008e3f00 that wakes the actors in the crime radius), the combat spell cast.
NV_H(0x1016, StartCombat)
{
    const int64 R = Tgt(C), T = C.ArgForm(Call, 0);
    if (!IsActorRef(G, R) || !IsActorRef(G, T)) return true;
    const FNvRefState& S = G.Ref(R);
    if (S.bDead || G.Ref(T).bDead) return true;
    if (S.Talk.IsSet() && T != NvPlayerRef) { UE_LOG(LogTemp, Warning, TEXT("COMBAT: %08X is in conversation so will not go into combat. Do not put startcombat in the dialogue results"), uint32(R)); return true; }
    if (!S.bInCombat || (S.CombatGroup && !NvCombat::IsTargetOf(G, R, T))) NvCombat::TryStart(G, R, T, true);
    return Partial(G, Call, TEXT("partial: the actor joins combat (group, target, script events); the fighting is not ported"));
}
// @fnv 0x005c1a50
// port: 0x005c1a50 Cmd_StopCombat_Execute part: an actor in combat with a combat controller gets its force-stop byte (CombatController_ForceStopCombat 0x005c1ae0):
//   combat ends at its next combat update (NvCombat::Tick). Left out: the player crime list extra is removed (no crime system).
NV_H(0x1017, StopCombat) { const int64 R = Tgt(C); if (IsActorRef(G, R)) { FNvRefState& S = G.Ref(R); if (S.bInCombat && S.CombatGroup) S.bForceStopCombat = true; } return true; }
// @fnv 0x005c1b00
NV_PARTIAL(0x1101, StopCombatAlarmOnActor, "partial: no crime / alarm system yet")
// @fnv 0x005da2a0
NV_PARTIAL(0x105F, SendAssaultAlarm, "partial: no crime / alarm system yet")
// @fnv 0x005d47e0
NV_PARTIAL(0x115C, SendTrespassAlarm, "partial: no crime / alarm system yet")
// @fnv 0x005cd650
NV_H(0x10B1, SetCombatStyle) { SetMiscForm(G.Ref(Tgt(C)), TEXT("CombatStyle"), C.ArgForm(Call, 0)); return Partial(G, Call, TEXT("partial: no combat AI yet")); }
// @fnv 0x005c9670
NV_H(0x105A, SetAlert) { G.Ref(Tgt(C)).bAlerted = IArg(C, Call, 0) != 0; return Partial(G, Call, TEXT("partial: no AI yet")); }
// @fnv 0x005db3f0
NV_H(0x10AB, IgnoreCrime) { G.Ref(Tgt(C)).Misc.Add(TEXT("IgnoreCrime"), float(IArg(C, Call, 0))); return Partial(G, Call, TEXT("partial: no crime system yet")); }
// @fnv 0x005d3d50
NV_H(0x1151, SetIgnoreFriendlyHits) { G.Ref(Tgt(C)).Misc.Add(TEXT("IgnoreFriendlyHits"), float(IArg(C, Call, 0))); return Partial(G, Call, TEXT("partial: no combat AI yet")); }
// @fnv 0x005ce910
NV_H(0x10D3, SetForceSneak) { G.Ref(Tgt(C)).bSneaking = IArg(C, Call, 0) != 0; return Partial(G, Call, TEXT("partial: no AI yet")); }
// @fnv 0x005bc200
NV_PARTIAL(0x115B, SetNoAvoidance, "partial: no AI yet")
// @fnv 0x005d6a60
NV_PARTIAL(0x118B, SetActorsAI, "partial: no AI yet")
// @fnv 0x005d1ab0
NV_PARTIAL(0x1122, SetPackDuration, "partial: no AI yet")
// @fnv 0x005d09e0
NV_PARTIAL(0x10F5, ForceFlee, "partial: no AI yet")
// @fnv 0x005cfef0
NV_PARTIAL(0x107E, StartCannibal, "partial: no AI yet")
// @fnv 0x005cfdf0
NV_PARTIAL(0x107C, StartMisterSandMan, "partial: no AI yet")
// @fnv 0x005dac80
NV_PARTIAL(0x1068, CreateDetectionEvent, "partial: no detection system yet")
// @fnv 0x005c9790
// port: 0x005c9790 Cmd_Look_Execute part: (target, flag), an actor with a process: flag 0 = the target is the script head-track target (process vtable +0x62c = slot 2).
//   Left out: ExtraDataList SetHeadTrackTarget (the save-game copy) and MarkChanged; flag 1 (the mover's look-at 0x008b3cd0 + the path look-at vtable +0x7ac) is reported partial.
NV_H(0x105C, Look)
{
    const int64 R = Tgt(C), T = C.ArgForm(Call, 0); double Flag = 0; C.ArgNumber(Call, 1, Flag);
    if (!R || !T || !IsActorRef(G, R)) return true;
    if (Flag != 0) return Partial(G, Call, TEXT("partial: Look flag 1 (the mover's look-at 0x008b3cd0, path look-at +0x7ac) is not ported"));
    NvSetHeadTrack(G, R, 2, T); return true;
}
// @fnv 0x005c98e0
// port: 0x005c98e0 Cmd_StopLook_Execute part: an actor with a process: its script head-track target is cleared with restore (vtable +0x648(1)).
//   Left out: ExtraDataList SetHeadTrackTarget(0) (the save-game copy); Actor::ClearLookAtTarget 0x008b3d30 and the path look-at (+0x7ac(0)): flag 1 of Look sets nothing here.
NV_H(0x105D, StopLook) { (void)Call; const int64 R = Tgt(C); if (R && IsActorRef(G, R)) NvClearHeadTrack(G, R, 2, true); return true; }
// @fnv 0x005cb0c0
NV_PARTIAL(0x1064, PickIdle, "partial: no animation yet")
// @fnv 0x005daae0
NV_PARTIAL(0x11EB, SetVATSTarget, "partial: no VATS yet")
// SetAllReachable: the executor 0x005bc150 only reads its argument and returns true (nothing else), so doing nothing is the full behaviour.
// @fnv 0x005bc150
NV_H(0x1159, SetAllReachable) { (void)G; (void)C; (void)Call; (void)Result; return true; }
// @fnv 0x005bc1a0
NV_PARTIAL(0x115A, SetAllVisible, "partial: no AI yet")
// @fnv 0x005d49c0
NV_PARTIAL(0x115D, SetSceneIsComplex, "partial: no AI yet")
// @fnv 0x005d54a0
NV_PARTIAL(0x1184, SetDisposition, "partial: no dialogue disposition yet")
// @fnv 0x005dc010
NV_PARTIAL(0x1212, SetCriticalStage, "partial: no combat yet")
// @fnv 0x005d6b60
NV_PARTIAL(0x118A, PushActorAway, "partial: no physics yet")
// @fnv 0x005da570
NV_PARTIAL(0x11E2, FireWeapon, "partial: no combat yet")
// @fnv 0x005d7a30
NV_PARTIAL(0x119C, UseWeapon, "partial: no combat yet")
// @fnv 0x005d3ae0
NV_PARTIAL(0x1146, Reset3DState, "partial: no animation yet")
// @fnv 0x005db870
NV_PARTIAL(0x1211, AttachAshPile, "partial: no effects yet")
// @fnv 0x005ddf90
NV_PARTIAL(0x124D, DetonatePlacedExplosives, "partial: no explosives yet")
// @fnv 0x005c0df0
NV_H(0x1013, PlayGroup)
{
    FNvRefState& S = G.Ref(Tgt(C)); const int32 Grp = HasArg(Call, 0) ? Call.Args[0].Number : 0;
    S.LastAnim = FString::Printf(TEXT("group:%d"), Grp); S.Misc.Add(TEXT("AnimGroup"), float(Grp)); S.Misc.Add(TEXT("AnimFlags"), float(IArg(C, Call, 1)));
    G.Changed(S.Id, ENvRefChange::Anim); return Partial(G, Call, TEXT("partial: no animation playback yet"));
}
// @fnv 0x005cb2d0
NV_H(0x1190, PlayIdle) { const FString Name=SArg(Call,0); const int64 Idle=G.FormByEditorId(TEXT("IDLE"),Name); if(!Idle || !NvStartIdle(G,Tgt(C),Idle)) return Partial(G,Call,TEXT("partial: requested idle unavailable or conditions not satisfied")); return true; } // src: HighProcess::StartIdleAnimation 008dab40 and Animation::SpecialIdlePlay_0 00498290.
// @fnv 0x005c14a0
NV_H(0x1128, IsAnimPlaying) { Result = 0.0; return Partial(G, Call, TEXT("partial: no animation state yet (answers 0)")); }
// @fnv 0x005d23d0
// port: 0x005d23d0 Cmd_SetActorAlpha_Execute part: no reference -> the player; an actor only (with a process); alpha clamped to 0..1.
NV_H(0x1129, SetActorAlpha) { const int64 R = Tgt(C) ? Tgt(C) : NvPlayerRef; if (!IsActorRef(G, R)) return true; G.Ref(R).Misc.Add(TEXT("Alpha"), FMath::Clamp(FltArg(C, Call, 0, 1.f), 0.f, 1.f)); G.Changed(R, ENvRefChange::Anim); return Partial(G, Call, TEXT("partial: alpha stored; the materials have no alpha / fade input yet (same gap as the reference fade)")); }

// =====================================================================================================================
// Speech, messages, sound
// =====================================================================================================================
// @fnv 0x005b4630
// port: 0x005b4630 Cmd_ShowMessage_Execute part: PrepareScriptMessage (not in the index) is not applied to the text; the
// script-owner count DAT_011cac64 is not kept; a button condition our evaluator cannot answer shows the button (Partial)
NV_H(0x1059, ShowMessage)
{
    const int64 Mesg = C.ArgForm(Call, 0);
    FNvRecord R; FString Err; NvForms::FMessage M;
    if (!Mesg) return false;                                       // src: if (!i) return false
    if (!G.Reader->ReadRecord(Mesg, R, Err) || !NvForms::NvReadMessage(*G.Reader, R, M, Err)) return true;   // our reader failed: nothing shown (not a game step)
    TArray<double> Vals;
    for (const TPair<int32, int32>& F : Call.Format) { double V = 0; if (!C.EvalValue(F.Key, F.Value, V)) return false; Vals.Add(V); }
    const FString Text = FormatMessageText(M.Description, Vals);   // src: Script_ParseString of i->description.GetDescription(0, 'DESC'): DESC only
    G.ButtonPressed = -1;                                          // src: Script_ClearButtonPressed 0x005b4940, before the box test
    G.ButtonOwner = ScriptOwnerId(G, C);                           // src: DAT_011cac64 = the reference's id (not a temporary one), else the script's; neither -> return false
    if (!G.ButtonOwner) return false;
    TArray<FString> Buttons; bool bNone = true, bUnknown = false;
    FNvCondContext Ctx = NvLiveCondContext(G, NvPlayerRef, 0);     // src: conditions.ContainsTrait(DAT_011dea3c the player reference, 0)
    for (int32 H = 0; H < M.Buttons.Num() && H < 10; ++H)          // src: while (eb && h < 10)
    {
        TArray<FNvCondition> Cs;
        for (const FNvField& F : M.Buttons[H].Conditions) { FNvCondition Cd; FString E; if (F.Signature == TEXT("CTDA") && NvDecodeCtda(*G.Reader, R, F.Bytes, Cd, E)) Cs.Add(Cd); }
        const ENvTri Pass = NvEvaluateConditions(Cs, Ctx).Result;
        bUnknown |= Pass == ENvTri::Unknown;
        if (Pass != ENvTri::False) { Buttons.Add(M.Buttons[H].Text); bNone = false; }   // src: a[h] = button text, f = false
        else Buttons.Add(FString());                                                      // src: a[h] = " " (exe 0x01020770); QueueMessage 0x007a8e60 drops it from the ';' list, the index stays
    }
    if (bNone) { if (Buttons.IsEmpty()) Buttons.AddDefaulted(); Buttons[0] = TEXT("OK"); }   // src: a[0] = "OK" (exe 0x0103934c) when no button shows
    if ((M.Flags & 1) && Buttons.Num() <= 1 && R.EditorId.StartsWith(TEXT("PreorderMessageInventory"), ESearchCase::IgnoreCase))
    {   // ours, not the game: a pre-order pack's OK-only box (FalloutNV.esm MESG
        //   PreorderMessageInventoryClassic / Mercenary / Caravan / Tribal, shown by VPreorder<Pack>SCRIPT) opens no MessageMenu (menu mode paused the intro each time);
        //   its text goes on the HUD's top-left add-on list (NvHud.cpp PaintAddons) and the box counts as answered with its OK, as the menu's button callback would.
        G.ButtonPressed = 0;
        G.AddonLines.Add(Text);
        G.MessageLog.Add(Text); if (G.MessageLog.Num() > 300) G.MessageLog.RemoveAt(0);
        return true;
    }
    if (M.Flags & 1)                                               // src: BGSMessage::GetIsMessageBox 0x00590d00 (iFlags & 1)
    {   // src: Interface_CreateMessageMenu 0x00703e80 (aText, apcIconFilename = 0, apcTitle = the MESG's FULL, callback, 0, context 23, 0, 0, buttons): MessageMenu 1001
        NvChar::OpenMessage(G, Text, Buttons, M.Name);
        G.MessageLog.Add(Text); if (G.MessageLog.Num() > 300) G.MessageLog.RemoveAt(0);
        return bUnknown ? Partial(G, Call, TEXT("partial: a button condition could not be answered, that button shows")) : true;
    }
    if (!Text.IsEmpty()) G.ShowMessage(Text, Mesg);                // src: else if (p.Length()) QueueUIMessage(...): the corner text (NvHud.cpp)
    return true;
}
// @fnv 0x005d8bf0
// port: 0x005d8bf0 Cmd_ShowWarning_Execute full: reads the text and does nothing more in the PC game (no message on screen)
NV_H(0x11B9, ShowWarning) { return true; }
// @fnv 0x005b4a80
// port: 0x005b4a80 Cmd_GetButtonPressed_Execute full: the caller's id (its reference, or its script when the reference is temporary or missing; neither ->
// false); when a button is waiting and the caller is the one that showed the box, the answer is that button and it is used up (button 0xFF = -1, owner 0);
// any other time -1.
NV_H(0x101F, GetButtonPressed)
{
    const int64 Id = ScriptOwnerId(G, C);
    if (!Id) return false;
    if (G.ButtonPressed > -1 && Id == G.ButtonOwner) { Result = G.ButtonPressed; G.ButtonPressed = -1; G.ButtonOwner = 0; }
    else Result = -1.0;
    return true;
}
// @fnv 0x005c21e0
// port: 0x005c21e0 Cmd_PlaySound_Execute part: the sound plays with no position. Left out: the handle flags (0x20 when the 2nd arg > 0, else
// 0x40000000; | 0x101) - our sound side has no such flags.
NV_H(0x1026, PlaySound) { const int64 S = C.ArgForm(Call, 0); if (S) G.OnSound.Broadcast(S, 0); return true; }
// @fnv 0x005c22f0
// port: 0x005c22f0 Cmd_PlaySound3D_Execute part: only for a reference with its 3D (here: enabled), played at its place and following it (the UE side
// attaches the sound to the reference's actor). Left out: "has 3D" is taken as "enabled" (whether its cell is drawn is the UE side's).
NV_H(0x10B2, PlaySound3D) { const int64 S = C.ArgForm(Call, 0), R = Tgt(C); if (S && R && G.IsEnabled(R)) G.OnSound.Broadcast(S, R); return true; }
// PlayMusic: executor 0x005c24b0 calls FalloutAudioMedia::PlayMedia(music type), EndMediaUpdate, Update.
// @fnv 0x005c24b0
NV_PARTIAL(0x11FF, PlayMusic, "partial: no music player yet")
// @fnv 0x005d15d0
NV_H(0x1114, PlayBink)
{
    // src: tesscriptfunctions.cpp Cmd_PlayBink_Execute 0x005d15d0: filename, skippable=0, pauseaudio=1, fade=1, borders=1.
    // MoviePlayer waits until playback finishes, preserving the original synchronous script-command order.
    if (!NvPlayIntroMovie(G, SArg(Call, 0), IArg(C, Call, 1, 0) != 0, IArg(C, Call, 2, 1) != 0, IArg(C, Call, 3, 1) != 0, IArg(C, Call, 4, 1) != 0))
        return Partial(G, Call, TEXT("partial: intro video unavailable; see NV_INTRO diagnostic"));
    G.NotePartial(Call.Cmd->Name, TEXT("partial: video playback with the game-audio mute; the music hold (4th argument) and the borders (5th) are not applied"));
    return true;
}
// @fnv 0x005c8a50
// port: 0x005c8a50 Cmd_Say_Execute part: (topic, force, actor base, immediate, priority). An actor that is dead says nothing (the game only clears
// its process and sets the SayToDone flag); a live actor or another ref speaks the topic. Left out: the process reset / alert off, the immediate
// path, the branch that runs the line's scripts without speaking (player busy, a process flag, an essential actor knocked down), the talking-
// activator voice made from the actor base arg, iSpeakSoundLipDistance set to 0x7fffffff while it runs.
// Head tracking (exe order vtable +0x674(2), +0x648(0), +0x628): a live actor's script head-track target moves to slot 1 and slot 2 is cleared.
NV_H(0x1033, Say)
{
    const int64 R = Tgt(C); if (IsActorRef(G, R) && G.Ref(R).bDead) return true;
    if (IsActorRef(G, R)) { const int64 Look = G.Ref(R).HeadTrack[2]; NvClearHeadTrack(G, R, 2, false); NvSetHeadTrack(G, R, 1, Look); }
    G.SayTopic(R, C.ArgForm(Call, 0), 0, false); return true;
}
// @fnv 0x005c9100
// port: 0x005c9100 Cmd_SayTo_Execute part: (target, topic, force, option). An actor needs a target; its line still playing ends first
// (MobileObject_StopCurrentDialogue 0x00934250 -> UNvGame::StopSay), then it says the topic to the target. A non-actor speaks it as a talking ref.
// Head tracking (exe order vtable +0x648(0), +0x628 on the target then the actor): without the option arg the target's script target is cleared and it looks at
// the actor (slot 1); the actor's is cleared and it looks at the target. Left out: the process reset, EffectSetting_SetLight 0x0057bd60, the branch that runs the
// line's scripts without speaking, iSpeakSoundLipDistance.
NV_H(0x1034, SayTo)
{
    const int64 R = Tgt(C), T = C.ArgForm(Call, 0);
    if (IsActorRef(G, R)) { if (!T) return true; G.StopSay(R); }
    if (IsActorRef(G, R) && IsActorRef(G, T))
    {
        double Option = 0; C.ArgNumber(Call, 3, Option);
        if (Option == 0) { NvClearHeadTrack(G, T, 2, false); NvSetHeadTrack(G, T, 1, R); }
        NvClearHeadTrack(G, R, 2, false); NvSetHeadTrack(G, R, 1, T);
    }
    // port: 0x005c9100 part: an actor's line goes to its process (Process Start, the else branch), which runs in the actor update; 0x0086e650 Main_OnIdle skips
    //   that update while a menu is up (in menu mode, no fader, no console), so a SayTo given then is said when the menu closes (UNvGame::Advance).
    //   Not followed: the first branch that makes the dialogue item at once (player 0x0094df60 / process 0x0045cd60 / essential + file 6: names not readable).
    if (IsActorRef(G, R) && G.MenuModeCode != 0) { G.QueuedSays.Add({ R, C.ArgForm(Call, 1), T }); return true; }
    G.SayTopic(R, C.ArgForm(Call, 1), T, true); return true;
}
// @fnv 0x005c8740
// src: Cmd_StartConversation_Execute 0x005c8740: an NPC speaker is routed to the target with a dialogue package and the talk starts when it arrives;
// with the player as speaker the target is activated. Here an NPC -> player call starts the talk at once (NvDialogue.cpp); the other forms stay off.
NV_H(0x1056, StartConversation)
{
    const int64 Who = Tgt(C);
    if (Who && Who != NvPlayerRef && C.ArgForm(Call, 0) == NvPlayerRef && !HasArg(Call, 1) && G.IsEnabled(Who) && !NvActiveConversation(G)) NvStartConversation(G, Who);
    return Partial(G, Call, TEXT("partial: the talk starts at once (no walk-up package, no dialogue camera); topic and location arguments are not used"));
}
// @fnv 0x005d82a0
NV_PARTIAL(0x11D6, StartRadioConversation, "partial: no radio yet")
// @fnv 0x005c9610
// port: 0x005c9610 Cmd_AddTopic_Execute full -> 0x00952830 PlayerCharacter_AddTopic part (read to the end): no topic or one already known -> nothing; else
// the player knows it. Left out: the list order (added at the head, then SortTopicList 0x0061a5a0): a set here, the talk menu sorts its own rows.
NV_H(0x1058, AddTopic) { const int64 T = C.ArgForm(Call, 0); if (T) G.KnownTopics.Add(T); return true; }
// @fnv 0x005d4cc0
// port: 0x005d4cc0 Cmd_SetTalkingActivatorActor_Execute full: a ref whose base is a talking activator (form type 22, TACT) gets the actor as its base's
// temp ref (shared by every ref of that base). The voice it then speaks with is the dialogue side's.
NV_H(0x1171, SetTalkingActivatorActor)
{
    const int64 R = Tgt(C); if (!R) return true;
    const int64 Base = G.Ref(R).Base;
    if (Base && G.FormSig(Base) == TEXT("TACT")) G.TalkingActivatorActor.Add(Base, C.ArgForm(Call, 0));
    return true;
}
// @fnv 0x005be900
static FNvUnproven U_GetGameSetting(TEXT("Script"), TEXT("GetGameSetting of a setting that is neither in a plugin nor in the exe default rows (NvRules.cpp)"), TEXT("searched: the exe default of each name used by the rules was read; the other hundreds of settings were not extracted. Such a call answers 0 and warns"));
// port: 0x005be900 Cmd_GetGameSetting_Execute part: result 0; an int setting -> its int, a float -> its float, a string / other type or no such
// setting -> 0 (a plugin GMST wins, else the exe default). Left out: exe defaults of names no rule asked for (U_GetGameSetting)
NV_H(0x1100, GetGameSetting) { double V = 0; if (!C.World.GameSetting(SArg(Call, 0), V)) { Result = 0; C.Run.Warn(FString::Printf(TEXT("GetGameSetting: %s not found"), *SArg(Call, 0))); } else Result = V; return true; }
// @fnv 0x005dfa20
// port: 0x005dfa20 Script_IsDLCInstalledFunction part: 1 when an installed content package's display name matches (no case). Left out: the
// package list (BSContentPackage via QDLCUtility): here the loaded plugin names that start with the name.
NV_H(0x126F, IsDLCInstalled) { const FString N = SArg(Call, 0); Result = 0.0; for (const FString& P : G.Reader->Plugins) if (P.StartsWith(N, ESearchCase::IgnoreCase)) Result = 1.0; return true; }

// =====================================================================================================================
// Player: experience, karma, reputation, notes, stats, controls
// =====================================================================================================================
// port: 0x005d5140 Cmd_RewardXP_Execute full -> port: 0x008d5100 PlayerXP_::AddExperience part: nothing at or above iMaxCharacterLevel (setting
// 0x011d0c60 xpMaxLevel); the XP never goes past the threshold of the top level (ConvertActorValue(max) = FNvRules::XpForLevel, as CheckCanLevelUp
// 0x008d55e0 uses it); ModAV(XP, amount). Left out: ApplyPerkModifiers(entry point 9) (perk entry points are not built, U_DamagePerks) and so the
// rounding FUN_004e4430 of a perk-scaled float (an int stays as it is). BSAudio::Precache("UILevelUp") only loads the sound: nothing plays here.
NV_H(0x1177, RewardXP)
{
    FNvRefState& P = G.Player(); const int32 Before = G.PlayerLevel();
    const int32 MaxL = G.Rules().MaxLevel();
    if (Before >= MaxL) return true;
    int32 Xp = IArg(C, Call, 0);
    const float Now = G.Av(NvPlayerRef, NvAv::ExperiencePoints); const int32 Req = G.Rules().XpForLevel(MaxL);
    if (int32(Now) + Xp > Req) Xp -= int32(Now) + Xp - Req;                             // src: fXP = GetActorValue(0x18) + iXP; if (fXP > iReq) iXP -= fXP - iReq
    P.ValueBase.FindOrAdd(NvAv::ExperiencePoints) += float(Xp);
    G.Changed(NvPlayerRef, ENvRefChange::Value);
    if (G.PlayerLevel() > Before) G.Changed(NvPlayerRef, ENvRefChange::Value);   // a level up: the HUD reads PlayerLevel()
    return true;
}
// RewardKarma: Cmd_RewardKarma_Execute 0x005d51a0 -> PlayerCharacter::RewardKarma 0x0094fd30: the change is cut so the karma stays within iKarmaMin .. iKarmaMax (settings 0x011cdd6c / 0x011cd644,
// identified by the exe's setting table; defaults -1000 / 1000), nothing happens when the karma is already at that limit in the change's direction, else AdjustActorValue(Karma, change).
// port: 0x0094fd30 PlayerCharacter_RewardKarma part: the cut, then (before the limit test, so also at the limit) the sound UIKarmaDown / UIKarmaUp,
// then nothing at the limit, else the change. Left out: the corner message: major (change beyond iKarmaChangeThreshold) or minor, texts / icons
// sKarmaMajorLost / sKarmaMinorLost / sKarmaMinorGained / sKarmaMajorGained (+ ...Image), settings named through build/units.json; the threshold's
// default is not a string and FalloutNV.esm has no GMST for it, so which of the two shows is not known (U_KarmaMessage).
static FNvUnproven U_KarmaMessage(TEXT("Script"), TEXT("RewardKarma's corner message (major / minor karma gained / lost)"), TEXT("searched: index, settings (iKarmaChangeThreshold = setting 0x011d26ac, its default is an int with no string in build/units.json), game files (no GMST iKarmaChangeThreshold in FalloutNV.esm), real game: not measured. PlayerCharacter_RewardKarma 0x0094fd30 picks the major text when |change| reaches the threshold; with no threshold the message stays off (the sound plays)"));
// @fnv 0x005d51a0
NV_H(0x1204, RewardKarma)
{
    FNvRefState& P = G.Player(); const int32 Cur = int32(P.ValueBase.FindRef(NvAv::Karma)); int32 Ch = IArg(C, Call, 0);
    const int32 Min = int32(G.Rules().G(TEXT("iKarmaMin"))), Max = int32(G.Rules().G(TEXT("iKarmaMax")));
    if (Ch < 0) { if (Cur + Ch < Min) Ch = Min - Cur; } else if (Cur + Ch > Max) Ch = Max - Cur;
    if (const int64 S = G.FormByEditorId(TEXT("SOUN"), Ch < 0 ? TEXT("UIKarmaDown") : TEXT("UIKarmaUp"))) G.OnSound.Broadcast(S, 0);   // src: GetSoundHandleByEditorID(.., 0x121).Play
    if ((Ch > 0 && Cur >= Max) || (Ch < 0 && Cur <= Min)) return Partial(G, Call, TEXT("partial: the karma message is not shown (U_KarmaMessage)"));
    P.ValueBase.Add(NvAv::Karma, float(Cur + Ch)); G.Changed(NvPlayerRef, ENvRefChange::Value);
    return Partial(G, Call, TEXT("partial: the karma message is not shown (U_KarmaMessage)"));
}
// port: 0x005ddd10 Cmd_AddReputation_Execute full -> port: 0x00615c90 TESReputation::ApplyReputationChange part: kind 0 / 1, amount 1..5 -> the
// fReputationBump setting, capped at the REPU's maximum, the corner message with its icon (RepMessage). Left out: the rank-change box / queue.
NV_H(0x1239, AddReputation)
{
    const int64 Rep = C.ArgForm(Call, 0); const int32 Kind = IArg(C, Call, 1), Amount = IArg(C, Call, 2);
    if (!Rep || Kind < 0 || Kind > 1) return false;
    if (Amount <= 0 || Amount >= 6) return true;                                         // src: ApplyReputationChange 0x00615c90: amount 1..5 only
    float& V = RepSide(G, Kind).FindOrAdd(Rep); const float Max = RepMax(G, Rep);
    V += float(RepBump(G, Amount)); if (Max > 0) V = FMath::Min(V, Max);
    RepMessage(G, Rep, Kind, false);
    RepChanged(G, Rep); return true;
}
// @fnv 0x005ddd90
NV_H(0x123B, AddReputationExact)
{
    const int64 Rep = C.ArgForm(Call, 0); const int32 Kind = IArg(C, Call, 1);
    if (!Rep || Kind < 0 || Kind > 1) return false;
    float& V = RepSide(G, Kind).FindOrAdd(Rep); const float Max = RepMax(G, Rep);
    V += FltArg(C, Call, 2); if (Max > 0) V = FMath::Min(V, Max);
    RepMessage(G, Rep, Kind, false);   // src: AddReputationValue 0x00615730
    RepChanged(G, Rep); return true;
}
// @fnv 0x005dde10
NV_H(0x123A, RemoveReputation)
{
    const int64 Rep = C.ArgForm(Call, 0); const int32 Kind = IArg(C, Call, 1), Amount = IArg(C, Call, 2);
    if (!Rep || Kind < 0 || Kind > 1) return false;
    if (Amount <= 0 || Amount >= 6) return true;                                         // src: RemoveReputation 0x00615fa0: amount 1..5 only
    float& V = RepSide(G, Kind).FindOrAdd(Rep); V = FMath::Max(0.f, V - float(RepBump(G, Amount)));
    RepMessage(G, Rep, Kind, true);
    RepChanged(G, Rep); return true;
}
// port: 0x005ddf10 Cmd_SetReputation_Execute full: kind 0 / 1 else false; TESReputation::SetReputation_00615580: the value as given (no cap)
NV_H(0x1238, SetReputation)
{
    const int64 Rep = C.ArgForm(Call, 0); const int32 Kind = IArg(C, Call, 1);
    if (!Rep || Kind < 0 || Kind > 1) return false;
    RepSide(G, Kind).Add(Rep, FltArg(C, Call, 2)); RepChanged(G, Rep); return true;
}
// @fnv 0x005d5230
// port: 0x005d5230 Cmd_AddNote_Execute full -> port: 0x00966a70 PlayerCharacter_AddNote part: no note -> warning; a note not yet held is added with
// the corner message sComputersAddedNote ('Note Added: %s', build/units.json g_011d3ca0) and the sound UIItemGenericUp, 2 s. Left out: an already
// held note queues an empty message (with the sound): nothing is shown or played here.
NV_H(0x117C, AddNote)
{
    const int64 N = C.ArgForm(Call, 0);
    if (!N) { C.Run.Warn(TEXT("SCRIPTS: Attempt made to add a NULL note to the player character.")); return true; }
    if (G.Notes.Contains(N)) return true;
    G.Notes.Add(N);
    FNvRecord R; FString E; const FString Name = G.Reader->ReadRecord(N, R, E) ? R.Name : FString();
    G.ShowMessage(NvRsText(G, TEXT("sComputersAddedNote")).Replace(TEXT("%s"), *Name), 0);
    if (const int64 S = G.FormByEditorId(TEXT("SOUN"), TEXT("UIItemGenericUp"))) G.OnSound.Broadcast(S, 0);
    return true;
}
// @fnv 0x005d52a0
// port: 0x005d52a0 Cmd_RemoveNote_Execute full -> 0x00966b80 PlayerCharacter_RemoveNote: the note leaves the player's list (the map menu's current
// note resets with it: the DATA page reads the list)
NV_H(0x117D, RemoveNote) { G.Notes.Remove(C.ArgForm(Call, 0)); return true; }
// @fnv 0x005d2520
// port: 0x005d2520 Cmd_ModPCMiscStat_Execute full -> 0x004d5e10 AddMiscStat part: amount 0 -> nothing; a stat under 43 (MS_COUNT: the 0x2B entries of
// CopyIntArrayToObjects 0x004d5f20) moves by the amount, any other id -> the warning. Left out: ChallengeManager::UpdateChallengeProgress (misc-stat
// challenges: no challenge manager here) and the open stats menu's RefreshMiscStat (the Pip-Boy reads the map each time).
NV_H(0x1137, ModPCMiscStat)
{
    const int32 Stat = HasArg(Call, 0) ? int32(Call.Args[0].Number) : 0, Delta = IArg(C, Call, 1);
    if (!Delta) return true;
    if (Stat >= 0 && Stat < 43) G.PCMiscStats.FindOrAdd(Stat) += Delta;
    else C.Run.Warn(*FString::Printf(TEXT("MENUS: Unable to modify miscellaneous stat (id=%d) by %d."), Stat, Delta));
    return true;
}
// @fnv 0x005d95d0
// port: 0x005d95d0 Cmd_SetPlayerTagSkill_Execute part: (skill, slot): a skill (32..45) and a slot >= 0 put that skill in the player class's tag slot.
// Left out: the skill that sat in that slot is not dropped (our tag skills keep no slot order); the slot upper bound (from a call the decompile
// misnames NiStencilProperty_GetType, not read). The old code removed the tag for slot 0.
NV_H(0x11CD, SetPlayerTagSkill) { const int32 Av = HasArg(Call, 0) ? Call.Args[0].Number : -1; if (Av >= 32 && Av < 46 && IArg(C, Call, 1) >= 0) G.TagSkills.Add(Av); return true; }
// @fnv 0x005d73d0
NV_H(0x121B, AddTagSkills) { NvChar::OpenTags(G, IArg(C, Call, 0), true, true); return true; }   // src: Cmd_AddTagSkills_Execute 0x005d73d0: CharGenMenu_Create_(1, n, 1, 1)
// @fnv 0x005d7350
NV_H(0x121A, SetTagSkills) { NvChar::OpenTags(G, IArg(C, Call, 0), false, IArg(C, Call, 1, 1) == 1); return true; }   // src: Cmd_SetTagSkills_Execute 0x005d7350: CharGenMenu_Create_(1, n, 0, second == 1), second defaults to 1
// @fnv 0x005d72f0
// port: 0x005d72f0 Cmd_AddSPECIALPoints_Execute part: the game opens CharGenMenu_Create 0x00753420 kind 0 (the attribute page, n points, only add) -
// that page is not built (a UI job). The points are kept in Misc SpecialPoints and nothing is shown.
NV_H(0x1219, AddSPECIALPoints) { G.Player().Misc.FindOrAdd(TEXT("SpecialPoints")) += IArg(C, Call, 0); return Partial(G, Call, TEXT("partial: CharGenMenu attribute page (kind 0) not built")); }
// @fnv 0x005d7290
NV_H(0x1218, SetSPECIALPoints) { G.Player().Misc.Add(TEXT("SpecialPoints"), float(IArg(C, Call, 0))); return true; }
// @fnv 0x005cae30
// port: 0x005cae30 Cmd_DisablePlayerControls_Execute full / port: 0x005cad20 Cmd_EnablePlayerControls_Execute full: argument n -> flag bit
// (1, 4, 8, 0x10, 2, 0x20, 0x40 in both; kept here as bit n of the argument, read back the same way by GetPlayerControlsDisabled); defaults:
// disable 1 1 1 0 0 0 0, enable all 1
NV_H(0x1061, DisablePlayerControls) { for (int32 I = 0; I < 7; ++I) if (IArg(C, Call, I, I < 3 ? 1 : 0)) G.DisabledControls |= (1 << I); return true; } // src: tesscriptfunctions.cpp Cmd_DisablePlayerControls_Execute 0x005cae30 defaults first three 1, remaining four 0.
// port: 0x005caf40 Cmd_GetPlayerControlsDisabled_Execute full: seven flags (movement, Pip-Boy, fighting, POV, looking, rollover, sneaking; each
// defaults to 1) -> a mask of the game's bits (1, 4, 8, 0x10, 2, 0x20, 0x40); 1 when any masked control is disabled
NV_H(0x1062, GetPlayerControlsDisabled)
{
    static const int32 Native[7] = { 1, 4, 8, 0x10, 2, 0x20, 0x40 };
    int32 Mask = 0; for (int32 I = 0; I < 7; ++I) if (IArg(C, Call, I, 1)) Mask |= Native[I];
    Result = (NvNativeControlFlags(G.DisabledControls) & Mask) != 0 ? 1.0 : 0.0; return true;
}
// @fnv 0x005cad20
NV_H(0x1060, EnablePlayerControls) { for (int32 I = 0; I < 7; ++I) if (IArg(C, Call, I, 1)) G.DisabledControls &= ~(1 << I); return true; }
// @fnv 0x005c7790
// port: 0x005c7790 Cmd_SetInChargen_Execute full: PlayerCharacter_SetInCharGen(flag != 0)
NV_H(0x10E7, SetInChargen) { G.bInChargen = IArg(C, Call, 0) != 0; return true; }
// @fnv 0x005c7800
NV_H(0x127F, GetInCharGen) { Result = G.bInChargen ? 1.0 : 0.0; return true; }
// @fnv 0x005de920
NV_H(0x124B, SetHardcore) { G.bHardcore = IArg(C, Call, 0) != 0; return true; }
// @fnv 0x005d13e0
// port: 0x005d13e0 Cmd_EnableFastTravel_Execute full: arguments (enable, can wait = 1, keep over cell changes = 0); 0 -> fast travel off, waiting =
// argument 2 != 0, argument 3 == 1 sets "disable survives cell change" (else left); != 0 -> on, waiting allowed, "survives" = argument 3 == 1.
// (Kept in the player's Misc: FastTravelEnabled, CanWait, FastTravelNoReset; no fast travel / wait menu reads them yet.)
NV_H(0x1111, EnableFastTravel)
{
    TMap<FString, float>& M = G.Player().Misc; const int32 On = IArg(C, Call, 0), Wait = Call.Args.Num() > 1 ? IArg(C, Call, 1) : 1, Keep = IArg(C, Call, 2);
    M.Add(TEXT("FastTravelEnabled"), On != 0 ? 1.f : 0.f);
    if (On == 0) { M.Add(TEXT("CanWait"), Wait != 0 ? 1.f : 0.f); if (Keep == 1) M.Add(TEXT("FastTravelNoReset"), 1.f); }
    else { M.Add(TEXT("CanWait"), 1.f); M.Add(TEXT("FastTravelNoReset"), Keep == 1 ? 1.f : 0.f); }
    return true;
}
// @fnv 0x005c8620
// port: 0x005c8620 Script_ShowMap full: a ref with map marker data becomes visible (flag 1); a non-zero 2nd arg also makes it a travel location (flag 2);
// when either was new, the corner message sMapMarkerAdded with glow_message_map.dds and the sound UIPopUpMapMarkerAdded, 2 s. Result 1.
// Left out: the ref's changed-flag 0x80000000 (save data). The map itself has no UI yet (U_DataMaps).
NV_H(0x1055, ShowMap)
{
    const int64 M = C.ArgForm(Call, 0); uint8 F = 0; bool bNew = false;
    if (M && G.MarkerFlags(M, F))
    {
        bNew = !(F & 1); F |= 1;
        if (IArg(C, Call, 1)) { bNew |= !(F & 2); F |= 2; }
        G.MapMarkerFlags.Add(M, F);
    }
    if (bNew)
    {
        G.ShowMessage(NvRsText(G, TEXT("sMapMarkerAdded")), 0, TEXT("Interface\\Icons\\Message Icons\\glow_message_map.dds"));
        if (const int64 S = G.FormByEditorId(TEXT("SOUN"), TEXT("UIPopUpMapMarkerAdded"))) G.OnSound.Broadcast(S, 0);
    }
    Result = 1.0; return true;
}
// @fnv 0x005d3b20
// @fnv 0x005d3b20
NV_PARTIAL(0x114A, AddAchievement, "partial: no achievements yet")
// @fnv 0x005dfe30
// port: 0x005dfe30 Cmd_IncrementScriptedChallenge_Execute part: one argument (the challenge), IncrementScriptedChallenge(challenge, 1): always +1.
// Left out: the body of IncrementScriptedChallenge (completion message, rewards).
NV_H(0x1275, IncrementScriptedChallenge) { const int64 Ch = C.ArgForm(Call, 0); if (Ch) G.Player().Misc.FindOrAdd(FString::Printf(TEXT("Chal:%llx"), uint64(Ch))) += 1.f; return true; }
// @fnv 0x005dee30
// port: 0x005dee30 Cmd_UnlockChallenge_Execute -> 0x005f64f0 TESChallengeManager_UnlockChallenge part: the challenge is marked unlocked.
// Left out: the per-type unlocked / locked lists (no challenge menu yet).
NV_H(0x125E, UnlockChallenge) { G.Player().Misc.Add(FString::Printf(TEXT("ChalOn:%llx"), uint64(C.ArgForm(Call, 0))), 1.f); return true; }
// @fnv 0x005def90
// port: 0x005def90 Cmd_RemoveRecurringFromChallenge_Execute full -> 0x005defe0 TESChallenge::RemoveRecurringFromChallenge full: challenge flag 8 on
// (kept as ChalNoRepeat:<challenge>)
NV_H(0x126C, RemoveRecurringFromChallenge) { G.Player().Misc.Add(FString::Printf(TEXT("ChalNoRepeat:%llx"), uint64(C.ArgForm(Call, 0))), 1.f); return true; }
// @fnv 0x005cfc50
NV_H(0x1225, AutoDisplayObjectives) { G.Player().Misc.Add(TEXT("AutoDisplayObjectives"), float(IArg(C, Call, 0))); return true; }
// @fnv 0x005d5560
NV_H(0x1186, SetGlobalTimeMultiplier) { G.Player().Misc.Add(TEXT("GlobalTimeMultiplier"), FltArg(C, Call, 0, 1.f)); return Partial(G, Call, TEXT("partial: multiplier stored, frame time not scaled yet")); }
// @fnv 0x005b7590
NV_H(0x1104, SetWeather) { const int64 W = C.ArgForm(Call, 0); SetMiscForm(G.Player(), TEXT("Weather"), W); if (NvWeatherCommand) { NvWeatherCommand(W, IArg(C, Call, 1) != 0, 0); return true; } return Partial(G, Call, TEXT("partial: no world running")); }
// @fnv 0x005b7660
NV_H(0x112D, ForceWeather) { const int64 W = C.ArgForm(Call, 0); SetMiscForm(G.Player(), TEXT("Weather"), W); if (NvWeatherCommand) { NvWeatherCommand(W, IArg(C, Call, 1) != 0, 1); return true; } return Partial(G, Call, TEXT("partial: no world running")); }
// @fnv 0x005b76d0
NV_H(0x1158, ReleaseWeatherOverride) { SetMiscForm(G.Player(), TEXT("Weather"), 0); if (NvWeatherCommand) { NvWeatherCommand(0, false, 2); return true; } return Partial(G, Call, TEXT("partial: no world running")); }
// @fnv 0x005b76f0
// Cmd_ApplyImageSpaceModifier_Execute: ImageSpaceModifierInstanceForm::Trigger(modifier, strength (default 1), no target).
NV_H(0x1191, ApplyImageSpaceModifier) { NvFxApplyImod(G, C.ArgForm(Call, 0), FltArg(C, Call, 1, 1.f)); return Partial(G, Call, TEXT("partial: tint, fade, saturation, contrast, brightness are drawn; blur, double vision, radial blur, depth of field, motion blur and the HDR / bloom rows are computed only")); }
// @fnv 0x005b7760
// Cmd_RemoveImageSpaceModifier_Execute 0x005b7760: ImageSpaceModifierInstanceForm::Stop(modifier): every running instance of it goes, the outro sound plays once.
NV_H(0x1192, RemoveImageSpaceModifier) { NvFxRemoveImod(G, C.ArgForm(Call, 0)); return true; }
// @fnv 0x005de4a0
// port: 0x005de4a0 Script_IsImageSpaceActiveFunction full: 1 when one of the running modifier instances has this IMAD as its base (the decompile
// names the list items IdleAnimation; the scale arg is read and not used). The console line is left out.
NV_H(0x1232, IsImageSpaceActive) { Result = NvFxImodActive(G, C.ArgForm(Call, 0)) ? 1.0 : 0.0; return true; }
// @fnv 0x005cf860
// Cmd_SwapTextureOnRef_Execute 0x005cf860: (reference, node name, texture name): both names must be given; the node is looked up by name in the reference's 3D and its base texture
// (shader texture slot 0, or a no-lighting shape's base texture) becomes "Textures\<texture name>.dds".
NV_H(0x1269, SwapTextureOnRef)
{
    const int64 R = C.ArgForm(Call, 0); const FString Node = SArg(Call, 1), Tex = SArg(Call, 2);
    if (!R || Node.IsEmpty() || Tex.IsEmpty()) return true;
    if (!G.Fx) G.Fx = MakeShared<FNvFxState>();
    G.Fx->RefTextures.FindOrAdd(R).Add(Node, FString::Printf(TEXT("Textures\\%s.dds"), *Tex)); ++G.Fx->Serial;
    return Partial(G, Call, TEXT("partial: the swap is kept per reference and node; the drawn mesh is not re-textured (its sections do not keep the node names)"));
}
// @fnv 0x005cf680
NV_PARTIAL(0x1248, SetSecuritronExpression, "partial: no renderer yet")
// @fnv 0x005d87a0
NV_PARTIAL(0x1240, TriggerScreenSplatter, "partial: the custom screen splatter (ScreenCustomSplatter_Activate 0x004de8e0: count, duration, sizes) is not ported; the blood one (TriggerScreenBlood) is")
// @fnv 0x005d8830
NV_PARTIAL(0x1243, SetScreenSplatterFade, "partial: the custom screen splatter is not ported (its fade start setting has nothing to act on)")
// @fnv 0x005d8920
NV_PARTIAL(0x1241, ClearScreenSplatter, "partial: the custom screen splatter is not ported (ScreenCustomSplatter::Clear 0x004defb0)")
// @fnv 0x005db110
NV_PARTIAL(0x11FB, SetRumble, "partial: no controller rumble")
// @fnv 0x005b77c0
NV_PARTIAL(0x1196, SetCellImageSpace, "partial: the cell's base image space (IMGS) is not fed to the screen yet; image-space modifiers are")
// @fnv 0x005bd300
NV_PARTIAL(0x11C0, EnableNavMesh, "partial: no path finding yet")
// @fnv 0x005bd240
NV_PARTIAL(0x11BF, DisableNavMesh, "partial: no path finding yet")
// @fnv 0x005b6cd0
NV_PARTIAL(0x1189, PurgeCellBuffers, "partial: no cell streaming hook")
// @fnv 0x005dfba0
NV_PARTIAL(0x1270, EnableLoadingMenu, "partial: no loading menu yet")
// @fnv 0x005dff70
NV_PARTIAL(0x1277, AlwaysShowActorSubtitles, "partial: no subtitles yet")
// @fnv 0x005cde40
NV_PARTIAL(0x10BD, SetPCSleepHours, "partial: no sleep yet")
// @fnv 0x005cd5b0
NV_PARTIAL(0x10AE, WakeUpPC, "partial: no sleep yet")
// @fnv 0x005dc6a0
NV_PARTIAL(0x1229, SetPCCanUsePowerArmor, "partial: no power armor yet")
// @fnv 0x005dc580
NV_PARTIAL(0x1224, PipBoyRadioOff, "partial: no radio yet")
// @fnv 0x005d7fb0
NV_PARTIAL(0x11A7, PipboyRadio, "partial: no radio yet")
// @fnv 0x005d8100
NV_PARTIAL(0x11C4, SetNPCRadio, "partial: no radio yet")
// @fnv 0x005d8280
NV_PARTIAL(0x122C, ForceRadioStationUpdate, "partial: no radio yet")
// @fnv 0x005db490
NV_PARTIAL(0x1201, ResetPipboyManager, "partial: no Pip-Boy yet")
// @fnv 0x005dc4e0
NV_PARTIAL(0x1223, ForceTerminalBack, "partial: no terminal UI yet")
// @fnv 0x005d9430
NV_PARTIAL(0x11C8, OpenTeammateContainer, "partial: no container menu yet")
// @fnv 0x005c5560
NV_PARTIAL(0x115E, Autosave, "partial: no saves yet")
// @fnv 0x005e0160
NV_PARTIAL(0x127B, SystemSave, "partial: no saves yet")
// @fnv 0x005c5590
NV_PARTIAL(0x1217, ForceSave, "partial: no saves yet")
// @fnv 0x005d8b60
NV_PARTIAL(0x11B5, ExitGame, "partial: not performed")
// TrapUpdate: the executor 0x005d4a40 is the shared default (Cmd_Default_Execute) and returns true without doing anything.
// @fnv 0x005d4a40
NV_H(0x110C, TrapUpdate) { (void)G; (void)C; (void)Call; (void)Result; return true; }
// menus: the request is recorded in the partial list, the menu itself is the HUD's
// src: tesscriptfunctions.cpp Cmd_GetPlayerName_Execute 0x005da540 queues a name keyboard (type 9), not a returned string.
NV_H(0x11E1, GetPlayerName) { G.PendingMenuRequest = 9; return true; }
// src: tesscriptfunctions.cpp Cmd_ShowNameMenu_Execute 0x005cee70 delegates to GetPlayerName when the player exists.
NV_H(0x10DC, ShowNameMenu) { G.PendingMenuRequest = 9; return true; }
// @fnv 0x005ceeb0
NV_PARTIAL(0x1173, ShowBarterMenu, "partial: no menu yet")
// @fnv 0x005d5200
NV_PARTIAL(0x117A, ShowRepairMenu, "partial: no menu yet")
// @fnv 0x005deb10
NV_PARTIAL(0x1250, ShowRecipeMenu, "partial: no menu yet")
// @fnv 0x005cf250
NV_PARTIAL(0x125A, ShowCaravanMenu, "partial: no menu yet")
// @fnv 0x005cf0f0
NV_PARTIAL(0x1254, ShowBlackJackMenuParams, "partial: no menu yet")
// @fnv 0x005cf1a0
NV_PARTIAL(0x1256, ShowRouletteMenuParams, "partial: no menu yet")
// @fnv 0x005cf040
NV_PARTIAL(0x1252, ShowSlotMachineMenuParams, "partial: no menu yet")
// The character screens: rules and screens in NvCharGen.cpp.
// src: 0x005cf5e0: with an argument CreateLoveTesterMenu(argument), without one the thunk 0x007915e0 passes 0x23
NV_H(0x1245, ShowLoveTesterMenuParams) { NvChar::OpenLoveTester(G, HasArg(Call, 0) ? IArg(C, Call, 0) : 0x23); return Partial(G, Call, TEXT("partial: the rules run on the attribute list screen; the 3D machine is not drawn")); }
// src: Cmd_ShowRaceMenu_Execute 0x005cedf0: Interface_CreateRaceSexMenu(1) (0 only with the thread flag tls_0268, which no script sets)
NV_H(0x10DA, ShowRaceMenu) { (void)C; NvChar::OpenRace(G, 1); return Partial(G, Call, TEXT("partial: the Reflectron opens and closes; race, sex, face and hair cannot be changed yet")); }
// src: Cmd_ShowBarberMenu_Execute 0x005cee30: Interface_CreateRaceSexMenu(2)
NV_H(0x11F1, ShowBarberMenu) { (void)C; NvChar::OpenRace(G, 2); return Partial(G, Call, TEXT("partial: the menu opens and closes; hair cannot be changed yet")); }
// src: Cmd_ShowPlasticSurgeonMenu_Execute 0x005cee50: Interface_CreateRaceSexMenu(3)
NV_H(0x11F2, ShowPlasticSurgeonMenu) { (void)C; NvChar::OpenRace(G, 3); return Partial(G, Call, TEXT("partial: the menu opens and closes; the face cannot be changed yet")); }
// src: Cmd_ShowTraitMenu_Execute 0x005cf660: TraitMenu_Create()
NV_H(0x1268, ShowTraitMenu) { (void)C; (void)Call; (void)Result; NvChar::OpenTraits(G); return true; }
// @fnv 0x005e0090
NV_PARTIAL(0x1279, ShowSleepWaitMenu, "partial: no menu yet")
// @fnv 0x005da630
NV_PARTIAL(0x11E3, ShowTutorialMenu, "partial: no menu yet")
// @fnv 0x005c65a0
NV_PARTIAL(0x11E7, SexChange, "partial: no character model change yet")
// @fnv 0x005da690
NV_PARTIAL(0x11E4, AgeRace, "partial: no character model change yet")
// @fnv 0x005d1920
NV_PARTIAL(0x111C, SetActorFullName, "partial: names are not overridden yet")

// =====================================================================================================================
// Commands that are also condition functions: answered through NvGameAnswer
// =====================================================================================================================
static bool CondAdapter(FCtx& C, const FCall& Call, double& Result)
{
    const FCommand* Cmd = Call.Cmd; UNvGame* G = NvGameFor(C.World);
    Result = 0.0;
    if (!Cmd) return true;
    if (!G) { C.Run.NotImpl(Cmd->Name); return true; }
    auto Val = [&](int32 I) -> int64
    {
        if (!Call.Args.IsValidIndex(I)) return 0;
        const FArg& X = Call.Args[I];
        if (X.Kind == FArg::KRef) return C.ResolveRef(X.Ref);
        double V = 0; C.ArgNumber(Call, I, V, 0); return int64(V);
    };
    const int64 Who = C.CallRef ? C.CallRef : C.Self;
    if (NvGameAnswer(*G, Cmd->Name, Who, Val(0), Val(1), Result)) return true;
    // The game's executor calls the condition function itself (e.g. Cmd_GetHeadingAngle_Execute 0x005cb050 -> 0x005a0410): the record-side
    // handlers answer the rest. Condition function index = opcode - 0x1000.
    const int32 Index = int32(Cmd->Opcode) - 0x1000;
    if (Index >= 0 && NvCondHandlerImplemented(Index))
    {
        FNvCondition K; K.Function = Index; K.Op = ENvCmp::NotEqual;
        K.Param1Id = Val(0); K.Param1Raw = uint32(K.Param1Id); K.Param2Id = Val(1); K.Param2Raw = uint32(K.Param2Id);
        FNvCondContext Ctx = NvLiveCondContext(*G, Who, 0); double V = 0;
        if (NvEvaluateCondition(K, Ctx, &V) != ENvTri::Unknown) { Result = V; return true; }
    }
    C.Run.NotImpl(Cmd->Name + TEXT(" (no live answer)")); Result = 0.0;
    return true;
}

void NvRegisterCondAdapters()
{
    static bool bDone = false;
    if (bDone) return;
    bDone = true;
    for (const FCommand& Cmd : AllCommands())
        if (Cmd.bCondition && Cmd.bHasExecute && (NvGameCanAnswer(Cmd.Name) || (Cmd.Opcode >= 0x1000 && NvCondHandlerImplemented(int32(Cmd.Opcode) - 0x1000))) && !HasHandler(Cmd.Opcode)) Handlers().Add(Cmd.Opcode, &CondAdapter);
}

// IsPlayerInRegion is a script command only (the condition function is PlayerInRegion); same answer
// Script_IsPlayerInRegion 0x005cf490: 1 when the region is one of PlayerCharacter_GetAllOccupiedRegions (the regions the player stands in).
// @fnv 0x005cf490
NV_H(0x1260, IsPlayerInRegion)
{
    Result = 0.0;
    if (!NvGameAnswer(G, TEXT("PlayerInRegion"), 0, C.ArgForm(Call, 0), 0, Result)) { Result = 0.0; C.Run.NotImpl(Call.Cmd->Name + TEXT(" (no live answer)")); }
    return true;
}
// Cmd_TriggerScreenBlood_Execute 0x005d8730: ScreenSplatter_Activate(count, 0): up to iBloodSplatterMaxCount quads live for fBloodSplatterDuration.
NV_H(0x1205, TriggerScreenBlood) { NvFxScreenBlood(G, IArg(C, Call, 0), 0.f); return Partial(G, Call, TEXT("partial: the splatter quads are made, timed and faded; they are not drawn (the blood pixel shader is not in the shader dump)")); }
// SetImageSpaceModifiersEnable: the flag Main_OnIdle_UpdateImageSpace 0x0086fd90 tests (TESImageSpaceModifier_GetEnable) before a running modifier is applied.
NV_H(0x19F, SetImageSpaceModifiersEnable) { if (!G.Fx) G.Fx = MakeShared<FNvFxState>(); G.Fx->bImodsEnabled = IArg(C, Call, 0) != 0; return true; }
