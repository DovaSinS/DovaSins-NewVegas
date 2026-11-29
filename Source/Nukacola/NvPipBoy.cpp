// The Pip-Boy (area "PipBoy"): opening and closing it, its three main tabs STATS / ITEMS / DATA.
//   1. rules: open / close / switch tab, ported from the game's interface code (UNvGame state only)
//   2. the Slate widget + the world part that shows the open tab's own menu XML (runtime only)
//   3. check "PipBoy"
// Not yet: the tab contents (StatsMenu / InventoryMenu / MapMenu fill-in code) and the 3D arm (FOPipboyManager); see the U_ entries.
#include "NvGame.h"
#include "NvPlayer.h"
#include "NvMenu.h"
#include "NvWorld.h"
#include "NvScript.h"
#include "NvSound.h"
#include "NvRules.h"
#include "NvForms.h"
#include "NvCharGen.h"           // NvChar::AvText: an actor value's AVIF name
#include "NvActors.h"            // ANvActor first-person mode: the arm that holds the Pip-Boy
#include "NvPackages.h"          // NvFindIdleForObject: the waiver idle pick
#include "Camera/CameraComponent.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Slate/WidgetRenderer.h"
#include "RenderingThread.h"     // BeginCleanup
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Components/InputComponent.h"
#include "GameFramework/PlayerController.h"
#include "Framework/Application/SlateApplication.h"
#include "Widgets/SCompoundWidget.h"
#include "Input/Events.h"
#include "InputCoreTypes.h"
#include "UObject/StrongObjectPtr.h"
#include "Engine/Engine.h"
#include "Components/CapsuleComponent.h"
#include "EngineUtils.h"            // TActorIterator (nv.PipArm)
#include "Camera/PlayerCameraManager.h"
#include "Components/PoseableMeshComponent.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/KismetRenderingLibrary.h"            // the screen effect pass (DrawMaterialToRenderTarget)
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"

// The live Pip-Boy state on UNvGame (UNvGame::PipBoy, made on first use).
struct FNvPipBoy
{
    bool bOpen = false;
    int32 LastTab = 0;       // trait 6001 of the interface tile (InterfaceManager_GetLastPipboyTab 0x00705dd0); 0 = never opened
    int32 Serial = 0;        // bumps on every open / tab change: the UE side reloads the tab's XML
    int32 Hum = 0;           // the hum loop's sound handle (OpenPipboyMenu 0x007f8010: the BSSoundHandle the open menu keeps); 0 = none
    int32 DataPage = 4;     // src: Interface_SetMainMenuDefaults 0x00705b70 default map page 4; MapMenu::UpdateCurrentPage 0x0079af30 maps 32..36 to Local Map, World Map, Quests, Misc, Radio
    int64 DataQuest = 0;     // the quest picked on the Quests page (its objectives show); 0 = none
    int32 ItemsPage = 0;     // ITEMS page 0 Weapons, 1 Apparel, 2 Aid, 3 Misc, 4 Ammo (InventoryMenu::m_iCurrentTab; tile ids 24..28)
    int32 StatsPage = 0;     // STATS sub-page 0 Status, 1 S.P.E.C.I.A.L., 2 Skills, 3 Perks, 4 General (InterfaceManager_SetStatsPageNumbe, interface.cpp 0x00705b70)
    int32 StatsInfoAv = -1;  // the actor value whose card shows (UpdateStatsDisplay 0x007dc7e0); -1 = tile 25 hidden. Kept here: the UE side reloads the XML on a change
};

namespace NvPip
{
constexpr int32 Stats = 1003, Items = 1002, Data = 1023;   // src: interface.cpp enumMenus eStatsMenu 1003, eInventoryMenu 1002, eMapMenu 1023 (0x3eb, 0x3ea, 0x3ff)

FNvPipBoy& State(UNvGame& G) { if (!G.PipBoy) G.PipBoy = MakeShared<FNvPipBoy>(); return *G.PipBoy; }
bool IsTab(int32 M) { return M == Stats || M == Items || M == Data; }
const TCHAR* XmlOf(int32 M)
{
    for (const FNvMenuClass& C : NvMenuTable::Classes()) if (C.MenuId == M) return C.Xml;   // the NvMenu.cpp class table: stats_menu.xml, inventory_menu.xml, map_menu.xml
    return TEXT("");
}
void Sound(UNvGame& G, const TCHAR* Edid) { if (const int64 S = G.FormByEditorId(TEXT("SOUN"), Edid)) G.OnSound.Broadcast(S, 0); }

// port: 0x007f8010 PipboyMenuTransitions::OpenPipboyMenu part: the sound steps, in the game's order: the old hum handle is stopped and given back, the loop
// UIPipBoyHumLP starts (flags 0x31), then StartBurst. The game calls it through the menu's vtable (no direct call in the exe); it runs here where our Open does,
// as ClosePipboyMenu does for Close. Left out: the refraction flag, ResetColors, Interface_IsolateMenuElements, OnMenuOpen_007fb040 (the menu light),
// the get-hit image-space modifier stop + AllowGetHit(0), the blood splatter alpha: U_PipHum.
// port: 0x007fb150 FORenderedMenu::StartBurst part: the burst's sound: UIPipBoyStatic (flags 0x121) when RandomBoolean(chance) (0x004dff00: chance >= a random 0..1).
// Left out: the burst on the screen (duration fDefaultBurstDuration:InterfaceFX, intensity fDefaultBurstIntensity:InterfaceFX): U_PipHum.
void OpenSounds(UNvGame& G)
{
    FNvPipBoy& P = State(G);
    NvAudio::Stop(G, P.Hum);
    P.Hum = NvAudio::Play(G, TEXT("UIPipBoyHumLP"), 0x31);   // src: OpenPipboyMenu 0x007f8010: GetSoundHandleByEditorID("UIPipBoyHumLP", 0x31).Play(false); 0x31 = 2D | looping | 0x20
    const float BurstSoundChance = 0.5f;                     // src: OpenPipboyMenu 0x007f8010: StartBurst(duration, intensity, 0.5f)
    if (BurstSoundChance >= FMath::FRand()) NvAudio::Play(G, TEXT("UIPipBoyStatic"), 0x121);   // src: StartBurst 0x007fb150: GetSoundHandleByEditorID("UIPipBoyStatic", 0x121).Play(false); g_burstSoundEnabled is 1 here
}

// HandleMenuKeyInput 0x00703500: the last tab (trait 6001); 0 (never opened) = the stats menu 0x3eb.
// The key press is gated by the player's control flag 1 (ANvPlayer::ControlAllowed, DisablePlayerControls argument 2 "pipboy").
bool Open(UNvGame& G, int32 Tab = 0)
{
    FNvPipBoy& P = State(G);
    if (P.bOpen || G.MenuModeCode != 0 || G.bUiBlocking) return false;
    if (P.LastTab == 0 && P.DataPage == 0) P.DataPage = 4;   // live-update migration: Interface_SetMainMenuDefaults 0x00705b70 + UpdateCurrentPage 0x0079af30
    if (!IsTab(Tab)) Tab = P.LastTab ? P.LastTab : Stats;
    P.bOpen = true; P.LastTab = Tab; ++P.Serial;
    G.MenuModeCode = Tab;                     // the open tab is the top menu: scripts see MenuMode <tab id>, game-mode blocks stop (NvGame.cpp Tick)
    Sound(G, TEXT("UIPipBoyAccessUp"));       // src: interfacemanager.cpp UpdatePipboyWaiver 0x0070ee80 line 4310, GetSoundHandleByEditorID("UIPipBoyAccessUp", 0x121)
    OpenSounds(G);
    return true;
}
// port: 0x007f8170 PipboyMenuTransitions::ClosePipboyMenu part: the access-down sound, then the hum stops and its handle is given back.
// Left out: the refraction flag, the arm's animation groups (NvPipBoy's UE side plays the idle), FUN_007fa010(0), the tile visibility and menu state resets, AllowGetHit(1).
bool Close(UNvGame& G)
{
    FNvPipBoy& P = State(G);
    if (!P.bOpen) return false;
    P.bOpen = false; ++P.Serial;
    if (IsTab(G.MenuModeCode)) G.MenuModeCode = 0;     // Open needs no other menu, so under the Pip-Boy is 0; a menu a script opened meanwhile is kept
    Sound(G, TEXT("UIPipBoyAccessDown"));     // src: ClosePipboyMenu 0x007f8170, GetSoundHandleByEditorID("UIPipBoyAccessDown", 0x121)
    NvAudio::Stop(G, P.Hum);                  // src: ClosePipboyMenu 0x007f8170: the hum handle's Stop + Release
    return true;
}
// src: interfacemanager.cpp fnv_0070c4a0 (line 3126 on): the Pip-Boy key opens when closed (QueueHudCallback) and closes when open (HandleCallbackOrStore(0)).
bool Toggle(UNvGame& G) { return State(G).bOpen ? Close(G) : Open(G); }
// src: same function, line 3160 on: a tab key opens the Pip-Boy at that tab when closed; when open, the same tab closes it, another tab
// switches (ShowStatsMenu / Interface_SetInventoryMenuVisible / UpdatePipboyMapVisibility, which store the tab in trait 6001: interface.cpp line 3213).
bool SetTab(UNvGame& G, int32 Tab)
{
    FNvPipBoy& P = State(G);
    if (!IsTab(Tab)) return false;
    if (!P.bOpen) return Open(G, Tab);
    if (P.LastTab == Tab) return Close(G);
    P.LastTab = Tab; ++P.Serial; G.MenuModeCode = Tab;
    return true;
}
// src: interfacemanager.cpp line 3163: HandleHotkeyInput(0x3b / 0x3c / 0x3d) = stats / inventory / map.
// The three numbers are the DirectInput key codes of F1 / F2 / F3: doc https://learn.microsoft.com/en-us/previous-versions/windows/desktop/ee418641(v=vs.85) (not confirmed in the game code)
int32 TabOfKey(const FKey& K) { return K == EKeys::F1 ? Stats : K == EKeys::F2 ? Items : K == EKeys::F3 ? Data : 0; }
// src: StatsMenu PageMenuMethods::SetPage 0x007dff40: pages 0..4 only
// port: 0x007dff40 PageMenuMethods::SetPage part: page 0..4, trait 0x1004 = the page (FillStats), page 1 shows the Strength card (5), page 2 the Barter card (0x20),
// pages 0 / 4 hide tile 25. Left out: StartBurst (3D arm), PlayPipboyPageSound(1), RefreshHealingOptions, page 3's UpdateScrollBar(first perk) (the card is left as it was).
bool SetStatsPage(UNvGame& G, int32 Page)
{
    if (Page < 0 || Page > 4) return false;
    FNvPipBoy& P = State(G); P.StatsPage = Page;
    if (Page == 1) P.StatsInfoAv = 5; else if (Page == 2) P.StatsInfoAv = 0x20; else if (Page != 3) P.StatsInfoAv = -1;
    return true;
}

// ---- ITEMS rules (inventorymenu.cpp)
// The record signature of the game's form type numbers the filter tests (GNvFormTypeNames, NvConditionsTable.cpp): 24 ARMO, 25 BOOK, 26 CLOT,
// 29 INGR, 40 WEAP, 41 AMMO, 46 KEYM, 47 ALCH.
// src: InventoryMenu_FilterFunc 0x00782620 (true = left out): non-playable biped items (TESBipedModelForm_GetPlayable 0x00480d90: BMDT general
// flag 0x40), gold (TESContainer_IsGold 0x00481f10: form id 0xF) and keys (46, the key ring) never show; then by page.
bool ShowsOnPage(UNvGame& G, int64 Item, int32 Page)
{
    if (Item == 0xF) return false;
    const FString Sig = G.FormSig(Item);
    if (Sig == TEXT("KEYM")) return false;
    if (Sig == TEXT("ARMO") || Sig == TEXT("CLOT"))
    {
        FNvRecord R; FString E; NvForms::FArmor A;
        if (G.Reader->ReadRecord(Item, R, E) && NvForms::NvReadArmor(*G.Reader, R, A, E) && (A.GeneralFlags & 0x40)) return false;
    }
    switch (Page)
    {
    case 0: return Sig == TEXT("WEAP");
    case 1: return Sig == TEXT("ARMO") || Sig == TEXT("CLOT");
    case 2: return Sig == TEXT("INGR") || Sig == TEXT("ALCH") || Sig == TEXT("BOOK");
    case 3: return !(Sig == TEXT("WEAP") || Sig == TEXT("ARMO") || Sig == TEXT("CLOT") || Sig == TEXT("INGR") || Sig == TEXT("ALCH") || Sig == TEXT("AMMO") || Sig == TEXT("BOOK"));
    case 4:
        if (Sig != TEXT("AMMO")) return false;
        // the FLST whose editor id is the exe string at 0x010722f4, "RegeneratingAmmo" (GetConditionIndex >= 0 = in the list: left out)
        if (const int64 L = G.FormByEditorId(TEXT("FLST"), TEXT("RegeneratingAmmo")))
        {
            FNvRecord R; FString E;
            if (G.Reader->ReadRecord(L, R, E)) for (const FNvField& F : R.Fields) if (F.Signature == TEXT("LNAM") && F.Bytes.Num() >= 4 && int64(*(const uint32*)F.Bytes.GetData()) == Item) return false;
        }
        return true;
    }
    return false;
}
// src: Select 0x00780140 case 24..28: a page button sets m_iCurrentTab (and InterfaceManager::SetInventoryPageNumber)
bool SetItemsPage(UNvGame& G, int32 Page) { if (Page < 0 || Page > 4) return false; State(G).ItemsPage = Page; return true; }
// src: MapMenu::UpdateCurrentPage 0x0079af30: display modes 32..36 (the tab buttons' ids, MapMenu_Create 0x00796b90)
bool SetDataPage(UNvGame& G, int32 Page) { if (Page < 0 || Page > 4) return false; FNvPipBoy& P = State(G); if (P.DataPage != Page) P.DataQuest = 0; P.DataPage = Page; return true; }
FString NoteReadKey(int64 Note) { return FString::Printf(TEXT("PipBoy.ReadNote.%08X"), uint32(Note)); }
bool IsNoteRead(UNvGame& G, int64 Note) { return G.Player().Misc.FindRef(NoteReadKey(Note)) != 0.f; }
void UpdateNoteRead(UNvGame& G, float Dt)
{
    FNvPipBoy& P = State(G);
    if (!P.bOpen || P.LastTab != Data || P.DataPage != 3 || !G.Notes.Contains(P.DataQuest)) return;
    if (IsNoteRead(G, P.DataQuest)) return;
    FNvRecord R; FString E; NvForms::FItemForm N;
    if (!G.Reader->ReadRecord(P.DataQuest, R, E) || !NvForms::NvReadItemForm(*G.Reader, R, N, E) || (N.NoteType != 1 && N.NoteType != 2)) return;
    const FString ElapsedKey(TEXT("PipBoy.NoteReadElapsed"));
    float& Elapsed = G.Player().Misc.FindOrAdd(ElapsedKey);
    Elapsed += FMath::Max(0.f, Dt);
    // src: MapMenu::UpdateDialog 0x0079a130 waits DAT_011d47bc * 1000 ms before SetRead(true); generated initializer default is 1.0f.
    if (Elapsed >= 1.f && !IsNoteRead(G, P.DataQuest))
    {
        G.Player().Misc.Add(NoteReadKey(P.DataQuest), 1.f); ++P.Serial;
    }
}
// Select case 29 (the list row) -> RefreshInventorySelection 0x00780d60: equip or take off. Here: the same state change the script
// commands EquipItem / UnequipItem make (NvScriptWorld.cpp), for weapons and apparel; see U_ItemsEquip.
bool ToggleEquip(UNvGame& G, int64 Item)
{
    const FString Sig = G.FormSig(Item);
    if (!(Sig == TEXT("WEAP") || Sig == TEXT("ARMO") || Sig == TEXT("CLOT")) || G.ItemCount(NvPlayerRef, Item) <= 0) return false;
    FNvRefState& P = G.Player();
    if (P.Equipped.Contains(Item)) { P.Equipped.Remove(Item); G.Changed(NvPlayerRef, ENvRefChange::Equipped); G.RunBlock(Item, NvScr::BlockOnUnequip, NvPlayerRef, true); G.RunBlock(NvPlayerRef, NvScr::BlockOnActorUnequip, Item, true); }
    else { P.Equipped.Add(Item); G.Changed(NvPlayerRef, ENvRefChange::Equipped); G.RunBlock(Item, NvScr::BlockOnEquip, NvPlayerRef, true); G.RunBlock(NvPlayerRef, NvScr::BlockOnActorEquip, Item, true); }
    return true;
}
}
// port: 0x00967ae0 PlayerCharacter_IsPipboyActive part: Interface_IsInPipboyMenu (the Pip-Boy is open). Left out: the first-person animation's group 0xe2 / 0xf0 test.
bool NvPipBoyActive(UNvGame& G) { return NvPip::State(G).bOpen; }
static FNvUnproven U_ItemsEquip(TEXT("PipBoy"), TEXT("ITEMS: equip rules (slot conflicts, one weapon, condition, Use for aid, drop, repair, mods, hotkeys)"), TEXT("todo: 0x00780d60 RefreshInventorySelection: RefreshInventorySelection 0x00780d60, Actor_QueueEquipObject, DropInventoryItem 0x00780c50, RepairMenu, ItemModMenu, the hotkey wheel. Not ported: a click adds or removes the item from Equipped and runs OnEquip / OnUnequip, nothing more; aid items are not used"));
static FNvUnproven U_ItemsCard(TEXT("PipBoy"), TEXT("ITEMS: the item card (DAM, DPS, STR, DR, DT, WG, VAL, CND, effects) and the key ring"), TEXT("port: 0x00707e30 Interface_PopulateItemStatsDisplay child tiles 0..12: base weight/value, weapon base damage, armor base DR/DT and item description now fill on selection. Still todo: per-instance condition/extra data, perk/ammo-adjusted DPS, STR/AP requirements, effects/mods, ammo clip state, and key ring (InventoryMenu::UpdateItemDisplay action 30)"));
static FNvUnproven U_DataMaps(TEXT("PipBoy"), TEXT("DATA: local map, world map, map markers, fast travel"), TEXT("todo: 0x0079d410 MapMenu::UpdateLocalMap: MapMenu::UpdateLocalMap (renders the cell from above), RefreshMap / UpdatePlayerMapMarker / WorldToMapPosition, HandleSelection fast travel. Not ported yet: the two map pages show their frame only"));
static FNvUnproven U_DataRadio(TEXT("PipBoy"), TEXT("DATA: radio stations, challenges, quest-linked note filtering, and sound / voice notes"), TEXT("todo: 0x0079bea0 MapMenu::RefreshRadioList, 0x0079b600 RefreshChallengeList, 0x0079b390 MapMenu_ShouldHideNote, 0x007993d0 SetNote audio types 0/3. Text/image note selection and the default read delay are now ported from 0x007993d0 / 0x0079a130; FalloutRadio discovery and the challenge manager are not modeled yet"));
static FNvUnproven U_DataQuestSort(TEXT("PipBoy"), TEXT("DATA: quest / objective list order"), TEXT("todo: 0x0079b8e0 MapMenu::UpdateQuestObjectiveList: the order of the player's objective list (GetPlayerMapObjectives) is not kept (quests then objectives in first-touched order); the shown quest follows a click, the game's follows the mouse (HandleMouseover 0x17). MapMenu_Quest_CompareForSorting 0x0079bc90 is ported in full (255 before 128 = exe doubles 0x0101e568 / 0x0102e430, else listindex)"));
static FNvUnproven U_ItemsQuest(TEXT("PipBoy"), TEXT("ITEMS: quest items left out unless the player's filter flag is set"), TEXT("todo: 0x00782620 InventoryMenu_FilterFunc: InventoryMenu_FilterFunc 0x00782620: IsQuestItem() && !GetInventoryFilterFlag(player); the flag's source is not found. Quest items show"));

// ================================================================================================================================
// FNvPipUi: the open tab's menu XML filled from UNvGame (headless-safe: tiles by id, list rows, clicks by tile id)
// ================================================================================================================================
namespace NvPipText
{
// The engine defaults (FalloutNV.exe string pool) of the GMST strings the STATS page uses, for when no plugin overrides them.
// Names: the Setting objects the stats menu reads (statsmenu.cpp StatsMenu_Create 0x007da2c0, UpdateStatEntry 0x007dd090), matched to their
// name / default strings through build/units.json (g_<addr>_arg0 / _arg1).
struct FDef { const TCHAR* Name; const TCHAR* Text; };
static const FDef GDefs[] = {
    { TEXT("sStatsXPMax"), TEXT("MAX") }, { TEXT("sMenuDisplayLevelString"), TEXT("Level") }, { TEXT("sStats"), TEXT("STATS") },
    { TEXT("sStatsCNDAbbrev"), TEXT("CND") }, { TEXT("sStatsRADAbbrev"), TEXT("RAD") }, { TEXT("sStatsCrippled"), TEXT("CRIPPLED") },
    { TEXT("sStatsEFFAbbrev"), TEXT("EFF") }, { TEXT("sStatsRadResist"), TEXT("RAD RESIST") }, { TEXT("sStatsNoEffects"), TEXT("NO STATUS EFFECTS") },
    { TEXT("sStatsStatus"), TEXT("Status") }, { TEXT("sStatsSpecial"), TEXT("S.P.E.C.I.A.L.") }, { TEXT("sStatsSkills"), TEXT("Skills") },
    { TEXT("sStatsPerks"), TEXT("Perks") }, { TEXT("sStatsGeneral"), TEXT("General") },
    { TEXT("sAlignGood"), TEXT("Good") }, { TEXT("sAlignNeutral"), TEXT("Neutral") }, { TEXT("sAlignEvil"), TEXT("Evil") },
    { TEXT("sAlignVeryGood"), TEXT("Very Good") }, { TEXT("sAlignVeryEvil"), TEXT("Very Evil") },
    // ITEMS (InventoryMenu::Create 0x0077fc10, UpdateButtons 0x00781680)
    { TEXT("sInventoryWeapons"), TEXT("Weapons") }, { TEXT("sInventoryApparel"), TEXT("Apparel") }, { TEXT("sInventoryAid"), TEXT("Aid") },
    { TEXT("sInventoryMisc"), TEXT("Misc") }, { TEXT("sInventoryAmmoTab"), TEXT("Ammo") }, { TEXT("sCancel"), TEXT("Cancel") },
    { TEXT("sInventoryDamage"), TEXT("DAM") }, { TEXT("sInventoryDamagePerSecond"), TEXT("DPS") }, { TEXT("sInventoryStrReq"), TEXT("STR") },
    { TEXT("sInventoryDamageResistance"), TEXT("DR") }, { TEXT("sInventoryDamageThreshold"), TEXT("DT") },
    // DATA (MapMenu_Create 0x00796b90)
    { TEXT("sLocalMapTabText"), TEXT("Local Map") }, { TEXT("sWorldMapTabText"), TEXT("World Map") }, { TEXT("sQuestsTabText"), TEXT("Quests") },
    { TEXT("sMiscTabText"), TEXT("Misc") }, { TEXT("sCommsTabText"), TEXT("Radio") }, { TEXT("sData"), TEXT("DATA") },
    { TEXT("sInventoryEquip"), TEXT("Equip") }, { TEXT("sInventoryUnequip"), TEXT("Unequip") }, { TEXT("sInventoryUse"), TEXT("Use") },
};
// src: exe string "sMiscStat%03d" (next to the defaults below): the General page names are sMiscStat000..042, MiscStatManager ids 0..42
// (include/MiscStatManager__MiscStatID.h, MS_COUNT 43); the defaults are the exe strings stored with them, in id order.
static const TCHAR* const GMisc[43] = {
    TEXT("Quests Completed"), TEXT("Locations Discovered"), TEXT("People Killed"), TEXT("Creatures Killed"), TEXT("Locks Picked"), TEXT("Computers Hacked"),
    TEXT("Stimpaks Taken"), TEXT("Rad-X Taken"), TEXT("RadAway Taken"), TEXT("Chems Taken"), TEXT("Times Addicted"), TEXT("Mines Disarmed"),
    TEXT("Speech Successes"), TEXT("Pockets Picked"), TEXT("Pants Exploded"), TEXT("Books Read"), TEXT("Health From Stimpaks"), TEXT("Weapons Created"),
    TEXT("Health From Food"), TEXT("Water Consumed"), TEXT("Sandman Kills"), TEXT("Paralyzing Punches"), TEXT("Robots Disabled"), TEXT("Times Slept"),
    TEXT("Corpses Eaten"), TEXT("Mysterious Stranger Visits"), TEXT("Doctor Bags Used"), TEXT("Challenges Completed"), TEXT("Miss Fortunate Occurrences"),
    TEXT("Disintegrations"), TEXT("Have Limbs Crippled"), TEXT("Speech Failures"), TEXT("Items Crafted"), TEXT("Weapon Modifications"), TEXT("Items Repaired"),
    TEXT("Total Things Killed"), TEXT("Dismembered Limbs"), TEXT("Caravan Games Won"), TEXT("Caravan Games Lost"), TEXT("Barter Amount Traded"),
    TEXT("Roulette Games Played"), TEXT("Blackjack Games Played"), TEXT("Slots Games Played"),
};
}

static FNvUnproven U_StatsStatus(TEXT("PipBoy"), TEXT("STATS Status page: radiation meter, status effects, healing buttons, reputation, rad resist"), TEXT("todo: 0x007dd090 UpdateStatEntry: UpdateStatEntry 0x007dd090 cases 16/54 (face image), StatsMenu_UpdateActiveEffects 0x007ddf00, HealingMenuMethods::UpdateOption 0x007df230, UpdateReputationList 0x007dd8c0, tile 40..43 trait name _DAT_0106ed20, NormalizeStatsLabel. Ported: the HP/AP/XP/level header, the five page buttons, the S.P.E.C.I.A.L. / Skills / Perks / General lists and karma; these parts are not"));
static FNvUnproven U_StatsRadCap(TEXT("PipBoy"), TEXT("STATS: the cap on the shown rad resist"), TEXT("searched: index, settings, build/units.json (setting 0x011d0ad8 has no name); UpdateStatEntry case 20: MinInt(setting 0x011d0ad8, AV 20); the setting's name string is not in build/units.json. The raw value is shown"));
static FNvUnproven U_StatsInfo(TEXT("PipBoy"), TEXT("STATS: the card of a SPECIAL / skill row (icon, description, weapon skill icon)"), TEXT("todo: 0x007dc1b0 ClickMenu::OnTileClick (StatsMenu_MoveKnob, the other pages' cases); 0x007dff40 SetPage (StartBurst, page sound, healing options, page 3's UpdateScrollBar). Ported 2026-11-15: UpdateStatsDisplay 0x007dc7e0 (the card is set by a click on a row, not by the mouse passing over; rounding FUN_004e4430 taken as the (int) cast)"));

struct FNvPipUi
{
    FNvHud Menu; UNvGame* G = nullptr; FNvTile* Root = nullptr; int32 Tab = 0;
    TArray<FString> MissingTiles;
    struct FList { FNvTile* Box = nullptr; TArray<FNvTile*> Rows; TArray<int64> Data; };
    FList Special, Skills, Perks, Misc;
    FNvTile* Over = nullptr;

    FNvMenuSystem& Sys() { return Menu.System(); }
    static int32 U(const TCHAR* Name) { return NvMenuTable::AddUserTrait(Name); }
    void Num(FNvTile* T, const TCHAR* Trait, float V) { if (T) Sys().SetNumber(T, Trait, V, &Menu.Stats); }
    void Str(FNvTile* T, const TCHAR* Trait, const FString& V) { if (T) Sys().SetString(T, Trait, V, &Menu.Stats); }
    FString Text(const TCHAR* Name)
    {
        const FString V = Menu.GameString(Name); if (!V.IsEmpty()) return V;
        for (const NvPipText::FDef& D : NvPipText::GDefs) if (!FCString::Strcmp(D.Name, Name)) return D.Text;
        return FString();
    }
    FNvTile* FindId(FNvTile* T, int32 Id) const
    {
        if (T->Find(NvT::Id) && int32(T->GetFloat(NvT::Id)) == Id) return T;
        for (FNvTile* C : T->Children) if (FNvTile* F = FindId(C, Id)) return F;
        return nullptr;
    }
    FNvTile* ById(int32 Id) { FNvTile* T = Root ? FindId(Root, Id) : nullptr; if (!T) MissingTiles.AddUnique(FString::Printf(TEXT("id %d"), Id)); return T; }   // Menu::AssignTileByID: m_pTiles[n] = the tile with <id> n

    // ListBox::Initialize(tile, template) + AddListEntry: a row from the template, its string and name.
    // ponytail: the same list code as FNvCharUi::AddRow / Layout in NvCharGen.cpp; merge both into NvMenu when it is free.
    FNvTile* AddRow(FList& L, const TCHAR* Template, const FString& Label, int64 Data)
    {
        FNvTile* T = L.Box ? Sys().InstantiateTemplate(L.Box, Template, Label, Menu.Stats) : nullptr;
        if (!T) { MissingTiles.AddUnique(FString::Printf(TEXT("template %s"), Template)); return nullptr; }
        Str(T, TEXT("string"), Label); Num(T, TEXT("listindex"), float(L.Rows.Num()));
        L.Rows.Add(T); L.Data.Add(Data); return T;
    }
    void Layout(FList& L)
    {
        if (!L.Box) return;
        float Total = 0;
        for (FNvTile* T : L.Rows)
        {   // VLList::AccumulateTileHeight 0x007269d0: _y = the running total; a row with no height takes its text's height + _VerticalSpacing
            Num(T, TEXT("_y"), Total);
            float H = T->GetFloat(NvT::Height);
            if (H == 0.f) for (FNvTile* C : T->Children) if (C->Type == NvT::Text) { H = C->GetFloat(NvT::Height) + T->GetFloat(U(TEXT("_VerticalSpacing"))); break; }
            Num(T, TEXT("height"), H); Total += H;
        }
        const float Box = L.Box->GetFloat(NvT::Height); int32 Pages = 1;   // ScrollList::UpdateScrollTraits 0x007a6920
        if (Total > 0.f && Box > 0.f && Total > Box) { Pages = FMath::Max(int32(L.Rows.Num() * (Total - Box) / Total) + 1, 2); Num(L.Box, TEXT("_scroll_delta"), (Total - Box) / (Pages - 1)); }
        Num(L.Box->FindChildByName(TEXT("lb_scrollbar")), TEXT("_number_of_items"), float(Pages));
    }
    void SortByText(FList& L)
    {   // CompareActorValueNames / CompareEntryText: by the row's string
        TArray<int32> Order; for (int32 I = 0; I < L.Rows.Num(); ++I) Order.Add(I);
        Order.StableSort([&](int32 A, int32 B) { return L.Rows[A]->GetString(NvT::String).Compare(L.Rows[B]->GetString(NvT::String), ESearchCase::IgnoreCase) < 0; });
        FList S; S.Box = L.Box; for (int32 I : Order) { S.Rows.Add(L.Rows[I]); S.Data.Add(L.Data[I]); }
        for (int32 I = 0; I < S.Rows.Num(); ++I) Num(S.Rows[I], TEXT("listindex"), float(I));
        L = MoveTemp(S);
    }

    float Cur(int32 Av) { return G->Av(NvPlayerRef, Av); }
    float Perm(int32 Av) { const FNvRefState& P = G->Player(); return P.ValueBase.FindRef(Av) + P.ValueMod.FindRef(Av); }   // GetPermanentActorValue: base + modifiers, no damage (no temporary-modifier split in UNvGame)
    // StatsMenu::UpdatePrimaryActorValueTile 0x007dfa30 / UpdateActorValueTile 0x007dfb00: user1 = current, user0/user2 = the (+)/(-) mark when it is not the permanent value
    void ValueRow(FNvTile* T, int32 Av)
    {
        if (!T) return;
        const int32 C = int32(Cur(Av)), P = int32(Perm(Av));
        Num(T, TEXT("user1"), float(C));
        if (C == P) Num(T, TEXT("user0"), 0);
        else { Num(T, TEXT("user0"), 1); Str(T, TEXT("user2"), C > P ? TEXT("(+)") : TEXT("(-)")); if (T->Parent) Num(T->Parent, TEXT("user0"), 1); }
    }

    // port: 0x007dc7e0 ActorValueDisplayMenuMethods::UpdateStatsDisplay part: the rounding (see below); otherwise every step: tile 25 shows the value's icon (ActorValue_GetActorValueIcon 0x0066e9f0 = the AVIF
    // ICON), tile 26's first child its description (GetActorValueDescription 0x0066e9b0 = DESC), tile 52 the weapon skill icon (GetWeaponSkillIconPath 0x0066ea20)
    // or hidden; the scrollbar (tile 26's last child): _number_of_items = round(max(0, text height - box height) / _ScrollDelta) + 1, _current_value 0, _SetInCode 1.
    // The rounding FUN_004e4430 has no body in the decompile: the (int) cast is used, as in Layout (U_ListPages). "box" = the text's parent (accessor 0x0045cd60).
    void StatsDisplay(int32 Av)
    {
        FNvTile* Box = ById(26); FNvTile* Icon = ById(25); FNvTile* Weap = ById(52);
        FNvTile* Main = Box && Box->Children.Num() ? Box->Children[0] : nullptr; FNvTile* Bar = Box && Box->Children.Num() ? Box->Children.Last() : nullptr;
        FString Name, Desc, Path; NvChar::AvText(*G, Av, Name, &Desc, &Path);
        Num(Icon, TEXT("visible"), 1); Str(Icon, TEXT("filename"), Path);
        Str(Main, TEXT("string"), Desc);                                                    // then Tile_UpdateTile(0): the menu system lays the text out on the set
        const TCHAR* WeapIcon = nullptr;
        switch (Av)
        {
        case 33: WeapIcon = TEXT("Interface\\Icons\\TypeIcons\\weap_skill_icon_big_guns.dds"); break;
        case 34: WeapIcon = TEXT("Interface\\Icons\\TypeIcons\\weap_skill_icon_energy.dds"); break;
        case 35: WeapIcon = TEXT("Interface\\Icons\\TypeIcons\\weap_skill_icon_explosives.dds"); break;
        case 38: WeapIcon = TEXT("Interface\\Icons\\TypeIcons\\weap_skill_icon_melee.dds"); break;
        case 41: WeapIcon = TEXT("Interface\\Icons\\TypeIcons\\weap_skill_icon_sm_arms.dds"); break;
        case 45: WeapIcon = TEXT("Interface\\Icons\\TypeIcons\\weap_skill_icon_unarmed.dds"); break;
        }
        if (WeapIcon) { Num(Weap, TEXT("visible"), 1); Str(Weap, TEXT("filename"), WeapIcon); } else Num(Weap, TEXT("visible"), 0);
        if (!Main || !Bar || Bar == Main) return;
        const float Diff = FMath::Max(0.f, Main->GetFloat(NvT::Height) - Box->GetFloat(NvT::Height));
        const float Step = Bar->GetFloat(U(TEXT("_ScrollDelta")));                          // trait names: exe strings 0x01074eb8 / 0x0106f8f8 / 0x010702d8 / 0x01070250
        Num(Bar, TEXT("_number_of_items"), Step != 0.f ? float(int32(Diff / Step)) + 1.f : 1.f);   // not a game step: a 0 step would divide by 0
        Num(Bar, TEXT("_current_value"), 0); Num(Bar, TEXT("_SetInCode"), 1);
    }

    void FillStats()
    {   // StatsMenu_Create 0x007da2c0
        FNvRules& R = G->Rules(); const int32 Level = G->PlayerLevel();
        auto Pair = [&](int32 Av) { return FString::Printf(TEXT("%d/%d"), int32(Cur(Av)), int32(Perm(Av))); };   // "%d/%d" current / permanent
        Str(Root, TEXT("user5"), Pair(NvAv::Health));                       // trait 0x1009 (GetTraitForValue 0x007dfdf0)
        Str(Root, TEXT("user6"), Pair(NvAv::ActionPoints));                 // 0x100a
        Str(Root, TEXT("user7"), Level >= R.MaxLevel() ? Text(TEXT("sStatsXPMax"))                  // 0x100b: iMaxCharacterLevel -> sStatsXPMax
            : FString::Printf(TEXT("%d/%d"), int32(Cur(NvAv::ExperiencePoints)), R.XpForLevel(Level + 1)));
        Num(Root, TEXT("user8"), float(Level));                             // 0x100c
        // UpdateStatsMenuLevelText 0x007df4e0: "%s - %s %hd" name, sMenuDisplayLevelString, level; StatsMenu::UpdateStatusEffects 0x007df5d0: the name
        Str(ById(27), TEXT("string"), FString::Printf(TEXT("%s - %s %d"), *G->PlayerName, *Text(TEXT("sMenuDisplayLevelString")), Level));
        Str(ById(37), TEXT("string"), G->PlayerName);
        // page buttons and labels
        static const TCHAR* const Pages[5] = { TEXT("sStatsStatus"), TEXT("sStatsSpecial"), TEXT("sStatsSkills"), TEXT("sStatsPerks"), TEXT("sStatsGeneral") };
        for (int32 I = 0; I < 5; ++I) Str(ById(I), TEXT("string"), Text(Pages[I]));
        Str(ById(39), TEXT("string"), Text(TEXT("sStats"))); Str(ById(28), TEXT("string"), Text(TEXT("sStatsCNDAbbrev"))); Str(ById(29), TEXT("string"), Text(TEXT("sStatsRADAbbrev")));
        Str(Root, TEXT("user9"), Text(TEXT("sStatsCrippled"))); Str(Root, TEXT("user10"), Text(TEXT("sStatsEFFAbbrev")));   // 0x100d, 0x100e
        Str(ById(44), TEXT("string"), Text(TEXT("sStatsRadResist"))); Str(ById(45), TEXT("string"), Text(TEXT("sStatsNoEffects")));
        // S.P.E.C.I.A.L. (tile 6): ActorValue section 0 = values 5..11 (GetActorValueForSectionIndex 0x0066ec10, GetCountForSection 0x0066ecf0); skills (tile 7): section 2 = 32..45, sorted by name.
        // Values with AV flag 0x2000 and value 0x1f are left out.
        auto AddAv = [&](FList& L, int32 Av)
        {
            const FNvAvInfo* I = NvAvInfo(Av); if (!I || (I->Flags & 0x2000) || Av == 0x1f) return;
            FString N; NvChar::AvText(*G, Av, N); AddRow(L, TEXT("stats_list_template"), N, Av);
        };
        Special.Box = ById(6); for (int32 I = 0; I < 7; ++I) AddAv(Special, 5 + I);
        Skills.Box = ById(7); for (int32 I = 0; I < 14; ++I) AddAv(Skills, 32 + I); SortByText(Skills);
        // StatsMenu::UpdateActorValueTiles 0x007dcfc0: list user0 = 0, then each row
        Num(Special.Box, TEXT("user0"), 0); for (int32 I = 0; I < Special.Rows.Num(); ++I) ValueRow(Special.Rows[I], int32(Special.Data[I]));
        Num(Skills.Box, TEXT("user0"), 0); for (int32 I = 0; I < Skills.Rows.Num(); ++I) ValueRow(Skills.Rows[I], int32(Skills.Data[I]));
        // Perks (tile 34): StatsMenu_UpdatePerks 0x007dd710: every perk that is not hidden, "%s (%d)" when the rank is over 1, sorted by text
        Perks.Box = ById(34);
        for (const TPair<int64, int32>& P : G->Player().Perks)
        {
            FNvRecord Rec; FString E; NvForms::FPerk K;
            if (!G->Reader->ReadRecord(P.Key, Rec, E) || !NvForms::NvReadPerk(*G->Reader, Rec, K, E) || K.Hidden) continue;
            AddRow(Perks, TEXT("stats_list_template"), P.Value > 1 ? FString::Printf(TEXT("%s (%d)"), *K.Name, P.Value) : K.Name, P.Key);
        }
        SortByText(Perks);
        // General (tile 8): one row per misc stat 0..42: string = its name, user1 = its value (StatsMenu_MiscStatsUpdateFn 0x007dfc60)
        Misc.Box = ById(8);
        for (int32 Id = 0; Id < 43; ++Id)
        {
            FString N = Menu.GameString(*FString::Printf(TEXT("sMiscStat%03d"), Id)); if (N.IsEmpty()) N = NvPipText::GMisc[Id];
            if (FNvTile* T = AddRow(Misc, TEXT("stats_list_template"), N, Id)) Num(T, TEXT("user1"), float(G->PCMiscStats.FindRef(Id)));
        }
        // Karma (UpdateStatEntry case 23): the alignment picture (tile 36) and name (tile 35)
        static const TCHAR* const KarmaImg[5] = { TEXT("karma_good"), TEXT("karma_neutral"), TEXT("karma_bad"), TEXT("karma_saintly"), TEXT("karma_evil") };
        static const TCHAR* const KarmaName[5] = { TEXT("sAlignGood"), TEXT("sAlignNeutral"), TEXT("sAlignEvil"), TEXT("sAlignVeryGood"), TEXT("sAlignVeryEvil") };
        const int32 K = R.AlignmentForKarma(Cur(NvAv::Karma));
        if (K >= 0 && K < 5)
        {
            Str(ById(36), TEXT("filename"), FString::Printf(TEXT("Interface\\Icons\\PipboyImages\\Karma icons\\%s.dds"), KarmaImg[K]));
            Str(ById(35), TEXT("string"), Text(KarmaName[K]));
        }
        // Limbs (UpdateStatEntry 0x007dd090 cases 25..30): picture "Interface\Stats\<name>.dds", or "<name>_broken.dds" at condition 0, and the bar's _Value = condition / 100.
        // Names: the exe's table DAT_011a0a80 indexed by the actor value (25 head, 26 torso, 27 left_arm, 28 right_arm, 29 left_leg, 30 right_leg); tiles 12/13 .. 22/23.
        static const TCHAR* const Limb[6] = { TEXT("head"), TEXT("torso"), TEXT("left_arm"), TEXT("right_arm"), TEXT("left_leg"), TEXT("right_leg") };
        for (int32 I = 0; I < 6; ++I)
        {
            const float F = Cur(25 + I) / 100.f;
            Str(ById(12 + I * 2), TEXT("filename"), FString::Printf(TEXT("Interface\\Stats\\%s%s.dds"), Limb[I], F > 0.f ? TEXT("") : TEXT("_broken")));
            Num(ById(13 + I * 2), TEXT("_Value"), F);
        }
        // Rad resist (case 20): "%d%%" of min(cap, actor value 20) on tile 38; the cap setting (originalRuntimeFloatSetting1017, 0x011d0ad8) has no name in the data: raw value (U_StatsRadCap)
        Str(ById(38), TEXT("string"), FString::Printf(TEXT("%d%%"), int32(Cur(NvAv::RadiationResistance))));
        for (FList* L : { &Special, &Skills, &Perks, &Misc }) Layout(*L);
        Num(Root, TEXT("user0"), float(NvPip::State(*G).StatsPage));       // SetPage: menu trait 0x1004 = the page
        if (NvPip::State(*G).StatsInfoAv >= 0) StatsDisplay(NvPip::State(*G).StatsInfoAv); else Num(ById(25), TEXT("visible"), 0);   // SetPage's card (NvPip::SetStatsPage)
    }

    // InterfaceInterfaceView::SetTileFormattedText 0x00707be0: one TabButtonTemplate per label (string, name, listindex, id = first id + n),
    // then the gap = (tabline width - all button widths) / (count + 1), each button's _x after the previous one.
    TArray<FNvTile*> TabButtons;
    void TabLine(FNvTile* Line, int32 FirstId, const TArray<FString>& Labels)
    {
        if (!Line) return;
        float Total = 0;
        for (int32 I = 0; I < Labels.Num(); ++I)
        {
            FNvTile* T = Sys().InstantiateTemplate(Line, TEXT("TabButtonTemplate"), Labels[I], Menu.Stats);
            if (!T) { MissingTiles.AddUnique(TEXT("template TabButtonTemplate")); return; }
            Str(T, TEXT("string"), Labels[I]); Num(T, TEXT("listindex"), float(I)); Num(T, TEXT("id"), float(FirstId + I));
            TabButtons.Add(T); Total += T->GetFloat(NvT::Width);
        }
        const int32 Gap = int32((Line->GetFloat(NvT::Width) - Total) / (Labels.Num() + 1));
        Num(Line, TEXT("_LeftLineLength"), float(Gap)); Num(Line, TEXT("_ButtonCount"), float(Labels.Num()));
        int32 X = Gap;
        for (FNvTile* T : TabButtons) { Num(T, TEXT("_x"), float(X)); X = int32(T->GetFloat(NvT::Width)) + Gap + X; }
    }

    FList Quests, Objectives, Notes;
    static void DoneLast(FNvPipUi& Ui, FList& L)
    {   // not completed (_TextAlpha 255) before completed (128); see U_DataQuestSort
        TArray<int32> O; for (int32 I = 0; I < L.Rows.Num(); ++I) O.Add(I);
        const int32 A = U(TEXT("_TextAlpha"));
        O.StableSort([&](int32 X, int32 Y) { return L.Rows[X]->GetFloat(A) > L.Rows[Y]->GetFloat(A); });
        FList S; S.Box = L.Box; for (int32 I : O) { S.Rows.Add(L.Rows[I]); S.Data.Add(L.Data[I]); }
        for (int32 I = 0; I < S.Rows.Num(); ++I) Ui.Num(S.Rows[I], TEXT("listindex"), float(I));
        L = MoveTemp(S);
    }
    void FillData()
    {   // MapMenu_Create 0x00796b90 + UpdateCurrentPage 0x0079af30
        FNvPipBoy& P = NvPip::State(*G);
        TabLine(ById(17), 32, { Text(TEXT("sLocalMapTabText")), Text(TEXT("sWorldMapTabText")), Text(TEXT("sQuestsTabText")), Text(TEXT("sMiscTabText")), Text(TEXT("sCommsTabText")) });
        Num(ById(17), TEXT("_CurrentTab"), float(P.DataPage));               // the XML shows each page from MM_Tabline _CurrentTab
        Str(Root->FindChildByName(TEXT("MM_Headline_Title")), TEXT("string"), Text(TEXT("sData")));   // MapMenu line 3089: MM_Headline_Title = sData
        // Quests (UpdateQuestObjectiveList 0x0079b8e0): every displayed objective of every quest; the quest list (tile 7, id 0x17) gets each
        // quest once, _TextAlpha 128 when completed else 255; the objective list (tile 15): _TextAlpha 128 and _selected 1 when completed.
        Quests.Box = ById(7); Objectives.Box = ById(15);
        struct FObj { int64 Quest; FString Text; bool bDone; };
        TArray<FObj> Objs;
        for (const TPair<int64, TSharedPtr<NvScr::FQuestState>>& Q : G->Script.Quests)
        {
            if (!Q.Value) continue;
            FNvRecord R; FString E; NvForms::FQuest Rec; bool bRec = false;
            for (const TPair<int32, uint8>& O : Q.Value->Objectives)
            {
                if (!(O.Value & 1)) continue;                                // bit0 displayed (GetDisplayed)
                if (!bRec) { bRec = G->Reader->ReadRecord(Q.Key, R, E) && NvForms::NvReadQuest(*G->Reader, R, Rec, E); if (!bRec) break; }
                const NvForms::FQuestObjective* Def = Rec.Objectives.FindByPredicate([&](const NvForms::FQuestObjective& D) { return D.Index == O.Key; });
                Objs.Add({ Q.Key, Def ? Def->Description : FString(), (O.Value & 2) != 0 });
                if (Quests.Data.Find(Q.Key) == INDEX_NONE)
                    if (FNvTile* T = AddRow(Quests, TEXT("MM_ListMarkerTemplate"), Rec.Name, Q.Key))
                    {   // src: id 0x17, _TextAlpha 128 / 255 by the quest's completion, _selected 1 on the player's active quest (PlayerCharacter_GetActiveQuest)
                        Num(T, TEXT("id"), 23); Num(T, TEXT("_TextAlpha"), Q.Value->bCompleted ? 128.f : 255.f);
                        if (Q.Key == G->Script.ActiveQuest) Num(T, TEXT("_selected"), 1);
                    }
            }
        }
        // port: 0x0079b8e0 MapMenu::UpdateQuestObjectiveList part: the rows, their alpha / selected / width, both sorts, the active quest shown first.
        // Left out: the order of the player's objective list (GetPlayerMapObjectives; here: quest then objective in the order they were first touched),
        // the controller focus (InterfaceManager_SetCurrentFocusTarget), hover (HandleMouseover picks the shown quest; here a click does, NvPip DataQuest).
        // port: 0x0079bc90 MapMenu_Quest_CompareForSorting full: DoneLast (255 before 128, else listindex = insertion order: a stable sort)
        DoneLast(*this, Quests);
        // src: an active quest -> HandleMouseover(0x17, its row): its objectives show; none -> ApplyObjectiveFilter(MapMenu_IsQuestMapMenuSelectedQuest): only the picked one's
        if (!P.DataQuest && G->Script.ActiveQuest && Quests.Data.Contains(G->Script.ActiveQuest)) P.DataQuest = G->Script.ActiveQuest;
        for (const FObj& O : Objs)
        {
            if (O.Quest != P.DataQuest) continue;
            if (FNvTile* T = AddRow(Objectives, TEXT("MM_ListMarkerTemplate"), O.Text, O.Quest))
            {
                if (T->Children.Num() > 1) Num(T->Children[1], TEXT("width"), 320.f);         // src: the row's second child, width 0xfba = 320 (exe float 0x01074ffc)
                Num(T, TEXT("_ShowEmptyMarker"), 1); Num(T, TEXT("_enabled"), 0);
                const NvScr::FQuestState* Qs = G->Script.Quests.FindRef(O.Quest).Get();
                Num(T, TEXT("_TextAlpha"), O.bDone || (Qs && Qs->bCompleted) ? 128.f : 255.f);   // src: objective done -> 128 + _selected; else the quest done -> 128; else 255
                if (O.bDone) Num(T, TEXT("_selected"), 1);
            }
        }
        DoneLast(*this, Objectives);
        // Misc (RefreshNotesList 0x0079b240): one row per note the player has (tile 8, id 0x18), _TextAlpha 255 (unread, see U_DataRadio)
        Notes.Box = ById(8);
        for (const int64 N : G->Notes)
        {
            FNvRecord R; FString E; if (!G->Reader->ReadRecord(N, R, E)) continue;
            if (FNvTile* T = AddRow(Notes, TEXT("MM_ListMarkerTemplate"), R.Name, N)) { Num(T, TEXT("id"), 24); Num(T, TEXT("_TextAlpha"), NvPip::IsNoteRead(*G, N) ? 128.f : 255.f); }
        }
        // port: 0x007993d0 MapMenu::SetNote part: type 1 text, type 2 image, type 0/3 audio display; tile 13 is the note detail panel.
        FNvTile* NoteBox = ById(13);
        FNvRecord NoteRec; FString NoteError; NvForms::FItemForm Note;
        if (P.DataPage == 3 && G->Notes.Contains(P.DataQuest) && G->Reader->ReadRecord(P.DataQuest, NoteRec, NoteError) &&
            NoteRec.Signature == TEXT("NOTE") && NvForms::NvReadItemForm(*G->Reader, NoteRec, Note, NoteError))
        {
            Num(NoteBox, TEXT("visible"), 1);
            Num(NoteBox, TEXT("_ItemType"), Note.NoteType == 1 ? 1.f : Note.NoteType == 2 ? 2.f : 3.f);
            FNvTile* TextTile = NoteBox->FindChildByName(TEXT("MM_DataText"));
            FNvTile* ImageTile = NoteBox->FindChildByName(TEXT("MM_DataImage"));
            if (Note.NoteType == 1)
            {
                Str(TextTile, TEXT("string"), Note.NoteText);
                FNvTile* Scroll = NoteBox->FindChildByName(TEXT("MM_TextScrollbar"));
                const float Step = Scroll ? Scroll->GetFloat(U(TEXT("_ScrollDelta"))) : 0.f;
                const float TextHeight = TextTile ? TextTile->GetFloat(NvT::Height) : 0.f;
                const float BoxHeight = TextTile && TextTile->Parent ? TextTile->Parent->GetFloat(NvT::Height) : 0.f;
                if (Step != 0.f && Scroll)
                {
                    Num(Scroll, TEXT("_number_of_items"), float(int32(FMath::Max(0.f, TextHeight - BoxHeight) / Step)) + 1.f);
                    Num(Scroll, TEXT("_current_value"), 0.f); Num(Scroll, TEXT("_SetInCode"), 1.f);
                }
            }
            else if (Note.NoteType == 2) Str(ImageTile, TEXT("filename"), Note.NoteTexture);
        }
        else Num(NoteBox, TEXT("visible"), 0.f);
        for (FList* L : { &Quests, &Objectives, &Notes }) Layout(*L);
    }

    FList Items;
    void FillItems()
    {   // InventoryMenu::Create 0x0077fc10
        const int32 Page = NvPip::State(*G).ItemsPage;
        TabLine(ById(13), 24, { Text(TEXT("sInventoryWeapons")), Text(TEXT("sInventoryApparel")), Text(TEXT("sInventoryAid")), Text(TEXT("sInventoryMisc")), Text(TEXT("sInventoryAmmoTab")) });
        Num(ById(13), TEXT("_CurrentTab"), float(Page));                     // Select case 24..28: m_pTiles[13] _CurrentTab = the page
        Str(ById(10), TEXT("string"), Text(TEXT("sCancel")));
        static const TCHAR* const Titles[5] = { TEXT("sInventoryDamage"), TEXT("sInventoryDamagePerSecond"), TEXT("sInventoryStrReq"), TEXT("sInventoryDamageResistance"), TEXT("sInventoryDamageThreshold") };
        for (int32 I = 0; I < 5; ++I) Str(ById(14 + I), TEXT("_Title"), Text(Titles[I]));
        Str(ById(6), TEXT("string"), Text(Page == 2 ? TEXT("sInventoryUse") : TEXT("sInventoryEquip")));   // UpdateButtons 0x00781680 with nothing picked: Aid says Use, the rest Equip
        // the list (tile 4, IM_InventoryListTemplate), filtered by page, sorted by name (InventoryMenu_CompareForSorting 0x007824e0; worn first on a tie)
        Items.Box = ById(4);
        const FNvRefState& P = G->Player();
        struct FRow { int64 Item; int32 Count; FString Name; bool bWorn; };
        TArray<FRow> Rows;
        for (const TPair<int64, int32>& It : P.Items)
        {
            if (It.Value <= 0 || !NvPip::ShowsOnPage(*G, It.Key, Page)) continue;
            FNvRecord R; FString E; FString Name = G->Reader->ReadRecord(It.Key, R, E) ? R.Name : FString();
            Rows.Add({ It.Key, It.Value, Name, P.Equipped.Contains(It.Key) });
        }
        Rows.StableSort([](const FRow& A, const FRow& B) { const int32 C = FCString::Strcmp(*A.Name, *B.Name); return C != 0 ? C < 0 : (A.bWorn && !B.bWorn); });
        for (const FRow& R : Rows)
        {   // UpdateItemLabel 0x00782850: "%s (%d)" when more than one; id 29 (Select case 29); the marker shows when worn
            FNvTile* T = AddRow(Items, TEXT("IM_InventoryListTemplate"), R.Count > 1 ? FString::Printf(TEXT("%s (%d)"), *R.Name, R.Count) : R.Name, R.Item);
            if (!T) continue;
            Num(T, TEXT("id"), 29);
            Num(T->FindChildByName(TEXT("IM_Template_ItemMarker")), TEXT("visible"), R.bWorn ? 1.f : 0.f);
        }
        // Interface_PopulateItemStatsDisplay 0x00707e30 consumes the 13 direct children of tile 12 in this order.
        // The inventory model has counts but no per-stack ExtraData/health, so show only values read from the form.
        if (FNvTile* Card = ById(12))
        {
            for (FNvTile* C : Card->Children) { Num(C, TEXT("visible"), 0.f); Str(C, TEXT("string"), TEXT("")); }
            const int64 Selected = int64(P.Misc.FindRef(TEXT("PipBoy.Items.Selected")));
            FNvRecord Rec; FString E;
            if (Selected > 0 && P.Items.Contains(Selected) && P.Items.FindRef(Selected) > 0 && NvPip::ShowsOnPage(*G, Selected, Page) && G->Reader->ReadRecord(Selected, Rec, E) && Card->Children.Num() >= 13)
            {
                auto Show = [&](int32 I, const FString& Value)
                {
                    if (!Card->Children.IsValidIndex(I)) return;
                    Num(Card->Children[I], TEXT("visible"), 1.f); Str(Card->Children[I], TEXT("string"), Value);
                };
                const int32 Count = P.Items.FindRef(Selected);
                const FString Sig = Rec.Signature;
                int32 Value = 0; double Weight = 0;
                if (Sig == TEXT("WEAP")) { NvForms::FWeapon F; if (NvForms::NvReadWeapon(*G->Reader, Rec, F, E)) { Value = F.Value; Weight = F.Weight; if (F.BaseDamage > 0) Show(11, FString::FromInt(F.BaseDamage)); } }
                else if (Sig == TEXT("ARMO") || Sig == TEXT("ARMA"))
                {
                    NvForms::FArmor F; if (NvForms::NvReadArmor(*G->Reader, Rec, F, E))
                    { Value = F.Value; Weight = F.Weight; if (F.DamageResist != 0) Show(0, FString::FromInt(FMath::RoundToInt(F.DamageResist))); if (F.DamageThreshold != 0) Show(12, FString::FromInt(FMath::RoundToInt(F.DamageThreshold))); }
                }
                else if (Sig == TEXT("AMMO")) { NvForms::FAmmo F; if (NvForms::NvReadAmmo(*G->Reader, Rec, F, E)) { Value = F.Value; Weight = F.Weight; } }
                else
                {
                    NvForms::FItemForm F; if (NvForms::NvReadItemForm(*G->Reader, Rec, F, E))
                    { Value = F.Value; Weight = F.Weight; if (!F.Description.IsEmpty()) Show(6, F.Description); }
                }
                if (Weight > 0) Show(2, FString::SanitizeFloat(Weight * Count));
                if (Value > 0) Show(3, FString::FromInt(Value * Count));
            }
        }
        Layout(Items);
    }

    bool Load(UNvGame& InG, float PixelW, float PixelH, int32 InTab, FString& Error)
    {
        G = &InG; Tab = InTab; Menu.bOwnAlpha = true;
        if (!Menu.Load(*G->Reader, PixelW, PixelH, Error, NvPip::XmlOf(Tab))) return false;
        Root = Menu.MenuTile(); if (!Root) { Error = TEXT("no menu tile"); return false; }
        Num(Root, TEXT("alpha"), 255); Num(Root, TEXT("visible"), 1);
        if (Tab == NvPip::Stats) FillStats();
        else if (Tab == NvPip::Items) FillItems();
        else if (Tab == NvPip::Data) FillData();
        return true;
    }

    FNvTile* Hit(float X, float Y) const { return Root ? Root->HitTest(FVector2f(X, Y), false) : nullptr; }   // a target tile without an id is clickable too: the STATS list rows (stats_list_template) have none, and OnTileClick 0x007dc1b0 still gets the tile
    void Hover(FNvTile* T)
    {
        if (T != Over) { if (Over) Num(Over, TEXT("mouseover"), 0); Over = T; if (T) Num(T, TEXT("mouseover"), 1); }
        if (Tab != NvPip::Data || !T || !T->Find(NvT::Id)) return;
        const int32 Id = int32(T->GetFloat(NvT::Id)); FNvPipBoy& P = NvPip::State(*G);
        if (Id == 23)
        {
            const int32 Row = Quests.Rows.Find(T);
            if (Row != INDEX_NONE && P.DataQuest != Quests.Data[Row]) { P.DataQuest = Quests.Data[Row]; Refill(); } // MapMenu::HandleMouseover(23): selected quest drives the objective list
        }
        else if (Id == 24 && P.DataPage == 3)
        {
            const int32 Row = Notes.Rows.Find(T);
            if (Row != INDEX_NONE && P.DataQuest != Notes.Data[Row]) { P.DataQuest = Notes.Data[Row]; G->Player().Misc.Add(TEXT("PipBoy.NoteReadElapsed"), 0.f); Refill(); } // HandleMouseover(24) -> SetNote; reset the game's one-second read timer
        }
    }
    void Click(FNvTile* T)
    {   // StatsMenu_DoClick 0x007db380: tile ids 0..4 are the page buttons (SetIndexFromType 0x007e00e0)
        if (!T) return;
        const int32 Id = T->Find(NvT::Id) ? int32(T->GetFloat(NvT::Id)) : -1;
        if (Tab == NvPip::Stats && Id >= 0 && Id <= 4 && NvPip::SetStatsPage(*G, Id)) { Num(Root, TEXT("user0"), float(Id)); Refill(); }
        if (Tab == NvPip::Stats)
        {   // port: 0x007dc1b0 ClickMenu::OnTileClick part: SPECIAL / SKILLS page: a row of the page's list shows its card (UpdateStatsDisplay).
            // Left out: StatsMenu_MoveKnob (3D arm), the Status page's healing / limb cases, the Perks page's UpdateScrollBar, the General page's lists.
            const int32 Page = NvPip::State(*G).StatsPage;
            FList* L = Page == 1 ? &Special : Page == 2 ? &Skills : nullptr;
            const int32 Row = L ? L->Rows.Find(T) : INDEX_NONE;
            if (Row != INDEX_NONE) { NvPip::State(*G).StatsInfoAv = int32(L->Data[Row]); Refill(); }   // both copies (mouse + painted) reload and show the card (FillStats)
        }
        if (Tab == NvPip::Items)
        {   // InventoryMenu::Select 0x00780140: 24..28 page buttons, 29 a list row
            if (Id >= 24 && Id <= 28 && NvPip::SetItemsPage(*G, Id - 24)) Refill();
            else if (Id == 29) { const int32 Row = Items.Rows.Find(T); if (Row != INDEX_NONE) { const int64 Item = Items.Data[Row]; G->Player().Misc.Add(TEXT("PipBoy.Items.Selected"), float(Item)); NvPip::ToggleEquip(*G, Item); Refill(); } }
        }
        if (Tab == NvPip::Data)
        {   // the tab buttons 32..36; a quest row (id 0x17) picks the quest whose objectives show
            if (Id >= 32 && Id <= 36 && NvPip::SetDataPage(*G, Id - 32)) Refill();
            else if (Id == 23) { const int32 Row = Quests.Rows.Find(T); if (Row != INDEX_NONE && NvPip::State(*G).DataQuest != Quests.Data[Row]) { NvPip::State(*G).DataQuest = Quests.Data[Row]; Refill(); } }
            else if (Id == 24 && NvPip::State(*G).DataPage == 3)
            {
                const int32 Row = Notes.Rows.Find(T);
                if (Row != INDEX_NONE && NvPip::State(*G).DataQuest != Notes.Data[Row])
                {
                    FNvPipBoy& P = NvPip::State(*G);
                    P.DataQuest = Notes.Data[Row];
                    G->Player().Misc.Add(TEXT("PipBoy.NoteReadElapsed"), 0.f);
                    Refill();
                }
            }
        }
    }
    void Refill() { ++NvPip::State(*G).Serial; }     // the UE side (FPipScreen) reloads the tab
};

namespace
{
static FNvUnproven U_PipHum(TEXT("PipBoy"), TEXT("Pip-Boy open burst on the screen and tab-change effects"), TEXT("todo: 0x007fb150 FORenderedMenu::StartBurst: the hum loop and the burst's sound are ported (NvPip::OpenSounds). Not ported: the burst on the screen (fDefaultBurstDuration / fDefaultBurstIntensity:InterfaceFX), OpenPipboyMenu 0x007f8010's refraction, colour reset, menu light and get-hit steps, and the tab changes' FOPipboyManager_TriggerRandomEffect / ActivateButton(3): they belong to the 3D arm (step 5)"));
static FNvUnproven U_PipArm(TEXT("PipBoy"), TEXT("Pip-Boy knobs, needle, light, screen shader and mouse on the 3D screen"), TEXT("todo: 0x007f8320 FOPipboyManager_UpdateKnobs: FOPipboyManager UpdateKnobs 0x007f8320 / MoveKnob 0x007f8610 / UpdateScrollKnob 0x007f99d0 (nodes ScrollKnob child 0 turns on x, RadNeedle and TabKnob on z; MoveKnob adds to the target, UpdateKnobs steps toward it at the rate), UpdatePipboyNeedle 0x007ddb00, InitializeMenuLight, PipboyShader (scan lines). Not ported: ANvActor has no hook to turn one nif node (needs NvActors), so the knobs stay still; no light or shader. The mouse works on an invisible flat copy of the 1280 x 960 page with the game's own mapping (GetPipboyMouseX 0x007697f0); whether the arm's screen sits under it as in the game is not seen"));

// ================================================================================================================================
// Runtime: the Slate widget and the world part that shows the open tab
// ================================================================================================================================
static bool GPipDrawFlat = true;   // set each frame by FPipScreen::TickArm
class SNvPipWidget : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SNvPipWidget) {} SLATE_END_ARGS()
    void Construct(const FArguments&) {}
    FNvPipUi Ui; UNvGame* G = nullptr;
    FNvPipUi Paint; TSharedPtr<SWidget> PaintWidget;     // the same tab once more, only drawn into the arm's screen (FWidgetRenderer): never in the viewport
    bool Load(UNvGame& InG, UWorld& World, int32 Tab)
    {
        G = &InG;
        // port: 0x00715d40 InterfaceManager::UpdateInterfaceState full + 0x00715da0 InterfaceManager_GetScreenHeight full: every menu's screen is (width / height) * 960 wide,
        //   960 high, the Pip-Boy's too, so both copies are laid out at the window's size. The rendered page (FORenderedMenu::Render 0x007fba00) then shows its first 1280 x 960
        //   (bRendered: drawn from the left edge at height / 960, the painter's frustum rule).
        FVector2D Size; World.GetGameViewport()->GetViewportSize(Size);
        FString E; if (!Ui.Load(InG, Size.X, Size.Y, Tab, E)) { UE_LOG(LogTemp, Error, TEXT("NV_PIPBOY %s"), *E); return false; }
        Ui.Menu.bRendered = true;
        ChildSlot[Ui.Menu.MakeWidget()];
        FString E2; if (Paint.Load(InG, Size.X, Size.Y, Tab, E2)) { Paint.Menu.bRendered = true; PaintWidget = Paint.Menu.MakeWidget(); }
        UE_LOG(LogTemp, Display, TEXT("NV_PIPBOY opened tab=%d xml=%s missing=%d"), Tab, NvPip::XmlOf(Tab), Ui.MissingTiles.Num());
        return true;
    }
    virtual bool SupportsKeyboardFocus() const override { return true; }
    // GPipDrawFlat false: the menu shows on the arm's screen only; this flat copy still takes the mouse (SetRenderOpacity was not enough: SNvHudWidget paints without the style's opacity)
    virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& Geo, const FSlateRect& Clip, FSlateWindowElementList& Out, int32 LayerId, const FWidgetStyle& Style, bool bParentEnabled) const override
    {
        return GPipDrawFlat ? SCompoundWidget::OnPaint(Args, Geo, Clip, Out, LayerId, Style, bParentEnabled) : LayerId;
    }
    // port: 0x007697f0 InterfaceManager_GetPipboyMouseX full (+ 0x007983c0 S::GetScaledValue full, the y): x = cursor x * 1280 / screen width * m_fScale,
    //   m_fScale = (width / height) / DAT_01021790 (4/3, exe double) (InterfaceManager 0x00712e90) = cursor x * 960 / height; y = cursor y * DAT_0106e7f8 (960.0) / height.
    //   From the window's top-left, not centred: the same rule as the painter's rendered menus (SNvHudWidget::OnPaint, bRendered).
    FVector2D ToMenu(const FGeometry& Geo, const FPointerEvent& E)
    {
        const FVector2D P = Geo.AbsoluteToLocal(E.GetScreenSpacePosition());
        return P * (960.0 / FMath::Max(1.0, Geo.GetLocalSize().Y));
    }
    virtual FReply OnMouseMove(const FGeometry& Geo, const FPointerEvent& E) override
    {
        const FVector2D P = ToMenu(Geo, E); Ui.Hover(Ui.Hit(P.X, P.Y));
        if (PaintWidget) Paint.Hover(Paint.Hit(P.X, P.Y));             // both copies have the same 960-high menu space
        return FReply::Handled();
    }
    virtual FReply OnMouseButtonDown(const FGeometry& Geo, const FPointerEvent& E) override
    {
        if (E.GetEffectingButton() == EKeys::LeftMouseButton) { const FVector2D P = ToMenu(Geo, E); Ui.Click(Ui.Hit(P.X, P.Y)); }
        return FReply::Handled().SetUserFocus(SharedThis(this));
    }
    virtual FReply OnKeyDown(const FGeometry&, const FKeyEvent& E) override
    {
        if (!G) return FReply::Handled();
        if (E.GetKey() == EKeys::Tab) NvPip::Close(*G);           // the Pip-Boy key (NvPlayer.cpp binds it to Tab)
        else if (const int32 T = NvPip::TabOfKey(E.GetKey())) NvPip::SetTab(*G, T);
        return FReply::Handled();
    }
};

// While the Pip-Boy is open the game turns the first-person body by the view and puts the camera ON the body's animated Camera1st (pipboy.kf moves it),
//   not the body on the camera. GPipView = the view the body hangs on (the eye's rest spot, heading x looking); GPipArmRel = the body's place in it (InitFirstPerson).
static TWeakObjectPtr<ANvActor> GPipArm; static FTransform GPipArmRel, GPipView; static FVector GPipEyeRel;
// port: 0x0094ae40 PlayerCharacter_UpdateCamera part (first person, not in dialogue: MobileObject::IsInDialogueWithPlayer 0x00933840): the camera's place = Camera1st's
//   world translate, its rotation = Camera1st's world rotate x Pitch(-correction); with the Pip-Boy open PlayerCharacter_UpdateArmRotation 0x00952290 sets the blend to 1,
//   so the correction (acos(...) x (1 - blend)) is 0. Left out: the VATS camera, the 3rd-person blend toward Camera3rd, the FOV set (NvPlayer.cpp does it).
FTransform PoseWorld(UPoseableMeshComponent* K, int32 I)
{   // the bone's world place from this frame's pose (BoneSpaceTransforms, ANvActor::ApplyPose); the component-space cache refreshes later in the frame
    const FReferenceSkeleton& RS = K->GetSkinnedAsset()->GetRefSkeleton(); FTransform T = FTransform::Identity;
    for (int32 B = I; B != INDEX_NONE; B = RS.GetParentIndex(B)) T = T * (K->BoneSpaceTransforms.IsValidIndex(B) ? K->BoneSpaceTransforms[B] : RS.GetRefBonePose()[B]);
    return T * K->GetComponentTransform();
}
bool ApplyPipBoyCamera(ANvPlayer& P)
{
    ANvActor* A = GPipArm.Get(); UNvGame* G = P.Game();
    if (!A || !G || !P.Eye || P.bThirdPerson || !NvPip::State(*G).bOpen || A->GetRootComponent()->GetAttachParent() == P.Eye) return false;
    if (G->MenuModeCode == 1009) return false;                                   // in a talk: the heading x looking camera (IsInDialogueWithPlayer)
    UPoseableMeshComponent* K = A->FindComponentByClass<UPoseableMeshComponent>(); if (!K || !K->GetSkinnedAsset()) return false;
    const int32 I = K->GetBoneIndex(TEXT("Camera1st")); if (I == INDEX_NONE) return false;
    // the camera's frame on the bone = the view x the bone's rest world place, inverted (at rest the camera is exactly the view: the same eye spot and look)
    const FReferenceSkeleton& RS = K->GetSkinnedAsset()->GetRefSkeleton();
    FTransform Rest = FTransform::Identity;                                      // the bone's rest place in the component: its ref pose up the parent chain
    for (int32 B = I; B != INDEX_NONE; B = RS.GetParentIndex(B)) Rest = Rest * RS.GetRefBonePose()[B];
    Rest = Rest * K->GetComponentTransform();
    FTransform Cam = (GPipView.GetRelativeTransform(Rest)) * PoseWorld(K, I);
    Cam.SetScale3D(FVector::OneVector);
    P.Eye->bUsePawnControlRotation = false;
    P.Eye->SetWorldLocationAndRotation(Cam.GetLocation(), Cam.GetRotation());
    return true;
}

// ---------------------------------------------------------------- the screen effect (image-space effect 10 = ImageSpaceEffectInterface, ISIFSCANBLEND)
// port: 0x00bb89b0 PipboyShader::SetupScanlineDistortion part: the shader's 4 inputs and 4 constants. Inputs (SetEntryRanges 0x00ba3c00 (0, 2, 1, 3, 4)):
//   s0 MaskColors = texture 2 (DAT_01200818 = the menu picture, DoEffect 0x007fbee0), s1 Colors = texture 1 (the effect's source = the same picture),
//   s2 Scanlines = texture 3 (DoEffect: the menu's sScanlineTexture:InterfaceFX = PipboyScanlines.dds), s3 Distort = texture 4 (PipboyDistortEffectMap.dds).
//   Left out: the second shader (pkConst1, c4 = 1, used when DAT_012007fc != 0: never set for the Pip-Boy) and the vertex shader's half-texel offsets.
// match: Saved\real-game\pip-real-level.png. The menu picture is sRGB-encoded (FWidgetRenderer(true)); each tap goes back to the game value (LIGHT MATHS,
//   NvWorldSky.cpp), so ISIFSCANBLEND.pso runs on game values as in the game and the result is turned into UE linear once (v^NvGameGamma) for the screen shape.
#if WITH_EDITOR
static UMaterial* MakePipFxParent(UTexture* Colors, UTexture* Scan, UTexture* Distort)
{
    UMaterial* M = NewObject<UMaterial>(GetTransientPackage(), NAME_None, RF_Transient); M->AddToRoot(); M->SetShadingModel(MSM_Unlit);
    auto Add = [M](auto* E) { E->Material = M; M->GetExpressionCollection().AddExpression(E); return E; };
    auto* C = Add(NewObject<UMaterialExpressionCustom>(M)); C->OutputType = CMOT_Float3; C->Inputs.Reset();
    auto In = [C](const TCHAR* N, UMaterialExpression* E, int32 Out) { FCustomInput& I = C->Inputs.AddDefaulted_GetRef(); I.InputName = N; I.Input.Connect(Out, E); };
    auto Tex = [&](const TCHAR* N, UTexture* T) { auto* E = Add(NewObject<UMaterialExpressionTextureObjectParameter>(M)); E->ParameterName = N; E->Texture = T; E->AutoSetSampleType(); In(N, E, 0); };
    auto Vec = [&](const TCHAR* N) { auto* E = Add(NewObject<UMaterialExpressionVectorParameter>(M)); E->ParameterName = N; In(N, E, 5); };   // output 5 = rgba
    In(TEXT("t0"), Add(NewObject<UMaterialExpressionTextureCoordinate>(M)), 0);
    Tex(TEXT("Colors"), Colors); Tex(TEXT("Scanlines"), Scan); Tex(TEXT("Distort"), Distort);
    Vec(TEXT("Params")); Vec(TEXT("DistortParams")); Vec(TEXT("Tint")); Vec(TEXT("Offsets"));
    // ISIFSCANBLEND.pso (tools\reference\shaders-disasm\shaderpackage002.txt), line for line. s0 and s1 are the same picture here (Colors).
    // The menu picture is FWidgetRenderer(true)'s output: Slate multiplies texture (sRGB-decoded) x vertex colour (NvGameLinear = game^2.2) in linear, then writes
    //   LinearToSrgb of it (SlateElementPixelShader.usf GammaCorrect, DisplayGamma 2.2). Read back at the centre: 0.072, 0.038, 0.004 = LinearToSrgb(pipboy.dds 76/255
    //   decoded x (amber x 0.353)^2.2) = 0.077, 0.043, 0.005. Each tap is turned back to the game value: sRGB decode, then ^(1/2.2) (it was ^(1/2.2) only: ~4x too bright).
    C->Code = FString::Printf(TEXT(
        "\n#define PIPS(uv) max(Texture2DSample(Colors, ColorsSampler, uv).rgb, 0)\n"   // the sRGB decode of GammaCorrectionCommon.ush sRGBToLinear, written out (same sample: the compiler merges it)
        "#define PIPTAP(uv) float4(pow(select(PIPS(uv) > 0.04045, pow(PIPS(uv) / 1.055 + 0.0521327, 2.4), PIPS(uv) / 12.92), 1 / %f), 1)\n"
        "float w = t0.y + Params.y;\n"
        "float2 u = float2(t0.x, (Params.z - w >= 0) ? w : w - Params.z);\n"                       // cmp: wrap by the menu height
        "float2 o = Offsets.xy; float4 b = 0;\n"
        "b += PIPTAP(u + float2(0, -o.y));\n"
        "b += PIPTAP(u - o);\n"
        "b += PIPTAP(u + float2(o.x, -o.y));\n"
        "b += PIPTAP(u + float2(-o.x, 0));\n"
        "b += PIPTAP(u);\n"
        "b += PIPTAP(u + float2(o.x, 0));\n"
        "b += PIPTAP(u + float2(-o.x, o.y));\n"
        "b += PIPTAP(u + float2(0, o.y));\n"
        "b += PIPTAP(u + o);\n"
        "float4 r = b * 0.111111112 * Params.x * Tint + PIPTAP(u);\n"   // 9 taps x 1/9, x intensity x tint + s1
        "if (DistortParams.x > 0) r.rgb += Texture2DSample(Distort, DistortSampler, float2(0.5, t0.y * DistortParams.x - DistortParams.y + 1)).rgb * DistortParams.z * Tint.rgb * 0.349999994;\n"
        "if (Params.w > 0) r *= Texture2DSample(Scanlines, ScanlinesSampler, t0 * Params.w);\n"
        "return pow(saturate(r.rgb), %f);\n#undef PIPTAP\n#undef PIPS\n"), NvGameGamma, NvGameGamma);
    M->GetEditorOnlyData()->EmissiveColor.Connect(0, C);
    M->PreEditChange(nullptr); M->PostEditChange(); return M;
}
#endif
static FNvUnproven U_PipFxExtras(TEXT("PipBoy"), TEXT("screen effect: burst, pulse, vertical hold, shudder, flicker"), TEXT("todo: 0x007fbee0 FORenderedMenu::DoEffect: the burst (x (1 + m_fBurstSoundChance)), pulse (+ m_fPulseBrightenIntensity / m_fPulseRate), vertical hold (Params.y) and shudder (DistortParams, settings 0x011db520 / 0x011db464) terms and the flicker (ImageSpaceManager 0x00b8c3b0) are not driven: their timers (StartBurst, UpdateVertHold 0x007fb480, UpdateDistortTimer 0x007fb310) are not ported, so they stay at their resting values (0, -1, 0)"));

struct FPipScreen : FNvWorldPart
{
    TSharedPtr<SNvPipWidget> Widget; int32 Serial = -1; TWeakObjectPtr<ANvPlayer> Bound;
    TWeakObjectPtr<ANvActor> Arm; bool bArmUp = false;
    TStrongObjectPtr<UTextureRenderTarget2D> ScreenRt; TSharedPtr<FWidgetRenderer> Renderer; int32 GlowTab = -1; bool bScreenSet = false; int32 ArmParts = -1;
    // FOPipboyManager::OnMenuOpen 0x007f8c?? / SetScreen: the open menu is the texture of the "pipboyscreen" shape; ActivateButton 0x007fa010: StatsGlow /
    // ItemsGlow / DataGlow all hidden, then the open tab's one shown (UpdatePipboyMapVisibility calls ActivateButton(3) for DATA)
    void TickScreen(UNvGame& G, ANvActor& A, int32 Tab, float Dt)
    {
        // port: 0x00b6c2c0 render-target properties part, type 49 (FORenderedMenu::Render 0x007fba00 borrows type 49): width 0x500, height = screen height / screen width * width
        FVector2D Win(1280, 960); if (A.GetWorld() && A.GetWorld()->GetGameViewport()) A.GetWorld()->GetGameViewport()->GetViewportSize(Win);
        const int32 RtW = 0x500, RtH = Win.X > 0 ? int32(float(Win.Y) / float(Win.X) * float(RtW)) : 960;
        // port: 0x007f8ba0 FOPipboyManager::OnMenuOpen part: SystemColorManager::GetColor(4) (rgb only: kColor's alpha stays 0) -> SetQuad 0x007f7fe0 (BackgroundColor) and
        //   SetTintColor 0x007f7fb0 (m_kMenuLightColor = the shader's Tint, DoEffect copies it to DAT_01200800). Real game, read live: 01200800 = (1, 0.714, 0.259, 0).
        const FLinearColor MenuColor(NvSystemColor(4).R, NvSystemColor(4).G, NvSystemColor(4).B, 0.f);
        // The page is drawn 1280 x 960 (scale 1): Render's frustum (0..1280 x 0..960 over the whole target) stretches it non-uniformly into RtW x RtH, which a Slate
        //   draw cannot do; the screen samples the target by uv, so the same picture at a finer height shows the same. RtW / RtH stay for the blur step (Offsets).
        static TStrongObjectPtr<UTextureRenderTarget2D> FxRt; static TStrongObjectPtr<UMaterialInstanceDynamic> Fx;   // the effect's output (on the screen shape) and its material
        // port: 0x007fba00 FORenderedMenu::Render part: the target is cleared to BackgroundColor (= the menu colour, alpha 0, SetQuad 0x007f7fe0), written in the
        //   picture's own space (sRGB-encoded UE linear, as Slate writes it). The opaque IM_Background (pipboy.dds, alpha 255) covers it.
        const FColor ClearB = NvGameLinear(MenuColor.R, MenuColor.G, MenuColor.B).ToFColor(true);
        const FLinearColor Clear(ClearB.R / 255.f, ClearB.G / 255.f, ClearB.B / 255.f, 0.f);
        if (!ScreenRt || ScreenRt->SizeY != 960 || ScreenRt->ClearColor != Clear)
        {
            ScreenRt.Reset(NewObject<UTextureRenderTarget2D>()); ScreenRt->ClearColor = Clear; ScreenRt->InitAutoFormat(1280, 960); ScreenRt->UpdateResourceImmediate(true);
            bScreenSet = false;
        }
        if (!FxRt) { FxRt.Reset(NewObject<UTextureRenderTarget2D>()); FxRt->RenderTargetFormat = RTF_RGBA16f; FxRt->InitAutoFormat(1280, 960); FxRt->UpdateResourceImmediate(true); }
#if WITH_EDITOR
        if (!Fx && G.Reader)
        {   // src: imagespaceeffectinterface.cpp s_szScanlines / s_szDistortMap (read as raw bytes: the game samples them as they are)
            static UMaterial* Parent = MakePipFxParent(ScreenRt.Get(), NvLoadTexture(*G.Reader, TEXT("textures/pipboy3000/pipboyscanlines.dds"), true),
                NvLoadTexture(*G.Reader, TEXT("textures/pipboy3000/pipboydistorteffectmap.dds"), true));
            Fx.Reset(UMaterialInstanceDynamic::Create(Parent, GetTransientPackage())); bScreenSet = false;
        }
#endif
        if (!Renderer) Renderer = TSharedPtr<FWidgetRenderer>(new FWidgetRenderer(true), [](FWidgetRenderer* R) { BeginCleanup(R); });   // an FDeferredCleanupInterface: freed after the render thread is done with it
        if (ArmParts != A.PartsSerial) { ArmParts = A.PartsSerial; bScreenSet = false; GlowTab = -1; }   // the parts were rebuilt (Redress): texture and glow again
        if (!bScreenSet && (bScreenSet = A.SetShapeTexture(TEXT("pipboyscreen"), Fx ? FxRt.Get() : ScreenRt.Get()) > 0))
            // port: 0x007fa310 FOPipboyManager::SetPipBoyObjectVisibility part: "PipboyLightEffect" (or ":0") is culled unless the Pip-Boy light is on (show = the light;
            //   UpdatePipboyLight 0x007fa7a0 / UpdateFade turn it on only with b1stPersonLightOn). Left out: the light itself (no Pip-Boy torch here, so always off) and its alpha fade.
            A.ShowShape(TEXT("PipboyLightEffect"), false);
        if (Widget && Widget->PaintWidget) Renderer->DrawWidget(ScreenRt.Get(), Widget->PaintWidget.ToSharedRef(), FVector2D(ScreenRt->SizeX, ScreenRt->SizeY), Dt);
        if (Fx)
        {   // port: 0x007fbee0 FORenderedMenu::DoEffect part + 0x00bb85e0 ImageSpaceEffectInterface_UpdateParams part: the constants at rest (left out: U_PipFxExtras)
            //   c0 Params = (blur intensity DAT_011ae5ec, vertical hold DAT_012007e8 = 0, menu height DAT_011ae5f4, scanline scale DAT_011ae5f0)
            //   c1 DistortParams = (0, -1, 0, 0) (no shudder), c2 Tint = m_kMenuLightColor, c3 Offsets = blur radius DAT_011ae5e8 / the target's width, height
            const float Blur = NvIniFloat(*G.Reader, TEXT("Pipboy"), TEXT("fBlurIntensityPipboy"), 0.25f);       // src: OnMenuOpen 0x007f8ba0 SetBlurIntensity(0x011db2dc "fBlurIntensityPipboy:Pipboy", exe 0.25)
            const float Scan = NvIniFloat(*G.Reader, TEXT("Pipboy"), TEXT("fScanlineFrequencyPipboy"), 100.f);  // src: OnMenuOpen SetScanlines(true, 0x011db274 "fScanlineFrequencyPipboy:Pipboy", exe 100)
            const float Radius = NvIniFloat(*G.Reader, TEXT("Pipboy"), TEXT("fBlurRadiusPipboy"), 3.5f);       // src: OnMenuOpen 0x00444020 (+0x40 fBlurRadius) <- 0x011db328 "fBlurRadiusPipboy:Pipboy", exe 3.5
            // src: 0x00717860 InterfaceManager_GetMenuHeight = InventoryMenu_GetHeight 0x00717890 (DAT_011a0190, read live 768) / GetScreenHeight 0x00715da0 (960 when wider than high)
            const float MenuH = 768.f / (Win.Y > Win.X ? float(Win.Y) / float(Win.X) * 1280.f : 960.f);
            Fx->SetTextureParameterValue(TEXT("Colors"), ScreenRt.Get());
            Fx->SetVectorParameterValue(TEXT("Params"), FLinearColor(Blur, 0.f, MenuH, Scan));
            Fx->SetVectorParameterValue(TEXT("DistortParams"), FLinearColor(0.f, -1.f, 0.f, 0.f));
            Fx->SetVectorParameterValue(TEXT("Tint"), MenuColor);
            Fx->SetVectorParameterValue(TEXT("Offsets"), FLinearColor(Radius / RtW, Radius / RtH, 0.f, 0.f));
            UKismetRenderingLibrary::DrawMaterialToRenderTarget(A.GetWorld(), FxRt.Get(), Fx.Get());
        }
        const int32 Want = Tab == NvPip::Stats ? 0 : Tab == NvPip::Items ? 1 : Tab == NvPip::Data ? 2 : -1;
        if (Want == GlowTab) return;
        GlowTab = Want;
        static const TCHAR* const Glow[3] = { TEXT("StatsGlow"), TEXT("ItemsGlow"), TEXT("DataGlow") };
        for (int32 I = 0; I < 3; ++I) A.ShowShape(Glow[I], I == Want);
    }
    // the first-person body on the camera; the Pip-Boy group when open, the idle again when closed (ClosePipboyMenu 0x007f8170 plays the current idle group)
    void TickArm(UWorld& World, UNvGame& G, ANvPlayer& P, bool bOpen)
    {
        if (!Arm.IsValid() && P.Eye)
        {
            FActorSpawnParameters SP; SP.ObjectFlags |= RF_Transient;
            if (ANvActor* A = World.SpawnActor<ANvActor>(ANvActor::StaticClass(), FTransform::Identity, SP)) { A->InitFirstPerson(&G, P.Eye.Get()); Arm = A; bArmUp = false; }
        }
        ANvActor* A = Arm.Get(); if (!A || !A->IsBuilt()) return;
        GPipArm = A;
        // port: 0x00952290 PlayerCharacter_UpdateArmRotation part: the first-person body turns by heading x looking (the view); the camera follows its Camera1st
        //   (NvApplyPipBoyCamera). Left out: the "Bip01 Looking" node branch (pitch on that node, heading on the root), the blend's timing (settings 212 / 213),
        //   the weapon-type and iron-sights blend, the correction when the Pip-Boy is shut (the body stays on the camera then, as before).
        USceneComponent* Root = A->GetRootComponent();
        if (bOpen && !P.bThirdPerson)
        {
            if (Root->GetAttachParent() == P.Eye) { GPipArmRel = Root->GetRelativeTransform(); GPipEyeRel = P.Eye->GetRelativeLocation(); A->AttachToComponent(P.GetCapsuleComponent(), FAttachmentTransformRules::KeepWorldTransform); }
            GPipView = FTransform(P.GetControlRotation(), P.GetCapsuleComponent()->GetComponentTransform().TransformPosition(GPipEyeRel));
            A->SetActorTransform(GPipArmRel * GPipView);
        }
        else if (Root->GetAttachParent() != P.Eye && P.Eye)
        {
            A->AttachToComponent(P.Eye, FAttachmentTransformRules::KeepRelativeTransform); Root->SetRelativeTransform(GPipArmRel);
        }
        A->bUiHeld = bOpen;   // the game holds package idles while UpdatePipboyWaiver plays group 0xe2; ANvActor::Tick would otherwise replace that one-shot arm pose
        A->SetActorHiddenInGame(P.bThirdPerson);
        GPipDrawFlat = P.bThirdPerson || !bScreenSet;   // first person with the screen set: the menu shows on the arm only; the flat copy stays for the mouse
        if (!P.bThirdPerson) TickScreen(G, *A, bOpen ? NvPip::State(G).LastTab : 0, World.GetDeltaSeconds());
        if (bOpen == bArmUp) return;
        bArmUp = bOpen;
        static const int32 PipGroup = NvGroupByName(TEXT("PipBoy"));
        if (bOpen) A->Redress();   // rebuild the first-person biped from the player's current worn set before the Pip-Boy animation; its parts may have been built before the Pip-Boy was equipped
        // port: 0x0070ee80 FUN_0070ee80_shell::UpdatePipboyWaiver part (state 1, the first-person animation exists): PlayerCharacter_ForceTemp1stPerson(0), then PlayGroup(0xe2).
        //   Left out: the anim-action wait (cases 0-13, 17), ClearGroup(1) on both animations, the light, the get-hit IMOD stop, the paused animation sounds, states 2-5.
        if (bOpen) { P.ForceTemp1stPerson(); A->PlayGroup(PipGroup, true); A->JumpToTextKey(TEXT("Hit")); } else A->PlayGroup(NvGIdle, true);   // state 2: the animation updated once at action 1 ("Hit")
        // port: 0x0070ee80 UpdatePipboyWaiver part (state 2, after the Hit update): DAT_011cab24 on, the process' vtable +0x4D8 = 0x00921120 MiddleHighProcess_LoadDynamicIdle
        //   (vtable slot read live in the real game: process vtable 0x01087864 +0x4D8 = 0x00921120), DAT_011cab24 off; no idle = the sMissingWaiverIdle warning.
        // port: 0x00921120 MiddleHighProcess_LoadDynamicIdle part: the idle tree's pick for the player (FindIdleFormForObject 0x00600950; FalloutNV.esm: MenuModeIdles >
        //   1stPPipboy > PipboyWaver 000394D0 = IdleAnims\1stPPipboyWaver.kf), played on the first-person animation (Animation_SpecialIdleReplace 0x00498030 in the idle's section).
        //   Left out: the process target (+0x140, passed as 0), the 3rd-person copy and ClearGroup(0) on the 3rd-person animation (no 3rd-person body is drawn in first person),
        //   the LocalAnimIdle load queue (the .kf loads at once here).
        if (bOpen)
        {
            GNvMenuStackQuery = true;
            const int64 Waiver = NvFindIdleForObject(G, NvPlayerRef, 0);
            GNvMenuStackQuery = false;
            if (!Waiver || !A->PlaySpecialIdle(Waiver)) UE_LOG(LogTemp, Warning, TEXT("ANIMATION: Missing dynamic idle for the pipboy waiver in the idle manager."));
        }
        if (bOpen)
        {   // one line per opening: where the arm is and what it plays (the arm not seen on screen, play test 2026-11-19)
            const FBox B = A->GetComponentsBoundingBox(true); const FTransform Cam = P.Eye->GetComponentTransform();
            UE_LOG(LogTemp, Display, TEXT("NV_PIPARM group=%d played=%d file=%s hidden=%d third=%d screen=%d box(cam space) min=%s max=%s %s"), PipGroup, A->CurrentGroup == PipGroup, *A->CurrentFile,
                A->IsHidden(), P.bThirdPerson, bScreenSet, *Cam.InverseTransformPosition(B.Min).ToString(), *Cam.InverseTransformPosition(B.Max).ToString(), *A->Describe());
            TArray<USkinnedMeshComponent*> Ks; A->GetComponents<USkinnedMeshComponent>(Ks);
            for (USkinnedMeshComponent* K : Ks)
                UE_LOG(LogTemp, Display, TEXT("NV_PIPARM part %s mesh=%s centre(cam: x fwd, y right, z up)=%s radius=%.1f visible=%d hidden=%d attachedTo=%s actorInCam=%s"), *K->GetName(), *GetNameSafe(K->GetSkinnedAsset()),
                    *Cam.InverseTransformPosition(K->Bounds.Origin).ToString(), K->Bounds.SphereRadius, K->IsVisible(), K->bHiddenInGame, *GetNameSafe(K->GetAttachParent()), *Cam.InverseTransformPosition(A->GetActorLocation()).ToString());
        }
    }
    void Drop(UWorld* World, UNvGame& G, APlayerController* PC)
    {
        if (World->GetGameViewport()) World->GetGameViewport()->RemoveViewportWidgetContent(Widget.ToSharedRef());
        Widget.Reset(); G.bUiBlocking = false;
        if (PC) { PC->bShowMouseCursor = false; PC->SetInputMode(FInputModeGameOnly()); }
    }
    void DropArm() { if (ANvActor* A = Arm.Get()) A->Destroy(); Arm.Reset(); bArmUp = false; bScreenSet = false; GlowTab = -1; ArmParts = -1; }
    virtual void End(ANvWorld& W) override
    {
        DropArm();
        UWorld* World = W.GetWorld();
        if (Widget && World && World->GetGameViewport()) World->GetGameViewport()->RemoveViewportWidgetContent(Widget.ToSharedRef());
        Widget.Reset(); Renderer.Reset(); ScreenRt.Reset(); Bound.Reset(); Serial = -1;
    }
    void Bind(ANvPlayer& P, UNvGame& G)
    {   // Tab: ANvPlayer::OnPipBoy (already gated by the control flag); F1..F3 open at a tab, under the same gate
        DropArm();                                            // a new pawn: the old arm hangs on the old camera
        TWeakObjectPtr<UNvGame> WG(&G); TWeakObjectPtr<ANvPlayer> WP(&P);
        P.OnPipBoy.AddLambda([WG]() { if (WG.IsValid()) NvPip::Toggle(*WG); });
        if (P.InputComponent)
            for (const FKey K : { EKeys::F1, EKeys::F2, EKeys::F3 })
            {
                FInputKeyBinding B(FInputChord(K), IE_Pressed);
                B.KeyDelegate.GetDelegateForManualSet().BindLambda([WG, WP, K]() { if (WG.IsValid() && WP.IsValid() && WP->ControlAllowed(1)) NvPip::SetTab(*WG, NvPip::TabOfKey(K)); });
                P.InputComponent->KeyBindings.Add(B);
            }
        Bound = &P;
    }
    virtual void Tick(ANvWorld& W, float) override
    {
        UWorld* World = W.GetWorld();
        UNvGame* G = World && World->GetGameInstance() ? World->GetGameInstance()->GetSubsystem<UNvGame>() : nullptr;
        APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
        if (!G || !PC || !World->GetGameViewport()) return;
        if (ANvPlayer* P = Cast<ANvPlayer>(PC->GetPawn()); P && Bound.Get() != P) Bind(*P, *G);
        FNvPipBoy& S = NvPip::State(*G);
        NvPip::UpdateNoteRead(*G, World->GetDeltaSeconds());
        if (ANvPlayer* P = Bound.Get()) TickArm(*World, *G, *P, S.bOpen);
        if (Widget && (S.Serial != Serial || !S.bOpen)) Drop(World, *G, PC);
        if (Widget || !S.bOpen) return;
        TSharedRef<SNvPipWidget> New = SNew(SNvPipWidget);
        Serial = S.Serial;                                    // one try per opening / tab
        if (!New->Load(*G, *World, S.LastTab)) { NvPip::Close(*G); return; }   // no screen: closed again, or Tab would be blocked by the open menu code
        Widget = New;
        World->GetGameViewport()->AddViewportWidgetContent(New, 105);
        G->bUiBlocking = true; PC->bShowMouseCursor = true;
        PC->SetInputMode(FInputModeUIOnly().SetWidgetToFocus(New));
        FSlateApplication::Get().SetKeyboardFocus(New);
    }
};
static FNvWorldPartReg GPipScreen([]() -> TUniquePtr<FNvWorldPart> { return MakeUnique<FPipScreen>(); });

// ---- debug (our test tools, not game rules): nv.Pip <tab id | 0 = close>; nv.PipArm = the arm's bones and parts in camera space (x fwd, y right, z up, cm)
static UNvGame* NvPipDebugGame()
{
    UWorld* W = GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetWorld() : nullptr;
    return W && W->GetGameInstance() ? W->GetGameInstance()->GetSubsystem<UNvGame>() : nullptr;
}
static FAutoConsoleCommand GNvPipCmd(TEXT("nv.Pip"), TEXT("nv.Pip <1003|1002|1023|0>: open the Pip-Boy at a tab, 0 closes (test tool)"), FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& A)
{
    UNvGame* G = NvPipDebugGame(); if (!G) return;
    const int32 Tab = A.Num() ? FCString::Atoi(*A[0]) : NvPip::Stats;
    const bool bOk = Tab == 0 ? NvPip::Close(*G) : NvPip::State(*G).bOpen ? NvPip::SetTab(*G, Tab) : NvPip::Open(*G, Tab);
    UE_LOG(LogTemp, Display, TEXT("NV_PIPDBG pip %d -> %d"), Tab, bOk);
}));
static FAutoConsoleCommand GNvPipTimeCmd(TEXT("nv.PipTime"), TEXT("nv.PipTime <seconds>: hold the open Pip-Boy arm at that key time (test tool)"), FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& A)
{
    if (ANvActor* Arm = GPipArm.Get()) UE_LOG(LogTemp, Display, TEXT("NV_PIPDBG time %s -> %d"), A.Num() ? *A[0] : TEXT("-"), A.Num() ? Arm->JumpToTextKey(*A[0]) : 0);
}));
static FAutoConsoleCommand GNvPipArmCmd(TEXT("nv.PipArm"), TEXT("log the Pip-Boy arm's bones and parts in camera space (test tool)"), FConsoleCommandDelegate::CreateLambda([]()
{
    UWorld* W = GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetWorld() : nullptr; if (!W) return;
    APlayerController* PC = W->GetFirstPlayerController(); ANvPlayer* P = PC ? Cast<ANvPlayer>(PC->GetPawn()) : nullptr;
    if (!P || !P->Eye) { UE_LOG(LogTemp, Display, TEXT("NV_PIPDBG no player")); return; }
    const FTransform Cam = P->Eye->GetComponentTransform();
    FMinimalViewInfo V; PC->PlayerCameraManager->GetCameraViewPoint(V.Location, V.Rotation);
    UE_LOG(LogTemp, Display, TEXT("NV_PIPDBG eye=%s rot=%s view=%s viewrot=%s near=%.2f fov=%.1f"), *Cam.GetLocation().ToString(), *Cam.Rotator().ToString(), *V.Location.ToString(), *V.Rotation.ToString(), GNearClippingPlane, PC->PlayerCameraManager->GetFOVAngle());
    for (TActorIterator<ANvActor> It(W); It; ++It)
    {
        if (It->GetAttachParentActor() != P && It->GetRootComponent()->GetAttachParent() != P->Eye) continue;
        UE_LOG(LogTemp, Display, TEXT("NV_PIPDBG arm actor=%s hidden=%d inCam=%s rot=%s group=%d file=%s held=%d"), *It->GetName(), It->IsHidden(), *Cam.InverseTransformPosition(It->GetActorLocation()).ToString(), *(Cam.InverseTransformRotation(It->GetActorQuat())).Rotator().ToString(), It->CurrentGroup, *It->CurrentFile, It->bUiHeld);
        TArray<USkinnedMeshComponent*> Ks; It->GetComponents<USkinnedMeshComponent>(Ks);
        for (USkinnedMeshComponent* K : Ks)
        {
            UE_LOG(LogTemp, Display, TEXT("NV_PIPDBG part %s visible=%d rendered=%d leader=%s"), *K->GetName(), K->IsVisible(), K->WasRecentlyRendered(0.2f), *GetNameSafe(K->LeaderPoseComponent.Get()));
            if (!Cast<UPoseableMeshComponent>(K)) continue;
            {
                UPoseableMeshComponent* PK = Cast<UPoseableMeshComponent>(K); const FReferenceSkeleton& RS = PK->GetSkinnedAsset()->GetRefSkeleton(); const int32 H = PK->GetBoneIndex(TEXT("Bip01 L Hand"));
                for (const TCHAR* Bn : { TEXT("Camera1st"), TEXT("Bip01 L Clavicle"), TEXT("Bip01 R Clavicle") })
                {   // the parent chain up to the root
                    FString Chain; for (int32 J = PK->GetBoneIndex(Bn); J != INDEX_NONE; J = RS.GetParentIndex(J)) Chain += RS.GetBoneName(J).ToString() + TEXT(" < ");
                    UE_LOG(LogTemp, Display, TEXT("NV_PIPDBG   chain %s"), *Chain);
                }
                UE_LOG(LogTemp, Display, TEXT("NV_PIPDBG   Bip01 Looking idx=%d"), PK->GetBoneIndex(TEXT("Bip01 Looking")));
                UE_LOG(LogTemp, Display, TEXT("NV_PIPDBG   eye now rot=%s (control %s)"), *P->Eye->GetComponentRotation().ToString(), *PC->GetControlRotation().ToString());
                for (const TCHAR* Bn : { TEXT("Camera1st"), TEXT("Bip01 Looking"), TEXT("Bip01 NonAccum"), TEXT("Bip01") })
                {
                    const int32 J = PK->GetBoneIndex(Bn);
                    if (J >= 0) UE_LOG(LogTemp, Display, TEXT("NV_PIPDBG   local %s now T=%s R=%s  ref T=%s R=%s"), Bn, *PK->BoneSpaceTransforms[J].GetLocation().ToString(), *PK->BoneSpaceTransforms[J].GetRotation().Rotator().ToString(), *RS.GetRefBonePose()[J].GetLocation().ToString(), *RS.GetRefBonePose()[J].GetRotation().Rotator().ToString());
                }
                UE_LOG(LogTemp, Display, TEXT("NV_PIPDBG   tick=%d actorTick=%d bones=%d ref=%d handLocal=%s handRef=%s lastRender=%.2f"), It->IsActorTickEnabled(), It->PrimaryActorTick.IsTickFunctionRegistered(), PK->BoneSpaceTransforms.Num(), RS.GetNum(),
                    H >= 0 && PK->BoneSpaceTransforms.IsValidIndex(H) ? *PK->BoneSpaceTransforms[H].GetRotation().Rotator().ToString() : TEXT("-"), H >= 0 ? *RS.GetRefBonePose()[H].GetRotation().Rotator().ToString() : TEXT("-"), PK->GetLastRenderTimeOnScreen());
            }
            for (const TCHAR* B : { TEXT("Bip01"), TEXT("Camera1st"), TEXT("Bip01 Head"), TEXT("Bip01 L Forearm"), TEXT("Bip01 L ForeTwist"), TEXT("Bip01 L Hand"), TEXT("Bip01 R Hand") })
            {
                const int32 I = K->GetBoneIndex(B);
                UE_LOG(LogTemp, Display, TEXT("NV_PIPDBG   bone %s idx=%d inCam=%s"), B, I, I == INDEX_NONE ? TEXT("-") : *Cam.InverseTransformPosition(PoseWorld(Cast<UPoseableMeshComponent>(K), I).GetLocation()).ToString());
            }
        }
    }
}));

// ================================================================================================================================
// Check "PipBoy". Run: Check-Reader.ps1 -Check PipBoy   (report: Saved/nv-check-PipBoy.txt)
// ================================================================================================================================
bool PipBoyCheck(UNvGameReader& Reader, const FString&, FString& Report)
{
    bool bOk = true;
    auto Line = [&](bool bPass, const FString& Text) { Report += FString::Printf(TEXT("%s  %s\n"), bPass ? TEXT("PASS") : TEXT("FAIL"), *Text); bOk &= bPass; };
    NvSoundUseReader(Reader);
    TStrongObjectPtr<UGameInstance> GI(NewObject<UGameInstance>());
    TStrongObjectPtr<UNvGame> Obj(NewObject<UNvGame>(GI.Get())); UNvGame& G = *Obj; G.Reader = &Reader;
    FString Error; if (!G.StartNewGame(Error)) { Report = Error; return false; }
    G.MenuModeCode = 0; G.bUiBlocking = false;

    // 1. Doc Mitchell's hand-over. FalloutNV.esm INFO 001057E4 ("...you ought to have this."): additem / equipitem pipboy + pipboyglove,
    //    ResetPipBoyManager, ShowMessage CGTutorialPipboy. INFO 001057E7 (the next line): EnablePlayerControls 1 1 0 1 1 1 0.
    const int64 PipBoy = G.FormByEditorId(TEXT("ARMO"), TEXT("PipBoy"));
    G.DisabledControls = 0x7f;                       // VCG01's stage script: DisablePlayerControls 1 1 1 1 1 1 1 before the talk
    int32 Ran = 0;
    for (const int64 Info : { int64(0x001057E4), int64(0x001057E7) })
    {
        FNvRecord R; FString E;
        if (!Reader.ReadRecord(Info, R, E)) { Line(false, FString::Printf(TEXT("INFO %08X read: %s"), uint32(Info), *E)); continue; }
        for (const auto& P : NvScr::ProgramsFromRecord(Reader, R)) if (!P->IsEmpty()) { G.RunResult(P, Info, 0); ++Ran; }
    }
    Line(Ran >= 2, FString::Printf(TEXT("Doc's two hand-over scripts ran (%d programs)"), Ran));
    Line(PipBoy && G.ItemCount(NvPlayerRef, PipBoy) >= 1, FString::Printf(TEXT("player holds the Pip-Boy (ARMO %08X, count %d)"), uint32(PipBoy), PipBoy ? G.ItemCount(NvPlayerRef, PipBoy) : 0));
    Line(PipBoy && G.Player().Equipped.Contains(PipBoy), TEXT("the Pip-Boy is worn"));
    Line(!(G.DisabledControls & 2) && (G.DisabledControls & 4), FString::Printf(TEXT("the Pip-Boy key is on, fighting still off (controls %02x)"), G.DisabledControls));

    // 2. Open / close / tabs
    Line(G.MenuModeCode != 0, FString::Printf(TEXT("the tutorial box (ShowMessage CGTutorialPipboy) is up first: menu %d"), G.MenuModeCode));
    G.MenuModeCode = 0; G.bUiBlocking = false;       // the player closes it
    NvPip::State(G) = FNvPipBoy();
    Line(NvPip::State(G).DataPage == 4, TEXT("new game DATA default is page 4 / Radio (Interface_SetMainMenuDefaults 0x00705b70, MapMenu::UpdateCurrentPage 0x0079af30)"));
    Line(NvPip::Toggle(G) && G.MenuModeCode == NvPip::Stats, TEXT("first Tab opens STATS (HandleMenuKeyInput: trait 6001 = 0 -> 0x3eb)"));
    Line(NvPip::SetTab(G, NvPip::Items) && G.MenuModeCode == NvPip::Items, TEXT("F2 switches to ITEMS"));
    Line(NvPip::SetTab(G, NvPip::Data) && G.MenuModeCode == NvPip::Data, TEXT("F3 switches to DATA"));
    Line(NvPip::SetTab(G, NvPip::Data) && !NvPip::State(G).bOpen && G.MenuModeCode == 0, TEXT("F3 again on DATA closes"));
    Line(NvPip::Toggle(G) && G.MenuModeCode == NvPip::Data, TEXT("Tab reopens on the last tab (DATA)"));
    Line(NvPip::Toggle(G) && G.MenuModeCode == 0 && !NvPip::State(G).bOpen, TEXT("Tab closes"));
    Line(NvPip::SetTab(G, NvPip::Items) && G.MenuModeCode == NvPip::Items && NvPip::Close(G), TEXT("F2 when closed opens straight at ITEMS"));
    G.MenuModeCode = 1001; Line(!NvPip::Open(G) && !NvPip::State(G).bOpen, TEXT("no opening over another menu")); G.MenuModeCode = 0;
    Line(G.FormByEditorId(TEXT("SOUN"), TEXT("UIPipBoyAccessUp")) && G.FormByEditorId(TEXT("SOUN"), TEXT("UIPipBoyAccessDown")), TEXT("open / close sounds found (SOUN UIPipBoyAccessUp / UIPipBoyAccessDown)"));
    {   // the hum loop: one handle while open, none after the close (OpenPipboyMenu 0x007f8010 / ClosePipboyMenu 0x007f8170)
        FNvAudio& Au = FNvAudio::Of(G); int32 Started = 0, Stopped = 0; uint32 HumFlags = 0; const int64 HumForm = G.FormByEditorId(TEXT("SOUN"), TEXT("UIPipBoyHumLP"));
        const FDelegateHandle HP = Au.OnPlay.AddLambda([&](int32, int64 S, uint32 F) { if (S == HumForm) { ++Started; HumFlags = F; } });
        const FDelegateHandle HS = Au.OnStop.AddLambda([&](int32) { ++Stopped; });
        const bool bOpened = NvPip::Open(G); const int32 Hum = NvPip::State(G).Hum; const bool bHeld = Hum != 0 && Au.Playing.Contains(Hum);
        const bool bClosed = NvPip::Close(G);
        Au.OnPlay.Remove(HP); Au.OnStop.Remove(HS);
        Line(HumForm && G.FormByEditorId(TEXT("SOUN"), TEXT("UIPipBoyStatic")) && bOpened && bHeld && Started == 1 && HumFlags == 0x31 && bClosed && Stopped == 1 && NvPip::State(G).Hum == 0 && !Au.Playing.Contains(Hum),
            FString::Printf(TEXT("hum loop UIPipBoyHumLP: open starts one handle (flags 0x%x), close stops it and empties the handle (started %d, stopped %d)"), HumFlags, Started, Stopped));
    }

    // 3. Each tab's own XML loads with the game's fonts and textures
    for (const int32 T : { NvPip::Stats, NvPip::Items, NvPip::Data })
    {
        FNvHud M; M.bOwnAlpha = true; FString E;
        const bool b = M.Load(Reader, 1280, 720, E, NvPip::XmlOf(T)) && M.MenuTile();
        Line(b, FString::Printf(TEXT("%s loads (%s), unknown tags %d, unresolved %d"), NvPip::XmlOf(T), b ? TEXT("ok") : *E, M.Stats.UnknownTags, M.Stats.UnresolvedCount));
    }
    // 4. STATS filled from the player (after Doc's hand-over above)
    {
        FNvPipUi U; FString E; NvPip::State(G).StatsPage = 0;
        const bool b = U.Load(G, 1280, 720, NvPip::Stats, E);
        Line(b && U.MissingTiles.IsEmpty(), FString::Printf(TEXT("STATS filled: %s, missing [%s]"), b ? TEXT("ok") : *E, *FString::Join(U.MissingTiles, TEXT(", "))));
        if (b)
        {
            const FString Hp = U.Root->GetString(U.U(TEXT("user5"))), Ap = U.Root->GetString(U.U(TEXT("user6"))), Xp = U.Root->GetString(U.U(TEXT("user7")));
            const int32 Lv = int32(U.Root->GetFloat(U.U(TEXT("user8"))));
            Line(Hp.Contains(TEXT("/")) && Ap.Contains(TEXT("/")) && Lv == G.PlayerLevel(), FString::Printf(TEXT("header: HP %s, AP %s, XP %s, level %d"), *Hp, *Ap, *Xp, Lv));
            FString Sp; for (int32 I = 0; I < U.Special.Rows.Num(); ++I) Sp += FString::Printf(TEXT("%s %d, "), *U.Special.Rows[I]->GetString(NvT::String), int32(U.Special.Rows[I]->GetFloat(U.U(TEXT("user1")))));
            bool bSpecialOk = U.Special.Rows.Num() == 7;
            for (int32 I = 0; bSpecialOk && I < 7; ++I) bSpecialOk = int32(U.Special.Rows[I]->GetFloat(U.U(TEXT("user1")))) == int32(G.Av(NvPlayerRef, 5 + I));
            Line(bSpecialOk, FString::Printf(TEXT("S.P.E.C.I.A.L. has 7 rows with the player's values: %s"), *Sp));
            FString Sk; for (FNvTile* T : U.Skills.Rows) Sk += T->GetString(NvT::String) + TEXT(", ");
            bool bSorted = true; for (int32 I = 1; I < U.Skills.Rows.Num(); ++I) bSorted &= U.Skills.Rows[I - 1]->GetString(NvT::String).Compare(U.Skills.Rows[I]->GetString(NvT::String), ESearchCase::IgnoreCase) <= 0;
            Line(U.Skills.Rows.Num() >= 13 && bSorted, FString::Printf(TEXT("Skills: %d rows, sorted by name: %s"), U.Skills.Rows.Num(), *Sk));
            Line(U.Misc.Rows.Num() == 43 && U.Misc.Rows[0]->GetString(NvT::String).Len() > 0, FString::Printf(TEXT("General: 43 rows, first '%s'"), U.Misc.Rows.Num() ? *U.Misc.Rows[0]->GetString(NvT::String) : TEXT("")));
            Report += FString::Printf(TEXT("      perks shown: %d (player has %d)\n"), U.Perks.Rows.Num(), G.Player().Perks.Num());
            FNvTile* Page3 = U.FindId(U.Root, 3);
            U.Click(Page3);
            Line(Page3 && int32(U.Root->GetFloat(U.U(TEXT("user0")))) == 3 && NvPip::State(G).StatsPage == 3, TEXT("clicking the Perks page button (tile id 3) sets page 3 (SetPage: trait 0x1004)"));
        }
    }
    // 4b. STATS card (UpdateStatsDisplay 0x007dc7e0): the Skills page opens on Barter's card; a click on the Guns row shows Guns with the small-arms icon
    {
        NvPip::SetStatsPage(G, 2);
        FNvPipUi U; FString E; const bool b = U.Load(G, 1280, 720, NvPip::Stats, E);
        auto Card = [&](FNvPipUi& V) { FNvTile* B = V.FindId(V.Root, 26); FNvTile* I = V.FindId(V.Root, 25); FNvTile* W = V.FindId(V.Root, 52);
            return FString::Printf(TEXT("icon '%s' (visible %g), weapon icon '%s' (visible %g), text '%s'"), I ? *I->GetString(NvT::FileName) : TEXT("-"), I ? I->GetFloat(NvT::Visible, 1.f) : -1.f,
                W ? *W->GetString(NvT::FileName) : TEXT("-"), W ? W->GetFloat(NvT::Visible, 1.f) : -1.f, B && B->Children.Num() ? *B->Children[0]->GetString(NvT::String).Left(50) : TEXT("-")); };
        FNvTile* Ic = b ? U.FindId(U.Root, 25) : nullptr;
        Line(b && NvPip::State(G).StatsInfoAv == 0x20 && Ic && Ic->GetFloat(NvT::Visible, 1.f) == 1.f && Ic->GetString(NvT::FileName).Len() > 0, FString::Printf(TEXT("Skills page shows the Barter card: %s"), b ? *Card(U) : *E));
        const int32 Gi = b ? U.Skills.Data.Find(41) : INDEX_NONE;
        FNvTile* GunsRow = Gi != INDEX_NONE ? U.Skills.Rows[Gi] : nullptr;
        Report += FString::Printf(TEXT("      Guns row: id %g target %g\n"), GunsRow ? GunsRow->GetFloat(NvT::Id, -1.f) : -2.f, GunsRow ? GunsRow->GetFloat(NvT::Target) : -2.f);
        if (GunsRow) U.Click(GunsRow);
        FNvPipUi U2; const bool b2 = U2.Load(G, 1280, 720, NvPip::Stats, E);
        FNvTile* W2 = b2 ? U2.FindId(U2.Root, 52) : nullptr;
        Line(b2 && NvPip::State(G).StatsInfoAv == 41 && W2 && W2->GetFloat(NvT::Visible, 1.f) == 1.f && W2->GetString(NvT::FileName).Contains(TEXT("sm_arms")), FString::Printf(TEXT("a click on Guns shows its card: %s"), b2 ? *Card(U2) : *E));
        NvPip::SetStatsPage(G, 0);
    }
    // 5. ITEMS: page tabs, the list, equip by click
    {
        const int64 Pistol = G.FormByEditorId(TEXT("WEAP"), TEXT("WeapNV9mmPistol"));
        if (Pistol) G.Player().Items.FindOrAdd(Pistol) += 1;
        FNvPipUi U; FString E; NvPip::State(G).ItemsPage = 0;
        const bool b = U.Load(G, 1280, 720, NvPip::Items, E);
        Line(b && U.MissingTiles.IsEmpty() && U.TabButtons.Num() == 5, FString::Printf(TEXT("ITEMS filled: %s, %d page buttons, missing [%s]"), b ? TEXT("ok") : *E, U.TabButtons.Num(), *FString::Join(U.MissingTiles, TEXT(", "))));
        if (b)
        {
            FString W; for (FNvTile* T : U.TabButtons) W += FString::Printf(TEXT("%s x=%d w=%d, "), *T->GetString(NvT::String), int32(T->GetFloat(U.U(TEXT("_x")))), int32(T->GetFloat(NvT::Width)));
            Report += FString::Printf(TEXT("      page buttons: %s\n"), *W);
            const int32 Row = U.Items.Data.Find(Pistol);
            Line(Pistol && Row != INDEX_NONE, FString::Printf(TEXT("Weapons page lists the 9mm pistol (%d rows)"), U.Items.Rows.Num()));
            if (Row != INDEX_NONE)
            {
                FNvTile* R = U.Items.Rows[Row];
                U.Click(R); Line(G.Player().Equipped.Contains(Pistol), TEXT("clicking the row equips it"));
                U.Click(R); Line(!G.Player().Equipped.Contains(Pistol), TEXT("clicking again takes it off"));
            }
            if (U.TabButtons.Num() == 5) U.Click(U.TabButtons[1]);
            Line(NvPip::State(G).ItemsPage == 1, TEXT("the Apparel button (id 25) sets page 1"));
        }
        FNvPipUi A; FString E2; const bool b2 = A.Load(G, 1280, 720, NvPip::Items, E2);
        FString Ap; for (FNvTile* T : A.Items.Rows) Ap += T->GetString(NvT::String) + TEXT(", ");
        Line(b2, FString::Printf(TEXT("Apparel page: [%s] (Pip-Boy %s)"), *Ap, A.Items.Data.Find(PipBoy) == INDEX_NONE ? TEXT("left out: BMDT non-playable flag 0x40") : TEXT("shown")));
    }
    // 7. The arm: the player's first-person look and the Pip-Boy animation on the first-person skeleton
    {
        FNvLook L; FString E;
        const bool bLook = NvBuildLook(Reader, G.Player().Base ? G.Player().Base : 0x7, &G.Player().Items, &G.Player().Equipped, L, E, G.PlayerLevel(), &G);
        const int32 Swapped = bLook ? NvFirstPersonLook(Reader, L) : 0;
        FString Parts; bool bPipArm = false;
        for (const FNvPart& P : L.Parts) { Parts += P.Model + TEXT(", "); bPipArm |= P.Model.Contains(TEXT("pipboy"), ESearchCase::IgnoreCase); }
        Line(bLook && bPipArm, FString::Printf(TEXT("first-person look: %d parts, %d swapped to 1st.nif, Pip-Boy part %s: %s"), L.Parts.Num(), Swapped, bPipArm ? TEXT("yes") : TEXT("no"), *Parts));
        const TSharedPtr<const FNvSkeleton> Sk = NvLoadSkeleton(Reader, NvFirstPersonSkeleton);
        Line(Sk->Ok() && Sk->BoneOf(TEXT("Camera1st")) != INDEX_NONE, FString::Printf(TEXT("first-person skeleton loads (%d bones, Camera1st %s)"), Sk->Bones.Num(), Sk->BoneOf(TEXT("Camera1st")) != INDEX_NONE ? TEXT("found") : TEXT("missing")));
        const FString File = NvAnimFileFor(Reader, NvFirstPersonSkeleton, NvGroupByName(TEXT("PipBoy")));
        Line(File.Contains(TEXT("pipboy")), FString::Printf(TEXT("the PipBoy group plays %s"), *File));
    }
    // 6. DATA: page buttons, Quests (after Doc's hand-over), Misc notes
    {
        // Doc's second script starts VGenericTimer event 3: SetStage VCG01 200, SetStage VCG02 5 (VGenericTimerSCRIPT); run those stages here
        const int64 Vcg01 = G.FormByEditorId(TEXT("QUST"), TEXT("VCG01")), Vcg02 = G.FormByEditorId(TEXT("QUST"), TEXT("VCG02"));
        if (Vcg01) G.SetQuestStage(Vcg01, 200);
        if (Vcg02) G.SetQuestStage(Vcg02, 5);
        G.MenuModeCode = 0; G.bUiBlocking = false;
        FNvPipUi U; FString E; NvPip::State(G).DataPage = 2; NvPip::State(G).DataQuest = 0;
        const bool b = U.Load(G, 1280, 720, NvPip::Data, E);
        Line(b && U.MissingTiles.IsEmpty() && U.TabButtons.Num() == 5, FString::Printf(TEXT("DATA filled: %s, %d page buttons, missing [%s]"), b ? TEXT("ok") : *E, U.TabButtons.Num(), *FString::Join(U.MissingTiles, TEXT(", "))));
        if (b)
        {
            FString Q; for (FNvTile* T : U.Quests.Rows) Q += T->GetString(NvT::String) + TEXT(", ");
            FString O; for (FNvTile* T : U.Objectives.Rows) O += T->GetString(NvT::String) + TEXT(" | ");
            int32 Shown = 0; for (const auto& QS : G.Script.Quests) if (QS.Value) for (const auto& Ob : QS.Value->Objectives) if (Ob.Value & 1) { ++Shown; break; }
            Line(U.Quests.Rows.Num() == Shown && Shown > 0 && U.Objectives.Rows.Num() > 0 && !U.Objectives.Rows[0]->GetString(NvT::String).IsEmpty(), FString::Printf(TEXT("Quests: %d rows = quests with a shown objective (%d): %s"), U.Quests.Rows.Num(), Shown, *Q));
            Report += FString::Printf(TEXT("      objectives of the first quest: %s\n"), *O);
            Line(U.Notes.Rows.Num() == G.Notes.Num(), FString::Printf(TEXT("Misc: %d note rows (player has %d)"), U.Notes.Rows.Num(), G.Notes.Num()));
            if (U.TabButtons.Num() == 5) U.Click(U.TabButtons[3]);
            Line(NvPip::State(G).DataPage == 3, TEXT("the Misc button (id 35) sets page 3"));
        }
    }
    // 6b. DATA Misc note selection, text payload and the game's default one-second read delay.
    {
        int64 NoteId = 0; NvForms::FItemForm Expected;
        for (const int64 Id : Reader.ListRecords(TEXT("NOTE")))
        {
            FNvRecord R; FString E; NvForms::FItemForm N;
            if (Reader.ReadRecord(Id, R, E) && NvForms::NvReadItemForm(Reader, R, N, E) && N.NoteType == 1 && !N.NoteText.IsEmpty())
            { NoteId = Id; Expected = MoveTemp(N); break; }
        }
        if (NoteId)
        {
            G.Notes.Add(NoteId); FNvPipBoy& P = NvPip::State(G); P.DataPage = 3; P.DataQuest = 0; P.LastTab = NvPip::Data; P.bOpen = true;
            FNvPipUi U; FString E; bool b = U.Load(G, 1280, 720, NvPip::Data, E);
            const int32 Row = b ? U.Notes.Data.Find(NoteId) : INDEX_NONE;
            if (Row != INDEX_NONE) U.Click(U.Notes.Rows[Row]);
            FNvPipUi V; const bool b2 = V.Load(G, 1280, 720, NvPip::Data, E);
            FNvTile* NoteBox = b2 ? V.ById(13) : nullptr;
            FNvTile* TextTile = NoteBox ? NoteBox->FindChildByName(TEXT("MM_DataText")) : nullptr;
            Line(b2 && P.DataQuest == NoteId && TextTile && TextTile->GetString(NvT::String) == Expected.NoteText,
                FString::Printf(TEXT("Misc opens NOTE %08X with the game's text"), uint32(NoteId)));
            NvPip::UpdateNoteRead(G, 1.f);
            Line(NvPip::IsNoteRead(G, NoteId), TEXT("displaying a text note for the default one-second delay marks it read"));
            G.Notes.Remove(NoteId); G.Player().Misc.Remove(NvPip::NoteReadKey(NoteId)); G.Player().Misc.Remove(TEXT("PipBoy.NoteReadElapsed"));
            P.DataQuest = 0; P.bOpen = false; P.LastTab = 0;
        }
        else Line(false, TEXT("reader contains a NOTE form with text"));
    }
    Report += TEXT("Headless only: the window, Tab / F1-F3 keys and the drawn screen need a play test.\n");
    return bOk;
}
static FNvCheck GPipBoyCheck(TEXT("PipBoy"), &PipBoyCheck);
}
bool NvApplyPipBoyCamera(ANvPlayer& P) { return ApplyPipBoyCamera(P); }   // NvPlayer.cpp's Tick: the Pip-Boy camera (UpdateCamera 0x0094ae40)
