// NvSpeedTree: .spt tree file reader and Nukacola's own procedural tree generator.
// Parses the .spt binary token stream for file-format interoperability and builds bark tube meshes and leaf card clusters
// using Nukacola's own procedural geometry builder (no SpeedTree geometry code, no Newran). The .spt reader still
// follows SpeedTreeRT's loader as shown in the decompile (fnv_decomp): token numbers, value types and check order.
// No UObject here: safe for worker threads and the headless "Plants" check. Units: game units, Z up.
#pragma once
#include "CoreMinimal.h"

struct FNvSptSpline                                  // "BezierSpline min max noise { n points }" sampled curve
{
    float Min = 0, Max = 0, Noise = 0;
    TArray<float> Y;                                 // evenly spaced samples along [0, 1]
    bool bOk = false;
};

struct FNvSptLevel                                   // one branch level (0 = trunk, higher indices = child limbs)
{
    int32 Sides = 0, Segments = 0;                   // tokens 6008, 6009
    float Lower = 0, Upper = 0, Children = 0, Width = 0, Height = 0;   // tokens 6010..6014
    bool bFixedWidth = false, bFixedHeight = false;  // tokens 6015, 6016
    bool bAnimate = false; float Twist = 0;          // texture controls (section 15000): bool + float per level
    float Exponent = 1.f;                            // flare section token 16002 (segment spacing exponent)
    int32 FlareCount = 0; float Flare[9] = {};       // tokens 16003 count; 16004..16012 flare parameters
    FNvSptSpline Orientation, Bend, Material, Variation, Noise, Length, Thickness, Radius, Base;   // tokens 6000..6007, 6017
};

struct FNvSptLeaf                                    // one leaf type record (tokens 1009..1008)
{
    bool bFlag = false;                              // token 4000
    FVector Color = FVector(1, 1, 1);                // token 4001
    float Jitter = 0;                                // token 4002
    FString Texture;                                 // token 4003 (file name only)
    FVector Origin = FVector::ZeroVector;            // token 4004: card pivot as a fraction of the card
    FVector SizeA = FVector::ZeroVector;             // token 4005
    FVector SizeB = FVector::ZeroVector;             // token 4006
};

struct FNvSptCollision { int32 Type = 0; FVector Pos = FVector::ZeroVector; float A = 0, B = 0, C = 0; };   // section 12000: 0 sphere (r), 1 cylinder (r, h), 2 box

struct FNvSptTree
{
    FString Path, BarkTexture;                       // BarkTexture: "textures\trees\branches\<name>.dds"
    bool bOk = false; FString Error;
    float LodFar = 0, LodNear = 0;                   // tokens 2001, 2003
    int32 Seed = 0;                                  // token 2005 (default tree seed)
    float Size = 0, SizeVariance = 0;                // tokens 2006, 2007: base tree size +- variance (before fTreeSizeConversion)
    int32 FlareSeed = 0;                             // token 16013: root flare seed
    TArray<FNvSptLevel> Levels;
    TArray<FNvSptLeaf> Leaves;
    float LeafThreshold = 0, LeafUpper = 0, LeafSpacing = 0; int32 LeafCount = 0, LeafMode = 0; bool bLeafEnabled = false; float LeafFactor = 0;   // tokens 3000..3002, 3007..3010
    TArray<TArray<float>> LeafUV;                    // token 10002: per leaf type 8 floats = 4 corner texture coordinates
    TArray<float> FrondUV; int32 FrondUVCount = 0;   // token 10003 (stored; fronds are not generated)
    bool bFronds = false; int32 FrondLevel = 0;      // tokens 13007, 13003
    TArray<FNvSptCollision> Collision;               // section 12000 objects
    FString CompositeTexture;                        // token 10005
    int32 Tokens = 0;                                // total tokens read
};

struct FNvSptCard { FVector Centre; int32 Type = 0; };

struct FNvSptMesh                                    // generated procedural tree geometry for one tree + seed
{
    TArray<FVector3f> Pos, Normal; TArray<FVector2f> UV; TArray<uint32> Index;   // bark triangles in game units
    TArray<FNvSptCard> Cards;                        // leaf cards: centre + leaf type index
    FBox Bounds = FBox(EForceInit::ForceInit);
    float Scale = 0;                                 // resolved trunk scale for this seed
    int32 BranchCount = 0, TubeCount = 0, BudsTried = 0, BudsRejected = 0;
    FString Skipped;                                 // features not generated (e.g. fronds)
};

constexpr float NvSptSizeConversion = 10.f;          // default fTreeSizeConversion game setting; overridden by GMST if present

bool NvSptParse(const TArray<uint8>& Bytes, FNvSptTree& Out, FString& Error);                    // false = not a readable .spt
void NvSptGenerate(const FNvSptTree& T, int32 Seed, float SizeConversion, FNvSptMesh& Out);      // Seed 0 or 1 = tree's own seed (token 2005)
FString NvSptBarkTexture(const FString& SptTextureName);                                         // maps .spt bark name to textures\trees\branches\<stem>.dds
FString NvSptLeafTexture(const FString& TreeIcon);                                               // maps TREE icon to textures\trees\leaves\<icon>
