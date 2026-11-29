// NvFormsActors.cpp: NPC_ CREA RACE FACT CLAS LVLN/LVLC/LVLI PACK CSTY EYES HAIR HDPT VTYP BPTD IDLE ANIO.
// Layouts: tools/reference/wbDefinitionsFNV.pas; the decompile's actor loaders are TESCreature::LoadForm 0x005f7ec0, TESHair::LoadForm 0x005fdcb0,
// TESIdleForm::LoadForm 0x005fe810, TESClass::Load 0x005f6930, TESEyes::Load 0x005fc220, BGSVoiceType::Load 0x005f01a0, TESCombatStyle::Load 0x00505180,
// BGSBodyPartData::LoadForm 0x005e4d80, BGSHeadPart::Load 0x005e7530, TESObjectANIO::LoadForm 0x00511b20, TESLevCharacter::LoadForm 0x0050a930, TESLevCreature::Load 0x0050af60.
#include "NvForms.h"

namespace NvForms
{
#define NVH [&](FCtx& X, uint32 S, const FNvField& F, int32 Idx) -> bool

// NIFZ / KFFZ: consecutive zero-terminated strings.
static void StringList(FCur& C, TArray<FString>& Out)
{
    while (C.More())
    {
        int32 End = C.P; while (End < C.N && C.D[End]) ++End;
        Out.Add(NvRead::Cp1252(C.D + C.P, End - C.P)); C.P = FMath::Min(C.N, End + 1);
    }
}

// @fnv 0x005f7ec0 TESCreature::LoadForm; NPC_ shares ACBS/SNAM/AIDT/PKID/CNTO with it
bool NvReadActor(const UNvGameReader& R, const FNvRecord& Rec, FActor& Out, FString& Error)
{
    const bool Crea = Rec.Signature == TEXT("CREA");
    return Drive(R, Rec, TEXT("NPC_|CREA"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("ACBS"):   // src: CODE tesactorbasedata.cpp Save 0x0047cac0 + ActorBaseAttributes.h: 24 bytes; BarterGold@6 is zeroed by the game after loading
        {
            if (!X.Need(F, 20)) return true;
            Out.HasConfig = true; Out.ConfigFlags = C.U32(); Out.Fatigue = C.U16(); Out.BarterGold = C.U16(); Out.LevelRaw = C.U16();
            Out.UsesLevelMult = (Out.ConfigFlags & 0x80) != 0; Out.LevelMult = Out.LevelRaw / 1000.f;   // "PC Level Mult" flag selects the multiplier reading
            Out.CalcMin = C.U16(); Out.CalcMax = C.U16(); Out.SpeedMultiplier = C.U16(); Out.Karma = C.F32(); Out.DispositionBase = C.I16(); Out.TemplateFlags = C.U16(); return true;
        }
        case K("SNAM"): { FFactionRank Fr; Fr.Faction = C.Id(); Fr.Rank = C.I8(); Out.Factions.Add(Fr); return true; }   // src: CODE tesnpc.cpp FactionReaction {faction, rank u8}
        case K("INAM"): Out.DeathItem = C.Id(); return true;
        case K("VTCK"): Out.Voice = C.Id(); return true;
        case K("TPLT"): Out.Template = C.Id(); return true;
        case K("RNAM"): if (Crea) Out.AttackReach = C.U8(); else Out.Race = C.Id(); return true;
        case K("CNAM"): if (Crea) Out.ImpactDataset = C.Id(); else Out.Class = C.Id(); return true;
        case K("PNAM"): if (Crea) Out.BodyPartData = C.Id(); else Out.HeadParts.Add(C.Id()); return true;
        case K("LNAM"): if (Crea) Out.MeleeWeaponList = C.Id(); else Out.HairLength = C.F32(); return true;
        case K("ZNAM"): Out.CombatStyle = C.Id(); return true;
        case K("CSCR"): Out.InheritsSoundsFrom = C.Id(); return true;
        case K("PKID"): Out.Packages.Add(C.Id()); return true;
        case K("KFFZ"): StringList(C, Out.Animations); return true;
        case K("NIFZ"): StringList(C, Out.ModelList); return true;
        case K("NIFT"): Out.ModelListTextures = C.Rest(); return true;
        case K("AIDT"):   // src: CODE tesaiform.cpp PackedRecordData 20 bytes
        {
            FAIData& A = Out.AI; Out.HasAI = true; A.Aggression = C.U8(); A.Confidence = C.U8(); A.EnergyLevel = C.U8(); A.Responsibility = C.U8(); A.Mood = C.U8(); C.Skip(3);
            A.Services = C.U32(); A.Teaches = C.I8(); A.MaxTrainingLevel = C.U8(); A.Assistance = C.I8(); A.AggroRadiusBehavior = C.U8(); A.AggroRadius = C.I32(); return true;
        }
        case K("DATA"):
            if (Crea)
            {
                Out.CreatureType = C.U8(); Out.CombatSkill = C.U8(); Out.MagicSkill = C.U8(); Out.StealthSkill = C.U8(); Out.Health = C.I16(); C.Skip(2); Out.Damage = C.I16();
                for (int32 I = 0; I < 7; ++I) Out.Special[I] = C.U8();
            }
            else { Out.BaseHealth = C.I32(); for (int32 I = 0; I < 7; ++I) Out.Special[I] = C.U8(); if (C.More()) Out.DataUnused = C.Rest(); }
            return true;
        case K("DNAM"): if (Crea) return false; for (int32 I = 0; I < 14; ++I) Out.SkillValues[I] = C.U8(); for (int32 I = 0; I < 14; ++I) Out.SkillOffsets[I] = C.U8(); return true;   // src: CODE tesnpc.cpp DNAM 0x1C = 28 bytes (14 skills + 14 offsets)
        case K("HNAM"): Out.Hair = C.Id(); return true;
        case K("ENAM"): Out.Eyes = C.Id(); return true;
        case K("HCLR"): Out.HairColor = C.Rgb(); return true;
        case K("NAM4"): Out.ImpactMaterial = C.U32(); return true;
        case K("NAM5"): if (Crea) Out.SoundLevel = C.U32(); else Out.Nam5Unknown = C.U16(); return true;
        case K("NAM6"): Out.Height = C.F32(); return true;
        case K("NAM7"): Out.Weight = C.F32(); return true;
        case K("TNAM"): Out.TurningSpeed = C.F32(); return true;
        case K("BNAM"): Out.BaseScale = C.F32(); return true;
        case K("WNAM"): Out.FootWeight = C.F32(); return true;
        case K("FGGS"): Out.FaceGenGeometrySym = C.Rest(); return true;
        case K("FGGA"): Out.FaceGenGeometryAsym = C.Rest(); return true;
        case K("FGTS"): Out.FaceGenTexture = C.Rest(); return true;
        case K("CSDT"): Out.SoundTypes.AddDefaulted_GetRef().Type = C.U32(); return true;
        case K("CSDI"): if (Out.SoundTypes.IsEmpty()) return false; Out.SoundTypes.Last().Sounds.AddDefaulted_GetRef().Sound = C.Id(); return true;
        case K("CSDC"): if (Out.SoundTypes.IsEmpty() || Out.SoundTypes.Last().Sounds.IsEmpty()) return false; Out.SoundTypes.Last().Sounds.Last().Chance = C.U8(); return true;
        }
        return false;
    });
}

// ---------------------------------------------------------------- RACE
bool NvReadRace(const UNvGameReader& R, const FNvRecord& Rec, FRace& Out, FString& Error)
{
    int32 Section = 0, Sex = 0;   // Section: 1 head, 2 body, 3 facegen; Sex: 0 male, 1 female (set by the MNAM/FNAM markers)
    return Drive(R, Rec, TEXT("RACE"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        auto Part = [&]() -> FRace::FPart* { TArray<FRace::FPart>& L = (Section == 1 ? Out.HeadParts[Sex] : Out.BodyParts[Sex]); return (Section == 1 || Section == 2) && !L.IsEmpty() ? &L.Last() : nullptr; };
        if (S == K("MODL") || S == K("MODB") || S == K("MODT") || S == K("MODS") || S == K("MODD")) { FRace::FPart* P = Part(); return P && ModelField(X, P->Model, S, F); }
        switch (S)
        {
        case K("DESC"): Out.Description = C.Str(); return true;
        case K("XNAM"): { FRelation Rl; Rl.Faction = C.Id(); Rl.Modifier = C.I32(); Rl.CombatReaction = C.U32(); Out.Relations.Add(Rl); return true; }   // src: CODE tesfaction.cpp ReactionInfo 12 bytes
        case K("DATA"):
        {
            for (int32 I = 0; I < 7; ++I) { FRace::FSkillBoost B; B.Skill = C.I8(); B.Boost = C.I8(); Out.SkillBoosts.Add(B); }
            C.Skip(2); Out.Height[0] = C.F32(); Out.Height[1] = C.F32(); Out.Weight[0] = C.F32(); Out.Weight[1] = C.F32(); Out.Flags = C.U32(); if (C.More()) Out.DataUnused = C.Rest(); return true;
        }
        case K("ONAM"): Out.Older = C.Id(); return true;
        case K("YNAM"): Out.Younger = C.Id(); return true;
        case K("NAM2"): Out.HasNam2Marker = true; return true;   // empty marker
        case K("VTCK"): Out.Voice[0] = C.Id(); Out.Voice[1] = C.Id(); return true;
        case K("DNAM"): Out.DefaultHair[0] = C.Id(); Out.DefaultHair[1] = C.Id(); return true;
        case K("CNAM"): Out.DefaultHairColor[0] = C.U8(); Out.DefaultHairColor[1] = C.U8(); return true;
        case K("PNAM"): Out.FaceGenMainClamp = C.F32(); return true;
        case K("UNAM"): Out.FaceGenFaceClamp = C.F32(); return true;
        case K("ATTR"): Out.Attr = C.Rest(); return true;
        case K("NAM0"): Section = 1; Out.HasHeadMarker = true; return true;
        case K("NAM1"): Section = 2; Out.HasBodyMarker = true; return true;
        case K("MNAM"): Sex = 0; return true;
        case K("FNAM"): Sex = 1; return true;
        case K("INDX"):
            if (Section != 1 && Section != 2) return false;
            (Section == 1 ? Out.HeadParts[Sex] : Out.BodyParts[Sex]).AddDefaulted_GetRef().Index = C.U32(); return true;
        case K("ICON"): { FRace::FPart* P = Part(); if (!P) return false; P->Icon = C.Str(); return true; }
        case K("HNAM"): if (Section == 1) return false; Section = 3; while (C.Left() >= 4) Out.Hairs.Add(C.Id()); return true;
        case K("ENAM"): Section = 3; while (C.Left() >= 4) Out.Eyes.Add(C.Id()); return true;
        case K("FGGS"): Section = 3; Out.FaceGen[Sex].GeometrySym = C.Rest(); return true;
        case K("FGGA"): Section = 3; Out.FaceGen[Sex].GeometryAsym = C.Rest(); return true;
        case K("FGTS"): Section = 3; Out.FaceGen[Sex].Texture = C.Rest(); return true;
        case K("SNAM"): Out.FaceGen[Sex].Unknown = C.U16(); return true;
        }
        return false;
    });
}

// ---------------------------------------------------------------- FACT / CLAS
bool NvReadFaction(const UNvGameReader& R, const FNvRecord& Rec, FFaction& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("FACT"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("XNAM"): { FRelation Rl; Rl.Faction = C.Id(); Rl.Modifier = C.I32(); Rl.CombatReaction = C.U32(); Out.Relations.Add(Rl); return true; }
        case K("DATA"): Out.Flags1 = C.U8(); Out.Flags2 = C.U8(); return true;
        case K("CNAM"): Out.Unused = C.F32(); return true;
        case K("RNAM"): Out.Ranks.AddDefaulted_GetRef().Rank = C.I32(); return true;
        case K("MNAM"): if (Out.Ranks.IsEmpty()) return false; Out.Ranks.Last().Male = C.Str(); return true;
        case K("FNAM"): if (Out.Ranks.IsEmpty()) return false; Out.Ranks.Last().Female = C.Str(); return true;
        case K("INAM"): if (Out.Ranks.IsEmpty()) return false; Out.Ranks.Last().Insignia = C.Str(); return true;
        case K("WMI1"): Out.Reputation = C.Id(); return true;
        }
        return false;
    });
}
// @fnv 0x005f6930 TESClass::Load
bool NvReadClass(const UNvGameReader& R, const FNvRecord& Rec, FClass& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("CLAS"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("DESC"): Out.Description = C.Str(); return true;
        case K("ICON"): Out.Icon = C.Str(); return true;
        case K("DATA"): for (int32 I = 0; I < 4; ++I) Out.TagSkills[I] = C.I32(); Out.Flags = C.U32(); Out.Services = C.U32(); Out.Teaches = C.I8(); Out.MaxTrainingLevel = C.U8(); return true;
        case K("ATTR"): Out.Attributes = C.Rest(); return true;
        }
        return false;
    });
}

// ---------------------------------------------------------------- LVLN / LVLC / LVLI
// @fnv 0x0050a930 TESLevCharacter::LoadForm  @fnv 0x0050b560 TESLevItem::LoadForm
bool NvReadLeveled(const UNvGameReader& R, const FNvRecord& Rec, FLeveled& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("LVLN|LVLC|LVLI"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("LVLD"): Out.ChanceNone = C.U8(); return true;
        case K("LVLF"): Out.Flags = C.U8(); return true;
        case K("LVLG"): Out.Global = C.Id(); return true;
        case K("LVLO"): { FLeveled::FEntry E; E.Level = C.I16(); C.Skip(2); E.Ref = C.Id(); E.Count = C.I16(); Out.Entries.Add(E); return true; }   // src: DOCS2 xEdit + fopdoc LVLI: level i16, 2 unused, ref, count i16, 2 unused
        case K("COED"):
        {
            if (Out.Entries.IsEmpty()) return false;
            FLeveled::FEntry& E = Out.Entries.Last(); E.HasExtra = true; E.ExtraOwner = C.Id(); E.ExtraGlobalOrRank = C.U32(); E.ExtraCondition = C.F32(); return true;
        }
        }
        return false;
    });
}

// ---------------------------------------------------------------- PACK
bool NvReadPackage(const UNvGameReader& R, const FNvRecord& Rec, FPackage& Out, FString& Error)
{
    FPackage::FEvent* Event = nullptr;
    return Drive(R, Rec, TEXT("PACK"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        auto Loc = [&](TArray<FPackage::FLoc>& L)
        {
            FPackage::FLoc Lc; Lc.Type = C.I32(); const uint32 V = C.U32(); Lc.Radius = C.I32();
            Lc.Value = (Lc.Type == 0 || Lc.Type == 1 || Lc.Type == 4) ? uint32(X.Ref(V)) : V; L.Add(Lc);
        };
        auto Tgt = [&](TArray<FPackage::FTarget>& L)
        {
            FPackage::FTarget T; T.Type = C.I32(); const uint32 V = C.U32(); T.CountOrDistance = C.I32(); T.Unknown = C.F32();
            T.Value = (T.Type == 0 || T.Type == 1) ? uint32(X.Ref(V)) : V; L.Add(T);
        };
        if (IsScriptSig(S)) { if (!Event) return false; Event->Script.Add(F); return true; }
        switch (S)
        {
        case K("PKDT"): Out.HasData = true; Out.GeneralFlags = C.U32(); Out.PackageType = C.U8(); C.Skip(1); Out.BehaviorFlags = C.U16(); if (C.Left() >= 2) Out.TypeFlags = C.U16(); return true;   // src: CODE package.cpp:6870 PkgGeneral {flags u32, type u8@4, u16@6, int@8} 12 bytes
        case K("PLDT"): Loc(Out.Location1); return true;
        case K("PLD2"): Loc(Out.Location2); return true;
        case K("PSDT"): Out.HasSchedule = true; Out.Schedule.Month = C.I8(); Out.Schedule.DayOfWeek = C.I8(); Out.Schedule.Date = C.I8(); Out.Schedule.Time = C.I8(); Out.Schedule.Duration = C.U32(); return true;   // src: CODE package.cpp PkgScheduleRecord 8 bytes
        case K("PTDT"): Tgt(Out.Target1); return true;
        case K("PTD2"): Tgt(Out.Target2); return true;
        case K("IDLF"): Out.IdleFlags = C.U8(); return true;
        case K("IDLC"): Out.IdleCount = C.U8(); return true;
        case K("IDLT"): Out.IdleTimer = C.F32(); return true;
        case K("IDLA"): while (C.Left() >= 4) Out.IdleAnims.Add(C.Id()); return true;
        case K("CNAM"): Out.CombatStyle = C.Id(); return true;
        case K("PKED"): Out.EatMarker = true; return true;
        case K("PKE2"): Out.EscortDistance = C.U32(); return true;
        case K("PKFD"): Out.FollowTriggerRadius = C.F32(); return true;
        case K("PKPT"): Out.PatrolRepeatable = C.U8(); return true;
        case K("PKW3"):   // src: CODE package.cpp PkgWanderRecord3 24 bytes (xEdit: 20 used + 4 unused)
        {
            FPackage::FUseWeapon U; U.Flags = C.U32(); U.FireRate = C.U8(); U.FireCount = C.U8(); U.NumberOfBursts = C.U16(); U.ShootsMin = C.U16(); U.ShootsMax = C.U16(); U.PauseMin = C.F32(); U.PauseMax = C.F32(); Out.UseWeapon = U; return true;
        }
        case K("PUID"): Out.UseItemMarker = true; return true;
        case K("PKAM"): Out.AmbushMarker = true; return true;
        case K("PKDD"):   // src: CODE package.cpp PkgDialogueRecord 24 bytes
        {
            FPackage::FDialogue D; D.Fov = C.F32(); D.Topic = C.Id(); D.Flags = C.U32(); C.Skip(4); D.Type = C.U32(); D.Unknown = C.Rest(); Out.Dialogue = D; return true;
        }
        case K("POBA"): Event = &Out.OnBegin; Event->Present = true; return true;
        case K("POEA"): Event = &Out.OnEnd; Event->Present = true; return true;
        case K("POCA"): Event = &Out.OnChange; Event->Present = true; return true;
        case K("INAM"): if (!Event) return false; Event->Idle = C.Id(); return true;
        case K("TNAM"): if (!Event) return false; Event->Topic = C.Id(); return true;
        }
        return false;
    });
}

// ---------------------------------------------------------------- CSTY
// @fnv 0x00505180 TESCombatStyle::Load
bool NvReadCombatStyle(const UNvGameReader& R, const FNvRecord& Rec, FCombatStyle& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("CSTY"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("CSTD"):
        {
            Out.HasStandard = true; Out.DodgeChance = C.U8(); Out.LeftRightChance = C.U8(); C.Skip(2);
            Out.DodgeLRTimerMin = C.F32(); Out.DodgeLRTimerMax = C.F32(); Out.DodgeFwdTimerMin = C.F32(); Out.DodgeFwdTimerMax = C.F32(); Out.DodgeBackTimerMin = C.F32(); Out.DodgeBackTimerMax = C.F32(); Out.IdleTimerMin = C.F32(); Out.IdleTimerMax = C.F32();
            Out.BlockChance = C.U8(); Out.AttackChance = C.U8(); C.Skip(2); Out.RecoilStaggerBonus = C.F32(); Out.UnconsciousBonus = C.F32(); Out.HandToHandBonus = C.F32();
            Out.PowerAttackChance = C.U8(); C.Skip(3); Out.PowerRecoilBonus = C.F32(); Out.PowerUnconsciousBonus = C.F32();
            Out.PowerNormal = C.U8(); Out.PowerForward = C.U8(); Out.PowerBack = C.U8(); Out.PowerLeft = C.U8(); Out.PowerRight = C.U8(); C.Skip(3);
            Out.HoldTimerMin = C.F32(); Out.HoldTimerMax = C.F32(); Out.Flags = C.U16(); C.Skip(2);
            Out.AcrobaticDodgeChance = C.U8(); Out.RushingAttackChance = C.U8(); C.Skip(2); Out.RushingAttackDistanceMult = C.F32(); return true;
        }
        case K("CSAD"): while (C.Left() >= 4) Out.Advanced.Add(C.F32()); return true;
        case K("CSSD"):
            Out.HasSimple = true; Out.CoverSearchRadius = C.F32(); Out.TakeCoverChance = C.F32(); Out.WaitTimerMin = C.F32(); Out.WaitTimerMax = C.F32(); Out.WaitToFireMin = C.F32(); Out.WaitToFireMax = C.F32();
            Out.FireTimerMin = C.F32(); Out.FireTimerMax = C.F32(); Out.RangedRangeMultMin = C.F32(); C.Skip(4); Out.WeaponRestrictions = C.U32(); Out.RangedRangeMultMax = C.F32();
            Out.MaxTargetingFov = C.F32(); Out.CombatRadius = C.F32(); Out.SemiAutoDelayMultMin = C.F32(); Out.SemiAutoDelayMultMax = C.F32(); return true;
        }
        return false;
    });
}

// ---------------------------------------------------------------- EYES HAIR HDPT VTYP
bool NvReadCharPart(const UNvGameReader& R, const FNvRecord& Rec, FCharPart& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("EYES|HAIR|HDPT|VTYP"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("DATA"): case K("DNAM"): Out.Flags = C.U8(); Out.HasFlags = true; return true;   // EYES/HAIR flags, HDPT playable, VTYP flags
        case K("HNAM"): Out.ExtraParts.Add(C.Id()); return true;
        }
        return false;
    });
}

// ---------------------------------------------------------------- BPTD
// @fnv 0x005e4d80 BGSBodyPartData::LoadForm
bool NvReadBodyPartData(const UNvGameReader& R, const FNvRecord& Rec, FBodyPartData& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("BPTD"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("BPTN"): Out.Parts.AddDefaulted_GetRef().Name = C.Str(); return true;
        case K("RAGA"): Out.Ragdoll = C.Id(); return true;
        }
        if (Out.Parts.IsEmpty() && S == K("BPNN")) Out.Parts.AddDefaulted();   // a few body parts have no BPTN name subrecord
        if (Out.Parts.IsEmpty()) return false;
        FBodyPartData::FPart& P = Out.Parts.Last();
        switch (S)
        {
        case K("BPNN"): P.Node = C.Str(); return true;
        case K("BPNT"): P.VatsTarget = C.Str(); return true;
        case K("BPNI"): P.IkStartNode = C.Str(); return true;
        case K("NAM1"): P.LimbModel = C.Str(); return true;
        case K("NAM4"): P.GoreBone = C.Str(); return true;
        case K("NAM5"): P.LimbModelHashes = C.Rest(); return true;
        case K("BPND"):
            P.HasNode = true; P.DamageMult = C.F32(); P.Flags = C.U8(); P.PartType = C.I8(); P.HealthPercent = C.U8(); P.ActorValue = C.I8(); P.ToHitChance = C.U8(); P.ExplosionChance = C.U8();
            P.DebrisCount = C.U16(); P.Debris = C.Id(); P.Explosion = C.Id(); P.TrackingMaxAngle = C.F32(); P.DebrisScale = C.F32(); P.SeverableDebrisCount = C.I32(); P.SeverableDebris = C.Id();
            P.SeverableExplosion = C.Id(); P.SeverableDebrisScale = C.F32(); P.GorePosition = C.V3(); P.GoreRotation = C.V3(); P.SeverableImpactDataSet = C.Id(); P.ExplodableImpactDataSet = C.Id();
            P.SeverableDecalCount = C.U8(); P.ExplodableDecalCount = C.U8(); C.Skip(2); P.LimbReplacementScale = C.F32(); return true;
        }
        return false;
    });
}

// ---------------------------------------------------------------- IDLE / ANIO
// @fnv 0x005fe810 TESIdleForm::LoadForm
bool NvReadIdle(const UNvGameReader& R, const FNvRecord& Rec, FIdle& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("IDLE"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("ANAM"): Out.HasAnimations = true; Out.Parent = C.Id(); Out.Previous = C.Id(); return true;
        case K("DATA"): Out.HasData = true; Out.GroupSection = C.U8(); Out.LoopMin = C.U8(); Out.LoopMax = C.U8(); C.Skip(1); Out.ReplayDelay = C.I16(); Out.Flags = C.U8(); return true;
        }
        return false;
    });
}
// @fnv 0x00511b20 TESObjectANIO::LoadForm
bool NvReadAnimObject(const UNvGameReader& R, const FNvRecord& Rec, FAnimObject& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("ANIO"), Out, Error, NVH
    {
        if (S == K("DATA")) { Out.Animation = X.Cur(F).Id(); return true; }
        return false;
    });
}

NV_FORM("NPC_", FActor, NvReadActor);
NV_FORM("CREA", FActor, NvReadActor);
NV_FORM("RACE", FRace, NvReadRace);
NV_FORM("FACT", FFaction, NvReadFaction);
NV_FORM("CLAS", FClass, NvReadClass);
NV_FORM("LVLN", FLeveled, NvReadLeveled);
NV_FORM("LVLC", FLeveled, NvReadLeveled);
NV_FORM("LVLI", FLeveled, NvReadLeveled);
NV_FORM("PACK", FPackage, NvReadPackage);
NV_FORM("CSTY", FCombatStyle, NvReadCombatStyle);
NV_FORM("EYES", FCharPart, NvReadCharPart);
NV_FORM("HAIR", FCharPart, NvReadCharPart);
NV_FORM("HDPT", FCharPart, NvReadCharPart);
NV_FORM("VTYP", FCharPart, NvReadCharPart);
NV_FORM("BPTD", FBodyPartData, NvReadBodyPartData);
NV_FORM("IDLE", FIdle, NvReadIdle);
NV_FORM("ANIO", FAnimObject, NvReadAnimObject);
}  // namespace NvForms
