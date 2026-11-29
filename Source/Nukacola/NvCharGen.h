#pragma once
// The character screens (area "CharGen"): message box, Reflectron (race / sex), Vigor Tester (SPECIAL), tag skills, traits.
// Rules half: plain functions on UNvGame state (no UE actors, headless-safe). Screen half: FNvCharUi binds the game's own menu XML
// to those rules; the Slate widget and the open / close plumbing are at the end of NvCharGen.cpp.
#include "CoreMinimal.h"

class UNvGame;

// Menu class ids (the &XxxMenu; entities, NvMenu.cpp table). While a screen is open UNvGame::MenuModeCode holds its id.
namespace NvCharCode { enum : int32 { Message = 1001, RaceSex = 1036, CharGen = 1048, LoveTester = 1074, Trait = 1084 }; }

// RaceSexMenu option lists (racesexmenu.cpp SetupRaceMenu 0x007acb60): 20 lists, each a header row plus its options.
// Kind = the option's id: < 20 opens that list; 21 male, 22 female, 23 race, 24 preset slider, 25 randomize, 26 age slider, 27 hair, 28 facial hair,
// 29 hair colour preset slider, 30 / 31 / 32 red / green / blue sliders, 33 eye colour, 34 shape slider, 35 tone slider.
// Label: the text; with Key set it is a format ("%s", "1. %s", "%s >") filled with the game setting Key (the UI reads the setting).
struct FNvRsOpt { int32 Kind = 0; FString Label, Key; int64 Form = 0; bool bSlider = false; int32 Lo = 0, Hi = 0, Value = 0, Jump = 1; FString Display, DisplayKey; bool bEnabled = true; };   // Display (user5): the value as text unless set; DisplayKey = a game setting shown instead
struct FNvRsList { FString Name, Key; int32 Back = 20, Next = 20; TArray<FNvRsOpt> Opts; int32 Scroll = 0; };   // Back / Next: list ids, 20 = none
struct FNvCharScreen
{
    int32 Code = 0;                 // the open screen's menu class id; 0 = none
    int32 Serial = 0;               // +1 on every open and close (the UE side rebuilds its widget on a change)
    // LoveTesterMenu (1074)
    int32 Available = 0;            // LoveTesterMenu unk58: the SPECIAL total that must be reached
    int32 Position = 0;             // +0x48 page 0..8: 1..7 = one stat each, 8 = the index page (ctor 0x00720550: 0)
    int32 Special = 1;              // +0x4c the index page's selected stat 1..7 (ctor: 1; HandleButton 6 / 7)
    float Elapsed = 0;              // +0x50 the menu clock, seconds (UpdateAnimation 0x00791ab0 adds each frame)
    bool bFinished = true;          // +0x54 the page sequence is over (ctor: true); page turns wait for it
    bool bIncreasing = true;        // increasing170: the last page turn went forward (upNames) or back (downNames)
    float SeqStart = 0;             // Elapsed when the page sequence started (the sequence's time = Elapsed - SeqStart)
    TMap<FString, float> SeqLength; // the front model's sequences: name -> seconds (read from the game's NIF at open)
    int32 Refresh = 0;              // +1 on every RefreshPage 0x00795e20 (the machine redraws the page's controls)
    // CharGenMenu (1048), mode 1 = tag skills
    int32 MaxPoints = 0, Used = 0;  // m_iPointsRemaining, m_iPointsUsed
    bool bOnlyAdd = false, bShowTagged = false;   // byte +0x54, byte +0x55
    TArray<int32> Skills; TSet<int32> Picked;     // list rows (sorted by name) and the rows whose _selected is set
    // TraitMenu (1084)
    int32 MaxTraits = 0; TArray<int64> Traits; TArray<bool> TraitOpen; TSet<int64> PickedTraits;   // TraitOpen = _TextAlpha 255 (may be picked)
    // MessageMenu (1001)
    FString Text, Title, Icon; TArray<FString> Buttons;   // Title / Icon: QueueMessage 0x007a8e60 apcTitle / apcIconFilename; an empty button keeps its index but is not shown
    // RaceSexMenu (1036)
    int32 RaceKind = 0;             // Interface_CreateRaceSexMenu argument
    float ZoomDesired = 0, ZoomVelocity = 0, ZoomCurrent = 0;   // RaceSexMenu +0xc8 desired, +0xcc velocity, +0xd0 current = RaceSexMenuCamera fProgress (UpdateZoomAndScroll 0x007ae420)
    float Turn = 0;                 // the face scene node's z angle (RaceSexMenu_RotatePlayer 0x007b1970)
    float DownX = 0;                // RaceSexMenu +0xb8: the mouse x at the last down click / drag step (DoDownClick 0x007ae1b0, DoStillDown 0x007ae240)
    TArray<FNvRsList> Lists; int32 Active = 0, NameList = 3;   // menu user0 (the active list); +0x120: the list whose next button is Done
    TArray<int64> Presets;          // +0xdc: the preset NPCs of the player's race and sex (TESNPC_FillCharGenPresetList 0x00603280)
    int32 RowsSerial = 0;           // +1 when a list's rows change (the UI makes its row tiles again)
    int32 Slot = 0;                 // the device button whose glow shows: the last list < 4 made active (SetActiveList 0x007af180 -> UpdateSlotSelection 0x007fe950)
    bool bConfirm = false;          // the "done?" box is up (UpdateRaceSexMenu 0x007ada40 answers it)
    bool bAskRandom = false;        // the "randomize your head?" box is up (RaceSexMenu_RandomizeCallback 0x007b51f0 answers it)
    bool bFlag7 = false;            // RaceSexMenu flag 7: set by randomize / age, cleared by the other option picks (then randomize asks again)
    int32 DragOpt = -1, DragBase = 0;   // DoDownClick 0x007ae1b0 case 0x69: the slider row being dragged and its value at the down click
    TArray<FNvCharScreen> Waiting;  // screens asked for while one is open (the game stacks menus; here they open one after the other)
};

namespace NvChar
{
    FNvCharScreen& Screen(UNvGame& G);
    // LoveTesterMenu
    void OpenLoveTester(UNvGame& G, int32 Points);
    int32 LoveUsed(UNvGame& G);
    int32 LoveAv(const FNvCharScreen& S);                    // the page's stat (5..11) or -1
    const TCHAR* LoveSeq(const FNvCharScreen& S);            // the page sequence playing now (upNames / downNames), null = none
    bool LoveStep(UNvGame& G, bool bForward);                // StepPosition 0x007949f0: page turn; forward on the last page = "all done"
    void LoveButton(UNvGame& G, int32 Button);               // HandleButton 0x00791e40 (0 / 1 page, 2 / 3 + / -, 4 done, 6 / 7 index row; 5 = the pick: UE side)
    bool LoveKey(UNvGame& G, int32 Key);                     // HandleKeyInput 0x007927a0 (chars '+' '=' '-' '_', 0x80000001..4 = left, right, up, down)
    void LoveTick(UNvGame& G, float Dt, bool bDoneKey);      // UpdateAnimation 0x00791ab0 (bDoneKey: DIK 30, 16 on FRENCH, went down this frame)
    // the machine's click callbacks (LoveTesterMenu::Init 0x007928e0 hands one to each named control)
    enum class ELoveClick : uint8 { DecreaseCurrent, IncreaseCurrent, StepOne, StepZero, Decrease, Increase, AllDone };
    void LoveClick(UNvGame& G, ELoveClick What, int32 Av);
    // CharGenMenu, tag skills
    void OpenTags(UNvGame& G, int32 Points, bool bOnlyAdd, bool bShowTagged);
    bool TagToggle(UNvGame& G, int32 SkillAv);
    void TagReset(UNvGame& G);
    bool TagDone(UNvGame& G);
    float TagBonus(UNvGame& G);
    // TraitMenu
    void OpenTraits(UNvGame& G);
    bool TraitToggle(UNvGame& G, int64 Perk);
    void TraitReset(UNvGame& G);
    void TraitDone(UNvGame& G);
    // MessageMenu
    void OpenMessage(UNvGame& G, const FString& Text, const TArray<FString>& Buttons, const FString& Title = FString(), const FString& Icon = FString());
    void MessagePick(UNvGame& G, int32 Button);
    // RaceSexMenu
    void OpenRace(UNvGame& G, int32 Kind);
    void RaceDone(UNvGame& G);                               // closes the Reflectron (the confirm box's yes)
    void RaceClick(UNvGame& G, int32 Opt);                   // a row of the active list (RaceSexMenu_DoClick 0x007adce0)
    bool RaceSlide(UNvGame& G, int32 Opt, int32 Value);      // a slider's new value; true = it changed
    void RaceWheel(UNvGame& G, bool bUp, bool bOnZoomTile);  // a mouse wheel notch (UpdateZoomAndScroll 0x007ae420, mouse branch)
bool RaceZoomTick(UNvGame& G, double DeltaMs);           // one frame of the eased zoom; true = the zoom moved
bool RaceTurn(UNvGame& G, float Offset, bool bForce);    // RaceSexMenu_RotatePlayer 0x007b1970: true = the angle changed
void RaceRandomAnswer(UNvGame& G, int32 Button);   // the "randomize your head?" box closed with this button (RaceSexMenu_RandomizeCallback 0x007b51f0)
void RaceDown(UNvGame& G, int32 TileId, float MouseX, int32 OptIndex = -1);   // RaceSexMenu_DoDownClick 0x007ae1b0 (tile 1 the face grab, 0x69 a slider marker on row OptIndex)
void RaceStillDown(UNvGame& G, int32 TileId, float MouseX, float Width, int32 OptIndex = -1);   // RaceSexMenu_DoStillDown 0x007ae240 (tile 1: turn the body by tile 1's width; 0x69: drag the slider by its bar's width)
void RaceBack(UNvGame& G);                               // tile 4
    void RaceButton(UNvGame& G, int32 Slot);                 // a device button (0 Sex, 1 Race, 2 Face, 3 Hair): HandleRaceSexMenuInput 0x007fe6c0
    void RaceNext(UNvGame& G);                               // tile 5 (on the name list: the confirm box)
    bool RaceSelected(UNvGame& G, const FNvRsOpt& O);        // the row's _selected 2 (ApplyToAllTiles predicates)
    // Text the game shows for an actor value (ActorValueInfo full name / description / icon); false = no AVIF record matched
    bool AvText(UNvGame& G, int32 Av, FString& Name, FString* Description = nullptr, FString* Icon = nullptr);
}
FString NvRsText(UNvGame& G, const TCHAR* Name);   // a string setting: the plugin's GMST, else the exe default (NvCharGen.cpp GDefs)
