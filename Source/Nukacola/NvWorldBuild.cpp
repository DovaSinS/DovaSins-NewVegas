// NvWorldBuild.cpp: the data half of the New Vegas world (cells -> refs -> models -> mesh descriptions, land), textures, materials.
// No UObject is made on the data path (NvBuildCellData, NvGetModel), so it runs on worker threads and headless.
// Ported from: tes.cpp (grid cell of a position, 0x004572e0), the LAND layout (xEdit + NvFormsWorld.cpp). Mesh building follows the old
// DovahKin code (its DovahWorldBuild.cpp FillMesh / MakeGround, read, not called; not in this repo).
#include "NvWorld.h"
#include "NifFile.h"
#include "NewVegasBinary.h"
#include "StaticMeshAttributes.h"
#include "Async/ParallelFor.h"
#include "HAL/PlatformTime.h"
#include "Misc/ScopeLock.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Paths.h"
#include "Engine/Texture2D.h"
#include "DDSFile.h"
#include "TextureResource.h"
#include "Materials/MaterialInterface.h"
#if WITH_EDITOR
#include "Materials/Material.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionVertexColor.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionAdd.h"
#include "Materials/MaterialExpressionSubtract.h"
#include "Materials/MaterialExpressionLinearInterpolate.h"
#include "Materials/MaterialExpressionPower.h"
#include "Materials/MaterialExpressionMax.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionComponentMask.h"
#include "Materials/MaterialExpressionAppendVector.h"
#include "Materials/MaterialExpressionSaturate.h"
#include "Materials/MaterialExpressionNormalize.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionWorldPosition.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#endif

using namespace NvForms;

static constexpr float BinormalSign = -1.f;    // UE side, not a game value: sign of the mesh tangents' binormal (the older Dovah meshes were checked on screen)

static FNvUnproven U_LandSpec(TEXT("World"), TEXT("land texture specular exponent per layer (LTEX SNAM)"), TEXT("proven: the land lighting pixel shaders (landlighting.p.hlsl SPECULAR, SLS2063 / 2066 / 2068 / 2069) use it as a Blinn-Phong exponent (see shaders-disasm); UE has no Blinn-Phong lobe, GGX roughness from the exponent (alpha^2 = 2 / (n + 2), doc: Walter 2007 / Karis 2013, not confirmed in the game code) is not applied: fixed roughness 0.95"));
// land blend (proven): the land pixel shaders (SLS2100.. LandO) compute sum_i(w_i x tex_i) and N = normalize(sum_i w_i (n_i - 0.5) x 2) from per-vertex weights; the base layer's weight is the remainder 1 - sum(others)
// (tesland_od_variant.cpp AdjustTextureArrays 0x0053a940, SetNewDefaultTexture 0x0053ace0): the ground material below does the same sums.
static FNvUnproven U_WaterLook(TEXT("World"), TEXT("water colour over depth, reflection, waves"), TEXT("disassembled (WATER000..037.pso, WATER007 = no reflection / refraction / depth): colour = lerp(lerp(Shallow, Deep, d), Reflection, fresnel) + sun glint, then fog; d = VarAmounts.z + (1 - f)(1 - VarAmounts.z), f = sat(2 - eyeDistance / 4096) (4096 game units from the shader constants); with the DEPTH variants d comes from the scene depth under the surface between DepthFalloff x and y. Not ported: VarAmounts / FresnelRI / DepthFalloff come from the water material built from the WATR form (teswater.cpp), whose WATR-field mapping is not in the decompile. UE side: a flat translucent plane in the shallow colour, opacity = WATR opacity / 255"));
static FNvUnproven U_Primitives(TEXT("World"), TEXT("placed primitives (XPRM boxes / planes / spheres)"), TEXT("todo: 0x004a63f0 BGSPrimitiveBox::Build: bgsprimitive.cpp BGSPrimitiveBox::Build 0x004a63f0 makes only a coloured debug node: trigger / occlusion / portal volumes are not drawn and get no collision here"));
static FNvUnproven U_Materials(TEXT("World"), TEXT("model / water material roughness and specular"), TEXT("proven: model specular = pow(sat(N.H), exponent) x normal-map alpha x light colour x LightData.w, summed after the diffuse (SLS2017.pso); the exponent is a material value of the NIF (not read here). UE has no Blinn-Phong lobe, so fixed roughness 0.85 / 0.05 (water) and specular 0.2 / 0.6 / 0.1 (land) stay UE choices"));
static FNvUnproven U_NoLightingEffects(TEXT("World"),TEXT("BSShaderNoLightingProperty effect rendering"),TEXT("OFF: ordinary lit translucency produced opaque white panels; a tested additive/falloff translation remained excessively bright. Sources BSShaderNoLighting 0x00bc7720, geometry colour setup 0x00b700d0 and NOLIGHT shader disassembly establish required inputs, but full original brightness/compositing parity is not implemented. Character transparency stays enabled; no model-name blacklist or quest state changes."));

// Fallout_default.ini next to the game's Data folder (the user's Fallout.ini is not read). Cached per reader generation; thread safe.
static bool NvIniGet(UNvGameReader& R, const TCHAR* Section, const TCHAR* Key, FString& Out)
{
    static FCriticalSection Lock; static FConfigFile Ini; static int32 Gen = -1;
    FScopeLock L(&Lock);
    if (Gen != R.Generation) { Ini = FConfigFile(); Ini.Read(FPaths::GetPath(R.DataRoot) / TEXT("Fallout_default.ini")); Gen = R.Generation; }
    return Ini.GetString(Section, Key, Out) && !Out.IsEmpty();
}
float NvIniFloat(UNvGameReader& R, const TCHAR* Section, const TCHAR* Key, float Fallback) { FString V; return NvIniGet(R, Section, Key, V) ? FCString::Atof(*V) : Fallback; }
FString NvIniString(UNvGameReader& R, const TCHAR* Section, const TCHAR* Key, const FString& Fallback) { FString V; return NvIniGet(R, Section, Key, V) ? V : Fallback; }

// ---------------------------------------------------------------- paths
FString NvTexturePath(FString P)
{
    P.TrimStartAndEndInline(); P.ReplaceInline(TEXT("/"), TEXT("\\")); P.ToLowerInline();
    if (P.IsEmpty()) return P;
    while (P.StartsWith(TEXT("\\"))) P.RightChopInline(1);
    if (P.StartsWith(TEXT("data\\textures\\"))) P.RightChopInline(5);
    if (!P.StartsWith(TEXT("textures\\"))) P = TEXT("textures\\") + P;
    return P;
}

static FString NvModelPath(FString P)
{
    P.TrimStartAndEndInline(); P.ReplaceInline(TEXT("/"), TEXT("\\")); P.ToLowerInline();
    if (P.IsEmpty()) return P;
    while (P.StartsWith(TEXT("\\"))) P.RightChopInline(1);
    if (P.StartsWith(TEXT("data\\meshes\\"))) P.RightChopInline(5);
    if (!P.StartsWith(TEXT("meshes\\"))) P = TEXT("meshes\\") + P;
    return P;
}

static FCriticalSection GTexLock;
static TSet<FString> GTexSet; static int32 GTexGeneration = -1;

bool NvTextureExists(UNvGameReader& Reader, const FString& TexturePath)
{
    FScopeLock L(&GTexLock);
    if (GTexGeneration != Reader.Generation || GTexSet.IsEmpty())
    {
        GTexSet.Reset(); GTexGeneration = Reader.Generation;
        for (const FString& A : Reader.ListAssets(TEXT("textures/"))) GTexSet.Add(A);
    }
    FString K = TexturePath.ToLower(); K.ReplaceInline(TEXT("\\"), TEXT("/"));
    return GTexSet.Contains(K);
}

// ---------------------------------------------------------------- models
static FCriticalSection GModelLock;
static TMap<FString, TSharedPtr<FNvModel>> GModels;

namespace
{
struct FMdTarget                                       // one mesh description being filled (the still part of a model, or one moving node's leaf)
{
    FMeshDescription* MD; FStaticMeshAttributes Attr; TArray<FNvSection>* Sections; FBox Box = FBox(EForceInit::ForceInit);
    FMdTarget(TArray<FNvSection>* InSections) : MD(new FMeshDescription()), Attr(*MD), Sections(InSections) { Attr.Register(); }
};

// One shape into a target. MeshPose: the node's frame applied to the points now (still parts on a node: its start pose); BoundsPose: the pose the bounds are taken in.
void EmitShape(FNvModel& M, FMdTarget& T, const FNifShape& S, const FNifXf* MeshPose, const FNifXf* BoundsPose)
{
    FStaticMeshAttributes& Attr = T.Attr;
    auto VPos = Attr.GetVertexPositions(); auto VNrm = Attr.GetVertexInstanceNormals(); auto VTan = Attr.GetVertexInstanceTangents();
    auto VSign = Attr.GetVertexInstanceBinormalSigns(); auto VUV = Attr.GetVertexInstanceUVs(); auto VCol = Attr.GetVertexInstanceColors();
    auto Slot = Attr.GetPolygonGroupMaterialSlotNames();
    const float CM = float(NvUnitCm);
    FNvSection Sec;
    if (S.Textures.Num() > 0) Sec.Diffuse = NvTexturePath(S.Textures[0]);
    if (S.Textures.Num() > 1) Sec.Normal = NvTexturePath(S.Textures[1]);
    if (S.Textures.Num() > 2) Sec.Glow = NvTexturePath(S.Textures[2]);
    const bool bTest = S.bAlpha && (S.AlphaFlags & 0x200), bBlend = S.bAlpha && (S.AlphaFlags & 0x1);   // NiAlphaProperty: bit 0 blend, bit 9 test
    Sec.bMasked = bTest; Sec.bBlend = !bTest && bBlend;
    Sec.Cutoff = bTest ? (S.AlphaThreshold + 0.5f) / 255.f : 0.f;   // test function GREATER (nif.xml default flags 4844): 8-bit alpha > threshold  <=>  alpha >= (threshold + 0.5) / 255
    Sec.bTwoSided = S.bTwoSided;
    const FName Name(*FString::Printf(TEXT("S%d"), T.Sections->Num()));
    const FPolygonGroupID G = T.MD->CreatePolygonGroup(); Slot[G] = Name; T.Sections->Add(Sec);

    // src: BSShaderProperty geometry setup 0x00b700d0 enables vertex-colour flag 0x20 when NiGeometryData::m_pkColor exists, even if the stored NIF flag is clear.
    const bool bColors = S.Color.Num() == S.Pos.Num() && (S.FoShaderType>=0 || (S.Flags2 & (1u << 5)));
    const bool bNormals = S.Normal.Num() == S.Pos.Num(), bUV = S.UV.Num() == S.Pos.Num();
    TArray<FVector3f> Tan; Tan.SetNumZeroed(S.Pos.Num());
    if (bUV)
        for (int32 t = 0; t + 2 < S.Index.Num(); t += 3)
        {
            const uint32 A = S.Index[t], B = S.Index[t + 1], C = S.Index[t + 2];
            if (A >= uint32(S.Pos.Num()) || B >= uint32(S.Pos.Num()) || C >= uint32(S.Pos.Num())) continue;
            const FVector3f E1 = S.Pos[B] - S.Pos[A], E2 = S.Pos[C] - S.Pos[A];
            const FVector2f D1 = S.UV[B] - S.UV[A], D2 = S.UV[C] - S.UV[A];
            const float R = D1.X * D2.Y - D2.X * D1.Y;
            if (FMath::Abs(R) < 1e-12f) continue;
            const FVector3f T3 = (E1 * D2.Y - E2 * D1.Y) / R;
            Tan[A] += T3; Tan[B] += T3; Tan[C] += T3;
        }
    TArray<FVertexInstanceID> Inst; Inst.Reserve(S.Pos.Num());
    for (int32 v = 0; v < S.Pos.Num(); ++v)
    {
        FVector3f P = S.Pos[v];
        FVector3f N = bNormals && S.Normal[v].IsNormalized() ? S.Normal[v] : FVector3f::UpVector;
        FVector3f Tg = Tan[v];
        if (BoundsPose) { const FVector3f Q = BoundsPose->Point(P); T.Box += FVector(Q.X * CM, -Q.Y * CM, Q.Z * CM); }
        if (MeshPose) { P = MeshPose->Point(P); N = MeshPose->Dir(N).GetSafeNormal(); Tg = MeshPose->Dir(Tg); }
        const FVertexID V = T.MD->CreateVertex();
        VPos[V] = FVector3f(P.X * CM, -P.Y * CM, P.Z * CM);                         // game -> UE: y mirrored
        if (!BoundsPose) T.Box += FVector(VPos[V]);
        const FVertexInstanceID I = T.MD->CreateVertexInstance(V);
        FVector3f Tv = Tg - N * FVector3f::DotProduct(N, Tg);
        Tv = Tv.IsNearlyZero() ? FVector3f::ForwardVector : Tv.GetSafeNormal();
        VNrm[I] = FVector3f(N.X, -N.Y, N.Z); VTan[I] = FVector3f(Tv.X, -Tv.Y, Tv.Z); VSign[I] = BinormalSign;
        VUV.Set(I, 0, bUV ? S.UV[v] : FVector2f::ZeroVector);
        FColor Cl = bColors ? S.Color[v] : FColor::White; // src: NOLIGHTTEXVC.pso multiplies the full RGBA vertex colour, including alpha.
        VCol[I] = FVector4f(FLinearColor(Cl));
        Inst.Add(I);
    }
    for (int32 t = 0; t + 2 < S.Index.Num(); t += 3)
    {
        const uint32 A = S.Index[t], B = S.Index[t + 1], C = S.Index[t + 2];
        if (A >= uint32(Inst.Num()) || B >= uint32(Inst.Num()) || C >= uint32(Inst.Num()) || A == B || B == C || A == C) continue;
        T.MD->CreateTriangle(G, {Inst[A], Inst[B], Inst[C]});                        // game order (the old code checked: flipped shows walls from inside)
        ++M.Tris;
    }
    M.Verts += S.Pos.Num();
}
}

TSharedPtr<FMeshDescription> NvShapeMesh(const FNifShape& S, FNvSection& Sec)
{   // one shape as it is stored (a shape on a moving node: relative to that node, FNifShape::Anim); the same converter as the world's models
    FNvModel M; TArray<FNvSection> Secs; FMdTarget T(&Secs);
    EmitShape(M, T, S, nullptr, nullptr);
    if (Secs.IsEmpty() || !M.Tris) { delete T.MD; return nullptr; }
    Sec = Secs[0]; return MakeShareable(T.MD);
}

// Alternate textures. src: TESModelTextureSwap::ApplyTextureSwaps 0x0048afe0 / ApplyTextureSwapToNode 0x0048b130: the model's geometry is numbered in a depth-first walk and the swap with that
// number replaces the shape's whole texture set by the TXST's (BGSTextureSet::BuildShaderTextureSet); the null texture set (form 0x28 "NullTextureSet", InitializeNullTextureSet 0x00593140) hides the shape.
// The record also names the shape: it is used here only to prove the number (and to place the swap when hidden parts made our numbering unsure).
TMap<int32, FNvSwapTex> NvResolveSwaps(UNvGameReader& Reader, const FNif& Nif, const TArray<FNvSwap>& Swaps, FNvSwapCount& Count)
{
    TMap<int32, FNvSwapTex> Out;
    for (const FNvSwap& W : Swaps)
    {
        int32 At = -1, Named = -1, NamedCount = 0, Numbered = -1;
        for (int32 I = 0; I < Nif.Shapes.Num(); ++I)
        {
            if (Nif.Shapes[I].GeomIndex == W.Index) Numbered = I;
            if (Nif.Shapes[I].GeomIndex == W.Index && Nif.Shapes[I].Name.Equals(W.Shape, ESearchCase::IgnoreCase)) At = I;
            if (Nif.Shapes[I].Name.Equals(W.Shape, ESearchCase::IgnoreCase)) { Named = I; ++NamedCount; }
        }
        // the game goes by the number alone; a record whose name is stale ("UpperBody" for the shape "UpperBody:0") still lands on its number
        if (At >= 0) ++Count.ByIndex; else if (NamedCount == 1) { At = Named; ++Count.ByName; } else if (Numbered >= 0) { At = Numbered; ++Count.IndexOnly; } else { ++Count.Missed; continue; }
        FNvSwapTex& T = Out.Add(At);
        if (W.TextureSet == 0x28) { T.bHide = true; ++Count.Hidden; continue; }
        FNvRecord Rec; FString E; NvForms::FTextureSet Set;
        if (!Reader.ReadRecord(W.TextureSet, Rec, E) || !NvForms::NvReadTextureSet(Reader, Rec, Set, E)) { Out.Remove(At); ++Count.Missed; continue; }
        // BGSTextureSet::GetTexture 0x00592e70: shader slot 0 diffuse = TX00, 1 normal = TX01, 2 glow = TX03, 3 height = TX04, 4 environment = TX05, 5 environment mask = TX02
        static const int32 Slot[6] = { 0, 1, 3, 4, 5, 2 };
        for (int32 K = 0; K < 6; ++K) T.Tex.Add(Set.Tex[Slot[K]]);
    }
    return Out;
}

static void FillModel(FNvModel& M, const FNif& Nif, const TMap<int32, FNvSwapTex>& Swap)
{
    FMdTarget Still(&M.Sections);
    TMap<int32, TUniquePtr<FMdTarget>> Leaves; TMap<int32, TUniquePtr<TArray<FNvSection>>> LeafSections;
    auto HasTrack = [&](int32 Anim) { for (const FNif::FSeqTrack& Tr : Nif.SeqTracks) if (Tr.Anim == Anim) return true; return false; };
    for (int32 ShapeI = 0; ShapeI < Nif.Shapes.Num(); ++ShapeI)
    {
        const FNvSwapTex* Sw = Swap.Find(ShapeI);
        if (Sw && Sw->bHide) continue;                                                // the null texture set: the game culls the shape
        FNifShape Swapped; if (Sw) { Swapped = Nif.Shapes[ShapeI]; Swapped.Textures = Sw->Tex; }
        const FNifShape& S = Sw ? Swapped : Nif.Shapes[ShapeI];
        if (S.Index.IsEmpty() || S.Pos.IsEmpty() || S.Shader.IsEmpty()) continue;   // no shader = helper part (bones, emitters, flow planes)
        if (S.SkyType >= 0 || S.FoShaderType == 2) continue;                          // sky parts
        // src: original BSShaderNoLighting 0x00bc7720/NOLIGHT shaders have a separate unlit, additive/falloff pipeline. The ordinary lit material is not a valid substitute.
        // Live test confirmed solid white panels and severe overbrightness. Keep this unsupported effect class off under the project's no-guessing rule.
        if(S.Shader==TEXT("BSShaderNoLightingProperty")) continue;
        if (S.Anim >= 0 && Nif.Anims.IsValidIndex(S.Anim))
        {
            const FNifXf Rest = Nif.AnimAt(S.Anim, 0.f);                              // the node's pose at the start: shape points are relative to the node (NifFile.h FNifShape::Anim)
            if (HasTrack(S.Anim))                                                     // door leaf: only the model's own Open / Close sequences move it; kept apart, node-relative
            {
                TUniquePtr<FMdTarget>& L = Leaves.FindOrAdd(S.Anim);
                if (!L) { TUniquePtr<TArray<FNvSection>>& Sec = LeafSections.Add(S.Anim, MakeUnique<TArray<FNvSection>>()); L = MakeUnique<FMdTarget>(Sec.Get()); }
                EmitShape(M, *L, S, nullptr, &Rest);
            }
            else EmitShape(M, Still, S, &Rest, &Rest);
            continue;
        }
        EmitShape(M, Still, S, nullptr, nullptr);
    }
    if (M.Sections.IsEmpty()) delete Still.MD;
    else { M.Draw = MakeShareable(Still.MD); M.Bounds = Still.Box; }
    for (TPair<int32, TUniquePtr<FMdTarget>>& L : Leaves)
    {
        FNvMovePart& Part = M.Moving.AddDefaulted_GetRef();
        Part.Anim = L.Key; Part.Sections = *LeafSections[L.Key]; Part.Draw = MakeShareable(L.Value->MD);
        if (L.Value->Box.IsValid) M.Bounds += L.Value->Box;
    }
    if (!M.Moving.IsEmpty())
    {
        M.Motion = MakeShared<FNif>(); M.Motion->Anims = Nif.Anims; M.Motion->SeqTracks = Nif.SeqTracks;     // all AnimAt needs
        M.OpenSeconds = Nif.SeqLength(TEXT("Open")); M.CloseSeconds = Nif.SeqLength(TEXT("Close"));
    }

    const float CM = float(NvUnitCm);
    for (const TPair<FString, int32>& N : Nif.HitNotes) M.HavokNotes += N.Value;
    if (Nif.Hit.Num() >= 3)
    {
        FMeshDescription* HD = new FMeshDescription();
        FStaticMeshAttributes HA(*HD); HA.Register();
        auto HPos = HA.GetVertexPositions();
        const FPolygonGroupID HG = HD->CreatePolygonGroup(); HA.GetPolygonGroupMaterialSlotNames()[HG] = TEXT("Hit");
        for (int32 t = 0; t + 2 < Nif.Hit.Num(); t += 3)
        {
            FVertexInstanceID I[3];
            for (int32 k = 0; k < 3; ++k)
            {
                const FVector3f& P = Nif.Hit[t + k];
                const FVertexID V = HD->CreateVertex(); HPos[V] = FVector3f(P.X * CM, -P.Y * CM, P.Z * CM);
                I[k] = HD->CreateVertexInstance(V);
            }
            HD->CreateTriangle(HG, {I[0], I[2], I[1]}); ++M.HitTris;
        }
        M.Hit = MakeShareable(HD);
    }
}

void NvClearModelCache() { FScopeLock L(&GModelLock); GModels.Reset(); }

TSharedPtr<FNvModel> NvGetModel(UNvGameReader& Reader, const FString& ModelPath, bool /*bWantHit*/, const TArray<FNvSwap>* Swaps)
{
    const FString File = NvModelPath(ModelPath);
    FString Key = File;                                                              // a model with alternate textures is its own cached model
    if (Swaps && Swaps->Num()) { FString Sig; for (const FNvSwap& W : *Swaps) Sig += FString::Printf(TEXT("|%d:%s:%llx"), W.Index, *W.Shape, uint64(W.TextureSet)); Key += FString::Printf(TEXT("#swap%08x"), GetTypeHash(Sig)); }
    {
        FScopeLock L(&GModelLock);
        if (TSharedPtr<FNvModel>* F = GModels.Find(Key)) return *F;
    }
    TSharedPtr<FNvModel> M = MakeShared<FNvModel>(); M->Path = Key;
    TArray<uint8> Bytes; FString Err;
    if (File.IsEmpty()) M->Error = TEXT("empty path");
    else if (!Reader.ReadAsset(File, Bytes, Err)) M->Error = TEXT("not found");
    else
    {
        FNif Nif;
        if (!Nif.Parse(Bytes, Err)) M->Error = TEXT("parse: ") + Err;
        else { FillModel(*M, Nif, Swaps && Swaps->Num() ? NvResolveSwaps(Reader, Nif, *Swaps, M->SwapCount) : TMap<int32, FNvSwapTex>()); M->bOk = true; }
    }
    FScopeLock L(&GModelLock);
    if (TSharedPtr<FNvModel>* F = GModels.Find(Key)) return *F;    // another worker was faster
    GModels.Add(Key, M);
    return M;
}

// ---------------------------------------------------------------- base records
bool NvIsMarkerBase(const FNvRecord& Record,const FString& Model)
{
    // src: TESObject vtable marker slot0154 ->0050f9e0; TESDataHandler initialization resolves marker globals to these original form IDs.
    // ModelOwner::GetModelNode 0x0050fe50 creates an empty BSFadeNode for these markers instead of their editor geometry.
    const int64 Id=Record.FormId;
    if(Id>=100 && Id<=119) return true;
    if(Record.Signature==TEXT("STAT"))
    {
        switch(Id) { case 0x1:case 0x2:case 0x6:case 0x5:case 0x3:case 0x10:case 0x12:case 0x3b:case 0x34:case 0x32:case 0x15:case 0x33:case 0x23:case 0x24:return true; }
    }
    if(Record.Signature==TEXT("DOOR") && Id==0x4) return true;
    return Record.Signature==TEXT("ACTI") && Model.Equals(TEXT("EditorMarker.NIF"),ESearchCase::IgnoreCase); // src: 0x0050f9e0 type 21 exact model comparison.
}
namespace
{
struct FNvBase
{
    bool bOk = false; FString Sig, Edid, Model; TArray<FNvSwap> Swaps; FNvLightDesc Light; uint8 DoorFlags = 0; bool bTree = false, bDrawable = false, bActivatable = false;
};
FCriticalSection GBaseLock; TMap<int64, TSharedPtr<FNvBase>> GBases;

TSharedPtr<FNvBase> GetBase(UNvGameReader& R, int64 Id)
{
    {
        FScopeLock L(&GBaseLock);
        if (TSharedPtr<FNvBase>* F = GBases.Find(Id)) return *F;
    }
    TSharedPtr<FNvBase> B = MakeShared<FNvBase>();
    FNvRecord Rec; FString E;
    if (R.ReadRecord(Id, Rec, E))
    {
        B->Sig = Rec.Signature; B->Edid = Rec.EditorId;
        const FString& S = B->Sig;
        auto Take = [&](const FObject& O, int32 Slot) { const FModel* Mo = &O.Models[Slot]; if (Mo->Path.IsEmpty()) Mo = &O.Models[0]; B->Model = Mo->Path; for (const FAltTex& A : Mo->Alt) B->Swaps.Add({A.Name, A.Index, A.Texture}); B->bOk = true; };
        if (S == TEXT("STAT") || S == TEXT("SCOL") || S == TEXT("ACTI") || S == TEXT("TACT") || S == TEXT("DOOR") || S == TEXT("CONT") || S == TEXT("FURN") ||
            S == TEXT("LIGH") || S == TEXT("TREE") || S == TEXT("MSTT") || S == TEXT("GRAS") || S == TEXT("ADDN") || S == TEXT("PWAT") || S == TEXT("IDLM"))
        {
            FWorldObject O;
            if (NvReadWorldObject(R, Rec, O, E))
            {
                Take(O, 0);
                if (O.Light) { const FWorldObject::FLight& L = *O.Light; B->Light.bValid = true; B->Light.Radius = float(L.Radius); B->Light.Color = L.Color; B->Light.Flags = L.Flags; B->Light.Falloff = L.FalloffExponent; B->Light.Fov = L.Fov > 0 ? L.Fov : 90.f; B->Light.Fade = O.FadeValue ? *O.FadeValue : 1.f; }   // src: TESObjectLIGH::ResetFormData 0x0050c990 (fade 1, FOV 90), CreateLight 0x0050d810 (SetDimmer(fFadeAmount))
                if (O.DoorFlags) B->DoorFlags = *O.DoorFlags;
            }
            B->bTree = S == TEXT("TREE");
            B->bDrawable = !(S == TEXT("GRAS") || S == TEXT("ADDN") || S == TEXT("PWAT") || S == TEXT("IDLM"));
        }
        else if (S == TEXT("WEAP")) { FWeapon O; if (NvReadWeapon(R, Rec, O, E)) Take(O, 0); B->bDrawable = true; }
        else if (S == TEXT("AMMO")) { FAmmo O; if (NvReadAmmo(R, Rec, O, E)) Take(O, 0); B->bDrawable = true; }
        else if (S == TEXT("ARMO")) { FArmor O; if (NvReadArmor(R, Rec, O, E)) Take(O, 1); B->bDrawable = true; }     // slot 1: male world model
        else if (S == TEXT("MISC") || S == TEXT("KEYM") || S == TEXT("ALCH") || S == TEXT("BOOK") || S == TEXT("NOTE") || S == TEXT("IMOD") || S == TEXT("INGR") ||
                 S == TEXT("CHIP") || S == TEXT("CMNY") || S == TEXT("CCRD") || S == TEXT("CDCK"))
        { FItemForm O; if (NvReadItemForm(R, Rec, O, E)) Take(O, 0); B->bDrawable = true; }
        if(NvIsMarkerBase(Rec,B->Model)) B->bDrawable=false;
        B->bActivatable = B->bDrawable && !(S == TEXT("STAT") || S == TEXT("SCOL") || S == TEXT("MSTT") || S == TEXT("TREE") || S == TEXT("LIGH"));
    }
    FScopeLock L(&GBaseLock);
    GBases.Add(Id, B);
    return B;
}

// LTEX -> diffuse / normal path (TXST TX00 / TX01, else the LTEX icon)
struct FLandTex { FString Diffuse, Normal; };
FCriticalSection GLtexLock; TMap<int64, FLandTex> GLtex;
FLandTex GetLandTex(UNvGameReader& R, int64 Ltex)
{
    {
        FScopeLock L(&GLtexLock);
        if (const FLandTex* F = GLtex.Find(Ltex)) return *F;
    }
    FLandTex T; FNvRecord Rec; FString E;
    if (Ltex && R.ReadRecord(Ltex, Rec, E))
    {
        FLandTexture LT;
        if (NvReadLandTexture(R, Rec, LT, E))
        {
            FNvRecord SetRec; FTextureSet TS;
            if (LT.TextureSet && R.ReadRecord(LT.TextureSet, SetRec, E) && NvReadTextureSet(R, SetRec, TS, E)) { T.Diffuse = TS.Tex[0]; T.Normal = TS.Tex[1]; }
            if (T.Diffuse.IsEmpty()) T.Diffuse = LT.Icon;
        }
    }
    if (!T.Diffuse.IsEmpty()) T.Diffuse = NvTexturePath(T.Diffuse);
    if (!T.Normal.IsEmpty()) T.Normal = NvTexturePath(T.Normal);
    FScopeLock L(&GLtexLock);
    GLtex.Add(Ltex, T);
    return T;
}
}

// the game's default land texture: ini [Landscape] SDefaultLandDiffuseTexture / SDefaultLandNormalTexture under "Landscape\" (TESObjectLAND_InitializeStatics 0x00533420: "Landscape\%s")
FString NvDefaultGround(UNvGameReader& R) { return NvTexturePath(TEXT("landscape\\") + NvIniString(R, TEXT("Landscape"), TEXT("SDefaultLandDiffuseTexture"), TEXT("DirtWasteland01.dds"))); }   // fallback = the value in Fallout_default.ini
FString NvDefaultGroundNormal(UNvGameReader& R) { return NvTexturePath(TEXT("landscape\\") + NvIniString(R, TEXT("Landscape"), TEXT("SDefaultLandNormalTexture"), TEXT("DirtWasteland01_N.dds"))); }

// ---------------------------------------------------------------- world index (cell grid, land, persistent refs)
static FCriticalSection GIndexLock;
static TMap<int64, TSharedPtr<FNvWorldIndex>> GIndexes;

static bool ReadRefPos(const FNvRecord& Rec, FVector& Pos)
{
    for (const FNvField& F : Rec.Fields)
        if (F.Signature == TEXT("DATA") && F.Bytes.Num() >= 12) { Pos = FVector(NvRead::F32(F.Bytes.GetData()), NvRead::F32(F.Bytes.GetData() + 4), NvRead::F32(F.Bytes.GetData() + 8)); return true; }
    return false;
}

// @fnv 0x004572e0 (grid cell of a position: truncate, one lower on an exact negative border, >> 12)
FIntPoint NvGridOf(double X, double Y)
{
    int32 IX = int32(X), IY = int32(Y);
    if (IX % 4096 == 0 && X < IX) --IX;
    if (IY % 4096 == 0 && Y < IY) --IY;
    return FIntPoint(IX >> 12, IY >> 12);
}

TSharedPtr<FNvWorldIndex> NvGetWorldIndex(UNvGameReader& R, int64 WorldId)
{
    FScopeLock Lock(&GIndexLock);
    const int64 Key = WorldId ^ (int64(R.Generation) << 40);
    if (TSharedPtr<FNvWorldIndex>* F = GIndexes.Find(Key)) return *F;
    const double T0 = FPlatformTime::Seconds();
    TSharedPtr<FNvWorldIndex> X = MakeShared<FNvWorldIndex>(); X->WorldId = WorldId;
    FNvRecord WR; FString E;
    if (R.ReadRecord(WorldId, WR, E)) { FWorldspace W; if (NvReadWorldspace(R, WR, W, E)) { X->EditorId = W.EditorId; X->Climate = W.Climate; X->DefaultWaterHeight = W.DefaultWaterHeight; X->Water = W.Water; } }
    const TArray<int64> CellIds = R.ListWorldCells(WorldId);
    struct FInfo { bool bOk = false, bGrid = false, bInterior = false, bPersistent = false; FIntPoint Grid = FIntPoint::ZeroValue; };
    TArray<FInfo> Info; Info.SetNum(CellIds.Num());
    ParallelFor(CellIds.Num(), [&](int32 I)
    {
        FNvRecord Rec; FString Er; FCell C;
        if (R.ReadRecord(CellIds[I], Rec, Er) && NvReadCell(R, Rec, C, Er)) { Info[I].bOk = true; Info[I].bPersistent = (Rec.Flags & 0x400) != 0; Info[I].bGrid = C.HasGrid; Info[I].bInterior = C.IsInterior(); Info[I].Grid = FIntPoint(C.GridX, C.GridY); }
    });
    TArray<int64> PersistentCells;
    for (int32 I = 0; I < CellIds.Num(); ++I)
    {
        if (!Info[I].bOk) { ++X->NoGrid; continue; }
        if (Info[I].bInterior) continue;
        if (Info[I].bGrid && !Info[I].bPersistent) X->Cells.Add(Info[I].Grid, CellIds[I]); else PersistentCells.Add(CellIds[I]);   // the persistent cell (record flag 0x400) holds refs that stand anywhere
    }
    // LAND: the record knows its cell only through the group it sits in (FNvRecord::CellId)
    const TArray<int64> LandIds = R.ListRecords(TEXT("LAND"));
    TArray<int64> LandCell; LandCell.Init(0, LandIds.Num());
    ParallelFor(LandIds.Num(), [&](int32 I)
    {
        FNvRecord Rec; FString Er;
        if (R.ReadRecord(LandIds[I], Rec, Er)) LandCell[I] = Rec.CellId;
    });
    for (int32 I = 0; I < LandIds.Num(); ++I) if (LandCell[I]) X->Land.Add(LandCell[I], LandIds[I]);
    // persistent-cell refs stand in whatever grid cell their position is in; they load with that cell (the game keeps them by position)
    for (const int64 PC : PersistentCells)
    {
        const TArray<int64> Refs = R.ListCellReferences(PC); X->PersistentListed += Refs.Num();
        TArray<FIntPoint> At; At.Init(FIntPoint(MAX_int32, 0), Refs.Num());
        ParallelFor(Refs.Num(), [&](int32 I)
        {
            FNvRecord Rec; FString Er; FVector P;
            if (R.ReadRecord(Refs[I], Rec, Er) && ReadRefPos(Rec, P)) At[I] = NvGridOf(P.X, P.Y);
        });
        for (int32 I = 0; I < Refs.Num(); ++I) if (At[I].X != MAX_int32) { X->Persistent.FindOrAdd(At[I]).Add(Refs[I]); ++X->PersistentRefs; }
    }
    X->PersistentCells = PersistentCells.Num(); X->CellCount = X->Cells.Num(); X->LandCount = X->Land.Num(); X->Seconds = FPlatformTime::Seconds() - T0;
    GIndexes.Add(Key, X);
    return X;
}

// ---------------------------------------------------------------- one cell
static void MakeLand(UNvGameReader& R, int64 LandId, FNvCellData& Out)
{
    FNvRecord Rec; FString E; FLand L;
    if (!R.ReadRecord(LandId, Rec, E) || !NvReadLand(R, Rec, L, E) || L.Heights.Num() < 33 * 33) return;
    LandHeightGrid(L, Out.Height);
    Out.LandMin = FLT_MAX; Out.LandMax = -FLT_MAX;
    for (float H : Out.Height) { Out.LandMin = FMath::Min(Out.LandMin, H); Out.LandMax = FMath::Max(Out.LandMax, H); }
    // texture layers per quadrant: the base (BTXT, else the default land texture), then the alpha layers by their layer number (ATXT "Layer" = table slot 0..5:
    // tesland_od_variant.cpp tables hold 6 layers per quadrant, InitLandscape 0x00539960 fills texture slots 0..6 of the PP lighting property)
    const FString DefaultTex = NvDefaultGround(R), DefaultNormal = NvDefaultGroundNormal(R);
    for (int32 q = 0; q < 4; ++q)
    {
        FNvLandQuad& Q = Out.Quad[q];
        FString BaseTex = DefaultTex, BaseNormal = DefaultNormal;
        for (const FLandLayer& Ly : L.Layers) if (Ly.IsBase && Ly.Quadrant == q) { const FLandTex T = GetLandTex(R, Ly.Texture); if (!T.Diffuse.IsEmpty()) { BaseTex = T.Diffuse; BaseNormal = T.Normal; } }
        Q.Tex.Add(BaseTex); Q.Normal.Add(BaseNormal); Q.Weight.AddDefaulted();
        TArray<const FLandLayer*> Slot; Slot.Init(nullptr, NvLandLayers);
        for (const FLandLayer& Ly : L.Layers)
        {
            if (Ly.IsBase || Ly.Quadrant != q) continue;
            ++Out.LandLayers;
            if (Ly.Layer >= NvLandLayers) { ++Out.LandLayersDropped; continue; }     // the game's tables have no slot for it
            Slot[Ly.Layer] = &Ly;
        }
        for (int32 k = 0; k < NvLandLayers; ++k)
        {
            TArray<float>& W = Q.Weight.AddDefaulted_GetRef(); W.SetNumZeroed(17 * 17);
            if (!Slot[k]) { Q.Tex.Add(FString()); Q.Normal.Add(FString()); continue; }   // empty slot: weight 0
            const FLandTex T = GetLandTex(R, Slot[k]->Texture);
            Q.Tex.Add(T.Diffuse.IsEmpty() ? DefaultTex : T.Diffuse); Q.Normal.Add(T.Diffuse.IsEmpty() ? DefaultNormal : T.Normal);
            for (const FLandLayer::FAlpha& A : Slot[k]->Alpha) if (A.Position < 17 * 17) W[A.Position] = FMath::Clamp(A.Opacity, 0.f, 1.f);
        }
        Out.LandLayers += 1;   // the base
    }
    Out.bLand = true;

    // UV per vertex step = 1 / fTiling, fTiling = 4 / fLandTextureTilingMult (TESObjectLAND_InitializeStatics 0x00533420: u = column / fTiling, v = row / fTiling)
    float Mult = NvIniFloat(R, TEXT("Landscape"), TEXT("fLandTextureTilingMult"), 2.f);    // src: ini [Landscape] fLandTextureTilingMult (engine default 2.0)
    if (Mult == 0.f) Mult = 4.f / 16.f;                                                     // src: same function: a 0 setting warns and uses fTiling = 16
    const float UvStep = Mult / 4.f;

    // mesh: 4 quadrants of 17x17 points; vertex colour = layer weights 1..4, UV0 = tiled coordinates, UV1 = weights 5, 6, UV2 = tint R, G, UV3 = tint B
    FMeshDescription* MD = new FMeshDescription();
    FStaticMeshAttributes Attr(*MD); Attr.Register();
    Attr.GetVertexInstanceUVs().SetNumChannels(4);
    auto VPos = Attr.GetVertexPositions(); auto VNrm = Attr.GetVertexInstanceNormals(); auto VUV = Attr.GetVertexInstanceUVs(); auto VCol = Attr.GetVertexInstanceColors();
    auto VTan = Attr.GetVertexInstanceTangents(); auto VSign = Attr.GetVertexInstanceBinormalSigns(); auto Slot = Attr.GetPolygonGroupMaterialSlotNames();
    const FVector Origin(Out.Grid.X * double(NvCellUnits), Out.Grid.Y * double(NvCellUnits), 0);
    auto H = [&](int32 X, int32 Y) { return Out.Height[FMath::Clamp(Y, 0, 32) * 33 + FMath::Clamp(X, 0, 32)]; };
    for (int32 q = 0; q < 4; ++q)
    {
        const FPolygonGroupID G = MD->CreatePolygonGroup(); Slot[G] = FName(*FString::Printf(TEXT("Q%d"), q));
        TArray<FVertexInstanceID> Inst;
        for (int32 j = 0; j < 17; ++j)
            for (int32 i = 0; i < 17; ++i)
            {
                const int32 X = (q % 2) * 16 + i, Y = (q / 2) * 16 + j;
                const FVertexID V = MD->CreateVertex();
                VPos[V] = FVector3f(NvPosToUE(Origin + FVector(X * 128.0, Y * 128.0, H(X, Y))));   // src: TESObjectLAND_GetVertexLocation 0x0053b450: (index % 17) << 7 units, 17x17 points per quadrant
                const FVertexInstanceID I = MD->CreateVertexInstance(V);
                const FVector3f N = FVector3f(H(X - 1, Y) - H(X + 1, Y), H(X, Y - 1) - H(X, Y + 1), 2 * 128.f).GetSafeNormal();
                VNrm[I] = FVector3f(N.X, -N.Y, N.Z);
                VTan[I] = (FVector3f::ForwardVector - VNrm[I] * VNrm[I].X).GetSafeNormal();
                VSign[I] = -BinormalSign;
                float W[NvLandLayers] = {};
                const FNvLandQuad& Q = Out.Quad[q];
                for (int32 k = 0; k < NvLandLayers; ++k) W[k] = Q.Weight[k + 1][j * 17 + i];
                FColor Tint = FColor::White;
                if (L.Colors.Num() >= 33 * 33 * 3) { const int32 P = (Y * 33 + X) * 3; Tint = FColor(L.Colors[P], L.Colors[P + 1], L.Colors[P + 2], 255); }
                VCol[I] = FVector4f(W[0], W[1], W[2], W[3]);
                VUV.Set(I, 0, FVector2f(X, -Y) * UvStep);
                VUV.Set(I, 1, FVector2f(W[4], W[5]));
                VUV.Set(I, 2, FVector2f(Tint.R / 255.f, Tint.G / 255.f));
                VUV.Set(I, 3, FVector2f(Tint.B / 255.f, 0.f));
                Inst.Add(I);
            }
        for (int32 j = 0; j < 16; ++j)
            for (int32 i = 0; i < 16; ++i)
            {
                const FVertexInstanceID A = Inst[j * 17 + i], B = Inst[j * 17 + i + 1], C = Inst[(j + 1) * 17 + i + 1], D = Inst[(j + 1) * 17 + i];
                MD->CreateTriangle(G, {A, B, C});
                MD->CreateTriangle(G, {A, C, D});
            }
    }
    Out.LandMesh = MakeShareable(MD);
}

bool NvBuildCellData(UNvGameReader& R, int64 CellId, FNvCellData& Out)
{
    const double T0 = FPlatformTime::Seconds();
    FNvRecord Rec; FString E; FCell Cell;
    if (!R.ReadRecord(CellId, Rec, E) || !NvReadCell(R, Rec, Cell, E)) { Out.Error = E.IsEmpty() ? TEXT("cell record unreadable") : E; return false; }
    Out.CellId = CellId; Out.WorldId = Rec.WorldId; Out.EditorId = Cell.EditorId; Out.Name = Cell.Name;
    Out.bInterior = Cell.IsInterior(); Out.bHasGrid = Cell.HasGrid; Out.Grid = FIntPoint(Cell.GridX, Cell.GridY);
    if (Cell.Lighting)
    {
        Out.bLighting = true; Out.Lighting = *Cell.Lighting;
        // LGTM template: every part the cell's LNAM flag marks as inherited comes from the template's DATA (TESObjectCELL accessors 0x00544890..0x00544bd0: 1 ambient, 2 directional colour,
        // 4 fog colour, 8 fog near, 0x10 fog far, 0x20 rotation XY + Z, 0x40 fade, 0x80 clip distance, 0x100 fog power); same 40-byte layout as XCLL
        FNvRecord TR; FString TE;
        if (Cell.LightTemplate && Cell.LightInherit && R.ReadRecord(Cell.LightTemplate, TR, TE))
            for (const FNvField& F : TR.Fields)
                if (F.Signature == TEXT("DATA") && F.Bytes.Num() >= 40)
                {
                    const uint8* D = F.Bytes.GetData(); const uint32 Fl = Cell.LightInherit; FCellLighting& O = Out.Lighting;
                    auto Col = [&](int32 At) { return FColor(D[At], D[At + 1], D[At + 2], 255); };
                    auto Flt = [&](int32 At) { float V; FMemory::Memcpy(&V, D + At, 4); return V; };
                    auto Int = [&](int32 At) { int32 V; FMemory::Memcpy(&V, D + At, 4); return V; };
                    if (Fl & 0x1) O.Ambient = Col(0);
                    if (Fl & 0x2) O.Directional = Col(4);
                    if (Fl & 0x4) O.Fog = Col(8);
                    if (Fl & 0x8) O.FogNear = Flt(12);
                    if (Fl & 0x10) O.FogFar = Flt(16);
                    if (Fl & 0x20) { O.DirectionalRotXY = Int(20); O.DirectionalRotZ = Int(24); }
                    if (Fl & 0x40) O.DirectionalFade = Flt(28);
                    if (Fl & 0x80) O.FogClip = Flt(32);
                    if (Fl & 0x100) O.FogPower = Flt(36);
                    break;
                }
    }

    TSharedPtr<FNvWorldIndex> Index;
    if (!Out.bInterior) Index = NvGetWorldIndex(R, Out.WorldId);

    // water: TESObjectCELL::GetWaterHeight 0x005471e0 = XCLW (3.4028235e38 = none), else the worldspace's default water height; only when the cell's "has water" flag (2) is set.
    // An exterior cell with land keeps its water only where the ground dips under it (ExteriorCellLoader 0x00528620: SetFlag2(minLandHeight < waterHeight)), checked below.
    {
        float Height = 0; bool bHas = (Cell.Flags & 2) != 0;
        if (Cell.WaterHeight && *Cell.WaterHeight < 3.0e38f) Height = *Cell.WaterHeight;
        else if (!Out.bInterior && Index.IsValid()) Height = Index->DefaultWaterHeight;
        else bHas = false;
        if (bHas)
        {
            int64 WaterId = Cell.Water ? Cell.Water : (Index.IsValid() ? Index->Water : 0);
            if (!WaterId) WaterId = 0x18;                                    // src: TESObjectCELL 0x00547770 / TESWorldSpace::GetWaterType 0x00586070: cell water, else worldspace water, else the default water form 0x18 ("DefaultWater", tesdatahandler.cpp)
            FNvRecord WR; FWater W;
            if (WaterId && R.ReadRecord(WaterId, WR, E) && NvReadWater(R, WR, W, E) && W.HasVisual)
            {
                Out.bWater = true; Out.WaterHeight = Height;
                Out.WaterShallow = W.Shallow; Out.WaterDeep = W.Deep; Out.WaterOpacity = W.Opacity / 255.f;   // doc: xEdit WATR "Opacity" u8; use in the shader unproven (U_WaterLook)
            }
        }
    }

    // land
    if (!Out.bInterior && Index.IsValid())
        if (const int64* LandId = Index->Land.Find(CellId)) MakeLand(R, *LandId, Out);

    if (Out.bWater && Out.bLand && !(Out.LandMin < Out.WaterHeight)) Out.bWater = false;   // src: ExteriorCellLoader 0x00528620 SetFlag2(min land height < water height)

    // references
    TArray<int64> Ids = R.ListCellReferences(CellId);
    if (!Out.bInterior && Index.IsValid()) if (const TArray<int64>* P = Index->Persistent.Find(Out.Grid)) Ids.Append(*P);
    struct FSlot { bool bOk = false; FString Sig; FRef Ref; };
    TArray<FSlot> Slots; Slots.SetNum(Ids.Num());
    ParallelFor(Ids.Num(), [&](int32 I)
    {
        FNvRecord RR; FString Er;
        if (!R.ReadRecord(Ids[I], RR, Er)) return;
        Slots[I].Sig = RR.Signature;
        if (RR.Signature == TEXT("REFR")) Slots[I].bOk = NvReadRef(R, RR, Slots[I].Ref, Er);
        else Slots[I].bOk = true;
    });
    FBox2D Ext(EForceInit::ForceInit);
    for (int32 I = 0; I < Ids.Num(); ++I)
    {
        FSlot& S = Slots[I];
        ++Out.RefCount;
        if (!S.bOk) { ++Out.Skipped.FindOrAdd(TEXT("ref record unreadable")); continue; }
        if (S.Sig == TEXT("ACHR") || S.Sig == TEXT("ACRE")) { Out.ActorRefs.Add(Ids[I]); ++Out.Skipped.FindOrAdd(TEXT("ACHR/ACRE (actor code)")); continue; }
        if (S.Sig != TEXT("REFR")) { ++Out.Skipped.FindOrAdd(TEXT("placed projectile/flame (") + S.Sig + TEXT(")")); continue; }
        const FRef& Ref = S.Ref;
        TSharedPtr<FNvBase> B = GetBase(R, Ref.Base);
        ++Out.RefsByBase.FindOrAdd(B->Sig.IsEmpty() ? TEXT("(missing base)") : B->Sig);
        if (Ref.IsMapMarker) { ++Out.Skipped.FindOrAdd(TEXT("map marker")); continue; }                  // record data: XMRK (map marker extra data), not a model
        if (Ref.HasPrimitive) { if (B->Sig == TEXT("ACTI")) Out.TriggerRefs.Add(Ids[I]); ++Out.Skipped.FindOrAdd(TEXT("primitive volume (trigger box)")); continue; }   // record data: XPRM; src: bgsprimitive.cpp BGSPrimitiveBox::Build 0x004a63f0 (debug node only), U_Primitives
        if (B->bTree) { ++Out.TreesSkipped; ++Out.Skipped.FindOrAdd(TEXT("TREE (SpeedTree .spt, not readable)")); continue; }
        if (B->Sig.IsEmpty()) { ++Out.Skipped.FindOrAdd(TEXT("base record missing")); continue; }
        if (!B->bDrawable) { ++Out.Skipped.FindOrAdd(TEXT("base ") + B->Sig + TEXT(" not drawn")); continue; }
        FNvPlaced P; P.Ref = Ids[I]; P.Base = Ref.Base; P.BaseSig = B->Sig; P.bDisabled = Ref.InitiallyDisabled; P.DoorFlags = B->DoorFlags; P.bDoor = B->Sig == TEXT("DOOR"); P.bEnableParent = Ref.HasEnableParent; P.bActivatable = B->bActivatable;
        P.Xf = NvToUE(Ref.Position, Ref.RotationRadians, Ref.Scale <= 0 ? 1.f : Ref.Scale);
        const FString Model = NvModelPath(B->Model);
        if (!B->Model.IsEmpty() && Model.EndsWith(TEXT(".spt"))) { ++Out.TreesSkipped; ++Out.Skipped.FindOrAdd(TEXT("SpeedTree model")); continue; }
        if (B->Light.bValid && !((B->Light.Flags & 0x20) && !Ref.Persistent))      // src: TESObjectLIGH::CreateLight 0x0050d810: an "Off By Default" (0x20) light is not made unless its reference is persistent
        {
            P.Light = B->Light; if (Ref.Radius && *Ref.Radius > 0) P.Light.Radius = *Ref.Radius;   // src: CreateLight: TESObjectREFR_GetRadius (XRDS) over the record radius
            if (P.Light.Radius > 0) ++Out.Lights; else P.Light.bValid = false;
        }
        // editor markers: the model's own BSXFlags bit 0x20 marks the "EditorMarker" parts, which NifFile removes (game: globalfunc.cpp RemoveInvalidChildNodes 0x004b5d10, BSXFlags_IsEditorMarker 0x004b5fa0); no file-name rule
        if (!B->Model.IsEmpty()) { P.Mesh = NvGetModel(R, Model, true, B->Swaps.Num() ? &B->Swaps : nullptr); P.Model = P.Mesh->Path; }   // Path = the file, plus "#swap<hash>" for a base with alternate textures (its own drawn mesh)
        if (!P.Mesh.IsValid() && !P.Light.bValid) { ++Out.Skipped.FindOrAdd(TEXT("no model")); continue; }
        if (P.bDisabled) ++Out.InitiallyDisabled;
        if (Out.bInterior) Ext += FVector2D(Ref.Position.X, Ref.Position.Y);
        Out.Placed.Add(MoveTemp(P));
    }
    Out.Extent = Ext;
    for (const FNvPlaced& P : Out.Placed) if (P.Mesh.IsValid() ? P.Mesh->bOk : P.Light.bValid) ++Out.Drawn;
    Out.Seconds = FPlatformTime::Seconds() - T0;
    return true;
}

// ---------------------------------------------------------------- textures
UTexture2D* NvLoadTexture(UNvGameReader& Reader, const FString& RelativePath, bool bRaw)
{
    static TMap<FString, UTexture2D*> Cache;     // game thread only; rooted, freed by the engine at exit
    const FString Key = NvTexturePath(RelativePath);
    if (Key.IsEmpty()) return nullptr;
    const FString CacheKey = bRaw ? TEXT("raw|") + Key : Key;
    if (UTexture2D** T = Cache.Find(CacheKey)) return *T;
    Cache.Add(CacheKey, nullptr);                 // failed reads stay null, so they are not tried again
    TArray<uint8> Bytes; FString Err;
    if (!Reader.ReadAsset(Key, Bytes, Err)) return nullptr;
    TUniquePtr<UE::DDS::FDDSFile> D(UE::DDS::FDDSFile::CreateFromDDSInMemory(Bytes.GetData(), Bytes.Num()));
    if (!D || !D->IsValidTexture2D()) return nullptr;
    using UE::DDS::EDXGIFormat;
    EPixelFormat PF = PF_Unknown;
    switch (D->DXGIFormat)
    {
    case EDXGIFormat::BC1_UNORM: case EDXGIFormat::BC1_UNORM_SRGB: PF = PF_DXT1; break;
    case EDXGIFormat::BC2_UNORM: case EDXGIFormat::BC2_UNORM_SRGB: PF = PF_DXT3; break;
    case EDXGIFormat::BC3_UNORM: case EDXGIFormat::BC3_UNORM_SRGB: PF = PF_DXT5; break;
    case EDXGIFormat::BC4_UNORM: PF = PF_BC4; break;
    case EDXGIFormat::BC5_UNORM: PF = PF_BC5; break;
    case EDXGIFormat::BC7_UNORM: case EDXGIFormat::BC7_UNORM_SRGB: PF = PF_BC7; break;
    case EDXGIFormat::B8G8R8A8_UNORM: case EDXGIFormat::B8G8R8A8_UNORM_SRGB: case EDXGIFormat::B8G8R8X8_UNORM: case EDXGIFormat::B8G8R8X8_UNORM_SRGB: PF = PF_B8G8R8A8; break;
    case EDXGIFormat::R8G8B8A8_UNORM: case EDXGIFormat::R8G8B8A8_UNORM_SRGB: PF = PF_R8G8B8A8; break;
    default: break;
    }
    if (PF == PF_Unknown) return nullptr;
    const bool bNormal = !bRaw && (Key.EndsWith(TEXT("_n.dds")) || Key.EndsWith(TEXT("_normal.dds")));
    UTexture2D* T = NewObject<UTexture2D>(GetTransientPackage(), NAME_None, RF_Transient);
    FTexturePlatformData* PD = new FTexturePlatformData();
    PD->SizeX = D->Width; PD->SizeY = D->Height; PD->PixelFormat = PF; PD->SetNumSlices(1);
    for (const UE::DDS::FDDSMip& Src : D->Mips)
    {
        FTexture2DMipMap* Mip = new FTexture2DMipMap(Src.Width, Src.Height, 1);
        Mip->BulkData.Lock(LOCK_READ_WRITE);
        FMemory::Memcpy(Mip->BulkData.Realloc(Src.DataSize), Src.Data, Src.DataSize);
        Mip->BulkData.Unlock();
        PD->Mips.Add(Mip);
    }
    T->SetPlatformData(PD);
    T->SRGB = !bNormal && !bRaw;
    T->CompressionSettings = bNormal ? TC_Normalmap : TC_Default;
    T->NeverStream = true;
    T->AddToRoot();
    T->UpdateResource();
    Cache[CacheKey] = T;
    return T;
}

// ---------------------------------------------------------------- materials (made in code; editor builds)
#if WITH_EDITOR
namespace
{
template <typename T> T* Add(UMaterial* M, int32 X, int32 Y)
{
    T* E = NewObject<T>(M);
    E->Material = M; E->MaterialExpressionEditorX = X; E->MaterialExpressionEditorY = Y;
    M->GetExpressionCollection().AddExpression(E);
    return E;
}
UMaterialExpression* Mul(UMaterial* M, UMaterialExpression* A, int32 OA, UMaterialExpression* B, int32 OB, int32 Y)
{
    auto* E = Add<UMaterialExpressionMultiply>(M, -200, Y); E->A.Connect(OA, A); E->B.Connect(OB, B); return E;
}
UMaterialExpressionScalarParameter* Scalar(UMaterial* M, const TCHAR* Name, float V, int32 Y)
{
    auto* E = Add<UMaterialExpressionScalarParameter>(M, -600, Y); E->ParameterName = Name; E->DefaultValue = V; return E;
}
UMaterialExpressionVectorParameter* Vec(UMaterial* M, const TCHAR* Name, FLinearColor V, int32 Y)
{
    auto* E = Add<UMaterialExpressionVectorParameter>(M, -600, Y); E->ParameterName = Name; E->DefaultValue = V; return E;
}
UMaterialExpressionTextureSampleParameter2D* TexParam(UMaterial* M, const TCHAR* Name, const TCHAR* Default, EMaterialSamplerType Type, UMaterialExpression* UV, int32 Y)
{
    auto* E = Add<UMaterialExpressionTextureSampleParameter2D>(M, -900, Y);
    E->ParameterName = Name; E->Texture = LoadObject<UTexture>(nullptr, Default); E->SamplerType = Type; E->Coordinates.Connect(0, UV);
    return E;
}
UMaterialExpression* Mask(UMaterial* M, UMaterialExpression* In, int32 Out, bool bR, bool bG, int32 Y)
{
    auto* C = Add<UMaterialExpressionComponentMask>(M, -500, Y); C->Input.Connect(Out, In); C->R = bR; C->G = bG; return C;
}
UMaterialExpression* Join(UMaterial* M, UMaterialExpression* A, UMaterialExpression* B, int32 Y)
{
    auto* E = Add<UMaterialExpressionAppendVector>(M, -400, Y); E->A.Connect(0, A); E->B.Connect(0, B); return E;
}

UMaterial* MakeParent(ENvLook Look, bool bTwoSided)
{
    UMaterial* M = NewObject<UMaterial>(GetTransientPackage(), NAME_None, RF_Transient);
    M->AddToRoot();
    UMaterialEditorOnlyData* Ed = M->GetEditorOnlyData();
    M->TwoSided = bTwoSided; M->SetUsageByFlag(MATUSAGE_InstancedStaticMeshes, true);
    // UE Material.cpp SetMaterialUsage refuses automatic usage changes in -game. Set before PostEditChange compiles these shared actor/world parents.
    if (Look == ENvLook::Opaque || Look == ENvLook::Masked || Look == ENvLook::Blend || Look == ENvLook::Additive) { M->SetUsageByFlag(MATUSAGE_SkeletalMesh, true); M->SetUsageByFlag(MATUSAGE_MorphTargets, true); }   // UE plumbing: head parts carry speech morph targets; without the flag UE draws its default material while a morph is active (play.log 2026-11-13: hair / eyes flickered)
    static const TCHAR* White = TEXT("/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture");
    auto* UV0 = Add<UMaterialExpressionTextureCoordinate>(M, -1500, 0);
    switch (Look)
    {
    case ENvLook::Opaque: case ENvLook::Masked: case ENvLook::Blend: case ENvLook::Water: case ENvLook::LodLand: case ENvLook::Additive:
    {
        UMaterialExpression* Rgb; UMaterialExpression* Alpha = nullptr; int32 RgbOut = 0;
        if (Look == ENvLook::LodLand)
        {   // port: SLS2002.vso (shaderpackage010, lighting\2x\v\landlod.v.hlsl LODLANDCLIP) part: the height drop only (GEOMORPH lerp left out: U_LodMorph).
            //   inside = (|x - HighDetailRange.x| < .z) * (|y - HighDetailRange.y| < .w); z -= inside * LODLandParams.y. LodBox = HighDetailRange in UE cm (y mirrored), LodDrop = fLODLandDropAmount in cm (NvWorldLod.cpp sets both).
            auto* WP = Add<UMaterialExpressionWorldPosition>(M, -900, 4000);
            auto* Drop = Add<UMaterialExpressionCustom>(M, -300, 4000);
            Drop->OutputType = CMOT_Float3; Drop->Description = TEXT("NvLodLandDrop"); Drop->Inputs.Reset();
            auto In = [&](const TCHAR* Name, UMaterialExpression* E, int32 Out) { FCustomInput& I = Drop->Inputs.AddDefaulted_GetRef(); I.InputName = Name; I.Input.Connect(Out, E); };
            In(TEXT("P"), WP, 0); In(TEXT("Box"), Vec(M, TEXT("LodBox"), FLinearColor(0, 0, 0, 0), 4100), 5); In(TEXT("Amount"), Scalar(M, TEXT("LodDrop"), 0.f, 4150), 0);   // Box: output 5 = RGBA
            // Float maths only: the old line -(d.x < Box.z ? 1 : 0) * ... drew the land UP by the drop (seen 2026-11-21: LodDrop +3000 cm raised it, -3000 lowered it);
            //   this float line lowers it (seen: Goodsprings clear at +328.6 cm).
            Drop->Code = TEXT("float2 d = abs(P.xy - Box.xy);\nfloat inside = (d.x < Box.z && d.y < Box.w) ? 1.0 : 0.0;\nreturn float3(0.0, 0.0, -inside * Amount);");
            Ed->WorldPositionOffset.Connect(0, Drop);
        }
        auto* Tint = Vec(M, TEXT("Tint"), FLinearColor::White, 400);
        if (Look == ENvLook::Water)
        {
            Rgb = Tint; Ed->Roughness.Connect(0, Scalar(M, TEXT("Rough"), 0.05f, 450));
            auto* Spec = Add<UMaterialExpressionConstant>(M, -200, 500); Spec->R = 0.6f; Ed->Specular.Connect(0, Spec);
            M->BlendMode = BLEND_Translucent; M->TranslucencyLightingMode = TLM_Surface;
            Ed->BaseColor.Connect(0, Rgb); Ed->Opacity.Connect(0, Scalar(M, TEXT("Opacity"), 0.6f, 550));
            break;
        }
        auto* Tex = TexParam(M, TEXT("Diffuse"), White, SAMPLERTYPE_Color, UV0, 0);
        auto* VC = Add<UMaterialExpressionVertexColor>(M, -900, 300);
        Rgb = Mul(M, Mul(M, Tex, 0, VC, 0, 0), 0, Tint, 0, 100);
        Alpha = Mul(M, Mul(M, Tex, 4, VC, 4, 200), 0, Tint, 4, 200);
        UMaterialExpression* GameFace = nullptr; UMaterialExpression* GameAmt = nullptr;   // the skin's game-light colour and its switch (below)
        UMaterialExpression* HairTwo = nullptr; UMaterialExpression* HairLayer = nullptr; UMaterialExpression* HairLayA = nullptr; UMaterialExpression* HairIs = nullptr;   // the hair nodes the game light needs (below)
        {   // port: hair pixel shaders SM3002.pso / SLS2009.pso (shaderpackage010, lighting\2x\p\ADTS.p.hlsl HAIR) part: colour = base x 2 x (0.5 + vertex green x (HairTint - 0.5)),
            //   alpha = base alpha; the vertex colour is no colour here, only its green is the tint amount. HairTint = the HCLR bytes / 255 (0x00655fa0, bsfacegenmanager.cpp:1265).
            //   Game maths is in game colour (no sRGB), so the factor goes to UE linear as f^NvGameGamma. The layer: lrp r4, layer.a, layer, base (SM3002 LayerMap s5;
            //   SLS2009 the same with GlowMap s4) = the hair file's texture slot 2 (HairBun_hl.dds, NV_HAIRDIAG); the lerp is done in UE linear (game: game colour).
            //   Left out: the aniso.dds specular pass (Lighting30Shader_SetHairMaps 0x00c0bb20). U_HairLayer.
            auto* HairTint = Vec(M, TEXT("HairTint"), FLinearColor(0.5f, 0.5f, 0.5f), 2000);
            auto* Less = Add<UMaterialExpressionSubtract>(M, -400, 2000); Less->A.Connect(0, HairTint); Less->ConstB = 0.5f;
            auto* Amt = Mul(M, Mask(M, VC, 0, false, true, 2050), 0, Less, 0, 2050);                         // mad r1.xyz, v0.y, r1, 0.5
            auto* Mid = Add<UMaterialExpressionAdd>(M, -200, 2100); Mid->A.Connect(0, Amt); Mid->ConstB = 0.5f;
            auto* Two = Add<UMaterialExpressionMultiply>(M, -200, 2150); Two->A.Connect(0, Mid); Two->ConstB = 2.f;   // add_pp r1.xyz, r1, r1
            auto* Lin = Add<UMaterialExpressionPower>(M, -100, 2150); Lin->Base.Connect(0, Two); Lin->ConstExponent = NvGameGamma;
            auto* IsHair = Scalar(M, TEXT("IsHair"), 0.f, 2200);
            auto* Layer = TexParam(M, TEXT("HairLayer"), White, SAMPLERTYPE_Color, UV0, 2400);
            auto* Layered = Add<UMaterialExpressionLinearInterpolate>(M, -300, 2400); Layered->A.Connect(0, Tex); Layered->B.Connect(0, Layer);
            auto* LayA = Mul(M, Layer, 4, Scalar(M, TEXT("HasLayer"), 0.f, 2450), 0, 2450); Layered->Alpha.Connect(0, LayA);   // HasLayer 0: no layer file, the base as it is
            HairTwo = Two; HairLayer = Layer; HairLayA = LayA; HairIs = IsHair;
            auto* HairRgb = Add<UMaterialExpressionLinearInterpolate>(M, -100, 2250); HairRgb->A.Connect(0, Rgb); HairRgb->B.Connect(0, Mul(M, Layered, 0, Lin, 0, 2250)); HairRgb->Alpha.Connect(0, IsHair);
            auto* HairA = Add<UMaterialExpressionLinearInterpolate>(M, -100, 2300); HairA->A.Connect(0, Alpha); HairA->B.Connect(4, Tex); HairA->Alpha.Connect(0, IsHair);
            Rgb = HairRgb; Alpha = HairA;
        }
        {   // port: skin pixel shader SKIN2000.pso (shaderpackage010:31174) part: r1 = base + 2 x (FaceGenMap0 - 0.5); r0 = r1 x 2 x FaceGenMap1 x 2; x vertex colour (Toggles.x). Then lighting (UE's).
            //   FaceGenMap0 = the base modulation (FNvEgt::BaseMod, set per head in MakeSkin, a linear byte picture); FaceGenMap1 = the default detail
            //   (0x00650ea0 init, bsfacegenmanager.cpp:1710: 32 x 32 of bytes 62, 65, 62, 64 "DefaultDetailModFaceGenTexture", which 0x004af8a0 hands out): no age detail file exists, so it is a constant here.
            //   The sum is game colour: the base goes back to game colour (^1/NvGameGamma), the result to UE linear (^NvGameGamma). Left out: the back-light term (t6, UE lights it).
            static const uint8 Mid[4] = { 128, 128, 128, 255 };   // src: bsfacegenmanager.cpp:1703 "DefaultBaseModFaceGenTexture" = bytes 128 (no change)
            auto* Grey = UTexture2D::CreateTransient(1, 1, PF_B8G8R8A8, NAME_None, MakeArrayView<const uint8>(Mid, 4));
            Grey->SRGB = false; Grey->AddToRoot(); Grey->UpdateResource();
            auto* Fg0 = TexParam(M, TEXT("FaceGen0"), White, SAMPLERTYPE_LinearColor, UV0, 2700); Fg0->Texture = Grey;
            auto* Game = Add<UMaterialExpressionPower>(M, -500, 2600); Game->Base.Connect(0, Tex); Game->ConstExponent = 1.f / NvGameGamma;
            auto* Fg2 = Add<UMaterialExpressionMultiply>(M, -500, 2700); Fg2->A.Connect(0, Fg0); Fg2->ConstB = 2.f;
            auto* FgC = Add<UMaterialExpressionSubtract>(M, -400, 2700); FgC->A.Connect(0, Fg2); FgC->ConstB = 1.f;                          // add r3, r3, -0.5 ; mad r1, r3, 2, r1
            auto* Sum = Add<UMaterialExpressionAdd>(M, -300, 2650); Sum->A.Connect(0, Game); Sum->B.Connect(0, FgC);
            auto* Pos = Add<UMaterialExpressionMax>(M, -250, 2650); Pos->A.Connect(0, Sum); Pos->ConstB = 0.f;                              // UE: no negative into the power
            auto* Det = Add<UMaterialExpressionConstant3Vector>(M, -300, 2750); Det->Constant = FLinearColor(4.f * 62 / 255.f, 4.f * 65 / 255.f, 4.f * 62 / 255.f);   // 2 x 2 x detail (add r0, r0, r0 ; mul ; add r0, r0, r0)
            auto* SkinLin = Add<UMaterialExpressionPower>(M, -150, 2700); SkinLin->Base.Connect(0, Mul(M, Pos, 0, Det, 0, 2700)); SkinLin->ConstExponent = NvGameGamma;
            auto* SkinRgb = Add<UMaterialExpressionLinearInterpolate>(M, -100, 2800); SkinRgb->A.Connect(0, Rgb); SkinRgb->B.Connect(0, Mul(M, Mul(M, SkinLin, 0, VC, 0, 2800), 0, Tint, 0, 2800));
            auto* IsSkin = Scalar(M, TEXT("IsSkin"), 0.f, 2850);
            SkinRgb->Alpha.Connect(0, IsSkin);
            Rgb = SkinRgb;
            // ---- the game's own light for a FaceGen skin in the Reflectron face scene (GameLight 1: set by FFaceScene, NvCharGen.cpp). Worked out from the decompile:
            //   GetRenderPasses_2x 0x00bdf790 with flags 0x82000403, render flags 0x3f, interior (BSShaderManager_SetInterior 0x00454440),
            //   3 point lamps and a black sun (ShadowSceneNode 0x00b5e0f0) draws: ambient 0x5c (SLS1000 = AmbientColor = 0), sun 302 (black: 0), lamps 0x142 (SKIN2019.vso + SKIN2009.pso, add),
            //   colour 336 (SLS1S007.vso + SLS1005.pso, DESTCOLOR x src), lamp shine 0x175 (SLS2049.vso + SLS2055.pso, add), fog 0x254 (FogParam (500000, 0, 1): no fog).
            //   Target: 8-bit (render target 49, GetRenderTargetDesc 0x00b6c2c0 format 0), so every layer ends at 1 (saturate).
            // port: 0x00bdf790 BSShaderPPLightingProperty_GetRenderPasses_2x part: the face's interior branch only (layers above); left out: every other branch (exterior, 1 light, single pass, shadows).
            // port: SKIN2009.pso (shaderpackage017) full; SKIN2019.vso part: light and eye directions per pixel in world space, not per vertex in tangent space; the attenuation map
            //   BSShader_AttenuationXYZ (0x00b55bb0: byte(255 x (c(x)^2 + c(y)^2)), c(i) = |i - 63.5| / 63.5) as its formula 1 - |d / r|^2, without the byte steps.
            // port: SLS1005.pso full; SLS2055.pso full; SLS2049.vso part: per pixel in world space. N = the normal map through UE's tangent frame (MakeSkin tangents).
            static const uint8 Flat[4] = { 255, 128, 128, 255 };   // B G R A: normal (0, 0, 1), shine mask 1 (default when a head has no normal map)
            auto* FlatT = UTexture2D::CreateTransient(1, 1, PF_B8G8R8A8, NAME_None, MakeArrayView<const uint8>(Flat, 4));
            FlatT->SRGB = false; FlatT->AddToRoot(); FlatT->UpdateResource();
            auto* Raw = TexParam(M, TEXT("SkinNormal"), White, SAMPLERTYPE_LinearColor, UV0, 3000); Raw->Texture = FlatT;   // the raw normal map: rgb = N, a = shine mask (SLS2055 r0.w)
            auto* WP = Add<UMaterialExpressionWorldPosition>(M, -900, 3100);
            auto* Code = Add<UMaterialExpressionCustom>(M, -300, 3100);
            Code->OutputType = CMOT_Float3; Code->Description = TEXT("NvGameFaceLight");
            Code->Inputs.Reset();
            auto In = [&](const TCHAR* Name, UMaterialExpression* E, int32 Out = 0) { FCustomInput& I = Code->Inputs.AddDefaulted_GetRef(); I.InputName = Name; I.Input.Connect(Out, E); };
            auto* Gloss = Scalar(M, TEXT("SkinGloss"), 10.f, 3200);
            auto* Amb = Vec(M, TEXT("Ambient"), FLinearColor(0, 0, 0, 1), 3250);   // AmbientColor (game colour): 0 in the Reflectron scene, the cell's ambient in the world (NvActors GameLightTick)
            In(TEXT("Base"), Game); In(TEXT("Fg0"), Fg0); In(TEXT("Det"), Det); In(TEXT("Raw"), Raw, 5); In(TEXT("Gloss"), Gloss); In(TEXT("Amb"), Amb);   // Raw: output 5 = RGBA (0 is RGB only)
            UMaterialExpression* LampD[3]; UMaterialExpression* LampC[3];
            for (int32 i = 0; i < 3; ++i)
            {
                auto* Lp = Vec(M, *FString::Printf(TEXT("Lamp%dPos"), i), FLinearColor(0, 0, 0, 1), 3300 + i * 100);      // UE world cm, w = radius cm
                auto* Xyz = Add<UMaterialExpressionComponentMask>(M, -700, 3300 + i * 100); Xyz->Input.Connect(0, Lp); Xyz->R = Xyz->G = Xyz->B = true;
                auto* Dv = Add<UMaterialExpressionSubtract>(M, -600, 3300 + i * 100); Dv->A.Connect(0, Xyz); Dv->B.Connect(0, WP);   // lamp - pixel (LightData - position)
                LampD[i] = Dv; LampC[i] = Vec(M, *FString::Printf(TEXT("Lamp%dCol"), i), FLinearColor(0, 0, 0, 1), 3350 + i * 100);
                In(*FString::Printf(TEXT("D%d"), i), Dv);
                In(*FString::Printf(TEXT("C%d"), i), LampC[i], 5);   // game colour rgb, a = radius cm (output 5 = RGBA)
            }
            Code->Code = TEXT(
                "float3 N = normalize(mul(normalize(Raw.rgb * 2 - 1), (float3x3)Parameters.TangentToWorld));\n"   // add r1.xyz, r1, -0.5 ; add_pp r1, r1, r1 ; nrm_pp
                "float3 V = Parameters.CameraVector;\n"                                                             // pixel -> eye (SKIN2019.vso oT7 = eye - position, normalized)
                "float NV = saturate(dot(N, V));\n"                                                               // dp3_sat_pp r1.y, r3, r5
                "float3 D[3] = { D0, D1, D2 }; float4 C[3] = { C0, C1, C2 };\n"
                "float3 lamps = 0, shine = 0;\n"
                "for (int i = 0; i < 3; i++)\n"
                "{\n"
                "    float3 d = D[i] / max(C[i].a, 0.0001);\n"
                "    float att = saturate(1 - dot(d, d));\n"                                                       // SKIN2009: sat(1 - A(t.xy) - A(t.z, 0.5)); SLS2055: 1 - sat(|d / r|^2)
                "    float3 L = normalize(D[i]);\n"
                "    float NL = dot(N, L), dd = saturate(NL);\n"                                                   // dp3 r1.w, r3, r1 ; mov_sat_pp r3.w, r1.w
                "    float a = saturate((NL + 0.300000012) * 0.769230783);\n"                                      // add r1.w, r1.w, c0.z ; mul_sat r1.w, r1.w, c0.w
                "    float wrap = saturate(a * a * (3 - 2 * a) - dd * dd * (3 - 2 * dd));\n"                       // mad r0.y, r3.w, -2, 3 ... mad_sat_pp r1.w, r0.z, r0.w, -r0.y
                "    float rim = saturate(dot(V, -L)) * (1 - NV) * (1 - NV);\n"                                    // dp3_sat_pp r1.x, r5, -r1 ; add_pp r1.y, -r1.y, 1 ; mul_pp r1.y, r1.y, r1.y
                "    float3 rimC = 0.5 * float3(0.300000012, 0, 0) + 0.5 * C[i].rgb;\n"                            // lrp_pp r0.yzw, 0.5, (0.3, 0, 0), c4
                "    lamps += att * (rimC * rim + C[i].rgb * dd + wrap * float3(0.300000012, 0, 0));\n"            // mul ; mad c4 x d ; mad wrap x c2 ; mul x att
                "    float3 H = normalize(L + V);\n"                                                               // SLS2049.vso: nrm(nrm(D) + V)
                "    float s = pow(saturate(dot(N, H)), Gloss) * Raw.a * att;\n"                                   // dp3_sat ; log ; mul c27.z ; exp ; mul r0.w ; mul att
                "    if (NL <= 0.200000003) s *= saturate(NL + 0.5);\n"                                            // add r1, -NL, 0.2 ; cmp_pp r0, r1, r2 x r0, r0
                "    shine += s * C[i].rgb;\n"                                                                     // mad r1, r0.x, c3, ... (sum of the 3 lamps)
                "}\n"
                "float3 colour = saturate((Base + 2 * Fg0 - 1) * Det);\n"                                          // SLS1005: (base + 2 (FaceGen0 - 0.5)) x 2 FaceGen1 x 2
                // port: 0x00bdf790 GetRenderPasses_2x part: the ambient pass 0x5c (SLS1000.pso = AmbientColor) is the first layer, the lamps (0x142) are added on it (ONE + ONE)
                "return saturate(saturate(saturate(Amb.rgb) + saturate(lamps)) * colour + saturate(shine));\n");   // DESTCOLOR x src, then ONE + ONE, each in the 8-bit target
            auto* GameLin = Add<UMaterialExpressionPower>(M, -150, 3100); GameLin->Base.Connect(0, Code); GameLin->ConstExponent = NvGameGamma;   // game colour -> UE linear (LIGHT MATHS)
            // ---- the game's own light for the plain FaceGen parts (eyes, mouth, teeth, tongue: shader type 1) in the world (GameObj 1: set by NvActors GameLightTick)
            // port: 0x00bdf790 GetRenderPasses_2x part + 0x00bde9b0 AddPass_Opt part: one opaque pass; the eye flag 0x20000 (BSShaderFlags Eye_Environment_Mapping) clears diffusePass,
            //   so an eye gets type 201 (SLS2022.vso + SLS2031.pso: sun + 3 lamps + AmbientColor, no specular) and then the eye pass 0x24B (AddPass_2X_EnvMap 0x00bdbf60, added ONE + ONE);
            //   mouth / teeth / tongue (82000001 / 82000101) get type 208 (SLS2025.vso + SLS2034.pso: the same + specular). Formula: the next line.
            // port: SLS2031.pso / SLS2034.pso part (per pixel in world space): diffuse = sat(N.Lsun) sun + sum att sat(N.L) lamp + AmbientColor, max 0; spec = sum sat(N.H)^Toggles.z x mask x att
            //   (x sat(N.L + 0.5) when N.L <= 0.2); colour = diffuse x base + spec. Left out: LightData[0].w (the sun's spec multiplier: not read, taken 1), the vertex colour (Toggles.x: no face part has one), fog.
            // port: SLS2052.vso + SLS2059.pso full but fog (t4): n = normalize(P - BoundWorldCenter), V = to the eye, Nh = normalize(n + V), R = 2 (Nh.V) Nh - V, env = EyeReflectionCubeMap(R)
            //   (bsshadermanager_nogf_variant.cpp:1246: Textures\Effects\eyereflection.dds on all 6 faces) x AmbientColor.w (alpha 1) x PSLightColor x smoothstep(sat((n.V - 0.5) x 1.42857)).
            //   PSLightColor for 0x24B = the pass light's colour, or AmbientColor when no point light (shadowlightshader.cpp:12036).
            auto* EyeP = Add<UMaterialExpressionSubtract>(M, -600, 3700); EyeP->A.Connect(0, WP); { auto* Ec = Vec(M, TEXT("EyeCentre"), FLinearColor(0, 0, 0, 1), 3700); auto* Ex = Add<UMaterialExpressionComponentMask>(M, -700, 3700); Ex->Input.Connect(0, Ec); Ex->R = Ex->G = Ex->B = true; EyeP->B.Connect(0, Ex); }
            auto* EyeTex = Add<UMaterialExpressionTextureObjectParameter>(M, -800, 3750); EyeTex->ParameterName = TEXT("EyeRefl"); EyeTex->Texture = LoadObject<UTexture2D>(nullptr, White); EyeTex->SamplerType = SAMPLERTYPE_Color;
            auto* Obj = Add<UMaterialExpressionCustom>(M, -300, 3600);
            Obj->OutputType = CMOT_Float3; Obj->Description = TEXT("NvGameObjectLight"); Obj->Inputs.Reset();
            auto InO = [&](const TCHAR* Name, UMaterialExpression* E, int32 Out = 0) { FCustomInput& I = Obj->Inputs.AddDefaulted_GetRef(); I.InputName = Name; I.Input.Connect(Out, E); };
            InO(TEXT("Base"), Game); InO(TEXT("Raw"), Raw, 5); InO(TEXT("Gloss"), Gloss); InO(TEXT("Amb"), Amb, 5);
            for (int32 i = 0; i < 3; ++i) { InO(*FString::Printf(TEXT("D%d"), i), LampD[i]); InO(*FString::Printf(TEXT("C%d"), i), LampC[i], 5); }
            InO(TEXT("SunL"), Vec(M, TEXT("SunDir"), FLinearColor(0, 0, 1, 0), 3800)); InO(TEXT("SunC"), Vec(M, TEXT("SunCol"), FLinearColor(0, 0, 0, 1), 3850));
            InO(TEXT("Spec"), Scalar(M, TEXT("GameSpec"), 0.f, 3900)); InO(TEXT("EyeOn"), Scalar(M, TEXT("EyeEnv"), 0.f, 3950)); InO(TEXT("EyeP"), EyeP);
            InO(TEXT("EyeCol"), Vec(M, TEXT("EyeCol"), FLinearColor(0, 0, 0, 1), 4000)); InO(TEXT("EyeTex"), EyeTex);
            Obj->Code = TEXT(
                "float3 N = normalize(mul(normalize(Raw.rgb * 2 - 1), (float3x3)Parameters.TangentToWorld));\n"
                "float3 V = Parameters.CameraVector;\n"
                "float3 D[3] = { D0, D1, D2 }; float4 C[3] = { C0, C1, C2 };\n"
                "float3 Ls = normalize(SunL.xyz); float nl0 = dot(N, Ls);\n"
                "float3 diff = saturate(nl0) * SunC.rgb + Amb.rgb;\n"
                "float s0 = pow(saturate(dot(N, normalize(Ls + V))), Gloss) * Raw.a; if (nl0 <= 0.200000003) s0 *= saturate(nl0 + 0.5);\n"
                "float3 spec = s0 * SunC.rgb;\n"
                "for (int i = 0; i < 3; i++)\n"
                "{\n"
                "    float3 d = D[i] / max(C[i].a, 0.0001); float att = saturate(1 - dot(d, d));\n"
                "    float3 L = normalize(D[i]); float nl = dot(N, L);\n"
                "    diff += att * saturate(nl) * C[i].rgb;\n"
                "    float s = pow(saturate(dot(N, normalize(L + V))), Gloss) * Raw.a * att; if (nl <= 0.200000003) s *= saturate(nl + 0.5);\n"
                "    spec += s * C[i].rgb;\n"
                "}\n"
                "float3 colour = saturate(max(diff, 0) * Base + Spec * spec);\n"
                "if (EyeOn > 0)\n"
                "{\n"
                "    float3 n = normalize(EyeP); float f = saturate((dot(n, V) - 0.5) * 1.42857146); f = f * f * (3 - 2 * f);\n"
                "    float3 Nh = normalize(n + V); float3 R = 2 * dot(Nh, V) * Nh - V;\n"
                "    float3 g = float3(R.x, -R.y, R.z); float3 a = abs(g); float2 st; float ma;\n"   // UE -> game axes (y mirrored), then the D3D cube face and its (s, t)
                "    if (a.x >= a.y && a.x >= a.z) { ma = a.x; st = g.x > 0 ? float2(-g.z, -g.y) : float2(g.z, -g.y); }\n"
                "    else if (a.y >= a.z) { ma = a.y; st = g.y > 0 ? float2(g.x, g.z) : float2(g.x, -g.z); }\n"
                "    else { ma = a.z; st = g.z > 0 ? float2(g.x, -g.y) : float2(-g.x, -g.y); }\n"
                "    float3 env = pow(Texture2DSample(EyeTex, EyeTexSampler, (st / ma + 1) * 0.5).rgb, 1 / 2.2);\n"   // the game reads the bytes as they are
                "    colour = saturate(colour + env * EyeCol.rgb * f);\n"
                "}\n"
                "return colour;\n");
            auto* ObjLin = Add<UMaterialExpressionPower>(M, -150, 3600); ObjLin->Base.Connect(0, Obj); ObjLin->ConstExponent = NvGameGamma;
            auto* IsObj = Scalar(M, TEXT("GameObj"), 0.f, 3650);
            auto* Face = Add<UMaterialExpressionLinearInterpolate>(M, -100, 3100); Face->A.Connect(0, GameLin); Face->B.Connect(0, ObjLin); Face->Alpha.Connect(0, IsObj);
            auto* Which = Add<UMaterialExpressionAdd>(M, -200, 3250); Which->A.Connect(0, IsSkin); Which->B.Connect(0, IsObj);
            // ---- the game's own light for hair, brows and beards (IsHair: shader flags 82040101, the hair flag 0x40000) with a blending NiAlphaProperty.
            // port: 0x00bdf790 BSShaderPPLightingProperty_GetRenderPasses_2x part: a blending shape is "transparent", which sets the vertex-lit flag; with the hair flag
            //   (flag18) it skips the multi-pass route and takes ONE pass: doAmbient and a lamp -> BSShaderProperty_AddPass_ADTS2 0x00bdd520 with the scene light and the
            //   FIRST active non-shadow lamp, then straight to the end (no pass for the other lamps, no specular pass). Left out: every other branch (no blend, shadows,
            //   the 'special' mode e, hasValue b, skinned a: other pass numbers).
            // port: 0x00bdd520 AddPass_ADTS2 part: not skinned, h (hair) -> pass 0xad = 173 "BSSM_ADTS2_H" (bsshadermanager.cpp:1165).
            // port: SLS2013.pso (shaderpackage010:11229, lighting\2x\p\ADTS.p.hlsl LIGHTS=2 HAIR) full but fog (v1, Toggles.y) and the texkill (only when the material alpha
            //   is under 1): light = max(PSLightColor0 x sat(N.L0) + PSLightColor1 x sat(N.L1) x att + AmbientColor, 0); colour = lerp(base, layer, layer.a) x 2 x
            //   (0.5 + vertex green x (EmittanceColor - 0.5)) (the tint factor above); out = light x colour. Its vertex shader's tangent-space vectors are per pixel in
            //   world space here, as for the skin. Lamp 0 = the first lamp set (FFaceScene: the lamp file's first point light; the list order is U_FaceLampPick's).
            UMaterialExpression* FaceAll = Face; UMaterialExpression* WhichAll = Which;
            if (HairIs && HairTwo && HairLayer && HairLayA)
            {
                auto* HairN = Add<UMaterialExpressionCustom>(M, -300, 4200);
                HairN->OutputType = CMOT_Float3; HairN->Description = TEXT("NvGameHairLight"); HairN->Inputs.Reset();
                auto InH = [&](const TCHAR* Name, UMaterialExpression* E, int32 Out = 0) { FCustomInput& I = HairN->Inputs.AddDefaulted_GetRef(); I.InputName = Name; I.Input.Connect(Out, E); };
                InH(TEXT("Base"), Game); InH(TEXT("Layer"), HairLayer); InH(TEXT("LayA"), HairLayA); InH(TEXT("Tint"), HairTwo); InH(TEXT("Raw"), Raw, 5); InH(TEXT("Amb"), Amb);
                InH(TEXT("D0"), LampD[0]); InH(TEXT("C0"), LampC[0], 5);
                InH(TEXT("SunL"), Vec(M, TEXT("SunDir"), FLinearColor(0, 0, 1, 0), 4300)); InH(TEXT("SunC"), Vec(M, TEXT("SunCol"), FLinearColor(0, 0, 0, 1), 4350));
                HairN->Code = TEXT(
                    "float3 N = normalize(mul(normalize(Raw.rgb * 2 - 1), (float3x3)Parameters.TangentToWorld));\n"   // add r0.yzw, r2, -0.5 ; add_pp ; nrm_pp
                    "float3 d = D0 / max(C0.a, 0.0001); float att = saturate(1 - dot(d, d));\n"                         // add_pp r2.w, -r4.x, 1 ; add_sat_pp r2.w, -r3.x, r2.w
                    "float3 light = max(saturate(dot(N, normalize(SunL.xyz))) * SunC.rgb + att * saturate(dot(N, normalize(D0))) * C0.rgb + Amb.rgb, 0);\n"   // dp3_sat x2 ; mul ; mad ; add ; max
                    "float3 col = lerp(Base, pow(max(Layer, 0), 1 / 2.2), LayA) * Tint;\n"                              // lrp_pp r4, r3.w, r3, r1 ; mul_pp r0, r0, r4 (the layer back to game colour)
                    "return saturate(light * col);\n");                                                               // mul_pp r0.xyz, r2, r0
                auto* HairLin = Add<UMaterialExpressionPower>(M, -150, 4200); HairLin->Base.Connect(0, HairN); HairLin->ConstExponent = NvGameGamma;
                auto* F2 = Add<UMaterialExpressionLinearInterpolate>(M, -100, 4200); F2->A.Connect(0, Face); F2->B.Connect(0, HairLin); F2->Alpha.Connect(0, HairIs);
                auto* W2 = Add<UMaterialExpressionAdd>(M, -200, 4250); W2->A.Connect(0, Which); W2->B.Connect(0, HairIs);
                FaceAll = F2; WhichAll = W2;
            }
            auto* GL = Mul(M, Scalar(M, TEXT("GameLight"), 0.f, 3250), 0, WhichAll, 0, 3250);
            GameFace = FaceAll; GameAmt = GL;
        }
        auto* Nrm = TexParam(M, TEXT("Normal"), TEXT("/Engine/EngineMaterials/DefaultNormal.DefaultNormal"), SAMPLERTYPE_Normal, UV0, 600);
        auto* Up = Add<UMaterialExpressionConstant3Vector>(M, -600, 700); Up->Constant = FLinearColor(0, 0, 1);
        auto* NL = Add<UMaterialExpressionLinearInterpolate>(M, -200, 600);
        NL->A.Connect(0, Up); NL->B.Connect(0, Nrm); NL->Alpha.Connect(0, Scalar(M, TEXT("HasNormal"), 0, 800));
        auto* Gm = TexParam(M, TEXT("GlowMap"), White, SAMPLERTYPE_Color, UV0, 1800);
        UMaterialExpression* Glow = Mul(M, Mul(M, Gm, 0, Scalar(M, TEXT("GlowAmt"), 0, 1900), 0, 1850), 0, Rgb, 0, 1950);
        Ed->Roughness.Connect(0, Scalar(M, TEXT("Rough"), 0.85f, 1250));
        auto* Spec = Add<UMaterialExpressionConstant>(M, -200, 1400); Spec->R = 0.2f;
        // GameLight 1 on a skin: the game's own layers are the whole picture (emissive), UE lights add nothing (no base colour, no specular)
        auto* Em = Add<UMaterialExpressionLinearInterpolate>(M, -100, 1950); Em->A.Connect(0, Glow); Em->B.Connect(0, GameFace); Em->Alpha.Connect(0, GameAmt);
        // Unlit 1 (a BSShaderNoLightingProperty shape: the game draws its texture with no lights, e.g. the Pip-Boy screen): no base colour or specular, the picture is the glow (GlowAmt 1)
        auto* Off = Add<UMaterialExpressionMax>(M, -250, 2050); Off->A.Connect(0, GameAmt); Off->B.Connect(0, Scalar(M, TEXT("Unlit"), 0.f, 2100));
        auto* Bc = Add<UMaterialExpressionLinearInterpolate>(M, -100, 2000); Bc->A.Connect(0, Rgb); Bc->ConstB = 0.f; Bc->Alpha.Connect(0, Off);
        auto* Sp = Add<UMaterialExpressionLinearInterpolate>(M, -100, 1400); Sp->A.Connect(0, Spec); Sp->ConstB = 0.f; Sp->Alpha.Connect(0, Off);
        Ed->EmissiveColor.Connect(0, Em); Ed->Specular.Connect(0, Sp);
        Ed->BaseColor.Connect(0, Bc); Ed->Normal.Connect(0, NL);
        if (Look == ENvLook::Masked)
        {
            M->BlendMode = BLEND_Masked; M->OpacityMaskClipValue = 0.5f;
            auto* Sub = Add<UMaterialExpressionSubtract>(M, -400, 250); Sub->A.Connect(0, Alpha); Sub->B.Connect(0, Scalar(M, TEXT("Threshold"), 0.5f, 900));
            auto* Half = Add<UMaterialExpressionAdd>(M, -200, 250); Half->A.Connect(0, Sub); Half->ConstB = 0.5f;
            Ed->OpacityMask.Connect(0, Half);
        }
        else if (Look == ENvLook::Blend) { M->BlendMode = BLEND_Translucent; M->TranslucencyLightingMode = TLM_Surface; Ed->Opacity.Connect(0, Alpha); }
        // src: NiAlphaProperty flags bits 5-8 = destination factor; 0 = ONE (Gamebryo NiAlphaProperty::AlphaFunction, ALPHA_ONE first): the source is added (pipboyarm.nif glare / *Glow: flags 4109 = SRC_ALPHA, ONE)
        else if (Look == ENvLook::Additive) { M->BlendMode = BLEND_Additive; M->TranslucencyLightingMode = TLM_Surface; Ed->Opacity.Connect(0, Alpha); }
        break;
    }
    case ENvLook::Ground:
    {
        // L0 base (weight = the remainder 1 - sum of the others), L1..L6 weighted by vertex colour R G B A, UV1.x, UV1.y; tint = (UV2.x, UV2.y, UV3.x). Normals blend with the same weights.
        auto* UV1 = Add<UMaterialExpressionTextureCoordinate>(M, -1500, 300); UV1->CoordinateIndex = 1;
        auto* UV2 = Add<UMaterialExpressionTextureCoordinate>(M, -1500, 400); UV2->CoordinateIndex = 2;
        auto* UV3 = Add<UMaterialExpressionTextureCoordinate>(M, -1500, 500); UV3->CoordinateIndex = 3;
        auto* VC = Add<UMaterialExpressionVertexColor>(M, -900, 300);
        UMaterialExpression* Wt[NvLandLayers + 1] = {}; int32 WtOut[NvLandLayers + 1] = {};
        for (int32 k = 1; k <= 4; ++k) { Wt[k] = VC; WtOut[k] = k; }
        Wt[5] = Mask(M, UV1, 0, true, false, 650); Wt[6] = Mask(M, UV1, 0, false, true, 660);
        UMaterialExpression* Sum = Wt[1]; int32 SumOut = WtOut[1];
        for (int32 k = 2; k <= NvLandLayers; ++k) { auto* Ad = Add<UMaterialExpressionAdd>(M, -300, 650 + k * 20); Ad->A.Connect(SumOut, Sum); Ad->B.Connect(WtOut[k], Wt[k]); Sum = Ad; SumOut = 0; }
        auto* One = Add<UMaterialExpressionConstant>(M, -300, 600); One->R = 1.f;
        auto* Rest = Add<UMaterialExpressionSubtract>(M, -250, 600); Rest->A.Connect(0, One); Rest->B.Connect(SumOut, Sum);
        auto* RestC = Add<UMaterialExpressionSaturate>(M, -200, 600); RestC->Input.Connect(0, Rest);
        auto Sample = [&](const TCHAR* Prefix, const TCHAR* Default, EMaterialSamplerType Type, int32 Y0) -> UMaterialExpression*
        {
            UMaterialExpression* Acc = nullptr;
            for (int32 k = 0; k <= NvLandLayers; ++k)
            {
                auto* T = TexParam(M, *FString::Printf(TEXT("%s%d"), Prefix, k), Default, Type, UV0, Y0 + k * 100);
                T->SamplerSource = SSM_Wrap_WorldGroupSettings;                                              // one shared sampler: 14 textures would pass the 16 sampler limit otherwise
                UMaterialExpression* Weight = k == 0 ? static_cast<UMaterialExpression*>(RestC) : Wt[k]; const int32 WOut = k == 0 ? 0 : WtOut[k];
                auto* Part = Add<UMaterialExpressionMultiply>(M, -300, Y0 + k * 100); Part->A.Connect(0, T); Part->B.Connect(WOut, Weight);
                if (!Acc) Acc = Part; else { auto* Ad = Add<UMaterialExpressionAdd>(M, -250, Y0 + k * 100); Ad->A.Connect(0, Acc); Ad->B.Connect(0, Part); Acc = Ad; }
            }
            return Acc;
        };
        UMaterialExpression* Col = Sample(TEXT("L"), White, SAMPLERTYPE_Color, 0);
        auto* Nm = Add<UMaterialExpressionNormalize>(M, -150, 1500); Nm->VectorInput.Connect(0, Sample(TEXT("N"), TEXT("/Engine/EngineMaterials/DefaultNormal.DefaultNormal"), SAMPLERTYPE_Normal, 1000));
        auto* Tint = Join(M, Join(M, Mask(M, UV2, 0, true, false, 700), Mask(M, UV2, 0, false, true, 750), 710), Mask(M, UV3, 0, true, false, 780), 720);
        Ed->BaseColor.Connect(0, Mul(M, Col, 0, Tint, 0, 800));
        Ed->Normal.Connect(0, Nm);
        Ed->Roughness.Connect(0, Scalar(M, TEXT("Rough"), 0.95f, 850));
        auto* Spec = Add<UMaterialExpressionConstant>(M, -200, 900); Spec->R = 0.1f; Ed->Specular.Connect(0, Spec);   // UE side: fixed roughness / specular (U_LandSpec)
        break;
    }
    }
    M->PreEditChange(nullptr);
    M->PostEditChange();
    return M;
}
}
#endif

UMaterialInterface* NvMaterialParent(ENvLook Look, bool bTwoSided)
{
#if WITH_EDITOR
    static TMap<int32, UMaterial*> Made;
    const int32 Key = 1500 + int32(Look) * 2 + (bTwoSided ? 1 : 0);   // 1400: the LOD land drop in float maths; bump it so a live patch builds the parents again
    if (UMaterial** F = Made.Find(Key)) return *F;
    UMaterial* M = MakeParent(Look, bTwoSided);
    Made.Add(Key, M);
    return M;
#else
    return nullptr;
#endif
}

// ---------------------------------------------------------------- the "Swaps" check: every alternate texture in the load order, placed on its model
static FNvUnproven U_SwapWeapon(TEXT("World"), TEXT("alternate textures on an actor's drawn weapon, on NPC head parts, and from the script command SwapTextureOnRef are not applied"),
    TEXT("built: base forms placed in the world and worn armour / addons (MODS male, MO3S female). The actor weapon and head-part models take the same TESModelTextureSwap path in the game but their part builders do not pass the list yet; SwapTextureOnRef (Cmd 0x005cf860: a node's base texture by node name) is kept in UNvGame::Fx->RefTextures but the drawn sections do not keep node names, so it is not shown"));
static FNvUnproven U_SwapSlots(TEXT("World"), TEXT("a swapped texture set's height, environment and environment-mask slots are carried but not drawn"),
    TEXT("BGSTextureSet::GetTexture 0x00592e70 fills all six shader slots; the UE materials read diffuse, normal and glow only (parallax and environment maps are not ported for unswapped models either)"));
static bool RunSwapsCheck(UNvGameReader& Reader, const FString& Params, FString& Report)
{
    FString R = TEXT("== Swaps check ==\n");
    R += TEXT("rule: TESModelTextureSwap::ApplyTextureSwaps 0x0048afe0: geometry numbered depth-first, the swap with that number replaces the shape's texture set; null texture set (form 0x28) hides the shape\n");
    FNvSwapCount All; int32 Records = 0, Lists = 0, Swaps = 0, ModelsMissing = 0, ModelsBad = 0, Unsure = 0, TexAsked = 0, TexMissing = 0, SetsBad = 0; TMap<FString, int32> BySig; TArray<FString> MissLines;
    static const TCHAR* const ModelSig[4] = { TEXT("MODL"), TEXT("MOD2"), TEXT("MOD3"), TEXT("MOD4") }; static const TCHAR* const AltSig[4] = { TEXT("MODS"), TEXT("MO2S"), TEXT("MO3S"), TEXT("MO4S") };
    for (const TPair<FString, int32>& Kind : Reader.RecordCounts())
    {
        if (Kind.Key == TEXT("REFR") || Kind.Key == TEXT("ACHR") || Kind.Key == TEXT("ACRE") || Kind.Key == TEXT("INFO") || Kind.Key == TEXT("LAND") || Kind.Key == TEXT("NAVM") || Kind.Key == TEXT("CELL") || Kind.Key == TEXT("DIAL")) continue;
        for (int64 Id : Reader.ListRecords(Kind.Key))
        {
            FNvRecord Rec; FString E; if (!Reader.ReadRecord(Id, Rec, E)) continue;
            FString Path[4]; bool bAny = false;
            for (const FNvField& F : Rec.Fields)
            {
                for (int32 K = 0; K < 4; ++K) if (F.Signature == ModelSig[K]) Path[K] = NvRead::Cp1252(F.Bytes.GetData(), F.Bytes.Num());
                for (int32 K = 0; K < 4; ++K) if (F.Signature == AltSig[K] && F.Bytes.Num() >= 4)
                {
                    // wbAlternateTexture (the same bytes NvForms ModelField reads): count, then per entry: name length, name, TXST form, 3D index
                    TArray<FNvSwap> List; const uint8* P = F.Bytes.GetData(); const int32 N = F.Bytes.Num(); int32 O = 4; const uint32 Count = NvRead::U32(P);
                    for (uint32 I = 0; I < Count && O + 4 <= N; ++I)
                    {
                        const int32 Len = int32(NvRead::U32(P + O)); O += 4; if (Len < 0 || O + Len + 8 > N) break;
                        FNvSwap W; W.Shape = NvRead::Cp1252(P + O, Len); O += Len; W.TextureSet = Reader.ResolveReference(Rec, NvRead::U32(P + O)); W.Index = int32(NvRead::U32(P + O + 4)); O += 8; List.Add(W);
                    }
                    if (List.IsEmpty()) continue;
                    ++Lists; Swaps += List.Num(); bAny = true; ++BySig.FindOrAdd(Kind.Key);
                    for (const FNvSwap& W : List) if (W.TextureSet != 0x28)
                    {
                        FNvRecord Tr; FTextureSet Set; if (!Reader.ReadRecord(W.TextureSet, Tr, E) || !NvReadTextureSet(Reader, Tr, Set, E)) { ++SetsBad; continue; }
                        for (int32 S = 0; S < 6; ++S) if (!Set.Tex[S].IsEmpty()) { ++TexAsked; if (!NvTextureExists(Reader, NvTexturePath(Set.Tex[S]))) ++TexMissing; }
                    }
                    const FString File = NvModelPath(Path[K]); TArray<uint8> Bytes; FNif Nif;
                    if (File.IsEmpty() || !Reader.ReadAsset(File, Bytes, E)) { ++ModelsMissing; continue; }
                    if (File.EndsWith(TEXT(".spt")) || !Nif.Parse(Bytes, E)) { ++ModelsBad; continue; }
                    FNvSwapCount C; NvResolveSwaps(Reader, Nif, List, C); Unsure += Nif.bGeomUnsure;
                    All.ByIndex += C.ByIndex; All.ByName += C.ByName; All.IndexOnly += C.IndexOnly; All.Hidden += C.Hidden; All.Missed += C.Missed;
                    if (C.Missed && MissLines.Num() < 8)
                    {
                        FString Have; for (const FNifShape& S : Nif.Shapes) Have += FString::Printf(TEXT(" %d=%s"), S.GeomIndex, *S.Name);
                        FString Want; for (const FNvSwap& W : List) Want += FString::Printf(TEXT(" %d=%s"), W.Index, *W.Shape);
                        MissLines.Add(FString::Printf(TEXT("  %s %08X %s %s: wants%s; model has%s"), *Kind.Key, uint32(Id), *Rec.EditorId, *File, *Want.Left(160), *Have.Left(200)));
                    }
                }
            }
            Records += bAny;
        }
    }
    const int32 Placed = All.ByIndex + All.ByName + All.IndexOnly;
    R += FString::Printf(TEXT("records with alternate textures: %d (%d lists, %d swaps); models missing %d, unreadable %d, with hidden parts before a shape %d\n"), Records, Lists, Swaps, ModelsMissing, ModelsBad, Unsure);
    R += TEXT("  by record type:"); for (const TPair<FString, int32>& P : BySig) R += FString::Printf(TEXT(" %s %d"), *P.Key, P.Value); R += TEXT("\n");
    R += FString::Printf(TEXT("swaps placed: %d at the record's shape number with the shape name matching (this proves the numbering), %d by shape name (our number differed), %d at the number with a stale name in the record; %d of them hide their shape; NOT placed: %d\n"), All.ByIndex, All.ByName, All.IndexOnly, All.Hidden, All.Missed);
    R += FString::Printf(TEXT("texture sets unreadable: %d; textures named by the sets: %d, missing from the game files: %d\n"), SetsBad, TexAsked, TexMissing);
    for (const FString& L : MissLines) R += L + TEXT("\n");
    const bool bOk = Swaps > 0 && Placed > 0 && All.Missed * 20 <= Swaps;      // at least 95 % placed
    R += FString::Printf(TEXT("\nNothing here was seen on screen.\nNEW VEGAS CHECK Swaps %s\n"), bOk ? TEXT("PASS") : TEXT("FAIL"));
    Report = R; return bOk;
}
static FNvCheck GSwapsCheck(TEXT("Swaps"), &RunSwapsCheck);
