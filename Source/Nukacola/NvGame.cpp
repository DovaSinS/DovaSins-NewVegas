// The live New Vegas game state (UNvGame). References load from their records on first use, the game clock and the
// quest / object scripts run each frame, and the actions the game performs on references live here. The script
// commands that call these actions are in NvScriptWorld*.cpp, the condition answers in NvConditionsWorld.cpp.
// Decompile addresses are in // @fnv comments. Nothing here touches UE actors: it changes state and broadcasts.
#include "NvGame.h"
#include "NvEffects.h"
#include "NvPackages.h"
#include "NvActors.h"            // NvControllerShape: an actor's controller capsule(s), for the trigger test
#include "NewVegasReader.h"
#include "NvForms.h"
#include "NvRules.h"
#include "NvConditions.h"
#include "NvDialogue.h"
#include "NvIntro.h"
#include "NvCharGen.h"           // FNvCharScreen::Code: a character screen over the talk keeps the top menu
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "HAL/FileManager.h"
#include "Serialization/MemoryWriter.h"
#include "Serialization/MemoryReader.h"
#include "Misc/Parse.h"
#include "Misc/ConfigCacheIni.h"

using namespace NvScr;

// ---- rows registered as unproven by the game-state area (Check-Reader.ps1 -Check Unproven prints them) ----
static FNvUnproven U_ZoneLevel(TEXT("Game"), TEXT("level used to roll leveled items on a reference (encounter zone level)"), TEXT("searched: tesobjectrefr.cpp TESObjectREFR_GetCalcLevel 0x00567e10 (zone level, else player level), bgsencounterzone.cpp GetCalculatedLevel 0x00526190: it multiplies by a float setting that is only an anonymous global (originalRuntimeFloatSetting36, no name in the decompile). The player's level is used instead"));
static FNvUnproven U_Activate(TEXT("Game"), TEXT("default activation of doors / containers / pickups (UNvGame::Activate)"), TEXT("searched: tesobjectdoor.cpp, tesobjectcont.cpp, doorlock.cpp (CanUnlockDoor is the AI path). The real TESObjectREFR::Activate (lockpick menu, owner checks, crime, open / close animation sequences, activate-state events) is not ported: a locked door opens only for a key holder, a container opens, an item is picked up"));
static FNvUnproven U_PlaceAtMeDir(TEXT("Script"), TEXT("PlaceAtMe distance and direction arguments"), TEXT("searched: tesscriptfunctions.cpp Cmd_PlaceAtMe_Execute 0x005c4a70 calls PlaceAtMe(ref, form, count, distance, direction, 1.0f); that function has no body in the decompile. The object is placed at the reference"));
static FNvUnproven U_RespawnFlags(TEXT("Game"), TEXT("actor respawn / dead-body cleanup rules"), TEXT("searched: actor.cpp, tesactorbasedata.cpp (flag bits: essential 2, PC level mult 0x80 proven); the respawn timer and flag are not used: references never respawn or vanish"));

// ------------------------------------------------------------------------------------------------ UE conversion
// A reference's rotation matrix is built by TESObjectREFR_GetOrientation, which calls NiMatrix3::FromEulerAnglesXYZ(rx, ry, rz)
// with the reference's angles in radians; the matrix is Rx * (Ry * Rz) and is applied to column vectors (v' = R v).
// The three axis matrices are written out below exactly as that function fills them (row, column).
// src: tesobjectrefr.cpp TESObjectREFR_GetOrientation 0x0056fa00; nimatrix3.cpp NiMatrix3::FromEulerAnglesXYZ 0x00a59540
//      (the product is NiMatrix3::operator* 0x0043f8d0 = this * other). A positive z turns north (+Y) toward east (+X): clockwise heading.
// Game axes are right handed (X east, Y north, Z up). UE is left handed; NvPosToUE mirrors Y, so the rotation is conjugated
// with the same mirror: R_ue(i,j) = m_i * m_j * R(i,j) with m = (1,-1,1). The turn each angle makes on screen is then the game's own.
// Not applied: the game builds actors with only the z angle when the reference's virtual check at vtable slot 0x40 says so; callers pass what they want drawn.
FTransform NvToUE(const FVector& GamePos, const FVector& RotRadians, float Scale)
{
    auto Axis = [](int32 A, double Ang)
    {
        const double C = FMath::Cos(Ang), S = FMath::Sin(Ang);
        FMatrix44d M = FMatrix44d::Identity;      // used as a plain 3x3 table: M.M[row][col]
        if (A == 0) { M.M[1][1] = C; M.M[1][2] = S; M.M[2][1] = -S; M.M[2][2] = C; }
        else if (A == 1) { M.M[0][0] = C; M.M[0][2] = -S; M.M[2][0] = S; M.M[2][2] = C; }
        else { M.M[0][0] = C; M.M[0][1] = S; M.M[1][0] = -S; M.M[1][1] = C; }
        return M;
    };
    auto Mul = [](const FMatrix44d& L, const FMatrix44d& R)
    {
        FMatrix44d O = FMatrix44d::Identity;
        for (int32 Row = 0; Row < 3; ++Row) for (int32 Col = 0; Col < 3; ++Col) O.M[Row][Col] = L.M[Row][0] * R.M[0][Col] + L.M[Row][1] * R.M[1][Col] + L.M[Row][2] * R.M[2][Col];
        return O;
    };
    const FMatrix44d Rg = Mul(Axis(0, RotRadians.X), Mul(Axis(1, RotRadians.Y), Axis(2, RotRadians.Z)));
    constexpr double Mir[3] = { 1.0, -1.0, 1.0 };
    FVector3d Col[3];
    for (int32 J = 0; J < 3; ++J) Col[J] = FVector3d(Mir[0] * Mir[J] * Rg.M[0][J], Mir[1] * Mir[J] * Rg.M[1][J], Mir[2] * Mir[J] * Rg.M[2][J]);
    FMatrix44d Ue = FMatrix44d::Identity;
    for (int32 J = 0; J < 3; ++J) { Ue.M[J][0] = Col[J].X; Ue.M[J][1] = Col[J].Y; Ue.M[J][2] = Col[J].Z; }   // UE matrices hold the rotated axes as rows
    return FTransform(FQuat(Ue), NvPosToUE(GamePos), FVector(Scale));
}
FVector NvPosToUE(const FVector& G) { return FVector(G.X * NvUnitCm, -G.Y * NvUnitCm, G.Z * NvUnitCm); }
FVector NvPosFromUE(const FVector& U) { return FVector(U.X / NvUnitCm, -U.Y / NvUnitCm, U.Z / NvUnitCm); }

// ------------------------------------------------------------------------------------------------ binding FWorld -> UNvGame
namespace
{
TMap<const FWorld*, TWeakObjectPtr<UNvGame>>& Bound() { static TMap<const FWorld*, TWeakObjectPtr<UNvGame>> M; return M; }
bool IsRefSig(const FString& S) { return S == TEXT("REFR") || S == TEXT("ACHR") || S == TEXT("ACRE") || S == TEXT("PGRE") || S == TEXT("PMIS") || S == TEXT("PBEA"); }
bool IsActorSig(const FString& S) { return S == TEXT("NPC_") || S == TEXT("CREA"); }
bool IsLeveledSig(const FString& S) { return S == TEXT("LVLI") || S == TEXT("LVLN") || S == TEXT("LVLC"); }
bool IsItemSig(const FString& S)
{
    static const TCHAR* K[] = { TEXT("MISC"), TEXT("KEYM"), TEXT("ALCH"), TEXT("BOOK"), TEXT("NOTE"), TEXT("IMOD"), TEXT("INGR"), TEXT("CHIP"), TEXT("CMNY"), TEXT("CCRD"), TEXT("CDCK"), TEXT("WEAP"), TEXT("ARMO"), TEXT("AMMO") };
    for (const TCHAR* T : K) if (S == T) return true;
    return false;
}
}
UNvGame* NvGameFor(const FWorld& World) { const TWeakObjectPtr<UNvGame>* P = Bound().Find(&World); return P ? P->Get() : nullptr; }
void UNvGame::Bind()
{
    Bound().Add(&Script, this); bBound = true; Script.Reader = Reader; NvRegisterCondAdapters();
    Script.QuestDelayDefault = 5.f; // src: global_object_initializers.cpp g_011cac68, units.json args VA 0x01037400/0x0101712c: fQuestScriptDelayTime:MAIN, float 5
    if (Reader)
    {
        FConfigFile Ini; Ini.Read(FPaths::Combine(Reader->DataRoot, TEXT(".."), TEXT("Fallout_default.ini")));
        Ini.GetFloat(TEXT("MAIN"), TEXT("fQuestScriptDelayTime"), Script.QuestDelayDefault); // src: Fallout_default.ini [MAIN] fQuestScriptDelayTime
        Ini.GetBool(TEXT("General"), TEXT("bDisableAllGore"), bDisableAllGore);          // src: ini [General] bDisableAllGore (Script_IsGoreDisabledConditionFunction 0x005a5a50)
    }
}

void UNvGame::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
    Reader = Collection.InitializeDependency<UNvGameReader>();
    Bind();
}
void UNvGame::Deinitialize() { Bound().Remove(&Script); Super::Deinitialize(); }
void UNvGame::Tick(float DeltaSeconds) { Advance(DeltaSeconds); }
// port: 0x00851cd0 PlayerCharacter_UpdateTotalPlayingTime full + 0x00851d10 UpdateSaveTimestamp full: +0x790 += the clock (gm_GetTickCount, ms) - the stamp +0x78c; stamp = now.
//   GetField790 0x00851cb0 calls it before every read. The clock here: FPlatformTime (ms).
void UNvGame::UpdateTotalPlayingTime()
{
    const double Now = FPlatformTime::Seconds() * 1000.0;
    PlayMs += Now - PlayStampMs; PlayStampMs = Now;
}

// ------------------------------------------------------------------------------------------------ small lookups
FNvRules& UNvGame::Rules() { if (!RulesPtr) RulesPtr = MakeShared<FNvRules>(*Reader); return *RulesPtr; }

FString UNvGame::FormSig(int64 Id)
{
    if (Id <= 0 || !Reader) return FString();
    if (const FString* S = SigCache.Find(Id)) return *S;
    FNvRecord R; FString Err; FString Sig;
    if (Reader->ReadRecord(Id, R, Err)) Sig = R.Signature;
    SigCache.Add(Id, Sig);
    return Sig;
}

int64 UNvGame::GlobalByName(const FString& EditorId)
{
    if (!bGlobalsLoaded && Reader)
    {
        bGlobalsLoaded = true;
        for (int64 Id : Reader->ListRecords(TEXT("GLOB")))
        {
            FNvRecord R; FString Err;
            if (Reader->ReadRecord(Id, R, Err) && !R.EditorId.IsEmpty()) GlobalIds.Add(R.EditorId.ToLower(), Id);
        }
    }
    const int64* P = GlobalIds.Find(EditorId.ToLower());
    return P ? *P : 0;
}

int64 UNvGame::FormByEditorId(const FString& Sig, const FString& EditorId)
{
    if (!Reader) return 0;
    const FString Key = Sig + TEXT(":") + EditorId.ToLower();
    if (const int64* P = EdidCache.Find(Key)) return *P;
    int64 Found = 0;
    for (int64 Id : Reader->ListRecords(Sig))
    {
        FNvRecord R; FString Err;
        if (Reader->ReadRecord(Id, R, Err) && R.EditorId.Equals(EditorId, ESearchCase::IgnoreCase)) { Found = Id; break; }
    }
    EdidCache.Add(Key, Found);
    return Found;
}

const TArray<int64>& UNvGame::CellRefs(int64 CellId)
{
    TArray<int64>* P = CellRefCache.Find(CellId);
    if (!P) P = &CellRefCache.Add(CellId, Reader ? Reader->ListCellReferences(CellId) : TArray<int64>());
    return *P;
}

void UNvGame::ShowMessage(const FString& Text, int64 Form, const FString& Icon)
{
    MessageIcon = Icon;
    if (FParse::Param(FCommandLine::Get(), TEXT("NvTrace"))) UE_LOG(LogTemp, Display, TEXT("NVTRACE message form=%08X text=%s"), uint32(Form), *Text);
    { static const double T0 = FPlatformTime::Seconds(); UE_LOG(LogTemp, Display, TEXT("NV_MSG at %.1f s (game hour %.3f, menu %d, controls %02x) form=%08X: %s"), FPlatformTime::Seconds() - T0, GameHour, MenuModeCode, DisabledControls, uint32(Form), *Text.Left(80)); }   // when each HUD message fires (first message = 0 s)
    if (MessageLog.Num() < 300) MessageLog.Add(Text);
    OnMessage.Broadcast(Text, Form);
}

void UNvGame::NotePartial(const FString& Name, const TCHAR* Why)
{
    const FString Key = FString::Printf(TEXT("%s (%s)"), *Name, Why);
    int32& N = PartialCount.FindOrAdd(Key);
    if (N++ == 0) NotImplemented.AddUnique(Key);
}

void UNvGame::MergeRun(FRun& From)
{
    for (const FString& E : From.Errors) if (RunLog.Errors.Num() < 200) RunLog.Errors.Add(E);
    for (const FString& W : From.Warnings) RunLog.Warn(W);
    for (const TPair<FString, int32>& P : From.NotImplementedCount)
    {
        int32& N = NotImplementedCount.FindOrAdd(P.Key); N += P.Value;
        NotImplemented.AddUnique(P.Key);
        RunLog.NotImplementedCount.FindOrAdd(P.Key) += P.Value;
    }
    RunLog.CallsRun += From.CallsRun; RunLog.CallsSkipped += From.CallsSkipped; RunLog.LinesRun += From.LinesRun;
    for (const FString& T : From.Trace) if (RunLog.bTrace && RunLog.Trace.Num() < 4000) RunLog.Trace.Add(T);
}

// ------------------------------------------------------------------------------------------------ leveled lists
// TESLeveledList::PopulateContainerWithLeveledItems + SelectLeveledObject
// @fnv 0x00487f70
void UNvGame::RollLeveled(int64 ListId, int32 Level, int32 Count, TMap<int64, int32>& Out, int32 Depth)
{
    if (Depth > 8 || !Reader || Count <= 0) return;
    FNvRecord Rec; FString Err; NvForms::FLeveled L;
    if (!Reader->ReadRecord(ListId, Rec, Err) || !NvForms::NvReadLeveled(*Reader, Rec, L, Err)) return;
    for (const FNvLeveledAdd& A : LeveledAdds.FindRef(ListId))
    {
        NvForms::FLeveled::FEntry E; E.Level = int16(A.Level); E.Ref = A.Item; E.Count = int16(A.Count); L.Entries.Add(E);
    }
    L.Entries.StableSort([](const NvForms::FLeveled::FEntry& A, const NvForms::FLeveled::FEntry& B) { return A.Level < B.Level; });
    const bool bAllBelow = (L.Flags & 1) != 0, bEach = (L.Flags & 2) != 0, bUseAll = (L.Flags & 4) != 0;
    int32 Chance = L.ChanceNone;
    if (L.Global) { bool bF = false; const double G = Script.GetGlobal(L.Global, bF); if (bF) Chance = int32(G); }
    int32 SelLevel = FMath::Max(Level, 1);
    if (bAllBelow)
    {
        int32 Max = 0; for (const auto& E : L.Entries) Max = FMath::Max<int32>(Max, E.Level);
        SelLevel = FMath::Min(SelLevel, Max);
    }
    const bool bItem = L.Type == TEXT("LVLI");
    const int32 MaxDiff = int32(Rules().G(bItem ? TEXT("iLevItemLevelDifferenceMax") : TEXT("iLevCreaLevelDifferenceMax")));

    // @fnv 0x00487d00 SelectLeveledObject
    auto Select = [&](int64& OutForm, int32& OutCount)
    {
        OutForm = 0; OutCount = 0;
        if (Chance > 0 && Script.Random.RandRange(0, 99) < Chance) return;
        int32 MinLevel = SelLevel;
        if (bAllBelow) MinLevel = MaxDiff ? SelLevel - MaxDiff : -1;
        int32 Choices = 1, LastLevel = 0, First = -1; bool bFound = false;
        for (int32 I = 0; I < L.Entries.Num(); ++I)
        {
            const int32 EL = L.Entries[I].Level;
            if (EL > SelLevel) break;
            if (EL > LastLevel && (LastLevel == 0 || !bFound))
            {
                if (EL >= MinLevel) bFound = true;
                Choices = 1; First = I; LastLevel = EL;
            }
            else ++Choices;
        }
        if (First < 0) return;
        const int32 Idx = First + Script.Random.RandRange(0, Choices - 1);
        if (Idx >= L.Entries.Num()) return;
        OutForm = L.Entries[Idx].Ref; OutCount = L.Entries[Idx].Count;
    };
    TMap<int64, int32> Sel;
    auto Add = [&](int64 Form, int32 N)
    {
        if (!Form || N <= 0) return;
        if (IsLeveledSig(FormSig(Form))) RollLeveled(Form, Level, N, Sel, Depth + 1); else Sel.FindOrAdd(Form) += N;
    };
    if (bEach)
    {
        for (int32 I = 0; I < Count; ++I) { int64 F; int32 N; Select(F, N); Add(F, N); }
        for (const TPair<int64, int32>& P : Sel) Out.FindOrAdd(P.Key) += P.Value;
        return;
    }
    if (bUseAll) { if (Script.Random.RandRange(0, 99) >= Chance) for (const auto& E : L.Entries) Add(E.Ref, E.Count); }
    else { int64 F; int32 N; Select(F, N); Add(F, N); }
    for (const TPair<int64, int32>& P : Sel) Out.FindOrAdd(P.Key) += P.Value * Count;   // ScaleEntryCounts(count)
}

// ------------------------------------------------------------------------------------------------ reference loading
// The level of an actor from its base data. With "PC Level Mult" (flag 0x80) the stored level is a multiplier * 1000: level = (ushort)(player level * mult),
// then a minimum / maximum clamp (min first; the max only when the min did not apply). Without the flag it is the stored level.
// src: actor.cpp TESActorBaseData::GetLevel 0x0047ded0 (the clamp is an if / else-if), TESActorBaseData::SetMatchesPCLevel 0x005d1070 (flag 0x80)
static int32 NvActorLevel(const NvForms::FActor& A, int32 PlayerLvl)
{
    if (!A.UsesLevelMult) return int32(A.LevelRaw);
    int32 L = int32(uint16(PlayerLvl * double(A.LevelRaw) / 1000.0));
    if (A.CalcMin > 0 && L < int32(A.CalcMin)) L = int32(A.CalcMin);
    else if (A.CalcMax > 0 && L > int32(A.CalcMax)) L = int32(A.CalcMax);
    return L;
}

// The player's level: the highest level whose XP threshold (GamePlayFormulas 0x00648b50) the player's XP has reached, up to iMaxCharacterLevel.
int32 UNvGame::PlayerLevel()
{
    FNvRefState* P = FindLoaded(NvPlayerRef);
    if (!P) return 1;
    const double Xp = P->Value(NvAv::ExperiencePoints);
    FNvRules& R = Rules();
    int32 L = 1;
    const int32 Max = R.MaxLevel();      // iMaxCharacterLevel: the plugin's value, else the exe default (NvRules.cpp)
    while (L < Max && Xp >= R.XpForLevel(L + 1)) ++L;
    return L;
}

FNvRefState& UNvGame::Ref(int64 Id)
{
    if (TSharedPtr<FNvRefState>* P = Refs.Find(Id)) return **P;
    TSharedPtr<FNvRefState> S = MakeShared<FNvRefState>();
    S->Id = Id; Refs.Add(Id, S);
    LoadRef(*S);
    return *S;
}

namespace
{
void ActorAvs(UNvGame& G, FNvRefState& S, const NvForms::FActor& A, const FNvRecord& BaseRec, bool bPlayer)
{
    FNvRules& R = G.Rules();
    uint8 Special[7] = {};
    if (A.IsCreature())
    {   // CREA DATA: 10 bytes of type/skills/health, then SPECIAL (the Cond check reads the same bytes)
        for (const FNvField& F : BaseRec.Fields) if (F.Signature == TEXT("DATA") && F.Bytes.Num() >= 17) { for (int32 I = 0; I < 7; ++I) Special[I] = F.Bytes[10 + I]; break; }
    }
    else for (int32 I = 0; I < 7; ++I) Special[I] = A.Special[I];
    for (int32 I = 0; I < 7; ++I) S.ValueBase.Add(NvAv::Strength + I, Special[I]);
    const double End = Special[NvAv::Endurance - NvAv::Strength], Agi = Special[NvAv::Agility - NvAv::Strength];
    const double Str = Special[0], Luck = Special[NvAv::Luck - NvAv::Strength];
    const int32 Level = FMath::Max(S.Level, 1);
    const double BaseHealth = A.IsCreature() ? double(A.Health) : double(A.BaseHealth);
    S.ValueBase.Add(NvAv::Health, float(BaseHealth + R.MaxHealth(End, Level, bPlayer)));
    S.ValueBase.Add(NvAv::Fatigue, float(A.Fatigue + R.MaxFatigue(End, Level, bPlayer)));
    S.ValueBase.Add(NvAv::ActionPoints, float(R.ActionPoints(Agi)));
    S.ValueBase.Add(NvAv::CarryWeight, float(R.CarryWeight(Str)));
    S.ValueBase.Add(NvAv::CriticalChance, float(R.CritChance(Luck)));
    S.ValueBase.Add(NvAv::HealingRate, float(R.HealRate(int32(End))));
    S.ValueBase.Add(NvAv::MeleeDamage, float(R.MeleeDamage(Str)));
    S.ValueBase.Add(NvAv::PoisonResistance, float(R.PoisonResist(End)));
    S.ValueBase.Add(NvAv::RadiationResistance, float(R.RadResist(End)));
    S.ValueBase.Add(NvAv::SpeedMult, A.SpeedMultiplier ? float(A.SpeedMultiplier) : 100.f);
    S.ValueBase.Add(NvAv::Karma, A.Karma);
    S.ValueBase.Add(NvAv::ExperiencePoints, 0.f);
    S.ValueBase.Add(NvAv::DamageResistance, 0.f);
    S.ValueBase.Add(NvAv::DamageThreshold, 0.f);
    // the seven body part conditions (perception, endurance, left / right attack, left / right mobility, brain: actor values 25..31) are derived, all by the same function
    for (int32 I = NvAv::LeftAttackCondition - 2; I <= NvAv::LeftAttackCondition + 4; ++I) S.ValueBase.Add(I, float(R.G(TEXT("fAVDDefaultBodyPartCondition"))));   // src: actorvalue.cpp RegisterActorValue(25..31, AiFormulas_AVDeriveBodyPartCondition) = GMST fAVDDefaultBodyPartCondition (aiformulas.cpp ~122)
    if (!A.IsCreature())
    {
        const bool bAuto = (A.ConfigFlags & 0x10) != 0;    // "auto calc stats" (NPC_ ACBS flag bit 4)
        TSet<int32> Tag;
        if (bAuto && A.Class)
        {
            FNvRecord CR; FString Err; NvForms::FClass C;
            if (G.Reader->ReadRecord(A.Class, CR, Err) && NvForms::NvReadClass(*G.Reader, CR, C, Err)) for (int32 T : C.TagSkills) Tag.Add(T);
        }
        for (int32 I = 0; I < 14; ++I)
        {
            const int32 Av = NvAv::SkillFirst + I;
            double V = A.SkillValues[I];
            if (bAuto) V = R.SkillValue(Av, Special[FMath::Clamp(NvSkillPrimaryAttribute(Av) - NvAv::Strength, 0, 6)], Luck, Tag.Contains(Av));
            S.ValueBase.Add(Av, float(V + A.SkillOffsets[I]));
        }
    }
}
}

// Loads one reference: placement and extra data from the REFR/ACHR/ACRE record, flags/lock/teleport/owner, the
// base form's inventory (leveled lists rolled), actor values, factions.
void UNvGame::LoadRef(FNvRefState& S)
{
    if (!Reader) return;
    FNvRecord Rec; FString Err;
    int64 BaseId = 0;
    int32 Count = 1;
    if (S.Id == NvPlayerRef)
    {
        BaseId = NvPlayerBase; S.bLoaded = true; S.bPersistent = true; S.Cell = PlayerCell; S.World = PlayerWorld;
    }
    else
    {
        if (!Reader->ReadRecord(S.Id, Rec, Err) || !IsRefSig(Rec.Signature)) return;
        NvForms::FRef R;
        if (!NvForms::NvReadRef(*Reader, Rec, R, Err)) return;
        S.bLoaded = true; BaseId = R.Base; S.Base = R.Base; S.Cell = Rec.CellId; S.World = Rec.WorldId;
        S.Pos = R.Position; S.Rot = R.RotationRadians; S.Scale = R.Scale > 0 ? R.Scale : 1.f;
        S.bPersistent = R.Persistent; S.bDisabled = R.InitiallyDisabled;
        // XLOC is the lock data (20 bytes): level byte, key, flag byte, then two u32 (difficulty, value). Loading it ALWAYS locks the reference: the game reads the 20 bytes
        // and then calls LockExtraData::SetLocked(true), so the flag byte in the file (0 for every placed lock in FalloutNV.esm) does not decide.
        // src: extradatalist.cpp ExtraDataList::LoadFromFile case 'XLOC' (0x434f4c58): file->Read(data, 0x14); data->SetLocked(true) 0x00430a90;
        //      LockExtraData::IsLocked 0x005021a0 (flag bit 0), GetLevel 0x00430a10 (flag bit 2 = leveled lock, level byte first)
        if (R.HasLock)
        {
            S.bHasLock = true; S.LockFlags = uint8(R.LockFlags | 1); S.bLocked = true; S.LockLevel = R.LockLevel; S.Key = R.LockKey;
            if (R.LockUnknown.Num() >= 4) FMemory::Memcpy(&S.LockDifficulty, R.LockUnknown.GetData(), 4);
        }
        if (R.HasEnableParent) { S.EnableParent = R.EnableParent; S.bEnableOpposite = (R.EnableParentFlags & 1) != 0; }
        if (R.HasPrimitive) { S.PrimType = uint8(FMath::Min<uint32>(R.PrimitiveType, 255)); S.PrimHalf = R.PrimitiveBounds.GetAbs(); S.PrimLayer = R.CollisionLayer.IsSet() ? int8(R.CollisionLayer.GetValue() & 0x7F) : int8(-1); }   // src: BGSPrimitiveBox::SetRadii 0x004a6640 stores absolute values; XTRI = ExtraCollisionData (extradatalist.cpp load case 0x49525458)
        S.LinkedRef = R.LinkedRef; S.Owner = R.Owner;
        if (R.HasTeleport) { S.TeleportRef = R.TeleportDoor; S.TeleportPos = R.TeleportPosition; S.TeleportRot = R.TeleportRotation; }
        if (R.Count.IsSet()) Count = R.Count.GetValue();
    }
    S.Base = BaseId;
    FNvRecord BaseRec;
    if (!BaseId || !Reader->ReadRecord(BaseId, BaseRec, Err)) return;
    S.BaseSig = BaseRec.Signature;
    if (Count > 1) S.Misc.Add(TEXT("Count"), float(Count));

    if (IsActorSig(S.BaseSig))
    {
        NvForms::FActor A;
        if (!NvForms::NvReadActor(*Reader, BaseRec, A, Err)) return;
        const bool bPlayer = S.Id == NvPlayerRef;
        S.bEssential = EssentialOverride.Contains(BaseId) ? EssentialOverride.FindRef(BaseId) : (A.ConfigFlags & 0x2) != 0;
        if (bPlayer) S.Level = PlayerLevel();
        else S.Level = NvActorLevel(A, PlayerLevel());
        for (const NvForms::FFactionRank& F : A.Factions) S.Factions.Add(F.Faction, F.Rank);
        ActorAvs(*this, S, A, BaseRec, bPlayer);
    }
    RollBaseItems(S, BaseRec);
}

// The base form's inventory (actor CNTO, container CNTO), leveled lists rolled, into S.Items.
// A template actor with "use inventory" (template flag 0x100) supplies the list instead.
void UNvGame::RollBaseItems(FNvRefState& S, const FNvRecord& BaseRec)
{
    FString Err; TArray<NvForms::FItem> Items;
    if (IsActorSig(BaseRec.Signature))
    {
        NvForms::FActor A;
        if (!NvForms::NvReadActor(*Reader, BaseRec, A, Err)) return;
        Items = A.Items;
        if (A.Template && (A.TemplateFlags & 0x100))
        {
            FNvRecord TR; NvForms::FActor Tpl;
            if (Reader->ReadRecord(A.Template, TR, Err) && IsActorSig(TR.Signature) && NvForms::NvReadActor(*Reader, TR, Tpl, Err)) Items = Tpl.Items;
        }
    }
    else if (BaseRec.Signature == TEXT("CONT"))
    {
        NvForms::FWorldObject W;
        if (NvForms::NvReadWorldObject(*Reader, BaseRec, W, Err)) Items = W.Items;
    }
    const int32 Lvl = PlayerLevel();
    for (const NvForms::FItem& It : Items)
    {
        if (!It.Item || It.Count == 0) continue;
        if (IsLeveledSig(FormSig(It.Item))) RollLeveled(It.Item, Lvl, FMath::Max(1, It.Count), S.Items);
        else S.Items.FindOrAdd(It.Item) += It.Count;
    }
}

void UNvGame::ResetInventory(int64 Id)
{
    FNvRefState& S = Ref(Id);
    FNvRecord B; FString Err;
    if (!S.bLoaded || !S.Base || !Reader->ReadRecord(S.Base, B, Err)) return;
    S.Items.Reset(); S.Equipped.Reset();
    RollBaseItems(S, B);
    Changed(Id, ENvRefChange::Items);
}

bool UNvGame::IsInteriorCell(int64 CellId)
{
    if (const bool* B = InteriorCache.Find(CellId)) return *B;
    bool bInt = false; FNvRecord R; FString Err; NvForms::FCell C;
    if (Reader && Reader->ReadRecord(CellId, R, Err) && NvForms::NvReadCell(*Reader, R, C, Err)) bInt = C.IsInterior();
    InteriorCache.Add(CellId, bInt);
    return bInt;
}

// ------------------------------------------------------------------------------------------------ enable / disable / delete
// port: 0x00569060 TESObjectREFR_GetMapMarkerData part + 0x00438ca0 MapMarkerData::Load part (only the FNAM flags byte is kept here)
bool UNvGame::MarkerFlags(int64 Id, uint8& Out)
{
    if (const uint8* F = MapMarkerFlags.Find(Id)) { Out = *F; return true; }
    if (!Reader || !Id) return false;
    FNvRecord Rec; FString Err; NvForms::FRef R;
    if (!Reader->ReadRecord(Id, Rec, Err) || !NvForms::NvReadRef(*Reader, Rec, R, Err) || !R.IsMapMarker) return false;
    Out = R.MapMarkerFlags; return true;
}

bool UNvGame::IsEnabled(int64 Id)
{
    FNvRefState& S = Ref(Id);
    if (!S.bLoaded || S.bDeleted) return false;
    // A reference with an enable parent follows it (the "opposite" flag flips it); the chain is walked up to the root.
    TArray<int64> Chain; Chain.Add(Id);
    while (Chain.Num() < 9) { const FNvRefState& C = Ref(Chain.Last()); if (!C.EnableParent || !Ref(C.EnableParent).bLoaded) break; Chain.Add(C.EnableParent); }
    bool bState = !Ref(Chain.Last()).bDisabled;
    for (int32 I = Chain.Num() - 2; I >= 0; --I) bState = (bState != Ref(Chain[I]).bEnableOpposite);
    return bState;
}

void UNvGame::SetEnabled(int64 Id, bool bEnabled)
{
    FNvRefState& S = Ref(Id);
    if (!S.bLoaded) return;
    if (S.bDisabled == !bEnabled && Id != NvPlayerRef) { return; }
    S.bDisabled = !bEnabled;
    if (!bEnabled) NvCombat::LeavePlayerList(*this, Id);   // src: TESObjectREFR_Disable 0x00574400 calls PlayerCharacter_RemoveActorFromPlayercombatList 0x0093a660
    Changed(Id, ENvRefChange::Enabled);
    for (const TPair<int64, TSharedPtr<FNvRefState>>& P : Refs)     // children that follow this reference
        if (P.Value->EnableParent == Id) OnRefChanged.Broadcast(P.Key, ENvRefChange::Enabled);
}

// Script_AddPendingEnabledReference. @fnv 0x005aa580
void UNvGame::QueueEnable(int64 Id) { PendingDisable.Remove(Id); PendingFadeDisable.Remove(Id); PendingDelete.Remove(Id); PendingEnable.AddUnique(Id); }
// Script_AddPendingDisabledReference. @fnv 0x005aa500
void UNvGame::QueueDisable(int64 Id, bool bFade) { PendingEnable.Remove(Id); if (bFade) PendingFadeDisable.AddUnique(Id); else PendingDisable.AddUnique(Id); }
void UNvGame::QueueDelete(int64 Id) { PendingDelete.AddUnique(Id); }

// Script_RunDelayedScriptActionsOnReferences: enables, then disables, then fade-disables, then deletes. @fnv 0x005aa720
void UNvGame::FlushDelayed()
{
    if (bInFlush) return;
    bInFlush = true;
    TArray<int64> E = MoveTemp(PendingEnable), D = MoveTemp(PendingDisable), F = MoveTemp(PendingFadeDisable), X = MoveTemp(PendingDelete);
    PendingEnable.Reset(); PendingDisable.Reset(); PendingFadeDisable.Reset(); PendingDelete.Reset();
    for (int64 Id : E) SetEnabled(Id, true);
    for (int64 Id : D) SetEnabled(Id, false);
    for (int64 Id : F) NvFxFadeOutThenDisable(*this, Id);   // the game waits for the fade node to stop being visible, then disables (0x005aa720): NvEffects.cpp times the fade
    for (int64 Id : X) DeleteRef(Id);
    bInFlush = false;
}

void UNvGame::DeleteRef(int64 Id)
{
    FNvRefState& S = Ref(Id);
    if (!S.bLoaded || S.bDeleted) return;
    S.bDeleted = true; S.bDisabled = true;
    Changed(Id, ENvRefChange::Deleted);
}

// ------------------------------------------------------------------------------------------------ placement
void UNvGame::SetPos(int64 Id, int64 Cell, int64 World, const FVector& Pos, const FVector& Rot)
{
    FNvRefState& S = Ref(Id);
    S.Cell = Cell; S.World = World; S.Pos = Pos; S.Rot = Rot;
    if (Id == NvPlayerRef) { PlayerCell = Cell; PlayerWorld = World; }
    Changed(Id, ENvRefChange::Moved);
}

// MoveToMarker (Script_MoveToFunctionBase 0x005ccb20): see the comment inside.

void UNvGame::MoveTo(int64 Id, int64 TargetRef, const FVector& Offset)
{
    FNvRefState& S = Ref(Id);
    const FNvRefState& T = Ref(TargetRef);
    if (!T.bLoaded) return;
    // Script_MoveToFunctionBase 0x005ccb20: position = marker position + offset (world axes). The player takes the marker's x and z angles; any other
    // reference takes the marker's z angle and x = 0 (SetAngleOnReferenceZ(marker z), SetAngleOnReferenceX(0)); y is untouched.
    // The game does this only when the destination cell is loaded; otherwise it sets x to a "not set" marker value. A destination is treated as loaded here.
    FVector Rot = S.Rot;
    if (Id == NvPlayerRef) { Rot.X = T.Rot.X; Rot.Z = T.Rot.Z; } else { Rot.X = 0; Rot.Z = T.Rot.Z; }
    SetPos(Id, T.Cell, T.World, T.Pos + Offset, Rot);
}

int64 UNvGame::PlaceAtMe(int64 AtRef, int64 BaseForm, int32 Count, const FVector& Offset)
{
    const FString Sig = FormSig(BaseForm);
    if (Sig.IsEmpty() || Count < 1) return 0;
    const FNvRefState At = Ref(AtRef);
    int64 Last = 0;
    for (int32 I = 0; I < Count; ++I)
    {
        TMap<int64, int32> Pick;
        int64 Form = BaseForm;
        if (IsLeveledSig(Sig)) { RollLeveled(BaseForm, PlayerLevel(), 1, Pick); if (!Pick.Num()) continue; for (const TPair<int64, int32>& P : Pick) { Form = P.Key; break; } }
        const int64 Id = 0xFF000000LL + DynamicNext++;
        TSharedPtr<FNvRefState> S = MakeShared<FNvRefState>(); S->Id = Id; Refs.Add(Id, S);
        S->bLoaded = true; S->bDynamic = true; S->Base = Form; S->BaseSig = FormSig(Form);
        S->Cell = At.Cell; S->World = At.World; S->Pos = At.Pos + Offset; S->Rot = At.Rot;
        if (IsActorSig(S->BaseSig))
        {   // an actor: load inventory and values the same way placed ones do
            FNvRecord BR; FString Err; NvForms::FActor A;
            if (Reader->ReadRecord(Form, BR, Err) && NvForms::NvReadActor(*Reader, BR, A, Err))
            {
                S->bEssential = (A.ConfigFlags & 0x2) != 0; S->Level = NvActorLevel(A, PlayerLevel());   // essential = ACBS flag 2 (TESActorBaseData::SetEssential 0x005cd8f0)
                for (const NvForms::FFactionRank& F : A.Factions) S->Factions.Add(F.Faction, F.Rank);
                ActorAvs(*this, *S, A, BR, false);
                const int32 Lvl = PlayerLevel();
                for (const NvForms::FItem& It : A.Items)
                    if (It.Item && It.Count) { if (IsLeveledSig(FormSig(It.Item))) RollLeveled(It.Item, Lvl, FMath::Max(1, It.Count), S->Items); else S->Items.FindOrAdd(It.Item) += It.Count; }
            }
        }
        Last = Id;
        Changed(Id, ENvRefChange::Enabled);
    }
    return Last;
}

// ------------------------------------------------------------------------------------------------ inventory
int32 UNvGame::ItemCount(int64 Id, int64 Item)
{
    FNvRefState& S = Ref(Id);
    if (FormSig(Item) == TEXT("FLST"))
    {
        int32 N = 0; FNvRecord R; FString Err; NvForms::FFormList F;
        if (Reader->ReadRecord(Item, R, Err) && NvForms::NvReadFormList(*Reader, R, F, Err)) for (int64 E : F.Forms) N += S.Items.FindRef(E);
        for (int64 E : FormListAdds.FindRef(Item)) N += S.Items.FindRef(E);
        return N;
    }
    return S.Items.FindRef(Item);
}

void UNvGame::AddItem(int64 Id, int64 Item, int32 Count)
{
    if (!Count || !Item) return;
    FNvRefState& S = Ref(Id);
    int32& N = S.Items.FindOrAdd(Item);
    const int32 Before = N;
    N = FMath::Max(0, N + Count);
    const bool bAdded = N > Before;
    if (N == 0) { S.Items.Remove(Item); S.Equipped.Remove(Item); }
    Changed(Id, ENvRefChange::Items);
    if (bAdded) RunBlock(Item, BlockOnAdd, Id, true);   // OnAdd of the item's own script (container as parameter)
}

// ------------------------------------------------------------------------------------------------ activation
// TESObjectREFR::Activate as the script command drives it (Script_ActivateFunction @fnv 0x005b59f0): the target's
// own OnActivate block replaces the default; a script that calls Activate on itself gets the default.
bool UNvGame::Activate(int64 Id, int64 By, bool bUseDefault)
{
    FNvRefState& S = Ref(Id);
    if (!S.bLoaded || S.bDeleted) return false;
    if (!IsEnabled(Id)) return false;
    S.ActionRef = By;
    static TSet<int64> InBlock;       // default activation while a script's OnActivate for this reference is running
    static bool bActivated = false;   // src: TESObjectREFR::Activate 0x00573170 g_bActActivated: set by a default activation that worked
    // bUseDefault: the script command Activate with its 2nd argument 0 sets OBJECT_ACTION_USE_DEFAULT on the reference first (Script_ActivateFunction
    // 0x005b59f0), so the reference does its own default action and its OnActivate block does not run
    if (!bUseDefault && !InBlock.Contains(Id) && HasBlock(Id, BlockOnActivate))
    {   // src: 0x00573170: the block runs for any activator (NPCs too); the call returns g_bActActivated, true only when the script's own Activate did the default
        InBlock.Add(Id); bActivated = false;
        RunBlock(Id, BlockOnActivate, By, true);
        InBlock.Remove(Id);
        const bool bDid = bActivated; bActivated = false; return bDid;
    }
    const bool bDone = DefaultActivate(Id, By);
    if (bDone) bActivated = true;
    return bDone;
}

// the base object's own activation (TESObjectREFR::Activate 0x00573170, the switch on the base form type)
bool UNvGame::DefaultActivate(int64 Id, int64 By)
{
    FNvRefState& S = Ref(Id);
    const FString& Sig = S.BaseSig;
    if (Sig == TEXT("DOOR"))
    {
        if (S.bLocked)
        {
            const bool bKey = S.Key && By && ItemCount(By, S.Key) > 0;
            if (!bKey) return false;
            S.bLocked = false; S.LockFlags &= ~1; S.LockDifficulty = 0; Changed(Id, ENvRefChange::Lock);
        }
        if (S.TeleportRef)
        {
            const FNvRefState& D = Ref(S.TeleportRef);
            if (D.bLoaded) { SetPos(By ? By : NvPlayerRef, D.Cell, D.World, S.TeleportPos, S.TeleportRot); return true; }
        }
        S.bOpen = !S.bOpen; Changed(Id, ENvRefChange::Open);
        return true;
    }
    if (Sig == TEXT("CONT"))
    {
        if (S.bLocked) { const bool bKey = S.Key && By && ItemCount(By, S.Key) > 0; if (!bKey) return false; S.bLocked = false; S.LockFlags &= ~1; S.LockDifficulty = 0; Changed(Id, ENvRefChange::Lock); }
        S.bOpen = true; Changed(Id, ENvRefChange::Open);
        RunBlock(Id, BlockOnOpen);
        return true;
    }
    if (Sig == TEXT("FURN") && By) return NvUseFurniture(*this, By, Id);   // any actor, the player too: sit on the closest free marker (NvPackages.cpp)
    if (IsItemSig(Sig) && By)
    {   // pick up: the item goes into the activator's inventory, the reference leaves the world
        const int32 N = S.Misc.Contains(TEXT("Count")) ? int32(S.Misc.FindRef(TEXT("Count"))) : 1;
        S.bDeleted = true; S.bDisabled = true;
        Changed(Id, ENvRefChange::Deleted);
        AddItem(By, S.Base, FMath::Max(1, N));
        return true;
    }
    if (Id == NvPlayerRef && By && By != NvPlayerRef && IsActorSig(Ref(By).BaseSig)) return NvActorActivatesPlayer(*this, Id, By);   // TESNPC::Activate 0x00607990 with an NPC activator (NvPackages.cpp)
    if ((Sig == TEXT("NPC_") || Sig == TEXT("CREA")) && By == NvPlayerRef && !S.bDead)
    {
        extern bool NvStartConversation(UNvGame& Game, int64 SpeakerRef);   // NvDialogue.cpp
        return NvStartConversation(*this, Id);
    }
    return false;
}

bool UNvGame::HasBlock(int64 Id, int32 Block)
{
    if (NoScriptCache.Contains(Id)) return false;
    FInstance* I = Script.InstanceFor(Id);
    if (!I || !I->Prog) { NoScriptCache.Add(Id); return false; }
    for (const FLine& L : I->Prog->Lines) if (L.Op == OpBegin && L.BlockType == Block) return true;
    return false;
}

bool UNvGame::RunBlock(int64 Id, int32 Block, int64 FormArg, bool bHasForm, int32 IntArg, bool bHasInt, int64 OwnerOverride)
{
    const int64 Owner = OwnerOverride ? OwnerOverride : Id;
    if (!HasBlock(Owner, Block)) return false;
    FInstance* I = Script.InstanceFor(Owner);
    if (!I || !I->Prog || !I->Prog->bCanRun || RunDepth > 6) return false;
    ++RunDepth;
    FRun Run; Run.bTrace = RunLog.bTrace;
    NvScr::FEvent E; E.Block = Block; E.bHasForm = bHasForm; E.Form = FormArg; E.bHasInt = bHasInt; E.Int = IntArg;
    RunEvent(Script, *I, Run, E, Id);
    --RunDepth;
    MergeRun(Run);
    return true;
}

bool UNvGame::RunResult(const TSharedPtr<FProgram>& Prog, int64 OwnerForm, int64 SelfRef)
{
    if (!Prog || Prog->IsEmpty() || !Prog->bCanRun || RunDepth > 6) return false;
    FInstance Inst; Inst.Init(Prog, OwnerForm);
    ++RunDepth;
    FRun Run; Run.bTrace = RunLog.bTrace;
    RunOnce(Script, Inst, Run, SelfRef);
    --RunDepth;
    MergeRun(Run);
    return Run.Errors.Num() == 0;
}

// ------------------------------------------------------------------------------------------------ actors
float UNvGame::Av(int64 Id, int32 AvIndex)
{
    FNvRefState& S = Ref(Id);
    float V = S.Value(AvIndex);
    if (Id == NvPlayerRef && AvIndex == NvAv::ExperiencePoints) V = float(S.ValueBase.FindRef(AvIndex) + S.ValueMod.FindRef(AvIndex));
    return V;
}

// port: 0x00647d10 GamePlayFormulas_GetActorWalkSpeed part, the armour term: the worn armour of the upper body (Actor_GetArmorBeingWorn(2) 0x00891b90 ->
// InventoryChanges_GetWornItem 0x004c8c10: a worn ARMO that covers biped slot 2; the caller is Actor::CalculateRunSpeed 0x00885a50) slows the walk by
// fMoveHeavyArmorPenalty when heavy (TESBipedModelForm general flag 0x80, 0x004c0bd0), by fMoveMediumArmorPenalty when medium (general flag 0x08, 0x00514450); speed x (1 - this).
float UNvGame::ArmorMovePenalty(int64 Id)
{
    if (!Reader) return 0.f;
    for (const int64 Item : Ref(Id).Equipped)
    {
        FNvRecord R; FString E; NvForms::FArmor A;
        if (!Reader->ReadRecord(Item, R, E) || R.Signature != TEXT("ARMO") || !NvForms::NvReadArmor(*Reader, R, A, E) || !(A.BipedFlags & (1u << 2))) continue;
        double V = 0;
        if (A.GeneralFlags & 0x80) return float(Script.GameSetting(TEXT("fMoveHeavyArmorPenalty"), V) ? V : 0.2);    // src: exe initializer 0x011d0eac fMoveHeavyArmorPenalty (0.2)
        if (A.GeneralFlags & 0x08) return float(Script.GameSetting(TEXT("fMoveMediumArmorPenalty"), V) ? V : 0.1);   // src: exe initializer 0x011d0024 fMoveMediumArmorPenalty (0.1)
        return 0.f;
    }
    return 0.f;
}

void UNvGame::SetAv(int64 Id, int32 AvIndex, float Value)
{
    FNvRefState& S = Ref(Id);
    S.ValueBase.Add(AvIndex, NvAvClamp(AvIndex, Value));
    S.ValueDamage.Remove(AvIndex);
    Changed(Id, ENvRefChange::Value);
}

void UNvGame::DamageAv(int64 Id, int32 AvIndex, float Amount, int64 By)
{
    FNvRefState& S = Ref(Id);
    float& D = S.ValueDamage.FindOrAdd(AvIndex);
    D = FMath::Max(0.f, D + Amount);
    Changed(Id, ENvRefChange::Value);
    if (AvIndex == NvAv::Health && Amount > 0 && S.Value(NvAv::Health) <= 0.f && !S.bDead)
    {
        if (S.bEssential || Id == NvPlayerRef) { S.bUnconscious = true; Changed(Id, ENvRefChange::Dead); }   // essential actors drop instead of dying
        else Kill(Id, By);
    }
}

void UNvGame::Kill(int64 Id, int64 Killer)
{
    FNvRefState& S = Ref(Id);
    if (!S.bLoaded || S.bDead) return;
    S.bDead = true; S.ActionRef = Killer; S.Killer = Killer;
    NvCombat::Dropped(*this, Id);   // the dead actor's combat controller goes (the game's own death clean-up is not read: U_CombatFight); who fought it lets go in its next combat update
    S.ValueDamage.Add(NvAv::Health, FMath::Max(S.ValueBase.FindRef(NvAv::Health) + S.ValueMod.FindRef(NvAv::Health), 1.f));
    DeadCounts.FindOrAdd(S.Base) += 1;
    Changed(Id, ENvRefChange::Dead);
    RunBlock(Id, BlockOnDeath, Killer, true);
    if (Killer && Ref(Killer).bLoaded) RunBlock(Id, BlockOnMurder, Killer, true);
}

void UNvGame::Resurrect(int64 Id)
{
    FNvRefState& S = Ref(Id);
    if (!S.bLoaded) return;
    S.bDead = false; S.bUnconscious = false; S.Killer = 0; S.ValueDamage.Remove(NvAv::Health);
    Changed(Id, ENvRefChange::Dead);
}

int32 UNvGame::FactionRank(int64 Id, int64 Faction)
{
    const int32* R = Ref(Id).Factions.Find(Faction);
    return R ? *R : -1;
}
void UNvGame::SetFactionRank(int64 Id, int64 Faction, int32 Rank)
{
    FNvRefState& S = Ref(Id);
    if (Rank < 0) S.Factions.Remove(Faction); else S.Factions.Add(Faction, Rank);
    Changed(Id, ENvRefChange::Faction);
}

// Combat reaction between two factions: run-time SetEnemy/SetAlly first, then the FACT relation records.
// 0 neutral, 1 enemy, 2 ally, 3 friend (CombatReaction in the FACT/RACE relation rows).
int32 UNvGame::FactionRelation(int64 A, int64 B)
{
    if (const int32* O = FactionRelOverride.Find(NextFactionKey(A, B))) return *O;
    FNvRecord R; FString Err; NvForms::FFaction F;
    if (Reader->ReadRecord(A, R, Err) && NvForms::NvReadFaction(*Reader, R, F, Err))
        for (const NvForms::FRelation& Rel : F.Relations) if (Rel.Faction == B) return int32(Rel.CombatReaction);
    return 0;
}

// ------------------------------------------------------------------------------------------------ combat state
// The game's combat manager as far as "who is in combat with whom" goes: combat groups (members + targets), the actor's combat controller (FNvRefState::CombatGroup),
// the in-combat byte (Actor +0x104 = FNvRefState::bInCombat) and the player's in-combat flags. The fighting itself is not here.
static FNvUnproven U_CombatFight(TEXT("AI"), TEXT("combat: the fighting itself (moves, attacks, weapons, search)"), TEXT("todo: 0x0097da50 CombatController::Update: an actor in combat is in a group with its targets and its in-combat flag is on, but the controller's update and what it runs (procedures, weapon choice, CombatGroup_Update 0x00986150 with the target expiry 0x00987220) are not ported: it does not move or attack, and a target only leaves when it dies, is disabled / deleted / unconscious or combat is stopped"));
static FNvUnproven U_CombatPick(TEXT("AI"), TEXT("combat: which target a controller picks"), TEXT("todo: 0x00986c60 CombatGroup SelectActor: the controller's target (CombatController +0xc0, set by SetTarget 0x00980830) is picked by SelectActor from the group's targets (detection, distance, combat style FOV, melee, fleeing); here it is the group's first live target"));
static FNvUnproven U_CombatDetect(TEXT("AI"), TEXT("combat: the parts that need detection"), TEXT("todo: 0x008a8230 Actor_GetDetectionLevel: no detection here, so (1) an actor fighting the player is not added to the player's own combat group (PlayerCharacter_AddActorToPlayerCombatList 0x0093a690 needs the player's detection level of it > 0), (2) the 'lost' count of CountCombatGroupMembers 0x009931c0 (last detected time over the float game setting at 0x011f.. index 413) stays 0, so the player's 'searching' flag (+0xdf1) stays off"));
static FNvUnproven U_CombatHostile(TEXT("AI"), TEXT("combat: hostility rules left out"), TEXT("todo: 0x008b06d0 Actor IsHostileTo: left out: Actor_IsAngryWithPlayer 0x008bffc0 (the player crime list: no crime system), a teammate's FollowerSwitchAggressive script variable (read as 0), PlayerCharacter_IsTargetPerceivedAndHostile 0x0093dee0, the perk entry point 0xf (ApplyPerkModifiers 0x005e58f0)"));
namespace NvCombat
{
static UNvGame::FCombatGroup* Group(UNvGame& G, int32 Id) { return Id ? G.CombatGroups.FindByPredicate([Id](const UNvGame::FCombatGroup& C) { return C.Id == Id; }) : nullptr; }
static bool Dead(UNvGame& G, int64 Id) { return G.Ref(Id).bDead; }

// port: 0x008b87a0 Actor_GetFactionFightReaction part + 0x008b8740 CombineFightReaction full: every faction of A (rank > -1) against every faction of B; a faction with the
// "player is an enemy" flag (TESFaction::GetPCAnEnemy 0x005a2270) gives ENEMY against the player; ALLY ends the walk. 0 neutral, 1 enemy, 2 ally, 3 friend.
// Left out: the "is enemy" out flag (its one reader here does not use it). The four list branches of the game (base list / base + faction changes) are one here:
// FNvRefState::Factions is the base list with the run-time changes already in it (Actor_IntegrateFactionLists).
static int32 FightReaction(UNvGame& G, int64 A, int64 B)
{
    int32 Reaction = 0;
    for (const TPair<int64, int32>& Fa : G.Ref(A).Factions)
    {
        if (Fa.Value < 0) continue;
        if (B == NvPlayerRef && G.Player().Misc.FindRef(FString::Printf(TEXT("PCEnemy:%llx"), uint64(Fa.Key))) != 0.f) { Reaction = 1; continue; }
        for (const TPair<int64, int32>& Fb : G.Ref(B).Factions)
        {
            if (Fb.Value < 0) continue;
            const int32 R = G.FactionRelation(Fa.Key, Fb.Key);
            if (Reaction == 0) Reaction = R; else if (Reaction == 1) { if (R != 0) Reaction = R; } else if (Reaction == 3) { if (R == 2) Reaction = R; }
            if (Reaction == 2) return Reaction;
        }
    }
    return Reaction;
}

// The actor's combat-target array (Actor +0x12c, read by Actor_IsInCombatWithActor 0x008bc700): in combat and Other is in it.
// src: doc xNVSE GameObjects.h Actor::combatTargets at 0x12C = the group's target list (not confirmed in the game code: the writer of +0x12c was not found)
static bool InCombatWith(UNvGame& G, int64 Actor, int64 Other) { return G.Ref(Actor).bInCombat && IsTargetOf(G, Actor, Other); }

// port: 0x008b06d0 Actor IsHostileTo part (left out: U_CombatHostile). Aggression = actor value 0 (3 = frenzied).
static bool IsHostileTo(UNvGame& G, int64 A, int64 T, bool bForce, bool bNoForce)
{
    const FNvRefState& Sa = G.Ref(A); const FNvRefState& St = G.Ref(T);
    if (Sa.bTeammate)
    {
        if (T == NvPlayerRef) return false;                                     // only when angry with the player (crime list): left out
        if (St.bDead) return false;
        return St.bInCombat && (InCombatWith(G, T, NvPlayerRef) || InCombatWith(G, T, A));   // FollowerSwitchAggressive == 0 (the variable is read as 0)
    }
    if (St.bTeammate) return IsHostileTo(G, A, NvPlayerRef, bForce, false);
    const int32 Aggression = int32(G.Av(A, 0));
    if (Aggression == 3) return true;
    if (InCombatWith(G, T, A) && !bNoForce) bForce = true;
    const int32 Relation = FightReaction(G, A, T);
    bool bHostile = false;
    if (bForce) bHostile = int32(G.Av(T, 0)) == 3 || (Relation != 3 && Relation != 2);
    else if (Aggression == 1) bHostile = Relation == 1;
    else if (Aggression == 2) bHostile = Relation <= 1;
    return bHostile;
}

// port: 0x008b0670 Actor_CanAttackActor full: the player and its teammates may attack anyone but the player; else hostile with force on.
bool CanAttack(UNvGame& G, int64 Actor, int64 Target)
{
    if (Target != NvPlayerRef && (Actor == NvPlayerRef || G.Ref(Actor).bTeammate)) return true;
    return IsHostileTo(G, Actor, Target, true, false);
}

// port: 0x0097fa10 CombatController_IsActoraCombatTarget full -> 0x009865b0 CombatGroup_IsTarget full
bool IsTargetOf(UNvGame& G, int64 Actor, int64 Target)
{
    const UNvGame::FCombatGroup* Gr = Group(G, G.Ref(Actor).CombatGroup);
    return Gr && Gr->Targets.Contains(Target);
}

// port: 0x00986410 CombatGroup_AddTarget part: already a target = yes; every member must be able to attack it (CombatGroup_CanAddTarget 0x009866d0 full); a member is
// never a target (the game's warning). Left out: the target's own record (first / last detected times, EventRecord::Init 0x00985410) and the manager's notify 0x009926c0.
static bool AddTarget(UNvGame& G, UNvGame::FCombatGroup& Gr, int64 Target)
{
    if (!Target) return false;
    if (Gr.Targets.Contains(Target)) return true;
    for (const int64 M : Gr.Members) if (M && !CanAttack(G, M, Target)) return false;
    if (Gr.Members.Contains(Target)) { UE_LOG(LogTemp, Warning, TEXT("NV_COMBAT: actor %08X is already in combat group members; skipped target add"), uint32(Target)); return false; }
    Gr.Targets.Add(Target);
    return true;
}
// port: 0x009867d0 CombatGroup_AddMember part: already a member = yes; the new member must be able to attack every target (CombatGroup_CanAddMember 0x00986aa0 full); a target
// is never a member. Left out: the member record's fields, the manager's notify 0x00992700, the debug tint, the group timer's forced trigger.
static bool AddMember(UNvGame& G, UNvGame::FCombatGroup& Gr, int64 Actor)
{
    if (!Actor) return false;
    if (Gr.Members.Contains(Actor)) return true;
    for (const int64 T : Gr.Targets) if (!CanAttack(G, Actor, T)) return false;
    if (Gr.Targets.Contains(Actor)) { UE_LOG(LogTemp, Warning, TEXT("NV_COMBAT: actor %08X is already in combat group targets; skipped member add"), uint32(Actor)); return false; }
    Gr.Members.Add(Actor);
    return true;
}
// port: 0x00991e80 CombatManager_CreateCombatGroup part: a new group with the next id joins the manager's array. Left out: the 0x40 groups warning.
static UNvGame::FCombatGroup& CreateGroup(UNvGame& G) { UNvGame::FCombatGroup& Gr = G.CombatGroups.AddDefaulted_GetRef(); Gr.Id = ++G.LastCombatGroup; return Gr; }
// port: 0x009869a0 CombatGroup_RemoveMember part (+ the manager dropping an empty group). Left out: the manager's notify, the group's leader field (+0xec), the debug tint.
static void RemoveMember(UNvGame& G, int32 GroupId, int64 Actor)
{
    if (UNvGame::FCombatGroup* Gr = Group(G, GroupId)) { Gr->Members.Remove(Actor); if (!Gr->Members.Num()) { if (G.PlayerCombatGroup == GroupId) G.PlayerCombatGroup = 0; G.CombatGroups.RemoveAll([GroupId](const UNvGame::FCombatGroup& C) { return C.Id == GroupId; }); } }
}

// port: 0x00992110 CombatManager_AddCombatant full: no controller yet = the actor must be able to attack the target, then a new group with the actor as its member and a
// new controller; the controller goes again when the target cannot be added. With a controller: the target joins its group. Returns the actor's group id, 0 = none.
static int32 AddCombatant(UNvGame& G, int64 Actor, int64 Target)
{
    FNvRefState& S = G.Ref(Actor);
    if (!S.CombatGroup)
    {
        if (!CanAttack(G, Actor, Target)) return 0;
        UNvGame::FCombatGroup& Gr = CreateGroup(G); const int32 Id = Gr.Id;
        AddMember(G, Gr, Actor);
        if (!AddTarget(G, Gr, Target)) { RemoveMember(G, Id, Actor); return 0; }   // delete pController (~CombatController 0x0097d770: CombatGroup_RemoveMember)
        return Id;
    }
    if (UNvGame::FCombatGroup* Gr = Group(G, S.CombatGroup)) AddTarget(G, *Gr, Target);
    return S.CombatGroup;
}

// The controller's target (CombatController +0xc0): U_CombatPick. Setting a new one raises the script event OnStartCombat (SetTarget 0x00980830: Script_SetActionFlag).
static void PickTarget(UNvGame& G, int64 Actor)
{
    FNvRefState& S = G.Ref(Actor); const UNvGame::FCombatGroup* Gr = Group(G, S.CombatGroup); int64 Pick = 0;
    if (Gr) for (const int64 T : Gr->Targets) if (!Dead(G, T)) { Pick = T; break; }
    if (Pick == S.CombatTarget) return;
    S.CombatTarget = Pick;
    if (Pick) G.RunBlock(Actor, NvScr::BlockOnStartCombat, Pick, true);
}

// port: 0x0093a690 PlayerCharacter_AddActorToPlayerCombatList full: the player's own group is made on first use with the player as its member; the actor joins its targets.
static void AddToPlayerList(UNvGame& G, int64 Actor)
{
    UNvGame::FCombatGroup* Gr = Group(G, G.PlayerCombatGroup);
    if (!Gr) { Gr = &CreateGroup(G); G.PlayerCombatGroup = Gr->Id; AddMember(G, *Gr, NvPlayerRef); }
    AddTarget(G, *Gr, Actor);
}
// port: 0x0093a660 PlayerCharacter_RemoveActorFromPlayercombatList full -> RemoveByTarget 0x00986500 full
void LeavePlayerList(UNvGame& G, int64 Actor) { if (UNvGame::FCombatGroup* Gr = Group(G, G.PlayerCombatGroup)) Gr->Targets.Remove(Actor); }

// port: 0x0089fcf0 Actor_ForceAttackActor part (vtable +0x424), the target form of the call (no group, no location):
//   no restrained / unconscious / dead actor, no attack on itself; with no controller: Actor_EndInterruptPackage(0), CombatManager_AddCombatant, and with a controller the
//   in-combat byte goes on (+0x104), else off; with a controller already and another target: CombatController::AddTarget 0x0097f930 (the target joins the group).
// Left out: the sit / sleep state gate (a3 false), the zero-speed distance test, the threat value, the detection timer reset, the hostile-status list, the crosshair
//   reference, the weapon draw, the get-up (vtable +0x418), SetForceCombat, the combat controller put as the actor's package (Actor_PutCreatedPackage 0x0087eac0: here
//   NvPackages reads bInCombat), CombatManager_SplitPlayerCombatGroup 0x00991f80 (an actor of the player's own group turning on the player).
static void ForceAttack(UNvGame& G, int64 Actor, int64 Target)
{
    FNvRefState& S = G.Ref(Actor);
    if (S.bRestrained || S.bUnconscious || Target == Actor || S.bDead) return;
    if (!S.CombatGroup)
    {
        NvEndInterruptPackage(G, Actor, false);
        S.CombatGroup = Target ? AddCombatant(G, Actor, Target) : 0;
        S.bInCombat = S.CombatGroup != 0;
        if (S.bInCombat) { PickTarget(G, Actor); G.Changed(Actor, ENvRefChange::Package); }
    }
    else if (Target && S.CombatTarget != Target)
    {
        if (UNvGame::FCombatGroup* Gr = Group(G, S.CombatGroup)) AddTarget(G, *Gr, Target);
        PickTarget(G, Actor);
    }
}

// port: 0x00916880 TryStartCombatAction part (the process call, vtable +0x33c, with a target and no group), in the game's order:
//   restrained / unconscious = no; already fighting this target = no; a target that is the player (not from the StartCombat command): no more than
//   iNumberActorsInCombatPlayer actors in the player's group; then Actor_ForceAttackActor; then, the target being the player and the actor now in combat, the actor
//   joins the player's own combat list when the player detects it (U_CombatDetect).
// Left out: HasCombatStarted (process flag, body not found), the package type 9 gate, LowProcess::EnterCombat for another process level, Actor_CheckAttackDisarm,
//   the swim tests (Actor_FightsInWater / Actor_SwimsOnly), the "package blocks combat far from its place" test (flag 0x400000), the aggressor flag, the detection data shift.
bool TryStart(UNvGame& G, int64 Actor, int64 Target, bool bFromScript)
{
    FNvRefState& S = G.Ref(Actor);
    if (!Target) return false;
    if (S.bRestrained || S.bUnconscious) return false;
    if (S.CombatGroup && IsTargetOf(G, Actor, Target)) return false;
    if (Target == NvPlayerRef && !bFromScript)
    {
        double Max = 20; if (!G.Script.GameSetting(TEXT("iNumberActorsInCombatPlayer"), Max)) Max = 20;   // src: exe initializer 0x011ccffc iNumberActorsInCombatPlayer (push 20)
        const UNvGame::FCombatGroup* Pg = Group(G, G.PlayerCombatGroup);
        if (Pg && Pg->Targets.Num() >= int32(Max)) return false;                                           // PlayerCharacter_GetNumberActorsInCombat 0x00953c20
    }
    ForceAttack(G, Actor, Target);
    return true;
}

// port: 0x008a06c0 Actor_StopCombat part (vtable +0x434): leaving combat with the player (no target given, or the target is the player) takes the actor off the player's
//   combat list; with a controller: CombatController::StopCombat 0x0097f4d0 full: a target given = it leaves the group and, being the current one, the next is picked;
//   no target = the whole combat stops: the script event OnCombatEnd (flag 0x40) unless the actor is dead, the controller goes (~CombatController 0x0097d770: the actor
//   leaves its group) and Actor_ClearInCombat 0x008a08e0 (full: the byte goes off; an essential actor that was in combat gets its health back).
// Left out: the player's dialogue-target reset, the perceived-hostile list, CanStartCombat(false) / the block state, the walk-run flag, the speaking state, the
//   process calls (vtable +0x1c8, +0x64c, +0x620), the package the controller was (NvPackages picks the next one: NvRecheckPackage).
// port: 0x008a08e0 Actor_ClearInCombat part: the in-combat byte goes off; an essential actor that was in combat gets Actor_RestoreFullHealthAndConditions 0x008a0960
// (part: the damage on health 0x10, fatigue 0x16 and the seven condition values 0x19..0x1f is taken away). Left out: its two virtual gates (vtable +0x360, +0x21c).
static void ClearInCombat(FNvRefState& S)
{
    const bool bWas = S.bInCombat; S.bInCombat = false;
    if (bWas && S.bEssential) { S.ValueDamage.Remove(NvAv::Health); S.ValueDamage.Remove(NvAv::Fatigue); for (int32 Av = 0x19; Av <= 0x1f; ++Av) S.ValueDamage.Remove(Av); }
}
// The actor's combat controller goes (~CombatController 0x0097d770 part: CombatGroup_RemoveMember; left out: its procedures, look-at and block resets).
static void DropController(UNvGame& G, FNvRefState& S)
{
    if (S.CombatGroup) RemoveMember(G, S.CombatGroup, S.Id);
    S.CombatGroup = 0; S.CombatTarget = 0; S.bForceStopCombat = false;
}
void Dropped(UNvGame& G, int64 Actor) { FNvRefState& S = G.Ref(Actor); DropController(G, S); S.bInCombat = false; LeavePlayerList(G, Actor); }

void Stop(UNvGame& G, int64 Actor, int64 Target)
{
    FNvRefState& S = G.Ref(Actor);
    if (!Target || Target == NvPlayerRef) LeavePlayerList(G, Actor);
    if (!S.CombatGroup) { ClearInCombat(S); return; }
    if (Target)
    {   // CombatController::StopCombat with a target: it leaves the group; the current target is picked again; the stop itself comes from the next update
        if (UNvGame::FCombatGroup* Gr = Group(G, S.CombatGroup)) Gr->Targets.Remove(Target);
        if (S.CombatTarget == Target) PickTarget(G, Actor);
        return;
    }
    if (S.bDead) return;
    ClearInCombat(S);
    DropController(G, S);                        // the process call (vtable +0x620) ends the combat package
    G.RunBlock(Actor, NvScr::BlockOnCombatEnd);  // Script_SetActionFlag 0x40
    G.Changed(Actor, ENvRefChange::Package); NvRecheckPackage(G, Actor, true);
}

// port: 0x009931c0 CountCombatGroupMembers part: every group that has the actor as a target adds its member count (the player's own group: one less).
// Left out: the "lost" count (U_CombatDetect).
int32 CountAgainst(UNvGame& G, int64 Actor)
{
    int32 N = 0;
    for (const UNvGame::FCombatGroup& Gr : G.CombatGroups)
        if (Gr.Targets.Contains(Actor)) { int32 C = Gr.Members.Num(); if (C > 0 && Gr.Id == G.PlayerCombatGroup) --C; N += C; }
    return N;
}

// port: 0x008a03a0 Actor_UpdateCombat part (vtable +0x430), per actor in combat: CombatController::ShouldStopCombat 0x00981450 part (the force-stop byte; no target and
//   no targets left in the group) = leave combat; a current target that is no longer in the group = stop combat with it; a current target that is dead (and not dying),
//   disabled, deleted or unconscious = stop combat with it; a target that is the player and detects the actor = the player's combat list (U_CombatDetect).
// Left out: the menu / loading gates of the caller, restrained, the "pretend in combat" package and the animation / process tests of ShouldStopCombat, the controller's
//   own update (U_CombatFight).
static void UpdateActor(UNvGame& G, int64 Actor)
{
    FNvRefState& S = G.Ref(Actor);
    if (!S.bInCombat || !S.CombatGroup) return;
    const UNvGame::FCombatGroup* Gr = Group(G, S.CombatGroup);
    if (S.bForceStopCombat || (!S.CombatTarget && (!Gr || !Gr->Targets.Num()))) { Stop(G, Actor, 0); return; }
    int64 T = S.CombatTarget;
    if (T && !IsTargetOf(G, Actor, T)) { Stop(G, Actor, T); if (!S.CombatGroup) return; T = S.CombatTarget; }
    if (T) { const FNvRefState& St = G.Ref(T); if (St.bDead || St.bDisabled || St.bDeleted || St.bUnconscious) Stop(G, Actor, T); }
}

// port: 0x009444d0 PlayerCharacter_UpdatePlayerCombat full: the player's own group with no targets left is dropped; its timer runs while it lives; the player is in
// combat while any group that targets the player has members (CountCombatGroupMembers); "searching" = all of them have lost the player (U_CombatDetect: stays off).
static void UpdatePlayer(UNvGame& G, float Dt)
{
    if (const UNvGame::FCombatGroup* Pg = Group(G, G.PlayerCombatGroup)) if (!Pg->Targets.Num()) RemoveMember(G, G.PlayerCombatGroup, NvPlayerRef);
    G.PlayerCombatSeconds = G.PlayerCombatGroup ? G.PlayerCombatSeconds + Dt : 0.f;
    G.bPlayerInCombat = CountAgainst(G, NvPlayerRef) > 0;
    G.bPlayerCombatSearch = false;
}

void Tick(UNvGame& G, float Dt)
{
    TArray<int64> Fighters;
    for (const UNvGame::FCombatGroup& Gr : G.CombatGroups) for (const int64 M : Gr.Members) if (M != NvPlayerRef) Fighters.AddUnique(M);
    for (const int64 A : Fighters) UpdateActor(G, A);
    UpdatePlayer(G, Dt);
}

FString Describe(UNvGame& G)
{
    FString Out = FString::Printf(TEXT("%d group(s); player in combat %d, player group %d\n"), G.CombatGroups.Num(), G.bPlayerInCombat ? 1 : 0, G.PlayerCombatGroup);
    for (const UNvGame::FCombatGroup& Gr : G.CombatGroups)
    {
        Out += FString::Printf(TEXT("  group %d: members"), Gr.Id); for (const int64 M : Gr.Members) Out += FString::Printf(TEXT(" %08X"), uint32(M));
        Out += TEXT(" | targets"); for (const int64 T : Gr.Targets) Out += FString::Printf(TEXT(" %08X"), uint32(T));
        Out += TEXT("\n");
    }
    return Out;
}
}

// ------------------------------------------------------------------------------------------------ combat planner data
// Run 1 of the fighting: the data the combat planner (GOAP) works on, logic only, no search yet (CreatePlan_0 0x00994bd0 / ExpandNode 0x009950c0 = run 2).
// World state = CombatWorldStateArray: 20 keys (0x50 bytes) + 3 variables (0xc bytes). Goal / action lists = (key, value) pairs; a bitfield key's value is a bit index.
// One rule for what is not ported yet: an input the port cannot read (the controller's CombatState m_pModifier, combatstate.cpp; the group's strategy) reads as
// zero / false / none, and the key is marked unknown (FWorldState::Unknown) so a check never takes it as known.
static FNvUnproven U_CombatWorldState(TEXT("AI"), TEXT("combat: world-state keys that need the combat state"), TEXT("todo: 0x009aa4e0 WorldStateManager::UpdateWorldState: the controller's CombatState (combatstate.cpp, m_pModifier) is not ported, so these keys read it as zero and are marked unknown: AT / NOT_AT_LOCATION (cover location bit + CalculateCoverPositions, near-target CheckMovement 0x009a02a0, the state's target ref type 0x007058c0, flee byte == 2, hide procedure type 9, the combat-item target bits 17..21), TARGET_LOST (last-detected stamp +0x94 vs fCombatDetectionLostTime), TARGET_DETECTED 0x0097ee90, TARGET_360_LOS 0x00998980, TARGET_BLOCKED (+0x114), TARGET_SPACE_DIFFERENT, TARGET_FLUSHED, EXPLOSIVE_PROJECTILE_BLOCKED, THREATENED (threat score vs fCombatThreatSignificantScore), WEAPON_TYPE_EQUIPPED's 'not the state's weapon = 7' test (GetCombatWeapon 0x0097c150), HAS_WEAPON_TYPE (+0x38), HAS_COMBAT_ITEM (+0x1bc), WANTS_TO_FLEE 0x009a1380, the ACTIVATE / USE combat item variables, EXECUTION_FLAGS bits 0-15 (state flags 0x00516bf0) and CAN_MOVE 0x009a0240"));
static FNvUnproven U_CombatWeaponDrawn(TEXT("AI"), TEXT("combat: weapon drawn"), TEXT("todo: 0x00915d40 MiddleHighProcess weapon-out byte +0x135 (read by UpdateWorldState for WEAPON_DRAWN): no weapon-out state here, read as not drawn (WEAPON_DRAWN = 7) and marked unknown"));
static FNvUnproven U_CombatGroupStrategy(TEXT("AI"), TEXT("combat: group strategy and group search"), TEXT("todo: 0x0098a310 CombatGroup strategy assignment (GROUP_STRATEGY_ASSIGNMENT) and 0x0097ef30 CombatGroup_IsSearching (EXECUTION_FLAGS bit 16): CombatGroup_Update 0x00986150 is not ported; read as none, marked unknown"));
static FNvUnproven U_CombatWeaponType(TEXT("AI"), TEXT("combat: gun weapon type (explosive or not)"), TEXT("todo: 0x00522c80 TESObjectWEAP_GetCombatWeaponType: the gun types (3-9, 13) split RANGED / RANGED_EXPLOSIVE by the projectile's explosion (GetProjectileData 0x00525a90, settings 0x011cf3f0 / 0x011cea74): not ported, marked unknown"));
static FNvUnproven U_CombatActionCost(TEXT("AI"), TEXT("combat: action costs and move checks"), TEXT("todo: 0x0097b4a0 / 0x0097b5a0 / 0x0097bcc0 / 0x0097c8e0 GetCost of melee, hand to hand, move, switch weapon (weapon DPS deficit 0x0097ac30 from the CombatState DPS table +0x3c, the combat location cost 0x0097bd00, the teammate rules), 0x0097c490 the move actions' CanExecute (CombatController_FindCombatLocation), 0x00979f50 the link location CanExecute stores: only the table cost (0x00979e40) is ported"));
namespace NvCombat
{
enum : int32
{   // src: exe table 0x011a55b0 (8 bytes a key: name, bitfield flag): CombatWorldState_GetStateName 0x009aa140, CombatWorldStateArray_IsTrue 0x009aadc0
    WsTargetDead, WsAtLocation, WsNotAtLocation, WsTargetLost, WsTargetDetected, WsTarget360Los, WsTargetBlocked, WsTargetSpaceDifferent, WsExplosiveBlocked,
    WsTargetFlushed, WsWeaponDrawn, WsWeaponTypeEquipped, WsHasWeaponType, WsHasCombatItem, WsThreatened, WsWantsToFlee, WsUsedCombatItem, WsHiding,
    WsExecutionFlags, WsGroupStrategy, WsCount
};
static const TCHAR* const WsName[WsCount] = { TEXT("TARGET_DEAD"), TEXT("AT_LOCATION"), TEXT("NOT_AT_LOCATION"), TEXT("TARGET_LOST"), TEXT("TARGET_DETECTED"),
    TEXT("TARGET_360_LOS"), TEXT("TARGET_BLOCKED"), TEXT("TARGET_SPACE_DIFFERENT"), TEXT("EXPLOSIVE_PROJECTILE_BLOCKED"), TEXT("TARGET_FLUSHED"), TEXT("WEAPON_DRAWN"),
    TEXT("WEAPON_TYPE_EQUIPPED"), TEXT("HAS_WEAPON_TYPE"), TEXT("HAS_COMBAT_ITEM"), TEXT("THREATENED"), TEXT("WANTS_TO_FLEE"), TEXT("USED_COMBAT_ITEM"), TEXT("HIDING"),
    TEXT("EXECUTION_FLAGS"), TEXT("GROUP_STRATEGY_ASSIGNMENT") };   // src: exe 0x011a55b0 names (COMBAT_WORLD_STATE_ dropped)
static const bool WsBits[WsCount] = { 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 1, 0 };   // src: exe 0x011a55b4 (the bitfield flag of each key)
// Location bits of AT / NOT_AT_LOCATION (src: exe value-text table 0x011a5700): 0 TARGET, 1 NEAR_TARGET, 2 COVER, 3 DODGE, 4 FLANK, 5 FALLBACK, 6 ADVANCE, 7 DESTINATION,
// 8 GUARD, 9 CLUSTER, 10 HIDE, 11 GRENADE, 12 FLEE, 13 LOS, 14 SAFE, 15 INVESTIGATE, 16 COMBAT_AREA; HAS_COMBAT_ITEM bits 17 RESTORE, 18 BUFF, 19 TARGET_OBJECT, 20 AMMO, 21 WEAPON.
// EXECUTION_FLAGS bits (src: exe 0x011a5768): 0 USE_COVER, 1 CAN_USE_COVER, 8 AVOID_THREATS, 16 GROUP_SEARCHING, 17 CAN_MOVE, 18 TARGET_NO_MELEE.
static const TCHAR* const WeaponTypeName[8] = { TEXT("RANGED_EXPLOSIVE"), TEXT("RANGED"), TEXT("MELEE"), TEXT("GRENADE"), TEXT("MINE"), TEXT("THROWN"), TEXT("NONE"), TEXT("INVALID") };   // src: exe 0x0118a8a8
constexpr int32 VarFirst = int32(0xFFFF0016);   // src: IsValidCode 0x00994830 (-65514 .. -65512): 0xFFFF0016 ACTIVATE_COMBAT_ITEM, 0xFFFF0017 USE_COMBAT_ITEM, 0xFFFF0018 EQUIPPED_WEAPON_TYPE (exe 0x011a5700 texts 22-24)
constexpr int32 KeyVarZero = 21, KeyVarSet = 22;   // src: CombatGoal::vf00 0x009843b0: a goal pair with key 21 = the variable must be 0, key 22 = it must be non-zero

struct FWorldState
{
    int32 V[WsCount + 3] = {};          // the 20 keys, then the 3 variables (0x50 + 0xc bytes, ClearValues 0x009aa4b0)
    uint32 Unknown[WsCount + 3] = {};   // ours: the bits (bitfield key) or ~0 (other key) the port could not read; they hold the "read as zero" value
    // port: 0x009947f0 CombatWorldStateArray_GetStateValue full + 0x00994830 IsValidCode full + 0x00984470 GetCombatGoal full: a variable code -> the variable's value
    int32 Resolve(int32 Value) const { return (Value >= VarFirst && Value < VarFirst + 3) ? V[WsCount + Value - VarFirst] : Value; }
    bool ResolveKnown(int32 Value) const { return !(Value >= VarFirst && Value < VarFirst + 3) || !Unknown[WsCount + Value - VarFirst]; }
    // port: 0x009aadc0 CombatWorldStateArray_IsTrue full
    bool IsTrue(int32 Key, int32 Value) const { return WsBits[Key] ? (uint32(V[Key]) & (1u << Value)) != 0 : V[Key] == Value; }
    bool Known(int32 Key, int32 Value) const { return WsBits[Key] ? !(Unknown[Key] & (1u << Value)) : !Unknown[Key]; }
    void Set(int32 Key, int32 Value, uint32 Unk = 0) { V[Key] = Value; Unknown[Key] = Unk; }   // CombatWorldStateArray_SetValue 0x009aad00 / SetItem 0x009aad20
};

// The 16 goals (CombatGoal::CreateGoal 0x00984490: jump table 0x00984a10, index = COMBAT_GOAL; InitCombatGoalTable 0x00984a50 makes one of each, tried in this order).
// Test list = goal +4 (0x0097ade0), checked by the one Test all goals share (vtable slot 0 = 0x009843b0); Want = goal +0xc (0x00984390), the state the plan must reach.
// End (slot 1) is 0x008d0600 for all: does nothing. Proc = SetProcedureType of the ctor (0 = none).
struct FGoalDef { const TCHAR* Name; uint32 Ctor; int32 Proc; };
static const FGoalDef Goals[16] = {   // src: each ctor (exe), names: decompile enum CombatGoal::COMBAT_GOAL
    { TEXT("StayInCombatArea"), 0x00985390, 0 }, { TEXT("UseCombatItem"), 0x00984e60, 0 }, { TEXT("Flee"), 0x00984d40, 0 }, { TEXT("AvoidThreats"), 0x00984cb0, 0 },
    { TEXT("ActivateCombatItem"), 0x00984dd0, 0 }, { TEXT("ReachDestination"), 0x00985080, 0 }, { TEXT("Guard"), 0x00985180, 0 }, { TEXT("Cluster"), 0x00985200, 0 },
    { TEXT("Advance"), 0x00985100, 4 }, { TEXT("Ambush"), 0x00985000, 3 }, { TEXT("FallBack"), 0x00984f80, 2 }, { TEXT("Flank"), 0x00984ee0, 1 },
    { TEXT("FindTarget"), 0x00984c20, 0 }, { TEXT("FlushTarget"), 0x00985300, 0 }, { TEXT("KillTarget"), 0x00984b20, 0 }, { TEXT("HideFromTarget"), 0x00985280, 0 } };
struct FListPair { int8 Owner; int8 List; int32 Key, Value; };
enum : int8 { LTest = 0, LWant = 1 };
static const FListPair GoalPairs[] = {   // src: the goal ctors in the exe (push value, push key, call)
    { 0, LTest, WsNotAtLocation, 16 }, { 0, LWant, WsAtLocation, 16 },
    { 1, LTest, KeyVarSet, VarFirst + 1 }, { 1, LWant, WsUsedCombatItem, VarFirst + 1 },
    { 2, LTest, WsWantsToFlee, 1 }, { 2, LTest, WsAtLocation, 8 }, { 2, LTest, WsAtLocation, 7 }, { 2, LWant, WsWantsToFlee, 0 },
    { 3, LTest, WsThreatened, 1 }, { 3, LTest, WsWantsToFlee, 0 }, { 3, LWant, WsThreatened, 0 },
    { 4, LTest, KeyVarSet, VarFirst }, { 4, LTest, WsWantsToFlee, 0 }, { 4, LWant, WsHasCombatItem, VarFirst },
    { 5, LTest, WsNotAtLocation, 7 }, { 5, LWant, WsAtLocation, 7 },
    { 6, LTest, WsNotAtLocation, 8 }, { 6, LWant, WsAtLocation, 8 },
    { 7, LTest, WsNotAtLocation, 9 }, { 7, LWant, WsAtLocation, 9 },
    { 8, LTest, WsGroupStrategy, 4 }, { 8, LWant, WsAtLocation, 6 },
    { 9, LTest, WsGroupStrategy, 3 }, { 9, LWant, WsHiding, 15 },
    { 10, LTest, WsGroupStrategy, 2 }, { 10, LWant, WsAtLocation, 5 },
    { 11, LTest, WsGroupStrategy, 1 }, { 11, LWant, WsAtLocation, 4 },
    { 12, LTest, WsExecutionFlags, 16 }, { 12, LTest, WsTargetLost, 1 }, { 12, LWant, WsTargetLost, 0 },
    { 13, LTest, WsTargetLost, 0 }, { 13, LTest, WsTargetFlushed, 0 }, { 13, LWant, WsTargetFlushed, 1 },
    { 14, LTest, WsTargetLost, 0 }, { 14, LWant, WsTargetDead, 1 },
    { 15, LTest, WsTargetLost, 0 }, { 15, LWant, WsHiding, 60 } };

// port: 0x009843b0 CombatGoal::vf00 (Test) full. bUnknown: ours, a pair read an unknown key.
static bool TestGoal(const FWorldState& W, int32 Goal, bool& bUnknown)
{
    bUnknown = false;
    for (const FListPair& P : GoalPairs)
    {
        if (P.Owner != Goal || P.List != LTest) continue;
        if (P.Key == KeyVarZero || P.Key == KeyVarSet)
        {
            bUnknown |= !W.ResolveKnown(P.Value);
            if ((W.Resolve(P.Value) != 0) != (P.Key == KeyVarSet)) return false;
            continue;
        }
        bUnknown |= !W.Known(P.Key, P.Value);
        if (!W.IsTrue(P.Key, P.Value)) return false;
    }
    return true;
}

// The 27 actions (CombatAction::CreateAction 0x00979f90: jump table 0x0097a924, index = COMBAT_ACTION). Name, table cost and flags: exe data 0x011a4280 (12 bytes an
// action; in the file, written at run time only by the SetCombatActionCost console command 0x0097abd0). Base ctor 0x00979bd0 copies the flags.
// Lists: Check = action +4 (0x0097ade0), tested on the current world state by CanExecute 0x00979e90 (value -1 = the action's value); Need = +0xc (0x00984390; its
// AT_LOCATION pair is the location HasRequirement 0x00979f50 reads); Give = +0x14 (AddEffect 0x0097adc0); Also = +0x1c (0x0097bc60). What the search does with
// Need / Give / Also is run 2 (ExpandNode 0x009950c0).
struct FActionDef { const TCHAR* Name; float Cost; int32 Flags; uint32 Ctor; };
static const FActionDef Actions[27] = {   // src: exe 0x011a4280 (names without COMBAT_ACTION_), ctors from the jump table
    { TEXT("ATTACK_RANGED_EXPLOSIVE"), 1.5f, 1, 0x0097b0b0 }, { TEXT("ATTACK_RANGED_EXPLOSIVE_FROM_COVER"), 1.f, 1, 0x0097b280 },
    { TEXT("ATTACK_RANGED"), 1.5f, 1, 0x0097ad10 }, { TEXT("ATTACK_RANGED_FROM_COVER"), 1.f, 1, 0x0097aeb0 },
    { TEXT("ATTACK_GRENADE"), 1.5f, 1, 0x0097b620 }, { TEXT("ATTACK_GRENADE_FLUSH_TARGET"), 1.25f, 1, 0x0097b7a0 }, { TEXT("ATTACK_GRENADE_FROM_COVER"), 1.f, 1, 0x0097b9e0 },
    { TEXT("ATTACK_MELEE"), 2.f, 1, 0x0097b350 }, { TEXT("ATTACK_HAND_TO_HAND"), 2.f, 1, 0x0097b4e0 },
    { TEXT("MOVE"), 0.f, 0, 0x0097bbd0 }, { TEXT("MOVE_AND_SWITCH_TO_MELEE"), 0.f, 0, 0x0097bfe0 }, { TEXT("MOVE_AND_ATTACK_RANGED"), 0.f, 0, 0x0097c170 },
    { TEXT("MOVE_AND_ATTACK_RANGED_EXPLOSIVE"), 0.f, 0, 0x0097c3a0 }, { TEXT("MOVE_AND_ATTACK_GRENADE"), 0.f, 0, 0x0097c560 },
    { TEXT("DRAW_WEAPON"), 1.f, 2, 0x0097c700 }, { TEXT("SWITCH_WEAPON"), 2.f, 2, 0x0097c850 }, { TEXT("AVOID_THREAT"), 0.f, 0, 0x0097c9d0 },
    { TEXT("SEARCH"), 3.f, 1, 0x0097ca60 }, { TEXT("INVESTIGATE"), 1.f, 1, 0x0097cb70 }, { TEXT("DODGE"), 0.1f, 0, 0x0097cc00 },
    { TEXT("IGNORE_BLOCKED_TARGET"), 1.5f, 2, 0x0097cc80 }, { TEXT("FLEE"), 0.f, 1, 0x0097cd30 }, { TEXT("ACTIVATE_COMBAT_ITEM"), 1.f, 0, 0x0097ce90 },
    { TEXT("USE_COMBAT_ITEM"), 1.f, 0, 0x0097cfe0 }, { TEXT("ACQUIRE_LINE_OF_SIGHT"), 2.f, 0, 0x0097d1c0 }, { TEXT("HIDE"), 1.f, 0, 0x0097d250 },
    { TEXT("APPROACH_TARGET"), 1.f, 0, 0x0097d130 } };
enum : int8 { LCheck = 0, LNeed = 1, LGive = 2, LAlso = 3 };
constexpr int32 ActVal = -1, VarWeapon = VarFirst + 2;
static const FListPair ActionPairs[] = {   // src: each ctor in the exe, after the base ctor and the Remove...ByOwner calls (0x0097c070 Need, 0x0097c240 Give, 0x0097c260 Check)
    { 0, LCheck, 3, 0 }, { 0, LCheck, 8, 0 }, { 0, LNeed, 5, 1 }, { 0, LNeed, 6, 0 }, { 0, LNeed, 11, 0 }, { 0, LNeed, 10, 0 }, { 0, LGive, 0, 1 },
    { 1, LCheck, 18, 0 }, { 1, LCheck, 18, 17 }, { 1, LCheck, 4, 1 }, { 1, LCheck, 8, 0 }, { 1, LCheck, 7, 0 }, { 1, LNeed, 11, 0 }, { 1, LNeed, 10, 0 }, { 1, LNeed, 1, 2 }, { 1, LGive, 0, 1 },
    { 2, LCheck, 3, 0 }, { 2, LNeed, 5, 1 }, { 2, LNeed, 6, 0 }, { 2, LNeed, 11, 1 }, { 2, LNeed, 10, 1 }, { 2, LGive, 0, 1 },
    { 3, LCheck, 18, 0 }, { 3, LCheck, 18, 17 }, { 3, LCheck, 4, 1 }, { 3, LCheck, 7, 0 }, { 3, LNeed, 11, 1 }, { 3, LNeed, 10, 1 }, { 3, LNeed, 1, 2 }, { 3, LGive, 0, 1 },
    { 4, LCheck, 3, 0 }, { 4, LCheck, 8, 0 }, { 4, LNeed, 5, 1 }, { 4, LNeed, 11, 3 }, { 4, LNeed, 10, 3 }, { 4, LGive, 0, 1 },
    { 5, LCheck, 8, 0 }, { 5, LCheck, 7, 0 }, { 5, LNeed, 11, 3 }, { 5, LNeed, 10, 3 }, { 5, LGive, 9, 1 },
    { 6, LCheck, 18, 0 }, { 6, LCheck, 18, 17 }, { 6, LCheck, 4, 1 }, { 6, LCheck, 8, 0 }, { 6, LCheck, 7, 0 }, { 6, LNeed, 11, 3 }, { 6, LNeed, 10, 3 }, { 6, LNeed, 1, 2 }, { 6, LGive, 0, 1 },
    { 7, LCheck, 18, 17 }, { 7, LCheck, 3, 0 }, { 7, LCheck, 18, 18 }, { 7, LNeed, 11, 2 }, { 7, LNeed, 10, 2 }, { 7, LNeed, 1, 1 }, { 7, LGive, 0, 1 },
    { 8, LCheck, 18, 17 }, { 8, LCheck, 3, 0 }, { 8, LCheck, 18, 18 }, { 8, LNeed, 11, 6 }, { 8, LNeed, 10, 6 }, { 8, LNeed, 1, 1 }, { 8, LGive, 0, 1 },
    { 9, LCheck, 18, 17 }, { 9, LNeed, 10, VarWeapon }, { 9, LGive, 1, ActVal }, { 9, LAlso, 6, 0 },
    { 10, LCheck, 18, 17 }, { 10, LCheck, 12, 2 }, { 10, LGive, 1, ActVal }, { 10, LAlso, 6, 0 }, { 10, LAlso, 11, 2 }, { 10, LAlso, 10, 2 },   // Move, minus its Need on 10
    { 11, LCheck, 18, 17 }, { 11, LCheck, 15, 0 }, { 11, LNeed, 11, 1 }, { 11, LNeed, 10, 1 }, { 11, LGive, 1, ActVal }, { 11, LAlso, 6, 0 },   // from ATTACK_RANGED
    { 12, LCheck, 8, 0 }, { 12, LCheck, 18, 17 }, { 12, LCheck, 15, 0 }, { 12, LNeed, 11, 0 }, { 12, LNeed, 10, 0 }, { 12, LGive, 1, ActVal }, { 12, LAlso, 6, 0 },   // from 0
    { 13, LCheck, 8, 0 }, { 13, LCheck, 18, 17 }, { 13, LCheck, 15, 0 }, { 13, LNeed, 11, 3 }, { 13, LNeed, 10, 3 }, { 13, LGive, 1, ActVal }, { 13, LAlso, 6, 0 },   // from 4
    { 14, LCheck, 12, ActVal }, { 14, LCheck, 10, 7 }, { 14, LGive, 11, ActVal }, { 14, LGive, 10, ActVal },
    { 15, LCheck, 12, ActVal }, { 15, LGive, 11, ActVal }, { 15, LGive, 10, ActVal },
    { 16, LCheck, 18, 17 }, { 16, LNeed, 1, 14 }, { 16, LGive, 14, 0 },
    { 17, LCheck, 18, 17 }, { 17, LNeed, 10, VarWeapon }, { 17, LGive, 3, 0 },
    { 18, LNeed, 10, VarWeapon }, { 18, LNeed, 1, 15 }, { 18, LGive, 3, 0 },
    { 19, LNeed, 1, 3 }, { 19, LGive, 6, 0 },
    { 20, LGive, 6, 0 },
    { 21, LNeed, 1, 12 }, { 21, LGive, 15, 0 },
    { 22, LNeed, 1, ActVal }, { 22, LGive, 13, ActVal },
    { 23, LNeed, 13, ActVal }, { 23, LGive, 16, ActVal },
    { 24, LCheck, 3, 0 }, { 24, LNeed, 1, 13 }, { 24, LGive, 5, 1 },
    { 25, LNeed, 1, 10 }, { 25, LGive, 17, ActVal },
    { 26, LCheck, 3, 0 }, { 26, LNeed, 1, 0 }, { 26, LGive, 6, 0 }, { 26, LGive, 5, 1 } };

// port: 0x00979e90 CombatAction::CanExecute part: the link location (HasRequirement 0x00979f50 -> CombatPlannerData_SetLinkLocation 0x00979f70) is run 2; the move
// actions' own CanExecute 0x0097c490 adds FindCombatLocation (U_CombatActionCost), so for actions 9-13 this is only its first half.
static bool CanExecute(const FWorldState& W, int32 Action, int32 ActionValue, bool& bUnknown)
{
    bUnknown = false;
    for (const FListPair& P : ActionPairs)
    {
        if (P.Owner != Action || P.List != LCheck) continue;
        const int32 V = P.Value == ActVal ? ActionValue : P.Value;
        bUnknown |= !W.Known(P.Key, V);
        if (!W.IsTrue(P.Key, V)) return false;
    }
    return true;
}
// port: 0x00979e40 CombatAction::GetCost_00979e40 full: the table cost (the actions that add to it: U_CombatActionCost).
static float TableCost(int32 Action) { return Actions[Action].Cost; }

// port: 0x00522c80 TESObjectWEAP_GetCombatWeaponType part: the gun types' explosive test is not ported (U_CombatWeaponType: bUnknown). The weapon type is
// TESObjectWEAP::GetWeaponType 0x00446390 (WEAP +0xf4, signed byte) = DNAM animation type.
static int32 CombatWeaponType(UNvGame& G, int64 Weapon, bool& bUnknown)
{
    bUnknown = false;
    FNvRecord R; FString E; NvForms::FWeapon W;
    if (!G.Reader || !G.Reader->ReadRecord(Weapon, R, E) || !NvForms::NvReadWeapon(*G.Reader, R, W, E)) { bUnknown = true; return 2; }
    switch (int8(W.Dnam.AnimationType & 0xff))
    {
    case 0: case 1: case 2: return 2;                                   // src: 0x00522c80 hand to hand / melee -> MELEE
    case 3: case 4: case 5: case 6: case 7: case 8: case 9: case 13: bUnknown = true; return 1;   // src: 0x00522c80 RANGED unless explosive (U_CombatWeaponType)
    case 10: return 3;                                                  // src: 0x00522c80 GRENADE
    case 11: case 12: return 4;                                         // src: 0x00522c80 MINE
    default: return 2;                                                  // src: 0x00522c80 warns, MELEE
    }
}

// port: 0x009aa4e0 WorldStateManager::UpdateWorldState part: every CombatState / group / process read (U_CombatWorldState, U_CombatWeaponDrawn,
// U_CombatGroupStrategy) reads as zero and is marked unknown; ValidateCurrentWeapon 0x0097f470 (the controller's weapon vs the state's) is left out with it.
static void UpdateWorldState(UNvGame& G, int64 Actor, FWorldState& W)
{
    W = FWorldState();                                                  // ClearValues 0x009aa4b0
    const int64 T = G.Ref(Actor).CombatTarget;                          // CombatController_GetTarget: controller +0xc0 (U_CombatPick)
    // AT_LOCATION bits: DESTINATION, GUARD, CLUSTER, COMBAT_AREA are set unless the state's target ref is of that type; cover / near target / flee / hide / item bits need the state.
    const int32 Q = (1 << 7) | (1 << 8) | (1 << 9) | (1 << 16);        // src: 0x009aa4e0 (q |= 128, 256, 512, 65536)
    W.Set(WsAtLocation, Q, ~0u); W.Set(WsNotAtLocation, ~Q, ~0u);       // src: 0x009aa4e0 key 2 = ~key 1
    W.Set(WsThreatened, 0, ~0u); W.Set(WsExplosiveBlocked, 0, ~0u);
    if (T) { for (const int32 K : { WsTargetDetected, WsTarget360Los, WsTargetBlocked, WsTargetSpaceDifferent, WsTargetLost, WsTargetFlushed }) W.Set(K, 0, ~0u); }
    else W.Set(WsTargetLost, 1);                                        // src: 0x009aa4e0 no target: TARGET_LOST = 1
    // The current weapon (Actor_GetCurrentWeapon 0x008a1710: the process's current weapon data = the equipped weapon here); none = NONE (6).
    int64 Weapon = 0;
    for (const int64 Item : G.Ref(Actor).Equipped) if (G.FormSig(Item) == TEXT("WEAP")) { Weapon = Item; break; }
    int32 Type = 6; uint32 TypeUnk = 0;                                 // src: 0x009aa4e0 no weapon = 6
    if (Weapon) { bool bU = false; Type = CombatWeaponType(G, Weapon, bU); Type = 7; TypeUnk = ~0u; }   // src: 0x009aa4e0 weapon != the state's weapon of its type (none, unread) -> 7
    W.Set(WsWeaponTypeEquipped, Type, TypeUnk); W.Set(WsCount + 2, Type, TypeUnk);   // SetItem(-65512): the EQUIPPED_WEAPON_TYPE variable
    W.Set(WsWeaponDrawn, 7, Type == 7 ? 0u : ~0u);                      // src: 0x009aa4e0 drawn (process +0x135, unread = not drawn) ? type : 7
    W.Set(WsHasWeaponType, 0, ~0u); W.Set(WsHasCombatItem, 0, ~0u); W.Set(WsWantsToFlee, 0, ~0u);
    W.Set(WsCount + 0, 0, ~0u); W.Set(WsCount + 1, 0, ~0u);             // the ACTIVATE / USE combat item variables (state actions, items + iAICombatRestoreHealthPercentage)
    W.Set(WsGroupStrategy, 0, ~0u);
    // EXECUTION_FLAGS: the state's flags | GROUP_SEARCHING | CAN_MOVE | TARGET_NO_MELEE (no target, or its base lacks ACBS flag 0x100000 "no VATS melee").
    bool bNoMeleeBit = !T;
    if (T)
    {   // Actor::GetActorBase 0x004181e0 + TESActorBaseData vtable 0x0101b0dc slot 5 = GetNoVATSmelee 0x0047c770: GetFlag 0x00461580 (ACBS flags & 0x100000)
        FNvRecord R; FString E; uint32 Flags = 0;
        if (G.Reader && G.Reader->ReadRecord(G.Ref(T).Base, R, E)) for (const FNvField& F : R.Fields) if (F.Signature == TEXT("ACBS") && F.Bytes.Num() >= 4) { FMemory::Memcpy(&Flags, F.Bytes.GetData(), 4); break; }
        bNoMeleeBit = !(Flags & 0x100000);                              // src: 0x0047c770 push 100000h
    }
    W.Set(WsExecutionFlags, bNoMeleeBit ? (1 << 18) : 0, bNoMeleeBit ? ~(1u << 18) : ~0u);   // src: 0x009aa4e0 or 40000h; a set bit stays set whatever the state adds
}

static FString DescribePlannerData(UNvGame& G, int64 Actor, TArray<int32>* PassGoals, TArray<int32>* KnownKeys)
{
    FWorldState W; UpdateWorldState(G, Actor, W);
    FString Out = FString::Printf(TEXT("world state of %08llX (target %08llX), ? = unknown (read as zero):\n"), uint64(Actor), uint64(G.Ref(Actor).CombatTarget));
    for (int32 K = 0; K < WsCount + 3; ++K)
    {
        const TCHAR* N = K < WsCount ? WsName[K] : (K == WsCount ? TEXT("var ACTIVATE_COMBAT_ITEM") : K == WsCount + 1 ? TEXT("var USE_COMBAT_ITEM") : TEXT("var EQUIPPED_WEAPON_TYPE"));
        const bool bBits = K < WsCount && WsBits[K];
        FString V = bBits ? FString::Printf(TEXT("0x%08X"), uint32(W.V[K])) : (K == WsWeaponTypeEquipped || K == WsWeaponDrawn || K == WsCount + 2) && W.V[K] >= 0 && W.V[K] < 8 ? FString(WeaponTypeName[W.V[K]]) : FString::FromInt(W.V[K]);
        Out += FString::Printf(TEXT("  %2d %-28s %s%s\n"), K, N, *V, W.Unknown[K] == 0 ? TEXT("") : W.Unknown[K] == ~0u ? TEXT("  ?") : *FString::Printf(TEXT("  ? (unknown bits 0x%08X)"), W.Unknown[K]));
        if (KnownKeys && W.Unknown[K] == 0) KnownKeys->Add(K);
    }
    Out += TEXT("goal tests (index order = the planner's try order):\n");
    for (int32 Gi = 0; Gi < 16; ++Gi)
    {
        bool bU = false; const bool bPass = TestGoal(W, Gi, bU);
        if (bPass && PassGoals) PassGoals->Add(Gi);
        Out += FString::Printf(TEXT("  %2d %-18s %s%s\n"), Gi, Goals[Gi].Name, bPass ? TEXT("PASS") : TEXT("fail"), bU ? TEXT("  (reads an unknown key)") : TEXT(""));
    }
    Out += TEXT("melee path actions, CanExecute (value = the action's value: MOVE takes AT_LOCATION bit 1 NEAR_TARGET) and table cost:\n");
    for (const int32 A : { 7, 8, 9, 10, 14, 15 })
    {
        bool bU = false; const bool bOk = CanExecute(W, A, A == 9 || A == 10 ? 1 : 2, bU);
        Out += FString::Printf(TEXT("  %2d %-26s %s cost %.2f flags %d%s\n"), A, Actions[A].Name, bOk ? TEXT("can") : TEXT("cannot"), TableCost(A), Actions[A].Flags, bU ? TEXT("  (reads an unknown key)") : TEXT(""));
    }
    return Out;
}
}

// ------------------------------------------------------------------------------------------------ combat planner search
// Run 2 of the fighting: the planner's search. A backward search from a goal's Want pairs: a node = a world state + its open (key, value) needs; an action whose
// Give meets an open need makes a new node; a node with no open needs is the end (the plan). Lowest cost first (no distance guess). Nothing runs the plan yet (run 3).
static FNvUnproven U_CombatPlanAim(TEXT("AI"), TEXT("combat: plan link aim"), TEXT("todo: 0x006ecd40 (called by ExpandNode 0x009950c0 on the controller's 0x005e3fc0 object): the aim value each plan link stores (+0xc); left out, links keep -1 (FUN_00995760 0x00995760)"));
namespace NvCombat
{
// IsValid (action vtable slot 0) and GetCost (slot 3) of each action: src: the action vtables in the exe (CreateAction's ctors set them). true = the base function.
static const bool BaseIsValid[27] = { 1, 1, 1, 1, 1, 0, 1, 1, 1, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 };   // src: 5 = 0x0097b840, 9-13 = 0x0097c490, rest 0x00979e90
static const bool BaseGetCost[27] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 };   // src: 14, 16-26 = 0x00979e40, the rest own (U_CombatActionCost)

// port: 0x009aae10 CombatWorldStateArray_ApplyWorldState full (ours: the key / bit becomes known)
static void ApplyWorldState(FWorldState& W, int32 Key, int32 Value)
{
    if (WsBits[Key]) { W.V[Key] |= int32(1u << Value); W.Unknown[Key] &= ~(1u << Value); }
    else W.Set(Key, Value);
}
// port: 0x009947f0 CombatWorldStateArray_GetStateValue full: -1 = the fallback, then a variable code = its value
static int32 StateValue(const FWorldState& W, int32 Value, int32 Fallback) { return W.Resolve(Value == -1 ? Fallback : Value); }

struct FPlanOpen { int32 Key = 0, Value = 0, Assoc = 0; };   // an open need (node +0x5c: pair, associated data = the node whose need it is)
struct FPlanNode
{
    FWorldState W; TArray<FPlanOpen> Open;      // CombatPlanNode: the world state (0x5c bytes) + open needs (+0x5c, count +0xdc)
    uint32 Hash = 0; float G = 0.f, H = 0.f;    // AStarNode: key, cost +0 and +4 (GetSum 0x006b9710 = both)
    int32 Parent = -1;                          // AStarNode +0x10
    int32 Action = -1, Target = 0, Assoc = -1; // CombatPlanLink 0x00995780: action, value, associated data (the aim +0xc: U_CombatPlanAim)
    bool bUnknown = false;                      // ours: the link's IsValid / GetCost read something unknown
};
struct FPlan { int32 Goal = -1; float Cost = 0.f; TArray<int32> Actions, Targets; bool bUnknown = false; };   // links in the game's order (root first)

// port: 0x00994a90 CombatStateHash::ComputeHash full + 0x00994bb0 CombatPlanNode_HashKey full: the 20 keys, the need count, each need's key and value
static uint32 NodeHash(const FPlanNode& N)
{
    auto Mix = [](uint32 V, uint32 H) { return (H * 0x01000193u) ^ V; };   // src: 0x00994bb0
    uint32 H = 0x811c9dc5u;                                                  // src: 0x00994a90
    for (int32 I = 0; I < WsCount; ++I) H = Mix(uint32(N.W.V[I]), H);
    H = Mix(uint32(N.Open.Num()), H);
    for (const FPlanOpen& O : N.Open) { H = Mix(uint32(O.Key), H); H = Mix(uint32(O.Value), H); }
    return H;
}

// The search (the planner object: node table, open list +0x1ff4, current +0x204c, best +0x2048).
struct FPlanSearch
{
    TArray<FPlanNode> Nodes; TMap<uint32, int32> ByHash; TArray<int32> OpenList;
    // port: 0x006b94a0 InsertNode full: the open list's max cost stays -1 (0x006b9470, set only by the navmesh search 0x006a7d30), so every node goes to the last of
    // the 20 buckets (0x006f4790); in it, before the first node whose sum is not lower.
    void Push(int32 I) { int32 P = 0; while (P < OpenList.Num() && Nodes[OpenList[P]].G + Nodes[OpenList[P]].H < Nodes[I].G + Nodes[I].H) ++P; OpenList.Insert(I, P); }
    int32 Pop() { if (!OpenList.Num()) return -1; const int32 I = OpenList[0]; OpenList.RemoveAt(0); return I; }   // port: 0x00996ce0 PopNode full
    void Unlink(int32 I) { OpenList.Remove(I); }                                                                // port: 0x006b9540 UnlinkFromNeighbors full
    // port: 0x006b8fe0 AStarSearch::CreateOrUpdateNode full: 0 new node, 1 found with a higher cost (now this cost, out of the open list), 2 the old cost is not higher
    int32 CreateOrUpdate(uint32 Hash, float Cost, int32& Out)
    {
        if (const int32* F = ByHash.Find(Hash))
        {
            Out = *F; if (Nodes[Out].G > Cost) { Unlink(Out); Nodes[Out].G = Cost; return 1; }
            return 2;
        }
        Out = Nodes.AddDefaulted(); Nodes[Out].Hash = Hash; Nodes[Out].G = Cost; ByHash.Add(Hash, Out);
        return 0;
    }
};

// port: 0x009950c0 CombatPlanner::ExpandNode part: the link aim (U_CombatPlanAim); the move / flush actions' own IsValid and the non-base GetCosts
// (U_CombatActionCost) are the base IsValid / the table cost, marked unknown. World = the planner's current world state (+0x205c): IsValid reads it and every new
// node starts from it (ResetState 0x00994e60), not from the node expanded. More than 16 needs (the node's array size, AppendPair 0x00994ea0 has no check): ours, not made.
static void ExpandNode(FPlanSearch& S, int32 Cur, const FWorldState& World, TArray<int32>& Out)
{
    Out.Reset();
    const bool bFirst = S.Nodes[Cur].Parent == -1;                      // src: 0x009950f9 (node +0x10 == 0)
    const TArray<FPlanOpen> CurOpen = S.Nodes[Cur].Open; const FWorldState CurW = S.Nodes[Cur].W; const float CurG = S.Nodes[Cur].G;
    for (const FPlanOpen& Need : CurOpen)
    {
        bool bFound = false;
        // CombatAction_GetActionsForTargetState 0x009957f0: the actions InitCombatActions 0x0097a990 listed under this key, one entry per Give pair, in action order.
        for (const FListPair& Reg : ActionPairs)
        {
            if (Reg.List != LGive || Reg.Key != Need.Key) continue;
            const int32 A = Reg.Owner;
            if ((Actions[A].Flags & 1) && !bFirst) continue;            // src: 0x00994250 (action +0x28 & 1): such actions only as the plan's last step
            // CombatAction_HasTargetState 0x009957c0: a Give pair with this key and a matching value (HasValue 0x009aa280: equal, or either is -1)
            bool bHas = false;
            for (const FListPair& P : ActionPairs) if (P.Owner == A && P.List == LGive && P.Key == Need.Key && (P.Value == Need.Value || P.Value == -1 || Need.Value == -1)) { bHas = true; break; }
            const int32 Target = CurW.Resolve(Need.Value);              // src: 0x009951ca IsValidCode -> the node's variable
            if (!bHas) continue;
            bool bU = false;
            if (!CanExecute(World, A, Target, bU)) continue;
            bU |= !BaseIsValid[A] || !BaseGetCost[A];
            float Cost = TableCost(A);
            if (!(Cost < FLT_MAX)) continue;                            // src: 0x00995274 DAT_0108dbf0 = FLT_MAX
            FPlanNode N; N.W = World;                                   // src: 0x009952dd ResetState(planner +0x205c)
            for (const FListPair& P : ActionPairs) if (P.Owner == A && P.List == LGive) ApplyWorldState(N.W, P.Key, StateValue(N.W, P.Value, Target));
            for (const FListPair& P : ActionPairs) if (P.Owner == A && P.List == LAlso) ApplyWorldState(N.W, P.Key, StateValue(N.W, P.Value, Target));
            for (const FPlanOpen& O : CurOpen) { const int32 V = StateValue(N.W, O.Value, Target); if (!N.W.IsTrue(O.Key, V)) N.Open.Add({ O.Key, V, O.Assoc }); }
            const int32 Self = -2;                                      // the new node itself (fixed below)
            for (const FListPair& P : ActionPairs) if (P.Owner == A && P.List == LNeed) { const int32 V = StateValue(N.W, P.Value, Target); if (!N.W.IsTrue(P.Key, V)) N.Open.Add({ P.Key, V, Self }); }
            Cost += CurG; bFound = true;
            if (N.Open.Num() > 16) continue;                            // ponytail: the game would write past its 16-slot array; we drop the node instead
            int32 I = -1;
            switch (S.CreateOrUpdate(NodeHash(N), Cost, I))
            {
            case 0: S.Nodes[I].W = N.W; S.Nodes[I].Open = N.Open; S.Nodes[I].H = 0.f;   // src: 0x009950c0 case 0: the state, +4 = 0
                for (FPlanOpen& O : S.Nodes[I].Open) if (O.Assoc == Self) O.Assoc = I;
                [[fallthrough]];
            case 1: S.Nodes[I].Action = A; S.Nodes[I].Target = Target; S.Nodes[I].Assoc = Need.Assoc; S.Nodes[I].bUnknown = bU; Out.Add(I); break;
            default: break;
            }
        }
        if (!bFound) { Out.Reset(); return; }                           // src: 0x00995731 an open need no action meets: no successors at all
    }
}

// port: 0x00996860 PathSearch::FindPath full (the every-50-nodes sleep of a tasklet thread left out: no threads here) + 0x00995800 IsGoalNode full
static int32 FindPath(FPlanSearch& S, const FWorldState& World)
{
    int32 Cur = S.Pop();
    TArray<int32> Next;
    while (Cur != -1)
    {
        if (!S.Nodes[Cur].Open.Num()) return Cur;                       // IsGoalNode: no open needs
        ExpandNode(S, Cur, World, Next);
        for (const int32 N : Next)
        {
            S.Unlink(N);
            if (S.Nodes[Cur].Parent == N) return -1;                    // src: 0x009969da
            S.Nodes[N].Parent = Cur; S.Push(N);
        }
        Cur = S.Pop();
    }
    return -1;
}

// port: 0x00994bd0 CombatPlanner::CreatePlan_0 part + 0x00994f10 BuildResultForInput part + 0x00996420 / 0x00996ae0 ExtractNodeValues full: the goals in order;
// a goal whose Test passes and whose Want is not met yet is searched; the first plan found is the result, a failed goal gets End (0x008d0600: nothing).
// Left out: FUN_00994ef0 (controller -> planner +0x20c8), the plan object (CombatPlan, InitFromSources 0x00993db0) and its debug monitor: run 3.
static bool CreatePlan(const FWorldState& World, FPlan& Out)
{
    for (int32 Gi = 0; Gi < 16; ++Gi)
    {
        bool bU = false;
        if (!TestGoal(World, Gi, bU)) continue;
        FPlanSearch S; FPlanNode Start; Start.W = World;                // ResetState 0x00994e60: no needs
        for (const FListPair& P : GoalPairs)
        {
            if (P.Owner != Gi || P.List != LWant) continue;
            const int32 V = World.Resolve(P.Value);                     // src: 0x00994cf5 IsValidCode -> GetCombatGoal
            if (!World.IsTrue(P.Key, V)) Start.Open.Add({ P.Key, V, 0 });
        }
        if (!Start.Open.Num()) continue;                                // src: 0x00994f3b no needs: no result
        int32 I = -1; S.CreateOrUpdate(NodeHash(Start), 0.f, I);        // AddStartNode 0x006b8ec0
        S.Nodes[I].W = Start.W; S.Nodes[I].Open = Start.Open; S.Push(I);
        const int32 End = FindPath(S, World);
        if (End == -1) continue;                                        // goal->End: nothing
        TArray<int32> Path; for (int32 N = End; N != -1; N = S.Nodes[N].Parent) Path.Insert(N, 0);
        Out = FPlan(); Out.Goal = Gi; Out.Cost = S.Nodes[End].G; Out.bUnknown = bU;
        for (int32 K = 1; K < Path.Num(); ++K) { const FPlanNode& N = S.Nodes[Path[K]]; Out.Actions.Add(N.Action); Out.Targets.Add(N.Target); Out.bUnknown |= N.bUnknown; }
        return true;
    }
    return false;
}

static FString DescribePlan(const FPlan& P)
{
    if (P.Goal < 0) return TEXT("no plan");
    FString S = FString::Printf(TEXT("goal %s, cost %.2f%s, links (root first; the last one runs first):"), Goals[P.Goal].Name, P.Cost, P.bUnknown ? TEXT(" (reads unknowns)") : TEXT(""));
    for (int32 K = 0; K < P.Actions.Num(); ++K) S += FString::Printf(TEXT(" %s(%d)"), Actions[P.Actions[K]].Name, P.Targets[K]);
    return S;
}
}

// ------------------------------------------------------------------------------------------------ speech
static FNvUnproven U_SayDoneUnvoiced(TEXT("Game"), TEXT("SayToDone timing of a line with no voice file"), TEXT("searched: dialogueresponse.cpp, conversation.cpp, dialogueitem.cpp, decompile-wide grep fGameplayVoiceFilePadding / fNoticeTextTimePerCharacter / fSubtitleSpeechDelay (the names exist only in the exe string pool, no code reads them); no text-length timing found. SayToDone fires only from the sound side or a voice length"));
int64 UNvGame::SayTopic(int64 Speaker, int64 Topic, int64 Target, bool bNotifyDone)
{
    if (!Reader || !Topic) return 0;
    // Reuse the recovered INFO ordering/quest conditions/say-once rules (TESTopic::FindMatchingTopicInfo 0x0061a7d0), rather than first raw INFO.
    TArray<FNvLine> Lines;
    const int64 InfoId=NvSayTopic(*this,Speaker,Topic,Target,&Lines,false);
    FNvRecord R; FString Err; NvForms::FInfo Info;
    if(!InfoId || !Reader->ReadRecord(InfoId,R,Err) || !NvForms::NvReadInfo(*Reader,R,Info,Err)) return 0;
    const bool Immediate=(Info.Flags1&NvDlg::FRunImmediately)!=0; // src: TESTopicInfo_IsRunImmediately 0x00579200.
    for(const auto& P:ProgramsFromRecord(*Reader,R)) if(!P->IsEmpty() && (P->Slot==0 || Immediate)) RunResult(P,InfoId,Speaker);
    if(Lines.Num()) NvSpeakIdles(*this,Speaker,Target?Target:NvPlayerRef,Lines[0]);   // ponytail: the first response's idles only; later responses of a multi-response line keep the first one's
    float Secs=0;
    if(NvVoiceSeconds) for(const auto& L:Lines) Secs+=NvVoiceSeconds(L.VoicePath);
    if(Secs>0) { SayDonePending.Emplace(Speaker,Secs); SayDoneTopic.Add(bNotifyDone?Topic:0); SayDoneInfo.Add(Immediate?0:InfoId); }
    return InfoId;
}

// port: 0x00934250 MobileObject_StopCurrentDialogue part: the speaker's line still playing ends now (its end result script and SayToDone run, as when
// it runs out); the voice stops (OnSayStop: the sound player ends the speaker's voice). Left out: the lip sync stop.
void UNvGame::StopSay(int64 Speaker)
{
    OnSayStop.Broadcast(Speaker);
    for (int32 I = SayDonePending.Num() - 1; I >= 0; --I)
    {
        if (SayDonePending[I].Key != Speaker) continue;
        const int64 Tp = SayDoneTopic[I], Info = SayDoneInfo[I];
        SayDonePending.RemoveAt(I); SayDoneTopic.RemoveAt(I); SayDoneInfo.RemoveAt(I);
        SayDone(Speaker, Tp, Info);
    }
}

void UNvGame::SayDone(int64 Speaker, int64 Topic, int64 Info)
{
    // src: MobileObject_StopCurrentDialogue 0x00934250 runs INFO end result before SayToDone when not RunImmediately.
    if(Info && Reader) { FNvRecord R; FString E; if(Reader->ReadRecord(Info,R,E)) for(const auto& P:ProgramsFromRecord(*Reader,R)) if(P->Slot==1 && !P->IsEmpty()) RunResult(P,Info,Speaker); }
    if(Topic) RunBlock(Speaker, BlockSayToDone, Topic, true);
}

// ------------------------------------------------------------------------------------------------ quests
bool UNvGame::SetQuestStage(int64 Q, int32 Stage)
{
    FRun Run; Run.bTrace = RunLog.bTrace;
    const bool bOk = NvScr::SetQuestStage(Script, Q, Stage, Run);
    MergeRun(Run);
    NoteQuestChanges();
    return bOk;
}

// UE-side plumbing, not a game rule: the quest state is compared with what was last announced each frame and OnQuestChanged is broadcast for the HUD / world side. The game
// itself shows its HUD messages straight from SetState / SetCompleted (BGSQuestObjective::SetState 0x005ec5d0), here the HUD side learns of them through this broadcast.
void UNvGame::NoteQuestChanges()
{
    // Name banners are requested by specific original-game transitions, never by observing a running quest.
    // src: BGSQuestObjective::SetState 0x005ec5d0; TESQuest::SetCompleted 0x0060ca30 / SetFailed 0x0060caf0
    TArray<TPair<int64, int32>> Notices = MoveTemp(Script.QuestNotices);
    Script.QuestNotices.Reset();
    for (const TPair<int64, int32>& N : Notices)
    {
        if (FParse::Param(FCommandLine::Get(), TEXT("NvTrace"))) UE_LOG(LogTemp, Display, TEXT("NVTRACE quest-notice quest=%08X kind=%d"), uint32(N.Key), N.Value);
        OnQuestNotice.Broadcast(N.Key, N.Value);
    }
    for (const TPair<int64, TSharedPtr<FQuestState>>& P : Script.Quests)
    {
        const FQuestState& Q = *P.Value;
        uint32 H = GetTypeHash(Q.CurrentStage) * 31u + (Q.bRunning ? 1u : 0u) + (Q.bCompleted ? 2u : 0u) + uint32(Q.StagesDone.Num()) * 7u;
        for (const TPair<int32, uint8>& O : Q.Objectives) H = H * 33u + uint32(O.Key) * 5u + O.Value;
        const uint32* Old = LastQuestHash.Find(P.Key);
        if (!Old) { LastQuestHash.Add(P.Key, H); LastQuestStage.Add(P.Key, Q.CurrentStage); if (Q.bRunning) OnQuestChanged.Broadcast(P.Key, -1); continue; }
        if (*Old == H) continue;
        const int32 OldStage = LastQuestStage.FindRef(P.Key);
        LastQuestHash.Add(P.Key, H); LastQuestStage.Add(P.Key, Q.CurrentStage);
        OnQuestChanged.Broadcast(P.Key, Q.CurrentStage != OldStage ? Q.CurrentStage : -1);
    }
}

// ------------------------------------------------------------------------------------------------ active set
void UNvGame::SetActiveRefs(const TSet<int64>& Active)
{
    TArray<int64> Entered;
    for (int64 Id : Active) if (!ActiveRefs.Contains(Id)) Entered.Add(Id);
    ActiveRefs = Active;
    ScriptedActive.RemoveAll([&](int64 Id) { return !Active.Contains(Id); });
    for (int64 Id : Entered)
    {
        if (NoScriptCache.Contains(Id)) continue;
        if (!Script.InstanceFor(Id)) { NoScriptCache.Add(Id); continue; }
        ScriptedActive.AddUnique(Id);
        if (Ref(Id).bLoaded && IsEnabled(Id)) RunBlock(Id, BlockOnLoad);   // the 3D has loaded: OnLoad fires once
    }
}

// ------------------------------------------------------------------------------------------------ clock
void UNvGame::SyncClockGlobals()
{
    if (HourGlobal) return;
    HourGlobal = GlobalByName(TEXT("GameHour")); DaysGlobal = GlobalByName(TEXT("GameDaysPassed")); ScaleGlobal = GlobalByName(TEXT("TimeScale"));
    YearGlobal = GlobalByName(TEXT("GameYear")); MonthGlobal = GlobalByName(TEXT("GameMonth")); DayGlobal = GlobalByName(TEXT("GameDay"));
}

// Calendar::Update 0x00867a40, step by step. TimeScale, GameHour, GameDaysPassed, GameDay/Month/Year are the GLOB values.
// src: calendar.cpp Calendar::Update 0x00867a40; the divisor DAT_01012640 is the double 3600.0 (exe data, read as a number);
//      GetShortFromTable 0x004b10d0 returns DAT_01188ecc[month] (12 shorts: 31 28 31 30 31 30 31 31 30 31 30 31 in the exe data), 0 for month >= 12.
static int32 NvDaysInMonth(int32 Month)
{
    static const int16 T[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };   // src: exe data 0x01188ecc (GetShortFromTable 0x004b10d0)
    return (Month >= 0 && Month < 12) ? T[Month] : 0;
}
void UNvGame::TickClock(float Dt)
{
    SyncClockGlobals();
    bool bF;
    if (HourGlobal) GameHour = Script.GetGlobal(HourGlobal, bF);
    if (DaysGlobal) GameDaysPassed = Script.GetGlobal(DaysGlobal, bF);
    if (ScaleGlobal) TimeScale = Script.GetGlobal(ScaleGlobal, bF);
    const float HoursPassed = float(TimeScale * Dt / 3600.0);    // src: Calendar::Update 0x00867a40, divisor 3600.0 at exe 0x01012640
    float Hour = float(GameHour) + HoursPassed;
    if (!bCalLastSet) { bCalLastSet = true; CalLastHour = Hour; }      // DAT_011de7e8 / DAT_011de7e4: the hour of the previous update
    if (bCalResync || CalLastHour + 1.0 < Hour)                        // a jump of more than an hour (wait, sleep, SetGameHour) re-bases the day count
    {
        const int32 Days = int32(GameDaysPassed);
        GameDaysPassed = float(Days + Hour / 24.0);
        bCalResync = false;
    }
    if (Hour > 24.f)
    {
        float Day = DayGlobal ? float(Script.GetGlobal(DayGlobal, bF)) : 1.f, Month = MonthGlobal ? float(Script.GetGlobal(MonthGlobal, bF)) : 0.f, Year = YearGlobal ? float(Script.GetGlobal(YearGlobal, bF)) : 0.f;
        const int32 Dim = NvDaysInMonth(int32(int8(Month)));
        while (Hour > 24.f) { Hour -= 24.f; Day += 1.f; }
        if (Dim < Day) { Day -= Dim; Month += 1.f; if (Month >= 12.f) { Month -= 12.f; Year += 1.f; if (YearGlobal) Script.SetGlobal(YearGlobal, Year); } if (MonthGlobal) Script.SetGlobal(MonthGlobal, Month); }
        if (DayGlobal) Script.SetGlobal(DayGlobal, Day);
        Calendar = FString::Printf(TEXT("%d/%d/%d"), int32(Month) + 1, int32(Day), int32(Year));   // UE side text for the HUD, not a game value
    }
    GameDaysPassed = float(GameDaysPassed + HoursPassed / 24.0);
    CalLastHour = Hour; GameHour = Hour;
    if (DaysGlobal) Script.SetGlobal(DaysGlobal, GameDaysPassed);
    if (HourGlobal) Script.SetGlobal(HourGlobal, GameHour);
    Script.GameHour = GameHour;
}

// ------------------------------------------------------------------------------------------------ quests + object scripts per frame
void UNvGame::TickQuests(float Dt)
{
    TArray<int64> Ids;
    for (const TPair<int64, TSharedPtr<FQuestState>>& P : Script.Quests) if (P.Value->bRunning && P.Value->ScriptForm) Ids.Add(P.Key);
    for (int64 Q : Ids)
    {
        FInstance* I = Script.InstanceFor(Q);
        if (!I || !I->Prog || !I->Prog->bCanRun) continue;
        FRun Run; Run.bTrace = RunLog.bTrace;
        RunQuestTick(Script, *I, Run, Dt, MenuModeCode);
        MergeRun(Run);
    }
}

void UNvGame::TickObjects(float)
{
    const TArray<int64> List = ScriptedActive;
    for (int64 Id : List)
    {
        FNvRefState& S = Ref(Id);
        if (!S.bLoaded || S.bDeleted || !IsEnabled(Id)) continue;
        if (MenuModeCode) RunBlock(Id, BlockMenuMode, 0, false, MenuModeCode, true); else RunBlock(Id, BlockGameMode);
    }
}

void UNvGame::Advance(float Dt)
{
    if (!bBound) Bind();
    Script.DeltaSeconds = Dt;
    TickClock(Dt);
    // In a menu the scripts still run, with their MenuMode blocks (VCG01SCRIPT "BEGIN menumode 1036" moves the opening on from the Reflectron). AI packages wait.
    // src: MenuMode block executor 0x005c4240 (tesscriptfunctions.cpp); Script::Run 0x005ac1e0 is the one runner for both modes
    // port: 0x00714d90 PushMenuStackEntry part: the talk menu (1009) stays on the stack under a menu opened over it (the name box, the Reflectron, a message box), so when
    //   that menu closes the talk is the top menu again. Left out: the stack itself (one MenuModeCode); a character screen still open wins (NvCharGen restores its own code).
    if (MenuModeCode == 0 && NvActiveConversation(*this) && !(CharScreen && CharScreen->Code)) MenuModeCode = 1009;
    TickQuests(Dt);
    if (MenuModeCode == 0) TickTriggers();   // before the object scripts, as the game sets the event flags and the script's next run reads them (Script_SetActionFlag 0x005ac750)
    TickObjects(Dt);
    if (MenuModeCode == 0) NvTickPackages(*this, Dt); else if (NvActiveConversation(*this)) NvTickPackages(*this, Dt, true);   // in a talk only the animation side (NvPackages.cpp)
    if (MenuModeCode == 0) NvCombat::Tick(*this, Dt);   // Actor_UpdateCombat 0x008a03a0 (not while a menu is up: its first gate) + PlayerCharacter_UpdatePlayerCombat 0x009444d0
    if (MenuModeCode == 0 && QueuedSays.Num()) { const TArray<FQueuedSay> Q = MoveTemp(QueuedSays); QueuedSays.Reset(); for (const FQueuedSay& S : Q) SayTopic(S.Speaker, S.Topic, S.Target, true); }   // SayTo lines held in a menu (NvScriptWorld SayTo)
    FlushDelayed();
    NvFxAdvance(*this, Dt);                  // image-space modifiers, effect shaders, screen blood (NvEffects.cpp)
    for (int32 I = SayDonePending.Num() - 1; I >= 0; --I)
    {
        SayDonePending[I].Value -= Dt;
        if (SayDonePending[I].Value <= 0.f) { const int64 Sp = SayDonePending[I].Key, Tp = SayDoneTopic[I], Info=SayDoneInfo[I]; SayDonePending.RemoveAt(I); SayDoneTopic.RemoveAt(I); SayDoneInfo.RemoveAt(I); SayDone(Sp, Tp, Info); }
    }
    NoteQuestChanges();
}

// ------------------------------------------------------------------------------------------------ new game
// What the game does on "New Game": globals come from the GLOB records, every quest flagged "start game enabled"
// starts, then the menu-mode blocks of the running quest scripts run once (VCG00 sets its first stage from there).
// Where the player stands afterwards is decided by those quest scripts (MoveTo) and, when none moves the player,
// by the fallback below.
bool UNvGame::StartNewGame(FString& Error)
{
    if (!Reader) { Error = TEXT("UNvGame has no reader"); return false; }
    Bind();
    Refs.Reset(); Script.Globals.Reset(); Script.Quests.Reset(); Script.Instances.Reset(); Script.Programs.Reset();
    SayDonePending.Reset(); SayDoneTopic.Reset(); SayDoneInfo.Reset();
    PendingEnable.Reset(); PendingDisable.Reset(); PendingFadeDisable.Reset(); PendingDelete.Reset(); ActiveRefs.Reset(); ScriptedActive.Reset(); NoScriptCache.Reset();
    LastQuestHash.Reset(); LastQuestStage.Reset(); Script.QuestNotices.Reset(); HourGlobal = 0; ClearTriggers();
    PlayerName.Reset(); PendingMenuRequest = 0; bUiBlocking = false; TagSkills.Reset(); ButtonPressed = -1;
    PatrolRefUser.Reset(); MarkerReserved.Reset(); AiSeconds = 0.0;
    CombatGroups.Reset(); LastCombatGroup = 0; PlayerCombatGroup = 0; PlayerCombatSeconds = 0.f; bPlayerInCombat = false; bPlayerCombatSearch = false;
    PlayMs = 0; PlayStampMs = FPlatformTime::Seconds() * 1000.0;   // the player's reset 0x0095c9c0: +0x790 = 0, then UpdateSaveTimestamp 0x00851d10
    for (int64 Id : Reader->ListRecords(TEXT("GLOB")))
    {
        FNvRecord R; FString Err; NvForms::FGlobal G;
        if (Reader->ReadRecord(Id, R, Err) && NvForms::NvReadGlobal(*Reader, R, G, Err)) Script.SetGlobal(Id, G.Value);
    }
    SyncClockGlobals();
    bool bF;
    if (HourGlobal) GameHour = Script.GetGlobal(HourGlobal, bF);
    if (DaysGlobal) GameDaysPassed = Script.GetGlobal(DaysGlobal, bF);
    if (ScaleGlobal) TimeScale = Script.GetGlobal(ScaleGlobal, bF);
    Script.GameHour = GameHour;
    for (int64 Id : Reader->ListRecords(TEXT("QUST"))) Script.Quest(Id);      // loads flags; start-game-enabled quests are running
    // The opening: the game's StartCharacterGeneration reads the ini setting sCharGenQuest (a hex form id text), looks the form up,
    // requires a quest, and calls SetEnabled(true) on it (= DATA flag bit 0 = running). It is the only thing that starts the opening quest.
    // src: startmenu.cpp StartCharacterGeneration 0x007d32b0; tesquest.cpp TESQuest::SetEnabled 0x0060c9c0; the setting's name and exe default
    //      "00014E85" are the string pair at 0x00c75ab9 in the exe; Fallout_default.ini ([General] SCharGenQuest) is the game's own ini default.
    //      The player-made Fallout.ini in Documents is not read (it may only override the same key).
    {
        FString Ini, Text = TEXT("00014E85");
        if (FFileHelper::LoadFileToString(Ini, *FPaths::Combine(Reader->DataRoot, TEXT(".."), TEXT("Fallout_default.ini"))))
        {
            TArray<FString> Lines; Ini.ParseIntoArrayLines(Lines);
            for (const FString& L : Lines)
            {
                FString K, V; if (!L.Split(TEXT("="), &K, &V)) continue;
                K.TrimStartAndEndInline(); V.TrimStartAndEndInline();
                if (K.Equals(TEXT("sCharGenQuest"), ESearchCase::IgnoreCase) && !V.IsEmpty()) { Text = V; break; }
            }
        }
        const int64 CharGen = int64(FParse::HexNumber(*Text));
        if (CharGen && FormSig(CharGen) == TEXT("QUST")) Script.Quest(CharGen).bRunning = true;
        else RunLog.Warn(FString::Printf(TEXT("chargen: no quest with form id '%s' (ini sCharGenQuest)"), *Text));   // our wording; the game also warns here (StartCharacterGeneration)
    }
    Player();
    bStarted = true;
    MenuModeCode = 0;
    // menu-mode blocks of the running quest scripts (the game is in the character / intro menu at this point)
    {
        TArray<int64> Ids;
        for (const TPair<int64, TSharedPtr<FQuestState>>& P : Script.Quests) if (P.Value->bRunning && P.Value->ScriptForm) Ids.Add(P.Key);
        for (int64 Q : Ids)
        {
            FInstance* I = Script.InstanceFor(Q);
            if (!I || !I->Prog || !I->Prog->bCanRun) continue;
            FRun Run; Run.bTrace = RunLog.bTrace; NvScr::FEvent E; E.Block = BlockMenuMode;
            RunEvent(Script, *I, Run, E, 0);
            MergeRun(Run);
        }
    }
    FlushDelayed();
    NoteQuestChanges();
    return true;
}

// ------------------------------------------------------------------------------------------------ save / load
// Our own save file (by design: not the game's .fos, BGSSaveLoadGame::SaveGame 0x00847850 writes every changed form's
// own SaveGame data). What is kept is this state: every loaded reference, the script world (globals, quests, script variables), the
// player's picks and the other run-time tables. A reference is first loaded from its record again, then the saved fields go over it.
// Left out on purpose (rebuilt on load): drawn actors, the walk route, the playing idle clip, the pending delayed actions (flushed first).
static constexpr uint32 NvSaveMagic = 0x5653564e, NvSaveVersion = 5;   // "NVSV"; version 2 (2026-11-20) adds FNvRefState::TeamPerks; version 3 (2026-11-21) adds the combat groups; version 4 (2026-11-21) adds the sandbox state; version 5 (2026-11-21) adds the eat step; older saves still load
static uint32 GNvSerVersion = NvSaveVersion;                           // the version of the save being read or written
static void NvSerRef(FArchive& Ar, FNvRefState& S)
{
    Ar << S.Id << S.Base << S.Cell << S.World << S.BaseSig << S.Pos << S.Rot << S.Scale << S.bLoaded << S.bPersistent << S.bDisabled << S.bDestroyed << S.bDeleted;
    Ar << S.bDead << S.bUnconscious << S.bEssential << S.bLocked << S.LockLevel << S.Key << S.bHasLock << S.LockFlags << S.LockDifficulty << S.bOpen;
    Ar << S.EnableParent << S.bEnableOpposite << S.LinkedRef << S.Owner << S.TeleportRef << S.TeleportPos << S.TeleportRot << S.Items << S.Equipped << S.bDefaultWorn;
    Ar << S.ValueBase << S.ValueMod << S.ValueDamage << S.Factions << S.ScriptPackages << S.CurrentPackage << S.CurrentIdle << S.FurnitureRef << S.FurnitureBaseIdle;
    Ar << S.FurnitureMarker << S.FurnitureNumber << S.SitSleepState << S.IdleSerial << S.IdleLoops << S.PackageIdleIndex << S.IdleElapsed << S.PackageRecheck;
    Ar << S.bPackageInitialized << S.bIdleDoneOnce << S.bEvaluatePending << S.bEvaluateReset << S.TurnGoal << S.TurnAnimTime << S.bTurning << S.bTurnPositive;
    Ar << S.PackageRecheckHour << S.CombatTarget << S.bTalkedToPC << S.ActionRef << S.Killer << S.Level << S.bInCombat << S.bGhost << S.bRestrained << S.bAlerted;
    Ar << S.bTeammate << S.bSneaking << S.bDynamic << S.LastAnim << S.Perks << S.Spells << S.Misc << S.PrimType << S.PrimLayer << S.PrimHalf;
    Ar << S.PackageStep << S.MoveMarker << S.MoveVel << S.PackageStartPos << S.bMoveRun << S.bPackageDone << S.bFadeMove << S.PackageTarget << S.PackageTargetPos;
    Ar << S.SavedPackage << S.SavedTarget << S.SavedStep << S.HeadTrackClock << S.HeadTrackUpdate << S.HeadTrackNewTarget << S.bLookIK << S.bLookIKEaseOut << S.LookIKTarget;
    for (int32 I = 0; I < 6; ++I) Ar << S.HeadTrack[I] << S.bHeadTrack[I];
    bool bTalk = S.Talk.IsSet(); Ar << bTalk;
    if (bTalk) { if (Ar.IsLoading()) S.Talk.Emplace(); FNvTalk& T = S.Talk.GetValue(); Ar << T.From << T.Speaker << T.Target << T.Topic << T.bC2; }
    else if (Ar.IsLoading()) S.Talk.Reset();
    if (GNvSerVersion >= 2) Ar << S.TeamPerks; else if (Ar.IsLoading()) S.TeamPerks.Reset();
    if (GNvSerVersion >= 3)
    {
        Ar << S.CombatGroup << S.bForceStopCombat << S.RunOnce;
        bool bPatrol = S.Patrol.IsSet(); Ar << bPatrol;
        if (bPatrol) { if (Ar.IsLoading()) S.Patrol.Emplace(); FNvPatrol& P = S.Patrol.GetValue(); Ar << P.Refs << P.Index << P.LoopStart << P.State << P.bForward << P.bLoops << P.Elapsed; }
        else if (Ar.IsLoading()) S.Patrol.Reset();
    }
    else if (Ar.IsLoading()) { S.CombatGroup = 0; S.bForceStopCombat = false; S.bInCombat = false; S.CombatTarget = 0; S.RunOnce.Reset(); S.Patrol.Reset(); }   // an older save has no combat groups: nobody is in combat
    // SandBoxActorPackageData::SaveGame 0x009f5a60: the same fields (the walk request is asked again after a load). Version 4 on.
    bool bSandbox = GNvSerVersion >= 4 && S.Sandbox.IsSet(); if (GNvSerVersion >= 4) Ar << bSandbox;
    if (bSandbox)
    {
        if (Ar.IsLoading()) S.Sandbox.Emplace();
        FNvSandbox& B = S.Sandbox.GetValue(); int32 N = B.Choices.Num();
        Ar << B.State << B.Procedure << B.ProcedureTime << B.Location << B.LastPickHour << B.ScheduleHours << B.LocationUntil << B.NextScan << B.bNeedsUpdate << B.bHasFood << B.bHasChair << B.bHasBed;
        Ar << B.Target << B.Marker << B.LastTarget << B.LastTargetUntil << B.ActivityDay << B.ActivityStart << B.ActivityDuration << B.Activity << B.IdleForm << N;
        for (uint8& W : B.Weights) Ar << W;
        if (Ar.IsLoading()) B.Choices.SetNum(FMath::Clamp(N, 0, 4096));
        for (FNvSandboxChoice& C : B.Choices) Ar << C.Target << C.Procedure << C.Weight << C.Score;
    }
    else if (Ar.IsLoading()) S.Sandbox.Reset();
    if (GNvSerVersion >= 4) Ar << S.WanderTimer << S.WanderGiveUp; else if (Ar.IsLoading()) { S.WanderTimer = 0.f; S.WanderGiveUp = 0.f; }
    bool bGuard = GNvSerVersion >= 4 && S.Guard.IsSet(); if (GNvSerVersion >= 4) Ar << bGuard;   // GuardActorPackageData::SaveGame 0x009f2850
    if (bGuard) { if (Ar.IsLoading()) S.Guard.Emplace(); FNvGuard& Gd = S.Guard.GetValue(); Ar << Gd.State << Gd.Intruder << Gd.Warnings << Gd.Timer; }
    else if (Ar.IsLoading()) S.Guard.Reset();
    if (GNvSerVersion >= 5) Ar << S.EatItem << S.bAnimDone << S.EatTimer; else if (Ar.IsLoading()) { S.EatItem = 0; S.bAnimDone = false; S.EatTimer = 0.f; }   // the eat step's process fields (HighProcess save, not read: the three fields only)
}
// The combat manager (CombatManager_SaveGame 0x009932d0: the groups; PlayerCharacter: its own group and flags). Version 3 on.
static void NvSerCombat(FArchive& Ar, UNvGame& G)
{
    int32 N = G.CombatGroups.Num(); Ar << N; if (Ar.IsLoading()) G.CombatGroups.SetNum(N);
    for (UNvGame::FCombatGroup& C : G.CombatGroups) Ar << C.Id << C.Members << C.Targets;
    Ar << G.LastCombatGroup << G.PlayerCombatGroup << G.PlayerCombatSeconds << G.bPlayerInCombat << G.bPlayerCombatSearch << G.PatrolRefUser;
    if (GNvSerVersion >= 4) Ar << G.MarkerReserved << G.AiSeconds;
}
static void NvSerQuest(FArchive& Ar, NvScr::FQuestState& Q)
{
    Ar << Q.bLoaded << Q.bRunning << Q.bCompleted << Q.bFailed << Q.bNameShown << Q.CurrentStage << Q.Flags << Q.Delay << Q.ScriptForm;
    Ar << Q.StagesDone << Q.Objectives << Q.StageFlags << Q.ItemsDone << Q.bKnownFromRecord;
}
// The header the save list shows (StartMenu InitSaveLoadTile 0x007d67b0: number, player, location, play time); read alone by NvReadSaveHeader.
static void NvSerHeader(FArchive& Ar, FNvSaveHeader& H)
{
    Ar << H.Number << H.PlayerName << H.Location << H.PlayMs << H.GameDays << H.PlayerLevel << H.Plugins;
}

bool UNvGame::SaveGame(const FString& Path, const FNvSaveHeader& Header, FString& Error)
{
    if (!bStarted || !Reader) { Error = TEXT("no game is running"); return false; }
    FlushDelayed();                                                   // the delayed enable / disable / delete actions happen now, so none is pending
    UpdateTotalPlayingTime();                                         // GetField790 0x00851cb0: the play time is brought up to date when read
    TArray<uint8> Bytes; FMemoryWriter Ar(Bytes, true);
    uint32 Magic = NvSaveMagic, Version = NvSaveVersion; Ar << Magic << Version; GNvSerVersion = NvSaveVersion;
    FNvSaveHeader H = Header; NvSerHeader(Ar, H);
    Ar << GameHour << GameDaysPassed << TimeScale << CalLastHour << bCalLastSet << bCalResync << PlayerCell << PlayerWorld << PlayerName << PlayMs;
    Ar << PlayerLook.bSet << PlayerLook.Race << PlayerLook.Hair << PlayerLook.Eyes << PlayerLook.bFemale << PlayerLook.HairLength << PlayerLook.HairColor << PlayerLook.HeadParts << PlayerLook.Sym << PlayerLook.Asym << PlayerLook.Tex;
    Ar << Notes << KnownTopics << PCMiscStats << TagSkills << TalkingActivatorActor << MapMarkerFlags << FormListAdds << DeadCounts << DisabledControls << bHardcore << bInChargen;
    Ar << FactionRelOverride << EssentialOverride << CellOwners << CellPublic << PackageFlag4000 << DynamicNext << LastQuestStage << LastQuestHash;
    int32 NLev = LeveledAdds.Num(); Ar << NLev;
    for (TPair<int64, TArray<FNvLeveledAdd>>& L : LeveledAdds) { int32 N = L.Value.Num(); Ar << L.Key << N; for (FNvLeveledAdd& E : L.Value) Ar << E.Level << E.Item << E.Count; }
    int32 NTrig = TriggerStates.Num(); Ar << NTrig;
    for (TPair<int64, FTriggerState>& T : TriggerStates) Ar << T.Key << T.Value.Inside;   // who stands inside (no new enter event on load); the queue is run already
    // the script world
    Ar << Script.Globals << Script.ActiveQuest << Script.KilledScripts;
    int32 NQ = Script.Quests.Num(); Ar << NQ;
    for (TPair<int64, TSharedPtr<NvScr::FQuestState>>& Q : Script.Quests) { Ar << Q.Key; NvSerQuest(Ar, *Q.Value); }
    int32 NI = Script.Instances.Num(); Ar << NI;
    for (TPair<int64, TSharedPtr<NvScr::FInstance>>& I : Script.Instances) { int64 Prog = I.Value->Prog && I.Value->Prog->RecordSig == TEXT("SCPT") ? I.Value->Prog->RecordId : 0; Ar << I.Key << Prog << I.Value->Vars << I.Value->Timer << I.Value->Accum; }
    // the references
    int32 NR = 0; for (TPair<int64, TSharedPtr<FNvRefState>>& R : Refs) if (R.Value->bLoaded || R.Value->bDynamic) ++NR;
    Ar << NR;
    for (TPair<int64, TSharedPtr<FNvRefState>>& R : Refs) if (R.Value->bLoaded || R.Value->bDynamic) NvSerRef(Ar, *R.Value);
    NvSerCombat(Ar, *this);
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true);
    if (!FFileHelper::SaveArrayToFile(Bytes, *Path)) { Error = TEXT("could not write ") + Path; return false; }
    return true;
}

bool NvReadSaveHeader(const FString& Path, FNvSaveHeader& Out)
{
    TArray<uint8> Bytes; if (!FFileHelper::LoadFileToArray(Bytes, *Path)) return false;
    FMemoryReader Ar(Bytes, true); uint32 Magic = 0, Version = 0; Ar << Magic << Version;
    if (Magic != NvSaveMagic || Version < 1 || Version > NvSaveVersion) return false;
    NvSerHeader(Ar, Out); return !Ar.IsError();
}

bool UNvGame::LoadGame(const FString& Path, FString& Error)
{
    if (!Reader) { Error = TEXT("UNvGame has no reader"); return false; }
    TArray<uint8> Bytes; if (!FFileHelper::LoadFileToArray(Bytes, *Path)) { Error = TEXT("could not read ") + Path; return false; }
    FMemoryReader Ar(Bytes, true); uint32 Magic = 0, Version = 0; Ar << Magic << Version;
    if (Magic != NvSaveMagic || Version < 1 || Version > NvSaveVersion) { Error = Path + TEXT(": not a Nukacola save (or another version)"); return false; }
    GNvSerVersion = Version;
    FNvSaveHeader H; NvSerHeader(Ar, H);
    // a clean state as StartNewGame makes it, without starting the opening
    Bind();
    Refs.Reset(); Script.Globals.Reset(); Script.Quests.Reset(); Script.Instances.Reset(); Script.Programs.Reset();
    SayDonePending.Reset(); SayDoneTopic.Reset(); SayDoneInfo.Reset(); QueuedSays.Reset();
    PendingEnable.Reset(); PendingDisable.Reset(); PendingFadeDisable.Reset(); PendingDelete.Reset(); ActiveRefs.Reset(); ScriptedActive.Reset(); NoScriptCache.Reset();
    Script.QuestNotices.Reset(); HourGlobal = 0; ClearTriggers();
    PendingMenuRequest = 0; bUiBlocking = false; ButtonPressed = -1; ButtonOwner = 0; MenuModeCode = 0; CharScreen.Reset(); PipBoy.Reset();
    Ar << GameHour << GameDaysPassed << TimeScale << CalLastHour << bCalLastSet << bCalResync << PlayerCell << PlayerWorld << PlayerName << PlayMs;
    Ar << PlayerLook.bSet << PlayerLook.Race << PlayerLook.Hair << PlayerLook.Eyes << PlayerLook.bFemale << PlayerLook.HairLength << PlayerLook.HairColor << PlayerLook.HeadParts << PlayerLook.Sym << PlayerLook.Asym << PlayerLook.Tex;
    Ar << Notes << KnownTopics << PCMiscStats << TagSkills << TalkingActivatorActor << MapMarkerFlags << FormListAdds << DeadCounts << DisabledControls << bHardcore << bInChargen;
    Ar << FactionRelOverride << EssentialOverride << CellOwners << CellPublic << PackageFlag4000 << DynamicNext << LastQuestStage << LastQuestHash;
    int32 NLev = 0; Ar << NLev; LeveledAdds.Reset();
    for (int32 I = 0; I < NLev && !Ar.IsError(); ++I) { int64 K = 0; int32 N = 0; Ar << K << N; TArray<FNvLeveledAdd>& L = LeveledAdds.Add(K); L.SetNum(N); for (FNvLeveledAdd& E : L) Ar << E.Level << E.Item << E.Count; }
    int32 NTrig = 0; Ar << NTrig;
    for (int32 I = 0; I < NTrig && !Ar.IsError(); ++I) { int64 K = 0; Ar << K; Ar << TriggerStates.Add(K).Inside; }
    Ar << Script.Globals << Script.ActiveQuest << Script.KilledScripts;
    int32 NQ = 0; Ar << NQ;
    for (int32 I = 0; I < NQ && !Ar.IsError(); ++I) { int64 K = 0; Ar << K; TSharedPtr<NvScr::FQuestState> Q = MakeShared<NvScr::FQuestState>(); NvSerQuest(Ar, *Q); Script.Quests.Add(K, Q); }
    int32 NI = 0; Ar << NI;
    for (int32 I = 0; I < NI && !Ar.IsError(); ++I)
    {   // the program comes from the game files again; the variables from the save
        int64 Owner = 0, Prog = 0; TMap<int32, double> Vars; float Timer = 0, Accum = 0; Ar << Owner << Prog << Vars << Timer << Accum;
        TSharedPtr<NvScr::FProgram> P = Prog ? Script.LoadScript(Prog) : nullptr;
        if (NvScr::FInstance* In = P ? Script.NewInstance(P, Owner) : nullptr) { In->Vars = Vars; In->Timer = Timer; In->Accum = Accum; }
    }
    int32 NR = 0; Ar << NR;
    for (int32 I = 0; I < NR && !Ar.IsError(); ++I)
    {
        FNvRefState Saved; NvSerRef(Ar, Saved);
        if (Saved.bDynamic) { Refs.Add(Saved.Id, MakeShared<FNvRefState>(MoveTemp(Saved))); continue; }   // made by PlaceAtMe: no record
        FNvRefState& S = Ref(Saved.Id);                                    // from its record first (what the save does not keep)
        TWeakObjectPtr<AActor> Keep = S.Actor; S = MoveTemp(Saved); S.Actor = Keep;
    }
    PatrolRefUser.Reset(); MarkerReserved.Reset(); AiSeconds = 0.0;
    CombatGroups.Reset(); LastCombatGroup = 0; PlayerCombatGroup = 0; PlayerCombatSeconds = 0.f; bPlayerInCombat = false; bPlayerCombatSearch = false;
    if (GNvSerVersion >= 3) NvSerCombat(Ar, *this);
    if (Ar.IsError()) { Error = Path + TEXT(": the file ends early"); bStarted = false; return false; }
    SyncClockGlobals(); Script.GameHour = GameHour;
    PlayStampMs = FPlatformTime::Seconds() * 1000.0;   // port: 0x00958fc0 PlayerCharacter_RevertTES part: a load reverts the player, which calls UpdateSaveTimestamp 0x00851d10 (+0x78c = now)
    Player();
    bStarted = true;
    return true;
}

// ================================================================================================================
// Check "Game": headless new game, 60 simulated seconds, then the opening forced along; coverage numbers.
// Run: Check-Reader.ps1 -Check Game   (report: Saved/nv-check-Game.txt)
// ================================================================================================================
namespace
{
FString NvName(UNvGameReader& Reader, int64 Id)
{
    FNvRecord R; FString E;
    if (Id && Reader.ReadRecord(Id, R, E)) return R.EditorId.IsEmpty() ? R.Name : R.EditorId;
    return FString();
}
FString Id8(int64 Id) { return FString::Printf(TEXT("%08X"), uint32(Id)); }
FString Where(UNvGame& G, int64 Cell, const FVector& P)
{
    FNvRecord R; FString E; FString Title;
    if (Cell && G.Reader->ReadRecord(Cell, R, E)) Title = R.Name;
    return FString::Printf(TEXT("cell %s (%s '%s') pos X=%.1f Y=%.1f Z=%.1f"), *Id8(Cell), *NvName(*G.Reader, Cell), *Title, P.X, P.Y, P.Z);
}
void QuestLine(FString& R, UNvGame& G, const TCHAR* Edid)
{
    const int64 Q = G.FormByEditorId(TEXT("QUST"), Edid);
    if (!Q) { R += FString::Printf(TEXT("  %s: no such quest\n"), Edid); return; }
    const FQuestState& S = G.Script.Quest(Q);
    FString Obj; for (const TPair<int32, uint8>& O : S.Objectives) if (O.Value) Obj += FString::Printf(TEXT("%d%s%s "), O.Key, (O.Value & 1) ? TEXT("d") : TEXT(""), (O.Value & 2) ? TEXT("c") : TEXT(""));
    R += FString::Printf(TEXT("  %s %s: running %d, completed %d, stage %d, stages done %d, objectives (d=displayed c=completed) [%s]\n"), Edid, *Id8(Q), S.bRunning, S.bCompleted, S.CurrentStage, S.StagesDone.Num(), *Obj);
}
// what the run changed: filled by the OnRefChanged / OnMessage delegates
struct FChangeLog
{
    TMap<int64, bool> Enabled; TSet<int64> Moved, ItemsChanged, Dead, Deleted, Opened; TArray<FString> Messages, Says; int32 Quest = 0;
    void Reset() { Enabled.Reset(); Moved.Reset(); ItemsChanged.Reset(); Dead.Reset(); Deleted.Reset(); Opened.Reset(); Messages.Reset(); Says.Reset(); Quest = 0; }
};
}

static bool CheckGame(UNvGameReader& Reader, const FString& Params, FString& Report)
{
    FString R = TEXT("== Game check ==\n");
    const double T0 = FPlatformTime::Seconds();
    TStrongObjectPtr<UGameInstance> GI(NewObject<UGameInstance>());
    TStrongObjectPtr<UNvGame> GP(NewObject<UNvGame>(GI.Get()));
    UNvGame& G = *GP; G.Reader = &Reader;
    FChangeLog Log;
    G.OnRefChanged.AddLambda([&](int64 Id, ENvRefChange W)
    {
        switch (W)
        {
        case ENvRefChange::Enabled: Log.Enabled.Add(Id, G.IsEnabled(Id)); break;
        case ENvRefChange::Moved: Log.Moved.Add(Id); break;
        case ENvRefChange::Items: Log.ItemsChanged.Add(Id); break;
        case ENvRefChange::Dead: Log.Dead.Add(Id); break;
        case ENvRefChange::Deleted: Log.Deleted.Add(Id); break;
        case ENvRefChange::Open: Log.Opened.Add(Id); break;
        default: break;
        }
    });
    G.OnMessage.AddLambda([&](const FString& T, int64) { Log.Messages.Add(T); });
    G.OnSay.AddLambda([&](int64 Sp, int64 Info, const FString&) { Log.Says.Add(FString::Printf(TEXT("%s says INFO %s"), *Id8(Sp), *Id8(Info))); });
    G.OnQuestChanged.AddLambda([&](int64, int32) { ++Log.Quest; });

    FString Err;
    if (!G.StartNewGame(Err)) { Report = R + TEXT("StartNewGame failed: ") + Err + TEXT("\nGAME CHECK FAIL\n"); return false; }
    {
        // Execute the registered handlers rather than setting their expected fields directly.
        const int32 SavedRequest = G.PendingMenuRequest; const bool SavedUi = G.bUiBlocking; const FString SavedName = G.PlayerName;
        TSharedPtr<FProgram> P = MakeShared<FProgram>(); FInstance I; I.Init(P, NvPlayerRef);
        FRun Run; FCtx C(G.Script, Run, I, NvPlayerRef); bool bNameOk = true;
        for (uint16 Op : { uint16(0x11E1), uint16(0x10DC) })
        {
            G.PendingMenuRequest = 0; FCall Call; Call.Opcode = Op; Call.Cmd = FindCommand(Op); double Out = 0;
            bNameOk &= C.ExecCall(Call, Out) && G.PendingMenuRequest == 9;
        }
        G.bUiBlocking = true; NvFinishPlayerName(G, TEXT("Courier diagnostic"));
        bNameOk &= G.PlayerName == TEXT("Courier diagnostic");
        G.PendingMenuRequest = SavedRequest; G.bUiBlocking = SavedUi; G.PlayerName = SavedName;
        if (!bNameOk) G.RunLog.Error(TEXT("player-name request/completion check failed"));
        R += FString::Printf(TEXT("player-name handlers/completion %s: GetPlayerName and ShowNameMenu queue type 9; completion stores the result; viewport open/close must separately verify request consumption and input restoration; no quest stages forced by this check.\n"), bNameOk ? TEXT("PASS") : TEXT("FAIL"));
    }
    R += FString::Printf(TEXT("new game started in %.1fs\n"), FPlatformTime::Seconds() - T0);
    int32 Running = 0; TArray<FString> RunNames;
    for (const TPair<int64, TSharedPtr<FQuestState>>& P : G.Script.Quests) if (P.Value->bRunning) { ++Running; if (RunNames.Num() < 40) RunNames.Add(NvName(Reader, P.Key)); }
    R += FString::Printf(TEXT("quests known %d, running at start %d: %s%s\n"), G.Script.Quests.Num(), Running, *FString::Join(RunNames, TEXT(", ")), Running > 40 ? TEXT(" ...") : TEXT(""));
    R += FString::Printf(TEXT("game clock: hour %.3f, days passed %.4f, time scale %.1f\n"), G.GameHour, G.GameDaysPassed, G.TimeScale);
    { FNvRefState& P = G.Player(); R += FString::Printf(TEXT("player after start: %s (base %s %s, level %d, health %.0f, level from XP %d)\n"), *Where(G, P.Cell, P.Pos), *Id8(P.Base), *NvName(Reader, P.Base), P.Level, G.Av(NvPlayerRef, NvAv::Health), G.PlayerLevel()); }
    R += TEXT("start state of the opening quests:\n"); QuestLine(R, G, TEXT("VCG00")); QuestLine(R, G, TEXT("VCG01"));
    // the opening's result scripts, as text, so the report shows what the game does there
    {
        const int64 Q = G.FormByEditorId(TEXT("QUST"), TEXT("VCG00")); FNvRecord Rec; FString E;
        if (Q && Reader.ReadRecord(Q, Rec, E))
        {
            auto Names = [&](int64 F) { return NvName(Reader, F); };
            int32 Shown = 0;
            for (const TSharedPtr<FProgram>& P : ProgramsFromRecord(Reader, Rec)) if (!P->IsEmpty() && Shown++ < 6) R += FString::Printf(TEXT("  VCG00 script (stage %d, %d bytes):\n%s"), P->Stage, P->Bytes.Num(), *P->ToText(Names).Left(900));
        }
    }

    // who starts the opening quest VCG00? (the game's start is data driven: quest flags, then scripts that start quests)
    {
        const int64 Q0 = G.FormByEditorId(TEXT("QUST"), TEXT("VCG00")); FNvRecord Rec0; FString E0;
        if (Q0 && Reader.ReadRecord(Q0, Rec0, E0)) for (const FNvField& F : Rec0.Fields) if (F.Signature == TEXT("DATA")) { FString H; for (uint8 B : F.Bytes) H += FString::Printf(TEXT("%02X "), B); R += FString::Printf(TEXT("VCG00 QUST DATA bytes: %s(first byte = flags, bit 0 = start game enabled)\n"), *H); }
        int32 Hits = 0;
        for (const TCHAR* Sig : { TEXT("QUST"), TEXT("SCPT"), TEXT("INFO"), TEXT("TERM") })
            for (int64 Id : Reader.ListRecords(Sig))
            {
                if (Hits >= 14) break;
                FNvRecord Rec; FString E; if (!Reader.ReadRecord(Id, Rec, E)) continue;
                bool bAny = false; for (const FNvField& F : Rec.Fields) if (F.Signature == TEXT("SCTX")) { bAny = true; break; }
                if (!bAny) continue;
                for (const TSharedPtr<FProgram>& P : ProgramsFromRecord(Reader, Rec))
                    if (P->Source.Contains(TEXT("StartQuest VCG00")) || P->Source.Contains(TEXT("SetStage VCG00")) || P->Source.Contains(TEXT("startquest VCG00")))
                    { if (Hits++ < 14) R += FString::Printf(TEXT("  starts/stages VCG00: %s %s (%s) stage %d\n"), Sig, *Id8(Id), *Rec.EditorId, P->Stage); break; }
            }
    }
    // the loaded area: every reference of the player's cell (what the world code will hand over), so object scripts run
    auto LoadArea = [&]()
    {
        TSet<int64> Active; const int64 Cell = G.Player().Cell;
        if (Cell) for (int64 Id : G.CellRefs(Cell)) Active.Add(Id);
        G.SetActiveRefs(Active);
        return Active.Num();
    };
    const int32 AreaRefs = LoadArea();
    R += FString::Printf(TEXT("active area: %d references of the player's cell\n"), AreaRefs);

    auto Describe = [&](FString& En, FString& Dis, FString& Mv, FString& It)
    {
        for (const TPair<int64, bool>& P : Log.Enabled) (P.Value ? En : Dis) += FString::Printf(TEXT("%s(%s) "), *Id8(P.Key), *NvName(Reader, G.Ref(P.Key).Base));
        for (int64 M : Log.Moved) { FNvRefState& S = G.Ref(M); Mv += FString::Printf(TEXT("%s(%s)->cell %s %.0f,%.0f,%.0f "), *Id8(M), *NvName(Reader, S.Base), *Id8(S.Cell), S.Pos.X, S.Pos.Y, S.Pos.Z); }
        for (int64 I : Log.ItemsChanged) { FString Items; for (const TPair<int64, int32>& P : G.Ref(I).Items) Items += FString::Printf(TEXT("%s x%d "), *NvName(Reader, P.Key), P.Value); It += FString::Printf(TEXT("%s now [%s] "), *Id8(I), *Items.Left(120)); }
    };
    // ---- 60 simulated seconds
    int32 Frames = 0;
    for (; Frames < 1800; ++Frames) G.Advance(1.f / 30.f);
    R += FString::Printf(TEXT("\n== after %d frames (60 s): hour %.3f, days passed %.4f\n"), Frames, G.GameHour, G.GameDaysPassed);
    { FNvRefState& P = G.Player(); R += FString::Printf(TEXT("player: %s\n"), *Where(G, P.Cell, P.Pos)); }
    QuestLine(R, G, TEXT("VCG00")); QuestLine(R, G, TEXT("VCG01"));
    R += FString::Printf(TEXT("quest changes broadcast %d, messages %d, refs enabled/disabled %d, moved %d, item changes %d, deaths %d, deleted %d\n"), Log.Quest, Log.Messages.Num(), Log.Enabled.Num(), Log.Moved.Num(), Log.ItemsChanged.Num(), Log.Dead.Num(), Log.Deleted.Num());
    for (int32 I = 0; I < Log.Messages.Num() && I < 12; ++I) R += FString::Printf(TEXT("  message: %s\n"), *Log.Messages[I].Left(160).Replace(TEXT("\n"), TEXT(" | ")));
    {
        FString En, Dis, Mv, It; Describe(En, Dis, Mv, It);
        FString Dead; for (int64 D : Log.Dead) Dead += FString::Printf(TEXT("%s(%s dead=%d unconscious=%d) "), *Id8(D), *NvName(Reader, G.Ref(D).Base), G.Ref(D).bDead, G.Ref(D).bUnconscious);
        R += FString::Printf(TEXT("  enabled: %s\n  disabled: %s\n  moved: %s\n  inventories: %s\n  dead: %s\n  says: %s\n"), *En.Left(500), *Dis.Left(500), *Mv.Left(900), *It.Left(300), *Dead.Left(300), *FString::Join(Log.Says, TEXT(", ")));
    }

    // ---- force the opening along: every VCG01 stage in order, with what each one changed
    R += TEXT("\n== VCG01: stage scripts forced in order ==\n");
    const int64 V1 = G.FormByEditorId(TEXT("QUST"), TEXT("VCG01"));
    FNvRecord V1Rec; FString E1; TArray<int32> Stages;
    if (V1 && Reader.ReadRecord(V1, V1Rec, E1))
    {
        for (const FNvField& F : V1Rec.Fields) if (F.Signature == TEXT("INDX") && F.Bytes.Num() >= 2) { int16 S16 = 0; FMemory::Memcpy(&S16, F.Bytes.GetData(), 2); Stages.AddUnique(int32(S16)); }
        Stages.Sort();
    }
    if (V1) G.Script.Quest(V1).bRunning = true;
    R += FString::Printf(TEXT("active area before the forced run: %d references\n"), LoadArea());
    int32 StageRuns = 0, StagesEnabling = 0, StagesDisabling = 0, MovedTotal = 0, ItemsTotal = 0;
    for (int32 St : Stages)
    {
        if (!V1) break;
        Log.Reset();
        const int32 ErrN = G.RunLog.Errors.Num();
        G.SetQuestStage(V1, St); G.Advance(1.f / 30.f); LoadArea(); G.Advance(1.f / 30.f);
        ++StageRuns;
        FString En, Dis, Mv, It; Describe(En, Dis, Mv, It);
        StagesEnabling += En.Len() > 0; StagesDisabling += Dis.Len() > 0; MovedTotal += Log.Moved.Num(); ItemsTotal += Log.ItemsChanged.Num();
        for (const TSharedPtr<FProgram>& P : ProgramsFromRecord(Reader, V1Rec)) if (P->Stage == St && !P->IsEmpty()) R += FString::Printf(TEXT("    script: %s\n"), *P->ToText([&](int64 F) { return NvName(Reader, F); }).Left(500).Replace(TEXT("\n"), TEXT(" / ")));
        R += FString::Printf(TEXT("stage %3d: errors +%d | enabled [%s] disabled [%s] moved [%s] items [%s] messages %d says %d\n"), St, G.RunLog.Errors.Num() - ErrN, *En.Left(200), *Dis.Left(200), *Mv.Left(200), *It.Left(200), Log.Messages.Num(), Log.Says.Num());
        { const FNvRefState& D = G.Ref(0x00104C0F); R += FString::Printf(TEXT("           Doc Mitchell: package %s (%s) script packages %d, sit state %d in %s\n"), *Id8(D.CurrentPackage), *NvName(Reader, D.CurrentPackage), D.ScriptPackages.Num(), D.SitSleepState, *Id8(D.FurnitureRef)); }   // the opening's Doc (DocMitchellREF)
        for (int32 I = 0; I < Log.Messages.Num() && I < 2; ++I) R += FString::Printf(TEXT("           message: %s\n"), *Log.Messages[I].Left(120).Replace(TEXT("\n"), TEXT(" | ")));
        for (int32 I = ErrN; I < G.RunLog.Errors.Num() && I < ErrN + 2; ++I) R += FString::Printf(TEXT("           ERROR: %s\n"), *G.RunLog.Errors[I].Left(200));
    }
    QuestLine(R, G, TEXT("VCG01"));
    R += FString::Printf(TEXT("stage runs %d, stages that enabled refs %d, that disabled refs %d, refs moved %d, inventories changed %d\n"), StageRuns, StagesEnabling, StagesDisabling, MovedTotal, ItemsTotal);
    { FNvRefState& P = G.Player(); R += FString::Printf(TEXT("player now: %s, items carried %d kinds\n"), *Where(G, P.Cell, P.Pos), P.Items.Num()); }

    // ---- script errors, not-implemented commands
    R += FString::Printf(TEXT("\n== script runs: %d lines, %d commands run, %d commands skipped (no handler), %d errors, %d warnings ==\n"), G.RunLog.LinesRun, G.RunLog.CallsRun, G.RunLog.CallsSkipped, G.RunLog.Errors.Num(), G.RunLog.Warnings.Num());
    for (int32 I = 0; I < G.RunLog.Errors.Num() && I < 25; ++I) R += FString::Printf(TEXT("  error: %s\n"), *G.RunLog.Errors[I].Left(220));
    for (int32 I = 0; I < G.RunLog.Warnings.Num() && I < 8; ++I) R += FString::Printf(TEXT("  warning: %s\n"), *G.RunLog.Warnings[I].Left(200));
    {
        TArray<TPair<FString, int32>> NI; for (const TPair<FString, int32>& P : G.NotImplementedCount) NI.Add(P);
        NI.Sort([](const TPair<FString, int32>& A, const TPair<FString, int32>& B) { return A.Value > B.Value; });
        R += FString::Printf(TEXT("not implemented, reached (name x count), %d distinct:\n"), NI.Num());
        for (int32 I = 0; I < NI.Num() && I < 30; ++I) R += FString::Printf(TEXT("  %s x%d\n"), *NI[I].Key, NI[I].Value);
        TArray<TPair<FString, int32>> PA; for (const TPair<FString, int32>& P : G.PartialCount) PA.Add(P);
        PA.Sort([](const TPair<FString, int32>& A, const TPair<FString, int32>& B) { return A.Value > B.Value; });
        R += FString::Printf(TEXT("partial (state changed, real effect needs a missing system), reached, %d distinct:\n"), PA.Num());
        for (int32 I = 0; I < PA.Num() && I < 30; ++I) R += FString::Printf(TEXT("  %s x%d\n"), *PA[I].Key, PA[I].Value);
    }

    // ---- coverage: script commands (every command use in INFO PACK PERK QUST SCPT TERM REFR), condition functions
    // conversion check: the game's own rotation (NiMatrix3::FromEulerAnglesXYZ with the matrices as the game fills them) seen through NvToUE
    {
        const FTransform Z90 = NvToUE(FVector::ZeroVector, FVector(0, 0, PI / 2));       // z +90 degrees: north (+Y) turns to east (+X) (clockwise heading)
        const FVector North = NvPosToUE(FVector(0, 1, 0)), East = NvPosToUE(FVector(1, 0, 0));
        const FVector A = Z90.TransformVector(North);
        const FTransform X90 = NvToUE(FVector::ZeroVector, FVector(PI / 2, 0, 0));       // x +90 degrees, by the game's matrix: north (+Y) turns down (-Z)
        const FVector B = X90.TransformVector(North), Down = NvPosToUE(FVector(0, 0, -1));
        const FTransform Sc = NvToUE(FVector(100, 200, 300), FVector::ZeroVector, 2.f);
        const bool bA = A.Equals(East, 1e-3), bB = B.Equals(Down, 1e-3), bC = Sc.GetLocation().Equals(FVector(100 * NvUnitCm, -200 * NvUnitCm, 300 * NvUnitCm), 1e-3) && FMath::IsNearlyEqual(Sc.GetScale3D().X, 2.0);
        R += FString::Printf(TEXT("\n== NvToUE check ==\n  z +90 deg: north -> east %s;  x +90 deg: north -> down %s;  position (100,200,300) and scale %s\n"), bA ? TEXT("ok") : TEXT("WRONG"), bB ? TEXT("ok") : TEXT("WRONG"), bC ? TEXT("ok") : TEXT("WRONG"));
        if (!bA || !bB || !bC) G.RunLog.Error(TEXT("NvToUE check failed"));
    }

    R += TEXT("\n== coverage ==\n");
    // Three numbers per kind: FULL (everything the game's own executor / function does is done), PARTIAL (state changes, something is missing: AI, animation, menu, sky ...,
    // or the handler was not yet compared with the executor), NONE (no handler / no answer). A script command that is also a condition function takes its tier from the condition table.
    {
        TMap<uint16, int32> Uses; int64 Total = 0;
        for (const TCHAR* Sig : { TEXT("INFO"), TEXT("PACK"), TEXT("PERK"), TEXT("QUST"), TEXT("SCPT"), TEXT("TERM"), TEXT("REFR") })
            for (int64 Id : Reader.ListRecords(Sig))
            {
                FNvRecord Rec; FString E; if (!Reader.ReadRecord(Id, Rec, E)) continue;
                bool bAny = false; for (const FNvField& F : Rec.Fields) if (F.Signature == TEXT("SCHR")) { bAny = true; break; }
                if (!bAny) continue;
                for (const TSharedPtr<FProgram>& P : ProgramsFromRecord(Reader, Rec)) for (uint16 Op : P->UsedOpcodes) { Uses.FindOrAdd(Op)++; ++Total; }
            }
        int64 UFull = 0, UPart = 0, UNone = 0, UPartKnown = 0, UPartUnchecked = 0; int32 DFull = 0, DPart = 0, DNone = 0;
        TArray<TPair<int32, FString>> Missing, Unchecked;
        for (const TPair<uint16, int32>& U : Uses)
        {
            const FCommand* C = FindCommand(U.Key); const FString N = C ? C->Name : FString::Printf(TEXT("op%04X"), U.Key);
            FString Why; ENvTier T = NvCommandTier(U.Key, &Why);
            if (C && C->bCondition && HasHandler(U.Key))
                for (int32 I = 0; I < GNvCondFuncCount; ++I) if (N.Equals(GNvCondFuncs[I].Name, ESearchCase::IgnoreCase)) { FString W2; const ENvTier T2 = NvCondTier(GNvCondFuncs[I].Index, &W2); if (uint8(T2) > uint8(T)) { T = T2; Why = W2; } break; }   // the better of the command's own handler and the condition answer
            if (T == ENvTier::Full) { UFull += U.Value; ++DFull; }
            else if (T == ENvTier::Partial) { UPart += U.Value; ++DPart; if (Why.StartsWith(TEXT("handler names"))) UPartKnown += U.Value; else { UPartUnchecked += U.Value; Unchecked.Add(TPair<int32, FString>(U.Value, N)); } }
            else { UNone += U.Value; ++DNone; Missing.Add(TPair<int32, FString>(U.Value, N)); }
        }
        Missing.Sort([](const TPair<int32, FString>& A, const TPair<int32, FString>& B) { return A.Key > B.Key; });
        Unchecked.Sort([](const TPair<int32, FString>& A, const TPair<int32, FString>& B) { return A.Key > B.Key; });
        auto Pct = [Total](int64 V) { return Total ? 100.0 * V / Total : 0.0; };
        R += FString::Printf(TEXT("script command uses: %lld total\n  FULL    %lld = %.2f%%  (%d distinct commands)\n  PARTIAL %lld = %.2f%%  (%d distinct; %lld uses name what is missing, %lld uses have a handler not yet compared with the game's executor)\n  NONE    %lld = %.2f%%  (%d distinct, no handler)\n"),
            Total, UFull, Pct(UFull), DFull, UPart, Pct(UPart), DPart, UPartKnown, UPartUnchecked, UNone, Pct(UNone), DNone);
        R += TEXT("  uses with no handler (top 25): "); for (int32 I = 0; I < Missing.Num() && I < 25; ++I) R += FString::Printf(TEXT("%s x%d, "), *Missing[I].Value, Missing[I].Key); R += TEXT("\n");
        R += TEXT("  most-used PARTIAL handlers not yet compared with their executor (top 25): "); for (int32 I = 0; I < Unchecked.Num() && I < 25; ++I) R += FString::Printf(TEXT("%s x%d, "), *Unchecked[I].Value, Unchecked[I].Key); R += TEXT("\n");
    }
    {
        TMap<int32, int32> Uses; int64 Total = 0;
        for (const TCHAR* Sig : { TEXT("ALCH"), TEXT("CPTH"), TEXT("ENCH"), TEXT("IDLE"), TEXT("INFO"), TEXT("MESG"), TEXT("PACK"), TEXT("PERK"), TEXT("QUST"), TEXT("RCPE"), TEXT("SPEL"), TEXT("TERM") })
            for (int64 Id : Reader.ListRecords(Sig))
            {
                FNvRecord Rec; FString E; if (!Reader.ReadRecord(Id, Rec, E)) continue;
                bool bAny = false; for (const FNvField& F : Rec.Fields) if (F.Signature == TEXT("CTDA")) { bAny = true; break; }
                if (!bAny) continue;
                for (const FNvCondition& C : NvReadConditions(Reader, Rec)) { Uses.FindOrAdd(C.Function)++; ++Total; }
            }
        int64 UFull = 0, UPart = 0, UNone = 0; int32 DFull = 0, DPart = 0, DNone = 0; TArray<TPair<int32, FString>> No;
        for (const TPair<int32, int32>& U : Uses)
        {
            const FNvCondFuncInfo* F = NvFindCondFunc(U.Key); const FString N = F ? FString(F->Name) : FString();
            const ENvTier T = NvCondTier(U.Key);
            if (T == ENvTier::Full) { UFull += U.Value; ++DFull; } else if (T == ENvTier::Partial) { UPart += U.Value; ++DPart; } else { UNone += U.Value; ++DNone; No.Add(TPair<int32, FString>(U.Value, N)); }
        }
        No.Sort([](const TPair<int32, FString>& A, const TPair<int32, FString>& B) { return A.Key > B.Key; });
        auto Pct = [Total](int64 V) { return Total ? 100.0 * V / Total : 0.0; };
        R += FString::Printf(TEXT("condition uses: %lld total\n  FULL    %lld = %.2f%%  (%d distinct functions)\n  PARTIAL %lld = %.2f%%  (%d distinct: answered, not yet compared with the game's function body, or built from state that lacks AI / animation / perks)\n  NONE    %lld = %.2f%%  (%d distinct, no answer: the condition stays unknown)\n"),
            Total, UFull, Pct(UFull), DFull, UPart, Pct(UPart), DPart, UNone, Pct(UNone), DNone);
        R += TEXT("  uses with no answer (top 20): "); for (int32 I = 0; I < No.Num() && I < 20; ++I) R += FString::Printf(TEXT("%s x%d, "), *No[I].Value, No[I].Key); R += TEXT("\n");
    }

    // ---- SOURCES: every rule and number of this area with where it comes from ----
    R += TEXT("\n== SOURCES ==\n");
    R += TEXT("(code = the game's decompiled code at the address; exe data = a number or string read from the installed exe; file = the game's own files; doc = documentation, not confirmed in the game code)\n");
    static const TCHAR* const Src[] = {
        TEXT("1 game unit = 1.42875 cm | code: ImpactMixer_PlayCollisionSound 0x00837550"),
        TEXT("reference rotation = Rx*(Ry*Rz), column vectors, clockwise heading | code: TESObjectREFR_GetOrientation 0x0056fa00 -> NiMatrix3::FromEulerAnglesXYZ 0x00a59540, operator* 0x0043f8d0"),
        TEXT("player NPC_ record 0x7 | code: tesdatahandler.cpp default forms: GetFormByID(7), editor id Player"),
        TEXT("player reference 0x14 | file: no record 0x14 exists in FalloutNV.esm (engine made); doc: GECK wiki PlayerRef (not confirmed in the game code)"),
        TEXT("default GameHour 12.0, GameDaysPassed 1.0, TimeScale 30.0 | code: tesdatahandler.cpp default globals 0x38 / 0x39 / 0x3A"),
        TEXT("new game starts the quest named by ini sCharGenQuest (hex form id) with SetEnabled(true); default string 00014E85 | code: startmenu.cpp StartCharacterGeneration 0x007d32b0, TESQuest::SetEnabled 0x0060c9c0; exe data: 0x00c75ab9; file: Fallout_default.ini SCharGenQuest=00102037"),
        TEXT("start-game-enabled quests run | code: TESQuest::InitItem 0x0060cba0 / SetEnabled (QUST DATA flag bit 0); bActivateAllQuestScripts=0 in Fallout_default.ini"),
        TEXT("seconds per game hour divisor 3600 | exe data: DAT_01012640 (double) used by Calendar::Update 0x00867a40"),
        TEXT("days per month 31 28 31 30 31 30 31 31 30 31 30 31 | exe data: DAT_01188ecc via GetShortFromTable 0x004b10d0"),
        TEXT("calendar update (day / month / year roll, days-passed rebase after a jump of more than an hour) | code: Calendar::Update 0x00867a40"),
        TEXT("GetDayOfWeek = GameDaysPassed % 7 | code: Calendar::GetGameDayOfWeek 0x00867ef0"),
        TEXT("XLOC: lock data; loading it always locks (SetLocked(true)); flag bit 0 locked, bit 2 leveled; level byte | code: extradatalist.cpp ExtraDataList load case XLOC, LockExtraData::IsLocked 0x005021a0, GetLevel 0x00430a10; file: every XLOC in FalloutNV.esm has flag byte 0"),
        TEXT("GetLocked 0/1/2, GetLockLevel | code: Script_GetLockedConditionFunction 0x0059d010, Script_GetLockLevelConditionFunction 0x0059d100"),
        TEXT("GetOpenState 0 none, 1 open, 2 opening, 3 closed, 4 closing | code: BGSOpenCloseForm::GetOpenState 0x0047b250 (enum in include/BGSOpenCloseForm.h)"),
        TEXT("MoveToMarker: marker position + offset in world axes; marker z angle (player also x), others x=0 | code: Script_MoveToFunctionBase 0x005ccb20"),
        TEXT("SetStage / quest stages: stage must exist, starts the quest, current stage = max, done only once unless flag 0x08, entries run with their conditions, flag 1 completes, flag 2 fails | code: TESQuest::IsStageComplete 0x0060d510, TESQuestStage_SetDone 0x0060f4a0, QuestStage::MarkDone 0x0060fb60, SetCompleted 0x0060ca30, SetFailed 0x0060caf0"),
        TEXT("GetStage = the quest's current stage | code: TESQuest::GetStageMask 0x0060d700"),
        TEXT("ResetQuest: stages, entries, objectives, variables and completed/failed cleared; runs again only if it started enabled | code: TESQuest::ProcessEntries_0060d720"),
        TEXT("objective state 0 dormant / 1 displayed / 2 completed / 3 both; SetObjective* do nothing in a completed quest; displaying starts the quest and sets the active quest | code: Cmd_SetObjectiveDisplayed_Execute 0x005d7d30, Cmd_SetObjectiveCompleted_Execute 0x005d7c20, BGSQuestObjective::SetState 0x005ec5d0"),
        TEXT("SetEnemy / SetAlly: reaction ENEMY 1 / ALLY 2 / FRIEND 3 / NEUTRAL 0 | code: Cmd_SetEnemy_Execute 0x005c81f0, Script::SetAllyFunction 0x005c8120, include/TESFaction.h"),
        TEXT("script expression error stops the script for good; the stack must end with exactly one value; an if-jump is just `skip N lines` | code: ExpressionEvaluator::Eval 0x00593db0, ScriptRunner::ParseBlock 0x005e1550"),
        TEXT("GetRandomPercent = random number modulo 100 | code: Script_GetRandomPercentConditionFunction 0x005a0040 -> MersenneTwister::GetRandomUInt 0x00aa5230"),
        TEXT("quest script delay: added after a run only when [MAIN] fQuestScriptDelayTime >0; own positive QUST delay replaces interval | code: Script::Run 0x005ac1e0; g_011cac68 initializer args exe VA 0x01037400 name, VA 0x0101712c float 5"),
        TEXT("actor level with PC Level Mult: (ushort)(player level * (ACBS level / 1000)), then min / max clamp | code: TESActorBaseData::GetLevel 0x0047ded0"),
        TEXT("leveled lists: selection level, chance none, all-below range, use-all, count scaling | code: TESLeveledList::PopulateContainerWithLeveledItems 0x00487f70, SelectLeveledObject 0x00487d00"),
        TEXT("essential flag = ACBS flag 2; PC level mult = flag 0x80 | code: TESActorBaseData::SetEssential 0x005cd8f0, SetMatchesPCLevel 0x005d1070"),
        TEXT("XP for level, skill points per level (10 + floor(Int * 0.5), constant 0.5 = exe data 0x01011588) | code: GamePlayFormulas 0x00648b50 / 0x00648c10"),
        TEXT("GMST defaults | exe data: each row in NvRules.cpp carries the exe address of its default (printed below)"),
    };
    for (const TCHAR* L : Src) R += FString::Printf(TEXT("  - %s\n"), L);
    {
        TArray<TTuple<FString, double, uint32>> Rows; NvGmstDefaultRows(Rows);
        R += FString::Printf(TEXT("GMST default rows (%d): name = value @exe address\n"), Rows.Num());
        FString Line; for (const TTuple<FString, double, uint32>& Row : Rows) { Line += FString::Printf(TEXT("%s=%g@%08X  "), *Row.Get<0>(), Row.Get<1>(), Row.Get<2>()); if (Line.Len() > 150) { R += TEXT("  ") + Line + TEXT("\n"); Line.Reset(); } }
        if (!Line.IsEmpty()) R += TEXT("  ") + Line + TEXT("\n");
    }
    R += TEXT("UNPROVEN rows registered by this area:");
    { int32 N = 0; for (const FNvUnproven::FRow& Row : FNvUnproven::All()) if (Row.Area == TEXT("Game") || Row.Area == TEXT("Script") || Row.Area == TEXT("Cond") || Row.Area == TEXT("Rules")) { R += FString::Printf(TEXT("\n  [%s] %s -- %s"), *Row.Area, *Row.What, *Row.Searched); ++N; } R += FString::Printf(TEXT("\n  (%d rows)\n"), N); }

    const bool bPass = G.RunLog.Errors.Num() == 0;
    R += FString::Printf(TEXT("\nNV GAME %s  (%.1fs)\n"), bPass ? TEXT("PASS") : TEXT("FAIL"), FPlatformTime::Seconds() - T0);
    Report = R;
    return bPass;
}
static FNvCheck GGameCheck(TEXT("Game"), &CheckGame);

// ================================================================================================ trigger volumes
// A placed reference whose base is an activator (ACTI) and that has a primitive (XPRM) gets a Havok phantom of that shape on its collision layer
// (XTRI; 22 when the record has none). A box that is not rotated is an axis-aligned box phantom (it reports whatever overlaps its box, by
// bounding box); a rotated box or a sphere is a shape phantom (it reports what really touches the shape). The trap listener keeps a
// trigger entry for every body on layer 12, 22 or 24 and, each frame, asks the phantom what touches it. A reference that is new gets one queued
// "enter" event; one that was there before gets the OnTrigger flag every frame; one that is gone gets a queued "leave" event. ONE queued event
// is taken per frame and raises OnTriggerEnter / OnTriggerLeave and sets the trigger's action reference. The flags are read by the trigger's
// own script on its next run (Begin OnTrigger / OnTriggerEnter / OnTriggerLeave, with or without a reference parameter).
// src: testraplistener.cpp TrapListener::AddListener 0x0062db60 (layers 12 / 22 / 24), TESTrapListener_Update 0x0062de20,
//      TriggerEntry ProcessCollisionPairs 0x0062cc90, RegisterCollision 0x0062c9d0, CompactEntries 0x0062cb90, GetNewEvent 0x0062cb60;
//      TESObjectREFR_InitHavok 0x005768b0 (base form type 0x15 + primitive) -> TESObjectREFR_InitHavokForPrimitiveTrigger 0x0056d7e0 (the phantom;
//      staging/blk_00560000_o2_od_oy_noo2_variant.cpp); tesscriptfunctions.cpp OnTrigger 0x005cabd0 (flag
//      0x10000000), OnTriggerEnter 0x005cac40 (0x20000000), OnTriggerLeave 0x005cacb0 (0x40000000); tesscript.cpp Script_SetActionFlag 0x005ac750
static FNvUnproven U_Triggers(TEXT("Game"), TEXT("trigger volumes: parts left off"),
    TEXT("built: activator box / sphere primitives on layers 12, 22, 24 against the controller capsules of living actors and the player (0x0062cc90). OFF: (1) objects that are not actors (clutter, projectiles) and dead or knocked-out actors, whose ragdoll bodies the game also counts: their Havok bodies do not exist in the game state; (2) triggers whose volume is a model's own collision shape instead of a primitive; (3) the layer-pair table of bhkCollisionFilter (which layers a trigger layer touches) is exe data set up outside the decompile: every living actor counts; (4) the Havok shape radius and the broadphase / world tolerance are not added to the box or the capsule (not read); (5) TESTrapListener_ClearCurrentRefs 0x0062de90 (OnTriggerLeave for everybody when the trigger is removed) has no caller in the decompile: a trigger that leaves the loaded area just forgets who was inside; (6) the caller of TESTrapListener_Update is not in the decompile: triggers are not tested while a menu is open. Known difference: the game sets the flags and runs the script once top to bottom; here each event runs its own blocks, OnTrigger first"));

namespace
{
    struct FTrigBody { FNif::FBoundBox Bound; float Scale = 1.f; };
    // The actor base's skeleton BSBound and its scale (cached; files only). Null = no skeleton / no BSBound: such an actor has no controller shape here (U_ActorBody in NvActors.cpp).
    const FTrigBody* TrigBodyOf(UNvGame& G, int64 Base)
    {
        static TMap<int64, TSharedPtr<FTrigBody>> Cache;
        if (const TSharedPtr<FTrigBody>* F = Cache.Find(Base)) return F->Get();
        TSharedPtr<FTrigBody> Out; FNvLook L; FString E;
        if (G.Reader && NvBuildLook(*G.Reader, Base, nullptr, nullptr, L, E, 1, &G))
        {
            const TSharedPtr<const FNvSkeleton> Sk = NvLoadSkeleton(*G.Reader, L.Skeleton);
            if (Sk->Ok() && Sk->Bound.bValid) { Out = MakeShared<FTrigBody>(); Out->Bound = Sk->Bound; Out->Scale = L.Scale; }
        }
        return Cache.Add(Base, Out).Get();
    }
    // Shortest distance from the segment A-B to the box of half sizes Half round the origin (all in the box's own space). The distance from a point to a box is convex along a line: narrowed by thirds.
    double SegBoxDist(const FVector& A, const FVector& B, const FVector& Half)
    {
        auto D = [&](double T) { const FVector P = A + (B - A) * T; return FVector(FMath::Max(FMath::Abs(P.X) - Half.X, 0.0), FMath::Max(FMath::Abs(P.Y) - Half.Y, 0.0), FMath::Max(FMath::Abs(P.Z) - Half.Z, 0.0)).Size(); };
        double Lo = 0, Hi = 1;
        for (int32 I = 0; I < 60; ++I) { const double M1 = Lo + (Hi - Lo) / 3, M2 = Hi - (Hi - Lo) / 3; if (D(M1) <= D(M2)) Hi = M2; else Lo = M1; }
        return D((Lo + Hi) * 0.5);
    }
}

bool UNvGame::IsTrigger(int64 Id)
{
    const FNvRefState& S = Ref(Id);
    if (!S.bLoaded || S.BaseSig != TEXT("ACTI") || (S.PrimType != 1 && S.PrimType != 2)) return false;   // src: InitHavok 0x005768b0: primitive + base form type 0x15 (activator); 0x0056d7e0 makes a shape for types 1 and 2 only
    const int32 Layer = S.PrimLayer < 0 ? 0x16 : S.PrimLayer;                                             // src: 0x0056d7e0: uiLayer = pkLayer ? pkLayer->GetLayer() : 0x16
    return Layer == 12 || Layer == 22 || Layer == 24;                                                     // src: AddListener 0x0062db60
}

bool UNvGame::ActorInTrigger(int64 TriggerRef, int64 ActorRef)
{
    const FNvRefState& T = Ref(TriggerRef); const FNvRefState& A = Ref(ActorRef);
    if (!T.bLoaded || !A.bLoaded || !IsActorSig(A.BaseSig)) return false;
    if (!(A.Cell == T.Cell || (T.World && A.World == T.World))) return false;      // one Havok world per interior cell / per loaded exterior
    const FTrigBody* Body = TrigBodyOf(*this, A.Base);
    FNvCtlShape Shape;
    if (!Body || !NvControllerShape(Body->Bound, Body->Scale * A.Scale, Shape) || !Shape.Ok()) return false;
    const FTransform At = NvToUE(A.Pos, FVector(0, 0, A.Rot.Z), 1.f);                // the controller shape is built in actor space (NvControllerShape); an actor turns by its heading
    if (T.PrimType == 1 && T.Rot.IsZero())
    {   // src: 0x0056d7e0: layer != 0x17, type 1, rotation == identity -> an AABB phantom, min = position - extents, max = position + extents. It reports the bodies whose own bounding box overlaps it (0x0062cc90, phantom kind 0)
        for (const FNvCtlCapsule& K : Shape.Caps)
        {
            const FVector P0 = NvPosFromUE(At.TransformPosition(NvPosToUE(FVector(K.A)))), P1 = NvPosFromUE(At.TransformPosition(NvPosToUE(FVector(K.B))));
            const FVector Lo = P0.ComponentMin(P1) - FVector(K.Radius), Hi = P0.ComponentMax(P1) + FVector(K.Radius);   // the capsule's bounding box
            if (Lo.X <= T.Pos.X + T.PrimHalf.X && Hi.X >= T.Pos.X - T.PrimHalf.X && Lo.Y <= T.Pos.Y + T.PrimHalf.Y && Hi.Y >= T.Pos.Y - T.PrimHalf.Y && Lo.Z <= T.Pos.Z + T.PrimHalf.Z && Hi.Z >= T.Pos.Z - T.PrimHalf.Z) return true;
        }
        return false;
    }
    const FTransform Tt = NvToUE(T.Pos, T.Rot, 1.f);                                 // src: 0x0056d7e0: SetScale(1.0f); the shape phantom takes the reference's rotation and position, scale 1
    for (const FNvCtlCapsule& K : Shape.Caps)
    {   // phantom kind 1: what penetrates the shape
        const FVector P0 = Tt.InverseTransformPosition(At.TransformPosition(NvPosToUE(FVector(K.A)))) / NvUnitCm;   // capsule ends in the trigger's own space, game units (the Y mirror does not change distances)
        const FVector P1 = Tt.InverseTransformPosition(At.TransformPosition(NvPosToUE(FVector(K.B)))) / NvUnitCm;
        if (T.PrimType == 2) { if (FMath::PointDistToSegment(FVector::ZeroVector, P0, P1) <= T.PrimHalf.X + K.Radius) return true; }   // src: 0x0056d7e0 type 2: sphere of radius = the primitive's x
        else if (SegBoxDist(P0, P1, T.PrimHalf) <= K.Radius) return true;                                                              // src: 0x0056d7e0 type 1: box of the primitive's half sizes
    }
    return false;
}

void UNvGame::TickTriggers()
{
    for (auto It = TriggerStates.CreateIterator(); It; ++It) if (!ActiveRefs.Contains(It.Key())) It.RemoveCurrent();   // see U_Triggers (5)
    TArray<int64> Trig; for (int64 Id : ScriptedActive) if (IsTrigger(Id)) Trig.Add(Id);   // a trigger with no script has no event list to flag (Script_SetActionFlag 0x005ac750 returns false)
    if (!Trig.Num()) return;
    TArray<int64> Actors; for (int64 Id : ActiveRefs) if (IsActorSig(Ref(Id).BaseSig)) Actors.Add(Id);
    Actors.AddUnique(NvPlayerRef);
    auto Fire = [this](int64 T, int64 A, int32 Block, bool bSetAction)
    {
        if (bSetAction) Ref(T).ActionRef = A;                                        // src: 0x0062cc90: TESObjectREFR_SetActionRef only with the enter / leave event
        if (TriggerFired.Num() >= 256) TriggerFired.RemoveAt(0, 128);
        TriggerFired.Add({ T, A, Block });
        if (FParse::Param(FCommandLine::Get(), TEXT("NvTrace"))) UE_LOG(LogTemp, Display, TEXT("NV_TRIGGER %08X actor %08X block %d"), uint32(T), uint32(A), Block);
        RunBlock(T, Block, A, true);
    };
    for (int64 T : Trig)
    {
        const FNvRefState& S = Ref(T);
        if (S.bDeleted || !IsEnabled(T)) continue;                                   // src: 0x0062cc90: owner GetDisabled 0x00440da0 / IsDeleted 0x00440d80 -> nothing this frame
        TArray<int64> Stay; TPair<int64, int32> Ev(0, 0);
        {
            FTriggerState& St = TriggerStates.FindOrAdd(T);
            for (int64 A : Actors)
            {
                const FNvRefState& As = Ref(A);
                if (!As.bLoaded || As.bDeleted || As.bDead || !IsEnabled(A) || !ActorInTrigger(T, A)) continue;
                // src: RegisterCollision 0x0062c9d0: known + first time this frame -> true (OnTrigger); new -> queue state 1 (enter), false
                TPair<int64, bool>* E = St.Inside.FindByPredicate([A](const TPair<int64, bool>& P) { return P.Key == A; });
                if (E) { if (!E->Value) { E->Value = true; Stay.Add(A); } }
                else { St.Inside.Emplace(A, true); St.Queue.Emplace(A, 1); }
            }
            // src: CompactEntries 0x0062cb90: not seen this frame -> queue state 2 (leave) and drop; seen -> clear the mark
            for (int32 I = 0; I < St.Inside.Num();) { if (!St.Inside[I].Value) { St.Queue.Emplace(St.Inside[I].Key, 2); St.Inside.RemoveAt(I); } else { St.Inside[I].Value = false; ++I; } }
            if (St.Queue.Num()) { Ev = St.Queue[0]; St.Queue.RemoveAt(0); }           // src: GetNewEvent 0x0062cb60: one event per update, oldest first
        }
        for (int64 A : Stay) Fire(T, A, BlockOnTrigger, false);                      // flag 0x10000000
        if (Ev.Key && Ref(Ev.Key).bLoaded) Fire(T, Ev.Key, Ev.Value == 1 ? BlockOnTriggerEnter : BlockOnTriggerLeave, true);   // flags 0x20000000 / 0x40000000
    }
}

// ---- the Triggers check: every primitive reference of the game files; each trigger is walked into, stood in and left by the player.
static bool CheckTriggers(UNvGameReader& Reader, const FString&, FString& Report)
{
    const double T0 = FPlatformTime::Seconds();
    TStrongObjectPtr<UGameInstance> GI(NewObject<UGameInstance>()); TStrongObjectPtr<UNvGame> GP(NewObject<UNvGame>(GI.Get())); UNvGame& G = *GP; G.Reader = &Reader;
    FString Error, R = TEXT("NEW VEGAS TRIGGERS CHECK\nEvery placed reference with a primitive (XPRM) in the game files; the trigger ones are tested with the player.\n\n");
    if (!G.StartNewGame(Error)) { Report = R + Error; return false; }
    bool bOk = true;
    auto Line = [&](bool bPass, const FString& What) { R += FString::Printf(TEXT("  [%s] %s\n"), bPass ? TEXT("ok") : TEXT("FAIL"), *What); bOk &= bPass; };

    // 1. census
    TMap<FString, int32> Kinds; TArray<int64> Triggers; int32 Prims = 0;
    for (int64 Id : Reader.ListRecords(TEXT("REFR")))
    {
        FNvRecord Rec; FString E; if (!Reader.ReadRecord(Id, Rec, E)) continue;
        bool bPrim = false; for (const FNvField& F : Rec.Fields) if (F.Signature == TEXT("XPRM")) { bPrim = true; break; }
        if (!bPrim) continue;
        ++Prims;
        const FNvRefState& S = G.Ref(Id);
        ++Kinds.FindOrAdd(FString::Printf(TEXT("type %d layer %2d base %-4s %s"), S.PrimType, S.PrimLayer, *S.BaseSig, S.PrimType == 1 && S.BaseSig == TEXT("ACTI") ? (S.Rot.IsZero() ? TEXT("not rotated: box-overlap test") : TEXT("rotated: shape test")) : TEXT("")));
        if (G.IsTrigger(Id)) Triggers.Add(Id);
    }
    R += FString::Printf(TEXT("== 1. Census ==\n  %d references have a primitive; by type (1 box, 2 sphere, 3 flat box, 4 line), collision layer (-1 = none in the record) and base:\n"), Prims);
    Kinds.KeySort([](const FString& A, const FString& B) { return A < B; });
    for (const TPair<FString, int32>& K : Kinds) R += FString::Printf(TEXT("    %-62s %5d\n"), *K.Key, K.Value);
    int32 Scripted = 0, NEnter = 0, NStay = 0, NLeave = 0;
    for (int64 T : Triggers) if (G.Script.InstanceFor(T)) { ++Scripted; NEnter += G.HasBlock(T, BlockOnTriggerEnter); NStay += G.HasBlock(T, BlockOnTrigger); NLeave += G.HasBlock(T, BlockOnTriggerLeave); }
    R += FString::Printf(TEXT("  trigger references (activator base, type 1 / 2, layer 12 / 22 / 24; no layer in the record = 22): %d; with an object script: %d (OnTriggerEnter %d, OnTrigger %d, OnTriggerLeave %d)\n"), Triggers.Num(), Scripted, NEnter, NStay, NLeave);
    Line(Triggers.Num() > 0 && Scripted > 0, TEXT("the game files hold scripted trigger references"));

    // 2. worked run: the player walks into, stands in and leaves every scripted trigger; the trigger's own blocks run
    R += TEXT("\n== 2. Worked run: the player enters, stays in and leaves every scripted trigger ==\n");
    FVector Centre, HalfB; float Rad = 0, Height = 0;
    const bool bBody = NvActorBounds(Reader, NvPlayerBase, Centre, HalfB, Rad, Height);
    Line(bBody, FString::Printf(TEXT("the player's controller capsule: radius %.2f, height %.2f units (NvControllerShape)"), Rad, Height));
    int32 Good = 0, BadGeom = 0, BadOrder = 0, Blocks = 0, ParentOff = 0, Revived = 0, Tested = 0, SelfOff = 0; FString Bad; const int32 Errors0 = G.RunLog.Errors.Num();
    for (int64 T : Triggers)
    {
        if (!G.Script.InstanceFor(T)) continue;
        const FNvRefState S = G.Ref(T);
        G.ClearTriggers(); G.SetActiveRefs(TSet<int64>{ T });
        if (!G.IsEnabled(T)) G.SetEnabled(T, true);                                  // the check's own move: a trigger that starts disabled is switched on to be tested
        if (!G.IsEnabled(T)) { ++ParentOff; continue; }                              // still off: its enable parent is off
        auto Revive = [&]() { FNvRefState& P = G.Player(); if (P.bDead || P.bDisabled) { ++Revived; P.bDead = false; P.bDisabled = false; P.ValueDamage.Reset(); } G.CancelPending(NvPlayerRef); };   // the check's own move: a trigger's script killed or disabled the player
        Revive();
        const FTransform Tt = NvToUE(S.Pos, S.Rot, 1.f);
        auto Place = [&](const FVector& Local)                                       // the player's capsule centre at a point given in the trigger's own space (game units)
        {
            const FVector W = NvPosFromUE(Tt.TransformPosition(FVector(Local.X, -Local.Y, Local.Z) * NvUnitCm));
            G.SetPos(NvPlayerRef, S.Cell, S.World, W - FVector(Centre.X, Centre.Y, Height * 0.5), FVector::ZeroVector);
        };
        // geometry: just inside and just outside the +x face (box) or the surface (sphere). The capsule's nearest point is its side (radius) for a level box; a tilted one moves the end caps: skipped then
        const bool bLevel = FMath::IsNearlyZero(S.Rot.X, 1e-4) && FMath::IsNearlyZero(S.Rot.Y, 1e-4);
        bool bGeom = true;
        if (bLevel)
        {
            const double Edge = S.PrimHalf.X + Rad;
            Place(FVector(Edge - 0.5, 0, 0)); bGeom &= G.ActorInTrigger(T, NvPlayerRef);
            Place(FVector(Edge + 0.5, 0, 0)); bGeom &= !G.ActorInTrigger(T, NvPlayerRef);
        }
        auto Last = [&](int32 Block) { for (const FNvTriggerFired& F : G.TriggerFired) if (F.Trigger == T && F.Actor == NvPlayerRef && F.Block == Block) return true; return false; };
        Place(FVector::ZeroVector); G.TriggerFired.Reset(); G.TickTriggers();
        ++Tested;
        int32 Step = 0;
        bool bOrder = Last(BlockOnTriggerEnter) && !Last(BlockOnTrigger) && G.Ref(T).ActionRef == NvPlayerRef; if (!bOrder && !Step) Step = 1;
        if (bOrder && (!G.IsEnabled(T) || G.Ref(T).bDeleted)) { ++SelfOff; ++Good; continue; }   // its own OnTriggerEnter switched the trigger off: nothing more can fire (0x0062cc90 returns for a disabled owner)
        Revive(); Place(FVector::ZeroVector); G.TriggerFired.Reset(); G.TickTriggers();   // a script may have moved the player: put it back
        bOrder &= Last(BlockOnTrigger) && !Last(BlockOnTriggerEnter); if (!bOrder && !Step) Step = 2;
        if (bOrder && (!G.IsEnabled(T) || G.Ref(T).bDeleted)) { ++SelfOff; ++Good; continue; }
        Revive(); G.SetPos(NvPlayerRef, S.Cell, S.World, S.Pos + FVector(0, 0, 1.0e6), FVector::ZeroVector); G.TriggerFired.Reset(); G.TickTriggers();
        bOrder &= Last(BlockOnTriggerLeave) && !Last(BlockOnTrigger); if (!bOrder && !Step) Step = 3;
        G.TriggerFired.Reset(); G.TickTriggers(); bOrder &= G.TriggerFired.Num() == 0; if (!bOrder && !Step) Step = 4;
        Blocks += G.HasBlock(T, BlockOnTriggerEnter) + G.HasBlock(T, BlockOnTrigger) + G.HasBlock(T, BlockOnTriggerLeave);
        if (bGeom && bOrder) ++Good; else { BadGeom += !bGeom; BadOrder += !bOrder; if (Bad.Len() < 600) Bad += FString::Printf(TEXT("%08X(%s%s step %d) "), uint32(T), bGeom ? TEXT("") : TEXT("geometry "), bOrder ? TEXT("") : TEXT("order"), Step); }
    }
    Line(Good == Tested && Tested > 0, FString::Printf(TEXT("%d of %d scripted triggers: inside / outside test right at the face, then enter (action ref = player), stay, leave, nothing: in that order (%d geometry, %d order wrong) %s"), Good, Tested, BadGeom, BadOrder, *Bad));
    R += FString::Printf(TEXT("  not tested: %d whose enable parent is off. %d switched themselves off in their own block (the run stops there, as in the game). The check put the player back %d times after a trigger's own script killed or disabled it\n"), ParentOff, SelfOff, Revived);
    R += FString::Printf(TEXT("  their own script blocks ran (%d blocks exist); script VM errors raised by those runs: %d (script engine coverage, not a trigger fault)\n"), Blocks, G.RunLog.Errors.Num() - Errors0);

    // 3. an NPC in a trigger, and one event per frame
    R += TEXT("\n== 3. An NPC, and the one-event-per-frame rule (Doc Mitchell's house) ==\n");
    {
        if (!G.StartNewGame(Error)) { Report = R + Error; return false; }
        const int64 Doc = 0x00104C0F, ChairTrig = G.FormByEditorId(TEXT("REFR"), TEXT("VCG01DocMitchellChairTriggerREF"));
        G.ClearTriggers(); G.SetActiveRefs(TSet<int64>{ Doc, ChairTrig });
        const FNvRefState Tr = G.Ref(ChairTrig);
        Line(G.IsTrigger(ChairTrig), FString::Printf(TEXT("VCG01DocMitchellChairTriggerREF %08X is a trigger: type %d, layer %d, half sizes %s"), uint32(ChairTrig), Tr.PrimType, Tr.PrimLayer, *Tr.PrimHalf.ToString()));
        G.SetPos(NvPlayerRef, Tr.Cell, Tr.World, Tr.Pos - FVector(0, 0, Height * 0.5), FVector::ZeroVector);
        G.SetPos(Doc, Tr.Cell, Tr.World, Tr.Pos - FVector(0, 0, Height * 0.5), FVector::ZeroVector);
        G.TriggerFired.Reset(); G.TickTriggers(); const int32 N1 = G.TriggerFired.Num(); const int64 First = N1 ? G.TriggerFired[0].Actor : 0;
        G.TickTriggers(); const int32 N2 = G.TriggerFired.Num();
        bool bSecond = false, bStay = false; for (int32 I = N1; I < N2; ++I) { const FNvTriggerFired& F = G.TriggerFired[I]; bSecond |= F.Block == BlockOnTriggerEnter && F.Actor != First; bStay |= F.Block == BlockOnTrigger; }
        Line(N1 == 1 && G.TriggerFired[0].Block == BlockOnTriggerEnter, FString::Printf(TEXT("two actors step in on the same frame: frame 1 raises ONE OnTriggerEnter (%08X)"), uint32(First)));
        Line(bSecond && bStay, TEXT("frame 2 raises the second actor's OnTriggerEnter and OnTrigger for those already known"));
        G.Ref(Doc).bDead = true; G.SetPos(NvPlayerRef, Tr.Cell, Tr.World, Tr.Pos + FVector(0, 0, 1.0e6), FVector::ZeroVector);
        G.TriggerFired.Reset(); G.TickTriggers(); G.TickTriggers();
        int32 Leaves = 0; for (const FNvTriggerFired& F : G.TriggerFired) Leaves += F.Block == BlockOnTriggerLeave;
        Line(Leaves == 2, TEXT("a dead actor is not counted (U_Triggers 1) and the player walked out: two OnTriggerLeave, one per frame"));
    }
    R += TEXT("\nUNPROVEN: "); for (const FNvUnproven::FRow& Row : FNvUnproven::All()) if (Row.What.StartsWith(TEXT("trigger volumes"))) R += Row.Searched;
    R += FString::Printf(TEXT("\n\nNEW VEGAS CHECK Triggers %s  (%.1fs)\n"), bOk ? TEXT("PASS") : TEXT("FAIL"), FPlatformTime::Seconds() - T0);
    Report = R;
    return bOk;
}
static FNvCheck GTriggersCheck(TEXT("Triggers"), &CheckTriggers);

// ---- the Save check: a new game is changed, saved to a temp file, a second new game loads it and must equal the first. Writes only Saved/nv-check-save.nvsave (deleted).
// Run: Check-Reader.ps1 -Check Save   (report: Saved/nv-check-Save.txt)
static bool CheckSave(UNvGameReader& Reader, const FString&, FString& Report)
{
    bool bOk = true;
    auto Line = [&](bool b, const FString& T) { Report += FString::Printf(TEXT("%s  %s\n"), b ? TEXT("PASS") : TEXT("FAIL"), *T); bOk &= b; };
    TStrongObjectPtr<UGameInstance> GI(NewObject<UGameInstance>()); TStrongObjectPtr<UNvGame> GP(NewObject<UNvGame>(GI.Get())); UNvGame& G = *GP; G.Reader = &Reader;
    FString E; if (!G.StartNewGame(E)) { Report = E; return false; }
    for (int32 I = 0; I < 30; ++I) G.Advance(1.f / 30.f);
    FNvRefState& P = G.Player();
    const int64 Item = Reader.ListRecords(TEXT("MISC")).Num() ? Reader.ListRecords(TEXT("MISC"))[0] : 0;
    G.AddItem(NvPlayerRef, Item, 7); G.PlayerName = TEXT("Check"); P.Pos += FVector(123, 45, 6); G.PlayMs = 3723000.0;
    int64 Quest = 0; int32 Stage = 0;
    for (const TPair<int64, TSharedPtr<NvScr::FQuestState>>& Q : G.Script.Quests) if (Q.Value->bRunning) { Quest = Q.Key; Stage = Q.Value->CurrentStage; break; }
    const int64 Glob = G.Script.Globals.Num() ? G.Script.Globals.CreateConstIterator()->Key : 0;
    if (Glob) G.Script.SetGlobal(Glob, 42.0);
    const FString Path = FPaths::ProjectSavedDir() / TEXT("nv-check-save.nvsave");
    FNvSaveHeader H; H.Number = 5; H.PlayerName = G.PlayerName; H.Location = TEXT("Doc Mitchell's house"); H.PlayMs = G.PlayMs;
    Line(G.SaveGame(Path, H, E), FString::Printf(TEXT("SaveGame writes %s (%lld bytes) %s"), *Path, IFileManager::Get().FileSize(*Path), *E));
    FNvSaveHeader H2; Line(NvReadSaveHeader(Path, H2) && H2.Number == 5 && H2.Location == H.Location && H2.PlayMs == H.PlayMs, TEXT("the header reads back alone (number, location, play time)"));
    const FVector Pos = P.Pos; const int32 Count = G.ItemCount(NvPlayerRef, Item); const int32 NRefs = G.Script.Quests.Num(); const double Played = G.PlayMs;   // what SaveGame wrote (it brings the play time up to date first)
    FString Err2; G.StartNewGame(Err2);                                  // a fresh game, then the load
    Line(G.LoadGame(Path, E), TEXT("LoadGame reads it back ") + E);
    FNvRefState& P2 = G.Player();
    Line(P2.Pos.Equals(Pos, 0.01) && G.ItemCount(NvPlayerRef, Item) == Count && G.PlayerName == TEXT("Check") && G.PlayMs == Played && Played >= 3723000.0,
        FString::Printf(TEXT("the player's place, %d of item %08llX, name and play time come back"), Count, Item));
    bool bF = false;
    Line((!Quest || G.Script.Quest(Quest).CurrentStage == Stage) && (!Glob || G.Script.GetGlobal(Glob, bF) == 42.0) && G.Script.Quests.Num() == NRefs,
        FString::Printf(TEXT("quest %08llX stage %d and global %08llX = 42 come back"), Quest, Stage, Glob));
    FNvSaveHeader Bad; Line(!NvReadSaveHeader(FPaths::ProjectSavedDir() / TEXT("nv-check-StartMenu.txt"), Bad), TEXT("a file that is not a save is refused"));
    IFileManager::Get().Delete(*Path);
    return bOk;
}
static FNvCheck GSaveCheck(TEXT("Save"), &CheckSave);

// ---- the Combat check: the combat state only (groups, in-combat flags, stop, death), on the first loaded NPC of a new game against the player. No fighting is run.
// Run: Check-Reader.ps1 -Check Combat   (report: Saved/nv-check-Combat.txt)
static bool CheckCombat(UNvGameReader& Reader, const FString&, FString& Report)
{
    bool bOk = true;
    auto Line = [&](bool b, const FString& T) { Report += FString::Printf(TEXT("%s  %s\n"), b ? TEXT("PASS") : TEXT("FAIL"), *T); bOk &= b; };
    TStrongObjectPtr<UGameInstance> GI(NewObject<UGameInstance>()); TStrongObjectPtr<UNvGame> GP(NewObject<UNvGame>(GI.Get())); UNvGame& G = *GP; G.Reader = &Reader;
    FString E; if (!G.StartNewGame(E)) { Report = E; return false; }
    for (int32 I = 0; I < 30; ++I) G.Advance(1.f / 30.f);
    int64 A = 0;
    for (const int64 R : G.GetActiveRefs()) if (R != NvPlayerRef) { const FNvRefState& Rs = G.Ref(R); if (Rs.bLoaded && !Rs.bDead && !Rs.bDisabled && IsActorSig(Rs.BaseSig)) { A = R; break; } }
    if (!A) A = 0x00104C0F;   // Doc Mitchell (the checks' NPC: NvPackages.cpp)
    if (!A) { Report += TEXT("no loaded NPC in the new game\n"); return false; }
    FNvRefState& S = G.Ref(A); double V = 0;
    Report += FString::Printf(TEXT("actor %08llX %s; can attack the player: %d\n"), A, *NvName(Reader, S.Base), NvCombat::CanAttack(G, A, NvPlayerRef) ? 1 : 0);
    Line(!S.bInCombat && !G.bPlayerInCombat && G.CombatGroups.Num() == 0, TEXT("a new game has nobody in combat"));
    {   // planner data, no target yet
        NvCombat::FWorldState W; NvCombat::UpdateWorldState(G, A, W);
        Line(W.V[NvCombat::WsTargetLost] == 1 && !W.Unknown[NvCombat::WsTargetLost] && W.Known(NvCombat::WsExecutionFlags, 18) && W.IsTrue(NvCombat::WsExecutionFlags, 18),
            TEXT("planner world state with no target: TARGET_LOST = 1, EXECUTION_FLAGS bit 18 (TARGET_NO_MELEE) set (UpdateWorldState 0x009aa4e0)"));
        int32 Wants[16] = {}; for (const NvCombat::FListPair& P : NvCombat::GoalPairs) if (P.List == NvCombat::LWant) ++Wants[P.Owner];
        bool bOneWant = true; for (const int32 N : Wants) bOneWant &= N == 1;
        Line(bOneWant && UE_ARRAY_COUNT(NvCombat::Goals) == 16 && UE_ARRAY_COUNT(NvCombat::Actions) == 27 && NvCombat::Actions[7].Cost == 2.f && NvCombat::Actions[9].Cost == 0.f,
            TEXT("planner tables: 16 goals with one Want pair each, 27 actions, ATTACK_MELEE table cost 2, MOVE 0 (exe 0x011a4280)"));
    }
    const bool bStarted = NvCombat::TryStart(G, A, NvPlayerRef, true); NvCombat::Tick(G, 1.f / 30.f);
    Line(bStarted && S.bInCombat && S.CombatGroup && S.CombatTarget == NvPlayerRef && NvCombat::IsTargetOf(G, A, NvPlayerRef) && G.CombatGroups.Num() == 1,
        TEXT("start combat: the actor is in a new group, the player is its target (CombatManager_AddCombatant 0x00992110)\n") + NvCombat::Describe(G));
    Line(NvCombat::CountAgainst(G, NvPlayerRef) == 1 && G.bPlayerInCombat && NvGameAnswer(G, TEXT("IsInCombat"), NvPlayerRef, 0, 0, V) && V == 1.0,
        TEXT("the player is in combat: one actor's group targets it (PlayerCharacter_UpdatePlayerCombat 0x009444d0), IsInCombat on the player = 1"));
    Line(NvGameAnswer(G, TEXT("IsCombatTarget"), A, NvPlayerRef, 0, V) && V == 1.0 && NvGameAnswer(G, TEXT("IsInCombat"), A, 0, 0, V) && V == 1.0, TEXT("IsCombatTarget (actor, player) = 1 and IsInCombat (actor) = 1"));
    {   // planner data: the actor fighting the player
        NvCombat::FWorldState W; NvCombat::UpdateWorldState(G, A, W);
        TArray<int32> Pass; Report += NvCombat::DescribePlannerData(G, A, &Pass, nullptr);
        const bool bWeaponOk = W.Unknown[NvCombat::WsWeaponTypeEquipped] ? W.V[NvCombat::WsWeaponTypeEquipped] == 7 : W.V[NvCombat::WsWeaponTypeEquipped] == 6;
        Line(W.V[NvCombat::WsTargetDead] == 0 && !W.Unknown[NvCombat::WsTargetDead] && bWeaponOk && W.V[NvCombat::WsCount + 2] == W.V[NvCombat::WsWeaponTypeEquipped]
            && W.Unknown[NvCombat::WsTargetLost] == ~0u, TEXT("planner world state against the player: TARGET_DEAD 0, weapon type NONE (no weapon) or 7, the weapon variable = it, TARGET_LOST unknown (needs detection)"));
        Line(Pass == TArray<int32>({ 13, 14, 15 }), TEXT("goal tests with the unread keys as zero: FlushTarget, KillTarget, HideFromTarget pass (CombatGoal::vf00 0x009843b0); all three read the unknown TARGET_LOST"));
        // the planner search (run 2)
        NvCombat::FPlan P; const bool bPlan = NvCombat::CreatePlan(W, P);
        Report += FString::Printf(TEXT("plan with the unread keys as zero: %s\n"), bPlan ? *NvCombat::DescribePlan(P) : TEXT("none"));
        Line(!bPlan, TEXT("planner search with the unread keys as zero: no plan (draw / switch weapon check HAS_WEAPON_TYPE and every move checks EXECUTION_FLAGS bit 17 CAN_MOVE, both unknown here)"));
        NvCombat::FWorldState T = W;   // what the unported combat state could say: the actor can move and has the hand-to-hand weapon type
        T.V[NvCombat::WsExecutionFlags] |= 1 << 17; T.V[NvCombat::WsHasWeaponType] |= 1 << 6;
        NvCombat::FPlan Pt; const bool bPlanT = NvCombat::CreatePlan(T, Pt);
        Report += FString::Printf(TEXT("plan with CAN_MOVE and HAS_WEAPON_TYPE NONE set by hand: %s\n"), bPlanT ? *NvCombat::DescribePlan(Pt) : TEXT("none"));
        Line(bPlanT && Pt.Goal == 14 && Pt.Actions == TArray<int32>({ 8, 9, 14 }) && Pt.Targets == TArray<int32>({ 1, 1, 6 }) && Pt.Cost == 3.f && Pt.bUnknown,
            TEXT("planner search, test state (can move, hand to hand): KillTarget = ATTACK_HAND_TO_HAND <- MOVE to NEAR_TARGET <- DRAW_WEAPON, cost 2 + 0 + 1 (table costs; FlushTarget failed first: no grenade)"));
    }
    Line(!NvCombat::TryStart(G, A, NvPlayerRef, true) && G.CombatGroups.Num() == 1, TEXT("a second start on the same target does nothing (already a target of the group)"));
    S.bForceStopCombat = true;                                  // what the StopCombat command sets (CombatController_ForceStopCombat 0x005c1ae0)
    Line(S.bInCombat, TEXT("StopCombat's force-stop byte alone leaves the actor in combat until its next combat update"));
    NvCombat::Tick(G, 1.f / 30.f);
    Line(!S.bInCombat && !S.CombatGroup && !S.CombatTarget && G.CombatGroups.Num() == 0 && !G.bPlayerInCombat, TEXT("the next combat update ends it: no group left, the player is out of combat"));
    NvCombat::TryStart(G, A, NvPlayerRef, true); G.Kill(A, NvPlayerRef); NvCombat::Tick(G, 1.f / 30.f);
    Line(S.bDead && !S.bInCombat && G.CombatGroups.Num() == 0 && !G.bPlayerInCombat, TEXT("a killed actor leaves its group; the player is out of combat"));
    return bOk;
}
static FNvCheck GCombatCheck(TEXT("Combat"), &CheckCombat);
