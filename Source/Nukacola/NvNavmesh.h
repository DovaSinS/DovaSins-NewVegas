#pragma once
// NvNavmesh: path finding for a walking actor on the game's own navmesh (NAVM triangles, NAVI links between navmeshes), ported from the game's code.
// The steps, each with its source in NvNavmesh.cpp: the triangle under a point, the navmeshes and doors to go through, the search over triangles,
// the corner rounding by the actor's width (the "POV" search), and the curve through the path points that the actor follows.
#include "CoreMinimal.h"
class UNvGame;
class UNvGameReader;

namespace NvNav
{
// One node of a finished path: the place and the curve's tangent there (the game's PathingNode: location + tangent, 0x006e7e10).
struct FNode { FVector Pos = FVector::ZeroVector, Tan = FVector::ZeroVector; int64 Mesh = 0; int32 Tri = -1; uint8 Kind = 0; };   // Kind: 0 the start of a tangent line, 1 its end, 2 a node where the ground bends, 3 an end of a straight-line route
// The walk inside one space (an interior cell or a worldspace). Door: the teleport door the actor activates at its end (0 = the last leg).
struct FLeg { TArray<FNode> Nodes; int64 Door = 0, Space = 0; bool bStraight = false, bIncomplete = false; int32 Triangles = 0; };
struct FPath { TArray<FLeg> Legs; bool bFound = false; FString Why; };
struct FPlace { FVector Pos = FVector::ZeroVector; int64 Cell = 0, World = 0; };
// What the search needs to know of the walker (the game's PathingRequest, filled by InitFromActor 0x006e29f0).
struct FWalker { float Radius = 0; bool bSwims = true, bFlies = false; };

// The walker of an actor: Radius = its width x 0.6. False = its skeleton has no bound box (no path is made; nothing is invented).
bool WalkerOf(UNvGame& Game, int64 Actor, FWalker& Out);
// The whole route From -> To. TargetRadius = the package's arrival radius (PathingRequest centre radius).
bool FindPath(UNvGame& Game, const FPlace& From, const FPlace& To, const FWalker& Walker, float TargetRadius, FPath& Out);
// The curve of one leg: T = node index + fraction (PathingSolution::GetLocationAtSplineParameter 0x006e7a10).
FVector PointAt(const FLeg& Leg, float T);
// The point Dist further on along the curve from parameter Param (PathingSolution::FindPointOnPath 0x006e7e70, forward).
FVector PointAtDistance(const FLeg& Leg, float Param, float Dist);
// True when Pos lies on a navmesh triangle of that space (the game's triangle lookup, 0x006dd6f0).
bool OnNavmesh(UNvGame& Game, const FPlace& Place);
// The navmesh's height under a point (the triangle found for it, 0x006dd6f0, then its height there). False = no triangle under it.
bool GroundZ(UNvGame& Game, const FPlace& Place, double& Z);
// A random point on the navmesh about MinDist .. MaxDist from a place (Pathing_FindClosePointViaNavMesh 0x006d34d0). False = no triangle under the place.
bool ClosePoint(UNvGame& Game, const FPlace& Origin, float MinDist, float MaxDist, FVector& Out);
}

// The walk of one actor along a path (FNvRefState::Walk). Logic state only: the UE side reads the actor's position.
struct FNvWalk
{
    NvNav::FPath Path; NvNav::FWalker Walker;
    FVector Goal = FVector::ZeroVector; int64 GoalCell = 0, GoalWorld = 0; float Arrive = 0;
    int32 Leg = 0; float Param = 0;            // the leg walked and the curve parameter of the tether point (DetailedActorPathHandler m_fSplineParameter)
    FVector Tether = FVector::ZeroVector;      // the point on the curve the actor walks to (m_kPathVector3)
    float Travelled = 0;
    bool bStuck = false;                       // a door on the route did not let the actor through: it stands there until its goal changes
};
