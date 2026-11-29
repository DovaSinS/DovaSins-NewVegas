// NvWorldPlants.cpp: trees (TREE references: SpeedTree .spt through NvSpeedTree, or plain .nif models) and grass (GRAS) for the exterior cells, as a world part.
// Data half (no UObject, runs on workers and in the headless "Plants" check): tree reference lists, seed choice, tree meshes, grass placement.
// UE half: FPlantsPart (FNvWorldPart) makes one instanced mesh per tree type per cell and per grass type per cell, a few milliseconds per frame.
// Grass placement is a port of TESObjectLAND::CalculateGrassParams 0x0053bc10, TESTerrainLODManager::UpdateGrass 0x0057d0a0 / UpdateGrassForCell 0x0057d4f0,
// GenerateGrassPositions 0x0057de00 and PopulateGrassInstances 0x00b62de0. Run: Check-Reader.ps1 -Check Plants.
#include "NvWorld.h"
#include "NvSpeedTree.h"
#include "NvRules.h"
#include "StaticMeshAttributes.h"
#include "Async/Async.h"
#include "Misc/ScopeLock.h"
#include "Misc/Paths.h"
#include "Engine/World.h"
#include "Engine/StaticMesh.h"
#include "Engine/CollisionProfile.h"
#include "Engine/Texture2D.h"
#include "GameFramework/PlayerController.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "PhysicsEngine/BodySetup.h"
#include "HAL/PlatformTime.h"
#if WITH_EDITOR
#include "Materials/Material.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionAppendVector.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionTransform.h"
#include "Materials/MaterialExpressionSubtract.h"
#include "Materials/MaterialExpressionAdd.h"
#endif

using namespace NvForms;

// ---------------------------------------------------------------- unproven (registered; the behaviour stays as stated)
static FNvUnproven U_GrassRng(TEXT("Plants"), TEXT("grass candidate random numbers (which spots of a chunk grow grass)"),
    TEXT("GenerateGrassPositions 0x0057de00 draws from the game's global Mersenne generator, which bsrandom.cpp 0x00aa5230 seeds with GetTickCount(): the game's grass is NOT the same twice. IntInRange 0x00944460 / FloatNeg1To1 0x004dfea0 bodies are not in the decompile. Here: a fixed generator seeded from cell, quadrant, sample, grass form, uniform draws (so the same cell gives the same grass)"));
static FNvUnproven U_GrassInst(TEXT("Plants"), TEXT("grass per-instance yaw, size, colour tint and wave"),
    TEXT("PopulateGrassInstances 0x00b62de0 only stores position + a brightness/wave value; yaw, height (GRAS height range) and the wave (GRAS wave period, fWaveOffsetRange) are applied by the HLSL grass shader (not in the decompile): instances stand upright, unrotated, full size, no wave, no tint. The packing seed PackFloatPairToInt is not in the decompile"));
static FNvUnproven U_GrassRegion(TEXT("Plants"), TEXT("region grass (REGN data type 6 / RDGS)"),
    TEXT("tesregiondatagrass.cpp loads and merges the lists, but the land sampling (CalculateGrassParams 0x0053bc10) only reads each land texture's grass list; where a region list joins them is not in the decompile: region grass is not drawn"));
static FNvUnproven U_GrassDefault(TEXT("Plants"), TEXT("grass of the default land texture (a quadrant without a base layer)"),
    TEXT("the default land texture form is not named in the decompile: such quadrants get no grass"));
static FNvUnproven U_GrassSlope(TEXT("Plants"), TEXT("grass fit-to-slope / vertex-lighting flags and land colour luminance"),
    TEXT("GenerateGrassPositions swaps the normal for a tangent vector (ComputeTerrainNormalAndTangent, not in the decompile) when flag 4 is set and tints by the land colour: the slope test here uses the terrain normal only, no tint; land normal = the drawn mesh's normal, height = the drawn mesh's triangles, clamped to the cell"));
static FNvUnproven U_TreeCollision(TEXT("Plants"), TEXT("SpeedTree tree collision"),
    TEXT("BSTreeModel::LoadTreeCollision 0x00667190 makes a capsule from two bound values of the computed tree (one of them, offset 0x1c, is not assigned in the decompile) when the tree has no Data\\Meshes\\Trees<name>.NIF: SpeedTree trees here have no collision. .nif tree models use their own Havok triangles like any placed model"));
static FNvUnproven U_TreeWind(TEXT("Plants"), TEXT("tree and grass wind sway"),
    TEXT("wind is applied by the speedtree / grass HLSL vertex shaders (not in the decompile); tree wind not built"));
static FNvUnproven U_TreeAlpha(TEXT("Plants"), TEXT("leaf alpha-test value, bark / leaf shading"),
    TEXT("BSTreeModel_CreateAlphaProperty (alpha test function / threshold of the tree alpha property) is declared but not defined in the decompile: UE Masked material, clip 0.5"));

// ---------------------------------------------------------------- data half
namespace
{
constexpr float CmPerUnit = float(1.42875);                       // NvUnitCm

FString ModelKey(FString P) { P.TrimStartAndEndInline(); P.ReplaceInline(TEXT("/"), TEXT("\\")); P.ToLowerInline(); return P; }

struct FBase { bool bOk = false; FString Sig, Edid, Model, Icon; TArray<uint32> Seeds; bool bSpt = false; };
FCriticalSection GBaseLock; TMap<int64, TSharedPtr<FBase>> GBases;
TSharedPtr<FBase> GetBase(UNvGameReader& R, int64 Id)
{
    { FScopeLock L(&GBaseLock); if (TSharedPtr<FBase>* F = GBases.Find(Id)) return *F; }
    TSharedPtr<FBase> B = MakeShared<FBase>();
    FNvRecord Rec; FString E; FWorldObject O;
    if (R.ReadRecord(Id, Rec, E))
    {
        B->Sig = Rec.Signature; B->Edid = Rec.EditorId;
        if ((Rec.Signature == TEXT("TREE") || Rec.Signature == TEXT("GRAS")) && NvReadWorldObject(R, Rec, O, E))
        {
            B->bOk = true; B->Model = O.Models[0].Path; B->Icon = O.Icon; B->Seeds = O.TreeSeeds;
            B->bSpt = B->Model.EndsWith(TEXT(".spt"), ESearchCase::IgnoreCase);
        }
    }
    FScopeLock L(&GBaseLock); GBases.Add(Id, B); return B;
}

struct FTreeRef { int64 Ref = 0; TSharedPtr<FBase> Base; FTransform Xf; int32 Seed = 1; };

// every TREE reference of a cell (the same reference list NvBuildCellData walks: the cell's own + the persistent ones standing in this grid)
void ListTreeRefs(UNvGameReader& R, int64 CellId, int64 WorldId, bool bInterior, FIntPoint Grid, TArray<FTreeRef>& Out)
{
    TArray<int64> Ids = R.ListCellReferences(CellId);
    if (!bInterior) { TSharedPtr<FNvWorldIndex> Ix = NvGetWorldIndex(R, WorldId); if (Ix.IsValid()) if (const TArray<int64>* P = Ix->Persistent.Find(Grid)) Ids.Append(*P); }
    TArray<FTreeRef> Slots; Slots.SetNum(Ids.Num()); TArray<uint8> Ok; Ok.SetNumZeroed(Ids.Num());
    ParallelFor(Ids.Num(), [&](int32 I)
    {
        FNvRecord RR; FString E; FRef Ref;
        if (!R.ReadRecord(Ids[I], RR, E) || RR.Signature != TEXT("REFR") || !NvReadRef(R, RR, Ref, E)) return;
        TSharedPtr<FBase> B = GetBase(R, Ref.Base);
        if (!B->bOk || B->Sig != TEXT("TREE") || Ref.IsMapMarker || Ref.HasPrimitive) return;
        FTreeRef& T = Slots[I]; T.Ref = Ids[I]; T.Base = B;
        T.Xf = NvToUE(Ref.Position, Ref.RotationRadians, Ref.Scale <= 0 ? 1.f : Ref.Scale);
        T.Seed = 1;
        if (Ref.SpeedTreeSeed.IsSet() && B->Seeds.Num() > *Ref.SpeedTreeSeed) T.Seed = int32(B->Seeds[*Ref.SpeedTreeSeed]);   // seed pick: not proven
        Ok[I] = 1;
    });
    for (int32 I = 0; I < Ids.Num(); ++I) if (Ok[I]) Out.Add(MoveTemp(Slots[I]));
}

// ---- tree meshes (parsed + generated once per tree file and seed)
struct FTreeMesh { TSharedPtr<FNvSptTree> Tree; TSharedPtr<FNvSptMesh> Gen; TSharedPtr<FMeshDescription> Desc; float CardHalfCm = 0; bool bLeaves = false; FString Error; };
FCriticalSection GTreeLock; TMap<FString, TSharedPtr<FNvSptTree>> GSpt; TMap<FString, TSharedPtr<FTreeMesh>> GTreeMesh;

TSharedPtr<FNvSptTree> GetSpt(UNvGameReader& R, const FString& Model)
{
    FString Name = ModelKey(Model); while (Name.StartsWith(TEXT("\\"))) Name.RightChopInline(1);                    // the records store "\WhiteOak01.spt"
    const FString Key = TEXT("trees\\") + Name;
    { FScopeLock L(&GTreeLock); if (TSharedPtr<FNvSptTree>* F = GSpt.Find(Key)) return *F; }
    TSharedPtr<FNvSptTree> T = MakeShared<FNvSptTree>(); T->Path = Key;
    TArray<uint8> Bytes; FString Err;
    if (!R.ReadAsset(Key, Bytes, Err)) T->Error = TEXT("not found");
    else NvSptParse(Bytes, *T, Err);
    FScopeLock L(&GTreeLock); GSpt.Add(Key, T); return T;
}

// the mesh of one tree: group 0 = bark tubes, group 1 = leaf cards (4 points per card at the card centre; UV1 = corner offset in cm for the camera-facing material)
TSharedPtr<FMeshDescription> BuildTreeDesc(const FNvSptTree& T, const FNvSptMesh& G, float Center, float& CardHalfCm)
{
    FMeshDescription* MD = new FMeshDescription();
    FStaticMeshAttributes A(*MD); A.Register();
    A.GetVertexInstanceUVs().SetNumChannels(2);
    auto VPos = A.GetVertexPositions(); auto VNrm = A.GetVertexInstanceNormals(); auto VTan = A.GetVertexInstanceTangents(); auto VSign = A.GetVertexInstanceBinormalSigns();
    auto VUV = A.GetVertexInstanceUVs(); auto VCol = A.GetVertexInstanceColors(); auto Slot = A.GetPolygonGroupMaterialSlotNames();
    const FPolygonGroupID Bark = MD->CreatePolygonGroup(); Slot[Bark] = TEXT("S0");
    TArray<FVertexInstanceID> BI; BI.Reserve(G.Pos.Num());
    for (int32 I = 0; I < G.Pos.Num(); ++I)
    {
        const FVertexID V = MD->CreateVertex(); const FVector3f P = G.Pos[I];
        VPos[V] = FVector3f(P.X * CmPerUnit, -P.Y * CmPerUnit, P.Z * CmPerUnit);                           // game -> UE: y mirrored
        const FVertexInstanceID In = MD->CreateVertexInstance(V);
        const FVector3f N = G.Normal[I].GetSafeNormal();
        const FVector3f Nu(N.X, -N.Y, N.Z);
        FVector3f Tg = FVector3f::CrossProduct(Nu, FVector3f::UpVector); if (Tg.IsNearlyZero()) Tg = FVector3f::ForwardVector; Tg.Normalize();
        VNrm[In] = Nu; VTan[In] = Tg; VSign[In] = -1.f; VUV.Set(In, 0, G.UV[I]); VUV.Set(In, 1, FVector2f::ZeroVector); VCol[In] = FVector4f(1, 1, 1, 1);
        BI.Add(In);
    }
    for (int32 I = 0; I + 2 < G.Index.Num(); I += 3) MD->CreateTriangle(Bark, {BI[G.Index[I]], BI[G.Index[I + 1]], BI[G.Index[I + 2]]});     // game order (NvWorldBuild EmitShape)
    CardHalfCm = 0;
    if (!G.Cards.IsEmpty())
    {
        const FPolygonGroupID Leaf = MD->CreatePolygonGroup(); Slot[Leaf] = TEXT("S1");
        for (const FNvSptCard& C : G.Cards)
        {
            const FNvSptLeaf* Lf = T.Leaves.IsValidIndex(C.Type) ? &T.Leaves[C.Type] : nullptr;
            const float W = Lf ? Center * float(Lf->SizeA.X) : 0.f, H = Lf ? Center * float(Lf->SizeA.Y) : 0.f;       // leaf card size from .spt leaf record (token 4005)
            const FVector Org = Lf ? Lf->Origin : FVector(0.5, 0.5, 0);
            float Uv[8] = {1, 0, 0, 0, 0, 1, 1, 1};
            if (T.LeafUV.IsValidIndex(C.Type)) for (int32 K = 0; K < 8; ++K) Uv[K] = T.LeafUV[C.Type][K];
            float U0 = FLT_MAX, U1 = -FLT_MAX, V0 = FLT_MAX, V1 = -FLT_MAX;
            for (int32 K = 0; K < 4; ++K) { U0 = FMath::Min(U0, Uv[K * 2]); U1 = FMath::Max(U1, Uv[K * 2]); V0 = FMath::Min(V0, Uv[K * 2 + 1]); V1 = FMath::Max(V1, Uv[K * 2 + 1]); }
            FVertexInstanceID Ci[4];
            for (int32 K = 0; K < 4; ++K)
            {
                const float Gx = U1 > U0 ? (Uv[K * 2] - U0) / (U1 - U0) : 0.f, Gy = V1 > V0 ? (Uv[K * 2 + 1] - V0) / (V1 - V0) : 0.f;
                const float Ox = (Gx - float(Org.X)) * W * CmPerUnit, Oy = (float(Org.Y) - Gy) * H * CmPerUnit;       // card space: x right, y up; pivot = leaf Origin (not proven)
                CardHalfCm = FMath::Max(CardHalfCm, FMath::Max(FMath::Abs(Ox), FMath::Abs(Oy)));
                const FVertexID V = MD->CreateVertex(); VPos[V] = FVector3f(float(C.Centre.X) * CmPerUnit, -float(C.Centre.Y) * CmPerUnit, float(C.Centre.Z) * CmPerUnit);
                const FVertexInstanceID In = MD->CreateVertexInstance(V);
                VNrm[In] = FVector3f(0, 0, 1); VTan[In] = FVector3f(1, 0, 0); VSign[In] = -1.f; VUV.Set(In, 0, FVector2f(Uv[K * 2], Uv[K * 2 + 1])); VUV.Set(In, 1, FVector2f(Ox, Oy)); VCol[In] = FVector4f(1, 1, 1, 1);
                Ci[K] = In;
            }
            MD->CreateTriangle(Leaf, {Ci[0], Ci[1], Ci[2]}); MD->CreateTriangle(Leaf, {Ci[0], Ci[2], Ci[3]});
        }
    }
    return MakeShareable(MD);
}

float TreeConv(UNvGameReader& R)                                  // GMST fTreeSizeConversion: the record in the load order, else the exe default 10.0 (NvSpeedTree.h)
{
    static FCriticalSection Lock; static float V = 0; static int32 Gen = -1;
    FScopeLock L(&Lock);
    if (Gen != R.Generation) { double D = 0; V = FNvGmst(R).TryGet(TEXT("fTreeSizeConversion"), D) ? float(D) : NvSptSizeConversion; Gen = R.Generation; }
    return V;
}

TSharedPtr<FTreeMesh> GetTreeMesh(UNvGameReader& R, const FString& Model, int32 Seed)
{
    const FString Key = FString::Printf(TEXT("%s|%d"), *ModelKey(Model), Seed);
    { FScopeLock L(&GTreeLock); if (TSharedPtr<FTreeMesh>* F = GTreeMesh.Find(Key)) return *F; }
    TSharedPtr<FTreeMesh> M = MakeShared<FTreeMesh>();
    M->Tree = GetSpt(R, Model);
    if (M->Tree->bOk)
    {
        M->Gen = MakeShared<FNvSptMesh>();
        const float Conv = TreeConv(R);
        NvSptGenerate(*M->Tree, Seed, Conv, *M->Gen);
        if (!M->Gen->Pos.IsEmpty()) { M->Desc = BuildTreeDesc(*M->Tree, *M->Gen, M->Tree->Size * Conv, M->CardHalfCm); M->bLeaves = !M->Gen->Cards.IsEmpty(); }
        else M->Error = TEXT("no geometry");
    }
    else M->Error = M->Tree->Error;
    FScopeLock L(&GTreeLock); GTreeMesh.Add(Key, M); return M;
}

// ---- grass
struct FGrassType { int64 Id = 0; FString Edid, Model; uint8 Density = 0, MinSlope = 0, MaxSlope = 90, Flags = 0; uint16 UnitsFromWater = 0; uint32 WaterType = 0; float PositionRange = 0, HeightRange = 0, ColorRange = 0, WavePeriod = 0; };
FCriticalSection GGrassLock; TMap<int64, TSharedPtr<FGrassType>> GGrass; TMap<int64, TArray<int64>> GLtexGrass;

TSharedPtr<FGrassType> GetGrass(UNvGameReader& R, int64 Id)
{
    { FScopeLock L(&GGrassLock); if (TSharedPtr<FGrassType>* F = GGrass.Find(Id)) return *F; }
    TSharedPtr<FGrassType> G;
    FNvRecord Rec; FString E; FWorldObject O;
    if (R.ReadRecord(Id, Rec, E) && Rec.Signature == TEXT("GRAS") && NvReadWorldObject(R, Rec, O, E) && O.Grass.IsSet())
    {
        const FWorldObject::FGrass& D = *O.Grass;
        G = MakeShared<FGrassType>(); G->Id = Id; G->Edid = Rec.EditorId; G->Model = O.Models[0].Path;
        G->Density = D.Density; G->MinSlope = D.MinSlope; G->MaxSlope = D.MaxSlope; G->Flags = D.Flags; G->UnitsFromWater = D.UnitFromWaterAmount; G->WaterType = D.UnitFromWaterType;
        G->PositionRange = D.PositionRange; G->HeightRange = D.HeightRange; G->ColorRange = D.ColorRange; G->WavePeriod = D.WavePeriod;
    }
    FScopeLock L(&GGrassLock); GGrass.Add(Id, G); return G;
}
TArray<int64> GrassOfLtex(UNvGameReader& R, int64 Ltex)           // LTEX GNAM list, in file order
{
    { FScopeLock L(&GGrassLock); if (TArray<int64>* F = GLtexGrass.Find(Ltex)) return *F; }
    TArray<int64> Out; FNvRecord Rec; FString E; FLandTexture T;
    if (Ltex && R.ReadRecord(Ltex, Rec, E) && NvReadLandTexture(R, Rec, T, E)) Out = T.Grasses;
    FScopeLock L(&GGrassLock); GLtexGrass.Add(Ltex, Out); return Out;
}

struct FGrassInst { FVector Pos = FVector::ZeroVector; float Brightness = 0, Phase = 0; };       // Pos: game units (x, y floored like the game), z = ground
struct FGrassBatch { TSharedPtr<FGrassType> Type; TArray<FGrassInst> Inst; };
struct FLandCopy                                                                                  // what the sampler needs of one cell (a copy: workers outlive the live cell)
{
    int64 CellId = 0, WorldId = 0; FIntPoint Grid = FIntPoint::ZeroValue; TArray<float> Height; TArray<TArray<float>> Weight[4]; float WaterHeight = 0;
    int64 Base[4] = {}; int64 Layer[4][NvLandLayers] = {};
};
struct FGrassStats { int32 Chunks = 0, Samples = 0, Candidates = 0, Rejected[4] = {}; };           // rejected: density roll, water, slope

struct FSplitMix
{
    uint64 S;
    uint32 Next() { S += 0x9e3779b97f4a7c15ull; uint64 Z = S; Z = (Z ^ (Z >> 30)) * 0xbf58476d1ce4e5b9ull; Z = (Z ^ (Z >> 27)) * 0x94d049bb133111ebull; return uint32((Z ^ (Z >> 31)) >> 16); }
    int32 Int(int32 Hi) { return int32(Next() % uint32(Hi + 1)); }
    float Neg1To1() { return float(double(Next()) / 4294967296.0 * 2.0 - 1.0); }
};
struct FCrt { uint32 S = 1; void Seed(uint32 V) { S = V; } int32 Next() { S = S * 214013u + 2531011u; return int32((S >> 16) & 0x7fff); } };   // C rand(), as PopulateGrassInstances uses

float LandH(const FLandCopy& L, int32 X, int32 Y) { return L.Height[FMath::Clamp(Y, 0, 32) * 33 + FMath::Clamp(X, 0, 32)]; }
float LandHeightAt(const FLandCopy& L, double Gx, double Gy)       // triangles of the drawn mesh: (A,B,C) and (A,C,D) per square (NvWorldBuild MakeLand)
{
    const double Fx = FMath::Clamp((Gx - L.Grid.X * double(NvCellUnits)) / 128.0, 0.0, 31.999), Fy = FMath::Clamp((Gy - L.Grid.Y * double(NvCellUnits)) / 128.0, 0.0, 31.999);
    const int32 I = int32(Fx), J = int32(Fy); const double U = Fx - I, V = Fy - J;
    const double A = LandH(L, I, J), B = LandH(L, I + 1, J), C = LandH(L, I + 1, J + 1), D = LandH(L, I, J + 1);
    return float(U >= V ? A + (B - A) * U + (C - B) * V : A + (C - D) * U + (D - A) * V);
}
FVector LandNormalAt(const FLandCopy& L, double Gx, double Gy)
{
    const double Fx = FMath::Clamp((Gx - L.Grid.X * double(NvCellUnits)) / 128.0, 0.0, 32.0), Fy = FMath::Clamp((Gy - L.Grid.Y * double(NvCellUnits)) / 128.0, 0.0, 32.0);
    const int32 I = FMath::Min(int32(Fx), 31), J = FMath::Min(int32(Fy), 31); const double U = Fx - I, V = Fy - J;
    auto N = [&](int32 X, int32 Y) { return FVector(LandH(L, X - 1, Y) - LandH(L, X + 1, Y), LandH(L, X, Y - 1) - LandH(L, X, Y + 1), 256.0).GetSafeNormal(); };
    return ((N(I, J) * (1 - U) + N(I + 1, J) * U) * (1 - V) + (N(I, J + 1) * (1 - U) + N(I + 1, J + 1) * U) * V).GetSafeNormal();
}

// All grass of one cell. Settings: ini [Grass] (iMinGrassSize, iGrassDensityEvalSize, iMaxGrassTypesPerTexure) and the setting fTexturePctThreshold:Grass (exe default 0.3).
void GenerateGrass(UNvGameReader& R, const FLandCopy& L, TMap<int64, FGrassBatch>& Out, FGrassStats& St)
{
    float Threshold = NvIniFloat(R, TEXT("Grass"), TEXT("fTexturePctThreshold"), 0.3f);               // src: setting fTexturePctThreshold:Grass, default 0.3 (FalloutNV.exe 0x01017870)
    Threshold = Threshold < 0.f ? 0.f : Threshold; Threshold = Threshold > 1.f ? 0.9f : Threshold;    // src: CalculateGrassParams 0x0053bc10
    const int32 Limit = int32(NvIniFloat(R, TEXT("Grass"), TEXT("iMaxGrassTypesPerTexure"), 2.f));    // src: ini [Grass] iMaxGrassTypesPerTexure (2)
    int32 Eval = int32(NvIniFloat(R, TEXT("Grass"), TEXT("iGrassDensityEvalSize"), 2.f));             // src: ini [Grass] iGrassDensityEvalSize (2); 1, 2, 4, 8 else 2
    if (Eval != 1 && Eval != 2 && Eval != 4 && Eval != 8) Eval = 2;
    const int32 MinSize = FMath::Max(1, int32(NvIniFloat(R, TEXT("Grass"), TEXT("iMinGrassSize"), 80.f)));   // src: ini [Grass] iMinGrassSize (80)
    const float WaveRange = NvIniFloat(R, TEXT("Grass"), TEXT("fWaveOffsetRange"), 1.75f);            // setting fWaveOffsetRange:Grass, exe default 1.75 (0x01028358)
    const double CellX = L.Grid.X * double(NvCellUnits), CellY = L.Grid.Y * double(NvCellUnits);
    constexpr int32 Cap = 16;
    static const int32 Off[9] = {-18, -17, -16, -1, 0, 1, 16, 17, 18};
    for (int32 Q = 0; Q < 4; ++Q)
    {
        auto Def = [&](int32 Idx) { float Sum = 0; if (Idx >= 0 && Idx < 289) for (int32 K = 1; K <= NvLandLayers; ++K) Sum += L.Weight[Q][K][Idx]; return 1.f - Sum; };   // GetDefaultTexturePercent 0x0053a7a0
        for (int32 Sx = Eval; Sx < 16; Sx += 2 * Eval)
            for (int32 Sy = Eval; Sy < 16; Sy += 2 * Eval)
            {
                const int32 Idx = Sy * 17 + Sx; ++St.Chunks;
                struct FSample { TSharedPtr<FGrassType> G; float W[9]; };
                TArray<FSample> Samples;
                auto AddFrom = [&](const TArray<int64>& List, int32 Layer)                           // Layer -1 = the base texture
                {
                    int32 Used = 0;
                    for (int32 K = 0; K < List.Num() && Samples.Num() < Cap && Used <= Limit; ++K)
                    {
                        TSharedPtr<FGrassType> G = GetGrass(R, List[K]); if (!G) continue;
                        ++Used; FSample S; S.G = G; const float Density = G->Density / 100.f; float Sum = 0;
                        for (int32 N = 0; N < 9; ++N)
                        {
                            const float V = Layer < 0 ? Def(Idx + Off[N]) : L.Weight[Q][Layer + 1][Idx + Off[N]];
                            S.W[N] = V > Threshold ? Density : 0.f; Sum += S.W[N];
                        }
                        if (Sum / 9.f < Threshold) for (float& W : S.W) W = 0.f;
                        Samples.Add(S);
                    }
                };
                if (L.Base[Q]) AddFrom(GrassOfLtex(R, L.Base[Q]), -1);                              // a quadrant without a base layer: U_GrassDefault
                for (int32 Ly = 0; Ly < NvLandLayers; ++Ly)
                {
                    if (!L.Layer[Q][Ly]) continue;
                    bool bAny = false; for (int32 N = 0; N < 9; ++N) if (L.Weight[Q][Ly + 1][Idx + Off[N]] > 0.1f) bAny = true;
                    if (bAny) AddFrom(GrassOfLtex(R, L.Layer[Q][Ly]), Ly);
                }
                ++St.Samples;
                const double BaseX = CellX + ((Q % 2) * 16 + Sx) * 128.0 - 256.0, BaseY = CellY + ((Q / 2) * 16 + Sy) * 128.0 - 256.0;   // vertex - 256 (UpdateGrassForCell)
                for (int32 Si = 0; Si < Samples.Num(); ++Si)
                {
                    const FSample& S = Samples[Si]; const FGrassType& G = *S.G;
                    FSplitMix Rng{uint64(L.CellId) * 0x100000001b3ull ^ (uint64(Q) << 40) ^ (uint64(Idx) << 20) ^ (uint64(G.Id) << 3) ^ uint64(Si)};       // U_GrassRng
                    const float MinSlope = float(FMath::Cos(G.MinSlope * 0.017453292)), MaxSlope = float(FMath::Cos(G.MaxSlope * 0.017453292));            // src: GenerateGrassPositions: NiCosQ(angle * 0.017453292)
                    const float FLod = float(Eval << 8);                                              // src: FUN_0057ce60() << 8 (iGrassDensityEvalSize << 8)
                    int32 Steps = G.PositionRange > 0 ? int32(FLod / G.PositionRange) : 0;           // src: (int)(fLodSize / m_fHorizontalSpacing); spacing = GRAS position range
                    const int32 MaxSteps = (Eval << 8) / MinSize; if (Steps > MaxSteps) Steps = MaxSteps;
                    for (int32 I = 0; I < Steps; ++I)
                        for (int32 J = 0; J < Steps; ++J)
                        {
                            double Px = BaseX + I * (FLod / Steps), Py = BaseY + J * (FLod / Steps);
                            float V = J * (3.f / Steps), U = I * (3.f / Steps);
                            const int32 Col = int32(U), Row = int32(V); U -= Col; V -= Row;
                            const float* Gd = S.W; const float D00 = Gd[Row * 3 + Col]; float D10 = 0, D01 = 0, D11 = 0;
                            if (U > 0.01f)
                            {
                                D10 = Col < 2 ? Gd[Row * 3 + Col + 1] : Gd[Row * 3 + Col];
                                if (V > 0.01f) { if (Row < 2) D11 = Col < 2 ? Gd[(Row + 1) * 3 + Col + 1] : Gd[(Row + 1) * 3 + Col]; else D11 = Col < 2 ? Gd[Row * 3 + Col + 1] : Gd[Row * 3 + Col]; }
                            }
                            if (V > 0.01f) D01 = Row < 2 ? Gd[(Row + 1) * 3 + Col] : Gd[Row * 3 + Col];
                            const float Dens = ((1.f - U) * D00 + D10 * U) * (1.f - V) + ((1.f - U) * D01 + D11 * U) * V;
                            const int32 Chance = int32(uint32(double(Dens) * 32768.0));
                            ++St.Candidates;
                            if (!Chance || Rng.Int(0x7fff) >= Chance) { ++St.Rejected[0]; continue; }
                            Px += double(Rng.Neg1To1()) * G.PositionRange; Py += double(Rng.Neg1To1()) * G.PositionRange;
                            Px = FMath::FloorToDouble(Px); Py = FMath::FloorToDouble(Py);
                            const float Z = LandHeightAt(L, Px, Py); const float H = L.WaterHeight; const float Rg = G.UnitsFromWater;
                            bool bSkip = false;
                            switch (G.WaterType)                                                      // src: GenerateGrassPositions switch (iMode); modes 0..5 = GRAS DATA "unit from water type"
                            {
                            case 0: bSkip = H - Rg > Z; break;
                            case 1: bSkip = Z < H || H + Rg < Z; break;
                            case 2: bSkip = H - Rg < Z; break;
                            case 3: bSkip = Z > H || H - Rg > Z; break;
                            case 4: bSkip = H + Rg > Z && H - Rg < Z; break;
                            case 5: bSkip = H + Rg < Z || H - Rg > Z; break;
                            default: break;
                            }
                            if (bSkip) { ++St.Rejected[1]; continue; }
                            const FVector N = LandNormalAt(L, Px, Py);
                            if (N.Z < MaxSlope || N.Z > MinSlope) { ++St.Rejected[2]; continue; }
                            FGrassInst In; In.Pos = FVector(Px, Py, FMath::FloorToDouble(Z));
                            FCrt Rc; Rc.Seed(uint32(int32(Px)) * 73856093u ^ uint32(int32(Py)) * 19349663u);   // PopulateGrassInstances: srand(packed position) per instance (U_GrassInst)
                            const float FRand = float(Rc.Next() / 65534.0 - 1.0);
                            In.Brightness = FMath::Clamp(1.f - G.ColorRange + G.ColorRange * 0.5f * FRand, 0.f, 0.99f);   // luminance 1 (U_GrassSlope)
                            const float FRand2 = float(Rc.Next() / 32767.0 * 2.0 - 1.0);
                            In.Phase = FMath::FloorToFloat(WaveRange * FRand2 * 100.f);
                            FGrassBatch& B = Out.FindOrAdd(G.Id); B.Type = S.G; B.Inst.Add(In);
                        }
                }
            }
    }
}

// what GenerateGrass needs from a built cell (copy of the live cell data) + the land texture ids of the LAND record (read here)
bool MakeLandCopy(UNvGameReader& R, const FNvCellData& D, FLandCopy& L)
{
    if (!D.bLand || D.bInterior || !D.bHasGrid || D.Height.Num() < 33 * 33) return false;
    L.CellId = D.CellId; L.WorldId = D.WorldId; L.Grid = D.Grid; L.Height = D.Height;
    for (int32 Q = 0; Q < 4; ++Q) { L.Weight[Q] = D.Quad[Q].Weight; L.Weight[Q].SetNum(NvLandLayers + 1); for (TArray<float>& W : L.Weight[Q]) if (W.Num() < 289) W.SetNumZeroed(289); }
    TSharedPtr<FNvWorldIndex> Ix = NvGetWorldIndex(R, D.WorldId);
    // port: 0x005471e0 TESObjectCELL_GetWaterHeight full: no water (flag 2) or interior -> DAT_01015f5c; else XCLW, or the worldspace default when XCLW is 3.4028235e38
    //   (both already in D.WaterHeight, NvWorldBuild.cpp), no worldspace -> 0. ponytail: D.bWater is also false when the water form has no visual; split it off if a grass cell ever shows that
    L.WaterHeight = D.bWater ? D.WaterHeight : -3.4028235e38f;   // src: DAT_01015f5c, a float in FalloutNV.exe .rdata (file offset 0xc1495c) = -3.4028235e38
    const int64* LandId = Ix.IsValid() ? Ix->Land.Find(D.CellId) : nullptr; FNvRecord Rec; FString E; FLand Ld;
    if (!LandId || !R.ReadRecord(*LandId, Rec, E) || !NvReadLand(R, Rec, Ld, E)) return false;
    for (const FLandLayer& Ly : Ld.Layers)
    {
        if (Ly.Quadrant >= 4) continue;
        if (Ly.IsBase) L.Base[Ly.Quadrant] = Ly.Texture; else if (Ly.Layer < NvLandLayers) L.Layer[Ly.Quadrant][Ly.Layer] = Ly.Texture;
    }
    return true;
}
} // namespace

// ---------------------------------------------------------------- UE half
#if WITH_EDITOR
namespace
{
template <typename T> T* AddExpr(UMaterial* M, int32 X, int32 Y)
{
    T* E = NewObject<T>(M); E->Material = M; E->MaterialExpressionEditorX = X; E->MaterialExpressionEditorY = Y;
    M->GetExpressionCollection().AddExpression(E); return E;
}
// leaf cards: masked, two sided, each of the 4 points of a card is pushed by UV1 (card-space offset, cm) along the camera's right / up axes (not proven)
UMaterial* MakeLeafParent()
{
    UMaterial* M = NewObject<UMaterial>(GetTransientPackage(), NAME_None, RF_Transient); M->AddToRoot();
    UMaterialEditorOnlyData* Ed = M->GetEditorOnlyData();
    M->TwoSided = true; M->BlendMode = BLEND_Masked; M->OpacityMaskClipValue = 0.5f; M->SetUsageByFlag(MATUSAGE_InstancedStaticMeshes, true);
    auto* UV0 = AddExpr<UMaterialExpressionTextureCoordinate>(M, -900, 0);
    auto* UV1 = AddExpr<UMaterialExpressionTextureCoordinate>(M, -900, 300); UV1->CoordinateIndex = 1;
    auto* Tex = AddExpr<UMaterialExpressionTextureSampleParameter2D>(M, -600, 0);
    Tex->ParameterName = TEXT("Diffuse"); Tex->Texture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture")); Tex->SamplerType = SAMPLERTYPE_Color; Tex->Coordinates.Connect(0, UV0);
    Ed->BaseColor.Connect(0, Tex);
    auto* Thr = AddExpr<UMaterialExpressionScalarParameter>(M, -600, 200); Thr->ParameterName = TEXT("Threshold"); Thr->DefaultValue = 0.5f;
    auto* Sub = AddExpr<UMaterialExpressionSubtract>(M, -300, 150); Sub->A.Connect(4, Tex); Sub->B.Connect(0, Thr);
    auto* Half = AddExpr<UMaterialExpressionAdd>(M, -150, 150); Half->A.Connect(0, Sub); Half->ConstB = 0.5f;
    Ed->OpacityMask.Connect(0, Half);
    auto* Zero = AddExpr<UMaterialExpressionConstant>(M, -600, 400); Zero->R = 0.f;
    auto* Vec = AddExpr<UMaterialExpressionAppendVector>(M, -400, 300); Vec->A.Connect(0, UV1); Vec->B.Connect(0, Zero);
    auto* Xf = AddExpr<UMaterialExpressionTransform>(M, -250, 300); Xf->Input.Connect(0, Vec); Xf->TransformSourceType = TRANSFORMSOURCE_View; Xf->TransformType = TRANSFORM_World;
    Ed->WorldPositionOffset.Connect(0, Xf);
    auto* Rough = AddExpr<UMaterialExpressionConstant>(M, -300, 500); Rough->R = 0.9f; Ed->Roughness.Connect(0, Rough);
    M->PreEditChange(nullptr); M->PostEditChange();
    return M;
}
}
#endif
static UMaterialInterface* LeafParent()
{
#if WITH_EDITOR
    static UMaterial* M = nullptr; if (!M) M = MakeLeafParent(); return M;
#else
    return nullptr;
#endif
}

namespace
{
struct FGroupOut                                                   // one tree type of a cell: where it stands + what to draw
{
    FString Key, Model, Icon; bool bSpt = false; TSharedPtr<FTreeMesh> Tree; TSharedPtr<FNvModel> Nif; TArray<FTransform> Xf;
};
struct FTreeResult { int64 Cell = 0; uint32 Gen = 0; TArray<FGroupOut> Groups; int32 Refs = 0; };
struct FGrassResult { int64 Cell = 0; uint32 Gen = 0; TMap<int64, FGrassBatch> Batches; TMap<int64, TSharedPtr<FNvModel>> Models; FGrassStats Stats; };

struct FPlantsPart : FNvWorldPart
{
    struct FCell { TArray<TWeakObjectPtr<USceneComponent>> Comps; uint32 Gen = 0; int32 Grass = 0; FIntPoint Grid = FIntPoint::ZeroValue; int64 World = 0; };   // Grass: 0 none, 1 pending, 2 done
    TMap<int64, FCell> Cells;
    TMap<FString, UStaticMesh*> Meshes;                            // rooted; key = tree "path|seed" / model path
    TMap<FString, UMaterialInstanceDynamic*> Looks;                // rooted
    TMap<FString, UStaticMesh*> Hits;
    TArray<TPair<int64, TFuture<FTreeResult>>> TreeJobs;
    TArray<TPair<int64, TFuture<FGrassResult>>> GrassJobs;
    TArray<FTreeResult> TreeReady; TArray<FGrassResult> GrassReady;
    uint32 NextGen = 1; double GrassCheckAt = 0; float StartFade = 3500.f, FadeRange = 1000.f; bool bGrassOn = true;

    UMaterialInstanceDynamic* Look(ANvWorld& W, const FNvSection& S)
    {
        const FString Key = S.Key();
        if (UMaterialInstanceDynamic** F = Looks.Find(Key)) return *F;
        UMaterialInterface* Parent = NvMaterialParent(S.bMasked ? ENvLook::Masked : (S.bBlend ? ENvLook::Blend : ENvLook::Opaque), S.bTwoSided);
        UMaterialInstanceDynamic* MI = Parent ? UMaterialInstanceDynamic::Create(Parent, &W) : nullptr;
        if (MI)
        {
            MI->AddToRoot();
            if (UTexture2D* T = S.Diffuse.IsEmpty() ? nullptr : NvLoadTexture(*W.GetReader(), S.Diffuse)) MI->SetTextureParameterValue(TEXT("Diffuse"), T);
            if (UTexture2D* T = S.Normal.IsEmpty() ? nullptr : NvLoadTexture(*W.GetReader(), S.Normal)) { MI->SetTextureParameterValue(TEXT("Normal"), T); MI->SetScalarParameterValue(TEXT("HasNormal"), 1.f); }
            if (S.bMasked) MI->SetScalarParameterValue(TEXT("Threshold"), S.Cutoff);
        }
        Looks.Add(Key, MI); return MI;
    }
    UStaticMesh* MakeMesh(ANvWorld& W, const FString& Name, const FMeshDescription& MD, const TArray<UMaterialInterface*>& Mats, bool bCpu, float BoundsCm = 0.f)
    {
        UStaticMesh* SM = NewObject<UStaticMesh>(&W, MakeUniqueObjectName(&W, UStaticMesh::StaticClass(), *Name), RF_Transient); SM->AddToRoot();
        for (int32 I = 0; I < Mats.Num(); ++I) { const FName N(*FString::Printf(TEXT("S%d"), I)); SM->GetStaticMaterials().Add(FStaticMaterial(Mats[I], N, N)); }
        UStaticMesh::FBuildMeshDescriptionsParams P; P.bFastBuild = true; P.bBuildSimpleCollision = false; P.bAllowCpuAccess = bCpu; P.bMarkPackageDirty = false;
        TArray<const FMeshDescription*> Descs; Descs.Add(&MD);
        SM->BuildFromMeshDescriptions(Descs, P);
        if (BoundsCm > 0.f) { SM->SetPositiveBoundsExtension(FVector(BoundsCm)); SM->SetNegativeBoundsExtension(FVector(BoundsCm)); }
        if (bCpu && SM->GetBodySetup()) { SM->GetBodySetup()->CollisionTraceFlag = CTF_UseComplexAsSimple; SM->GetBodySetup()->bDoubleSidedGeometry = true; }
        return SM;
    }
    UInstancedStaticMeshComponent* Place(ANvWorld& W, FCell& C, UStaticMesh* Mesh, const TArray<FTransform>& Xf, bool bCollide, bool bVisible)
    {
        UInstancedStaticMeshComponent* Ic = NewObject<UInstancedStaticMeshComponent>(&W);
        Ic->SetMobility(EComponentMobility::Static); Ic->SetStaticMesh(Mesh);
        if (bCollide) Ic->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName); else Ic->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Ic->SetupAttachment(W.GetRootComponent()); Ic->SetAbsolute(true, true, true);
        Ic->SetVisibility(bVisible);
        Ic->RegisterComponent(); Ic->AddInstances(Xf, false, true);
        C.Comps.Add(Ic); return Ic;
    }
    UStaticMesh* NifMesh(ANvWorld& W, const TSharedPtr<FNvModel>& M, UStaticMesh** HitOut)
    {
        if (!M.IsValid() || !M->bOk) return nullptr;
        UStaticMesh** F = Meshes.Find(M->Path);
        if (!F && M->Draw)
        {
            TArray<UMaterialInterface*> Mats; for (const FNvSection& S : M->Sections) Mats.Add(Look(W, S));
            const bool bDrawCollides = M->HitTris == 0 && M->HavokNotes > 0;
            UStaticMesh* SM = MakeMesh(W, FPaths::GetBaseFilename(M->Path), *M->Draw, Mats, bDrawCollides);
            Meshes.Add(M->Path, SM); F = Meshes.Find(M->Path); M->Draw.Reset();
            if (M->Hit) { UStaticMesh* H = MakeMesh(W, TEXT("Hit_") + FPaths::GetBaseFilename(M->Path), *M->Hit, {nullptr}, true); Hits.Add(M->Path, H); M->Hit.Reset(); }
        }
        if (HitOut) { UStaticMesh** H = Hits.Find(M->Path); *HitOut = H ? *H : nullptr; }
        return F ? *F : nullptr;
    }
    UStaticMesh* SptMesh(ANvWorld& W, const FGroupOut& G)
    {
        if (UStaticMesh** F = Meshes.Find(G.Key)) return *F;
        if (!G.Tree.IsValid() || !G.Tree->Desc) return nullptr;
        UMaterialInterface* BarkParent = NvMaterialParent(ENvLook::Opaque, false);
        TArray<UMaterialInterface*> Mats;
        FNvSection Bark; Bark.Diffuse = G.Tree->Tree->BarkTexture; Bark.Normal = Bark.Diffuse.Replace(TEXT(".dds"), TEXT("_n.dds"));          // src: ApplyInput: normal map = "_n" before the extension
        Mats.Add(Look(W, Bark));
        if (G.Tree->bLeaves)
        {
            FString LeafTex = NvSptLeafTexture(G.Icon);
            if (LeafTex.IsEmpty() && !G.Tree->Tree->CompositeTexture.IsEmpty()) LeafTex = NvSptLeafTexture(G.Tree->Tree->CompositeTexture);
            UMaterialInterface* Lp = LeafParent(); UMaterialInstanceDynamic* Mi = Lp ? UMaterialInstanceDynamic::Create(Lp, &W) : nullptr;
            if (Mi) { Mi->AddToRoot(); if (UTexture2D* T = LeafTex.IsEmpty() ? nullptr : NvLoadTexture(*W.GetReader(), LeafTex)) Mi->SetTextureParameterValue(TEXT("Diffuse"), T); }
            Mats.Add(Mi);
        }
        (void)BarkParent;
        UStaticMesh* SM = MakeMesh(W, FPaths::GetBaseFilename(G.Model), *G.Tree->Desc, Mats, false, G.Tree->CardHalfCm * 1.5f);
        Meshes.Add(G.Key, SM); return SM;
    }

    void StartTrees(ANvWorld& W, int64 CellId, FCell& C)
    {
        const FNvCellData* D = W.CellData(CellId); if (!D) return;
        UNvGameReader* R = W.GetReader(); const int64 World = D->WorldId; const FIntPoint Grid = D->Grid; const uint32 Gen = C.Gen;
        TreeJobs.Add({CellId, Async(EAsyncExecution::ThreadPool, [R, CellId, World, Grid, Gen]() -> FTreeResult
        {
            FTreeResult Res; Res.Cell = CellId; Res.Gen = Gen;
            TArray<FTreeRef> Refs; ListTreeRefs(*R, CellId, World, false, Grid, Refs); Res.Refs = Refs.Num();
            TMap<FString, int32> At;
            for (const FTreeRef& T : Refs)
            {
                const FString Key = T.Base->bSpt ? FString::Printf(TEXT("%s|%d"), *ModelKey(T.Base->Model), T.Seed) : ModelKey(T.Base->Model);
                int32* I = At.Find(Key);
                if (!I)
                {
                    FGroupOut G; G.Key = Key; G.Model = T.Base->Model; G.Icon = T.Base->Icon; G.bSpt = T.Base->bSpt;
                    if (G.bSpt) G.Tree = GetTreeMesh(*R, T.Base->Model, T.Seed); else G.Nif = NvGetModel(*R, T.Base->Model, true);
                    I = &At.Add(Key, Res.Groups.Add(MoveTemp(G)));
                }
                Res.Groups[*I].Xf.Add(T.Xf);
            }
            return Res;
        })});
    }
    void StartGrass(ANvWorld& W, int64 CellId, FCell& C)
    {
        const FNvCellData* D = W.CellData(CellId); if (!D) return;
        UNvGameReader* R = W.GetReader(); FLandCopy L;
        if (!MakeLandCopy(*R, *D, L)) { C.Grass = 2; return; }
        C.Grass = 1; const uint32 Gen = C.Gen;
        GrassJobs.Add({CellId, Async(EAsyncExecution::ThreadPool, [R, L, CellId, Gen]() -> FGrassResult
        {
            FGrassResult Res; Res.Cell = CellId; Res.Gen = Gen;
            GenerateGrass(*R, L, Res.Batches, Res.Stats);
            for (const TPair<int64, FGrassBatch>& B : Res.Batches) Res.Models.Add(B.Key, B.Value.Type->Model.IsEmpty() ? nullptr : NvGetModel(*R, B.Value.Type->Model, true));
            return Res;
        })});
    }
    void Drop(int64 CellId)
    {
        if (FCell* C = Cells.Find(CellId)) { for (TWeakObjectPtr<USceneComponent>& P : C->Comps) if (P.IsValid()) P->DestroyComponent(); Cells.Remove(CellId); }
        for (int32 I = TreeJobs.Num() - 1; I >= 0; --I) if (TreeJobs[I].Key == CellId) { /* result is dropped by generation when it arrives */ }
    }

    // ---- world part interface
    virtual void Begin(ANvWorld& W) override
    {
        UNvGameReader* R = W.GetReader(); if (!R) return;
        StartFade = NvIniFloat(*R, TEXT("Grass"), TEXT("fGrassStartFadeDistance"), NvIniFloat(*R, TEXT("Grass"), TEXT("fGrassDefaultStartFadeDistance"), 3500.f));   // src: setting fGrassStartFadeDistance:Grass defaults to fGrassDefaultStartFadeDistance (FalloutNV.exe 0x00f82..: fld [setting 0x011ca4cc])
        FadeRange = NvIniFloat(*R, TEXT("Grass"), TEXT("fGrassFadeRange"), 1000.f);                                                                                       // src: ini [Grass] fGrassFadeRange (1000)
        bGrassOn = NvIniFloat(*R, TEXT("Grass"), TEXT("bDrawShaderGrass"), 1.f) != 0.f;                                                                                    // src: ini [Grass] bDrawShaderGrass; UpdateGrass 0x0057d0a0 returns when it is off
    }
    virtual void CellBuilt(ANvWorld& W, int64 CellId) override
    {
        const FNvCellData* D = W.CellData(CellId);
        if (!D || D->bInterior || W.InInterior()) return;
        FCell& C = Cells.FindOrAdd(CellId); C.Gen = NextGen++; C.Grid = D->Grid; C.World = D->WorldId;
        StartTrees(W, CellId, C);
    }
    virtual void CellDropped(ANvWorld& W, int64 CellId) override { Drop(CellId); }
    virtual void Tick(ANvWorld& W, float Dt) override
    {
        const double T0 = FPlatformTime::Seconds();
        for (int32 I = TreeJobs.Num() - 1; I >= 0; --I) if (TreeJobs[I].Value.IsReady()) { TreeReady.Add(TreeJobs[I].Value.Get()); TreeJobs.RemoveAtSwap(I); }
        for (int32 I = GrassJobs.Num() - 1; I >= 0; --I) if (GrassJobs[I].Value.IsReady()) { GrassReady.Add(GrassJobs[I].Value.Get()); GrassJobs.RemoveAtSwap(I); }
        while (!TreeReady.IsEmpty() && FPlatformTime::Seconds() - T0 < 0.004)
        {
            FTreeResult Res = TreeReady.Pop();
            FCell* C = Cells.Find(Res.Cell); if (!C || C->Gen != Res.Gen) continue;
            for (FGroupOut& G : Res.Groups)
            {
                if (G.bSpt) { UStaticMesh* SM = SptMesh(W, G); if (SM) Place(W, *C, SM, G.Xf, false, true); }       // U_TreeCollision: no collision
                else { UStaticMesh* Hit = nullptr; UStaticMesh* SM = NifMesh(W, G.Nif, &Hit); if (SM) Place(W, *C, SM, G.Xf, G.Nif.IsValid() && G.Nif->HitTris == 0 && G.Nif->HavokNotes > 0, true); if (Hit) Place(W, *C, Hit, G.Xf, true, false); }
            }
        }
        while (!GrassReady.IsEmpty() && FPlatformTime::Seconds() - T0 < 0.004)
        {
            FGrassResult Res = GrassReady.Pop();
            FCell* C = Cells.Find(Res.Cell); if (!C || C->Gen != Res.Gen) continue;
            C->Grass = 2;
            for (TPair<int64, FGrassBatch>& B : Res.Batches)
            {
                TSharedPtr<FNvModel>* M = Res.Models.Find(B.Key); UStaticMesh* SM = M ? NifMesh(W, *M, nullptr) : nullptr; if (!SM) continue;
                TArray<FTransform> Xf; for (const FGrassInst& In : B.Value.Inst) Xf.Add(FTransform(FQuat::Identity, NvPosToUE(In.Pos), FVector::OneVector));
                UInstancedStaticMeshComponent* Ic = Place(W, *C, SM, Xf, false, true);
                Ic->SetCullDistances(int32(StartFade * CmPerUnit), int32((StartFade + FadeRange) * CmPerUnit));                                             // src: UpdateGrass: near = fGrassStartFadeDistance, far = near + fGrassFadeRange
            }
        }
        const double Now = FPlatformTime::Seconds();
        if (bGrassOn && Now >= GrassCheckAt && W.GetWorld() && !W.InInterior())
        {
            GrassCheckAt = Now + 0.5;
            APlayerController* PC = W.GetWorld()->GetFirstPlayerController(); FVector Loc; FRotator Rot;
            if (PC)
            {
                PC->GetPlayerViewPoint(Loc, Rot); const FVector G = NvPosFromUE(Loc); const float Far = StartFade + FadeRange;
                for (TPair<int64, FCell>& P : Cells)
                {
                    FCell& C = P.Value;
                    const double X0 = C.Grid.X * double(NvCellUnits), Y0 = C.Grid.Y * double(NvCellUnits);
                    const double Dx = FMath::Max3(X0 - G.X, 0.0, G.X - (X0 + NvCellUnits)), Dy = FMath::Max3(Y0 - G.Y, 0.0, G.Y - (Y0 + NvCellUnits));
                    const double Dist = FMath::Sqrt(Dx * Dx + Dy * Dy);                                                                                             // TESObjectCELL::GetDistanceFromPoint (nearest point of the cell)
                    if (C.Grass == 0 && Dist < Far && GrassJobs.Num() < 2) StartGrass(W, P.Key, C);
                }
            }
        }
    }
    virtual void End(ANvWorld& W) override
    {
        for (TPair<int64, FCell>& P : Cells) for (TWeakObjectPtr<USceneComponent>& C : P.Value.Comps) if (C.IsValid()) C->DestroyComponent();
        Cells.Reset();
        for (TPair<FString, UStaticMesh*>& M : Meshes) if (M.Value) M.Value->RemoveFromRoot();
        for (TPair<FString, UStaticMesh*>& M : Hits) if (M.Value) M.Value->RemoveFromRoot();
        for (TPair<FString, UMaterialInstanceDynamic*>& M : Looks) if (M.Value) M.Value->RemoveFromRoot();
        Meshes.Reset(); Hits.Reset(); Looks.Reset();
    }
};
}
static FNvWorldPartReg GPlantsReg([]() -> TUniquePtr<FNvWorldPart> { return MakeUnique<FPlantsPart>(); });

// ---------------------------------------------------------------- check
namespace
{
bool RunPlantsCheck(UNvGameReader& R, const FString& Params, FString& Report)
{
    bool bPass = true; const double T0 = FPlatformTime::Seconds();
    Report += TEXT("PLANTS CHECK (trees: NvSpeedTree.cpp, grass: NvWorldPlants.cpp)\n\n== A. every .spt in the game ==\n");
    TArray<FString> Files; for (const FString& A : R.ListAssets(TEXT("trees/"))) if (A.EndsWith(TEXT(".spt"))) Files.Add(A);
    Files.Sort();
    int32 Ok = 0; const float Conv = TreeConv(R);
    Report += FString::Printf(TEXT("fTreeSizeConversion = %.2f (GMST in the load order, else the exe default 10.0; setting built at FalloutNV.exe 0x00f8245d)\n"), Conv);
    for (const FString& F : Files)
    {
        TArray<uint8> Bytes; FString Err; FNvSptTree T;
        const bool bRead = R.ReadAsset(F, Bytes, Err) && NvSptParse(Bytes, T, Err);
        if (!bRead) { Report += FString::Printf(TEXT("FAIL %s: %s\n"), *F, *Err); continue; }
        ++Ok; FNvSptMesh M; NvSptGenerate(T, 0, Conv, M);
        int32 Frames = 0; (void)Frames;
        const FVector Ext = M.Bounds.IsValid ? M.Bounds.GetSize() : FVector::ZeroVector;
        const bool bBark = NvTextureExists(R, T.BarkTexture);
        FString Leaves; for (const FNvSptLeaf& L : T.Leaves) Leaves += L.Texture + TEXT(" ");
        Report += FString::Printf(TEXT("OK   %s: %d bytes, %d tokens, size %.0f+-%.0f (x%.0f = %.0f units), seed %d, flare seed %d\n"), *F, Bytes.Num(), T.Tokens, T.Size, T.SizeVariance, Conv, T.Size * Conv, T.Seed, T.FlareSeed);
        Report += FString::Printf(TEXT("       branch levels %d (frond=%d at %d), leaf types %d [%s], leaf uv tables %d, collision objects %d\n"), T.Levels.Num(), T.bFronds, T.FrondLevel, T.Leaves.Num(), *Leaves.TrimEnd(), T.LeafUV.Num(), T.Collision.Num());
        Report += FString::Printf(TEXT("       seed 0: trunk scale %.1f, branches %d (tubes %d), vertices %d, triangles %d, leaf cards %d (buds tried %d, rejected %d), skipped: %s\n"), M.Scale, M.BranchCount, M.TubeCount, M.Pos.Num(), M.Index.Num() / 3, M.Cards.Num(), M.BudsTried, M.BudsRejected, M.Skipped.IsEmpty() ? TEXT("-") : *M.Skipped);
        Report += FString::Printf(TEXT("       bounds (game units) %.0f x %.0f wide, %.0f tall = %.1f m tall; bark texture %s (%s)\n"), Ext.X, Ext.Y, Ext.Z, Ext.Z * 1.42875 / 100.0, *T.BarkTexture, bBark ? TEXT("found") : TEXT("MISSING"));
    }
    const float Pct = Files.IsEmpty() ? 0.f : 100.f * Ok / Files.Num();
    Report += FString::Printf(TEXT("parsed %d of %d .spt files (%.0f%%)\n"), Ok, Files.Num(), Pct);
    if (Files.IsEmpty() || Pct < 95.f) { bPass = false; Report += TEXT("FAIL: fewer than 95% of the .spt files parsed\n"); }

    Report += TEXT("\n== TREE records (model, leaf icon) ==\n");
    int32 Spt = 0, NifN = 0, Icons = 0, IconMiss = 0;
    for (const int64 Id : R.ListRecords(TEXT("TREE")))
    {
        TSharedPtr<FBase> B = GetBase(R, Id); if (!B->bOk) continue;
        const FString Leaf = NvSptLeafTexture(B->Icon); const bool bF = Leaf.IsEmpty() || NvTextureExists(R, Leaf);
        (B->bSpt ? Spt : NifN)++; if (!B->Icon.IsEmpty()) { ++Icons; if (!bF) ++IconMiss; }
        Report += FString::Printf(TEXT("  %s %s  model %s  icon %s %s  seeds %d\n"), *FString::Printf(TEXT("%08X"), uint32(Id)), *B->Edid, *B->Model, *B->Icon, Leaf.IsEmpty() ? TEXT("-") : (bF ? TEXT("found") : TEXT("MISSING")), B->Seeds.Num());
    }
    Report += FString::Printf(TEXT("TREE records: %d with a .spt model, %d with a .nif model; leaf icons %d, missing %d\n"), Spt, NifN, Icons, IconMiss);

    Report += TEXT("\n== B. Goodsprings, 5 x 5 cells (grid -18,0, world WastelandNV) ==\n");
    int64 World = 0; for (const int64 Id : R.ListRecords(TEXT("WRLD"))) { FNvRecord Rec; FString E; if (R.ReadRecord(Id, Rec, E) && Rec.EditorId == TEXT("WastelandNV")) World = Id; }
    TSharedPtr<FNvWorldIndex> Ix = World ? NvGetWorldIndex(R, World) : nullptr;
    if (!Ix.IsValid()) { Report += TEXT("FAIL: world WastelandNV not found\n"); bPass = false; }
    else
    {
        TMap<FString, int32> PerBase; int32 CellsRead = 0, TreeRefs = 0; int64 GsCell = 0;
        if (const int64* C = Ix->Cells.Find(FIntPoint(-18, 0))) { GsCell = *C; FNvRecord Rec; FString E; if (R.ReadRecord(GsCell, Rec, E)) Report += FString::Printf(TEXT("cell (-18,0) = %08X editor id %s\n"), uint32(GsCell), *Rec.EditorId); }
        Report += FString::Printf(TEXT("water default height %.0f\n"), Ix->DefaultWaterHeight);
        TMap<int64, int64> GrassTotals; TMap<int64, FString> GrassNames; int32 Instances = 0, CellsGrass = 0; FGrassStats Sum; bool bDet = true;
        for (int32 Dx = -2; Dx <= 2; ++Dx)
            for (int32 Dy = -2; Dy <= 2; ++Dy)
            {
                const FIntPoint G(-18 + Dx, Dy); const int64* Cp = Ix->Cells.Find(G); if (!Cp) { Report += FString::Printf(TEXT("cell (%d,%d): none\n"), G.X, G.Y); continue; }
                ++CellsRead;
                TArray<FTreeRef> Refs; ListTreeRefs(R, *Cp, World, false, G, Refs); TreeRefs += Refs.Num();
                FString Types; TMap<FString, int32> Here; for (const FTreeRef& T : Refs) { ++PerBase.FindOrAdd(T.Base->Edid); ++Here.FindOrAdd(T.Base->Edid); }
                for (const TPair<FString, int32>& P : Here) Types += FString::Printf(TEXT("%s x%d "), *P.Key, P.Value);
                FNvCellData CD; FLandCopy L;
                if (!NvBuildCellData(R, *Cp, CD) || !MakeLandCopy(R, CD, L)) { Report += FString::Printf(TEXT("cell (%d,%d): trees %d [%s]; no land\n"), G.X, G.Y, Refs.Num(), *Types.TrimEnd()); continue; }
                TMap<int64, FGrassBatch> A, B2; FGrassStats S1, S2; GenerateGrass(R, L, A, S1); GenerateGrass(R, L, B2, S2);
                bool bSame = A.Num() == B2.Num();
                FString GrassTxt; int32 CellInst = 0;
                for (TPair<int64, FGrassBatch>& P : A)
                {
                    FGrassBatch* O = B2.Find(P.Key); CellInst += P.Value.Inst.Num();
                    if (!O || O->Inst.Num() != P.Value.Inst.Num()) bSame = false;
                    else for (int32 K = 0; K < FMath::Min(5, P.Value.Inst.Num()); ++K) if (!P.Value.Inst[K].Pos.Equals(O->Inst[K].Pos, 0.0)) bSame = false;
                    GrassTotals.FindOrAdd(P.Key) += P.Value.Inst.Num(); GrassNames.Add(P.Key, P.Value.Type->Edid);
                    GrassTxt += FString::Printf(TEXT("%s x%d "), *P.Value.Type->Edid, P.Value.Inst.Num());
                }
                bDet &= bSame; Instances += CellInst; ++CellsGrass; Sum.Chunks += S1.Chunks; Sum.Samples += S1.Samples; Sum.Candidates += S1.Candidates; for (int32 K = 0; K < 3; ++K) Sum.Rejected[K] += S1.Rejected[K];
                Report += FString::Printf(TEXT("cell (%d,%d): trees %d [%s]; grass %d [%s]; run twice: %s\n"), G.X, G.Y, Refs.Num(), *Types.TrimEnd(), CellInst, *GrassTxt.TrimEnd(), bSame ? TEXT("identical") : TEXT("DIFFERENT"));
                if (CellsGrass == 1 || (G.X == -18 && G.Y == 0))
                    for (TPair<int64, FGrassBatch>& P : A) for (int32 K = 0; K < FMath::Min(5, P.Value.Inst.Num()); ++K) Report += FString::Printf(TEXT("    %s #%d at (%.0f, %.0f, %.0f) brightness %.2f phase %.0f\n"), *P.Value.Type->Edid, K, P.Value.Inst[K].Pos.X, P.Value.Inst[K].Pos.Y, P.Value.Inst[K].Pos.Z, P.Value.Inst[K].Brightness, P.Value.Inst[K].Phase);
            }
        Report += TEXT("TREE references placed per tree type: ");
        for (const TPair<FString, int32>& P : PerBase) Report += FString::Printf(TEXT("%s x%d  "), *P.Key, P.Value);
        Report += FString::Printf(TEXT("\ncells read %d, TREE refs %d, cells with land %d, grass instances %d; chunks %d, samples %d, candidates %d (rejected: density %d, water %d, slope %d)\n"), CellsRead, TreeRefs, CellsGrass, Instances, Sum.Chunks, Sum.Samples, Sum.Candidates, Sum.Rejected[0], Sum.Rejected[1], Sum.Rejected[2]);
        Report += TEXT("grass instances per GRAS type: ");
        for (const TPair<int64, int64>& P : GrassTotals) Report += FString::Printf(TEXT("%s x%lld  "), *GrassNames[P.Key], P.Value);
        Report += FString::Printf(TEXT("\ndeterministic (counts and first 5 positions identical on a second run): %s\n"), bDet ? TEXT("yes") : TEXT("NO"));
        if (!bDet || CellsRead == 0) bPass = false;
    }

    Report += TEXT("\n== C. SOURCES ==\n");
    Report += TEXT("spt token stream: .spt v2 reader following SpeedTreeRT's loader as shown in fnv_decomp (NvSpeedTree.cpp, all sections)\n");
    Report += TEXT("spline: text reader kept from the earlier port, own cubic Bezier 256-bin sampler; deterministic SplitMix64 PRNG\n");
    Report += TEXT("geometry: Nukacola's own procedural tree builder (parallel-transport tube branches + phyllotaxis child limbs + leaf card clusters)\n");
    Report += TEXT("wrapper: bark = Textures\\Trees\\Branches\\<spt name>.dds (+ _n normal), leaves = Textures\\Trees\\Leaves\\<TREE icon>, tree size x fTreeSizeConversion, model path Trees\\<MODL>, leaf card size = center * leaf size fraction\n");
    Report += TEXT("grass: CalculateGrassParams 0x0053bc10 (9-point density grid per sample, threshold, types per texture), UpdateGrassForCell 0x0057d4f0 (sample points, key = vertex - 256), GenerateGrassPositions 0x0057de00 (steps = chunk / position range, min size, density roll, water modes, slope), PopulateGrassInstances 0x00b62de0 (per-instance srand + brightness + wave), UpdateGrass 0x0057d0a0 (fade distances); GRAS layout TESGrass 0x00509f80 ff.; settings from FalloutNV.exe: fTexturePctThreshold:Grass 0.3, iMaxGrassTypesPerTexure 2, iGrassDensityEvalSize 2, iMinGrassSize 80 (ini), fWaveOffsetRange:Grass 1.75, fGrassStartFadeDistance:Grass = fGrassDefaultStartFadeDistance (ini 3500), fGrassFadeRange 1000\n");
    Report += TEXT("not proven (see -Check Unproven, area Trees and Plants): grass random stream, per-instance yaw/size/tint/wave, region grass, default-texture grass, slope tangent flags, tree shape (U_SptCleanRoom), tree collision, wind, leaf alpha value\n");
    Report += FString::Printf(TEXT("\nseconds %.1f\nNEW VEGAS CHECK Plants %s\n"), FPlatformTime::Seconds() - T0, bPass ? TEXT("PASS") : TEXT("FAIL"));
    return bPass;
}
}
static FNvCheck GPlantsCheck(TEXT("Plants"), &RunPlantsCheck);
