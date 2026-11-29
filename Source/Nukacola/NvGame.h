#pragma once
#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Tickable.h"
#include "NvScript.h"
#include "NvConditions.h"
#include "NvGame.generated.h"

class UNvGameReader;
class UTexture2D;
class AActor;
class FNvRules;
struct FKf;
struct FNvFxState;

// The live New Vegas game: ONE state that the ported game logic (scripts, conditions, quests, AI) changes and
// the UE5 side (world, actors, player, HUD, sound) shows. Logic never touches UE actors; it changes this state
// and broadcasts. Positions are native game units, rotations radians (the game's own values).

constexpr double NvUnitCm = 1.42875;    // 1 game unit in cm. Game source: ImpactMixer_PlayCollisionSound 0x00837550 (units * 0.0142875 = metres); 6.9991255 units = 0.1 m
// The player's reference. FalloutNV.esm holds no record with form id 0x14 (checked: every record of the file was walked), so
// the engine makes it; the player reference id is documented as 0x14 (GECK wiki "PlayerRef").
// src: doc https://geckwiki.com/index.php/PlayerRef (not confirmed in the game code: the decompile never names the id; the wiki page itself was not reachable from this tool, HTTP 403)
constexpr int64 NvPlayerRef = 0x14;
// The player's NPC_ record. src: tesdatahandler.cpp TESDataHandler (default form creation): GetFormByID(7) -> TESNPC SetRefID(7) editor id "Player"
constexpr int64 NvPlayerBase = 0x7;
extern bool GNvMenuStackQuery;   // DAT_011cab24: set by UpdatePipboyWaiver 0x0070ee80 state 2 around the waiver idle pick; MenuMode then tests the menu stack (GetMenuModeValue 0x0059c380)
// UNvGame::DisabledControls keeps bit n = DisablePlayerControls argument n; the player's own byte (+0x680) uses the game's bits:
// movement 1, Pip-Boy 4, fighting 8, POV 0x10, looking 2, rollover 0x20, sneaking 0x40 (Cmd_DisablePlayerControls_Execute 0x005cae30)
inline int32 NvNativeControlFlags(int32 ArgBits)
{
    static const int32 Native[7] = { 1, 4, 8, 0x10, 2, 0x20, 0x40 };
    int32 N = 0; for (int32 I = 0; I < 7; ++I) if (ArgBits & (1 << I)) N |= Native[I];
    return N;
}

// Game position/rotation/scale -> UE transform. Implemented in NvGame.cpp from GameFiles.h ToUE (proven there).
FTransform NvToUE(const FVector& GamePos, const FVector& RotRadians, float Scale = 1.f);
FVector NvPosToUE(const FVector& GamePos);
FVector NvPosFromUE(const FVector& UePos);

// A game texture (DDS from loose files or BSA) as a UE texture; cached; null when missing. Implemented in NvWorldBuild.cpp.
// bRaw: the bytes as they are (no sRGB, no normal-map unpack), e.g. a normal map whose alpha is a mask (the game face light, MakeParent).
UTexture2D* NvLoadTexture(UNvGameReader& Reader, const FString& RelativePath, bool bRaw = false);

enum class ENvRefChange : uint8 { Enabled, Moved, Items, Equipped, Value, Dead, Lock, Open, Destroyed, Deleted, Faction, Package, Anim, Look };   // Look: the player's race / sex / hair / eyes / face changed (the Reflectron): redraw the body

// A talk package: the run-time DialoguePackage (package type 28) that Actor_InitiateDialogueFromPackage 0x008b19c0 builds from a dialogue package (type 15).
// src: the DialoguePackage constructor 0x009edd80 (exe bytes): +0xb0 the actor that started it (speaker), +0xb4 the one it talks to (target), +0xc2 a byte (0x008e9600 sets it,
//      0x008e9620 reads it); the rest is copied from the dialogue package (0x008b19c0): its general flags, location, topic, target.
struct FNvTalk { int64 From = 0, Speaker = 0, Target = 0, Topic = 0; bool bC2 = false; };
// A running Patrol package (PatrolActorPackageData, patrolpackage.cpp): the chain of patrol points (linked references) and where the actor is on it.
struct FNvPatrol { TArray<int64> Refs; int32 Index = 0, LoopStart = 0, State = 0 /*0 start, 1 walking to the point, 2 at the point*/; bool bForward = true, bLoops = false; float Elapsed = 0.f; };

// A running Sandbox package (SandBoxActorPackageData, sandboxpackage.cpp): what the actor picked to do round its place, and for how long. Fields and start values:
// its constructor 0x009f3900 and LoadGame 0x009f5ca0 (exe bytes; the +0x.. offsets). Time stamps are seconds of UNvGame::AiSeconds (the game: real milliseconds).
struct FNvSandboxChoice { int64 Target = 0; int32 Procedure = 0, Weight = 1, Score = 0; };   // SandBoxChoiceListItem +0 / +4 / +8 / +0xc (constructor 0x009f3800)
struct FNvSandbox
{
    int32 State = 0;                         // +0x04: 0 start, 1 walk in / stand up, 2 wait for the activity to begin, 3 doing it
    int32 Procedure = -1;                    // +0x08: 0 sit, 1 sleep, 2 eat, 3 wander, 4 idle marker, 5 talk; -1 none
    float ProcedureTime = 0.f;               // +0x0c: how long the picked thing lasts (compared with GetHourDifference 0x009f41f0)
    int64 Location = 0;                      // +0x10: the place reference (package location reference / linked reference), 0 = the package location itself
    float LastPickHour = 0.f;                // +0x14: the game hour of the last pick
    float ScheduleHours = 0.f;               // +0x18: the package schedule's duration, 24 when it has none; 0 = no pick made yet
    double LocationUntil = -1.0;             // +0x1c: after this the place moves on to its linked reference; -1 = no timer (0xFFFFFFFF)
    TArray<FNvSandboxChoice> Choices;        // +0x20: what the last scan found
    double NextScan = 0.0;                   // +0x30
    bool bNeedsUpdate = true, bHasFood = false, bHasChair = false, bHasBed = false;   // +0x34 .. +0x37
    int64 Target = 0;                        // +0x3c: the picked reference
    uint8 Marker = 127;                      // +0x40: its marker index held for this actor
    int64 LastTarget = 0;                    // +0x44: not picked again until LastTargetUntil (+0x48)
    double LastTargetUntil = 0.0;
    int32 ActivityDay = 0;                   // +0x4c: the day the daily activity starts on
    float ActivityStart = 0.f, ActivityDuration = 0.f;   // +0x50 / +0x54: its start hour and length in hours
    int32 Activity = -1;                     // +0x58: 0 sleep, 1 breakfast, 2 lunch, 3 dinner; -1 none
    uint8 Weights[6] = { 128, 128, 128, 128, 128, 128 };   // +0x5c: one per procedure; each pick adds 1 to all and sets the picked one to 1
    int64 IdleForm = 0;                      // the process' current idle form (HighProcess m_pCurrentIdleForm) as the sandbox steps read it; cleared before each pick (ResetCurrentPackage 0x008da8b0)
};

// A running Guard package (GuardActorPackageData, guardpackage.cpp; fields by its SaveGame 0x009f2850): +4 the state (0 start, 1 at the post, 2 an intruder is warned),
// +8 the intruder, +0xc the warnings given, +0x10 the warning clock.
struct FNvGuard { int32 State = 0; int64 Intruder = 0; int32 Warnings = 0; float Timer = 0.f; };

// One placed reference while the game runs (the game's TESObjectREFR + its extra data), loaded from its record on first use.
struct FNvRefState
{
    int64 Id = 0, Base = 0, Cell = 0, World = 0;
    FString BaseSig;                         // signature of the base form (NPC_, CREA, DOOR, CONT, STAT, ...)
    FVector Pos = FVector::ZeroVector;       // game units
    FVector Rot = FVector::ZeroVector;       // radians
    float Scale = 1.f;
    bool bLoaded = false;                    // false = no such record
    bool bPersistent = false, bDisabled = false, bDestroyed = false, bDeleted = false;
    bool bDead = false, bUnconscious = false, bEssential = false;
    bool bLocked = false; int32 LockLevel = 0; int64 Key = 0;
    bool bHasLock = false;                   // the reference has lock data (XLOC, or made by Lock)
    uint8 LockFlags = 0;                     // XLOC flag byte: bit 0 locked (LockExtraData::IsLocked 0x005021a0), bit 2 (0x4) leveled lock (LockExtraData::GetLevel 0x00430a10)
    uint32 LockDifficulty = 0;               // the lock data's difficulty field (the first 4 of the 8 XLOC bytes after the flags)
    bool bOpen = false;                      // doors, containers
    int64 EnableParent = 0; bool bEnableOpposite = false;
    int64 LinkedRef = 0, Owner = 0;
    int64 TeleportRef = 0;                   // XTEL door target
    FVector TeleportPos = FVector::ZeroVector, TeleportRot = FVector::ZeroVector;
    TMap<int64, int32> Items;                // base item -> count (filled from the base's CNTO on first use)
    TSet<int64> Equipped;
    bool bDefaultWorn = false;               // TESNPC::InitDefaultWorn 0x006047c0 has run: the best armour was put on once (ANvActor::Build); later items are not
    TMap<int32, float> ValueBase;           // actor value index -> base (from the record / rules)
    TMap<int32, float> ValueMod;             // actor value index -> script/effect modifier
    TMap<int32, float> ValueDamage;          // actor value index -> damage taken (health, limbs)
    TMap<int64, int32> Factions;             // faction -> rank; -1 = removed at run time
    TArray<int64> ScriptPackages;            // AddScriptPackage stack (top = last)
    int64 CurrentPackage = 0, CurrentIdle = 0, FurnitureRef = 0, FurnitureBaseIdle = 0;
    int32 FurnitureMarker = -1, FurnitureNumber = 0, SitSleepState = 0;
    int32 IdleSerial = 0, IdleLoops = 0, PackageIdleIndex = -1;
    float IdleElapsed = 0, PackageRecheck = 0;
    bool bPackageInitialized = false, bIdleDoneOnce = false;
    int64 DoneIdle = 0;   // a finished special idle that still holds the game's second slot (HasIdleForm 0x00498d30: done or not) while the seated idle shows again; not saved
    bool bEvaluatePending = false, bEvaluateReset = false;   // Actor +0x145 / +0x146: Actor_EvaluatePackage 0x008a6ce0 (immediate 0) leaves the work to the actor's next update (Actor_Process 0x00886360)
    float TurnGoal = 0, TurnAnimTime = 0;    // DetailedActorPathHandler +0x68 (goal heading) / +0x94 (fActorTurnAnimMinTime left): TurnTowardGoalAngle 0x009e7610, UpdateRotation 0x009e7d70
    bool bTurning = false, bTurnPositive = false;   // +0xdc (a turn in place runs) / +0xdd (it turns toward + heading)
    int32 PackageRecheckHour = 0;            // HighProcess m_iValueB4: the whole game hour of the last package re-check (HighProcess::CanProcessActor 0x008da670); PackageRecheck = its 20 s timer
    TSharedPtr<const FKf> IdleClip;
    int64 CombatTarget = 0;
    bool bTalkedToPC = false;
    TWeakObjectPtr<AActor> Actor;            // the UE side, when this reference is drawn
    float Value(int32 Av) const { return ValueBase.FindRef(Av) + ValueMod.FindRef(Av) - ValueDamage.FindRef(Av); }

    // ---- game state ----
    int64 ActionRef = 0;                     // GetActionRef: who activated / killed / hit this reference in the running event
    int64 Killer = 0;                        // Actor +0xc0: set by the kill (Cmd_KillActor_Execute 0x005be2a0), read by Cmd_IsKiller_Eval 0x005a3f00
    int32 Level = 1;                         // actor level (record level, or player level x multiplier)
    bool bInCombat = false, bGhost = false, bRestrained = false, bAlerted = false, bTeammate = false, bSneaking = false;
    int32 CombatGroup = 0;                   // the actor's combat controller: the id of its combat group (FNvCombatGroup); 0 = no controller
    bool bForceStopCombat = false;           // CombatController +0x125 (CombatController_ForceStopCombat 0x005c1ae0): combat ends at the actor's next combat update
    TMap<int64, uint8> RunOnce;              // the run-once package list (ExtraDataList extra 0x1b): once-per-day packages done today -> the day of the month they were done on
    TOptional<FNvPatrol> Patrol;             // set while the current package is a Patrol that has started (NvPackages.cpp PatrolStep)
    TOptional<FNvSandbox> Sandbox;           // set while the current package is a Sandbox that has started (NvPackages.cpp SandboxStep)
    TOptional<FNvGuard> Guard;               // set while the current package is a Guard that has started (NvPackages.cpp GuardStep)
    // the sleep step's furniture search (NvPackages.cpp SleepStep); not saved: found again after a load
    TArray<int64> Escorted;                  // EscortActorPackageData m_kActorList: the actors an Escort package's SelectTarget registered (0x009f0a20); not saved: picked again after a load
    TArray<int64> BedChairs;                 // MiddleHighProcess m_kSecondaryReferenceList: the beds (or chairs) MiddleHighProcess_FindBedChairs 0x00922670 found
    int64 WantFurniture = 0;                 // the process' furniture reference (+0x140) while the actor still walks to it (FurnitureRef is set when it gets in)
    // a walk the process asked its mover for (Actor PathToLocation 0x008b3880 / Actor_SetPathfindingGoal 0x008b3690; NvPackages.cpp AskWalk / MoverFrame); not saved: asked again after a load
    bool bPathAsk = false, bPathRun = false; FVector PathGoal = FVector::ZeroVector; int64 PathCell = 0, PathWorld = 0; float PathRadius = 0.f;
    // the eat step (NvPackages.cpp EatStep, 0x008e3140); saved from version 5
    int64 EatItem = 0;                       // MiddleHighProcess +0x34 (m_pCurrentWeapon): the food the eat step holds; 0 on a new package (0x00915400)
    bool bAnimDone = false;                  // LowProcess flag 0x02 (SetAnimationComplete 0x008d7de0, process vtable +0x118 / IsMovementComplete 0x008d7e40): the step's thing is done (eaten or equipped; in the wanted furniture state; asleep)
    // the acquire step (NvPackages.cpp AcquireStep, 0x008ebc60); not saved: searched again after a load
    struct FAcquire { int64 Form = 0, Ref = 0; int32 Count = 0, Value = 0x7fffffff, State = -1; bool bInventory = false, bTake = false, bSteal = false; };   // FUN_0090e600 record: +0 form, +4 ref, +8 inventory, +0xc count, +0x10 value, +0x18 state
    TArray<FAcquire> AcquireList;            // HighProcess ReferenceListNode (+0x5c): the sorted things to take
    TOptional<FAcquire> Acquiring;           // HighProcess m_pDetectionData60 (+0x64): the one being taken now
    int32 AcquireLeft = 0;                   // HighProcess m_iValue58 (+0x58): TESPackage_GetInitialTargetCount at the search
    bool bActivateIdle = false;              // HighProcess m_bDialogueFlag: ProcessActivate has started its activate idle at the target
    float ExploreStart = 0.f;                // HighProcess +0x294 (m_fFirstDialogueValue): the game hour of the last activation (procedure 13 of a list-22 Find: fAIConversationExploreTime)
    float EatTimer = 0.f;                    // HighProcess m_fSecondProcessValue (GetRadiationRate 0x008d9010 / Set 0x008d9030): seconds till the next eat idle
    float WanderTimer = 0.f, WanderGiveUp = 0.f;   // HighProcess +0x2d0 (seconds till the next wander walk) / +0x2e0 (the 20 s clock of the wander step in an Eat / Sleep / Find package): vfn_84c 0x008ed420
    bool bDynamic = false;                   // made by PlaceAtMe (no record)
    FString LastAnim;                        // last PlayGroup / PlayIdle (animation names are strings)
    TMap<int64, int32> Perks, TeamPerks;     // perk -> rank; TeamPerks = the companion list (PlayerCharacter +0xad4: the 2nd argument of AddPerk / RemovePerk / HasPerk)
    TSet<int64> Spells;
    TMap<FString, float> Misc;               // rarely read script state (alpha, restrained flags, destruction stage, ...)
    // The reference's primitive (XPRM): type 1 box, 2 sphere, 3 flat box; half sizes (sphere: radius in X), game units; its collision layer (XTRI, -1 = none in the record).
    // src: TESObjectREFR_InitHavokForPrimitiveTrigger 0x0056d7e0 (activators: default layer 0x16), TESObjectREFR_InitHavokForCollisionObject 0x0056eab0 (the collision marker: default layer 3)
    uint8 PrimType = 0; int8 PrimLayer = -1; FVector PrimHalf = FVector::ZeroVector;
    // ---- package procedures (NvPackages.cpp): which step of the package's procedure list the actor is on, and its walk ----
    int32 PackageStep = 0, MoveMarker = -1;  // MoveMarker: the furniture marker index the actor is walking to (-1 = none)
    FVector MoveVel = FVector::ZeroVector;   // game units / s while a package walks the actor (zero = standing); the UE side plays the walk / run group from it
    FVector PackageStartPos = FVector::ZeroVector;   // where the actor stood when the package began (location type "near current location")
    bool bMoveRun = false, bPackageDone = false;
    bool bFadeMove = false;   // src: HighProcess_FadeOutAndMove 0x008fe9e0 (fade state 7), set by MoveToMarkerWithFade on an actor; the move itself is done at once here
    TSharedPtr<struct FNvWalk> Walk;         // the route being walked and where on it the actor is (NvNavmesh.h); null = not walking
    TOptional<FNvTalk> Talk;                 // set = the current package is this talk package (Actor_PutCreatedPackage 0x0087eac0 -> SetCurrentPackageAndTarget 0x008d08b0); CurrentPackage is 0 then
    int64 PackageTarget = 0;                 // LowProcess +0x40: the package's target reference (FindPackageTarget / MiddleHighProcess_SetTarget 0x0091ea40)
    FVector PackageTargetPos = FVector::ZeroVector;   // m_kPackageTargetPosition: where the target stood when it was taken (0x0091aca0) or last walked to (ProcessActivate 0x008e9640)
    // the saved package (ExtraDataList package extra): LowProcess::SavePackageToExtraData 0x009130f0 writes it, ExtraDataList SetPackageOverride (TESNPC::Activate 0x00607990) changes
    // its step, LowProcess::InitPackageFromExtraData 0x00913250 makes it current again and removes it. 0 = none.
    int64 SavedPackage = 0, SavedTarget = 0; int32 SavedStep = 0;
    // head tracking (NvPackages.cpp): HighProcess +0x3f8 targets / +0x410 flags, one per kind: 0 default, 1 actor, 2 script (Look), 3 combat, 4 dialogue, 5 procedure;
    // the highest set one is looked at (GetPrimaryTargetReference 0x009015f0).
    int64 HeadTrack[6] = {}; bool bHeadTrack[6] = {};
    float HeadTrackClock = 0;                          // vtable +0x264 / +0x268 (m_fReferencePriority): how long the default target is held
    float HeadTrackUpdate = 0, HeadTrackNewTarget = 0; // Actor_HandleHeadTracking 0x008a3100 actor timers: the next target pick / the hold on a new target
    // the ragdoll controller's look IK (bhkRagdollController): on (SetLookIKActive 0x00c75580), ease out (+0xb2, 0x008a3bf0), the reference whose head it looks at (SetLookAtTarget 0x008a3b70)
    bool bLookIK = false, bLookIKEaseOut = false; int64 LookIKTarget = 0;
};
// The player's look while it is being picked (the Reflectron writes it; NvBuildLook reads it for the player's base form instead of the NPC_ record).
// src: racesexmenu.cpp edits the player's own TESNPC (m_pkNPC: SetRace 0x0060b240, sex flag, SetHair 0x006031e0, SetEyes 0x00603200, hair colour, head parts, FaceGen offsets)
struct FNvPlayerLook
{
    bool bSet = false;                              // false = the NPC_ record's values are used
    int64 Race = 0, Hair = 0, Eyes = 0; bool bFemale = false; float HairLength = 0; FColor HairColor = FColor(0, 0, 0, 0);
    TArray<int64> HeadParts;                        // facial hair and the like (BGSHeadPart)
    TArray<uint8> Sym, Asym, Tex;                   // FaceGen offsets from the race's mean (the NPC_ record's FGGS / FGGA / FGTS layout: floats)
};
struct FNvTriggerFired { int64 Trigger = 0, Actor = 0; int32 Block = 0; };   // one trigger event that was raised (Block = NvScr::BlockOnTrigger / Enter / Leave)

struct FNvLeveledAdd { int32 Level = 1; int64 Item = 0; int32 Count = 1; };   // AddItemToLeveledList entry
// What the save list shows of a save (StartMenu InitSaveLoadTile 0x007d67b0): its number, the player, where, the play time; plus the plugin list it was made with.
struct FNvSaveHeader { int32 Number = 0; FString PlayerName, Location; double PlayMs = 0, GameDays = 0; int32 PlayerLevel = 1; TArray<FString> Plugins; };
bool NvReadSaveHeader(const FString& Path, FNvSaveHeader& Out);   // false = not one of our saves

DECLARE_MULTICAST_DELEGATE_TwoParams(FNvRefChanged, int64 /*RefId*/, ENvRefChange);
DECLARE_MULTICAST_DELEGATE_TwoParams(FNvQuestChanged, int64 /*QuestId*/, int32 /*Stage, -1 = objectives/running changed*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FNvMessage, const FString& /*Text*/, int64 /*MESG form or 0*/);
DECLARE_MULTICAST_DELEGATE_ThreeParams(FNvSay, int64 /*Speaker ref*/, int64 /*INFO*/, const FString& /*Voice file path or empty*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FNvSayStop, int64 /*Speaker ref*/);   // MobileObject_StopCurrentDialogue 0x00934250: the speaker's voice stops
DECLARE_MULTICAST_DELEGATE_TwoParams(FNvSound, int64 /*SOUN form*/, int64 /*At ref, 0 = 2D*/);

UCLASS()
class UNvGame : public UGameInstanceSubsystem, public FTickableGameObject
{
    GENERATED_BODY()
public:
    virtual void Initialize(FSubsystemCollectionBase& Collection) override;
    virtual void Deinitialize() override;
    virtual void Tick(float DeltaSeconds) override;                   // scripts, quests, game clock
    virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UNvGame, STATGROUP_Tickables); }
    virtual bool IsTickable() const override { return bStarted; }
    virtual UWorld* GetTickableGameObjectWorld() const override { return GetWorld(); } // UE plumbing: associate subsystem ticking with its game world's pause state

    UNvGameReader* Reader = nullptr;
    NvScr::FWorld Script;                    // globals, quest state, script instances (the script engine's world)
    bool bStarted = false;

    // New game: loads globals, starts the start-game-enabled quests, puts the player at the game's start. Headless-safe.
    bool StartNewGame(FString& Error);
    // Our own save file (NvGame.cpp "save / load"): the whole live state; LoadGame refills it (the caller reopens the level so the world is built again).
    bool SaveGame(const FString& Path, const FNvSaveHeader& Header, FString& Error);
    bool LoadGame(const FString& Path, FString& Error);
    double PlayMs = 0, PlayStampMs = 0;      // the player's total playing time (PlayerCharacter +0x790, ms) and its clock stamp (+0x78c)
    void UpdateTotalPlayingTime();           // PlayerCharacter_UpdateTotalPlayingTime 0x00851cd0
    void Advance(float DeltaSeconds);        // one frame of game logic (Tick calls this; checks call it directly)

    FNvRefState& Ref(int64 RefId);           // loads from the record on first use (bLoaded says if it exists)
    FNvRefState& Player() { return Ref(NvPlayerRef); }
    FNvRefState* FindLoaded(int64 RefId) { TSharedPtr<FNvRefState>* P = Refs.Find(RefId); return P ? P->Get() : nullptr; }
    void Changed(int64 RefId, ENvRefChange What) { OnRefChanged.Broadcast(RefId, What); }

    // The actions the game's own code performs on references. Each changes state, runs the script blocks the real
    // game runs (OnActivate, OnAdd, OnDeath, ...) and broadcasts.
    void SetEnabled(int64 RefId, bool bEnabled);
    void MoveTo(int64 RefId, int64 TargetRef, const FVector& Offset = FVector::ZeroVector);
    void SetPos(int64 RefId, int64 Cell, int64 World, const FVector& Pos, const FVector& Rot);
    void AddItem(int64 RefId, int64 Item, int32 Count);              // negative count removes
    int32 ItemCount(int64 RefId, int64 Item);                        // FLST = sum of the list
    bool Activate(int64 RefId, int64 ByRef, bool bUseDefault = false);   // doors, containers, pickups, scripts; bUseDefault = OBJECT_ACTION_USE_DEFAULT: skip the OnActivate block
    bool DefaultActivate(int64 RefId, int64 ByRef);                  // the base object's own action, no OnActivate block
    void Kill(int64 RefId, int64 Killer = 0);
    bool IsEnabled(int64 RefId);                                     // own flag + enable parent chain

    double GameHour = 12.0, GameDaysPassed = 1.0, TimeScale = 30.0;   // read from / written to the GLOB records' state. Defaults = the engine's own GameHour / GameDaysPassed / TimeScale globals (tesdatahandler.cpp default forms 0x38/0x39/0x3A: 12.0, 1.0, 30.0)
    float CalLastHour = 0.f; bool bCalLastSet = false, bCalResync = false;   // Calendar::Update state (DAT_011de7e4 / DAT_011de7e8 / the flag byte at +0x1C)
    int64 PlayerCell = 0, PlayerWorld = 0;

    FNvRefChanged OnRefChanged;
    FNvQuestChanged OnQuestChanged;
    FNvQuestChanged OnQuestNotice;            // second argument: 0 added, 1 completed, 2 failed (explicit script transitions)
    FNvMessage OnMessage;                    // ShowMessage / message boxes / corner text
    FNvSay OnSay;
    FNvSayStop OnSayStop;
    FNvSound OnSound;
    TArray<FString> NotImplemented;          // script commands / condition functions reached with no handler (unique names)

    // ================= loaded area =================
    // Which references are in the loaded area (the world code fills this). Their object scripts run GameMode each
    // frame; a reference that enters the set gets its OnLoad block once.
    void SetActiveRefs(const TSet<int64>& Active);
    const TSet<int64>& GetActiveRefs() const { return ActiveRefs; }

    // Enable / Disable / MarkForDelete are queued by scripts and applied at the end of the frame
    // (Script_RunDelayedScriptActionsOnReferences). Advance calls this; checks may call it directly.
    void FlushDelayed();
    void QueueEnable(int64 RefId);
    void QueueDisable(int64 RefId, bool bFade);
    void QueueDelete(int64 RefId);
    void CancelPending(int64 RefId) { PendingEnable.Remove(RefId); PendingDisable.Remove(RefId); PendingFadeDisable.Remove(RefId); PendingDelete.Remove(RefId); }   // Script_RemoveDelayedScriptActionReference @fnv 0x005aa5d0
    bool IsPendingEnable(int64 RefId) const { return PendingEnable.Contains(RefId); }
    bool IsPendingDisable(int64 RefId) const { return PendingDisable.Contains(RefId) || PendingFadeDisable.Contains(RefId); }
    bool IsPendingPlainDisable(int64 RefId) const { return PendingDisable.Contains(RefId); }   // Script_IsPendingDisabledReference 0x005aa630: list g_011cac98 only

    FNvRules& Rules();                       // GMST based game rules (built on first use)
    int32 PlayerLevel();                     // from the player's XP and the XP table
    int64 GlobalByName(const FString& EditorId);   // GLOB form by editor id (0 = none)
    int64 FormByEditorId(const FString& Signature, const FString& EditorId);

    // Quests: runs the stage's result scripts through the script engine, then broadcasts OnQuestChanged.
    bool SetQuestStage(int64 QuestId, int32 Stage);
    void NoteQuestChanges();                 // diffs quest state against the last broadcast (Advance does this)

    // Runs the object-script block of a reference (OnActivate, OnAdd, OnDeath, OnLoad ...). Returns true when the
    // script has that block at all (a script with an OnActivate block replaces default activation).
    bool RunBlock(int64 RefId, int32 Block, int64 FormArg = 0, bool bHasForm = false, int32 IntArg = 0, bool bHasInt = false, int64 ScriptOwnerOverride = 0);
    bool HasBlock(int64 RefId, int32 Block);
    // Result scripts: INFO begin/end, package events, terminal results. ScriptBytes come from NvScr::ProgramsFromRecord.
    bool RunResult(const TSharedPtr<NvScr::FProgram>& Prog, int64 OwnerForm, int64 SelfRef);

    // Dynamic references (PlaceAtMe). Returns the new reference id (0xFF000000 + n).
    int64 PlaceAtMe(int64 AtRef, int64 BaseForm, int32 Count = 1, const FVector& Offset = FVector::ZeroVector);
    void DeleteRef(int64 RefId);
    // Leveled list roll (TESLeveledList::PopulateContainerWithLeveledItems). Adds into Out.
    void RollLeveled(int64 ListId, int32 Level, int32 Count, TMap<int64, int32>& Out, int32 Depth = 0);

    // Actor values
    float Av(int64 RefId, int32 AvIndex);    // current value (base + modifiers - damage), clamped by the AV rules
    void SetAv(int64 RefId, int32 AvIndex, float Value);        // sets the base
    void DamageAv(int64 RefId, int32 AvIndex, float Amount, int64 By = 0);   // negative = restore; health <= 0 kills
    void Resurrect(int64 RefId);
    void SetFactionRank(int64 RefId, int64 Faction, int32 Rank);   // -1 removes
    int32 FactionRank(int64 RefId, int64 Faction);                  // -1 = not a member (record + run time)
    int32 FactionRelation(int64 FactionA, int64 FactionB);          // run-time SetEnemy/SetAlly over the FACT relations; 0 neutral 1 enemy 2 ally... see cpp
    float ArmorMovePenalty(int64 RefId);                            // the worn body armour's walk speed penalty (heavy / medium), 0 = none

    // Speech: Say / SayTo / dialogue results. Picks the first INFO of the topic whose conditions pass, broadcasts OnSay.
    int64 SayTopic(int64 SpeakerRef, int64 Topic, int64 TargetRef, bool bNotifyDone);
    bool IsSpeaking(int64 SpeakerRef) const { for (const TPair<int64, float>& P : SayDonePending) if (P.Key == SpeakerRef) return true; return false; }
    void SayDone(int64 SpeakerRef, int64 Topic, int64 Info = 0); // INFO end script, then the speaker's SayToDone block.
    void StopSay(int64 SpeakerRef);                                 // MobileObject_StopCurrentDialogue 0x00934250: the line playing ends now (SayDone)
    struct FQueuedSay { int64 Speaker = 0, Topic = 0, Target = 0; };
    TSet<int64> PackageFlag4000;             // packages given flag 0x4000 at run time: TESPackage::SetFlag4000 0x00674e00, called on the package form by AddScriptPackage 0x005cc4f0
    TArray<FQueuedSay> QueuedSays;          // SayTo 0x005c9100 hands an actor's line to its process; the main loop (0x0086e650) skips process updates in a menu: said when it closes (Advance)
    // SayToDone fires when the line's voice ends. The sound side calls SayDone itself, or sets NvVoiceSeconds (below) so the
    // game side can count the line down. With neither, the SayToDone block never fires (the game's own text-length timing is not in the decompile: see the unproven list).
    void ShowMessage(const FString& Text, int64 MessageForm = 0, const FString& Icon = FString());
    FString MessageIcon;                     // QueueUIMessage's icon path of the message being sent (no MESG form): the HUD reads it during OnMessage

    // Player-side state kept here so the HUD can read it
    TSet<int64> Notes;                       // NOTE forms the player has
    TSet<int64> KnownTopics;
    TMap<int64, float> ReputationFame, ReputationInfamy;    // REPU -> raw value (positive / negative side)
    TMap<int32, int32> PCMiscStats;
    TSet<int32> TagSkills;                   // actor value indices
    TMap<int64, int64> TalkingActivatorActor;   // TACT base form -> its temp ref actor (BGSTalkingActivator_SetTempRef, Cmd_SetTalkingActivatorActor_Execute 0x005d4cc0)
    TMap<int64, uint8> MapMarkerFlags;   // MapMarkerData cFlags changed at run time (SetVisible 0x0044de40 bit 1, SetTravelLocation 0x0044de80 bit 2)
    bool MarkerFlags(int64 Ref, uint8& Out);   // false = no map marker data (TESObjectREFR_GetMapMarkerData 0x00569060); else run-time flags or the REFR's FNAM
    TMap<int64, TArray<int64>> FormListAdds; // AddFormToFormList at run time
    TMap<int64, TArray<FNvLeveledAdd>> LeveledAdds; // AddItemToLeveledList at run time
    TMap<int64, int32> DeadCounts;           // base actor -> number killed (GetDeadCount)
    int32 DisabledControls = 0;              // bit set by DisablePlayerControls
    int32 MenuModeCode = 0;                  // 0 = none; the new game starts in the intro / character menu
    bool bInChargen = false, bHardcore = false;
    bool bDisableAllGore = false;   // ini [General] bDisableAllGore (units.json g_011df7f8; default off), read in Bind from Fallout_default.ini
    FString PlayerName;
    // the tutorial manager (InterfaceManager +.. TutorialManager, 41 entries: tutorialmanager in interfacemanager.cpp): per message its show delay (ms), the menu (id - 1001,
    //   0 = any), pending (ShowMessage) and seen (shown once); the current one, its due time, the session clock (ms), and the MESG the UE side opens (0 = none).
    struct FNvTutorial { int32 DelayMs = 0, Menu = 0; bool bPending = false, bSeen = false; };
    FNvTutorial Tutorials[41]; int32 TutorialCurrent = 41; double TutorialDue = 0, SessionMs = 0; int64 TutorialToOpen = 0;
    int32 PendingMenuRequest = 0;            // src: Cmd_GetPlayerName 0x005da540 queues menu type 9, not a MenuMode ID
    bool bUiBlocking = false;                // UE input plumbing, not an inferred Fallout menu ID
    int64 LastDialogueSpeaker = 0;
    FString Calendar;                        // GameYear/Month/Day as text for the HUD
    TMap<int64, int32> FactionRelOverride;   // SetEnemy / SetAlly at run time: key = NextFactionKey(a, b)
    int32 ButtonPressed = -1;                // GetButtonPressed: the HUD sets it when a message box button is chosen
    int64 ButtonOwner = 0;                   // DAT_011cac64: who showed the box (its reference, or its script for a temporary / no reference); only it reads the button
    TMap<int64, bool> EssentialOverride;     // SetEssential on a base actor: base -> flag
    TMap<int64, int64> CellOwners;           // SetCellOwnership
    TMap<int64, int32> CellPublic;           // SetCellPublicFlag
    bool IsInteriorCell(int64 CellId);
    void ResetInventory(int64 RefId);        // rolls the base form inventory again (ResetInventory)
    TArray<FString> MessageLog;              // every message shown (capped at 300), for the check and the HUD history
    TArray<FString> AddonLines;              // ours, not the game: pre-order pack "items added" boxes, shown as the HUD's top-left add-on list, not a pausing MessageMenu
    FString FormSig(int64 FormId);           // record signature of a form (cached; empty = no such record)
    int64 NextFactionKey(int64 A, int64 B) const { return (A << 32) ^ (B & 0xFFFFFFFF); }

    // Script engine bookkeeping for the whole game (runs share one log)
    NvScr::FRun RunLog;
    TMap<FString, int32> NotImplementedCount;
    TMap<FString, int32> PartialCount;       // commands that did the state part only (e.g. "AddScriptPackage (partial: no AI yet)")
    void NotePartial(const FString& Name, const TCHAR* Why);

    TSharedPtr<FNvFxState> Fx;               // screen and reference effects (image-space modifiers, effect shaders, screen blood): NvEffects.h; made on first use
    FNvPlayerLook PlayerLook;                // the player's picked look (NvCharGen.cpp, the Reflectron)
    TSharedPtr<struct FNvCharScreen> CharScreen;   // the open character screen (message box, Reflectron, Vigor Tester, tag skills, traits): NvCharGen.h; made on first use
    TSharedPtr<struct FNvPipBoy> PipBoy;           // the Pip-Boy: open, last tab (NvPipBoy.cpp); made on first use
    TSharedPtr<struct FNvAudio> Audio;             // the game side of BSAudio: mute / pause masks, sound handles (NvSound.h); made on first use

    // Combat state (NvGame.cpp "combat state", namespace NvCombat): the combat manager's groups. A group = the actors fighting together (members) and who they fight (targets).
    struct FCombatGroup { int32 Id = 0; TArray<int64> Members, Targets; };
    TMap<int64, int64> PatrolRefUser;               // patrol point -> the actor that holds it (ExtraPatrolRefInUseData 0x004379a0)
    TMap<int64, uint32> MarkerReserved;             // reference -> its reserved marker bits (ExtraReservedMarkers, extra 0x82: TESObjectREFR_SetMarkerReserved 0x00568150); set by a sandbox pick
    bool bPlayerMoving = false, bPlayerRunning = false;   // the player's move flags as the pawn reports them (NvPlayer SyncToGame): Actor IsMoving 0x004938e0 / move flag 0x200 for the player; an NPC's are its MoveVel / bMoveRun
    int64 UsedItem = 0;                           // the idle manager's used item (TESIdleManager_SetUsedItem 0x00600900): set only while the eat step picks an idle; GetIsUsedItem / GetIsUsedItemType read it
    double AiSeconds = 0.0;                         // seconds the package update has run (NvTickPackages): the clock of the sandbox time stamps (the game: its millisecond timer 0x011f6394)
    TArray<FCombatGroup> CombatGroups;              // CombatManager's group array
    int32 LastCombatGroup = 0;                      // group ids given out (CombatManager +debug counter, CreateCombatGroup 0x00991e80)
    int32 PlayerCombatGroup = 0;                    // PlayerCharacter +0xd64: the player's own group (its targets = the actors the player knows it is fighting); 0 = none
    float PlayerCombatSeconds = 0.f;                // PlayerCharacter +0xd6c: seconds the player's group has lived
    bool bPlayerInCombat = false, bPlayerCombatSearch = false;   // PlayerCharacter +0xdf0 / +0xdf1 (PlayerCharacter_UpdatePlayerCombat 0x009444d0)

    // Placed references of a cell (cached list from the reader)
    const TArray<int64>& CellRefs(int64 CellId);

    // Trigger volumes (end of NvGame.cpp): every frame each active scripted reference with a primitive on a trigger layer is tested against every actor
    // of the loaded area and the player; OnTriggerEnter / OnTrigger / OnTriggerLeave run by the game's own bookkeeping. Advance calls TickTriggers.
    void TickTriggers();
    bool IsTrigger(int64 RefId);                              // activator with a box / sphere primitive on layer 12 / 22 / 24
    bool ActorInTrigger(int64 TriggerRef, int64 ActorRef);    // the actor's controller capsule(s) touch the trigger's box / sphere
    void ClearTriggers() { TriggerStates.Reset(); TriggerFired.Reset(); }
    TArray<FNvTriggerFired> TriggerFired;                     // the last events raised (capped at 256): for -NvTrace and the checks

private:
    TMap<int64, TSharedPtr<FNvRefState>> Refs;
    TSet<int64> ActiveRefs;
    TArray<int64> PendingEnable, PendingDisable, PendingFadeDisable, PendingDelete;
    TMap<int64, int32> LastQuestStage;       // for NoteQuestChanges
    TMap<int64, uint32> LastQuestHash;
    TMap<int64, TArray<int64>> CellRefCache;
    TMap<int64, TArray<int64>> TopicInfos;
    TMap<FString, int64> GlobalIds;
    TMap<FString, int64> EdidCache;
    TMap<int64, FString> SigCache;
    struct FTriggerState { TArray<TPair<int64, bool>> Inside; TArray<TPair<int64, int32>> Queue; };   // who is inside (+ seen this frame); waiting enter (1) / leave (2) events
    TMap<int64, FTriggerState> TriggerStates;
    TArray<int64> ScriptedActive;              // active references that have an object script
    TSet<int64> NoScriptCache;                 // references known to have no object script
    void MergeRun(NvScr::FRun& From);
    TMap<int64, bool> InteriorCache;
    TArray<TPair<int64, float>> SayDonePending;     // speaker, seconds left
    TArray<int64> SayDoneTopic;
    TArray<int64> SayDoneInfo;
    TSharedPtr<FNvRules> RulesPtr;
    int32 DynamicNext = 1;
    int32 RunDepth = 0;
    bool bInFlush = false;
    bool bGlobalsLoaded = false;
    int64 HourGlobal = 0, DaysGlobal = 0, ScaleGlobal = 0, YearGlobal = 0, MonthGlobal = 0, DayGlobal = 0;
    void LoadRef(FNvRefState& S);
    void RollBaseItems(FNvRefState& S, const FNvRecord& BaseRec);
    void SyncClockGlobals();
    void TickClock(float Dt);
    void TickQuests(float Dt);
    void TickObjects(float Dt);
    bool bBound = false;
    void Bind();
};

// Length in seconds of the voice line at a game-relative path ("sound/voice/falloutnv.esm/.../x_00123456_1.ogg"): with a .lip next to it
// the game's line length (lead + fSpeechDelay + lip frames / 30, 0x009344d0), else the .ogg's length; <= 0 when
// the file does not exist. The sound code sets this. UNvGame::SayTopic asks for response 1, 2, 3 ... of a line and adds them up.
inline TFunction<float(const FString& VoicePath)> NvVoiceSeconds;
// Set by the world while it runs: the script weather commands. Mode 0 = SetWeather, 1 = ForceWeather, 2 = ReleaseWeatherOverride (UE side plumbing).
inline TFunction<void(int64 Weather, bool bFlag, int32 Mode)> NvWeatherCommand;

// Live condition context: Subject/Target refs, Lookup bound to the game. Implemented in NvConditionsWorld.cpp.
FNvCondContext NvLiveCondContext(UNvGame& Game, int64 Subject, int64 Target);
// Answers one condition function or script query from the live state by the function's name (the name in the
// function table). False = no answer (the caller reports it as unknown). Implemented in NvConditionsWorld.cpp.
bool NvGameAnswer(UNvGame& Game, const FString& FuncName, int64 Who, int64 A, int64 B, double& Out);
bool NvGameCanAnswer(const FString& FuncName);   // true when NvGameAnswer has a branch for it
// Coverage tier of a condition function by its table index (see NvConditionsWorld.cpp).
NvScr::ENvTier NvCondTier(int32 FuncIndex, FString* Why = nullptr);
// The game that owns a script world (set when a game is bound). Null when none.
UNvGame* NvGameFor(const NvScr::FWorld& World);
// Registers handlers for the script commands that are also condition functions (GetDead, GetInCell, ...) so they
// answer through NvGameAnswer. Implemented in NvScriptWorld.cpp; Bind() calls it.
void NvRegisterCondAdapters();

// ---- Combat state (NvGame.cpp "combat state"): the game's combat manager, groups and the steps that put an actor in or out of combat. The fighting itself is not here.
namespace NvCombat
{
bool CanAttack(UNvGame& G, int64 Actor, int64 Target);                 // Actor_CanAttackActor 0x008b0670
bool IsTargetOf(UNvGame& G, int64 Actor, int64 Target);                // CombatController_IsActoraCombatTarget 0x0097fa10: Target is a target of Actor's group
bool TryStart(UNvGame& G, int64 Actor, int64 Target, bool bFromScript);// TryStartCombatAction 0x00916880 (the process call of the StartCombat command and of the AI)
void Stop(UNvGame& G, int64 Actor, int64 Target);                      // Actor_StopCombat 0x008a06c0; Target 0 = leave combat altogether
void Dropped(UNvGame& G, int64 Actor);                                 // the actor's controller is gone (death, disable): it leaves its group and the player's list
void LeavePlayerList(UNvGame& G, int64 Actor);                         // PlayerCharacter_RemoveActorFromPlayercombatList 0x0093a660
void Tick(UNvGame& G, float Dt);                                       // Actor_UpdateCombat 0x008a03a0 for every actor in combat, then PlayerCharacter_UpdatePlayerCombat 0x009444d0
int32 CountAgainst(UNvGame& G, int64 Actor);                           // CountCombatGroupMembers 0x009931c0: the members of every group that has Actor as a target
FString Describe(UNvGame& G);                                          // the groups as text (checks, logs)
}
