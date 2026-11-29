// NvNavmesh.cpp: path finding on the game's navmesh. Every rule is the game's own; the source is on its line.
// Files of the decompile: fallout_shared/pathfinding/{navmesh, navmesh_util, navmeshsearch, navmeshinfosearch, pathinglocation, pathbuilder, pathfind, pathsmootherpov,
// navmeshpovsearch, pathingsolution}.cpp, staging/blk_006a0000_od.cpp (the 2D maths), fallout/ai/movement/{actormover, detailedactorpathhandler}.cpp.
// Exe data values are read from the installed FalloutNV.exe's data sections (never its code); each is named by its address.
#include "NvNavmesh.h"
#include "NvGame.h"
#include "NvForms.h"
#include "NvActors.h"
#include "NvRules.h"

namespace
{
using P3 = FVector3f;
constexpr uint16 NoTri = 0xFFFF;
constexpr int32 CCW = 0, CW = 1;                                        // src: ANGLE_DIRECTION (0x006bb570 tests direction == 0 for CCW)
constexpr float TwoPi = 6.2831854820251465f;                           // src: 0x006a07a0 literal

static FNvUnproven U_NavOff(TEXT("AI"), TEXT("path finding: the parts of the game's path search that are not built"),
    TEXT("built from the decompile: triangle lookup (0x006dd6f0, 0x00696a50, 0x00696cf0, 0x006ddc00), edge links (0x0068f460), navmesh-to-navmesh route with doors (0x006b8490), triangle search with its costs (0x006a6fa0), "
         "straight line first (0x006cd1f0), corner rounding by the actor's width (PathSmootherPOVSearch 0x006ad770), the curve (0x006e7a10) and the tether the actor follows (0x009e3d50). "
         "OFF, with what the actor does instead: (1) water: the cell's water height is not read, so the under-water rules of 0x00696a50 / 0x006ad770 never apply (water triangles still cost x5 / x4); "
         "(2) other actors and avoid spheres (PathingAvoidNodeArray), static avoid nodes, obstacles cut into the navmesh (navmeshobstaclemanager.cpp) and closed-door triangles (flag 0x1000, set at run time): not built, "
         "the actor walks through other actors and through a closed door's leaf; (3) locks: DoorAccessData::CanUnlockDoor is not built, a locked door is never used (the DEFAULT_LOCKS rule of 0x006b8490); "
         "(4) actors wider than 100 units (the goal rule of 0x006a79c0) and the alternate search for radius > 150 (bUseAlternateSmoothingForPrime): not built, no path is made for them; "
         "(5) GMST fPathingLargeActorRadius: the name is the only game setting string in the exe's pathfinding block (0x0106B698) but the link from the setting object 0x011d6ef0 to it is not in the decompile; "
         "when the game files hold no value the 'no large creatures' triangles (flag 0x10) are open to everyone; (6) the land height test of 0x006ddc00 / 0x006cd1f0 (GetCellHeightAtPosition) is not built: taken as false; "
         "(7) navmesh bounds that have no triangles of their own are only picked when their box holds the point (the rest of NavMeshBounds::DistanceFromPointToBounds 0x0069c070 for that case is cut off in the decompile); "
         "(8) the walk itself: the game steers a Havok character controller to the tether point; here the actor moves straight to the tether at its walk / run speed and turns at once (turn rate not read), "
         "so it can cut a corner by a few units where the curve bulges off the navmesh; (9) the pass count of 0x006cc5e0 is read as the request's int field +0xa8 (= 3 in the constructor): the accessor is matched by layout only; "
         "(10) the game's own walk (0x006b2060) counts the gap between two linked navmeshes as ground, and a route that stops short has its end pulled back by 2 x the radius (0x006b1970): about 1 path node in 1000 "
         "sits on no triangle, and a line that starts from such a node can run on over ground with no navmesh (the game's Havok controller would stop at a wall there; here nothing does); "
         "(11) a door with its own OnActivate script runs it for NPCs too and lets the walker through only when the script calls Activate (TESObjectREFR::Activate 0x00573170, g_bActActivated); a script that moves the walker itself (MoveToMarkerWithFade) clears the path (0x009dc980 fade-state test). Still off: the fade itself (the move is done at once, no fade out / in); a door whose script says no leaves the walker standing at it, as in the game"));

// ---------------------------------------------------------------- the navmesh data (NAVM), as the game keeps it
struct FTri { uint16 V[3] = {}; uint16 N[3] = { NoTri, NoTri, NoTri }; uint32 Flags = 0; };   // src: include/NavMeshTriangle.h: Vertices, Triangles (neighbour, or edge-link index when flag bit k is set), flags
struct FLink { uint32 Type = 0; int64 Mesh = 0; uint16 Tri = 0; };                          // src: EdgeExtraInfo {type, portal navmesh, triangle} (NVEX, 0x0068f460)
struct FMesh
{
    int64 Id = 0, Cell = 0;
    TArray<P3> V; TArray<FTri> T; TArray<FLink> L;
    bool bGrid = false; uint32 GridN = 0; float GridW = 0, GridH = 0; P3 GridMin = P3::ZeroVector, GridMax = P3::ZeroVector; TArray<TArray<uint16>> Grid;

    P3 Centre(uint16 Tr) const { const FTri& K = T[Tr]; return (V[K.V[0]] + V[K.V[1]] + V[K.V[2]]) * 0.333333f; }   // src: NavMesh::GetNavMeshData 0x00558220, exe data 0x0102f200 = 0.333333
    void Edge(uint16 Tr, int32 E, P3& A, P3& B) const { A = V[T[Tr].V[E]]; B = V[T[Tr].V[(E + 1) % 3]]; }            // src: 0x0068f0c0
    // src: NavMeshMath_IsPointInsideTriangle 0x006b9cf0: Diff = the triangle's height at the point - the point's z; false when outside or Diff > Above or Diff < -Below
    bool Inside(uint16 Tr, const P3& P, float& Diff, float Above, float Below) const
    {
        const P3 &A = V[T[Tr].V[0]], &B = V[T[Tr].V[1]], &C = V[T[Tr].V[2]];
        const float Den = (B.X - A.X) * (C.Y - A.Y) - (C.X - A.X) * (B.Y - A.Y); if (Den == 0) return false;
        const float X1 = B.X - P.X, X2 = C.X - P.X, Y1 = B.Y - P.Y, Y2 = C.Y - P.Y, Inv = 1.f / Den;
        const float W0 = (X1 * Y2 - X2 * Y1) * Inv; if (W0 < 0) return false;
        const float X0 = A.X - P.X, Y0 = A.Y - P.Y;
        const float W1 = (X2 * Y0 - X0 * Y2) * Inv; if (W1 < 0) return false;
        const float W2 = (X0 * Y1 - X1 * Y0) * Inv; if (W2 < 0) return false;
        const float D = W0 * A.Z + W1 * B.Z + W2 * C.Z - P.Z;
        if (D > Above || D < -Below) return false;
        Diff = D; return true;
    }
    // src: NavMesh::GetTriangleHeightAtPoint 0x00697980: Height is set whenever the point is inside in x, y; false when the point is over Above above it or over Below below it
    bool HeightAt(uint16 Tr, const P3& P, float Above, float Below, float& Height) const
    {
        const P3 &A = V[T[Tr].V[0]], &B = V[T[Tr].V[1]], &C = V[T[Tr].V[2]];
        const float Den = (B.X - A.X) * (C.Y - A.Y) - (C.X - A.X) * (B.Y - A.Y); if (Den == 0) return false;
        const float X1 = B.X - P.X, X2 = C.X - P.X, Y1 = B.Y - P.Y, Y2 = C.Y - P.Y, Inv = 1.f / Den;
        const float W0 = (X1 * Y2 - X2 * Y1) * Inv; if (W0 < 0) return false;
        const float X0 = A.X - P.X, Y0 = A.Y - P.Y;
        const float W1 = (X2 * Y0 - X0 * Y2) * Inv; if (W1 < 0) return false;
        const float W2 = (X0 * Y1 - X1 * Y0) * Inv; if (W2 < 0) return false;
        Height = W0 * A.Z + W1 * B.Z + W2 * C.Z;
        const float Dz = P.Z - Height;
        return !(Dz > Above) && !(-Below > Dz);
    }
    // src: NavMeshGrid::GetTriListAtPosition 0x0069d370 (null outside the grid's box); the cell index is row (from y) * count + column (from x): NavMeshGrid::GetCellIndex 0x00691260 / GetCellCoords 0x006912a0
    const TArray<uint16>* TriList(const P3& P) const
    {
        if (!bGrid || P.X < GridMin.X || P.X > GridMax.X || P.Y < GridMin.Y || P.Y > GridMax.Y) return nullptr;
        uint32 Col = uint32(FMath::FloorToFloat((P.X - GridMin.X) / GridW)), Row = uint32(FMath::FloorToFloat((P.Y - GridMin.Y) / GridH));
        if (Col >= GridN) Col = GridN - 1;
        if (Row >= GridN) Row = GridN - 1;
        const int32 I = int32(Row * GridN + Col);
        return Grid.IsValidIndex(I) ? &Grid[I] : nullptr;
    }
    // src: NavMesh::FindCrossedEdge 0x00698320: the first edge (not Ignore) the segment From -> To crosses, -1 = none
    int32 Crossed(uint16 Tr, int32 Ignore, const P3& From, const P3& To) const
    {
        const P3 Vs[3] = { V[T[Tr].V[0]], V[T[Tr].V[1]], V[T[Tr].V[2]] };
        for (int32 I = 0; I < 3; ++I)
        {
            if (I == Ignore) continue;
            const int32 J = I + 1 == 3 ? 0 : I + 1;
            const float A1 = (Vs[I].X - To.X) * (Vs[J].Y - To.Y) - (Vs[I].Y - To.Y) * (Vs[J].X - To.X);
            const float A2 = (Vs[I].X - From.X) * (Vs[J].Y - From.Y) - (Vs[I].Y - From.Y) * (Vs[J].X - From.X);
            const float A3 = (From.X - Vs[I].X) * (To.Y - Vs[I].Y) - (From.Y - Vs[I].Y) * (To.X - Vs[I].X);
            const float A4 = (From.X - Vs[J].X) * (To.Y - Vs[J].Y) - (From.Y - Vs[J].Y) * (To.X - Vs[J].X);
            if (A1 * A2 <= 0 && A3 * A4 <= 0) { if (A1 == 0 || A4 == 0) continue; return I; }
        }
        return -1;
    }
    P3 Normal(uint16 Tr) const { const P3 &A = V[T[Tr].V[0]], &B = V[T[Tr].V[1]], &C = V[T[Tr].V[2]]; P3 N = P3::CrossProduct(B - A, C - A); N.Normalize(); if (N.Z < 0) N = -N; return N; }   // the triangle's unit plane normal (NavMesh::GetPlaneNormal), up side
    // src: NavMesh::FindTriangleForLocation 0x00696a50: among the grid cell's triangles (flag 0x20 skipped) the one under the point: not over 180 below it, not over 64 above it (exe data 0x010240c0 = 64.0);
    //      the nearest in height wins, and one within 40 wins at once. The water test (the cell's water height + 50) is not built: see U_NavOff (1).
    uint16 FindTriangle(const P3& P) const
    {
        const TArray<uint16>* List = TriList(P); if (!List) return NoTri;
        uint16 Best = NoTri; float BestH = FLT_MAX;
        for (uint16 Tr : *List)
        {
            if (!T.IsValidIndex(Tr) || (T[Tr].Flags & 0x20)) continue;
            float D; if (!Inside(Tr, P, D, FLT_MAX, FLT_MAX)) continue;
            if (D < -180.f || D > 64.f) continue;
            D = FMath::Abs(D);
            if (D < BestH) { if (D < 40.f) return Tr; Best = Tr; BestH = D; }
        }
        return Best;
    }
    // src: NavMesh::FindClosestTriangleForLocation 0x00696cf0: a triangle the point is over (height test 180 / 64 as that function passes them), else the one whose centre is nearest.
    //      With no grid cell at the point it tries every triangle. bInside says which of the two it was.
    bool FindClosest(const P3& P, uint16& Out, bool& bInside) const
    {
        uint16 BestIn = NoTri, BestOut = NoTri; float BestD = FLT_MAX, BestSq = FLT_MAX;
        auto Try = [&](uint16 Tr, bool bSkipFlag) -> bool
        {
            if (bSkipFlag && (T[Tr].Flags & 0x20)) return false;
            float F;
            if (Inside(Tr, P, F, 180.f, 64.f)) { F = FMath::Abs(F); if (F < BestD) { if (F < 40.f) { BestIn = Tr; return true; } BestIn = Tr; BestD = F; } }
            else { const float Sq = (Centre(Tr) - P).SizeSquared(); if (Sq < BestSq) { BestOut = Tr; BestSq = Sq; } }
            return false;
        };
        if (const TArray<uint16>* List = TriList(P)) { for (uint16 Tr : *List) if (T.IsValidIndex(Tr) && Try(Tr, true)) break; }
        else for (int32 Tr = 0; Tr < T.Num(); ++Tr) if (Try(uint16(Tr), false)) break;
        if (BestIn != NoTri) { Out = BestIn; bInside = true; return true; }
        if (BestOut == NoTri) { Out = NoTri; bInside = false; return false; }
        Out = BestOut; bInside = false; return true;
    }
};

// One navmesh's entry in the NAVI record (the game's NavMeshInfo): where it is and which navmeshes and doors it joins.
struct FInfo
{
    int64 Mesh = 0, Space = 0; bool bExterior = false; int32 GX = 0, GY = 0; P3 Pos = P3::ZeroVector; float Pref = 0;
    bool bIsland = false; P3 IMin = P3::ZeroVector, IMax = P3::ZeroVector; TArray<P3> IV; TArray<FIntVector> IT;
    TArray<int64> Std, Preferred, Doors;
};
struct FAt { const FMesh* M = nullptr; uint16 T = NoTri; P3 P = P3::ZeroVector; bool Ok() const { return M && T != NoTri; } };   // a place on a triangle (PathingLocation)
struct FEdgePt { const FMesh* M = nullptr; uint16 T = NoTri; int32 E = -1; P3 P = P3::ZeroVector; };                              // NavMeshEdgePoint: navmesh, triangle, edge, position
struct FEdgeRef { const FMesh* M = nullptr; uint16 T = NoTri; int32 E = -1; };                                                   // NavMeshTriangleEdgeReference
struct FTriRef { const FMesh* M = nullptr; uint16 T = NoTri; };

// ---------------------------------------------------------------- 2D maths (staging/blk_006a0000_od.cpp)
// src: NavMeshMath_Find2DIntersectionStable 0x006ba240: where segment 1 meets segment 2 (the point is on segment 1)
bool Stable(const P3& S1, const P3& E1, const P3& S2, const P3& E2, P3& Out)
{
    const float A = (S1.X - E2.X) * (E1.Y - E2.Y) - (S1.Y - E2.Y) * (E1.X - E2.X);
    const float B = (S1.X - S2.X) * (E1.Y - S2.Y) - (S1.Y - S2.Y) * (E1.X - S2.X);
    const float C = (S2.X - S1.X) * (E2.Y - S1.Y) - (S2.Y - S1.Y) * (E2.X - S1.X);
    const float D = (S2.X - E1.X) * (E2.Y - E1.Y) - (S2.Y - E1.Y) * (E2.X - E1.X);
    if (A * B <= 0 && C * D <= 0) { if (A == 0 || D == 0) return false; Out = S1 + (C / (C - D)) * (E1 - S1); return true; }
    return false;
}
// src: NavMeshMath_Find2DIntersection_2 0x006ba100 (the point is on segment 1)
bool Cross2(const P3& S1, const P3& E1, const P3& S2, const P3& E2, P3& Out)
{
    const float F8 = (S1.X - E2.X) * (E1.Y - E2.Y) - (S1.Y - E2.Y) * (E1.X - E2.X);
    const float FC = (S1.X - S2.X) * (E1.Y - S2.Y) - (S1.Y - S2.Y) * (E1.X - S2.X);
    if (F8 * FC <= 0)
    {
        const float F14 = (S2.X - S1.X) * (E2.Y - S1.Y) - (S2.Y - S1.Y) * (E2.X - S1.X), F10 = (F14 + FC) - F8;
        if (F14 * F10 < 0) { Out = S1 + (F14 / (F14 - F10)) * (E1 - S1); return true; }
    }
    return false;
}
// src: 0x006ba550: the point of edge A-B on the line C-D, or the nearer end of the edge when the line misses it
P3 EdgeOnLine(const P3& A, const P3& B, const P3& C, const P3& D)
{
    if (A == B) return A;
    const float FB = (C.X - B.X) * (D.Y - B.Y) - (C.Y - B.Y) * (D.X - B.X), FA = (C.X - A.X) * (D.Y - A.Y) - (C.Y - A.Y) * (D.X - A.X);
    const P3 R = A + (FA / (FA - FB)) * (B - A);
    if (FB * FA > 0) return (R - A).SizeSquared() < (R - B).SizeSquared() ? A : B;
    return R;
}
// src: GetClosestPointOnSegment 0x006b9c20 / DistanceToSegment 0x006b9b10
P3 ClosestOnSeg(const P3& P, const P3& A, const P3& B)
{
    const P3 D = B - A; const double Dot = P3::DotProduct(P - A, D); if (Dot <= 0) return A;
    const double Len = P3::DotProduct(D, D); if (Len <= Dot) return B;
    return A + float(Dot / Len) * D;
}
float DistToSeg(const P3& P, const P3& A, const P3& B) { return (P - ClosestOnSeg(P, A, B)).Size(); }
float XYLen(const P3& V) { return FMath::Sqrt(V.X * V.X + V.Y * V.Y); }
float XYSq(const P3& V) { return V.X * V.X + V.Y * V.Y; }

// ---------------------------------------------------------------- the game's A* (AStarSearch<N, L>)
// src: CreateOrUpdateNode 0x006a7e00 (a known node is taken again only when the new cost is lower), ComputePath 0x006a8010 (pop, goal test, connections; the best node so far = the lowest fitness),
//      Search 0x006a7d60 (no goal: the path to the best node), fitness = cost + heuristic (0x006b9710). The game's open list is a bucket list sorted by that sum (0x006a83f0): a heap gives the same order but for ties.
template <typename FData> struct TAStar
{
    struct FN { uint64 Key = 0; float G = 0, H = 0; int32 Parent = -1; bool bOpen = false; FData D; };
    struct FO { float F; float G; int32 I; bool operator<(const FO& O) const { return F < O.F; } };
    TArray<FN> Nodes; TMap<uint64, int32> Index; TArray<FO> Open; int32 Best = -1;
    int32 CreateOrUpdate(uint64 Key, float G, int32& Out)      // 0 new, 1 updated, 2 the old cost is better
    {
        if (const int32* I = Index.Find(Key)) { if (Nodes[*I].G > G) { Nodes[*I].G = G; Out = *I; return 1; } return 2; }
        Out = Nodes.AddDefaulted(); Nodes[Out].Key = Key; Nodes[Out].G = G; Index.Add(Key, Out); return 0;
    }
    void Push(int32 I) { Nodes[I].bOpen = true; Open.HeapPush({ Nodes[I].G + Nodes[I].H, Nodes[I].G, I }); }
    int32 Pop()
    {
        while (Open.Num()) { FO O; Open.HeapPop(O, EAllowShrinking::No); if (Nodes[O.I].bOpen && Nodes[O.I].G == O.G) { Nodes[O.I].bOpen = false; return O.I; } }
        return -1;
    }
    void Linked(int32 I, int32 Parent) { Nodes[I].Parent = Parent; Push(I); if (Best < 0 || Nodes[I].G + Nodes[I].H < Nodes[Best].G + Nodes[Best].H) Best = I; }
    void Chain(int32 End, TArray<int32>& Out) const { Out.Reset(); for (int32 I = End, Guard = 0; I >= 0 && Guard < 1000000; I = Nodes[I].Parent, ++Guard) Out.Insert(I, 0); }
};

// ---------------------------------------------------------------- everything loaded from the files, per open game
struct FDoorFacts { bool bRead = false; int64 PortalMesh = 0; bool bMinimalUse = false; };
struct FNav
{
    UNvGameReader* Reader = nullptr; int32 Generation = -1; UNvGame* Game = nullptr;
    TMap<int64, TUniquePtr<FMesh>> Meshes; TMap<int64, FInfo> Infos; TSet<int64> Worlds;
    TMap<int64, TArray<int64>> Interior; TMap<uint64, TArray<int64>> Exterior; TMap<int64, FDoorFacts> Doors;
    double LargeRadius = -1; int32 BadMeshes = 0, NaviRecords = 0, NaviEntries = 0, NaviLinks = 0; FString NaviNote;
    TMap<int64, float> Width; TMap<int64, FString> WidthWhy;                   // per actor: its width (bound box x 2 x scale), -1 = none, and why

    static uint64 ExtKey(int64 World, int32 X, int32 Y) { return (uint64(uint32(World)) << 32) | (uint64(uint16(int16(X))) << 16) | uint64(uint16(int16(Y))); }
    void Open(UNvGame& G)
    {
        Reader = G.Reader; Generation = Reader->Generation; Game = &G; Meshes.Reset(); Infos.Reset(); Interior.Reset(); Exterior.Reset(); Doors.Reset(); Worlds.Reset(); Width.Reset(); WidthWhy.Reset(); BadMeshes = 0;
        for (int64 W : Reader->ListRecords(TEXT("WRLD"))) Worlds.Add(W);
        NaviRecords = 0; NaviEntries = 0; NaviLinks = 0; NaviNote.Reset();
        for (const FNvRecord& Rec : Reader->ReadNavInfos())                       // src: NavMeshInfoMap::LoadNavMeshInfoMap 0x006b5d80 runs once per plugin file: every plugin's NAVI adds its entries to the one map
        {
            FString E; NvForms::FNavInfo I;
            ++NaviRecords; if (!NvForms::NvReadNavInfo(*Reader, Rec, I, E)) { NaviNote += E + TEXT(" "); continue; }
            NaviEntries += I.Entries.Num(); NaviLinks += I.Connections.Num(); NaviNote += FString::Printf(TEXT("%s %d; "), *Rec.Plugin, I.Entries.Num());
            for (const auto& En : I.Entries)                                    // NVMI: src NavMeshInfo::LoadNavMeshInfo (navmeshinfo.cpp), fields as NvReadNavInfo names them
            {
                FInfo& F = Infos.FindOrAdd(En.Navmesh); F.Mesh = En.Navmesh; F.Space = En.Location; F.bExterior = Worlds.Contains(En.Location); F.GX = En.GridX; F.GY = En.GridY;
                F.Pos = P3(En.Approx); F.Pref = En.PreferredPercent; F.bIsland = En.IsIsland; F.IMin = P3(En.IslandMin); F.IMax = P3(En.IslandMax);
                F.IV.Reset(); for (const FVector& V : En.IslandVertices) F.IV.Add(P3(V)); F.IT = En.IslandTriangles;
            }
            for (const auto& C : I.Connections)                                 // NVCI: src NavMeshInfo::LoadSerializedData 0x006b51a0 (connected, preferred, doors)
                if (FInfo* F = Infos.Find(C.Navmesh)) { F->Std = C.Standard; F->Preferred = C.Preferred; F->Doors = C.DoorLinks; }
        }
        for (const auto& K : Infos)
            if (K.Value.bExterior) Exterior.FindOrAdd(ExtKey(K.Value.Space, K.Value.GX, K.Value.GY)).Add(K.Key); else Interior.FindOrAdd(K.Value.Space).Add(K.Key);
        double V = 0; LargeRadius = G.Script.GameSetting(TEXT("fPathingLargeActorRadius"), V) || NvGmstDefault(TEXT("fPathingLargeActorRadius"), V) ? V : -1;   // see U_NavOff (5)
    }
    const FMesh* Mesh(int64 Id)
    {
        if (const TUniquePtr<FMesh>* M = Meshes.Find(Id)) return M->Get();
        TUniquePtr<FMesh>& Slot = Meshes.Add(Id);
        FNvRecord Rec; FString E; NvForms::FNavMesh N;
        if (!Reader->ReadRecord(Id, Rec, E) || Rec.Signature != TEXT("NAVM") || !NvForms::NvReadNavMesh(*Reader, Rec, N, E)) { ++BadMeshes; return nullptr; }
        FMesh* M = new FMesh; Slot.Reset(M); M->Id = Id; M->Cell = N.Cell;
        M->V.Reserve(N.Vertices.Num()); for (const FVector& V : N.Vertices) M->V.Add(P3(V));
        M->T.Reserve(N.Triangles.Num());
        for (const NvForms::FNavTriangle& T : N.Triangles)
        {
            FTri& K = M->T.AddDefaulted_GetRef();
            for (int32 I = 0; I < 3; ++I) { K.V[I] = T.V[I]; K.N[I] = uint16(T.Edge[I]); }
            K.Flags = uint32(T.Flags) | (uint32(T.CoverFlags) << 16);            // src: NavMeshTriangle m_uiTriangleFlags (+0x0C, 32 bits): the NVTR flags word then the cover word
            for (int32 I = 0; I < 3; ++I) if (K.V[I] >= N.Vertices.Num()) { M->T.Pop(); ++BadMeshes; Slot.Reset(); return nullptr; }
        }
        for (const auto& L : N.EdgeLinks) M->L.Add({ L.Type, L.Navmesh, L.Triangle });
        if (N.HasGrid && N.GridDivisor > 0 && N.GridMaxX > 0 && N.GridMaxY > 0)
        {   // NVGD: src NavMeshGrid (include/NavMeshGrid.h): count, cell width, cell height, the box, the triangle list of each cell
            M->bGrid = true; M->GridN = N.GridDivisor; M->GridW = N.GridMaxX; M->GridH = N.GridMaxY; M->GridMin = P3(N.GridMin); M->GridMax = P3(N.GridMax); M->Grid = N.GridCells;
        }
        return M;
    }
    const FInfo* Info(const FMesh* M) const { return M ? Infos.Find(M->Id) : nullptr; }

    // src: NavMesh::FindAdjacentEdge 0x0068f460: across a plain edge, or through an edge link to the triangle of another navmesh that links back
    bool Adjacent(const FMesh* M, uint16 T, int32 E, const FMesh*& OM, uint16& OT, int32& OE)
    {
        if (!M || !M->T.IsValidIndex(T)) return false;
        const FTri& K = M->T[T]; if (K.N[E] == NoTri) return false;
        if (K.Flags & (1u << E))
        {
            if (!M->L.IsValidIndex(K.N[E])) return false;
            const FLink& L = M->L[K.N[E]]; if (!L.Mesh) return false;
            const FMesh* O = Mesh(L.Mesh); if (!O || !O->T.IsValidIndex(L.Tri)) return false;
            const FTri& A = O->T[L.Tri];
            for (int32 Q = 0; Q < 3; ++Q)
                if ((A.Flags & (1u << Q)) && O->L.IsValidIndex(A.N[Q]) && O->L[A.N[Q]].Mesh == M->Id && O->L[A.N[Q]].Tri == T) { OM = O; OT = L.Tri; OE = Q; return true; }
            return false;
        }
        if (!M->T.IsValidIndex(K.N[E])) return false;
        const FTri& A = M->T[K.N[E]];
        for (int32 R = 0; R < 3; ++R) if (!(A.Flags & (1u << R)) && A.N[R] == T) { OM = M; OT = K.N[E]; OE = R; return true; }
        return false;
    }
    bool Ledge(const FMesh* M, uint16 T, int32 E) const { const FTri& K = M->T[T]; return (K.Flags & (1u << E)) && M->L.IsValidIndex(K.N[E]) && M->L[K.N[E]].Type == 1; }   // src: 0x006a6fa0 / 0x006b2060: edge link type 1 is never crossed
    bool NoLarge(const NvNav::FWalker& W, const FMesh* M, uint16 T) const { return LargeRadius >= 0 && W.Radius > LargeRadius && (M->T[T].Flags & 0x10); }                    // src: 0x006a6fa0 / 0x006b2060: radius > the setting and the triangle's flag 0x10

    // src: NavMeshBounds ContainsPoint 0x0069bea0 (an island's box, 180 above and below, then its own triangles with the box height as the height window)
    static bool IslandHolds(const FInfo& I, const P3& P)
    {
        if (!(P.X >= I.IMin.X && P.X <= I.IMax.X && P.Y >= I.IMin.Y && P.Y <= I.IMax.Y && I.IMin.Z - 180.f <= P.Z && I.IMax.Z + 180.f >= P.Z)) return false;
        if (I.IV.IsEmpty()) return true;
        const float H = I.IMax.Z - I.IMin.Z;
        for (const FIntVector& K : I.IT)
        {
            if (!I.IV.IsValidIndex(K.X) || !I.IV.IsValidIndex(K.Y) || !I.IV.IsValidIndex(K.Z)) continue;
            FMesh One; One.V = { I.IV[K.X], I.IV[K.Y], I.IV[K.Z] }; FTri& T = One.T.AddDefaulted_GetRef(); T.V[0] = 0; T.V[1] = 1; T.V[2] = 2;
            float D; if (One.Inside(0, P, D, H, H)) return true;
        }
        return false;
    }
    // src: NavMeshBounds::DistanceFromPointToBounds 0x0069c070, squared: 0 over one of the bounds' own triangles, else to the nearest point of their edges.
    //      Bounds with no triangles of their own: only "inside the box = 0" is read; outside it they are not picked (FLT_MAX).
    static float IslandDistSq(const FInfo& I, const P3& P)
    {
        if (I.IV.IsEmpty()) return P.X >= I.IMin.X && P.X <= I.IMax.X && P.Y >= I.IMin.Y && P.Y <= I.IMax.Y && P.Z >= I.IMin.Z && P.Z <= I.IMax.Z ? 0.f : FLT_MAX;
        const float H = I.IMax.Z - I.IMin.Z; float Best = FLT_MAX;
        for (const FIntVector& K : I.IT)
        {
            if (!I.IV.IsValidIndex(K.X) || !I.IV.IsValidIndex(K.Y) || !I.IV.IsValidIndex(K.Z)) continue;
            const P3 Tv[3] = { I.IV[K.X], I.IV[K.Y], I.IV[K.Z] };
            FMesh One; One.V = { Tv[0], Tv[1], Tv[2] }; FTri& T = One.T.AddDefaulted_GetRef(); T.V[0] = 0; T.V[1] = 1; T.V[2] = 2;
            float D; if (One.Inside(0, P, D, H, H)) return D * D;
            for (int32 J = 0; J < 3; ++J) Best = FMath::Min(Best, (P - ClosestOnSeg(P, Tv[J], Tv[(J + 1) % 3])).SizeSquared());
        }
        return Best;
    }
    // src: 0x006ddc00: a point that is not over its triangle moves to 0.9 x (where the line centre -> point leaves the triangle) + 0.1 x the centre (FindEdgeIntersection 0x00698160)
    static void MoveOn(const FMesh* M, uint16 T, P3& P)
    {
        const P3 C = M->Centre(T);
        for (int32 J = 0; J < 3; ++J)
        {
            P3 A, B; M->Edge(T, J, A, B); if (A == B) continue;
            P3 Hit; if (Stable(A, B, C, P, Hit)) { P = Hit * 0.9f + C * 0.1f; return; }
        }
    }
    // The exact triangle under a point (PathingLocation::FindContainingTriangle 0x006dd6f0), no moving.
    FAt Exact(int64 Space, const P3& P)
    {
        FAt R; R.P = P;
        if (Worlds.Contains(Space))
        {   // an exterior: the navmeshes of the point's own cell (4096 units a cell: the NVMI grid x, y), the first that has a triangle under the point
            if (const TArray<int64>* Ms = Exterior.Find(ExtKey(Space, FMath::FloorToInt(P.X / 4096.f), FMath::FloorToInt(P.Y / 4096.f))))
                for (int64 Id : *Ms) if (const FMesh* M = Mesh(Id)) { const uint16 T = M->FindTriangle(P); if (T != NoTri) { R.M = M; R.T = T; return R; } }
            return R;
        }
        const TArray<int64>* Ms = Interior.Find(Space); if (!Ms) return R;
        const FMesh* Pick = nullptr;
        for (int64 Id : *Ms) { const FInfo& I = Infos[Id]; if (I.bIsland && IslandHolds(I, P)) { Pick = Mesh(Id); break; } }      // a navmesh whose bounds hold the point
        if (!Pick)
        {   // else the navmesh whose bounds are nearest, within 128 units (exe data 0x0106cd60 = 16384 = 128 x 128); else the navmesh that has no bounds (the last one: noBoundsIndex)
            float Near = FLT_MAX; int64 NearId = 0, NoBounds = 0;
            for (int64 Id : *Ms) { const FInfo& I = Infos[Id]; if (!I.bIsland) { NoBounds = Id; continue; } const float D = IslandDistSq(I, P); if (D < Near) { Near = D; NearId = Id; } }
            Pick = Near < 16384.f ? Mesh(NearId) : NoBounds ? Mesh(NoBounds) : nullptr;
        }
        if (Pick) { R.M = Pick; R.T = Pick->FindTriangle(P); }
        return R;
    }
    // The triangle for a point, moving the point onto the navmesh when it is off it (0x006dd6f0, then PathingLocation::IsPathingLocationValid 0x006ddc00).
    FAt Locate(int64 Space, const P3& P)
    {
        FAt R = Exact(Space, P); if (R.Ok()) return R;
        if (R.M)
        {   // a navmesh but no triangle: the closest triangle of that navmesh
            bool bIn = false; uint16 T = NoTri;
            if (!R.M->FindClosest(P, T, bIn)) { R.M = nullptr; return R; }
            R.T = T; if (!bIn) MoveOn(R.M, T, R.P);
            return R;
        }
        if (!Worlds.Contains(Space)) return R;
        const TArray<int64>* Ms = Exterior.Find(ExtKey(Space, FMath::FloorToInt(P.X / 4096.f), FMath::FloorToInt(P.Y / 4096.f))); if (!Ms) return R;
        float Nearest = FLT_MAX; const FMesh* BestM = nullptr; uint16 BestT = NoTri; bool bValid = false;
        for (int64 Id : *Ms)
        {
            const FMesh* M = Mesh(Id); if (!M) continue;
            uint16 T = NoTri; bool bIn = false; if (!M->FindClosest(P, T, bIn)) continue;
            if (bIn) { R.M = M; R.T = T; return R; }
            const P3 To = P - M->Centre(T); const float D = XYSq(To);
            const bool bGood = To.Z < 180.f && To.Z > -64.f;                     // src: 0x006ddc00 (the land-height term bClose is not built: U_NavOff (6))
            if (bValid) { if (bGood && D < Nearest) { Nearest = D; BestT = T; BestM = M; } }
            else if (bGood) { Nearest = D; BestT = T; BestM = M; bValid = true; }
            else if (D < Nearest) { Nearest = D; BestT = T; BestM = M; }
        }
        if (BestM) { R.M = BestM; R.T = BestT; MoveOn(BestM, BestT, R.P); }
        return R;
    }
    const FDoorFacts& Door(int64 Ref)
    {
        FDoorFacts& D = Doors.FindOrAdd(Ref); if (D.bRead) return D;
        D.bRead = true; FNvRecord Rec; FString E; NvForms::FRef R;
        if (Reader->ReadRecord(Ref, Rec, E) && NvForms::NvReadRef(*Reader, Rec, R, E))
        {
            if (R.HasNavDoor) D.PortalMesh = R.NavDoorNavmesh;                   // src: ExtraNavMeshPortal (XNDP): the navmesh this door stands on
            FNvRecord B; NvForms::FWorldObject O;
            if (Reader->ReadRecord(R.Base, B, E) && NvForms::NvReadWorldObject(*Reader, B, O, E) && O.DoorFlags.IsSet()) D.bMinimalUse = (O.DoorFlags.GetValue() & 8) != 0;   // src: tesobjectdoor.cpp 0x... cFlags & 8 (the "minimal use" door flag)
        }
        return D;
    }
};
FNav& Nav(UNvGame& G) { static FNav N; if (N.Reader != G.Reader || N.Generation != G.Reader->Generation) N.Open(G); N.Game = &G; return N; }
uint64 TriKey(const FMesh* M, uint16 T) { return (uint64(M->Id) << 16) | T; }

// ---------------------------------------------------------------- which navmeshes and doors to go through (NavMeshInfoSearch)
struct FRouteStep { int64 Mesh = 0, Door = 0; };       // Door: the door (in the navmesh before) used to get into this one, 0 = an edge link
// src: NavMeshInfoSearch::SetupNavMeshSearch 0x006b8c50 + CollectConnections 0x006b8490 + HasReachedGoal 0x006b8c20
bool InfoSearch(FNav& N, const FAt& Start, const FAt& Goal, TArray<FRouteStep>& Out)
{
    struct FD { int64 Mesh = 0, Door = 0; };
    TAStar<FD> A; UNvGame& G = *N.Game;
    const FInfo* SI = N.Info(Start.M); const FInfo* GI = N.Info(Goal.M); if (!SI || !GI) return false;
    const bool bHeur = SI->bExterior && GI->bExterior && SI->Space == GI->Space;             // the same worldspace: the heuristic is the distance to the goal x 0.1, else 1
    int32 I0; A.CreateOrUpdate(uint64(SI->Mesh), 0, I0); A.Nodes[I0].H = bHeur ? (Goal.P - SI->Pos).Size() * 0.1f : 1.f; A.Nodes[I0].D.Mesh = SI->Mesh; A.Push(I0); A.Best = I0;
    int32 End = -1;
    for (int32 Guard = 0; Guard < 200000; ++Guard)
    {
        const int32 Cur = A.Pop(); if (Cur < 0) break;
        const int64 CurMesh = A.Nodes[Cur].D.Mesh;
        if (CurMesh == GI->Mesh) { End = Cur; break; }
        const FInfo* CI = N.Infos.Find(CurMesh); if (!CI) continue;
        const float G0 = A.Nodes[Cur].G, H0 = A.Nodes[Cur].H;
        const float Mult = FMath::Clamp(1.f - CI->Pref * 100.f, 0.1f, 1.f);                    // src: 0x006b8490: 1 - the navmesh's stored value (NVMI's last float) x 100, clamped 0.1 .. 1
        const P3 From = CurMesh == SI->Mesh ? Start.P : CI->Pos;
        auto Plain = [&](const TArray<int64>& List, float Times)
        {
            for (int64 Next : List)
            {
                const FInfo* NI = N.Infos.Find(Next); if (!NI) continue;
                const P3 To = Next == GI->Mesh ? Goal.P : NI->Pos;
                const float Cost = (To - From).Size() * Mult * Times + G0;
                int32 K; const int32 R = A.CreateOrUpdate(uint64(Next), Cost, K); if (R == 2) continue;
                if (R == 0) { A.Nodes[K].D.Mesh = Next; A.Nodes[K].H = bHeur ? (Goal.P - NI->Pos).Size() * 0.1f : 1.f; }
                A.Nodes[K].D.Door = 0; A.Linked(K, Cur);
            }
        };
        Plain(CI->Std, 3.f);                                                               // connected navmeshes: distance x 3
        Plain(CI->Preferred, 1.f);                                                         // preferred connections: distance x 1
        for (int64 DoorId : CI->Doors)
        {
            if (!DoorId) continue;
            const FNvRefState& D = G.Ref(DoorId); if (!D.bLoaded || !G.IsEnabled(DoorId)) continue;
            if (D.bLocked) continue;                                                      // DEFAULT_LOCKS: a locked door is skipped (CanUnlockDoor: U_NavOff (3))
            const float DoorCost = N.Door(DoorId).bMinimalUse ? 409600.f : 0.f;            // src: 0x006b8490 with TESObjectDOOR flag 8
            if (!D.TeleportRef) continue;
            const FNvRefState& L = G.Ref(D.TeleportRef); if (!L.bLoaded) continue;
            const int64 Next = N.Door(D.TeleportRef).PortalMesh; const FInfo* NI = Next ? N.Infos.Find(Next) : nullptr; if (!NI) continue;
            const P3 To = Next == GI->Mesh ? Goal.P : NI->Pos;
            float Cost = ((P3(L.Pos) - From).Size() + (To - P3(D.Pos)).Size()) * Mult * 3.f + G0 + DoorCost;
            int32 K; const int32 R = A.CreateOrUpdate(uint64(Next), Cost, K); if (R == 2) continue;
            if (R == 0) { A.Nodes[K].D.Mesh = Next; A.Nodes[K].H = bHeur ? H0 * 2.f : 1.f; }
            A.Nodes[K].D.Door = DoorId; A.Linked(K, Cur);
        }
    }
    if (End < 0) return false;
    TArray<int32> Ch; A.Chain(End, Ch); Out.Reset();
    for (int32 I : Ch) Out.Add({ A.Nodes[I].D.Mesh, A.Nodes[I].D.Door });
    return true;
}

// ---------------------------------------------------------------- the search over triangles (NavMeshSearch)
// src: NavMeshSearch::ComputePath 0x006a6b70 (start heuristic = the full distance, others 0.01 x the distance to the goal's centre: SetSearchNodeTriangle 0x006a6ef0),
//      FindEdgeConnections 0x006a6fa0 (the costs), HasReachedGoal 0x006a79c0 (the goal triangle itself; the wide-actor rule is off: U_NavOff (4)).
// Exe data: 0x01016410 = 100 (bad edge / minimal-use door), 0x01016408 = 0.01 (triangle flag 0x40), 0x010231a0 = 512 and 0x01011588 = 0.5 (narrow edge), 0x0101712c = 5 and 0x0101e570 = 4 (water).
bool TriSearch(FNav& N, const NvNav::FWalker& W, const FAt& Start, const FAt& Goal, const TSet<int64>* Allowed, const TArray<FEdgeRef>& Bad, TArray<FTriRef>& Tris, TArray<FEdgeRef>& Links)
{
    struct FD { const FMesh* M = nullptr; uint16 T = NoTri; P3 C = P3::ZeroVector; FEdgeRef Link; };
    TAStar<FD> A; Tris.Reset(); Links.Reset();
    const P3 GC = Goal.M->Centre(Goal.T), SC = Start.M->Centre(Start.T);
    int32 I0; A.CreateOrUpdate(TriKey(Start.M, Start.T), 0, I0); A.Nodes[I0].H = (SC - GC).Size(); A.Nodes[I0].D = { Start.M, Start.T, SC, {} }; A.Push(I0); A.Best = I0;
    int32 End = -1;
    for (int32 Guard = 0; Guard < 400000; ++Guard)                                         // UE-side guard against a runaway search, not a game value
    {
        const int32 Cur = A.Pop(); if (Cur < 0) break;
        const FD CD = A.Nodes[Cur].D;
        if (CD.M == Goal.M && CD.T == Goal.T) { End = Cur; break; }
        const float G0 = A.Nodes[Cur].G;
        for (int32 E = 0; E < 3; ++E)
        {
            const FTri& CT = CD.M->T[CD.T];
            if (Allowed && (CT.Flags & (1u << E)) && CD.M->L.IsValidIndex(CT.N[E]) && !Allowed->Contains(CD.M->L[CT.N[E]].Mesh)) continue;   // a link to a navmesh that is not on the route
            const FMesh* NM; uint16 NT; int32 NE;
            if (!N.Adjacent(CD.M, CD.T, E, NM, NT, NE)) continue;
            if (N.Ledge(CD.M, CD.T, E)) continue;
            if (NM == CD.M && NT == CD.T) continue;
            if (N.NoLarge(W, NM, NT)) continue;
            float Stance = 1.f;
            const bool bNextWater = (NM->T[NT].Flags & 0x200) != 0, bCurWater = (CT.Flags & 0x200) != 0;
            if (!W.bSwims && !W.bFlies) { if (bNextWater) continue; }
            else if (bNextWater != bCurWater) Stance = 5.f;
            else if (bNextWater) Stance = 4.f;
            float Revisit = 1.f;
            for (const FEdgeRef& B : Bad) if (B.T == CD.T && B.M == CD.M && B.E == E) { Revisit = 100.f; break; }
            const P3 NC = NM->Centre(NT);
            float Base = XYLen(NC - CD.C);
            if (NM->T[NT].Flags & 0x40) Base *= 0.01f;
            P3 EA, EB; NM->Edge(NT, NE, EA, EB);
            Base *= FMath::Clamp(1.f - XYLen(EA - EB) / 512.f, 0.f, 1.f) * 0.5f + 0.5f;
            Base *= Stance; Base *= Revisit;
            Base += G0;
            int32 K; const int32 R = A.CreateOrUpdate(TriKey(NM, NT), Base, K); if (R == 2) continue;
            if (R == 0) { A.Nodes[K].D.M = NM; A.Nodes[K].D.T = NT; A.Nodes[K].D.C = NC; A.Nodes[K].H = (NC - GC).Size() * 0.01f; }
            A.Nodes[K].D.Link = { CD.M, CD.T, E }; A.Linked(K, Cur);
        }
    }
    const int32 Use = End >= 0 ? End : A.Best;                                              // src: 0x006a7d60: no goal -> the path to the best node
    if (Use < 0) return false;
    TArray<int32> Ch; A.Chain(Use, Ch);
    for (int32 I = 0; I < Ch.Num(); ++I) { Tris.Add({ A.Nodes[Ch[I]].D.M, A.Nodes[Ch[I]].D.T }); if (I > 0) Links.Add(A.Nodes[Ch[I]].D.Link); }   // src: GetPathToNode 0x006a8290
    return End >= 0;
}

// ---------------------------------------------------------------- angles as (cos, sin) pairs (the game's AngleSinCos)
struct FAng { float C = 1, S = 0; };
FAng AngOf(float Rad) { return { FMath::Cos(Rad), FMath::Sin(Rad) }; }                     // src: 0x006a04e0
FAng AngAdd(const FAng& A, const FAng& B) { return { A.C * B.C - A.S * B.S, A.S * B.C + A.C * B.S }; }   // src: 0x006a0520 / 0x006a0e90
FAng AngSub(const FAng& A, const FAng& B) { return { A.C * B.C + A.S * B.S, A.S * B.C - A.C * B.S }; }   // src: 0x006a0580
float AngRad(const FAng& A) { return FMath::Atan2(A.S, A.C); }                              // src: 0x006a0840
P3 OnCircle(const FAng& A, float R) { return P3(R * A.C, R * A.S, 0); }                     // src: 0x0069e0c0
int32 Quad(const FAng& A) { int32 R = 0; if (A.S < 0) R ^= 3; if (A.C < 0) R ^= 1; return R; }   // src: GetSignFlags 0x00698680
bool AngLE(const FAng& A, const FAng& B) { const int32 X = Quad(A), Y = Quad(B); if (X < Y) return true; if (X > Y) return false; return (X == 0 || X == 3) ? A.S <= B.S : A.S >= B.S; }   // src: 0x006a06f0
struct FArc
{
    FAng Start, End; int32 Dir = CCW;
    bool Within(const FAng& A) const { const FAng& F = Dir == CCW ? Start : End; const FAng& L = Dir == CCW ? End : Start; return AngLE(AngSub(A, F), AngSub(L, F)); }   // src: 0x006a0660
    float Length(float R) const { const float A = AngRad(AngSub(End, Start)); if (Dir == CCW) return A < 0 ? (A + TwoPi) * R : A * R; return A < 0 ? -A * R : (TwoPi - A) * R; }   // src: 0x006a07a0
};
struct FTan { int32 Dir = CCW; FAng Start, End; };
// src: NavMeshPOVSearch::FindSphereTangents 0x006bb570: the tangent lines from circle A (walked round in Dir) to circle B: the outer one, then the crossing one
int32 SphereTangents(const P3& CA, float RA, const P3& CB, float RB, int32 Dir, FTan Out[2])
{
    int32 N = 0; P3 R1 = CB - CA; float Delta = RA, Count = RB;
    if (RB != 0) { Count = 1.f; Delta = RA / RB; R1 *= 1.f / RB; }
    else if (RA != 0) { Delta = 1.f; Count = RB / RA; R1 *= 1.f / RA; }
    const float R2 = XYSq(R1); if (R2 == 0) return 0;
    const float Diff = Delta - Count, D2 = Diff * Diff;
    if (R2 >= D2)
    {
        const float Inv = 1.f / R2, S = FMath::Sqrt(R2 - D2);
        if (Dir == CCW) { Out[N].Dir = CCW; Out[N].Start = { (Diff * R1.X + R1.Y * S) * Inv, (Diff * R1.Y - R1.X * S) * Inv }; }
        else { Out[N].Dir = CW; Out[N].Start = { (Diff * R1.X - R1.Y * S) * Inv, (Diff * R1.Y + R1.X * S) * Inv }; }
        Out[N].End = Out[N].Start; ++N;
    }
    const float Sum = Delta + Count, S2 = Sum * Sum;
    if (R2 >= S2)
    {
        const float Inv = 1.f / R2, S = FMath::Sqrt(R2 - S2);
        if (Dir == CCW) { Out[N].Dir = CW; Out[N].Start = { (Sum * R1.X + R1.Y * S) * Inv, (Sum * R1.Y - R1.X * S) * Inv }; }
        else { Out[N].Dir = CCW; Out[N].Start = { (Sum * R1.X - R1.Y * S) * Inv, (Sum * R1.Y + R1.X * S) * Inv }; }
        Out[N].End = { -Out[N].Start.C, -Out[N].Start.S }; ++N;
    }
    return N;
}
// src: IntersectLineCircle 0x006bac20, as CalculatePathCost 0x006b2c00 uses it: the part of the segment inside the circle. Type 0 / 3 none, 5 all of it, 4 both ends cut, 1 from the start, 2 to the end.
int32 SegInCircle(const P3& Ctr, float Radius, const P3& S, const P3& E, float& T1, float& T2)
{
    const float Eps = 0.001f;                                                              // exe data 0x01017d00
    if (Radius <= 0) return 0;
    const float SX = (S.X - Ctr.X) / Radius, SY = (S.Y - Ctr.Y) / Radius, DX = (E.X - Ctr.X) / Radius - SX, DY = (E.Y - Ctr.Y) / Radius - SY;
    const bool bUseX = (DY == 0 && DX != 0) ? true : (DY != 0 && DX == 0) ? false : FMath::Abs(DX) > FMath::Abs(DY);
    const float Inv = 1.f / (bUseX ? DX : DY), Slope = (bUseX ? DY : DX) * Inv, Icpt = bUseX ? SY - Slope * SX : SX - Slope * SY;
    const float Coef = Slope * Slope + 1.f, Disc = Coef - Icpt * Icpt;
    if (Disc < -Eps) return 0;
    const float S0 = bUseX ? SX : SY, D0 = bUseX ? DX : DY;
    int32 Type; float P1, P2;
    if (Disc < Eps) { Type = 3; const float U = -Icpt * Slope / Coef; P1 = P2 = (U - S0) * Inv; }
    else
    {
        Type = 4; const float Root = FMath::Sqrt(Disc), UP = (-Icpt * Slope + Root) / Coef, UN = (-Icpt * Slope - Root) / Coef;
        if (D0 < 0) { P1 = (UP - S0) * Inv; P2 = (UN - S0) * Inv; } else { P1 = (UN - S0) * Inv; P2 = (UP - S0) * Inv; }
    }
    auto Valid = [&](float P) { return P >= -Eps && P <= 1.f + Eps; };
    if (Type == 3) { if (!Valid(P1)) return 0; T1 = P1; return 3; }
    const bool bA = Valid(P1), bB = Valid(P2);
    if (bA && bB) { T1 = P1; T2 = P2; return 4; }
    if (bA) { T1 = P1; return 2; }
    if (bB) { T1 = P2; return 1; }
    return SX * SX + SY * SY < 1.f ? 5 : 0;
}

// ---------------------------------------------------------------- the corner rounding (PathSmootherPOVSearch)
// The triangle chain's left and right corner points become circles ("POVs") of radius = the actor's radius x 1.2; the path is the cheapest chain of tangent lines and arcs
// from the start to the goal that stays on the navmesh. Each tangent line becomes two path nodes with tangents for the curve.
struct FPov { int32 Type = -1; P3 Centre = P3::ZeroVector; float Radius = 0; FEdgeRef Edge; float Weight = 1.f; uint32 ListIndex = 0, RefIndex = 0xFFFFFFFFu; uint16 Vertex = NoTri; };
struct FSeg { FAng Start, End; FEdgePt A, B; };                                              // NavMeshEdgeSegment: one tangent line (A -> B) with its angle on the circle it leaves and on the one it reaches
struct FRec { const FMesh* M = nullptr; uint16 Vtx = 0; FEdgeRef Edge; uint32 RefIndex = 0, ListIndex = 0; int32 Pov = -1; };   // PathSmootherPOVSearch::NavMeshEdgeRecord
struct FSmooth
{
    FNav& N; const NvNav::FWalker& W; float AvoidCost = 7.f;                                 // src: ini [Pathfinding] fPOVSmootherAvoidNodeCost, exe default 0x01018f98 = 7 (the game's Fallout_default.ini holds no value)
    const TArray<FTriRef>& Tris; const TArray<FEdgeRef>& Edges; P3 Start, Goal;
    TArray<FPov> Povs; TArray<int32> LeftP, RightP, Req; int32 StartP = -1, GoalP = -1;      // POV indices: left corners (type 0), right corners (type 1), avoid points (type 4)
    TArray<FRec> LeftR, RightR;
    struct FD { int32 Pov = -1; int32 Dir = CCW; FSeg Link; };
    TAStar<FD> Star; TArray<FD> Nodes; TArray<FSeg> Links;
    TArray<NvNav::FNode>& Out;

    FSmooth(FNav& InN, const NvNav::FWalker& InW, const TArray<FTriRef>& InT, const TArray<FEdgeRef>& InE, const P3& S, const P3& G, TArray<NvNav::FNode>& O) : N(InN), W(InW), Tris(InT), Edges(InE), Start(S), Goal(G), Out(O) {}
    void AddNode(const FEdgePt& At, const P3& Tan, uint8 Kind) { NvNav::FNode& K = Out.AddDefaulted_GetRef(); K.Pos = FVector(At.P); K.Tan = FVector(Tan); K.Mesh = At.M ? At.M->Id : 0; K.Tri = At.T; K.Kind = Kind; }

    // src: PathSmootherPOVSearch::FindPath 0x006b2060: walk the straight line Start -> Goal triangle by triangle. True = the goal point is reached (Out = it, with the triangle's height);
    //      false = an edge that cannot be crossed (Out = the point on it). Ratio = the share of the triangles walked that carry flag 0x40.
    bool Walk(const FEdgePt& S, const P3& G, FEdgePt& O, float& Ratio)
    {
        const P3 P2 = S.P; P3 P8 = G; P3 Pos = P2; const FMesh* M = S.M; uint16 T = S.T; int32 E = S.E; int32 Count = 0, I = 0;
        while (I < 1000)
        {
            ++I;
            if (M->T[T].Flags & 0x40) ++Count;
            const int32 X = M->Crossed(T, E, Pos, P8);
            if (X == -1) { float H = P8.Z; M->HeightAt(T, P8, FLT_MAX, FLT_MAX, H); P8.Z = H; O = { M, T, E, P8 }; Ratio = float(Count) / I; return true; }
            const FMesh* NM; uint16 NT; int32 NE;
            bool bOk = N.Adjacent(M, T, X, NM, NT, NE);
            if (bOk && (N.Ledge(M, T, X) || N.NoLarge(W, NM, NT))) bOk = false;
            if (!bOk) { P3 A, B, Pt = Pos; M->Edge(T, X, A, B); Stable(P2, P8, A, B, Pt); O = { M, T, X, Pt }; Ratio = float(Count) / I; return false; }
            if (M != NM) { P3 A, B; NM->Edge(NT, NE, A, B); const P3 Mid = (A + B) * 0.5f; Pos = EdgeOnLine(A, B, P2, P8); Pos += (Mid - Pos) * 0.01f; }
            M = NM; T = NT; E = NE;
        }
        O = { M, T, E, P8 }; Ratio = float(Count) / I; return false;
    }
    // src: CheckArcAgainstNavMesh 0x006b1e50: the arc walked in steps of 15 degrees (exe data 0x01064f64 / 0x0106b3a8 = +-0.2617994), 24 steps at most, each step a straight Walk
    bool CheckArc(const FEdgePt& S, const P3& Ctr, float Radius, const FArc& Arc, FEdgePt& O)
    {
        const FAng Rot = AngOf(Arc.Dir == CCW ? 0.2617994f : -0.2617994f);
        FAng Ang = AngAdd(Arc.Start, Rot); P3 P = Ctr + OnCircle(Ang, Radius);
        FEdgePt Cur = S, Arr; uint32 Count = 0; float Wt = 0;
        while (Arc.Within(Ang) && Count < 24)
        {
            Cur.E = -1;
            if (!Walk(Cur, P, Arr, Wt)) { O = Arr; return false; }
            Cur = Arr; Ang = AngAdd(Ang, Rot); P = Ctr + OnCircle(Ang, Radius); ++Count;
        }
        if (Count == 24) { O = Arr; return false; }
        Cur.E = -1;
        const bool bOk = Walk(Cur, Ctr + OnCircle(Arc.End, Radius), Arr, Wt);
        O = Arr; return bOk;
    }
    // src: DoubleCheckArcAgainstNavMesh 0x006b23d0: the same arc 0.9 x the actor's radius further in and further out
    bool DoubleCheckArc(const FEdgePt& S, const P3& Ctr, float Radius, const FArc& Arc)
    {
        for (int32 Side = 0; Side < 2; ++Side)
        {
            const bool bIn = (Arc.Dir == CCW) == (Side == 0);
            const float R = bIn ? Radius - W.Radius * 0.9f : Radius + W.Radius * 0.9f;
            FEdgePt Loc, Ex; float C = 0;
            if (!Walk(S, Ctr + OnCircle(Arc.Start, R), Loc, C)) return false;
            if (!CheckArc(Loc, Ctr, R, Arc, Ex)) return false;
        }
        return true;
    }
    // src: TripleCheckSegmentAgainstNavMesh 0x006b25f0: the line itself, then the two lines beside it at 0.9 x the radius (or, at the start / goal end, pulled in by half the spread).
    //      Exe data: 0x0106b9e8 = 0.9 (spread), 0x01016248 = 0.5, 0x010177e8 = 0.9.
    bool TripleCheck(const FEdgePt& S, const P3& Target, FEdgePt& Hit, bool bFlipA, bool bFlipB, float& Ratio)
    {
        if (!Walk(S, Target, Hit, Ratio)) return false;
        const P3 Delta = Target - S.P; P3 Dir = Delta; Dir.Normalize();
        const float Spread = (W.Radius * W.Radius > Delta.SizeSquared() ? Delta.Size() : W.Radius) * 0.9f;
        const P3 Adv = Dir * Spread, Lat = P3::CrossProduct(P3(0, 0, 1), Dir);                // exe data 0x011a9484 = (0, 0, 1)
        const P3 OA = bFlipA ? Lat * Spread * 0.5f + Adv * 0.5f : Lat * W.Radius * 0.9f, OB = bFlipA ? -Lat * Spread * 0.5f + Adv * 0.5f : -Lat * W.Radius * 0.9f;
        const P3 OC = bFlipB ? Lat * Spread * 0.5f - Adv * 0.5f : Lat * W.Radius * 0.9f, OD = bFlipB ? -Lat * Spread * 0.5f - Adv * 0.5f : -Lat * W.Radius * 0.9f;
        float H2; FEdgePt A1, A2, B1, B2;
        if (!Walk(S, S.P + OA, A1, H2) || !Walk(A1, Target + OC, A2, H2)) return false;
        if (!Walk(S, S.P + OB, B1, H2) || !Walk(B1, Target + OD, B2, H2)) return false;
        if (!bFlipB) { float Z = Hit.P.Z; Hit.M->HeightAt(Hit.T, Hit.P, FLT_MAX, FLT_MAX, Z); Hit.P.Z = Z; }
        return true;
    }
    // src: CalculatePathCost 0x006b2c00: the line's length, plus for each avoid point it passes through (1 + how deep x fPOVSmootherAvoidNodeCost) x the length inside
    bool PathCost(const P3& S, const P3& E, float& Cost)
    {
        Cost = (E - S).Size();
        if (XYSq(E - S) < 0.001f) return true;
        for (int32 Ri : Req)
        {
            const FPov& P = Povs[Ri];
            if ((P.Centre - ClosestOnSeg(P.Centre, S, E)).SizeSquared() >= P.Radius * P.Radius) continue;   // src: NavMeshMath_DoCircleAndSegmentIntersect 0x006bab00
            float T1 = 0, T2 = 0; P3 In, Outp;
            switch (SegInCircle(P.Centre, P.Radius, S, E, T1, T2))
            {
            case 0: case 3: continue;
            case 5: In = S; Outp = E; break;
            case 4: In = S + (E - S) * T1; Outp = S + (E - S) * T2; break;
            case 1: In = S; Outp = S + (E - S) * T1; break;
            default: In = S + (E - S) * T1; Outp = E; break;
            }
            const float Frac = FMath::Max(0.f, (P.Radius - DistToSeg(P.Centre, In, Outp)) / P.Radius);
            Cost += (1.f + Frac * AvoidCost) * (Outp - In).Size();
        }
        return true;
    }
    // src: Pathing_FindClosestOpenEdge 0x006d4570: flood from the place's triangle over the triangles whose edges lie within Radius; the nearest point of the nearest edge that has no neighbour
    bool ClosestOpenEdge(const FAt& At, float Radius, P3& OutPt)
    {
        struct FH { const FMesh* M; uint16 T; bool En[3]; };
        TArray<FH> List; TArray<FEdgeRef> OpenE;
        auto Make = [&](const FMesh* M, uint16 T) { FH H{ M, T, {} }; for (int32 E = 0; E < 3; ++E) { P3 A, B; M->Edge(T, E, A, B); H.En[E] = DistToSeg(At.P, A, B) < Radius; } return H; };
        List.Add(Make(At.M, At.T));
        for (int32 I = 0; I < List.Num() && I < 4096; ++I)
        {
            const FH Cur = List[I];
            for (int32 E = 0; E < 3; ++E)
            {
                if (!Cur.En[E]) continue;
                if (Cur.M->T[Cur.T].N[E] == NoTri) { OpenE.Add({ Cur.M, Cur.T, E }); continue; }
                const FMesh* NM; uint16 NT; int32 NE; if (!N.Adjacent(Cur.M, Cur.T, E, NM, NT, NE)) continue;
                if (!List.ContainsByPredicate([&](const FH& H) { return H.M == NM && H.T == NT; })) List.Add(Make(NM, NT));
            }
        }
        float Best = FLT_MAX; bool bAny = false;
        for (const FEdgeRef& R : OpenE) { P3 A, B; R.M->Edge(R.T, R.E, A, B); const P3 F = ClosestOnSeg(At.P, A, B); const float S = (F - At.P).SizeSquared(); if (S < Best) { Best = S; OutPt = F; bAny = true; } }
        return bAny;
    }
    int32 AddPov(const FPov& P) { return Povs.Add(P); }
    // src: BuildSmoothedPath 0x006af500: an open edge within the actor's radius of the start (or goal) puts two avoid points beside it
    void OpenEdgePoints(const FAt& At)
    {
        P3 Ep; if (!ClosestOpenEdge(At, W.Radius, Ep)) return;
        P3 Perp = P3::CrossProduct(P3(0, 0, 1), At.P - Ep);                                 // src: NiPoint3::CrossProduct 0x0053d1a0 is the unit cross product (zero when the two are in line)
        if (Perp.Size() > 1e-6f) Perp.Normalize(); else Perp = P3::ZeroVector;
        for (float Sign : { 1.f, -1.f }) { FPov P; P.Type = 4; P.Centre = At.P + Perp * W.Radius * 1.01f * Sign; P.Radius = W.Radius; Req.Add(AddPov(P)); }
    }
    // src: InsertPOVPoint 0x006aeba0: a corner of the chain becomes a POV when it is the first or last of its side, or the chain bends round it
    //      (exe data: 0x01012060 = 0, 0x0103c7c8 = 0.05, 0x0106b9d8 = -0.05); its radius is the actor's radius x 1.2 (0x010290f0)
    void InsertPov(TArray<FRec>& Recs, int32 Index, bool bLeft)
    {
        const P3 Pt = Recs[Index].M->V[Recs[Index].Vtx];
        P3 Prev = (Index == 0 ? Start : Recs[Index - 1].M->V[Recs[Index - 1].Vtx]) - Pt;
        P3 Next = (Index == Recs.Num() - 1 ? Goal : Recs[Index + 1].M->V[Recs[Index + 1].Vtx]) - Pt;
        Prev.Z = 0; Next.Z = 0; Prev.Normalize(); Next.Normalize();
        const P3 Cr = bLeft ? P3::CrossProduct(Prev, Next) : P3::CrossProduct(Next, Prev);
        const float Dot = P3::DotProduct(Next, Prev);
        bool bUse = false;
        if (Index == 0 || Index == Recs.Num() - 1) bUse = true;
        else if (Dot > 0.f) { if (Cr.Z < 0.05f) bUse = true; }
        else if (Cr.Z < -0.05f) bUse = true;
        if (!bUse) return;
        FPov P; P.Type = bLeft ? 0 : 1; P.Edge = Recs[Index].Edge; P.Centre = Pt; P.Radius = W.Radius * 1.2f; P.Vertex = Recs[Index].Vtx;
        TArray<int32>& List = bLeft ? LeftP : RightP; P.ListIndex = List.Num(); Recs[Index].Pov = List.Num(); List.Add(AddPov(P));
    }
    // src: BuildPOVLinks 0x006ae370: walk the chain's shared edges; each edge's two corners go to the left and right corner lists (a corner already last in a list is not added again)
    void BuildPovLinks()
    {
        auto AddL = [&](const FMesh* M, uint16 V, const FEdgeRef& H) { LeftR.Add({ M, V, H, uint32(RightR.Num()), uint32(LeftR.Num()), -1 }); };    // src: AddEntry 0x006aea90
        auto AddR = [&](const FMesh* M, uint16 V, const FEdgeRef& H) { RightR.Add({ M, V, H, uint32(LeftR.Num()), uint32(RightR.Num()), -1 }); };   // src: AddEntry 0x006aeb00
        auto Same = [](const FMesh* M, uint16 V, const TArray<FRec>& L) { return L.Num() && L.Last().M == M && L.Last().Vtx == V; };
        for (int32 I = 0; I < Edges.Num(); ++I)
        {
            const FEdgeRef& C = Edges[I]; const FMesh* M = C.M; const uint16 VA = M->T[C.T].V[C.E], VB = M->T[C.T].V[(C.E + 1) % 3];   // src: GetEdge 0x0068efd0
            if (I == 0)
            {
                const P3 Cr = P3::CrossProduct(M->V[VA] - M->V[VB], M->V[VA] - Start);
                if (Cr.Z > 0) { AddL(M, VB, C); AddR(M, VA, C); } else { AddL(M, VA, C); AddR(M, VB, C); }
            }
            else if (Same(M, VA, LeftR)) AddR(M, VB, C);
            else if (Same(M, VA, RightR)) AddL(M, VB, C);
            else if (Same(M, VB, LeftR)) AddR(M, VA, C);
            else if (Same(M, VB, RightR)) AddL(M, VA, C);
            else
            {   // the chain came into another navmesh: its corner numbers are new. The edge it came in by, seen from this side, names the two old corners.
                const FMesh* HM = nullptr; uint16 HT = NoTri; int32 HE = -1;
                if (!N.Adjacent(Tris[I - 1].M, Tris[I - 1].T, Edges[I - 1].E, HM, HT, HE) || !HM) continue;
                const FEdgeRef H{ HM, HT, HE }; const uint16 A3 = HM->T[HT].V[HE], B3 = HM->T[HT].V[(HE + 1) % 3];
                if (VA == A3) AddR(M, VB, H); else if (VA == B3) AddL(M, VB, H); else if (VB == A3) AddR(M, VA, H); else if (VB == B3) AddL(M, VA, H);
            }
        }
        for (int32 J = 0; J < LeftR.Num(); ++J) InsertPov(LeftR, J, true);
        for (int32 K = 0; K < RightR.Num(); ++K) InsertPov(RightR, K, false);
        for (const FRec& L : LeftR) if (L.Pov != -1) for (int32 Mi = int32(L.RefIndex); Mi < RightR.Num(); ++Mi) if (RightR[Mi].Pov != -1) { Povs[LeftP[L.Pov]].RefIndex = uint32(RightR[Mi].Pov); break; }
        for (const FRec& R : RightR) if (R.Pov != -1) for (int32 O = int32(R.RefIndex); O < LeftR.Num(); ++O) if (LeftR[O].Pov != -1) { Povs[RightP[R.Pov]].RefIndex = uint32(LeftR[O].Pov); break; }
    }
    static uint64 Key(int32 Pov, int32 Dir) { return (uint64(uint32(Pov)) << 1) | uint64(Dir); }   // src: GetKeyForNode 0x0069f900 (the point and the direction)
    // src: FindPathToPoint 0x006b0f40: the tangent line(s) from the node's circle to another POV's circle; each must stay on the navmesh (arc, line, both sides) to become a connection
    bool ToPoint(int32 NodeI, int32 PovI)
    {
        const FD Cur = Star.Nodes[NodeI].D; const int32 Par = Star.Nodes[NodeI].Parent; const FPov& CP = Povs[Cur.Pov]; const FPov& P = Povs[PovI];
        if (PovI == Cur.Pov) return true;
        if (Par >= 0 && Star.Nodes[Par].D.Pov == PovI) return true;
        const P3 CD = P.Centre - CP.Centre;
        if (XYSq(CD) * 1.2f * 1.2f < CD.Z * CD.Z) return true;
        FTan Tn[2]; int32 Count = SphereTangents(CP.Centre, CP.Radius, P.Centre, P.Radius, Cur.Dir, Tn);
        if (Par < 0)
        {
            P3 Dir = CP.Centre - P.Centre;
            if (Dir.SizeSquared() < P.Radius * P.Radius)
            {   // the start is inside this circle: leave it along the two tangents through the start.
                // src: the length call is NiPoint3 0x00457910 (nipoint3.inl; the decompile names it GetLengthSquared): it makes the vector unit and returns its length.
                Dir.Z = 0; const float D = Dir.Size(); if (D > 0) Dir /= D;
                P3 L = Dir, R = Dir;
                if (!(P.Radius * 0.5f > D)) { const float Tl = FMath::Sqrt(FMath::Max(0.f, P.Radius * P.Radius - D * D)); const P3 Pp = P3(-Dir.Y, Dir.X, 0) * Tl; L = Dir * D + Pp; L.Normalize(); R = Dir * D - Pp; R.Normalize(); }
                Tn[0].Dir = CCW; Tn[0].Start = Tn[0].End = { L.X, L.Y }; Tn[1].Dir = CW; Tn[1].Start = Tn[1].End = { R.X, R.Y }; Count = 2;
            }
        }
        if (!Count) return true;
        int32 Tested = 0, Failed = 0;
        for (int32 I = 0; I < Count; ++I)
        {
            if (P.Type == 0 && Tn[I].Dir == CW) continue;
            if (P.Type == 1 && Tn[I].Dir == CCW) continue;
            if (Par >= 0 && (Povs[Star.Nodes[Par].D.Pov].Type == 0 || Povs[Star.Nodes[Par].D.Pov].Type == 1))
            {   // not more than 200 degrees round a corner (3.4906585 rad)
                float Rad = AngRad(AngSub(Tn[I].Start, Cur.Link.End));
                if (Cur.Dir == CCW) { if (Rad < 0) Rad += TwoPi; if (Rad > 3.4906585f) continue; }
                else { if (Rad > 0) Rad -= TwoPi; if (Rad < -3.4906585f) continue; }
            }
            const FArc Arc{ Cur.Link.End, Tn[I].Start, Cur.Dir };
            FEdgePt Src; if (Par < 0) Src = { Tris[0].M, Tris[0].T, -1, Start }; else Src = Cur.Link.B;
            ++Tested;
            FEdgePt Ex;
            if (Par < 0) Ex = Src;
            else
            {
                Src.E = -1;
                if (!CheckArc(Src, CP.Centre, CP.Radius, Arc, Ex)) { ++Failed; continue; }
                if (FMath::Abs(Ex.P.Z - CP.Centre.Z) >= 180.f) { ++Failed; continue; }
            }
            const P3 Dest = P.Centre + OnCircle(Tn[I].End, P.Radius);
            Ex.E = -1; float Discount = 0; FEdgePt En;
            if (!TripleCheck(Ex, Dest, En, CP.Type == 2, P.Type == 3, Discount)) { ++Failed; continue; }
            if (Par >= 0) { Src.E = -1; if (!DoubleCheckArc(Src, CP.Centre, CP.Radius, Arc)) { ++Failed; continue; } }
            float Hz = En.P.Z; En.M->HeightAt(En.T, En.P, FLT_MAX, FLT_MAX, Hz);
            const float Hd = Hz - P.Centre.Z;
            if (!(Hd > -64.f && Hd < 180.f)) { ++Failed; continue; }
            float Line = 0; if (!PathCost(Ex.P, En.P, Line)) continue;
            Discount = FMath::Clamp(Discount * 0.9f, 0.f, 1.f);
            float Cost = Star.Nodes[NodeI].G;
            if (Par >= 0) Cost += Arc.Length(CP.Radius) * P.Weight * (1.f - Discount);
            Cost += Line * P.Weight * (1.f - Discount);
            int32 K; const int32 R = Star.CreateOrUpdate(Key(PovI, Tn[I].Dir), Cost, K); if (R == 2) continue;
            if (R == 0) { Star.Nodes[K].D.Pov = PovI; Star.Nodes[K].D.Dir = Tn[I].Dir; Star.Nodes[K].H = (P.Centre - Povs[GoalP].Centre).Size() * 0.1f; }   // src: SetPOVSearchNode 0x006b1df0
            Star.Nodes[K].D.Link = { Tn[I].Start, Tn[I].End, Ex, En }; Star.Linked(K, NodeI);
        }
        return Tested == 0 || Tested > Failed;
    }
    // src: CollectConnections 0x006b0ad0: the goal, then the corners further along the chain (own side from the next one, other side from its counterpart; 4 misses end a side), then the avoid points
    void Connections(int32 NodeI)
    {
        const FPov CP = Povs[Star.Nodes[NodeI].D.Pov];
        ToPoint(NodeI, GoalP);
        auto Run = [&](const TArray<int32>& List, uint32 From, bool bStop) { int32 Fails = 0; for (uint32 I = From; I < uint32(List.Num()); ++I) if (!ToPoint(NodeI, List[I]) && bStop && ++Fails == 4) break; };   // unsigned, as the game: a corner with no counterpart (index -1) runs no loop
        if (CP.Type == 0) { Run(LeftP, CP.ListIndex + 1, true); Run(RightP, CP.RefIndex, true); }
        else if (CP.Type == 1) { Run(RightP, CP.ListIndex + 1, true); Run(LeftP, CP.RefIndex, true); }
        else if (CP.Type == 2) { Run(RightP, 0, true); Run(LeftP, 0, true); }
        else { Run(RightP, 0, false); Run(LeftP, 0, false); }
        for (int32 Ri : Req) ToPoint(NodeI, Ri);
    }
    // src: TryAddLastNode / BuildFallbackPath 0x006b1970: after a failed search, one more line from the last node reached toward the goal, as far as the navmesh lets it go
    bool Fallback()
    {
        if (Links.IsEmpty()) return false;
        const FD H = Nodes.Last(); const FSeg Eb = Links.Last(); const FPov& HP = Povs[H.Pov]; const FPov& GP = Povs[GoalP];
        FTan Tn[2]; if (!SphereTangents(HP.Centre, HP.Radius, GP.Centre, GP.Radius, H.Dir, Tn)) return false;
        const FArc Arc{ Eb.End, Tn[0].Start, H.Dir };
        FEdgePt Cf; if (!CheckArc(Eb.B, HP.Centre, HP.Radius, Arc, Cf)) return false;
        if (!DoubleCheckArc(Eb.B, HP.Centre, HP.Radius, Arc)) return false;
        FEdgePt S; const P3 Ba = GP.Centre + OnCircle(Tn[0].End, GP.Radius); Cf.E = -1; float Pr = 0;
        Walk(Cf, Ba, S, Pr);                                                               // radius under 100: the plain walk (the wide-actor branch uses the triple check)
        P3 L = Ba - Cf.P; L.Normalize(); S.P -= L * (W.Radius * 2.f);
        Links.Add({ Tn[0].Start, Tn[0].End, Cf, S }); FD Nd; Nd.Pov = GoalP; Nd.Dir = Tn[0].Dir; Nodes.Add(Nd);
        return true;
    }
    static P3 Rot90(const FAng& A, int32 Dir) { return Dir == CCW ? P3(-A.S, A.C, 0) : P3(A.S, -A.C, 0); }   // src: RotatePoint90 0x006b0a60
    // src: AddNavMeshEdgeRecord 0x006b05f0: along one line, an extra node where the ground bends (the two triangles' normals differ: dot under 0.9), 32 units clear of the line's ends and of the last node
    void SlopeNodes(const FEdgePt& From, const P3& To)
    {
        const P3 S = From.P, E = To; P3 PathDir = E - S; PathDir.Normalize(); P3 Cur = S; const FMesh* M = From.M; uint16 T = From.T; int32 Ed = -1;
        for (int32 It = 0; It < 1000; ++It)
        {
            const int32 X = M->Crossed(T, Ed, Cur, E); if (X == -1) break;
            const FMesh* NM; uint16 NT; int32 NE; if (!N.Adjacent(M, T, X, NM, NT, NE)) break;
            if (M != NM) { P3 A, B; NM->Edge(NT, NE, A, B); const P3 Mid = (A + B) * 0.5f; Cur = EdgeOnLine(A, B, S, E); Cur += (Mid - Cur) * 0.01f; }
            if (P3::DotProduct(M->Normal(T), NM->Normal(NT)) < 0.9f)
            {
                P3 A, B, Cr; M->Edge(T, X, A, B);
                if (Cross2(A, B, S, E, Cr) && (Cr - S).SizeSquared() > 1024.f && (Cr - E).SizeSquared() > 1024.f && Out.Num() && (Cr - P3(Out.Last().Pos)).SizeSquared() > 1024.f)
                    AddNode({ M, T, X, Cr }, PathDir * W.Radius, 2);
            }
            M = NM; T = NT; Ed = NE;
        }
    }
    // src: AddPathPoints 0x006afcc0: each tangent line gives its start node (skipped when the turn before it is under 50 units of arc and under a quarter turn) and its end node;
    //      a node's tangent is the line's direction x 3 x the arc length at that end (x the circle's radius at the path's ends), never longer than the line
    void EmitNodes()
    {
        for (int32 I = 0; I < Links.Num(); ++I)
        {
            const FSeg& L = Links[I]; const float SegLen = (L.B.P - L.A.P).Size();
            bool bAdd = true;
            if (I > 0)
            {
                const FAng Df = AngSub(L.Start, Links[I - 1].End); const FArc Half{ AngOf(-1.5707963705062866f), AngOf(1.5707963705062866f), CCW };
                if (AngRad(Df) * Povs[Nodes[I].Pov].Radius < 50.f && Half.Within(Df)) bAdd = false;
            }
            auto Clamp = [&](P3 Dir) { Dir *= 3.f; if (Dir.SizeSquared() > SegLen * SegLen) { Dir.Normalize(); Dir *= SegLen; } return Dir; };
            if (bAdd)
            {
                P3 Dir = Rot90(L.Start, Nodes[I].Dir);
                Dir *= I > 0 ? FMath::Abs(AngRad(AngSub(L.Start, Links[I - 1].End)) * Povs[Nodes[I].Pov].Radius) : Povs[Nodes[I].Pov].Radius;
                AddNode(L.A, Clamp(Dir), 0);
            }
            P3 Dir = Rot90(L.End, Nodes[I + 1].Dir);
            SlopeNodes(L.A, L.B.P);
            Dir *= I < Links.Num() - 1 ? FMath::Abs(AngRad(AngSub(Links[I + 1].Start, L.End)) * Povs[Nodes[I + 1].Pov].Radius) : Povs[Nodes[I + 1].Pov].Radius;
            AddNode(L.B, Clamp(Dir), 1);
        }
    }
    // src: SearchForPath 0x006ad770. BadOut: on a failed search, the chain edges narrower than the actor (AddIntersectingPOVsAsBadNodes 0x006b2fc0) and the edge of the last corner reached.
    bool Run(TArray<FEdgeRef>* BadOut)
    {
        { float Z = Start.Z; Tris[0].M->HeightAt(Tris[0].T, Start, 180.f, 64.f, Z); Start.Z = Z; }
        { float Z = Goal.Z; Tris.Last().M->HeightAt(Tris.Last().T, Goal, 180.f, 64.f, Z); Goal.Z = Z; }
        { FPov P; P.Type = 2; P.Centre = Start; P.Radius = 0; StartP = AddPov(P); }          // src: CreateStartPoint 0x006ae190
        BuildPovLinks();
        { FPov P; P.Type = 3; P.Centre = Goal; P.Radius = 0; GoalP = AddPov(P); }            // src: CreateGoalPoint 0x006ae280
        OpenEdgePoints({ Tris[0].M, Tris[0].T, Start }); OpenEdgePoints({ Tris.Last().M, Tris.Last().T, Goal });
        int32 I0; Star.CreateOrUpdate(Key(StartP, CCW), 0, I0); Star.Nodes[I0].D.Pov = StartP; Star.Nodes[I0].D.Dir = CCW; Star.Nodes[I0].H = (Goal - Start).Size() * 0.75f; Star.Push(I0); Star.Best = I0;
        int32 End = -1;
        for (int32 Guard = 0; Guard < 20000; ++Guard)                                      // UE-side guard, not a game value
        {
            const int32 Cur = Star.Pop(); if (Cur < 0) break;
            if (Povs[Star.Nodes[Cur].D.Pov].Type == 3) { End = Cur; break; }                  // src: HasReachedGoal 0x006b1dc0
            Connections(Cur);
        }
        const bool bOk = End >= 0; const int32 Use = bOk ? End : Star.Best;
        TArray<int32> Ch; if (Use >= 0) Star.Chain(Use, Ch);
        for (int32 I = 0; I < Ch.Num(); ++I) { Nodes.Add(Star.Nodes[Ch[I]].D); if (I > 0) Links.Add(Star.Nodes[Ch[I]].D.Link); }   // src: CopyNodeListToArrays 0x006b3cb0
        if (!bOk)
        {
            Fallback();
            if (BadOut)
            {
                for (const FEdgeRef& E : Edges) { P3 S, T; E.M->Edge(E.T, E.E, S, T); if ((S - T).SizeSquared() < W.Radius * W.Radius * 4.f) BadOut->Add(E); }
                if (Nodes.Num() && (Povs[Nodes.Last().Pov].Type == 0 || Povs[Nodes.Last().Pov].Type == 1)) BadOut->Add(Povs[Nodes.Last().Pov].Edge);
            }
        }
        EmitNodes();
        return bOk;
    }
};

// ---------------------------------------------------------------- one leg: from a triangle to a triangle through the route's navmeshes
// src: Pathing_CheckLineOfSight 0x006d7350 / 0x006d74c0: the straight line from a place to a point, triangle by triangle (an edge is found with 0x00698320, its crossing point with 0x006ba240;
//      into another navmesh the crossing point is taken on that navmesh's edge: 0x006ba3d0). GoalM null = any end is fine.
bool LineOfSight(FNav& N, const FAt& S, const P3& End, const FMesh* GoalM, uint16 GoalT)
{
    if (!S.Ok()) return GoalM == nullptr;
    const FMesh* M = S.M; uint16 T = S.T; P3 Org = S.P; int32 Skip = -1;
    for (int32 It = 0; It < 4096; ++It)
    {
        const int32 E = M->Crossed(T, Skip, Org, End); if (E == -1) break;
        const FMesh* NM; uint16 NT; int32 NE;
        if (!N.Adjacent(M, T, E, NM, NT, NE) || N.Ledge(M, T, E)) return false;
        P3 A, B, Cr = Org; M->Edge(T, E, A, B); Stable(Org, End, A, B, Cr);
        if (NM != M)
        {   // src: NavMeshMath_ClosestPointOnSegmentToLine 0x006ba3d0 on the other navmesh's edge
            P3 A2, B2; NM->Edge(NT, NE, A2, B2);
            const float CB = (Cr.X - B2.X) * (End.Y - B2.Y) - (Cr.Y - B2.Y) * (End.X - B2.X), Tot = (Cr.X - A2.X) * (End.Y - A2.Y) - (Cr.Y - A2.Y) * (End.X - A2.X);
            const float CA = (A2.X - Cr.X) * (B2.Y - Cr.Y) - (A2.Y - Cr.Y) * (B2.X - Cr.X), In = (CA + Tot) - CB;
            const P3 Cc = Cr + (CA / (CA - In)) * (End - Cr);
            Cr = CB * Tot > 0 ? (XYSq(Cc - A2) < XYSq(Cc - B2) ? A2 : B2) : Cc;
        }
        M = NM; T = NT; Skip = NE; Org = Cr;
    }
    if (GoalM && GoalT != NoTri) return M == GoalM && T == GoalT;
    return true;
}
// src: PathBuilder_TryBuildStraightPath 0x006cd1f0 (ini [Pathfinding] bUseStraightLineCheckFirst, default 1): the line itself, then one line each side at the actor's radius. See U_NavOff (6) for the land-height shortcut.
bool Straight(FNav& N, const NvNav::FWalker& W, int64 Space, const FAt& S, const FAt& G)
{
    if (!LineOfSight(N, S, G.P, G.M, G.T)) return false;
    P3 Side = P3::CrossProduct(G.P - S.P, P3(0, 0, 1)); Side.Normalize(); Side *= W.Radius;
    for (float Sign : { -1.f, 1.f })
    {
        const FAt A = N.Exact(Space, S.P + Side * Sign), B = N.Exact(Space, G.P + Side * Sign);
        if (!B.Ok()) { if (!A.Ok()) continue; return false; }                             // src: 0x006d7350: goal off the navmesh -> clear only when the start is off it too
        if (!LineOfSight(N, A, B.P, B.M, B.T)) return false;
    }
    return true;
}
// src: PathBuilder_AddNodesFromNavMesh 0x006cc5e0: straight line first; else up to 3 passes (see U_NavOff (9)) of triangle search + corner rounding, the first pass held to the route's navmeshes,
//      a failed rounding marking its narrow edges as bad (x100) for the next pass. 0 = done, 1 = a path that stops short, 2 = nothing.
int32 Detailed(FNav& N, const NvNav::FWalker& W, int64 Space, const FAt& S, const FAt& G, const TSet<int64>& Route, float TargetRadius, NvNav::FLeg& Leg)
{
    if (Straight(N, W, Space, S, G))
    {
        Leg.bStraight = true;
        for (const FAt* P : { &S, &G }) { NvNav::FNode& K = Leg.Nodes.AddDefaulted_GetRef(); K.Pos = FVector(P->P); K.Mesh = P->M->Id; K.Tri = P->T; K.Kind = 3; }
        return 0;
    }
    TArray<FEdgeRef> Bad; bool bIncomplete = false; const int32 MaxPass = 3;
    for (int32 Pass = 0; Pass < MaxPass; ++Pass)
    {
        TArray<FTriRef> Tris; TArray<FEdgeRef> Links; P3 SmoothGoal = G.P;
        if (!TriSearch(N, W, S, G, Pass == 0 ? &Route : nullptr, Bad, Tris, Links))
        {
            if (Tris.IsEmpty()) { if (Pass >= 1) return 2; continue; }
            const P3 Last = Tris.Last().M->Centre(Tris.Last().T), D = Last - G.P;
            if (XYSq(D) < TargetRadius * TargetRadius && FMath::Abs(D.Z) < 180.f) bIncomplete = true;
            else if (Pass == 0) continue;
            else bIncomplete = true;
            SmoothGoal = Last;
        }
        Leg.Triangles = Tris.Num();
        const int32 Before = Leg.Nodes.Num();
        FSmooth Sm(N, W, Tris, Links, S.P, SmoothGoal, Leg.Nodes);
        if (!Sm.Run(&Bad))
        {
            if (Leg.Nodes.Num() > Before)
            {
                const P3 D = P3(Leg.Nodes.Last().Pos) - G.P;
                if (XYSq(D) < TargetRadius * TargetRadius && FMath::Abs(D.Z) < 180.f) break;
            }
            if (Bad.IsEmpty() || Pass == MaxPass - 1) return Leg.Nodes.Num() > Before ? 1 : 2;
            Leg.Nodes.SetNum(Before); continue;
        }
        break;
    }
    return bIncomplete ? 1 : 0;
}
// src: PathingSpline_ComputeHermiteBasis 0x006e7c40 (exe data 0x0106d4c8 = -2.0) + ComputeWeightedSum 0x006e9000 + PathingSpline_InterpolateNoZ 0x006e7d60 (the height uses no tangent)
FVector Hermite(const NvNav::FNode& K0, const NvNav::FNode& K1, float T)
{
    const double T2 = double(T) * T, T3 = T2 * T, C = T3 * -2.0 + T2 * 3.0, A = -C + 1.0, D = T3 - T2, B = D - T2 + T;
    return FVector(A * K0.Pos.X + B * K0.Tan.X + C * K1.Pos.X + D * K1.Tan.X, A * K0.Pos.Y + B * K0.Tan.Y + C * K1.Pos.Y + D * K1.Tan.Y, A * K0.Pos.Z + C * K1.Pos.Z);
}
}   // namespace

// ================================================================ the public side
namespace NvNav
{
bool WalkerOf(UNvGame& G, int64 Actor, FWalker& Out)
{
    // src: PathingRequest::InitFromActor 0x006e29f0: radius = Actor_GetWidth x 0.6 (exe data 0x010290b8); the width = (bound max x - bound min x) x the actor's scale (0x00885140),
    //      the bound being the skeleton's BSBound when the actor is drawn (0x00933630 / 0x00933700). NPCs swim and do not fly (TESActorBase::DoesSwim 0x005f0b50, DoesFly).
    const FNvRefState& S = G.Ref(Actor);
    FNav& N = Nav(G);
    float* W = N.Width.Find(Actor);
    if (!W)
    {   // the same chain as NvActorBounds (look -> skeleton -> BSBound x scale), with the live game so that a leveled template rolls
        float Wd = -1.f; FNvLook L; FString E; FNvCtlShape Sh;
        if (G.Reader && NvBuildLook(*G.Reader, S.Base, nullptr, nullptr, L, E, G.Player().Level, &G))
        {
            const TSharedPtr<const FNvSkeleton> Sk = NvLoadSkeleton(*G.Reader, L.Skeleton);
            if (Sk->Ok() && NvControllerShape(Sk->Bound, L.Scale, Sh)) Wd = Sh.BoundHalf.X * 2.f; else E = FString::Printf(TEXT("skeleton '%s' has no bound box"), *L.Skeleton);
        }
        if (Wd <= 0) N.WidthWhy.Add(Actor, E);
        W = &N.Width.Add(Actor, Wd);
    }
    if (*W <= 0) return false;
    Out.Radius = *W * 0.6f; Out.bSwims = true; Out.bFlies = false;
    return Out.Radius < 100.f;                                                             // wider actors: U_NavOff (4)
}

FVector PointAt(const FLeg& Leg, float T)
{
    if (Leg.Nodes.IsEmpty()) return FVector::ZeroVector;
    const int32 I = int32(T), Last = Leg.Nodes.Num() - 1;
    if (I >= Last) return Leg.Nodes[Last].Pos;                                             // src: GetLocationAtSplineParameter 0x006e7a10
    return Hermite(Leg.Nodes[I], Leg.Nodes[I + 1], T - I);
}

// port: 0x006e7e70 PathingSolution::FindPointOnPath part: forward only. From the current piece: FindPointAtDistance 0x006e9830 (bisection on the straight distance from the start point,
//   tolerance 1.0; gives up at t 0.99 / 0.01 -> the piece's end); not found -> take off MeasurePathLength 0x006e9af0 (2 chords) of the rest of the piece, go to the next piece;
//   at the last piece (index >= node count - 2) or past it: the last node. The pieces are PathingSpline_Interpolate_1 0x006e9ab0 = InterpolateNoZ (Hermite here).
FVector PointAtDistance(const FLeg& Leg, float Param, float Dist)
{
    if (Leg.Nodes.IsEmpty()) return FVector::ZeroVector;
    const int32 Size = Leg.Nodes.Num() - 1;
    if (Param >= Size) return Leg.Nodes.Last().Pos;
    auto Find = [&](int32 Seg, float T, float D, FVector& Out) -> bool
    {
        auto At = [&](float U) { return Hermite(Leg.Nodes[Seg], Leg.Nodes[Seg + 1], U); };
        const float Tol = 1.0f;
        if (D <= Tol) { Out = At(T); return true; }
        const float MaxSq = (D + Tol) * (D + Tol), MinSq = (D - Tol) * (D - Tol);
        T = FMath::Clamp(T, 0.f, 1.f);
        float Min = T, High = 1.f, Next = 1.f;
        const FVector Origin = At(T);
        for (int32 Guard = 0; Guard < 64; ++Guard)
        {
            const FVector P = At(Next); const float L = float((Origin - P).SizeSquared());
            if (L < MinSq) { if (Next >= 0.99f) break; Min = Next; }
            else if (L > MaxSq) { if (Next <= 0.01f) break; High = Next; }
            else { Out = P; return true; }
            Next = (Min + High) * 0.5f;
        }
        Out = Leg.Nodes[Seg + 1].Pos; return false;
    };
    auto Measure = [&](int32 Seg, float A, float B, int32 Steps)
    {
        FVector Prev = Hermite(Leg.Nodes[Seg], Leg.Nodes[Seg + 1], A); float Sum = 0;
        for (int32 I = 0; I < Steps; ++I) { const float T = FMath::Clamp((B - A) * float(I + 1) / float(Steps) + A, 0.f, 1.f); const FVector P = Hermite(Leg.Nodes[Seg], Leg.Nodes[Seg + 1], T); Sum += float((P - Prev).Size()); Prev = P; }
        return Sum;
    };
    int32 I = int32(Param); float P = Param, D = Dist; FVector Out;
    bool bFound = Find(I, P - I, D, Out);
    while (!bFound)
    {
        D -= Measure(I, P - I, 1.f, 2); ++I; P = float(I);
        if (I >= Size - 1) return Leg.Nodes.Last().Pos;
        bFound = Find(I, 0.f, D, Out);
    }
    return Out;
}

bool OnNavmesh(UNvGame& G, const FPlace& P) { FNav& N = Nav(G); return N.Exact(P.World ? P.World : P.Cell, P3(P.Pos)).Ok(); }

bool GroundZ(UNvGame& G, const FPlace& P, double& Z)
{
    FNav& N = Nav(G); const FAt At = N.Exact(P.World ? P.World : P.Cell, P3(P.Pos)); if (!At.Ok()) return false;
    float H = 0; if (!At.M->HeightAt(At.T, At.P, FLT_MAX, FLT_MAX, H)) return false;       // src: NavMesh::GetTriangleHeightAtPoint 0x00697980
    Z = H; return true;
}

// port: 0x006d34d0 Pathing_FindClosePointViaNavMesh part, with its search (navmeshsearchclosepoint.cpp): Search 0x006a8b60 part: the wanted distance = a random value
//   MinDist .. MaxDist; the search starts at the triangle under the place. IsNodeWithinSearchCriteria 0x006a90a0 part: a triangle ends the search when its centre is at
//   least that far from the place. AddAdjacentNodes 0x006a8dc0 part: the three neighbours in a random order (start edge = draw / 2, step = (draw & 1) + 1, draw 0..5);
//   never across an edge link of type 1; a triangle is taken once (every cost is 0: CreateOrUpdateNode 0x006a7e00 keeps the old node). Equal costs leave the open list
//   last-in first-out (InsertSortedNode 0x006a83f0 puts a node before its equals), so the search runs depth first; with no triangle far enough the result is the start
//   triangle (the best node of AStarSearch::Search 0x006a7d60). The point = NavMeshMath_RandomPointOnTriangle 0x006bbad0 full on the triangle found.
//   Left out: avoid nodes (their cost and SumNodeValues), IsPathingLocationClear, closed-door triangles (flag 0x1000) and the 'no large creatures' rule (flag 0x10: the
//   request is not set up from an actor, its radius is the constructor's, not read): U_NavOff (2) and the wander row in NvPackages.cpp.
bool ClosePoint(UNvGame& G, const FPlace& Origin, float MinDist, float MaxDist, FVector& Out)
{
    if (!G.Reader) return false;
    FNav& N = Nav(G);
    const P3 At(Origin.Pos);
    const FAt Start = N.Exact(Origin.World ? Origin.World : Origin.Cell, At);
    if (!Start.Ok()) return false;
    const float Want = FMath::FRandRange(MinDist, MaxDist);
    struct FD { const FMesh* M; uint16 T; };
    TArray<FD> Open; TSet<uint64> Seen;
    Open.Add({ Start.M, Start.T }); Seen.Add(TriKey(Start.M, Start.T));
    FD Found = { Start.M, Start.T };
    for (int32 Guard = 0; Guard < 400000 && Open.Num(); ++Guard)                           // UE-side guard against a runaway search, not a game value
    {
        const FD Cur = Open.Pop(EAllowShrinking::No);
        if ((At - Cur.M->Centre(Cur.T)).Size() >= Want) { Found = Cur; break; }
        const int32 Draw = FMath::RandHelper(6), Step = (Draw & 1) + 1;
        for (int32 Count = 0, E = Draw / 2; Count < 3; ++Count, E = (E + Step) % 3)
        {
            const FMesh* NM; uint16 NT; int32 NE;
            if (!N.Adjacent(Cur.M, Cur.T, E, NM, NT, NE) || N.Ledge(Cur.M, Cur.T, E)) continue;
            bool bSeen = false; Seen.Add(TriKey(NM, NT), &bSeen);
            if (!bSeen) Open.Add({ NM, NT });
        }
    }
    const FTri& K = Found.M->T[Found.T]; const P3 A = Found.M->V[K.V[0]], E1 = Found.M->V[K.V[1]] - A, E2 = Found.M->V[K.V[2]] - A;
    float U = FMath::FRand(), W = FMath::FRand();
    while (U + W > 1.f) { U = FMath::FRand(); W = FMath::FRand(); }
    Out = FVector(A + E1 * U + E2 * W);
    return true;
}

bool FindPath(UNvGame& G, const FPlace& From, const FPlace& To, const FWalker& W, float TargetRadius, FPath& Out)
{
    Out = FPath(); if (!G.Reader) { Out.Why = TEXT("no game files"); return false; }
    FNav& N = Nav(G);
    const int64 SpaceA = From.World ? From.World : From.Cell, SpaceB = To.World ? To.World : To.Cell;
    FAt S = N.Locate(SpaceA, P3(From.Pos)), Goal = N.Locate(SpaceB, P3(To.Pos));
    if (!S.Ok()) { Out.Why = TEXT("no navmesh at the start"); return false; }
    if (!Goal.Ok()) { Out.Why = TEXT("no navmesh at the goal"); return false; }
    TArray<FRouteStep> Route;
    if (!InfoSearch(N, S, Goal, Route)) { Out.Why = TEXT("no chain of navmeshes joins the start to the goal"); return false; }
    int32 I = 0; FAt LegStart = S; int64 Space = SpaceA;
    while (I < Route.Num())
    {
        TSet<int64> Meshes; int32 J = I; Meshes.Add(Route[J].Mesh);
        while (J + 1 < Route.Num() && !Route[J + 1].Door) { ++J; Meshes.Add(Route[J].Mesh); }
        FLeg& Leg = Out.Legs.AddDefaulted_GetRef(); Leg.Space = Space;
        FAt LegGoal = Goal; float Radius = TargetRadius;
        const bool bDoor = J + 1 < Route.Num();
        if (bDoor)
        {   // the leg ends at a teleport door. Its place on the navmesh: the nearest edge with no neighbour, 0.45 x (its two ends) + 0.1 x its triangle's centre.
            // src: PathBuilder FindNavMeshLocation 0x006cde50 (exe data 0x0104e2b8 = 0.45, 0x0101e2bc = 0.1) + NavMesh::FindClosestOpenEdgeForLocation 0x00697010 (search radius 2 x the distance to the navmesh's own position)
            Leg.Door = Route[J + 1].Door; const FNvRefState& D = G.Ref(Leg.Door); const P3 Dp(D.Pos);
            const FMesh* M = N.Mesh(Route[J].Mesh); const FInfo* MI = N.Info(M); LegGoal = FAt();
            if (M && MI)
            {
                const float Rad = (Dp - MI->Pos).Size() * 2.f, RadSq = Rad * Rad, MinZ = Dp.Z - 180.f, MaxZ = Dp.Z + 64.f;
                uint16 BT = NoTri; int32 BE = -1; float Best = FLT_MAX;
                for (int32 T = 0; T < M->T.Num(); ++T) for (int32 E = 0; E < 3; ++E)
                {
                    if (M->T[T].N[E] != NoTri) continue;                                 // src: 0x00697010: only an edge with no neighbour (IsEdgeConnected 0x0068f200 false)
                    P3 A, B; M->Edge(uint16(T), E, A, B); const P3 Df = (A + B) * 0.5f - Dp; const float D2 = XYSq(Df), Dz = Df.Z * Df.Z, D3 = D2 + Dz; const float MidZ = Df.Z + Dp.Z;
                    if (D2 < Best && ((MidZ < MaxZ && MidZ > MinZ) || D3 <= RadSq - Dz)) { BT = uint16(T); BE = E; Best = D3; }
                }
                if (BE >= 0) { P3 A, B; M->Edge(BT, BE, A, B); LegGoal = { M, BT, (A + B) * 0.45f + M->Centre(BT) * 0.1f }; }
            }
            if (!LegGoal.Ok()) LegGoal = N.Locate(Space, Dp);
            if (!LegGoal.Ok()) { Out.Why = FString::Printf(TEXT("door %08X is not on the navmesh"), uint32(Leg.Door)); return false; }
            Radius = 80.f;                                                                 // src: exe data 0x0101e33c = 80 (the transition node radius of 0x006cc5e0), 0x01092470 = 6400 = 80 x 80 (the door arrival test)
        }
        const int32 R = Detailed(N, W, Space, LegStart, LegGoal, Meshes, Radius, Leg);
        if (R == 2 || Leg.Nodes.Num() < 2) { Out.Why = TEXT("no path over the triangles"); return false; }
        Leg.bIncomplete = R == 1;
        if (!bDoor) break;
        const FNvRefState& D = G.Ref(Leg.Door); const FNvRefState& L = G.Ref(D.TeleportRef);
        Space = L.World ? L.World : L.Cell;
        LegStart = N.Locate(Space, P3(D.TeleportPos));                                   // through the door the actor stands at the door's teleport position (XTEL)
        if (!LegStart.Ok()) { Out.Why = FString::Printf(TEXT("no navmesh behind door %08X"), uint32(Leg.Door)); return false; }
        I = J + 1;
    }
    Out.bFound = Out.Legs.Num() > 0;
    return Out.bFound;
}
}   // namespace NvNav

// ================================================================ the Navmesh check
// 1. every NAVM / NAVI record read and its links proven on the data; 2. a route for every placed NPC to the place of each of its own travel-first packages
// (real start / goal pairs), every node tested against the navmesh; 3. Doc Mitchell's chair package walked frame by frame.
#include "NvPackages.h"
#include "Engine/GameInstance.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
// A point is on a triangle when it is inside it in x, y, or within Tol of one of its edges (a node made on an edge can sit a hair outside by float rounding).
bool OnTri(const FMesh* M, int32 T, const P3& P, float Tol)
{
    if (!M || !M->T.IsValidIndex(T)) return false;
    float D; if (M->Inside(uint16(T), P, D, FLT_MAX, FLT_MAX)) return true;
    for (int32 E = 0; E < 3; ++E) { P3 A, B; M->Edge(uint16(T), E, A, B); P3 Q = P; Q.Z = 0; A.Z = 0; B.Z = 0; if (DistToSeg(Q, A, B) <= Tol) return true; }
    return false;
}
// A point is in a seam when it lies between the two edges of one edge link of that navmesh (the strip the link bridges; the game's walk 0x006b2060 counts it as walked ground).
bool InSeam(FNav& N, const FMesh* M, const P3& P, float Tol)
{
    if (!M) return false;
    auto In3 = [&](P3 A, P3 B, P3 C) { A.Z = B.Z = C.Z = 0; P3 Q = P; Q.Z = 0; const float D1 = (B.X - A.X) * (Q.Y - A.Y) - (B.Y - A.Y) * (Q.X - A.X), D2 = (C.X - B.X) * (Q.Y - B.Y) - (C.Y - B.Y) * (Q.X - B.X), D3 = (A.X - C.X) * (Q.Y - C.Y) - (A.Y - C.Y) * (Q.X - C.X);
        if ((D1 >= 0 && D2 >= 0 && D3 >= 0) || (D1 <= 0 && D2 <= 0 && D3 <= 0)) return true; return DistToSeg(Q, A, B) <= Tol || DistToSeg(Q, B, C) <= Tol || DistToSeg(Q, C, A) <= Tol; };
    for (int32 T = 0; T < M->T.Num(); ++T) for (int32 E = 0; E < 3; ++E)
    {
        if (!(M->T[T].Flags & (1u << E)) || M->T[T].N[E] == NoTri) continue;
        const FMesh* OM; uint16 OT; int32 OE; if (!N.Adjacent(M, uint16(T), E, OM, OT, OE)) continue;
        P3 A, B, A2, B2; M->Edge(uint16(T), E, A, B); OM->Edge(OT, OE, A2, B2);
        if (In3(A, B, A2) || In3(A, B, B2) || In3(A2, B2, A) || In3(A2, B2, B)) return true;
    }
    return false;
}
bool CheckNavmesh(UNvGameReader& Reader, const FString&, FString& Report)
{
    const double T0 = FPlatformTime::Seconds();
    TStrongObjectPtr<UGameInstance> GI(NewObject<UGameInstance>()); TStrongObjectPtr<UNvGame> GP(NewObject<UNvGame>(GI.Get())); UNvGame& G = *GP; G.Reader = &Reader;
    FString Error, R = TEXT("NEW VEGAS NAVMESH CHECK\nPath finding on the game's own navmesh records. Nothing here was seen on screen.\n\n");
    if (!G.StartNewGame(Error)) { Report = R + Error; return false; }
    bool bOk = true;
    auto Line = [&](bool bPass, const FString& What) { R += FString::Printf(TEXT("  [%s] %s\n"), bPass ? TEXT("ok") : TEXT("FAIL"), *What); bOk &= bPass; };
    FNav& N = Nav(G);

    // ---- 1. census
    {
        const TArray<int64> Ids = Reader.ListRecords(TEXT("NAVM"));
        int64 Tris = 0, Verts = 0, Plain = 0, PlainBack = 0, LinkE = 0, LinkBack = 0, Ledges = 0, GridYes = 0, GridNo = 0, GridAlt = 0, Found = 0, NotFound = 0, Water = 0, Pref = 0, NoLarge = 0, Skip20 = 0;
        int32 Read = 0, NoInfo = 0, NoGrid = 0, Interior = 0, Exterior = 0, GridXY = 0, GridYX = 0, GridNone = 0; TSet<int64> Cells; TMap<uint32, int32> LinkType; int64 LinkSame = 0, LinkDiff = 0; float LinkWorst = 0;
        for (int64 Id : Ids)
        {
            const FMesh* M = N.Mesh(Id); if (!M) continue;
            ++Read; Tris += M->T.Num(); Verts += M->V.Num(); Cells.Add(M->Cell);
            const FInfo* I = N.Infos.Find(Id); if (!I) ++NoInfo; else if (I->bExterior) ++Exterior; else ++Interior;
            if (!M->bGrid) ++NoGrid;
            for (int32 T = 0; T < M->T.Num(); ++T)
            {
                const FTri& K = M->T[T];
                if (K.Flags & 0x200) ++Water;
                if (K.Flags & 0x40) ++Pref;
                if (K.Flags & 0x10) ++NoLarge;
                if (K.Flags & 0x20) ++Skip20;
                for (int32 E = 0; E < 3; ++E)
                {
                    if (K.N[E] == NoTri) continue;
                    const FMesh* OM; uint16 OT; int32 OE; const bool bBack = N.Adjacent(M, uint16(T), E, OM, OT, OE);
                    if (K.Flags & (1u << E))
                    {
                        ++LinkE; LinkBack += bBack; if (N.Ledge(M, uint16(T), E)) ++Ledges;
                        if (M->L.IsValidIndex(K.N[E])) ++LinkType.FindOrAdd(M->L[K.N[E]].Type);
                        if (bBack && !N.Ledge(M, uint16(T), E))
                        {   // do the two sides of a link hold the same edge
                            P3 A, B, A2, B2; M->Edge(uint16(T), E, A, B); OM->Edge(OT, OE, A2, B2);
                            const float D = FMath::Min(FMath::Max((A - A2).Size(), (B - B2).Size()), FMath::Max((A - B2).Size(), (B - A2).Size()));
                            if (D <= 1.f) ++LinkSame; else { ++LinkDiff; LinkWorst = FMath::Max(LinkWorst, D); }
                        }
                    }
                    else { ++Plain; PlainBack += bBack; }
                }
                if (T == 0 && I && I->bExterior)
                {   // the NVMI grid order: the cell of the navmesh's first triangle against (x, y) and against (y, x)
                    const P3 C = M->Centre(0); const int32 CX = FMath::FloorToInt(C.X / 4096.f), CY = FMath::FloorToInt(C.Y / 4096.f);
                    if (CX == I->GX && CY == I->GY) ++GridXY; else if (CX == I->GY && CY == I->GX) ++GridYX; else ++GridNone;
                }
                if (M->bGrid)
                {
                    const P3 C = M->Centre(uint16(T));
                    const TArray<uint16>* L = M->TriList(C); if (L && L->Contains(uint16(T))) ++GridYes; else ++GridNo;
                    if (C.X >= M->GridMin.X && C.X <= M->GridMax.X && C.Y >= M->GridMin.Y && C.Y <= M->GridMax.Y)
                    {   // the other cell order (column x count + row), to show which one the files use
                        const uint32 Col = FMath::Min(uint32(FMath::FloorToFloat((C.X - M->GridMin.X) / M->GridW)), M->GridN - 1), Row = FMath::Min(uint32(FMath::FloorToFloat((C.Y - M->GridMin.Y) / M->GridH)), M->GridN - 1);
                        const int32 Alt = int32(Col * M->GridN + Row); if (M->Grid.IsValidIndex(Alt) && M->Grid[Alt].Contains(uint16(T))) ++GridAlt;
                    }
                    if (!(K.Flags & 0x20)) { const uint16 F = M->FindTriangle(C); if (F != NoTri && OnTri(M, F, C, 0.01f)) ++Found; else ++NotFound; }
                }
            }
        }
        int64 Std = 0, Prf = 0, Drs = 0, DoorPortal = 0, Islands = 0;
        for (const auto& K : N.Infos)
        {
            Std += K.Value.Std.Num(); Prf += K.Value.Preferred.Num(); Drs += K.Value.Doors.Num(); Islands += K.Value.bIsland;
            for (int64 D : K.Value.Doors) { const FNvRefState& S = G.Ref(D); if (S.bLoaded && S.TeleportRef && N.Door(S.TeleportRef).PortalMesh) ++DoorPortal; }
        }
        R += FString::Printf(TEXT("== 1. The records ==\n  NAVM records %d, read %d (bad %d); %lld triangles, %lld vertices; %d cells have a navmesh\n"), Ids.Num(), Read, N.BadMeshes, Tris, Verts, Cells.Num());
        R += FString::Printf(TEXT("  NAVI: %d navmesh entries (%d interior, %d exterior navmeshes; %d NAVM with no entry; %lld islands); links: %lld connected, %lld preferred, %lld doors (%lld lead through a teleport door onto a navmesh)\n"),
            N.Infos.Num(), Interior, Exterior, NoInfo, Islands, Std, Prf, Drs, DoorPortal);
        R += FString::Printf(TEXT("  NAVI records %d, NVMI entries %d, NVCI entries %d; %s\n"), N.NaviRecords, N.NaviEntries, N.NaviLinks, *N.NaviNote.Left(400));
        R += FString::Printf(TEXT("  triangle flags: water (0x200) %lld, preferred (0x40) %lld, no large creatures (0x10) %lld, skipped by the lookup (0x20) %lld\n"), Water, Pref, NoLarge, Skip20);
        Line(Read > 0 && N.BadMeshes == 0, FString::Printf(TEXT("every NAVM record reads (%d of %d)"), Read, Ids.Num()));
        Line(Plain > 0 && PlainBack == Plain, FString::Printf(TEXT("plain edges: %lld, the neighbour names this triangle back on %lld"), Plain, PlainBack));
        Line(LinkE > 0 && LinkBack >= LinkE * 99 / 100, FString::Printf(TEXT("edge links to another navmesh: %lld, linked back on %lld (%lld are ledges, type 1, never crossed)"), LinkE, LinkBack, Ledges));
        { FString Ty; LinkType.KeySort([](uint32 A, uint32 B) { return A < B; }); for (const TPair<uint32, int32>& K : LinkType) Ty += FString::Printf(TEXT("type %u: %d; "), K.Key, K.Value);
          R += FString::Printf(TEXT("  edge link types: %s the two sides of a link hold the same edge (within 1 unit) on %lld links, a different edge on %lld (the furthest %.0f units apart)\n"), *Ty, LinkSame, LinkDiff, LinkWorst); }
        Line(GridXY > 0 && GridXY > GridYX * 100, FString::Printf(TEXT("NAVI grid of an outdoor navmesh = the cell of its first triangle (x, y): %d; swapped (y, x): %d; neither: %d"), GridXY, GridYX, GridNone));
        Line(GridYes > 0 && GridYes >= (GridYes + GridNo) * 999 / 1000, FString::Printf(TEXT("lookup grid: the cell at a triangle's centre lists that triangle for %lld of %lld (row x count + column, the decompile's order; the other order: %lld); %d navmeshes have no grid"), GridYes, GridYes + GridNo, GridAlt, NoGrid));
        Line(Found > 0 && NotFound * 1000 <= Found, FString::Printf(TEXT("triangle lookup (0x00696a50) at each triangle's centre finds a triangle that holds the point: %lld, none %lld (a triangle more than 64 under another one hides)"), Found, NotFound));
        R += FString::Printf(TEXT("  fPathingLargeActorRadius in the game files: %s\n"), N.LargeRadius >= 0 ? *FString::Printf(TEXT("%.1f"), N.LargeRadius) : TEXT("no value (rule off, U_NavOff 5)"));
    }

    // ---- 2. real start / goal pairs
    R += TEXT("\n== 2. Routes: each placed NPC to the place of each of its own travel-first packages ==\n");
    {
        struct FPair { int64 Actor, Pack, Target; };
        TArray<FPair> Pairs, FoundPairs; TMap<int64, TArray<int64>> BasePacks;
        for (int64 Id : Reader.ListRecords(TEXT("ACHR")))
        {
            FNvLocation L; FString E; if (!Reader.ReadLocation(Id, L, E) || !L.HasPosition) continue;
            TArray<int64>* Packs = BasePacks.Find(L.BaseId);
            if (!Packs)
            {
                Packs = &BasePacks.Add(L.BaseId); FNvRecord Rec; NvForms::FActor A;
                if (Reader.ReadRecord(L.BaseId, Rec, E) && Rec.Signature == TEXT("NPC_") && NvForms::NvReadActor(Reader, Rec, A, E))
                    for (int64 P : A.Packages)
                    {
                        TArray<int32> Steps; NvPackageProcedures(G, P, Steps); if (Steps.IsEmpty() || Steps[0] != 0) continue;
                        FNvRecord PR; NvForms::FPackage PD;
                        if (Reader.ReadRecord(P, PR, E) && NvForms::NvReadPackage(Reader, PR, PD, E) && PD.Location1.Num() && PD.Location1[0].Type == 0 && PD.Location1[0].Value) { Packs->Add(P); Packs->Add(PD.Location1[0].Value); }
                    }
            }
            for (int32 I = 0; I + 1 < Packs->Num(); I += 2) Pairs.Add({ Id, (*Packs)[I], (*Packs)[I + 1] });
        }
        int32 Found = 0, NoWalker = 0, NoTarget = 0, Legs = 0, Doors = 0, StraightLegs = 0, Incomplete = 0, MultiLeg = 0;
        int64 Nodes = 0, NodeOff = 0, NodeOtherTri = 0, NodeSeam = 0, Curve = 0, CurveOff = 0, TrisWalked = 0; double Length = 0, WorstOff = 0; float WorstNode = 0; TMap<FString, int32> Why, StartWhy; FString OffList, WhyList, StartList, OutList; float RadiusSeen = 0;
        for (const FPair& P : Pairs)
        {
            const FNvRefState A = G.Ref(P.Actor); const FNvRefState T = G.Ref(P.Target);
            if (!A.bLoaded || !T.bLoaded) { ++NoTarget; continue; }
            NvNav::FWalker W; if (!NvNav::WalkerOf(G, P.Actor, W)) { ++NoWalker; continue; }
            RadiusSeen = W.Radius;
            NvNav::FPath Path;
            if (!NvNav::FindPath(G, { A.Pos, A.Cell, A.World }, { T.Pos, T.Cell, T.World }, W, 100.f, Path))
            {
                ++Why.FindOrAdd(Path.Why);
                if (Path.Why.Contains(TEXT("at the start")))
                {   // which kind of start has no navmesh
                    const int64 Sp = A.World ? A.World : A.Cell; const bool bExt = N.Worlds.Contains(Sp);
                    const TArray<int64>* Ms = bExt ? N.Exterior.Find(FNav::ExtKey(Sp, FMath::FloorToInt(float(A.Pos.X) / 4096.f), FMath::FloorToInt(float(A.Pos.Y) / 4096.f))) : N.Interior.Find(Sp);
                    ++StartWhy.FindOrAdd(FString::Printf(TEXT("%s, its cell has %s"), bExt ? TEXT("outdoors") : TEXT("indoors"), Ms && Ms->Num() ? TEXT("a navmesh but none near the point") : TEXT("no navmesh at all")));
                    if (Ms && Ms->Num() && StartList.Len() < 300) StartList += FString::Printf(TEXT("%08X at (%.0f, %.0f, %.0f) cell %08X; "), uint32(P.Actor), A.Pos.X, A.Pos.Y, A.Pos.Z, uint32(A.Cell));
                    if (bExt && !(Ms && Ms->Num()) && OutList.Len() < 500) OutList += FString::Printf(TEXT("%08X at (%.0f, %.0f, %.0f) world %08X cell %08X grid (%d, %d); "), uint32(P.Actor), A.Pos.X, A.Pos.Y, A.Pos.Z, uint32(A.World), uint32(A.Cell), FMath::FloorToInt(float(A.Pos.X) / 4096.f), FMath::FloorToInt(float(A.Pos.Y) / 4096.f));
                }
                if (WhyList.Len() < 600) WhyList += FString::Printf(TEXT("%08X->%08X(%s) "), uint32(P.Actor), uint32(P.Target), *Path.Why.Left(24));
                continue;
            }
            ++Found; FoundPairs.Add(P); Legs += Path.Legs.Num(); MultiLeg += Path.Legs.Num() > 1;
            for (const NvNav::FLeg& L : Path.Legs)
            {
                Doors += L.Door != 0; StraightLegs += L.bStraight; Incomplete += L.bIncomplete; TrisWalked += L.Triangles;
                for (int32 I = 0; I < L.Nodes.Num(); ++I)
                {
                    const NvNav::FNode& K = L.Nodes[I]; ++Nodes;
                    if (!OnTri(N.Mesh(K.Mesh), K.Tri, P3(K.Pos), 2.f))
                    {   // not on the triangle it names: is it on the navmesh at all, and how far from that triangle
                        const FMesh* M = N.Mesh(K.Mesh); float Dm = FLT_MAX;
                        if (M && M->T.IsValidIndex(K.Tri)) for (int32 E = 0; E < 3; ++E) { P3 Ea, Eb; M->Edge(uint16(K.Tri), E, Ea, Eb); P3 Q(K.Pos); Q.Z = 0; Ea.Z = 0; Eb.Z = 0; Dm = FMath::Min(Dm, DistToSeg(Q, Ea, Eb)); }
                        const bool bAny = N.Exact(L.Space, P3(K.Pos)).Ok();
                        ++NodeOtherTri;
                        if (!bAny && InSeam(N, M, P3(K.Pos), 2.f)) { ++NodeSeam; continue; }
                        if (!bAny) { ++NodeOff; WorstNode = FMath::Max(WorstNode, Dm); if (OffList.Len() < 900) OffList += FString::Printf(TEXT("%08X->%08X node %d of %d kind %d at (%.0f, %.0f, %.0f) mesh %08X tri %d (%.1f off%s) "), uint32(P.Actor), uint32(P.Target), I, L.Nodes.Num(), K.Kind, K.Pos.X, K.Pos.Y, K.Pos.Z, uint32(K.Mesh), K.Tri, Dm, L.bIncomplete ? TEXT(", route stops short") : TEXT("")); }
                    }
                    if (I > 0) Length += (K.Pos - L.Nodes[I - 1].Pos).Size();
                }
                for (float Tp = 0; Tp <= float(L.Nodes.Num() - 1); Tp += 0.1f)
                {   // the curve the actor's tether runs on, in the handler's own steps of 0.1
                    const FVector Pt = NvNav::PointAt(L, Tp); ++Curve;
                    if (N.Exact(L.Space, P3(Pt)).Ok()) continue;
                    ++CurveOff; const int32 I = FMath::Min(int32(Tp), L.Nodes.Num() - 2);
                    const double Off = FMath::PointDistToSegment(Pt, L.Nodes[I].Pos, L.Nodes[I + 1].Pos); WorstOff = FMath::Max(WorstOff, Off);
                }
            }
        }
        R += FString::Printf(TEXT("  pairs %d (placed NPC x its package with a reference place); the walker's radius = width x 0.6 = %.1f units for the last NPC\n"), Pairs.Num(), RadiusSeen);
        R += FString::Printf(TEXT("  route found %d; no route %d; place or actor not loaded %d; actor with no width %d\n"), Found, Pairs.Num() - Found - NoTarget - NoWalker, NoTarget, NoWalker);
        { TMap<FString, int32> Wy; for (const TPair<int64, FString>& K : N.WidthWhy) ++Wy.FindOrAdd(K.Value.Mid(K.Value.Find(TEXT(" ")) + 1).Left(90)); for (const TPair<FString, int32>& K : Wy) R += FString::Printf(TEXT("    no width: %s: %d actors\n"), *K.Key, K.Value); }
        for (const TPair<FString, int32>& K : Why) R += FString::Printf(TEXT("    no route: %s: %d\n"), *K.Key, K.Value);
        for (const TPair<FString, int32>& K : StartWhy) R += FString::Printf(TEXT("      start %s: %d\n"), *K.Key, K.Value);
        if (StartList.Len()) R += FString::Printf(TEXT("      such starts: %s\n"), *StartList);
        if (OutList.Len()) R += FString::Printf(TEXT("      outdoor starts with no navmesh in their cell: %s\n"), *OutList);
        if (WhyList.Len()) R += FString::Printf(TEXT("    first of them: %s\n"), *WhyList);
        R += FString::Printf(TEXT("  the routes: %d stretches (%d routes go through a door, %d doors in all), %d stretches are one straight line, %d stop short; %lld path nodes, %.0f units in all, %lld triangles in the searched chains\n"),
            Legs, MultiLeg, Doors, StraightLegs, Incomplete, Nodes, Length, TrisWalked);
        Line(Pairs.Num() > 500 && Found > Pairs.Num() / 2, FString::Printf(TEXT("a route is found for %d of %d real pairs"), Found, Pairs.Num()));
        // Not every node can be on a triangle: the game's own walk (0x006b2060) counts the gap between two linked navmeshes as ground, and a route that stops short has its end pulled back by 2 x the radius (0x006b1970).
        Line(Nodes > 0 && NodeOff * 200 <= Nodes, FString::Printf(TEXT("path nodes on the navmesh: %lld of %lld (on the triangle they name within 2 units %lld; on a triangle next to it %lld; in the strip between two linked navmeshes %lld); on no triangle %lld (%.2f %%, the furthest %.1f units off; limit 0.5 %%). The first: %s"),
            Nodes - NodeOff, Nodes, Nodes - NodeOtherTri, NodeOtherTri - NodeOff - NodeSeam, NodeSeam, NodeOff, Nodes ? 100.0 * NodeOff / Nodes : 0.0, WorstNode, *OffList));
        R += FString::Printf(TEXT("  (not a pass / fail line) the curve between the nodes, sampled every 0.1: %lld points, %lld (%.2f %%) have no triangle under them; the furthest is %.1f units from the straight line between its two nodes\n"), Curve, CurveOff, Curve ? 100.0 * CurveOff / Curve : 0.0, WorstOff);

        // ---- 2b. walk a sample of those routes, frame by frame (the package travel step's own walk, 60 frames a second, 3 minutes at most)
        int32 Walked = 0, Arrived = 0, StillWalking = 0, StoppedShort = 0, AtDoor = 0, DoorsUsed = 0, ScriptMoved = 0; int64 Frames = 0, OffFrames = 0, SeamFrames = 0; double Dist = 0, WorstStep = 0, SpeedMax = 0; int64 WorstWho = 0; int32 WorstFrame = 0, WorstLeg = 0;
        const int32 Step = FMath::Max(1, FoundPairs.Num() / 300);
        TMap<int64, int32> OffBy; TMap<int64, FString> OffNote; TMap<FString, FString> DoorWhy; TMap<FString, int32> DoorWhyN;
        for (int32 I = 0; I < FoundPairs.Num(); I += Step)
        {
            const FPair& P = FoundPairs[I]; FNvRefState& S = G.Ref(P.Actor); const FNvRefState T = G.Ref(P.Target);
            FNvLocation Home; FString E; if (!Reader.ReadLocation(P.Actor, Home, E)) continue;
            G.SetPos(P.Actor, Home.CellId, Home.WorldId, Home.GamePosition, FVector::ZeroVector); S.Walk.Reset();   // back to its placed position (an earlier pair may have walked this actor)
            if (!G.IsEnabled(P.Actor)) G.SetEnabled(P.Actor, true);   // the check's own move: live AI walks only enabled actors (NvTickPackages skips bDisabled)
            ++Walked; bool bThere = false; int32 F = 0; FVector Last = S.Pos; int64 LastCell = S.Cell; int32 LastLeg = 0;
            double Base = 0; if (!G.Script.GameSetting(TEXT("fMoveBaseSpeed"), Base)) NvGmstDefault(TEXT("fMoveBaseSpeed"), Base);
            const double Speed = G.Av(P.Actor, NvAv::SpeedMult) * 0.01 * Base;
            for (; F < 60 * 180; ++F)
            {
                bThere = NvWalkTo(G, P.Actor, T.Pos, T.Cell, T.World, 100.0, false, 1.f / 60.f);
                if (!S.Walk) { if (!S.bFadeMove) break; S.bFadeMove = false; ++ScriptMoved; Last = S.Pos; LastCell = S.Cell; LastLeg = 0; continue; }   // its door's script moved it (MoveToMarkerWithFade): the walk goes on from there
                const bool bDoor = S.Walk->Leg != LastLeg; if (bDoor) { ++DoorsUsed; LastLeg = S.Walk->Leg; }
                if (!bDoor && S.Cell == LastCell) { const double D = FVector::Dist2D(S.Pos, Last); Dist += D; if (D > WorstStep) { WorstStep = D; WorstWho = P.Actor; WorstFrame = F; WorstLeg = S.Walk->Leg; } }
                Last = S.Pos; LastCell = S.Cell; ++Frames;
                if (!N.Exact(S.World ? S.World : S.Cell, P3(S.Pos)).Ok())
                {
                    ++OffFrames; int32& C = OffBy.FindOrAdd(P.Actor); ++C;
                    if (C == 1 || C == 200)
                    {   // for the report: where its first and its 200th frame off the navmesh are
                        const int64 Sp = S.World ? S.World : S.Cell; const FAt Near = N.Locate(Sp, P3(S.Pos));
                        OffNote.FindOrAdd(P.Actor) += FString::Printf(TEXT("[frame %d leg %d/%d param %.1f pos (%.0f, %.0f, %.0f) nearest tri %s centre dz %.0f dxy %.0f] "), F, S.Walk->Leg, S.Walk->Path.Legs.Num(), S.Walk->Param, S.Pos.X, S.Pos.Y, S.Pos.Z,
                            Near.Ok() ? TEXT("yes") : TEXT("none"), Near.Ok() ? Near.M->Centre(Near.T).Z - float(S.Pos.Z) : 0.f, Near.Ok() ? XYLen(Near.M->Centre(Near.T) - P3(S.Pos)) : 0.f);
                    }
                }
                if (bThere || S.MoveVel.IsZero()) break;
            }
            SpeedMax = FMath::Max(SpeedMax, Speed);
            if (bThere) ++Arrived; else if (F >= 60 * 180) ++StillWalking; else if (S.Walk && S.Walk->bStuck) { ++AtDoor;
                const int64 Dr = S.Walk->Path.Legs[S.Walk->Leg].Door; const FNvRefState& D = G.Ref(Dr);
                const TCHAR* DoorCause = !G.IsEnabled(P.Actor) ? TEXT("walker switched off by its enable parent (the Activate command skips a disabled action ref: 0x005b59f0)")
                    : D.bLocked && !(D.Key && G.ItemCount(P.Actor, D.Key) > 0) ? TEXT("locked, no key")
                    : G.HasBlock(Dr, NvScr::BlockOnActivate) ? TEXT("its OnActivate script does not send an NPC through")
                    : TEXT("not built");
                FString& L = DoorWhy.FindOrAdd(DoorCause); if (L.Len() < 200) L += FString::Printf(TEXT("%08X at %08X; "), uint32(P.Actor), uint32(Dr)); ++DoorWhyN.FindOrAdd(DoorCause); } else ++StoppedShort;
            S.Walk.Reset();
        }
        R += FString::Printf(TEXT("\n== 2b. Walked: every %d. route, frame by frame ==\n  %d NPCs walked %.0f units in %lld frames; %d teleport doors gone through; %d times a door script moved the walker itself (MoveToMarkerWithFade: the path is asked again)\n"), Step, Walked, Dist, Frames, DoorsUsed, ScriptMoved);
        Line(Walked > 100 && Arrived > 0 && Arrived + StillWalking + StoppedShort + AtDoor == Walked, FString::Printf(TEXT("%d arrive at their place; %d are still walking after 3 minutes (long routes); %d stand at the end of a route that stops short; %d stand at a door that did not let them through (by cause below)"), Arrived, StillWalking, StoppedShort, AtDoor));
        for (const TPair<FString, int32>& K : DoorWhyN) R += FString::Printf(TEXT("    at a door, %s: %d: %s\n"), *K.Key, K.Value, *DoorWhy.FindRef(K.Key));
        { OffBy.ValueSort([](int32 A, int32 B) { return A > B; }); int32 Shown = 0; for (const TPair<int64, int32>& K : OffBy) { if (Shown++ >= 3) break; R += FString::Printf(TEXT("    most frames off the navmesh: %08X: %d frames: %s\n"), uint32(K.Key), K.Value, *OffNote.FindRef(K.Key)); } R += FString::Printf(TEXT("    walkers with any frame off the navmesh: %d\n"), OffBy.Num()); }
        Line(Frames > 0 && OffFrames * 50 <= Frames, FString::Printf(TEXT("walked frames with a navmesh triangle under the actor: %lld of %lld; with none %lld (%.2f %%, limit 2 %%: the curve's bulge at a corner and the gaps between linked navmeshes)"), Frames - OffFrames, Frames, OffFrames, Frames ? 100.0 * OffFrames / Frames : 0.0));
        Line(WorstStep <= SpeedMax / 60.0 * 1.001 + 0.01, FString::Printf(TEXT("no frame moves further than the walk speed allows (longest step %.3f units by %08X at frame %d leg %d, the fastest walker's step %.3f)"), WorstStep, uint32(WorstWho), WorstFrame, WorstLeg, SpeedMax / 60.0));
    }

    // ---- 3. Doc Mitchell's chair package, walked
    R += TEXT("\n== 3. Doc Mitchell walks to his chair (package 001055BD, the opening) ==\n");
    {
        if (!G.StartNewGame(Error)) { Report = R + Error; return false; }
        const int64 Doc = 0x00104C0F; G.SetActiveRefs(TSet<int64>{ Doc });
        const int64 Chair = G.FormByEditorId(TEXT("REFR"), TEXT("DocMitchellChairREF"));
        for (int32 I = 0; I < 30; ++I) NvTickPackages(G, 1.f / 60.f);
        FNvRefState& S = G.Ref(Doc); const FNvRefState Ch = G.Ref(Chair);
        NvLeaveFurniture(G, Doc);
        FNvLocation Home; FString E; Reader.ReadLocation(Doc, Home, E);
        G.SetPos(Doc, Home.CellId, Home.WorldId, Home.GamePosition, FVector::ZeroVector);        // his own placed position
        NvSetScriptPackage(G, Doc, 0x001055BD);
        int32 Frames = 0, WalkFrames = 0, OffFrames = 0, RouteNodes = 0, RouteLegs = 0; bool bRoute = false, bStraight = false; double Walked = 0; FVector Last = S.Pos; FString Nodes;
        for (; Frames < 60 * 60 && !(S.FurnitureRef == Chair && S.SitSleepState == 4); ++Frames)
        {
            NvTickPackages(G, 1.f / 60.f);
            if (S.Walk && S.Walk->Path.bFound && !bRoute)
            {
                bRoute = true; RouteLegs = S.Walk->Path.Legs.Num(); bStraight = S.Walk->Path.Legs[0].bStraight;
                for (const NvNav::FLeg& L : S.Walk->Path.Legs) { RouteNodes += L.Nodes.Num(); for (const NvNav::FNode& K : L.Nodes) Nodes += FString::Printf(TEXT("(%.0f, %.0f, %.0f) "), K.Pos.X, K.Pos.Y, K.Pos.Z); }
            }
            if (!S.MoveVel.IsZero()) { ++WalkFrames; Walked += FVector::Dist(S.Pos, Last); if (!NvNav::OnNavmesh(G, { S.Pos, S.Cell, S.World })) ++OffFrames; }
            Last = S.Pos;
        }
        R += FString::Printf(TEXT("  from his placed position (%.0f, %.0f, %.0f) to the chair at (%.0f, %.0f, %.0f): straight distance %.0f units\n"), Home.GamePosition.X, Home.GamePosition.Y, Home.GamePosition.Z, Ch.Pos.X, Ch.Pos.Y, Ch.Pos.Z, FVector::Dist(Home.GamePosition, Ch.Pos));
        R += FString::Printf(TEXT("  the route's nodes: %s\n"), *Nodes);
        Line(bRoute, FString::Printf(TEXT("a navmesh route is found: %d stretch(es), %d nodes%s"), RouteLegs, RouteNodes, bStraight ? TEXT(", one straight line (the game's straight-line-first test passed)") : TEXT(", round corners")));
        Line(S.FurnitureRef == Chair && S.SitSleepState == 4 && WalkFrames > 30, FString::Printf(TEXT("he walks %.0f units in %.1f s and ends seated in DocMitchellChairREF %08X (sit state %d)"), Walked, WalkFrames / 60.0, uint32(Chair), S.SitSleepState));
        Line(OffFrames == 0, FString::Printf(TEXT("every walked frame stands on a navmesh triangle (%d frames, %d off)"), WalkFrames, OffFrames));
    }
    R += TEXT("\nUNPROVEN rows of this area:");
    for (const FNvUnproven::FRow& Row : FNvUnproven::All()) if (Row.Area == TEXT("AI") && (Row.What.Contains(TEXT("path")) || Row.What.Contains(TEXT("route")))) R += FString::Printf(TEXT("\n  - %s -- %s"), *Row.What, *Row.Searched);
    R += FString::Printf(TEXT("\n\nNEW VEGAS CHECK Navmesh %s  (%.1fs)\n"), bOk ? TEXT("PASS") : TEXT("FAIL"), FPlatformTime::Seconds() - T0);
    Report = R;
    return bOk;
}
static FNvCheck GNavmeshCheck(TEXT("Navmesh"), &CheckNavmesh);
}
