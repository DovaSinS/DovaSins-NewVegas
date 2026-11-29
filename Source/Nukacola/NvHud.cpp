// NvHud.cpp: the HUD (HUDMainMenu) and the "Player" check.
//  - FNvHud loads menus/main/hud_main_menu.xml through FNvMenuSystem, builds the tiles the way HUDMainMenu_Create (0x0076bfe0) does
//    and drives them with the same arithmetic as the game's update functions (meters, compass, ammo, messages, quest banners, XP).
//  - SNvHudWidget paints the tile tree with the game's bitmap fonts (NvMenuFont.cpp), system colours from Fallout.ini and
//    colour / alpha inheritance from parents. NvMenuDraw.cpp (SNvMenu) is untouched.
// The slot numbers (Slots[n]) are the game's HUDMainMenu::m_pTiles indices.
#include "NvPlayer.h"
#include "NvRules.h"
#include "NvForms.h"
#include "NifFile.h"
#include "NvActors.h"
#include "NvEffects.h"
#include "NvWorld.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "Misc/FileHelper.h"
#include "Rendering/DrawElements.h"
#include "Styling/CoreStyle.h"
#include "Widgets/SLeafWidget.h"

// ---------------------------------------------------------------------------------------------------------------------
// Engine defaults. The plugins only override some settings; the rest live in FalloutNV.exe. Values below are read from the
// exe's data (addresses from the decompile's symbol table units.json: runtimeFloatSettingDefaultN / g_xxxx_arg1) and from the
// decompile's global initializers (global_object_initializers*.cpp: the integer literals). A plugin record always wins.
// ---------------------------------------------------------------------------------------------------------------------
namespace
{
struct FNum { const TCHAR* Name; double V; const TCHAR* Src; };
const FNum GNums[] = {
    {TEXT("fMoveBaseSpeed"), 85.0, TEXT("exe 0x102bc30")}, {TEXT("fMoveRunMult"), 4.0, TEXT("exe 0x101e570")},
    {TEXT("fMoveSneakMult"), 0.6, TEXT("exe 0x1018180")}, {TEXT("fMoveNoWeaponMult"), 1.1, TEXT("exe 0x1056528")},
    {TEXT("fJumpHeightMin"), 64.0, TEXT("exe 0x101e6ec")}, {TEXT("fJumpFallHeightMin"), 256.0, TEXT("exe 0x1032adc")},
    {TEXT("fJumpFallHeightMult"), 0.025, TEXT("exe 0x10313d4")}, {TEXT("fJumpFallHeightExponent"), 2.0, TEXT("exe 0x10162c0")},
    {TEXT("fJumpMoveMult"), 0.3, TEXT("exe 0x1017870")}, {TEXT("fOverShoulderFOV"), 55.0, TEXT("exe 0x102edc0")},
    {TEXT("iActivatePickLength"), 150, TEXT("initializer g_011d10d4")}, {TEXT("iHUDMaxCompassNPCTicks"), 10, TEXT("initializer g_011d32d0")},
    {TEXT("fHudOpacity"), 1.0, TEXT("initializer g_011d9774")},
    {TEXT("fVanityModeWheelDeadMin"), 75.0, TEXT("exe 0x102f0f8")}, {TEXT("fOverShoulderPosX"), 40.0, TEXT("exe 0x104ef80")},
    {TEXT("fOverShoulderPosZ"), -10.0, TEXT("exe 0x104eb20")}, {TEXT("fOverShoulderStartBlendDist"), 0.0, TEXT("initializer g_011cd844")},
    {TEXT("fQuestCinematicCharacterFadeIn"), 2.0, TEXT("exe 0x10162c0")}, {TEXT("fQuestCinematicCharacterFadeInDelay"), 0.1, TEXT("exe 0x101e2bc")},
    {TEXT("fQuestCinematicCharacterFadeOut"), 2.0, TEXT("exe 0x10162c0")}, {TEXT("fQuestCinematicCharacterRemain"), 4.0, TEXT("exe 0x101e570")},
    {TEXT("fDefaultNoticeTextDisplayTime"), 0.5, TEXT("exe 0x1016248")}, {TEXT("fNoticeTextTimePerCharacter"), 0.06, TEXT("exe 0x1018160")},
};
struct FStr { const TCHAR* Name; const TCHAR* V; const TCHAR* Src; };
const FStr GStrs[] = {
    {TEXT("sHitPointsShort"), TEXT("HP"), TEXT("exe 0x105b01c")}, {TEXT("sActionPointsShort"), TEXT("AP"), TEXT("exe 0x105b034")},
    {TEXT("sInventoryAmmo"), TEXT("AMMO"), TEXT("exe 0x101c524")}, {TEXT("sInventoryCondition"), TEXT("CND"), TEXT("exe 0x105b6f8")},
    {TEXT("sEmpty"), TEXT("[EMPTY]"), TEXT("exe 0x105b058")}, {TEXT("sLocked"), TEXT("Locked"), TEXT("exe 0x1060314")},
    {TEXT("sSearch"), TEXT("Search"), TEXT("exe 0x1062acc")}, {TEXT("sSteal"), TEXT("Steal"), TEXT("exe 0x104cf9c")},
    {TEXT("sPickpocket"), TEXT("Pickpocket"), TEXT("exe 0x104cf7c")}, {TEXT("sRadsPerSecond"), TEXT("RAD/SEC"), TEXT("exe 0x105b048")},
    {TEXT("sStatsXP"), TEXT("XP"), TEXT("exe 0x105f298")}, {TEXT("sLevelUp"), TEXT("LEVEL UP"), TEXT("exe 0x105b09c")},
    {TEXT("sQuestAddedText"), TEXT("Quest added"), TEXT("exe sQuestAddedText")}, {TEXT("sQuestCompletedText"), TEXT("Quest completed"), TEXT("exe sQuestCompletedText")},
    {TEXT("sQuestFailed"), TEXT("Quest FAILED"), TEXT("exe sQuestFailed")}, {TEXT("sDiscoveredText"), TEXT("You have discovered"), TEXT("exe sDiscoveredText")},
    // The exe's string table lists the sTargetType* names with their values pooled next to or near them. A plugin GMST record always wins (GameString).
    {TEXT("sStatsH20Abbrev"), TEXT("H20"), TEXT("exe 0x105f39c")}, {TEXT("sStatsSLPAbbrev"), TEXT("SLP"), TEXT("exe 0x1043e94")}, {TEXT("sStatsFODAbbrev"), TEXT("FOD"), TEXT("exe 0x105f3c0")},
    {TEXT("sStatsRADAbbrev"), TEXT("RAD"), TEXT("exe 0x105f388")}, {TEXT("sStatsLMBAbbrev"), TEXT("LMB"), TEXT("exe 0x105f3d4")},
    {TEXT("sTargetTypeTake"), TEXT("Take"), TEXT("exe 0xc634ef")}, {TEXT("sTargetTypeSit"), TEXT("Sit"), TEXT("exe 0xc634cb")},
    {TEXT("sTargetTypeRead"), TEXT("Read"), TEXT("exe 0xc6348b")}, {TEXT("sTargetTypeTalk"), TEXT("Talk"), TEXT("exe 0xc614a7")},
    {TEXT("sTargetTypeOpen"), TEXT("Open"), TEXT("exe 0xc1092f")}, {TEXT("sTargetTypeOpenDoor"), TEXT("Open"), TEXT("exe 0xc1092f")},
    {TEXT("sTargetTypeActivate"), TEXT("Activate"), TEXT("exe 0xc4012f")}, {TEXT("sTargetTypeSleep"), TEXT("Sleep"), TEXT("exe 0xc621d3")},
    // The other sTargetType* defaults, from the string pool next to their names (VA 0x1064954..0x1064af0, VA = file offset - 0xbdda00 + 0xfdf000).
    // sTargetTypeCrown has no value string of its own in the pool; 'Talk' (VA 0x1062aa8) is the only one it can share: U_CrownText.
    {TEXT("sTargetTypeHorse"), TEXT("Ride"), TEXT("exe VA 0x1064a50")}, {TEXT("sTargetTypeCrown"), TEXT("Talk"), TEXT("exe VA 0x1062aa8, shared: inferred")},
    {TEXT("sTargetTypeVampire"), TEXT("Feed/Talk"), TEXT("exe VA 0x1064a1c")}, {TEXT("sTargetTypeEquip"), TEXT("Equip"), TEXT("exe VA 0x104837c")},
    {TEXT("sTargetTypeUnequip"), TEXT("Unequip"), TEXT("exe VA 0x102047c")}, {TEXT("sTargetTypeDrink"), TEXT("Drink"), TEXT("exe VA 0x10649d8")},
    {TEXT("sTargetTypeEat"), TEXT("Eat"), TEXT("exe VA 0x10649c0")}, {TEXT("sTargetTypeRecharge"), TEXT("Recharge"), TEXT("exe VA 0x104ce20")},
    {TEXT("sTargetTypeBrew"), TEXT("Brew"), TEXT("exe VA 0x1064994")}, {TEXT("sTargetTypeApply"), TEXT("Apply"), TEXT("exe VA 0x106497c")},
    {TEXT("sTargetTypeRepair"), TEXT("Repair"), TEXT("exe VA 0x104ce58")},
    {TEXT("sPick"), TEXT("Pick"), TEXT("exe VA 0x1060324")}, {TEXT("sCloseButton"), TEXT("Close"), TEXT("exe VA 0x101abac")},
};

double NvSetting(FNvRules& R, const TCHAR* Name, FString* Where = nullptr)
{
    double V = 0; bool bDefault = false;
    if (R.Gmst().TryGet(Name, V, &bDefault)) { if (Where) *Where = bDefault ? TEXT("rules default") : TEXT("plugin GMST"); return V; }
    for (const FNum& N : GNums) if (!FCString::Strcmp(N.Name, Name)) { if (Where) *Where = N.Src; return N.V; }
    if (Where) *Where = TEXT("MISSING");
    return 0;
}
float Lerp5(float OutA, float OutB, float InA, float InB, float V)   // the game's LinearInterpolate(outMin, outMax, inMin, inMax, v)
{
    return InA == InB ? OutA : OutA + (OutB - OutA) * (V - InA) / (InB - InA);
}
}   // namespace

// ---------------------------------------------------------------------------------------------------------------------
// Player numbers
// ---------------------------------------------------------------------------------------------------------------------
static FNvUnproven U_Gravity(TEXT("Player"), TEXT("jump flight time and fall speed"), TEXT("searched: mobileobject.cpp bhkCharacterController_Jump, [HAVOK] ini section; the game's Havok gravity value was not found; UE gravity (980 cm/s2) is used, so the jump height is exact but the time in the air may differ"));
static FNvUnproven U_AirMove(TEXT("Player"), TEXT("air control (fJumpMoveMult)"), TEXT("searched: all decompile files for the GMST fJumpMoveMult (originalRuntimeFloatSetting850): no reader of it found; UE's default air control is left alone"));
static FNvUnproven U_WalkMods(TEXT("Player"), TEXT("walk speed modifiers: armour weight, scoped aim"), TEXT("todo: 0x00647d10 GamePlayFormulas_GetActorWalkSpeed part: the crippled-leg rule, sneak and run are ported (NvPlayer.cpp); the worn body armour's penalty is ported 2026-11-21 (UNvGame::ArmorMovePenalty: fMoveHeavyArmorPenalty / fMoveMediumArmorPenalty). Left out: the scoped-aim mult (setting 831), an NPC's two-handed weapon penalty (fMove2HBigPenalty 0x011d09ac / fMove2HRPenalty 0x011d08bc: no drawn weapon state), fMoveNoWeaponMult 0x011d0c30, and for NPCs the crippled-leg and sneak terms"));
static FNvUnproven U_RunKey(TEXT("Player"), TEXT("run / walk key rule"), TEXT("searched: playercharacter.cpp, blk_00920000 (PlayerCharacter+0x651 = bAlwaysRunByDefault is stored, saved and loaded), no readable reader of it; Shift inverts bAlwaysRunByDefault (an input binding, not a game rule)"));
static FNvUnproven U_ThirdCam(TEXT("Player"), TEXT("third-person camera collision, smoothing and vertical base"), TEXT("searched: playercharacter.cpp UpdateCamera (0x00950290 area): distance, side and up offsets ported; PlayerCharacter_UpdateChaseCamera collision / smoothing and the (Camera1st - Camera3rd) height term are not read"));
static FNvUnproven U_Actor3(TEXT("Player"), TEXT("player scale"), TEXT("todo: 0x0060b240 TESNPCRaceUpdates::SetRace: the default height (GetDefaultHeight 0x006041d0, ported) is taken from the player's NPC_ record once; a race or sex picked in the Reflectron does not re-set it (SetRace keeps a default height in step; the sex change path was not found)"));

// @fnv 0x00647d10  GamePlayFormulas_GetActorWalkSpeed: walk = SpeedMult(AV 0x15) * 0.01 * fMoveBaseSpeed (x fMoveSneakMult when sneaking).
// @fnv 0x00647f00  GetActorRunSpeed: run = walk (with the same sneak flag) * fMoveRunMult.   @fnv 0x00930640 UpdateControllerScale: jump height = fJumpHeightMin * scale.
// @fnv 0x008a62b0  ApplyFallDamage: if fall distance > fJumpFallHeightMin: damage = fJumpFallHeightMult * (distance - min) ^ fJumpFallHeightExponent.
FNvPlayerNumbers NvPlayerNumbers(UNvGameReader& Reader, FNvRules& Rules)
{
    FNvPlayerNumbers N; FString W;
    auto Get = [&](const TCHAR* Name) { const double V = NvSetting(Rules, Name, &W); N.Notes.Add(FString::Printf(TEXT("%s = %g  (%s)"), Name, V, *W)); if (W == TEXT("MISSING")) N.Missing.Add(Name); return V; };
    const double Cm = NvUnitCm;
    const double Speed = 100.0 * 0.01;                                   // SpeedMult AV 0x15 at 100 (src: GetActorWalkSpeed: AV 0x15 * 0.01; no perks or effects tracked)
    N.WalkUnits = Speed * Get(TEXT("fMoveBaseSpeed"));
    N.RunUnits = N.WalkUnits * Get(TEXT("fMoveRunMult"));
    N.SneakUnits = N.WalkUnits * Get(TEXT("fMoveSneakMult"));
    N.WalkCm = N.WalkUnits * Cm; N.RunCm = N.RunUnits * Cm; N.SneakCm = N.SneakUnits * Cm;
    // size: the player's NPC_ record (0x7) and its race; scale = NPC height * race height (male)
    double Scale = 1.0; FNvRecord Rec; FString Err;
    if (Reader.ReadRecord(NvPlayerBase, Rec, Err))
    {
        NvForms::FActor A;
        if (NvForms::NvReadActor(Reader, Rec, A, Err))
        {
            Scale = A.Height > 0 ? A.Height : 1.0;
            FNvRecord RR; NvForms::FRace Race;
            // port: 0x006041d0 TESNPC::GetDefaultHeight full: the race's height for the NPC's sex (TESRace::GetHeight 0x00604210: [0] male, [1] female; TESActorBase::GetSex
            //   0x0048cee0 = ACBS flag bit 0, female), 0 with no race; used only when the NPC has no height (TESNPC::InitItem 0x00603370: m_fGlyphExtent == 0)
            const int32 Sex = (A.ConfigFlags & 1) ? 1 : 0;
            if (A.Height <= 0 && A.Race && Reader.ReadRecord(A.Race, RR, Err) && NvForms::NvReadRace(Reader, RR, Race, Err) && Race.Height[Sex] > 0) Scale = Race.Height[Sex];
            FVector Cn, Hf; float Rad = 0, Hgt = 0;   // src: bhkCharacterController_InitShapes 0x00c72410 (capsule from the skeleton BSBound), via NvActorBounds
            if (NvActorBounds(Reader, NvPlayerBase, Cn, Hf, Rad, Hgt)) { N.StandHeightUnits = Hgt; N.RadiusUnits = Rad; N.Notes.Add(FString::Printf(TEXT("player controller capsule from the skeleton BSBound: radius %.2f, height %.2f units; scale %g"), Rad, Hgt, Scale)); }
            else N.Notes.Add(TEXT("player skeleton has no BSBound: no body size"));
        }
        else N.Notes.Add(TEXT("player NPC_ unreadable: ") + Err);
    }
    else N.Notes.Add(TEXT("player NPC_ 0x7 not found: ") + Err);
    N.StandHeightUnits *= Scale; N.RadiusUnits *= Scale;
    // Eye height: src blk PlayerCharacter::GenerateNiNode 0x0094e1d0: cameraHeight (PlayerCharacter+0x698, read by PlayerCharacter_GetEyeHeight 0x0070c3b0)
    // = the world Z of the node "Camera1st" in the first-person skeleton (setting sFirstPersonSkeleton, default Characters\_1stPerson\Skeleton.NIF),
    // times the actor scale (interfacemanager.cpp 0x0070bc20: z += GetEyeHeight() * GetScale()). Before that model loads it is 118 (PlayerCharacter reset: f698 = 118.f).
    {
        double EyeUnits = 118.0; FString EyeSrc = TEXT("PlayerCharacter reset f698 = 118 (skeleton not read)");
        TArray<uint8> Bytes; FString E2;
        if (Reader.ReadAsset(TEXT("meshes/characters/_1stperson/skeleton.nif"), Bytes, E2))
        {
            FNif Nif; if (Nif.Parse(Bytes, E2))
                if (const FNifXf* Cam = Nif.NodeAt.Find(TEXT("Camera1st"))) { EyeUnits = Cam->T.Z; EyeSrc = TEXT("Camera1st node z in Characters\\_1stPerson\\Skeleton.NIF"); N.bEyeFromSkeleton = true; }
        }
        N.EyeHeightUnits = EyeUnits * Scale;
        N.Notes.Add(FString::Printf(TEXT("eye height = %g units x scale %g  (%s)"), EyeUnits, Scale, *EyeSrc));
    }
    N.StandHeightCm = N.StandHeightUnits * Cm; N.EyeHeightCm = N.EyeHeightUnits * Cm; N.RadiusCm = N.RadiusUnits * Cm; N.HalfHeightCm = N.StandHeightCm * 0.5;
    N.JumpHeightUnits = Get(TEXT("fJumpHeightMin")) * Scale; N.JumpHeightCm = N.JumpHeightUnits * Cm;
    N.JumpSpeedCm = FMath::Sqrt(2.0 * 980.0 * N.JumpHeightCm);          // v = sqrt(2 g h) with UE's default gravity (980 cm/s^2): UE side; U_Gravity
    N.FallMinUnits = Get(TEXT("fJumpFallHeightMin")); N.FallMult = Get(TEXT("fJumpFallHeightMult")); N.FallExponent = Get(TEXT("fJumpFallHeightExponent"));
    N.PickLengthUnits = Get(TEXT("iActivatePickLength"));
    N.AirMove = Get(TEXT("fJumpMoveMult"));
    FNvFonts& F = FNvFonts::Get();
    if (F.GameFolder().IsEmpty()) { FString Tmp; F.Load(Reader, Tmp); }
    // src: blk_00920000 PlayerCharacter reset: PlayerCharacter_SetFOV(fDefaultFOV:Display); default 75 (setting_eh_initializers g_01203150)
    N.FovDegrees = NvIniNumber(TEXT("Display"), TEXT("fDefaultFOV"), 75.0);
    // src: playercharacter.cpp 0x009445b0: look speed scale = min(1, camera FOV / fDefaultWorldFOV:Display); default 75 (g_0120315c)
    N.WorldFovDegrees = NvIniNumber(TEXT("Display"), TEXT("fDefaultWorldFOV"), 75.0);
    // src: playercharacter.cpp 0x009445b0: yaw += mouse counts * fMouseSensitivity:Controls (radians); default 0.002 (g_011e0a6c arg1 @0x104f7ac). bInvertYValues:Controls default 0 (g_011e0a5c)
    N.MouseRadPerCount = NvIniNumber(TEXT("Controls"), TEXT("fMouseSensitivity"), 0.002);
    N.bInvertY = NvIniNumber(TEXT("Controls"), TEXT("bInvertYValues"), 0.0) != 0.0;
    // src: PlayerCharacter_SetFirstPerson 0x00950110 sets the chase distance to fVanityModeWheelDeadMin (75); the chase camera sits
    // rotation * ((0, -distance, 0) + (fOverShoulderPosX, 0, fOverShoulderPosZ) * w), w = 1 - distance / fOverShoulderStartBlendDist (1 when that is 0): playercharacter.cpp 18800-18810
    N.ThirdBackUnits = Get(TEXT("fVanityModeWheelDeadMin"));
    const double Blend = Get(TEXT("fOverShoulderStartBlendDist")), Wt = Blend > 0.0 ? FMath::Max(0.0, 1.0 - N.ThirdBackUnits / Blend) : 1.0;
    N.ThirdRightUnits = Get(TEXT("fOverShoulderPosX")) * Wt; N.ThirdUpUnits = Get(TEXT("fOverShoulderPosZ")) * Wt;
    // src: renderer.cpp NiXAdapaterDesc_GetDeviceCaps: DAT_011c6fb0 = iPresentInterval:Display (default 1, g_011c7628); main.cpp:7676: iFPSClamp:General (default 0, g_011dee60) used when 0 < value < 200
    N.PresentInterval = int32(NvIniNumber(TEXT("Display"), TEXT("iPresentInterval"), 1.0));
    N.FpsClamp = int32(NvIniNumber(TEXT("General"), TEXT("iFPSClamp"), 0.0));
    N.Notes.Add(FString::Printf(TEXT("fDefaultFOV %g, fDefaultWorldFOV %g, fMouseSensitivity %g rad/count, bInvertYValues %d, iPresentInterval %d, iFPSClamp %d  (Fallout.ini / Fallout_default.ini, else the code default)"), N.FovDegrees, N.WorldFovDegrees, N.MouseRadPerCount, N.bInvertY ? 1 : 0, N.PresentInterval, N.FpsClamp));
    // src: bAlwaysRunByDefault:Controls default 0 (g_011e0b4c, global_object_initializers.cpp)
    N.bAlwaysRun = NvIniNumber(TEXT("Controls"), TEXT("bAlwaysRunByDefault"), 0.0) != 0.0;
    N.Notes.Add(FString::Printf(TEXT("bAlwaysRunByDefault = %d"), N.bAlwaysRun ? 1 : 0));
    return N;
}

double NvIniNumber(const TCHAR* Section, const TCHAR* Key, double Default)
{
    const FString V = FNvFonts::Get().IniValue(Section, Key);
    return V.IsEmpty() ? Default : FCString::Atod(*V);
}

// ---------------------------------------------------------------------------------------------------------------------
// FNvHud: setup
// ---------------------------------------------------------------------------------------------------------------------
class SNvHudWidget;
FNvHud::FNvHud() {}
FNvHud::~FNvHud() { UnbindGame(); }

float FNvHud::ScreenW() const { return Sys.Screen() ? Sys.Screen()->GetFloat(NvT::Width, 1280.f) : 1280.f; }
float FNvHud::ScreenH() const { return Sys.Screen() ? Sys.Screen()->GetFloat(NvT::Height, 960.f) : 960.f; }

FNvTile* FNvHud::Named(FNvTile* Parent, const TCHAR* Name)
{
    FNvTile* T = Parent ? Parent->FindChildByName(Name) : nullptr;
    if (!T) Missing.AddUnique(FString::Printf(TEXT("tile %s"), Name));
    return T;
}
FNvTile* FNvHud::Make(FNvTile* Parent, const TCHAR* Template)
{
    FNvTile* T = Parent ? Sys.InstantiateTemplate(Parent, Template, FString(), Stats) : nullptr;
    if (!T) Missing.AddUnique(FString::Printf(TEXT("template %s"), Template));
    return T;
}
void FNvHud::N(FNvTile* T, int32 Trait, float V) { if (T) Sys.SetFloat(*T->FindOrAdd(Trait), V, true, &Stats); }
void FNvHud::S(FNvTile* T, int32 Trait, const FString& V) { if (T) Sys.SetText(*T->FindOrAdd(Trait), V, true, &Stats); }

// @fnv 0x00774800  HUDMainMenu_SetBrightness: style -> trait 0xff5 (brightness)
void FNvHud::Brightness(FNvTile* T, int32 Style)
{
    switch (Style) { case 2: N(T, NvT::Brightness, 255); break; case 1: case 3: N(T, NvT::Brightness, 175); break; case 4: case 5: N(T, NvT::Brightness, 100); break; default: N(T, NvT::Brightness, 255); }
}

// @fnv 0x007748b0  UpdateMeterTile: the bar is a tiled image; its width is a whole number of ticks, x shifts for right-justified bars.
void FNvHud::Meter(FNvTile* T, float Pct, int32 Justify, int32 MinTicks, int32 Shift)
{
    if (!T) return;
    Pct = FMath::Clamp(Pct, 0.f, 1.f);
    const int32 Total = int32(T->GetFloat(TraitTotalWidth)), Img = FMath::Max(1, int32(T->GetFloat(TraitImageWidth)));
    int32 NewW = Justify == 2 ? int32((Total * Pct) / (Img * 2)) * (Img * 2) : int32((Total * Pct) / Img) * Img;
    if (NewW < Img * MinTicks) NewW = Img * MinTicks;
    int32 NewX = int32(T->GetFloat(TraitOriginalX));
    if (Justify == 1) NewX -= NewW; else if (Justify == 2) NewX -= NewW / 2;
    NewX += Shift;
    N(T, NvT::Width, float(NewW)); N(T, NvT::X, float(NewX));
}

void FNvHud::Animate(FNvTile* T, int32 Trait, float From, float To, float Seconds, float Delay)
{
    if (!T) return;
    for (int32 I = Tweens.Num() - 1; I >= 0; --I) if (Tweens[I].Tile == T && Tweens[I].Trait == Trait) Tweens.RemoveAtSwap(I);
    N(T, Trait, From);
    Tweens.Add({ T, Trait, From, To, FMath::Max(Seconds, 0.001f), -Delay });
}

FString NvExpandTextCodes(FNvHud& H, UNvGame* G, const FString& In);
static TWeakObjectPtr<UNvGame> GNvTextGame;   // the running game the text codes read (PCName, globals): set by the HUD's BindGame; menus with no game of their own use it
// port: 0x00a12fb0 Font::CheckForVariablesInText part + 0x00a16ea0 Font::CollectTo part: the font replaces the "&...;" codes of EVERY text it lays out or draws
//   (Interface_FindTextReplacementString 0x007070c0), so the player's name (&PCName;) and the other codes work in dialogue, messages, notes and every menu, not only
//   in HUD messages. Here: every tile string goes through this function before it is measured or painted. Left out: see NvExpandTextCodes.
FString FNvHud::ResolveText(const FString& Str)
{
    if (Str.Len() > 3 && Str.StartsWith(TEXT("&-")) && Str.EndsWith(TEXT(";")) && !Str.Mid(1).Contains(TEXT("&"))) return GameString(*Str.Mid(2, Str.Len() - 3));
    if (!Str.Contains(TEXT("&"))) return Str;
    return NvExpandTextCodes(*this, Game ? Game : GNvTextGame.Get(), Str);
}

FString FNvHud::GameString(const TCHAR* Name)
{
    if (!bStringsLoaded && Reader)
    {
        bStringsLoaded = true;
        for (int64 Id : Reader->ListRecords(TEXT("GMST")))
        {
            FNvRecord R; FString Err; NvForms::FGameSetting G;
            if (Reader->ReadRecord(Id, R, Err) && NvForms::NvReadGameSetting(*Reader, R, G, Err) && G.Kind == TEXT('s')) StringCache.Add(G.EditorId, G.Text);
        }
    }
    if (const FString* F = StringCache.Find(Name)) return *F;
    // src: original executable Setting ctors g_011d3b38 / g_011d38b8, string values VA 0x0105a0f0 / 0x01059d18 (global_object_initializers.cpp).
    if(!FCString::Strcmp(Name,TEXT("sEnterName"))) return TEXT("Enter character name.");
    if(!FCString::Strcmp(Name,TEXT("sOk"))) return TEXT("Ok");
    for (const FStr& D : GStrs) if (!FCString::Strcmp(D.Name, Name)) return D.V;
    MissingText.AddUnique(Name);
    return FString();
}

FLinearColor FNvHud::SystemColor(int32 Id) const
{
    return NvSystemColor(Id);
}
// port: 0x00718c90 SystemColorManager constructor full + 0x00718db0 SystemColorManager_Add full + 0x00718ee0 AddColor full + 0x007193b0 SystemColor GetColor full:
//   HUDMain (1) is the setting uHUDColor:Interface (g_011d8ad4) and Pipboy (4) uPipboyColor:Interface (g_011d8ae4), packed PackRgba 0x00718e90 (r << 24 | g << 16 | b << 8 | a);
//   a setting of 0 becomes 0xff,0xb6,0x42. HUDAlt 0xff,0x43,0x2a, Terminal 0x21,0xe7,0x79, MainMenu (5) and System (6) 0xff,0xb6,0x42 are fixed. 0 is no system colour (white).
//   (Was: the ini keys iSystemColor<name>Red / Green / Blue; the exe has no such text, so the game never reads them.)
FLinearColor NvSystemColor(int32 Id)
{
    static const uint8 Pal[7][3] = { {255,255,255}, {255,182,66}, {255,67,42}, {33,231,121}, {255,182,66}, {255,182,66}, {255,182,66} };
    if (Id < 1 || Id > 6) return FLinearColor::White;
    uint32 Packed = 0;
    if (Id == 1 || Id == 4) Packed = uint32(FCString::Strtoui64(*FNvFonts::Get().IniValue(TEXT("Interface"), Id == 1 ? TEXT("uHUDColor") : TEXT("uPipboyColor")), nullptr, 10));
    if (!Packed) Packed = uint32(Pal[Id][0]) << 24 | uint32(Pal[Id][1]) << 16 | uint32(Pal[Id][2]) << 8 | 0xff;
    return FLinearColor(((Packed >> 24) & 0xff) / 255.f, ((Packed >> 16) & 0xff) / 255.f, ((Packed >> 8) & 0xff) / 255.f, 1.f);   // UnpackBytes, * 1/255 (DAT_0102f0e4)
}

// TileText::CalculateNode (0x00a21af0): after the text is laid out the tile's width / height traits are the text's size.
void FNvHud::RefreshText(FNvTile* T)
{
    if (!T || T->Type != NvT::Text || bRefreshing) return;
    FString Str = ResolveText(T->GetString(NvT::String)); if (Str.IsEmpty()) Str = TEXT(" ");
    const int32 Font = FMath::Clamp(int32(T->GetFloat(NvT::Font, 1.f)), 1, 8);
    const FNvTextLayout L = FNvFonts::Get().Layout(Str, Font, T->GetFloat(NvT::WrapWidth, 0.f));
    const float Z = T->GetFloat(NvT::Zoom, 100.f) > 0.f ? T->GetFloat(NvT::Zoom, 100.f) / 100.f : 1.f;
    bRefreshing = true;
    N(T, NvT::Width, L.Width * Z); N(T, NvT::Height, L.Height * Z);
    bRefreshing = false;
}
void FNvHud::RefreshAllText(FNvTile* T) { if (!T) return; RefreshText(T); for (FNvTile* C : T->Children) RefreshAllText(C); }

bool FNvHud::Load(UNvGameReader& InReader, float PixelW, float PixelH, FString& Error, const FString& XmlPath)
{
    Reader = &InReader; Missing.Reset(); MissingText.Reset(); Slots.Init(nullptr, 88); PixW = PixelW; PixH = PixelH;
    Rules = MakeUnique<FNvRules>(InReader);
    FString FontReport;
    if (!FNvFonts::Get().IsLoaded()) FNvFonts::Get().Load(InReader, FontReport);
    Sys.SetScreenSize(PixelW, PixelH);
    Sys.OnTraitChanged = [this](FNvTile& T, int32 Trait)
    {
        if (T.Type == NvT::Text && (Trait == NvT::String || Trait == NvT::Font || Trait == NvT::WrapWidth || Trait == NvT::Zoom)) RefreshText(&T);
    };
    { FString E; Sys.LoadFile(InReader, TEXT("menus/globals.xml"), Stats, E); if (!E.IsEmpty()) { Error = TEXT("menus/globals.xml: ") + E; return false; } }
    // src: InterfaceManager initialization writes g_011d3174 *255 to globals _background_fill_alpha; ini fMenuBackgroundOpacity:Interface, exe default 0.8 at 0x01030ff0.
    Sys.SetNumber(Sys.Globals(),TEXT("_background_fill_alpha"),NvIniNumber(TEXT("Interface"),TEXT("fMenuBackgroundOpacity"),0.8)*255.f);
    FString E; TArray<FNvTile*> Roots = Sys.LoadFile(InReader, XmlPath.IsEmpty()?TEXT("menus/main/hud_main_menu.xml"):XmlPath, Stats, E);
    if (!E.IsEmpty() || Roots.Num() == 0) { Error = E.IsEmpty() ? TEXT("hud_main_menu.xml gave no tiles") : E; return false; }
    Menu = Roots[0];
    if(!XmlPath.IsEmpty()) { RefreshAllText(Menu); return true; }
    BuildTiles(Error);
    if (!Error.IsEmpty()) { Menu = nullptr; return false; }
    { TArray<uint8> Dds; FString E2; if (InReader.ReadAsset(TEXT("textures/interface/hud/glow_hud_comp_direction_strip.dds"), Dds, E2) && Dds.Num() >= 20) { uint32 Wd; FMemory::Memcpy(&Wd, Dds.GetData() + 16, 4); StripW = float(Wd); } }   // DDS header: width at byte 16 (1024 in the shipped file)
    RefreshAllText(Menu);
    return true;
}

// @fnv 0x0076bfe0  HUDMainMenu_Create. Slot numbers are m_pTiles[n]. Not built: hotkey selector (40, 41), explosive indicators (73),
// crippled limb / DDT icons (74-76, 82-83: hidden unless the matching game state exists), VATS-only tiles.
void FNvHud::BuildTiles(FString& Error)
{
    TraitOriginalX = NvMenuTable::AddUserTrait(TEXT("_OriginalX")); TraitTotalWidth = NvMenuTable::AddUserTrait(TEXT("_TotalWidth")); TraitImageWidth = NvMenuTable::AddUserTrait(TEXT("_ImageWidth"));
    TraitHeading = NvMenuTable::AddUserTrait(TEXT("_Heading")); TraitDistance = NvMenuTable::AddUserTrait(TEXT("_Distance"));
    TraitXMin = NvMenuTable::AddUserTrait(TEXT("_x_min")); TraitXMax = NvMenuTable::AddUserTrait(TEXT("_x_max"));
    FNvFonts& F = FNvFonts::Get();
    Opacity = float(NvIniNumber(TEXT("Interface"), TEXT("fHudOpacity"), 1.0));   // src: [Interface] fHudOpacity, code default 1.0 (g_011d9774)
    const float SW = ScreenW(), SH = ScreenH();
    const bool bWide = PixH / PixW != 0.75;                  // src: renderer.cpp:1921 Renderer_GetWidescreen: height / width != 0.75 (pixels, exact compare)
    // src: ini [Interface] iSafeZoneX / Y / XWide / YWide, code default 15 for all four (global_object_initializers.cpp g_011d8bd8, g_011d8bf0, g_011d8bfc, g_011d8bc0)
    auto Safe = [&](const TCHAR* Axis) { return float(NvIniNumber(TEXT("Interface"), *FString::Printf(TEXT("iSafeZone%s%s"), Axis, bWide ? TEXT("Wide") : TEXT("")), 15.0)); };
    const float SX = Safe(TEXT("X")), SY = Safe(TEXT("Y"));
    auto G = [&](int32 Slot, int32 Trait) { return Slots[Slot] ? Slots[Slot]->GetFloat(Trait) : 0.f; };
    auto& Sl = Slots;
    const int32 X = NvT::X, Y = NvT::Y, W = NvT::Width, H = NvT::Height, Vis = NvT::Visible, Loc = NvT::Locus, Fnt = NvT::Font, Wrap = NvT::WrapWidth, Al = NvT::Alpha;
    // --- ActionPoints (59) ---
    Sl[59] = Named(Menu, TEXT("ActionPoints"));
    N(Sl[59], X, (SW - SX * 2) - G(59, W) + 30.f); N(Sl[59], Y, (SH - SY * 2) - G(59, H)); N(Sl[59], Loc, 1);
    Sl[43] = Make(Sl[59], TEXT("template_right_bracket")); Brightness(Sl[43], 2); N(Sl[43], X, -37);
    Sl[7] = Make(Sl[59], TEXT("template_meter")); N(Sl[7], TraitOriginalX, 326); N(Sl[7], Y, 41); Brightness(Sl[7], 3);
    Sl[8] = Make(Sl[59], TEXT("template_justify_right_text")); N(Sl[8], X, 315); N(Sl[8], Y, 8); Brightness(Sl[8], 0);
    Sl[12] = Make(Sl[59], TEXT("template_justify_right_text")); N(Sl[12], X, 315); N(Sl[12], Y, 80); N(Sl[12], Fnt, 7); Brightness(Sl[12], 0);
    Sl[9] = Make(Sl[59], TEXT("template_justify_right_text")); N(Sl[9], X, 80); N(Sl[9], Y, G(12, Y)); N(Sl[9], Fnt, 7); S(Sl[9], NvT::String, GameString(TEXT("sInventoryCondition"))); Brightness(Sl[9], 0);
    Sl[10] = Make(Sl[59], TEXT("template_meter")); N(Sl[10], TraitOriginalX, 90); N(Sl[10], Y, G(12, Y) + 3); S(Sl[10], NvT::FileName, TEXT("Interface\\VATS\\vats_bar.dds"));
    N(Sl[10], TraitTotalWidth, 60); N(Sl[10], TraitImageWidth, 1); N(Sl[10], NvT::Zoom, 200); Brightness(Sl[10], 3);
    Sl[11] = Make(Sl[59], TEXT("template_meter_background")); N(Sl[11], Y, G(12, Y) + 3); Brightness(Sl[11], 4);
    Sl[86] = Named(Menu, TEXT("CNDArrows"));
    N(Sl[86], X, G(59, X) + G(9, X) + G(10, X) + G(11, W) * 0.75f + 8.f); N(Sl[86], Y, G(59, Y) + G(10, Y)); N(Sl[86], H, G(11, H)); N(Sl[86], Vis, 0);
    // --- HitPoints (60) and the compass ---
    Sl[60] = Named(Menu, TEXT("HitPoints"));
    N(Sl[60], X, SX * 2 + 10); N(Sl[60], Y, (SH - SY * 2) - G(60, H)); N(Sl[60], Loc, 1);
    Sl[42] = Make(Sl[60], TEXT("template_left_bracket")); Brightness(Sl[42], 2);
    Sl[1] = Make(Sl[60], TEXT("template_meter")); N(Sl[1], TraitOriginalX, 20); N(Sl[1], Y, 41); Brightness(Sl[1], 3);
    Sl[2] = Make(Sl[60], TEXT("template_justify_right_text")); N(Sl[2], X, 53); N(Sl[2], Y, 8); Brightness(Sl[2], 0);
    Sl[6] = Make(Sl[60], TEXT("template_compass_window"));
    Sl[3] = Make(Sl[6], TEXT("template_compass_icon_group")); N(Sl[3], Y, 30); N(Sl[3], NvT::Depth, 4);
    Sl[4] = Make(Sl[6], TEXT("template_compass_icon_group")); N(Sl[4], Y, 30); N(Sl[4], NvT::Depth, 3);
    Sl[5] = Make(Sl[6], TEXT("template_compass_icon_group")); N(Sl[5], Y, 10); N(Sl[5], NvT::Depth, 2);
    const int32 NpcTicks = int32(NvSetting(*Rules, TEXT("iHUDMaxCompassNPCTicks")));
    for (int32 I = 0; I < NpcTicks; ++I) CompassNpc.Add(Make(Sl[5], TEXT("compass_npc_icon")));
    for (int32 I = 0; I < 10; ++I) CompassQuest.Add(Make(Sl[4], TEXT("template_compass_icon_quest")));
    Make(Sl[4], TEXT("template_compass_icon_player"));                       // the placed-marker icon, last child of group 4
    for (int32 I = 0; I < 10; ++I) CompassMarker.Add(Make(Sl[3], TEXT("template_compass_icon_marker")));
    // --- radiation (61) ---
    Sl[61] = Named(Menu, TEXT("RadiationMeter"));
    N(Sl[61], X, (SW - SX * 2) - G(61, W) - 20.f); N(Sl[61], Y, SY * 2);
    Sl[17] = Named(Sl[61], TEXT("radiation_bracket")); Sl[18] = Named(Sl[61], TEXT("radiation_pointer")); Sl[20] = Named(Sl[61], TEXT("radiation_text")); Sl[19] = Named(Sl[61], TEXT("radiation_text_value"));
    S(Sl[19], NvT::String, TEXT("+0")); S(Sl[20], NvT::String, GameString(TEXT("sRadsPerSecond")));
    // --- enemy health (62) ---
    Sl[62] = Named(Menu, TEXT("EnemyHealth"));
    N(Sl[62], X, SW / 2 - G(62, W) / 2); N(Sl[62], Y, G(60, Y) + 40.f); N(Sl[62], Loc, 1); N(Sl[62], NvT::SystemColor, 2);
    Sl[21] = Make(Sl[62], TEXT("template_enemy_health_bracket")); Brightness(Sl[21], 1); N(Sl[21], Vis, 1);
    Sl[22] = Make(Sl[62], TEXT("template_meter")); N(Sl[22], TraitOriginalX, 171); N(Sl[22], TraitTotalWidth, 240); N(Sl[22], Y, 3); Brightness(Sl[22], 3); N(Sl[22], Vis, 1);
    Sl[23] = Make(Sl[62], TEXT("template_justify_center_text")); N(Sl[23], X, 170); N(Sl[23], Y, 35); N(Sl[23], Wrap, 350); Brightness(Sl[23], 0);
    // --- quest reminder (63): 64 title tiles in QuestAdded, 32 checkboxes + 32 lines in QuestStages ---
    Sl[63] = Named(Menu, TEXT("QuestReminder")); N(Sl[63], X, SX * 2 + 15); N(Sl[63], Y, SY * 2 + 170);
    Sl[13] = Named(Sl[63], TEXT("QuestStages")); Sl[14] = Named(Sl[63], TEXT("QuestAdded"));
    for (int32 I = 0; I < 64; ++I) QuestAdded.Add(Make(Sl[14], TEXT("template_justify_left_text")));
    for (int32 I = 0; I < 32; ++I) QuestChecks.Add(Make(Sl[13], TEXT("template_filled_checkbox")));
    for (int32 I = 0; I < 32; ++I) QuestLines.Add(Make(Sl[13], TEXT("template_justify_left_text")));
    // --- region / location text (64) ---
    Sl[64] = Named(Menu, TEXT("Region_Location")); N(Sl[64], X, SX * 2 + 15); N(Sl[64], Y, G(60, Y) - 75.f);
    Sl[15] = Make(Sl[64], TEXT("template_justify_left_text")); Brightness(Sl[15], 0); N(Sl[15], Vis, 1);
    const FNvTextLayout TestH = FNvFonts::Get().Layout(TEXT("Test Height"), int32(G(15, Fnt) > 0 ? G(15, Fnt) : 7), G(15, Wrap));
    N(Sl[15], Y, TestH.Height);
    Sl[16] = Make(Sl[64], TEXT("template_justify_left_text")); Brightness(Sl[16], 0); N(Sl[16], Vis, 1); N(Sl[16], Y, TestH.Height);
    // --- crosshair (65, 51) ---
    Sl[65] = Named(Menu, TEXT("ReticleCenter"));
    N(Sl[65], X, SW / 2 - G(65, W) / 2 - 3.f); N(Sl[65], Y, SH / 2 - G(65, H) / 2 - 3.f); N(Sl[65], Loc, 1); N(Sl[65], Vis, 1);
    Sl[51] = Make(Sl[65], TEXT("template_reticle_center")); N(Sl[51], NvT::SystemColor, 1); N(Sl[51], Vis, 1);
    // --- sneak meter (66) ---
    Sl[66] = Named(Menu, TEXT("SneakMeter")); N(Sl[66], X, SW / 2); N(Sl[66], Y, SY * 2); N(Sl[66], Loc, 1); N(Sl[66], Vis, 0);
    Sl[24] = Named(Sl[66], TEXT("sneak_nif")); N(Sl[24], Al, 0);
    // --- corner messages (67, 25, 26, 27) ---
    Sl[67] = Named(Menu, TEXT("Messages")); N(Sl[67], X, -5 + SX * 2); N(Sl[67], Y, SY * 2 + 25); N(Sl[67], Loc, 1);
    Sl[25] = Make(Sl[67], TEXT("template_message_icon")); Brightness(Sl[25], 6);
    Sl[26] = Make(Sl[67], TEXT("template_justify_left_text")); Brightness(Sl[26], 0);
    N(Sl[26], X, 130); N(Sl[26], Y, 5); N(Sl[26], Wrap, 320); N(Sl[26], NvT::Depth, 2); N(Sl[26], Al, 0); N(Sl[26], Vis, 1);
    Sl[27] = Make(Sl[67], TEXT("template_message_bracket")); Brightness(Sl[27], 1);
    // --- info / activation prompt (68) ---
    Sl[68] = Named(Menu, TEXT("Info"));
    N(Sl[68], X, SW / 2 - G(68, W) / 2); N(Sl[68], Y, (SH - SY * 2) - G(68, H) - 30.f); N(Sl[68], Loc, 1);
    Sl[29] = Named(Sl[68], TEXT("justify_center_hotrect")); Sl[30] = Named(Sl[29], TEXT("PCShortcutLabel")); Sl[31] = Named(Sl[29], TEXT("xbox_button"));
    Brightness(Sl[29], 0); N(Sl[29], NvMenuTable::AddUserTrait(TEXT("_x")), G(68, W) / 2);
    Sl[32] = Make(Sl[68], TEXT("template_justify_center_text")); Brightness(Sl[32], 0);
    N(Sl[32], X, G(68, W) / 2); N(Sl[32], Wrap, G(68, W)); N(Sl[32], Y, 0);
    Sl[33] = Make(Sl[68], TEXT("template_justify_center_text")); Brightness(Sl[33], 0); N(Sl[33], X, G(68, W) / 2); N(Sl[33], Wrap, G(68, W)); N(Sl[33], Y, 65); N(Sl[33], Al, 0); S(Sl[33], NvT::String, GameString(TEXT("sLocked"))); N(Sl[33], Vis, 0);
    Sl[34] = Make(Sl[68], TEXT("template_justify_center_text")); Brightness(Sl[34], 0); N(Sl[34], X, G(68, W) / 2); N(Sl[34], Wrap, G(68, W)); N(Sl[34], Y, 65); N(Sl[34], Al, 0); S(Sl[34], NvT::String, GameString(TEXT("sEmpty"))); N(Sl[34], Vis, 0);
    const float HudAlpha = Opacity * 255.f;
    Sl[35] = Make(Sl[68], TEXT("template_justify_right_text")); Brightness(Sl[35], 0); N(Sl[35], X, G(68, W) / 2 - 25.f); N(Sl[35], Y, 60); N(Sl[35], Al, HudAlpha);
    Sl[36] = Make(Sl[68], TEXT("template_justify_left_text")); Brightness(Sl[36], 0); N(Sl[36], X, 10); N(Sl[36], Y, 60);
    Sl[37] = Make(Sl[68], TEXT("template_justify_right_text")); Brightness(Sl[37], 0); N(Sl[37], X, G(68, W) - 30.f); N(Sl[37], Y, 60); N(Sl[37], Al, HudAlpha);
    Sl[38] = Make(Sl[68], TEXT("template_justify_left_text")); Brightness(Sl[38], 0); N(Sl[38], X, G(68, W) / 2 + 5.f); N(Sl[38], Y, 60);
    Sl[39] = Make(Sl[68], TEXT("template_info_seperator")); Brightness(Sl[39], 2);
    // --- subtitles (69, 28) ---
    Sl[69] = Named(Menu, TEXT("Subtitles")); N(Sl[69], X, SW / 2 - G(69, W) / 2); N(Sl[69], Y, G(68, Y) - G(69, H) - 50.f); N(Sl[69], Loc, 1);
    Sl[28] = Make(Sl[69], TEXT("template_justify_center_text")); Brightness(Sl[28], 0); N(Sl[28], X, G(69, W) / 2); N(Sl[28], Wrap, G(69, W));
    // --- XP meter (71, 44..50) ---
    Sl[71] = Named(Menu, TEXT("XPMeter")); N(Sl[71], X, SW - SX * 2 - 390.f); N(Sl[71], Y, SH - SY * 2 - 280.f);
    Sl[45] = Named(Sl[71], TEXT("XPAmount")); Sl[46] = Named(Sl[71], TEXT("XPLabel")); Sl[47] = Named(Sl[71], TEXT("XPPointer")); Sl[44] = Named(Sl[71], TEXT("XPBracket"));
    Sl[48] = Named(Sl[71], TEXT("XPLastLevel")); Sl[49] = Named(Sl[71], TEXT("XPNextLevel")); Sl[50] = Named(Sl[71], TEXT("XPLevelUp"));
    // --- breath (72), ammo type label (77), hardcore (78) ---
    Sl[72] = Named(Menu, TEXT("BreathMeter")); N(Sl[72], X, SW / 2); N(Sl[72], Y, G(66, Y) + 80.f);
    Sl[77] = Named(Menu, TEXT("AmmoTypeLabel")); N(Sl[77], X, G(59, X) + G(12, X) - 165.f); N(Sl[77], Y, G(59, Y) + G(12, Y)); Brightness(Sl[77], 0); N(Sl[77], Vis, 0);
    Sl[78] = Named(Menu, TEXT("HardcoreMode")); N(Sl[78], X, G(60, X) + 150.f); N(Sl[78], Y, G(60, Y)); Brightness(Sl[78], 0); N(Sl[78], Vis, 0); N(Sl[78], Loc, 1);
    // --- final strings and opacity ---
    S(Sl[12], NvT::String, GameString(TEXT("sInventoryAmmo"))); S(Sl[8], NvT::String, GameString(TEXT("sActionPointsShort"))); S(Sl[2], NvT::String, GameString(TEXT("sHitPointsShort")));
    ResetOpacity();
    // the compass window starts hidden-icon style: every compass icon is hidden until the update shows it
    for (FNvTile* C : Sl[3]->Children) N(C, Vis, 0);
    for (FNvTile* C : Sl[4]->Children) N(C, Vis, 0);
    for (FNvTile* C : Sl[5]->Children) N(C, Vis, 0);
    for (FNvTile* T : { Sl[12], Sl[9], Sl[10], Sl[11] }) N(T, Vis, 0);             // ammo block until a weapon is held
    for (FNvTile* T : { Sl[29], Sl[32], Sl[44], Sl[45], Sl[46], Sl[47], Sl[48], Sl[49], Sl[50], Sl[35], Sl[36], Sl[37], Sl[38], Sl[39] }) N(T, Vis, 0);
    N(Sl[25], Vis, 0); N(Sl[27], Vis, 0); N(Sl[26], Vis, 0);
    N(Menu, NvT::Visible, 1);
    // every name above must exist; the user traits the meters read must be on the meter tiles
    for (FNvTile* M : { Sl[1], Sl[7], Sl[10], Sl[22] }) if (M && (!M->Find(TraitTotalWidth) || !M->Find(TraitImageWidth))) Missing.AddUnique(TEXT("trait _TotalWidth/_ImageWidth on a meter tile"));
    if (!Sl[1] || !Sl[7] || !Sl[6] || !Sl[26] || !Sl[29] || !Sl[32]) Error = TEXT("the HUD tiles the code needs were not found in hud_main_menu.xml / HUDTemplates.xml");
}

// ---------------------------------------------------------------------------------------------------------------------
// FNvHud: the update functions (same arithmetic as the game's)
// ---------------------------------------------------------------------------------------------------------------------
// @fnv 0x00771540  UpdateActorValueMeter case 16: fraction = max(0, current health) / permanent health, clamped to 1
void FNvHud::SetHealth(float Fraction, bool bNoHealthTick) { LastHp = Fraction; Meter(Slots[1], Fraction, 0, bNoHealthTick ? 1 : 0, 0); }
// case 12: action points, right-justified bar
void FNvHud::SetActionPoints(float Fraction) { LastAp = Fraction; Meter(Slots[7], FMath::Min(Fraction, 1.f), 1, 0, 0); }

void FNvHud::SetSneak(bool b) { bSneak = b; N(Slots[66], NvT::Visible, b ? 1.f : 0.f); }
void FNvHud::SetCrosshair(bool b) { N(Slots[65], NvT::Visible, b ? 1.f : 0.f); }
// port: 0x0077e430 HUDMainMenu_ResetHUDOpacity part: alpha = fHudOpacity * 255 on slots 1..58 except these (the start menu's HUD Opacity row calls it when the menu closes, ~StartMenu 0x007cb5b0)
void FNvHud::ResetOpacity()
{
    Opacity = float(NvIniNumber(TEXT("Interface"), TEXT("fHudOpacity"), 1.0));   // src: [Interface] fHudOpacity, code default 1.0 (g_011d9774)
    static const int32 Skip[] = { 15,16,17,18,19,20,24,25,26,27,44,50,52,53,54,55,56,57,58 };
    for (int32 I = 1; I < 59; ++I) if (!TArrayView<const int32>(Skip).Contains(I)) N(Slot(I), NvT::Alpha, Opacity * 255.f);
}

static FNvUnproven U_Blink(TEXT("HUD"), TEXT("compass marker / quest blink (BlinkTile 0x00778c20) and the NPC tick icons"), TEXT("searched: hudmainmenu.cpp 0x00778c20 (the code is there; its nine settings are iHUDCompassIconBlinkMaxDist / MinDist / ThresholdDist / FastestBlinkTime / ThresholdBlinkTime / SlowestBlinkTime / ShortestPause / ThresholdPause / LongestPause (build/units.json g_011d1d54.._arg0, read 2026-11-15), but their int defaults are immediates in the exe code and FalloutNV.esm has no such GMST, so the values are not known; the blink clock DAT_011f6394 is not wired) and 0x00779070: markers inside 10000 units and quest icons draw at a steady alpha instead of blinking; the player-placed marker icon and the actor ticks are not placed"));
static FNvUnproven U_EnemyTarget(TEXT("HUD"), TEXT("enemy health bar target"), TEXT("todo: 0x00773190 HUDMainMenu_SetEnemyActor: no target actor is fed, so DoIdle 0x00770430 always takes the no-target branch and the enemy health bar stays hidden"));
static FNvUnproven U_StripScroll(TEXT("HUD"), TEXT("compass strip scroll"), TEXT("searched: hudmainmenu.cpp 0x00779070 passes (heading ratio - 0.15) to apMovie->GetArrow()->SetRotation(..); the body of SetRotation is not in the decompile; it is used as the fraction of the strip texture to scroll by"));

// @fnv 0x00779070  HUDMainMenu_UpdateCompass, @fnv 0x00778b80 ComputeObjectAngleDelta. Heading is the player's Z rotation in radians.
void FNvHud::SetHeading(float RadiansZ, const FVector& PlayerPos, const TArray<FNvCompassMark>& Marks)
{
    FNvTile* Win = Slots[6]; if (!Win) return;
    const float Second = float(int32(Win->GetFloat(NvT::Width) / 2.f) - 35), Third = 70.f;       // src: hudmainmenu_ctx_variant.cpp 698-700: m_iHudValueSecondAfterUpdateList = int(width / 2) - 35, Third = 70
    const float Alpha = Opacity * 255.f, FadeStart = Second * 0.8f * 2.f, Wide = Second * 2.f;   // src: 0x00779070: fFadeStart = Second * 0.8 * 2, glyph width = Second * 2
    constexpr float RadToDeg = 57.2957763671875f;                                                 // src: DAT_0102f248 (exe double 57.2957763671875)
    // the strip: src 0x00779070: ratio = angle in degrees (kept within one turn) / 360; the scroll is ratio - 0.15, +1 when negative
    const float Deg = RadiansZ * RadToDeg;                                                        // the process angle offset (GetAngleOffset) is not tracked: 0
    float Path = (Deg - float(int32(FMath::Abs(Deg) / 360.f)) * 360.f) / 360.f - 0.15f;
    if (Path < 0.f) Path += 1.f;
    N(Win, NvT::CropX, Path * FMath::Max(1.f, StripW));
    auto Delta = [&](const FVector& P)   // src: 0x00778b80: atan(x / y) of the offset, minus the player's heading, wrapped, x DAT_0102f248 (to degrees) x DAT_010734f8 (= 1.45, exe double)
    {
        const FVector D = P - PlayerPos; const float Target = FMath::Atan2(float(D.X), float(D.Y));
        float A = Target - RadiansZ; A = FMath::Fmod(A + PI, 2.f * PI); if (A < 0) A += 2.f * PI; A -= PI;   // -pi..pi: only |A| < 48 degrees is ever shown, where this equals the game's wrap
        return A * RadToDeg * 1.45f;
    };
    auto Place = [&](TArray<FNvTile*>& Tiles, int32& Used, const FNvCompassMark& M, const TCHAR* Icon, bool bQuest)
    {
        if (!Tiles.IsValidIndex(Used)) return;
        FNvTile* T = Tiles[Used++];
        S(T, NvT::FileName, Icon);
        float A = Delta(M.Pos);
        if (bQuest) A = FMath::Clamp(A, -Third, Third);                                          // src: 0x00779070 quest targets: angle clamped to +-Third
        if (FMath::Abs(A) >= Third) { N(T, NvT::Visible, 0); return; }
        float X = Lerp5(0.f, Wide, -Third, Third, A);
        if (bQuest && FadeStart + 70.f < X) X = FadeStart + 70.f;                                // src: 0x00779070: if (fFadeStart + 70 < fX) fX = fFadeStart + 70
        N(T, TraitHeading, X); N(T, TraitDistance, float((M.Pos - PlayerPos).Size())); N(T, NvT::Visible, 1);
        N(T, NvT::Alpha, (!bQuest && X > FadeStart) ? Lerp5(1.f, 0.f, FadeStart, Wide, X) * Alpha : Alpha);   // src: 0x00779070 (the blink for the rest: U_Blink)
    };
    int32 UsedMark = 0, UsedQuest = 0, UsedNpc = 0;
    for (const FNvCompassMark& M : Marks)
    {
        if (M.Kind == ENvCompassKind::Marker) Place(CompassMarker, UsedMark, M, M.bDiscovered ? TEXT("Interface\\HUD\\glow_hud_compass_landmark_discovered.dds") : TEXT("Interface\\HUD\\glow_hud_compass_landmark.dds"), false);
        else if (M.Kind == ENvCompassKind::Quest) Place(CompassQuest, UsedQuest, M, TEXT("Interface\\HUD\\glow_hud_compass_objective_marker.dds"), true);
        else Place(CompassNpc, UsedNpc, M, TEXT("Interface\\HUD\\glow_hud_tick_mark.dds"), false);
    }
    for (int32 I = UsedMark; I < CompassMarker.Num(); ++I) N(CompassMarker[I], NvT::Visible, 0);
    for (int32 I = UsedQuest; I < CompassQuest.Num(); ++I) N(CompassQuest[I], NvT::Visible, 0);
    for (int32 I = UsedNpc; I < CompassNpc.Num(); ++I) N(CompassNpc[I], NvT::Visible, 0);
}

static FNvUnproven U_Ammo(TEXT("HUD"), TEXT("ammo block: rounds loaded in the weapon and weapon condition (tiles 9, 10, 11, 86)"), TEXT("searched: UNvGame / FNvRefState (NvGame.h): no loaded-clip count and no item condition are kept; tile 12 shows only the ammo carried, the CND tiles are hidden, nothing is shown that the state does not hold"));

// @fnv 0x007721c0  AmmoHUD::UpdateAmmoHUD: tile 12 = "clip/total", 9 = condition label, 10 = condition meter (zoom 200, 60 ticks), 77 = ammo type.
// InClip < 0 = the loaded count is not known: tile 12 shows the total alone. Cond < 0 = no condition known: tiles 9, 10, 11, 86 stay hidden.
void FNvHud::SetAmmo(int32 InClip, int32 Total, const FString& AmmoName, float Cond, bool bShow)
{
    N(Slots[12], NvT::Visible, bShow ? 1.f : 0.f);
    for (FNvTile* T : { Slots[9], Slots[10], Slots[11], Slots[86] }) N(T, NvT::Visible, bShow && Cond >= 0.f ? 1.f : 0.f);
    N(Slots[77], NvT::Visible, bShow && !AmmoName.IsEmpty() ? 1.f : 0.f);
    if (!bShow) return;
    S(Slots[12], NvT::String, InClip >= 0 ? FString::Printf(TEXT("%d/%d"), InClip, Total) : FString::FromInt(Total));
    S(Slots[77], NvT::String, AmmoName);
    if (Cond >= 0.f) Meter(Slots[10], Cond, 0, 0, 0);
}

// @fnv 0x00775a00  UpdateActivatePrompt: tile 29 (hotrect) shows the action word and the key, tile 32 the name of the target.
void FNvHud::ShowPrompt(const FNvPrompt& P)
{
    if (!P.bShow) { HidePrompt(); return; }
    S(Slots[29], NvT::String, P.Action);
    S(Slots[29], NvMenuTable::AddUserTrait(TEXT("_PCButtonText")), TEXT("E)"));   // the key label: the game prints the bound key + ")" (xsButtons, 0x00775a00); here the project's own binding, E
    S(Slots[32], NvT::String, P.Name);
    const float Col = P.bAlt ? 2.f : 1.f;                                          // src: 0x00775a00 sets trait 0xff4 (systemcolor) on tiles 29..39 to 2 or 1
    for (int32 I = 29; I <= 39; ++I) if (Slots[I]) N(Slots[I], NvT::SystemColor, Col);
    N(Slots[29], NvMenuTable::AddUserTrait(TEXT("_line_alpha")), Opacity * 255.f);
    N(Slots[29], NvT::Visible, 1); N(Slots[32], NvT::Visible, P.Name.IsEmpty() ? 0.f : 1.f);
    N(Slots[29], NvT::Alpha, Opacity * 255.f); N(Slots[32], NvT::Alpha, Opacity * 255.f);
    N(Slots[51], NvT::Brightness, 255);
}
void FNvHud::HidePrompt() { N(Slots[29], NvT::Visible, 0); N(Slots[32], NvT::Visible, 0); }

static FNvUnproven U_PromptOwner(TEXT("HUD"), TEXT("prompt: owner suffix on the name, weight / value tiles, item count, activation lock text"), TEXT("searched: hudmainmenu.cpp UpdateActivatePrompt 0x00775a00 (the code is there; the owner format string s_lit3 and the ownership / key / crime state it reads are not in UNvGame); tiles 33, 34, 35-38 stay hidden"));
static FNvUnproven U_PromptStates(TEXT("HUD"), TEXT("prompt: sleeping actor, essential-down actor, pickpocket (sneaking) word, restrained actor"), TEXT("searched: tesobjectrefr.cpp GetTargetType 0x00579280 (found: returns 11 for a sleeping actor, 10 for an essential one, 1 when the player sneaks); UNvGame keeps no sleeping or life-state-6 flag, so only dead (2), sneaking (1) and the plain talk word (7) are produced"));
static FNvUnproven U_CrownText(TEXT("HUD"), TEXT("default text of sTargetTypeCrown (target type 10, essential actors)"), TEXT("searched: exe string pool 0x1064954-0x1064af0 and global initializers: the setting has no value string of its own; 'Talk' (VA 0x1062aa8) is used because it is the only pooled word it can share; not proven"));
static FNvUnproven U_ActivateText(TEXT("HUD"), TEXT("ACTI activate-text override and activate type 0x15 specials (xpActiA / xpActiB forms)"), TEXT("searched: hudmainmenu.cpp UpdateActivatePrompt: the ACTI XATO text (GetActivateText) is used; the two special ACTI forms xpActiA / xpActiB are set elsewhere and are not known"));

// XATO ("Activation Prompt", stored by the game under the chunk id 'XATO': tesobjectcell_ctx2_variant.cpp:517, extradatalist.cpp:14826): the activation text
// of an activator (TESObjectACTI::GetActivateText, used by UpdateActivatePrompt 0x00775a00); xEdit: wbDefinitionsFNV.pas wbStringKC(XATO, 'Activation Prompt').
static FString NvFieldText(const FNvRecord& R, const TCHAR* Sig)
{
    for (const FNvField& F : R.Fields) if (F.Signature == Sig) { TArray<ANSICHAR> B; B.Append(reinterpret_cast<const ANSICHAR*>(F.Bytes.GetData()), F.Bytes.Num()); B.Add(0); return FString(ANSI_TO_TCHAR(B.GetData())); }
    return FString();
}

// The target type of a reference: @fnv 0x00579280 TESObjectREFR::GetTargetType. The decompile's switch is on the form type number
// (include/ENUM_FORM_ID.h: ACTI 21 TACT 22 TERM 23 ARMO 24 BOOK 25 CLOT 26 CONT 27 DOOR 28 INGR 29 LIGH 30 MISC 31 FLOR 38 FURN 39 WEAP 40 AMMO 41
// NPC_ 42 CREA 43 KEYM 46 ALCH 47 NOTE 49 COBJ 50 LVLI 52 PGRE 62 IMOD 103 CHIP 108 CCRD 115 CMNY 116 PWAT 35); written here by signature.
static int NvTargetType(const FString& Sig, const FNvRefState& R, const FNvRecord& Base, const FNvRefState* Player)
{
    const bool bActor = Sig == TEXT("NPC_") || Sig == TEXT("CREA");
    if (!bActor && R.bDestroyed) return 0;                                   // src: 0x00579280: !IsActor() && IsDestroyed()
    if (Sig == TEXT("PWAT")) return 14;
    if (Sig == TEXT("BOOK")) return 6;
    if (Sig == TEXT("ARMO") || Sig == TEXT("CLOT") || Sig == TEXT("INGR") || Sig == TEXT("MISC") || Sig == TEXT("WEAP") || Sig == TEXT("AMMO") || Sig == TEXT("KEYM") || Sig == TEXT("ALCH") ||
        Sig == TEXT("NOTE") || Sig == TEXT("COBJ") || Sig == TEXT("LVLI") || Sig == TEXT("PGRE") || Sig == TEXT("IMOD") || Sig == TEXT("CHIP") || Sig == TEXT("CCRD") || Sig == TEXT("CMNY") || Sig == TEXT("FLOR")) return 1;
    if (Sig == TEXT("CONT")) return 2;
    if (Sig == TEXT("DOOR")) return !Base.Name.IsEmpty() ? 8 : 0;           // src: BSstrlen(GetFullName) > 0
    if (Sig == TEXT("ACTI")) return !Base.Name.IsEmpty() ? 4 : 0;           // src: TESFullName_GetFullNameLength
    if (Sig == TEXT("TERM")) return 4;
    if (Sig == TEXT("LIGH"))                                                  // src: TESObjectLIGH::GetCanCarry 0x0046f070 = flags & 2 (DATA: time, radius, colour, flags); not carryable falls into the TERM case (4)
    {
        for (const FNvField& F : Base.Fields) if (F.Signature == TEXT("DATA") && F.Bytes.Num() >= 16) { uint32 Fl; FMemory::Memcpy(&Fl, F.Bytes.GetData() + 12, 4); return (Fl & 2) ? 1 : 4; }
        return 4;
    }
    if (Sig == TEXT("FURN"))                                                  // src: TESFurniture::GetCanSitOn 0x005093f0 = MNAM & 0x40000000; GetCanSleepOn 0x00509420 = MNAM & 0x80000000
    {
        for (const FNvField& F : Base.Fields) if (F.Signature == TEXT("MNAM") && F.Bytes.Num() >= 4) { uint32 M; FMemory::Memcpy(&M, F.Bytes.GetData(), 4); if (M & 0x40000000u) return 3; if (M & 0x80000000u) return 5; return 0; }
        return 0;
    }
    if (Sig == TEXT("TACT") || Sig == TEXT("NPC_") || Sig == TEXT("CREA"))
    {
        if (&R == Player) return 0;                                           // src: actor == g_thePlayer -> 0
        if (R.bDead) return 2;                                                // src: IsDead && life state != 6 (ESSENTIAL_DOWN): U_PromptStates
        const bool bSneak = Player && Player->bSneaking;
        if (Sig == TEXT("CREA")) return R.bEssential ? (bSneak ? 1 : 7) : 0; // src: CREA case 43: essential -> 10 / 1 / 7, otherwise 0
        if (R.bEssential) return 10;                                          // src: Actor::GetEssential -> 10 (U_CrownText for its word)
        return (bSneak && Sig != TEXT("TACT")) ? 1 : 7;                       // src: IsSneaking (FUN_004997b0) and not TACT -> 1, else 7
    }
    return 0;
}

// The word for a target type: @fnv 0x00775a00 UpdateActivatePrompt and the same table in messagemenu.cpp 934: the 20 settings in the array at 0x011d5160,
// by index. The index order is the reverse of the pool order of the names in the exe (0x1064954 Repair ... 0x1064ae0 Take); every index the game code
// returns in GetTargetType (1 Take, 2 Open, 3 Sit, 4 Activate, 5 Sleep, 6 Read, 7 Talk, 8 OpenDoor, 14 Drink) agrees with that order.
static const TCHAR* const GTargetSetting[20] = {
    nullptr, TEXT("sTargetTypeTake"), TEXT("sTargetTypeOpen"), TEXT("sTargetTypeSit"), TEXT("sTargetTypeActivate"), TEXT("sTargetTypeSleep"), TEXT("sTargetTypeRead"),
    TEXT("sTargetTypeTalk"), TEXT("sTargetTypeOpenDoor"), TEXT("sTargetTypeHorse"), TEXT("sTargetTypeCrown"), TEXT("sTargetTypeVampire"), TEXT("sTargetTypeEquip"),
    TEXT("sTargetTypeUnequip"), TEXT("sTargetTypeDrink"), TEXT("sTargetTypeEat"), TEXT("sTargetTypeRecharge"), TEXT("sTargetTypeBrew"), TEXT("sTargetTypeApply"), TEXT("sTargetTypeRepair") };

FNvPrompt FNvHud::MakePrompt(int64 RefId, FNvRefState* Ref)
{
    FNvPrompt P; P.Ref = RefId;
    FNvRefState* R = Ref ? Ref : (Game ? &Game->Ref(RefId) : nullptr);
    if (!R || !R->bLoaded) return P;
    FNvRecord BaseRec; FString Err;
    if (R->Base && Reader && Reader->ReadRecord(R->Base, BaseRec, Err)) P.Name = BaseRec.Name;
    const FString& Sig = R->BaseSig;
    FNvRefState* Player = Game ? &Game->Player() : nullptr;
    const int32 Type = NvTargetType(Sig, *R, BaseRec, Player);
    if (Type <= 0 || Type >= 20) return P;                                   // type 0: the game shows no prompt (STAT, TREE, LIGH that is not a lamp ...)
    const bool bActor = Sig == TEXT("NPC_") || Sig == TEXT("CREA");
    FString Word;
    const FString Activate = (Sig == TEXT("ACTI") || Sig == TEXT("TERM") || Sig == TEXT("TACT") || Sig == TEXT("FURN")) ? NvFieldText(BaseRec, TEXT("XATO")) : FString();
    if (!Activate.IsEmpty()) { Word = Activate; P.Name.Reset(); }          // src: UpdateActivatePrompt: GetActivateText() becomes the action text, the name tile is blanked
    else if (Type == 2 && bActor) Word = GameString(TEXT("sSearch"));         // src: type 2 on NPC_ / CREA: xsActOpen = sSearch (g_011d38dc)
    else if (Type == 1 && bActor) Word = GameString(Sig == TEXT("NPC_") ? TEXT("sPickpocket") : (R->bEssential ? TEXT("sPickpocket") : TEXT("sSteal")));   // src: xsActTalk = sPickpocket (g_011d3708), xsActBlocked = sSteal (g_011d4f48)
    else if (Type == 8 && Sig == TEXT("DOOR"))
    {
        const bool bNoKey = R->bLocked && !(R->Key && Game && Game->ItemCount(NvPlayerRef, R->Key) > 0);
        Word = bNoKey ? GameString(TEXT("sPick")) : (R->bOpen ? GameString(TEXT("sCloseButton")) : GameString(GTargetSetting[8]));   // src: locked without key -> sPick (g_011d45a0); open -> sCloseButton (g_011d22b0)
    }
    else if (Type == 6) Word = GameString(GTargetSetting[1]);                // src: UpdateActivatePrompt: type 6 shows xsActions[1] (Take)
    else Word = GameString(GTargetSetting[Type]);
    if (Word.IsEmpty()) return P;
    P.bLocked = R->bLocked;
    P.bAlt = bActor && (Type == 7 || Type == 10 || Type == 1) && !R->bTeammate;   // src: system colour 2 when (talkable && !teammate) || (actor && (hostile || seen)); hostility / detection are not tracked (U_PromptStates)
    P.Action = Word;
    P.Text = P.Action + TEXT(" ") + P.Name;
    P.bShow = true;
    return P;
}

// @fnv 0x007747c0 (MessageHUD::AddMessage) + HUDMainMenuMessages::HUDMainMenu_HideMessage (0x007756e0): a queue; the head is on tiles 26 (text) and 25 (icon).
void FNvHud::AddMessage(const FString& Text, int32 Kind, const FString& Icon, float Seconds)
{
    if (Text.IsEmpty()) return;
    if (Messages.Num() && Messages.Last().Text == Text) return;     // the game drops a message equal to the one at the tail
    FString Ic = Icon;
    if (Ic.IsEmpty())
    {
        static const TCHAR* K[] = { TEXT("neutral"), TEXT("very_happy"), TEXT("sad"), TEXT("in_pain") };      // kind 0 neutral, 1 very happy, 2 sad, 3 in pain
        Ic = FString::Printf(TEXT("Interface\\Icons\\Message Icons\\glow_message_vaultboy_%s.dds"), K[FMath::Clamp(Kind, 0, 3)]);
    }
    Messages.Add({ Text, Ic, Seconds });
    if (Messages.Num() == 1) NextMessage();
}
void FNvHud::NextMessage()
{
    if (Messages.Num() == 0)
    {
        const float Fade = 0.35f;     // g_fHUDMessageFadeEnd (0x01021f44, exe data)
        for (FNvTile* T : { Slots[26], Slots[25], Slots[27] }) { if (T) Animate(T, NvT::Alpha, Opacity * 255.f, 0.f, Fade); }
        MsgTime = 0; MsgHold = -1; return;
    }
    const FMsg& M = Messages[0];
    S(Slots[26], NvT::String, M.Text); S(Slots[25], NvT::FileName, M.Icon);
    for (FNvTile* T : { Slots[26], Slots[25], Slots[27] }) { N(T, NvT::Visible, 1); Animate(T, NvT::Alpha, 0.f, Opacity * 255.f, 0.35f); }
    MsgTime = 0; MsgHold = M.Seconds + 0.35f;
}

// @fnv 0x0077a650  QHud::UpdateQuestNotification: the title (font 7) and the text typed out one character tile at a time (font 8, upper case).
void FNvHud::ShowQuest(const FString& Title, const TArray<FString>& Lines, bool bStarted)
{
    FQuestBanner B; B.Title = Title; B.Lines = Lines; B.bStarted = bStarted; Banners.Add(B);
    if (Banners.Num() == 1) NextBanner();
}
void FNvHud::NextBanner()
{
    if (Banners.Num() == 0) { BannerTime = 0; return; }
    const FQuestBanner B = Banners[0];
    // src: 0x0077a650 sets per tile a start time (user0) and an end time (user1 = start + fQuestCinematicCharacterRemain); the title starts now, each character
    // fQuestCinematicCharacterFadeInDelay after the one before. 0x0077c170 UpdateTileAnimations: after its start a tile fades 0 -> 255 * fHudOpacity over
    // fQuestCinematicCharacterFadeIn; after its end it fades from max(alpha, 175) to 0 over fQuestCinematicCharacterFadeOut; at alpha 0 it is hidden.
    const float Delay = float(NvSetting(*Rules, TEXT("fQuestCinematicCharacterFadeInDelay"))), In = float(NvSetting(*Rules, TEXT("fQuestCinematicCharacterFadeIn")));
    const float Remain = float(NvSetting(*Rules, TEXT("fQuestCinematicCharacterRemain"))), Out = float(NvSetting(*Rules, TEXT("fQuestCinematicCharacterFadeOut")));
    const float A = Opacity * 255.f;
    if (QuestAdded.Num() == 0 || !QuestAdded[0]) { Banners.RemoveAt(0); return; }
    TArray<FNvTile*> Used; float LastEnd = 0.f;
    auto Run = [&](FNvTile* Tile, float Start)
    {
        Used.Add(Tile);
        Animate(Tile, NvT::Alpha, 0.f, A, In, Start);
        After(Start + Remain, [this, Tile, Out]() { const float Cur = Tile->GetFloat(NvT::Alpha, 0.f); Animate(Tile, NvT::Alpha, Cur > 175.f ? Cur : 175.f, 0.f, Out); });
        After(Start + Remain + Out, [this, Tile]() { N(Tile, NvT::Visible, 0); });
        LastEnd = FMath::Max(LastEnd, Start + Remain + Out);
    };
    FNvTile* Head = QuestAdded[0];                                    // children[0] of QuestAdded is the title line
    S(Head, NvT::String, B.Title.IsEmpty() ? GameString(B.bStarted ? TEXT("sQuestAddedText") : TEXT("sQuestCompletedText")) : B.Title);
    N(Head, NvT::Visible, 1); N(Head, NvT::Font, 7);                   // src: 0x0077a650: title font 7, text font 8
    const FNvTextLayout TL = FNvFonts::Get().Layout(ResolveText(Head->GetString(NvT::String)), 7, Head->GetFloat(NvT::WrapWidth, 0.f));
    N(Head, NvT::Y, -(TL.Height + 15.f)); N(Head, NvT::Alpha, 0); Brightness(Head, 0);   // src: y = -(text height + 15)
    Run(Head, 0.f);
    float T = 0; int32 Slot = 1; float Pen = 0;
    FString Up = FString::Join(B.Lines, TEXT(" ")).ToUpper();
    const FNvFont* F8 = FNvFonts::Get().Font(8);
    int32 Line2From = INT32_MAX;                                        // src: 0x0077a650: if the text has 32 or more characters, the break is the last space at or before index 32 (else 32)
    if (Up.Len() >= 32) { int32 Sp = INDEX_NONE; Up.Left(33).FindLastChar(TEXT(' '), Sp); Line2From = Sp != INDEX_NONE ? Sp : 32; }
    for (int32 I = 0; I < Up.Len() && Slot < QuestAdded.Num(); ++I, ++Slot)
    {
        FNvTile* C = QuestAdded[Slot];
        const FString Ch(1, &Up[I]);
        S(C, NvT::String, Ch); N(C, NvT::Font, 8); N(C, NvT::Visible, 1); N(C, NvT::Alpha, 0); Brightness(C, 0);
        if (Line2From != INT32_MAX && I == Line2From + 1) Pen = 0;
        N(C, NvT::X, Pen);
        const FNvTextLayout CL = FNvFonts::Get().Layout(Ch, 8, 0.f);    // src: y = 0 on the first line, else (the character's own height + 5)
        N(C, NvT::Y, I <= Line2From ? 0.f : CL.Height + 5.f);
        Pen += F8 ? F8->G[uint8(Up[I] < 256 ? Up[I] : '?')].Advance() : 0.f;
        T += Delay; Run(C, T);
    }
    After(LastEnd, [this]() { if (Banners.Num()) Banners.RemoveAt(0); NextBanner(); });
}

// @fnv 0x0077c4e0  HUDMainMenu_UpdateXPMeter (hudmainmenu_ctx2_variant.cpp 135-390), normal path: the tiles fade in over 2.0 s (alpha 0 -> 255 * fHudOpacity),
// when that is done the pointer slides over 2.0 s to the new XP, when that is done everything fades out over 2.0 s and is hidden at alpha 0. A pending
// level-up then shows tile 50 ("LEVEL UP"): fade in 0.5 s, shown while the clock is within 1.5 s of its start, fade out 0.5 s.
void FNvHud::AddXp(int32 Gained, int32 NewTotal, int32 Level)
{
    if (!Rules || Gained <= 0 || !Slots[44]) return;
    const int32 Start = Rules->XpForLevel(Level), End = Rules->XpForLevel(Level + 1);
    const float XMin = Slots[47]->GetFloat(TraitXMin, 55.f), XMax = Slots[47]->GetFloat(TraitXMax, 270.f);   // the pointer's own _x_min / _x_max traits (hud_main_menu.xml)
    const float A = Opacity * 255.f;
    ++XpGen; const int32 Gen = XpGen;
    for (FNvTile* T : { Slots[44], Slots[45], Slots[46], Slots[47], Slots[48], Slots[49] }) { N(T, NvT::Visible, 1); Animate(T, NvT::Alpha, 0, A, 2.f); }
    S(Slots[45], NvT::String, FString::Printf(TEXT("+%d"), Gained)); S(Slots[46], NvT::String, GameString(TEXT("sStatsXP")));
    S(Slots[48], NvT::String, FString::FromInt(Level)); S(Slots[49], NvT::String, FString::FromInt(Level + 1));
    const float From = End == Start ? XMin : FMath::Clamp(Lerp5(XMin, XMax, float(Start), float(End), float(NewTotal - Gained)), XMin, XMax);
    const float To = End == Start ? XMax : FMath::Clamp(Lerp5(XMin, XMax, float(Start), float(End), float(FMath::Clamp(NewTotal, Start, End))), XMin, XMax);
    N(Slots[47], NvT::X, From);
    After(2.f, [this, From, To, Gen]() { if (Gen == XpGen) Animate(Slots[47], NvT::X, From, To, 2.f); });
    After(4.f, [this, A, Gen]() { if (Gen == XpGen) for (FNvTile* T : { Slots[44], Slots[45], Slots[46], Slots[47], Slots[48], Slots[49] }) Animate(T, NvT::Alpha, A, 0, 2.f); });
    After(6.f, [this, Gen]() { if (Gen == XpGen) for (FNvTile* T : { Slots[44], Slots[45], Slots[46], Slots[47], Slots[48], Slots[49] }) N(T, NvT::Visible, 0); });
    if (NewTotal >= End && Slots[50])
    {
        After(6.f, [this, A, Gen]() { S(Slots[50], NvT::String, GameString(TEXT("sLevelUp"))); N(Slots[50], NvT::Visible, 1); Animate(Slots[50], NvT::Alpha, 0, A, 0.5f); });
        After(7.5f, [this, A]() { Animate(Slots[50], NvT::Alpha, A, 0, 0.5f); });
        After(8.f, [this]() { N(Slots[50], NvT::Visible, 0); });
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// FNvHud: frame update and the live feed from UNvGame
// ---------------------------------------------------------------------------------------------------------------------
void FNvHud::Tick(float Dt)
{
    if (Game && Game->AddonLines.Num() != AddonSeen) { AddonSeen = Game->AddonLines.Num(); AddonAge = 0; } else AddonAge += Dt;   // the add-on list (PaintAddons)
    for (int32 I = Tweens.Num() - 1; I >= 0; --I)
    {
        FTween& W = Tweens[I]; W.T += Dt;
        if (W.T < 0) continue;
        const float K = FMath::Min(1.f, W.T / W.Dur);
        N(W.Tile, W.Trait, W.From + (W.To - W.From) * K);
        if (K >= 1.f) Tweens.RemoveAtSwap(I);
    }
    for (int32 I = 0; I < Timers.Num();)
    {
        Timers[I].T -= Dt;
        if (Timers[I].T <= 0) { TFunction<void()> Fn = MoveTemp(Timers[I].Fn); Timers.RemoveAt(I); Fn(); } else ++I;
    }
    if (Messages.Num() && MsgHold > 0)
    {
        MsgTime += Dt;
        if (MsgTime >= MsgHold) { Messages.RemoveAt(0); NextMessage(); }
    }
    if (Game && Game->bStarted) PullGame(Dt);
}

// ---------------------------------------------------------------------------------------------------------------------
// Which HUD parts show. src: HUDMainMenu_UpdateVisibilityState 0x00771700 (hudmainmenu.cpp): the top menu and the player's control flags pick a state, the state picks a mask,
// and mask bit n sets the "visible" trait (4003) of m_pTiles[59 + n]: 0x1 ActionPoints (+ AmmoTypeLabel 77, CNDArrows 86), 0x2 HitPoints (the compass is inside it), 0x4 RadiationMeter,
// 0x8 EnemyHealth, 0x10 QuestReminder, 0x20 Region_Location, 0x40 ReticleCenter, 0x80 SneakMeter, 0x100 Messages, 0x200 Info (the "E) Talk" prompt), 0x400 Subtitles, 0x800 Hotkeys,
// 0x1000 XPMeter, 0x2000 BreathMeter, 0x4000 Explosive_positioning_rect, 0x8000 crippled_limb_indicator, 0x10000 HardcoreMode (tile names: hudmainmenu_ctx_variant.cpp ~192..643).
// Control flags: PlayerCharacter flag 1 = movement disabled, 32 = rollover text disabled (Cmd_DisablePlayerControls_Execute: argument 0 -> 1, argument 5 -> 0x20; TestConditionFlags 0x005a03f0).
// With movement disabled (the new-game intro) the state is 12: only RadiationMeter, QuestReminder, Messages, Subtitles and XPMeter show (0x1514): no HP, AP, compass, crosshair or prompt.
static FNvUnproven U_HudVisStates(TEXT("Player"), TEXT("HUD visibility: the VATS / player-mode, iron-sights and lockpick states, and the second mask, are not fed"),
    TEXT("todo: 0x00771700 HUDMainMenu_UpdateVisibilityState: HUDMainMenu_UpdateVisibilityState 0x00771700 also reads PlayerCharacter::GetMode (states 10 / 11), DAT_011f2250 (state 8), Actor_GetIronSights (22 / 23), InterfaceManager_GetLockpickControlsDisable and ANDs with m_iHudValueSecondBeforeMode (who writes it was not searched); those inputs do not exist here, so they count as off / all bits set. Built: the top-menu states (a talk = 1009 -> state 6, NvStartConversation) and the control-flag state 12"));
// port: 0x0070c4a0 InterfaceManager::UpdateInterface part (the HUD state when the interface mode changes): gameplay (no menu) -> controls disabled 12, else 2 (dead 7,
//   PlayerCharacter vfn_214 1, vanity 20, alert 22, VATS 8: not fed here); menu mode -> by the top menu: 1009 -> 6, 1056 -> 7, 1 / 19 / 1002 / 1003 / 1014 / 1023 / 1035 / 1061 -> 3,
//   1008 -> 9, 1007 -> 5, 1027 / 1048 -> 14, 1001 -> 17, 1055 -> 15, 1057 -> 16, 1060 -> 18, 1074 (Vigor Tester) -> 19, 1080-1083 -> 25, any other -> 4.
// + port: 0x00771700 HUDMainMenu_UpdateVisibilityState part: movement disabled turns any state but 4 / 5 / 24 into 12 (6 stays 6; the lockpick case 2 not fed); the state's mask
//   (below); the parts' visible traits (UpdateVisibility). Left out: the second mask m_iHudValueSecondBeforeMode (its writer not searched: all bits), iron sights 22 -> 23,
//   the scope / sighting-node bits, the subtitle hide, the quest-update flag, the radiation sound (U_HudVisStates).
int32 FNvHud::VisibilityMask(int32 Top, int32 Disabled, int32 Previous, int32* OutState)
{
    int32 State = 2;
    if (Top == 0) State = (Disabled & 1) ? 12 : 2;
    else switch (Top)
    {
    case 1009: State = 6; break;
    case 1056: State = 7; break;
    case 1: case 19: case 1002: case 1003: case 1014: case 1023: case 1035: case 1061: State = 3; break;
    case 1008: State = 9; break;
    case 1007: State = 5; break;
    case 1027: case 1048: State = 14; break;
    case 1001: State = 17; break;
    case 1055: State = 15; break;
    case 1057: State = 16; break;
    case 1060: State = 18; break;
    case 1074: State = 19; break;
    case 1080: case 1081: case 1082: case 1083: State = 25; break;
    default: State = 4; break;
    }
    if (State != 24 && State != 4 && State != 5 && (Disabled & 1)) State = State == 6 ? 6 : 12;   // movement disabled
    if (OutState) *OutState = State;
    switch (State)
    {
    case 2: case 13: case 20: case 22: return (Disabled & 32) ? 0x1fdff : 0x1ffff;
    case 3: case 7: return 0x100;
    case 4: case 5: case 14: case 17: case 18: case 19: case 21: case 24: case 25: return 0;
    case 9: return 0x1000;
    case 12: return 0x1514;
    case 6: return 0x1110;
    case 8: return 0x108;
    case 23: return 8;
    case 11: return 0x11fff;
    case 10: return 0x11dbf;
    case 15: case 16: return 0x1010;
    }
    return Previous;
}
void FNvHud::UpdateVisibility()
{
    // While the player's cell is still being built the game has its loading menu up (LoadingMenu_GetClassStatic 0x00788f20 = 0x3ef = 1007, made by
    // CreateLoadingMenuTile 0x00788cc0), so the same function hides the whole HUD (state 5, mask 0). The loading screen itself is not drawn here.
    const int32 Top = Game->MenuModeCode ? Game->MenuModeCode : (Game->Fx && !Game->Fx->bScreenLive) ? 1007 : 0;
    int32 State = 0; int32 Mask = VisibilityMask(Top, NvNativeControlFlags(Game->DisabledControls), VisMask, &State);   // the player's +0x680 byte, game bits
    // port: 0x007d14c0 HUDMainMenu_SetVisibilityFlag part: the start menu's Crosshair row (UpdateSaveOptionsMenu 0x007d1440) clears bit 0x40 (ReticleCenter) of the
    //   second mask with bCrossHair:GamePlay (code default 1, g_011d8a38); UpdateVisibilityState ANDs the state's mask with it. Its other writers are not ported (U_HudVisStates).
    if (NvIniNumber(TEXT("GamePlay"), TEXT("bCrossHair"), 1.0) == 0.0) Mask &= ~0x40;
    if (Mask != VisMask || State != VisState) UE_LOG(LogTemp, Display, TEXT("NV_HUD visibility state=%d mask=%05x (top menu %d, disabled controls %02x)"), State, Mask, Top, Game->DisabledControls);
    VisMask = Mask; VisState = State;
    // a part the mask hides is hidden; when its bit comes back the part gets the visible value it had (other HUD code also shows / hides some of these parts)
    auto Part = [&](int32 SlotIndex, bool bShow, int32 Key)
    {
        FNvTile* T = Slot(SlotIndex); if (!T) return;
        if (!bShow) { if (!bVisHidden[Key]) { VisSaved[Key] = T->GetFloat(NvT::Visible, 1.f); bVisHidden[Key] = true; } if (T->GetFloat(NvT::Visible, 1.f) != 0.f) N(T, NvT::Visible, 0.f); }   // a tile with no visible trait counts as shown (the painter's default)
        else if (bVisHidden[Key]) { bVisHidden[Key] = false; N(T, NvT::Visible, VisSaved[Key]); }
    };
    for (int32 I = 0; I < 16; ++I) Part(59 + I, (Mask & (1 << I)) != 0, I);
    Part(77, (Mask & 0x1) != 0, 16); Part(86, (Mask & 0x1) != 0, 17); Part(78, (Mask & 0x10000) != 0, 18);
    Part(75, (Mask & 0x1) != 0, 19); Part(82, (Mask & 0x1) != 0, 20); Part(76, (Mask & 0x8) != 0, 21); Part(83, (Mask & 0x8) != 0, 22);   // the game only forces these four off
}

void FNvHud::PullGame(float Dt)
{
    FNvRefState& P = Game->Player();
    auto Frac = [&](int32 Av) { const float Max = P.ValueBase.FindRef(Av) + P.ValueMod.FindRef(Av); return Max <= 0.f ? 1.f : FMath::Clamp(P.Value(Av) / Max, 0.f, 1.f); };
    SetHealth(Frac(NvAv::Health), P.Value(NvAv::Health) <= 0.f);
    SetActionPoints(Frac(NvAv::ActionPoints));
    SetHeading(P.Rot.Z, P.Pos, TArray<FNvCompassMark>());      // no marker / quest-target feed exists in UNvGame yet
    const int32 Xp = int32(P.Value(NvAv::ExperiencePoints));
    if (XpSeen >= 0 && Xp > XpSeen && Rules)
    {
        int32 Level = 1; while (Level < Rules->MaxLevel() && Rules->XpForLevel(Level + 1) <= XpSeen) ++Level;
        AddXp(Xp - XpSeen, Xp, Level);
    }
    XpSeen = Xp;
    // equipped weapon -> ammo block
    bool bShown = false;
    for (int64 Id : P.Equipped)
    {
        FNvRecord R; FString Err; NvForms::FWeapon W;
        if (!Reader->ReadRecord(Id, R, Err) || R.Signature != TEXT("WEAP") || !NvForms::NvReadWeapon(*Reader, R, W, Err) || !W.Ammo) continue;
        const int32 Total = Game->ItemCount(NvPlayerRef, W.Ammo);
        SetAmmo(-1, Total, FString(), -1.f, true);                       // U_Ammo: only the ammo carried is known
        bShown = true; break;
    }
    if (!bShown) SetAmmo(0, 0, FString(), -1.f, false);
    // port: 0x00770430 HUDUpdate::HUDMainMenu_DoIdle part: the enemy-health branch with no target actor: while EnemyHealth (62) has system colour 2
    //   (set by HUDMainMenu_Create), its bracket, meter and name (21, 22, 23) get visible 0. Left out: the target actor (U_EnemyTarget), so the shown branch never runs.
    if (Slot(62) && Slot(62)->GetFloat(NvT::SystemColor) == 2.f)
        for (int32 S : {21, 22, 23}) if (FNvTile* T = Slot(S)) N(T, NvT::Visible, 0.f);
    UpdateVisibility();
}

// ---------------------------------------------------------------- &...; codes inside text (key names, globals, the player's name, settings)
// The setting tables the exe's initializers fill (each entry = a string Setting (name, exe default); the plugin's GMST of that name wins): the 28 controls
// (stores at 0x011d51d0 + 4 i), the mouse buttons (0x011d5240), the DirectInput keys (0x011d52f0, by DIK code) and the joystick hat (0x011d51b0).
namespace NvTextCodes
{
struct FLabel { const TCHAR* Name; const TCHAR* Default; };
static const FLabel Controls[28] = { {TEXT("sUActnForward"),TEXT("Forward")}, {TEXT("sUActnBack"),TEXT("Back")}, {TEXT("sUActnSldleft"),TEXT("Strafe Left")}, {TEXT("sUActnSldright"),TEXT("Strafe Right")}, {TEXT("sUActnUse"),TEXT("Attack")}, {TEXT("sUActnActivate"),TEXT("Activate")}, {TEXT("sUActnBlock"),TEXT("Block")}, {TEXT("sUActnRdyitem"),TEXT("Ready/Reload")}, {TEXT("sUActnCrouch"),TEXT("Sneak")}, {TEXT("sUActnRun"),TEXT("Run")}, {TEXT("sUActnTogglerun"),TEXT("Always Run")}, {TEXT("sUActnAutomove"),TEXT("Auto Move")}, {TEXT("sUActnJump"),TEXT("Jump")}, {TEXT("sUActnTogglepov"),TEXT("Change View")}, {TEXT("sUActnMenumode"),TEXT("Pip-Boy")}, {TEXT("sUActnRestmenu"),TEXT("Wait")}, {TEXT("sUActnVats"),TEXT("VATS")}, {TEXT("sUActnHotKey1"),TEXT("Hotkey 1")}, {TEXT("sUActnAMmoSwap"),TEXT("Ammo Swap")}, {TEXT("sUActnHotKey3"),TEXT("Hotkey 3")}, {TEXT("sUActnHotKey4"),TEXT("Hotkey 4")}, {TEXT("sUActnHotKey5"),TEXT("Hotkey 5")}, {TEXT("sUActnHotKey6"),TEXT("Hotkey 6")}, {TEXT("sUActnHotKey7"),TEXT("Hotkey 7")}, {TEXT("sUActnHotKey8"),TEXT("Hotkey 8")}, {TEXT("sUActnQuicksave"),TEXT("Quicksave")}, {TEXT("sUActnQuickload"),TEXT("Quickload")}, {TEXT("sUActnGrab"),TEXT("Grab")} };
static const FLabel Mouse[9] = { {TEXT("sMouseLeftButton"),TEXT("Mouse1")}, {TEXT("sMouseRightButton"),TEXT("Mouse2")}, {TEXT("sMouseMiddleButton"),TEXT("Wheel")}, {TEXT("sMouseButton3"),TEXT("Button 3")}, {TEXT("sMouseButton4"),TEXT("Button 4")}, {TEXT("sMouseButton5"),TEXT("Button 5")}, {TEXT("sMouseButton6"),TEXT("Button 6")}, {TEXT("sMouseButton7"),TEXT("Button 7")}, {TEXT("sMouseButton8"),TEXT("Button 8")} };
static const FLabel Joy[8] = { {TEXT("sJoyUp"),TEXT("Up")}, {TEXT("sJoyUpRight"),TEXT("Up-Rt")}, {TEXT("sJoyRight"),TEXT("Right")}, {TEXT("sJoyDownRight"),TEXT("Dn-Rt")}, {TEXT("sJoyDown"),TEXT("Down")}, {TEXT("sJoyDownLeft"),TEXT("Dn-Left")}, {TEXT("sJoyLeft"),TEXT("Left")}, {TEXT("sJoyUpLeft"),TEXT("Up-Left")} };
static const FLabel Keys[238] = { {nullptr,nullptr}, {TEXT("sKBEsc"),TEXT("Esc")}, {TEXT("sKB1"),TEXT("1")}, {TEXT("sKB2"),TEXT("2")}, {TEXT("sKB3"),TEXT("3")}, {TEXT("sKB4"),TEXT("4")}, {TEXT("sKB5"),TEXT("5")}, {TEXT("sKB6"),TEXT("6")}, {TEXT("sKB7"),TEXT("7")}, {TEXT("sKB8"),TEXT("8")}, {TEXT("sKB9"),TEXT("9")}, {TEXT("sKB0"),TEXT("0")}, {TEXT("sKBMinus"),TEXT("-")}, {TEXT("sKBEquals"),TEXT("=")}, {TEXT("sKBBack"),TEXT("Backspace")}, {TEXT("sKBTab"),TEXT("")}, {TEXT("sKBQ"),TEXT("Q")}, {TEXT("sKBW"),TEXT("W")}, {TEXT("sKBE"),TEXT("E")}, {TEXT("sKBR"),TEXT("R")}, {TEXT("sKBT"),TEXT("T")}, {TEXT("sKBY"),TEXT("Y")}, {TEXT("sKBU"),TEXT("U")}, {TEXT("sKBI"),TEXT("I")}, {TEXT("sKBO"),TEXT("O")}, {TEXT("sKBP"),TEXT("P")}, {TEXT("sKBLBracket"),TEXT("[")}, {TEXT("sKBRBracket"),TEXT("]")}, {TEXT("sKBReturn"),TEXT("Enter")}, {TEXT("sKBLControl"),TEXT("L-Ctrl")}, {TEXT("sKBA"),TEXT("A")}, {TEXT("sKBS"),TEXT("S")}, {TEXT("sKBD"),TEXT("D")}, {TEXT("sKBF"),TEXT("F")}, {TEXT("sKBG"),TEXT("G")}, {TEXT("sKBH"),TEXT("H")}, {TEXT("sKBJ"),TEXT("J")}, {TEXT("sKBK"),TEXT("K")}, {TEXT("sKBL"),TEXT("L")}, {TEXT("sKBSemicolon"),TEXT(";")}, {TEXT("sKBApostrophe"),TEXT("'")}, {TEXT("sKBTilde"),TEXT("~")}, {TEXT("sKBLShift"),TEXT("L-Shift")}, {TEXT("sKBBackslash"),TEXT("\\")}, {TEXT("sKBZ"),TEXT("Z")}, {TEXT("sKBX"),TEXT("X")}, {TEXT("sKBC"),TEXT("C")}, {TEXT("sKBV"),TEXT("V")}, {TEXT("sKBB"),TEXT("B")}, {TEXT("sKBN"),TEXT("N")}, {TEXT("sKBM"),TEXT("M")}, {TEXT("sKBComma"),TEXT(",")}, {TEXT("sKBPeriod"),TEXT(".")}, {TEXT("sKBSlash"),TEXT("/")}, {TEXT("sKBRShift"),TEXT("R-Shift")}, {TEXT("sKBMultiply"),TEXT("Pad *")}, {TEXT("sKBLMenu"),TEXT("L-Alt")}, {TEXT("sKBSpace"),TEXT("Space")}, {TEXT("sKBCapital"),TEXT("Caps")}, {TEXT("sKBF1"),TEXT("F1")}, {TEXT("sKBF2"),TEXT("F2")}, {TEXT("sKBF3"),TEXT("F3")}, {TEXT("sKBF4"),TEXT("F4")}, {TEXT("sKBF5"),TEXT("F5")}, {TEXT("sKBF6"),TEXT("F6")}, {TEXT("sKBF7"),TEXT("F7")}, {TEXT("sKBF8"),TEXT("F8")}, {TEXT("sKBF9"),TEXT("F9")}, {TEXT("sKBF10"),TEXT("F10")}, {TEXT("sKBNumlock"),TEXT("Num")}, {TEXT("sKBScroll"),TEXT("Scroll")}, {TEXT("sKBNumpad7"),TEXT("Pad 7")}, {TEXT("sKBNumpad8"),TEXT("Pad 8")}, {TEXT("sKBNumpad9"),TEXT("Pad 9")}, {TEXT("sKBSubtract"),TEXT("Pad -")}, {TEXT("sKBNumpad4"),TEXT("Pad 4")}, {TEXT("sKBNumpad5"),TEXT("Pad 5")}, {TEXT("sKBNumpad6"),TEXT("Pad 6")}, {TEXT("sKBAdd"),TEXT("Pad +")}, {TEXT("sKBNumpad1"),TEXT("")}, {TEXT("sKBNumpad2"),TEXT("Pad 2")}, {TEXT("sKBNumpad3"),TEXT("Pad 3")}, {TEXT("sKBNumpad0"),TEXT("Pad 0")}, {TEXT("sKBDecimal"),TEXT("Pad .")}, {nullptr,nullptr}, {nullptr,nullptr}, {TEXT("sKBOEM102"),TEXT("<")}, {TEXT("sKBF11"),TEXT("F11")}, {TEXT("sKBF12"),TEXT("F12")}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {TEXT("sKBF13"),TEXT("F13")}, {TEXT("sKBF14"),TEXT("F14")}, {TEXT("sKBF15"),TEXT("F15")}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {TEXT("sKBABNTC1"),TEXT("/")}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {TEXT("sKBABNTC2"),TEXT("Pad .")}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {TEXT("sKBNumPadEquals"),TEXT("Pad =")}, {nullptr,nullptr}, {nullptr,nullptr}, {TEXT("sKBPrevtrack"),TEXT("Prev")}, {TEXT("sKBAt"),TEXT("@")}, {TEXT("sKBColon"),TEXT(":")}, {TEXT("sKBUnderline"),TEXT("_")}, {nullptr,nullptr}, {TEXT("sKBStop"),TEXT("Stop")}, {nullptr,nullptr}, {TEXT("sKBUnlabeled"),TEXT("Unlabeled")}, {nullptr,nullptr}, {TEXT("sKBNextTrack"),TEXT("Next")}, {nullptr,nullptr}, {nullptr,nullptr}, {TEXT("sKBNumPadEnter"),TEXT("Pad Enter")}, {TEXT("sKBRControl"),TEXT("R-Ctrl")}, {nullptr,nullptr}, {nullptr,nullptr}, {TEXT("sKBMute"),TEXT("Mute")}, {TEXT("sKBCalculator"),TEXT("Calc")}, {TEXT("sKBPlayPause"),TEXT("Play")}, {nullptr,nullptr}, {TEXT("sKBMediaStop"),TEXT("Stop")}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {TEXT("sKBVolumeDown"),TEXT("Vol -")}, {nullptr,nullptr}, {TEXT("sKBVolumeUp"),TEXT("Vol +")}, {nullptr,nullptr}, {TEXT("sKBWebHome"),TEXT("Web")}, {TEXT("sKBNumPadComma"),TEXT("Pad ,")}, {nullptr,nullptr}, {TEXT("sKBDivide"),TEXT("Pad /")}, {nullptr,nullptr}, {TEXT("sKBSysRq"),TEXT("PrntScrn")}, {TEXT("sKBRMenu"),TEXT("R-Alt")}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {TEXT("sKBPause"),TEXT("Pause")}, {nullptr,nullptr}, {TEXT("sKBHome"),TEXT("Home")}, {TEXT("sKBUp"),TEXT("Up")}, {TEXT("sKBPrior"),TEXT("PgUp")}, {nullptr,nullptr}, {TEXT("sKBLeft"),TEXT("Left")}, {nullptr,nullptr}, {TEXT("sKBRight"),TEXT("Right")}, {nullptr,nullptr}, {TEXT("sKBEnd"),TEXT("End")}, {TEXT("sKBDown"),TEXT("Down")}, {TEXT("sKBNext"),TEXT("PgDn")}, {TEXT("sKBInsert"),TEXT("Insert")}, {TEXT("sKBDelete"),TEXT("Delete")}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {TEXT("sKBLWin"),TEXT("LWin")}, {TEXT("sKBRWin"),TEXT("RWin")}, {TEXT("sKBApps"),TEXT("Apps")}, {TEXT("sKBPower"),TEXT("Power")}, {TEXT("sKBSleep"),TEXT("Sleep")}, {nullptr,nullptr}, {nullptr,nullptr}, {nullptr,nullptr}, {TEXT("sKBWake"),TEXT("Wake")}, {nullptr,nullptr}, {TEXT("sKBWebSearch"),TEXT("Search")}, {TEXT("sKBWebFavorites"),TEXT("Fav")}, {TEXT("sKBWebRefresh"),TEXT("Refresh")}, {TEXT("sKBWebStop"),TEXT("Web Stop")}, {TEXT("sKBWebForward"),TEXT("Web ->")}, {TEXT("sKBWebBack"),TEXT("Web <-")}, {TEXT("sKBMyComputer"),TEXT("My Comp")}, {TEXT("sKBMail"),TEXT("Mail")}, {TEXT("sKBMediaSelect"),TEXT("Select")} };
// src: Controls_InitDefaultKeybinds 0x00a24b70 (param 0 / 1: keyboard row +0x1b94, mouse row +0x1bb0; 0xff = none; the joystick row only with a joystick, the 360 row unused here)
static const uint8 DefaultKey[28] = { 0x11, 0x1f, 0x1e, 0x20, 0xff, 0x12, 0x38, 0x13, 0x1d, 0x2a, 0x3a, 0x10, 0x39, 0x21, 0x0f, 0x14, 0x2f, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x3f, 0x43, 0x2c };
static const uint8 DefaultMouse[28] = { 0xff, 0xff, 0xff, 0xff, 0x00, 0xff, 0x01, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x02, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
// src: exe data 0x011a7e60: the [Controls] ini keys LoadControlsFromIni 0x00a22ef0 reads (hex: key byte << 16 | mouse byte << 8 | 360 byte; Controls_SetKeybind 0x00a24f60)
static const TCHAR* IniKeys[28] = { TEXT("Forward"), TEXT("Back"), TEXT("Slide Left"), TEXT("Slide Right"), TEXT("Use"), TEXT("Activate"), TEXT("Block"), TEXT("Ready Item"), TEXT("Crouch/Sneak"), TEXT("Run"), TEXT("Always Run"), TEXT("Auto Move"), TEXT("Jump"), TEXT("Toggle POV"), TEXT("Menu Mode"), TEXT("Rest"), TEXT("Vats"), TEXT("Hotkey1"), TEXT("Ammo Swap"), TEXT("Hotkey3"), TEXT("Hotkey4"), TEXT("Hotkey5"), TEXT("Hotkey6"), TEXT("Hotkey7"), TEXT("Hotkey8"), TEXT("QuickSave"), TEXT("QuickLoad"), TEXT("Grab") };
}
// port: 0x007039b0 GetControlLabel part (no prefix, keyboard / mouse): the control's mouse button (< 9) names it, else its key (< 238), else its joystick hat (< 8);
//   the label is that setting's string. Left out: the 360-controller branch, the prefix form ("press" / "pull") and the joystick bindings (no joystick read).
static FString NvControlLabel(FNvHud& H, int32 Control)
{
    using namespace NvTextCodes;
    if (Control < 0 || Control >= 28) return FString();
    uint8 Key = DefaultKey[Control], Btn = DefaultMouse[Control];
    const FString Ini = FNvFonts::Get().IniValue(TEXT("Controls"), IniKeys[Control]);   // LoadControlsFromIni 0x00a22ef0 (Fallout.ini [Controls])
    if (!Ini.IsEmpty()) { const uint32 B = FCString::Strtoui64(*Ini, nullptr, 16); Key = uint8((B >> 16) & 0xff); Btn = uint8((B >> 8) & 0xff); }
    const FLabel* L = Btn < 9 ? &NvTextCodes::Mouse[Btn] : Key < 238 ? &Keys[Key] : nullptr;
    if (!L || !L->Name) return FString();
    const FString V = H.GameString(L->Name);
    return V.IsEmpty() ? FString(L->Default) : V;
}
// port: 0x007070c0 Interface_FindTextReplacementString part + 0x00707330 FindSettingIndex full + 0x007073d0 ResolveSettingString part: a control setting's name -> its key
//   label; a global's editor id -> its value ("%.2f" for a float global, else "%i"); PCName / PCRace -> the player's; any other game setting -> its string / number.
//   Left out: the :LANGUAGE ini fallback, bool settings (&true; / &false;).
static bool NvTextReplacement(FNvHud& H, UNvGame* G, const FString& Code, FString& Out)
{
    FString N = Code; N.RemoveFromStart(TEXT("&")); N.RemoveFromStart(TEXT("-")); N.RemoveFromEnd(TEXT(";"));
    for (int32 I = 0; I < 28; ++I) if (N.Equals(NvTextCodes::Controls[I].Name, ESearchCase::IgnoreCase)) { Out = NvControlLabel(H, I); return true; }
    if (G)
    {
        if (const int64 Gl = G->GlobalByName(N))
        {
            bool bFound = false; const double V = G->Script.GetGlobal(Gl, bFound);
            FNvRecord R; FString E; const bool bFloat = G->Reader && G->Reader->ReadRecord(Gl, R, E) && NvFieldText(R, TEXT("FNAM")).StartsWith(TEXT("f"));
            Out = bFloat ? FString::Printf(TEXT("%.2f"), V) : FString::Printf(TEXT("%i"), int32(V)); return true;
        }
        if (N.Equals(TEXT("PCName"), ESearchCase::IgnoreCase)) { Out = G->PlayerName; return true; }
        // PCRace / PCSex / PCSexPronoun / PCSexPossessive: the player's race name (Actor_GetRaceFullName) and the sex tables 0x0119b354 / 0x0119b364 / 0x0119b35c (exe stores:
        //   [sSexMale "male", sSexFemale "female"], [sSexMalePronoun "he", sSexFemalePronoun "she"], [sSexMalePossessive "his", sSexFemalePossessive "her"]); the sex = the face
        //   menu's pick (PlayerLook), else the NPC_ record's female flag (ACBS flags bit 0)
        if (N.StartsWith(TEXT("PCRace"), ESearchCase::IgnoreCase) || N.StartsWith(TEXT("PCSex"), ESearchCase::IgnoreCase))
        {
            bool bFemale = G->PlayerLook.bFemale; int64 Race = G->PlayerLook.Race;
            if (!G->PlayerLook.bSet && G->Reader) { FNvRecord R; FString E; NvForms::FActor A; if (G->Reader->ReadRecord(0x7, R, E) && NvForms::NvReadActor(*G->Reader, R, A, E)) { bFemale = (A.ConfigFlags & 1) != 0; Race = A.Race; } }
            if (N.Equals(TEXT("PCRace"), ESearchCase::IgnoreCase)) { FNvRecord R; FString E; if (Race && G->Reader && G->Reader->ReadRecord(Race, R, E)) { Out = NvFieldText(R, TEXT("FULL")); return true; } return false; }
            struct FSex { const TCHAR* Code; const TCHAR* Male; const TCHAR* MaleDefault; const TCHAR* Female; const TCHAR* FemaleDefault; };
            static const FSex Sex[3] = { { TEXT("PCSex"), TEXT("sSexMale"), TEXT("male"), TEXT("sSexFemale"), TEXT("female") },
                { TEXT("PCSexPronoun"), TEXT("sSexMalePronoun"), TEXT("he"), TEXT("sSexFemalePronoun"), TEXT("she") },
                { TEXT("PCSexPossessive"), TEXT("sSexMalePossessive"), TEXT("his"), TEXT("sSexFemalePossessive"), TEXT("her") } };
            for (const FSex& X : Sex) if (N.Equals(X.Code, ESearchCase::IgnoreCase))
            {
                const FString V = H.GameString(bFemale ? X.Female : X.Male);
                Out = V.IsEmpty() ? FString(bFemale ? X.FemaleDefault : X.MaleDefault) : V; return true;
            }
        }
    }
    if (N.Len() > 1 && (N[0] == 's' || N[0] == 'S')) { const FString V = H.GameString(*N); if (!V.IsEmpty()) { Out = V; return true; } }
    if (G && N.Len() > 1 && (N[0] == 'i' || N[0] == 'I' || N[0] == 'f' || N[0] == 'F')) { double V = 0; if (G->Script.GameSetting(N, V)) { Out = FString::Printf(TEXT("%i"), int32(V)); return true; } }
    return false;
}
// port: 0x00a16ea0 Font::CollectTo part (abExpandSettings): every "&...;" in the text is replaced by its replacement; none -> the code stays as it is; an unclosed "&" stays.
//   Left out: a replacement starting with a backslash (an inline icon: LoadIconFromPath).
FString NvExpandTextCodes(FNvHud& H, UNvGame* G, const FString& In)
{
    FString Out; int32 I = 0;
    while (I < In.Len())
    {
        if (In[I] == '&')
        {
            const int32 End = In.Find(TEXT(";"), ESearchCase::CaseSensitive, ESearchDir::FromStart, I);
            const int32 Space = In.Find(TEXT(" "), ESearchCase::CaseSensitive, ESearchDir::FromStart, I);
            if (End > I && (Space < 0 || End < Space))
            {
                FString R; const FString Code = In.Mid(I, End - I + 1);
                Out += NvTextReplacement(H, G, Code, R) && !R.IsEmpty() ? R : Code; I = End + 1; continue;
            }
        }
        Out.AppendChar(In[I++]);
    }
    return Out;
}

void FNvHud::BindGame(UNvGame* G)
{
    UnbindGame(); Game = G; if (!G) return;
    GNvTextGame = G;
    HMsg = G->OnMessage.AddLambda([this](const FString& Text, int64 Mesg)
    {
        // src: tesscriptfunctions.cpp Cmd_ShowMessage_Execute 0x005b4630: QueueUIMessage(text, 0, icon of the MESG, 0, (float)MESG display time, false): the record's
        // time is the duration, as it is (0 stays 0: the message is dropped as soon as it has faded in). Text with no MESG comes from commands that each pass their
        // own time; the ones read (tesscriptfunctions.cpp 28848, 32724, 40862; actor.cpp 119324) all pass 2.0.
        float Secs = 2.f; FString Icon = Game ? Game->MessageIcon : FString();   // a message with no MESG passes its own icon path (UNvGame::ShowMessage)
        if (Mesg)
        {
            FNvRecord R; FString E; NvForms::FMessage M;
            if (Reader->ReadRecord(Mesg, R, E) && NvForms::NvReadMessage(*Reader, R, M, E))
            {
                Secs = float(M.DisplayTime);
                FNvRecord Ic; if (M.Icon && Reader->ReadRecord(M.Icon, Ic, E)) Icon = NvFieldText(Ic, TEXT("ICON"));   // the MESG's icon form names the picture
            }
        }
        AddMessage(NvExpandTextCodes(*this, Game, Text), 0, Icon, Secs);   // Font::CollectTo 0x00a16ea0: the text's &...; codes (the tutorial key names)
    });
    HQuest = G->OnQuestNotice.AddLambda([this](int64 QuestId, int32 Kind)
    {
        FNvRecord R; FString E; NvForms::FQuest Q;
        if (!Reader->ReadRecord(QuestId, R, E) || !NvForms::NvReadQuest(*Reader, R, Q, E)) return;
        const bool bStart = Kind == 0;
        const FString Title = GameString(bStart ? TEXT("sQuestAddedText") : Kind == 2 ? TEXT("sQuestFailed") : TEXT("sQuestCompletedText"));
        TArray<FString> Lines; Lines.Add(Q.Name);                           // src: QHud::UpdateQuestNotification 0x0077a650: the character tiles spell the quest's name (kind 0 / 1 / 2)
        ShowQuest(Title, Lines, bStart);
    });
}
void FNvHud::UnbindGame()
{
    if (Game) { Game->OnMessage.Remove(HMsg); Game->OnQuestNotice.Remove(HQuest); }
    Game = nullptr;
}

// ---------------------------------------------------------------------------------------------------------------------
// SNvHudWidget: the painter. Draw rules: visible / alpha chain, system colour (own, else parent's), brightness, images at their
// width x height (tile = repeated across the width, cropx = scrolled), text through the game's bitmap fonts with per-line justify.
// ---------------------------------------------------------------------------------------------------------------------
static FNvUnproven U_ImgDraw(TEXT("HUD"), TEXT("image tile zoom with an explicit width / height, rotateangle / rotateaxis, tile natural size when width / height are 0"), TEXT("searched: tileimage.cpp (CalculateNode 0x00a1fd50, ResolveTexturePath 0x00a1f7d0: texture lookup only, scale 1.0), tile3d.cpp, tile.cpp trait table: the size / zoom / rotation arithmetic is not in a readable function; images are drawn at their width x height, or the texture size x zoom when those are 0, with no rotation"));
static FNvUnproven U_Tile3d(TEXT("HUD"), TEXT("nif / 3d tiles (sneak_nif, 3D icons); texatlas combined with tile / cropx; texatlas default sheet when filename is empty"), TEXT("searched: tile3d.cpp, tileimage.cpp: nif tiles not built, not painted. texatlas crops are applied (Tile_GetTextureAtlasInfo 0x00a06dd0) but an atlas image is drawn as a plain crop (no tile / cropx), and the empty-filename fallback to setting g_011f3368 + Interface\\Shared\\empty.dds (tile_ob1_variant.cpp:4670) is not done; .tai u/v read as 0..1 (not checked against a game .tai)"));

class SNvHudWidget : public SLeafWidget
{
public:
    SLATE_BEGIN_ARGS(SNvHudWidget) {}
    SLATE_END_ARGS()
    void Construct(const FArguments&) { SetCanTick(false); }
    FNvHud* Hud = nullptr;
    virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(1280.0, 720.0); }
    virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& Geo, const FSlateRect& Clip, FSlateWindowElementList& Out, int32 LayerId, const FWidgetStyle& Style, bool bParentEnabled) const override;
private:
    struct FCtx { const FGeometry* Geo; FSlateWindowElementList* Out; float Scale, OffX; int32 Layer; FNvHud* Hud; const SNvHudWidget* W; };
    void PaintTile(FCtx& C, FNvTile* T, float PX, float PY, float PAlpha, const FLinearColor& PCol, const FSlateRect* ParentRect) const;
    float PaintString(FCtx& C, const FString& Str, int32 Font, float Z, float Wrap, int32 Just, float X, float Y, const FLinearColor& Col) const;   // returns the height drawn
    void PaintAddons(FCtx& C) const;
    FSlateBrush* TextureBrush(FNvHud& H, const FString& File, FVector2f& Size) const;
    bool AtlasCrop(FNvHud& H, const FString& Def, const FString& Image, FString& OutTex, FBox2f& OutUV) const;
    mutable TMap<FString, TSharedPtr<FSlateBrush>> Brushes;
    mutable TMap<FString, TMap<FString, TPair<FString, FBox2f>>> Atlases;   // .tai file -> image name -> (atlas texture, uv rect)
};

FSlateBrush* SNvHudWidget::TextureBrush(FNvHud& H, const FString& File, FVector2f& Size) const
{
    FString Key = File; Key.ReplaceInline(TEXT("\\"), TEXT("/")); Key.TrimStartAndEndInline(); Key = Key.ToLower();
    if (TSharedPtr<FSlateBrush>* B = Brushes.Find(Key)) { Size = (*B) ? FVector2f((*B)->ImageSize) : FVector2f::ZeroVector; return B->Get(); }
    UTexture2D* Tex = H.Reader ? NvLoadTexture(*H.Reader, TEXT("textures/") + Key) : nullptr;
    if (!Tex) { Brushes.Add(Key, nullptr); Size = FVector2f::ZeroVector; return nullptr; }
    TSharedPtr<FSlateBrush> B = MakeShared<FSlateBrush>();
    B->SetResourceObject(Tex); B->ImageSize = FVector2f(Tex->GetSizeX(), Tex->GetSizeY()); B->DrawAs = ESlateBrushDrawType::Image;
    Brushes.Add(Key, B); Size = B->ImageSize; return B.Get();
}

// texatlas: find an image's crop in a .tai sheet. src: Tile_GetTextureAtlasInfo 0x00a06dd0 (tileimage_decl_variant.cpp:608), called from
// the image render (tile_ob1_variant.cpp:4678) when the tile has texatlas (0xff9). Line = "name atlas.dds, idx, type, u, v, depth, w, h"
// split on " ,\t"; lines starting '#', tab, space or newline are skipped; the atlas texture sits in the .tai's folder; image is matched by
// its name after the last '\'; rect = (u, v) .. (u + w, v + h).
bool SNvHudWidget::AtlasCrop(FNvHud& H, const FString& Def, const FString& Image, FString& OutTex, FBox2f& OutUV) const
{
    FString DefKey = Def; DefKey.ReplaceInline(TEXT("\\"), TEXT("/")); DefKey.TrimStartAndEndInline(); DefKey = DefKey.ToLower();
    TMap<FString, TPair<FString, FBox2f>>* Sheet = Atlases.Find(DefKey);
    if (!Sheet)
    {
        Sheet = &Atlases.Add(DefKey);
        TArray<uint8> Bytes; FString Err;
        if (H.Reader && H.Reader->ReadAsset(TEXT("textures/") + DefKey, Bytes, Err) && Bytes.Num() > 0)
        {
            const FString Text(Bytes.Num(), reinterpret_cast<const ANSICHAR*>(Bytes.GetData()));
            int32 Slash = INDEX_NONE; DefKey.FindLastChar(TEXT('/'), Slash);
            const FString Dir = Slash == INDEX_NONE ? FString() : DefKey.Left(Slash + 1);   // src: 0x00a06dd0 str.Substr(0, find_last_of('\\') + 1)
            TArray<FString> Lines; Text.ParseIntoArrayLines(Lines, false);
            const TCHAR* Delims[] = { TEXT(" "), TEXT(","), TEXT("\t") };
            for (const FString& Line : Lines)
            {
                if (Line.IsEmpty() || Line[0] == TEXT('#') || Line[0] == TEXT('\t') || Line[0] == TEXT(' ') || Line[0] == TEXT('\r')) continue;   // src: 0x00a06dd0
                TArray<FString> Tok; Line.ParseIntoArray(Tok, Delims, 3, true);
                if (Tok.Num() < 9) continue;
                const float U = FCString::Atof(*Tok[4]), V = FCString::Atof(*Tok[5]), UW = FCString::Atof(*Tok[7]), VH = FCString::Atof(*Tok[8]);
                Sheet->Add(Tok[0].ToLower(), TPair<FString, FBox2f>(Dir + Tok[1].ToLower(), FBox2f(FVector2f(U, V), FVector2f(U + UW, V + VH))));
            }
        }
    }
    FString Name = Image; Name.ReplaceInline(TEXT("/"), TEXT("\\")); Name.TrimStartAndEndInline();
    int32 Cut = INDEX_NONE; if (Name.FindLastChar(TEXT('\\'), Cut)) Name = Name.Mid(Cut + 1);
    const TPair<FString, FBox2f>* Hit = Sheet->Find(Name.ToLower());
    if (!Hit) return false;
    OutTex = Hit->Key; OutUV = Hit->Value; return true;
}

void SNvHudWidget::PaintTile(FCtx& C, FNvTile* T, float PX, float PY, float PAlpha, const FLinearColor& PCol, const FSlateRect* ParentRect) const
{
    if (T->GetFloat(NvT::Visible, 1.f) == 0.f) return;
    const float X = PX + T->GetFloat(NvT::X), Y = PY + T->GetFloat(NvT::Y);
    const float A = (C.Hud->bOwnAlpha ? 1.f : PAlpha) * FMath::Clamp(T->GetFloat(NvT::Alpha, 255.f), 0.f, 255.f) / 255.f;
    const float W = T->GetFloat(NvT::Width), H = T->GetFloat(NvT::Height);
    // port: 0x00a04640 RenderTile::Tile_UpdateTile part (flag 8, tile_ob1_variant.cpp:4902-4928): brightness >= 0 (images and text start at 255: TileImage::Init 0x00a1f6e0)
    //   = the system colour x brightness / 255; the colour id is the systemcolor of the first tile up the parents that has one, stopping at a NOGLOW_BRANCH (id 111);
    //   a GLOW_BRANCH (id 110) right under a menu takes its own, else its menu's, else 1. Id 0 (none found: GetColor fails) = the tile's red / green / blue, unscaled.
    const float BrRaw = T->GetFloat(NvT::Brightness, 255.f);
    FLinearColor Base(T->GetFloat(NvT::Red, 255.f) / 255.f, T->GetFloat(NvT::Green, 255.f) / 255.f, T->GetFloat(NvT::Blue, 255.f) / 255.f, 1.f);
    float Br = 1.f;
    if (BrRaw >= 0.f)
    {
        int32 Id = 0; const FNvTile* P = T; bool bGlowRule = false;
        for (; P && !P->Find(NvT::SystemColor) && P->GetFloat(NvT::Id) != 111.f; P = P->Parent)
            if (P->Parent && P->Parent->Parent && !P->Parent->Parent->Parent && P->GetFloat(NvT::Id) == 110.f)
            {
                Id = int32(P->GetFloat(NvT::SystemColor)); if (!Id) Id = int32(P->Parent->GetFloat(NvT::SystemColor)); if (!Id) Id = 1;
                bGlowRule = true; break;
            }
        if (P && !bGlowRule) Id = int32(P->GetFloat(NvT::SystemColor));
        if (Id >= 1 && Id <= 6) { Base = C.Hud->SystemColor(Id); Br = BrRaw / 255.f; }   // SystemColorManager holds ids 1..6 (0x00718c90)
    }
    // LIGHT MATHS (NvWorld.h): a game colour value v is UE linear v^2.2. Taken as linear, Terminal green (33, 231, 121) showed as (101, 245, 184), mint
    // (match: Saved\real-game\reflectron-intro.png text vs Saved\Screenshots\live-6.png). Parents pass the game value (Base) on, so the curve is applied once.
    FLinearColor Col = NvGameLinear(Base.R * Br, Base.G * Br, Base.B * Br); Col.A = A;   // Br is 1 on the red / green / blue path
    auto Geom = [&](float GX, float GY, float GW, float GH) { return C.Geo->ToPaintGeometry(FVector2f(GW, GH), FSlateLayoutTransform(C.Scale, FVector2f(C.OffX + GX * C.Scale, GY * C.Scale))); };
    bool bClip = false;
    if (T->GetFloat(NvT::Clips, 0.f) != 0.f && ParentRect) { C.Out->PushClip(FSlateClippingZone(Geom(ParentRect->Left, ParentRect->Top, ParentRect->Right - ParentRect->Left, ParentRect->Bottom - ParentRect->Top))); bClip = true; }
    if (T->Type == NvT::Image && A > 0.f)
    {
        const FString File = C.Hud->ResolveText(T->GetString(NvT::FileName));
        const FString AtlasDef = C.Hud->ResolveText(T->GetString(NvT::TexAtlas));
        FString AtlasTex; FBox2f AtlasUV(FVector2f(0, 0), FVector2f(1, 1));
        FVector2f TS(0, 0); FSlateBrush* B = nullptr;
        bool bAtlas = !File.IsEmpty() && !AtlasDef.IsEmpty() && AtlasCrop(*C.Hud, AtlasDef, File, AtlasTex, AtlasUV);
        if (bAtlas) { B = TextureBrush(*C.Hud, AtlasTex, TS); bAtlas = B != nullptr; }   // src: tile_ob1_variant.cpp:4678-4683: atlas texture first, the plain file if it did not load
        if (!B && !File.IsEmpty()) B = TextureBrush(*C.Hud, File, TS);
        const float Zoom = T->GetFloat(NvT::Zoom, 100.f) > 0.f ? T->GetFloat(NvT::Zoom, 100.f) / 100.f : 1.f;
        const float DW = W > 0.f ? W : TS.X * Zoom, DH = H > 0.f ? H : TS.Y * Zoom;       // no explicit size: the texture's own size x zoom
        if (DW > 0.f && DH > 0.f)
        {
            if (!B) FSlateDrawElement::MakeBox(*C.Out, C.Layer++, Geom(X, Y, DW, DH), FCoreStyle::Get().GetBrush("WhiteBrush"), ESlateDrawEffect::None, FLinearColor(Col.R, Col.G, Col.B, Col.A * 0.15f));   // UE side, not a game value: a missing texture shows as a faint box so layout stays visible
            else if (bAtlas) { B->SetUVRegion(AtlasUV); FSlateDrawElement::MakeBox(*C.Out, C.Layer++, Geom(X, Y, DW, DH), B, ESlateDrawEffect::None, Col); }   // atlas crop; tile / cropx over an atlas not combined
            else if (T->GetFloat(NvT::TileFlag, 0.f) != 0.f && TS.X > 0.f)                  // tile: repeat the texture across the width
            {
                const float Step = TS.X; float Pen = 0; int32 Guard = 0;
                while (Pen < DW && Guard++ < 400)
                {
                    const float Piece = FMath::Min(Step, DW - Pen);
                    B->SetUVRegion(FBox2f(FVector2f(0, 0), FVector2f(Piece / Step, 1)));
                    FSlateDrawElement::MakeBox(*C.Out, C.Layer++, Geom(X + Pen, Y, Piece, DH), B, ESlateDrawEffect::None, Col);
                    Pen += Piece;
                }
            }
            else if (T->Find(NvT::CropX) && TS.X > 0.f)                                      // cropx: a scrolling window over a wrapping strip (the compass)
            {
                const float U0 = T->GetFloat(NvT::CropX) / TS.X, UW = DW / TS.X;
                const float First = FMath::Min(UW, 1.f - U0);
                B->SetUVRegion(FBox2f(FVector2f(U0, 0), FVector2f(U0 + First, 1)));
                FSlateDrawElement::MakeBox(*C.Out, C.Layer++, Geom(X, Y, DW * First / UW, DH), B, ESlateDrawEffect::None, Col);
                if (First < UW) { B->SetUVRegion(FBox2f(FVector2f(0, 0), FVector2f(UW - First, 1))); FSlateDrawElement::MakeBox(*C.Out, C.Layer++, Geom(X + DW * First / UW, Y, DW * (UW - First) / UW, DH), B, ESlateDrawEffect::None, Col); }
            }
            else { B->SetUVRegion(FBox2f(FVector2f(0, 0), FVector2f(1, 1))); FSlateDrawElement::MakeBox(*C.Out, C.Layer++, Geom(X, Y, DW, DH), B, ESlateDrawEffect::None, Col); }
        }
    }
    else if (T->Type == NvT::Text && A > 0.f)
    {
        const float Z = T->GetFloat(NvT::Zoom, 100.f) > 0.f ? T->GetFloat(NvT::Zoom, 100.f) / 100.f : 1.f;
        PaintString(C, C.Hud->ResolveText(T->GetString(NvT::String)), FMath::Clamp(int32(T->GetFloat(NvT::Font, 1.f)), 1, 8), Z, T->GetFloat(NvT::WrapWidth, 0.f), int32(T->GetFloat(NvT::Justify, 1.f)), X, Y, Col);
    }
    FSlateRect MyRect(X, Y, X + W, Y + H);
    TArray<FNvTile*> Kids = T->Children;
    Kids.StableSort([](const FNvTile& L, const FNvTile& R) { return L.GetFloat(NvT::Depth) < R.GetFloat(NvT::Depth); });
    const FVector2f KidBase = T->ChildBase(FVector2f(PX, PY));   // port: 0x00a04640 Tile_UpdateTile part: only a locus tile moves its children (FNvTile::ScreenPos)
    for (FNvTile* K : Kids) PaintTile(C, K, KidBase.X, KidBase.Y, A, Base, (W > 0.f && H > 0.f) ? &MyRect : ParentRect);
    if (bClip) C.Out->PopClip();
}

// A tile's text: the game font's glyphs, line by line (wrap, justify 1 left / 2 centre / 4 right).
float SNvHudWidget::PaintString(FCtx& C, const FString& Str, int32 Font, float Z, float Wrap, int32 Just, float X, float Y, const FLinearColor& Col) const
{
    const FNvFont* F = FNvFonts::Get().Font(Font);
    if (!F || Str.IsEmpty()) return 0.f;
    auto Geom = [&](float GX, float GY, float GW, float GH) { return C.Geo->ToPaintGeometry(FVector2f(GW, GH), FSlateLayoutTransform(C.Scale, FVector2f(C.OffX + GX * C.Scale, GY * C.Scale))); };
    const FNvTextLayout L = FNvFonts::Get().Layout(Str, Font, Wrap);
    float LineY = Y;
    for (const FNvTextLine& Ln : L.Lines)
    {
        float Pen = X - (Just == 2 ? Ln.Width * Z * 0.5f : Just == 4 ? Ln.Width * Z : 0.f);
        auto Glyph = [&](uint8 Ch)
        {
            const FNvGlyph& G = F->G[Ch]; Pen += G.Lead * Z;
            if (G.Width > 0.f && G.Height > 0.f)
                if (FSlateBrush* B = FNvFonts::Get().Brush(Font, G.Tex))
                {
                    B->SetUVRegion(FBox2f(G.UV[0], G.UV[3]));
                    FSlateDrawElement::MakeBox(*C.Out, C.Layer++, Geom(Pen, LineY + (F->G[32].Top - G.Top) * Z, G.Width * Z, G.Height * Z), B, ESlateDrawEffect::None, Col);
                }
            Pen += (G.Width + (G.Width > 0.f ? G.Spacing : 0.f)) * Z;
        };
        for (int32 I = Ln.Start; I < Ln.End && I < Str.Len(); ++I)
        {
            TCHAR Ch = Str[I]; if (Ch == TEXT('\n') || Ch == TEXT('~')) continue;
            Glyph(Ch < 0x100 ? uint8(Ch == 0x91 || Ch == 0x92 ? '\'' : Ch == 0x93 || Ch == 0x94 ? '"' : Ch) : uint8('?'));
        }
        if (Ln.bHyphen) Glyph('-');
        LineY += (F->Padding + F->Base) * Z;
    }
    return LineY - Y;
}

// Ours, not the game: the pre-order packs' "items added" lines (UNvGame::AddonLines, ShowMessage in NvScriptWorld.cpp) in the top-left
//   corner under the HUD message line, in HUD font 1 and the HUD colour, then a bar "Add-on packs  k / n" while packs are still to come (n = loaded *Pack.esm
//   plugins). The intro never pauses for them. The list fades out over 0.35 s (the HUD message fade, g_fHUDMessageFadeEnd) 5 s after the last pack (UE side).
void SNvHudWidget::PaintAddons(FCtx& C) const
{
    FNvHud& H = *C.Hud;
    if (!H.Game || H.Game->AddonLines.IsEmpty() || !H.Reader) return;
    int32 Total = 0; for (const FString& P : H.Reader->Plugins) Total += P.EndsWith(TEXT("Pack.esm"), ESearchCase::IgnoreCase);
    const int32 Done = H.Game->AddonLines.Num();
    const float A = Done >= Total ? FMath::Clamp(1.f - (H.AddonAge - 5.f) / 0.35f, 0.f, 1.f) : 1.f;
    if (A <= 0.f) return;
    FLinearColor Col = NvGameLinear(NvSystemColor(1).R, NvSystemColor(1).G, NvSystemColor(1).B); Col.A = A * H.Opacity;
    float X = 40.f, Y = 90.f;                                    // UE side: under the HUD message line (tile 26) when it has a place, else near the top-left corner
    if (FNvTile* M = H.Slot(26)) { const FVector2f SP = M->ScreenPos(); X = SP.X; Y = SP.Y + 85.f; }   // below the message frame and icon (ScreenShot00039: +40 overlapped them)
    for (const FString& L : H.Game->AddonLines) Y += PaintString(C, L, 1, 1.f, 0.f, 1, X, Y, Col) + 2.f;
    if (Done < Total)
    {
        const FString Label = FString::Printf(TEXT("Add-on packs %d / %d"), Done, Total);
        const float LH = PaintString(C, Label, 1, 1.f, 0.f, 1, X, Y, Col);
        const float BX = X + FNvFonts::Get().Layout(Label, 1, 0.f).Width + 12.f, BY = Y + LH * 0.35f, BW = 120.f, BH = 8.f;
        auto Geom = [&](float GX, float GY, float GW, float GH) { return C.Geo->ToPaintGeometry(FVector2f(GW, GH), FSlateLayoutTransform(C.Scale, FVector2f(C.OffX + GX * C.Scale, GY * C.Scale))); };
        const FSlateBrush* W = FCoreStyle::Get().GetBrush("WhiteBrush");
        FSlateDrawElement::MakeBox(*C.Out, C.Layer++, Geom(BX, BY, BW, BH), W, ESlateDrawEffect::None, FLinearColor(Col.R, Col.G, Col.B, Col.A * 0.25f));
        FSlateDrawElement::MakeBox(*C.Out, C.Layer++, Geom(BX, BY, BW * Done / FMath::Max(1, Total), BH), W, ESlateDrawEffect::None, Col);
    }
}

int32 SNvHudWidget::OnPaint(const FPaintArgs& Args, const FGeometry& Geo, const FSlateRect& Clip, FSlateWindowElementList& Out, int32 LayerId, const FWidgetStyle& Style, bool bParentEnabled) const
{
    if (!Hud || !Hud->Menu) return LayerId;
    const float VirtH = FMath::Max(1.f, Hud->ScreenH()), VirtW = Hud->ScreenW();
    const FVector2f Size = FVector2f(Geo.GetLocalSize());
    // port: 0x007fba00 FORenderedMenu::Render part (the frustum, forenderedmenu.cpp:1878-1887): a rendered menu's tiles are drawn with an orthographic frustum
    //   left 0, right 1280, bottom 0, top 960 over the whole picture, whatever the window's shape: tile x 0 is the picture's left edge, nothing is centred.
    //   The other menus keep the screen's own width (centred when the widget is not that shape).
    const float Scale = Hud->bRendered ? Size.Y / 960.f : Size.Y / VirtH;
    FCtx C{ &Geo, &Out, Scale, Hud->bRendered ? 0.f : (Size.X - VirtW * Scale) * 0.5f, LayerId, Hud, this };
    PaintTile(C, Hud->Menu, 0.f, 0.f, 1.f, FLinearColor::White, nullptr);
    if (!Hud->bRendered) PaintAddons(C);
    return C.Layer;
}

TSharedRef<SWidget> FNvHud::MakeWidget()
{
    TSharedRef<SNvHudWidget> W = SNew(SNvHudWidget);
    W->Hud = this; Widget = W;
    W->SetVisibility(EVisibility::HitTestInvisible);
    return W;
}
void FNvHud::AddToViewport(UWorld* World)
{
    if (!World || !World->GetGameViewport() || !Menu) return;
    if (!Widget.IsValid()) MakeWidget();
    World->GetGameViewport()->AddViewportWidgetContent(Widget.ToSharedRef(), 10);
}
void FNvHud::RemoveFromViewport()
{
    if (Widget.IsValid() && GEngine && GEngine->GameViewport) GEngine->GameViewport->RemoveViewportWidgetContent(Widget.ToSharedRef());
    Widget.Reset();
}

// ---------------------------------------------------------------------------------------------------------------------
// The "Player" check. Headless: -nullrhi, no UE world, nothing is painted; it prints numbers and trait values only.
// ---------------------------------------------------------------------------------------------------------------------
namespace
{
void DumpTile(FNvHud& H, FString& R, const TCHAR* Label, FNvTile* T)
{
    if (!T) { R += FString::Printf(TEXT("    %-26s (tile not found)\n"), Label); return; }
    R += FString::Printf(TEXT("    %-26s %-22s x %8.1f  y %8.1f  w %8.1f  h %8.1f  visible %g  alpha %g  string '%s'\n"), Label, *T->Name, T->GetFloat(NvT::X), T->GetFloat(NvT::Y), T->GetFloat(NvT::Width), T->GetFloat(NvT::Height),
        T->GetFloat(NvT::Visible, 1.f), T->GetFloat(NvT::Alpha, 255.f), *H.ResolveText(T->GetString(NvT::String)));
}

bool PlayerCheck(UNvGameReader& Reader, const FString& Params, FString& Report)
{
    const double T0 = FPlatformTime::Seconds();
    bool bOk = true;
    Report += TEXT("NV PLAYER CHECK  headless (-nullrhi): no UE world, no player actor, no Slate painting, nothing was drawn or looked at.\n");
    Report += TEXT("It prints the numbers and tile traits the live code would use; whether the actor walks right or the HUD looks right is NOT checked here.\n\n");
    // ---- 0. which HUD parts show (HUDMainMenu_UpdateVisibilityState 0x00771700)
    {
        int32 St = 0; const int32 Free = FNvHud::VisibilityMask(0, 0, 0x1ffff, &St); const int32 Intro = FNvHud::VisibilityMask(0, 0x4f, 0x1ffff), Dialog = FNvHud::VisibilityMask(1009, 0x4f, 0x1ffff), Pause = FNvHud::VisibilityMask(1013, 0, 0x1ffff);
        const int32 NoRoll = FNvHud::VisibilityMask(0, 0x20, 0x1ffff), NameEntry = FNvHud::VisibilityMask(1051, 0x4f, 0x1514), Love = FNvHud::VisibilityMask(1074, 0, 0x1ffff), LoveLocked = FNvHud::VisibilityMask(1074, 0x4f, 0x1ffff);
        Report += FString::Printf(TEXT("HUD visibility masks: free play %05x; movement disabled (the intro: DisablePlayerControls 1 1 1 1 0 0 1) %05x = rad meter, quest text, messages, subtitles, XP only; dialog menu %05x; pause menu %05x; rollover text disabled %05x; name entry (menu 1051: UpdateInterface's default state 4) hides all before it: %05x\n\n"), Free, Intro, Dialog, Pause, NoRoll, NameEntry);
        if (Free != 0x1ffff || Intro != 0x1514 || Dialog != 0x1110 || Pause != 0 || NoRoll != 0x1fdff || NameEntry != 0 || Love != 0 || LoveLocked != 0x1514 || St != 2) bOk = false;
        Report += FString::Printf(TEXT("  Vigor Tester (menu 1074 -> state 19, UpdateInterface 0x0070c4a0): %05x; with movement disabled (-> 12): %05x (no HP / AP either way)\n"), Love, LoveLocked);
    }
    // ---- 1. movement numbers
    FNvRules Rules(Reader);
    const FNvPlayerNumbers P = NvPlayerNumbers(Reader, Rules);
    Report += TEXT("PLAYER NUMBERS (GMST names they came from)\n");
    for (const FString& N : P.Notes) Report += TEXT("  ") + N + TEXT("\n");
    Report += FString::Printf(TEXT("  walk   %.1f units/s = %.1f cm/s   (fMoveBaseSpeed x SpeedMult 100%%)\n  run    %.1f units/s = %.1f cm/s   (walk x fMoveRunMult)\n  sneak  %.1f units/s = %.1f cm/s   (walk x fMoveSneakMult)\n"), P.WalkUnits, P.WalkCm, P.RunUnits, P.RunCm, P.SneakUnits, P.SneakCm);
    Report += FString::Printf(TEXT("  jump   height %.1f units = %.1f cm (fJumpHeightMin x scale), launch speed %.1f cm/s at 980 cm/s2\n"), P.JumpHeightUnits, P.JumpHeightCm, P.JumpSpeedCm);
    Report += FString::Printf(TEXT("  fall   damage = %g x (distance - %g units) ^ %g   (ApplyFallDamage 0x008a62b0); e.g. 400 units -> %.1f\n"), P.FallMult, P.FallMinUnits, P.FallExponent, P.FallMult * FMath::Pow(FMath::Max(0.0, 400.0 - P.FallMinUnits), P.FallExponent));
    Report += FString::Printf(TEXT("  body   stand height %.1f units = %.1f cm, eye height %.1f units = %.1f cm, radius %.1f units = %.1f cm  -> capsule half height %.1f cm\n"), P.StandHeightUnits, P.StandHeightCm, P.EyeHeightUnits, P.EyeHeightCm, P.RadiusUnits, P.RadiusCm, P.HalfHeightCm);
    Report += FString::Printf(TEXT("  camera FOV %.1f degrees; activation pick length %.0f units = %.1f cm; always run by default %s\n"), P.FovDegrees, P.PickLengthUnits, P.PickLengthUnits * NvUnitCm, P.bAlwaysRun ? TEXT("yes") : TEXT("no"));
    if (P.Missing.Num()) Report += TEXT("  MISSING: ") + FString::Join(P.Missing, TEXT(", ")) + TEXT("\n");
    if (P.WalkUnits <= 0 || P.RunUnits <= 0 || P.StandHeightUnits <= 0 || P.FovDegrees <= 0) bOk = false;

    // ---- 2. fonts
    Report += TEXT("\nFONTS (Fallout.ini [Fonts])\n");
    FString FontRep; FNvFonts& Fonts = FNvFonts::Get();
    Fonts.Load(Reader, FontRep);
    Report += FontRep;
    if (!Fonts.Font(7) || !Fonts.Font(8)) { bOk = false; Report += TEXT("  FAIL: the HUD's fonts (7, 8) did not load\n"); }
    if (const FNvFont* F7 = Fonts.Font(7))
    {
        const FNvTextLayout L = Fonts.Layout(TEXT("Test Height"), 7, 0.f), L2 = Fonts.Layout(TEXT("The quick brown fox jumps over the lazy dog"), 7, 200.f);
        Report += FString::Printf(TEXT("  layout check, font 7: \"Test Height\" width %.1f height %.1f lines %d;  42 chars wrapped at 200: width %.1f height %.1f lines %d\n"), L.Width, L.Height, L.LineCount, L2.Width, L2.Height, L2.LineCount);
        (void)F7;
    }

    // ---- 3. the HUD
    Report += TEXT("\nHUD (menus/main/hud_main_menu.xml through FNvMenuSystem, built like HUDMainMenu_Create)\n");
    FNvHud Hud; FString Err;
    if (!Hud.Load(Reader, 1280.f, 720.f, Err)) { Report += TEXT("  HUD LOAD FAILED: ") + Err + TEXT("\n"); return false; }
    {   // the tutorial text codes (Font::CollectTo 0x00a16ea0): our own test line with the run-toggle key code, default key map
        const FString In = TEXT("Run or walk: &sUActnToggleRun;."), Out = NvExpandTextCodes(Hud, nullptr, In);
        Report += FString::Printf(TEXT("  text codes: \"%s\" -> \"%s\"\n"), *In, *Out);
        if (Out.Contains(TEXT("&")) || Out == In) bOk = false;
    }
    Report += FString::Printf(TEXT("  loaded: %d tiles, %d traits, %d unresolved src refs in the menu files read; virtual screen %.0f x %.0f; HUD opacity %.2f; HUD colour (iSystemColorHUDMain) %s, alt %s\n"),
        Hud.Stats.Tiles, Hud.Stats.Traits, Hud.Stats.UnresolvedCount, Hud.ScreenW(), Hud.ScreenH(), Hud.Opacity, *Hud.SystemColor(1).ToFColor(true).ToHex(), *Hud.SystemColor(2).ToFColor(true).ToHex());
    // push the sample state through the same functions the live HUD uses
    Hud.SetHealth(0.75f); Hud.SetActionPoints(0.5f);
    TArray<FNvCompassMark> Marks; { FNvCompassMark M; M.Kind = ENvCompassKind::Marker; M.Pos = FVector(3000, 500, 0); Marks.Add(M); M.Kind = ENvCompassKind::Quest; M.Pos = FVector(3000, -1500, 0); Marks.Add(M); }
    Hud.SetHeading(PI * 0.5f, FVector::ZeroVector, Marks);     // heading 90 degrees
    Hud.SetAmmo(-1, 50, FString(), -1.f, true);     // only the ammo carried is known (U_Ammo)
    FNvPrompt Prompt; Prompt.bShow = true; Prompt.Action = Hud.GameString(TEXT("sTargetTypeTake")); Prompt.Name = TEXT("9mm Pistol"); Prompt.Text = Prompt.Action + TEXT(" ") + Prompt.Name;
    Hud.ShowPrompt(Prompt);
    Hud.AddMessage(TEXT("Sample corner message"));
    Hud.ShowQuest(FString(), { TEXT("Talk to Sunny Smiles") }, true);
    Hud.Tick(0.5f);
    Report += TEXT("  sample pushed: health 75%, AP 50%, compass heading 90 deg (one landmark at 3000,500 and one quest target at 3000,-1500, both in view), ammo total 50, prompt 'Take 9mm Pistol', one corner message, one quest-started banner; then Tick(0.5 s)\n");
    Report += TEXT("  tile traits after that (name, x, y, width, height, visible, string):\n");
    DumpTile(Hud, Report, TEXT("HP meter (1)"), Hud.Slot(1)); DumpTile(Hud, Report, TEXT("HP label (2)"), Hud.Slot(2));
    DumpTile(Hud, Report, TEXT("AP meter (7)"), Hud.Slot(7)); DumpTile(Hud, Report, TEXT("AP label (8)"), Hud.Slot(8));
    DumpTile(Hud, Report, TEXT("ammo count (12)"), Hud.Slot(12)); DumpTile(Hud, Report, TEXT("CND label (9)"), Hud.Slot(9)); DumpTile(Hud, Report, TEXT("CND meter (10)"), Hud.Slot(10));
    DumpTile(Hud, Report, TEXT("compass window (6)"), Hud.Slot(6));
    for (FNvTile* G : { Hud.Slot(3), Hud.Slot(4) }) if (G) for (FNvTile* C : G->Children) if (C->GetFloat(NvT::Visible, 1.f) != 0.f) DumpTile(Hud, Report, G == Hud.Slot(3) ? TEXT("compass marker icon") : TEXT("compass quest icon"), C);
    DumpTile(Hud, Report, TEXT("prompt action (29)"), Hud.Slot(29)); if (Hud.Slot(29)) for (FNvTile* C : Hud.Slot(29)->Children) DumpTile(Hud, Report, TEXT("   its child"), C);
    DumpTile(Hud, Report, TEXT("prompt name (32)"), Hud.Slot(32));
    DumpTile(Hud, Report, TEXT("message text (26)"), Hud.Slot(26)); DumpTile(Hud, Report, TEXT("message icon (25)"), Hud.Slot(25)); DumpTile(Hud, Report, TEXT("message bracket (27)"), Hud.Slot(27));
    if (Hud.Slot(14) && Hud.Slot(14)->Children.Num() > 2) { DumpTile(Hud, Report, TEXT("quest banner title"), Hud.Slot(14)->Children[0]); DumpTile(Hud, Report, TEXT("quest banner char 1"), Hud.Slot(14)->Children[1]); DumpTile(Hud, Report, TEXT("quest banner char 2"), Hud.Slot(14)->Children[2]); }
    DumpTile(Hud, Report, TEXT("crosshair (51)"), Hud.Slot(51)); DumpTile(Hud, Report, TEXT("XP amount (45)"), Hud.Slot(45));
    Hud.AddXp(25, 110, 2); Hud.Tick(0.1f);
    DumpTile(Hud, Report, TEXT("XP amount after +25 XP"), Hud.Slot(45)); DumpTile(Hud, Report, TEXT("XP pointer (47)"), Hud.Slot(47));
    Report += FString::Printf(TEXT("  tile / template / trait names the code looked for and the XML does not have: %d%s\n"), Hud.MissingNames(), Hud.MissingNames() ? TEXT("  <- FAIL") : TEXT(""));
    for (const FString& M : Hud.MissingList()) Report += TEXT("    missing: ") + M + TEXT("\n");
    Report += FString::Printf(TEXT("  game strings (GMST) looked for and found in neither the plugins nor the engine defaults: %d  %s\n"), Hud.MissingTextList().Num(), *FString::Join(Hud.MissingTextList(), TEXT(", ")));
    if (Hud.MissingNames() > 0) bOk = false;
    if (Hud.Slot(1) && Hud.Slot(1)->GetFloat(NvT::Width) <= 0) { bOk = false; Report += TEXT("  FAIL: the health meter has no width\n"); }

    // ---- 4. the activation word for 10 real references in Goodsprings
    Report += TEXT("\nACTIVATION WORD for real references in Goodsprings (one per base type; the word is the sTargetType setting GetTargetType picks)\n");
    TMap<FString, int32> Types; int32 Shown = 0; TArray<int64> Cells;
    for (int64 Id : Reader.ListRecords(TEXT("CELL")))
    {
        FNvRecord R; FString E; if (!Reader.ReadRecord(Id, R, E)) continue;
        if (R.Name.Contains(TEXT("Goodsprings")) || R.EditorId.StartsWith(TEXT("GS")) || R.EditorId.StartsWith(TEXT("Goodsprings"))) Cells.Add(Id);
    }
    Report += FString::Printf(TEXT("  %d Goodsprings cells found\n"), Cells.Num());
    for (int64 CellId : Cells)
    {
        if (Shown >= 30) break;
        for (int64 RefId : Reader.ListCellReferences(CellId))
        {
            if (Shown >= 30) break;
            FNvRecord RR, BR; FString E; NvForms::FRef Fr;
            if (!Reader.ReadRecord(RefId, RR, E) || !NvForms::NvReadRef(Reader, RR, Fr, E) || !Fr.Base || !Reader.ReadRecord(Fr.Base, BR, E)) continue;
            if (Types.Contains(BR.Signature)) continue;
            FNvRefState St; St.Id = RefId; St.Base = Fr.Base; St.BaseSig = BR.Signature; St.bLoaded = true; St.Owner = Fr.Owner; St.bLocked = Fr.HasLock; St.LockLevel = Fr.LockLevel;
            const FNvPrompt Pr = Hud.MakePrompt(RefId, &St);
            Types.Add(BR.Signature, 1);
            Report += FString::Printf(TEXT("  %08llX  %-5s %-34s %s%s%s\n"), RefId, *BR.Signature, *BR.Name, Pr.bShow ? *Pr.Action : TEXT("(no prompt)"), Pr.bAlt ? TEXT("   [colour 2]") : TEXT(""), Pr.bLocked ? TEXT("   [locked]") : TEXT(""));
            ++Shown;
        }
    }
    if (Shown < 5) { bOk = false; Report += TEXT("  FAIL: fewer than 5 distinct base types found\n"); }
    if (Hud.Slot(29) && Hud.Slot(29)->GetFloat(NvT::Width) <= 0.f) { bOk = false; Report += TEXT("  FAIL: the prompt hotrect (tile 29) has no width: the expression engine did not run text_box.xml's width sum\n"); }
    if (!Fonts.Font(4) || !Fonts.Font(5) || !Fonts.Font(6)) { bOk = false; Report += TEXT("  FAIL: fonts 4-6 not loaded; their texture names are longer than the 32-byte field and the game reads them to the NUL (Font::LoadFont 0x00a15320, \"%s\" on the whole-file block)\n"); }

    // ---- 5. every number with its source
    Report += TEXT("\nSOURCES (every number the player and HUD code uses; src = decompile file : function / address, exe data cell, GMST or ini key, or doc)\n");
    static const TCHAR* const Src[] = {
        TEXT("  mouse look            counts x fMouseSensitivity (0.002 rad, ini [Controls], g_011e0a6c arg1 @0x104f7ac) x min(1, FOV / fDefaultWorldFOV (75, g_0120315c)); bInvertYValues default 0 (g_011e0a5c): playercharacter.cpp PlayerCharacter_UpdateHeadingAndLooking 0x009445b0"),
        TEXT("  pitch limit           +-pi/2 (DAT_0108b098 / DAT_01030f38 = -1.5707963 / 1.5707963): same function"),
        TEXT("  legacy input scale    bypassed: the control rotation is set directly, so bEnableLegacyInputScales (yaw x 2.5, pitch x -2.5) never applies"),
        TEXT("  vsync / frame clamp   [Display] iPresentInterval (1, g_011c7628) -> r.VSync; [General] iFPSClamp (0, g_011dee60) used when 0 < v < 200: renderer.cpp NiXAdapaterDesc_GetDeviceCaps 0x004da670, main.cpp:7676"),
        TEXT("  eye height            Camera1st world Z in Characters/_1stPerson/Skeleton.NIF x scale (118 before the model loads): playercharacter.cpp GenerateNiNode 0x0094e1d0 (cameraHeight, PlayerCharacter+0x698), interfacemanager.cpp 0x0070c3b0 / 0x0070bc20"),
        TEXT("  third person          distance fVanityModeWheelDeadMin (75), right fOverShoulderPosX (40), up fOverShoulderPosZ (-10), weight 1 - d / fOverShoulderStartBlendDist: playercharacter.cpp 0x00950110, 18800-18810"),
        TEXT("  walk / run / sneak    SpeedMult x 0.01 x fMoveBaseSpeed, x fMoveSneakMult when sneaking, run x fMoveRunMult: gameplayformulas.cpp 0x00647d10 / 0x00647f00"),
        TEXT("  jump                  height fJumpHeightMin x scale: mobileobject.cpp UpdateControllerScale 0x00930640 (launch speed sqrt(2 g h) with UE gravity: UE side)"),
        TEXT("  fall damage           fJumpFallHeightMult x (distance - fJumpFallHeightMin) ^ fJumpFallHeightExponent: actor.cpp ApplyFallDamage 0x008a62b0"),
        TEXT("  pick                  iActivatePickLength (150, g_011d10d4) from the eye; fuzzy pick bUseFuzzyPicking (1) radius fActivatePickSphereRadius (16): interfacemanager.cpp UpdateActivatePick 0x0070bc20"),
        TEXT("  FOV                   fDefaultFOV (75): blk_00920000 PlayerCharacter reset, SetFOV(fDefaultFOV)"),
        TEXT("  compass               strip scroll (heading / 360) - 0.15; icon angle = degrees (57.2957763671875) x 1.45 (DAT_010734f8), +-70, x = lerp over 2 x (int(width / 2) - 35): hudmainmenu.cpp 0x00779070, 0x00778b80, hudmainmenu_ctx_variant.cpp 698-700"),
        TEXT("  corner message        duration = MESG display time (2.0 when no MESG); fade 0.35 (DAT_01021f44), hold counted after the fade-in: tesscriptfunctions.cpp 0x005b4630, hudmainmenu.cpp 3814-3832, 0x007756e0"),
        TEXT("  quest banner          start per character += fQuestCinematicCharacterFadeInDelay, fade in / out fQuestCinematicCharacterFadeIn / FadeOut, end = start + fQuestCinematicCharacterRemain: hudmainmenu.cpp 0x0077a650, 0x0077c170"),
        TEXT("  activation word       GetTargetType 0x00579280 (type by base form) -> the 20 sTargetType settings by index (reverse of the exe pool order); FURN: MNAM bit 30 sit, bit 31 sleep: tesfurniture.cpp 0x005093f0 / 0x00509420"),
        TEXT("  system colours        &hudmain; 1 .. &system; 6: interfacemanager.cpp 0x00718c90 + AddColor 0x00718ee0 + 0x00719160 (formats &%s;)"),
        TEXT("  menu virtual screen   width: w > h ? w / h x 960 : 1280, height: h > w ? h / w x 1280 : 960 (DAT_0106e7f8, DAT_0106ec38, DAT_0106f2dc): interfacemanager.cpp 0x00715d40 / 0x00715da0; &widescreen; = h / w != 0.75; &xbox; = &xenon; = pad connected (0 here)"),
        TEXT("  expression engine     nested operator groups: LParen 2024 / RParen 2025 with a value stack: tile_ob1_variant_helpers_variant.cpp Value::SetFloat 0x00a09410, tile_ob1_variant.cpp 0x00a033b0"),
        TEXT("  fonts                 a missing font file or texture = not loaded, no fallback; a texture name runs to its NUL, past the 32-byte field (fonts 4-6): font.cpp Font::LoadFont 0x00a15320; tab = 75 - fmod(x, 75): GetStringDimensions 0x00a1b020"),
    };
    for (const TCHAR* L : Src) Report += FString(L) + TEXT("\n");
    { int32 Rows = 0; for (const FNvUnproven::FRow& U : FNvUnproven::All()) if (U.Area == TEXT("Player") || U.Area == TEXT("HUD")) ++Rows;
      Report += FString::Printf(TEXT("  unproven rows registered by the Player and HUD code: %d (Check-Reader.ps1 -Check Unproven prints them)\n"), Rows); }
    Report += TEXT("\nNOT CHECKED HERE: key input, the trace from the camera, the actor and its camera, painting, textures on screen, the real compass strip alignment.\n");
    Report += FString::Printf(TEXT("seconds %.1f\n"), FPlatformTime::Seconds() - T0);
    return bOk;
}
static FNvCheck GPlayerCheck(TEXT("Player"), &PlayerCheck);
}   // namespace
