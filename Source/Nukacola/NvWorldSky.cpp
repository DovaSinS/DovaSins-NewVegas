// NvWorldSky.cpp: the open sky from the worldspace's climate + weather, and the light of an interior cell.
// Ported from the game: sky.cpp (Sky::FillColorBlend 0x0063b630, UpdateColors 0x0063b120, SetColor 0x0063c690, UpdateFog 0x0063bce0, UpdateWeather 0x0063d1d0),
// sun.cpp (SunUpdate::UpdateSun 0x00641830), tesweatherlist.cpp (TESWeatherList::GetRandomWeather 0x005827d0), tesobjectcell.cpp (XCLL / LGTM accessors 0x00544890..0x00544bd0).
// Where UE cannot draw the game's formula (its sky dome shader, its fog shader) the game's inputs are passed through and the mapping is registered as FNvUnproven below.
#include "NvWorld.h"
#include "NvRules.h"
#include "Algo/Reverse.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Engine/TextureCube.h"
#include "GameFramework/PlayerController.h"
#include "Components/PostProcessComponent.h"
#include "Math/RandomStream.h"

using namespace NvForms;

// ================================================================ LIGHT MATHS
// GAME (HDR build; the LDR build differs only by clamps, see below). Shader package files: Data\Shaders\shaderpackage010..019.sdp (HDR set) and 002..009 (LDR set); container = 12-byte header
// (100, count, bytes) then count x { char name[256], u32 size, D3D9 bytecode }. Disassemblies: tools\reference\shaders-disasm\. Source file + defines of each pixel / vertex shader: shadowlightshader.cpp tables
// shaderModel2Defs (SLS2xxx.pso) and shaderEntries (SLS2xxx.vso). A draw's shader index comes from the pass setup (not read here).
//   SLS2000.pso (ADTS.p.hlsl, 1 directional light), package 010:   N  = normalize(2 * (normalmap.rgb - 0.5));  L = max(Ambient + sat(N.Ldir) * LightColor0, 0)      [dp3_sat, mad, max 0]
//                                                                  base = tex.rgb * vertexcolour (Toggles.x > 0);  lit = base * L;  out = lerp(lit, FogColor, fogAmount)  [mad v1.w, cmp Toggles.y]
//   SLS2011 / SLS2031 (ADTS / ADTS10, LIGHTS = 2 / 4): per extra light  sat(N.Ldir_i) * LightColor_i * (1 - sat(|d / R|^2))   [AttenuationMap 128x128, texel = clamp(cx^2 + cy^2), cx = |2u - 1|; SLS2011: 1 - t(x,y) - t(z,0.5);
//                                                      SLS2031: 1 - dp3_sat(d/R, d/R)], the lights are summed, then + Ambient, max 0.  Same curve as ShadowSceneLight::ComputeLightAttenuation 0x00b9bc50 (1 - (d/R)^2).
//   LDR set (package 002..009): mul_sat / add_sat: each light term and the sum are clamped to 1.  HDR set (010..019): no upper clamp, max(., 0) only (a negative light colour subtracts).
//   SLS2017 (specular): + sat(spec x lightcolour x LightData.w), spec = pow(sat(N.H), Toggles.z) x normalmap.a, H = normalize(eye dir + light dir) (SLS2012.vso).
//   Land SLS2100..2147 (LandO): lit = (Ambient + sat(N.L) x LightColor0) x sum_i(w_i x tex_i), N = normalize(sum_i w_i (n_i - 0.5) x 2); w_i come from the vertex (the CPU fills them, base = remainder).
//   Fog (SLS2000.vso): amount = (1 - sat((far - d) / (far - near)))^1.0, d = |clip.xyz|.   Light colour = LIGH colour bytes / 255 x dimmer (FNAM): nid3dshaderconstantmap.cpp mapping 6, TESObjectLIGH::CreateLight 0x0050d810.
//   Colour space: nothing in the decompile sets D3DRS_SRGBWRITEENABLE / D3DSAMP_SRGBTEXTURE (no 'SRGB' anywhere in src\), so textures, colours and the sums are bytes / 255 in one space and the back buffer shows them as they are:
//   a pixel's displayed value v = fog(tex x vc x L). Display value is what is matched below; it is the pre-HDR-chain value (see the HDR row).
// UE (5.9 source on C:\Program Files\Epic Games\UE_5.9\Engine):
//   light with bUseInverseSquaredFalloff = false, falloff exponent 1: UPointLightComponent::ComputeLightBrightness (PointLightComponent.cpp 127-155) adds NO unit factor (the legacy 16 is inside bUseInverseSquaredFalloff);
//     mask = 1 - sat(d^2 / R^2) (DynamicLightingCommon.ush 20-28, DeferredLightingCommon.ush 257-264 + AreaLight.Falloff = 1: CapsuleLightIntegrate.ush 31)  = the game's curve exactly.
//   shading of a white surface: Diffuse_Lambert = BaseColor / PI (BRDF.ush 157-160, ShadingModels.ush 260-262) x Color x mask x N.L,  Color = lin(LightColor) x Intensity (LightComponent.cpp GetColoredLightBrightness 1626-1634).
//   sky light, constant cube map of radiance Lc: SH l=0 term is baked to exactly Lc for a white surface (ReflectionEnvironment.cpp 739-743: Coefficient0 x V[0] = 1/(2 sqrt(pi)) x 2 sqrt(pi) Lc); GrayLightTextureCube = Lc 0.7754.
//   exposure, AEM_Manual, no physical camera: exposure scale = 2^AutoExposureBias x 0.18 / LuminanceMax (PostProcessEyeAdaptation.usf 168-197, .cpp 530-535, 377-390; LuminanceMax = 0.78 / r.EyeAdaptation.LensAttenuation 0.78 = 1)
//     -> bias = log2(1 / 0.18) = 2.4739 gives a scale of exactly 1.  Tone curve off: ToneCurveAmount 0, BlueCorrection 0, ExpandGamut 0 (PostProcessCombineLUTs.usf 158-185); output = scene^(1/2.2) with r.TonemapperGamma 2.2 (PostProcessTonemap.cpp 280-290).
// DERIVATION: displayed(UE) = (albedo_lin x Lue)^(1/2.2); game = albedo_byte x Lg.  A power law makes the product exact: with Lue = Lg^2.2 and albedo_lin = albedo_byte^2.2 both agree (textures are decoded by UE's sRGB curve: see U_LightMaths).
//   point / spot lights: LightFalloffExponent = 2.2 (NvGameGamma): UE mask = (1 - (d/R)^2)^2.2, shown as mask^(1/2.2) = the game's (1 - (d/R)^2): exact.  N.L and sums cannot be fixed this way (U_LightMaths).
//   light colour c (game, 0..1): UE colour = c^2.2 (NvGameLinear), intensity = PI (NvLightPerGame)  -> white wall radiance = N.L x c^2.2 x att^2.2.     sky light: colour = ambient^2.2, intensity = 1 / 0.7754 (NvSkyCubeRadiance) -> radiance = ambient^2.2.

static FNvUnproven U_SkyDome(TEXT("World"), TEXT("sky dome colours (SkyUpper / SkyLower / Horizon)"), TEXT("todo: 0x00b899a0 SkyShader_CreateSkyQuad (the far quad behind the dome, property kind 6, colour not traced) and the underwater branch of 0x006335d0 (all three colours = GetExtraPartList, camera under the water height); SKY.pso Params.y (DAT_011ad87c: 1.0 with HDR, else the image space's value at +0x34, ImageSpaceManager::ApplyCurrentParameterData 0x00b8b440): 1.0 here until the HDR job. Ported: the dome (NvWorldSkyParts.cpp)"));
static FNvUnproven U_SunDisc(TEXT("World"), TEXT("sun disc vs light direction"), TEXT("todo: 0x00641830 UpdateSun: sun.cpp 0x00641830 puts the disc at (x, fSunYExtreme, |fSunXExtreme| - |x|) and lights with (-x, fSunYExtreme, fSunZExtreme): two different directions. Our disc is the sky parts' own quad (NvWorldSkyParts.cpp); UE draws no disc of its own"));
static FNvUnproven U_LightDirConvention(TEXT("World"), TEXT("directional light travels along the rotation's column 0"), TEXT("searched: sun.cpp / bgsdecalmanager.cpp (the game builds the light matrix with SetCol(0, v)); that a Gamebryo NiDirectionalLight shines along column 0 is Gamebryo documentation, not in the decompile. The plugin's GMST fSunXExtreme (+800) puts the sun at +x (east) at sunrise"));
static FNvUnproven U_LightMaths(TEXT("World"), TEXT("light maths: what Lumen still cannot match (the one remaining difference)"), TEXT("derived factors (NvWorldSky.cpp LIGHT MATHS) make a white wall with direct light only show the game shader's value to within the texture-decode gap (sRGB piece-wise decode of the albedo vs the game's plain bytes: 1.7% at 0.5, 23% at 0.1 in display value) and 8-bit light colour rounding. Not matched: (1) Lumen adds indirect bounce light and sky occlusion the game's flat ambient does not have (measured by nothing yet: nobody has looked at a screen), (2) N.L and the sum amb + sat(N.L) x c are formed in gamma space in the game and in linear space in UE: a lit wall shows (amb^2.2 + (c N.L)^2.2)^(1/2.2) instead of amb + c N.L (c x N.L^0.4545 for a single light): equal at N.L = 1 with no ambient, different otherwise (numbers: the check report, section LIGHT MATHS), (3) HDR image-space chain (eye adaptation, bloom, cinematic) is not applied, see the HDR row"));
static FNvUnproven U_FogMap(TEXT("World"), TEXT("fog: game linear fog vs UE exponential height fog"), TEXT("proven (SLS2000.vso, SLS2000.pso): fog amount = sat((d - near) / (far - near)) ^ 1.0 (FogParam = (far, far - near, 1, 1): shadowlightshader.cpp UpdatePlaneFromPoint 0x00b79730 writes power 1.0), colour = lerp(lit, fog colour, amount), d = |clip xyz| of the vertex. UE's fog is 1 - exp(-k d): the least-squares fit k = 1.63 / (far - near) is used (RMS error 0.08, worst 0.20 at far); a UE fog with a linear ramp does not exist. The writer of the fog start/end globals DAT_011f9614/18 from Sky::UpdateFog is not in the decompile (only the water pass writes them: teswater.cpp 10174)"));
static FNvUnproven U_FogLod(TEXT("World"), TEXT("fog far clamp to the camera far plane (no terrain LOD)"), TEXT("sky.cpp UpdateFog end: only when BGSTerrainManager is off; UE has no camera far plane here, distant LOD is not built"));
static FNvUnproven U_InteriorFade(TEXT("World"), TEXT("XCLL directional fade (+0x1c)"), TEXT("searched: every reader of the interior data in tesobjectcell.cpp (accessors 0x00544890..0x00544bd0 read ambient, directional colour, fog, rotation, clip, power) and bgslightingtemplate.cpp (copies / byte-swaps m_fDirectionalFade only): nothing reads it. Kept unused"));
static FNvUnproven U_ListTies(TEXT("World"), TEXT("weather list order among equal chances"), TEXT("LoadWeatherEntries 0x00582940 AddHead()s each row (file order reversed) then Sort(CompareSecondElement 0x00582be0: higher chance first); BSSimpleList::Sort has no body in the decompile, so the order of rows with the same chance is a stable sort of the reversed list here (assumed)"));
static FNvUnproven U_WeatherAccel(TEXT("World"), TEXT("weather transition acceleration callers"), TEXT("searched: index (callers of Sky::SetAcceleration 0x0063e860 from Wait / sleep: none found); Sky::SetAcceleration 0x0063e860 is called by the script command SetWeather (0x005b7590): done (NvSkySetWeather). Wait / sleep callers of SetAcceleration were not found in the decompile (the Wait menu is not wired), fast travel sets Sky flag 0x10 (0x0063e8f0, not signalled by this world)"));
static FNvUnproven U_Hdr(TEXT("World"), TEXT("HDR / eye adaptation / image space values (WTHR HNAM, IMGS, cell image space)"), TEXT("disassembled (shaders-disasm ISHDR*.pso): downsample chain to 1x1, ADAPT = lerp(old, new, 1 - HNAM-eye-speed^dt) then clamp |rgb| to [0.01, upper LUM clamp], BLEND = scene x 0.5 / max(lum, P.x) + bloom x P.x / max(lum, P.x), then cinematic (saturation, tint, contrast, brightness, fade). Not ported: the final blend pass binds 4 textures to a 2-sampler shader and which one holds the luminance is not in the decompile (HDRBlur.p.hlsl source is not shipped), and IMGS HDR field names to HDRParam slots are set in ImageSpaceModifier code that is not in the decompile. UE runs manual exposure (fixed) with bloom, vignette, grain off"));

// GMST by editor id: the plugins' record, else the engine default; Fallback = the default in FalloutNV.exe (data section) when the table has none.
static float SkyGmst(const FNvGmst& G, const TCHAR* Name, float Fallback)
{
    double V = 0; return G.TryGet(Name, V) ? float(V) : Fallback;
}

bool NvLoadSkyData(UNvGameReader& R, int64 WorldId, FNvSkyData& Out, FString& Error)
{
    Out = FNvSkyData(); Error.Empty();
    TSharedPtr<FNvWorldIndex> X = WorldId ? NvGetWorldIndex(R, WorldId) : nullptr;
    if (!X.IsValid() || !X->Climate) { Error = TEXT("worldspace has no climate"); return false; }
    Out.Climate = X->Climate;
    FNvRecord CR; FClimate C; FString E;
    if (!R.ReadRecord(Out.Climate, CR, E) || !NvReadClimate(R, CR, C, E)) { Error = TEXT("climate unreadable: ") + E; return false; }
    Out.ClimateEdid = C.EditorId;
    const FNvGmst G(R);
    Out.ColorExt = SkyGmst(G, TEXT("fDaytimeColorExtension"), 0.5f);          // src: GMST fDaytimeColorExtension (engine default 0x01016248: 0.5)
    Out.SunAlphaTrans = SkyGmst(G, TEXT("fSunAlphaTransTime"), 2.f);      // src: GMST fSunAlphaTransTime (0x010162c0: 2.0)
    Out.SunX = SkyGmst(G, TEXT("fSunXExtreme"), -400.f);            // src: GMST fSunXExtreme (0x0104f34c: -400)
    Out.SunY = SkyGmst(G, TEXT("fSunYExtreme"), 25.f);              // src: GMST fSunYExtreme (0x010181e8: 25)
    Out.SunZ = SkyGmst(G, TEXT("fSunZExtreme"), -100.f);            // src: GMST fSunZExtreme (0x01024100: -100)
    Out.TransMax = SkyGmst(G, TEXT("fWeatherTransMax"), 0.25f);         // src: GMST fWeatherTransMax (0x0101622c: 0.25)
    Out.TransMin = SkyGmst(G, TEXT("fWeatherTransMin"), 0.01f);         // src: GMST fWeatherTransMin (0x01013ea4: 0.01)
    Out.TransAccel = SkyGmst(G, TEXT("fWeatherTransAccel"), 4.f);       // src: GMST fWeatherTransAccel (sky.cpp UpdateWeather 0x0063d1d0: blend = (blend - from) x (1 + it) + from); exe default 0x0101e570: 4.0 (read from FalloutNV.exe .rdata)
    Out.FlashAmbient = SkyGmst(G, TEXT("fWeatherFlashAmbient"), 0.3f);   // src: GMST fWeatherFlashAmbient (sky.cpp UpdateColors 0x0063b120: ambient += fade x it); exe default 0x01017870: 0.3
    Out.FlashDirectional = SkyGmst(G, TEXT("fWeatherFlashDirectional"), 1.f);   // src: GMST fWeatherFlashDirectional (sunlight += fade x it); exe default: fld1 in its initialiser (0x00f58689), also g_011ccccc(.., 1.0f)
    Out.FlashDuration = SkyGmst(G, TEXT("fWeatherFlashDuration"), 0.25f); // src: GMST fWeatherFlashDuration (seconds: fade = 1 - elapsed / (it x 1000 ms), sky.cpp 0x0063e290); exe default 0x0101622c: 0.25
    // TESClimate::GetTransTime / Sky_GetSunriseBegin 0x00595ea0, Sky_GetSunriseEnd 0x00595f50, Sky_GetSunsetBegin 0x00595fc0, Sky_GetSunsetEnd 0x00596030: byte / 6.0 hours
    Out.SunriseBegin = C.SunriseBegin / 6.f; Out.SunriseEnd = C.SunriseEnd / 6.f; Out.SunsetBegin = C.SunsetBegin / 6.f; Out.SunsetEnd = C.SunsetEnd / 6.f;
    Out.ColorBegin = FMath::Max(0.f, Out.SunriseBegin - Out.ColorExt);               // src: sky.cpp Sky::GetBeginSunriseColors 0x0063b9b0
    Out.ColorEnd = FMath::Min(23.99f, Out.SunsetEnd + Out.ColorExt);                 // src: sky.cpp Sky::GetEndSunsetColors 0x0063ba30
    Out.Volatility = C.Volatility;                                                   // src: TESClimate time settings byte 4 (tesclimate.cpp ResetFormData); xEdit TNAM
    Out.Entries = C.Weathers;
    for (const FClimate::FWeatherEntry& W : C.Weathers)
    {
        FNvRecord Wr; FString Ed; if (W.Weather && R.ReadRecord(W.Weather, Wr, E)) Ed = Wr.EditorId;
        Out.Candidates += FString::Printf(TEXT("%s(%08X)=%d%s "), *Ed, uint32(W.Weather), W.Chance, W.Global ? TEXT("+global") : TEXT(""));
    }
    if (Out.Entries.IsEmpty()) { Error = TEXT("climate has no weather"); return false; }
    return true;
}

// ---------------------------------------------------------------- the weather roll
namespace
{
struct FWRow { int64 Weather = 0; uint32 Chance = 0; int64 Global = 0; };

// TESWeatherList::GetRandomWeather 0x005827d0: chance of an entry = its global's value when it has one, else its own number; roll = DialogueRandom() % total; cumulative walk.
int64 Roll(NvScr::FWorld& Script, const TArray<FWRow>& Rows)
{
    auto Chance = [&](const FWRow& R) -> uint32 { if (R.Global) { bool bFound = false; return uint32(Script.GetGlobal(R.Global, bFound)); } return R.Chance; };
    // src: TESWeatherList::LoadWeatherEntries 0x00582940: AddHead() each row (file order reversed), then Sort(CompareSecondElement 0x00582be0) = own chance, highest first (ties: U_ListTies)
    TArray<FWRow> Sorted = Rows; Algo::Reverse(Sorted); Sorted.StableSort([](const FWRow& A, const FWRow& B) { return A.Chance > B.Chance; });
    uint32 Total = 0; for (const FWRow& R : Sorted) Total += Chance(R);
    if (!Total) return 0;
    const uint32 Pick = uint32(Script.Random.GetUnsignedInt()) % Total;
    uint32 Lower = 0;
    for (const FWRow& R : Sorted) { const uint32 C = Chance(R); if (!C) continue; if (Pick >= Lower && Pick < Lower + C) return R.Weather; Lower += C; }
    return 0;
}

bool LoadWeather(UNvGameReader& R, int64 Id, FWeather& Out)
{
    FNvRecord Rec; FString E;
    return Id && R.ReadRecord(Id, Rec, E) && NvReadWeather(R, Rec, Out, E);
}

// the weather data of a region (RDAT type 3): its rows, override flag and priority
bool RegionWeatherData(UNvGameReader& R, int64 RegionId, FRegion& Reg, const FRegionEntry*& Entry)
{
    FNvRecord Rec; FString E; Entry = nullptr;
    if (!R.ReadRecord(RegionId, Rec, E) || !NvReadRegion(R, Rec, Reg, E)) return false;
    for (const FRegionEntry& En : Reg.Entries) if (En.Type == 3) { Entry = &En; break; }
    return true;
}

// even-odd crossing test, polygon of 3 or more points (TESRegionPointList::IsInsideRegion 0x004f8360)
bool Inside(const TArray<FVector2D>& P, double X, double Y)
{
    if (P.Num() < 3) return false;
    bool bIn = false;
    for (int32 i = 0, j = P.Num() - 1; i < P.Num(); j = i++)
        if (((P[i].Y > Y) != (P[j].Y > Y)) && (X < (P[j].X - P[i].X) * (Y - P[i].Y) / (P[j].Y - P[i].Y) + P[i].X)) bIn = !bIn;
    return bIn;
}
}

// PlayerCharacter::SetParentCell region test (0x0094cae0): the first region holding the point is occupied; a later one replaces it when it has weather data and
// (the current one has none, or it overrides and the current does not, or both agree on override and it has the higher priority).
void NvUpdateRegion(UNvGameReader& R, FNvSkyData& D, const TArray<int64>& CellRegions, int64 World, const FVector& Pos, bool bReset)
{
    if (bReset) { D.Occupied = 0; D.bOccHasWeather = false; D.OccPriority = 0; D.bOccOverride = false; }
    for (const int64 Id : CellRegions)
    {
        FRegion Reg; const FRegionEntry* En = nullptr;
        if (!RegionWeatherData(R, Id, Reg, En)) continue;
        if (Reg.Worldspace && World && Reg.Worldspace != World) continue;
        bool bHit = false; for (const FRegion::FArea& A : Reg.Areas) if (Inside(A.Points, Pos.X, Pos.Y)) { bHit = true; break; }
        if (!bHit) continue;
        const bool bHas = En != nullptr, bOvr = En && En->Override;
        const bool bTake = !D.Occupied || (bHas && (!D.bOccHasWeather || (bOvr && !D.bOccOverride) || (bOvr == D.bOccOverride && En->Priority > D.OccPriority)));
        if (bTake && Id != D.Occupied) { D.Occupied = Id; D.bOccHasWeather = bHas; D.bOccOverride = bOvr; D.OccPriority = En ? En->Priority : 0; }
    }
}

// Sky::UpdateWeather 0x0063d1d0
void NvWeatherTick(UNvGameReader& R, NvScr::FWorld& Script, FNvSkyData& D, double Hour)
{
    if (D.Entries.IsEmpty()) return;
    const float H = float(Hour);
    auto Elapsed = [&]() { return H + (H < D.ChangedAt ? 24.f : 0.f) - float(D.ChangedAt); };
    // re-roll: on a reset, with nothing queued, or when the climate's volatility time has passed and no fade is running
    if (D.bReroll || !D.Queued || (Elapsed() > 1.0 + (255 - D.Volatility) * 22 * (1.0 / 255.0) && !D.bPrev))
    {
        TArray<FWRow> Rows; for (const FClimate::FWeatherEntry& E : D.Entries) { FWRow Rw; Rw.Weather = E.Weather; Rw.Chance = uint32(E.Chance); Rw.Global = E.Global; Rows.Add(Rw); }
        D.Queued = Roll(Script, Rows);
        if (!D.Queued) D.Queued = 0x15e;                                       // src: sky.cpp UpdateWeather: GetFormByNumericID(0x15e), the default weather
        D.RegionRoll.Reset();                                                  // every region rolls again (TESRegion::UpdateWeather 0x004f1050)
    }
    int64 P = D.OverrideWeather ? D.OverrideWeather : D.Queued;                 // src: Sky::UpdateWeather 0x0063d1d0: useDefault = no override; p = override else queued
    if (!D.OverrideWeather && D.Occupied && D.bOccHasWeather && !D.bFakeExterior)   // the occupied region's own weather wins (not over a script override, not in sky mode 2: eMode != 2)
    {
        int64* Rolled = D.RegionRoll.Find(D.Occupied);
        if (!Rolled)
        {
            FRegion Reg; const FRegionEntry* En = nullptr; int64 Pick = 0;
            if (RegionWeatherData(R, D.Occupied, Reg, En) && En)
            {
                TArray<FWRow> Rows; for (const FRegionEntry::FWeatherRow& W : En->Weathers) { FWRow Rw; Rw.Weather = W.Weather; Rw.Chance = W.Chance; Rw.Global = W.Global; Rows.Add(Rw); }
                Pick = Roll(Script, Rows);
            }
            Rolled = &D.RegionRoll.Add(D.Occupied, Pick);
        }
        if (*Rolled) P = *Rolled;
    }
    if (P && !D.bPrev && P != D.Weather)
    {
        FWeather Next;
        if (LoadWeather(R, P, Next))
        {
            if (D.bWeather) { D.Prev = D.W; D.bPrev = true; D.PrevWeather = D.Weather; }   // the old weather fades out
            D.W = Next; D.Weather = P; D.WeatherEdid = Next.EditorId; D.bWeather = true; D.ChangedAt = Hour;
        }
    }
    D.bReroll = false;
    if (!D.bWeather) D.Blend = 0.f;
    else if (!D.bPrev) D.Blend = 1.f;
    else D.Blend = Elapsed() / (D.W.TransDelta * (1.f / 255.f) * (D.TransMax - D.TransMin) + D.TransMin);   // TESWeather::GetWeatherData 0x004ed230 (byte 3 = transition delta, hours)
    if (D.bAccel) D.Blend = (D.Blend - D.AccelFrom) * (1.f + D.TransAccel) + D.AccelFrom;               // src: Sky::UpdateWeather 0x0063d1d0 (flag 8)
    if (D.Blend > 1.f) { D.bPrev = false; D.Blend = 1.f; D.bAccel = false; D.AccelFrom = 0.f; }         // SetAcceleration(false) when the fade ends
}

static FLinearColor SkyColor(float R, float G, float B) { return NvGameLinear(R, G, B); }   // LIGHT MATHS: game value v -> UE linear v^2.2

// Script SetWeather (0x005b7590, running sky): queued / override weather, region forgotten, SetAcceleration(1) (0x0063e860: only while a fade runs). Not running = Sky::UpdateFields 0x0063d0e0: at once, no fade.
void NvSkySetWeather(FNvSkyData& D, int64 Weather, bool bOverride, bool bRunning)
{
    if (bOverride) D.OverrideWeather = Weather; else { D.Queued = Weather; if (!bRunning) D.OverrideWeather = 0; }
    D.Occupied = 0; D.bOccHasWeather = false; D.OccPriority = 0; D.bOccOverride = false;       // PlayerCharacter::SetOccupiedRegion(0)
    if (bRunning) { if (D.bPrev && !D.bAccel) { D.bAccel = true; D.AccelFrom = D.Blend; } }
    else { D.bWeather = false; D.bPrev = false; D.bAccel = false; D.AccelFrom = 0.f; D.Blend = 1.f; D.bReroll = false; }   // m_pPreviousWeather = 0, blend 1, SetAcceleration(0)
}
void NvSkyReleaseOverride(FNvSkyData& D) { D.OverrideWeather = 0; }   // Cmd_ReleaseWeatherOverride 0x005b76d0 (Sky override pointer cleared)

// Thunder: the game rolls once per 30 ms per thunder sound of the active weathers (sky.cpp 0x0063d5e0): DialogueRandom % (thunder frequency x number of thunder sounds) == 0 while none is playing, inside the
// weather's thunder fade window; that starts the flash. Flash = 1 - elapsed / fWeatherFlashDuration (0x0063e290), added to the sunlight / ambient colours in NvSkyAt.
void NvFlashTick(NvScr::FWorld& Script, FNvSkyData& D, double Now)
{
    if (D.FlashDuration <= 0.f) { D.Flash = 0.f; return; }
    if (D.Flash > 0.f) { D.Flash = 1.f - float((Now - D.FlashStart) / double(D.FlashDuration)); if (D.Flash < 0.f) D.Flash = 0.f; return; }
    if (!D.bWeather || Now < D.NextThunderCheck) return;
    D.NextThunderCheck = Now + 0.030;                                                           // SkySound::HandleCheckTime(30): 30 ms
    auto Sounds = [](const FWeather& W) { int32 N = 0; for (const FWeather::FSound& S : W.Sounds) if (S.Type == 3) ++N; return N; };
    const int32 N = Sounds(D.W) + (D.bPrev ? Sounds(D.Prev) : 0);
    auto Try = [&](const FWeather& W, bool bCurrent) -> bool
    {
        if (Sounds(W) == 0 || W.ThunderFrequency == 0) return false;
        const uint32 Mod = uint32(W.ThunderFrequency) * uint32(N);
        if (Script.Random.GetUnsignedInt() % Mod != 0) return false;
        float Weight;
        if (bCurrent) { const float Begin = W.ThunderBeginFadeIn * (1.f / 255.f) * 0.999f; Weight = D.Blend < Begin ? 0.f : (D.Blend - Begin) / (1.f - Begin); }     // TESWeather::GetWeatherData(8, 0.999, 0)
        else { const float End = W.ThunderEndFadeOut * (1.f / 255.f) * 0.999f + 0.001f; Weight = D.Blend < End ? 1.f - D.Blend / End : 0.f; }                       // GetWeatherData(9, 1.0, 0.001)
        if (Weight == 0.f) return false;
        D.Flash = Weight; D.FlashStart = Now; return true;
    };
    if (!Try(D.W, true) && D.bPrev) Try(D.Prev, false);
}

// Sky::SetColor_0063c690: sum of four bytes x four weights / 255, clamped to 0..1
static FVector WColorRaw(const FWeather& W, int32 Kind, int32 Time)
{
    const int32 I = Kind * 6 + Time;
    if (!W.Colors.IsValidIndex(I)) return FVector::ZeroVector;
    const uint32 V = W.Colors[I];
    return FVector(V & 0xFF, (V >> 8) & 0xFF, (V >> 16) & 0xFF);
}

void NvSkyAt(const FNvSkyData& D, double Hour, FNvSkyNow& O)
{
    const float H = float(Hour);
    // Sky::FillColorBlend 0x0063b630 (colour columns: 0 sunrise, 1 day, 2 sunset, 3 night, 4 high noon; 12 = Sky::SkyEnvironmentController, noon)
    const float Begin = D.ColorBegin, DayX = D.SunriseEnd, Set = D.SunsetBegin, Night = D.ColorEnd, Noon = 12.f;
    int32 Phase = 1, Next = 1; float Wt = 1.f;
    if (H > Begin && H < DayX)
    {
        Phase = 0; const float Half = (DayX - Begin) * 0.5f, Mid = Begin + Half;
        if (H < Mid) { Wt = 1.f - (Mid - H) / Half; Next = 3; } else { Wt = 1.f - (H - Mid) / Half; Next = 1; }
    }
    else if (H >= DayX && H <= Noon) { Next = 1; Phase = 4; Wt = 1.f - (Noon - H) / (Noon - DayX); }
    else if (Noon <= H && H <= Set) { Next = 4; Phase = 1; Wt = 1.f - (Set - H) / (Set - Noon); }
    else if (H > Set && H < Night)
    {
        Phase = 2; const float Half = (Night - Set) * 0.5f, Mid = Set + Half;
        if (H < Mid) { Wt = 1.f - (Mid - H) / Half; Next = 1; } else { Wt = 1.f - (H - Mid) / Half; Next = 3; }
    }
    else if (H >= Night || H <= Begin) { Next = 3; Phase = 3; Wt = 1.f; }
    // else: "Transition times stored in climate data are invalid": day / day (as the game)
    const float W1 = Wt * D.Blend, W2 = (1.f - Wt) * D.Blend, W3 = Wt * (1.f - D.Blend), W4 = (1.f - Wt) * (1.f - D.Blend);
    // game colour (0..1, gamma space) of one kind; Flash = Sky::SetColor 0x0063c690 with t > 0 (only when no weather is fading out, UpdateColors 0x0063b120): + t on each channel, then clamped to 0..lightning colour (DATA 12..14)
    auto Game = [&](int32 Kind, float Flash)
    {
        FVector C = WColorRaw(D.W, Kind, Phase) * W1 + WColorRaw(D.W, Kind, Next) * W2;
        if (D.bPrev) C += WColorRaw(D.Prev, Kind, Phase) * W3 + WColorRaw(D.Prev, Kind, Next) * W4;
        FLinearColor V(float(C.X / 255.0), float(C.Y / 255.0), float(C.Z / 255.0));
        if (!D.bPrev && Flash > 0.f)
        {
            const float T = FMath::Min(1.f, Flash);
            V.R = FMath::Clamp(V.R + T, 0.f, D.W.LightningColor.R / 255.f); V.G = FMath::Clamp(V.G + T, 0.f, D.W.LightningColor.G / 255.f); V.B = FMath::Clamp(V.B + T, 0.f, D.W.LightningColor.B / 255.f);
        }
        else { V.R = FMath::Clamp(V.R, 0.f, 1.f); V.G = FMath::Clamp(V.G, 0.f, 1.f); V.B = FMath::Clamp(V.B, 0.f, 1.f); }
        return V;
    };
    auto Blend = [&](int32 Kind, float Flash = 0.f) { const FLinearColor V = Game(Kind, Flash); return SkyColor(V.R, V.G, V.B); };
    O.SkyUpper = Blend(WcSkyUpper); O.SkyLower = Blend(WcSkyLower); O.Horizon = Blend(WcHorizon); O.Fog = Blend(WcFog);
    O.Flash = D.Flash; O.bThunder = D.W.ThunderFrequency > 0;
    O.AmbientGame = Game(WcAmbient, D.Flash * D.FlashAmbient); O.SunlightGame = Game(WcSunlight, D.Flash * D.FlashDirectional); O.FogGame = Game(WcFog, 0.f);
    O.Ambient = SkyColor(O.AmbientGame.R, O.AmbientGame.G, O.AmbientGame.B); O.Sunlight = SkyColor(O.SunlightGame.R, O.SunlightGame.G, O.SunlightGame.B); O.Sun = Blend(WcSun);

    // fog (Sky::UpdateFog 0x0063bce0): day share by the same hours, near / far / power day and night, blended with the weather it fades from
    float Day = 0.f;
    if (H > Begin && H < DayX) Day = (H - Begin) / (DayX - Begin);
    else if (H >= DayX && H <= Set) Day = 1.f;
    else if (H > Set && H < Night) Day = (Night - H) / (Night - Set);
    const float NightW = 1.f - Day;
    auto Fog = [&](const FWeather& W, int32 DayIdx, int32 NightIdx) { const TArray<float>& F = W.FogDistances; return (F.IsValidIndex(DayIdx) ? F[DayIdx] : 0.f) * Day + (F.IsValidIndex(NightIdx) ? F[NightIdx] : 0.f) * NightW; };
    O.FogNear = Fog(D.W, 0, 2); O.FogFar = Fog(D.W, 1, 3); O.FogPower = Fog(D.W, 4, 5);
    if (D.bPrev)
    {
        O.FogNear = O.FogNear * D.Blend + (1.f - D.Blend) * Fog(D.Prev, 0, 2); O.FogFar = O.FogFar * D.Blend + (1.f - D.Blend) * Fog(D.Prev, 1, 3); O.FogPower = O.FogPower * D.Blend + (1.f - D.Blend) * Fog(D.Prev, 4, 5);
    }

    // sun (SunUpdate::UpdateSun 0x00641830, modes 2 / 3): the path between the middles of the climate's sunrise and sunset spans, widened by fSunAlphaTransTime / 2
    const float RiseMid = (D.SunriseEnd + D.SunriseBegin) * 0.5f, SetMid = (D.SunsetEnd + D.SunsetBegin) * 0.5f, HalfTrans = D.SunAlphaTrans * 0.5f;   // src: sun.cpp 0x00641830 (DAT_01011588 = 0.5)
    const float InB = RiseMid - HalfTrans, InE = RiseMid + HalfTrans, OutB = SetMid - HalfTrans, OutE = SetMid + HalfTrans;
    float Disc = 1.f;
    if (!(InB <= H && H <= OutE)) Disc = 0.f;
    else if (InB < H && H < InE) Disc = (H - InB) / (InE - InB);
    else if (OutB < H && H < OutE) Disc = 1.f - (H - OutB) / (OutE - OutB);
    O.DiscAlpha = Disc;
    float X = 0.f;
    if (InB < H && H < OutE) { const float T = (H - InB) / (OutE - InB); X = (1.f - 2.f * T) * D.SunX; }
    else if (H >= OutE) { const float T = (H - OutE) / (24.f - (OutE - InB)); X = (2.f * T - 1.f) * D.SunX; }
    else if (H <= InB) { const float T = (24.f - OutE + H) / (24.f - (OutE - InB)); X = (2.f * T - 1.f) * D.SunX; }
    O.SunPos = FVector(X, D.SunY, FMath::Abs(D.SunX) - FMath::Abs(X));
    O.LightDir = FVector(-X, D.SunY, D.SunZ).GetSafeNormal();
}

// ---------------------------------------------------------------- UE side

void ANvWorld::SetupSky()
{
    USceneComponent* Root = GetRootComponent();
    auto Place = [&](USceneComponent* C) { C->SetupAttachment(Root); C->SetAbsolute(true, true, true); C->RegisterComponent(); };
    Sun = NewObject<UDirectionalLightComponent>(this, TEXT("NvSun"));
    Sun->SetMobility(EComponentMobility::Movable); Sun->SetAtmosphereSunLight(false); Sun->SetIntensity(NvLightPerGame); Place(Sun);   // no UE atmosphere: the sky is the game's dome (NvWorldSkyParts.cpp, Atmosphere::SetAtmosphere 0x00633260)                         // lux per 1.0 of game colour: LIGHT MATHS
    Side = NewObject<UDirectionalLightComponent>(this, TEXT("NvSide"));
    Side->SetMobility(EComponentMobility::Movable); Side->SetAtmosphereSunLight(false); Side->SetIntensity(0.f); Side->SetVisibility(false); Place(Side);
    // ambient: the game adds one colour to everything (sun.cpp SetAmbientColor); a sky light on a constant grey cube map of radiance NvSkyCubeRadiance, tinted by that colour, intensity 1 / NvSkyCubeRadiance (LIGHT MATHS)
    SkyLight = NewObject<USkyLightComponent>(this, TEXT("NvSkyLight"));
    SkyLight->SetMobility(EComponentMobility::Movable); SkyLight->SourceType = SLS_SpecifiedCubemap; SkyLight->bLowerHemisphereIsBlack = false;   // radiance of the cube map = NvSkyCubeRadiance, undone by the intensity below
    SkyLight->Cubemap = LoadObject<UTextureCube>(nullptr, TEXT("/Engine/EngineResources/GrayLightTextureCube.GrayLightTextureCube"));
    Place(SkyLight);
    Fog = NewObject<UExponentialHeightFogComponent>(this, TEXT("NvFog"));
    Fog->SetFogDensity(0.f); Fog->SetFogHeightFalloff(0.0001f); Place(Fog);                 // UE side: nearly flat fog (the game's fog has no height term)
    // exposure and tone curve fixed so that the derived light factors hold (LIGHT MATHS): manual exposure scale 1, no tone curve, no bloom / vignette / grain / fringe / flare (the game's HDR chain: U_Hdr)
    Post = NewObject<UPostProcessComponent>(this, TEXT("NvPost"));
    Post->bUnbound = true; Post->BlendWeight = 1.f; Post->Priority = 100.f;
    FPostProcessSettings& P = Post->Settings;
    P.bOverride_AutoExposureMethod = true; P.AutoExposureMethod = EAutoExposureMethod::AEM_Manual;
    P.bOverride_AutoExposureApplyPhysicalCameraExposure = true; P.AutoExposureApplyPhysicalCameraExposure = false;
    P.bOverride_AutoExposureBias = true; P.AutoExposureBias = FMath::Log2(1.f / 0.18f);          // scale = 2^bias x 0.18 / LuminanceMax(1) = 1
    P.bOverride_ToneCurveAmount = true; P.ToneCurveAmount = 0.f;
    P.bOverride_BlueCorrection = true; P.BlueCorrection = 0.f;
    P.bOverride_ExpandGamut = true; P.ExpandGamut = 0.f;
    P.bOverride_BloomIntensity = true; P.BloomIntensity = 0.f;
    P.bOverride_VignetteIntensity = true; P.VignetteIntensity = 0.f;
    P.bOverride_FilmGrainIntensity = true; P.FilmGrainIntensity = 0.f;
    P.bOverride_SceneFringeIntensity = true; P.SceneFringeIntensity = 0.f;
    P.bOverride_LensFlareIntensity = true; P.LensFlareIntensity = 0.f;
    Place(Post);
}

// game axes -> UE axes: y mirrored
static FVector NvDirToUE(const FVector& D) { return FVector(D.X, -D.Y, D.Z); }

static void ApplyFog(UExponentialHeightFogComponent* Fog, const FLinearColor& Colour, float NearUnits, float FarUnits)
{
    const float Near = FMath::Max(NearUnits, 0.f) * float(NvUnitCm), Far = FMath::Max(FarUnits * float(NvUnitCm), Near + 1.f);
    Fog->SetFogInscatteringColor(Colour); Fog->SetStartDistance(Near);
    Fog->SetFogDensity(1.63f / (Far - Near) * 1000.f);                                        // UE density is per 1/1000 cm; k = 1.63 = least-squares fit of 1 - exp(-k x) to the game's linear ramp x on 0..1 (U_FogMap)
    Fog->SetFogMaxOpacity(1.f);
}

void ANvWorld::UpdateSky(float)
{
    if (!Sun || !Game || SkyMode() == 1) return;
    if (!bSkyData) return;
    SkyData.bFakeExterior = SkyMode() == 2;
    const double Now = FPlatformTime::Seconds();
    if (Game->PlayerCell && Now >= RegionCheckAt)                                           // the player's region among its cell's regions (twice a second: UE side poll rate)
    {
        RegionCheckAt = Now + 0.5;
        const bool bNewCell = Game->PlayerCell != RegionsCell;
        if (bNewCell)
        {
            RegionsCell = Game->PlayerCell; PlayerRegions.Reset();
            FNvRecord Rec; FString E; FCell Cell;
            if (Reader->ReadRecord(RegionsCell, Rec, E) && NvReadCell(*Reader, Rec, Cell, E)) PlayerRegions = Cell.Regions;
        }
        NvUpdateRegion(*Reader, SkyData, PlayerRegions, CurWorld, Game->Player().Pos, bNewCell);
    }
    NvWeatherTick(*Reader, Game->Script, SkyData, Game->GameHour);
    { extern float NvWeatherFlashNow(const ANvWorld&); SkyData.Flash = NvWeatherFlashNow(*this); }   // one thunder roll for sound and flash: NvWorldSkyParts.cpp (Sky::UpdateSound 0x0063d5e0 sets m_fWeatherFade when the thunder sound starts)
    if (!SkyData.bWeather) return;
    NvSkyAt(SkyData, Game->GameHour, SkyNow);
    const FNvSkyNow& S = SkyNow;
    Sun->SetWorldRotation(NvDirToUE(S.LightDir).Rotation());
    Sun->SetLightColor(S.Sunlight); Sun->SetIntensity(NvLightPerGame);
    SkyLight->SetLightColor(S.Ambient); SkyLight->SetIntensity(1.f / NvSkyCubeRadiance);
    ApplyFog(Fog, S.Fog, S.FogNear, S.FogFar);
}

// XCLL (+ LGTM template, resolved in NvBuildCellData) is what an interior is lit by: Sky mode 1 (Sky::UpdateColors 0x0063b120, SunUpdate::UpdateSun 0x00641830, Sky::UpdateFog 0x0063bce0)
void ANvWorld::ApplyInterior(const FNvCellData* C)
{
    if (!Sun) return;
    if (!C)                                           // back outside
    {
        InteriorFar = 0;
        Sun->SetVisibility(true); Side->SetVisibility(false);
        return;
    }
    Sun->SetVisibility(false);
    const FCellLighting L = C->bLighting ? C->Lighting : FCellLighting();                   // no XCLL: the accessors return 0 (black), fog far 163840
    auto Col = [](const FColor& K) { return SkyColor(K.R / 255.f, K.G / 255.f, K.B / 255.f); };
    Side->SetVisibility(C->bLighting); Side->SetLightColor(Col(L.Directional)); Side->SetIntensity(NvLightPerGame);
    // direction = column 0 of Rz(XY) * Ry(Z): (cosXY cosZ, -sinXY cosZ, sinZ), degrees (sun.cpp: MakeZRotation / MakeYRotation x 0.0174532925 = DAT_01023128)
    const double Xy = FMath::DegreesToRadians(double(L.DirectionalRotXY)), Z = FMath::DegreesToRadians(double(L.DirectionalRotZ));
    Side->SetWorldRotation(NvDirToUE(FVector(FMath::Cos(Xy) * FMath::Cos(Z), -FMath::Sin(Xy) * FMath::Cos(Z), FMath::Sin(Z))).Rotation());
    SkyLight->SetLightColor(Col(L.Ambient)); SkyLight->SetIntensity(1.f / NvSkyCubeRadiance);
    // far plane: SceneGraph_GetFarDistance 0x008786b0 (sky mode 1): the fog clip distance when 0 < it <= 353840 (DAT_010c26d8), else 353840
    InteriorFar = (C->bLighting && L.FogClip > 0.f && L.FogClip <= 353840.f) ? L.FogClip : 353840.f;
    // fog: far valid in (0, 163840] else 163840; near valid in (0, far] else far * 0.17 (sky.cpp UpdateFog 0x0063bce0: DAT_010317c4 = 163840, DAT_0104ee90 = 0.17)
    float Far = C->bLighting ? L.FogFar : 0.f; if (Far <= 0.f || Far > 163840.f) Far = 163840.f;
    float Near = C->bLighting ? L.FogNear : 0.f; if (Near <= 0.f || Near > Far) Near = Far * 0.17f;
    ApplyFog(Fog, Col(L.Fog), Near, Far);
}
