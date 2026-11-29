#pragma once
#include "CoreMinimal.h"
#include "NewVegasReader.h"

// Game rules as plain functions. No world needed: every number the decompile does not hard-code comes from
// the game's own GMST records (read by editor id). Decompile addresses are in NvRules.cpp (// @fnv 0x...).

// ---- Actor values (decompile include/ActorValue.h + ActorValue::LoadActorValueDefinitions 0x0066f260) ----
enum class ENvAvSection : uint8 { Attribute, Derived, Skill, AI, Condition, Int, Resistance, Variable };

struct FNvAvInfo
{
    int32 Index;
    const TCHAR* EnumName;     // decompile enum name, e.g. ENDURANCE
    const TCHAR* ScriptName;   // what scripts and the engine call it, e.g. Endurance
    ENvAvSection Section;
    uint32 Flags;              // 0x10 clamp 0..100, 0x8 clamp 0/1..10, 0x8000 min 1 (see ClampValue)
};

namespace NvAv
{
    enum : int32
    {
        Strength = 5, Perception = 6, Endurance = 7, Charisma = 8, Intelligence = 9, Agility = 10, Luck = 11,
        ActionPoints = 12, CarryWeight = 13, CriticalChance = 14, HealingRate = 15, Health = 16, MeleeDamage = 17,
        DamageResistance = 18, PoisonResistance = 19, RadiationResistance = 20, SpeedMult = 21, Fatigue = 22,
        Karma = 23, ExperiencePoints = 24,
        LeftAttackCondition = 27, RightAttackCondition = 28, LeftMobilityCondition = 29, RightMobilityCondition = 30,
        SkillFirst = 32, Barter = 32, BigGuns = 33, EnergyWeapons = 34, Explosives = 35, Lockpick = 36, Medicine = 37,
        MeleeWeapons = 38, Repair = 39, Science = 40, SmallGuns = 41, Sneak = 42, Speech = 43, Survival = 44,
        Unarmed = 45, SkillLast = 45, UnarmedDamage = 56, DamageThreshold = 76, Count = 77
    };
}

const FNvAvInfo* NvAvInfo(int32 Index);                       // null when out of 0..76
int32 NvFindAvByName(const FString& Name);                    // script name or enum name, case-insensitive; -1 if none
bool NvAvIsSkill(int32 Index);                                // decompile ActorValue::IsSkill
bool NvAvIsAttribute(int32 Index);
float NvAvClamp(int32 Index, float Value);                    // @fnv 0x0066f190
int32 NvSkillPrimaryAttribute(int32 SkillAv);                 // table at 0x0119b144 (+32 skill offset), -1 if not a skill

// ---- GMST access by editor id ----
bool NvGmstDefault(const FString& EditorId, double& Out, uint32* ExeAddress = nullptr);   // the exe's built-in default of a setting (see NvRules.cpp), false = none known
void NvGmstDefaultRows(TArray<TTuple<FString, double, uint32>>& Out);                  // every default row: name, value, exe address (for the report)
class FNvGmst
{
public:
    explicit FNvGmst(UNvGameReader& Reader);
    bool TryGet(const FString& EditorId, double& Out, bool* bFromDefault = nullptr) const; // load-order record first, then the engine default. f.. float, i../b.. integer.
    int32 Num() const { return Values.Num(); }  // settings found in the plugins
private:
    TMap<FString, double> Values;
};

// ---- Rules ----
struct FNvDamageResult
{
    double Damage = 0;        // final damage after DR and DT (HitDamage::HitData_ReduceDamage)
    double Original = 0;      // damage before reduction
    double Resisted = 0;      // what the armour soaked up (feeds armour wear)
    double MinimumDamage = 0; // floor = original * fMinDamMultiplier
    bool bThresholdBeatAll = false; // DT removed every point of damage (the game then shows the DT icon)
};

struct FNvWeaponDamageIn
{
    int32 BaseDamage = 0;       // WEAP DATA base damage
    int32 AnimType = 3;         // WEAP DNAM animation type (0 hand-to-hand, 1/2 melee, 3.. guns, 13 thrown)
    double SkillValue = 0;      // owner's current value of the weapon's skill AV
    double MeleeDamageAv = 0;   // owner's MeleeDamage (AV 17) for melee/thrown, UnarmedDamage (AV 56) for hand to hand
    double ArmCondition = 1.0;  // arm condition factor (CombatFormulas_GetArmCondition), 1 = healthy
    double ConditionFraction = 1.0; // weapon health fraction 0..1
    double AmmoBonus = 0;       // ammo damage bonus already multiplied out (0 when none)
    double Mult = 1.0;          // afMult
};

class FNvRules
{
public:
    explicit FNvRules(UNvGameReader& Reader);

    const FNvGmst& Gmst() const { return Settings; }
    bool Has(const TCHAR* EditorId) const { double D; return Settings.TryGet(EditorId, D); }
    double G(const TCHAR* EditorId) const;                     // 0 when missing; the name is then listed in MissingSettings()
    const TArray<FString>& MissingSettings() const { return Missing; }
    const TArray<FString>& SettingsFromEngineDefault() const { return FromDefault; } // used, but not overridden by any plugin

    // Derived stats (aiformulas.cpp)
    double CarryWeight(double Strength) const;
    double ActionPoints(double Agility) const;
    double CritChance(double Luck) const;
    double HealRate(int32 Endurance) const;
    double MaxHealth(double Endurance, int32 Level, bool bPlayer) const;
    double MaxFatigue(double Endurance, int32 Level, bool bPlayer) const;
    double MeleeDamage(double Strength) const;
    double UnarmedDamage(double UnarmedSkill) const;
    double PoisonResist(double Endurance) const;
    double RadResist(double Endurance) const;
    double SkillValue(int32 SkillAv, double Attribute, double Luck, bool bTagSkill) const;
    int32 SkillPointsPerLevel(int32 Intelligence, int32 Level) const;
    int32 XpForLevel(int32 Level) const;                       // total XP needed to reach Level
    int32 MaxLevel() const;
    double SwimBreathTime(int32 Endurance) const;

    // Reputation (tesreputation.cpp, staging/blk_00600000_od.cpp)
    int32 ReputationRank(double Ratio) const;                  // 0..3 from fReputationThreshold One/Two/Three
    static int32 ReputationThreshold(int32 Mode, int32 PositiveRank, int32 NegativeRank);
    int32 AlignmentForKarma(double Karma) const;               // 0 good, 1 neutral, 2 evil, 3 very good, 4 very evil

    // Barter and locks (gameplayformulas.cpp)
    void PriceMultipliers(int32 BarterSkill, double& Buy, double& Sell) const;
    int32 ForceLockChance(int32 PlayerSkill, int32 LockLevelMax) const;

    // Combat (combatformulas.cpp, HitDamage::HitData_ReduceDamage)
    static double WeaponConditionMult(double HealthFraction);
    static double ArmorConditionFactor(double HealthFraction);
    static double ArmorDT(double Rating, double ConditionFraction);
    double WeaponDamage(const FNvWeaponDamageIn& In) const;
    // TargetDR = target's current DamageResist AV (18), TargetDT = current DamageThreshold AV (76).
    // For a player teammate the game multiplies both by 1 + player Endurance * 0.05 (pass bTeammate + PlayerEndurance).
    FNvDamageResult ReduceDamage(double Damage, double TargetDR, double TargetDT, bool bTeammate = false, double PlayerEndurance = 0) const;
    // The gun branch of GetHitChance (0x00646f70): returns 0..1.
    double VatsGunHitChance(double Distance, double WeaponSpread, double SpreadBonus, double TargetBoundSize, double BaseChance, double ConditionMult, bool bStealth) const;

private:
    FNvGmst Settings;
    mutable TArray<FString> Missing;
    mutable TArray<FString> FromDefault;
};
