#include "NvActors.h"
#include "Components/SkinnedMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Animation/MorphTarget.h"
#include "Misc/CommandLine.h"
#include "UnrealClient.h"

void ANvActor::StartLip(const FString& VoicePath)
{
    SpeechLip.Frames.Reset(); SpeechLipTime=0;
    auto* G=Game.Get(); if(!G || !G->Reader) return;
    TArray<uint8> B; FString E; const FString Path=FPaths::ChangeExtension(VoicePath,TEXT("lip"));
    if(!G->Reader->ReadAsset(Path,B,E) || !SpeechLip.Parse(B,E)) { UE_LOG(LogTemp,Warning,TEXT("NV_LIP unavailable actor=%08X path=%s error=%s"),uint32(RefId),*Path,*E); return; }
    UE_LOG(LogTemp,Display,TEXT("NV_LIP start actor=%08X frames=%d path=%s"),uint32(RefId),SpeechLip.Frames.Num(),*Path);
}
void ANvActor::TickLip(float Dt)
{
    if(SpeechLip.Frames.IsEmpty()) return;
    SpeechLipTime+=Dt; TArray<float> Values; SpeechLip.Sample(SpeechLipTime,Values);
    int32 Applied=0; float Peak=0;
    for(USkinnedMeshComponent* C:PartComps) if(C && C->GetSkinnedAsset())
    {
        // UE presentation adapter: poseable lead and skeletal followers both consume these public render arrays.
        USkeletalMesh* Mesh=Cast<USkeletalMesh>(C->GetSkinnedAsset()); if(!Mesh) continue;
        C->ActiveMorphTargets.Reset(); C->MorphTargetWeights.Init(0.f,Mesh->GetMorphTargets().Num());
        for(int32 I=0;I<30;++I) // final three channels are head angles, not vertex morphs; scaling remains explicitly unported.
        {
            if(UMorphTarget* Morph=C->FindMorphTarget(FName(NvFaceChannel(I))))
            {
                const int32 Index=Mesh->GetMorphTargets().IndexOfByKey(Morph);
                if(Index>=0) { C->MorphTargetWeights[Index]=Values[I]; C->ActiveMorphTargets.Add(Morph,Index); ++Applied; Peak=FMath::Max(Peak,Values[I]); }
            }
        }
        C->MarkRenderDynamicDataDirty();
    }
    if(SpeechLipTime-Dt<=0) UE_LOG(LogTemp,Display,TEXT("NV_LIP render actor=%08X matchedMorphs=%d firstPeak=%g"),uint32(RefId),Applied,Peak);
    // Passive live-test capture only: observes real speech; never starts a line or changes its weights/timing.
    if(FParse::Param(FCommandLine::Get(),TEXT("NvSpeechTest")))
    {
        static int32 Shots=0; static float Last=0;
        if(Shots<8 && SpeechLipTime>Last+0.4f && Peak>0.05f)
        {
            Last=SpeechLipTime; UE_LOG(LogTemp,Display,TEXT("NV_LIP observed actor=%08X elapsed=%g peak=%g morphs=%d"),uint32(RefId),SpeechLipTime,Peak,Applied);
            FScreenshotRequest::RequestScreenshot(FPaths::ProjectSavedDir()/TEXT("Screenshots/SpeechTest")/FString::Printf(TEXT("%02d.png"),Shots++),true,false);
        }
    }
    if(SpeechLipTime>=SpeechLip.Frames.Num()*0.033333335f) SpeechLip.Frames.Reset(); // src: 0x004d5930 frame interval; Sample has submitted zero weights.
}
