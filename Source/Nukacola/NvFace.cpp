#include "NvFace.h"
#include "NewVegasBinary.h"
#include "NewVegasReader.h"
#include "NvForms.h"
#include "NvActors.h"
#include "NifFile.h"

const TCHAR* NvFaceChannel(int32 I)
{
    // src: original executable string pointer tables 0x0119b4a0 (16 phonemes), 0x0119b458 (17 modifiers), accessors 0x005dd850/0x005dd840.
    static const TCHAR* Names[]={TEXT("Aah"),TEXT("BigAah"),TEXT("BMP"),TEXT("ChJSh"),TEXT("DST"),TEXT("Eee"),TEXT("Eh"),TEXT("FV"),TEXT("I"),TEXT("K"),TEXT("N"),TEXT("Oh"),TEXT("OohQ"),TEXT("R"),TEXT("Th"),TEXT("W"),TEXT("BlinkLeft"),TEXT("BlinkRight"),TEXT("BrowDownLeft"),TEXT("BrowDownRight"),TEXT("BrowInLeft"),TEXT("BrowInRight"),TEXT("BrowUpLeft"),TEXT("BrowUpRight"),TEXT("LookDown"),TEXT("LookLeft"),TEXT("LookRight"),TEXT("LookUp"),TEXT("SquintLeft"),TEXT("SquintRight"),TEXT("HeadPitch"),TEXT("HeadRoll"),TEXT("HeadYaw")};
    return I>=0 && I<UE_ARRAY_COUNT(Names)?Names[I]:TEXT("");
}
bool FNvLip::Parse(const TArray<uint8>& B,FString& Error,int32* OutStart)
{
    Frames.Reset(); auto Fail=[&](const TCHAR* S){Error=S;return false;};
    // src: ReadAnimationFromStream 0x004d5350; ReadBufFromMemory 0x004d5570. Older headerless files remain unsupported.
    if(B.Num()<12 || NvRead::U32(B.GetData())!=1) return Fail(TEXT("unsupported LIP header"));
    const uint32 Size=NvRead::U32(B.GetData()+4), Flags=NvRead::U32(B.GetData()+8);
    if(Size<8 || Size>132000008 || (Flags&~1u)) return Fail(TEXT("invalid LIP payload size/flags"));
    TArray<uint8> P; P.Reserve(Size);
    if(Flags&1)
    {
        // src: 0x004d5350 scans nonzero literals and zero + ushort run lengths. Bounds checks are port-side.
        for(int32 I=12;I<B.Num();)
        {
            if(P.Num()>=int64(Size)) return Fail(TEXT("LIP expansion overflow"));
            const uint8 V=B[I++]; if(V) P.Add(V);
            else { if(I+2>B.Num()) return Fail(TEXT("truncated LIP run")); const uint16 N=NvRead::U16(B.GetData()+I); I+=2; if(!N || P.Num()+int64(N)>Size) return Fail(TEXT("invalid LIP run")); P.AddZeroed(N); }
        }
    }
    else { if(B.Num()-12!=Size) return Fail(TEXT("truncated LIP payload")); P.Append(B.GetData()+12,Size); }
    // The original header is an allocation bound, not an exact decoded byte count: the shipped first Doc line declares 16788 but stores 16772 bytes.
    // src: 0x004d5350 allocates the header size; 0x004d5570 consumes only count/type and the actual frame arrays. Do not manufacture padding frames.
    if(P.Num()<8) return Fail(TEXT("truncated LIP frame header"));
    const uint32 Count=NvRead::U32(P.GetData()); if(OutStart) *OutStart=int32(NvRead::U32(P.GetData()+4));
    if(Count>1000000 || 8ull+uint64(Count)*33*4>uint64(P.Num())) return Fail(TEXT("invalid LIP frame count")); // src: 0x004d5570 count guard, frame layout.
    for(uint32 F=0;F<Count;++F)
    {
        TArray<float>& Frame=Frames.AddDefaulted_GetRef(); Frame.SetNum(33);
        for(int32 C=0;C<33;++C) { Frame[C]=NvRead::F32(P.GetData()+8+(F*33+C)*4); if(!FMath::IsFinite(Frame[C])) { Frames.Reset(); return Fail(TEXT("nonfinite LIP channel")); } }
    }
    return !Frames.IsEmpty();
}
void FNvLip::Sample(float Seconds,TArray<float>& V) const
{
    V.Init(0.f,33); if(Frames.IsEmpty() || Seconds<0) return;
    // src: LipSyncAnimation::ApplyToAnimationData 0x004d5930 inserts successive frames at 0.033333335; AdvanceKeyframe 0x0064ca60 / BlendWith 0x0064f0b0.
    const float At=Seconds/0.033333335f; const int32 Right=FMath::FloorToInt(At); const float A=At-Right;
    if(Right>=Frames.Num()) return;
    for(int32 C=0;C<33;++C) V[C]=FMath::Lerp(Right>0?Frames[Right-1][C]:0.f,Frames[Right][C],A);
}
bool FNvTri::Parse(const TArray<uint8>& B,FString& Error)
{
    Morphs.Reset(); Vertices=0; auto Fail=[&](const TCHAR* S){Morphs.Reset();Error=S;return false;};
    // src: fffReadTriFile 0x00ab5ec0 (fnv_decomp: the FaceGen SDK's own TRI reader inside the game's exe; not from the FaceGen manual), TriHeader 56 bytes, named differential morphs (short XYZ * scale).
    if(B.Num()<64 || FMemory::Memcmp(B.GetData(),"FRTRI003",8)) return Fail(TEXT("unsupported TRI signature"));
    uint32 H[14]; FMemory::Memcpy(H,B.GetData()+8,56);
    const uint32 N=H[0],T=H[1],Q=H[2],UV=H[5],Flags=H[6],M=H[7],Extra=H[9];
    if(!N || N>1000000 || H[3] || H[4]) return Fail(TEXT("unsupported TRI material/shape records or vertex count"));
    int64 P=64+(uint64(N)+Extra)*12+uint64(T)*12+uint64(Q)*16;
    if(Flags&1) P+=uint64(UV?UV:N)*8+(UV?uint64(T)*12+uint64(Q)*16:0);
    for(uint32 I=0;I<M;++I)
    {
        if(P+4>B.Num()) return Fail(TEXT("truncated TRI morph")); const uint32 Len=NvRead::U32(B.GetData()+P); P+=4;
        if(!Len || P+Len+4+uint64(N)*6>B.Num()) return Fail(TEXT("invalid TRI morph size"));
        const FName Name(*NvRead::Cp1252(B.GetData()+P,Len)); P+=Len; const float Scale=NvRead::F32(B.GetData()+P); P+=4;
        if(!FMath::IsFinite(Scale)) return Fail(TEXT("nonfinite TRI scale"));
        TArray<FVector3f>& D=Morphs.Add(Name); D.Reserve(N);
        for(uint32 V=0;V<N;++V) { D.Add(FVector3f(int16(NvRead::U16(B.GetData()+P))*Scale,int16(NvRead::U16(B.GetData()+P+2))*Scale,int16(NvRead::U16(B.GetData()+P+4))*Scale)); P+=6; }
    }
    Vertices=N; return true;
}
static FNvUnproven U_FaceScope(TEXT("Actors"),TEXT("speech FaceGen parity outside differential morphs"),TEXT("Implemented original version 1 LIP frames and FRTRI003 differential morphs; legacy LIP header, statistical morph partitions, procedural blinking, head-rotation modifier scaling, initial transition blending and dialogue interruption/end-delay blending remain partial/off. Eee/Ee names are not guessed or aliased."));

// ---------------------------------------------------------------- FaceGen head shape (.egm) and texture (.egt) files
// File layout. src: doc https://facegen.com/dl/sdk/doc/manual/fileformats.html (FaceGen SDK "EGM" / "EGT"; not confirmed in the game code: the game reads them through the FaceGen SDK,
// staging blk_00aa0000 0x00aafbe0 "FREGM002"). The size equations below hold for every .egm / .egt in the game files (the Faces check counts them).
//  EGM: 64-byte header: "FREGM002", vertices, symmetric modes, asymmetric modes, basis version, 40 unused; then per mode (symmetric first): float scale, vertices x 3 shorts.
//  EGT: 64-byte header: "FREGT003", rows, columns, symmetric modes, asymmetric modes, basis version, 36 unused; then per mode: float scale, rows x columns signed bytes for red, then green, then blue.
bool FNvEgm::Parse(const TArray<uint8>& B, FString& Error)
{
    Vertices = Sym = Asym = 0; Scale.Reset(); Delta.Reset();
    if (B.Num() < 64 || FMemory::Memcmp(B.GetData(), "FREGM002", 8)) { Error = TEXT("unsupported EGM signature"); return false; }
    const uint32 V = NvRead::U32(B.GetData() + 8), S = NvRead::U32(B.GetData() + 12), A = NvRead::U32(B.GetData() + 16);
    if (!V || V > 1000000 || S + A == 0 || S + A > 1000) { Error = TEXT("invalid EGM counts"); return false; }
    const uint64 Need = 64ull + uint64(S + A) * (4ull + uint64(V) * 6ull);
    if (Need != uint64(B.Num())) { Error = FString::Printf(TEXT("EGM size %d is not 64 + modes x (4 + vertices x 6) = %llu"), B.Num(), Need); return false; }
    Vertices = int32(V); Sym = int32(S); Asym = int32(A); Scale.Reserve(S + A); Delta.SetNumUninitialized(int32((S + A) * V * 3));
    int64 P = 64;
    for (uint32 M = 0; M < S + A; ++M)
    {
        const float Sc = NvRead::F32(B.GetData() + P); P += 4;
        if (!FMath::IsFinite(Sc)) { Error = TEXT("nonfinite EGM scale"); Vertices = 0; return false; }
        Scale.Add(Sc); FMemory::Memcpy(Delta.GetData() + int64(M) * V * 3, B.GetData() + P, int64(V) * 6); P += int64(V) * 6;
    }
    return true;
}
int32 FNvEgm::Apply(const TArray<float>& SymCoord, const TArray<float>& AsymCoord, TArray<FVector3f>& Points) const
{
    const int32 N = FMath::Min(Points.Num(), Vertices); int32 Used = 0;
    for (int32 Mode = 0; Mode < 2; ++Mode)                       // src: 0x0065a970: mode 0 = symmetric (FGGS), mode 1 = asymmetric (FGGA)
    {
        const TArray<float>& C = Mode ? AsymCoord : SymCoord; const int32 Count = Mode ? Asym : Sym, First = Mode ? Sym : 0;
        for (int32 I = 0; I < Count && I < C.Num(); ++I)
        {
            const float W = C[I] * Scale[First + I];               // weight = coordinate x the mode's scale
            if (W == 0.f) continue;                                // abIncludeZero false
            ++Used; const int16* D = Delta.GetData() + int64(First + I) * Vertices * 3;
            for (int32 V = 0; V < N; ++V) { Points[V].X += D[V * 3] * W; Points[V].Y += D[V * 3 + 1] * W; Points[V].Z += D[V * 3 + 2] * W; }
        }
    }
    return Used;
}
bool FNvEgt::Parse(const TArray<uint8>& B, FString& Error)
{
    Rows = Cols = Sym = Asym = 0;
    if (B.Num() < 64 || FMemory::Memcmp(B.GetData(), "FREGT003", 8)) { Error = TEXT("unsupported EGT signature"); return false; }
    const uint32 R = NvRead::U32(B.GetData() + 8), C = NvRead::U32(B.GetData() + 12), S = NvRead::U32(B.GetData() + 16), A = NvRead::U32(B.GetData() + 20);
    const uint64 Need = 64ull + uint64(S + A) * (4ull + uint64(R) * C * 3ull);
    if (!R || !C || R > 8192 || C > 8192 || Need != uint64(B.Num())) { Error = FString::Printf(TEXT("EGT size %d is not 64 + modes x (4 + rows x columns x 3) = %llu"), B.Num(), Need); return false; }
    Rows = int32(R); Cols = int32(C); Sym = int32(S); Asym = int32(A);
    const int64 Plane = int64(R) * C * 3; Scale.Reset(S + A); Delta.SetNumUninitialized(int64(S + A) * Plane);
    int64 P = 64;
    // port: 0x00ab2640 (the FaceGen egt reader behind BSFaceGenModel_EGTData_Create 0x00659780 / 0x00659670) part: per mode a float scale, then for each of the 3 channels
    //   the rows are read into the channel buffer from its LAST row upward (row = &buffer[size - rowSize]; row -= rowSize): the file is bottom-up, the picture top-down.
    //   Was: rows kept in file order, so the tone picture sat upside down on the head (lip tone on the nose bridge, brow tone round the mouth: ScreenShot00097, 2026-11-20).
    //   Left out: the row padding to a multiple of 8 columns (the game's buffers; every game .egt is 256 wide: none).
    for (uint32 M = 0; M < S + A; ++M)
    {
        Scale.Add(NvRead::F32(B.GetData() + P)); P += 4;
        for (uint32 Ch = 0; Ch < 3; ++Ch)
            for (uint32 Row = 0; Row < R; ++Row, P += C)
                FMemory::Memcpy(Delta.GetData() + (int64(M) * 3 + Ch) * int64(R) * C + int64(R - 1 - Row) * C, B.GetData() + P, C);
    }
    return true;
}
// Blend symmetric texture modes (FGTS) into a BGRA image centered at 127 using floating-point accumulation.
bool FNvEgt::BaseMod(const TArray<float>& TexSym, int32 Limit, TArray<FColor>& Out) const
{
    if (!Rows || !Cols || !Sym) return false;
    if (TexSym.Num() < Sym || Asym > 0)
    {
        UE_LOG(LogTemp, Warning, TEXT("NV_FACE: EGT coordinate count does not match basis"));
        return false;
    }

    const int32 Modes = Limit > 0 ? FMath::Min(Limit, Sym) : Sym;
    const int64 Px = int64(Rows) * Cols;
    TArray<float> Acc;
    Acc.SetNumZeroed(Px * 3);

    for (int32 M = 0; M < Modes && M < TexSym.Num(); ++M)
    {
        const float Weight = Scale[M] * TexSym[M];
        if (Weight == 0.f) continue;
        for (int32 Ch = 0; Ch < 3; ++Ch)
        {
            const int8* Row = Delta.GetData() + (int64(M) * 3 + Ch) * Px;
            for (int64 I = 0; I < Px; ++I) Acc[I * 3 + Ch] += float(Row[I]) * Weight;
        }
    }

    Out.SetNumUninitialized(Px);
    auto ToByte = [](float V)
    {
        const float Scaled = (FMath::FloorToFloat(FMath::Clamp(V, -255.f, 255.f)) + 255.f) * 0.5f;
        return uint8(FMath::Clamp(Scaled, 0.f, 255.f));
    };
    for (int64 I = 0; I < Px; ++I)
    {
        Out[I] = FColor(ToByte(Acc[I * 3]), ToByte(Acc[I * 3 + 1]), ToByte(Acc[I * 3 + 2]), 255);
    }
    return true;
}
// port: 0x00aaa7d0 fanReadCtlFile part: "FRCTL001", a 24-byte header (2 uint32, then the counts [type][sym]), then 0x00aaac10 FanLinCtlGrpS_readFromFile full:
//   for type 0..1, sym 0..1: uint32 n, n x { float[count[type][sym]], uint32 name length, name bytes }. Left out: the general controls after them (0x00aaaf10: age).
bool FNvFaceCtl::Parse(const TArray<uint8>& B, FString& Error)
{
    if (B.Num() < 32 || FMemory::Memcmp(B.GetData(), "FRCTL001", 8)) { Error = TEXT("not FRCTL001"); return false; }
    int64 P = 8 + 8;
    for (int32 T = 0; T < 2; ++T) for (int32 S = 0; S < 2; ++S) { Count[T][S] = NvRead::U32(B.GetData() + P); P += 4; }
    auto U32 = [&](uint32& V) { if (P + 4 > B.Num()) return false; V = NvRead::U32(B.GetData() + P); P += 4; return true; };
    for (int32 T = 0; T < 2; ++T) for (int32 S = 0; S < 2; ++S)
    {
        uint32 N = 0; if (!U32(N) || N > 4096 || Count[T][S] > 4096) { Error = TEXT("bad control count"); return false; }
        for (uint32 K = 0; K < N; ++K)
        {
            FLin& L = Lin[T][S].AddDefaulted_GetRef();
            if (P + int64(Count[T][S]) * 4 > B.Num()) { Error = TEXT("short file"); return false; }
            for (uint32 I = 0; I < Count[T][S]; ++I) { L.Row.Add(NvRead::F32(B.GetData() + P)); P += 4; }
            uint32 Len = 0; if (!U32(Len) || P + Len > B.Num()) { Error = TEXT("short name"); return false; }
            L.Name = FString(int32(Len), reinterpret_cast<const ANSICHAR*>(B.GetData() + P)); P += Len;
        }
    }
    // port: 0x00aaaf10 FGModel::FanGenCtlsGrpC_readFromFile part: for group < 5, attribute < 2, type < 2: float[count[type][symmetric]] + float (the bias); then the
    //   2 x 2 matrix row_k . row_l per group and type, inverted (small[i][j]). The cross / matrix / normalized blocks after them are not used by the menu:
    //   only their size is measured (GenTail vs GenTailWanted).
    for (int32 I = 0; I < 5; ++I) for (int32 J = 0; J < 2; ++J) for (int32 K = 0; K < 2; ++K)
    {
        FGen& Gn = Gen[I][J][K]; const uint32 N = Count[K][0];
        if (P + int64(N + 1) * 4 > B.Num()) return true;   // no general controls: the linear ones still work (bGen stays false)
        for (uint32 X = 0; X < N; ++X) { Gn.Row.Add(NvRead::F32(B.GetData() + P)); P += 4; }
        Gn.Bias = NvRead::F32(B.GetData() + P); P += 4;
    }
    const int64 C0 = Count[0][0], C1 = Count[1][0], T = C0 + C1;
    GenTail = B.Num() - P; GenTailWanted = (5 * 4 * (T + 1) + 5 * (T + T * T + C0 * C0 + C1 * C1)) * 4;
    for (int32 I = 0; I < 5; ++I) for (int32 J = 0; J < 2; ++J)
    {
        double M[2][2] = {};
        for (int32 K = 0; K < 2; ++K) for (int32 L = 0; L < 2; ++L) for (int32 X = 0; X < Gen[I][K][J].Row.Num() && X < Gen[I][L][J].Row.Num(); ++X) M[K][L] += Gen[I][K][J].Row[X] * Gen[I][L][J].Row[X];
        const double D = M[0][0] * M[1][1] - M[0][1] * M[1][0];
        if (D != 0.0) { Small[I][J][0] = float(M[1][1] / D); Small[I][J][1] = float(-M[0][1] / D); Small[I][J][2] = float(-M[1][0] / D); Small[I][J][3] = float(M[0][0] / D); }
    }
    bGen = true;
    return true;
}
// Evaluate a general control attribute via dot product with the symmetric coordinates plus bias.
float FNvFaceCtl::Attr(int32 A, int32 Type, const TArray<float>& Coords) const
{
    if (!bGen || A < 0 || A > 1 || Type < 0 || Type > 1) return 0.f;
    const FGen& Gn = Gen[0][A][Type]; float V = 0;
    for (int32 X = 0; X < Gn.Row.Num(); ++X) V += Gn.Row[X] * (Coords.IsValidIndex(X) ? Coords[X] : 0.f);
    return V + Gn.Bias;
}
// Project desired age (15..65) and secondary attribute (-4..4) onto the symmetric coordinates using the 2x2 normal-equation inverse.
void FNvFaceCtl::SetAttrs(int32 Type, const float In[2], TArray<float>& Coords) const
{
    if (!bGen || Type < 0 || Type > 1) return;
    static const float Lo[2] = { 15.f, -4.f }, Hi[2] = { 65.f, 4.f };
    float Up[2];
    for (int32 I = 0; I < 2; ++I) Up[I] = FMath::Min(FMath::Max(In[I], Lo[I]), Hi[I]) - Attr(I, Type, Coords);
    const float* S = Small[0][Type]; const float Delta[2] = { S[0] * Up[0] + S[1] * Up[1], S[2] * Up[0] + S[3] * Up[1] };
    for (int32 I = 0; I < 2; ++I)
    {
        const TArray<float>& R = Gen[0][I][Type].Row; if (Coords.Num() < R.Num()) Coords.SetNumZeroed(R.Num());
        for (int32 X = 0; X < R.Num(); ++X) Coords[X] += R[X] * Delta[I];
    }
}
void FNvFaceCtl::SetAttr(int32 A, int32 Type, TArray<float>& Coords, float V) const
{
    float In[2] = { Attr(0, Type, Coords), Attr(1, Type, Coords) }; if (A >= 0 && A < 2) In[A] = V;
    SetAttrs(Type, In, Coords);
}
// Standard Box-Muller Gaussian sample driven by Unreal's FMath::FRand().
double NvFaceGaussian()
{
    const double U1 = FMath::Max(double(FMath::FRand()), 1e-12);
    const double U2 = double(FMath::FRand());
    return FMath::Sqrt(-2.0 * FMath::Loge(U1)) * FMath::Cos(2.0 * PI * U2);
}
// Evaluate a linear morph slider via dot product with the symmetric coordinates.
float FNvFaceCtl::Value(int32 Type, int32 I, const TArray<float>& Coords) const
{
    if (Type < 0 || Type > 1 || !Lin[Type][0].IsValidIndex(I)) return 0.f;
    const TArray<float>& R = Lin[Type][0][I].Row; float V = 0;
    for (int32 K = 0; K < R.Num(); ++K) V += R[K] * (Coords.IsValidIndex(K) ? Coords[K] : 0.f);
    return V;
}
// Adjust coordinates along the linear control row to reach value V.
void FNvFaceCtl::Set(int32 Type, int32 I, TArray<float>& Coords, float V) const
{
    if (Type < 0 || Type > 1 || !Lin[Type][0].IsValidIndex(I)) return;
    const float Change = V - Value(Type, I, Coords); const TArray<float>& R = Lin[Type][0][I].Row;
    if (Coords.Num() < R.Num()) Coords.SetNumZeroed(R.Num());
    for (int32 K = 0; K < R.Num(); ++K) Coords[K] += R[K] * Change;
}
const FNvFaceCtl* NvFaceCtl(UNvGameReader& Reader)
{
    static TUniquePtr<FNvFaceCtl> Ctl; static bool bTried = false;
    if (!bTried)
    {   // src: BSFaceGenManager start (bsfacegenmanager.cpp:1668) "FACEGEN\SI.CTL"
        bTried = true; TArray<uint8> B; FString E; TUniquePtr<FNvFaceCtl> C = MakeUnique<FNvFaceCtl>();
        if (Reader.ReadAsset(TEXT("facegen/si.ctl"), B, E) && C->Parse(B, E)) Ctl = MoveTemp(C);
        else UE_LOG(LogTemp, Warning, TEXT("NV_FACECTL facegen\\si.ctl not read: %s"), *E);
    }
    return Ctl.Get();
}
TArray<float> NvFaceCoords(const TArray<uint8>& Race, const TArray<uint8>& Npc)
{
    TArray<float> Out; const int32 N = Race.Num() / 4; Out.Reserve(N);
    for (int32 I = 0; I < N; ++I) Out.Add(NvRead::F32(Race.GetData() + I * 4) + (I * 4 + 4 <= Npc.Num() ? NvRead::F32(Npc.GetData() + I * 4) : 0.f));
    return Out;
}
static FNvUnproven U_FaceTexture(TEXT("Actors"), TEXT("FaceGen face texture: the _sk skin map, the age read and the NPC flag at +0xd4"),
    TEXT("todo: 0x00655fa0 ApplyFaceGenTextures: the base modulation (FNvEgt::BaseMod) and the default detail are built (NvActors MakeSkin, SKIN2000 in MakeParent). Not ported: the '_sk' texture into slot 2 (SKIN2000.pso has no sampler for it), "
         "the FaceGenData +0xd4 flag (taken as on, not traced), the age (0x00652440 + si.ctl): skipped because no '<head><M|F><age>.dd?' detail file is in any game archive (grep of every .bsa), so 0x00653880 finds none at any age"));
static FNvUnproven U_FaceNormals(TEXT("Actors"), TEXT("FaceGen head shape: normals are not recomputed and the deltas are added in the model's own space"),
    TEXT("BSFaceGenModel::ApplyMorphs 0x0065a970 moves positions only (the decompile shows no normal update there); the deltas are the geometry's local space, taken as model space like the speech morphs (a head part whose shape node is rotated would be off). After the morph the game turns the geometry by a Y rotation (modelloader.cpp ~12806, exe 0x01016b78): not applied here, the head part placement is the existing one"));

// ---------------------------------------------------------------- the "Faces" check: every .egm / .egt in the game files, every race's head parts, every NPC's coordinates
static bool RunFacesCheck(UNvGameReader& Reader, const FString& Params, FString& Report)
{
    using namespace NvForms;
    FString R = TEXT("== Faces check ==\n");
    R += TEXT("rule: coordinates = race mean (its sex) + NPC offsets (TESNPC::GetFaceGenCoords 0x00603ad0, BlendFaceGenCoordinates 0x00652af0); point += coordinate x mode scale x mode delta (BSFaceGenModel::ApplyMorphs 0x0065a970)\n");
    // ---- files
    int32 Egm = 0, EgmOk = 0, Egt = 0, EgtOk = 0; TMap<FString, int32> Modes; TArray<FString> Bad;
    for (const FString& A : Reader.ListAssets(TEXT("meshes/")))
    {
        const bool bEgm = A.EndsWith(TEXT(".egm")), bEgt = A.EndsWith(TEXT(".egt")); if (!bEgm && !bEgt) continue;
        TArray<uint8> B; FString E; if (!Reader.ReadAsset(A, B, E)) { Bad.Add(A + TEXT(": ") + E); continue; }
        if (bEgm) { ++Egm; FNvEgm F; if (F.Parse(B, E)) { ++EgmOk; ++Modes.FindOrAdd(FString::Printf(TEXT("egm %d+%d"), F.Sym, F.Asym)); } else if (Bad.Num() < 6) Bad.Add(A + TEXT(": ") + E); }
        else { ++Egt; FNvEgt F; if (F.Parse(B, E)) { ++EgtOk; ++Modes.FindOrAdd(FString::Printf(TEXT("egt %d+%d %dx%d"), F.Sym, F.Asym, F.Cols, F.Rows)); } else if (Bad.Num() < 6) Bad.Add(A + TEXT(": ") + E); }
    }
    R += FString::Printf(TEXT(".egm files: %d, size and header as documented: %d; .egt files: %d, as documented: %d\n  modes:"), Egm, EgmOk, Egt, EgtOk);
    for (const TPair<FString, int32>& P : Modes) R += FString::Printf(TEXT(" [%s] x %d"), *P.Key, P.Value);
    R += TEXT("\n"); for (const FString& L : Bad) R += TEXT("  BAD ") + L + TEXT("\n");
    // ---- races: each head part with an .egm: do the file's vertices match the model's shape?
    int32 Races = 0, RaceCoords = 0, Parts = 0, PartsEgm = 0, Match = 0, Differ = 0; TArray<FString> DiffLines; TMap<int64, FRace> RaceOf;
    for (int64 Id : Reader.ListRecords(TEXT("RACE")))
    {
        FNvRecord Rec; FRace Race; FString E; if (!Reader.ReadRecord(Id, Rec, E) || !NvReadRace(Reader, Rec, Race, E)) continue;
        ++Races; RaceOf.Add(Id, Race);
        for (int32 Sex = 0; Sex < 2; ++Sex)
        {
            if (Race.FaceGen[Sex].GeometrySym.Num() == 200 && Race.FaceGen[Sex].GeometryAsym.Num() == 120 && Race.FaceGen[Sex].Texture.Num() == 200) ++RaceCoords;
            for (const FRace::FPart& P : Race.HeadParts[Sex])
            {
                if (P.Model.Path.IsEmpty()) continue; ++Parts;
                const FString Nif = NvMeshPath(P.Model.Path); TArray<uint8> Eb, Nb; FNvEgm F; FNif N;
                if (!Reader.ReadAsset(FPaths::ChangeExtension(Nif, TEXT("egm")), Eb, E) || !F.Parse(Eb, E)) continue;
                ++PartsEgm; if (!Reader.ReadAsset(Nif, Nb, E) || !N.Parse(Nb, E)) continue;
                int32 Verts = -1; for (const FNifShape& S : N.Shapes) if (S.Pos.Num()) { Verts = S.Pos.Num(); break; }
                if (Verts == F.Vertices) ++Match; else { ++Differ; if (DiffLines.Num() < 6) DiffLines.Add(FString::Printf(TEXT("  %s part %u %s: egm %d vertices, first shape %d"), *Rec.EditorId, P.Index, *Nif, F.Vertices, Verts)); }
            }
        }
    }
    R += FString::Printf(TEXT("races: %d; race+sex with full mean coordinates (50 + 30 + 50 floats): %d; head parts %d, with an .egm %d: vertex count equals the model's shape %d, differs %d (the game then morphs the smaller count)\n"), Races, RaceCoords, Parts, PartsEgm, Match, Differ);
    for (const FString& L : DiffLines) R += L + TEXT("\n");
    // ---- the NPC's own head parts (HDPT: eyebrows, beards) and hair (HAIR): do they have an .egm, and does it fit the model?
    for (const TCHAR* Sig : { TEXT("HDPT"), TEXT("HAIR") })
    {
        int32 N = 0, WithEgm = 0, Fit = 0, NoEgm = 0; FString Lines;
        for (int64 Id : Reader.ListRecords(Sig))
        {
            FNvRecord Rec; FString E; if (!Reader.ReadRecord(Id, Rec, E)) continue;
            FString Path; for (const FNvField& F : Rec.Fields) if (F.Signature == TEXT("MODL")) { Path = NvRead::Cp1252(F.Bytes.GetData(), F.Bytes.Num()); break; }
            if (Path.IsEmpty()) continue; ++N;
            const FString Nif = NvMeshPath(Path); TArray<uint8> Eb, Nb; FNvEgm F; FNif Nf;
            if (!Reader.ReadAsset(FPaths::ChangeExtension(Nif, TEXT("egm")), Eb, E) || !F.Parse(Eb, E)) { ++NoEgm; if (Lines.Len() < 300) Lines += FString::Printf(TEXT(" %s(no egm)"), *Rec.EditorId); continue; }
            ++WithEgm; if (!Reader.ReadAsset(Nif, Nb, E) || !Nf.Parse(Nb, E)) continue;
            bool bFit = true; FString Sh; for (const FNifShape& S : Nf.Shapes) if (S.Pos.Num()) { bFit &= S.Pos.Num() <= F.Vertices; Sh += FString::Printf(TEXT(" %s=%d"), *S.Name, S.Pos.Num()); }
            Fit += bFit; if (Rec.EditorId.Contains(TEXT("EyebrowM")) && Lines.Len() < 500) Lines += FString::Printf(TEXT(" %s(egm %d, shapes%s)"), *Rec.EditorId, F.Vertices, *Sh);
        }
        R += FString::Printf(TEXT("%s with a model: %d; with an .egm %d (every shape has no more points than the egm: %d); without %d:%s\n"), Sig, N, WithEgm, Fit, NoEgm, *Lines);
    }
    // ---- NPCs
    int32 Npcs = 0, WithCoords = 0, NoRace = 0; int64 Sample = 0; FString SampleName;
    for (int64 Id : Reader.ListRecords(TEXT("NPC_")))
    {
        FNvRecord Rec; FString E; if (!Reader.ReadRecord(Id, Rec, E)) continue; ++Npcs;
        bool bS = false, bA = false, bT = false; for (const FNvField& F : Rec.Fields) { bS |= F.Signature == TEXT("FGGS") && F.Bytes.Num() == 200; bA |= F.Signature == TEXT("FGGA") && F.Bytes.Num() == 120; bT |= F.Signature == TEXT("FGTS") && F.Bytes.Num() == 200; }
        if (bS && bA && bT) { ++WithCoords; if (Rec.EditorId == TEXT("DocMitchell")) { Sample = Id; SampleName = Rec.EditorId; } else if (!Sample) { Sample = Id; SampleName = Rec.EditorId; } }
    }
    R += FString::Printf(TEXT("NPCs: %d, with own coordinates (FGGS 50, FGGA 30, FGTS 50 floats): %d\n"), Npcs, WithCoords);
    // ---- worked example: one NPC's head
    bool bWorked = false;
    if (Sample)
    {
        FNvRecord Rec; FString E; Reader.ReadRecord(Sample, Rec, E);
        TArray<uint8> Sym, Asym; int64 RaceId = 0; bool bFemale = false;
        for (const FNvField& F : Rec.Fields)
        {
            if (F.Signature == TEXT("FGGS")) Sym = F.Bytes; else if (F.Signature == TEXT("FGGA")) Asym = F.Bytes;
            else if (F.Signature == TEXT("RNAM") && F.Bytes.Num() >= 4) RaceId = Reader.ResolveReference(Rec, NvRead::U32(F.Bytes.GetData()));
            else if (F.Signature == TEXT("ACBS") && F.Bytes.Num() >= 4) bFemale = (NvRead::U32(F.Bytes.GetData()) & 1) != 0;   // ACBS flags bit 0 = female (as NvActors reads it)
        }
        if (const FRace* Race = RaceOf.Find(RaceId))
        {
            const int32 Sex = bFemale ? 1 : 0; const TArray<float> CS = NvFaceCoords(Race->FaceGen[Sex].GeometrySym, Sym), CA = NvFaceCoords(Race->FaceGen[Sex].GeometryAsym, Asym);
            R += FString::Printf(TEXT("%s (%08X, race %s, %s): symmetric[0..2] race %.3f %.3f %.3f + own %.3f %.3f %.3f = %.3f %.3f %.3f\n"), *SampleName, uint32(Sample), *Race->EditorId, bFemale ? TEXT("female") : TEXT("male"),
                NvRead::F32(Race->FaceGen[Sex].GeometrySym.GetData()), NvRead::F32(Race->FaceGen[Sex].GeometrySym.GetData() + 4), NvRead::F32(Race->FaceGen[Sex].GeometrySym.GetData() + 8),
                NvRead::F32(Sym.GetData()), NvRead::F32(Sym.GetData() + 4), NvRead::F32(Sym.GetData() + 8), CS[0], CS[1], CS[2]);
            for (const FRace::FPart& P : Race->HeadParts[Sex])
            {
                const FString Nif = NvMeshPath(P.Model.Path); TArray<uint8> Eb, Nb; FNvEgm F; FNif N;
                if (P.Model.Path.IsEmpty() || !Reader.ReadAsset(FPaths::ChangeExtension(Nif, TEXT("egm")), Eb, E) || !F.Parse(Eb, E) || !Reader.ReadAsset(Nif, Nb, E) || !N.Parse(Nb, E)) continue;
                for (FNifShape& S : N.Shapes)
                {
                    if (S.Pos.IsEmpty()) continue;
                    const TArray<FVector3f> Before = S.Pos; const int32 Used = F.Apply(CS, CA, S.Pos);
                    float Max = 0, Sum = 0; for (int32 V = 0; V < S.Pos.Num(); ++V) { const float D = FVector3f::Dist(Before[V], S.Pos[V]); Max = FMath::Max(Max, D); Sum += D; }
                    R += FString::Printf(TEXT("  part %u %s shape '%s': %d vertices (egm %d), %d modes with weight; moved on average %.3f, at most %.3f game units\n"), P.Index, *Nif, *S.Name, S.Pos.Num(), F.Vertices, Used, Sum / S.Pos.Num(), Max);
                    if (P.Index == 0) bWorked = Used > 0 && Max > 0.f && Max < 20.f;      // the head itself: it moved, and by a head-sized amount (not garbage)
                    break;
                }
            }
        }
    }
    // ---- are a part's points (as FNif gives them) in the FaceGen file's own space? The .tri next to the model holds the FaceGen base points (64-byte header, then count x 3 floats): compare point by point.
    for (const TCHAR* Model : { TEXT("meshes\\characters\\head\\headhuman.nif"), TEXT("meshes\\characters\\head\\eyelefthuman.nif"), TEXT("meshes\\characters\\hair\\eyebrowm.nif"), TEXT("meshes\\characters\\head\\mouthhuman.nif") })
    {
        TArray<uint8> Tb, Nb; FNif N; FString E;
        if (!Reader.ReadAsset(FPaths::ChangeExtension(Model, TEXT("tri")), Tb, E) || Tb.Num() < 64 || !Reader.ReadAsset(Model, Nb, E) || !N.Parse(Nb, E)) { R += FString::Printf(TEXT("space test %s: no .tri or model\n"), Model); continue; }
        const int32 TriN = int32(NvRead::U32(Tb.GetData() + 8));
        for (const FNifShape& S : N.Shapes)
        {
            if (S.Pos.IsEmpty()) continue;
            const int32 Cnt = FMath::Min(S.Pos.Num(), TriN); if (64 + Cnt * 12 > Tb.Num()) break;
            float Max = 0, Sum = 0, LenErr = 0; FVector3f T0(NvRead::F32(Tb.GetData() + 64), NvRead::F32(Tb.GetData() + 68), NvRead::F32(Tb.GetData() + 72));
            for (int32 V = 0; V < Cnt; ++V)
            {
                const FVector3f T(NvRead::F32(Tb.GetData() + 64 + V * 12), NvRead::F32(Tb.GetData() + 68 + V * 12), NvRead::F32(Tb.GetData() + 72 + V * 12));
                const float D = FVector3f::Dist(T, S.Pos[V]); Max = FMath::Max(Max, D); Sum += D;
                LenErr = FMath::Max(LenErr, FMath::Abs(FVector3f::Dist(T, T0) - FVector3f::Dist(S.Pos[V], S.Pos[0])));   // a turn or shift keeps lengths: small here + big above = same shape in another frame
            }
            R += FString::Printf(TEXT("space test %s shape '%s' (%s): %d points vs tri %d; model point - tri point: average %.3f, largest %.3f; length mismatch %.3f; first point model (%.2f %.2f %.2f) tri (%.2f %.2f %.2f)\n"),
                Model, *S.Name, S.bSkinned ? TEXT("skinned") : TEXT("rigid"), S.Pos.Num(), TriN, Sum / Cnt, Max, LenErr, S.Pos[0].X, S.Pos[0].Y, S.Pos[0].Z, T0.X, T0.Y, T0.Z);
            break;
        }
    }
    // ---- the face parts' draw settings (eyes / mouth not seen in the game window, 2026-11-18): alpha property, sides, shader, vertex colour alpha, and the triangle turn vs the normals
    for (const TCHAR* Name : { TEXT("headhuman"), TEXT("eyelefthuman"), TEXT("eyerighthuman"), TEXT("mouthhuman"), TEXT("teethlowerhuman"), TEXT("teethupperhuman"), TEXT("tonguehuman") })
    {
        const FString Model = FString::Printf(TEXT("meshes\\characters\\head\\%s.nif"), Name); TArray<uint8> Nb; FNif N; FString E;
        if (!Reader.ReadAsset(Model, Nb, E) || !N.Parse(Nb, E)) { R += FString::Printf(TEXT("draw %s: not read (%s)\n"), *Model, *E); continue; }
        for (const FNifShape& S : N.Shapes)
        {
            int32 Out = 0, In = 0; uint8 MinA = 255;
            for (int32 t = 0; t + 2 < S.Index.Num(); t += 3)
            {
                const uint32 A = S.Index[t], B = S.Index[t + 1], C = S.Index[t + 2];
                if (A >= uint32(S.Pos.Num()) || B >= uint32(S.Pos.Num()) || C >= uint32(S.Pos.Num()) || S.Normal.Num() != S.Pos.Num()) continue;
                const float D = FVector3f::DotProduct(FVector3f::CrossProduct(S.Pos[B] - S.Pos[A], S.Pos[C] - S.Pos[A]), S.Normal[A] + S.Normal[B] + S.Normal[C]);
                (D >= 0 ? Out : In)++;
            }
            for (const FColor& C : S.Color) MinA = FMath::Min(MinA, C.A);
            R += FString::Printf(TEXT("draw %s shape '%s' (%s, shader %s type %d, flags %08X %08X): alpha prop %d flags %04X threshold %d, two sided %d, material alpha %.2f, colours %d (lowest alpha %d), texture '%s'; triangles turned with the normals (counter-clockwise) %d, against %d\n"),
                *Model, *S.Name, S.bSkinned ? TEXT("skinned") : TEXT("rigid"), *S.Shader, S.FoShaderType, S.Flags1, S.Flags2, S.bAlpha, S.AlphaFlags, S.AlphaThreshold, S.bTwoSided, S.MatAlpha, S.Color.Num(), S.Color.Num() ? MinA : -1,
                S.Textures.Num() ? *S.Textures[0] : TEXT(""), Out, In);
        }
    }
    const bool bOk = Egm > 0 && EgmOk == Egm && EgtOk == Egt && RaceCoords > 0 && WithCoords > 0 && bWorked;
    R += TEXT("face texture: the base modulation is built from FGTS + .egt (FNvEgt::BaseMod) for head parts 0 and 1; the rest: U_FaceTexture.\nNothing here was seen on screen.\n");
    R += FString::Printf(TEXT("\nNEW VEGAS CHECK Faces %s\n"), bOk ? TEXT("PASS") : TEXT("FAIL"));
    Report = R; return bOk;
}
static FNvCheck GFacesCheck(TEXT("Faces"), &RunFacesCheck);

