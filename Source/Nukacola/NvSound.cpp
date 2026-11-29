// NvSound.cpp: audio decoders (wav, Vorbis), SOUN forms, music / ambient data, player.
// The Vorbis decoder follows the public Vorbis I specification (xiph.org, "Vorbis I specification"): ogg pages, setup header (codebooks,
// floor type 1, residue 0/1/2, mapping 0, modes), packet decode, inverse coupling, inverse MDCT, window overlap. Floor type 0 is not implemented;
// a file that uses it fails with a message instead of playing wrong (the check decodes random game files and reports any failure).
#include "NvSound.h"
#include "NvForms.h"
#include "NvDialogue.h"
#include "NvActors.h"
#include "NvFace.h"
#include "NvRules.h"
#include "TimerManager.h"
#include "Misc/ConfigCacheIni.h"
#include "Async/Async.h"
#include "Components/AudioComponent.h"
#include "Sound/SoundWaveProcedural.h"
#include "Sound/SoundAttenuation.h"
#include "Engine/World.h"
#include "Engine/GameInstance.h"
#include "GameFramework/Actor.h"

using namespace NvForms;

namespace
{
inline uint16 R16(const uint8* P) { return uint16(P[0] | (P[1] << 8)); }
inline uint32 R32(const uint8* P) { return uint32(P[0]) | uint32(P[1]) << 8 | uint32(P[2]) << 16 | uint32(P[3]) << 24; }
inline int16 Clamp16(int32 V) { return int16(FMath::Clamp(V, -32768, 32767)); }
}

// ================================================================================================================================
// WAV
// ================================================================================================================================
// A scan of every .wav in all 20 game archives (4,626 distinct paths, 4,638 archive entries; no loose .wav under Data) found one format only: PCM, 16 bit (format tag 1). IMA / MS ADPCM,
// 8 / 24 / 32 bit and float decoders were removed because no game file uses them: a file with another format fails with a plain message.
bool NvDecodeWav(const TArray<uint8>& B, FNvPcm& Out, FString& Err)
{
    Out = FNvPcm(); Err.Empty();
    if (B.Num() < 12 || FMemory::Memcmp(B.GetData(), "RIFF", 4) || FMemory::Memcmp(B.GetData() + 8, "WAVE", 4)) { Err = TEXT("not a RIFF WAVE file"); return false; }
    int32 Tag = 0, Ch = 0, Rate = 0, Bits = 0; const uint8* Data = nullptr; int64 DataN = 0;
    for (int64 P = 12; P + 8 <= B.Num();)
    {
        const uint32 L = R32(&B[P + 4]); const uint8* D = &B[P + 8]; const int64 N = FMath::Min<int64>(L, B.Num() - P - 8);
        if (!FMemory::Memcmp(&B[P], "fmt ", 4) && N >= 16) { Tag = R16(D); Ch = R16(D + 2); Rate = int32(R32(D + 4)); Bits = R16(D + 14); }
        else if (!FMemory::Memcmp(&B[P], "data", 4)) { Data = D; DataN = N; }
        P += 8 + int64(L) + (L & 1);
    }
    if (!Data || Ch <= 0 || Rate <= 0) { Err = TEXT("wav has no fmt or data chunk"); return false; }
    if (Tag != 1 || Bits != 16) { Err = FString::Printf(TEXT("wav format tag %d / %d bit: no game file uses it, no decoder"), Tag, Bits); return false; }
    Out.Rate = Rate; Out.Channels = Ch; Out.Format = TEXT("pcm16");
    const int64 Frames = DataN / (2 * int64(Ch));
    Out.Samples.SetNumUninitialized(int32(Frames * Ch));
    FMemory::Memcpy(Out.Samples.GetData(), Data, Frames * Ch * 2);                       // little endian on this platform
    return Out.Samples.Num() > 0;
}

// ================================================================================================================================
// Vorbis I
// ================================================================================================================================
namespace
{
struct FBits
{
    const uint8* D = nullptr; int64 N = 0; int64 Pos = 0; bool bEof = false;
    uint32 Read(int32 Bits)
    {
        uint64 V = 0; int32 Got = 0;
        while (Got < Bits)
        {
            const int64 Byte = Pos >> 3;
            if (Byte >= N) { bEof = true; break; }
            const int32 Off = int32(Pos & 7), Take = FMath::Min(8 - Off, Bits - Got);
            V |= uint64((D[Byte] >> Off) & ((1 << Take) - 1)) << Got;
            Got += Take; Pos += Take;
        }
        return uint32(V);
    }
};
inline int32 ILog(uint32 V) { int32 R = 0; while (V) { ++R; V >>= 1; } return R; }
float Float32Unpack(uint32 X)
{
    const double Mant = double(X & 0x1fffff); const int32 Exp = int32((X & 0x7fe00000) >> 21);
    const double V = Mant * FMath::Pow(2.0, double(Exp - 788));
    return float((X & 0x80000000) ? -V : V);
}

struct FBook
{
    int32 Dim = 0, Entries = 0;
    TArray<int32> Node;           // 2 per node: child > 0 node index, child < 0 leaf (-entry-1), 0 none
    TArray<float> Vec;            // Entries * Dim, empty when the book has no lookup
    int32 Decode(FBits& B) const
    {
        int32 Cur = 0;
        for (;;)
        {
            const int32 Next = Node[Cur * 2 + int32(B.Read(1))];
            if (B.bEof || Next == 0) return -1;
            if (Next < 0) return -Next - 1;
            Cur = Next;
        }
    }
    bool Build(const TArray<uint8>& Len)
    {
        Node.Reset(); Node.Add(0); Node.Add(0);
        int32 First = -1; for (int32 I = 0; I < Len.Num(); ++I) if (Len[I]) { First = I; break; }
        if (First < 0) return true;
        uint32 Avail[33] = {};
        auto Insert = [&](uint32 Code, int32 L, int32 Entry)
        {
            int32 Cur = 0;
            for (int32 B = 0; B < L; ++B)
            {
                const int32 Bit = int32((Code >> (31 - B)) & 1);
                if (B == L - 1) { Node[Cur * 2 + Bit] = -Entry - 1; break; }
                int32 Nx = Node[Cur * 2 + Bit];
                if (Nx <= 0) { Nx = Node.Num() / 2; Node.Add(0); Node.Add(0); Node[Cur * 2 + Bit] = Nx; }
                Cur = Nx;
            }
        };
        Insert(0, Len[First], First);
        for (int32 I = 1; I <= Len[First]; ++I) Avail[I] = 1u << (32 - I);
        for (int32 I = First + 1; I < Len.Num(); ++I)
        {
            int32 Z = Len[I]; if (!Z) continue;
            while (Z > 0 && !Avail[Z]) --Z;
            if (Z == 0) return false;
            const uint32 Res = Avail[Z]; Avail[Z] = 0;
            Insert(Res, Len[I], I);
            for (int32 Y = Len[I]; Y > Z; --Y) Avail[Y] = Res + (1u << (32 - Y));
        }
        return true;
    }
};

struct FFloor1
{
    int32 Partitions = 0, Multiplier = 0, RangeBits = 0, Values = 0;
    TArray<int32> PartClass, ClassDim, ClassSub, ClassMaster; TArray<TArray<int32>> SubBooks;
    TArray<int32> X, Order, Low, High;
};
struct FResidue
{
    int32 Type = 0, Begin = 0, End = 0, PartSize = 1, Classes = 1, ClassBook = 0;
    TArray<TArray<int32>> Books;     // [class][8 passes], -1 none
};
struct FMapping
{
    int32 Submaps = 1; TArray<int32> CoupleMag, CoupleAng, Mux, SubFloor, SubResidue;
};
struct FMode { int32 BlockFlag = 0, Mapping = 0; };

class FVorbis
{
public:
    int32 Channels = 0, Rate = 0, Block[2] = { 0, 0 };
    TArray<FBook> Books; TArray<FFloor1> Floors; TArray<FResidue> Residues; TArray<FMapping> Mappings; TArray<FMode> Modes;
    FString Error;
    bool ReadIdent(const TArray<uint8>& P)
    {
        if (P.Num() < 30 || P[0] != 1 || FMemory::Memcmp(&P[1], "vorbis", 6)) { Error = TEXT("no vorbis identification header"); return false; }
        if (R32(&P[7]) != 0) { Error = TEXT("vorbis version is not 0"); return false; }
        Channels = P[11]; Rate = int32(R32(&P[12]));
        Block[0] = 1 << (P[28] & 15); Block[1] = 1 << (P[28] >> 4);
        if (Channels < 1 || Rate < 1 || Block[0] < 64 || Block[1] < Block[0] || Block[1] > 8192) { Error = TEXT("vorbis identification header is odd"); return false; }
        return true;
    }
    bool ReadSetup(const TArray<uint8>& P)
    {
        if (P.Num() < 8 || P[0] != 5 || FMemory::Memcmp(&P[1], "vorbis", 6)) { Error = TEXT("no vorbis setup header"); return false; }
        FBits B; B.D = P.GetData(); B.N = P.Num(); B.Pos = 56;
        const int32 NB = int32(B.Read(8)) + 1;
        Books.SetNum(NB);
        for (int32 I = 0; I < NB; ++I) if (!ReadBook(B, Books[I])) return false;
        const int32 NT = int32(B.Read(6)) + 1; for (int32 I = 0; I < NT; ++I) B.Read(16);
        const int32 NF = int32(B.Read(6)) + 1; Floors.SetNum(NF);
        for (int32 I = 0; I < NF; ++I)
        {
            if (B.Read(16) != 1) { Error = TEXT("floor type 0 is not supported"); return false; }
            if (!ReadFloor1(B, Floors[I])) return false;
        }
        const int32 NR = int32(B.Read(6)) + 1; Residues.SetNum(NR);
        for (int32 I = 0; I < NR; ++I)
        {
            FResidue& R = Residues[I]; R.Type = int32(B.Read(16));
            if (R.Type > 2) { Error = TEXT("residue type > 2"); return false; }
            R.Begin = int32(B.Read(24)); R.End = int32(B.Read(24)); R.PartSize = int32(B.Read(24)) + 1; R.Classes = int32(B.Read(6)) + 1; R.ClassBook = int32(B.Read(8));
            R.Books.SetNum(R.Classes);
            TArray<int32> Cas; Cas.SetNum(R.Classes);                                  // all cascade values first, then all books
            for (int32 C = 0; C < R.Classes; ++C) { const int32 Low = int32(B.Read(3)); const int32 High = B.Read(1) ? int32(B.Read(5)) : 0; Cas[C] = High * 8 + Low; }
            for (int32 C = 0; C < R.Classes; ++C)
            {
                R.Books[C].SetNum(8);
                for (int32 J = 0; J < 8; ++J) R.Books[C][J] = (Cas[C] & (1 << J)) ? int32(B.Read(8)) : -1;
            }
            if (R.ClassBook >= Books.Num()) { Error = TEXT("residue class book out of range"); return false; }
        }
        const int32 NM = int32(B.Read(6)) + 1; Mappings.SetNum(NM);
        for (int32 I = 0; I < NM; ++I)
        {
            FMapping& M = Mappings[I];
            if (B.Read(16) != 0) { Error = TEXT("mapping type is not 0"); return false; }
            M.Submaps = B.Read(1) ? int32(B.Read(4)) + 1 : 1;
            if (B.Read(1))
            {
                const int32 Steps = int32(B.Read(8)) + 1;
                for (int32 S = 0; S < Steps; ++S) { M.CoupleMag.Add(int32(B.Read(ILog(Channels - 1)))); M.CoupleAng.Add(int32(B.Read(ILog(Channels - 1)))); }
            }
            if (B.Read(2) != 0) { Error = TEXT("mapping reserved bits are set"); return false; }
            M.Mux.Init(0, Channels);
            if (M.Submaps > 1) for (int32 C = 0; C < Channels; ++C) M.Mux[C] = int32(B.Read(4));
            for (int32 S = 0; S < M.Submaps; ++S) { B.Read(8); M.SubFloor.Add(int32(B.Read(8))); M.SubResidue.Add(int32(B.Read(8))); }
            for (int32 S = 0; S < M.Submaps; ++S) if (M.SubFloor[S] >= Floors.Num() || M.SubResidue[S] >= Residues.Num()) { Error = TEXT("mapping refers to a missing floor or residue"); return false; }
        }
        const int32 NMo = int32(B.Read(6)) + 1; Modes.SetNum(NMo);
        for (int32 I = 0; I < NMo; ++I) { Modes[I].BlockFlag = int32(B.Read(1)); B.Read(16); B.Read(16); Modes[I].Mapping = int32(B.Read(8)); if (Modes[I].Mapping >= Mappings.Num()) { Error = TEXT("mode refers to a missing mapping"); return false; } }
        if (B.bEof) { Error = TEXT("vorbis setup header is cut short"); return false; }
        return true;
    }

    bool ReadBook(FBits& B, FBook& Bk)
    {
        if (B.Read(24) != 0x564342) { Error = TEXT("codebook sync pattern missing"); return false; }
        Bk.Dim = int32(B.Read(16)); Bk.Entries = int32(B.Read(24));
        TArray<uint8> Len; Len.Init(0, Bk.Entries);
        if (!B.Read(1))
        {
            const bool bSparse = B.Read(1) != 0;
            for (int32 I = 0; I < Bk.Entries; ++I) { if (bSparse && !B.Read(1)) continue; Len[I] = uint8(B.Read(5) + 1); }
        }
        else
        {
            int32 Cur = int32(B.Read(5)) + 1, I = 0;
            while (I < Bk.Entries)
            {
                const int32 Num = int32(B.Read(ILog(uint32(Bk.Entries - I))));
                if (I + Num > Bk.Entries) { Error = TEXT("ordered codebook overruns"); return false; }
                for (int32 J = 0; J < Num; ++J) Len[I + J] = uint8(Cur);
                I += Num; ++Cur;
                if (B.bEof) break;
            }
        }
        if (!Bk.Build(Len)) { Error = TEXT("codebook lengths do not make a code"); return false; }
        const int32 Lookup = int32(B.Read(4));
        if (Lookup == 1 || Lookup == 2)
        {
            const float Min = Float32Unpack(B.Read(32)), Delta = Float32Unpack(B.Read(32));
            const int32 ValueBits = int32(B.Read(4)) + 1; const bool bSeq = B.Read(1) != 0;
            int32 Values;
            if (Lookup == 1) { Values = 0; while (true) { double P = 1; for (int32 D = 0; D < Bk.Dim; ++D) P *= double(Values + 1); if (P > double(Bk.Entries)) break; ++Values; } }
            else Values = Bk.Entries * Bk.Dim;
            TArray<uint32> Mult; Mult.SetNum(Values); for (int32 I = 0; I < Values; ++I) Mult[I] = B.Read(ValueBits);
            Bk.Vec.SetNumZeroed(Bk.Entries * Bk.Dim);
            for (int32 E = 0; E < Bk.Entries; ++E)
            {
                float Last = 0; int32 Div = 1;
                for (int32 D = 0; D < Bk.Dim; ++D)
                {
                    const int32 Off = Lookup == 1 ? (E / Div) % Values : E * Bk.Dim + D;
                    const float V = float(Mult[Off]) * Delta + Min + Last;
                    Bk.Vec[E * Bk.Dim + D] = V; if (bSeq) Last = V;
                    if (Lookup == 1) Div *= Values;
                }
            }
        }
        else if (Lookup != 0) { Error = TEXT("codebook lookup type > 2"); return false; }
        return !B.bEof;
    }

    bool ReadFloor1(FBits& B, FFloor1& F)
    {
        F.Partitions = int32(B.Read(5)); int32 MaxClass = -1;
        for (int32 I = 0; I < F.Partitions; ++I) { F.PartClass.Add(int32(B.Read(4))); MaxClass = FMath::Max(MaxClass, F.PartClass.Last()); }
        F.ClassDim.SetNum(MaxClass + 1); F.ClassSub.SetNum(MaxClass + 1); F.ClassMaster.Init(0, MaxClass + 1); F.SubBooks.SetNum(MaxClass + 1);
        for (int32 C = 0; C <= MaxClass; ++C)
        {
            F.ClassDim[C] = int32(B.Read(3)) + 1; F.ClassSub[C] = int32(B.Read(2));
            if (F.ClassSub[C]) F.ClassMaster[C] = int32(B.Read(8));
            for (int32 J = 0; J < (1 << F.ClassSub[C]); ++J) F.SubBooks[C].Add(int32(B.Read(8)) - 1);
        }
        F.Multiplier = int32(B.Read(2)) + 1; F.RangeBits = int32(B.Read(4));
        F.X.Add(0); F.X.Add(1 << F.RangeBits);
        for (int32 I = 0; I < F.Partitions; ++I) for (int32 J = 0; J < F.ClassDim[F.PartClass[I]]; ++J) F.X.Add(int32(B.Read(F.RangeBits)));
        F.Values = F.X.Num();
        if (F.Values > 65) { Error = TEXT("floor has too many points"); return false; }
        F.Order.SetNum(F.Values); for (int32 I = 0; I < F.Values; ++I) F.Order[I] = I;
        F.Order.Sort([&F](int32 A, int32 C) { return F.X[A] < F.X[C]; });
        F.Low.Init(0, F.Values); F.High.Init(0, F.Values);
        for (int32 I = 2; I < F.Values; ++I)
        {
            int32 Lo = 0, Hi = 1;
            for (int32 J = 0; J < I; ++J) { if (F.X[J] < F.X[I] && F.X[J] > F.X[Lo]) Lo = J; if (F.X[J] > F.X[I] && F.X[J] < F.X[Hi]) Hi = J; }
            F.Low[I] = Lo; F.High[I] = Hi;
        }
        for (const TArray<int32>& SB : F.SubBooks) for (int32 K : SB) if (K >= Books.Num()) { Error = TEXT("floor refers to a missing codebook"); return false; }
        return !B.bEof;
    }

    // ---- decoding
    static int32 RenderPoint(int32 X0, int32 Y0, int32 X1, int32 Y1, int32 X)
    {
        const int32 Dy = Y1 - Y0, Adx = X1 - X0, Ady = FMath::Abs(Dy); const int32 Err = Ady * (X - X0), Off = Err / Adx;
        return Dy < 0 ? Y0 - Off : Y0 + Off;
    }
    static void RenderLine(int32 X0, int32 Y0, int32 X1, int32 Y1, TArray<float>& Out, int32 Limit)
    {
        static float Table[256]; static bool bInit = false;
        if (!bInit) { for (int32 I = 0; I < 256; ++I) Table[I] = float(FMath::Pow(10.0, double(I - 255) * 7.0 / 256.0)); bInit = true; }   // floor1_inverse_dB_table
        const int32 Dy = Y1 - Y0, Adx = X1 - X0; int32 Ady = FMath::Abs(Dy);
        const int32 Base = Dy / Adx; int32 X = X0, Y = Y0, Err = 0;
        const int32 Sy = Dy < 0 ? Base - 1 : Base + 1; Ady -= FMath::Abs(Base) * Adx;
        if (X < Limit) Out[X] = Table[FMath::Clamp(Y, 0, 255)];
        for (X = X0 + 1; X < X1 && X < Limit; ++X) { Err += Ady; if (Err >= Adx) { Err -= Adx; Y += Sy; } else Y += Base; Out[X] = Table[FMath::Clamp(Y, 0, 255)]; }
    }
    // returns false = channel unused in this packet
    bool DecodeFloor(FBits& B, const FFloor1& F, int32 Half, TArray<float>& Out)
    {
        if (!B.Read(1)) return false;
        static const int32 Ranges[4] = { 256, 128, 86, 64 };
        const int32 Range = Ranges[F.Multiplier - 1];
        TArray<int32> Y; Y.Init(0, F.Values);
        Y[0] = int32(B.Read(ILog(Range - 1))); Y[1] = int32(B.Read(ILog(Range - 1)));
        int32 Off = 2;
        for (int32 I = 0; I < F.Partitions; ++I)
        {
            const int32 Cl = F.PartClass[I], Cdim = F.ClassDim[Cl], Cbits = F.ClassSub[Cl], Csub = (1 << Cbits) - 1;
            int32 Cval = Cbits ? Books[F.ClassMaster[Cl]].Decode(B) : 0;
            for (int32 J = 0; J < Cdim; ++J)
            {
                const int32 Book = F.SubBooks[Cl][Cval & Csub]; Cval >>= Cbits;
                Y[Off + J] = Book >= 0 ? Books[Book].Decode(B) : 0;
            }
            Off += Cdim;
        }
        if (B.bEof) return false;
        TArray<int32> Fy; Fy.Init(0, F.Values); TArray<bool> Step2; Step2.Init(false, F.Values);
        Step2[0] = Step2[1] = true; Fy[0] = Y[0]; Fy[1] = Y[1];
        for (int32 I = 2; I < F.Values; ++I)
        {
            const int32 Lo = F.Low[I], Hi = F.High[I];
            const int32 Pred = RenderPoint(F.X[Lo], Fy[Lo], F.X[Hi], Fy[Hi], F.X[I]);
            const int32 Val = Y[I], HighRoom = Range - Pred, LowRoom = Pred;
            const int32 Room = (HighRoom < LowRoom ? HighRoom : LowRoom) * 2;
            if (Val)
            {
                Step2[Lo] = Step2[Hi] = Step2[I] = true;
                if (Val >= Room) Fy[I] = HighRoom > LowRoom ? Val - LowRoom + Pred : Pred - Val + HighRoom - 1;
                else Fy[I] = (Val & 1) ? Pred - ((Val + 1) >> 1) : Pred + (Val >> 1);
            }
            else { Step2[I] = false; Fy[I] = Pred; }
        }
        Out.Init(0.f, Half);
        int32 Hx = 0, Lx = 0, Ly = Fy[F.Order[0]] * F.Multiplier, Hy = Ly;
        for (int32 J = 1; J < F.Values; ++J)
        {
            const int32 I = F.Order[J];
            if (!Step2[I]) continue;
            Hy = Fy[I] * F.Multiplier; Hx = F.X[I];
            if (Hx > Lx) RenderLine(Lx, Ly, Hx, Hy, Out, Half);
            Lx = Hx; Ly = Hy;
        }
        if (Hx < Half) RenderLine(Hx, Hy, Half, Hy, Out, Half);
        return true;
    }

    // Residue decode for the channels of one submap. Vectors[i] get the residue added in; DoNot[i] = channel has no residue in this packet.
    bool DecodeResidue(FBits& B, const FResidue& R, TArray<TArray<float>*>& Vec, const TArray<bool>& DoNot, int32 Half)
    {
        const int32 Ch = Vec.Num();
        int32 ActualSize = Half; TArray<float> Joint;
        const bool bType2 = R.Type == 2;
        int32 NVec = Ch;
        if (bType2) { ActualSize = Half * Ch; Joint.Init(0.f, ActualSize); NVec = 1; }
        bool bAllSkip = true; for (int32 I = 0; I < Ch; ++I) if (!DoNot[I]) bAllSkip = false;
        if (bAllSkip) return true;
        const FBook& Cb = Books[R.ClassBook];
        const int32 Begin = FMath::Min(R.Begin, ActualSize), End = FMath::Min(R.End, ActualSize);
        const int32 ToRead = End - Begin, PartsToRead = ToRead / R.PartSize;
        if (ToRead <= 0) return true;
        const int32 ClassWords = Cb.Dim; if (ClassWords < 1) return false;
        TArray<TArray<int32>> Cls; Cls.SetNum(NVec); for (int32 J = 0; J < NVec; ++J) Cls[J].Init(0, PartsToRead + ClassWords);
        for (int32 Pass = 0; Pass < 8; ++Pass)
        {
            int32 Part = 0;
            while (Part < PartsToRead)
            {
                if (Pass == 0)
                    for (int32 J = 0; J < NVec; ++J)
                    {
                        if (!bType2 && DoNot[J]) continue;
                        int32 Temp = Cb.Decode(B); if (Temp < 0) return false;
                        for (int32 I = ClassWords - 1; I >= 0; --I) { Cls[J][Part + I] = Temp % R.Classes; Temp /= R.Classes; }
                    }
                for (int32 I = 0; I < ClassWords && Part < PartsToRead; ++I, ++Part)
                    for (int32 J = 0; J < NVec; ++J)
                    {
                        if (!bType2 && DoNot[J]) continue;
                        const int32 Book = R.Books[Cls[J][Part]][Pass];
                        if (Book < 0) continue;
                        const FBook& Vb = Books[Book]; if (Vb.Vec.IsEmpty() || Vb.Dim < 1) return false;
                        const int32 Offset = Begin + Part * R.PartSize;
                        float* Dst = bType2 ? Joint.GetData() : Vec[J]->GetData();
                        if (R.Type == 0)
                        {
                            const int32 Step = R.PartSize / Vb.Dim;
                            for (int32 K = 0; K < Step; ++K)
                            {
                                const int32 E = Vb.Decode(B); if (E < 0) return false;
                                for (int32 D = 0; D < Vb.Dim; ++D) if (Offset + K + D * Step < ActualSize) Dst[Offset + K + D * Step] += Vb.Vec[E * Vb.Dim + D];
                            }
                        }
                        else
                        {
                            for (int32 K = 0; K < R.PartSize; K += Vb.Dim)
                            {
                                const int32 E = Vb.Decode(B); if (E < 0) return false;
                                for (int32 D = 0; D < Vb.Dim; ++D) if (Offset + K + D < ActualSize) Dst[Offset + K + D] += Vb.Vec[E * Vb.Dim + D];
                            }
                        }
                    }
            }
        }
        if (bType2) for (int32 I = 0; I < Half; ++I) for (int32 C = 0; C < Ch; ++C) (*Vec[C])[I] += Joint[I * Ch + C];
        return true;
    }

    // ---- inverse MDCT (DCT-IV through a half size complex FFT; checked against the direct sum)
    static void Fft(TArray<double>& Re, TArray<double>& Im)
    {
        const int32 N = Re.Num();
        for (int32 I = 1, J = 0; I < N; ++I) { int32 Bit = N >> 1; for (; J & Bit; Bit >>= 1) J ^= Bit; J ^= Bit; if (I < J) { Swap(Re[I], Re[J]); Swap(Im[I], Im[J]); } }
        for (int32 Len = 2; Len <= N; Len <<= 1)
        {
            const double Ang = -2.0 * PI / Len; const double Wr = FMath::Cos(Ang), Wi = FMath::Sin(Ang);
            for (int32 I = 0; I < N; I += Len)
            {
                double Cr = 1, Ci = 0;
                for (int32 K = 0; K < Len / 2; ++K)
                {
                    const int32 A = I + K, Bx = I + K + Len / 2;
                    const double Tr = Re[Bx] * Cr - Im[Bx] * Ci, Ti = Re[Bx] * Ci + Im[Bx] * Cr;
                    Re[Bx] = Re[A] - Tr; Im[Bx] = Im[A] - Ti; Re[A] += Tr; Im[A] += Ti;
                    const double Nr = Cr * Wr - Ci * Wi; Ci = Cr * Wi + Ci * Wr; Cr = Nr;
                }
            }
        }
    }
    static void Imdct(const TArray<float>& X, TArray<float>& Y, float Scale)   // X: M coefficients, Y: 2M samples
    {
        const int32 M = X.Num();
        TArray<double> Re, Im; Re.SetNumUninitialized(M / 2); Im.SetNumUninitialized(M / 2);
        for (int32 N = 0; N < M / 2; ++N)
        {
            const double A = -PI * (N + 0.125) / M, Cr = FMath::Cos(A), Ci = FMath::Sin(A);
            const double Zr = X[2 * N], Zi = X[M - 1 - 2 * N];
            Re[N] = Zr * Cr - Zi * Ci; Im[N] = Zr * Ci + Zi * Cr;
        }
        Fft(Re, Im);
        TArray<float> U; U.SetNumUninitialized(M);
        for (int32 K = 0; K < M / 2; ++K)
        {
            const double A = -PI * (K + 0.125) / M, Cr = FMath::Cos(A), Ci = FMath::Sin(A);
            const double Cre = Re[K] * Cr - Im[K] * Ci, Cim = Re[K] * Ci + Im[K] * Cr;
            U[2 * K] = float(Cre); U[M - 1 - 2 * K] = float(-Cim);
        }
        Y.SetNumUninitialized(2 * M);
        for (int32 N = 0; N < M / 2; ++N) Y[N] = U[N + M / 2] * Scale;
        for (int32 N = M / 2; N < 3 * M / 2; ++N) Y[N] = -U[3 * M / 2 - 1 - N] * Scale;
        for (int32 N = 3 * M / 2; N < 2 * M; ++N) Y[N] = -U[N - 3 * M / 2] * Scale;
    }

    TArray<float> Slope[2];       // rising slope of the short (0) and long (1) block
    void MakeSlopes()
    {
        for (int32 K = 0; K < 2; ++K)
        {
            const int32 L = Block[K] / 2; Slope[K].SetNum(L);
            for (int32 I = 0; I < L; ++I) { const double S = FMath::Sin(0.5 * PI * (I + 0.5) / L); Slope[K][I] = float(FMath::Sin(0.5 * PI * S * S)); }
        }
    }
    // Decodes the audio packets. Out gets interleaved samples.
    bool Run(const TArray<TArray<uint8>>& Packets, int32 FirstAudio, int64 GranuleLimit, FNvPcm& Out)
    {
        MakeSlopes();
        TArray<TArray<float>> Acc; Acc.SetNum(Channels);
        int64 Start = 0, PrevN = 0; int64 C0 = 0, CLast = 0; bool bFirst = true;
        int32 PrevFlag = 0;
        for (int32 PIdx = FirstAudio; PIdx < Packets.Num(); ++PIdx)
        {
            const TArray<uint8>& P = Packets[PIdx];
            FBits B; B.D = P.GetData(); B.N = P.Num();
            if (B.Read(1) != 0) continue;                                      // not an audio packet
            const int32 Mode = int32(B.Read(ILog(uint32(Modes.Num() - 1))));
            if (Mode >= Modes.Num()) { Error = TEXT("bad mode number"); return false; }
            const FMode& Md = Modes[Mode]; const int32 N = Block[Md.BlockFlag], Half = N / 2;
            int32 PrevW = 1, NextW = 1;
            if (Md.BlockFlag) { PrevW = int32(B.Read(1)); NextW = int32(B.Read(1)); }
            const FMapping& Mp = Mappings[Md.Mapping];
            TArray<TArray<float>> Floor; Floor.SetNum(Channels); TArray<bool> NoRes; NoRes.Init(true, Channels);
            for (int32 C = 0; C < Channels; ++C)
            {
                const int32 Sub = Mp.Mux[C];
                if (Mp.SubFloor[Sub] >= Floors.Num()) { Error = TEXT("floor number out of range"); return false; }
                NoRes[C] = !DecodeFloor(B, Floors[Mp.SubFloor[Sub]], Half, Floor[C]);
                if (NoRes[C]) Floor[C].Init(0.f, Half);
            }
            for (int32 S = 0; S < Mp.CoupleMag.Num(); ++S) if (!NoRes[Mp.CoupleMag[S]] || !NoRes[Mp.CoupleAng[S]]) { NoRes[Mp.CoupleMag[S]] = false; NoRes[Mp.CoupleAng[S]] = false; }
            TArray<TArray<float>> Res; Res.SetNum(Channels); for (int32 C = 0; C < Channels; ++C) Res[C].Init(0.f, Half);
            bool bOk = true;
            for (int32 S = 0; S < Mp.Submaps && bOk; ++S)
            {
                TArray<TArray<float>*> V; TArray<bool> Dnd;
                for (int32 C = 0; C < Channels; ++C) if (Mp.Mux[C] == S) { V.Add(&Res[C]); Dnd.Add(NoRes[C]); }
                if (V.Num()) bOk = DecodeResidue(B, Residues[Mp.SubResidue[S]], V, Dnd, Half);
            }
            if (!bOk && B.bEof && PIdx == Packets.Num() - 1) break;               // a cut last packet
            if (!bOk) { Error = TEXT("residue decode failed"); return false; }
            for (int32 S = Mp.CoupleMag.Num() - 1; S >= 0; --S)
            {
                TArray<float>& M = Res[Mp.CoupleMag[S]]; TArray<float>& A = Res[Mp.CoupleAng[S]];
                for (int32 J = 0; J < Half; ++J)
                {
                    const float m = M[J], a = A[J]; float nm, na;
                    if (m > 0) { if (a > 0) { nm = m; na = m - a; } else { na = m; nm = m + a; } }
                    else { if (a > 0) { nm = m; na = m + a; } else { na = m; nm = m - a; } }
                    M[J] = nm; A[J] = na;
                }
            }
            // window
            int32 LStart = 0, LEnd = Half, LSlope = Md.BlockFlag, RStart = Half, REnd = N, RSlope = Md.BlockFlag;
            if (Md.BlockFlag && !PrevW) { LStart = N / 4 - Block[0] / 4; LEnd = LStart + Block[0] / 2; LSlope = 0; }
            if (Md.BlockFlag && !NextW) { RStart = 3 * N / 4 - Block[0] / 4; REnd = RStart + Block[0] / 2; RSlope = 0; }
            (void)PrevFlag;
            int64 St = bFirst ? int64(Block[1]) : Start + 3 * PrevN / 4 - N / 4;   // shifted by the long block size: a long block after a short one starts before the short one
            if (St < 0) { Error = TEXT("block position went negative"); return false; }
            for (int32 C = 0; C < Channels; ++C)
            {
                for (int32 J = 0; J < Half; ++J) Res[C][J] *= Floor[C][J];
                TArray<float> Y; Imdct(Res[C], Y, ImdctScale);
                for (int32 I = 0; I < N; ++I)
                {
                    float W;
                    if (I < LStart) W = 0.f; else if (I < LEnd) W = Slope[LSlope][I - LStart]; else if (I < RStart) W = 1.f;
                    else if (I < REnd) W = Slope[RSlope][REnd - 1 - I]; else W = 0.f;
                    Y[I] *= W;
                }
                if (Acc[C].Num() < St + N) Acc[C].SetNumZeroed(int32(St + N));
                for (int32 I = 0; I < N; ++I) Acc[C][int32(St + I)] += Y[I];
            }
            if (bFirst) { C0 = St + N / 2; bFirst = false; }
            Start = St; PrevN = N; CLast = St + N / 2; PrevFlag = Md.BlockFlag;
        }
        if (bFirst) { Error = TEXT("no audio packets"); return false; }
        int64 Frames = CLast - C0;
        if (GranuleLimit > 0 && GranuleLimit < Frames) Frames = GranuleLimit;
        if (Frames <= 0) { Error = TEXT("no audio samples"); return false; }
        Out.Channels = Channels; Out.Rate = Rate; Out.Format = TEXT("vorbis");
        Out.Samples.SetNumUninitialized(int32(Frames * Channels));
        for (int64 F = 0; F < Frames; ++F) for (int32 C = 0; C < Channels; ++C) Out.Samples[int32(F * Channels + C)] = Clamp16(int32(FMath::RoundToInt(Acc[C][int32(C0 + F)] * 32768.f)));
        return true;
    }
    float ImdctScale = 1.0f;
};
}   // namespace

bool NvDecodeOgg(const TArray<uint8>& B, FNvPcm& Out, FString& Err)
{
    Out = FNvPcm(); Err.Empty();
    TArray<TArray<uint8>> Packets; TArray<uint8> Cur; int64 LastGranule = -1;
    for (int64 P = 0; P + 27 <= B.Num();)
    {
        if (FMemory::Memcmp(&B[P], "OggS", 4)) { Err = TEXT("ogg page sync lost"); return false; }
        const int32 NSeg = B[P + 26]; if (P + 27 + NSeg > B.Num()) break;
        int64 Data = P + 27 + NSeg; int64 Granule; FMemory::Memcpy(&Granule, &B[P + 6], 8);
        for (int32 S = 0; S < NSeg; ++S)
        {
            const int32 L = B[P + 27 + S]; if (Data + L > B.Num()) { Err = TEXT("ogg page is cut"); return false; }
            Cur.Append(&B[Data], L); Data += L;
            if (L < 255) { Packets.Add(MoveTemp(Cur)); Cur.Reset(); }
        }
        if (Granule >= 0) LastGranule = Granule;
        P = Data;
    }
    if (Packets.Num() < 4) { Err = TEXT("ogg has fewer than 4 packets"); return false; }
    FVorbis V;
    if (!V.ReadIdent(Packets[0]) || !V.ReadSetup(Packets[2])) { Err = V.Error; return false; }
    if (!V.Run(Packets, 3, LastGranule, Out)) { Err = V.Error; return false; }
    return true;
}

// MPEG audio: header of the first frame (and a Xing/Info frame count) for rate, channels and length. Nothing is decoded.
bool NvProbeMp3(const TArray<uint8>& B, int32& Rate, int32& Channels, double& Seconds, FString& Err)
{
    int64 P = 0;
    if (B.Num() > 10 && !FMemory::Memcmp(B.GetData(), "ID3", 3)) P = 10 + ((int64(B[6] & 0x7f) << 21) | (int64(B[7] & 0x7f) << 14) | (int64(B[8] & 0x7f) << 7) | int64(B[9] & 0x7f));
    static const int32 Br1[15] = { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320 };     // MPEG1 layer III
    static const int32 Br2[15] = { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 };         // MPEG2/2.5 layer III
    static const int32 Sr[3] = { 44100, 48000, 32000 };
    for (; P + 4 < B.Num() && P < 1 << 20; ++P)
    {
        if (B[P] != 0xFF || (B[P + 1] & 0xE0) != 0xE0) continue;
        const int32 Ver = (B[P + 1] >> 3) & 3, Layer = (B[P + 1] >> 1) & 3, BrIdx = B[P + 2] >> 4, SrIdx = (B[P + 2] >> 2) & 3;
        if (Ver == 1 || Layer != 1 || BrIdx == 0 || BrIdx == 15 || SrIdx == 3) continue;
        const bool bV1 = Ver == 3; Rate = Sr[SrIdx] >> (bV1 ? 0 : (Ver == 2 ? 1 : 2)); Channels = ((B[P + 3] >> 6) == 3) ? 1 : 2;
        const int32 Kbps = (bV1 ? Br1 : Br2)[BrIdx];
        const int32 Spf = bV1 ? 1152 : 576;
        const int64 Xing = P + 4 + (bV1 ? (Channels == 1 ? 17 : 32) : (Channels == 1 ? 9 : 17));
        if (Xing + 12 < B.Num() && (!FMemory::Memcmp(&B[Xing], "Xing", 4) || !FMemory::Memcmp(&B[Xing], "Info", 4)) && (B[Xing + 7] & 1))
        { const uint32 Frames = (uint32(B[Xing + 8]) << 24) | (uint32(B[Xing + 9]) << 16) | (uint32(B[Xing + 10]) << 8) | B[Xing + 11]; Seconds = double(Frames) * Spf / Rate; return true; }
        Seconds = double(B.Num() - P) * 8.0 / (Kbps * 1000.0);
        return true;
    }
    Err = TEXT("no MPEG audio frame found");
    return false;
}

bool NvDecodeAudio(const TArray<uint8>& Bytes, const FString& Name, FNvPcm& Out, FString& Err)
{
    const FString Ext = FPaths::GetExtension(Name).ToLower();
    if (Ext == TEXT("wav")) return NvDecodeWav(Bytes, Out, Err);
    if (Ext == TEXT("ogg")) return NvDecodeOgg(Bytes, Out, Err);
    if (Ext == TEXT("mp3")) { Err = TEXT("mp3 is not decoded (no MP3 decoder in UE and none written here)"); return false; }
    Err = TEXT("unknown audio type ") + Ext; return false;
}

namespace { TMap<FString, TSharedPtr<FNvPcm>> GAudioCache; TArray<FString> GAudioOrder; int64 GAudioBytes = 0; }   // game thread only
static FString AudioKey(const FString& Path) { return Path.ToLower().Replace(TEXT("\\"), TEXT("/")); }
void NvCacheAudio(const FString& Path, const TSharedPtr<FNvPcm>& Pcm)
{
    const FString Key = AudioKey(Path); if (!Pcm || GAudioCache.Contains(Key)) return;
    GAudioBytes += int64(Pcm->Samples.Num()) * 2; GAudioCache.Add(Key, Pcm); GAudioOrder.Add(Key);
    while (GAudioBytes > 96 * 1024 * 1024 && GAudioOrder.Num() > 1) { const FString Old = GAudioOrder[0]; GAudioOrder.RemoveAt(0); if (TSharedPtr<FNvPcm>* O = GAudioCache.Find(Old)) { GAudioBytes -= int64((*O)->Samples.Num()) * 2; GAudioCache.Remove(Old); } }
}
TSharedPtr<FNvPcm> NvLoadAudio(UNvGameReader& Reader, const FString& Path, FString& Err, bool bCachedOnly)
{
    const FString Key = AudioKey(Path);
    if (TSharedPtr<FNvPcm>* P = GAudioCache.Find(Key)) return *P;
    if (bCachedOnly) return nullptr;
    TArray<uint8> Raw; if (!Reader.ReadAsset(Key, Raw, Err)) return nullptr;
    TSharedPtr<FNvPcm> Pcm = MakeShared<FNvPcm>();
    if (!NvDecodeAudio(Raw, Key, *Pcm, Err)) return nullptr;
    NvCacheAudio(Key, Pcm);
    return Pcm;
}
TSharedPtr<FNvPcm> NvLoadAudio(UNvGameReader& Reader, const FString& Path, FString& Err) { return NvLoadAudio(Reader, Path, Err, false); }

// ================================================================================================================================
// SOUN
// ================================================================================================================================
// What the game's code does with a SOUN (ApplySoundFormToGameSound 0x0082d400, GetSoundPathAndFlags 0x0082d150, GetFlagMask 0x005e39b0, TESSound::Load 0x005e3160):
//   distances  SetMinMax(min byte * 5, max byte * 100) game units; a 0 byte means 14 (min) / 60 (max)
//   static attenuation  SetStaticAttenuation(unsigned short): hundredths of a decibel (the audio code uses the same unit: SetAttenuation1c(10000) mutes,
//                       SetAttenuation20(fDialogueFadeDecibels * 100))
//   attenuation curve   SetAttenuationCurve(5 points, each clamped to 100); default (100, 50, 20, 5, 0); the legacy (100, 75, 50, 25, 0) is replaced by it (Load)
//   reverb attenuation  GNAM, default 80;  priority  HNAM & 0xFF, default 128
//   time window         SetTimeConstraints(second SNDD byte, first SNDD byte) only when either is non-zero
//   flags               0x01 random frequency shift: handle flag 0x40, and the "frequency adjustment" byte (as unsigned) is the variance in percent
//                       (BSAudioManager play message: frequency = base + random(0, 2v) - v, v = percent / 100; frequency is a ratio, message 19 sets it as value / 1000);
//                       the adjustment byte has no other use. 0x10 loop, 0x200 / 0x400 envelope (GetFlagMask). 0x40 2D (else 3D). 0x800 "2D radius" (handle flag
//                       0x8000000). 0x1000 / 0x2000 set the caller's flags 1 / 2 (names mute when submerged / start at random position are xEdit's).
// NOT readable: the shape of the five curve points between the minimum and maximum distance (they go to a virtual of the sound instance), the use of the
// flags 0x02 play at random, 0x04 environment ignored, 0x08 random location, 0x20 menu sound, 0x80 360 LFE, 0x100 dialogue sound, and any reader of RNAM
// "random chance" (TESSound::m_cSoundFlag): all registered below and NOT applied.
static FNvUnproven U_SounCurve(TEXT("Sound"), TEXT("shape of the SOUN attenuation curve (five points) between the minimum and maximum distance"),
    TEXT("searched: bsaudiomanager*.cpp SetAttenuationCurve (points only clamped to 100 and forwarded to the sound instance's virtual v60), bsgamesound.cpp, falloutaudio.cpp; web: GECK / CK wiki pages say five points but not their spacing or dB. Not applied: the player falls off linearly between the game's minimum and maximum distance (UE side)"));
static FNvUnproven U_SounFlags(TEXT("Sound"), TEXT("SOUN flags play at random 0x02, environment ignored 0x04, random location 0x08, menu sound 0x20, 360 LFE 0x80, dialogue sound 0x100, and RNAM random chance"),
    TEXT("searched: tessound.cpp, blk_00820000_od.cpp (ApplySoundFormToGameSound, GetSoundPathAndFlags), blk_005e0000_od.cpp (GetFlagMask), falloutaudio.cpp, bsaudiomanager*.cpp; no code tests these bits, nothing reads TESSound::m_cSoundFlag. Not applied"));
bool NvReadSoundDef(UNvGameReader& Reader, int64 Id, FNvSoundDef& D, FString& Err)
{
    D = FNvSoundDef();
    FNvRecord R; FSoundForm S;
    if (!Reader.ReadRecord(Id, R, Err) || R.Signature != TEXT("SOUN") || !NvReadSound(Reader, R, S, Err)) { if (Err.IsEmpty()) Err = TEXT("not a SOUN"); return false; }
    D.Id = Id; D.EditorId = R.EditorId;
    FString F = S.FileName.Replace(TEXT("\\"), TEXT("/")).ToLower();
    F.RemoveFromStart(TEXT("/")); F.RemoveFromStart(TEXT("data/")); if (!F.StartsWith(TEXT("sound/"))) F = TEXT("sound/") + F;
    D.File = F; D.bFolder = F.EndsWith(TEXT("/"));
    D.Flags = S.Flags;
    D.bLoop = (S.Flags & 0x10) != 0; D.bEnvelope = (S.Flags & 0x600) != 0; D.bRandomFrequency = (S.Flags & 0x01) != 0; D.b2D = (S.Flags & 0x40) != 0;
    D.b2DRadius = (S.Flags & 0x800) != 0; D.bMuteSubmerged = (S.Flags & 0x1000) != 0; D.bStartRandomPosition = (S.Flags & 0x2000) != 0;
    // the reader stores the bytes already multiplied (min * 5, max * 100); a zero byte means the game's 14 / 60 (0x0082d400)
    D.MinDistanceCm = (S.MinAttenuationDistance ? float(S.MinAttenuationDistance) : 14.f * 5.f) * float(NvUnitCm);
    D.MaxDistanceCm = (S.MaxAttenuationDistance ? float(S.MaxAttenuationDistance) : 60.f * 100.f) * float(NvUnitCm);
    D.StaticAttenuationDb = float(uint16(S.StaticAttenuationCdB)) / 100.f;
    D.FrequencyVariance = D.bRandomFrequency ? float(uint8(S.FrequencyAdjust)) / 100.f : 0.f;
    static const int16 DefaultCurve[5] = { 100, 50, 20, 5, 0 }, LegacyCurve[5] = { 100, 75, 50, 25, 0 };
    bool bLegacy = S.HasCurve; for (int32 I = 0; I < 5; ++I) { D.CurvePoints[I] = S.HasCurve ? S.AttenuationCurve[I] : DefaultCurve[I]; if (S.AttenuationCurve[I] != LegacyCurve[I]) bLegacy = false; }
    for (int32 I = 0; I < 5; ++I) { if (bLegacy) D.CurvePoints[I] = DefaultCurve[I]; D.CurvePoints[I] = FMath::Clamp<int16>(D.CurvePoints[I], 0, 100); }
    D.ReverbAttenuation = S.HasReverb ? S.ReverbAttenuation : 80;
    D.Priority = uint8(S.HasPriority ? S.Priority & 0xFF : 128);
    D.StartHour = float(S.StartTime) * 0.09375f; D.EndHour = float(S.StopTime) * 0.09375f;   // second byte = start, first byte = end (GetHighByteOfField4E / GetEndTime_0082d700)
    return true;
}

// @fnv 0x005e3630 FindDialogueFile: ogg list first, else wav; random, never the one picked last time for this folder.
FString NvPickSoundFile(UNvGameReader& Reader, const FNvSoundDef& D, FRandomStream& Rng)
{
    if (!D.bFolder) return D.File;
    static TMap<FString, int32> Last;
    TArray<FString> Ogg, Wav;
    for (const FString& A : Reader.ListAssets(D.File))
    {
        if (A.Mid(D.File.Len()).Contains(TEXT("/"))) continue;
        if (A.EndsWith(TEXT(".ogg"))) Ogg.Add(A); else if (A.EndsWith(TEXT(".wav"))) Wav.Add(A);
    }
    const TArray<FString>& L = Ogg.Num() ? Ogg : Wav;
    if (L.IsEmpty()) return FString();
    int32 Pick = Rng.RandRange(0, L.Num() - 1);
    if (L.Num() > 1) { if (const int32* Old = Last.Find(D.File)) while (Pick == *Old) Pick = Rng.RandRange(0, L.Num() - 1); Last.Add(D.File, Pick); }
    return L[Pick];
}

// ================================================================================================================================
// Music and ambient
// ================================================================================================================================
int64 NvFindExteriorCell(UNvGameReader& Reader, int64 WorldId, int32 GX, int32 GY)
{
    FString E;
    for (int64 Id : Reader.ListWorldCells(WorldId))
    {
        FNvRecord R; FCell C;
        if (Reader.ReadRecord(Id, R, E) && NvReadCell(Reader, R, C, E) && C.HasGrid && C.GridX == GX && C.GridY == GY) return Id;
    }
    return 0;
}

// Regions that cover a point of a worldspace: REGN area polygons (RPLI/RPLD, game units), even-odd rule.
static void RegionsAt(UNvGameReader& Reader, int64 World, double X, double Y, TArray<FRegion>& Out)
{
    static TMap<const UNvGameReader*, TPair<int32, TArray<FRegion>>> All;
    TPair<int32, TArray<FRegion>>& C = All.FindOrAdd(&Reader);
    if (C.Key != Reader.Generation)
    {
        C.Key = Reader.Generation; C.Value.Reset();
        for (int64 Id : Reader.ListRecords(TEXT("REGN")))
        {
            FNvRecord R; FRegion Reg; FString E;
            if (Reader.ReadRecord(Id, R, E) && NvReadRegion(Reader, R, Reg, E)) C.Value.Add(Reg);
        }
    }
    for (const FRegion& Reg : C.Value)
    {
        if (Reg.Worldspace != World && Reg.Worldspace != 0) continue;     // no WNAM = valid in every worldspace
        bool bIn = false;
        for (const FRegion::FArea& A : Reg.Areas)
        {
            bool b = false; const int32 N = A.Points.Num();
            for (int32 I = 0, J = N - 1; I < N; J = I++)
                if ((A.Points[I].Y > Y) != (A.Points[J].Y > Y) && X < (A.Points[J].X - A.Points[I].X) * (Y - A.Points[I].Y) / (A.Points[J].Y - A.Points[I].Y) + A.Points[I].X) b = !b;
            if (b) { bIn = true; break; }
        }
        if (bIn) Out.Add(Reg);
    }
}

// The regions of a cell: its own XCLR list, plus for an exterior cell every region whose area holds the cell's middle.
static void CellRegions(UNvGameReader& Reader, int64 CellId, FCell& Cell, TArray<FRegion>& Regions, int64& World)
{
    FNvRecord R; FString E; World = 0;
    if (!Reader.ReadRecord(CellId, R, E) || !NvReadCell(Reader, R, Cell, E)) return;
    World = R.WorldId;
    for (int64 Rid : Cell.Regions)
    {
        FNvRecord RR; FRegion Reg;
        if (Reader.ReadRecord(Rid, RR, E) && NvReadRegion(Reader, RR, Reg, E)) Regions.Add(Reg);
    }
    if (!Cell.IsInterior() && Cell.HasGrid && World) RegionsAt(Reader, World, (Cell.GridX + 0.5) * 4096.0, (Cell.GridY + 0.5) * 4096.0, Regions);
}

// ---- music files: the .mp3 files of Data\Music (loose) and any archive, indexed once per reader generation (lower case, "music/..." paths).
static bool MusicFileExists(UNvGameReader& Reader, const FString& RelativePath)
{
    struct FIndex { int32 Generation = -1; TSet<FString> Names; };
    static TMap<const UNvGameReader*, FIndex> All;
    FIndex& X = All.FindOrAdd(&Reader);
    if (X.Generation != Reader.Generation) { X.Generation = Reader.Generation; X.Names.Reset(); for (const FString& N : Reader.ListAssets(TEXT("music/"))) X.Names.Add(N); }
    return X.Names.Contains(RelativePath.Replace(TEXT("\\"), TEXT("/")).ToLower());
}

static FNvUnproven U_MusicDecode(TEXT("Sound"), TEXT("music cannot be decoded (mp3)"),
    TEXT("searched: UE 5.9 public audio modules (no mp3 decoder) and the project (no library may be added); the music data (media sets, folders, files) is selected and reported, nothing plays"));
static FNvUnproven U_MediaUpdate(TEXT("Sound"), TEXT("MediaSet::Update / MediaLocationController::Update state machine (layer cross-fades, minimum time on, retrigger, incidental day / night timings) and the choice of the player's nearest audio marker"),
    TEXT("searched: mediaset.cpp 0x00597a60 / 0x00598550, medialocationcontroller.cpp 0x00595600 (readable but not ported: they need the audio clock, the perceived-actor list and faction reactions), playercharacter.cpp / character.cpp / tesobjectcell.cpp 0x0054b8c0 (the code that sets the player's music marker reference has no readable body). The sets the data names are listed; which one plays now is not decided"));
static FNvUnproven U_AutoMusicType(TEXT("Sound"), TEXT("automatic use of a cell's XCMO music type, a region's RDMO music and a worldspace's ZNAM music"),
    TEXT("searched: tesobjectcell*.cpp, extradatalist*.cpp (XCMO is stored as extra data and never read back), tesregiondatasound.cpp (RDMO is only saved), tesworldspace*.cpp (ZNAM stored), falloutaudiomedia.cpp UpdateMediaLocation 0x0082fb70. The only code that plays a MUSC is the script command at tesscriptfunctions.cpp 0x005c24b0 -> PlayMusicType 0x00830010; nothing selects those three by itself, so they are reported as data only"));

bool NvReadMediaSet(UNvGameReader& Reader, int64 Id, FNvMediaSet& Out)
{
    Out = FNvMediaSet(); Out.Id = Id;
    FNvRecord R; FString E;
    if (!Id || !Reader.ReadRecord(Id, R, E) || R.Signature != TEXT("MSET")) return false;
    Out.Edid = R.EditorId;
    auto Str = [&](const TCHAR* Sig) { for (const FNvField& F : R.Fields) if (F.Signature == Sig) { FString S = FString(UTF8_TO_TCHAR(reinterpret_cast<const char*>(F.Bytes.GetData()))); return S; } return FString(); };
    auto Flt = [&](const TCHAR* Sig) { for (const FNvField& F : R.Fields) if (F.Signature == Sig && F.Bytes.Num() >= 4) { float V; FMemory::Memcpy(&V, F.Bytes.GetData(), 4); return V; } return 0.f; };
    for (const FNvField& F : R.Fields) if (F.Signature == TEXT("NAM1") && F.Bytes.Num() >= 4) { int32 V; FMemory::Memcpy(&V, F.Bytes.GetData(), 4); Out.Type = V; }
    static const TCHAR* const TypeName[4] = { TEXT("battle"), TEXT("location"), TEXT("dungeon"), TEXT("incidental") };   // xEdit wbDefinitionsFNV.pas MSET NAM1
    Out.TypeName = Out.Type >= 0 && Out.Type < 4 ? TypeName[Out.Type] : TEXT("none");
    // file slots NAM2..NAM7 and their dB NAM8, NAM9, NAM0, ANAM, BNAM, CNAM; labels by set type (xEdit field names)
    static const TCHAR* const Sig[6] = { TEXT("NAM2"), TEXT("NAM3"), TEXT("NAM4"), TEXT("NAM5"), TEXT("NAM6"), TEXT("NAM7") };
    static const TCHAR* const DbSig[6] = { TEXT("NAM8"), TEXT("NAM9"), TEXT("NAM0"), TEXT("ANAM"), TEXT("BNAM"), TEXT("CNAM") };
    static const TCHAR* const Label[4][6] = { { TEXT("loop"), TEXT(""), TEXT(""), TEXT(""), TEXT(""), TEXT("") }, { TEXT("day outer"), TEXT("day middle"), TEXT("day inner"), TEXT("night outer"), TEXT("night middle"), TEXT("night inner") }, { TEXT("battle"), TEXT("explore"), TEXT("suspense"), TEXT(""), TEXT(""), TEXT("") }, { TEXT(""), TEXT(""), TEXT(""), TEXT(""), TEXT(""), TEXT("") } };
    for (int32 I = 0; I < 6; ++I)
    {
        FString P = Str(Sig[I]); if (P.IsEmpty()) continue;
        FNvMediaSet::FFile& F = Out.Files.AddDefaulted_GetRef();
        F.Label = Out.Type >= 0 && Out.Type < 4 && *Label[Out.Type][I] ? Label[Out.Type][I] : Sig[I];
        F.Path = TEXT("music/") + P.Replace(TEXT("\\"), TEXT("/")).ToLower(); F.Db = Flt(DbSig[I]); F.bExists = MusicFileExists(Reader, F.Path);
    }
    return true;
}

// The region sound data of every region that covers the cell (RDAT type 7: RDMO music, RDSI incidental set, RDSB battle sets).
void NvPickMusic(UNvGameReader& Reader, int64 CellId, FNvMusicPick& Out)
{
    Out = FNvMusicPick(); Out.CellId = CellId;
    FCell Cell; TArray<FRegion> Regions; int64 World = 0;
    CellRegions(Reader, CellId, Cell, Regions, World);
    Out.CellMusic = Cell.Music; Out.AcousticSpace = Cell.AcousticSpace;
    int32 SetsFound = 0;
    for (const FRegion& Reg : Regions)
        for (const FRegionEntry& En : Reg.Entries)
        {
            if (!En.Music && !En.IncidentalMediaSet && En.BattleMediaSets.IsEmpty()) continue;
            FNvMusicPick::FRegionSets& S = Out.Regions.AddDefaulted_GetRef(); S.Region = Reg.FormId; S.Edid = Reg.EditorId; S.Priority = En.Priority; S.Music = En.Music;
            if (En.IncidentalMediaSet && NvReadMediaSet(Reader, En.IncidentalMediaSet, S.Incidental)) ++SetsFound;
            for (int64 B : En.BattleMediaSets) { FNvMediaSet M; if (NvReadMediaSet(Reader, B, M)) { S.Battle.Add(M); ++SetsFound; } }
        }
    Out.Report = FString::Printf(TEXT("%d region(s) with sound data naming music, %d media sets (explore = incidental, combat = battle), cell XCMO music %08X (data only), acoustic space %08X"), Out.Regions.Num(), SetsFound, uint32(Out.CellMusic), uint32(Out.AcousticSpace));
}

// A MUSC on a script's request. BGSMusicType::InitItem 0x00591410: FNAM gets "Data\Music\" in front unless it ends in a backslash (a folder; then the list
// is BuildFileList 0x005917b0: every .mp3 directly inside "Data\Music\<FNAM>"), a random entry is chosen; GetLooping 0x00830050 = ANAM > 0, GetAttenuation
// 0x00830080 = -ANAM when ANAM > 0, else ANAM (decibels). The body of GetRandomEntry is not readable; "random" is its name and InitItem's pick.
bool NvPlayMusicType(UNvGameReader& Reader, int64 Id, FRandomStream& Rng, FNvMusicTrack& Out)
{
    Out = FNvMusicTrack(); Out.Music = Id;
    FNvRecord MR; FMusicType M; FString E;
    if (!Reader.ReadRecord(Id, MR, E) || !NvReadMusicType(Reader, MR, M, E)) { Out.Report = TEXT("MUSC does not read: ") + E; return false; }
    Out.Edid = MR.EditorId; Out.Folder = M.FileName; Out.bLoop = M.Decibels > 0.f; Out.Decibels = M.Decibels > 0.f ? -M.Decibels : M.Decibels;
    FString F = M.FileName.Replace(TEXT("\\"), TEXT("/")).ToLower(); F.RemoveFromStart(TEXT("/"));
    const FString Prefix = TEXT("music/") + F;
    if (M.FileName.Len() <= 2) { Out.Report = FString::Printf(TEXT("MUSC %s names no file ('%s')"), *Out.Edid, *M.FileName); return false; }
    if (F.EndsWith(TEXT("/")))
    { for (const FString& A : Reader.ListAssets(Prefix)) if (A.EndsWith(TEXT(".mp3")) && !A.Mid(Prefix.Len()).Contains(TEXT("/"))) Out.Candidates.Add(A); }
    else if (MusicFileExists(Reader, Prefix)) Out.Candidates.Add(Prefix);
    if (Out.Candidates.IsEmpty()) { Out.Report = FString::Printf(TEXT("MUSC %s names %s: no .mp3 there"), *Out.Edid, *M.FileName); return false; }
    Out.Track = Out.Candidates[Rng.RandRange(0, Out.Candidates.Num() - 1)];
    TArray<uint8> Raw; FString Err;
    if (Reader.ReadAsset(Out.Track, Raw, Err)) { FString PE; NvProbeMp3(Raw, Out.Rate, Out.Channels, Out.Seconds, PE); }
    Out.Report = FString::Printf(TEXT("MUSC %s '%s': %d track(s), picked %s (%.0f s, %d Hz, %d ch), %s, %.2f dB"), *Out.Edid, *M.FileName, Out.Candidates.Num(), *Out.Track, Out.Seconds, Out.Rate, Out.Channels, Out.bLoop ? TEXT("looping") : TEXT("once"), Out.Decibels);
    return true;
}

TArray<FNvAcousticLoop> NvAcousticLoops(UNvGameReader& Reader, int64 CellId)
{
    TArray<FNvAcousticLoop> Out; FCell Cell; TArray<FRegion> Regions; int64 World = 0; FString E;
    CellRegions(Reader, CellId, Cell, Regions, World);
    FNvRecord R; FAcousticSpace A;
    if (!Cell.AcousticSpace || !Reader.ReadRecord(Cell.AcousticSpace, R, E) || !NvReadAcousticSpace(Reader, R, A, E)) return Out;
    static const TCHAR* const Label[5] = { TEXT("dawn / default"), TEXT("afternoon"), TEXT("dusk"), TEXT("night"), TEXT("walla") };   // xEdit ASPC SNAM order; 0x0082d7c0 picks cases 0..3 by the time of day
    for (int32 I = 0; I < 5; ++I)
    {
        FNvAcousticLoop& L = Out.AddDefaulted_GetRef(); L.Label = Label[I]; L.Sound = A.Sounds[I];
        FNvSoundDef D; FString Err; if (L.Sound && NvReadSoundDef(Reader, L.Sound, D, Err)) { L.Edid = D.EditorId; L.File = D.File; }
    }
    return Out;
}

// SoundPlaybackManager::ProcessPendingSounds 0x0082d7c0, per region sound row: the weather flags must match the current weather (not weighed here), the sound's
// start / end window (only when they differ by at least 0.09375 h) must hold the hour, a looping sound (GetPlaybackFlags != 0: loop or envelope) runs while
// allowed, any other fires with chance / 20,000,000 per update at a random offset of the player (not placed here).
TArray<FNvAmbientRow> NvPickAmbient(UNvGameReader& Reader, int64 CellId, double Hour)
{
    TArray<FNvAmbientRow> Rows;
    FCell Cell; TArray<FRegion> Regions; int64 World = 0; FString E;
    CellRegions(Reader, CellId, Cell, Regions, World);
    for (const FRegion& Reg : Regions) for (const FRegionEntry& En : Reg.Entries) for (const FRegionEntry::FSoundRow& Sr : En.Sounds)
    {
        FNvAmbientRow& Row = Rows.AddDefaulted_GetRef(); Row.Region = Reg.FormId; Row.Sound = Sr.Sound; Row.Weather = Sr.Flags; Row.Chance = double(Sr.Chance);
        FNvSoundDef D; FString Err;
        if (!NvReadSoundDef(Reader, Sr.Sound, D, Err)) continue;
        Row.Edid = D.EditorId; Row.File = D.File; Row.bLoop = D.bLoop || D.bEnvelope; Row.StartHour = D.StartHour; Row.EndHour = D.EndHour;
        bool bAllowed = true;
        if (FMath::Abs(Row.EndHour - Row.StartHour) >= 0.09375)
            if ((Row.StartHour < Row.EndHour && (Row.StartHour > Hour || Row.EndHour < Hour)) || (Row.StartHour > Row.EndHour && Row.StartHour > Hour && Row.EndHour < Hour)) bAllowed = false;
        Row.bAllowed = bAllowed;
    }
    return Rows;
}

// ================================================================================================================================
// Player
// ================================================================================================================================
bool UNvSoundPlayer::ShouldCreateSubsystem(UObject* Outer) const
{
    const UWorld* W = Cast<UWorld>(Outer);
    return W && (W->IsGameWorld());
}

void UNvSoundPlayer::OnWorldBeginPlay(UWorld& InWorld)
{
    Super::OnWorldBeginPlay(InWorld);
    UGameInstance* GI = InWorld.GetGameInstance();
    Game = GI ? GI->GetSubsystem<UNvGame>() : nullptr;
    if (UNvGame* G = Game.Get())
    {
        if (G->Reader) NvSoundUseReader(*G->Reader);
        SayHandle = G->OnSay.AddUObject(this, &UNvSoundPlayer::PlayVoice);
        SayStopHandle = G->OnSayStop.AddUObject(this, &UNvSoundPlayer::StopVoice);
        SoundHandle = G->OnSound.AddUObject(this, &UNvSoundPlayer::PlaySound);
        FNvAudio& Au = FNvAudio::Of(*G);
        AudioPlayHandle = Au.OnPlay.AddUObject(this, &UNvSoundPlayer::PlayHandle);
        AudioStopHandle = Au.OnStop.AddUObject(this, &UNvSoundPlayer::StopHandle);
        AudioRefreshHandle = Au.OnRefresh.AddUObject(this, &UNvSoundPlayer::Refresh);
        AudioMuteHandle = Au.OnMute.AddUObject(this, &UNvSoundPlayer::MuteType);
        AudioPauseHandle = Au.OnPause.AddUObject(this, &UNvSoundPlayer::PauseType);
    }
}

void UNvSoundPlayer::Deinitialize()
{
    if (UNvGame* G = Game.Get())
    {
        G->OnSay.Remove(SayHandle); G->OnSound.Remove(SoundHandle); G->OnSayStop.Remove(SayStopHandle);
        FNvAudio& Au = FNvAudio::Of(*G); Au.OnPlay.Remove(AudioPlayHandle); Au.OnStop.Remove(AudioStopHandle); Au.OnRefresh.Remove(AudioRefreshHandle); Au.OnMute.Remove(AudioMuteHandle); Au.OnPause.Remove(AudioPauseHandle);
    }
    StopAll();
    Super::Deinitialize();
}

// A sound that ended leaves both lists; a held one (bPaused: IsPlaying is false then) stays.
void UNvSoundPlayer::Prune()
{
    for (int32 I = Live.Num() - 1; I >= 0; --I)
        if (!Live[I] || !(Live[I]->IsPlaying() || Live[I]->bIsPaused)) { Live.RemoveAt(I); LiveInfo.RemoveAt(I); }
}

void UNvSoundPlayer::StopAll() { for (UAudioComponent* A : Live) if (A) A->Stop(); Live.Reset(); LiveInfo.Reset(); }

// UE side: how the game's numbers are given to the engine. Distances are the game's (SetMinMax); between them the level falls off linearly (the five curve
// points are not applied: U_SounCurve); the 3D voice is spatialised (flag 2 of Actor_SpeakSoundFunction).
bool UNvSoundPlayer::PlayPcm(const TSharedPtr<FNvPcm>& Pcm, const FVector& Where, bool b3D, bool bLoop, float Volume, float Pitch, float MinCm, float MaxCm, AActor* Attach, uint32 Flags, int32 Handle)
{
    if (!Pcm || !Pcm->Samples.Num() || !GetWorld()) return false;
    Prune();
    const FNvAudio* Au = Game.Get() ? &FNvAudio::Of(*Game.Get()) : nullptr;
    const float Base = Volume;
    // port: 0x00adf080 BSAudioManager::ProcessMessage part, case 1 (play): a sound of a muted type starts silent (attenuation 10000), then takes its group's volume (RefreshVolume).
    // Left out of case 1: the dialogue fade (g_011f6e80), the underwater flag, the hour window (CanPlayNow), the queued start.
    const bool bMuted = Au && NvAudio::StartsMuted(*Au, Flags);
    Volume = bMuted ? 0.f : NvAudio::Volume(Base, Flags);
    USoundWaveProcedural* Wave = NewObject<USoundWaveProcedural>(this);
    Wave->SetSampleRate(Pcm->Rate); Wave->NumChannels = Pcm->Channels; Wave->bLooping = bLoop;
    Wave->Duration = bLoop ? INDEFINITELY_LOOPING_DURATION : float(Pcm->Seconds());
    const int32 Bytes = Pcm->Samples.Num() * 2;
    Wave->QueueAudio(reinterpret_cast<const uint8*>(Pcm->Samples.GetData()), Bytes);
    if (bLoop) Wave->OnSoundWaveProceduralUnderflow = FOnSoundWaveProceduralUnderflow::CreateLambda([Pcm](USoundWaveProcedural* S, int32) { S->QueueAudio(reinterpret_cast<const uint8*>(Pcm->Samples.GetData()), Pcm->Samples.Num() * 2); });
    UAudioComponent* Ac = NewObject<UAudioComponent>(Attach ? static_cast<UObject*>(Attach) : static_cast<UObject*>(GetWorld()));
    Ac->bAutoActivate = false; Ac->bAutoDestroy = true;
    Ac->SetSound(Wave); Ac->SetVolumeMultiplier(Volume); Ac->SetPitchMultiplier(Pitch);
    if (b3D && MaxCm > MinCm)
    {
        Ac->bOverrideAttenuation = true;
        FSoundAttenuationSettings& A = Ac->AttenuationOverrides;
        A.bAttenuate = true; A.bSpatialize = true; A.AttenuationShape = EAttenuationShape::Sphere;
        A.AttenuationShapeExtents = FVector(MinCm, 0, 0); A.FalloffDistance = MaxCm - MinCm;   // inner radius = the game's minimum, outer = its maximum
        A.DistanceAlgorithm = EAttenuationDistanceModel::Linear;                              // UE side: stand-in for the unreadable five-point curve
    }
    if (Attach && Attach->GetRootComponent()) Ac->SetupAttachment(Attach->GetRootComponent());
    if (Attach) Ac->RegisterComponent(); else Ac->RegisterComponentWithWorld(GetWorld());   // UE side: a 2D sound has no owner actor (RegisterComponent ensures on MyOwnerWorld)
    Ac->SetWorldLocation(Where);   // attached: the offset from the actor is kept as it moves (the game's followed node)
    Ac->Play();
    if (Au && NvAudio::StartsPaused(*Au, Flags)) Ac->SetPaused(true);   // case 1: a sound of a paused type (HasMatchingEntry 0x00ae6d30) is held as it starts
    Live.Add(Ac); LiveInfo.Add({ Flags, Base, Handle, bMuted }); ++Played;
    return true;
}

// Voice line: Actor_SpeakSoundFunction 0x008a20d0: a 3D voice has SetMinMax(fDialogMinDistance, fDialogMaxDistance) ([Audio] of
// Fallout_default.ini: 600 / 2000 game units), follows the actor (position + 200 units up, DAT_010179e0: see PlayVoice),
// priority 0x40; a 2D voice gets the static attenuation fDBVoiceAttenuationIn2D * 100 cdB (the ini's 2.0 dB). No random pitch.
static float IniAudioFloat(UNvGameReader& Reader, const TCHAR* Key)
{
    static TMap<const UNvGameReader*, TPair<int32, FConfigFile>> All;
    TPair<int32, FConfigFile>& C = All.FindOrAdd(&Reader);
    if (C.Key != Reader.Generation) { C.Key = Reader.Generation; C.Value = FConfigFile(); C.Value.Read(FPaths::GetPath(Reader.DataRoot) / TEXT("Fallout_default.ini")); }
    FString V; return C.Value.GetString(TEXT("Audio"), Key, V) ? FCString::Atof(*V) : 0.f;
}

// ---- BSAudio groups: the volume of a sound group, mute / pause by type, sound handles a caller can stop
// The six volumes are the start menu's sliders (SettingsMenu_MasterVolume 0x007d2790, _FootstepsVolume 0x007d28b0, _MusicVolume 0x007d29d0, _VoiceVolume 0x007d2af0,
// _EffectsVolume 0x007d2c10, _RadioVolume 0x007d2d30 -> BSAudio::SetXVolume); they live under [Audio] fDefault*Volume (NvPause.cpp writes them into Saved/NvPrefs.ini).
double NvIniNumber(const TCHAR* Section, const TCHAR* Key, double Default);   // NvHud.cpp
static FNvUnproven U_VolumeSetting(TEXT("Sound"),TEXT("one more factor on every sound's volume (setting 0x011f6e74)"), TEXT("todo: 0x00adac30 BSAudioManager::GetVolumeValue: every volume is also multiplied by the float setting at 0x011f6e74; its name is not in the index, fnv-settings.tsv or the exe's initializers (searched 'mov ecx, 0x011f6e74' with a pushed name string: no hit). Not applied (factor 1)"));

// port: 0x00adac30 BSAudioManager::GetVolumeValue part: master, then the one group the flags name (the order of the tests is the game's).
// Left out: the secondary volumes (BSWin32Audio_Set*VolumeMult 0x00ad7da0..0x00ad7e90: nothing here sets them, they start as 1) and the setting 0x011f6e74 (U_VolumeSetting).
float NvAudio::Volume(float Base, uint32 Flags)
{
    auto V = [](const TCHAR* Key, double Default) { return float(NvIniNumber(TEXT("Audio"), Key, Default)); };
    float F = V(TEXT("fDefaultMasterVolume"), 1.0) * Base;                              // src: [Audio] fDefaultMasterVolume, code default 1.0 (0x007d2790)
    if (Flags & FMusicOnly) return F * V(TEXT("fDefaultMusicVolume"), 0.6);             // src: flag 0x800000; [Audio] fDefaultMusicVolume, code default DAT_010290b8 = 0.6 (0x007d29d0)
    if (Flags & FFoot) return F * V(TEXT("fDefaultFootVolume"), 0.5);                   // src: flag 8; [Audio] fDefaultFootVolume, code default 0.5 (0x007d28b0)
    if (Flags & FVoice) return F * V(TEXT("fDefaultVoiceVolume"), 0.6);                 // src: flag 4; [Audio] fDefaultVoiceVolume, code default 0.6 (0x007d2af0)
    if (Flags & FMusic) return F * V(TEXT("fDefaultMusicVolume"), 0.6);                 // src: flag 0x800
    if (Flags & FRadio) return F * V(TEXT("fDefaultRadioVolume"), 0.5);                 // src: flag 0x100000; [Audio] fDefaultRadioVolume, code default 0.5 (0x007d2d30)
    return F * V(TEXT("fDefaultEffectsVolume"), 1.0);                                   // src: every other sound; [Audio] fDefaultEffectsVolume, code default 1.0 (0x007d2c10)
}

FNvAudio& FNvAudio::Of(UNvGame& G) { if (!G.Audio) G.Audio = MakeShared<FNvAudio>(); return *G.Audio; }

// port: 0x00adf080 ProcessMessage part, case 1 (play): a sound of a muted type starts silent, except music (0x800).
bool NvAudio::StartsMuted(const FNvAudio& A, uint32 Flags) { return (Flags & A.MuteMask) && !(Flags & FMusic); }
// port: 0x00ae6d30 BSAudioManager::HasMatchingEntry part (case 1's test): a sound with any bit of a paused type starts held.
// Left out: the all-bits slots (state 1, from case 28) and case 1's other two branches (flags 0x400000 / 0x1000 / 0x2000: nothing here carries them).
bool NvAudio::StartsPaused(const FNvAudio& A, uint32 Flags)
{
    for (const uint32 M : A.PausedTypes) if (Flags & M) return true;
    return false;
}

// port: 0x00ad7550 BSAudio_GetSoundHandleByEditorName full + 0x00ad8830 BSSoundHandle::Play full: the SOUN by editor id with the caller's flags; no such sound = no handle (-1, here 0).
int32 NvAudio::Play(UNvGame& G, const TCHAR* SoundEdid, uint32 Flags)
{
    const int64 S = G.FormByEditorId(TEXT("SOUN"), SoundEdid);
    if (!S) return 0;
    FNvAudio& A = FNvAudio::Of(G);
    const int32 H = ++A.LastHandle; A.Playing.Add(H);
    A.OnPlay.Broadcast(H, S, Flags);
    return H;
}
// port: 0x00ad88f0 BSSoundHandle::Stop full + 0x00ad8d10 BSSoundHandle::Release full: no handle = nothing; the handle is empty after.
void NvAudio::Stop(UNvGame& G, int32& Handle)
{
    if (!Handle) return;
    FNvAudio& A = FNvAudio::Of(G);
    A.Playing.Remove(Handle); A.OnStop.Broadcast(Handle); Handle = 0;
}
// port: 0x00adca20 BSAudioManager_MuteAllOfType part / 0x00adcaa0 BSAudioManager_UnMuteAllOfType part (messages 24 / 25): the mask joins / leaves iMuteMask and every
// live sound is set again. Left out: the timed fade (duration != 0 with id > 5000: messages 9 / 11); the one caller here (PlayBink) passes duration 0.
void NvAudio::MuteAllOfType(UNvGame& G, uint32 Mask, bool bMute)
{
    FNvAudio& A = FNvAudio::Of(G);
    if (bMute) A.MuteMask |= Mask; else A.MuteMask &= ~Mask;
    A.OnMute.Broadcast(Mask, bMute);
}
// port: 0x00adcb20 BSAudioManager_PauseAllOfType part / 0x00adcc10 BSAudioManager_UnPauseAllOfType part (messages 26 / 27, second argument false): AddSlot / ClearPausedType.
void NvAudio::PauseAllOfType(UNvGame& G, uint32 Mask, bool bPause)
{
    FNvAudio& A = FNvAudio::Of(G);
    if (bPause) A.PausedTypes.AddUnique(Mask); else A.PausedTypes.Remove(Mask);
    A.OnPause.Broadcast(Mask, bPause);
}
// port: 0x00ad7c30 BSAudio_VolumeChanged full (BSAudioManager_SetRadioVolume 0x00adc160 = message 14): every sound takes its volume again.
void NvAudio::VolumeChanged(UNvGame& G) { FNvAudio::Of(G).OnRefresh.Broadcast(); }

// UE side of message 14 (RefreshVolume on every sound): the group's volume, 0 while the sound carries the mute flag (0x400, SetFlagAndApplyValue 0x00ae8b90).
void UNvSoundPlayer::Refresh()
{
    Prune();
    for (int32 I = 0; I < Live.Num(); ++I) Live[I]->SetVolumeMultiplier(LiveInfo[I].bMuted ? 0.f : NvAudio::Volume(LiveInfo[I].Base, LiveInfo[I].Flags));
}
// UE side of messages 24 / 25 and 26 / 27: the live sounds with a bit of the mask, never music (0x800) or radio (0x100000), are silenced / heard again, held / let go.
void UNvSoundPlayer::MuteType(uint32 Mask, bool bMute)
{
    for (FLiveSound& S : LiveInfo) if ((S.Flags & Mask) && !(S.Flags & NvAudio::FMusic) && !(S.Flags & NvAudio::FRadio)) S.bMuted = bMute;
    Refresh();
}
void UNvSoundPlayer::PauseType(uint32 Mask, bool bPause)
{
    Prune();
    for (int32 I = 0; I < Live.Num(); ++I)
        if ((LiveInfo[I].Flags & Mask) && !(LiveInfo[I].Flags & NvAudio::FMusic) && !(LiveInfo[I].Flags & NvAudio::FRadio)) Live[I]->SetPaused(bPause);
}
void UNvSoundPlayer::PlayHandle(int32 Handle, int64 SoundId, uint32 Flags) { PlayForm(SoundId, 0, Flags, Handle); }
void UNvSoundPlayer::StopHandle(int32 Handle)
{
    for (int32 I = Live.Num() - 1; I >= 0; --I)
        if (LiveInfo[I].Handle == Handle) { if (Live[I]) Live[I]->Stop(); Live.RemoveAt(I); LiveInfo.RemoveAt(I); }
}

// port: 0x009344d0 MobileObject_DoSpeechLoadLipFiles part: the timing of a line that has a .lip. The lips start at once; the voice plays after
//   Wait = the lip's lead (0x004d5a90) + fSpeechDelay (BSSoundHandle::PlayAfter 0x00ad8870, in ms); the line lasts Wait + frames / 30 (src: DAT_0101db88 = 30.0,
//   exe .rdata double). False = no .lip: the voice plays at once (PlayAfter(1 ms)). Left out: the background lip task (StartLipSyncTask), the head-track
//   calls (v17), the no-lip length (word count * a setting: ours stays the .ogg length).
bool NvLipTiming(UNvGameReader& R, const FString& VoicePath, float& Wait, float& Length)
{
    static TWeakObjectPtr<UNvGameReader> For; static int32 Gen = -1; static double Delay = 0;
    if (For.Get() != &R || Gen != R.Generation)
    {   // src: GMST fSpeechDelay (BSFaceGenAnimationData_GetSpeechDelay 0x008a2d20; FalloutNV.esm 0.17, the exe's own start value of 0x011d5788 is 0)
        For = &R; Gen = R.Generation; Delay = 0; FNvGmst(R).TryGet(TEXT("fSpeechDelay"), Delay);
    }
    TArray<uint8> B; FString E; FNvLip Lip; int32 Start = 0;
    if (!R.ReadAsset(FPaths::ChangeExtension(VoicePath, TEXT("lip")), B, E) || !Lip.Parse(B, E, &Start)) return false;
    Wait = NvLipLead(Start) + float(Delay); Length = Wait + Lip.Frames.Num() / 30.f;
    return true;
}

void UNvSoundPlayer::PlayVoice(int64 SpeakerRef, int64 InfoId, const FString& VoicePath)
{
    UNvGame* G = Game.Get(); if (!G || !G->Reader) return;
    FString Path = VoicePath;
    if (Path.IsEmpty()) Path = NvVoicePath(*G->Reader, InfoId, 1, G->Ref(SpeakerRef).Base);     // first response
    if (Path.IsEmpty()) return;
    FString Err; TSharedPtr<FNvPcm> Pcm = NvLoadAudio(*G->Reader, Path, Err, true);
    if (!Pcm)
    {   // fix: UE side: the game streams its voices; ours are decoded whole (our Vorbis decoder, about a second for a line), so a worker decodes the file and the
        //   line (voice + lips) starts when it is ready, instead of the game loop stopping for it (the pause after the Mercenary Pack box, 2026-11-18)
        StopVoice(SpeakerRef); VoiceDecoding.Add(SpeakerRef, Path);
        UNvGameReader* Reader = G->Reader; TWeakObjectPtr<UNvSoundPlayer> Self(this);
        Async(EAsyncExecution::ThreadPool, [Reader, Path, Self, SpeakerRef, InfoId]()
        {
            TSharedPtr<FNvPcm> P = MakeShared<FNvPcm>(); FString E; TArray<uint8> Raw;
            const bool bOk = Reader->ReadAsset(AudioKey(Path), Raw, E) && NvDecodeAudio(Raw, AudioKey(Path), *P, E);
            AsyncTask(ENamedThreads::GameThread, [Self, Path, SpeakerRef, InfoId, P, bOk, E]()
            {
                UNvSoundPlayer* Me = Self.Get(); if (!Me) return;
                const FString* Want = Me->VoiceDecoding.Find(SpeakerRef);
                if (!Want || *Want != Path) return;                                    // a newer line (or a stop) replaced this one
                Me->VoiceDecoding.Remove(SpeakerRef);
                if (!bOk) { ++Me->Failed; Me->LastError = Path + TEXT(": ") + E; return; }
                NvCacheAudio(Path, P); Me->PlayVoice(SpeakerRef, InfoId, Path);
            });
        });
        return;
    }
    VoiceDecoding.Remove(SpeakerRef);
    const float MinG = IniAudioFloat(*G->Reader, TEXT("fDialogMinDistance")), MaxG = IniAudioFloat(*G->Reader, TEXT("fDialogMaxDistance"));
    if (MaxG <= MinG) { ++Failed; LastError = TEXT("fDialogMinDistance / fDialogMaxDistance not in Fallout_default.ini"); return; }
    FNvRefState& S = G->Ref(SpeakerRef);
    AActor* A = S.Actor.Get();
    StopVoice(SpeakerRef);   // port: 0x008a20d0 Actor_SpeakSoundFunction part: MobileObject_StopCurrentDialogue (call at 0x008a228c, exe bytes) before the new line: one voice per speaker
    // port: 0x008a20d0 Actor_SpeakSoundFunction part: a 3D voice sits at the actor's position + DAT_010179e0 up, and while it follows the actor's node
    //   BSAudioManager_UpdateMovingSounds 0x00adea90 adds the same cell again (sound flag 4, set in the voice flags 0x104)
    if(ANvActor* Actor=Cast<ANvActor>(A)) Actor->StartLip(Path); // src: matching voice/LIP paths 0x00616fa0, LipSyncAnimation 0x004d5930.
    auto Start = [this, SpeakerRef, Pcm, MinG, MaxG, WeakA = TWeakObjectPtr<AActor>(A)]()
    {
        UNvGame* G2 = Game.Get(); if (!G2) return;
        const double VoiceUp = 200.0;   // src: DAT_010179e0, a double in FalloutNV.exe .rdata (file offset 0xc163e0) = 200.0 game units
        if (PlayPcm(Pcm, NvPosToUE(G2->Ref(SpeakerRef).Pos + FVector(0, 0, VoiceUp)), true, false, 1.f, 1.f, MinG * float(NvUnitCm), MaxG * float(NvUnitCm), WeakA.Get(), NvAudio::FVoice | NvAudio::F3D) && Live.Num()) Voices.Add(SpeakerRef, Live.Last());
    };
    // port: 0x009344d0 MobileObject_DoSpeechLoadLipFiles part: the lips run from now, the voice waits lead + fSpeechDelay (see LipTiming)
    float Wait = 0, Length = 0;
    if (!NvLipTiming(*G->Reader, Path, Wait, Length) || Wait <= 0.f || !GetWorld()) { Start(); return; }
    UE_LOG(LogTemp, Display, TEXT("NV_LIP voice waits %.3f s actor=%08X line=%.3f s"), Wait, uint32(SpeakerRef), Length);
    VoiceDecoding.Add(SpeakerRef, Path);   // the line waits here: a newer line or a stop drops it (same as while decoding)
    FTimerHandle H;
    GetWorld()->GetTimerManager().SetTimer(H, FTimerDelegate::CreateWeakLambda(this, [this, SpeakerRef, Path, Start]()
    {
        const FString* Want = VoiceDecoding.Find(SpeakerRef);
        if (!Want || *Want != Path) return;
        VoiceDecoding.Remove(SpeakerRef); Start();
    }), Wait, false);
}

void UNvSoundPlayer::StopVoice(int64 SpeakerRef)
{   // port: 0x00934250 MobileObject_StopCurrentDialogue part: the speaker's dialogue sound stops
    if (TWeakObjectPtr<UAudioComponent>* V = Voices.Find(SpeakerRef)) { if (UAudioComponent* Ac = V->Get()) Ac->Stop(); Voices.Remove(SpeakerRef); }
    VoiceDecoding.Remove(SpeakerRef);   // a line still being decoded does not start later
}

// A SOUN played with no flags from its caller (UNvGame::OnSound): 3D at a reference, else 2D; in the effects group.
void UNvSoundPlayer::PlaySound(int64 SoundId, int64 AtRef) { PlayForm(SoundId, AtRef, 0, 0); }

// Flags: the caller's BSAudio flags (NvAudio::F*), 0 = none given. FLoop loops the sound (as the SOUN's own loop flag does); F2D / F3D are set here from how it plays.
void UNvSoundPlayer::PlayForm(int64 SoundId, int64 AtRef, uint32 Flags, int32 Handle)
{
    UNvGame* G = Game.Get(); if (!G || !G->Reader) return;
    FNvSoundDef D; FString Err;
    if (!NvReadSoundDef(*G->Reader, SoundId, D, Err)) { ++Failed; LastError = Err; return; }
    const FString File = NvPickSoundFile(*G->Reader, D, Rng);
    if (File.IsEmpty()) { ++Failed; LastError = D.File + TEXT(": no file"); return; }
    TSharedPtr<FNvPcm> Pcm = NvLoadAudio(*G->Reader, File, Err);
    if (!Pcm) { ++Failed; LastError = File + TEXT(": ") + Err; return; }
    const float Vol = FMath::Pow(10.f, -D.StaticAttenuationDb / 20.f);   // static attenuation cdB / 100 dB (see the SOUN comment); the group's volume is added in PlayPcm
    float Pitch = 1.f;                                                                       // the frequency ratio is 1 unless the random-frequency flag is set
    if (D.bRandomFrequency) Pitch += Rng.FRandRange(0.f, 2.f * D.FrequencyVariance) - D.FrequencyVariance;   // play message: frequency += random(0, 2v) - v
    AActor* A = nullptr; FVector Where = FVector::ZeroVector; const bool b3D = !D.b2D && AtRef != 0;
    if (AtRef) { FNvRefState& S = G->Ref(AtRef); A = S.Actor.Get(); Where = A ? A->GetActorLocation() : NvPosToUE(S.Pos); }
    Flags = (Flags & ~(NvAudio::F2D | NvAudio::F3D)) | (b3D ? NvAudio::F3D : NvAudio::F2D);   // src: BSAudioManager_InitSoundForm 0x00ae5870: a 2D file turns the 3D flag (2) into the 2D flag (1)
    PlayPcm(Pcm, Where, b3D, D.bLoop || (Flags & NvAudio::FLoop), Vol, FMath::Max(0.1f, Pitch), D.MinDistanceCm, D.MaxDistanceCm, A, Flags, Handle);   // 0.1: UE side, the lowest pitch UE accepts here
}

// ---- NvVoiceSeconds (NvGame.h): the length of a voice file without decoding it: sample rate from the Vorbis identification packet, sample count from the
// granule position of the last Ogg page (what the decoder would produce). 0 = no such file. UNvGame counts the line down and calls SayDone itself, so the
// player does not call SayDone a second time.
static float OggSeconds(const TArray<uint8>& B)
{
    if (B.Num() < 58 || FMemory::Memcmp(B.GetData(), "OggS", 4)) return 0.f;
    const int32 Segs = B[26]; const int32 Data = 27 + Segs;                                 // first page: the identification packet
    if (Data + 16 > B.Num() || B[Data] != 1 || FMemory::Memcmp(&B[Data + 1], "vorbis", 6)) return 0.f;
    const uint32 Rate = R32(&B[Data + 12]); if (!Rate) return 0.f;
    for (int64 P = B.Num() - 14; P >= 0; --P)                                                 // last "OggS" page header
        if (!FMemory::Memcmp(&B[P], "OggS", 4)) { int64 Granule; FMemory::Memcpy(&Granule, &B[P + 6], 8); return Granule > 0 ? float(double(Granule) / Rate) : 0.f; }
    return 0.f;
}
void NvSoundUseReader(UNvGameReader& Reader)
{
    static TWeakObjectPtr<UNvGameReader> Bound;
    static TMap<FString, float> Cache;
    if (Bound.Get() != &Reader) { Bound = &Reader; Cache.Reset(); }
    NvVoiceSeconds = [](const FString& Path) -> float
    {
        UNvGameReader* R = Bound.Get(); if (!R || Path.IsEmpty()) return 0.f;
        if (const float* C = Cache.Find(Path)) return *C;
        TArray<uint8> Raw; FString E; float S = R->ReadAsset(Path, Raw, E) ? OggSeconds(Raw) : 0.f;
        float Wait = 0, Length = 0;
        if (S > 0.f && NvLipTiming(*R, Path, Wait, Length)) S = Length;   // port: 0x009344d0 part: a line with lips lasts lead + fSpeechDelay + frames / 30
        Cache.Add(Path, S); return S;
    };
}

// ---- menu sounds
// src: InterfaceManager_PlayMenuSound 0x00717280 (interfacemanager.cpp:12007): index -> SOUN editor id, played 2D (BSAudio flags 0x121); -1 and other indexes play nothing.
void NvPlayMenuSound(UNvGame& Game, int32 Index)
{
    const TCHAR* Id = nullptr;
    switch (Index)
    {
    case 36: Id = TEXT("UIMenuMode"); break;
    case 4: Id = TEXT("UIMenuFocus"); break;
    case 10: case 19: Id = TEXT("UIPopUpMessageGeneral"); break;
    case 3: Id = TEXT("UIMenuPrevNext"); break;
    case 1: Id = TEXT("UIMenuOK"); break;
    case 8: Id = TEXT("UIPopUpQuestNew"); break;
    case 2: case 20: Id = TEXT("UIMenuCancel"); break;
    case 21: Id = TEXT("UILevelUp"); break;
    default: return;
    }
    if (const int64 S = Game.FormByEditorId(TEXT("SOUN"), Id)) Game.OnSound.Broadcast(S, 0);
}
