#pragma once
// Typed New Vegas forms. Each reader turns one raw FNvRecord (signature + bytes) into a plain C++ struct.
// Rules: every subrecord is either decoded into a named field or kept, in order, in Unparsed. Form IDs are
// load-order IDs (UNvGameReader::ResolveReference). Positions are game units, rotations radians.
// Scripts (SCHR/SCDA/SCTX/SLSD/SCVR/SCRO/SCRV) and conditions (CTDA/CIS1/CIS2) stay raw FNvField lists.
// Layouts: xEdit wbDefinitionsFNV.pas (tools/reference) cross-checked with the decompile's Load functions.
#include "CoreMinimal.h"
#include "NewVegasReader.h"
#include "NewVegasBinary.h"
#include "Misc/Optional.h"

namespace NvForms
{
constexpr uint32 K(const char (&S)[5]) { return uint32(uint8(S[0])) | uint32(uint8(S[1])) << 8 | uint32(uint8(S[2])) << 16 | uint32(uint8(S[3])) << 24; }
inline uint32 SigOf(const FString& S)
{
    uint32 V = 0; for (int32 I = 0; I < 4 && I < S.Len(); ++I) V |= uint32(S[I] & 0xFF) << (8 * I); return V;
}
inline bool IsScriptSig(uint32 S) { return S == K("SCHR") || S == K("SCDA") || S == K("SCTX") || S == K("SLSD") || S == K("SCVR") || S == K("SCRO") || S == K("SCRV"); }
inline bool IsCondSig(uint32 S) { return S == K("CTDA") || S == K("CTDT") || S == K("CIS1") || S == K("CIS2"); }

struct FCtx;
// Bounds-checked little-endian reader over one subrecord. Reading past the end returns 0 and sets Over, so older,
// shorter record versions decode with defaults instead of failing.
struct FCur
{
    const uint8* D; int32 N; int32 P = 0; bool Over = false; const FCtx* X = nullptr;
    FCur(const FNvField& F, const FCtx* Ctx = nullptr) : D(F.Bytes.GetData()), N(F.Bytes.Num()), X(Ctx) {}
    FCur(const uint8* Data, int32 Num, const FCtx* Ctx = nullptr) : D(Data), N(Num), X(Ctx) {}
    int32 Left() const { return N - P; }
    bool More() const { return P < N; }
    bool Has(int32 K2) { if (P + K2 > N) { Over = true; return false; } return true; }
    void Skip(int32 K2) { P = FMath::Min(N, P + K2); }
    uint8 U8() { return Has(1) ? D[P++] : 0; }
    int8 I8() { return int8(U8()); }
    uint16 U16() { if (!Has(2)) return 0; const uint16 V = NvRead::U16(D + P); P += 2; return V; }
    int16 I16() { return int16(U16()); }
    uint32 U32() { if (!Has(4)) return 0; const uint32 V = NvRead::U32(D + P); P += 4; return V; }
    int32 I32() { return int32(U32()); }
    float F32() { if (!Has(4)) return 0.f; const float V = NvRead::F32(D + P); P += 4; return V; }
    FVector V3() { const float A = F32(), B = F32(), C = F32(); return FVector(A, B, C); }
    FColor Rgb() { const uint8 R = U8(), G = U8(), B = U8(); Skip(1); return FColor(R, G, B, 255); }  // 3 colour bytes + 1 unused
    int64 Id();  // file-relative form ID -> load-order ID (0 stays 0)
    TArray<uint8> Bytes(int32 K2) { TArray<uint8> O; K2 = FMath::Clamp(K2, 0, Left()); O.Append(D + P, K2); P += K2; return O; }
    TArray<uint8> Rest() { return Bytes(Left()); }
    FString Str() { FString S = NvRead::Cp1252(D + P, Left()); P = N; return S; }
    FString FixedStr(int32 K2) { K2 = FMath::Min(K2, Left()); FString S = NvRead::Cp1252(D + P, K2); P += K2; return S; }
};

struct FCtx
{
    const UNvGameReader& R; const FNvRecord& Rec; FString Err;
    FCtx(const UNvGameReader& InR, const FNvRecord& InRec) : R(InR), Rec(InRec) {}
    FCur Cur(const FNvField& F) const { return FCur(F, this); }
    int64 Ref(uint32 Raw) const { return Raw ? R.ResolveReference(Rec, Raw) : 0; }
    FString Str(const FNvField& F) const { return NvRead::Cp1252(F.Bytes.GetData(), F.Bytes.Num()); }
    // Fail when a subrecord is shorter than the smallest layout the game ever wrote.
    bool Need(const FNvField& F, int32 Min) { if (F.Bytes.Num() >= Min) return true; if (Err.IsEmpty()) Err = FString::Printf(TEXT("%s too short (%d < %d)"), *F.Signature, F.Bytes.Num(), Min); return false; }
};
inline int64 FCur::Id() { const uint32 V = U32(); return X ? X->Ref(V) : int64(V); }

// ---------------------------------------------------------------- shared pieces
struct FBounds { int16 V[6] = {}; };  // OBND: x1 y1 z1 x2 y2 z2
struct FAltTex { FString Name; int64 Texture = 0; int32 Index = 0; };
struct FModel
{
    FString Path; TArray<uint8> Unknown /*MODB*/, Textures /*MODT hashes*/; TArray<FAltTex> Alt /*MODS*/;
    uint8 FaceGenFlags = 0; bool Has = false;
};
struct FDestStage
{
    uint8 HealthPercent = 0, Index = 0, DamageStage = 0, Flags = 0; int32 SelfDamagePerSecond = 0;
    int64 Explosion = 0, Debris = 0; int32 DebrisCount = 0; FString Model; TArray<uint8> ModelData; bool HasEnd = false;
};
struct FDestruct { bool Has = false; int32 Health = 0; uint8 Count = 0, Flags = 0; TArray<FDestStage> Stages; };
struct FEffect
{
    int64 Effect = 0; uint32 Magnitude = 0, Area = 0, Duration = 0, Type = 0; int32 ActorValue = 0; bool HasData = false;
    TArray<FNvField> Conditions;  // CTDA/CIS1/CIS2, raw
};
struct FItem { int64 Item = 0; int32 Count = 0; bool HasExtra = false; int64 ExtraOwner = 0; uint32 ExtraGlobalOrRank = 0; float ExtraCondition = 0; };

struct FForm
{
    int64 FormId = 0; FString Type, Plugin, EditorId, Name; int64 RecFlags = 0;
    TArray<FNvField> Unparsed;
    bool TakeCommon(FCtx&, uint32, const FNvField&) { return false; }
};
// Fields most "item-like" forms share.
struct FObject : FForm
{
    FBounds Bounds; bool HasBounds = false;
    FModel Models[4];                       // 0 MODL, 1 MOD2, 2 MOD3, 3 MOD4 (armor: male biped/male world/female biped/female world)
    FString Icon, IconSmall, Icon2, IconSmall2;
    int64 Script = 0; FDestruct Dest;
    int64 SoundPickup = 0, SoundDrop = 0;   // YNAM, ZNAM
    int32 EquipType = 0; bool HasEquipType = false;
    int64 Enchant = 0; int32 EnchantAmount = 0;
    FString Description; int64 RepairList = 0, BipedList = 0;
    TArray<FEffect> Effects; TArray<FNvField> Conditions; TArray<FItem> Items; TArray<int64> Spells;
    bool TakeCommon(FCtx& X, uint32 S, const FNvField& F);
};
bool ModelField(FCtx& X, FModel& M, uint32 S, const FNvField& F);  // MODL/MODB/MODT/MODS/MODD for one slot

struct FRow  // schema-decoded subrecord (long-tail types): named numeric values in file order
{
    FString Sig; TArray<FString> Names; TArray<double> Vals; FString Text; TArray<uint8> Tail; /* bytes the layout did not cover */
    double Get(const TCHAR* N, double Def = 0) const { const int32 I = Names.IndexOfByPredicate([N](const FString& S) { return S == N; }); return I >= 0 ? Vals[I] : Def; }
};
struct FGeneric : FObject
{
    TArray<FRow> Rows;
    const FRow* Find(const TCHAR* Sig, int32 Nth = 0) const { for (const FRow& R : Rows) if (R.Sig == Sig && Nth-- == 0) return &R; return nullptr; }
    double Get(const TCHAR* Sig, const TCHAR* Field, double Def = 0) const { const FRow* R = Find(Sig); return R ? R->Get(Field, Def) : Def; }
};

// Registry: every typed signature registers one function; the "Forms" check walks it.
struct FReg
{
    using FFn = TFunction<bool(const UNvGameReader&, const FNvRecord&, TArray<FNvField>&, FString&)>;
    static TMap<FString, FFn>& All() { static TMap<FString, FFn> M; return M; }
    FReg(const TCHAR* Sig, FFn Fn) { All().Add(Sig, MoveTemp(Fn)); }
};
// Proof registry: every decoded field carries one mark. CODE = the game's own loader/struct confirms offset, size and meaning;
// DOCS2 = two independent documents agree (xEdit + fopdoc/ByroRedux) and the file statistics are sane; UNPROVEN = anything else (kept raw, listed by -Check Unproven).
// The "Forms" check prints the per-type counts. Fields: "SUB name;SUB name;..." (SUB = 4-character subrecord).
struct FProofReg
{
    struct FRow { FString Type, Field, Mark, Src; };
    static TArray<FRow>& All() { static TArray<FRow> A; return A; }
    FProofReg(const TCHAR* Type, const TCHAR* Mark, const TCHAR* Src, const TCHAR* Fields)
    {
        TArray<FString> L; FString(Fields).ParseIntoArray(L, TEXT(";"));
        for (const FString& F : L) All().Add({Type, F.TrimStartAndEnd(), Mark, Src});
        if (FCString::Strcmp(Mark, TEXT("UNPROVEN")) == 0) for (const FString& F : L) FNvUnproven::All().Add({TEXT("Forms"), FString(Type) + TEXT(".") + F.TrimStartAndEnd(), Src});
    }
};
#define NV_CAT2(A, B) A##B
#define NV_CAT(A, B) NV_CAT2(A, B)
#define NV_PROOF(TYPE, MARK, SRC, FIELDS) static NvForms::FProofReg NV_CAT(GNvProof_, __LINE__)(TEXT(TYPE), TEXT(MARK), TEXT(SRC), TEXT(FIELDS))
#define NV_UNPROVEN(TYPE, FIELDS, SEARCHED) static NvForms::FProofReg NV_CAT(GNvProof_, __LINE__)(TEXT(TYPE), TEXT("UNPROVEN"), TEXT(SEARCHED), TEXT(FIELDS))
#define NV_FORM(SIG, T, Fn) static NvForms::FReg NV_CAT(GNvReg_, __LINE__)(TEXT(SIG), [](const UNvGameReader& R, const FNvRecord& Rec, TArray<FNvField>& Un, FString& E) { T Out; const bool Ok = Fn(R, Rec, Out, E); Un = MoveTemp(Out.Unparsed); return Ok; })

// Walks the subrecords once. Handler(X,Sig,Field,Index)->bool consumed. Then EDID/FULL, then T::TakeCommon, else Unparsed.
template<class T, class H>
bool Drive(const UNvGameReader& R, const FNvRecord& Rec, const TCHAR* Types, T& Out, FString& Err, H&& Handler)
{
    Err.Empty();
    if (!(FString(TEXT("|")) + Types + TEXT("|")).Contains(TEXT("|") + Rec.Signature + TEXT("|"))) { Err = FString::Printf(TEXT("%s is not one of %s"), *Rec.Signature, Types); return false; }
    Out.FormId = Rec.FormId; Out.Type = Rec.Signature; Out.Plugin = Rec.Plugin; Out.RecFlags = Rec.Flags;
    FCtx X(R, Rec);
    for (int32 I = 0; I < Rec.Fields.Num(); ++I)
    {
        const FNvField& F = Rec.Fields[I]; const uint32 S = SigOf(F.Signature);
        bool Took = Handler(X, S, F, I);
        if (!Took) { if (S == K("EDID")) { Out.EditorId = X.Str(F); Took = true; } else if (S == K("FULL")) { Out.Name = X.Str(F); Took = true; } else Took = Out.TakeCommon(X, S, F); }
        if (!Took) Out.Unparsed.Add(F);
        if (!X.Err.IsEmpty()) { Err = FString::Printf(TEXT("%08X %s: %s"), uint32(Rec.FormId), *Rec.Signature, *X.Err); return false; }
    }
    return true;
}
// Handler that takes nothing (pure EDID/FULL/common forms).
struct FNone { bool operator()(FCtx&, uint32, const FNvField&, int32) const { return false; } };

// ================================================================ WORLD
struct FWorldspace : FForm
{
    int64 Parent = 0; uint16 ParentFlags = 0; bool HasParent = false;
    int64 Climate = 0, Water = 0, LodWater = 0, ImageSpace = 0, Music = 0, EncounterZone = 0; float LodWaterHeight = 0;
    float DefaultLandHeight = 0, DefaultWaterHeight = 0; FString MapIcon;
    int32 MapUsableWidth = 0, MapUsableHeight = 0; int16 MapNWCellX = 0, MapNWCellY = 0, MapSECellX = 0, MapSECellY = 0; TArray<float> MapExtra;
    float MapScale = 1, MapOffsetX = 0, MapOffsetY = 0;
    uint8 Flags = 0;  // bit values (xEdit + fopdoc agree; 0x01 small world is CODE: TESWorldSpace::GetSmallWorld): 1 small world, 2 can't fast travel, 16 no LOD water, 32 no LOD noise, 64 don't allow NPC fall damage, 128 needs water adjustment
    float ObjectMinX = 0, ObjectMinY = 0, ObjectMaxX = 0, ObjectMaxY = 0;   // NAM0/NAM9: world units in the files (e.g. -266200); +-FLT_MAX = unset; fopdoc: /4096 = cells (UNPROVEN)
    FString CanopyShadow, WaterNoise; TArray<uint8> OffsetData /*OFST*/;
    struct FImpactSwap { uint32 Material = 0; int64 Old = 0, New = 0; }; TArray<FImpactSwap> ImpactSwaps;
};
struct FCellLighting { FColor Ambient, Directional, Fog; float FogNear = 0, FogFar = 0; int32 DirectionalRotXY = 0, DirectionalRotZ = 0; float DirectionalFade = 0, FogClip = 0, FogPower = 0; TArray<uint8> Extra; /* bytes after the 40 xEdit lists; the game reads 44 */ };
struct FCell : FForm
{
    uint8 Flags = 0;  // 1 interior, 2 has water, 4 can't travel from here, 8 no LOD water, 32 public place, 64 hand changed, 128 behave like exterior
    bool IsInterior() const { return (Flags & 1) != 0; }
    bool HasGrid = false; int32 GridX = 0, GridY = 0; uint32 GridFlags = 0;   // GridFlags: low 4 bits = force-hide-land quadrants (xEdit/fopdoc); the files also hold high-bit values such as 0xFFFFFF04 (UNPROVEN)
    TOptional<FCellLighting> Lighting; TArray<FString> FootstepMaterials;
    int64 LightTemplate = 0; uint32 LightInherit = 0;
    TOptional<float> WaterHeight; FString WaterNoise; TArray<int64> Regions;
    int64 ImageSpace = 0, EncounterZone = 0, Climate = 0, Water = 0, AcousticSpace = 0, Music = 0;
    int64 Owner = 0, OwnerGlobal = 0; TOptional<int32> OwnerRank;
    TArray<uint8> UnusedXcet, UnusedXcmt;
};
struct FLandLayer { bool IsBase = false; int64 Texture = 0; uint8 Quadrant = 0; uint16 Layer = 0; struct FAlpha { uint16 Position = 0; float Opacity = 0; }; TArray<FAlpha> Alpha; };
struct FLand : FForm
{
    uint32 Flags = 0;
    TArray<int8> Normals;       // VNML: 33*33 x (x,y,z) signed bytes
    float HeightOffset = 0; TArray<int8> Heights; uint8 HeightUnused[3] = {};  // VHGT: offset + 33*33 signed byte deltas
    TArray<uint8> Colors;       // VCLR: 33*33 x (r,g,b)
    TArray<FLandLayer> Layers;  // BTXT base layers (one per quadrant) and ATXT+VTXT alpha layers, in file order
};
// Port of the height decode: running row sums, then x8 to game units. Out is 33*33 heights, row-major.
void LandHeightGrid(const FLand& L, TArray<float>& Out);
struct FLandTexture : FForm { FString Icon; int64 TextureSet = 0; uint8 Material = 0, Friction = 0, Restitution = 0, SpecularExponent = 0; TArray<int64> Grasses; };
struct FTextureSet : FForm
{
    FBounds Bounds; bool HasBounds = false; FString Tex[6] /*TX00..TX05*/; uint16 Flags = 0;
    bool HasDecal = false; float DecalMinW = 0, DecalMaxW = 0, DecalMinH = 0, DecalMaxH = 0, DecalDepth = 0, DecalShininess = 0, DecalParallaxScale = 0; uint8 DecalParallaxPasses = 0, DecalFlags = 0; FColor DecalColor;
};
struct FActivateRef { int64 Ref = 0; float Delay = 0; };
struct FRef : FForm   // REFR ACHR ACRE PGRE PMIS PBEA
{
    int64 Base = 0, EncounterZone = 0;
    FVector Position = FVector::ZeroVector, RotationRadians = FVector::ZeroVector; float Scale = 1.f; bool HasTransform = false;
    bool Persistent = false, InitiallyDisabled = false, VisibleWhenDistant = false;   // from the record flags
    bool HasTeleport = false; int64 TeleportDoor = 0; FVector TeleportPosition = FVector::ZeroVector, TeleportRotation = FVector::ZeroVector; uint32 TeleportNoAlarm = 0;
    bool HasLock = false; uint8 LockLevel = 0; int64 LockKey = 0; uint8 LockFlags = 0; TArray<uint8> LockUnknown;
    bool HasEnableParent = false; int64 EnableParent = 0; uint8 EnableParentFlags = 0;  // 1 opposite of parent, 2 pop in
    int64 LinkedRef = 0; TArray<uint8> LinkedRefColor /*XCLP*/;
    int64 Owner = 0, OwnerGlobal = 0; TOptional<int32> OwnerRank;
    TOptional<int32> Count; TOptional<float> Radius, Health, Radiation, Charge; int64 AmmoType = 0; TOptional<int32> AmmoCount;
    bool HasRadio = false; float RadioRange = 0; uint32 RadioBroadcastType = 0; float RadioStatic = 0; int64 RadioPositionRef = 0;
    bool HasPrimitive = false; FVector PrimitiveBounds = FVector::ZeroVector; float PrimitiveColor[4] = {}; uint32 PrimitiveType = 0;
    TOptional<uint32> CollisionLayer; TOptional<FVector> BoundHalfExtents; bool IsMultiBoundPrimitive = false;
    bool HasNavDoor = false; int64 NavDoorNavmesh = 0; int16 NavDoorTriangle = 0;
    bool IsMapMarker = false; uint8 MapMarkerFlags = 0; FString MapMarkerName; uint8 MapMarkerType = 0; int64 MapMarkerReputation = 0;
    bool IsAudioMarker = false; FString AudioMarkerName; int64 AudioLocation = 0; uint32 AudioFlags = 0; float AudioLayer2 = 0, AudioLayer3 = 0;
    TOptional<uint32> SpecialRenderFlags; TArray<uint8> SpecialRenderData; int64 TargetRef = 0, MerchantContainer = 0, Emittance = 0, MultiBoundRef = 0;
    TOptional<int32> LevelModifier;
    bool HasPatrol = false; float PatrolIdleTime = 0; bool PatrolMarker = false; int64 PatrolIdle = 0, PatrolTopic = 0; TArray<FNvField> PatrolScript;
    FString ActivationPrompt; TOptional<uint8> ParentActivateOnly; TArray<FActivateRef> ActivateParents;
    TOptional<uint32> ActionFlags; bool OpenByDefault = false, IgnoredBySandbox = false;
    struct FWaterRef { int64 Ref = 0; uint32 Type = 0; }; TArray<FWaterRef> ReflectedBy; TArray<int64> LitWater; struct FDecalLink { int64 Ref = 0; TArray<uint8> Unknown; }; TArray<FDecalLink> LinkedDecals;
    TArray<uint8> Ragdoll /*XRGD*/, RagdollBipedData /*XRGB*/, LodData /*XLOD*/; TArray<int64> PortalRooms /*XPOD*/; TArray<uint8> PortalData /*XPTL*/, OcclusionPlane /*XOCP*/;
    TOptional<uint8> SpeedTreeSeed; uint16 LinkedRoomCount = 0; TArray<uint8> RoomHeaderUnknown; TArray<int64> LinkedRooms, LinkedOcclusionPlanes;
};
struct FWorldObject : FObject  // STAT SCOL ACTI TACT DOOR CONT FURN LIGH TREE GRAS MSTT ADDN PWAT IDLM
{
    int64 SoundLooping = 0, SoundActivation = 0, SoundOpen = 0, SoundClose = 0, SoundRandom = 0, RadioTemplate = 0, RadioStation = 0, WaterType = 0, VoiceType = 0;
    FString ActivationPrompt;
    TOptional<uint8> DoorFlags;                  // 2 automatic door, 4 hidden, 8 minimal use, 16 sliding door
    TOptional<uint8> ContainerFlags; float Weight = 0;  // CONT: 2 respawns
    TArray<uint8> MarkerFlags;                   // FURN MNAM
    TOptional<uint8> OnLocalMap; int8 PassthroughSound = 0; bool HasPassthrough = false;
    struct FLight { int32 Time = 0; uint32 Radius = 0; FColor Color; uint32 Flags = 0; float FalloffExponent = 0, Fov = 0; uint32 Value = 0; float Weight = 0; }; TOptional<FLight> Light; TOptional<float> FadeValue;
    TArray<uint32> TreeSeeds; struct FTree { float LeafCurvature = 0, MinLeafAngle = 0, MaxLeafAngle = 0, BranchDimming = 0, LeafDimming = 0; int32 ShadowRadius = 0; float RockSpeed = 0, RustleSpeed = 0; }; TOptional<FTree> Tree; TOptional<FVector2D> Billboard;
    struct FGrass { uint8 Density = 0, MinSlope = 0, MaxSlope = 0; uint16 UnitFromWaterAmount = 0; uint32 UnitFromWaterType = 0; float PositionRange = 0, HeightRange = 0, ColorRange = 0, WavePeriod = 0; uint8 Flags = 0; }; TOptional<FGrass> Grass;
    int32 NodeIndex = 0; uint16 ParticleCap = 0; TArray<uint8> AddonUnknown; uint32 WaterFlags = 0; int64 WaterRef = 0;
    struct FPart { int64 Static = 0; struct FPlace { FVector Pos = FVector::ZeroVector, Rot = FVector::ZeroVector; float Scale = 1; }; TArray<FPlace> Places; }; TArray<FPart> Parts;  // SCOL
    uint8 IdleFlags = 0; uint8 IdleCount = 0; float IdleTimer = 0; TArray<int64> IdleAnims;
    bool IsContainer() const { return Type == TEXT("CONT"); }
};
struct FWater : FForm
{
    FString NoiseMap, MaterialId; uint8 Opacity = 0, Flags = 0; int64 Sound = 0, ActorEffect = 0; uint16 Damage = 0;
    // Visual data (DNAM, or the long old-format DATA): Rest holds every 4-byte word in file order (colour words as raw bits);
    // the names below are the leading words (4 unknown floats, SunPower, Reflectivity, Fresnel, 4 unused, FogNear, FogFar, 3 colours).
    float SunPower = 0, Reflectivity = 0, Fresnel = 0, AboveFogNear = 0, AboveFogFar = 0; FColor Shallow, Deep, Reflection; TArray<float> Rest; bool HasVisual = false;
    int64 RelatedDay = 0, RelatedNight = 0, RelatedUnder = 0;
};
struct FClimate : FForm
{
    struct FWeatherEntry { int64 Weather = 0; int32 Chance = 0; int64 Global = 0; }; TArray<FWeatherEntry> Weathers;
    FString SunTexture, SunGlareTexture; FModel Model;
    uint8 SunriseBegin = 0, SunriseEnd = 0, SunsetBegin = 0, SunsetEnd = 0, Volatility = 0, MoonPhaseLengthAndFlags = 0;  // TNAM, in 10-minute units
};
struct FWeather : FForm
{
    int64 ImageSpace[7] = {};  // sunrise, day, sunset, night, high noon, midnight (+1 spare), IMAD image-space MODIFIER forms (landing check: 100%) ("\0IAD".."\6IAD" and MNAM)
    FString CloudTexture[5] = {};  // DNAM(0) CNAM(1) ANAM(2) BNAM(3) ENAM(4)
    FModel Precipitation; uint32 MaxCloudLayers = 0; TArray<uint8> CloudSpeed;
    TArray<uint32> CloudColors;     // PNAM: 4 layers x 6 times, RGBA packed
    TArray<uint32> Colors;          // NAM0: 10 colour kinds x 6 times (sunrise,day,sunset,night,high noon,midnight)
    TArray<float> FogDistances;     // FNAM: day near/far, night near/far, (+day power, night power)
    TArray<float> Hdr;              // HNAM: 14 floats
    TArray<uint8> ImageSpaceParams; // INAM (304 bytes, kept raw)
    uint8 WindSpeed = 0, TransDelta = 0, SunGlare = 0, SunDamage = 0, PrecipBeginFadeIn = 0, PrecipEndFadeOut = 0, ThunderBeginFadeIn = 0, ThunderEndFadeOut = 0, ThunderFrequency = 0, Flags = 0; FColor LightningColor;
    struct FSound { int64 Sound = 0; uint32 Type = 0; }; TArray<FSound> Sounds;
};
struct FRegionEntry
{
    uint32 Type = 0; uint8 Override = 0, Priority = 0;   // RDAT (type 2 objects,3 weather,4 map,5 land,6 grass,7 sound)
    struct FObjectRow { int64 Object = 0; uint16 ParentIndex = 0; float Density = 0; uint8 Clustering = 0, MinSlope = 0, MaxSlope = 0, Flags = 0; uint16 RadiusWrtParent = 0, Radius = 0; float MinHeight = 0, MaxHeight = 0, Sink = 0, SinkVariance = 0, SizeVariance = 0; uint16 AngleX = 0, AngleY = 0, AngleZ = 0; }; TArray<FObjectRow> Objects;
    FString MapName; struct FGrassRow { int64 Grass = 0; uint32 Unknown = 0; }; TArray<FGrassRow> Grasses;
    TOptional<uint32> MusicType; int64 Music = 0, IncidentalMediaSet = 0; TArray<int64> BattleMediaSets;
    struct FSoundRow { int64 Sound = 0; uint32 Flags = 0, Chance = 0; }; TArray<FSoundRow> Sounds;
    struct FWeatherRow { int64 Weather = 0; uint32 Chance = 0; int64 Global = 0; }; TArray<FWeatherRow> Weathers; TArray<int64> Imposters;
};
struct FRegion : FForm
{
    FString Icon; FColor MapColor; int64 Worldspace = 0;
    struct FArea { uint32 EdgeFalloff = 0; TArray<FVector2D> Points; }; TArray<FArea> Areas;  // RPLI + RPLD
    TArray<FRegionEntry> Entries;
};
struct FNavTriangle { uint16 V[3] = {}; int16 Edge[3] = {}; uint16 Flags = 0, CoverFlags = 0; };
struct FNavMesh : FForm
{
    uint32 Version = 0; int64 Cell = 0; uint32 VertexCountDeclared = 0, TriangleCountDeclared = 0, EdgeLinkCountDeclared = 0, CoverCountDeclared = 0, DoorLinkCountDeclared = 0;
    TArray<FVector> Vertices; TArray<FNavTriangle> Triangles; TArray<uint16> Cover; bool FlaggedBad = false;  // the game strips 0x10000000 from the triangle count and flags the mesh bad
    
    struct FDoorLink { int64 Door = 0; uint16 Triangle = 0; }; TArray<FDoorLink> DoorLinks;
    struct FEdgeLink { uint32 Type = 0; int64 Navmesh = 0; uint16 Triangle = 0; }; TArray<FEdgeLink> EdgeLinks;
    bool HasGrid = false; uint32 GridDivisor = 0; float GridMaxX = 0, GridMaxY = 0; FVector GridMin = FVector::ZeroVector, GridMax = FVector::ZeroVector; TArray<TArray<uint16>> GridCells;
};
struct FNavInfo : FForm
{
    uint32 Version = 0;
    struct FEntry { uint32 Flags = 0; int64 Navmesh = 0, Location = 0; int16 GridY = 0, GridX = 0; FVector Approx = FVector::ZeroVector; bool IsIsland = false; FVector IslandMin = FVector::ZeroVector, IslandMax = FVector::ZeroVector; TArray<FVector> IslandVertices; TArray<FIntVector> IslandTriangles; float PreferredPercent = 0; };
    TArray<FEntry> Entries;
    struct FConnection { int64 Navmesh = 0; TArray<int64> Standard, Preferred, DoorLinks; }; TArray<FConnection> Connections;
};
struct FLoadScreen : FForm
{
    FString Icon, Description; int64 LoadScreenType = 0;
    struct FLoc { int64 Direct = 0, World = 0; int16 GridY = 0, GridX = 0; }; TArray<FLoc> Locations;
};

bool NvReadWorldspace(const UNvGameReader&, const FNvRecord&, FWorldspace& Out, FString& Error);
bool NvReadCell(const UNvGameReader&, const FNvRecord&, FCell& Out, FString& Error);
bool NvReadLand(const UNvGameReader&, const FNvRecord&, FLand& Out, FString& Error);
bool NvReadLandTexture(const UNvGameReader&, const FNvRecord&, FLandTexture& Out, FString& Error);
bool NvReadTextureSet(const UNvGameReader&, const FNvRecord&, FTextureSet& Out, FString& Error);
bool NvReadRef(const UNvGameReader&, const FNvRecord&, FRef& Out, FString& Error);
bool NvReadWorldObject(const UNvGameReader&, const FNvRecord&, FWorldObject& Out, FString& Error);
bool NvReadWater(const UNvGameReader&, const FNvRecord&, FWater& Out, FString& Error);
bool NvReadClimate(const UNvGameReader&, const FNvRecord&, FClimate& Out, FString& Error);
bool NvReadWeather(const UNvGameReader&, const FNvRecord&, FWeather& Out, FString& Error);
bool NvReadRegion(const UNvGameReader&, const FNvRecord&, FRegion& Out, FString& Error);
bool NvReadNavMesh(const UNvGameReader&, const FNvRecord&, FNavMesh& Out, FString& Error);
bool NvReadNavInfo(const UNvGameReader&, const FNvRecord&, FNavInfo& Out, FString& Error);
bool NvReadLoadScreen(const UNvGameReader&, const FNvRecord&, FLoadScreen& Out, FString& Error);
// ================================================================ ACTORS
struct FFactionRank { int64 Faction = 0; int8 Rank = 0; };
struct FAIData { uint8 Aggression = 0, Confidence = 0, EnergyLevel = 0, Responsibility = 0, Mood = 0; uint32 Services = 0; int8 Teaches = 0; uint8 MaxTrainingLevel = 0; int8 Assistance = 0; uint8 AggroRadiusBehavior = 0; int32 AggroRadius = 0; };
struct FActor : FObject   // NPC_ and CREA
{
    // ACBS
    bool HasConfig = false; uint32 ConfigFlags = 0; uint16 Fatigue = 0, BarterGold = 0 /*file value; the game overwrites it with 0 after loading (TESNPC ACBS case): do not use for vendors*/, LevelRaw = 0; bool UsesLevelMult = false; float LevelMult = 0;
    uint16 CalcMin = 0, CalcMax = 0, SpeedMultiplier = 0; float Karma = 0; int16 DispositionBase = 0; uint16 TemplateFlags = 0;
    TArray<FFactionRank> Factions; int64 DeathItem = 0, Voice = 0, Template = 0, Race = 0, Class = 0, CombatStyle = 0, BodyPartData = 0, InheritsSoundsFrom = 0, ImpactDataset = 0, MeleeWeaponList = 0;
    TArray<int64> Packages; TArray<FString> Animations /*KFFZ*/, ModelList /*NIFZ*/; TArray<uint8> ModelListTextures /*NIFT*/;
    bool HasAI = false; FAIData AI;
    // NPC_: DATA base health + SPECIAL (Strength Perception Endurance Charisma Intelligence Agility Luck), DNAM skills.
    int32 BaseHealth = 0; uint8 Special[7] = {};
    uint8 SkillValues[14] = {}, SkillOffsets[14] = {};   // Barter, Big Guns, Energy Weapons, Explosives, Lockpick, Medicine, Melee Weapons, Repair, Science, Guns, Sneak, Speech, Survival, Unarmed
    TArray<uint8> DataUnused; TArray<int64> HeadParts; int64 Hair = 0, Eyes = 0; float HairLength = 0; FColor HairColor; uint32 ImpactMaterial = 0;
    TArray<uint8> FaceGenGeometrySym /*FGGS*/, FaceGenGeometryAsym /*FGGA*/, FaceGenTexture /*FGTS*/; uint16 Nam5Unknown = 0; float Height = 0.f /*src: TESNPC::ResetFormData 0x00601570 sets 0; InitItem then uses the race height*/, Weight = 1.f;
    // CREA: DATA
    uint8 CreatureType = 0, CombatSkill = 0, MagicSkill = 0, StealthSkill = 0; int16 Health = 0, Damage = 0; uint8 AttackReach = 0;
    float TurningSpeed = 0, BaseScale = 1.f, FootWeight = 0; uint32 SoundLevel = 0;
    struct FSoundType { uint32 Type = 0; struct FEntry { int64 Sound = 0; uint8 Chance = 0; }; TArray<FEntry> Sounds; }; TArray<FSoundType> SoundTypes;
    bool IsCreature() const { return Type == TEXT("CREA"); }
};
struct FRelation { int64 Faction = 0; int32 Modifier = 0; uint32 CombatReaction = 0; };
struct FRace : FForm
{
    FString Description; TArray<FRelation> Relations;
    struct FSkillBoost { int8 Skill = 0; int8 Boost = 0; }; TArray<FSkillBoost> SkillBoosts; float Height[2] = {}, Weight[2] = {}; uint32 Flags = 0; TArray<uint8> DataUnused;  // [0] male [1] female
    int64 Older = 0, Younger = 0, Voice[2] = {}, DefaultHair[2] = {}; uint8 DefaultHairColor[2] = {}; float FaceGenMainClamp = 0, FaceGenFaceClamp = 0; TArray<uint8> Attr;
    struct FPart { uint32 Index = 0; FString Icon; FModel Model; }; TArray<FPart> HeadParts[2], BodyParts[2];
    TArray<int64> Hairs, Eyes;
    struct FFaceGen { TArray<uint8> GeometrySym, GeometryAsym, Texture; uint16 Unknown = 0; }; FFaceGen FaceGen[2];
    bool HasHeadMarker = false, HasBodyMarker = false, HasNam2Marker = false;
};
struct FFaction : FForm
{
    TArray<FRelation> Relations; uint8 Flags1 = 0, Flags2 = 0; float Unused = 0; int64 Reputation = 0;
    struct FRank { int32 Rank = 0; FString Male, Female, Insignia; }; TArray<FRank> Ranks;
};
struct FClass : FForm { FString Description, Icon; int32 TagSkills[4] = {}; uint32 Flags = 0, Services = 0; int8 Teaches = 0; uint8 MaxTrainingLevel = 0; TArray<uint8> Attributes; };
struct FLeveled : FObject   // LVLN LVLC LVLI
{
    uint8 ChanceNone = 0, Flags = 0; int64 Global = 0;  // Flags: 1 calc from all levels <= PC level, 2 calc for each item in count, 4 use all
    struct FEntry { int16 Level = 0; int64 Ref = 0; int16 Count = 0; bool HasExtra = false; int64 ExtraOwner = 0; uint32 ExtraGlobalOrRank = 0; float ExtraCondition = 0; }; TArray<FEntry> Entries;
};
struct FPackage : FObject
{
    uint32 GeneralFlags = 0; uint8 PackageType = 0; uint16 BehaviorFlags = 0, TypeFlags = 0; bool HasData = false;
    struct FLoc { int32 Type = 0; uint32 Value = 0; int32 Radius = 0; };   // Value is a form id (resolved) for the reference/cell/object-id location types
    TArray<FLoc> Location1, Location2;
    struct FSchedule { int8 Month = 0, DayOfWeek = 0, Date = 0, Time = 0; uint32 Duration = 0; }; bool HasSchedule = false; FSchedule Schedule;
    struct FTarget { int32 Type = 0; uint32 Value = 0; int32 CountOrDistance = 0; float Unknown = 0; }; TArray<FTarget> Target1, Target2;
    uint8 IdleFlags = 0; uint8 IdleCount = 0; float IdleTimer = 0; TArray<int64> IdleAnims; int64 CombatStyle = 0;
    bool EatMarker = false, UseItemMarker = false, AmbushMarker = false; TOptional<uint32> EscortDistance; TOptional<float> FollowTriggerRadius; TOptional<uint8> PatrolRepeatable;
    struct FUseWeapon { uint32 Flags = 0; uint8 FireRate = 0, FireCount = 0; uint16 NumberOfBursts = 0, ShootsMin = 0, ShootsMax = 0; float PauseMin = 0, PauseMax = 0; }; TOptional<FUseWeapon> UseWeapon;
    struct FDialogue { float Fov = 0; int64 Topic = 0; uint32 Flags = 0, Type = 0; TArray<uint8> Unknown; }; TOptional<FDialogue> Dialogue;
    struct FEvent { bool Present = false; int64 Idle = 0, Topic = 0; TArray<FNvField> Script; }; FEvent OnBegin, OnEnd, OnChange;
};
struct FCombatStyle : FForm
{
    // CSTD advanced standard
    uint8 DodgeChance = 0, LeftRightChance = 0; float DodgeLRTimerMin = 0, DodgeLRTimerMax = 0, DodgeFwdTimerMin = 0, DodgeFwdTimerMax = 0, DodgeBackTimerMin = 0, DodgeBackTimerMax = 0, IdleTimerMin = 0, IdleTimerMax = 0;
    uint8 BlockChance = 0, AttackChance = 0; float RecoilStaggerBonus = 0, UnconsciousBonus = 0, HandToHandBonus = 0; uint8 PowerAttackChance = 0; float PowerRecoilBonus = 0, PowerUnconsciousBonus = 0;
    uint8 PowerNormal = 0, PowerForward = 0, PowerBack = 0, PowerLeft = 0, PowerRight = 0; float HoldTimerMin = 0, HoldTimerMax = 0; uint16 Flags = 0; uint8 AcrobaticDodgeChance = 0, RushingAttackChance = 0; float RushingAttackDistanceMult = 0;
    bool HasStandard = false;
    // CSAD advanced: 21 floats in file order (dodge fatigue mod mult/base, encumb speed mod base/mult, dodge under attack, dodge not under attack, dodge back x2, dodge fwd x2, block skill mult/base, block x2, attack skill mult/base, attack x2, attack during block, power att fatigue base/mult)
    TArray<float> Advanced;
    // CSSD simple
    bool HasSimple = false; float CoverSearchRadius = 0, TakeCoverChance = 0, WaitTimerMin = 0, WaitTimerMax = 0, WaitToFireMin = 0, WaitToFireMax = 0, FireTimerMin = 0, FireTimerMax = 0, RangedRangeMultMin = 0;
    uint32 WeaponRestrictions = 0; float RangedRangeMultMax = 0, MaxTargetingFov = 0, CombatRadius = 0, SemiAutoDelayMultMin = 0, SemiAutoDelayMultMax = 0;
};
struct FCharPart : FObject { uint8 Flags = 0; bool HasFlags = false; TArray<int64> ExtraParts; };   // EYES HAIR HDPT VTYP
struct FBodyPartData : FObject
{
    struct FPart
    {
        FString Name, Node, VatsTarget, IkStartNode, LimbModel, GoreBone; TArray<uint8> LimbModelHashes; bool HasNode = false;
        float DamageMult = 0; uint8 Flags = 0; int8 PartType = 0; uint8 HealthPercent = 0; int8 ActorValue = 0; uint8 ToHitChance = 0, ExplosionChance = 0; uint16 DebrisCount = 0;
        int64 Debris = 0, Explosion = 0; float TrackingMaxAngle = 0, DebrisScale = 0; int32 SeverableDebrisCount = 0; int64 SeverableDebris = 0, SeverableExplosion = 0; float SeverableDebrisScale = 0;
        FVector GorePosition = FVector::ZeroVector, GoreRotation = FVector::ZeroVector; int64 SeverableImpactDataSet = 0, ExplodableImpactDataSet = 0; uint8 SeverableDecalCount = 0, ExplodableDecalCount = 0; float LimbReplacementScale = 0;
    };
    TArray<FPart> Parts; int64 Ragdoll = 0;
};
struct FIdle : FObject { int64 Parent = 0, Previous = 0; bool HasAnimations = false; uint8 GroupSection = 0, LoopMin = 0, LoopMax = 0; int16 ReplayDelay = 0; uint8 Flags = 0; bool HasData = false; };
struct FAnimObject : FObject { int64 Animation = 0; };

bool NvReadActor(const UNvGameReader&, const FNvRecord&, FActor& Out, FString& Error);   // NPC_ and CREA
bool NvReadRace(const UNvGameReader&, const FNvRecord&, FRace& Out, FString& Error);
bool NvReadFaction(const UNvGameReader&, const FNvRecord&, FFaction& Out, FString& Error);
bool NvReadClass(const UNvGameReader&, const FNvRecord&, FClass& Out, FString& Error);
bool NvReadLeveled(const UNvGameReader&, const FNvRecord&, FLeveled& Out, FString& Error);   // LVLN LVLC LVLI
bool NvReadPackage(const UNvGameReader&, const FNvRecord&, FPackage& Out, FString& Error);
bool NvReadCombatStyle(const UNvGameReader&, const FNvRecord&, FCombatStyle& Out, FString& Error);
bool NvReadCharPart(const UNvGameReader&, const FNvRecord&, FCharPart& Out, FString& Error);   // EYES HAIR HDPT VTYP
bool NvReadBodyPartData(const UNvGameReader&, const FNvRecord&, FBodyPartData& Out, FString& Error);
bool NvReadIdle(const UNvGameReader&, const FNvRecord&, FIdle& Out, FString& Error);
bool NvReadAnimObject(const UNvGameReader&, const FNvRecord&, FAnimObject& Out, FString& Error);

// ================================================================ ITEMS
struct FWeaponData   // WEAP DNAM, file order (xEdit offsets in comments)
{
    uint32 AnimationType = 0; float AnimationMultiplier = 0, Reach = 0;                         // 0 4 8
    uint8 Flags1 = 0, GripAnimation = 0, AmmoUse = 0, ReloadAnimation = 0;                      // 12..15
    float MinSpread = 0, Spread = 0, SightFov = 0; int64 Projectile = 0;                          // 16 20 28 36
    uint8 BaseVatsToHitChance = 0, AttackAnimation = 0, ProjectileCount = 0, EmbeddedWeaponActorValue = 0;  // 40..43
    float MinRange = 0, MaxRange = 0; uint32 OnHit = 0, Flags2 = 0;                               // 44 48 52 56
    float AnimationAttackMultiplier = 0, FireRate = 0, OverrideActionPoints = 0, RumbleLeft = 0, RumbleRight = 0, RumbleDuration = 0, OverrideDamageToWeaponMult = 0;  // 60..84
    float AttackShotsPerSec = 0, ReloadTime = 0, JamTime = 0, AimArc = 0; int32 Skill = 0; uint32 RumblePattern = 0; float RumbleWavelength = 0, LimbDamageMult = 0;  // 88..116
    int32 ResistType = 0; float SightUsage = 0, SemiAutoFireDelayMin = 0, SemiAutoFireDelayMax = 0, Unknown136 = 0;   // 120..136
    uint32 EffectMod[3] = {}; float ValueA[3] = {}; uint32 PowerAttackAnimationOverride = 0, StrengthReq = 0; uint8 Unknown1 = 0, ReloadAnimationMod = 0; uint8 Unknown2[2] = {};
    float RegenRate = 0, KillImpulse = 0, ValueB[3] = {}, ImpulseDist = 0; uint32 SkillReq = 0;
};
struct FWeapon : FObject
{
    int32 Value = 0, Health = 0; float Weight = 0; int16 BaseDamage = 0; uint8 ClipSize = 0; bool HasData = false;   // DATA
    bool HasDnam = false; FWeaponData Dnam;
    bool HasCrit = false; uint16 CritDamage = 0; float CritPercentMult = 0; uint8 CritFlags = 0; int64 CritEffect = 0;   // CRDT
    bool HasVats = false; int64 VatsEffect = 0; float VatsSkill = 0, VatsDamageMult = 0, VatsAp = 0; uint8 VatsSilent = 0, VatsModRequired = 0;
    uint32 SoundLevel = 0; int64 Ammo = 0 /*NAM0: AMMO or FLST*/, ScopeEffect = 0, ImpactDataSet = 0, FirstPersonModel = 0;
    FString ModelMods[7] /*MWD1..MWD7*/; int64 FirstPersonModelMods[7] = {} /*WNM1..WNM7*/; int64 WeaponMods[3] = {} /*WMI1..3*/;
    FString VatsAttackName, EmbeddedWeaponNode;
    int64 SoundShoot3D = 0, SoundShootDist = 0, SoundShoot2D = 0, SoundShootLooping = 0, SoundSwingOrNoAmmo = 0, SoundBlock = 0, SoundIdle = 0, SoundEquip = 0, SoundUnequip = 0;
    int64 SoundMod1Shoot3D = 0, SoundMod1ShootDist = 0, SoundMod1Shoot2D = 0;
};
struct FAmmo : FObject
{
    bool HasData = false; float Speed = 0; uint8 Flags = 0; int32 Value = 0; uint8 ClipRounds = 0;   // DATA
    bool HasData2 = false; uint32 ProjectilesPerShot = 0; int64 Projectile = 0; float Weight = 0; int64 ConsumedAmmo = 0; float ConsumedPercentage = 0;   // DAT2
    FString ShortName, Abbreviation; TArray<int64> AmmoEffects;
};
struct FArmor : FObject   // ARMO ARMA
{
    uint32 BipedFlags = 0; uint8 GeneralFlags = 0; bool HasBiped = false;
    int32 Value = 0, HealthOrMaxCondition = 0; float Weight = 0; bool HasData = false;
    int16 DamageResistRaw = 0; float DamageResist = 0 /*raw/100*/, DamageThreshold = 0; uint16 ArmorFlags = 0; bool HasDnam = false;
    uint32 OverridesAnimationSounds = 0; struct FAnimSound { int64 Sound = 0; uint8 Chance = 0; uint32 Type = 0; }; TArray<FAnimSound> AnimationSounds; int64 AnimationSoundsTemplate = 0; FString RagdollConstraintTemplate;
};
struct FItemForm : FObject   // MISC KEYM ALCH BOOK NOTE IMOD INGR COBJ CHIP CMNY CCRD CDCK
{
    int32 Value = 0; float Weight = 0; bool HasData = false; int64 SoundRandom = 0;
    uint8 EnitFlags = 0; int64 WithdrawalEffect = 0; float AddictionChance = 0; int64 SoundConsume = 0; bool HasEnit = false;     // ALCH / INGR ENIT
    uint8 BookFlags = 0; int8 BookSkill = 0;                                                                                       // BOOK
    uint8 NoteType = 0; TArray<int64> NoteQuests; FString NoteTexture, NoteText; int64 NoteTopic = 0, NoteSound = 0, NoteActor = 0;  // NOTE: type 0 sound, 1 text, 2 image, 3 voice
    FString CardFace, CardBack; uint32 CardSuit = 0, CardValue = 0; TArray<uint32> CardIntv; TArray<int64> DeckCards; uint32 DeckCount = 0; uint32 CaravanMoney = 0;   // CCRD / CDCK / CMNY
};
struct FProjectile : FObject
{
    bool HasData = false; uint16 Flags = 0, ProjType = 0; float Gravity = 0, Speed = 0, Range = 0; int64 Light = 0, MuzzleFlashLight = 0; float TracerChance = 0, ExplosionProximity = 0, ExplosionTimer = 0;
    int64 Explosion = 0, Sound = 0; float MuzzleFlashDuration = 0, FadeDuration = 0, ImpactForce = 0; int64 SoundCountdown = 0, SoundDisable = 0, DefaultWeaponSource = 0; FVector Rotation = FVector::ZeroVector; float BouncyMult = 0;
    FString MuzzleFlashModel; TArray<uint8> MuzzleFlashModelData; uint32 SoundLevel = 0;
};
struct FExplosion : FObject
{
    bool HasData = false; float Force = 0, Damage = 0, Radius = 0; int64 Light = 0, Sound1 = 0; uint32 Flags = 0; float IsRadius = 0; int64 ImpactDataSet = 0, Sound2 = 0;
    float RadiationLevel = 0, RadiationDissipation = 0, RadiationRadius = 0; uint32 SoundLevel = 0; int64 ImageSpaceModifier = 0, PlacedImpactObject = 0;
};
struct FMagicItem : FObject   // ENCH SPEL (effects are in FObject::Effects)
{
    uint32 MagicType = 0, Cost = 0, Level = 0; uint8 Flags = 0; bool HasData = false;   // ENIT (ENCH: type, 8 unused, flags) / SPIT (SPEL: type, cost, level, flags)
};
struct FMagicEffect : FObject
{
    bool HasData = false; uint32 Flags = 0; float BaseCost = 0; int64 AssociatedItem = 0; int32 ResistType = 0; uint16 CounterEffectCount = 0; int64 Light = 0; float ProjectileSpeed = 0;
    int64 EffectShader = 0, ObjectDisplayShader = 0, EffectSound = 0, BoltSound = 0, HitSound = 0, AreaSound = 0; float ConstantEffectEnchantFactor = 0, ConstantEffectBarterFactor = 0; uint32 Archetype = 0; int32 ActorValue = 0;
    TArray<int64> CounterEffects;
};
struct FFormList : FForm { TArray<int64> Forms; };
struct FRecipe : FForm
{
    TArray<FNvField> Conditions; bool HasData = false; int32 Skill = 0; uint32 Level = 0; int64 Category = 0, SubCategory = 0;
    struct FEntry { int64 Item = 0; uint32 Quantity = 0; }; TArray<FEntry> Ingredients, Outputs; uint8 Subcategory = 0 /*RCCT DATA*/;
};
struct FChallenge : FObject { bool HasData = false; uint32 ChallengeType = 0, Threshold = 0, ChallengeFlags = 0, Interval = 0; uint8 TypeData[8] = {}; int64 FormA = 0, FormB = 0; };   // SNAM / XNAM are "depends on type"
struct FAmmoEffect : FForm { uint32 EffectType = 0, Operation = 0; float Value = 0; };

bool NvReadWeapon(const UNvGameReader&, const FNvRecord&, FWeapon& Out, FString& Error);
bool NvReadAmmo(const UNvGameReader&, const FNvRecord&, FAmmo& Out, FString& Error);
bool NvReadArmor(const UNvGameReader&, const FNvRecord&, FArmor& Out, FString& Error);   // ARMO ARMA
bool NvReadItemForm(const UNvGameReader&, const FNvRecord&, FItemForm& Out, FString& Error);
bool NvReadProjectile(const UNvGameReader&, const FNvRecord&, FProjectile& Out, FString& Error);
bool NvReadExplosion(const UNvGameReader&, const FNvRecord&, FExplosion& Out, FString& Error);
bool NvReadMagicItem(const UNvGameReader&, const FNvRecord&, FMagicItem& Out, FString& Error);   // ENCH SPEL
bool NvReadMagicEffect(const UNvGameReader&, const FNvRecord&, FMagicEffect& Out, FString& Error);
bool NvReadFormList(const UNvGameReader&, const FNvRecord&, FFormList& Out, FString& Error);
bool NvReadRecipe(const UNvGameReader&, const FNvRecord&, FRecipe& Out, FString& Error);   // RCPE RCCT
bool NvReadChallenge(const UNvGameReader&, const FNvRecord&, FChallenge& Out, FString& Error);
bool NvReadAmmoEffect(const UNvGameReader&, const FNvRecord&, FAmmoEffect& Out, FString& Error);

// ================================================================ STORY
struct FLogEntry { uint8 Flags = 0; bool HasFlags = false; TArray<FNvField> Conditions; FString Text; TArray<FNvField> Script; int64 NextQuest = 0; };
struct FQuestStage { int16 Index = 0; TArray<FLogEntry> Entries; };
struct FQuestTarget { int64 Target = 0; uint8 Flags = 0; TArray<FNvField> Conditions; };
struct FQuestObjective { int32 Index = 0; FString Description; TArray<FQuestTarget> Targets; };
struct FQuest : FObject   // QUST (FObject::Script = SCRI, Icon = ICON, Conditions = quest start conditions)
{
    bool HasData = false; uint8 QuestFlags = 0, Priority = 0; float Delay = 0;   // flags (xEdit + fopdoc agree): 1 start game enabled, 4 allow repeated conversation topics, 8 allow repeated stages, 16 default script processing delay
    TArray<FQuestStage> Stages; TArray<FQuestObjective> Objectives;
};
struct FTopic : FForm
{
    struct FShared { int64 Info = 0; int32 Index = 0; }; struct FAdded { int64 Quest = 0; TArray<FShared> Shared; }; TArray<FAdded> AddedQuests;
    float Priority = 0; FString DumbResponse; bool HasData = false; uint8 TopicType = 0, TopicFlags = 0; TArray<uint8> InfoOrder /*INOM*/, InfoOrderAlt /*INOA*/; TArray<int64> OrphanSharedInfos /*INFC without QSTI*/; TArray<int32> OrphanSharedIndexes /*INFX without QSTI*/;
};
struct FResponse { uint32 EmotionType = 0; int32 EmotionValue = 0; uint8 ResponseNumber = 0; int64 Sound = 0; uint8 UseEmotionAnimation = 0; FString Text, ScriptNotes, Edits; int64 SpeakerAnimation = 0, ListenerAnimation = 0; };
struct FInfo : FForm
{
    bool HasData = false; uint8 InfoType = 0, NextSpeaker = 0, Flags1 = 0, Flags2 = 0;
    int64 Quest = 0, PreviousTopic = 0, PreviousInfo = 0, Speaker = 0, KnamActorValueOrPerk = 0, UnusedSound = 0; TArray<int64> AddTopics, LinkTo, LinkFrom, FollowUp;
    TArray<FResponse> Responses; TArray<FNvField> Conditions; TArray<FNvField> ScriptBegin, ScriptEnd; bool HasEndMarker = false; FString Prompt; TOptional<uint32> SpeechChallenge;
};
struct FScriptForm : FForm   // SCPT: SCHR header decoded; the whole subrecord stream kept raw in order
{
    uint32 RefCount = 0, CompiledSize = 0, VariableCount = 0; uint16 ScriptType = 0, ScriptFlags = 0; FString Source; TArray<FNvField> Script;
};
struct FGlobal : FForm { uint8 ValueType = 0; float Value = 0; };   // ValueType 's' 'l' 'f'
struct FGameSetting : FForm { TCHAR Kind = 0; FString Text; int32 IntValue = 0; float FloatValue = 0; };   // Kind from the EDID prefix: f, i or s (also b/u)
struct FMessage : FForm
{
    FString Description; int64 Icon = 0; uint32 Flags = 0, DisplayTime = 0; uint8 UnusedNam[10] = {};   // NAM0..NAM9, one unused byte each
    struct FButton { FString Text; TArray<FNvField> Conditions; }; TArray<FButton> Buttons;
};
struct FTermItem { FString Text, Result; uint8 Flags = 0; int64 DisplayNote = 0, SubMenu = 0; TArray<FNvField> Script, Conditions; };
struct FTerminal : FObject   // TERM (Description = DESC)
{
    int64 SoundLooping = 0, PasswordNote = 0; bool HasData = false; uint8 HackingDifficulty = 0, TermFlags = 0, ServerType = 0; TArray<FTermItem> Items;
};
struct FPerkEffect
{
    uint8 Type = 0 /*0 quest+stage, 1 ability, 2 entry point*/, Rank = 0, Priority = 0; bool HasData = false;
    int64 Quest = 0; uint16 QuestStage = 0; int64 Ability = 0; uint8 EntryPoint = 0, Function = 0, ConditionTabCount = 0;
    struct FCondGroup { int8 RunOn = 0; TArray<FNvField> Conditions; }; TArray<FCondGroup> PerkConditions;
    uint8 FunctionType = 0; TArray<uint8> FunctionData /*EPFD raw*/; float Float1 = 0, Float2 = 0; int64 Form = 0; uint32 ActorValue = 0;   // decoded from EPFD by FunctionType (1 float, 2 float+float, 3 leveled item, 5 actor value + float)
    FString ButtonLabel; uint16 RunImmediately = 0; TArray<FNvField> Script; bool HasEnd = false;
};
struct FPerk : FObject   // PERK (Conditions = perk-level conditions)
{
    bool HasData = false; uint8 Trait = 0, MinLevel = 0, NumRanks = 0, Playable = 0, Hidden = 0; TArray<FPerkEffect> Effects;
};
struct FSoundForm : FObject   // SOUN
{
    FString FileName; uint8 RandomChance = 0; bool HasSoundData = false;
    uint16 MinAttenuationDistance = 0 /*raw*5: UNPROVEN, no game code reads it*/, MaxAttenuationDistance = 0 /*raw*100: CODE falloutaudio.cpp*/; uint8 RawMinAttenuation = 0, RawMaxAttenuation = 0; int8 FrequencyAdjust = 0; uint32 Flags = 0; int16 StaticAttenuationCdB = 0; uint8 StopTime = 0, StartTime = 0;
    int16 AttenuationCurve[5] = {}; int16 ReverbAttenuation = 0; int32 Priority = 0, LoopBegin = 0, LoopEnd = 0; bool HasCurve = false, HasReverb = false, HasPriority = false;   // SNDD / SNDX, then ANAM GNAM HNAM
    bool OldFormat = false;
};
struct FAcousticSpace : FObject { int64 Sounds[5] = {} /*dawn/default, afternoon, dusk, night, walla*/; uint32 WallaTriggerCount = 0, EnvironmentType = 0, IsInterior = 0; int64 Region = 0; };
struct FReputation : FForm { FString Icon; float Value = 0; };
struct FActorValueInfo : FForm { FString Description, Icon, ShortName; };
struct FMusicType : FForm { FString FileName; float Decibels = 0; };
struct FStageEffect : FForm { uint32 TriggerThreshold = 0; int64 ActorEffect = 0; };   // RADS DEHY HUNG SLPD
struct FCasino : FForm
{
    bool HasData = false; float DecksPercentBeforeShuffle = 0, BlackJackPayoutRatio = 0; TArray<uint32> SlotReelStops; uint32 NumberOfDecks = 0, MaxWinnings = 0, Flags = 0; int64 Currency = 0, WinningsQuest = 0;
    TArray<FString> Modl, Icon, Ico2; FString Mod2, Mod3, Mod4; TArray<uint8> Modt;   // MODL: 7 chip models then the slot machine; ICON: 7 reel symbols; ICO2: 4 deck textures
};
struct FDefaultObjects : FForm { TArray<int64> Objects; };   // DOBJ DATA in file order (Stimpak, Super Stimpak, Rad X, Rad Away, Morphine, ... see wbDefinitionsFNV.pas DOBJ)

bool NvReadQuest(const UNvGameReader&, const FNvRecord&, FQuest& Out, FString& Error);
bool NvReadTopic(const UNvGameReader&, const FNvRecord&, FTopic& Out, FString& Error);
bool NvReadInfo(const UNvGameReader&, const FNvRecord&, FInfo& Out, FString& Error);
bool NvReadScriptForm(const UNvGameReader&, const FNvRecord&, FScriptForm& Out, FString& Error);
bool NvReadGlobal(const UNvGameReader&, const FNvRecord&, FGlobal& Out, FString& Error);
bool NvReadGameSetting(const UNvGameReader&, const FNvRecord&, FGameSetting& Out, FString& Error);
bool NvReadMessage(const UNvGameReader&, const FNvRecord&, FMessage& Out, FString& Error);
bool NvReadTerminal(const UNvGameReader&, const FNvRecord&, FTerminal& Out, FString& Error);
bool NvReadPerk(const UNvGameReader&, const FNvRecord&, FPerk& Out, FString& Error);
bool NvReadSound(const UNvGameReader&, const FNvRecord&, FSoundForm& Out, FString& Error);
bool NvReadAcousticSpace(const UNvGameReader&, const FNvRecord&, FAcousticSpace& Out, FString& Error);
bool NvReadReputation(const UNvGameReader&, const FNvRecord&, FReputation& Out, FString& Error);
bool NvReadActorValueInfo(const UNvGameReader&, const FNvRecord&, FActorValueInfo& Out, FString& Error);
bool NvReadMusicType(const UNvGameReader&, const FNvRecord&, FMusicType& Out, FString& Error);
bool NvReadStageEffect(const UNvGameReader&, const FNvRecord&, FStageEffect& Out, FString& Error);   // RADS DEHY HUNG SLPD
bool NvReadCasino(const UNvGameReader&, const FNvRecord&, FCasino& Out, FString& Error);
bool NvReadDefaultObjects(const UNvGameReader&, const FNvRecord&, FDefaultObjects& Out, FString& Error);
// Long tail (IMGS IMAD EFSH IPCT IPDS ECZN LGTM MICN MSET ALOC LSCT RGDL DEBR CAMS CPTH): schema-decoded named values, see NvFormsStory.cpp.
bool NvReadGeneric(const UNvGameReader&, const FNvRecord&, FGeneric& Out, FString& Error);

}  // namespace NvForms
