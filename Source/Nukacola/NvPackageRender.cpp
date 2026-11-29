#include "NvPackages.h"
#include "NvGame.h"
#include "NvActors.h"
#include "NvPlayer.h"
#include "NvForms.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/PoseableMeshComponent.h"
#include "Camera/CameraComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"

namespace
{
// port: 0x004965d0 LocalAnimIdle::LocalAnimIdle part: the IDLE's model (.kf, first sequence) and its section (GroupSection & 0x3f, TESIdleForm::GetFlagsMasked 0x005ff160);
//   20 / 21 fold into 1 / 4 as StartGroup does. Left out: the ANIO props (SetAnimObjects, separate) and the model's load queue.
bool LoadIdle(UNvGame& G,int64 Id,const FNvSkeleton& Sk,FNvPlayer& P,int32& Section,FString* OutPath=nullptr)
{
    FNvRecord R; NvForms::FIdle I; FString E;
    if(!G.Reader || !G.Reader->ReadRecord(Id,R,E) || !NvForms::NvReadIdle(*G.Reader,R,I,E)) return false;
    P.Kf=NvLoadKf(*G.Reader,TEXT("meshes/")+I.Models[0].Path);
    if(OutPath) *OutPath=TEXT("meshes/")+I.Models[0].Path;
    if(!P.Kf || P.Kf->Seqs.IsEmpty()) return false;
    P.Seq=0; P.Bind(Sk);
    Section=I.GroupSection&0x3f; // src: TESIdleForm::GetFlagsMasked 005ff160.
    if(Section==20) Section=1; else if(Section==21) Section=4; // src: Animation_StartGroup 004949a0 folds these sections.
    return Section>=0 && Section<FNvPoser::Sections;
}
}

// port: 0x00497f20 Animation_SpecialIdleAuto + 0x00498290 SpecialIdlePlay part (the drawn side of a package / furniture / script idle): the special idle that is playing is freed at
//   once (SpecialIdleFree(false, true) 0x00498910: its section's sequence is dropped, no fade) and the new idle's group plays in the idle's own section (Animation_PlayGroup 0x00494740
//   -> Animation_StartGroup: with that section emptied it blends from the current pose). An idle that ends without a new one (CurrentIdle 0) is blended out (SpecialIdleFree(.., false)
//   -> Animation_BlendOut 0x004994f0) and the actor's Idle group runs. The seated base idle is an ordinary special idle here too (the logic side plays it: FurnitureBaseIdle).
//   Left out: the queued slot (LocalStateValue: an idle that waits while one is still starting), the replay delay list (IDLE field +0x3c), the AnimIdle sequence number (GetRandomValue).
bool ANvActor::PlaySpecialIdle(int64 Idle)
{
    UNvGame* G=Game.Get(); if(!G || !Skel || !bBuilt) return false;
    FNvPlayer P; int32 Section;
    if(!LoadIdle(*G,Idle,*Skel,P,Section,&CurrentFile)) return false;
    if(CurrentGroup==NvGSpecialIdle && CurrentSection>=0) Poser.L[CurrentSection]=FNvLayer();   // SpecialIdleFree(false, true): immediate
    Poser.Start(Section,P,NvBlendTime(nullptr,P.S(),DefaultBlend,AnimMult));
    CurrentSection=Section; CurrentGroup=NvGSpecialIdle;
    UE_LOG(LogTemp,Display,TEXT("NV_PACKAGE_RENDER actor=%08X idle=%08X file=%s section=%d"),uint32(RefId),uint32(Idle),*CurrentFile,Section);
    return true;
}
void ANvActor::SyncPackageIdle()
{
    UNvGame* G=Game.Get(); if(!G || !Skel || !bBuilt) return;
    const auto& S=G->Ref(RefId);
    if(PackageIdleSerial!=S.IdleSerial)
    {
        PackageIdleSerial=S.IdleSerial;
        SetAnimObjects(S.CurrentIdle); // the idle's props (ANIO): loaded with the idle, gone with it (animation.cpp 0x004965d0)
        const bool bWasIdle=CurrentGroup==NvGSpecialIdle && CurrentSection>=0;
        if(S.CurrentIdle && PlaySpecialIdle(S.CurrentIdle)) {}
        else if(!S.CurrentIdle)
        {
            if(bWasIdle && Poser.L[CurrentSection].Cur.Valid()) Poser.BlendOut(CurrentSection,NvBlendOutTime(Poser.L[CurrentSection].Cur.S(),DefaultBlend,AnimMult));
            CurrentGroup=NvGNone; StartGroup(NvGIdle,true);
        }
    }
    // the package walks the actor (FNvRefState::MoveVel): the mover tells the actor walk or run (SetMove).
    // port: 0x00895110 Actor_PickAnimations part: with no move flags the movement group is 0 (idle), whatever special idle plays (that one is in its own section);
    //   group 1 only for special actions 3 / 8 / 4 / 5 / 9 / 10 (not tracked here). (Was: a stop while an idle played kept the walk group: Doc walked on the spot.)
    if(!GameVel.Equals(S.MoveVel,0.01) || bRun!=S.bMoveRun) SetMove(S.MoveVel,S.bMoveRun);
    if(S.CurrentIdle && S.IdleClip && CurrentSection>=0)
    {
        auto& P=Poser.L[CurrentSection].Cur;
        if(P.Valid() && P.Kf==S.IdleClip) P.Elapsed=(NvIdleKeyTime(S)-P.S().Start)/FMath::Max(P.S().Freq,UE_SMALL_NUMBER);
        TickAnimObjects(NvIdleKeyTime(S)); // a prop node the idle's .kf moves
    }
}

// port: 0x0094ae40 PlayerCharacter_UpdateCamera part (first person): the camera position is the world translate of the 1st-person skeleton's Camera1st node (DAT_011e07d0, bound in
//   GenerateNiNode 0x0094e1d0) posed by the player's playing idle: any idle that moves Camera1st or a bone above it (a seat, a bed) moves the camera with it; with none it is
//   the rest Camera1st height (= NvPlayerNumbers eye height). The rotation: a script package's idle (the bed wake-up) gives Camera1st's own rotation; otherwise the player's look.
//   Left out: the rotation rule of the game (Camera1st world rotate x rotZ(-DAT_011e0770) unless 0x00933840; the look applied to the skeleton), the 1st / 3rd-person blend
//   (biped min blend value x setting 0x011cda28 toward Camera3rd), VATS and the third-person chase camera (NvPlayer.cpp PlaceEye).
bool NvApplyPackageCamera(ANvPlayer& Player)
{
    UNvGame* G=Player.Game(); if(!G || !G->Reader || !Player.Eye || Player.bHeld) return false;
    auto& S=G->Player();
    if(!S.IdleClip || !S.CurrentIdle) return false;
    const bool bScript=S.ScriptPackages.Num()>0;
    auto Sk=NvLoadSkeleton(*G->Reader,TEXT("meshes/characters/_1stperson/skeleton.nif"));
    const int32 Camera=Sk->BoneOf(TEXT("Camera1st")); if(Camera<0) return false;
    FNvPlayer P; P.Kf=S.IdleClip; P.Seq=0; P.Bind(*Sk);
    bool bMoves=false; for(int32 B=Camera;B>=0 && !bMoves;B=Sk->Bones[B].Parent) bMoves=P.Drives(B);
    if(!bMoves) return false;
    P.Elapsed=(NvIdleKeyTime(S)-P.S().Start)/FMath::Max(P.S().Freq,UE_SMALL_NUMBER);
    TArray<FNvBoneLocal> Pose; P.Sample(*Sk,Pose); TArray<FTransform> Model;
    for(int32 B=0;B<Pose.Num();++B) Model.Add(Sk->Bones[B].Parent>=0 ? NvBoneToUE(Pose[B])*Model[Sk->Bones[B].Parent] : NvBoneToUE(Pose[B]));
    // src: PlayerCharacter_UpdateCamera 0094ae40 uses animated Camera1st's world translation/rotation; GenerateNiNode 0094e1d0 binds that node.
    const FTransform WorldCamera=Model[Camera]*NvToUE(S.Pos,S.Rot,S.Scale);
    if(!bScript) { Player.Eye->SetWorldLocation(WorldCamera.GetLocation()); return true; }   // position only: the player keeps looking around
    Player.Eye->bUsePawnControlRotation=false;
    // The original heading faces +Y; after Y-mirroring that is UE -Y. UE cameras look along local +X.
    const FQuat CameraBasis(FVector::UpVector,-PI/2.0);
    Player.Eye->SetWorldLocationAndRotation(WorldCamera.GetLocation(),WorldCamera.GetRotation()*CameraBasis);
    Player.GetCharacterMovement()->StopMovementImmediately();
    Player.GetCharacterMovement()->SetMovementMode(MOVE_None); // UE actuator for the player's script-controlled package, Cmd_AddScriptPackage 0x005cc4f0.
    return true;
}

static FNvUnproven U_LookIKToggle(TEXT("Actors"), TEXT("look IK: the global per-frame toggle and the ragdoll-anim gate"), TEXT("searched: index, exe initializers: DoRagdollAnim 0x00c7d630 runs DoLookAtIK only when DAT_01267c4c and the ragdoll-anim flags (DAT_01267c28, +0x41) are on; their setting names / writers were not found; taken as on (NPCs head-track in the game)"));
// ================================================================ the look IK (head turn in game space; +Y = forward)
namespace
{
// Rotate BoneRotMS so FwdLS aims toward TargetMS (clamped within LimitAngle of LimitAxisMS),
// with a right-triangle parallax correction for EyeLS offset from the pivot. Returns true if inside cone.
bool LookAtSolve(const FVector& FwdLS, const FVector& EyeLS, const FVector& LimitAxisMS, double LimitAngle, const FVector& TargetMS, double Gain, const FVector& BonePosMS, FQuat& BoneRotMS)
{
    const FVector V = TargetMS - BonePosMS;
    const double Dist = V.Size();
    FVector Dir = V.GetSafeNormal();
    if (Dir.IsNearlyZero()) return true;

    bool bInside = true;
    if (FVector::DotProduct(Dir, LimitAxisMS) < FMath::Cos(LimitAngle))
    {
        const FVector ClampAxis = FVector::CrossProduct(LimitAxisMS, Dir).GetSafeNormal();
        if (!ClampAxis.IsNearlyZero()) Dir = FQuat(ClampAxis, LimitAngle).RotateVector(LimitAxisMS);
        bInside = false;
    }

    const FVector Fwd = BoneRotMS.RotateVector(FwdLS).GetSafeNormal();
    const FVector TurnAxis = FVector::CrossProduct(Fwd, Dir).GetSafeNormal();
    const double TurnAngle = FMath::Acos(FMath::Clamp(FVector::DotProduct(Dir, Fwd), -1.0, 1.0));
    FQuat Q = TurnAxis.IsNearlyZero() ? FQuat::Identity : FQuat(TurnAxis, TurnAngle * Gain);

    if (!EyeLS.IsNearlyZero() && Dist > 1e-6)
    {
        const FVector EyeMS = BoneRotMS.RotateVector(EyeLS);
        const double PerpLen = (EyeMS - Fwd * FVector::DotProduct(EyeMS, Fwd)).Size();
        if (PerpLen > 1e-6)
        {
            const double Corr = FMath::Asin(FMath::Clamp(PerpLen / Dist, 0.0, 1.0));
            const FVector CorrAxis = FVector::CrossProduct(Fwd, EyeMS).GetSafeNormal();
            if (!CorrAxis.IsNearlyZero()) Q = Q * FQuat(CorrAxis, -Corr);
        }
    }

    BoneRotMS = Q * BoneRotMS;
    BoneRotMS.Normalize();
    return bInside;
}

// Clamp Local rotation to turn at most Limit radians from Prev, updating both in place.
float LimitBoneRot(FQuat& Prev, FQuat& Local, double Limit)
{
    Prev.Normalize();
    Local.Normalize();
    double Angle = Prev.AngularDistance(Local);
    if (Angle <= 1e-6) return 0.f;

    if (Limit >= 0.0 && Angle > Limit)
    {
        Local = FQuat::Slerp(Prev, Local, Limit / Angle);
        Local.Normalize();
        Angle = Limit;
    }
    Prev = Local;
    return float(Angle);
}
FTransform BoneModel(const FNvSkeleton& Sk, const TArray<FNvBoneLocal>& P, int32 B, bool bRest)
{
    FTransform M = FTransform::Identity;
    for (int32 I = B; I >= 0; I = Sk.Bones[I].Parent)
    {
        const FTransform L = bRest ? FTransform(FQuat(Sk.Bones[I].Q), FVector(Sk.Bones[I].T), FVector(Sk.Bones[I].S)) : FTransform(FQuat(P[I].Q), FVector(P[I].T), FVector(P[I].S));
        M = M * L;
    }
    return M;
}
}

// Per-frame NPC head tracking: uses body part data (BPTD) head-tracking flag (0x20) and TrackingMaxAngle,
// actor look-IK flags, eye helper dead zones (fTrackDeadZoneXY / fTrackDeadZoneZ), and angular speed limits
// (fAngleMax / fAngleMaxEase / fEaseAngleShutOff). LookAtSolve / LimitBoneRot use Nukacola's own plain math.
void NvApplyLookIK(ANvActor& A, const FNvSkeleton& Sk, TArray<FNvBoneLocal>& Pose)
{
    UNvGame* G = A.Game.Get(); if (!G || !G->Reader || A.RefId == NvPlayerRef || Pose.Num() != Sk.Bones.Num()) return;
    ANvActor::FLookIK& L = A.LookIK;
    if (!L.bLoaded)
    {
        L.bLoaded = true;
        FNvRecord R; FString E; NvForms::FActor Base; int64 Bptd = 0x1D;                            // src: bgsbodypartdata.cpp:199 ms_pBodyPartData = form 0x1D
        if (G->Reader->ReadRecord(G->Ref(A.RefId).Base, R, E) && NvForms::NvReadActor(*G->Reader, R, Base, E) && Base.BodyPartData) Bptd = Base.BodyPartData;
        NvForms::FBodyPartData Bp;
        if (G->Reader->ReadRecord(Bptd, R, E) && NvForms::NvReadBodyPartData(*G->Reader, R, Bp, E))
        {
            for (const auto& P : Bp.Parts) if ((P.Flags & 0x20) && !P.Node.IsEmpty()) { L.Head = Sk.BoneOf(P.Node); L.Limit = float(FMath::DegreesToRadians(P.TrackingMaxAngle)); break; }   // BGSBodyPart_DoesHeadtracking, SetBoneMaxAngle(1, angle x deg->rad)
            L.bOn = L.Head >= 0;                                                      // InitRagdollController: a head-tracking part -> InitLookIK + SetLookIKEnable(1) (the RGDL LookIK byte is not the gate: U_LookIKToggle)
        }
        if (L.Head >= 0) L.Parent = Sk.Bones[L.Head].Parent;
        if (L.Head < 0 || L.Parent < 0) L.bOn = false;
        if (L.bOn)
        {
            L.FwdLS = BoneModel(Sk, Pose, L.Head, true).GetRotation().UnrotateVector(FVector(0, 1, 0)).GetSafeNormal();   // InitBoneParams: directionA (normalized)
            L.AxisLS = BoneModel(Sk, Pose, L.Parent, true).GetRotation().UnrotateVector(FVector(0, 1, 0));                // directionB
        }
    }
    const FNvRefState& S = G->Ref(A.RefId);
    if (!L.bOn) return;
    if (S.bLookIK && !S.bLookIKEaseOut) L.bRunning = true;                             // SetLookIKActive(1): +0xb3 = the data's LookIK and active
    if (!L.bRunning || !S.LookIKTarget) return;
    auto Gs = [G](const TCHAR* N, double D) { double V = D; if (!G->Script.GameSetting(N, V)) V = D; return V; };
    const double Deg = PI / 180.0, K = 6.9991255;                                      // Havok scale (NifFile.h)
    // the target's head (GetHeadPosition 0x008a2fa0: the head node's world position) in game world units
    FVector TargetW = G->Ref(S.LookIKTarget).Pos;
    if (const ANvActor* TA = Cast<ANvActor>(G->Ref(S.LookIKTarget).Actor.Get())) if (UPoseableMeshComponent* TL = TA->FindComponentByClass<UPoseableMeshComponent>()) if (TL->GetBoneIndex(TEXT("Bip01 Head")) != INDEX_NONE) TargetW = NvPosFromUE(TL->GetBoneLocationByName(TEXT("Bip01 Head"), EBoneSpaces::WorldSpace));
    if (S.LookIKTarget == NvPlayerRef) if (const APlayerController* PC = A.GetWorld() ? A.GetWorld()->GetFirstPlayerController() : nullptr) if (PC->PlayerCameraManager) TargetW = NvPosFromUE(PC->PlayerCameraManager->GetCameraLocation());
    // the actor's frame (model space): world = RotZ(-heading) x model x scale + position
    const double Sc = FMath::Max(double(S.Scale), 1e-3); const FQuat ToWorld(FVector::UpVector, -double(S.Rot.Z));
    FVector T = ToWorld.UnrotateVector(TargetW - S.Pos) / Sc;
    FTransform MH = BoneModel(Sk, Pose, L.Head, false); const FTransform MP = BoneModel(Sk, Pose, L.Parent, false);
    const FVector EyeLS(9.0, 6.0, 0.0);                                                // src: InitLookIK 0x00c7de60: exe data 0x01050c98 = 9.0, 0x01050c48 = 6.0 (the helper's bone 1)
    // AdjustCurrentTarget: behind (model +Y . direction under 0) -> 5 Havok units to the side of the eyes; then at most 5 Havok units from the eyes (DAT_011b05a8)
    const FVector EyeM = MH.TransformPosition(EyeLS);
    if (T.GetSafeNormal().Y < 0) T = EyeM + FVector(T.X < 0 ? -5.0 * K : 5.0 * K, 0, 0);
    { const FVector D = T - EyeM; if (D.Size() > 5.0 * K) T = EyeM + D.GetSafeNormal() * 5.0 * K; }
    const bool bEase = S.bLookIKEaseOut;
    if (L.bChanged || L.bForce)                                                        // DoLookAtIK: changed or not enabled (+0x190 is set for NPCs) -> forceChanged, BoneTrack(1)
    {
        L.bForce = true;
        const FVector AxisMS = MP.GetRotation().RotateVector(L.AxisLS).GetSafeNormal();
        const FQuat Saved = FQuat(Pose[L.Head].Q);
        if (L.PrevHead.Equals(FQuat::Identity, 1e-6)) L.PrevHead = Saved;              // the previous rotation unset (identity after SetLookIKActive(0)) -> the animation's
        FQuat Rot = MH.GetRotation();
        LookAtSolve(L.FwdLS, EyeLS, AxisMS, L.Limit, T, 1.0, MH.GetLocation(), Rot);
        FQuat Local = MP.GetRotation().Inverse() * Rot; Local.Normalize();
        float Angle = 0.f;
        if (L.bHeadInit) Angle = LimitBoneRot(L.PrevHead, Local, (bEase ? NvIniNumber(TEXT("LookIK"), TEXT("fAngleMaxEase"), 1.0) : NvIniNumber(TEXT("LookIK"), TEXT("fAngleMax"), 3.5)) * Deg);   // src: exe initializers 0x01267d2c fAngleMaxEase:LookIK (1.0) / 0x01267d20 fAngleMax:LookIK (3.5)
        Pose[L.Head].Q = FQuat4f(Local);
        L.bHeadInit = true;
        if (bEase && Angle < NvIniNumber(TEXT("LookIK"), TEXT("fEaseAngleShutOff"), 0.5) * Deg)   // src: exe initializer 0x01267d38 fEaseAngleShutOff:LookIK (0.5)
        { L.PrevHead = FQuat::Identity; L.bRunning = false; L.bForce = false; L.bChanged = false; L.bHeadInit = false; return; }
        MH = BoneModel(Sk, Pose, L.Head, false);
    }
    // the eye helper (slot 0, BoneTrack(0) with the actor x head transform): its bone 1 (the eye point) aims model +Y at the target within its own cone
    const FVector TH = MH.InverseTransformPosition(T);
    FQuat EyeRot = FQuat::Identity;
    const bool bInside = LookAtSolve(FVector(0, 1, 0), FVector::ZeroVector, FVector(0, 1, 0), Gs(TEXT("fTrackEyeZ"), 20.0) * Deg, TH, 1.0, EyeLS, EyeRot);   // src: GMST object 0x011d58f4 fTrackEyeZ (20.0): SetBoneMaxAngle(0, ...) in UpdateActorFaceGen 0x00607420
    if (L.bEyeInit) { FQuat E2 = EyeRot; LimitBoneRot(L.PrevEye, E2, NvIniNumber(TEXT("LookIK"), TEXT("fAngleMax"), 3.5) * Deg); EyeRot = E2; } else { L.PrevEye = EyeRot; L.bEyeInit = true; }
    L.bChanged = !bInside || L.bForce;
    const FVector F = EyeRot.RotateVector(FVector(0, 1, 0));
    const double First = FMath::Asin(FMath::Clamp(FVector::DotProduct(F, FVector(0, 0, -1)), -1.0, 1.0)), Second = FMath::Asin(FMath::Clamp(F.X, -1.0, 1.0));   // P103Angle = pi/2 - acos
    if (FMath::Abs(Second) > Gs(TEXT("fTrackDeadZoneZ"), 10.0) * Deg) L.bChanged = true;       // +0x138 = fTrackDeadZoneZ (GMST object 0x011d5974, 10.0)
    if (FMath::Abs(First) > Gs(TEXT("fTrackDeadZoneXY"), 20.0) * Deg) L.bChanged = true;      // +0x134 = fTrackDeadZoneXY (GMST object 0x011d58a0, 20.0)
}
