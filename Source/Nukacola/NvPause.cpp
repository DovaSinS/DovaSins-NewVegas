// The game's start menu (StartMenu, class 1013, menus/options/start_menu.xml): the main menu and the in-game pause menu.
// Logic ported from src/fallout/interface/menus/startmenu.cpp; the tiles come from the game's own XML and are painted by FNvHud.
#include "NvPlayer.h"
#include "NvDialogue.h"
#include "NvGame.h"
#include "NvMenu.h"
#include "NvSound.h"
#include "NvWorld.h"
#include "NifFile.h"
#include "Misc/FileHelper.h"
#include "Slate/SceneViewport.h"
#include "Widgets/SOverlay.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "HAL/IConsoleManager.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "NewVegasReader.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Widgets/SCompoundWidget.h"

namespace
{
// Saves are our own files (by design): Saved/NvSaves/*.nvsave, written by UNvGame::SaveGame (NvGame.cpp), not the game's <saves>\*.fos.
static FNvUnproven U_SaveList(TEXT("Player"), TEXT("start menu save / load list: what is left out"), TEXT("todo: 0x007d3c70 SaveModeOperations::UpdateSaveList: built: the list, [NEW SAVE] n/1000, #number + location rows, Overwrite / Load confirm, Saving... then close after 3 s (StartMenu_SaveLoadIdle 0x007d5af0). Left out: screenshots (StartMenu_SetSaveGameScreenshot), Delete (reason 4), autosave / quicksave rows and Save On Rest / Wait / Travel, the 1000-save limit, the missing-plugin test on load. Fix left: the failed-save box shows as a HUD message (DoSave), the play-time stamp on load."));
static FNvUnproven U_CanSave(TEXT("Player"), TEXT("Save button: when saving is allowed"), TEXT("todo: 0x0093a740 PlayerCharacter_GetUnderAIControl: CanSave 0x00850fe0 is ported but for two details: 'under AI control' is the player's four bytes +0x798..+0x79b (here: a script package on the player), and a message box (menu 1001) with no visible buttons does not block the save (here any menu under the start menu blocks it)"));
static FNvUnproven U_StartNif(TEXT("Player"), TEXT("pause menu 3D background"), TEXT("todo: 0x007cbaf0 StartMenu__Create: start_menu.xml pause_background is a <nif> (Interface\\PauseScreen\\PauseScreen01.NIF, scaled 1.3333 by StartMenu__Create); the menu painter draws no nif tiles"));
static FNvUnproven U_StartPending(TEXT("Player"), TEXT("start menu buttons not ported yet"), TEXT("todo: 0x007d0d40 StartMenu_ChooseGameplay: startmenu.cpp: New / Save / Load / Help / Credits / Downloads / Quit, the confirm box and the four settings lists (StartMenu_ChooseGameplay 0x007d0d40 ...) are listed and drawn; picking one logs NV_STARTMENU ... not ported yet"));

// ================================================================================================================================
// The option table: StartMenu_CreateMenuElements 0x007cc6e0 (staging/blk_007c0000_od.cpp line 1863). Names: the exe's Setting ctors.
// Flags: 1 = main menu list, 2 = in-game list, 4 = the settings list (m_kSecondOptionListBox); higher bits are confirm-box buttons.
// ================================================================================================================================
enum class ENvStart : uint8 { Continue, New, Save, Load, Settings, Help, Credits, Downloads, Quit, Gameplay, Display, Audio, Controls, MainMenu, ExitGame, Cancel, ConfirmLoad, ConfirmSave, ContinueLast, ConfirmNew };
struct FNvStartOpt { const TCHAR* Gmst; ENvStart Act; int32 Flags; };
const FNvStartOpt GStartOpts[] = {
    { TEXT("sContinue"), ENvStart::Continue, 3 },   // StartMenu_ChooseContinue_OOS_Callback 0x007d0440
    { TEXT("sNew"), ENvStart::New, 1 },             // StartMenu_ChooseNew 0x007d0490
    { TEXT("sSave"), ENvStart::Save, 2 },           // StartMenu_ChooseSave 0x007d06c0
    { TEXT("sLoad"), ENvStart::Load, 3 },           // StartMenu_ChooseLoad 0x007d0680
    { TEXT("sSettings"), ENvStart::Settings, 3 },   // StartMenu_ChooseSettings 0x007d0700
    { TEXT("sHelp"), ENvStart::Help, 2 },           // ShowSelectedMenuMessage 0x007d0770
    { TEXT("sCrew"), ENvStart::Credits, 1 },        // StartMenu_ChooseCrew 0x007d04d0
    { TEXT("sDownloads"), ENvStart::Downloads, 1 }, // PopulateFileList 0x007d0550
    { TEXT("sQuit"), ENvStart::Quit, 3 },           // StartMenu_ChooseQuit 0x007d0a10
    { TEXT("sGameplay"), ENvStart::Gameplay, 4 },   // StartMenu_ChooseGameplay 0x007d0d40
    { TEXT("sDisplay"), ENvStart::Display, 4 },     // StartMenu_ChooseDisplay 0x007d0d70
    { TEXT("sAudio"), ENvStart::Audio, 4 },         // StartMenu_ChooseAudio 0x007d0dc0
    { TEXT("sControls"), ENvStart::Controls, 4 },   // StartMenu_ChooseControls 0x007d0df0
    { TEXT("sYes"), ENvStart::ConfirmNew, 0x80 },             // StartCharacterGeneration 0x007d32b0 (confirm box: new game)
    { TEXT("sYes"), ENvStart::ContinueLast, 0x100 },          // HandleSaveLoadMenuAction 0x007d3190 (confirm box: continue from the last save)
    { TEXT("sYes"), ENvStart::ConfirmLoad, 0x200 },           // StartMenu_ConfirmLoadGame 0x007d3470 (confirm box)
    { TEXT("sYes"), ENvStart::ConfirmSave, 0x400 },           // StartMenu_ConfirmSaveGame 0x007d35c0
    { TEXT("sNo"), ENvStart::Cancel, 0xf80 },                 // HandleBackAction 0x007d0e40 (3968)
    { TEXT("sMainMenu"), ENvStart::MainMenu, 0x2000 },        // StartMenu_ChooseMainMenu 0x007d0a70 (confirm box)
    { TEXT("sExitGameAffirm"), ENvStart::ExitGame, 0x3000 },  // MenuButton_ConfirmExitGame 0x007d0bf0
    { TEXT("sCancel"), ENvStart::Cancel, 0x3000 },            // HandleBackAction 0x007d0e40
};
// The engine default text of each string (a plugin GMST wins, FNvHud::GameString). src: the exe's Setting ctors
// (generated/global_object_initializers.cpp g_<address>(arg0 name, arg1 value), values read from FalloutNV.exe at arg1).
struct FNvStartText { const TCHAR* Name; const TCHAR* V; };
const FNvStartText GStartText[] = {
    { TEXT("sContinue"), TEXT("Continue") },   // g_011d3564
    { TEXT("sNew"), TEXT("New") },             // g_011d216c
    { TEXT("sSave"), TEXT("Save") },           // g_011d3b8c
    { TEXT("sLoad"), TEXT("Load") },           // g_011d4888
    { TEXT("sSettings"), TEXT("Settings") },   // g_011d1fe0
    { TEXT("sHelp"), TEXT("Help") },           // g_011d2580
    { TEXT("sCrew"), TEXT("Credits") },        // g_011d46b4
    { TEXT("sDownloads"), TEXT("Downloadable Content") },   // g_011d433c
    { TEXT("sQuit"), TEXT("Quit") },           // g_011d42e8
    { TEXT("sGameplay"), TEXT("Gameplay") },   // g_011d3d90
    { TEXT("sDisplay"), TEXT("Display") },     // g_011d375c
    { TEXT("sAudio"), TEXT("Audio") },         // g_011d219c
    { TEXT("sControls"), TEXT("Controls") },   // g_011d1f50
    { TEXT("sPressStart"), TEXT("Press START") },   // g_011d2eec
    { TEXT("sConfirmWarning"), TEXT("Warning: anything since your last save is lost.") },   // g_011d48a0
    { TEXT("sDevice"), TEXT("Device") },       // g_011d2070
    { TEXT("sBack"), TEXT("Back") },           // g_011d1fec
    { TEXT("sConfirmQuit"), TEXT("Quit now?") },   // g_011d3984
    { TEXT("sOldDownloadsAvailable"), TEXT("View Available Content") },   // g_011d3ad4 (exe strings 0x0105e8e8 / 0x0105e900)
    { TEXT("sMainMenu"), TEXT("Main Menu") },  // g_011d2730
    { TEXT("sExitGameAffirm"), TEXT("Exit Game") },   // g_011d1e84
    { TEXT("sCancel"), TEXT("Cancel") },       // g_011d29f4
    // the user options (StartMenu_CreateMenuElements 0x007cc6e0), same source
    { TEXT("sKillCamMode"), TEXT("Kill Cam Mode") }, { TEXT("sHardcore"), TEXT("Hardcore Mode") }, { TEXT("sDifficulty"), TEXT("Difficulty") },   // g_011d366c, g_011d1d78, g_011d1e30
    { TEXT("sSaveOnRest"), TEXT("Save On Rest") }, { TEXT("sSaveOnWait"), TEXT("Save On Wait") }, { TEXT("sSaveOnTravel"), TEXT("Save On Travel") },   // g_011d4a20, g_011d3bec, g_011d3a50
    { TEXT("sTrueIronSights"), TEXT("True Iron Sights") }, { TEXT("sBrightness"), TEXT("Brightness") }, { TEXT("sHUDOpacity"), TEXT("HUD Opacity") },   // g_011d3ef8, g_011d2520, g_011d2f34
    { TEXT("sHUDColor"), TEXT("HUD Color") }, { TEXT("sPipboyColor"), TEXT("Pip-Boy Color") }, { TEXT("sTextureSize"), TEXT("Texture Size") },   // g_011d2940, g_011d23c4, g_011d21f0
    { TEXT("sActorFade"), TEXT("Actor Fade") }, { TEXT("sItemFade"), TEXT("Item Fade") }, { TEXT("sObjectFade"), TEXT("Object Fade") },   // g_011d4e40, g_011d22bc, g_011d31b0
    { TEXT("sGrassFade"), TEXT("Grass Fade") }, { TEXT("sShadowFade"), TEXT("Shadow Fade") }, { TEXT("sLightFade"), TEXT("Light Fade") },   // g_011d3b98, g_011d2610, g_011d34d4
    { TEXT("sSpecularityFade"), TEXT("Specularity Fade") }, { TEXT("sObjectLODFade"), TEXT("Object LOD Fade") }, { TEXT("sTreeLODFade"), TEXT("Tree LOD Fade") },   // g_011d2484, g_011d2bec, g_011d2afc
    { TEXT("sCrosshair"), TEXT("Crosshair") }, { TEXT("sDialogSubtitles"), TEXT("Dialog Subtitles") }, { TEXT("sGeneralSubtitles"), TEXT("General Subtitles") },   // g_011d28f8, g_011d2e5c, g_011d3c28
    { TEXT("sMasterVolume"), TEXT("Master") }, { TEXT("sMusicVolume"), TEXT("Music") }, { TEXT("sFootstepsVolume"), TEXT("Footstep") },   // g_011d2e8c, g_011d3054, g_011d4abc
    { TEXT("sVoiceVolume"), TEXT("Voice") }, { TEXT("sEffectsVolume"), TEXT("Effects") }, { TEXT("sRadioVolume"), TEXT("Radio") },   // g_011d24e4, g_011d399c, g_011d1dc0
    { TEXT("sCameraPitch"), TEXT("Invert Y") }, { TEXT("sMouseSensitivity"), TEXT("Mouse Sensitivity") }, { TEXT("sDisableXBoxController"), TEXT("360 Controller") },   // g_011d4648, g_011d25c8, g_011d49fc
    { TEXT("sRumble"), TEXT("Vibration") }, { TEXT("sActionMapping"), TEXT("Action Mapping") }, { TEXT("sDefaults"), TEXT("Defaults") },   // g_011d3750, g_011d3828, g_011d42f4
    { TEXT("sOff"), TEXT("OFF") }, { TEXT("sOn"), TEXT("ON") },                                       // g_011d258c, g_011d4dec
    // the save / load list and its boxes
    { TEXT("sYes"), TEXT("Yes") }, { TEXT("sNo"), TEXT("No") },                                       // g_011d34f8, g_011d3684
    { TEXT("sConfirmSave"), TEXT("Overwrite this game?") }, { TEXT("sConfirmLoad"), TEXT("Load this game?") },   // g_011d3294, g_011d3f28
    { TEXT("sConfirmNew"), TEXT("Start a new game?\nThis replaces your autosave.") },   // g_011d3b50 (StartMenu_ChooseNew's box text; exe string pair 0x00c5d838)
    { TEXT("sConfirmContinue"), TEXT("Continue from the last save?") },                         // g_011d2be0
    { TEXT("sNewSave"), TEXT("[NEW SAVE]") }, { TEXT("sSavesRemaining"), TEXT("saves used.") }, { TEXT("sNoSaves"), TEXT("[NO SAVES FOUND]") },   // g_011d2c4c, g_011d25d4, g_011d39f0
    { TEXT("sMenuDisplaySave"), TEXT("Save") }, { TEXT("sMenuDisplayShortXBoxSaveMessage"), TEXT("Saving...") },   // g_011d4060, g_011d4930
    { TEXT("sDelete"), TEXT("Delete") }, { TEXT("sSaveGameCorrupt"), TEXT("Corrupt") },   // g_011d29e8, g_011d46e4
    { TEXT("sDeviceRemoved"), TEXT("Save failed.") },
    { TEXT("sKillCamModeNone"), TEXT("None") }, { TEXT("sKillCamModePlayer"), TEXT("Player View") }, { TEXT("sKillCamModeCinematic"), TEXT("Cinematic") },   // g_011d4ed0, g_011d466c, g_011d4fc0
    { TEXT("sLockLevelNameVeryEasy"), TEXT("Very Easy") }, { TEXT("sLockLevelNameEasy"), TEXT("Easy") }, { TEXT("sNormal"), TEXT("Normal") },   // g_011c39e8, g_011c3a70, g_011d2fc4
    { TEXT("sLockLevelNameHard"), TEXT("Hard") }, { TEXT("sLockLevelNameVeryHard"), TEXT("Very Hard") },   // g_011c3a94, g_011c39a8
    { TEXT("sGreen"), TEXT("Green") }, { TEXT("sBlue"), TEXT("Blue") }, { TEXT("sAmber"), TEXT("AMBER") }, { TEXT("sWhite"), TEXT("WHITE") },   // g_011d4354, g_011d4630, g_011d5074, g_011d2124
    { TEXT("sLarge"), TEXT("Large") }, { TEXT("sMedium"), TEXT("Medium") }, { TEXT("sSmall"), TEXT("Small") },   // g_011d4270, g_011d2cdc, g_011d2430
};

// ================================================================================================================================
// The user options (StartMenu::UserOption, ctor FUN_007d6350 0x007d6350: name, change callback, flags, type, value count, arrow spacing, value names),
// made by StartMenu_CreateMenuElements 0x007cc6e0 into DAT_011dab50 in this order. Flags 8 Gameplay, 0x10 Display, 0x20 Audio, 0x40 Controls.
// Type 0 / 1 = lb_toggle_template (0 wraps), 2 = lb_meter_template (a slider of Count ticks). Every change callback has two modes: with
// FLAG_SAVE_OPTIONS (0x20) off it reads the setting into the option (value + default), on it writes the option into the setting.
// Setting names: the exe's Setting ctors (build/units.json g_<addr>_arg0 -> FalloutNV.exe string); range ends: the same, code defaults at arg1.
// Settings made at run time (no initializer in the index): their name strings are referenced next to their global in the exe's static initializers (g_011f6e14.. = fDefault*Volume:Audio,
// DAT_011ca450 fGrassStartFadeDistance:Grass, DAT_011c7568 / 7740 / 7598 fShadow / Light / SpecularLODStartFade:Display, DAT_011d8724 fBlockLoadDistanceLow / DAT_011d8788
// fTreeLoadDistance:TerrainManager, g_011d8ad4 / 8ae4 uHUDColor / uPipboyColor:Interface); each fade starts as a copy of its Default setting (the initializer loads it, exe bytes).
// ================================================================================================================================
static FNvUnproven U_OptVolumes(TEXT("Player"), TEXT("start menu volume rows: footsteps, music, radio"), TEXT("todo: 0x00830010 FalloutAudioMedia::PlayMedia: the six volume rows are ported (the sliders store the value and every live sound takes its group's volume again: NvAudio::Volume, flags 8 footsteps / 0x800 music / 0x100000 radio). Nothing is heard for footsteps, music and radio yet: no sound is played with those flags here (no footstep sounds, no music player: PlayMusic is partial, no radio)"));
static FNvUnproven U_OptNoEffect(TEXT("Player"), TEXT("start menu settings that change nothing yet"), TEXT("todo: 0x007cc6e0 StartMenu_CreateMenuElements: the rows read and write their setting (Saved/NvPrefs.ini) but nothing here uses it yet: Kill Cam Mode, Hardcore (UNvGame::bHardcore is set; the needs tracking is not ported), Difficulty (PlayerCharacter_SetGameDifficulty), Save On Rest / Wait / Travel, True Iron Sights, Brightness (Renderer_SetGamma), Texture Size (and its restart box), the eight fade / LOD sliders, General Subtitles"));
static FNvUnproven U_OptPending(TEXT("Player"), TEXT("start menu: Action Mapping, Defaults, controller rows"), TEXT("todo: 0x007d0c50 StartMenu_ChooseActionMap: the key remap list (HandleBindingInput 0x007d52a0) and the Defaults button (StartMenu_DoClick reason 4: ApplyConfigEntry / StartMenu_ConfirmResetToDefaults 0x007d3a30) are not ported; 360 Controller and Vibration are left out as with no pad (PopulateList: XInputGetState fails)"));
enum class ENvOptKind : uint8 { Int, Bool, Range, Keep, Color, Hardcore };   // Range: value = (High - Low) * v / (n-1) + Low (volumes 0..1; mouse 0.0005 + 0.0095 r = SyncSliderWithSetting 0x007d2eb0)
struct FNvUserOpt
{
    const TCHAR* Gmst; int32 Flags, Type, Count, Spacing; TArray<const TCHAR*> Values;
    ENvOptKind Kind; const TCHAR* Section; const TCHAR* Key; double Code;   // the setting the callback reads / writes and its code default
    double Low = 0, High = 1, Def = 0;                                      // Range / Volume: the ends and the default (code defaults of the named range settings)
    bool bSkip = false;                                                     // PopulateList leaves it out (needs a 360 pad)
};
const TArray<FNvUserOpt>& NvUserOpts()
{
    static const TArray<const TCHAR*> OnOff = { TEXT("sOff"), TEXT("sOn") };
    static const TArray<const TCHAR*> Colors = { TEXT("sGreen"), TEXT("sBlue"), TEXT("sAmber"), TEXT("sWhite") };   // sGreen / sBlue go through BSStringT_MakeUpper
    using K = ENvOptKind;
    static const TArray<FNvUserOpt> T = {
        // Gameplay (8)
        { TEXT("sKillCamMode"), 8, 0, 3, 0x55, { TEXT("sKillCamModeNone"), TEXT("sKillCamModePlayer"), TEXT("sKillCamModeCinematic") }, K::Int, TEXT("GamePlay"), TEXT("iKillCamera"), 2 },   // SettingsMenu_ToggleKillCamMode 0x007d1260 (exe: g_011e087c iKillCamera, code 2)
        { TEXT("sHardcore"), 8, 0, 2, 0, OnOff, K::Hardcore, TEXT("GamePlay"), TEXT("bHardcore"), 0 },                             // SettingsMenu_ToggleHardcore 0x007d13a0 (the player's flag, default 0)
        { TEXT("sDifficulty"), 8, 0, 5, 0x55, { TEXT("sLockLevelNameVeryEasy"), TEXT("sLockLevelNameEasy"), TEXT("sNormal"), TEXT("sLockLevelNameHard"), TEXT("sLockLevelNameVeryHard") }, K::Int, TEXT("GamePlay"), TEXT("iDifficulty"), 2 },   // SettingsMenu_Difficulty 0x007d11d0 (g_011e0940, default 2)
        { TEXT("sSaveOnRest"), 8, 0, 2, 0, OnOff, K::Bool, TEXT("GamePlay"), TEXT("bSaveOnRest"), 1 },        // 0x007d1510 g_011d89f0, default 1
        { TEXT("sSaveOnWait"), 8, 0, 2, 0, OnOff, K::Bool, TEXT("GamePlay"), TEXT("bSaveOnWait"), 1 },        // 0x007d1570 g_011d8974
        { TEXT("sSaveOnTravel"), 8, 0, 2, 0, OnOff, K::Bool, TEXT("GamePlay"), TEXT("bSaveOnTravel"), 1 },    // 0x007d15d0 g_011d8980 (exe bytes)
        { TEXT("sTrueIronSights"), 8, 0, 2, 0, OnOff, K::Bool, TEXT("GamePlay"), TEXT("bTrueIronSights"), 1 },// 0x007d16f0 g_011d898c (exe bytes)
        // Display (0x10)
        { TEXT("sBrightness"), 0x10, 2, 16, 0, {}, K::Range, TEXT("Display"), TEXT("fGamma"), 1.0, 1.4, 0.6, 1.0 },   // SettingsMenu_Brightness 0x007d19c0: fGammaMin 1.4 .. fGammaMax 0.6, default 1.0; the gamma itself: Fallout_default.ini [Display] fGamma
        { TEXT("sHUDOpacity"), 0x10, 2, 16, 0, {}, K::Range, TEXT("Interface"), TEXT("fHudOpacity"), 1.0, 0.0, 1.0, 1.0 },   // SettingsMenu_HUDOpacity 0x007d1750: v / (n-1), default 1
        { TEXT("sHUDColor"), 0x10, 0, 4, 0x37, Colors, K::Color, TEXT("Interface"), TEXT("uHUDColor"), 2 },    // UpdateColorSlotIndex 0x007d1840: default index 2
        { TEXT("sPipboyColor"), 0x10, 0, 4, 0x37, Colors, K::Color, TEXT("Interface"), TEXT("uPipboyColor"), 2 },   // ApplyOrSyncColorSlot 0x007d1900
        { TEXT("sTextureSize"), 0x10, 0, 3, 0x37, { TEXT("sLarge"), TEXT("sMedium"), TEXT("sSmall") }, K::Int, TEXT("Display"), TEXT("iTexMipMapSkip"), 0 },   // SettingsMenu_TextureSize 0x007d1b40 (g_011c779c, default 0)
        { TEXT("sActorFade"), 0x10, 2, 16, 0, {}, K::Range, TEXT("LOD"), TEXT("fLODFadeOutMultActors"), 2.5, 2.0, 15.0, 6.5 },   // SyncOptionWithSettings 0x007d1bb0: fActorLODMin / Max / Default
        { TEXT("sItemFade"), 0x10, 2, 16, 0, {}, K::Range, TEXT("LOD"), TEXT("fLODFadeOutMultItems"), 3.0, 1.0, 15.0, 2.0 },     // SettingsMenu_ItemFade 0x007d1d10: fItemLODMin / Max / Default
        { TEXT("sObjectFade"), 0x10, 2, 16, 0, {}, K::Range, TEXT("LOD"), TEXT("fLODFadeOutMultObjects"), 5.0, 1.0, 15.0, 5.0 }, // SyncUserOptionSetting 0x007d1e60: fObjectLODMin / Max / Default
        { TEXT("sGrassFade"), 0x10, 2, 16, 0, {}, K::Range, TEXT("Grass"), TEXT("fGrassStartFadeDistance"), 3500, 400, 7000, 3500 },       // SyncUserOptionSlider 0x007d1fb0: DAT_011ca450 between fGrass{Min,Max,Default}StartFadeDistance
        { TEXT("sShadowFade"), 0x10, 2, 16, 0, {}, K::Range, TEXT("Display"), TEXT("fShadowLODStartFade"), 200, 100, 300, 200 },        // SettingsMenu_ShadowFade 0x007d20f0: fShadowLOD{Min,Max,Default}StartFade
        { TEXT("sLightFade"), 0x10, 2, 16, 0, {}, K::Range, TEXT("Display"), TEXT("fLightLODStartFade"), 1000, 200, 1200, 1000 },       // SettingsMenu_LightFade 0x007d2250: fLightLOD{Min,Max,Default}StartFade (exe bytes)
        { TEXT("sSpecularityFade"), 0x10, 2, 16, 0, {}, K::Range, TEXT("Display"), TEXT("fSpecularLODStartFade"), 500, 200, 600, 500 },   // 0x007d23b0: fSpecularLOD{Min,Max,Default}StartFade
        { TEXT("sObjectLODFade"), 0x10, 2, 16, 0, {}, K::Range, TEXT("TerrainManager"), TEXT("fBlockLoadDistanceLow"), 50000, 25000, 75000, 50000 },   // 0x007d2510: f{Low,High,Default}BlockLoadDistanceLow
        { TEXT("sTreeLODFade"), 0x10, 2, 16, 0, {}, K::Range, TEXT("TerrainManager"), TEXT("fTreeLoadDistance"), 25000, 10000, 40000, 25000 },     // SyncOptionValue 0x007d2650: f{Low,High,Default}TreeLoadDistance
        { TEXT("sCrosshair"), 0x10, 0, 2, 0, OnOff, K::Bool, TEXT("GamePlay"), TEXT("bCrossHair"), 1 },               // UpdateSaveOptionsMenu 0x007d1440 (+ HUDMainMenu_SetVisibilityFlag 0x40)
        { TEXT("sDialogSubtitles"), 0x10, 0, 2, 0, OnOff, K::Bool, TEXT("GamePlay"), TEXT("bDialogueSubtitles"), 1 }, // 0x007d1630 g_011d8934
        { TEXT("sGeneralSubtitles"), 0x10, 0, 2, 0, OnOff, K::Bool, TEXT("GamePlay"), TEXT("bGeneralSubtitles"), 0 },// 0x007d1690 g_011d8928
        // Audio (0x20): 26 ticks, value = volume * 25 (U_OptVolumes)
        { TEXT("sMasterVolume"), 0x20, 2, 26, 0, {}, K::Range, TEXT("Audio"), TEXT("fDefaultMasterVolume"), 1.0, 0, 1, 1.0 },     // 0x007d2790, default 1.0
        { TEXT("sMusicVolume"), 0x20, 2, 26, 0, {}, K::Range, TEXT("Audio"), TEXT("fDefaultMusicVolume"), 0.6, 0, 1, 0.6 },       // 0x007d29d0, default DAT_010290b8 = 0.6
        { TEXT("sFootstepsVolume"), 0x20, 2, 26, 0, {}, K::Range, TEXT("Audio"), TEXT("fDefaultFootVolume"), 0.5, 0, 1, 0.5 },    // 0x007d28b0, default 0.5
        { TEXT("sVoiceVolume"), 0x20, 2, 26, 0, {}, K::Range, TEXT("Audio"), TEXT("fDefaultVoiceVolume"), 0.6, 0, 1, 0.6 },       // 0x007d2af0, default 0.6
        { TEXT("sEffectsVolume"), 0x20, 2, 26, 0, {}, K::Range, TEXT("Audio"), TEXT("fDefaultEffectsVolume"), 1.0, 0, 1, 1.0 },   // 0x007d2c10, default 1.0
        { TEXT("sRadioVolume"), 0x20, 2, 26, 0, {}, K::Range, TEXT("Audio"), TEXT("fDefaultRadioVolume"), 0.5, 0, 1, 0.5 },       // 0x007d2d30, default 0.5
        // Controls (0x40)
        { TEXT("sCameraPitch"), 0x40, 0, 2, 0, OnOff, K::Bool, TEXT("Controls"), TEXT("bInvertYValues"), 0 },        // UpdateMenuSaveOptions 0x007d2e50 (g_011e0a5c, default 0)
        { TEXT("sMouseSensitivity"), 0x40, 2, 16, 0, {}, K::Range, TEXT("Controls"), TEXT("fMouseSensitivity"), 0.002, 0.0005, 0.01, 0.002 },   // SyncSliderWithSetting 0x007d2eb0: v = r * 0.0095 + 0.0005, default 0.002
        { TEXT("sDisableXBoxController"), 0x40, 0, 2, 0, OnOff, K::Keep, TEXT("Nukacola"), TEXT("sDisableXBoxController"), 1, 0, 1, 0, true },   // UpdateSaveOption 0x007d2fc0
        { TEXT("sRumble"), 0x40, 0, 2, 0, OnOff, K::Bool, TEXT("Controls"), TEXT("bGamePadRumble"), 1, 0, 1, 0, true },   // StartMenu_SetRumble 0x007d30e0
    };
    return T;
}
// The HUD / Pip-Boy colour rows' table DAT_011dac50: GREEN, BLUE, AMBER, WHITE, filled by the exe's static initializer 0x00f92d50 with PackRgba 0x00718e90
//   (26,255,128), (46,207,255), (255,182,66), (197,255,255), alpha 255 (push immediates read from FalloutNV.exe).
static uint32 NvPackRgba(uint32 R, uint32 G, uint32 B, uint32 A) { return R << 24 | (G & 0xff) << 16 | (B & 0xff) << 8 | (A & 0xff); }
static const uint32 GNvColorTable[4] = { NvPackRgba(26, 255, 128, 255), NvPackRgba(46, 207, 255, 255), NvPackRgba(255, 182, 66, 255), NvPackRgba(197, 255, 255, 255) };
// The read mode of each callback: the setting -> the option's value and default (RoundToNearestStep((n-1) * ratio)).
void NvOptRead(const FNvUserOpt& O, int32& Val, int32& Def)
{
    if (O.Kind == ENvOptKind::Color)
    {   // port: 0x007d1840 UpdateColorSlotIndex / 0x007d1900 ApplyOrSyncColorSlot full (read mode): default 2; the first table entry equal to the system colour (uHUDColor /
        //   uPipboyColor, 0 = 0xff,0xb6,0x42: SystemColorManager_Add 0x00718db0), else the default
        uint32 Cur = uint32(FCString::Strtoui64(*FNvFonts::Get().IniValue(O.Section, O.Key), nullptr, 10)); if (!Cur) Cur = NvPackRgba(0xff, 0xb6, 0x42, 0xff);
        Def = 2; Val = 0; while (GNvColorTable[Val] != Cur) if (++Val >= O.Count) { Val = Def; break; }
        return;
    }
    const double V = NvIniNumber(O.Section, O.Key, O.Code), N1 = O.Count - 1;
    auto Pos = [&](double X) { return FMath::Clamp(int32(FMath::RoundHalfFromZero(N1 * (X - O.Low) / (O.High - O.Low))), 0, O.Count - 1); };
    switch (O.Kind)
    {
    case ENvOptKind::Bool: Val = V != 0 ? 1 : 0; Def = int32(O.Code); break;
    case ENvOptKind::Int: case ENvOptKind::Keep: Val = FMath::Clamp(int32(V), 0, O.Count - 1); Def = int32(O.Code); break;
    default: Val = Pos(V); Def = Pos(O.Def); break;
    }
}
// The write mode: the option's value -> the setting (into our prefs, FNvFonts::SetIniValue).
void NvOptWrite(const FNvUserOpt& O, int32 Val)
{
    const double R = double(Val) / double(O.Count - 1);
    double V = Val;
    if (O.Kind == ENvOptKind::Bool) V = Val == 1 ? 1 : 0;
    else if (O.Kind == ENvOptKind::Range) V = (O.High - O.Low) * R + O.Low;
    if (O.Kind == ENvOptKind::Color)
    {   // write mode: SystemColorManager DispatchToTarget(table[index]) -> the setting the colour is bound to; the painters read it each frame (Cmd_SetSystemColor_Execute's refresh)
        FNvFonts::Get().SetIniValue(O.Section, O.Key, FString::Printf(TEXT("%u"), GNvColorTable[FMath::Clamp(Val, 0, 3)])); return;
    }
    FNvFonts::Get().SetIniValue(O.Section, O.Key, FString::SanitizeFloat(V));
}

// ---- our save files (Saved/NvSaves/*.nvsave): the list and the name
FString NvSaveDir() { return FPaths::ProjectSavedDir() / TEXT("NvSaves"); }
// port: 0x00851330 FileEnumerator::BGSSaveLoadManager_SetupSavesList part: every save file but empty ones, sorted by CompareU64Values 0x0084fbe0 (largest first) on
//   BGSSaveLoadFileEntry_GetFileTime 0x0084fc50 (the file's time: newest first). Left out: the autosave / quicksave kinds (none here).
TArray<FString> NvSaveFiles()
{
    TArray<FString> Names; IFileManager::Get().FindFiles(Names, *(NvSaveDir() / TEXT("*.nvsave")), true, false);
    TArray<FString> Out; for (const FString& N : Names) if (IFileManager::Get().FileSize(*(NvSaveDir() / N)) > 0) Out.Add(NvSaveDir() / N);
    Out.Sort([](const FString& A, const FString& B) { return IFileManager::Get().GetTimeStamp(*A) > IFileManager::Get().GetTimeStamp(*B); });
    return Out;
}
// StartMenu__Create greys Continue / Load when FindFirstFileA finds no save file in the save folder
bool NvHasSaveFiles() { return NvSaveFiles().Num() > 0; }
// port: 0x008517c0 BGSSaveLoadManager::BuildSaveFileName part: "<sMenuDisplaySave> <number> - <player>, <location>, <hh.mm.ss>" cut to 0x104 - 5, then
//   0x008518d0 SanitizeSaveFileName full. + FormatPlayTime 0x00851bf0 full (two-digit hours). The number: BGSSaveLoadManager_SetupSavesList 0x00851330: the first save of
//   the sorted list's number + 1 (no autosave / quicksave kinds here), 1 with no saves.
FString NvBuildSaveName(UNvGame& G, FNvSaveHeader& H, const FString& SaveWord)
{
    const TArray<FString> Saves = NvSaveFiles(); FNvSaveHeader First;
    H.Number = Saves.Num() && NvReadSaveHeader(Saves[0], First) ? First.Number + 1 : 1;
    G.UpdateTotalPlayingTime();   // GetField790 0x00851cb0
    H.PlayerName = G.PlayerName; H.PlayMs = G.PlayMs; H.GameDays = G.GameDaysPassed;
    FNvRecord R; FString E;   // where: the cell's name, else its worldspace's (CopyPlayerName 0x00851b40: the player's location name)
    if (G.Reader && G.Reader->ReadRecord(G.PlayerCell, R, E)) H.Location = R.Name;
    if (H.Location.IsEmpty() && G.Reader && G.Reader->ReadRecord(G.PlayerWorld, R, E)) H.Location = R.Name;
    const uint32 Ms = uint32(G.PlayMs), Hours = Ms / 0x36ee80, Minutes = (Ms - Hours * 0x36ee80) / 0xea60, Seconds = (Ms - Hours * 0x36ee80 - Minutes * 0xea60) / 0x3e8;
    FString Name = FString::Printf(TEXT("%s %i - %s, %s, %02u.%02u.%02u"), *SaveWord, H.Number, *H.PlayerName, *H.Location, Hours, Minutes, Seconds).Left(0x104 - 5);
    for (TCHAR& C : Name)
    {   // SanitizeSaveFileName: below '0' or above 'z' -> ' '; one of g_scrubChars (exe 0x0107fc40: tab \ / : * < > ? | " + = @ ^ [ ] ` ;) -> ' ', '"' -> '\''
        if (C < TEXT('0') || C > TEXT('z')) C = TEXT(' ');
        else if (FCString::Strchr(TEXT("\t\\/:*<>?|\"+=@^[]`;"), C)) C = C == TEXT('"') ? TEXT('\'') : TEXT(' ');
    }
    return Name;
}

// ---- debug: nv.ForceSave = a save where the player stands, even where CanSave says no (the intro's script package). Our own test tool, like the
//   real-game probe's forcesave (RealGame\NvProbe.cpp): not a game rule. Loads from the start menu's Load list like any save.
static FAutoConsoleCommand GNvForceSave(TEXT("nv.ForceSave"), TEXT("Save here even where the game refuses (test tool)"), FConsoleCommandDelegate::CreateLambda([]()
{
    UWorld* W = GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetWorld() : nullptr;
    UNvGame* G = W && W->GetGameInstance() ? W->GetGameInstance()->GetSubsystem<UNvGame>() : nullptr;
    if (!G) { UE_LOG(LogTemp, Error, TEXT("NV_FORCESAVE no game")); return; }
    IFileManager::Get().MakeDirectory(*NvSaveDir(), true);
    FNvSaveHeader H; const FString Path = NvSaveDir() / NvBuildSaveName(*G, H, TEXT("Forced")) + TEXT(".nvsave");
    FString E; const bool bOk = G->SaveGame(Path, H, E);
    UE_LOG(LogTemp, Display, TEXT("NV_FORCESAVE %s %s %s"), bOk ? TEXT("saved") : TEXT("FAILED"), *Path, *E);
}));

// ================================================================================================================================
// FNvStartUi: the open StartMenu: its tiles by id (m_pTiles[id]), the two option lists, fades, hover and click
// ================================================================================================================================
struct FNvStartUi
{
    FNvHud Menu; FNvTile* Root = nullptr; FNvTile* Tiles[23] = {};
    struct FList { FNvTile* Tile = nullptr; TArray<FNvTile*> Rows; TArray<int32> Opt; };
    FList Lists[6];                         // 0 = m_kFirstOptionListBox (tile 0), 1 = m_kSecondOptionListBox (tile 1), 2 = m_kThirdOptionListBox (tile 7, the confirm box),
                                            // 3 = m_kDownloadOptions (tile 2, options_container: the user options; Opt = index in NvUserOpts(), -1 = Action Mapping)
                                            // 4 = m_kOptionHelper (tile 6, the save / load list; Opt = index in SaveFiles, -1 = the first row)
                                            // 5 = m_kOptionIndexList (tile 14, downloads_container: the downloaded content; Opt = the AddItem value, -1 = the title row)
    int32 Selected[6] = { -1, -1, -1, -1, -1, -1 };   // ListBox::Select: the row picked last
    FString DataDir;                        // the game's Data folder (the downloads list reads its .NAM files)
    UNvGame* G = nullptr; int32 MenuUnder = 0;    // the running game (null in the headless check) and the menu open under the start menu
    bool bSaveMode = false;                 // flag 8: the list is the Save list (else Load)
    TArray<FString> SaveFiles; FString SaveEntry, PendingLoad;   // unk1b0 (the save picked); the save to load once the menu is gone
    float CloseIn = -1.f;                   // DAT_011dac68: the menu closes this many seconds after a save
    TArray<int32> OptVal, OptDef;           // UserOption iVal / iDefault, per NvUserOpts() row
    bool bOptionsDirty = false, bResetHudOpacity = false;   // FLAG_OPTIONS_DIRTY (2), flag 0x40 (set by the HUD Opacity row; ~StartMenu resets the HUD's opacity)
    struct FFade { FNvTile* Tile; int32 Trait; float From, To, Dur, T; const TCHAR* Name; };
    TArray<FFade> Fades;
    TArray<FString> MissingTiles, Pending;  // Pending: actions picked that are not ported yet (U_StartPending)
    FNvTile* Over = nullptr;
    bool bInGame = false, bClosed = false, bQuit = false, bNewGame = false, bMainMenu = false;
    double LastClick = -1.0;

    FNvMenuSystem& Sys() { return Menu.System(); }
    static int32 U(const TCHAR* Name) { return NvMenuTable::AddUserTrait(Name); }
    void Num(FNvTile* T, const TCHAR* Trait, float V) { if (T) Sys().SetNumber(T, Trait, V, &Menu.Stats); }
    void Str(FNvTile* T, const TCHAR* Trait, const FString& V) { if (T) Sys().SetString(T, Trait, V, &Menu.Stats); }
    TArray<FString> MissingText;
    FString Text(const TCHAR* Name)
    {
        const FString V = Menu.GameString(Name); if (!V.IsEmpty()) return V;
        for (const FNvStartText& D : GStartText) if (!FCString::Strcmp(D.Name, Name)) return D.V;
        MissingText.AddUnique(Name); return FString();
    }
    static FNvTile* FindId(FNvTile* T, int32 Id)
    {   // Menu::AssignTileByID: the class keeps its tiles by <id>
        if (T->Find(NvT::Id) && int32(T->GetFloat(NvT::Id)) == Id) return T;
        for (FNvTile* C : T->Children) if (FNvTile* F = FindId(C, Id)) return F;
        return nullptr;
    }
    bool Enabled(int32 L) const { return Lists[L].Tile && Lists[L].Tile->GetFloat(U(TEXT("_enabled"))) != 0.f; }
    void SetEnabled(int32 L, bool b) { Num(Lists[L].Tile, TEXT("_enabled"), b ? 1.f : 0.f); }   // ListBox<T>::SetEnabled 0x007d7bd0

    // FadeTile 0x007d61e0: _alpha 0 -> 255 or 255 -> 0 over 0.25 s, linear (Tile_UpdateFadeControls 0x00a080d0 type 0)
    void Fade(int32 Index, bool bIn)
    {
        FNvTile* T = Tiles[Index]; if (!T) return;
        const float V = T->GetFloat(U(TEXT("_alpha")));
        if (bIn && V < 255.f) Start(T, 0.f, 255.f, 0.25f);                  // DAT_0101e568 = 255.0 (double)
        else if (!bIn && V > 0.f) Start(T, 255.f, 0.f, 0.25f);              // gModifierZero
    }
    void Start(FNvTile* T, float From, float To, float Seconds, const TCHAR* Name = TEXT("_alpha"))
    {
        const int32 Trait = U(Name);
        Fades.RemoveAll([&](const FFade& F) { return F.Tile == T && F.Trait == Trait; });
        Fades.Add({ T, Trait, From, To, Seconds, 0.f, Name });
        Num(T, Name, From);
    }
    // port: 0x007d5830 SMStartMenu::StartMenu_MainMenuIdle part: at the main menu (FLAG_FADE_IN) the title (tile 3, main_title) fades its alpha 0 -> 255 over 1 s
    //   (FadeTile 0x007d61e0 (3, 1, 0xfa9, 1.0)); at 255 UpdatePanelState 0x007d6550 part: the first list fades in (FadeTile(0, 1, _alpha, DAT_01012054 = -1.0 -> 0.25 s)) and is
    //   enabled, then FLAG_FADE_IN off. Left out: the loading screen click, the menu music (0x0078d2d0), the HUD opacity from the DLC count, the DLC messages,
    //   UpdatePanelState's list refresh / save list / texture check / ApplyUserOptions (Load already does those).
    bool bFadeIn = true;
    void MainMenuIdle()
    {
        if (bInGame || !bFadeIn || !Tiles[3] || Fades.ContainsByPredicate([&](const FFade& F) { return F.Tile == Tiles[3]; })) return;
        const float A = Tiles[3]->GetFloat(NvT::Alpha);
        if (A == 0.f) Start(Tiles[3], 0.f, 255.f, 1.f, TEXT("alpha"));
        else if (A == 255.f) { Fade(0, true); SetEnabled(0, true); bFadeIn = false; }
    }
    void Tick(float Dt)
    {
        for (int32 I = Fades.Num() - 1; I >= 0; --I)
        {
            FFade& F = Fades[I]; F.T += Dt; const float K = FMath::Min(1.f, F.T / F.Dur);
            Num(F.Tile, F.Name, F.From + (F.To - F.From) * K);
            if (K >= 1.f) Fades.RemoveAtSwap(I);
        }
        if (CloseIn >= 0.f && (CloseIn -= Dt) < 0.f) Close();
        MainMenuIdle();               // StartMenu_SaveLoadIdle: CloseStartMenu once DAT_011dac68 is reached
    }

    void AddRow(int32 L, int32 OptIndex, bool bDisabled)
    {   // ListBox::CreateListItem 0x007d6ff0: a tile from lb_item_template, id -1 when it has none, its string, listindex = the running count
        FList& Li = Lists[L];
        FNvTile* T = Li.Tile ? Sys().InstantiateTemplate(Li.Tile, TEXT("lb_item_template"), FString(), Menu.Stats) : nullptr;
        if (!T) { MissingTiles.AddUnique(TEXT("template lb_item_template")); return; }
        if (!T->Find(NvT::Id)) Num(T, TEXT("id"), -1);
        Str(T, TEXT("string"), Text(GStartOpts[OptIndex].Gmst));
        Num(T, TEXT("listindex"), float(Li.Rows.Num()));
        if (bDisabled) Num(T, TEXT("_enabled"), 0);                       // StartMenu__Create: Set(unk1d0 = "_enabled", 0)
        Li.Rows.Add(T); Li.Opt.Add(OptIndex);
    }
    void Layout(FList& Li) { Sys().LayoutList(Li.Tile, Li.Rows, Menu.Stats); }   // FNvMenuSystem::LayoutList (NvMenu.cpp)

    // ---- the user options (list 3) ----
    void ApplyUserOptions()
    {   // port: 0x007d3aa0 StartMenu_Wrap::ApplyUserOptions full: every option's callback in read mode, then FLAG_SAVE_OPTIONS on (here: NvOptWrite is the write mode)
        const TArray<FNvUserOpt>& Opts = NvUserOpts(); OptVal.SetNum(Opts.Num()); OptDef.SetNum(Opts.Num());
        for (int32 I = 0; I < Opts.Num(); ++I)
            if (Opts[I].Kind == ENvOptKind::Hardcore) { OptVal[I] = G && G->bHardcore ? 1 : 0; OptDef[I] = 0; }   // port: 0x007d13a0 SettingsMenu_ToggleHardcore read mode: PlayerCharacter_IsHardcore 0x004d1360, default 0
            else NvOptRead(Opts[I], OptVal[I], OptDef[I]);
    }
    FNvTile* NewOptRow(const TCHAR* Template, const FString& Label, int32 Opt)
    {   // ListBox::CreateListItem 0x007d6ff0 into m_kDownloadOptions
        FList& Li = Lists[3];
        FNvTile* T = Li.Tile ? Sys().InstantiateTemplate(Li.Tile, Template, FString(), Menu.Stats) : nullptr;
        if (!T) { MissingTiles.AddUnique(FString::Printf(TEXT("template %s"), Template)); return nullptr; }
        if (!T->Find(NvT::Id)) Num(T, TEXT("id"), -1);
        Str(T, TEXT("string"), Label); Num(T, TEXT("listindex"), float(Li.Rows.Num()));
        Li.Rows.Add(T); Li.Opt.Add(Opt); return T;
    }
    static FNvTile* ChildId(FNvTile* T, int32 Id) { for (FNvTile* C : T->Children) if (C->Find(NvT::Id) && int32(C->GetFloat(NvT::Id)) == Id) return C; return nullptr; }
    void PopulateList(int32 Mask)
    {   // port: 0x007d42b0 OptionListPopulation::PopulateList part: left out: the 360 Controller / Vibration rows' pad test (always "no pad": skipped)
        FList& Li = Lists[3]; if (!Li.Tile) return;
        for (FNvTile* T : Li.Rows) Num(T, TEXT("listindex"), -1);           // RemoveAll (the old rows hide: visible = listindex >= 0)
        Li.Rows.Reset(); Li.Opt.Reset(); Selected[3] = -1;
        SetEnabled(3, true); Fade(2, true);
        Str(Tiles[4], TEXT("string"), Text(TEXT("sDefaults")));
        const TArray<FNvUserOpt>& Opts = NvUserOpts();
        for (int32 I = 0; I < Opts.Num(); ++I)
        {
            const FNvUserOpt& O = Opts[I];
            if (!(O.Flags & Mask) || O.bSkip) continue;
            FNvTile* T = NewOptRow(O.Type == 2 ? TEXT("lb_meter_template") : TEXT("lb_toggle_template"), Text(O.Gmst), I); if (!T) continue;
            if (!FCString::Strcmp(O.Gmst, TEXT("sHardcore")))
            {   // on only in game (!StartMenu_MainMenuIsActive), with a player, and the player's +0x680 byte without bit 4 (TestConditionFlags 0x005a03f0)
                const float On = bInGame && G && !(NvNativeControlFlags(G->DisabledControls) & 4) ? 1.f : 0.f;
                Num(T, TEXT("target"), On); Num(T, TEXT("_enabled"), On);
                for (FNvTile* C : T->Children) { Num(C, TEXT("_enabled"), On); Num(C, TEXT("target"), On); }
            }
            if (O.Type == 2) Num(T, TEXT("user3"), float(O.Count - 1));
            if (O.Spacing) Num(T, TEXT("user4"), float(O.Spacing));
            DisplayOption(I, T);
        }
        if (Mask & 0x40)
            if (FNvTile* T = NewOptRow(TEXT("lb_meter_template"), Text(TEXT("sActionMapping")), -1))
            {   // DAT_011dab88's Action Mapping row (flags 64): a meter row with no meter: user3 16, the arrows and the bar hidden and not clickable, the hotrect shown
                Num(T, TEXT("user3"), 16);
                for (int32 Id : { 100, 102, 101 }) if (FNvTile* C = ChildId(T, Id)) { Num(C, TEXT("visible"), Id == 101 ? 1.f : 0.f); Num(C, TEXT("target"), 0); }
            }
        Layout(Li);   // the XML's _number_of_visible_items (9) stays: longer pages scroll
        float Cx = 0;   // the menu's _center_x: the widest of the four submenu centres asked for (user1..user4 of the menu tile)
        if (Mask & 8) Cx = FMath::Max(Cx, Root->GetFloat(U(TEXT("user1"))));
        if (Mask & 0x10) Cx = FMath::Max(Cx, Root->GetFloat(U(TEXT("user2"))));
        if (Mask & 0x20) Cx = FMath::Max(Cx, Root->GetFloat(U(TEXT("user3"))));
        if (Mask & 0x40) Cx = FMath::Max(Cx, Root->GetFloat(U(TEXT("user4"))));
        Num(Root, TEXT("_center_x"), Cx);
    }
    void DisplayOption(int32 I, FNvTile* T)
    {   // port: 0x007d4ce0 StartMenuOptionUpdater::StartMenu_DisplayOption full: user0 = the tick count (slider) or the value's name; user2 = which arrows show
        if (!T) { const int32 R = Lists[3].Opt.Find(I); T = R == INDEX_NONE ? nullptr : Lists[3].Rows[R]; }
        if (!T) return;
        const FNvUserOpt& O = NvUserOpts()[I]; const int32 V = OptVal[I];
        if (O.Type == 2) Num(T, TEXT("user0"), float(V));
        else if (O.Values.IsValidIndex(V)) Str(T, TEXT("user0"), O.Gmst == FString(TEXT("sHUDColor")) || O.Gmst == FString(TEXT("sPipboyColor")) ? Text(O.Values[V]).ToUpper() : Text(O.Values[V]));
        Num(T, TEXT("user2"), O.Type == 0 ? 1.f : V == 0 ? 2.f : V == O.Count - 1 ? 0.f : 1.f);
    }
    void OptionChanged(int32 I)
    {   // StartMenu_DoIdle 0x007cf9a0 (m_pUserOption): DisplayOption, the change callback (write mode), FLAG_OPTIONS_DIRTY
        DisplayOption(I, nullptr);
        if (NvUserOpts()[I].Kind == ENvOptKind::Hardcore) { if (G) G->bHardcore = OptVal[I] == 1; }   // SettingsMenu_ToggleHardcore write mode: PlayerCharacter_SetHardcore_ (the player's +0x7bc; the save keeps it)
        else NvOptWrite(NvUserOpts()[I], OptVal[I]);
        // port: 0x007d28b0 SettingsMenu_FootstepsVolume full, 0x007d29d0 SettingsMenu_MusicVolume full, 0x007d2d30 SettingsMenu_RadioVolume full (and the master / voice / effects rows
        // 0x007d2790 / 0x007d2af0 / 0x007d2c10), write mode: BSAudio::SetXVolume 0x00ad7b10..0x00ad7c00 = the value is stored (NvOptWrite) and every sound takes its volume again.
        // The read mode (slider position = round(volume * (ticks - 1))) is NvOptSync; the no-option mode (start-up) needs no call: NvAudio::Volume reads the setting.
        if (G && !FCString::Strcmp(NvUserOpts()[I].Section, TEXT("Audio"))) NvAudio::VolumeChanged(*G);
        if (!FCString::Strcmp(NvUserOpts()[I].Gmst, TEXT("sHUDOpacity"))) bResetHudOpacity = true;   // SettingsMenu_HUDOpacity: StartMenu_SetFlag(0x40)
        bOptionsDirty = true;
    }
    // The start menu's "still down" (vtable 0x01076d1c slot 8 = HandleSliderTileInput; RaceSexMenu's slot 8 is DoStillDown 0x007ae240): UpdateInterface 0x0070c4a0 calls it
    //   every frame while the mouse button is held, with the tile the button went down on and that tile's id (trait 0xfaa).
    void StillDown(FNvTile* Held, float CursorX) { if (Held && Held->Find(NvT::Id)) SliderInput(Held, CursorX); }
    void SliderInput(FNvTile* Bar, float CursorX)
    {   // port: 0x007cf6a0 StartMenu::HandleSliderTileInput full: id 0x66 (the meter hotrect) whose parent is the highlighted row sets the value from the cursor's x
        if (int32(Bar->GetFloat(NvT::Id)) != 0x66) return;
        int32 L, R; FNvTile* Row = Bar ? Bar->Parent : nullptr;
        if (!Row || Row != Highlighted || !FindRow(Row, L, R) || L != 3 || Row != Lists[3].Rows[R] || Lists[3].Opt[R] < 0) return;
        const int32 I = Lists[3].Opt[R]; const FNvUserOpt& O = NvUserOpts()[I];
        const int32 Before = OptVal[I];
        OptVal[I] = FMath::Clamp(int32(FMath::RoundToInt(Row->GetFloat(U(TEXT("user3"))) * (CursorX - AbsX(Bar)) / Bar->GetFloat(NvT::Width))), 0, O.Count - 1);   // FUN_004e4430: round
        if (Before != OptVal[I]) OptionChanged(I);
    }
    void HideOptionsContainer()
    {   // port: 0x007d5f80 StartMenu_Wrap::StartMenu_HideOptionsContainer part (left out: the action-mapping branch, U_OptPending)
        Num(Tiles[10], TEXT("visible"), 0); SetEnabled(3, false); Fade(2, false);
    }
    void SaveSettings()
    {   // port: 0x007d6d70 StartMenu_SaveSettings part: the settings are written (into Saved/NvPrefs.ini, not the game's ini). Left out: the controls save, the restart box (texture size)
        if (!FNvFonts::Get().SavePrefs()) UE_LOG(LogTemp, Warning, TEXT("NV_STARTMENU could not write %s"), *FNvFonts::PrefsPath());
    }
    // ---- save / load (list 4, tile 6) ----
    bool CanSave() const
    {   // port: 0x00850fe0 BGSSaveLoadManager::CanSave part (U_CanSave), in the game's order: the player not dying or dead (life state +0x108 is 1 or 2: Actor_IsDead
        //   0x008844f0), not under AI control (a script package on the player), not in VATS (VATS_IsInVats 0x00525430: there is no VATS here), no menu but the start menu
        return G && bInGame && G->bStarted && !G->Player().bDead && G->Player().ScriptPackages.Num() == 0 && MenuUnder == 0;
    }
    FNvTile* NewSaveRow(const TCHAR* Template, int32 Opt)
    {   // ItemBox::SavesListBox_Insert 0x007d7da0
        FList& Li = Lists[4];
        FNvTile* T = Li.Tile ? Sys().InstantiateTemplate(Li.Tile, Template, FString(), Menu.Stats) : nullptr;
        if (!T) { MissingTiles.AddUnique(FString::Printf(TEXT("template %s"), Template)); return nullptr; }
        if (!T->Find(NvT::Id)) Num(T, TEXT("id"), -1);
        Num(T, TEXT("listindex"), float(Li.Rows.Num())); Li.Rows.Add(T); Li.Opt.Add(Opt); return T;
    }
    void ChooseSaveLoad(bool bSave)
    {   // StartMenu_ChooseSave 0x007d06c0 / StartMenu_ChooseLoad 0x007d0680: tile 15 user0 = 0, flag 8 = save, then PrepSaveLoad
        Num(Tiles[15], TEXT("user0"), 0); bSaveMode = bSave; PrepSaveLoad();
    }
    void PrepSaveLoad()
    {   // port: 0x007d3b60 PrepSaveMenu::StartMenu_PrepSaveLoad part + 0x007d4b40 StartMenu_InitSavesListBox + 0x007d3c70 UpdateSaveList part + 0x007d67b0 InitSaveLoadTile full
        //   (the list is read at once: no PLEASE STAND BY wait; U_SaveList)
        FList& Li = Lists[4]; if (!Li.Tile) { UE_LOG(LogTemp, Warning, TEXT("NV_STARTMENU save list: no list tile (id 6)")); return; }
        for (FNvTile* T : Li.Rows) Num(T, TEXT("listindex"), -1);           // RemoveAll
        Li.Rows.Reset(); Li.Opt.Reset(); Selected[4] = -1; SaveEntry.Reset();
        SaveFiles = NvSaveFiles();
        if (bSaveMode || SaveFiles.IsEmpty())
            if (FNvTile* T = NewSaveRow(TEXT("lb_newsave_template"), -1))
            {   // save mode: "[NEW SAVE] n/1000 saves used." and on; load mode with no saves: "[NO SAVES FOUND]", off
                if (bSaveMode) Str(T, TEXT("string"), FString::Printf(TEXT("%s %u/%i %s"), *Text(TEXT("sNewSave")), uint32(SaveFiles.Num()), 1000, *Text(TEXT("sSavesRemaining"))));
                else Str(T, TEXT("string"), Text(TEXT("sNoSaves")));
                Num(T, TEXT("_enabled"), bSaveMode ? 1.f : 0.f);
            }
        for (int32 I = 0; I < SaveFiles.Num(); ++I)
            if (FNvTile* T = NewSaveRow(TEXT("lb_saveload_template"), I))
            {
                FNvSaveHeader H; const bool bOk = NvReadSaveHeader(SaveFiles[I], H);
                Str(T, TEXT("user0"), FString::Printf(TEXT("#%04d"), H.Number));
                Str(T, TEXT("user1"), bOk ? H.Location : Text(TEXT("sSaveGameCorrupt")));
                Num(T, TEXT("_initialized"), 1);
            }
        Num(Tiles[6], TEXT("user0"), 1);
        SetEnabled(4, true); Fade(6, true); Fade(5, true);
        Str(Tiles[4], TEXT("string"), Text(TEXT("sDelete")));
        Layout(Li);
        UE_LOG(LogTemp, Display, TEXT("NV_STARTMENU save list save=%d files=%d rows=%d dir=%s missing=%s"), bSaveMode, SaveFiles.Num(), Li.Rows.Num(),
            *FPaths::ConvertRelativePathToFull(NvSaveDir()), *FString::Join(MissingTiles, TEXT(", ")));
    }
    void PickSave(int32 R)
    {   // StartMenu_DoClick, the save list: the first row in save mode saves now ("Saving..."); a save opens the box (SaveLoadMenu::UpdateLayout 0x007d40a0 part:
        //   Overwrite this game? / Load this game?, with the unsaved-progress warning when loading in game; its place: PopulateConfirmForSave)
        FList& Li = Lists[4]; const int32 Opt = Li.Opt[R]; FNvTile* Row = Li.Rows[R];
        if (Opt < 0) { if (bSaveMode && Row->GetFloat(U(TEXT("_enabled")), 1.f) != 0.f) { Str(Row, TEXT("string"), Text(TEXT("sMenuDisplayShortXBoxSaveMessage"))); DoSave(FString()); } return; }
        if (!SaveFiles.IsValidIndex(Opt)) return;
        SaveEntry = SaveFiles[Opt]; Selected[4] = R;
        Num(Row, TEXT("_selected"), 1); SetEnabled(4, false); Num(Tiles[6], TEXT("user0"), 0);
        Str(Tiles[8], TEXT("string"), Text(bSaveMode ? TEXT("sConfirmSave") : TEXT("sConfirmLoad")));
        PopulateConfirmForSave(bSaveMode ? 0x400 : 0x200, (!bSaveMode && bInGame) ? 2 : 0, Row);
    }
    void DoSave(const FString& Overwrite)
    {   // StartMenu_SaveLoadIdle 0x007d5af0: an overwrite deletes the old save, BGSSaveLoadManager::SaveGame_008503b0 writes the new one (UNvGame::SaveGame); CloseStartMenu 3 s later
        if (!G) return;
        if (!Overwrite.IsEmpty()) IFileManager::Get().Delete(*Overwrite);
        FNvSaveHeader H; const FString Path = NvSaveDir() / NvBuildSaveName(*G, H, Text(TEXT("sMenuDisplaySave"))) + TEXT(".nvsave");
        FString E;
        if (G->SaveGame(Path, H, E)) { CloseIn = 3.f; UE_LOG(LogTemp, Display, TEXT("NV_STARTMENU saved %s"), *Path); }
        else
        {   // the game: Interface_CreateMessageMenu(sDeviceRemoved, Ok, StartMenu_FailedSaveCallbackFunction 0x007d5f50); the menu does not close (flag 0x8000000)
            // fix: the message box (MessageMenu 1001, NvChar::OpenMessage) is drawn by a world part, and the world does not tick while the start menu pauses it,
            //   so the text is shown as a HUD message and the callback's step (HandleBackAction) runs at once
            UE_LOG(LogTemp, Error, TEXT("NV_STARTMENU save failed: %s"), *E); G->ShowMessage(Text(TEXT("sDeviceRemoved")));
            Back();
        }
    }
    void ChooseSub(ENvStart A)
    {   // StartMenu_ChooseGameplay 0x007d0d40 / _ChooseDisplay 0x007d0d70 (+ the version tile shown) / _ChooseAudio 0x007d0dc0 / _ChooseControls 0x007d0df0 (+ tile 15 user0 = 0)
        if (A == ENvStart::Display) Num(Tiles[10], TEXT("visible"), 1);
        if (A == ENvStart::Controls) Num(Tiles[15], TEXT("user0"), 0);
        PopulateList(A == ENvStart::Gameplay ? 8 : A == ENvStart::Display ? 0x10 : A == ENvStart::Audio ? 0x20 : 0x40);
    }

    bool Load(UNvGameReader& Reader, float PixelW, float PixelH, bool bInGameIn, FString& Error)
    {   // InitStartMenu 0x007cb7d0 reads Data\Menus\Options\start_menu.xml, then StartMenu__Create 0x007cbaf0
        bInGame = bInGameIn;
        Menu.bOwnAlpha = true;
        if (!Menu.Load(Reader, PixelW, PixelH, Error, TEXT("menus/options/start_menu.xml"))) return false;
        Root = Menu.MenuTile(); if (!Root) { Error = TEXT("no menu tile"); return false; }
        for (int32 I = 0; I < 23; ++I) Tiles[I] = FindId(Root, I);
        for (int32 I : { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 15, 20, 21 }) if (!Tiles[I]) MissingTiles.Add(FString::Printf(TEXT("id %d"), I));
        Lists[0].Tile = Tiles[0]; Lists[1].Tile = Tiles[1]; Lists[2].Tile = Tiles[7]; Lists[3].Tile = Tiles[2]; Lists[4].Tile = Tiles[6]; Lists[5].Tile = Tiles[14];
        DataDir = Reader.DataRoot;
        ApplyUserOptions();
        const bool bSaves = NvHasSaveFiles();
        for (int32 I = 0; I < UE_ARRAY_COUNT(GStartOpts); ++I)
        {
            const FNvStartOpt& O = GStartOpts[I];
            const bool bOff = (O.Act == ENvStart::Save && !CanSave()) ||                     // BGSSaveLoadManager::CanSave (U_CanSave)
                (O.Act == ENvStart::Continue && !bInGame && !bSaves) || (O.Act == ENvStart::Load && !bSaves);
            // (Continue is also greyed in game when the menu was forced open to reload, Help when the tutorial menu is open: neither happens here)
            if ((bInGame && (O.Flags & 2)) || (!bInGame && (O.Flags & 1))) AddRow(0, I, bOff);
            else if (O.Flags & 4) AddRow(1, I, bOff);
        }
        for (int32 L = 0; L < 2; ++L) { Num(Lists[L].Tile, TEXT("_number_of_visible_items"), float(Lists[L].Rows.Num())); Layout(Lists[L]); }
        Str(Tiles[10], TEXT("string"), TEXT("1.4.0.525"));                                 // the version string StartMenu__Create writes
        Str(Tiles[9], TEXT("string"), Text(TEXT("sPressStart")));
        Str(Tiles[20], TEXT("string"), Text(TEXT("sConfirmWarning")));
        Str(Tiles[15], TEXT("string"), Text(TEXT("sDevice")));
        Str(Tiles[5], TEXT("string"), Text(TEXT("sBack")));
        Num(Tiles[21], TEXT("visible"), 0);
        if (PixelW <= 640.f && Tiles[3]) Num(Tiles[3], TEXT("y"), Tiles[3]->GetFloat(NvT::Y) + 25.f);   // InterfaceManager_GetRealScreenWidth() <= 640
        Num(Root, TEXT("user0"), PixelH > 0 && PixelW / PixelH > 1.3333f ? 1.f : 0.f);   // 0x1004 = user0: 16:9 or wider (the XML's comment)
        if (bInGame)
        {
            Num(Tiles[3], TEXT("visible"), 0);
            Num(Root, TEXT("alpha"), 64);
            Fade(0, true);
            SetEnabled(0, true);
        }
        return true;
    }

    // ---- input ----
    FNvTile* Hit(float X, float Y) const { return Root ? Root->HitTest(FVector2f(X, Y), true) : nullptr; }   // the top visible click target with an id under the point (menu coordinates)
    FVector2D Centre(FNvTile* T) const
    {   // check support: a tile's middle in menu coordinates
        FVector2D P(T->GetFloat(NvT::Width) * 0.5f, T->GetFloat(NvT::Height) * 0.5f);
        P += FVector2D(T->ScreenPos(Root));
        return P;
    }
    bool FindRow(FNvTile* T, int32& L, int32& R) const
    {
        for (; T; T = T->Parent) for (L = 0; L < 6; ++L) { R = Lists[L].Rows.Find(T); if (R != INDEX_NONE) return true; }
        return false;
    }
    FNvTile* RowNamed(int32 L, ENvStart A) const { for (int32 R = 0; R < Lists[L].Rows.Num(); ++R) if (GStartOpts[Lists[L].Opt[R]].Act == A) return Lists[L].Rows[R]; return nullptr; }
    FNvTile* Highlighted = nullptr;          // ListBox GetHighlightedItem: the row the highlight box is on
    void Wheel(FNvTile* Under, float Notches, float X, float Y)
    {   // port: 0x0070c4a0 InterfaceManager::UpdateInterface part (the mouse wheel): from the tile under the cursor up to the first with "wheelable" (4082);
        //   its "wheelmoved" (4083) = wheel / -120, then 0 (list_box.xml hands it to the scrollbar, whose _current_value adds _wheelmoved * _step_size).
        //   + 0x00718080 InterfaceManager_HandleMenuAndListboxScroll part: the list entry under the cursor is highlighted again. Left out: its call of the menu's Update(id, tile).
        FNvTile* T = Under; while (T && !T->Find(NvT::Wheelable) && T->Parent) T = T->Parent;
        if (!T || !T->Find(NvT::Wheelable)) return;
        Num(T, TEXT("wheelmoved"), -Notches);   // a UE notch is +-1, the game's wheel is +-120 per notch
        Num(T, TEXT("wheelmoved"), 0);
        Hover(nullptr); Hover(Hit(X, Y));
    }
    void Hover(FNvTile* T)
    {
        if (T == Over) return;
        if (Over) Num(Over, TEXT("mouseover"), 0);
        Over = T; if (!T) return;
        Num(T, TEXT("mouseover"), 1);
        int32 L, R;
        if (FindRow(T, L, R))
        {   // HighlightList UpdateHighlightTraits 0x007a73e0: the list's highlight box follows the row
            Highlighted = Lists[L].Rows[R];
            Num(Lists[L].Tile, TEXT("_highlight_y"), Lists[L].Rows[R]->GetFloat(NvT::Y)); Num(Lists[L].Tile, TEXT("_selected_height"), Lists[L].Rows[R]->GetFloat(NvT::Height));
        }
    }
    void Click(FNvTile* T, float CursorX = 0.f)
    {   // port: 0x007ce9b0 ClickMenuOperations::StartMenu_DoClick part (reason = the tile's id): reasons 5, 1, 0, the lists' action callbacks, the user options' arrows / toggles
        //   (+ HandleSliderTileInput for the meter bar). Left out: reason 4 (Defaults, U_OptPending), 15 (downloads), the save / load list.
        if (!T || !T->Find(NvT::Id)) return;
        const int32 Id = int32(T->GetFloat(NvT::Id));
        if (Id == 5) { Back(); return; }
        if (Id == 1) { HideOptionsContainer(); ChooseSettings(); return; }
        if (Id == 0)
        {   // back to the first list: the options, the settings list and the box go, the first list is enabled again, Back fades out; the settings are saved when changed
            HideOptionsContainer(); Fade(1, false); SetEnabled(1, false); SetEnabled(2, false); Fade(7, false); SetEnabled(0, true); Fade(5, false);
            if (bOptionsDirty) { SaveSettings(); bOptionsDirty = false; }
            return;
        }
        const double Now = FPlatformTime::Seconds();
        if (LastClick >= 0 && Now - LastClick <= 0.5) return;                // Cmd_GetSessionTime_Execute() - DAT_011daab4 > 0x1f4 ms
        int32 L, R;
        if (T->Parent && FindRow(T->Parent, L, R) && L == 3 && T->Parent == Lists[3].Rows[R] && Lists[3].Opt[R] >= 0)
        {   // a user option (the clicked tile's parent is its row): the arrows step it, a toggle's value steps forward (type 1 stops at its last value)
            const int32 I = Lists[3].Opt[R]; const FNvUserOpt& O = NvUserOpts()[I];
            if (Id == 100 || Id == 101 || O.Type == 0 || (O.Type == 1 && OptVal[I] < O.Count - 1))
            {
                OptVal[I] = (OptVal[I] + O.Count + (Id != 100 ? 1 : -1)) % O.Count;
                OptionChanged(I);
            }
            return;
        }
        if (!FindRow(T, L, R) || T != Lists[L].Rows[R]) return;
        if (L == 4) { if (Enabled(4)) PickSave(R); return; }
        if (L == 5) return;                                                   // the downloads rows are added with no action callback (PopulateFileList AddItem(.., 0, 0))
        if (L == 3)
        {   // the Action Mapping row: StartMenu_ChooseActionMap (U_OptPending)
            if (Lists[3].Opt[R] < 0) { Pending.AddUnique(TEXT("sActionMapping")); UE_LOG(LogTemp, Display, TEXT("NV_STARTMENU sActionMapping is not ported yet")); }
            return;
        }
        const FNvStartOpt& O = GStartOpts[Lists[L].Opt[R]];
        const ENvStart A = O.Act;
        const bool bSub = A == ENvStart::Gameplay || A == ENvStart::Display || A == ENvStart::Audio || A == ENvStart::Controls ||
            A == ENvStart::Save || A == ENvStart::Load || A == ENvStart::ConfirmLoad || A == ENvStart::ConfirmSave || A == ENvStart::ContinueLast || A == ENvStart::New || A == ENvStart::ConfirmNew;
        if (!bSub && A != ENvStart::Continue && A != ENvStart::Settings && A != ENvStart::Quit && A != ENvStart::ExitGame && A != ENvStart::Cancel && A != ENvStart::MainMenu && A != ENvStart::Downloads)
        {
            Pending.AddUnique(O.Gmst); UE_LOG(LogTemp, Display, TEXT("NV_STARTMENU %s is not ported yet"), O.Gmst);
            return;
        }
        Selected[L] = R;                                                       // ListBox_StartMenu_Option_Select
        if (L != 2 && A != ENvStart::Cancel) SetEnabled(L, false);             // every list but the third disables before the callback
        switch (A)
        {
        case ENvStart::Continue:                                               // port: 0x007d0440 StartMenu_ChooseContinue_OOS_Callback full
            if (bInGame) Close();                                              //   in game: CloseStartMenu(1)
            else { Str(Tiles[8], TEXT("string"), Text(TEXT("sConfirmContinue"))); PopulateConfirm(0x100, 0); }   // main menu: the box, Yes = 0x100
            break;
        case ENvStart::ContinueLast:                                           // port: 0x007d3190 HandleSaveLoadMenuAction part: the first save of the list is loaded, then HandleBackAction
            SaveFiles = NvSaveFiles(); if (SaveFiles.Num()) { PendingLoad = SaveFiles[0]; Close(); } else Back();   //   (left out: the corrupt-save and no-save boxes)
            break;
        case ENvStart::New: Str(Tiles[8], TEXT("string"), Text(TEXT("sConfirmNew"))); PopulateConfirm(0x80, 0); break;   // port: 0x007d0490 StartMenu_ChooseNew full
        case ENvStart::ConfirmNew: bNewGame = true; Close(); break;   // port: 0x007d32b0 StartCharacterGeneration part: CloseStartMenu(0); the rest is UNvGame::StartNewGame, run once the menu is gone
        case ENvStart::Save: ChooseSaveLoad(true); break;
        case ENvStart::Load: ChooseSaveLoad(false); break;
        case ENvStart::ConfirmSave: SetEnabled(2, false); Fade(7, false); DoSave(SaveEntry); break;   // StartMenu_ConfirmSaveGame 0x007d35c0: "Saving..." -> the idle saves over the picked save
        case ENvStart::ConfirmLoad: PendingLoad = SaveEntry; Close(); break;   // port: 0x007d3470 StartMenu_ConfirmLoadGame part: LoadSaveEntry, then CloseStartMenu (the load runs once the menu is gone)
        case ENvStart::Settings: ChooseSettings(); break;
        case ENvStart::Quit: ChooseQuit(); break;
        case ENvStart::ExitGame: bQuit = true; break;                          // MenuButton_ConfirmExitGame: OSGlobals exit (the qqq path)
        case ENvStart::Downloads: PopulateFileList(); break;
        case ENvStart::MainMenu: bMainMenu = true; Close(); break;            // port: 0x007d0a70 StartMenu_ChooseMainMenu part: delete the StartMenu; the game reset
                                                                               //   (kMainMenuFromIngameMenuRetnAddr) runs once the menu is gone (SNvStart::Tick). Left out: the audio kill,
                                                                               //   the task queue reset, the gamer profile, MainTitle.mp3 (no menu music yet)
        case ENvStart::Cancel: Back(); break;
        case ENvStart::Gameplay: case ENvStart::Display: case ENvStart::Audio: case ENvStart::Controls: ChooseSub(A); break;
        default: break;
        }
        LastClick = Now;
    }
    // ---- the confirm box (tile 7) ----
    float AbsX(FNvTile* T) const { return T->ScreenPos().X; }   // GetTotalFloat 0x00a013d0 (FNvTile::ScreenPos)
    float AbsY(FNvTile* T) const { float V = T->GetFloat(NvT::Y); for (FNvTile* P = T->Parent; P; P = P->Parent) if (P->GetFloat(NvT::Locus) != 0.f) V += P->GetFloat(NvT::Y); return V; }   // GetAccumulatedFloat 0x00a01440
    void ChooseQuit()
    {   // StartMenu_ChooseQuit 0x007d0a10: the question, then the box with the 0x2000 buttons in game (flags 3), the 0x1000 ones at the main menu (flags 1)
        Str(Tiles[8], TEXT("string"), Text(TEXT("sConfirmQuit")));
        if (bInGame) PopulateConfirm(0x2000, 3); else PopulateConfirm(0x1000, 1);
    }
    void PopulateConfirm(int32 Mask, uint8 Flags)
    {   // StartMenu_PopulateConfirmationListBox 0x007d48a0: x left of the first list, y above its selected row
        if (!Tiles[0]) return;
        const int32 Z = ((Flags & 1) ? 0x58 : 0) + 0x50;
        const float SafeX = float(NvIniNumber(TEXT("Interface"), TEXT("iSafeZoneXWide"), 15.0));   // InterfaceManager_GetScreenSafeX 0x007177c0 (interface open: iSafeZoneXWide; ini [Interface], code default 15)
        const int32 X = int32(double(uint32(int32(AbsX(Tiles[0])) - Z)) - SafeX);
        FNvTile* Sel = Selected[0] >= 0 ? Lists[0].Rows[Selected[0]] : nullptr;
        const int32 Y = int32(Sel ? AbsY(Sel) : AbsY(Tiles[0])) - 0x3c;
        PopulateListBoxTiles(Mask, X, Y, Z, (Flags & 2) != 0);
    }
    void PopulateConfirmForSave(int32 Mask, uint8 Text, FNvTile* Row)
    {   // port: 0x007d40a0 SaveLoadMenu::UpdateLayout part (the box's place): x = list (tile 6) total x - tile 8 x + tile 8 width + the list's scrollbar width
        //   + the list's _text_offset (trait name: exe string 0x01076fdc); y = the row's accumulated y + (text & 2 ? 2 : 1) * the row's height.
        //   + 0x007d4950 PopulateListBoxTilesFromFlags: width (text & 1) ? 0xa8 : 0x55 (the decompile marks this function "GUESS medium"), warning = text & 2.
        FNvTile* Sb = Tiles[6] ? Tiles[6]->FindChildByName(TEXT("lb_scrollbar")) : nullptr;
        if (!Tiles[6] || !Tiles[8] || !Row) return;
        const int32 X = int32(AbsX(Tiles[6]) - Tiles[8]->GetFloat(NvT::X) + Tiles[8]->GetFloat(NvT::Width) + (Sb ? Sb->GetFloat(NvT::Width) : 0.f) + Tiles[6]->GetFloat(U(TEXT("_text_offset"))));
        const int32 Y = int32(AbsY(Row) + ((Text & 2) ? 2 : 1) * Row->GetFloat(NvT::Height));
        PopulateListBoxTiles(Mask, X, Y, (Text & 1) ? 0xa8 : 0x55, (Text & 2) != 0);
    }
    void PopulateListBoxTiles(int32 Mask, int32 X, int32 Y, int32 Z, bool bWarning)
    {   // port: 0x007d49a0 MenuSI::PopulateListBoxTiles part: the third list on and faded in, placed at x, y (less its parent's), width z, the warning tile, the rows of the mask
        FList& Li = Lists[2]; if (!Li.Tile) return;
        for (FNvTile* T : Li.Rows) Num(T, TEXT("listindex"), -1);           // the list is emptied (its old rows hide: visible = listindex >= 0)
        Li.Rows.Reset(); Li.Opt.Reset(); Selected[2] = -1;
        SetEnabled(2, true); Fade(7, true);
        FNvTile* Parent = Li.Tile->Parent;
        Num(Li.Tile, TEXT("x"), float(X) - (Parent ? AbsX(Parent) : 0.f));
        Num(Li.Tile, TEXT("y"), float(Y) - (Parent ? AbsY(Parent) : 0.f));
        Num(Li.Tile, TEXT("width"), float(Z));
        Num(Tiles[20], TEXT("visible"), bWarning ? 1.f : 0.f);                 // the "unsaved progress" warning
        for (int32 I = 0; I < UE_ARRAY_COUNT(GStartOpts); ++I) if (GStartOpts[I].Flags & Mask) AddRow(2, I, false);
        Num(Li.Tile, TEXT("_number_of_visible_items"), float(Li.Rows.Num())); Layout(Li);
    }
    void ChooseSettings()
    {   // StartMenu_ChooseSettings 0x007d0700: the settings list on, faded in, with the Back button
        SetEnabled(1, true); Fade(1, true); Fade(5, true);
    }
    void Back()
    {   // port: 0x007d0e40 HandleBackAction part: the four option lists and the save / load list. Left out: the downloads list, the action-mapping flag, FLAG_DONT_FORCE_BACK's box
        Num(Tiles[10], TEXT("visible"), 0);
        if (Enabled(3)) { HideOptionsContainer(); ChooseSettings(); return; }
        if (Enabled(2))
        {
            SetEnabled(2, false); Fade(7, false);
            if (Lists[4].Rows.Num())
            {   // the box over the save list: FLAG_SAVELOAD_BACKOUT -> EnableAndRemoveHighlightedItem 0x007d62e0: the list is on again
                if (Selected[4] >= 0) Num(Lists[4].Rows[Selected[4]], TEXT("_selected"), 0);
                Num(Tiles[6], TEXT("user0"), 1); SetEnabled(4, true); SaveEntry.Reset();
                return;
            }
        }
        else if (Enabled(4))
        {   // the save / load list: it fades out and is emptied
            SetEnabled(4, false); Fade(6, false);
            for (FNvTile* T : Lists[4].Rows) Num(T, TEXT("listindex"), -1);
            Lists[4].Rows.Reset(); Lists[4].Opt.Reset();
        }
        else if (Enabled(1)) { Fade(1, false); SetEnabled(1, false); }
        else if (Enabled(5)) { Fade(14, false); SetEnabled(5, false); }      // m_kOptionIndexList: the downloads list fades out
        else if (Enabled(0)) { if (bInGame) Close(); return; }
        SetEnabled(0, true); Fade(5, false);
        if (bOptionsDirty) { SaveSettings(); bOptionsDirty = false; }
    }
    // port: 0x007d0550 PopulateFileList full + 0x004624b0 TESDataHandler_BuildFileList part (which files count: a plugin with a <name>.NAM next to it is downloaded
    //   content, the .NAM's first 256 bytes are its name; SetByteAt428 0x00462e60 (1)). The list: the title row sOldDownloadsAvailable (-1), then one row per such
    //   file (0), in the data handler's order (masters first, each group by last write time; here: .esm = master), then the list on and tiles 14 and 5 fade in.
    //   Left out: the console DLC mount (StartMenu_MountDLCCallback 0x007d4c50).
    void PopulateFileList()
    {
        FList& Li = Lists[5];
        for (FNvTile* T : Li.Rows) Num(T, TEXT("visible"), 0);
        Li.Rows.Reset(); Li.Opt.Reset();
        auto Add = [&](const FString& S, int32 V)
        {
            FNvTile* T = Li.Tile ? Sys().InstantiateTemplate(Li.Tile, TEXT("lb_item_template"), FString(), Menu.Stats) : nullptr;
            if (!T) { MissingTiles.AddUnique(TEXT("downloads lb_item_template")); return; }
            if (!T->Find(NvT::Id)) Num(T, TEXT("id"), -1);
            Str(T, TEXT("string"), S); Num(T, TEXT("listindex"), float(Li.Rows.Num()));
            Li.Rows.Add(T); Li.Opt.Add(V);
        };
        Add(Text(TEXT("sOldDownloadsAvailable")), -1);
        struct FFile { FString Name; bool bMaster; FDateTime Time; };
        TArray<FFile> Files;
        for (const TCHAR* Ext : { TEXT("*.esm"), TEXT("*.esp") })
        {
            TArray<FString> Found; IFileManager::Get().FindFiles(Found, *FPaths::Combine(DataDir, Ext), true, false);
            for (const FString& F : Found)
            {
                const FString Nam = FPaths::Combine(DataDir, FPaths::GetBaseFilename(F) + TEXT(".NAM"));   // src: BuildFileList "%s%s.NAM"
                TArray<uint8> B; if (!FFileHelper::LoadFileToArray(B, *Nam)) continue;
                B.SetNum(FMath::Min(B.Num(), 255)); B.Add(0);                  // NiBinaryStream::Read(buffer, 0x100), then buffer[n] = 0
                Files.Add({ FString(UTF8_TO_TCHAR((const char*)B.GetData())).TrimStartAndEnd(), FCString::Stricmp(Ext, TEXT("*.esm")) == 0, IFileManager::Get().GetTimeStamp(*FPaths::Combine(DataDir, F)) });
            }
        }
        Files.StableSort([](const FFile& A, const FFile& B) { return A.bMaster != B.bMaster ? A.bMaster : A.Time < B.Time; });
        for (const FFile& F : Files) Add(F.Name, 0);
        Num(Li.Tile, TEXT("_number_of_visible_items"), float(Li.Rows.Num()));
        Layout(Li);
        SetEnabled(5, true); Fade(14, true); Fade(5, true);
    }
    void Escape()
    {   // UpdateInterface 0x0070c4a0: the menu key closes an in-game StartMenu that is on top (CloseStartMenu(1))
        if (bInGame) Close();
    }
    void Close() { bClosed = true; }                                      // CloseStartMenu 0x007ce7a0
};

// ================================================================================================================================
// FNvLoadingUi: the loading menu (class 1007, menus/loading_menu.xml) that sits under the main menu after launch. The game makes it at boot with
// DAT_011a0294 set (cleared only by ~LoadingMenu 0x007887a0), so it shows the boot screens one after another and stops on Interface\Main\main_background.dds:
// that picture is the main menu's background.
// ================================================================================================================================
struct FNvLoadingUi
{
    FNvHud Menu; FNvTile* Tiles[38] = {};
    TArray<FString> Screens;                // m_kLoadScreenItems: texture paths under Textures\ (ApplyLoadingScreenTexture: "Textures\%s")
    int32 Cur = 0;                          // m_pkLoadScreenList: the list node (0 = the head, m_kLoadScreenItems itself)
    double Now = 0, FirstState = -1, LoadScreenIndex = -1, FadeEnd = -1;   // gm_GetTickCount clock in seconds; -1 = the game's 0
    uint32 Second = 0;                      // m_uiSecondStateValue: even = tile 32 fades out, odd = in
    uint16 Flags = 0;                       // usFlags: 0 = boot screens done, 1 = forward, 4 = fading in, 7 / 8 = one screen only
    float MenuFade = 0.75f;
    TSet<FString> Seqs;                     // loading_nif (tile 0) Interface\Loading\LoadingAnim01.NIF sequence names
    FString Playing;                        // the sequence started last and not stopped
    bool Get(int32 B) const { return (Flags >> B) & 1; }                 // LoadingMenu::GetFloat 0x00458110
    void Set(int32 B, bool b) { if (b) Flags |= 1 << B; else Flags &= ~(1 << B); }   // LoadingMenu::SetFloatFlag 0x00458080
    void Num(FNvTile* T, const TCHAR* Trait, float V) { if (T) Menu.System().SetNumber(T, Trait, V, &Menu.Stats); }

    // port: 0x00788cc0 CreateLoadingMenuTile part + 0x007890e0 LoadingMenu::InitLoadingMenu part + 0x0078a5a0 LoadingMenu::UpdateLoadingScreens part
    //   (the boot branch, DAT_011a0294 set and the main menu not up yet): read loading_menu.xml; SetTileVisible 0x0078cbd0 (0): only tiles 0, 32, 33 visible;
    //   the list = sWelcomeScreen1..4:Loading under Interface\Loading, then sMainMenuBackground:Loading under Interface\Main (screenNames 0x011da1b0, the exe's
    //   setting ctors); empty list = the first; flag 7 on; tile 0 plays "Left"; FadeIn. Tiles 32 / 33 start at alpha 0 (CreateLoadingMenuTile).
    //   Left out: the start at index 3 when IsSpecial(g_011de740) is true, NextScreen's own step (taken as +1), the renderer / HUD / audio calls,
    //   the nif's scale and turn and AppCulled (the nif is not drawn: its sequences only time the screens). Flag 4 (fading in) is taken as set at open:
    //   the ctor that sets usFlags (+0x222) was not found, and FadeIn only finishes with it set.
    bool Load(UNvGameReader& Reader, float PixelW, float PixelH, FString& Error)
    {
        if (!Menu.Load(Reader, PixelW, PixelH, Error, TEXT("menus/loading_menu.xml"))) return false;
        FNvTile* Root = Menu.MenuTile(); if (!Root) { Error = TEXT("no menu tile"); return false; }
        for (int32 I = 0; I < 38; ++I) Tiles[I] = FNvStartUi::FindId(Root, I);
        for (int32 I = 0; I < 38; ++I) Num(Tiles[I], TEXT("visible"), (I == 0 || I == 32 || I == 33) ? 1.f : 0.f);   // SetTileVisible(0, false)
        MenuFade = Root->GetFloat(NvT::MenuFade, 0.75f);   // FadeIn: pMenu 0xfc1 (menufade, 0.75 in the XML)
        static const TCHAR* Keys[5] = { TEXT("sWelcomeScreen1"), TEXT("sWelcomeScreen2"), TEXT("sWelcomeScreen3"), TEXT("sWelcomeScreen4"), TEXT("sMainMenuBackground") };
        static const TCHAR* Defs[5] = { TEXT("loading_screen01"), TEXT("loading_screen_bethsoft"), TEXT("loading_screen_BGS"), TEXT("loading_screen_legal"), TEXT("main_background") };   // src: setting ctors of screenNames 0x011da1b0 (exe strings 0x010741ec ..)
        for (int32 I = 0; I < 5; ++I) Screens.Add(FString::Printf(TEXT("Interface\\%s\\%s.dds"), I == 4 ? TEXT("Main") : TEXT("Loading"), *NvIniString(Reader, TEXT("Loading"), Keys[I], Defs[I])));
        Set(7, true); Set(4, true);
        TArray<uint8> B; FString E; FNif N;
        if (Reader.ReadAsset(TEXT("meshes/interface/loading/loadinganim01.nif"), B, E) && N.Parse(B, E))   // src: loading_menu.xml loading_nif <filename>
            for (const FNif::FSequence& Q : N.Sequences) Seqs.Add(Q.Name);
        Play(TEXT("Left"));
        FadeIn();
        return true;
    }
    bool Play(const FString& Name) { if (!Seqs.Contains(Name)) return false; Playing = Name; return true; }   // Tile3D_PlaySequence
    // Tile::Tile3D_IsPlaying 0x0078a1f0: a sequence in state 1 (ANIMATING); NiControllerSequence::Update 0x00a34ba0 never leaves that state by time
    //   (only an ease-out deactivates it), so a played sequence counts as playing until StopSequence: each screen holds for the 3000 ms window
    bool IsPlaying() const { return !Playing.IsEmpty(); }
    // port: 0x0078a3e0 LoadingMenu::ApplyLoadingScreenTexture full (UE side: the image tile's filename instead of the shader property's texture)
    void Apply() { Menu.System().SetString(Second % 2 == 0 ? Tiles[32] : Tiles[33], TEXT("filename"), Screens[Cur], &Menu.Stats); }
    // port: 0x0078a9f0 LoadingMenu_AdvanceScreen part: the next node, back to the head after the last. Left out: UpdatePlayerTileSettings (no player tiles here)
    void Advance() { Cur = Cur + 1 < Screens.Num() ? Cur + 1 : 0; }
    // port: 0x0078cc50 LoadingMenu::FadeIn full: the menu's alpha 0 -> 1 over menufade, then flag 4 off and the state count up. Left out: tile 12's world picture.
    void FadeIn()
    {
        if (FadeEnd < 0) FadeEnd = Now + MenuFade;                       // DAT_011a0294 set: LoadScreenData = session time + duration
        if (Now < FadeEnd) Num(Menu.MenuTile(), TEXT("alpha"), 255.f * (1.f - float(FadeEnd - Now) / MenuFade));
        else { Num(Menu.MenuTile(), TEXT("alpha"), 255.f); Set(4, false); ++Second; }
    }
    // port: 0x0078aa90 LoadingMenu::UpdateLoadingScreen full: a click jumps to the last screen (StartMenu_MainMenuIdle 0x007d5830 calls it on mouse button 0)
    void Click()
    {
        if (Get(0) || IsPlaying()) return;
        Cur = Screens.Num() - 1; Apply(); LoadScreenIndex = Now;
    }
    // port: 0x00789820 LoadingMenu::Update_00789820 part: the cross-fade of tiles 32 / 33 (DAT_01073fb8 = 0.00045 per ms, the exe's .rdata double), the 3000 ms
    //   hold, the first texture + FadeIn, then each time the nif's Forward / Backward sequence is still playing: the next screen; when it is not: play the
    //   other one and start the cross-fade. The boot screens stop when the list is back at its head (flag 0). Left out: the tip bars (states 1 / 2), the menu
    //   music and the intro video in the 3000 ms window, the loading text / tip, StopSequence's blend, the pinwheel, the audio update.
    void Tick(float Dt)
    {
        Now += Dt;
        if (!Get(4))
        {
            float A = FirstState < 0 ? 1.f : FMath::Clamp(float(Now - FirstState) * 1000.f * 0.00045f, 0.f, 1.f);   // src: DAT_01073fb8 0x01073fb8 = 0.00045 (double)
            if (Second % 2 == 0) A = 1.f - A;
            Num(Tiles[32], TEXT("alpha"), float(int32(A * 255.f)));
            Num(Tiles[33], TEXT("alpha"), float(int32((1.f - A) * 255.f)));
        }
        if (FirstState >= 0 && Now - FirstState < 3.0) return;           // src: Update_00789820 CurrTime - m_uiFirstStateValue < 3000
        if (LoadScreenIndex < 0)
        {
            Apply();
            if (FadeEnd < 0 && Get(4)) FadeIn(); else if (FadeEnd < 0) FadeEnd = Now;
            LoadScreenIndex = FadeEnd;
        }
        else if (Get(4)) FadeIn();
        else if (!Get(9) && Now >= LoadScreenIndex)
        {
            if (IsPlaying())
            {
                Advance(); Apply(); Playing.Reset();
                if (Cur == 0) Set(0, true);
            }
            else if (!Get(0) && !Get(3) && !Get(8))
            {
                LoadScreenIndex = Now; Flags ^= 1 << 1;                   // ToggleFlagBit 0x0078a1c0 (1)
                if (Play(Get(1) ? TEXT("Forward") : TEXT("Backward")))
                {
                    FirstState = Now; ++Second;
                    if (Get(7)) { Set(8, Screens.Num() == 1); Set(7, false); }
                }
                else UE_LOG(LogTemp, Warning, TEXT("MENUS: (Loading Menu) Unable to play sequence %s"), Get(1) ? TEXT("Forward") : TEXT("Backward"));
            }
        }
    }
};

// ================================================================================================================================
// Runtime: the Slate widget that hosts the menu
// ================================================================================================================================
class SNvStart : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SNvStart) {} SLATE_ARGUMENT(TWeakObjectPtr<ANvPlayer>, Player) SLATE_END_ARGS()
    FNvStartUi Ui;
    void Construct(const FArguments& Args) { Player = Args._Player; }
    bool Load(UNvGameReader& Reader, UWorld& World, bool bInGame)
    {
        FVector2D Size; World.GetGameViewport()->GetViewportSize(Size);
        // fix: UE side: at launch the menu opens in BeginPlay, before the viewport has a size (0 x 0): screen().resolutionconverter = 960 / 0 = inf made
        //   every box line (globals _line_thickness) infinite, so no hover highlight. The engine's start-up resolution (-ResX / -ResY, settings) is the window's size.
        if (Size.X <= 0 || Size.Y <= 0) Size = FVector2D(GSystemResolution.ResX, GSystemResolution.ResY);
        if (Player.IsValid()) { Ui.G = Player->Game(); Ui.MenuUnder = Ui.G ? Ui.G->MenuModeCode : 0; }   // for CanSave and the saves
        FString E; if (!Ui.Load(Reader, Size.X, Size.Y, bInGame, E)) { UE_LOG(LogTemp, Error, TEXT("NV_STARTMENU %s"), *E); return false; }
        // the main menu sits on the loading menu made at boot (FNvLoadingUi): its picture is the background
        bLoading = !bInGame && Loading.Load(Reader, Size.X, Size.Y, E);
        if (!bInGame && !bLoading) UE_LOG(LogTemp, Error, TEXT("NV_STARTMENU loading menu: %s"), *E);
        if (bLoading) ChildSlot[SNew(SOverlay) + SOverlay::Slot()[Loading.Menu.MakeWidget()] + SOverlay::Slot()[Ui.Menu.MakeWidget()]];
        else ChildSlot[Ui.Menu.MakeWidget()];
        UE_LOG(LogTemp, Display, TEXT("NV_STARTMENU opened ingame=%d rows=%d/%d missing=%d"), bInGame, Ui.Lists[0].Rows.Num(), Ui.Lists[1].Rows.Num(), Ui.MissingTiles.Num());
        return true;
    }
    virtual void Tick(const FGeometry&, const double, const float Dt) override
    {
        if (Held) Ui.StillDown(Held, Cursor.X);   // UpdateInterface 0x0070c4a0: while the button is held, every frame
        Ui.Tick(Dt);
        if (bLoading) Loading.Tick(Dt);
        static const bool bHoverTest = FParse::Param(FCommandLine::Get(), TEXT("NvHoverTest"));   // debug: hover New by itself once the list is on (screenshot without a mouse)
        if (bHoverTest && !Ui.Over && Ui.Enabled(0)) if (FNvTile* NewRow = Ui.RowNamed(0, ENvStart::New)) { const FVector2D C = Ui.Centre(NewRow); Ui.Hover(Ui.Hit(C.X, C.Y)); }
        if (Ui.bQuit && Player.IsValid())
            if (APlayerController* PC = Cast<APlayerController>(Player->GetController())) { Ui.bQuit = false; UE_LOG(LogTemp, Display, TEXT("NV_STARTMENU exit game")); PC->ConsoleCommand(TEXT("quit")); }   // the normal engine exit
        if (Ui.bClosed && Player.IsValid())
        {   // ~StartMenu 0x007cb5b0: flag 0x40 (HUD Opacity changed) -> HUDMainMenu_ResetHUDOpacity(fHudOpacity)
            if (Ui.bResetHudOpacity && Player->Hud()) Player->Hud()->ResetOpacity();
            const TSharedRef<SWidget> Keep = AsShared(); Player->SetPauseMenu(false);   // keeps this widget alive to the end of its own tick
            if (!Ui.PendingLoad.IsEmpty() && Ui.G)
            {   // LoadSaveEntry: the state comes from the file (UNvGame::LoadGame)
                // fix: UE side, not a game step: the level is opened again so the world, the actors and the pawn are built from the loaded state
                FString E; UWorld* W = Player->GetWorld();
                if (Ui.G->LoadGame(Ui.PendingLoad, E) && W) { UE_LOG(LogTemp, Display, TEXT("NV_STARTMENU loaded %s"), *Ui.PendingLoad); UGameplayStatics::OpenLevel(W, FName(*UGameplayStatics::GetCurrentLevelName(W))); }
                else UE_LOG(LogTemp, Error, TEXT("NV_STARTMENU load failed: %s"), *E);
                Ui.PendingLoad.Reset();
            }
            else if (Ui.bNewGame && Ui.G)
            {   // StartCharacterGeneration 0x007d32b0: the opening quest starts (UNvGame::StartNewGame); the level is opened again so the world is built for it (UE side, as the load)
                FString E; UWorld* W = Player->GetWorld(); Ui.bNewGame = false;
                if (Ui.G->StartNewGame(E) && W) { UE_LOG(LogTemp, Display, TEXT("NV_STARTMENU new game")); UGameplayStatics::OpenLevel(W, FName(*UGameplayStatics::GetCurrentLevelName(W))); }
                else UE_LOG(LogTemp, Error, TEXT("NV_STARTMENU new game failed: %s"), *E);
            }
            else if (Ui.bMainMenu && Ui.G)
            {   // StartMenu_ChooseMainMenu 0x007d0a70: the game resets to the main menu; here: no game running, then the level is opened again (UE side, as the load):
                //   ANvPlayer::BeginPlay opens the main menu and ANvWorld builds nothing until a game is started
                UWorld* W = Player->GetWorld(); Ui.bMainMenu = false; Ui.G->bStarted = false; Ui.G->MenuModeCode = 0;
                UE_LOG(LogTemp, Display, TEXT("NV_STARTMENU back to the main menu"));
                if (W) UGameplayStatics::OpenLevel(W, FName(*UGameplayStatics::GetCurrentLevelName(W)));
            }
        }
    }
    virtual bool SupportsKeyboardFocus() const override { return true; }
    FVector2D ToMenu(const FGeometry& Geo, const FPointerEvent& E)
    {   // the painter's mapping (SNvHudWidget::OnPaint): menu height = widget height, centred across
        const float Scale = Geo.GetLocalSize().Y / Ui.Menu.ScreenH();
        FVector2D P = Geo.AbsoluteToLocal(E.GetScreenSpacePosition()); P.X -= (Geo.GetLocalSize().X - Ui.Menu.ScreenW() * Scale) * 0.5f;
        return P / Scale;
    }
    virtual FReply OnMouseMove(const FGeometry& Geo, const FPointerEvent& E) override
    {
        Cursor = ToMenu(Geo, E); Ui.Hover(Ui.Hit(Cursor.X, Cursor.Y));
        return FReply::Handled();
    }
    virtual FReply OnMouseButtonDown(const FGeometry& Geo, const FPointerEvent& E) override
    {
        if (E.GetEffectingButton() == EKeys::LeftMouseButton)
        {
            Cursor = ToMenu(Geo, E); Held = Ui.Hit(Cursor.X, Cursor.Y); Ui.Click(Held, Cursor.X);
            if (bLoading) Loading.Click();          // StartMenu_MainMenuIdle 0x007d5830: mouse button 0 -> UpdateLoadingScreen
        }
        return FReply::Handled().SetUserFocus(SharedThis(this)).CaptureMouse(SharedThis(this));
    }
    virtual FReply OnMouseButtonUp(const FGeometry&, const FPointerEvent& E) override
    {
        if (E.GetEffectingButton() == EKeys::LeftMouseButton) Held = nullptr;
        return FReply::Handled().ReleaseMouseCapture();
    }
    virtual FReply OnMouseWheel(const FGeometry& Geo, const FPointerEvent& E) override
    {
        Cursor = ToMenu(Geo, E); Ui.Wheel(Ui.Hit(Cursor.X, Cursor.Y), E.GetWheelDelta(), Cursor.X, Cursor.Y);
        return FReply::Handled();
    }
    FVector2D Cursor = FVector2D::ZeroVector;   // the cursor in menu coordinates
    FNvTile* Held = nullptr;                    // the tile the left button went down on (UpdateInterface's held tile)
    virtual FReply OnKeyDown(const FGeometry&, const FKeyEvent& E) override
    {
        if (E.GetKey() == EKeys::Escape) Ui.Escape();
        return FReply::Handled();
    }
    FNvLoadingUi Loading; bool bLoading = false;   // main menu only
private:
    TWeakObjectPtr<ANvPlayer> Player;
};

// DisabledControls currently stores script argument bits, not the native byte. src: tesscriptfunctions.cpp
// Cmd_GetPlayerControlsDisabled_Execute 0x005caf40: movement,pipboy,fighting,pov,looking,rollover,sneaking.
bool AllowsControl(int32 Disabled, int32 Argument, bool bBlocked)
{
    return !bBlocked && Argument >= 0 && Argument < 7 && !(Disabled & (1 << Argument));
}

bool InputCheck(UNvGameReader&, const FString&, FString& Report)
{
    bool bOk = true;
    for (int32 Arg = 0; Arg < 7; ++Arg)
    {
        bOk &= AllowsControl(0, Arg, false) && !AllowsControl(1 << Arg, Arg, false);
        bOk &= !AllowsControl(0, Arg, true); // every input is blocked in a menu/dialogue/held state
        for (int32 Other = 0; Other < 7; ++Other) if (Other != Arg) bOk &= AllowsControl(1 << Arg, Other, false);
    }
    bOk &= !AllowsControl(0, -1, false) && !AllowsControl(0, 7, false);
    Report += TEXT("Input gate: all seven script argument flags independently suppress their controls; modal blocking suppresses all.\nHeadless only: Escape, cursor capture and actual pawn motion require runtime verification.\n");
    return bOk;
}
static FNvCheck GInputCheck(TEXT("Input"), &InputCheck);

// ================================================================================================================================
// Check "StartMenu". Run: Check-Reader.ps1 -Check StartMenu   (report: Saved/nv-check-StartMenu.txt)
// ================================================================================================================================
bool StartMenuCheck(UNvGameReader& Reader, const FString&, FString& Report)
{
    bool bOk = true;
    auto Line = [&](bool bPass, const FString& Text) { Report += FString::Printf(TEXT("%s  %s\n"), bPass ? TEXT("PASS") : TEXT("FAIL"), *Text); bOk &= bPass; };
    auto Labels = [](FNvStartUi& U, int32 L)
    {
        FString T;
        for (FNvTile* R : U.Lists[L].Rows) T += FString::Printf(TEXT("%s%s, "), *R->GetString(NvT::String), R->GetFloat(NvMenuTable::AddUserTrait(TEXT("_enabled"))) == 0.f ? TEXT(" (grey)") : TEXT(""));
        return T;
    };
    auto ClickAt = [](FNvStartUi& U, FNvTile* T) { if (!T) return (FNvTile*)nullptr; const FVector2D P = U.Centre(T); FNvTile* H = U.Hit(P.X, P.Y); U.LastClick = -1; U.Click(H); return H; };
    const bool bSaves = NvHasSaveFiles();
    auto Box = [](FNvStartUi& V) { FString T; for (FNvTile* R : V.Lists[2].Rows) T += R->GetString(NvT::String) + TEXT(", "); return T; };

    Report += TEXT("== 1. In game (Esc): the pause menu ==\n");
    {
        FNvStartUi U; FString E; const bool bLoad = U.Load(Reader, 1280, 720, true, E);
        Line(bLoad && U.MissingTiles.IsEmpty() && U.MissingText.IsEmpty(), FString::Printf(TEXT("start_menu.xml loads: %s, missing [%s], no text for [%s], unknown tags %d, unresolved %d"), bLoad ? TEXT("yes") : *E, *FString::Join(U.MissingTiles, TEXT(", ")), *FString::Join(U.MissingText, TEXT(", ")), U.Menu.Stats.UnknownTags, U.Menu.Stats.UnresolvedCount));
        if (!bLoad) return false;
        Report += FString::Printf(TEXT("  first list: %s\n  settings list: %s\n  save files found: %s\n"), *Labels(U, 0), *Labels(U, 1), bSaves ? TEXT("yes") : TEXT("no"));
        TArray<FString> Want = { TEXT("Continue"), TEXT("Save"), TEXT("Load"), TEXT("Settings"), TEXT("Help"), TEXT("Quit") }, Got;
        for (FNvTile* R : U.Lists[0].Rows) Got.Add(R->GetString(NvT::String));
        Line(Got == Want, TEXT("in-game list = the option table's flag-2 rows: Continue, Save, Load, Settings, Help, Quit"));
        Line(U.Lists[1].Rows.Num() == 4, TEXT("settings list = Gameplay, Display, Audio, Controls"));
        const int32 En = NvMenuTable::AddUserTrait(TEXT("_enabled"));
        Line(U.RowNamed(0, ENvStart::Save)->GetFloat(En) == 0.f && (U.RowNamed(0, ENvStart::Load)->GetFloat(En) == 0.f) == !bSaves && U.RowNamed(0, ENvStart::Continue)->GetFloat(En) != 0.f,
            TEXT("Save grey (no save writer); Load grey when no save files; Continue on in game"));
        U.Tick(0.3f);
        Line(U.Tiles[0]->GetFloat(NvMenuTable::AddUserTrait(TEXT("_alpha"))) == 255.f && U.Tiles[0]->GetFloat(NvT::Visible) != 0.f, TEXT("FadeTile(0): the first list fades in to _alpha 255 and shows"));
        FNvTile* Set = U.RowNamed(0, ENvStart::Settings);
        Report += FString::Printf(TEXT("  Settings row: x %g y %g w %g h %g target %g; list x %g y %g w %g h %g\n"), U.Centre(Set).X, U.Centre(Set).Y, Set->GetFloat(NvT::Width), Set->GetFloat(NvT::Height), Set->GetFloat(NvT::Target), U.Tiles[0]->GetFloat(NvT::X), U.Tiles[0]->GetFloat(NvT::Y), U.Tiles[0]->GetFloat(NvT::Width), U.Tiles[0]->GetFloat(NvT::Height));
        Line(Set->GetFloat(NvT::Target) != 0.f && U.RowNamed(0, ENvStart::Save)->GetFloat(NvT::Target) == 0.f, TEXT("XML: an enabled row is a click target, a grey row is not"));
        FNvTile* H = ClickAt(U, Set); U.Tick(0.3f);
        Line(H == Set && U.Enabled(1) && !U.Enabled(0) && U.Tiles[1]->GetFloat(NvT::Visible) != 0.f && U.Tiles[5]->GetFloat(NvT::Visible) != 0.f, TEXT("click on Settings: the settings list and Back fade in, the first list is off"));
        ClickAt(U, U.Tiles[5]); U.Tick(0.3f);
        Line(!U.Enabled(1) && U.Enabled(0) && U.Tiles[1]->GetFloat(NvT::Visible) == 0.f && !U.bClosed, TEXT("click on Back: the settings list fades out, the first list is on again"));
        {   // the Load list (StartMenu_ChooseLoad 0x007d0680 -> PrepSaveLoad): one row per save file, shown
            U.LastClick = -1; FNvTile* LoadRow = U.RowNamed(0, ENvStart::Load); FNvTile* LH = ClickAt(U, LoadRow); U.Tick(0.3f);
            FString Rows; for (FNvTile* R : U.Lists[4].Rows)
            {
                Rows += FString::Printf(TEXT("[visible %g x %g y %g w %g h %g:"), R->GetFloat(NvT::Visible, 1.f), R->ScreenPos().X, R->ScreenPos().Y, R->GetFloat(NvT::Width), R->GetFloat(NvT::Height));
                for (FNvTile* K : R->Children) Rows += FString::Printf(TEXT(" %s '%s' vis %g alpha %g w %g h %g;"), *K->Name, *K->GetString(NvT::String), K->GetFloat(NvT::Visible, 1.f), K->GetFloat(NvT::Alpha, 255.f), K->GetFloat(NvT::Width), K->GetFloat(NvT::Height));
                Rows += TEXT("] ");
            }
            Rows += FString::Printf(TEXT("list _alpha %g"), U.Tiles[6] ? U.Tiles[6]->GetFloat(NvMenuTable::AddUserTrait(TEXT("_alpha"))) : -1.f);
            Report += FString::Printf(TEXT("  Load click hit '%s'; list tile visible %g alpha %g; rows: %s\n"), LH ? *LH->Name : TEXT("nothing"), U.Tiles[6] ? U.Tiles[6]->GetFloat(NvT::Visible) : -1.f, U.Tiles[6] ? U.Tiles[6]->GetFloat(NvT::Alpha, 255.f) : -1.f, *Rows);
            Line(!bSaves || (LH == LoadRow && U.Lists[4].Rows.Num() == NvSaveFiles().Num() && U.Tiles[6]->GetFloat(NvT::Visible) != 0.f), TEXT("click on Load: one row per save file, the list shows"));
            ClickAt(U, U.Tiles[5]); U.Tick(0.3f);
        }
        // the four settings pages (PopulateList): rows, values, an arrow click writes the setting; the check puts the value back and saves nothing
        {
            const int32 WantRows[] = { 7, 17, 6, 3 }; const ENvStart Pages[] = { ENvStart::Gameplay, ENvStart::Display, ENvStart::Audio, ENvStart::Controls };
            for (int32 P = 0; P < 4; ++P)
            {
                U.LastClick = -1; ClickAt(U, Set); U.Tick(0.3f);
                FNvTile* Page = ClickAt(U, U.RowNamed(1, Pages[P])); U.Tick(0.3f);
                FString Vals; for (int32 R = 0; R < U.Lists[3].Rows.Num(); ++R) { FNvTile* T = U.Lists[3].Rows[R]; Vals += FString::Printf(TEXT("%s=%s, "), *T->GetString(NvT::String), U.Lists[3].Opt[R] >= 0 && NvUserOpts()[U.Lists[3].Opt[R]].Type == 2 ? *FString::Printf(TEXT("%g/%g"), T->GetFloat(NvMenuTable::AddUserTrait(TEXT("user0"))), T->GetFloat(NvMenuTable::AddUserTrait(TEXT("user3")))) : *T->GetString(NvMenuTable::AddUserTrait(TEXT("user0")))); }
                FNvTile* Bar = U.Lists[3].Tile ? U.Lists[3].Tile->FindChildByName(TEXT("lb_scrollbar")) : nullptr;
                Report += FString::Printf(TEXT("  %s page: %s(scroll pages %g)\n"), Page ? *Page->GetString(NvT::String) : TEXT("?"), *Vals, Bar ? Bar->GetFloat(NvMenuTable::AddUserTrait(TEXT("_number_of_items"))) : -1.f);
                Line(Page && U.MissingText.IsEmpty() && U.Enabled(3) && !U.Enabled(1) && U.Lists[3].Rows.Num() == WantRows[P] && U.Tiles[2]->GetFloat(NvT::Visible) != 0.f, FString::Printf(TEXT("click on page %d: %d rows in the options box (the 360 Controller / Vibration rows are left out with no pad)"), P, WantRows[P]));
                if (Pages[P] == ENvStart::Audio && U.Lists[3].Rows.Num())
                {
                    FNvTile* Master = U.Lists[3].Rows[0]; const int32 I = U.Lists[3].Opt[0]; const int32 Before = U.OptVal[I];
                    U.Hover(Master); FNvTile* Left = FNvStartUi::ChildId(Master, 100);
                    FNvTile* H2 = Left ? ClickAt(U, Left) : nullptr;
                    const double Vol = NvIniNumber(TEXT("Audio"), TEXT("fDefaultMasterVolume"), -1.0);
                    Line(H2 == Left && U.OptVal[I] == Before - 1 && Master->GetFloat(NvMenuTable::AddUserTrait(TEXT("user0"))) == Before - 1 && FMath::IsNearlyEqual(Vol, (Before - 1) / 25.0, 1e-4) && U.bOptionsDirty,
                        FString::Printf(TEXT("Master volume: the left arrow steps %d -> %d ticks and writes fDefaultMasterVolume %g"), Before, U.OptVal[I], Vol));
                    // the button held on the bar (still down): HandleSliderTileInput sets the value from the cursor's x
                    FNvTile* BarT = FNvStartUi::ChildId(Master, 0x66);
                    if (BarT) { const FVector2D C = U.Centre(BarT); U.StillDown(BarT, C.X); }
                    Line(BarT && U.OptVal[I] == 13, FString::Printf(TEXT("Master: the button held at the middle of its bar gives %d of 25 ticks"), U.OptVal[I]));
                    U.OptVal[I] = Before; NvOptWrite(NvUserOpts()[I], Before); U.bOptionsDirty = false;   // put it back, save nothing
                }
                if (Pages[P] == ENvStart::Display && U.Lists[3].Rows.Num())
                {   // the wheel over the list: wheelmoved on the list box, its scrollbar steps one page
                    FNvTile* Sb = U.Lists[3].Tile->FindChildByName(TEXT("lb_scrollbar")); const int32 Cv = NvMenuTable::AddUserTrait(TEXT("_current_value"));
                    const float Before = Sb ? Sb->GetFloat(Cv) : -1.f; const FVector2D C = U.Centre(U.Lists[3].Rows[0]);
                    U.Wheel(U.Hit(C.X, C.Y), -1.f, C.X, C.Y);
                    Line(Sb && Sb->GetFloat(Cv) == Before + 1.f, FString::Printf(TEXT("the wheel down over the Display list scrolls it: _current_value %g -> %g"), Before, Sb ? Sb->GetFloat(Cv) : -1.f));
                }
                FNvTile* BackHit = ClickAt(U, U.Tiles[5]); U.Tick(0.3f);   // a real click on the Back button (main_back_button, id 5)
                Line(!U.Enabled(3) && U.Enabled(1) && U.Tiles[2]->GetFloat(NvT::Visible) == 0.f, FString::Printf(TEXT("click on Back from the options box: it fades out, the settings list is on again (hit '%s')"), BackHit ? *BackHit->Name : TEXT("nothing")));
                U.Back(); U.Tick(0.3f);
            }
        }
        ClickAt(U, U.RowNamed(0, ENvStart::Quit)); U.Tick(0.3f);
        Report += FString::Printf(TEXT("  confirm box: '%s' [%s] at x %g y %g w %g, warning shown %g\n"), *U.Tiles[8]->GetString(NvT::String), *Box(U), U.Tiles[7]->GetFloat(NvT::X), U.Tiles[7]->GetFloat(NvT::Y), U.Tiles[7]->GetFloat(NvT::Width), U.Tiles[20]->GetFloat(NvT::Visible));
        Line(Box(U) == TEXT("Main Menu, Exit Game, Cancel, ") && U.Enabled(2) && U.Tiles[7]->GetFloat(NvT::Visible) != 0.f && U.Tiles[20]->GetFloat(NvT::Visible) != 0.f,
            TEXT("click on Quit in game: the quit box with Main Menu, Exit Game, Cancel and the unsaved-progress warning"));
        H = ClickAt(U, U.RowNamed(2, ENvStart::Cancel)); U.Tick(0.3f);
        Line(H && !U.Enabled(2) && U.Enabled(0) && U.Tiles[7]->GetFloat(NvT::Visible) == 0.f && !U.bQuit, TEXT("click on Cancel: the box fades out, the first list is on again"));
        ClickAt(U, U.RowNamed(0, ENvStart::Quit)); U.Tick(0.3f);
        H = ClickAt(U, U.RowNamed(2, ENvStart::ExitGame));
        Line(H && U.bQuit, TEXT("click on Exit Game asks for the normal engine exit"));
        U.bQuit = false; U.Back(); U.Tick(0.3f);
        ClickAt(U, U.RowNamed(0, ENvStart::Quit)); U.Tick(0.3f);
        H = ClickAt(U, U.RowNamed(2, ENvStart::MainMenu));
        Line(H && U.bMainMenu && U.bClosed && U.Pending.IsEmpty(), TEXT("click on Main Menu closes the menu and asks for the reset to the main menu (StartMenu_ChooseMainMenu)"));
        U.bMainMenu = U.bClosed = false; U.Back(); U.Tick(0.3f);
        H = ClickAt(U, U.RowNamed(0, ENvStart::Continue));
        Line(H && U.bClosed, TEXT("click on Continue in game closes the menu (CloseStartMenu)"));
        FNvStartUi U2; U2.Load(Reader, 1280, 720, true, E); U2.Escape();
        Line(U2.bClosed, TEXT("Esc closes the in-game menu (UpdateInterface)"));
    }
    Report += TEXT("== 2. At launch: the main menu ==\n");
    {
        FNvStartUi U; FString E; U.Load(Reader, 1280, 720, false, E);
        Report += FString::Printf(TEXT("  first list: %s\n"), *Labels(U, 0));
        TArray<FString> Want = { TEXT("Continue"), TEXT("New"), TEXT("Load"), TEXT("Settings"), TEXT("Credits"), TEXT("Downloadable Content"), TEXT("Quit") }, Got;
        for (FNvTile* R : U.Lists[0].Rows) Got.Add(R->GetString(NvT::String));
        Line(Got == Want, TEXT("main list = the option table's flag-1 rows"));
        Line(!U.Enabled(0) && U.Tiles[3] && U.Tiles[3]->GetFloat(NvT::Alpha) == 0.f, TEXT("at open: the title (tile 3) is at alpha 0 and the main list is off"));
        U.Tick(0.f); U.Tick(1.f); U.Tick(0.f); U.Tick(0.3f);   // StartMenu_MainMenuIdle: the title fades in over 1 s, then the main list
        Line(U.Tiles[3]->GetFloat(NvT::Alpha) == 255.f && U.Enabled(0) && U.Tiles[0]->GetFloat(NvMenuTable::AddUserTrait(TEXT("_alpha"))) == 255.f,
            FString::Printf(TEXT("MainMenuIdle: title alpha %g, main list on %d, _alpha %g"), U.Tiles[3]->GetFloat(NvT::Alpha), U.Enabled(0), U.Tiles[0]->GetFloat(NvMenuTable::AddUserTrait(TEXT("_alpha")))));
        {   // the mouse over New: the list's highlight box shows on that row
            FNvTile* NewRow = U.RowNamed(0, ENvStart::New); const FVector2D C = U.Centre(NewRow); FNvTile* H = U.Hit(C.X, C.Y); U.Hover(H); U.Tick(0.f);
            FNvTile* HiBox = U.Tiles[0]->FindChildByName(TEXT("lb_highlight_box"));
            if (HiBox) { Report += FString::Printf(TEXT("  highlight box: x %g y %g w %g h %g alpha %g clips %g\n"), HiBox->GetFloat(NvT::X), HiBox->GetFloat(NvT::Y), HiBox->GetFloat(NvT::Width), HiBox->GetFloat(NvT::Height), HiBox->GetFloat(NvT::Alpha), HiBox->GetFloat(NvT::Clips));
                for (FNvTile* K : HiBox->Children) Report += FString::Printf(TEXT("    %s: visible %g x %g y %g w %g h %g alpha %g file '%s'\n"), *K->Name, K->GetFloat(NvT::Visible), K->GetFloat(NvT::X), K->GetFloat(NvT::Y), K->GetFloat(NvT::Width), K->GetFloat(NvT::Height), K->GetFloat(NvT::Alpha), *K->GetString(NvT::FileName)); }
            Line(H == NewRow && HiBox && HiBox->GetFloat(NvT::Visible) != 0.f, FString::Printf(TEXT("mouse over New: hit '%s', highlight box visible %g y %g (row y %g), items %g"), H ? *H->Name : TEXT("nothing"),
                HiBox ? HiBox->GetFloat(NvT::Visible) : -1.f, HiBox ? HiBox->GetFloat(NvT::Y) : -1.f, NewRow->GetFloat(NvT::Y), U.Tiles[0]->FindChildByName(TEXT("lb_scrollbar")) ? U.Tiles[0]->FindChildByName(TEXT("lb_scrollbar"))->GetFloat(NvMenuTable::AddUserTrait(TEXT("_number_of_items"))) : -1.f));
        }
        {   // the background: the loading menu under the main menu runs the boot screens and stops on main_background
            FNvLoadingUi L; FString LE; const bool bL = L.Load(Reader, 1280, 720, LE);
            const FString Seqs = FString::Join(L.Seqs.Array(), TEXT(", "));
            Report += FString::Printf(TEXT("  loading menu: %s; screens [%s]; nif sequences [%s]\n"), bL ? TEXT("loaded") : *LE, *FString::Join(L.Screens, TEXT(", ")), *Seqs);
            auto Shown = [&]() { FNvTile* T = L.Tiles[32] && L.Tiles[32]->GetFloat(NvT::Alpha) >= L.Tiles[33]->GetFloat(NvT::Alpha) ? L.Tiles[32] : L.Tiles[33]; return T ? T->GetString(NvT::FileName) : FString(); };
            FString Seen; FString Last;
            for (int32 I = 0; bL && I < 60 * 40; ++I) { L.Tick(1.f / 60.f); const FString S = Shown(); if (S != Last && L.Get(4) == false) { Seen += S + TEXT(" > "); Last = S; } }
            const bool bEnd = bL && L.Get(0) && Shown().EndsWith(TEXT("main_background.dds")) && FMath::Max(L.Tiles[32]->GetFloat(NvT::Alpha), L.Tiles[33]->GetFloat(NvT::Alpha)) == 255.f && L.Menu.MenuTile()->GetFloat(NvT::Alpha) == 255.f;
            Line(bL && L.Screens.Num() == 5 && bEnd && L.Tiles[0] && L.Tiles[32] && L.Tiles[33], FString::Printf(TEXT("background: boot screens then main_background stays (40 s): %s"), *Seen));
            FNvLoadingUi C; FString CE; C.Load(Reader, 1280, 720, CE); for (int32 I = 0; I < 60; ++I) C.Tick(1.f / 60.f);
            for (int32 I = 0; I < 60 * 8; ++I) { C.Click(); C.Tick(1.f / 60.f); }   // the button held: MainMenuIdle asks every frame, the jump waits for a frame with no sequence playing
            const FNvTile* CT = C.Tiles[32] && C.Tiles[32]->GetFloat(NvT::Alpha) >= C.Tiles[33]->GetFloat(NvT::Alpha) ? C.Tiles[32] : C.Tiles[33];
            Line(CT && CT->GetString(NvT::FileName).EndsWith(TEXT("main_background.dds")), FString::Printf(TEXT("background: a click jumps to main_background (UpdateLoadingScreen): %s"), CT ? *CT->GetString(NvT::FileName) : TEXT("none")));
        }
        {   // Downloadable Content: the list of plugins with a .NAM file, then Back
            U.LastClick = -1; FNvTile* DH = ClickAt(U, U.RowNamed(0, ENvStart::Downloads)); U.Tick(0.3f);
            FString Names; for (FNvTile* R : U.Lists[5].Rows) Names += R->GetString(NvT::String) + TEXT(", ");
            Line(DH && U.Enabled(5) && !U.Enabled(0) && U.Tiles[14]->GetFloat(NvT::Visible) != 0.f && U.Tiles[5]->GetFloat(NvT::Visible) != 0.f && U.Lists[5].Rows.Num() > 1 && U.Pending.IsEmpty(),
                FString::Printf(TEXT("click on Downloadable Content: the list and Back fade in: %s"), *Names));
            U.LastClick = -1; FNvTile* BH = ClickAt(U, U.Tiles[5]); U.Tick(0.3f);
            Line(BH && !U.Enabled(5) && U.Enabled(0) && U.Tiles[14]->GetFloat(NvT::Visible) == 0.f, TEXT("click on Back: the downloads list fades out, the first list is on again"));
        }
        U.LastClick = -1; ClickAt(U, U.RowNamed(0, ENvStart::Quit)); U.Tick(0.3f);
        Line(Box(U) == TEXT("Exit Game, Cancel, ") && U.Tiles[20]->GetFloat(NvT::Visible) == 0.f, FString::Printf(TEXT("click on Quit at the main menu: Exit Game, Cancel, no warning (%s)"), *Box(U)));
    }
    return bOk;
}
static FNvCheck GStartMenuCheck(TEXT("StartMenu"), &StartMenuCheck);
}

bool ANvPlayer::ControlAllowed(int32 Argument) const
{
    UNvGame* G = Game();
    const APlayerController* PC = Cast<APlayerController>(GetController());
    const bool bBlocked = bHeld || PauseWidget.IsValid() || (PC && PC->IsPaused()) ||
        (G && (G->MenuModeCode != 0 || G->bUiBlocking || NvActiveConversation(*G)));
    return AllowsControl(G ? G->DisabledControls : 0, Argument, bBlocked);
}

void ANvPlayer::SetPauseMenu(bool bOpen)
{
    APlayerController* PC = Cast<APlayerController>(GetController());
    UGameViewportClient* View = GetWorld() ? GetWorld()->GetGameViewport() : nullptr;
    UNvGame* G = Game();
    if (bOpen)
    {
        if (PauseWidget.IsValid() || !PC || !View || !G || !G->Reader || G->bUiBlocking) return;
        if (FParse::Param(FCommandLine::Get(), TEXT("NvTrace"))) UE_LOG(LogTemp, Display, TEXT("NVTRACE pause open prior menu=%d disabled=%02x"), G->MenuModeCode, G->DisabledControls);
        TSharedRef<SNvStart> W = SNew(SNvStart).Player(TWeakObjectPtr<ANvPlayer>(this));
        if (!W->Load(*G->Reader, *GetWorld(), G->bStarted)) return;   // InitStartMenu 0x007cb7d0: no game running = the main menu, else the in-game menu
        bPauseWasActive = PC->IsPaused();
        MenuBeforePause = G->MenuModeCode; G->MenuModeCode = 1013; // src: interfacemanager.cpp StartMenu_GetClassStatic 0x0070ede0 = 0x3f5
        PauseWidget = W;
        View->AddViewportWidgetContent(W, 100); // UE overlay layer
        PC->SetPause(true);
        PC->SetInputMode(FInputModeUIOnly().SetWidgetToFocus(W));
        // fix: UE side, not a game step: at launch the window's first activation would make the game view take the mouse (bCaptureMouseOnLaunch,
        //   FSceneViewport::OnViewportActivated), so the menu gets no mouse moves and shows no hover. The menu owns the mouse while it is open.
        if (FSceneViewport* SV = View->GetGameViewport()) SV->SetPlayInEditorGetsMouseControl(false);
        PC->bShowMouseCursor = true;
        FSlateApplication::Get().SetKeyboardFocus(W);
        StopJump(); OnFireRelease();
    }
    else if (PauseWidget.IsValid())
    {
        if (View) View->RemoveViewportWidgetContent(PauseWidget.ToSharedRef());
        PauseWidget.Reset();
        if (FParse::Param(FCommandLine::Get(), TEXT("NvTrace"))) UE_LOG(LogTemp, Display, TEXT("NVTRACE pause close restore menu=%d"), MenuBeforePause);
        if (G) G->MenuModeCode = MenuBeforePause;
        if (PC)
        {
            PC->SetPause(bPauseWasActive);
            const bool bOtherUi = G && (G->MenuModeCode != 0 || G->bUiBlocking || NvActiveConversation(*G));
            if (bOtherUi) PC->SetInputMode(FInputModeGameAndUI()); else PC->SetInputMode(FInputModeGameOnly());
            PC->bShowMouseCursor = bOtherUi;
        }
    }
}

bool ANvPlayer::ShowPauseSettings()
{   // the integration test's Settings step: the same transition as clicking Settings
    if (!PauseWidget.IsValid()) return false;
    StaticCastSharedPtr<SNvStart>(PauseWidget)->Ui.ChooseSettings();
    return true;
}
