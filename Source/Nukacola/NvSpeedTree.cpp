// NvSpeedTree.cpp: .spt reader and Nukacola's own procedural tree builder (rewritten 2026-11-29).
// Reads .spt files for interoperability with Fallout: New Vegas tree assets and generates bark tube meshes
// and leaf card clusters using Nukacola's own procedural algorithm. No SpeedTree geometry code and no Newran. Not clean-room: the reader
// below was reshaped from the earlier port of SpeedTreeRT's loader (via fnv_decomp), so its token numbers, value types
// and check order were learned from the decompile. Trees are the right kind in the right place, not the game's shapes.
#include "NvSpeedTree.h"
#include "NewVegasReader.h"

static FNvUnproven U_SptCleanRoom(
    TEXT("Trees"),
    TEXT("tree shape: our own procedural builder, not the game's SpeedTree shapes"),
    TEXT("searched: not ported on purpose; bark tubes and leaf cards come from Nukacola's own builder, so trees do not match the game's branch shapes; the .spt reader follows SpeedTreeRT's loader as shown in fnv_decomp; fronds, vertex lighting weights and wind are not built"));

namespace
{
// ---------------------------------------------------------------- .spt binary stream tokens
namespace SptTok
{
    constexpr int32 FileBegin = 1000, FileEnd = 1001;
    constexpr int32 TreeInfoBegin = 1002, TreeInfoEnd = 1003;
    constexpr int32 LeafInfoBegin = 1004, LeafInfoEnd = 1005;
    constexpr int32 LeafItemEnd = 1008, LeafArray = 1009;
    constexpr int32 WindBegin = 1011, WindEnd = 1012;
    constexpr int32 BranchTableBegin = 1014, BranchTableEnd = 1015;
    constexpr int32 BranchLevelBegin = 1016, BranchLevelEnd = 1017;

    constexpr int32 TreeBarkTexture = 2000, TreeLodFar = 2001, TreeBool2002 = 2002, TreeLodNear = 2003;
    constexpr int32 TreeInt2004 = 2004, TreeSeed = 2005, TreeSize = 2006, TreeSizeVariance = 2007;

    constexpr int32 LeafThreshold = 3000, LeafCount = 3001, LeafUpper = 3002, LeafBool3003 = 3003;
    constexpr int32 LeafFloat3004 = 3004, LeafFloat3005 = 3005, LeafBool3006 = 3006, LeafSpacing = 3007;
    constexpr int32 LeafMode = 3008, LeafEnabled = 3009, LeafFactor = 3010;

    constexpr int32 LeafFlag = 4000, LeafColor = 4001, LeafJitter = 4002, LeafTexture = 4003;
    constexpr int32 LeafOrigin = 4004, LeafSizeA = 4005, LeafSizeB = 4006, LeafFloat4007 = 4007;

    constexpr int32 WindVecMin = 5000, WindVecMax = 5004, WindFloat = 5005, WindBool = 5006;

    constexpr int32 LvlOrientation = 6000, LvlBend = 6001, LvlMaterial = 6002, LvlVariation = 6003;
    constexpr int32 LvlLength = 6004, LvlThickness = 6005, LvlRadius = 6006, LvlBase = 6007;
    constexpr int32 LvlSides = 6008, LvlSegments = 6009, LvlLower = 6010, LvlUpper = 6011;
    constexpr int32 LvlChildren = 6012, LvlWidth = 6013, LvlHeight = 6014;
    constexpr int32 LvlFixedWidth = 6015, LvlFixedHeight = 6016, LvlNoise = 6017;

    constexpr int32 ClusterBegin = 7000, ClusterEnd = 7001, ClusterLodBegin = 7002, ClusterLodEnd = 7003;
    constexpr int32 ClusterLeafBegin = 7004, ClusterLeafEnd = 7005;
    constexpr int32 ClusterIntA = 7006, ClusterBoolA = 7007, ClusterBoolB = 7008, ClusterVecA = 7010;
    constexpr int32 ClusterBoolC = 7011, ClusterBoolD = 7012, ClusterIntB = 7013, ClusterVecB = 7015, ClusterFloat = 7016;

    constexpr int32 LightingBegin = 8000, LightingEnd = 8001;
    constexpr int32 LodBegin = 9000, LodEnd = 9001, LodSubBegin = 9005, LodSubEnd = 9006;
    constexpr int32 TexCoordsBegin = 10000, TexCoordsEnd = 10001;
    constexpr int32 TexLeafUV = 10002, TexFrondUV = 10003, TexOtherUV = 10004, TexComposite = 10005;
    constexpr int32 WindMatrixBegin = 11000, WindMatrixEnd = 11001, WindMatrixCount = 11002;
    constexpr int32 CollisionBegin = 12000, CollisionEnd = 12001, CollisionSphere = 12002, CollisionBox = 12004;
    constexpr int32 FrondBegin = 13000, FrondEnd = 13001, FrondLevel = 13003, FrondStr = 13005;
    constexpr int32 FrondEnabled = 13007, FrondTexArray = 13008, FrondTexItemEnd = 14001, FrondTexName = 14002;
    constexpr int32 TexCtrlBegin = 15000, TexCtrlEnd = 15001, TexCtrlAnimate = 15002, TexCtrlTwist = 15003;
    constexpr int32 FlareBegin = 16000, FlareEnd = 16001, FlareExp = 16002, FlareCount = 16003;
    constexpr int32 FlareParamBase = 16004, FlareSeed = 16013, FlareExtra = 16014;
    constexpr int32 ShadowBegin = 18000, ShadowEnd = 18001, ShadowStr = 18005;
    constexpr int32 UserDataBegin = 19000, UserDataEnd = 19001, UserDataStr = 19002;
    constexpr int32 SuppTexBegin = 20000, SuppTexEnd = 20001, SuppTexStr = 20002, SuppTexFloats = 20005;
    constexpr int32 ExtraFloatA = 21000, ExtraFloatB = 21001, ExtraBool = 22000;
}

// ---------------------------------------------------------------- binary reader
struct FSptReader
{
    const uint8* Data = nullptr;
    int32 Size = 0;
    int32 Pos = 0;
    bool bErr = false;
    int32 Tokens = 0;

    bool End() const { return Pos >= Size; }

    int32 I32()
    {
        if (Pos < 0 || Size - Pos < 4) { bErr = true; Pos = Size; return 0; }
        int32 Val = 0;
        FMemory::Memcpy(&Val, Data + Pos, 4);
        Pos += 4;
        return Val;
    }

    int32 Token() { ++Tokens; return I32(); }

    float F32()
    {
        const int32 Bits = I32();
        float Val = 0.f;
        FMemory::Memcpy(&Val, &Bits, 4);
        return Val;
    }

    bool Bool()
    {
        if (Pos < 0 || Size - Pos < 1) { bErr = true; Pos = Size; return false; }
        return Data[Pos++] != 0;
    }

    FVector Vec3()
    {
        const float X = F32();
        const float Y = F32();
        const float Z = F32();
        return FVector(X, Y, Z);
    }

    FString Str()
    {
        const int32 Len = I32();
        if (Len < 0 || Len > Size - Pos) { bErr = true; Pos = Size; return FString(); }
        FString Out(Len, reinterpret_cast<const ANSICHAR*>(Data + Pos));
        Pos += Len;
        return Out;
    }
};

FString FileNameOnly(const FString& Path)
{
    int32 SlashBack = INDEX_NONE;
    Path.FindLastChar(TEXT('\\'), SlashBack);
    int32 SlashFwd = INDEX_NONE;
    Path.FindLastChar(TEXT('/'), SlashFwd);
    return Path.Mid(FMath::Max(SlashBack, SlashFwd) + 1);
}

// ---------------------------------------------------------------- cubic Bezier spline parser & evaluator
struct FSplinePt2D
{
    double X = 0.0;
    double Y = 0.0;
};

bool ParseBezierSpline(const FString& Text, FNvSptSpline& Out)
{
    TArray<FString> Tok;
    FString Cur;
    for (TCHAR C : Text)
    {
        if (C == TEXT(' ') || C == TEXT('\t') || C == TEXT('\n') || C == TEXT('\r'))
        {
            if (!Cur.IsEmpty()) { Tok.Add(MoveTemp(Cur)); Cur.Reset(); }
        }
        else if (C == TEXT('{') || C == TEXT('}'))
        {
            if (!Cur.IsEmpty()) { Tok.Add(MoveTemp(Cur)); Cur.Reset(); }
            Tok.Add(FString(1, &C));
        }
        else
        {
            Cur.AppendChar(C);
        }
    }
    if (!Cur.IsEmpty()) Tok.Add(MoveTemp(Cur));

    if (Tok.Num() < 6 || Tok[0] != TEXT("BezierSpline") || Tok[4] != TEXT("{")) return false;
    Out.Min = FCString::Atof(*Tok[1]);
    Out.Max = FCString::Atof(*Tok[2]);
    Out.Noise = FCString::Atof(*Tok[3]);

    const int32 Count = FCString::Atoi(*Tok[5]);
    if (Count < 1 || Count > 4096 || Tok.Num() < 6 + Count * 5) return false;

    TArray<FSplinePt2D> Anchors;
    TArray<FSplinePt2D> Tangents;
    TArray<double> HandleScale;
    Anchors.Reserve(Count);
    Tangents.Reserve(Count);
    HandleScale.Reserve(Count);

    for (int32 I = 0; I < Count; ++I)
    {
        const int32 Base = 6 + I * 5;
        const FSplinePt2D P{FCString::Atod(*Tok[Base]), FCString::Atod(*Tok[Base + 1])};
        FSplinePt2D D{FCString::Atod(*Tok[Base + 2]), FCString::Atod(*Tok[Base + 3])};
        const double Len = FMath::Sqrt(D.X * D.X + D.Y * D.Y);
        if (Len > 1e-12) { D.X /= Len; D.Y /= Len; }
        else { D = {1.0, 0.0}; }
        Anchors.Add(P);
        Tangents.Add(D);
        HandleScale.Add(FCString::Atod(*Tok[Base + 4]));
    }

    constexpr int32 TableBins = 256;
    Out.Y.SetNumZeroed(TableBins);

    if (Count == 1)
    {
        for (int32 J = 0; J < TableBins; ++J) Out.Y[J] = float(Anchors[0].Y);
        Out.bOk = true;
        return true;
    }

    // Evaluate all cubic Bernstein segments into a dense polyline, then sample y(x) uniformly across [0, 1].
    constexpr int32 PolySamples = 512;
    TArray<FSplinePt2D> Poly;
    Poly.SetNum(PolySamples);
    for (int32 I = 0; I < PolySamples; ++I)
    {
        const double U = double(I) / double(PolySamples - 1) * double(Count - 1);
        const int32 Seg = FMath::Clamp(int32(U), 0, Count - 2);
        const double T = FMath::Clamp(U - double(Seg), 0.0, 1.0);
        const double OneMinusT = 1.0 - T;

        const FSplinePt2D C0 = Anchors[Seg];
        const FSplinePt2D C1{C0.X + Tangents[Seg].X * HandleScale[Seg], C0.Y + Tangents[Seg].Y * HandleScale[Seg]};
        const FSplinePt2D C3 = Anchors[Seg + 1];
        const FSplinePt2D C2{C3.X - Tangents[Seg + 1].X * HandleScale[Seg + 1], C3.Y - Tangents[Seg + 1].Y * HandleScale[Seg + 1]};

        const double B0 = OneMinusT * OneMinusT * OneMinusT;
        const double B1 = 3.0 * OneMinusT * OneMinusT * T;
        const double B2 = 3.0 * OneMinusT * T * T;
        const double B3 = T * T * T;
        Poly[I] = {
            B0 * C0.X + B1 * C1.X + B2 * C2.X + B3 * C3.X,
            B0 * C0.Y + B1 * C1.Y + B2 * C2.Y + B3 * C3.Y
        };
    }

    const double XStart = Anchors[0].X;
    const double XSpan = Anchors.Last().X - XStart;
    Out.Y[0] = float(Anchors[0].Y);
    Out.Y[TableBins - 1] = float(Anchors.Last().Y);

    int32 Cursor = 0;
    for (int32 J = 1; J < TableBins - 1; ++J)
    {
        const double TargetX = XStart + (double(J) / double(TableBins - 1)) * XSpan;
        while (Cursor + 1 < PolySamples - 1 && Poly[Cursor + 1].X < TargetX) ++Cursor;
        const double DX = Poly[Cursor + 1].X - Poly[Cursor].X;
        const double Alpha = FMath::Abs(DX) > 1e-12 ? FMath::Clamp((TargetX - Poly[Cursor].X) / DX, 0.0, 1.0) : 0.0;
        Out.Y[J] = float(Poly[Cursor].Y + (Poly[Cursor + 1].Y - Poly[Cursor].Y) * Alpha);
    }

    Out.bOk = true;
    return true;
}

// ---------------------------------------------------------------- deterministic SplitMix64 PRNG
struct FPrng
{
    uint64 State = 0;

    explicit FPrng(int32 Seed)
    {
        State = uint64(uint32(Seed)) ^ 0x9E3779B97F4A7C15ULL;
        NextU64();
    }

    uint64 NextU64()
    {
        State += 0x9E3779B97F4A7C15ULL;
        uint64 Z = State;
        Z = (Z ^ (Z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        Z = (Z ^ (Z >> 27)) * 0x94D049BB133111EBULL;
        return Z ^ (Z >> 31);
    }

    float Unit() { return float((NextU64() >> 40) * (1.0 / 16777216.0)); }
    float Range(float Lo, float Hi) { return Hi <= Lo ? Lo : Lo + (Hi - Lo) * Unit(); }
    int32 Index(int32 Count) { return Count <= 1 ? 0 : int32(NextU64() % uint64(Count)); }
};

float EvalSpline(const FNvSptSpline& S, float T, FPrng& Rng)
{
    if (S.Y.Num() < 2) return S.Min;
    const float Clamped = FMath::Clamp(T, 0.f, 1.f);
    const float Pos = Clamped * float(S.Y.Num() - 1);
    const int32 I = FMath::Clamp(int32(Pos), 0, S.Y.Num() - 2);
    const float Frac = Pos - float(I);
    const float Norm = S.Y[I] + (S.Y[I + 1] - S.Y[I]) * Frac;
    float Val = S.Min + (S.Max - S.Min) * Norm;
    if (S.Noise > 0.f) Val += Rng.Range(-S.Noise, S.Noise);
    return Val;
}

float EvalSplineAmp(const FNvSptSpline& S, float T)
{
    if (S.Y.Num() < 2) return 0.f;
    const float Pos = FMath::Clamp(T, 0.f, 1.f) * float(S.Y.Num() - 1);
    const int32 I = FMath::Clamp(int32(Pos), 0, S.Y.Num() - 2);
    const float Frac = Pos - float(I);
    const float Norm = S.Y[I] + (S.Y[I + 1] - S.Y[I]) * Frac;
    return Norm * S.Noise;
}

// ---------------------------------------------------------------- Nukacola's own procedural tree builder
struct FTreeFrame
{
    FVector3f Right = FVector3f(1, 0, 0);
    FVector3f Up = FVector3f(0, 1, 0);
    FVector3f Dir = FVector3f(0, 0, 1);

    void Reorthogonalize(const FVector3f& NewDir)
    {
        const FVector3f D = NewDir.GetSafeNormal();
        if (D.IsNearlyZero()) return;

        // Parallel transport of Right from old Dir to D via Rodrigues rotation.
        const FVector3f Axis = FVector3f::CrossProduct(Dir, D);
        const float SinA = Axis.Size();
        const float CosA = FMath::Clamp(FVector3f::DotProduct(Dir, D), -1.f, 1.f);
        if (SinA > 1e-6f)
        {
            const FVector3f K = Axis / SinA;
            const float Angle = FMath::Atan2(SinA, CosA);
            const float C = FMath::Cos(Angle);
            const float S = FMath::Sin(Angle);
            Right = Right * C + FVector3f::CrossProduct(K, Right) * S + K * FVector3f::DotProduct(K, Right) * (1.f - C);
        }
        Dir = D;
        Right = (Right - Dir * FVector3f::DotProduct(Right, Dir)).GetSafeNormal();
        if (Right.IsNearlyZero())
        {
            const FVector3f Ref = FMath::Abs(Dir.Z) < 0.9f ? FVector3f(0, 0, 1) : FVector3f(1, 0, 0);
            Right = FVector3f::CrossProduct(Ref, Dir).GetSafeNormal();
        }
        Up = FVector3f::CrossProduct(Dir, Right).GetSafeNormal();
    }
};

struct FProcTreeBuilder
{
    const FNvSptTree& Tree;
    FNvSptMesh& Mesh;
    FPrng Rng;
    FPrng FlareRng;
    float TreeScale = 100.f;
    int32 MaxActiveLevel = 0;
    TArray<int32> EligibleLeaves;

    static constexpr int32 MaxBranches = 4096;
    static constexpr int32 MaxVertices = 250000;
    static constexpr int32 MaxCards = 12000;

    FProcTreeBuilder(const FNvSptTree& InTree, FNvSptMesh& InMesh, int32 UseSeed)
        : Tree(InTree), Mesh(InMesh), Rng(UseSeed), FlareRng(InTree.FlareSeed)
    {
        MaxActiveLevel = Tree.Levels.Num() - 1;
        if (Tree.bFronds && Tree.FrondLevel > 0)
        {
            MaxActiveLevel = FMath::Min(MaxActiveLevel, Tree.FrondLevel - 1);
        }
        MaxActiveLevel = FMath::Max(0, MaxActiveLevel);

        for (int32 I = 0; I < Tree.Leaves.Num(); ++I)
        {
            if (!Tree.Leaves[I].bFlag) EligibleLeaves.Add(I);
        }
        if (EligibleLeaves.IsEmpty())
        {
            for (int32 I = 0; I < Tree.Leaves.Num(); ++I) EligibleLeaves.Add(I);
        }
    }

    void TryPlaceLeafCard(const FVector3f& Pos, float MinSpacingSq)
    {
        if (EligibleLeaves.IsEmpty() || Mesh.Cards.Num() >= MaxCards) return;
        ++Mesh.BudsTried;

        if (MinSpacingSq > 0.f)
        {
            const FVector P(Pos);
            const int32 CheckStart = FMath::Max(0, Mesh.Cards.Num() - 96);
            for (int32 I = Mesh.Cards.Num() - 1; I >= CheckStart; --I)
            {
                if (FVector::DistSquared(Mesh.Cards[I].Centre, P) < MinSpacingSq)
                {
                    ++Mesh.BudsRejected;
                    return;
                }
            }
        }

        FNvSptCard Card;
        Card.Centre = FVector(Pos);
        Card.Type = EligibleLeaves[Rng.Index(EligibleLeaves.Num())];
        Mesh.Cards.Add(Card);
        Mesh.Bounds += Card.Centre;
    }

    void EmitBranch(int32 LevelIdx, const FVector3f& Origin, FTreeFrame Frame, float Length, float BaseRadius)
    {
        if (LevelIdx > MaxActiveLevel || Mesh.BranchCount >= MaxBranches || Mesh.Pos.Num() >= MaxVertices) return;
        if (Length < 0.25f || BaseRadius < 0.02f) return;

        const FNvSptLevel& L = Tree.Levels[LevelIdx];
        const int32 Sides = FMath::Clamp(L.Sides > 0 ? L.Sides : 5, 3, 24);
        const int32 Segs = FMath::Clamp(L.Segments > 0 ? L.Segments : 4, 2, 32);
        const float Exp = FMath::Clamp(L.Exponent > 0.f ? L.Exponent : 1.f, 0.35f, 3.0f);

        ++Mesh.BranchCount;
        ++Mesh.TubeCount;

        TArray<FVector3f> SpinePos;
        TArray<FTreeFrame> SpineFrame;
        TArray<float> SpineRadius;
        TArray<float> SpineFrac;
        SpinePos.Reserve(Segs + 1);
        SpineFrame.Reserve(Segs + 1);
        SpineRadius.Reserve(Segs + 1);
        SpineFrac.Reserve(Segs + 1);

        const float FlarePhase = FlareRng.Range(0.f, 2.f * PI);
        const int32 FlareLobes = (LevelIdx == 0 && L.FlareCount > 0) ? FMath::Clamp(L.FlareCount, 2, 10) : 0;

        FVector3f CurPos = Origin;
        float ArcLen = 0.f;
        const float StepAngleScale = (PI / 180.f) / float(Segs);
        const float WidthScale = L.Width > 0.f ? L.Width : 1.f;
        const float HeightScale = L.Height > 0.f ? L.Height : 1.f;
        const float Circ = FMath::Max(1.f, 2.f * PI * BaseRadius);

        int32 PrevRingStart = -1;
        for (int32 Seg = 0; Seg <= Segs; ++Seg)
        {
            const float U = float(Seg) / float(Segs);
            const float ShapedU = FMath::Pow(U, Exp);
            if (Seg > 0)
            {
                const float PrevShapedU = FMath::Pow(float(Seg - 1) / float(Segs), Exp);
                const float StepLen = Length * (ShapedU - PrevShapedU);

                const float BendDeg = EvalSpline(L.Bend, U, Rng);
                const float Wobble = EvalSplineAmp(L.Noise, U) * 18.f;
                const float PitchRad = BendDeg * StepAngleScale + Rng.Range(-Wobble, Wobble) * StepAngleScale;
                const float YawRad = Rng.Range(-Wobble, Wobble) * StepAngleScale;

                FVector3f NextDir = Frame.Dir + Frame.Up * PitchRad + Frame.Right * YawRad;
                // Gentle upward phototropism bias on outer branches.
                if (LevelIdx > 0) NextDir.Z += 0.08f / float(Segs);
                Frame.Reorthogonalize(NextDir);

                CurPos += Frame.Dir * StepLen;
                ArcLen += StepLen;
            }

            const float Profile = FMath::Clamp(EvalSpline(L.Radius, U, Rng), 0.03f, 2.0f);
            float Rad = BaseRadius * Profile;
            if (Seg == Segs) Rad = FMath::Min(Rad, BaseRadius * 0.12f);

            SpinePos.Add(CurPos);
            SpineFrame.Add(Frame);
            SpineRadius.Add(Rad);
            SpineFrac.Add(U);

            if (Mesh.Pos.Num() + Sides + 2 > MaxVertices) break;

            const int32 RingStart = Mesh.Pos.Num();
            const float VCoord = (ArcLen / Circ) * HeightScale;
            for (int32 S = 0; S <= Sides; ++S)
            {
                const float SFrac = float(S) / float(Sides);
                const float Theta = 2.f * PI * SFrac;
                float LocalRad = Rad;
                if (FlareLobes > 0 && U < 0.25f)
                {
                    const float FlareEnv = 1.f - (U / 0.25f);
                    const float Lobe = 0.5f + 0.5f * FMath::Cos(float(FlareLobes) * Theta + FlarePhase);
                    LocalRad *= 1.f + 0.35f * FlareEnv * FlareEnv * Lobe;
                }

                const FVector3f Normal = (Frame.Right * FMath::Cos(Theta) + Frame.Up * FMath::Sin(Theta)).GetSafeNormal();
                const FVector3f P = CurPos + Normal * LocalRad;
                Mesh.Pos.Add(P);
                Mesh.Normal.Add(Normal);
                Mesh.UV.Add(FVector2f(SFrac * WidthScale + U * L.Twist, VCoord));
                Mesh.Bounds += FVector(P);
            }

            if (PrevRingStart >= 0)
            {
                for (int32 S = 0; S < Sides; ++S)
                {
                    const uint32 A = uint32(PrevRingStart + S);
                    const uint32 B = uint32(PrevRingStart + S + 1);
                    const uint32 C = uint32(RingStart + S + 1);
                    const uint32 D = uint32(RingStart + S);
                    Mesh.Index.Add(A);
                    Mesh.Index.Add(B);
                    Mesh.Index.Add(C);
                    Mesh.Index.Add(A);
                    Mesh.Index.Add(C);
                    Mesh.Index.Add(D);
                }
            }
            PrevRingStart = RingStart;
        }

        // Cap the tip cleanly with an apex vertex pointing along the final tangent.
        if (PrevRingStart >= 0 && Mesh.Pos.Num() + 1 <= MaxVertices && !SpinePos.IsEmpty())
        {
            const int32 TipIdx = Mesh.Pos.Num();
            const FVector3f TipPos = SpinePos.Last() + SpineFrame.Last().Dir * FMath::Max(0.2f, SpineRadius.Last() * 1.5f);
            Mesh.Pos.Add(TipPos);
            Mesh.Normal.Add(SpineFrame.Last().Dir);
            Mesh.UV.Add(FVector2f(0.5f * WidthScale, (ArcLen / Circ) * HeightScale));
            Mesh.Bounds += FVector(TipPos);

            for (int32 S = 0; S < Sides; ++S)
            {
                Mesh.Index.Add(uint32(PrevRingStart + S));
                Mesh.Index.Add(uint32(PrevRingStart + S + 1));
                Mesh.Index.Add(uint32(TipIdx));
            }
        }

        // Place leaf cards on the terminal active branch level.
        if (LevelIdx == MaxActiveLevel && Tree.bLeafEnabled && !EligibleLeaves.IsEmpty() && SpinePos.Num() >= 2)
        {
            const float LeafStart = FMath::Clamp(Tree.LeafUpper > 0.f ? Tree.LeafUpper : 0.45f, 0.2f, 0.9f);
            const int32 LeafClusters = FMath::Clamp(Tree.LeafCount > 0 ? Tree.LeafCount : 4, 1, 16);
            const float Spacing = FMath::Max(0.f, Tree.LeafSpacing * TreeScale * 0.05f);
            const float MinSpacingSq = Spacing * Spacing;

            for (int32 K = 0; K < LeafClusters; ++K)
            {
                const float U = FMath::Lerp(LeafStart, 1.0f, float(K + 1) / float(LeafClusters));
                const int32 Idx = FMath::Clamp(int32(U * float(SpinePos.Num() - 1)), 0, SpinePos.Num() - 1);
                const float Angle = float(K) * 2.39996323f + Rng.Range(-0.35f, 0.35f);
                const float OffsetDist = SpineRadius[Idx] + TreeScale * 0.04f;
                const FVector3f Offset = (SpineFrame[Idx].Right * FMath::Cos(Angle) + SpineFrame[Idx].Up * FMath::Sin(Angle)) * OffsetDist;
                TryPlaceLeafCard(SpinePos[Idx] + Offset, MinSpacingSq);
            }
            TryPlaceLeafCard(SpinePos.Last() + SpineFrame.Last().Dir * (TreeScale * 0.03f), MinSpacingSq);
        }

        // Spawn child branches distributed across [Lower, Upper].
        const int32 NextLevel = LevelIdx + 1;
        if (NextLevel <= MaxActiveLevel && SpinePos.Num() >= 2 && L.Children > 0.f && Mesh.BranchCount < MaxBranches)
        {
            const float Lo = FMath::Clamp(L.Lower, 0.05f, 0.92f);
            const float Hi = FMath::Clamp(FMath::Max(L.Upper, Lo + 0.05f), Lo + 0.05f, 0.98f);
            const int32 RawCount = (L.Children < 1.f)
                ? FMath::RoundToInt(L.Children * 10.f)
                : FMath::RoundToInt(L.Children);
            const int32 ChildCount = FMath::Clamp(RawCount, 1, 24);
            const FNvSptLevel& ChildLvl = Tree.Levels[NextLevel];

            const float GoldenAngle = 2.39996323f;
            float Azimuth = Rng.Range(0.f, 2.f * PI);

            for (int32 C = 0; C < ChildCount; ++C)
            {
                if (Mesh.BranchCount >= MaxBranches || Mesh.Pos.Num() >= MaxVertices) break;

                const float T = (ChildCount == 1) ? 0.5f * (Lo + Hi) : FMath::Lerp(Lo, Hi, float(C) / float(ChildCount - 1));
                const int32 SIdx = FMath::Clamp(int32(T * float(SpinePos.Num() - 1)), 0, SpinePos.Num() - 2);
                const float SegFrac = FMath::Clamp(T * float(SpinePos.Num() - 1) - float(SIdx), 0.f, 1.f);
                const FVector3f AttachPos = FMath::Lerp(SpinePos[SIdx], SpinePos[SIdx + 1], SegFrac);
                const float AttachRad = FMath::Lerp(SpineRadius[SIdx], SpineRadius[SIdx + 1], SegFrac);
                const FTreeFrame& PF = SpineFrame[SIdx];

                Azimuth += GoldenAngle + Rng.Range(-0.25f, 0.25f);
                const FVector3f Radial = (PF.Right * FMath::Cos(Azimuth) + PF.Up * FMath::Sin(Azimuth)).GetSafeNormal();

                const float OrientDeg = FMath::Clamp(EvalSpline(ChildLvl.Orientation, T, Rng), 15.f, 85.f);
                const float OrientRad = OrientDeg * (PI / 180.f);
                const FVector3f ChildDir = (PF.Dir * FMath::Cos(OrientRad) + Radial * FMath::Sin(OrientRad)).GetSafeNormal();

                FTreeFrame ChildFrame;
                ChildFrame.Dir = ChildDir;
                ChildFrame.Right = FVector3f::CrossProduct(PF.Dir, Radial).GetSafeNormal();
                if (ChildFrame.Right.IsNearlyZero()) ChildFrame.Right = PF.Right;
                ChildFrame.Up = FVector3f::CrossProduct(ChildFrame.Dir, ChildFrame.Right).GetSafeNormal();

                const float LenFactor = FMath::Clamp(EvalSpline(ChildLvl.Length, T, Rng), 0.18f, 0.85f);
                const float RadFactor = FMath::Clamp(EvalSpline(ChildLvl.Thickness, T, Rng), 0.18f, 0.85f);
                const float ChildLen = Length * LenFactor;
                const float ChildRad = FMath::Min(AttachRad * 0.9f, FMath::Max(0.1f, BaseRadius * RadFactor));

                EmitBranch(NextLevel, AttachPos + Radial * (AttachRad * 0.5f), ChildFrame, ChildLen, ChildRad);
            }
        }
    }
};
} // namespace

// ---------------------------------------------------------------- public API
bool NvSptParse(const TArray<uint8>& Bytes, FNvSptTree& T, FString& Error)
{
    FSptReader R{Bytes.GetData(), Bytes.Num()};
    auto Fail = [&](const TCHAR* Why, int32 Tok)
    {
        Error = FString::Printf(TEXT("%s (token %d at byte %d)"), Why, Tok, R.Pos);
        T.Error = Error;
        return false;
    };

    if (R.Token() != SptTok::FileBegin) return Fail(TEXT("missing file header tag"), 0);
    if (R.Str() != TEXT("__IdvSpt_02_")) return Fail(TEXT("not a valid .spt file"), 0);

    int32 Tok = R.Token();
    do
    {
        if (R.bErr) return Fail(TEXT("premature end of file"), Tok);
        switch (Tok)
        {
        case SptTok::TreeInfoBegin:
            for (Tok = R.Token(); Tok != SptTok::TreeInfoEnd && !R.bErr; Tok = R.Token())
            {
                switch (Tok)
                {
                case SptTok::TreeBarkTexture: T.BarkTexture = NvSptBarkTexture(R.Str()); break;
                case SptTok::TreeSeed: T.Seed = R.I32(); break;
                case SptTok::TreeLodNear: T.LodNear = R.F32(); break;
                case SptTok::TreeLodFar: T.LodFar = R.F32(); break;
                case SptTok::TreeInt2004: R.I32(); break;
                case SptTok::TreeBool2002: R.Bool(); break;
                case SptTok::TreeSize: T.Size = R.F32(); break;
                case SptTok::TreeSizeVariance: T.SizeVariance = R.F32(); break;
                case SptTok::BranchTableBegin:
                {
                    const int32 N = R.I32();
                    if (N < 0 || N > 16) return Fail(TEXT("bad branch count"), Tok);
                    for (int32 I = 0; I < N; ++I)
                    {
                        if (R.Token() != SptTok::BranchLevelBegin) return Fail(TEXT("unexpected tag in branch level"), SptTok::BranchLevelBegin);
                        FNvSptLevel& L = T.Levels.AddDefaulted_GetRef();
                        for (Tok = R.Token(); Tok != SptTok::BranchLevelEnd && !R.bErr; Tok = R.Token())
                        {
                            auto Sp = [&](FNvSptSpline& S) { return ParseBezierSpline(R.Str(), S); };
                            bool bGood = true;
                            switch (Tok)
                            {
                            case SptTok::LvlOrientation: bGood = Sp(L.Orientation); break;
                            case SptTok::LvlBend: bGood = Sp(L.Bend); break;
                            case SptTok::LvlMaterial: bGood = Sp(L.Material); break;
                            case SptTok::LvlVariation: bGood = Sp(L.Variation); break;
                            case SptTok::LvlNoise: bGood = Sp(L.Noise); break;
                            case SptTok::LvlLength: bGood = Sp(L.Length); break;
                            case SptTok::LvlThickness: bGood = Sp(L.Thickness); break;
                            case SptTok::LvlRadius: bGood = Sp(L.Radius); break;
                            case SptTok::LvlBase: bGood = Sp(L.Base); break;
                            case SptTok::LvlSides: L.Sides = R.I32(); break;
                            case SptTok::LvlSegments: L.Segments = R.I32(); break;
                            case SptTok::LvlLower: L.Lower = R.F32(); break;
                            case SptTok::LvlUpper: L.Upper = R.F32(); break;
                            case SptTok::LvlChildren: L.Children = R.F32(); break;
                            case SptTok::LvlWidth: L.Width = R.F32(); break;
                            case SptTok::LvlHeight: L.Height = R.F32(); break;
                            case SptTok::LvlFixedWidth: L.bFixedWidth = R.Bool(); break;
                            case SptTok::LvlFixedHeight: L.bFixedHeight = R.Bool(); break;
                            default: return Fail(TEXT("unexpected tag in branch level"), Tok);
                            }
                            if (!bGood) return Fail(TEXT("unreadable spline"), Tok);
                        }
                    }
                    if (R.Token() != SptTok::BranchTableEnd) return Fail(TEXT("missing end tag for branch table"), SptTok::BranchTableEnd);
                    break;
                }
                default: return Fail(TEXT("unexpected tag in tree header"), Tok);
                }
            }
            break;

        case SptTok::LeafInfoBegin:
            for (Tok = R.Token(); Tok != SptTok::LeafInfoEnd && !R.bErr; Tok = R.Token())
            {
                switch (Tok)
                {
                case SptTok::LeafThreshold: T.LeafThreshold = R.F32(); break;
                case SptTok::LeafCount: T.LeafCount = R.I32(); break;
                case SptTok::LeafUpper: T.LeafUpper = R.F32(); break;
                case SptTok::LeafBool3003: R.Bool(); break;
                case SptTok::LeafFloat3004: R.F32(); break;
                case SptTok::LeafEnabled: T.bLeafEnabled = R.Bool(); break;
                case SptTok::LeafFactor: T.LeafFactor = R.F32(); break;
                case SptTok::LeafFloat3005: R.F32(); break;
                case SptTok::LeafBool3006: R.Bool(); break;
                case SptTok::LeafSpacing: T.LeafSpacing = R.F32(); break;
                case SptTok::LeafMode: T.LeafMode = R.I32(); break;
                case SptTok::LeafArray:
                {
                    R.Token();
                    const int32 N = R.I32();
                    if (N < 0 || N > 64) return Fail(TEXT("bad leaf count"), Tok);
                    for (int32 I = 0; I < N; ++I)
                    {
                        FNvSptLeaf& Lf = T.Leaves.AddDefaulted_GetRef();
                        R.Token();
                        for (Tok = R.Token(); Tok != SptTok::LeafItemEnd && !R.bErr; Tok = R.Token())
                        {
                            switch (Tok)
                            {
                            case SptTok::LeafFlag: Lf.bFlag = R.Bool(); break;
                            case SptTok::LeafColor: Lf.Color = R.Vec3(); break;
                            case SptTok::LeafJitter: Lf.Jitter = R.F32(); break;
                            case SptTok::LeafTexture: Lf.Texture = FileNameOnly(R.Str()); break;
                            case SptTok::LeafOrigin: Lf.Origin = R.Vec3(); break;
                            case SptTok::LeafSizeA: Lf.SizeA = R.Vec3(); break;
                            case SptTok::LeafSizeB: Lf.SizeB = R.Vec3(); break;
                            case SptTok::LeafFloat4007: R.F32(); break;
                            default: return Fail(TEXT("unexpected tag in leaf entry"), Tok);
                            }
                        }
                    }
                    R.Token();
                    break;
                }
                default: return Fail(TEXT("unexpected tag in leaf section"), Tok);
                }
            }
            break;

        case SptTok::WindBegin:
            for (Tok = R.Token(); Tok != SptTok::WindEnd && !R.bErr; Tok = R.Token())
            {
                if (Tok >= SptTok::WindVecMin && Tok <= SptTok::WindVecMax) R.Vec3();
                else if (Tok == SptTok::WindFloat) R.F32();
                else if (Tok == SptTok::WindBool) R.Bool();
                else return Fail(TEXT("unexpected tag in wind section"), Tok);
            }
            break;

        default:
            return Fail(TEXT("unexpected top-level section tag"), Tok);
        }
        Tok = R.Token();
    } while (Tok != SptTok::FileEnd && !R.bErr);

    int32 NextTok = R.End() ? 0 : R.Token();
    if (NextTok == SptTok::ClusterBegin)
    {
        (void)R.I32();
        for (int32 Tk = R.Token(); Tk != SptTok::ClusterEnd && !R.bErr; Tk = R.Token())
        {
            if (Tk != SptTok::ClusterLodBegin) return Fail(TEXT("unexpected tag in leaf cluster section"), Tk);
            for (Tk = R.Token(); Tk != SptTok::ClusterLodEnd && !R.bErr; Tk = R.Token())
            {
                if (Tk != SptTok::ClusterLeafBegin) return Fail(TEXT("unexpected tag in leaf cluster group"), Tk);
                for (Tk = R.Token(); Tk != SptTok::ClusterLeafEnd && !R.bErr; Tk = R.Token())
                {
                    if (Tk == SptTok::ClusterIntA || Tk == SptTok::ClusterIntB) R.I32();
                    else if (Tk == SptTok::ClusterBoolA || Tk == SptTok::ClusterBoolB || Tk == SptTok::ClusterBoolC || Tk == SptTok::ClusterBoolD) R.Bool();
                    else if (Tk == SptTok::ClusterVecA || Tk == SptTok::ClusterVecB) R.Vec3();
                    else if (Tk == SptTok::ClusterFloat) R.F32();
                    else return Fail(TEXT("unexpected tag in leaf cluster item"), Tk);
                }
            }
        }
        NextTok = R.End() ? 0 : R.Token();
    }

    while (NextTok != 0 && !R.bErr)
    {
        const int32 Nb = T.Levels.Num();
        switch (NextTok)
        {
        case SptTok::LightingBegin:
            for (int32 Tk = R.Token(); Tk != SptTok::LightingEnd && !R.bErr; Tk = R.Token())
            {
                if (Tk == 8002 || Tk == 8004 || Tk == 8007 || Tk == 8008) R.I32();
                else if (Tk == 8003 || Tk == 8005 || Tk == 8009) { for (int32 K = 0; K < 13; ++K) R.F32(); }
                else if (Tk == 8006) R.F32();
                else return Fail(TEXT("unexpected tag in lighting section"), Tk);
            }
            break;

        case SptTok::LodBegin:
            for (int32 Tk = R.Token(); Tk != SptTok::LodEnd && !R.bErr; Tk = R.Token())
            {
                if (Tk == 9002) R.I32();
                else if (Tk == 9003 || Tk == 9004 || Tk == 9009) R.F32();
                else if (Tk == SptTok::LodSubBegin)
                {
                    for (Tk = R.Token(); Tk != SptTok::LodSubEnd && !R.bErr; Tk = R.Token())
                    {
                        if (Tk == 9007 || Tk == 9011) R.I32();
                        else if (Tk == 9008 || Tk == 9010 || Tk == 9012 || Tk == 9013 || Tk == 9014) R.F32();
                        else return Fail(TEXT("unexpected tag in lod sub-entry"), Tk);
                    }
                }
                else return Fail(TEXT("unexpected tag in lod section"), Tk);
            }
            break;

        case SptTok::WindMatrixBegin:
            for (int32 Tk = R.Token(); Tk != SptTok::WindMatrixEnd && !R.bErr; Tk = R.Token())
            {
                if (Tk == SptTok::WindMatrixCount) R.I32();
                else return Fail(TEXT("unexpected tag in wind matrix section"), Tk);
            }
            break;

        case SptTok::TexCoordsBegin:
            for (int32 Tk = R.Token(); Tk != SptTok::TexCoordsEnd && !R.bErr; Tk = R.Token())
            {
                if (Tk == SptTok::TexLeafUV || Tk == SptTok::TexFrondUV || Tk == SptTok::TexOtherUV)
                {
                    const int32 N = R.I32();
                    if (N < 0 || N > 256) return Fail(TEXT("bad texture coord count"), Tk);
                    TArray<float> F;
                    F.Reserve(N * 8);
                    for (int32 K = 0; K < N * 8; ++K) F.Add(R.F32());
                    if (Tk == SptTok::TexLeafUV)
                    {
                        for (int32 K = 0; K < N; ++K) T.LeafUV.Add(TArray<float>(F.GetData() + K * 8, 8));
                    }
                    else if (Tk == SptTok::TexFrondUV)
                    {
                        T.FrondUV = MoveTemp(F);
                        T.FrondUVCount = N;
                    }
                }
                else if (Tk == SptTok::TexComposite) T.CompositeTexture = FileNameOnly(R.Str());
                else if (Tk == 10006 || Tk == 10007) R.Bool();
                else return Fail(TEXT("unexpected tag in texture coordinate section"), Tk);
            }
            break;

        case SptTok::CollisionBegin:
            for (int32 Tk = R.Token(); Tk != SptTok::CollisionEnd && !R.bErr; Tk = R.Token())
            {
                if (Tk < SptTok::CollisionSphere || Tk > SptTok::CollisionBox) return Fail(TEXT("unexpected tag in collision section"), Tk);
                FNvSptCollision C;
                C.Type = Tk - SptTok::CollisionSphere;
                C.Pos = R.Vec3();
                C.A = R.F32();
                if (C.Type >= 1) C.B = R.F32();
                if (C.Type >= 2) C.C = R.F32();
                T.Collision.Add(C);
            }
            break;

        case SptTok::FrondBegin:
            for (int32 Tk = R.Token(); Tk != SptTok::FrondEnd && !R.bErr; Tk = R.Token())
            {
                if (Tk == 13002 || Tk == 13004 || Tk == 13006 || Tk == 13009 || Tk == 14007 || Tk == 14008) R.I32();
                else if (Tk == SptTok::FrondLevel) T.FrondLevel = R.I32();
                else if (Tk == SptTok::FrondStr) R.Str();
                else if (Tk == SptTok::FrondEnabled) T.bFronds = R.Bool();
                else if (Tk >= 13010 && Tk <= 13013) R.F32();
                else if (Tk == SptTok::FrondTexArray)
                {
                    const int32 N = R.I32();
                    if (N < 0 || N > 64) return Fail(TEXT("bad frond texture count"), Tk);
                    for (int32 K = 0; K < N; ++K)
                    {
                        R.Token();
                        for (Tk = R.Token(); Tk != SptTok::FrondTexItemEnd && !R.bErr; Tk = R.Token())
                        {
                            if (Tk == SptTok::FrondTexName) R.Str();
                            else if (Tk >= 14003 && Tk <= 14006) R.F32();
                            else return Fail(TEXT("unexpected tag in frond texture entry"), Tk);
                        }
                    }
                }
                else return Fail(TEXT("unexpected tag in frond section"), Tk);
            }
            break;

        case SptTok::TexCtrlBegin:
            for (int32 K = 0; K < Nb && !R.bErr; ++K)
            {
                if (R.Token() != SptTok::TexCtrlAnimate) return Fail(TEXT("unexpected tag in texture control section"), SptTok::TexCtrlAnimate);
                T.Levels[K].bAnimate = R.Bool();
                if (R.Token() != SptTok::TexCtrlTwist) return Fail(TEXT("unexpected tag in texture control section"), SptTok::TexCtrlTwist);
                T.Levels[K].Twist = R.F32();
            }
            if (R.Token() != SptTok::TexCtrlEnd) return Fail(TEXT("unexpected tag in texture control section"), SptTok::TexCtrlEnd);
            break;

        case SptTok::FlareBegin:
            for (int32 K = 0; K < Nb && !R.bErr; ++K)
            {
                if (R.Token() != SptTok::FlareExp) return Fail(TEXT("unexpected tag in flare section"), SptTok::FlareExp);
                T.Levels[K].Exponent = R.F32();
                if (R.Token() != SptTok::FlareCount) return Fail(TEXT("unexpected tag in flare section"), SptTok::FlareCount);
                T.Levels[K].FlareCount = R.I32();
                for (int32 Q = 0; Q < 9; ++Q)
                {
                    if (R.Token() != SptTok::FlareParamBase + Q) return Fail(TEXT("unexpected tag in flare section"), SptTok::FlareParamBase + Q);
                    T.Levels[K].Flare[Q] = R.F32();
                }
            }
            if (R.Token() != SptTok::FlareEnd) return Fail(TEXT("unexpected tag in flare section"), SptTok::FlareEnd);
            break;

        case SptTok::FlareSeed: T.FlareSeed = R.I32(); break;
        case SptTok::FlareExtra: R.F32(); break;

        case SptTok::ShadowBegin:
            for (int32 Tk = R.Token(); Tk != SptTok::ShadowEnd && !R.bErr; Tk = R.Token())
            {
                if (Tk >= 18002 && Tk <= 18004) R.Vec3();
                else if (Tk == SptTok::ShadowStr) R.Str();
                else return Fail(TEXT("unexpected tag in shadow section"), Tk);
            }
            break;

        case SptTok::UserDataBegin:
            for (int32 Tk = R.Token(); Tk != SptTok::UserDataEnd && !R.bErr; Tk = R.Token())
            {
                if (Tk == SptTok::UserDataStr) R.Str();
                else return Fail(TEXT("unexpected tag in user data section"), Tk);
            }
            break;

        case SptTok::SuppTexBegin:
            for (int32 Tk = R.Token(); Tk != SptTok::SuppTexEnd && !R.bErr; Tk = R.Token())
            {
                if (Tk == SptTok::SuppTexStr) R.Str();
                else if (Tk == 20003 || Tk == 20004) R.Bool();
                else if (Tk == SptTok::SuppTexFloats) { for (int32 K = 0; K < 8; ++K) R.F32(); }
                else return Fail(TEXT("unexpected tag in supplemental texture section"), Tk);
            }
            break;

        case SptTok::ExtraFloatA:
        case SptTok::ExtraFloatB:
            R.F32();
            break;

        case SptTok::ExtraBool:
            R.Bool();
            break;

        default:
            return Fail(TEXT("unknown section"), NextTok);
        }

        if (R.bErr) return Fail(TEXT("premature end of file"), NextTok);
        NextTok = R.End() ? 0 : R.Token();
    }

    T.Tokens = R.Tokens;
    if (R.bErr) return Fail(TEXT("premature end of file"), 0);
    if (T.Levels.IsEmpty()) return Fail(TEXT("no branch levels"), 0);
    for (const FNvSptLevel& L : T.Levels)
    {
        if (!L.Length.bOk || !L.Thickness.bOk || !L.Radius.bOk || !L.Base.bOk || !L.Bend.bOk || !L.Noise.bOk || !L.Orientation.bOk)
        {
            return Fail(TEXT("a branch level lacks a spline"), 0);
        }
    }

    T.bOk = true;
    return true;
}

FString NvSptBarkTexture(const FString& SptTextureName)
{
    FString Base = FileNameOnly(SptTextureName);
    if (Base.Len() > 3) Base = Base.Left(Base.Len() - 3) + TEXT("dds");
    return TEXT("textures\\trees\\branches\\") + Base.ToLower();
}

FString NvSptLeafTexture(const FString& TreeIcon)
{
    return TreeIcon.IsEmpty() ? FString() : TEXT("textures\\trees\\leaves\\") + TreeIcon.ToLower();
}

void NvSptGenerate(const FNvSptTree& T, int32 Seed, float SizeConversion, FNvSptMesh& Out)
{
    Out = FNvSptMesh();
    if (!T.bOk || T.Levels.IsEmpty()) return;

    const int32 UseSeed = (Seed == 0 || Seed == 1) ? T.Seed : Seed;
    FProcTreeBuilder Builder(T, Out, UseSeed);

    const float BaseSize = FMath::Max(1.f, T.Size * SizeConversion);
    const float Var = FMath::Abs(T.SizeVariance * SizeConversion);
    Builder.TreeScale = FMath::Max(1.f, BaseSize + Builder.Rng.Range(-Var, Var));
    Out.Scale = Builder.TreeScale;

    const FNvSptLevel& Trunk = T.Levels[0];
    const float TrunkLen = FMath::Max(Builder.TreeScale * FMath::Clamp(EvalSpline(Trunk.Length, 0.5f, Builder.Rng), 0.25f, 2.5f), 5.f);
    const float TrunkRad = FMath::Max(Builder.TreeScale * FMath::Clamp(EvalSpline(Trunk.Thickness, 0.5f, Builder.Rng), 0.015f, 0.25f), 0.5f);

    FTreeFrame TrunkFrame;
    const float LeanAngle = Builder.Rng.Range(0.f, 2.f * PI);
    const float LeanMag = FMath::Clamp(FMath::Abs(EvalSpline(Trunk.Orientation, 0.f, Builder.Rng)) * 0.002f, 0.f, 0.12f);
    TrunkFrame.Reorthogonalize(FVector3f(FMath::Cos(LeanAngle) * LeanMag, FMath::Sin(LeanAngle) * LeanMag, 1.f));

    Builder.EmitBranch(0, FVector3f::ZeroVector, TrunkFrame, TrunkLen, TrunkRad);
    if (T.bFronds) Out.Skipped = TEXT("fronds");
}
