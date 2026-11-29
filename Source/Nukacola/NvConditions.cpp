// NvConditions.cpp - New Vegas conditions: CTDA decode, evaluator with the game's AND/OR grouping, function handlers, and the "Cond" check.
// Ported from the FNV decompile (fnv_decomp). Function numbers and names come from the exe's script command
// table (see NvConditionsTable.cpp). Record layouts (NPC_, CREA, RACE, CLAS, GLOB, FLST, REPU) follow xEdit's wbDefinitionsFNV.pas
// (TES5Edit, Mozilla Public License 2.0, github.com/TES5Edit/TES5Edit).
#include "NvConditions.h"
#include "NvRules.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

struct FNvCondCache { TMap<int64, TSharedPtr<FNvRecord>> Recs; };

// ---------------------------------------------------------------- table helpers
const FNvCondFuncInfo* NvFindCondFunc(int32 Index)
{
    static TMap<int32, const FNvCondFuncInfo*> Map;
    if (Map.Num() == 0) for (int32 i = 0; i < GNvCondFuncCount; ++i) Map.Add(GNvCondFuncs[i].Index, &GNvCondFuncs[i]);
    const FNvCondFuncInfo* const* P = Map.Find(Index);
    return P ? *P : nullptr;
}

bool NvIsFormParam(ENvParam P) { return P >= ENvParam::Form; }

FString FNvCondition::Name() const
{
    const FNvCondFuncInfo* F = NvFindCondFunc(Function);
    return F ? FString(F->Name) : FString::Printf(TEXT("Function#%d"), Function);
}

static uint32 U32(const uint8* P) { uint32 V; FMemory::Memcpy(&V, P, 4); return V; }
static uint16 U16(const uint8* P) { uint16 V; FMemory::Memcpy(&V, P, 2); return V; }
static float F32(const uint8* P) { float V; FMemory::Memcpy(&V, P, 4); return V; }

// ---------------------------------------------------------------- decode
// TESConditionItem::Load @fnv 0x00681950: 0x1C bytes; flag bit 2 means "run on target", bit 8 "run on reference" (older records).
bool NvDecodeCtda(UNvGameReader& Reader, const FNvRecord& Record, const TArray<uint8>& B, FNvCondition& C, FString& Error)
{
    C = FNvCondition();
    if (B.Num() < 20) { Error = FString::Printf(TEXT("CTDA size %d is below 20"), B.Num()); return false; }
    C.ByteSize = B.Num();
    C.RawType = B[0];
    const int32 Op = (C.RawType & 0xe0) >> 5;                    // GetComparisonCondition @fnv 0x005ec060
    if (Op > 5) { Error = FString::Printf(TEXT("comparison operator %d is not 0..5"), Op); return false; }
    C.Op = (ENvCmp)Op;
    C.bOr = (C.RawType & 1) != 0;                                // IsFlagSet @fnv 0x005ec040
    C.bUseGlobal = (C.RawType & 4) != 0;                         // @fnv 0x006814e0
    if (C.bUseGlobal) C.GlobalId = Reader.ResolveReference(Record, U32(&B[4]));
    else C.Value = F32(&B[4]);
    C.Function = U16(&B[8]);
    C.Param1Raw = U32(&B[12]);
    C.Param2Raw = U32(&B[16]);
    if (B.Num() >= 24) { C.RunOnRaw = U32(&B[20]); C.RunOn = C.RunOnRaw <= 4 ? (ENvRunOn)C.RunOnRaw : ENvRunOn::Subject; }
    if (B.Num() >= 28) C.RefId = Reader.ResolveReference(Record, U32(&B[24]));
    if (C.RawType & 2) C.RunOn = ENvRunOn::Target;               // legacy flag moved to the run-on field
    if (C.RawType & 8) C.RunOn = ENvRunOn::Reference;
    if (const FNvCondFuncInfo* F = NvFindCondFunc(C.Function))
    {
        if (NvIsFormParam(F->P1) && C.Param1Raw) C.Param1Id = Reader.ResolveReference(Record, C.Param1Raw);
        if (NvIsFormParam(F->P2) && C.Param2Raw) C.Param2Id = Reader.ResolveReference(Record, C.Param2Raw);
    }
    return true;
}

TArray<FNvCondition> NvReadConditions(UNvGameReader& Reader, const FNvRecord& Record, TArray<FString>* Errors)
{
    TArray<FNvCondition> Out;
    for (const FNvField& F : Record.Fields)
    {
        if (F.Signature != TEXT("CTDA")) continue;
        FNvCondition C; FString Err;
        if (NvDecodeCtda(Reader, Record, F.Bytes, C, Err)) Out.Add(C);
        else if (Errors) Errors->Add(FString::Printf(TEXT("%08X %s: %s"), (uint32)Record.FormId, *Record.Signature, *Err));
    }
    return Out;
}

// ---------------------------------------------------------------- record access for handlers
namespace
{
const FNvRecord* RecOf(FNvCondContext& Ctx, int64 Id)
{
    if (Id <= 0 || !Ctx.Reader) return nullptr;
    if (!Ctx.Cache) Ctx.Cache = MakeShared<FNvCondCache>();
    if (TSharedPtr<FNvRecord>* P = Ctx.Cache->Recs.Find(Id)) return P->Get();
    TSharedPtr<FNvRecord> R = MakeShared<FNvRecord>();
    FString Err;
    if (!Ctx.Reader->ReadRecord(Id, *R, Err)) R.Reset();
    Ctx.Cache->Recs.Add(Id, R);
    return R.Get();
}

const FNvField* Fld(const FNvRecord& R, const TCHAR* Sig, int32 Nth = 0)
{
    for (const FNvField& F : R.Fields) if (F.Signature == Sig && Nth-- == 0) return &F;
    return nullptr;
}

bool IsRefSig(const FString& S)
{
    return S == TEXT("REFR") || S == TEXT("ACHR") || S == TEXT("ACRE") || S == TEXT("PGRE") || S == TEXT("PMIS") || S == TEXT("PBEA") || S == TEXT("PFLA");
}
bool IsActorBaseSig(const FString& S) { return S == TEXT("NPC_") || S == TEXT("CREA"); }

int64 FormAt(FNvCondContext& Ctx, const FNvRecord& R, const FNvField* F, int32 Off = 0)
{
    return (F && F->Bytes.Num() >= Off + 4 && Ctx.Reader) ? Ctx.Reader->ResolveReference(R, U32(&F->Bytes[Off])) : 0;
}

// The base object of a reference (NAME), or the id itself when it already is a base form.
int64 BaseOf(FNvCondContext& Ctx, int64 Id)
{
    if (Id == Ctx.PlayerRef) return Ctx.PlayerBase;
    const FNvRecord* R = RecOf(Ctx, Id);
    if (!R) return 0;
    if (IsRefSig(R->Signature)) return FormAt(Ctx, *R, Fld(*R, TEXT("NAME")));
    return Id;
}

bool IsActorId(FNvCondContext& Ctx, int64 Id)
{
    if (Id == Ctx.PlayerRef) return true;
    const FNvRecord* R = RecOf(Ctx, Id);
    return R && (R->Signature == TEXT("ACHR") || R->Signature == TEXT("ACRE") || IsActorBaseSig(R->Signature));
}

// Follow an actor's template for the parts a template flag hands over (xEdit template flags: 0x1 traits, 0x2 stats, 0x4 factions).
// False when the chain ends in a leveled list or a missing form: the real answer is decided at runtime.
bool ActorWith(FNvCondContext& Ctx, int64 BaseId, uint16 Mask, const FNvRecord*& Out)
{
    for (int32 Depth = 0; Depth < 8; ++Depth)
    {
        const FNvRecord* R = RecOf(Ctx, BaseId);
        if (!R || !IsActorBaseSig(R->Signature)) return false;
        const FNvField* Acbs = Fld(*R, TEXT("ACBS"));
        const uint16 TFlags = (Acbs && Acbs->Bytes.Num() >= 24) ? U16(&Acbs->Bytes[22]) : 0;
        const FNvField* Tplt = Fld(*R, TEXT("TPLT"));
        if ((TFlags & Mask) && Tplt)
        {
            const int64 T = FormAt(Ctx, *R, Tplt);
            const FNvRecord* TR = RecOf(Ctx, T);
            if (!TR || !IsActorBaseSig(TR->Signature)) return false;
            BaseId = T;
            continue;
        }
        Out = R;
        return true;
    }
    return false;
}

uint32 ActorFlags(const FNvRecord& R)
{
    const FNvField* A = Fld(R, TEXT("ACBS"));
    return (A && A->Bytes.Num() >= 4) ? U32(&A->Bytes[0]) : 0;
}

// FLST entries (LNAM), resolved.
TArray<int64> ListEntries(FNvCondContext& Ctx, int64 ListId)
{
    TArray<int64> Out;
    const FNvRecord* R = RecOf(Ctx, ListId);
    if (!R || R->Signature != TEXT("FLST")) return Out;
    for (const FNvField& F : R->Fields) if (F.Signature == TEXT("LNAM") && F.Bytes.Num() >= 4) Out.Add(FormAt(Ctx, *R, &F));
    return Out;
}

// Factions of an actor from its record: rank, or -1 (xEdit: SNAM = faction formid + rank int8 + 3 unused).
int32 RecordFactionRank(FNvCondContext& Ctx, int64 BaseId, int64 Faction, bool& bOk)
{
    bOk = false;
    const FNvRecord* R = nullptr;
    if (!ActorWith(Ctx, BaseId, 0x4, R)) return -1;
    bOk = true;
    for (const FNvField& F : R->Fields)
        if (F.Signature == TEXT("SNAM") && F.Bytes.Num() >= 5 && FormAt(Ctx, *R, &F) == Faction) return (int8)F.Bytes[4];
    return -1;
}

// ---------------------------------------------------------------- evaluation context of one condition
struct FEval
{
    FNvCondContext& Ctx;
    const FNvCondition& C;
    int64 Ref = 0;      // pTarget in the decompile: the reference the function runs on
    int64 Other = 0;    // pSubject: the other party
    uint32 P1Raw = 0, P2Raw = 0;
    int64 P1 = 0, P2 = 0;   // form parameters (P1 defaults to Other for reference parameters)

    bool Q(ENvQ Kind, int64 Who, int64 A, int64 B, double& Out) const
    {
        if (!Ctx.Lookup) return false;
        FNvCondQuery Q; Q.Kind = Kind; Q.Who = Who; Q.A = A; Q.B = B; Q.Func = C.Function;
        return Ctx.Lookup(Q, Out);
    }
    const FNvRecord* Rec(int64 Id) const { return RecOf(Ctx, Id); }
    int64 Base(int64 Id) const { return BaseOf(Ctx, Id); }
};

using FHandler = bool (*)(FEval& E, double& Out);

// ---- record-data handlers --------------------------------------------------------------------------------

// Reads the NPC_ base of the run-on reference for the trait functions. 0 and false when it is not an NPC_.
bool NpcTraits(FEval& E, int64 RefId, const FNvRecord*& Npc, bool& bNotNpc)
{
    bNotNpc = false;
    const int64 B = E.Base(RefId);
    const FNvRecord* BR = E.Rec(B);
    if (!BR || BR->Signature != TEXT("NPC_")) { bNotNpc = true; return true; }
    return ActorWith(E.Ctx, B, 0x1, Npc);
}

// port: 0x0059f7b0 Script_GetIsIDConditionFunction part: the parameter must be a bound object; the reference's base, or for a leveled actor its
// original base (ExtraDataList_GetLevCreaOriginalBase = the record's own NAME, which BaseOf reads), equals it. The one-entry cache does not change the answer.
// Left out: a reference made at run time (PlaceAtMe) has no record, so BaseOf gives 0 and the answer is 0 (the game would use its base).
bool H_GetIsID(FEval& E, double& Out) { Out = (E.P1 && E.Ref && E.Base(E.Ref) == E.P1) ? 1.0 : 0.0; return true; }

// port: 0x0059f240 Script_GetIsRaceConditionFunction full: an NPC_ reference (form type 42) and a RACE parameter (type 12): its race is that race.
// port: 0x0059f750 Cmd_GetPCIsRace_Eval full: the same on the player. The player's race is the live one (RaceSexMenu writes the player's TESNPC).
bool HRace(FEval& E, int64 RefId, int64 Race, double& Out)
{
    Out = 0; const FNvRecord* N = nullptr; bool bNot = false;
    double Live = 0;
    if (RefId && RefId == E.Ctx.PlayerRef && E.Q(ENvQ::PlayerLook, RefId, 1, 0, Live)) { const FNvRecord* RR = E.Rec(Race); Out = (Race && RR && RR->Signature == TEXT("RACE") && int64(Live) == Race) ? 1.0 : 0.0; return true; }
    if (!NpcTraits(E, RefId, N, bNot)) return false;
    if (bNot || !Race) return true;
    Out = (FormAt(E.Ctx, *N, Fld(*N, TEXT("RNAM"))) == Race) ? 1.0 : 0.0;
    return true;
}
bool H_GetIsRace(FEval& E, double& Out) { return HRace(E, E.Ref, E.P1, Out); }
bool H_GetPCIsRace(FEval& E, double& Out) { return HRace(E, E.Ctx.PlayerRef, E.P1, Out); }  // @fnv 0x0059f750

// @fnv 0x0059f180 GetIsClass
bool HClass(FEval& E, int64 RefId, int64 Class, double& Out)
{
    Out = 0; const FNvRecord* N = nullptr; bool bNot = false;
    if (!NpcTraits(E, RefId, N, bNot)) return false;
    if (bNot || !Class) return true;
    Out = (FormAt(E.Ctx, *N, Fld(*N, TEXT("CNAM"))) == Class) ? 1.0 : 0.0;
    return true;
}
bool H_GetIsClass(FEval& E, double& Out) { return HClass(E, E.Ref, E.P1, Out); }
bool H_GetPCIsClass(FEval& E, double& Out) { return HClass(E, E.Ctx.PlayerRef, E.P1, Out); }  // @fnv 0x0059f730

// port: 0x0059f3c0 Script_GetIsSexConditionFunction full: an NPC_ reference (form type 0x2a) whose sex (ACBS flags bit 0 = female) is the parameter.
// port: 0x0059f770 Script::GetPCIsSexConditionFunction full: the same on the player, whose sex is the live one (RaceSexMenu writes the player's TESNPC).
bool HSex(FEval& E, int64 RefId, int32 Sex, double& Out)
{
    Out = 0; const FNvRecord* N = nullptr; bool bNot = false;
    double Live = 0;
    if (RefId && RefId == E.Ctx.PlayerRef && E.Q(ENvQ::PlayerLook, RefId, 0, 0, Live)) { Out = (int32(Live) == Sex) ? 1.0 : 0.0; return true; }
    if (!NpcTraits(E, RefId, N, bNot)) return false;
    if (bNot) return true;
    Out = (((ActorFlags(*N) & 1) ? 1 : 0) == Sex) ? 1.0 : 0.0;
    return true;
}
bool H_GetIsSex(FEval& E, double& Out) { return HSex(E, E.Ref, (int32)E.P1Raw, Out); }
bool H_GetPCIsSex(FEval& E, double& Out) { return HSex(E, E.Ctx.PlayerRef, (int32)E.P1Raw, Out); }  // @fnv 0x0059f770

// @fnv 0x0059d540 SameRace, @fnv 0x0059d610 SameSex (the other actor is parameter 1, or the other party)
// The race (Kind 1) or sex (Kind 0) of an NPC_ reference; the player's is the live look (RaceSexMenu writes the player's TESNPC). False = not known here.
static bool NpcTrait(FEval& E, int64 RefId, int32 Kind, int64& Value, bool& bNot)
{
    double Live = 0; bNot = false;
    if (RefId && RefId == E.Ctx.PlayerRef && E.Q(ENvQ::PlayerLook, RefId, Kind, 0, Live)) { Value = int64(Live); return true; }
    const FNvRecord* N = nullptr;
    if (!NpcTraits(E, RefId, N, bNot)) return false;
    if (!bNot) Value = Kind ? FormAt(E.Ctx, *N, Fld(*N, TEXT("RNAM"))) : int64(ActorFlags(*N) & 1);
    return true;
}
bool H_SameRace(FEval& E, double& Out)
{
    Out = 0; int64 A = 0, B = 0; bool bA = false, bB = false;
    if (!NpcTrait(E, E.Ref, 1, A, bA) || !NpcTrait(E, E.P1, 1, B, bB)) return false;
    if (bA || bB) return true;
    Out = A == B ? 1.0 : 0.0;
    return true;
}
bool H_SameSex(FEval& E, double& Out)
{
    Out = 0; int64 A = 0, B = 0; bool bA = false, bB = false;
    if (!NpcTrait(E, E.Ref, 0, A, bA) || !NpcTrait(E, E.P1, 0, B, bB)) return false;
    if (bA || bB) return true;
    Out = A == B ? 1.0 : 0.0;
    return true;
}
bool H_SameRaceAsPC(FEval& E, double& Out) { E.P1 = E.Ctx.PlayerRef; return H_SameRace(E, Out); }  // @fnv 0x0059d3c0
bool H_SameSexAsPC(FEval& E, double& Out) { E.P1 = E.Ctx.PlayerRef; return H_SameSex(E, Out); }    // @fnv 0x0059d3e0

// @fnv 0x0059ecc0 GetIsCreature: the base form is a CREA
bool H_GetIsCreature(FEval& E, double& Out)
{
    const FNvRecord* B = E.Rec(E.Base(E.Ref));
    Out = (B && B->Signature == TEXT("CREA")) ? 1.0 : 0.0;
    return true;
}
// @fnv 0x0059f300 GetIsCreatureType (CREA DATA byte 0)
bool H_GetIsCreatureType(FEval& E, double& Out)
{
    Out = 0;
    const FNvRecord* B = E.Rec(E.Base(E.Ref));
    if (!B || B->Signature != TEXT("CREA")) return true;
    const FNvField* D = Fld(*B, TEXT("DATA"));
    if (D && D->Bytes.Num() >= 1) Out = (D->Bytes[0] == (uint8)E.P1Raw) ? 1.0 : 0.0;
    return true;
}
// port: 0x0059f450 Script_GetIsVoiceTypeConditionFunction full: no reference -> 0; NPC_ (0x2a) / CREA (0x2b): the actor base data's voice type
// (VTCK, through the template's traits like the other trait functions), TACT (0x16): its voice (VNAM), any other base: none; 1 when that equals the
// parameter, also when both are none. The one-entry cache (DAT_011cab18 / 011cab14) does not change the answer.
bool H_GetIsVoiceType(FEval& E, double& Out)
{
    Out = 0;
    if (!E.Ref) return true;
    const int64 BId = E.Base(E.Ref);
    const FNvRecord* B = E.Rec(BId);
    int64 Voice = 0;
    if (B && (B->Signature == TEXT("NPC_") || B->Signature == TEXT("CREA")))
    {
        const FNvRecord* N = nullptr;
        if (!ActorWith(E.Ctx, BId, 0x1, N)) return false;
        Voice = FormAt(E.Ctx, *N, Fld(*N, TEXT("VTCK")));
    }
    else if (B && B->Signature == TEXT("TACT")) Voice = FormAt(E.Ctx, *B, Fld(*B, TEXT("VNAM")));
    Out = (Voice == E.P1) ? 1.0 : 0.0;                                                  // src: if (pcompvoice == apParam1)
    return true;
}
// @fnv 0x0059f540 GetIsPlayableRace (RACE DATA flags at byte 32, bit 0)
bool H_GetIsPlayableRace(FEval& E, double& Out)
{
    Out = 0; const FNvRecord* N = nullptr; bool bNot = false;
    if (!NpcTraits(E, E.Ref, N, bNot)) return false;
    if (bNot) return true;
    const FNvRecord* Race = E.Rec(FormAt(E.Ctx, *N, Fld(*N, TEXT("RNAM"))));
    const FNvField* D = Race ? Fld(*Race, TEXT("DATA")) : nullptr;
    if (D && D->Bytes.Num() >= 36) Out = (U32(&D->Bytes[32]) & 1) ? 1.0 : 0.0;
    return true;
}
// port: 0x0059fbb0 Cmd_GetIsReference_Eval full: the parameter counts only when its form type is 0x3a..0x40 (REFR ACHR ACRE PMIS PGRE PBEA PFLA)
// or 0x69 (PCBE); the player reference is an ACHR (no record of its own here); 1 when it is the run-on reference.
bool H_GetIsReference(FEval& E, double& Out)
{
    const FNvRecord* P = E.Rec(E.P1);
    const bool bRefType = (P && (IsRefSig(P->Signature) || P->Signature == TEXT("PCBE"))) || E.P1 == E.Ctx.PlayerRef;
    Out = (E.P1 && E.Ref && E.P1 == E.Ref && bRefType) ? 1.0 : 0.0;
    return true;
}
// @fnv 0x005a39d0 IsActor
bool H_IsActor(FEval& E, double& Out) { Out = IsActorId(E.Ctx, E.Ref) ? 1.0 : 0.0; return true; }
// @fnv 0x005a3980 IsEssential (ACBS flags bit 1)
bool H_IsEssential(FEval& E, double& Out)
{
    Out = 0;
    if (!IsActorId(E.Ctx, E.Ref)) return true;
    const FNvRecord* B = E.Rec(E.Base(E.Ref));
    if (B && IsActorBaseSig(B->Signature)) Out = (ActorFlags(*B) & 2) ? 1.0 : 0.0;
    return true;
}
// @fnv 0x005a10b0 IsGuard (the NPC's class flag "Guard": CLAS DATA flags at byte 16, bit 1)
bool H_IsGuard(FEval& E, double& Out)
{
    Out = 0; const FNvRecord* N = nullptr; bool bNot = false;
    if (!NpcTraits(E, E.Ref, N, bNot)) return false;
    if (bNot) return true;
    const FNvRecord* Cls = E.Rec(FormAt(E.Ctx, *N, Fld(*N, TEXT("CNAM"))));
    const FNvField* D = Cls ? Fld(*Cls, TEXT("DATA")) : nullptr;
    if (D && D->Bytes.Num() >= 20) Out = (U32(&D->Bytes[16]) & 2) ? 1.0 : 0.0;
    return true;
}
// port: 0x0059f890 Script_IsInListConditionFunction part: a reference and a list; its leveled original base, else its base (BaseOf: the record's NAME),
// is in the list: the record's entries or a form a script added (IncludeForm puts it in the same list). Left out: a run-time reference has no record (base 0).
bool H_IsInList(FEval& E, double& Out)
{
    Out = 0;
    if (!E.Ref || !E.P1) return true;
    const int64 B = E.Base(E.Ref);
    if (!B) return true;
    for (int64 Id : ListEntries(E.Ctx, E.P1)) if (Id == B) { Out = 1.0; return true; }
    double Added = 0;
    if (E.Q(ENvQ::ListAdded, 0, E.P1, B, Added) && Added != 0) Out = 1.0;
    return true;
}
// @fnv 0x005a4410 GetIsObjectType: form type number of the base object (position in decompile ENUM_FORM_ID)
bool H_GetIsObjectType(FEval& E, double& Out)
{
    Out = 0;
    const FNvRecord* B = E.Rec(E.Base(E.Ref));
    if (!B) return true;
    for (int32 i = 0; i < 121; ++i) if (B->Signature == GNvFormTypeNames[i] && i == (int32)E.P1Raw) { Out = 1.0; break; }
    return true;
}

// Factions: GetInFaction @fnv 0x0059f630, GetFactionRank @fnv 0x0059fc50, GetFactionRankDifference @fnv 0x0059e510,
// SameFaction @fnv 0x0059d400. A live answer wins; else the record's own SNAM list.
bool FactionRank(FEval& E, int64 Actor, int64 Faction, int32& Rank)
{
    double V;
    if (E.Q(ENvQ::FactionRank, Actor, Faction, 0, V)) { Rank = (int32)V; return true; }
    bool bOk = false;
    Rank = RecordFactionRank(E.Ctx, E.Base(Actor), Faction, bOk);
    return bOk;
}
// port: 0x0059f630 Script_GetInFactionConditionFunction full (record side: an actor, a member when its rank is not -1)
bool H_GetInFaction(FEval& E, double& Out)
{
    Out = 0; int32 R = -1;
    if (!IsActorId(E.Ctx, E.Ref)) return true;
    if (!FactionRank(E, E.Ref, E.P1, R)) return false;
    Out = (E.P1 && R != -1) ? 1.0 : 0.0;
    return true;
}
bool H_GetPCInFaction(FEval& E, double& Out) { E.Ref = E.Ctx.PlayerRef; return H_GetInFaction(E, Out); }  // @fnv 0x0059f790
bool H_GetFactionRank(FEval& E, double& Out)
{
    Out = -1; int32 R = -1;
    if (!IsActorId(E.Ctx, E.Ref)) return true;
    if (!FactionRank(E, E.Ref, E.P1, R)) return false;
    if (E.P1) Out = R;
    return true;
}
bool H_GetFactionRankDifference(FEval& E, double& Out)
{
    Out = 0;
    if (!IsActorId(E.Ctx, E.Ref) || !E.P2 || !E.P1) return true;
    int32 A = -1, B = -1;
    if (!FactionRank(E, E.Ref, E.P1, A) || !FactionRank(E, E.P2, E.P1, B)) return false;
    if (A != -1 && B != -1) Out = A - B;
    return true;
}
bool H_SameFaction(FEval& E, double& Out)
{
    Out = 0;
    if (!IsActorId(E.Ctx, E.Ref) || !E.P1) return true;
    const FNvRecord* R = nullptr;
    if (!ActorWith(E.Ctx, E.Base(E.Ref), 0x4, R)) return false;
    for (const FNvField& F : R->Fields)
    {
        if (F.Signature != TEXT("SNAM") || F.Bytes.Num() < 5) continue;
        int32 Rank = -1;
        if (!FactionRank(E, E.P1, FormAt(E.Ctx, *R, &F), Rank)) return false;
        if (Rank != -1) { Out = 1.0; break; }
    }
    return true;
}
bool H_SameFactionAsPC(FEval& E, double& Out) { E.P1 = E.Ctx.PlayerRef; return H_SameFaction(E, Out); }  // @fnv 0x0059d3a0

// ---- value-lookup handlers -------------------------------------------------------------------------------
// Attribute fallback from the NPC_ record (xEdit: NPC_ DATA = int32 base health + 7 attribute bytes; CREA DATA attributes at byte 10).
bool RecordAttribute(FEval& E, int64 Actor, int32 Av, double& Out)
{
    if (!NvAvIsAttribute(Av)) return false;
    const FNvRecord* R = nullptr;
    if (!ActorWith(E.Ctx, E.Base(Actor), 0x2, R)) return false;
    const FNvField* D = Fld(*R, TEXT("DATA"));
    const int32 Off = (R->Signature == TEXT("NPC_") ? 4 : 10) + (Av - NvAv::Strength);
    if (!D || D->Bytes.Num() <= Off) return false;
    Out = D->Bytes[Off];
    return true;
}

// @fnv 0x0059c4f0 GetActorValue: the live value
bool H_GetActorValue(FEval& E, double& Out)
{
    Out = 0;
    if (!IsActorId(E.Ctx, E.Ref)) return true;
    return E.Q(ENvQ::ActorValue, E.Ref, (int32)E.P1Raw, 0, Out);
}
// @fnv 0x0059c5d0 GetBaseActorValue, @fnv 0x0059c680 GetPermanentActorValue
// port: 0x0059c5d0 Script_GetBaseActorValueConditionFunction full: an actor, its base value
// port: 0x0059c680 Script_GetPermanentActorValueConditionFunction part: an actor; a disabled actor reads its base form's owner (the query side,
// NvConditionsWorld.cpp). Left out: as GetActorValue, a SetActorValue on the reference also shows in that base here.
bool BaseOrPerm(FEval& E, ENvQ Kind, double& Out)
{
    Out = 0;
    if (!IsActorId(E.Ctx, E.Ref)) return true;
    if (E.Q(Kind, E.Ref, (int32)E.P1Raw, 0, Out)) return true;
    return RecordAttribute(E, E.Ref, (int32)E.P1Raw, Out);
}
bool H_GetBaseActorValue(FEval& E, double& Out) { return BaseOrPerm(E, ENvQ::BaseActorValue, Out); }
bool H_GetPermanentActorValue(FEval& E, double& Out) { return BaseOrPerm(E, ENvQ::PermanentActorValue, Out); }
// port: 0x005a00c0 Script_GetLevelConditionFunction full: an actor's level (live; with no live answer the record's fixed level, unknown for a level that follows the player)
bool H_GetLevel(FEval& E, double& Out)
{
    Out = 0;
    if (!IsActorId(E.Ctx, E.Ref)) return true;
    if (E.Q(ENvQ::Level, E.Ref, 0, 0, Out)) return true;
    const FNvRecord* R = nullptr;
    if (!ActorWith(E.Ctx, E.Base(E.Ref), 0x2, R)) return false;
    const FNvField* A = Fld(*R, TEXT("ACBS"));
    if (!A || A->Bytes.Num() < 10 || (ActorFlags(*R) & 0x80)) return false;   // bit 7 = level follows the player
    Out = U16(&A->Bytes[8]);
    return true;
}
bool H_GetHealthPercentage(FEval& E, double& Out) { Out = 0; return !IsActorId(E.Ctx, E.Ref) || E.Q(ENvQ::HealthPercent, E.Ref, 0, 0, Out); }  // @fnv 0x0059c7e0
bool H_GetFatiguePercentage(FEval& E, double& Out) { Out = 0; return !IsActorId(E.Ctx, E.Ref) || E.Q(ENvQ::FatiguePercent, E.Ref, 0, 0, Out); } // @fnv 0x0059c760

// port: 0x0059d8e0 Script_GetItemCountConditionFunction full: 0 unless the reference has a container (TESObjectREFR_HasContainer: its base is an NPC_ /
// CREA / CONT; a leveled actor's base list resolves to one); a bound object: its count; a form list (0x55): the sum over its bound-object entries, the
// script-added ones included (UNvGame::ItemCount sums a list that way; a nested list counts 0).
bool H_GetItemCount(FEval& E, double& Out)
{
    Out = 0;
    if (!E.Ref || !E.P1) return true;
    if (E.Ref != E.Ctx.PlayerRef)
    {
        const FNvRecord* B = E.Rec(E.Base(E.Ref));
        const FString S = B ? B->Signature : FString();
        if (B && S != TEXT("NPC_") && S != TEXT("CREA") && S != TEXT("CONT") && S != TEXT("LVLN") && S != TEXT("LVLC")) return true;   // src: "Calling Reference is not a Container Object"
    }
    return E.Q(ENvQ::ItemCount, E.Ref, E.P1, 0, Out);
}
// @fnv 0x0059da90 GetEquipped (a list: any entry equipped)
bool H_GetEquipped(FEval& E, double& Out)
{   // the list walk (script-added entries included) is the live answer's (NvConditionsWorld.cpp ENvQ::Equipped)
    Out = 0;
    if (!IsActorId(E.Ctx, E.Ref) || !E.P1) return true;
    return E.Q(ENvQ::Equipped, E.Ref, E.P1, 0, Out);
}

// Plain "ask the game" functions: result = the game's answer, no record fallback.
#define NV_QUERY_HANDLER(Name, Kind, WhoExpr, AExpr, BExpr) \
    bool Name(FEval& E, double& Out) { Out = 0; return E.Q(Kind, WhoExpr, AExpr, BExpr, Out); }
NV_QUERY_HANDLER(H_GetQuestRunning, ENvQ::QuestRunning, E.Ref, E.P1, 0)                    // @fnv 0x0059e320
NV_QUERY_HANDLER(H_GetStage, ENvQ::QuestStage, E.Ref, E.P1, 0)                             // @fnv 0x0059e420
NV_QUERY_HANDLER(H_GetStageDone, ENvQ::StageDone, E.Ref, E.P1, (int64)E.P2Raw)            // @fnv 0x0059e490
NV_QUERY_HANDLER(H_GetQuestCompleted, ENvQ::QuestCompleted, E.Ref, E.P1, 0)                // @fnv 0x0059e390
NV_QUERY_HANDLER(H_GetQuestVariable, ENvQ::QuestVariable, E.Ref, E.P1, (int64)E.P2Raw)     // @fnv 0x0059e1a0
NV_QUERY_HANDLER(H_GetScriptVariable, ENvQ::ScriptVariable, E.Ref, E.P1, (int64)E.P2Raw)   // @fnv 0x0059e1a0
NV_QUERY_HANDLER(H_GetObjectiveCompleted, ENvQ::ObjectiveCompleted, E.Ref, E.P1, (int64)E.P2Raw) // @fnv 0x005a5d30
NV_QUERY_HANDLER(H_GetObjectiveDisplayed, ENvQ::ObjectiveDisplayed, E.Ref, E.P1, (int64)E.P2Raw) // @fnv 0x005a5de0
NV_QUERY_HANDLER(H_GetCurrentTime, ENvQ::GameTime, 0, 0, 0)                                // @fnv 0x0059c8e0
NV_QUERY_HANDLER(H_GetDayOfWeek, ENvQ::DayOfWeek, 0, 0, 0)                                 // @fnv 0x005a1d80
NV_QUERY_HANDLER(H_GetPCMiscStat, ENvQ::PCMiscStat, 0, (int64)E.P1Raw, 0)                  // @fnv 0x005a3310
// port: 0x005a5e90 Script_IsPlayerTagSkillConditionFunction full: the subject must be an actor (any actor); the value must be a skill (32..45) that is
// a tag skill of the player's class (the tag skills picked at the start)
bool H_IsPlayerTagSkill(FEval& E, double& Out)
{
    Out = 0; if (!IsActorId(E.Ctx, E.Ref)) return true;
    const int64 Skill = (int64)E.P1Raw; if (Skill < 32 || Skill > 45) return true;      // src: ActorValue_IsSkill 0x0047f060: 0x20 <= index < 0x2e
    return E.Q(ENvQ::TagSkill, E.Ref, Skill, 0, Out);
}
NV_QUERY_HANDLER(H_GetHasNote, ENvQ::HasNote, 0, E.P1, 0)                                  // @fnv 0x005a3bf0
NV_QUERY_HANDLER(H_GetMapMarkerVisible, ENvQ::MapMarkerVisible, E.Ref, 0, 0)               // @fnv 0x005a51e0
NV_QUERY_HANDLER(H_IsHardcore, ENvQ::IsHardcore, 0, 0, 0)                                  // @fnv 0x005a5f90
NV_QUERY_HANDLER(H_MenuMode, ENvQ::MenuMode, 0, (int64)E.P1Raw, 0)                         // @fnv 0x0059c380

// port: 0x005a4630 Script_HasPerkConditionFunction full: an actor only; 1 when its rank of the perk is not 0; parameter 2 != 0 asks the companion perk
// list (vtable 0x128 with bAlt = 0x009639e0 PlayerCharacter_GetPerkRank).
bool H_HasPerkRank(FEval& E, double& Out)
{
    Out = 0;
    if (!IsActorId(E.Ctx, E.Ref)) return true;                                          // src: vtable 0x40 IsActor
    double Rank = 0;
    if (!E.Q(ENvQ::PerkRank, E.Ref, E.P1, E.P2Raw != 0, Rank)) return false;
    Out = Rank != 0 ? 1.0 : 0.0;
    return true;
}

// @fnv 0x0059fd30 GetGlobalValue: live value, else the GLOB record's stored value. -1 when the parameter is not a GLOB.
bool H_GetGlobalValue(FEval& E, double& Out)
{
    Out = -1.0;
    const FNvRecord* G = E.Rec(E.P1);
    if (!G || G->Signature != TEXT("GLOB")) return true;
    if (E.Q(ENvQ::GlobalValue, 0, E.P1, 0, Out)) return true;
    const FNvField* V = Fld(*G, TEXT("FLTV"));
    if (!V || V->Bytes.Num() < 4) return false;
    Out = F32(&V->Bytes[0]);
    return true;
}
// @fnv 0x005a0040 GetRandomPercent: 0..99
bool H_GetRandomPercent(FEval& E, double& Out)
{
    if (E.Q(ENvQ::Random100, 0, 0, 0, Out)) return true;
    Out = FMath::RandRange(0, 99);
    return true;
}
// @fnv 0x005a3870 IsPS3: always 0 in the PC exe
bool H_IsPS3(FEval&, double& Out) { Out = 0; return true; }

// Reputations. REPU DATA = float maximum (ReputationLimitData). The current value is live state.
bool RepRatio(FEval& E, int32 Kind, double& Ratio)
{
    const FNvRecord* R = E.Rec(E.P1);
    const FNvField* D = R ? Fld(*R, TEXT("DATA")) : nullptr;
    double Cur = 0;
    if (!D || D->Bytes.Num() < 4 || !E.Q(ENvQ::ReputationValue, 0, E.P1, Kind, Cur)) return false;
    const double Max = F32(&D->Bytes[0]);
    Ratio = Max != 0 ? Cur / Max : 0;
    return true;
}
// @fnv 0x005a5bd0 GetReputation: raw value of the chosen side (1 = positive/fame, 0 = negative/infamy)
bool H_GetReputation(FEval& E, double& Out) { Out = 0; return E.P1 ? E.Q(ENvQ::ReputationValue, 0, E.P1, (int64)E.P2Raw, Out) : true; }
// @fnv 0x005a5c40 GetReputationPct: value / maximum
bool H_GetReputationPct(FEval& E, double& Out) { Out = 0; return E.P1 ? RepRatio(E, (int32)E.P2Raw, Out) : true; }
// @fnv 0x005a5cb0 GetReputationThreshold: combines the positive and negative ranks (needs the GMST thresholds)
bool H_GetReputationThreshold(FEval& E, double& Out)
{
    Out = 0;
    if (!E.P1) return true;
    if (!E.Ctx.Rules) return false;
    double Pos = 0, Neg = 0;
    if (!RepRatio(E, 1, Pos) || !RepRatio(E, 0, Neg)) return false;
    Out = FNvRules::ReputationThreshold((int32)E.P2Raw, E.Ctx.Rules->ReputationRank(Pos), E.Ctx.Rules->ReputationRank(Neg));
    return true;
}
// @fnv 0x005a4dd0 GetIsAlignment: Karma (AV 23) through the alignment GMSTs. The result numbering (0 good, 1 neutral, 2 bad, 3 saintly, 4 evil) is proven by the stats menu
// (statsmenu.cpp 0x007dd090 karma icons); the threshold comparison at the exact boundary is registered as unproven in NvRules.cpp.
bool H_GetIsAlignment(FEval& E, double& Out)
{
    Out = 0;
    if (!IsActorId(E.Ctx, E.Ref)) return true;
    double Karma = 0;
    if (!E.Ctx.Rules || !E.Q(ENvQ::ActorValue, E.Ref, NvAv::Karma, 0, Karma)) return false;
    Out = (E.Ctx.Rules->AlignmentForKarma(Karma) == (int32)E.P1Raw) ? 1.0 : 0.0;
    return true;
}
// @fnv 0x005a58c0 GetXPForNextLevel: XP still needed (0 at the level cap)
bool H_GetXPForNextLevel(FEval& E, double& Out)
{
    Out = 0;
    double Level = 0, Xp = 0;
    if (!E.Ctx.Rules || !E.Q(ENvQ::Level, E.Ctx.PlayerRef, 0, 0, Level) || !E.Q(ENvQ::ActorValue, E.Ctx.PlayerRef, NvAv::ExperiencePoints, 0, Xp)) return false;
    if ((int32)Level >= E.Ctx.Rules->MaxLevel()) return true;
    Out = E.Ctx.Rules->XpForLevel((int32)Level + 1) - Xp;
    return true;
}

const TMap<int32, FHandler>& Handlers()
{
    static TMap<int32, FHandler> M;
    if (M.Num()) return M;
    M.Add(14, &H_GetActorValue);           M.Add(18, &H_GetCurrentTime);        M.Add(36, &H_MenuMode);
    M.Add(42, &H_SameFaction);             M.Add(43, &H_SameRace);              M.Add(44, &H_SameSex);
    M.Add(47, &H_GetItemCount);            M.Add(53, &H_GetScriptVariable);     M.Add(56, &H_GetQuestRunning);
    M.Add(58, &H_GetStage);                M.Add(59, &H_GetStageDone);          M.Add(60, &H_GetFactionRankDifference);
    M.Add(64, &H_GetIsCreature);           M.Add(68, &H_GetIsClass);            M.Add(69, &H_GetIsRace);
    M.Add(70, &H_GetIsSex);                M.Add(71, &H_GetInFaction);          M.Add(72, &H_GetIsID);
    M.Add(73, &H_GetFactionRank);          M.Add(74, &H_GetGlobalValue);        M.Add(77, &H_GetRandomPercent);
    M.Add(79, &H_GetQuestVariable);        M.Add(80, &H_GetLevel);              M.Add(125, &H_IsGuard);
    M.Add(128, &H_GetFatiguePercentage);   M.Add(129, &H_GetPCIsClass);         M.Add(130, &H_GetPCIsRace);
    M.Add(131, &H_GetPCIsSex);             M.Add(132, &H_GetPCInFaction);       M.Add(133, &H_SameFactionAsPC);
    M.Add(134, &H_SameRaceAsPC);           M.Add(135, &H_SameSexAsPC);          M.Add(136, &H_GetIsReference);
    M.Add(170, &H_GetDayOfWeek);
    M.Add(182, &H_GetEquipped);            M.Add(254, &H_GetIsPlayableRace);    M.Add(277, &H_GetBaseActorValue);
    M.Add(312, &H_GetPCMiscStat);          M.Add(353, &H_IsActor);              M.Add(354, &H_IsEssential);
    M.Add(372, &H_IsInList);               M.Add(382, &H_GetHasNote);           M.Add(420, &H_GetObjectiveCompleted);
    M.Add(421, &H_GetObjectiveDisplayed);  M.Add(427, &H_GetIsVoiceType);       M.Add(431, &H_GetHealthPercentage);
    M.Add(433, &H_GetIsObjectType);        M.Add(438, &H_GetIsCreatureType);    M.Add(449, &H_HasPerkRank);
    M.Add(462, &H_IsPlayerTagSkill);       M.Add(474, &H_GetIsAlignment);       M.Add(492, &H_GetMapMarkerVisible);
    M.Add(495, &H_GetPermanentActorValue); M.Add(523, &H_IsPS3);                M.Add(533, &H_GetXPForNextLevel);
    M.Add(546, &H_GetQuestCompleted);      M.Add(573, &H_GetReputation);        M.Add(574, &H_GetReputationPct);
    M.Add(575, &H_GetReputationThreshold); M.Add(586, &H_IsHardcore);
    return M;
}
} // namespace

bool NvCondHandlerImplemented(int32 Index) { return Handlers().Contains(Index); }

// ---------------------------------------------------------------- evaluator
// TESConditionItem::ContainsTrait @fnv 0x00681600 (one condition) and CompareFloatsByCondition @fnv 0x00681050.
static bool Compare(ENvCmp Op, float A, float B)
{
    switch (Op)
    {
    case ENvCmp::Equal: return A == B;
    case ENvCmp::NotEqual: return A != B;
    case ENvCmp::Greater: return A > B;
    case ENvCmp::GreaterEqual: return A >= B;
    case ENvCmp::Less: return A < B;
    case ENvCmp::LessEqual: return A <= B;
    }
    return false;
}

// Returns the boolean result; bUnknown is the game's "special" flag, also used for functions we cannot answer.
static bool EvalItem(const FNvCondition& C, FNvCondContext& Ctx, bool& bUnknown, double* OutValue, FString* UnknownName)
{
    bUnknown = false;
    // Who is "this" and who is the other party (run-on switch in the decompile).
    int64 Ref = Ctx.Subject, Other = Ctx.Target;
    switch (C.RunOn)
    {
    case ENvRunOn::Subject: break;
    case ENvRunOn::Target: Ref = Ctx.Target; Other = Ctx.Subject; break;
    case ENvRunOn::Reference: Ref = C.RefId; break;
    case ENvRunOn::CombatTarget: Ref = Ctx.CombatTarget; Other = Ctx.Subject; break;
    case ENvRunOn::LinkedReference: Ref = Ctx.LinkedRef; Other = 0; break;
    }
    const FNvCondFuncInfo* F = NvFindCondFunc(C.Function);
    if (!F)
    {
        bUnknown = true;
        if (UnknownName) *UnknownName = FString::Printf(TEXT("Function#%d"), C.Function);
        return false;
    }
    FEval E{ Ctx, C };
    E.Ref = Ref; E.Other = Other;
    E.P1Raw = C.Param1Raw; E.P2Raw = C.Param2Raw; E.P1 = C.Param1Id; E.P2 = C.Param2Id;
    // "if (!param && ParamIsReference(0)) param = other party"
    if (!E.P1 && (F->P1 == ENvParam::Reference || F->P1 == ENvParam::Actor)) E.P1 = Other;
    if (F->bNeedsRef && !Ref) return false;                  // the game skips the function: false, not unknown

    double V = 0;
    bool bOk = false;
    if (const FHandler* H = Handlers().Find(C.Function)) bOk = (*H)(E, V);
    else if (Ctx.Lookup) { FNvCondQuery Q; Q.Kind = ENvQ::Generic; Q.Func = C.Function; Q.Who = Ref; Q.A = E.P1 ? E.P1 : (int64)C.Param1Raw; Q.B = E.P2 ? E.P2 : (int64)C.Param2Raw; bOk = Ctx.Lookup(Q, V); }
    if (!bOk)
    {
        bUnknown = true;
        if (UnknownName) *UnknownName = F->Name;
        return false;
    }
    if (OutValue) *OutValue = V;
    float Cmp = C.Value;
    if (C.bUseGlobal)
    {
        double GV = 0; bool bG = false;
        if (Ctx.Lookup) { FNvCondQuery Q; Q.Kind = ENvQ::GlobalValue; Q.A = C.GlobalId; bG = Ctx.Lookup(Q, GV); }
        if (!bG)
        {
            const FNvRecord* G = RecOf(Ctx, C.GlobalId);
            const FNvField* Fv = G ? Fld(*G, TEXT("FLTV")) : nullptr;
            if (Fv && Fv->Bytes.Num() >= 4) { GV = F32(&Fv->Bytes[0]); bG = true; }
        }
        if (!bG) { bUnknown = true; if (UnknownName) *UnknownName = FString(F->Name) + TEXT(" (comparison global)"); return false; }
        Cmp = (float)GV;
    }
    const bool bResult = Compare(C.Op, (float)V, Cmp);
    if (!bResult)
    {
        // Functions whose value can still change during dialogue stay "unknown" when they fail: GetDisposition (>, >=) and HasFriendDisposition.
        if ((C.Function == 76 && (C.Op == ENvCmp::Greater || C.Op == ENvCmp::GreaterEqual)) || C.Function == 403) bUnknown = true;
    }
    return bResult;
}

ENvTri NvEvaluateCondition(const FNvCondition& C, FNvCondContext& Ctx, double* OutValue, FString* UnknownName)
{
    bool bUnknown = false;
    const bool V = EvalItem(C, Ctx, bUnknown, OutValue, UnknownName);
    return bUnknown ? ENvTri::Unknown : (V ? ENvTri::True : ENvTri::False);
}

// PerkEntryConditionSet::ContainsTrait @fnv 0x00680c60: items join with AND, an item with the OR flag joins with the next one by OR.
FNvCondResult NvEvaluateConditions(const TArray<FNvCondition>& List, FNvCondContext& Ctx)
{
    FNvCondResult R;
    if (List.Num() == 0) { R.Result = ENvTri::True; return R; }
    bool bAll = true, bValue = false, bInOr = false, bOrUnknown = false, bOrFalse = false, bDefiniteFalse = false, bResult = false;
    auto Eval = [&](const FNvCondition& C, bool& bUnknown) -> bool
    {
        FString Name;
        const bool V = EvalItem(C, Ctx, bUnknown, nullptr, &Name);
        ++R.Evaluated;
        if (bUnknown && !Name.IsEmpty()) R.UnknownFunctions.AddUnique(Name);
        return V;
    };
    for (const FNvCondition& Item : List)
    {
        bool bUnknown = false;
        if (!bInOr)
        {
            if (!Item.bOr)
            {
                bValue = Eval(Item, bUnknown);
                bAll = bAll && bValue;
                if (bUnknown) bResult = true; else if (!bValue) bDefiniteFalse = true;
            }
            else
            {
                bValue = Eval(Item, bUnknown);
                bInOr = true; bOrFalse = false; bOrUnknown = bUnknown;
                if (!bUnknown && !bValue) bOrFalse = true;
            }
        }
        else
        {
            if (!bValue)
            {
                bValue = Eval(Item, bUnknown);
                bOrUnknown = bOrUnknown || bUnknown;
                if (!bUnknown && !bValue) bOrFalse = true;
            }
            if (!Item.bOr)
            {
                bInOr = false;
                bAll = bAll && bValue;
                if (!bAll) { if (bOrUnknown && !bOrFalse) bResult = true; else bDefiniteFalse = true; }
            }
        }
        if (!bAll && !bInOr && !bResult) break;
    }
    if (bInOr)
    {
        bAll = bAll && bValue;
        if (!bAll) { if (bOrUnknown && !bOrFalse) bResult = true; else bDefiniteFalse = true; }
    }
    if (bAll || bDefiniteFalse) bResult = false;
    R.Result = bAll ? ENvTri::True : (bResult ? ENvTri::Unknown : ENvTri::False);
    return R;
}

// ---------------------------------------------------------------- the "Cond" check
namespace
{
// Handlers that answer from record data (or fixed rules) alone; the others need a live value through FNvValueLookup.
bool HandlerIsRecordOnly(int32 Index)
{
    static const TSet<int32> S = { 42, 43, 44, 60, 64, 68, 69, 70, 71, 72, 73, 74, 77, 125, 129, 130, 131, 132, 133, 134, 135, 136, 254, 353, 354, 372, 427, 433, 438, 523 };
    return S.Contains(Index);
}

FString Pad(const FString& S, int32 N) { return S.Len() >= N ? S : S + FString::ChrN(N - S.Len(), ' '); }

bool RunCondCheck(UNvGameReader& Reader, const FString& Params, FString& Report)
{
    const double T0 = FPlatformTime::Seconds();
    FNvRules Rules(Reader);
    TMap<int32, int64> Used;
    TMap<FString, int64> PerSig;
    TMap<int32, int64> Sizes;
    TMap<int32, int64> RunOns;
    TArray<FString> Failures;
    int64 Records = 0, WithCtda = 0, Ctda = 0, Failed = 0, Ctdt = 0, Unresolved = 0, Or = 0, Global = 0;
    int64 SetTrue = 0, SetFalse = 0, SetUnknown = 0, Sets = 0;
    TMap<FString, int64> UnknownUse;
    TSet<int32> UnknownIndices;
    TMap<int32, int64> UnknownIndexUse;
    FNvCondContext Ctx;
    Ctx.Reader = &Reader; Ctx.Rules = &Rules; Ctx.Subject = Ctx.PlayerRef; Ctx.Target = 0;

    TArray<FString> Sigs;
    for (const TPair<FString, int32>& P : Reader.RecordCounts()) Sigs.Add(P.Key);
    Sigs.Sort();
    for (const FString& Sig : Sigs)
    {
        for (int64 Id : Reader.ListRecords(Sig))
        {
            FNvRecord R; FString Err;
            if (!Reader.ReadRecord(Id, R, Err)) continue;
            ++Records;
            bool bAny = false;
            for (const FNvField& F : R.Fields) if (F.Signature == TEXT("CTDT")) ++Ctdt;
            TArray<FNvCondition> Set;
            for (const FNvField& F : R.Fields)
            {
                if (F.Signature != TEXT("CTDA")) continue;
                bAny = true; ++Ctda; PerSig.FindOrAdd(Sig)++;
                FNvCondition C; FString E2;
                if (!NvDecodeCtda(Reader, R, F.Bytes, C, E2))
                {
                    ++Failed;
                    if (Failures.Num() < 20) Failures.Add(FString::Printf(TEXT("%08X %s: %s"), (uint32)Id, *Sig, *E2));
                    continue;
                }
                Sizes.FindOrAdd(C.ByteSize)++; RunOns.FindOrAdd((int32)C.RunOnRaw)++;
                if (C.bOr) ++Or;
                if (C.bUseGlobal) { ++Global; if (!C.GlobalId) ++Unresolved; }
                const FNvCondFuncInfo* Info = NvFindCondFunc(C.Function);
                Used.FindOrAdd(C.Function)++;
                if (!Info) { UnknownIndices.Add(C.Function); UnknownIndexUse.FindOrAdd(C.Function)++; }
                else
                {
                    if (NvIsFormParam(Info->P1) && C.Param1Raw && !C.Param1Id) ++Unresolved;
                    if (NvIsFormParam(Info->P2) && C.Param2Raw && !C.Param2Id) ++Unresolved;
                }
                Set.Add(C);
            }
            if (bAny) ++WithCtda;
            if (Set.Num() > 0)
            {
                ++Sets;
                const FNvCondResult CR = NvEvaluateConditions(Set, Ctx);
                if (CR.Result == ENvTri::True) ++SetTrue; else if (CR.Result == ENvTri::False) ++SetFalse; else ++SetUnknown;
                for (const FString& U : CR.UnknownFunctions) UnknownUse.FindOrAdd(U)++;
            }
        }
        if (Ctx.Cache && Ctx.Cache->Recs.Num() > 20000) Ctx.Cache->Recs.Empty();
    }

    // ---- report
    FString& O = Report;
    O += FString::Printf(TEXT("== Cond check ==\nrecords scanned: %lld, records with CTDA: %lld, CTDA total: %lld, CTDT fields: %lld\n"), Records, WithCtda, Ctda, Ctdt);
    O += FString::Printf(TEXT("decode failures: %lld (must be 0)\n"), Failed);
    for (const FString& F : Failures) O += TEXT("  ") + F + TEXT("\n");
    O += FString::Printf(TEXT("unknown function indices: %d distinct (must be 0)\n"), UnknownIndices.Num());
    for (int32 I : UnknownIndices) O += FString::Printf(TEXT("  index %d used %lld\n"), I, UnknownIndexUse[I]);
    O += FString::Printf(TEXT("unresolved form parameters or globals (raw nonzero, resolved 0): %lld\n"), Unresolved);
    O += FString::Printf(TEXT("conditions with OR flag: %lld, comparing to a global: %lld\n"), Or, Global);
    O += TEXT("CTDA byte sizes: ");
    for (const TPair<int32, int64>& P : Sizes) O += FString::Printf(TEXT("%d bytes x%lld  "), P.Key, P.Value);
    O += TEXT("\nrun-on raw values: ");
    for (const TPair<int32, int64>& P : RunOns) O += FString::Printf(TEXT("%d x%lld  "), P.Key, P.Value);
    O += TEXT("\nCTDA per record type: ");
    PerSig.KeySort([](const FString& A, const FString& B) { return A < B; });
    for (const TPair<FString, int64>& P : PerSig) O += FString::Printf(TEXT("%s=%lld  "), *P.Key, P.Value);
    O += FString::Printf(TEXT("\n\ncondition sets evaluated for the player with no live game: %lld  true %lld  false %lld  unknown %lld\n"), Sets, SetTrue, SetFalse, SetUnknown);
    O += TEXT("(unknown = a function needed the live world; it is named below, never guessed)\n");

    TArray<const FNvCondFuncInfo*> Rows;
    for (int32 i = 0; i < GNvCondFuncCount; ++i) Rows.Add(&GNvCondFuncs[i]);
    Rows.Sort([&](const FNvCondFuncInfo& A, const FNvCondFuncInfo& B) { return Used.FindRef(A.Index) > Used.FindRef(B.Index); });
    int32 Impl = 0, ImplUsed = 0, UsedFuncs = 0; int64 UseImpl = 0, UseAll = 0;
    for (const FNvCondFuncInfo* R : Rows)
    {
        const int64 U = Used.FindRef(R->Index);
        const bool bImpl = NvCondHandlerImplemented(R->Index);
        Impl += bImpl; UseAll += U; if (U) ++UsedFuncs;
        if (bImpl) { UseImpl += U; if (U) ++ImplUsed; }
    }
    O += FString::Printf(TEXT("\nfunction table: %d functions, %d with a handler. %d used in the game files, %d of those with a handler. Uses covered by a handler: %lld of %lld\n"), GNvCondFuncCount, Impl, UsedFuncs, ImplUsed, UseImpl, UseAll);
    O += TEXT("\nindex  name                                times used  handler\n");
    for (const FNvCondFuncInfo* R : Rows)
    {
        const int64 U = Used.FindRef(R->Index);
        if (U == 0) continue;
        O += FString::Printf(TEXT("%5d  %s%10lld  %s\n"), R->Index, *Pad(R->Name, 34), U, NvCondHandlerImplemented(R->Index) ? (HandlerIsRecordOnly(R->Index) ? TEXT("yes (record data)") : TEXT("yes (needs live value)")) : TEXT("no"));
    }
    O += TEXT("\ntop 30 used functions without a handler:\n");
    int32 N = 0;
    for (const FNvCondFuncInfo* R : Rows)
    {
        if (NvCondHandlerImplemented(R->Index) || Used.FindRef(R->Index) == 0) continue;
        O += FString::Printf(TEXT("  %2d. %s (%d) x%lld\n"), ++N, R->Name, R->Index, Used.FindRef(R->Index));
        if (N >= 30) break;
    }
    O += TEXT("\nunknown results by function (condition sets that stopped on it):\n");
    TArray<TPair<FString, int64>> Un;
    for (const TPair<FString, int64>& P : UnknownUse) Un.Add(P);
    Un.Sort([](const TPair<FString, int64>& A, const TPair<FString, int64>& B) { return A.Value > B.Value; });
    for (int32 i = 0; i < Un.Num() && i < 30; ++i) O += FString::Printf(TEXT("  %s x%lld\n"), *Un[i].Key, Un[i].Value);


    // ---- evaluator self-test: AND/OR grouping and unknown handling, with a fake lookup (GetActorValue = 10 for everything)
    int32 TestFails = 0;
    {
        FNvCondContext TC; TC.Subject = TC.PlayerRef;
        TC.Lookup = [](const FNvCondQuery& Q, double& Out) { if (Q.Kind == ENvQ::ActorValue) { Out = 10; return true; } return false; };
        auto AV = [](ENvCmp Op, float V, bool bOr) { FNvCondition C; C.Function = 14; C.Param1Raw = NvAv::Strength; C.Op = Op; C.Value = V; C.bOr = bOr; return C; };
        auto Dist = [](bool bOr) { FNvCondition C; C.Function = 1; C.Op = ENvCmp::GreaterEqual; C.Value = 0; C.bOr = bOr; return C; };
        struct FCase { const TCHAR* Name; TArray<FNvCondition> List; ENvTri Want; };
        TArray<FCase> Cases;
        Cases.Add({ TEXT("A true"), { AV(ENvCmp::Equal, 10, false) }, ENvTri::True });
        Cases.Add({ TEXT("A false"), { AV(ENvCmp::Equal, 9, false) }, ENvTri::False });
        Cases.Add({ TEXT("false OR true"), { AV(ENvCmp::Equal, 9, true), AV(ENvCmp::Equal, 10, false) }, ENvTri::True });
        Cases.Add({ TEXT("false OR false"), { AV(ENvCmp::Equal, 9, true), AV(ENvCmp::Equal, 8, false) }, ENvTri::False });
        Cases.Add({ TEXT("(false OR true) AND true"), { AV(ENvCmp::Equal, 9, true), AV(ENvCmp::Equal, 10, false), AV(ENvCmp::GreaterEqual, 10, false) }, ENvTri::True });
        Cases.Add({ TEXT("true AND unknown"), { AV(ENvCmp::Equal, 10, false), Dist(false) }, ENvTri::Unknown });
        Cases.Add({ TEXT("false AND unknown"), { AV(ENvCmp::Equal, 9, false), Dist(false) }, ENvTri::False });
        Cases.Add({ TEXT("unknown OR true"), { Dist(true), AV(ENvCmp::Equal, 10, false) }, ENvTri::True });
        Cases.Add({ TEXT("empty list"), {}, ENvTri::True });
        { FNvCondition C = AV(ENvCmp::Equal, 10, false); C.RunOn = ENvRunOn::Target; Cases.Add({ TEXT("run on Target with no target"), { C }, ENvTri::False }); }
        // GetPCIsSex 0x0059f770 / GetIsSex on the player: the live look (the Reflectron) wins over the NPC_ record; the fake look is female
        FNvCondContext SC; SC.Reader = &Reader; SC.Subject = SC.PlayerRef;
        SC.Lookup = [](const FNvCondQuery& Q, double& Out) { if (Q.Kind == ENvQ::PlayerLook && Q.A == 0) { Out = 1; return true; } return false; };
        auto Sex = [](int32 Func, uint32 Want) { FNvCondition C; C.Function = Func; C.Param1Raw = Want; C.Op = ENvCmp::Equal; C.Value = 1; return C; };
        for (const TPair<const TCHAR*, FNvCondition>& P : TArray<TPair<const TCHAR*, FNvCondition>>{ { TEXT("GetPCIsSex female (live look)"), Sex(131, 1) }, { TEXT("GetIsSex female on the player"), Sex(70, 1) } })
        {
            const FNvCondResult R = NvEvaluateConditions({ P.Value }, SC);
            if (R.Result != ENvTri::True) ++TestFails;
            O += FString::Printf(TEXT("  %-32s %s (got %d, want 1)\n"), P.Key, R.Result == ENvTri::True ? TEXT("PASS") : TEXT("FAIL"), (int32)R.Result);
        }
        O += TEXT("\n== Evaluator self-test (fake live values) ==\n");
        for (FCase& K : Cases)
        {
            const FNvCondResult R = NvEvaluateConditions(K.List, TC);
            const bool bOk = R.Result == K.Want;
            if (!bOk) ++TestFails;
            O += FString::Printf(TEXT("  %-32s %s (got %d, want %d)\n"), K.Name, bOk ? TEXT("PASS") : TEXT("FAIL"), (int32)R.Result, (int32)K.Want);
        }
    }

    // ---- worked rules from real GMST values
    O += TEXT("\n== Worked rules (values read from the game's GMST records) ==\n");
    O += FString::Printf(TEXT("GMST records read: %d\n"), Rules.Gmst().Num());
    FNvCondContext RC; RC.Reader = &Reader;
    const FNvRecord* Pl = RecOf(RC, RC.PlayerBase);
    const FNvRecord* PRef = RecOf(RC, RC.PlayerRef);
    O += FString::Printf(TEXT("form 0x%X = %s %s; player reference 0x%X has %s (special form), its base is taken as %08X\n"), (uint32)RC.PlayerBase, Pl ? *Pl->Signature : TEXT("?"), Pl ? *Pl->EditorId : TEXT(""), (uint32)RC.PlayerRef, PRef ? TEXT("a record") : TEXT("no record"), (uint32)BaseOf(RC, RC.PlayerRef));
    if (Pl)
    {
        const FNvField* D = Fld(*Pl, TEXT("DATA"));
        if (D && D->Bytes.Num() >= 11) O += FString::Printf(TEXT("player NPC_ base health %d, SPECIAL %d %d %d %d %d %d %d\n"), (int32)U32(&D->Bytes[0]), D->Bytes[4], D->Bytes[5], D->Bytes[6], D->Bytes[7], D->Bytes[8], D->Bytes[9], D->Bytes[10]);
    }
    const double S5 = 5;
    O += TEXT("\nLevel 1 character, all SPECIAL = 5:\n");
    O += FString::Printf(TEXT("  health from Endurance and level   %.2f   (record base health is added on top)\n"), Rules.MaxHealth(S5, 1, true));
    O += FString::Printf(TEXT("  health at level 10                %.2f\n"), Rules.MaxHealth(S5, 10, true));
    O += FString::Printf(TEXT("  fatigue                           %.2f\n"), Rules.MaxFatigue(S5, 1, true));
    O += FString::Printf(TEXT("  action points                     %.2f\n"), Rules.ActionPoints(S5));
    O += FString::Printf(TEXT("  carry weight                      %.2f\n"), Rules.CarryWeight(S5));
    O += FString::Printf(TEXT("  critical chance                   %.2f\n"), Rules.CritChance(S5));
    O += FString::Printf(TEXT("  healing rate (End 5 / 6 / 10)     %.2f / %.2f / %.2f\n"), Rules.HealRate(5), Rules.HealRate(6), Rules.HealRate(10));
    O += FString::Printf(TEXT("  melee damage bonus                %.2f\n"), Rules.MeleeDamage(S5));
    O += FString::Printf(TEXT("  poison resist / rad resist        %.2f / %.2f\n"), Rules.PoisonResist(S5), Rules.RadResist(S5));
    O += FString::Printf(TEXT("  skill points per level (Int 5, level 2 / 3)   %d / %d\n"), Rules.SkillPointsPerLevel(5, 2), Rules.SkillPointsPerLevel(5, 3));
    O += TEXT("  skill bases (untagged / tagged):\n");
    for (int32 Sk = NvAv::SkillFirst; Sk <= NvAv::SkillLast; ++Sk)
    {
        const FNvAvInfo* AI = NvAvInfo(Sk);
        O += FString::Printf(TEXT("    %-14s primary %-12s %.0f / %.0f\n"), AI->ScriptName, NvAvInfo(NvSkillPrimaryAttribute(Sk))->ScriptName, Rules.SkillValue(Sk, S5, S5, false), Rules.SkillValue(Sk, S5, S5, true));
    }
    O += FString::Printf(TEXT("  unarmed damage (Unarmed skill = base)      %.2f\n"), Rules.UnarmedDamage(Rules.SkillValue(NvAv::Unarmed, S5, S5, false)));
    O += FString::Printf(TEXT("  XP to reach level 2/3/4/5/10/max(%d): %d / %d / %d / %d / %d / %d\n"), Rules.MaxLevel(), Rules.XpForLevel(2), Rules.XpForLevel(3), Rules.XpForLevel(4), Rules.XpForLevel(5), Rules.XpForLevel(10), Rules.XpForLevel(Rules.MaxLevel()));
    double Buy = 0, Sell = 0;
    Rules.PriceMultipliers(25, Buy, Sell);
    O += FString::Printf(TEXT("  barter at skill 25: buy x%.3f sell x%.3f"), Buy, Sell);
    Rules.PriceMultipliers(100, Buy, Sell);
    O += FString::Printf(TEXT("   at skill 100: buy x%.3f sell x%.3f\n"), Buy, Sell);
    O += FString::Printf(TEXT("  force-lock chance (skill 50, lock max 50 / 75): %d / %d\n"), Rules.ForceLockChance(50, 50), Rules.ForceLockChance(50, 75));
    O += FString::Printf(TEXT("  reputation rank at ratio 0.05/0.3/0.6/0.95: %d %d %d %d\n"), Rules.ReputationRank(0.05), Rules.ReputationRank(0.3), Rules.ReputationRank(0.6), Rules.ReputationRank(0.95));
    O += FString::Printf(TEXT("  alignment for karma -900/-300/0/300/900: %d %d %d %d %d\n"), Rules.AlignmentForKarma(-900), Rules.AlignmentForKarma(-300), Rules.AlignmentForKarma(0), Rules.AlignmentForKarma(300), Rules.AlignmentForKarma(900));
    O += FString::Printf(TEXT("  armour DT rating 20, condition 100%% / 25%%: %.2f / %.2f; weapon condition mult 100%% / 50%% / 10%%: %.3f / %.3f / %.3f\n"), FNvRules::ArmorDT(20, 1.0), FNvRules::ArmorDT(20, 0.25), FNvRules::WeaponConditionMult(1.0), FNvRules::WeaponConditionMult(0.5), FNvRules::WeaponConditionMult(0.1));

    // 9mm pistol
    int64 PistolId = 0; FNvRecord Pistol;
    for (int64 Id : Reader.ListRecords(TEXT("WEAP")))
    {
        FNvRecord R; FString Err;
        if (Reader.ReadRecord(Id, R, Err) && R.EditorId.Equals(TEXT("Weap9mmPistol"), ESearchCase::IgnoreCase)) { PistolId = Id; Pistol = R; break; }
    }
    if (!PistolId)
    {
        for (int64 Id : Reader.ListRecords(TEXT("WEAP")))
        {
            FNvRecord R; FString Err;
            if (Reader.ReadRecord(Id, R, Err) && R.EditorId.Contains(TEXT("9mm"), ESearchCase::IgnoreCase) && R.EditorId.Contains(TEXT("Pistol"), ESearchCase::IgnoreCase)) { PistolId = Id; Pistol = R; break; }
        }
    }
    if (PistolId)
    {
        const FNvField* D = Fld(Pistol, TEXT("DATA"));
        const FNvField* DN = Fld(Pistol, TEXT("DNAM"));
        if (D && D->Bytes.Num() >= 15 && DN && DN->Bytes.Num() >= 108)
        {
            FNvWeaponDamageIn In;
            In.BaseDamage = (int16)U16(&D->Bytes[12]);
            In.AnimType = (int32)U32(&DN->Bytes[0]);
            const int32 SkillAv = (int32)U32(&DN->Bytes[104]);
            In.SkillValue = Rules.SkillValue(SkillAv, S5, S5, false);
            const double Dmg = Rules.WeaponDamage(In);
            O += FString::Printf(TEXT("\n9mm pistol record %08X (%s, '%s'): base damage %d, animation type %d, skill AV %d (%s)\n"), (uint32)PistolId, *Pistol.EditorId, *Pistol.Name, In.BaseDamage, In.AnimType, SkillAv, NvAvInfo(SkillAv) ? NvAvInfo(SkillAv)->ScriptName : TEXT("?"));
            O += FString::Printf(TEXT("  owner skill %.0f (SPECIAL 5, untagged), weapon in perfect condition, no perks, no ammo bonus: damage per hit %.2f\n"), In.SkillValue, Dmg);
            In.ConditionFraction = 0.5;
            O += FString::Printf(TEXT("  same at 50%% weapon condition: %.2f\n"), Rules.WeaponDamage(In));
            O += FString::Printf(TEXT("  settings: fDamageWeaponMult %g, fDamageSkillBase %g, fDamageSkillMult %g, fMinDamMultiplier %g, fMaxArmorRating %g, fDamageToArmorPercentage %g\n"), Rules.G(TEXT("fDamageWeaponMult")), Rules.G(TEXT("fDamageSkillBase")), Rules.G(TEXT("fDamageSkillMult")), Rules.G(TEXT("fMinDamMultiplier")), Rules.G(TEXT("fMaxArmorRating")), Rules.G(TEXT("fDamageToArmorPercentage")));
            for (double DT : { 0.0, 10.0 })
            {
                const FNvDamageResult DR = Rules.ReduceDamage(Dmg, 0, DT);
                O += FString::Printf(TEXT("  vs DR 0, DT %.0f: final %.2f (minimum allowed %.2f, armour soaked %.2f)%s\n"), DT, DR.Damage, DR.MinimumDamage, DR.Resisted, DR.bThresholdBeatAll ? TEXT(" [DT stops almost everything]") : TEXT(""));
            }
            const FNvDamageResult DR2 = Rules.ReduceDamage(Dmg, 25, 10);
            O += FString::Printf(TEXT("  vs DR 25, DT 10: final %.2f\n"), DR2.Damage);
            const double Spread = F32(&DN->Bytes[16]);
            const double Base = DN->Bytes.Num() > 40 ? DN->Bytes[40] : 0;
            O += FString::Printf(TEXT("  DNAM floats at bytes 4,8,16,20,24,28,32: %.3f %.3f %.3f %.3f %.3f %.3f %.3f; bytes 12..15: %d %d %d %d; byte 40: %d, 41: %d, 42: %d\n"), F32(&DN->Bytes[4]), F32(&DN->Bytes[8]), F32(&DN->Bytes[16]), F32(&DN->Bytes[20]), F32(&DN->Bytes[24]), F32(&DN->Bytes[28]), F32(&DN->Bytes[32]), DN->Bytes[12], DN->Bytes[13], DN->Bytes[14], DN->Bytes[15], DN->Bytes[40], DN->Bytes[41], DN->Bytes[42]);
            O += FString::Printf(TEXT("  VATS gun hit chance at 500 units, target size 70, DEMO ONLY: spread = the record's own min-spread float (the game's GetSpread has no body in the decompile), base chance = DNAM byte 40: %.3f / %.0f -> %.3f (0..1)\n"), Spread, Base, Rules.VatsGunHitChance(500, Spread, 0, 70, Base, 1.0, false));
        }
    }
    else O += TEXT("\n9mm pistol record not found\n");
    if (Rules.MissingSettings().Num()) { O += TEXT("\nGMST names the rules asked for but the game files do not have:\n"); for (const FString& M : Rules.MissingSettings()) O += TEXT("  ") + M + TEXT("\n"); }
    else O += TEXT("\nall GMST names the rules used were found\n");
    O += FString::Printf(TEXT("settings used from the plugins' GMST records: %d; used from the engine defaults (no plugin changes them): %d\n"), Rules.Gmst().Num(), Rules.SettingsFromEngineDefault().Num());
    for (const FString& M : Rules.SettingsFromEngineDefault()) { double V = 0; Rules.Gmst().TryGet(M, V); O += FString::Printf(TEXT("  default %s = %g\n"), *M, V); }
    O += FString::Printf(TEXT("\nelapsed %.1f s\n"), FPlatformTime::Seconds() - T0);
    return Failed == 0 && UnknownIndices.Num() == 0 && TestFails == 0;
}
} // namespace

static FNvCheck GCondCheck(TEXT("Cond"), &RunCondCheck);
