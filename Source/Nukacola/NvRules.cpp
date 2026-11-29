// NvRules.cpp - actor values, derived stats, XP, reputation, barter and combat rules.
// Ported from the FNV decompile (fnv_decomp, readable C++). Every GMST name below was
// read for NAMES from the exe's setting table (decompile build/units.json plus the game's strings); for the numbers,
// a GMST record in the load order wins (through FNvGmst), else the exe's default from the table below.
// Constants the decompile itself hard-codes are marked "decompile constant".
#include "NvRules.h"
#include "Misc/Char.h"

// ---------------- actor value table ----------------
// Decompile ActorValue::LoadActorValueDefinitions @fnv 0x0066f260 (names, section, flags) and ActorValue.h (indices).
static const FNvAvInfo GAvTable[NvAv::Count] = {
    {0, TEXT("AGGRESSION"), TEXT("Aggression"), ENvAvSection::AI, 0x101},
    {1, TEXT("CONFIDENCE"), TEXT("Confidence"), ENvAvSection::AI, 0x101},
    {2, TEXT("ENERGY"), TEXT("Energy"), ENvAvSection::AI, 0x1},
    {3, TEXT("RESPONSIBILITY"), TEXT("Responsibility"), ENvAvSection::AI, 0x1},
    {4, TEXT("MOOD"), TEXT("Mood"), ENvAvSection::AI, 0x101},
    {5, TEXT("STRENGTH"), TEXT("Strength"), ENvAvSection::Attribute, 0x8009},
    {6, TEXT("PERCEPTION"), TEXT("Perception"), ENvAvSection::Attribute, 0x8009},
    {7, TEXT("ENDURANCE"), TEXT("Endurance"), ENvAvSection::Attribute, 0x8009},
    {8, TEXT("CHARISMA"), TEXT("Charisma"), ENvAvSection::Attribute, 0x8009},
    {9, TEXT("INTELLIGENCE"), TEXT("Intelligence"), ENvAvSection::Attribute, 0x8009},
    {10, TEXT("AGILITY"), TEXT("Agility"), ENvAvSection::Attribute, 0x8009},
    {11, TEXT("LUCK"), TEXT("Luck"), ENvAvSection::Attribute, 0x8009},
    {12, TEXT("ACTION_POINTS"), TEXT("ActionPoints"), ENvAvSection::Derived, 0x0},
    {13, TEXT("CARRY_WEIGHT"), TEXT("CarryWeight"), ENvAvSection::Derived, 0x801},
    {14, TEXT("CRITICAL_CHANCE"), TEXT("CritChance"), ENvAvSection::Derived, 0x800},
    {15, TEXT("HEALING_RATE"), TEXT("HealRate"), ENvAvSection::Derived, 0x801},
    {16, TEXT("HEALTH"), TEXT("Health"), ENvAvSection::Derived, 0x10c1},
    {17, TEXT("MELEE_DAMAGE"), TEXT("MeleeDamage"), ENvAvSection::Derived, 0x800},
    {18, TEXT("DAMAGE_RESISTANCE"), TEXT("DamageResist"), ENvAvSection::Resistance, 0x800},
    {19, TEXT("POISON_RESISTANCE"), TEXT("PoisonResist"), ENvAvSection::Resistance, 0x800},
    {20, TEXT("RADIATION_RESISTANCE"), TEXT("RadResist"), ENvAvSection::Resistance, 0x800},
    {21, TEXT("SPEED_MULT"), TEXT("SpeedMult"), ENvAvSection::Derived, 0x801},
    {22, TEXT("FATIGUE"), TEXT("Fatigue"), ENvAvSection::Derived, 0x1841},
    {23, TEXT("KARMA"), TEXT("Karma"), ENvAvSection::Derived, 0x4000},
    {24, TEXT("EXPERIENCE_POINTS"), TEXT("XP"), ENvAvSection::Derived, 0x4000},
    {25, TEXT("PERCEPTION_CONDITION"), TEXT("PerceptionCondition"), ENvAvSection::Condition, 0x821},
    {26, TEXT("ENDURANCE_CONDITION"), TEXT("EnduranceCondition"), ENvAvSection::Condition, 0x821},
    {27, TEXT("LEFT_ATTACK_CONDITION"), TEXT("LeftAttackCondition"), ENvAvSection::Condition, 0x821},
    {28, TEXT("RIGHT_ATTACK_CONDITION"), TEXT("RightAttackCondition"), ENvAvSection::Condition, 0x821},
    {29, TEXT("LEFT_MOBILITY_CONDITION"), TEXT("LeftMobilityCondition"), ENvAvSection::Condition, 0x821},
    {30, TEXT("RIGHT_MOBILITY_CONDITION"), TEXT("RightMobilityCondition"), ENvAvSection::Condition, 0x821},
    {31, TEXT("BRAIN_CONDITION"), TEXT("BrainCondition"), ENvAvSection::Condition, 0x820},
    {32, TEXT("BARTER"), TEXT("Barter"), ENvAvSection::Skill, 0x10},
    {33, TEXT("BIG_GUNS"), TEXT("BigGuns"), ENvAvSection::Skill, 0x2000},
    {34, TEXT("ENERGY_WEAPONS"), TEXT("EnergyWeapons"), ENvAvSection::Skill, 0x410},
    {35, TEXT("EXPLOSIVES"), TEXT("Explosives"), ENvAvSection::Skill, 0x410},
    {36, TEXT("LOCKPICK"), TEXT("Lockpick"), ENvAvSection::Skill, 0x10},
    {37, TEXT("MEDICINE"), TEXT("Medicine"), ENvAvSection::Skill, 0x10},
    {38, TEXT("MELEE_WEAPONS"), TEXT("MeleeWeapons"), ENvAvSection::Skill, 0x410},
    {39, TEXT("REPAIR"), TEXT("Repair"), ENvAvSection::Skill, 0x10},
    {40, TEXT("SCIENCE"), TEXT("Science"), ENvAvSection::Skill, 0x10},
    {41, TEXT("SMALL_GUNS"), TEXT("Guns"), ENvAvSection::Skill, 0x410},
    {42, TEXT("SNEAK"), TEXT("Sneak"), ENvAvSection::Skill, 0x11},
    {43, TEXT("SPEECH"), TEXT("Speech"), ENvAvSection::Skill, 0x10},
    {44, TEXT("SURVIVAL"), TEXT("Survival"), ENvAvSection::Skill, 0x10},
    {45, TEXT("UNARMED"), TEXT("Unarmed"), ENvAvSection::Skill, 0x410},
    {46, TEXT("INVENTORY_WEIGHT"), TEXT("InventoryWeight"), ENvAvSection::Derived, 0x1},
    {47, TEXT("PARALYSIS"), TEXT("Paralysis"), ENvAvSection::Int, 0x1},
    {48, TEXT("INVISIBILITY"), TEXT("Invisibility"), ENvAvSection::Int, 0x0},
    {49, TEXT("CHAMELEON"), TEXT("Chameleon"), ENvAvSection::Int, 0x0},
    {50, TEXT("NIGHT_EYE_BONUS"), TEXT("NightEye"), ENvAvSection::Int, 0x0},
    {51, TEXT("TURBO"), TEXT("Turbo"), ENvAvSection::Int, 0x0},
    {52, TEXT("FIRE_RESISTANCE"), TEXT("FireResist"), ENvAvSection::Resistance, 0x0},
    {53, TEXT("WATER_BREATHING"), TEXT("WaterBreathing"), ENvAvSection::Int, 0x1},
    {54, TEXT("RADIATION_RADS"), TEXT("RadiationRads"), ENvAvSection::Int, 0x220},
    {55, TEXT("BLOODY_MESS"), TEXT("BloodyMess"), ENvAvSection::Int, 0x0},
    {56, TEXT("UNARMED_DAMAGE"), TEXT("UnarmedDamage"), ENvAvSection::Derived, 0x800},
    {57, TEXT("ASSISTANCE"), TEXT("Assistance"), ENvAvSection::AI, 0x101},
    {58, TEXT("ELECTRICAL_RESISTANCE"), TEXT("ElectricResist"), ENvAvSection::Resistance, 0x0},
    {59, TEXT("FROST_RESISTANCE"), TEXT("FrostResist"), ENvAvSection::Resistance, 0x0},
    {60, TEXT("ENERGY_RESISTANCE"), TEXT("EnergyResist"), ENvAvSection::Resistance, 0x0},
    {61, TEXT("EMP_RESISTANCE"), TEXT("EmpResist"), ENvAvSection::Resistance, 0x0},
    {62, TEXT("VARIABLE_01"), TEXT("Variable01"), ENvAvSection::Variable, 0x0},
    {63, TEXT("VARIABLE_02"), TEXT("Variable02"), ENvAvSection::Variable, 0x0},
    {64, TEXT("VARIABLE_03"), TEXT("Variable03"), ENvAvSection::Variable, 0x0},
    {65, TEXT("VARIABLE_04"), TEXT("Variable04"), ENvAvSection::Variable, 0x0},
    {66, TEXT("VARIABLE_05"), TEXT("Variable05"), ENvAvSection::Variable, 0x0},
    {67, TEXT("VARIABLE_06"), TEXT("Variable06"), ENvAvSection::Variable, 0x0},
    {68, TEXT("VARIABLE_07"), TEXT("Variable07"), ENvAvSection::Variable, 0x0},
    {69, TEXT("VARIABLE_08"), TEXT("Variable08"), ENvAvSection::Variable, 0x0},
    {70, TEXT("VARIABLE_09"), TEXT("Variable09"), ENvAvSection::Variable, 0x0},
    {71, TEXT("VARIABLE_10"), TEXT("Variable10"), ENvAvSection::Variable, 0x0},
    {72, TEXT("IGNORE_CRIPPLED_LIMBS"), TEXT("IgnoreCrippledLimbs"), ENvAvSection::Variable, 0x1},
    {73, TEXT("DEHYDRATION"), TEXT("Dehydration"), ENvAvSection::Int, 0x221},
    {74, TEXT("HUNGER"), TEXT("Hunger"), ENvAvSection::Int, 0x221},
    {75, TEXT("SLEEPDEPREVATION"), TEXT("SleepDeprevation"), ENvAvSection::Int, 0x221},
    {76, TEXT("DAMAGE_THRESHOLD"), TEXT("DamageThreshold"), ENvAvSection::Resistance, 0x800},
};

const FNvAvInfo* NvAvInfo(int32 Index)
{
    return (Index >= 0 && Index < NvAv::Count) ? &GAvTable[Index] : nullptr;
}

int32 NvFindAvByName(const FString& Name)
{
    for (const FNvAvInfo& I : GAvTable)
        if (Name.Equals(I.ScriptName, ESearchCase::IgnoreCase) || Name.Equals(I.EnumName, ESearchCase::IgnoreCase)) return I.Index;
    return -1;
}

// @fnv 0x0066fd90 etc: sections are index ranges (attribute 5..11, derived 12..31, skill 32..45).
bool NvAvIsSkill(int32 Index) { return Index >= NvAv::SkillFirst && Index <= NvAv::SkillLast; }
bool NvAvIsAttribute(int32 Index) { return Index >= NvAv::Strength && Index <= NvAv::Luck; }

// @fnv 0x0066f190
float NvAvClamp(int32 Index, float Value)
{
    const FNvAvInfo* I = NvAvInfo(Index);
    if (!I) return Value;
    if (I->Flags & 0x10) return FMath::Max(0.0f, FMath::Min(Value, 100.0f));
    if (I->Flags & 8)
    {
        const float Min = (I->Flags & 0x8000) ? 1.0f : 0.0f;
        return FMath::Max(Min, FMath::Min(Value, 10.0f));
    }
    return Value;
}

// Table at 0x0119b144 indexed by skill AV (the 14 values): Barter Cha, BigGuns End, Energy Per, Explosives Per,
// Lockpick Per, Medicine Int, Melee Str, Repair Int, Science Int, Guns Agi, Sneak Agi, Speech Cha, Survival End, Unarmed End.
// @fnv 0x00643bf0
int32 NvSkillPrimaryAttribute(int32 SkillAv)
{
    static const int32 T[14] = { NvAv::Charisma, NvAv::Endurance, NvAv::Perception, NvAv::Perception, NvAv::Perception,
        NvAv::Intelligence, NvAv::Strength, NvAv::Intelligence, NvAv::Intelligence, NvAv::Agility, NvAv::Agility,
        NvAv::Charisma, NvAv::Endurance, NvAv::Endurance };
    return NvAvIsSkill(SkillAv) ? T[SkillAv - NvAv::SkillFirst] : -1;
}

// Setting table at 0x0119b17c (+ skill offset): the GMST holding each skill's starting value.
static const TCHAR* const GSkillBaseGmst[14] = { TEXT("fAVDSkillBarterBase"), TEXT("fAVDSkillBigGunsBase"),
    TEXT("fAVDSkillEnergyWeaponsBase"), TEXT("fAVDSkillExplosivesBase"), TEXT("fAVDSkillLockpickBase"),
    TEXT("fAVDSkillMedicineBase"), TEXT("fAVDSkillMeleeWeaponsBase"), TEXT("fAVDSkillRepairBase"),
    TEXT("fAVDSkillScienceBase"), TEXT("fAVDSkillSmallGunsBase"), TEXT("fAVDSkillSneakBase"),
    TEXT("fAVDSkillSpeechBase"), TEXT("fAVDSkillSurvivalBase"), TEXT("fAVDSkillUnarmedBase") };

// ---------------- GMST ----------------
// The game's ESMs only list the settings they CHANGE. Every other setting keeps the engine's built-in default, which
// FNvGmst falls back to. A record in the load order always wins.
// Every row below was read from the installed exe's data, never typed: the exe's start-up code builds each setting from its name string and a default;
// "Exe" is the exe address of that default: for a float, the data cell its constructor call loads it from; for an int, 0 or 1, the address of the
// instruction that carries the value (push imm / fldz / fld1). The value is read as a number only.
// (The 3 settings that are not in the exe at all, e.g. fQuestDelayTime, come from FalloutNV.esm only and have no row.)
struct FGmstDefault { const TCHAR* Name; double Value; uint32 Exe; };
static const FGmstDefault GGmstDefaults[] = {
    {TEXT("fActorTurnAnimMinTime"), 0.30000001192092896, 0x01017870},   // runtimeFloatSettingKey220 / Default220 (units.json), read from the exe 2026-11-15
    {TEXT("fCharacterDefaultTurningSpeed"), 90.0, 0x010249D8},      // runtimeFloatSettingKey217 / Default217
    {TEXT("fActorSwimBreathBase"), 10.0, 0x01017B78},
    {TEXT("fActorSwimBreathMult"), 0.5, 0x01016248},
    {TEXT("fAlignEvilMaxKarma"), -250.0, 0x0101B2B8},
    {TEXT("fAlignGoodMinKarma"), 250.0, 0x0101B2D0},
    {TEXT("fAlignVeryEvilMaxKarma"), -750.0, 0x0101B2EC},
    {TEXT("fAlignVeryGoodMinKarma"), 750.0, 0x0101B308},
    {TEXT("fAVDActionPointsBase"), 65.0, 0x0102243C},
    {TEXT("fAVDActionPointsMult"), 2.0, 0x010162C0},
    {TEXT("fAVDCarryWeightMult"), 25.0, 0x010181E8},
    {TEXT("fAVDCarryWeightsBase"), 150.0, 0x010231D0},
    {TEXT("fAVDCritLuckBase"), 0.0, 0x00F5D0D9},
    {TEXT("fAVDCritLuckMult"), 1.0, 0x00F5D109},
    {TEXT("fAVDFatigueBase"), 90.0, 0x010249D8},
    {TEXT("fAVDFatigueEnduranceMult"), 20.0, 0x01017868},
    {TEXT("fAVDFatigueLevelMult"), 10.0, 0x01017B78},
    {TEXT("fAVDHealRateEndurance10Bonus"), 2.0, 0x010162C0},
    {TEXT("fAVDHealRateEndurance6Bonus"), 1.0, 0x00F5CFE9},
    {TEXT("fAVDHealRateEndurance7Bonus"), 1.0, 0x00F5D019},
    {TEXT("fAVDHealRateEndurance8Bonus"), 1.0, 0x00F5D049},
    {TEXT("fAVDHealRateEndurance9Bonus"), 2.0, 0x010162C0},
    {TEXT("fAVDDefaultBodyPartCondition"), 100.0, 0x01016410},   // setting 0x011cda70
    {TEXT("fAVDHealthEnduranceMult"), 5.0, 0x0101712C},
    {TEXT("fAVDHealthEnduranceOffset"), -1.0, 0x01012054},
    {TEXT("fAVDHealthLevelMult"), 20.0, 0x01017868},
    {TEXT("fAVDMeleeDamageStrengthMult"), 1.0, 0x00F5D169},
    {TEXT("fAVDMeleeDamageStrengthOffset"), -6.0, 0x0103395C},
    {TEXT("fAVDNPCFatigueBase"), 90.0, 0x010249D8},
    {TEXT("fAVDNPCFatigueEnduranceMult"), 20.0, 0x01017868},
    {TEXT("fAVDNPCHealthEnduranceMult"), 5.0, 0x0101712C},
    {TEXT("fAVDNPCHealthEnduranceOffset"), -1.0, 0x01012054},
    {TEXT("fAVDPoisonResistEnduranceMult"), 5.0, 0x0101712C},
    {TEXT("fAVDPoisonResistEnduranceOffset"), -1.0, 0x01012054},
    {TEXT("fAVDRadResistEnduranceMult"), 2.0, 0x010162C0},
    {TEXT("fAVDRadResistEnduranceOffset"), -1.0, 0x01012054},
    {TEXT("fAVDSkillBarterBase"), 3.0, 0x01017718},
    {TEXT("fAVDSkillBigGunsBase"), 0.0, 0x00F5D1F9},
    {TEXT("fAVDSkillEnergyWeaponsBase"), 0.0, 0x00F5D229},
    {TEXT("fAVDSkillExplosivesBase"), 3.0, 0x01017718},
    {TEXT("fAVDSkillLockpickBase"), 3.0, 0x01017718},
    {TEXT("fAVDSkillLuckBonusMult"), 0.5, 0x01016248},
    {TEXT("fAVDSkillMedicineBase"), 4.0, 0x0101E570},
    {TEXT("fAVDSkillMeleeWeaponsBase"), 12.0, 0x01018F7C},
    {TEXT("fAVDSkillPrimaryBonusMult"), 2.0, 0x010162C0},
    {TEXT("fAVDSkillRepairBase"), 3.0, 0x01017718},
    {TEXT("fAVDSkillScienceBase"), 4.0, 0x0101E570},
    {TEXT("fAVDSkillSmallGunsBase"), 7.0, 0x01018F98},
    {TEXT("fAVDSkillSneakBase"), 4.0, 0x0101E570},
    {TEXT("fAVDSkillSpeechBase"), 4.0, 0x0101E570},
    {TEXT("fAVDSkillSurvivalBase"), 0.0, 0x00F5D409},
    {TEXT("fAVDSkillUnarmedBase"), 15.0, 0x0101E580},
    {TEXT("fAVDTagSkillBonus"), 10.0, 0x01017B78},
    {TEXT("fAVDUnarmedDamageBase"), 2.0, 0x010162C0},
    {TEXT("fAVDUnarmedDamageMult"), 0.15, 0x01030FF4},
    {TEXT("fBarterBuyBase"), 1.5, 0x01016088},
    {TEXT("fBarterBuyMult"), -0.5, 0x0102295C},
    {TEXT("fBarterSellBase"), 0.5, 0x01016248},
    {TEXT("fBarterSellMult"), 0.5, 0x01016248},
    {TEXT("fDamageArmConditionBase"), 0.2, 0x0101DF44},
    {TEXT("fDamageArmConditionMult"), 0.8, 0x01030FF0},
    {TEXT("fDamageSkillBase"), 0.2, 0x0101DF44},
    {TEXT("fDamageSkillMult"), 1.8, 0x01053154},
    {TEXT("fDamageToArmorPercentage"), 0.5, 0x01016248},
    {TEXT("fDamageWeaponMult"), 1.0, 0x00F5FCD9},
    {TEXT("fLeveledLockMult"), 1.5, 0x01016088},
    {TEXT("fLockSkillBase"), 10.0, 0x01017B78},
    {TEXT("fMaxArmorRating"), 90.0, 0x010249D8},
    {TEXT("fMinDamMultiplier"), 0.2, 0x0101DF44},
    {TEXT("fReputationBumpAverage"), 4.0, 0x0101E570},
    {TEXT("fReputationBumpMajor"), 7.0, 0x01018F98},
    {TEXT("fReputationBumpMinor"), 2.0, 0x010162C0},
    {TEXT("fReputationBumpVeryMajor"), 12.0, 0x01018F7C},
    {TEXT("fReputationBumpVeryMinor"), 1.0, 0x00F53499},
    {TEXT("fReputationThresholdOne"), 0.15, 0x01030FF4},
    {TEXT("fReputationThresholdThree"), 1.0, 0x00F535E9},
    {TEXT("fReputationThresholdTwo"), 0.5, 0x01016248},
    {TEXT("fSpeechAutoSuccessThreshold"), 0.8, 0x01030FF0},
    {TEXT("fSpeechChallengeDispositionBase"), 50.0, 0x0101B268},
    {TEXT("fSpeechChallengeDispositionMultiplier"), 2.0, 0x010162C0},
    {TEXT("fSpeechChallengeMultiplier"), 1.0, 0x00F6AA89},
    {TEXT("fVATSHitChanceMult"), 1.0, 0x00F64CE9},
    {TEXT("fVATSMaxChance"), 95.0, 0x010180F0},
    {TEXT("fVATSRangeSpreadMax"), 2.0, 0x010162C0},
    {TEXT("fVATSScreenPercentFactor"), 1.0, 0x00F64D49},
    {TEXT("fVATSSpreadMult"), 1.0, 0x00F64D19},
    {TEXT("fVATSStealthMult"), 0.5, 0x01016248},
    {TEXT("iDialogueDummySpeakThisIntOrBelow"), 4.0, 0x00F69C43},
    {TEXT("iLevCreaLevelDifferenceMax"), 0.0, 0x00F480A3},
    {TEXT("iLevItemLevelDifferenceMax"), 0.0, 0x00F481D3},
    {TEXT("iLockLevelMaxAverage"), 50.0, 0x00F37853},
    {TEXT("iLockLevelMaxEasy"), 25.0, 0x00F37823},
    {TEXT("iLockLevelMaxHard"), 75.0, 0x00F37883},
    {TEXT("iLockLevelMaxImpossible"), 255.0, 0x00F378E3},
    {TEXT("iLockLevelMaxVeryEasy"), 0.0, 0x00F377F3},
    {TEXT("iLockLevelMaxVeryHard"), 100.0, 0x00F378B3},
    {TEXT("iKarmaMax"), 1000.0, 0x00F5C903},
    {TEXT("iKarmaMin"), -1000.0, 0x00F5C8D3},
    {TEXT("iMaxCharacterLevel"), 20.0, 0x00F6A693},
    {TEXT("iXPBase"), 200.0, 0x00F6A6C3},
    {TEXT("iXPBumpBase"), 100.0, 0x00F6A6F3},
};
static FString EdidOf(const FNvRecord& R)
{
    if (!R.EditorId.IsEmpty()) return R.EditorId;
    for (const FNvField& F : R.Fields)
        if (F.Signature == TEXT("EDID") && F.Bytes.Num() > 0)
            return FString(UTF8_TO_TCHAR(reinterpret_cast<const char*>(F.Bytes.GetData())));
    return FString();
}

FNvGmst::FNvGmst(UNvGameReader& Reader)
{
    for (int64 Id : Reader.ListRecords(TEXT("GMST")))
    {
        FNvRecord R; FString Err;
        if (!Reader.ReadRecord(Id, R, Err)) continue;
        const FString Name = EdidOf(R);
        if (Name.Len() < 2) continue;
        const TCHAR Kind = FChar::ToLower(Name[0]);
        for (const FNvField& F : R.Fields)
        {
            if (F.Signature != TEXT("DATA") || F.Bytes.Num() < 4) continue;
            if (Kind == 'f') { float V; FMemory::Memcpy(&V, F.Bytes.GetData(), 4); Values.Add(Name, V); }
            else if (Kind == 'i' || Kind == 'b') { int32 V; FMemory::Memcpy(&V, F.Bytes.GetData(), 4); Values.Add(Name, V); }
            break;
        }
    }
}

bool NvGmstDefault(const FString& EditorId, double& Out, uint32* ExeAddress)
{
    for (const FGmstDefault& D : GGmstDefaults)
        if (EditorId.Equals(D.Name, ESearchCase::IgnoreCase)) { Out = D.Value; if (ExeAddress) *ExeAddress = D.Exe; return true; }
    return false;
}
void NvGmstDefaultRows(TArray<TTuple<FString, double, uint32>>& Out)
{
    for (const FGmstDefault& D : GGmstDefaults) Out.Add(MakeTuple(FString(D.Name), D.Value, D.Exe));
}

bool FNvGmst::TryGet(const FString& EditorId, double& Out, bool* bFromDefault) const
{
    if (bFromDefault) *bFromDefault = false;
    if (const double* V = Values.Find(EditorId)) { Out = *V; return true; }
    for (const FGmstDefault& D : GGmstDefaults)
        if (EditorId.Equals(D.Name, ESearchCase::CaseSensitive)) { Out = D.Value; if (bFromDefault) *bFromDefault = true; return true; }
    return false;
}

FNvRules::FNvRules(UNvGameReader& Reader) : Settings(Reader) {}

double FNvRules::G(const TCHAR* EditorId) const
{
    double V = 0; bool bDefault = false;
    if (Settings.TryGet(EditorId, V, &bDefault)) { if (bDefault) FromDefault.AddUnique(EditorId); return V; }
    Missing.AddUnique(EditorId);
    return 0;
}

// ---------------- derived stats (fallout_shared/aiformulas.cpp) ----------------
// @fnv 0x00643a10
double FNvRules::CarryWeight(double Strength) const { return Strength * G(TEXT("fAVDCarryWeightMult")) + G(TEXT("fAVDCarryWeightsBase")); }
// @fnv 0x006439d0
double FNvRules::ActionPoints(double Agility) const { return Agility * G(TEXT("fAVDActionPointsMult")) + G(TEXT("fAVDActionPointsBase")); }
// @fnv 0x00643b10
double FNvRules::CritChance(double Luck) const { return G(TEXT("fAVDCritLuckBase")) + Luck * G(TEXT("fAVDCritLuckMult")); }

// @fnv 0x00643a70
double FNvRules::HealRate(int32 Endurance) const
{
    switch (Endurance)
    {
    case 6: return G(TEXT("fAVDHealRateEndurance6Bonus"));
    case 7: return G(TEXT("fAVDHealRateEndurance7Bonus"));
    case 8: return G(TEXT("fAVDHealRateEndurance8Bonus"));
    case 9: return G(TEXT("fAVDHealRateEndurance9Bonus"));
    case 10: return G(TEXT("fAVDHealRateEndurance10Bonus"));
    }
    return 0;
}

// ComputeActorLevel @fnv 0x006436c0. The part of Health that comes from Endurance and level
// (the record's base health is added by the actor).
double FNvRules::MaxHealth(double Endurance, int32 Level, bool bPlayer) const
{
    double R = bPlayer ? (Endurance + G(TEXT("fAVDHealthEnduranceOffset"))) * G(TEXT("fAVDHealthEnduranceMult"))
                       : (Endurance + G(TEXT("fAVDNPCHealthEnduranceOffset"))) * G(TEXT("fAVDNPCHealthEnduranceMult"));
    if (bPlayer && Level > 0) R += (Level - 1) * G(TEXT("fAVDHealthLevelMult"));
    return R;
}

// @fnv 0x00643870
double FNvRules::MaxFatigue(double Endurance, int32 Level, bool bPlayer) const
{
    double R = bPlayer ? G(TEXT("fAVDFatigueBase")) + Endurance * G(TEXT("fAVDFatigueEnduranceMult"))
                       : G(TEXT("fAVDNPCFatigueBase")) + Endurance * G(TEXT("fAVDNPCFatigueEnduranceMult"));
    if (bPlayer && Level > 0) R += (Level - 1) * G(TEXT("fAVDFatigueLevelMult"));
    return R;
}

// @fnv 0x00643b50 (only AV 17; a result at or below zero gives nothing)
double FNvRules::MeleeDamage(double Strength) const
{
    const double V = FMath::FloorToDouble((Strength + G(TEXT("fAVDMeleeDamageStrengthOffset"))) * G(TEXT("fAVDMeleeDamageStrengthMult")));
    return V > 0.0 ? V : 0.0;
}
// @fnv 0x00643ed0
double FNvRules::UnarmedDamage(double UnarmedSkill) const { return G(TEXT("fAVDUnarmedDamageMult")) * UnarmedSkill + G(TEXT("fAVDUnarmedDamageBase")); }
// @fnv 0x00643e40
double FNvRules::PoisonResist(double E) const { return (E + G(TEXT("fAVDPoisonResistEnduranceOffset"))) * G(TEXT("fAVDPoisonResistEnduranceMult")); }
double FNvRules::RadResist(double E) const { return (E + G(TEXT("fAVDRadResistEnduranceOffset"))) * G(TEXT("fAVDRadResistEnduranceMult")); }

// GetSkillValue @fnv 0x00643c90 with CalculateSkillValue @fnv 0x00643c20:
// base + floor(attr * primaryMult) + ceil(luck * luckMult), plus the tag bonus.
double FNvRules::SkillValue(int32 SkillAv, double Attribute, double Luck, bool bTagSkill) const
{
    if (!NvAvIsSkill(SkillAv)) return 0;
    double R = G(GSkillBaseGmst[SkillAv - NvAv::SkillFirst]);
    R += FMath::FloorToDouble(Attribute * G(TEXT("fAVDSkillPrimaryBonusMult")));
    R += FMath::CeilToDouble(Luck * G(TEXT("fAVDSkillLuckBonusMult")));
    if (bTagSkill) R += G(TEXT("fAVDTagSkillBonus"));
    return R;
}

// ComputeIntelligenceResult 0x00648c10 (called by GetLevelUpSkillPoints 0x00648bc0 with min(permanent Intelligence, 10)): floor(Int * 0.5 + 10), plus 1 when its
// second argument is even and Intelligence is odd. The 0.5 is exe data 0x01011588 (read as a number), the 10.0 a literal in the function.
// The second argument is whatever GetActorValueOwnerType() returns for the player's actor-value owner (the NPC budget code passes `true`); what it is for the player is not
// in the decompile, so the "+1 when even and odd" term is OFF and the plain value is returned (registered as unproven below).
static FNvUnproven U_SkillPointsTerm(TEXT("Rules"), TEXT("level-up skill points: the +1 term (2nd argument of ComputeIntelligenceResult)"), TEXT("searched: gameplayformulas.cpp 0x00648c10 / 0x00648bc0, levelupmenu.cpp, tesnpc.cpp callers; the argument is the owner's GetActorValueOwnerType() (player value not in the decompile), NPC callers pass true"));
int32 FNvRules::SkillPointsPerLevel(int32 Intelligence, int32 /*Level: not the term's input, see above*/) const
{
    const int32 Int = FMath::Min(Intelligence, 10);
    return (int32)FMath::FloorToDouble(Int * 0.5 + 10.0);
}

// @fnv 0x00648b50
int32 FNvRules::XpForLevel(int32 Level) const
{
    if (Level <= 1) return 0;
    int32 Total = (int32)G(TEXT("iXPBase"));
    int32 Base = Total;
    const int32 Bump = (int32)G(TEXT("iXPBumpBase"));
    for (int32 i = 1; i < Level - 1; ++i) { Base += Bump; Total += Base; }
    return Total;
}
int32 FNvRules::MaxLevel() const { return (int32)G(TEXT("iMaxCharacterLevel")); }
// @fnv 0x00648a10
double FNvRules::SwimBreathTime(int32 Endurance) const { return G(TEXT("fActorSwimBreathBase")) + Endurance * G(TEXT("fActorSwimBreathMult")); }

// ---------------- reputation ----------------
// GetReputationRank @fnv 0x00616950: ratio = current / maximum (the REPU DATA float is the maximum).
int32 FNvRules::ReputationRank(double Ratio) const
{
    const double One = G(TEXT("fReputationThresholdOne")), Two = G(TEXT("fReputationThresholdTwo")), Three = G(TEXT("fReputationThresholdThree"));
    if (Ratio >= One && Ratio < Two) return 1;
    if (Ratio >= Two && Ratio < Three) return 2;
    if (Ratio >= Three) return 3;
    return 0;
}

// @fnv 0x00616a90 ("Second" = positive/fame rank, "First" = negative/infamy rank, as the decompile names them)
int32 FNvRules::ReputationThreshold(int32 Mode, int32 Second, int32 First)
{
    if (Second == 0 && First == 0) return 1;
    if (Mode == 0)
    {
        if (Second == 1 && First == 1) return 3;
        if (Second == 3) { if (First == 2) return 2; if (First == 3) return 5; }
        if (Second == 2) { if (First == 3) return 2; if (First == 2) return 4; }
    }
    else if (Mode == 1)
    {
        if (Second == 1 && First == 0) return 4;
        if (Second == 2) { if (First == 0) return 5; if (First == 1) return 2; }
        if (Second == 3) { if (First == 0) return 6; if (First == 1) return 3; }
    }
    else if (Mode == 2)
    {
        if (First == 1 && Second == 0) return 4;
        if (First == 2) { if (Second == 0) return 5; if (Second == 1) return 2; }
        if (First == 3) { if (Second == 0) return 6; if (Second == 1) return 3; }
    }
    return 0;
}

// What the result means is proven by its caller, the stats menu (statsmenu.cpp 0x007dd090, case 23): 0 good, 1 neutral, 2 bad, 3 saintly (very good), 4 evil (very evil)
// -> the karma icon files karma_good / neutral / bad / saintly / evil. Defaults 750 / 250 / -250 / -750 read from the exe.
// port: 0x0047e040 TESActorBaseData_GetAlignmentForKarma full: the evil side is tested first, both limits inclusive. The four settings, by the exe's start-up code (mov ecx, setting;
//   push name, FalloutNV.exe 0x00f3a35d..0x00f3a3ed): 20 = 0x011c5144 fAlignEvilMaxKarma, 21 = 0x011c4e54 fAlignGoodMinKarma, 22 = 0x011c4f64 fAlignVeryEvilMaxKarma,
//   23 = 0x011c5090 fAlignVeryGoodMinKarma.
int32 FNvRules::AlignmentForKarma(double Karma) const
{
    if (Karma <= G(TEXT("fAlignEvilMaxKarma"))) return Karma <= G(TEXT("fAlignVeryEvilMaxKarma")) ? 4 : 2;     // src: setting 20, then 22
    if (Karma >= G(TEXT("fAlignGoodMinKarma"))) return Karma >= G(TEXT("fAlignVeryGoodMinKarma")) ? 3 : 0;     // src: setting 21, then 23
    return 1;
}

// ---------------- barter and locks ----------------
// Gameplayformulas_GetSkillPriceMultipliers 0x00649050: buy = base + mult * skill / 100, sell the same with its own pair. The four settings are identified by the exe's own
// start-up table (setting object address <- key string): 0x011d03c4 fBarterBuyBase, 0x011d040c fBarterBuyMult, 0x011d0760 fBarterSellBase, 0x011d0370 fBarterSellMult.
// src: gameplayformulas.cpp 0x00649050; exe data (key string -> object address pairs)
// @fnv 0x00649050
void FNvRules::PriceMultipliers(int32 Skill, double& Buy, double& Sell) const
{
    Buy = G(TEXT("fBarterBuyBase")) + G(TEXT("fBarterBuyMult")) * Skill / 100.0;
    Sell = G(TEXT("fBarterSellBase")) + G(TEXT("fBarterSellMult")) * Skill / 100.0;
}
// @fnv 0x00648d30
int32 FNvRules::ForceLockChance(int32 PlayerSkill, int32 LockLevelMax) const
{
    return FMath::Max(FMath::Min(PlayerSkill - LockLevelMax + (int32)G(TEXT("fLockSkillBase")), 100), 0);
}

// ---------------- combat ----------------
// @fnv 0x00646d00 (decompile constants 0.75 and 0.67)
double FNvRules::WeaponConditionMult(double H) { return H > 0.75 ? 1.0 : 1.0 - (0.75 - H) * 0.67; }
// @fnv 0x00646d40 (decompile constant 0.5, data cell 0x01011588)
double FNvRules::ArmorConditionFactor(double H) { return H > 0.5 ? 1.0 : 1.0 - (0.5 - H) * 1.0; }
// @fnv 0x00646360
double FNvRules::ArmorDT(double Rating, double ConditionFraction) { return Rating * ArmorConditionFactor(ConditionFraction); }

// CalcWeaponDamage @fnv 0x00644ce0 (combatformulas.cpp CombatDamageCalculator::CalculateWeaponDamage) for the gun / melee base case only. NOT done: perk entry points (ApplyPerkModifiers),
// ammo effects (AMEF), the VATS and teammate terms, crits, sneak, jam / reload. Registered below; the result is the plain number without them.
static FNvUnproven U_DamagePerks(TEXT("Rules"), TEXT("weapon damage: perk entry points, ammo effects, VATS / teammate / crit / sneak terms"), TEXT("searched: combatformulas.cpp CalculateWeaponDamage 0x00645380, bgsentrypointfunction.cpp; not ported (the perk entry-point system is a separate large part)"));
double FNvRules::WeaponDamage(const FNvWeaponDamageIn& In) const
{
    const bool bMelee = In.AnimType >= 0 && In.AnimType <= 2;
    const double Base = G(TEXT("fDamageWeaponMult")) * In.BaseDamage;
    double Bonus = 0;
    if (In.AnimType == 0 || In.AnimType == 1 || In.AnimType == 2 || In.AnimType == 13) Bonus = In.MeleeDamageAv;
    double SkillMultA = 1.0;
    if (bMelee) SkillMultA = In.ArmCondition * G(TEXT("fDamageArmConditionMult")) + G(TEXT("fDamageArmConditionBase"));
    double K = SkillMultA;
    if (In.AnimType != 0) K = G(TEXT("fDamageSkillBase")) + G(TEXT("fDamageSkillMult")) * (0.01 * In.SkillValue) * SkillMultA;
    K *= In.Mult;
    return ((Base + In.AmmoBonus) * K + Bonus) * WeaponConditionMult(In.ConditionFraction);
}

// HitDamage::HitData_ReduceDamage @fnv 0x009b5a30 (hitdata.cpp). NOT done: blocking, perk entry points, ammo effects (AMEF, ammo DT / DR multipliers).
static FNvUnproven U_ReduceDamageTerms(TEXT("Rules"), TEXT("damage reduction: blocking, perk entry points, ammo effect DT/DR multipliers"), TEXT("searched: hitdata.cpp HitData_ReduceDamage 0x009b5a30; not ported"));
// decompile constants: 100 (percent), 0.05 (teammate bonus per Endurance point).
FNvDamageResult FNvRules::ReduceDamage(double Damage, double TargetDR, double TargetDT, bool bTeammate, double PlayerEndurance) const
{
    FNvDamageResult R;
    R.Original = Damage;
    R.MinimumDamage = Damage * G(TEXT("fMinDamMultiplier"));
    double Res = FMath::Min(TargetDR, 100.0) / 100.0;
    if (bTeammate) Res *= 1.0 + PlayerEndurance * 0.05;
    const double MaxRes = G(TEXT("fMaxArmorRating")) / 100.0;
    if (Res > MaxRes) Res = MaxRes;
    R.Resisted = (Damage * Res) * G(TEXT("fDamageToArmorPercentage")); // CalcDamageToArmor @fnv 0x006462e0
    double D = (1.0 - Res) * Damage;
    double Thr = FMath::Max(TargetDT, 0.0);
    if (bTeammate) Thr *= 1.0 + PlayerEndurance * 0.05;
    D = D - Thr;
    R.Resisted += FMath::Min(Thr, D - R.MinimumDamage) * G(TEXT("fDamageToArmorPercentage"));
    if (D < R.MinimumDamage) { D = R.MinimumDamage; R.bThresholdBeatAll = true; }
    R.Damage = D;
    return R;
}

// GetHitChance: only the gun branch (0x00646f70) is ported. The non-gun branches and GetSpread (no body in the decompile) are not.
static FNvUnproven U_HitChance(TEXT("Rules"), TEXT("VATS hit chance: melee / thrown / unarmed branches, GetSpread"), TEXT("searched: combatformulas.cpp, hitdata.cpp, vats.cpp; GetSpread has no body in the decompile; only the gun branch is ported"));
// GetHitChance gun branch @fnv 0x00646f70. decompile constants: 100 (percent), pi/180 (data cell 0x01023128).
double FNvRules::VatsGunHitChance(double Distance, double WeaponSpread, double SpreadBonus, double TargetBoundSize, double BaseChance, double ConditionMult, bool bStealth) const
{
    const double W = FMath::Min(G(TEXT("fVATSScreenPercentFactor")), 1.0);
    const double CondMult = W * ConditionMult + (1.0 - W);
    const double Spread = WeaponSpread + SpreadBonus;
    const double Cone = FMath::Tan(Spread * G(TEXT("fVATSSpreadMult")) * 0.01745329238474369) * Distance;
    const double Area = Cone * Cone * 3.1415927410125732;
    double TargetArea = TargetBoundSize / 3.0 * TargetBoundSize;
    if (Cone * 2.0 < TargetBoundSize) TargetArea = (Cone * 2.0) / TargetBoundSize * TargetArea;
    double Ratio = 0.0;
    if (Area > 0.0) Ratio = FMath::Min(TargetArea / Area, G(TEXT("fVATSRangeSpreadMax")));
    double Odds = G(TEXT("fVATSHitChanceMult")) * CondMult * Ratio * BaseChance;
    if (bStealth) Odds *= G(TEXT("fVATSStealthMult"));
    return FMath::Min(Odds, G(TEXT("fVATSMaxChance"))) / 100.0;
}
