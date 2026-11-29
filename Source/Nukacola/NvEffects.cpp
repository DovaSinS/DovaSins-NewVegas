// NvEffects.cpp: effect shaders (EFSH), image-space modifiers (IMAD), the screen blood splatter. See NvEffects.h.
// Game sources (decompile fnv_decomp):
//  IMAD   tesimagespacemodifier.cpp Load 0x0052d510, ResetFormData 0x0052bd40, Apply 0x00531720, IsExpired 0x005316c0; imagespacemodifierinstance.cpp Trigger 0x005299a0, Stop 0x00529c90,
//         Apply 0x005297e0; main.cpp Main_OnIdle_UpdateImageSpace 0x0086fd90; imagespacemanager.cpp 0x00b8cb30 / 0x00b8b540 / 0x00b8b610 / 0x00b8b9a0 / 0x00b8d020
//  EFSH   teseffectshader.cpp Load 0x00505e70, CreateEffectData 0x00507830, UpdateShaderState 0x00507e30, ApplyShaderToTree 0x00507b40; magicshaderhiteffect.cpp Init 0x0081fc70, Update 0x00820f30;
//         staging blk_00500000_od.cpp Envelope::UpdateEnvelope 0x005082b0, pulses 0x00508240 / 0x005081d0; processlists.cpp 0x00974a50
//  blood  screensplatter.cpp 0x004e0540 / 0x004e0330 / 0x004e0110, staging blk_004e0000_od.cpp CreateScatterShapes 0x004e08a0, blk_00640000_od.cpp ComputeScaledSettingSum 0x00647ae0
// The game's own shaders (tools\reference\shaders-disasm\shaderpackage010.txt): ISCinematic.pso (tint / fade / saturation / contrast / brightness), SLS2087.vso + SLS2089.pso (texEffect: the membrane).
#include "NvEffects.h"
#include "NvGame.h"
#include "NvForms.h"
#include "NvRules.h"
#include "NvWorld.h"
#include "NewVegasBinary.h"
#include "NewVegasReader.h"
#include "Components/PostProcessComponent.h"
#include "Components/MeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionSceneTexture.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialExpressionComponentMask.h"
#include "Materials/MaterialExpressionPixelNormalWS.h"
#include "Materials/MaterialExpressionCameraVectorWS.h"
#include "Materials/MaterialExpressionWorldPosition.h"
#include "Materials/MaterialExpressionTransformPosition.h"

using NvForms::K; using NvForms::SigOf;

static FNvUnproven U_FxHdrRows(TEXT("Effects"), TEXT("IMAD rows 0..16 (the 14 HDR and 3 bloom multiply / add tracks) are read but not applied"),
    TEXT("todo: 0x00531720 TESImageSpaceModifier::Apply: TESImageSpaceModifier::Apply 0x00531720 sends them to ImageSpaceManager modes 1 and 0; they change the HDR / bloom parameters, and the HDR chain itself is not ported (see the World rows). Missing: the HDR + bloom image-space passes"));
static FNvUnproven U_FxBaseImgs(TEXT("Effects"), TEXT("the cell / weather image space (IMGS) as the base of the cinematic and tint values"),
    TEXT("todo: 0x00b8b9a0 ImageSpaceManager::BeginParamModifiers: BeginParamModifiers 0x00b8b9a0 starts from the manager's current parameter data, which the cell's or weather's IMGS fills; here the base is the engine default (saturation 1, average 0.5, contrast 1, brightness 1, no tint: imagespacemanager.cpp DAT_011ff940). Missing: which IMGS is current (interior XCIM / weather image spaces by time of day) and its blend"));
static FNvUnproven U_FxBlurEtc(TEXT("Effects"), TEXT("IMAD blur, double vision, radial blur, depth of field, motion blur: values computed each frame, not drawn"),
    TEXT("todo: 0x00531720 TESImageSpaceModifier::Apply: values per Apply 0x00531720 (blur clamp 7.0 = exe 0x01018f98); the passes are the game's ISBLUR / ISDOUBLEVIS / ISRBLUR / ISDOF / ISMOTBLUR shaders. Missing: how each pass's shader constants (blurParams, doubleVisParams ...) are filled from these values (ImageSpaceEffect*::UpdateParams not read), so nothing is drawn"));
static FNvUnproven U_FxImodTarget(TEXT("Effects"), TEXT("IMAD radial blur / depth of field 'use target' centre"),
    TEXT("todo: 0x00531720 TESImageSpaceModifier::Apply: Apply 0x00531720 uses the target object's world bound when the flag is set; script ApplyImageSpaceModifier passes no target (Trigger(modifier, strength, 0)), so the centre is (0.5, 0.5) / the record's own; a target is only passed by other engine callers (not ported)"));
static FNvUnproven U_FxMembraneNormal(TEXT("Effects"), TEXT("membrane rim uses the mesh normal, not the model's normal map; blending is done in UE linear space"),
    TEXT("SLS2089.pso reads the model's normal map for the rim term and D3D blends in the game's gamma space. UE side: the overlay material has no access to the base material's normal map, and UE blends linear. The fill / rim formula itself is the shader's"));
static FNvUnproven U_FxMembraneOff(TEXT("Effects"), TEXT("membrane not drawn for: skin-only shaders (flag 0x20), shaders with no fill texture, blend pairs other than SRCALPHA+INVSRCALPHA / SRCALPHA+ONE, holes texture, instanced references"),
    TEXT("todo: 0x00507b40 TESEffectShader::ApplyShaderToTree: skin only: ApplyShaderToTree 0x00507b40 keeps shapes whose material is named \"skin\" (the UE parts do not keep that name); no fill texture: what the sampler returns for a null SourceTexture is not in the decompile; other D3DBLEND pairs and blend ops have no UE blend mode; holes (NAM7 + the start / end values, CreateEffectData 0x00507830 unk60..unk70) not read into the shader maths; an instanced reference shares its component with others"));
static FNvUnproven U_FxParticles(TEXT("Effects"), TEXT("effect shader particles and addon models are not built"),
    TEXT("todo: 0x00507060 TESEffectShader::CopySettingsTo: ParticleShaderProperty (CopySettingsTo 0x00507060, ParticleShader_Start, the PARTICLE.vso / .pso pair) emits from the target's surface; birth counts follow UpdateEnvelope. Missing: the particle emitter port (surface sampling, the vertex shader's motion) and the DEBR addon models"));
static FNvUnproven U_FxReleaseCount(TEXT("Effects"), TEXT("membrane fade-out speed uses the particle count 26"),
    TEXT("todo: 0x005082b0 Envelope::UpdateEnvelope: Envelope::UpdateEnvelope 0x005082b0 multiplies the release step by ParticleShader::GetShaderParticleCount 0x00ba52d0 = 26, or 78 when the renderer level is >= 2 (particleshader.cpp); which level the PC renderer reports was not found, 26 is used"));
static FNvUnproven U_FxActorMult(TEXT("Effects"), TEXT("membrane alpha is not scaled by the actor's alpha / fade multiplier"),
    TEXT("todo: 0x00820f30 MagicShaderHitEffect::Update: MagicShaderHitEffect::Update 0x00820f30 multiplies fill and edge alpha by a value from the actor's fade node divided by GetAlphaMult; the fade node value is the UE side's (see the actor fade rows)"));
static FNvUnproven U_FxFadeDraw(TEXT("Effects"), TEXT("reference fade: the alpha is timed as the game does, but not drawn (the thing stays solid, then goes)"),
    TEXT("todo: 0x00b4e490 BSFadeNode_OnVisible: BSFadeNode_OnVisible 0x00b4e490 lowers the node's alpha by min(dt / fFadeOutTime, 0.1) a frame and FUN_00b6bb30 pushes it to the shader properties. UE side: the opaque / masked parent materials (NvWorldBuild.cpp NvMaterialParent) have no fade input; missing: a fade parameter there (and how the game's shaders use the fade value: alpha blend or the refraction pass)"));
static FNvUnproven U_FxFadeSeen(TEXT("Effects"), TEXT("reference fade runs every frame, the game's only while the node is drawn"),
    TEXT("todo: 0x00b4e490 BSFadeNode_OnVisible: the step is inside BSFadeNode_OnVisible (called by the culler for visible nodes); game logic here does not know what the camera sees, so an off-screen reference also fades and is disabled after the fade time. Also not read: how form flag 0x8000000 (Enable 0, TESForm_SetDisableFade) skips the fade-in when the 3D is made (taken as: no fade-in)"));
static FNvUnproven U_FxBloodDraw(TEXT("Effects"), TEXT("screen blood: quads, sizes, opacities, lifetimes are made; nothing is drawn"),
    TEXT("searched: index, shaders-disasm (no BLOOD* shader; 0x00b80c20 ApplyBloodShader sets constants only); the blood splatter shader is not in the shader dump (no BLOOD* entry in shaderpackage002 / 010) and BloodSplatterShader::ApplyBloodShader 0x00b80c20 only shows the constants; how the alpha texture, the colour texture and the flare (FlareMult, FlareOffsetScale, light position 0x00b803b0) combine per pixel is missing"));
static FNvUnproven U_FxBloodHit(TEXT("Effects"), TEXT("screen blood on player damage is not triggered"),
    TEXT("todo: 0x0088e8d0 Actor_CreateBlood: Actor_CreateBlood 0x0088e8d0 calls ComputeScaledSettingSum(event value) for the player; which hit value that is (named 'duration' in the decompile) is not clear and combat hits are not ported. The script command TriggerScreenBlood works"));
static FNvUnproven U_FxPulseOne(TEXT("Effects"), TEXT("DOUBT: a membrane with no pulse gets its alpha doubled"),
    TEXT("todo: 0x00508240 TESEffectShader_CalculateFillAlphaPulse: the decompile's pulse functions 0x00508240 / 0x005081d0 return 1.0 when the amplitude is 0 and UpdateShaderState 0x00507e30 adds pulse x alpha to alpha, so alpha x 2 (clamped to 1). Followed as written; both functions are 'COMMUNITY' named in the decompile, so compare one shader with the real game"));
static FNvUnproven U_FxBloodGlobal(TEXT("Effects"), TEXT("screen blood global alpha only ramps up"),
    TEXT("todo: 0x004e0110 ScreenSplatter_Update: ScreenSplatter_Update 0x004e0110 raises BSShaderBloodSplatter global alpha by dt / 0.4 up to 1; who lowers it (SetGlobalAlpha 0x004de8c0 callers) was not searched"));

// ================================================================================================ keys
// src: NiFloatInterpolator / NiColorInterpolator with NiAnimationKey::LINKEY (SetAnimationKeys in Load 0x0052d510): linear between two keys, the end keys hold outside.
float NvFx::KeyAt(const TArray<FKey>& Keys, float Time, int32 Ch)
{
    if (Keys.IsEmpty()) return 0.f;
    if (Time <= Keys[0].Time) return Keys[0].V[Ch];
    for (int32 I = 1; I < Keys.Num(); ++I)
        if (Time <= Keys[I].Time)
        {
            const float Span = Keys[I].Time - Keys[I - 1].Time;
            return Span > 0.f ? FMath::Lerp(Keys[I - 1].V[Ch], Keys[I].V[Ch], (Time - Keys[I - 1].Time) / Span) : Keys[I].V[Ch];
        }
    return Keys.Last().V[Ch];
}

// ================================================================================================ IMAD
namespace
{
void ReadKeys(const FNvField& F, int32 Width, uint32 Count, TArray<NvFx::FKey>& Out, int32& Bad)   // Width 2 = TimedFloatKey (time, value), 5 = AlphaColor key (time, r, g, b, a)
{
    Out.Reset();
    if (uint32(F.Bytes.Num()) != Count * Width * 4) ++Bad;
    const int32 N = FMath::Min(int32(Count), F.Bytes.Num() / (Width * 4));   // the game reads count x key size bytes of the chunk
    for (int32 I = 0; I < N; ++I)
    {
        NvFx::FKey& Key = Out.AddDefaulted_GetRef(); const uint8* P = F.Bytes.GetData() + I * Width * 4;
        Key.Time = NvRead::F32(P); for (int32 C = 0; C < Width - 1; ++C) Key.V[C] = NvRead::F32(P + 4 + C * 4);
    }
}
}

bool NvFx::ReadImod(const UNvGameReader& Reader, int64 FormId, FImod& Out, FString& Error)
{
    FNvRecord Rec; if (!Reader.ReadRecord(FormId, Rec, Error)) return false;
    if (Rec.Signature != TEXT("IMAD")) { Error = TEXT("not an IMAD"); return false; }
    Out = FImod(); Out.Id = FormId; Out.EditorId = Rec.EditorId;
    // ResetFormData 0x0052bd40: every track starts as two keys at times 0 and 1 (exe 0x0118aba0); multiply tracks hold 1, add tracks 0 (exe 0x0118aba8), colours (1,1,1,0), the others 0; duration 1
    auto Two = [](float V0, float V1, float V2, float V3) { TArray<FKey> A; A.SetNum(2); A[1].Time = 1.f; for (FKey& Key : A) { Key.V[0] = V0; Key.V[1] = V1; Key.V[2] = V2; Key.V[3] = V3; } return A; };
    for (int32 I = 0; I < ImodRows; ++I) { Out.Param[I][0] = Two(1, 0, 0, 0); Out.Param[I][1] = Two(0, 0, 0, 0); }
    Out.Tint = Two(1, 1, 1, 0); Out.Fade = Two(1, 1, 1, 0); Out.Duration = 1.f;
    for (TArray<FKey>* T : { &Out.Blur, &Out.DoubleVision, &Out.RadialStrength, &Out.RadialRampUp, &Out.RadialStart, &Out.RadialRampDown, &Out.RadialDownStart, &Out.DofStrength, &Out.DofDistance, &Out.DofRange, &Out.MotionBlur }) *T = Two(0, 0, 0, 0);
    // DNAM = ImageSpaceModifierEffectData (include\ImageSpaceModifierEffectData.h): +0 animatable, +4 duration, +8 counts[21][2], +176 six counts (TNAM BNAM VNAM RNAM SNAM UNAM),
    // +200 radial "use target", +204 radial centre, +212 three counts (WNAM XNAM YNAM), +224 depth of field "use target", +225 mode, +228 four counts (NAM1 NAM2 NAM3 NAM4)
    // An older, shorter DNAM (188 / 236 / 240 bytes in FalloutNV.esm) is read as far as it goes: Load copies the chunk over the reset data, so the fields it lacks keep the ResetFormData values (counts 2).
    uint32 Cnt[ImodRows][2]; uint32 C6[6], C3[3], C4[4]; bool bData = false;
    for (int32 I = 0; I < ImodRows; ++I) Cnt[I][0] = Cnt[I][1] = 2; for (uint32& V : C6) V = 2; for (uint32& V : C3) V = 2; for (uint32& V : C4) V = 2;
    for (const FNvField& F : Rec.Fields)
    {
        const uint32 S = SigOf(F.Signature); const uint8* P = F.Bytes.GetData(); const int32 N = F.Bytes.Num();
        if (S == K("DNAM"))
        {
            if (N < 8) { Error = FString::Printf(TEXT("IMAD DNAM is %d bytes"), N); return false; }
            bData = true; Out.DataSize = N; Out.bAnimatable = P[0] != 0; Out.Duration = NvRead::F32(P + 4);
            auto U = [&](int32 O, uint32& V) { if (O + 4 <= N) V = NvRead::U32(P + O); };
            for (int32 I = 0; I < ImodRows; ++I) for (int32 J = 0; J < 2; ++J) U(8 + (I * 2 + J) * 4, Cnt[I][J]);
            for (int32 I = 0; I < 6; ++I) U(176 + I * 4, C6[I]);
            if (N > 200) Out.bRadialUseTarget = P[200] != 0;
            if (N >= 212) Out.RadialCenter = FVector2f(NvRead::F32(P + 204), NvRead::F32(P + 208));
            for (int32 I = 0; I < 3; ++I) U(212 + I * 4, C3[I]);
            if (N > 225) { Out.bDofUseTarget = P[224] != 0; Out.DofMode = P[225]; }
            for (int32 I = 0; I < 4; ++I) U(228 + I * 4, C4[I]);
        }
        else if (S == K("TNAM")) ReadKeys(F, 5, C6[0], Out.Tint, Out.BadCounts);
        else if (S == K("BNAM")) ReadKeys(F, 2, C6[1], Out.Blur, Out.BadCounts);
        else if (S == K("VNAM")) ReadKeys(F, 2, C6[2], Out.DoubleVision, Out.BadCounts);
        else if (S == K("RNAM")) ReadKeys(F, 2, C6[3], Out.RadialStrength, Out.BadCounts);
        else if (S == K("SNAM")) ReadKeys(F, 2, C6[4], Out.RadialRampUp, Out.BadCounts);
        else if (S == K("UNAM")) ReadKeys(F, 2, C6[5], Out.RadialStart, Out.BadCounts);
        else if (S == K("WNAM")) ReadKeys(F, 2, C3[0], Out.DofStrength, Out.BadCounts);
        else if (S == K("XNAM")) ReadKeys(F, 2, C3[1], Out.DofDistance, Out.BadCounts);
        else if (S == K("YNAM")) ReadKeys(F, 2, C3[2], Out.DofRange, Out.BadCounts);
        else if (S == K("NAM1")) ReadKeys(F, 2, C4[0], Out.RadialRampDown, Out.BadCounts);
        else if (S == K("NAM2")) ReadKeys(F, 2, C4[1], Out.RadialDownStart, Out.BadCounts);
        else if (S == K("NAM3")) ReadKeys(F, 5, C4[2], Out.Fade, Out.BadCounts);
        else if (S == K("NAM4")) ReadKeys(F, 2, C4[3], Out.MotionBlur, Out.BadCounts);
        else if (S == K("RDSD") && N >= 4) Out.IntroSound = Reader.ResolveReference(Rec, NvRead::U32(P));
        else if (S == K("RDSI") && N >= 4) Out.OutroSound = Reader.ResolveReference(Rec, NvRead::U32(P));
        else if ((S & 0xFFFFFF00u) == K("\0IAD"))
        {
            const int32 Row = int32(S & 0x3f), Col = int32((S & 0xc0) >> 6);   // Load 0x0052d510: chunk 0x444149NN, row = NN & 0x3f, column = (NN & 0xc0) >> 6
            if (Row < ImodRows && Col < 2) ReadKeys(F, 2, Cnt[Row][Col], Out.Param[Row][Col], Out.BadCounts); else ++Out.BadCounts;
        }
    }
    if (!bData) { Error = TEXT("IMAD has no DNAM"); return false; }
    return true;
}

// BeginParamModifiers 0x00b8b9a0: the tint sum starts from the current tint x its alpha, the fade sum from nothing.
void NvFx::ScreenBegin(FScreen& S)
{
    S = FScreen();                                          // the base: engine defaults (U_FxBaseImgs)
    S.TintTop = S.Tint.A; S.TintSum = FLinearColor(S.Tint.R * S.Tint.A, S.Tint.G * S.Tint.A, S.Tint.B * S.Tint.A, S.Tint.A);
    S.FadeTop = 0; S.FadeSum = FLinearColor(0, 0, 0, 0);
}

// TESImageSpaceModifier::Apply 0x00531720.
void NvFx::ScreenApply(const FImod& M, float T, float Strength, FScreen& S)
{
    for (int32 I = 17; I <= 20; ++I)                        // cinematic rows -> ImageSpaceManager mode 3 (rows 0..16: U_FxHdrRows)
    {
        // ApplyParamModifier 0x00b8cb30: t = value x multiply, then + add; value -= (value - t) x weight
        float& V = S.Cine[I - 17]; const float Tgt = V * KeyAt(M.Param[I][0], T) + KeyAt(M.Param[I][1], T);
        V = V - (V - Tgt) * Strength;
    }
    auto Colour = [&](const TArray<FKey>& Keys, FLinearColor& Sum, float& Top)   // ApplyTintColorParamModifier 0x00b8b540 / SetFadeColorParamModifier 0x00b8b610
    {
        const float A = FMath::Clamp(KeyAt(Keys, T, 3) * Strength, 0.f, 1.f);
        Top = FMath::Max(Top, A);
        Sum.R += KeyAt(Keys, T, 0) * A; Sum.G += KeyAt(Keys, T, 1) * A; Sum.B += KeyAt(Keys, T, 2) * A; Sum.A += A;
    };
    Colour(M.Tint, S.TintSum, S.TintTop); Colour(M.Fade, S.FadeSum, S.FadeTop);
    S.Blur = FMath::Max(S.Blur, FMath::Clamp(KeyAt(M.Blur, T) * Strength, 0.f, 7.f));   // RaiseHighestBlurRadius; clamp 7.0: exe 0x01018f98
    S.DoubleVision = FMath::Max(S.DoubleVision, KeyAt(M.DoubleVision, T) * Strength);    // ApplyDoubleVisionParamModifier 0x00b8afb0 keeps the highest
    S.MotionBlur = FMath::Max(S.MotionBlur, KeyAt(M.MotionBlur, T));                     // RaiseBlurRadius
    const float Radial = KeyAt(M.RadialStrength, T) * Strength;
    if (Radial >= S.RadialStrength)                         // SetRadialBlurParameters: the strongest one's set wins (the manager keeps fHighestRadialBlurStrengthValue + the "current" others)
    {
        S.RadialStrength = Radial; S.RadialRampUp = KeyAt(M.RadialRampUp, T); S.RadialStart = KeyAt(M.RadialStart, T); S.RadialRampDown = KeyAt(M.RadialRampDown, T); S.RadialDownStart = KeyAt(M.RadialDownStart, T);
        S.RadialCenter = M.bRadialUseTarget ? FVector2f(0.5f, 0.5f) : M.RadialCenter;   // no target from scripts: (0.5, 0.5) when the flag is set, else the record's centre
    }
    const float Dof = KeyAt(M.DofStrength, T) * Strength;
    if (Dof >= S.DofStrength)
    {
        S.DofStrength = Dof; S.DofMode = M.DofMode;
        S.DofDistance = M.bDofUseTarget ? 0.f : KeyAt(M.DofDistance, T); S.DofRange = M.bDofUseTarget ? 1.f : KeyAt(M.DofRange, T);   // SetDepthOfFieldParameters(strength, mode, 0, 0, 1) when "use target" has no target
    }
}

// EndParamModifiers 0x00b8d020: colour = sum / summed alpha, alpha = the highest alpha seen.
void NvFx::ScreenEnd(FScreen& S)
{
    auto Done = [](FLinearColor Sum, float Top) { if (Sum.A > 0.f) { Sum.R /= Sum.A; Sum.G /= Sum.A; Sum.B /= Sum.A; } Sum.A = Top; return Sum; };
    S.Tint = Done(S.TintSum, S.TintTop); S.Fade = Done(S.FadeSum, S.FadeTop);
}

// ISCinematic.pso (shaderpackage010.txt): lum = dot(c, (0.299, 0.587, 0.114)); c = lerp(lum, c, Cinematic.x); c = lerp(c, lum x Tint, Tint.w); c = lerp(c, Fade, Fade.w);
// out = Cinematic.z x (Cinematic.w x c - Cinematic.y) + Cinematic.y
FLinearColor NvFx::CinematicPixel(const FScreen& S, const FLinearColor& In)
{
    const float Lum = In.R * 0.299f + In.G * 0.587f + In.B * 0.114f;
    auto One = [&](float C, float TintC, float FadeC)
    {
        float V = FMath::Lerp(Lum, C, S.Cine[0]);
        V = FMath::Lerp(V, Lum * TintC, S.Tint.A);
        V = FMath::Lerp(V, FadeC, S.Fade.A);
        return S.Cine[2] * (S.Cine[3] * V - S.Cine[1]) + S.Cine[1];
    };
    return FLinearColor(One(In.R, S.Tint.R, S.Fade.R), One(In.G, S.Tint.G, S.Fade.G), One(In.B, S.Tint.B, S.Fade.B), In.A);
}

// ================================================================================================ EFSH
bool NvFx::ReadShader(const UNvGameReader& Reader, int64 FormId, FShader& Out, FString& Error)
{
    FNvRecord Rec; if (!Reader.ReadRecord(FormId, Rec, Error)) return false;
    if (Rec.Signature != TEXT("EFSH")) { Error = TEXT("not an EFSH"); return false; }
    Out = FShader(); Out.Id = FormId; Out.EditorId = Rec.EditorId;
    for (const FNvField& F : Rec.Fields)
    {
        const uint32 S = SigOf(F.Signature); const uint8* P = F.Bytes.GetData(); const int32 N = F.Bytes.Num();
        if (S == K("ICON")) Out.FillTexture = NvRead::Cp1252(P, N);            // Load 0x00505e70: ICON -> m_kFillTexture, ICO2 -> m_kParticleShaderTexture, NAM7 -> m_kHolesTexture
        else if (S == K("ICO2")) Out.ParticleTexture = NvRead::Cp1252(P, N);
        else if (S == K("NAM7")) Out.HolesTexture = NvRead::Cp1252(P, N);
        else if (S == K("DATA"))
        {
            // EffectShaderData (include\EffectShaderData.h). Field meaning: xEdit wbDefinitionsFNV EFSH DATA; confirmed against the game's own accessors for the edge block
            // (TESEffectShader_AnimateEdgeEffectAlpha 0x00508140 reads form +0x54 / +0x58 / +0x60, the pulse 0x005081d0 +0x64 / +0x68 = DATA +60 / +64 / +72 / +76 / +80) and the fill fade-out (0x00508120: form +0x34 = DATA +28).
            Out.DataSize = N; if (N < 96) { Error = FString::Printf(TEXT("EFSH DATA is %d bytes"), N); return false; }
            auto Fl = [&](int32 O) { return O + 4 <= N ? NvRead::F32(P + O) : 0.f; };
            Out.Flags = P[0]; Out.SrcBlend = NvRead::U32(P + 4); Out.BlendOp = NvRead::U32(P + 8); Out.ZTest = NvRead::U32(P + 12);
            Out.FillColor = FColor(P[16], P[17], P[18]);                        // CreateEffectData 0x00507830: byte 0 red, 1 green, 2 blue
            Out.Fill.FadeIn = Fl(20); Out.Fill.Full = Fl(24); Out.Fill.FadeOut = Fl(28); Out.Fill.Persist = Fl(32); Out.Fill.PulseAmp = Fl(36); Out.Fill.PulseFreq = Fl(40);
            Out.TexAnimU = Fl(44); Out.TexAnimV = Fl(48); Out.EdgeFalloff = Fl(52);
            Out.EdgeColor = FColor(P[56], P[57], P[58]);
            Out.Edge.FadeIn = Fl(60); Out.Edge.Full = Fl(64); Out.Edge.FadeOut = Fl(68); Out.Edge.Persist = Fl(72); Out.Edge.PulseAmp = Fl(76); Out.Edge.PulseFreq = Fl(80);
            Out.Fill.FullRatio = Fl(84); Out.Edge.FullRatio = Fl(88); Out.DestBlend = NvRead::U32(P + 92);
            // Load 0x00505e70: a birth ratio in (0, 1] is multiplied by the particle count (26: U_FxReleaseCount)
            Out.ParticleFullBirthRatio = Fl(124); Out.ParticlePersistBirthRatio = Fl(128);
            if (Out.ParticleFullBirthRatio <= 1.f && Out.ParticleFullBirthRatio > 0.f) Out.ParticleFullBirthRatio *= 26.f;
            if (Out.ParticlePersistBirthRatio <= 1.f && Out.ParticlePersistBirthRatio > 0.f) Out.ParticlePersistBirthRatio *= 26.f;
        }
    }
    return true;
}

// Envelope::UpdateEnvelope 0x005082b0 (attack = fade in, hold = full time, decay = fade out, maximum = full ratio, minimum = persist ratio).
float NvFx::EnvelopeStep(float Cur, float Rate, float Elapsed, bool bReleasing, const FEnvelope& E)
{
    if (bReleasing)
    {
        if (Elapsed < E.FadeIn + E.Full) bReleasing = false;
        else
        {
            float Scale = 0.f;
            if (E.FadeOut > 0.f && E.FullRatio - E.Persist != 0.f) Scale = (1.f / E.FadeOut) * FMath::Abs(E.FullRatio - E.Persist);
            if (Scale < 0.33f) Scale = 0.33f;
            Scale = 26.f * Rate * Scale;                    // x GetShaderParticleCount 0x00ba52d0 (U_FxReleaseCount)
            return FMath::Max(0.f, Cur - Scale);
        }
    }
    if (Elapsed < E.FadeIn) return FMath::Min(E.FullRatio, Cur + Rate / E.FadeIn * E.FullRatio);
    if (E.Full > Elapsed - E.FadeIn) return E.FullRatio;
    if (E.FadeOut > Elapsed - E.FadeIn - E.Full) return FMath::Max(E.Persist, Cur - Rate / E.FadeOut * FMath::Abs(E.FullRatio - E.Persist));
    return E.Persist;
}

// 0x00508240 / 0x005081d0: amplitude > 0 ? amplitude x sin(time x 2 pi x frequency) : 1.0 (2 pi = exe 0x01026824 x 0x01011590). The caller adds pulse x alpha to alpha.
float NvFx::Pulse(const FEnvelope& E, float Time) { return E.PulseAmp > 0.f ? E.PulseAmp * FMath::Sin(Time * 2.f * UE_PI * E.PulseFreq) : 1.f; }

// MagicShaderHitEffect::Update 0x00820f30 (membrane part) + MagicHitEffect update 0x0081b860 + ShaderUpdate::UpdateShaderState 0x00507e30.
bool NvFx::ShaderStep(FShaderRun& R, float Dt)
{
    R.Age += Dt; if (R.Age > R.Duration) R.bReleasing = true;      // 0x0081b860
    R.Elapsed += Dt;
    R.FillBase = EnvelopeStep(R.FillBase, Dt, R.Elapsed, R.bReleasing, R.Data.Fill);
    R.FillAlpha = FMath::Clamp(Pulse(R.Data.Fill, R.Age) * R.FillBase + R.FillBase, 0.f, 1.f);
    R.EdgeBase = EnvelopeStep(R.EdgeBase, Dt, R.Elapsed, R.bReleasing, R.Data.Edge);
    R.EdgeAlpha = FMath::Clamp(Pulse(R.Data.Edge, R.Age) * R.EdgeBase + R.EdgeBase, 0.f, 1.f);
    R.U += R.Data.TexAnimU * Dt; R.V += R.Data.TexAnimV * Dt;
    return !(R.bReleasing && R.FillBase <= 0.f && R.EdgeBase <= 0.f);   // done: releasing and both base alphas at 0 (particles are not built)
}

// ================================================================================================ screen blood settings
void NvFx::ReadSplatSettings(UNvGameReader& Reader, FSplatSettings& S)
{
    S = FSplatSettings(); FNvGmst Gm(Reader);
    // name, exe default, the exe address of the default (read from FalloutNV.exe: the setting's static initializer). A GMST record in the load order wins.
    struct FRow { const TCHAR* Name; float* F; int32* I; float Def; const TCHAR* Where; };
    const FRow Rows[] =
    {
        { TEXT("iBloodSplatterMaxCount"), nullptr, &S.MaxCount, 10.f, TEXT("exe init 0x00f64170") },                    // src: GMST iBloodSplatterMaxCount (setting 0x011cf2b8), ScreenSplatter_Activate 0x004e0330
        { TEXT("fBloodSplatterDuration"), &S.Duration, nullptr, 5.f, TEXT("exe 0x0101712c") },                         // src: GMST fBloodSplatterDuration (0x011cfd4c)
        { TEXT("fBloodSplatterFadeStart"), &S.FadeStart, nullptr, 0.8f, TEXT("exe 0x01030ff0") },                      // src: GMST fBloodSplatterFadeStart (0x011cfc2c), ScreenSplatter_Update 0x004e0110
        { TEXT("fBloodSplatterFlareMult"), &S.FlareMult, nullptr, 1.f, TEXT("exe fld1") },                             // src: GMST fBloodSplatterFlareMult (0x011cf6a8)
        { TEXT("fBloodSplatterFlareOffsetScale"), &S.FlareOffsetScale, nullptr, 0.43f, TEXT("exe 0x0104ee30") },       // src: GMST fBloodSplatterFlareOffsetScale (0x011ceeb4)
        { TEXT("fBloodSplatterFlareSize"), &S.FlareSize, nullptr, 0.065f, TEXT("exe 0x01055664") },                    // src: GMST fBloodSplatterFlareSize (0x011cf2c4), CreateScatterShapes 0x004e08a0
        { TEXT("fBloodSplatterMinSize"), &S.MinSize, nullptr, 0.025f, TEXT("exe 0x010313d4") },                        // src: GMST fBloodSplatterMinSize (0x011cf9a4)
        { TEXT("fBloodSplatterMaxSize"), &S.MaxSize, nullptr, 0.125f, TEXT("exe 0x0105559c") },                        // src: GMST fBloodSplatterMaxSize (0x011cfaa0)
        { TEXT("fBloodSplatterMinOpacity"), &S.MinOpacity, nullptr, 0.1f, TEXT("exe 0x0101e2bc") },                    // src: GMST fBloodSplatterMinOpacity (0x011cfae0)
        { TEXT("fBloodSplatterMaxOpacity"), &S.MaxOpacity, nullptr, 1.f, TEXT("exe fld1") },                           // src: GMST fBloodSplatterMaxOpacity (0x011cf980)
        { TEXT("fBloodSplatterMinOpacity2"), &S.MinOpacity2, nullptr, 0.1f, TEXT("exe 0x0101e2bc") },                  // src: GMST fBloodSplatterMinOpacity2 (0x011ceca0)
        { TEXT("fBloodSplatterMaxOpacity2"), &S.MaxOpacity2, nullptr, 1.f, TEXT("exe fld1") },                         // src: GMST fBloodSplatterMaxOpacity2 (0x011cf920)
        { TEXT("fBloodSplatterOpacityChance"), &S.OpacityChance, nullptr, 0.8f, TEXT("exe 0x01030ff0") },              // src: GMST fBloodSplatterOpacityChance (0x011cefe4)
        { TEXT("fBloodSplatterCountBase"), &S.CountBase, nullptr, 2.f, TEXT("exe 0x010162c0") },                       // src: GMST fBloodSplatterCountBase (0x011cee24), ComputeScaledSettingSum 0x00647ae0
        { TEXT("fBloodSplatterCountDamageBase"), &S.CountDamageBase, nullptr, 0.f, TEXT("exe fldz") },                 // src: GMST fBloodSplatterCountDamageBase (0x011cf314)
        { TEXT("fBloodSplatterCountDamageMult"), &S.CountDamageMult, nullptr, 0.1f, TEXT("exe 0x0101e2bc") },          // src: GMST fBloodSplatterCountDamageMult (0x011ced28)
        { TEXT("fBloodSplatterCountRandomMargin"), &S.CountRandomMargin, nullptr, 1.f, TEXT("exe fld1") },             // src: GMST fBloodSplatterCountRandomMargin (0x011ceb38)
    };
    for (const FRow& R : Rows)
    {
        double V = R.Def; bool bDefTable = false; const bool bRec = Gm.TryGet(R.Name, V, &bDefTable) && !bDefTable;
        if (!bRec) V = R.Def;
        if (R.F) *R.F = float(V); else *R.I = int32(V);
        S.Sources += FString::Printf(TEXT("  %-34s = %g  (%s)\n"), R.Name, V, bRec ? TEXT("GMST record") : R.Where);
    }
    S.bEnabled = NvIniFloat(Reader, TEXT("ScreenSplatter"), TEXT("bBloodSplatterEnabled"), 1.f) != 0.f;   // src: ini [ScreenSplatter] bBloodSplatterEnabled (setting 0x011c784c, exe default 1); ScreenSplatter::Init 0x004e0540
    S.Sources += FString::Printf(TEXT("  %-34s = %d  (ini [ScreenSplatter], exe default 1)\n"), TEXT("bBloodSplatterEnabled"), S.bEnabled ? 1 : 0);
    // texture names: string GMSTs (ScreenSplatter::Init 0x004e0540); defaults = the strings in the settings' static initializers
    S.AlphaTexture = TEXT("Textures\\Gore\\ScreenBloodAlpha01OPT.dds");   // src: GMST sBloodSplatterAlpha01OPTFilename (setting 0x011ce918) exe default
    S.ColorTexture = TEXT("Textures\\Gore\\ScreenBloodColor01OPT.dds");   // src: GMST sBloodSplatterColor01OPTFilename (setting 0x011ce284) exe default
    S.FlareTexture = TEXT("Textures\\Effects\\FXBloodFlare.dds");         // src: GMST sBloodSplatterFlare01Filename (setting 0x011cede8) exe default
    for (int64 Id : Reader.ListRecords(TEXT("GMST")))
    {
        FNvRecord Rec; FString E; if (!Reader.ReadRecord(Id, Rec, E) || !Rec.EditorId.StartsWith(TEXT("sBloodSplatter"))) continue;
        const FString V = UNvGameReader::TextField(Rec, TEXT("DATA"));
        if (Rec.EditorId == TEXT("sBloodSplatterAlpha01OPTFilename")) S.AlphaTexture = V; else if (Rec.EditorId == TEXT("sBloodSplatterColor01OPTFilename")) S.ColorTexture = V; else if (Rec.EditorId == TEXT("sBloodSplatterFlare01Filename")) S.FlareTexture = V;
        S.Sources += FString::Printf(TEXT("  %-34s = %s  (GMST record)\n"), *Rec.EditorId, *V);
    }
}

// ================================================================================================ live state
namespace
{
FNvFxState& Fx(UNvGame& G) { if (!G.Fx) G.Fx = MakeShared<FNvFxState>(); return *G.Fx; }
}

bool NvFxApplyImod(UNvGame& G, int64 Form, float Strength)
{
    if (!Form || !G.Reader) return false;
    FNvFxState::FImodInst I; FString E; if (!NvFx::ReadImod(*G.Reader, Form, I.Data, E)) return false;
    UE_LOG(LogTemp, Display, TEXT("NV_IMOD apply %08X %s strength=%g animatable=%d duration=%g clock=%g menu=%d"), uint32(Form), *I.Data.EditorId, Strength, I.Data.bAnimatable ? 1 : 0, I.Data.Duration, Fx(G).Clock, G.MenuModeCode);
    I.Form = Form; I.Strength = Strength; Fx(G).Imods.Add(MoveTemp(I)); ++Fx(G).Serial;      // Trigger 0x005299a0: a new instance at the list's tail (several of one form may run)
    if (Fx(G).Imods.Last().Data.IntroSound) G.OnSound.Broadcast(Fx(G).Imods.Last().Data.IntroSound, 0);   // the intro sound plays 2D
    return true;
}

int32 NvFxRemoveImod(UNvGame& G, int64 Form)
{
    FNvFxState& S = Fx(G); int32 N = 0; int64 Outro = 0;
    for (int32 I = S.Imods.Num() - 1; I >= 0; --I) if (S.Imods[I].Form == Form) { Outro = S.Imods[I].Data.OutroSound; S.Imods.RemoveAt(I); ++N; }   // Stop 0x00529c90: every instance of the form
    UE_LOG(LogTemp, Display, TEXT("NV_IMOD remove %08X instances=%d clock=%g"), uint32(Form), N, S.Clock);
    if (N) { ++S.Serial; if (Outro) G.OnSound.Broadcast(Outro, 0); }                           // the outro sound once
    return N;
}

bool NvFxImodActive(UNvGame& G, int64 Form) { if (G.Fx) for (const FNvFxState::FImodInst& I : G.Fx->Imods) if (I.Form == Form) return true; return false; }

bool NvFxPlayShader(UNvGame& G, int64 Ref, int64 Shader, float Duration)
{
    if (!Shader || !G.Reader) return false;
    NvFx::FShaderRun R; FString E; if (!NvFx::ReadShader(*G.Reader, Shader, R.Data, E)) return false;
    R.Ref = Ref; R.Shader = Shader; R.Duration = Duration < 0.f ? FLT_MAX : Duration;       // MagicShaderHitEffect(target, shader, duration) 0x0081f580
    Fx(G).Shaders.Add(MoveTemp(R)); ++Fx(G).Serial; return true;
}

int32 NvFxStopShader(UNvGame& G, int64 Ref, int64 Shader)
{
    int32 N = 0; if (G.Fx) for (NvFx::FShaderRun& R : G.Fx->Shaders) if (R.Ref == Ref && R.Shader == Shader && !R.bReleasing) { R.bReleasing = true; ++N; }   // 0x00974a50 sets the finish byte: the effect fades out
    return N;
}

int32 NvFxBloodCountForDamage(UNvGame& G, float Damage)
{
    FNvFxState& S = Fx(G); if (!S.bSplatRead && G.Reader) { NvFx::ReadSplatSettings(*G.Reader, S.Splat); S.bSplatRead = true; }
    const NvFx::FSplatSettings& B = S.Splat;
    return FMath::Max(0, int32(B.CountBase + B.CountDamageBase + Damage * B.CountDamageMult + G.Script.Random.FRandRange(-B.CountRandomMargin, B.CountRandomMargin)));   // 0x00647ae0
}

int32 NvFxScreenBlood(UNvGame& G, int32 Requested, float Time)
{
    FNvFxState& S = Fx(G); if (!S.bSplatRead && G.Reader) { NvFx::ReadSplatSettings(*G.Reader, S.Splat); S.bSplatRead = true; }
    const NvFx::FSplatSettings& B = S.Splat; if (!B.bEnabled) return 0;
    const int32 N = FMath::Min(Requested, B.MaxCount - S.SplatCount);                       // 0x004e0330: min(requested, iBloodSplatterMaxCount - active)
    if (N <= 0) return 0;
    FRandomStream& Rnd = G.Script.Random;
    NvFx::FSplatGroup& Grp = S.Splats.AddDefaulted_GetRef(); Grp.Life = Time > 0.f ? Time : B.Duration; Grp.Alpha = 1.f;
    for (int32 I = 0; I < N; ++I)                                                          // CreateScatterShapes 0x004e08a0
    {
        NvFx::FSplat& Q = Grp.Quads.AddDefaulted_GetRef();
        Q.Pos = FVector2f(Rnd.FRandRange(-1.f, 1.f) * 0.5f, Rnd.FRandRange(-1.f, 1.f) * 0.5f);   // rand(-1..1) x frustum right (0.5 x aspect: exe 0x01011588; the UE side multiplies x by the aspect) / top (0.5: exe 0x01016248)
        Q.Half = Rnd.FRandRange(B.MinSize, B.MaxSize);
        Q.Opacity = Rnd.FRandRange(B.MinOpacity, B.MaxOpacity); const float O2 = Rnd.FRandRange(B.MinOpacity2, B.MaxOpacity2);
        if (Rnd.FRand() < B.OpacityChance) Q.Opacity = O2;                                 // RandomBoolean(fBloodSplatterOpacityChance) 0x004dff00
        Q.Uv = FVector2f(Rnd.FRandRange(-1.f, 1.f) > 0.f ? 0.f : 0.5f, Rnd.FRandRange(-1.f, 1.f) > 0.f ? 0.f : 0.5f);   // one quarter of the 2 x 2 sheet (corner uvs 0 / 0.5 + this offset)
    }
    S.SplatCount += N; ++S.Serial; return N;
}

// ---- reference fade
namespace
{
void ReadFadeTimes(UNvGame& G, FNvFxState& S)
{
    if (S.bFadeRead || !G.Reader) return; S.bFadeRead = true;
    // PlayerCharacter init (playercharacter.cpp ~1372) passes these two settings to BSFadeNode_SetFadeInTime 0x00450510 / SetFadeOutTime 0x00450520
    S.FadeInTime = NvIniFloat(*G.Reader, TEXT("LOD"), TEXT("fFadeInTime"), 1.2f);     // src: ini [LOD] fFadeInTime (setting 0x011c3df4), exe default 1.2 (0x01018204). The shipped Fallout_default.ini spells the key "fFadeInTimet", so the default stays
    S.FadeOutTime = NvIniFloat(*G.Reader, TEXT("LOD"), TEXT("fFadeOutTime"), 1.2f);   // src: ini [LOD] fFadeOutTime (setting 0x011c3c5c), exe default 1.2 (0x01018204); Fallout_default.ini: 2.0
}
}
void NvFxFadeHold(UNvGame& G, int64 Ref) { Fx(G).FadeHold.Add(Ref); }
void NvFxFadeOutThenDisable(UNvGame& G, int64 Ref)
{
    FNvFxState& S = Fx(G); ReadFadeTimes(G, S);
    const bool bHold = S.FadeHold.Remove(Ref) > 0;
    if (Ref != NvPlayerRef && !G.GetActiveRefs().Contains(Ref)) { S.Fades.Remove(Ref); G.SetEnabled(Ref, false); return; }   // no 3D: 0x005aa720 disables at once (no fade node)
    FNvFxState::FFade& F = S.Fades.FindOrAdd(Ref); F.bOut = true; F.bHold = bHold; ++S.Serial;                               // keeps the alpha a running fade-in had reached
}
void NvFxFadeIn(UNvGame& G, int64 Ref) { FNvFxState& S = Fx(G); ReadFadeTimes(G, S); FNvFxState::FFade& F = S.Fades.FindOrAdd(Ref); F.Alpha = 0.f; F.bOut = false; F.bHold = false; ++S.Serial; }   // a fresh fade node starts at 0 and rises (BSFadeNode_OnVisible: not faded in -> + min(dt / fFadeInTime, 0.1))
void NvFxFadeCancel(UNvGame& G, int64 Ref) { if (G.Fx) { G.Fx->FadeHold.Remove(Ref); if (FNvFxState::FFade* F = G.Fx->Fades.Find(Ref)) if (F->bOut) { F->bOut = false; F->bHold = false; ++G.Fx->Serial; } } }   // fading out -> fades back in from where it is
float NvFxRefAlpha(const UNvGame& G, int64 Ref) { if (G.Fx) if (const FNvFxState::FFade* F = G.Fx->Fades.Find(Ref)) return F->Alpha; return 1.f; }

void NvFxAdvance(UNvGame& G, float Dt)
{
    if (!G.Fx) return;
    FNvFxState& S = *G.Fx;
    // ---- reference fade: BSFadeNode_OnVisible 0x00b4e490; step = min(frame seconds / fade time, 0.1) (0.1: exe 0x011ad7f8)
    {
        TArray<int64> Gone;
        for (auto It = S.Fades.CreateIterator(); It; ++It)
        {
            FNvFxState::FFade& F = It.Value(); const int64 Id = It.Key();
            if (F.bOut)
            {
                const bool b3D = Id == NvPlayerRef || G.GetActiveRefs().Contains(Id);
                if (b3D && !F.bHold) F.Alpha = FMath::Max(0.f, F.Alpha - FMath::Min(Dt / S.FadeOutTime, 0.1f));
                if (!b3D || F.Alpha <= 0.f) { Gone.Add(Id); It.RemoveCurrent(); }                       // 0x005aa720: no fade node, or it is no longer visible -> TESObjectREFR_Disable
            }
            else { F.Alpha = FMath::Min(1.f, F.Alpha + FMath::Min(Dt / S.FadeInTime, 0.1f)); if (F.Alpha >= 1.f) It.RemoveCurrent(); }
        }
        for (int64 Id : Gone) G.SetEnabled(Id, false);
        if (Gone.Num()) ++S.Serial;
    }
    // ---- image space: Main_OnIdle_UpdateImageSpace 0x0086fd90
    // the clock stands still in menu mode: MainLoop::Main_OnIdle 0x0086e650 calls Main_OnIdle_UpdateImageSpace(!menuMode && !paused); the modifiers are still applied (drawn) every frame.
    // (bUiBlocking: a menu the UE side shows that has no Fallout menu code here, e.g. the name entry; the game is in menu mode for it too)
    NvFx::ScreenBegin(S.Screen); if (S.bScreenLive && G.MenuModeCode == 0 && !G.bUiBlocking) S.Clock += Dt;
    for (int32 I = 0; I < S.Imods.Num(); ++I)
    {
        FNvFxState::FImodInst& M = S.Imods[I];
        if (M.Data.bAnimatable && M.Start >= -10000.f && S.Clock - M.Start > M.Data.Duration) { UE_LOG(LogTemp, Display, TEXT("NV_IMOD ended %08X %s clock=%g"), uint32(M.Form), *M.Data.EditorId, S.Clock); S.Imods.RemoveAt(I--); ++S.Serial; continue; }   // IsExpired 0x005316c0
        if (!S.bImodsEnabled) continue;
        if (M.Start < -10000.f) M.Start = S.Clock;                                          // Apply 0x005297e0
        const float T = M.Data.bAnimatable && M.Data.Duration != 0.f ? FMath::Clamp((S.Clock - M.Start) / M.Data.Duration, 0.f, 1.f) : 0.f;
        NvFx::ScreenApply(M.Data, T, M.Strength, S.Screen);
    }
    NvFx::ScreenEnd(S.Screen);
    // ---- effect shaders
    for (int32 I = S.Shaders.Num() - 1; I >= 0; --I)
    {
        const FNvRefState* R = G.FindLoaded(S.Shaders[I].Ref);
        if ((R && (R->bDeleted || R->bDisabled)) || !NvFx::ShaderStep(S.Shaders[I], Dt)) { S.Shaders.RemoveAt(I); ++S.Serial; }   // UpdateMagicHitEffect 0x0081b860: no target / no 3D ends it
    }
    // ---- screen blood: ScreenSplatter_Update 0x004e0110
    for (int32 I = S.Splats.Num() - 1; I >= 0; --I)
    {
        NvFx::FSplatGroup& Grp = S.Splats[I]; Grp.Age += Dt;
        if (Grp.Age >= Grp.Life) { S.SplatCount -= Grp.Quads.Num(); S.Splats.RemoveAt(I); ++S.Serial; continue; }
        const float Begin = S.Splat.FadeStart * Grp.Life;
        if (Grp.Age / Grp.Life >= S.Splat.FadeStart) Grp.Alpha = 1.f - (Grp.Life > Begin ? (Grp.Age - Begin) / (Grp.Life - Begin) : 1.f);   // 1 - LinearInterpolate(0, 1, fadeStart x life, life, age)
    }
    if (S.SplatGlobalAlpha < 1.f) S.SplatGlobalAlpha = FMath::Min(1.f, S.SplatGlobalAlpha + Dt / 0.4f);
}

// ================================================================================================ UE side (a world part)
namespace
{
// D3DBLEND: 2 ONE, 5 SRCALPHA, 6 INVSRCALPHA; D3DBLENDOP 1 ADD. src: doc https://learn.microsoft.com/windows/win32/direct3d9/d3dblend (the record stores the D3D values: EffectShaderData _D3DBLEND fields)
int32 MembraneBlend(const NvFx::FShader& D) { return D.BlendOp != 1 ? -1 : (D.SrcBlend == 5 && D.DestBlend == 6) ? 0 : (D.SrcBlend == 5 && D.DestBlend == 2) ? 1 : -1; }   // 0 translucent, 1 additive, -1 not drawn
bool MembraneDrawable(const NvFx::FShader& D) { return D.HasMembrane() && !(D.Flags & 0x20) && !D.FillTexture.IsEmpty() && D.HolesTexture.IsEmpty() && MembraneBlend(D) >= 0; }

#if WITH_EDITOR
template <typename T> T* FxAdd(UMaterial* M, int32 X, int32 Y)
{
    T* E = NewObject<T>(M); E->Material = M; E->MaterialExpressionEditorX = X; E->MaterialExpressionEditorY = Y; M->GetExpressionCollection().AddExpression(E); return E;
}
void FxIn(UMaterialExpressionCustom* C, const TCHAR* Name, UMaterialExpression* E, int32 Out)
{
    FCustomInput& I = C->Inputs.AddDefaulted_GetRef(); I.InputName = Name; I.Input.Connect(Out, E);
}
// The game's ISCinematic.pso as a post-process material after the tone step (the frame is then in display space = the game's gamma space, see LIGHT MATHS in NvWorldSky.cpp).
UMaterial* MakeScreenParent()
{
    UMaterial* M = NewObject<UMaterial>(GetTransientPackage(), NAME_None, RF_Transient); M->AddToRoot();
    M->MaterialDomain = MD_PostProcess; M->BlendableLocation = BL_SceneColorAfterTonemapping;
    auto* Scene = FxAdd<UMaterialExpressionSceneTexture>(M, -900, 0); Scene->SceneTextureId = PPI_PostProcessInput0;
    auto Vec = [&](const TCHAR* N, FLinearColor V, int32 Y) { auto* E = FxAdd<UMaterialExpressionVectorParameter>(M, -900, Y); E->ParameterName = N; E->DefaultValue = V; return E; };
    auto* Cin = Vec(TEXT("Cinematic"), FLinearColor(1, 0.5f, 1, 1), 200); auto* Tint = Vec(TEXT("Tint"), FLinearColor(1, 1, 1, 0), 400); auto* Fade = Vec(TEXT("Fade"), FLinearColor(1, 1, 1, 0), 600);
    auto* C = FxAdd<UMaterialExpressionCustom>(M, -400, 0); C->OutputType = CMOT_Float3; C->Inputs.Reset();
    FxIn(C, TEXT("Src"), Scene, 0); FxIn(C, TEXT("Cin"), Cin, 5); FxIn(C, TEXT("Tint"), Tint, 5); FxIn(C, TEXT("Fade"), Fade, 5);
    // ISCinematic.pso, line for line
    C->Code = TEXT("float3 c = Src.rgb; float lum = dot(c, float3(0.298999995, 0.587000012, 0.114));\n")
              TEXT("float3 r2 = lerp(lum.xxx, c, Cin.x);\n")
              TEXT("float3 r0 = lerp(r2, lum * Tint.rgb, Tint.a);\n")
              TEXT("float3 r1 = lerp(r0, Fade.rgb, Fade.a);\n")
              TEXT("return Cin.z * (Cin.w * r1 - Cin.y) + Cin.y;");
    M->GetEditorOnlyData()->EmissiveColor.Connect(0, C);
    M->PreEditChange(nullptr); M->PostEditChange(); return M;
}
// The game's texEffect shader pair (SLS2087.vso + SLS2089.pso) as an overlay material.
UMaterial* MakeMembraneParent(bool bAdditive)
{
    UMaterial* M = NewObject<UMaterial>(GetTransientPackage(), NAME_None, RF_Transient); M->AddToRoot();
    M->SetShadingModel(MSM_Unlit); M->BlendMode = bAdditive ? BLEND_Additive : BLEND_Translucent; M->bUseTranslucencyVertexFog = false;
    M->SetUsageByFlag(MATUSAGE_SkeletalMesh, true); M->SetUsageByFlag(MATUSAGE_MorphTargets, true);
    auto Vec = [&](const TCHAR* N, FLinearColor V, int32 Y) { auto* E = FxAdd<UMaterialExpressionVectorParameter>(M, -900, Y); E->ParameterName = N; E->DefaultValue = V; return E; };
    auto* Fill = Vec(TEXT("Fill"), FLinearColor(1, 1, 1, 0), 0); auto* Rim = Vec(TEXT("Rim"), FLinearColor(1, 1, 1, 0), 200); auto* Vars = Vec(TEXT("Vars"), FLinearColor(1, 0, 0, 0), 400);   // Vars: x edge falloff, y U offset, z V offset
    auto* WP = FxAdd<UMaterialExpressionWorldPosition>(M, -1500, 600);
    auto* Local = FxAdd<UMaterialExpressionTransformPosition>(M, -1300, 600); Local->Input.Connect(0, WP); Local->TransformSourceType = TRANSFORMPOSSOURCE_World; Local->TransformType = TRANSFORMPOSSOURCE_Local;
    // SLS2087.vso: t1.y = model z x 0.025 + UOffset; t1.x = atan2(model y, model x) x 0.318471342 + VOffset. Model position in game units: UE local cm / 1.42875, y mirrored (NvPosToUE).
    auto* UV = FxAdd<UMaterialExpressionCustom>(M, -1100, 600); UV->OutputType = CMOT_Float2; UV->Inputs.Reset(); FxIn(UV, TEXT("P"), Local, 0); FxIn(UV, TEXT("Vars"), Vars, 5);
    UV->Code = TEXT("float3 g = float3(P.x, -P.y, P.z) / 1.42875;\nreturn float2(atan2(g.y, g.x) * 0.318471342 + Vars.z, g.z * 0.0250000004 + Vars.y);");
    auto* Tex = FxAdd<UMaterialExpressionTextureSampleParameter2D>(M, -900, 600); Tex->ParameterName = TEXT("Tex"); Tex->SamplerType = SAMPLERTYPE_Color;
    Tex->Texture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture")); Tex->Coordinates.Connect(0, UV);
    auto* Nrm = FxAdd<UMaterialExpressionPixelNormalWS>(M, -900, 800); auto* Cam = FxAdd<UMaterialExpressionCameraVectorWS>(M, -900, 900);
    auto* C = FxAdd<UMaterialExpressionCustom>(M, -400, 0); C->OutputType = CMOT_Float4; C->Inputs.Reset();
    FxIn(C, TEXT("T"), Tex, 5); FxIn(C, TEXT("Fill"), Fill, 5); FxIn(C, TEXT("Rim"), Rim, 5); FxIn(C, TEXT("Vars"), Vars, 5); FxIn(C, TEXT("N"), Nrm, 0); FxIn(C, TEXT("V"), Cam, 0);
    // SLS2089.pso: rim = pow(saturate(1 - N.V), fVars.x); a = tex.a x Fill.a; rgb = (tex.rgb + Fill.rgb) x a; out = rim x RimColor + (rgb, a)
    C->Code = TEXT("float rim = pow(saturate(1 - dot(N, V)), Vars.x);\nfloat a = T.a * Fill.a;\nfloat3 rgb = (T.rgb + Fill.rgb) * a;\nreturn float4(rgb, a) + rim * Rim;");
    auto* Rgb = FxAdd<UMaterialExpressionComponentMask>(M, -200, 0); Rgb->Input.Connect(0, C); Rgb->R = Rgb->G = Rgb->B = true; Rgb->A = false;
    auto* A = FxAdd<UMaterialExpressionComponentMask>(M, -200, 200); A->Input.Connect(0, C); A->R = A->G = A->B = false; A->A = true;
    M->GetEditorOnlyData()->EmissiveColor.Connect(0, Rgb); M->GetEditorOnlyData()->Opacity.Connect(0, A);
    M->PreEditChange(nullptr); M->PostEditChange(); return M;
}
#endif

struct FNvFxPart : FNvWorldPart
{
    struct FOverlay { TArray<TWeakObjectPtr<UMeshComponent>> Comps; TWeakObjectPtr<UMaterialInstanceDynamic> Mat; bool bSeen = false; };
    TWeakObjectPtr<UPostProcessComponent> Post; TWeakObjectPtr<UMaterialInstanceDynamic> ScreenMat;
    TMap<uint64, FOverlay> Overlays;                        // key: ref (low 32 bits) | shader form << 32

    virtual void Tick(ANvWorld& W, float Dt) override
    {
        UNvGame* G = W.GetGame(); if (!G || !G->Fx) return;
        G->Fx->bScreenLive = W.IsAreaReady();               // the effect clock waits for the room (FNvFxState::bScreenLive)
        const FNvFxState& S = *G->Fx;
#if WITH_EDITOR
        // ---- screen
        if (!S.Screen.IsIdentity() && !Post.IsValid())
        {
            static UMaterial* Parent = MakeScreenParent();
            UPostProcessComponent* P = NewObject<UPostProcessComponent>(&W, TEXT("NvFxPost")); P->bUnbound = true; P->Priority = 200.f; P->BlendWeight = 1.f;
            P->SetupAttachment(W.GetRootComponent()); P->RegisterComponent();
            UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(Parent, &W); P->Settings.WeightedBlendables.Array.Add(FWeightedBlendable(1.f, MID));
            Post = P; ScreenMat = MID;
        }
        if (Post.IsValid() && ScreenMat.IsValid())
        {
            Post->bEnabled = !S.Screen.IsIdentity();
            ScreenMat->SetVectorParameterValue(TEXT("Cinematic"), FLinearColor(S.Screen.Cine[0], S.Screen.Cine[1], S.Screen.Cine[2], S.Screen.Cine[3]));
            ScreenMat->SetVectorParameterValue(TEXT("Tint"), S.Screen.Tint); ScreenMat->SetVectorParameterValue(TEXT("Fade"), S.Screen.Fade);
        }
        // ---- membranes
        for (TPair<uint64, FOverlay>& O : Overlays) O.Value.bSeen = false;
        for (const NvFx::FShaderRun& R : S.Shaders)
        {
            if (!MembraneDrawable(R.Data)) continue;
            const uint64 Key = uint64(uint32(R.Ref)) | (uint64(uint32(R.Shader)) << 32);
            FOverlay& O = Overlays.FindOrAdd(Key); O.bSeen = true;
            if (!O.Mat.IsValid())
            {
                static UMaterial* Parents[2] = { MakeMembraneParent(false), MakeMembraneParent(true) };
                UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(Parents[MembraneBlend(R.Data)], &W);
                if (UTexture2D* T = NvLoadTexture(*W.GetReader(), NvTexturePath(R.Data.FillTexture))) MID->SetTextureParameterValue(TEXT("Tex"), T);
                O.Mat = MID;
                const FNvRefState* St = G->FindLoaded(R.Ref);
                if (St && St->Actor.IsValid()) { TArray<UMeshComponent*> Cs; St->Actor->GetComponents<UMeshComponent>(Cs); for (UMeshComponent* C : Cs) O.Comps.Add(C); }
                else if (UMeshComponent* C = Cast<UMeshComponent>(W.ComponentOfRef(R.Ref))) { if (!C->IsA<UInstancedStaticMeshComponent>()) O.Comps.Add(C); }
                for (const TWeakObjectPtr<UMeshComponent>& C : O.Comps) if (C.IsValid()) C->SetOverlayMaterial(MID);
            }
            // CreateEffectData 0x00507830: colour bytes / 255; edge colour - 1 when flag 0x10. Game colours -> UE linear (NvGameLinear).
            FLinearColor Fill = NvGameLinear(R.Data.FillColor.R / 255.f, R.Data.FillColor.G / 255.f, R.Data.FillColor.B / 255.f); Fill.A = R.FillAlpha;
            FLinearColor Rim = (R.Data.Flags & 0x10) ? FLinearColor(R.Data.EdgeColor.R / 255.f - 1.f, R.Data.EdgeColor.G / 255.f - 1.f, R.Data.EdgeColor.B / 255.f - 1.f)
                                                      : NvGameLinear(R.Data.EdgeColor.R / 255.f, R.Data.EdgeColor.G / 255.f, R.Data.EdgeColor.B / 255.f);
            Rim.A = R.EdgeAlpha;
            O.Mat->SetVectorParameterValue(TEXT("Fill"), Fill); O.Mat->SetVectorParameterValue(TEXT("Rim"), Rim);
            O.Mat->SetVectorParameterValue(TEXT("Vars"), FLinearColor(R.Data.EdgeFalloff, R.U, R.V, 0));
        }
        for (auto It = Overlays.CreateIterator(); It; ++It)
            if (!It->Value.bSeen) { for (const TWeakObjectPtr<UMeshComponent>& C : It->Value.Comps) if (C.IsValid() && C->GetOverlayMaterial() == It->Value.Mat.Get()) C->SetOverlayMaterial(nullptr); It.RemoveCurrent(); }
#endif
    }
};
FNvWorldPartReg GFxPart([]() -> TUniquePtr<FNvWorldPart> { return MakeUnique<FNvFxPart>(); });
}

// ================================================================================================ the "Effects" check
static bool RunEffectsCheck(UNvGameReader& Reader, const FString& Params, FString& Report)
{
    bool bOk = true; FString R = TEXT("== Effects check ==\n");
    // ---------- IMAD
    {
        const TArray<int64> Ids = Reader.ListRecords(TEXT("IMAD"));
        TMap<int32, int32> DnamSizes; int32 Ok = 0, Bad = 0, Anim = 0, Cine = 0, Tint = 0, Fade = 0, Blur = 0, Dv = 0, Radial = 0, Dof = 0, Mb = 0, Hdr = 0, Sound = 0, BadTimes = 0; float MaxDur = 0;
        for (int64 Id : Ids)
        {
            NvFx::FImod M; FString E; if (!NvFx::ReadImod(Reader, Id, M, E)) { ++Bad; R += FString::Printf(TEXT("  IMAD %08X: %s\n"), uint32(Id), *E); continue; }
            ++Ok; if (M.BadCounts) { ++Bad; R += FString::Printf(TEXT("  IMAD %08X %s: %d key lists whose size is not the DNAM count\n"), uint32(Id), *M.EditorId, M.BadCounts); }
            DnamSizes.FindOrAdd(M.DataSize)++; Anim += M.bAnimatable; MaxDur = FMath::Max(MaxDur, M.Duration); Sound += (M.IntroSound || M.OutroSound);
            auto Varies = [](const TArray<NvFx::FKey>& Keys, int32 Ch, float Rest) { for (const NvFx::FKey& Key : Keys) if (Key.V[Ch] != Rest) return true; return false; };
            bool bC = false, bH = false; for (int32 I = 0; I < NvFx::ImodRows; ++I) if (Varies(M.Param[I][0], 0, 1.f) || Varies(M.Param[I][1], 0, 0.f)) (I >= 17 ? bC : bH) = true;
            Cine += bC; Hdr += bH; Tint += Varies(M.Tint, 3, 0.f); Fade += Varies(M.Fade, 3, 0.f); Blur += Varies(M.Blur, 0, 0.f); Dv += Varies(M.DoubleVision, 0, 0.f);
            Radial += Varies(M.RadialStrength, 0, 0.f); Dof += Varies(M.DofStrength, 0, 0.f); Mb += Varies(M.MotionBlur, 0, 0.f);
            for (const NvFx::FKey& Key : M.Tint) if (Key.Time < 0.f || Key.Time > 1.f) { ++BadTimes; break; }
        }
        R += FString::Printf(TEXT("IMAD: %d records, %d read, %d with errors; %d animatable (longest %.2f s), %d with sounds\n"), Ids.Num(), Ok, Bad, Anim, MaxDur, Sound);
        R += FString::Printf(TEXT("  use: cinematic %d, tint %d, fade %d  [drawn]; HDR / bloom rows %d, blur %d, double vision %d, radial blur %d, depth of field %d, motion blur %d  [computed, not drawn]; tint key times outside 0..1: %d\n"),
            Cine, Tint, Fade, Hdr, Blur, Dv, Radial, Dof, Mb, BadTimes);
        R += TEXT("  DNAM sizes:"); for (const TPair<int32, int32>& P : DnamSizes) R += FString::Printf(TEXT(" %d bytes x %d"), P.Key, P.Value); R += TEXT("  (244 = the full ImageSpaceModifierEffectData)\n");
        if (Ids.IsEmpty() || Bad) bOk = false;
        // worked values: the first three animatable modifiers with a tint or fade, at 0 / 50 / 100 % of their time, on a mid grey pixel (0.5, 0.4, 0.3)
        int32 Shown = 0;
        for (int64 Id : Ids)
        {
            NvFx::FImod M; FString E; if (Shown >= 3 || !NvFx::ReadImod(Reader, Id, M, E)) continue;
            bool bUse = false; for (const NvFx::FKey& Key : M.Tint) bUse |= Key.V[3] != 0.f; for (const NvFx::FKey& Key : M.Fade) bUse |= Key.V[3] != 0.f;
            if (!bUse) continue; ++Shown;
            R += FString::Printf(TEXT("  %08X %s: animatable %d, duration %.2f s, tint keys %d, fade keys %d\n"), uint32(Id), *M.EditorId, M.bAnimatable ? 1 : 0, M.Duration, M.Tint.Num(), M.Fade.Num());
            for (float T : { 0.f, 0.5f, 1.f })
            {
                NvFx::FScreen S; NvFx::ScreenBegin(S); NvFx::ScreenApply(M, T, 1.f, S); NvFx::ScreenEnd(S);
                const FLinearColor Px = NvFx::CinematicPixel(S, FLinearColor(0.5f, 0.4f, 0.3f));
                R += FString::Printf(TEXT("    t=%.1f: cinematic (%.3f %.3f %.3f %.3f) tint (%.3f %.3f %.3f a %.3f) fade (%.3f %.3f %.3f a %.3f) blur %.2f dv %.2f -> pixel (%.3f %.3f %.3f)\n"),
                    T, S.Cine[0], S.Cine[1], S.Cine[2], S.Cine[3], S.Tint.R, S.Tint.G, S.Tint.B, S.Tint.A, S.Fade.R, S.Fade.G, S.Fade.B, S.Fade.A, S.Blur, S.DoubleVision, Px.R, Px.G, Px.B);
            }
        }
        // the new-game intro's own modifiers (VCG00 / VCG01 scripts), key by key
        for (const TCHAR* Name : { TEXT("WhiteISFX"), TEXT("VCG01FadeInFromBlackISFX"), TEXT("FadeInFromBlack2sISFX"), TEXT("MQ08AllBlackedOutISFX"), TEXT("VCG01PlayerStrainISFX") })
            for (int64 Id : Ids)
            {
                FNvRecord Rec; FString E; if (!Reader.ReadRecord(Id, Rec, E) || Rec.EditorId != Name) continue;
                NvFx::FImod M; if (!NvFx::ReadImod(Reader, Id, M, E)) break;
                R += FString::Printf(TEXT("  intro %08X %s: animatable %d, duration %.2f s, DNAM %d bytes; fade keys:"), uint32(Id), Name, M.bAnimatable ? 1 : 0, M.Duration, M.DataSize);
                for (const NvFx::FKey& Key : M.Fade) R += FString::Printf(TEXT(" [t %.3f rgb %.2f %.2f %.2f a %.2f]"), Key.Time, Key.V[0], Key.V[1], Key.V[2], Key.V[3]);
                R += TEXT("; tint keys:"); for (const NvFx::FKey& Key : M.Tint) R += FString::Printf(TEXT(" [t %.3f rgb %.2f %.2f %.2f a %.2f]"), Key.Time, Key.V[0], Key.V[1], Key.V[2], Key.V[3]);
                R += TEXT("; brightness mult keys:"); for (const NvFx::FKey& Key : M.Param[20][0]) R += FString::Printf(TEXT(" [t %.3f %.2f]"), Key.Time, Key.V[0]);
                R += TEXT("; brightness add keys:"); for (const NvFx::FKey& Key : M.Param[20][1]) R += FString::Printf(TEXT(" [t %.3f %.2f]"), Key.Time, Key.V[0]);
                R += TEXT("\n"); break;
            }
        // self checks of the maths: identity leaves a pixel alone; a full black fade gives black
        { NvFx::FScreen S; NvFx::ScreenBegin(S); NvFx::ScreenEnd(S); const FLinearColor Px = NvFx::CinematicPixel(S, FLinearColor(0.5f, 0.4f, 0.3f));
          const bool bId = S.IsIdentity() && FMath::IsNearlyEqual(Px.R, 0.5f, 1e-5f) && FMath::IsNearlyEqual(Px.G, 0.4f, 1e-5f) && FMath::IsNearlyEqual(Px.B, 0.3f, 1e-5f);
          S.Fade = FLinearColor(0, 0, 0, 1); const FLinearColor Bk = NvFx::CinematicPixel(S, FLinearColor(0.5f, 0.4f, 0.3f)); const bool bBk = FMath::Abs(Bk.R) + FMath::Abs(Bk.G) + FMath::Abs(Bk.B) < 1e-5f;
          R += FString::Printf(TEXT("  maths: no modifier = pixel unchanged %s; full black fade = black %s\n"), bId ? TEXT("OK") : TEXT("FAIL"), bBk ? TEXT("OK") : TEXT("FAIL")); if (!bId || !bBk) bOk = false; }
    }
    // ---------- EFSH
    {
        const TArray<int64> Ids = Reader.ListRecords(TEXT("EFSH"));
        int32 Ok = 0, Bad = 0, Membrane = 0, Particles = 0, Skin = 0, Inverse = 0, FillTex = 0, FillMissing = 0, PartTex = 0, PartMissing = 0, Holes = 0, Drawable = 0; TMap<FString, int32> Blends, Sizes;
        for (int64 Id : Ids)
        {
            NvFx::FShader D; FString E; if (!NvFx::ReadShader(Reader, Id, D, E)) { ++Bad; R += FString::Printf(TEXT("  EFSH %08X: %s\n"), uint32(Id), *E); continue; }
            ++Ok; Sizes.FindOrAdd(FString::FromInt(D.DataSize))++;
            Membrane += D.HasMembrane(); Particles += D.HasParticles(); Skin += (D.Flags & 0x20) != 0; Inverse += (D.Flags & 0x10) != 0; Holes += !D.HolesTexture.IsEmpty(); Drawable += MembraneDrawable(D);
            if (D.HasMembrane()) Blends.FindOrAdd(FString::Printf(TEXT("src %u dest %u op %u"), D.SrcBlend, D.DestBlend, D.BlendOp))++;
            if (!D.FillTexture.IsEmpty()) { ++FillTex; if (!NvTextureExists(Reader, NvTexturePath(D.FillTexture))) ++FillMissing; }
            if (!D.ParticleTexture.IsEmpty()) { ++PartTex; if (!NvTextureExists(Reader, NvTexturePath(D.ParticleTexture))) ++PartMissing; }
        }
        R += FString::Printf(TEXT("EFSH: %d records, %d read, %d with errors; membrane %d (skin only %d, edge inverse %d, holes texture %d), particles %d\n"), Ids.Num(), Ok, Bad, Membrane, Skin, Inverse, Holes, Particles);
        R += FString::Printf(TEXT("  fill textures %d (missing %d), particle textures %d (missing %d); membranes the UE side draws: %d of %d\n"), FillTex, FillMissing, PartTex, PartMissing, Drawable, Membrane);
        R += TEXT("  DATA sizes:"); for (const TPair<FString, int32>& P : Sizes) R += FString::Printf(TEXT(" %s bytes x %d"), *P.Key, P.Value); R += TEXT("\n");
        R += TEXT("  membrane blend pairs:"); for (const TPair<FString, int32>& P : Blends) R += FString::Printf(TEXT(" [%s] x %d"), *P.Key, P.Value); R += TEXT("\n");
        if (Ids.IsEmpty() || Bad) bOk = false;
        // worked run: the first drawable shader, 60 frames a second: play 3 s, then stop
        for (int64 Id : Ids)
        {
            NvFx::FShaderRun Run; FString E; if (!NvFx::ReadShader(Reader, Id, Run.Data, E) || !MembraneDrawable(Run.Data)) continue;
            const NvFx::FShader& D = Run.Data;
            R += FString::Printf(TEXT("  %08X %s: fill %s colour (%d %d %d) in %.2f full %.2f out %.2f persist %.2f ratio %.2f pulse %.2f x %.2f Hz; edge colour (%d %d %d) in %.2f full %.2f out %.2f persist %.2f ratio %.2f falloff %.2f; uv speed %.2f %.2f\n"),
                uint32(Id), *D.EditorId, *D.FillTexture, D.FillColor.R, D.FillColor.G, D.FillColor.B, D.Fill.FadeIn, D.Fill.Full, D.Fill.FadeOut, D.Fill.Persist, D.Fill.FullRatio, D.Fill.PulseAmp, D.Fill.PulseFreq,
                D.EdgeColor.R, D.EdgeColor.G, D.EdgeColor.B, D.Edge.FadeIn, D.Edge.Full, D.Edge.FadeOut, D.Edge.Persist, D.Edge.FullRatio, D.EdgeFalloff, D.TexAnimU, D.TexAnimV);
            FString Line = TEXT("    fill / edge alpha at"); bool bAlive = true; int32 Frames = 0;
            for (int32 F = 1; F <= 600 && bAlive; ++F)
            {
                if (F == 181) Run.bReleasing = true;        // StopMagicShaderVisuals after 3 s
                bAlive = NvFx::ShaderStep(Run, 1.f / 60.f); Frames = F;
                if (F == 6 || F == 30 || F == 60 || F == 180 || F == 186) Line += FString::Printf(TEXT(" %.2fs %.3f / %.3f;"), F / 60.f, Run.FillAlpha, Run.EdgeAlpha);
            }
            R += Line + FString::Printf(TEXT(" ended after %.2f s (stop at 3.00 s)\n"), Frames / 60.f);
            if (bAlive) { R += TEXT("    FAIL: the effect never ended after the stop\n"); bOk = false; }
            break;
        }
    }
    // ---------- screen blood
    {
        TStrongObjectPtr<UGameInstance> GI(NewObject<UGameInstance>()); TStrongObjectPtr<UNvGame> GP(NewObject<UNvGame>(GI.Get())); UNvGame& G = *GP; G.Reader = &Reader;
        const int32 A = NvFxScreenBlood(G, 4, 0.f), B = NvFxScreenBlood(G, 20, 2.f); const NvFx::FSplatSettings& S = G.Fx->Splat;
        R += TEXT("screen blood settings:\n") + S.Sources;
        R += FString::Printf(TEXT("  textures: alpha %s (%s), colour %s (%s), flare %s (%s)\n"), *S.AlphaTexture, NvTextureExists(Reader, NvTexturePath(S.AlphaTexture)) ? TEXT("found") : TEXT("MISSING"),
            *S.ColorTexture, NvTextureExists(Reader, NvTexturePath(S.ColorTexture)) ? TEXT("found") : TEXT("MISSING"), *S.FlareTexture, NvTextureExists(Reader, NvTexturePath(S.FlareTexture)) ? TEXT("found") : TEXT("MISSING"));
        R += FString::Printf(TEXT("  TriggerScreenBlood 4 -> %d quads; then 20 for 2 s -> %d quads (max %d at once)\n"), A, B, S.MaxCount);
        const bool bCap = A == FMath::Min(4, S.MaxCount) && B == FMath::Min(20, S.MaxCount - A);
        bool bRange = true; for (const NvFx::FSplatGroup& Grp : G.Fx->Splats) for (const NvFx::FSplat& Q : Grp.Quads) bRange &= Q.Half >= S.MinSize && Q.Half <= S.MaxSize && Q.Opacity >= 0.f && Q.Opacity <= 1.f && FMath::Abs(Q.Pos.X) <= 0.5f && FMath::Abs(Q.Pos.Y) <= 0.5f;
        if (G.Fx->Splats.Num()) { const NvFx::FSplat& Q = G.Fx->Splats[0].Quads[0]; R += FString::Printf(TEXT("  first quad: centre (%.3f x aspect, %.3f) half size %.3f opacity %.3f sheet quarter (%.1f, %.1f)\n"), Q.Pos.X, Q.Pos.Y, Q.Half, Q.Opacity, Q.Uv.X, Q.Uv.Y); }
        // the 2 s group ends first; the first group (fBloodSplatterDuration) fades from fadeStart x life: half way through the fade its alpha is 0.5
        const float Mid = S.Duration * (S.FadeStart + (1.f - S.FadeStart) * 0.5f); const float Times[4] = { 1.f, 2.1f, Mid, S.Duration + 0.1f }; float At[4] = {}; int32 Left[4] = {}; double Now = 0;
        for (int32 I = 0; I < 4; ++I) { while (Now < Times[I] - 1e-4) { NvFxAdvance(G, 1.f / 60.f); Now += 1.0 / 60.0; } At[I] = G.Fx->Splats.Num() ? G.Fx->Splats[0].Alpha : -1.f; Left[I] = G.Fx->SplatCount; }
        R += FString::Printf(TEXT("  first group's alpha / quads left: %.1f s %.2f / %d; %.1f s %.2f / %d; %.1f s %.2f / %d; %.1f s %.2f / %d (fade starts at %.0f %% of the life)\n"),
            Times[0], At[0], Left[0], Times[1], At[1], Left[1], Times[2], At[2], Left[2], Times[3], At[3], Left[3], S.FadeStart * 100.f);
        const bool bLife = Left[0] == A + B && Left[1] == A && Left[3] == 0 && FMath::IsNearlyEqual(At[2], 0.5f, 0.02f);
        R += FString::Printf(TEXT("  cap %s, ranges %s, lifetimes %s; drawing: OFF (the blood pixel shader is not in the shader dump, see the Unproven list)\n"), bCap ? TEXT("OK") : TEXT("FAIL"), bRange ? TEXT("OK") : TEXT("FAIL"), bLife ? TEXT("OK") : TEXT("FAIL"));
        if (!bCap || !bRange || !bLife) bOk = false;
        // reference fade: a faded Disable on a loaded reference keeps it enabled for fFadeOutTime, then disables it
        {
            int64 Pick = 0; for (int64 Id : Reader.ListRecords(TEXT("REFR"))) { FNvRefState& St = G.Ref(Id); if (St.bLoaded && !St.bDisabled && !St.EnableParent) { Pick = Id; break; } }
            if (Pick)
            {
                TSet<int64> Active; Active.Add(Pick); G.SetActiveRefs(Active);
                G.QueueDisable(Pick, true); G.FlushDelayed(); const bool bHeld = G.IsEnabled(Pick); const float Out = G.Fx->FadeOutTime, In = G.Fx->FadeInTime;
                int32 Frames = 0; while (G.IsEnabled(Pick) && Frames < 6000) { NvFxAdvance(G, 1.f / 60.f); ++Frames; }
                const float Took = Frames / 60.f; const bool bTime = FMath::IsNearlyEqual(Took, Out, 0.05f);
                G.SetEnabled(Pick, true); NvFxFadeIn(G, Pick); int32 FramesIn = 0; while (NvFxRefAlpha(G, Pick) < 1.f && FramesIn < 6000) { NvFxAdvance(G, 1.f / 60.f); ++FramesIn; }
                const bool bIn = FMath::IsNearlyEqual(FramesIn / 60.f, In, 0.05f);
                R += FString::Printf(TEXT("reference fade (REFR %08X): Disable 1 -> still enabled after the queue ran %s; disabled after %.2f s (fFadeOutTime %.2f) %s; Enable -> fully shown after %.2f s (fFadeInTime %.2f) %s; the alpha is not drawn (Unproven list)\n"),
                    uint32(Pick), bHeld ? TEXT("OK") : TEXT("FAIL"), Took, Out, bTime ? TEXT("OK") : TEXT("FAIL"), FramesIn / 60.f, In, bIn ? TEXT("OK") : TEXT("FAIL"));
                if (!bHeld || !bTime || !bIn) bOk = false;
            }
            else { R += TEXT("reference fade: no usable REFR found FAIL\n"); bOk = false; }
        }
        // image-space instances through the live state: apply twice, remove once
        const TArray<int64> Imads = Reader.ListRecords(TEXT("IMAD"));
        if (Imads.Num())
        {
            const bool bA = NvFxApplyImod(G, Imads[0], 1.f) && NvFxApplyImod(G, Imads[0], 0.5f); NvFxAdvance(G, 1.f / 60.f);
            const bool bOn = NvFxImodActive(G, Imads[0]); const int32 Removed = NvFxRemoveImod(G, Imads[0]);
            R += FString::Printf(TEXT("live state: ApplyImageSpaceModifier x 2 -> active %d; RemoveImageSpaceModifier removed %d; active after %d\n"), bOn ? 1 : 0, Removed, NvFxImodActive(G, Imads[0]) ? 1 : 0);
            if (!bA || !bOn || Removed != 2 || NvFxImodActive(G, Imads[0])) bOk = false;
        }
    }
    R += TEXT("\nNothing here was seen on screen: the screen material and the membrane overlay are built from the game's shader text but were not run in a window.\n");
    R += FString::Printf(TEXT("\nNEW VEGAS CHECK Effects %s\n"), bOk ? TEXT("PASS") : TEXT("FAIL"));
    Report = R; return bOk;
}
static FNvCheck GEffectsCheck(TEXT("Effects"), &RunEffectsCheck);
