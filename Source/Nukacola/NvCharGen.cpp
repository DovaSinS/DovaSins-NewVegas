// The character screens (area "CharGen"). See NvCharGen.h.
//   1. rules: what each screen may change on the player, ported from the game's menu classes (UNvGame state only)
//   2. FNvCharUi: the game's own menu XML bound to those rules (headless-safe: tiles, list rows, clicks by tile id)
//   3. the Slate widget + the world part that opens / closes it (runtime only)
//   4. check "CharGen"
#include "NvCharGen.h"
#include "NvGame.h"
#include "NvForms.h"
#include "NvRules.h"
#include "NvConditions.h"
#include "NvPlayer.h"
#include "NvMenu.h"
#include "NvWorld.h"
#include "NvIntro.h"
#include "NvSound.h"
#include "NvDialogue.h"
#include "NvActors.h"            // NvActorBounds: the player's controller capsule (the check stands it in a trigger box)
#include "Components/PoseableMeshComponent.h"   // the face camera finds the head bone (FFaceScene::Place)
#include "HAL/IConsoleManager.h"            // nv.LightMode
#include "NvPackages.h"          // NvPackageProcedures: the check names Doc's package steps
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/SceneCapture2D.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/PointLightComponent.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Framework/Application/SlateApplication.h"
#include "Widgets/SCompoundWidget.h"
#include "Input/Events.h"
#include "InputCoreTypes.h"
#include "UObject/StrongObjectPtr.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/StaticMeshActor.h"
#include "Components/StaticMeshComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "MeshDescription.h"
#include "Slate/WidgetRenderer.h"
#include "RenderingThread.h"     // BeginCleanup
#include "NifFile.h"
#include "StaticMeshAttributes.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialExpressionOneMinus.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionPower.h"
#include "Components/PostProcessComponent.h"
#include "Kismet/KismetRenderingLibrary.h"   // -NvRenderDiagnostics picture files

namespace
{
static FNvUnproven U_Machine(TEXT("CharGen"), TEXT("Vit-o-Matic machine (LoveTesterMenu): what is left out"), TEXT("todo: 0x007928e0 LoveTesterMenu::Init: the light radius uses the half diagonal of the front model's box for the NiBound world radius (the bound merge is not ported), FUN_004b7660 UpdateObjectVisibility and the controller update after StartAnimations are not followed; 0x007948d0 Draw3DElements: the culling projector; 0x00791cf0 HandleMenuKey (controller menu keys 1..4, 9, 10: their caller is not followed) and the 360-controller lines of 0x00791e40 / 0x00795580 / 0x00795630 (PC: no controller); 0x007917a0 LoveTesterMenu_Close: tile value 6002 and FUN_00a1d910 (the menu close) are our NvChar Close; NiPick byte +0x30 of 0x00791e40 case 5 is not named."));
static FNvUnproven U_Reflectron(TEXT("CharGen"), TEXT("Reflectron (RaceSexMenu 1036): controller, drawing on the mirror"), TEXT("todo: 0x007aecb0 Menu67::HandleAction and 0x007b4260 DoGamepad (controller only: U_Keys; the menu has no keyboard handler on PC). Built: the 20 option lists, sex, race, presets, hair, eyes, back / next, the done box, the look, the shape and tone sliders (0x007afaf0, 0x007af770, 0x007b16d0, si.ctl), age (0x007b4b50 case 26, 0x00aac170), randomize (0x007b51f0, 0x00601830, 0x00ac6360), slider drag (0x007ae1b0 / 0x007ae240). RandomFloat0To1 0x005c5420 (Mersenne twister, clock seed): FMath::FRand stands in."));
static FNvUnproven U_ReflectronView(TEXT("CharGen"), TEXT("Reflectron face scene: what is left out"), TEXT("todo: 0x007ae420 UpdateZoomAndScroll (ported 2026-11-15: wheel zoom over RSM_Face_Grab, wheel list scroll, eased zoom; left out: the controller branch, the zoom / turn loop sounds); 0x007ae240 DoStillDown + 0x007ae1b0 DoDownClick (ported: drag on RSM_Face_Grab turns the body; left out: slider drag 0x69); 0x007fd6c0 UpdatePlayerFaceScene left out: the idle (group 0) and angle 0 on the player, the ambient light of PlayerFaceLights01.NIF, the near plane 0x01203144; 0x007b1970 RaceSexMenu_RotatePlayer left out: the weight / height scale matrix; the light radius uses the bound box half diagonal, not the 3D world bound; light shadows not read (off); the frustum height: the game sets top = right (square, 0x007fd6c0) and draws it over the whole picture (0x007fe1f0; SetRenderCamera 0x00b6c0d0 and Render 0x007fba00 read: no aspect change), which the Screen shape (22.64 x 16.24 units, CharGen check) would stretch 1.37 wide; Saved/real-game/reflectron-intro.png does show it (real head 0.50 x 0.55 of the oval, ours with 4:3 0.36 x 0.57), so ours now draws the game's square frustum over the picture (2026-11-15, Saved\\Screenshots\\mirror-face-real-vs-ue.png)."));
static FNvUnproven U_ReflectronDevice(TEXT("CharGen"), TEXT("Reflectron device: its camera and draw"), TEXT("todo: 0x007fc970 xRenderedMenu::Init: xRenderedMenu::Init 0x007fc970 (forenderedmenuracesex.cpp:959-1070) draws the device with its own camera (built: FOV from fDefaultFOV:Display x fRenderedTerminalFOV, rotation identity, both read live from the real game). Not read: the menu field +0x16C that picks distance 80 (the 80 branch is measured from a real picture), 0x011f9426 / 0x011f9434 (height override, taken as off), the device's lights: built from the model's own 3 lights (UpdateChildLights 0x00b5ca70, radius = bound radius x 3; with lights in the model the game makes no fill light and no Omni01 lamp, CreateMenuLight 0x007fc400 / InitTerminalLight 0x007fe560). Left out: the bound is the box half diagonal, not the world bound; CreateChildLight not followed; light shadows not read (off); the menu scene's ambient (shadow scene node 1) is not found, so there is none; the composite uses two UE captures (colour + coverage), not the game's offscreen pass (DoEffect 0x007fe9c0 is off on the Reflectron: ported). Rz(1.57) * Ry(1.57) signs read (Place). Camera frame taken as Gamebryo's (x forward, y up, z right) with the camera rotation 0x011a9448 not read (taken as none). The Screen shape is unlit (BSShaderNoLightingProperty): drawn as the menu texture alone, two-sided; the NoLighting shader's colour / alpha terms are not ported. Only kind 1 (NV_reflectron_UI.NIF) has a model path; kinds 2 / 3 show no device. The menu screen is found as the shape whose texture is pipboy3000\\Screen.dds (FNvSection has no shape name). The face oval: FFaceScene (U_ReflectronView)."));
// The lighting mode (both kept, game light the default). 0 = the game's own light formula (the Reflectron face so far: MakeParent GameLight), 1 = UE5 lights.
// Set in the ini ([SystemSettings] nv.LightMode=1) or the console. The pause-menu row waits for the game's Display settings page (U_StartPending, NvPause).
static TAutoConsoleVariable<int32> CVarNvLightMode(TEXT("nv.LightMode"), 0, TEXT("0 = the game's own light formula (default), 1 = UE5 lights"), ECVF_Default);
static FNvUnproven U_FaceLampFade(TEXT("CharGen"), TEXT("game face light: lamp fade-in"), TEXT("todo: 0x00b70820 UpdateWaterTint: the lamp colour is x ShadowSceneLight fLODDimmer (+0xd0); its fade-in is not ported, taken as 1 (the face lamps are on when the mirror opens)"));
static FNvUnproven U_ListPages(TEXT("CharGen"), TEXT("list box page count rounding"), TEXT("searched: index, settings, decompile (git grep): ScrollList::UpdateScrollTraits 0x007a6920 rounds with FUN_004e4430 (float -> float, 32 bytes, just before ceilf 0x004e4450; also used for the XP total, actor.cpp:28746). It has no body in the decompile, so which rounding it is is not known; the visible (int) cast is used alone. Only matters for a list longer than its box (the trait list with the add-ons)."));
static FNvUnproven U_MsgBox(TEXT("CharGen"), TEXT("message box: what is left out"), TEXT("todo: 0x007a8e60 QueueMessage (the message queue, button hotkeys, pause / display time / alpha fields); 0x007a92e0 PopulateFromMessageData (the fade / alpha tail and the menu-width override branches); 0x005b4630 Cmd_ShowMessage_Execute (PrepareScriptMessage, not in the index). Ported 2026-11-15: box = MESG flag 1, title = FULL, button conditions on the player, hidden buttons keep their index, 'OK' when none shows, pop-up sound"));
static FNvUnproven U_TraitAfter(TEXT("CharGen"), TEXT("trait menu close: level-up follow-on and status effect refresh"), TEXT("todo: 0x008c3c40 Actor::ConfigureActorState (called by TraitMenu_Close 0x007e6e10 when a level-up is pending), 0x007df4e0 UpdateStatsMenuLevelText, 0x007df5d0 StatsMenu::UpdateStatusEffects, HUDMainMenu_ClearXPMeterFinishedMoving. Only the perk ranks are written; perk effects are not applied anywhere yet (AddPerk is partial too)."));
static FNvUnproven U_RsListRefill(TEXT("CharGen"), TEXT("Reflectron: when the hair and eye lists are filled again"), TEXT("todo: 0x007af180 RaceSexMenu_SetActiveList: entering list 5 / 8 refills it only when flag 0 / 1 is set (set by UpdateHairAndEyes 0x007b1ca0 after a race or sex pick, flag 0 also by a preset pick, HandleOptionSelection 0x007b4b50 case 24; cleared by PopulateHairOptions 0x007af300 / PopulateEyesList 0x007af450). Here the list is refilled on every entry, so its scroll starts at the top each time. Not found: the flag word's first value (+0xec; not in SetupRaceMenu 0x007acb60 by name or offset), needed for the first fill."));
static FNvUnproven U_Keys(TEXT("CharGen"), TEXT("controller control of the character screens"), TEXT("todo: 0x0070f6e0 HandleGamepadButton (the controller path: 0x00710060 maps the pad to menu buttons only when Interface_Has360Controller), then each menu's HandleMenuInput: RaceSexMenu 0x007aecb0, CharGenMenu 0x00754150 / 0x007542d0, TraitMenu 0x007e73f0 / 0x007e75d0. Keyboard: these three menus' HandleKeyboardInput slot (vtable +0x30: 0x01075974, 0x01071bb4, 0x010779bc) is the empty default 0x008d0370 (returns false), so on PC they take no keys; the Vit-o-Matic's 0x007927a0 is ported."));

// The game's text when no plugin GMST overrides it. src: each setting's static initializer in FalloutNV.exe (name + default string pushed before "mov ecx, <setting>").
struct FDef { const TCHAR* Name; const TCHAR* Text; };
const FDef GDefs[] = {
    // Cmd_RemoveItem_Execute 0x005b4e90's message: build/units.json g_011d3114_arg1 / g_011d3db4_arg1 = exe strings 0x01059e04 / 0x01059e64
    { TEXT("sPlural"), TEXT("(s)") }, { TEXT("sRemoveItemfromInventory"), TEXT("removed") },   // 0x011d3114 0x011d3db4
    { TEXT("sEquipItemOnPlayer"), TEXT("was equipped") },                                      // 0x011d2a0c (Cmd_EquipItem_Execute 0x005d0060)
    { TEXT("sAddItemtoInventory"), TEXT("added") },                                            // 0x011d4e7c (TESContainer::AddContainerToReference 0x004821a0)
    { TEXT("sUnequipItemOnPlayer"), TEXT("was unequipped") },                                  // 0x011d424c (Cmd_UnequipItem_Execute 0x005d0300)
    { TEXT("sComputersAddedNote"), TEXT("Note Added: %s") },                                   // 0x011d3ca0 (PlayerCharacter_AddNote 0x00966a70)
    { TEXT("sMapMarkerAdded"), TEXT("New map marker.") },                                    // 0x011d4768 (Script_ShowMap 0x005c8620)
    // reputation messages (TESReputation 0x00615c90 / 0x00615730 / 0x00615fa0), same source (units.json g_<setting>_arg1)
    { TEXT("sRepPositiveGain"), TEXT("Reputation Gain") }, { TEXT("sRepNegativeGain"), TEXT("Reputation Loss") },   // 0x011cbac0 0x011cba58
    { TEXT("sRepPositiveLoss"), TEXT("Reputation Loss") }, { TEXT("sRepNegativeLoss"), TEXT("Reputation Gain") },   // 0x011cbb98 0x011cba94
    { TEXT("sRepPositiveGainIcon"), TEXT("Interface\\Icons\\Message Icons\\glow_message_vaultboy_very_happy.dds") },   // 0x011cbd5c
    { TEXT("sRepNegativeGainIcon"), TEXT("Interface\\Icons\\Message Icons\\glow_message_vaultboy_sad.dds") },          // 0x011cbad0
    { TEXT("sRepPositiveLossIcon"), TEXT("Interface\\Icons\\Message Icons\\glow_message_vaultboy_sad.dds") },          // 0x011cbc34
    // RaceSexMenu (same source: the exe's start-up table, setting object address in the comment)
    { TEXT("sRSMSex"), TEXT("Sex") }, { TEXT("sRSMRace"), TEXT("Race") }, { TEXT("sRSMFace"), TEXT("Face") }, { TEXT("sRSMHair"), TEXT("Hair") },   // 0x011d1f38 0x011d20dc 0x011d2058 0x011d43d8
    { TEXT("sRSMCustomize"), TEXT("Customize") }, { TEXT("sRSMHairStyle"), TEXT("Hair Style") }, { TEXT("sRSMHairColor"), TEXT("Hair Color") },        // 0x011d36e4 0x011d22d4 0x011d4a74
    { TEXT("sRSMFacialHair"), TEXT("Facial Hair") }, { TEXT("sRSMEyeColor"), TEXT("Eye Color") }, { TEXT("sShape"), TEXT("Shape") },                   // 0x011d23a0 0x011d31c8 0x011d26d0
    { TEXT("sRSMGeneral"), TEXT("General") }, { TEXT("sForehead"), TEXT("Forehead") }, { TEXT("sBrow"), TEXT("Brow") }, { TEXT("sEyes"), TEXT("Eyes") }, // 0x011d3eb0 0x011d4480 0x011d4318 0x011d3084
    { TEXT("sNose"), TEXT("Nose") }, { TEXT("sMouth"), TEXT("Mouth") }, { TEXT("sCheeks"), TEXT("Cheeks") }, { TEXT("sJaw"), TEXT("Jaw") },             // 0x011d4d20 0x011d4180 0x011d3078 0x011d50e0
    { TEXT("sChin"), TEXT("Chin") }, { TEXT("sTone"), TEXT("Tone") }, { TEXT("sMale"), TEXT("Male") }, { TEXT("sFemale"), TEXT("Female") },             // 0x011d3618 0x011d2250 0x011d37ec 0x011d2d3c
    { TEXT("sRSMPreset"), TEXT("Preset:") }, { TEXT("sRSMRandomize"), TEXT("Randomize") }, { TEXT("sRSMAge"), TEXT("Age") }, { TEXT("sRSMCustom"), TEXT("Custom") },   // 0x011d3ff4 0x011d3d48 0x011d4084 0x011d3528
    { TEXT("sRSMRedAbbrev"), TEXT("R:") }, { TEXT("sRSMGreenAbbrev"), TEXT("G:") }, { TEXT("sRSMBlueAbbrev"), TEXT("B:") },                             // 0x011d2a84 0x011d25a4 0x011d2d48
    { TEXT("sRSMCharacter"), TEXT("character") }, { TEXT("sRSMConfirmDone"), TEXT("Keep this as your") },                           // 0x011d454c 0x011d4108
    { TEXT("sRSMConfirmRandomize"), TEXT("Randomize the face?") }, { TEXT("sNext"), TEXT("Next") }, { TEXT("sBack"), TEXT("Back") },                  // 0x011d3288 0x011d34b0 0x011d1fec
    { TEXT("sYes"), TEXT("Yes") }, { TEXT("sNo"), TEXT("No") },                                                                                         // 0x011d34f8 0x011d3684
    // the face slider labels (BuildMorphOptions 0x007afaf0): exe defaults of the settings (initializer arg1 strings, FalloutNV.exe)
    { TEXT("sRSMShapeOption01"), TEXT("High/Low") },   // 0x011d1ecc
    { TEXT("sRSMShapeOption05"), TEXT("Shallow/Pronounced") },   // 0x011d228c
    { TEXT("sRSMShapeOption40"), TEXT("Underbite/Overbite") },   // 0x011d22e0
    { TEXT("sEyebrows"), TEXT("Eyebrows") },   // 0x011d2304
    { TEXT("sRSMShapeOption50"), TEXT("Sellion Height") },   // 0x011d23e8
    { TEXT("sRSMShapeOption11"), TEXT("Retracted/Jutting") },   // 0x011d240c
    { TEXT("sRSMShapeOption15"), TEXT("Wide/Thin") },   // 0x011d2514
    { TEXT("sRSMShapeOption30"), TEXT("Slope High/Low") },   // 0x011d2778
    { TEXT("sBeard"), TEXT("Beard") },   // 0x011d2b80
    { TEXT("sRSMShapeOption22"), TEXT("Heavy/Light") },   // 0x011d2ca0
    { TEXT("sRSMShapeOption46"), TEXT("Nostril Tilt") },   // 0x011d2dfc
    { TEXT("sRSMShapeOption45"), TEXT("Flat/Pointed") },   // 0x011d2e44
    { TEXT("sRSMShapeOption12"), TEXT("Shallow/Deep") },   // 0x011d3150
    { TEXT("sRSMShapeOption54"), TEXT("Short/Long") },   // 0x011d32a0
    { TEXT("sRSMShapeOption07"), TEXT("Concave/Convex") },   // 0x011d32dc
    { TEXT("sRSMShapeOption36"), TEXT("Large/Small") },   // 0x011d34a4
    { TEXT("sRSMShapeOption02"), TEXT("Up/Down (inner)") },   // 0x011d3504
    { TEXT("sRSMShapeOption06"), TEXT("Thin/Wide") },   // 0x011d35a0
    { TEXT("sRSMShapeOption42"), TEXT("Bridge Depth") },   // 0x011d3660
    { TEXT("sRSMShapeOption27"), TEXT("Tilt Forward/Back") },   // 0x011d3720
    { TEXT("sRSMShapeOption03"), TEXT("Up/Down (outer)") },   // 0x011d3840
    { TEXT("sRSMShapeOption14"), TEXT("Tall/Short") },   // 0x011d3a8c
    { TEXT("sRSMToneOption06"), TEXT("Moustache") },   // 0x011d3b80
    { TEXT("sRSMEyeSockets"), TEXT("Eye Sockets") },   // 0x011d4174
    { TEXT("sEyeliner"), TEXT("Eyeliner") },   // 0x011d4300
    { TEXT("sRSMShapeOption16"), TEXT("Down/Up") },   // 0x011d4384
    { TEXT("sRSMShapeOption09"), TEXT("Forward/Backward") },   // 0x011d46f0
    { TEXT("sRSMShapeOption10"), TEXT("Broad/Recessed") },   // 0x011d4714
    { TEXT("sRSMShapeOption48"), TEXT("Nostrils Wide/Thin") },   // 0x011d4900
    { TEXT("sRSMShapeOption19"), TEXT("Together/Apart") },   // 0x011d49f0
    { TEXT("sRSMShapeOption04"), TEXT("Low/High") },   // 0x011d4b34
    { TEXT("sLips"), TEXT("Lips") },   // 0x011d4c30
    { TEXT("sRSMShapeOption13"), TEXT("Small/Large") },   // 0x011d4e88
    { TEXT("sRSMToneOption01"), TEXT("Flushed") },   // 0x011d5104
    { TEXT("sRSMToneOption24"), TEXT("Shade") },   // 0x011d33e4
    { TEXT("sRSMToneOption25"), TEXT("Blue Tint") },   // 0x011d2928
    { TEXT("sRSMToneOption26"), TEXT("Yellow Tint") },   // 0x011d5098
    { TEXT("sAttributesTitle"), TEXT("ATTRIBUTES: %d/%d Points Assigned") },   // 0x011d390c
    { TEXT("sSkillsTitle"), TEXT("SKILLS:  %d/%d Selected") },                 // 0x011d4138
    { TEXT("sAttributesCount"), TEXT("Distribute %d Point") },                 // 0x011d4de0
    { TEXT("sSkillsCount"), TEXT("Tag %d Skill") },                            // 0x011d3888
    { TEXT("sPluralPlain"), TEXT("s") },                                       // 0x011d3d6c
    { TEXT("sReset"), TEXT("Reset") },                                         // 0x011d33d8
    { TEXT("sDone"), TEXT("Done") },                                           // 0x011d35c4
    { TEXT("sTraitMenuTitleTextSingular"), TEXT("CHOOSE %d TRAIT") },          // 0x011d351c
    { TEXT("sTraitMenuTitleText"), TEXT("CHOOSE UP TO %d TRAITS") },           // 0x011d2310
    { TEXT("sTraitMenuCounterSingular"), TEXT("%d TRAIT LEFT") },              // 0x011d4558
    { TEXT("sTraitMenuCounter"), TEXT("%d TRAITS LEFT") },                     // 0x011d2c10
    { TEXT("sMissingName"), TEXT("<Missing Name>") },                          // 0x011d35b8
};
FString Fmt(FString F, int32 A, int32 B = 0)   // the game's "%d" formats (sprintf with one or two ints)
{
    int32 I = F.Find(TEXT("%d"));
    if (I >= 0) { F = F.Left(I) + FString::FromInt(A) + F.Mid(I + 2); I = F.Find(TEXT("%d")); if (I >= 0) F = F.Left(I) + FString::FromInt(B) + F.Mid(I + 2); }
    return F;
}

void Snapshot(UNvGame& G, float Out[7]) { for (int32 I = 0; I < 7; ++I) Out[I] = G.Player().ValueBase.FindRef(NvAv::Strength + I); }

// The port stores an actor's derived values once (NvGame.cpp ActorAvs); the game works them out on every read (aiformulas.cpp, here FNvRules).
// So when the player's SPECIAL or tag skills change on a character screen, each stored value moves by the change of its own formula.
void Rederive(UNvGame& G, const float Old[7], const TSet<int32>& OldTags)
{
    FNvRefState& P = G.Player(); FNvRules& R = G.Rules();
    float New[7]; Snapshot(G, New);
    auto At = [](const float* S, int32 Av) { return double(S[FMath::Clamp(Av - NvAv::Strength, 0, 6)]); };
    auto Move = [&P](int32 Av, double Was, double Is) { if (Was != Is) P.ValueBase.FindOrAdd(Av) += float(Is - Was); };
    const int32 L = FMath::Max(P.Level, 1);
    Move(NvAv::Health, R.MaxHealth(At(Old, NvAv::Endurance), L, true), R.MaxHealth(At(New, NvAv::Endurance), L, true));
    Move(NvAv::Fatigue, R.MaxFatigue(At(Old, NvAv::Endurance), L, true), R.MaxFatigue(At(New, NvAv::Endurance), L, true));
    Move(NvAv::ActionPoints, R.ActionPoints(At(Old, NvAv::Agility)), R.ActionPoints(At(New, NvAv::Agility)));
    Move(NvAv::CarryWeight, R.CarryWeight(At(Old, NvAv::Strength)), R.CarryWeight(At(New, NvAv::Strength)));
    Move(NvAv::CriticalChance, R.CritChance(At(Old, NvAv::Luck)), R.CritChance(At(New, NvAv::Luck)));
    Move(NvAv::HealingRate, R.HealRate(int32(At(Old, NvAv::Endurance))), R.HealRate(int32(At(New, NvAv::Endurance))));
    Move(NvAv::MeleeDamage, R.MeleeDamage(At(Old, NvAv::Strength)), R.MeleeDamage(At(New, NvAv::Strength)));
    Move(NvAv::PoisonResistance, R.PoisonResist(At(Old, NvAv::Endurance)), R.PoisonResist(At(New, NvAv::Endurance)));
    Move(NvAv::RadiationResistance, R.RadResist(At(Old, NvAv::Endurance)), R.RadResist(At(New, NvAv::Endurance)));
    for (int32 Av = NvAv::SkillFirst; Av <= NvAv::SkillLast; ++Av)
    {
        const int32 Attr = NvSkillPrimaryAttribute(Av);
        Move(Av, R.SkillValue(Av, At(Old, Attr), At(Old, NvAv::Luck), OldTags.Contains(Av)), R.SkillValue(Av, At(New, Attr), At(New, NvAv::Luck), G.TagSkills.Contains(Av)));
    }
    G.Changed(NvPlayerRef, ENvRefChange::Value);
}

void Open(UNvGame& G, FNvCharScreen&& New)
{
    FNvCharScreen& S = NvChar::Screen(G);
    if (S.Code) { S.Waiting.Add(MoveTemp(New)); return; }   // ponytail: the game stacks a new menu on top; here it waits its turn (same result for these one-answer screens). Make it a real stack if a script ever needs the top one answered first.
    TArray<FNvCharScreen> W = MoveTemp(S.Waiting); const int32 Serial = S.Serial;
    S = MoveTemp(New); S.Waiting = MoveTemp(W); S.Serial = Serial + 1;
    G.MenuModeCode = S.Code;       // the game makes the menu inside the command, so MenuMode is true from the same frame on
    if (S.Code == NvCharCode::LoveTester) NvChar::LoveClick(G, NvChar::ELoveClick::StepOne, -1);   // src: LoveTesterMenu::Init 0x007928e0 ends with Object_StepLoveTesterPositionWithOne
}
void Close(UNvGame& G)
{
    FNvCharScreen& S = NvChar::Screen(G);
    S.Code = 0; ++S.Serial; G.MenuModeCode = 0;
    if (S.Waiting.Num()) { FNvCharScreen N = MoveTemp(S.Waiting[0]); S.Waiting.RemoveAt(0); Open(G, MoveTemp(N)); }
}
}

FNvCharScreen& NvChar::Screen(UNvGame& G) { if (!G.CharScreen) G.CharScreen = MakeShared<FNvCharScreen>(); return *G.CharScreen; }
// BSAudio GetSoundHandleByEditorID(id, 0x121).Play: the SOUN with that editor id, played 2D (as NvPlayMenuSound)
static void PlaySoun(UNvGame& G, const TCHAR* EditorId) { if (const int64 S = G.FormByEditorId(TEXT("SOUN"), EditorId)) G.OnSound.Broadcast(S, 0); }

// ================================================================================================================================
// LoveTesterMenu (the Vit-o-Matic Vigor Tester)
// ================================================================================================================================
// src: CreateLoveTesterMenu 0x007915f0 stores the argument in unk58 (the command 0x005cf5e0 passes its number, or 0x23 with no argument through the thunk 0x007915e0)
// port: 0x007928e0 LoveTesterMenu::Init part (rules side): the front model's sequences are read for the page clock (UpdateAnimation); the start values are the
//   ctor's (0x00720550: page 0, special 1, elapsed 0, finished true); its last step (page 1) runs in Open. The models, controls, textures, light: UE side (FVigorTester).
//   0x007915f0 calls Setup = 0x007928e0 and GetNode = 0x007945f0 (the camera): the exe's direct call list of 0x007915f0.
void NvChar::OpenLoveTester(UNvGame& G, int32 Points)
{
    FNvCharScreen S; S.Code = NvCharCode::LoveTester; S.Available = Points;
    TArray<uint8> B; FString E; FNif N;
    if (G.Reader && G.Reader->ReadAsset(TEXT("meshes/architecture/goodsprings/nv_vitomaticvigortester_activate.nif"), B, E) && N.Parse(B, E))   // src: Init 0x007928e0 (exe string)
        for (const FNif::FSequence& Q : N.Sequences) S.SeqLength.Add(Q.Name, N.SeqLength(Q.Name));
    Open(G, MoveTemp(S));
}
// src: LoveTesterMenu::SPECIALBookMenu_GetTotalPointsUsed 0x00794d80: the player's current values of actor values 5..11 added up
int32 NvChar::LoveUsed(UNvGame& G) { int32 N = 0; for (int32 Av = NvAv::Strength; Av <= NvAv::Luck; ++Av) N += int32(G.Av(NvPlayerRef, Av)); return N; }
// src: LoveTesterMenu_GetCurrentStatesActorValue 0x00794d30: page 8 with a 360 controller (_FUN_004b71d0) = special + 4, pages 1..7 = page + 4, else -1. PC: no controller.
int32 NvChar::LoveAv(const FNvCharScreen& S) { return S.Position > 0 && S.Position < 8 ? S.Position + 4 : -1; }
namespace
{
// PlayerCharacter_SetActorBaseValue: the base value; the values derived from SPECIAL follow (Rederive)
void LoveSet(UNvGame& G, int32 Av, int32 V) { float Old[7]; Snapshot(G, Old); G.SetAv(NvPlayerRef, Av, float(V)); Rederive(G, Old, G.TagSkills); }
int32 LoveVal(UNvGame& G, int32 Av) { return int32(G.Av(NvPlayerRef, Av)); }
// RefreshPage 0x00795e20 (only for page <= 8): the machine redraws the page's controls from the state (UE side, FVigorTester::RefreshPage)
void LoveRefresh(UNvGame& G) { FNvCharScreen& S = NvChar::Screen(G); if (S.Code == NvCharCode::LoveTester && S.Position <= 8) ++S.Refresh; }
// src: exe .data 0x011a039c upNames170 (entry 0 is the increasing flag itself, so never a name) and 0x011a03c0 downNames170: 9 pointers each, read from FalloutNV.exe
const TCHAR* const UpNames[9] = { nullptr, TEXT("Forward"), TEXT("Backward"), TEXT("Left"), TEXT("Right"), TEXT("FastForward"), TEXT("FastBackward"), TEXT("FastLeft"), TEXT("FastRight") };
const TCHAR* const DownNames[9] = { TEXT("AimUp"), TEXT("Aim"), TEXT("Holster"), TEXT("JumpLand"), TEXT("JumpLoop"), TEXT("JumpStart"), TEXT("TurnRight"), TEXT("TurnLeft"), TEXT("bad allocation") };
}
// src: UpdateAnimation 0x00791ab0 / StepPosition 0x007949f0: GetSequenceByName(increasing ? upNames[page] : downNames[page]), asked only when !increasing || page > 0;
// a name the front model does not have = no sequence
const TCHAR* NvChar::LoveSeq(const FNvCharScreen& S)
{
    if (S.Position < 0 || S.Position > 8 || (S.bIncreasing && S.Position == 0)) return nullptr;
    const TCHAR* N = S.bIncreasing ? UpNames[S.Position] : DownNames[S.Position];
    return N && S.SeqLength.Contains(N) ? N : nullptr;
}
// port: 0x007949f0 LoveTesterMenu::StepPosition full: forward: page < 8 -> page + 1 and OBJBookSpecialPageTurn, page 8 -> all points used: OBJBookSpecialNumberFinished
//   and close, else UIActivateNothing (no turn); back: page > 0 -> page - 1 and the turn sound. A turn starts the page's sequence on the front model's manager
//   (FUN_0048fef0 / FUN_0047aab0: here SeqStart; the pose is drawn UE side, FVigorTester).
bool NvChar::LoveStep(UNvGame& G, bool bForward)
{
    FNvCharScreen& S = Screen(G);
    if (S.Code != NvCharCode::LoveTester) return false;
    S.bIncreasing = bForward;
    if (bForward)
    {
        if (S.Position >= 8)
        {
            if (LoveUsed(G) == S.Available) { PlaySoun(G, TEXT("OBJBookSpecialNumberFinished")); Close(G); }   // LoveTesterMenu_Close 0x007917a0
            else PlaySoun(G, TEXT("UIActivateNothing"));
            return false;
        }
        ++S.Position;
    }
    else
    {
        if (S.Position <= 0) return false;
        --S.Position;
    }
    PlaySoun(G, TEXT("OBJBookSpecialPageTurn"));
    if (LoveSeq(S)) S.SeqStart = S.Elapsed;
    return true;
}
// port: 0x00791e40 LoveTesterMenu::HandleButton full except case 5 (the mouse: a ray pick on the machine, UE side FVigorTester::Click) and the
//   360-controller branch of cases 2 / 3 (Interface_Has360Controller: PC no). Values: GetBase before, GetCurrent after (the same here: no modifiers in the menu).
void NvChar::LoveButton(UNvGame& G, int32 Button)
{
    FNvCharScreen& S = Screen(G);
    if (S.Code != NvCharCode::LoveTester) return;
    switch (Button)
    {
    case 4:
        if (LoveUsed(G) == S.Available) { PlaySoun(G, TEXT("OBJBookSpecialNumberFinished")); Close(G); }
        else PlaySoun(G, TEXT("UIActivateNothing"));
        break;
    case 0: case 1:
        if (S.bFinished) { LoveStep(G, Button == 0); LoveRefresh(G); }
        break;
    case 2: case 3:
    {
        const int32 Av = LoveAv(S); int32 Before = 0, After = 0;
        if (Av != -1)
        {
            Before = LoveVal(G, Av);
            if (Button == 2) { if (LoveUsed(G) < S.Available) LoveSet(G, Av, FMath::Min(Before + 1, 10)); }
            else LoveSet(G, Av, FMath::Max(Before - 1, 1));
            After = LoveVal(G, Av);
        }
        if (Before > After) PlaySoun(G, TEXT("OBJBookSpecialNumberDown"));
        if (Before < After) PlaySoun(G, TEXT("OBJBookSpecialNumber"));
        LoveRefresh(G);
        break;
    }
    case 6:
        if (S.Position == 8 && S.Special > 1) { --S.Special; PlaySoun(G, TEXT("OBJBookSpecialFocus")); }
        LoveRefresh(G);
        break;
    case 7:
        if (S.Position == 8 && S.Special < 7) { ++S.Special; PlaySoun(G, TEXT("OBJBookSpecialFocus")); }
        LoveRefresh(G);
        break;
    }
}
// port: 0x007927a0 LoveTesterMenu::HandleKeyInput full. Keys (InterfaceManager 0x80000001..4, interfacemanager.cpp:9905-9922): DIK left / right / up / down.
bool NvChar::LoveKey(UNvGame& G, int32 Key)
{
    FNvCharScreen& S = Screen(G);
    if (S.Code != NvCharCode::LoveTester) return false;
    switch (uint32(Key))
    {
    case '+': case '=': case 0x80000003u:
    {
        const int32 Av = LoveAv(S);
        if (Av != -1 && LoveUsed(G) < S.Available && LoveVal(G, Av) < 10) { LoveButton(G, 2); return true; }
        break;
    }
    case '-': case '_': case 0x80000004u:
    {
        const int32 Av = LoveAv(S);
        if (Av != -1 && LoveVal(G, Av) > 1) { LoveButton(G, 3); return true; }
        break;
    }
    case 0x80000001u: case 0x80000002u:
        LoveButton(G, uint32(Key) == 0x80000001u ? 1 : 0);
        return true;
    }
    return false;
}
// port: 0x00791ab0 LoveTesterMenu::UpdateAnimation part (rules side): only while menu 0x432 is on top; the done key (DIK 30, or 16 when the language setting
//   is "FRENCH", exe string 0x0101fd00) went down this frame -> button 4 and nothing else; else the clock moves on and 'finished' = the page sequence
//   is over (no sequence = finished). The sequence's pose itself: UE side.
void NvChar::LoveTick(UNvGame& G, float Dt, bool bDoneKey)
{
    FNvCharScreen& S = Screen(G);
    if (S.Code != NvCharCode::LoveTester || G.MenuModeCode != NvCharCode::LoveTester) return;
    if (bDoneKey) { LoveButton(G, 4); return; }
    S.Elapsed += Dt;
    const TCHAR* Q = LoveSeq(S);
    S.bFinished = !Q || !(S.Elapsed - S.SeqStart < S.SeqLength.FindRef(Q) && S.Position > 0);
}
// The click callbacks Init 0x007928e0 gives the named controls (each ends with RefreshPage 0x00795e20).
void NvChar::LoveClick(UNvGame& G, ELoveClick What, int32 Av)
{
    FNvCharScreen& S = Screen(G);
    if (S.Code != NvCharCode::LoveTester) return;
    switch (What)
    {
    case ELoveClick::StepOne: case ELoveClick::StepZero:
        // port: 0x00795c60 Object_StepLoveTesterPositionWithOne / 0x00795ca0 ...WithZero full: only when finished
        if (S.bFinished) { LoveStep(G, What == ELoveClick::StepOne); LoveRefresh(G); }
        return;
    case ELoveClick::DecreaseCurrent: Av = LoveAv(S); [[fallthrough]];   // port: 0x007958e0 Object_DecreaseCurrentLoveTesterActorValue full (the page's stat)
    case ELoveClick::Decrease:                                           // port: 0x007957c0 Object_DecreaseLoveTesterActorValue full (the control's stat)
        if (Av != -1)
        {
            const int32 V = LoveVal(G, Av);
            if (V > 1) PlaySoun(G, TEXT("OBJBookSpecialNumberDown"));   // exe string 0x010747c4
            LoveSet(G, Av, FMath::Max(V - 1, 1));
        }
        LoveRefresh(G);
        return;
    case ELoveClick::IncreaseCurrent: Av = LoveAv(S); [[fallthrough]];   // port: 0x00795b30 UpdateLoveTester full (the page's stat)
    case ELoveClick::Increase:                                           // port: 0x00795a00 Object_IncreaseLoveTesterActorValue full (the control's stat)
        if (Av != -1)
        {
            const int32 V = LoveVal(G, Av);
            if (V < 10) PlaySoun(G, TEXT("OBJBookSpecialNumber"));      // exe string 0x010747ac
            if (LoveUsed(G) < S.Available) LoveSet(G, Av, FMath::Min(V + 1, 10));
        }
        LoveRefresh(G);
        return;
    case ELoveClick::AllDone:                                            // port: 0x00795ce0 Object_ProcessState_00795ce0 full (AllDone_Btn)
        if (LoveUsed(G) == S.Available) { PlaySoun(G, TEXT("OBJBookSpecialNumberFinished")); Close(G); }
        else PlaySoun(G, TEXT("UIActivateNothing"));
        return;
    }
}

// ================================================================================================================================
// CharGenMenu, mode 1: tag skills (SetTagSkills / AddTagSkills)
// ================================================================================================================================
bool NvChar::AvText(UNvGame& G, int32 Av, FString& Name, FString* Description, FString* Icon)
{
    const FNvAvInfo* I = NvAvInfo(Av); if (!I) return false;
    Name = I->ScriptName;
    // The game keeps one ActorValueInfo per index and shows its full name, description and icon (GetActorValueName, GetActorValueDescription
    // 0x0066e9b0, ActorValue_GetActorValueIcon 0x0066e9f0). The info's form id is section * 100 + 1000 + place in the section
    // (ActorValueInfo::GetActorValueFormID 0x0066fdf0; ActorValue::ToArrayIndex: attributes index - 5 in section 0, skills index - 32 in section 2);
    // the plugin's AVIF record with that form id fills it.
    const int64 Id = Av >= NvAv::Strength && Av <= NvAv::Luck ? 1000 + (Av - 5) : NvAvIsSkill(Av) ? 1200 + (Av - 32) : 0;
    FNvRecord R; FString E; NvForms::FActorValueInfo A;
    if (!Id || !G.Reader->ReadRecord(Id, R, E) || !NvForms::NvReadActorValueInfo(*G.Reader, R, A, E)) return false;
    if (!A.Name.IsEmpty()) Name = A.Name;
    if (Description) *Description = A.Description;
    if (Icon) *Icon = A.Icon;
    return true;
}
// src: CharGenMenu reads the setting at 0x011ccf5c = fAVDTagSkillBonus (exe default 10 at 0x01017b78; the plugin's GMST wins)
float NvChar::TagBonus(UNvGame& G) { return float(G.Rules().G(TEXT("fAVDTagSkillBonus"))); }
void NvChar::OpenTags(UNvGame& G, int32 Points, bool bOnlyAdd, bool bShowTagged)
{
    if (Points <= 0) return;      // src: CharGenMenu_Create 0x00753420 makes no menu for points <= 0
    FNvCharScreen S; S.Code = NvCharCode::CharGen; S.MaxPoints = Points; S.bOnlyAdd = bOnlyAdd; S.bShowTagged = bShowTagged;
    // src: CharGenMenu::BuildSkillList 0x00753b10: every skill actor value without flag 0x2000; a tag skill is shown selected when the "show" byte is set,
    // and counts as used unless only-add. The game reads the tag skills from the player's class slots; the port keeps them in UNvGame::TagSkills.
    for (int32 Av = NvAv::SkillFirst; Av <= NvAv::SkillLast; ++Av)
    {
        const FNvAvInfo* I = NvAvInfo(Av); if (!I || (I->Flags & 0x2000)) continue;
        S.Skills.Add(Av);
        if (bShowTagged && G.TagSkills.Contains(Av)) { S.Picked.Add(Av); if (!bOnlyAdd) ++S.Used; }
    }
    S.Skills.Sort([&G](int32 A, int32 B) { FString NA, NB; AvText(G, A, NA); AvText(G, B, NB); return NA.Compare(NB, ESearchCase::IgnoreCase) < 0; });   // list.Sort(CompareActorValueNames)
    Open(G, MoveTemp(S));
}
bool NvChar::TagToggle(UNvGame& G, int32 Av)
{   // src: CharGenMenu::HandleSkillMenuCommand 0x00753ea0 case 9
    FNvCharScreen& S = Screen(G);
    if (S.Code != NvCharCode::CharGen || !S.Skills.Contains(Av)) return false;
    const bool bSel = S.Picked.Contains(Av);
    if (!((!bSel && S.Used < S.MaxPoints) || (bSel && (!S.bOnlyAdd || !G.TagSkills.Contains(Av))))) return false;
    if (bSel) S.Picked.Remove(Av); else S.Picked.Add(Av);
    S.Used += bSel ? -1 : 1;
    return true;
}
void NvChar::TagReset(UNvGame& G)
{   // src: case 5 with UpdateTagSkillTile 0x007543c0: a selected row is cleared unless the menu is only-add and the skill is already a tag skill; used restarts at 0
    FNvCharScreen& S = Screen(G);
    if (S.Code != NvCharCode::CharGen) return;
    S.Used = 0;
    for (auto It = S.Picked.CreateIterator(); It; ++It) if (!S.bOnlyAdd || !G.TagSkills.Contains(*It)) It.RemoveCurrent();
}
bool NvChar::TagDone(UNvGame& G)
{   // The Done tile can be clicked only when _CurrPoints == _MaxPoints (char_gen_menu.xml CGM_DoneButton target); then CharGenMenu_Close 0x007537b0:
    // every tag slot is cleared and each selected row is set again in list order (CharGenMenu_TagSkillsFunc 0x00754530).
    FNvCharScreen& S = Screen(G);
    if (S.Code != NvCharCode::CharGen || S.Used != S.MaxPoints) return false;
    float Old[7]; Snapshot(G, Old); const TSet<int32> OldTags = G.TagSkills;
    G.TagSkills = S.Picked;
    Rederive(G, Old, OldTags);
    Close(G); return true;
}

// ================================================================================================================================
// TraitMenu
// ================================================================================================================================
void NvChar::OpenTraits(UNvGame& G)
{   // src: TraitMenu_Create 0x007e6990
    FNvCharScreen S; S.Code = NvCharCode::Trait;
    double Max = 3; G.Rules().Gmst().TryGet(TEXT("iTraitMenuMaxNumTraits"), Max);   // exe default 3 (static initializer of the setting at 0x011d2f94); the plugin's GMST wins
    S.MaxTraits = int32(Max);
    FNvRefState& P = G.Player(); const int32 Level = G.PlayerLevel();
    FNvCondContext Ctx = NvLiveCondContext(G, NvPlayerRef, NvPlayerRef);
    struct FRow { int64 Id; bool bOpen; int32 MinLevel; FString Name; };
    TArray<FRow> Rows;
    for (int64 Id : G.Reader->ListRecords(TEXT("PERK")))
    {
        FNvRecord R; FString E; NvForms::FPerk K;
        if (!G.Reader->ReadRecord(Id, R, E) || !NvForms::NvReadPerk(*G.Reader, R, K, E)) continue;
        // level byte (+0x39) > 0, rank below the perk's ranks, trait byte (+0x38), playable byte (+0x3b, BGSPerk::CheckPlayerConditions 0x005eb5e0)
        if (!(int8(K.MinLevel) > 0 && P.Perks.FindRef(Id) < K.NumRanks && K.Trait && K.Playable)) continue;
        FNvRecord CondRec = R; CondRec.Fields = K.Conditions;                     // the perk's own conditions (not those of its entries)
        const TArray<FNvCondition> Cs = NvReadConditions(*G.Reader, CondRec);
        // IsPerkAttainable 0x005eba00 + CheckPlayerConditions: of the perk's conditions only GetIsSex (function 0x46) is tested here
        bool bOk = true;
        for (const FNvCondition& C : Cs) if (C.Function == 0x46 && NvEvaluateCondition(C, Ctx) != ENvTri::True) bOk = false;
        if (!bOk) continue;
        // Tile_UpdateState_007e7670: _TextAlpha 255 when all the perk's conditions pass (BGSPerk_IsPerkAvailable 0x00785150) and its level is reached, else 128.
        // (bHideUnavailablePerks:Interface, exe default 0, would drop the 128 rows; the setting is not read from the ini here.)
        const bool bOpen = (Cs.IsEmpty() || NvEvaluateConditions(Cs, Ctx).Result == ENvTri::True) && int32(K.MinLevel) <= Level;
        Rows.Add({ Id, bOpen, int32(K.MinLevel), K.Name });
    }
    // Trait_CompareForSorting 0x007e7740: _TextAlpha high first, then level, then name
    Rows.Sort([](const FRow& A, const FRow& B) { if (A.bOpen != B.bOpen) return A.bOpen; if (A.MinLevel != B.MinLevel) return A.MinLevel < B.MinLevel; return A.Name.Compare(B.Name, ESearchCase::CaseSensitive) < 0; });
    for (const FRow& Row : Rows) { S.Traits.Add(Row.Id); S.TraitOpen.Add(Row.bOpen); }
    Open(G, MoveTemp(S));
}
bool NvChar::TraitToggle(UNvGame& G, int64 Perk)
{   // src: TraitMenu::HandleTileAction 0x007e7280 case 10
    FNvCharScreen& S = Screen(G);
    const int32 I = S.Code == NvCharCode::Trait ? S.Traits.Find(Perk) : INDEX_NONE;
    if (I == INDEX_NONE) return false;
    if (S.PickedTraits.Contains(Perk)) { S.PickedTraits.Remove(Perk); return true; }
    if (S.TraitOpen[I] && S.PickedTraits.Num() < S.MaxTraits) { S.PickedTraits.Add(Perk); return true; }
    return false;
}
void NvChar::TraitReset(UNvGame& G) { FNvCharScreen& S = Screen(G); if (S.Code == NvCharCode::Trait) S.PickedTraits.Reset(); }   // case 5
void NvChar::TraitDone(UNvGame& G)
{   // port: 0x007e6e10 TraitMenu_Close part: built: each selected row gets SetPerkRank(rank + 1) (TraitMenu_IncreaseSelectedTraitRank 0x007e76e0), then the menu closes;
    // left out (row U_TraitAfter): HUDMainMenu_ClearXPMeterFinishedMoving, ConfigureActorState 0x008c3c40 on a pending level-up, UpdateStatsMenuLevelText 0x007df4e0,
    // StatsMenu::UpdateStatusEffects 0x007df5d0, trait 0x1772 = 1 on the menu tile
    FNvCharScreen& S = Screen(G);
    if (S.Code != NvCharCode::Trait) return;
    for (int64 Perk : S.PickedTraits) G.Player().Perks.FindOrAdd(Perk) += 1;
    G.Changed(NvPlayerRef, ENvRefChange::Value);
    Close(G);
}

// ================================================================================================================================
// MessageMenu (a ShowMessage with buttons) and RaceSexMenu
// ================================================================================================================================
void NvChar::OpenMessage(UNvGame& G, const FString& Text, const TArray<FString>& Buttons, const FString& Title, const FString& Icon)
{
    // port: 0x007a8e60 QueueMessage part: the button list and the '&' hotkey letter (removed from the label; the hotkey itself is not
    // kept: keys are U_Keys), the queue order and pause / tile id / display time / alpha fields are left out (one box at a time here)
    FNvCharScreen S; S.Code = NvCharCode::Message; S.Text = Text; S.Buttons = Buttons; S.Title = Title; S.Icon = Icon;
    for (FString& B : S.Buttons) { const int32 Amp = B.Find(TEXT("&")); if (Amp != INDEX_NONE) B.RemoveAt(Amp, 1); }   // src: FindSubstring('&'), replace 1 char by ""
    G.ButtonPressed = -1; Open(G, MoveTemp(S));
}
void NvChar::MessagePick(UNvGame& G, int32 Button)
{   // src: MessageMenu HandleTileSelection 0x007aa070, tile id 7: the row's button number is stored in InterfaceManager +0xe4 (what GetButtonPressed reads) and the box closes
    FNvCharScreen& S = Screen(G);
    if (S.Code != NvCharCode::Message || !S.Buttons.IsValidIndex(Button) || S.Buttons[Button].IsEmpty()) return;   // an empty (hidden) button has no row
    Close(G); G.ButtonPressed = Button;
    FNvCharScreen& Back = Screen(G);
    if (Back.Code == NvCharCode::RaceSex && Back.bConfirm) { Back.bConfirm = false; if (Button != 1) RaceDone(G); }   // src: UpdateRaceSexMenu 0x007ada40 (the Reflectron's done box)
    if (Back.Code == NvCharCode::RaceSex && Back.bAskRandom) { Back.bAskRandom = false; RaceRandomAnswer(G, Button); }   // src: RaceSexMenu_RandomizeCallback 0x007b51f0 (ConsumeByteAtE4 = the button)
}

// ================================================================================================================================
// RaceSexMenu (the Reflectron, Barber, Plastic Surgeon): the option lists and what a pick does to the player's look (FNvPlayerLook)
// ================================================================================================================================
namespace
{
using namespace NvForms;
template <class T> bool ReadAs(UNvGame& G, int64 Id, T& Out, bool (*Fn)(const UNvGameReader&, const FNvRecord&, T&, FString&))
{
    FNvRecord Rc; FString E; return Id && G.Reader && G.Reader->ReadRecord(Id, Rc, E) && Fn(*G.Reader, Rc, Out, E);
}
// the player's own TESNPC, once: the NPC_ record 0x7 (FNvPlayerLook starts as a copy of it)
void LookInit(UNvGame& G)
{
    FNvPlayerLook& L = G.PlayerLook; FActor A;
    if (L.bSet || !ReadAs(G, NvPlayerBase, A, &NvReadActor)) return;
    L.bSet = true; L.Race = A.Race; L.bFemale = (A.ConfigFlags & 1) != 0; L.Hair = A.Hair; L.Eyes = A.Eyes; L.HairLength = A.HairLength; L.HairColor = A.HairColor;
    L.HeadParts = A.HeadParts; L.Sym = A.FaceGenGeometrySym; L.Asym = A.FaceGenGeometryAsym; L.Tex = A.FaceGenTexture;
}
void LookChanged(UNvGame& G) { G.Changed(NvPlayerRef, ENvRefChange::Look); }
}
// A game setting's text: the plugins' GMST record, else the exe default (GDefs). Read once per reader.
FString NvRsText(UNvGame& G, const TCHAR* Name)
{
    static TMap<FString, FString> Cache; static const void* For = nullptr;
    if (G.Reader && For != &*G.Reader)
    {
        For = &*G.Reader; Cache.Reset();
        for (int64 Id : G.Reader->ListRecords(TEXT("GMST"))) { FNvRecord R; FString E; NvForms::FGameSetting S; if (G.Reader->ReadRecord(Id, R, E) && NvForms::NvReadGameSetting(*G.Reader, R, S, E) && S.Kind == TEXT('s')) Cache.Add(S.EditorId, S.Text); }
    }
    if (const FString* F = Cache.Find(Name)) return *F;
    for (const FDef& D : GDefs) if (!FCString::Strcmp(D.Name, Name)) return D.Text;
    return FString();
}
namespace
{

FNvRsOpt& AddRow(FNvRsList& L, int32 Kind, const FString& Label, const TCHAR* Key = TEXT(""), int64 Form = 0)
{   // src: List4650::CreateEntry (racesexmenu.cpp:5843): one RSM_list_item_template row
    FNvRsOpt& O = L.Opts.AddDefaulted_GetRef(); O.Kind = Kind; O.Label = Label; O.Key = Key; O.Form = Form; return O;
}
FNvRsOpt& AddSlider(FNvRsList& L, int32 Kind, const TCHAR* Key, int32 Lo, int32 Hi, int32 Value, float Frac)
{   // src: RaceSexMenu_MenuOptionList_AddSliderOption (racesexmenu.cpp:2691): range, SetValue (clamped, racesexmenu.cpp:2479), user4 (jump) = max((hi - lo + 1) * clamp(frac, 0, 1), 1)
    FNvRsOpt& O = AddRow(L, Kind, TEXT("%s"), Key); O.bSlider = true; O.Lo = Lo; O.Hi = Hi; O.Value = FMath::Clamp(Value, Lo, Hi);
    O.Jump = int32(FMath::Max(float(Hi - Lo + 1) * FMath::Clamp(Frac, 0.f, 1.f), 1.f)); return O;
}
// src: AddFloatOption (racesexmenu.cpp:2660): a row "%s %c" with '>' (0x3e) that opens the child list; the child's back = this list
void Link(TArray<FNvRsList>& Ls, int32 Parent, int32 Child, const TCHAR* Key) { AddRow(Ls[Parent], Child, TEXT("%s >"), Key); Ls[Child].Back = Parent; }
FNvRsOpt* FindKind(FNvRsList& L, int32 Kind) { for (FNvRsOpt& O : L.Opts) if (O.Kind == Kind) return &O; return nullptr; }   // FindByColor 0x007b4210 (by id)
const int32 RsNoValue = INT32_MIN + 1;                                                           // src: SetupRaceMenu passes 0x80000001: SetValue clamps it to the low end

// src: TESNPC_FillCharGenPresetList 0x00603280: NPC_ forms of the race and sex with ACBS flag 0x4 (first pass), else all of them (second pass), not the player;
// sorted by full name (PresetIndexSortFunction 0x00603220, BSstrcmp)
void FillPresets(UNvGame& G, FNvCharScreen& S)
{
    const FNvPlayerLook& L = G.PlayerLook; S.Presets.Reset();
    TArray<TPair<FString, int64>> Found;
    for (int32 Pass = 0; Pass < 2 && !Found.Num(); ++Pass)
        for (int64 Id : G.Reader->ListRecords(TEXT("NPC_")))
        {
            FActor A; if (Id == NvPlayerBase || !ReadAs(G, Id, A, &NvReadActor)) continue;
            if (A.Race == L.Race && ((A.ConfigFlags & 1) != 0) == L.bFemale && (Pass == 1 || (A.ConfigFlags & 0x4))) Found.Add({A.Name, Id});
        }
    Found.StableSort([](const TPair<FString, int64>& A, const TPair<FString, int64>& B) { return A.Key.Compare(B.Key, ESearchCase::IgnoreCase) < 0; });
    for (const TPair<FString, int64>& F : Found) S.Presets.Add(F.Value);
}
// src: UpdateHairMenuOption 0x007af610: refill the presets; the preset slider (24) is off with none, else range 1..count
void PresetSlider(UNvGame& G, FNvCharScreen& S)
{
    FillPresets(G, S);
    if (FNvRsOpt* P = FindKind(S.Lists[2], 24)) { P->bEnabled = S.Presets.Num() > 0; if (P->bEnabled) { P->Lo = 1; P->Hi = S.Presets.Num(); P->Value = FMath::Clamp(P->Value, 1, P->Hi); } }
}
void SetHairColor(FNvCharScreen& S, FColor C)
{   // src: RaceSexMenu_SetHairColor 0x007afa40: sliders 30 / 31 / 32 = the packed colour's bytes 0 / 1 / 2
    for (FNvRsOpt& O : S.Lists[6].Opts) { if (O.Kind == 30) O.Value = C.R; if (O.Kind == 31) O.Value = C.G; if (O.Kind == 32) O.Value = C.B; }
}
// src: TESNPC::CopyActorBaseData 0x00603790: hair, hair length, eyes, hair colour, head parts (list cleared first), FaceGen offsets
void ApplyPreset(UNvGame& G, FNvCharScreen& S, int32 Value)
{
    FActor A; if (!S.Presets.IsValidIndex(Value - 1) || !ReadAs(G, S.Presets[Value - 1], A, &NvReadActor)) return;
    FNvPlayerLook& L = G.PlayerLook;
    L.Hair = A.Hair; L.HairLength = A.HairLength; L.Eyes = A.Eyes; L.HairColor = A.HairColor; L.HeadParts = A.HeadParts;
    L.Sym = A.FaceGenGeometrySym; L.Asym = A.FaceGenGeometryAsym; L.Tex = A.FaceGenTexture;
    // src: HandleOptionSelection 0x007b4b50 case 24: hair colour sliders from the new colour, the hair colour preset back to its low end showing sRSMCustom
    SetHairColor(S, L.HairColor);
    if (FNvRsOpt* P = FindKind(S.Lists[6], 29)) { P->Value = P->Lo; P->DisplayKey = TEXT("sRSMCustom"); }
}
// src: CreateMenuOption 0x007b5180 (after a race or sex pick): presets refilled, the preset slider set to its low end and applied
void RaceOrSexChanged(UNvGame& G, FNvCharScreen& S)
{
    PresetSlider(G, S);
    if (FNvRsOpt* P = FindKind(S.Lists[2], 24)) { P->Value = P->Lo; if (P->bEnabled) ApplyPreset(G, S, P->Value); }
}
bool HairOk(const FRace& R, const FCharPart& H, bool bFemale)
{   // src: IsHairValidForNPC 0x005fdfa0: in the race's hair list; male: flag 0x2 clear, female: flag 0x4 clear. TESHair_GetPlayable 0x005fdf40: flag 0x1
    return (H.Flags & 1) && R.Hairs.Contains(H.FormId) && !(H.Flags & (bFemale ? 0x4 : 0x2));
}
bool EyesOk(const FRace& R, const FCharPart& E, bool bFemale)
{   // src: TESEyes::CanBeNPC 0x005fc5f0: in the race's eyes list; male: flag 0x2 clear, female: flag 0x4 clear. Playable: flag 0x1 (PopulateEyesList 0x007af450 IsPlayable)
    return (E.Flags & 1) && R.Eyes.Contains(E.FormId) && !(E.Flags & (bFemale ? 0x4 : 0x2));
}
// src: RaceSexMenu_SetActiveList 0x007af180: user0 = the list; entering 5 refills the hair styles (PopulateHairOptions 0x007af300), 8 the eye colours
// (PopulateEyesList 0x007af450), 3 adds or removes the facial hair row by sex (SyncListItemTemplate 0x007af520). A changed row list = a new Serial (the UI rebuilds).
void SetActive(UNvGame& G, FNvCharScreen& S, int32 List)
{
    if (List < 0 || List >= 20) return;
    const FNvPlayerLook& L = G.PlayerLook; FRace R; ReadAs(G, L.Race, R, &NvReadRace);
    if (List == 5 || List == 8)
    {
        FNvRsList& Ls = S.Lists[List]; Ls.Opts.Reset(); Ls.Scroll = 0;
        for (int64 Id : G.Reader->ListRecords(List == 5 ? TEXT("HAIR") : TEXT("EYES")))
        {
            FCharPart P; if (!ReadAs(G, Id, P, &NvReadCharPart)) continue;
            if (List == 5 ? HairOk(R, P, L.bFemale) : EyesOk(R, P, L.bFemale)) AddRow(Ls, List == 5 ? 27 : 33, P.Name, TEXT(""), Id);   // the row's text: the form's full name
        }
        ++S.RowsSerial;
    }
    else if (List == 3)
    {
        FNvRsList& Ls = S.Lists[3]; const int32 At = Ls.Opts.IndexOfByPredicate([](const FNvRsOpt& O) { return O.Kind == 7; });
        if (!L.bFemale && At == INDEX_NONE) { FNvRsOpt O; O.Kind = 7; O.Label = TEXT("%s >"); O.Key = TEXT("sRSMFacialHair"); Ls.Opts.Insert(O, FMath::Min(2, Ls.Opts.Num())); ++S.RowsSerial; }
        if (L.bFemale && At != INDEX_NONE) { Ls.Opts.RemoveAt(At); ++S.RowsSerial; }
    }
    S.Active = List;
    if (List < 4) S.Slot = List;   // port: 0x007fe950 FORenderedMenu::UpdateSlotSelection full: only the active list's button glow shows (FReflectron shows it)
}
// ---- the face shape and tone sliders (lists 10..19)
// TESNPC::GetFaceGenCoords 0x00603ad0: the race's mean for the sex + the NPC's offsets (type 0 = FGGS geometry, 1 = FGTS texture; symmetric)
TArray<float> LookCoords(UNvGame& G, int32 Type)
{
    const FNvPlayerLook& L = G.PlayerLook; FRace R; ReadAs(G, L.Race, R, &NvReadRace); const int32 Sex = L.bFemale ? 1 : 0;
    return NvFaceCoords(Type ? R.FaceGen[Sex].Texture : R.FaceGen[Sex].GeometrySym, Type ? L.Tex : L.Sym);
}
// BSFaceGenManager_OffsetFaceGenCoord 0x00652e00: the NPC's offsets = the coordinates - the race's mean (stored as the record's floats)
void SetLookCoords(UNvGame& G, int32 Type, const TArray<float>& Coords)
{
    FNvPlayerLook& L = G.PlayerLook; FRace R; ReadAs(G, L.Race, R, &NvReadRace); const int32 Sex = L.bFemale ? 1 : 0;
    const TArray<uint8>& Mean = Type ? R.FaceGen[Sex].Texture : R.FaceGen[Sex].GeometrySym; TArray<uint8>& Out = Type ? L.Tex : L.Sym;
    const int32 N = Mean.Num() / 4; Out.SetNumZeroed(N * 4);
    for (int32 I = 0; I < N; ++I) { const float V = (Coords.IsValidIndex(I) ? Coords[I] : 0.f) - NvRead::F32(Mean.GetData() + I * 4); FMemory::Memcpy(Out.GetData() + I * 4, &V, 4); }
}
// src: FaceMorphMenu::BuildMorphOptions 0x007afaf0: shape[] (one per geometry symmetric linear control, in index order) and tone[] (texture symmetric);
// group = the list (20 = not shown), the name = a game setting, min / max = fRSMFaceSliderDefaultMin / Max:Interface (settings 0x011da6a4 / 0x011da6dc) unless
// fixed (exe floats 0x0104a494 = -2, 0x010162c0 = 2, 0x01017718 = 3). The names: the settings' exe strings (global_object_initializers args, read from FalloutNV.exe).
struct FMorphRow { int32 Group; const TCHAR* Name; float Min, Max; };
static const float IniMin = TNumericLimits<float>::Lowest(), IniMax = TNumericLimits<float>::Max();   // markers: the ini settings
static const FMorphRow ShapeRows[] = {
{12, TEXT("sRSMShapeOption01"), IniMin, IniMax},
{12, TEXT("sRSMShapeOption02"), IniMin, IniMax},
{12, TEXT("sRSMShapeOption03"), IniMin, IniMax},
{16, TEXT("sRSMShapeOption04"), IniMin, IniMax},
{16, TEXT("sRSMShapeOption05"), IniMin, IniMax},
{20, nullptr, 0, 0},
{16, TEXT("sRSMShapeOption07"), IniMin, IniMax},
{20, nullptr, 0, 0},
{18, TEXT("sRSMShapeOption09"), IniMin, IniMax},
{18, TEXT("sRSMShapeOption10"), IniMin, IniMax},
{20, nullptr, 0, 0},
{18, TEXT("sRSMShapeOption12"), IniMin, IniMax},
{20, nullptr, 0, 0},
{18, TEXT("sRSMShapeOption14"), IniMin, IniMax},
{20, nullptr, 0, 0},
{13, TEXT("sRSMShapeOption16"), IniMin, IniMax},
{13, TEXT("sRSMShapeOption13"), IniMin, IniMax},
{20, nullptr, 0, 0},
{13, TEXT("sRSMShapeOption19"), IniMin, IniMax},
{20, nullptr, 0, 0},
{20, nullptr, 0, 0},
{10, TEXT("sRSMShapeOption22"), -2.f, 2.f},
{20, nullptr, 0, 0},
{10, TEXT("sRSMShapeOption06"), -2.f, 2.f},
{11, TEXT("sRSMShapeOption13"), IniMin, IniMax},
{11, TEXT("sRSMShapeOption14"), IniMin, IniMax},
{11, TEXT("sRSMShapeOption27"), IniMin, IniMax},
{17, TEXT("sRSMShapeOption11"), IniMin, IniMax},
{17, TEXT("sRSMShapeOption15"), IniMin, IniMax},
{17, TEXT("sRSMShapeOption30"), IniMin, IniMax},
{17, TEXT("sRSMShapeOption07"), IniMin, IniMax},
{20, nullptr, 0, 0},
{20, nullptr, 0, 0},
{20, nullptr, 0, 0},
{20, nullptr, 0, 0},
{15, TEXT("sRSMShapeOption36"), IniMin, IniMax},
{20, nullptr, 0, 0},
{20, nullptr, 0, 0},
{20, nullptr, 0, 0},
{15, TEXT("sRSMShapeOption40"), IniMin, IniMax},
{20, nullptr, 0, 0},
{14, TEXT("sRSMShapeOption42"), IniMin, IniMax},
{20, nullptr, 0, 0},
{14, TEXT("sRSMShapeOption16"), IniMin, IniMax},
{14, TEXT("sRSMShapeOption45"), IniMin, IniMax},
{14, TEXT("sRSMShapeOption46"), IniMin, IniMax},
{20, nullptr, 0, 0},
{14, TEXT("sRSMShapeOption48"), IniMin, IniMax},
{20, nullptr, 0, 0},
{14, TEXT("sRSMShapeOption50"), IniMin, 3.f},
{20, nullptr, 0, 0},
{20, nullptr, 0, 0},
{20, nullptr, 0, 0},
{14, TEXT("sRSMShapeOption54"), IniMin, 3.f},
{20, nullptr, 0, 0}, 

};
static const FMorphRow ToneRows[] = {
{20, nullptr, 0, 0},
{20, nullptr, 0, 0},
{20, nullptr, 0, 0},
{19, TEXT("sBeard"), IniMin, IniMax},
{20, nullptr, 0, 0},
{19, TEXT("sRSMToneOption06"), IniMin, IniMax},
{19, TEXT("sCheeks"), IniMin, IniMax},
{20, nullptr, 0, 0},
{19, TEXT("sRSMEyeSockets"), IniMin, IniMax},
{19, TEXT("sEyebrows"), IniMin, IniMax},
{20, nullptr, 0, 0},
{20, nullptr, 0, 0},
{20, nullptr, 0, 0},
{20, nullptr, 0, 0},
{20, nullptr, 0, 0},
{20, nullptr, 0, 0},
{20, nullptr, 0, 0},
{20, nullptr, 0, 0},
{19, TEXT("sEyeliner"), IniMin, IniMax},
{20, nullptr, 0, 0},
{20, nullptr, 0, 0},
{20, nullptr, 0, 0},
{19, TEXT("sLips"), IniMin, IniMax},
{20, nullptr, 0, 0},
{20, nullptr, 0, 0},
{20, nullptr, 0, 0},
{20, nullptr, 0, 0},
{19, TEXT("sNose"), IniMin, IniMax},
{19, TEXT("sRSMToneOption01"), IniMin, IniMax},
{19, TEXT("sRSMToneOption24"), IniMin, IniMax},
{19, TEXT("sRSMToneOption25"), IniMin, IniMax},
{19, TEXT("sRSMToneOption26"), IniMin, IniMax}, 
};
float MorphBound(UNvGame& G, float V, bool bMax)
{
    if (V == IniMin) return NvIniFloat(*G.Reader, TEXT("Interface"), TEXT("fRSMFaceSliderDefaultMin"), -3.5f);   // the exe default 0x0102caf8 is read through the ini
    if (V == IniMax) return NvIniFloat(*G.Reader, TEXT("Interface"), TEXT("fRSMFaceSliderDefaultMax"), 3.5f);
    return V;
}
// port: 0x007b16d0 SliderMenu::ClampSliderOptions full: each shape (34) / tone (35) slider of lists [From, To) takes int(the control's value x 10): below / above
//   its range -> the end (a change); else the value, except the slider being moved (Selected)
bool ClampSliders(UNvGame& G, FNvCharScreen& S, int32 From, int32 To, int32 Type, const FNvRsOpt* Selected)
{
    const FNvFaceCtl* Ctl = NvFaceCtl(*G.Reader); if (!Ctl) return false;
    const TArray<float> C = LookCoords(G, Type); bool bChanged = false;
    for (int32 I = From; I < To && I < S.Lists.Num(); ++I)
        for (FNvRsOpt& O : S.Lists[I].Opts)
        {
            if (O.Kind != 34 && O.Kind != 35) continue;
            const int32 V = int32(Ctl->Value(Type, int32(O.Form), C) * 10.0);
            if (V < O.Lo) { O.Value = O.Lo; bChanged = true; }
            else if (V > O.Hi) { O.Value = O.Hi; bChanged = true; }
            else if (&O != Selected) O.Value = V;
        }
    return bChanged;
}
// port: 0x007b18f0 HandleMenuKey full: 34 -> ClampSliderOptions(10, 0x13, geometry), 35 -> (0x13, 0x14, texture), again while it changed something (at most 4 times)
void MorphKey(UNvGame& G, FNvCharScreen& S, int32 Kind, const FNvRsOpt* Selected = nullptr)
{
    uint32 N = 0; bool bOk = false;
    do { bOk = Kind == 34 ? ClampSliders(G, S, 10, 0x13, 0, Selected) : ClampSliders(G, S, 0x13, 0x14, 1, Selected); } while (bOk && N++ < 3);
}
// port: 0x007afaf0 FaceMorphMenu::BuildMorphOptions part: one slider per shown control (id 34 shape, 35 tone): range min x 10 .. max x 10, value = the control's
//   value clamped to it, x 10, step 0.25, display " " (morphFormat, exe 0x01020770), its control index kept; the tone rows in the game's order; then HandleMenuKey(34 / 35).
//   Left out: the flags 8 / 9 tail (UpdateFaceGen / UpdatePlayerBody: the look is rebuilt by LookChanged).
void MorphOptions(UNvGame& G, FNvCharScreen& S)
{
    const FNvFaceCtl* Ctl = NvFaceCtl(*G.Reader); if (!Ctl) return;
    for (int32 I = 10; I <= 19; ++I) S.Lists[I].Opts.RemoveAll([](const FNvRsOpt& O) { return O.Kind == 34 || O.Kind == 35; });
    auto Add = [&](const FMorphRow& R, int32 Kind, int32 Index, int32 Type, const TArray<float>& C)
    {
        const float Lo = MorphBound(G, R.Min, false), Hi = MorphBound(G, R.Max, true);
        const float V = FMath::Max(FMath::Min(Ctl->Value(Type, Index, C), Hi), Lo);
        FNvRsOpt& O = AddSlider(S.Lists[R.Group], Kind, R.Name, int32(Lo * 10.0), int32(Hi * 10.0), int32(V * 10.0), 0.25f);
        O.Display = TEXT(" "); O.Form = Index;
    };
    const TArray<float> Geo = LookCoords(G, 0), Tex = LookCoords(G, 1);
    for (int32 I = 0; I < Ctl->Lin[0][0].Num() && I < int32(UE_ARRAY_COUNT(ShapeRows)); ++I) if (ShapeRows[I].Group < 20 && ShapeRows[I].Name) Add(ShapeRows[I], 34, I, 0, Geo);
    for (int32 I : { 29, 28, 30, 31, 8, 9, 18, 27, 22, 5, 6, 3 }) if (I < int32(UE_ARRAY_COUNT(ToneRows)) && ToneRows[I].Group < 20 && ToneRows[I].Name) Add(ToneRows[I], 35, I, 1, Tex);
    MorphKey(G, S, 34); MorphKey(G, S, 35);
    ++S.RowsSerial;
}
// The look's coordinates as the game holds them (race mean + offsets) for the four blocks, and back (OffsetFaceGenCoord 0x00652e00 on all four)
struct FLookCoords { TArray<float> Geo, GeoAsym, Tex; };
FLookCoords AllCoords(UNvGame& G)
{
    const FNvPlayerLook& L = G.PlayerLook; FRace R; ReadAs(G, L.Race, R, &NvReadRace); const int32 Sex = L.bFemale ? 1 : 0;
    return { NvFaceCoords(R.FaceGen[Sex].GeometrySym, L.Sym), NvFaceCoords(R.FaceGen[Sex].GeometryAsym, L.Asym), NvFaceCoords(R.FaceGen[Sex].Texture, L.Tex) };
}
void SetAllCoords(UNvGame& G, const FLookCoords& C)
{
    FNvPlayerLook& L = G.PlayerLook; FRace R; ReadAs(G, L.Race, R, &NvReadRace); const int32 Sex = L.bFemale ? 1 : 0;
    auto Off = [](const TArray<uint8>& Mean, const TArray<float>& V, TArray<uint8>& Out)
    {
        const int32 N = Mean.Num() / 4; Out.SetNumZeroed(N * 4);
        for (int32 I = 0; I < N; ++I) { const float X = (V.IsValidIndex(I) ? V[I] : 0.f) - NvRead::F32(Mean.GetData() + I * 4); FMemory::Memcpy(Out.GetData() + I * 4, &X, 4); }
    };
    Off(R.FaceGen[Sex].GeometrySym, C.Geo, L.Sym); Off(R.FaceGen[Sex].GeometryAsym, C.GeoAsym, L.Asym); Off(R.FaceGen[Sex].Texture, C.Tex, L.Tex);
}
// port: 0x007b4b50 HandleOptionSelection case 26 part (age; left out: flag 9 on = the body rebuild RaceSexMenu_UpdatePlayerBody 0x007b25a0 waits for the
//   next BuildMorphOptions 0x007afaf0, here LookChanged rebuilds face and body at once): a = int(slider x 5.55 + 9.45); the texture age keeps its distance to the geometry age; both clamped to
//   15..65 (the geometry one as an int); BSFaceGenManager_SetFaceCoordAttribute(0, 0 / 1); the offsets stored back (copied when they differ)
void AgeLook(UNvGame& G, int32 Slider)
{
    const FNvFaceCtl* Ctl = NvFaceCtl(*G.Reader); if (!Ctl || !Ctl->bGen) return;
    FLookCoords C = AllCoords(G);
    int32 Amount = int32(float(Slider) * 5.550000190734863f + 9.449999809265137f);
    const float First = Ctl->Attr(0, 0, C.Geo), Second = Ctl->Attr(0, 1, C.Tex);
    float Remaining = Second - (First - float(Amount));
    Amount = int32(FMath::Min(FMath::Max(float(Amount), 15.f), 65.f)); Remaining = FMath::Min(FMath::Max(Remaining, 15.f), 65.f);
    Ctl->SetAttr(0, 0, C.Geo, float(Amount)); Ctl->SetAttr(0, 1, C.Tex, Remaining);
    SetAllCoords(G, C);
}
// port: 0x00601830 TESNPC::RandomizeFace full on the player's look: a random face round the race's mean (0x00652fc0 -> 0x00aad6b0: symmetric = mean + gaussian x
//   fNPCGeneticVariation x 1.5 (exe double 0x01016ff0), asymmetric = 0; the gaussian: NvFaceGaussian), then age (attribute 0) and the second attribute set as below,
//   the hair length (when not kept), the offsets stored (the game copies them only when CompareFaceGenCoord says they differ and then drops the cached face
//   texture: the same bytes here, the rebuild is the caller's LookChanged). RandomFloat0To1 0x005c5420 (the game's Mersenne twister, seeded from the clock): FMath::FRand stands in.
void RandomizeLook(UNvGame& G, bool bKeepAge, bool bKeepShape, bool bKeepOther)
{
    const FNvFaceCtl* Ctl = NvFaceCtl(*G.Reader); if (!Ctl || !Ctl->bGen) return;
    FNvPlayerLook& L = G.PlayerLook; FRace R; ReadAs(G, L.Race, R, &NvReadRace); const int32 Sex = L.bFemale ? 1 : 0;
    double Mag = 0.5; G.Rules().Gmst().TryGet(TEXT("fNPCGeneticVariation"), Mag);   // the setting at 0x011cb7a0 (its initializer pushes "fNPCGeneticVariation", default 0.5 at 0x01016248)
    auto Floats = [](const TArray<uint8>& B) { TArray<float> O; for (int32 I = 0; I + 4 <= B.Num(); I += 4) O.Add(NvRead::F32(B.GetData() + I)); return O; };
    FLookCoords C{ Floats(R.FaceGen[Sex].GeometrySym), {}, Floats(R.FaceGen[Sex].Texture) };
    C.GeoAsym.SetNumZeroed(R.FaceGen[Sex].GeometryAsym.Num() / 4);
    for (float& V : C.Geo) V += float(NvFaceGaussian() * Mag * 1.5);   // the loops' order: geometry symmetric, (asymmetric: 0), texture symmetric
    for (float& V : C.Tex) V += float(NvFaceGaussian() * Mag * 1.5);
    float First = Ctl->Attr(0, 0, C.Geo), Second = Ctl->Attr(0, 1, C.Tex);
    float Value = bKeepAge ? First : FMath::FRand() * 50.f + 15.f, Other = Second - (First - Value);
    Value = FMath::Min(FMath::Max(Value, 15.f), 65.f); Other = FMath::Min(FMath::Max(Other, 15.f), 65.f);
    Ctl->SetAttr(0, 0, C.Geo, Value); Ctl->SetAttr(0, 1, C.Tex, Other);
    First = Ctl->Attr(1, 0, C.Geo); Second = Ctl->Attr(1, 1, C.Tex);
    if (bKeepShape) { Value = First; Other = Second; } else { Value = FMath::FRand() * 4.f - 2.f; Other = Second - (First - Value); }
    Value = FMath::Min(FMath::Max(Value, -2.f), 2.f); Other = FMath::Min(FMath::Max(Other, -2.f), 2.f);
    Ctl->SetAttr(1, 0, C.Geo, Value); Ctl->SetAttr(1, 1, C.Tex, Other);
    if (!bKeepOther) L.HairLength = FMath::FRand();
    SetAllCoords(G, C);
}
// port: 0x007b51f0 RaceSexMenu_RandomizeCallback full: the box's button 1 (yes) or flag 7 -> RandomizeFace(1, 0, 1), flag 7 on, HandleMenuKey(34 / 35),
//   UpdateFaceGen / UpdatePlayerBody (LookChanged)
void RandomizeNow(UNvGame& G, FNvCharScreen& S, bool bYes)
{
    if (!bYes && !S.bFlag7) return;
    RandomizeLook(G, true, false, true); S.bFlag7 = true;
    MorphKey(G, S, 34); MorphKey(G, S, 35);
    LookChanged(G);
}
// port: 0x007af770 ApplyParam full: the coordinates (race mean + offsets), the control set to value / 10 (shape: geometry, else texture), the offsets stored back;
//   flag 8 (+ 9 for tone) = the face / body to rebuild (LookChanged)
void ApplyMorph(UNvGame& G, const FNvRsOpt& O)
{
    const FNvFaceCtl* Ctl = NvFaceCtl(*G.Reader); if (!Ctl) return;
    const int32 Type = O.Kind != 0x22 ? 1 : 0;
    TArray<float> C = LookCoords(G, Type); Ctl->Set(Type, int32(O.Form), C, float(O.Value) / 10.f); SetLookCoords(G, Type, C);
}
}

// src: Interface_CreateRaceSexMenu(kind) -> SetupRaceMenu 0x007acb60 (racesexmenu.cpp:3338): kind 1 Reflectron, 2 barber, 3 plastic surgeon
void NvChar::OpenRace(UNvGame& G, int32 Kind)
{
    LookInit(G);
    FNvCharScreen S; S.Code = NvCharCode::RaceSex; S.RaceKind = Kind; S.Lists.SetNum(20);
    // src: SetupRaceMenu racesexmenu.cpp:3508: valued0 (current) = clamp(setting DAT_011da6cc = ini [Interface] fRSMStartingZoom, 0, 1), valuec8 (desired) = the same
    S.ZoomCurrent = S.ZoomDesired = FMath::Clamp(NvIniFloat(*G.Reader, TEXT("Interface"), TEXT("fRSMStartingZoom"), 0.7f), 0.f, 1.f);
    S.Turn = PI - 0.5235987901687622f;   // src: UpdatePlayerFaceScene 0x007fd6c0: SetLocalRotation(pi about z), then RaceSexMenu_RotatePlayer(0.5235987901687622, true)
    TArray<FNvRsList>& Ls = S.Lists; const FNvPlayerLook& L = G.PlayerLook;
    static const TCHAR* Keys[20] = { TEXT("sRSMSex"), TEXT("sRSMRace"), TEXT("sRSMFace"), TEXT("sRSMHair"), TEXT("sRSMCustomize"), TEXT("sRSMHairStyle"), TEXT("sRSMHairColor"), TEXT("sRSMFacialHair"), TEXT("sRSMEyeColor"),
        TEXT("sShape"), TEXT("sRSMGeneral"), TEXT("sForehead"), TEXT("sBrow"), TEXT("sEyes"), TEXT("sNose"), TEXT("sMouth"), TEXT("sCheeks"), TEXT("sJaw"), TEXT("sChin"), TEXT("sTone") };   // names[0..19] (setting objects 0x011d1f38 ...)
    for (int32 I = 0; I < 20; ++I) { Ls[I].Key = Keys[I]; Ls[I].Name = (I < 4 && Kind != 2 && Kind != 3) ? FString::Printf(TEXT("%d. %%s"), I + 1) : FString(TEXT("%s")); }   // formats "1. %s".."4. %s" (exe 0x01075ae4..0x01075acc), kinds 2 / 3 plain
    AddRow(Ls[0], 21, TEXT("%s"), TEXT("sMale")); AddRow(Ls[0], 22, TEXT("%s"), TEXT("sFemale"));
    for (int64 Id : G.Reader->ListRecords(TEXT("RACE"))) { FRace R; if (ReadAs(G, Id, R, &NvReadRace) && (R.Flags & 1)) AddRow(Ls[1], 23, R.Name, TEXT(""), Id); }   // TESRace_GetPlayable 0x0059f610: DATA flag 0x1
    AddSlider(Ls[2], 24, TEXT("sRSMPreset"), 1, 20, RsNoValue, 0.25f);
    Link(Ls, 2, 4, TEXT("sRSMCustomize"));
    AddRow(Ls[2], 25, TEXT("%s"), TEXT("sRSMRandomize"));
    AddSlider(Ls[2], 26, TEXT("sRSMAge"), 1, 10, RsNoValue, 0.25f).Display = TEXT(" ");          // display string at 0x01020770
    Link(Ls, 3, 5, TEXT("sRSMHairStyle")); Link(Ls, 3, 6, TEXT("sRSMHairColor"));
    if (!L.bFemale) Link(Ls, 3, 7, TEXT("sRSMFacialHair")); else Ls[7].Back = 3;
    Link(Ls, 4, 9, TEXT("sShape")); Link(Ls, 4, 19, TEXT("sTone")); Link(Ls, 4, 8, TEXT("sRSMEyeColor"));
    AddSlider(Ls[6], 29, TEXT("sRSMPreset"), 0, 15, RsNoValue, 0.25f).DisplayKey = TEXT("sRSMCustom");
    AddSlider(Ls[6], 30, TEXT("sRSMRedAbbrev"), 0, 255, L.HairColor.R, 0.125f);
    AddSlider(Ls[6], 31, TEXT("sRSMGreenAbbrev"), 0, 255, L.HairColor.G, 0.125f);
    AddSlider(Ls[6], 32, TEXT("sRSMBlueAbbrev"), 0, 255, L.HairColor.B, 0.125f);
    for (int64 Id : G.Reader->ListRecords(TEXT("HDPT"))) { FCharPart P; if (ReadAs(G, Id, P, &NvReadCharPart) && (P.Flags & 1)) AddRow(Ls[7], 28, P.Name, TEXT(""), Id); }   // BGSHeadPart::IsPlayable 0x005e7a60: flag 0x1
    for (int32 J = 10; J < 19; ++J) Link(Ls, 9, J, Keys[J]);
    MorphOptions(G, S);                                                                          // lists 10..19: BuildMorphOptions 0x007afaf0
    if (Kind == 2) { S.NameList = 3; S.Active = 3; }
    else if (Kind == 3) { S.NameList = 2; S.Active = 2; }
    else { Ls[0].Next = 1; Ls[1].Back = 0; Ls[1].Next = 2; Ls[2].Back = 1; Ls[2].Next = 3; Ls[3].Back = 2; S.NameList = 3; S.Active = 0; }   // CopyControlValues 0..3: the back / next chain
    if (Kind != 2) PresetSlider(G, S);                                                           // UpdateHairMenuOption (kinds 1 and 3)
    Open(G, MoveTemp(S));
}

void NvChar::RaceRandomAnswer(UNvGame& G, int32 Button) { FNvCharScreen& S = Screen(G); if (S.Code == NvCharCode::RaceSex) RandomizeNow(G, S, Button == 1); }

bool NvChar::RaceSelected(UNvGame& G, const FNvRsOpt& O)
{   // the ApplyToAllTiles predicates: RaceSexMenu_IsPlayerSex 0x007ad940, IsHairMatching 0x007ad7f0 (race), RaceSexMenu_HairStyle_IsSelected 0x007ad860,
    // IsArgValueInSubLookup 0x007ad9c0 (head parts), IsAnimationMatch 0x007ad8d0 (eyes)
    const FNvPlayerLook& L = G.PlayerLook;
    switch (O.Kind)
    {
    case 21: return !L.bFemale; case 22: return L.bFemale; case 23: return O.Form == L.Race; case 27: return O.Form == L.Hair;
    case 28: return L.HeadParts.Contains(O.Form); case 33: return O.Form == L.Eyes;
    }
    return false;
}

void NvChar::RaceClick(UNvGame& G, int32 OptIndex)
{   // src: RaceSexMenu_DoClick 0x007adce0
    FNvCharScreen& S = Screen(G);
    if (S.Code != NvCharCode::RaceSex || !S.Lists.IsValidIndex(S.Active) || !S.Lists[S.Active].Opts.IsValidIndex(OptIndex)) return;
    const FNvRsOpt O = S.Lists[S.Active].Opts[OptIndex]; FNvPlayerLook& L = G.PlayerLook;
    if (O.bSlider) return;
    switch (O.Kind)
    {
    case 21: case 22: case 23:
        if (RaceSelected(G, O)) return;
        if (O.Kind == 22) L.HeadParts.Reset();                                                   // female: the head parts list is cleared first
        if (O.Kind == 23) L.Race = O.Form; else L.bFemale = O.Kind == 22;                       // TESNPCRaceUpdates::SetRace 0x0060b240 (the face offsets stay) / the sex flag
        RaceOrSexChanged(G, S); LookChanged(G); ++S.RowsSerial; return;   // the rows are made again in place; the menu stays open (no new Serial)
    case 25:
        // src: RaceSexMenu_DoClick 0x007adce0 case 0x19: flag 7 -> the callback now; else a message box sRSMConfirmRandomize with sNo / sYes (button 1 = yes)
        if (S.bFlag7) { RandomizeNow(G, S, false); return; }
        {
            S.bAskRandom = true;
            FNvCharScreen M; M.Code = NvCharCode::Message; M.Text = NvRsText(G, TEXT("sRSMConfirmRandomize")); M.Buttons = { NvRsText(G, TEXT("sNo")), NvRsText(G, TEXT("sYes")) };
            G.ButtonPressed = -1;
            FNvCharScreen Under = MoveTemp(S); const int32 Serial = Under.Serial; TArray<FNvCharScreen> W = MoveTemp(Under.Waiting); W.Insert(MoveTemp(Under), 0);
            S = MoveTemp(M); S.Waiting = MoveTemp(W); S.Serial = Serial + 1; G.MenuModeCode = S.Code;   // over the Reflectron, as the done box (RaceNext)
        }
        return;
    case 27: if (!RaceSelected(G, O)) { L.Hair = O.Form; LookChanged(G); } return;              // TESNPC::SetHair 0x006031e0
    case 33: if (!RaceSelected(G, O)) { L.Eyes = O.Form; LookChanged(G); } return;              // TESNPC::SetEyes 0x00603200
    case 28: { const bool bWas = RaceSelected(G, O); L.HeadParts.Reset(); if (!bWas) L.HeadParts.Add(O.Form); LookChanged(G); return; }   // the list is cleared, then the row added unless it was the selected one
    default: if (O.Kind < 20) SetActive(G, S, O.Kind); return;                                  // a "%s >" row opens its list
    }
}

bool NvChar::RaceSlide(UNvGame& G, int32 OptIndex, int32 Value)
{   // src: RaceSexMenu_MenuOption_SetValue (racesexmenu.cpp:2479): clamped to the range, false when unchanged; then HandleOptionSelection 0x007b4b50
    FNvCharScreen& S = Screen(G);
    if (S.Code != NvCharCode::RaceSex || !S.Lists.IsValidIndex(S.Active) || !S.Lists[S.Active].Opts.IsValidIndex(OptIndex)) return false;
    FNvRsOpt& O = S.Lists[S.Active].Opts[OptIndex]; FNvPlayerLook& L = G.PlayerLook;
    if (!O.bSlider || !O.bEnabled) return false;
    const int32 To = FMath::Clamp(Value, O.Lo, O.Hi);
    const bool bCustom = O.Kind == 29 && O.DisplayKey == TEXT("sRSMCustom");                     // HandlePendingTileAction 0x007b4930: the colour preset showing sRSMCustom applies its value as it is
    if (To == O.Value && !bCustom) return false;
    O.Value = To;
    if (S.Active == 6)
    {   // ApplyHairOption 0x007af900: 29 = the preset colour iHairColor%02d, its name sHairColor%d; any other slider = sRSMCustom. UpdatePackedColorAndFaceGen 0x007b3660 packs the three sliders
        if (O.Kind == 29)
        {
            O.DisplayKey = FString::Printf(TEXT("sHairColor%d"), To);
            double V = 0; if (G.Rules().Gmst().TryGet(FString::Printf(TEXT("iHairColor%02d"), To), V)) SetHairColor(S, FColor(uint32(V) & 0xFF, (uint32(V) >> 8) & 0xFF, (uint32(V) >> 16) & 0xFF));
        }
        else if (FNvRsOpt* P = FindKind(S.Lists[6], 29)) P->DisplayKey = TEXT("sRSMCustom");
        int32 C[3] = {}; for (const FNvRsOpt& X : S.Lists[6].Opts) if (X.Kind >= 30 && X.Kind <= 32) C[X.Kind - 30] = X.Value;
        L.HairColor = FColor(uint8(C[0]), uint8(C[1]), uint8(C[2]), 255); LookChanged(G); S.bFlag7 = false; return true;
    }
    // port: 0x007b4b50 HandleOptionSelection case 24 part (read to the end): CopyActorBaseData (the preset), HandleMenuKey(34 / 35), UpdateFaceGen(1, 1, 0),
    //   UpdatePlayerBody, RebuildFaceGen, UpdateEyeTextures (all = LookChanged), flags 8 / 9 off, the hair colour sliders and the colour preset row (ApplyPreset).
    //   Left out: flag 0 on (the hair list refill mark: U_RsListRefill).
    if (O.Kind == 24) { ApplyPreset(G, S, To); MorphKey(G, S, 34); MorphKey(G, S, 35); LookChanged(G); }
    // port: 0x007b4b50 HandleOptionSelection case 34 / 35 part: ApplyParam 0x007af770 (it always sets flag 8, so the flag 8 test always passes), HandleMenuKey,
    //   UpdateFaceGen 0x007b1e70 (0, 1, 0) for shape / (0, 0, 1) for tone, flag 8 off. Left out: UpdateFaceGen's face-only rebuild and tone's flag 9 (the body
    //   rebuild waits for the next BuildMorphOptions): LookChanged rebuilds face and body at once.
    if (O.Kind == 34 || O.Kind == 35) { ApplyMorph(G, O); MorphKey(G, S, O.Kind, &O); LookChanged(G); }
    if (O.Kind == 26) { AgeLook(G, To); MorphKey(G, S, 34); MorphKey(G, S, 35); LookChanged(G); }        // case 26 (age), then HandleMenuKey(34 / 35), UpdateFaceGen
    S.bFlag7 = false;                                                                           // HandleOptionSelection's last step: RaceSexMenu_SetFlag(7, false)
    return true;
}

// port: 0x007ae420 RaceSexMenuState::UpdateZoomAndScroll part: the mouse branch (a wheel notch over the zoom tile moves the wanted zoom, over any other
// tile it is HandleSelection 2 / 3; then the eased move of the zoom). Left out: the 360 controller branch, the four sounds (zoom / turn loops: their
// editor ids are set by the menu's constructor, not read), HandlePendingTileAction while the left button drags (slider drag, DoStillDown not built).
// port: 0x007b1b60 RaceSexMenuCamera::UpdateProgress part: fProgress = clamp(fProgress + delta, 0, 1), true when it changed (the placing is FFaceScene's)
void NvChar::RaceWheel(UNvGame& G, bool bUp, bool bOnZoomTile)
{
    FNvCharScreen& S = Screen(G);
    if (S.Code != NvCharCode::RaceSex) return;
    if (bOnZoomTile) { S.ZoomDesired = FMath::Clamp(S.ZoomDesired + (bUp ? -0.125f : 0.125f), 0.f, 1.f); return; }   // src: up ? DAT_01075aec (-0.125) : DAT_0105559c (0.125), clamp 0..1
    if (S.Lists.IsValidIndex(S.Active))                                                    // src: HandleSelection(up ? 2 : 3): the active list one row up / down
    {
        int32& Sc = S.Lists[S.Active].Scroll; Sc = FMath::Clamp(Sc + (bUp ? -1 : 1), 0, FMath::Max(0, S.Lists[S.Active].Opts.Num() - 1));
    }
}
bool NvChar::RaceZoomTick(UNvGame& G, double DeltaMs)
{
    FNvCharScreen& S = Screen(G);
    if (S.Code != NvCharCode::RaceSex || G.MenuModeCode != S.Code) return false;          // src: Interface_IsTopMenuID(GetClass())
    const double Accel = 3.12499992105586e-06;                                             // src: DAT_01075af8 (double), per ms of GetTickCount (Cmd_GetSessionTime_Execute 0x00457fe0)
    auto Progress = [&S](float D) { const float Old = S.ZoomCurrent; S.ZoomCurrent = FMath::Clamp(S.ZoomCurrent + D, 0.f, 1.f); return Old != S.ZoomCurrent; };
    if (S.ZoomCurrent < S.ZoomDesired)
    {
        S.ZoomVelocity += float(DeltaMs * Accel);
        float Inc = float(DeltaMs * S.ZoomVelocity);
        if (S.ZoomDesired < S.ZoomCurrent + Inc) Inc = S.ZoomDesired - S.ZoomCurrent;
        return Progress(Inc);
    }
    if (S.ZoomCurrent > S.ZoomDesired)
    {
        S.ZoomVelocity -= float(DeltaMs * Accel);
        float Dec = float(DeltaMs * S.ZoomVelocity);
        if (S.ZoomDesired > S.ZoomCurrent + Dec) Dec = S.ZoomDesired - S.ZoomCurrent;
        return Progress(Dec);
    }
    S.ZoomVelocity = 0;
    return false;
}

// port: 0x007b1970 RaceSexMenu_RotatePlayer part: h = the scene's z angle - offset, wrapped into 0..2 pi, false when unchanged and not forced; the matrix is
// made by FFaceScene (MakeZRotation). Left out: the weight / height scale matrix (the actor's own scale is kept), UpdateShadowSceneNode.
// The angle is kept here instead of read back from the matrix (DecomposeToEulerAngles of a pure z turn gives the same angle back).
bool NvChar::RaceTurn(UNvGame& G, float Offset, bool bForce)
{
    FNvCharScreen& S = Screen(G);
    if (S.Code != NvCharCode::RaceSex) return false;
    float H = S.Turn - Offset;
    if (H < 0.f) H += 6.2831854820251465f; else if (H > 6.2831854820251465f) H -= 6.2831854820251465f;
    if (S.Turn == H && !bForce) return false;
    S.Turn = H; return true;
}
// port: 0x007ae1b0 RaceSexMenu_DoDownClick full: case 0x69 (a slider marker) keeps the row and its value, then falls into case 1 (the face grab tile): the mouse x.
// The decompile reads that store as an interface timer, but DoStillDown 0x007ae240 subtracts it from the mouse x and writes the mouse x back into the same field +0xb8.
void NvChar::RaceDown(UNvGame& G, int32 TileId, float MouseX, int32 OptIndex)
{
    FNvCharScreen& S = Screen(G);
    if (S.Code != NvCharCode::RaceSex) return;
    if (TileId == 0x69 && S.Lists.IsValidIndex(S.Active) && S.Lists[S.Active].Opts.IsValidIndex(OptIndex)) { S.DragOpt = OptIndex; S.DragBase = S.Lists[S.Active].Opts[OptIndex].Value; }
    if (TileId == 0x69 || TileId == 1) S.DownX = MouseX;
}
// port: 0x007ae240 RaceSexMenu_DoStillDown part: id 0x69: value = RoundToNearestStep(the value at the down click + (high - low) x (mouse x - down x) / the bar's
//   width (the row's child 0x65), 1) (0x004bd510: int part + 1 when the rest >= 0.5); a change runs HandleOptionSelection (RaceSlide). Id 1: turn by (mouse x - last x) /
//   width of tile 1 (a function static: the first width seen) x 2 pi, then last x = mouse x. Left out: RaceSexMenu_SetFlag(5) (the turn loop sound).
void NvChar::RaceStillDown(UNvGame& G, int32 TileId, float MouseX, float Width, int32 OptIndex)
{
    FNvCharScreen& S = Screen(G);
    if (S.Code != NvCharCode::RaceSex) return;
    const float Delta = MouseX - S.DownX;
    if (Delta == 0.f) return;
    if (TileId == 0x69)
    {
        if (OptIndex != S.DragOpt || !S.Lists.IsValidIndex(S.Active) || !S.Lists[S.Active].Opts.IsValidIndex(OptIndex) || Width == 0.f) return;   // not a game step: no row / a zero-width bar
        const FNvRsOpt& O = S.Lists[S.Active].Opts[OptIndex];
        const float V = float(S.DragBase) + float(O.Hi - O.Lo) * (Delta / Width);
        const int32 R = int32(V) + (V - float(int32(V)) < 0.5f ? 0 : 1);
        RaceSlide(G, OptIndex, R);
        return;
    }
    if (TileId != 1) return;
    static const float Tile1Width = Width;                                                 // src: static float sfWidth = tile7c->GetFloat(0xfb1)
    if (Tile1Width == 0.f) return;                                                         // not a game step: a zero-width tile would divide by 0
    RaceTurn(G, Delta / Tile1Width * 6.2831854820251465f, false);
    S.DownX = MouseX;
}

void NvChar::RaceBack(UNvGame& G) { FNvCharScreen& S = Screen(G); if (S.Code == NvCharCode::RaceSex && S.Lists.IsValidIndex(S.Active)) SetActive(G, S, S.Lists[S.Active].Back); }   // DoClick index 4
// port: 0x007fe6c0 FORenderedMenuRaceSex::HandleRaceSexMenuInput part: the hit button's sound and list (the pick itself: FReflectron::ButtonAt).
// port: 0x007fe910 RaceSexMenu::OnRaceSelected_Thunk full: OnRaceSelected = RaceSexMenu_SetActiveList 0x007af180 (units.json), the button index as the list.
void NvChar::RaceButton(UNvGame& G, int32 Slot)
{
    FNvCharScreen& S = Screen(G);
    if (S.Code != NvCharCode::RaceSex || Slot < 0 || Slot > 3) return;
    PlaySoun(G, TEXT("UIMenuMode"));   // src: forenderedmenuracesex.cpp:440 GetSoundHandleByEditorID("UIMenuMode", 0x121).Play
    SetActive(G, S, Slot);
}
void NvChar::RaceNext(UNvGame& G)
{   // DoClick index 5: on the name list a message box "sRSMConfirmDone sRSMCharacter?" ("%s %s?" at 0x01074e34) with sYes / sNo; else the next list
    FNvCharScreen& S = Screen(G);
    if (S.Code != NvCharCode::RaceSex || !S.Lists.IsValidIndex(S.Active)) return;
    if (S.Active != S.NameList) { SetActive(G, S, S.Lists[S.Active].Next); return; }
    S.bConfirm = true;
    FNvCharScreen M; M.Code = NvCharCode::Message;
    M.Text = FString::Printf(TEXT("%s %s?"), *NvRsText(G, TEXT("sRSMConfirmDone")), *NvRsText(G, TEXT("sRSMCharacter")).ToLower());   // done label lower case (SetupRaceMenu, language != 1)
    M.Buttons = { NvRsText(G, TEXT("sYes")), NvRsText(G, TEXT("sNo")) };                       // UpdateRaceSexMenu 0x007ada40: button 1 goes back to the lists, any other closes (so 0 = yes)
    G.ButtonPressed = -1;
    FNvCharScreen Under = MoveTemp(S); const int32 Serial = Under.Serial; TArray<FNvCharScreen> W = MoveTemp(Under.Waiting); W.Insert(MoveTemp(Under), 0);
    S = MoveTemp(M); S.Waiting = MoveTemp(W); S.Serial = Serial + 1; G.MenuModeCode = S.Code;   // the box opens over the Reflectron; when it closes the Reflectron comes back (Close pops Waiting[0])
    // ponytail: one MenuModeCode, so while the box is up MenuMode 1036 reads false (the game has both menus open); a menu stack if a script ever polls 1036 then
}
void NvChar::RaceDone(UNvGame& G) { if (Screen(G).Code == NvCharCode::RaceSex) Close(G); }

// ================================================================================================================================
// FNvCharUi: the menu XML of the open screen, its list rows, hover and click by tile id (Menu::HandleSelection / HandleMouseover)
// ================================================================================================================================
struct FNvCharUi
{
    FNvHud Menu; UNvGame* G = nullptr; FNvTile* Root = nullptr; int32 Code = 0;
    FNvTile* List = nullptr; TArray<FNvTile*> Rows; TArray<int64> RowData; FNvTile* Over = nullptr;
    TArray<FString> MissingTiles;

    static const TCHAR* XmlOf(int32 C)
    {
        switch (C)
        {
        case NvCharCode::Message: return TEXT("menus/message_menu.xml");                       // MessageMenu_Create 0x007a8ba0
        case NvCharCode::RaceSex: return TEXT("menus/chargen/race_sex_menu.xml");
        case NvCharCode::CharGen: return TEXT("menus/chargen/char_gen_menu.xml");   // exe string 0x01071c5c
        case NvCharCode::LoveTester: return TEXT("menus/chargen/love_tester_menu.xml");   // src: CreateLoveTesterMenu 0x007915f0 "Data\Menus\CharGen\love_tester_menu.xml"
        case NvCharCode::Trait: return TEXT("menus/trait_menu.xml");                             // TraitMenu_Create 0x007e6990
        }
        return TEXT("");
    }
    FNvMenuSystem& Sys() { return Menu.System(); }
    static int32 U(const TCHAR* Name) { return NvMenuTable::AddUserTrait(Name); }
    void Num(FNvTile* T, const TCHAR* Trait, float V) { if (T) Sys().SetNumber(T, Trait, V, &Menu.Stats); }
    void Str(FNvTile* T, const TCHAR* Trait, const FString& V) { if (T) Sys().SetString(T, Trait, V, &Menu.Stats); }
    FString Text(const TCHAR* Name)
    {
        const FString V = Menu.GameString(Name); if (!V.IsEmpty()) return V;
        for (const FDef& D : GDefs) if (!FCString::Strcmp(D.Name, Name)) return D.Text;
        return FString();
    }
    FString Fill(const FString& Format, const FString& Key) { return Key.IsEmpty() ? Format : Format.Replace(TEXT("%s"), *Text(*Key)); }   // a row's text: the format with its game setting
    FNvTile* FindId(FNvTile* T, int32 Id) const
    {
        if (T->Find(NvT::Id) && int32(T->GetFloat(NvT::Id)) == Id) return T;
        for (FNvTile* C : T->Children) if (FNvTile* F = FindId(C, Id)) return F;
        return nullptr;
    }
    FNvTile* ById(int32 Id) { FNvTile* T = Root ? FindId(Root, Id) : nullptr; if (!T) MissingTiles.AddUnique(FString::Printf(TEXT("id %d"), Id)); return T; }   // Menu::AssignTileByID: the class keeps its tiles by <id>
    int32 RowOf(FNvTile* T) const { for (; T; T = T->Parent) { const int32 I = Rows.Find(T); if (I != INDEX_NONE) return I; } return INDEX_NONE; }

    FNvTile* AddRow(const TCHAR* Template, const FString& Label, int64 Data, int32 Id)
    {   // ListBox<T>::AddItem (listbox.cpp line 7236 on): a tile from the template, its string, tile id, list index
        FNvTile* T = List ? Sys().InstantiateTemplate(List, Template, FString(), Menu.Stats) : nullptr;
        if (!T) { MissingTiles.AddUnique(FString::Printf(TEXT("template %s"), Template)); return nullptr; }
        Str(T, TEXT("string"), Label); Num(T, TEXT("id"), float(Id)); Num(T, TEXT("listindex"), float(Rows.Num()));
        Rows.Add(T); RowData.Add(Data); return T;
    }
    float Layout() { return Sys().LayoutList(List, Rows, Menu.Stats); }   // FNvMenuSystem::LayoutList (NvMenu.cpp)

    bool Load(UNvGame& InG, float PixelW, float PixelH, FString& Error)
    {
        G = &InG; const FNvCharScreen& S = NvChar::Screen(InG); Code = S.Code;
        Menu.bOwnAlpha = true;
        if (!Menu.Load(*G->Reader, PixelW, PixelH, Error, XmlOf(Code))) return false;
        Root = Menu.MenuTile(); if (!Root) { Error = TEXT("no menu tile"); return false; }
        Num(Root, TEXT("alpha"), 255); Num(Root, TEXT("visible"), 1);     // the menu fade (menufade) is shown at once, as the name menu does
        if (Code == NvCharCode::Message)
        {   // port: 0x007a92e0 MsgMenu::PopulateFromMessageData part: the menu width override (uiWidth) is always 0 here (ShowMessage passes 0), so its
            // branches are left out; the fade / alpha tail after line 1233 (tiles 0 and 5 _alpha, the menu stack test) is not ported (the box shows at once)
            FNvTile* Main = ById(0); FNvTile* Title = ById(1); FNvTile* Icon = ById(2); FNvTile* Body = ById(3); List = ById(4);
            const float HorBuf = Root->GetFloat(U(TEXT("_horbuf")));
            PlaySoun(*G, TEXT("UIPopUpMessageWindow"));                                         // src: kSound is empty -> s_szPopUp "UIPopUpMessageWindow", flags 0x121
            Str(Body, TEXT("string"), S.Text);                                                 // src: m_pTiles[3] string = kText
            float TitleW = 0;
            if (!S.Title.IsEmpty())
            {   // src: m_pTiles[1] string = the title, visible; width = GetStringDimensions(title, font 6, tile width or FLT_MAX 0x01016970).x + 100
                Str(Title, TEXT("string"), S.Title); Num(Title, TEXT("visible"), 1);
                TitleW = FNvFonts::Get().Layout(S.Title, 6, Title->GetFloat(NvT::Width)).Width + 100.f;
            }
            else Num(Title, TEXT("visible"), 0);
            int32 MaxW = 0;
            for (int32 I = 0; I < S.Buttons.Num(); ++I)
            {   // src: one row per non-empty ';' part, data = cButtonBase + index (an empty part still counts), tile id 7
                if (S.Buttons[I].IsEmpty()) continue;
                FNvTile* Row = AddRow(TEXT("MM_ButtonTemplate"), S.Buttons[I], I, 7); if (!Row) continue;
                FNvTile* Txt = Row->FindChildByName(TEXT("ListItemText"));                    // src: s_szListItemText
                if (Txt) MaxW = FMath::Max(MaxW, int32(FNvFonts::Get().Layout(Txt->GetString(NvT::String), 2, Txt->GetFloat(NvT::Width)).Width));   // src: GetStringDimensions(text, font 2, width or FLT_MAX).x
            }
            float TextExtra = 0;
            if (!S.Icon.IsEmpty()) { Str(Icon, TEXT("filename"), S.Icon); Num(Icon, TEXT("visible"), 1); TextExtra = 120.f; }   // src: m_pTiles[2] filename = icon, +120
            else Num(Icon, TEXT("visible"), 0);
            const float ListH = Layout(), ButtonsW = MaxW + 80.f;                             // src: iMaxWidthCur + 80
            Num(List, TEXT("height"), ListH); Num(List, TEXT("width"), ButtonsW);
            const float MaxMenu = Root->GetFloat(U(TEXT("_MaxMenuWidth"))), MinMenu = Root->GetFloat(U(TEXT("_MinMenuWidth")));
            const float Wrap = MaxMenu - HorBuf * 2 - (S.Icon.IsEmpty() ? 0.f : 120.f);        // src: _MaxMenuWidth - 2 x _horbuf, - 120 when tile 2 shows
            Num(Body, TEXT("wrapwidth"), Wrap);
            const FNvTextLayout L = FNvFonts::Get().Layout(S.Text, 2, Wrap);
            Num(Title, TEXT("justify"), L.LineCount > 1 ? 1.f : 2.f); Num(Body, TEXT("justify"), L.LineCount > 1 ? 1.f : 2.f);   // src: lines > 1: 1 (left) else 2 (centre), tiles 1 and 3
            const float TextW = HorBuf * 2 + L.Width + TextExtra;
            Num(Main, TEXT("width"), FMath::Max(FMath::Min(FMath::Max(FMath::Max(TitleW, TextW), HorBuf * 2 + ButtonsW), MaxMenu), MinMenu));   // src: max(title, text, buttons), min _MaxMenuWidth, max _MinMenuWidth
        }
        else if (Code == NvCharCode::CharGen)
        {   // CharGenMenu_Create 0x00753420: tiles 0 title, 1 list, 2 icon, 3 info text, 4 counter, 5 reset, 6 done
            ById(0); List = ById(1); ById(2); ById(3); ById(4);
            Num(Root, TEXT("_OnlyAdd"), S.bOnlyAdd ? 1.f : 0.f);
            Str(ById(5), TEXT("string"), Text(TEXT("sReset"))); Str(ById(6), TEXT("string"), Text(TEXT("sDone")));
            // port: 0x00753b10 CharGenMenu::BuildSkillList part: the list tile's y (trait 4002) = the float 65 at exe 0x0102243c (units.json
            // ?g_011c72f0_arg1@fnv_00753b10: the menu's constant, shared with a renderer setting's default), one row per skill (template: exe string 0x01071ca0).
            // + the tutorial: TutorialManager ShowMessage(14, the menu's class 1048, 500 ms) (0x00753b10, chargenmenu.cpp:1412). The rows' values / tags: NvChar::OpenTags.
            NvTutorialShowMessage(*G, 14, NvCharCode::CharGen, 500);
            Num(List, TEXT("y"), 65);
            for (int32 Av : S.Skills) { FString N; NvChar::AvText(*G, Av, N); AddRow(TEXT("CGM_SelectItemTemplate"), N, Av, 9); }
            Layout();
        }
        else if (Code == NvCharCode::LoveTester)
        {   // src: LoveTesterMenu::InitializeCollection 0x00791750: the menu needs its 8 tiles (+0x28..+0x44, by id); a missing one fails the menu ("Special book
            //   menu creation failed... Missing index"): MissingTiles. The machine itself is drawn UE side (FVigorTester), the menu tiles show nothing of their own.
            for (int32 Id = 0; Id < 8; ++Id) ById(Id);
        }
        else if (Code == NvCharCode::Trait)
        {   // TraitMenu_Create 0x007e6990: tiles 0 title, 1 list, 2 icon, 3 description, 4 counter, 5 reset, 6 continue, 7 badge, 8 description scrollbar
            Str(ById(0), TEXT("string"), Fmt(Text(S.MaxTraits == 1 ? TEXT("sTraitMenuTitleTextSingular") : TEXT("sTraitMenuTitleText")), S.MaxTraits));
            List = ById(1); ById(2); ById(3); ById(4); ById(7); ById(8);
            Str(ById(5), TEXT("string"), Text(TEXT("sReset"))); Str(ById(6), TEXT("_Title"), Text(TEXT("sDone")));
            for (int32 I = 0; I < S.Traits.Num(); ++I)
            {   // TraitMenu::PopulatePerkList 0x007e7030
                FNvRecord R; FString E; NvForms::FPerk K;
                if (!G->Reader->ReadRecord(S.Traits[I], R, E) || !NvForms::NvReadPerk(*G->Reader, R, K, E)) continue;
                const int32 Rank = G->Player().Perks.FindRef(S.Traits[I]);
                FString N = K.Name.IsEmpty() ? Text(TEXT("sMissingName")) : K.Name;
                if (K.NumRanks > 1 && Rank > 0) N = FString::Printf(TEXT("%s (%d)"), *N, Rank + 1);
                FNvTile* T = AddRow(TEXT("LUM_PerkTemplate"), N, S.Traits[I], 10);
                Num(T, TEXT("_Rank"), float(Rank + 1)); Num(T, TEXT("_TextAlpha"), S.TraitOpen[I] ? 255.f : 128.f);   // floats at 0x01023cd8 / 0x0101e704
            }
            Layout();
        }
        else if (Code == NvCharCode::RaceSex)
        {   // every list's rows hang under RSM_Background (tile 0); a row shows while its user0 = the menu's user0 (the active list): the XML's <visible>
            List = ById(0); ById(1); ById(2); ById(3); ById(4); ById(5);
            Str(Root, TEXT("user1"), TEXT("<")); Str(Root, TEXT("user2"), TEXT(">"));      // SetupRaceMenu: user1 / user2 = the slider arrows (exe strings 0x01063ab4, 0x010692d0)
            Str(ById(4), TEXT("string"), Text(TEXT("sBack")));                             // tile 4 = sBack (SetupRaceMenu, display 0xfc4)
            for (int32 I = 0; I < S.Lists.Num(); ++I)
            {
                const FNvRsList& L = S.Lists[I];
                if (FNvTile* H = Sys().InstantiateTemplate(List, TEXT("RSM_list_item_template"), FString(), Menu.Stats))
                {   // the list's header (racesexmenu.cpp:2584): user0 = the list, string = its name, target (0xfaf) 0, _is_header 1
                    Num(H, TEXT("user0"), float(I)); Str(H, TEXT("string"), Fill(L.Name, L.Key)); Num(H, TEXT("target"), 0); Num(H, TEXT("_is_header"), 1);
                }
                for (int32 J = 0; J < L.Opts.Num(); ++J)
                {   // CreateEntry (racesexmenu.cpp:5843): the template, its string, user0 = the list, target 1
                    const FNvRsOpt& O = L.Opts[J]; const TCHAR* Tpl = O.bSlider ? TEXT("RSM_slider_option_template") : TEXT("RSM_list_item_template");
                    FNvTile* T = Sys().InstantiateTemplate(List, Tpl, FString(), Menu.Stats);
                    if (!T) { MissingTiles.AddUnique(FString::Printf(TEXT("template %s"), Tpl)); continue; }
                    Num(T, TEXT("user0"), float(I)); Str(T, TEXT("string"), Fill(O.Label, O.Key)); Num(T, TEXT("target"), 1);
                    Rows.Add(T); RowData.Add((int64(I) << 16) | J);
                }
            }
        }
        Refresh();
        return true;
    }

    void Refresh()
    {
        const FNvCharScreen& S = NvChar::Screen(*G);
        if (S.Code != Code) return;
        auto Counter = [this](const FString& Line, int32 Left)
        {   // CharGenMenu::UpdatePointsDisplay 0x00753d20
            FNvTile* T = ById(4);
            if (Left == 0) { Num(T, TEXT("visible"), 0); return; }
            Str(T, TEXT("string"), Fmt(Line, Left) + (Left != 1 ? Text(TEXT("sPluralPlain")) : FString())); Num(T, TEXT("visible"), 1);
        };
        if (Code == NvCharCode::CharGen)
        {
            const float Bonus = NvChar::TagBonus(*G);
            for (int32 I = 0; I < Rows.Num(); ++I)
            {   // BuildSkillList: _BaseValue = the permanent value, less the bonus for a tag skill; _AddedValue = the bonus while selected. CharGenMenu::UpdateValueString 0x007545a0: 0..100
                const int32 Av = int32(RowData[I]); const bool bSel = S.Picked.Contains(Av);
                const float Base = G->Player().ValueBase.FindRef(Av) - (G->TagSkills.Contains(Av) ? Bonus : 0.f);
                Num(Rows[I], TEXT("_BaseValue"), Base); Num(Rows[I], TEXT("_selected"), bSel ? 1.f : 0.f); Num(Rows[I], TEXT("_AddedValue"), bSel ? Bonus : 0.f);
                Str(Rows[I], TEXT("_ValueString"), FString::FromInt(FMath::Clamp(int32(Base + (bSel ? Bonus : 0.f)), 0, 100)));
            }
            Num(Root, TEXT("_CurrPoints"), float(S.Used)); Num(Root, TEXT("_MaxPoints"), float(S.MaxPoints));
            Str(ById(0), TEXT("string"), Fmt(Text(TEXT("sSkillsTitle")), S.Used, S.MaxPoints));
            Counter(Text(TEXT("sSkillsCount")), S.MaxPoints - S.Used);
        }
        else if (Code == NvCharCode::Trait)
        {
            for (int32 I = 0; I < Rows.Num(); ++I) Num(Rows[I], TEXT("_selected"), S.PickedTraits.Contains(RowData[I]) ? 1.f : 0.f);
            Num(Root, TEXT("_CurrPoints"), float(S.PickedTraits.Num())); Num(Root, TEXT("_MaxPoints"), float(S.MaxTraits));
            const int32 Left = S.MaxTraits - S.PickedTraits.Num();       // TraitMenu::UpdateValueDifferenceMessage 0x007e71b0
            Str(ById(4), TEXT("string"), Fmt(Text(Left == 1 ? TEXT("sTraitMenuCounterSingular") : TEXT("sTraitMenuCounter")), Left)); Num(ById(4), TEXT("visible"), 1);
        }
        else if (Code == NvCharCode::RaceSex && S.Lists.IsValidIndex(S.Active))
        {
            const FNvRsList& A = S.Lists[S.Active];
            Num(Root, TEXT("user0"), float(S.Active));                                     // RaceSexMenu_SetActiveList 0x007af180: menu trait 0x1004
            const float Top = List->GetFloat(U(TEXT("_top_bound"))), Bot = List->GetFloat(U(TEXT("_bot_bound")));
            TMap<int32, float> Y; float Last = 0; int32 Seen = 0;
            for (int32 R = 0; R < Rows.Num(); ++R)
            {
                const int32 I = int32(RowData[R] >> 16), J = int32(RowData[R] & 0xFFFF);
                if (!S.Lists.IsValidIndex(I) || !S.Lists[I].Opts.IsValidIndex(J)) continue;
                const FNvRsOpt& O = S.Lists[I].Opts[J]; FNvTile* T = Rows[R];
                // CreateEntry: y = the row before's y + height, the first at _top_bound; ScrollBy moves the list by whole rows
                float& At = Y.FindOrAdd(I, Top); if (J == 0) { At = Top; for (int32 K = 0; K < S.Lists[I].Scroll && K < Rows.Num(); ++K) At -= T->GetFloat(NvT::Height); }
                Num(T, TEXT("y"), At); At += T->GetFloat(NvT::Height);
                if (I == S.Active) { Last = At; ++Seen; }
                if (O.Kind == 21 || O.Kind == 22 || O.Kind == 23 || O.Kind == 27 || O.Kind == 28 || O.Kind == 33) Num(T, TEXT("_selected"), NvChar::RaceSelected(*G, O) ? 2.f : 1.f);   // ApplyToAllTiles: 2 selected, 1 not
                if (O.bSlider)
                {   // the slider's traits: user1 value, user2 low, user3 high, user4 jump, user5 display (the value, unless a display string is set: SetValue racesexmenu.cpp:2479)
                    Num(T, TEXT("user1"), float(O.Value)); Num(T, TEXT("user2"), float(O.Lo)); Num(T, TEXT("user3"), float(O.Hi)); Num(T, TEXT("user4"), float(O.Jump));
                    Str(T, TEXT("user5"), !O.DisplayKey.IsEmpty() ? Text(*O.DisplayKey) : !O.Display.IsEmpty() ? O.Display : FString::FromInt(O.Value));
                    Num(T, TEXT("_enabled"), O.bEnabled ? 1.f : 0.f);                      // SetTileEnabled 0x007b3970
                }
            }
            // SetActiveList: back (tile 4) shows with a back list; next (tile 5) with a next list or on the name list, reading sDone (upper case) there, else sNext
            Num(ById(4), TEXT("visible"), A.Back < 20 ? 1.f : 0.f);
            const bool bName = S.Active == S.NameList;
            Num(ById(5), TEXT("visible"), (A.Next < 20 || bName) ? 1.f : 0.f); Str(ById(5), TEXT("string"), bName ? Text(TEXT("sDone")).ToUpper() : Text(TEXT("sNext")));
            // UpdateMinusPlusTiles (racesexmenu.cpp:4145): the arrows show when the list can move that way
            Num(ById(2), TEXT("visible"), A.Scroll > 0 ? 1.f : 0.f); Num(ById(3), TEXT("visible"), (Seen && Last > Bot) ? 1.f : 0.f);
        }
    }

    // The top tile under a point (menu coordinates) that can be clicked: visible, target, with an id.
    FNvTile* Hit(float X, float Y) const { return Root ? Root->HitTest(FVector2f(X, Y), true, List) : nullptr; }   // the top click target with an id; rows scrolled out of the list box (clipwindow) don't count

    void Hover(FNvTile* T)
    {
        if (T == Over) return;
        if (Over) Num(Over, TEXT("mouseover"), 0);
        Over = T; if (!T) return;
        Num(T, TEXT("mouseover"), 1);
        const int32 Row = RowOf(T);
        if (Row == INDEX_NONE) return;
        if (Code == NvCharCode::CharGen || Code == NvCharCode::Trait) NvPlayMenuSound(*G, 4);   // src: a new row under the mouse plays focus: chargenmenu.cpp:267 (CharGenMenu ids 8 / 9), traitmenu.cpp:602
        // the list's highlight box follows the row under the mouse (HighlightList UpdateHighlightTraits 0x007a73e0: _highlight_y = the row's y, _selected_height = its height)
        Num(List, TEXT("_highlight_y"), Rows[Row]->GetFloat(NvT::Y)); Num(List, TEXT("_selected_height"), Rows[Row]->GetFloat(NvT::Height));
        if (Code == NvCharCode::CharGen)
        {   // CharGenMenu::HandleTileClick 0x00753870 ids 8 / 9: icon + description of the row's actor value
            FString N, D, I; NvChar::AvText(*G, int32(RowData[Row]), N, &D, &I);
            Str(ById(2), TEXT("filename"), I); Str(ById(3), TEXT("string"), D); Num(ById(2), TEXT("visible"), I.IsEmpty() ? 0.f : 1.f); Num(ById(3), TEXT("visible"), 1);
        }
        else if (Code == NvCharCode::Trait)
        {   // TraitMenu::UpdatePerkTile 0x007e6ea0
            FNvRecord R; FString E; NvForms::FPerk K;
            if (G->Reader->ReadRecord(RowData[Row], R, E) && NvForms::NvReadPerk(*G->Reader, R, K, E))
            {
                Str(ById(2), TEXT("filename"), K.Icon); Num(ById(2), TEXT("visible"), K.Icon.Len() > 1 ? 1.f : 0.f);
                Str(ById(3), TEXT("string"), K.Description); Num(ById(3), TEXT("visible"), 1); Num(ById(7), TEXT("visible"), 0);
                Num(ById(8), TEXT("_current_value"), 0); Num(ById(8), TEXT("_SetInCode"), 1);
            }
        }
    }
    void Click(FNvTile* T)
    {   // Menu::HandleSelection(id, tile) of each class
        if (!T || !T->Find(NvT::Id)) return;
        const int32 Id = int32(T->GetFloat(NvT::Id)), Row = RowOf(T);
        const int64 Data = Row != INDEX_NONE ? RowData[Row] : 0;
        const int32 UsedBefore = NvChar::Screen(*G).Used;
        switch (Code)
        {
        case NvCharCode::Message: if (Id == 7 && Row != INDEX_NONE) NvChar::MessagePick(*G, int32(Data)); break;
        case NvCharCode::CharGen: if (Id == 9 && Row != INDEX_NONE) NvChar::TagToggle(*G, int32(Data)); else if (Id == 5) NvChar::TagReset(*G); else if (Id == 6) NvChar::TagDone(*G); break;
        case NvCharCode::Trait: if (Id == 10 && Row != INDEX_NONE) NvChar::TraitToggle(*G, Data); else if (Id == 5) NvChar::TraitReset(*G); else if (Id == 6) NvChar::TraitDone(*G); break;
        case NvCharCode::RaceSex:
        {   // RaceSexMenu_DoClick 0x007adce0 + HandlePendingTileAction 0x007b4930 (slider parts 100 left arrow, 102 bar left, 103 bar right, 104 right arrow)
            FNvCharScreen& S = NvChar::Screen(*G);
            if (Id == 4) NvChar::RaceBack(*G);
            else if (Id == 5) NvChar::RaceNext(*G);
            else if (Id == 2 || Id == 3) NvChar::RaceWheel(*G, Id == 2, false);           // the same HandleSelection(2 / 3) the wheel sends
            else if (Row != INDEX_NONE && int32(Data >> 16) == S.Active && S.Lists[S.Active].Opts.IsValidIndex(int32(Data & 0xFFFF)))
            {
                const int32 J = int32(Data & 0xFFFF); const FNvRsOpt& O = S.Lists[S.Active].Opts[J];
                if (!O.bSlider) NvChar::RaceClick(*G, J);
                else if (Id == 100 || Id == 104) NvChar::RaceSlide(*G, J, O.Value + (Id == 100 ? -1 : 1));   // ReadOptionValue 0x007b3900: user6 unset -> a step of 1
                else if (Id == 102 || Id == 103) NvChar::RaceSlide(*G, J, O.Value + (Id == 102 ? -O.Jump : O.Jump));
            }
            break;
        }
        }
        // src: CharGenMenu::HandleSelection: a tag toggle that changed the points plays prev/next (chargenmenu.cpp:1594), reset plays OK when the points changed
        // (chargenmenu.cpp:1627); TraitMenu::HandleTileAction 0x007e7280: reset plays OK (traitmenu.cpp:642), a row plays its own clicksound trait (Tile_PlayTileSound 0xfcb, traitmenu.cpp:362)
        if (Code == NvCharCode::CharGen && Id == 9 && Row != INDEX_NONE && NvChar::Screen(*G).Used != UsedBefore) NvPlayMenuSound(*G, 3);
        if (Code == NvCharCode::CharGen && Id == 5 && NvChar::Screen(*G).Used != UsedBefore) NvPlayMenuSound(*G, 1);
        if (Code == NvCharCode::Trait && Id == 5) NvPlayMenuSound(*G, 1);
        if (Code == NvCharCode::Trait && Id == 10 && Row != INDEX_NONE) NvPlayMenuSound(*G, int32(T->GetFloat(NvT::ClickSound, -1.f)));
        Refresh();
    }
    void Wheel(float Notches)
    {   // FNvMenuSystem::WheelList (NvMenu.cpp)
        Sys().WheelList(List, Notches, Menu.Stats);
    }
};

// ================================================================================================================================
// Runtime: the Slate widget and the world part that shows the open screen
// ================================================================================================================================
namespace
{
class SNvCharWidget : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SNvCharWidget) {} SLATE_END_ARGS()
    void Construct(const FArguments&) {}
    FNvCharUi Ui;
    bool bOnDevice = false, bOffscreen = false;   // the Reflectron: the menu shows on the device's Screen only; the flat copy stays (unpainted), the mouse goes through the device (ScreenPick)
    const FSlateBrush* DeviceView = nullptr;      // the device seen by its own camera (FReflectron::ViewBrush), drawn over the whole view
    const FSlateBrush* FaceView = nullptr;        // the player's face scene (FFaceScene), drawn into the screen picture under the menu
    virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& Geo, const FSlateRect& Cull, FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle& Style, bool bParentEnabled) const override
    {
        if (bOnDevice && !bOffscreen)
        {
            if (DeviceView) FSlateDrawElement::MakeBox(Out, Layer, Geo.ToPaintGeometry(), DeviceView);
            return Layer + 1;
        }
        // port: 0x007fe1f0 FORenderedMenuRaceSex_Draw part: the face scene goes into the screen picture first; 0x007fba00 FORenderedMenu::Render then draws the menu tiles over it (FFaceScene has the rest)
        // The face scene fills the picture 1:1 (FORenderedMenuRaceSex_Draw 0x007fe1f0 draws it first, full size); the crop of FReflectron::Draw is for the tiles only,
        // so it is undone here. Cropped too, the oval showed the body's shoulder (play.log / live-4.png 2026-11-15).
        if (bOffscreen && FaceView) FSlateDrawElement::MakeBox(Out, Layer++, Geo.MakeChild(Geo.GetLocalSize(), FSlateLayoutTransform(), FSlateRenderTransform(FScale2f(0.63f, 0.65f), FVector2f(0.37f * 1280.f, 0.34f * 960.f)), FVector2f::ZeroVector).ToPaintGeometry(), FaceView);
        return SCompoundWidget::OnPaint(Args, Geo, Cull, Out, Layer, Style, bParentEnabled);
    }
    bool Load(UNvGame& G, UWorld& World)
    {
        FVector2D Size; World.GetGameViewport()->GetViewportSize(Size);
        FString E; if (!Ui.Load(G, Size.X, Size.Y, E)) { UE_LOG(LogTemp, Error, TEXT("NV_CHARGEN %s"), *E); return false; }
        ChildSlot[Ui.Menu.MakeWidget()];
        UE_LOG(LogTemp, Display, TEXT("NV_CHARGEN opened menu=%d xml=%s rows=%d missing=%d"), Ui.Code, FNvCharUi::XmlOf(Ui.Code), Ui.Rows.Num(), Ui.MissingTiles.Num());
        return true;
    }
    virtual bool SupportsKeyboardFocus() const override { return true; }
    // The Reflectron (bOnDevice): the mouse goes through the device's Screen (FReflectron::Pick) and its buttons (FReflectron::ButtonAt).
    // In: the mouse as a fraction of the view (the device picture fills the widget). A miss gives no menu point (nothing under the mouse).
    TFunction<bool(const FVector2D&, FVector2D&)> ScreenPick; TFunction<int32(const FVector2D&)> ButtonPick;
    static FVector2D Frac(const FGeometry& Geo, const FPointerEvent& E) { return Geo.AbsoluteToLocal(E.GetScreenSpacePosition()) / FVector2D(FMath::Max(1.f, Geo.GetLocalSize().X), FMath::Max(1.f, Geo.GetLocalSize().Y)); }
    FVector2D ToMenu(const FGeometry& Geo, const FPointerEvent& E)
    {
        if (bOnDevice && ScreenPick) { FVector2D P; return ScreenPick(Frac(Geo, E), P) ? P : FVector2D(-1e6, -1e6); }
        // the painter's mapping (SNvHudWidget::OnPaint): menu height = widget height, centred across
        const float Scale = Geo.GetLocalSize().Y / Ui.Menu.ScreenH();
        FVector2D P = Geo.AbsoluteToLocal(E.GetScreenSpacePosition()); P.X -= (Geo.GetLocalSize().X - Ui.Menu.ScreenW() * Scale) * 0.5f;
        return P / Scale;
    }
    int32 DownId = -1;   // the tile id the left button went down on (the game's pending tile action)
    FNvTile* DownTile = nullptr; int32 DownOpt = -1;   // that tile, and its slider row's option (a 0x69 drag)
    virtual FReply OnMouseMove(const FGeometry& Geo, const FPointerEvent& E) override
    {
        const FVector2D P = ToMenu(Geo, E); Ui.Hover(Ui.Hit(P.X, P.Y));
        if (DownId == 1 && Ui.G && E.IsMouseButtonDown(EKeys::LeftMouseButton))   // src: UpdateZoomAndScroll: while the left button is held, HandlePendingTileAction -> DoStillDown
            if (FNvTile* Grab = Ui.ById(1)) NvChar::RaceStillDown(*Ui.G, 1, P.X, Grab->GetFloat(NvT::Width));
        if (DownId == 0x69 && Ui.G && DownTile && DownTile->Parent && E.IsMouseButtonDown(EKeys::LeftMouseButton))
            for (FNvTile* C : DownTile->Parent->Children)   // DoStillDown: the marker's parent's child 0x65 (the bar) gives the width (trait 0xfb1)
                if (C->Find(NvT::Id) && int32(C->GetFloat(NvT::Id)) == 0x65) { NvChar::RaceStillDown(*Ui.G, 0x69, P.X, C->GetFloat(NvT::Width), DownOpt); Ui.Refresh(); break; }
        return FReply::Handled();
    }
    // The Vit-o-Matic: a click goes to the machine (FVigorTester::Click, HandleButton case 5); keys to HandleKeyInput; the done key to UpdateAnimation (FCharScreens::Tick)
    TFunction<void(const FVector2D&)> MachineClick; bool bDoneKey = false;
    virtual FReply OnKeyChar(const FGeometry&, const FCharacterEvent& E) override
    {
        if (Ui.Code == NvCharCode::LoveTester && Ui.G) NvChar::LoveKey(*Ui.G, int32(E.GetCharacter()));   // '+' '=' '-' '_'
        return FReply::Handled();
    }
    virtual FReply OnMouseButtonDown(const FGeometry& Geo, const FPointerEvent& E) override
    {
        if (Ui.Code == NvCharCode::LoveTester)
        {
            if (E.GetEffectingButton() == EKeys::LeftMouseButton && MachineClick) MachineClick(Frac(Geo, E));
            return FReply::Handled().SetUserFocus(SharedThis(this));
        }
        if (E.GetEffectingButton() == EKeys::LeftMouseButton && bOnDevice && ButtonPick && Ui.G && Ui.Code == NvCharCode::RaceSex)
        {   // src: HandleRaceSexMenuInput 0x007fe6c0: on a down click the four device buttons are tried first; a hit selects its list and ends the click
            const int32 B = ButtonPick(Frac(Geo, E));
            if (B >= 0) { NvChar::RaceButton(*Ui.G, B); Ui.Refresh(); return FReply::Handled().SetUserFocus(SharedThis(this)); }
        }
        if (E.GetEffectingButton() == EKeys::LeftMouseButton)
        {
            const FVector2D P = ToMenu(Geo, E); FNvTile* T = Ui.Hit(P.X, P.Y);
            DownId = T && T->Find(NvT::Id) ? int32(T->GetFloat(NvT::Id)) : -1; DownTile = T; DownOpt = -1;
            if (Ui.Code == NvCharCode::RaceSex && Ui.G)
            {   // the row of a slider marker (0x69): its option in the active list (row data = list << 16 | option)
                const int32 Row = Ui.RowOf(T);
                if (Row != INDEX_NONE && Ui.RowData.IsValidIndex(Row) && int32(Ui.RowData[Row] >> 16) == NvChar::Screen(*Ui.G).Active) DownOpt = int32(Ui.RowData[Row] & 0xFFFF);
                NvChar::RaceDown(*Ui.G, DownId, P.X, DownOpt);   // src: RaceSexMenu_DoDownClick 0x007ae1b0
            }
            Ui.Click(T);
        }
        return FReply::Handled().SetUserFocus(SharedThis(this)).CaptureMouse(SharedThis(this));
    }
    virtual FReply OnMouseButtonUp(const FGeometry&, const FPointerEvent& E) override
    {
        if (E.GetEffectingButton() == EKeys::LeftMouseButton) DownId = -1;
        return FReply::Handled().ReleaseMouseCapture();
    }
    virtual FReply OnMouseWheel(const FGeometry&, const FPointerEvent& E) override
    {   // src: UpdateZoomAndScroll 0x007ae420: on the Reflectron a notch needs a tile under the mouse (InterfaceManager selected); tile 1 (field +0x7c) is the zoom tile
        if (Ui.Code == NvCharCode::RaceSex && Ui.G) { if (Ui.Over && E.GetWheelDelta() != 0.f) NvChar::RaceWheel(*Ui.G, E.GetWheelDelta() > 0.f, Ui.Over->GetFloat(NvT::Id, -1.f) == 1.f); }
        else Ui.Wheel(E.GetWheelDelta());
        return FReply::Handled();
    }
    virtual FReply OnKeyDown(const FGeometry&, const FKeyEvent& E) override
    {
        if (Ui.Code == NvCharCode::LoveTester && Ui.G)
        {   // InterfaceManager 0x80000001..4 = DIK left / right / up / down (they repeat while held: InterfaceManager_SetRepeatKey); the done key: DIK 30 (A), 16 (Q) when FRENCH
            const FKey K = E.GetKey();
            const uint32 Code = K == EKeys::Left ? 0x80000001u : K == EKeys::Right ? 0x80000002u : K == EKeys::Up ? 0x80000003u : K == EKeys::Down ? 0x80000004u : 0u;
            if (Code) NvChar::LoveKey(*Ui.G, int32(Code));
            static const bool bFrench = NvIniString(*Ui.G->Reader, TEXT("General"), TEXT("sLanguage"), TEXT("ENGLISH")).Equals(TEXT("FRENCH"), ESearchCase::IgnoreCase);   // src: g_kLanguageSetting 0x011c3cb4 vs exe string 0x0101fd00
            if (!E.IsRepeat() && K == (bFrench ? EKeys::Q : EKeys::A)) bDoneKey = true;
        }
        return FReply::Handled();
    }
};

// The player's body in the Reflectron. src: RaceSexMenuCamera::UpdateProgress (racesexmenu.cpp:4951): the body is put at lerp(start, end, zoom) from the camera,
// z times the actor's height (Actor GetActorHeight 0x008853a0: bound box height x scale). Start / end per kind (SetupRaceMenu): 1 (-4.7, 55, -0.84) -> (-11.4, 135, -0.8),
// 2 (-7.4, 80, -0.84) -> (-12.4, 135, -0.8), 3 (-5.2, 55, -0.84) -> (-12.4, 135, -0.77). Zoom = clamp(ini [Interface] fRSMStartingZoom, 0, 1), exe default 0.7 (float at 0x01018238).
//
// The game does not draw the body in the room. It moves it into its own scene with its own camera and lights and draws that into the screen picture, under the menu:
// port: 0x007fd6c0 UpdatePlayerFaceScene part: built: the scene node turned pi about z, the body at (0, -5, 0) in it, the camera at the origin looking along +y with z up,
//   half angle fDefaultFOV x fRenderedTerminalFOV, the lights of Meshes\Terminals\PlayerFaceLights01.NIF with radius = body bound radius x 3, RotatePlayer(0.5236).
//   Left out: the idle (animation group 0) and angle 0 on the player, the ambient light, the near plane (setting 0x01203144), Main_RenderMenuBackground, UpdateSlotSelection.
// port: 0x007b1b60 RaceSexMenuCamera::UpdateProgress part: the scene node at lerp(start, end, zoom), zoom = fProgress (moved by NvChar::RaceZoomTick); left out: UpdateShadowSceneNode.
// port: 0x007b1970 RaceSexMenu_RotatePlayer part: the angle is NvChar::RaceTurn's (drag: RaceStillDown); here it goes through MakeZRotation; left out: the weight / height scale matrix (the actor's own scale is kept).
// port: 0x007fe1f0 FORenderedMenuRaceSex_Draw part: that scene drawn by that camera into the screen picture, over the (0.125, 0.161, 0.141) clear. The game's picture is 1280 wide and
//   1280 x screen height / width high (BorrowRenderedTexture kind 0x30, blk_00b60000_o2.cpp:5932); left out: the offscreen pass itself (UE side below).
// match: Saved\real-game\reflectron-intro.png. The game's frustum is square (top = right), yet the real picture shows no stretch (head 230 px wide = 22.5 degrees across the screen),
//   so the picture's own shape is used for the height (U_ReflectronView). UE side: a scene capture that shows only the body; "own scene" = body and lights on lighting channel 1.

// UE side: one actor seen alone by its own camera, as a picture that is see-through around it. Two captures of that actor: its colour (final LDR) and its coverage
// (scene colour alpha = 1 - opacity), mixed in a UI material. Used for the device over the view (FReflectron) and the face in the screen picture (FFaceScene).
struct FNvOverlayCap
{
    TWeakObjectPtr<ASceneCapture2D> CapColor, CapMask; TStrongObjectPtr<UTextureRenderTarget2D> ColorRt, MaskRt; TStrongObjectPtr<UMaterialInstanceDynamic> MI; FSlateBrush Brush;
    void Drop() { for (TWeakObjectPtr<ASceneCapture2D>* Cap : { &CapColor, &CapMask }) { if (Cap->IsValid()) (*Cap)->Destroy(); Cap->Reset(); } }
    void Aim(const FVector& At, const FRotator& Rot, float FovDeg)
    {
        for (ASceneCapture2D* Cap : { CapColor.Get(), CapMask.Get() }) if (Cap) { Cap->SetActorLocationAndRotation(At, Rot); Cap->GetCaptureComponent2D()->FOVAngle = FovDeg; }
    }
    // Post: the world's fixed exposure / tone curve (ANvWorld's post component, LIGHT MATHS). A capture does not take the world's unbound post component,
    // so without it the capture ran its own auto exposure and brightened the device about 4x (play.log 2026-11-15: clear 0.125 -> 177 / 255).
    FSlateBrush* Update(UWorld& World, AActor* Only, int32 W, int32 H, bool bOwnLights = false, const UPostProcessComponent* Post = nullptr)
    {
        if (!ColorRt || ColorRt->SizeX != W || ColorRt->SizeY != H || ColorRt->RenderTargetFormat != RTF_RGBA16f)
        {
            // fix 2026-11-20 (UE side): the colour picture is a float target. RTF_RGBA8 is a LINEAR 8-bit target in UE (display gamma 1.0, read back: NV_FACERT bytes scaled with
            //   level^2.2), so a game value of 0.125 landed on byte 0.3: dark tones were cut to 0, blue first (hard red-brown patches, ScreenShot00058; 23% of the skin pixels had blue 0).
            ColorRt.Reset(NewObject<UTextureRenderTarget2D>()); ColorRt->RenderTargetFormat = RTF_RGBA16f; ColorRt->ClearColor = FLinearColor::Black; ColorRt->InitAutoFormat(W, H); ColorRt->UpdateResourceImmediate(true);
            MaskRt.Reset(NewObject<UTextureRenderTarget2D>()); MaskRt->RenderTargetFormat = RTF_RGBA16f; MaskRt->ClearColor = FLinearColor(0, 0, 0, 1); MaskRt->InitAutoFormat(W, H); MaskRt->UpdateResourceImmediate(true);
            MI.Reset();
        }
        auto MakeCap = [&](TWeakObjectPtr<ASceneCapture2D>& Cap, UTextureRenderTarget2D* Target, ESceneCaptureSource Source)
        {
            if (!Cap.IsValid())
            {
                FActorSpawnParameters Sp; Sp.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn; Sp.ObjectFlags |= RF_Transient;
                Cap = World.SpawnActor<ASceneCapture2D>(ASceneCapture2D::StaticClass(), FTransform::Identity, Sp);
            }
            if (USceneCaptureComponent2D* C = Cap.IsValid() ? Cap->GetCaptureComponent2D() : nullptr)
            {
                C->TextureTarget = Target; C->CaptureSource = Source; C->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList; C->bCaptureEveryFrame = true; C->ShowOnlyActors = { Only };                if (bOwnLights) { C->ShowFlags.SetSkyLighting(false); C->ShowFlags.SetGlobalIllumination(false); }   // the room's sky and bounce light are not in the game's own scene
                // Measured (play.log 2026-11-15, final / scene = 5.6 = 2^2.474): a capture's manual exposure scale is 2^bias, without the view's x 0.18 (LIGHT MATHS, NvWorldSky.cpp),
                // so the world's bias burnt the picture 5.6 times too bright. Bias 0 = scale 1 here.
                if (Post) { C->PostProcessSettings = Post->Settings; C->PostProcessSettings.AutoExposureBias = 0.f; C->PostProcessBlendWeight = 1.f; }
            }
        };
        MakeCap(CapColor, ColorRt.Get(), ESceneCaptureSource::SCS_FinalColorLDR); MakeCap(CapMask, MaskRt.Get(), ESceneCaptureSource::SCS_SceneColorHDR);
        TInlineComponentArray<UPrimitiveComponent*> Cs(Only); for (UPrimitiveComponent* C : Cs) C->SetVisibleInSceneCaptureOnly(true);   // not in the room: only its own camera sees it
        static TStrongObjectPtr<UMaterial> Parent; static int32 ParentVersion = 0;
        if (ParentVersion != 3) { ParentVersion = 3; Parent.Reset(); }   // a live code patch keeps this static: bump the number when the material below changes
        if (!MI || MI->Parent != Parent.Get())
        {
            if (!Parent)
            {
                UMaterial* M = NewObject<UMaterial>(GetTransientPackage(), NAME_None, RF_Transient); M->MaterialDomain = MD_UI; M->BlendMode = BLEND_Translucent;
                // The default texture is the render target itself and the sampler type comes from it: a type that does not match the
                // default texture fails the material compile and nothing draws (play.log 2026-11-15, "Sampler type is Linear Color").
                auto Tex = [&](const TCHAR* N, UTexture* T)
                {
                    auto* E = NewObject<UMaterialExpressionTextureSampleParameter2D>(M); E->Material = M; E->ParameterName = N; E->Texture = T; E->AutoSetSampleType();
                    M->GetExpressionCollection().AddExpression(E); return E;
                };
                auto* Col = Tex(TEXT("Color"), ColorRt.Get()); auto* Cov = Tex(TEXT("Mask"), MaskRt.Get());
                auto* Inv = NewObject<UMaterialExpressionOneMinus>(M); Inv->Material = M; Inv->Input.Connect(4, Cov); M->GetExpressionCollection().AddExpression(Inv);   // output 4 = alpha
                // The colour capture is sRGB-flagged: the sampler gives scene-linear, and Slate's output step shows linear^(1/2.2) = the game's value (LIGHT MATHS).
                // (An x^2.2 step here made the picture show linear as it is: dark parts too dark, colours too strong. Measured 2026-11-15.)
                M->GetEditorOnlyData()->EmissiveColor.Connect(0, Col); M->GetEditorOnlyData()->Opacity.Connect(0, Inv);
                M->PreEditChange(nullptr); M->PostEditChange(); Parent.Reset(M);
            }
            MI.Reset(UMaterialInstanceDynamic::Create(Parent.Get(), GetTransientPackage()));
            MI->SetTextureParameterValue(TEXT("Color"), ColorRt.Get()); MI->SetTextureParameterValue(TEXT("Mask"), MaskRt.Get());
            Brush = FSlateBrush(); Brush.SetResourceObject(MI.Get()); Brush.DrawAs = ESlateBrushDrawType::Image;
        }
        Brush.ImageSize = FVector2D(W, H);
        return &Brush;
    }
};

struct FFaceScene
{
FNvOverlayCap Cap; const UPostProcessComponent* Post = nullptr; TWeakObjectPtr<AActor> LightActor; TArray<UPointLightComponent*> Lamps; TArray<FNif::FLight> Lights; bool bRead = false; const FSlateBrush* Brush = nullptr;
void Drop() { Cap.Drop(); if (LightActor.IsValid()) LightActor->Destroy(); LightActor.Reset(); Lamps.Reset(); Brush = nullptr; }
// The skin's game-light switch and lamp constants on every material of the drawn body (only a FaceGen skin uses them: MakeParent multiplies GameLight by IsSkin).
static void SetFaceLight(AActor* A, bool bGame, const FLinearColor* Pos, const FLinearColor* Col, int32 N)
{
    TInlineComponentArray<UMeshComponent*> Cs(A);
    for (UMeshComponent* C : Cs)
        for (int32 S = 0; S < C->GetNumMaterials(); ++S)
            if (UMaterialInstanceDynamic* MI = Cast<UMaterialInstanceDynamic>(C->GetMaterial(S)))
            {
                MI->SetScalarParameterValue(TEXT("GameLight"), bGame ? 1.f : 0.f);
                // the face scene has no ambient and a black sun (0x00bdf790 layers, MakeParent): the world's values (NvActors TickFaceGameLight) must not stay on the materials
                if (Pos) { MI->SetVectorParameterValue(TEXT("Ambient"), FLinearColor(0, 0, 0, 1)); MI->SetVectorParameterValue(TEXT("SunCol"), FLinearColor(0, 0, 0, 1)); }
                for (int32 i = 0; i < 3 && Pos; ++i)
                {
                    MI->SetVectorParameterValue(*FString::Printf(TEXT("Lamp%dPos"), i), i < N ? Pos[i] : FLinearColor(0, 0, 0, 1));
                    MI->SetVectorParameterValue(*FString::Printf(TEXT("Lamp%dCol"), i), i < N ? Col[i] : FLinearColor(0, 0, 0, 1));   // no lamp: colour 0
                }
            }
}
void Place(UWorld* World, UNvGame& G, APlayerController* PC, bool bOpen)
{
    ANvActor* A = Cast<ANvActor>(G.Player().Actor.Get());
    auto Own = [](AActor* X, bool bOn) { TInlineComponentArray<UPrimitiveComponent*> Cs(X); for (UPrimitiveComponent* C : Cs) { C->SetVisibleInSceneCaptureOnly(bOn); C->SetLightingChannels(!bOn, bOn, false); } };
    if (!bOpen)
    {   // port: 0x007fdf40 FORenderedMenuRaceSex_OnMenuClose part: the body goes back to its own parent, translate, rotation, Bip01 translate and cull state
        // (here: ApplyRef puts the drawn actor back from the game state); left out: DAT_011ad884 = 1, removing the scene's lights from shadow scene node 1
        // (the face lights are dropped with the scene), ResetMenuState, UpdateSlotSelection(-1)
        if (A && A->bUiHeld) { A->bUiHeld = false; Own(A, false); A->ApplyRef(); }
        if (A) SetFaceLight(A, false, nullptr, nullptr, 0);   // back in the room: UE lights (the world's game light is a later port)
        if (A && !A->IsHidden()) A->SetActorHiddenInGame(true);                     // no first-person body is drawn
        Drop();
        return;
    }
    if (!A) { NvSpawnActorsFor(World, { NvPlayerRef }); A = Cast<ANvActor>(G.Player().Actor.Get()); }
    if (!A || !A->IsBuilt() || !PC || !PC->PlayerCameraManager || !G.Reader) return;
    const FNvCharScreen& Rs = NvChar::Screen(G).Code == NvCharCode::RaceSex ? NvChar::Screen(G) : NvChar::Screen(G).Waiting[0];
    const int32 Kind = Rs.RaceKind;
    const FVector Start = Kind == 2 ? FVector(-7.4, 80, -0.84) : Kind == 3 ? FVector(-5.2, 55, -0.84) : FVector(-4.7, 55, -0.84);
    const FVector End = Kind == 2 ? FVector(-12.4, 135, -0.8) : Kind == 3 ? FVector(-12.4, 135, -0.77) : FVector(-11.4, 135, -0.8);
    const float Zoom = Rs.ZoomCurrent;                                                      // fProgress (NvChar::RaceZoomTick)
    const FVector V = Start + (End - Start) * Zoom;
    static int64 HeightFor = -1; static float Height = 0;
    static float BoundR = 0;                                                                // the bound box's half diagonal, standing in for the 3D's world bound radius (U_ReflectronView)
    if (HeightFor != G.Player().Base) { FVector C, Half; float R = 0, Hc = 0; HeightFor = G.Player().Base; const bool bOk = NvActorBounds(*G.Reader, HeightFor, C, Half, R, Hc); Height = bOk ? float(Half.Z * 2.0) : 0.f; BoundR = bOk ? float(Half.Size()) : 0.f; }
    const FVector Cam = PC->PlayerCameraManager->GetCameraLocation();
    const FVector CamG(Cam.X / NvUnitCm, -Cam.Y / NvUnitCm, Cam.Z / NvUnitCm);             // NvToUE's inverse: game y = -UE y
    const double Heading = FMath::DegreesToRadians(PC->PlayerCameraManager->GetCameraRotation().Yaw) + UE_HALF_PI;   // game heading: forward (sin, cos)
    const FVector Fwd(FMath::Sin(Heading), FMath::Cos(Heading), 0), Right(FMath::Cos(Heading), -FMath::Sin(Heading), 0);
    // The face camera's frame: x right, y forward, z up, level, at the view's place and heading (the game's own scene has no place in the room).
    // The scene node: at V (z times the height), turned Turn. src: 0x007fd6c0 SetLocalRotation(pi about z) then RotatePlayer(0.5235987901687622, true) = z angle pi - offset;
    // src: NiMatrix3::MakeZRotation 0x004a0c90 is the standard matrix of minus the angle, so a scene point p is at V + Rz(-Turn) p and the body's heading is Turn.
    const double Turn = Rs.Turn, Ct = FMath::Cos(-Turn), St = FMath::Sin(-Turn);                       // NvChar::RaceTurn (starts at pi - 0.5236)
    const FVector Node(V.X, V.Y, Height * A->GetActorScale3D().Z * V.Z);
    auto ToGame = [&](const FVector& P) { const FVector S(Node.X + Ct * P.X - St * P.Y, Node.Y + St * P.X + Ct * P.Y, Node.Z + P.Z); return CamG + Right * S.X + Fwd * S.Y + FVector(0, 0, S.Z); };
    FTransform T = NvToUE(ToGame(FVector(0, -5, 0)), FVector(0, 0, Heading + Turn)); T.SetScale3D(A->GetActorScale3D());   // src: 0x007fd6c0 root->SetTranslate(0, -5, 0), rotation 0x011a9448 (identity)
    if (!bRead)
    {   // the game's own face lights (FNif::Lights): 3 point lights + 1 ambient in the scene node's space
        bRead = true; TArray<uint8> Bytes; FString E; FNif N;
        if (G.Reader->ReadAsset(TEXT("meshes/terminals/playerfacelights01.nif"), Bytes, E) && N.Parse(Bytes, E)) Lights = N.Lights;
        UE_LOG(LogTemp, Display, TEXT("NV_REFLECTRON face lights: %d read from PlayerFaceLights01.NIF %s"), Lights.Num(), *E);
    }
    if (!LightActor.IsValid())
    {
        FActorSpawnParameters Sp; Sp.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn; Sp.ObjectFlags |= RF_Transient;
        LightActor = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Sp); Lamps.Reset();
        if (LightActor.IsValid())
        {
            USceneComponent* Root = NewObject<USceneComponent>(LightActor.Get()); Root->SetMobility(EComponentMobility::Movable); LightActor->SetRootComponent(Root); Root->RegisterComponent();
            for (const FNif::FLight& L : Lights)
            {   // the world's own recipe for a game light (ANvWorld, LIGHT MATHS): colour x dimmer in game space, falloff 1 - (d/R)^2. src: 0x007fd6c0 radius = bound radius x 3
                if (!L.bPoint || !L.bOn) { Lamps.Add(nullptr); continue; }
                UPointLightComponent* S = NewObject<UPointLightComponent>(LightActor.Get()); S->SetIntensityUnits(ELightUnits::Unitless); S->SetMobility(EComponentMobility::Movable);
                S->SetAttenuationRadius(BoundR * A->GetActorScale3D().Z * 3.f * float(NvUnitCm)); S->SetUseInverseSquaredFalloff(false); S->SetLightFalloffExponent(NvGameGamma);
                S->SetLightColor(NvGameLinear(L.Diffuse.R, L.Diffuse.G, L.Diffuse.B)); S->SetIntensity(NvLightPerGame * FMath::Pow(L.Dimmer, NvGameGamma));
                S->SetLightingChannels(false, true, false); S->SetCastShadows(false);   // UE side: channel 1 = the face scene only; shadows not read (off, U_ReflectronView)
                S->SetupAttachment(Root); S->RegisterComponent(); Lamps.Add(S);
            }
        }
    }
    for (int32 I = 0; I < Lamps.Num() && I < Lights.Num(); ++I)
        if (Lamps[I]) { const FVector P = ToGame(FVector(Lights[I].At)); Lamps[I]->SetWorldLocation(FVector(P.X, -P.Y, P.Z) * NvUnitCm); }   // game -> UE: y mirrored (NvToUE)
    {   // the game's own face light (MakeParent "GameLight", NvWorldBuild.cpp): the 3 point lamps as the skin shader's constants. nv.LightMode 0 = game light (default), 1 = UE5 lights.
        // port: 0x00b70820 (index name UpdateWaterTint: the light constants, called by UpdateLightPass 0x00b78a90) part: PSLightColor = NiLight diffuse x dimmer x fForcedDarkness
        //   (1.0, BSShaderLightingProperty ctor 0x00b71720) x ShadowSceneLight fLODDimmer (taken as 1: the lamps are on from the start; their fade-in is not ported);
        //   position = the lamp, .w = radius (the lamps' radius above). The nif's NiAmbientLight is not a lamp (CreateSceneLight 0x00b5c940 takes point / directional only).
        const bool bGame = CVarNvLightMode.GetValueOnGameThread() == 0;
        int32 N = 0; FLinearColor Pos[3], Col[3];
        for (int32 I = 0; I < Lamps.Num() && I < Lights.Num() && N < 3; ++I)
            if (Lamps[I])
            {
                const float R = Lamps[I]->AttenuationRadius;
                Pos[N] = FLinearColor(Lamps[I]->GetComponentLocation().X, Lamps[I]->GetComponentLocation().Y, Lamps[I]->GetComponentLocation().Z, R);
                Col[N] = FLinearColor(Lights[I].Diffuse.R * Lights[I].Dimmer, Lights[I].Diffuse.G * Lights[I].Dimmer, Lights[I].Diffuse.B * Lights[I].Dimmer, R); ++N;
            }
        SetFaceLight(A, bGame, Pos, Col, N);
    }
    if (!A->bUiHeld) UE_LOG(LogTemp, Display, TEXT("NV_REFLECTRON face scene: body at %s (camera %s, heading %.1f deg, height %.1f units, zoom %.2f, turn %.1f deg, %d lights, radius %.1f units)"), *T.GetLocation().ToString(), *Cam.ToString(), FMath::RadiansToDegrees(Heading), Height, Zoom, FMath::RadiansToDegrees(Turn), Lamps.Num(), BoundR * 3.f);
    if (A->CurrentGroup != NvGIdle) A->StandIdle();   // src: 0x007fd6c0 Animation_PlayGroup(0) on the player before the scene is built
    A->bUiHeld = true; A->SetActorHiddenInGame(false); A->SetActorTransform(T); Own(A, true);
    // src: 0x007fd6c0: frustum right = tan(setting 0x01203150 (fDefaultFOV, read live: 75) x pi / 180 x fRenderedTerminalFOV), used by Cap.Aim below
    // port: 0x007fd6c0 part: left = bottom = -tan(angle), right = top = tan(angle) (forenderedmenu.cpp:1630-1633): a SQUARE frustum, drawn over the whole 1280 x 960 picture
    //   (FORenderedMenuRaceSex_Draw 0x007fe1f0), so the face shows 1.33x wider than tall. UE side: a square capture with that angle, stretched over the picture by SNvCharWidget::OnPaint.
    // match: Saved\real-game\reflectron-intro.png (2026-11-15): the real head is 0.50 of the oval's width and 0.55 of its height; ours with a 4:3 frustum was 0.36 and 0.57 (narrow, too far right).
    Brush = Cap.Update(*World, A, 1280, 1280, true, Post);
    // UE fix (our choice: centre the head in the frame, not a copy of the real picture): the face camera slides sideways / up, parallel to the picture,
    // so the head's centre lands on the oval's centre in the 1280 x 960 picture at every zoom, turn and sex. Head centre = Bip01 Head + 5.4 cm up (the middle of
    // headhuman.nif's points, 150.6..182.6 cm, over the bone at 161.2 cm). FaceAim = the oval's centre in picture pixels, measured on the game window 2026-11-15 (three shots: head middle 757, 492 vs oval middle 760, 497 window px).
    const float FaceAimX = 364.f, FaceAimY = 397.f;
    const double FaceT = FMath::Tan(FMath::DegreesToRadians(double(NvIniFloat(*G.Reader, TEXT("Display"), TEXT("fDefaultFOV"), 75.f) * NvIniFloat(*G.Reader, TEXT("RenderedTerminal"), TEXT("fRenderedTerminalFOV"), 0.15f))));
    FVector FaceCam = Cam;
    if (UPoseableMeshComponent* Ld = A->FindComponentByClass<UPoseableMeshComponent>())
    {
        const FVector Hq = (Ld->GetBoneLocationByName(TEXT("Bip01 Head"), EBoneSpaces::WorldSpace) + FVector(0, 0, 5.4) - Cam) / NvUnitCm, Hg(Hq.X, -Hq.Y, Hq.Z);   // game frame
        const double X = FVector::DotProduct(Hg, Right), Y = FVector::DotProduct(Hg, Fwd), Z = Hg.Z;
        if (Y > 1.0)
        {   // square frustum: picture x = 640 (1 + x / (y t)), y = 480 (1 - z / (y t)); move the camera so the head hits (FaceAimX, FaceAimY)
            const double Dx = X - (FaceAimX / 640.0 - 1.0) * Y * FaceT, Dz = Z - (1.0 - FaceAimY / 480.0) * Y * FaceT;
            const FVector MoveG = Right * Dx + FVector(0, 0, Dz);
            FaceCam = Cam + FVector(MoveG.X, -MoveG.Y, MoveG.Z) * NvUnitCm;
            static double LastLog = 0; if (FPlatformTime::Seconds() - LastLog > 5.0)
            {   // the model faces game +y = UE local -Y (meshes mirror y): its forward against the face camera's right; game 0x007fd6c0 + 0x007b1970: + = nose to the picture's right
                LastLog = FPlatformTime::Seconds();
                const FVector ModelFwd = A->GetActorRotation().RotateVector(FVector(0, -1, 0)), CamRight = FRotator(0, PC->PlayerCameraManager->GetCameraRotation().Yaw, 0).RotateVector(FVector(0, 1, 0));
                UE_LOG(LogTemp, Display, TEXT("NV_FACEAIM head at x %.2f y %.2f z %.2f units from the view; camera moved %.2f right %.2f up; model forward . camera right = %.2f"), X, Y, Z, Dx, Dz, FVector::DotProduct(ModelFwd, CamRight));
            }
        }
    }
    Cap.Aim(FaceCam, FRotator(0, PC->PlayerCameraManager->GetCameraRotation().Yaw, 0), 2.f * NvIniFloat(*G.Reader, TEXT("Display"), TEXT("fDefaultFOV"), 75.f) * NvIniFloat(*G.Reader, TEXT("RenderedTerminal"), TEXT("fRenderedTerminalFOV"), 0.15f));
}
};

// The Reflectron device (kind 1). src: InitRaceMenu::SetupRaceMenu 0x007acb60 (racesexmenu.cpp:3489) picks Terminals\NV_reflectron_UI.NIF (exe string 0x01075a4c).
// src: xRenderedMenu::Init 0x007fc970 (forenderedmenuracesex.cpp:959-1070): scale ini [RenderedTerminal] fRaceSexMenuScale, rotate Rz(1.57) * Ry(1.57),
// translate (fRaceSexMenuZoom, fRaceSexMenuVPos, fRaceSexMenuHPos) in the menu camera's frame. src: FORenderedMenu::Render_007fba00 (forenderedmenu.cpp:1849):
// the menu tiles are drawn into a 1280 x 960 texture; FORenderedMenuRaceSex_Draw 0x007fe1f0 clears it with (0.125, 0.161, 0.141). Rest: U_ReflectronDevice.
struct FReflectron
{
    TWeakObjectPtr<AStaticMeshActor> Device; UStaticMesh* Mesh = nullptr; bool bTried = false, bScreen = false;
    TStrongObjectPtr<UTextureRenderTarget2D> Rt; TSharedPtr<FWidgetRenderer> Renderer;
    TArray<FNif::FLight> Lights; TArray<UPointLightComponent*> Lamps; float BoundR = 0;   // the model's own lights; BoundR: game units, unscaled
    void Drop()
    {
        if (Device.IsValid()) Device->Destroy(); Device.Reset(); Lamps.Reset(); GlowParts.Reset();
        Cap.Drop();
    }
    bool Build(UWorld& World, UNvGame& G)
    {   // true = the menu now shows on the device's Screen
        if (Device.IsValid()) return bScreen;
        if (!Mesh && !bTried)
        {
            bTried = true;
            TSharedPtr<FNvModel> M = NvGetModel(*G.Reader, TEXT("meshes/terminals/nv_reflectron_ui.nif"), false);
            if (!M->bOk || !M->Draw) { UE_LOG(LogTemp, Warning, TEXT("NV_REFLECTRON no device model (%s)"), *M->Error); return false; }
            // the clear is a game colour: UE linear = game value ^ 2.2 (NvGameLinear, LIGHT MATHS); as plain linear it showed 0.39 instead of 0.125
            if (!Rt) { Rt.Reset(NewObject<UTextureRenderTarget2D>()); Rt->ClearColor = NvGameLinear(0.125f, 0.161f, 0.141f); Rt->InitAutoFormat(1280, 960); Rt->UpdateResourceImmediate(true); }   // src: 0x007fe1f0 clear (0.125, 0.161, 0.141)
            Mesh = NewObject<UStaticMesh>(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), TEXT("NvReflectron")), RF_Transient); Mesh->AddToRoot();
            int32 Screens = 0;
            for (int32 I = 0; I < M->Sections.Num(); ++I)
            {   // the same looks as the world's (NvWorldPlants Look): the game's textures on the shared parents
                const FNvSection& S = M->Sections[I];
                UMaterialInterface* Parent = NvMaterialParent(S.bMasked ? ENvLook::Masked : (S.bBlend ? ENvLook::Blend : ENvLook::Opaque), S.bTwoSided);
                UMaterialInstanceDynamic* MI = Parent ? UMaterialInstanceDynamic::Create(Parent, Mesh) : nullptr;
                const bool bScr = S.Diffuse.EndsWith(TEXT("pipboy3000\\screen.dds")) || S.Diffuse.EndsWith(TEXT("pipboy3000/screen.dds"));
                if (MI)
                {
                    if (bScr) { MI->SetTextureParameterValue(TEXT("Diffuse"), Rt.Get()); ++Screens; }
                    else if (UTexture2D* T = S.Diffuse.IsEmpty() ? nullptr : NvLoadTexture(*G.Reader, S.Diffuse)) MI->SetTextureParameterValue(TEXT("Diffuse"), T);
                    if (UTexture2D* T = S.Normal.IsEmpty() ? nullptr : NvLoadTexture(*G.Reader, S.Normal)) { MI->SetTextureParameterValue(TEXT("Normal"), T); MI->SetScalarParameterValue(TEXT("HasNormal"), 1.f); }
                    if (S.bMasked) MI->SetScalarParameterValue(TEXT("Threshold"), S.Cutoff);
                }
                const FName N(*FString::Printf(TEXT("S%d"), I)); Mesh->GetStaticMaterials().Add(FStaticMaterial(MI, N, N));
            }
            UStaticMesh::FBuildMeshDescriptionsParams P; P.bFastBuild = true; P.bBuildSimpleCollision = false; P.bMarkPackageDirty = false;
            TArray<const FMeshDescription*> Descs; Descs.Add(M->Draw.Get());
            if (!Mesh->BuildFromMeshDescriptions(Descs, P)) { Mesh->RemoveFromRoot(); Mesh = nullptr; UE_LOG(LogTemp, Warning, TEXT("NV_REFLECTRON device mesh build failed")); return false; }
            if (!Screens && BuildScreen(G)) Screens = 1;
            bScreen = Screens > 0; BoundR = float(M->Bounds.GetExtent().Size() / NvUnitCm);   // the bound box's half diagonal, standing in for the world bound radius (U_ReflectronDevice)
            UE_LOG(LogTemp, Display, TEXT("NV_REFLECTRON device %d shapes, %d screen, bounds %s"), M->Sections.Num(), Screens, *M->Bounds.ToString());
        }
        if (!Mesh) return false;
        FActorSpawnParameters Sp; Sp.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn; Sp.ObjectFlags |= RF_Transient;
        Device = World.SpawnActor<AStaticMeshActor>(AStaticMeshActor::StaticClass(), FTransform::Identity, Sp);
        if (!Device.IsValid()) return false;
        UStaticMeshComponent* C = Device->GetStaticMeshComponent(); C->SetMobility(EComponentMobility::Movable); C->SetCollisionEnabled(ECollisionEnabled::NoCollision); C->SetStaticMesh(Mesh); C->SetCastShadow(false);   // UE side: collision off before the mesh, so no physics cook of a mesh with no CPU data
        if (ScreenMesh)
        {   // the Screen part rides on the device (same model space)
            UStaticMeshComponent* SC = NewObject<UStaticMeshComponent>(Device.Get());
            SC->SetMobility(EComponentMobility::Movable); SC->SetupAttachment(C); SC->SetStaticMesh(ScreenMesh); SC->SetCollisionEnabled(ECollisionEnabled::NoCollision); SC->SetCastShadow(false);
            SC->RegisterComponent();
        }
        GlowParts.Reset();
        for (UStaticMesh* GM : GlowMesh)
        {   // the button glows ride on the device too; ShowSlot shows the active one
            UStaticMeshComponent* GC = GM ? NewObject<UStaticMeshComponent>(Device.Get()) : nullptr;
            if (GC) { GC->SetMobility(EComponentMobility::Movable); GC->SetupAttachment(C); GC->SetStaticMesh(GM); GC->SetCollisionEnabled(ECollisionEnabled::NoCollision); GC->SetCastShadow(false); GC->RegisterComponent(); }
            GlowParts.Add(GC);
        }
        // port: 0x007fc970 xRenderedMenu::Init part (the lights, forenderedmenuracesex.cpp:1051-1065): UpdateChildLights(device, world bound radius x 3) on shadow scene
        //   node 1 (the menu's own scene, not the room). NV_reflectron_UI.NIF has 3 lights of its own (CharGen check), so the count is not 0 and the game
        //   makes neither the fill light at (0, -50, 0) nor the Omni01 screen lamp (InitTerminalLight 0x007fe560): those are for a model with no light.
        // port: 0x00b5ca70 UpdateChildLights full: every NiLight under the model joins the scene; a point light's radius (specular r) = the radius passed in.
        //   Not followed: CreateChildLight (0x00b5ca70's callee, the scene's light list). Radius: Place (needs the scale).
        // UE side: lighting channel 2 = the device's scene only; the world's recipe for a game light (as FFaceScene).
        Lamps.Reset();
        for (const FNif::FLight& L : Lights)
        {
            if (!L.bPoint || !L.bOn) continue;
            UPointLightComponent* S = NewObject<UPointLightComponent>(Device.Get()); S->SetIntensityUnits(ELightUnits::Unitless); S->SetMobility(EComponentMobility::Movable);
            S->SetUseInverseSquaredFalloff(false); S->SetLightFalloffExponent(NvGameGamma);
            S->SetLightColor(NvGameLinear(L.Diffuse.R, L.Diffuse.G, L.Diffuse.B)); S->SetIntensity(NvLightPerGame * FMath::Pow(L.Dimmer, NvGameGamma));
            S->SetLightingChannels(false, false, true); S->SetCastShadows(false);
            S->SetupAttachment(C); S->SetRelativeLocation(FVector(L.At.X, -L.At.Y, L.At.Z) * NvUnitCm); S->RegisterComponent(); Lamps.Add(S);   // game -> UE: y mirrored (as the Screen shape)
        }
        { TInlineComponentArray<UPrimitiveComponent*> Cs(Device.Get()); for (UPrimitiveComponent* P : Cs) P->SetLightingChannels(false, false, true); }
        UE_LOG(LogTemp, Display, TEXT("NV_REFLECTRON device lights: %d of the model's %d, bound radius %.1f units"), Lamps.Num(), Lights.Num(), BoundR);
        return bScreen;
    }
    // The shapes the mouse is tested against (FORenderedMenu::Pick 0x007fb790, HandleRaceSexMenuInput 0x007fe6c0): UE model space (cm, y mirrored, as the drawn mesh).
    struct FPickShape { TArray<FVector3f> Pos; TArray<FVector2f> UV; TArray<uint32> Index; };
    FPickShape ScreenShape, Buttons[4];
    UStaticMesh* GlowMesh[4] = {}; TArray<UStaticMeshComponent*> GlowParts;   // SexGlow / RaceGlow / FaceGlow / BodyGlow (xRenderedMenu::Init 0x007fc970, forenderedmenuracesex.cpp:992-995)
    static FPickShape PickOf(const FNifShape& S)
    {
        FPickShape P; P.Index = S.Index; P.UV = S.UV; const float CM = float(NvUnitCm);
        for (const FVector3f& V : S.Pos) P.Pos.Add(FVector3f(V.X * CM, -V.Y * CM, V.Z * CM));   // game -> UE: y mirrored (as EmitShape)
        return P;
    }
    // UE side: an unlit two-sided mesh that shows one texture (the screen's menu picture, a button glow); translucent when the shape's alpha property blends.
    static UStaticMesh* UnlitMesh(const FNifShape& S, UTexture* Tex, const TCHAR* Name)
    {
        // NiAlphaProperty (nif.xml AlphaFlags): bit 0 = blending on; bits 5-8 = the destination factor (0 = ONE: added on top, as the glows' 0x100D)
        const bool bBlend = S.bAlpha && (S.AlphaFlags & 1), bAdd = bBlend && ((S.AlphaFlags >> 5) & 0xF) == 0;
        FMeshDescription MD; FStaticMeshAttributes A(MD); A.Register();
        auto VP = A.GetVertexPositions(); auto UV = A.GetVertexInstanceUVs(); auto Nrm = A.GetVertexInstanceNormals(); auto Slot = A.GetPolygonGroupMaterialSlotNames();
        const FPolygonGroupID Grp = MD.CreatePolygonGroup(); Slot[Grp] = Name;
        const FPickShape P = PickOf(S);
        TArray<FVertexID> V; for (const FVector3f& X : P.Pos) { const FVertexID Id = MD.CreateVertex(); VP[Id] = X; V.Add(Id); }
        for (int32 T = 0; T + 2 < S.Index.Num(); T += 3)
        {
            TArray<FVertexInstanceID> In;
            for (int32 K : { 0, 2, 1 })                                                  // mirrored: winding flipped (the material is two-sided anyway)
            {
                const uint32 I = S.Index[T + K]; if (I >= uint32(V.Num())) { In.Reset(); break; }
                const FVertexInstanceID VI = MD.CreateVertexInstance(V[I]); UV[VI] = S.UV.IsValidIndex(I) ? S.UV[I] : FVector2f::ZeroVector; Nrm[VI] = FVector3f::ZeroVector; In.Add(VI);
            }
            if (In.Num() == 3) MD.CreatePolygon(Grp, In);
        }
        static TStrongObjectPtr<UMaterial> Parents[3];
        TStrongObjectPtr<UMaterial>& Parent = Parents[bAdd ? 2 : bBlend ? 1 : 0];
        if (!Parent)
        {
            UMaterial* M = NewObject<UMaterial>(GetTransientPackage(), NAME_None, RF_Transient); M->SetShadingModel(MSM_Unlit); M->TwoSided = true;
            if (bBlend) M->BlendMode = bAdd ? BLEND_Additive : BLEND_Translucent;
            auto* T = NewObject<UMaterialExpressionTextureSampleParameter2D>(M); T->Material = M; T->ParameterName = TEXT("Tex"); T->SamplerType = SAMPLERTYPE_Color;
            T->Texture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture"));
            M->GetExpressionCollection().AddExpression(T);
            if (bAdd)
            {   // source factor SRC_ALPHA (bits 1-4 = 6), destination ONE: colour x alpha added on top
                auto* Mul = NewObject<UMaterialExpressionMultiply>(M); Mul->Material = M; Mul->A.Connect(0, T); Mul->B.Connect(4, T);   // output 4 = alpha
                M->GetExpressionCollection().AddExpression(Mul); M->GetEditorOnlyData()->EmissiveColor.Connect(0, Mul);
            }
            else M->GetEditorOnlyData()->EmissiveColor.Connect(0, T);
            if (bBlend && !bAdd) M->GetEditorOnlyData()->Opacity.Connect(4, T);   // output 4 = alpha
            M->PreEditChange(nullptr); M->PostEditChange(); Parent.Reset(M);
        }
        UMaterialInstanceDynamic* MI = UMaterialInstanceDynamic::Create(Parent.Get(), GetTransientPackage()); if (Tex) MI->SetTextureParameterValue(TEXT("Tex"), Tex);
        UStaticMesh* Mesh = NewObject<UStaticMesh>(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), Name), RF_Transient); Mesh->AddToRoot();
        Mesh->GetStaticMaterials().Add(FStaticMaterial(MI, Name, Name));
        UStaticMesh::FBuildMeshDescriptionsParams BP; BP.bFastBuild = true; BP.bBuildSimpleCollision = false; BP.bMarkPackageDirty = false;
        TArray<const FMeshDescription*> Descs; Descs.Add(&MD);
        if (!Mesh->BuildFromMeshDescriptions(Descs, BP)) { Mesh->RemoveFromRoot(); return nullptr; }
        return Mesh;
    }
    // The Screen shape and the button glows: BSShaderNoLightingProperty, which NvGetModel leaves out (NvWorldBuild FillModel), so they are built here from the nif's own points and UVs.
    UStaticMesh* ScreenMesh = nullptr;
    bool BuildScreen(UNvGame& G)
    {
        TArray<uint8> Bytes; FString E; FNif N;
        if (!G.Reader->ReadAsset(TEXT("meshes/terminals/nv_reflectron_ui.nif"), Bytes, E) || !N.Parse(Bytes, E)) return false;
        Lights = N.Lights;
        for (const FNifShape& X : N.Shapes)   // which shapes the model has, and which of them NvGetModel draws (the glows' look is read from here)
            UE_LOG(LogTemp, Display, TEXT("NV_REFLECTRON shape '%s' shader %s type %d alpha %d flags %04X texture %s"), *X.Name, *X.Shader, X.FoShaderType, X.bAlpha ? 1 : 0, X.AlphaFlags, X.Textures.Num() ? *X.Textures[0] : TEXT("-"));
        // src: forenderedmenuracesex.cpp:922-929 s_szSexBtn "SexBtn:0" ... s_szBodyGlow "BodyGlow:0" (GetObjectByName)
        static const TCHAR* BtnNames[4] = { TEXT("SexBtn:0"), TEXT("RaceBtn:0"), TEXT("FaceBtn:0"), TEXT("BodyBtn:0") };
        static const TCHAR* GlowNames[4] = { TEXT("SexGlow:0"), TEXT("RaceGlow:0"), TEXT("FaceGlow:0"), TEXT("BodyGlow:0") };
        for (int32 J = 0; J < 4; ++J)
        {
            const FString Btn = BtnNames[J], Glow = GlowNames[J];
            auto Named = [&](const FString& Want) { return N.Shapes.FindByPredicate([&](const FNifShape& X) { return X.Name == Want || X.Name + TEXT(":0") == Want || X.Up.Contains(Want) || X.Up.Contains(Want.LeftChop(2)); }); };
            if (const FNifShape* B = Named(Btn)) Buttons[J] = PickOf(*B);
            if (const FNifShape* L = Named(Glow))
                GlowMesh[J] = UnlitMesh(*L, L->Textures.Num() && !L->Textures[0].IsEmpty() ? NvLoadTexture(*G.Reader, L->Textures[0]) : nullptr, *FString::Printf(TEXT("NvReflectronGlow%d"), J));
        }
        const FNifShape* S = N.Shapes.FindByPredicate([](const FNifShape& X) { return X.Name.StartsWith(TEXT("Screen")); });   // src: forenderedmenuracesex.cpp:921 s_szScreen "Screen"
        if (!S || S->Index.IsEmpty() || S->UV.Num() != S->Pos.Num()) { UE_LOG(LogTemp, Warning, TEXT("NV_REFLECTRON no Screen shape")); return false; }
        ScreenShape = PickOf(*S);
        ScreenMesh = UnlitMesh(*S, Rt.Get(), TEXT("NvReflectronScreen"));
        if (!ScreenMesh) return false;
        UE_LOG(LogTemp, Display, TEXT("NV_REFLECTRON screen shape '%s' %d points; buttons %d %d %d %d, glows %d %d %d %d"), *S->Name, S->Pos.Num(),
            Buttons[0].Index.Num(), Buttons[1].Index.Num(), Buttons[2].Index.Num(), Buttons[3].Index.Num(), GlowMesh[0] != nullptr, GlowMesh[1] != nullptr, GlowMesh[2] != nullptr, GlowMesh[3] != nullptr);
        return true;
    }
    // Ray of the menu camera through the mouse (MapScreenToRay): the device capture is that camera, its picture fills the view.
    bool Ray(const FVector2D& F, FVector& O, FVector& D) const
    {
        ASceneCapture2D* Cam = Cap.CapColor.Get(); if (!Cam || !Cap.ColorRt) return false;
        const USceneCaptureComponent2D* C = Cam->GetCaptureComponent2D();
        const double T = FMath::Tan(FMath::DegreesToRadians(double(C->FOVAngle)) * 0.5), Aspect = double(Cap.ColorRt->SizeY) / FMath::Max(1, Cap.ColorRt->SizeX);
        O = C->GetComponentLocation();
        D = C->GetComponentTransform().TransformVectorNoScale(FVector(1.0, (F.X * 2.0 - 1.0) * T, (1.0 - F.Y * 2.0) * T * Aspect)).GetSafeNormal();   // UE camera: x forward, y right, z up
        return true;
    }
    // The nearest triangle of a shape the ray meets (NiPick on one target); Uv: the hit's texture point.
    static bool RayHit(const FPickShape& S, const FTransform& Xf, const FVector& O, const FVector& D, double& Best, FVector2f* Uv)
    {
        bool bHit = false;
        for (int32 T = 0; T + 2 < S.Index.Num(); T += 3)
        {
            const uint32 I0 = S.Index[T], I1 = S.Index[T + 1], I2 = S.Index[T + 2];
            if (!S.Pos.IsValidIndex(I0) || !S.Pos.IsValidIndex(I1) || !S.Pos.IsValidIndex(I2)) continue;
            const FVector A = Xf.TransformPosition(FVector(S.Pos[I0])), B = Xf.TransformPosition(FVector(S.Pos[I1])), C = Xf.TransformPosition(FVector(S.Pos[I2]));
            FVector P, Nrm; if (!FMath::SegmentTriangleIntersection(O, O + D * 1.0e6, A, B, C, P, Nrm)) continue;
            const double Dist = FVector::Dist(O, P); if (Dist >= Best) continue;
            Best = Dist; bHit = true;
            if (Uv && S.UV.IsValidIndex(I0) && S.UV.IsValidIndex(I1) && S.UV.IsValidIndex(I2))
            {
                const FVector W = FMath::ComputeBaryCentric2D(P, A, B, C);
                *Uv = S.UV[I0] * float(W.X) + S.UV[I1] * float(W.Y) + S.UV[I2] * float(W.Z);
            }
        }
        return bHit;
    }
    // port: 0x007fb790 FORenderedMenu::Pick full: the ray from the menu camera through the mouse, picked against the Screen geometry only; its texture
    //   point, with menu 0x40c (RaceSexMenu) visible, is cropped (u x 0.63 + 0.37, v x 0.65 + 0.34); x = u x height x 1.333333, y = v x height.
    //   The menu's frame here is the rendered picture's (1280 x 960, height 960: SNvHudWidget bRendered). A miss = false (no point).
    bool Pick(const FVector2D& F, FVector2D& Out) const
    {
        FVector O, D; if (!Device.IsValid() || !Ray(F, O, D)) return false;
        double Best = TNumericLimits<double>::Max(); FVector2f Uv;
        if (!RayHit(ScreenShape, Device->GetStaticMeshComponent()->GetComponentTransform(), O, D, Best, &Uv)) return false;
        const float H = 960.f;
        Out = FVector2D((Uv.X * 0.63f + 0.37f) * H * 1.333333f, (Uv.Y * 0.65f + 0.34f) * H);   // src: forenderedmenu.cpp:2204-2212
        return true;
    }
    // port: 0x007fe6c0 FORenderedMenuRaceSex::HandleRaceSexMenuInput part (the pick): on a down click, only when all four buttons and glows were found,
    //   each button is picked in turn; the first hit is the list (NvChar::RaceButton). -1 = none (then the screen pick runs).
    int32 ButtonAt(const FVector2D& F) const
    {
        for (int32 J = 0; J < 4; ++J) if (Buttons[J].Index.IsEmpty() || !GlowMesh[J]) return -1;
        FVector O, D; if (!Device.IsValid() || !Ray(F, O, D)) return -1;
        const FTransform Xf = Device->GetStaticMeshComponent()->GetComponentTransform();
        for (int32 J = 0; J < 4; ++J) { double Best = TNumericLimits<double>::Max(); if (RayHit(Buttons[J], Xf, O, D, Best, nullptr)) return J; }
        return -1;
    }
    // UpdateSlotSelection 0x007fe950: glow i shows when i is the selected slot (Apply(i != selected) culls the others)
    void ShowSlot(int32 Slot) { for (int32 J = 0; J < GlowParts.Num(); ++J) if (GlowParts[J]) GlowParts[J]->SetVisibility(J == Slot); }
    void Place(UNvGame& G, APlayerController& PC)
    {
        if (!Device.IsValid() || !PC.PlayerCameraManager) return;
        const float Scale = NvIniFloat(*G.Reader, TEXT("RenderedTerminal"), TEXT("fRaceSexMenuScale"), 0.5f);
        // src: xRenderedMenu::Init 0x007fc970: the menu's field +0x16C (getter 0x009b6600) 0 / 1 -> translate (80, 0, fRaceSexMenuHPos), else (fRaceSexMenuZoom, fRaceSexMenuVPos, HPos).
        // Which branch the Reflectron takes is measured, not read: Saved\real-game\reflectron-intro.png (1680 px client) shows the device 78.6 % of the width; 80 gives 78.9 %, 70 gives 90.2 %.
        // The x 0.75 (no widescreen and 0x011f9426 off) is not applied: widescreen (Renderer_GetWidescreen 0x00707b50) on a 16:9 / 21:9 window.
        const FVector T(80.0, 0.0, NvIniFloat(*G.Reader, TEXT("RenderedTerminal"), TEXT("fRaceSexMenuHPos"), 0.f));   // camera frame (x forward, y up, z right), game units
        // the camera frame in game space: level, at the view's heading (as PlaceBody)
        const FVector Cam = PC.PlayerCameraManager->GetCameraLocation();
        const FVector CamG(Cam.X / NvUnitCm, -Cam.Y / NvUnitCm, Cam.Z / NvUnitCm);
        const double H = FMath::DegreesToRadians(PC.PlayerCameraManager->GetCameraRotation().Yaw) + UE_HALF_PI;
        const FVector Fwd(FMath::Sin(H), FMath::Cos(H), 0), Up(0, 0, 1), Right(FMath::Cos(H), -FMath::Sin(H), 0);
        // src: NiMatrix3::MakeZRotation 0x004a0c90 = [[c, s, 0], [-s, c, 0], [0, 0, 1]], MakeYRotation 0x0043f850 = [[c, 0, -s], [0, 1, 0], [s, 0, c]] (row x column vector):
        // the standard matrices of -angle, so 1.57 is applied as -1.57 below (model y -> forward, z -> up, x -> right).
        const double A = -1.57, Ca = FMath::Cos(A), Sa = FMath::Sin(A);
        auto ToGame = [&](const FVector& V)
        {   // Rz(1.57) * Ry(1.57), then the camera frame into game space
            const FVector Y(Ca * V.X + Sa * V.Z, V.Y, -Sa * V.X + Ca * V.Z);
            const FVector R(Ca * Y.X - Sa * Y.Y, Sa * Y.X + Ca * Y.Y, Y.Z);
            return Fwd * R.X + Up * R.Y + Right * R.Z;
        };
        auto Flip = [](const FVector& V) { return FVector(V.X, -V.Y, V.Z); };           // game <-> UE axes (NvToUE: y flipped)
        const FVector Pos = CamG + Fwd * T.X + Up * T.Y + Right * T.Z;
        const FMatrix M(Flip(ToGame(Flip(FVector::XAxisVector))), Flip(ToGame(Flip(FVector::YAxisVector))), Flip(ToGame(Flip(FVector::ZAxisVector))), FVector::ZeroVector);
        Device->SetActorLocationAndRotation(Flip(Pos) * NvUnitCm, M.Rotator()); Device->SetActorScale3D(FVector(Scale));
        for (UPointLightComponent* L : Lamps) L->SetAttenuationRadius(BoundR * Scale * 3.f * float(NvUnitCm));   // src: 0x007fc970 world bound radius x 3 (forenderedmenuracesex.cpp:1051)
        // The menu's own camera (xRenderedMenu::Init): rotation 0x011a9448 = identity (read live from the real game), so it looks along the frame's x from the frame's origin.
        // Frustum right = tan(fDefaultFOV:Display x pi / 180 x fRenderedTerminalFOV) x 0.75 (fDefaultFOV read live: 75), top = right x height / width (0x011f9426 taken as off).
        const double HalfTan = FMath::Tan(FMath::DegreesToRadians(NvIniFloat(*G.Reader, TEXT("Display"), TEXT("fDefaultFOV"), 75.f)) * NvIniFloat(*G.Reader, TEXT("RenderedTerminal"), TEXT("fRenderedTerminalFOV"), 0.15f)) * 0.75;
        const FRotator View(0, PC.PlayerCameraManager->GetCameraRotation().Yaw, 0);
        Cap.Aim(Cam, View, float(FMath::RadiansToDegrees(2.0 * FMath::Atan(HalfTan))));
    }
    // The device drawn by its own camera over the view (FORenderedMenuRaceSex_Draw 0x007fe1f0 renders it offscreen; the frame shows through where nothing is drawn).
    // UE side: the shared capture pair (FNvOverlayCap), sized to the view.
    // port: 0x007fe9c0 FORenderedMenuRaceSex_DoEffect full: its 'active' is always false, so the screen-effect globals get their off values
    //   (scanline 0, -1, blur 1, tint (1, 1, 1, 1)) and image-space effect 30 copies the picture unchanged: no distortion on the Reflectron.
    FNvOverlayCap Cap; const UPostProcessComponent* Post = nullptr;   // the world's post component (set each tick)
    FSlateBrush* ViewBrush(UWorld& World)
    {
        if (!Device.IsValid()) return nullptr;
        FVector2D Size; World.GetGameViewport()->GetViewportSize(Size);
        return Cap.Update(World, Device.Get(), FMath::Max(64, int32(Size.X)), FMath::Max(64, int32(Size.Y)), true, Post);   // its own scene: no sky or bounce light from the room
    }
    void Draw(SNvCharWidget& W, float Dt)
    {
        if (!Renderer) Renderer = TSharedPtr<FWidgetRenderer>(new FWidgetRenderer(true), [](FWidgetRenderer* R) { BeginCleanup(R); });
        // port: 0x007fb790 FORenderedMenu::Pick part (forenderedmenu.cpp:2202-2208, menu 0x40c = RaceSexMenu): a point (u, v) of the Screen shape is the menu point
        //   ((u x 0.63 + 0.37) x 1280, (v x 0.65 + 0.34) x 960). Used the other way round: the picture (face + tiles) is drawn so the shape shows that part.
        //   The pick itself: FReflectron::Pick. Not found: the game's draw-side step for this crop (the four numbers are in Pick only).
        // match: Saved\real-game\reflectron-intro.png (the panel fills the CRT glass; drawn 1:1 it filled the glass's lower right part only)
        W.SetRenderTransform(FSlateRenderTransform(FScale2f(1.f / 0.63f, 1.f / 0.65f), FVector2f(-0.37f / 0.63f * 1280.f, -0.34f / 0.65f * 960.f)));
        W.bOffscreen = W.Ui.Menu.bRendered = true; Renderer->DrawWidget(Rt.Get(), W.AsShared(), FVector2D(1280, 960), Dt); W.bOffscreen = W.Ui.Menu.bRendered = false;   // bRendered: the game's 0..1280 x 0..960 frame (SNvHudWidget::OnPaint)
        W.SetRenderTransform(TOptional<FSlateRenderTransform>());
    }
};

// ================================================================================================================================
// The Vit-o-Matic machine: the UE side of LoveTesterMenu (the rules: NvChar::Love*)
// ================================================================================================================================
// port: 0x007928e0 LoveTesterMenu::Init part (UE side): both models with scale 1, the turn MakeX(pi/2) * MakeZ(pi) * MakeX(0.125663713) and the place
//   (0, -85, -85) ((0, -85, -75) when the real screen width <= 640), the front model's "Forward" sequence from time 0, its own lights or else one light,
//   both models in the menu's own scene; the controls by node name (the table below, in Init's order); VigorTester_InitTextures; RefreshPage; step to page 1 (rules).
//   Not followed: FUN_004b7660 UpdateObjectVisibility on each model, the controller update loop after StartAnimations (NiTimeController v094).
// port: 0x007945f0 (the camera, GetNode in 0x007915f0) full: at (0, 0, 1) looking at (0, 0, 0) with up (0, 1, 0); half angle j = fDefaultFOV x pi / 180 x 0.65,
//   right = tan j x 0.75, top = tan j x (height / width) x 0.75 (0x011f9426 = the Xbox frame override, off); the near plane setting 0x01203144 only sets the far / near ratio.
// port: 0x007948d0 LoveTesterMenu_Draw3DElements part: the scene drawn over the view with a cleared depth (UE side: FNvOverlayCap); UpdateCameraFrustum 0x00709d50 acts only with
//   bEyeFinity. Left out: the culling projector (RaceSexMenu_GetProjectorFile) and the cull modes of the draw.
namespace NvLove
{
enum EList : uint8 { Controls, Digits, Totals, Misc, Values, Adjust };   // Init's lists: list1a4 (always), arr74 (glows), list1b4 (always), groups[0] (page 0), groups[8] (page 8: labels / buttons)
enum EUpdate : uint8 { UpNone, UpEntry, UpState, UpTarget, UpLT, UpValue, UpDigits, UpGlow };
struct FControl { FString Name, Name2; EList List; NvChar::ELoveClick Click; bool bClick; EUpdate Update; int32 Av; int32 Level; bool bCabinet; };
// src: LoveTesterMenu::Init 0x007928e0, in its order. Buttons look their node up in the front model (FUN_00794e70: root); labels with bUseFirstNode = 1 too (FUN_007950b0);
// the glows in the cabinet (v09c on cabinet).
TArray<FControl> AllControls()
{
    using NvChar::ELoveClick; TArray<FControl> C;
    auto Btn = [&](const TCHAR* N, EList L, ELoveClick K, EUpdate U, int32 Av) { C.Add({ N, FString(), L, K, true, U, Av, 0, false }); };
    Btn(TEXT("P1_Decrease_Btn:0"), Controls, ELoveClick::DecreaseCurrent, UpEntry, -1);   // Object_DecreaseCurrentLoveTesterActorValue / UpdateMenuEntryState
    Btn(TEXT("P1_Increase_Btn:0"), Controls, ELoveClick::IncreaseCurrent, UpState, -1);   // UpdateLoveTester / LoveTesterMenu_UpdateState_00795630
    Btn(TEXT("P1_RT_Btn:0"), Controls, ELoveClick::StepOne, UpTarget, -1);                // Object_StepLoveTesterPositionWithOne / SetTargetFromGlobalState
    Btn(TEXT("P1_LT_Btn:0"), Controls, ELoveClick::StepZero, UpLT, -1);                   // Object_StepLoveTesterPositionWithZero / Object_InvokeVirtualMethod_00795780
    for (int32 Row = 1; Row <= 10; ++Row)
    {   // "P1_PointVal_0%i_GLOW:%i" (rows 1..9), "P1_PointVal_10_GLOW:%i", then the node itself; only names the cabinet has (v09c != 0)
        const FString Base = Row < 10 ? FString::Printf(TEXT("P1_PointVal_0%d_GLOW"), Row) : FString(TEXT("P1_PointVal_10_GLOW"));
        for (int32 D = 0; D < 10; ++D) C.Add({ FString::Printf(TEXT("%s:%d"), *Base, D), FString(), Digits, ELoveClick::AllDone, false, UpGlow, -1, Row, true });
        C.Add({ Base, FString(), Digits, ELoveClick::AllDone, false, UpGlow, -1, Row, true });
    }
    C.Add({ TEXT("P1_PointsRemainDigit1:0"), TEXT("P1_PointsRemainDigit2:0"), Totals, ELoveClick::AllDone, false, UpDigits, -1, 0, false });   // UpdateDigitDisplay
    Btn(TEXT("LookInside_Btn:0"), Misc, ELoveClick::StepOne, UpTarget, -1);
    static const TCHAR* Stat[7] = { TEXT("Strength"), TEXT("Perception"), TEXT("Endurance"), TEXT("Charisma"), TEXT("Intelligence"), TEXT("Agility"), TEXT("Luck") };
    for (int32 I = 0; I < 7; ++I)
    {   // the label (NiSourceTexture_UpdateState_00795390), its - (Object_DecreaseLoveTesterActorValue / UpdateMenuEntryState), its + (Object_IncreaseLoveTesterActorValue / UpdateState)
        C.Add({ FString::Printf(TEXT("Index_%sPointVal:0"), Stat[I]), FString(), Values, ELoveClick::AllDone, false, UpValue, 5 + I, 0, false });
        Btn(*FString::Printf(TEXT("Index_%sDecrease_Btn:0"), Stat[I]), Adjust, ELoveClick::Decrease, UpEntry, 5 + I);
        Btn(*FString::Printf(TEXT("Index_%sIncrease_Btn:0"), Stat[I]), Adjust, ELoveClick::Increase, UpState, 5 + I);
    }
    Btn(TEXT("AllDone_Btn:0"), Adjust, ELoveClick::AllDone, UpTarget, -1);              // Object_ProcessState_00795ce0 / SetTargetFromGlobalState
    return C;
}
// port: 0x00796100 LoveTesterMenu::VigorTester_InitTextures full (the paths from the exe strings it formats; PC: "PC", Interface_Has360Controller off)
FString Texture(int32 I)
{
    if (I >= 0 && I <= 10) return FString::Printf(TEXT("textures\\terminals\\BBNumber%d.dds"), I);                        // "%s%s%i.dds" (Textures\terminals\, BBNumber)
    if (I >= 11 && I <= 14) return FString::Printf(TEXT("textures\\architecture\\goodsprings\\BBMessage0%d.dds"), I - 10);  // j 1..4 -> tex[j + 10]
    static const TCHAR* Rest[12] = { TEXT("textures\\terminals\\PC\\BBRTOn.dds"), TEXT("textures\\terminals\\PC\\BBRTOff.dds"), TEXT("textures\\terminals\\PC\\BBLTOff.dds"),
        TEXT("textures\\architecture\\goodsprings\\BBLTOn.dds"), TEXT("textures\\terminals\\PC\\BBXOff.dds"), TEXT("textures\\terminals\\PC\\BBXOn.dds"),
        TEXT("textures\\terminals\\BBDecreaseOff.dds"), TEXT("textures\\terminals\\BBDecreaseOn.dds"), TEXT("textures\\terminals\\BBIncreaseOff.dds"), TEXT("textures\\terminals\\BBIncreaseOn.dds"),
        TEXT("textures\\architecture\\goodsprings\\NV_Vigor-Tester_Filament-GlowOFF.dds"), TEXT("textures\\architecture\\goodsprings\\NV_Vigor-Tester_Filament-GlowON.dds") };
    return I >= 15 && I <= 26 ? FString(Rest[I - 15]) : FString();
}
const TCHAR* const Models[2] = { TEXT("meshes/architecture/goodsprings/nv_vitomaticvigortester_activate.nif"), TEXT("meshes/architecture/goodsprings/nv_vitomaticvigortester_cabinet.nif") };   // src: Init (exe strings)
// The menu turn: NiMatrix3 rows, applied as row . point (NiMatrix3::MakeXRotation 0x00524ac0, MakeZRotation 0x004a0c90, product 0x0043f8d0)
struct FM3 { FVector R[3]; FVector Apply(const FVector& P) const { return FVector(R[0] | P, R[1] | P, R[2] | P); }
    FM3 operator*(const FM3& B) const { FM3 O; for (int32 I = 0; I < 3; ++I) for (int32 J = 0; J < 3; ++J) O.R[I][J] = R[I][0] * B.R[0][J] + R[I][1] * B.R[1][J] + R[I][2] * B.R[2][J]; return O; } };
FM3 MakeX(double A) { const double S = FMath::Sin(A), C = FMath::Cos(A); FM3 M; M.R[0] = FVector(1, 0, 0); M.R[1] = FVector(0, C, S); M.R[2] = FVector(0, -S, C); return M; }
FM3 MakeZ(double A) { const double S = FMath::Sin(A), C = FMath::Cos(A); FM3 M; M.R[0] = FVector(C, S, 0); M.R[1] = FVector(-S, C, 0); M.R[2] = FVector(0, 0, 1); return M; }
}

struct FVigorTester
{
    struct FPart { int32 Model = 0; FString Name; TArray<FString> Up; int32 Anim = -1; UStaticMeshComponent* Comp = nullptr; UMaterialInstanceDynamic* MI = nullptr; bool bUnlit = false; FReflectron::FPickShape Pick; };
    TWeakObjectPtr<AStaticMeshActor> Actor; TArray<FPart> Parts; TSharedPtr<FNif> Nif[2]; bool bTried = false;
    TArray<NvLove::FControl> Ctl; TArray<UTexture2D*> Tex; TSet<FString> Culled[2]; TMap<int32, FNifXf> Pose[2];
    UPointLightComponent* Lamp = nullptr; TArray<UPointLightComponent*> Lamps; double Radius = 0;
    int32 Refreshed = -1; FNvOverlayCap Cap; const UPostProcessComponent* Post = nullptr; FVector Anchor = FVector::ZeroVector;
    void Drop() { if (Actor.IsValid()) Actor->Destroy(); Actor.Reset(); Parts.Reset(); Lamps.Reset(); Lamp = nullptr; Cap.Drop(); Refreshed = -1; Pose[0].Reset(); Pose[1].Reset(); Culled[0].Reset(); Culled[1].Reset(); Tex.Reset(); bTried = false; }
    bool Build(UWorld& World, UNvGame& G)
    {
        if (Actor.IsValid()) return true;
        if (bTried) return false;
        bTried = true;
        for (int32 M = 0; M < 2; ++M)
        {
            TArray<uint8> B; FString E; Nif[M] = MakeShared<FNif>(); Nif[M]->bKeepHidden = true;   // the menu un-hides parts (SetAppCulled)
            if (!G.Reader->ReadAsset(NvLove::Models[M], B, E) || !Nif[M]->Parse(B, E)) { UE_LOG(LogTemp, Warning, TEXT("NV_VIGOR model %s not read: %s"), NvLove::Models[M], *E); return false; }
        }
        FActorSpawnParameters Sp; Sp.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn; Sp.ObjectFlags |= RF_Transient;
        Actor = World.SpawnActor<AStaticMeshActor>(AStaticMeshActor::StaticClass(), FTransform::Identity, Sp);
        if (!Actor.IsValid()) return false;
        UStaticMeshComponent* Root = Actor->GetStaticMeshComponent(); Root->SetMobility(EComponentMobility::Movable); Root->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        FBox Front(EForceInit::ForceInit);
        for (int32 M = 0; M < 2; ++M)
        {
            Culled[M] = Nif[M]->CulledNames;
            for (const FNifShape& S : Nif[M]->Shapes)
            {
                if (S.Index.IsEmpty() || S.Pos.IsEmpty() || S.Shader.IsEmpty() || S.SkyType >= 0) continue;   // helper parts (as FillModel)
                FPart P; P.Model = M; P.Name = S.Name; P.Up = S.Up; P.Anim = S.Anim; P.Pick = FReflectron::PickOf(S);
                UStaticMesh* Mesh = nullptr;
                if (S.Shader == TEXT("BSShaderNoLightingProperty"))
                {   // unlit parts (the glows, the digits): the Reflectron's unlit two-sided mesh with the shape's own blend
                    P.bUnlit = true;
                    Mesh = FReflectron::UnlitMesh(S, S.Textures.Num() && !S.Textures[0].IsEmpty() ? NvLoadTexture(*G.Reader, S.Textures[0]) : nullptr, *FString::Printf(TEXT("NvVigor%d_%d"), M, Parts.Num()));
                    if (Mesh) P.MI = Cast<UMaterialInstanceDynamic>(Mesh->GetStaticMaterials()[0].MaterialInterface);
                }
                else
                {   // lit parts: the world's look (the same parents and textures as the Reflectron device)
                    FNvSection Sec; TSharedPtr<FMeshDescription> MD = NvShapeMesh(S, Sec);
                    if (!MD) continue;
                    Mesh = NewObject<UStaticMesh>(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), TEXT("NvVigor")), RF_Transient); Mesh->AddToRoot();
                    UMaterialInterface* Parent = NvMaterialParent(Sec.bMasked ? ENvLook::Masked : (Sec.bBlend ? ENvLook::Blend : ENvLook::Opaque), Sec.bTwoSided);
                    P.MI = Parent ? UMaterialInstanceDynamic::Create(Parent, Mesh) : nullptr;
                    if (P.MI)
                    {
                        if (UTexture2D* T = Sec.Diffuse.IsEmpty() ? nullptr : NvLoadTexture(*G.Reader, Sec.Diffuse)) P.MI->SetTextureParameterValue(TEXT("Diffuse"), T);
                        if (UTexture2D* T = Sec.Normal.IsEmpty() ? nullptr : NvLoadTexture(*G.Reader, Sec.Normal)) { P.MI->SetTextureParameterValue(TEXT("Normal"), T); P.MI->SetScalarParameterValue(TEXT("HasNormal"), 1.f); }
                        if (Sec.bMasked) P.MI->SetScalarParameterValue(TEXT("Threshold"), Sec.Cutoff);
                    }
                    Mesh->GetStaticMaterials().Add(FStaticMaterial(P.MI, TEXT("S0"), TEXT("S0")));
                    UStaticMesh::FBuildMeshDescriptionsParams BP; BP.bFastBuild = true; BP.bBuildSimpleCollision = false; BP.bMarkPackageDirty = false;
                    TArray<const FMeshDescription*> Descs; Descs.Add(MD.Get());
                    if (!Mesh->BuildFromMeshDescriptions(Descs, BP)) { Mesh->RemoveFromRoot(); continue; }
                }
                if (!Mesh) continue;
                P.Comp = NewObject<UStaticMeshComponent>(Actor.Get()); P.Comp->SetMobility(EComponentMobility::Movable); P.Comp->SetupAttachment(Root);
                P.Comp->SetStaticMesh(Mesh); P.Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision); P.Comp->SetCastShadow(false); P.Comp->SetLightingChannels(false, false, true); P.Comp->RegisterComponent();
                if (M == 0) for (const FVector3f& V : S.Pos) Front += FVector(S.Anim >= 0 ? Nif[0]->AnimAt(S.Anim, 0.f).Point(V) : V);
                Parts.Add(MoveTemp(P));
            }
        }
        // the world bound radius of the front model x 20 (the light's reach): the half diagonal of its points' box stands in for the NiBound merge (U_Machine)
        Radius = Front.IsValid ? Front.GetExtent().Size() * 20.0 : 0.0;
        // port: 0x00b5ca70 UpdateChildLights (as the Reflectron): the front model's own lights join the scene with that radius; none -> Init's light at (0, 0, 0):
        //   colour 0.85, radius (specular r) = the same, dimmer 1. UE side: lighting channel 2 (the menu's own scene), the world's recipe for a game light.
        auto MakeLamp = [&](const FLinearColor& C, float Dimmer) { UPointLightComponent* L = NewObject<UPointLightComponent>(Actor.Get()); L->SetIntensityUnits(ELightUnits::Unitless); L->SetMobility(EComponentMobility::Movable);
            L->SetUseInverseSquaredFalloff(false); L->SetLightFalloffExponent(NvGameGamma); L->SetLightColor(C); L->SetIntensity(NvLightPerGame * FMath::Pow(Dimmer, NvGameGamma));
            L->SetLightingChannels(false, false, true); L->SetCastShadows(false); L->SetupAttachment(Root); L->RegisterComponent(); return L; };
        for (const FNif::FLight& L : Nif[0]->Lights) if (L.bPoint && L.bOn) Lamps.Add(MakeLamp(NvGameLinear(L.Diffuse.R, L.Diffuse.G, L.Diffuse.B), L.Dimmer));
        if (Lamps.IsEmpty()) Lamps.Add(Lamp = MakeLamp(NvGameLinear(0.85f, 0.85f, 0.85f), 1.f));
        for (UPointLightComponent* L : Lamps) L->SetAttenuationRadius(float(Radius * NvUnitCm));
        Ctl = NvLove::AllControls();
        for (int32 I = 0; I < 27; ++I) Tex.Add(NvLoadTexture(*G.Reader, NvLove::Texture(I)));
        int32 Found = 0, Missing = 0; FString Miss;
        for (const NvLove::FControl& C : Ctl) { if (Has(C.Name, C.bCabinet)) ++Found; else if (C.List != NvLove::Digits) { ++Missing; Miss += C.Name + TEXT(" "); } }
        int32 TexOk = 0; for (UTexture2D* T : Tex) TexOk += T != nullptr;
        UE_LOG(LogTemp, Display, TEXT("NV_VIGOR built %d parts, %d lights (front's own %d), radius %.0f units; controls found %d, missing [%s]; textures %d of 27; front sequences %d"),
            Parts.Num(), Lamps.Num(), Nif[0]->Lights.Num(), Radius, Found, *Miss, TexOk, Nif[0]->Sequences.Num());
        return true;
    }
    bool Has(const FString& Name, bool bCabinet) const { const FNif& N = *Nif[bCabinet ? 1 : 0]; for (const FNifShape& S : N.Shapes) if (S.Name == Name || S.Up.Contains(Name)) return true; return false; }
    // menu space (game units) -> UE: the camera at Anchor looks along +X; menu forward = -z from (0, 0, 1), right = +x, up = +y
    FVector ToUE(const FVector& P) const { return Anchor + FVector(1.0 - P.Z, P.X, P.Y) * NvUnitCm; }
    FVector MenuPoint(int32 M, int32 Anim, const FVector& MeshPt, double Low) const
    {   // a mesh point (UE cm, y mirrored, relative to its node when it moves) -> menu space: node pose, then the turn and the place
        const FVector3f G(float(MeshPt.X / NvUnitCm), float(-MeshPt.Y / NvUnitCm), float(MeshPt.Z / NvUnitCm));
        FVector P(Anim >= 0 && Pose[M].Contains(Anim) ? Pose[M][Anim].Point(G) : G);
        static const NvLove::FM3 R = NvLove::MakeX(1.57079637) * NvLove::MakeZ(3.14159274) * NvLove::MakeX(0.125663713);   // src: Init 0x007928e0 (floats as written)
        return R.Apply(P) + FVector(0.0, -85.0, Low);
    }
    FTransform PartXf(const FPart& P, double Low) const
    {
        const FVector O = ToUE(MenuPoint(P.Model, P.Anim, FVector::ZeroVector, Low));
        const FVector X = ToUE(MenuPoint(P.Model, P.Anim, FVector(1, 0, 0), Low)) - O, Y = ToUE(MenuPoint(P.Model, P.Anim, FVector(0, 1, 0), Low)) - O, Z = ToUE(MenuPoint(P.Model, P.Anim, FVector(0, 0, 1), Low)) - O;
        return FTransform(FMatrix(X, Y, Z, O));
    }
    bool Shown(const FPart& P) const { const TSet<FString>& C = Culled[P.Model]; if (C.Contains(P.Name)) return false; for (const FString& U : P.Up) if (C.Contains(U)) return false; return true; }
    bool Under(const FPart& P, const FString& Obj) const { return P.Name == Obj || P.Up.Contains(Obj); }
    void SetTex(const FString& Obj, int32 I)
    {   // the object's shader property texture 0 (Target(0, 0, tex)): only a shape has the property (GetProperty(3) of type 8..12)
        if (!Tex.IsValidIndex(I) || !Tex[I]) return;
        for (FPart& P : Parts) if (P.Name == Obj && P.MI) P.MI->SetTextureParameterValue(P.bUnlit ? TEXT("Tex") : TEXT("Diffuse"), Tex[I]);
    }
    void Cull(const FString& Obj, bool bCull, int32 M = 0) { if (bCull) Culled[M].Add(Obj); else Culled[M].Remove(Obj); }   // SetAppCulled on the named object (M: 0 front, 1 cabinet)
    // port: 0x00795e20 LoveTesterMenu::RefreshPage full, with the update callbacks of the controls (0x00795580 UpdateMenuEntryState, 0x00795630 UpdateState,
    //   0x00795700 SetTargetFromGlobalState, 0x00795780 (LT), 0x00795390 (value label), 0x007953f0 UpdateDigitDisplay); the 360-controller lines are off (PC).
    void RefreshPage(UNvGame& G, const FNvCharScreen& S)
    {
        if (S.Position > 8) return;
        const int32 Av = NvChar::LoveAv(S), Level = Av != -1 ? int32(G.Av(NvPlayerRef, Av)) : 0, Used = NvChar::LoveUsed(G);
        for (const NvLove::FControl& C : Ctl) if (C.List == NvLove::Digits) Cull(C.Name, Level < C.Level, 1);
        auto Update = [&](const NvLove::FControl& C)
        {
            const int32 V = C.Av != -1 ? int32(G.Av(NvPlayerRef, C.Av)) : 0;
            switch (C.Update)
            {
            case NvLove::UpEntry: if (C.Av != -1) Cull(C.Name, !(V > 1)); break;
            case NvLove::UpState: if (C.Av != -1) Cull(C.Name, !(V < 10 && Used < S.Available)); break;
            case NvLove::UpTarget: SetTex(C.Name, S.Position == 8 && Used < S.Available ? 15 : 16); break;
            case NvLove::UpLT: SetTex(C.Name, 17); break;
            case NvLove::UpValue: SetTex(C.Name, V); break;
            case NvLove::UpDigits:
            {   // remain = count - used; tens = clamp(remain / 10, 0, 9), ones = max(remain % 10, 0); both shapes shown
                const int32 Remain = S.Available - Used, Tens = FMath::Max(FMath::Min(Remain / 10, 9), 0), Ones = FMath::Max(Remain % 10, 0);
                Cull(C.Name, false); SetTex(C.Name, Tens > 0 ? Tens : 0); Cull(C.Name2, false); SetTex(C.Name2, Ones);
                break;
            }
            default: break;
            }
        };
        // pairs[page].b (labels) then pairs[page].a (buttons): page 0 = groups[0] (LookInside), page 8 = groups[8] (values, adjustments); then list1b4, list1a4
        for (const NvLove::FControl& C : Ctl) if ((S.Position == 8 && C.List == NvLove::Values)) Update(C);
        for (const NvLove::FControl& C : Ctl) if ((S.Position == 0 && C.List == NvLove::Misc) || (S.Position == 8 && C.List == NvLove::Adjust)) Update(C);
        for (const NvLove::FControl& C : Ctl) if (C.List == NvLove::Totals) Update(C);
        for (const NvLove::FControl& C : Ctl) if (C.List == NvLove::Controls) Update(C);
    }
    void Tick(UNvGame& G, const FNvCharScreen& S, APlayerController& PC)
    {
        if (!Actor.IsValid() || !PC.PlayerCameraManager) return;
        if (Refreshed != S.Refresh) { Refreshed = S.Refresh; RefreshPage(G, S); }
        // the page sequence's pose (UpdateAnimation 0x00791ab0: sequence->Update(elapsed)); a node the sequence does not move keeps its last pose
        const TCHAR* Q = NvChar::LoveSeq(S); const float T = S.Elapsed - S.SeqStart;
        for (int32 M = 0; M < 2; ++M)
        {
            const FNif& N = *Nif[M];
            for (int32 A = 0; A < N.Anims.Num(); ++A)
            {
                bool bMoves = false; if (Q) for (const FNif::FSeqTrack& Tr : N.SeqTracks) if (Tr.Anim == A && Tr.Seq.Equals(Q, ESearchCase::IgnoreCase)) { bMoves = true; break; }
                if (bMoves) Pose[M].Add(A, N.AnimAt(A, T, Q));
                else if (!Pose[M].Contains(A)) Pose[M].Add(A, N.AnimAt(A, 0.f, M == 0 ? FString(TEXT("Forward")) : FString()));   // Init: the front's "Forward" from time 0
            }
        }
        FVector2D Size; PC.GetWorld()->GetGameViewport()->GetViewportSize(Size);
        const double Low = Size.X <= 640.0 ? -75.0 : -85.0;   // src: Init: InterfaceManager_GetRealScreenWidth() <= 640
        Anchor = PC.PlayerCameraManager->GetCameraLocation();   // anywhere: only the menu's camera sees it
        for (const FPart& P : Parts) if (P.Comp) { P.Comp->SetWorldTransform(PartXf(P, Low)); P.Comp->SetVisibility(Shown(P)); }
        int32 Li = 0;
        for (const FNif::FLight& L : Nif[0]->Lights) if (L.bPoint && L.bOn && Lamps.IsValidIndex(Li)) Lamps[Li++]->SetWorldLocation(ToUE(MenuPoint(0, -1, FVector(L.At.X, -L.At.Y, L.At.Z) * NvUnitCm, Low)));
        if (Lamp) Lamp->SetWorldLocation(ToUE(FVector::ZeroVector));   // Init's light at (0, 0, 0) of the menu scene
        const double J = FMath::DegreesToRadians(double(NvIniFloat(*G.Reader, TEXT("Display"), TEXT("fDefaultFOV"), 75.f))) * 0.65;   // src: 0x007945f0 (setting 0x01203150 = fDefaultFOV)
        Cap.Aim(Anchor, FRotator::ZeroRotator, float(FMath::RadiansToDegrees(2.0 * FMath::Atan(FMath::Tan(J) * 0.75))));
    }
    FSlateBrush* ViewBrush(UWorld& World)
    {
        if (!Actor.IsValid()) return nullptr;
        FVector2D Size; World.GetGameViewport()->GetViewportSize(Size);
        return Cap.Update(World, Actor.Get(), FMath::Max(64, int32(Size.X)), FMath::Max(64, int32(Size.Y)), true, Post);
    }
    // port: 0x00791e40 LoveTesterMenu::HandleButton case 5 full: the cursor's ray from the menu camera (MapScreenToRay); the page's buttons (groups[page]) are picked
    //   first, then the always-there controls (list1a4); the first one hit gets its click. NiPick(0, 8) with +0x11 set = app-culled parts are skipped (0x00e9c490).
    void Click(UNvGame& G, const FNvCharScreen& S, const FVector2D& F)
    {
        if (!Actor.IsValid() || S.Position > 8) return;
        ASceneCapture2D* Cam = Cap.CapColor.Get(); if (!Cam || !Cap.ColorRt) return;
        const USceneCaptureComponent2D* CC = Cam->GetCaptureComponent2D();
        const double Tn = FMath::Tan(FMath::DegreesToRadians(double(CC->FOVAngle)) * 0.5), Aspect = double(Cap.ColorRt->SizeY) / FMath::Max(1, Cap.ColorRt->SizeX);
        const FVector O = CC->GetComponentLocation(), D = CC->GetComponentTransform().TransformVectorNoScale(FVector(1.0, (F.X * 2.0 - 1.0) * Tn, (1.0 - F.Y * 2.0) * Tn * Aspect)).GetSafeNormal();
        auto Hit = [&](const NvLove::FControl& C)
        {
            for (const FPart& P : Parts)
            {
                if (!P.Comp || P.Model != 0 || !Under(P, C.Name) || !Shown(P)) continue;
                double Best = TNumericLimits<double>::Max();
                if (FReflectron::RayHit(P.Pick, P.Comp->GetComponentTransform(), O, D, Best, nullptr)) return true;
            }
            return false;
        };
        for (int32 Pass = 0; Pass < 2; ++Pass)
            for (const NvLove::FControl& C : Ctl)
            {
                const bool bPage = (S.Position == 0 && C.List == NvLove::Misc) || (S.Position == 8 && C.List == NvLove::Adjust);
                if (!C.bClick || (Pass == 0 ? !bPage : C.List != NvLove::Controls) || !Hit(C)) continue;
                NvChar::LoveClick(G, C.Click, C.Av); return;
            }
    }
};

struct FCharScreens : FNvWorldPart
{
    TSharedPtr<SNvCharWidget> Widget; int32 Serial = -1, RowsSerial = -1; FReflectron Device; FFaceScene Face; FVigorTester Machine; float DiagAge = 0; bool bDiagDone = false;
    virtual void End(ANvWorld&) override { Device.Drop(); Device.Renderer.Reset(); Face.Drop(); Machine.Drop(); }
    void Drop(UWorld* World, UNvGame& G, APlayerController* PC)
    {
        Device.Drop(); Machine.Drop();
        if (World->GetGameViewport()) World->GetGameViewport()->RemoveViewportWidgetContent(Widget.ToSharedRef());
        Widget.Reset(); G.bUiBlocking = false;
        if (PC) { PC->bShowMouseCursor = false; PC->SetInputMode(FInputModeGameOnly()); }
    }
    virtual void Tick(ANvWorld& W, float Dt) override
    {
        UWorld* World = W.GetWorld();
        UNvGame* G = World && World->GetGameInstance() ? World->GetGameInstance()->GetSubsystem<UNvGame>() : nullptr;
        if (!G || !G->CharScreen || !World->GetGameViewport()) return;
        FNvCharScreen& S = *G->CharScreen; APlayerController* PC = World->GetFirstPlayerController();
        if (S.Code && G->MenuModeCode == 0) G->MenuModeCode = S.Code;          // another menu (name entry, pause) closed over this one
        Face.Post = Device.Post = W.FindComponentByClass<UPostProcessComponent>();   // the world's exposure for both captures (FNvOverlayCap::Update)
        NvChar::RaceZoomTick(*G, double(Dt) * 1000.0);                          // the menu's per-frame update: GetTickCount ms since the last frame
        Face.Place(World, *G, PC, S.Code == NvCharCode::RaceSex || (S.Waiting.Num() && S.Waiting[0].Code == NvCharCode::RaceSex));
        if (Widget && (S.Serial != Serial || !S.Code)) Drop(World, *G, PC);
        if (Widget && S.RowsSerial != RowsSerial)
        {   // a list's rows changed (sex, race, the hair and eye lists): the menu's tiles are made again in place, as the game refills its lists;
            // the menu stays open (the device, the mouse mode and the scene captures stay)
            RowsSerial = S.RowsSerial;
            TSharedRef<SNvCharWidget> New = SNew(SNvCharWidget);
            if (New->Load(*G, *World))
            {
                World->GetGameViewport()->RemoveViewportWidgetContent(Widget.ToSharedRef());
                Widget = New; World->GetGameViewport()->AddViewportWidgetContent(New, 110);
                FSlateApplication::Get().SetKeyboardFocus(New);
            }
        }
        if (Widget && PC && S.Code == NvCharCode::RaceSex && S.RaceKind != 2 && S.RaceKind != 3 && G->Reader)
        {   // the device with the menu on its Screen (FReflectron)
            Widget->bOnDevice = Device.Build(*World, *G);
            Device.Place(*G, *PC);
            Device.ShowSlot(S.Slot);
            if (!Widget->ScreenPick)
            {   // the mouse goes through the device (FReflectron::Pick / ButtonAt)
                Widget->ScreenPick = [this](const FVector2D& F, FVector2D& P) { return Device.Pick(F, P); };
                Widget->ButtonPick = [this](const FVector2D& F) { return Device.ButtonAt(F); };
            }
            Widget->FaceView = Face.Brush;
            if (Widget->bOnDevice) { Device.Draw(*Widget, World->GetDeltaSeconds()); Widget->DeviceView = Device.ViewBrush(*World); }
            // -NvRenderDiagnostics: the screen picture and the face picture as files, 3 s after the mirror opens (to lay next to Saved/real-game/reflectron-intro.png)
            static const bool bDiag = FParse::Param(FCommandLine::Get(), TEXT("NvRenderDiagnostics"));
            if (bDiag && Widget->bOnDevice && !bDiagDone && (DiagAge += World->GetDeltaSeconds()) > 3.f)
            {
                bDiagDone = true; const FString Dir = FPaths::ProjectSavedDir() / TEXT("Screenshots");
                UKismetRenderingLibrary::ExportRenderTarget(World, Device.Rt.Get(), Dir, TEXT("reflectron-screen-rt.exr"));   // float target: written as EXR
                if (Face.Cap.ColorRt.IsValid()) UKismetRenderingLibrary::ExportRenderTarget(World, Face.Cap.ColorRt.Get(), Dir, TEXT("reflectron-face-rt.png"));
                if (Device.Cap.ColorRt.IsValid()) UKismetRenderingLibrary::ExportRenderTarget(World, Device.Cap.ColorRt.Get(), Dir, TEXT("reflectron-device-rt.png"));
                // raw values at a few places: screen picture (oval, CRT top, panel), face colour / coverage (centre, corner), device picture (centre)
                auto Px = [&](UTextureRenderTarget2D* R, float U, float V, const TCHAR* What)
                {
                    if (!R) return; const FLinearColor C = UKismetRenderingLibrary::ReadRenderTargetRawUV(World, R, U, V);
                    UE_LOG(LogTemp, Display, TEXT("NV_REFLECTRON pixel %s (%.2f, %.2f) = %.4f %.4f %.4f %.4f"), What, U, V, C.R, C.G, C.B, C.A);
                };
                Px(Device.Rt.Get(), 0.25f, 0.5f, TEXT("screen-oval")); Px(Device.Rt.Get(), 0.85f, 0.1f, TEXT("screen-crt-top")); Px(Device.Rt.Get(), 0.85f, 0.7f, TEXT("screen-panel"));
                Px(Face.Cap.ColorRt.Get(), 0.5f, 0.5f, TEXT("face-colour-centre")); Px(Face.Cap.ColorRt.Get(), 0.05f, 0.05f, TEXT("face-colour-corner"));
                Px(Face.Cap.MaskRt.Get(), 0.5f, 0.5f, TEXT("face-mask-centre")); Px(Face.Cap.MaskRt.Get(), 0.05f, 0.05f, TEXT("face-mask-corner"));
                Px(Device.Cap.ColorRt.Get(), 0.5f, 0.5f, TEXT("device-colour-centre"));
                UE_LOG(LogTemp, Display, TEXT("NV_REFLECTRON pictures saved to %s (menu screen %g x %g)"), *Dir, Widget->Ui.Menu.ScreenW(), Widget->Ui.Menu.ScreenH());
            }
        }
        else Device.Drop();
        if (Widget && PC && S.Code == NvCharCode::LoveTester && G->Reader)
        {   // the Vit-o-Matic machine (FVigorTester) drawn over the view; the clicks go to it; UpdateAnimation runs once a frame
            Machine.Post = Device.Post;
            Widget->bOnDevice = Machine.Build(*World, *G);
            if (!Widget->MachineClick) Widget->MachineClick = [this, G](const FVector2D& F) { Machine.Click(*G, NvChar::Screen(*G), F); };
            const bool bDone = Widget->bDoneKey; Widget->bDoneKey = false;
            NvChar::LoveTick(*G, Dt, bDone);
            if (NvChar::Screen(*G).Code == NvCharCode::LoveTester) { Machine.Tick(*G, NvChar::Screen(*G), *PC); if (Widget->bOnDevice) Widget->DeviceView = Machine.ViewBrush(*World); }
        }
        else if (S.Code != NvCharCode::LoveTester) Machine.Drop();
        if (Widget || !S.Code || G->MenuModeCode != S.Code || !PC) return;
        TSharedRef<SNvCharWidget> New = SNew(SNvCharWidget);
        Serial = S.Serial; RowsSerial = S.RowsSerial;                            // one try per opening
        if (!New->Load(*G, *World)) return;
        Widget = New;
        World->GetGameViewport()->AddViewportWidgetContent(New, 110);
        G->bUiBlocking = true; PC->bShowMouseCursor = true;
        PC->SetInputMode(FInputModeUIOnly().SetWidgetToFocus(New));
        FSlateApplication::Get().SetKeyboardFocus(New);
    }
};
static FNvWorldPartReg GCharScreens([]() -> TUniquePtr<FNvWorldPart> { return MakeUnique<FCharScreens>(); });

// ================================================================================================================================
// Check "CharGen". Run: Check-Reader.ps1 -Check CharGen   (report: Saved/nv-check-CharGen.txt)
// ================================================================================================================================
bool CharGenCheck(UNvGameReader& Reader, const FString&, FString& Report)
{
    bool bOk = true;
    auto Line = [&](bool bPass, const FString& Text) { Report += FString::Printf(TEXT("%s  %s\n"), bPass ? TEXT("PASS") : TEXT("FAIL"), *Text); bOk &= bPass; };
    NvSoundUseReader(Reader);
    TStrongObjectPtr<UGameInstance> GI(NewObject<UGameInstance>());
    TStrongObjectPtr<UNvGame> Obj(NewObject<UNvGame>(GI.Get())); UNvGame& G = *Obj; G.Reader = &Reader;
    FString Error; if (!G.StartNewGame(Error)) { Report = Error; return false; }
    FNvCharScreen& S = NvChar::Screen(G); FNvRefState& P = G.Player();
    auto Special = [&]() { FString T; for (int32 Av = NvAv::Strength; Av <= NvAv::Luck; ++Av) T += FString::Printf(TEXT("%d "), int32(G.Av(NvPlayerRef, Av))); return T; };
    auto Ui = [&](FNvCharUi& U) { FString E; const bool b = U.Load(G, 1280, 720, E); Report += FString::Printf(TEXT("  xml %s: %s, rows %d, missing tiles [%s], unknown tags %d, unresolved %d\n"), FNvCharUi::XmlOf(S.Code), b ? TEXT("loaded") : *E, U.Rows.Num(), *FString::Join(U.MissingTiles, TEXT(", ")), U.Menu.Stats.UnknownTags, U.Menu.Stats.UnresolvedCount); return b && U.MissingTiles.IsEmpty(); };
    auto RowWith = [](FNvCharUi& U, int64 Data) { const int32 I = U.RowData.Find(Data); return I == INDEX_NONE ? nullptr : U.Rows[I]; };

    Report += TEXT("== 1. Each screen alone: rules + the game's menu XML, on a new game ==\n");
    // ---- names
    {
        TArray<FString> Miss; FString Names;
        for (int32 Av = NvAv::Strength; Av <= NvAv::SkillLast; ++Av)
        {
            if (Av > NvAv::Luck && Av < NvAv::SkillFirst) continue;
            const FNvAvInfo* I = NvAvInfo(Av); if (!I || (I->Flags & 0x2000)) continue;
            FString N, D, Ic; if (!NvChar::AvText(G, Av, N, &D, &Ic)) Miss.Add(I->ScriptName); else Names += FString::Printf(TEXT("%s%s "), *N, Ic.IsEmpty() ? TEXT("(no icon)") : TEXT(""));
        }
        Line(Miss.IsEmpty(), FString::Printf(TEXT("AVIF record for every SPECIAL stat and shown skill: %s missing [%s]"), *Names, *FString::Join(Miss, TEXT(", "))));
    }
    // ---- Vigor Tester (LoveTesterMenu): the game files its Init needs, then the rules
    {
        // the two models (hidden parts kept: the menu un-hides some), every control name Init asks for, the page sequences, the 27 textures
        FNif N[2]; FString Why[2];
        for (int32 M = 0; M < 2; ++M) { TArray<uint8> B; N[M].bKeepHidden = true; if (!Reader.ReadAsset(NvLove::Models[M], B, Why[M]) || !N[M].Parse(B, Why[M])) N[M].Shapes.Reset(); }
        Line(N[0].Shapes.Num() && N[1].Shapes.Num(), FString::Printf(TEXT("Vit-o-Matic models read: front %d shapes (%d hidden in the file), cabinet %d shapes (%d hidden) [%s %s]"),
            N[0].Shapes.Num(), N[0].CulledNames.Num(), N[1].Shapes.Num(), N[1].CulledNames.Num(), *Why[0], *Why[1]));
        auto Has = [&](const FString& Name, bool bCab) { for (const FNifShape& X : N[bCab ? 1 : 0].Shapes) if (X.Name == Name || X.Up.Contains(Name)) return true; return false; };
        int32 Found = 0, Glows = 0; TArray<FString> Miss;
        for (const NvLove::FControl& C : NvLove::AllControls())
        {
            if (C.List == NvLove::Digits) { Glows += Has(C.Name, true); continue; }   // Init keeps only the glow names the cabinet has
            if (Has(C.Name, false) && (C.Name2.IsEmpty() || Has(C.Name2, false))) ++Found; else Miss.Add(C.Name);
        }
        Line(Miss.IsEmpty(), FString::Printf(TEXT("every named control of Init is in the front model: %d found, missing [%s]; glow names in the cabinet: %d"), Found, *FString::Join(Miss, TEXT(", ")), Glows));
        FString Seqs; for (const FNif::FSequence& Q : N[0].Sequences) Seqs += FString::Printf(TEXT("%s %.2fs, "), *Q.Name, N[0].SeqLength(Q.Name));
        FNvCharScreen Probe; for (const FNif::FSequence& Q : N[0].Sequences) Probe.SeqLength.Add(Q.Name, 1.f);
        TArray<FString> NoSeq;
        for (int32 Pg = 1; Pg <= 8; ++Pg) { Probe.Position = Pg; Probe.bIncreasing = true; if (!NvChar::LoveSeq(Probe)) NoSeq.Add(FString::Printf(TEXT("up %d"), Pg)); }
        for (int32 Pg = 0; Pg <= 7; ++Pg) { Probe.Position = Pg; Probe.bIncreasing = false; if (!NvChar::LoveSeq(Probe)) NoSeq.Add(FString::Printf(TEXT("down %d"), Pg)); }
        Report += FString::Printf(TEXT("  front model sequences: %s\n"), *Seqs);
        Line(NoSeq.IsEmpty(), FString::Printf(TEXT("every page turn has its sequence in the front model (upNames / downNames, exe 0x011a039c / 0x011a03c0): missing [%s]"), *FString::Join(NoSeq, TEXT(", "))));
        TArray<FString> NoTex; TSet<FString> AllTex; for (const FString& A : Reader.ListAssets(TEXT("textures/"))) AllTex.Add(A.ToLower());
        for (int32 I = 0; I < 27; ++I) if (!AllTex.Contains(NvLove::Texture(I).ToLower().Replace(TEXT("\\"), TEXT("/")))) NoTex.Add(FString::Printf(TEXT("%d %s"), I, *NvLove::Texture(I)));
        // the controls use tex 0..10 (numbers), 15 / 16 (RT on / off), 17 (LT off); the game's own paths for 11..14 and 18 name a folder without the file (the real game loads nothing there either)
        bool bUsedOk = true; for (int32 I : { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 15, 16, 17 }) bUsedOk &= AllTex.Contains(NvLove::Texture(I).ToLower().Replace(TEXT("\\"), TEXT("/")));
        Line(bUsedOk, FString::Printf(TEXT("every texture the controls use (VigorTester_InitTextures 0..10, 15, 16, 17) is in the game files; the game's paths with no file: [%s]"), *FString::Join(NoTex, TEXT(", "))));
        FString NoSoun; for (const TCHAR* Id : { TEXT("OBJBookSpecialPageTurn"), TEXT("OBJBookSpecialNumberFinished"), TEXT("UIActivateNothing"), TEXT("OBJBookSpecialNumber"), TEXT("OBJBookSpecialNumberDown"), TEXT("OBJBookSpecialFocus") })
            if (!G.FormByEditorId(TEXT("SOUN"), Id)) NoSoun += FString(Id) + TEXT(" ");
        Line(NoSoun.IsEmpty(), FString::Printf(TEXT("the menu's sounds are SOUN records: missing [%s]"), *NoSoun));

        const int32 Start = NvChar::LoveUsed(G); const FString Before = Special();
        const int32 Str0 = int32(G.Av(NvPlayerRef, NvAv::Strength));
        const float Carry0 = P.ValueBase.FindRef(NvAv::CarryWeight), Guns0 = P.ValueBase.FindRef(NvAv::SmallGuns);
        int64 Heard = 0; FDelegateHandle H = G.OnSound.AddLambda([&Heard](int64 Snd, int64) { Heard = Snd; });
        auto Soun = [&](const TCHAR* Id) { return G.FormByEditorId(TEXT("SOUN"), Id); };
        NvChar::OpenLoveTester(G, 40);         // the number VCG01VigorTesterSCRIPT passes
        Line(S.Code == NvCharCode::LoveTester && G.MenuModeCode == 1074 && S.Position == 1 && Heard == Soun(TEXT("OBJBookSpecialPageTurn")),
            FString::Printf(TEXT("ShowLoveTesterMenuParams 40 opens menu 1074 on page %d (Init steps to page 1 with the turn sound); SPECIAL %s= %d of %d"), S.Position, *Before, Start, S.Available));
        FNvCharUi U; Line(Ui(U), TEXT("love_tester_menu.xml loads with its 8 tiles (InitializeCollection 0x00791750)"));
        NvChar::LoveButton(G, 4);
        Line(S.Code == NvCharCode::LoveTester && Heard == Soun(TEXT("UIActivateNothing")), TEXT("done (button 4) is refused while points are left: UIActivateNothing"));
        NvChar::LoveTick(G, 0.1f, false);   // UpdateAnimation: 'finished' follows the page sequence from the next frame on
        const bool bTurning = !S.bFinished; NvChar::LoveButton(G, 0);
        Line(bTurning && S.Position == 1, TEXT("a page turn waits while the page sequence plays (finished = false)"));
        NvChar::LoveTick(G, 10.f, false);
        int32 Ups = 0; for (int32 I = 0; I < 12; ++I) { const int32 V = int32(G.Av(NvPlayerRef, NvAv::Strength)); NvChar::LoveKey(G, int32(0x80000003u)); Ups += int32(G.Av(NvPlayerRef, NvAv::Strength)) - V; }
        Line(Ups == FMath::Min(40 - Start, 10 - Str0), FString::Printf(TEXT("up arrow on page 1 (Strength) 12 times: %d went through (points left / the cap of 10); SPECIAL %s"), Ups, *Special()));
        int32 Pages = 0; while (S.Position < 8) { NvChar::LoveKey(G, int32(0x80000002u)); NvChar::LoveTick(G, 10.f, false); if (++Pages > 20) break; }
        Line(S.Position == 8 && Heard == Soun(TEXT("OBJBookSpecialPageTurn")), FString::Printf(TEXT("right arrow turns to the index page (%d turns)"), Pages));
        NvChar::LoveClick(G, NvChar::ELoveClick::Decrease, NvAv::Luck);
        while (NvChar::LoveUsed(G) < 40) { const int32 Was = NvChar::LoveUsed(G); for (int32 Av = NvAv::Strength; Av <= NvAv::Luck && NvChar::LoveUsed(G) < 40; ++Av) NvChar::LoveClick(G, NvChar::ELoveClick::Increase, Av); if (NvChar::LoveUsed(G) == Was) break; }
        NvChar::LoveClick(G, NvChar::ELoveClick::AllDone, -1);
        G.OnSound.Remove(H);
        Line(S.Code == 0 && G.MenuModeCode == 0 && NvChar::LoveUsed(G) == 40 && Heard == Soun(TEXT("OBJBookSpecialNumberFinished")), FString::Printf(TEXT("index page + / - and All Done close it with every point given; SPECIAL %s= 40"), *Special()));
        Line(P.ValueBase.FindRef(NvAv::CarryWeight) != Carry0 && P.ValueBase.FindRef(NvAv::SmallGuns) != Guns0, FString::Printf(TEXT("derived values follow: carry weight %g -> %g, Guns %g -> %g"), Carry0, P.ValueBase.FindRef(NvAv::CarryWeight), Guns0, P.ValueBase.FindRef(NvAv::SmallGuns)));
    }
    // ---- tag skills
    {
        const float Bonus = NvChar::TagBonus(G); const float Speech0 = P.ValueBase.FindRef(NvAv::Speech);
        NvChar::OpenTags(G, 3, false, true);   // SetTagSkills 3 1
        Line(S.Code == NvCharCode::CharGen && G.MenuModeCode == 1048 && S.Skills.Num() == 13, FString::Printf(TEXT("SetTagSkills 3 1 opens menu 1048 with %d skills (Big Guns hidden by flag 0x2000), %d already tagged"), S.Skills.Num(), S.Picked.Num()));
        FNvCharUi U; Line(Ui(U) && U.Rows.Num() == 13, TEXT("char_gen_menu.xml with one CGM_SelectItemTemplate row per skill"));
        if (!bOk) return false;
        FString Order; for (FNvTile* R : U.Rows) Order += R->GetString(NvT::String) + TEXT(", ");
        Report += FString::Printf(TEXT("  rows in list order: %s\n  title '%s', counter '%s', buttons '%s' / '%s'\n"), *Order, *U.ById(0)->GetString(NvT::String), *U.ById(4)->GetString(NvT::String), *U.Menu.ResolveText(U.ById(5)->GetString(NvT::String)), *U.Menu.ResolveText(U.ById(6)->GetString(NvT::String)));
        U.Click(RowWith(U, NvAv::Speech)); U.Click(RowWith(U, NvAv::SmallGuns)); U.Click(RowWith(U, NvAv::Science));
        Line(S.Used == 3 && S.Picked.Num() == 3, TEXT("three row clicks (tile id 9) select three skills"));
        U.Click(RowWith(U, NvAv::Sneak));
        Line(S.Used == 3 && !S.Picked.Contains(NvAv::Sneak), TEXT("a fourth is refused"));
        U.Click(RowWith(U, NvAv::Science)); U.Click(RowWith(U, NvAv::Lockpick));
        Line(S.Picked.Contains(NvAv::Lockpick) && !S.Picked.Contains(NvAv::Science), TEXT("a click on a selected row frees its point again"));
        if (FNvTile* Row = RowWith(U, NvAv::Speech)) Report += FString::Printf(TEXT("  Speech row: value text '%s', _selected %g, _AddedValue %g; title '%s'\n"), *Row->GetString(NvMenuTable::AddUserTrait(TEXT("_ValueString"))), Row->GetFloat(NvMenuTable::AddUserTrait(TEXT("_selected"))), Row->GetFloat(NvMenuTable::AddUserTrait(TEXT("_AddedValue"))), *U.ById(0)->GetString(NvT::String));
        U.Click(U.ById(6));
        Line(S.Code == 0 && G.TagSkills.Num() == 3 && G.TagSkills.Contains(NvAv::Speech) && G.TagSkills.Contains(NvAv::SmallGuns) && G.TagSkills.Contains(NvAv::Lockpick), TEXT("Done closes; the player's tag skills are Speech, Guns, Lockpick"));
        Line(FMath::IsNearlyEqual(P.ValueBase.FindRef(NvAv::Speech), Speech0 + Bonus), FString::Printf(TEXT("a tagged skill gains fAVDTagSkillBonus: Speech %g -> %g (bonus %g)"), Speech0, P.ValueBase.FindRef(NvAv::Speech), Bonus));
        NvChar::OpenTags(G, 1, true, true);    // AddTagSkills 1
        Line(S.Used == 0 && S.Picked.Num() == 3 && !NvChar::TagToggle(G, NvAv::Speech) && NvChar::TagToggle(G, NvAv::Medicine) && NvChar::TagDone(G) && G.TagSkills.Num() == 4, TEXT("AddTagSkills 1: old tags stay and cannot be removed, one more is added"));
    }
    // ---- traits
    {
        NvChar::OpenTraits(G);
        Line(S.Code == NvCharCode::Trait && G.MenuModeCode == 1084 && S.Traits.Num() > 0, FString::Printf(TEXT("ShowTraitMenu opens menu 1084 with %d traits, up to %d may be picked (iTraitMenuMaxNumTraits)"), S.Traits.Num(), S.MaxTraits));
        FNvCharUi U; Line(Ui(U) && U.Rows.Num() == S.Traits.Num(), TEXT("trait_menu.xml with one LUM_PerkTemplate row per trait"));
        if (!bOk) return false;
        FString Order; for (FNvTile* R : U.Rows) Order += R->GetString(NvT::String) + TEXT(", ");
        Report += FString::Printf(TEXT("  rows: %s\n  title '%s', counter '%s'\n"), *Order, *U.ById(0)->GetString(NvT::String), *U.ById(4)->GetString(NvT::String));
        int64 Heard = 0; const FDelegateHandle Ear = G.OnSound.AddLambda([&Heard](int64 S, int64) { Heard = S; });
        U.Hover(U.Rows[0]);
        G.OnSound.Remove(Ear);
        Line(Heard && Heard == G.FormByEditorId(TEXT("SOUN"), TEXT("UIMenuFocus")), FString::Printf(TEXT("hover on a trait row plays UIMenuFocus (menu sound 4, traitmenu.cpp:602): heard %08X"), uint32(Heard)));
        Report += FString::Printf(TEXT("  hover first row: icon '%s', description '%s'\n"), *U.ById(2)->GetString(NvT::FileName), *U.ById(3)->GetString(NvT::String).Left(80));
        for (int32 I = 0; I <= S.MaxTraits && I < U.Rows.Num(); ++I) U.Click(U.Rows[I]);
        Line(S.PickedTraits.Num() == FMath::Min(S.MaxTraits, S.Traits.Num()), FString::Printf(TEXT("%d row clicks (tile id 10) select %d; one over the limit is refused; counter '%s'"), S.MaxTraits + 1, S.PickedTraits.Num(), *U.ById(4)->GetString(NvT::String)));
        const TArray<int64> Picked = S.PickedTraits.Array();
        U.Click(U.ById(6));
        bool bRanks = S.Code == 0; for (int64 K : Picked) bRanks &= P.Perks.FindRef(K) == 1;
        Line(bRanks, FString::Printf(TEXT("Done closes; the %d picked traits are on the player with rank 1"), Picked.Num()));
        NvChar::OpenTraits(G);
        Line(S.Traits.Num() + Picked.Num() == U.Rows.Num(), TEXT("opened again, the traits already taken are not offered"));
        NvChar::TraitDone(G);
    }
    // ---- message box + Reflectron
    {
        NvChar::OpenMessage(G, TEXT("Line one of a test box."), { TEXT("First"), TEXT("Second") });
        FNvCharUi U; Line(S.Code == NvCharCode::Message && G.MenuModeCode == 1001 && Ui(U) && U.Rows.Num() == 2, TEXT("message box: message_menu.xml with one MM_ButtonTemplate row per button"));
        Report += FString::Printf(TEXT("  box width %g, button list %g x %g, text '%s'\n"), U.ById(0)->GetFloat(NvT::Width), U.List->GetFloat(NvT::Width), U.List->GetFloat(NvT::Height), *U.ById(3)->GetString(NvT::String));
        U.Click(U.Rows[1]);
        Line(S.Code == 0 && G.ButtonPressed == 1, TEXT("a click on the second button closes the box; GetButtonPressed answers 1"));
        NvChar::OpenRace(G, 1);
        FNvCharUi R; Line(S.Code == NvCharCode::RaceSex && G.MenuModeCode == 1036 && Ui(R), TEXT("Reflectron: race_sex_menu.xml loads; MenuMode 1036"));
        {   // the face sliders (BuildMorphOptions 0x007afaf0): facegen\si.ctl's linear controls, the labels are game settings, a slider moves the face
            const FNvFaceCtl* Ctl = NvFaceCtl(Reader);
            Line(Ctl != nullptr, FString::Printf(TEXT("facegen\\si.ctl read: coordinate counts geometry %u + %u, texture %u + %u; linear controls %d / %d / %d / %d (e.g. '%s', '%s')"),
                Ctl ? Ctl->Count[0][0] : 0, Ctl ? Ctl->Count[0][1] : 0, Ctl ? Ctl->Count[1][0] : 0, Ctl ? Ctl->Count[1][1] : 0, Ctl ? Ctl->Lin[0][0].Num() : 0, Ctl ? Ctl->Lin[0][1].Num() : 0,
                Ctl ? Ctl->Lin[1][0].Num() : 0, Ctl ? Ctl->Lin[1][1].Num() : 0, Ctl && Ctl->Lin[0][0].Num() ? *Ctl->Lin[0][0][0].Name : TEXT("-"), Ctl && Ctl->Lin[1][0].Num() ? *Ctl->Lin[1][0][0].Name : TEXT("-")));
            int32 Shape = 0, Tone = 0; TArray<FString> NoText; FNvRsOpt* First = nullptr; int32 FirstList = -1, FirstIndex = -1;
            for (int32 I = 10; I <= 19; ++I) for (int32 K = 0; K < S.Lists[I].Opts.Num(); ++K)
            {
                FNvRsOpt& O = S.Lists[I].Opts[K]; if (O.Kind != 34 && O.Kind != 35) continue;
                (O.Kind == 34 ? Shape : Tone)++; if (R.Text(*O.Key).IsEmpty()) NoText.AddUnique(O.Key);
                if (!First && O.Kind == 34) { First = &O; FirstList = I; FirstIndex = K; }
            }
            Line(Shape > 0 && Tone == 12 && NoText.IsEmpty(), FString::Printf(TEXT("shape sliders %d, tone sliders %d in lists 10..19; labels with no game setting: [%s]"), Shape, Tone, *FString::Join(NoText, TEXT(", "))));
            if (First)
            {
                const TArray<uint8> Before = G.PlayerLook.Sym; const int32 Ctl0 = int32(First->Form), To = FMath::Min(First->Value + 10, First->Hi);
                S.Active = FirstList; NvChar::RaceSlide(G, FirstIndex, To);
                const float Now = Ctl ? Ctl->Value(0, Ctl0, LookCoords(G, 0)) : 0.f;
                Line(G.PlayerLook.Sym != Before, FString::Printf(TEXT("moving '%s' to %d changes the face offsets (FGGS); the control reads back %.2f (ApplyParam 0x007af770 / SetFaceCoordValue 0x00652320)"), *First->Key, To, Now));
                // drag (DoDownClick / DoStillDown 0x69): half the bar's width to the right = the value at the down click + half the range, rounded
                const int32 Base = First->Value, Half = First->Hi - First->Lo;
                NvChar::RaceDown(G, 0x69, 100.f, FirstIndex); NvChar::RaceStillDown(G, 0x69, 150.f, 100.f, FirstIndex);
                Line(First->Value == FMath::Min(Base + Half / 2 + ((Half % 2) ? 1 : 0), First->Hi), FString::Printf(TEXT("dragging the slider marker half its bar: %d -> %d (range %d..%d)"), Base, First->Value, First->Lo, First->Hi));
                S.Active = 0;
            }
            // age (case 26) and randomize (0x007b51f0) through the general controls
            Line(Ctl && Ctl->bGen && Ctl->GenTail == Ctl->GenTailWanted, FString::Printf(TEXT("si.ctl general controls read (age); the blocks after them are %lld bytes, the layout wants %lld"), Ctl ? Ctl->GenTail : 0, Ctl ? Ctl->GenTailWanted : 0));
            int32 AgeAt = INDEX_NONE, RandAt = INDEX_NONE;
            for (int32 K = 0; K < S.Lists[2].Opts.Num(); ++K) { if (S.Lists[2].Opts[K].Kind == 26) AgeAt = K; if (S.Lists[2].Opts[K].Kind == 25) RandAt = K; }
            if (Ctl && AgeAt != INDEX_NONE)
            {
                S.Active = 2; NvChar::RaceSlide(G, AgeAt, 10);
                const float Age = Ctl->Attr(0, 0, LookCoords(G, 0)), AgeT = Ctl->Attr(0, 1, LookCoords(G, 1));
                const int32 Want = int32(10.f * 5.550000190734863f + 9.449999809265137f);   // the game's float maths (64.9499... -> 64)
                Line(FMath::Abs(Age - float(Want)) < 0.5f, FString::Printf(TEXT("age slider at 10: geometry age %.1f (int(10 x 5.55 + 9.45) in float = %d), texture age %.1f"), Age, Want, AgeT));
            }
            if (RandAt != INDEX_NONE)
            {
                S.Active = 2; const TArray<uint8> Before = G.PlayerLook.Sym;
                NvChar::RaceClick(G, RandAt);
                const bool bAsked = S.Code == NvCharCode::Message && S.Buttons.Num() == 2;
                NvChar::MessagePick(G, 1);
                Line(bAsked && S.Code == NvCharCode::RaceSex && G.PlayerLook.Sym != Before && S.bFlag7, FString::Printf(TEXT("Randomize asks first (box with %s / %s), yes makes a new face (FGGS changed), flag 7 on"),
                    *NvRsText(G, TEXT("sNo")), *NvRsText(G, TEXT("sYes"))));
                const TArray<uint8> Second = G.PlayerLook.Sym; NvChar::RaceClick(G, RandAt);
                Line(S.Code == NvCharCode::RaceSex && G.PlayerLook.Sym != Second, TEXT("a second Randomize right after does not ask (flag 7) and makes another face"));
                S.Active = 0;
            }
        }
        {   // the face scene's lights come from the game's own file (FFaceScene, UpdatePlayerFaceScene 0x007fd6c0)
            TArray<uint8> Bytes; FString E; FNif N; const bool bRead = Reader.ReadAsset(TEXT("meshes/terminals/playerfacelights01.nif"), Bytes, E) && N.Parse(Bytes, E);
            int32 Points = 0; FString Names;
            for (const FNif::FLight& L : N.Lights) { Points += L.bPoint; Names += FString::Printf(TEXT(" %s%s%s x%.2f diffuse (%.2f, %.2f, %.2f) ambient (%.2f, %.2f, %.2f) at (%.1f, %.1f, %.1f);"), *L.Name, L.bPoint ? TEXT("") : TEXT(" [ambient light]"),
                L.bOn ? TEXT("") : TEXT(" [off]"), L.Dimmer, L.Diffuse.R, L.Diffuse.G, L.Diffuse.B, L.Ambient.R, L.Ambient.G, L.Ambient.B, L.At.X, L.At.Y, L.At.Z); }
            Line(bRead && N.Lights.Num() == 4 && Points == 3, FString::Printf(TEXT("Reflectron face lights: PlayerFaceLights01.NIF gives %d lights, %d point:%s"), N.Lights.Num(), Points, *Names));
        }
        {   // the device's lights (xRenderedMenu::Init 0x007fc970): a model with no light of its own gets the fill light and the "Omni01" screen lamp
            TArray<uint8> Bytes; FString E; FNif N; const bool bRead = Reader.ReadAsset(TEXT("meshes/terminals/nv_reflectron_ui.nif"), Bytes, E) && N.Parse(Bytes, E);
            const FNifXf* O = N.NodeAt.Find(TEXT("Omni01"));
            FString Ls; int32 Points = 0; for (const FNif::FLight& L : N.Lights) { Points += L.bPoint; Ls += FString::Printf(TEXT(" %s%s x%.2f (%.2f, %.2f, %.2f) at (%.1f, %.1f, %.1f)"), *L.Name, L.bPoint ? TEXT("") : TEXT(" ambient"), L.Dimmer, L.Diffuse.R, L.Diffuse.G, L.Diffuse.B, L.At.X, L.At.Y, L.At.Z); }
            Line(bRead && N.Lights.Num() == 3 && O, FString::Printf(TEXT("Reflectron device lights: NV_reflectron_UI.NIF has 3 lights of its own (%d point), so the game adds no fill light and no Omni01 lamp:%s"), Points, *Ls));
            if (const FNifShape* Sc = N.Shapes.FindByPredicate([](const FNifShape& X) { return X.Name.StartsWith(TEXT("Screen")); }))
            {   // the Screen shape's own size and UV range: what the menu picture is stretched over
                FBox3f B(ForceInit); FBox2f Uv(ForceInit); for (const FVector3f& V : Sc->Pos) B += V; for (const FVector2f& V : Sc->UV) Uv += FVector2f(V);
                Line(B.IsValid != 0, FString::Printf(TEXT("Reflectron screen shape: size (%.3f, %.3f, %.3f), UV (%.3f, %.3f) to (%.3f, %.3f)"), B.GetSize().X, B.GetSize().Y, B.GetSize().Z, Uv.Min.X, Uv.Min.Y, Uv.Max.X, Uv.Max.Y));
            }
        }
        {   // zoom (UpdateZoomAndScroll 0x007ae420): a wheel notch over tile 1 moves the wanted zoom by 0.125; the zoom eases there over the frames
            FNvTile* Z = R.ById(1);
            Report += FString::Printf(TEXT("  zoom tile (id 1): '%s' target %g visible %g, %g x %g; start zoom %.3f\n"), Z ? *Z->Name : TEXT("none"), Z ? Z->GetFloat(NvT::Target) : 0.f, Z ? Z->GetFloat(NvT::Visible, 1.f) : 0.f, Z ? Z->GetFloat(NvT::Width) : 0.f, Z ? Z->GetFloat(NvT::Height) : 0.f, S.ZoomCurrent);
            const float Z0 = S.ZoomCurrent; NvChar::RaceWheel(G, true, true);
            const float Want = S.ZoomDesired; int32 Frames = 0;
            while (S.ZoomCurrent != Want && Frames < 600) { NvChar::RaceZoomTick(G, 1000.0 / 60.0); ++Frames; }
            Line(FMath::IsNearlyEqual(Want, FMath::Max(0.f, Z0 - 0.125f)) && S.ZoomCurrent == Want && Frames > 1, FString::Printf(TEXT("Reflectron zoom: wheel up over tile 1 wants %.3f (was %.3f), reached in %d frames at 60 fps"), Want, Z0, Frames));
            NvChar::RaceWheel(G, false, true); while (S.ZoomCurrent != S.ZoomDesired && Frames < 1200) { NvChar::RaceZoomTick(G, 1000.0 / 60.0); ++Frames; }
            Line(FMath::IsNearlyEqual(S.ZoomCurrent, Z0), FString::Printf(TEXT("Reflectron zoom: wheel down goes back to %.3f"), S.ZoomCurrent));
            // turn (DoDownClick 0x007ae1b0 / DoStillDown 0x007ae240 / RotatePlayer 0x007b1970): a drag of a quarter of tile 1's width turns the body a quarter turn
            const float T0 = S.Turn, W = Z ? Z->GetFloat(NvT::Width) : 0.f;
            NvChar::RaceDown(G, 1, 100.f); NvChar::RaceStillDown(G, 1, 100.f + W / 4.f, W);
            float Want2 = T0 - UE_HALF_PI; if (Want2 < 0.f) Want2 += UE_TWO_PI;
            Line(W > 0.f && FMath::IsNearlyEqual(S.Turn, Want2, 1e-4f), FString::Printf(TEXT("Reflectron turn: start %.4f rad (pi - 0.5236), a drag of width / 4 gives %.4f (want %.4f)"), T0, S.Turn, Want2));
            S.Turn = T0;
        }
        {
            auto Dump = [&](const TCHAR* Label, FNvTile* T) { if (T) Report += FString::Printf(TEXT("  %s: visible %g alpha %g brightness %g x %g y %g w %g h %g font %g string '%s'\n"), Label, T->GetFloat(NvT::Visible, 1.f), T->GetFloat(NvT::Alpha, 255.f), T->GetFloat(NvT::Brightness, 255.f), T->GetFloat(NvT::X), T->GetFloat(NvT::Y), T->GetFloat(NvT::Width), T->GetFloat(NvT::Height), T->GetFloat(NvT::Font), *T->GetString(NvT::String)); };
            FNvTile* B = R.ById(5); Dump(TEXT("panel"), R.ById(0)); Dump(TEXT("next button"), B); Dump(TEXT("its text"), B ? B->FindChildByName(TEXT("button_text")) : nullptr);
            for (FNvTile* Up = B ? B->Parent : nullptr; Up; Up = Up->Parent) Report += FString::Printf(TEXT("    parent '%s' visible %g x %g y %g\n"), *Up->Name, Up->GetFloat(NvT::Visible, 1.f), Up->GetFloat(NvT::X), Up->GetFloat(NvT::Y));
            Report += FString::Printf(TEXT("  font 5 loaded: %d; screen %g x %g\n"), FNvFonts::Get().Font(5) != nullptr, R.Menu.ScreenW(), R.Menu.ScreenH());
        }
        // the lists: rows of the active list only; a click on a row of another list does nothing
        auto RowOfKind = [&](FNvCharUi& U, int32 Kind) -> FNvTile*
        {
            for (int32 I = 0; I < U.Rows.Num(); ++I) { const int32 L = int32(U.RowData[I] >> 16), J = int32(U.RowData[I] & 0xFFFF); if (L == S.Active && S.Lists[L].Opts.IsValidIndex(J) && S.Lists[L].Opts[J].Kind == Kind) return U.Rows[I]; }
            return nullptr;
        };
        auto Seen = [&](FNvTile* T) { return T && T->GetFloat(NvT::Visible, 1.f) != 0.f; };
        int32 Races = S.Lists.Num() > 1 ? S.Lists[1].Opts.Num() : 0;
        Report += FString::Printf(TEXT("  lists: %d; playable races %d, head parts %d, presets of the start race/sex %d; player race %08X female %d hair %08X eyes %08X\n"),
            S.Lists.Num(), Races, S.Lists.Num() > 7 ? S.Lists[7].Opts.Num() : 0, S.Presets.Num(), uint32(G.PlayerLook.Race), G.PlayerLook.bFemale, uint32(G.PlayerLook.Hair), uint32(G.PlayerLook.Eyes));
        Line(S.Lists.Num() == 20 && Races > 0 && G.PlayerLook.bSet, TEXT("Reflectron: 20 option lists (SetupRaceMenu); the race list holds the playable races; the player's look starts from NPC_ 0x7"));
        Line(Seen(RowOfKind(R, 21)) && Seen(RowOfKind(R, 22)) && !Seen(R.ById(4)) && Seen(R.ById(5)), TEXT("list 1 (sex) shows Male and Female; no back button; a next button"));
        R.Click(RowOfKind(R, G.PlayerLook.bFemale ? 21 : 22));
        const bool bFem = G.PlayerLook.bFemale; FNvCharUi R2; Ui(R2);
        Line(S.Code == NvCharCode::RaceSex, FString::Printf(TEXT("a click on the other sex changes the player (female now %d), presets %d, face from preset 1"), bFem, S.Presets.Num()));
        R2.Click(RowOfKind(R2, bFem ? 21 : 22)); FNvCharUi R3; Ui(R3);               // back to the start sex
        R3.Click(R3.ById(5)); Line(S.Active == 1, TEXT("next: list 2 (race)"));
        R3.Click(R3.ById(5)); Line(S.Active == 2, TEXT("next: list 3 (face)"));
        R3.Click(R3.ById(5)); Line(S.Active == 3, TEXT("next: list 4 (hair)"));
        R3.Click(RowOfKind(R3, 5)); FNvCharUi R4; Ui(R4);
        const int32 Hairs = S.Lists[5].Opts.Num();
        Line(S.Active == 5 && Hairs > 0, FString::Printf(TEXT("Hair Style > opens the hair list: %d styles for this race and sex"), Hairs));
        if (Hairs > 1) { const int64 Was = G.PlayerLook.Hair; FNvTile* Other = nullptr; for (int32 I = 0; I < R4.Rows.Num() && !Other; ++I) { const int32 L = int32(R4.RowData[I] >> 16), J = int32(R4.RowData[I] & 0xFFFF); if (L == 5 && S.Lists[5].Opts[J].Form != Was) Other = R4.Rows[I]; }
            R4.Click(Other); Line(G.PlayerLook.Hair != Was, FString::Printf(TEXT("a click on another style sets the hair %08X -> %08X"), uint32(Was), uint32(G.PlayerLook.Hair))); }
        R4.Click(R4.ById(4)); Line(S.Active == 3, TEXT("back: the hair list returns to list 4"));
        R4.Click(R4.ById(5));
        Line(S.Code == NvCharCode::Message && S.Buttons.Num() == 2, FString::Printf(TEXT("next on the last list asks '%s'"), *S.Text));
        { FNvCharUi M; Ui(M); M.Click(M.Rows.IsValidIndex(1) ? M.Rows[1] : nullptr); }
        Line(S.Code == NvCharCode::RaceSex, TEXT("No: back in the Reflectron"));
        { FNvCharUi R5; Ui(R5); R5.Click(R5.ById(5)); FNvCharUi M; Ui(M); M.Click(M.Rows.IsValidIndex(0) ? M.Rows[0] : nullptr); }
        Line(S.Code == 0, TEXT("Yes: the Reflectron closes"));
    }

    Report += TEXT("\n== 2. The opening run by the game's own scripts ==\nThe player's own moves are done by the check and named on each line; no quest stage is set by the check.\n");
    {
        if (!G.StartNewGame(Error)) { Report += Error; return false; }
        const int64 Quest = G.FormByEditorId(TEXT("QUST"), TEXT("VCG01")), Doc = 0x00104C0F;
        auto RefOf = [&](const TCHAR* Edid) { int64 Id = G.FormByEditorId(TEXT("REFR"), Edid); if (!Id) Id = G.FormByEditorId(TEXT("ACHR"), Edid); Report += FString::Printf(TEXT("  %s = %08X\n"), Edid, uint32(Id)); return Id; };
        const int64 Vigor = RefOf(TEXT("VCG01VigorTesterREF"));
        int64 VigorTrigger = 0;       // the trigger's reference has no editor id: it is the reference of base VCG01VigorTesterTrigger in the Vigor Tester's cell
        { const int64 Base = G.FormByEditorId(TEXT("ACTI"), TEXT("VCG01VigorTesterTrigger")); for (int64 R : G.CellRefs(G.Ref(Vigor).Cell)) if (Base && G.Ref(R).Base == Base) VigorTrigger = R; Report += FString::Printf(TEXT("  Vigor Tester trigger (base %08X) = %08X\n"), uint32(Base), uint32(VigorTrigger)); }
        const int64 CouchTrigger = RefOf(TEXT("VCG01DocMitchellCouchTriggerREF")),
            ChairTrigger = RefOf(TEXT("VCG01DocMitchellChairTriggerREF")), Couch = RefOf(TEXT("DocMitchellCouchREF")), Chair = RefOf(TEXT("DocMitchellChairREF"));
        G.SetActiveRefs(TSet<int64>{ Doc, VigorTrigger, Vigor, CouchTrigger, ChairTrigger, Couch, Chair });
        FVector BodyCentre, BodyHalf; float BodyRadius = 0, BodyHeight = 0; NvActorBounds(Reader, NvPlayerBase, BodyCentre, BodyHalf, BodyRadius, BodyHeight);   // the player's controller capsule, to stand it inside a trigger box
        TArray<int32> Order; int32 LastStage = -1, NameFrames = 0, RaceFrames = 0, Idle = 0; float T = 0; bool bWalked = false, bUsed = false, bSat = false, bDocSat = false; FString Stages; int32 Gaps = 0, Fired0 = 0;
        TMap<FString, int32> TriggerRuns;      // the trigger events the game itself raised (UNvGame::TickTriggers), by trigger and block
        auto Note = [&](const FString& What) { Report += FString::Printf(TEXT("  t=%6.1f stage %3d  %s\n"), T, G.Script.Quest(Quest).CurrentStage, *What); Idle = 0; };
        for (int32 Frame = 0; Frame < 60 * 600 && Idle < 60 * 90; ++Frame, ++Idle)
        {
            G.Advance(1.f / 60.f); T += 1.f / 60.f;
            const int32 Stage = G.Script.Quest(Quest).CurrentStage;
            if (Stage != LastStage) { LastStage = Stage; Idle = 0; Stages += FString::Printf(TEXT("%d@%.0fs "), Stage, T); }
            NvScr::FQuestState& Q = G.Script.Quest(Quest);
            if (Stage == 55 && !bWalked)
            {   // the player's move: stand in the trigger box. The game's own trigger test raises OnTriggerEnter (UNvGame::TickTriggers)
                bWalked = true; const FNvRefState Tr = G.Ref(VigorTrigger);
                G.SetPos(NvPlayerRef, Tr.Cell, Tr.World, Tr.Pos - FVector(0, 0, BodyHeight * 0.5), FVector::ZeroVector);
                Note(FString::Printf(TEXT("the check walks the player into the Vigor Tester trigger box (%s)"), G.IsTrigger(VigorTrigger) ? TEXT("a trigger volume") : TEXT("NOT a trigger volume")));
            }
            for (; Fired0 < G.TriggerFired.Num(); ++Fired0)
            {
                const FNvTriggerFired& F = G.TriggerFired[Fired0];
                const TCHAR* Bn = F.Block == NvScr::BlockOnTriggerEnter ? TEXT("OnTriggerEnter") : F.Block == NvScr::BlockOnTriggerLeave ? TEXT("OnTriggerLeave") : TEXT("OnTrigger");
                const FString Key = FString::Printf(TEXT("%08X %s %s"), uint32(F.Trigger), Bn, F.Actor == NvPlayerRef ? TEXT("player") : F.Actor == Doc ? TEXT("Doc") : TEXT("other"));
                if (!TriggerRuns.Contains(Key)) Note(FString::Printf(TEXT("the game raised %s"), *Key));
                ++TriggerRuns.FindOrAdd(Key);
            }
            if (G.TriggerFired.Num() >= 200) { G.TriggerFired.Reset(); Fired0 = 0; }
            if (Stage == 60 && (Q.Objectives.FindRef(30) & 1) && !bUsed && !S.Code) { bUsed = true; Note(TEXT("the check activates the Vigor Tester")); G.Activate(Vigor, NvPlayerRef); }
            if ((Q.Objectives.FindRef(40) & 1) && !bSat)
            {   // the player's move: activate the couch. Sitting is the game's own furniture path (UNvGame::Activate -> NvUseFurniture); the couch and chair triggers are raised by the trigger test
                bSat = true; const bool bDid = G.Activate(Couch, NvPlayerRef);
                Note(FString::Printf(TEXT("the check activates Doc's couch: %s"), bDid ? TEXT("the player sits down") : TEXT("FAILED, the player is not seated")));
                if (!bDid) ++Gaps;
            }
            if (!bDocSat && G.Ref(Doc).FurnitureRef == Chair && G.Ref(Doc).SitSleepState == 4) { bDocSat = true; Note(FString::Printf(TEXT("Doc walked to his chair by package %08X and is seated (no help from the check)"), uint32(G.Ref(Doc).CurrentPackage))); }
            {   // Doc's walks, as they happen
                static int64 LastPkg = 0; static bool bWasMoving = false; const FNvRefState& D = G.Ref(Doc);
                if (D.CurrentPackage != LastPkg)
                {
                    LastPkg = D.CurrentPackage; TArray<int32> Steps; const int32 Index = NvPackageProcedures(G, LastPkg, Steps); FString List; for (int32 C : Steps) List += FString::Printf(TEXT("%d "), C);
                    Note(FString::Printf(TEXT("Doc's package is now %08X (procedure list %d: %s)"), uint32(LastPkg), Index, Index == -2 ? TEXT("not built: he stays") : *List));
                }
                const bool bMoving = !D.MoveVel.IsZero();
                if (bMoving != bWasMoving) { bWasMoving = bMoving; Note(FString::Printf(TEXT("Doc %s at %s"), bMoving ? TEXT("starts to walk") : TEXT("stops"), *D.Pos.ToString())); }
            }
            if (G.PendingMenuRequest == 9 && (G.MenuModeCode == 0 || G.MenuModeCode == 1009)) { G.PendingMenuRequest = 0; G.MenuModeCode = 1051; NameFrames = 30; Order.Add(1051); Note(TEXT("name entry asked for (queue type 9): the check types a name")); }
            if (G.MenuModeCode == 1051 && --NameFrames <= 0) { NvFinishPlayerName(G, TEXT("Check")); G.MenuModeCode = 0; }
            // message boxes (1001) are listed on their own: the pre-order pack quests' MESG records carry the box flag (Cmd_ShowMessage_Execute 0x005b4630)
            if (S.Code && S.Code != NvCharCode::Message && (Order.IsEmpty() || Order.Last() != S.Code)) Order.Add(S.Code);
            switch (S.Code)
            {
            case NvCharCode::Message: Note(FString::Printf(TEXT("message box '%s' buttons [%s]: the check picks the first shown"), *S.Text.Left(60), *FString::Join(S.Buttons, TEXT(" | ")))); NvChar::MessagePick(G, FMath::Max(0, S.Buttons.IndexOfByPredicate([](const FString& B) { return !B.IsEmpty(); }))); break;
            case NvCharCode::RaceSex: if (++RaceFrames == 1) Note(TEXT("Reflectron open (menu 1036)")); else if (RaceFrames > 30) { NvChar::RaceDone(G); Note(TEXT("the check clicks its next button")); RaceFrames = 0; } break;
            case NvCharCode::LoveTester:
                for (int32 Av : { int32(NvAv::Intelligence), int32(NvAv::Luck) }) for (int32 I = 0; I < 10 && NvChar::LoveUsed(G) < S.Available; ++I) NvChar::LoveClick(G, NvChar::ELoveClick::Increase, Av);
                Note(FString::Printf(TEXT("Vigor Tester open (menu 1074, %d points): the check gives every point, SPECIAL %s, and clicks All Done"), S.Available, *Special())); NvChar::LoveClick(G, NvChar::ELoveClick::AllDone, -1); break;
            case NvCharCode::CharGen:
                for (int32 I = 0; I < S.Skills.Num() && S.Used < S.MaxPoints; ++I) NvChar::TagToggle(G, S.Skills[I]);
                Note(FString::Printf(TEXT("tag skills open (menu 1048, %d to pick): the check tags the first %d rows and clicks done"), S.MaxPoints, S.Used)); NvChar::TagDone(G); break;
            case NvCharCode::Trait:
                if (S.Traits.Num()) NvChar::TraitToggle(G, S.Traits[0]);
                Note(FString::Printf(TEXT("traits open (menu 1084, %d offered): the check picks the first and clicks done"), S.Traits.Num())); NvChar::TraitDone(G); break;
            }
            if (FNvConversation* C = NvActiveConversation(G))
            {
                if (C->State() == ENvDlgState::Choosing && C->Topics().Num()) { Note(FString::Printf(TEXT("conversation: the check picks topic 1 of %d ('%s')"), C->Topics().Num(), *C->Topics()[0].Display().Left(50))); C->Choose(0); }
                else if (!C->Continue()) NvEndConversation(G);
            }
        }
        FString Seen; for (int32 C : Order) Seen += FString::Printf(TEXT("%d "), C);
        Report += FString::Printf(TEXT("  stages: %s\n  Doc furniture %08X package %08X; last messages: %s\n"), *Stages, uint32(G.Ref(Doc).FurnitureRef), uint32(G.Ref(Doc).CurrentPackage), *FString::Join(G.MessageLog, TEXT(" | ")).Right(300));
        Report += FString::Printf(TEXT("  run ended at t=%.1f, stage %d. Screens in the order they opened: %s\n"), T, LastStage, *Seen);
        // No VCG01 message box in the opening: stage 17 (VCG01ChooseSexMessage) is never set. The line after the name (INFO 00104BF3) sets stage 25, so sex is chosen in the Reflectron.
        // Message boxes from other quests (the pre-order packs) are shown by the 'message box' lines above, not in this order.
        const TArray<int32> Want = { 1051, 1036, 1074, 1048, 1084 };
        Line(Order == Want, TEXT("script order: name 1051, Reflectron 1036, Vigor Tester 1074, tag skills 1048, traits 1084"));
        FString Runs; for (const TPair<FString, int32>& K : TriggerRuns) Runs += FString::Printf(TEXT("%s x%d; "), *K.Key, K.Value);
        Report += FString::Printf(TEXT("  trigger events raised by the game's own trigger test: %s\n"), *Runs);
        Line(Gaps == 0 && bWalked && bSat && bDocSat && LastStage >= 110, FString::Printf(TEXT("stand-ins: %d. The trigger volumes, Doc's walk to his chair and the player's seat are the game's own mechanisms; the run reached stage %d"), Gaps, LastStage));
        Report += FString::Printf(TEXT("  after the run:name '%s', SPECIAL %s, tag skills %d, traits %d, VM errors %d\n"), *G.PlayerName, *Special(), G.TagSkills.Num(), G.Player().Perks.Num(), G.RunLog.Errors.Num());
    }
    return bOk;
}
static FNvCheck GCharGenCheck(TEXT("CharGen"), &CharGenCheck);
}
