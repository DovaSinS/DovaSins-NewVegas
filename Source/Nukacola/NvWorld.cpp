// NvWorld.cpp: the game mode, ANvWorld (the world while playing: streams cells around the player, shows / hides / moves references) and the
// headless "World" check. Streaming numbers from the game: tes.cpp 0x00451020 (loaded square = centre cell +- (uGridsToLoad >> 1)), 0x004572e0 (4096 units per cell);
// uGridsToLoad itself from Fallout_default.ini [General].
#include "NvWorld.h"
#include "NifFile.h"
#include "NvPlayer.h"
#include "NvActors.h"
#include "NvDialogue.h"
#include "GameFramework/PlayerController.h"
#include "Async/Async.h"
#include "Engine/World.h"
#include "Engine/StaticMesh.h"
#include "Engine/CollisionProfile.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshResources.h"
#include "Components/StaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/SceneComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "PhysicsEngine/BodySetup.h"
#include "HAL/PlatformTime.h"
#include "Misc/FileHelper.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "NvRules.h"

DEFINE_LOG_CATEGORY_STATIC(LogNvWorld, Log, All);
using namespace NvForms;

static FNvUnproven U_FlickerStart(TEXT("World"), TEXT("flicker / pulse start values (TESObjectLIGH::Update 0x0050de60)"), TEXT("the update itself is ported exactly (phases advance by (MT random / 357913952 + 1.1 / 1.2, / 238609296 + 1.3) x frame time, sin curves, dimmer (frac x 0.4 + 0.6) x fade, light moves by fFlickerMovement; pulse chases a target of fade or fade x 0.25 at 0.1 (slow 0.05) per second, constants read from FalloutNV.exe .rdata). Not in the decompile: the start values of the three phases and of the pulse target (they live on the light node, set where the node is built); they start at 0 here, which only shifts where the random pattern begins"));
static FNvUnproven U_SpotFalloff(TEXT("World"), TEXT("spotlight cone"), TEXT("disassembled: no SLS2xxx lighting shader has a cone term, a light lights by radius only (disassembly: shaders-disasm); the LIGH FOV / falloff reach the shadow camera (ShadowSceneLight, searched shadowscenelight.cpp, teslight.cpp). UE side: a spot cone of FOV / 2 (clamped 1..80 degrees) is kept for look, with no game source"));
static FNvUnproven U_NegativeLight(TEXT("World"), TEXT("negative lights (LIGH flag 0x4)"), TEXT("teslight.cpp CreateLight negates the colour; the HDR shaders (package 010+) add it before max(., 0), so it darkens the other light on the pixel (SLS2011.pso); the LDR shaders clamp it away. UE has no negative light (a negative intensity is not supported by the deferred lights): not drawn"));
static FNvUnproven U_LightLod(TEXT("World"), TEXT("light distance fade start"), TEXT("renderer.cpp 2056: fade = StartFade .. StartFade + fLightLODRange (500, ini), measured from the light's edge (ShadowSceneLight 0x00b9e970); the start global 0x011c7740 is set from fLightLODDefaultStartFade (1000) between fLightLODMinStartFade 200 and fLightLODMaxStartFade 3500 by a rule that was not found (the default is used)"));
static FNvUnproven U_DoorCollision(TEXT("World"), TEXT("door collision while open"), TEXT("the game moves the door's keyframed Havok body with the leaf; the model's Havok triangles are one static mesh here (NifFile does not split them per body), so the door's collision is switched off while it is open"));
static FNvUnproven U_PhysicsStep(TEXT("World"), TEXT("physics step size (Config\\DefaultEngine.ini [PhysicsSettings])"), TEXT("searched: index (no reader of [HAVOK] fMaxTime / iSimType); Fallout_default.ini [HAVOK] fMaxTime=0.016 / iSimType=1 exist; their reader (bhkWorld::Update) is not in the decompile (no bhkworld source; hkpWorld::stepDeltaTime callers are only projectile / explosion code): UE default stepping kept"));
// src: PlayerCharacter::SetParentCell 0x0094cae0 clears the occupied region when the new cell is not an interior: 0x00425fd0 TESObjectCELL::IsCellInterior = cell flag bit 1 (was an unproven row until 2026-11-15). Here: cleared on every exterior cell change, kept in interiors.

// ---------------------------------------------------------------- game mode
UClass* ANvGameMode::GetDefaultPawnClassForController_Implementation(AController* InController)
{
    if (UClass* P = FindObject<UClass>(nullptr, TEXT("/Script/Nukacola.NvPlayer"))) return P;
    return Super::GetDefaultPawnClassForController_Implementation(InController);
}

void ANvGameMode::StartPlay()
{
    if (UWorld* W = GetWorld())
    {
        FActorSpawnParameters P; P.Name = TEXT("NvWorld"); P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        W->SpawnActor<ANvWorld>(FVector::ZeroVector, FRotator::ZeroRotator, P);
    }
    Super::StartPlay();
}

// ---------------------------------------------------------------- the world actor
ANvWorld::ANvWorld()
{
    PrimaryActorTick.bCanEverTick = true;
    USceneComponent* Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
    Root->SetMobility(EComponentMobility::Static); // UE side: this world anchor never moves; SceneComponent.cpp AttachToComponent rejects Static children under a non-Static parent.
    SetRootComponent(Root);
}

bool NvStartsAtMainMenu()
{   // the game-window test runs start a new game at launch (they test the opening); a normal run waits at the main menu (NvPlayer.cpp)
    const TCHAR* Cmd = FCommandLine::Get();
    return !(FParse::Param(Cmd, TEXT("NvIntegrationTest")) || FParse::Param(Cmd, TEXT("NvIntroPostureTest")) || FParse::Param(Cmd, TEXT("NvSpeechTest")) || FParse::Param(Cmd, TEXT("NvRenderProbe")));
}

void ANvWorld::BeginPlay()
{
    Super::BeginPlay();
    UGameInstance* GI = GetGameInstance();
    Game = GI ? GI->GetSubsystem<UNvGame>() : nullptr;
    Reader = GI ? GI->GetSubsystem<UNvGameReader>() : nullptr;
    if (!Game || !Reader) { StartError = TEXT("no UNvGame / UNvGameReader in the game instance"); UE_LOG(LogNvWorld, Error, TEXT("%s"), *StartError); return; }
    if (!Game->bStarted && !NvStartsAtMainMenu() && !Game->StartNewGame(StartError)) { UE_LOG(LogNvWorld, Error, TEXT("StartNewGame failed: %s"), *StartError); return; }
    if (!Game->bStarted) { UE_LOG(LogNvWorld, Display, TEXT("NvWorld: no game yet (main menu): nothing is built until New / Continue / Load")); return; }
    ChangedHandle = Game->OnRefChanged.AddUObject(this, &ANvWorld::RefChanged);
    SetupSky();
    // Joins to the other areas: the player's crosshair pick, actor bodies for loaded cells, mouse during dialogue.
    NvRefFromHit() = [this](const FHitResult& H) -> int64
    {
        if (const ANvActor* A = Cast<ANvActor>(H.GetActor())) return A->RefId;
        return RefFromHit(H);
    };
    OnCellsChanged.AddWeakLambda(this, [this, Had = MakeShared<TSet<int64>>()]()
    {
        const TArray<int64> Now = LoadedActorRefs(); const TSet<int64> NowSet(Now);
        NvDespawnActors(Had->Difference(NowSet).Array());
        NvSpawnActorsFor(GetWorld(), Now);
        *Had = NowSet;
    });
    auto Mouse = [this](bool bMenu)
    {
        APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr; if (!PC) return;
        PC->bShowMouseCursor = bMenu;
        if (bMenu) PC->SetInputMode(FInputModeGameAndUI()); else PC->SetInputMode(FInputModeGameOnly());
    };
    NvDialogueEvents().OnConversationBegin.AddWeakLambda(this, [Mouse](int64) { Mouse(true); });
    NvDialogueEvents().OnConversationEnd.AddWeakLambda(this, [Mouse](int64) { Mouse(false); });
    if (GridsToLoad <= 0) GridsToLoad = int32(NvIniFloat(*Reader, TEXT("General"), TEXT("uGridsToLoad"), 5.f));   // src: ini [General] uGridsToLoad=5 (Fallout_default.ini)
    NvWeatherCommand = [this](int64 W, bool bFlag, int32 Mode) { if (Mode == 2) ReleaseWeatherOverride(); else SetWeather(W, bFlag, Mode == 0); };
    for (FNvWorldPartReg::FMake M : FNvWorldPartReg::All()) WorldParts.Add(M());
    for (TUniquePtr<FNvWorldPart>& P : WorldParts) P->Begin(*this);
    bGameOk = true;
    UE_LOG(LogNvWorld, Display, TEXT("NvWorld: started. Player cell %08X world %08X, %d x %d cells"), uint32(Game->PlayerCell), uint32(Game->PlayerWorld), GridsToLoad, GridsToLoad);
}

void ANvWorld::EndPlay(const EEndPlayReason::Type Reason)
{
    if (Game && ChangedHandle.IsValid()) Game->OnRefChanged.Remove(ChangedHandle);
    ChangedHandle.Reset();
    for (TUniquePtr<FNvWorldPart>& P : WorldParts) P->End(*this);
    WorldParts.Empty();
    NvRefFromHit() = nullptr;
    NvWeatherCommand = nullptr;
    for (const TPair<int64, TSharedPtr<FPending>>& P : Pending) P.Value->Future.Wait();   // workers read the reader: let them finish before it goes
    if (bIndexWait) IndexFuture.Wait();
    Pending.Empty();
    DropAll();
    NvClearModelCache();   // a load / new game opens the level again: the old meshes are gone (crash 2026-11-22: a door's mesh data read after the first world used it)
    Super::EndPlay(Reason);
}

ANvWorld::FKind ANvWorld::KindOf(int64 CellId)
{
    if (const FKind* K = Kinds.Find(CellId)) return *K;
    FKind K; FNvRecord Rec; FString E; FCell C;
    if (Reader->ReadRecord(CellId, Rec, E) && NvReadCell(*Reader, Rec, C, E)) { K.bInterior = C.IsInterior(); K.bFakeExterior = (C.Flags & 0x80) != 0; K.World = Rec.WorldId; }   // src: 0x00454b10 TESObjectCELL::GetFakeExterior
    Kinds.Add(CellId, K);
    return K;
}

void ANvWorld::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    if (!bGameOk) return;
    Follow();
    Poll();
    Build(0.006);                                      // UE side, not a game value: 6 ms of UE object building per frame
    TickDoors();
    UpdateSky(DeltaSeconds);
    TickLights(DeltaSeconds);
    for (TUniquePtr<FNvWorldPart>& P : WorldParts) P->Tick(*this, DeltaSeconds);
}

// TESObjectLIGH::Update 0x0050de60 (staging/blk_00500000_od.cpp), constants from FalloutNV.exe .rdata (doubles: 0x01029100 357913952, 0x010290f8 1.1, 0x010290f0 1.2, 0x010290e8 238609296, 0x010290e0 1.3,
// 0x0101ff48 2 pi, 0x010290d8 1.7, 0x010290d0 0.3, 0x010290c8 2.6, 0x01011588 0.5, 0x01011590 2.0, 0x01021928 3.0, 0x01020998 5.0, 0x010290c0 0.4, 0x010290b8 0.6, 0x010290b0 0.25, 0x01016408 0.01;
// floats: 0x0101e2bc 0.1, 0x010181bc 0.05, 0x01012054 -1.0). dt = g_timeGlobal (frame seconds), random = MersenneTwister::GetRandomUInt (DialogueRandom 0x00487f50), fFlickerMovement = ini [LightAttenuation].
void ANvWorld::TickLights(float Dt)
{
    if (!Game || !Reader) return;
    if (!bFlickerRead) { FlickerMovement = NvIniFloat(*Reader, TEXT("LightAttenuation"), TEXT("fFlickerMovement"), 8.f); bFlickerRead = true; }
    auto Rnd = [&]() { return double(Game->Script.Random.GetUnsignedInt()); };
    const double Tau = 6.2831854820251465;
    for (int32 I = Flickers.Num() - 1; I >= 0; --I)
    {
        FFlicker& F = Flickers[I]; ULightComponent* Lc = F.Light.Get();
        if (!Lc) { Flickers.RemoveAtSwap(I); continue; }
        float Dimmer; FVector Move = FVector::ZeroVector;
        if (F.Flags & (0x8 | 0x40))                                                      // flicker / flicker slow
        {
            double Base = Dt; if (F.Flags & 0x40) Base /= 2.0;
            double B = (Rnd() / 357913952.0 + 1.1) * Base + F.P1, Fl = (Rnd() / 357913952.0 + 1.2) * Base + F.P2, X = (Rnd() / 238609296.0 + 1.3) * Base + F.P3;
            if (B > Tau) B -= Tau; if (Fl > Tau) Fl -= Tau; if (X > Tau) X -= Tau;
            F.P1 = float(B); F.P2 = float(Fl); F.P3 = float(X);
            const double Idx = FMath::Sin((B + 1.7) * 2.0), A2 = FMath::Sin((Fl + 0.5) * 1.7), Cs = FMath::Sin((X + 0.3) * 2.6);
            double Amp = FlickerMovement; const double Pm = Amp * Idx * A2 / 2.0; Amp = (Amp + Pm > 0.0) ? Pm : 0.0;
            Move = FVector(Idx * Amp, A2 * Amp, Cs * Amp);
            double Frac = FMath::Sin((X + 0.3) * 3.0) / 5.0 + (((FMath::Sin((Fl + 0.5) * 1.3) + 1.0) / 2.0) * (FMath::Sin((B + 1.7) * 1.1) + 1.0)) / 2.0 / 3.0;
            Frac = FMath::Clamp(Frac, -1.0, 1.0); Frac = Frac * 0.5 + 0.5;
            Dimmer = float((Frac * 0.4 + 0.6) * F.Fade);
        }
        else                                                                              // pulse / pulse slow
        {
            const float Fin = (F.Flags & (0x40 | 0x100)) ? 0.05f : 0.1f;
            if (F.Cur < F.Target) F.Cur += Fin * Dt; else F.Cur -= Fin * Dt;
            if (FMath::Abs(F.Cur - F.Target) < Fin) F.Target = F.Target > 0.5f ? F.Fade * 0.25f : F.Fade;
            Dimmer = F.Cur;
        }
        Lc->SetIntensity(NvLightPerGame * FMath::Pow(FMath::Max(Dimmer, 0.f), NvGameGamma));          // colour x dimmer is formed in game (gamma) space: (c x dimmer)^2.2
        Lc->SetWorldLocation(F.Home.GetLocation() + F.Home.TransformVectorNoScale(FVector(Move.X, -Move.Y, Move.Z) * double(NvUnitCm)));
    }
    // the interior's far plane (SceneGraph_GetFarDistance 0x008786b0): nothing beyond it is drawn; UE has no far plane, so each model gets a draw distance (UE side: measured from the camera, not a plane)
    if (bInInterior && InteriorFar > 0.f)
        for (TPair<int64, TSharedPtr<FLiveCell>>& K : Cells)
        {
            FLiveCell& C = *K.Value; if (!C.bDone || C.bFar) continue;
            C.bFar = true;
            for (TWeakObjectPtr<USceneComponent>& W : C.Parts) if (UPrimitiveComponent* Pc = Cast<UPrimitiveComponent>(W.Get())) Pc->SetCachedMaxDrawDistance(InteriorFar * NvUnitCm);
        }
}

// ---------------------------------------------------------------- which cells
void ANvWorld::Follow()
{
    FNvRefState& P = Game->Player();
    const int64 PC = Game->PlayerCell ? Game->PlayerCell : P.Cell;
    const FKind K = PC ? KindOf(PC) : FKind();
    if (PC && K.bInterior)
    {
        if (!bInInterior || InteriorCell != PC)
        {
            DropAll(); Wanted.Reset();
            bInInterior = true; bFakeExterior = K.bFakeExterior; InteriorCell = PC; Centre = FIntPoint(MAX_int32, MAX_int32);
            Wanted.Add(PC); WantCell(PC, FIntPoint::ZeroValue, true);
        }
        return;
    }
    if (bInInterior) { DropAll(); Wanted.Reset(); bInInterior = false; bFakeExterior = false; InteriorCell = 0; Centre = FIntPoint(MAX_int32, MAX_int32); ApplyInterior(nullptr); }
    int64 World = Game->PlayerWorld ? Game->PlayerWorld : (K.World ? K.World : P.World);
    if (!World) { FNvRecord W; FString E; if (Reader->ReadConfiguredWorld(W, E)) World = W.FormId; }
    if (!World) return;
    if (World != CurWorld)
    {
        DropAll(); Wanted.Reset(); Index.Reset(); bSkyData = false; RegionsCell = 0; PlayerRegions.Reset(); CurWorld = World; Centre = FIntPoint(MAX_int32, MAX_int32);
        IndexWorld = World; bIndexWait = true;
        UNvGameReader* Rd = Reader; const int64 W = World;
        IndexFuture = Async(EAsyncExecution::ThreadPool, [Rd, W]() { return NvGetWorldIndex(*Rd, W); });
    }
    if (bIndexWait)
    {
        if (!IndexFuture.IsReady()) return;
        Index = IndexFuture.Get(); bIndexWait = false;
        FString E; bSkyData = NvLoadSkyData(*Reader, CurWorld, SkyData, E);
        UE_LOG(LogNvWorld, Display, TEXT("NvWorld: world %s indexed in %.1fs (%d cells, %d land, %d persistent refs); sky: %s"), *Index->EditorId, Index->Seconds, Index->CellCount, Index->LandCount, Index->PersistentRefs,
            bSkyData ? *FString::Printf(TEXT("%s / %s"), *SkyData.ClimateEdid, *SkyData.WeatherEdid) : *E);
    }
    if (!Index.IsValid()) return;
    const FIntPoint Now = NvGridOf(P.Pos.X, P.Pos.Y);
    if (Now == Centre) return;
    Centre = Now;
    if (const int64* Under = Index->Cells.Find(Now)) TrackPlayerCell(Now, *Under);
    const int32 Half = FMath::Max(GridsToLoad, 1) >> 1;
    TArray<TTuple<int32, FIntPoint, int64>> Want;
    for (int32 DY = -Half; DY <= Half; ++DY)
        for (int32 DX = -Half; DX <= Half; ++DX)
        {
            const FIntPoint G(Now.X + DX, Now.Y + DY);
            if (const int64* Id = Index->Cells.Find(G)) Want.Add({DX * DX + DY * DY, G, *Id});
        }
    Want.Sort([](const TTuple<int32, FIntPoint, int64>& A, const TTuple<int32, FIntPoint, int64>& B) { return A.Get<0>() < B.Get<0>(); });
    Wanted.Reset();
    for (const auto& W : Want) Wanted.Add(W.Get<2>());
    TArray<int64> Drop;
    for (const TPair<int64, TSharedPtr<FLiveCell>>& C : Cells) if (!Wanted.Contains(C.Key)) Drop.Add(C.Key);
    for (const int64 Id : Drop) DropCell(Id);
    for (const auto& W : Want) WantCell(W.Get<2>(), W.Get<1>(), false);
}

// The player walked over an exterior cell border: the game's parent cell of the player follows the grid cell under it (PlayerCharacter::SetParentCell 0x0094cae0 is called by the
// cell change in tes.cpp). UNvGame::SetPos sets PlayerCell / PlayerWorld; the pawn's own state is not touched (same position and heading are written back).
void ANvWorld::TrackPlayerCell(FIntPoint, int64 CellId)
{
    if (!Game || !CellId || Game->PlayerCell == CellId) return;
    FNvRefState& P = Game->Player();
    Game->SetPos(NvPlayerRef, CellId, CurWorld, P.Pos, P.Rot);
}

void ANvWorld::WantCell(int64 CellId, FIntPoint Grid, bool bInterior)
{
    if (Cells.Contains(CellId) || Pending.Contains(CellId)) return;
    TSharedPtr<FPending> P = MakeShared<FPending>(); P->CellId = CellId;
    UNvGameReader* Rd = Reader;
    P->Future = Async(EAsyncExecution::ThreadPool, [Rd, CellId, Grid, bInterior]()
    {
        TSharedPtr<FNvCellData> D = MakeShared<FNvCellData>();
        NvBuildCellData(*Rd, CellId, *D);
        return D;
    });
    Pending.Add(CellId, P);
}

void ANvWorld::Poll()
{
    TArray<int64> Ready;
    for (const TPair<int64, TSharedPtr<FPending>>& P : Pending) if (P.Value->Future.IsReady()) Ready.Add(P.Key);
    for (const int64 Id : Ready)
    {
        TSharedPtr<FNvCellData> D = Pending[Id]->Future.Get();
        Pending.Remove(Id);
        if (!Wanted.Contains(Id) || !D.IsValid() || !D->Error.IsEmpty()) { if (D.IsValid() && !D->Error.IsEmpty()) UE_LOG(LogNvWorld, Warning, TEXT("cell %08X: %s"), uint32(Id), *D->Error); continue; }
        TSharedPtr<FLiveCell> C = MakeShared<FLiveCell>();
        C->CellId = Id; C->Data = D; C->bInterior = D->bInterior; C->Grid = D->Grid;
        TMap<FString, int32> GroupOf;
        for (int32 i = 0; i < D->Placed.Num(); ++i)
        {
            const FNvPlaced& P = D->Placed[i];
            C->PlacedOf.Add(P.Ref, i);
            if (!P.Mesh.IsValid() || !P.Mesh->bOk || (!P.Mesh->Draw && !P.Mesh->Hit && P.Mesh->Moving.IsEmpty() && !MeshOf.Contains(P.Model) && !HitOf.Contains(P.Model))) continue;
            if (!EnabledNow(P)) continue;
            int32* G = GroupOf.Find(P.Model);
            if (!G) { G = &GroupOf.Add(P.Model, C->Groups.Num()); C->Groups.AddDefaulted(); }
            C->Groups[*G].Add(i);
        }
        C->Groups.Sort([](const TArray<int32>& A, const TArray<int32>& B) { return A.Num() > B.Num(); });
        TreesSkipped += D->TreesSkipped;
        Cells.Add(Id, C);
        UE_LOG(LogNvWorld, Display, TEXT("NvWorld: cell %08X %s grid %d,%d read in %.2fs: %d refs, %d to draw, %d lights"), uint32(Id), *D->EditorId, D->Grid.X, D->Grid.Y, D->Seconds, D->RefCount, D->Drawn, D->Lights);
    }
}

void ANvWorld::Build(double Budget)
{
    const double Deadline = FPlatformTime::Seconds() + Budget;
    FNvRefState& P = Game->Player();
    TArray<TSharedPtr<FLiveCell>> Todo;
    for (const TPair<int64, TSharedPtr<FLiveCell>>& C : Cells) if (!C.Value->bDone) Todo.Add(C.Value);
    if (Todo.IsEmpty()) return;
    const FVector2D At(P.Pos.X, P.Pos.Y);
    Todo.Sort([&](const TSharedPtr<FLiveCell>& A, const TSharedPtr<FLiveCell>& B)
    {
        auto D = [&](const FLiveCell& C) { return C.bInterior ? 0.0 : FVector2D::DistSquared(At, FVector2D((C.Grid.X + 0.5) * NvCellUnits, (C.Grid.Y + 0.5) * NvCellUnits)); };
        return D(*A) < D(*B);
    });
    for (const TSharedPtr<FLiveCell>& C : Todo)
    {
        StepCell(*C, Deadline);
        if (FPlatformTime::Seconds() >= Deadline) break;
    }
}

void ANvWorld::StepCell(FLiveCell& C, double Deadline)
{
    const FNvCellData& D = *C.Data;
    while (!C.bDone)
    {
        switch (C.Stage)
        {
        case 0: MakeLand(C); C.Stage = 1; break;
        case 1: if (C.LandQ < 4 && D.bLand) FillLand(C); else C.Stage = 2; break;
        case 2: if (C.NextGroup < C.Groups.Num()) MakeGroup(C, C.Groups[C.NextGroup++]); else C.Stage = 3; break;
        case 3:
            while (C.NextLight < D.Placed.Num() && FPlatformTime::Seconds() < Deadline) { const int32 I = C.NextLight++; if (D.Placed[I].Light.bValid && EnabledNow(D.Placed[I])) MakeLight(C, I); }
            if (C.NextLight >= D.Placed.Num()) { MakeWater(C); C.Stage = 4; }
            break;
        default:
            C.bDone = true;
            if (C.bInterior) ApplyInterior(SkyMode() == 1 ? &D : nullptr);   // src: sky mode 2 (fake exterior): the weather lights it (UpdateColors 0x0063b120, UpdateSun 0x00641830, UpdateFog 0x0063bce0 take the 3 || 2 branch), no interior far plane (0x008786b0: mode 1 only)
            RegisterActive();
            for (TUniquePtr<FNvWorldPart>& P : WorldParts) P->CellBuilt(*this, C.CellId);
            OnCellsChanged.Broadcast();
            // UE-side diagnostics, once per completed cell; pointer presence is not a claim of usable Lumen coverage.
            if (FParse::Param(FCommandLine::Get(), TEXT("NvRenderDiagnostics")))
            {
                int32 Components = 0, BadParents = 0, Unregistered = 0, Meshes = 0, DistanceFields = 0, Cards = 0;
                for (const TWeakObjectPtr<USceneComponent>& Part : C.Parts)
                {
                    USceneComponent* Component = Part.Get(); if (!Component) continue;
                    ++Components;
                    BadParents += Component->GetAttachParent() != GetRootComponent();
                    Unregistered += !Component->IsRegistered();
                    UStaticMeshComponent* MeshComponent = Cast<UStaticMeshComponent>(Component);
                    UStaticMesh* Mesh = MeshComponent ? MeshComponent->GetStaticMesh() : nullptr;
                    if (!Mesh) continue;
                    ++Meshes;
                    const FStaticMeshRenderData* Data = Mesh->GetRenderData();
                    if (Data && Data->LODResources.Num()) { DistanceFields += Data->LODResources[0].DistanceFieldData != nullptr; Cards += Data->LODResources[0].CardRepresentationData != nullptr; }
                }
                UE_LOG(LogNvWorld, Display, TEXT("NV_RENDER cell=%08X components=%d badParents=%d unregistered=%d meshComponents=%d distanceFieldPointers=%d cardPointers=%d"), uint32(C.CellId), Components, BadParents, Unregistered, Meshes, DistanceFields, Cards);
            }
            UE_LOG(LogNvWorld, Display, TEXT("NvWorld: cell %08X %s built"), uint32(C.CellId), *D.EditorId);
            break;
        }
        if (FPlatformTime::Seconds() >= Deadline) break;
    }
}

void ANvWorld::DropCell(int64 CellId)
{
    TSharedPtr<FLiveCell>* F = Cells.Find(CellId);
    if (!F) { Pending.Remove(CellId); return; }
    FLiveCell& C = **F;
    for (const TWeakObjectPtr<USceneComponent>& P : C.Parts)
        if (USceneComponent* S = P.Get())
        {
            if (UPrimitiveComponent* Pc = Cast<UPrimitiveComponent>(S)) { CompRef.Remove(Pc); InstRef.Remove(Pc); }
            S->DestroyComponent();
        }
    for (const FNvPlaced& P : C.Data->Placed) Draws.Remove(P.Ref);
    for (TUniquePtr<FNvWorldPart>& P : WorldParts) P->CellDropped(*this, CellId);
    Cells.Remove(CellId); Pending.Remove(CellId);
    RegisterActive();
    OnCellsChanged.Broadcast();
}

void ANvWorld::DropAll()
{
    TArray<int64> Ids; Cells.GetKeys(Ids);
    for (const int64 Id : Ids) DropCell(Id);
    Pending.Empty(); CompRef.Reset(); InstRef.Reset(); Draws.Reset();
}

void ANvWorld::RegisterActive()
{
    if (!Game) return;
    TSet<int64> Active;
    for (const TPair<int64, TSharedPtr<FLiveCell>>& C : Cells)
    {
        for (const FNvPlaced& P : C.Value->Data->Placed) Active.Add(P.Ref);
        for (const int64 A : C.Value->Data->ActorRefs) Active.Add(A);
        for (const int64 T : C.Value->Data->TriggerRefs) Active.Add(T);   // trigger volumes: no model, but active (their scripts run and actors are tested against them)
    }
    Game->SetActiveRefs(Active);
}

bool ANvWorld::EnabledNow(const FNvPlaced& P)
{
    if (Game->FindLoaded(P.Ref)) return Game->IsEnabled(P.Ref);
    return P.bEnableParent ? Game->IsEnabled(P.Ref) : !P.bDisabled;
}

// ---------------------------------------------------------------- UE objects
UStaticMesh* ANvWorld::MeshFrom(const FString& Name, const FMeshDescription& MD, const TCHAR* SlotPrefix, const TArray<UMaterialInterface*>& Mats, bool bCpu)
{
    UStaticMesh* SM = NewObject<UStaticMesh>(this, MakeUniqueObjectName(this, UStaticMesh::StaticClass(), *Name), RF_Transient);
    for (int32 i = 0; i < Mats.Num(); ++i) { const FName N(*FString::Printf(TEXT("%s%d"), SlotPrefix, i)); SM->GetStaticMaterials().Add(FStaticMaterial(Mats[i], N, N)); }
    UStaticMesh::FBuildMeshDescriptionsParams P;
    P.bFastBuild = true; P.bBuildSimpleCollision = false; P.bAllowCpuAccess = bCpu; P.bMarkPackageDirty = false;
    TArray<const FMeshDescription*> Descs; Descs.Add(&MD);
    SM->BuildFromMeshDescriptions(Descs, P);
    if (bCpu && SM->GetBodySetup()) { SM->GetBodySetup()->CollisionTraceFlag = CTF_UseComplexAsSimple; SM->GetBodySetup()->bDoubleSidedGeometry = true; }
    return SM;
}

UMaterialInstanceDynamic* ANvWorld::LookOf(const FNvSection& S)
{
    const FString Key = S.Key();
    if (TObjectPtr<UMaterialInstanceDynamic>* F = Looks.Find(Key)) return *F;
    UMaterialInterface* Parent = NvMaterialParent(S.bMasked ? ENvLook::Masked : (S.bBlend ? ENvLook::Blend : ENvLook::Opaque), S.bTwoSided);
    UMaterialInstanceDynamic* MI = Parent ? UMaterialInstanceDynamic::Create(Parent, this) : nullptr;
    if (MI)
    {
        if (UTexture2D* T = S.Diffuse.IsEmpty() ? nullptr : NvLoadTexture(*Reader, S.Diffuse)) MI->SetTextureParameterValue(TEXT("Diffuse"), T);
        if (UTexture2D* T = S.Normal.IsEmpty() ? nullptr : NvLoadTexture(*Reader, S.Normal)) { MI->SetTextureParameterValue(TEXT("Normal"), T); MI->SetScalarParameterValue(TEXT("HasNormal"), 1.f); }
        if (UTexture2D* T = S.Glow.IsEmpty() ? nullptr : NvLoadTexture(*Reader, S.Glow)) { MI->SetTextureParameterValue(TEXT("GlowMap"), T); MI->SetScalarParameterValue(TEXT("GlowAmt"), 1.f); }
        if (S.bMasked) MI->SetScalarParameterValue(TEXT("Threshold"), S.Cutoff);
        Looks.Add(Key, MI);
    }
    return MI;
}

UMaterialInstanceDynamic* ANvWorld::GroundLook(const FNvLandQuad& Q, bool bFill)
{
    const FString Key = TEXT("G|") + FString::Join(Q.Tex, TEXT("|")) + TEXT("|") + FString::Join(Q.Normal, TEXT("|"));
    UMaterialInstanceDynamic* MI = nullptr;
    if (TObjectPtr<UMaterialInstanceDynamic>* F = Looks.Find(Key)) MI = *F;
    else if (UMaterialInterface* Parent = NvMaterialParent(ENvLook::Ground, false)) { MI = UMaterialInstanceDynamic::Create(Parent, this); Looks.Add(Key, MI); }
    if (MI && bFill && !LooksFilled.Contains(Key))
    {
        LooksFilled.Add(Key);
        for (int32 k = 0; k <= NvLandLayers && k < Q.Tex.Num(); ++k)           // an empty slot has weight 0: its textures stay at the material's defaults
        {
            if (Q.Tex[k].IsEmpty()) continue;
            if (UTexture2D* T = NvLoadTexture(*Reader, Q.Tex[k])) MI->SetTextureParameterValue(*FString::Printf(TEXT("L%d"), k), T);
            if (!Q.Normal[k].IsEmpty()) if (UTexture2D* T = NvLoadTexture(*Reader, Q.Normal[k])) MI->SetTextureParameterValue(*FString::Printf(TEXT("N%d"), k), T);
        }
    }
    return MI;
}

ANvWorld::FAsset& ANvWorld::AssetOf(FNvModel& M)
{
    FAsset& A = Assets.FindOrAdd(M.Path);
    if (A.bTried) return A;
    A.bTried = true;
    A.bDrawCollides = M.HitTris == 0 && M.HavokNotes > 0;       // Havok parts the reader could not turn into triangles: collide with the drawn triangles instead (see the check)
    if (M.Draw)
    {
        TArray<UMaterialInterface*> Mats;
        for (const FNvSection& S : M.Sections) Mats.Add(LookOf(S));
        A.Draw = MeshFrom(FPaths::GetBaseFilename(M.Path), *M.Draw, TEXT("S"), Mats, A.bDrawCollides);
        MeshOf.Add(M.Path, A.Draw);
        M.Draw.Reset();
    }
    for (int32 k = 0; k < M.Moving.Num(); ++k)                                  // door leaves: one mesh per moving node, points relative to the node
    {
        FNvMovePart& Pt = M.Moving[k];
        TArray<UMaterialInterface*> Mats; for (const FNvSection& S : Pt.Sections) Mats.Add(LookOf(S));
        UStaticMesh* SM = MeshFrom(FPaths::GetBaseFilename(M.Path) + FString::Printf(TEXT("_leaf%d"), Pt.Anim), *Pt.Draw, TEXT("S"), Mats, A.bDrawCollides);
        MeshOf.Add(M.Path + FString::Printf(TEXT("#%d"), Pt.Anim), SM); A.Move.Add(SM);
        Pt.Draw.Reset();
    }
    if (M.Hit)
    {
        A.Hit = MeshFrom(TEXT("Hit_") + FPaths::GetBaseFilename(M.Path), *M.Hit, TEXT("Hit"), {nullptr}, true);
        HitOf.Add(M.Path, A.Hit);
        M.Hit.Reset();
    }
    return A;
}

void ANvWorld::MakeLand(FLiveCell& C)
{
    const FNvCellData& D = *C.Data;
    if (!D.bLand || !D.LandMesh) return;
    TArray<UMaterialInterface*> Mats;
    for (int32 q = 0; q < 4; ++q) Mats.Add(GroundLook(D.Quad[q], false));
    UStaticMesh* SM = MeshFrom(FString::Printf(TEXT("Land_%d_%d"), D.Grid.X, D.Grid.Y), *D.LandMesh, TEXT("Q"), Mats, true);
    UStaticMeshComponent* Gc = NewObject<UStaticMeshComponent>(this);
    Gc->SetMobility(EComponentMobility::Static);
    Gc->SetStaticMesh(SM);
    Gc->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
    Gc->SetupAttachment(GetRootComponent()); Gc->SetAbsolute(true, true, true);
    Gc->RegisterComponent();
    C.Parts.Add(Gc);
    C.Data->LandMesh.Reset();                                                   // the component holds the mesh now
}

void ANvWorld::FillLand(FLiveCell& C)
{
    const FNvCellData& D = *C.Data;
    UMaterialInstanceDynamic* MI = GroundLook(D.Quad[C.LandQ], true);   // one quadrant per call: its textures load now
    (void)MI;
    ++C.LandQ;
}

void ANvWorld::MakeWater(FLiveCell& C)
{
    const FNvCellData& D = *C.Data;
    if (!D.bWater) return;
    UMaterialInterface* Parent = NvMaterialParent(ENvLook::Water, true);
    if (!Parent) return;
    UStaticMesh* Plane = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane"));   // 100 x 100 cm
    if (!Plane) return;
    FVector2D Lo, Hi;
    if (D.bInterior) { Lo = D.Extent.Min - FVector2D(2000, 2000); Hi = D.Extent.Max + FVector2D(2000, 2000); }
    else { Lo = FVector2D(D.Grid.X * double(NvCellUnits), D.Grid.Y * double(NvCellUnits)); Hi = Lo + FVector2D(NvCellUnits, NvCellUnits); }
    const FVector A = NvPosToUE(FVector(Lo.X, Lo.Y, D.WaterHeight)), B = NvPosToUE(FVector(Hi.X, Hi.Y, D.WaterHeight));
    UStaticMeshComponent* W = NewObject<UStaticMeshComponent>(this);
    W->SetMobility(EComponentMobility::Static);
    W->SetStaticMesh(Plane);
    UMaterialInstanceDynamic* MI = UMaterialInstanceDynamic::Create(Parent, this);
    MI->SetVectorParameterValue(TEXT("Tint"), FLinearColor(FColor(D.WaterShallow.R, D.WaterShallow.G, D.WaterShallow.B)));   // the colour at the surface (shallow); depth blending is in the water shader (U_WaterLook)
    MI->SetScalarParameterValue(TEXT("Opacity"), D.WaterOpacity);
    W->SetMaterial(0, MI);
    Looks.Add(FString::Printf(TEXT("Water|%lld"), C.CellId), MI);       // keeps it alive (UPROPERTY map)
    W->SetCollisionEnabled(ECollisionEnabled::NoCollision); W->SetCastShadow(false);
    W->SetupAttachment(GetRootComponent()); W->SetAbsolute(true, true, true);
    W->SetWorldLocation((A + B) * 0.5);
    W->SetWorldScale3D(FVector(FMath::Abs(B.X - A.X) / 100.0, FMath::Abs(B.Y - A.Y) / 100.0, 1.0));
    W->RegisterComponent();
    C.Parts.Add(W);
}

void ANvWorld::MakeLight(FLiveCell& C, int32 I)
{
    const FNvPlaced& P = C.Data->Placed[I];
    const FNvLightDesc& L = P.Light;
    if (L.Flags & 4) return;                                                    // negative light (U_NegativeLight)
    const bool bSpot = (L.Flags & 0x200) != 0;                                  // LIGH flag "Spot Light" (xEdit wbDefinitionsFNV)
    ULightComponent* Lc;
    // Radius = LIGH radius (or the reference's own, set in the data half); falloff = the game's (1 - (d/R)^2): ShadowSceneLight::ComputeLightAttenuation 0x00b9bc50
    // luminance = max(colour x dimmer) x (1 - min(d/R, 1)^2) (and the pixel shaders SLS2011 / SLS2031 use the same 1 - (d/R)^2). UE's non-inverse-square falloff is pow(1 - (d/R)^2, exponent) (DynamicLightingCommon.ush 25-28): exponent 2.2 = the game's curve after the gamma output (LIGHT MATHS).
    if (bSpot)
    {
        USpotLightComponent* S = NewObject<USpotLightComponent>(this); S->SetIntensityUnits(ELightUnits::Unitless);
        S->SetOuterConeAngle(FMath::Clamp(L.Fov * 0.5f, 1.f, 80.f));              // LIGH FOV is the full angle; the clamp is UE's own limit (UE side)
        S->SetAttenuationRadius(L.Radius * float(NvUnitCm)); S->SetUseInverseSquaredFalloff(false); S->SetLightFalloffExponent(NvGameGamma); Lc = S;   // mask = (1 - (d/R)^2)^2.2: UE shows (c^2.2 x mask)^(1/2.2) = c x (1 - (d/R)^2), the game's value (LIGHT MATHS)
    }
    else
    {
        UPointLightComponent* S = NewObject<UPointLightComponent>(this); S->SetIntensityUnits(ELightUnits::Unitless);
        S->SetAttenuationRadius(L.Radius * float(NvUnitCm)); S->SetUseInverseSquaredFalloff(false); S->SetLightFalloffExponent(NvGameGamma); Lc = S;
    }
    Lc->SetMobility(EComponentMobility::Movable);
    Lc->SetLightColor(NvGameLinear(L.Color.R / 255.f, L.Color.G / 255.f, L.Color.B / 255.f));   // colour = byte / 255 (CreateLight 0x0050d810, DAT_0101e568 = 255), as UE linear c^2.2 (LIGHT MATHS, NvWorldSky.cpp)
    Lc->SetIntensity(NvLightPerGame * FMath::Pow(L.Fade, NvGameGamma));        // dimmer = LIGH FNAM: SetDimmer(fFadeAmount) in CreateLight; (c x dimmer)^2.2 = c^2.2 x dimmer^2.2
    const float Start = NvIniFloat(*Reader, TEXT("Display"), TEXT("fLightLODDefaultStartFade"), 1000.f), Range = NvIniFloat(*Reader, TEXT("Display"), TEXT("fLightLODRange"), 500.f);   // src: ini [Display]; renderer.cpp 2056
    Lc->SetMaxDrawDistance((Start + Range + L.Radius) * float(NvUnitCm)); Lc->SetMaxDistanceFadeRange(Range * float(NvUnitCm));      // game: fade over Start..Start+Range from the light's edge (U_LightLod)
    Lc->SetCastShadows(false);                                                  // UE side (cost); the game's shadow lights are the spot-shadow flag 0x400 only
    Lc->SetupAttachment(GetRootComponent()); Lc->SetAbsolute(true, true, true);
    Lc->SetWorldLocation(P.Xf.GetLocation());
    Lc->RegisterComponent();
    C.Parts.Add(Lc);
    if (L.Flags & (0x8 | 0x40 | 0x80 | 0x100)) { FFlicker F; F.Light = Lc; F.Home = P.Xf; F.Fade = L.Fade; F.Cur = L.Fade; F.Flags = L.Flags; Flickers.Add(F); }   // animated by TickLights
    FRefDraw& D = Draws.FindOrAdd(P.Ref);
    D.Light = Lc; D.Home = D.Now = P.Xf; D.bShown = true; D.Cell = C.CellId; D.bDoor = P.bDoor;
}

void ANvWorld::MakeGroup(FLiveCell& C, const TArray<int32>& Group)
{
    const FNvCellData& D = *C.Data;
    FNvModel& M = *D.Placed[Group[0]].Mesh;
    FAsset& A = AssetOf(M);
    if (!A.Draw && !A.Hit && A.Move.IsEmpty()) return;
    if (Group.Num() < 2 || !A.Move.IsEmpty()) { for (const int32 I : Group) SpawnSingle(C, I); return; }      // a model with door leaves is never instanced: each door moves on its own
    bool bStaticOnly = true;
    TArray<FTransform> Xf; TArray<int64> Refs;
    for (const int32 I : Group) { const FNvPlaced& P = D.Placed[I]; Xf.Add(P.Xf); Refs.Add(P.Ref); if (P.bActivatable || P.bDoor || P.bEnableParent) bStaticOnly = false; }
    auto MakeIsm = [&](UStaticMesh* Mesh, bool bCollide) -> UInstancedStaticMeshComponent*
    {
        UInstancedStaticMeshComponent* Ic = NewObject<UInstancedStaticMeshComponent>(this);
        Ic->SetMobility(bStaticOnly ? EComponentMobility::Static : EComponentMobility::Movable);
        Ic->SetStaticMesh(Mesh);
        if (bCollide) Ic->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName); else Ic->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Ic->SetupAttachment(GetRootComponent()); Ic->SetAbsolute(true, true, true);
        Ic->RegisterComponent();
        Ic->AddInstances(Xf, false, true);
        C.Parts.Add(Ic); InstRef.Add(Ic, Refs);
        return Ic;
    };
    UInstancedStaticMeshComponent* Dr = A.Draw ? MakeIsm(A.Draw, A.bDrawCollides) : nullptr;
    UInstancedStaticMeshComponent* Hi = A.Hit ? MakeIsm(A.Hit, true) : nullptr;
    if (Hi) Hi->SetVisibility(false);                                           // collision only: the drawn model is its own component
    for (int32 k = 0; k < Group.Num(); ++k)
    {
        const FNvPlaced& P = D.Placed[Group[k]];
        FRefDraw& R = Draws.FindOrAdd(P.Ref);
        R.Draw = Dr; R.DrawIdx = Dr ? k : -1; R.Hit = Hi; R.HitIdx = Hi ? k : -1;
        R.Home = R.Now = P.Xf; R.bShown = true; R.Cell = C.CellId; R.bDoor = P.bDoor; R.bSliding = (P.DoorFlags & 16) != 0; R.bDrawCollides = A.bDrawCollides;
    }
}

void ANvWorld::SpawnSingle(FLiveCell& C, int32 I)
{
    const FNvPlaced& P = C.Data->Placed[I];
    if (!P.Mesh.IsValid() || !P.Mesh->bOk) return;
    FAsset& A = AssetOf(*P.Mesh);
    FRefDraw& R = Draws.FindOrAdd(P.Ref);
    R.Home = R.Now = P.Xf; R.bShown = true; R.Cell = C.CellId; R.bDoor = P.bDoor; R.bSliding = (P.DoorFlags & 16) != 0; R.bDrawCollides = A.bDrawCollides;
    auto One = [&](UStaticMesh* Mesh, bool bCollide, bool bVisible) -> UStaticMeshComponent*
    {
        UStaticMeshComponent* S = NewObject<UStaticMeshComponent>(this);
        S->SetMobility(EComponentMobility::Movable);
        S->SetStaticMesh(Mesh);
        if (bCollide) S->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName); else S->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        S->SetupAttachment(GetRootComponent()); S->SetAbsolute(true, true, true);
        S->SetWorldTransform(P.Xf);
        S->SetVisibility(bVisible);
        S->RegisterComponent();
        C.Parts.Add(S); CompRef.Add(S, P.Ref);
        return S;
    };
    if (A.Draw) { R.Draw = One(A.Draw, A.bDrawCollides, true); R.DrawIdx = -1; }
    if (A.Hit) { R.Hit = One(A.Hit, true, false); R.HitIdx = -1; }
    R.MoveComp.Reset(); R.MoveAnim.Reset();
    for (int32 k = 0; k < A.Move.Num() && k < P.Mesh->Moving.Num(); ++k)
    {
        R.MoveComp.Add(Cast<UStaticMeshComponent>(One(A.Move[k], A.bDrawCollides, true))); R.MoveAnim.Add(P.Mesh->Moving[k].Anim);
    }
    if (!R.MoveComp.IsEmpty())
    {
        R.Model = P.Mesh;
        const FNvRefState* St = Game->FindLoaded(P.Ref); R.bOpen = St && St->bOpen;
        PoseDoor(R, R.bOpen, 0, true);
    }
}

// door leaves at a time of the model's own sequence: the node's frame (FNif::AnimAt) in the reference's frame. FNifXf is game axes; UE mirrors y.
void ANvWorld::PoseDoor(FRefDraw& D, bool bOpen, double Seconds, bool bFinal)
{
    if (!D.Model.IsValid() || !D.Model->Motion.IsValid()) return;
    const FNvModel& M = *D.Model;
    for (int32 k = 0; k < D.MoveComp.Num(); ++k)
    {
        UStaticMeshComponent* Comp = D.MoveComp[k].Get(); if (!Comp) continue;
        const int32 A = D.MoveAnim[k];
        const FNifXf X = bFinal ? (bOpen ? M.Motion->AnimAt(A, M.OpenSeconds, TEXT("Open")) : M.Motion->AnimAt(A, 0.f)) : M.Motion->AnimAt(A, float(Seconds), bOpen ? TEXT("Open") : TEXT("Close"));
        const double CM = NvUnitCm;
        const FMatrix Mx(FVector(X.X.X, -X.X.Y, X.X.Z), FVector(-X.Y.X, X.Y.Y, -X.Y.Z), FVector(X.Z.X, -X.Z.Y, X.Z.Z), FVector(X.T.X * CM, -X.T.Y * CM, X.T.Z * CM));
        Comp->SetWorldTransform(FTransform(Mx) * D.Now);
    }
}

void ANvWorld::TickDoors()
{
    if (DoorRuns.IsEmpty()) return;
    const double Now = FPlatformTime::Seconds(); TArray<int64> Done;
    for (const TPair<int64, FDoorRun>& R : DoorRuns)
    {
        FRefDraw* D = Draws.Find(R.Key);
        if (!D || !D->Model.IsValid()) { Done.Add(R.Key); continue; }
        const double T = Now - R.Value.Start; const float Len = R.Value.bOpen ? D->Model->OpenSeconds : D->Model->CloseSeconds;
        if (T >= Len) { PoseDoor(*D, R.Value.bOpen, 0, true); Done.Add(R.Key); } else PoseDoor(*D, R.Value.bOpen, T, false);
    }
    for (const int64 Id : Done) DoorRuns.Remove(Id);
}

// ---------------------------------------------------------------- references changing while the game runs
void ANvWorld::PlaceRef(FRefDraw& D, const FTransform& Xf, bool bShow, bool bBlock)
{
    D.Now = Xf; D.bShown = bShow;
    FTransform T = Xf; if (!bShow) T.SetScale3D(FVector(0.0001));              // UE side, not a game value: an instance cannot be removed without shifting the others, so a hidden one is shrunk to a speck
    auto Move = [&](UPrimitiveComponent* P, int32 Idx, bool bCollides, bool bVisibleWhenShown)
    {
        if (!P) return;
        if (UInstancedStaticMeshComponent* Ic = Cast<UInstancedStaticMeshComponent>(P)) { if (Idx >= 0) Ic->UpdateInstanceTransform(Idx, T, true, true, true); return; }
        P->SetWorldTransform(Xf);
        P->SetVisibility(bShow && bVisibleWhenShown);
        if (bCollides) P->SetCollisionEnabled(bShow && bBlock ? ECollisionEnabled::QueryAndPhysics : ECollisionEnabled::NoCollision);
    };
    Move(D.Draw.Get(), D.DrawIdx, D.bDrawCollides, true);
    Move(D.Hit.Get(), D.HitIdx, true, false);
    for (const TWeakObjectPtr<UStaticMeshComponent>& L : D.MoveComp)             // leaves: placed by PoseDoor; shown / hidden here
        if (UStaticMeshComponent* Lc = L.Get()) { Lc->SetVisibility(bShow); if (D.bDrawCollides) Lc->SetCollisionEnabled(bShow && bBlock ? ECollisionEnabled::QueryAndPhysics : ECollisionEnabled::NoCollision); }
    if (ULightComponent* L = D.Light.Get()) { L->SetWorldLocation(Xf.GetLocation()); L->SetVisibility(bShow); }
}

void ANvWorld::RefChanged(int64 Id, ENvRefChange What)
{
    if (What != ENvRefChange::Enabled && What != ENvRefChange::Moved && What != ENvRefChange::Destroyed && What != ENvRefChange::Deleted && What != ENvRefChange::Open) return;
    if (!Draws.Contains(Id)) { bool bOurs = false; for (const TPair<int64, TSharedPtr<FLiveCell>>& C : Cells) if (C.Value->PlacedOf.Contains(Id)) { bOurs = true; break; } if (!bOurs) return; }
    ApplyRef(Id);
}

void ANvWorld::ApplyRef(int64 Id)
{
    FNvRefState* S = Game->FindLoaded(Id);
    // the destroyed flag (form flag 0x00800000, IsDestroyed 0x00477ba0) does not hide the 3D: its readers are activation, prompts, targets, doors, sounds, hits (exe call list);
    //   only a deleted reference goes. (Was: destroyed refs hidden: the Vigor Tester vanished at VCG01 stage 65, VCG01VigorTesterREF.SetDestroyed 1.)
    const bool bEnabled = !(S && S->bDeleted) && Game->IsEnabled(Id);
    FRefDraw* D = Draws.Find(Id);
    if (!D)                                                                      // enabled after the cell was built without it
    {
        if (!bEnabled) return;
        for (const TPair<int64, TSharedPtr<FLiveCell>>& C : Cells)
            if (const int32* I = C.Value->PlacedOf.Find(Id))
            {
                if (!C.Value->bDone) return;                                     // the cell's own build will see the new state
                SpawnSingle(*C.Value, *I);
                if (C.Value->Data->Placed[*I].Light.bValid) MakeLight(*C.Value, *I);
                break;
            }
        D = Draws.Find(Id);
        if (!D) return;
    }
    FTransform Xf = D->Home; bool bHere = true;
    if (S && S->bLoaded)
    {
        Xf = NvToUE(S->Pos, S->Rot, S->Scale > 0 ? S->Scale : 1.f);
        if (S->Cell && S->Cell != D->Cell && !Cells.Contains(S->Cell)) bHere = false;      // moved out of the loaded area
        const bool bWas = D->bOpen; D->bOpen = S->bOpen;
        if (!D->MoveComp.IsEmpty() && bWas != D->bOpen) DoorRuns.Add(Id, FDoorRun{FPlatformTime::Seconds(), D->bOpen});   // the model's own Open / Close sequence starts
    }
    PlaceRef(*D, Xf, bEnabled && bHere, !(D->bDoor && D->bOpen && !D->MoveComp.IsEmpty()));          // U_DoorCollision
    if (!D->MoveComp.IsEmpty() && !DoorRuns.Contains(Id)) PoseDoor(*D, D->bOpen, 0, true);
}

// ---------------------------------------------------------------- what other agents ask
TArray<int64> ANvWorld::LoadedActorRefs() const
{
    TArray<int64> Out;
    for (const TPair<int64, TSharedPtr<FLiveCell>>& C : Cells) Out.Append(C.Value->Data->ActorRefs);
    return Out;
}

int64 ANvWorld::RefFromHit(const FHitResult& Hit) const
{
    UPrimitiveComponent* C = Hit.GetComponent();
    if (!C) return 0;
    if (const TArray<int64>* A = InstRef.Find(C)) return A->IsValidIndex(Hit.Item) ? (*A)[Hit.Item] : 0;
    if (const int64* R = CompRef.Find(C)) return *R;
    return 0;
}

UPrimitiveComponent* ANvWorld::ComponentOfRef(int64 RefId) const
{
    const FRefDraw* D = Draws.Find(RefId);
    if (!D) return nullptr;
    return D->Draw.IsValid() ? D->Draw.Get() : D->Hit.Get();
}

bool ANvWorld::IsAreaReady() const
{
    if (!Game) return false;
    if (bInInterior) { const TSharedPtr<FLiveCell>* C = Cells.Find(InteriorCell); return C && (*C)->bDone; }
    if (!Index.IsValid()) return false;
    const FNvRefState* P = Game->FindLoaded(NvPlayerRef);
    if (!P) return false;
    const int64* Id = Index->Cells.Find(NvGridOf(P->Pos.X, P->Pos.Y));
    if (!Id) return true;                                                        // no cell here (ocean): nothing to wait for
    const TSharedPtr<FLiveCell>* C = Cells.Find(*Id);
    return C && (*C)->bDone;
}

FString ANvWorld::StatusLine() const
{
    int32 Done = 0, Drawn = 0; for (const TPair<int64, TSharedPtr<FLiveCell>>& C : Cells) { if (C.Value->bDone) ++Done; Drawn += C.Value->Data->Drawn; }
    return FString::Printf(TEXT("cells %d built / %d reading, %d refs drawn, %d trees skipped%s"), Done, Pending.Num() + Cells.Num() - Done, Drawn, TreesSkipped, bIndexWait ? TEXT(", indexing the world") : TEXT(""));
}

// ================================================================ the "World" check (headless: the data half, no spawned actors)
namespace
{
struct FAgg
{
    int32 Cells = 0, Refs = 0, Drawn = 0, Lights = 0, Trees = 0, Disabled = 0, LandCells = 0, Water = 0, Actors = 0, WithModel = 0, ModelOk = 0, ModelFailed = 0, LandDropped = 0; TSet<FString> DoorModels;
    int64 TrisPlaced = 0, HitPlaced = 0, VertsPlaced = 0; double Seconds = 0;
    TMap<FString, int32> ByBase, Skipped; TMap<FString, TSharedPtr<FNvModel>> Models; TSet<FString> LandTex;
};

void Add(FAgg& A, const FNvCellData& D)
{
    ++A.Cells; A.Refs += D.RefCount; A.Drawn += D.Drawn; A.Lights += D.Lights; A.Trees += D.TreesSkipped; A.Disabled += D.InitiallyDisabled; A.Actors += D.ActorRefs.Num();
    A.LandCells += D.bLand ? 1 : 0; A.Water += D.bWater ? 1 : 0; A.Seconds += D.Seconds; A.LandDropped += D.LandLayersDropped;
    for (const TPair<FString, int32>& P : D.RefsByBase) A.ByBase.FindOrAdd(P.Key) += P.Value;
    for (const TPair<FString, int32>& P : D.Skipped) A.Skipped.FindOrAdd(P.Key) += P.Value;
    for (const FNvPlaced& P : D.Placed)
        if (P.Mesh.IsValid())
        {
            ++A.WithModel; A.Models.Add(P.Model, P.Mesh); if (P.bDoor) A.DoorModels.Add(P.Model);
            if (P.Mesh->bOk) { ++A.ModelOk; A.TrisPlaced += P.Mesh->Tris; A.HitPlaced += P.Mesh->HitTris; A.VertsPlaced += P.Mesh->Verts; } else ++A.ModelFailed;
        }
    if (D.bLand) for (int32 q = 0; q < 4; ++q) { for (const FString& T : D.Quad[q].Tex) if (!T.IsEmpty()) A.LandTex.Add(T); for (const FString& T : D.Quad[q].Normal) if (!T.IsEmpty()) A.LandTex.Add(T); }
}

void Describe(FString& Rep, const TCHAR* Title, FAgg& A, UNvGameReader& R)
{
    Rep += FString::Printf(TEXT("\n=== %s ===\n"), Title);
    Rep += FString::Printf(TEXT("cells %d (land %d, water %d), refs %d, ACHR/ACRE left to the actor code %d, drawn %d (of which lights %d), initially disabled kept for Enable %d, trees skipped %d, read+parse %.2fs\n"),
        A.Cells, A.LandCells, A.Water, A.Refs, A.Actors, A.Drawn, A.Lights, A.Disabled, A.Trees, A.Seconds);
    Rep += TEXT("refs by base type: ");
    { TArray<FString> K; A.ByBase.GetKeys(K); K.Sort(); for (const FString& S : K) Rep += FString::Printf(TEXT("%s=%d "), *S, A.ByBase[S]); Rep += TEXT("\n"); }
    Rep += TEXT("skipped (reason = refs): ");
    { TArray<FString> K; A.Skipped.GetKeys(K); K.Sort(); for (const FString& S : K) Rep += FString::Printf(TEXT("[%s = %d] "), *S, A.Skipped[S]); Rep += TEXT("\n"); }
    int32 Failed = 0, WithHit = 0, HavokUnread = 0; int64 DistinctTris = 0, DistinctHit = 0; TArray<FString> FailList;
    TSet<FString> Tex = A.LandTex;
    for (const TPair<FString, TSharedPtr<FNvModel>>& M : A.Models)
    {
        const FNvModel& N = *M.Value;
        if (!N.bOk) { ++Failed; if (FailList.Num() < 12) FailList.Add(FString::Printf(TEXT("%s (%s)"), *N.Path, *N.Error)); continue; }
        DistinctTris += N.Tris; DistinctHit += N.HitTris; if (N.HitTris) ++WithHit; if (N.HitTris == 0 && N.HavokNotes) ++HavokUnread;
        for (const FNvSection& S : N.Sections) { if (!S.Diffuse.IsEmpty()) Tex.Add(S.Diffuse); if (!S.Normal.IsEmpty()) Tex.Add(S.Normal); if (!S.Glow.IsEmpty()) Tex.Add(S.Glow); }
    }
    Rep += FString::Printf(TEXT("placed refs with a model path %d: parsed ok %d, model failed %d (%.2f%% ok)\n"), A.WithModel, A.ModelOk, A.ModelFailed, A.WithModel ? 100.0 * A.ModelOk / A.WithModel : 100.0);
    Rep += FString::Printf(TEXT("distinct models %d, failed to parse %d, with Havok triangles %d, Havok parts unread (collide with render triangles) %d\n"), A.Models.Num(), Failed, WithHit, HavokUnread);
    for (const FString& S : FailList) Rep += TEXT("  failed: ") + S + TEXT("\n");
    Rep += FString::Printf(TEXT("triangles: placed %lld (render), %lld (collision); distinct models %lld (render), %lld (collision); vertices placed %lld\n"), A.TrisPlaced, A.HitPlaced, DistinctTris, DistinctHit, A.VertsPlaced);
    int32 Found = 0; TArray<FString> Missing; TArray<FString> TexList = Tex.Array(); TexList.Sort();
    for (const FString& T : TexList) { if (NvTextureExists(R, T)) ++Found; else Missing.Add(T); }
    Rep += FString::Printf(TEXT("textures referenced %d: found %d, missing %d\n"), TexList.Num(), Found, Missing.Num());
    for (int32 i = 0; i < Missing.Num() && i < 30; ++i) Rep += TEXT("  missing: ") + Missing[i] + TEXT("\n");
}

// bounds of a mesh description's points
FBox MeshBounds(const FMeshDescription& MD)
{
    FBox B(EForceInit::ForceInit);
    FStaticMeshConstAttributes A(MD); TVertexAttributesConstRef<FVector3f> P = A.GetVertexPositions();
    for (const FVertexID V : MD.Vertices().GetElementIDs()) B += FVector(P[V]);
    return B;
}

// collision size proof: the Havok triangles' bounds against the render triangles' bounds of the same model (ratio of the box diagonals; ~1 when the Havok scale is right)
bool CollisionRatios(FString& Rep, FAgg& Ext)
{
    struct FRatio { FString Path; float Ratio; FVector HitSize, DrawSize; };
    TArray<FRatio> List;
    for (const TPair<FString, TSharedPtr<FNvModel>>& M : Ext.Models)
    {
        const FNvModel& N = *M.Value;
        if (!N.bOk || !N.Draw || !N.Hit || N.Bounds.GetSize().Size() < 1.0) continue;
        const FBox HB = MeshBounds(*N.Hit);
        if (!HB.IsValid) continue;
        List.Add({N.Path, float(HB.GetSize().Size() / N.Bounds.GetSize().Size()), HB.GetSize(), N.Bounds.GetSize()});
    }
    Rep += FString::Printf(TEXT("\n=== Collision size proof (Havok scale %.7f): collision box diagonal / render box diagonal, models with both: %d of %d ===\n"), FNif::HavokScaleFo, List.Num(), Ext.Models.Num());
    if (List.IsEmpty()) { Rep += TEXT("FAIL: no model has both collision and render triangles\n"); return false; }
    List.Sort([](const FRatio& A, const FRatio& B) { return A.Ratio < B.Ratio; });
    const int32 Step = FMath::Max(1, List.Num() / 20);
    for (int32 I = 0; I < List.Num(); I += Step) Rep += FString::Printf(TEXT("  ratio %6.3f  collision %7.1f x %7.1f x %7.1f cm, render %7.1f x %7.1f x %7.1f cm  %s\n"), List[I].Ratio, List[I].HitSize.X, List[I].HitSize.Y, List[I].HitSize.Z, List[I].DrawSize.X, List[I].DrawSize.Y, List[I].DrawSize.Z, *List[I].Path);
    const float Min = List[0].Ratio, Max = List.Last().Ratio, Med = List[List.Num() / 2].Ratio;
    Rep += FString::Printf(TEXT("collision / render ratio over %d models: min %.3f  median %.3f  max %.3f  (must have median 0.8 .. 1.25)\n"), List.Num(), Min, Med, Max);
    if (Med < 0.8f || Med > 1.25f) { Rep += TEXT("FAIL: median collision / render ratio outside 0.8 .. 1.25\n"); return false; }
    return true;
}

// what the door models hold: moving nodes and their own Open / Close sequences (decides what the world can animate)
void DoorSurvey(UNvGameReader& R, FString& Rep, const FAgg& A)
{
    int32 Shown = 0;
    Rep += TEXT("\n=== Door models: the model's own animation ===\n");
    for (const FString& Key : A.DoorModels)
    {
        if (Shown >= 12) break;
        TArray<uint8> Bytes; FString E; FNif Nif;
        if (!R.ReadAsset(Key, Bytes, E) || !Nif.Parse(Bytes, E)) { Rep += FString::Printf(TEXT("  %s: unreadable (%s)\n"), *Key, *E); continue; }
        int32 Moving = 0; for (const FNifShape& S : Nif.Shapes) if (S.Anim >= 0) ++Moving;
        FString Names; for (const FNif::FSequence& Sq : Nif.Sequences) Names += Sq.Name + TEXT(" ");
        Rep += FString::Printf(TEXT("  %s: shapes %d (on a moving node %d), moving nodes %d, sequences [%s], Open tracks %s len %.2fs, Close tracks %s len %.2fs\n"), *Key, Nif.Shapes.Num(), Moving, Nif.Anims.Num(), *Names,
            Nif.HasSeq(TEXT("Open")) ? TEXT("yes") : TEXT("no"), Nif.SeqLength(TEXT("Open")), Nif.HasSeq(TEXT("Close")) ? TEXT("yes") : TEXT("no"), Nif.SeqLength(TEXT("Close")));
        ++Shown;
    }
    if (Shown == 0) Rep += TEXT("  (no door in this sample)\n");
}

bool RunWorldCheck(UNvGameReader& R, const FString& Params, FString& Rep)
{
    const double T0 = FPlatformTime::Seconds();
    bool bPass = true;
    int32 MeshTest = 6; FParse::Value(*Params, TEXT("mesh="), MeshTest);
    Rep += TEXT("NEW VEGAS CHECK World (data half: no actors spawned; no UE materials made)\n");
    int64 World = 0;
    for (const int64 Id : R.ListRecords(TEXT("WRLD"))) { FNvRecord W; FString E; if (R.ReadRecord(Id, W, E) && W.EditorId.Equals(TEXT("WastelandNV"), ESearchCase::IgnoreCase)) { World = Id; break; } }
    if (!World) { Rep += TEXT("FAIL: worldspace WastelandNV not found\n"); return false; }
    const double TI = FPlatformTime::Seconds();
    TSharedPtr<FNvWorldIndex> X = NvGetWorldIndex(R, World);
    Rep += FString::Printf(TEXT("world index %08X %s: %d exterior cells, %d land records, %d persistent refs placed by position (%d persistent cells, %d refs listed, %d of %d world cells unreadable); %.2fs (check wall %.2fs)\n"), uint32(World), *X->EditorId, X->CellCount, X->LandCount, X->PersistentRefs, X->PersistentCells, X->PersistentListed, X->NoGrid, X->CellCount + X->PersistentCells + X->NoGrid, X->Seconds, FPlatformTime::Seconds() - TI);

    // 5x5 cells around Goodsprings (grid -18,0)
    const FIntPoint Centre(-18, 0);
    const int64* GId = X->Cells.Find(Centre);
    if (!GId) { Rep += TEXT("FAIL: no cell at grid -18,0\n"); return false; }
    { FNvRecord C; FString E; if (R.ReadRecord(*GId, C, E)) Rep += FString::Printf(TEXT("centre cell %08X EDID '%s' name '%s'\n"), uint32(*GId), *C.EditorId, *C.Name); }
    FAgg Ext; TArray<FString> CellLines; const double TE = FPlatformTime::Seconds();
    for (int32 DY = -2; DY <= 2; ++DY)
        for (int32 DX = -2; DX <= 2; ++DX)
        {
            const int64* Id = X->Cells.Find(FIntPoint(Centre.X + DX, Centre.Y + DY));
            if (!Id) { CellLines.Add(FString::Printf(TEXT("  grid %d,%d: no cell record (open sea / unused)"), Centre.X + DX, Centre.Y + DY)); continue; }
            FNvCellData D;
            if (!NvBuildCellData(R, *Id, D)) { CellLines.Add(FString::Printf(TEXT("  grid %d,%d %08X: FAIL %s"), Centre.X + DX, Centre.Y + DY, uint32(*Id), *D.Error)); bPass = false; continue; }
            Add(Ext, D);
            CellLines.Add(FString::Printf(TEXT("  grid %d,%d %08X %-22s refs %4d drawn %4d lights %3d trees %3d land %s h %.0f..%.0f layers %d%s water %s%.0f  %.2fs"), D.Grid.X, D.Grid.Y, uint32(*Id), *D.EditorId, D.RefCount, D.Drawn, D.Lights, D.TreesSkipped,
                D.bLand ? TEXT("yes") : TEXT("NO"), D.LandMin, D.LandMax, D.LandLayers, D.LandLayersDropped ? *FString::Printf(TEXT(" (%d over 6 dropped)"), D.LandLayersDropped) : TEXT(""), D.bWater ? TEXT("") : TEXT("none "), D.bWater ? D.WaterHeight : 0.f, D.Seconds));
        }
    Rep += FString::Printf(TEXT("\nexterior 5x5 around Goodsprings built in %.2fs wall\n"), FPlatformTime::Seconds() - TE);
    for (const FString& L : CellLines) Rep += L + TEXT("\n");
    Describe(Rep, TEXT("Exterior 5x5 around Goodsprings"), Ext, R);
    if (!CollisionRatios(Rep, Ext)) bPass = false;
    DoorSurvey(R, Rep, Ext);
    if (Ext.WithModel == 0 || Ext.ModelOk * 100 < Ext.WithModel * 95) { Rep += TEXT("FAIL: fewer than 95% of refs with a model resolve to a parsed model\n"); bPass = false; }
    if (Ext.LandCells == 0) { Rep += TEXT("FAIL: no land in any cell\n"); bPass = false; }

    // Doc Mitchell's house: the cell of his ref 00104C0F
    FAgg Int;
    {
        FNvRecord Doc; FString E;
        if (!R.ReadRecord(0x104C0F, Doc, E)) { Rep += TEXT("\nFAIL: Doc Mitchell ref 00104C0F not found\n"); bPass = false; }
        else
        {
            Rep += FString::Printf(TEXT("\nDoc Mitchell ref 00104C0F (%s) is in cell %08X\n"), *Doc.Signature, uint32(Doc.CellId));
            FNvCellData D; const double TD = FPlatformTime::Seconds();
            if (!NvBuildCellData(R, Doc.CellId, D)) { Rep += TEXT("FAIL: interior unreadable: ") + D.Error + TEXT("\n"); bPass = false; }
            else
            {
                Add(Int, D);
                FString Xcll = TEXT("none");
                FCell DocCell; { FNvRecord CellRec; FString Er; if (R.ReadRecord(Doc.CellId, CellRec, Er)) NvReadCell(R, CellRec, DocCell, Er); }
                if (D.bLighting) Xcll = FString::Printf(TEXT("ambient %d,%d,%d directional %d,%d,%d rot XY %d Z %d fade %.2f fog %d,%d,%d near %.0f far %.0f clip %.0f power %.2f (template %08X inherit flags %X)"), D.Lighting.Ambient.R, D.Lighting.Ambient.G, D.Lighting.Ambient.B, D.Lighting.Directional.R, D.Lighting.Directional.G, D.Lighting.Directional.B,
                    D.Lighting.DirectionalRotXY, D.Lighting.DirectionalRotZ, D.Lighting.DirectionalFade, D.Lighting.Fog.R, D.Lighting.Fog.G, D.Lighting.Fog.B, D.Lighting.FogNear, D.Lighting.FogFar, D.Lighting.FogClip, D.Lighting.FogPower, uint32(DocCell.LightTemplate), DocCell.LightInherit);
                Rep += FString::Printf(TEXT("interior '%s' (%s) refs %d drawn %d lights %d; XCLL %s; water %s; built in %.2fs\n"), *D.EditorId, *D.Name, D.RefCount, D.Drawn, D.Lights, *Xcll, D.bWater ? TEXT("yes") : TEXT("none"), FPlatformTime::Seconds() - TD);
                Describe(Rep, TEXT("Interior (Doc Mitchell's house)"), Int, R);
                if (Int.WithModel == 0 || Int.ModelOk * 100 < Int.WithModel * 95) { Rep += TEXT("FAIL: interior: fewer than 95% of refs with a model resolve to a parsed model\n"); bPass = false; }
            }
        }
    }

    // water: how the cells carry it, and a few cells built with the highest water heights
    {
        TMap<int32, int32> Heights; TArray<TPair<float, int64>> Cand;
        for (const TPair<FIntPoint, int64>& C : X->Cells)
        {
            FNvRecord CR; FString Er; FCell Cl;
            if (!R.ReadRecord(C.Value, CR, Er) || !NvReadCell(R, CR, Cl, Er) || !Cl.WaterHeight) continue;
            Heights.FindOrAdd(int32(*Cl.WaterHeight))++;
            if ((Cl.Flags & 2) && X->Land.Contains(C.Value)) Cand.Add({*Cl.WaterHeight, C.Value});
        }
        Heights.ValueSort([](int32 A, int32 B) { return A > B; });
        Rep += FString::Printf(TEXT("\nwater: worldspace default height %.0f; XCLW heights by cell count:"), X->DefaultWaterHeight);
        int32 Shown = 0; for (const TPair<int32, int32>& H : Heights) { if (Shown++ >= 6) break; Rep += FString::Printf(TEXT(" %d x%d"), H.Key, H.Value); }
        Rep += TEXT("\n");
        int32 Wet = 0, Dry = 0; TArray<int64> WetCells;
        for (const TPair<float, int64>& C : Cand)
        {
            if (C.Key > 3.0e38f) continue;                                           // XCLW = +FLT_MAX: no height of its own (TESObjectCELL::GetWaterHeight 0x005471e0)
            FNvRecord LR; FString Er; FLand Ld; TArray<float> Hs;
            if (!R.ReadRecord(X->Land.FindRef(C.Value), LR, Er) || !NvReadLand(R, LR, Ld, Er) || Ld.Heights.Num() < 33 * 33) continue;
            LandHeightGrid(Ld, Hs); float Lo = FLT_MAX; for (const float H : Hs) Lo = FMath::Min(Lo, H);
            if (Lo < C.Key) { ++Wet; WetCells.Add(C.Value); } else ++Dry;
        }
        Rep += FString::Printf(TEXT("  cells with a real XCLW height and land: %d hold water (lowest ground under the water height), %d are dry (ground above it: no water, as the game)\n"), Wet, Dry);
        for (int32 I = 0; I < WetCells.Num() && I < 2; ++I)
        {
            FNvCellData D;
            if (!NvBuildCellData(R, WetCells[I], D)) continue;
            Rep += FString::Printf(TEXT("  water cell %08X grid %d,%d: land %.0f..%.0f, water %s at %.0f, shallow %d,%d,%d deep %d,%d,%d opacity %.2f\n"), uint32(WetCells[I]), D.Grid.X, D.Grid.Y, D.LandMin, D.LandMax, D.bWater ? TEXT("yes") : TEXT("NO"), D.WaterHeight, D.WaterShallow.R, D.WaterShallow.G, D.WaterShallow.B, D.WaterDeep.R, D.WaterDeep.G, D.WaterDeep.B, D.WaterOpacity);
            if (!D.bWater) { Rep += TEXT("FAIL: a cell that should hold water has none\n"); bPass = false; }
        }
    }

    // sky: climate, GMSTs, the game's weather roll, region weather, colours / fog / sun over a day
    {
        FNvSkyData S; FString E;
        if (!NvLoadSkyData(R, World, S, E)) { Rep += TEXT("\nsky: not loaded: ") + E + TEXT("\n"); bPass = false; }
        else
        {
            const FNvGmst G(R);
            FString GText; for (const TCHAR* N : {TEXT("fDaytimeColorExtension"), TEXT("fSunAlphaTransTime"), TEXT("fSunXExtreme"), TEXT("fSunYExtreme"), TEXT("fSunZExtreme"), TEXT("fWeatherTransMax"), TEXT("fWeatherTransMin")}) { double V = 0; bool bDef = false; const bool bOk = G.TryGet(N, V, &bDef); GText += FString::Printf(TEXT("%s=%s%s  "), N, bOk ? *FString::Printf(TEXT("%g"), V) : TEXT("missing (exe value used)"), bOk ? (bDef ? TEXT("(engine default)") : TEXT("(record)")) : TEXT("")); }
            Rep += FString::Printf(TEXT("\nsky: climate %08X %s, volatility %d; sunrise %.2f..%.2f h, sunset %.2f..%.2f h; colour span %.2f..%.2f h\n  GMSTs: %s\n  climate weathers: %s\n"), uint32(S.Climate), *S.ClimateEdid, S.Volatility, S.SunriseBegin, S.SunriseEnd, S.SunsetBegin, S.SunsetEnd, S.ColorBegin, S.ColorEnd, *GText, *S.Candidates);
            NvScr::FWorld Script; Script.Reader = &R;
            // roll distribution: 2000 re-rolls through the game's roll, against the list's chances
            TMap<FString, int32> Count; int32 NoWeather = 0;
            for (int32 I = 0; I < 2000; ++I)
            {
                FNvSkyData T = S; T.bReroll = true; T.Queued = 0; NvWeatherTick(R, Script, T, 8.0);
                if (T.bWeather) Count.FindOrAdd(T.WeatherEdid)++; else ++NoWeather;
            }
            Rep += TEXT("  roll distribution over 2000 first picks: "); for (const TPair<FString, int32>& C : Count) Rep += FString::Printf(TEXT("%s=%d "), *C.Key, C.Value); Rep += FString::Printf(TEXT("(no weather %d)\n"), NoWeather);
            if (NoWeather > 0 || Count.IsEmpty()) { Rep += TEXT("FAIL: the weather roll gave nothing\n"); bPass = false; }
            // region weather at Goodsprings
            FCell GCell; { FNvRecord CellRec; FString Er; if (R.ReadRecord(*GId, CellRec, Er)) NvReadCell(R, CellRec, GCell, Er); }
            FNvSkyData RS = S; NvUpdateRegion(R, RS, GCell.Regions, World, FVector(-18 * 4096.0 + 2048.0, 2048.0, 0), true);
            { FNvRecord Rr; FString Er; FString Ed; if (RS.Occupied && R.ReadRecord(RS.Occupied, Rr, Er)) Ed = Rr.EditorId; Rep += FString::Printf(TEXT("  Goodsprings cell lists %d regions; the player's region at its centre: %08X %s (weather data %s, override %d, priority %d)\n"), GCell.Regions.Num(), uint32(RS.Occupied), *Ed, RS.bOccHasWeather ? TEXT("yes") : TEXT("no"), RS.bOccOverride, RS.OccPriority); }
            NvWeatherTick(R, Script, RS, 8.0);
            Rep += FString::Printf(TEXT("  weather picked at 08:00 with region: %s (queued from the climate: %08X, region rolled %d)\n"), *RS.WeatherEdid, uint32(RS.Queued), RS.RegionRoll.Num());
            // a day of the picked weather, then a transition
            FNvSkyData Day = RS;
            for (const double H : {3.0, 5.6, 6.2, 7.0, 12.0, 17.5, 18.5, 19.5, 22.0})
            {
                FNvSkyNow N; NvSkyAt(Day, H, N);
                Rep += FString::Printf(TEXT("  %5.1fh sun pos %6.0f %5.0f %5.0f disc %.2f light dir %5.2f %5.2f %5.2f | fog %.0f..%.0f p %.2f | sunlight %.2f %.2f %.2f ambient %.2f %.2f %.2f fogcol %.2f %.2f %.2f\n"), H, N.SunPos.X, N.SunPos.Y, N.SunPos.Z, N.DiscAlpha, N.LightDir.X, N.LightDir.Y, N.LightDir.Z, N.FogNear, N.FogFar, N.FogPower,
                    N.Sunlight.R, N.Sunlight.G, N.Sunlight.B, N.Ambient.R, N.Ambient.G, N.Ambient.B, N.Fog.R, N.Fog.G, N.Fog.B);
            }
            FNvSkyData Fade = RS; Fade.Occupied = 0; Fade.bOccHasWeather = false; Fade.RegionRoll.Reset();
            int64 Other = 0; for (const FClimate::FWeatherEntry& En : S.Entries) if (En.Weather && En.Weather != Fade.Weather) { Other = En.Weather; break; }
            if (Other)
            {
                Fade.Queued = Other; Fade.bReroll = false; const double TStart = Fade.ChangedAt;
                NvWeatherTick(R, Script, Fade, TStart + 0.001);
                const float Len = Fade.W.TransDelta * (1.f / 255.f) * (Fade.TransMax - Fade.TransMin) + Fade.TransMin;
                Rep += FString::Printf(TEXT("  transition %s -> %s: TransDelta %d, takes %.3f game hours; blend at start %.3f"), *Fade.Prev.EditorId, *Fade.WeatherEdid, Fade.W.TransDelta, Len, Fade.Blend);
                const double T1 = Fade.ChangedAt;
                for (const float F : {0.5f, 1.01f}) { NvWeatherTick(R, Script, Fade, T1 + Len * F); Rep += FString::Printf(TEXT(", at %.0f%% %.3f (fading %s)"), F * 100.f, Fade.Blend, Fade.bPrev ? TEXT("yes") : TEXT("done")); }
                Rep += TEXT("\n");
                if (Fade.bPrev || Fade.Blend < 1.f) { Rep += TEXT("FAIL: the weather fade did not finish\n"); bPass = false; }
            }
        }
    }

    // LIGHT MATHS: the three worked numbers (game shader value vs what the derived UE factors predict; UE light colours are rounded to 8 bit sRGB like UE does)
    {
        Rep += TEXT("\n=== LIGHT MATHS (white albedo 1.0, N.L as stated; game = HDR shader value before the HDR image chain; UE = predicted display value) ===\n");
        FString Gt; { FNvSkyData Tmp; FString E0; if (NvLoadSkyData(R, World, Tmp, E0)) Gt = FString::Printf(TEXT("fWeatherFlashAmbient=%g fWeatherFlashDirectional=%g fWeatherFlashDuration=%g fWeatherTransAccel=%g (plugin record, else the exe default read from FalloutNV.exe)"), Tmp.FlashAmbient, Tmp.FlashDirectional, Tmp.FlashDuration, Tmp.TransAccel); }
        Rep += TEXT("  GMSTs: ") + Gt + TEXT("\n");
        auto Q = [](float V) { return FLinearColor(NvGameLinear(V, V, V).ToFColor(true)).R; };   // 8-bit sRGB rounding of a UE light colour of linear value v^2.2
        auto Disp = [](float Lin) { return FMath::Pow(FMath::Max(Lin, 0.f), 1.f / NvGameGamma); };
        auto Row = [&](const TCHAR* Name, const float Game[3], const float Ue[3]) { Rep += FString::Printf(TEXT("  %-62s game %.3f %.3f %.3f   UE %.3f %.3f %.3f   ratio %.3f %.3f %.3f\n"), Name, Game[0], Game[1], Game[2], Ue[0], Ue[1], Ue[2], Ue[0] / FMath::Max(Game[0], 1e-6f), Ue[1] / FMath::Max(Game[1], 1e-6f), Ue[2] / FMath::Max(Game[2], 1e-6f)); };
        // 1. noon sun of NVWastelandClear
        FWeather Clear; bool bClear = false;
        for (const int64 Id : R.ListRecords(TEXT("WTHR"))) { FNvRecord Wr; FString Er; FWeather W; if (R.ReadRecord(Id, Wr, Er) && Wr.EditorId.Equals(TEXT("NVWastelandClear"), ESearchCase::IgnoreCase) && NvReadWeather(R, Wr, W, Er)) { Clear = W; bClear = true; break; } }
        FNvSkyData Base; FString Es; if (bClear && NvLoadSkyData(R, World, Base, Es))
        {
            Base.W = Clear; Base.bWeather = true; Base.Blend = 1.f; Base.bPrev = false; FNvSkyNow N; NvSkyAt(Base, 12.0, N);
            const float Sun[3] = { N.SunlightGame.R, N.SunlightGame.G, N.SunlightGame.B }, Amb[3] = { N.AmbientGame.R, N.AmbientGame.G, N.AmbientGame.B };
            Rep += FString::Printf(TEXT("  NVWastelandClear at 12:00: sunlight %.3f %.3f %.3f, ambient %.3f %.3f %.3f (game colours, gamma space)\n"), Sun[0], Sun[1], Sun[2], Amb[0], Amb[1], Amb[2]);
            for (const float NdotL : {1.f, 0.5f})
            {
                float Gm[3], Lm[3], Ue[3];
                for (int32 C = 0; C < 3; ++C) { Gm[C] = FMath::Max(Amb[C] + NdotL * Sun[C], 0.f); Lm[C] = FMath::Clamp(FMath::Clamp(NdotL * Sun[C], 0.f, 1.f) + Amb[C], 0.f, 1.f); Ue[C] = Disp(Q(Sun[C]) * NdotL + Q(Amb[C])); }
                Row(*FString::Printf(TEXT("1. wall in the noon sun, N.L %.1f (HDR value)"), NdotL), Gm, Ue);
                Rep += FString::Printf(TEXT("       (LDR set clamps the game value to %.3f %.3f %.3f)\n"), Lm[0], Lm[1], Lm[2]);
            }
        }
        else Rep += TEXT("  1. NVWastelandClear not found\n");
        // 2. LIGH (255, 200, 150) radius 512, wall 200 units away facing it, no ambient
        {
            const float Cc[3] = { 1.f, 200.f / 255.f, 150.f / 255.f }; const float Att = 1.f - FMath::Square(200.f / 512.f);
            float Gm[3], Ue[3], Old[3];
            for (int32 C = 0; C < 3; ++C) { Gm[C] = Cc[C] * Att; Ue[C] = Disp(Q(Cc[C]) * FMath::Pow(Att, NvGameGamma)); Old[C] = Disp(Q(Cc[C]) * Att); }
            Row(TEXT("2. 200 units from a 512 radius light (255,200,150), N.L 1"), Gm, Ue);
            Rep += FString::Printf(TEXT("       (with the UE falloff exponent 1 it would show %.3f %.3f %.3f)\n"), Old[0], Old[1], Old[2]);
        }
        // 3. Doc Mitchell's house: ambient only
        {
            FCell Doc; bool bDoc = false; TArray<FString> Fake;   // Fake: the interiors that keep the sky (sky mode 2, ANvWorld::SkyMode)
            for (const int64 Id : R.ListRecords(TEXT("CELL")))
            {
                FNvRecord Cr; FString Er; FCell Cc;
                if (!R.ReadRecord(Id, Cr, Er) || Cr.WorldId || !NvReadCell(R, Cr, Cc, Er)) continue;   // a cell with a worldspace is outside
                if (Cc.IsInterior() && (Cc.Flags & 0x80)) Fake.Add(FString::Printf(TEXT("%08X %s '%s'"), uint32(Id), *Cr.EditorId, *Cr.Name));
                if (!bDoc && Cr.EditorId.Equals(TEXT("GSDocMitchellHouse"), ESearchCase::IgnoreCase)) { Doc = Cc; bDoc = true; }
            }
            Rep += FString::Printf(TEXT("  interiors with the fake-exterior flag (CELL DATA 0x80, sky mode 2): %d\n"), Fake.Num());
            for (const FString& F : Fake) Rep += TEXT("    ") + F + TEXT("\n");
            if (bDoc && Doc.Lighting)
            {
                const FColor A = Doc.Lighting->Ambient; const float Am[3] = { A.R / 255.f, A.G / 255.f, A.B / 255.f }; float Ue[3];
                for (int32 C = 0; C < 3; ++C) Ue[C] = Disp(Q(Am[C]));
                Row(*FString::Printf(TEXT("3. GSDocMitchellHouse ambient only (XCLL %d %d %d)"), A.R, A.G, A.B), Am, Ue);
            }
            else Rep += TEXT("  3. GSDocMitchellHouse (XCLL) not found\n");
        }
        Rep += TEXT("  exposure: AEM_Manual, bias log2(1/0.18) = 2.4739 -> scale 2^bias x 0.18 / 1 = 1.0; tone curve 0; output ^(1/2.2); sky light intensity 1 / 0.7754 = 1.2897; sun / light intensity PI\n");
    }

    // streaming and land numbers from the ini
    Rep += FString::Printf(TEXT("\nini (Fallout_default.ini): uGridsToLoad %g, fLandTextureTilingMult %g (UV step %g per vertex = %g repeats per cell), default ground %s + %s, light LOD start %g range %g\n"), NvIniFloat(R, TEXT("General"), TEXT("uGridsToLoad"), -1.f), NvIniFloat(R, TEXT("Landscape"), TEXT("fLandTextureTilingMult"), -1.f),
        NvIniFloat(R, TEXT("Landscape"), TEXT("fLandTextureTilingMult"), 2.f) / 4.f, NvIniFloat(R, TEXT("Landscape"), TEXT("fLandTextureTilingMult"), 2.f) / 4.f * 32.f, *NvDefaultGround(R), *NvDefaultGroundNormal(R), NvIniFloat(R, TEXT("Display"), TEXT("fLightLODDefaultStartFade"), -1.f), NvIniFloat(R, TEXT("Display"), TEXT("fLightLODRange"), -1.f));
    if (NvIniFloat(R, TEXT("General"), TEXT("uGridsToLoad"), -1.f) < 1.f) { Rep += TEXT("FAIL: uGridsToLoad not found in the ini\n"); bPass = false; }
    if (!NvTextureExists(R, NvDefaultGround(R))) { Rep += TEXT("FAIL: the default ground texture is not in the game's files\n"); bPass = false; }
    Rep += FString::Printf(TEXT("land layers: base + up to %d per quadrant (the game's tables); layers over that dropped in the 5x5: %d\n"), NvLandLayers, Ext.LandDropped);

    // SOURCES: every number this area uses
    Rep += TEXT("\n=== SOURCES (every number the world uses) ===\n");
    for (const TCHAR* Line : {
        TEXT(" 1 game unit = 1.42875 cm                       NvGame.h NvUnitCm (ImpactMixer_PlayCollisionSound 0x00837550)\n"),
        TEXT(" cell = 4096 units, grid cell of a position      tes.cpp 0x004572e0\n"),
        TEXT(" loaded square = centre +- (uGridsToLoad >> 1)   tes.cpp 0x00451020; uGridsToLoad ini [General] (5)\n"),
        TEXT(" Havok scale 6.9991255                           FNif::HavokScaleFo (blk_00ca0000 DAT_011b1864)\n"),
        TEXT(" land: 17x17 per quadrant, 128 units, 6 alpha layers + base per quadrant   tesland_od_variant.cpp InitLandscape 0x00539960, AdjustTextureArrays 0x0053a940, TESObjectLAND_GetVertexLocation 0x0053b450\n"),
        TEXT(" land texture UV = vertex step / (4 / fLandTextureTilingMult)   TESObjectLAND_InitializeStatics 0x00533420; ini [Landscape] fLandTextureTilingMult (2.0)\n"),
        TEXT(" default land texture                            ini [Landscape] SDefaultLandDiffuseTexture / SDefaultLandNormalTexture, \"Landscape\\%s\" (0x00533420)\n"),
        TEXT(" land vertex colours white unless the land has them   InitLandscape 0x00539960 (flag 2)\n"),
        TEXT(" water: XCLW else worldspace default; exterior keeps it only if min land < height   TESObjectCELL::GetWaterHeight 0x005471e0, ExteriorCellLoader 0x00528620\n"),
        TEXT(" light: radius, colour / 255, negative flag, fade (FNAM, default 1), FOV default 90   TESObjectLIGH::CreateLight 0x0050d810, ResetFormData 0x0050c990\n"),
        TEXT(" light falloff (1 - (d/R)^2)                     ShadowSceneLight::ComputeLightAttenuation 0x00b9bc50\n"),
        TEXT(" light distance fade Start .. Start + fLightLODRange   renderer.cpp 2056, ShadowSceneLight 0x00b9e970; ini [Display] (1000 / 500)\n"),
        TEXT(" off-by-default light only when the ref is persistent   CreateLight 0x0050d810\n"),
        TEXT(" sun / colour / fog hours: climate TNAM / 6, colour span +- fDaytimeColorExtension (0.5)   Sky_GetSunriseBegin 0x00595ea0 .. 0x00596030, GetBeginSunriseColors 0x0063b9b0, GetEndSunsetColors 0x0063ba30\n"),
        TEXT(" colour blend, noon = 12                         Sky::FillColorBlend 0x0063b630, SetColor 0x0063c690\n"),
        TEXT(" fog day / night blend, near / far / power       Sky::UpdateFog 0x0063bce0\n"),
        TEXT(" interior fog far 163840, near far * 0.17        Sky::UpdateFog 0x0063bce0 (DAT_010317c4, DAT_0104ee90)\n"),
        TEXT(" sun path fSunXExtreme / YExtreme / ZExtreme (the plugin's GMST records: 800 / -100 / -100; exe defaults -400 / 25 / -100), disc fade fSunAlphaTransTime 2 x 0.5   SunUpdate::UpdateSun 0x00641830\n"),
        TEXT(" interior light direction (cosXY cosZ, -sinXY cosZ, sinZ), degrees   SunUpdate::UpdateSun 0x00641830 (MakeZRotation 0x004a0c90 x MakeYRotation)\n"),
        TEXT(" interior template inheritance bits 1 2 4 8 0x10 0x20 0x40 0x80 0x100   TESObjectCELL accessors 0x00544890 .. 0x00544bd0\n"),
        TEXT(" weather roll: chance or the gating global's value, DialogueRandom % total   TESWeatherList::GetRandomWeather 0x005827d0\n"),
        TEXT(" weather re-roll after 1 + (255 - volatility) * 22 / 255 hours   Sky::UpdateWeather 0x0063d1d0\n"),
        TEXT(" weather fade hours = TransDelta/255 * (fWeatherTransMax - fWeatherTransMin) + Min (0.25, 0.01)   TESWeather::GetWeatherData 0x004ed230, Sky::UpdateWeather\n"),
        TEXT(" default weather form 0x15e                      Sky::UpdateWeather 0x0063d1d0\n"),
        TEXT(" region test: even-odd polygon; replace rule by override and priority   TESRegionPointList::IsInsideRegion 0x004f8360, PlayerCharacter::SetParentCell 0x0094cae0\n"),
        TEXT(" editor marker parts removed (BSXFlags 0x20 + \"EditorMarker\")   RemoveInvalidChildNodes 0x004b5d10, BSXFlags_IsEditorMarker 0x004b5fa0 (done in NifFile)\n"),
        TEXT(" light maths: colour^2.2 and intensity PI (sun, lights) / 1/0.7754 (sky light), manual exposure bias log2(1/0.18), tone curve off, gamma 2.2   NvWorldSky.cpp LIGHT MATHS block (shader disassembly + UE source lines)\n"),
        TEXT(" light flicker / pulse                           TESObjectLIGH::Update 0x0050de60 (constants from FalloutNV.exe .rdata), ini [LightAttenuation] fFlickerMovement\n"),
        TEXT(" lightning flash, weather list order, override, acceleration   Sky::UpdateColors 0x0063b120, SetColor 0x0063c690, sky.cpp 0x0063d5e0 / 0x0063e290, LoadWeatherEntries 0x00582940, UpdateFields 0x0063d0e0, SetAcceleration 0x0063e860\n"),
        TEXT(" UE side, not game values: 6 ms build slice, fog least-squares k 1.63, light cone clamp 1..80 degrees, interior far plane as per-model draw distance\n"),
    }) Rep += Line;

    // the no-guessing list for this area
    {
        TArray<FNvUnproven::FRow> Rows = FNvUnproven::All(); int32 N = 0; FString List;
        for (const FNvUnproven::FRow& Rw : Rows) if (Rw.Area == TEXT("World")) { ++N; List += FString::Printf(TEXT("  [World] %s\n      %s\n"), *Rw.What, *Rw.Searched); }
        Rep += FString::Printf(TEXT("\n=== UNPROVEN rows of this area: %d ===\n%s"), N, *List);
    }

    // UE objects headless: a few UStaticMesh builds
    if (MeshTest > 0)
    {
        const double TM = FPlatformTime::Seconds(); int32 Built = 0, Tried = 0, Sections = 0;
        for (const TPair<FString, TSharedPtr<FNvModel>>& M : Ext.Models)
        {
            if (Tried >= MeshTest) break;
            if (!M.Value->bOk || !M.Value->Draw) continue;
            ++Tried;
            UStaticMesh* SM = NewObject<UStaticMesh>(GetTransientPackage(), NAME_None, RF_Transient);
            for (int32 i = 0; i < M.Value->Sections.Num(); ++i) { const FName N(*FString::Printf(TEXT("S%d"), i)); SM->GetStaticMaterials().Add(FStaticMaterial(nullptr, N, N)); }
            UStaticMesh::FBuildMeshDescriptionsParams P; P.bFastBuild = true; P.bBuildSimpleCollision = false; P.bMarkPackageDirty = false;
            TArray<const FMeshDescription*> Descs; Descs.Add(M.Value->Draw.Get());
            if (SM->BuildFromMeshDescriptions(Descs, P)) { ++Built; Sections += SM->GetStaticMaterials().Num(); }
        }
        Rep += FString::Printf(TEXT("\nUStaticMesh headless (-nullrhi): built %d of %d tried (%d sections) in %.2fs\n"), Built, Tried, Sections, FPlatformTime::Seconds() - TM);
        if (Built != Tried) { Rep += TEXT("FAIL: a UStaticMesh did not build headless\n"); bPass = false; }
    }
    Rep += FString::Printf(TEXT("\nNEW VEGAS CHECK World %s (%.1fs total)\n"), bPass ? TEXT("PASS") : TEXT("FAIL"), FPlatformTime::Seconds() - T0);
    return bPass;
}
}
static FNvCheck GWorldCheck(TEXT("World"), &RunWorldCheck);
