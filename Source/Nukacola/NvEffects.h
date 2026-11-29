// New Vegas screen and reference effects: effect shaders (EFSH), image-space modifiers (IMAD), the screen blood splatter.
//  NvEffects.cpp  the data half (records -> typed data, the game's own maths), the live state on UNvGame (UNvGame::Fx), the UE side (a world part), the "Effects" check
// Logic never touches UE actors: script commands change UNvGame::Fx through the NvFx* calls below and the world part shows it.
#pragma once
#include "CoreMinimal.h"

class UNvGame;
class UNvGameReader;

namespace NvFx
{
// A linear key (NiAnimationKey::LINKEY): float keys use V[0], colour keys V = r g b a. Time is 0..1 of the modifier's duration.
struct FKey { float Time = 0, V[4] = {0, 0, 0, 0}; };
float KeyAt(const TArray<FKey>& Keys, float Time, int32 Channel = 0);

// ---------------------------------------------------------------- IMAD (TESImageSpaceModifier::Load 0x0052d510)
enum { ImodRows = 21 };                       // 0..13 HDR, 14..16 bloom, 17..20 cinematic (TESImageSpaceModifier::Apply 0x00531720)
struct FImod
{
    int64 Id = 0; FString EditorId;
    bool bAnimatable = false; float Duration = 0;          // DNAM +0 / +4 (ImageSpaceModifierEffectData m_bOverride / fDuration)
    bool bRadialUseTarget = false; FVector2f RadialCenter = FVector2f(0.5f, 0.5f);   // DNAM +200 / +204
    bool bDofUseTarget = false; uint8 DofMode = 0;         // DNAM +224 / +225
    TArray<FKey> Param[ImodRows][2];                       // "\xNNIAD": row = byte & 0x3f, column = (byte & 0xc0) >> 6; column 0 multiplies, column 1 adds (ImageSpaceManager 0x00b8cb30)
    TArray<FKey> Tint, Fade;                               // TNAM, NAM3 (colour keys)
    TArray<FKey> Blur, DoubleVision;                       // BNAM, VNAM
    TArray<FKey> RadialStrength, RadialRampUp, RadialStart, RadialRampDown, RadialDownStart;   // RNAM SNAM UNAM NAM1 NAM2
    TArray<FKey> DofStrength, DofDistance, DofRange, MotionBlur;                               // WNAM XNAM YNAM NAM4
    int64 IntroSound = 0, OutroSound = 0;                  // RDSD, RDSI
    int32 BadCounts = 0;                                   // subrecords whose size does not match the DNAM count
    int32 DataSize = 0;                                    // DNAM bytes (244 = the full struct; older records are shorter)
};
bool ReadImod(const UNvGameReader& Reader, int64 FormId, FImod& Out, FString& Error);

// What the screen gets this frame (ImageSpaceManager's current parameter data after EndParamModifiers 0x00b8d020).
struct FScreen
{
    float Cine[4] = {1.f, 0.5f, 1.f, 1.f};    // saturation, contrast average luminance, contrast, brightness. Engine defaults: ImageSpaceManager init, imagespacemanager.cpp DAT_011ff940 (m_afColorAndAlphaParameters[0..3] = 1, 0.5, 1, 1)
    FLinearColor Tint = FLinearColor(1, 1, 1, 0), Fade = FLinearColor(1, 1, 1, 0);   // same init: [4..7] = 1,1,1,0 and [8..11] = 1,1,1,0
    float Blur = 0, DoubleVision = 0, MotionBlur = 0;
    float RadialStrength = 0, RadialRampUp = 0, RadialStart = 0, RadialRampDown = 0, RadialDownStart = 0; FVector2f RadialCenter = FVector2f(0.5f, 0.5f);
    float DofStrength = 0, DofDistance = 0, DofRange = 0; uint8 DofMode = 0;
    // running sums (BeginParamModifiers 0x00b8b9a0 .. EndParamModifiers)
    FLinearColor TintSum = FLinearColor(0, 0, 0, 0), FadeSum = FLinearColor(0, 0, 0, 0); float TintTop = 0, FadeTop = 0;
    bool IsIdentity() const { return Cine[0] == 1.f && Cine[1] == 0.5f && Cine[2] == 1.f && Cine[3] == 1.f && Tint.A <= 0.f && Fade.A <= 0.f; }
};
void ScreenBegin(FScreen& S);
void ScreenApply(const FImod& M, float EffectTime, float Strength, FScreen& S);   // EffectTime 0..1 (0 when the modifier is not animatable)
void ScreenEnd(FScreen& S);
FLinearColor CinematicPixel(const FScreen& S, const FLinearColor& In);            // the game's ISCinematic.pso on one pixel (game gamma space)

// ---------------------------------------------------------------- EFSH (TESEffectShader::Load 0x00505e70, EffectShaderData)
struct FEnvelope { float FadeIn = 0, Full = 0, FadeOut = 0, Persist = 0, PulseAmp = 0, PulseFreq = 0, FullRatio = 1; };
struct FShader
{
    int64 Id = 0; FString EditorId, FillTexture, ParticleTexture, HolesTexture;   // ICON, ICO2, NAM7 (under "Textures\")
    uint8 Flags = 0;                          // 0x01 no membrane shader, 0x08 no particle shader, 0x10 edge colour inverse, 0x20 skin only (MagicShaderHitEffect::Init 0x0081fc70, CreateEffectData 0x00507830, ApplyShaderToTree 0x00507b40)
    uint32 SrcBlend = 5, BlendOp = 1, ZTest = 3, DestBlend = 6;   // D3DBLEND / D3DBLENDOP values; defaults EffectShaderData::Initialize 0x00506510
    FColor FillColor = FColor::White, EdgeColor = FColor::White;
    FEnvelope Fill, Edge;
    float TexAnimU = 0, TexAnimV = 0, EdgeFalloff = 1;
    float ParticleFullBirthRatio = 1, ParticlePersistBirthRatio = 1;   // counts after the Load rule (ratio in (0,1] x the particle count)
    int32 DataSize = 0;
    bool HasMembrane() const { return !(Flags & 0x01); }
    bool HasParticles() const { return !(Flags & 0x08); }
};
bool ReadShader(const UNvGameReader& Reader, int64 FormId, FShader& Out, FString& Error);
// Envelope::UpdateEnvelope 0x005082b0: one step of a fill / edge alpha. Rate = frame seconds, Elapsed = seconds since the effect began, bReleasing = the effect is ending.
float EnvelopeStep(float Current, float Rate, float Elapsed, bool bReleasing, const FEnvelope& E);
float Pulse(const FEnvelope& E, float Time);  // TESEffectShader_CalculateFillAlphaPulse 0x00508240 / EdgeAlphaPulse 0x005081d0

struct FShaderRun                              // one MagicShaderHitEffect made by PlayMagicShaderVisuals
{
    int64 Ref = 0, Shader = 0; FShader Data;
    float Age = 0, Elapsed = 0, Duration = FLT_MAX;   // m_fFirstFloatValue, m_fEffectShaderScale, m_fParticleParameter5 (a negative script duration = never ends by itself)
    bool bReleasing = false;                   // bWasPlaying
    float FillBase = 0, EdgeBase = 0, FillAlpha = 0, EdgeAlpha = 0, U = 0, V = 0;   // ShaderUpdate::UpdateShaderState 0x00507e30
};
bool ShaderStep(FShaderRun& R, float Dt);      // false = finished (remove)

// ---------------------------------------------------------------- screen blood (ScreenSplatter 0x004e0330 / 0x004e0110, CreateScatterShapes 0x004e08a0)
struct FSplatSettings
{
    bool bEnabled = true; int32 MaxCount = 10;
    float Duration = 5.f, FadeStart = 0.8f, FlareMult = 1.f, FlareOffsetScale = 0.43f, FlareSize = 0.065f;
    float MinSize = 0.025f, MaxSize = 0.125f, MinOpacity = 0.1f, MaxOpacity = 1.f, MinOpacity2 = 0.1f, MaxOpacity2 = 1.f, OpacityChance = 0.8f;
    float CountBase = 2.f, CountDamageBase = 0.f, CountDamageMult = 0.1f, CountRandomMargin = 1.f;
    FString AlphaTexture, ColorTexture, FlareTexture;
    FString Sources;                           // one line per setting: record or exe default (for the report)
};
void ReadSplatSettings(UNvGameReader& Reader, FSplatSettings& Out);
struct FSplat { FVector2f Pos = FVector2f::ZeroVector, Uv = FVector2f::ZeroVector; float Half = 0, Opacity = 0; };   // Pos / Half in the splatter camera's frustum units: y -0.5..0.5, x -0.5 x aspect..0.5 x aspect
struct FSplatGroup { TArray<FSplat> Quads; float Age = 0, Life = 0, Alpha = 1; };
}

// The live effect state, owned by UNvGame (UNvGame::Fx).
struct FNvFxState
{
    struct FImodInst { int64 Form = 0; float Strength = 1, Start = -10001.f; NvFx::FImod Data; };   // ImageSpaceModifierInstanceForm; start -10001 = not applied yet (DAT_0102d270)
    TArray<FImodInst> Imods; bool bImodsEnabled = true;    // SetImageSpaceModifiersEnable (TESImageSpaceModifier_GetEnable in Main_OnIdle_UpdateImageSpace 0x0086fd90)
    float Clock = 0;                                       // DAT_011c96fc: TESImageSpaceModifier_AdvanceCurrentTime 0x0086ff50 adds the frame seconds, not in menu mode
    bool bScreenLive = true;                               // UE side: false while the player's cell is still being built. The game shows no frames while it loads (and its clock only moves in Main_OnIdle), so the clock waits; headless = always true
    NvFx::FScreen Screen;
    TArray<NvFx::FShaderRun> Shaders;
    NvFx::FSplatSettings Splat; bool bSplatRead = false;
    TArray<NvFx::FSplatGroup> Splats; int32 SplatCount = 0; float SplatGlobalAlpha = 1.f;
    // reference fade (BSFadeNode): alpha of a reference fading out before its delayed disable, or fading in after an enable
    struct FFade { float Alpha = 1.f; bool bOut = false, bHold = false; };
    TMap<int64, FFade> Fades; TSet<int64> FadeHold; float FadeInTime = 1.2f, FadeOutTime = 1.2f; bool bFadeRead = false;
    TMap<int64, TMap<FString, FString>> RefTextures;       // SwapTextureOnRef: reference -> node name -> "Textures\\<name>.dds" (the node's diffuse texture; kept, not yet drawn)
    int32 Serial = 0;                                      // bumped on every change the UE side must look at
};

// What the script commands and the game call (all change UNvGame::Fx only).
bool NvFxApplyImod(UNvGame& G, int64 ImodForm, float Strength);          // ImageSpaceModifierInstanceForm::Trigger 0x005299a0
int32 NvFxRemoveImod(UNvGame& G, int64 ImodForm);                        // ImageSpaceModifierInstanceForm::Stop 0x00529c90; returns how many were removed
bool NvFxImodActive(UNvGame& G, int64 ImodForm);
bool NvFxPlayShader(UNvGame& G, int64 Ref, int64 ShaderForm, float Duration);   // Cmd_PlayMagicShaderVisuals_Execute 0x005d1b80
int32 NvFxStopShader(UNvGame& G, int64 Ref, int64 ShaderForm);           // ProcessLists_FinishMagicShaderHitEffect 0x00974a50
int32 NvFxScreenBlood(UNvGame& G, int32 Requested, float Time);          // ScreenSplatter_Activate 0x004e0330; returns the quads made
int32 NvFxBloodCountForDamage(UNvGame& G, float Damage);                 // ComputeScaledSettingSum 0x00647ae0 (Actor_CreateBlood 0x0088e8d0, player only)
void NvFxFadeOutThenDisable(UNvGame& G, int64 Ref);                      // the fade-disable list of Script_RunDelayedScriptActionsOnReferences 0x005aa720: disabled once the fade node is no longer visible
void NvFxFadeHold(UNvGame& G, int64 Ref);                                // Disable with a negative fade argument: queued on the fade list but the node is not set fading (Cmd_Disable_Execute 0x005c45e0 tests iFade > 0)
void NvFxFadeIn(UNvGame& G, int64 Ref);                                  // Enable with fade (the default): the node fades in
void NvFxFadeCancel(UNvGame& G, int64 Ref);                              // Enable: Script_RemoveDelayedScriptActionReference + the node's LOD type back from 9
float NvFxRefAlpha(const UNvGame& G, int64 Ref);                         // 1 = fully shown; for the UE side
void NvFxAdvance(UNvGame& G, float Dt);                                  // one frame: Main_OnIdle_UpdateImageSpace 0x0086fd90, MagicShaderHitEffect::Update 0x00820f30, ScreenSplatter_Update 0x004e0110
