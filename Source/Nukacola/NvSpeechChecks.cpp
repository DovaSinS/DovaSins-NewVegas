#include "NewVegasReader.h"
#include "NvActors.h"
#include "NvFace.h"
#include "NvSound.h"
#include "NvPlayer.h"
#include "NvForms.h"
#include "NvWorld.h"
#include "StaticMeshAttributes.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace {
bool SpeechEvidence(UNvGameReader& R,const FString&,FString& Report)
{
    FString E; const FString Dir=FPaths::ProjectSavedDir()/TEXT("SpeechEvidence"); IFileManager::Get().MakeDirectory(*Dir,true);
    for(const TCHAR* Path:{TEXT("menus/dialog/texteditmenu.xml"),TEXT("sound/voice/falloutnv.esm/maleuniquedocmitchell/vcg01_vcg01intro_00104bee_1.lip")})
    {
        TArray<uint8> B; if(R.ReadAsset(Path,B,E)) { FFileHelper::SaveArrayToFile(B,*(Dir/FPaths::GetCleanFilename(Path))); Report+=FString::Printf(TEXT("%s bytes=%d\n"),Path,B.Num()); } else Report+=E+TEXT("\n");
    }
    for(const FString& P:R.ListAssets(TEXT("menus"))) if(P.Contains(TEXT("name")) || P.Contains(TEXT("textedit"))) Report+=P+TEXT("\n");
    FNvLook Look; if(NvBuildLook(R,0x00104C0C,nullptr,nullptr,Look,E,1,nullptr,nullptr))
    for(const auto& Part:Look.Parts)
    {
        Report+=TEXT("part ")+Part.Model+TEXT("\n");
        FString Tri=FPaths::ChangeExtension(Part.Model,TEXT("tri")); TArray<uint8> B;
        if(R.ReadAsset(Tri,B,E)) { FFileHelper::SaveArrayToFile(B,*(Dir/FPaths::GetCleanFilename(Tri))); Report+=FString::Printf(TEXT("TRI %s bytes=%d\n"),*Tri,B.Num()); }
    }
    return true;
}
static FNvCheck EvidenceCheck(TEXT("SpeechEvidence"),&SpeechEvidence);
bool Speech(UNvGameReader& R,const FString&,FString& Report)
{
    FString E; bool Ok=true; int32 Clips=0,Frames=0,Moving=0,Early=0;
    for(const FString& P:R.ListAssets(TEXT("sound/voice/falloutnv.esm/maleuniquedocmitchell"))) if(P.EndsWith(TEXT(".lip")))
    {
        TArray<uint8> B; FNvLip Lip; int32 Start=0;
        if(!R.ReadAsset(P,B,E) || !Lip.Parse(B,E,&Start)) { Report+=P+TEXT(": ")+E+TEXT("\n"); Ok=false; continue; }
        ++Clips; Frames+=Lip.Frames.Num();
        for(const auto& F:Lip.Frames) for(int32 I=0;I<16;++I) if(F[I]>0) { ++Moving; break; }
        if(Clips==1) { TArray<uint8> Bad=B; Bad.SetNum(15); FNvLip Invalid; if(Invalid.Parse(Bad,E)) Ok=false; }
        if(Start<0) ++Early;
        if(P.EndsWith(TEXT("vcg01_vcg01intro_00104bf2_1.lip")))
        {   // the game's file: 230 frames, start -25 (the mouth first moves at frame 23); fSpeechDelay 0.17 in FalloutNV.esm
            float W=0,L=0; const bool T=NvLipTiming(R,P,W,L);
            Report+=FString::Printf(TEXT("%s: frames=%d start=%d voice waits=%g s line=%g s\n"),*P,Lip.Frames.Num(),Start,W,L);
            if(!T || Start!=-25 || FMath::Abs(W-(25/30.f+0.17f))>0.001f || FMath::Abs(L-W-230/30.f)>0.001f) Ok=false;
        }
    }
    Report+=FString::Printf(TEXT("actual Doc LIP files=%d frames=%d frames with phonemes=%d lips that start before the sound=%d\n"),Clips,Frames,Moving,Early);
    FNvLook Look; int32 Matched=0;
    if(!NvBuildLook(R,0x00104C0C,nullptr,nullptr,Look,E)) return false;
    for(const auto& Part:Look.Parts)
    {
        TArray<uint8> B; if(!R.ReadAsset(FPaths::ChangeExtension(Part.Model,TEXT("tri")),B,E)) continue;
        FNvTri Tri; if(!Tri.Parse(B,E)) { Report+=E; Ok=false; continue; }
        TArray<uint8> Nif; FNif N; if(!R.ReadAsset(Part.Model,Nif,E)||!N.Parse(Nif,E)) { Ok=false; continue; }
        bool Same=false; for(const auto& S:N.Shapes) Same|=S.Pos.Num()==Tri.Vertices;
        int32 Phonemes=0; for(int32 I=0;I<16;++I) Phonemes+=Tri.Morphs.Contains(FName(NvFaceChannel(I)));
        Report+=FString::Printf(TEXT("%s TRIvertices=%d morphs=%d phonemes=%d NIF vertex correspondence=%d\n"),*Part.Model,Tri.Vertices,Tri.Morphs.Num(),Phonemes,Same);
        if(Phonemes && !Same) Ok=false; Matched+=Phonemes;
    }
    FNvHud Menu; if(!Menu.Load(R,1280,720,E,TEXT("menus/dialog/texteditmenu.xml"))) { Report+=E; return false; }
    auto* Root=Menu.MenuTile(); auto* Prompt=Root->FindChildByName(TEXT("textedit_prompt")); auto* Accept=Root->FindChildByName(TEXT("textedit_button_ok"));
    const FString Title=Prompt?Menu.ResolveText(Prompt->GetString(NvT::String)):FString(), Button=Accept?Menu.ResolveText(Accept->GetString(NvT::String)):FString();
    Report+=FString::Printf(TEXT("original TextEditMenu: prompt='%s' accept='%s' font1=%d font7=%d\n"),*Title,*Button,FNvFonts::Get().Font(1)!=nullptr,FNvFonts::Get().Font(7)!=nullptr);
    if(Accept)
    {
        Menu.System().SetNumber(Accept,TEXT("target"),1.f);
        TFunction<void(FNvTile*)> Dump=[&](FNvTile* T){ Report+=FString::Printf(TEXT("button tile=%s type=%d visible=%g alpha=%g x=%g y=%g w=%g h=%g text=%s\n"),*T->Name,T->Type,T->GetFloat(NvT::Visible,1),T->GetFloat(NvT::Alpha,255),T->GetFloat(NvT::X),T->GetFloat(NvT::Y),T->GetFloat(NvT::Width),T->GetFloat(NvT::Height),*Menu.ResolveText(T->GetString(NvT::String))); for(auto* C:T->Children) Dump(C); };
        Dump(Accept);
        if(Accept->GetFloat(NvT::Width)<=0 || Accept->GetFloat(NvT::Height)<=0) Ok=false;
    }
    return Ok && Clips>0 && Moving>0 && Matched>0 && !Title.IsEmpty() && !Button.IsEmpty();
}
static FNvCheck SpeechCheck(TEXT("Speech"),&Speech);
bool DocAppearance(UNvGameReader& R,const FString&,FString& Report)
{
    FString E; FNvRecord Rec; NvForms::FActor Npc; R.ReadRecord(0x00104C0C,Rec,E); NvForms::NvReadActor(R,Rec,Npc,E);
    Report+=FString::Printf(TEXT("Doc NPC hair=%08X race=%08X hairLength=%g hairColor=%s\n"),uint32(Npc.Hair),uint32(Npc.Race),Npc.HairLength,*Npc.HairColor.ToString());
    FNvLook Look; NvBuildLook(R,0x00104C0C,nullptr,nullptr,Look,E);
    for(const auto& P:Look.Parts)
    {
        Report+=TEXT("part ")+P.Label+TEXT(" model=")+P.Model+TEXT("\n"); TArray<uint8> B; FNif N;
        if(R.ReadAsset(P.Model,B,E)&&N.Parse(B,E)) for(const auto& S:N.Shapes) Report+=FString::Printf(TEXT(" shape=%s vertices=%d alpha=%d flags=%04X threshold=%d\n"),*S.Name,S.Pos.Num(),S.bAlpha,S.AlphaFlags,S.AlphaThreshold);
    }
    for(int64 Id:R.ListRecords(TEXT("ANIO")))
    {
        NvForms::FAnimObject O; if(!R.ReadRecord(Id,Rec,E)||!NvForms::NvReadAnimObject(R,Rec,O,E)) continue;
        FNvRecord Idle; R.ReadRecord(O.Animation,Idle,E);
        Report+=FString::Printf(TEXT("ANIO=%08X %s animation=%08X %s model=%s\n"),uint32(Id),*Rec.EditorId,uint32(O.Animation),*Idle.EditorId,*O.Models[0].Path);
        TArray<uint8> B; FNif N; if(R.ReadAsset(TEXT("meshes/")+O.Models[0].Path,B,E)&&N.Parse(B,E)) Report+=TEXT(" Prn=")+N.Prn+TEXT("\n");
    }
    return true;
}
static FNvCheck DocCheck(TEXT("DocAppearance"),&DocAppearance);
bool LightBeam(UNvGameReader& R,const FString&,FString& Report)
{
    FString E; TArray<uint8> B; FNif N;
    if(!R.ReadAsset(TEXT("meshes/effects/ambient/industrial/indfxlightraysleft01.nif"),B,E)||!N.Parse(B,E)) {Report=E;return false;}
    for(const auto& S:N.Shapes)
    {
        int32 MinA=255,MaxA=0; for(auto V:S.Color){MinA=FMath::Min(MinA,int32(V.A));MaxA=FMath::Max(MaxA,int32(V.A));}
        Report+=FString::Printf(TEXT("shape=%s shader=%s type=%d flags1=%08X flags2=%08X alphaFlags=%04X srcBlend=%u dstBlend=%u matAlpha=%g vertices=%d colors=%d minA=%d maxA=%d emit=%s mult=%g textures=%s\n"),*S.Name,*S.Shader,S.FoShaderType,S.Flags1,S.Flags2,S.AlphaFlags,(S.AlphaFlags>>1)&15,(S.AlphaFlags>>5)&15,S.MatAlpha,S.Pos.Num(),S.Color.Num(),MinA,MaxA,*S.Emit.ToString(),S.EmitMult,*FString::Join(S.Textures,TEXT("|")));
    }
    auto Model=NvGetModel(R,TEXT("meshes/effects/ambient/industrial/indfxlightraysleft01.nif"),false);
    if(!Model || !Model->bOk || Model->Draw || !Model->Sections.IsEmpty()) return false;
    Report+=TEXT("unsupported BSShaderNoLighting effect rendering is explicitly OFF; no substitute material draws the light-beam surface. This check does not claim shader parity.\n");
    FNvRecord Ref,Base; NvForms::FRef Placed; NvForms::FWorldObject Object;
    if(!R.ReadRecord(0x00103E6B,Ref,E) || !NvForms::NvReadRef(R,Ref,Placed,E) || !R.ReadRecord(Placed.Base,Base,E) || !NvForms::NvReadWorldObject(R,Base,Object,E)) return false;
    const bool Marker=NvIsMarkerBase(Base,Object.Models[0].Path);
    Report+=FString::Printf(TEXT("actual obstructing marker ref00103E6B base=%08X %s model=%s excludedFromRendering=%d\n"),uint32(Base.FormId),*Base.EditorId,*Object.Models[0].Path,Marker);
    if(!Marker) return false;
    return true;
}
static FNvCheck BeamCheck(TEXT("LightBeam"),&LightBeam);
}
