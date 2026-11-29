#include "NvGame.h"
#include "NvForms.h"
#include "NvActors.h"
#include "NvConditions.h"
#include "NvPackages.h"
#include "NvSound.h"
#include "NvDialogue.h"
#include "NvWorld.h"
#include "NvPlayer.h"
#include "NvCharGen.h"
#include "NvIntro.h"
#include "Engine/World.h"
#include "Camera/CameraComponent.h"
#include "GameFramework/PlayerController.h"
#include "Misc/CommandLine.h"
#include "Misc/Paths.h"
#include "Misc/FileHelper.h"
#include "UnrealClient.h"
#include "Engine/GameInstance.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
bool IntroEvidence(UNvGameReader& Reader, const FString&, FString& Report)
{
    FString Error;
    auto Name = [&](int64 Id) { FNvRecord R; FString E; return Reader.ReadRecord(Id, R, E) ? R.EditorId : FString(TEXT("missing")); };
    auto Dump = [&](const FNvRecord& R)
    {
        Report += FString::Printf(TEXT("\n%s %08X %s name=%s\n"), *R.Signature, uint32(R.FormId), *R.EditorId, *R.Name);
        for (const FNvField& F : R.Fields)
        {
            if (F.Signature == TEXT("MODL") || F.Signature == TEXT("SCTX"))
                Report += F.Signature + TEXT(" ") + NvRead::Cp1252(F.Bytes.GetData(), F.Bytes.Num()) + TEXT("\n");
            else
            {
                FString Hex; for (uint8 B : F.Bytes) Hex += FString::Printf(TEXT("%02X"), B);
                Report += FString::Printf(TEXT("%s [%d] %s\n"), *F.Signature, F.Bytes.Num(), *Hex.Left(512));
            }
        }
    };
    TSet<int64> Idles;
    TSet<int64> Packages, Targets;
    {
        FNvRecord R; NvForms::FActor A;
        if (Reader.ReadRecord(0x00104C0C, R, Error) && NvForms::NvReadActor(Reader, R, A, Error)) for (int64 P : A.Packages) Packages.Add(P);
    }
    for (int64 Id : Reader.ListRecords(TEXT("PACK")))
    {
        FNvRecord R; if (!Reader.ReadRecord(Id, R, Error) || (!R.EditorId.Contains(TEXT("VCG01")) && !Packages.Contains(Id))) continue;
        Dump(R); NvForms::FPackage P;
        if (!NvForms::NvReadPackage(Reader, R, P, Error)) return false;
        Report += FString::Printf(TEXT("decoded type=%u flags=%08X behavior=%04X typeflags=%04X\n"), P.PackageType, P.GeneralFlags, P.BehaviorFlags, P.TypeFlags);
        for (const auto& L : P.Location1) { Report += FString::Printf(TEXT("location1 type=%d value=%08X %s radius=%d\n"), L.Type, L.Value, *Name(L.Value), L.Radius); if (L.Type == 0) Targets.Add(L.Value); }
        for (const auto& C : NvReadConditions(Reader, R)) Report += FString::Printf(TEXT("condition %s p1=%08X p2=%08X op=%d value=%g runon=%u ref=%08X\n"), *C.Name(), C.Param1Raw, C.Param2Raw, int(C.Op), C.Value, C.RunOnRaw, uint32(C.RefId));
        for (const auto& T : P.Target1) Report += FString::Printf(TEXT("target1 type=%d value=%08X %s count=%d\n"), T.Type, T.Value, *Name(T.Value), T.CountOrDistance);
        for (int64 I : P.IdleAnims) Idles.Add(I);
        for (const auto* E : { &P.OnBegin, &P.OnEnd, &P.OnChange }) if (E->Idle) Idles.Add(E->Idle);
    }
    for (int64 Id : Targets)
    {
        FNvRecord R; if (!Reader.ReadRecord(Id, R, Error)) continue;
        Dump(R); NvForms::FRef Ref;
        if (NvForms::NvReadRef(Reader, R, Ref, Error))
        {
            FNvRecord Base; if (Reader.ReadRecord(Ref.Base, Base, Error))
            {
                Dump(Base); NvForms::FWorldObject O;
                if (NvForms::NvReadWorldObject(Reader, Base, O, Error) && !O.Models[0].Path.IsEmpty())
                {
                    TArray<uint8> B; FNif N;
                    if (Reader.ReadAsset(TEXT("meshes/") + O.Models[0].Path, B, Error) && N.Parse(B, Error))
                        for (const auto& M : N.Markers) Report += FString::Printf(TEXT("FURN marker number=%u at=%s headingRaw=%u heading=%g\n"), M.Number, *M.At.ToString(), M.OrientRaw, M.Heading);
                }
            }
        }
    }
    for (int64 Id : Reader.ListRecords(TEXT("IDLE")))
    {
        FNvRecord R; if (!Reader.ReadRecord(Id, R, Error)) continue;
        if (R.EditorId.Contains(TEXT("VCG01")) || Idles.Contains(Id) || R.EditorId.Contains(TEXT("Sit")) || R.EditorId.Contains(TEXT("Chair")))
        {
            Dump(R); NvForms::FIdle I;
            for (const auto& C : NvReadConditions(Reader, R)) Report += FString::Printf(TEXT("condition %s p1=%08X p2=%08X op=%d value=%g runon=%u ref=%08X\n"), *C.Name(), C.Param1Raw, C.Param2Raw, int(C.Op), C.Value, C.RunOnRaw, uint32(C.RefId));
            if (NvForms::NvReadIdle(Reader, R, I, Error) && !I.Models[0].Path.IsEmpty())
            {
                FString E; auto Kf = NvLoadKf(Reader, TEXT("meshes/") + I.Models[0].Path, &E);
                if (Kf) for (const FKfSeq& S : Kf->Seqs)
                {
                    Report += FString::Printf(TEXT("KF seq=%s length=%g cycle=%u root=%s\n"), *S.Name, S.Length(), S.Cycle, *S.AccumRoot);
                    for (const FKfTrack& T : S.Tracks) if (T.Node.Contains(TEXT("Camera")) || T.Node.Contains(TEXT("Bip01"))) Report += TEXT("track ") + T.Node + TEXT("\n");
                    for (const auto& Key : S.Keys) Report += FString::Printf(TEXT("key %g %s\n"), Key.Time, *Key.Text);
                    if (R.EditorId.Contains(TEXT("VCG01Player")))
                    {
                        auto Sk = NvLoadSkeleton(Reader, TEXT("meshes/characters/_1stperson/skeleton.nif"));
                        const int32 Cam = Sk->BoneOf(TEXT("Camera1st"));
                        Report += FString::Printf(TEXT("firstperson skeleton bones=%d cameraIndex=%d\n"), Sk->Bones.Num(), Cam);
                        if (Cam >= 0) for (float Time : {0.f, 3.f, S.Length()})
                        {
                            FNvPlayer Pl; Pl.Kf = Kf; Pl.Seq = 0; Pl.Elapsed = Time; Pl.Bind(*Sk);
                            TArray<FNvBoneLocal> Pose; Pl.Sample(*Sk, Pose); TArray<FTransform> Cs;
                            for (int32 B=0; B<Pose.Num(); ++B) Cs.Add(Sk->Bones[B].Parent >=0 ? NvBoneToUE(Pose[B]) * Cs[Sk->Bones[B].Parent] : NvBoneToUE(Pose[B]));
                            Report += FString::Printf(TEXT("camera sample t=%g locCm=%s rotUE=%s rest=%s\n"), Time, *Cs[Cam].GetLocation().ToString(), *Cs[Cam].Rotator().ToString(), *Sk->ModelUE[Cam].GetLocation().ToString());
                        }
                    }
                }
                else Report += TEXT("KF error ") + E + TEXT("\n");
            }
        }
    }
    for (const TCHAR* Sig : { TEXT("NPC_"), TEXT("SCPT"), TEXT("REFR"), TEXT("ACHR") })
        for (int64 Id : Reader.ListRecords(Sig))
        {
            FNvRecord R; if (!Reader.ReadRecord(Id, R, Error)) continue;
            if ((R.EditorId.Contains(TEXT("DocMitchell")) && R.Signature != TEXT("SCPT")) ||
                R.EditorId == TEXT("VCG01Script") || R.EditorId == TEXT("VCG01SCRIPT") ||
                R.EditorId.Contains(TEXT("VCG01Player")) || R.EditorId.Contains(TEXT("VCG01Doc"))) Dump(R);
        }
    // ---- the result scripts on the VCG01 dialogue lines (begin / end), and CGTutorial's stage scripts
    Report += TEXT("\nVCG01 dialogue line scripts:\n");
    for (int64 Id : Reader.ListRecords(TEXT("INFO")))
    {
        FNvRecord R; NvForms::FInfo I; if (!Reader.ReadRecord(Id, R, Error) || !NvForms::NvReadInfo(Reader, R, I, Error) || I.Quest != 0x00104C1C) continue;
        auto Text = [](const TArray<FNvField>& Fs) { FString S; for (const FNvField& F : Fs) if (F.Signature == TEXT("SCTX")) S += NvRead::Cp1252(F.Bytes.GetData(), F.Bytes.Num()).Replace(TEXT("\r\n"), TEXT(" / ")).Replace(TEXT("\n"), TEXT(" / ")); return S; };
        const FString B = Text(I.ScriptBegin), E = Text(I.ScriptEnd);
        FString Cs; for (const auto& C : NvReadConditions(Reader, R)) Cs += C.Name() + TEXT(" ");
        if (B.IsEmpty() && E.IsEmpty() && Cs.IsEmpty()) continue;
        Report += FString::Printf(TEXT("INFO %08X topic %08X %s | begin: %s | end: %s | conditions: %s\n"), uint32(Id), uint32(R.TopicId), *Name(R.TopicId), *B, *E, *Cs);
    }
    {
        FNvRecord R; NvForms::FQuest Q;
        for (const TCHAR* Ed : { TEXT("CGTutorial") }) for (int64 Id : Reader.ListRecords(TEXT("QUST")))
            if (Reader.ReadRecord(Id, R, Error) && R.EditorId == Ed && NvForms::NvReadQuest(Reader, R, Q, Error))
                for (const auto& S : Q.Stages) for (const auto& En : S.Entries) for (const FNvField& F : En.Script) if (F.Signature == TEXT("SCTX"))
                    Report += FString::Printf(TEXT("%s stage %d: %s\n"), Ed, S.Index, *NvRead::Cp1252(F.Bytes.GetData(), F.Bytes.Num()).Replace(TEXT("\r\n"), TEXT(" / ")));
    }
    Report += TEXT("\nNatural startup only (no SetQuestStage calls):\n");
    TStrongObjectPtr<UGameInstance> GI(NewObject<UGameInstance>());
    TStrongObjectPtr<UNvGame> Obj(NewObject<UNvGame>(GI.Get())); UNvGame& G = *Obj; G.Reader = &Reader;
    if (!G.StartNewGame(Error)) { Report += Error; return false; }
    for (int F=0; F<600; ++F) G.Advance(1.f/60.f);
    for (int64 Id : { NvPlayerRef, int64(0x00104C0F) })
    {
        FNvRefState& S = G.Ref(Id);
        Report += FString::Printf(TEXT("actor=%08X base=%08X pos=%s rot=%s\n"), uint32(Id), uint32(S.Base), *S.Pos.ToString(), *S.Rot.ToString());
        for (int64 P : S.ScriptPackages) Report += FString::Printf(TEXT("scriptpackage=%08X %s\n"), uint32(P), *Name(P));
    }
    return true;
}
static FNvCheck Check(TEXT("IntroEvidence"), &IntroEvidence);
bool IntroPosture(UNvGameReader& Reader,const FString&,FString& Report)
{
    NvSoundUseReader(Reader); // same voice-duration provider used by live dialogue; do not invent SayToDone timing.
    TStrongObjectPtr<UGameInstance> GI(NewObject<UGameInstance>());
    TStrongObjectPtr<UNvGame> Obj(NewObject<UNvGame>(GI.Get())); auto& G=*Obj; G.Reader=&Reader;
    FString Error; if(!G.StartNewGame(Error)) { Report=Error; return false; }
    G.SetActiveRefs(TSet<int64>{0x00104C0F});
    bool bPlayerCamera=false,bPlayerBedsit=false,bDocSeated=false,bChairBlend=false;
    {
        auto Body=NvLoadSkeleton(Reader,TEXT("meshes/characters/_male/skeleton.nif"));
        FNvPlayer Chair; Chair.Kf=NvLoadKf(Reader,TEXT("meshes/characters/_male/IdleAnims/DynamicIdle_ChairSit.kf")); Chair.Seq=0; Chair.Bind(*Body);
        FNvPoser Poser; Poser.Start(0,Chair,0); TArray<FNvBoneLocal> Direct,Blended; Chair.Sample(*Body,Direct); Poser.Eval(*Body,Blended);
        const int32 Root=Body->BoneOf(Chair.S().AccumRoot);
        bChairBlend=Root>=0 && Direct[Root].T.Equals(Blended[Root].T,0.001f);
        Report+=FString::Printf(TEXT("actual chair KF root: direct=%s blended=%s consistent=%d\n"),Root>=0?*Direct[Root].T.ToString():TEXT("missing"),Root>=0?*Blended[Root].T.ToString():TEXT("missing"),bChairBlend);
    }
    auto Sk=NvLoadSkeleton(Reader,TEXT("meshes/characters/_1stperson/skeleton.nif"));
    const int32 Camera=Sk->BoneOf(TEXT("Camera1st"));
    Report+=TEXT("Natural startup: StartNewGame + loaded Doc reference + elapsed frames. No forced quest stages, packages, furniture or idles; the only player move is OK on a message box.\n");
    G.OnSay.AddLambda([&](int64 Who,int64 Info,const FString&) { const FString Path=NvVoicePath(Reader,Info,1,G.Ref(Who).Base); Report+=FString::Printf(TEXT("SAY actor=%08X INFO=%08X path=%s seconds=%g\n"),uint32(Who),uint32(Info),*Path,NvVoiceSeconds?NvVoiceSeconds(Path):0.f); });
    for(int32 Frame=0;Frame<2400;++Frame)
    {
        G.Advance(1.f/60.f);
        {   // the player's only move: a message box (the pre-order pack notes are MESG boxes, Cmd_ShowMessage_Execute 0x005b4630) waits for a click; the check clicks its first shown button
            FNvCharScreen& Box=NvChar::Screen(G);
            if(Box.Code==NvCharCode::Message)
            {
                const int32 B=FMath::Max(0,Box.Buttons.IndexOfByPredicate([](const FString& S){ return !S.IsEmpty(); }));
                Report+=FString::Printf(TEXT("t=%.2f the check clicks '%s' on message box '%s'\n"),Frame/60.f,Box.Buttons.IsValidIndex(B)?*Box.Buttons[B]:TEXT(""),*Box.Text.Left(60));
                NvChar::MessagePick(G,B);
            }
        }
        const auto& P=G.Player(); const auto& D=G.Ref(0x00104C0F);
        bPlayerBedsit|=P.CurrentIdle==0x001055C1; // actual bed-sitting idle, reached by original dialogue-end/stage scripts only.
        bDocSeated|=D.FurnitureRef!=0 && D.SitSleepState==4 && D.FurnitureBaseIdle==0x00003BCB; // actual ChairDynamicIdle record selected by marker14 and sitting conditions.
        if(P.IdleClip && !P.IdleClip->Seqs.IsEmpty() && Camera>=0)
        {
            FNvPlayer Pl; Pl.Kf=P.IdleClip; Pl.Seq=0; Pl.Bind(*Sk); bPlayerCamera|=Pl.Drives(Camera);
        }
        if(Frame%300==0)
        {
            Report+=FString::Printf(TEXT("t=%.2f stage=%d playerPkg=%08X idle=%08X key=%g DocPkg=%08X furniture=%08X marker=%d sit=%d idle=%08X baseIdle=%08X pos=%s\n"),Frame/60.f,G.Script.Quest(0x00104C1C).CurrentStage,uint32(P.CurrentPackage),uint32(P.CurrentIdle),NvIdleKeyTime(P),uint32(D.CurrentPackage),uint32(D.FurnitureRef),D.FurnitureMarker,D.SitSleepState,uint32(D.CurrentIdle),uint32(D.FurnitureBaseIdle),*D.Pos.ToString());
            if(P.IdleClip && P.IdleClip->Seqs.Num()) Report+=FString::Printf(TEXT("   player idle kf: %s (cycle %d, %g..%g), sit %d furniture %08X\n"),*P.IdleClip->Seqs[0].Name,int32(P.IdleClip->Seqs[0].Cycle),P.IdleClip->Seqs[0].Start,P.IdleClip->Seqs[0].Stop,P.SitSleepState,uint32(P.FurnitureRef));
            if(D.IdleClip && D.IdleClip->Seqs.Num()) Report+=FString::Printf(TEXT("   Doc idle: cycle %d loops %d key %g of %g..%g finished %d\n"),int32(D.IdleClip->Seqs[0].Cycle),D.IdleLoops,NvIdleKeyTime(D),D.IdleClip->Seqs[0].Start,D.IdleClip->Seqs[0].Stop,NvIdleFinished(D)?1:0);
        }
    }
    Report+=FString::Printf(TEXT("player camera animation=%d player reached bed-sitting=%d Doc reached correct chair idle=%d\n"),bPlayerCamera,bPlayerBedsit,bDocSeated);
    {   // the tag-skills tutorial: message 14 (MESG 0x176) qualifies (flag 2), the tutorial manager opens it after 500 ms on menu 1048, the Tutorial Menu XML has tile ids 0..7
        const bool bQueued=NvTutorialShowMessage(G,14,1048,500);
        G.MenuModeCode=1048; for(int32 I=0;I<40 && !G.TutorialToOpen;++I) NvTickTutorials(G,1.f/60.f);
        const int64 Open=G.TutorialToOpen; G.TutorialToOpen=0; G.MenuModeCode=0;
        FNvHud H; FString E; int32 Ids=0;
        if(H.Load(Reader,1280.f,720.f,E,TEXT("menus/tutorial_menu.xml")) && H.MenuTile())
        {
            TFunction<bool(FNvTile*,int32)> Has=[&](FNvTile* T,int32 Id)->bool { if(T->Find(NvT::Id) && int32(T->GetFloat(NvT::Id))==Id) return true; for(FNvTile* C:T->Children) if(Has(C,Id)) return true; return false; };
            for(int32 Id=0;Id<8;++Id) Ids+=Has(H.MenuTile(),Id)?1:0;
        }
        Report+=FString::Printf(TEXT("tutorial: message 14 queued=%d, opened %08X after %.2f s on menu 1048, tutorial_menu.xml tile ids found %d of 8%s\n"),bQueued,uint32(Open),G.SessionMs/1000.0,Ids,E.IsEmpty()?TEXT(""):*(TEXT(" (")+E+TEXT(")")));
    }
    {   // the look IK's data (NvApplyLookIK): the default body part data 0x1D, its head-tracking part (flags 0x20), the ragdoll's LookIK byte
        FNvRecord R; FString E; NvForms::FBodyPartData Bp; FString Node; float Angle=0; int32 LookIK=-1;
        if(Reader.ReadRecord(0x1D,R,E) && NvForms::NvReadBodyPartData(Reader,R,Bp,E))
        {
            for(const auto& P:Bp.Parts) if((P.Flags&0x20) && !P.Node.IsEmpty()) { Node=P.Node; Angle=P.TrackingMaxAngle; break; }
            FNvRecord Rg; if(Bp.Ragdoll && Reader.ReadRecord(Bp.Ragdoll,Rg,E)) for(const FNvField& F:Rg.Fields) if(F.Signature==TEXT("DATA") && F.Bytes.Num()>10) LookIK=F.Bytes[10];
        }
        Report+=FString::Printf(TEXT("look IK data: body part data 0x1D head-tracking part '%s', tracking max angle %.1f deg, ragdoll %08X LookIK=%d\n"),*Node,Angle,uint32(Bp.Ragdoll),LookIK);
    }
    {   // where the player stands vs the beds of the cell (the object bounds OBND of each bed base, in the reference's frame): item 3, the player inside the bed
        const FNvRefState& P=G.Player();
        for(int64 Id:G.CellRefs(P.Cell))
        {
            const FNvRefState& R=G.Ref(Id); FNvRecord B; FString E;
            if(!R.Base || !Reader.ReadRecord(R.Base,B,E)) continue;
            FString Model; TArray<int16> Ob;
            for(const FNvField& F:B.Fields)
            {
                if(F.Signature==TEXT("MODL")) Model=FString(ANSI_TO_TCHAR(reinterpret_cast<const ANSICHAR*>(F.Bytes.GetData())));
                if(F.Signature==TEXT("OBND") && F.Bytes.Num()>=12) for(int32 I=0;I<6;++I) Ob.Add(int16(F.Bytes[I*2]|(F.Bytes[I*2+1]<<8)));
            }
            if(!Model.Contains(TEXT("bed"),ESearchCase::IgnoreCase) || FVector::Dist2D(R.Pos,P.Pos)>300) continue;
            const FVector L=FRotator(0,-FMath::RadiansToDegrees(R.Rot.Z),0).RotateVector(P.Pos-R.Pos);   // the player in the bed's frame (heading about z)
            Report+=FString::Printf(TEXT("bed %08X %s %s at %s rot z %.2f, bounds (%d,%d,%d)-(%d,%d,%d); player %s = %s in its frame\n"),uint32(Id),*R.BaseSig,*Model,*R.Pos.ToString(),R.Rot.Z,
                Ob.Num()?Ob[0]:0,Ob.Num()?Ob[1]:0,Ob.Num()?Ob[2]:0,Ob.Num()?Ob[3]:0,Ob.Num()?Ob[4]:0,Ob.Num()?Ob[5]:0,*P.Pos.ToString(),*L.ToString());
        }
    }
    Report+=FString::Printf(TEXT("VM errors=%d; unimplemented and partial behaviour remains explicit.\n"),G.RunLog.Errors.Num());
    if(G.Script.Quest(0x00104C1C).CurrentStage==3)
    {
        const int64 Topic=G.FormByEditorId(TEXT("DIAL"),TEXT("VCG01Intro"));
        for(int64 Id:Reader.ListRecords(TEXT("INFO")))
        {
            FNvRecord R; if(!Reader.ReadRecord(Id,R,Error) || R.TopicId!=Topic) continue;
            auto Ctx=NvLiveCondContext(G,0x00104C0F,NvPlayerRef); auto Cs=NvReadConditions(Reader,R);
            const auto Result=NvEvaluateConditions(Cs,Ctx);
            Report+=FString::Printf(TEXT("INFO=%08X result=%d\n"),uint32(Id),int(Result.Result));
            for(const auto& C:Cs) { double V=0; FString Unknown; auto T=NvEvaluateCondition(C,Ctx,&V,&Unknown); Report+=FString::Printf(TEXT("  %s p1=%08X p2=%08X compare=%g actual=%g result=%d unknown=%s\n"),*C.Name(),C.Param1Raw,C.Param2Raw,C.Value,V,int(T),*Unknown); }
        }
    }
    return bPlayerCamera && bPlayerBedsit && bDocSeated && bChairBlend;
}
static FNvCheck PostureCheck(TEXT("IntroPosture"),&IntroPosture);

struct FPostureRuntime : FNvWorldPart
{
    bool Enabled=false; int32 Shot=0; float Seconds=0; FString Report,Directory;
    void Begin(ANvWorld&) override
    {
        Enabled=FParse::Param(FCommandLine::Get(),TEXT("NvIntroPostureTest"));
        Directory=FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("Screenshots"),TEXT("IntroPosture-")+FDateTime::UtcNow().ToString(TEXT("%Y%m%d-%H%M%S")));
        Report=TEXT("Live startup observation only. No quest stages, packages, furniture, idles, camera transforms or player choices injected.\n");
    }
    void Tick(ANvWorld& W,float Dt) override
    {
        if(!Enabled || Shot>=4 || !W.IsAreaReady()) return;
        Seconds+=Dt; const float Times[]={3.f,9.f,16.f,30.f}; if(Seconds<Times[Shot]) return;
        UWorld* World=W.GetWorld(); if(!World || !World->GetGameInstance()) return;
        auto* G=World->GetGameInstance()->GetSubsystem<UNvGame>(); auto* PC=World->GetFirstPlayerController();
        auto* P=PC?Cast<ANvPlayer>(PC->GetPawn()):nullptr; if(!G || !P) return;
        const auto& S=G->Player(); const auto& D=G->Ref(0x00104C0F);
        const ANvActor* Doc=Cast<ANvActor>(D.Actor.Get());
        const FString Line=FString::Printf(TEXT("t=%g stage=%d playerIdle=%08X playerKey=%g animatedCamera=%d cameraWorld=%s eyeHeightUnits=%g DocFurniture=%08X marker=%d DocSit=%d actualRenderClip=%s"),Seconds,G->Script.Quest(0x00104C1C).CurrentStage,uint32(S.CurrentIdle),NvIdleKeyTime(S),!P->Eye->bUsePawnControlRotation,*P->Eye->GetComponentLocation().ToString(),(P->Eye->GetComponentLocation().Z-NvPosToUE(S.Pos).Z)/NvUnitCm,uint32(D.FurnitureRef),D.FurnitureMarker,D.SitSleepState,Doc?*Doc->CurrentFile:TEXT("no actor"));
        Report+=Line+TEXT("\n"); UE_LOG(LogTemp,Display,TEXT("NV_INTRO_POSTURE %s"),*Line);
        FScreenshotRequest::RequestScreenshot(FPaths::Combine(Directory,FString::Printf(TEXT("%02d.png"),Shot)),true,false);
        ++Shot;
        FFileHelper::SaveStringToFile(Report,*(FPaths::ProjectSavedDir()/TEXT("nv-intro-posture-runtime.txt")));
    }
};
static FNvWorldPartReg Runtime([]()->TUniquePtr<FNvWorldPart>{return MakeUnique<FPostureRuntime>();});
}
