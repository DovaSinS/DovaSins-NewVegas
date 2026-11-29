#pragma once
// The player and the HUD: ANvPlayer (first-person character, input, crosshair activation), the game's own bitmap fonts
// (NvMenuFont.cpp) and the HUD menu driver + Slate painter (NvHud.cpp). Positions in game units come from UNvGame::Player().
#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "NewVegasReader.h"
#include "NvGame.h"
#include "NvMenu.h"
#include "UObject/StrongObjectPtr.h"
#include "Widgets/SWidget.h"
#include "Styling/SlateBrush.h"
#include "NvPlayer.generated.h"

class UCameraComponent;
class UTexture2D;
class FNvRules;
class SNvHudWidget;

// The seam to ANvWorld (NvWorld.h): maps a trace hit to a reference id (0 = nothing). The world code sets it.
inline TFunction<int64(const FHitResult&)>& NvRefFromHit() { static TFunction<int64(const FHitResult&)> F; return F; }

// ---------------------------------------------------------------------------------------------------------------------
// Fonts. The game's .fnt files (glyph table) + .tex files (raw RGBA), named in Fallout.ini [Fonts] sFontFile_N.
// ---------------------------------------------------------------------------------------------------------------------
struct FNvGlyph
{
    int32 Tex = 0;                 // index into the font's texture list
    FVector2f UV[4];               // top-left, top-right, bottom-left, bottom-right (as the file stores them)
    float Width = 0, Height = 0, Lead = 0, Spacing = 0, Top = 0;   // GlyphWidthInPixels, GlyphExtent, HorizontalAdvance, HorizontalSpacing, VerticalOffset
    float Advance() const { return Lead + Width + Spacing; }
};

struct FNvFont
{
    int32 Index = 0;               // 1..8 (the tile 'font' trait)
    FString File;                  // e.g. Textures\Fonts\Monofonto_Large.fnt
    float Base = 0;                // fBaseLine: the line step
    float CellHeight = 0;          // glyph 32's height after load = tallest glyph (Font::Load 0x00a152d0 area, font.cpp 1944)
    float MaxDrop = 0, FontHeight = 0, Padding = 0;   // fMaxDrop, fFontHeight, FontManager::GetFontPadding 0x00a1b3a0
    TArray<FString> TexNames;      // from the .fnt, loaded as Textures\Fonts\<name>.tex
    TArray<FIntPoint> TexSize;
    TArray<TArray<uint8>> Pixels;  // RGBA8 per texture
    FNvGlyph G[256];
    bool bLoaded = false;
    FString Error;
};

struct FNvTextLine { int32 Start = 0, End = 0; float Width = 0; bool bHyphen = false; };   // End exclusive; bHyphen = draw a '-' after it
struct FNvTextLayout { TArray<FNvTextLine> Lines; float Width = 0, Height = 0; int32 LineCount = 0; };

class FNvFonts
{
public:
    static FNvFonts& Get();
    // Reads Fallout.ini (next to Data, else Fallout_default.ini) [Fonts] and loads every listed font; true when at least one loaded.
    bool Load(UNvGameReader& Reader, FString& Report);
    bool IsLoaded() const { return bLoaded; }
    const FNvFont* Font(int32 Index) const;                       // 1..8, clamped like the tile code (ClampFont); null if not loaded
    // FontManager::GetStringDimensions 0x00a1b020, plus the line breaks it implies. Wrap <= 0 = no wrapping.
    FNvTextLayout Layout(const FString& Text, int32 FontIndex, float Wrap) const;
    // Runtime only (needs the renderer): a UTexture2D / brush per font texture.
    UTexture2D* Texture(int32 FontIndex, int32 TexIndex);
    FSlateBrush* Brush(int32 FontIndex, int32 TexIndex);
    // The game folder's ini value (Fallout.ini first, else Fallout_default.ini); empty if neither has it.
    FString IniValue(const FString& Section, const FString& Key) const;
    // Our own prefs file Saved/NvPrefs.ini (the start menu's settings write here, never into the game's ini): its values win over the game folder's.
    void SetIniValue(const FString& Section, const FString& Key, const FString& Value);
    bool SavePrefs() const;
    static FString PrefsPath();
    FString GameFolder() const { return GameDir; }
    TArray<FString> LoadLog;
private:
    TArray<TUniquePtr<FNvFont>> Fonts;
    TMap<int64, TStrongObjectPtr<UTexture2D>> Textures;
    TMap<int64, TSharedPtr<FSlateBrush>> Brushes;
    TMap<FString, FString> Ini;   // "section|key" lower-case -> value
    TMap<FString, TPair<FString, FString>> Prefs;   // "section|key" lower-case -> (Section, Key=Value line) as written to NvPrefs.ini
    FString GameDir;
    bool bLoaded = false;
};
// The hook SNvHudWidget (and anything else) paints text through. One provider for the whole process.
inline FNvFonts& NvMenuFontProvider() { return FNvFonts::Get(); }

// ---------------------------------------------------------------------------------------------------------------------
// Player numbers (movement, size, camera) derived from the GMST records and the player's own NPC_/RACE records.
// ---------------------------------------------------------------------------------------------------------------------
struct FNvPlayerNumbers
{
    double WalkUnits = 0, RunUnits = 0, SneakUnits = 0;     // game units per second
    double WalkCm = 0, RunCm = 0, SneakCm = 0;
    double JumpHeightUnits = 0, JumpHeightCm = 0, JumpSpeedCm = 0;   // fJumpHeightMin; launch speed for that height under UE gravity
    double FallMinUnits = 0, FallMult = 0, FallExponent = 0;         // fJumpFallHeightMin / Mult / Exponent
    double StandHeightUnits = 0, EyeHeightUnits = 0, RadiusUnits = 0; // capsule full height, camera height, capsule radius (units)
    double StandHeightCm = 0, EyeHeightCm = 0, RadiusCm = 0, HalfHeightCm = 0;
    double FovDegrees = 0;                                  // fDefaultFOV (the player's FOV at reset, blk_00920000 PlayerCharacter reset: SetFOV(fDefaultFOV))
    double WorldFovDegrees = 0;                             // fDefaultWorldFOV: the base the mouse speed is scaled against
    double PickLengthUnits = 0;                             // iActivatePickLength
    double AirMove = 0;                                     // fJumpMoveMult (read, NOT applied: use is unproven)
    double MouseRadPerCount = 0;                            // [Controls] fMouseSensitivity: radians per mouse count
    bool bInvertY = false;                                  // [Controls] bInvertYValues
    double ThirdBackUnits = 0, ThirdRightUnits = 0, ThirdUpUnits = 0;   // third-person camera: distance behind, right, up (game units)
    int32 PresentInterval = 1, FpsClamp = 0;                // [Display] iPresentInterval, [General] iFPSClamp
    bool bEyeFromSkeleton = false;                          // eye height read from the first-person skeleton's Camera1st node
    bool bAlwaysRun = false;                                // [Controls] bAlwaysRunByDefault
    TArray<FString> Notes;                                  // where each number came from / what was missing
    TArray<FString> Missing;                                // setting names looked up and not found
};
// A number from Fallout.ini (else Fallout_default.ini); Default when neither has it. Defaults are the values the game registers in code (see each use's src comment).
double NvIniNumber(const TCHAR* Section, const TCHAR* Key, double Default);
bool NvPipBoyActive(UNvGame& G);   // PlayerCharacter_IsPipboyActive 0x00967ae0 (NvPipBoy.cpp)
FLinearColor NvSystemColor(int32 Id);   // the game's system colours 1..6 (SystemColorManager 0x00718c90; NvHud.cpp)
FNvPlayerNumbers NvPlayerNumbers(UNvGameReader& Reader, FNvRules& Rules);

// ---------------------------------------------------------------------------------------------------------------------
// The HUD (HUDMainMenu): loads menus/main/hud_main_menu.xml, builds the tiles the way HUDMainMenu_Create does, and drives them.
// ---------------------------------------------------------------------------------------------------------------------
struct FNvPrompt
{
    FString Name, Action, Text;    // Text = what the HUD shows (Action + Name)
    bool bShow = false, bAlt = false, bLocked = false;   // bAlt: the prompt uses system colour 2 (&hudalt;) instead of 1 (UpdateActivatePrompt: talkable non-teammate, or a hostile / seen actor)
    int64 Ref = 0;
};

enum class ENvCompassKind : uint8 { Quest, Marker, Actor };
struct FNvCompassMark { ENvCompassKind Kind = ENvCompassKind::Marker; FVector Pos = FVector::ZeroVector; bool bDiscovered = true; };

class FNvHud
{
public:
    FNvHud();
    ~FNvHud();
    bool Load(UNvGameReader& InReader, float PixelW, float PixelH, FString& Error, const FString& XmlPath=FString());   // empty path loads HUD; otherwise original menu XML with the same font/texture painter.
    bool IsLoaded() const { return Menu != nullptr; }
    void BindGame(UNvGame* Game);                // OnMessage / OnQuestChanged / OnRefChanged subscriptions
    void UnbindGame();
    void Tick(float Dt);                         // animations, message timers, banners, live values from UNvGame::Player()
    TSharedRef<SWidget> MakeWidget();            // Slate (runtime only)
    void AddToViewport(UWorld* World);
    void RemoveFromViewport();

    // ---- the functions the live HUD and the check both use ----
    void SetHealth(float Fraction, bool bNoHealthTick = false);        // UpdateActorValueMeter case 16 (0x00771540)
    void SetActionPoints(float Fraction);                              // case 12
    void SetHeading(float RadiansZ, const FVector& PlayerPos, const TArray<FNvCompassMark>& Marks);   // HUDMainMenu_UpdateCompass 0x00779070
    void SetAmmo(int32 InClip, int32 Total, const FString& AmmoName, float ConditionFraction, bool bShow);   // AmmoHUD::UpdateAmmoHUD 0x007721c0
    void ShowPrompt(const FNvPrompt& P);                               // UpdateActivatePrompt 0x00775a00
    void HidePrompt();
    void AddMessage(const FString& Text, int32 Kind = 0, const FString& Icon = FString(), float Seconds = 2.f);   // MessageHUD::AddMessage 0x007747c0 area
    void ShowQuest(const FString& Title, const TArray<FString>& Lines, bool bStarted);                          // QHud::UpdateQuestNotification 0x0077a650
    void AddXp(int32 Gained, int32 NewTotal, int32 Level);             // HUDMainMenu_UpdateXPMeter 0x0077c4e0
    void SetSneak(bool bSneaking);
    void ResetOpacity();                         // HUDMainMenu_ResetHUDOpacity 0x0077e430 with [Interface] fHudOpacity
    void SetCrosshair(bool bVisible);
    void SetPlayerRef(UNvGame* G) { Game = G; }

    // Game text: GMST string by editor id (plugin record first, then the engine default from FalloutNV.exe, kept in NvHud.cpp).
    FString GameString(const TCHAR* Name);
    // The word the game shows for a reference (sTargetTypeTake ...). Base type from FNvRefState::BaseSig.
    FNvPrompt MakePrompt(int64 RefId, FNvRefState* Ref = nullptr);

    // Check support
    FNvTile* Slot(int32 N) const { return Slots.IsValidIndex(N) ? Slots[N] : nullptr; }
    // Which HUD parts show: HUDMainMenu_UpdateVisibilityState 0x00771700 (NvHud.cpp). Mask bit n = m_pTiles[59 + n].
    static int32 VisibilityMask(int32 TopMenu, int32 DisabledControls, int32 Previous, int32* OutState = nullptr);
    void UpdateVisibility();
    int32 VisMask = 0x1ffff, VisState = 2; float VisSaved[32] = {}; bool bVisHidden[32] = {};
    FNvMenuSystem& System() { return Sys; }
    FNvTile* MenuTile() const { return Menu; }
    int32 MissingNames() const { return Missing.Num(); }
    const TArray<FString>& MissingTextList() const { return MissingText; }
    const TArray<FString>& MissingList() const { return Missing; }
    FLinearColor SystemColor(int32 Id) const;    // iSystemColor{HUDMain,HUDAlt}{Red,Green,Blue}
    float ScreenW() const;
    float ScreenH() const;
    float Opacity = 1.f;                         // fHudOpacity
    bool bRendered = false;                      // true = drawn into a rendered menu's 1280 x 960 picture (FORenderedMenu::Render 0x007fba00): SNvHudWidget::OnPaint
    bool bOwnAlpha = false;                      // true = a tile draws with its own alpha only, as the game does (tile_ob1_variant.cpp line 4905, tiletext.cpp 0x00a21af0 area: GetFloat(0xfa9) / 255, no parent factor). The HUD keeps its older parent-multiplied look; the character screens (NvCharGen.cpp) need the game's rule (list rows are alpha 0 hotrects with visible text inside)
    FNvMenuStats Stats;
    UNvGameReader* Reader = nullptr;
    FString ResolveText(const FString& S);      // "&-sName;" -> GMST text; other strings unchanged

private:
    friend class SNvHudWidget;
    struct FTween { FNvTile* Tile; int32 Trait; float From, To, Dur, T; };   // T < 0 = waiting to start
    struct FTimer { float T; TFunction<void()> Fn; };
    FNvMenuSystem Sys;
    FNvTile* Menu = nullptr;
    TArray<FNvTile*> Slots;                      // m_pTiles[1..86], 0 unused
    TArray<FString> Missing;                     // tile / trait / template names asked for and not found
    TArray<FTween> Tweens;
    TArray<FTimer> Timers;
    TArray<FString> MissingText;                 // GMST strings asked for and found nowhere
    bool bStringsLoaded = false, bRefreshing = false;
    void After(float Seconds, TFunction<void()> Fn) { Timers.Add({ Seconds, MoveTemp(Fn) }); }
    TMap<FString, FString> StringCache;
    TUniquePtr<FNvRules> Rules;
    TArray<FNvTile*> CompassNpc, CompassQuest, CompassMarker, QuestLines, QuestChecks, QuestAdded;
    float PixW = 0, PixH = 0;                    // the window's pixel size (the game's widescreen test is height / width != 0.75 on pixels)
    float StripW = 0;                            // width in pixels of the compass strip texture (the crop scrolls over it)
    int32 TraitOriginalX = 0, TraitTotalWidth = 0, TraitImageWidth = 0, TraitHeading = 0, TraitDistance = 0, TraitXMin = 0, TraitXMax = 0;
    float MsgTime = 0, MsgHold = 0;
    int32 AddonSeen = 0; float AddonAge = 0;     // the add-on list (UNvGame::AddonLines): lines seen, seconds since the last one
    struct FMsg { FString Text, Icon; float Seconds; };
    TArray<FMsg> Messages;
    struct FQuestBanner { FString Title; TArray<FString> Lines; bool bStarted; };
    TArray<FQuestBanner> Banners; float BannerTime = 0;
    int32 XpSeen = -1, XpGen = 0;
    float LastAp = 1, LastHp = 1;
    bool bSneak = false;
    FDelegateHandle HMsg, HQuest, HRef;
    UNvGame* Game = nullptr;
    TSharedPtr<SNvHudWidget> Widget;
    int64 LastPromptRef = -1;
    FNvTile* Named(FNvTile* Parent, const TCHAR* Name);
    FNvTile* Make(FNvTile* Parent, const TCHAR* Template);
    void N(FNvTile* T, int32 Trait, float V);
    void S(FNvTile* T, int32 Trait, const FString& V);
    void Brightness(FNvTile* T, int32 Style);                   // HUDMainMenu_SetBrightness 0x00774800
    void Meter(FNvTile* T, float Pct, int32 Justify, int32 MinTicks, int32 Shift);   // UpdateMeterTile 0x007748b0
    void Animate(FNvTile* T, int32 Trait, float From, float To, float Seconds, float Delay = 0.f);
    void BuildTiles(FString& Error);
    void RefreshText(FNvTile* T);
    void RefreshAllText(FNvTile* T);
    void Show(FNvTile* T, bool bOn) { N(T, NvT::Visible, bOn ? 1.f : 0.f); }
    void NextMessage();
    void NextBanner();
    void PullGame(float Dt);
};

// ---------------------------------------------------------------------------------------------------------------------
// The player.
// ---------------------------------------------------------------------------------------------------------------------
UCLASS()
class ANvPlayer : public ACharacter
{
    GENERATED_BODY()
public:
    ANvPlayer();
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    virtual void Tick(float Dt) override;
    virtual void SetupPlayerInputComponent(UInputComponent* In) override;

    UPROPERTY(VisibleAnywhere, Category = "NewVegas") TObjectPtr<UCameraComponent> Eye;
    FNvPlayerNumbers Numbers;
    bool bNumbersLoaded = false;
    bool bSneaking = false, bWalkHeld = false, bAlwaysRun = false, bThirdPerson = false, bDrawn = false, bFiring = false;
    bool bHeld = false;                          // true while the cell under the pawn is not built yet: no gravity, no walking, no position written back
    int64 LookRef = 0;                           // the reference under the crosshair (0 = none)
    FNvPrompt Prompt;

    // Placeholder events for the systems that do not exist yet (Pip-Boy, pause menu, weapon use). Bind to them.
    DECLARE_MULTICAST_DELEGATE(FNvPlayerEvent);
    FNvPlayerEvent OnPipBoy, OnPause, OnReadyWeapon, OnFirePressed, OnFireReleased, OnToggleThirdPerson;

    void MoveForward(float V);
    void MoveRight(float V);
    void StartJump();
    void StopJump();
    void ToggleSneak();
    bool ControlAllowed(int32 Argument) const;                  // DisablePlayerControls argument slot (0 movement .. 6 sneaking)
    void SetPauseMenu(bool bOpen);
    bool ShowPauseSettings();                           // integration test uses the same panel transition as the Settings button
    void OnWalkPressed(); void OnWalkReleased(); void OnPipBoyPressed(); void OnReadyPressed(); void OnFirePress(); void OnFireRelease(); void OnPausePressed(); void OnThirdPersonPressed();
    virtual void Landed(const FHitResult& Hit) override;
    void DoActivate();                           // E: UNvGame::Activate(LookRef, NvPlayerRef)
    int64 PickReference(FHitResult* OutHit = nullptr) const;   // crosshair trace (UpdateActivatePick 0x0070bc20)
    void SyncFromGame();                         // when PlayerCell changed (a door teleported the player), move the pawn to Player().Pos
    void SyncToGame();                           // write Pos/Rot into UNvGame::Player() each frame
    void Hold();                                 // freeze the pawn (movement mode none, zero velocity) until ANvWorld::IsAreaReady()
    bool AreaReady();
    void PlaceEye();                             // first- or third-person camera spot
    UNvGame* Game() const;
    FNvHud* Hud() { return HudPtr.Get(); }
    bool bTemp1st = false, bTemp1stFrom3rd = false;  // PlayerCharacter +0x64f (temp first person on) / +0x650 (it switched from third person)
    void ForceTemp1stPerson();                   // PlayerCharacter_ForceTemp1stPerson 0x00950460 (the Pip-Boy opening)
    void UpdateTemp1stPerson(bool bPipBoyActive);   // PlayerCharacter_UpdateTemp1stPerson 0x00950530

private:
    TUniquePtr<FNvHud> HudPtr;
    TSharedPtr<SWidget> PauseWidget;
    int32 MenuBeforePause = 0;
    bool bPauseWasActive = false;
    int64 LastCell = 0, LastWorld = 0;
    FVector LastSentPos = FVector::ZeroVector;
    float PromptTimer = 0.f;
    int64 PromptRef = -1;
    int32 LastInputGateState = -1;
    double FallTopZ = 0.0;
    double PickLengthCm = 0;
    TWeakObjectPtr<AActor> WorldActor;
    float ThirdDistUnits = 0;                    // current chase distance: reset to fVanityModeWheelDeadMin when third person starts
    bool bTemp3rd = false, bTempFromFirst = false;   // PlayerCharacter +0x64d (temp third person on) / +0x64e (it switched from first person)
    void ForceTemp3rdPerson();                   // PlayerCharacter_ForceTemp3rdPerson 0x00950340 (camera distance forced)
    // PlayerCharacter_FocusOnActor 0x00953060 state: the focus angles (+0x670 / +0x674), the pitch / yaw turns running, the last rate (xFocus), the zoom-in clock
    float FocusAngleA = 0, FocusAngleB = 0, FocusRate = 0, FocusDist = 0, FocusAngle = 0, ZoomTime = 0; bool bFocusPitch = false, bFocusYaw = false; int64 FocusSpeaker = 0;
    void FocusOnSpeaker(int64 Speaker, float Dt);
};
