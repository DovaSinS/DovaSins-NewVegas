// NvWorldLod.cpp: distant LOD of the New Vegas world (far land, far objects, LOD water) as a world part, plus the headless "Lod" check.
// Ported from the game's Distant Terrain System: bgsterrainmanager.cpp (settings file, update), bgsterrainnode.cpp (quad tree, split / load tests, per-cell hide),
// bgsterrainchunk.cpp (terrain file names), bgsdistantobjectblock.cpp (object block file names, regular / high), tesworldspace.cpp (parent use flags).
// Layout: data half first (no UObjects: settings, names, the tree walk, nif -> shapes -> mesh description, runs on workers and in the check), then the UE half (FLodPart).
// Game positions stay in game units until they become UE cm (x, -y, z) * NvUnitCm.
#include "NvWorld.h"
#include "NifFile.h"
#include "NewVegasBinary.h"
#include "StaticMeshAttributes.h"
#include "Async/Async.h"
#include "Async/ParallelFor.h"
#include "Engine/World.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Components/StaticMeshComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "HAL/PlatformTime.h"
#include "Misc/ScopeLock.h"
#include "Misc/Paths.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "UObject/StrongObjectPtr.h"

DEFINE_LOG_CATEGORY_STATIC(LogNvLod, Log, All);
using namespace NvForms;

// ---------------------------------------------------------------- the no-guessing list for this area
static FNvUnproven U_LodSettingLink(TEXT("Lod"), TEXT("which ini key each load distance is (settings at 0x011d877c / 0x011d8724 / 0x011d8788)"), TEXT("ShouldLoadBlock 0x006fe620, ShouldLoadBlockLowPriority 0x006fe6d0, ShouldLoadTrees 0x006fe780 compare against three setting objects the decompile does not name. Linked by the functions' names to ini [TerrainManager] fBlockLoadDistance, fDefaultBlockLoadDistanceLow, fDefaultTreeLoadDistance (the Low / High variants of the last two are graphics-level choices: Default used)"));
static FNvUnproven U_LodForced(TEXT("Lod"), TEXT("ShouldSplit 'forced' test (0x006fe550) and the immediate-update flag"), TEXT("searched: index (BGSTerrainManager IsForced: no body); IsForced() has no body in the decompile (BGSTerrainManager bNeedsImmediateUpdate is set on cell loads / teleports): not applied, the split follows the distance only"));
static FNvUnproven U_LodMorph(TEXT("Lod"), TEXT("morph / fade between LOD levels (ini fBlockMorphDistanceMult 0.70, fade parameters in BGSTerrainNode 0x006ff3f0)"), TEXT("todo: 0x00b791f0 ShadowLightShader_SetupGeometryConstants_LODLandParams mode 254 .x (the property's geomorph value) feeds SLS2002.vso landlod.v.hlsl GEOMORPH: z = lerp(morph z (texcoord1.x), z, x); the fade is SLS2003.pso (LODParentTex lerp by LODTexParams.w). Not ported yet: a level change pops"));
static FNvUnproven U_LodShader(TEXT("Lod"), TEXT("LOD land shading: ini [LOD] fLODLandDropAmount 230, fLODNormalTextureBlend 0.5, iLODTextureTiling 2, iLODTextureSizePow2 8, fLODMultLandscape"), TEXT("todo: SLS2003.pso landlod.p.hlsl LODLANDNOISE (colour x (noise x 0.8 + 0.55), LODLandNoise s7 at uv x 1.75) and the parent texture blend (LODParentTex / LODParentNormals, LODTexParams c31). fLODLandDropAmount is ported (LoadedBox, ENvLook::LodLand); the other [LOD] keys have no reader in the decompile. Now: the nif's own diffuse + normal at full strength"));
static FNvUnproven U_LodHole(TEXT("Lod"), TEXT("terrain LOD water under the loaded cells: which triangles to cut"), TEXT("proven for object blocks: UpdateBlockVisibility 0x006fee90 hides the segment of every cell the game has buffered (TES::IsCellBuffered) when the block intersects the loaded range (0x006fede0); their segment tables are read (16 per block, check counts them). Terrain land is not cut: its shader drops it (SLS2002.vso LODLANDCLIP, ported: LoadedBox). The terrain water shapes carry no segment table and use the water shader (no LODLANDCLIP): not traced. Here a water triangle is cut when all three corners lie in loaded cells (slivers may overlap)"));
static FNvUnproven U_LodTrees(TEXT("Lod"), TEXT("tree LOD (BGSDistantTreeBlock: Trees\\*.DTL, TreeTypes.lst, billboard atlas TreeDeadLOD / TreeSwampLOD .dds)"), TEXT("file names proven (bgsdistanttreeblock.cpp 361, 1159, 1167); the game's archives hold no TreeTypes.lst and no .dtl for any worldspace (searched every .bsa), so there is nothing to draw and no format to port"));
static FNvUnproven U_LodTreeGate(TEXT("Lod"), TEXT("tree LOD gate and level (0x011d8680 setting, TerrainTreeLevel)"), TEXT("not traced; nothing to gate (no tree data)"));
static FNvUnproven U_LodKeep(TEXT("Lod"), TEXT("bKeepLowDetailTerrain (persistent coarsest chunk kept loaded under split nodes)"), TEXT("todo: 0x006fd210 BGSTerrainNode::BGSTerrainNode: bgsterrainnode.cpp 0x006fd210 reads GMST bKeepLowDetailTerrain; its value is not in the ini. It only keeps a coarse chunk in memory (culled when the children are solid): no visible effect, not built"));
static FNvUnproven U_LodGates(TEXT("Lod"), TEXT("[LOD] bDisplayLODLand / bDisplayLODBuildings, [TerrainManager] bUseNewTerrainSystem / bUseDistantObjectBlocks as the three gates in Update 0x006fca90 (0x011d86ac, 0x011d869c, 0x011d8680)"), TEXT("gate settings are unnamed in the decompile. Used by name: bUseNewTerrainSystem = terrain, bUseDistantObjectBlocks = object blocks (both 1 in Fallout_default.ini); the [LOD] bDisplay* keys have no reader found and are ignored"));
static FNvUnproven U_LodHigh(TEXT("Lod"), TEXT("object block when the High file is missing"), TEXT("searched: index (0x006f6540 BGSDistantObjectBlock_SwitchToHigh has no fallback file); far blocks (outside fDefaultBlockLoadDistanceLow) switch to the Level%i.High file (BGSDistantObjectBlock_SwitchToHigh 0x006f6540: BuildLODBlockFilePath, no existence test); the game's WastelandNV has only 6 High files, so far blocks without one show nothing here (the code shows no fallback)"));
static FNvUnproven U_LodWater(TEXT("Lod"), TEXT("LOD water look (colour, reflection, waves) and which of the two water shapes"), TEXT("proven: the nif's shapes without a shader are the water references (\"Water LOD\", \"Water LOD w/ refl.\": UpdateTerrainLODNames 0x006fc020) and CreateWaterReference 0x004e4c80 puts NAM4 (GetLODWaterType 0x005860c0 is NAM3) into the water system's plane only (reflection / clip), not into the geometry: the polygons are drawn as stored (flat polygons at their own heights, -2300 = NAM4 in WastelandNV). The water shader is HLSL: UE side flat translucent surface in the NAM3 WATR shallow colour, opacity = WATR opacity / 255; the non-reflecting shape is drawn, the reflecting one only when it is the only one with geometry. The default LOD water form 0x011ca53c has no known id: no water when NAM3 is unset"));
static FNvUnproven U_LodFog(TEXT("Lod"), TEXT("fog far / far plane while the terrain manager is on"), TEXT("searched: index; searched the decompile for the manager's effect on the fog far clamp (sky.cpp / UpdateFog): nothing found. The world file must pick the far plane itself (UE infinite far plane: the 128 x 128 cell WastelandNV LOD reaches 524288 units)"));

namespace
{
constexpr float CellU = float(NvCellUnits);

// ---------------------------------------------------------------- settings (BGSTerrainManager::BGSTerrainManager 0x006fc490)
struct FLodSettings
{
    bool bOk = false; FString World;                     // World: the name in the file paths (the LOD worldspace's editor id, lower case)
    uint32 MinLevel = 0, MaxLevel = 0, Stride = 0, LodLevel = 0;   // file order: smallest node (stops splitting), largest node with geometry, root size in cells, object block level
    int32 MinX = 0, MinY = 0, MaxX = 0, MaxY = 0;        // cells
};

struct FLodTuning { float SplitMult = 0.75f, BlockLoad = 125000.f, BlockLoadLow = 50000.f, Drop = 230.f; bool bTerrain = true, bObjects = true; };

FLodTuning ReadTuning(UNvGameReader& R)
{
    FLodTuning T;                                        // fallbacks = Fallout_default.ini [TerrainManager]
    T.SplitMult = NvIniFloat(R, TEXT("TerrainManager"), TEXT("fSplitDistanceMult"), 0.75f);
    T.BlockLoad = NvIniFloat(R, TEXT("TerrainManager"), TEXT("fBlockLoadDistance"), 125000.f);
    T.BlockLoadLow = NvIniFloat(R, TEXT("TerrainManager"), TEXT("fDefaultBlockLoadDistanceLow"), 50000.f);
    T.bTerrain = NvIniFloat(R, TEXT("TerrainManager"), TEXT("bUseNewTerrainSystem"), 1.f) > 0.5f;
    T.bObjects = NvIniFloat(R, TEXT("TerrainManager"), TEXT("bUseDistantObjectBlocks"), 1.f) > 0.5f;
    T.Drop = NvIniFloat(R, TEXT("LOD"), TEXT("fLODLandDropAmount"), 230.f);   // src: RenderSystem::TESMain_InitSceneGraph 0x0086d590 copies setting 0x011dedc8 "fLODLandDropAmount:LOD" (exe default 230.0) into LODLandParams.y (0x00b791f0 mode 254)
    return T;
}

// Data\LODSettings\<world>.DLODSettings: u32 x3 (min level, max level, stride), i16 x4 (min x, min y, max x, max y), u32 (object block level); 24 bytes (measured on every file, 0x006fc490 read order)
bool ReadSettings(UNvGameReader& R, const FString& World, FLodSettings& Out)
{
    Out = FLodSettings(); Out.World = World.ToLower();
    TArray<uint8> B; FString E;
    if (Out.World.IsEmpty() || !R.ReadAsset(TEXT("lodsettings/") + Out.World + TEXT(".dlodsettings"), B, E) || B.Num() < 24) return false;
    const uint8* P = B.GetData();
    Out.MinLevel = NvRead::U32(P); Out.MaxLevel = NvRead::U32(P + 4); Out.Stride = NvRead::U32(P + 8);
    Out.MinX = int16(NvRead::U16(P + 12)); Out.MinY = int16(NvRead::U16(P + 14)); Out.MaxX = int16(NvRead::U16(P + 16)); Out.MaxY = int16(NvRead::U16(P + 18));
    Out.LodLevel = NvRead::U32(P + 20);
    Out.bOk = Out.MinLevel > 0 && Out.MaxLevel >= Out.MinLevel && Out.Stride >= Out.MaxLevel;
    return Out.bOk;
}

// The worldspace whose LOD this world shows: the parent while the "use LOD data" flag (PNAM bit 1) is set (TESWorldSpace::GetWorldTerrainManager 0x00586170, GetParentWorld 0x00586390).
FString LodWorldName(UNvGameReader& R, int64 WorldId, int64* OutWorldId = nullptr, FWorldspace* OutSpace = nullptr)
{
    int64 Id = WorldId; FString Name;
    for (int32 Hop = 0; Hop < 8 && Id; ++Hop)
    {
        FNvRecord Rec; FString E; FWorldspace W;
        if (!R.ReadRecord(Id, Rec, E) || !NvReadWorldspace(R, Rec, W, E)) break;
        Name = W.EditorId;
        if (OutWorldId) *OutWorldId = Id;
        if (OutSpace) *OutSpace = W;
        if (W.HasParent && W.Parent && (W.ParentFlags & 2)) { Id = W.Parent; continue; }
        break;
    }
    return Name;
}

// ---------------------------------------------------------------- names (bgsterrainchunk.cpp 0x006faad0, bgsdistantobjectblock.cpp 0x006f55f0 / 0x006f5640); the archives list them lower case
FString TerrainPath(const FString& W, int32 L, int32 X, int32 Y) { return FString::Printf(TEXT("meshes/landscape/lod/%s/%s.level%d.x%d.y%d.nif"), *W, *W, L, X, Y); }
FString ObjectPath(const FString& W, int32 L, int32 X, int32 Y, bool bHigh)
{
    return bHigh ? FString::Printf(TEXT("meshes/landscape/lod/%s/blocks/%s.level%d.high.x%d.y%d.nif"), *W, *W, L, X, Y) : FString::Printf(TEXT("meshes/landscape/lod/%s/blocks/%s.level%d.x%d.y%d.nif"), *W, *W, L, X, Y);
}

// ---------------------------------------------------------------- the tree (BGSTerrainNode 0x006fd210, UpdateTerrainNode 0x006fdaa0, UpdateBlock 0x006fdfc0)
struct FLodPick { int32 Level = 0, X = 0, Y = 0; bool bObject = false, bHigh = false; float Dist = 0; };

// ComputeDistanceSquaredToRect 0x006fe830: distance from the point to the square of side Side whose centre is (CX, CY); 0 inside
float GapDistance(float CX, float CY, float Side, float PX, float PY)
{
    const float MinX = CX - Side * 0.5f, MinY = CY - Side * 0.5f;
    const float GX = PX < MinX ? MinX - PX : (PX > MinX + Side ? PX - (MinX + Side) : 0.f);
    const float GY = PY < MinY ? MinY - PY : (PY > MinY + Side ? PY - (MinY + Side) : 0.f);
    return FMath::Sqrt(GX * GX + GY * GY);                // src: ConvertDoubleResult 0x004019d0 -> FUN_00ec6054, the square root (speedtree branch.cpp:233 uses it as 1 / sqrt)
}

void WalkTerrain(const FLodSettings& S, const FLodTuning& T, int32 Level, int32 X, int32 Y, float PX, float PY, TArray<FLodPick>& Out)
{
    const float Side = Level * CellU, CX = X * CellU + Side * 0.5f, CY = Y * CellU + Side * 0.5f;
    const float Radius = Side * 0.5f * 1.41421356f;         // node radius = centre to corner (0x006fd210)
    const bool bHasChildren = uint32(Level) > S.MinLevel;
    const float Split = bHasChildren ? Radius * T.SplitMult : 0.f;   // m_fSplitDistance = radius * fSplitDistanceMult
    const float D = GapDistance(CX, CY, Side, PX, PY);
    const bool bGeometry = uint32(Level) <= S.MaxLevel;   // m_bWithinMaximumLevel
    const bool bSplit = bHasChildren && (!bGeometry || D < Split);   // 0x006fdaa0: no geometry at this size, or ShouldSplit 0x006fe550 (not at the smallest size)
    if (bSplit)
    {
        const int32 H = Level >> 1;
        const int32 Cx[4] = {X, X, X + H, X + H}, Cy[4] = {Y, Y + H, Y, Y + H};   // child order of 0x006fd210
        for (int32 K = 0; K < 4; ++K) WalkTerrain(S, T, H, Cx[K], Cy[K], PX, PY, Out);
    }
    else if (bGeometry) { FLodPick P; P.Level = Level; P.X = X; P.Y = Y; P.Dist = D; Out.Add(P); }
}

void WalkObjects(const FLodSettings& S, const FLodTuning& T, int32 Level, int32 X, int32 Y, float PX, float PY, TArray<FLodPick>& Out)
{
    if (uint32(Level) == S.LodLevel)
    {
        const float Side = Level * CellU, D = GapDistance(X * CellU + Side * 0.5f, Y * CellU + Side * 0.5f, Side, PX, PY);
        if (D < T.BlockLoad) { FLodPick P; P.Level = Level; P.X = X; P.Y = Y; P.bObject = true; P.bHigh = !(D < T.BlockLoadLow); P.Dist = D; Out.Add(P); }   // 0x006fe620; near = 0x006fe6d0, far -> High (0x006f6540)
    }
    else if (uint32(Level) > S.LodLevel && uint32(Level) > S.MinLevel)
    {
        const int32 H = Level >> 1;
        const int32 Cx[4] = {X, X, X + H, X + H}, Cy[4] = {Y, Y + H, Y, Y + H};
        for (int32 K = 0; K < 4; ++K) WalkObjects(S, T, H, Cx[K], Cy[K], PX, PY, Out);
    }
}

void SelectAll(const FLodSettings& S, const FLodTuning& T, float PX, float PY, TArray<FLodPick>& Out)
{
    if (T.bTerrain) WalkTerrain(S, T, int32(S.Stride), S.MinX, S.MinY, PX, PY, Out);
    if (T.bObjects) WalkObjects(S, T, int32(S.Stride), S.MinX, S.MinY, PX, PY, Out);
}

// The hole: cells the game has loaded (IsCellBuffered) inside the block. Block must intersect the loaded range (0x006fede0, bounds inclusive).
bool IntersectsLoaded(const FLodPick& P, FIntPoint Centre, int32 N)
{
    const int32 X = Centre.X - (N >> 1), Y = Centre.Y - (N >> 1);
    return X + N >= P.X && X <= P.X + P.Level && Y + N >= P.Y && Y <= P.Y + P.Level;
}

// ---------------------------------------------------------------- one nif -> shapes
struct FLodShape
{
    FString Name, Type, Diffuse, Normal; bool bShader = false, bDraw = true, bMasked = false, bBlend = false, bTwoSided = false, bColors = false; float Cutoff = 0.f;
    TArray<FVector3f> Pos, Nrm; TArray<FVector2f> UV; TArray<FColor> Col; TArray<uint32> Idx;   // game space (terrain land shifted to its block, see LoadSource)
    TArray<FIntPoint> TriCell;                       // object blocks: the cell of each triangle's segment (empty = by position)
    int32 Tris() const { return Idx.Num() / 3; }
};
struct FSegment { uint32 First = 0, Tris = 0; };
struct FLodSource
{
    bool bOk = false; FString Path, Error; TArray<FLodShape> Shapes; int32 Tris = 0, Verts = 0;
    FBox2D Aabb = FBox2D(EForceInit::ForceInit); int32 SegTables = 0, SegUsed = 0;   // the nif's BSMultiBoundAABB (world space, xy); segment tables read / applied
};
}

// A header walk (NIF 20.2.0.7, bsver 34): block types, sizes. Reads the BSMultiBoundAABB (centre xyz, half extents xyz) and every BSSegmentedTriShape's segment table
// (at the end of its block: u32 count, then count x (u8 flags, u32 first index, u32 triangle count); measured on the object blocks).
static bool ReadNifExtras(const TArray<uint8>& B, TArray<TArray<FSegment>>& Out, FBox2D& Aabb)
{
    auto Rd = [&](int64 P, int32 N) -> uint32 { uint32 V = 0; if (P >= 0 && P + N <= B.Num()) FMemory::Memcpy(&V, B.GetData() + P, N); return V; };
    int64 P = B.Find(10); if (P < 0) return false; ++P;
    P += 4 + 1 + 4;                                                         // version, endian, user version
    const uint32 NumBlocks = Rd(P, 4); P += 4;
    P += 4;                                                                 // bs version
    for (int32 K = 0; K < 3; ++K) { if (P >= B.Num()) return false; P += 1 + B[P]; }
    const uint32 NumTypes = Rd(P, 2); P += 2;
    TArray<FString> Types;
    for (uint32 K = 0; K < NumTypes; ++K) { const uint32 L = Rd(P, 4); P += 4; if (P + L > B.Num()) return false; Types.Add(FString::ConstructFromPtrSize(reinterpret_cast<const ANSICHAR*>(B.GetData() + P), L)); P += L; }
    TArray<uint16> Ti; for (uint32 K = 0; K < NumBlocks; ++K) { Ti.Add(uint16(Rd(P, 2))); P += 2; }
    TArray<uint32> Sz; for (uint32 K = 0; K < NumBlocks; ++K) { Sz.Add(Rd(P, 4)); P += 4; }
    const uint32 NumStrings = Rd(P, 4); P += 8;
    for (uint32 K = 0; K < NumStrings; ++K) { const uint32 L = Rd(P, 4); P += 4 + L; }
    P += 4 + 4 * int64(Rd(P, 4));                                           // groups
    for (uint32 K = 0; K < NumBlocks; ++K)
    {
        const FString Ty = Ti[K] < uint32(Types.Num()) ? Types[Ti[K]] : FString();
        if (Ty == TEXT("BSSegmentedTriShape"))
        {
            TArray<FSegment>& Seg = Out.AddDefaulted_GetRef();
            for (uint32 N = 1; N < 1100; ++N)                               // the table ends the block: find the count that fits
            {
                const int64 At = P + Sz[K] - int64(N) * 9 - 4;
                if (At >= P && Rd(At, 4) == N) { for (uint32 J = 0; J < N; ++J) { FSegment G; G.First = Rd(At + 4 + J * 9 + 1, 4); G.Tris = Rd(At + 4 + J * 9 + 5, 4); Seg.Add(G); } break; }
            }
        }
        else if (Ty == TEXT("BSMultiBoundAABB") && Sz[K] >= 24)
        {
            float V[6]; FMemory::Memcpy(V, B.GetData() + P, 24);
            Aabb = FBox2D(FVector2D(V[0] - V[3], V[1] - V[4]), FVector2D(V[0] + V[3], V[1] + V[4]));
        }
        P += Sz[K];
    }
    return true;
}

namespace
{
// Pick = which block this file is. Terrain blocks: the land shape's points are local to the block corner (0 .. size, measured: the nif's own BSMultiBoundAABB is world space and equals them + the corner,
// the check prints the match), so the land is moved by (X * 4096, Y * 4096); shapes without a shader (the LOD water) carry the corner in their own node and stay. Object blocks are world space already.
// Water: of the shader-less shapes (file order: "Water LOD", "Water LOD w/ refl." 0x006fc020) the first one with real geometry is drawn.
TSharedPtr<FLodSource> LoadSource(UNvGameReader& R, const FString& Path, const FLodPick& Pick)
{
    TSharedPtr<FLodSource> S = MakeShared<FLodSource>(); S->Path = Path;
    TArray<uint8> B; FString E;
    if (!R.ReadAsset(Path, B, E)) { S->Error = TEXT("not found"); return S; }
    FNif Nif;
    if (!Nif.Parse(B, E)) { S->Error = TEXT("parse: ") + E; return S; }
    for (const FNifShape& N : Nif.Shapes)
    {
        if (N.Pos.IsEmpty() || N.Index.Num() < 3 || N.SkyType >= 0) continue;
        FLodShape& L = S->Shapes.AddDefaulted_GetRef();
        L.Name = N.Name; L.Type = N.Type; L.bShader = !N.Shader.IsEmpty();
        if (N.Textures.Num() > 0) L.Diffuse = NvTexturePath(N.Textures[0]);
        if (N.Textures.Num() > 1) L.Normal = NvTexturePath(N.Textures[1]);
        L.bMasked = N.bAlpha && (N.AlphaFlags & 0x200); L.bBlend = N.bAlpha && !L.bMasked && (N.AlphaFlags & 0x1); L.Cutoff = L.bMasked ? (N.AlphaThreshold + 0.5f) / 255.f : 0.f;   // as NvWorldBuild EmitShape
        L.bTwoSided = N.bTwoSided;
        L.bColors = N.Color.Num() == N.Pos.Num() && (N.Flags2 & (1u << 5));
        L.Pos = N.Pos; L.Nrm = N.Normal; L.UV = N.UV; L.Col = N.Color; L.Idx = N.Index;
        if (!Pick.bObject && L.bShader) for (FVector3f& P : L.Pos) { P.X += Pick.X * CellU; P.Y += Pick.Y * CellU; }
        S->Tris += L.Tris(); S->Verts += L.Pos.Num();
    }
    bool bWaterTaken = false;
    for (FLodShape& L : S->Shapes) if (!L.bShader) { L.bDraw = !bWaterTaken && L.Tris() > 1; bWaterTaken |= L.bDraw; }
    TArray<TArray<FSegment>> Tables; ReadNifExtras(B, Tables, S->Aabb); S->SegTables = Tables.Num();
    if (Pick.bObject)                                                       // the object block's one BSSegmentedTriShape: segment k = cell (X + k / count, Y + k % count) (0x006fee90: idx = count * i + j, x = base + i, y = base + j)
        for (FLodShape& L : S->Shapes)
        {
            if (L.Type != TEXT("BSSegmentedTriShape") || Tables.Num() != 1 || Tables[0].Num() > Pick.Level * Pick.Level) continue;
            uint32 Sum = 0; for (const FSegment& G : Tables[0]) Sum += G.Tris;
            if (int32(Sum) != L.Tris()) continue;
            L.TriCell.Init(FIntPoint(MAX_int32, 0), L.Tris());
            for (int32 K = 0; K < Tables[0].Num(); ++K) for (uint32 T = 0; T < Tables[0][K].Tris; ++T) { const uint32 Tr = Tables[0][K].First / 3 + T; if (Tr < uint32(L.Tris())) L.TriCell[Tr] = FIntPoint(Pick.X + K / Pick.Level, Pick.Y + K % Pick.Level); }
            ++S->SegUsed;
        }
    S->bOk = true;
    return S;
}

FIntPoint CellOfXY(float X, float Y) { return FIntPoint(FMath::FloorToInt(X / CellU), FMath::FloorToInt(Y / CellU)); }

// The LOD land drop box, game units: (centre x, centre y, half x, half y), what the land LOD vertex shader compares against (HighDetailRange c12).
// port: 0x00451020 TES::GetLoadedAreaBounds full (f = 0, as Update passes); 0x00b4f300 SetRectCenterAndHalfExtents full;
// port: 0x00b79100 ShadowLightShader_SetupGeometryConstants_HighDetailRange part: the world origin shift (DAT_011f474c) left out, our world has none.
FVector4f LoadedBox(FIntPoint Centre, int32 N)
{
    const int32 H = int32(uint32(N) >> 1);                                  // src: 0x00451020 (uGridsToLoad >> 1, unsigned)
    const int32 Left = (Centre.X - H) << 12, Right = ((Centre.X + H) << 12) + 0x1000, Bottom = (Centre.Y - H) << 12, Top = ((Centre.Y + H) << 12) + 0x1000;   // src: 0x00451020
    const int32 HalfW = (Right - Left) / 2, HalfH = (Top - Bottom) / 2;     // src: 0x00b4f300
    return FVector4f(float(Left) + HalfW, float(Bottom) + HalfH, float(HalfW) - 15.f, float(HalfH) - 15.f);   // src: 0x00b79100 (halves minus runtimeInitializationDouble5 0x01015a38 = 15.0, read from the exe's data)
}

// Is this triangle under the loaded cells? Object blocks: its segment's cell. Terrain water (and the 2 object blocks without a segment table): all three corners inside the hidden cells
// (slivers on the border may overlap). Terrain land is never cut: the game drops it instead (LoadedBox, ENvLook::LodLand).
bool TriHidden(const FLodShape& S, int32 T, const TSet<FIntPoint>& Hidden)
{
    if (Hidden.IsEmpty()) return false;
    if (S.TriCell.Num()) return S.TriCell[T].X != MAX_int32 && Hidden.Contains(S.TriCell[T]);
    for (int32 K = 0; K < 3; ++K) { const FVector3f& P = S.Pos[S.Idx[T * 3 + K]]; if (!Hidden.Contains(CellOfXY(P.X, P.Y))) return false; }
    return true;
}

// One mesh description (UE space, cm) from the shapes, one polygon group per shape that keeps a triangle; triangles in a hidden cell are left out, except terrain land (bTerrain:
// shapes with a shader in a terrain block; the land LOD shader drops them, nothing is cut: the decompile has no cut for terrain nifs). Groups: which shape each is.
TSharedPtr<FMeshDescription> BuildMD(const FLodSource& Src, const TSet<FIntPoint>& Hidden, bool bTerrain, TArray<int32>& Groups, int32& TrisKept)
{
    TSharedPtr<FMeshDescription> MD = MakeShareable(new FMeshDescription());
    FStaticMeshAttributes Attr(*MD); Attr.Register();
    auto VPos = Attr.GetVertexPositions(); auto VNrm = Attr.GetVertexInstanceNormals(); auto VTan = Attr.GetVertexInstanceTangents();
    auto VSign = Attr.GetVertexInstanceBinormalSigns(); auto VUV = Attr.GetVertexInstanceUVs(); auto VCol = Attr.GetVertexInstanceColors(); auto Slot = Attr.GetPolygonGroupMaterialSlotNames();
    const float CM = float(NvUnitCm); TrisKept = 0;
    for (int32 Si = 0; Si < Src.Shapes.Num(); ++Si)
    {
        const FLodShape& S = Src.Shapes[Si]; if (!S.bDraw) continue;
        TArray<FVector3f> Tan; Tan.SetNumZeroed(S.Pos.Num());
        const bool bUV = S.UV.Num() == S.Pos.Num(), bNrm = S.Nrm.Num() == S.Pos.Num();
        if (bUV)
            for (int32 T = 0; T < S.Tris(); ++T)
            {
                const uint32 A = S.Idx[T * 3], B = S.Idx[T * 3 + 1], C = S.Idx[T * 3 + 2];
                if (A >= uint32(S.Pos.Num()) || B >= uint32(S.Pos.Num()) || C >= uint32(S.Pos.Num())) continue;
                const FVector3f E1 = S.Pos[B] - S.Pos[A], E2 = S.Pos[C] - S.Pos[A]; const FVector2f D1 = S.UV[B] - S.UV[A], D2 = S.UV[C] - S.UV[A];
                const float Rr = D1.X * D2.Y - D2.X * D1.Y; if (FMath::Abs(Rr) < 1e-12f) continue;
                const FVector3f T3 = (E1 * D2.Y - E2 * D1.Y) / Rr; Tan[A] += T3; Tan[B] += T3; Tan[C] += T3;
            }
        TArray<FVertexInstanceID> Inst; Inst.Init(FVertexInstanceID(), S.Pos.Num()); TArray<bool> Made; Made.Init(false, S.Pos.Num());
        FPolygonGroupID G; bool bGroup = false;
        for (int32 T = 0; T < S.Tris(); ++T)
        {
            const uint32 A = S.Idx[T * 3], B = S.Idx[T * 3 + 1], C = S.Idx[T * 3 + 2];
            if (A >= uint32(S.Pos.Num()) || B >= uint32(S.Pos.Num()) || C >= uint32(S.Pos.Num()) || A == B || B == C || A == C) continue;
            if (!(bTerrain && S.bShader) && TriHidden(S, T, Hidden)) continue;
            if (!bGroup) { G = MD->CreatePolygonGroup(); Slot[G] = FName(*FString::Printf(TEXT("S%d"), Groups.Num())); Groups.Add(Si); bGroup = true; }
            for (const uint32 V : {A, B, C})
            {
                if (Made[V]) continue; Made[V] = true;
                const FVector3f P = S.Pos[V]; FVector3f N = bNrm && S.Nrm[V].IsNormalized() ? S.Nrm[V] : FVector3f::UpVector; const FVector3f Tg = Tan[V];
                const FVertexID Vx = MD->CreateVertex(); VPos[Vx] = FVector3f(P.X * CM, -P.Y * CM, P.Z * CM);
                const FVertexInstanceID I = MD->CreateVertexInstance(Vx);
                FVector3f Tv = Tg - N * FVector3f::DotProduct(N, Tg); Tv = Tv.IsNearlyZero() ? FVector3f::ForwardVector : Tv.GetSafeNormal();
                VNrm[I] = FVector3f(N.X, -N.Y, N.Z); VTan[I] = FVector3f(Tv.X, -Tv.Y, Tv.Z); VSign[I] = -1.f;
                VUV.Set(I, 0, bUV ? S.UV[V] : FVector2f::ZeroVector);
                FColor Cl = S.bColors ? S.Col[V] : FColor::White; Cl.A = 255; VCol[I] = FVector4f(FLinearColor(Cl));
                Inst[V] = I;
            }
            MD->CreateTriangle(G, {Inst[A], Inst[B], Inst[C]}); ++TrisKept;      // game order (as NvWorldBuild EmitShape)
        }
    }
    if (Groups.IsEmpty()) return nullptr;
    return MD;
}

// ---------------------------------------------------------------- UE half
struct FBuilt { TSharedPtr<FLodSource> Src; TSharedPtr<FMeshDescription> MD; TArray<int32> Groups; uint32 MaskHash = 0; int32 Tris = 0; };

struct FEntry
{
    FLodPick Pick; FString Path; TSharedPtr<FLodSource> Src;
    TFuture<FBuilt> Job; bool bJob = false, bFailed = false, bShown = false; uint32 MaskHash = 0, SeenHash = 0; int32 SeenTicks = 0;
    TWeakObjectPtr<UStaticMeshComponent> Comp; double LastWanted = 0;
};

struct FLodPart : FNvWorldPart
{
    FLodSettings Set; FLodTuning Tune; int64 WorldId = 0, LodWorldId = 0; FWorldspace LodSpace; bool bLoaded = false;
    TMap<FString, TUniquePtr<FEntry>> Entries; TMap<FString, TStrongObjectPtr<UMaterialInstanceDynamic>> Looks;
    TSharedPtr<FNvWorldIndex> Index; double Accum = 1.0; bool bHidden = false; int64 WaterType = 0; FColor WaterColor = FColor::Black; float WaterOpacity = 0.6f; bool bWater = false;
    static constexpr int32 MaxEntries = 480;      // UE side, not a game value: loaded LOD blocks kept before the oldest unused ones are freed
    TArray<UMaterialInstanceDynamic*> LandLooks;  // the terrain land looks (held by Looks): LodBox / LodDrop go to each when the loaded box moves
    FLinearColor LandBox = FLinearColor(0, 0, -1, -1);   // UE cm (centre x, centre y, half x, half y); half -1 = nothing inside

    void Reset(ANvWorld& W)
    {
        for (TPair<FString, TUniquePtr<FEntry>>& E : Entries) { if (E.Value->bJob) E.Value->Job.Wait(); if (UStaticMeshComponent* C = E.Value->Comp.Get()) C->DestroyComponent(); }
        Entries.Reset(); Looks.Reset(); LandLooks.Reset(); LandBox = FLinearColor(0, 0, -1, -1); bLoaded = false; Index.Reset(); (void)W;
    }
    virtual void End(ANvWorld& W) override { Reset(W); }

    // port: 0x00b79100 SetupGeometryConstants_HighDetailRange + 0x00b791f0 SetupGeometryConstants_LODLandParams part: mode 254 .y (the drop) only; .x (geomorph) and modes 97 / 560 left out (U_LodMorph)
    void SetLandBox(ANvWorld& W, FIntPoint Centre, int32 N)
    {
        const FVector4f B = LoadedBox(Centre, N); const float CM = float(NvUnitCm);
        const FLinearColor Box(B.X * CM, -B.Y * CM, B.Z * CM, B.W * CM);                // game -> UE: y mirrored (NvPosToUE)
        if (Box == LandBox) return;
        LandBox = Box; (void)W;
        for (UMaterialInstanceDynamic* MI : LandLooks) MI->SetVectorParameterValue(TEXT("LodBox"), LandBox);
    }

    UMaterialInstanceDynamic* LookOf(ANvWorld& W, const FLodShape& S, bool bTerrain)
    {
        const bool bLand = bTerrain && S.bShader && !S.bMasked && !S.bBlend;  // terrain land: the land LOD shader (landlod.v.hlsl), with its drop
        const FString Key = FString::Printf(TEXT("%s|%s|%d%d%d|%.2f|%d%d"), *S.Diffuse, *S.Normal, S.bTwoSided, S.bMasked, S.bBlend, S.Cutoff, S.bShader, bLand);
        if (TStrongObjectPtr<UMaterialInstanceDynamic>* F = Looks.Find(Key)) return F->Get();
        UMaterialInstanceDynamic* MI = nullptr;
        if (!S.bShader)                                                     // water shape (no shader property in the nif: the game gives it the water shader)
        {
            if (UMaterialInterface* P = NvMaterialParent(ENvLook::Water, true)) { MI = UMaterialInstanceDynamic::Create(P, &W); MI->SetVectorParameterValue(TEXT("Tint"), FLinearColor(WaterColor)); MI->SetScalarParameterValue(TEXT("Opacity"), WaterOpacity); }
        }
        else if (UMaterialInterface* P = NvMaterialParent(bLand ? ENvLook::LodLand : (S.bMasked ? ENvLook::Masked : (S.bBlend ? ENvLook::Blend : ENvLook::Opaque)), S.bTwoSided))
        {
            MI = UMaterialInstanceDynamic::Create(P, &W);
            if (bLand) { MI->SetVectorParameterValue(TEXT("LodBox"), LandBox); MI->SetScalarParameterValue(TEXT("LodDrop"), Tune.Drop * float(NvUnitCm)); LandLooks.Add(MI); }
            if (UTexture2D* T = S.Diffuse.IsEmpty() ? nullptr : NvLoadTexture(*W.GetReader(), S.Diffuse)) MI->SetTextureParameterValue(TEXT("Diffuse"), T);
            if (UTexture2D* T = S.Normal.IsEmpty() ? nullptr : NvLoadTexture(*W.GetReader(), S.Normal)) { MI->SetTextureParameterValue(TEXT("Normal"), T); MI->SetScalarParameterValue(TEXT("HasNormal"), 1.f); }
            if (S.bMasked) MI->SetScalarParameterValue(TEXT("Threshold"), S.Cutoff);
        }
        if (MI) Looks.Add(Key, TStrongObjectPtr<UMaterialInstanceDynamic>(MI));
        return MI;
    }

    // a finished job -> mesh + component (game thread)
    void Finish(ANvWorld& W, FEntry& E)
    {
        FBuilt B = E.Job.Get(); E.bJob = false;
        E.Src = B.Src;
        if (!B.Src || !B.Src->bOk) { E.bFailed = true; return; }
        E.MaskHash = B.MaskHash;
        if (!B.MD) // every triangle is under a loaded cell
        {
            if (UStaticMeshComponent* C = E.Comp.Get())
            {
                C->SetStaticMesh(nullptr);
                if (FParse::Param(FCommandLine::Get(), TEXT("NvRenderDiagnostics"))) UE_LOG(LogNvLod, Display, TEXT("NV_RENDER lodClear=%s meshCleared=%d"), *E.Path, C->GetStaticMesh() == nullptr);
            }
            return;
        }
        UStaticMesh* SM = NewObject<UStaticMesh>(&W, MakeUniqueObjectName(&W, UStaticMesh::StaticClass(), *FPaths::GetBaseFilename(E.Path)), RF_Transient);
        TArray<UMaterialInterface*> Mats;
        for (int32 G = 0; G < B.Groups.Num(); ++G) { const FName N(*FString::Printf(TEXT("S%d"), G)); UMaterialInterface* M = LookOf(W, B.Src->Shapes[B.Groups[G]], !E.Pick.bObject); Mats.Add(M); SM->GetStaticMaterials().Add(FStaticMaterial(M, N, N)); }
        UStaticMesh::FBuildMeshDescriptionsParams P; P.bFastBuild = true; P.bBuildSimpleCollision = false; P.bAllowCpuAccess = false; P.bMarkPackageDirty = false;
        TArray<const FMeshDescription*> Descs; Descs.Add(B.MD.Get());
        if (!SM->BuildFromMeshDescriptions(Descs, P)) { E.bFailed = true; return; }
        UStaticMeshComponent* C = E.Comp.Get();
        if (!C)
        {
            C = NewObject<UStaticMeshComponent>(&W);
            C->SetMobility(EComponentMobility::Movable); C->SetCollisionEnabled(ECollisionEnabled::NoCollision); C->SetCastShadow(false); // UE side: streamed coverage replaces/clears this mesh after registration; StaticMeshComponent.cpp SetStaticMesh rejects that on Static components during play.
            C->SetupAttachment(W.GetRootComponent()); C->SetAbsolute(true, true, true); C->SetVisibility(false);
            C->SetStaticMesh(SM); C->RegisterComponent();
            E.Comp = C; E.bShown = false;
        }
        else C->SetStaticMesh(SM);
        if (FParse::Param(FCommandLine::Get(), TEXT("NvRenderDiagnostics"))) UE_LOG(LogNvLod, Display, TEXT("NV_RENDER lod=%s meshAssigned=%d parentCorrect=%d registered=%d"), *E.Path, C->GetStaticMesh() == SM, C->GetAttachParent() == W.GetRootComponent(), C->IsRegistered());
    }

    void StartJob(ANvWorld& W, FEntry& E, const TSet<FIntPoint>& Hidden, uint32 MaskHash)
    {
        UNvGameReader* R = W.GetReader(); const FString Path = E.Path; TSharedPtr<FLodSource> Src = E.Src; const FLodPick Pick = E.Pick; const bool bWaterOn = bWater;
        E.bJob = true;
        E.Job = Async(EAsyncExecution::ThreadPool, [R, Path, Src, Pick, bWaterOn, Hidden, MaskHash]() mutable
        {
            FBuilt B; B.MaskHash = MaskHash; B.Src = Src;
            if (!B.Src) { B.Src = LoadSource(*R, Path, Pick); if (!bWaterOn) for (FLodShape& Sh : B.Src->Shapes) if (!Sh.bShader) Sh.bDraw = false; }   // no LOD water type: the water shapes stay out
            if (B.Src->bOk) B.MD = BuildMD(*B.Src, Hidden, !Pick.bObject, B.Groups, B.Tris);
            return B;
        });
    }

    virtual void Tick(ANvWorld& W, float Dt) override
    {
        const double Now = FPlatformTime::Seconds(), Until = Now + 0.004;    // UE side: 4 ms of mesh building per frame
        for (TPair<FString, TUniquePtr<FEntry>>& P : Entries) if (P.Value->bJob && P.Value->Job.IsReady() && FPlatformTime::Seconds() < Until) Finish(W, *P.Value);
        if (!W.GetReader() || !W.GetGame()) return;
        if (W.InInterior())
        {
            if (!bHidden) { for (TPair<FString, TUniquePtr<FEntry>>& P : Entries) { if (UStaticMeshComponent* C = P.Value->Comp.Get()) C->SetVisibility(false); P.Value->bShown = false; } bHidden = true; }
            return;                                                         // LOD is hidden in interiors
        }
        Accum += Dt; if (Accum < 0.25 && !bHidden) return; Accum = 0; bHidden = false;
        if (W.CurrentWorld() != WorldId)
        {
            if (!W.IsAreaReady()) return;
            Reset(W); WorldId = W.CurrentWorld(); Tune = ReadTuning(*W.GetReader());
            const FString Name = LodWorldName(*W.GetReader(), WorldId, &LodWorldId, &LodSpace);
            bLoaded = ReadSettings(*W.GetReader(), Name, Set);
            if (!bLoaded) { UE_LOG(LogNvLod, Display, TEXT("NvLod: world %s has no LOD settings file: no distant LOD"), *Name); }
            else { UE_LOG(LogNvLod, Display, TEXT("NvLod: world %s LOD: levels %u..%u, root %u cells from %d,%d, object level %u"), *Name, Set.MinLevel, Set.MaxLevel, Set.Stride, Set.MinX, Set.MinY, Set.LodLevel); }
            bWater = false;                                                 // LOD water type: worldspace NAM3, the parent's when its LOD flag is set (the lod world already is that parent)
            if (bLoaded && LodSpace.LodWater && !(LodSpace.Flags & 16))      // flag 16 = no LOD water (doc: xEdit + fopdoc, not confirmed in the game code)
            {
                FNvRecord WR; FString E; FWater Wt;
                if (W.GetReader()->ReadRecord(LodSpace.LodWater, WR, E) && NvReadWater(*W.GetReader(), WR, Wt, E) && Wt.HasVisual) { bWater = true; WaterColor = Wt.Shallow; WaterOpacity = Wt.Opacity / 255.f; }
            }
        }
        if (!bLoaded) return;
        if (!Index.IsValid()) Index = NvGetWorldIndex(*W.GetReader(), WorldId);   // built by now (the area is ready)
        const FVector Pos = W.GetGame()->Player().Pos;
        TArray<FLodPick> Picks; SelectAll(Set, Tune, float(Pos.X), float(Pos.Y), Picks);
        const FIntPoint Centre = NvGridOf(Pos.X, Pos.Y); const int32 N = FMath::Max(W.GridsToLoad, 1);
        SetLandBox(W, Centre, N);                                           // Update 0x006fca90: GetLoadedAreaBounds -> SetRectCenterAndHalfExtents every update
        TArray<FEntry*> Want;
        for (const FLodPick& P : Picks)
        {
            const FString Path = P.bObject ? ObjectPath(Set.World, P.Level, P.X, P.Y, P.bHigh) : TerrainPath(Set.World, P.Level, P.X, P.Y);
            TUniquePtr<FEntry>& E = Entries.FindOrAdd(Path);
            if (!E) { E = MakeUnique<FEntry>(); E->Path = Path; }
            E->Pick = P; E->LastWanted = Now; Want.Add(E.Get());
        }
        TSet<FEntry*> Showing;
        for (FEntry* E : Want)
        {
            if (E->bFailed) continue;
            // loaded cells under this block
            TSet<FIntPoint> Hidden;
            if (Index.IsValid() && IntersectsLoaded(E->Pick, Centre, N))
                for (int32 DY = -(N >> 1); DY <= (N >> 1); ++DY)
                    for (int32 DX = -(N >> 1); DX <= (N >> 1); ++DX)
                    {
                        const FIntPoint G(Centre.X + DX, Centre.Y + DY);
                        if (G.X < E->Pick.X || G.X >= E->Pick.X + E->Pick.Level || G.Y < E->Pick.Y || G.Y >= E->Pick.Y + E->Pick.Level) continue;
                        if (const int64* Id = Index->Cells.Find(G)) if (W.CellData(*Id)) Hidden.Add(G);   // IsCellBuffered
                    }
            uint32 H = 0; for (const FIntPoint& G : Hidden) H += GetTypeHash(G) * 2654435761u; H ^= uint32(Hidden.Num()) << 24;
            if (!E->bJob && !E->bFailed)
            {
                if (!E->Src) StartJob(W, *E, Hidden, H);
                else if (E->MaskHash != H)                                  // a cell finished loading: rebuild once the new set held for two looks (UE side debounce)
                {
                    if (E->SeenHash == H) ++E->SeenTicks; else { E->SeenHash = H; E->SeenTicks = 1; }
                    if (E->SeenTicks >= 2) StartJob(W, *E, Hidden, H);
                }
            }
            Showing.Add(E);
        }
        // keep a finished coarser / finer block on screen while the blocks that replace it are still loading (CheckMeshSolidUnderMe 0x006fe920: parent waits for its children)
        for (TPair<FString, TUniquePtr<FEntry>>& P : Entries)
        {
            FEntry& E = *P.Value; if (Showing.Contains(&E) || !E.Comp.IsValid() || E.Pick.bObject) continue;
            const FLodPick& A = E.Pick;
            for (FEntry* D : Want)
            {
                if (D->Pick.bObject || D->Src.IsValid() || D->bFailed) continue;     // wanted but not built yet
                const FLodPick& B = D->Pick;
                if (A.X < B.X + B.Level && B.X < A.X + A.Level && A.Y < B.Y + B.Level && B.Y < A.Y + A.Level) { Showing.Add(&E); break; }
            }
        }
        for (TPair<FString, TUniquePtr<FEntry>>& P : Entries)
        {
            FEntry& E = *P.Value; UStaticMeshComponent* C = E.Comp.Get(); if (!C) continue;
            const bool bShow = Showing.Contains(&E); if (bShow != E.bShown) { C->SetVisibility(bShow); E.bShown = bShow; }
        }
        // free the oldest unused blocks
        if (Entries.Num() > MaxEntries)
        {
            TArray<FString> Old; for (TPair<FString, TUniquePtr<FEntry>>& P : Entries) if (!P.Value->bJob && !Showing.Contains(P.Value.Get())) Old.Add(P.Key);
            Old.Sort([&](const FString& A, const FString& B) { return Entries[A]->LastWanted < Entries[B]->LastWanted; });
            for (int32 I = 0; I < Old.Num() && Entries.Num() > MaxEntries; ++I) { if (UStaticMeshComponent* C = Entries[Old[I]]->Comp.Get()) C->DestroyComponent(); Entries.Remove(Old[I]); }
        }
    }
};
static FNvWorldPartReg GLodReg([]() -> TUniquePtr<FNvWorldPart> { return MakeUnique<FLodPart>(); });

// ---------------------------------------------------------------- the "Lod" check (headless)
struct FStat { TArray<float> V; void Add(float X) { V.Add(X); } FString Text() const { if (V.IsEmpty()) return TEXT("n/a"); TArray<float> S = V; S.Sort(); return FString::Printf(TEXT("min %.1f median %.1f max %.1f"), S[0], S[S.Num() / 2], S.Last()); } };

// level / x / y / kind from a file name of the rules above
FLodPick PickOfPath(const FString& F)
{
    FLodPick P; P.bObject = F.Contains(TEXT("/blocks/")); P.bHigh = F.Contains(TEXT(".high."));
    int32 I = F.Find(TEXT(".level")); P.Level = FCString::Atoi(*F.Mid(I + 6));
    I = F.Find(TEXT(".x"), ESearchCase::IgnoreCase, ESearchDir::FromEnd); P.X = FCString::Atoi(*F.Mid(I + 2));
    I = F.Find(TEXT(".y"), ESearchCase::IgnoreCase, ESearchDir::FromEnd); P.Y = FCString::Atoi(*F.Mid(I + 2));
    return P;
}

bool RunLodCheck(UNvGameReader& R, const FString&, FString& Rep)
{
    const double T0 = FPlatformTime::Seconds(); bool bPass = true;
    FNvRecord WRec; FString Err;
    if (!R.ReadConfiguredWorld(WRec, Err)) { Rep = TEXT("FAIL: ") + Err + TEXT("\n"); return false; }
    FWorldspace WS; { FString E; NvReadWorldspace(R, WRec, WS, E); }
    int64 LodId = 0; FWorldspace LodSpace; const FString Name = LodWorldName(R, WRec.FormId, &LodId, &LodSpace);
    FLodSettings S; const bool bSet = ReadSettings(R, Name, S); const FLodTuning T = ReadTuning(R);
    Rep += FString::Printf(TEXT("world %s (%08X); LOD world %s (%08X); parent %08X flags %04X\n"), *WRec.EditorId, uint32(WRec.FormId), *Name, uint32(LodId), uint32(WS.Parent), WS.ParentFlags);
    if (!bSet) { Rep += TEXT("FAIL: no LOD settings file\n"); return false; }
    Rep += FString::Printf(TEXT("DLODSettings: levels %u..%u (smallest node .. largest with geometry), root %u cells from %d,%d (to %d,%d), object block level %u\n"), S.MinLevel, S.MaxLevel, S.Stride, S.MinX, S.MinY, S.MaxX, S.MaxY, S.LodLevel);
    Rep += FString::Printf(TEXT("ini [TerrainManager]: fSplitDistanceMult %g, fBlockLoadDistance %g, fDefaultBlockLoadDistanceLow %g, bUseNewTerrainSystem %d, bUseDistantObjectBlocks %d\n"), T.SplitMult, T.BlockLoad, T.BlockLoadLow, T.bTerrain, T.bObjects);
    Rep += FString::Printf(TEXT("LOD water: type NAM3 %08X, height NAM4 %.1f; default water %08X height %.1f; flags %02X (16 = no LOD water)\n"), uint32(LodSpace.LodWater), LodSpace.LodWaterHeight, uint32(LodSpace.Water), LodSpace.DefaultWaterHeight, LodSpace.Flags);
    if (LodSpace.LodWater) { FNvRecord Wr; FWater Wt; FString E; if (R.ReadRecord(LodSpace.LodWater, Wr, E) && NvReadWater(R, Wr, Wt, E)) Rep += FString::Printf(TEXT("  WATR %s: visual %d shallow %d,%d,%d deep %d,%d,%d opacity %d\n"), *Wr.EditorId, Wt.HasVisual, Wt.Shallow.R, Wt.Shallow.G, Wt.Shallow.B, Wt.Deep.R, Wt.Deep.G, Wt.Deep.B, Wt.Opacity); }

    // files found, per kind and level
    TSet<FString> All; const FString Root = TEXT("meshes/landscape/lod/") + S.World + TEXT("/");
    for (const FString& A : R.ListAssets(Root)) All.Add(A);
    TMap<int32, int32> TerrainFound, ObjectFound, HighFound; TArray<FString> TerrainFiles, ObjectFiles, HighFiles; TMap<FString, int32> Kinds;
    for (const FString& A : All)
    {
        const FString Rest = A.Mid(Root.Len()); const FLodPick P = PickOfPath(A);
        if (Rest.StartsWith(TEXT("trees/"))) Kinds.FindOrAdd(TEXT("trees"))++;
        else if (Rest.StartsWith(TEXT("stinger/"))) Kinds.FindOrAdd(TEXT("stinger"))++;
        else if (Rest.Contains(TEXT("postapocalypse"))) Kinds.FindOrAdd(TEXT("post apocalypse"))++;
        else if (P.bObject) { if (P.bHigh) { HighFound.FindOrAdd(P.Level)++; HighFiles.Add(A); } else { ObjectFound.FindOrAdd(P.Level)++; ObjectFiles.Add(A); } }
        else { TerrainFound.FindOrAdd(P.Level)++; TerrainFiles.Add(A); }
    }
    auto Cnt = [](const TMap<int32, int32>& M) { FString O; TArray<int32> K; M.GetKeys(K); K.Sort(); for (int32 L : K) O += FString::Printf(TEXT(" level%d=%d"), L, M[L]); return O.IsEmpty() ? FString(TEXT(" none")) : O; };
    Rep += TEXT("\nFILES under ") + Root + TEXT(":\n  terrain nifs:") + Cnt(TerrainFound) + TEXT("\n  object block nifs (regular):") + Cnt(ObjectFound) + TEXT("\n  object block nifs (High):") + Cnt(HighFound) + TEXT("\n");
    for (const TPair<FString, int32>& K : Kinds) Rep += FString::Printf(TEXT("  %s: %d\n"), *K.Key, K.Value);
    int32 Expected = 0, Missing = 0; TMap<int32, int32> ExpPer;
    for (int32 L = int32(S.MinLevel); L <= int32(S.MaxLevel); L <<= 1) for (int32 X = S.MinX; X < S.MinX + int32(S.Stride); X += L) for (int32 Y = S.MinY; Y < S.MinY + int32(S.Stride); Y += L) { ++Expected; ExpPer.FindOrAdd(L)++; if (!All.Contains(TerrainPath(S.World, L, X, Y))) ++Missing; }
    Rep += FString::Printf(TEXT("  expected terrain files from the tree (every node %u..%u over the root): %d (%s), missing %d\n"), S.MinLevel, S.MaxLevel, Expected, *Cnt(ExpPer), Missing);
    if (Missing > Expected / 100) { Rep += TEXT("FAIL: terrain LOD files missing against the tree\n"); bPass = false; }
    FString TreeFiles; for (const FString& A : R.ListAssets(TEXT("meshes/landscape/lod/"))) if (A.EndsWith(TEXT(".dtl")) || A.EndsWith(TEXT("treetypes.lst"))) TreeFiles += A + TEXT(" ");
    Rep += FString::Printf(TEXT("  tree LOD data (.dtl / TreeTypes.lst) anywhere under meshes/landscape/lod: %s\n"), TreeFiles.IsEmpty() ? TEXT("none") : *TreeFiles);

    // every terrain nif through FNif
    struct FRes { bool bOk = false; int32 Verts = 0, Tris = 0, LandTris = 0, Straddle = 0, WaterDrawn = 0, WaterShapes = 0; float Over = 0, AabbOff = 0; bool bAabb = false; FBox Box = FBox(EForceInit::ForceInit); FString Err; };
    TArray<FRes> Res; Res.SetNum(TerrainFiles.Num());
    const double TP = FPlatformTime::Seconds();
    ParallelFor(TerrainFiles.Num(), [&](int32 I)
    {
        FRes& O = Res[I]; const FLodPick P = PickOfPath(TerrainFiles[I]); TSharedPtr<FLodSource> Src = LoadSource(R, TerrainFiles[I], P);
        if (!Src->bOk) { O.Err = Src->Error; return; }
        O.bOk = true; O.Verts = Src->Verts; O.Tris = Src->Tris;
        for (const FLodShape& Sh : Src->Shapes)
        {
            if (!Sh.bShader) { ++O.WaterShapes; if (Sh.bDraw) ++O.WaterDrawn; continue; }
            O.LandTris += Sh.Tris(); for (const FVector3f& Pt : Sh.Pos) O.Box += FVector(Pt);
            for (int32 Tr = 0; Tr < Sh.Tris(); ++Tr)
            {
                const FVector3f &A = Sh.Pos[Sh.Idx[Tr * 3]], &B = Sh.Pos[Sh.Idx[Tr * 3 + 1]], &C = Sh.Pos[Sh.Idx[Tr * 3 + 2]];
                const float MnX = FMath::Min3(A.X, B.X, C.X), MxX = FMath::Max3(A.X, B.X, C.X), MnY = FMath::Min3(A.Y, B.Y, C.Y), MxY = FMath::Max3(A.Y, B.Y, C.Y);
                if (FMath::FloorToInt((MnX + 0.5f) / CellU) != FMath::FloorToInt((MxX - 0.5f) / CellU) || FMath::FloorToInt((MnY + 0.5f) / CellU) != FMath::FloorToInt((MxY - 0.5f) / CellU)) ++O.Straddle;
            }
        }
        if (O.Box.IsValid)
        {
            const float X0 = P.X * CellU, X1 = (P.X + P.Level) * CellU, Y0 = P.Y * CellU, Y1 = (P.Y + P.Level) * CellU;
            O.Over = FMath::Max(0.f, FMath::Max(FMath::Max(X0 - float(O.Box.Min.X), float(O.Box.Max.X) - X1), FMath::Max(Y0 - float(O.Box.Min.Y), float(O.Box.Max.Y) - Y1)));
            if (Src->Aabb.bIsValid) { O.bAabb = true; O.AabbOff = FMath::Max(FMath::Max(FMath::Abs(float(Src->Aabb.Min.X) - X0), FMath::Abs(float(Src->Aabb.Max.X) - X1)), FMath::Max(FMath::Abs(float(Src->Aabb.Min.Y) - Y0), FMath::Abs(float(Src->Aabb.Max.Y) - Y1))); }
        }
    });
    int32 Parsed = 0, Failed = 0, InSquare = 0, WaterFiles = 0, StraddleFiles = 0, AabbFiles = 0, AabbOk = 0; int64 VertsAll = 0, TrisAll = 0, StraddleTris = 0, LandTrisAll = 0; FStat Over, AabbOff; FString FailList;
    for (int32 I = 0; I < Res.Num(); ++I)
    {
        const FRes& O = Res[I];
        if (!O.bOk) { ++Failed; if (FailList.Len() < 600) FailList += TerrainFiles[I] + TEXT(": ") + O.Err + TEXT("\n"); continue; }
        ++Parsed; VertsAll += O.Verts; TrisAll += O.Tris; LandTrisAll += O.LandTris; Over.Add(O.Over); if (O.Over <= 1.0f) ++InSquare;
        if (O.WaterDrawn) ++WaterFiles; if (O.Straddle) { ++StraddleFiles; StraddleTris += O.Straddle; }
        if (O.bAabb) { ++AabbFiles; AabbOff.Add(O.AabbOff); if (O.AabbOff <= 1.f) ++AabbOk; }
    }
    Rep += FString::Printf(TEXT("\nTERRAIN LOD nifs through FNif: parsed %d, failed %d (%.1fs); %lld vertices, %lld triangles (%lld land) in all\n"), Parsed, Failed, FPlatformTime::Seconds() - TP, VertsAll, TrisAll, LandTrisAll);
    if (Failed) Rep += TEXT("  failures:\n") + FailList;
    Rep += FString::Printf(TEXT("  land (moved to its block corner) vs the square the file name says, overshoot in game units: %s; %d of %d within 1 unit\n"), *Over.Text(), InSquare, Parsed);
    Rep += FString::Printf(TEXT("  the nif's own world-space BSMultiBoundAABB vs that square (the proof of the corner move): %s; %d of %d files within 1 unit\n"), *AabbOff.Text(), AabbOk, AabbFiles);
    Rep += FString::Printf(TEXT("  land triangles that cross a cell border: %lld of %lld in %d files (the hole therefore uses the all-corners rule)\n"), StraddleTris, LandTrisAll, StraddleFiles);
    {
        int64 Flat = 0, Sloped = 0, AtLodHeight = 0; TSet<int32> Heights;
        for (const FString& F : TerrainFiles)
        {
            TSharedPtr<FLodSource> Src = LoadSource(R, F, PickOfPath(F)); if (!Src->bOk) continue;
            for (const FLodShape& Sh : Src->Shapes) if (!Sh.bShader && Sh.bDraw) for (int32 Tr = 0; Tr < Sh.Tris(); ++Tr)
            {
                const float Za = Sh.Pos[Sh.Idx[Tr * 3]].Z, Zb = Sh.Pos[Sh.Idx[Tr * 3 + 1]].Z, Zc = Sh.Pos[Sh.Idx[Tr * 3 + 2]].Z;
                if (Za == Zb && Zb == Zc) { ++Flat; Heights.Add(int32(Za)); if (FMath::IsNearlyEqual(Za, LodSpace.LodWaterHeight, 0.5f)) ++AtLodHeight; } else ++Sloped;
            }
        }
        Rep += FString::Printf(TEXT("  files whose LOD water shape has geometry (drawn): %d; its triangles: %lld flat (%lld at the NAM4 height, %d distinct heights), %lld sloped\n"), WaterFiles, Flat, AtLodHeight, Heights.Num(), Sloped);
    }
    for (const TCHAR* F : {TEXT("level4.x0.y0"), TEXT("level4.x-16.y0"), TEXT("level32.x0.y0"), TEXT("level16.x0.y-32"), TEXT("level16.x0.y-64"), TEXT("level8.x16.y-8")})
    {
        const FString Path = TerrainPath(S.World, 0, 0, 0).Replace(TEXT("level0.x0.y0"), F); const FLodPick P = PickOfPath(Path); TSharedPtr<FLodSource> Src = LoadSource(R, Path, P);
        Rep += FString::Printf(TEXT("  sample %s: %s\n"), F, Src->bOk ? TEXT("parsed") : *Src->Error);
        if (Src->bOk) for (const FLodShape& Sh : Src->Shapes) { FBox B(EForceInit::ForceInit); for (const FVector3f& Pt : Sh.Pos) B += FVector(Pt); Rep += FString::Printf(TEXT("    shape %s %s%s%s%s, %d verts %d tris, x %.0f..%.0f y %.0f..%.0f z %.0f..%.0f\n"), *Sh.Type, Sh.bShader ? TEXT("land") : TEXT("water"), Sh.bShader || Sh.bDraw ? TEXT("") : TEXT(" (not drawn)"), Sh.bMasked ? TEXT(" masked") : TEXT(""), Sh.bBlend ? TEXT(" blend") : TEXT(""), Sh.Pos.Num(), Sh.Tris(), B.Min.X, B.Max.X, B.Min.Y, B.Max.Y, B.Min.Z, B.Max.Z); }
    }
    {
        int32 NoDiff = 0, NoNorm = 0;
        for (const FString& F : TerrainFiles)
        {
            TSharedPtr<FLodSource> Src = LoadSource(R, F, PickOfPath(F)); if (!Src->bOk) continue;
            for (const FLodShape& Sh : Src->Shapes) if (Sh.bShader) { if (Sh.Diffuse.IsEmpty() || !NvTextureExists(R, Sh.Diffuse)) ++NoDiff; if (!Sh.Normal.IsEmpty() && !NvTextureExists(R, Sh.Normal)) ++NoNorm; }
        }
        Rep += FString::Printf(TEXT("  textures named by the terrain nifs: diffuse missing %d, normal missing %d (of %d files)\n"), NoDiff, NoNorm, TerrainFiles.Num());
        if (NoDiff || NoNorm) { Rep += TEXT("FAIL: LOD textures named by the nifs are missing\n"); bPass = false; }
    }
    if (Parsed * 100 < TerrainFiles.Num() * 99) { Rep += TEXT("FAIL: fewer than 99% of the terrain LOD meshes parse\n"); bPass = false; }
    if (InSquare * 100 < Parsed * 99) { Rep += TEXT("FAIL: fewer than 99% of the terrain LOD meshes sit in their squares\n"); bPass = false; }

    // object blocks: parse, segments, bounds
    {
        const double TO = FPlatformTime::Seconds();
        struct FOb { bool bOk = false; int32 Tris = 0, SegUsed = 0, Compared = 0, Match = 0, MatchSwapped = 0; float Over = 0; FString Err; };
        TArray<FString> Files = ObjectFiles; Files.Append(HighFiles);
        TArray<FOb> Ob; Ob.SetNum(Files.Num());
        ParallelFor(Files.Num(), [&](int32 I)
        {
            FOb& O = Ob[I]; const FLodPick P = PickOfPath(Files[I]); TSharedPtr<FLodSource> Src = LoadSource(R, Files[I], P);
            if (!Src->bOk) { O.Err = Src->Error; return; }
            O.bOk = true; O.Tris = Src->Tris; O.SegUsed = Src->SegUsed;
            FBox Box(EForceInit::ForceInit); for (const FLodShape& Sh : Src->Shapes) for (const FVector3f& Pt : Sh.Pos) Box += FVector(Pt);
            if (Box.IsValid) O.Over = FMath::Max(0.f, FMath::Max(FMath::Max(P.X * CellU - float(Box.Min.X), float(Box.Max.X) - (P.X + P.Level) * CellU), FMath::Max(P.Y * CellU - float(Box.Min.Y), float(Box.Max.Y) - (P.Y + P.Level) * CellU)));
            for (const FLodShape& Sh : Src->Shapes) if (Sh.TriCell.Num()) for (int32 Tr = 0; Tr < Sh.Tris(); ++Tr) { ++O.Compared; const FVector3f &A = Sh.Pos[Sh.Idx[Tr * 3]], &B = Sh.Pos[Sh.Idx[Tr * 3 + 1]], &C = Sh.Pos[Sh.Idx[Tr * 3 + 2]]; const FIntPoint Cc = CellOfXY((A.X + B.X + C.X) / 3.f, (A.Y + B.Y + C.Y) / 3.f); if (Cc == Sh.TriCell[Tr]) ++O.Match; if (Sh.TriCell[Tr].X != MAX_int32 && Cc == FIntPoint(P.X + (Sh.TriCell[Tr].Y - P.Y), P.Y + (Sh.TriCell[Tr].X - P.X))) ++O.MatchSwapped; }
        });
        int32 OOk = 0, OFail = 0, WithSeg = 0, OIn = 0; int64 OTris = 0, Cmp = 0, Mat = 0, MatSw = 0; FStat OOver; FString OFailList;
        for (int32 I = 0; I < Ob.Num(); ++I)
        {
            const FOb& O = Ob[I]; if (!O.bOk) { ++OFail; if (OFailList.Len() < 400) OFailList += Files[I] + TEXT(": ") + O.Err + TEXT("\n"); continue; }
            ++OOk; OTris += O.Tris; OOver.Add(O.Over); if (O.Over <= 1.f) ++OIn; if (O.SegUsed) ++WithSeg; Cmp += O.Compared; Mat += O.Match; MatSw += O.MatchSwapped;
        }
        Rep += FString::Printf(TEXT("\nOBJECT LOD blocks through FNif (regular + High): parsed %d, failed %d (%.1fs); %lld triangles in all\n"), OOk, OFail, FPlatformTime::Seconds() - TO, OTris);
        if (OFail) Rep += TEXT("  failures:\n") + OFailList;
        Rep += FString::Printf(TEXT("  bounds (world space as stored) vs the block square, overshoot: %s; %d of %d within 1 unit\n"), *OOver.Text(), OIn, OOk);
        Rep += FString::Printf(TEXT("  segment tables applied (16 segments, triangle counts add up to the shape's): %d of %d blocks; a triangle's centroid cell equals its segment's cell for %lld of %lld triangles (%.1f%%): objects straddle cell borders, so the segment, not the position, decides; with x and y swapped (segment k = dy * count + dx) only %lld agree (%.1f%%): the 0x006fee90 order is the right one\n"), WithSeg, OOk, Mat, Cmp, Cmp ? 100.0 * Mat / Cmp : 0.0, MatSw, Cmp ? 100.0 * MatSw / Cmp : 0.0);
        if (OOk * 100 < Ob.Num() * 99) { Rep += TEXT("FAIL: fewer than 99% of the object LOD blocks parse\n"); bPass = false; }
        int32 NoTex = 0; TSet<FString> Seen;
        for (int32 I = 0; I < Files.Num() && I < 60; ++I) { TSharedPtr<FLodSource> Src = LoadSource(R, Files[I], PickOfPath(Files[I])); if (Src->bOk) for (const FLodShape& Sh : Src->Shapes) { if (Sh.Diffuse.IsEmpty() || Seen.Contains(Sh.Diffuse)) continue; Seen.Add(Sh.Diffuse); if (!NvTextureExists(R, Sh.Diffuse)) { ++NoTex; Rep += TEXT("  missing object texture: ") + Sh.Diffuse + TEXT("\n"); } if (!Sh.Normal.IsEmpty() && !NvTextureExists(R, Sh.Normal)) { ++NoTex; Rep += TEXT("  missing object normal: ") + Sh.Normal + TEXT("\n"); } } }
        Rep += FString::Printf(TEXT("  atlas textures named by the first 60 blocks: %d distinct, missing %d\n"), Seen.Num(), NoTex);
        if (NoTex) bPass = false;
    }

    // the player simulations
    TSharedPtr<FNvWorldIndex> Ix = NvGetWorldIndex(R, WRec.FormId);
    const int32 N = int32(NvIniFloat(R, TEXT("General"), TEXT("uGridsToLoad"), 5.f));
    struct FSpot { const TCHAR* Name; FIntPoint Cell; };
    for (const FSpot& Sp : {FSpot{TEXT("Goodsprings"), FIntPoint(-18, 0)}, FSpot{TEXT("grid 0,0"), FIntPoint(0, 0)}})
    {
        const float PX = Sp.Cell.X * CellU + 2048.f, PY = Sp.Cell.Y * CellU + 2048.f;
        TArray<FLodPick> Picks; SelectAll(S, T, PX, PY, Picks);
        TMap<int32, int32> PerLevel; int32 ObjNear = 0, ObjFar = 0, ObjFarMissing = 0; int64 TrisShown = 0, TrisCut = 0, ObjTris = 0, WaterTris = 0; int32 HoleBlocks = 0, HoleCells = 0; FString Hole;
        const FVector4f Box = LoadedBox(Sp.Cell, N); int64 DropIn = 0, DropAll = 0;
        for (const FLodPick& P : Picks)
        {
            const FString Path = P.bObject ? ObjectPath(S.World, P.Level, P.X, P.Y, P.bHigh) : TerrainPath(S.World, P.Level, P.X, P.Y);
            if (P.bObject) { (P.bHigh ? ObjFar : ObjNear)++; if (!All.Contains(Path)) { if (P.bHigh) ++ObjFarMissing; continue; } }
            else PerLevel.FindOrAdd(P.Level)++;
            TSharedPtr<FLodSource> Src = LoadSource(R, Path, P); if (!Src->bOk) continue;
            TSet<FIntPoint> Hidden;
            if (IntersectsLoaded(P, Sp.Cell, N))
                for (int32 DY = -(N >> 1); DY <= (N >> 1); ++DY) for (int32 DX = -(N >> 1); DX <= (N >> 1); ++DX)
                {
                    const FIntPoint G(Sp.Cell.X + DX, Sp.Cell.Y + DY);
                    if (G.X < P.X || G.X >= P.X + P.Level || G.Y < P.Y || G.Y >= P.Y + P.Level) continue;
                    if (Ix.IsValid() && Ix->Cells.Contains(G)) Hidden.Add(G);
                }
            TArray<int32> Groups; int32 Kept = 0; BuildMD(*Src, Hidden, !P.bObject, Groups, Kept);
            if (!P.bObject) for (const FLodShape& Sh : Src->Shapes) if (Sh.bDraw && Sh.bShader)
                for (const FVector3f& V : Sh.Pos) { ++DropAll; DropIn += FMath::Abs(V.X - Box.X) < Box.Z && FMath::Abs(V.Y - Box.Y) < Box.W; }
            int32 Drawn = 0; for (const FLodShape& Sh : Src->Shapes) if (Sh.bDraw) Drawn += Sh.Tris();
            const int32 Cut = Drawn - Kept; (P.bObject ? ObjTris : TrisShown) += Kept; TrisCut += Cut;
            if (!Hidden.IsEmpty()) { ++HoleBlocks; HoleCells += Hidden.Num(); Hole += FString::Printf(TEXT("    %s level %d at %d,%d: %d cells hidden, %d of %d triangles cut\n"), P.bObject ? TEXT("object") : TEXT("terrain"), P.Level, P.X, P.Y, Hidden.Num(), Cut, Drawn); }
        }
        Rep += FString::Printf(TEXT("\nSIMULATION player in %s (grid %d,%d), loaded %dx%d cells:\n  terrain blocks shown per level:%s\n  object blocks: %d near (regular file), %d far (High file; %d of those have no High file and show nothing)\n"), Sp.Name, Sp.Cell.X, Sp.Cell.Y, N, N, *Cnt(PerLevel), ObjNear, ObjFar, ObjFarMissing);
        Rep += FString::Printf(TEXT("  hole: %d blocks hide %d cells in all, %lld triangles cut\n%s  triangles drawn: terrain (land + water) %lld, objects %lld, total %lld\n"), HoleBlocks, HoleCells, TrisCut, *Hole, TrisShown, ObjTris, TrisShown + ObjTris); (void)WaterTris;
        Rep += FString::Printf(TEXT("  land drop: box centre %.0f,%.0f half %.0f x %.0f (game units), drop %.0f; %lld of %lld LOD land points inside (lowered), terrain land triangles cut: none\n"), Box.X, Box.Y, Box.Z, Box.W, T.Drop, DropIn, DropAll);
        if (DropIn == 0) { Rep += TEXT("FAIL: no LOD land point inside the loaded box\n"); bPass = false; }
        if (!PerLevel.Contains(int32(S.MinLevel))) { Rep += TEXT("FAIL: no smallest-level terrain block under the player\n"); bPass = false; }
        int64 AreaCells = 0; for (const FLodPick& P : Picks) if (!P.bObject) AreaCells += int64(P.Level) * P.Level;
        if (AreaCells != int64(S.Stride) * S.Stride) { Rep += FString::Printf(TEXT("FAIL: terrain blocks cover %lld cells, the root square holds %lld\n"), AreaCells, int64(S.Stride) * S.Stride); bPass = false; }
        else Rep += FString::Printf(TEXT("  terrain blocks tile the root square exactly (%lld cells)\n"), AreaCells);
        // the player's own block must be the smallest level and the loaded cells must be covered by it
        bool bOwn = false; for (const FLodPick& P : Picks) if (!P.bObject && P.Level == int32(S.MinLevel) && Sp.Cell.X >= P.X && Sp.Cell.X < P.X + P.Level && Sp.Cell.Y >= P.Y && Sp.Cell.Y < P.Y + P.Level) bOwn = true;
        if (!bOwn) { Rep += TEXT("FAIL: the player's cell is not in a smallest-level block\n"); bPass = false; }
    }

    // SOURCES
    Rep += TEXT("\n=== SOURCES (every number, name rule and distance the LOD uses) ===\n");
    for (const TCHAR* L : {
        TEXT(" settings file Data\\LODSettings\\<world>.DLODSettings: u32 min level, max level, stride; i16 minX minY maxX maxY; u32 object block level   BGSTerrainManager::BGSTerrainManager 0x006fc490 (format string and read order); sizes / values measured on the files (24 bytes)\n"),
        TEXT(" <world> = the LOD worldspace's editor id (parent's while PNAM bit 1 'use LOD' is set)   TESWorldSpace::GetWorldTerrainManager 0x00586170, GetParentWorld 0x00586390, GetParentUseFlag 0x00586340 (flag 1 = LOD)\n"),
        TEXT(" terrain mesh  Data\\Meshes\\Landscape\\LOD\\%s\\%s.Level%i.X%i.Y%i.NIF   BuildLodMeshPath 0x006faad0; its diffuse / normal textures (Textures\\Landscape\\LOD\\%s\\Diffuse|Normals\\%s.n.Level%i.X%i.Y%i.dds) are named inside the nif (BuildLODDiffuseTexturePath 0x006fab20, 0x006fab70 match)\n"),
        TEXT(" terrain land points are local to the block corner (x * 4096, y * 4096): measured (the nif's BSMultiBoundAABB is world space); LOD water shapes carry the corner in their node; object blocks are world space\n"),
        TEXT(" object block  ...\\LOD\\%s\\Blocks\\%s.Level%i.X%i.Y%i.NIF (regular, 0x006f55f0) and .Level%i.High.X%i.Y%i (0x006f5640); atlas Textures\\Landscape\\LOD\\%s\\Blocks\\%s.Buildings.dds / _n.dds (0x006f5800, 0x006f57c0), named inside the nif\n"),
        TEXT(" tree LOD     ...\\LOD\\%s\\Trees\\%s.Level%i.X%i.Y%i.DTL and TreeTypes.lst (bgsdistanttreeblock.cpp 361, 1159): no such files in the game's archives\n"),
        TEXT(" tree: node = (level in cells, x, y); centre = base * 4096 + level * 2048; radius = centre to corner; children split at level / 2 in the order (x,y) (x,y+h) (x+h,y) (x+h,y+h); stops at the smallest level   BGSTerrainNode ctor 0x006fd210\n"),
        TEXT(" split distance = radius * ini [TerrainManager] fSplitDistanceMult (0.75)   0x006fd210; split when above the largest geometry level or distance to the node's square < split distance (not at the smallest level)   UpdateTerrainNode 0x006fdaa0, ShouldSplit 0x006fe550\n"),
        TEXT(" distance = gap to the square of side level * 4096 (0 inside)   0x006fe830 (square root: ConvertDoubleResult 0x004019d0)\n"),
        TEXT(" object blocks only at the settings' object level; loaded while distance < fBlockLoadDistance (125000), regular file when < fDefaultBlockLoadDistanceLow (50000), else the High file   UpdateBlock 0x006fdfc0, ShouldLoadBlock 0x006fe620, ShouldLoadBlockLowPriority 0x006fe6d0, SwitchToHigh 0x006f6540 (settings link: U_LodSettingLink)\n"),
        TEXT(" hole: hide the segment (one per cell: index = count * dx + dy) of every cell the game holds buffered, when the block intersects the loaded range   UpdateBlockVisibility 0x006fee90, UpdateVisibility 0x006ff0d0, CheckIntersectsLoadedRange 0x006fede0 (range = centre cell +- uGridsToLoad >> 1, ini [General] uGridsToLoad); object blocks must be segmented (warning text in BGSDistantObjectBlockLoadTask::UpdateLoadingState 0x006f73d0)\n"),
        TEXT(" LOD water: the nif's shapes without a shader are the water references (\"Water LOD\", \"Water LOD w/ refl.\"); type = worldspace NAM3, placed at (0, 0, NAM4)   BGSTerrainChunk::UpdateTerrainLODNames 0x006fc020, CreateWaterReference 0x004e4c80, GetLODWaterType 0x005860c0, SaveForm NAM3 / NAM4 (tesworldspace.cpp)\n"),
        TEXT(" land drop: LOD land points with |x - cx| < hx and |y - cy| < hy go down by fLODLandDropAmount (no cut); box = loaded cells, halves - 15   SLS2002.vso landlod.v.hlsl LODLANDCLIP, Update 0x006fca90, GetLoadedAreaBounds 0x00451020, SetRectCenterAndHalfExtents 0x00b4f300, HighDetailRange 0x00b79100, LODLandParams 0x00b791f0, TESMain_InitSceneGraph 0x0086d590\n"),
        TEXT(" hidden in interiors   the game updates the terrain manager only for exterior worlds (TESWaterSystem 0x004e3320 warns when LOD water updates in an interior)\n"),
        TEXT(" UE side, not game values: update every 0.25 s, 4 ms mesh building per frame, at most 480 blocks kept, no shadows / collision on LOD meshes\n"),
    }) Rep += L;
    {
        Rep += TEXT("\n=== UNPROVEN rows of this area ===\n");
        for (const FNvUnproven::FRow& Rw : FNvUnproven::All()) if (Rw.Area == TEXT("Lod")) Rep += FString::Printf(TEXT("  [Lod] %s\n      %s\n"), *Rw.What, *Rw.Searched);
    }
    Rep += FString::Printf(TEXT("\nNEW VEGAS CHECK Lod %s (%.1fs total)\n"), bPass ? TEXT("PASS") : TEXT("FAIL"), FPlatformTime::Seconds() - T0);
    return bPass;
}
}
static FNvCheck GLodCheck(TEXT("Lod"), &RunLodCheck);
