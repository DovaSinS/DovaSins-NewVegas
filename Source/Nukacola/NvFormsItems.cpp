// NvFormsItems.cpp: WEAP AMMO ARMO ARMA MISC ALCH BOOK KEYM NOTE IMOD INGR COBJ CHIP CMNY CCRD CDCK PROJ EXPL ENCH SPEL MGEF FLST RCPE RCCT CHAL AMEF.
// Layouts: tools/reference/wbDefinitionsFNV.pas. Decompile loaders: TESObjectWEAP::LoadForm 0x0051f630, TESAmmo::LoadForm 0x00502cd0, TESObjectARMO::Load 0x00512fd0,
// TESObjectARMA::Load 0x005120a0, TESObjectMISC::Load 0x0051aaa0, TESObjectBOOK::Load 0x00514930, BGSNote::Load 0x005e84e0, TESObjectIMOD::Load 0x0051a030,
// BGSProjectile::Load 0x004fd6f0, BGSExplosion::LoadForm 0x004fb0d0, EffectSetting::Load 0x00407ac0, EffectItem::Load 0x00404120, MagicItemForm::LoadForm 0x0040c230,
// BGSListForm::Load 0x0058fd40, TESRecipe::Load 0x005a8110, TESRecipeCategory::Load 0x005a7910, TESChallenge::Load 0x005f51a0, TESAmmoEffect::Load 0x00599d70,
// TESCaravanCard::Load 0x0059a800, TESCaravanDeck::Load 0x0059bb50, TESCaravanMoney::Load 0x0059b290, TESCasinoChips::LoadForm 0x00503ef0.
#include "NvForms.h"

namespace NvForms
{
#define NVH [&](FCtx& X, uint32 S, const FNvField& F, int32 Idx) -> bool

// @fnv 0x0051f630 TESObjectWEAP::LoadForm
bool NvReadWeapon(const UNvGameReader& R, const FNvRecord& Rec, FWeapon& Out, FString& Error)
{
    int32 Snam = 0, Wms1 = 0;
    return Drive(R, Rec, TEXT("WEAP"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("DATA"): Out.HasData = true; Out.Value = C.I32(); Out.Health = C.I32(); Out.Weight = C.F32(); Out.BaseDamage = C.I16(); Out.ClipSize = C.U8(); return true;   // src: DOCS2 xEdit + fopdoc WEAP DATA 15 bytes
        case K("DNAM"):   // src: CODE include/WeaponProperties.h 204-byte image + tesobjectweap.cpp 0x0051f630 (offsets in the FWeaponData comments match field for field)
        {
            FWeaponData& D = Out.Dnam; Out.HasDnam = true;
            D.AnimationType = C.U32(); D.AnimationMultiplier = C.F32(); D.Reach = C.F32(); D.Flags1 = C.U8(); D.GripAnimation = C.U8(); D.AmmoUse = C.U8(); D.ReloadAnimation = C.U8();
            D.MinSpread = C.F32(); D.Spread = C.F32(); C.Skip(4); D.SightFov = C.F32(); C.Skip(4); D.Projectile = C.Id();
            D.BaseVatsToHitChance = C.U8(); D.AttackAnimation = C.U8(); D.ProjectileCount = C.U8(); D.EmbeddedWeaponActorValue = C.U8();
            D.MinRange = C.F32(); D.MaxRange = C.F32(); D.OnHit = C.U32(); D.Flags2 = C.U32();
            D.AnimationAttackMultiplier = C.F32(); D.FireRate = C.F32(); D.OverrideActionPoints = C.F32(); D.RumbleLeft = C.F32(); D.RumbleRight = C.F32(); D.RumbleDuration = C.F32(); D.OverrideDamageToWeaponMult = C.F32();
            D.AttackShotsPerSec = C.F32(); D.ReloadTime = C.F32(); D.JamTime = C.F32(); D.AimArc = C.F32(); D.Skill = C.I32(); D.RumblePattern = C.U32(); D.RumbleWavelength = C.F32(); D.LimbDamageMult = C.F32();
            D.ResistType = C.I32(); D.SightUsage = C.F32(); D.SemiAutoFireDelayMin = C.F32(); D.SemiAutoFireDelayMax = C.F32(); D.Unknown136 = C.F32();
            for (int32 I = 0; I < 3; ++I) D.EffectMod[I] = C.U32();
            for (int32 I = 0; I < 3; ++I) D.ValueA[I] = C.F32();
            D.PowerAttackAnimationOverride = C.U32(); D.StrengthReq = C.U32(); D.Unknown1 = C.U8(); D.ReloadAnimationMod = C.U8(); D.Unknown2[0] = C.U8(); D.Unknown2[1] = C.U8();
            D.RegenRate = C.F32(); D.KillImpulse = C.F32(); for (int32 I = 0; I < 3; ++I) D.ValueB[I] = C.F32(); D.ImpulseDist = C.F32(); D.SkillReq = C.U32(); return true;
        }
        case K("CRDT"): Out.HasCrit = true; Out.CritDamage = C.U16(); C.Skip(2); Out.CritPercentMult = C.F32(); Out.CritFlags = C.U8(); C.Skip(3); Out.CritEffect = C.Id(); return true;   // src: CODE tesobjectweap.cpp m_kCriticalData 0x10 bytes
        case K("VATS"): Out.HasVats = true; Out.VatsEffect = C.Id(); Out.VatsSkill = C.F32(); Out.VatsDamageMult = C.F32(); Out.VatsAp = C.F32(); Out.VatsSilent = C.U8(); Out.VatsModRequired = C.U8(); return true;   // src: CODE tesobjectweap.cpp m_kVATSData 0x14 bytes
        case K("VNAM"): Out.SoundLevel = C.U32(); return true;
        case K("NAM0"): Out.Ammo = C.Id(); return true;
        case K("EFSD"): Out.ScopeEffect = C.Id(); return true;
        case K("INAM"): Out.ImpactDataSet = C.Id(); return true;
        case K("WNAM"): Out.FirstPersonModel = C.Id(); return true;
        case K("VANM"): Out.VatsAttackName = C.Str(); return true;
        case K("NNAM"): Out.EmbeddedWeaponNode = C.Str(); return true;
        case K("MWD1"): Out.ModelMods[0] = C.Str(); return true;
        case K("MWD2"): Out.ModelMods[1] = C.Str(); return true;
        case K("MWD3"): Out.ModelMods[2] = C.Str(); return true;
        case K("MWD4"): Out.ModelMods[3] = C.Str(); return true;
        case K("MWD5"): Out.ModelMods[4] = C.Str(); return true;
        case K("MWD6"): Out.ModelMods[5] = C.Str(); return true;
        case K("MWD7"): Out.ModelMods[6] = C.Str(); return true;
        case K("WNM1"): Out.FirstPersonModelMods[0] = C.Id(); return true;
        case K("WNM2"): Out.FirstPersonModelMods[1] = C.Id(); return true;
        case K("WNM3"): Out.FirstPersonModelMods[2] = C.Id(); return true;
        case K("WNM4"): Out.FirstPersonModelMods[3] = C.Id(); return true;
        case K("WNM5"): Out.FirstPersonModelMods[4] = C.Id(); return true;
        case K("WNM6"): Out.FirstPersonModelMods[5] = C.Id(); return true;
        case K("WNM7"): Out.FirstPersonModelMods[6] = C.Id(); return true;
        case K("WMI1"): Out.WeaponMods[0] = C.Id(); return true;
        case K("WMI2"): Out.WeaponMods[1] = C.Id(); return true;
        case K("WMI3"): Out.WeaponMods[2] = C.Id(); return true;
        case K("SNAM"): (Snam++ == 0 ? Out.SoundShoot3D : Out.SoundShootDist) = C.Id(); return true;
        case K("XNAM"): Out.SoundShoot2D = C.Id(); return true;
        case K("NAM7"): Out.SoundShootLooping = C.Id(); return true;
        case K("TNAM"): Out.SoundSwingOrNoAmmo = C.Id(); return true;
        case K("NAM6"): Out.SoundBlock = C.Id(); return true;
        case K("UNAM"): Out.SoundIdle = C.Id(); return true;
        case K("NAM9"): Out.SoundEquip = C.Id(); return true;
        case K("NAM8"): Out.SoundUnequip = C.Id(); return true;
        case K("WMS1"): (Wms1++ == 0 ? Out.SoundMod1Shoot3D : Out.SoundMod1ShootDist) = C.Id(); return true;
        case K("WMS2"): Out.SoundMod1Shoot2D = C.Id(); return true;
        }
        return false;
    });
}

// @fnv 0x00502cd0 TESAmmo::LoadForm
bool NvReadAmmo(const UNvGameReader& R, const FNvRecord& Rec, FAmmo& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("AMMO"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("DATA"): Out.HasData = true; Out.Speed = C.F32(); Out.Flags = C.U8(); C.Skip(3); Out.Value = C.I32(); Out.ClipRounds = C.U8(); return true;
        case K("DAT2"): Out.HasData2 = true; Out.ProjectilesPerShot = C.U32(); Out.Projectile = C.Id(); Out.Weight = C.F32(); Out.ConsumedAmmo = C.Id(); Out.ConsumedPercentage = C.F32(); return true;   // src: DOCS2 xEdit + fopdoc AMMO
        case K("ONAM"): Out.ShortName = C.Str(); return true;
        case K("QNAM"): Out.Abbreviation = C.Str(); return true;
        case K("RCIL"): Out.AmmoEffects.Add(C.Id()); return true;
        }
        return false;
    });
}

// @fnv 0x00512fd0 TESObjectARMO::Load  @fnv 0x005120a0 TESObjectARMA::Load
bool NvReadArmor(const UNvGameReader& R, const FNvRecord& Rec, FArmor& Out, FString& Error)
{
    const bool Arma = Rec.Signature == TEXT("ARMA");
    return Drive(R, Rec, TEXT("ARMO|ARMA"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("BMDT"): Out.HasBiped = true; Out.BipedFlags = C.U32(); Out.GeneralFlags = C.U8(); return true;
        case K("DATA"): Out.HasData = true; Out.Value = C.I32(); Out.HealthOrMaxCondition = C.I32(); Out.Weight = C.F32(); return true;
        case K("DNAM"):   // src: CODE include/ArmorData.h {rating u16@0, pad2, DT float@4, flags u8@8, subtype u8@9, pad2} 12 bytes; ARMA: xEdit puts flags @2 (UNPROVEN, see check statistics)
            Out.HasDnam = true; Out.DamageResistRaw = C.I16();
            if (Arma) { Out.ArmorFlags = C.U16(); Out.DamageThreshold = C.F32(); } else { C.Skip(2); Out.DamageThreshold = C.F32(); Out.ArmorFlags = C.U16(); }
            Out.DamageResist = Out.DamageResistRaw / 100.f; return true;
        case K("BNAM"): Out.OverridesAnimationSounds = C.U32(); return true;
        case K("SNAM"): { FArmor::FAnimSound A; A.Sound = C.Id(); A.Chance = C.U8(); C.Skip(3); A.Type = C.U32(); Out.AnimationSounds.Add(A); return true; }
        case K("TNAM"): Out.AnimationSoundsTemplate = C.Id(); return true;
        case K("BMCT"): Out.RagdollConstraintTemplate = C.Str(); return true;
        }
        return false;
    });
}

// @fnv 0x0051aaa0 TESObjectMISC::Load  @fnv 0x00514930 TESObjectBOOK::Load  @fnv 0x005e84e0 BGSNote::Load  @fnv 0x0051a030 TESObjectIMOD::Load
bool NvReadItemForm(const UNvGameReader& R, const FNvRecord& Rec, FItemForm& Out, FString& Error)
{
    const FString T = Rec.Signature; int32 Intv = 0;
    return Drive(R, Rec, TEXT("MISC|KEYM|ALCH|BOOK|NOTE|IMOD|INGR|COBJ|CHIP|CMNY|CCRD|CDCK"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("DATA"):
            Out.HasData = true;
            if (T == TEXT("MISC") || T == TEXT("KEYM") || T == TEXT("COBJ")) { Out.Value = C.I32(); Out.Weight = C.F32(); }
            else if (T == TEXT("IMOD")) { Out.Value = int32(C.U32()); Out.Weight = C.F32(); }
            else if (T == TEXT("ALCH") || T == TEXT("INGR")) Out.Weight = C.F32();
            else if (T == TEXT("BOOK")) { Out.BookFlags = C.U8(); Out.BookSkill = C.I8(); Out.Value = C.I32(); Out.Weight = C.F32(); }
            else if (T == TEXT("NOTE")) Out.NoteType = C.U8();
            else if (T == TEXT("CMNY")) Out.CaravanMoney = C.U32();
            else if (T == TEXT("CCRD")) Out.Value = int32(C.U32());
            else if (T == TEXT("CDCK")) Out.DeckCount = C.U32();
            else Out.HasData = false;
            return Out.HasData;
        case K("ENIT"):
            Out.HasEnit = true; Out.Value = C.I32(); Out.EnitFlags = C.U8(); C.Skip(3);
            if (T == TEXT("ALCH")) { Out.WithdrawalEffect = C.Id(); Out.AddictionChance = C.F32(); Out.SoundConsume = C.Id(); }
            return true;
        case K("RNAM"): Out.SoundRandom = C.Id(); return true;
        case K("ONAM"): Out.NoteQuests.Add(C.Id()); return true;
        case K("XNAM"): Out.NoteTexture = C.Str(); return true;
        case K("TNAM"): if (Out.NoteType == 3) Out.NoteTopic = C.Id(); else Out.NoteText = C.Str(); return true;
        case K("SNAM"): if (Out.NoteType == 3) Out.NoteActor = C.Id(); else Out.NoteSound = C.Id(); return true;
        case K("TX00"): Out.CardFace = C.Str(); return true;
        case K("TX01"): Out.CardBack = C.Str(); return true;
        case K("INTV"): { const uint32 V = C.U32(); Out.CardIntv.Add(V); (Intv++ == 0 ? Out.CardSuit : Out.CardValue) = V; return true; }
        case K("CARD"): Out.DeckCards.Add(C.Id()); return true;
        }
        return false;
    });
}

// @fnv 0x004fd6f0 BGSProjectile::Load
bool NvReadProjectile(const UNvGameReader& R, const FNvRecord& Rec, FProjectile& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("PROJ"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("DATA"):
            Out.HasData = true; Out.Flags = C.U16(); Out.ProjType = C.U16(); Out.Gravity = C.F32(); Out.Speed = C.F32(); Out.Range = C.F32(); Out.Light = C.Id(); Out.MuzzleFlashLight = C.Id();
            Out.TracerChance = C.F32(); Out.ExplosionProximity = C.F32(); Out.ExplosionTimer = C.F32(); Out.Explosion = C.Id(); Out.Sound = C.Id(); Out.MuzzleFlashDuration = C.F32(); Out.FadeDuration = C.F32();
            Out.ImpactForce = C.F32(); Out.SoundCountdown = C.Id(); Out.SoundDisable = C.Id(); Out.DefaultWeaponSource = C.Id(); Out.Rotation = C.V3(); Out.BouncyMult = C.F32(); return true;
        case K("NAM1"): Out.MuzzleFlashModel = C.Str(); return true;
        case K("NAM2"): Out.MuzzleFlashModelData = C.Rest(); return true;
        case K("VNAM"): Out.SoundLevel = C.U32(); return true;
        }
        return false;
    });
}

// @fnv 0x004fb0d0 BGSExplosion::LoadForm
bool NvReadExplosion(const UNvGameReader& R, const FNvRecord& Rec, FExplosion& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("EXPL"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("DATA"):
            Out.HasData = true; Out.Force = C.F32(); Out.Damage = C.F32(); Out.Radius = C.F32(); Out.Light = C.Id(); Out.Sound1 = C.Id(); Out.Flags = C.U32(); Out.IsRadius = C.F32();
            Out.ImpactDataSet = C.Id(); Out.Sound2 = C.Id(); Out.RadiationLevel = C.F32(); Out.RadiationDissipation = C.F32(); Out.RadiationRadius = C.F32(); Out.SoundLevel = C.U32(); return true;
        case K("MNAM"): Out.ImageSpaceModifier = C.Id(); return true;
        case K("INAM"): Out.PlacedImpactObject = C.Id(); return true;
        }
        return false;
    });
}

// @fnv 0x0040c230 MagicItemForm::LoadForm
bool NvReadMagicItem(const UNvGameReader& R, const FNvRecord& Rec, FMagicItem& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("ENCH|SPEL"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        if (S == K("ENIT")) { Out.HasData = true; Out.MagicType = C.U32(); C.Skip(8); Out.Flags = C.U8(); return true; }
        if (S == K("SPIT")) { Out.HasData = true; Out.MagicType = C.U32(); Out.Cost = C.U32(); Out.Level = C.U32(); Out.Flags = C.U8(); return true; }
        return false;
    });
}

// @fnv 0x00407ac0 EffectSetting::Load
bool NvReadMagicEffect(const UNvGameReader& R, const FNvRecord& Rec, FMagicEffect& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("MGEF"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("DATA"):
            Out.HasData = true; Out.Flags = C.U32(); Out.BaseCost = C.F32(); Out.AssociatedItem = C.Id(); C.Skip(4); Out.ResistType = C.I32(); Out.CounterEffectCount = C.U16(); C.Skip(2);
            Out.Light = C.Id(); Out.ProjectileSpeed = C.F32(); Out.EffectShader = C.Id(); Out.ObjectDisplayShader = C.Id(); Out.EffectSound = C.Id(); Out.BoltSound = C.Id(); Out.HitSound = C.Id(); Out.AreaSound = C.Id();
            Out.ConstantEffectEnchantFactor = C.F32(); Out.ConstantEffectBarterFactor = C.F32(); Out.Archetype = C.U32(); Out.ActorValue = C.I32(); return true;
        case K("ESCE"): Out.CounterEffects.Add(C.Id()); return true;
        }
        return false;
    });
}

// @fnv 0x0058fd40 BGSListForm::Load
bool NvReadFormList(const UNvGameReader& R, const FNvRecord& Rec, FFormList& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("FLST"), Out, Error, NVH
    {
        if (S == K("LNAM")) { Out.Forms.Add(X.Cur(F).Id()); return true; }
        return false;
    });
}

// @fnv 0x005a8110 TESRecipe::Load  @fnv 0x005a7910 TESRecipeCategory::Load
bool NvReadRecipe(const UNvGameReader& R, const FNvRecord& Rec, FRecipe& Out, FString& Error)
{
    bool LastOutput = false;
    return Drive(R, Rec, TEXT("RCPE|RCCT"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        if (IsCondSig(S)) { Out.Conditions.Add(F); return true; }
        switch (S)
        {
        case K("DATA"):
            if (Rec.Signature == TEXT("RCCT")) { Out.Subcategory = C.U8(); return true; }
            Out.HasData = true; Out.Skill = C.I32(); Out.Level = C.U32(); Out.Category = C.Id(); Out.SubCategory = C.Id(); return true;
        case K("RCIL"): LastOutput = false; Out.Ingredients.AddDefaulted_GetRef().Item = C.Id(); return true;
        case K("RCOD"): LastOutput = true; Out.Outputs.AddDefaulted_GetRef().Item = C.Id(); return true;
        case K("RCQY"):
        {
            TArray<FRecipe::FEntry>& L = LastOutput ? Out.Outputs : Out.Ingredients; if (L.IsEmpty()) return false; L.Last().Quantity = C.U32(); return true;
        }
        }
        return false;
    });
}

// @fnv 0x005f51a0 TESChallenge::Load
bool NvReadChallenge(const UNvGameReader& R, const FNvRecord& Rec, FChallenge& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("CHAL"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("DATA"): Out.HasData = true; Out.ChallengeType = C.U32(); Out.Threshold = C.U32(); Out.ChallengeFlags = C.U32(); Out.Interval = C.U32(); for (int32 I = 0; I < 8; ++I) Out.TypeData[I] = C.U8(); return true;
        case K("SNAM"): Out.FormA = C.Id(); return true;
        case K("XNAM"): Out.FormB = C.Id(); return true;
        }
        return false;
    });
}

// @fnv 0x00599d70 TESAmmoEffect::Load
bool NvReadAmmoEffect(const UNvGameReader& R, const FNvRecord& Rec, FAmmoEffect& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("AMEF"), Out, Error, NVH
    {
        if (S == K("DATA")) { FCur C = X.Cur(F); Out.EffectType = C.U32(); Out.Operation = C.U32(); Out.Value = C.F32(); return true; }
        return false;
    });
}

NV_FORM("WEAP", FWeapon, NvReadWeapon);
NV_FORM("AMMO", FAmmo, NvReadAmmo);
NV_FORM("ARMO", FArmor, NvReadArmor);
NV_FORM("ARMA", FArmor, NvReadArmor);
NV_FORM("MISC", FItemForm, NvReadItemForm);
NV_FORM("KEYM", FItemForm, NvReadItemForm);
NV_FORM("ALCH", FItemForm, NvReadItemForm);
NV_FORM("BOOK", FItemForm, NvReadItemForm);
NV_FORM("NOTE", FItemForm, NvReadItemForm);
NV_FORM("IMOD", FItemForm, NvReadItemForm);
NV_FORM("INGR", FItemForm, NvReadItemForm);
NV_FORM("COBJ", FItemForm, NvReadItemForm);
NV_FORM("CHIP", FItemForm, NvReadItemForm);
NV_FORM("CMNY", FItemForm, NvReadItemForm);
NV_FORM("CCRD", FItemForm, NvReadItemForm);
NV_FORM("CDCK", FItemForm, NvReadItemForm);
NV_FORM("PROJ", FProjectile, NvReadProjectile);
NV_FORM("EXPL", FExplosion, NvReadExplosion);
NV_FORM("ENCH", FMagicItem, NvReadMagicItem);
NV_FORM("SPEL", FMagicItem, NvReadMagicItem);
NV_FORM("MGEF", FMagicEffect, NvReadMagicEffect);
NV_FORM("FLST", FFormList, NvReadFormList);
NV_FORM("RCPE", FRecipe, NvReadRecipe);
NV_FORM("RCCT", FRecipe, NvReadRecipe);
NV_FORM("CHAL", FChallenge, NvReadChallenge);
NV_FORM("AMEF", FAmmoEffect, NvReadAmmoEffect);
}  // namespace NvForms
