// New Vegas actors: bodies and animation.
//  NvAnim.cpp    the game's animation group system (names, file -> group, group resolution, per-skeleton file sets), .kf clips, skeletons, pose sampling and blending. No UE objects.
//  NvActors.cpp  what an actor wears (the game's own armour pick + biped slot rules), skinned meshes, ANvActor (components, animation at run time), the "Actors" check.
// The data half (everything but ANvActor and the mesh builders) makes no UE objects, so it runs in the headless check. Positions are game units until they reach NvToUE (cm).
#pragma once
#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "NewVegasReader.h"
#include "NvGame.h"
#include "NifFile.h"
#include "NvFace.h"
#include "NvActors.generated.h"

class UCapsuleComponent;
class UShapeComponent;
class USceneComponent;
class UPoseableMeshComponent;
class USkinnedMeshComponent;
class USkeletalMesh;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UTexture2D;

// ---------------------------------------------------------------- animation groups (NvAnim.cpp)
// The game's ANIM_GROUP_ENUM (include\ANIM_GROUP_ENUM.h): 245 groups. A group is named by the sequence name inside a .kf file ("Idle", "Forward", "AttackLeft_A" ...).
constexpr int32 NvGroupCount = 245;
enum : int32
{
    NvGIdle = 0, NvGDynamicIdle = 1, NvGSpecialIdle = 2, NvGForward = 3, NvGBackward = 4, NvGLeft = 5, NvGRight = 6,
    NvGFastForward = 7, NvGFastBackward = 8, NvGFastLeft = 9, NvGFastRight = 10, NvGTurnLeft = 15, NvGTurnRight = 16,
    NvGAim = 17, NvGAimIS = 20, NvGHolster = 23, NvGEquip = 24, NvGUnequip = 25, NvGAttackLeft = 26, NvGAttackRight = 32, NvGBlockIdle = 170, NvGBlockHit = 171,
    NvGRecoil = 172, NvGStagger = 223, NvGDeath = 224, NvGJumpStart = 227, NvGJumpLoop = 228, NvGJumpLand = 229, NvGNone = 255,
};
enum : int32 { NvMoveWalk = 0, NvMoveSneak = 1, NvMoveSwim = 2, NvMoveFly = 3 };   // ANIM_GROUP_MOVE_ENUM (the file prefix "Sneak", "Swim", "Fly")
// Weapon animation type as the game packs it (ANIM_GROUP_WEAPON_ENUM): 0 none ("mt" files), 1 hand to hand (H2H), 2 1HM, 3 2HM, 4 1HP, 5 2HR, 6 2HA, 7 2HH, 8 2HL, 9 1GT, 10 1MD, 11 1LM.
// WEAP DNAM "animation type" 0..13 (hand to hand, melee 1H, melee 2H, pistol ballistic, pistol energy, rifle ballistic, rifle automatic, rifle energy, handle, launcher, grenade, land mine, mine drop, thrown) is NOT this
// minus one: the game maps it through a table. src: exe data DAT_0118a838 (14 ints: 1 2 3 4 4 5 6 5 7 8 9 10 11 9), used as DAT_0118a838[weapon->GetWeaponType()] in MiddleHighProcess::UpdateWeaponAnimation @fnv 0x00923020 (middlehighprocess.cpp).
inline int32 NvWeaponAnimOf(uint32 WeapDnamAnimationType) { static const int8 Map[14] = {1, 2, 3, 4, 4, 5, 6, 5, 7, 8, 9, 10, 11, 9}; return WeapDnamAnimationType < 14 ? Map[WeapDnamAnimationType] : 0; }
int32 NvGroupSection(int32 Group);                                          // the game's section (layer) of a group: exe table DAT_011977d8 +8; -1 out of range
const TCHAR* NvWeaponPrefix(int32 AnimWeapon);                              // "H2H", "1HM" ... ("" for 0)
const TCHAR* NvGroupName(int32 Group);                                      // "Idle" ...; "" when out of range
int32 NvGroupByName(const FString& SequenceName);                           // -1 = unknown; a trailing "_A" / "_B" / "_Hurt" is dropped first
// TESAnimGroup::AnimGroup @fnv 0x005f2370: the packed group the game keys its animation maps by
inline uint16 NvPackGroup(int32 Move, int32 Weapon, int32 Group, bool bPowerArmor) { return uint16((bPowerArmor ? 0x8000 : 0) + (Move << 12) + (Weapon << 8) + Group); }
// TESAnimGroup_ParseAnimGroupFilename @fnv 0x005f38d0: "PA" + move prefix + weapon prefix from a .kf file name ("pa", "sneak" / "swim" / "fly", "h2h" / "1hm" ...)
void NvParseAnimFile(const FString& FileName, int32& Move, int32& Weapon, bool& bPowerArmor);
// The group a .kf file name stands for (its name with those prefixes, "mt" and a "_A" / "_Hurt" suffix removed): -1 = not a group name. The check compares this with the sequence names inside the files.
int32 NvGroupOfFileName(const FString& FileName);

// The .kf files of one skeleton's folder, by packed group (several files = variants: "AttackLeft_A", "_B"). Built once per folder and sex.
struct FNvAnimSet
{
    FString Folder;                                                         // "meshes/characters/_male"
    TMap<uint16, TArray<FString>> Files;                                    // packed group -> game-relative paths, later folders replace earlier ones
    int32 FileCount = 0;
    // ResolveAnimGroup @fnv 0x00495740: the packed group that has files, trying the game's fallbacks (iron sights -> normal, 2HM -> 1HM, others -> 1HP -> none, sneak / PA flags dropped ...). 0xFFFF = none.
    uint16 Resolve(uint16 Packed, bool bRecursive = false) const;
    const FString* File(uint16 Packed, uint32 Variant = 0) const { const TArray<FString>* F = Files.Find(Packed); return F && F->Num() ? &(*F)[Variant % F->Num()] : nullptr; }
};
TSharedPtr<const FNvAnimSet> NvAnimSetFor(UNvGameReader& Reader, const FString& SkeletonPath, bool bFemale, const TArray<FString>& ExtraKf = {});   // thread safe, cached
// The file the game would play for this group: Skeleton path of the race / creature (NPC_ / CREA MODL), group (NvG...), AnimWeapon (above), Move (NvMove...), power armour. "" = none.
FString NvAnimFileFor(UNvGameReader& Reader, const FString& SkeletonPath, int32 Group, int32 AnimWeapon = 0, int32 Move = NvMoveWalk, bool bPowerArmor = false, bool bFemale = false);

TSharedPtr<const FKf> NvLoadKf(UNvGameReader& Reader, const FString& Path, FString* Error = nullptr);   // thread safe, cached (null = missing / unreadable)

// ---------------------------------------------------------------- skeletons and poses (NvAnim.cpp)
struct FNvBoneLocal { FVector3f T = FVector3f::ZeroVector; FQuat4f Q = FQuat4f::Identity; float S = 1; };   // game space, local to the parent bone
struct FNvSkeleton
{
    FString Path, Error;
    TArray<FNif::FBone> Bones;                  // as the file lists them (parents first)
    TMap<FString, int32> Index;                 // lower-case node name -> bone (the first of any duplicates)
    TArray<FTransform> ModelUE;                 // rest pose in model space, UE (cm, y mirrored)
    TArray<FName> Names;                        // UE bone names (duplicates made unique)
    FNif::FBoundBox Bound;                      // the root node's BSBound (game units)
    TArray<FNif::FBody> Bodies;                 // the skeleton's own Havok bodies (the ragdoll: Node = the bone, Prims in model space, game units)
    int32 BoneOf(const FString& Name) const { const int32* I = Index.Find(Name.ToLower()); return I ? *I : INDEX_NONE; }
    bool Ok() const { return Bones.Num() > 0; }
};
TSharedPtr<const FNvSkeleton> NvLoadSkeleton(UNvGameReader& Reader, const FString& Path);   // thread safe, cached; never null
FTransform NvBoneToUE(const FNvBoneLocal& B);                                             // game local transform -> UE (position x, -y, z in cm; turn -x, y, -z, w)

struct FNvPlayer
{
    TSharedPtr<const FKf> Kf; int32 Seq = -1; TArray<int32> TrackBone, BoneTrack; float Elapsed = 0; float Speed = 1;   // BoneTrack: bone -> the track that drives it (-1 none)
    bool bInPlace = true;                                                    // the accumulation root's travel is taken out of the pose (see Sample)
    bool Valid() const { return Kf.IsValid() && Kf->Seqs.IsValidIndex(Seq); }
    const FKfSeq& S() const { return Kf->Seqs[Seq]; }
    float KeyTime() const;                                                   // Elapsed -> key time (loops per the sequence's cycle type, once = held at the end)
    bool Finished() const { return Valid() && S().Cycle == 2 && Elapsed * Speed >= S().Length(); }
    void Bind(const FNvSkeleton& Sk);                                        // track -> bone and bone -> track
    bool Drives(int32 Bone) const { return BoneTrack.IsValidIndex(Bone) && BoneTrack[Bone] >= 0; }
    // The priority the bone's controlled block blends at: the kf's priority byte; 0xFF = "use the priority the sequence was activated with", which Animation_StartGroup passes as 0
    // src: NiControllerSequence::AttachInterpolators @fnv 0x00a30900 (m_ucArrayItemID == 0xff -> the default priority), animation.cpp Animation_StartGroup 0x004949a0 (priority argument 0)
    int32 BonePriority(int32 Bone) const { const uint8 P = S().Tracks[BoneTrack[Bone]].Priority; return P == 0xFF ? 0 : P; }
    void Sample(const FNvSkeleton& Sk, TArray<FNvBoneLocal>& Pose) const;    // rest pose overridden by the tracks (NiBSplineComp / NiTransformInterpolator channels)
};
// The game keeps one running sequence per section (Animation::sequences[section], section = the group's table field, see NvGroupSection) and blends all of them bone by bone by the priority of each
// bone's controlled block (NiBlendInterpolator). A section's new sequence cross-fades from the one it replaces over BlendTime; a clip that has no track for a bone leaves that bone to the other sections.
// src: animation.cpp Animation_StartGroup 0x004949a0 (sequences[section], CrossFade / BlendFromPose), niblendinterpolator.cpp UpdatePriorityData 0x00a36bd0 (priority, ease spinner, normalised weights).
// (replaces the old Under rule) Prev: the sequence the new one cross-fades from (NiControllerManager_CrossFade); From: with none running, the node transforms it blends from (BlendFromPose).
struct FNvLayer { FNvPlayer Cur, Prev; TArray<FNvBoneLocal> From; float Blend = 1, BlendTime = 0; };
struct FNvPoser
{
    static constexpr int32 Sections = 8;                                     // the table's sections 0..7 (20 and 21 are folded into 1 and 4 as Animation_StartGroup does)
    FNvLayer L[Sections];
    // The node transforms after the last Eval: a Gamebryo node that no running sequence drives keeps where it was (its NiTransformController has no blend item to update it).
    mutable TArray<FNvBoneLocal> Last;
    static int32 SectionOf(int32 Group);                                     // the layer a group plays in
    bool Start(int32 Section, const FNvPlayer& Next, float BlendSeconds);    // false = bad section
    void BlendOut(int32 Section, float Seconds);                             // the section's sequence fades out (Animation_BlendOut 0x004994f0)
    void Advance(float Dt, uint32 SectionMask = ~0u);                        // SectionMask: the sections that run (Animation_Update 0x00491180: the others are held)
    void Eval(const FNvSkeleton& Sk, TArray<FNvBoneLocal>& Pose) const;
};
// Seconds the game cross-fades into `Next` from `Prev` (null = nothing in the section): fAnimationDefaultBlend, or the largest of the previous clip's BlendOut / Blend and the new clip's BlendIn / Blend
// text keys (frames, 30 per second); divided by fAnimationMult. Not ported: the menu-mode blend (fMenuModeAnimBlend) and the reload-group move/sneak rule of Animation_StartGroup.
// src: animation.cpp Animation_StartGroup 0x004949a0 (duration), GetMaxByte 0x00495520, GetMaxOfTwoBytes 0x004954e0, tesanimgroup.cpp LoadAnimGroup 0x005f3a20 (text keys "Blend:", "BlendIn:", "BlendOut:"). The two GMST names are in the exe strings.
float NvBlendTime(const FKfSeq* Prev, const FKfSeq& Next, float DefaultBlend, float AnimMult);
// Animation_BlendOut 0x004994f0: fAnimationDefaultBlend, or the fading clip's GetMaxByte (BlendOut / Blend frames) / 30; divided by fAnimationMult.
float NvBlendOutTime(const FKfSeq& Out, float DefaultBlend, float AnimMult);
class ANvActor; void NvApplyLookIK(ANvActor& Actor, const FNvSkeleton& Sk, TArray<FNvBoneLocal>& Pose);   // NvPackageRender.cpp: the head turn

// ---------------------------------------------------------------- what an actor wears (NvActors.cpp, no UE objects)
struct FNvPart
{
    FString Model;                              // game-relative nif path ("meshes\..." as the record has it, resolved by NvMeshPath)
    FString Label;                              // "body", "left hand", "head", "hair", "eyes", "armor: <name>", "weapon" ...
    int32 Slot = -1;                            // biped slot (BIPED_OBJECT) it fills; -1 = none (head parts, weapon)
    FString TexOverride;                        // texture for the model's diffuse: used instead of the model's own when bOverride (hair, eyes), else only when the model names none
    bool bOverride = false;
    TArray<float> FaceSym, FaceAsym;            // FaceGen coordinates (race mean + NPC offsets); set only on parts that have an .egm next to the model
    TArray<float> FaceTex;                      // FaceGen texture symmetric coordinates (FGTS, race mean + NPC); set only on parts that have an .egt next to the model
    TArray<FNvSwap> Swaps;                      // the worn armour's alternate textures for this model (MODS male / MO3S female biped model)
    FString HideShape;                          // hair files hold a "NoHat" and a "Hat" shape: the one named here is left out
    FString RigidBone;                          // bone a part with no skin weights hangs on ("Bip01 Head" for head parts, hair, hats; "" = the nearest named node above it in its own file)
    FLinearColor Tint = FLinearColor::White;    // hair colour
    int64 Source = 0;                           // the race / armour / weapon / hair form it came from
    bool bMissing = false;                      // model not in the game files
};
struct FNvLook
{
    int64 Ref = 0, Base = 0, Race = 0; FString BaseSig, EditorId, Name, Skeleton;
    bool bCreature = false, bFemale = false;
    float Scale = 1.f;
    TArray<FNvPart> Parts;                      // body, hands, head parts, hair, eyes, worn armour (skinned to the skeleton)
    int64 ArmorInSlot[20] = {};                 // the worn ARMO per biped slot (0 = none)
    int64 Weapon = 0; FString WeaponModel; int32 WeaponAnim = 0;   // best weapon in the inventory (drawn only when SetWeaponDrawn)
    TArray<FString> Notes;                      // template used, what was skipped or not rolled
};
// The animation objects (ANIO) the game loads with an idle: the first and the second ANIO whose animation is that idle. Returns how many (0..2). Data half, headless.
int32 NvAnimObjectsOf(UNvGameReader& Reader, int64 Idle, int64 Out[2]);
FString NvMeshPath(const FString& RecordPath);   // "meshes\x.nif" from a record's model path
// Builds the look of an NPC_ / CREA base. Items: inventory (empty = the base's own CNTO list); Equipped: when non-empty exactly these are worn.
// Leveled lists (a leveled actor base, a leveled template, a leveled inventory entry) are rolled by the game's roll, UNvGame::RollLeveled, through Game; Rolls keeps each list's pick so a rebuilt look stays
// the same. With Game null (the headless check) nothing is rolled: the entry is skipped and a note says "needs a live roll"; a leveled actor base then fails the build with that message.
bool NvBuildLook(UNvGameReader& Reader, int64 BaseId, const TMap<int64, int32>* Items, const TSet<int64>* Equipped, FNvLook& Out, FString& Error, int32 PlayerLevel = 1, UNvGame* Game = nullptr, TMap<int64, int64>* Rolls = nullptr);
// The player's first-person look from the third-person one: the first-person skeleton, every biped model "x.nif" replaced by "x1st.nif" when that file exists,
// no FaceGen head parts. Returns how many models were swapped. Headless.
int32 NvFirstPersonLook(UNvGameReader& Reader, FNvLook& InOut);
extern const TCHAR* const NvFirstPersonSkeleton;   // meshes\characters\_1stperson\skeleton.nif

// ---------------------------------------------------------------- collision (NvActors.cpp, no UE objects)
// The shape of an actor's Havok character controller, from the BSBound of its skeleton and its scale. All lengths game units, in actor space (origin = the feet, game axes: x east, y north, z up).
// src: bhkCharacterController_InitShapes @fnv 0x00c72410 (staging/blk_00c60000_od_o2_nood_variant.cpp): BSBound_Find(node) extents / centre * the controller's scale (TESObjectREFR::GetScale 0x00567400);
//      the capsule(s) are built round the proxy origin, which sits at the actor origin + (centre x, centre y, accumulated height) = bhkCharacterController::SubtractVectors 0x00c6e300 (position - offset).
struct FNvCtlCapsule { FVector3f A = FVector3f::ZeroVector, B = FVector3f::ZeroVector; float Radius = 0; };   // segment A-B and radius: a capsule
struct FNvCtlShape
{
    bool bBound = false;                    // the skeleton has a BSBound (no BSBound: the game falls back on the node's own world bound, which a file does not hold: left off)
    bool bWide = false;                     // the game's flag 1: extents.x or .y over .z (a creature lying along x or y) -> the capsule lies down
    float Scale = 1.f;
    FVector3f BoundCentre = FVector3f::ZeroVector, BoundHalf = FVector3f::ZeroVector;   // BSBound * Scale
    float RadiusUnits = 0, HeightUnits = 0; // main capsule radius; the bound's full height (2 * half extent z)
    FVector3f ProxyOffset = FVector3f::ZeroVector;   // actor origin -> the controller's proxy origin (the capsule's own origin), without the margin (see U_ActorBody)
    TArray<FNvCtlCapsule> Caps;             // in actor space (ProxyOffset already added)
    FString Form;                           // "upright capsule", "capsule lying along x" ... for the report
    bool Ok() const { return bBound && Caps.Num() > 0; }
};
bool NvControllerShape(const FNif::FBoundBox& Bound, float Scale, FNvCtlShape& Out);   // false = no BSBound
// One primitive of the skeleton's own ragdoll (what the game's pick hits on a dead actor): the bone it follows and its shape in skeleton model space (rest pose), game units.
struct FNvPickBody { FString Bone; uint8 Layer = 0; FNif::FPrim Prim; };
void NvPickBodies(const FNvSkeleton& Skeleton, TArray<FNvPickBody>& Out);
// For the player code: the actor base's bounds and controller size, game units, by the same chain (base 0x7 = the player). Centre / Half: the BSBound box * the NPC's scale; Radius / Height: the controller capsule's
// radius and the bound's full height. False = no skeleton / no BSBound (nothing is invented).
bool NvActorBounds(UNvGameReader& Reader, int64 ActorBaseId, FVector& CentreUnits, FVector& HalfExtentUnits, float& ControllerRadiusUnits, float& ControllerHeightUnits);

// Skinned meshes and materials made for actors, kept alive here (one rooted object).
UCLASS()
class UNvActorCache : public UObject
{
    GENERATED_BODY()
public:
    UPROPERTY() TMap<FString, TObjectPtr<USkeletalMesh>> Skins;
    UPROPERTY() TMap<FString, TObjectPtr<UMaterialInstanceDynamic>> Mats;
    static UNvActorCache* Get();
};

// ---------------------------------------------------------------- the actor (UE side)
// One placed ACHR / ACRE. Bones are driven here (a poseable component per actor; every body part follows it): idle at rest, group choice by SetMove, death.
UCLASS()
class ANvActor : public AActor
{
    GENERATED_BODY()
public:
    ANvActor();
    virtual void Tick(float DeltaSeconds) override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

    int64 RefId = 0;
    // Gives the actor its reference: reads the record, builds the look on the first ticks (one actor a frame). Sets FNvRefState::Actor and listens to OnRefChanged.
    void Init(UNvGame* InGame, int64 InRefId);
    // The player's first-person body (hands, gloves, Pip-Boy) hung on the camera: built like an actor from the player's look (NvFirstPersonLook), no collision,
    // not the player's FNvRefState::Actor, placed so the skeleton's Camera1st node sits at the camera.
    void InitFirstPerson(UNvGame* InGame, USceneComponent* Camera);
    bool bFirstPerson = false;
    int32 PartsSerial = 0;                                   // bumps each time MakeParts rebuilds the parts (a texture / shown shape set on them is gone)
    void TickFaceGameLight();                                // NvActors.cpp: the game's own light on the FaceGen parts in the world (nv.LightMode 0)
    // The parts' material slots are named "S<n>_<shape name>": these find a shape of the drawn parts by name (any case, ":0" suffix ignored).
    int32 SetShapeTexture(const FString& Shape, UTexture* Texture);   // its own material copy with Diffuse = Texture; returns how many sections
    int32 ShowShape(const FString& Shape, bool bShow);
    bool IsBuilt() const { return bBuilt; }
    const FNvLook& GetLook() const { return Look; }
    FString Describe() const;                                // one line for a log / the check
    void StartLip(const FString& VoicePath);

    // Movement the AI wants: velocity in game units per second, world axes (+x east, +y north), and whether it is running (the mover's run flag: walk and run are the mover's choice, not guessed from the speed).
    // Picks Forward / Backward / Left / Right / Fast* / Idle for the actor's facing (and sneak / weapon-out variants).
    void SetMove(FVector GameVelocity, bool bRunning = false);
    void SetSneaking(bool bSneak);
    void SetWeaponDrawn(bool bDrawn);                        // weapon-out idle / locomotion for the weapon's animation type, weapon model on the weapon bone
    bool PlayGroup(int32 Group, bool bLoop = true);          // a group of the current weapon / move set: Equip, Holster, AttackLeft, Recoil ... (false = no such animation)
    bool JumpToTextKey(const TCHAR* Key);                    // the playing clip jumps to its text key (UpdatePipboyWaiver 0x0070ee80 state 2: GetActionTime(1)); false = no such key
    bool PlaySpecialIdle(int64 Idle);                        // the IDLE's .kf in its own section, the playing special idle freed first (NvPackageRender.cpp); false = not loaded
    void PlayDeath();                                      // Death clip once, held on the last frame; no clip: the animation stops and the pose stays (ragdoll not built)
    void Redress();                                          // after Items / Equipped changed: rebuild the worn parts
    void ApplyRef();                                         // enabled / position / dead from the live state
    bool bUiHeld = false;                                    // a screen holds this actor's transform (the Reflectron body): ApplyRef leaves where it is and whether it shows
    void StandIdle();                                        // every running sequence cleared, then the Idle group (the Reflectron: UpdatePlayerFaceScene 0x007fd6c0)

    FNvLook Look;
    FString CurrentFile;                                     // the .kf now playing (for the check / debugging)
    int32 CurrentGroup = NvGNone;

private:
    UPROPERTY() TObjectPtr<USceneComponent> Visual;                    // the parts hang here
    UPROPERTY() TObjectPtr<UCapsuleComponent> Capsule;                 // the first capsule of the controller shape
    UPROPERTY() TArray<TObjectPtr<UCapsuleComponent>> BodyCaps;        // the controller's other capsules (wide creatures)
    UPROPERTY() TArray<TObjectPtr<UShapeComponent>> PickCaps;         // dead: the skeleton's ragdoll bodies, on the posed bones
    FNvCtlShape CtlShape; float CtlScale = 0;
    UPROPERTY() TObjectPtr<UPoseableMeshComponent> Lead;
    UPROPERTY() TArray<TObjectPtr<USkinnedMeshComponent>> PartComps;
    UPROPERTY() TArray<TObjectPtr<UObject>> KeepAlive;
    UPROPERTY() TObjectPtr<USkinnedMeshComponent> WeaponComp;
    UPROPERTY() TArray<TObjectPtr<USkinnedMeshComponent>> AnimObjectComps;   // the props of the idle now playing (ANIO)
    void SetAnimObjects(int64 Idle);                         // 0 = none: removes them
    void TickAnimObjects(float KeyTime);                     // a prop whose own node the idle's .kf moves follows that track
    struct FPropTrack { TWeakObjectPtr<USceneComponent> Comp; TSharedPtr<const FKf> Kf; int32 Track = -1; FTransform Rest; TArray<int32> VisTracks; };   // VisTracks: the idle's NiVisController tracks on the prop's nodes
    TArray<FPropTrack> PropTracks;

    TWeakObjectPtr<UNvGame> Game;
    TSharedPtr<const FNvSkeleton> Skel;
    TSharedPtr<const FNvAnimSet> Set;
    FNvPoser Poser;
    TArray<FNvBoneLocal> Pose;
    // the look IK (bhkRagdollController's look-at, NvPackageRender.cpp NvApplyLookIK): data from the body part data's head-tracking part, the eye helper slot 0 and the head
    //   slot 1 ('previous' = the kept turn), the run / ease / force flags (+0xb3 / +0xb2 / +0x194), 'changed' (+0x181)
    struct FLookIK { bool bLoaded = false, bOn = false, bRunning = false, bForce = false, bChanged = false, bHeadInit = false, bEyeInit = false; int32 Head = -1, Parent = -1; float Limit = 0;
        FVector FwdLS = FVector::ZeroVector, AxisLS = FVector::ZeroVector; FQuat PrevHead = FQuat::Identity, PrevEye = FQuat::Identity; } LookIK;
    friend void NvApplyLookIK(ANvActor& Actor, const FNvSkeleton& Sk, TArray<FNvBoneLocal>& Pose);
    bool bBuilt = false, bDead = false, bDeadAtBuild = false, bSneak = false, bDrawn = false, bFemale = false, bLoopingNow = true, bFrozen = false, bRun = false;
    int32 CurrentSection = 0;                                // the layer the last started group plays in
    float DefaultBlend = 0.f, AnimMult = 1.f;                // GMST fAnimationDefaultBlend, fAnimationMult
    TMap<int64, int64> Rolls;                                // leveled list -> the entry rolled for this actor, kept so a rebuilt look is the same
    FVector GameVel = FVector::ZeroVector; FDelegateHandle ChangedHandle;
    float ActorYawGame = 0;                                  // facing, radians (game z rotation)

    void Build();
    void OnRefChanged(int64 Id, ENvRefChange What);
    bool StartGroup(int32 Group, bool bLoop);                // packed with the current weapon / move, resolved, loaded, started in its section (layer) and blended in
    void ChooseLocomotion();
    void MakeParts();
    void ClearParts();
    void ApplyPose();
    void SyncPackageIdle();
    void TickLip(float Dt);
    FNvLip SpeechLip;
    float SpeechLipTime = 0;
    int32 PackageIdleSerial = -1;
    void BuildCollision();                                   // the controller capsule(s) from the skeleton's BSBound (NvControllerShape), on the Pawn + Visibility channels
    void UpdateCollision();                                  // alive: the controller; dead: the ragdoll bodies (pick only)
};

// Wiring for the world (NvWorld): ACHR / ACRE refs of the loaded cells -> actors. Spawn skips refs that already have a live actor; Despawn destroys them.
void NvSpawnActorsFor(UWorld* World, const TArray<int64>& ActorRefs);
void NvDespawnActors(const TArray<int64>& ActorRefs);
