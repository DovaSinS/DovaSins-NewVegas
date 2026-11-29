// NvPlayer.cpp: ANvPlayer, the first-person New Vegas player.
// Numbers (speeds, jump, fall damage, size, FOV, pick length, mouse speed, camera) come from NvPlayerNumbers (NvHud.cpp), which reads the GMST
// records, Fallout.ini and the decompile's formulas; every number there carries a "src:" comment. Anything with no source is registered as
// FNvUnproven (Check-Reader.ps1 -Check Unproven) and left off.
// Keys are raw (the project has no input assets): WASD, mouse, Space, Ctrl (sneak toggle), Shift (walk/run), E, Tab, R, left mouse, Esc, V.
#include "NvPlayer.h"
#include "NvPackages.h"
#include "Misc/ScopeExit.h"
#include "NvRules.h"
#include "NvIntro.h"
#include "NvDialogue.h"   // NvActiveConversation: no walking or looking while talking
#include "NvWorld.h"      // ANvWorld::IsAreaReady
#include "NvActors.h"     // the player's third-person body (Show1stPerson)
#include "EngineUtils.h"
#include "Components/PoseableMeshComponent.h"
#include "NvForms.h"
#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/InputComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

ANvPlayer::ANvPlayer()
{
    PrimaryActorTick.bCanEverTick = true;
    GetCapsuleComponent()->InitCapsuleSize(32.f, 90.f);                  // UE side placeholder until the game's numbers are read in BeginPlay
    bUseControllerRotationYaw = true;
    Eye = CreateDefaultSubobject<UCameraComponent>(TEXT("Eye"));
    Eye->SetupAttachment(GetCapsuleComponent());
    Eye->bUsePawnControlRotation = true;
    GetCharacterMovement()->NavAgentProps.bCanCrouch = false;
}

UNvGame* ANvPlayer::Game() const { return GetGameInstance() ? GetGameInstance()->GetSubsystem<UNvGame>() : nullptr; }

void ANvPlayer::BeginPlay()
{
    Super::BeginPlay();
    UNvGameReader* Reader = GetGameInstance() ? GetGameInstance()->GetSubsystem<UNvGameReader>() : nullptr;
    if (!Reader) return;
    FString Err;
    if (Reader->DataRoot.IsEmpty()) Reader->OpenConfiguredGame(Err);
    FNvRules Rules(*Reader);
    Numbers = NvPlayerNumbers(*Reader, Rules);
    bNumbersLoaded = Numbers.WalkUnits > 0 && Numbers.StandHeightUnits > 0;
    bAlwaysRun = Numbers.bAlwaysRun;
    if (bNumbersLoaded)
    {
        GetCapsuleComponent()->SetCapsuleSize(float(Numbers.RadiusCm), float(Numbers.HalfHeightCm));
        PlaceEye();
        Eye->SetFieldOfView(float(Numbers.FovDegrees));
        UCharacterMovementComponent* M = GetCharacterMovement();
        M->JumpZVelocity = float(Numbers.JumpSpeedCm);
        M->MaxWalkSpeed = float(Numbers.RunCm);
        M->MaxWalkSpeedCrouched = float(Numbers.SneakCm);
        PickLengthCm = Numbers.PickLengthUnits * NvUnitCm;
    }
    // Frame rate, as the game does: vsync from iPresentInterval (1 = on), frame clamp from iFPSClamp when 0 < value < 200
    // (src: renderer.cpp NiXAdapaterDesc_GetDeviceCaps, main.cpp:7676).
    if (IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(TEXT("r.VSync"))) V->Set(Numbers.PresentInterval != 0 ? 1 : 0, ECVF_SetByGameSetting);
    if (GEngine && Numbers.FpsClamp > 0 && Numbers.FpsClamp < 200) GEngine->SetMaxFPS(float(Numbers.FpsClamp));
    if (UNvGame* G = Game())
    {
        LastCell = G->PlayerCell; LastWorld = G->PlayerWorld;
        Hold();                                                          // nothing is built under the player yet
        SyncFromGame();                                                  // start where the game says the player is
    }
    // The HUD (only for a window that exists: not in a headless run)
    // No game running yet (launch): the main menu first, as the game opens StartMenu at start (InitStartMenu 0x007cb7d0); New / Continue / Load start it and open the level again.
    if (GetWorld() && GetWorld()->GetGameViewport() && IsPlayerControlled() && Game() && !Game()->bStarted && NvStartsAtMainMenu()) { SetPauseMenu(true); return; }
    if (GetWorld() && GetWorld()->GetGameViewport() && IsPlayerControlled())
    {
        FVector2D VS(1280, 720); GetWorld()->GetGameViewport()->GetViewportSize(VS);
        HudPtr = MakeUnique<FNvHud>();
        if (HudPtr->Load(*Reader, float(VS.X), float(VS.Y), Err)) { HudPtr->BindGame(Game()); HudPtr->AddToViewport(GetWorld()); }
        else { UE_LOG(LogTemp, Warning, TEXT("NvPlayer: HUD not loaded: %s"), *Err); HudPtr.Reset(); }
        if (APlayerController* PC = Cast<APlayerController>(GetController())) { PC->SetInputMode(FInputModeGameOnly()); PC->bShowMouseCursor = false; }
    }
}

void ANvPlayer::EndPlay(const EEndPlayReason::Type Reason)
{
    NvCloseIntro(*this);
    SetPauseMenu(false);
    if (HudPtr) { HudPtr->RemoveFromViewport(); HudPtr->UnbindGame(); HudPtr.Reset(); }
    Super::EndPlay(Reason);
}

void ANvPlayer::SetupPlayerInputComponent(UInputComponent* In)
{
    Super::SetupPlayerInputComponent(In);
    In->BindKey(EKeys::SpaceBar, IE_Pressed, this, &ANvPlayer::StartJump);
    In->BindKey(EKeys::SpaceBar, IE_Released, this, &ANvPlayer::StopJump);
    In->BindKey(EKeys::LeftControl, IE_Pressed, this, &ANvPlayer::ToggleSneak);
    In->BindKey(EKeys::LeftShift, IE_Pressed, this, &ANvPlayer::OnWalkPressed);
    In->BindKey(EKeys::LeftShift, IE_Released, this, &ANvPlayer::OnWalkReleased);
    In->BindKey(EKeys::E, IE_Pressed, this, &ANvPlayer::DoActivate);
    In->BindKey(EKeys::Tab, IE_Pressed, this, &ANvPlayer::OnPipBoyPressed);
    In->BindKey(EKeys::R, IE_Pressed, this, &ANvPlayer::OnReadyPressed);
    In->BindKey(EKeys::LeftMouseButton, IE_Pressed, this, &ANvPlayer::OnFirePress);
    In->BindKey(EKeys::LeftMouseButton, IE_Released, this, &ANvPlayer::OnFireRelease);
    In->BindKey(EKeys::Escape, IE_Pressed, this, &ANvPlayer::OnPausePressed).bExecuteWhenPaused = true;
    In->BindKey(EKeys::V, IE_Pressed, this, &ANvPlayer::OnThirdPersonPressed);
}

void ANvPlayer::StartJump() { if (ControlAllowed(0)) Jump(); }
void ANvPlayer::StopJump() { StopJumping(); }
void ANvPlayer::ToggleSneak() { if (!ControlAllowed(6)) return; bSneaking = !bSneaking; if (HudPtr) HudPtr->SetSneak(bSneaking); }
void ANvPlayer::OnWalkPressed() { bWalkHeld = true; }
void ANvPlayer::OnWalkReleased() { bWalkHeld = false; }
void ANvPlayer::OnPipBoyPressed() { if (ControlAllowed(1)) OnPipBoy.Broadcast(); }
void ANvPlayer::OnReadyPressed() { if (!ControlAllowed(2)) return; bDrawn = !bDrawn; OnReadyWeapon.Broadcast(); }
void ANvPlayer::OnFirePress() { if (!ControlAllowed(2)) return; bFiring = true; OnFirePressed.Broadcast(); }
void ANvPlayer::OnFireRelease() { bFiring = false; OnFireReleased.Broadcast(); }
void ANvPlayer::OnPausePressed() { SetPauseMenu(!PauseWidget.IsValid()); OnPause.Broadcast(); }
static FNvUnproven U_TempView(TEXT("Player"), TEXT("when the temporary third-person view of sitting / getting up ends"), TEXT("todo: 0x009503d0 PlayerCharacter_UpdateTemp3rdPerson: it ends when the process animation action (HighProcess::GetAnimAction 0x008da230) is -1 and the knock state is 0; the process animation action is not tracked here: the sit states of getting on / off stand in. Read 2026-11-21: for furniture the action is 13 while a special idle of kind 3 plays (AnimIdle_PlayAnim 0x00496fe0 -> Actor_SetAnimAction 0x008a73e0) and -1 again when it ends (AnimIdle_Update 0x00497040), so the stand-in gives the same moment; the other 40 callers of Actor_SetAnimAction (attack, reload, pick animations, events) and the two camera flags 0x011e07b8 / 0x011e07b9 are not ported"));
// port: 0x00950110 PlayerCharacter_SetFirstPerson part (read to the end): entering third person while alive sets the chase distance to fVanityModeWheelDeadMin (0x011cd614).
//   Left out: PlayerCharacter_Show1stPerson 0x00951a10 (shows / hides the 1st-person body: U_FirstPersonPlace), the saved Camera1st position for the switch, the 0x64a flag.
void ANvPlayer::OnThirdPersonPressed()
{
    if (!ControlAllowed(3)) return;
    bThirdPerson = !bThirdPerson;
    if (bThirdPerson) ThirdDistUnits = float(Numbers.ThirdBackUnits);
    PlaceEye();
    if (UNvGame* G = Game()) if (ANvActor* A = Cast<ANvActor>(G->Player().Actor.Get())) A->ApplyRef();   // Show1stPerson 0x00951a10: the third-person body shows / hides
    OnToggleThirdPerson.Broadcast();
}

// port: 0x0094ae40 PlayerCharacter_UpdateCamera part: first person = the rest Camera1st height (an idle's pose: NvApplyPackageCamera); third person: base + rotation x ((0, -distance, 0)
//   + offset1). Left out: base z + Camera1st - Camera3rd height, the offset1 fade (fVanityModeWheel / 0x011cd844), PlayerCharacter_UpdateChaseCamera (collision), the look-at.
// First person: the camera is at the eye height (Camera1st). Third person: base + ControlRotation * (right, -distance, up) in game axes
// (src: playercharacter.cpp 18800-18810: target = base + rotation * ((0, -distance, 0) + offset1)); UE axes are X forward, Y right, Z up.
void ANvPlayer::PlaceEye()
{
    // port: 0x005a3d00 Script_IsPC1stPersonConditionFunction part: 1, or 0 while the player is in third person (the decompile's name for that check, IsDisabledForConditions, is a guess
    //   with no address; taken as PlayerCharacter_Is3rdPerson 0x004eaf60 = +0x64a: U_Pc1st). Kept in the game state for the condition (NvConditionsWorld IsPC1stPerson): logic never reads the pawn.
    if (UNvGame* G = Game()) G->Player().Misc.Add(TEXT("FirstPerson"), bThirdPerson ? 0.f : 1.f);
    if (!Eye || !bNumbersLoaded) return;
    const float EyeZ = float(Numbers.EyeHeightCm - Numbers.HalfHeightCm);
    if (!bThirdPerson) { Eye->SetRelativeLocation(FVector(0, 0, EyeZ)); return; }
    const FRotator Look = GetControlRotation();
    const FVector Base = GetCapsuleComponent()->GetComponentLocation() + FVector(0, 0, EyeZ);
    const FVector Off(-ThirdDistUnits * NvUnitCm, Numbers.ThirdRightUnits * NvUnitCm, Numbers.ThirdUpUnits * NvUnitCm);
    Eye->SetWorldLocation(Base + Look.RotateVector(Off));
}

void ANvPlayer::MoveForward(float V) { if (V != 0.f && ControlAllowed(0)) AddMovementInput(FRotator(0, GetControlRotation().Yaw, 0).Vector(), V); }
void ANvPlayer::MoveRight(float V) { if (V != 0.f && ControlAllowed(0)) AddMovementInput(FRotator(0, GetControlRotation().Yaw, 0).RotateVector(FVector::RightVector), V); }

// port: 0x0070bc20 InterfaceManager::UpdateActivatePick part (read to the end): the origin is the Camera1st position (else feet + eye height x scale), the direction the heading x looking,
//   the pick FindActivateREFR 0x00631d60 (its steps not read: here a thin ray, then the fuzzy sphere below). Left out: the water pick for a reference that is not an activator /
//   container / door / actor (TES_PickWaterOnly), telekinesis, the debug-text branch. The old note: from the eye (feet + GetEyeHeight() * scale) along the view direction for
// iActivatePickLength; a thin ray first, then the fuzzy pick (bUseFuzzyPicking, default 1; fActivatePickSphereRadius, default 16 units) when the ray names no reference.
int64 ANvPlayer::PickReference(FHitResult* OutHit) const
{
    if (!GetWorld() || !Eye) return 0;
    const FVector Start = Eye->GetComponentLocation(), Dir = Eye->GetForwardVector(), End = Start + Dir * PickLengthCm;
    FCollisionQueryParams Q(SCENE_QUERY_STAT(NvPick), true, this);
    TFunction<int64(const FHitResult&)>& FromHit = NvRefFromHit();
    if (!FromHit) return 0;                                              // the world code has not set the seam yet
    FHitResult Hit;
    if (GetWorld()->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, Q))
        if (const int64 Ref = FromHit(Hit)) { if (OutHit) *OutHit = Hit; return Ref; }
    if (NvIniNumber(TEXT("Interface"), TEXT("bUseFuzzyPicking"), 1.0) == 0.0) return 0;
    const float Radius = float(NvIniNumber(TEXT("Interface"), TEXT("fActivatePickSphereRadius"), 16.0) * NvUnitCm);
    if (GetWorld()->SweepSingleByChannel(Hit, Start, End, FQuat::Identity, ECC_Visibility, FCollisionShape::MakeSphere(Radius), Q))
        if (const int64 Ref = FromHit(Hit)) { if (OutHit) *OutHit = Hit; return Ref; }
    return 0;
}

// port: 0x00950340 PlayerCharacter_ForceTemp3rdPerson full (abForceCameraDistance = true): not already in a temp view; the temp flag; the chase distance at least
//   fVanityModeForceDefault (exe initializer 0x011cd498, default 300.0); when in first person, it switches to third person and remembers to switch back.
// port: 0x00950460 PlayerCharacter_ForceTemp1stPerson part (abIronSights1stPerson = 0, the call InterfaceManager 0x0070ee80 makes as the Pip-Boy opens): +0x64f on;
//   in third person (+0x64a) +0x650 on and SetFirstPerson(true). Left out: StopVanityMode, SetAimingWeapon(false) when alert, CanStartCombat(false), the cull of the
//   third-person node when already in first person (Show1stPerson already hides it here).
void ANvPlayer::ForceTemp1stPerson()
{
    bTemp1st = true;
    if (!bThirdPerson) return;
    bTemp1stFrom3rd = true; bThirdPerson = false; PlaceEye();
    if (UNvGame* G = Game()) if (ANvActor* A = Cast<ANvActor>(G->Player().Actor.Get())) A->ApplyRef();   // Show1stPerson 0x00951a10
}
// port: 0x00950530 PlayerCharacter_UpdateTemp1stPerson part: once the Pip-Boy is not active the flags clear and, when it came from third person, SetFirstPerson(false).
//   Left out: the VATS mode 4 and iron-sights tests (neither exists here).
void ANvPlayer::UpdateTemp1stPerson(bool bPipBoyActive)
{
    if (!bTemp1st || bPipBoyActive) return;
    bTemp1st = false;
    if (bTemp1stFrom3rd) { bThirdPerson = true; PlaceEye(); if (UNvGame* G = Game()) if (ANvActor* A = Cast<ANvActor>(G->Player().Actor.Get())) A->ApplyRef(); }
    bTemp1stFrom3rd = false;
}

void ANvPlayer::ForceTemp3rdPerson()
{
    if (bTemp3rd) return;
    bTemp3rd = true;
    double Min = 300.0; if (UNvGame* G = Game()) if (!G->Script.GameSetting(TEXT("fVanityModeForceDefault"), Min)) Min = 300.0;   // src: 0x011cd498 fVanityModeForceDefault (300.0, exe data 0x01013dc0)
    if (ThirdDistUnits < Min) ThirdDistUnits = float(Min);
    if (bThirdPerson) return;
    bTempFromFirst = true; bThirdPerson = true; PlaceEye();
    if (UNvGame* G = Game()) if (ANvActor* A = Cast<ANvActor>(G->Player().Actor.Get())) A->ApplyRef();   // Show1stPerson 0x00951a10
}

void ANvPlayer::DoActivate()
{
    if (!ControlAllowed(0)) return;                            // src: playercharacter.cpp 0x009466d0 activate path rejects native movement mask 1
    UNvGame* G = Game(); if (!G) return;
    // port: 0x005095b0 TESFurniture_Activate part (the player): seated, the activate key gets the player up (ForceTemp3rdPerson(true), ClearSitHeadingDelta, FinishAction = Character
    //   vtable +0x418 EnsurePackage26 -> the get-up procedure (code 22) -> post-anim action 8 -> ProcessGetUp from PlayerCharacter_Update: here NvBeginStandUp, sit state 5);
    //   activating a furniture to sit: ForceTemp3rdPerson(true) first, then the walk to it. Left out: ClearSitHeadingDelta, the bed / sleep-menu branch (owner, can't-wait cell,
    //   enemies near, damage effects: the sleep menu is not built).
    if (G->Player().FurnitureRef) { if (G->Player().SitSleepState == 4) { ForceTemp3rdPerson(); NvBeginStandUp(*G, NvPlayerRef); } return; }
    if (LookRef && G->Ref(LookRef).BaseSig == TEXT("FURN")) ForceTemp3rdPerson();
    if (LookRef) G->Activate(LookRef, NvPlayerRef);
}

// Player().Pos / Rot (game units, radians) <- the pawn
void ANvPlayer::SyncToGame()
{
    UNvGame* G = Game(); if (!G || !G->bStarted || bHeld || G->Player().ScriptPackages.Num() || G->Player().FurnitureRef) return; // script-controlled package owns actor position/heading (Cmd_AddScriptPackage 0x005cc4f0); so does furniture (the seat marker).
    FNvRefState& P = G->Player();
    const FVector Feet = GetActorLocation() - FVector(0, 0, GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
    const FVector GamePos = NvPosFromUE(Feet);
    const FVector Ahead = NvPosFromUE(Feet + FRotator(0, GetControlRotation().Yaw, 0).Vector() * 100.0) - GamePos;
    P.Pos = GamePos; P.Rot.Z = FMath::Atan2(float(Ahead.X), float(Ahead.Y));       // heading: 0 = +Y, clockwise (the game's facing is (sin z, cos z))
    G->bPlayerMoving = GetVelocity().SizeSquared2D() > 1.0;                          // the pawn walks: the player's IsMoving for the followers (NvPackages.cpp FollowStep)
    LastSentPos = GamePos;
}

// A door (or MoveTo / SetPos) changed the player's cell or moved it: put the pawn there.
void ANvPlayer::SyncFromGame()
{
    UNvGame* G = Game(); if (!G || !G->bStarted) return;
    FNvRefState& P = G->Player();
    if (!P.bLoaded) return;
    const FTransform T = NvToUE(P.Pos, P.Rot);
    SetActorLocation(T.GetLocation() + FVector(0, 0, GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 2.0), false, nullptr, ETeleportType::TeleportPhysics);   // 2 cm lift: UE side, so the capsule starts clear of the floor
    if (AController* C = GetController()) C->SetControlRotation(FRotator(0, FMath::RadiansToDegrees(P.Rot.Z)-90.0, 0)); // src: game facing=(sin(z),cos(z)), Y mirrored into UE; inverse of SyncToGame.
    LastCell = G->PlayerCell; LastWorld = G->PlayerWorld; LastSentPos = P.Pos;
}

// The cell under the pawn is built over many frames; until ANvWorld says the area is ready the pawn must not fall.
void ANvPlayer::Hold()
{
    bHeld = true;
    UCharacterMovementComponent* M = GetCharacterMovement();
    M->StopMovementImmediately(); M->SetMovementMode(MOVE_None);
}

bool ANvPlayer::AreaReady()
{
    if (!WorldActor.IsValid() && GetWorld()) for (TActorIterator<ANvWorld> It(GetWorld()); It; ++It) { WorldActor = *It; break; }
    const ANvWorld* W = Cast<ANvWorld>(WorldActor.Get());
    return !W || W->IsAreaReady();                                       // no world actor in this level: nothing to wait for
}

// port: 0x00953060 PlayerCharacter_FocusOnActor part + 0x00762950 LocalDialogMenu::UpdateDialog part (the per-frame call: rate = the zoom-in alpha
//   min(t / fDialogZoomInSeconds, 1) x (the dialogue package's FOV / 100, 1 when none: DAT_011a008c), skip = zooming out). The target: the speaker's 'Bip01 Head' world position,
//   radius 32, z + fDlgLookAdj; at rate 0 the focus angle atan(32 x fDlgFocus / distance) x 100, capped at fDefaultFOV; both focus angles ease to it over
//   fDialogZoomInSeconds x (1 - rate); the pitch then the yaw turn toward the head when off by more than fDlgLookDegStart / fDlgHeadingDegStart x (focus angle / fDefaultFOV)
//   degrees (always while the rate is under 1), eased the same, or x fDlgLookMult x dt at rate 1, and stop under fDlgLookDegStop / fDlgHeadingDegStop x that ratio.
//   The first focus angle is the world FOV (+0x670, PlayerCharacter_GetWorldFOV 0x00710ab0 = UpdateCamera's fov1): the talk zooms the camera in. Left out: the FaceGen head
//   node's own bound (the Bip01 Head path is used), the talking-activator
//   speaker, the seated sit-heading delta (the control yaw turns instead), the zoom-out at the close (the menu closes at once here), Show1stPerson / camera-mode calls.
void ANvPlayer::FocusOnSpeaker(int64 Speaker, float Dt)
{
    UNvGame* G = Game(); APlayerController* PC = Cast<APlayerController>(GetController());
    if (!G || !PC || !Eye) return;
    if (Speaker != FocusSpeaker) { FocusSpeaker = Speaker; ZoomTime = 0; FocusRate = 0; FocusAngleA = FocusAngleB = Eye->FieldOfView; bFocusPitch = bFocusYaw = false; }   // +0x670 / +0x674 hold the live FOVs
    ANvActor* A = Cast<ANvActor>(G->Ref(Speaker).Actor.Get()); UPoseableMeshComponent* Lead = A ? A->FindComponentByClass<UPoseableMeshComponent>() : nullptr;
    if (!Lead || Lead->GetBoneIndex(TEXT("Bip01 Head")) == INDEX_NONE) return;            // "Attempting to talk to an object without a 'Bip01 Head'"
    auto Gs = [G](const TCHAR* N, double D) { double V = D; if (!G->Script.GameSetting(N, V)) V = D; return V; };
    const double ZoomIn = Gs(TEXT("fDialogZoomInSeconds"), 1.5);                          // src: exe initializer 0x011d3ee0 fDialogZoomInSeconds (1.5)
    const double FovDef = NvIniNumber(TEXT("Display"), TEXT("fDefaultFOV"), 75.0);       // src: 0x01203150 fDefaultFOV (read live 75: NvCharGen U_ReflectronView)
    const double LookAdj = NvIniNumber(TEXT("Interface"), TEXT("fDlgLookAdj"), -5.0), Focus = NvIniNumber(TEXT("Interface"), TEXT("fDlgFocus"), 3.2);   // src: 0x011e08d0 (-5.0) / 0x011e0b84 (3.2)
    const double LookStart = NvIniNumber(TEXT("Interface"), TEXT("fDlgLookDegStart"), 13.0), LookStop = NvIniNumber(TEXT("Interface"), TEXT("fDlgLookDegStop"), 0.2);         // src: 0x011e094c (13.0) / 0x011e0900 (0.2)
    const double HeadStart = NvIniNumber(TEXT("Interface"), TEXT("fDlgHeadingDegStart"), 13.0), HeadStop = NvIniNumber(TEXT("Interface"), TEXT("fDlgHeadingDegStop"), 0.2);  // src: 0x011e0b28 (13.0) / 0x011e08c4 (0.2)
    const double LookMult = NvIniNumber(TEXT("Interface"), TEXT("fDlgLookMult"), 2.0);   // src: 0x011e0958 fDlgLookMult:Interface (2.0)
    // UpdateDialog: the rate (zoom-in alpha x the dialogue package's FOV / 100)
    ZoomTime += Dt;
    double PkgFov = 0; { const FNvRefState& S = G->Ref(Speaker); FNvRecord Rec; FString E; NvForms::FPackage P; if (S.Talk && G->Reader && G->Reader->ReadRecord(S.Talk->From, Rec, E) && NvForms::NvReadPackage(*G->Reader, Rec, P, E) && P.Dialogue) PkgFov = P.Dialogue->Fov; }
    const float Rate = float(FMath::Clamp(FMath::Min(ZoomTime / FMath::Max(ZoomIn, 1e-3), 1.0) * (PkgFov == 0 ? 1.0 : PkgFov / 100.0), 0.0, 1.0));
    // FocusOnActor (game units): the camera minus the head point
    const FVector HeadG = NvPosFromUE(Lead->GetBoneLocationByName(TEXT("Bip01 Head"), EBoneSpaces::WorldSpace)) + FVector(0, 0, LookAdj);
    const FVector V = NvPosFromUE(Eye->GetComponentLocation()) - HeadG; const double Len = FMath::Max(V.Size(), 1e-3);
    if (FocusRate == 0) { FocusDist = float(32.0 * Focus / Len); FocusAngle = float(FMath::Min(FMath::Atan(double(FocusDist)) * 100.0, FovDef)); }
    const double Ease = FocusRate < 1 ? FMath::Min(Dt / (ZoomIn * (1.0 - FocusRate)), 1.0) : 1.0;
    FocusAngleA += float(Ease * (FocusAngle - FocusAngleA)); FocusAngleB += float(Ease * (FocusAngle - FocusAngleB));
    Eye->SetFieldOfView(FocusAngleA);                                                     // +0x670 = the world FOV (PlayerCharacter_GetWorldFOV 0x00710ab0; UpdateCamera sets it: fov1)
    const double Ratio = FocusAngleB / FovDef;
    FRotator R = PC->GetControlRotation();
    // the pitch (game looking: + = down; UE pitch: + = up)
    const double Looking = -FMath::DegreesToRadians(FRotator::NormalizeAxis(R.Pitch));
    const double DPitch = FMath::Asin(FMath::Clamp(V.Z / Len, -1.0, 1.0)) - Looking;
    if (FMath::Abs(DPitch) > LookStart * 0.01745329238474369 * Ratio || FocusRate < 1) bFocusPitch = true;
    if (bFocusPitch)
    {
        const double Step = FocusRate < 1 ? Ease * DPitch : DPitch * LookMult * Dt;
        R.Pitch = FMath::Clamp(float(-FMath::RadiansToDegrees(Looking + Step)), -89.9f, 89.9f);
        if (FMath::Abs(DPitch) < LookStop * 0.01745329238474369 * Ratio) bFocusPitch = false;
    }
    // the heading (game heading of -V: atan2(x, y); the control yaw = heading - 90 degrees, as SyncFromGame)
    const double Heading = FMath::DegreesToRadians(FRotator::NormalizeAxis(R.Yaw) + 90.0);
    const double DYaw = FMath::UnwindRadians(FMath::Atan2(-V.X, -V.Y) - Heading);
    if (FMath::Abs(DYaw) > HeadStart * 0.01745329238474369 * Ratio || FocusRate < 1) bFocusYaw = true;
    if (bFocusYaw)
    {
        const double Step = FocusRate < 1 ? Ease * DYaw : DYaw * LookMult * Dt;
        R.Yaw = float(FMath::RadiansToDegrees(Heading + Step) - 90.0);
        if (FMath::Abs(DYaw) < HeadStop * 0.01745329238474369 * Ratio) bFocusYaw = false;
    }
    PC->SetControlRotation(R);
    FocusRate = Rate;                                                                      // xFocus = fRate (the next frame's rate)
    // + port: 0x00953060 part (after the turns): PlayerCharacter_SetFirstPerson(true): the talk is seen in first person (a third-person view, a seated temp one too, goes to
    //   first person); UpdateTemp3rdPerson follows in the frame (ANvPlayer::Tick). Left out: UpdateCameraMode, the 3rd-person animation refresh (+0x64a toggled), shadows.
    if (bThirdPerson)
    {
        bThirdPerson = false; PlaceEye();
        if (ANvActor* Me = Cast<ANvActor>(G->Player().Actor.Get())) Me->ApplyRef();       // Show1stPerson 0x00951a10
    }
}

void ANvPlayer::Tick(float Dt)
{
    Super::Tick(Dt);
    // port: 0x00c52020 SceneGraph_SetCameraFOV part: the frustum's half height = tan(fov / 2) x 0.75 on any screen (half width = that x width / height): the game's FOV is
    //   the width at 4:3. UE side: UE draws FieldOfView as the full WIDTH (the camera's MaintainYFOV override does not reach the drawn view: measured 2026-11-22, our 36.1 and
    //   `fov 36.1` drew the same, the real game's frustum is half width 0.7609 / half height 0.3261 at fov 47 on a 2.33 screen), so while UE draws it holds
    //   2 atan(tan(fov / 2) x 0.75 x width / height) for the game viewport;
    //   during this Tick it holds the game's FOV again (every reader and writer here works in game degrees). Left out: the flag +0xb8 (scale 1, no 0.75), the near / far planes.
    static float GGameFov = -1.f;                                                  // UE side: one player pawn
    if (Eye && GGameFov > 0.f) Eye->FieldOfView = GGameFov;
    ON_SCOPE_EXIT
    {
        if (!Eye) return;
        Eye->bOverrideAspectRatioAxisConstraint = true; Eye->AspectRatioAxisConstraint = AspectRatio_MaintainXFOV;
        FVector2D VS(4, 3); if (GetWorld() && GetWorld()->GetGameViewport()) GetWorld()->GetGameViewport()->GetViewportSize(VS);
        const double Aspect = VS.Y > 0 ? VS.X / VS.Y : 4.0 / 3.0;
        GGameFov = Eye->FieldOfView;
        Eye->FieldOfView = float(FMath::RadiansToDegrees(2.0 * FMath::Atan(FMath::Tan(FMath::DegreesToRadians(double(GGameFov)) * 0.5) * 0.75 * Aspect)));   // src: 0.75 = the frustum's aSize at 4:3; x width / height = the half width
    };
    APlayerController* PC = Cast<APlayerController>(GetController());
    UNvGame* G = Game();
    NvTickIntro(*this);
    // --- the game moved the player (door, MoveTo, console): hold, put the pawn there, walk again once the area is built
    if (G && G->bStarted)
    {
        FNvRefState& P = G->Player();
        const bool bMoved = P.bLoaded && FVector::DistSquared(P.Pos, LastSentPos) > 4.0;
        if (G->PlayerCell != LastCell || G->PlayerWorld != LastWorld)
        {
            if (bMoved || G->PlayerWorld != LastWorld) { Hold(); SyncFromGame(); }       // a door or MoveTo: wait for the new area
            else { LastCell = G->PlayerCell; }                                           // walked across an exterior cell border: nothing to do (UE side)
        }
        else if (!bHeld && P.bLoaded && FVector::DistSquared(P.Pos, LastSentPos) > 4.0) SyncFromGame();   // we write Pos every frame; anything else moved it
        if (bHeld && AreaReady())
        {
            bHeld = false; SyncFromGame();
            GetCharacterMovement()->SetMovementMode(MOVE_Falling);       // gravity lands the pawn on the built ground
        }
        else if (!bHeld) SyncToGame();
    }
    static const bool bTraceInput = FParse::Param(FCommandLine::Get(), TEXT("NvTrace"));
    if (bTraceInput)
    {
        const int32 GateState = (G ? G->DisabledControls : 0) | (ControlAllowed(0) ? 0x100 : 0) | (ControlAllowed(4) ? 0x200 : 0);
        if (GateState != LastInputGateState)
        {
            LastInputGateState = GateState;
            UE_LOG(LogTemp, Display, TEXT("NVTRACE input disabled=%02x move=%d look=%d menu=%d ui=%d held=%d"), G ? G->DisabledControls : 0,
                ControlAllowed(0), ControlAllowed(4), G ? G->MenuModeCode : 0, G && G->bUiBlocking, bHeld);
        }
    }
    // --- input (polled: no input assets in the project)
    if (PC && bNumbersLoaded && !(G && NvActiveConversation(*G)))
    {
        // port: 0x009445b0 PlayerCharacter_UpdateHeadingAndLooking part (the mouse axes only). todo: the rest of its 6764 bytes (scanned, not ported): the scope zoom
        //   (UpdateScopeZoom), the look-at-target / auto-aim interpolation (DAT_011e0774 / 0x011e0760 interpolators, pitch toward a target point), VATS. The game's formula: angle = counts * fMouseSensitivity
        // (radians) * min(1, camera FOV / fDefaultWorldFOV); bInvertYValues flips the vertical. The control rotation is set here, so the engine's
        // legacy input scales (bEnableLegacyInputScales: yaw x 2.5, pitch x -2.5) are bypassed, not divided out.
        float Dx = 0, Dy = 0; PC->GetInputMouseDelta(Dx, Dy);
        if (!ControlAllowed(4)) Dx = Dy = 0;                   // src: playercharacter.cpp 0x009445b0 zeroes all mouse axes for native look mask 2
        const double FovScale = FMath::Min(1.0, double(Eye->FieldOfView) / FMath::Max(1.0, Numbers.WorldFovDegrees));
        // the settings are read each frame as 0x009445b0 does (the start menu's Controls rows change them): fMouseSensitivity g_011e0a6c (0.002), bInvertYValues g_011e0a5c (0)
        Numbers.MouseRadPerCount = NvIniNumber(TEXT("Controls"), TEXT("fMouseSensitivity"), 0.002);
        Numbers.bInvertY = NvIniNumber(TEXT("Controls"), TEXT("bInvertYValues"), 0.0) != 0.0;
        const float DegPerCount = float(Numbers.MouseRadPerCount * FovScale * 180.0 / PI);
        FRotator R = PC->GetControlRotation();
        R.Yaw += Dx * DegPerCount;
        R.Pitch = FMath::Clamp(FRotator::NormalizeAxis(R.Pitch) + (Numbers.bInvertY ? -Dy : Dy) * DegPerCount, -89.9f, 89.9f);   // game limit +-pi/2 (0x009445b0: DAT_0108b098 / DAT_01030f38); 0.1 deg margin is UE side
        PC->SetControlRotation(R);
        // port: 0x00920d00 SSProcess::UpdateSitSleepState part: sit state 2 or 7 (or 1 -> 4, 6 -> 9) sets the character controller's flag 0x8000000, state 5, 10 or 0 clears it
        //   (the controller lies still on the marker, then collides again) when MiddleHighProcess_ShouldDisableCharController 0x00920fd0 says so (NvSeatDisablesController).
        //   Left out: ClampLookAngle, SetLookingTarget, MobileObject_SetChaseBip, the NPC-only bhkWorld force count.
        extern bool NvSeatDisablesController(UNvGame&, int64);
        //   fix: UE side: flag set = the pawn's movement off (MOVE_None, no collision push); flag cleared = Havok's proxy pushes a controller that starts inside geometry
        //   out of it (its solver has no game steps to copy): the engine's spot finder moves the capsule out once, then it falls.
        static int32 SitLast = 0;                                // UE side: one player pawn; the sit state of the last frame
        const int32 Sit = G ? G->Player().SitSleepState : 0;
        if (Sit != SitLast)
        {
            if ((Sit == 2 || Sit == 7 || (SitLast == 1 && Sit == 4) || (SitLast == 6 && Sit == 9)) && NvSeatDisablesController(*G, NvPlayerRef)) { GetCharacterMovement()->StopMovementImmediately(); GetCharacterMovement()->SetMovementMode(MOVE_None); }
            else if (Sit == 5 || Sit == 10 || Sit == 0)
            {
                FVector Spot = GetActorLocation(); if (GetWorld() && GetWorld()->FindTeleportSpot(this, Spot, GetActorRotation())) SetActorLocation(Spot, false, nullptr, ETeleportType::TeleportPhysics);
                GetCharacterMovement()->SetMovementMode(MOVE_Falling);
            }
        }
        SitLast = Sit;
        const bool bSeatedLast = G && G->Player().FurnitureRef != 0;
        if (!bHeld && !bSeatedLast)
        {
            MoveForward((PC->IsInputKeyDown(EKeys::W) ? 1.f : 0.f) - (PC->IsInputKeyDown(EKeys::S) ? 1.f : 0.f));
            MoveRight((PC->IsInputKeyDown(EKeys::D) ? 1.f : 0.f) - (PC->IsInputKeyDown(EKeys::A) ? 1.f : 0.f));
        }
        // port: 0x00647d10 GamePlayFormulas_GetActorWalkSpeed part: SpeedMult x 0.01 x fMoveBaseSpeed (NvPlayerNumbers) x the leg rule (a leg is crippled when its mobility
        //   condition is 0: CombatDamageCalculator::GetActorValueMultiplier 0x00646800; one leg -> fMoveOneCrippledLegSpeedMult, two -> fMoveTwoCrippledLegsSpeedMult; actor value 0x48
        //   set -> no leg rule), x fMoveSneakMult when sneaking. + 0x00647f00 GetActorRunSpeed full (walk x fMoveRunMult). The worn body armour's penalty: UNvGame::ArmorMovePenalty.
        //   Left out: the scoped-aim mult (setting 831), an NPC's two-handed weapon penalty (fMove2HBigPenalty / fMove2HRPenalty), fMoveNoWeaponMult (U_WalkMods). walk = base; sneaking x fMoveSneakMult; running x fMoveRunMult (same sneak flag)
        const bool bRun = bAlwaysRun != bWalkHeld;                       // U_RunKey
        G->bPlayerRunning = bRun;                                        // the player's run flag (0x200) for the followers
        const FNvRefState& Me = G->Player();
        const int32 Crippled = (Me.Value(NvAv::LeftMobilityCondition) > 0 ? 0 : 1) + (Me.Value(NvAv::RightMobilityCondition) > 0 ? 0 : 1);
        double Legs = 1.0, V = 0;
        if (Crippled == 1) Legs = G->Script.GameSetting(TEXT("fMoveOneCrippledLegSpeedMult"), V) ? V : 0.85;    // src: exe initializer 0x011d11b8 (0.85, exe data 0x01019de0)
        else if (Crippled == 2) Legs = G->Script.GameSetting(TEXT("fMoveTwoCrippledLegsSpeedMult"), V) ? V : 0.75; // src: exe initializer 0x011d0268 (0.75, exe data 0x01016264)
        if (Me.Value(0x48) != 0) Legs = 1.0;                                                                    // src: 0x00647d10 GetActorValue(0x48) -> base 1
        Legs *= 1.0 - G->ArmorMovePenalty(NvPlayerRef);                                                         // src: 0x00647d10: speed x (1 - the worn body armour's penalty)
        const double Walk = (bSneaking ? Numbers.SneakCm : Numbers.WalkCm) * Legs, RunMult = Numbers.RunUnits / FMath::Max(1.0, Numbers.WalkUnits);
        GetCharacterMovement()->MaxWalkSpeed = float(bRun ? Walk * RunMult : Walk);
    }
    if (!ControlAllowed(0) && !bHeld)
    {
        ConsumeMovementInputVector();
        GetCharacterMovement()->Velocity.X = GetCharacterMovement()->Velocity.Y = 0; // UE input seam: discard old walking input; retain vertical falling velocity
        StopJump();
    }
    if (bFiring && !ControlAllowed(2)) OnFireRelease();
    if (G && NvActiveConversation(*G)) FocusOnSpeaker(NvActiveConversation(*G)->Speaker(), Dt);
    else
    {
        FocusSpeaker = 0;
        // port: 0x0095de30 UpdateScopeZoom part (not scoped, no Pip-Boy, no VATS): with bIronSightsZoomEnable:Combat the world FOV (+0x670) moves toward fDefaultWorldFOV:Display
        //   by dt x 30 / fIronSightsFOVTimeChange a frame (the 1st-person FOV +0x674 toward fDefault1stPersonFOV likewise: no separate 1st-person camera here).
        //   Left out: iron sights / scopes, the Pip-Boy FOVs (fPipboy1stPersonFOV), the VATS camera blends.
        const bool bPipBoy = G && NvPipBoyActive(*G), bCombatZoom = NvIniNumber(TEXT("Combat"), TEXT("bIronSightsZoomEnable"), 1.0) != 0;
        if (Eye && bNumbersLoaded && (bPipBoy || bCombatZoom || Eye->FieldOfView != Numbers.WorldFovDegrees))   // Pip-Boy FOV applies even if combat zoom is disabled; restore its FOV on close
        {
            double Speed = 0.25; if (G && !G->Script.GameSetting(TEXT("fIronSightsFOVTimeChange"), Speed)) Speed = 0.25;   // src: exe initializer 0x011ce870 fIronSightsFOVTimeChange (0.25)
            const float Target = bPipBoy ? float(NvIniNumber(TEXT("Display"), TEXT("fPipboy1stPersonFOV"), 47.0)) : float(Numbers.WorldFovDegrees);   // fPipboy1stPersonFOV (0x01203174), else fDefaultWorldFOV (0x0120315c)
            const float Step = float(Dt * 30.0 / FMath::Max(Speed, 1e-3)), Cur = Eye->FieldOfView;
            if (Cur != Target) Eye->SetFieldOfView(Cur > Target ? FMath::Max(Cur - Step, Target) : FMath::Min(Cur + Step, Target));
        }
    }   // UpdateDialog 0x00762950: FocusOnActor each frame
    // port: 0x009503d0 PlayerCharacter_UpdateTemp3rdPerson part: the temp view ends when the process runs no animation action (GetAnimAction -1) and the player is not knocked
    //   (+0x13c) and there is no vanity camera; it goes back to first person when it came from there. The process animation action is not tracked here: the getting on / off
    //   the furniture (sit states 1-3, 5-8, 10) stands in for it (U_TempView).
    if (bTemp3rd && G && (G->Player().SitSleepState == 0 || G->Player().SitSleepState == 4 || G->Player().SitSleepState == 9))
    {
        bTemp3rd = false;
        if (bTempFromFirst) { bThirdPerson = false; PlaceEye(); if (ANvActor* A = Cast<ANvActor>(G->Player().Actor.Get())) A->ApplyRef(); }
        bTempFromFirst = false;
    }
    if (G) UpdateTemp1stPerson(NvPipBoyActive(*G));   // the player's control update 0x0093e860: UpdateTemp3rdPerson, then UpdateTemp1stPerson, every frame
    if (bThirdPerson) PlaceEye();
    // The script package hands the player back (RemoveScriptPackage 0x005cc7c0: SetAIControlledPackage(false)): the view follows the player's look again.
    // (the controller's push-out when the player gets up: the sit-state flag above, UpdateSitSleepState 0x00920d00)
    static bool bScriptLast = false;                                                   // UE side: one player pawn
    const bool bScriptNow = G && G->Player().ScriptPackages.Num() > 0;
    if (bScriptLast && !bScriptNow && Eye)
    {
        Eye->bUsePawnControlRotation=true; Eye->SetRelativeRotation(FRotator::ZeroRotator);
        // fix: UE side: in the game Havok's proxy pushes the controller out of the bed's collision all the time; here the pawn is still while the script package
        //   holds it, so the push-out runs once when it hands the player back (the bed wake-up is not a sit state: no UpdateSitSleepState flag)
        FVector Spot=GetActorLocation(); if(GetWorld() && GetWorld()->FindTeleportSpot(this,Spot,GetActorRotation())) SetActorLocation(Spot,false,nullptr,ETeleportType::TeleportPhysics);
        GetCharacterMovement()->SetMovementMode(MOVE_Falling);
    }
    bScriptLast = bScriptNow;
    extern bool NvApplyPipBoyCamera(ANvPlayer&);   // NvPipBoy.cpp: the Pip-Boy open = the camera on the arm's animated Camera1st
    if(!bThirdPerson && !NvApplyPackageCamera(*this) && !NvApplyPipBoyCamera(*this) && Eye)   // UpdateCamera 0x0094ae40: Camera1st as the playing idle poses it, else its rest height
    {
        if(!Eye->bUsePawnControlRotation) { Eye->bUsePawnControlRotation=true; Eye->SetRelativeRotation(FRotator::ZeroRotator); GetCharacterMovement()->SetMovementMode(MOVE_Falling); }
        PlaceEye();
    }
    // --- fall distance for fall damage
    const double Z = GetActorLocation().Z;
    if (GetCharacterMovement()->IsFalling()) FallTopZ = FMath::Max(FallTopZ, Z); else FallTopZ = Z;
    // --- crosshair pick -> prompt
    LookRef = ControlAllowed(5) ? PickReference() : 0;        // src: tesscriptfunctions.cpp 0x005caf40 argument 5 = rollover text
    PromptTimer -= Dt;
    if (HudPtr)
    {
        if (LookRef != PromptRef || PromptTimer <= 0.f)
        {
            PromptRef = LookRef; PromptTimer = 0.25f;                    // UE side: how often the prompt is rebuilt
            Prompt = LookRef ? HudPtr->MakePrompt(LookRef) : FNvPrompt();
            if (Prompt.bShow) HudPtr->ShowPrompt(Prompt); else HudPtr->HidePrompt();
        }
        HudPtr->Tick(Dt);
    }
}

// port: 0x008a62b0 ApplyFallDamage part: none while in a talk with the player (0x00933840: the dialogue menu; its process test not read); over fJumpFallHeightMin the damage is
//   fJumpFallHeightMult x excess ^ fJumpFallHeightExponent to health; for the player each leg (mobility conditions 0x1d / 0x1e) takes damage x fFallLegDamageMult with
//   iFallLegDamageChance % each. Left out: Actor_TriggerPain, the
//   NPC-only branches (flying base, teammates, world NPC fall damage). over fJumpFallHeightMin the damage is fJumpFallHeightMult * (excess) ^ fJumpFallHeightExponent.
void ANvPlayer::Landed(const FHitResult& Hit)
{
    Super::Landed(Hit);
    const double Units = (FallTopZ - GetActorLocation().Z) / NvUnitCm;
    FallTopZ = GetActorLocation().Z;
    if (bHeld || !bNumbersLoaded || Units <= Numbers.FallMinUnits) return;
    const double Damage = Numbers.FallMult * FMath::Pow(Units - Numbers.FallMinUnits, Numbers.FallExponent);
    UNvGame* G = Game(); if (!G || Damage <= 0 || NvActiveConversation(*G)) return;
    FNvRefState& Me = G->Player();
    Me.ValueDamage.FindOrAdd(NvAv::Health) += float(Damage);
    double Mult = 0.5, Chance = 50;
    if (!G->Script.GameSetting(TEXT("fFallLegDamageMult"), Mult)) Mult = 0.5;      // src: exe initializer 0x011d108c fFallLegDamageMult (0.5, exe data 0x01016248)
    if (!G->Script.GameSetting(TEXT("iFallLegDamageChance"), Chance)) Chance = 50; // src: exe initializer 0x011d10c8 iFallLegDamageChance (push 50)
    for (int32 Av : {int32(NvAv::LeftMobilityCondition), int32(NvAv::RightMobilityCondition)})
        if (FMath::RandRange(0, 99) < int32(Chance)) Me.ValueDamage.FindOrAdd(Av) += float(Damage * Mult);
    // the landing sound (the player): FSTLandHardHeavy when the damage is over fHardLandingDamageThreshold:Audio, else FSTLandHardLight (GetSoundHandleByEditorID, played 2D)
    const double Hard = NvIniNumber(TEXT("Audio"), TEXT("fHardLandingDamageThreshold"), 500.0);   // src: exe initializer 0x011df6ec fHardLandingDamageThreshold:Audio (500.0, exe data 0x01013d84)
    if (const int64 Snd = G->FormByEditorId(TEXT("SOUN"), Damage > Hard ? TEXT("FSTLandHardHeavy") : TEXT("FSTLandHardLight"))) G->OnSound.Broadcast(Snd, 0);
    G->Changed(NvPlayerRef, ENvRefChange::Value);
}
