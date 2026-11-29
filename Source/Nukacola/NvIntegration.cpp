// Opt-in real-world UI integration checks. No quests/stages/control flags are forced.
#include "NvWorld.h"
#include "NvPlayer.h"
#include "NvIntro.h"
#include "Containers/Ticker.h"
#include "Engine/World.h"
#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "MeshDescription.h"
#include "StaticMeshAttributes.h"
#include "UObject/UObjectIterator.h"
#include "Materials/MaterialInterface.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/Parse.h"
#include "UnrealClient.h"

namespace NvPip { bool Open(UNvGame& G, int32 Tab); bool SetTab(UNvGame& G, int32 Tab); bool Close(UNvGame& G); }   // NvPipBoy.cpp

namespace
{
struct FIntegrationPart : FNvWorldPart
{
    TWeakObjectPtr<ANvWorld> WorldActor;
    FTSTicker::FDelegateHandle Handle;
    FString Report, ShotDirectory, PendingShot, OriginalName;
    int32 Step = 0, OriginalControls = 0, OriginalMenu = 0, OriginalQueue = 0;
    bool bOk = true, bOriginalPaused = false;
    FRotator OriginalViewRotation = FRotator::ZeroRotator;
    TArray<TWeakObjectPtr<UStaticMeshComponent>> HideCandidates;
    TWeakObjectPtr<UStaticMeshComponent> HiddenComponent;
    int32 HideIndex = 0;
    double Started = 0, Due = 0;
    bool ProbeOnly=false,ProbeDone=false; float ProbeTime=0;
    virtual void Begin(ANvWorld& W) override
    {
        ProbeOnly=FParse::Param(FCommandLine::Get(),TEXT("NvRenderProbe"));
        if(ProbeOnly) { WorldActor=&W; return; }
        if (!FParse::Param(FCommandLine::Get(), TEXT("NvIntegrationTest"))) return;
        WorldActor = &W;
        Started = FPlatformTime::Seconds();
        ShotDirectory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("NvIntegration-") + FDateTime::UtcNow().ToString(TEXT("%Y%m%d-%H%M%S")));
        IFileManager::Get().MakeDirectory(*ShotDirectory, true);
        Report = TEXT("Opt-in runtime integration: actual pawn/controller/Slate viewport, synthetic menu request only; no quest stages forced.\n");
        UE_LOG(LogTemp, Display, TEXT("NV_INTEGRATION BEGIN"));
        Handle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateRaw(this, &FIntegrationPart::TickCore), 0.1f);
    }
    void Check(bool bPass, const TCHAR* Name)
    {
        bOk &= bPass;
        const FString Line = FString::Printf(TEXT("%s %s\n"), bPass ? TEXT("PASS") : TEXT("FAIL"), Name);
        Report += Line;
        UE_LOG(LogTemp, Display, TEXT("NV_INTEGRATION %s"), *Line.TrimEnd());
    }
    void CameraDiagnostic(ANvWorld& W, ANvPlayer& P, APlayerController& PC, UNvGame& G)
    {
        auto Note = [this](const FString& S) { Report += S + TEXT("\n"); UE_LOG(LogTemp, Display, TEXT("NV_INTEGRATION CAMERA %s"), *S); };
        FVector View; FRotator Rotation; PC.GetPlayerViewPoint(View, Rotation);
        const UCapsuleComponent* Capsule = P.GetCapsuleComponent();
        const FVector Feet = Capsule->GetComponentLocation() - FVector(0, 0, Capsule->GetScaledCapsuleHalfHeight());
        Note(FString::Printf(TEXT("view=%s rotation=%s eye=%s eyeLocal=%s pawn=%s capsule=%s halfHeight=%.3f radius=%.3f feet=%s gamePos=%s gamePosUE=%s feetMinusGameUE=%s gameRotRadians=%s held=%d thirdPerson=%d"),
            *View.ToString(), *Rotation.ToString(), *P.Eye->GetComponentLocation().ToString(), *P.Eye->GetRelativeLocation().ToString(),
            *P.GetActorLocation().ToString(), *Capsule->GetComponentLocation().ToString(), Capsule->GetScaledCapsuleHalfHeight(), Capsule->GetScaledCapsuleRadius(),
            *Feet.ToString(), *G.Player().Pos.ToString(), *NvPosToUE(G.Player().Pos).ToString(), *(Feet - NvPosToUE(G.Player().Pos)).ToString(),
            *G.Player().Rot.ToString(), P.bHeld, P.bThirdPerson));
        const FVector Directions[] = { Rotation.Vector(), FVector::ForwardVector, -FVector::ForwardVector, FVector::RightVector, -FVector::RightVector, FVector::UpVector, -FVector::UpVector };
        const TCHAR* Names[] = { TEXT("viewForward"), TEXT("world+X"), TEXT("world-X"), TEXT("world+Y"), TEXT("world-Y"), TEXT("world+Z"), TEXT("world-Z") };
        FCollisionQueryParams Query(SCENE_QUERY_STAT(NvIntegrationCamera), true, &P);
        Query.bReturnFaceIndex = true; Query.bFindInitialOverlaps = true;
        for (int32 D = 0; D < UE_ARRAY_COUNT(Directions); ++D)
        {
            FHitResult Hit;
            const bool bHit = P.GetWorld()->LineTraceSingleByChannel(Hit, View, View + Directions[D] * 10000.f, ECC_Visibility, Query); // UE diagnostic probe length in cm, not a game rule
            UPrimitiveComponent* C = Hit.GetComponent();
            int32 Section = INDEX_NONE;
            UMaterialInterface* M = C ? C->GetMaterialFromCollisionFaceIndex(Hit.FaceIndex, Section) : nullptr;
            const int64 Ref = bHit ? W.RefFromHit(Hit) : 0;
            FString Model;
            if (const FNvCellData* Cell = W.CellData(G.PlayerCell)) for (const FNvPlaced& Placed : Cell->Placed) if (Placed.Ref == Ref) { Model = Placed.Model; break; }
            Note(FString::Printf(TEXT("trace=%s hit=%d distanceCm=%.3f startPenetrating=%d penetrationCm=%.3f impact=%s normal=%s actor=%s component=%s face=%d section=%d material=%s mesh=%s ref=%08llX model=%s boundsOrigin=%s boundsExtent=%s"),
                Names[D], bHit, Hit.Distance, Hit.bStartPenetrating, Hit.PenetrationDepth, *Hit.ImpactPoint.ToString(), *Hit.ImpactNormal.ToString(),
                *GetPathNameSafe(Hit.GetActor()), *GetPathNameSafe(C), Hit.FaceIndex, Section, *GetPathNameSafe(M), *GetPathNameSafe(Cast<UStaticMeshComponent>(C) ? Cast<UStaticMeshComponent>(C)->GetStaticMesh() : nullptr), uint64(Ref), *Model,
                C ? *C->Bounds.Origin.ToString() : TEXT("none"), C ? *C->Bounds.BoxExtent.ToString() : TEXT("none")));
        }
        Note(TEXT("These are visibility-channel collision probes; they do not establish what an uncollidable rendered surface contains."));
    }
    void RenderDiagnostic(ANvWorld& W, ANvPlayer& P, APlayerController& PC, UNvGame& G)
    {
#if WITH_EDITOR
        struct FRayHit
        {
            FVector Start, End, Point, Normal; float X = 0, Y = 0; double Distance = DBL_MAX;
            TWeakObjectPtr<UStaticMeshComponent> Component; int32 Instance = INDEX_NONE, Triangle = INDEX_NONE, Slot = INDEX_NONE;
        };
        auto Note = [this](const FString& S) { Report += S + TEXT("\n"); UE_LOG(LogTemp, Display, TEXT("NV_INTEGRATION RENDER %s"), *S); };
        TArray<FRayHit> Rays; int32 Width = 0, Height = 0; PC.GetViewportSize(Width, Height);
        for (float Y : {0.1f, 0.5f, 0.9f}) for (float X : {0.1f, 0.5f, 0.9f})
        {
            FRayHit R; R.X = X; R.Y = Y; FVector Dir;
            if (PC.DeprojectScreenPositionToWorld(X * Width, Y * Height, R.Start, Dir)) { R.End = R.Start + Dir * 10000.f; Rays.Add(R); }
        }
        int32 Considered = 0, MissingDescription = 0;
        for (TObjectIterator<UStaticMeshComponent> It; It; ++It)
        {
            UStaticMeshComponent* C = *It;
            if (C->GetWorld() != P.GetWorld() || !C->IsRegistered() || !C->IsVisible() || C->bHiddenInGame || (C->GetOwner() && C->GetOwner()->IsHidden())) continue;
            UStaticMesh* Mesh = C->GetStaticMesh(); if (!Mesh) continue;
            const FMeshDescription* MD = Mesh->GetMeshDescription(0);
            if (!MD) { ++MissingDescription; continue; }
            ++Considered;
            const FStaticMeshConstAttributes Attr(*MD); const auto Positions = Attr.GetVertexPositions(); const auto SlotNames = Attr.GetPolygonGroupMaterialSlotNames();
            const UInstancedStaticMeshComponent* ISM = Cast<UInstancedStaticMeshComponent>(C);
            const int32 Count = ISM ? ISM->GetInstanceCount() : 1;
            for (int32 Instance = 0; Instance < Count; ++Instance)
            {
                FTransform Transform = C->GetComponentTransform();
                if (ISM && !ISM->GetInstanceTransform(Instance, Transform, true)) continue;
                for (FRayHit& R : Rays)
                {
                    const FVector Start = Transform.InverseTransformPosition(R.Start), End = Transform.InverseTransformPosition(R.End);
                    if (!FMath::LineBoxIntersection(Mesh->GetBoundingBox(), Start, End, End - Start)) continue;
                    for (const FTriangleID Triangle : MD->Triangles().GetElementIDs())
                    {
                        if(ProbeOnly) { auto* Mat=C->GetMaterial(Mesh->GetMaterialIndex(SlotNames[MD->GetTrianglePolygonGroup(Triangle)])); if(!Mat || Mat->GetBlendMode()!=BLEND_Translucent) continue; }
                        const auto Vertices = MD->GetTriangleVertices(Triangle); FVector Point, Normal;
                        if (!FMath::SegmentTriangleIntersection(Start, End, FVector(Positions[Vertices[0]]), FVector(Positions[Vertices[1]]), FVector(Positions[Vertices[2]]), Point, Normal)) continue;
                        const FVector WorldPoint = Transform.TransformPosition(Point); const double Distance = FVector::Distance(R.Start, WorldPoint);
                        if (Distance >= R.Distance) continue;
                        R.Component = C; R.Instance = ISM ? Instance : INDEX_NONE; R.Triangle = Triangle.GetValue(); R.Slot = Mesh->GetMaterialIndex(SlotNames[MD->GetTrianglePolygonGroup(Triangle)]);
                        R.Point = WorldPoint; R.Normal = Transform.TransformVectorNoScale(Normal).GetSafeNormal(); R.Distance = Distance;
                    }
                }
            }
        }
        Note(FString::Printf(TEXT("committed LOD0 descriptions tested=%d unavailable=%d; exact geometric intersections of visible components; alpha masks/translucency/backface rasterization are NOT resolved"), Considered, MissingDescription));
        for (const FRayHit& R : Rays)
        {
            UStaticMeshComponent* C = R.Component.Get();
            if (!C) { Note(FString::Printf(TEXT("pixel=%.1f,%.1f no geometric hit in available descriptions"), R.X, R.Y)); continue; }
            FHitResult Identity; Identity.Component = C; Identity.Item = R.Instance; const int64 Ref = W.RefFromHit(Identity);
            UMaterialInterface* Material = C->GetMaterial(R.Slot); FString Model, Diffuse, Normal, Glow; bool bBlend = false, bMasked = false, bTwoSided = false;
            if (const FNvCellData* Cell = W.CellData(G.PlayerCell)) for (const FNvPlaced& Placed : Cell->Placed) if (Placed.Ref == Ref)
            {
                Model = Placed.Model;
                if (Placed.Mesh && Placed.Mesh->Sections.IsValidIndex(R.Slot))
                {
                    const FNvSection& Section = Placed.Mesh->Sections[R.Slot]; Diffuse = Section.Diffuse; Normal = Section.Normal; Glow = Section.Glow;
                    bBlend = Section.bBlend; bMasked = Section.bMasked; bTwoSided = Section.bTwoSided;
                }
                break;
            }
            Note(FString::Printf(TEXT("pixel=%.1f,%.1f distanceFromDeprojectStartCm=%.3f component=%s instance=%d mesh=%s triangle=%d slot=%d material=%s actualBlend=%d actualTwoSided=%d ref=%08llX model=%s diffuse=%s normal=%s glow=%s sourceBlend=%d sourceMasked=%d sourceTwoSided=%d visible=%d hiddenInGame=%d collision=%d normalDotRay=%.3f hit=%s bounds=%s/%s"),
                R.X, R.Y, R.Distance, *C->GetPathName(), R.Instance, *GetPathNameSafe(C->GetStaticMesh()), R.Triangle, R.Slot, *GetPathNameSafe(Material), Material ? int32(Material->GetBlendMode()) : -1,
                Material && Material->IsTwoSided(), uint64(Ref), *Model, *Diffuse, *Normal, *Glow, bBlend, bMasked, bTwoSided, C->IsVisible(), C->bHiddenInGame, int32(C->GetCollisionEnabled()),
                FVector::DotProduct(R.Normal, (R.End - R.Start).GetSafeNormal()), *R.Point.ToString(), *C->Bounds.Origin.ToString(), *C->Bounds.BoxExtent.ToString()));
        }
        Rays.Sort([](const FRayHit& A, const FRayHit& B) { return A.Distance < B.Distance; });
        for (const FRayHit& R : Rays)
        {
            if (!R.Component.IsValid() || HideCandidates.Contains(R.Component)) continue;
            HideCandidates.Add(R.Component); if (HideCandidates.Num() == 4) break;
        }
        Note(TEXT("Isolated-hide screenshots suppress one entire draw component at a time; an ISM component can represent multiple NV references. Every component is restored before the next test. No gameplay enable/collision state is changed."));
#else
        Report += TEXT("Render triangle diagnostics unavailable outside editor build.\n");
#endif
    }
    void Tick(ANvWorld& W,float Dt) override
    {
        if(!ProbeOnly || ProbeDone || !W.IsAreaReady()) return;
        ProbeTime+=Dt; if(ProbeTime<10.f) return;
        auto* PC=W.GetWorld()->GetFirstPlayerController(); auto* P=PC?Cast<ANvPlayer>(PC->GetPawn()):nullptr; auto* G=W.GetGame();
        if(!PC || !P || !G) return;
        RenderDiagnostic(W,*P,*PC,*G); ProbeDone=true;
        FFileHelper::SaveStringToFile(Report,*(FPaths::ProjectSavedDir()/TEXT("nv-render-probe.txt")));
        FScreenshotRequest::RequestScreenshot(FPaths::ProjectSavedDir()/TEXT("Screenshots/render-probe.png"),true,false);
    }
    void Shot(const TCHAR* Name)
    {
        PendingShot = FPaths::Combine(ShotDirectory, FString(Name) + TEXT(".png"));
        FScreenshotRequest::RequestScreenshot(PendingShot, true, false);
        Due = FPlatformTime::Seconds() + 1.5;
    }
    bool Finish()
    {
        Report += bOk ? TEXT("NV_INTEGRATION PASS\n") : TEXT("NV_INTEGRATION FAIL\n");
        FFileHelper::SaveStringToFile(Report, *FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("nv-integration.txt")));
        UE_LOG(LogTemp, Display, TEXT("NV_INTEGRATION %s report=Saved/nv-integration.txt"), bOk ? TEXT("PASS") : TEXT("FAIL"));
        return false;
    }
    bool TickCore(float)
    {
        ANvWorld* W = WorldActor.Get();
        UWorld* World = W ? W->GetWorld() : nullptr;
        APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
        ANvPlayer* P = PC ? Cast<ANvPlayer>(PC->GetPawn()) : nullptr;
        UNvGame* G = W ? W->GetGame() : nullptr;
        const double Now = FPlatformTime::Seconds();
        if (!W || !World || !G) { Check(false, TEXT("world/game survived test")); return Finish(); }
        if (Step == 0)
        {
            if (!PC || !P || P->bHeld || !W->IsAreaReady() || G->bUiBlocking || G->MenuModeCode != 0 || PC->IsPaused() || G->PendingMenuRequest != 0)
            {
                if (Now - Started > 120) { Check(false, TEXT("ready unpaused gameplay viewport within 120s")); return Finish(); }
                return true;
            }
            OriginalControls = G->DisabledControls; OriginalMenu = G->MenuModeCode; OriginalQueue = G->PendingMenuRequest;
            OriginalName = G->PlayerName; bOriginalPaused = PC->IsPaused(); OriginalViewRotation = PC->GetControlRotation();
            Check(true, TEXT("streamed player area ready"));
            CameraDiagnostic(*W, *P, *PC, *G);
            RenderDiagnostic(*W, *P, *PC, *G);
            Shot(TEXT("baseline")); Step = FParse::Param(FCommandLine::Get(), TEXT("NvPipBoyShots")) ? 20 : 1; return true;
        }
        if (!PC || !P) { Check(false, TEXT("controller/pawn survived test")); return Finish(); }
        if (Now < Due) return true;
        if (!PendingShot.IsEmpty())
        {
            const bool bScreenshot = IFileManager::Get().FileSize(*PendingShot) > 0;
            if (!bScreenshot && Now < Due + 10.0) return true;
            Check(bScreenshot, TEXT("requested screenshot written")); Report += PendingShot + TEXT("\n");
            PendingShot.Reset();
        }
        if (Step >= 20)
        {   // -NvPipBoyShots: the Pip-Boy open on each tab (integration stimulus: opened directly, the intro's control flag is not changed)
            static const int32 Tabs[3] = { 1003, 1002, 1023 };   // NvPip::Stats, Items, Data
            static const TCHAR* const Names[3] = { TEXT("pip-stats"), TEXT("pip-items"), TEXT("pip-data") };
            if (Step == 20 && (!P->ControlAllowed(1) || P->bHeld || G->bUiBlocking || G->MenuModeCode != 0 || PC->IsPaused())) return true;   // wait (no time limit) until the intro is played and Doc's hand-over turns the Pip-Boy key on
            const int32 I = (Step - 20) / 2;
            if (I > 2) { NvPip::Close(*G); return Finish(); }
            if ((Step - 20) % 2 == 0) { Check(I == 0 ? NvPip::Open(*G, Tabs[0]) : NvPip::SetTab(*G, Tabs[I]), Names[I]); Due = Now + 3.0; }
            else Shot(Names[I]);
            ++Step; return true;
        }
        if (Step == 8)
        {
            if (UStaticMeshComponent* C = HiddenComponent.Get()) C->SetVisibility(true, false);
            HiddenComponent.Reset(); ++HideIndex; Step = 1; Due = Now + 0.1; return true;
        }
        if (Step == 1)
        {
            if (HideIndex < HideCandidates.Num())
            {
                UStaticMeshComponent* C = HideCandidates[HideIndex].Get();
                if (C && C->IsVisible())
                {
                    HiddenComponent = C; C->SetVisibility(false, false);
                    const FString Identity = FString::Printf(TEXT("isolated hide index=%d component=%s mesh=%s\n"), HideIndex, *C->GetPathName(), *GetPathNameSafe(C->GetStaticMesh()));
                    Report += Identity; UE_LOG(LogTemp, Display, TEXT("NV_INTEGRATION RENDER %s"), *Identity.TrimEnd());
                    Shot(*FString::Printf(TEXT("hide-candidate-%d"), HideIndex)); Step = 8; return true;
                }
                ++HideIndex; return true;
            }
            FRotator Reverse = OriginalViewRotation; Reverse.Yaw += 180.f;
            PC->SetControlRotation(Reverse); Due = Now + 0.5; Step = 2;
        }
        else if (Step == 2)
        {
            Report += TEXT("REVERSE CAMERA (diagnostic-only yaw +180, pawn not moved)\n");
            CameraDiagnostic(*W, *P, *PC, *G);
            Shot(TEXT("reverse-camera")); Step = 3;
        }
        else if (Step == 3)
        {
            PC->SetControlRotation(OriginalViewRotation); Due = Now + 0.5; Step = 4;
        }
        else if (Step == 4)
        {
            P->OnPausePressed();
            Check(PC->IsPaused() && G->MenuModeCode == 1013 && G->DisabledControls == OriginalControls, TEXT("Escape handler pauses and preserves script controls"));
            bool bInputsBlocked = true; for (int32 Arg = 0; Arg < 7; ++Arg) bInputsBlocked &= !P->ControlAllowed(Arg);
            Check(bInputsBlocked && PC->bShowMouseCursor, TEXT("paused controls blocked and cursor shown"));
            Shot(TEXT("paused")); Step = 5;
        }
        else if (Step == 5)
        {
            Check(P->ShowPauseSettings(), TEXT("same Settings transition opens settings panel"));
            Shot(TEXT("settings")); Step = 6;
        }
        else if (Step == 6)
        {
            P->OnPausePressed();
            Check(PC->IsPaused() == bOriginalPaused && G->MenuModeCode == OriginalMenu && G->DisabledControls == OriginalControls, TEXT("resume restores pause/menu/control state"));
            OriginalQueue = G->PendingMenuRequest; OriginalName = G->PlayerName;
            G->PendingMenuRequest = 9; // integration stimulus: original queued name UI type, not quest progression
            NvTickIntro(*P);
            Check(G->bUiBlocking && G->PendingMenuRequest == 0 && PC->bShowMouseCursor && G->DisabledControls == OriginalControls, TEXT("name request consumed only after opening modal UI"));
            Check(!P->ControlAllowed(0) && !P->ControlAllowed(4), TEXT("name entry blocks movement and mouse look"));
            Shot(TEXT("name-entry")); Step = 7;
        }
        else
        {
            NvFinishPlayerName(*G, TEXT("NV integration test"));
            Check(G->PlayerName == TEXT("NV integration test"), TEXT("name completion stores submitted value"));
            NvCloseIntro(*P);
            G->PlayerName = OriginalName; G->PendingMenuRequest = OriginalQueue;
            Check(!G->bUiBlocking && G->MenuModeCode == OriginalMenu && G->DisabledControls == OriginalControls && PC->IsPaused() == bOriginalPaused,
                TEXT("name close restores gameplay input and preserves control flags"));
            return Finish();
        }
        return true;
    }
    virtual void End(ANvWorld&) override { if (UStaticMeshComponent* C = HiddenComponent.Get()) C->SetVisibility(true, false); FTSTicker::GetCoreTicker().RemoveTicker(Handle); }
};
static FNvWorldPartReg GIntegrationReg([]() -> TUniquePtr<FNvWorldPart> { return MakeUnique<FIntegrationPart>(); });
}
