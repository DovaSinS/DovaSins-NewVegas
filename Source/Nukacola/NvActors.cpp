// New Vegas actors: what an actor wears (the game's own armour pick and biped slot rules), skinned meshes, ANvActor, and the "Actors" check.
// Ported from the decompile (fnv_decomp): fallout_shared\tesnpc.cpp (default equipment, CollectModelPaths), tesbipedmodelform.cpp (HasBipedModel),
// bipedanim.cpp (SetBipedObject: a worn form clears the slots it covers), inventorychanges.cpp (FindBestArmor), include\BIPED_OBJECT.h.
// The skinned-mesh technique (skeleton + part bones, weights, one USkeletalMesh per part, a poseable lead with followers) is copied from the old Skyrim code (DovahActors.cpp MakeSkin).
#include "NvActors.h"
#include "Misc/CommandLine.h"
#include "NvPackages.h"
#include "NvForms.h"
#include "NvWorld.h"
#include "NvRules.h"
#include "NvPlayer.h"
#include "GameFramework/PlayerController.h"
#include "Components/CapsuleComponent.h"
#include "Components/BoxComponent.h"
#include "Components/PoseableMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAssetCommon.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "Engine/GameInstance.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "MeshDescription.h"
#include "StaticMeshAttributes.h"
#include "SkeletalMeshAttributes.h"
#include "SkinnedAssetCompiler.h"
#include "BoneWeights.h"
#include "Animation/Skeleton.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "HAL/CriticalSection.h"
#include "HAL/IConsoleManager.h"
#include "UObject/UObjectIterator.h"
#include "Components/PointLightComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/SkyLightComponent.h"

bool NvAnimCheck(UNvGameReader& Reader, FString& Report);   // NvAnim.cpp

DEFINE_LOG_CATEGORY_STATIC(LogNvActors, Log, All);

// ---- the no-guessing list for actors and animation (Check-Reader.ps1 -Check Unproven prints it)
static FNvUnproven U_WeaponScore(TEXT("Actors"), TEXT("which weapon an actor carries drawn: the game's score (ComputeWeaponDamage = a damage-per-second formula) and Actor_CanUseWeapon"),
    TEXT("searched: inventorychanges.cpp SelectBestWeapon 0x004c7400 (candidates: WEAP, health left, ammo present, kind 6; score = ComputeWeaponDamage, strict >), combatformulas.cpp CalculateWeaponDamage 0x00645380 and ComputeWeaponDamage 0x00646060, tescontainer.cpp GetBestWeapon, tesactorbase.cpp GetDesirability 0x005f0d60. The score reads about a dozen Setting cells (DAT_011ce2c0, DAT_011cece8, DAT_011cf350, DAT_011cf888, DAT_011ceef0, DAT_011cf21c, DAT_011cf810, DAT_011cf6c0, DAT_011cfbf0 ...) that the decompile never names or fills, and weapon fields only called GetField14C / 150 / 154 / 1C0. Filters are ported; among the usable weapons the first in the actor's list order is taken (the game's tie rule)."));
// FaceGen: the head shape (FGGS / FGGA + .egm, NvFace.cpp FNvEgm) and the face texture (FGTS + .egt, FNvEgt::BaseMod, MakeSkin) are built; what is left: U_FaceTexture in NvFace.cpp.
static FNvUnproven U_Ragdoll(TEXT("Actors"), TEXT("death by ragdoll (the skeleton's bhkRagdoll bodies and constraints driven by physics)"),
    TEXT("not built: FNif reads the skeleton's bodies and joints (FNif::Bodies / Joints) but no physics asset is made from them; searched: ragdolldata.cpp, bgsragdoll.cpp (the game builds the ragdoll from the skeleton and the race's BGSRagdoll template). On death with no Death clip the animation stops and the last pose stays."));
static FNvUnproven U_Dismember(TEXT("Actors"), TEXT("a limb shot off (dismemberment): the body's partition for that limb going off and its gore caps going on, the cut-off limb copy, the head / limb explosion"),
    TEXT("not built: every actor is drawn unharmed (FParser::Dismember keeps the file's enabled bytes, so no cap shows). The flip itself is read and sourced, only not wired to hits: body part N -> off and N + 200 -> on (AddNodeEntries 0x005e4730), the cut-off copy shows N + 100 only (SetPartitionVisibility 0x005e4970), undo (0x005e4890), which limbs are gone (ExtraDismemberedLimbs, bipedanim.cpp UpdateBipedObjects 0x004ac1e0). Body part N * 1000 is a second piece of limb N and goes on / off with it (VATSEffect_SetBodyPartEnabled 0x00802220); the whole-body state is N and N * 1000 on, N + 100 and N + 200 off (FOVATSEffectManager_RestoreBodyParts 0x008022c0), which is what the files store. Limbs below a cut-off one: HidePartitionsUnderAncestor 0x005e55e0, ApplyPartitionState 0x005e5750."));
static FNvUnproven U_ActorBody(TEXT("Actors"), TEXT("the character controller's margin (bhkCharacterControllerCinfo +0x4c, adds 2 x margin to the proxy origin height), the Cinfo defaults for the shape index (+0xb0) and flags +0x94..0x97, and the shape of a skeleton that has no BSBound"),
    TEXT("searched: index (the controller Cinfo constructor xCtlCinfo(1) has no body; margin 0 here); the shape itself IS read: bhkCharacterController_InitShapes 0x00c72410 (BSBound -> capsule, see NvControllerShape). Missing: the Cinfo constructor (xCtlCinfo(1) in MobileObject_InitHavok 0x00930c70) is not in the decompile, so margin is taken as 0 (the capsule bottom may sit up to 2 x margin above the feet), the shape index as 0 (shapes[0], the capsule; shapes[1] is a convex copy for another mode) and flag +0x96 as clear (the BSBound path); a skeleton without BSBound falls back on the node's runtime world bound radius (NiBound, not stored in a file): that actor gets NO body. Needed: the Cinfo constructor's field defaults (the exe's constructor data) and the exe cell DAT_01267bcc (game units -> Havok, set at start-up by a CRT initializer that is not in the decompile; the capsule needs only the game-unit numbers, so it is not used)."));
static FNvUnproven U_PickRule(TEXT("Actors"), TEXT("the crosshair pick of an actor, parts of the game's rule: the collision layer matrix between the pick sphere (layer 40) and the actor's layers, the exact mesh test (NiPick / PickDistance on the 3D) after the sphere cast, the sphere cast's exact setting name"),
    TEXT("todo: 0x00631d60 ViewCaster::FindActivateREFR: read: ViewCaster::FindActivateREFR 0x00631d60 (havok/unplaced/viewcaster_o2_variant_od_oy_noo2_variant.cpp), ViewCaster_Init 0x00631ab0, InterfaceManager::UpdateActivatePick 0x0070bc20. Ported: the actor's controller capsule(s) / (dead) ragdoll bodies block the Visibility channel, so the player's thin ray then fuzzy sphere finds the reference. Missing: bhkCollisionFilter's layer mask table (built at world start-up, not in the decompile: only hkpGroupFilter::ShouldCollide 0x00e48830 reads it), so which layers the pick sphere passes is taken from the code's own case list (30 = controller; 8 / 29 handled as 'not solid' = exact NiPick) rather than the matrix; the NiPick triangle test on the actor's mesh is not ported (a skinned mesh cannot be line-traced in UE): the capsule is a little wider than the body."));
static FNvUnproven U_DeadBody(TEXT("Actors"), TEXT("what stops the player at a corpse, and whether a corpse keeps its controller"),
    TEXT("searched: index (who calls 0x009307d0 on death: a vtable call, caller not named); read: MobileObject_InitHavok 0x00930c70 (a dead actor, life state 2, gets its ragdoll attached: so the pick hits the skeleton's own ragdoll bodies), MobileObject 0x009307d0 (SetInactive + SetWorld(0) on the controller). Missing: who calls 0x009307d0 on death (called through a vtable, caller not named) and the layer matrix for ragdoll (layer 8) against the player's controller; corpses are therefore pick-only (Visibility), they do not block walking."));
// src: an NPC_ without NAM6: TESNPC::ResetFormData 0x00601570 sets height 0 and TESNPC::InitItem uses GetDefaultHeight 0x006041d0 (race height for the sex) for 0;
// NvForms now keeps 0 for an absent NAM6 (was 1), so the scale below takes the race height. The NAM6 value is used as is (GetScale 0x00567400).
static FNvUnproven U_Direction(TEXT("Actors"), TEXT("the movement flags an NPC mover sets for a velocity (forward / back / left / right bits read by Actor_PickAnimations 0x00895110)"),
    TEXT("searched: index (movement flag readers: Actor_PickAnimations 0x00895110, SetAnimationGroupFromFlags 0x00894f90, combat melee), actormover.cpp (ForceMoveMode 0x009de060 stores them; the writer for a path walk not traced): taken from the velocity, an axis counts over 1% of the speed"));
static FNvUnproven U_HairHat(TEXT("Actors"), TEXT("hair with a hat: which of the hair file's \"Hat\" / \"NoHat\" shapes is left out when a hat or headband is worn, and the head-bone placement of hats (RigidBone = Bip01 Head, spot only; the FaceGen parts follow BuildCharacterParts 0x00654720)"),
    TEXT("todo: 0x00655320 BuildHairFaceGenNodes: found 2026-11-20: the two hair parts are picked by name (DAT_0119b734 \"NoHat\" / \"Hat\", LoadModelMesh 0x00659ce0) and part 1 (Hat) is culled when the head is built; the shape files are ported (NvEgmPath). Not traced: the function that shows part 1 and hides part 0 when a hat or headband goes on (ours: by the worn slots 9 / 10), and the head-bone placement of hats (measured on the files: eyes z +9..11 cm, hair -1..22 cm, head bone at 161 cm)"));
static FNvUnproven U_HairLayer(TEXT("Actors"), TEXT("hair shader: which texture is the layer map and the hair specular"), TEXT("todo: 0x00c0bb20 Lighting30Shader_SetHairMaps: binds aniso.dds and the shader property +0xb4 (not followed to its texture). Ours takes the hair file's texture slot 2 (HairBun_hl.dds) as the layer, because SLS2009.pso (2x HAIR) lerps its GlowMap s4 the same way as SM3002's LayerMap s5; the aniso.dds specular pass (Specular.p.hlsl HAIR, SLS2048..2056) is not ported."));
static FNvUnproven U_BlendRest(TEXT("Animation"), TEXT("blend time details of Animation_StartGroup: the menu-mode blend (fMenuModeAnimBlend), the reload group rule (groups 177..199: move vs sneak), the first-person weight rules"),
    TEXT("searched: animation.cpp Animation_StartGroup 0x004949a0 (read in full; the main rule is ported in NvBlendTime). These branches depend on menu / player state that actors here do not have."));

// ================================================================ paths and small helpers
FString NvMeshPath(const FString& P)
{
    FString S = P; S.TrimStartAndEndInline(); S.ReplaceInline(TEXT("/"), TEXT("\\")); S.ToLowerInline();
    while (S.StartsWith(TEXT("\\"))) S.RightChopInline(1);
    if (S.StartsWith(TEXT("data\\"))) S.RightChopInline(5);
    if (S.IsEmpty()) return S;
    if (!S.StartsWith(TEXT("meshes\\"))) S = TEXT("meshes\\") + S;
    return S;
}
// port: 0x00653520 BuildEgmFilename full: the FaceGen shape file of a model. Hair part 0 = "<model>NoHat.egm", hair part 1 = "<model>Hat.egm", any other part = "<model>.egm".
//   src: DAT_0119b734 (the two hair part names, also the names of the hair file's shapes, LoadModelMesh 0x00659ce0); game files: Fallout - Meshes.bsa holds
//   <hair>nohat.egm + <hair>hat.egm for each of its 67 hair models and no <hair>.egm.
static FString NvEgmPath(const FString& Model, int32 HairPart)
{
    int32 Dot = INDEX_NONE; if (!Model.FindLastChar(TEXT('.'), Dot)) return FString();
    return Model.Left(Dot) + (HairPart == 0 ? TEXT("nohat.egm") : HairPart == 1 ? TEXT("hat.egm") : TEXT(".egm"));
}

namespace
{
    constexpr int32 SlotHead = 0, SlotHair = 1, SlotBody = 2, SlotLeftHand = 3, SlotRightHand = 4;   // BIPED_OBJECT (include\BIPED_OBJECT.h)
    static const TCHAR* const BipedSlotName[20] = {TEXT("head"), TEXT("hair"), TEXT("upper body"), TEXT("left hand"), TEXT("right hand"), TEXT("weapon"), TEXT("pip-boy"), TEXT("backpack"), TEXT("necklace"), TEXT("headband"),
        TEXT("hat"), TEXT("eye glasses"), TEXT("nose ring"), TEXT("earrings"), TEXT("mask"), TEXT("choker"), TEXT("mouth object"), TEXT("body addon 1"), TEXT("body addon 2"), TEXT("body addon 3")};

    bool ReadRec(UNvGameReader& R, int64 Id, FNvRecord& Rec) { FString E; return Id > 0 && R.ReadRecord(Id, Rec, E); }

    // Leveled list -> one concrete form, rolled by the game's own roll (UNvGame::RollLeveled = TESLeveledList::PopulateContainerWithLeveledItems / SelectLeveledObject @fnv 0x00487d00). The roll is made once per
    // list and kept in Rolls (the actor keeps them between looks, so a rebuilt look is the same person). Headless (no game): bNeedsLive is set and 0 returned: no pick is invented.
    int64 ConcreteForm(UNvGameReader& R, UNvGame* Game, TMap<int64, int64>* Rolls, bool& bNeedsLive, int64 Id, int32 Level)
    {
        for (int32 Depth = 0; Depth < 8; ++Depth)
        {
            FNvRecord Rec; if (!ReadRec(R, Id, Rec)) return 0;
            if (Rec.Signature != TEXT("LVLN") && Rec.Signature != TEXT("LVLC") && Rec.Signature != TEXT("LVLI")) return Id;
            if (const int64* Have = Rolls ? Rolls->Find(Id) : nullptr) { Id = *Have; continue; }
            if (!Game) { bNeedsLive = true; return 0; }
            TMap<int64, int32> Out; Game->RollLeveled(Id, Level, 1, Out);
            if (Out.IsEmpty()) return 0;                                                  // chance none, or no entry at this level
            const int64 Pick = Out.CreateConstIterator().Key();
            if (Rolls) Rolls->Add(Id, Pick);
            Id = Pick;
        }
        return 0;
    }

    bool ReadActorBase(UNvGameReader& R, int64 Id, NvForms::FActor& A)
    {
        FNvRecord Rec; FString E;
        return ReadRec(R, Id, Rec) && (Rec.Signature == TEXT("NPC_") || Rec.Signature == TEXT("CREA")) && NvForms::NvReadActor(R, Rec, A, E);
    }
    // InventoryChanges::FindBestArmor @fnv 0x004c8220 / TESActorBase::GetDesirability @fnv 0x005f0d60: desirability = DT + rating x condition factor, where the factor is GetArmorConditionFactor @fnv 0x00646d40
    // (1 above 0.5, else 1 - (0.5 - x); 0.5 = exe data 0x01011588) applied to the item's health. An item with no ExtraHealth (what a base inventory holds) has its base health (FUN_004873d0 = TESHealthForm health), so the
    // condition is the form's health value, as the game passes it. Rating = the DR as the game shows it (xEdit: DNAM DR = int16 / 100; the game's GetArmorRating is not in the decompile: documented).
    float Desire(const NvForms::FArmor& A) { const float H = float(A.HealthOrMaxCondition), Factor = H > 0.5f ? 1.f : 1.f - (0.5f - H); return A.DamageThreshold + A.DamageResist * Factor; }
    bool Covers(const NvForms::FArmor& A, int32 Slot) { return (A.BipedFlags >> Slot) & 1; }   // TESBipedModelForm::HasBipedModel @fnv 0x00480af0 (partMask & (1 << slot))

    // game files listed once (lower-case, '/'): for the "missing" notes
    FCriticalSection GAssetLock;
    TSet<FString> GAssets; int32 GAssetGen = -1;
    bool AssetExists(UNvGameReader& R, FString Path)
    {
        Path.ReplaceInline(TEXT("\\"), TEXT("/")); Path.ToLowerInline();
        FScopeLock L(&GAssetLock);
        if (GAssetGen != R.Generation) { GAssets.Reset(); for (const TCHAR* Pre : {TEXT("meshes/"), TEXT("textures/")}) GAssets.Append(R.ListAssets(Pre)); GAssetGen = R.Generation; }
        return GAssets.Contains(Path);
    }
    FString TexKey(FString P)
    {
        P.TrimStartAndEndInline(); P.ReplaceInline(TEXT("\\"), TEXT("/")); P.ToLowerInline();
        while (P.StartsWith(TEXT("/"))) P.RightChopInline(1);
        if (P.StartsWith(TEXT("data/"))) P.RightChopInline(5);
        if (!P.IsEmpty() && !P.StartsWith(TEXT("textures/"))) P = TEXT("textures/") + P;
        return P;
    }
}

// ================================================================ the look
bool NvBuildLook(UNvGameReader& R, int64 BaseId, const TMap<int64, int32>* Items, const TSet<int64>* Equipped, FNvLook& Out, FString& Error, int32 PlayerLevel, UNvGame* Game, TMap<int64, int64>* Rolls)
{
    using namespace NvForms;
    Out = FNvLook(); Out.Base = BaseId;
    bool bNeedsLive = false;
    const int64 Concrete = ConcreteForm(R, Game, Rolls, bNeedsLive, BaseId, PlayerLevel);
    if (bNeedsLive) { Error = FString::Printf(TEXT("%08X is a leveled actor list: needs a live roll (UNvGame::RollLeveled), none made headless"), uint32(BaseId)); return false; }
    if (Concrete != BaseId && Concrete) Out.Notes.Add(FString::Printf(TEXT("leveled actor %08X -> %08X (RollLeveled at level %d)"), uint32(BaseId), uint32(Concrete), PlayerLevel));
    FActor A;
    if (!ReadActorBase(R, Concrete, A)) { Error = FString::Printf(TEXT("%08X is not an NPC_ / CREA record"), uint32(Concrete)); return false; }
    Out.Base = Concrete; Out.BaseSig = A.Type; Out.EditorId = A.EditorId; Out.Name = A.Name; Out.bCreature = A.IsCreature();

    // Template: traits (race, sex, hair, eyes, head parts) / model / inventory come from the template while the flag says so, down the chain (ACBS template flags: 0x1 traits, 0x40 model + animation, 0x100 inventory)
    auto Walk = [&](uint16 Flag, FActor& Src)
    {
        FActor Cur = A;
        for (int32 D = 0; D < 6 && Cur.Template && (Cur.TemplateFlags & Flag); ++D)
        {
            FActor T;
            if (!ReadActorBase(R, ConcreteForm(R, Game, Rolls, bNeedsLive, Cur.Template, PlayerLevel), T)) break;   // a leveled template needs the live roll: with none the chain stops here
            Cur = T;
        }
        Src = Cur;
    };
    FActor Traits, Model, Inv;
    Walk(0x1, Traits); Walk(0x40, Model); Walk(0x100, Inv);
    if (Game && Concrete == NvPlayerBase && Game->PlayerLook.bSet)
    {   // the player's look as picked in the Reflectron (racesexmenu.cpp edits the player's own TESNPC; FNvPlayerLook in NvGame.h)
        const FNvPlayerLook& L = Game->PlayerLook;
        Traits.Race = L.Race; Traits.ConfigFlags = (Traits.ConfigFlags & ~1u) | (L.bFemale ? 1u : 0u); Traits.Hair = L.Hair; Traits.Eyes = L.Eyes; Traits.HairLength = L.HairLength; Traits.HairColor = L.HairColor;
        Traits.HeadParts = L.HeadParts; Traits.FaceGenGeometrySym = L.Sym; Traits.FaceGenGeometryAsym = L.Asym; Traits.FaceGenTexture = L.Tex;
    }
    if (bNeedsLive) Out.Notes.Add(TEXT("a leveled template needs a live roll: not rolled headless, the chain stops at the leveled entry"));
    if (Traits.FormId != A.FormId) Out.Notes.Add(FString::Printf(TEXT("traits from template %08X"), uint32(Traits.FormId)));
    if (Model.FormId != A.FormId) Out.Notes.Add(FString::Printf(TEXT("model from template %08X"), uint32(Model.FormId)));
    if (Inv.FormId != A.FormId) Out.Notes.Add(FString::Printf(TEXT("inventory from template %08X"), uint32(Inv.FormId)));

    Out.bFemale = !Out.bCreature && (Traits.ConfigFlags & 1);
    Out.Race = Traits.Race;
    Out.Skeleton = NvMeshPath(Model.Models[0].Path);
    TArray<float> FaceSym, FaceAsym, FaceTex;                                          // FaceGen coordinates (NPCs)
    TArray<FNvPart> Slots[20];
    auto Part = [&](int32 Slot, const FString& Label, const FString& Path, int64 Source) -> FNvPart&
    {
        TArray<FNvPart>& L = Slot >= 0 && Slot < 20 ? Slots[Slot] : Slots[SlotHead];
        FNvPart& P = L.AddDefaulted_GetRef();
        P.Slot = Slot; P.Label = Label; P.Model = NvMeshPath(Path); P.Source = Source;
        if ((Slot >= 0 && Slot <= 1) || (Slot >= 9 && Slot <= 14) || Slot == 16) P.RigidBone = TEXT("Bip01 Head");   // head parts, hair, headband, hat, glasses, nose ring, earrings, mask, mouth object
        return P;
    };

    if (Out.bCreature)
    {
        Out.Scale = Traits.BaseScale > 0 ? Traits.BaseScale : 1.f;
        if (Out.Skeleton.IsEmpty()) { Error = TEXT("creature without a skeleton model"); return false; }
        int32 Cut = INDEX_NONE; Out.Skeleton.FindLastChar(TEXT('\\'), Cut);
        const FString Folder = Cut > 0 ? Out.Skeleton.Left(Cut + 1) : FString();
        int32 N = 0;
        for (const FString& Z : Model.ModelList)                                         // NIFZ: the creature's body models (a bare file name = next to the skeleton)
        {
            FString Path = Z; Path.ReplaceInline(TEXT("/"), TEXT("\\")); Path.TrimStartAndEndInline();
            if (Path.IsEmpty() || Path.EndsWith(TEXT("\\"))) continue;                  // NIFZ has empty entries (a folder, no file)
            if (!Path.Contains(TEXT("\\"))) Path = Folder + Path;
            Part(-1, FString::Printf(TEXT("creature body %d"), N++), Path, Model.FormId);
        }
        if (N == 0) Out.Notes.Add(TEXT("CREA has no NIFZ model list: skeleton only"));
    }
    else
    {
        if (Out.Skeleton.IsEmpty()) { Error = TEXT("NPC_ has no skeleton model (MODL): no default skeleton is invented"); return false; }
        const int32 Sex = Out.bFemale ? 1 : 0;
        FRace Race; { FNvRecord Rc; FString E; if (!(ReadRec(R, Traits.Race, Rc) && NvReadRace(R, Rc, Race, E))) Out.Notes.Add(FString::Printf(TEXT("race %08X not read"), uint32(Traits.Race))); }
        const float RaceH = Race.Height[Sex] > 0 ? Race.Height[Sex] : 1.f;
        Out.Scale = Traits.Height > 0 ? Traits.Height : RaceH;     // src: TESObjectREFR::GetScale 0x00567400 (ref scale x TESNPC height at +0x1f4), TESNPC::InitItem tesnpc.cpp (height 0 -> GetDefaultHeight 0x006041d0 = the race's); NAM6 is the whole height, not a factor on the race's
        auto Parts = [&](const TArray<FRace::FPart>& L, bool bHead)
        {
            for (const FRace::FPart& P : L)
            {
                if (P.Model.Path.IsEmpty()) continue;
                if (bHead) { FNvPart& X = Part(SlotHead, FString::Printf(TEXT("head part %u"), P.Index), P.Model.Path, Race.FormId); if (P.Index == 6 || P.Index == 7) X.Label = TEXT("eye");   /* src: doc xEdit wbHeadPartIndexEnum (6 left eye, 7 right eye), not the file name */ }
                else
                {
                    const int32 Slot = P.Index == 0 ? SlotBody : P.Index == 1 ? SlotLeftHand : P.Index == 2 ? SlotRightHand : -1;
                    if (Slot < 0) continue;
                    FNvPart& X = Part(Slot, BipedSlotName[Slot], P.Model.Path, Race.FormId); X.TexOverride = P.Icon;
                }
            }
        };
        Parts(Race.BodyParts[Sex].Num() ? Race.BodyParts[Sex] : Race.BodyParts[0], false);
        Parts(Race.HeadParts[Sex].Num() ? Race.HeadParts[Sex] : Race.HeadParts[0], true);
        // port: 0x006558b0 CreateEyeGeometry part: the eyes' texture = the EYES form's ("Textures\%s"), with no EYES form Textures\Characters\Eyes\EyeDefault.dds
        {
            FNvRecord Rc; FCharPart Ey; FString E; FString Tex = TEXT("Characters\\Eyes\\EyeDefault.dds");
            if (Traits.Eyes && ReadRec(R, Traits.Eyes, Rc) && NvReadCharPart(R, Rc, Ey, E) && !Ey.Icon.IsEmpty()) Tex = Ey.Icon;
            for (FNvPart& P : Slots[SlotHead]) if (P.Label == TEXT("eye")) { P.TexOverride = Tex; P.bOverride = true; }
        }
        // the NPC's own head parts (eyebrows, beards...)
        for (int64 H : Traits.HeadParts)
        {
            FNvRecord Rc; FCharPart Hp; FString E;
            if (ReadRec(R, H, Rc) && NvReadCharPart(R, Rc, Hp, E) && !Hp.Models[0].Path.IsEmpty())
            {   // port: 0x00654720 BuildCharacterParts part (the accessories loop, bsfacegenmanager.cpp:4421): each head part is named "FaceGenAccessory" (exe 0x010657e4);
                //   ApplyFaceGenTextures 0x00655fa0 then gives "FaceGenHair*" and "FaceGenAccessory" children the same hair colour (+0x84, the hair shader's HairTint).
                //   The eyebrow / beard files carry the hair's own shader flags (82040101 / 1) and vertex colours (Faces check), so they draw with the hair shader too.
                FNvPart& P = Part(SlotHead, TEXT("head part (NPC)"), Hp.Models[0].Path, H); P.TexOverride = Hp.Icon;
                const FColor Hc = Traits.HairColor.A || Traits.HairColor.R || Traits.HairColor.G || Traits.HairColor.B ? FColor(Traits.HairColor.R, Traits.HairColor.G, Traits.HairColor.B, 255) : FColor::White;
                P.Tint = FLinearColor(Hc.R / 255.f, Hc.G / 255.f, Hc.B / 255.f, 1.f);
            }
        }
        // hair (slot 1): the NPC's, else the race's default; colour = the NPC's hair colour
        const int64 HairId = Traits.Hair ? Traits.Hair : Race.DefaultHair[Sex];
        if (HairId)
        {
            FNvRecord Rc; FCharPart Hr; FString E;
            if (ReadRec(R, HairId, Rc) && NvReadCharPart(R, Rc, Hr, E) && !Hr.Models[0].Path.IsEmpty())
            {
                FNvPart& P = Part(SlotHair, TEXT("hair"), Hr.Models[0].Path, HairId);
                P.TexOverride = Hr.Icon; P.bOverride = !Hr.Icon.IsEmpty();
                // the hair shader's HairTint: the HCLR bytes / 255 as they are (game colour, no sRGB step; BSFaceGenManager 0x00655fa0, bsfacegenmanager.cpp:1265). The material takes it to UE linear.
                const FColor Hc = Traits.HairColor.A || Traits.HairColor.R || Traits.HairColor.G || Traits.HairColor.B ? FColor(Traits.HairColor.R, Traits.HairColor.G, Traits.HairColor.B, 255) : FColor::White;
                P.Tint = FLinearColor(Hc.R / 255.f, Hc.G / 255.f, Hc.B / 255.f, 1.f);
            }
        }
        // FaceGen coordinates: race mean for the sex + the NPC's own (TESNPC::GetFaceGenCoords 0x00603ad0)
        FaceSym = NvFaceCoords(Race.FaceGen[Sex].GeometrySym, Traits.FaceGenGeometrySym); FaceAsym = NvFaceCoords(Race.FaceGen[Sex].GeometryAsym, Traits.FaceGenGeometryAsym);
        FaceTex = NvFaceCoords(Race.FaceGen[Sex].Texture, Traits.FaceGenTexture);
        if (FParse::Param(FCommandLine::Get(), TEXT("NvNoFaceGen"))) { FaceSym.Reset(); FaceAsym.Reset(); FaceTex.Reset(); }   // test switch: the race's plain head (to tell a FaceGen fault from another one)
        Out.Notes.Add(FString::Printf(TEXT("FaceGen: %d + %d shape and %d texture coordinates (race mean + NPC)"), FaceSym.Num(), FaceAsym.Num(), FaceTex.Num()));
    }

    // ---- what it carries (in the order of the actor's list: the base list's order, then anything added, by form id; the game's picks scan the list in order and keep the first best)
    TArray<TPair<int64, int32>> Ordered; TMap<int64, int32> Inventory;
    auto InOrdered = [&](int64 K) { return Ordered.ContainsByPredicate([&](const TPair<int64, int32>& O) { return O.Key == K; }); };
    if (Items)
    {
        Inventory = *Items;
        for (const FItem& I : Inv.Items) if (const int32* C = Inventory.Find(I.Item)) if (!InOrdered(I.Item)) Ordered.Add({I.Item, *C});
        TArray<int64> Rest; for (const TPair<int64, int32>& It : Inventory) if (!InOrdered(It.Key)) Rest.Add(It.Key);
        Rest.Sort(); for (int64 K : Rest) Ordered.Add({K, Inventory[K]});
    }
    else
    {
        for (const FItem& I : Inv.Items) Inventory.FindOrAdd(I.Item) += FMath::Max(1, I.Count);
        for (const FItem& I : Inv.Items) if (!InOrdered(I.Item)) Ordered.Add({I.Item, Inventory[I.Item]});
    }
    TMap<int64, FArmor> Armors; TArray<int64> WeaponIds; TMap<int64, FWeapon> Weapons; TMap<int64, int32> Have;   // Have: concrete item -> count (ammo is looked up here)
    for (const TPair<int64, int32>& It : Ordered)
    {
        if (It.Value <= 0) continue;
        bool bLive = false; const int64 Item = ConcreteForm(R, Game, Rolls, bLive, It.Key, PlayerLevel);
        if (bLive) { Out.Notes.Add(FString::Printf(TEXT("inventory entry %08X is a leveled list: needs a live roll (not rolled headless)"), uint32(It.Key))); continue; }
        FNvRecord Rc; if (!ReadRec(R, Item, Rc)) continue;
        Have.FindOrAdd(Item) += It.Value;
        FString E;
        if (Rc.Signature == TEXT("ARMO")) { FArmor Ar; if (NvReadArmor(R, Rc, Ar, E)) Armors.Add(Item, MoveTemp(Ar)); }
        else if (Rc.Signature == TEXT("WEAP")) { FWeapon W; if (NvReadWeapon(R, Rc, W, E) && !WeaponIds.Contains(Item)) { WeaponIds.Add(Item); Weapons.Add(Item, MoveTemp(W)); } }
    }
    // GetBestWeapon = InventoryChanges::SelectBestWeapon @fnv 0x004c7400 (inventorychanges.cpp): scans WEAP items, any combat weapon type (kind 6), keeps those that are usable (an item with health left, and when the weapon
    // names an ammo, one in the inventory: "found && !ammoItem -> unusable") and takes the highest ComputeWeaponDamage score (strict >, so the first of equal scores). That score is a damage-per-second formula over
    // a dozen game settings (CalculateWeaponDamage @fnv 0x00645380) whose names are not in the decompile; it is NOT ported (registered as unproven): the first usable weapon in the list is taken, which is the game's own
    // tie rule with every score equal. Actor_CanUseWeapon (strength / skill checks) is not ported either.
    for (int64 Wid : WeaponIds)
    {
        const FWeapon& W = Weapons[Wid];
        if (W.Models[0].Path.IsEmpty() || (W.HasData && W.Health <= 0)) continue;
        if (W.Ammo)
        {
            bool bAmmo = Have.Contains(W.Ammo);
            if (!bAmmo) { FNvRecord Ar; FFormList L; FString E; if (ReadRec(R, W.Ammo, Ar) && Ar.Signature == TEXT("FLST") && NvReadFormList(R, Ar, L, E)) for (int64 F : L.Forms) bAmmo |= Have.Contains(F); }
            if (!bAmmo) continue;
        }
        Out.Weapon = Wid; Out.WeaponModel = NvMeshPath(W.Models[0].Path); Out.WeaponAnim = NvWeaponAnimOf(W.Dnam.AnimationType);
        break;
    }

    // ---- what it wears
    TArray<int64> Worn;                                                                // in equip order
    if (Equipped)   // the worn set (once InitDefaultWorn has run it is used even when empty: nothing worn)
    {
        for (int64 Id : *Equipped) if (Armors.Contains(Id)) Worn.Add(Id);
        Worn.Sort([&](int64 A_, int64 B_) { return FMath::CountTrailingZeros(Armors[A_].BipedFlags | 0x80000000u) < FMath::CountTrailingZeros(Armors[B_].BipedFlags | 0x80000000u); });
    }
    else
    {
        // TESNPC default equipment (@fnv tesnpc.cpp ~0x00606... "EquipBestItems"): for each biped slot the best armour that covers it (TESContainer::FindBestArmor @fnv 0x004829c0:
        // highest desirability), unless the body armour already covers the slot or it is already worn; an item that also covers the body slot is only worn as the body armour.
        const FArmor* Body = nullptr;
        for (int32 Slot = 0; Slot < 20; ++Slot)
        {
            int64 BestId = 0; float Best = -3.4e38f;
            for (const TPair<int64, FArmor>& It : Armors) if (Covers(It.Value, Slot) && Desire(It.Value) > Best) { Best = Desire(It.Value); BestId = It.Key; }
            if (!BestId) continue;
            const FArmor& Ar = Armors[BestId];
            if ((Body && Covers(*Body, Slot)) || Worn.Contains(BestId)) continue;
            if (Slot == SlotBody) Body = &Ar;
            else if (Covers(Ar, SlotBody)) continue;
            Worn.Add(BestId);
        }
    }
    // BipedAnim::SetBipedObject @fnv 0x004ab... : a worn form clears every slot it covers (the race's parts included) and puts its model in the first slot it covers
    auto Wear = [&](const FArmor& Ar, int64 Id, const FString& Label)
    {
        const FModel& Mo = Out.bFemale && !Ar.Models[2].Path.IsEmpty() ? Ar.Models[2] : Ar.Models[0]; const FString Path = Mo.Path;
        int32 First = -1;
        for (int32 Slot = 0; Slot < 20; ++Slot) if (Covers(Ar, Slot)) { Slots[Slot].Reset(); if (First < 0) First = Slot; }
        if (First < 0) return;
        if (!Path.IsEmpty()) { FNvPart& P = Part(First, Label, Path, Id); P.bOverride = false; for (const FAltTex& A : Mo.Alt) P.Swaps.Add({A.Name, A.Index, A.Texture}); }   // alternate textures: TESModelTextureSwap::ApplyTextureSwaps 0x0048afe0
        for (int32 Slot = 0; Slot < 20; ++Slot) if (Covers(Ar, Slot) && !Out.ArmorInSlot[Slot]) Out.ArmorInSlot[Slot] = Id;
    };
    for (int64 Id : Worn)
    {
        const FArmor& Ar = Armors[Id];
        Wear(Ar, Id, FString::Printf(TEXT("armor: %s"), Ar.Name.IsEmpty() ? *Ar.EditorId : *Ar.Name));
        if (Ar.BipedList)                                                                // BIPL: a list of armour addons, each with its own model and slots
        {
            FNvRecord Rc; FFormList L; FString E;
            if (ReadRec(R, Ar.BipedList, Rc) && NvReadFormList(R, Rc, L, E))
                for (int64 F : L.Forms)
                {
                    FNvRecord Fr; FArmor Add;
                    if (ReadRec(R, F, Fr) && (Fr.Signature == TEXT("ARMA") || Fr.Signature == TEXT("ARMO")) && NvReadArmor(R, Fr, Add, E)) Wear(Add, F, FString::Printf(TEXT("addon: %s"), *Add.EditorId));
                }
        }
    }
    { const bool bHatOn = Out.ArmorInSlot[9] || Out.ArmorInSlot[10]; for (FNvPart& P : Slots[SlotHair]) P.HideShape = bHatOn ? TEXT("NoHat") : TEXT("Hat"); }   // a hat worn: the hair's "Hat" shape (fits under it), else its "NoHat" shape
    for (int32 Slot = 0; Slot < 20; ++Slot) Out.Parts.Append(Slots[Slot]);
    for (FNvPart& P : Out.Parts) P.bMissing = P.Model.IsEmpty() || !AssetExists(R, P.Model);
    // a part with an .egm next to its model takes the head shape (ModelLoader head load, modelloader.cpp ~12790: each biped slot's FaceGen model; BSFaceGenManager 0x00652510 applies it to every geometry that carries the FaceGen model)
    //   hair: its two shape files (NvEgmPath; BuildHairFaceGenNodes 0x00655320 tries part 0's file, then the plain name)
    if (FaceSym.Num() || FaceAsym.Num()) for (FNvPart& P : Out.Parts) if (!P.bMissing && (AssetExists(R, NvEgmPath(P.Model, -1)) || (P.Label == TEXT("hair") && AssetExists(R, NvEgmPath(P.Model, 0))))) { P.FaceSym = FaceSym; P.FaceAsym = FaceAsym; }
    if (FaceTex.Num()) for (FNvPart& P : Out.Parts) if (!P.bMissing && AssetExists(R, FPaths::ChangeExtension(P.Model, TEXT("egt")))) P.FaceTex = FaceTex;   // the texture coordinates: the same FaceGen model, its .egt (0x0065b410)
    return true;
}

// ================================================================ UE side: skinned meshes
UNvActorCache* UNvActorCache::Get()
{
    static UNvActorCache* C = nullptr;
    if (!C) { C = NewObject<UNvActorCache>(GetTransientPackageAsObject(), NAME_None, RF_Transient); C->AddToRoot(); }
    return C;
}

#if WITH_EDITOR
namespace
{
    // game model-space transform -> UE (y mirrored on both sides: axes x, -y, z), cm (as the old DovahWorld.cpp UeXf)
    FTransform NvUeXf(const FNifXf& X)
    {
        auto Ue = [](const FVector3f& V) { return FVector(V.X, -V.Y, V.Z); };
        return FTransform(FMatrix(Ue(X.X), -Ue(X.Y), Ue(X.Z), Ue(X.T) * NvUnitCm));
    }

    UMaterialInterface* ParentFor(bool bMasked, bool bBlend, bool bTwoSided, bool bAdd = false)
    {
        UMaterialInterface* P = NvMaterialParent(bMasked ? ENvLook::Masked : bBlend ? (bAdd ? ENvLook::Additive : ENvLook::Blend) : ENvLook::Opaque, bTwoSided);
        // NvMaterialParent enables skeletal usage before compiling; SetMaterialUsage cannot add it during -game.
        return P;
    }

    // The FaceGen parts: the race's head parts (head, ears, mouth, teeth, tongue: BuildCharacterParts 0x00654720 parts 0..5), the eyes (CreateEyeGeometry 0x006558b0), the NPC's
    // head parts (the accessories loop of 0x00654720) and the hair (BuildHairFaceGenNodes 0x00655320): every shape without a skin gets SetRotate / SetLocalRotation(MakeYRotation(-pi/2))
    // with its own translation and goes under the head's FaceGen node (on Bip01 Head).
    // Left out: the teeth's alpha property (parts 3 / 4: BSFaceGenManager_GetHairTeethAlphaProperty), the head / ears material name, the low-LOD head file.
    bool NvFaceGenPart(const FNvPart& P) { return P.Label == TEXT("hair") || P.Label == TEXT("eye") || P.Label.StartsWith(TEXT("head part")); }
    // Where a rigid part's points are placed before they are bound to its bone: a FaceGen part as above; hats and other rigid parts: the head bone's spot, no turn
    // (not read: U_HairHat); weapons hang on the bone itself (its turn included).
    FTransform PartFrame(const FNvSkeleton& Sk, const FNvPart& P)
    {
        const int32 B = P.RigidBone.IsEmpty() ? INDEX_NONE : Sk.BoneOf(P.RigidBone);
        if (B == INDEX_NONE) return FTransform::Identity;
        if (NvFaceGenPart(P))
        {   // port: 0x00655320 BuildHairFaceGenNodes part + 0x00654720 BuildCharacterParts part + 0x006558b0 CreateEyeGeometry part: a shape with no skin gets SetRotate(MakeYRotation(-1.5707964)), its own translation kept, under the head's
            //   FaceGen node (on Bip01 Head). MakeYRotation(a) = [[c,0,-s],[0,1,0],[s,0,c]] (NiMatrix3, 0x0043f850): with a = -pi/2 a point (x, y, z) goes to (z, y, -x);
            //   y is not mixed, so the game -> UE y mirror leaves it the same. Left out: the hair EGM morphs (the face shape) and ApplyHairMorph (the hair length).
            const FMatrix Rot(FPlane(0, 0, -1, 0), FPlane(0, 1, 0, 0), FPlane(1, 0, 0, 0), FPlane(0, 0, 0, 1));   // rows: where x, y, z go
            const FTransform Frame = FTransform(Rot) * Sk.ModelUE[B];
            UE_LOG(LogNvActors, Display, TEXT("NV_HAIR %s: head bone rest %s at %s; the hair's turn in the body %s (spot only gave none); tint %s, texture %s"), *P.Model, *Sk.ModelUE[B].Rotator().ToString(), *Sk.ModelUE[B].GetLocation().ToString(), *Frame.Rotator().ToString(), *P.Tint.ToString(), *P.TexOverride);
            return Frame;
        }
        if (P.Label.EndsWith(TEXT(" @prn"))) return Sk.ModelUE[B];          // AttachFaceGenNode 0x004ae250: identity under the Prn node = the node's whole rest place
        return FTransform(Sk.ModelUE[B].GetLocation());
    }

    // One USkeletalMesh for one nif on one skeleton. Skinned parts: points re-skinned from the part's own bind pose to the skeleton's rest pose (so every part shares the lead's bones exactly);
    // rigid parts (weapons, hats, hair on a head node): bound to RigidBone (or the nearest named ancestor in the file), placed by RigidFrame (the bone's rest transform for a weapon).
    USkeletalMesh* MakeSkin(UNvGameReader& Reader, const FNvSkeleton& Sk, const FNvPart& P, const FString& RigidBone, const FTransform& RigidFrame, FString& Why)
    {
        UNvActorCache* Cache = UNvActorCache::Get();
        FString Key = FString::Printf(TEXT("v14|%s|%s|%s|%d|%s|%s|%s|%s"), *P.Model, *Sk.Path, *P.TexOverride, P.bOverride, *P.Tint.ToString(), *RigidBone, *P.HideShape, *RigidFrame.ToString());   // the frame places the points
        for (const FNvSwap& W : P.Swaps) Key += FString::Printf(TEXT("|%d:%s:%llx"), W.Index, *W.Shape, uint64(W.TextureSet));
        if (P.FaceSym.Num() || P.FaceAsym.Num()) Key += FString::Printf(TEXT("|face%08x%08x"), FCrc::MemCrc32(P.FaceSym.GetData(), P.FaceSym.Num() * 4), FCrc::MemCrc32(P.FaceAsym.GetData(), P.FaceAsym.Num() * 4));
        if (P.FaceTex.Num()) Key += FString::Printf(TEXT("|tex%08x"), FCrc::MemCrc32(P.FaceTex.GetData(), P.FaceTex.Num() * 4));
        if (TObjectPtr<USkeletalMesh>* H = Cache->Skins.Find(Key)) return *H;
        Cache->Skins.Add(Key, nullptr);
        TArray<uint8> Bytes; FNif N;
        if (!Reader.ReadAsset(P.Model, Bytes, Why) || !N.Parse(Bytes, Why)) return nullptr;
        if (P.FaceSym.Num() || P.FaceAsym.Num())                                                // FaceGen head shape: BSFaceGenModel::ApplyMorphs 0x0065a970 on each shape of the part, vertex by vertex from 0 (a skinned head: its bind-pose points, before skinning)
        {
            // port: 0x00655320 BuildHairFaceGenNodes part + 0x00659ce0 BSFaceGenModel::LoadModelMesh part: hair is two FaceGen models on one file. Part 0: "<hair>NoHat.egm" on the
            //   shape named "NoHat" (or the file's only shape); that file missing: "<hair>.egm" on the first shape. Part 1: "<hair>Hat.egm" on the shape named "Hat".
            //   Each then takes ApplyFaceGenMorphs with the NPC's coordinates (0x0065a970, the same as the head). Was: only "<hair>.egm" was tried, no hair has one, so the
            //   hair kept the default head's shape and the morphed scalp / forehead came through it (ScreenShot00043 / 00053, 2026-11-20).
            //   Left out: ApplyHairMorph 0x00653470 (hair length: it needs the hair's .tri, BuildTriPathAndSet 0x006536d0; Fallout - Meshes.bsa holds no hair .tri);
            //   a hair shape with any other name is not attached by the game at all, here it is drawn unmorphed.
            const bool bHair = P.Label == TEXT("hair"); int32 Drawn = 0; for (const FNifShape& S : N.Shapes) Drawn += S.Pos.Num() > 0;
            TMap<FString, TSharedPtr<FNvEgm>> Egms;
            for (FNifShape& S : N.Shapes)
            {
                if (!S.Pos.Num()) continue;
                int32 Part = -1;
                if (bHair) { if (S.Name.Equals(TEXT("Hat"), ESearchCase::IgnoreCase)) Part = 1; else if (Drawn == 1 || S.Name.Equals(TEXT("NoHat"), ESearchCase::IgnoreCase)) Part = 0; else continue; }
                FString Path = NvEgmPath(P.Model, Part);
                if (Part == 0 && !AssetExists(Reader, Path)) Path = NvEgmPath(P.Model, -1);
                TSharedPtr<FNvEgm>& E = Egms.FindOrAdd(Path);
                if (!E)
                {
                    E = MakeShared<FNvEgm>(); TArray<uint8> EgmBytes; FString EgmError;
                    if (!Reader.ReadAsset(Path, EgmBytes, EgmError) || !E->Parse(EgmBytes, EgmError)) { UE_LOG(LogNvActors, Warning, TEXT("FaceGen egm not applied model=%s file=%s: %s"), *P.Model, *Path, *EgmError); *E = FNvEgm(); }
                }
                // the morph moves the shape's own points (ApplyMorphs works on the geometry's vertex buffer): an unskinned shape's points were baked through the file's
                //   transforms (S.At) by our reader, so they go back to the shape's own space for the morph (the same un-bake as the FaceGen placement below)
                const float A2[3] = { S.At.X.SizeSquared(), S.At.Y.SizeSquared(), S.At.Z.SizeSquared() };
                const bool bOwn = !S.bSkinned && A2[0] > 1e-12f && A2[1] > 1e-12f && A2[2] > 1e-12f;
                if (bOwn) for (FVector3f& V : S.Pos) { const FVector3f D = V - S.At.T; V = FVector3f(FVector3f::DotProduct(D, S.At.X) / A2[0], FVector3f::DotProduct(D, S.At.Y) / A2[1], FVector3f::DotProduct(D, S.At.Z) / A2[2]); }
                const int32 Used = E->Apply(P.FaceSym, P.FaceAsym, S.Pos);
                if (bOwn) for (FVector3f& V : S.Pos) V = S.At.T + S.At.X * V.X + S.At.Y * V.Y + S.At.Z * V.Z;
                if (bHair) UE_LOG(LogNvActors, Display, TEXT("NV_HAIREGM %s shape %s: %s, %d points (file %d), %d modes used"), *P.Model, *S.Name, *Path, S.Pos.Num(), E->Vertices, Used);
            }
        }
        // port: 0x00655fa0 ApplyFaceGenTextures part: head parts 0 and 1 take the skin shader (0xe) with FaceGenMap0 = the base modulation (0x0065b410 with General:uiEGTClampSize)
        //   and FaceGenMap1 = the detail: the default one, since no age detail file exists (U_FaceTexture). Parts 2..5 make a base modulation too but their shader (1) never gets it: skipped.
        //   Left out: the normal swap (only with a detail file), shine 4.0 (no UE specular port), the _sk map (U_FaceTexture).
        UTexture2D* BaseMod = nullptr;
        if (P.FaceTex.Num() && (P.Label == TEXT("head part 0") || P.Label == TEXT("head part 1")))
        {
            static TMap<FString, TSharedPtr<FNvEgt>> Egts;   // game thread; a few files (male / female head, ears), ~10 MB each
            TSharedPtr<FNvEgt>& E = Egts.FindOrAdd(P.Model.ToLower() + TEXT("|2"));   // |2: bump when FNvEgt::Parse changes (a live patch keeps this cache)
            if (!E) { E = MakeShared<FNvEgt>(); TArray<uint8> B; FString Er; if (!Reader.ReadAsset(FPaths::ChangeExtension(P.Model, TEXT("egt")), B, Er) || !E->Parse(B, Er)) UE_LOG(LogNvActors, Warning, TEXT("FaceGen egt not read model=%s: %s"), *P.Model, *Er); }
            TArray<FColor> Px;
            if (E->BaseMod(P.FaceTex, 30, Px))   // src: General:uiEGTClampSize g_011d5a50 default 30 (global_object_initializers.cpp:7016; in no game .ini)
            {
                BaseMod = UTexture2D::CreateTransient(E->Cols, E->Rows, PF_B8G8R8A8, NAME_None, MakeArrayView<const uint8>(reinterpret_cast<const uint8*>(Px.GetData()), Px.Num() * 4));
                if (BaseMod) { BaseMod->SRGB = false; BaseMod->Filter = TF_Bilinear; BaseMod->NeverStream = true; BaseMod->UpdateResource(); }   // game: a plain byte picture, read as it is; the material instance keeps it alive
            }
        }
        if (NvFaceGenPart(P))
            for (FNifShape& S : N.Shapes)
                if (!S.bSkinned)
                {   // port: 0x00655320 BuildHairFaceGenNodes part (+ the same step in BuildCharacterParts 0x00654720 and CreateEyeGeometry 0x006558b0): the shape leaves its file: its own rotation is replaced by MakeYRotation(-pi/2) (SetRotate), its own translation and scale
                    //   are kept, the file's parent nodes are dropped. Our reader baked the file's transforms into Pos (S.At), so they are undone here and the point is put where
                    //   PartFrame's Rot (the same Y turn) lands it on Own.T: q = Rot^-1(Own.T) + scale x local, Rot^-1 (x, y, z) = (-z, y, x). Measured before (play.log 2026-11-15 08:11):
                    //   HairBun's points sat 22 cm in front of the face and down to the chin, HairWavy (no own turn) on top of the head.
                    const float S2[3] = { S.At.X.SizeSquared(), S.At.Y.SizeSquared(), S.At.Z.SizeSquared() };
                    if (S2[0] < 1e-12f || S2[1] < 1e-12f || S2[2] < 1e-12f) continue;
                    auto Local = [&](const FVector3f& V) { return FVector3f(FVector3f::DotProduct(V, S.At.X) / S2[0], FVector3f::DotProduct(V, S.At.Y) / S2[1], FVector3f::DotProduct(V, S.At.Z) / S2[2]); };
                    const float Sc = S.Own.X.Size(); const FVector3f Spot(-S.Own.T.Z, S.Own.T.Y, S.Own.T.X);
                    for (FVector3f& V : S.Pos) V = Spot + Local(V - S.At.T) * Sc;
                    for (FVector3f& V : S.Normal) V = Local(V).GetSafeNormal();
                }
        FNvSwapCount SwapCount; const TMap<int32, FNvSwapTex> Swap = P.Swaps.Num() ? NvResolveSwaps(Reader, N, P.Swaps, SwapCount) : TMap<int32, FNvSwapTex>();   // src: TESModelTextureSwap 0x0048b130 (see NvResolveSwaps)
        TArray<FName> Names = Sk.Names; TArray<int32> Parents; TArray<FTransform> Model = Sk.ModelUE;
        for (const FNif::FBone& B : Sk.Bones) Parents.Add(B.Parent);
        auto Use = [&P](const FNifShape& S) { return S.Pos.Num() > 0 && S.Index.Num() >= 3 && (!S.Shader.IsEmpty() || S.Textures.Num() > 0) && !S.Name.Contains(TEXT("Bounding")) && (P.HideShape.IsEmpty() || !S.Name.Equals(P.HideShape, ESearchCase::IgnoreCase)); };
        FMeshDescription MD;
        FSkeletalMeshAttributes SkAttr(MD); SkAttr.Register();
        FStaticMeshAttributes Attr(MD);
        auto VPos = Attr.GetVertexPositions(); auto VNrm = Attr.GetVertexInstanceNormals(); auto VTan = Attr.GetVertexInstanceTangents(); auto VSign = Attr.GetVertexInstanceBinormalSigns();
        auto VUV = Attr.GetVertexInstanceUVs(); auto VCol = Attr.GetVertexInstanceColors(); auto Slot = Attr.GetPolygonGroupMaterialSlotNames();
        FSkinWeightsVertexAttributesRef SW = SkAttr.GetVertexSkinWeights();
        FNvTri FaceTri; TArray<uint8> TriBytes; FString TriError;
        if (Reader.ReadAsset(FPaths::ChangeExtension(P.Model,TEXT("tri")),TriBytes,TriError) && FaceTri.Parse(TriBytes,TriError))
            for (const auto& Morph : FaceTri.Morphs) SkAttr.RegisterMorphTargetAttribute(Morph.Key,false);
        TArray<UMaterialInterface*> Mats; TArray<FName> SlotNames; int32 Skinned = 0, Rigid = 0;
        for (const FNifShape& S : N.Shapes)
        {
            const FNvSwapTex* Sw = Swap.Find(int32(&S - N.Shapes.GetData()));
            if (!Use(S) || (Sw && Sw->bHide)) continue;
            // bones this shape is bound to
            TArray<int32> BoneIdx; TArray<FTransform> Delta;
            const bool bSkin = S.bSkinned && S.Bones.Num() > 0 && S.SkinBone.Num() == S.Pos.Num() * 4 && S.SkinWeight.Num() == S.Pos.Num() * 4 && S.BoneAt.Num() == S.Bones.Num();
            int32 RigidIdx = 0;
            if (bSkin)
            {
                for (int32 b = 0; b < S.Bones.Num(); ++b)
                {
                    const FTransform Bind = NvUeXf(S.BoneAt[b]);
                    int32 I = Sk.BoneOf(S.Bones[b]);
                    if (I == INDEX_NONE)                                                 // a bone the skeleton lacks: added on the root at its bind spot, points stay where they are
                    {
                        const FName Nm(*S.Bones[b]); I = Names.IndexOfByKey(Nm);
                        if (I == INDEX_NONE) { I = Names.Num(); Names.Add(Nm); Parents.Add(0); Model.Add(Bind); }
                        BoneIdx.Add(I); Delta.Add(FTransform::Identity);
                    }
                    else { BoneIdx.Add(I); Delta.Add(Bind.Inverse() * Sk.ModelUE[I]); }   // bind pose -> rest pose
                }
                ++Skinned;
            }
            else
            {
                if (!RigidBone.IsEmpty()) RigidIdx = FMath::Max(0, Sk.BoneOf(RigidBone));
                else for (int32 u = S.Up.Num() - 1; u >= 0; --u) { const int32 I = Sk.BoneOf(S.Up[u]); if (I != INDEX_NONE) { RigidIdx = I; break; } }
                ++Rigid;
            }
            // material
            // port: 0x00654720 BuildCharacterParts part: parts 3 / 4 (lower / upper teeth) lose their own NiAlphaProperty and get the FaceGen manager's
            //   (BSFaceGenManager_GetHairTeethAlphaProperty 0x00655270, made at bsfacegenmanager.cpp:1698: test on (flag 0x200), test mode 4, reference 100, no blend)
            const bool bTeeth = P.Label == TEXT("head part 3") || P.Label == TEXT("head part 4");
            const uint32 AlFlags = bTeeth ? 0x200u : uint32(S.AlphaFlags); const bool bAl = bTeeth || S.bAlpha; const int32 AlRef = bTeeth ? 100 : int32(S.AlphaThreshold);
            // src: NiAlphaProperty flags: bit 0 blend, bits 1-4 / 5-8 source / destination factor, bit 9 test, bits 10-12 test mode (4 = GREATER), then the threshold byte.
            //   Blend and test can both be on. Hair (hairpompadour.nif NoHat: flags 4845 = blend SRC_ALPHA / INV_SRC_ALPHA + test GREATER, threshold 0): the test only
            //   drops alpha 0 and the game blends the rest, with depth writes (so nearer hair hides farther hair).
            //   UE side (no steps to copy): a UE blend writes no depth, so a blended hair drew its back layers over the front (hairmessy02f, ScreenShot00099); a cut at
            //   threshold 0 drew every texel with alpha over 0 solid (a hard straight hairline, ScreenShot00095). Stand-in: a cut-out at half alpha (128), the middle of
            //   the game's blend, which keeps strand-shaped edges and the depth order. match: Saved\Screenshots\reflectron-hairline-fix-2026-11-20.png (not next to a
            //   real-game shot yet). Left out: the soft edge itself (needs depth-sorted blending).
            //   The same stand-in for a hair with blend and no test (hairmessy02f.nif: flags 4333): as a UE blend its outer layer drew over the inner one (ScreenShot00099).
            const bool bBlendOn = bAl && (AlFlags & 0x1), bTestOn = bAl && (AlFlags & 0x200);
            const bool bSoftCut = bBlendOn && ((bTestOn && AlRef == 0 && ((AlFlags >> 10) & 7) == 4) || (!bTestOn && P.Label == TEXT("hair")));
            const bool bTest = bTestOn || bSoftCut, bBlend = bBlendOn && !bTest; const int32 CutRef = bSoftCut ? 128 : AlRef;
            const bool bAdd = bBlend && ((AlFlags >> 5) & 0xF) == 0;   // src: NiAlphaProperty destination factor (bits 5-8) 0 = ONE: additive (glare, button glows: flags 4109)
            const TArray<FString>& Tex = Sw ? Sw->Tex : S.Textures;
            FString Diffuse = Tex.Num() > 0 ? Tex[0] : FString(), Normal = Tex.Num() > 1 ? Tex[1] : FString();
            if (!P.TexOverride.IsEmpty() && (P.bOverride || Diffuse.IsEmpty())) Diffuse = P.TexOverride;
            const FString MKey = FString::Printf(TEXT("m5|%d%d%d%d%d|%s|%s|%s|%d|%d|%p"), bTest, bBlend, bAdd, S.Shader == TEXT("BSShaderNoLightingProperty"), S.bTwoSided, *Diffuse.ToLower(), *Normal.ToLower(), *P.Tint.ToString(), CutRef, P.Label == TEXT("hair") || P.Label == TEXT("head part (NPC)"), BaseMod);   // hair: its own shader (IsHair); a FaceGen skin: its own base modulation
            UMaterialInstanceDynamic* MI = nullptr;
            if (TObjectPtr<UMaterialInstanceDynamic>* F = Cache->Mats.Find(MKey)) MI = *F;
            else
            {
                if (UMaterialInterface* Parent = ParentFor(bTest, bBlend, S.bTwoSided, bAdd))
                {
                    MI = UMaterialInstanceDynamic::Create(Parent, Cache);
                    UTexture2D* DiffuseTexture = Diffuse.IsEmpty() ? nullptr : NvLoadTexture(Reader, TexKey(Diffuse));
                    if (DiffuseTexture) MI->SetTextureParameterValue(TEXT("Diffuse"), DiffuseTexture);
                    else if (!Diffuse.IsEmpty()) UE_LOG(LogNvActors, Warning, TEXT("actor diffuse load failed model=%s texture=%s"), *P.Model, *Diffuse);
                    UE_LOG(LogNvActors, Verbose, TEXT("actor material model=%s texture=%s loaded=%d skeletalUsage=%d"), *P.Model, *Diffuse, DiffuseTexture != nullptr, Parent->GetMaterial()->GetUsageByFlag(MATUSAGE_SkeletalMesh));
                    if (UTexture2D* T = Normal.IsEmpty() || S.FoShaderType == 3 ? nullptr : NvLoadTexture(Reader, TexKey(Normal))) { MI->SetTextureParameterValue(TEXT("Normal"), T); MI->SetScalarParameterValue(TEXT("HasNormal"), 1.f); }
                    if (P.Label == TEXT("hair") || P.Label == TEXT("head part (NPC)"))   // "FaceGenHair*" and "FaceGenAccessory" (ApplyFaceGenTextures 0x00655fa0)
                    {
                        MI->SetScalarParameterValue(TEXT("IsHair"), 1.f); MI->SetVectorParameterValue(TEXT("HairTint"), P.Tint);
                        // the game hair light (MakeParent NvGameHairLight, SLS2013.pso NormalMap s1): the shape's own normal map as raw bytes
                        if (UTexture2D* Tn = Normal.IsEmpty() ? nullptr : NvLoadTexture(Reader, TexKey(Normal), true)) MI->SetTextureParameterValue(TEXT("SkinNormal"), Tn);
                        if (UTexture2D* L = Tex.Num() > 2 && !Tex[2].IsEmpty() ? NvLoadTexture(Reader, TexKey(Tex[2])) : nullptr) { MI->SetTextureParameterValue(TEXT("HairLayer"), L); MI->SetScalarParameterValue(TEXT("HasLayer"), 1.f); }   // texture slot 2 = the hair layer (_hl)
                    }   // the hair shader (MakeParent: SM3002.pso port)
                    else MI->SetVectorParameterValue(TEXT("Tint"), P.Tint);
                    if (S.Shader == TEXT("BSShaderNoLightingProperty")) { MI->SetScalarParameterValue(TEXT("Unlit"), 1.f); MI->SetScalarParameterValue(TEXT("GlowAmt"), 1.f); }   // src: BSShaderNoLightingProperty = no lights: the texture as it is (pipboyarm.nif pipboyscreen, glare, glows)
                    if (BaseMod) { MI->SetScalarParameterValue(TEXT("IsSkin"), 1.f); MI->SetTextureParameterValue(TEXT("FaceGen0"), BaseMod); }   // the skin shader (MakeParent: SKIN2000.pso port)
                    if (BaseMod)
                    {   // the game face light (MakeParent, GameLight): the head's own normal map as raw bytes (rgb = normal, a = shine mask, SLS2055 r0.w) and its shine power (Toggles.z)
                        if (UTexture2D* T = Normal.IsEmpty() ? nullptr : NvLoadTexture(Reader, TexKey(Normal), true)) MI->SetTextureParameterValue(TEXT("SkinNormal"), T);
                        // port: 0x00c02d90 ShadowLightShader_UpdateTogglesConstant part: Toggles.z = the material's glossiness (NiMaterialProperty +0x38); 0x00655fa0 ApplyFaceGenTextures part: shine 4.0 when it is under 1
                        MI->SetScalarParameterValue(TEXT("SkinGloss"), S.Gloss < 1.f ? 4.f : S.Gloss);   // src: 0x00655fa0 (shine 4.0 if material shine < 1)
                    }
                    // ---- the game light on the body's own parts (used where GameLight is 1: the Reflectron face scene sets it on every material of the body, FFaceScene::SetFaceLight)
                    if (!BaseMod && !NvFaceGenPart(P))
                    {
                        UTexture2D* RawN = Normal.IsEmpty() ? nullptr : NvLoadTexture(Reader, TexKey(Normal), true);   // rgb = normal, a = the shine mask
                        if (S.FoShaderType == 14)
                        {   // src: game files (femaleupperbody.nif 'Arms01', femalelefthand.nif, read 2026-11-20): body skin is BSShaderType 14 (the skin shader, 0xe) with flags
                            //   82000403, the same type and flags as the head's skin, so GetRenderPasses_2x 0x00bdf790 gives it the head's passes (MakeParent NvGameFaceLight).
                            //   It carries no FaceGen maps: the shader then reads the defaults (bsfacegenmanager.cpp:1703 base modulation 128 = no change, :1710 detail 62, 65, 62),
                            //   which are MakeParent's defaults. Shine power = the material's (the 4.0 rule is ApplyFaceGenTextures', head only).
                            MI->SetScalarParameterValue(TEXT("IsSkin"), 1.f); MI->SetScalarParameterValue(TEXT("SkinGloss"), S.Gloss);
                            if (RawN) MI->SetTextureParameterValue(TEXT("SkinNormal"), RawN);
                        }
                        else if (S.FoShaderType == 1)
                        {   // src: game files (femaleupperbody.nif 'UpperBody' = the underwear: BSShaderType 1, flags 82000103, no alpha property).
                            // port: 0x00bdf790 GetRenderPasses_2x part: flag8 (0x100) with no alpha test sends it down the multi-pass route (ambient + scene light + 2 lamps, the
                            //   third lamp, the texture, then the shine passes), not AddPass_Opt. Drawn with the plain-part maths (MakeParent NvGameObjectLight: sun + 3 lamps +
                            //   ambient, x texture, + shine), which is the same sum in one step. Left out: the cap at 1 between the light passes and the texture pass
                            //   (an 8-bit target; whether the face scene's target is 8-bit is still an open question).
                            MI->SetScalarParameterValue(TEXT("GameObj"), 1.f); MI->SetScalarParameterValue(TEXT("GameSpec"), (S.Flags1 & 1) ? 1.f : 0.f);   // BSShaderFlags bit 0 Specular
                            MI->SetScalarParameterValue(TEXT("SkinGloss"), S.Gloss);   // src: ShadowLightShader_UpdateTogglesConstant 0x00c02d90: Toggles.z = the material's glossiness
                            if (RawN) MI->SetTextureParameterValue(TEXT("SkinNormal"), RawN);
                        }
                    }
                    if (bTest) MI->SetScalarParameterValue(TEXT("Threshold"), CutRef / 255.f);
                }
                Cache->Mats.Add(MKey, MI);
            }
            const FName SlotName(*FString::Printf(TEXT("S%d_%s"), Mats.Num(), *S.Name));   // the shape's name kept for ANvActor::SetShapeTexture / ShowShape
            const FPolygonGroupID G = MD.CreatePolygonGroup();
            Slot[G] = SlotName; SlotNames.Add(SlotName); Mats.Add(MI);

            const bool bNormals = S.Normal.Num() == S.Pos.Num(), bUV = S.UV.Num() == S.Pos.Num(), bColors = S.Color.Num() == S.Pos.Num() && (S.FoShaderType>=0 || (S.Flags2 & (1u << 5))); // src: BSShaderProperty geometry setup 0x00b700d0 enables vertex colours from NiGeometryData's colour buffer.
            TArray<FVector3f> Tan; Tan.SetNumZeroed(S.Pos.Num());
            if (bUV)
                for (int32 t = 0; t + 2 < S.Index.Num(); t += 3)
                {
                    const uint32 A = S.Index[t], B = S.Index[t + 1], C = S.Index[t + 2];
                    if (A >= uint32(S.Pos.Num()) || B >= uint32(S.Pos.Num()) || C >= uint32(S.Pos.Num())) continue;
                    const FVector3f E1 = S.Pos[B] - S.Pos[A], E2 = S.Pos[C] - S.Pos[A]; const FVector2f D1 = S.UV[B] - S.UV[A], D2 = S.UV[C] - S.UV[A];
                    const float Rr = D1.X * D2.Y - D2.X * D1.Y;
                    if (FMath::Abs(Rr) < 1e-12f) continue;
                    const FVector3f T3 = (E1 * D2.Y - E2 * D1.Y) / Rr; Tan[A] += T3; Tan[B] += T3; Tan[C] += T3;
                }
            TArray<FVertexInstanceID> Inst;
            for (int32 v = 0; v < S.Pos.Num(); ++v)
            {
                FVector Pu(S.Pos[v].X * NvUnitCm, -S.Pos[v].Y * NvUnitCm, S.Pos[v].Z * NvUnitCm);
                const FVector3f N0 = bNormals && S.Normal[v].IsNormalized() ? S.Normal[v] : FVector3f::UpVector;
                FVector Nu(N0.X, -N0.Y, N0.Z);
                FVector3f T0 = Tan[v] - N0 * FVector3f::DotProduct(N0, Tan[v]); T0 = T0.IsNearlyZero() ? FVector3f::ForwardVector : T0.GetSafeNormal();
                float Sign = -1.f;                                                                       // own tangents (UV-built): the y mirror flips handedness
                if (S.Tangent.Num() == S.Pos.Num() && S.Binormal.Num() == S.Pos.Num() && !S.Tangent[v].IsNearlyZero())
                {   // port: 0x00b69be0 BuildShaderGeometry part: the model's own tangent / binormal (FNifShape::Tangent / Binormal) are what SKIN2019.vso reads as v1 / v2.
                    //   UE rebuilds the binormal as cross(N, T) x sign, so the sign makes it the game's binormal (after the y mirror).
                    T0 = S.Tangent[v].GetSafeNormal();
                    const FVector3f Bg = S.Binormal[v];
                    const FVector Nm(N0.X, -N0.Y, N0.Z), Tm(T0.X, -T0.Y, T0.Z), Bm(Bg.X, -Bg.Y, Bg.Z);
                    Sign = FVector::DotProduct(FVector::CrossProduct(Nm, Tm), Bm) >= 0 ? 1.f : -1.f;
                }
                FVector Tu(T0.X, -T0.Y, T0.Z);
                FBoneIndexType Bi[4]; float W[4]; int32 Nw = 0;
                if (bSkin)
                {
                    FVector Sum = FVector::ZeroVector, SumN = FVector::ZeroVector, SumT = FVector::ZeroVector; float Wt = 0;
                    for (int32 k = 0; k < 4; ++k)
                    {
                        const float Wk = S.SkinWeight[v * 4 + k]; const int32 J = S.SkinBone[v * 4 + k];
                        if (Wk <= 0 || J >= BoneIdx.Num()) continue;
                        Sum += Delta[J].TransformPosition(Pu) * Wk; SumN += Delta[J].TransformVectorNoScale(Nu) * Wk; SumT += Delta[J].TransformVectorNoScale(Tu) * Wk; Wt += Wk;
                        Bi[Nw] = FBoneIndexType(BoneIdx[J]); W[Nw++] = Wk;
                    }
                    if (Wt > 1e-6f) { Pu = Sum / Wt; Nu = SumN.GetSafeNormal(); Tu = SumT.GetSafeNormal(); } else { Nw = 0; }
                }
                else { Pu = RigidFrame.TransformPosition(Pu); Nu = RigidFrame.TransformVectorNoScale(Nu); Tu = RigidFrame.TransformVectorNoScale(Tu); }
                if (!Nw) { Bi[0] = FBoneIndexType(bSkin ? 0 : RigidIdx); W[0] = 1; Nw = 1; }
                const FVertexID V = MD.CreateVertex();
                VPos[V] = FVector3f(Pu);
                // src: BSFaceGenMorphDataHead (bsfacegenmorphdata.cpp) matches differential morphs to NIF vertices; fffReadTriFile 0x00ab5ec0 supplies scaled deltas.
                if (FaceTri.Vertices == S.Pos.Num()) for (const auto& Morph : FaceTri.Morphs)
                {
                    const FVector3f D = Morph.Value[v]; FVector Du(D.X*NvUnitCm,-D.Y*NvUnitCm,D.Z*NvUnitCm);
                    if (bSkin)
                    {
                        FVector SumD=FVector::ZeroVector; float Total=0;
                        for (int32 k=0;k<4;++k) { const int32 J=S.SkinBone[v*4+k]; const float Wk=S.SkinWeight[v*4+k]; if(Wk>0 && Delta.IsValidIndex(J)) { SumD+=Delta[J].TransformVector(Du)*Wk; Total+=Wk; } }
                        if(Total>0) Du=SumD/Total;
                    }
                    else Du=RigidFrame.TransformVector(Du);
                    SkAttr.GetVertexMorphPositionDelta(Morph.Key)[V]=FVector3f(Du);
                }
                SW.Set(V, UE::AnimationCore::FBoneWeights::Create(Bi, W, Nw));
                const FVertexInstanceID I = MD.CreateVertexInstance(V);
                VNrm[I] = FVector3f(Nu.GetSafeNormal()); VTan[I] = FVector3f(Tu.GetSafeNormal()); VSign[I] = Sign;      // UV-built: -1 (the mirror flips handedness); the model's own: from its binormal
                VUV.Set(I, 0, bUV ? S.UV[v] : FVector2f::ZeroVector);
                FColor Cl = bColors ? S.Color[v] : FColor::White; // src: shader TEXVC paths multiply full RGBA, including vertex alpha.
                VCol[I] = FVector4f(FLinearColor(Cl));
                Inst.Add(I);
            }
            for (int32 t = 0; t + 2 < S.Index.Num(); t += 3)
            {
                const uint32 A = S.Index[t], B = S.Index[t + 1], C = S.Index[t + 2];
                if (A >= uint32(Inst.Num()) || B >= uint32(Inst.Num()) || C >= uint32(Inst.Num()) || A == B || B == C || A == C) continue;
                MD.CreateTriangle(G, {Inst[A], Inst[B], Inst[C]});                          // game order (the old meshes: flipped = seen from inside)
            }
        }
        if (Mats.IsEmpty()) { Why = TEXT("no drawable shape"); return nullptr; }
        FReferenceSkeleton Ref;
        {
            FReferenceSkeletonModifier Mod(Ref, nullptr);
            for (int32 b = 0; b < Names.Num(); ++b) Mod.Add(FMeshBoneInfo(Names[b], Names[b].ToString(), Parents[b]), Parents[b] < 0 ? Model[b] : Model[b].GetRelativeTransform(Model[Parents[b]]));
        }
        const FName Clean(*(FPaths::GetBaseFilename(P.Model) + TEXT("_nv")));
        USkeletalMesh* SKM = NewObject<USkeletalMesh>(Cache, MakeUniqueObjectName(Cache, USkeletalMesh::StaticClass(), Clean), RF_Transient);
        USkeleton* Skel = NewObject<USkeleton>(Cache, MakeUniqueObjectName(Cache, USkeleton::StaticClass(), Clean), RF_Transient);
        {
            FScopedSkeletalMeshPostEditChange Change(SKM);
            SKM->PreEditChange(nullptr);
            SKM->SetRefSkeleton(Ref);
            SKM->CalculateInvRefMatrices();
            SKM->GetImportedModel()->LODModels.Add(new FSkeletalMeshLODModel);
            FSkeletalMeshLODInfo& LOD = SKM->AddLODInfo();
            LOD.ReductionSettings.NumOfTrianglesPercentage = 1.0f; LOD.ReductionSettings.MaxNumOfTriangles = MAX_uint32; LOD.ReductionSettings.MaxNumOfTrianglesPercentage = MAX_uint32;
            LOD.ReductionSettings.NumOfVertPercentage = 1.0f; LOD.ReductionSettings.MaxNumOfVerts = MAX_uint32; LOD.ReductionSettings.MaxNumOfVertsPercentage = MAX_uint32;
            LOD.ReductionSettings.MaxDeviationPercentage = 0.0f;
            LOD.BuildSettings.bRecomputeNormals = LOD.BuildSettings.bRecomputeTangents = false;   // the model's own normals (rebuilt ones left dark triangles on the old actors)
            SKM->CreateMeshDescription(0, MoveTemp(MD));
            SKM->CommitMeshDescription(0);
            TArray<FSkeletalMaterial> SM;
            for (int32 i = 0; i < Mats.Num(); ++i) SM.Add(FSkeletalMaterial(Mats[i], SlotNames[i]));
            SKM->SetMaterials(SM);
        }
        SKM->SetSkeleton(Skel);
        Skel->MergeAllBonesToBoneTree(SKM);
        FSkinnedAssetCompilingManager::Get().FinishCompilation({SKM});
        if(FaceTri.Morphs.Num()) UE_LOG(LogNvActors,Display,TEXT("NV_FACE_MESH model=%s triVertices=%d morphs=%d builtMorphs=%d"),*P.Model,FaceTri.Vertices,FaceTri.Morphs.Num(),SKM->GetMorphTargets().Num());
        Cache->Skins.Add(Key, SKM);
        UE_LOG(LogNvActors, Display, TEXT("skin %s: %d skinned + %d rigid shapes, %d bones (skeleton %d)"), *P.Model, Skinned, Rigid, Names.Num(), Sk.Bones.Num());
        return SKM;
    }
}
#endif

// ================================================================ collision (the controller shape and the pick bodies)
bool NvControllerShape(const FNif::FBoundBox& B, float Scale, FNvCtlShape& Out)
{
    Out = FNvCtlShape(); Out.Scale = Scale;
    if (!B.bValid) return false;
    Out.bBound = true;
    const FVector3f E = B.Half * Scale, C = B.Centre * Scale;                  // src: InitShapes 0x00c72410: extents = geometry->extents * input->GetScale(), centre the same
    Out.BoundHalf = E; Out.BoundCentre = C; Out.HeightUnits = E.Z * 2.f;
    Out.bWide = E.X > E.Z || E.Y > E.Z;                                        // src: InitShapes: if (extents.x > extents.z || extents.y > extents.z) flags |= 1
    auto Add = [&Out](const FVector3f& A, const FVector3f& Bp, float R) { FNvCtlCapsule& K = Out.Caps.AddDefaulted_GetRef(); K.A = A; K.B = Bp; K.Radius = R; };
    if (!Out.bWide)                                                            // upright: one capsule on the z axis, radius (x + y) / 2, ends at +-(ez - radius); proxy origin = feet + (cx, cy, ez)
    {
        const float R = (E.X + E.Y) * 0.5f;                                    // src: InitShapes: radius = (extents.x + extents.y) * 0.5
        const float Zc = E.Z - R;                                              // src: scaled.z += extents.z - radius; b.z = -scaled.z
        Out.RadiusUnits = R;
        Out.ProxyOffset = FVector3f(C.X, C.Y, E.Z);                            // src: height = (scaled.z + radius) * k (+ 2 x margin, not read); centreX / centreY = centre * k; SubtractVectors 0x00c6e300
        Add(FVector3f(0, 0, Zc) + Out.ProxyOffset, FVector3f(0, 0, -Zc) + Out.ProxyOffset, R);
        Out.Form = TEXT("upright capsule");
        return true;
    }
    FVector3f S = C; S.Z = 0;                                                  // src: scaled = center; scaled.z = 0
    FVector3f Bp; float R, Z;
    if (E.X > E.Y)
    {
        if (E.Y < E.Z) { R = E.Y; Z = E.Z; } else { R = E.Z; Z = E.Y; }
        S.X += E.X - R; Bp = S; Bp.X = -S.X;                                   // src: scaled.x += extents.x - radius; b.x = scaled.x * -1
        Out.Form = TEXT("lying along x");
    }
    else
    {
        if (E.X < E.Z) { R = E.X; Z = E.Z; } else { R = E.Z; Z = E.X; }
        S.Y += E.Y - R; Bp = S; Bp.Y = -S.Y;
        Out.Form = TEXT("lying along y");
    }
    Out.RadiusUnits = R;
    Out.ProxyOffset = FVector3f(C.X, C.Y, 0);
    if (Z * 0.75f > R)                                                         // src: if (z * 0.75 > radius): a compound of three capsules (the body, and one at each end), proxy offset = 2 x margin only (0 here)
    {
        Z -= R;                                                                // src: z -= radius
        S.Z = Z * 2.f + R + S.Z; Bp.Z = S.Z;                                   // src: scaled.z = z * 2 + radius + scaled.z; b.z = scaled.z
        Add(S + Out.ProxyOffset, Bp + Out.ProxyOffset, R);
        FVector3f P = S; P.Z = Z; P.Y -= 8.f; FVector3f Pa = P; P.Z = Z + 1.f; Pa.Z -= 1.f;      // src: scaled.z = z; scaled.y -= 8.0; sideZ = z + 1 (the 8.0 is a plain constant of the game, not scaled)
        Add(P + Out.ProxyOffset, Pa + Out.ProxyOffset, Z - 1.f);
        FVector3f Q = Bp; Q.Z = Z; Q.Y += 8.f; FVector3f Qa = Q; Q.Z = Z + 1.f; Qa.Z -= 1.f;     // src: b.z = z; b.y += 8.0
        Add(Q + Out.ProxyOffset, Qa + Out.ProxyOffset, Z - 1.f);
        Out.Form += TEXT(", compound of 3 capsules");
    }
    else
    {
        Out.ProxyOffset.Z = R;                                                 // src: height = (scaled.z (0) + radius) * k
        Add(S + Out.ProxyOffset, Bp + Out.ProxyOffset, R);
        Out.Form += TEXT(", one capsule");
    }
    return true;
}

void NvPickBodies(const FNvSkeleton& Sk, TArray<FNvPickBody>& Out)
{
    Out.Reset();
    for (const FNif::FBody& Bd : Sk.Bodies)
        for (const FNif::FPrim& P : Bd.Prims) { FNvPickBody& K = Out.AddDefaulted_GetRef(); K.Bone = Bd.Node; K.Layer = Bd.Layer; K.Prim = P; }
}

bool NvActorBounds(UNvGameReader& Reader, int64 ActorBaseId, FVector& CentreUnits, FVector& HalfExtentUnits, float& ControllerRadiusUnits, float& ControllerHeightUnits)
{
    FNvLook L; FString E;
    if (!NvBuildLook(Reader, ActorBaseId, nullptr, nullptr, L, E)) return false;
    const TSharedPtr<const FNvSkeleton> Sk = NvLoadSkeleton(Reader, L.Skeleton);
    FNvCtlShape Sh;
    if (!Sk->Ok() || !NvControllerShape(Sk->Bound, L.Scale, Sh)) return false;
    CentreUnits = FVector(Sh.BoundCentre); HalfExtentUnits = FVector(Sh.BoundHalf);
    ControllerRadiusUnits = Sh.RadiusUnits; ControllerHeightUnits = Sh.HeightUnits;
    return true;
}

// ================================================================ the actor
namespace
{
    TMap<int64, TWeakObjectPtr<ANvActor>> GActors;
    uint64 GBuildFrame = 0;

}

ANvActor::ANvActor()
{
    PrimaryActorTick.bCanEverTick = true;
    USceneComponent* Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
    SetRootComponent(Root);
    Visual = CreateDefaultSubobject<USceneComponent>(TEXT("Visual"));
    Visual->SetupAttachment(Root);
    Capsule = CreateDefaultSubobject<UCapsuleComponent>(TEXT("Capsule"));
    Capsule->SetupAttachment(Root);
    Capsule->InitCapsuleSize(1.f, 1.f);                                              // UE side, not a game value: a unit placeholder until BuildCollision sizes it from the skeleton's BSBound
    Capsule->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Capsule->SetCanEverAffectNavigation(false);
}

// ---------------------------------------------------------------- the player's first-person body
const TCHAR* const NvFirstPersonSkeleton = TEXT("meshes/characters/_1stperson/skeleton.nif");   // src: blk PlayerCharacter::GenerateNiNode 0x0094e1d0, setting sFirstPersonSkeleton (default Characters\_1stPerson\Skeleton.NIF)
static FNvUnproven U_FirstPersonPlace(TEXT("Actors"), TEXT("first-person body: where it hangs and how it follows the camera pitch"), TEXT("todo: 0x00951a10 PlayerCharacter_Show1stPerson: PlayerCharacter_Show1stPerson 0x00951a10 sets the first-person node's translate / rotate from two virtual calls (fn1f4, fn2bc) whose bodies are not read. Here: the skeleton's Camera1st node is put on the UE camera and the body turns with it"));
int32 NvFirstPersonLook(UNvGameReader& Reader, FNvLook& L)
{
    L.Skeleton = NvFirstPersonSkeleton;
    int32 Swapped = 0;
    TArray<FNvPart> Keep;
    const TSharedPtr<const FNvSkeleton> Sk = NvLoadSkeleton(Reader, L.Skeleton);
    for (FNvPart& P : L.Parts)
    {
        // src: PlayerCharacter_GenerateNiNode (playercharacter.cpp, @fnv 0x0094e1d0): the first-person node is the skeleton plus a new Biped (the worn biped
        // objects); the face (race head parts, eyes, the NPC's hair: the FaceGen head of Actor_Load3D) is built only on the third-person node
        if (P.Label.StartsWith(TEXT("head part")) || P.Label == TEXT("eye") || P.Label == TEXT("hair")) continue;
        if (!P.RigidBone.IsEmpty() && Sk->Ok() && Sk->BoneOf(P.RigidBone) == INDEX_NONE) continue;   // nothing to hang on
        // src: BipedAnim::IsModelPathMatch (bipedanim.cpp line 617): the model path with its extension replaced by "1st.nif", used when Data\Meshes\<that> exists
        // (BipedAnim::SetBipedObject 0x004abad0 / GetModelForSlot 0x004afa50, only for the player's first-person biped)
        int32 Dot = INDEX_NONE;
        if (P.Model.FindLastChar(TEXT('.'), Dot))
        {
            const FString First = P.Model.Left(Dot) + TEXT("1st.nif");
            TArray<uint8> B; FString E;
            if (Reader.ReadAsset(NvMeshPath(First), B, E)) { P.Model = First; ++Swapped; }
        }
        if (P.RigidBone.IsEmpty())
        {   // port: 0x004ae250 BipedAnim::AttachFaceGenNode part: a model with no skin hangs on the node its root's "Prn" extra data names, translation zero, rotation identity
            //   (pipboyarm.nif: Prn "Bip01 L ForeTwist"); its shapes' own parents in the file are not skeleton bones. "@prn" marks it for PartFrame (the bone's whole rest place).
            TArray<uint8> B; FString E; FNif N; bool bSkin = false;
            if (Reader.ReadAsset(NvMeshPath(P.Model), B, E) && N.Parse(B, E) && !N.Prn.IsEmpty() && Sk->Ok() && Sk->BoneOf(N.Prn) != INDEX_NONE)
            {
                for (const FNifShape& S : N.Shapes) bSkin |= S.bSkinned;
                if (!bSkin) { P.RigidBone = N.Prn; P.Label += TEXT(" @prn"); }
            }
        }
        Keep.Add(P);
    }
    L.Parts = MoveTemp(Keep);
    return Swapped;
}

void ANvActor::InitFirstPerson(UNvGame* InGame, USceneComponent* Camera)
{
    Game = InGame; RefId = NvPlayerRef; bFirstPerson = true;
    if (!ChangedHandle.IsValid() && InGame) ChangedHandle = InGame->OnRefChanged.AddUObject(this, &ANvActor::OnRefChanged);
    if (Camera) AttachToComponent(Camera, FAttachmentTransformRules::KeepRelativeTransform);
}

static bool SlotIsShape(const FName& Slot, const FString& Shape)
{
    FString N = Slot.ToString(); int32 U = INDEX_NONE; if (!N.FindChar(TEXT('_'), U)) return false;
    N.RightChopInline(U + 1); int32 C = INDEX_NONE; if (N.FindChar(TEXT(':'), C)) N.LeftInline(C);
    return N.Equals(Shape, ESearchCase::IgnoreCase);
}
int32 ANvActor::SetShapeTexture(const FString& Shape, UTexture* Texture)
{
    int32 N = 0;
    for (USkinnedMeshComponent* K : PartComps)
    {
        if (!K || !K->GetSkinnedAsset()) continue;
        const TArray<FSkeletalMaterial>& M = K->GetSkinnedAsset()->GetMaterials();
        for (int32 i = 0; i < M.Num(); ++i)
            if (SlotIsShape(M[i].MaterialSlotName, Shape))
            {   // the cached materials (UNvActorCache::Mats) are shared by every body that uses the same texture: this part gets its own copy
                UMaterialInterface* Cur = K->GetMaterial(i);
                UMaterialInstanceDynamic* Src = Cast<UMaterialInstanceDynamic>(Cur);
                UMaterialInstanceDynamic* D = UMaterialInstanceDynamic::Create(Src ? Src->Parent.Get() : Cur, K);
                if (!D) continue;
                if (Src) D->CopyParameterOverrides(Src);
                D->SetTextureParameterValue(TEXT("Diffuse"), Texture); K->SetMaterial(i, D); ++N;
            }
    }
    return N;
}
int32 ANvActor::ShowShape(const FString& Shape, bool bShow)
{
    int32 N = 0;
    for (USkinnedMeshComponent* K : PartComps)
    {
        if (!K || !K->GetSkinnedAsset()) continue;
        const TArray<FSkeletalMaterial>& M = K->GetSkinnedAsset()->GetMaterials();
        for (int32 i = 0; i < M.Num(); ++i) if (SlotIsShape(M[i].MaterialSlotName, Shape)) { K->ShowMaterialSection(i, i, bShow, 0); ++N; }   // one section per material slot (one polygon group each)
    }
    return N;
}

void ANvActor::Init(UNvGame* InGame, int64 InRefId)
{
    Game = InGame; RefId = InRefId;
    if (!ChangedHandle.IsValid() && InGame) ChangedHandle = InGame->OnRefChanged.AddUObject(this, &ANvActor::OnRefChanged);
    if (InGame) InGame->Ref(InRefId).Actor = this;
}

void ANvActor::EndPlay(const EEndPlayReason::Type Reason)
{
    if (UNvGame* G = Game.Get())
    {
        if (ChangedHandle.IsValid()) G->OnRefChanged.Remove(ChangedHandle);
        if (FNvRefState* R = G->FindLoaded(RefId)) if (R->Actor.Get() == this) R->Actor.Reset();
    }
    ChangedHandle.Reset();
    if (!bFirstPerson) GActors.Remove(RefId);
    Super::EndPlay(Reason);
}

FString ANvActor::Describe() const
{
    return FString::Printf(TEXT("%s %s (%08X, %s): skeleton %s, %d parts, weapon %s, playing %s"), *Look.BaseSig, Look.Name.IsEmpty() ? *Look.EditorId : *Look.Name, uint32(RefId), bBuilt ? TEXT("built") : TEXT("not built"),
        *Look.Skeleton, Look.Parts.Num(), Look.WeaponModel.IsEmpty() ? TEXT("-") : *Look.WeaponModel, CurrentFile.IsEmpty() ? TEXT("(nothing)") : *CurrentFile);
}

void ANvActor::Tick(float Dt)
{
    Super::Tick(Dt);
    if (!bBuilt)
    {
        if (GFrameCounter == GBuildFrame) return;                                   // one actor is built a frame
        GBuildFrame = GFrameCounter;
        Build();
        return;
    }
    if (IsHidden() || !Skel.IsValid() || bFrozen) return;
    // port: 0x007fa220 FOPipboyManager_UpdateIdleAnims part: while the Pip-Boy is up the first-person animation runs with Animation_SkipUpdate(0x17) and
    //   Animation::Update(player, dt, -1): in Animation_Update 0x00491180 state 0x17 only sections 0 and 7 run (the waiver idle); the others keep their time, so
    //   pipboy.kf holds the pose UpdatePipboyWaiver 0x0070ee80 state 2 set at "Hit" (its Camera1st spline: (0, -9.79, -1.32) there, as the real game measured).
    //   Left out: PlayGroup(1) when group 1 is queued, UpdateMovement.
    Poser.Advance(Dt, bFirstPerson && bUiHeld ? (1u << 0) | (1u << 7) : ~0u);
    if (!bUiHeld) SyncPackageIdle();   // a screen holds the body (the Reflectron: menu mode, the game runs no package idles): a new bed idle put it back lying down (play.log 2026-11-15, group 2)
    TickLip(Dt);
    ApplyPose();
    TickFaceGameLight();
}

// ---------------------------------------------------------------- the game's own light on the FaceGen parts in the world (nv.LightMode 0, the default)
// The face parts (race head parts 0..5 + the eyes) leave UE lighting and draw the game's light formula (MakeParent: GameLight with IsSkin for the skin, GameObj for the plain parts).
// port: 0x00b5b260 ShadowSceneNode_UpdateQueuedObjectLighting part + 0x00b9dae0 ShadowSceneLight::BoundWithinLightRadius full (lighting offset 0): a lamp lights a geometry when
//   |lamp - bound centre| - bound radius < lamp radius. The pass takes the first active non-shadow lamps of that list (AddPass_Opt 0x00bde9b0: sun + 3 here). Left out: U_FaceLampPick.
// port: 0x00b70820 (index name UpdateWaterTint) part: PSLightColor = NiLight diffuse x dimmer (fForcedDarkness 1, fLODDimmer 1, as the Reflectron face, NvCharGen.cpp);
//   0x00b7ba70 AmbientEmittance part: AmbientColor = the scene's ambient (+ material emissive: 0 on every face part) with w = the material alpha (1).
//   The values are read back from the world's UE lights, which hold the game colours as c^2.2 (LIGHT MATHS, NvWorldSky.cpp / NvWorld.cpp): game = (UE colour x intensity / per-game)^(1/2.2).
static FNvUnproven U_FaceLampPick(TEXT("Actors"), TEXT("game face light in the world: which lamps when more than 3 reach a face part, and their order"),
    TEXT("todo: 0x00b5b260 adds the lamps in the scene's light list order (ShadowSceneNode lLightList) and the pass takes the first ones (AddPass_Opt 0x00bde9b0); the list's order (when a lamp is added) is not traced: ours takes the 3 nearest. Also left out: shadow lamps, the lamp fade (fLODDimmer), fog on the face. The same list order decides the ONE lamp of the hair pass (GetRenderPasses_2x 0x00bdf790 -> AddPass_ADTS2 0x00bdd520 takes GetFirstActiveNonShadowLight 0x00b70600): in the Reflectron ours takes the lamp file's first point light (Key); read so far: CreateSceneLight 0x00b5c940 queues with AddTail, UpdateChildLights 0x00b5ca70 walks the file's children in order; the queue-to-list step is not traced"));
void ANvActor::TickFaceGameLight()
{
#if WITH_EDITOR
    struct FPart { TWeakObjectPtr<USkinnedMeshComponent> C; FVector Centre = FVector::ZeroVector; float Radius = 0; bool bEye = false; };
    struct FFace { int32 Serial = -1; TArray<FPart> Parts; };
    static TMap<TWeakObjectPtr<ANvActor>, FFace> GFaces;
    static IConsoleVariable* Mode = IConsoleManager::Get().FindConsoleVariable(TEXT("nv.LightMode"));
    const bool bGame = (!Mode || Mode->GetInt() == 0) && !bUiHeld;   // the Reflectron sets its own lamps (NvCharGen SetFaceLight)
    UNvGame* G = Game.Get();
    if (!G || !G->Reader || !Lead || !Skel.IsValid()) return;
    FFace& F = GFaces.FindOrAdd(this);
    if (F.Serial != PartsSerial)
    {
        F.Serial = PartsSerial; F.Parts.Reset();
        static UTexture2D* EyeRefl = nullptr;
        if (!EyeRefl) EyeRefl = NvLoadTexture(*G->Reader, TexKey(TEXT("Effects\\eyereflection.dds")));   // src: bsshadermanager_nogf_variant.cpp:1246 "EyeReflectionCubeMap"
        for (const FNvPart& P : Look.Parts)
        {
            const bool bEye = P.Label == TEXT("eye");
            if (P.bMissing || !(bEye || (P.Label.StartsWith(TEXT("head part ")) && P.Label != TEXT("head part (NPC)")))) continue;   // the race's head parts 0..5 and the eyes (BuildCharacterParts 0x00654720, CreateEyeGeometry 0x006558b0)
            const FString Base = FPaths::GetBaseFilename(P.Model).ToLower() + TEXT("_nv");
            USkinnedMeshComponent* C = nullptr;
            for (USkinnedMeshComponent* K : PartComps) if (K && K->GetSkinnedAsset() && K->GetSkinnedAsset()->GetName().ToLower().StartsWith(Base)) { C = K; break; }
            USkeletalMesh* M = C ? Cast<USkeletalMesh>(C->GetSkinnedAsset()) : nullptr;
            TArray<uint8> Bytes; FNif N; FString E;
            if (!M || !G->Reader->ReadAsset(P.Model, Bytes, E) || !N.Parse(Bytes, E)) continue;
            const FNifShape* S = nullptr; for (const FNifShape& X : N.Shapes) if (X.Pos.Num()) { S = &X; break; }
            if (!S) continue;
            FPart& Pt = F.Parts.AddDefaulted_GetRef(); Pt.C = C; Pt.bEye = bEye;
            const FBoxSphereBounds B = M->GetImportedBounds(); Pt.Centre = B.GetBox().GetCenter(); Pt.Radius = B.SphereRadius;   // the eye's NiBound centre = its box centre (measured on eyelefthuman.nif: both -2.239, 6.426, 7.05)
            const bool bSpec = (S->Flags1 & 1) && !(S->Flags1 & 0x20000);   // BSShaderFlags 0 Specular; 0x20000 Eye_Environment_Mapping clears it (GetRenderPasses_2x 0x00bdf790: diffusePass false -> type 201)
            UTexture2D* RawN = S->Textures.Num() > 1 && !S->Textures[1].IsEmpty() ? NvLoadTexture(*G->Reader, TexKey(S->Textures[1]), true) : nullptr;
            for (int32 i = 0; i < C->GetNumMaterials(); ++i)
            {
                UMaterialInstance* Old = Cast<UMaterialInstance>(C->GetMaterial(i)); if (!Old) continue;
                const EBlendMode Bm = Old->GetBlendMode();
                UMaterialInterface* Parent = NvMaterialParent(Bm == BLEND_Masked ? ENvLook::Masked : Bm == BLEND_Translucent ? ENvLook::Blend : ENvLook::Opaque, Old->IsTwoSided());   // the parents with the game light nodes
                UMaterialInstanceDynamic* MI = Parent ? UMaterialInstanceDynamic::Create(Parent, C) : nullptr; if (!MI) continue;
                MI->CopyParameterOverrides(Old);
                float IsSkin = 0; Old->GetScalarParameterValue(FName(TEXT("IsSkin")), IsSkin);
                if (IsSkin < 0.5f)
                {
                    MI->SetScalarParameterValue(TEXT("GameObj"), 1.f); MI->SetScalarParameterValue(TEXT("GameSpec"), bSpec ? 1.f : 0.f);
                    MI->SetScalarParameterValue(TEXT("SkinGloss"), S->Gloss);   // src: ShadowLightShader_UpdateTogglesConstant 0x00c02d90: Toggles.z = the material's glossiness
                    if (RawN) MI->SetTextureParameterValue(TEXT("SkinNormal"), RawN);   // rgb = normal, a = the specular mask
                    if (bEye) { MI->SetScalarParameterValue(TEXT("EyeEnv"), 1.f); if (EyeRefl) MI->SetTextureParameterValue(TEXT("EyeRefl"), EyeRefl); }   // the eye pass 0x24B (AddPass_2X_EnvMap 0x00bdbf60)
                }
                C->SetMaterial(i, MI);
            }
            UE_LOG(LogNvActors, Display, TEXT("NV_FACELIGHT actor %08X part %s: shader flags %08X, specular %d, eye pass %d, gloss %.0f, bound centre %s r %.2f cm"), uint32(RefId), *P.Model, S->Flags1, bSpec, bEye, S->Gloss, *Pt.Centre.ToString(), Pt.Radius);
        }
    }
    // fix 2026-11-20 (UE side): a body held by a screen (the Reflectron) is left alone here. This tick wrote GameLight 0 on the head parts every frame, after
    //   FFaceScene::SetFaceLight (NvCharGen.cpp) had written 1, so the mirror face was drawn by UE's lights (flat white, hard black shadow: ScreenShot00043 / 00045)
    //   and never by the game's formula. Proof: ScreenShot00053 (after) next to 00054 (nv.LightMode 1, the old look).
    if (F.Parts.IsEmpty() || bUiHeld) return;
    // the scene's lights, read again once a second (they are the cell's; the sun / sky are NvWorldSky's)
    static double GNext = 0; static TArray<TWeakObjectPtr<UPointLightComponent>> GLamps; static FLinearColor GAmb = FLinearColor::Black, GSunC = FLinearColor::Black; static FVector GSunL = FVector::UpVector;
    auto GameCol = [](const FLinearColor& Ue, float Scale) { const float K = FMath::Pow(FMath::Max(Scale, 0.f), 1.f / NvGameGamma); return FLinearColor(FMath::Pow(Ue.R, 1.f / NvGameGamma) * K, FMath::Pow(Ue.G, 1.f / NvGameGamma) * K, FMath::Pow(Ue.B, 1.f / NvGameGamma) * K, 1.f); };
    if (FPlatformTime::Seconds() >= GNext)
    {
        GNext = FPlatformTime::Seconds() + 1.0; GLamps.Reset(); GAmb = GSunC = FLinearColor::Black;
        for (TObjectIterator<UPointLightComponent> It; It; ++It) if (It->GetWorld() == GetWorld() && It->IsVisible() && It->bAffectsWorld && It->LightingChannels.bChannel0) GLamps.Add(*It);
        for (TObjectIterator<UDirectionalLightComponent> It; It; ++It) if (It->GetWorld() == GetWorld() && It->IsVisible()) { GSunC = GameCol(It->GetLightColor(), It->Intensity / NvLightPerGame); GSunL = -It->GetDirection(); break; }
        for (TObjectIterator<USkyLightComponent> It; It; ++It) if (It->GetWorld() == GetWorld() && It->IsVisible()) { GAmb = GameCol(It->GetLightColor(), It->Intensity * NvSkyCubeRadiance); break; }
    }
    const int32 HB = Lead->GetBoneIndex(TEXT("Bip01 Head"));
    const FTransform HeadW = HB == INDEX_NONE ? Lead->GetComponentTransform() : Lead->GetBoneTransform(HB);
    const FTransform HeadRef = HB == INDEX_NONE ? FTransform::Identity : Skel->ModelUE[HB];
    for (const FPart& Pt : F.Parts)
    {
        USkinnedMeshComponent* C = Pt.C.Get(); if (!C) continue;
        const FVector Cw = HeadW.TransformPosition(HeadRef.InverseTransformPosition(Pt.Centre));   // the part rides the head bone
        TArray<TPair<double, UPointLightComponent*>> Hit;
        for (const TWeakObjectPtr<UPointLightComponent>& W : GLamps)
            if (UPointLightComponent* L = W.Get()) { const double D = FVector::Dist(L->GetComponentLocation(), Cw); if (D - Pt.Radius < L->AttenuationRadius) Hit.Add({D, L}); }   // BoundWithinLightRadius (cm on both sides)
        Hit.Sort([](const auto& A, const auto& B) { return A.Key < B.Key; });   // U_FaceLampPick
        FLinearColor Pos[3], Col[3]; int32 Nl = 0;
        for (const auto& H : Hit) { if (Nl == 3) break; const FVector Lp = H.Value->GetComponentLocation(); const float R = H.Value->AttenuationRadius;
            Pos[Nl] = FLinearColor(Lp.X, Lp.Y, Lp.Z, R); Col[Nl] = GameCol(H.Value->GetLightColor(), H.Value->Intensity / NvLightPerGame); Col[Nl].A = R; ++Nl; }
        for (int32 i = 0; i < C->GetNumMaterials(); ++i)
            if (UMaterialInstanceDynamic* MI = Cast<UMaterialInstanceDynamic>(C->GetMaterial(i)))
            {
                MI->SetScalarParameterValue(TEXT("GameLight"), bGame ? 1.f : 0.f);
                if (!bGame) continue;
                for (int32 k = 0; k < 3; ++k)
                {
                    MI->SetVectorParameterValue(*FString::Printf(TEXT("Lamp%dPos"), k), k < Nl ? Pos[k] : FLinearColor(0, 0, 0, 1));
                    MI->SetVectorParameterValue(*FString::Printf(TEXT("Lamp%dCol"), k), k < Nl ? Col[k] : FLinearColor(0, 0, 0, 1));
                }
                MI->SetVectorParameterValue(TEXT("Ambient"), GAmb);
                MI->SetVectorParameterValue(TEXT("SunDir"), FLinearColor(GSunL.X, GSunL.Y, GSunL.Z, 0)); MI->SetVectorParameterValue(TEXT("SunCol"), GSunC);
                if (Pt.bEye) { MI->SetVectorParameterValue(TEXT("EyeCentre"), FLinearColor(Cw.X, Cw.Y, Cw.Z, 1)); MI->SetVectorParameterValue(TEXT("EyeCol"), Nl ? FLinearColor(Col[0].R, Col[0].G, Col[0].B, 1) : GAmb); }   // 0x24B: the first lamp, else AmbientColor
            }
    }
#endif
}

void ANvActor::Build()
{
    bBuilt = true;
    UNvGame* G = Game.Get();
    if (!G || !G->Reader) return;
    FNvRefState& R = G->Ref(RefId);
    bDeadAtBuild = R.bDead;
    FString Err;
    if (!NvBuildLook(*G->Reader, R.Base, R.Items.Num() || R.bLoaded ? &R.Items : nullptr, R.Equipped.Num() || R.bDefaultWorn ? &R.Equipped : nullptr, Look, Err, G->PlayerLevel(), G, &Rolls)) { UE_LOG(LogNvActors, Warning, TEXT("actor %08X: %s"), uint32(RefId), *Err); return; }
    if (!R.bDefaultWorn)
    {   // port: 0x006047c0 TESNPC::InitDefaultWorn part: when the actor's 3D is first made, the best armour per slot is put on (EquipItem) and stays worn;
        //   items added later (AddItem: the pre-order packs at the start) are not put on by it. Left out: the best weapon (a4), the process's current ammo / armour reset.
        R.bDefaultWorn = true;
        if (!R.Equipped.Num()) for (int64 Id : Look.ArmorInSlot) if (Id) R.Equipped.Add(Id);
    }
    if (bFirstPerson) NvFirstPersonLook(*G->Reader, Look);
    { double V = 0; DefaultBlend = G->Rules().Gmst().TryGet(TEXT("fAnimationDefaultBlend"), V) ? float(V) : 0.f; AnimMult = G->Rules().Gmst().TryGet(TEXT("fAnimationMult"), V) ? float(V) : 1.f; }   // src: GMST fAnimationDefaultBlend, fAnimationMult (Animation_StartGroup 0x004949a0)
    bFemale = Look.bFemale;
    Skel = NvLoadSkeleton(*G->Reader, Look.Skeleton);
    if (!Skel->Ok()) { UE_LOG(LogNvActors, Warning, TEXT("actor %08X: skeleton %s: %s"), uint32(RefId), *Look.Skeleton, *Skel->Error); Skel.Reset(); return; }
    TArray<FString> Extra; { FNvRecord Rc; FString E; NvForms::FActor A; if (G->Reader->ReadRecord(Look.Base, Rc, E) && NvForms::NvReadActor(*G->Reader, Rc, A, E)) Extra = A.Animations; }
    Set = NvAnimSetFor(*G->Reader, Look.Skeleton, bFemale, Extra);
    if (bFirstPerson)
    {   // Camera1st (the eye, NvHud.cpp) at the camera: game model space -> UE (x, -y, z) cm, then the body turned so its forward (game +y = UE -y) is the camera's +x (U_FirstPersonPlace)
        const int32 CamBone = Skel->BoneOf(TEXT("Camera1st"));
        const FVector Cam = Skel->ModelUE.IsValidIndex(CamBone) ? Skel->ModelUE[CamBone].GetLocation() : FVector::ZeroVector;
        const FRotator Turn(0, 90, 0);
        SetActorRelativeRotation(Turn); SetActorRelativeLocation(Turn.RotateVector(-Cam));
        MakeParts();
        StartGroup(NvGIdle, true);
        UE_LOG(LogNvActors, Display, TEXT("first person: %s"), *Describe());
        return;
    }
    SetActorScale3D(FVector(Look.Scale * FMath::Max(R.Scale, 0.01f)));   // 0.01: UE side, not a game value (never a zero scale)
    BuildCollision();
    MakeParts();
    ApplyRef();
    UE_LOG(LogNvActors, Display, TEXT("%s"), *Describe());
}

void ANvActor::ClearParts()
{
    for (UShapeComponent* C : PickCaps) if (C) C->DestroyComponent();               // they hang on the lead's bones
    PickCaps.Reset();
    for (USkinnedMeshComponent* C : PartComps) if (C) C->DestroyComponent();
    PartComps.Reset(); Lead = nullptr; WeaponComp = nullptr;
}

void ANvActor::MakeParts()
{
#if WITH_EDITOR
    UNvGame* G = Game.Get();
    if (!G || !G->Reader || !Skel.IsValid()) return;
    ClearParts(); ++PartsSerial;
    for (const FNvPart& P : Look.Parts)
    {
        if (P.bMissing) continue;
        FString Why;
        USkeletalMesh* M = MakeSkin(*G->Reader, *Skel, P, P.RigidBone, PartFrame(*Skel, P), Why);
        if (!M) { UE_LOG(LogNvActors, Warning, TEXT("actor %08X: part %s (%s): %s"), uint32(RefId), *P.Label, *P.Model, *Why); continue; }
        USkinnedMeshComponent* K = Lead ? (USkinnedMeshComponent*)NewObject<USkeletalMeshComponent>(this, MakeUniqueObjectName(this, USkeletalMeshComponent::StaticClass(), M->GetFName()))
                                        : (USkinnedMeshComponent*)NewObject<UPoseableMeshComponent>(this, MakeUniqueObjectName(this, UPoseableMeshComponent::StaticClass(), M->GetFName()));
        K->SetMobility(EComponentMobility::Movable);
        K->SetSkinnedAssetAndUpdate(M);
        K->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        K->SetupAttachment(Visual);
        K->BoundsScale = 2.f;                                                       // UE side, not a game value (culling bounds margin)
        // fix: UE culls a part by the lead's rest-pose bounds (no physics asset). The first-person body's rest bounds sit at its root, ~1.7 m under the camera
        //   (NV_PIPARM log 2026-11-20: centre z -166 cm, radius 28), while pipboy.kf lifts the arm to the face: the arm was culled, only its shadow drawn.
        //   The game draws the first-person node in its own pass with no such cull (Main_DrawWorld_MTSetup1stPerson 0x00874c10, SetAlwaysDraw(1)).
        if (bFirstPerson) K->BoundsScale = 100.f;                                   // UE side: bounds that always hold the camera, so the body is never culled
        if (Lead) { K->bUseBoundsFromLeaderPoseComponent = true; K->SetLeaderPoseComponent(Lead); }   // every part has all the skeleton's bones: the first leads
        K->RegisterComponent();
        PartComps.Add(K);
        if (!Lead) Lead = Cast<UPoseableMeshComponent>(K);
    }
    if (USkeletalMesh* LM = Lead ? Cast<USkeletalMesh>(Lead->GetSkinnedAsset()) : nullptr)
    {   // UE side, not a game value: every part culls by the lead's bounds (bUseBoundsFromLeaderPoseComponent), so the lead's box is grown to hold all the parts; else the head, hair and eyes switch off when the body leaves the screen
        // ponytail: grows a cached mesh's box (never shrinks it), so an actor that shares the lead mesh may get a box a little too big; a per-component box (CalcBounds override) if that ever matters
        FBox All(ForceInit); for (USkinnedMeshComponent* C : PartComps) if (C && C->GetSkinnedAsset()) All += C->GetSkinnedAsset()->GetBounds().GetBox();
        const FBox Have = LM->GetBounds().GetBox();
        if (All.IsValid) { LM->SetPositiveBoundsExtension(LM->GetPositiveBoundsExtension() + (All.Max - Have.Max).ComponentMax(FVector::ZeroVector)); LM->SetNegativeBoundsExtension(LM->GetNegativeBoundsExtension() + (Have.Min - All.Min).ComponentMax(FVector::ZeroVector)); Lead->bComponentUseFixedSkelBounds = true; Lead->UpdateBounds(); }   // fixed: the parts then take this box (USkinnedMeshComponent::CalcMeshBound, the leader-fixed-bounds branch), x their BoundsScale 2 for the pose
        // fix (UE side): USkeletalMeshComponent::CalcBounds caches each part's box (bCachedLocalBoundsUpToDate) when it registers, before the lead had the fixed box, and a
        //   follower never refreshes it: every part kept its own rest-pose box (live log NVDOCPARTS 2026-11-20: eyes r4 at standing head height, gloves at the arms-out hands,
        //   not drawn for 1003 s), so a seated Doc or a zoomed dialogue camera culled hair, eyes, brows and hands. Drop the cache so each part takes the lead's box now.
        //   The game: a skinned part's bound follows its posed bones (NiSkinData bone bounds), so it is never culled while on screen; the whole-body box x 2 holds every pose.
        for (USkinnedMeshComponent* C : PartComps) if (C && C != Lead) { C->InvalidateCachedBounds(); C->UpdateBounds(); C->MarkRenderTransformDirty(); }
    }
    if (Lead && Skel.IsValid())                                                        // stand in the skeleton's rest pose until a clip is playing
    {
        for (int32 b = 0; b < Skel->Bones.Num() && b < Lead->BoneSpaceTransforms.Num(); ++b) { FNvBoneLocal L; L.T = Skel->Bones[b].T; L.Q = Skel->Bones[b].Q; L.S = Skel->Bones[b].S; Lead->BoneSpaceTransforms[b] = NvBoneToUE(L); }
        Lead->MarkRefreshTransformDirty();
    }
#endif
    UpdateCollision();
}

void ANvActor::Redress()
{
    UNvGame* G = Game.Get();
    if (!G || !G->Reader || !bBuilt || !Skel.IsValid()) return;
    FNvRefState& R = G->Ref(RefId);
    FString Err; FNvLook Fresh;
    if (!NvBuildLook(*G->Reader, Look.Base ? Look.Base : R.Base, &R.Items, R.Equipped.Num() || R.bDefaultWorn ? &R.Equipped : nullptr, Fresh, Err, G->PlayerLevel(), G, &Rolls)) return;
    if (bFirstPerson) NvFirstPersonLook(*G->Reader, Fresh);
    Look = MoveTemp(Fresh);
    MakeParts();
    if (bDrawn) SetWeaponDrawn(true);
    ApplyPose();
}

void ANvActor::ApplyRef()
{
    UNvGame* G = Game.Get();
    if (!G || bFirstPerson) return;
    FNvRefState& R = G->Ref(RefId);
    bool bShow = G->IsEnabled(RefId) && !R.bDeleted;   // destroyed does not hide (IsDestroyed 0x00477ba0 readers: no 3D code)
    // port: 0x00951a10 PlayerCharacter_Show1stPerson part: in first person the player's third-person 3D is culled (FUN_00450f90(!show)); it shows only in third person
    //   (the pawn's bThirdPerson, PlayerCharacter_SetFirstPerson 0x00950110). Left out: the iron-sights branch, the weapon sounds' listener follow, the magic node copy, lighting.
    if (RefId == NvPlayerRef && GetWorld())
        if (const APlayerController* PC = GetWorld()->GetFirstPlayerController()) if (const ANvPlayer* P = Cast<ANvPlayer>(PC->GetPawn())) bShow = bShow && P->bThirdPerson;
    if (!bUiHeld)
    {
        SetActorHiddenInGame(!bShow);
        SetActorEnableCollision(bShow);
        SetActorTransform(NvToUE(R.Pos, R.Rot, R.Scale * Look.Scale));
    }
    if (Skel.IsValid() && !FMath::IsNearlyEqual(GetActorScale3D().X, CtlScale, 1e-4f)) BuildCollision();   // SetScale on the reference: the controller shape is extents x scale
    UpdateCollision();
    ActorYawGame = float(R.Rot.Z);
    if (R.bDead && !bDead) PlayDeath();
    else if (!R.bDead && !bDead && CurrentGroup == NvGNone) StartGroup(NvGIdle, true);
}

void ANvActor::OnRefChanged(int64 Id, ENvRefChange What)
{
    if (Id != RefId) return;
    switch (What)
    {
    case ENvRefChange::Enabled: case ENvRefChange::Moved: ApplyRef(); break;
    case ENvRefChange::Dead: ApplyRef(); break;
    case ENvRefChange::Items: case ENvRefChange::Equipped: Redress(); break;
    case ENvRefChange::Look:
        Redress();
        if (UNvGame* G = Game.Get(); G && Skel.IsValid() && bFemale != Look.bFemale)
        {   // sex changed: the female animation set (NvAnimSetFor picks _female files)
            bFemale = Look.bFemale;
            TArray<FString> Extra; { FNvRecord Rc; FString E; NvForms::FActor A; if (G->Reader->ReadRecord(Look.Base, Rc, E) && NvForms::NvReadActor(*G->Reader, Rc, A, E)) Extra = A.Animations; }
            Set = NvAnimSetFor(*G->Reader, Look.Skeleton, bFemale, Extra);
        }
        break;
    case ENvRefChange::Destroyed: case ENvRefChange::Deleted: Destroy(); break;
    case ENvRefChange::Anim:
        if (UNvGame* G = Game.Get())
        {
            const int32 Gr = NvGroupByName(G->Ref(RefId).LastAnim);                      // PlayGroup / PlayIdle name: a group of the current set
            if (Gr >= 0) PlayGroup(Gr, false);
        }
        break;
    default: break;
    }
}

bool ANvActor::StartGroup(int32 Group, bool bLoop)
{
    UNvGame* G = Game.Get();
    if (!G || !G->Reader || !Set.IsValid() || !Skel.IsValid()) return false;
    const int32 Move = bSneak ? NvMoveSneak : NvMoveWalk;
    const int32 Weapon = bDrawn ? Look.WeaponAnim : 0;
    const int32 Section = FNvPoser::SectionOf(Group);
    if (Section < 0) return false;
    // The clip for (move, weapon): ResolveAnimGroup's own fallbacks (NvAnimSet::Resolve), then: standing instead of sneaking, no weapon instead of the weapon's own. A clip that moves only a few bones (h2hidle: the head,
    // 2hrdeath: the pelvis) is not refused: it is one running sequence among the others and takes only the bones it has tracks for, by priority (FNvPoser::Eval), as the game blends its sections.
    auto Try = [&](int32 InMove, int32 InWeapon) -> bool
    {
        const uint16 R = Set->Resolve(NvPackGroup(InMove, InWeapon, Group, false));
        if (R == 0xFFFF || (R & 0xFF) != Group) return false;                          // the game's last resort is the idle of the same set: not a stand-in for Death, Recoil ...
        const FString* File = Set->File(R, uint32(RefId));                              // variants (_A, _B): a fixed pick per actor
        if (!File) return false;
        if (CurrentGroup == Group && CurrentFile == *File && bLoopingNow == bLoop) return true;
        const TSharedPtr<const FKf> Kf = NvLoadKf(*G->Reader, *File);
        if (!Kf.IsValid() || Kf->Seqs.IsEmpty()) return false;
        FNvPlayer P; P.Kf = Kf; P.Seq = 0; P.Bind(*Skel);
        const FKfSeq* Old = Poser.L[Section].Cur.Valid() ? &Poser.L[Section].Cur.S() : nullptr;
        Poser.Start(Section, P, NvBlendTime(Old, Kf->Seqs[0], DefaultBlend, AnimMult));
        CurrentFile = *File; CurrentGroup = Group; bLoopingNow = bLoop; CurrentSection = Section;
        return true;
    };
    return Try(Move, Weapon) || (Move && Try(0, Weapon)) || (Weapon && Try(Move, 0)) || (Move && Weapon && Try(0, 0));
}

bool ANvActor::PlayGroup(int32 Group, bool bLoop) { return !bDead && StartGroup(Group, bLoop); }
// port: 0x007fd6c0 UpdatePlayerFaceScene part (the player's animation lines): Animation_ClearGroup(20), Animation_SkipUpdate(23), Animation_PlayGroup(0 = Idle, 1, -1, -1).
//   Here: every layer cleared (the bed's furniture pose too, which the game's Idle start replaces), then Idle looped. Left out: what ClearGroup 20 / SkipUpdate 23 do
//   exactly (not followed), SetAngle(0) on the player (the drawn body's turn is the face scene's own: FFaceScene).
void ANvActor::StandIdle()
{
    if (bDead) return;
    for (FNvLayer& L : Poser.L) L = FNvLayer();
    CurrentGroup = NvGNone; StartGroup(NvGIdle, true);
}

// Death. The game ragdolls the body (the skeleton's bhkRagdoll bodies and constraints) when no Death clip is played; that is not built (U_Ragdoll). With a Death clip of the set it plays once and holds its last frame;
// without one the animation stops and the last pose stays (no tipping, no invented lying-down).
// port: 0x0070ee80 UpdatePipboyWaiver part (state 2): time = -sequence offset + TESAnimGroup::GetActionTime 0x005f3780 (1), the animation updated to it once.
//   Action 1 of a Start / Hit / End group is "Hit" (src: exe table PTR_s_Start_01199a50 rows Start, Hit, End). Here: the clip's own text key of that name.
bool ANvActor::JumpToTextKey(const TCHAR* Key)
{
    for (FNvLayer& Ly : Poser.L)
    {
        if (!Ly.Cur.Valid()) continue;
        const bool bTime = FCString::IsNumeric(Key);                       // test tool (nv.PipTime): a key time in seconds instead of a key name (on the layer whose clip has "Hit")
        const FKfSeq& S = Ly.Cur.S(); const int32 K = S.TextKeyIndex(bTime ? TEXT("Hit") : Key);
        if (K == INDEX_NONE) continue;
        Ly.Cur.Speed = 1.f; Ly.Cur.Elapsed = ((bTime ? FCString::Atof(Key) : S.Keys[K].Time) - S.Start) / FMath::Max(S.Freq, 1e-3f);
        Ly.Blend = 1.f; Ly.Prev = FNvPlayer(); Ly.From.Reset();          // Animation_UpdateBipOnly: the pose is the sequence's at that time, no blend
        ApplyPose();
        return true;
    }
    return false;
}

void ANvActor::PlayDeath()
{
    if (bDead) return;
    bool bClip = StartGroup(NvGDeath, false);
    if (!bClip && bDrawn) { bDrawn = false; bClip = StartGroup(NvGDeath, false); }   // the death clips are per weapon type
    bDead = true;
    if (bClip)
    {
        if (bDeadAtBuild) { FNvLayer& Ly = Poser.L[FMath::Max(CurrentSection, 0)]; if (Ly.Cur.Valid()) { Ly.Cur.Elapsed = Ly.Cur.S().Length() + 1.f; Ly.Blend = 1.f; Ly.Prev = FNvPlayer(); } }
    }
    else
    {
        bFrozen = true;                                                                 // animation stops, the pose as it is stays
        UE_LOG(LogNvActors, Display, TEXT("actor %08X: no Death clip for this skeleton: animation stopped, pose kept (ragdoll not built)"), uint32(RefId));
    }
    UpdateCollision();
}

// ---- collision. Channel mapping (UE side, the game's layer matrix is not readable: U_PickRule): the controller capsules are Pawn objects that block Pawn (the player's capsule bumps into them: the game's controllers
// collide, PlayerCharacter::GetActorFromPhysicsController 0x00967a00 reads the bumped controller) and Visibility (the crosshair pick). A dead actor's ragdoll bodies are PhysicsBody objects that block Visibility only.
namespace
{
    FVector UeLocal(const FVector3f& G) { return FVector(G.X, -G.Y, G.Z) * NvUnitCm; }          // game axes (x east, y north) -> UE (x, -y, z), cm
    void SetupBody(UPrimitiveComponent* C, bool bMove)
    {
        C->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
        C->SetCollisionObjectType(bMove ? ECC_Pawn : ECC_PhysicsBody);
        C->SetCollisionResponseToAllChannels(ECR_Ignore);
        if (bMove) C->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
        C->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
        C->CanCharacterStepUpOn = ECB_No;                                                       // UE side: the player does not stand on a head
        C->SetCanEverAffectNavigation(false);
    }
}

// The controller shape (NvControllerShape): one to three capsules from the skeleton's BSBound x the actor's scale. The actor's own scale is applied by UE to its components, so sizes and places are divided by it.
void ANvActor::BuildCollision()
{
    for (UCapsuleComponent* C : BodyCaps) if (C) C->DestroyComponent();
    BodyCaps.Reset();
    if (Capsule) Capsule->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    CtlShape = FNvCtlShape(); CtlScale = 0;
    if (!Skel.IsValid() || !Capsule) return;
    const float S = FMath::Max(GetActorScale3D().X, 0.01f);                                     // 0.01: UE side, never a zero scale
    CtlScale = GetActorScale3D().X;
    if (!NvControllerShape(Skel->Bound, S, CtlShape))
    {
        UE_LOG(LogNvActors, Warning, TEXT("actor %08X: skeleton %s has no BSBound: no collision body (U_ActorBody)"), uint32(RefId), *Look.Skeleton);
        return;
    }
    const float InvS = 1.f / S;
    for (int32 i = 0; i < CtlShape.Caps.Num(); ++i)
    {
        const FNvCtlCapsule& K = CtlShape.Caps[i];
        UCapsuleComponent* C = Capsule;
        if (i > 0)
        {
            C = NewObject<UCapsuleComponent>(this, MakeUniqueObjectName(this, UCapsuleComponent::StaticClass(), TEXT("BodyCap")));
            C->SetupAttachment(GetRootComponent());
            C->RegisterComponent();
            BodyCaps.Add(C);
        }
        const FVector A = UeLocal(K.A), B = UeLocal(K.B), Axis = B - A;
        const float Rad = K.Radius * float(NvUnitCm), Half = float(Axis.Size() * 0.5) + Rad;     // a UE capsule's half height includes its caps
        C->SetCapsuleSize(Rad * InvS, Half * InvS);
        C->SetRelativeLocationAndRotation((A + B) * 0.5 * InvS, Axis.IsNearlyZero() ? FQuat::Identity : FQuat::FindBetweenNormals(FVector::UpVector, Axis.GetSafeNormal()));
        SetupBody(C, true);
    }
}

// Alive: the controller (the game's pick hits its layer-30 collidable). Dead: the controller is out and the skeleton's own ragdoll bodies are what the pick hits (MobileObject_InitHavok 0x00930c70 attaches the
// ragdoll of a dead actor; ViewCaster::FindActivateREFR 0x00631d60 takes any collidable whose 3D maps to a reference). The bodies are built once, on the lead's posed bones (an actor without a lead, a non-editor build, has none).
void ANvActor::UpdateCollision()
{
    UNvGame* G = Game.Get();
    if (!G) return;
    FNvRefState& R = G->Ref(RefId);
    const bool bShow = G->IsEnabled(RefId) && !R.bDeleted;   // destroyed does not hide (IsDestroyed 0x00477ba0 readers: no 3D code)
    const bool bGone = R.bDead || bDead;
    const ECollisionEnabled::Type Live = bShow && !bGone && CtlShape.Ok() ? ECollisionEnabled::QueryOnly : ECollisionEnabled::NoCollision;
    if (Capsule) Capsule->SetCollisionEnabled(Live);
    for (UCapsuleComponent* C : BodyCaps) if (C) C->SetCollisionEnabled(Live);
    if (bGone && PickCaps.Num() == 0 && Lead && Skel.IsValid())
    {
        TArray<FNvPickBody> Bodies; NvPickBodies(*Skel, Bodies);
        for (const FNvPickBody& P : Bodies)
        {
            const int32 Bi = Skel->BoneOf(P.Bone);
            if (Bi == INDEX_NONE || P.Prim.Kind > 2) continue;                                   // a cylinder is not built (no UE shape of its own: not approximated)
            UShapeComponent* C = nullptr; FTransform At;
            if (P.Prim.Kind == 2)                                                                 // box: axes scaled by the body's frame; flip y to keep the basis right handed after the mirror
            {
                UBoxComponent* Bx = NewObject<UBoxComponent>(this, MakeUniqueObjectName(this, UBoxComponent::StaticClass(), TEXT("PickBox")));
                const FNifXf& F = P.Prim.Frame;
                const FVector X = UeLocal(F.X) / NvUnitCm, Y = -UeLocal(F.Y) / NvUnitCm, Z = UeLocal(F.Z) / NvUnitCm;
                Bx->SetBoxExtent(FVector(P.Prim.Half.X * X.Size(), P.Prim.Half.Y * Y.Size(), P.Prim.Half.Z * Z.Size()) * NvUnitCm);
                At = FTransform(FMatrix(X.GetSafeNormal(), Y.GetSafeNormal(), Z.GetSafeNormal(), FVector::ZeroVector).ToQuat(), UeLocal(F.T));
                C = Bx;
            }
            else                                                                                  // capsule / sphere (a sphere: both ends equal)
            {
                UCapsuleComponent* Cp = NewObject<UCapsuleComponent>(this, MakeUniqueObjectName(this, UCapsuleComponent::StaticClass(), TEXT("PickCap")));
                const FVector A = UeLocal(P.Prim.A), B = UeLocal(P.Prim.B), Axis = B - A;
                const float Rad = P.Prim.Radius * float(NvUnitCm);
                Cp->SetCapsuleSize(Rad, float(Axis.Size() * 0.5) + Rad);
                At = FTransform(Axis.IsNearlyZero() ? FQuat::Identity : FQuat::FindBetweenNormals(FVector::UpVector, Axis.GetSafeNormal()), (A + B) * 0.5);
                C = Cp;
            }
            FTransform Rel = At.GetRelativeTransform(Skel->ModelUE[Bi]); Rel.SetScale3D(FVector::OneVector);   // the shape in its bone's space: it follows the bone as the pose moves
            C->SetupAttachment(Lead, Skel->Names[Bi]);
            C->SetRelativeTransform(Rel);
            C->RegisterComponent();
            SetupBody(C, false);
            PickCaps.Add(C);
        }
    }
    for (UShapeComponent* C : PickCaps) if (C) C->SetCollisionEnabled(bShow && bGone ? ECollisionEnabled::QueryOnly : ECollisionEnabled::NoCollision);
}

void ANvActor::SetSneaking(bool bInSneak) { if (bSneak != bInSneak) { bSneak = bInSneak; ChooseLocomotion(); } }

// The weapon model hangs on the node its own "Prn" extra data names (BipedAnim::AttachFaceGenNode @fnv 0x004ae250: the parent is found by that name in the actor's skeleton); that is where it sits holstered.
// Drawn, the game puts it on the skeleton's "Weapon" node (BipedAnim 0x004ab... searches the root for "Weapon"; the Equip clip's "prn:" key moves it). A model with no Prn, or a Prn node this skeleton lacks, is not drawn.
void ANvActor::SetWeaponDrawn(bool bInDrawn)
{
    bDrawn = bInDrawn;
#if WITH_EDITOR
    if (WeaponComp) { WeaponComp->DestroyComponent(); PartComps.Remove(WeaponComp); WeaponComp = nullptr; }
    UNvGame* G = Game.Get();
    if (Lead && G && G->Reader && Skel.IsValid() && !Look.WeaponModel.IsEmpty() && AssetExists(*G->Reader, Look.WeaponModel))
    {
        FString Prn;
        { TArray<uint8> Bytes; FNif N; FString E; if (G->Reader->ReadAsset(Look.WeaponModel, Bytes, E) && N.Parse(Bytes, E)) Prn = N.Prn; }
        const FString Bone = bDrawn ? FString(TEXT("Weapon")) : Prn;
        const int32 WB = Bone.IsEmpty() ? INDEX_NONE : Skel->BoneOf(Bone);
        FNvPart P; P.Model = Look.WeaponModel; P.Label = TEXT("weapon");
        FString Why;
        USkeletalMesh* M = WB == INDEX_NONE ? nullptr : MakeSkin(*G->Reader, *Skel, P, Bone, Skel->ModelUE[WB], Why);
        if (M)
        {
            USkeletalMeshComponent* K = NewObject<USkeletalMeshComponent>(this, MakeUniqueObjectName(this, USkeletalMeshComponent::StaticClass(), M->GetFName()));
            K->SetMobility(EComponentMobility::Movable); K->SetSkinnedAssetAndUpdate(M); K->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            K->SetupAttachment(Visual); K->bUseBoundsFromLeaderPoseComponent = true; K->SetLeaderPoseComponent(Lead); K->RegisterComponent();
            WeaponComp = K; PartComps.Add(K);
        }
        else UE_LOG(LogNvActors, Display, TEXT("actor %08X: weapon %s not drawn: %s"), uint32(RefId), *Look.WeaponModel, WB == INDEX_NONE ? (Bone.IsEmpty() ? TEXT("the model names no Prn node") : TEXT("the skeleton has no such node")) : *Why);
    }
#endif
    ChooseLocomotion();
}

// ---------------------------------------------------------------- animation objects (ANIO): the prop an idle puts on the actor (a cup, a cigarette, a broom)
// src: the idle's loader (animation.cpp 0x004965d0) asks the data handler for the 1st and 2nd ANIO whose animation (DATA) is that idle (TESDataHandler 0x0046fd50, list order) and attaches each with
// BipedAnim_LoadAndAttachAddOn (bipedanim.cpp ~2097): a copy of the model, its alternate textures, translation zero / rotation identity, parented by the model's own "Prn" node name (0x004ae250);
// with no such node it goes on the actor's root. They live as long as that loaded idle.
static FNvUnproven U_AnioPalette(TEXT("Actors"), TEXT("animation objects: only one moved node per prop follows the idle's .kf; a skinned prop is not done (visibility tracks: ported)"),
    TEXT("todo: 0x004965d0 LocalAnimIdle: 0x004965d0 adds the prop's nodes to the idle's controller-manager object palette (AddObjectToPaletteRecursive), so the idle's .kf can move / show / hide nodes inside the prop; here the first transform track that names a prop node moves the whole prop (40 of 116 prop idles have such a track), taken as a child of the prop's root; other props are one rigid piece on their Prn bone. A skinned add-on is refused by the game too (warning 'Tyring to add skinned object'). ANIO order = the reader's record list order (the data handler's list order was not compared)"));
int32 NvAnimObjectsOf(UNvGameReader& Reader, int64 Idle, int64 Out[2])
{
    static FCriticalSection Lock; static TMap<int64, TArray<int64>> ByIdle; static int32 Gen = -1;
    FScopeLock L(&Lock);
    if (Gen != Reader.Generation)
    {
        ByIdle.Reset(); Gen = Reader.Generation;
        for (int64 Id : Reader.ListRecords(TEXT("ANIO")))
        {
            FNvRecord Rec; NvForms::FAnimObject O; FString E;
            if (Reader.ReadRecord(Id, Rec, E) && NvForms::NvReadAnimObject(Reader, Rec, O, E) && O.Animation) ByIdle.FindOrAdd(O.Animation).Add(Id);
        }
    }
    Out[0] = Out[1] = 0; int32 N = 0;
    if (const TArray<int64>* A = ByIdle.Find(Idle)) for (int32 I = 0; I < A->Num() && N < 2; ++I) Out[N++] = (*A)[I];
    return N;
}

void ANvActor::SetAnimObjects(int64 Idle)
{
    for (USkinnedMeshComponent* C : AnimObjectComps) if (C) { PartComps.Remove(C); C->DestroyComponent(); }
    AnimObjectComps.Reset(); PropTracks.Reset();
#if WITH_EDITOR
    UNvGame* G = Game.Get(); int64 Ids[2];
    if (!Idle || !Lead || !G || !G->Reader || !Skel.IsValid()) return;
    const int32 N = NvAnimObjectsOf(*G->Reader, Idle, Ids);
    for (int32 I = 0; I < N; ++I)
    {
        FNvRecord Rec; NvForms::FAnimObject O; FString E, Why;
        if (!G->Reader->ReadRecord(Ids[I], Rec, E) || !NvForms::NvReadAnimObject(*G->Reader, Rec, O, E) || O.Models[0].Path.IsEmpty()) continue;
        FNvPart P; P.Model = NvMeshPath(O.Models[0].Path); P.Label = TEXT("animation object"); P.Source = Ids[I];
        for (const NvForms::FAltTex& A : O.Models[0].Alt) P.Swaps.Add({A.Name, A.Index, A.Texture});
        FString Prn; bool bSkinned = false; int32 Track = INDEX_NONE; FNifXf NodeRest; const TSharedPtr<const FKf> Clip = G->Ref(RefId).IdleClip; TArray<int32> VisTracks;
        {
            TArray<uint8> Bytes; FNif Nif; if (!G->Reader->ReadAsset(P.Model, Bytes, E) || !Nif.Parse(Bytes, E)) continue; Prn = Nif.Prn; for (const FNifShape& S : Nif.Shapes) bSkinned |= S.bSkinned;
            // the idle's .kf may move a node of the prop itself (the prop's nodes are in the idle's object palette: animation.cpp 0x004965d0 AddObjectToPaletteRecursive), e.g. Doc's Reflectron, whose
            // shapes sit far from the model origin under a node that only that track brings to the hand.
            // ponytail: one moved node per prop, taken as hanging directly under the prop's root, and the whole prop follows it; a prop with several moved nodes needs a real node tree here
            if (Clip && Clip->Seqs.Num()) for (int32 T = 0; T < Clip->Seqs[0].Tracks.Num() && Track == INDEX_NONE; ++T)
                if (Clip->Seqs[0].Tracks[T].bTransform) for (const auto& Nd : Nif.NodeAt) if (Nd.Key.Equals(Clip->Seqs[0].Tracks[T].Node, ESearchCase::IgnoreCase)) { Track = T; NodeRest = Nd.Value; break; }
            // FNif keeps the points of shapes under a moving node relative to that node (FNifShape::Anim); a prop with a shape outside it stays one rigid piece
            if (Track != INDEX_NONE) for (const FNifShape& S : Nif.Shapes) if (S.Pos.Num() && S.Anim < 0) { Track = INDEX_NONE; break; }
            // port: 0x004965d0 LocalAnimIdle part: the prop's nodes are in the idle's object palette, so the .kf's NiVisController tracks naming one of them show / hide it
            //   (NiAVObject app-culled). Left out: a hidden node inside the prop hides the whole prop here (one mesh per prop).
            if (Clip && Clip->Seqs.Num()) for (int32 T = 0; T < Clip->Seqs[0].Tracks.Num(); ++T)
            {
                const FKfTrack& Tr = Clip->Seqs[0].Tracks[T];
                if (Tr.bBool && Tr.CtrlType == TEXT("NiVisController") && (Nif.NodeAt.Contains(Tr.Node) || Nif.Shapes.ContainsByPredicate([&](const FNifShape& S) { return S.Name.Equals(Tr.Node, ESearchCase::IgnoreCase); }))) VisTracks.Add(T);
            }
        }
        if (bSkinned) { UE_LOG(LogNvActors, Display, TEXT("actor %08X: animation object %s is skinned: not attached (the game refuses it too)"), uint32(RefId), *P.Model); continue; }
        int32 Bone = Prn.IsEmpty() ? INDEX_NONE : Skel->BoneOf(Prn);
        if (Bone == INDEX_NONE) Bone = 0;                       // no Prn node on the skeleton: the actor's root
        const FString BoneName = Skel->Bones.IsValidIndex(Bone) ? Skel->Bones[Bone].Name : FString();
        if (Track != INDEX_NONE && !BoneName.IsEmpty())
        {
            // the mesh (points relative to the moved node) stands alone and is attached to the Prn bone; TickAnimObjects sets the node's transform from the track
            USkeletalMesh* M = MakeSkin(*G->Reader, *Skel, P, Skel->Bones[0].Name, FTransform::Identity, Why);
            if (!M) { UE_LOG(LogNvActors, Display, TEXT("actor %08X: animation object %s not drawn: %s"), uint32(RefId), *P.Model, *Why); continue; }
            USkeletalMeshComponent* K = NewObject<USkeletalMeshComponent>(this, MakeUniqueObjectName(this, USkeletalMeshComponent::StaticClass(), M->GetFName()));
            K->SetMobility(EComponentMobility::Movable); K->SetSkinnedAssetAndUpdate(M); K->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            K->SetupAttachment(Lead, Skel->Names[Bone]); K->RegisterComponent();
            AnimObjectComps.Add(K); PartComps.Add(K);
            FPropTrack& PT = PropTracks.AddDefaulted_GetRef(); PT.Comp = K; PT.Kf = Clip; PT.Track = Track; PT.Rest = NvUeXf(NodeRest); PT.VisTracks = VisTracks;
            UE_LOG(LogNvActors, Display, TEXT("actor %08X: animation object %08X %s on %s, moved by the idle's track '%s' (idle %08X)"), uint32(RefId), uint32(Ids[I]), *P.Model, *BoneName, *Clip->Seqs[0].Tracks[Track].Node, uint32(Idle));
            continue;
        }
        USkeletalMesh* M = BoneName.IsEmpty() ? nullptr : MakeSkin(*G->Reader, *Skel, P, BoneName, Skel->ModelUE[Bone], Why);
        if (!M) { UE_LOG(LogNvActors, Display, TEXT("actor %08X: animation object %s not drawn: %s"), uint32(RefId), *P.Model, *Why); continue; }
        USkeletalMeshComponent* K = NewObject<USkeletalMeshComponent>(this, MakeUniqueObjectName(this, USkeletalMeshComponent::StaticClass(), M->GetFName()));
        K->SetMobility(EComponentMobility::Movable); K->SetSkinnedAssetAndUpdate(M); K->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        K->SetupAttachment(Visual); K->bUseBoundsFromLeaderPoseComponent = true; K->SetLeaderPoseComponent(Lead); K->RegisterComponent();
        AnimObjectComps.Add(K); PartComps.Add(K);
        if (VisTracks.Num()) { FPropTrack& PT = PropTracks.AddDefaulted_GetRef(); PT.Comp = K; PT.Kf = Clip; PT.Track = INDEX_NONE; PT.VisTracks = VisTracks; }   // shown / hidden by the idle only
        UE_LOG(LogNvActors, Display, TEXT("actor %08X: animation object %08X %s on %s (idle %08X), %d visibility track(s)"), uint32(RefId), uint32(Ids[I]), *P.Model, *BoneName, uint32(Idle), VisTracks.Num());
    }
#endif
}

// The prop node's local transform at the idle's key time (relative to the Prn bone it hangs on); a channel the track does not move keeps the node's own value.
void ANvActor::TickAnimObjects(float KeyTime)
{
    for (const FPropTrack& PT : PropTracks)
    {
        USceneComponent* C = PT.Comp.Get(); if (!C || !PT.Kf || PT.Kf->Seqs.IsEmpty()) continue;
        const FKfSeq& Q = PT.Kf->Seqs[0];
        bool bShow = true;   // NiVisController: the bool key at or before the key time (step keys), else the interpolator's own value; any track off hides the prop
        for (int32 V : PT.VisTracks)
            if (Q.Tracks.IsValidIndex(V))
            {
                const FKfTrack& Tr = Q.Tracks[V]; uint8 On = Tr.PoseB;
                for (int32 K = 0; K < Tr.Bool.Num(); ++K) if (Tr.Bool.Time[K] <= KeyTime) On = Tr.Bool.Val[K];
                if (On == 0) bShow = false;
            }
        if (PT.VisTracks.Num()) C->SetVisibility(bShow);
        if (!Q.Tracks.IsValidIndex(PT.Track)) continue;
        FNvBoneLocal L; uint8 Mask = 0;
        Q.Sample(PT.Track, FMath::Max(0.f, KeyTime - Q.Start), L.T, L.Q, L.S, Mask);
        FTransform X = NvBoneToUE(L);
        if (!(Mask & 1)) X.SetLocation(PT.Rest.GetLocation()); if (!(Mask & 2)) X.SetRotation(PT.Rest.GetRotation()); if (!(Mask & 4)) X.SetScale3D(PT.Rest.GetScale3D());
        C->SetRelativeTransform(X);
    }
}

void ANvActor::SetMove(FVector V, bool bRunning) { GameVel = V; bRun = bRunning; ChooseLocomotion(); }

// port: 0x00895110 Actor_PickAnimations part (the movement group): the movement flags in order, forward (1) -> 3, back (2) -> 4, left (4) -> 5, right (8) -> 6; with the run
//   flag (0x200) the fast groups 7-10 (sneak too: the sneak move type only picks the file set). Left out: 0x10 / 0x20 (turn left / right -> groups 15 / 16), the weapon-out
//   group 0xe4 directions, the action / special-action branches. The flags here come from the velocity relative to the heading (an axis counts when its part of the
//   velocity is over 1% of the speed): the mover's own flag rule is U_Direction.
void ANvActor::ChooseLocomotion()
{
    if (bDead || !bBuilt || !Set.IsValid()) return;
    const double Speed = FVector2D(GameVel.X, GameVel.Y).Size();
    int32 Group = NvGIdle;
    if (Speed > UE_KINDA_SMALL_NUMBER)
    {
        const double Th = ActorYawGame;                                                // heading 0 faces +y (north), turning clockwise: forward = (sin, cos)
        const double Fw = GameVel.X * FMath::Sin(Th) + GameVel.Y * FMath::Cos(Th), Rt = GameVel.X * FMath::Cos(Th) - GameVel.Y * FMath::Sin(Th);
        const double Eps = Speed * 0.01;
        const int32 Dir = Fw > Eps ? 0 : Fw < -Eps ? 1 : Rt < -Eps ? 2 : 3;          // flags 1 forward, 2 back, 4 left, 8 right, in that order
        Group = (bRun ? NvGFastForward : NvGForward) + Dir;
    }
    if (!StartGroup(Group, true)) StartGroup(NvGIdle, true);
    // port: 0x00895110 Actor_PickAnimations part (its end): section 1 still has a sequence and the picked group is not a section-1 group -> Animation_BlendOut(1) 0x004994f0,
    //   unless that sequence is the special idle (Animation_SpecialIdleGetSequence) or is not active (FUN_008041a0 != 1: a 17-byte field getter on the sequence, taken as its
    //   state = animating; here a valid layer). The fade: Animation_BlendOut's own time (fAnimationDefaultBlend or GetMaxByte frames / 30, / fAnimationMult = NvBlendOutTime);
    //   its section-1 reset of the accumulated node translation (m_kNodeTranslation) has no counterpart here. So a stop fades the walk out. (Was: the walk kept
    //   looping in section 1 under the idle: Doc walked on the spot after his walk to the tester, 2026-11-20 live log NVDOCDRAW.) Left out: the action-sequence test (action40 /
    //   GetActionSequence: no actions tracked here), the player's first-person animation.
    if (FNvPoser::SectionOf(Group) != 1 && Poser.L[1].Cur.Valid())
    {
        UNvGame* G = Game.Get();
        const bool bSpecialIdle = G && G->Ref(RefId).IdleClip.IsValid() && G->Ref(RefId).IdleClip == Poser.L[1].Cur.Kf;
        if (!bSpecialIdle) Poser.BlendOut(1, NvBlendOutTime(Poser.L[1].Cur.S(), DefaultBlend, AnimMult));
    }
}

void ANvActor::ApplyPose()
{
    if (!Lead || !Skel.IsValid()) return;
    Poser.Eval(*Skel, Pose);
    NvApplyLookIK(*this, *Skel, Pose);                                         // bhkRagdollController_DoRagdollAnim 0x00c7d630: the look-at after the animation, before the nodes
    const int32 N = FMath::Min(Pose.Num(), Lead->BoneSpaceTransforms.Num());
    for (int32 i = 0; i < N; ++i) Lead->BoneSpaceTransforms[i] = NvBoneToUE(Pose[i]);
    Lead->MarkRefreshTransformDirty();
}

// ================================================================ wiring for the world
void NvSpawnActorsFor(UWorld* World, const TArray<int64>& ActorRefs)
{
    UGameInstance* GI = World ? World->GetGameInstance() : nullptr;
    UNvGame* G = GI ? GI->GetSubsystem<UNvGame>() : nullptr;
    if (!G || !G->Reader) return;
    for (int64 Id : ActorRefs)
    {
        if (GActors.FindRef(Id).IsValid()) continue;
        FNvRefState& R = G->Ref(Id);
        if (!R.bLoaded || R.bDeleted) continue;
        if (R.BaseSig != TEXT("NPC_") && R.BaseSig != TEXT("CREA") && R.BaseSig != TEXT("LVLN") && R.BaseSig != TEXT("LVLC")) continue;
        if (!R.bPackageInitialized) { R.bPackageInitialized=true; NvEvaluateActorPackage(*G,Id,true); } // src: LowProcess::SetMobileObjectState 0090c3e0, before high-process/3D initialization.
        FActorSpawnParameters Sp; Sp.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        ANvActor* A = World->SpawnActor<ANvActor>(ANvActor::StaticClass(), NvToUE(R.Pos, R.Rot, R.Scale), Sp);
        if (!A) continue;
        A->Init(G, Id);
        GActors.Add(Id, A);
    }
}

void NvDespawnActors(const TArray<int64>& ActorRefs)
{
    for (int64 Id : ActorRefs)
    {
        TWeakObjectPtr<ANvActor> A;
        if (GActors.RemoveAndCopyValue(Id, A) && A.IsValid()) A->Destroy();
    }
}

// ================================================================ the "Actors" check
namespace
{
    struct FNifInfo { bool bOk = false; FString Err; int32 Shapes = 0, Skinned = 0; TArray<FString> Textures; TMap<FString, FVector3f> BindAt; };   // BindAt: each skin bone's spot in the part's own bind pose (game units)

    const FNifInfo& InfoOf(UNvGameReader& R, TMap<FString, FNifInfo>& Cache, const FString& Path)
    {
        if (const FNifInfo* H = Cache.Find(Path)) return *H;
        FNifInfo& I = Cache.Add(Path);
        TArray<uint8> Bytes; FNif N;
        if (!R.ReadAsset(Path, Bytes, I.Err) || !N.Parse(Bytes, I.Err)) return I;
        I.bOk = true;
        for (const FNifShape& S : N.Shapes)
        {
            if (S.Pos.IsEmpty() || S.Index.IsEmpty() || (S.Shader.IsEmpty() && S.Textures.IsEmpty())) continue;
            ++I.Shapes; if (S.bSkinned) ++I.Skinned;
            if (S.bSkinned && S.BoneAt.Num() == S.Bones.Num()) for (int32 b = 0; b < S.Bones.Num(); ++b) I.BindAt.Add(S.Bones[b].ToLower(), S.BoneAt[b].T);
            for (int32 t = 0; t < FMath::Min(2, S.Textures.Num()); ++t) if (!S.Textures[t].IsEmpty()) I.Textures.AddUnique(TexKey(S.Textures[t]));
        }
        return I;
    }

    // ACHR / ACRE refs of a cell
    void ActorRefsOf(UNvGameReader& R, int64 Cell, TArray<int64>& Out)
    {
        for (int64 Ref : R.ListCellReferences(Cell)) { FNvRecord Rc; if (ReadRec(R, Ref, Rc) && (Rc.Signature == TEXT("ACHR") || Rc.Signature == TEXT("ACRE"))) Out.AddUnique(Ref); }
    }
    bool CellGrid(UNvGameReader& R, int64 Cell, FIntPoint& G)
    {
        FNvRecord C; if (!ReadRec(R, Cell, C)) return false;
        for (const FNvField& F : C.Fields) if (F.Signature == TEXT("XCLC") && F.Bytes.Num() >= 8) { int32 X, Y; FMemory::Memcpy(&X, F.Bytes.GetData(), 4); FMemory::Memcpy(&Y, F.Bytes.GetData() + 4, 4); G = FIntPoint(X, Y); return true; }
        return false;
    }

    bool ActorsCheck(UNvGameReader& R, const FString& Params, FString& Report)
    {
        using namespace NvForms;
        const double T0 = FPlatformTime::Seconds();
        Report += TEXT("ACTORS CHECK (bodies and animation)\n\n");
        bool bOk = NvAnimCheck(R, Report);

        // ---- c: every actor placed in the Goodsprings exterior (5 x 5 cells) and in Doc Mitchell's house
        Report += TEXT("\nC. PLACED ACTORS (Goodsprings exterior 5x5 cells + the cell of ref 00104C0F)\n");
        FNvLocation Doc; FString E;
        TArray<int64> Refs; FString Where;
        if (!R.ReadLocation(0x104C0F, Doc, E)) { Report += TEXT("ref 00104C0F not found: ") + E + TEXT("\n"); return false; }
        Report += FString::Printf(TEXT("ref 00104C0F is in cell %08X '%s' (%s), world %08X\n"), uint32(Doc.CellId), *Doc.CellEditorId, Doc.HasExteriorGrid ? TEXT("exterior") : TEXT("interior"), uint32(Doc.WorldId));
        TArray<int64> HouseRefs; ActorRefsOf(R, Doc.CellId, HouseRefs);
        FIntPoint Centre(MAX_int32, MAX_int32); int64 World = Doc.WorldId;
        if (Doc.HasExteriorGrid) Centre = Doc.ExteriorGrid;
        else
            for (int64 Ref : R.ListCellReferences(Doc.CellId))                          // the house's door out: its XTEL target stands in the exterior cell
            {
                FNvRecord Rc; FRef F;
                if (!ReadRec(R, Ref, Rc) || Rc.Signature != TEXT("REFR") || !NvReadRef(R, Rc, F, E) || !F.HasTeleport || !F.TeleportDoor) continue;
                FNvLocation Out; const bool bRead = R.ReadLocation(F.TeleportDoor, Out, E);
                Report += FString::Printf(TEXT("house door %08X -> door %08X: %s, cell %08X '%s' '%s', grid %s (%d, %d), position (%.0f, %.0f, %.0f), world %08X\n"), uint32(Ref), uint32(F.TeleportDoor), bRead ? TEXT("read") : *E, uint32(Out.CellId), *Out.CellEditorId, *Out.CellName, Out.HasExteriorGrid ? TEXT("yes") : TEXT("no"), Out.ExteriorGrid.X, Out.ExteriorGrid.Y, Out.GamePosition.X, Out.GamePosition.Y, Out.GamePosition.Z, uint32(Out.WorldId));
                if (bRead && Out.HasPosition) { Centre = FIntPoint(FMath::FloorToInt(Out.GamePosition.X / NvCellUnits), FMath::FloorToInt(Out.GamePosition.Y / NvCellUnits)); World = Out.WorldId; break; }   // by position: a door's CELL can be the worldspace's persistent cell (grid 0, 0 in its XCLC)
            }
        if (Centre.X == MAX_int32) { Report += TEXT("no exterior door found from the house: exterior part not checked\n"); bOk = false; }
        TArray<int64> ExtRefs; int32 ExtCells = 0, Persistent = 0;
        if (Centre.X != MAX_int32)
        {
            Report += FString::Printf(TEXT("Goodsprings centre cell grid (%d, %d) in world %08X; exterior cells %d..%d x %d..%d\n"), Centre.X, Centre.Y, uint32(World), Centre.X - 2, Centre.X + 2, Centre.Y - 2, Centre.Y + 2);
            for (int64 Cell : R.ListWorldCells(World))
            {
                FIntPoint Gd; FNvRecord Cr;
                if (ReadRec(R, Cell, Cr) && !(Cr.Flags & 0x400) && CellGrid(R, Cell, Gd)) { if (FMath::Abs(Gd.X - Centre.X) <= 2 && FMath::Abs(Gd.Y - Centre.Y) <= 2) { ++ExtCells; ActorRefsOf(R, Cell, ExtRefs); } }
                else                                                                 // the worldspace's persistent cell: refs standing in the square
                    for (int64 Ref : R.ListCellReferences(Cell))
                    {
                        FNvRecord Rc; FRef F;
                        if (!ReadRec(R, Ref, Rc) || (Rc.Signature != TEXT("ACHR") && Rc.Signature != TEXT("ACRE")) || !NvReadRef(R, Rc, F, E)) continue;
                        const FIntPoint Gp(FMath::FloorToInt(F.Position.X / NvCellUnits), FMath::FloorToInt(F.Position.Y / NvCellUnits));
                        if (FMath::Abs(Gp.X - Centre.X) <= 2 && FMath::Abs(Gp.Y - Centre.Y) <= 2) { ExtRefs.AddUnique(Ref); ++Persistent; }
                    }
            }
            Report += FString::Printf(TEXT("exterior cells found %d (of 25); actor refs in them %d (%d from the persistent cell)\n"), ExtCells, ExtRefs.Num(), Persistent);
        }
        Refs = HouseRefs; for (int64 Ref : ExtRefs) Refs.AddUnique(Ref);
        Refs.Sort();

        TMap<FString, FNifInfo> Cache;
        TMap<FString, TArray<FString>> SkelUse;                                       // skeleton path -> "ref scale" of each actor that uses it (the COLLISION section)
        int32 Npcs = 0, Creatures = 0, SkelOk = 0, BoneTotal = 0, PartTotal = 0, MissingModels = 0, MissingTextures = 0, NoBody = 0, Armored = 0, Armed = 0, Failed = 0, NeedsRoll = 0;
        TSet<FString> MissModelSet, MissTexSet;
        TMap<FString, int32> Notes;
        FString FirstSkinName;
        for (int64 Ref : Refs)
        {
            FNvRecord Rc; FRef F; FString Err;
            if (!ReadRec(R, Ref, Rc) || !NvReadRef(R, Rc, F, Err)) { ++Failed; Report += FString::Printf(TEXT("  %08X: ref not read: %s\n"), uint32(Ref), *Err); continue; }
            FNvLook L;
            if (!NvBuildLook(R, F.Base, nullptr, nullptr, L, Err))
            {
                if (Err.Contains(TEXT("needs a live roll"))) { ++NeedsRoll; Report += FString::Printf(TEXT("  %08X base %08X: needs a live roll (leveled actor list; not rolled in the headless check)\n"), uint32(Ref), uint32(F.Base)); continue; }
                ++Failed; Report += FString::Printf(TEXT("  %08X base %08X: %s\n"), uint32(Ref), uint32(F.Base), *Err); continue;
            }
            L.Ref = Ref;
            SkelUse.FindOrAdd(L.Skeleton).Add(FString::Printf(TEXT("%08X %s scale %.3f"), uint32(Ref), L.bCreature ? TEXT("creature") : L.bFemale ? TEXT("female") : TEXT("male"), L.Scale * F.Scale));
            (L.bCreature ? Creatures : Npcs)++;
            const TSharedPtr<const FNvSkeleton> Sk = NvLoadSkeleton(R, L.Skeleton);
            if (Sk->Ok()) { ++SkelOk; BoneTotal += Sk->Bones.Num(); }
            PartTotal += L.Parts.Num();
            bool bBody = false, bArmor = false;
            FString Line = FString::Printf(TEXT("  %08X %s '%s' base %08X%s: skeleton %s (%d bones%s%s)\n"), uint32(Ref), *L.BaseSig, L.Name.IsEmpty() ? *L.EditorId : *L.Name, uint32(L.Base), L.bFemale ? TEXT(" female") : TEXT(""), *L.Skeleton, Sk->Bones.Num(), Sk->Ok() ? TEXT("") : TEXT(" NOT READ: "), *Sk->Error);
            for (const FNvPart& P : L.Parts)
            {
                const FNifInfo& I = P.bMissing ? FNifInfo() : InfoOf(R, Cache, P.Model);
                if (P.Slot == SlotBody || (L.bCreature && !P.bMissing)) bBody |= !P.bMissing;
                bArmor |= P.Label.StartsWith(TEXT("armor"));
                FString Miss;
                if (P.bMissing) { ++MissingModels; MissModelSet.Add(P.Model); Miss = TEXT(" MODEL MISSING"); }
                else if (!I.bOk) { ++MissingModels; MissModelSet.Add(P.Model + TEXT(" (") + I.Err + TEXT(")")); Miss = TEXT(" MODEL NOT READ: ") + I.Err; }
                for (const FString& T : I.Textures) if (!AssetExists(R, T)) { ++MissingTextures; MissTexSet.Add(T); Miss += TEXT(" TEXTURE MISSING ") + T; }
                if (!P.TexOverride.IsEmpty() && !AssetExists(R, TexKey(P.TexOverride))) { ++MissingTextures; MissTexSet.Add(TexKey(P.TexOverride)); Miss += TEXT(" TEXTURE MISSING ") + TexKey(P.TexOverride) + TEXT(" (override)"); }
                FString Gap;                                                              // the part's bind pose vs the skeleton's rest pose (the parts are re-skinned from one to the other: the gap shows how much that matters)
                if (I.BindAt.Num() && Sk->Ok())
                {
                    float Max = 0; FString MaxBone; int32 Lacks = 0;
                    for (const TPair<FString, FVector3f>& B : I.BindAt)
                    {
                        const int32 Bi = Sk->BoneOf(B.Key);
                        if (Bi == INDEX_NONE) { ++Lacks; continue; }
                        const float D = float(FVector::Dist(FVector(B.Value.X, -B.Value.Y, B.Value.Z) * NvUnitCm, Sk->ModelUE[Bi].GetLocation()));
                        if (D > Max) { Max = D; MaxBone = B.Key; }
                    }
                    Gap = FString::Printf(TEXT(" bind vs rest: max %.2f cm (%s), %d bones not in the skeleton"), Max, *MaxBone, Lacks);
                }
                Line += FString::Printf(TEXT("      %-14s %s  [%d shapes, %d skinned, %d textures]%s%s\n"), *P.Label, *P.Model, I.Shapes, I.Skinned, I.Textures.Num(), *Gap, *Miss);
            }
            if (!L.WeaponModel.IsEmpty()) { ++Armed; const bool bThere = AssetExists(R, L.WeaponModel); if (!bThere) { ++MissingModels; MissModelSet.Add(L.WeaponModel); } Line += FString::Printf(TEXT("      weapon         %s  (animation type %d = %s)%s\n"), *L.WeaponModel, L.WeaponAnim, *FString(NvWeaponPrefix(L.WeaponAnim)), bThere ? TEXT("") : TEXT(" MODEL MISSING")); }
            if (bArmor) ++Armored;
            if (!bBody && !L.bCreature) { ++NoBody; Line += TEXT("      NO BODY PART\n"); }
            for (const FString& N : L.Notes) { Notes.FindOrAdd(N.Left(60))++; }
            Report += Line;
        }
        const int32 All = Npcs + Creatures;
        Report += FString::Printf(TEXT("\nTOTALS: %d refs (%d in the house, %d in the exterior): %d NPCs, %d creatures, %d not built, %d leveled actors need a live roll\n"), Refs.Num(), HouseRefs.Num(), ExtRefs.Num(), Npcs, Creatures, Failed, NeedsRoll);
        Report += FString::Printf(TEXT("skeletons read %d of %d (%d bones in all), parts %d, wearing armour %d, armed %d, NPCs without a body model %d\n"), SkelOk, All, BoneTotal, PartTotal, Armored, Armed, NoBody);
        Report += FString::Printf(TEXT("missing models: %d uses (%d different); missing textures: %d uses (%d different)\n"), MissingModels, MissModelSet.Num(), MissingTextures, MissTexSet.Num());
        for (const FString& M : MissModelSet) Report += TEXT("  model: ") + M + TEXT("\n");
        { int32 N = 0; for (const FString& T : MissTexSet) { if (N++ >= 40) { Report += TEXT("  ...\n"); break; } Report += TEXT("  texture: ") + T + TEXT("\n"); } }
        Report += TEXT("notes:\n"); for (const TPair<FString, int32>& P : Notes) Report += FString::Printf(TEXT("  %4d  %s\n"), P.Value, *P.Key);
        if (All == 0 || SkelOk * 10 < All * 9 || NoBody * 10 > Npcs) bOk = false;       // 90%: skeletons read, NPCs with a body

        // ---- e (optional, -Skin): USkeletalMesh objects made headless
#if WITH_EDITOR
        if (FParse::Param(*Params, TEXT("Skin")))
        {
            Report += TEXT("\nE. SKINNED MESHES MADE HEADLESS (-Skin; Doc Mitchell, the next actor, and the first actor wearing a hat)\n");
            int32 Made = 0, Tried = 0; bool bHatDone = false;
            for (int64 Ref : Refs)
            {
                FNvRecord Rc; FRef F; FString Err; FNvLook L;
                if (!ReadRec(R, Ref, Rc) || !NvReadRef(R, Rc, F, Err) || !NvBuildLook(R, F.Base, nullptr, nullptr, L, Err)) continue;
                const bool bHat = L.ArmorInSlot[10] != 0 && !bHatDone;
                if (Tried >= 2 && !bHat) continue;
                if (Tried >= 2 || bHat) bHatDone |= bHat;
                if (Tried >= 3 && bHatDone) break;
                ++Tried;
                const TSharedPtr<const FNvSkeleton> Sk = NvLoadSkeleton(R, L.Skeleton);
                for (const FNvPart& P : L.Parts)
                {
                    if (P.bMissing || !Sk->Ok()) continue;
                    FString Why; USkeletalMesh* M = MakeSkin(R, *Sk, P, P.RigidBone, PartFrame(*Sk, P), Why);
                    Report += FString::Printf(TEXT("  %08X %-14s %s -> %s\n"), uint32(Ref), *P.Label, *P.Model, M ? *FString::Printf(TEXT("USkeletalMesh with %d bones, %d materials, bounds z %.0f..%.0f cm, x %.0f..%.0f"), M->GetRefSkeleton().GetNum(), M->GetMaterials().Num(), M->GetBounds().GetBox().Min.Z, M->GetBounds().GetBox().Max.Z, M->GetBounds().GetBox().Min.X, M->GetBounds().GetBox().Max.X) : *(TEXT("none: ") + Why));
                    if (M) ++Made;
                }
            }
            Report += FString::Printf(TEXT("%d skeletal meshes made\n"), Made);
        }
        else Report += TEXT("\nE. skinned meshes not made in this run (pass -Skin to make some headless)\n");
#endif
        // ---- COLLISION: BSBound -> the character controller's capsule(s) (bhkCharacterController_InitShapes 0x00c72410) and the skeleton's own ragdoll bodies (what the pick hits on a dead actor)
        {
            Report += TEXT("\nCOLLISION (BSBound centre / half extents are the skeleton's root extra data, model space, game units; 1 unit = 1.42875 cm; shapes at actor scale 1, the actor's scale multiplies them)\n");
            Report += TEXT("  chain: skeleton root BSBound -> bhkCharacterController_InitShapes 0x00c72410 (extents / centre x the controller's scale = TESObjectREFR::GetScale 0x00567400) -> capsule(s) round the proxy origin;\n");
            Report += TEXT("         proxy origin = actor origin + (centre x, centre y, accumulated height) (bhkCharacterController::SubtractVectors 0x00c6e300); pick: ViewCaster::FindActivateREFR 0x00631d60, UpdateActivatePick 0x0070bc20\n");
            TSet<FString> Seen; TArray<FString> Order;
            Order.Add(TEXT("meshes\\characters\\_male\\skeleton.nif"));
            for (const TPair<FString, TArray<FString>>& K : SkelUse) Order.AddUnique(K.Key);
            for (const FString& SkP : Order)
            {
                const TSharedPtr<const FNvSkeleton> Sk = NvLoadSkeleton(R, SkP);
                const TArray<FString>* Use = SkelUse.Find(SkP);
                Report += FString::Printf(TEXT("\n  skeleton %s: %s, used by %d placed actor(s)%s\n"), *SkP, Sk->Ok() ? TEXT("read") : *(TEXT("NOT READ: ") + Sk->Error), Use ? Use->Num() : 0, Use && Use->Num() ? *(TEXT(" e.g. ") + (*Use)[0]) : TEXT(""));
                if (!Sk->Ok()) continue;
                const FNif::FBoundBox& Bb = Sk->Bound;
                if (!Bb.bValid) { Report += TEXT("    NO BSBound: the game falls back on the node's runtime world bound (not in a file): no body (U_ActorBody)\n"); }
                else
                {
                    Report += FString::Printf(TEXT("    BSBound centre (%.3f, %.3f, %.3f) half extents (%.3f, %.3f, %.3f) units = half extents (%.1f, %.1f, %.1f) cm\n"), Bb.Centre.X, Bb.Centre.Y, Bb.Centre.Z, Bb.Half.X, Bb.Half.Y, Bb.Half.Z, Bb.Half.X * NvUnitCm, Bb.Half.Y * NvUnitCm, Bb.Half.Z * NvUnitCm);
                    FNvCtlShape Sh; NvControllerShape(Bb, 1.f, Sh);
                    Report += FString::Printf(TEXT("    controller: %s, %d capsule(s), main radius %.3f units (%.1f cm), bound height %.3f units (%.1f cm), proxy origin = feet + (%.3f, %.3f, %.3f) units\n"), *Sh.Form, Sh.Caps.Num(), Sh.RadiusUnits, Sh.RadiusUnits * NvUnitCm, Sh.HeightUnits, Sh.HeightUnits * NvUnitCm, Sh.ProxyOffset.X, Sh.ProxyOffset.Y, Sh.ProxyOffset.Z);
                    for (const FNvCtlCapsule& K : Sh.Caps)
                        Report += FString::Printf(TEXT("      capsule A (%.2f, %.2f, %.2f) B (%.2f, %.2f, %.2f) radius %.2f units = %.1f cm  [from the feet, game axes]\n"), K.A.X, K.A.Y, K.A.Z, K.B.X, K.B.Y, K.B.Z, K.Radius, K.Radius * NvUnitCm);
                }
                TArray<FNvPickBody> Pk; NvPickBodies(*Sk, Pk);
                TMap<uint8, int32> Layers; for (const FNif::FBody& Bd : Sk->Bodies) Layers.FindOrAdd(Bd.Layer)++;
                FString Ly; for (const TPair<uint8, int32>& K : Layers) Ly += FString::Printf(TEXT("layer %u x%d, "), K.Key, K.Value);
                Report += FString::Printf(TEXT("    ragdoll bodies (pick on a dead actor): %d bodies, %d primitives, %s\n"), Sk->Bodies.Num(), Pk.Num(), Ly.IsEmpty() ? TEXT("no layers") : *Ly);
                for (const FNvPickBody& P : Pk)
                {
                    const FNif::FPrim& Pm = P.Prim;
                    if (Pm.Kind == 2) Report += FString::Printf(TEXT("      %-22s layer %u box half (%.2f, %.2f, %.2f) havok units, axes lengths (%.2f, %.2f, %.2f)\n"), *P.Bone, P.Layer, Pm.Half.X, Pm.Half.Y, Pm.Half.Z, Pm.Frame.X.Size(), Pm.Frame.Y.Size(), Pm.Frame.Z.Size());
                    else Report += FString::Printf(TEXT("      %-22s layer %u %s length %.2f units radius %.2f units (%.1f cm)%s\n"), *P.Bone, P.Layer, Pm.Kind == 0 ? TEXT("capsule") : Pm.Kind == 1 ? TEXT("sphere") : TEXT("cylinder (not built)"), FVector3f::Dist(Pm.A, Pm.B), Pm.Radius, Pm.Radius * NvUnitCm, Sk->BoneOf(P.Bone) == INDEX_NONE ? TEXT("  BONE NOT IN THE SKELETON") : TEXT(""));
                }
            }
            // Doc Mitchell (ref 00104C0F) worked through
            {
                FNvRecord Rc; FRef F; FString Err; FNvLook L;
                Report += TEXT("\n  Doc Mitchell (ref 00104C0F) worked through:\n");
                if (ReadRec(R, 0x104C0F, Rc) && NvReadRef(R, Rc, F, Err) && NvBuildLook(R, F.Base, nullptr, nullptr, L, Err))
                {
                    NvForms::FActor A; FNvRecord Br; FString E2; float RaceH = 0; const bool bA = ReadRec(R, F.Base, Br) && NvForms::NvReadActor(R, Br, A, E2);
                    if (bA && !L.bCreature) { FRace Race; FNvRecord Rr; if (ReadRec(R, A.Race, Rr) && NvReadRace(R, Rr, Race, E2)) RaceH = Race.Height[L.bFemale ? 1 : 0]; }
                    Report += FString::Printf(TEXT("    base %08X %s '%s', race %08X (race height %.4f), NPC height NAM6 %.4f, reference scale %.4f -> scale = %.4f x %.4f = %.4f  [TESObjectREFR::GetScale 0x00567400]\n"), uint32(F.Base), *L.BaseSig, *L.EditorId, uint32(L.Race), RaceH, bA ? A.Height : 0.f, F.Scale, F.Scale, L.Scale, F.Scale * L.Scale);
                    const TSharedPtr<const FNvSkeleton> Sk = NvLoadSkeleton(R, L.Skeleton);
                    FNvCtlShape Sh; const float Tot = F.Scale * L.Scale;
                    if (Sk->Ok() && NvControllerShape(Sk->Bound, Tot, Sh))
                    {
                        Report += FString::Printf(TEXT("    skeleton %s, BSBound half (%.3f, %.3f, %.3f) x %.4f = (%.3f, %.3f, %.3f) units, centre (%.3f, %.3f, %.3f)\n"), *L.Skeleton, Sk->Bound.Half.X, Sk->Bound.Half.Y, Sk->Bound.Half.Z, Tot, Sh.BoundHalf.X, Sh.BoundHalf.Y, Sh.BoundHalf.Z, Sh.BoundCentre.X, Sh.BoundCentre.Y, Sh.BoundCentre.Z);
                        Report += FString::Printf(TEXT("    controller %s: radius (%.3f + %.3f) / 2 = %.3f units = %.1f cm; bound height 2 x %.3f = %.3f units = %.1f cm; capsule ends at +-(%.3f - %.3f) = +-%.3f units round a proxy origin %.3f units above the feet (%.1f cm)\n"),
                            *Sh.Form, Sh.BoundHalf.X, Sh.BoundHalf.Y, Sh.RadiusUnits, Sh.RadiusUnits * NvUnitCm, Sh.BoundHalf.Z, Sh.HeightUnits, Sh.HeightUnits * NvUnitCm, Sh.BoundHalf.Z, Sh.RadiusUnits, Sh.BoundHalf.Z - Sh.RadiusUnits, Sh.ProxyOffset.Z, Sh.ProxyOffset.Z * NvUnitCm);
                        Report += FString::Printf(TEXT("    UE capsule: radius %.1f cm, half height %.1f cm, centre %.1f cm above the feet (feet to the top of the capsule = %.1f cm)\n"), Sh.RadiusUnits * NvUnitCm, (Sh.BoundHalf.Z) * NvUnitCm, Sh.ProxyOffset.Z * NvUnitCm, Sh.HeightUnits * NvUnitCm);
                    }
                    else Report += TEXT("    no controller shape (skeleton or BSBound missing)\n");
                    // gore caps: which skin partitions of his real body / outfit models an unharmed actor draws (FParser::Dismember, NifFile.cpp)
                    {
                        int32 Caps = 0, CapsOn = 0, CapTris = 0, Unread = 0, Same = 0, Differ = 0, CapShapesDrawn = 0, Limbs = 0, LimbsOff = 0, Other = 0;
                        Report += TEXT("    skin partitions (body part N = a limb, N x 1000 = a second piece of limb N; N + 100 = the cap on a cut-off limb, N + 200 = the cap left on the body; a partition is drawn only when its enabled byte is on):\n");
                        for (const FNvPart& P : L.Parts)
                        {
                            TArray<uint8> B; FNif N; FString W;
                            if (P.bMissing || !R.ReadAsset(P.Model, B, W) || !N.Parse(B, W)) continue;
                            Unread += N.PartsUnread;
                            for (const FNifShape& S : N.Shapes)
                            {
                                if (S.Parts.IsEmpty()) continue;
                                FString Ln; int32 OnTris = 0, SumTris = 0; bool bCap = false, bOff = false;
                                for (const FNifShape::FPart& Q : S.Parts)
                                {
                                    const bool bIsCap = (Q.BodyPart >= 100 && Q.BodyPart < 115) || (Q.BodyPart >= 200 && Q.BodyPart < 215);   // src: 15 limbs; SetPartitionVisibility 0x005e4970 (N + 100), AddNodeEntries 0x005e4730 (N + 200)
                                    Ln += FString::Printf(TEXT(" [part %u %s%s, %d tris]"), Q.BodyPart, Q.On ? TEXT("on") : TEXT("OFF"), Q.Change ? TEXT(" +change") : TEXT(""), Q.Tris);
                                    SumTris += Q.Tris; if (Q.On) OnTris += Q.Tris; else bOff = true;
                                    if (bIsCap) { bCap = true; ++Caps; CapsOn += Q.On != 0; CapTris += Q.Tris; }
                                    else if (Q.BodyPart < 15 || (Q.BodyPart % 1000 == 0 && Q.BodyPart / 1000 < 15)) { ++Limbs; LimbsOff += Q.On == 0; }   // src: VATSEffect_SetBodyPartEnabled 0x00802220 (N and N x 1000 switch together)
                                    else ++Other;
                                }
                                if (!bOff) ++(S.Index.Num() / 3 == SumTris ? Same : Differ);   // all on: Index is the data block's own triangle list; the partitions must add up to it (proves the partition reader)
                                if (bCap && S.Index.Num() > 0 && OnTris == 0) ++CapShapesDrawn;
                                Report += FString::Printf(TEXT("      %-12s %-22s%s -> %d triangles drawn\n"), *P.Label, *S.Name, *Ln, S.Index.Num() / 3);
                            }
                        }
                        const bool bCaps = Caps > 0 && CapsOn == 0 && CapShapesDrawn == 0 && Unread == 0 && Same > 0 && Differ == 0 && Limbs > 0 && LimbsOff == 0 && Other == 0;
                        Report += FString::Printf(TEXT("    whole-body state as the game's own reset sets it (N and N x 1000 on, N + 100 and N + 200 off; FOVATSEffectManager_RestoreBodyParts 0x008022c0): %d limb partitions, %d stored off, %d partitions with a number outside these four kinds\n"), Limbs, LimbsOff, Other);
                        Report += FString::Printf(TEXT("    gore caps: %d cap partitions (%d triangles), %d stored enabled, %d cap shapes still drawn; partition lists not matched to triangles: %d; all-on shapes whose partitions add up to the data block: %d, not: %d -> %s\n"), Caps, CapTris, CapsOn, CapShapesDrawn, Unread, Same, Differ, bCaps ? TEXT("ok: an unharmed actor draws no cap") : TEXT("FAIL"));
                        Report += TEXT("    [PROVEN] src: BSDismemberSkinInstance LoadBinary 0x00a6c900 ({enabled, state change, body part}), BSBatchRenderer_RenderPassImmediately_Skinned 0x00b99110 + DX9 partition draw 0x00e718a0 (enabled byte 0 = skipped), SetEntryStateByKey 0x005e4810; the flip on a shot-off limb is not built (U_Dismember)\n");
                        bOk &= bCaps;
                    }
                }
                else Report += FString::Printf(TEXT("    not built: %s\n"), *Err);
                FVector C, H; float Rad = 0, Ht = 0;
                if (NvActorBounds(R, 0x7, C, H, Rad, Ht)) Report += FString::Printf(TEXT("  NvActorBounds(base 00000007, the player): centre (%.3f, %.3f, %.3f) half (%.3f, %.3f, %.3f) units, controller radius %.3f units (%.1f cm), height %.3f units (%.1f cm)\n"), C.X, C.Y, C.Z, H.X, H.Y, H.Z, Rad, Rad * NvUnitCm, Ht, Ht * NvUnitCm);
                else Report += TEXT("  NvActorBounds(base 00000007, the player): not available\n");
            }
            Report += TEXT("  literal port notes: a lying shape puts the BSBound centre x / y into the capsule ends AND into the proxy offset (InitShapes does both: scaled = center, and centerX / centerY), so a centre y of 23.5 (nvbighorner) shifts its capsule; the radius is the smaller of the two cross extents and 'z' the larger, which puts a low wide body's capsule (radscorpion: ex 70.6 over ez 30.2) above its box; the 8.0 offset of the end capsules is a plain constant. All as the game's code reads.\n");
            Report += TEXT("  not read (registered, -Check Unproven): the Cinfo margin / defaults, skeletons without BSBound, the layer matrix, the NiPick mesh test, what stops the player at a corpse, NPC_ without NAM6\n");
        }
        // ---- the human skeleton file: what it holds besides bones (is there a character controller shape?)
        {
            TArray<uint8> Bytes; FNif N; FString Why; const FString SkP = TEXT("meshes\\characters\\_male\\skeleton.nif");
            if (R.ReadAsset(SkP, Bytes, Why) && N.Parse(Bytes, Why))
            {
                TMap<FString, int32> Types; for (const FString& T : N.BlockTypes) Types.FindOrAdd(T)++;
                Report += TEXT("\nSKELETON FILE BLOCKS (human male): ");
                for (const TPair<FString, int32>& P : Types) Report += FString::Printf(TEXT("%s x%d, "), *P.Key, P.Value);
                Report += FString::Printf(TEXT("\nbodies %d, joints %d, collision parts not read: "), N.Bodies.Num(), N.Joints.Num());
                for (const TPair<FString, int32>& P : N.HitNotes) Report += FString::Printf(TEXT("%s x%d, "), *P.Key, P.Value);
                Report += TEXT("\n");
            }
        }
        Report += TEXT("\nSOURCES (every number and rule this area uses; level: PROVEN = read from the game's code or files, DOCUMENTED = a public format / wiki source the game's code does not confirm)\n");
        static const TCHAR* const Sources[] = {
            TEXT("armour pick: for each of the 20 biped slots the item with the highest DT + DR x condition factor (strict >, from -FLT_MAX); worn unless the body armour already covers the slot or the item also covers the body slot  [PROVEN] src: inventorychanges.cpp FindBestArmor 0x004c8220, tesnpc.cpp default equipment, tesactorbase.cpp GetDesirability 0x005f0d60, exe data 0x01015f5c (-FLT_MAX)"),
            TEXT("armour condition factor: 1 above 0.5, else 1 - (0.5 - health); health = the item's base health when it has no extra data  [PROVEN] src: combatformulas.cpp GetArmorConditionFactor 0x00646d40, exe data 0x01011588 (0.5)"),
            TEXT("armour rating = the DR as shown (DNAM DR int16 / 100)  [DOCUMENTED] src: xEdit wbDefinitionsFNV.pas ARMO DNAM; the game's GetArmorRating body is not in the decompile"),
            TEXT("weapon pick: filters WEAP / health > 0 / its ammo in the inventory; first usable in list order; the damage-per-second score and Actor_CanUseWeapon are NOT ported (registered)  [PARTLY PROVEN] src: inventorychanges.cpp SelectBestWeapon 0x004c7400"),
            TEXT("leveled lists: rolled by UNvGame::RollLeveled once per list per actor, kept in the actor; headless = 'needs a live roll', never faked  [PROVEN] src: NvGame.cpp RollLeveled (TESLeveledList SelectLeveledObject 0x00487d00)"),
            TEXT("blend time: Blend / BlendIn / BlendOut text keys in frames at 30 per second (the largest of the old clip's BlendOut / Blend and the new clip's BlendIn / Blend), else fAnimationDefaultBlend, divided by fAnimationMult; under 0.01 s = no blend  [PROVEN] src: animation.cpp Animation_StartGroup 0x004949a0, GetMaxByte 0x00495520, GetMaxOfTwoBytes 0x004954e0, tesanimgroup.cpp LoadAnimGroup 0x005f3a20, exe data 0x0101db88 (30.0) 0x01016408 (0.01), GMST fAnimationDefaultBlend / fAnimationMult (names in the exe; the cells DAT_011c56fc / DAT_011c5724 are matched by role)"),
            TEXT("group sections (which layer a group plays in): exe table DAT_011977d8 field +8 for all 245 groups; sections 5 and 6 (pitch up / down) get no weapon fallback; 20 -> 1 and 21 -> 4  [PROVEN] src: exe data 0x011977d8 +8; animation.cpp ResolveAnimGroup 0x00495740, Animation_StartGroup 0x004949a0 (the same offset is named sequenceType there and m_iSectionIndex in Animation_PlayGroup 0x00494740)"),
            TEXT("iron-sights groups: the game's own list of 60 groups  [PROVEN] src: tesanimgroup.cpp TESAnimGroup_IsIronSightsAction 0x005f2750"),
            TEXT("weapon animation type -> animation weapon group: 0..13 -> 1 2 3 4 4 5 6 5 7 8 9 10 11 9  [PROVEN] src: exe data 0x0118a838, middlehighprocess.cpp UpdateWeaponAnimation 0x00923020 (the old 'type + 1' was wrong for types 4 and up)"),
            TEXT("bone priorities: each controlled block's priority byte, 0xFF = the activation priority (0); the highest priority takes the bone, the next gets what the first's ease leaves, equal priorities share by weight  [PROVEN] src: nicontrollersequence.cpp AttachInterpolators 0x00a30900, niblendinterpolator.cpp UpdatePriorityData 0x00a36bd0 (two-item rule, extended to n items: DOCUMENTED)"),
            TEXT("partial clips are not refused: they take only the bones they have tracks for  [PROVEN] src: the same blend interpolators"),
            TEXT("key curves: linear lerp; quadratic and TBC = cubic Hermite with in / out tangents and TBC tangents from tension / continuity / bias; rotations: slerp (Unreal's FQuat4f::Slerp, not the game's counter-warped Slerp 0x00a6e330 / CounterWarp 0x00a6dc30), squad with intermediate / TCB tangents, same-hemisphere fix  [PROVEN] src: staging/blk_00a20000_o2.cpp NiTCBPosKey 0x00a2b1d0 0x00a2b410 0x00a2af70, NiTCBFloatKey 0x00a2c6a0 0x00a2c7a0, NiBezFloatKey 0x00a26fe0, NiTCBRotKey 0x00a2beb0 0x00a2c130, NiBezRotKey 0x00a28dc0, NiRotKey 0x00a28ab0, nimain/niquaternion.cpp Squad 0x00a6e430 Intermediate 0x00a6dd50; exe consts 0x0109c9d0 0x0109c9d8 0x0109c9e0. The call of Squad by the Bez / TCB rotation key functions is documented, not seen (tables). The TCB stored order is tension, continuity, bias (the game's key layout; nif.xml says t, b, c)"),
            TEXT("Euler rotation keys: Rz * Ry * Rx  [MEASURED] first keys = node turn in 1,047 nodes of the files (FNif::RestSame / RestTurned check), not read from the decompile"),
            TEXT("accumulation: the root's travel is taken out of the pose, the NonAccum track pairs with the root and carries the pelvis; the root node stays at the origin while such a clip plays  [PROVEN in part] src: tesanimgroup.cpp LoadAnimGroup 0x005f3a20, niblendaccumtransforminterpolator.cpp 0x00a397b0, animation.cpp 0x004964d0; the exact 'relative to the start' maths is not ported"),
            TEXT("furniture markers: Fallout layout = x y z, ushort orientation, byte marker number, byte (same); sleep = number under 10, sit = 10..20 or 26  [PROVEN] src: nif.xml FurniturePosition (bsver <= 34), include\\FurnitureMark.h, tesfurniture.cpp IsFurnitureSleepMarker 0x005094f0 / IsFurnitureSitMarker 0x00509510. Heading unit: not proven (registered)"),
            TEXT("holstered weapon: attached to the node its own Prn extra data names; drawn: the skeleton's Weapon node  [PROVEN] src: bipedanim.cpp AttachFaceGenNode 0x004ae250 (Prn), BipedAnim weapon search for \"Weapon\" (bipedanim.cpp)"),
            TEXT("Havok -> game units for Fallout models: 6.9991255 for shapes, radii, pivots, translations, spring lengths  [PROVEN] src: lead: blk_00ca0000 DAT_011b1864"),
            TEXT("1 game unit = 1.42875 cm  [PROVEN] src: NvUnitCm, ImpactMixer_PlayCollisionSound 0x00837550"),
            TEXT("actor collision shape: skeleton root BSBound -> capsule(s): upright = radius (ex + ey) / 2, ends +-(ez - radius), proxy origin = feet + (cx, cy, ez); lying (ex or ey over ez) = one capsule along the long axis, or three when z * 0.75 > radius  [PROVEN] src: bhkCharacterController_InitShapes 0x00c72410, bhkCharacterController::SubtractVectors 0x00c6e300; unproven part: the Cinfo margin (U_ActorBody)"),
            TEXT("actor scale = reference scale x the NPC's height (NAM6, whole value, not x race height) / the creature's base scale  [PROVEN] src: TESObjectREFR::GetScale 0x00567400, TESNPC::InitItem (tesnpc.cpp), TESNPC::GetDefaultHeight 0x006041d0"),
            TEXT("crosshair pick: a sphere cast from the eye along the view for the activate length; a hit on an actor's controller (layer 30) or ragdoll body is then tested on its mesh (NiPick); the player and hidden nodes are skipped  [PROVEN in part] src: ViewCaster::FindActivateREFR 0x00631d60, ViewCaster_Init 0x00631ab0 (layer 40, the player's group), UpdateActivatePick 0x0070bc20; ported as Visibility-blocking capsules (U_PickRule)"),
            TEXT("dead actor: the skeleton's ragdoll bodies are attached and are what the pick hits  [PROVEN in part] src: MobileObject_InitHavok 0x00930c70 (life state 2 -> ragdoll Attach), FindActivateREFR 0x00631d60; what blocks walking is not proven (U_DeadBody)"),
            TEXT("an actor's controller collides with other actors' controllers (the player bumps into them)  [PROVEN in part] src: PlayerCharacter::GetActorFromPhysicsController 0x00967a00 (the bumped controller -> its actor), bhkCharacterController_GetBumpedCharacterController 0x00c6fd60"),
        };
        for (const TCHAR* Ln : Sources) Report += FString(TEXT("  ")) + Ln + TEXT("\n");
        Report += FString::Printf(TEXT("\nActors check %s in %.1fs\n"), bOk ? TEXT("PASS") : TEXT("FAIL"), FPlatformTime::Seconds() - T0);
        return bOk;
    }
    static FNvCheck GActorsCheck(TEXT("Actors"), &ActorsCheck);
}

// ---------------------------------------------------------------- the "Props" check: every animation object, its idle, model and attach bone
static bool RunPropsCheck(UNvGameReader& Reader, const FString& Params, FString& Report)
{
    FString R = TEXT("== Props check ==\n");
    R += TEXT("rule: an idle loads the 1st and 2nd ANIO whose DATA is that idle (animation.cpp 0x004965d0, TESDataHandler 0x0046fd50); each hangs on the node its model's Prn names (BipedAnim_LoadAndAttachAddOn, 0x004ae250), else on the root\n");
    TMap<FString, bool> SkelNodes;
    { TArray<uint8> B; FNif N; FString E; if (Reader.ReadAsset(TEXT("meshes\\characters\\_male\\skeleton.nif"), B, E) && N.Parse(B, E)) for (const auto& P : N.NodeAt) SkelNodes.Add(P.Key.ToLower(), true); }
    int32 Count = 0, WithIdle = 0, IdleIsIdle = 0, ModelFound = 0, ModelBad = 0, WithPrn = 0, PrnOnHuman = 0, Skinned = 0, Swaps = 0; TMap<int64, int32> PerIdle; TMap<FString, int32> Bones; FString Lines;
    for (int64 Id : Reader.ListRecords(TEXT("ANIO")))
    {
        FNvRecord Rec, IdleRec; NvForms::FAnimObject O; FString E; if (!Reader.ReadRecord(Id, Rec, E) || !NvForms::NvReadAnimObject(Reader, Rec, O, E)) continue;
        ++Count; Swaps += O.Models[0].Alt.Num();
        if (O.Animation) { ++WithIdle; ++PerIdle.FindOrAdd(O.Animation); if (Reader.ReadRecord(O.Animation, IdleRec, E) && IdleRec.Signature == TEXT("IDLE")) ++IdleIsIdle; }
        const FString Model = NvMeshPath(O.Models[0].Path); TArray<uint8> B; FNif N; FString Prn; bool bSk = false;
        if (!O.Models[0].Path.IsEmpty() && Reader.ReadAsset(Model, B, E)) { ++ModelFound; if (N.Parse(B, E)) { Prn = N.Prn; for (const FNifShape& S : N.Shapes) bSk |= S.bSkinned; } else ++ModelBad; }
        if (!Prn.IsEmpty()) { ++WithPrn; ++Bones.FindOrAdd(Prn); if (SkelNodes.Contains(Prn.ToLower())) ++PrnOnHuman; }
        Skinned += bSk;
        if (Count <= 6) Lines += FString::Printf(TEXT("  %08X %s: idle %08X %s, model %s, Prn '%s'%s\n"), uint32(Id), *Rec.EditorId, uint32(O.Animation), *IdleRec.EditorId, *Model, *Prn, bSk ? TEXT(" (skinned)") : TEXT(""));
    }
    int32 Two = 0, More = 0; for (const TPair<int64, int32>& P : PerIdle) { Two += P.Value == 2; More += P.Value > 2; }
    R += FString::Printf(TEXT("ANIO: %d; with an idle %d (it is an IDLE record: %d); model found %d (unreadable %d); model names a Prn node %d, that node is on the human skeleton %d; skinned (not attachable) %d; alternate textures %d\n"),
        Count, WithIdle, IdleIsIdle, ModelFound, ModelBad, WithPrn, PrnOnHuman, Skinned, Swaps);
    R += FString::Printf(TEXT("idles with a prop: %d, with two %d, with more than two (the game takes the first two) %d\n  Prn nodes:"), PerIdle.Num(), Two, More);
    for (const TPair<FString, int32>& P : Bones) R += FString::Printf(TEXT(" %s x %d"), *P.Key, P.Value);
    R += TEXT("\n") + Lines;
    // which nodes does a prop's idle animate that the skeleton does not have (= nodes of the prop: 0x004965d0 puts the prop's nodes in the idle's object palette)
    {
        int32 Shown = 0, IdlesWithPropTracks = 0, IdlesRead = 0;
        for (const TPair<int64, int32>& P : PerIdle)
        {
            FNvRecord IdleRec; NvForms::FIdle I; FString E; int64 Ids[2];
            if (!Reader.ReadRecord(P.Key, IdleRec, E) || !NvForms::NvReadIdle(Reader, IdleRec, I, E)) continue;
            const TSharedPtr<const FKf> Kf = NvLoadKf(Reader, TEXT("meshes/") + I.Models[0].Path); if (!Kf || Kf->Seqs.IsEmpty()) continue;
            ++IdlesRead; const int32 N = NvAnimObjectsOf(Reader, P.Key, Ids);
            TArray<FString> PropNodes; FString PropLine;
            for (int32 K = 0; K < N; ++K)
            {
                FNvRecord Rec; NvForms::FAnimObject O; TArray<uint8> B; FNif Nif;
                if (!Reader.ReadRecord(Ids[K], Rec, E) || !NvForms::NvReadAnimObject(Reader, Rec, O, E) || !Reader.ReadAsset(NvMeshPath(O.Models[0].Path), B, E) || !Nif.Parse(B, E)) continue;
                PropLine += FString::Printf(TEXT(" [%s Prn '%s' nodes:"), *O.Models[0].Path, *Nif.Prn);
                for (const auto& Nd : Nif.NodeAt) { PropNodes.Add(Nd.Key); PropLine += FString::Printf(TEXT(" %s@(%.1f %.1f %.1f)"), *Nd.Key, Nd.Value.T.X, Nd.Value.T.Y, Nd.Value.T.Z); }
                if (P.Key == 0x0010658C) for (const FNifShape& Sh : Nif.Shapes) if (Sh.Pos.Num()) { FVector3f Mn = Sh.Pos[0], Mx = Sh.Pos[0]; for (const FVector3f& V : Sh.Pos) { Mn = Mn.ComponentMin(V); Mx = Mx.ComponentMax(V); } PropLine += FString::Printf(TEXT(" | shape %s anim %d points %d centre (%.1f %.1f %.1f) size (%.1f %.1f %.1f)"), *Sh.Name, Sh.Anim, Sh.Pos.Num(), (Mn.X + Mx.X) / 2, (Mn.Y + Mx.Y) / 2, (Mn.Z + Mx.Z) / 2, Mx.X - Mn.X, Mx.Y - Mn.Y, Mx.Z - Mn.Z); }
                PropLine += TEXT("]");
            }
            FString Extra; int32 PropTracks = 0;
            for (const FKfTrack& T : Kf->Seqs[0].Tracks)
                if (!SkelNodes.Contains(T.Node.ToLower())) { const bool bProp = PropNodes.ContainsByPredicate([&](const FString& X) { return X.Equals(T.Node, ESearchCase::IgnoreCase); }); PropTracks += bProp; if (Extra.Len() < 300) Extra += FString::Printf(TEXT(" %s%s(%s)"), *T.Node, bProp ? TEXT("*") : TEXT(""), *T.CtrlType); }
            IdlesWithPropTracks += PropTracks > 0;
            if (P.Key == 0x0010658C) for (int32 T = 0; T < Kf->Seqs[0].Tracks.Num(); ++T)      // worked value: where the track puts the Reflectron's node, relative to the hand bone
                if (Kf->Seqs[0].Tracks[T].bTransform && PropNodes.ContainsByPredicate([&](const FString& X) { return X.Equals(Kf->Seqs[0].Tracks[T].Node, ESearchCase::IgnoreCase); }))
                {
                    const FKfSeq& Q = Kf->Seqs[0];
                    R += FString::Printf(TEXT("  track '%s' over the clip (position in game units from the Prn bone / scale):"), *Q.Tracks[T].Node);
                    for (int32 K = 0; K <= 6; ++K)
                    {
                        FVector3f A; FQuat4f Qa; float Sa = 1; uint8 Ma = 0; const float At = (Q.Stop - Q.Start) * K / 6.f; Q.Sample(T, At, A, Qa, Sa, Ma);
                        R += FString::Printf(TEXT(" [%.1fs (%.1f %.1f %.1f) x%.2f]"), At, A.X, A.Y, A.Z, Sa);
                    }
                    R += TEXT("\n");
                    break;
                }
            FString Keys; for (const FNif::FTextKey& Tk : Kf->Seqs[0].Keys) if (Keys.Len() < 200) Keys += FString::Printf(TEXT(" '%s'@%.2f"), *Tk.Text.Replace(TEXT("\r\n"), TEXT("|")), Tk.Time);
            if (Shown < 5 || P.Key == 0x0010658C) { ++Shown; R += FString::Printf(TEXT("  idle %08X %s %s: tracks on nodes the skeleton lacks:%s; text keys:%s; props:%s\n"), uint32(P.Key), *IdleRec.EditorId, *I.Models[0].Path, Extra.IsEmpty() ? TEXT(" none") : *Extra, *Keys, *PropLine); }
        }
        R += FString::Printf(TEXT("idles with a prop whose .kf was read: %d; of them the .kf moves a node of the prop itself (* above): %d\n"), IdlesRead, IdlesWithPropTracks);
    }
    int64 Out[2]; bool bLookup = false; for (const TPair<int64, int32>& P : PerIdle) { bLookup = NvAnimObjectsOf(Reader, P.Key, Out) == FMath::Min(2, P.Value) && Out[0] != 0; break; }
    const bool bOk = Count > 0 && WithIdle > 0 && IdleIsIdle == WithIdle && ModelFound > 0 && ModelBad == 0 && bLookup;
    R += FString::Printf(TEXT("lookup by idle %s\nNothing here was seen on screen.\n\nNEW VEGAS CHECK Props %s\n"), bLookup ? TEXT("OK") : TEXT("FAIL"), bOk ? TEXT("PASS") : TEXT("FAIL"));
    Report = R; return bOk;
}
static FNvCheck GPropsCheck(TEXT("Props"), &RunPropsCheck);

