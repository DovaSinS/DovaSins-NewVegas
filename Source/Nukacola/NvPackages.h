#pragma once
#include "CoreMinimal.h"
class UNvGame;
struct FNvRefState;
struct FKfSeq;
class ANvPlayer;
bool NvStartIdle(UNvGame& Game, int64 Actor, int64 Idle);
int64 NvFindIdleForObject(UNvGame& Game, int64 Actor, int64 Target);   // the idle tree's pick (IdleAnimationManager::FindIdleFormForObject 0x00600950); 0 = none
void NvEvaluateActorPackage(UNvGame& Game, int64 Actor, bool bInitializeLocation = false);
void NvSetScriptPackage(UNvGame& Game, int64 Actor, int64 Package);
// EvaluatePackage / ResetAI: Actor_EvaluatePackage(immediate 0, reset) 0x008a6ce0 buffers the evaluation; the actor's next package update runs it.
void NvBufferEvaluatePackage(UNvGame& Game, int64 Actor, bool bReset);
// AddScriptPackage 0x005cc4f0 / RemoveScriptPackage 0x005cc7c0.
void NvAddScriptPackage(UNvGame& Game, int64 Actor, int64 Package);
void NvRemoveScriptPackage(UNvGame& Game, int64 Actor);
void NvTickPackages(UNvGame& Game, float Dt, bool bAnimOnly = false);   // bAnimOnly: a talk is open (menu mode): only the animation side runs
// Dialogue packages (NvPackages.cpp): an NPC activates the player (TESNPC::Activate 0x00607990, NPC activator) -> the talk menu; Actor_EndDialogue 0x008b1070;
// Actor_EndInterruptPackage 0x00881680; the process's step counter (HighProcess vtable +0x288 = 0x0091ecf0); the forced re-check (vtable +0x24 = 0x008da670).
bool NvActorActivatesPlayer(UNvGame& Game, int64 Player, int64 Actor);
void NvEndDialogue(UNvGame& Game, int64 Actor);
void NvEndInterruptPackage(UNvGame& Game, int64 Actor, bool bNotRunOnceDialogue);
void NvAdvancePackage(UNvGame& Game, int64 Actor, int32 Steps);
void NvRecheckPackage(UNvGame& Game, int64 Actor, bool bForce);
bool NvHasTalkPackageWithPlayer(UNvGame& Game, int64 Actor);
// Head-track targets (HighProcess +0x3f8): slot 0 default, 1 actor, 2 script, 3 combat, 4 dialogue, 5 procedure. Clear with restore = it becomes the default target.
void NvSetHeadTrack(UNvGame& Game, int64 Actor, int32 Slot, int64 Target);
void NvClearHeadTrack(UNvGame& Game, int64 Actor, int32 Slot, bool bRestore);
int64 NvHeadTrackTarget(const FNvRefState& State);
float NvIdleKeyTime(const FNvRefState& State);
bool NvIdleFinished(const FNvRefState& State);
bool NvCurrentAIProcedure(UNvGame& Game, int64 Who, double& Out);   // the GetCurrentAIProcedure condition (0x005a1210)
int32 NvGetSitting(const FNvRefState& State);
bool NvApplyPackageCamera(ANvPlayer& Player);
// Furniture for any actor, the player too: sit on the closest free marker / stand up. Activating a furniture reference calls NvUseFurniture (UNvGame::Activate).
bool NvUseFurniture(UNvGame& Game, int64 Actor, int64 Furniture);
void NvLeaveFurniture(UNvGame& Game, int64 Actor);
// Sit state 5 (want to stand): the exit idle from the idle tree plays (its root travel moves the actor off the seat), then the quick exit (0x0088d640). No exit idle = the quick exit at once.
void NvBeginStandUp(UNvGame& Game, int64 Actor);
// The package's procedure list (the game's steps for that package type): the index of the list (-1 = the game itself has none, -2 = the rule that picks it is not built here) and the step codes.
int32 NvPackageProcedures(UNvGame& Game, int64 Package, TArray<int32>& OutSteps);
// One frame of walking an actor toward a place on its navmesh route (the travel step's own walk). True = there.
bool NvWalkTo(UNvGame& Game, int64 Actor, const FVector& Goal, int64 Cell, int64 World, double Arrive, bool bRun, float Dt);
