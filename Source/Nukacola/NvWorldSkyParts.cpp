// NvWorldSkyParts.cpp: the things in the sky: clouds, stars, Masser and Secunda, sun disc and glare, rain / snow, thunder events, wind.
// Ported from the game (fnv_decomp\src\fallout_shared\sky): clouds.cpp Clouds::Update 0x00634110 / Initialize 0x00633ed0, stars.cpp Stars::Update 0x00640020 / LoadGeometry 0x0063fdb0,
// moon.cpp Moon::Moon 0x00634a70 / Update 0x00636020 / GetMoonVisibility 0x006366d0 / IsMoonVisible 0x006368f0, moon_ctx_variant.cpp Moon::Initialize 0x00634e20,
// sun.cpp SunUpdate::UpdateSun 0x00641830 / Sun::Init 0x00640810, sky.cpp Sky::UpdateWind 0x0063c490 / UpdateColors 0x0063b120 / UpdateSound 0x0063d5e0 / HandleClimateChange 0x0063ca20,
// precipitation.cpp + staging/blk_00620000_od.cpp Precipitation::Update 0x00636ed0 / CreateParticleShape 0x00637890, tesweather.cpp TESWeather::LoadForm 0x00580990.
// The data half (anonymous namespace, no UE objects) runs in the headless check "SkyParts"; the UE half (FSkyParts, a world part) draws it with plain translucent quads / meshes (UE side, labelled).
//
// Public accessors (declare extern-style where needed; no header is owned here):
//   FVector NvWindNow(const ANvWorld& W);          // game axes: (dir.x, dir.y, 0) * magnitude, magnitude 0..1 (Sky::UpdateWind 0x0063c490), direction constant (0, 1)
//   float   NvWeatherFlashNow(const ANvWorld& W);  // Sky::m_fWeatherFade: 1 right after a thunder sound starts, falling to 0 over fWeatherFlashDuration (sky.cpp Update_0063ac70); 0 when none
#include "NvWorld.h"
#include "NvRules.h"
#include "NifFile.h"
#include "StaticMeshAttributes.h"
#include "MeshDescription.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Engine/Texture2D.h"
#include "Components/StaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Camera/PlayerCameraManager.h"
#include "GameFramework/PlayerController.h"
#include "CollisionQueryParams.h"
#if WITH_EDITOR
#include "Materials/Material.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionAdd.h"
#include "Materials/MaterialExpressionLinearInterpolate.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionComponentMask.h"
#include "Materials/MaterialExpressionVertexColor.h"
#endif

using namespace NvForms;

// ---------------------------------------------------------------- what is not proven (each is OFF or a labelled UE stand-in)
static FNvUnproven U_SpUnitScale(TEXT("SkyParts"), TEXT("sky distance"), TEXT("sky objects keep the game's own sky-space numbers (sun 283..400 units, moon 512 units, nif domes as stored); the game draws them camera-relative through the sky shader (skyshader.cpp SkyShader_SetupGeometryConstants 0x00b89d80, depth not in the decompile). UE side: all sky-space lengths x NvSkyScale (1000) around the camera, translucent, depth tested, fog off; the star dome (radius 16 in Stars.nif) is scaled to the cloud dome's radius (500) so it is not nearer than the clouds"));
static FNvUnproven U_SpBlend(TEXT("SkyParts"), TEXT("blend modes of the sun disc and sun glare"), TEXT("Sun::Init 0x00640810 gives them no NiAlphaProperty and skyshader.cpp InitPasses 0x00b887c0 sets pass blend states without saying which pass draws the sun; HLSL not in the decompile. Proven elsewhere: cloud layers = the nif's alpha property 0x10ED (src alpha / inv src alpha), stars = 0x1001 (one / one), moon = src alpha / one (moon_ctx_variant.cpp). UE side: sun disc alpha blended, glare additive"));
// Cloud scroll, proven: the layer offset (DAT_011ff8b4[layer], Clouds::Update 0x00634110) is the vertex constant TexCoordYOff; the shader adds it to the texture V only.
// src: bsshader/skyshader.cpp 2244 (constant = DAT_011ff8b4[property->index]); SKYCLOUDS.vso "add r0.y, v1.y, c12<TexCoordYOff>.x; mov r0.x, v1.x" (tools/reference/shaders-disasm/shaderpackage010.txt). 1.0 = one texture repeat.
static FNvUnproven U_SpCloudSpeed(TEXT("SkyParts"), TEXT("TESWeather::GetCloudLayerSpeed(i, max, min)"), TEXT("declared in TESWeather.h and called with (i, fWeatherCloudSpeedMax, 0) but its body is not in the decompile; assumed the same maths as GetWeatherData 0x004ed230 (byte / 255 * (max - min) + min)"));
static FNvUnproven U_SpCloudAlpha(TEXT("SkyParts"), TEXT("cloud layer opacity"), TEXT("the cloud colour is (r, g, b, 1) (Clouds::Update); the shader's use of the texture alpha is HLSL, not in the decompile. UE side: the texture's own alpha, or 1 when the file has none"));
static FNvUnproven U_SpStarsRot(TEXT("SkyParts"), TEXT("stars rotation sign"), TEXT("searched: index (the turn sign of NiNode SetLocalRotation in 0x00640020 Stars::Update); Stars::Update 0x00640020: NiNode SetLocalRotation(angle, axis) with angle = fmod(days + hour / 24, fStarsRotateDays) * 2 pi / fStarsRotateDays about (fStarsRotateX/Y/ZAxis normalised) (proven); the sign convention of that call is not in the decompile. UE side: positive turn about game +Z"));
static FNvUnproven U_SpMoonShadow(TEXT("SkyParts"), TEXT("moon shadow disc (Textures\\Sky\\MoonShadow.dds: hides the stars behind the moon)"), TEXT("Moon::Update draws it in the sky's own upper colour; UE draws its own sky atmosphere, so a disc in the game's colour would show as a wrong patch. Not drawn"));
static FNvUnproven U_SpMoonNew(TEXT("SkyParts"), TEXT("moon phase when the climate's phase length is 0"), TEXT("TESClimate_GetMoonPhaseDays 0x00636980 returns 0, IsMoonVisible 0x006368f0 then never sets a phase (DAT_011cca80 keeps its start value, a runtime variable). UE side: phase 0 (full)"));
static FNvUnproven U_SpSunHdr(TEXT("SkyParts"), TEXT("sun glare texture variant (HDR flag DAT_011f941e)"), TEXT("sky.cpp HandleClimateChange swaps Sky\\SunGlare.dds for Textures\\Sky\\SunGlareNonHDR.dds when DAT_011f941e is 0; that flag's value is a runtime setting. UE side: the climate's own glare texture is used as it is"));
static FNvUnproven U_SpSunOcclusion(TEXT("SkyParts"), TEXT("sun occlusion percent"), TEXT("Sun::Sun_GetSunOcclusionPercent (sun.cpp, 0x00641830 uses it: scale = pow(1 - percent, 2), glare shrinks at fSunReduceGlareSpeed) is a GPU occlusion query on the sun, its body is not in the decompile. UE side: 5 line traces from the camera across the disc, percent = blocked / 5"));
static FNvUnproven U_SpUnderwater(TEXT("SkyParts"), TEXT("sun glare / rain hidden under water"), TEXT("sun.cpp and Precipitation::Update test TESWaterSystem_GetPlayerUnderwater / camera below the water height; this world does not signal being underwater to the sky parts. Not applied"));
static FNvUnproven U_SpRainBody(TEXT("SkyParts"), TEXT("rain / snow particle motion and drawing"), TEXT("CreateParticleShape 0x00637890 (proven): count = emitter birth rate x emitter ScaleMult, start in the emitter box, direction (sin d cos p, sin d sin p, cos d) x (Base + BaseVar (rand - 0.5)), quad half size = emitter radius; motion / wrap / quad turning are the vertex shader (precipitationshader.cpp constants: eye pos, velocity, min, max, params, cam up; HLSL not in the decompile). UE side: ScaleMult taken as the emitter's life span, each drop moves along its velocity over that life and wraps round the camera in the emitter box, camera-facing quads, tinted by the sky's ambient colour (the shader's 'ambient color' constant)"));
static FNvUnproven U_SpRainRoot(TEXT("SkyParts"), TEXT("rain volume position"), TEXT("todo: 0x00636bb0 Precipitation::InitParent: Precipitation::InitParent 0x00636bb0 attaches the particles to TESMain_GetWeatherRoot; its position is not in the decompile, and the game's local7 = XA * v30 (transform with translation applied to a direction) is not reproduced. UE side: the nif's emitter position taken relative to the camera, rotation only"));
static FNvUnproven U_SpThunderPlay(TEXT("SkyParts"), TEXT("thunder: 'not playing' test, volume"), TEXT("todo: 0x0063d5e0 Sky::UpdateSound: UpdateSound 0x0063d5e0 rolls only while the thunder sound handle is not playing and plays it at the weight below as its volume; UNvGame::OnSound carries neither. UE side: no new thunder for a fixed 8 s after one starts (NvThunderQuiet), volume not passed"));
static FNvUnproven U_SpAmbientSounds(TEXT("SkyParts"), TEXT("weather ambient loops (WTHR SNAM types 0 default, 1 precipitation, 2 wind)"), TEXT("todo: 0x0063d5e0 Sky::UpdateSound: sky.cpp UpdateSound plays them with a weight per blend; not built here (only thunder, type 3, was asked for)"));
static FNvUnproven U_SpWindDir(TEXT("SkyParts"), TEXT("wind direction"), TEXT("Sky::UpdateWind 0x0063c490 passes the two values DAT_011a9b50 / DAT_011a9b54 (FalloutNV.exe data section: 0.0, 1.0) to BSShaderManager_SetWindDirection; nothing in the decompile writes them, so the direction is the constant (0, 1)"));

// ---------------------------------------------------------------- the data half
namespace
{
constexpr float NvSkyScale = 1000.f;      // UE side (U_SpUnitScale)
constexpr double NvThunderQuiet = 8.0;    // UE side seconds (U_SpThunderPlay)

float SkyGm(const FNvGmst& G, const TCHAR* Name, float Fallback) { double V = 0; return G.TryGet(Name, V) ? float(V) : Fallback; }

struct FMoonCfg { const TCHAR* Name; float FadeStart, FadeEnd, EarlyFade, Speed, ZOffset; int32 Size; };

struct FCfg
{
    float CloudSpeedMax = 0.1f;                       // src: GMST fWeatherCloudSpeedMax (exe default 0x101e2bc: 0.1)
    float StarsDays = 4.f; FVector StarsAxis = FVector(0, 0, 1);   // src: GMST fStarsRotateDays (0x101e570: 4.0), fStarsRotateX/Y/ZAxis (global_object_initializers.cpp g_011ccdc4 / g_011cce30 / g_011ccddc: 0, 0, 1)
    FMoonCfg Moon[2] = {                              // src: sky.cpp HandleClimateChange 0x0063ca20 -> Moon::Moon 0x00634a70 (fadeStart, fadeEnd, shadowEarlyFade, speed, zOffset, size)
        { TEXT("Masser"), 55.f, 45.f, 0.5f, 0.25f, 35.f, 94 },     // src: GMST fMasserAngleFadeStart 55 (0x102edc0), fMasserAngleFadeEnd 45 (0x1022420), fMasserAngleShadowEarlyFade 0.5 (0x1016248), fMasserSpeed 0.25 (0x101622c), fMasserZOffset 35 (0x104ef40), iMasserSize 94 (global_object_initializers2.cpp g_011ccc18)
        { TEXT("Secunda"), 55.f, 40.f, 0.5f, 0.3f, 50.f, 40 } };   // src: GMST fSecundaAngleFadeStart 55 (0x102edc0), fSecundaAngleFadeEnd 40 (0x104ef80), fSecundaAngleShadowEarlyFade 0.5, fSecundaSpeed 0.3 (0x1017870), fSecundaZOffset 50 (0x101b268), iSecundaSize 40 (g_011cccec)
    float SunBase = 250.f, SunGlare = 350.f;          // src: GMST fSunBaseSize:Weather 250 (0x101b2d0), fSunGlareSize:Weather 350 (0x104f3a0) (sun.cpp Init 0x00640810 quad half sizes)
    float GlareMin = 0.25f, GlareSpeed = 4.f;         // src: GMST fSunMinimumGlareScale 0.25 (0x101622c), fSunReduceGlareSpeed 4.0 (0x101e570) (sun.cpp 0x00641830)
    float FlashSeconds = 0.25f;                       // src: GMST fWeatherFlashDuration 0.25 (0x101622c) (sky.cpp Update_0063ac70)
};

FCfg LoadCfg(UNvGameReader& R)
{
    FCfg C; const FNvGmst G(R);
    C.CloudSpeedMax = SkyGm(G, TEXT("fWeatherCloudSpeedMax"), C.CloudSpeedMax);
    C.StarsDays = SkyGm(G, TEXT("fStarsRotateDays"), C.StarsDays);
    C.StarsAxis = FVector(SkyGm(G, TEXT("fStarsRotateXAxis"), 0.f), SkyGm(G, TEXT("fStarsRotateYAxis"), 0.f), SkyGm(G, TEXT("fStarsRotateZAxis"), 1.f));
    static const TCHAR* Pre[2] = { TEXT("Masser"), TEXT("Secunda") };
    for (int32 i = 0; i < 2; ++i)
    {
        FMoonCfg& M = C.Moon[i]; const FString P = Pre[i];
        M.FadeStart = SkyGm(G, *(TEXT("f") + P + TEXT("AngleFadeStart")), M.FadeStart); M.FadeEnd = SkyGm(G, *(TEXT("f") + P + TEXT("AngleFadeEnd")), M.FadeEnd);
        M.EarlyFade = SkyGm(G, *(TEXT("f") + P + TEXT("AngleShadowEarlyFade")), M.EarlyFade); M.Speed = SkyGm(G, *(TEXT("f") + P + TEXT("Speed")), M.Speed);
        M.ZOffset = SkyGm(G, *(TEXT("f") + P + TEXT("ZOffset")), M.ZOffset); M.Size = int32(SkyGm(G, *(TEXT("i") + P + TEXT("Size")), float(M.Size)));
    }
    C.SunBase = SkyGm(G, TEXT("fSunBaseSize:Weather"), C.SunBase); C.SunGlare = SkyGm(G, TEXT("fSunGlareSize:Weather"), C.SunGlare);
    C.GlareMin = SkyGm(G, TEXT("fSunMinimumGlareScale"), C.GlareMin); C.GlareSpeed = SkyGm(G, TEXT("fSunReduceGlareSpeed"), C.GlareSpeed);
    C.FlashSeconds = SkyGm(G, TEXT("fWeatherFlashDuration"), C.FlashSeconds);
    return C;
}

// ---- colours: Sky::FillColorBlend 0x0063b630 (the same hours / weights as NvSkyAt in NvWorldSky.cpp) + SetColor 0x0063c690 (sum of the weighted bytes / 255, clamped)
struct FPhase { int32 A = 1, B = 1; float Wt = 1.f; };
FPhase PhaseAt(const FNvSkyData& D, float H)
{
    FPhase P; const float Begin = D.ColorBegin, DayX = D.SunriseEnd, Set = D.SunsetBegin, Night = D.ColorEnd, Noon = 12.f;
    if (H > Begin && H < DayX) { P.A = 0; const float Half = (DayX - Begin) * 0.5f, Mid = Begin + Half; if (H < Mid) { P.Wt = 1.f - (Mid - H) / Half; P.B = 3; } else { P.Wt = 1.f - (H - Mid) / Half; P.B = 1; } }
    else if (H >= DayX && H <= Noon) { P.B = 1; P.A = 4; P.Wt = 1.f - (Noon - H) / (Noon - DayX); }
    else if (Noon <= H && H <= Set) { P.B = 4; P.A = 1; P.Wt = 1.f - (Set - H) / (Set - Noon); }
    else if (H > Set && H < Night) { P.A = 2; const float Half = (Night - Set) * 0.5f, Mid = Set + Half; if (H < Mid) { P.Wt = 1.f - (Mid - H) / Half; P.B = 1; } else { P.Wt = 1.f - (H - Mid) / Half; P.B = 3; } }
    else if (H >= Night || H <= Begin) { P.B = 3; P.A = 3; P.Wt = 1.f; }
    return P;
}
float SrgbLin(float V) { V = FMath::Clamp(V, 0.f, 1.f); return V <= 0.04045f ? V / 12.92f : FMath::Pow((V + 0.055f) / 1.055f, 2.4f); }   // UE side: game bytes read as sRGB (same mapping as NvWorldSky.cpp)
FVector Bytes(uint32 V) { return FVector(V & 0xFF, (V >> 8) & 0xFF, (V >> 16) & 0xFF); }
FLinearColor ToLin(const FVector& C) { return FLinearColor(SrgbLin(float(C.X / 255.0)), SrgbLin(float(C.Y / 255.0)), SrgbLin(float(C.Z / 255.0))); }

// one weather colour kind (NAM0 row) at the hour: blended over the two phases and the two weathers
FLinearColor WeatherColour(const FNvSkyData& D, int32 Row, float H)
{
    const FPhase P = PhaseAt(D, H);
    auto Raw = [&](const FWeather& W, int32 T) { const int32 I = Row * 6 + T; return W.Colors.IsValidIndex(I) ? Bytes(W.Colors[I]) : FVector::ZeroVector; };
    const float W1 = P.Wt * D.Blend, W2 = (1.f - P.Wt) * D.Blend, W3 = P.Wt * (1.f - D.Blend), W4 = (1.f - P.Wt) * (1.f - D.Blend);
    FVector C = Raw(D.W, P.A) * W1 + Raw(D.W, P.B) * W2;
    if (D.bPrev) C += Raw(D.Prev, P.A) * W3 + Raw(D.Prev, P.B) * W4;
    return ToLin(C);
}

// TESWeather::GetCloudColor 0x0063bc60 (sky.cpp 1239): the table when the weather has layers, else the built-in four colours; a layer past the count uses layer 0
uint32 CloudColorRaw(const FWeather& W, int32 Layer, int32 Time)
{
    uint32 C = Time == 1 ? 0x9b9b9b : Time == 3 ? 0x1c140f : Time == 0 ? 0x5b4b46 : 0x6c5953;
    if (W.MaxCloudLayers > 0) { if (Layer >= int32(W.MaxCloudLayers)) Layer = 0; const int32 I = Layer * 6 + Time; C = W.CloudColors.IsValidIndex(I) ? W.CloudColors[I] : 0; }
    return C;
}
// Sky::UpdateColors 0x0063b120 / QueryTwoSources 0x0063bb70: a zero colour of one weather is replaced by the other's at the same time
FLinearColor CloudColour(const FNvSkyData& D, int32 Layer, float H)
{
    const FPhase P = PhaseAt(D, H);
    uint32 V0 = CloudColorRaw(D.W, Layer, P.A), V1 = CloudColorRaw(D.W, Layer, P.B), V2 = 0, V3 = 0;
    if (D.bPrev)
    {
        V2 = CloudColorRaw(D.Prev, Layer, P.A); V3 = CloudColorRaw(D.Prev, Layer, P.B);
        if (!V0) V0 = V2; if (!V1) V1 = V3; if (!V2) V2 = V0; if (!V3) V3 = V1;
    }
    const float W1 = P.Wt * D.Blend, W2 = (1.f - P.Wt) * D.Blend, W3 = P.Wt * (1.f - D.Blend), W4 = (1.f - P.Wt) * (1.f - D.Blend);
    return ToLin(Bytes(V0) * W1 + Bytes(V1) * W2 + Bytes(V2) * W3 + Bytes(V3) * W4);
}

// Clouds::Update 0x00634110: layer speed = GetCloudLayerSpeed(i, fWeatherCloudSpeedMax, 0) blended by the weather share (U_SpCloudSpeed)
float CloudLayerSpeed(const FNvSkyData& D, const FCfg& C, int32 I)
{
    auto One = [&](const FWeather& W) { return W.CloudSpeed.IsValidIndex(I) ? float(W.CloudSpeed[I]) * (1.f / 255.f) * C.CloudSpeedMax : 0.f; };
    float S = One(D.W);
    if (D.bPrev) { S *= D.Blend; S += (1.f - D.Blend) * One(D.Prev); }
    return S;
}
// Sky::UpdateWind 0x0063c490: wind magnitude = GetWeatherData(0, 1, 0) of the weather, blended with the one it fades from; direction (0, 1) (U_SpWindDir)
float WindMagnitude(const FNvSkyData& D)
{
    float V = float(D.W.WindSpeed) * (1.f / 255.f);
    if (D.bPrev) { V *= D.Blend; V = (1.f - D.Blend) * (float(D.Prev.WindSpeed) * (1.f / 255.f)) + V; }
    return V;
}

// Stars::Update 0x00640020: fade in from the middle of the sunset colour span, out to the middle of the sunrise one
float StarsAlpha(const FNvSkyData& D, float H)
{
    const float SunsetBegin = D.SunsetBegin, SunsetEnd = D.ColorEnd, SunriseEnd = D.SunriseEnd, SunriseBegin = D.ColorBegin;
    const float BeginFadeIn = SunsetEnd - (SunsetEnd - SunsetBegin) * 0.5f, EndFadeOut = SunriseEnd - (SunriseEnd - SunriseBegin) * 0.5f;
    if (SunriseBegin < H && H < EndFadeOut) return (EndFadeOut - H) / (EndFadeOut - SunriseBegin);
    if (EndFadeOut <= H && H <= BeginFadeIn) return 0.f;
    if (BeginFadeIn < H && H < SunsetEnd) return (H - BeginFadeIn) / (SunsetEnd - BeginFadeIn);
    return 1.f;
}
float StarsAngle(const FCfg& C, double Days, double Hour)   // radians
{
    const double Elapsed = double(uint32(Days)) + Hour / 24.0;                                    // g_calendar.GetGameDaysPassed() is an unsigned int
    return float(FMath::Fmod(Elapsed, double(C.StarsDays)) * 6.2831854820251465 / double(C.StarsDays));
}

// Moon::Update 0x00636020: position angle (degrees) = 90 + speed * 60 * hours since day 1 (fPos starts at 90 = DAT_010249d8, advances speed * 60 (DAT_01012638) per hour, wraps at 360 = DAT_0103c348;
// on a save load m_fValue = -((days - 1) * 24) so the angle is a pure function of the clock)
float MoonAngle(const FMoonCfg& M, double Days, double Hour)
{
    const double Total = (double(uint32(Days)) - 1.0) * 24.0 + Hour;
    double A = 90.0 + double(M.Speed) * 60.0 * Total;
    A = FMath::Fmod(A, 360.0); if (A < 0) A += 360.0;
    return float(A);
}
float MoonVisible(const FMoonCfg& M, float Pos)   // Moon::GetMoonVisibility 0x006366d0
{
    const float Start = M.FadeStart, End = M.FadeEnd, LateS = 180.f - Start, LateE = 180.f - End;
    if (Pos > 180.f) return 0.f;
    if (Pos <= Start && Pos >= End) return (Pos - End) / (Start - End);
    if (Pos >= LateS && Pos <= LateE) return (LateE - Pos) / (LateE - LateS);
    if (Pos > Start && Pos < LateS) return 1.f;
    return 0.f;
}
int32 MoonPhase(const FClimate& C, double Days)   // Moon::IsMoonVisible 0x006368f0: (days % (phaseDays * 8)) / phaseDays; phaseDays = TNAM byte 5 & ~0xC0 (0x00636980)
{
    const uint32 PD = C.MoonPhaseLengthAndFlags & ~0xC0u;
    if (!PD) return 0;
    return int32((uint32(Days) % (PD * 8)) / PD);
}
// Moon::Moon 0x00634a70: "\Textures\Sky\%s_%s.dds"; index 4 has no name (no texture: the moon is not drawn)
FString MoonTexture(const TCHAR* Name, int32 Phase)
{
    static const TCHAR* Suffix[8] = { TEXT("full"), TEXT("three_wan"), TEXT("half_wan"), TEXT("one_wan"), nullptr, TEXT("one_wax"), TEXT("half_wax"), TEXT("three_wax") };
    if (!Suffix[Phase & 7]) return FString();
    return FString::Printf(TEXT("textures\\sky\\%s_%s.dds"), Name, Suffix[Phase & 7]).ToLower();
}
// moon position in sky space (game axes): root rotation Rx(-pos) * Rz(zOffset) (Gamebryo MakeXRotation / MakeZRotation matrices, bsmenu/debugtext_ob1_variant.cpp 2436) applied to the shape at (0, 512, 0) (Moon::Initialize 0x00634e20)
struct FM3 { double m[3][3]; };
FM3 RotX(double A) { const double c = FMath::Cos(A), s = FMath::Sin(A); return { { {1, 0, 0}, {0, c, s}, {0, -s, c} } }; }
FM3 RotZ(double A) { const double c = FMath::Cos(A), s = FMath::Sin(A); return { { {c, s, 0}, {-s, c, 0}, {0, 0, 1} } }; }
FM3 Mul(const FM3& A, const FM3& B) { FM3 R; for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) { R.m[i][j] = 0; for (int k = 0; k < 3; ++k) R.m[i][j] += A.m[i][k] * B.m[k][j]; } return R; }
FVector Apply(const FM3& M, const FVector& V) { return FVector(M.m[0][0] * V.X + M.m[0][1] * V.Y + M.m[0][2] * V.Z, M.m[1][0] * V.X + M.m[1][1] * V.Y + M.m[1][2] * V.Z, M.m[2][0] * V.X + M.m[2][1] * V.Y + M.m[2][2] * V.Z); }
FM3 MoonRoot(const FMoonCfg& M, float Pos) { return Mul(RotX(-double(Pos) * 0.01745329238474369), RotZ(double(M.ZOffset) * 0.01745329238474369)); }   // src: DAT_01023128 = 0.0174532925 (deg -> rad)

// sun glare alpha: sun.cpp 0x00641830 fGlareAlpha = GetWeatherData(4, pct * disc, 0) of the weather + the previous one's with (1 - pct)
float GlareAlpha(const FNvSkyData& D, float Disc)
{
    float A = D.bWeather ? float(D.W.SunGlare) * (1.f / 255.f) * (D.Blend * Disc) : Disc;
    if (D.bPrev) A += float(D.Prev.SunGlare) * (1.f / 255.f) * ((1.f - D.Blend) * Disc);
    return A;
}

// precipitation: Precipitation::Update 0x00636ed0. WTHR DATA byte 6 / 7: GetWeatherData(6, 0.999, 0) / (7, 1.0, 0.001)
float PrecipBegin(const FWeather& W) { return float(W.PrecipBeginFadeIn) * (1.f / 255.f) * (0.999f - 0.f) + 0.f; }
float PrecipEnd(const FWeather& W) { return float(W.PrecipEndFadeOut) * (1.f / 255.f) * (1.0f - 0.001f) + 0.001f; }
float PrecipAlphaNow(const FNvSkyData& D) { const float T = PrecipBegin(D.W); return D.Blend > T ? (D.Blend - T) / (1.f - T) : 0.f; }
float PrecipAlphaPrev(const FNvSkyData& D) { const float T = PrecipEnd(D.Prev); return D.Blend < T ? 1.f - D.Blend / T : 0.f; }
// thunder fade: UpdateSound 0x0063d5e0 (GetWeatherData(8, 0.999, 0), GetWeatherData(9, 1.0, 0.001))
float ThunderWeightNow(const FWeather& W, float Blend) { const float B = float(W.ThunderBeginFadeIn) * (1.f / 255.f) * 0.999f; return Blend < B ? 0.f : (Blend - B) / (1.f - B); }
float ThunderWeightPrev(const FWeather& W, float Blend) { const float E = float(W.ThunderEndFadeOut) * (1.f / 255.f) * (1.f - 0.001f) + 0.001f; return Blend < E ? 1.f - Blend / E : 0.f; }

// the mesh path stored in a record (MODL / climate model) -> reader path
FString MeshPath(FString P)
{
    P.TrimStartAndEndInline(); P.ReplaceInline(TEXT("/"), TEXT("\\")); P.ToLowerInline();
    while (P.StartsWith(TEXT("\\"))) P.RightChopInline(1);
    if (!P.StartsWith(TEXT("meshes\\"))) P = TEXT("meshes\\") + P;
    return P;
}
bool LoadNif(UNvGameReader& R, const FString& Path, FNif& N, FString& Err)
{
    TArray<uint8> B; if (!R.ReadAsset(MeshPath(Path), B, Err)) return false;
    return N.Parse(B, Err);
}
}   // namespace

// ---------------------------------------------------------------- the UE half
#if WITH_EDITOR
namespace
{
template <typename T> T* AddX(UMaterial* M, int32 X, int32 Y)
{
    T* E = NewObject<T>(M); E->Material = M; E->MaterialExpressionEditorX = X; E->MaterialExpressionEditorY = Y; M->GetExpressionCollection().AddExpression(E); return E;
}
UMaterialExpressionScalarParameter* Sc(UMaterial* M, const TCHAR* N, float V, int32 Y) { auto* E = AddX<UMaterialExpressionScalarParameter>(M, -600, Y); E->ParameterName = N; E->DefaultValue = V; return E; }
UMaterialExpressionVectorParameter* Vc(UMaterial* M, const TCHAR* N, FLinearColor V, int32 Y) { auto* E = AddX<UMaterialExpressionVectorParameter>(M, -600, Y); E->ParameterName = N; E->DefaultValue = V; return E; }
UMaterialExpressionTextureSampleParameter2D* Tx(UMaterial* M, const TCHAR* N, UMaterialExpression* UV, int32 Y)
{
    auto* E = AddX<UMaterialExpressionTextureSampleParameter2D>(M, -900, Y); E->ParameterName = N; E->SamplerType = SAMPLERTYPE_Color;
    E->Texture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture")); E->Coordinates.Connect(0, UV); return E;
}
UMaterialExpression* Ml(UMaterial* M, UMaterialExpression* A, int32 OA, UMaterialExpression* B, int32 OB, int32 Y) { auto* E = AddX<UMaterialExpressionMultiply>(M, -200, Y); E->A.Connect(OA, A); E->B.Connect(OB, B); return E; }
UMaterialExpression* Lp(UMaterial* M, UMaterialExpression* A, int32 OA, UMaterialExpression* B, int32 OB, UMaterialExpression* T, int32 Y)
{
    auto* E = AddX<UMaterialExpressionLinearInterpolate>(M, -300, Y); E->A.Connect(OA, A); E->B.Connect(OB, B); E->Alpha.Connect(0, T); return E;
}

// One unlit sky material (UE side): two textures cross-faded by Mix, UV scroll, tint, opacity; translucent or additive. Parameters: Tex1 Tex2 Mix UVOff(R,G) Tint Opacity UseAlpha.
UMaterial* MakeSkyParent(bool bAdditive)
{
    UMaterial* M = NewObject<UMaterial>(GetTransientPackage(), NAME_None, RF_Transient); M->AddToRoot();
    UMaterialEditorOnlyData* Ed = M->GetEditorOnlyData();
    M->TwoSided = true; M->SetShadingModel(MSM_Unlit); M->bUseTranslucencyVertexFog = false; M->SetUsageByFlag(MATUSAGE_InstancedStaticMeshes, true);
    M->BlendMode = bAdditive ? BLEND_Additive : BLEND_Translucent;
    auto* UV0 = AddX<UMaterialExpressionTextureCoordinate>(M, -1500, 0);
    auto* Off = Vc(M, TEXT("UVOff"), FLinearColor(0, 0, 0, 0), 100);
    auto* OffUV = AddX<UMaterialExpressionComponentMask>(M, -500, 100); OffUV->Input.Connect(0, Off); OffUV->R = true; OffUV->G = true;
    auto* UV = AddX<UMaterialExpressionAdd>(M, -1200, 50); UV->A.Connect(0, UV0); UV->B.Connect(0, OffUV);
    auto* T1 = Tx(M, TEXT("Tex1"), UV, 200); auto* T2 = Tx(M, TEXT("Tex2"), UV, 400);
    auto* Mix = Sc(M, TEXT("Mix"), 0.f, 600);
    auto* Rgb = Lp(M, T1, 0, T2, 0, Mix, 200); auto* A = Lp(M, T1, 4, T2, 4, Mix, 400);
    auto* One = AddX<UMaterialExpressionConstant>(M, -300, 700); One->R = 1.f;
    auto* Aeff = Lp(M, One, 0, A, 0, Sc(M, TEXT("UseAlpha"), 1.f, 800), 600);
    auto* Op = Ml(M, Aeff, 0, Sc(M, TEXT("Opacity"), 1.f, 900), 0, 700);
    auto* Col = Ml(M, Rgb, 0, Vc(M, TEXT("Tint"), FLinearColor::White, 1000), 0, 800);
    if (bAdditive) Ed->EmissiveColor.Connect(0, Ml(M, Col, 0, Op, 0, 900));
    else { Ed->EmissiveColor.Connect(0, Col); Ed->Opacity.Connect(0, Op); }
    M->PreEditChange(nullptr); M->PostEditChange();
    return M;
}

// The dome (Meshes\Sky\Atmosphere.nif). port: SKY.vso + SKY.pso (shaderpackage010, sky shader) full: colour = vc.r x BlendColor[0] + vc.g x BlendColor[1] + vc.b x BlendColor[2],
// alpha = vc.a x BlendColor[0].a, rgb x Params.y. Parameters C0 C1 C2 (UE linear), Bright (Params.y). Unlit, translucent, no fog (SKY.vso has none).
UMaterial* MakeDomeParent()
{
    UMaterial* M = NewObject<UMaterial>(GetTransientPackage(), NAME_None, RF_Transient); M->AddToRoot();
    UMaterialEditorOnlyData* Ed = M->GetEditorOnlyData();
    M->TwoSided = true; M->SetShadingModel(MSM_Unlit); M->bUseTranslucencyVertexFog = false; M->BlendMode = BLEND_Translucent;
    auto* VC = AddX<UMaterialExpressionVertexColor>(M, -900, 0);              // outputs: 0 rgb, 1 r, 2 g, 3 b, 4 a
    auto* C0 = Vc(M, TEXT("C0"), FLinearColor::Black, 100); auto* C1 = Vc(M, TEXT("C1"), FLinearColor::Black, 200); auto* C2 = Vc(M, TEXT("C2"), FLinearColor::Black, 300);
    auto* Sum = AddX<UMaterialExpressionAdd>(M, -300, 150); Sum->A.Connect(0, Ml(M, VC, 1, C0, 0, 100)); Sum->B.Connect(0, Ml(M, VC, 2, C1, 0, 200));
    auto* Sum2 = AddX<UMaterialExpressionAdd>(M, -250, 200); Sum2->A.Connect(0, Sum); Sum2->B.Connect(0, Ml(M, VC, 3, C2, 0, 300));
    Ed->EmissiveColor.Connect(0, Ml(M, Sum2, 0, Sc(M, TEXT("Bright"), 1.f, 400), 0, 400));
    Ed->Opacity.Connect(0, Ml(M, VC, 4, C0, 4, 500));
    M->PreEditChange(nullptr); M->PostEditChange();
    return M;
}
}
#endif

static UMaterialInterface* DomeParent()
{
#if WITH_EDITOR
    static UMaterial* P = nullptr;
    if (!P) P = MakeDomeParent();
    return P;
#else
    return nullptr;
#endif
}

static UMaterialInterface* SkyParent(bool bAdditive)
{
#if WITH_EDITOR
    static UMaterial* P[2] = {};
    if (!P[bAdditive ? 1 : 0]) P[bAdditive ? 1 : 0] = MakeSkyParent(bAdditive);
    return P[bAdditive ? 1 : 0];
#else
    return nullptr;
#endif
}

namespace
{
// game sky space (x, y, z) -> UE direction (y mirrored, like NvDirToUE in NvWorldSky.cpp)
FVector ToUE(const FVector& G) { return FVector(G.X, -G.Y, G.Z); }
const double SkyCm = NvUnitCm * NvSkyScale;     // one sky-space unit in UE cm

// one nif shape -> a static mesh (positions game -> cm, y mirrored; UVs as stored; no normals needed: unlit)
UStaticMesh* ShapeMesh(UObject* Outer, const FNifShape& S, const FString& Name)
{
    if (S.Pos.IsEmpty() || S.Index.Num() < 3) return nullptr;
    FMeshDescription MD; FStaticMeshAttributes Attr(MD); Attr.Register();
    auto VPos = Attr.GetVertexPositions(); auto VNrm = Attr.GetVertexInstanceNormals(); auto VTan = Attr.GetVertexInstanceTangents(); auto VSign = Attr.GetVertexInstanceBinormalSigns();
    auto VUV = Attr.GetVertexInstanceUVs(); auto VCol = Attr.GetVertexInstanceColors(); auto Slot = Attr.GetPolygonGroupMaterialSlotNames();
    const FPolygonGroupID G = MD.CreatePolygonGroup(); Slot[G] = FName(TEXT("S0"));
    const float CM = float(NvUnitCm); TArray<FVertexInstanceID> Inst;
    for (int32 v = 0; v < S.Pos.Num(); ++v)
    {
        const FVertexID V = MD.CreateVertex(); VPos[V] = FVector3f(S.Pos[v].X * CM, -S.Pos[v].Y * CM, S.Pos[v].Z * CM);
        const FVertexInstanceID I = MD.CreateVertexInstance(V);
        const FColor K = S.Color.IsValidIndex(v) ? S.Color[v] : FColor::White;    // UE side: the mesh build stores ToFColor(true), so FLinearColor(K) gives the material's VertexColor node the bytes / 255 back (the dome's weights, SKY.vso)
        VNrm[I] = FVector3f(0, 0, 1); VTan[I] = FVector3f(1, 0, 0); VSign[I] = 1.f; VUV.Set(I, 0, S.UV.IsValidIndex(v) ? S.UV[v] : FVector2f::ZeroVector); VCol[I] = FVector4f(FLinearColor(K));
        Inst.Add(I);
    }
    for (int32 t = 0; t + 2 < S.Index.Num(); t += 3)
    {
        const uint32 A = S.Index[t], B = S.Index[t + 1], C = S.Index[t + 2];
        if (A >= uint32(Inst.Num()) || B >= uint32(Inst.Num()) || C >= uint32(Inst.Num()) || A == B || B == C || A == C) continue;
        MD.CreateTriangle(G, { Inst[A], Inst[B], Inst[C] });
    }
    UStaticMesh* SM = NewObject<UStaticMesh>(Outer, MakeUniqueObjectName(Outer, UStaticMesh::StaticClass(), *Name), RF_Transient); SM->AddToRoot();
    SM->GetStaticMaterials().Add(FStaticMaterial(nullptr, FName(TEXT("S0")), FName(TEXT("S0"))));
    UStaticMesh::FBuildMeshDescriptionsParams P; P.bFastBuild = true; P.bBuildSimpleCollision = false; P.bMarkPackageDirty = false;
    TArray<const FMeshDescription*> Descs; Descs.Add(&MD);
    if (!SM->BuildFromMeshDescriptions(Descs, P)) return nullptr;
    return SM;
}

// The game's own quad (Moon::Initialize 0x00634e20, Sun::Init 0x00640810): corners (-1, 1) (-1, -1) (1, 1) (1, -1) with UVs (0,0) (0,1) (1,0) (1,1), triangles 0 1 2 / 2 1 3, half size 1 sky unit.
// It is stood in the model's XZ plane (x right, y -> up) as the moon's own shape rotation Rx(-pi/2) does (Moon::Initialize), so a turn of the moon / billboard needs no extra axis swap.
UStaticMesh* QuadMesh(UObject* Outer)
{
    FNifShape Q;
    Q.Pos = { FVector3f(-1, 0, 1), FVector3f(-1, 0, -1), FVector3f(1, 0, 1), FVector3f(1, 0, -1) };
    Q.UV = { FVector2f(0, 0), FVector2f(0, 1), FVector2f(1, 0), FVector2f(1, 1) };
    Q.Index = { 0, 1, 2, 2, 1, 3 };
    return ShapeMesh(Outer, Q, TEXT("NvSkyQuad"));
}

struct FQuad                // one sky quad / mesh: component + its material
{
    UStaticMeshComponent* C = nullptr; UMaterialInstanceDynamic* MI = nullptr; bool bOk = true;   // bOk false: no texture could be loaded, never shown
    void Hide() { bOk = false; if (C) C->SetVisibility(false); }
};

bool HasAlpha(const UTexture2D* T) { return T && T->GetPixelFormat() != PF_DXT1 && T->GetPixelFormat() != PF_BC4 && T->GetPixelFormat() != PF_BC5; }

struct FRainSlot            // one precipitation particle system of one weather
{
    FString Key;            // "weather id|path": rebuilt when it changes
    int32 Count = 0; float Radius = 1, Life = 1; FVector Vel = FVector::ZeroVector, At = FVector::ZeroVector, AxisX, AxisY, Box = FVector::ZeroVector;   // game units, emitter frame resolved to the model frame
    TArray<FVector> Start; TArray<float> Phase;
    UInstancedStaticMeshComponent* Ism = nullptr; UMaterialInstanceDynamic* MI = nullptr; int32 Active = -1;
    void Reset() { Key.Empty(); Count = 0; Start.Reset(); Phase.Reset(); Active = -1; if (Ism) { Ism->ClearInstances(); Ism->SetVisibility(false); } }
};
}

struct FSkyParts : FNvWorldPart
{
    FCfg Cfg; bool bCfg = false;
    USceneComponent* Root = nullptr; UStaticMesh* Plane = nullptr;
    TArray<UObject*> Rooted;
    int64 BuiltClimate = 0; FClimate Clim;
    // clouds
    struct FCloud { FQuad Q; double Scroll = 0; FString Key; bool bShow = false; };
    TArray<FCloud> Clouds; bool bCloudsTried = false;
    // the dome (Atmosphere::SetAtmosphere 0x00633260: loaded once, not per climate)
    TArray<FQuad> Dome; bool bDomeTried = false;
    // stars
    TArray<FQuad> Stars; bool bStarsTried = false;
    // moons
    struct FMoon { FQuad Q; int32 Status = 2; FString Tex; bool bUses = false; };   // Status: 0 none needed, 1 when culled, 2 initialise (Moon::UpdateStatus)
    FMoon Moons[2]; int32 LastPhase = -1;
    // sun
    FQuad Disc, Glare; float GlareScale = 0.f; bool bSunBuilt = false;
    // rain
    FRainSlot Rain[2]; double RainClock = 0; FRandomStream Rng = FRandomStream(0x4e56);
    // thunder
    double ThunderAt = -1000, FlashAt = -1000, NextCheck = 0; float Flash = 0.f; float WindMag = 0.f;
    FString SunTexKey, GlareTexKey;

    static FSkyParts*& Self() { static FSkyParts* P = nullptr; return P; }
    virtual void Begin(ANvWorld& W) override
    {
        Self() = this;
        Root = NewObject<USceneComponent>(&W, TEXT("NvSkyPartsRoot")); Root->SetupAttachment(W.GetRootComponent()); Root->SetAbsolute(true, true, true); Root->RegisterComponent();
        Plane = QuadMesh(&W); if (Plane) Rooted.Add(Plane);
    }
    virtual void End(ANvWorld&) override
    {
        if (Self() == this) Self() = nullptr;
        for (UObject* O : Rooted) if (O && O->IsRooted()) O->RemoveFromRoot();
        Rooted.Empty();
    }

    UMaterialInstanceDynamic* MakeMI(ANvWorld& W, bool bAdditive)
    {
        UMaterialInterface* P = SkyParent(bAdditive); if (!P) return nullptr;
        UMaterialInstanceDynamic* MI = UMaterialInstanceDynamic::Create(P, &W); MI->AddToRoot(); Rooted.Add(MI); return MI;
    }
    UStaticMeshComponent* MakeComp(ANvWorld& W, UStaticMesh* M, UMaterialInterface* Mat, int32 Priority)
    {
        UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(&W);
        C->SetStaticMesh(M); C->SetMaterial(0, Mat); C->SetupAttachment(Root); C->SetCollisionEnabled(ECollisionEnabled::NoCollision); C->SetCastShadow(false);
        C->bAffectDynamicIndirectLighting = false; C->bReceivesDecals = false; C->TranslucencySortPriority = Priority; C->SetVisibility(false); C->RegisterComponent();
        return C;
    }
    FQuad MakeQuad(ANvWorld& W, bool bAdditive, int32 Priority)
    {
        FQuad Q; Q.MI = MakeMI(W, bAdditive); if (Q.MI && Plane) Q.C = MakeComp(W, Plane, Q.MI, Priority); return Q;
    }
    FQuad MakeShape(ANvWorld& W, const FNifShape& S, const FString& Name, bool bAdditive, int32 Priority, float DomeRadius = 0.f)
    {
        FQuad Q; Q.MI = MakeMI(W, bAdditive); UStaticMesh* SM = Q.MI ? ShapeMesh(&W, S, Name) : nullptr;
        float Extra = 1.f; if (DomeRadius > 0.f) { float R2 = 0.f; for (const FVector3f& P : S.Pos) R2 = FMath::Max(R2, P.SquaredLength()); if (R2 > 0.f) Extra = DomeRadius / FMath::Sqrt(R2); }
        if (SM) { Rooted.Add(SM); Q.C = MakeComp(W, SM, Q.MI, Priority); Q.C->SetRelativeScale3D(FVector(NvSkyScale * Extra)); }
        return Q;
    }
    // textures into one material: a missing second texture reuses the first; returns false when neither exists
    bool SetTex(ANvWorld& W, UMaterialInstanceDynamic* MI, const FString& A, const FString& B, float Mix)
    {
        UTexture2D* T1 = A.IsEmpty() ? nullptr : NvLoadTexture(*W.GetReader(), A); UTexture2D* T2 = B.IsEmpty() ? nullptr : NvLoadTexture(*W.GetReader(), B);
        if (!T1) T1 = T2; if (!T2) T2 = T1;
        if (!T1) return false;
        MI->SetTextureParameterValue(TEXT("Tex1"), T1); MI->SetTextureParameterValue(TEXT("Tex2"), T2); MI->SetScalarParameterValue(TEXT("Mix"), Mix);
        MI->SetScalarParameterValue(TEXT("UseAlpha"), HasAlpha(T1) || HasAlpha(T2) ? 1.f : 0.f);
        return true;
    }

    // port: 0x00633260 Atmosphere::SetAtmosphere part: Meshes\Sky\Atmosphere.nif (its first geometry's parent node, else the node itself: every shape drawn);
    //   left out: the far sky quad (SkyShader_CreateSkyQuad 0x00b899a0, U_SkyDome) and the sort-adjust node (UE sorts by TranslucencySortPriority: the dome is the farthest, -40)
    void BuildDome(ANvWorld& W)
    {
        bDomeTried = true;
        FNif N; FString Er;
        if (!LoadNif(*W.GetReader(), TEXT("meshes\\sky\\atmosphere.nif"), N, Er)) { UE_LOG(LogTemp, Warning, TEXT("NvSkyParts: atmosphere.nif not read (%s)"), *Er); return; }   // our wording; the game also warns here (0x00633260)
        for (int32 i = 0; i < N.Shapes.Num(); ++i)
        {
            FQuad Q; UMaterialInterface* P = DomeParent(); if (!P) return;
            Q.MI = UMaterialInstanceDynamic::Create(P, &W); Q.MI->AddToRoot(); Rooted.Add(Q.MI);
            if (UStaticMesh* SM = ShapeMesh(&W, N.Shapes[i], FString::Printf(TEXT("SkyDome%d"), i))) { Rooted.Add(SM); Q.C = MakeComp(W, SM, Q.MI, -40); Q.C->SetRelativeScale3D(FVector(NvSkyScale)); }
            Dome.Add(Q);
        }
    }

    // ---- built per climate: clouds (Clouds::Initialize), stars (Stars::LoadGeometry), moons (HandleClimateChange), sun (Sun::Init)
    void BuildClimate(ANvWorld& W)
    {
        UNvGameReader& R = *W.GetReader();
        for (FCloud& C : Clouds) if (C.Q.C) C.Q.C->DestroyComponent();
        for (FQuad& Q : Stars) if (Q.C) Q.C->DestroyComponent();
        for (FMoon& M : Moons) { if (M.Q.C) M.Q.C->DestroyComponent(); M = FMoon(); }
        if (Disc.C) Disc.C->DestroyComponent(); if (Glare.C) Glare.C->DestroyComponent();
        Clouds.Reset(); Stars.Reset(); Disc = FQuad(); Glare = FQuad(); bSunBuilt = false; LastPhase = -1;
        BuiltClimate = W.Sky().Climate;
        FNvRecord Rec; FString E; Clim = FClimate();
        if (!R.ReadRecord(BuiltClimate, Rec, E) || !NvReadClimate(R, Rec, Clim, E)) return;
        if (!bCfg) { Cfg = LoadCfg(R); bCfg = true; }
        // clouds: Meshes\Sky\Clouds.nif, one cloud layer per shape, at most 4 (Clouds::SetCloudCount 0x006340e0)
        { FNif N; FString Er; if (LoadNif(R, TEXT("meshes\\sky\\clouds.nif"), N, Er)) for (int32 i = 0; i < N.Shapes.Num() && i < 4; ++i) { FCloud C; C.Q = MakeShape(W, N.Shapes[i], FString::Printf(TEXT("SkyCloud%d"), i), false, -20 + i); Clouds.Add(C); } }
        // stars: the climate's night sky model (TESClimate_GetNightSkyModel), "DEFAULT: Cannot load the stars." when it is missing
        if (Clim.Model.Has || !Clim.Model.Path.IsEmpty())
        {
            FNif N; FString Er;
            if (LoadNif(R, Clim.Model.Path, N, Er)) for (int32 i = 0; i < N.Shapes.Num(); ++i)
            {
                FQuad Q = MakeShape(W, N.Shapes[i], FString::Printf(TEXT("SkyStars%d"), i), true, -30, 500.f);   // 500 = the cloud dome's radius in Clouds.nif
                if (Q.MI && N.Shapes[i].Textures.Num() > 0) { if (!SetTex(W, Q.MI, NvTexturePath(N.Shapes[i].Textures[0]), FString(), 0.f)) Q.Hide(); else Q.MI->SetScalarParameterValue(TEXT("UseAlpha"), 0.f); }   // the nif's alpha property 0x1001 adds the colour as it is (src one, dst one)
                Stars.Add(Q);
            }
        }
        // moons (the climate's TNAM byte 5: bit 7 Masser, bit 6 Secunda)
        for (int32 i = 0; i < 2; ++i)
        {
            Moons[i].bUses = (Clim.MoonPhaseLengthAndFlags & (i == 0 ? 0x80 : 0x40)) != 0; Moons[i].Status = 2;
            if (Moons[i].bUses) Moons[i].Q = MakeQuad(W, true, -10);
        }
        // sun: FNAM disc, GNAM glare
        Disc = MakeQuad(W, false, -5); Glare = MakeQuad(W, true, -4);
        SunTexKey = NvTexturePath(Clim.SunTexture); GlareTexKey = NvTexturePath(Clim.SunGlareTexture);
        if (Disc.MI && !Clim.SunTexture.IsEmpty() && !SetTex(W, Disc.MI, SunTexKey, FString(), 0.f)) { Disc.Hide(); Disc = FQuad(); }
        if (Glare.MI && !Clim.SunGlareTexture.IsEmpty() && !SetTex(W, Glare.MI, GlareTexKey, FString(), 0.f)) { Glare.Hide(); Glare = FQuad(); }
        bSunBuilt = true;
    }

    bool Camera(ANvWorld& W, FVector& Loc, FRotator& Rot)
    {
        UWorld* Wd = W.GetWorld(); APlayerController* PC = Wd ? Wd->GetFirstPlayerController() : nullptr;
        if (!PC || !PC->PlayerCameraManager) return false;
        Loc = PC->PlayerCameraManager->GetCameraLocation(); Rot = PC->PlayerCameraManager->GetCameraRotation(); return true;
    }
    bool bHidden = true;                                                             // every sky component hidden (interior / no weather); each shown one sets its own flag again every frame
    void HideAll()
    {
        if (bHidden) return;
        bHidden = true; if (Root) Root->SetVisibility(false, true);
        for (FRainSlot& S : Rain) if (S.Ism) S.Ism->SetVisibility(false);
    }
    // a billboard quad at a sky-space position (game axes), half size in sky units, facing the camera at the root's origin (Sun: SunBillboardNode mode 2)
    void Billboard(FQuad& Q, const FVector& GamePos, float HalfUnits)
    {
        const FVector Dir = ToUE(GamePos).GetSafeNormal(); Q.C->SetRelativeLocation(Dir * (GamePos.Size() * SkyCm));
        FVector Right = FVector::CrossProduct(FVector::UpVector, Dir); if (Right.SizeSquared() < 1e-6) Right = FVector::ForwardVector; Right.Normalize();
        Q.C->SetRelativeRotation(FRotationMatrix::MakeFromXZ(Right, FVector::CrossProduct(Dir, Right)).Rotator());
        Q.C->SetRelativeScale3D(FVector(double(HalfUnits) * NvSkyScale));              // the quad mesh's half size is 1 sky unit
    }

    virtual void Tick(ANvWorld& W, float Dt) override
    {
        UNvGame* G = W.GetGame(); const FNvSkyData& D = W.Sky();
        FVector Cam; FRotator CamRot;
        if (!G || !W.GetReader() || !Root || !D.bWeather || W.SkyMode() == 1 || !Camera(W, Cam, CamRot)) { HideAll(); return; }      // Sky mode 1 / 0: the sky objects and the precipitation are hidden (Precipitation_Update 0x00636ed0; clouds / stars / moon / sun draw in mode 3 || 2)
        if (BuiltClimate != D.Climate) BuildClimate(W);
        if (bHidden) { bHidden = false; Root->SetVisibility(true, true); }
        Root->SetWorldLocation(Cam);
        const float H = float(G->GameHour); const double Days = G->GameDaysPassed;
        const FNvSkyNow& Sky = W.SkyAtNow();
        WindMag = WindMagnitude(D);
        // ---------------- the dome. port: 0x006335d0 Atmosphere::UpdateAtmosphere part: the three colours (Sky mode 2 / 3, camera above water) = m_kSkyColors[8] Horizon
        //   (FUN_0050d100: Sky + 0x9c), [7] Sky-Lower (FUN_009c1a50: + 0x90), [0] Sky-Upper (ComputeValue_005a8080: + 0x3c), w = 1; 0x00b89d80 SkyShader_SetupGeometryConstants (kind 2)
        //   puts them in Color0..2 (c4..c6). Left out: the underwater branch and the fog / far plane half (NvWorldSky.cpp ApplyFog)
        if (!bDomeTried) BuildDome(W);
        {
            FLinearColor C[3] = { WeatherColour(D, 8, H), WeatherColour(D, 7, H), WeatherColour(D, 0, H) };
            for (FLinearColor& K : C) K.A = 1.f;
            for (FQuad& Q : Dome) if (Q.C && Q.MI)
            {
                Q.C->SetVisibility(true);
                Q.MI->SetVectorParameterValue(TEXT("C0"), C[0]); Q.MI->SetVectorParameterValue(TEXT("C1"), C[1]); Q.MI->SetVectorParameterValue(TEXT("C2"), C[2]);
                Q.MI->SetScalarParameterValue(TEXT("Bright"), 1.f);                       // SKY.pso Params.y = DAT_011ad87c: 1.0 (Sky_Initialize 0x0063a630 with HDR); the image-space value is the HDR job (U_SkyDome)
            }
        }
        // ---------------- clouds
        for (int32 i = 0; i < Clouds.Num(); ++i)
        {
            FCloud& C = Clouds[i]; if (!C.Q.C || !C.Q.MI) continue;
            C.Scroll += double(WindMag) * Dt * CloudLayerSpeed(D, Cfg, i); C.Scroll = FMath::Fmod(C.Scroll, 1.0);
            const FString New = NvTexturePath(D.W.CloudTexture[i]), Old = D.bPrev ? NvTexturePath(D.Prev.CloudTexture[i]) : New;
            const FString Key = Old + TEXT("|") + New;
            if (Key != C.Key) { C.Key = Key; C.bShow = SetTex(W, C.Q.MI, Old, New, 1.f); }    // Clouds::Update: new texture over the old one by the weather share
            C.Q.C->SetVisibility(C.bShow);
            C.Q.MI->SetScalarParameterValue(TEXT("Mix"), D.bPrev ? D.Blend : 1.f);
            C.Q.MI->SetVectorParameterValue(TEXT("UVOff"), FLinearColor(0, float(C.Scroll), 0, 0));   // V only (SKYCLOUDS.vso)
            C.Q.MI->SetVectorParameterValue(TEXT("Tint"), CloudColour(D, i, H));
        }
        // ---------------- stars
        {
            const float A = StarsAlpha(D, H);
            const FLinearColor Col = WeatherColour(D, 6, H);                               // NAM0 row 6 (stars colour: Sky_GetStarsColor = Sky + 0x84 = m_kSkyColors[6])
            const FVector Axis = Cfg.StarsAxis.GetSafeNormal(); const double Ang = StarsAngle(Cfg, Days, H);
            const FQuat Q = FQuat(ToUE(Axis).GetSafeNormal(), -Ang);                       // the y mirror turns the sense round (U_SpStarsRot)
            for (FQuad& S : Stars) if (S.C && S.MI && S.bOk)
            {
                S.C->SetVisibility(A > 0.f); S.C->SetRelativeRotation(Q);
                S.MI->SetVectorParameterValue(TEXT("Tint"), Col); S.MI->SetScalarParameterValue(TEXT("Opacity"), A);
            }
        }
        // ---------------- moons (Moon::Update): new phase -> textures swap while a moon is hidden
        {
            const int32 Ph = MoonPhase(Clim, Days);
            if (Ph != LastPhase) { LastPhase = Ph; for (FMoon& M : Moons) if (M.bUses && M.Status == 0) M.Status = 1; }
            const float StarsVis = StarsAlpha(D, H);
            (void)StarsVis;
            for (int32 i = 0; i < 2; ++i)
            {
                FMoon& M = Moons[i]; if (!M.bUses || !M.Q.C || !M.Q.MI) continue;
                const FMoonCfg& Mc = Cfg.Moon[i]; const float Pos = MoonAngle(Mc, Days, H), Vis = MoonVisible(Mc, Pos);
                if (M.Status == 2 || (M.Status == 1 && Vis <= 0.f)) { M.Tex = MoonTexture(Mc.Name, LastPhase); M.Status = 0; if (!M.Tex.IsEmpty() && !SetTex(W, M.Q.MI, M.Tex, FString(), 0.f)) M.Tex.Reset(); }
                if (Vis <= 0.f || M.Tex.IsEmpty()) { M.Q.C->SetVisibility(false); continue; }
                M.Q.C->SetVisibility(true);
                const FM3 Rt = MoonRoot(Mc, Pos);
                const FVector P = Apply(Rt, FVector(0, 512, 0));                             // src: Moon::Initialize 0x00634e20 translate (0, 512, 0)
                const FVector Right = Apply(Rt, FVector(1, 0, 0)), Up = Apply(Rt, FVector(0, 0, 1));       // the quad's x and (its y -> up) after the root turn
                M.Q.C->SetRelativeLocation(ToUE(P) * SkyCm);
                M.Q.C->SetRelativeRotation(FRotationMatrix::MakeFromXZ(ToUE(Right), ToUE(Up)).Rotator());
                M.Q.C->SetRelativeScale3D(FVector(double(Mc.Size) * NvSkyScale));              // quad half size iSize (Moon::Initialize)
                M.Q.MI->SetVectorParameterValue(TEXT("Tint"), FLinearColor::White); M.Q.MI->SetScalarParameterValue(TEXT("Opacity"), Vis);
            }
        }
        // ---------------- sun disc and glare (SunUpdate::UpdateSun, sky mode 3)
        if (bSunBuilt)
        {
            const float Disc01 = Sky.DiscAlpha, GlareA = GlareAlpha(D, Disc01);
            const FVector SunPos = Sky.SunPos;
            if (Disc.C && Disc.MI)
            {
                Disc.C->SetVisibility(Disc01 > 0.f);
                Billboard(Disc, SunPos, Cfg.SunBase);
                Disc.MI->SetVectorParameterValue(TEXT("Tint"), Sky.Sun); Disc.MI->SetScalarParameterValue(TEXT("Opacity"), Disc01);
            }
            // glare scale: follows (1 - occlusion)^2 at fSunReduceGlareSpeed per second, shown above fSunMinimumGlareScale
            float Occ = 0.f;
            if (Disc01 > 0.f) { int32 Blocked = 0; const FVector Dir = ToUE(SunPos).GetSafeNormal(); const FVector Side = FVector::CrossProduct(Dir, FVector::UpVector).GetSafeNormal(), Up2 = FVector::CrossProduct(Side, Dir);
              const float Rad = Cfg.SunBase / FMath::Max(SunPos.Size(), 1.f) * 0.5f; FCollisionQueryParams Qp(SCENE_QUERY_STAT(NvSun), false, &W); if (APlayerController* Pc = W.GetWorld()->GetFirstPlayerController()) Qp.AddIgnoredActor(Pc->GetPawn());
              const FVector Offs[5] = { FVector::ZeroVector, Side * Rad, -Side * Rad, Up2 * Rad, -Up2 * Rad };
              for (const FVector& O : Offs) { FHitResult Hit; if (W.GetWorld()->LineTraceSingleByChannel(Hit, Cam, Cam + (Dir + O).GetSafeNormal() * 1.0e6, ECC_Visibility, Qp)) ++Blocked; }
              Occ = Blocked / 5.f; }
            const float Target = FMath::Pow(1.f - Occ, 2.f), Step = Cfg.GlareSpeed * Dt;      // src: sun.cpp 0x00641830 pow(1 - occlusion, _DAT_010162c0 = 2.0)
            const bool bBlocked = Occ >= 1.f;
            if (bBlocked || Target < Cfg.GlareMin) { if (GlareScale - Step < Cfg.GlareMin) GlareScale = 0.f; else GlareScale -= Step; }
            else GlareScale = (GlareScale + Step >= Target || GlareScale >= Target) ? Target : GlareScale + Step;
            if (Glare.C && Glare.MI)
            {
                Glare.C->SetVisibility(GlareScale > 0.f && GlareA > 0.f);
                Billboard(Glare, SunPos, Cfg.SunGlare * GlareScale);
                Glare.MI->SetVectorParameterValue(TEXT("Tint"), Sky.Sun); Glare.MI->SetScalarParameterValue(TEXT("Opacity"), GlareA);
            }
        }
        RainTick(W, Dt, Cam, CamRot);
        ThunderTick(W, G);
        if (Flash > 0.f) { Flash = 1.f - float((FPlatformTime::Seconds() - FlashAt) / FMath::Max(double(Cfg.FlashSeconds), 1e-3)); if (Flash < 0.f) Flash = 0.f; }   // sky.cpp Update_0063ac70
    }

    // ---------------- precipitation
    static FString RainKey(const FWeather& Wt) { return FString::Printf(TEXT("%u|%s"), uint32(Wt.FormId), *Wt.Precipitation.Path); }
    bool LoadRain(ANvWorld& W, FRainSlot& S, const FWeather& Wt)
    {
        S.Reset(); S.Key = RainKey(Wt);
        if (Wt.Precipitation.Path.IsEmpty()) return false;
        FNif N; FString Er; if (!LoadNif(*W.GetReader(), Wt.Precipitation.Path, N, Er) || N.Particles.IsEmpty()) return false;
        const FNifParticles& P = N.Particles[0];
        // Object_ProcessAndReturnValue_00639780 = a uniform random in 0..1, NiSymmetricRandom_006397c0 in -1..1; one speed / angle sample per system (CreateParticleShape 0x00637890)
        const float Speed = P.Speed + P.SpeedVar * (Rng.FRand() - 0.5f), Decl = P.Decl + P.DeclVar * (Rng.FRand() * 2.f - 1.f), Plan = P.Planar + P.PlanarVar * (Rng.FRand() * 2.f - 1.f);
        const FVector Local = FVector(FMath::Sin(Decl) * FMath::Cos(Plan), FMath::Sin(Decl) * FMath::Sin(Plan), FMath::Cos(Decl)) * Speed;
        S.AxisX = FVector(P.AxisX.X, P.AxisX.Y, P.AxisX.Z); S.AxisY = FVector(P.AxisY.X, P.AxisY.Y, P.AxisY.Z);
        S.Vel = S.AxisX * Local.X + S.AxisY * Local.Y + FVector(P.AxisZ.X, P.AxisZ.Y, P.AxisZ.Z) * Local.Z;
        S.At = FVector(P.At.X, P.At.Y, P.At.Z); S.Box = FVector(P.Box.X, P.Box.Y, P.Box.Z); S.Radius = P.Radius; S.Life = FMath::Max(P.Life, 0.01f);
        S.Count = int32(FMath::Min(uint32(P.BirthRate * S.Life), 0xFFFFu / 4u));                  // count = (unsigned short) rate x ScaleMult; 4 vertices a quad (0xffff / 4)
        // start spot: box emitter = a point in width x height (CreateParticleShape: width * (rand - 0.5), height * (rand - 0.5)); cylinder / sphere = a point in the disc of its radius (width x sin / cos of rand x 2 pi)
        const bool bRound = P.Emitter.Contains(TEXT("Cylinder")) || P.Emitter.Contains(TEXT("Sphere"));
        if (bRound) S.Box = FVector(P.Box.X * 2.f, P.Box.X * 2.f, 0);
        for (int32 i = 0; i < S.Count; ++i)
        {
            if (bRound) { const float R2 = P.Box.X * Rng.FRand(), A2 = Rng.FRand() * 6.2831853f; S.Start.Add(FVector(R2 * FMath::Cos(A2), R2 * FMath::Sin(A2), 0)); }
            else S.Start.Add(FVector(S.Box.X * (Rng.FRand() - 0.5f), S.Box.Y * (Rng.FRand() - 0.5f), 0));
            S.Phase.Add(Rng.FRand());
        }
        if (!S.Ism && Plane)
        {
            S.MI = MakeMI(W, false);
            if (S.MI) { S.Ism = NewObject<UInstancedStaticMeshComponent>(&W); S.Ism->SetStaticMesh(Plane); S.Ism->SetMaterial(0, S.MI); S.Ism->SetAbsolute(true, true, true); S.Ism->SetupAttachment(W.GetRootComponent());
                S.Ism->SetCollisionEnabled(ECollisionEnabled::NoCollision); S.Ism->SetCastShadow(false); S.Ism->bAffectDynamicIndirectLighting = false; S.Ism->TranslucencySortPriority = 10; S.Ism->RegisterComponent(); }
        }
        const FString Tex = P.Look.Textures.Num() > 0 ? NvTexturePath(P.Look.Textures[0]) : FString();
        if (!S.Ism || !S.MI || !SetTex(W, S.MI, Tex, FString(), 0.f)) { S.Count = 0; return false; }
        TArray<FTransform> Tr; Tr.Init(FTransform(FQuat::Identity, FVector::ZeroVector, FVector::ZeroVector), S.Count);
        S.Ism->AddInstances(Tr, false, true, false);
        return true;
    }
    void RainTick(ANvWorld& W, float Dt, const FVector& Cam, const FRotator& CamRot)
    {
        const FNvSkyData& D = W.Sky(); bool bAny = false;
        const float AlphaNow = PrecipAlphaNow(D), AlphaPrev = D.bPrev ? PrecipAlphaPrev(D) : 0.f;
        for (int32 s = 0; s < 2; ++s)
        {
            FRainSlot& S = Rain[s]; const FWeather* Wt = s == 0 ? &D.W : (D.bPrev ? &D.Prev : nullptr); const float A = s == 0 ? AlphaNow : AlphaPrev;
            if (!Wt) { if (S.Ism) S.Reset(); continue; }
            if (S.Key != RainKey(*Wt)) LoadRain(W, S, *Wt);
            if (!S.Ism || S.Count <= 0) continue;
            const int32 Active = FMath::Clamp(int32(float(S.Count) * A), 0, S.Count);           // SetActive(perParticle * (unsigned short)(count * alpha))
            if (Active <= 0) { if (S.Active != 0) { S.Ism->SetVisibility(false); S.Active = 0; } continue; }
            bAny = true; S.Ism->SetVisibility(true);
            const double Cm = NvUnitCm;
            const FRotationMatrix CamM(CamRot);
            const FQuat Face = FRotationMatrix::MakeFromXZ(CamM.GetUnitAxis(EAxis::Y), CamM.GetUnitAxis(EAxis::Z)).ToQuat();   // quad x = camera right, quad up = camera up ("cam up", U_SpRainBody)
            const double Half = FMath::Max(double(S.Box.X) * Cm, 1.0), HalfY = FMath::Max(double(S.Box.Y) * Cm, 1.0);
            TArray<FTransform> Tr; Tr.SetNumUninitialized(S.Count);
            const FVector Eye = Cam;
            for (int32 i = 0; i < S.Count; ++i)
            {
                if (i >= Active) { Tr[i] = FTransform(FQuat::Identity, Eye, FVector::ZeroVector); continue; }
                const float U = FMath::Frac(S.Phase[i] + float(RainClock) / S.Life);
                const FVector Mdl = S.At + S.AxisX * S.Start[i].X + S.AxisY * S.Start[i].Y + S.Vel * (S.Life * U);   // game units, model frame (U_SpRainBody)
                FVector P = ToUE(Mdl) * Cm;
                double Dx = P.X - Eye.X, Dy = P.Y - Eye.Y;                                                       // wrap round the camera in the box
                Dx -= Half * FMath::FloorToDouble(Dx / Half + 0.5); Dy -= HalfY * FMath::FloorToDouble(Dy / HalfY + 0.5);
                Tr[i] = FTransform(Face, FVector(Eye.X + Dx, Eye.Y + Dy, Eye.Z + P.Z), FVector(double(S.Radius)));    // the quad mesh has half size 1 unit
            }
            S.Active = Active;
            S.Ism->BatchUpdateInstancesTransforms(0, Tr, true, true, true);
            S.MI->SetVectorParameterValue(TEXT("Tint"), W.SkyAtNow().Ambient);                                  // the shader's "ambient color" constant (U_SpRainBody)
            S.MI->SetScalarParameterValue(TEXT("Opacity"), 1.f);
        }
        if (bAny) RainClock += Dt;                                                                              // AddToGlobal(elapsed): the shader clock runs while a precipitation node exists
    }

    // ---------------- thunder (Sky::UpdateSound 0x0063d5e0, thunder sounds = WTHR SNAM type 3)
    void ThunderTick(ANvWorld& W, UNvGame* G)
    {
        const FNvSkyData& D = W.Sky(); const double Now = FPlatformTime::Seconds();
        if (Now - ThunderAt < NvThunderQuiet) return;                                                           // U_SpThunderPlay
        if (Now * 1000.0 < NextCheck) return;                                                                   // SkySound_HandleCheckTime(30)
        const FWeather* Ws[2] = { &D.W, D.bPrev ? &D.Prev : nullptr };
        int32 Count = 0; for (const FWeather* Wt : Ws) if (Wt) for (const FWeather::FSound& S : Wt->Sounds) if (S.Type == 3) ++Count;   // DAT_011ccb74 counts the thunder entries
        for (int32 w = 0; w < 2; ++w)
        {
            const FWeather* Wt = Ws[w]; if (!Wt) continue;
            for (const FWeather::FSound& S : Wt->Sounds)
            {
                if (S.Type != 3 || !S.Sound) continue;
                const uint32 Mod = uint32(Wt->ThunderFrequency) * uint32(Count);
                NextCheck = Now * 1000.0 + 30.0;
                if (!Mod) continue;                                                                             // the game divides by it (undefined at 0): no roll
                if (uint32(G->Script.Random.GetUnsignedInt()) % Mod != 0) continue;
                const float Weight = w == 0 ? ThunderWeightNow(*Wt, D.Blend) : ThunderWeightPrev(*Wt, D.Blend);
                if (Weight == 0.f) continue;
                G->OnSound.Broadcast(S.Sound, 0);                                                               // 2D, no volume (U_SpThunderPlay)
                ThunderAt = Now; FlashAt = Now; Flash = Weight;                                                 // m_fWeatherFade = fWeight; SkySoundData = now
                return;
            }
        }
    }
};
static FNvWorldPartReg GSkyPartsReg([]() -> TUniquePtr<FNvWorldPart> { return MakeUnique<FSkyParts>(); });

FVector NvWindNow(const ANvWorld& W) { return FVector(0.0, 1.0, 0.0) * double(WindMagnitude(W.Sky())); }    // Sky::UpdateWind 0x0063c490 (direction constant: U_SpWindDir)
float NvWeatherFlashNow(const ANvWorld&) { FSkyParts* P = FSkyParts::Self(); return P ? P->Flash : 0.f; }

// ---------------------------------------------------------------- the headless check
namespace
{
const TCHAR* FourCc(const TArray<uint8>& B, int32& W, int32& H)
{
    static TCHAR Buf[8]; W = H = 0;
    if (B.Num() < 128 || FMemory::Memcmp(B.GetData(), "DDS ", 4) != 0) return TEXT("?");
    H = int32(*reinterpret_cast<const uint32*>(B.GetData() + 12)); W = int32(*reinterpret_cast<const uint32*>(B.GetData() + 16));
    const uint32 Flags = *reinterpret_cast<const uint32*>(B.GetData() + 80);
    if (Flags & 4) { for (int i = 0; i < 4; ++i) Buf[i] = TCHAR(B[84 + i]); Buf[4] = 0; return Buf; }
    return (*reinterpret_cast<const uint32*>(B.GetData() + 80) & 1) ? TEXT("RGBA8") : TEXT("RGB8");
}

struct FCk
{
    UNvGameReader& R; FString& Rep; bool bPass = true; int32 Found = 0, Missing = 0, Tolerated = 0;   // Tolerated: a weather texture the files lack; the game then sets no texture on that layer (Clouds::Update: GetTexture returns null, nothing is assigned)
    // a looked-up asset: found / missing (missing fails the check)
    bool Asset(const FString& Path, const TCHAR* What, bool bTexture = false, bool bQuiet = false, bool bTolerated = false)
    {
        if (Path.IsEmpty()) return true;
        TArray<uint8> B; FString E; const FString P = bTexture ? NvTexturePath(Path) : MeshPath(Path);
        const bool bOk = R.ReadAsset(P, B, E);
        if (bOk) ++Found; else if (bTolerated) ++Tolerated; else { ++Missing; bPass = false; }
        if (!bOk)                                                                // near matches in the same folder (same first 6 letters of the name)
        {
            FString Dir, Base, Ext; FPaths::Split(P.Replace(TEXT("\\"), TEXT("/")), Dir, Base, Ext); const FString Pre = Base.Left(6).ToLower();
            for (const FString& A : R.ListAssets(Dir + TEXT("/"))) if (FPaths::GetBaseFilename(A).ToLower().StartsWith(Pre) || FPaths::GetBaseFilename(A).ToLower().Contains(Base.ToLower().Right(5))) Rep += FString::Printf(TEXT("      similar file: %s\n"), *A);
        }
        int32 W = 0, H = 0; const TCHAR* Fc = bOk && bTexture ? FourCc(B, W, H) : TEXT("");
        if (!bQuiet || !bOk) Rep += FString::Printf(TEXT("    %-9s %-62s %s%s\n"), What, *P, bOk ? TEXT("found") : bTolerated ? TEXT("absent from the game files (the game leaves that layer without a texture)") : TEXT("MISSING"), bOk && bTexture ? *FString::Printf(TEXT("  %dx%d %s"), W, H, Fc) : TEXT(""));
        return bOk;
    }
};

bool RunSkyPartsCheck(UNvGameReader& R, const FString&, FString& Rep)
{
    const double T0 = FPlatformTime::Seconds(); FCk K{ R, Rep };
    Rep += TEXT("NEW VEGAS CHECK SkyParts (data half: no actors, no UE objects)\n");
    int64 World = 0;
    for (const int64 Id : R.ListRecords(TEXT("WRLD"))) { FNvRecord Wr; FString E; if (R.ReadRecord(Id, Wr, E) && Wr.EditorId.Equals(TEXT("WastelandNV"), ESearchCase::IgnoreCase)) { World = Id; break; } }
    if (!World) { Rep += TEXT("FAIL: worldspace WastelandNV not found\n"); return false; }
    FNvSkyData D; FString Err;
    if (!NvLoadSkyData(R, World, D, Err)) { Rep += TEXT("FAIL: ") + Err + TEXT("\n"); return false; }
    FNvRecord Cr; FClimate C; FString E;
    if (!R.ReadRecord(D.Climate, Cr, E) || !NvReadClimate(R, Cr, C, E)) { Rep += TEXT("FAIL: climate unreadable\n"); return false; }
    const FCfg Cfg = LoadCfg(R);
    Rep += FString::Printf(TEXT("\nClimate %08X '%s': sunrise %.2f..%.2f sunset %.2f..%.2f h; moons: Masser %s, Secunda %s, phase length %u days; weathers %d\n"), uint32(D.Climate), *D.ClimateEdid, D.SunriseBegin, D.SunriseEnd, D.SunsetBegin, D.SunsetEnd,
        (C.MoonPhaseLengthAndFlags & 0x80) ? TEXT("yes") : TEXT("no"), (C.MoonPhaseLengthAndFlags & 0x40) ? TEXT("yes") : TEXT("no"), uint32(C.MoonPhaseLengthAndFlags & ~0xC0u), D.Entries.Num());

    // ---- fixed assets
    Rep += TEXT("\nASSETS the code names\n");
    FNif Clouds, StarsNif; FString Er;
    K.Asset(TEXT("meshes\\sky\\clouds.nif"), TEXT("clouds"));
    if (LoadNif(R, TEXT("meshes\\sky\\clouds.nif"), Clouds, Er))
    {
        Rep += FString::Printf(TEXT("  Clouds.nif: %d shapes (layers used: %d, max 4)\n"), Clouds.Shapes.Num(), FMath::Min(4, Clouds.Shapes.Num()));
        for (int32 i = 0; i < Clouds.Shapes.Num(); ++i) { const FNifShape& S = Clouds.Shapes[i]; FBox B(ForceInit); for (const FVector3f& P : S.Pos) B += FVector(P.X, P.Y, P.Z);
            Rep += FString::Printf(TEXT("    layer %d '%s' type %s: %d points, %d tris, bounds game units %.0f..%.0f x %.0f..%.0f x %.0f..%.0f, alpha prop %s flags %04X, shader %s sky type %d, tex %s\n"), i, *S.Name, *S.Type, S.Pos.Num(), S.Index.Num() / 3,
                B.Min.X, B.Max.X, B.Min.Y, B.Max.Y, B.Min.Z, B.Max.Z, S.bAlpha ? TEXT("yes") : TEXT("no"), S.AlphaFlags, *S.Shader, S.SkyType, S.Textures.Num() ? *S.Textures[0] : TEXT("(none)")); }
    }
    else { Rep += TEXT("  Clouds.nif unreadable: ") + Er + TEXT("\n"); K.bPass = false; }
    // the dome: every point's vertex colour weights Horizon (r), Sky-Lower (g), Sky-Upper (b) (SKY.vso)
    { FNif Dome; K.Asset(TEXT("meshes\\sky\\atmosphere.nif"), TEXT("dome"));
      if (LoadNif(R, TEXT("meshes\\sky\\atmosphere.nif"), Dome, Er))
      {
          Rep += FString::Printf(TEXT("  Atmosphere.nif: %d shapes\n"), Dome.Shapes.Num());
          int32 Coloured = 0;
          for (int32 i = 0; i < Dome.Shapes.Num(); ++i)
          {
              const FNifShape& S = Dome.Shapes[i]; FBox B(ForceInit); for (const FVector3f& P : S.Pos) B += FVector(P.X, P.Y, P.Z);
              Coloured += S.Color.Num() == S.Pos.Num() ? 1 : 0;
              Rep += FString::Printf(TEXT("    shape %d '%s' type %s: %d points, %d tris, %s, bounds %.0f..%.0f x %.0f..%.0f x %.0f..%.0f, alpha flags %04X, shader %s sky type %d\n"), i, *S.Name, *S.Type, S.Pos.Num(), S.Index.Num() / 3,
                  S.Color.Num() == S.Pos.Num() ? TEXT("vertex colours") : TEXT("NO vertex colours"), B.Min.X, B.Max.X, B.Min.Y, B.Max.Y, B.Min.Z, B.Max.Z, S.AlphaFlags, *S.Shader, S.SkyType);
              // the weights by height: top, horizon, bottom point (rgba bytes)
              int32 Top = 0, Bot = 0, Mid = 0; for (int32 v = 1; v < S.Pos.Num(); ++v) { if (S.Pos[v].Z > S.Pos[Top].Z) Top = v; if (S.Pos[v].Z < S.Pos[Bot].Z) Bot = v; if (FMath::Abs(S.Pos[v].Z) < FMath::Abs(S.Pos[Mid].Z)) Mid = v; }
              if (S.Color.Num() == S.Pos.Num())
                  for (const int32 v : { Top, Mid, Bot }) Rep += FString::Printf(TEXT("      point z %.0f: weights horizon %d, sky-lower %d, sky-upper %d, alpha %d\n"), S.Pos[v].Z, S.Color[v].R, S.Color[v].G, S.Color[v].B, S.Color[v].A);
          }
          if (Coloured == 0) { Rep += TEXT("FAIL: the dome has no vertex colours (its weights)\n"); K.bPass = false; }
          FNvSkyData Dw = D; Dw.bPrev = false; Dw.Blend = 1.f; FNvRecord Wr; FString We;   // the climate's first weather, alone
          if (D.Entries.Num() && R.ReadRecord(D.Entries[0].Weather, Wr, We)) NvReadWeather(R, Wr, Dw.W, We);
          Rep += FString::Printf(TEXT("  dome colours at noon, weather %s (UE linear): "), *Wr.EditorId);
          for (const int32 Row : { 8, 7, 0 }) { const FLinearColor Cl = WeatherColour(Dw, Row, 12.f); Rep += FString::Printf(TEXT("row %d = %.3f %.3f %.3f  "), Row, Cl.R, Cl.G, Cl.B); }
          Rep += TEXT("\n");
      }
      else { Rep += TEXT("  Atmosphere.nif unreadable: ") + Er + TEXT("\n"); K.bPass = false; } }
    Rep += FString::Printf(TEXT("  stars model (climate MODL): '%s'\n"), *C.Model.Path);
    if (C.Model.Path.IsEmpty() || !K.Asset(C.Model.Path, TEXT("stars"))) { Rep += TEXT("  stars: no model named by the climate or file missing\n"); if (!C.Model.Path.IsEmpty()) K.bPass = false; }
    else if (LoadNif(R, C.Model.Path, StarsNif, Er))
    {
        Rep += FString::Printf(TEXT("  stars nif: %d shapes, %d particle systems\n"), StarsNif.Shapes.Num(), StarsNif.Particles.Num());
        for (int32 i = 0; i < StarsNif.Shapes.Num(); ++i) { const FNifShape& S = StarsNif.Shapes[i]; FBox B(ForceInit); for (const FVector3f& P : S.Pos) B += FVector(P.X, P.Y, P.Z);
            Rep += FString::Printf(TEXT("    shape %d '%s' type %s: %d points, %d tris, bounds %.0f..%.0f x %.0f..%.0f x %.0f..%.0f, alpha flags %04X, shader %s sky type %d\n"), i, *S.Name, *S.Type, S.Pos.Num(), S.Index.Num() / 3, B.Min.X, B.Max.X, B.Min.Y, B.Max.Y, B.Min.Z, B.Max.Z, S.AlphaFlags, *S.Shader, S.SkyType);
            for (const FString& T : S.Textures) K.Asset(T, TEXT("star tex"), true); }
    }
    K.Asset(C.SunTexture, TEXT("sun disc"), true); K.Asset(C.SunGlareTexture, TEXT("sun glare"), true);
    Rep += FString::Printf(TEXT("  sun disc half size %.0f units (fSunBaseSize), glare half size %.0f (fSunGlareSize); glare scale min %.2f, reduce speed %.1f/s\n"), Cfg.SunBase, Cfg.SunGlare, Cfg.GlareMin, Cfg.GlareSpeed);
    K.Asset(TEXT("textures\\sky\\moonshadow.dds"), TEXT("moon shadow"), true);

    // ---- stars alpha
    Rep += TEXT("\nSTARS alpha (Stars::Update) by hour: ");
    for (const float H : { 0.f, 5.f, 6.f, 7.f, 12.f, 18.f, 19.f, 20.f, 22.f }) Rep += FString::Printf(TEXT("%.0fh=%.3f  "), H, StarsAlpha(D, H));
    Rep += FString::Printf(TEXT("\n  rotation: fStarsRotateDays %.2f about (%.0f,%.0f,%.0f); angle at day 1 / 12h = %.4f rad\n"), Cfg.StarsDays, Cfg.StarsAxis.X, Cfg.StarsAxis.Y, Cfg.StarsAxis.Z, StarsAngle(Cfg, 1, 12));

    // ---- moons
    Rep += TEXT("\nMOONS phase + texture by day (phase = (days % (len * 8)) / len; index 4 = no texture)\n");
    for (int32 Day = 0; Day <= 10; ++Day)
    {
        const int32 Ph = MoonPhase(C, Day);
        Rep += FString::Printf(TEXT("  day %2d: phase %d  Masser %s  Secunda %s\n"), Day, Ph, MoonTexture(TEXT("Masser"), Ph).IsEmpty() ? TEXT("(none)") : *MoonTexture(TEXT("Masser"), Ph), MoonTexture(TEXT("Secunda"), Ph).IsEmpty() ? TEXT("(none)") : *MoonTexture(TEXT("Secunda"), Ph));
    }
    for (int32 m = 0; m < 2; ++m)
    {
        if (!(C.MoonPhaseLengthAndFlags & (m == 0 ? 0x80 : 0x40))) continue;
        for (int32 Ph = 0; Ph < 8; ++Ph) { const FString T = MoonTexture(Cfg.Moon[m].Name, Ph); if (!T.IsEmpty()) K.Asset(T, TEXT("moon"), true, true); }
        const FMoonCfg& Mc = Cfg.Moon[m];
        Rep += FString::Printf(TEXT("  %s: size %d, fade %.0f..%.0f, early %.1f, speed %.2f, z offset %.0f; angle / visibility at day 1: "), Mc.Name, Mc.Size, Mc.FadeStart, Mc.FadeEnd, Mc.EarlyFade, Mc.Speed, Mc.ZOffset);
        for (const float H : { 0.f, 6.f, 12.f, 18.f }) { const float P = MoonAngle(Mc, 1, H); Rep += FString::Printf(TEXT("%.0fh pos %.1f vis %.2f  "), H, P, MoonVisible(Mc, P)); }
        Rep += TEXT("\n");
    }

    // ---- weathers
    Rep += TEXT("\nWEATHERS of the climate\n");
    TSet<int64> Seen;
    // precipitation model, its particle numbers, WTHR sounds, thunder numbers (one weather)
    auto Details = [&](const FWeather& Wt)
    {
        if (!Wt.Precipitation.Path.IsEmpty())
        {
            Rep += FString::Printf(TEXT("    precipitation model '%s': begin fade in %.3f of the blend, end fade out %.3f\n"), *Wt.Precipitation.Path, PrecipBegin(Wt), PrecipEnd(Wt));
            FNif N; FString Pe;
            if (K.Asset(Wt.Precipitation.Path, TEXT("precip")) && LoadNif(R, Wt.Precipitation.Path, N, Pe))
            {
                Rep += FString::Printf(TEXT("      nif: %d particle systems\n"), N.Particles.Num());
                for (const FNifParticles& P : N.Particles)
                {
                    Rep += FString::Printf(TEXT("      emitter %s box %.0f x %.0f x %.0f at (%.0f,%.0f,%.0f) speed %.1f +-%.1f decl %.3f +-%.3f planar %.3f +-%.3f radius %.2f life %.2f s birth rate %.1f/s -> particles %d (max %d) tex %s\n"), *P.Emitter, P.Box.X, P.Box.Y, P.Box.Z, P.At.X, P.At.Y, P.At.Z, P.Speed, P.SpeedVar, P.Decl, P.DeclVar, P.Planar, P.PlanarVar, P.Radius, P.Life, P.BirthRate, int32(P.BirthRate * P.Life), P.Max, P.Look.Textures.Num() ? *P.Look.Textures[0] : TEXT("(none)"));
                    for (const FString& T : P.Look.Textures) K.Asset(T, TEXT("rain tex"), true);
                }
            }
        }
        for (const FWeather::FSound& S : Wt.Sounds)
        {
            FNvRecord Sr; FString Se; const bool bOk = S.Sound && R.ReadRecord(S.Sound, Sr, Se);
            Rep += FString::Printf(TEXT("    sound %08X %s type %u (%s) %s\n"), uint32(S.Sound), bOk ? *Sr.EditorId : TEXT("?"), S.Type, S.Type == 3 ? TEXT("thunder") : S.Type == 1 ? TEXT("precipitation") : S.Type == 2 ? TEXT("wind") : TEXT("default"), bOk ? TEXT("found") : TEXT("MISSING"));
            if (S.Type == 3 && !bOk) K.bPass = false;
        }
        int32 Th = 0; for (const FWeather::FSound& S : Wt.Sounds) if (S.Type == 3) ++Th;
        if (Th) Rep += FString::Printf(TEXT("    thunder: frequency %u, fade in at %.3f, out at %.3f of the blend; roll 1 in (frequency x thunder entries = %u) every 30 ms check\n"), Wt.ThunderFrequency, float(Wt.ThunderBeginFadeIn) / 255.f * 0.999f, float(Wt.ThunderEndFadeOut) / 255.f * 0.999f + 0.001f, uint32(Wt.ThunderFrequency) * uint32(Th));
    };
    auto TypeOf = [](const FWeather& Wt) { return (Wt.Flags & 8) ? TEXT("snow") : (Wt.Flags & 4) ? TEXT("rainy") : (Wt.Flags & 2) ? TEXT("cloudy") : (Wt.Flags & 1) ? TEXT("pleasant") : TEXT("none"); };
    for (const FClimate::FWeatherEntry& En : D.Entries)
    {
        if (!En.Weather || Seen.Contains(En.Weather)) continue; Seen.Add(En.Weather);
        FNvRecord Wr; FWeather Wt; if (!R.ReadRecord(En.Weather, Wr, E) || !NvReadWeather(R, Wr, Wt, E)) { Rep += FString::Printf(TEXT("  %08X unreadable\n"), uint32(En.Weather)); K.bPass = false; continue; }
        Rep += FString::Printf(TEXT("  %s (%08X) chance %d%s flags %02X (%s) wind %.3f  cloud layers LNAM %u  glare %.3f\n"), *Wt.EditorId, uint32(En.Weather), En.Chance, En.Global ? TEXT("+global") : TEXT(""), Wt.Flags, TypeOf(Wt), float(Wt.WindSpeed) / 255.f, Wt.MaxCloudLayers, float(Wt.SunGlare) / 255.f);
        for (int32 i = 0; i < 4; ++i)
        {
            if (Wt.CloudTexture[i].IsEmpty()) continue;
            Rep += FString::Printf(TEXT("    cloud layer %d: speed byte %d -> %.5f/s  colours noon %08X night %08X\n"), i, Wt.CloudSpeed.IsValidIndex(i) ? int32(Wt.CloudSpeed[i]) : -1, Wt.CloudSpeed.IsValidIndex(i) ? float(Wt.CloudSpeed[i]) / 255.f * Cfg.CloudSpeedMax : 0.f, CloudColorRaw(Wt, i, 1), CloudColorRaw(Wt, i, 3));
            K.Asset(Wt.CloudTexture[i], TEXT("cloud tex"), true, false, true);
        }
        Details(Wt);
    }
    // the other weathers of the game (regions override the climate's list): those with rain / snow / thunder
    Rep += TEXT("\nOTHER WEATHERS with a precipitation model, thunder, or the rainy / snow flag (region weathers)\n");
    for (const int64 Id : R.ListRecords(TEXT("WTHR")))
    {
        if (Seen.Contains(Id)) continue;
        FNvRecord Wr; FWeather Wt; if (!R.ReadRecord(Id, Wr, E) || !NvReadWeather(R, Wr, Wt, E)) continue;
        bool bThunder = false; for (const FWeather::FSound& S : Wt.Sounds) if (S.Type == 3) bThunder = true;
        if (Wt.Precipitation.Path.IsEmpty() && !bThunder && !(Wt.Flags & 12)) continue;
        Rep += FString::Printf(TEXT("  %s (%08X) flags %02X (%s) wind %.3f\n"), *Wt.EditorId, uint32(Id), Wt.Flags, TypeOf(Wt), float(Wt.WindSpeed) / 255.f);
        { FString Sigs; for (const FNvField& F : Wr.Fields) { Sigs += F.Signature + TEXT(" "); if (F.Signature == TEXT("MODL")) Sigs += FString::Printf(TEXT("(%d bytes) "), F.Bytes.Num()); } Rep += FString::Printf(TEXT("    record fields: %s\n"), *Sigs); }
        Details(Wt);
    }
    { int32 Total = 0, WithModel = 0, Rainy = 0; for (const int64 Id : R.ListRecords(TEXT("WTHR"))) { FNvRecord Wr; FWeather Wt; if (!R.ReadRecord(Id, Wr, E) || !NvReadWeather(R, Wr, Wt, E)) continue; ++Total; if (!Wt.Precipitation.Path.IsEmpty()) ++WithModel; if (Wt.Flags & 12) ++Rainy; }
      Rep += FString::Printf(TEXT("all WTHR records of the load order: %d, with a precipitation model (MODL): %d, with the rainy / snow flag: %d\n"), Total, WithModel, Rainy);
      TArray<FString> Wm = R.ListAssets(TEXT("meshes/weather/")); Rep += FString::Printf(TEXT("meshes/weather/ in the game files: %d files"), Wm.Num()); for (int32 i = 0; i < Wm.Num() && i < 12; ++i) Rep += TEXT(" ") + Wm[i]; Rep += TEXT("\n"); }
    Rep += FString::Printf(TEXT("\nassets looked up through the reader: %d found, %d missing, %d weather cloud textures absent from the game files (tolerated)\n"), K.Found, K.Missing, K.Tolerated);
    Rep += TEXT("\nWIND: magnitude = WTHR DATA wind speed / 255 (blended); direction (0, 1)\n");

    Rep += TEXT("\nSOURCES (every number)\n");
    static const TCHAR* Src[] = {
        TEXT("cloud layers: Clouds::Initialize 0x00633ed0 (Meshes\\Sky\\Clouds.nif, one layer per geometry child, SetCloudCount max 4 0x006340e0); textures DNAM / CNAM / ANAM / BNAM (TESWeather::LoadForm 0x00580990), Clouds::Update 0x00634110 loads path + name"),
        TEXT("cloud speed: GetCloudLayerSpeed(i, fWeatherCloudSpeedMax 0.1 (exe 0x101e2bc), 0) blended by weather share; delta = wind * dt * speed (Clouds::Update); formula of GetCloudLayerSpeed unproven (U_SpCloudSpeed)"),
        TEXT("cloud colours: PNAM 4 layers x 6 times, GetCloudColor 0x0063bc60 (fallbacks 0x9b9b9b day, 0x1c140f night, 0x5b4b46 sunrise, 0x6c5953 sunset), blended as sky.cpp UpdateColors 0x0063b120 / QueryTwoSources 0x0063bb70 / SetColor 0x0063c690"),
        TEXT("stars: Stars::Update 0x00640020 (fade hours from Sky_GetSunsetBegin / GetEndSunsetColors / Sky_GetSunriseEnd / GetBeginSunriseColors, colour = WTHR colour row 6, rotation fStarsRotateDays 4 (exe 0x101e570) about fStarsRotateX/Y/ZAxis 0,0,1); model = climate MODL (HandleClimateChange 0x0063ca20 -> LoadGeometry 0x0063fdb0)"),
        TEXT("moons: Moon::Moon 0x00634a70 (names Masser / Secunda exe 0x104eeb0 / 0x104eea8, paths \\Textures\\Sky\\%s_%s.dds with full, three_wan, half_wan, one_wan, -, one_wax, half_wax, three_wax), GMSTs fMasser* / fSecunda* / iMasserSize 94 / iSecundaSize 40 (exe defaults listed above), Moon::Update 0x00636020 (pos 90 + speed * 60 per hour, 360 wrap), GetMoonVisibility 0x006366d0, IsMoonVisible 0x006368f0 (phase), TESClimate UsesMasser 0x0063d000 (bit 7) / UsesSecunda 0x0063d020 (bit 6) / phase days 0x00636980 (& ~0xC0), Moon::Initialize 0x00634e20 (quad +-iSize at (0, 512, 0), blend src alpha / one)"),
        TEXT("sun: SunUpdate::UpdateSun 0x00641830 (disc alpha, glare alpha = WTHR sun glare byte / 255 x blend x disc, glare scale (1 - occlusion)^2 at fSunReduceGlareSpeed 4, min fSunMinimumGlareScale 0.25), Sun::Init 0x00640810 (quad half sizes fSunBaseSize:Weather 250 (exe 0x101b2d0), fSunGlareSize:Weather 350 (0x104f3a0)), colour = WTHR colour row 5 (Sun, Sky + 0x78), textures climate FNAM / GNAM (HandleClimateChange)"),
        TEXT("precipitation: Precipitation::Update 0x00636ed0 (alpha from blend: (blend - begin) / (1 - begin), begin = GetWeatherData(6, 0.999, 0) 0x004ed230; previous weather 1 - blend / end, end = GetWeatherData(7, 1, 0.001); hidden in Sky modes 0 / 1 or under water), Precipitation::Load 0x00636c40 (WTHR MODL nif), CreateParticleShape 0x00637890 (count, box, speed, angles, quad size), weather type flags: 1 pleasant 0x0059e7d0, 2 cloudy 0x0059e8c0, 4 rainy 0x004ed270, 8 snow 0x0059eb40"),
        TEXT("thunder: Sky::UpdateSound 0x0063d5e0 (SNAM type 3; roll DialogueRandom() % (DATA thunder frequency x thunder entries) == 0 at the 30 ms check; weight from DATA thunder begin / end fade via GetWeatherData(8, 0.999, 0) / (9, 1, 0.001)); Sky_ActivateWeatherSounds 0x0063ddb0 (entry count DAT_011ccb74); flash fade fWeatherFlashDuration 0.25 (exe 0x101622c)"),
        TEXT("wind: Sky::UpdateWind 0x0063c490 (GetWeatherData(0, 1, 0) blended by weather share; direction DAT_011a9b50 / 54 = 0, 1 in the exe data section)"),
        TEXT("sky mode: Sky::SetMode 0x0063a3f0, SKY_MODE (0 none, 1 interior, 2 fake exterior, 3 full); objects drawn in modes 2 / 3 only (Clouds / Stars / Moon / Sun Update)") };
    for (const TCHAR* S : Src) Rep += FString::Printf(TEXT("  %s\n"), S);
    int32 N = 0; FString List;
    for (const FNvUnproven::FRow& Rw : FNvUnproven::All()) if (Rw.Area == TEXT("SkyParts")) { ++N; List += FString::Printf(TEXT("  [SkyParts] %s\n      %s\n"), *Rw.What, *Rw.Searched); }
    Rep += FString::Printf(TEXT("\n=== UNPROVEN rows of this area: %d ===\n%s"), N, *List);
    Rep += FString::Printf(TEXT("\nNEW VEGAS CHECK SkyParts %s (%.1fs total)\n"), K.bPass ? TEXT("PASS") : TEXT("FAIL"), FPlatformTime::Seconds() - T0);
    return K.bPass;
}
}
static FNvCheck GSkyPartsCheck(TEXT("SkyParts"), &RunSkyPartsCheck);
