#pragma once
#include "CoreMinimal.h"
class UNvGameReader;
struct FNvLip
{
    TArray<TArray<float>> Frames; // original 16 phonemes + 17 modifiers per frame.
    // OutStart: the second payload number (src: ReadBufFromMemory 0x004d5570): below 0 = that many frames run before the sound starts.
    // An out value, not a member: ANvActor holds an FNvLip, and a new member would change its size under a live rebuild.
    bool Parse(const TArray<uint8>& Bytes,FString& Error,int32* OutStart=nullptr);
    void Sample(float Seconds,TArray<float>& Values) const;
};
inline float NvLipLead(int32 Start) { return Start < 0 ? float(-Start * 0.03333333507180214) : 0.f; }   // port: 0x004d5a90 GetNegativeMagnitude full. src: DAT_010209a8 (exe .rdata double)
struct FNvTri
{
    int32 Vertices=0;
    TMap<FName,TArray<FVector3f>> Morphs;
    bool Parse(const TArray<uint8>& Bytes,FString& Error);
};
// FaceGen statistical shape file (.egm, next to a head part's .nif): per mode a scale and one short (x, y, z) per vertex.
struct FNvEgm
{
    int32 Vertices = 0, Sym = 0, Asym = 0;          // 50 symmetric + 30 asymmetric modes in the game's files
    TArray<float> Scale; TArray<int16> Delta;       // Scale[mode]; Delta[(mode * Vertices + vertex) * 3 + axis]; symmetric modes first
    bool Parse(const TArray<uint8>& Bytes, FString& Error);
    // Apply symmetric + asymmetric morph offsets over min(points, Vertices). Returns modes with non-zero weight.
    int32 Apply(const TArray<float>& SymCoord, const TArray<float>& AsymCoord, TArray<FVector3f>& Points) const;
};
// FaceGen statistical texture file (.egt, next to a head part's .nif): per mode a scale and rows x columns signed bytes for red, then green, then blue.
struct FNvEgt
{
    int32 Rows = 0, Cols = 0, Sym = 0, Asym = 0;
    TArray<float> Scale; TArray<int8> Delta;        // Delta[((mode * 3 + channel) * Rows + row) * Cols + col]; symmetric modes first
    bool Parse(const TArray<uint8>& Bytes, FString& Error);
    // The "base modulation" picture (Cols x Rows, BGRA, 127 = no change) from the texture symmetric coordinates (FGTS). Limit = General:uiEGTClampSize. False: no modes / no size.
    bool BaseMod(const TArray<float>& TexSym, int32 Limit, TArray<FColor>& Out) const;
};
// FaceGen control file facegen\si.ctl: linear and general attribute controls (the Reflectron's shape / tone sliders).
// Coordinates: [type 0 geometry / 1 texture][0 symmetric / 1 asymmetric] (FGGS, FGGA, FGTS, -).
struct FNvFaceCtl
{
    uint32 Count[2][2] = {};                        // the header's coordinate counts per type and symmetry
    struct FLin { TArray<float> Row; FString Name; };
    TArray<FLin> Lin[2][2];                         // linear controls per type and symmetry
    bool Parse(const TArray<uint8>& Bytes, FString& Error);
    float Value(int32 Type, int32 I, const TArray<float>& Coords) const;   // linear slider value (symmetric)
    void Set(int32 Type, int32 I, TArray<float>& Coords, float V) const;   // set linear slider value (symmetric)
    // General controls: 5 groups x 2 attributes (0 age, 1 secondary) x type: a row over the symmetric coordinates + a bias
    struct FGen { TArray<float> Row; float Bias = 0; };
    FGen Gen[5][2][2]; float Small[5][2][4] = {};   // Small: the inverse of the 2 x 2 matrix row_k . row_l per group and type (row major)
    bool bGen = false; int64 GenTail = 0, GenTailWanted = 0;   // read; the bytes after the rows, and what the cross / matrix blocks need (the check compares them)
    float Attr(int32 A, int32 Type, const TArray<float>& Coords) const;                  // get general attribute (group 0)
    void SetAttrs(int32 Type, const float In[2], TArray<float>& Coords) const;           // set both general attributes (group 0)
    void SetAttr(int32 A, int32 Type, TArray<float>& Coords, float V) const;             // set one general attribute (group 0)
};
double NvFaceGaussian();   // standard Gaussian sample via FMath::FRand() (Box-Muller)
const FNvFaceCtl* NvFaceCtl(UNvGameReader& Reader);   // read once (null = not readable)
// An NPC's FaceGen coordinates: the race's mean for its sex plus the NPC's own offsets (TESNPC::GetFaceGenCoords 0x00603ad0 -> BSFaceGenManager::BlendFaceGenCoordinates 0x00652af0: sum, element by element).
// Race / Npc: the raw FGGS, FGGA or FGTS bytes (floats). The race's count decides the size; an empty race gives nothing (the game copies the NPC's own only when the NPC has no race).
TArray<float> NvFaceCoords(const TArray<uint8>& Race, const TArray<uint8>& Npc);
const TCHAR* NvFaceChannel(int32 Index);
