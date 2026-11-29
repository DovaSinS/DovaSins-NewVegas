// New Vegas world: draws the game's cells around the player (ground, placed models, lights, water, sky).
//  NvWorld.cpp      game mode, ANvWorld (streaming, per-reference show/hide/move, trace lookup), the "World" check
//  NvWorldBuild.cpp the data half (cells -> refs -> models -> mesh descriptions, land), textures, materials, UE objects
//  NvWorldSky.cpp   sun, sky, fog, ambient from the climate / weather / interior lighting
// The data half (FNvCellData and the Nv* builders below) makes no UE objects, so it runs on worker threads and in the
// headless check. Positions are game units until they reach NvToUE / NvPosToUE (cm).
#pragma once
#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/Actor.h"
#include "Async/Future.h"
#include "MeshDescription.h"
#include "NewVegasReader.h"
#include "NifFile.h"
#include "NvGame.h"
#include "NvForms.h"
#include "NvScript.h"
#include "NvWorld.generated.h"

class UStaticMesh;
class UStaticMeshComponent;
class UInstancedStaticMeshComponent;
class UPrimitiveComponent;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class ULightComponent;
class UPointLightComponent;
class UDirectionalLightComponent;
class USkyLightComponent;
class UExponentialHeightFogComponent;
class UPostProcessComponent;
struct FNif;

constexpr float NvCellUnits = 4096.f;                // one exterior cell, game units (TES grid, tes.cpp 0x004572e0: pos >> 12)

// ---------------------------------------------------------------- data half (no UE objects)
struct FNvSection                                    // one drawable shape of a model: its textures and see-through settings
{
    FString Diffuse, Normal, Glow;                   // "textures\..." paths from the game's data root ("" = none)
    bool bTwoSided = false, bMasked = false, bBlend = false;
    float Cutoff = 0.f;              // alpha-test threshold, 0..1 (only used when bMasked)
    FString Key() const { return FString::Printf(TEXT("%s|%s|%s|%d%d%d|%.2f"), *Diffuse, *Normal, *Glow, bTwoSided, bMasked, bBlend, Cutoff); }
};

struct FNvMovePart                                   // a door leaf: shapes on a node that only the model's own "Open" / "Close" sequence moves; points relative to that node
{
    int32 Anim = -1;                                 // FNif::Anims index of the node
    TArray<FNvSection> Sections;
    TSharedPtr<FMeshDescription> Draw;               // dropped once the UStaticMesh exists
};

struct FNvModel                                      // one .nif turned into UE-space mesh descriptions (cm), cached by path
{
    FString Path, Error;
    bool bOk = false;
    int32 Verts = 0, Tris = 0, HitTris = 0, HavokNotes = 0;
    TArray<FNvSection> Sections;
    TSharedPtr<FMeshDescription> Draw;               // one polygon group per section ("S<n>"); dropped once the UStaticMesh exists
    TSharedPtr<FMeshDescription> Hit;                // the model's own Havok triangles (collision only); null = none
    FBox Bounds = FBox(EForceInit::ForceInit);
    TArray<FNvMovePart> Moving;                      // door leaves (see FNvMovePart); the still parts are in Draw
    FNvSwapCount SwapCount;                          // alternate textures applied to this model (FNvSwap)
    TSharedPtr<FNif> Motion;                         // that model's moving nodes + sequences (FNif::AnimAt); set with Moving
    float OpenSeconds = 0, CloseSeconds = 0;         // length of its "Open" / "Close" sequences
};

struct FNvLightDesc { float Radius = 0, Falloff = 1, Fov = 90.f, Fade = 1.f; FColor Color = FColor::White; uint32 Flags = 0; bool bValid = false; };   // Fade = LIGH FNAM (the light's dimmer); Fov default 90, Fade default 1: TESObjectLIGH::ResetFormData 0x0050c990

struct FNvPlaced                                     // one placed reference that is drawn (or lights something)
{
    int64 Ref = 0, Base = 0;
    FString BaseSig, Model;
    TSharedPtr<FNvModel> Mesh;                       // null for light-only references
    FTransform Xf;                                   // UE space
    FNvLightDesc Light;
    uint8 DoorFlags = 0; bool bDoor = false, bDisabled = false, bActivatable = false, bEnableParent = false;
};

constexpr int32 NvLandLayers = 6;                    // alpha layers per land quadrant, besides the base (tesland_od_variant.cpp: tables hold 6 layers per quadrant; TESObjectLAND_AdjustTextureArrays 0x0053a940, InitLandscape 0x00539960 sets texture slots 0..6)
struct FNvLandQuad { TArray<FString> Tex, Normal; TArray<TArray<float>> Weight; };   // layer 0 = base (weight 1); 17x17 weights for the others; Normal: the texture set's normal map per layer ("" = none)

struct FNvCellData
{
    int64 CellId = 0, WorldId = 0;
    FString EditorId, Name;
    bool bInterior = false, bHasGrid = false; FIntPoint Grid = FIntPoint::ZeroValue;
    // land
    bool bLand = false; float LandMin = 0, LandMax = 0; int32 LandLayers = 0, LandLayersDropped = 0;
    TArray<float> Height;                            // 33x33, game units
    FNvLandQuad Quad[4];                             // per quadrant: base + up to NvLandLayers alpha layers
    TSharedPtr<FMeshDescription> LandMesh;           // 4 polygon groups Q0..Q3 (UE space)
    TSharedPtr<FMeshDescription> LandHit;
    // refs
    TArray<FNvPlaced> Placed;
    TArray<int64> ActorRefs;                         // ACHR / ACRE in this cell (the actor code spawns them)
    TArray<int64> TriggerRefs;                       // activator references with a primitive: not drawn, but their scripts and trigger tests run (UNvGame::TickTriggers)
    TMap<FString, int32> RefsByBase, Skipped;        // base signature -> refs; skip reason -> refs
    int32 RefCount = 0, Drawn = 0, Lights = 0, TreesSkipped = 0, InitiallyDisabled = 0;
    // water
    bool bWater = false; float WaterHeight = 0; FColor WaterShallow = FColor::Black, WaterDeep = FColor::Black; float WaterOpacity = 0.f;   // from the WATR record (bWater is only set when it was read)
    // interior lighting (XCLL)
    bool bLighting = false; NvForms::FCellLighting Lighting;
    FBox2D Extent = FBox2D(EForceInit::ForceInit);   // interiors: what the refs cover (game units), for water and the dome
    double Seconds = 0;
    FString Error;
};

// What the world data says about the cell grid of one worldspace (built once, on first use).
struct FNvWorldIndex
{
    int64 WorldId = 0; FString EditorId;
    TMap<FIntPoint, int64> Cells;                    // grid -> CELL
    TMap<int64, int64> Land;                         // CELL -> LAND
    TMap<FIntPoint, TArray<int64>> Persistent;       // grid -> persistent-cell refs standing there
    int64 Climate = 0, Water = 0; float DefaultWaterHeight = 0;
    double Seconds = 0; int32 CellCount = 0, LandCount = 0, PersistentRefs = 0, PersistentCells = 0, PersistentListed = 0, NoGrid = 0;
};

FIntPoint NvGridOf(double GameX, double GameY);                                                   // exterior cell of a game position (tes.cpp 0x004572e0)
TSharedPtr<FNvWorldIndex> NvGetWorldIndex(UNvGameReader& Reader, int64 WorldId);                 // thread safe, cached
bool NvBuildCellData(UNvGameReader& Reader, int64 CellId, FNvCellData& Out);                       // thread safe; false = cell record missing
void NvClearModelCache();   // a world's end: its meshes go with it, and AssetOf hands a model's mesh data over once (Draw.Reset), so the next world reads the models again
TSharedPtr<FNvModel> NvGetModel(UNvGameReader& Reader, const FString& ModelPath, bool bWantHit, const TArray<FNvSwap>* Swaps = nullptr);  // thread safe, cached (per model + swap list); never null
TSharedPtr<FMeshDescription> NvShapeMesh(const FNifShape& Shape, FNvSection& Section);   // one shape (UE cm, y mirrored) and its look; null = nothing to draw
TMap<int32, FNvSwapTex> NvResolveSwaps(UNvGameReader& Reader, const FNif& Nif, const TArray<FNvSwap>& Swaps, FNvSwapCount& Count);   // FNif::Shapes index -> its swap
FString NvDefaultGround(UNvGameReader& Reader);                                                  // the game's default land texture path (ini [Landscape] SDefaultLandDiffuseTexture)
FString NvDefaultGroundNormal(UNvGameReader& Reader);                                            // its normal map (SDefaultLandNormalTexture)
float NvIniFloat(UNvGameReader& Reader, const TCHAR* Section, const TCHAR* Key, float Fallback);   // Fallout_default.ini next to the Data folder
FString NvIniString(UNvGameReader& Reader, const TCHAR* Section, const TCHAR* Key, const FString& Fallback);
FString NvTexturePath(FString Path);                                                              // "textures\x.dds" from a record / nif path
bool NvTextureExists(UNvGameReader& Reader, const FString& TexturePath);                          // against the archive + loose file list (cached)
// ---------------------------------------------------------------- LIGHT MATHS (derivation and sources: the block at the top of NvWorldSky.cpp)
bool NvStartsAtMainMenu();                            // false for the game-window test runs (-NvIntegrationTest etc.): they start a new game at launch
constexpr float NvGameGamma = 2.2f;                  // game colour bytes are summed and shown as they are (no sRGB flags in the game's shaders), UE shows scene-linear^(1/2.2) (DefaultEngine.ini r.TonemapperGamma=2.2): a game value v is UE linear v^2.2
constexpr float NvLightPerGame = UE_PI;              // UE light intensity per 1.0 of game light colour: UE lights a white surface with BaseColor / PI x intensity x N.L (ShadingModels.ush 260, BRDF.ush 157)
constexpr float NvSkyCubeRadiance = 198.5f / 256.f;  // radiance of /Engine/EngineResources/GrayLightTextureCube (RGBE bytes c6 c6 c6 80, FColor::FromRGBE: (198 + 0.5) * 2^(128 - 136))
inline FLinearColor NvGameLinear(float R, float G, float B) { return FLinearColor(FMath::Pow(FMath::Clamp(R, 0.f, 1.f), NvGameGamma), FMath::Pow(FMath::Clamp(G, 0.f, 1.f), NvGameGamma), FMath::Pow(FMath::Clamp(B, 0.f, 1.f), NvGameGamma)); }
// FWeather colour kinds (NAM0)
enum ENvWeatherColor : int32 { WcSkyUpper = 0, WcFog = 1, WcAmbient = 3, WcSunlight = 4, WcSun = 5, WcSkyLower = 7, WcHorizon = 8 };
struct FNvSkyNow                                     // sky state for one game hour (NvWorldSky.cpp)
{
    FLinearColor SkyUpper, SkyLower, Horizon, Fog, Ambient, Sunlight, Sun;   // the game's raw 0..1 colours as UE linear: v^2.2 (NvGameLinear)
    FLinearColor SunlightGame, AmbientGame, FogGame;                         // the same colours as the game has them (gamma space, 0..1), flash included
    float Flash = 0;                                 // lightning flash now, 0..1 (Sky::m_fWeatherFade); added to the sunlight / ambient colours by SkyAt
    bool bThunder = false;                           // a thunder weather is on (precipitation / audio parts may want it)
    float FogNear = 0, FogFar = 0, FogPower = 1;     // game units (Sky::UpdateFog 0x0063bce0)
    FVector LightDir = FVector(0, 0, -1);            // sun light travel direction, game axes (sun.cpp: (-x, fSunYExtreme, fSunZExtreme) normalised)
    FVector SunPos = FVector(0, 0, 1);               // sun disc position relative to the camera, game axes (sun.cpp)
    float DiscAlpha = 0;                             // sun disc alpha (sun.cpp fDiscAlpha)
};
struct FNvSkyData                                    // the worldspace's climate + the weather now (and the one it is fading from)
{
    int64 Climate = 0, Weather = 0, PrevWeather = 0, Queued = 0; FString ClimateEdid, WeatherEdid;   // Queued = Sky::m_pQueuedWeather: the climate's roll
    float SunriseBegin = 6, SunriseEnd = 7, SunsetBegin = 18, SunsetEnd = 19;   // hours: climate TNAM / 6 (Sky_GetSunriseBegin 0x00595ea0 ...)
    float ColorBegin = 5.5f, ColorEnd = 19.5f;       // Sky::GetBeginSunriseColors 0x0063b9b0 / GetEndSunsetColors 0x0063ba30 (the GMST fDaytimeColorExtension widens the span)
    uint8 Volatility = 0;                            // climate TNAM byte 4
    // GMSTs the sky reads (record value, else the engine default in FalloutNV.exe): fDaytimeColorExtension, fSunAlphaTransTime, fSunXExtreme / YExtreme / ZExtreme, fWeatherTransMax / Min
    float ColorExt = 0.5f, SunAlphaTrans = 2.f, SunX = -400.f, SunY = 25.f, SunZ = -100.f, TransMax = 0.25f, TransMin = 0.01f;
    TArray<NvForms::FClimate::FWeatherEntry> Entries;   // the climate's weather list (chance, optional gating global)
    NvForms::FWeather W, Prev; bool bWeather = false, bPrev = false;
    float Blend = 1.f;                               // Sky::m_fWeatherBlend: 1 = only W
    double ChangedAt = 0;                            // game hour the current weather was chosen (Sky::fWeatherChance, misnamed)
    FString Candidates;                              // "edid=chance ..." of the climate list (report)
    int64 Occupied = 0; int32 OccPriority = 0; bool bOccOverride = false, bOccHasWeather = false;   // the player's region and its weather data (override flag, priority)
    bool bFakeExterior = false;                      // Sky mode 2: the region's weather is not used (Sky::UpdateWeather 0x0063d1d0: eMode != 2)
    TMap<int64, int64> RegionRoll;                   // region -> the weather it rolled at the last re-roll (TESRegion::UpdateWeather 0x004f1050)
    bool bReroll = true;                             // Sky flags & 1: roll again on the next tick
    int64 OverrideWeather = 0;                       // Sky::m_pOverrideWeather (script ForceWeather): wins over the roll and the regions until released
    bool bAccel = false; float AccelFrom = 0;        // Sky flag 8 + m_fValueBeforeSkyTextureManager: the fade runs faster by (1 + fWeatherTransAccel)
    float TransAccel = 1.f, FlashAmbient = 0, FlashDirectional = 0, FlashDuration = 0;   // GMSTs fWeatherTransAccel, fWeatherFlashAmbient, fWeatherFlashDirectional, fWeatherFlashDuration
    double FlashStart = -1e9, NextThunderCheck = 0;  // real seconds: when the flash began, next 30 ms thunder roll (SkySound::HandleCheckTime 30)
    float Flash = 0;                                 // Sky::m_fWeatherFade
};
bool NvLoadSkyData(UNvGameReader& Reader, int64 WorldId, FNvSkyData& Out, FString& Error);   // climate + times + weather list; no weather chosen yet
// One look at the weather (Sky::UpdateWeather 0x0063d1d0): first call picks from the climate list, later calls re-roll after the climate's volatility time,
// let a region's own weather win, and fade the old weather out. Roll = TESWeatherList::GetRandomWeather 0x005827d0 through Script.Random (DialogueRandom).
void NvWeatherTick(UNvGameReader& Reader, NvScr::FWorld& Script, FNvSkyData& D, double Hour);
// The region the player stands in (PlayerCharacter::SetParentCell region test, actor_o2_variant_od_oy_noo2_variant.cpp 0x0094cae0): among the cell's regions (REGN) whose area holds the point.
void NvUpdateRegion(UNvGameReader& Reader, FNvSkyData& D, const TArray<int64>& CellRegions, int64 World, const FVector& Pos, bool bReset);
void NvSkyAt(const FNvSkyData& D, double Hour, FNvSkyNow& Out);
void NvFlashTick(NvScr::FWorld& Script, FNvSkyData& D, double RealSeconds);   // thunder roll + flash decay (Sky::UpdateSounds / Update 0x0063d5e0, 0x0063e290)
void NvSkySetWeather(FNvSkyData& D, int64 Weather, bool bOverride, bool bRunning);   // script SetWeather (running sky) / ForceWeather (Sky::UpdateFields 0x0063d0e0)
void NvSkyReleaseOverride(FNvSkyData& D);          // script ReleaseWeatherOverride


// Parent materials made in code (editor builds; null in others = engine default). Looks: Opaque, Masked (cut-out), Blend (see-through), Ground (base + 6 layers, with normal maps), Water.
enum class ENvLook : uint8 { Opaque, Masked, Blend, Ground, Water, LodLand, Additive };   // Additive: NiAlphaProperty blend with destination ONE (colour x alpha added)   // LodLand: Opaque + the LOD land drop (landlod.v.hlsl LODLANDCLIP, NvWorldLod.cpp)
bool NvIsMarkerBase(const FNvRecord& Record,const FString& Model);
UMaterialInterface* NvMaterialParent(ENvLook Look, bool bTwoSided);

// ---------------------------------------------------------------- UE side
UCLASS()
class ANvGameMode : public AGameModeBase
{
    GENERATED_BODY()
public:
    virtual UClass* GetDefaultPawnClassForController_Implementation(AController* InController) override;   // /Script/Nukacola.NvPlayer when it exists
    virtual void StartPlay() override;                                                                      // spawns the ANvWorld
};

DECLARE_MULTICAST_DELEGATE(FNvCellsChanged);

class ANvWorld;
// World parts: extra things the world draws (trees, grass, far land, clouds...) that live in their own files and plug in here (UE side).
// In the part's .cpp:  static FNvWorldPartReg R([]() -> TUniquePtr<FNvWorldPart> { return MakeUnique<FMyPart>(); });
struct FNvWorldPart
{
    virtual ~FNvWorldPart() {}
    virtual void Begin(ANvWorld& W) {}
    virtual void Tick(ANvWorld& W, float DeltaSeconds) {}
    virtual void CellBuilt(ANvWorld& W, int64 CellId) {}
    virtual void CellDropped(ANvWorld& W, int64 CellId) {}
    virtual void End(ANvWorld& W) {}
};
struct FNvWorldPartReg
{
    using FMake = TUniquePtr<FNvWorldPart>(*)();
    static TArray<FMake>& All() { static TArray<FMake> A; return A; }
    FNvWorldPartReg(FMake M) { All().Add(M); }
};

UCLASS()
class ANvWorld : public AActor
{
    GENERATED_BODY()
public:
    ANvWorld();
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    virtual void Tick(float DeltaSeconds) override;

    UPROPERTY(EditAnywhere, Category = "New Vegas") int32 GridsToLoad = 0;      // uGridsToLoad: the loaded square is this many cells wide (tes.cpp 0x00451020: centre +- (n >> 1)); 0 = Fallout_default.ini [General] uGridsToLoad

    TArray<int64> LoadedActorRefs() const;            // ACHR / ACRE of every loaded cell
    int64 RefFromHit(const FHitResult& Hit) const;    // placed reference behind a line-trace hit (0 = ground / not ours)
    UPrimitiveComponent* ComponentOfRef(int64 RefId) const;   // its drawn (else collision) component; instanced refs share one
    bool IsAreaReady() const;                         // the player's own cell is fully built (ground + models)
    FString StatusLine() const;                       // one line for a HUD / log
    FNvCellsChanged OnCellsChanged;                   // a cell finished loading or was unloaded
    // for world parts
    UNvGame* GetGame() const { return Game; }
    UNvGameReader* GetReader() const { return Reader; }
    const FNvSkyData& Sky() const { return SkyData; }
    const FNvSkyNow& SkyAtNow() const { return SkyNow; }
    const FNvCellData* CellData(int64 CellId) const { const TSharedPtr<FLiveCell>* C = Cells.Find(CellId); return C ? (*C)->Data.Get() : nullptr; }
    bool InInterior() const { return bInInterior; }
    // port: 0x00455400 UpdateSkyModeForCell part: an interior cell with the fake-exterior flag (0x00454b10 GetFakeExterior, CELL DATA 0x80) = mode 2, any other
    // interior 1, outside 3. Mode 2 runs the sky like mode 3 (weather colours, fog, sun, sky objects, rain). Left out: mode 0 (no sky: the game leaves it alone)
    // and Sky::SetMode 0x0063a3f0's own steps (texture load / unload, sky sounds stopped, weather fade 0): the sky parts hide and show themselves.
    int32 SkyMode() const { return bInInterior ? (bFakeExterior ? 2 : 1) : 3; }
    int64 CurrentWorld() const { return CurWorld; }
    FIntPoint CentreGrid() const { return Centre; }
    TArray<TUniquePtr<FNvWorldPart>> WorldParts;

    // sky (NvWorldSky.cpp)
    void SetupSky();
    void UpdateSky(float DeltaSeconds);
    void TrackPlayerCell(FIntPoint Grid, int64 CellId);   // the player walked over an exterior cell border: PlayerCell follows (UNvGame::SetPos)
    void ApplyInterior(const FNvCellData* Cell);      // null = leave the interior (back to the open sky)
    // script weather commands (the script file calls these): SetWeather W [flag] = SetWeather(W, flag, true); ForceWeather W [flag] = SetWeather(W, flag, false)
    void SetWeather(int64 Weather, bool bOverride, bool bRunning) { NvSkySetWeather(SkyData, Weather, bOverride, bRunning); }
    void ReleaseWeatherOverride() { NvSkyReleaseOverride(SkyData); }

private:
    struct FRefDraw                                    // where one reference is drawn
    {
        TWeakObjectPtr<UPrimitiveComponent> Draw, Hit; int32 DrawIdx = -1, HitIdx = -1;
        TWeakObjectPtr<ULightComponent> Light;
        FTransform Home, Now; bool bShown = false, bOpen = false, bDoor = false, bSliding = false, bDrawCollides = false; int64 Cell = 0;
        TArray<TWeakObjectPtr<UStaticMeshComponent>> MoveComp; TArray<int32> MoveAnim;   // door leaves and the model node each one follows
        TSharedPtr<FNvModel> Model;                    // its model (Motion, sequence lengths) when it has leaves
    };
    struct FDoorRun { double Start = 0; bool bOpen = false; };   // a door's Open / Close sequence playing (real seconds)
    struct FLiveCell
    {
        int64 CellId = 0; FIntPoint Grid = FIntPoint::ZeroValue; bool bInterior = false;
        TSharedPtr<FNvCellData> Data;
        TArray<TWeakObjectPtr<USceneComponent>> Parts;
        TArray<TArray<int32>> Groups; int32 NextGroup = 0, NextLight = 0, LandQ = 0, Stage = 0;   // stages: 0 land mesh, 1 land textures, 2 models, 3 lights + water, 4 done
        TMap<int64, int32> PlacedOf;                   // ref -> index in Data->Placed
        bool bDone = false, bFar = false;
    };
    struct FPending { TFuture<TSharedPtr<FNvCellData>> Future; int64 CellId = 0; };
    struct FAsset { TObjectPtr<UStaticMesh> Draw, Hit; TArray<TObjectPtr<UStaticMesh>> Move; bool bTried = false, bDrawCollides = false; };
    struct FKind { bool bInterior = false, bFakeExterior = false; int64 World = 0; };

    UPROPERTY() TObjectPtr<UNvGame> Game;
    UPROPERTY() TObjectPtr<UNvGameReader> Reader;
    UPROPERTY() TMap<FString, TObjectPtr<UMaterialInstanceDynamic>> Looks;
    UPROPERTY() TMap<FString, TObjectPtr<UStaticMesh>> MeshOf;                 // model path -> drawn mesh (kept alive)
    UPROPERTY() TMap<FString, TObjectPtr<UStaticMesh>> HitOf;                  // model path -> collision mesh
    // sky
    UPROPERTY() TObjectPtr<UDirectionalLightComponent> Sun;
    UPROPERTY() TObjectPtr<UDirectionalLightComponent> Side;                   // interiors: the cell's own directional light (XCLL)
    UPROPERTY() TObjectPtr<USkyLightComponent> SkyLight;
    UPROPERTY() TObjectPtr<UExponentialHeightFogComponent> Fog;
    UPROPERTY() TObjectPtr<UPostProcessComponent> Post;                        // fixed exposure / tone curve (LIGHT MATHS)

    TMap<int64, TSharedPtr<FLiveCell>> Cells;                                 // CELL id -> live cell (exterior grid or the one interior)
    TMap<int64, TSharedPtr<FPending>> Pending;
    TSet<int64> Wanted;                                                       // cells that should exist now
    TMap<TWeakObjectPtr<UPrimitiveComponent>, int64> CompRef;                 // single component -> ref
    TMap<TWeakObjectPtr<UPrimitiveComponent>, TArray<int64>> InstRef;         // instanced component -> ref per instance
    TMap<int64, FRefDraw> Draws;
    TMap<int64, FDoorRun> DoorRuns;
    TMap<FString, FAsset> Assets;
    TMap<int64, FKind> Kinds;
    TSet<FString> LooksFilled;
    struct FFlicker { TWeakObjectPtr<ULightComponent> Light; FTransform Home; float Fade = 1.f, P1 = 0, P2 = 0, P3 = 0, Target = 0, Cur = 1.f; uint32 Flags = 0; };   // TESObjectLIGH::Update 0x0050de60 state of one animated light
    TArray<FFlicker> Flickers; double FlickerMovement = 8.0; bool bFlickerRead = false;
    void TickLights(float DeltaSeconds);
    float InteriorFar = 0;                             // XCLL fog clip distance, game units (0 = none): SceneGraph_GetFarDistance 0x008786b0
    FNvSkyData SkyData; bool bSkyData = false; int64 SkyWorld = 0; FNvSkyNow SkyNow; double RegionCheckAt = -1; TArray<int64> PlayerRegions; int64 RegionsCell = 0;   // the player cell's regions (XCLR), for the region weather
    TSharedPtr<FNvWorldIndex> Index;
    TFuture<TSharedPtr<FNvWorldIndex>> IndexFuture; int64 IndexWorld = 0; bool bIndexWait = false;
    int64 CurWorld = 0, InteriorCell = 0; FIntPoint Centre = FIntPoint(MAX_int32, MAX_int32);
    bool bInInterior = false, bFakeExterior = false, bGameOk = false; FString StartError;
    FDelegateHandle ChangedHandle;
    int32 TreesSkipped = 0;

    FKind KindOf(int64 CellId);
    void Follow();                                    // which cells should be loaded now (player position / cell)
    void WantCell(int64 CellId, FIntPoint Grid, bool bInterior);
    void DropCell(int64 CellId);
    void DropAll();
    void Poll();                                      // finished worker results -> live cells
    void Build(double BudgetSeconds);                 // time-sliced UE object creation
    void StepCell(FLiveCell& C, double Deadline);
    void MakeLand(FLiveCell& C);
    void FillLand(FLiveCell& C);
    void MakeGroup(FLiveCell& C, const TArray<int32>& Group);
    void MakeLight(FLiveCell& C, int32 PlacedIndex);
    void MakeWater(FLiveCell& C);
    void SpawnSingle(FLiveCell& C, int32 PlacedIndex);
    void RegisterActive();
    bool EnabledNow(const FNvPlaced& P);
    FAsset& AssetOf(FNvModel& M);
    UMaterialInstanceDynamic* LookOf(const FNvSection& S);
    UMaterialInstanceDynamic* GroundLook(const FNvLandQuad& Q, bool bFill);
    void RefChanged(int64 RefId, ENvRefChange What);
    void ApplyRef(int64 RefId);
    void PlaceRef(FRefDraw& D, const FTransform& Xf, bool bShow, bool bBlock = true);
    void PoseDoor(FRefDraw& D, bool bOpen, double Seconds, bool bFinal);   // door leaves at a time of the model's own Open / Close sequence (final = held end pose)
    void TickDoors();
    UStaticMesh* MeshFrom(const FString& Name, const FMeshDescription& MD, const TCHAR* SlotPrefix, const TArray<UMaterialInterface*>& Mats, bool bCpu);
};
