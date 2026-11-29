// NvFormsStory.cpp: QUST DIAL INFO SCPT GLOB GMST MESG TERM PERK REPU AVIF MUSC SOUN ASPC RADS DEHY HUNG SLPD CSNO DOBJ, the schema-decoded long tail
// (IMGS IMAD EFSH IPCT IPDS ECZN LGTM MICN MSET ALOC LSCT RGDL DEBR CAMS CPTH), and the "Forms" headless check.
// Embedded scripts (SCHR/SCDA/SCTX/SLSD/SCVR/SCRO/SCRV) and conditions (CTDA/CIS1/CIS2) stay raw, in order.
// Decompile loaders: TESQuest::Load 0x0060ceb0 / LoadQuestData 0x0060e0d0, TESTopicInfo::LoadForm 0x0061dbd0, Script::LoadForm 0x005abd70, TESGlobal::Load 0x005a64b0,
// BGSMessage::Load 0x00590880, BGSTerminal::Load 0x00500000, BGSPerk::LoadForm 0x005eada0, TESReputation::Load 0x00616290, TESSkill::LoadForm 0x00618130,
// BGSMusicType::LoadForm 0x00591550, TESSound::Load 0x005e3160, BGSAcousticSpace::Load 0x00589d30, BGSRadiationStage::Load 0x00591ec0, BGSDehydrationStage::Load 0x00401510,
// BGSHungerStage::Load 0x00401cd0, BGSSleepDeprevationStage::Load 0x00402390, TESCasino::LoadForm 0x005048d0, BGSDefaultObjectManager::Load 0x0058d920,
// TESImageSpace::Load 0x0052b440, TESImageSpaceModifier::Load 0x0052d510, TESEffectShader::Load 0x00505e70, BGSImpactData::LoadForm 0x0058dea0, BGSImpactDataSet::Load 0x0058ec00,
// BGSEncounterZone::Load 0x00525d40, BGSLightingTemplate::Load 0x005268a0, BGSMenuIcon::Load 0x00590350, MediaLocationController::LoadForm 0x005963d0, TESLoadScreenType::LoadForm 0x005a72f0,
// BGSRagdoll::LoadForm 0x005ee640, BGSDebris::LoadForm 0x004f9f10, BGSCameraShot::Load 0x0058c090, BGSCameraPath::Load 0x0058a9e0.
#include "NvForms.h"
#include "Misc/Parse.h"
#include "HAL/PlatformTime.h"

namespace NvForms
{
#define NVH [&](FCtx& X, uint32 S, const FNvField& F, int32 Idx) -> bool

// ---------------------------------------------------------------- QUST
// @fnv 0x0060ceb0 TESQuest::Load
bool NvReadQuest(const UNvGameReader& R, const FNvRecord& Rec, FQuest& Out, FString& Error)
{
    int32 Mode = 0;   // 0 quest level, 1 inside a stage, 2 inside an objective
    return Drive(R, Rec, TEXT("QUST"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        auto Entry = [&]() -> FLogEntry* { if (Out.Stages.IsEmpty()) return nullptr; FQuestStage& St = Out.Stages.Last(); if (St.Entries.IsEmpty()) St.Entries.AddDefaulted(); return &St.Entries.Last(); };
        if (IsCondSig(S))
        {
            if (Mode == 2 && !Out.Objectives.IsEmpty() && !Out.Objectives.Last().Targets.IsEmpty()) Out.Objectives.Last().Targets.Last().Conditions.Add(F);
            else if (Mode == 1 && Entry()) Entry()->Conditions.Add(F);
            else Out.Conditions.Add(F);
            return true;
        }
        if (IsScriptSig(S)) { if (Mode != 1 || !Entry()) return false; Entry()->Script.Add(F); return true; }
        switch (S)
        {
        case K("DATA"): Out.HasData = true; Out.QuestFlags = C.U8(); Out.Priority = C.U8(); C.Skip(2); Out.Delay = C.F32(); return true;
        case K("INDX"): Mode = 1; Out.Stages.AddDefaulted_GetRef().Index = C.I16(); return true;
        case K("QSDT"): { if (Out.Stages.IsEmpty()) return false; FLogEntry& E = Out.Stages.Last().Entries.AddDefaulted_GetRef(); E.HasFlags = true; E.Flags = C.U8(); return true; }
        case K("CNAM"): if (!Entry()) return false; Entry()->Text = C.Str(); return true;
        case K("NAM0"): if (!Entry()) return false; Entry()->NextQuest = C.Id(); return true;
        case K("QOBJ"): Mode = 2; Out.Objectives.AddDefaulted_GetRef().Index = C.I32(); return true;
        case K("NNAM"): if (Out.Objectives.IsEmpty()) return false; Out.Objectives.Last().Description = C.Str(); return true;
        case K("QSTA"): { if (Out.Objectives.IsEmpty()) return false; FQuestTarget& T = Out.Objectives.Last().Targets.AddDefaulted_GetRef(); T.Target = C.Id(); T.Flags = C.U8(); return true; }
        }
        return false;
    });
}

// ---------------------------------------------------------------- DIAL
bool NvReadTopic(const UNvGameReader& R, const FNvRecord& Rec, FTopic& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("DIAL"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("QSTI"): Out.AddedQuests.AddDefaulted_GetRef().Quest = C.Id(); return true;
        case K("INFC"): if (Out.AddedQuests.IsEmpty()) Out.OrphanSharedInfos.Add(C.Id()); else Out.AddedQuests.Last().Shared.AddDefaulted_GetRef().Info = C.Id(); return true;
        case K("INFX"): if (Out.AddedQuests.IsEmpty() || Out.AddedQuests.Last().Shared.IsEmpty()) Out.OrphanSharedIndexes.Add(C.I32()); else Out.AddedQuests.Last().Shared.Last().Index = C.I32(); return true;
        case K("PNAM"): Out.Priority = C.F32(); return true;
        case K("TDUM"): Out.DumbResponse = C.Str(); return true;
        case K("DATA"): Out.HasData = true; Out.TopicType = C.U8(); Out.TopicFlags = C.U8(); return true;
        case K("INOM"): Out.InfoOrder = C.Rest(); return true;
        case K("INOA"): Out.InfoOrderAlt = C.Rest(); return true;
        }
        return false;
    });
}

// ---------------------------------------------------------------- INFO
// @fnv 0x0061dbd0 TESTopicInfo::LoadForm
bool NvReadInfo(const UNvGameReader& R, const FNvRecord& Rec, FInfo& Out, FString& Error)
{
    bool InEnd = false;
    return Drive(R, Rec, TEXT("INFO"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        if (IsCondSig(S)) { Out.Conditions.Add(F); return true; }
        if (IsScriptSig(S)) { (InEnd ? Out.ScriptEnd : Out.ScriptBegin).Add(F); return true; }
        switch (S)
        {
        case K("DATA"): Out.HasData = true; Out.InfoType = C.U8(); Out.NextSpeaker = C.U8(); Out.Flags1 = C.U8(); Out.Flags2 = C.U8(); return true;
        case K("QSTI"): Out.Quest = C.Id(); return true;
        case K("TPIC"): Out.PreviousTopic = C.Id(); return true;
        case K("PNAM"): Out.PreviousInfo = C.Id(); return true;
        case K("NAME"): Out.AddTopics.Add(C.Id()); return true;
        case K("TRDT"): { FResponse& Rs = Out.Responses.AddDefaulted_GetRef(); Rs.EmotionType = C.U32(); Rs.EmotionValue = C.I32(); C.Skip(4); Rs.ResponseNumber = C.U8(); C.Skip(3); Rs.Sound = C.Id(); Rs.UseEmotionAnimation = C.U8(); return true; }
        case K("NAM1"): if (Out.Responses.IsEmpty()) return false; Out.Responses.Last().Text = C.Str(); return true;
        case K("NAM2"): if (Out.Responses.IsEmpty()) return false; Out.Responses.Last().ScriptNotes = C.Str(); return true;
        case K("NAM3"): if (Out.Responses.IsEmpty()) return false; Out.Responses.Last().Edits = C.Str(); return true;
        case K("SNAM"): if (Out.Responses.IsEmpty()) return false; Out.Responses.Last().SpeakerAnimation = C.Id(); return true;
        case K("LNAM"): if (Out.Responses.IsEmpty()) return false; Out.Responses.Last().ListenerAnimation = C.Id(); return true;
        case K("TCLT"): Out.LinkTo.Add(C.Id()); return true;
        case K("TCLF"): Out.LinkFrom.Add(C.Id()); return true;
        case K("TCFU"): Out.FollowUp.Add(C.Id()); return true;
        case K("NEXT"): InEnd = true; Out.HasEndMarker = true; return true;
        case K("SNDD"): Out.UnusedSound = C.Id(); return true;
        case K("RNAM"): Out.Prompt = C.Str(); return true;
        case K("ANAM"): Out.Speaker = C.Id(); return true;
        case K("KNAM"): Out.KnamActorValueOrPerk = C.Id(); return true;
        case K("DNAM"): Out.SpeechChallenge = C.U32(); return true;
        }
        return false;
    });
}

// ---------------------------------------------------------------- SCPT / GLOB / GMST
// @fnv 0x005abd70 Script::LoadForm (header only; bytecode is another module's job)
bool NvReadScriptForm(const UNvGameReader& R, const FNvRecord& Rec, FScriptForm& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("SCPT"), Out, Error, NVH
    {
        if (!IsScriptSig(S)) return false;
        Out.Script.Add(F);
        FCur C = X.Cur(F);
        if (S == K("SCHR")) { C.Skip(4); Out.RefCount = C.U32(); Out.CompiledSize = C.U32(); Out.VariableCount = C.U32(); Out.ScriptType = C.U16(); Out.ScriptFlags = C.U16(); }
        else if (S == K("SCTX")) Out.Source = C.Str();
        return true;
    });
}
// @fnv 0x005a64b0 TESGlobal::Load
bool NvReadGlobal(const UNvGameReader& R, const FNvRecord& Rec, FGlobal& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("GLOB"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        if (S == K("FNAM")) { Out.ValueType = C.U8(); return true; }
        if (S == K("FLTV")) { Out.Value = C.F32(); return true; }
        return false;
    });
}
bool NvReadGameSetting(const UNvGameReader& R, const FNvRecord& Rec, FGameSetting& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("GMST"), Out, Error, NVH
    {
        if (S != K("DATA")) return false;
        FCur C = X.Cur(F); Out.Kind = Out.EditorId.IsEmpty() ? TCHAR(0) : Out.EditorId[0];
        if (Out.Kind == 's') Out.Text = C.Str(); else if (Out.Kind == 'f') Out.FloatValue = C.F32(); else Out.IntValue = C.I32();
        return true;
    });
}

// ---------------------------------------------------------------- MESG / TERM
// @fnv 0x00590880 BGSMessage::Load
bool NvReadMessage(const UNvGameReader& R, const FNvRecord& Rec, FMessage& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("MESG"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        if (IsCondSig(S)) { if (Out.Buttons.IsEmpty()) return false; Out.Buttons.Last().Conditions.Add(F); return true; }
        switch (S)
        {
        case K("DESC"): Out.Description = C.Str(); return true;
        case K("INAM"): Out.Icon = C.Id(); return true;
        case K("DNAM"): Out.Flags = C.U32(); return true;
        case K("TNAM"): Out.DisplayTime = C.U32(); return true;
        case K("ITXT"): Out.Buttons.AddDefaulted_GetRef().Text = C.Str(); return true;
        case K("NAM0"): case K("NAM1"): case K("NAM2"): case K("NAM3"): case K("NAM4"): case K("NAM5"): case K("NAM6"): case K("NAM7"): case K("NAM8"): case K("NAM9"):
            Out.UnusedNam[(S >> 24) - '0'] = C.U8(); return true;
        }
        return false;
    });
}
// @fnv 0x00500000 BGSTerminal::Load
bool NvReadTerminal(const UNvGameReader& R, const FNvRecord& Rec, FTerminal& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("TERM"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        if (IsCondSig(S)) { if (Out.Items.IsEmpty()) return false; Out.Items.Last().Conditions.Add(F); return true; }
        if (IsScriptSig(S)) { if (Out.Items.IsEmpty()) return false; Out.Items.Last().Script.Add(F); return true; }
        switch (S)
        {
        case K("SNAM"): Out.SoundLooping = C.Id(); return true;
        case K("PNAM"): Out.PasswordNote = C.Id(); return true;
        case K("DNAM"): Out.HasData = true; Out.HackingDifficulty = C.U8(); Out.TermFlags = C.U8(); Out.ServerType = C.U8(); return true;
        case K("ITXT"): Out.Items.AddDefaulted_GetRef().Text = C.Str(); return true;
        case K("RNAM"): if (Out.Items.IsEmpty()) return false; Out.Items.Last().Result = C.Str(); return true;
        case K("ANAM"): if (Out.Items.IsEmpty()) return false; Out.Items.Last().Flags = C.U8(); return true;
        case K("INAM"): if (Out.Items.IsEmpty()) return false; Out.Items.Last().DisplayNote = C.Id(); return true;
        case K("TNAM"): if (Out.Items.IsEmpty()) return false; Out.Items.Last().SubMenu = C.Id(); return true;
        }
        return false;
    });
}

// ---------------------------------------------------------------- PERK
// @fnv 0x005eada0 BGSPerk::LoadForm
bool NvReadPerk(const UNvGameReader& R, const FNvRecord& Rec, FPerk& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("PERK"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        FPerkEffect* E = Out.Effects.IsEmpty() ? nullptr : &Out.Effects.Last();
        if (IsCondSig(S))
        {
            if (E && !E->PerkConditions.IsEmpty()) E->PerkConditions.Last().Conditions.Add(F); else Out.Conditions.Add(F);
            return true;
        }
        if (IsScriptSig(S)) { if (!E) return false; E->Script.Add(F); return true; }
        switch (S)
        {
        case K("PRKE"): { FPerkEffect& N = Out.Effects.AddDefaulted_GetRef(); N.Type = C.U8(); N.Rank = C.U8(); N.Priority = C.U8(); return true; }
        case K("DATA"):
            if (!E) { Out.HasData = true; Out.Trait = C.U8(); Out.MinLevel = C.U8(); Out.NumRanks = C.U8(); Out.Playable = C.U8(); Out.Hidden = C.U8(); return true; }
            E->HasData = true;
            if (E->Type == 0) { E->Quest = C.Id(); E->QuestStage = C.U8(); }   // fopdoc PERK: stage is a u8, then 3 unused bytes
            else if (E->Type == 1) E->Ability = C.Id();
            else { E->EntryPoint = C.U8(); E->Function = C.U8(); E->ConditionTabCount = C.U8(); }
            return true;
        case K("PRKC"): if (!E) return false; E->PerkConditions.AddDefaulted_GetRef().RunOn = C.I8(); return true;
        case K("EPFT"): if (!E) return false; E->FunctionType = C.U8(); return true;
        case K("EPFD"):
            if (!E) return false;
            E->FunctionData = C.Rest(); { FCur D(E->FunctionData.GetData(), E->FunctionData.Num(), &X);
                if (E->FunctionType == 1) E->Float1 = D.F32(); else if (E->FunctionType == 2) { E->Float1 = D.F32(); E->Float2 = D.F32(); }
                else if (E->FunctionType == 3) E->Form = D.Id(); else if (E->FunctionType == 5) { E->ActorValue = D.U32(); E->Float1 = D.F32(); } }
            return true;
        case K("EPF2"): if (!E) return false; E->ButtonLabel = C.Str(); return true;
        case K("EPF3"): if (!E) return false; E->RunImmediately = C.U16(); return true;
        case K("PRKF"): if (!E) return false; E->HasEnd = true; return true;
        }
        return false;
    });
}

// ---------------------------------------------------------------- SOUN / ASPC and small forms
// @fnv 0x005e3160 TESSound::Load
bool NvReadSound(const UNvGameReader& R, const FNvRecord& Rec, FSoundForm& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("SOUN"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("FNAM"): Out.FileName = C.Str(); return true;
        case K("RNAM"): Out.RandomChance = C.U8(); return true;
        case K("SNDD"): case K("SNDX"):
            Out.HasSoundData = true; Out.OldFormat = (S == K("SNDX")); Out.RawMinAttenuation = C.U8(); Out.RawMaxAttenuation = C.U8(); Out.MinAttenuationDistance = Out.RawMinAttenuation * 5; Out.MaxAttenuationDistance = Out.RawMaxAttenuation * 100; Out.FrequencyAdjust = C.I8(); C.Skip(1);   // src: TESSound__SOUND_DATA 36 bytes (tessound.cpp 0x005e3160); x100 falloutaudio.cpp:452
            Out.Flags = C.U32(); Out.StaticAttenuationCdB = C.I16(); Out.StopTime = C.U8(); Out.StartTime = C.U8();
            if (C.Left() >= 10) { Out.HasCurve = true; for (int32 I = 0; I < 5; ++I) Out.AttenuationCurve[I] = C.I16(); }
            if (C.Left() >= 2) { Out.HasReverb = true; Out.ReverbAttenuation = C.I16(); }
            if (C.Left() >= 4) { Out.HasPriority = true; Out.Priority = C.I32(); }
            if (C.Left() >= 8) { Out.LoopBegin = C.I32(); Out.LoopEnd = C.I32(); }
            return true;
        case K("ANAM"): Out.HasCurve = true; for (int32 I = 0; I < 5; ++I) Out.AttenuationCurve[I] = C.I16(); return true;
        case K("GNAM"): Out.HasReverb = true; Out.ReverbAttenuation = C.I16(); return true;
        case K("HNAM"): Out.HasPriority = true; Out.Priority = C.I32(); return true;
        }
        return false;
    });
}
// @fnv 0x00589d30 BGSAcousticSpace::Load
bool NvReadAcousticSpace(const UNvGameReader& R, const FNvRecord& Rec, FAcousticSpace& Out, FString& Error)
{
    int32 Snam = 0;
    return Drive(R, Rec, TEXT("ASPC"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("SNAM"): if (Snam < 5) Out.Sounds[Snam++] = C.Id(); else return false; return true;
        case K("WNAM"): Out.WallaTriggerCount = C.U32(); return true;
        case K("RDAT"): Out.Region = C.Id(); return true;
        case K("ANAM"): Out.EnvironmentType = C.U32(); return true;
        case K("INAM"): Out.IsInterior = C.U32(); return true;
        }
        return false;
    });
}
// @fnv 0x00616290 TESReputation::Load
bool NvReadReputation(const UNvGameReader& R, const FNvRecord& Rec, FReputation& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("REPU"), Out, Error, NVH
    {
        if (S == K("ICON")) { Out.Icon = X.Str(F); return true; }
        if (S == K("DATA")) { Out.Value = X.Cur(F).F32(); return true; }
        return false;
    });
}
// @fnv 0x00618130 TESSkill::LoadForm (AVIF)
bool NvReadActorValueInfo(const UNvGameReader& R, const FNvRecord& Rec, FActorValueInfo& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("AVIF"), Out, Error, NVH
    {
        if (S == K("DESC")) { Out.Description = X.Str(F); return true; }
        if (S == K("ICON")) { Out.Icon = X.Str(F); return true; }
        if (S == K("ANAM")) { Out.ShortName = X.Str(F); return true; }
        return false;
    });
}
// @fnv 0x00591550 BGSMusicType::LoadForm
bool NvReadMusicType(const UNvGameReader& R, const FNvRecord& Rec, FMusicType& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("MUSC"), Out, Error, NVH
    {
        if (S == K("FNAM")) { Out.FileName = X.Str(F); return true; }
        if (S == K("ANAM")) { Out.Decibels = X.Cur(F).F32(); return true; }
        return false;
    });
}
// @fnv 0x00591ec0 BGSRadiationStage::Load  @fnv 0x00401510 BGSDehydrationStage::Load  @fnv 0x00401cd0 BGSHungerStage::Load  @fnv 0x00402390 BGSSleepDeprevationStage::Load
bool NvReadStageEffect(const UNvGameReader& R, const FNvRecord& Rec, FStageEffect& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("RADS|DEHY|HUNG|SLPD"), Out, Error, NVH
    {
        if (S != K("DATA")) return false;
        FCur C = X.Cur(F); Out.TriggerThreshold = C.U32(); Out.ActorEffect = C.Id(); return true;
    });
}
// @fnv 0x005048d0 TESCasino::LoadForm
bool NvReadCasino(const UNvGameReader& R, const FNvRecord& Rec, FCasino& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("CSNO"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("DATA"):
        {
            Out.HasData = true; Out.DecksPercentBeforeShuffle = C.F32(); Out.BlackJackPayoutRatio = C.F32();
            const int32 Reels = FMath::Max(0, (F.Bytes.Num() - 28) / 4); for (int32 I = 0; I < Reels; ++I) Out.SlotReelStops.Add(C.U32());
            Out.NumberOfDecks = C.U32(); Out.MaxWinnings = C.U32(); Out.Currency = C.Id(); Out.WinningsQuest = C.Id(); Out.Flags = C.U32(); return true;
        }
        case K("MODL"): Out.Modl.Add(C.Str()); return true;
        case K("MOD2"): Out.Mod2 = C.Str(); return true;
        case K("MOD3"): Out.Mod3 = C.Str(); return true;
        case K("MOD4"): Out.Mod4 = C.Str(); return true;
        case K("MODT"): Out.Modt = C.Rest(); return true;
        case K("ICON"): Out.Icon.Add(C.Str()); return true;
        case K("ICO2"): Out.Ico2.Add(C.Str()); return true;
        }
        return false;
    });
}
// @fnv 0x0058d920 BGSDefaultObjectManager::Load
bool NvReadDefaultObjects(const UNvGameReader& R, const FNvRecord& Rec, FDefaultObjects& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("DOBJ"), Out, Error, NVH
    {
        if (S != K("DATA")) return false;
        FCur C = X.Cur(F); while (C.Left() >= 4) Out.Objects.Add(C.Id()); return true;
    });
}

// ---------------------------------------------------------------- long tail: layout strings
// Layout grammar: comma separated tokens. u8 i8 u16 i16 u32 i32 f ref(form id) c(3 colour bytes + 1 unused, gives NameR/G/B) w(raw 32-bit word)
// are written "type:Name"; cstr:Name is a zero-terminated string (kept in FRow::Text); xN skips N bytes. A trailing * on the last token repeats it.
struct FSchema { const TCHAR* Rec; const TCHAR* Sig; const TCHAR* Layout; };
static const FSchema GSchemas[] =
{
    {TEXT("IMGS"), TEXT("DNAM"), TEXT("f:EyeAdaptSpeed,f:BlurRadius,f:BlurPasses,f:EmissiveMult,f:TargetLUM,f:UpperLUMClamp,f:BrightScale,f:BrightClamp,f:LUMRampNoTex,f:LUMRampMin,f:LUMRampMax,f:SunlightDimmer,f:GrassDimmer,f:TreeDimmer,f:SkinDimmer,f:BloomBlurRadius,f:BloomAlphaMultInterior,f:BloomAlphaMultExterior,f:GetHitBlurRadius,f:GetHitBlurDamping,f:GetHitDamping,f:NightEyeTintR,f:NightEyeTintG,f:NightEyeTintB,f:NightEyeBrightness,f:CinematicSaturation,f:ContrastAvgLum,f:ContrastValue,f:CinematicBrightness,f:TintR,f:TintG,f:TintB,f:TintValue,x16,u8:Flags,x3")},
    {TEXT("IMAD"), TEXT("DNAM"), TEXT("w:Word*")},   // animatable, duration, then HDR/bloom/cinematic mult-add-count triples and the interpolator counts: raw words
    {TEXT("IMAD"), TEXT("*"), TEXT("f:Value*")},      // every other IMAD subrecord is a list of float (time,value) keys
    {TEXT("EFSH"), TEXT("NAM7"), TEXT("cstr:HolesTexture")},
    {TEXT("EFSH"), TEXT("DATA"), TEXT("u8:Flags,x3,u32:MembraneSrcBlend,u32:MembraneBlendOp,u32:MembraneZTest,c:FillColor,f:FillAlphaFadeIn,f:FillFullAlpha,f:FillAlphaFadeOut,f:FillPersistAlpha,f:FillAlphaPulseAmp,f:FillAlphaPulseFreq,f:FillTexAnimU,f:FillTexAnimV,f:EdgeFalloff,c:EdgeColor,f:EdgeAlphaFadeIn,f:EdgeFullAlpha,f:EdgeAlphaFadeOut,f:EdgePersistAlpha,f:EdgeAlphaPulseAmp,f:EdgeAlphaPulseFreq,f:FillFullAlphaRatio,f:EdgeFullAlphaRatio,u32:MembraneDestBlend,u32:ParticleSrcBlend,u32:ParticleBlendOp,u32:ParticleZTest,u32:ParticleDestBlend,f:ParticleBirthRampUp,f:ParticleFullBirth,f:ParticleBirthRampDown,f:ParticleFullBirthRatio,f:ParticlePersistBirthRatio,f:ParticleLifetime,f:ParticleLifetimePM,f:ParticleSpeedNormal,f:ParticleAccelNormal,f:ParticleVel1,f:ParticleVel2,f:ParticleVel3,f:ParticleAccel1,f:ParticleAccel2,f:ParticleAccel3,f:ScaleKey1,f:ScaleKey2,f:ScaleKey1Time,f:ScaleKey2Time,c:ColorKey1,c:ColorKey2,c:ColorKey3,f:ColorKey1Alpha,f:ColorKey2Alpha,f:ColorKey3Alpha,f:ColorKey1Time,f:ColorKey2Time,f:ColorKey3Time,f:ParticleSpeedNormalPM,f:ParticleInitRot,f:ParticleInitRotPM,f:ParticleRotSpeed,f:ParticleRotSpeedPM,ref:AddonModels,f:HolesStart,f:HolesEnd,f:HolesStartVal,f:HolesEndVal,f:EdgeWidth,c:EdgeColor2,f:ExplosionWindSpeed,u32:TextureCountU,u32:TextureCountV,f:AddonFadeIn,f:AddonFadeOut,f:AddonScaleStart,f:AddonScaleEnd,f:AddonScaleIn,f:AddonScaleOut")},
    {TEXT("IPCT"), TEXT("DATA"), TEXT("f:EffectDuration,u32:EffectOrientation,f:AngleThreshold,f:PlacementRadius,u32:SoundLevel,u32:Flags")},
    {TEXT("IPCT"), TEXT("DODT"), TEXT("f:MinWidth,f:MaxWidth,f:MinHeight,f:MaxHeight,f:Depth,f:Shininess,f:ParallaxScale,u8:ParallaxPasses,u8:Flags,x2,c:Color")},
    {TEXT("IPCT"), TEXT("DNAM"), TEXT("ref:TextureSet")}, {TEXT("IPCT"), TEXT("SNAM"), TEXT("ref:Sound1")}, {TEXT("IPCT"), TEXT("NAM1"), TEXT("ref:Sound2")},
    {TEXT("IPDS"), TEXT("DATA"), TEXT("ref:Stone,ref:Dirt,ref:Grass,ref:Glass,ref:Metal,ref:Wood,ref:Organic,ref:Cloth,ref:Water,ref:HollowMetal,ref:OrganicBug,ref:OrganicGlow")},
    {TEXT("ECZN"), TEXT("DATA"), TEXT("ref:Owner,i8:Rank,i8:MinimumLevel,u8:Flags,x1")},
    {TEXT("LGTM"), TEXT("DATA"), TEXT("c:Ambient,c:Directional,c:Fog,f:FogNear,f:FogFar,i32:DirectionalRotXY,i32:DirectionalRotZ,f:DirectionalFade,f:FogClipDist,f:FogPower")},
    {TEXT("MSET"), TEXT("NAM1"), TEXT("u32:Type")},
    {TEXT("MSET"), TEXT("NAM2"), TEXT("cstr:Text")}, {TEXT("MSET"), TEXT("NAM3"), TEXT("cstr:Text")}, {TEXT("MSET"), TEXT("NAM4"), TEXT("cstr:Text")},
    {TEXT("MSET"), TEXT("NAM5"), TEXT("cstr:Text")}, {TEXT("MSET"), TEXT("NAM6"), TEXT("cstr:Text")}, {TEXT("MSET"), TEXT("NAM7"), TEXT("cstr:Text")},
    {TEXT("MSET"), TEXT("NAM8"), TEXT("f:Value")}, {TEXT("MSET"), TEXT("NAM9"), TEXT("f:Value")}, {TEXT("MSET"), TEXT("NAM0"), TEXT("f:Value")},
    {TEXT("MSET"), TEXT("ANAM"), TEXT("f:Value")}, {TEXT("MSET"), TEXT("BNAM"), TEXT("f:Value")}, {TEXT("MSET"), TEXT("CNAM"), TEXT("f:Value")},
    {TEXT("MSET"), TEXT("DNAM"), TEXT("f:Value")}, {TEXT("MSET"), TEXT("ENAM"), TEXT("f:Value")}, {TEXT("MSET"), TEXT("FNAM"), TEXT("f:Value")}, {TEXT("MSET"), TEXT("GNAM"), TEXT("f:Value")},
    {TEXT("MSET"), TEXT("JNAM"), TEXT("f:Value")}, {TEXT("MSET"), TEXT("KNAM"), TEXT("f:Value")}, {TEXT("MSET"), TEXT("LNAM"), TEXT("f:Value")},
    {TEXT("MSET"), TEXT("MNAM"), TEXT("f:Value")}, {TEXT("MSET"), TEXT("NNAM"), TEXT("f:Value")}, {TEXT("MSET"), TEXT("ONAM"), TEXT("f:Value")},
    {TEXT("MSET"), TEXT("PNAM"), TEXT("u8:EnableFlags")}, {TEXT("MSET"), TEXT("HNAM"), TEXT("ref:Sound")}, {TEXT("MSET"), TEXT("INAM"), TEXT("ref:Sound")}, {TEXT("MSET"), TEXT("DATA"), TEXT("u8:Byte*")},
    {TEXT("ALOC"), TEXT("NAM1"), TEXT("u8:Byte*")}, {TEXT("ALOC"), TEXT("NAM2"), TEXT("u8:Byte*")}, {TEXT("ALOC"), TEXT("NAM3"), TEXT("u8:Byte*")}, {TEXT("ALOC"), TEXT("FNAM"), TEXT("u8:Byte*")},
    {TEXT("ALOC"), TEXT("NAM4"), TEXT("f:LocationDelay")}, {TEXT("ALOC"), TEXT("NAM5"), TEXT("u32:DayStart")}, {TEXT("ALOC"), TEXT("NAM6"), TEXT("u32:NightStart")}, {TEXT("ALOC"), TEXT("NAM7"), TEXT("f:RetriggerDelay")},
    {TEXT("ALOC"), TEXT("HNAM"), TEXT("ref:NeutralSet")}, {TEXT("ALOC"), TEXT("ZNAM"), TEXT("ref:AllySet")}, {TEXT("ALOC"), TEXT("XNAM"), TEXT("ref:FriendSet")}, {TEXT("ALOC"), TEXT("YNAM"), TEXT("ref:EnemySet")},
    {TEXT("ALOC"), TEXT("LNAM"), TEXT("ref:LocationSet")}, {TEXT("ALOC"), TEXT("GNAM"), TEXT("ref:BattleSet")}, {TEXT("ALOC"), TEXT("RNAM"), TEXT("ref:ConditionalFaction")},
    {TEXT("LSCT"), TEXT("DATA"), TEXT("u32:Type,u32:X,u32:Y,u32:Width,u32:Height,f:Orientation,u32:Font1,f:Font1R,f:Font1G,f:Font1B,u32:Font1b,x20,u32:Font2,f:Font2R,f:Font2G,f:Font2B,x4,u32:Stats")},
    {TEXT("RGDL"), TEXT("NVER"), TEXT("u32:Version")}, {TEXT("RGDL"), TEXT("XNAM"), TEXT("ref:ActorBase")}, {TEXT("RGDL"), TEXT("TNAM"), TEXT("ref:BodyPartData")}, {TEXT("RGDL"), TEXT("ANAM"), TEXT("cstr:DeathPose")},
    {TEXT("RGDL"), TEXT("DATA"), TEXT("u32:DynamicBoneCount,x4,u8:Feedback,u8:FootIK,u8:LookIK,u8:GrabIK,u8:PoseMatching,x1")},
    {TEXT("RGDL"), TEXT("RAFD"), TEXT("f:DynamicKeyframeBlend,f:HierarchyGain,f:PositionGain,f:VelocityGain,f:AccelerationGain,f:SnapGain,f:VelocityDamping,f:SnapMaxLinearVelocity,f:SnapMaxAngularVelocity,f:SnapMaxLinearDistance,f:SnapMaxAngularDistance,f:PositionMaxVelocityLinear,f:PositionMaxVelocityAngular,i32:ProjectileDiv1000,i32:MeleeDiv1000")},
    {TEXT("RGDL"), TEXT("RAFB"), TEXT("u16:Bone*")},
    {TEXT("RGDL"), TEXT("RAPS"), TEXT("u16:MatchBone0,u16:MatchBone1,u16:MatchBone2,u8:Flags,x1,f:MotorsStrength,f:PoseActivationDelay,f:MatchErrorAllowance,f:DisplacementToDisable")},
    {TEXT("DEBR"), TEXT("DATA"), TEXT("u8:Percentage,cstr:FileName,u8:Flags")},
    {TEXT("CAMS"), TEXT("DATA"), TEXT("u32:Action,u32:Location,u32:Target,u32:Flags,f:TimeMultPlayer,f:TimeMultTarget,f:TimeMultGlobal,f:MaxTime,f:MinTime,f:TargetPercentBetweenActors")},
    {TEXT("CAMS"), TEXT("MNAM"), TEXT("ref:ImageSpaceModifier")},
    {TEXT("CPTH"), TEXT("ANAM"), TEXT("ref:Parent,ref:Previous")}, {TEXT("CPTH"), TEXT("DATA"), TEXT("u8:CameraZoom")}, {TEXT("CPTH"), TEXT("SNAM"), TEXT("ref:CameraShot")},
};

static const TCHAR* FindSchema(const FString& Rec, const FString& Sig)
{
    const TCHAR* Any = nullptr;
    for (const FSchema& E : GSchemas) if (Rec == E.Rec) { if (Sig == E.Sig) return E.Layout; if (FCString::Strcmp(E.Sig, TEXT("*")) == 0) Any = E.Layout; }
    return Any;
}

static void RunSchema(FCtx& X, const TCHAR* Layout, const FNvField& F, FRow& Row)
{
    FCur C = X.Cur(F); TArray<FString> Tok; FString(Layout).ParseIntoArray(Tok, TEXT(","));
    for (int32 T = 0; T < Tok.Num() && !C.Over; ++T)
    {
        FString Tk = Tok[T]; const bool Rep = Tk.EndsWith(TEXT("*")); if (Rep) Tk.LeftChopInline(1);
        if (Tk.StartsWith(TEXT("x"))) { C.Skip(FCString::Atoi(*Tk.Mid(1))); continue; }
        FString Type, Name; if (!Tk.Split(TEXT(":"), &Type, &Name)) continue;
        auto Add = [&](const FString& N, double V) { Row.Names.Add(N); Row.Vals.Add(V); };
        do
        {
            if (Type == TEXT("cstr")) { int32 E = C.P; while (E < C.N && C.D[E]) ++E; Row.Text = NvRead::Cp1252(C.D + C.P, E - C.P); C.P = FMath::Min(C.N, E + 1); break; }
            if (Type == TEXT("c")) { if (C.Left() < 4) break; const FColor Col = C.Rgb(); Add(Name + TEXT("R"), Col.R); Add(Name + TEXT("G"), Col.G); Add(Name + TEXT("B"), Col.B); continue; }
            const int32 Size = (Type == TEXT("u8") || Type == TEXT("i8")) ? 1 : (Type == TEXT("u16") || Type == TEXT("i16")) ? 2 : 4;
            if (C.Left() < Size) { if (!Rep) C.Over = true; break; }
            if (Type == TEXT("u8")) Add(Name, C.U8()); else if (Type == TEXT("i8")) Add(Name, C.I8()); else if (Type == TEXT("u16")) Add(Name, C.U16()); else if (Type == TEXT("i16")) Add(Name, C.I16());
            else if (Type == TEXT("u32") || Type == TEXT("w")) Add(Name, C.U32()); else if (Type == TEXT("i32")) Add(Name, C.I32()); else if (Type == TEXT("f")) Add(Name, C.F32()); else if (Type == TEXT("ref")) Add(Name, double(C.Id()));
        } while (Rep && C.More());
    }
    if (C.More()) Row.Tail = C.Rest();
}

bool NvReadGeneric(const UNvGameReader& R, const FNvRecord& Rec, FGeneric& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("IMGS|IMAD|EFSH|IPCT|IPDS|ECZN|LGTM|MICN|MSET|ALOC|LSCT|RGDL|DEBR|CAMS|CPTH"), Out, Error, NVH
    {
        if (S == K("EDID") || S == K("FULL")) return false;
        // Shared object subrecords (MODL/ICON/OBND/CTDA...) are taken by FObject::TakeCommon first.
        if (S == K("MODL") || S == K("MODB") || S == K("MODT") || S == K("MODS") || S == K("MODD") || S == K("OBND") || S == K("ICON") || S == K("MICO") || IsCondSig(S)) return false;
        const TCHAR* Layout = FindSchema(Rec.Signature, F.Signature); if (!Layout) return false;
        FRow& Row = Out.Rows.AddDefaulted_GetRef(); Row.Sig = F.Signature; RunSchema(X, Layout, F, Row); return true;
    });
}

// ---------------------------------------------------------------- registrations
NV_FORM("QUST", FQuest, NvReadQuest);
NV_FORM("DIAL", FTopic, NvReadTopic);
NV_FORM("INFO", FInfo, NvReadInfo);
NV_FORM("SCPT", FScriptForm, NvReadScriptForm);
NV_FORM("GLOB", FGlobal, NvReadGlobal);
NV_FORM("GMST", FGameSetting, NvReadGameSetting);
NV_FORM("MESG", FMessage, NvReadMessage);
NV_FORM("TERM", FTerminal, NvReadTerminal);
NV_FORM("PERK", FPerk, NvReadPerk);
NV_FORM("SOUN", FSoundForm, NvReadSound);
NV_FORM("ASPC", FAcousticSpace, NvReadAcousticSpace);
NV_FORM("REPU", FReputation, NvReadReputation);
NV_FORM("AVIF", FActorValueInfo, NvReadActorValueInfo);
NV_FORM("MUSC", FMusicType, NvReadMusicType);
NV_FORM("RADS", FStageEffect, NvReadStageEffect);
NV_FORM("DEHY", FStageEffect, NvReadStageEffect);
NV_FORM("HUNG", FStageEffect, NvReadStageEffect);
NV_FORM("SLPD", FStageEffect, NvReadStageEffect);
NV_FORM("CSNO", FCasino, NvReadCasino);
NV_FORM("DOBJ", FDefaultObjects, NvReadDefaultObjects);
NV_FORM("IMGS", FGeneric, NvReadGeneric);
NV_FORM("IMAD", FGeneric, NvReadGeneric);
NV_FORM("EFSH", FGeneric, NvReadGeneric);
NV_FORM("IPCT", FGeneric, NvReadGeneric);
NV_FORM("IPDS", FGeneric, NvReadGeneric);
NV_FORM("ECZN", FGeneric, NvReadGeneric);
NV_FORM("LGTM", FGeneric, NvReadGeneric);
NV_FORM("MICN", FGeneric, NvReadGeneric);
NV_FORM("MSET", FGeneric, NvReadGeneric);
NV_FORM("ALOC", FGeneric, NvReadGeneric);
NV_FORM("LSCT", FGeneric, NvReadGeneric);
NV_FORM("RGDL", FGeneric, NvReadGeneric);
NV_FORM("DEBR", FGeneric, NvReadGeneric);
NV_FORM("CAMS", FGeneric, NvReadGeneric);
NV_FORM("CPTH", FGeneric, NvReadGeneric);

// ================================================================ proof marks (see FProofReg in NvForms.h)
// Sources used below: DECOMP = fnv_decomp (function @address); xEdit = tools/reference/wbDefinitionsFNV.pas; fopdoc = TES5Edit/fopdoc (MIT) FalloutNV/Records/*.html.
// A field is DOCS2 only where xEdit and fopdoc both list it the same way AND the value statistics printed by this check are sane.
#define EXTRA_SRC "DECOMP extradatalist.cpp LoadExtraData 0x004144a0 (size and type of each case)"
// ---- REFR ACHR ACRE PGRE PMIS PBEA
NV_PROOF("REFR", "CODE", "DECOMP tesobjectrefr_ctx2_variant.cpp TESObjectREFR_Load 0x0055af90: TransformLoad{position, rotation} 24 bytes", "DATA position xyz;DATA rotation xyz (radians order x y z);NAME base form");
NV_PROOF("REFR", "CODE", "DECOMP teleportdata.cpp TeleportableReference::Load 0x0043a4e0: 32 bytes door, position, rotation, flags", "XTEL door;XTEL position;XTEL rotation;XTEL flags dword");
NV_PROOF("REFR", "CODE", "DECOMP extradatalist.cpp LockRecord level@0 key@4 flags@8, 20 bytes read (LoadExtraData XLOC case)", "XLOC level;XLOC key;XLOC flags");
NV_PROOF("REFR", "CODE", "DECOMP extradatalist.cpp ParentData{ref, flags u8} 8 bytes (LoadExtraData XESP case)", "XESP ref;XESP flags byte");
NV_PROOF("REFR", "CODE", "DECOMP extradatalist.cpp Radio{radius,type,staticPct,position ref} 16 bytes", "XRDO range;XRDO type;XRDO static percent;XRDO position ref");
NV_PROOF("REFR", "CODE", "DECOMP extradatalist.cpp PrimitiveRecord{bounds 12, Color4 16, type 4} 32 bytes", "XPRM bounds;XPRM color;XPRM type");
NV_PROOF("REFR", "CODE", EXTRA_SRC, "XNDP navmesh+triangle (NavPortal 8 bytes);XMBO half extents (MultiBound 12 bytes);XTRI collision layer (4 bytes);XCNT count (int, stored as u16);XRDS radius float;XRAD radiation float;XCHG charge float;XHLP health float;XAMT ammo ref;XAMC ammo count;XLKR linked ref;XOWN owner;XRNK rank;XGLB global;XEZN encounter zone;XMRC merchant container;XTRG target;XEMI emittance;XMBR multibound ref;XLCM level modifier;XPWR ref+flags 8 bytes;XLTW lit water;XORD 4 refs;XPOD 2 refs;XSED seed byte;XAPD flags byte;XATO text;XAPR ref+float;XPRD idle time float;XACT action flags;XIBS marker;XSRF flags;XSRD float;XRMR room count (low 16 bits) + flags (high 16);XLRM room ref;XLOD 12 bytes normal;XRGD/XRGB ragdoll");
NV_PROOF("REFR", "DOCS2", "xEdit + fopdoc agree and statistics below", "XSCL scale float;XTEL flags bit0 = no alarm;XESP flags bit0 = opposite of parent, bit1 = pop in;XRDO type enum 0..4;XPRM type enum 0..3;XMRK;FNAM map marker flags (1 visible, 2 can travel to, 4 show-all hidden);TNAM map marker type enum 0..14;WMI1 map marker reputation;MMRK audio marker;CNAM audio location;BNAM audio flags;MNAM/NNAM audio layer triggers;XDCR ref;XNDP triangle;XTEL door resolves to REFR");
NV_PROOF("REFR", "DOCS2", "xEdit (XLOC flags '', '', Leveled Lock) + fopdoc XLOC member list", "XLOC flags bit2 = leveled lock");
NV_UNPROVEN("REFR", "XLOC bytes 12..19 (unknown 8);XCLP linked reference colour;XACR;XHLT;XPCI;XLRM/XRMR flags meaning;XTRI collision layer enum;XSRD", "searched: extradatalist.cpp LoadExtraData 0x004144a0 (XLOC reads 20 bytes into LockRecord; unk0c/unk10 never named; XCLP has no case; XPCI skipped), tesobjectrefr_ctx2_variant.cpp; xEdit and fopdoc call them unknown");
// ---- CELL
NV_PROOF("CELL", "CODE", "DECOMP tesobjectcell_ctx2_variant.cpp TESObjectCELL_Load 0x005422d0: DATA 1 byte (4-byte old form), XCLC 12 bytes, XCLL 44 bytes read into InteriorCellData", "DATA flags byte;XCLC grid x;XCLC grid y;XCLC force-hide-land flags;XCLL fog clip distance (offset 32, tesobjectcell.cpp InteriorCellData.clipDist);XCLW water height;LTMP template;LNAM inherit flags;XCLR region list;XCIM;XEZN;XCCM;XCWT;XOWN;XRNK;XGLB;XCAS;XCMO;XNAM water noise;IMPF");
NV_PROOF("CELL", "CODE", "DECOMP tesobjectcell_ctx2_variant.cpp DATA case: exterior (bit0 clear) forces bit1 'has water'; bit0+bit7 sets default water height; bit 0x40 cleared unless loading a save", "DATA flags bit0 interior;DATA flags bit1 has water;DATA flags bit7 behave like exterior;DATA flags bit6 hand changed");
NV_PROOF("CELL", "DOCS2", "xEdit + fopdoc CELL.html (XCLL 40 bytes: ambient, directional, fog colours, near, far, rot XY, rot Z, fade, clip, power)", "XCLL ambient;XCLL directional;XCLL fog colour;XCLL fog near;XCLL fog far;XCLL directional rotation XY;XCLL directional rotation Z;XCLL directional fade;XCLL fog power;DATA flags bit2 (invert fast travel);DATA flags bit3 no LOD water;DATA flags bit5 public place;LNAM inherit flag bits");
NV_UNPROVEN("CELL", "XCLL bytes 40..43 (the game reads 44, xEdit and fopdoc list 40);XCLW sentinel meaning;XCLC force-hide-land bits above 0xF (values such as 0xFFFFFF04 occur in the files);XCET;XCMT", "searched: tesobjectcell_ctx2_variant.cpp, tesobjectcell.cpp (InteriorCellData only uses clipDist@0x20), sky.cpp UpdateColors; xEdit says 'FLT_MAX = none' for XCLW but no game code compares it");
// ---- LAND
NV_PROOF("LAND", "CODE", "DECOMP tesland_od_variant.cpp lines 1300-1460 (the save routine, which mirrors the loader; only the writer was found): VNML 3267 bytes, VHGT 1096 bytes (float offset + 1089 s8 + 3), VCLR 3267, BTXT/ATXT 8 bytes {texture, quadrant u8, pad, layer u16}, VTXT 8 bytes {u16 position, pad, float opacity}; height = (delta sums) >> 3 so decode x8; DATA flags bit0 normals+height, bit1 colours, bit2 layers", "DATA flags;VNML normals signed bytes;VHGT offset;VHGT deltas (row start carries column 0, x8 units);VCLR rgb;BTXT texture;BTXT quadrant;BTXT layer 0xFFFF;ATXT texture;ATXT quadrant;ATXT layer 0..5;VTXT position;VTXT opacity float");
// ---- WRLD
NV_PROOF("WRLD", "CODE", "DECOMP tesworldspace.cpp TESWorldSpace::LoadForm 0x00583560: DNAM 8 bytes (default land height, default water height), MNAM 16 bytes, ONAM 12 bytes, NAM0/NAM9 8 bytes, NAM4 float, DATA 1 byte (4-byte old form), PNAM u16; GetSmallWorld = DATA bit 0", "DNAM land height;DNAM water height;MNAM size+cells;ONAM scale+offsets;NAM0 min;NAM9 max;NAM4 lod water height;DATA flags byte;DATA bit0 small world;PNAM parent flags;WNAM parent;CNAM climate;NAM2 water;NAM3 lod water;INAM image space;XEZN;OFST");
NV_PROOF("WRLD", "DOCS2", "xEdit + fopdoc WRLD.html agree on bit values 1,2,16,32,64,128 (the old comment in NvForms.h was wrong)", "DATA bit1 can't fast travel;DATA bit4 no LOD water;DATA bit5 no LOD noise;DATA bit6 no NPC fall damage;DATA bit7 needs water adjustment;NNAM canopy shadow;XNAM water noise;IMPS swaps;ZNAM music");
NV_UNPROVEN("WRLD", "NAM0/NAM9 units (values like -266200 are world units; fopdoc says divide by 4096 to get cells, xEdit gives no unit; FLT_MAX / -FLT_MAX mean unset in one world);ZNAM (the game calls SetAssociatedActorValue, xEdit and fopdoc say MUSC form)", "searched: tesworldspace.cpp 0x00583560 NAM0/NAM9 cases only min/max the values; ZNAM case stores to a field named by the decompile as actor value");
// ---- LTEX TXST
NV_PROOF("LTEX", "CODE", "DECOMP tesland texture loader 0x005412a0", "TNAM texture set;GNAM grass");
NV_PROOF("LTEX", "DOCS2", "xEdit + landing statistics", "HNAM material;HNAM friction;HNAM restitution;SNAM specular exponent");
NV_PROOF("TXST", "DOCS2", "xEdit + BGSTextureSet 0x005928a0 string chunks", "TX00..TX05 texture paths;DNAM flags;DODT decal data");
// ---- world objects
NV_PROOF("LIGH", "CODE", "DECOMP teslight.cpp LightRecordAccess::LoadLight 0x0050caf0 + include/LightSourceData.h {time, radius, color, flags, falloff, FOV} 24 bytes; GetDynamic = flags & 1; save: flags & 2 = can be carried (name+icon kept), 0x20 = off by default", "DATA time;DATA radius;DATA colour;DATA flags;DATA falloff exponent;DATA FOV;DATA flags bit0 dynamic;DATA flags bit1 can be carried;DATA flags bit5 off by default");
NV_PROOF("LIGH", "DOCS2", "xEdit + fopdoc LIGH.html (value, weight after the 24-byte light block)", "DATA value;DATA weight;DATA flags bit2 negative;DATA flags bit3 flicker;bit6 flicker slow;bit7 pulse;bit8 pulse slow;bit9 spot light;bit10 spot shadow;FNAM fade;SNAM sound");
NV_PROOF("DOOR", "CODE", "DECOMP tesobjectdoor.cpp: FNAM = 1 byte cFlags (line 164); IsAutomaticDoor = bit 2, IsSlidingDoor = bit 0x10", "FNAM flags byte;FNAM bit1 automatic door;FNAM bit4 sliding door");
NV_PROOF("DOOR", "DOCS2", "xEdit + fopdoc DOOR.html (bit 4 hidden, bit 8 minimal use; the game also sets bit 8 at run time for teleport doors)", "FNAM bit2 hidden;FNAM bit3 minimal use;SNAM open;ANAM close;BNAM looping");
NV_PROOF("CONT", "DOCS2", "xEdit + fopdoc CONT.html", "DATA flags (2 respawns);DATA weight;SNAM open;QNAM close;RNAM looping/random");
NV_PROOF("CONT", "CODE", "DECOMP tesnpc.cpp (line ~2620) CNTO case: ContainerItem 8 bytes {item, count}; COED ContainerItemExtra", "CNTO item;CNTO count");
NV_PROOF("STAT", "DOCS2", "xEdit + BGS TESObjectSTAT::Load 0x0051b280 chunk list (MODL/MODT/OBND)", "OBND bounds;MODL path");
NV_UNPROVEN("ACTI", "SNAM/VNAM/RNAM/INAM/WNAM sound and radio slot meanings;MSTT DATA;GRAS DATA;TREE CNAM/BNAM;SCOL ONAM/DATA;ADDN DNAM;PWAT DNAM;IDLM IDLF/IDLC/IDLT/IDLA", "searched: tesobjectacti*.cpp not individually opened; xEdit only for these (fopdoc pages not fetched)");
// ---- WATR CLMT WTHR REGN NAVM NAVI LSCR
NV_PROOF("CLMT", "CODE", "DECOMP tesclimate.cpp TESClimate::Load 0x0052ac90 TNAM 6 bytes; medialocationcontroller.cpp GetTransTime/6.0 = hours; TESClimate::SetMoonPhaseDays/SetUsesMasser (bit 0x80) / SetUsesSecunda (0x40)", "TNAM sunrise begin (10-minute units);TNAM sunrise end;TNAM sunset begin;TNAM sunset end;TNAM volatility;TNAM moon byte (bits 7,6 masser/secunda, low 6 bits phase days);FNAM sun texture;GNAM glare texture");
NV_PROOF("CLMT", "DOCS2", "xEdit + fopdoc CLMT.html WLST {weather, chance int32, global}", "WLST weather;WLST chance;WLST global");
NV_PROOF("WTHR", "CODE", "DECOMP tesweather.cpp TESWeather::LoadForm 0x00580990: NAM0 = m_auiWeatherColors[10][6] 240 bytes (old 160 = 4 columns), PNAM 4x6 colours, FNAM 6 floats (index 0,2 = near, 1,3 = far, per day/night blend in sky.cpp), HNAM 14 floats, INAM 304 bytes, DATA 15 bytes, LNAM u32 layer count; image space tags 0x44414900+i with i=1 also MNAM; sky.cpp UpdateColors: interior path uses row 4 = directional, 3 = ambient, 1 = fog; columns = sunrise, day, sunset, night, high noon, midnight (sky.cpp FillColorBlend phases)", "NAM0 row 1 = fog colour;NAM0 row 3 = ambient;NAM0 row 4 = sunlight (directional);NAM0 columns sunrise day sunset night high noon midnight;PNAM cloud colours;FNAM day near;FNAM day far;FNAM night near;FNAM night far;FNAM day power;FNAM night power;HNAM 14 HDR floats;DATA 15 bytes;LNAM cloud layer count;ONAM cloud speeds;image space slots 0..6 (and MNAM = slot 1)");
NV_PROOF("WTHR", "DOCS2", "xEdit + fopdoc WTHR.html DATA member list and NAM0 row names", "NAM0 row 0 sky upper;NAM0 row 5 sun;NAM0 row 6 stars;NAM0 row 7 sky lower;NAM0 row 8 horizon;DATA wind speed;DATA transition delta;DATA sun glare;DATA sun damage;DATA precipitation fade in/out;DATA thunder fade in/out;DATA thunder frequency;DATA classification flags;DATA lightning colour;NAM0 row 2 and 9 unused;SNAM sound+type;DNAM/CNAM/ANAM/BNAM/ENAM cloud textures");
NV_PROOF("WATR", "DOCS2", "xEdit + fopdoc WATR.html (DNAM 196 bytes: 16 unknown, sun power, reflectivity, fresnel, 4 unused, fog near/far, shallow/deep/reflection colours; DATA = DNAM + u16 damage; FNAM 1 causes damage 2 reflective; GNAM day/night/under)", "ANAM opacity;FNAM flags;MNAM material;SNAM sound;XNAM actor effect;GNAM related waters;DNAM sun power;DNAM reflectivity;DNAM fresnel;DNAM fog near/far above water;DNAM shallow/deep/reflection colours;DATA damage");
NV_UNPROVEN("WATR", "DNAM words 13..45 (rain/displacement simulators, noise layers, underwater fog, distortion, shininess, light) kept in Rest", "searched: TESWaterForm::Load 0x0057ef80 not opened field by field; the two documents name them but nothing in this project reads them");
NV_PROOF("REGN", "DOCS2", "xEdit + fopdoc REGN.html (RDAT type u32 + 2 bytes; RDWT 12; RDSD 12; RDGS 8; RDMD enum 0 default 1 public 2 dungeon)", "RDAT type;RDWT weather+chance+global;RDMO music;RDSD sound+flags+chance;RDGS grass;RDMD music type;RDMP map name;RPLI/RPLD area;RCLR colour;WNAM worldspace;RDOT object+parent index+density+clustering+slopes+flags+radii+max height+sink+variances+angles");
NV_UNPROVEN("REGN", "RDOT min height (xEdit: float; fopdoc: 4 unknown bytes);RDAT bytes 4..5 meaning (xEdit: override, priority; fopdoc: flags, unused);RDGS unknown dword", "searched: TESRegion::Load 0x004f0b10 data entry reader not opened; the two documents disagree");
NV_PROOF("NAVM", "CODE", "DECOMP pathfinding/navmesh_loadsave.cpp 0x00692950 sizes: NVVX 12, NVTR 16, NVCA u16, NVDP 8, DATA 24 bytes (20 before version 5): cell, vertex count, triangle count (0x10000000 = bad mesh), edge count, cover count, door count", "NVER version;DATA cell + counts;NVVX vertices;NVTR triangles;NVDP door links;NVCA cover;NVGD grid;NVEX edge links");
NV_UNPROVEN("NAVM", "NVTR flags/cover flags bit meanings;NVGD cell layout details;NVEX edge link fields (10 bytes each, version 9);NAVI NVMI/NVCI", "searched: navmesh_loadsave.cpp 0x00692950 only checked for sizes; NVEX read via EdgeExtraInfo::ReadFromFile, NVGD via GridS::LoadRecord, not opened");
NV_PROOF("LSCR", "DOCS2", "xEdit only", "ICON;DESC;WMI1 type;LNAM location");
// ---- actors
NV_PROOF("NPC_", "CODE", "DECOMP tesactorbasedata.cpp TESActorBaseData::Save 0x0047cac0 + include/ActorBaseAttributes.h: ACBS 24 bytes {flags@0, fatigue u16@4, [6] zeroed by the loader, level u16@8, calcMin@A, calcMax@C, speedMult@E (default 100), float@0x10, base disposition u16@0x14, template flags u16@0x16}; tesnpc.cpp ACBS case", "ACBS flags;ACBS fatigue;ACBS level (exact, tesactorbasedata.cpp GetLevelExact);ACBS calc min;ACBS calc max;ACBS speed multiplier;ACBS disposition base;ACBS template flags;ACBS karma float");
NV_PROOF("NPC_", "CODE", "DECOMP include/ActorBaseAttributes.h: field@6 is set to 0 right after ACBS is read (tesnpc.cpp line 2741 ACBS case 'actorData.m_usField06 = 0')", "ACBS barter gold (file value only, the game discards it)");
NV_PROOF("NPC_", "CODE", "DECOMP tesactorbasedata.cpp GetFlag masks: 0x100000 no VATS melee, 0x200000 no VATS ranged, 0x400000 no knockdowns, 0x800000 no head tracking, 0x10000000 allow pickpocket, 0x20000000 ghost, 0x80000000 invulnerable", "ACBS flags bits 20,21,22,23,28,29,31");
NV_PROOF("NPC_", "CODE", "DECOMP tesaiform.cpp PackedRecordData 20 bytes {aggr@0,conf@1,energy@2,resp@3,mood@4,services@8,skill@0xC,level@0xD,assistance@0xE,aggroRadiusBehaviour@0xF,aggroRadius@0x10}; CopyAIDataFromAIDATA 0x0047f0b0", "AIDT aggression;AIDT confidence;AIDT energy level;AIDT responsibility;AIDT mood;AIDT services;AIDT teaches skill;AIDT max training level;AIDT assistance;AIDT aggro radius behaviour;AIDT aggro radius");
NV_PROOF("NPC_", "CODE", "DECOMP tesnpc.cpp cases AIDT/SNAM/INAM/VTCK/TPLT/RNAM/DNAM/DATA (lines 2600-2800): SNAM FactionReaction{faction, rank u8}, PKID/INAM/VTCK/TPLT/RNAM form ids, DNAM 0x1C = 28 bytes (14 skills + 14 offsets), DATA = 4-byte health + 7 attribute bytes (TESAttributes cAttribute[7])", "SNAM faction+rank;PKID package;INAM death item;VTCK voice;TPLT template;RNAM race;DNAM skill values;DNAM skill offsets;DATA base health;DATA special S P E C I A L");
NV_PROOF("NPC_", "DOCS2", "xEdit + fopdoc NPC_.html (DNAM skill order Barter, Big Guns, Energy Weapons, Explosives, Lockpick, Medicine, Melee Weapons, Repair, Science, Guns, Sneak, Speech, Survival, Unarmed)", "DNAM skill order;CNAM class;HNAM hair;ENAM eyes;LNAM hair length;HCLR hair colour;ZNAM combat style;NAM4 impact material;NAM6 height;NAM7 weight;PNAM head parts");
NV_UNPROVEN("NPC_", "ACBS PC-level-mult bit 0x80 and level/1000 reading (LevelMult);ACBS flags bits not listed in the CODE row;AIDT enum meanings (aggression 0..3, confidence 0..4, mood 0..8, assistance 0..2);NAM5;KFFZ/NIFZ/NIFT", "searched: tesactorbasedata.cpp, tesaiform.cpp, tesnpc.cpp for 0x80 flag use and 0.001 scaling; only SetAggression/SetConfidence etc. store the bytes. fopdoc subrecord pages for ACBS/AIDT do not exist");
NV_PROOF("CREA", "CODE", "DECOMP tescreature.cpp ACBS/AIDT cases share TESActorBaseData/TESAIForm with NPC_", "ACBS flags;AIDT block;SNAM faction+rank;PKID;INAM;VTCK;TPLT;CNTO");
NV_PROOF("CREA", "DOCS2", "xEdit + fopdoc CREA.html DATA member list, creature type enum 0..7, CSDT/CSDI/CSDC", "DATA type;DATA combat/magic/stealth skill;DATA health;DATA damage;DATA special 7 bytes;CSDT sound type;CSDI sound;CSDC chance");
NV_UNPROVEN("CREA", "RNAM attack reach;TNAM turning speed;BNAM base scale;WNAM foot weight;NAM5 sound level;LNAM melee weapon list;CNAM impact dataset;PNAM body part data;CSCR inherits sounds", "searched: tescreature.cpp 0x005f7ec0 not opened field by field; fopdoc lists them only by name");
NV_PROOF("RACE", "DOCS2", "xEdit + fopdoc RACE.html (DATA 7 skill boosts, 2 unused, heights, weights, flags; VTCK/DNAM/CNAM pairs)", "DATA skill boosts;DATA heights;DATA weights;DATA flags (1 playable, 4 child);VTCK;DNAM;CNAM;ONAM;YNAM;PNAM;UNAM;INDX head and body part indexes;HNAM hairs;ENAM eyes");
NV_PROOF("RACE", "CODE", "DECOMP tesfaction.cpp ReactionInfo char data[12] (XNAM read 0xC bytes into the shared reaction list)", "XNAM faction+modifier+combat reaction (12 bytes)");
NV_UNPROVEN("RACE", "SNAM facegen unknown u16;ATTR;FGGS/FGGA/FGTS contents", "searched: tesrace.cpp; xEdit and fopdoc both call them unknown");
NV_PROOF("FACT", "CODE", "DECOMP tesfaction.cpp: XNAM 0xC bytes; DATA 4 bytes (flags byte 1: 1 hidden, 2 evil = GetEvil, 4 special combat = TESFaction_GetSpecialCombat)", "XNAM faction+modifier+combat reaction;DATA flags1 bit1 evil;DATA flags1 bit2 special combat");
NV_PROOF("FACT", "DOCS2", "xEdit + fopdoc FACT.html", "DATA flags1 bit0 hidden;DATA flags2 (1 track crime, 2 allow sell);RNAM rank;MNAM male title;FNAM female title;INAM insignia;WMI1 reputation;CNAM unused float");
NV_PROOF("LVLI", "CODE", "DECOMP tesleveledlist.cpp Save 0x00488400 (the decompile's names for the LVLD and LVLF members are swapped, the chunk tags are right): LVLO entry 12 bytes {level@0, form@4, count@8}; GetChanceNone 0x00487790 returns the LVLG global's value when present else the LVLD byte; GetAllBelow 0x004877e0 = LVLF value 1; GetUseAll 0x004878a0 = LVLF value 4", "LVLD chance none;LVLG global overrides chance none;LVLF value 1 calc from all levels;LVLF value 4 use all;LVLO level;LVLO ref;LVLO count");
NV_PROOF("LVLI", "DOCS2", "xEdit + fopdoc LVLI.html (LVLF 1 calculate from all levels, 2 calculate for each item in count, 4 use all; LVLO level i16 + 2 unused + ref + count i16 + 2 unused)", "LVLF value 2 calc for each item in count;COED extra");
NV_PROOF("PACK", "CODE", "DECOMP package.cpp package loader (lines 6860-7010): PKDT 12 bytes {flags u32@0, type u8@4, u16@6, int@8}, PLDT/PLD2 12 {type, id, radius}, PSDT 8 {time bytes, duration}, PTDT/PTD2 16 {type, id, count, float}, PKDD 24, PKW3 24 (PKW2 20), PKFD 4, PKE2 4, PKPT 2, CNAM 4", "PKDT flags;PKDT type;PLDT type+id+radius;PLD2;PSDT month/day/date/time/duration;PTDT type+id+count+float;PTD2;PKDD;PKW3;PKFD;PKE2;PKPT;CNAM");
NV_PROOF("PACK", "DOCS2", "xEdit + fopdoc PACK.html enums: package type 0..16, location type 0..7, target type 0..3, general flag bits, type-specific flags", "PKDT type enum;PKDT behaviour flags;PKDT type-specific flags;PLDT location type enum (0 near ref, 1 in cell, 4 object id);PTDT target type enum;PSDT day of week enum;PKDD flags and type;PKW3 flags/fire rate/fire count;IDLF/IDLC/IDLT/IDLA;POBA/POEA/POCA");
// ---- items
NV_PROOF("WEAP", "CODE", "DECOMP include/WeaponProperties.h (204-byte DNAM image) + tesobjectweap.cpp TESObjectWEAP::LoadForm 0x0051f630 (DNAM sizeof(data)=0xCC, CRDT 0x10, VATS 0x14); grip values 230..235/255, skill = actor value skill, resist = actor value resistance", "DNAM animation type@0;DNAM animation multiplier@4;DNAM reach@8;DNAM flags1@12;DNAM grip animation@13;DNAM ammo use@14;DNAM reload animation@15;DNAM min spread@16;DNAM spread@20;DNAM sight FOV@28;DNAM projectile@36;DNAM base VATS chance@40;DNAM attack animation@41;DNAM projectile count@42;DNAM embedded weapon AV@43;DNAM min range@44;DNAM max range@48;DNAM on hit@52;DNAM flags2@56;DNAM anim attack multiplier@60;DNAM fire rate@64;DNAM override AP@68;DNAM rumble left/right/duration@72..80;DNAM override damage to weapon mult@84;DNAM attack shots/sec@88;DNAM reload time@92;DNAM jam time@96;DNAM aim arc@100;DNAM skill@104;DNAM rumble pattern@108;DNAM rumble wavelength@112;DNAM limb damage mult@116;DNAM resist type@120;DNAM sight usage@124;DNAM semi-auto delay min@128;DNAM semi-auto delay max@132;DNAM mod effects@140;DNAM mod values A@152;DNAM power attack override@164;DNAM strength req@168;DNAM reload animation mod@173;DNAM regen rate@176;DNAM kill impulse@180;DNAM mod values B@184;DNAM impulse dist@196;DNAM skill req@200;CRDT 16 bytes;VATS 20 bytes");
NV_PROOF("WEAP", "DOCS2", "xEdit + fopdoc WEAP.html DATA {value s32, health s32, weight f, damage s16, clip u8} and DNAM member order identical to the game struct", "DATA value;DATA health;DATA weight;DATA base damage;DATA clip size;CRDT damage/multiplier/flags/effect;VATS effect/skill/multiplier/AP/silent/mod required;NAM0 ammo;WNAM 1st person model;INAM impact data set;sound slots SNAM XNAM NAM6..NAM9 UNAM TNAM NAM7;WMI1..3;WNM1..7;MWD1..7;VNAM sound level;EFSD scope effect;VANM;NNAM");
NV_UNPROVEN("WEAP", "MOD2/MOD3/MOD4 slot meaning (xEdit: shell casing / scope / world model, fopdoc: shell casing / scope / scope effect model, game fields: 'model', '1st person', '3rd person');SNAM second entry meaning (shoot dist);DNAM bytes 24, 32, 136, 172, 174..175 unknown", "searched: tesobjectweap.cpp 0x0051f630 cases NAM1/MOD2/MOD3/MOD4; the three sources name the slots differently");
NV_PROOF("AMMO", "DOCS2", "xEdit + fopdoc AMMO.html (DATA speed f, flags u8, 3 unused, value s32, clip rounds u8; DAT2 projectiles/shot, projectile, weight, consumed ammo, consumed %)", "DATA speed;DATA flags;DATA value;DATA clip rounds;DAT2 projectiles per shot;DAT2 projectile;DAT2 weight;DAT2 consumed ammo;DAT2 consumed percentage;ONAM short name;QNAM abbreviation;RCIL ammo effects");
NV_PROOF("ARMO", "DOCS2", "xEdit + fopdoc ARMO.html (DNAM AR int16/100, flags u16, DT float, 4 unknown; SNAM sound+chance+type; BNAM)", "DNAM damage resist (raw/100);DNAM flags;DNAM damage threshold;SNAM animation sounds;BNAM overrides animation sounds;TNAM template");
NV_UNPROVEN("ARMO", "BMDT biped flag bit meanings and general flags;DATA health meaning (max condition);DNAM unknown 4 bytes;ARMA same", "searched: TESObjectARMO::Load 0x00512fd0 not opened; fopdoc BMDT page not read");
NV_UNPROVEN("ALCH", "ENIT/DATA fields of MISC KEYM ALCH BOOK NOTE IMOD INGR COBJ CHIP CMNY CCRD CDCK;PROJ DATA;EXPL DATA;ENCH/SPEL ENIT/SPIT;MGEF DATA;FLST;RCPE/RCCT;CHAL;AMEF", "searched: xEdit definitions only (fopdoc pages not read for these types); layouts consumed byte for byte by the Forms check");
// ---- story
NV_PROOF("QUST", "CODE", "DECOMP tesquest.cpp 0x0060ceb0 + include/QuestData.h {flags u8, priority u8, pad2, float delay} 8 bytes", "DATA flags byte;DATA priority;DATA delay");
NV_PROOF("QUST", "DOCS2", "xEdit + fopdoc QUST.html (flag bits 1 start enabled, 4 repeated conversation topics, 8 repeated stages; QSDT 1 complete 2 fail; QSTA target+flags)", "DATA flags bits;INDX stage index s16;QSDT stage flags;CNAM log text;NAM0 next quest;QOBJ objective index;NNAM objective text;QSTA target+flag");
NV_PROOF("DIAL", "DOCS2", "xEdit + fopdoc DIAL.html (DATA type u8 enum 0..7, flags u8 1 rumors 2 top-level)", "QSTI;INFC;INFX;PNAM priority;TDUM;DATA type+flags");
NV_UNPROVEN("DIAL", "INOM;INOA info order lists", "searched: not in fopdoc DIAL page, xEdit lists them as raw arrays");
NV_PROOF("INFO", "DOCS2", "xEdit + fopdoc INFO.html (DATA type u8, next speaker u8, flags u16; TRDT 24 bytes emotion type, value, 4 unused, response number, 3 unused, sound, flags, 3 unused)", "DATA type;DATA next speaker;DATA flags (u16);TRDT emotion type;TRDT emotion value;TRDT response number;TRDT sound;TRDT use emotion animation;NAM1 text;NAM2 notes;NAM3 edits;SNAM/LNAM animations;QSTI;TPIC;PNAM;NAME;TCLT;TCLF;TCFU;RNAM prompt;ANAM speaker;KNAM;DNAM speech challenge;SNDD");
NV_PROOF("SOUN", "CODE", "DECOMP tessound.cpp TESSound::Load 0x005e3160 + include/TESSound__SOUND_DATA.h: SNDD 36 bytes {min u8, max u8, freq s8, pad, flags u32, static u16, stop/start u8+u8, curve 5xu16, reverb u16, priority, loop x, loop y}; max x100 falloutaudio.cpp:452, impactmixer.cpp:1513", "SNDD min raw;SNDD max raw;SNDD max x100 (game units);SNDD frequency adjust;SNDD flags;SNDD static attenuation;SNDD stop/start time;SNDD curve;SNDD reverb;SNDD priority;ANAM curve;GNAM reverb;HNAM priority;RNAM chance");
NV_PROOF("SOUN", "DOCS2", "xEdit + fopdoc SOUN.html flag names (random frequency shift, play at random, environment ignored, random location, loop, menu sound, 2D, 360 LFE, dialogue sound, envelope fast/slow, 2D radius, mute when submerged, start at random position) and min x5", "SNDD min x5 (documented only: no game code reads it);SNDD flag bits;FNAM file name");
NV_UNPROVEN("SOUN", "SNDD min attenuation x5 (the value in game units)", "searched: every caller of TESSound::GetByteAtOffset44 0x0082d660 and data.minAttenuation in src/: none; only max (GetField45 x100) is used");
NV_PROOF("GLOB", "DOCS2", "xEdit FNAM type char s/l/f + FLTV float", "FNAM type;FLTV value");
NV_PROOF("GMST", "DOCS2", "xEdit (EDID prefix selects type)", "DATA int/float/string by EDID prefix");
NV_PROOF("ASPC", "DOCS2", "xEdit only", "SNAM sounds;WNAM walla trigger count;RDAT region;ANAM environment type;INAM is interior");
NV_PROOF("TERM", "DOCS2", "xEdit + fopdoc TERM.html (DNAM difficulty u8 0..5, flags u8, server type u8, unused; ANAM item flags 1 add note 2 force redraw)", "DNAM hacking difficulty;DNAM flags;DNAM server type;ITXT item text;RNAM result text;ANAM item flags;INAM display note;TNAM sub menu;SNAM sound;PNAM password note");
NV_PROOF("MESG", "DOCS2", "xEdit + fopdoc MESG.html (DNAM flags 1 message box 2 auto display; TNAM display time u32; INAM icon)", "DNAM flags;TNAM display time;INAM icon;ITXT button text");
NV_PROOF("PERK", "DOCS2", "xEdit + fopdoc PERK.html (DATA trait, min level, ranks, playable, hidden; PRKE type/rank/priority; effect DATA by type; EPFT/EPFD variants)", "DATA trait;DATA min level;DATA ranks;DATA playable;DATA hidden;PRKE type;PRKE rank;PRKE priority;effect DATA quest+stage;effect DATA ability;effect DATA entry point+function+tab count;EPFT;EPFD float/two floats/leveled item/actor value+float;EPF2;EPF3;PRKC run on");
NV_UNPROVEN("PERK", "entry point enum meaning (74 values) and function enum", "searched: BGSPerk::LoadForm 0x005eada0 not opened; both documents list the enum but this project does not name it");
NV_UNPROVEN("REPU", "DATA value;AVIF DESC/ICON/ANAM;MUSC FNAM/ANAM decibels;RADS DEHY HUNG SLPD DATA;CSNO DATA;DOBJ order;long-tail schema types (IMGS IMAD EFSH IPCT IPDS ECZN LGTM MICN MSET ALOC LSCT RGDL DEBR CAMS CPTH)", "searched: xEdit definitions only; fopdoc pages for these types not read and the decompile loaders (TESReputation::Load 0x00616290, BGSMusicType::LoadForm 0x00591550, TESCasino::LoadForm 0x005048d0 ...) not opened field by field");

// ================================================================ the "Forms" check
static FString SafeSig(const FString& S) { FString O; for (TCHAR Ch : S) O += (Ch >= 32 && Ch < 127) ? FString(1, &Ch) : FString::Printf(TEXT("\\x%02X"), uint32(Ch) & 0xFF); return O; }
static FString SigText(uint32 K4) { FString S; for (int32 I = 0; I < 4; ++I) { const uint32 B = (K4 >> (8 * I)) & 0xFF; S += (B >= 32 && B < 127) ? FString::Printf(TEXT("%c"), TCHAR(B)) : FString::Printf(TEXT("\\x%02X"), B); } return S; }

static bool FindByEditorId(const UNvGameReader& Rd, const TCHAR* Sig, const TCHAR* Edid, FNvRecord& Out, bool Contains = false)
{
    FString E; for (int64 Id : Rd.ListRecords(Sig)) { FNvRecord Rc; if (!Rd.ReadRecord(Id, Rc, E)) continue; if (Contains ? Rc.EditorId.Contains(Edid) : Rc.EditorId.Equals(Edid, ESearchCase::IgnoreCase)) { Out = Rc; return true; } }
    return false;
}

// ---- proof table: counts per type, then every row
static void ProofReport(FString& Rep)
{
    struct FCount { int32 Code = 0, Docs = 0, Un = 0; };
    TMap<FString, FCount> By; TArray<FString> Order;
    for (const FProofReg::FRow& R : FProofReg::All())
    {
        if (!By.Contains(R.Type)) Order.Add(R.Type);
        FCount& C = By.FindOrAdd(R.Type); if (R.Mark == TEXT("CODE")) ++C.Code; else if (R.Mark == TEXT("DOCS2")) ++C.Docs; else ++C.Un;
    }
    Order.Sort(); int32 TC = 0, TD = 0, TU = 0;
    Rep += TEXT("\n== Proof table: decoded fields per record type  CODE (game loader/struct) / DOCS x2 (xEdit + fopdoc + statistics) / UNPROVEN ==\n");
    for (const FString& T : Order) { const FCount& C = By[T]; Rep += FString::Printf(TEXT("%-5s CODE %3d   DOCS2 %3d   UNPROVEN %3d\n"), *T, C.Code, C.Docs, C.Un); TC += C.Code; TD += C.Docs; TU += C.Un; }
    Rep += FString::Printf(TEXT("ALL   CODE %3d   DOCS2 %3d   UNPROVEN %3d   (REFR also covers ACHR ACRE PGRE PMIS PBEA; each row below is one field or one group of fields sharing a source)\n"), TC, TD, TU);
    Rep += TEXT("\n== Proof rows (type / mark / source / fields) ==\n");
    for (const FProofReg::FRow& R : FProofReg::All()) Rep += FString::Printf(TEXT("%-5s %-8s %s :: %s\n"), *R.Type, *R.Mark, *R.Src, *R.Field);
}

// ---- form-ID landing statistics: resolve every form-ID field and count the signatures it lands on
struct FLandRow { const TCHAR* Type; uint32 Sub; int32 Off; int32 Stride; const TCHAR* Expect; };
static void LandingReport(UNvGameReader& Rd, const TSet<FString>& Only, FString& Rep, int32& BadRows)
{
    const FString ITEM = TEXT("ARMO|WEAP|AMMO|MISC|KEYM|ALCH|BOOK|NOTE|INGR|CHIP|CMNY|CCRD|CDCK|IMOD|LVLI|COBJ|FLST|NPC_|CREA|LVLN|LVLC|TERM|STAT|ACTI|CONT|DOOR|FURN|LIGH|MSTT|TACT|SCOL|TREE|PROJ|EXPL|SOUN|ASPC|IDLM|ADDN|PWAT|GRAS|PLYR");
    const FString REF = TEXT("REFR|ACHR|ACRE|PGRE|PMIS|PBEA|PLYR");
    const FString INV = TEXT("ARMO|WEAP|AMMO|MISC|KEYM|ALCH|BOOK|NOTE|INGR|CHIP|CMNY|CCRD|CDCK|IMOD|LVLI|FLST|NPC_|CREA|LVLN|LVLC|COBJ|TERM|ARMA|SPEL|ENCH|LIGH|STAT|ACTI|CONT|DOOR|FURN");
    TArray<FLandRow> Rows; TArray<FString> Keep; Keep.Reserve(64);
    auto L = [&](const TCHAR* T, const char (&S)[5], int32 Off, int32 Stride, const FString& E) { Keep.Add(E); Rows.Add({T, K(S), Off, Stride, nullptr}); };
    // REFR family
    L(TEXT("REFR"), "NAME", 0, 0, ITEM); L(TEXT("ACHR"), "NAME", 0, 0, TEXT("NPC_|PLYR")); L(TEXT("ACRE"), "NAME", 0, 0, TEXT("CREA")); L(TEXT("PGRE"), "NAME", 0, 0, TEXT("PROJ")); L(TEXT("PMIS"), "NAME", 0, 0, TEXT("PROJ"));
    for (const TCHAR* T : { TEXT("REFR"), TEXT("ACHR"), TEXT("ACRE") })
    {
        L(T, "XEZN", 0, 0, TEXT("ECZN")); L(T, "XESP", 0, 0, REF); L(T, "XLKR", 0, 0, REF); L(T, "XOWN", 0, 0, TEXT("NPC_|FACT|CREA")); L(T, "XGLB", 0, 0, TEXT("GLOB"));
        L(T, "XTEL", 0, 0, TEXT("REFR")); L(T, "XLOC", 4, 0, TEXT("KEYM")); L(T, "XMRC", 0, 0, REF); L(T, "XTRG", 0, 0, REF); L(T, "XEMI", 0, 0, TEXT("LIGH|REGN"));
        L(T, "XAMT", 0, 0, TEXT("AMMO")); L(T, "XNDP", 0, 0, TEXT("NAVM")); L(T, "XRDO", 12, 0, REF); L(T, "XPWR", 0, 0, REF); L(T, "XLTW", 0, 0, REF); L(T, "XMBR", 0, 0, REF);
        L(T, "XAPR", 0, 0, REF); L(T, "XDCR", 0, 0, REF); L(T, "XLRM", 0, 0, REF); L(T, "XPOD", 0, 4, REF); L(T, "XORD", 0, 4, REF); L(T, "INAM", 0, 0, TEXT("IDLE")); L(T, "TNAM", 0, 0, TEXT("DIAL")); L(T, "WMI1", 0, 0, TEXT("REPU")); L(T, "CNAM", 0, 0, TEXT("ALOC"));
    }
    // CELL WRLD
    L(TEXT("CELL"), "XCLR", 0, 4, TEXT("REGN")); L(TEXT("CELL"), "XCIM", 0, 0, TEXT("IMGS")); L(TEXT("CELL"), "XEZN", 0, 0, TEXT("ECZN")); L(TEXT("CELL"), "XCCM", 0, 0, TEXT("CLMT")); L(TEXT("CELL"), "XCWT", 0, 0, TEXT("WATR"));
    L(TEXT("CELL"), "XOWN", 0, 0, TEXT("NPC_|FACT|CREA")); L(TEXT("CELL"), "XGLB", 0, 0, TEXT("GLOB")); L(TEXT("CELL"), "XCAS", 0, 0, TEXT("ASPC")); L(TEXT("CELL"), "XCMO", 0, 0, TEXT("MUSC")); L(TEXT("CELL"), "LTMP", 0, 0, TEXT("LGTM"));
    L(TEXT("WRLD"), "XEZN", 0, 0, TEXT("ECZN")); L(TEXT("WRLD"), "WNAM", 0, 0, TEXT("WRLD")); L(TEXT("WRLD"), "CNAM", 0, 0, TEXT("CLMT")); L(TEXT("WRLD"), "NAM2", 0, 0, TEXT("WATR")); L(TEXT("WRLD"), "NAM3", 0, 0, TEXT("WATR"));
    L(TEXT("WRLD"), "INAM", 0, 0, TEXT("IMGS")); L(TEXT("WRLD"), "ZNAM", 0, 0, TEXT("MUSC")); L(TEXT("WRLD"), "IMPS", 4, 12, TEXT("IPCT")); L(TEXT("WRLD"), "IMPS", 8, 12, TEXT("IPCT"));
    L(TEXT("LAND"), "BTXT", 0, 0, TEXT("LTEX")); L(TEXT("LAND"), "ATXT", 0, 0, TEXT("LTEX"));
    L(TEXT("LTEX"), "TNAM", 0, 0, TEXT("TXST")); L(TEXT("LTEX"), "GNAM", 0, 0, TEXT("GRAS"));
    L(TEXT("WATR"), "SNAM", 0, 0, TEXT("SOUN")); L(TEXT("WATR"), "XNAM", 0, 0, TEXT("SPEL")); L(TEXT("WATR"), "GNAM", 0, 4, TEXT("WATR"));
    L(TEXT("CLMT"), "WLST", 0, 12, TEXT("WTHR")); L(TEXT("CLMT"), "WLST", 8, 12, TEXT("GLOB"));
    L(TEXT("WTHR"), "SNAM", 0, 0, TEXT("SOUN")); L(TEXT("WTHR"), "MNAM", 0, 0, TEXT("IMAD"));
    for (int32 I = 0; I < 7; ++I) { Keep.Add(TEXT("IMAD")); Rows.Add({TEXT("WTHR"), K("\0IAD") | uint32(I), 0, 0, nullptr}); }
    L(TEXT("REGN"), "WNAM", 0, 0, TEXT("WRLD")); L(TEXT("REGN"), "RDWT", 0, 12, TEXT("WTHR")); L(TEXT("REGN"), "RDWT", 8, 12, TEXT("GLOB")); L(TEXT("REGN"), "RDMO", 0, 0, TEXT("MUSC")); L(TEXT("REGN"), "RDSD", 0, 12, TEXT("SOUN")); L(TEXT("REGN"), "RDGS", 0, 8, TEXT("GRAS")); L(TEXT("REGN"), "RDSI", 0, 0, TEXT("MSET")); L(TEXT("REGN"), "RDSB", 0, 0, TEXT("MSET"));
    for (const TCHAR* T : { TEXT("STAT"), TEXT("ACTI"), TEXT("DOOR"), TEXT("CONT"), TEXT("FURN"), TEXT("LIGH"), TEXT("TERM"), TEXT("WEAP"), TEXT("ARMO"), TEXT("NPC_"), TEXT("CREA"), TEXT("MISC"), TEXT("ALCH"), TEXT("BOOK"), TEXT("KEYM"), TEXT("AMMO") }) L(T, "SCRI", 0, 0, TEXT("SCPT"));
    L(TEXT("DOOR"), "SNAM", 0, 0, TEXT("SOUN")); L(TEXT("DOOR"), "ANAM", 0, 0, TEXT("SOUN")); L(TEXT("DOOR"), "BNAM", 0, 0, TEXT("SOUN")); L(TEXT("CONT"), "SNAM", 0, 0, TEXT("SOUN")); L(TEXT("CONT"), "QNAM", 0, 0, TEXT("SOUN")); L(TEXT("LIGH"), "SNAM", 0, 0, TEXT("SOUN")); L(TEXT("ACTI"), "SNAM", 0, 0, TEXT("SOUN"));
    L(TEXT("CONT"), "CNTO", 0, 0, INV); L(TEXT("NPC_"), "CNTO", 0, 0, INV); L(TEXT("CREA"), "CNTO", 0, 0, INV);
    // actors
    for (const TCHAR* T : { TEXT("NPC_"), TEXT("CREA") }) { L(T, "SNAM", 0, 0, TEXT("FACT")); L(T, "PKID", 0, 0, TEXT("PACK")); L(T, "VTCK", 0, 0, TEXT("VTYP")); L(T, "TPLT", 0, 0, TEXT("NPC_|LVLN|CREA|LVLC")); L(T, "ZNAM", 0, 0, TEXT("CSTY")); L(T, "INAM", 0, 0, INV); L(T, "SPLO", 0, 0, TEXT("SPEL|LVLS")); L(T, "EITM", 0, 0, TEXT("ENCH|SPEL")); }
    L(TEXT("NPC_"), "RNAM", 0, 0, TEXT("RACE")); L(TEXT("NPC_"), "CNAM", 0, 0, TEXT("CLAS")); L(TEXT("NPC_"), "HNAM", 0, 0, TEXT("HAIR")); L(TEXT("NPC_"), "ENAM", 0, 0, TEXT("EYES")); L(TEXT("NPC_"), "PNAM", 0, 0, TEXT("HDPT"));
    L(TEXT("CREA"), "CNAM", 0, 0, TEXT("IPDS")); L(TEXT("CREA"), "PNAM", 0, 0, TEXT("BPTD")); L(TEXT("CREA"), "LNAM", 0, 0, TEXT("FLST")); L(TEXT("CREA"), "CSCR", 0, 0, TEXT("CREA")); L(TEXT("CREA"), "CSDI", 0, 0, TEXT("SOUN"));
    L(TEXT("RACE"), "XNAM", 0, 12, TEXT("FACT|RACE")); L(TEXT("RACE"), "ONAM", 0, 0, TEXT("RACE")); L(TEXT("RACE"), "YNAM", 0, 0, TEXT("RACE")); L(TEXT("RACE"), "VTCK", 0, 4, TEXT("VTYP")); L(TEXT("RACE"), "DNAM", 0, 4, TEXT("HAIR")); L(TEXT("RACE"), "HNAM", 0, 4, TEXT("HAIR")); L(TEXT("RACE"), "ENAM", 0, 4, TEXT("EYES"));
    L(TEXT("FACT"), "XNAM", 0, 12, TEXT("FACT|RACE")); L(TEXT("FACT"), "WMI1", 0, 0, TEXT("REPU"));
    L(TEXT("LVLI"), "LVLO", 4, 0, INV); L(TEXT("LVLN"), "LVLO", 4, 0, TEXT("NPC_|LVLN")); L(TEXT("LVLC"), "LVLO", 4, 0, TEXT("CREA|LVLC")); for (const TCHAR* T : { TEXT("LVLI"), TEXT("LVLN"), TEXT("LVLC") }) L(T, "LVLG", 0, 0, TEXT("GLOB"));
    L(TEXT("PACK"), "PKDD", 4, 0, TEXT("DIAL")); L(TEXT("PACK"), "CNAM", 0, 0, TEXT("CSTY")); L(TEXT("PACK"), "INAM", 0, 0, TEXT("IDLE")); L(TEXT("PACK"), "TNAM", 0, 0, TEXT("DIAL"));
    // items
    L(TEXT("WEAP"), "NAM0", 0, 0, TEXT("AMMO|FLST")); L(TEXT("WEAP"), "DNAM", 36, 0, TEXT("PROJ")); L(TEXT("WEAP"), "WNAM", 0, 0, TEXT("STAT")); L(TEXT("WEAP"), "INAM", 0, 0, TEXT("IPDS")); L(TEXT("WEAP"), "EFSD", 0, 0, TEXT("EFSH"));
    for (const char* S : { "SNAM", "XNAM", "NAM6", "NAM7", "NAM8", "NAM9", "UNAM", "TNAM", "YNAM", "ZNAM", "WMS1", "WMS2" }) Rows.Add({TEXT("WEAP"), uint32(uint8(S[0])) | uint32(uint8(S[1])) << 8 | uint32(uint8(S[2])) << 16 | uint32(uint8(S[3])) << 24, 0, 0, nullptr}), Keep.Add(TEXT("SOUN"));
    L(TEXT("WEAP"), "CRDT", 12, 0, TEXT("SPEL")); L(TEXT("WEAP"), "VATS", 0, 0, TEXT("SPEL")); L(TEXT("WEAP"), "WMI1", 0, 0, TEXT("IMOD")); L(TEXT("WEAP"), "REPL", 0, 0, TEXT("FLST")); L(TEXT("WEAP"), "EITM", 0, 0, TEXT("ENCH|SPEL"));
    L(TEXT("AMMO"), "DAT2", 4, 0, TEXT("PROJ")); L(TEXT("AMMO"), "DAT2", 12, 0, TEXT("AMMO|MISC")); L(TEXT("ARMO"), "SNAM", 0, 0, TEXT("SOUN")); L(TEXT("ARMO"), "TNAM", 0, 0, TEXT("ARMO")); L(TEXT("ARMO"), "REPL", 0, 0, TEXT("FLST"));
    L(TEXT("PROJ"), "DATA", 16, 0, TEXT("LIGH")); L(TEXT("PROJ"), "DATA", 20, 0, TEXT("LIGH")); L(TEXT("PROJ"), "DATA", 36, 0, TEXT("EXPL")); L(TEXT("PROJ"), "DATA", 40, 0, TEXT("SOUN"));
    // story
    L(TEXT("QUST"), "NAM0", 0, 0, TEXT("QUST")); L(TEXT("QUST"), "QSTA", 0, 0, REF); L(TEXT("DIAL"), "QSTI", 0, 0, TEXT("QUST")); L(TEXT("DIAL"), "INFC", 0, 0, TEXT("INFO"));
    L(TEXT("INFO"), "QSTI", 0, 0, TEXT("QUST")); L(TEXT("INFO"), "TPIC", 0, 0, TEXT("DIAL")); L(TEXT("INFO"), "PNAM", 0, 0, TEXT("INFO")); L(TEXT("INFO"), "NAME", 0, 0, TEXT("DIAL")); L(TEXT("INFO"), "TCLT", 0, 0, TEXT("DIAL")); L(TEXT("INFO"), "TCLF", 0, 0, TEXT("DIAL")); L(TEXT("INFO"), "TCFU", 0, 0, TEXT("INFO"));
    L(TEXT("INFO"), "TRDT", 16, 0, TEXT("SOUN")); L(TEXT("INFO"), "ANAM", 0, 0, TEXT("NPC_|CREA")); L(TEXT("INFO"), "KNAM", 0, 0, TEXT("AVIF|PERK")); L(TEXT("INFO"), "SNAM", 0, 0, TEXT("IDLE")); L(TEXT("INFO"), "LNAM", 0, 0, TEXT("IDLE"));
    L(TEXT("TERM"), "SNAM", 0, 0, TEXT("SOUN")); L(TEXT("TERM"), "PNAM", 0, 0, TEXT("NOTE")); L(TEXT("TERM"), "INAM", 0, 0, TEXT("NOTE")); L(TEXT("TERM"), "TNAM", 0, 0, TEXT("TERM"));
    L(TEXT("MESG"), "INAM", 0, 0, TEXT("MICN")); L(TEXT("ASPC"), "SNAM", 0, 0, TEXT("SOUN")); L(TEXT("ASPC"), "RDAT", 0, 0, TEXT("REGN"));
    L(TEXT("NAVM"), "DATA", 0, 0, TEXT("CELL")); L(TEXT("NAVM"), "NVDP", 0, 8, TEXT("REFR")); L(TEXT("NAVM"), "NVEX", 4, 10, TEXT("NAVM")); L(TEXT("NAVI"), "NVCI", 0, 0, TEXT("NAVM"));
    L(TEXT("LSCR"), "WMI1", 0, 0, TEXT("LSCT"));
    for (const TCHAR* T : { TEXT("RADS"), TEXT("DEHY"), TEXT("HUNG"), TEXT("SLPD") }) L(T, "DATA", 4, 0, TEXT("SPEL"));

    const double Start = FPlatformTime::Seconds();
    TArray<FString> SigNames; TMap<int64, int32> RecSig; const TMap<FString, int32> Counts = Rd.RecordCounts();
    for (const auto& P : Counts) { const int32 Ix = SigNames.Add(P.Key); for (int64 Id : Rd.ListRecords(P.Key)) RecSig.Add(Id, Ix); }
    struct FRes { int64 N = 0, Null = 0, Unres = 0, Good = 0; TMap<FString, int32> Bad; TSet<FString> Ok; TArray<FString> Samples; };
    TArray<FRes> Res; Res.SetNum(Rows.Num());
    for (int32 I = 0; I < Rows.Num(); ++I) { TArray<FString> P; Keep[I].ParseIntoArray(P, TEXT("|")); for (const FString& S : P) Res[I].Ok.Add(S); }
    TMap<FString, TArray<int32>> ByType; for (int32 I = 0; I < Rows.Num(); ++I) ByType.FindOrAdd(FString(Rows[I].Type)).Add(I);
    for (const auto& TP : ByType)
    {
        if (!Only.IsEmpty() && !Only.Contains(TP.Key)) continue;
        for (int64 Id : Rd.ListRecords(TP.Key))
        {
            FNvRecord Rc, Dang; FString E; if (!Rd.ReadRecord(Id, Rc, E)) continue;
            for (const FNvField& F : Rc.Fields)
            {
                const uint32 Sg = NvForms::SigOf(F.Signature);
                for (int32 Ri : TP.Value)
                {
                    if (Rows[Ri].Sub != Sg) continue; FRes& R = Res[Ri];
                    for (int32 O = Rows[Ri].Off; O + 4 <= F.Bytes.Num(); O += Rows[Ri].Stride > 0 ? Rows[Ri].Stride : 4)
                    {
                        const uint32 Raw = NvRead::U32(F.Bytes.GetData() + O);
                        if (!Raw) { ++R.Null; if (Rows[Ri].Stride <= 0) break; continue; }
                        ++R.N; const int64 Tg = Rd.ResolveReference(Rc, Raw); const int32* Sx = Tg ? RecSig.Find(Tg) : nullptr;
                        if (!Sx) { ++R.Unres; if (R.Samples.Num() < 3) R.Samples.Add(FString::Printf(TEXT("%s %08X (%s) raw %08X resolves to %08X, record store says: %s"), *Rc.Signature, uint32(Id), *Rc.Plugin, Raw, uint32(Tg), (Tg && Rd.ReadRecord(Tg, Dang, E)) ? *FString::Printf(TEXT("exists as %s"), *Dang.Signature) : TEXT("no such record"))); } else if (R.Ok.Contains(SigNames[*Sx])) ++R.Good; else ++R.Bad.FindOrAdd(SigNames[*Sx]);
                        if (Rows[Ri].Stride <= 0) break;
                    }
                }
            }
        }
    }
    int32 Pass = 0, Fail = 0, Empty = 0;
    Rep += TEXT("\n== Form-ID landing statistics: record.subrecord@offset -> signature the (resolved) form ID lands on; OK = expected type; PASS needs >= 99% of the IDs that resolve to a record; unresolved = dangling IDs, shown with a sample ==\n");
    for (int32 I = 0; I < Rows.Num(); ++I)
    {
        if (!Only.IsEmpty() && !Only.Contains(Rows[I].Type)) continue;
        const FRes& R = Res[I]; FString Bad; { TArray<TPair<FString, int32>> B; for (const auto& P : R.Bad) B.Add(P); B.Sort([](const TPair<FString, int32>& A, const TPair<FString, int32>& C) { return A.Value > C.Value; }); for (int32 K2 = 0; K2 < B.Num() && K2 < 4; ++K2) Bad += FString::Printf(TEXT(" %s:%d"), *B[K2].Key, B[K2].Value); }
        const int64 Resolved = R.N - R.Unres; const double Pct = Resolved > 0 ? 100.0 * R.Good / Resolved : 100.0; /* IDs that point at no record at all (dangling in the source data) are counted apart */ const bool Okk = Pct >= 99.0;
        if (!R.N) ++Empty; else if (Okk) ++Pass; else { ++Fail; ++BadRows; }
        Rep += FString::Printf(TEXT("%-4s %s@%-3d%s n=%-7lld null=%-6lld unresolved=%-5lld ok=%.2f%% %s expect %s%s\n"), Rows[I].Type, *SigText(Rows[I].Sub), Rows[I].Off, Rows[I].Stride ? *FString::Printf(TEXT("/%d"), Rows[I].Stride) : TEXT(""), R.N, R.Null, R.Unres, Pct, !R.N ? TEXT("EMPTY") : Okk ? TEXT("PASS") : TEXT("FAIL"), *Keep[I], *(Bad.IsEmpty() ? FString() : FString(TEXT("  landed on:")) + Bad));
        if (R.Unres) for (const FString& Sm : R.Samples) Rep += TEXT("      unresolved e.g. ") + Sm + TEXT("\n");
    }
    Rep += FString::Printf(TEXT("Landing summary: %d form-ID fields PASS, %d FAIL, %d never present (%.1fs)\n"), Pass, Fail, Empty, FPlatformTime::Seconds() - Start);
}

// ---- value statistics for enum / flag / float fields
struct FHistRow { const TCHAR* Type; uint32 Sub; int32 Off, Size, Stride, ExactLen; char Kind; const TCHAR* Label; double Max; };
static void HistReport(UNvGameReader& Rd, const TSet<FString>& Only, FString& Rep)
{
    TArray<FHistRow> Rows;
    auto H = [&](const TCHAR* T, const char (&S)[5], int32 Off, int32 Size, char Kind, const TCHAR* Label, double Max = 0, int32 Exact = 0, int32 Stride = 0) { Rows.Add({T, K(S), Off, Size, Stride, Exact, Kind, Label, Max}); };
    H(TEXT("REFR"), "XSCL", 0, 4, 'R', TEXT("scale float"), 20); H(TEXT("REFR"), "DATA", 0, 4, 'R', TEXT("position X"), 1e6); H(TEXT("REFR"), "DATA", 4, 4, 'R', TEXT("position Y"), 1e6); H(TEXT("REFR"), "DATA", 8, 4, 'R', TEXT("position Z"), 1e6);
    H(TEXT("REFR"), "DATA", 12, 4, 'R', TEXT("rotation X rad"), 6.5); H(TEXT("REFR"), "DATA", 16, 4, 'R', TEXT("rotation Y rad"), 6.5); H(TEXT("REFR"), "DATA", 20, 4, 'R', TEXT("rotation Z rad"), 6.5);
    H(TEXT("REFR"), "XTEL", 28, 4, 'F', TEXT("teleport flags")); H(TEXT("REFR"), "XLOC", 0, 1, 'E', TEXT("lock level"), 255); H(TEXT("REFR"), "XLOC", 8, 1, 'F', TEXT("lock flags")); H(TEXT("REFR"), "XESP", 4, 1, 'F', TEXT("enable parent flags"));
    H(TEXT("REFR"), "XRDO", 4, 4, 'E', TEXT("radio broadcast type"), 4); H(TEXT("REFR"), "XPRM", 28, 4, 'E', TEXT("primitive type"), 3); H(TEXT("REFR"), "TNAM", 0, 1, 'E', TEXT("map marker type (2-byte TNAM)"), 14, 2); H(TEXT("REFR"), "FNAM", 0, 1, 'F', TEXT("map marker flags"));
    H(TEXT("REFR"), "XCNT", 0, 4, 'E', TEXT("count"), 100000); H(TEXT("REFR"), "XHLP", 0, 4, 'R', TEXT("health"), 100000); H(TEXT("REFR"), "XRDS", 0, 4, 'R', TEXT("radius"), 100000);
    H(TEXT("CELL"), "DATA", 0, 1, 'F', TEXT("cell flags")); H(TEXT("CELL"), "XCLC", 8, 4, 'F', TEXT("force hide land")); H(TEXT("CELL"), "XCLW", 0, 4, 'R', TEXT("water height"), 1e30);
    H(TEXT("CELL"), "XCLL", 12, 4, 'R', TEXT("fog near"), 1e7); H(TEXT("CELL"), "XCLL", 16, 4, 'R', TEXT("fog far"), 1e7); H(TEXT("CELL"), "XCLL", 28, 4, 'R', TEXT("directional fade"), 100); H(TEXT("CELL"), "XCLL", 32, 4, 'R', TEXT("fog clip distance"), 1e7); H(TEXT("CELL"), "XCLL", 36, 4, 'R', TEXT("fog power"), 100); H(TEXT("CELL"), "LNAM", 0, 4, 'F', TEXT("light template inherit"));
    H(TEXT("LAND"), "DATA", 0, 4, 'F', TEXT("land flags")); H(TEXT("WRLD"), "DATA", 0, 1, 'F', TEXT("world flags")); H(TEXT("WRLD"), "PNAM", 0, 2, 'F', TEXT("parent flags")); H(TEXT("WRLD"), "NAM0", 0, 4, 'R', TEXT("object bounds min X"), 1e7); H(TEXT("WRLD"), "NAM9", 0, 4, 'R', TEXT("object bounds max X"), 1e7); H(TEXT("WRLD"), "DNAM", 0, 4, 'R', TEXT("default land height"), 1e7); H(TEXT("WRLD"), "DNAM", 4, 4, 'R', TEXT("default water height"), 1e7);
    for (int32 I = 0; I < 4; ++I) H(TEXT("CLMT"), "TNAM", I, 1, 'E', TEXT("sunrise/sunset time byte (10 min units, 0..144)"), 144);
    H(TEXT("CLMT"), "TNAM", 4, 1, 'E', TEXT("volatility"), 100); H(TEXT("CLMT"), "TNAM", 5, 1, 'F', TEXT("moon byte"));
    H(TEXT("LIGH"), "DATA", 12, 4, 'F', TEXT("light flags")); H(TEXT("LIGH"), "DATA", 16, 4, 'R', TEXT("falloff exponent"), 100); H(TEXT("LIGH"), "DATA", 20, 4, 'R', TEXT("FOV"), 360); H(TEXT("LIGH"), "DATA", 4, 4, 'E', TEXT("radius"), 100000);
    H(TEXT("DOOR"), "FNAM", 0, 1, 'F', TEXT("door flags")); H(TEXT("CONT"), "DATA", 0, 1, 'F', TEXT("container flags"));
    H(TEXT("NPC_"), "ACBS", 0, 4, 'F', TEXT("ACBS flags")); H(TEXT("NPC_"), "ACBS", 22, 2, 'F', TEXT("template flags")); H(TEXT("CREA"), "ACBS", 0, 4, 'F', TEXT("ACBS flags"));
    H(TEXT("NPC_"), "AIDT", 0, 1, 'E', TEXT("aggression"), 3); H(TEXT("NPC_"), "AIDT", 1, 1, 'E', TEXT("confidence"), 4); H(TEXT("NPC_"), "AIDT", 2, 1, 'E', TEXT("energy"), 100); H(TEXT("NPC_"), "AIDT", 3, 1, 'E', TEXT("responsibility (a number, default 50)"), 100); H(TEXT("NPC_"), "AIDT", 4, 1, 'E', TEXT("mood"), 8); H(TEXT("NPC_"), "AIDT", 14, 1, 'E', TEXT("assistance"), 2); H(TEXT("NPC_"), "AIDT", 15, 1, 'E', TEXT("aggro radius behaviour"), 1);
    for (int32 I = 0; I < 7; ++I) H(TEXT("NPC_"), "DATA", 4 + I, 1, 'E', TEXT("SPECIAL byte"), 10, 11);
    H(TEXT("CREA"), "DATA", 0, 1, 'E', TEXT("creature type"), 7); H(TEXT("CREA"), "AIDT", 0, 1, 'E', TEXT("aggression"), 3); H(TEXT("CREA"), "AIDT", 4, 1, 'E', TEXT("mood"), 8);
    H(TEXT("FACT"), "DATA", 0, 1, 'F', TEXT("faction flags 1")); H(TEXT("FACT"), "DATA", 1, 1, 'F', TEXT("faction flags 2")); H(TEXT("FACT"), "XNAM", 8, 4, 'E', TEXT("combat reaction"), 3, 0, 12); H(TEXT("RACE"), "XNAM", 8, 4, 'E', TEXT("combat reaction"), 3, 0, 12);
    H(TEXT("LVLI"), "LVLD", 0, 1, 'E', TEXT("chance none"), 100); H(TEXT("LVLI"), "LVLF", 0, 1, 'F', TEXT("leveled flags")); H(TEXT("LVLN"), "LVLF", 0, 1, 'F', TEXT("leveled flags")); H(TEXT("LVLC"), "LVLF", 0, 1, 'F', TEXT("leveled flags"));
    H(TEXT("PACK"), "PKDT", 0, 4, 'F', TEXT("package general flags")); H(TEXT("PACK"), "PKDT", 4, 1, 'E', TEXT("package type"), 16); H(TEXT("PACK"), "PKDT", 6, 2, 'F', TEXT("behaviour flags")); H(TEXT("PACK"), "PKDT", 8, 2, 'F', TEXT("type specific flags")); H(TEXT("PACK"), "PLDT", 0, 4, 'E', TEXT("location type"), 7); H(TEXT("PACK"), "PTDT", 0, 4, 'E', TEXT("target type"), 3); H(TEXT("PACK"), "PSDT", 1, 1, 'E', TEXT("day of week"), 10); H(TEXT("PACK"), "PKDD", 16, 4, 'E', TEXT("dialogue type"), 1);
    H(TEXT("WEAP"), "DNAM", 0, 4, 'E', TEXT("animation type"), 30); H(TEXT("WEAP"), "DNAM", 12, 1, 'F', TEXT("weapon flags 1")); H(TEXT("WEAP"), "DNAM", 13, 1, 'E', TEXT("grip animation"), 255); H(TEXT("WEAP"), "DNAM", 56, 4, 'F', TEXT("weapon flags 2")); H(TEXT("WEAP"), "DNAM", 104, 4, 'E', TEXT("skill actor value (-1 or 32..45)"), 45); H(TEXT("WEAP"), "DNAM", 120, 4, 'E', TEXT("resist type actor value"), 100);
    H(TEXT("WEAP"), "DNAM", 168, 4, 'E', TEXT("strength requirement"), 10); H(TEXT("AMMO"), "DATA", 4, 1, 'F', TEXT("ammo flags")); H(TEXT("ARMO"), "DNAM", 2, 2, 'F', TEXT("bytes 2..3 (padding in the game struct, flags in fopdoc)")); H(TEXT("ARMO"), "DNAM", 8, 2, 'F', TEXT("bytes 8..9 (flags + subtype in the game struct)")); H(TEXT("ARMA"), "DNAM", 2, 2, 'F', TEXT("bytes 2..3 (xEdit: ARMA flags)")); H(TEXT("ARMA"), "DNAM", 8, 2, 'F', TEXT("bytes 8..9"));
    H(TEXT("QUST"), "DATA", 0, 1, 'F', TEXT("quest flags")); H(TEXT("QUST"), "DATA", 1, 1, 'E', TEXT("priority"), 100); H(TEXT("QUST"), "QSDT", 0, 1, 'F', TEXT("stage flags")); H(TEXT("DIAL"), "DATA", 0, 1, 'E', TEXT("topic type"), 7);
    H(TEXT("INFO"), "DATA", 0, 1, 'E', TEXT("info type"), 7); H(TEXT("INFO"), "DATA", 1, 1, 'E', TEXT("next speaker"), 2); H(TEXT("INFO"), "DATA", 2, 2, 'F', TEXT("info flags")); H(TEXT("INFO"), "TRDT", 0, 4, 'E', TEXT("emotion type"), 7); H(TEXT("INFO"), "TRDT", 4, 4, 'E', TEXT("emotion value"), 100); H(TEXT("INFO"), "DNAM", 0, 4, 'E', TEXT("speech challenge"), 5);
    H(TEXT("SOUN"), "SNDD", 4, 4, 'F', TEXT("sound flags")); H(TEXT("SOUN"), "SNDD", 0, 1, 'E', TEXT("raw min attenuation"), 255); H(TEXT("SOUN"), "SNDD", 1, 1, 'E', TEXT("raw max attenuation"), 255); H(TEXT("SOUN"), "RNAM", 0, 1, 'E', TEXT("random chance"), 100);
    H(TEXT("WTHR"), "DATA", 11, 1, 'F', TEXT("classification flags")); H(TEXT("WTHR"), "LNAM", 0, 4, 'E', TEXT("cloud layer count"), 4); H(TEXT("WTHR"), "FNAM", 0, 4, 'R', TEXT("fog day near"), 1e7); H(TEXT("WTHR"), "FNAM", 4, 4, 'R', TEXT("fog day far"), 1e7); H(TEXT("WTHR"), "FNAM", 8, 4, 'R', TEXT("fog night near"), 1e7); H(TEXT("WTHR"), "FNAM", 12, 4, 'R', TEXT("fog night far"), 1e7); H(TEXT("WTHR"), "FNAM", 16, 4, 'R', TEXT("fog day power"), 100); H(TEXT("WTHR"), "FNAM", 20, 4, 'R', TEXT("fog night power"), 100);
    H(TEXT("REGN"), "RDAT", 0, 4, 'E', TEXT("region data type"), 8); H(TEXT("TXST"), "DNAM", 0, 2, 'F', TEXT("texture set flags")); H(TEXT("GLOB"), "FNAM", 0, 1, 'E', TEXT("global type char"), 255); H(TEXT("MESG"), "DNAM", 0, 4, 'F', TEXT("message flags")); H(TEXT("TERM"), "DNAM", 1, 1, 'F', TEXT("terminal flags"));
    Rep += TEXT("\n== Value statistics (E = enum histogram, F = bits ever set, R = float range); '!' marks values outside the documented range ==\n");
    TMap<FString, TArray<int32>> ByType; for (int32 I = 0; I < Rows.Num(); ++I) ByType.FindOrAdd(FString(Rows[I].Type)).Add(I);
    struct FAcc { int64 N = 0, Out = 0; uint32 Or = 0; TMap<int64, int64> Hist; double Min = 1e300, MaxV = -1e300; int64 Nan = 0; };
    TArray<FAcc> Acc; Acc.SetNum(Rows.Num());
    for (const auto& TP : ByType)
    {
        if (!Only.IsEmpty() && !Only.Contains(TP.Key)) continue;
        for (int64 Id : Rd.ListRecords(TP.Key))
        {
            FNvRecord Rc; FString E; if (!Rd.ReadRecord(Id, Rc, E)) continue;
            for (const FNvField& F : Rc.Fields)
            {
                const uint32 Sg = NvForms::SigOf(F.Signature);
                for (int32 Ri : TP.Value)
                {
                    const FHistRow& Hr = Rows[Ri]; if (Hr.Sub != Sg || (Hr.ExactLen && F.Bytes.Num() != Hr.ExactLen)) continue; FAcc& A = Acc[Ri];
                    for (int32 O = Hr.Off; O + Hr.Size <= F.Bytes.Num(); O += Hr.Stride > 0 ? Hr.Stride : 1)
                    {
                        const uint8* D = F.Bytes.GetData() + O; ++A.N;
                        if (Hr.Kind == 'R') { const float V = NvRead::F32(D); if (!FMath::IsFinite(V)) ++A.Nan; else { A.Min = FMath::Min<double>(A.Min, V); A.MaxV = FMath::Max<double>(A.MaxV, V); if (FMath::Abs(V) > Hr.Max && !(Hr.Max >= 1e29)) ++A.Out; } }
                        else { const int64 V = Hr.Size == 1 ? int64(D[0]) : Hr.Size == 2 ? int64(NvRead::U16(D)) : int64(NvRead::U32(D)); if (Hr.Kind == 'F') A.Or |= uint32(V); else { A.Hist.FindOrAdd(V) += 1; if (Hr.Max > 0 && V > Hr.Max) ++A.Out; } }
                        if (Hr.Stride <= 0) break;
                    }
                }
            }
        }
    }
    for (int32 I = 0; I < Rows.Num(); ++I)
    {
        if (!Only.IsEmpty() && !Only.Contains(Rows[I].Type)) continue; const FHistRow& Hr = Rows[I]; const FAcc& A = Acc[I];
        FString Line = FString::Printf(TEXT("%-4s %s@%-3d %-44s n=%-7lld "), Hr.Type, *SigText(Hr.Sub), Hr.Off, Hr.Label, A.N);
        if (Hr.Kind == 'R') Line += FString::Printf(TEXT("min %.4g max %.4g notfinite %lld%s"), A.N ? A.Min : 0.0, A.N ? A.MaxV : 0.0, A.Nan, A.Out ? *FString::Printf(TEXT("  ! %lld beyond +-%g"), A.Out, Hr.Max) : TEXT(""));
        else if (Hr.Kind == 'F') Line += FString::Printf(TEXT("bits ever set 0x%X"), A.Or);
        else { TArray<TPair<int64, int64>> V; for (const auto& P : A.Hist) V.Add(P); V.Sort([](const TPair<int64, int64>& X, const TPair<int64, int64>& Y) { return X.Key < Y.Key; }); Line += FString::Printf(TEXT("%d distinct:"), V.Num()); for (int32 K2 = 0; K2 < V.Num() && K2 < 18; ++K2) Line += FString::Printf(TEXT(" %lld x%lld"), V[K2].Key, V[K2].Value); if (V.Num() > 18) Line += TEXT(" ..."); if (A.Out) Line += FString::Printf(TEXT("  ! %lld above %g"), A.Out, Hr.Max); }
        Rep += Line + TEXT("\n");
    }
    // ARMO/ARMA DNAM: is the 'modulates voice' bit at byte 2 (fopdoc, ARMA in xEdit) or at byte 8 (game struct ArmorData.cFlags, ARMO in xEdit)?
    for (const TCHAR* T : { TEXT("ARMO"), TEXT("ARMA") })
    {
        if (!Only.IsEmpty() && !Only.Contains(T)) continue; int32 Tot = 0, B2 = 0, B8 = 0, Both = 0;
        for (int64 Id : Rd.ListRecords(T)) { FNvRecord Rc; FString E; if (!Rd.ReadRecord(Id, Rc, E)) continue; for (const FNvField& F : Rc.Fields) if (F.Signature == TEXT("DNAM") && F.Bytes.Num() >= 10) { ++Tot; const bool X2 = (F.Bytes[2] & 1) != 0, X8 = (F.Bytes[8] & 1) != 0; B2 += X2; B8 += X8; Both += (X2 && X8); } }
        Rep += FString::Printf(TEXT("%s DNAM modulates-voice bit: records with >= 10 bytes %d, bit at byte 2 set %d, bit at byte 8 set %d, both %d\n"), T, Tot, B2, B8, Both);
    }
}

// ---- spot values with an independent answer
static void SpotValues(UNvGameReader& Rd, const TSet<FString>& Only, FString& Rep, int32& Mismatches)
{
    auto Want = [&](const char* Sig) { return Only.IsEmpty() || Only.Contains(FString(Sig)); };
    FString E; int32 Match = 0, Miss = 0, None = 0; FNvRecord Rc;
    Rep += TEXT("\n== Spot values: this reader vs an answer obtained WITHOUT it (match / MISMATCH / no independent answer) ==\n");
    auto Row = [&](const FString& What, const FString& Mine, const FString& Theirs, const TCHAR* Src)
    {
        const bool Same = Mine.Equals(Theirs, ESearchCase::IgnoreCase); (Same ? Match : Miss) += 1; if (!Same) ++Mismatches;
        Rep += FString::Printf(TEXT("%-9s %-52s mine=%-26s theirs=%-26s %s\n"), Same ? TEXT("match") : TEXT("MISMATCH"), *What, *Mine, *Theirs, Src);
    };
    auto Num = [&](const FString& What, double Mine, double Theirs, const TCHAR* Src) { const bool Same = FMath::Abs(Mine - Theirs) < 0.0051; (Same ? Match : Miss) += 1; if (!Same) ++Mismatches; Rep += FString::Printf(TEXT("%-9s %-52s mine=%-26s theirs=%-26s %s\n"), Same ? TEXT("match") : TEXT("MISMATCH"), *What, *FString::Printf(TEXT("%.4g"), Mine), *FString::Printf(TEXT("%.4g"), Theirs), Src); };
    auto Nope = [&](const FString& What, const FString& Mine, const TCHAR* Why) { ++None; Rep += FString::Printf(TEXT("%-9s %-52s mine=%-26s %s\n"), TEXT("no answer"), *What, *Mine, Why); };
    // game8 ID lists: FormID -> record type and name (independent: a web guide, not this reader)
    struct FId { uint32 Id; const TCHAR* Sig; const TCHAR* Name; };
    const TCHAR* G8W = TEXT("https://game8.co/games/Fallout-New-Vegas/archives/456763");
    static const FId Weapons[] = { {0xE3778, TEXT("WEAP"), TEXT("9mm Pistol")}, {0x7EA24, TEXT("WEAP"), TEXT("Varmint Rifle")}, {0x434F, TEXT("WEAP"), TEXT("10mm Pistol")}, {0x8F216, TEXT("WEAP"), TEXT(".357 Magnum Revolver")}, {0x8F215, TEXT("WEAP"), TEXT(".44 Magnum Revolver")},
        {0x4333, TEXT("WEAP"), TEXT("Hunting Rifle")}, {0xE9C3B, TEXT("WEAP"), TEXT("Service Rifle")}, {0x8F21E, TEXT("WEAP"), TEXT("Assault Carbine")}, {0x8F21A, TEXT("WEAP"), TEXT("Cowboy Repeater")}, {0x8ED0C, TEXT("WEAP"), TEXT("Lever-Action Shotgun")},
        {0x434C, TEXT("WEAP"), TEXT("Sawed-Off Shotgun")}, {0x4351, TEXT("WEAP"), TEXT("Sledgehammer")}, {0x421C, TEXT("WEAP"), TEXT("Baseball Bat")}, {0x4326, TEXT("WEAP"), TEXT("Combat Knife")}, {0x13316D, TEXT("WEAP"), TEXT("Cattle Prod")},
        {0x4344, TEXT("WEAP"), TEXT("Plasma Rifle")}, {0x4335, TEXT("WEAP"), TEXT("Laser Pistol")}, {0x4330, TEXT("WEAP"), TEXT("Frag Grenade")}, {0x4352, TEXT("WEAP"), TEXT("Super Sledge")}, {0x15FE44, TEXT("WEAP"), TEXT("Chainsaw")} };
    const TCHAR* G8A = TEXT("https://game8.co/games/Fallout-New-Vegas/archives/456764");
    static const FId Armors[] = { {0x20423, TEXT("ARMO"), TEXT("Leather Armor")}, {0x1264FE, TEXT("ARMO"), TEXT("Leather Armor, Reinforced")}, {0x20420, TEXT("ARMO"), TEXT("Combat Armor")}, {0x126500, TEXT("ARMO"), TEXT("Combat Armor, Reinforced")}, {0x3307F, TEXT("ARMO"), TEXT("Metal Armor")},
        {0x34123, TEXT("ARMO"), TEXT("Merc Troublemaker Outfit")}, {0x104184, TEXT("ARMO"), TEXT("Vault 21 Jumpsuit")}, {0x1EA6D, TEXT("ARMO"), TEXT("Pre-War Casualwear")}, {0x1258C2, TEXT("ARMO"), TEXT("Formal Wear")}, {0x20426, TEXT("ARMO"), TEXT("Combat Helmet")}, {0x14722A, TEXT("ARMO"), TEXT("Combat Helmet, Reinforced")}, {0xE674B, TEXT("ARMO"), TEXT("Great Khan Armored Leather")} };
    const TCHAR* G8C = TEXT("https://game8.co/games/Fallout-New-Vegas/archives/456767");
    static const FId Chems[] = { {0x15169, TEXT("ALCH"), TEXT("Stimpak")}, {0xCCEF2, TEXT("ALCH"), TEXT("Super Stimpak")}, {0x15167, TEXT("ALCH"), TEXT("RadAway")}, {0x15168, TEXT("ALCH"), TEXT("Rad-X")}, {0xCB05C, TEXT("ALCH"), TEXT("Doctor's Bag")}, {0x50F8F, TEXT("ALCH"), TEXT("Med-X")},
        {0x15163, TEXT("ALCH"), TEXT("Buffout")}, {0x15164, TEXT("ALCH"), TEXT("Jet")}, {0x15166, TEXT("ALCH"), TEXT("Psycho")}, {0x15165, TEXT("ALCH"), TEXT("Mentats")}, {0xCB5A9, TEXT("ALCH"), TEXT("Fixer")}, {0x1519E, TEXT("ALCH"), TEXT("Nuka-Cola")}, {0x103B1E, TEXT("ALCH"), TEXT("Sunset Sarsaparilla")}, {0x38E0C, TEXT("ALCH"), TEXT("Cave Fungus")}, {0x136A1D, TEXT("ALCH"), TEXT("Healing Powder")} };
    const TCHAR* G8Q = TEXT("https://game8.co/games/Fallout-New-Vegas/archives/456765");
    static const FId Quests[] = { {0x105998, TEXT("QUST"), TEXT("A Valuable Lesson")}, {0x140C3B, TEXT("QUST"), TEXT("Aba Daba Honeymoon")}, {0x104C1C, TEXT("QUST"), TEXT("Ain't That a Kick in the Head")}, {0x154234, TEXT("QUST"), TEXT("All or Nothing")}, {0x1083DE, TEXT("QUST"), TEXT("Ant Misbehavin'")},
        {0x10A214, TEXT("QUST"), TEXT("Back in the Saddle")}, {0x10D2C6, TEXT("QUST"), TEXT("Beyond the Beef")}, {0x15D912, TEXT("QUST"), TEXT("By a Campfire on the Trail")}, {0x80664, TEXT("QUST"), TEXT("Come Fly With Me")}, {0x10E1DC, TEXT("QUST"), TEXT("Debt Collector")}, {0x134498, TEXT("QUST"), TEXT("Eye for an Eye")},
        {0x15EC5B, TEXT("QUST"), TEXT("Run Goodsprings Run")}, {0x15ECC9, TEXT("QUST"), TEXT("Sunshine Boogie")}, {0x10E1DB, TEXT("QUST"), TEXT("Wang Dang Atomic Tango")}, {0x104EAE, TEXT("QUST"), TEXT("Ghost Town Gunfight")}, {0x842DD, TEXT("QUST"), TEXT("They Went That-a-Way")} };
    const TCHAR* G8P = TEXT("https://game8.co/games/Fallout-New-Vegas/archives/456713");
    static const FId Perks[] = { {0x1361B4, TEXT("PERK"), TEXT("Confirmed Bachelor")}, {0x1361B3, TEXT("PERK"), TEXT("Cherchez La Femme")}, {0x44CB1, TEXT("PERK"), TEXT("Intense Training")}, {0x94EB9, TEXT("PERK"), TEXT("Lady Killer")}, {0x94EB8, TEXT("PERK"), TEXT("Black Widow")}, {0x1377FD, TEXT("PERK"), TEXT("Rapid Reload")} };
    static const uint32 AmmoIds[] = { 0x7EA27, 0x13E439, 0x8ED02, 0x2937E, 0x121133, 0x8ECFF, 0x6B53C, 0x4241, 0x8ECF5, 0x1429CF, 0xE86F2, 0x96C40, 0x7EA26, 0x4240, 0x140A9F, 0x6B53D, 0x8ED03, 0x160C40, 0x29364, 0x20772, 0x4485, 0x20799, 0x29383, 0x2935B, 0x29371 };
    const TCHAR* G8M = TEXT("https://game8.co/games/Fallout-New-Vegas/archives/456770");
    auto IdRows = [&](const FId* L, int32 N, const TCHAR* Url)
    {
        for (int32 I = 0; I < N; ++I)
        {
            const FId& R = L[I]; if (!Want(TCHAR_TO_ANSI(R.Sig))) continue;
            FNvRecord X; if (!Rd.ReadRecord(R.Id, X, E)) { Row(FString::Printf(TEXT("%08X %s"), R.Id, R.Name), TEXT("record not found"), FString::Printf(TEXT("%s %s"), R.Sig, R.Name), Url); continue; }
            Row(FString::Printf(TEXT("%08X is %s, name"), R.Id, R.Sig), FString::Printf(TEXT("%s \"%s\""), *X.Signature, *X.Name), FString::Printf(TEXT("%s \"%s\""), R.Sig, R.Name), Url);
        }
    };
    IdRows(Weapons, UE_ARRAY_COUNT(Weapons), G8W); IdRows(Armors, UE_ARRAY_COUNT(Armors), G8A); IdRows(Chems, UE_ARRAY_COUNT(Chems), G8C); IdRows(Quests, UE_ARRAY_COUNT(Quests), G8Q); IdRows(Perks, UE_ARRAY_COUNT(Perks), G8P);
    if (Want("AMMO")) for (uint32 Id : AmmoIds) { FNvRecord X; Row(FString::Printf(TEXT("%08X is AMMO"), Id), Rd.ReadRecord(Id, X, E) ? X.Signature : FString(TEXT("not found")), TEXT("AMMO"), G8M); }
    // game8 stat pages
    const TCHAR* U9 = TEXT("https://game8.co/games/Fallout-New-Vegas/archives/454586"); const TCHAR* UV = TEXT("https://game8.co/games/Fallout-New-Vegas/archives/454610");
    // a WEAP ammo slot (NAM0) is an AMMO or a FLST of AMMO; true when that ammo is the one or inside the list
    auto AmmoOk = [&](int64 Slot, int64 Wanted) -> FString
    {
        if (Slot == Wanted) return TEXT("yes"); FNvRecord Lr; FFormList Fl; if (Rd.ReadRecord(Slot, Lr, E) && NvReadFormList(Rd, Lr, Fl, E)) return Fl.Forms.Contains(Wanted) ? TEXT("yes") : TEXT("no, list ") + FString::Printf(TEXT("%08X"), uint32(Slot));
        return FString::Printf(TEXT("no, %08X"), uint32(Slot));
    };
    if (Want("WEAP"))
    {
        FNvRecord X; FWeapon W;
        if (Rd.ReadRecord(0xE3778, X, E) && NvReadWeapon(Rd, X, W, E))
        {
            Num(TEXT("9mm Pistol base damage"), W.BaseDamage, 16, U9); Num(TEXT("9mm Pistol weight"), W.Weight, 1.5, U9); Num(TEXT("9mm Pistol health"), W.Health, 150, U9); Num(TEXT("9mm Pistol value"), W.Value, 100, U9); Num(TEXT("9mm Pistol clip size"), W.ClipSize, 13, U9);
            Num(TEXT("9mm Pistol strength requirement"), W.Dnam.StrengthReq, 2, U9); Num(TEXT("9mm Pistol skill requirement"), W.Dnam.SkillReq, 0, U9); Row(TEXT("9mm Pistol ammo list contains 9mm Standard"), AmmoOk(W.Ammo, 0x8ED03), TEXT("yes"), U9); Num(TEXT("9mm Pistol crit multiplier"), W.CritPercentMult, 1, U9); Num(TEXT("9mm Pistol spread (game8 \"Spread\" = min spread)"), W.Dnam.MinSpread, 0.7, U9);
            Num(TEXT("9mm Pistol critical damage"), W.CritDamage, 16, U9);
        }
        if (Rd.ReadRecord(0x7EA24, X, E) && NvReadWeapon(Rd, X, W, E))
        {
            Num(TEXT("Varmint Rifle base damage"), W.BaseDamage, 18, UV); Num(TEXT("Varmint Rifle weight"), W.Weight, 5.5, UV); Num(TEXT("Varmint Rifle value"), W.Value, 75, UV); Num(TEXT("Varmint Rifle clip size"), W.ClipSize, 5, UV);
            Row(TEXT("Varmint Rifle ammo list contains 5.56mm Standard"), AmmoOk(W.Ammo, 0x4240), TEXT("yes"), UV); Num(TEXT("Varmint Rifle spread (game8 \"Spread\" = min spread)"), W.Dnam.MinSpread, 0.02, UV); Num(TEXT("Varmint Rifle skill requirement"), W.Dnam.SkillReq, 0, UV);
        }
    }
    if (Want("ARMO"))
    {
        struct FA { uint32 Id; const TCHAR* Name; double Dt, Weight, Value, Health; const TCHAR* Url; };
        static const FA A[] = { {0x20423, TEXT("Leather Armor"), 6, 15, 160, 150, TEXT("https://game8.co/games/Fallout-New-Vegas/archives/455635")}, {0x1264FE, TEXT("Leather Armor, Reinforced"), 10, 15, 1200, 250, TEXT("https://game8.co/games/Fallout-New-Vegas/archives/455636")},
            {0x14722A, TEXT("Combat Helmet, Reinforced"), 4, 3, 1000, 50, TEXT("https://game8.co/games/Fallout-New-Vegas/archives/455705")}, {0xE674B, TEXT("Great Khan Armored Leather"), 8, 7, 100, 100, TEXT("https://game8.co/games/Fallout-New-Vegas/archives/455574")} };
        for (const FA& Ar : A) { FNvRecord X; FArmor R; if (!Rd.ReadRecord(Ar.Id, X, E) || !NvReadArmor(Rd, X, R, E)) continue;
            Num(FString(Ar.Name) + TEXT(" damage threshold"), R.DamageThreshold, Ar.Dt, Ar.Url); Num(FString(Ar.Name) + TEXT(" weight"), R.Weight, Ar.Weight, Ar.Url); Num(FString(Ar.Name) + TEXT(" value"), R.Value, Ar.Value, Ar.Url); Num(FString(Ar.Name) + TEXT(" health"), R.HealthOrMaxCondition, Ar.Health, Ar.Url); }
        FNvRecord X; FArmor R; if (Rd.ReadRecord(0x1EA6D, X, E) && NvReadArmor(Rd, X, R, E)) { const TCHAR* Up = TEXT("https://game8.co/games/Fallout-New-Vegas/archives/455648"); Num(TEXT("Pre-War Casualwear weight"), R.Weight, 2, Up); Num(TEXT("Pre-War Casualwear value"), R.Value, 8, Up); Num(TEXT("Pre-War Casualwear health"), R.HealthOrMaxCondition, 100, Up); }
    }
    // no independent answer found (web guides blocked or silent): shown so a human can check them against xEdit or the GECK
    if (Want("NPC_") && FindByEditorId(Rd, TEXT("NPC_"), TEXT("DocMitchell"), Rc, true))
    {
        FActor A; if (NvReadActor(Rd, Rc, A, E))
            Nope(FString::Printf(TEXT("%s %08X (%s) SPECIAL/level/race"), *Rc.EditorId, uint32(Rc.FormId), *Rc.Name), FString::Printf(TEXT("S%d P%d E%d C%d I%d A%d L%d lvl %d race %08X"), A.Special[0], A.Special[1], A.Special[2], A.Special[3], A.Special[4], A.Special[5], A.Special[6], A.LevelRaw, uint32(A.Race)), TEXT("fandom/nukapedia pages answer HTTP 402 to automated clients; xEdit would not start headless"));
        if (Want("ACHR")) for (int64 Id : Rd.ListRecords(TEXT("ACHR")))
        {
            FNvRecord Ar; if (!Rd.ReadRecord(Id, Ar, E)) continue; FRef Rf; if (!NvReadRef(Rd, Ar, Rf, E) || Rf.Base != Rc.FormId) continue;
            Nope(FString::Printf(TEXT("placed ref %08X of %s position/rotation/scale"), uint32(Id), *Rc.EditorId), FString::Printf(TEXT("X=%.3f Y=%.3f Z=%.3f rot(rad) %.4f %.4f %.4f scale %.2f cell %08X"), Rf.Position.X, Rf.Position.Y, Rf.Position.Z, Rf.RotationRadians.X, Rf.RotationRadians.Y, Rf.RotationRadians.Z, Rf.Scale, uint32(Ar.CellId)), TEXT("no published coordinates found; layout itself is CODE (TransformLoad)"));
            break;
        }
    }
    if (Want("CELL") && FindByEditorId(Rd, TEXT("CELL"), TEXT("Goodsprings"), Rc))
    { FCell Ce; if (NvReadCell(Rd, Rc, Ce, E)) Nope(FString::Printf(TEXT("cell %08X %s grid/flags/lighting"), uint32(Rc.FormId), *Ce.EditorId), FString::Printf(TEXT("grid %d,%d flags %02X %s water %s"), Ce.GridX, Ce.GridY, Ce.Flags, Ce.Lighting ? TEXT("lit") : TEXT("unlit"), Ce.WaterHeight ? *FString::Printf(TEXT("%.1f"), *Ce.WaterHeight) : TEXT("none")), TEXT("no independent answer")); }
    if (Want("QUST") && FindByEditorId(Rd, TEXT("QUST"), TEXT("VCG01"), Rc))
    { FQuest Q; if (NvReadQuest(Rd, Rc, Q, E)) Nope(FString::Printf(TEXT("quest VCG01 %08X"), uint32(Rc.FormId)), FString::Printf(TEXT("\"%s\" flags %02X priority %d, %d stages, %d objectives"), *Q.Name, Q.QuestFlags, Q.Priority, Q.Stages.Num(), Q.Objectives.Num()), TEXT("no independent answer")); }
    Rep += FString::Printf(TEXT("Spot value summary: %d match, %d MISMATCH, %d with no independent answer\n"), Match, Miss, None);
}

static bool RunFormsCheck(UNvGameReader& Rd, const FString& Params, FString& Report)
{
    const double Start = FPlatformTime::Seconds();
    FString TypesArg; FParse::Value(*Params, TEXT("Types="), TypesArg); int32 MaxPer = 0; FParse::Value(*Params, TEXT("Max="), MaxPer);
    TSet<FString> Only; { TArray<FString> L; TypesArg.ParseIntoArray(L, TEXT(",")); for (const FString& S : L) Only.Add(S); }
    struct FStat { int32 Records = 0, Ok = 0, Failed = 0, ReaderFailed = 0; TArray<FString> Fails; };
    TMap<FString, FStat> Stats; TMap<FString, int32> Unparsed; TArray<FString> ReaderFails; TMap<FString, int32> NotTyped;
    TArray<FString> Sigs; const TMap<FString, int32> Counts = Rd.RecordCounts(); Counts.GetKeys(Sigs); Sigs.Sort();
    int32 Total = 0, Done = 0, KnownBad = 0, Failures = 0; for (const auto& P : Counts) Total += P.Value;
    for (const FString& Sig : Sigs)
    {
        const FReg::FFn* Fn = FReg::All().Find(Sig);
        if (!Fn) { NotTyped.Add(Sig, Counts[Sig]); continue; }
        if (!Only.IsEmpty() && !Only.Contains(Sig)) continue;
        FStat& St = Stats.Add(Sig); int32 N = 0;
        for (int64 Id : Rd.ListRecords(Sig))
        {
            if (MaxPer > 0 && N++ >= MaxPer) break;
            ++St.Records; ++Done; FNvRecord Rc; FString Err;
            if (!Rd.ReadRecord(Id, Rc, Err))
            {
                if (Sig == TEXT("LAND") && uint32(Id) == 0x00150FC0u) ++KnownBad; else { ++St.ReaderFailed; ++Failures; }
                ReaderFails.Add(FString::Printf(TEXT("%s:%08X %s%s"), *Sig, uint32(Id), *Err, (Sig == TEXT("LAND") && uint32(Id) == 0x00150FC0u) ? TEXT("  [known bad source record, reader checksum, not counted]") : TEXT("")));
                continue;
            }
            TArray<FNvField> Un; const bool Ok = (*Fn)(Rd, Rc, Un, Err);
            if (Ok) ++St.Ok; else { ++St.Failed; ++Failures; if (St.Fails.Num() < 20) St.Fails.Add(FString::Printf(TEXT("%s:%08X %s"), *Sig, uint32(Id), *Err)); }
            for (const FNvField& F : Un) ++Unparsed.FindOrAdd(Sig + TEXT(".") + SafeSig(F.Signature));
            if ((Done % 25000) == 0) UE_LOG(LogTemp, Display, TEXT("Forms check: %d / %d records, %.0fs"), Done, Total, FPlatformTime::Seconds() - Start);
        }
    }
    FString& Rep = Report;
    Rep += FString::Printf(TEXT("New Vegas typed forms check\nPlugins: %s\nRecords in store: %d, run through the typed readers: %d, %.1fs\n\n"), *FString::Join(Rd.Plugins, TEXT(", ")), Total, Done, FPlatformTime::Seconds() - Start);
    Rep += TEXT("== Per type: records / decoded OK / failed / reader-failed ==\n");
    for (const FString& Sig : Sigs) if (const FStat* St = Stats.Find(Sig)) Rep += FString::Printf(TEXT("%-5s %7d %7d %5d %5d\n"), *Sig, St->Records, St->Ok, St->Failed, St->ReaderFailed);
    Rep += TEXT("\n== Failures (first 20 per type) ==\n"); bool Any = false;
    for (const FString& Sig : Sigs) if (const FStat* St = Stats.Find(Sig)) for (const FString& L : St->Fails) { Rep += L + TEXT("\n"); Any = true; }
    if (!Any) Rep += TEXT("none\n");
    Rep += TEXT("\n== Records the reader itself could not open (not a forms failure unless marked) ==\n");
    for (int32 I = 0; I < ReaderFails.Num() && I < 20; ++I) Rep += ReaderFails[I] + TEXT("\n");
    if (ReaderFails.IsEmpty()) Rep += TEXT("none\n");
    Rep += TEXT("\n== Subrecords left in Unparsed (the honest to-do list): TYPE.SIG count ==\n");
    TArray<TPair<FString, int32>> U; for (const auto& P : Unparsed) U.Add(P); U.Sort([](const TPair<FString, int32>& A, const TPair<FString, int32>& B) { return A.Value > B.Value || (A.Value == B.Value && A.Key < B.Key); });
    for (const auto& P : U) Rep += FString::Printf(TEXT("%-12s %d\n"), *P.Key, P.Value);
    if (U.IsEmpty()) Rep += TEXT("none\n");
    Rep += TEXT("\n== Not typed yet (record counts) ==\n"); int32 NT = 0;
    for (const auto& P : NotTyped) { Rep += FString::Printf(TEXT("%-5s %d\n"), *P.Key, P.Value); ++NT; }
    if (!NT) Rep += TEXT("none\n");
    ProofReport(Rep);
    int32 BadLanding = 0, Mismatches = 0;
    LandingReport(Rd, Only, Rep, BadLanding);
    HistReport(Rd, Only, Rep);
    SpotValues(Rd, Only, Rep, Mismatches);
    Failures += BadLanding + Mismatches;   // a form-ID field that lands on the wrong record type, or a spot value that disagrees with the independent answer, is a reader bug
    Rep += FString::Printf(TEXT("\nRESULT: %s (%d failures incl. %d form-ID landing fields below 99%% and %d spot-value mismatches, %d known-bad source record skipped)\n"), Failures == 0 ? TEXT("PASS") : TEXT("FAIL"), Failures, BadLanding, Mismatches, KnownBad);
    return Failures == 0;
}
static FNvCheck GFormsCheck(TEXT("Forms"), &RunFormsCheck);
}  // namespace NvForms
