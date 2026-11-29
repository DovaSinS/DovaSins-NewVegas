#include "NvPackages.h"
#include "NvGame.h"
#include "NvActors.h"
#include "NvForms.h"
#include "NvRules.h"
#include "NvNavmesh.h"
#include "NvPlayer.h"
#include "NvDialogue.h"
#include "Misc/CommandLine.h"
#include "Engine/GameInstance.h"
#include "UObject/StrongObjectPtr.h"

bool NvStartIdleAnimation(UNvGame& G, int64 Who, int64 Idle);   // below: the game's gates before a speaker / package idle (HighProcess::StartIdleAnimation 0x008dab40)

namespace
{
static FNvUnproven U_PackageScope(TEXT("AI"),TEXT("package schedules and the package procedures other than travel"),TEXT("implemented: script package replacement 0x005cc4f0, initial package location 0x0090c3e0, package event idles 0x00903a80/0x00903bf0, chair marker settings 0x00509920/0x005099c0, idle tree 0x005ff2e0, the procedure list of each package type (exe data 0x011a3ff0 / 0x011a3fbc, picked by 0x006777b0), procedure 0 = travel to the package location (LowProcess case 0, HighProcess 0x008e7c70, furniture 0x0092a9b0 / 0x008e9640) and 54 = done (0x009119b0); the dialogue package (type 15) and its talk package (type 28) when aimed at the player: procedures 49, 13, 12 (U_DialoguePackage for their left-outs). built since (their own rows): wander 1, acquire 3, sleep 4, eat 5, follow 6, escort 7, wait 13, 14, 17, sandbox 42, patrol 44, guard 47. OFF: calendar schedules; every other procedure (activate 2, dialogue 12 ...): after the travel step the actor stands where it is; the procedure list of Find / Follow / Escort packages (their rule 0x006777b0 needs the target's form type); creatures' packages; idle replay-delay / collection timing"));
static FNvUnproven U_PackagePath(TEXT("AI"),TEXT("a walking actor with no navmesh route, and the end of a route"),TEXT("the route itself is built: NvNavmesh.cpp (see the row 'path finding: the parts ... not built' for what it leaves out). Still open here: (1) when no route is found (no navmesh under the start or the goal, no chain of navmeshes, the actor's skeleton has no bound box) the actor walks the straight line to a goal in its own cell, through walls, and does not move toward a goal in another cell; (2) the distance at which the game's path handler ends a path is read as three values (radius x radius or 0.1; 6400 at a teleport door, exe data 0x01092470; 1600 for a path that stops short, 0x0108b8bc) from detailedactorpathhandler.cpp, but the compare that uses them was not read; (3) turning is built (UpdateHeading 0x009e4800, UpdateRotation 0x009e7d70: U_PathTurn for what is left); (4) a door is gone through by activating it (ActorMover::EndOfCurrentPathCheck 0x009dc980): the open animation and the wait for it are not built; (5) the walker's height: the game's actor stands on the ground by its Havok controller; here it takes the navmesh's height under it (NavMesh::GetTriangleHeightAtPoint 0x00697980), and where no triangle is under it (a gap between two linked navmeshes, a corner the curve bulges past) the height of the curve"));
static FNvUnproven U_PackageArrive(TEXT("AI"),TEXT("arrival radius: the model bound size term, and two flags"),TEXT("todo: 0x00676390 P070Package::IsWithinPackageLocation part: the bound size term is ported (GetBoundingRadius 0x00571600); left out: an actor target in state 9 (radius 90, exact), the cached location lookup (LookupAndStore), the 100-unit height test in interiors, and the IsNear flags (exact / the 4th argument: full 3D distance is used)"));
static FNvUnproven U_FurnitureExit(TEXT("AI"),TEXT("standing up from furniture: the animation, and the player's input"),TEXT("todo: 0x00920d00 MiddleHighProcess UpdateSitSleepState part: state 10 (want to wake, beds) is not ported. 0x00921e80 ProcessGetUp part: built the heading steps (-HeadingDelta at the exit idle, +pi at its end for markers <= 20); left out HUD, fatigue, bed re-equip. Built: the state 5 exit idle (BeginStandUp) for NPCs and for the player (activate key -> NvBeginStandUp, NvPlayer.cpp DoActivate), the temp third person (ForceTemp3rdPerson 0x00950340)"));
struct FPackageData { FNvRecord Record; NvForms::FPackage Data; };
static FNvUnproven U_PathTurn(TEXT("AI"),TEXT("walk turning: two path-handler values"),TEXT("todo: 0x009e0470 the new-path step of DetailedActorPathHandler: m_bPathFlag5 (path transition) is set at detailedactorpathhandler.cpp:3448 in a function not traced: taken as the actor was already walking. GetPathAngles 0x009e4450: the short-path branch (m_bHasPathingSolution: total path length under handler +0x18) is not ported, the value at +0x18 was not found; the walk heads for the curve point 0.1 ahead"));
static FNvUnproven U_PackagePick(TEXT("AI"),TEXT("package pick: the once-per-day list"),TEXT("todo: 0x00907700 LowProcess::SelectNextPackage: the run-once list is ported 2026-11-21 (FNvRefState::RunOnce: added on arrival by UpdateActorStateWithOptions 0x008e5e90, read by GetPackageForActor 0x0067e780, cleared by RemoveRunOnceItems 0x0041d7b0). Not ported: the second caller of the add (CheckForNewPackage, vtable +0x28c: not read) and the pathing-failed side of the arrival"));
const FPackageData* Package(UNvGame& G, int64 Id)
{
    static TMap<int64, FPackageData> Cache;
    if (const auto* Found = Cache.Find(Id)) return Found;
    FPackageData P; FString E;
    if (!G.Reader || !G.Reader->ReadRecord(Id, P.Record, E) || !NvForms::NvReadPackage(*G.Reader, P.Record, P.Data, E)) return nullptr;
    return &Cache.Add(Id, MoveTemp(P));
}
bool Conditions(UNvGame& G, const FNvRecord& R, int64 Who, int64 Target)
{
    FNvCondContext C = NvLiveCondContext(G, Who, Target);
    return NvEvaluateConditions(NvReadConditions(*G.Reader, R), C).Result == ENvTri::True;
}
void Event(UNvGame& G, int64 Who, int64 Id, const NvForms::FPackage::FEvent& E)
{
    // src: HighProcess::OnPackageChanged 00903a80 / RunPackageStart 00903bf0 / OnPackageEnd 00903d10.
    FNvRecord R; if(const auto* P=Package(G,Id)) R=P->Record; R.Fields = E.Script;
    for (const auto& P : NvScr::ProgramsFromRecord(*G.Reader, R)) if (!P->IsEmpty()) G.RunResult(P, Id, Who);
    if (E.Idle) NvStartIdleAnimation(G, Who, E.Idle);   // src: RunPackageStart 0x00903bf0: StartIdleAnimation(actor, idle, AUTO, true, false, true)
    if (E.Topic) G.SayTopic(Who, E.Topic, NvPlayerRef, false);
}
void Trace(UNvGame& G, int64 Who, const TCHAR* What)
{
    if (!FParse::Param(FCommandLine::Get(), TEXT("NvTrace"))) return;
    const FNvRefState& S = G.Ref(Who);
    UE_LOG(LogTemp, Display, TEXT("NV_PACKAGE %s actor=%08X package=%08X idle=%08X furniture=%08X marker=%d number=%d state=%d pos=%s"), What, uint32(Who), uint32(S.CurrentPackage), uint32(S.CurrentIdle), uint32(S.FurnitureRef), S.FurnitureMarker, S.FurnitureNumber, S.SitSleepState, *S.Pos.ToString());
}
struct FIdleData { FNvRecord Record; NvForms::FIdle Data; };
const TMap<int64, FIdleData>& Idles(UNvGame& G)
{
    static TMap<int64, FIdleData> Cache;
    if (Cache.IsEmpty() && G.Reader) for (int64 Id : G.Reader->ListRecords(TEXT("IDLE")))
    {
        FIdleData I; FString E;
        if (G.Reader->ReadRecord(Id, I.Record, E) && NvForms::NvReadIdle(*G.Reader, I.Record, I.Data, E)) Cache.Add(Id, MoveTemp(I));
    }
    return Cache;
}
int64 FindIdle(UNvGame& G, int64 Who, int64 Target, int64 Parent, int32 Depth = 0)
{
    if (Depth > 32) return 0; // malformed data recursion guard, UE-side.
    const auto& All = Idles(G); TArray<int64> Children;
    for (const auto& P : All) if (P.Value.Data.Parent == Parent && !(P.Value.Data.GroupSection&0x40)) Children.Add(P.Key); // src: TESIdleForm::InitItem 005feb90 registers loose flag40 idles separately from automatic tree.
    // src: TESIdleForm::LoadForm / InitLoad / ScanIdleOrder 005fefa0: ANAM previous links order siblings.
    Children.Sort([&](int64 A, int64 B) { return A < B; });
    TArray<int64> Ordered;
    while (Ordered.Num() < Children.Num())
    {
        bool bAdded = false;
        for (int64 Id : Children) if (!Ordered.Contains(Id))
        {
            const int64 Prev = All[Id].Data.Previous;
            if (!Children.Contains(Prev) || Ordered.Contains(Prev)) { Ordered.Add(Id); bAdded = true; }
        }
        if (!bAdded) break;
    }
    for (int64 Id : Ordered)
    {
        const FIdleData& I = All[Id];
        if (!I.Data.Models[0].Path.StartsWith(TEXT("Characters\\_Male\\"), ESearchCase::IgnoreCase)) continue;
        if (!Conditions(G, I.Record, Who, Target)) continue;
        // src: TESIdleForm::FindIdleFormForObject 005ff2e0: own file, then first passing child overrides.
        const int64 Child = FindIdle(G, Who, Target, Id, Depth + 1);
        if (Child) return Child;
        if (I.Data.Models[0].Path.EndsWith(TEXT(".kf"), ESearchCase::IgnoreCase)) return Id;
    }
    return 0;
}
// port: 0x006007f0 IdleAnimationManager::BuildIdlePath full: the path up to and with "IdleAnims" (exe data 0x010170ec; found by the CRT search 0x00ec7750 through 0x004812f0),
//   else the file's folder + "IdleAnims".
FString IdleDir(const FString& Model)
{
    const int32 At = Model.Find(TEXT("IdleAnims"), ESearchCase::CaseSensitive);
    if (At != INDEX_NONE) return Model.Left(At + 9);
    int32 Slash = INDEX_NONE; if (!Model.FindLastChar(TEXT('\\'), Slash)) return FString();
    return Model.Left(Slash + 1) + TEXT("IdleAnims");
}
// port: 0x008b2010 HasIdleInFormArray full + 0x005fedb0 TESIdleForm::HasMissingPathArray part (where an idle is listed): the idle's top parent must be in the root list or the
//   loose list of the actor's idle folder (BuildIdlePath of the actor's model). A top idle is listed in a list of its own model's folder (a flag 0x40 idle in the loose list,
//   another in the root list), so the test is: the top idle's folder = the actor's folder. The map key compare is taken without case (BSFixedString keys: not read).
bool InFormArray(UNvGame& G, int64 Who, int64 Idle)
{
    const auto& All = Idles(G);
    const FIdleData* I = All.Find(Idle); if (!I) return false;
    for (int32 Guard = 0; I->Data.Parent && Guard < 64; ++Guard) { const FIdleData* Up = All.Find(I->Data.Parent); if (!Up) break; I = Up; }   // pIdleState->GetState(): the parent chain
    FNvRecord R; NvForms::FActor A; FString E;
    if (!G.Reader->ReadRecord(G.Ref(Who).Base, R, E) || !NvForms::NvReadActor(*G.Reader, R, A, E) || A.Models[0].Path.IsEmpty()) return false;
    return IdleDir(I->Data.Models[0].Path).Equals(IdleDir(A.Models[0].Path), ESearchCase::IgnoreCase);
}
// port: 0x005099c0 GetFurnitureHeading full: marker number 1..40 -> fFurnitureMarkerNNHeadingDelta (row number - 1 of 0x01189fa4); another number 0
double FurnitureHeadingDelta(UNvGame& G, int32 Number)
{ double V = 0; if (Number > 0 && Number <= 40) G.Script.GameSetting(FString::Printf(TEXT("fFurnitureMarker%02dHeadingDelta"), Number), V); return V; }
// A package makes a seated NPC get up. src: SSProcess::UpdateSitSleepState 0x00920d00: state 5 = want to stand (the GET_UP package, type 26 in
// mobileobject_package_enum.h, holds the actor while it plays); GetSitting reads 4 then (Script_GetSittingConditionFunction 0x0059dd90), so the idle tree's own
// conditions pick the exit idle (e.g. ChairForwardExit, Doc's SpecialIdle_NVDocChairFrontExit under VCG01 stage 10..50). When it ends, the quick exit
// (Actor_GetOutofFurnitureQuick 0x0088d640) finishes. No exit idle in the tree = the quick exit at once.
void BeginStandUp(UNvGame& G, int64 Who)
{
    FNvRefState& S = G.Ref(Who);
    if (S.SitSleepState == 5 || S.SitSleepState == 10) return;
    S.SitSleepState = S.SitSleepState == 9 && S.FurnitureNumber < 10 ? 10 : 5;        // src: 0x00921e80 case 4 / 9: a bed marker (IsFurnitureSleepMarker) -> state 10, else 5
    const double Delta = FurnitureHeadingDelta(G, S.FurnitureNumber);
    const int64 Exit = S.FurnitureRef ? FindIdle(G, Who, S.FurnitureRef, 0) : 0;
    // port: 0x00921e80 MiddleHighProcess_ProcessGetUp part: no exit idle -> state 0, turn(-GetFurnitureHeading), heading + pi (0x40490fdb), furniture cleared.
    //   Left out: HUD states, fatigue damage (AV 22), InitDefaultWorn for beds, ChaseBip off, case 3 with number > 20.
    if (!Exit || Exit == S.FurnitureBaseIdle || !NvStartIdle(G, Who, Exit)) { if (S.FurnitureRef) { S.Rot.Z += PI - Delta; G.Changed(Who, ENvRefChange::Moved); } NvLeaveFurniture(G, Who); return; }
    S.Rot.Z -= Delta;   // port: 0x00921e80 part (case 5, the exit idle is loaded): turn(-GetFurnitureHeading 0x005099c0): the marker heading while the exit idle plays
    G.Changed(Who, ENvRefChange::Moved); G.Changed(Who, ENvRefChange::Anim); Trace(G, Who, TEXT("furniture-exit"));
}
// A furniture base: its marker flags (FURN MNAM) and the markers of its model. Cached; null = not furniture / no model.
struct FFurn { uint32 Mask = 0; TArray<FNif::FMarker> Markers; bool bCollision = false; };   // bCollision: the model has Havok collision objects (CountCollisionObjects > 0)
const FFurn* Furn(UNvGame& G, int64 Base)
{
    static TMap<int64, TSharedPtr<FFurn>> Cache;
    if (const auto* Found = Cache.Find(Base)) return Found->Get();
    TSharedPtr<FFurn> Out; FNvRecord R; FString E; NvForms::FWorldObject O; TArray<uint8> Bytes; FNif N;
    if (G.Reader && G.Reader->ReadRecord(Base, R, E) && R.Signature == TEXT("FURN") && NvForms::NvReadWorldObject(*G.Reader, R, O, E) && O.MarkerFlags.Num() >= 4 && !O.Models[0].Path.IsEmpty()
        && G.Reader->ReadAsset(TEXT("meshes/") + O.Models[0].Path, Bytes, E) && N.Parse(Bytes, E))
    { Out = MakeShared<FFurn>(); FMemory::Memcpy(&Out->Mask, O.MarkerFlags.GetData(), 4); Out->Markers = N.Markers; Out->bCollision = N.HitLayers.Num() > 0 || N.Hit.Num() > 0 || N.HitNotes.Num() > 0; }
    return Cache.Add(Base, Out).Get();
}

FVector MarkerPos(const FNvRefState& F, const FNif::FMarker& M) { return NvPosFromUE(NvToUE(F.Pos,F.Rot,F.Scale).TransformPosition(NvPosToUE(FVector(M.At)))); }
// Who holds marker M of a furniture (the game's ExtraUsedMarkers, extra 0x12): the actor in it, 0 = nobody. Skip: an actor not counted.
int64 MarkerSitter(UNvGame& G, int64 Furniture, int32 M, int64 Skip)
{
    for (int64 Other : G.GetActiveRefs()) if (Other != Skip) { const auto& S=G.Ref(Other); if (S.FurnitureRef == Furniture && S.FurnitureMarker == M) return Other; }
    const auto& P=G.Player(); return Skip != NvPlayerRef && P.FurnitureRef == Furniture && P.FurnitureMarker == M ? NvPlayerRef : 0;
}
bool MarkerFree(UNvGame& G, int64 Who, int64 Furniture, const FFurn& Fu, int32 M)
{
    if (!(Fu.Mask & (1u << M))) return false;   // src: TESObjectREFR_GetClosestFreeMarker 005686b0: FURN MNAM bit M = marker M is on
    return !MarkerSitter(G, Furniture, M, Who);
}
// port: 0x005682c0 TESObjectREFR_GetFirstFreeMarkerIndex full: a furniture: its first marker (of 30) that is on, has no sitter and (unless reservations are ignored) is not
//   reserved; another reference has one slot, 0: free when reservations are ignored or it is not reserved. -1 = none. (A "used" mark on a non-furniture: nothing here sets one.)
int32 FirstFreeMarker(UNvGame& G, int64 Ref, bool bIgnoreReserved)
{
    const FNvRefState& T = G.Ref(Ref); if (!T.Base) return -1;
    const uint32 Reserved = bIgnoreReserved ? 0u : G.MarkerReserved.FindRef(Ref);
    if (T.BaseSig != TEXT("FURN")) return (Reserved & 1u) ? -1 : 0;
    const FFurn* Fu = Furn(G, T.Base); if (!Fu) return -1;
    for (int32 M = 0; M < 30; ++M) if ((Fu->Mask & (1u << M)) && !(Reserved & (1u << M)) && !MarkerSitter(G, Ref, M, 0)) return M;
    return -1;
}
// port: 0x00568260 TESObjectREFR_HasFreeMarker full: a reference with a base; a non-furniture only when reservations count; then a free marker index exists.
bool HasFreeMarker(UNvGame& G, int64 Ref, bool bIgnoreReserved)
{
    const FNvRefState& T = G.Ref(Ref);
    return T.Base && (T.BaseSig == TEXT("FURN") || !bIgnoreReserved) && FirstFreeMarker(G, Ref, bIgnoreReserved) != -1;
}
// port: 0x00568150 TESObjectREFR_SetMarkerReserved full: the marker's bit in the reference's reserved list (ExtraReservedMarkers, extra 0x82); an empty list goes.
void ReserveMarker(UNvGame& G, int64 Ref, int32 M, bool bOn)
{
    if (!Ref || M < 0 || M >= 32) return;
    uint32& Bits = G.MarkerReserved.FindOrAdd(Ref);
    if (bOn) Bits |= 1u << M; else Bits &= ~(1u << M);
    if (!Bits) G.MarkerReserved.Remove(Ref);
}
// src: TESObjectREFR_GetClosestFreeMarker 005686b0 (HighProcess::ProcessActivate 008e9640 calls it with the actor's position): the enabled, unused marker nearest to the actor.
int32 ClosestFreeMarker(UNvGame& G, int64 Who, int64 Furniture)
{
    const FNvRefState& F = G.Ref(Furniture); const FFurn* Fu = Furn(G, F.Base); if (!Fu) return -1;
    int32 Best = -1; double BestD = 0; const FVector At = G.Ref(Who).Pos;
    for (int32 M=0; M<FMath::Min(30, Fu->Markers.Num()); ++M)
    {
        if (!MarkerFree(G, Who, Furniture, *Fu, M)) continue;
        const double D = FVector::DistSquared(MarkerPos(F, Fu->Markers[M]), At);
        if (Best < 0 || D < BestD) { Best = M; BestD = D; }
    }
    return Best;
}
bool EnterFurniture(UNvGame& G, int64 Who, int64 Furniture, int32 WantMarker = -1, bool bQuick = false)
{
    FNvRefState& A = G.Ref(Who); FNvRefState& F = G.Ref(Furniture);
    const FFurn* Fu = Furn(G, F.Base); if (!Fu) return false;
    const uint32 Mask = Fu->Mask; const FFurn& N = *Fu;
    // port: 0x0088d2f0 Actor_PutActorInChairBedQuick part: GetCanSitOn 0x005093f0 (MNAM 0x40000000) or GetCanSleepOn 0x00509420 (0x80000000), else no entry
    if (!(Mask & 0x40000000) && !(Mask & 0x80000000)) return false;
    // src: TESObjectREFR_GetFirstFreeMarkerIndex 005682c0: first enabled, unused marker index (not marker number). A walking actor passes the marker it walked to (WantMarker).
    int32 Index = -1;
    if (WantMarker >= 0) { if (WantMarker < N.Markers.Num() && MarkerFree(G, Who, Furniture, N, WantMarker)) Index = WantMarker; }
    else for (int32 M=0; M<FMath::Min(30, N.Markers.Num()); ++M) if (MarkerFree(G, Who, Furniture, N, M)) { Index=M; break; }
    if (Index < 0) return false;
    const FNif::FMarker& M = N.Markers[Index];
    const double Heading = double(M.Heading) + F.Rot.Z; // src: FurnitureMark::GetCurrentTargetDistance 00568650; REFR_GetMarkerAtIndex 00568500.
    // port: 0x00509920 TESFurniture::GetMarkerOffset full: marker number 1..40 -> the row number - 1 of g_ppFurnitureMarkerOffsetSettings 0x01189fa0 = the GMSTs
    //   fFurnitureMarker01DeltaX .. fFurnitureMarker40HeadingDelta (names: the exe's Setting ctors; code defaults all 0.0, global_object_initializers); z x (scale - 1);
    //   another number: no offset. (Was: only numbers 11..15 and marker type 1 could be used, a rule of ours; names were built with %d.)
    auto Setting = [&](const TCHAR* Suffix)
    {
        double Value=0; if (M.Number > 0 && M.Number <= 40) G.Script.GameSetting(FString::Printf(TEXT("fFurnitureMarker%02d%s"), M.Number, Suffix), Value); return Value;
    };
    const FVector LocalOffset(Setting(TEXT("DeltaX")), Setting(TEXT("DeltaY")), Setting(TEXT("DeltaZ")) * (A.Scale - 1.f));
    const FVector Offset = NvPosFromUE(NvToUE(FVector::ZeroVector, FVector(0,0,Heading)).TransformVector(NvPosToUE(LocalOffset)));
    const FVector Marker = MarkerPos(F, M);
    // src: Actor_PutActorInChairBedQuick 0088d2f0 and MiddleHighProcess furniture entry: marker + rotated GMST offset, marker heading.
    // port: 0x005094f0 TESFurniture::IsFurnitureSleepMarker full: a marker whose number (FurnitureMark +0xe) is under 10 is a bed marker: the sleep states 6 .. 10 run in
    //   place of the sit states 1 .. 5 (0x009213e0, 0x00921e80).
    const bool bBedMarker = M.Number < 10;
    A.FurnitureRef = Furniture; A.FurnitureMarker = Index; A.FurnitureNumber = M.Number; A.SitSleepState = bBedMarker ? 6 : 1;
    A.Cell=F.Cell; A.World=F.World;
    A.MoveVel = FVector::ZeroVector; A.MoveMarker = -1;
    if (bQuick)
    {
        A.Pos = Marker + Offset; A.Rot.Z = Heading + FurnitureHeadingDelta(G, M.Number);   // src: 0x0088d2f0: SetFurnitureHeading(marker heading), SetPosition(marker + offset), AdvanceMovement 0x00931d30
        // port: 0x0088d2f0 Actor_PutActorInChairBedQuick part (its last arg is the bed flag: ProcessLists_PlaceActorsinBedsOrChairs 0x00972d30 passes false for a chair):
        //   SetFurnitureState (BaseProcess vtable +0x4C0) LOAD_SIT_IDLE 1 / bed LOAD_SLEEP_IDLE 6, then with IsFurnitureMarkerValid (+0x4D8) IS_SITTING 4 / IS_SLEEPING 9
        //   (SIT_SLEEP_STATE.h): the seated idle at once, no entry idle. Real game: Doc plays DynamicIdle_ChairSit in his first tick. (Was: the walk-in entry,
        //   Chair_ForwardEnter, which turns the body 180 degrees: from the final heading Doc sat facing the chair back until it ended.)
        //   Left out: Force3rdPerson, SetAnimationState (+0x284), ClearGroup 20, the face expression, the no-animation warning.
        const bool bBed = !(Mask & 0x40000000);
        A.SitSleepState = bBed ? 6 : 1;
        A.FurnitureBaseIdle = FindIdle(G, Who, Furniture, 0);
        A.SitSleepState = bBed ? 9 : 4;
        if (!A.FurnitureBaseIdle || !NvStartIdle(G, Who, A.FurnitureBaseIdle)) { A.SitSleepState = 0; A.FurnitureRef = 0; return false; }
        G.Changed(Who, ENvRefChange::Moved); Trace(G,Who,TEXT("furniture-quick")); return true;
    }
    // port: 0x009213e0 MiddleHighProcess_SitOrSleep part: state 1 (IsFurnitureMarkerValid: the seated idle), state 2, the entry idle (FindIdleFormForObject 0x00600950; none ->
    //   state 0, the actor is not moved), then the actor is put on the marker point (no GetMarkerOffset) with the marker heading (FurnitureMark 0x00568650) while the entry idle
    //   plays; its travel carries it to the seat (ApplyRootTravel, 0x0092f260). Left out: state 3 WAITING_FOR_SIT_ANIM is not kept apart (the idle starts at once; GetSitting
    //   0x0059dd90 reads 2 for both, NvPlayer.cpp watches for 2), bed state 8 is not kept apart either (6 -> 7 -> 9), the sleeper's face animation (U_BedWalkIn), HUD state 10, SetMarkerUsed (MarkerFree reads FurnitureRef), the missing-idle warnings.
    A.FurnitureBaseIdle = FindIdle(G, Who, Furniture, 0);
    A.SitSleepState = bBedMarker ? 7 : 2;
    const int64 Entry = FindIdle(G, Who, Furniture, 0);
    if (!A.FurnitureBaseIdle || !Entry || !NvStartIdle(G, Who, Entry)) { A.SitSleepState = 0; A.FurnitureRef = 0; return false; }
    A.Pos = Marker; A.Rot.Z = Heading;
    G.Changed(Who, ENvRefChange::Moved); Trace(G,Who,TEXT("furniture-enter")); return true;
}
void SetPackage(UNvGame& G, int64 Who, int64 Next, bool bInitializeLocation)
{
    FNvRefState& S = G.Ref(Who);
    if (S.CurrentPackage == Next) return;
    const int64 Old = S.CurrentPackage;
    if (const auto* P = Package(G,Old)) Event(G,Who,Old,P->Data.OnChange);
    if (S.Patrol.IsSet()) { const FNvPatrol& Pa = S.Patrol.GetValue(); if (Pa.Refs.IsValidIndex(Pa.Index) && G.PatrolRefUser.FindRef(Pa.Refs[Pa.Index]) == Who) G.PatrolRefUser.Remove(Pa.Refs[Pa.Index]); S.Patrol.Reset(); }   // ~PatrolActorPackageData 0x009f2a70: the held patrol point is given back
    if (S.Sandbox.IsSet()) { const FNvSandbox& Sb = S.Sandbox.GetValue(); if (Sb.Target) ReserveMarker(G, Sb.Target, Sb.Marker, false); S.Sandbox.Reset(); }   // ~SandBoxActorPackageData 0x009f3a70: the picked reference's marker is given back
    S.CurrentPackage=Next; S.Talk.Reset(); S.PackageIdleIndex=-1; S.bPathAsk=false; S.Guard.Reset(); S.BedChairs.Reset(); S.WantFurniture=0; S.EatItem=0; S.bAnimDone=false; S.PackageTarget=0; S.Escorted.Reset(); S.AcquireList.Reset();   // MiddleHighProcess_SetupNewPackage 0x00915400: m_pCurrentWeapon 0, SetAnimationComplete(false), SetTarget(0) (fix: a new package kept the old target), ClearPackageObjectList (+0x330 0x008da600)
    S.PackageStep=0; S.bPackageDone=false; S.MoveVel=FVector::ZeroVector; S.bMoveRun=false; S.MoveMarker=-1; S.PackageStartPos=S.Pos;
    // A seated actor stays seated when its package changes: the new package's travel step stands it up when its place is elsewhere (HighProcess 008e7c70: sit state 4 / 9 and not at the location -> get up).
    if ((S.SitSleepState == 4 || S.SitSleepState == 9) && S.FurnitureRef && S.FurnitureBaseIdle) { if (S.CurrentIdle != S.FurnitureBaseIdle) NvStartIdle(G,Who,S.FurnitureBaseIdle); }
    else { S.FurnitureRef=0; S.SitSleepState=0; S.FurnitureBaseIdle=0; S.FurnitureMarker=-1; S.CurrentIdle=0; S.IdleClip.Reset(); ++S.IdleSerial; }
    const auto* P=Package(G,Next); if (!P) return;
    if (bInitializeLocation && P->Data.PackageType == 6 && P->Data.Location1.Num() && P->Data.Location1[0].Type == 0)
    {
        // src: LowProcess::SetMobileObjectState 0090c3e0: initial travel package location is applied before high-process initialization.
        FNvRefState& T=G.Ref(P->Data.Location1[0].Value);
        if (T.bLoaded)
        {
            S.Pos=T.Pos; S.Cell=T.Cell; S.World=T.World;
            if (T.BaseSig == TEXT("FURN")) EnterFurniture(G,Who,T.Id,-1,true);   // port: 0x00972d30 ProcessLists_PlaceActorsinBedsOrChairs part: a loaded sitter goes in by the quick placer
            G.Changed(Who,ENvRefChange::Moved);
        }
    }
    Event(G,Who,Next,P->Data.OnBegin); Trace(G,Who,TEXT("begin"));
}

// ================================================================ package procedures
// Every package type runs a fixed list of steps ("procedures"); the actor's process keeps the index of the step it is on and SetProcessTarget(+1) moves on.
// src: exe data 0x011a3ff0 (49 pointers to int lists) and 0x011a3fbc (49 byte counts), read as plain data from the installed FalloutNV.exe; the row index is
//      PACKAGE_PROCEDURE_TYPE (include/PACKAGE_PROCEDURE_TYPE.h). Step 0 = travel to the package location, 54 = done (lowprocess.cpp switch on DAT_011a3ff0[type][state]).
const TArray<int32>& ProcList(int32 Index)
{
    static const TArray<TArray<int32>> T = {
        {0,54},{0,1,54},{0,2,54},{0,3,54},{0,4,1,54},{0,5,1,54},{13,6,54},{0,13,6,54},{17,14,13,7,54},{3,7,54},
        {0,49,13,12,54},{8,15,34,41,54},{9,54},{14,2,54},{16,54},{18,54},{19,54},{0,20,54},{15,9,54},{10,54},
        {15,21,54},{22,54},{0,2,13,54},{0,23,54},{24,54},{25,54},{0,3,1,54},{14,27},{3,0,28,54},{29,54},
        {0,30,54},{31,54},{34,54},{48,36,54},{37,54},{38,54},{39,54},{0,42,54},{44,54},{0,45,54},
        {46,10,54},{47,54},{21,41,54},{21,41,54},{3,0,50,54},{6,54},{51,54},{52,54},{53,54} };
    static const TArray<int32> None;
    return T.IsValidIndex(Index) ? T[Index] : None;
}
// The form type number of a form (the index of its record signature in the game's form type list).
int32 FormTypeOf(UNvGame& G, int64 Form)
{
    const FString Sig = Form ? G.FormSig(Form) : FString();
    if (!Sig.IsEmpty()) for (int32 I = 1; I < 121; ++I) if (Sig == GNvFormTypeNames[I]) return I;
    return 0;
}
// port: 0x006777b0 TESPackage ComputePackageFlags full: the package's procedure list by its type. LinkedRef = the actor's linked reference (the function's argument).
//   Find (0): no target -> list 1 (travel, wander) when the location has a radius, else 0 (travel). A target (PTDT: 0 reference, 1 object id, 2 object type, 3 linked
//   reference) whose value is set: an NPC (form type 0x2a; object type 0xe) -> list 22; a thing to activate (form types 0x15, 0x1b, 0x1c, 0x20, 0x21, 0x25, 0x26, 0x27,
//   0x2b; for an object id all but 0x1b; object types 1, 6, 10, 11, 0xf) -> list 2; another object id / object type -> list 26; else list 3. A target with no value:
//   the game leaves the index as it was (its start value is not read): none here (-1).
//   Follow (1): a target -> list 7 when the second location is a linked reference or has a value, else 45; no target -> none.
//   Escort (2): a target that is an NPC or a creature (reference base, linked reference base, object id; object types 0xe / 0xf) -> list 8, else 9; no target -> none.
int32 ProcIndex(UNvGame& G, const NvForms::FPackage& P, int64 LinkedRef)
{
    const NvForms::FPackage::FTarget* T = P.Target1.Num() ? &P.Target1[0] : nullptr;
    auto BaseType = [&](int64 Ref) { return Ref ? FormTypeOf(G, G.Ref(Ref).Base) : 0; };
    auto Activates = [](int32 Ft, bool bWith1b) { return Ft == 0x15 || (bWith1b && Ft == 0x1b) || Ft == 0x1c || Ft == 0x20 || Ft == 0x21 || Ft == 0x25 || Ft == 0x26 || Ft == 0x27 || Ft == 0x2b; };
    switch (P.PackageType)
    {
    case 5: return 1; case 6: return 0; case 3: return 5; case 4: return 4; case 15: return 10; case 7: return 27; case 8: return 28; case 16: return 44;
    case 9: return 30; case 10: return 32; case 12: return 37; case 13: return 38; case 14: return 41;
    case 18: return 12; case 28: return 10; case 20: return 13; case 21: return 11; case 23: return 20; case 26: return 21; case 27: return 25; case 29: return 31; case 22: return 19;
    case 24: return 15; case 30: return 33; case 31: return 36; case 32: return 39; case 33: return 40; case 34: return 42; case 35: return 43; case 36: return 46;   // the run-time types too (26 get up, 28 conversation)
    case 0:
    {
        if (!T) return P.Location1.Num() && P.Location1[0].Radius != 0 ? 1 : 0;
        if (!T->Value) return -1;
        bool bActivate = false;
        switch (T->Type)
        {
        case 0: { const int32 Ft = BaseType(T->Value); if (Ft == 0x2a) return 22; bActivate = Activates(Ft, true); break; }
        case 3: if (LinkedRef) { const int32 Ft = BaseType(LinkedRef); if (Ft == 0x2a) return 22; bActivate = Activates(Ft, true); } break;
        case 1: { const int32 Ft = FormTypeOf(G, T->Value); if (Ft == 0x2a) return 22; if (!Activates(Ft, false)) return 26; bActivate = true; break; }
        case 2: if (T->Value == 0xe) return 22; if (T->Value != 1 && T->Value != 6 && T->Value != 10 && T->Value != 11 && T->Value != 0xf) return 26; bActivate = true; break;
        default: break;
        }
        return bActivate ? 2 : 3;
    }
    case 1: if (!T) return -1; return P.Location2.Num() && (P.Location2[0].Type == 6 || P.Location2[0].Value) ? 7 : 45;
    case 2:
    {
        if (!T) return -1;
        bool bActor = false;
        switch (T->Type)
        {
        case 0: { const int32 Ft = BaseType(T->Value); bActor = Ft == 0x2a || Ft == 0x2b; break; }
        case 3: { const int32 Ft = BaseType(LinkedRef); bActor = Ft == 0x2a || Ft == 0x2b; break; }
        case 1: { const int32 Ft = FormTypeOf(G, T->Value); bActor = Ft == 0x2a || Ft == 0x2b; break; }
        case 2: bActor = T->Value == 0xe || T->Value == 0xf; break;
        default: break;
        }
        return bActor ? 8 : 9;
    }
    default: return 0;      // src: 006777b0: no list for the type -> "not a valid package": list 0 and the type becomes travel (6)
    }
}
double GameNumber(UNvGame& G, const TCHAR* Name) { double V = 0; if (!G.Script.GameSetting(Name, V)) NvGmstDefault(Name, V); return V; }
void StopMove(UNvGame& G, FNvRefState& S) { if (!S.MoveVel.IsZero()) { S.MoveVel = FVector::ZeroVector; G.Changed(S.Id, ENvRefChange::Anim); } }
const TArray<int32>& CurrentList(UNvGame& G, const FNvRefState& S);   // below: the current package's step list (the talk package's too)
// port: 0x0091ecf0 MiddleHighProcess SetProcessTarget (HighProcess vtable +0x288) + 0x009119b0 LowProcess::SetProcessTarget part: the step index + N, below 0 -> 0, past the
//   list -> its last step. Left out: the run-once package's own index (+0x20c / +0x220: no run-once package here); the step-54 events run in RunProcedure on the next update.
void Advance(UNvGame& G, FNvRefState& S, int32 N)
{
    StopMove(G, S); S.MoveMarker = -1; S.bPathAsk = false; S.PackageStep = FMath::Max(0, S.PackageStep + N);
    const int32 Count = CurrentList(G, S).Num(); if (Count && S.PackageStep >= Count) S.PackageStep = Count - 1;
}
void NextStep(UNvGame& G, FNvRefState& S) { Advance(G, S, 1); }
// ---- turning (DetailedActorPathHandler)
constexpr double OneDegree = 0.01745329238474369;                                      // src: exe data 0x01023128 (double)
double WrapPi(double A) { A = FMath::Fmod(A + PI, 2.0 * PI); if (A < 0) A += 2.0 * PI; return A - PI; }   // WrapValueToRange(-pi, pi)
// port: 0x004b13c0 GetDirectionAngle full: y != 0: atan(x / y), + pi when y < 0; y == 0: pi/2 when x > 0, else 3 pi/2 (a zero direction too). The caller wraps it.
double DirAngle(double X, double Y) { return Y != 0 ? FMath::Atan(X / Y) + (Y < 0 ? PI : 0.0) : (X > 0 ? 1.5707963705062866 : 4.71238899230957); }
// src: Character vtable +0x354 = Character_GetTurningSpeed 0x008d3290 -> game setting fCharacterDefaultTurningSpeed (exe default 90.0, runtimeFloatSettingDefault217)
double MaxRotation(UNvGame& G) { return GameNumber(G, TEXT("fCharacterDefaultTurningSpeed")); }
// port: 0x004b15e0 GetAngleDelta full: the turn from Start to Target and its side (+1 / -1 / 0); -pi = exe data 0x0101ff58
double AngleDelta(double Start, double Target, double& Dir)
{
    double D = Target - Start; Dir = 0;
    if (D != 0) { Dir = 1; if (D < 0) { if (D > -PI) Dir = -1; else D += 6.2831855; } else if (D > 3.1415927) { Dir = -1; D = 6.2831855 - D; } }
    return D;
}
// port: 0x009e7610 TurnTowardGoalAngle part: the goal into 0..2pi; a turn starts when the actor is off by more than 1 degree (exe data 0x010923dc; force 0x010923e4 = 1 degree;
//   a path transition while running (move mode 0x200) 0x010923e0 = 30 degrees); its side (+0xdd), the goal (+0x68, wrapped to -pi..pi), the turn animation's minimum time
//   (+0x94 = fActorTurnAnimMinTime, exe default 0.3). Left out: the turret test (no actor here is a turret), the mover's Date reset.
bool StartTurn(UNvGame& G, FNvRefState& S, double Goal, bool bForce, bool bPathTransition)
{
    if (Goal < 0) Goal = FMath::Fmod(Goal + 6.2831854820251465, 6.2831854820251465); else if (Goal >= 6.2831854820251465) Goal = FMath::Fmod(Goal, 6.2831854820251465);
    double Dir = 0; const double Abs = FMath::Abs(AngleDelta(S.Rot.Z, Goal, Dir));
    const double Eps = bForce ? 0.01745329238474369 : (bPathTransition && S.bMoveRun) ? 0.5235987901687622 : 0.01745329238474369;
    if (Abs <= Eps) return false;
    S.bTurnPositive = Dir > 0; S.bTurning = true; S.TurnGoal = float(WrapPi(Goal)); S.TurnAnimTime = float(GameNumber(G, TEXT("fActorTurnAnimMinTime")));
    return true;
}
// port: 0x009e7d70 DetailedActorPathHandler_UpdateRotation full (state 6 of NoPathUpdate 0x009e16e0: the actor turns in place, the frame's move is zero): off by more than 1 degree ->
//   step = max rotation x 1 degree x dt x scale (an NPC: in combat fAICombatTurnSpeedScale 2.5, else fAITurnSpeedScale 1.5; a creature fCreatureCombatTurnSpeedScale / fCreatureTurnSpeedScale
//   1.25, all ini [Pathfinding]; src: units.json g_011f2b10 / g_011f2c10 / g_011f2ac4 / g_011f2ad8 _arg0 names, _arg1 defaults read from the exe); a step past the goal lands on it; the turn ends (+0xdc off) on the goal once the minimum time is used up. The turn-left / -right move-mode
//   bits (0x10 / 0x20) are the drawing side's (no turn animation is drawn yet).
void UpdateRotation(UNvGame& G, FNvRefState& S, float Dt)
{
    double Cur = WrapPi(S.Rot.Z);
    const double Off = WrapPi(S.TurnGoal - Cur);
    bool bAtGoal = true;
    if (FMath::Abs(Off) > OneDegree)
    {
        const bool bCreature = S.BaseSig == TEXT("CREA");
        const double Step = MaxRotation(G) * OneDegree * Dt * (bCreature ? (S.bInCombat ? NvIniNumber(TEXT("Pathfinding"), TEXT("fCreatureCombatTurnSpeedScale"), 1.25) : NvIniNumber(TEXT("Pathfinding"), TEXT("fCreatureTurnSpeedScale"), 1.25)) : (S.bInCombat ? NvIniNumber(TEXT("Pathfinding"), TEXT("fAICombatTurnSpeedScale"), 2.5) : NvIniNumber(TEXT("Pathfinding"), TEXT("fAITurnSpeedScale"), 1.5)));
        if (Step > FMath::Abs(Off)) Cur = S.TurnGoal;
        else { Cur += S.bTurnPositive ? Step : -Step; bAtGoal = false; }
    }
    else Cur = S.TurnGoal;
    if (bAtGoal && S.TurnAnimTime <= 0) S.bTurning = false;
    S.TurnAnimTime -= Dt;
    S.Rot.Z = float(Cur); G.Changed(S.Id, ENvRefChange::Moved);
}
// port: 0x008bb5c0 Actor_RequestRotate + 0x009dce80 ActorMover::RequestRotateActor part: an actor that is not sitting / sleeping turns in place to the heading
//   (DetailedActorPathHandler::TurnToAngle 0x009e0930 -> TurnTowardGoalAngle). Left out: the not-loaded-area branch (a heading set at once), the anim-priority byte.
void RequestRotate(UNvGame& G, FNvRefState& S, double Heading, bool bForce)
{
    if (S.SitSleepState != 0) return;
    S.Walk.Reset(); StopMove(G, S);
    StartTurn(G, S, Heading, bForce, false);
}
// One frame of walking toward Goal. True = there: within Arrive of it, or at the end of a whole route to it.
// The route is the game's own navmesh search (NvNavmesh.cpp); the walk along it is the tether of the game's path handler. See U_PackagePath for what is left.
bool WalkTo(UNvGame& G, int64 Who, const FVector& Goal, int64 Cell, int64 World, double Arrive, bool bRun, float Dt)
{
    FNvRefState& S = G.Ref(Who);
    if (S.bTurning) { UpdateRotation(G, S, Dt); StopMove(G, S); return false; }         // the mover's frame: NoPathUpdate state 6, the actor turns in place, no move this frame
    const bool bSameSpace = S.Cell == Cell || (World && S.World == World);
    const double Dist = (Goal - S.Pos).Size();
    if (bSameSpace && Dist <= Arrive) { StopMove(G, S); S.Walk.Reset(); return true; }
    // src: Actor_GetCurrentSpeed 008a0b10 (state flag 0x200 = running -> GetRunSpeed 00884eb0, else GetWalkSpeed 00884dc0); GamePlayFormulas GetActorWalkSpeed 00647d10 = SpeedMult (AV 21) * 0.01 * fMoveBaseSpeed,
    //      GetActorRunSpeed 00647f00 = walk * fMoveRunMult. The worn body armour's penalty is applied; crippled legs and sneaking are not (U_WalkMods in NvHud.cpp).
    double Speed = G.Av(Who, NvAv::SpeedMult) * 0.01 * GameNumber(G, TEXT("fMoveBaseSpeed")) * (1.0 - G.ArmorMovePenalty(Who));
    if (bRun) Speed *= GameNumber(G, TEXT("fMoveRunMult"));
    if (!S.Walk || S.Walk->Goal != Goal || S.Walk->GoalCell != Cell || S.Walk->GoalWorld != World)
    {   // a new goal: ask for the route once (src: actor.cpp PathToLocation 008b3880 -> SetupPathingRequest 009dbc90: goal, cell, world, the arrival radius)
        S.Walk = MakeShared<FNvWalk>(); FNvWalk& K = *S.Walk; K.Goal = Goal; K.GoalCell = Cell; K.GoalWorld = World; K.Arrive = float(Arrive);
        if (NvNav::WalkerOf(G, Who, K.Walker)) NvNav::FindPath(G, { S.Pos, S.Cell, S.World }, { Goal, Cell, World }, K.Walker, float(Arrive), K.Path);
        else K.Path.Why = TEXT("the actor's width is not known (no skeleton bound box, or wider than 100 units)");
        const bool bTransition = !S.MoveVel.IsZero();                                     // m_bPathFlag5: taken as "the actor was already walking" (its setter, detailedactorpathhandler.cpp:3448, not traced: U_PathTurn)
        if (K.Path.bFound)
        {   // src: 0x009e0470 (a new path): the goal angle = toward the tether; no path transition: at the path's start the actor turns in place to it (StartTurningToAngle), else it takes it at once
            K.Tether = K.Path.Legs[0].Nodes[0].Pos; const FVector F = K.Tether - S.Pos;
            if (F.Size() * 0.949999988079071 > FMath::Abs(F.Z) && !bTransition && StartTurn(G, S, FMath::Atan2(F.X, F.Y), false, false)) { StopMove(G, S); return false; }   // DAT_0107d1b8 (0.95, the steepness test)
        }
    }
    FNvWalk& K = *S.Walk;
    if (K.bStuck) { StopMove(G, S); return false; }
    FVector Target = Goal; bool bLegEnd = false; double EndSq = 0;
    if (!K.Path.bFound)
    {   // no route (U_PackagePath): the old straight line inside one space, nothing across spaces
        if (!bSameSpace) { StopMove(G, S); G.NotePartial(TEXT("AI package"), *FString::Printf(TEXT("partial: no route to a place in another cell (%s); the actor stays"), *K.Path.Why)); return false; }
        G.NotePartial(TEXT("AI package"), *FString::Printf(TEXT("partial: no navmesh route (%s); the actor walks the straight line"), *K.Path.Why));
    }
    else
    {
        const NvNav::FLeg& L = K.Path.Legs[K.Leg]; const int32 N = L.Nodes.Num();
        // src: DetailedActorPathHandler UpdatePathing 009e3d50: the tether point runs ahead on the curve in steps of 0.1; it moves on when the actor is close to it (within the larger of
        //      2 x this frame's move and half the actor's radius: 009e27e0, exe data 0x01011588 = 0.5), has passed it, or the curve turns back
        if (int32(K.Param) + 1 >= N) K.Tether = L.Nodes.Last().Pos;
        else
        {
            const FVector Fwd(FMath::Sin(S.Rot.Z), FMath::Cos(S.Rot.Z), 0);
            const double MoveSq = FMath::Square(Speed * double(Dt)), TargetSq = FMath::Max(MoveSq * 4.0, FMath::Square(double(K.Walker.Radius) * 0.5));
            double Dot = 0, AheadDot = 0, Sq = 0;
            auto Measure = [&]() { FVector To = K.Tether - S.Pos; To.Z = 0; const FVector Ahead = NvNav::PointAt(L, K.Param + 0.1f) - K.Tether; Dot = FVector::DotProduct(Fwd, To); AheadDot = FVector::DotProduct(Ahead, To); Sq = To.SizeSquared(); };
            Measure();
            if (Dot < 0 || AheadDot < 0 || Sq < TargetSq)
            {
                if (N - 1 <= K.Param) { K.Param = float(N - 1); K.Tether = L.Nodes.Last().Pos; }
                else
                {
                    double LastDot = Dot; K.Param += 0.1f; K.Tether = NvNav::PointAt(L, K.Param); Measure();
                    for (int32 Guard = 0; Guard < 100000; ++Guard)
                    {
                        if (N - 1 <= K.Param) { K.Param = float(N - 1); break; }
                        if (Dot < 0 || AheadDot < 0) { if (Dot < LastDot) break; } else if (Sq >= TargetSq) break;
                        LastDot = Dot; K.Param += 0.1f; K.Tether = NvNav::PointAt(L, K.Param); Measure();
                    }
                }
            }
        }
        Target = K.Tether;
        // src: DetailedActorPathHandler (the block that sets the handler's end distance, squared): the larger of radius x radius and 0.1; 6400 when the path ends at a teleport door (exe data 0x01092470);
        //      1600 for a path that stops short (exe data 0x0108b8bc)
        bLegEnd = int32(K.Param) + 1 >= N;
        EndSq = L.Door ? 6400.0 : L.bIncomplete ? 1600.0 : FMath::Max(Arrive * Arrive, 0.1);
        // A whole route that is already walked stays walked (ActorMover::IsPathingComplete 0x009dcd40): the handler steers the actor no more. Needed when the route ends
        // farther than the arrival radius from the goal (a furniture marker off the navmesh): the caller's turn in place was undone by the heading step below on every call.
        if (bLegEnd && !L.Door && !L.bIncomplete && K.Leg == K.Path.Legs.Num() - 1)
        {
            const FVector Left = L.Nodes.Last().Pos - S.Pos;
            if (Left.SizeSquared2D() <= EndSq && FMath::Abs(Left.Z) < 180.0) { StopMove(G, S); return true; }
        }
    }
    FVector D = Target - S.Pos; const double Rise = D.Z;
    if (K.Path.bFound) D.Z = 0;                                                            // on a route the speed is over the ground; the height comes from the navmesh under the actor (U_PackagePath (5))
    const double Len = D.Size();
    if (!K.Path.bFound && Len > 1e-6)
    {   // no route (U_PackagePath): the straight line, as before
        const double Step = FMath::Min(Speed * double(Dt), Len); const FVector Dir = D / Len;
        S.Pos += Dir * Step; K.Travelled += float(Step);
        if (!FMath::IsNearlyZero(Dir.X) || !FMath::IsNearlyZero(Dir.Y)) S.Rot.Z = FMath::Atan2(Dir.X, Dir.Y);   // heading: 0 faces +y, clockwise (the game's facing is (sin z, cos z))
        S.MoveVel = Dir * Speed; S.bMoveRun = bRun; G.Changed(Who, ENvRefChange::Moved);
    }
    else if (K.Path.bFound && Len > 1e-6)
    {
        const NvNav::FLeg& PL = K.Path.Legs[K.Leg];
        // port: 0x009e4450 PathAngles::GetPathAngles part: the last branch (no look-at target): toward the curve point 0.1 past the tether's parameter (the tether when the leg has no nodes);
        //   the heading = GetDirectionAngle of that direction, the looking angle 0. Only a SWIMMING actor (Actor::IsSwimming 0x005a2030) keeps its heading on a steep
        //   direction (length x 0.95 <= |z|): no swimming state here, so that rule is off (it was applied to every actor before 2026-11-20).
        //   Left out: the m_bPathFlag3 / m_bHasPathingSolution branches (handler flags with no state here: U_PathTurn), the look-at target branch.
        const FVector Dest = PL.Nodes.Num() ? NvNav::PointAt(PL, K.Param + 0.1f) : K.Tether; const FVector ToDest = Dest - S.Pos;
        const double PathHeading = DirAngle(ToDest.X, ToDest.Y), PathLooking = 0.0;
        // port: 0x009e4800 DetailedActorPathHandler_UpdateHeading full: turn toward the path heading by at most max rotation x 1 degree x dt x 3 x scale; scale (max rotation over 45, exe data
        //   0x010357e8) = the angle to the look-ahead point (the tether, or the curve point a walk / run speed's distance ahead: FindPointOnPath) over pi/2 (0x01064f50), clamped to
        //   0.025 (0x010313d4) .. 1; a turn wider than the step slows the move: 0.05 over 2.7 rad (0x01092498), 0.1 over 2.0, 0.2 over 1.6 (0x0106efa0), 0.5 within the actor's radius of the
        //   path's last node (FUN_008be1b0 = the cached radius: the walker's radius here).
        const double Cur = WrapPi(S.Rot.Z), Head = WrapPi(PathHeading);
        double Turn = WrapPi(Head - Cur), Mult = 0, NewHeading = Head;
        if (FMath::Abs(Turn) >= OneDegree)
        {
            double Scale = 1.0;
            if (MaxRotation(G) > 45.0)
            {
                const double TetherDist = (K.Tether - S.Pos).Size(), Look = Speed;          // the run speed with move mode 0x200, else the walk speed: Speed is already that
                FVector Ahead = K.Tether; if (TetherDist < Look) Ahead = NvNav::PointAtDistance(PL, K.Param, float(Look - TetherDist));
                const FVector To = Ahead - S.Pos;
                Scale = FMath::Clamp(FMath::Abs(WrapPi(DirAngle(To.X, To.Y) - Cur)) / 1.5707963267948966, 0.025000000372529030, 1.0);
            }
            const double MaxTurn = MaxRotation(G) * OneDegree * Dt * 3.0 * Scale;
            if (FMath::Abs(Turn) > MaxTurn)
            {
                if (FMath::Abs(Turn) > 2.700000047683716) Mult = 0.05;
                else if (FMath::Abs(Turn) > 2.0) Mult = 0.1;
                else if (FMath::Abs(Turn) > 1.600000023841858) Mult = 0.2;
                else if ((S.Pos - PL.Nodes.Last().Pos).SizeSquared2D() < double(K.Walker.Radius) * K.Walker.Radius) Mult = 0.5;
            }
            Turn = FMath::Clamp(Turn, -MaxTurn, MaxTurn);
            NewHeading = Cur + Turn;
        }
        // UpdateHeading's last two steps. m_fPathValue18 = |turn| is only stored (written, saved, reset: no reader found by name in the decompile): not kept here.
        // port: 0x009e4c60 UpdateLookingAngle full: the looking angle (rotation x) moves toward the path's looking angle by at most dt x 1.30899691581726 (exe double
        //   0x010924a0 = 75 degrees a second), the way GetAngleDelta 0x004b15e0 (full) gives; then ClampLookAngle 0x00931d90 part: under -1.55334305763245 (exe double
        //   0x0108a7f0) -> -1.553343 (exe float 0x0108a7ec), over 1.553343 (exe float 0x0108a7f8) -> that. Left out: the smaller limit of sit / sleep states 1..5.
        {
            double Delta = PathLooking - double(S.Rot.X), Dir = 0;
            if (Delta != 0)
            {
                Dir = 1;
                if (Delta < 0) { if (Delta > -3.14159274101257) Dir = -1; else Delta += 6.2831855; }   // src: exe double 0x0101ff58
                else if (Delta > 3.1415927) { Dir = -1; Delta = 6.2831855 - Delta; }
            }
            const double Look = FMath::Min(FMath::Abs(Delta), double(Dt) * 1.30899691581726) * Dir + double(S.Rot.X);
            S.Rot.X = Look < -1.55334305763245 ? -1.553343f : Look > 1.553343 ? 1.553343f : float(Look);
        }
        // port: 0x009e0a00 UpdateMovementState part (lines 4521-4539): the heading is set, the frame's move x Mult when Mult > 0, then turned by the heading: the actor moves the way it faces.
        //   The frame's move = the walk / run speed x dt here (the animation's own move is the drawing side's).
        S.Rot.Z = float(NewHeading);
        const FVector Fwd(FMath::Sin(NewHeading), FMath::Cos(NewHeading), 0);
        const double Step = Speed * double(Dt) * (Mult > 0 ? Mult : 1.0);
        S.Pos += Fwd * Step; K.Travelled += float(Step);
        { double Z = 0; if (NvNav::GroundZ(G, { S.Pos, S.Cell, S.World }, Z)) S.Pos.Z = Z; else S.Pos.Z += Rise * (Step / Len); }
        S.MoveVel = Fwd * Speed * (Mult > 0 ? Mult : 1.0); S.bMoveRun = bRun;
        G.Changed(Who, ENvRefChange::Moved);
    }
    else if (K.Path.bFound) StopMove(G, S);                                                // standing on the tether point
    if (!K.Path.bFound) return (Goal - S.Pos).Size() <= Arrive;
    // the end distance is taken over the ground, with the height window of the game's own goal test (0x006cc5e0: xy distance under the radius and under 180 apart in height)
    const FVector ToEnd = K.Path.Legs[K.Leg].Nodes.Last().Pos - S.Pos;
    if (!bLegEnd || ToEnd.SizeSquared2D() > EndSq || FMath::Abs(ToEnd.Z) >= 180.0) return false;
    const NvNav::FLeg& L = K.Path.Legs[K.Leg];
    if (L.Door)
    {   // src: ActorMover::EndOfCurrentPathCheck 009dc980: a path that ends at a teleport door activates it (the actor goes through), then the next stretch is walked
        const int64 Want = K.Leg + 1 < K.Path.Legs.Num() ? K.Path.Legs[K.Leg + 1].Space : 0;
        S.bFadeMove = false;
        const bool bThrough = G.Activate(L.Door, Who);
        if (S.bFadeMove)
        {   // src: 0x009dc980: activation failed but the actor is fading (its script moved it: MoveToMarkerWithFade) -> the path is cleared and asked again from where it stands
            S.Walk.Reset(); return false;   // bFadeMove stays set for the caller to see; the next door activation clears it
        }
        if (!bThrough || (S.World ? S.World : S.Cell) != Want)
        {   // locked with no key, or the door's own script did not send the actor through
            K.bStuck = true; StopMove(G, S); G.NotePartial(TEXT("AI package"), TEXT("partial: a door on the route did not let the actor through (locked, or its own script decides); the actor stands at it")); return false;
        }
        ++K.Leg; K.Param = 0;
        if (K.Leg >= K.Path.Legs.Num()) { S.Walk.Reset(); return false; }                  // the route is used up: the next frame asks again from where the actor stands
        K.Tether = K.Path.Legs[K.Leg].Nodes[0].Pos;
        return false;
    }
    StopMove(G, S);
    if (L.bIncomplete) { G.NotePartial(TEXT("AI package"), TEXT("partial: the navmesh route stops short of the place; the actor stands at its end")); return false; }
    return true;                                                                           // the whole route is walked: the game's "pathing complete" (0x009dc980)
}
// port: 0x00571600 TESObjectREFR::GetBoundingRadius full: the base object's bound size, 0 with no base. port: 0x0050ebf0 TESBoundObject_GetBoundSize full: the length of
//   (OBND corner 1 - corner 2) (the two short vectors at +0x24 / +0x2a) * DAT_01011588 (src: FalloutNV.exe .rdata double at file offset 0xc0ff88 = 0.5).
// A base object's bound box (OBND: two corners of three shorts, TESBoundObject +0x24 / +0x2a). False = the record has none.
bool ObjectBounds(UNvGame& G, int64 Base, FVector& Lo, FVector& Hi)
{
    FNvRecord B; FString E;
    if (Base && G.Reader->ReadRecord(Base, B, E)) for (const FNvField& F : B.Fields) if (F.Signature == TEXT("OBND") && F.Bytes.Num() >= 12)
    {
        int16 V[6]; for (int32 I = 0; I < 6; ++I) V[I] = int16(F.Bytes[I * 2] | (F.Bytes[I * 2 + 1] << 8));
        Lo = FVector(V[0], V[1], V[2]); Hi = FVector(V[3], V[4], V[5]); return true;
    }
    return false;
}
double BoundSize(UNvGame& G, int64 Base)
{
    static TMap<int64, double> Cache; if (const double* C = Cache.Find(Base)) return *C;
    FVector Lo, Hi;
    return Cache.Add(Base, ObjectBounds(G, Base, Lo, Hi) ? (Lo - Hi).Size() * 0.5 : 0.0);   // ponytail: one cache for the session; a live reload with changed bounds keeps the old size
}
// port: 0x00676390 P070Package::IsWithinPackageLocation part (the radius; left out: U_PackageArrive): the location's own radius; when it is 0: XMarker 0x3b / XMarkerHeading 0x34
//   -> 20; an actor -> its bound size + 20; another reference -> bound size + 20, or + 0 for form types 21, 27, 32, 33; an editor location -> 10; still 0 -> the engine
//   setting g_011cde98 (default 100: generated/global_object_initializers2.cpp). Each sum is cut to an int.
// The calendar's day of the month as the run-once list keeps it (Calendar::GetDayOfMonth 0x00867d60 = the GameDay global, stored in one byte).
uint8 GameDayByte(UNvGame& G) { bool bFound = false; return uint8(int32(G.Script.GetGlobal(G.GlobalByName(TEXT("GameDay")), bFound))); }
// port: 0x00567790 TESObjectREFR_GetOwner part: the reference's own owner, else its teleport partner's, else its cell's (SetCellOwnership, else the CELL record's XOWN).
//   Left out: the encounter zone's owner and the furniture / form type gates before the cell's owner.
int64 RefOwner(UNvGame& G, const FNvRefState& S)
{
    if (S.Owner) return S.Owner;
    if (S.TeleportRef && G.Ref(S.TeleportRef).Owner) return G.Ref(S.TeleportRef).Owner;
    if (const int64* O = G.CellOwners.Find(S.Cell)) return *O;
    FNvRecord R; FString E; NvForms::FCell C;
    return S.Cell && G.Reader->ReadRecord(S.Cell, R, E) && NvForms::NvReadCell(*G.Reader, R, C, E) ? C.Owner : 0;
}
// port: 0x005785e0 TESObjectREFR_IsAnOwner full: no owner = anyone; the owner is the actor's base = yes; the owner is a faction: only with "use faction" (asked for, or the
//   faction's flag 0x200, TESFaction_GetAllowSell 0x00578770 = FACT DATA second flag byte, bit 2) and the actor in that faction; anything else = no.
bool IsAnOwner(UNvGame& G, const FNvRefState& Thing, int64 Actor, bool bUseFaction)
{
    const int64 Owner = RefOwner(G, Thing);
    if (!Owner) return true;
    if (!Actor) return false;
    if (Owner == G.Ref(Actor).Base) return true;
    FNvRecord R; FString E; NvForms::FFaction F;
    if (!G.Reader->ReadRecord(Owner, R, E) || R.Signature != TEXT("FACT") || !NvForms::NvReadFaction(*G.Reader, R, F, E)) return false;
    if (F.Flags2 & 0x02) bUseFaction = true;
    return bUseFaction && G.FactionRank(Actor, Owner) >= 0;
}
// port: 0x0090d480 (lock) full / 0x0090d570 (unlock) full, the two callbacks HighProcess::UpdateActorStateWithOptions 0x008e5e90 runs over every reference within 5000 units
//   of the actor (TESDataHandler::GetReferencesInArea 0x0046f280; part: here the active references of the actor's cell / worldspace): a living actor, a DOOR, the actor
//   an owner of it (with "use faction" for a teleport door when unlocking; when locking: a teleport door that leads outside, or the actor not in an interior), and the
//   door has lock data -> TESObjectREFR_Lock 0x00569250 / _UnLock 0x005692a0.
//   Left out: the temporary-public flag on the door's cell and its teleport cell (TeleportableReference 0x0043a210: nothing here reads it, no trespass rules).
void PackageDoors(UNvGame& G, int64 Who, bool bLock)
{
    const FNvRefState& A = G.Ref(Who);
    if (A.bDead) return;
    const float Reach = 5000.f;   // src: float at exe 0x01030020 (5000.0), pushed twice at 0x008e5e90 +0x11a0 / +0x121a
    for (const int64 Id : G.GetActiveRefs())
    {
        FNvRefState& D = G.Ref(Id);
        if (!D.bLoaded || D.BaseSig != TEXT("DOOR") || (A.World ? D.World != A.World : D.Cell != A.Cell) || FVector::Dist(D.Pos, A.Pos) > Reach) continue;
        const bool bTeleport = D.TeleportRef != 0;
        bool bLeadsOutside = false;   // TeleportableReference::GetTeleportWorldspace 0x0043a320: the linked door's cell has a worldspace
        if (bLock && bTeleport) { FNvLocation To; FString E; bLeadsOutside = G.Reader->ReadLocation(D.TeleportRef, To, E) && To.WorldId != 0; }
        const bool bUseFaction = bLock ? bTeleport && (bLeadsOutside || !A.Cell || !G.IsInteriorCell(A.Cell)) : bTeleport;
        if (!IsAnOwner(G, D, Who, bUseFaction) || !D.bHasLock || D.bLocked == bLock) continue;
        D.bLocked = bLock;
        if (bLock) D.LockFlags |= 1; else { D.LockFlags &= ~1; D.LockDifficulty = 0; }   // LockExtraData::SetLocked 0x00430a90 (ExtraLock::Lock 0x00569280 / Unlock 0x00517360): flag bit 0; unlocking clears the difficulty field
        G.Changed(Id, ENvRefChange::Lock);
    }
}

double ArriveRadius(UNvGame& G, const NvForms::FPackage::FLoc& L, int64 Target)
{
    double Radius = L.Radius;
    if (Radius != 0) return Radius;
    if (L.Type == 3) Radius = 10;
    else if (Target)
    {
        const FNvRefState& T = G.Ref(Target);
        const bool bNoExtra = T.BaseSig == TEXT("ACTI") || T.BaseSig == TEXT("CONT") || T.BaseSig == TEXT("STAT") || T.BaseSig == TEXT("SCOL");   // form types 21, 27, 32, 33. src: 0x15 = activator in InitHavok 005768b0; the others: doc https://github.com/xNVSE/NVSE (GameForms.h form type list; not confirmed in the game code)
        Radius = (T.Base == 0x34 || T.Base == 0x3b) ? 20 : FMath::Max(0, int32(BoundSize(G, T.Base)) + (bNoExtra ? 0 : 20));   // src: 00676390: target base DAT_011ca248 (XMarkerHeading 0x34) or DAT_011ca244 (XMarker 0x3b) -> 20
    }
    return Radius == 0 ? 100 : Radius;
}
// The walk to a furniture's free marker and the sit-down (the furniture steps of HighProcess::ProcessActivate 0x008e9640, as Travel and the sandbox use them).
// 1 = seated in it; 0 = on the way, turning or sitting down; -1 = no free marker; -2 = no entry idle for the marker (the actor stands at it).
int32 FurnitureApproach(UNvGame& G, int64 Who, int64 Target, bool bRun, float Dt)
{
    FNvRefState& S = G.Ref(Who); const FNvRefState& T = G.Ref(Target);
    if (S.FurnitureRef == Target) return S.SitSleepState == 4 || S.SitSleepState == 9 ? 1 : 0;   // states 1..3 / 6..8 = still sitting / lying down
    if (S.FurnitureRef && (S.SitSleepState == 4 || S.SitSleepState == 9)) { BeginStandUp(G, Who); return 0; }   // src: 0092a9b0: another furniture and seated -> get up first
    if (S.MoveMarker < 0) S.MoveMarker = ClosestFreeMarker(G, Who, Target);
    const FFurn* Fu = Furn(G, T.Base);
    if (S.MoveMarker < 0 || !Fu) return -1;
    if (S.bTurning && !S.Walk) return 0;   // the turn in place below runs in the mover's frame (NvTickPackages; ActorMover::Update_009dc120)
    if (!WalkTo(G, Who, MarkerPos(T, Fu->Markers[S.MoveMarker]), T.Cell, T.World, 20.0, bRun, Dt)) return 0;   // src: 008e9640 CallPathMgr(&FurnitureMarker, cell, world, 20.0f, marker heading)
    // port: 0x00921350 UpdateFurnitureAlignment part (from HighProcess::ProcessActivate 0x008e9640, at the furniture and not seated): Actor_RequestRotate 0x008bb5c0 to the marker
    //   heading; no turn needed = aligned -> post-anim action SIT_SLEEP (4) -> SitOrSleep 0x009213e0 (EnterFurniture). Left out: the Actor_CanMove 0x008843a0 branch
    //   (SetFurnitureHeading at once), the one stop frame (m_sBoundDataValue) before the first alignment.
    if (StartTurn(G, S, double(Fu->Markers[S.MoveMarker].Heading) + T.Rot.Z, false, false)) return 0;
    const int32 M = S.MoveMarker; S.MoveMarker = -1;
    return EnterFurniture(G, Who, Target, M) ? 0 : -2;
}
// Step 0: travel to the package location.
// src: lowprocess.cpp case 0 of the procedure switch (within the package location -> SetProcessTarget(+1); an XMarkerHeading target or an editor location sets the heading);
//      HighProcess::ProcessActorMovement 008e7c70 (seated and not there -> get up; path to the place; run when the package says Always Run 0x2000, else HighProcess 008daa20: walk unless in combat);
//      MiddleHighProcess TryUseFurniture 0092a9b0 + HighProcess::ProcessActivate 008e9640 (a furniture target: closest free marker, path to it with radius 20, then sit);
//      package.cpp IsWithinPackageLocation 00676390 (the radius rules; a furniture target counts as reached when the actor sits in it).
void Travel(UNvGame& G, int64 Who, const FPackageData& P, float Dt)
{
    FNvRefState& S = G.Ref(Who);
    if (P.Data.Location1.IsEmpty()) { NextStep(G, S); return; }                    // src: 00676390: no location -> within
    const auto& L = P.Data.Location1[0];
    const bool bRun = (P.Data.GeneralFlags & 0x2000) != 0 || S.bInCombat;          // src: TESPackage::GetAlwaysRun 0067a480; 008daa20 returns run (0x201) in combat, walk (0x101) otherwise for this caller
    int64 Target = 0; FVector Goal = S.Pos; int64 Cell = S.Cell, World = S.World;
    switch (L.Type)                                                                 // src: include/PACK_LOC_TYPE.h; LocationDescriptor::ResolveLocationReference 0067f2a0
    {
    case 0: Target = L.Value; break;                                                // near reference
    case 6: Target = S.LinkedRef; break;                                            // near linked reference
    case 2: Goal = S.PackageStartPos; break;                                        // near current location: where the actor was when the package began
    case 3: { FNvLocation Home; FString E; if (!G.Reader->ReadLocation(Who, Home, E) || !Home.HasPosition) { NextStep(G, S); return; } Goal = Home.GamePosition; Cell = Home.CellId; World = Home.WorldId; break; }   // near editor location: the actor's own placed position
    default: StopMove(G, S); G.NotePartial(TEXT("AI package"), TEXT("partial: package location types in cell (1), object id (4) and object type (5) are not resolved; the actor stays")); return;
    }
    const bool bSeated = S.SitSleepState == 4 || S.SitSleepState == 9;
    if (L.Type == 0 || L.Type == 6)
    {
        const FNvRefState& T = G.Ref(Target);
        if (!Target || !T.bLoaded) { NextStep(G, S); return; }
        Goal = T.Pos; Cell = T.Cell; World = T.World;
        if (T.BaseSig == TEXT("FURN"))
        {
            const int32 Result = FurnitureApproach(G, Who, Target, bRun, Dt);
            if (Result == 1) NextStep(G, S);                                                       // seated in it = at the location (0x00676390)
            else if (Result == -1) { G.NotePartial(TEXT("AI package"), TEXT("partial: no free marker on the package furniture")); NextStep(G, S); }   // src: 008e9640: no free marker -> SetProcessTarget(+1)
            else if (Result == -2) { G.NotePartial(TEXT("AI package"), TEXT("partial: no entry idle for this marker; the actor stands at it")); NextStep(G, S); }
            return;
        }
    }
    const double Radius = ArriveRadius(G, L, Target);
    if (FVector::Dist(S.Pos, Goal) > Radius && bSeated) { BeginStandUp(G, Who); return; }          // src: 008e7c70: sit state 4 / 9 and not within the package radius -> Unk_106 (get up)
    if (!WalkTo(G, Who, Goal, Cell, World, Radius, bRun, Dt)) return;
    // port: 0x008e5e90 HighProcess::UpdateActorStateWithOptions part (arrived, not a furniture): stop; an XMarkerHeading target (DAT_011ca248 = 0x34) or an editor location (type 3), not sitting:
    //   Actor_RequestRotate(target z, or the actor's editor z (vfn_16c), false); the step moves on.
    if (Target && G.Ref(Target).Base == 0x34) RequestRotate(G, S, G.Ref(Target).Rot.Z, false);
    else if (L.Type == 3) { FNvLocation Home; FString E; if (G.Reader->ReadLocation(Who, Home, E)) RequestRotate(G, S, Home.RotationRadians.Z, false); }
    const int64 Arrived = S.CurrentPackage; const uint32 ArrivedFlags = P.Data.GeneralFlags; const bool bNoDuration = !P.Data.HasSchedule || P.Data.Schedule.Duration == 0, bTravel = P.Data.PackageType == 6;
    NextStep(G, S);   // the game's order: the step moves on, then the run-once list, then the doors
    // port: 0x008e5e90 part (same branch): a once-per-day package (flag 0x400) of type 6 (travel) with no schedule duration goes on the actor's run-once list with today's
    //   day of the month (Actor_SetRunOnceExtraPackage 0x008bc750 full, vtable +0x28c -> list add 0x0041d700), so the pick skips it for the rest of the day.
    if ((ArrivedFlags & 0x400) && bNoDuration && bTravel) S.RunOnce.Add(Arrived, GameDayByte(G));
    // port: 0x008e5e90 part (same branch, after the step moves on): a package with flag 0x20 (TESPackage::GetLockDoorsAtLocation 0x00670f40) locks, one with flag 0x100
    //   (GetUnlockDoorsAtLocation 0x00670f60) unlocks the doors round the actor. Left out of this branch: the pathing-failed side (must-reach packages are forced to
    //   re-check), the weapon put away (GetForceUnequipWeapon 0x00441b00), the "once per arrival" process flag of the lock.
    if (ArrivedFlags & 0x20) PackageDoors(G, Who, true);
    if (ArrivedFlags & 0x100) PackageDoors(G, Who, false);
}
// ================================================================ patrol (procedure 44; PatrolActorPackageData, patrolpackage.cpp + the process' patrol states)
static FNvUnproven U_Patrol(TEXT("AI"), TEXT("patrol packages: the parts not ported"), TEXT("todo: 0x0092b030 MiddleHighProcess_ProcessPatrolTravelingToNextRef: left out: a furniture patrol point (TryUseFurniture 0x0092a9b0), the idle marker's own idles while waiting (process vtable call in 0x0092b570 for IDLM points), the early arrival while still walking (path over 92.5 percent done, no door, a point with no wait time), the run / walk choice by distance for always-run packages, the low-process version for unloaded actors (LowProcess::ProcessPatrol 0x009121e0)"));
// A patrol point's record data and place: the live reference when loaded, else its record (a point in another cell).
struct FPatrolPoint { bool bOk = false; FVector Pos = FVector::ZeroVector; double RotZ = 0; int64 Cell = 0, World = 0, Base = 0, Linked = 0; NvForms::FRef Data; };
FPatrolPoint PatrolPoint(UNvGame& G, int64 Ref)
{
    FPatrolPoint P; if (!Ref) return P;
    FNvRecord R; FString E;
    if (G.Reader->ReadRecord(Ref, R, E)) NvForms::NvReadRef(*G.Reader, R, P.Data, E);
    const FNvRefState& S = G.Ref(Ref);
    if (S.bLoaded) { P.bOk = true; P.Pos = S.Pos; P.RotZ = S.Rot.Z; P.Cell = S.Cell; P.World = S.World; P.Base = S.Base; P.Linked = S.LinkedRef; return P; }
    FNvLocation L;
    if (!G.Reader->ReadLocation(Ref, L, E) || !L.HasPosition) return P;
    P.bOk = true; P.Pos = L.GamePosition; P.RotZ = L.RotationRadians.Z; P.Cell = L.CellId; P.World = L.WorldId; P.Base = P.Data.Base; P.Linked = P.Data.LinkedRef;
    return P;
}
// port: 0x00437ab0 ExtraPatrolRefInUseData::GetCanBeUsedBy part (+ ExtraDataList_GetPatrolRefCanBeUsedBy 0x0042f3d0 full): a point nobody holds, or held by this actor, is free;
//   so is one whose holder is gone, dead, disabled / deleted, restrained or unconscious (the hold is dropped). Left out: the holder's process level test.
bool PatrolPointFree(UNvGame& G, int64 Point, int64 Who)
{
    const int64* User = G.PatrolRefUser.Find(Point);
    if (!User || *User == Who) return true;
    const FNvRefState& U = G.Ref(*User);
    if (!U.bLoaded || U.bDead || U.bDisabled || U.bDeleted || U.bRestrained || U.bUnconscious) { G.PatrolRefUser.Remove(Point); return true; }
    return false;
}
// port: 0x009f30d0 PatrolActorPackageData::SetPatrolRefIndex full (+ ClearReservedPatrolRef 0x009f2b30 full, ExtraDataList_SetPatrolRefInUse 0x0042f300 full): no chain or
//   no loop = the index is just stored; else the index is clamped, and the new point is taken only when it is free: the old hold goes, the new one is set.
bool PatrolSetIndex(UNvGame& G, int64 Who, FNvPatrol& P, int32 Index)
{
    if (P.Refs.IsEmpty() || !P.bLoops) { P.Index = Index; return true; }
    Index = FMath::Clamp(Index, 0, P.Refs.Num() - 1);
    if (!PatrolPointFree(G, P.Refs[Index], Who)) return false;
    if (P.Refs.IsValidIndex(P.Index)) G.PatrolRefUser.Remove(P.Refs[P.Index]);
    G.PatrolRefUser.Add(P.Refs[Index], Who); P.Index = Index;
    return true;
}
// port: 0x009f2ea0 PatrolActorPackageData::AdvanceToNextReference full: one step along the chain in the current direction. At the end: a repeating patrol (PKPT byte 0)
//   on a closed chain jumps to the loop's start; on an open chain it turns round; a patrol that does not repeat goes to point 0 and reports the end (false).
//   bApply: the new point must be free (SetPatrolRefIndex); when it is not and no other point of the chain is free either, the step is taken without the test.
bool PatrolAdvance(UNvGame& G, int64 Who, FNvPatrol& P, bool bRepeat, bool bApply)
{
    int32 Idx = P.Index; bool bResult = true; const int32 N = P.Refs.Num();
    if (P.bForward)
    {
        if (++Idx == N)
        {
            if (!bRepeat) { Idx = 0; bResult = false; }
            else if (P.bLoops) Idx = P.LoopStart;
            else { Idx = N == 1 ? 0 : Idx - 2; P.bForward = !P.bForward; }
        }
    }
    else if (--Idx == -1)
    {
        if (!bRepeat || P.bLoops) { Idx = 0; bResult = false; }
        else { Idx = N == 1 ? 0 : 1; P.bForward = !P.bForward; }
    }
    if (!bApply) { P.Index = Idx; return bResult; }
    if (Idx != P.Index && !PatrolSetIndex(G, Who, P, Idx))
    {
        int32 Free = N - 1;
        for (int32 I = 0; I < N; ++I) if (I != P.Index && !PatrolPointFree(G, P.Refs[I], Who)) --Free;
        if (Free <= 0) return PatrolAdvance(G, Who, P, bRepeat, false);
    }
    return bResult;
}
// port: 0x009f31c0 PatrolActorPackageData::SelectClosestPatrolPoint full: from point 0, forward: the chain is walked once; the free point with the smallest flat
//   distance to the given place is taken (the game compares the point BEFORE each step); the direction ends forward.
void PatrolSelectClosest(UNvGame& G, int64 Who, FNvPatrol& P, bool bRepeat, const FVector& At)
{
    const int32 N = P.Refs.Num();
    PatrolSetIndex(G, Who, P, 0); P.bForward = true;
    if (!P.Refs.IsValidIndex(P.Index)) return;
    FVector Pt = PatrolPoint(G, P.Refs[P.Index]).Pos;
    double Best = TNumericLimits<float>::Max(); int32 Winner = 0; bool bFound = false;   // src: DAT_01016970 (FLT_MAX)
    for (int32 I = 0; I < N; ++I)
    {
        const int32 Prev = P.Index; const FVector Orig = Pt;
        PatrolAdvance(G, Who, P, bRepeat, false);
        if (!P.Refs.IsValidIndex(P.Index)) break;
        if (!PatrolPointFree(G, P.Refs[P.Index], Who)) continue;
        Pt = PatrolPoint(G, P.Refs[P.Index]).Pos;
        const double D = FVector::DistSquaredXY(Orig, At);
        if (D < Best) { Best = D; Winner = Prev; bFound = true; }
    }
    if (bFound) PatrolSetIndex(G, Who, P, Winner);
    P.bForward = true;
}
// port: 0x009f2ba0 PatrolActorPackageData::Init full + 0x009f2da0 (the chain) full + 0x009f2d40 GetPatrolReference full: the first point is the package's location
//   reference, else the actor's linked reference; the chain follows the points' linked references until one comes round again: a repeating patrol notes the loop and
//   where it starts, any other patrol takes that point once more and ends. A repeating patrol then starts at the point closest to the actor. No point = no patrol.
bool PatrolInit(UNvGame& G, int64 Who, const FPackageData& Pk, FNvPatrol& P)
{
    const FNvRefState& S = G.Ref(Who);
    const bool bRepeat = Pk.Data.PatrolRepeatable.IsSet() && Pk.Data.PatrolRepeatable.GetValue() != 0;
    P = FNvPatrol();
    int64 Ref = Pk.Data.Location1.Num() && Pk.Data.Location1[0].Type == 0 ? int64(Pk.Data.Location1[0].Value) : 0;
    if (!Ref) Ref = S.LinkedRef;
    while (Ref)
    {
        P.Refs.Add(Ref);
        Ref = PatrolPoint(G, Ref).Linked;
        if (!Ref) break;
        const int32 Seen = P.Refs.IndexOfByKey(Ref);
        if (Seen != INDEX_NONE) { if (!bRepeat) P.Refs.Add(Ref); else { P.bLoops = true; P.LoopStart = Seen; } break; }
    }
    if (P.Refs.IsEmpty()) return false;
    if (bRepeat) PatrolSelectClosest(G, Who, P, true, S.Pos);
    return true;
}
// port: 0x0092acd0 MiddleHighProcess_ProcessPatrol part, the three states of a loaded actor:
//   0 (0x0092adb0 full): the patrol data is made (Init); none -> the package is done; then the travel to the current point starts.
//   start travel (0x0092ae20 part): no point -> done; the arrive radius is the default package radius (25, GetPackageDefaultFloat 0x006e25d0) or the package's, whichever
//     is larger; an idle marker (IDLM, form type 0x30) uses 10; an idle marker or an XMarkerHeading (0x34) is reached facing its own heading.
//   1 travelling (0x0092b030 part): walk; pathing failed -> the travel starts again; arrived -> the at-point behaviour.
//   start at point (0x0092b460 part + LowProcess::HandlePatrolArrival 0x00912960 full): the wait clock restarts; the point's idle (INAM) plays and its script runs.
//   2 at the point (0x0092b570 part): once the point's wait time (XPRD) is over and no idle plays: the next point (AdvanceToNextReference); the chain's end -> the
//     package step moves on. Left out: U_Patrol.
void PatrolStep(UNvGame& G, int64 Who, const FPackageData& Pk, float Dt)
{
    FNvRefState& S = G.Ref(Who);
    const bool bRepeat = Pk.Data.PatrolRepeatable.IsSet() && Pk.Data.PatrolRepeatable.GetValue() != 0;
    if (!S.Patrol.IsSet()) { FNvPatrol New; if (!PatrolInit(G, Who, Pk, New)) { StopMove(G, S); Advance(G, S, 1); return; } S.Patrol = New; }
    FNvPatrol& P = S.Patrol.GetValue();
    const int64 Ref = P.Refs.IsValidIndex(P.Index) ? P.Refs[P.Index] : 0;
    if (!Ref) { StopMove(G, S); S.Patrol.Reset(); Advance(G, S, 1); return; }
    const FPatrolPoint Pt = PatrolPoint(G, Ref);
    if (!Pt.bOk) { StopMove(G, S); G.NotePartial(TEXT("AI package"), TEXT("partial: a patrol point has no place (its record could not be read); the actor stays")); return; }
    const bool bIdleMarker = G.FormSig(Pt.Base) == TEXT("IDLM");
    if (P.State == 0) { S.PackageTarget = Ref; P.State = 1; }
    if (P.State == 1)
    {
        const double DefaultRadius = 25.0;   // src: TESPackage::GetPackageDefaultFloat 0x006e25d0 = the float at exe 0x0119e4bc (25.0)
        const double Radius = bIdleMarker ? 10.0 : FMath::Max(DefaultRadius, Pk.Data.Location1.Num() ? double(Pk.Data.Location1[0].Radius) : 0.0);   // src: 0x0092ae20: 10 for form type 0x30
        const bool bRun = (Pk.Data.GeneralFlags & 0x2000) != 0 || S.bInCombat;
        if (S.Walk && S.Walk->bStuck) { S.Walk.Reset(); return; }                     // DidPathingFail -> the travel to the point starts again (vtable +0x858)
        if (!WalkTo(G, Who, Pt.Pos, Pt.Cell, Pt.World, Radius, bRun, Dt)) return;
        if ((bIdleMarker || Pt.Base == 0x34) && StartTurn(G, S, Pt.RotZ, false, false)) return;   // PathingRequest::SetTargetAngle(the point's z)
        P.Elapsed = 0.f; P.State = 2;
        if (Pt.Data.PatrolIdle) NvStartIdleAnimation(G, Who, Pt.Data.PatrolIdle);
        if (Pt.Data.PatrolScript.Num()) { FNvRecord R; R.Fields = Pt.Data.PatrolScript; for (const auto& Prog : NvScr::ProgramsFromRecord(*G.Reader, R)) if (!Prog->IsEmpty()) G.RunResult(Prog, Ref, Who); }
        return;
    }
    StopMove(G, S);
    P.Elapsed += Dt;
    if (P.Elapsed < (Pt.Data.HasPatrol ? Pt.Data.PatrolIdleTime : 0.f) || (S.CurrentIdle && !NvIdleFinished(S))) return;
    if (!PatrolAdvance(G, Who, P, bRepeat, true)) { G.PatrolRefUser.Remove(Ref); S.Patrol.Reset(); Advance(G, S, 1); return; }
    P.State = 0;
}

// ================================================================ head-track targets (HighProcess +0x3f8 refs / +0x410 flags)
}   // namespace (the head-track slots are used by NvDialogue / NvScriptWorld)
// port: 0x00600950 IdleAnimationManager::FindIdleFormForObject part: the idle tree's pick for the actor and a target (FindIdle above). Left out: the replay delay list (AnimData +replayDelays).
int64 NvFindIdleForObject(UNvGame& G, int64 Who, int64 Target) { return G.Reader ? FindIdle(G, Who, Target, 0) : 0; }
// A game setting from the plugins, else the exe initializer's default (Default here = that default, cited at each use).
static double GameSettingOr(UNvGame& G, const TCHAR* Name, double Default) { double V = Default; if (!G.Script.GameSetting(Name, V)) V = Default; return V; }
// port: 0x00900ec0 HighProcess::SetPreviousReference full (slot 0: its flag is always set) + 0x00900f00 / 0x00900f50 / 0x00900fa0 / 0x00901050 / 0x009010a0 (slots 1-5)
//   + 0x00900ff0 HighProcess_SetHeadTrackTarget (any slot) part: the flag = a target is set. Left out: RefreshTargetState 0x009014d0 (it caches the top target and resets
//   a detection flag: no detection here) and TESObjectREFR SetTargetingState (a save-game mark).
void NvSetHeadTrack(UNvGame& G, int64 Who, int32 Slot, int64 Target)
{
    FNvRefState& S = G.Ref(Who); S.HeadTrack[Slot] = Target; S.bHeadTrack[Slot] = Slot == 0 || Target != 0;
}
// port: 0x00901120 ClearCachedTargetReferences (slot 1) / 0x00901190 (2) / 0x00901200 (3, no restore) / 0x00901230 RestorePreviousReference (4) / 0x009012a0 (5) part: restore = the
//   cleared target becomes the default one (slot 0; its flag is left as it is) and the hold clock (vtable +0x268) = fAIHoldDefaultHeadTrackTimer. Left out: RefreshTargetState (above).
void NvClearHeadTrack(UNvGame& G, int64 Who, int32 Slot, bool bRestore)
{
    FNvRefState& S = G.Ref(Who); const int64 Prev = S.HeadTrack[Slot];
    S.HeadTrack[Slot] = 0; S.bHeadTrack[Slot] = false;
    if (bRestore && Slot != 3) { S.HeadTrack[0] = Prev; S.HeadTrackClock = float(GameSettingOr(G, TEXT("fAIHoldDefaultHeadTrackTimer"), 10.0)); }   // src: exe initializer 0x011cdbb8 fAIHoldDefaultHeadTrackTimer (default 10.0, exe data 0x01017b78)
}
// port: 0x009015f0 HighProcess::GetPrimaryTargetReference full: the highest slot whose flag is set.
int64 NvHeadTrackTarget(const FNvRefState& S) { for (int32 i = 5; i >= 0; --i) if (S.bHeadTrack[i]) return S.HeadTrack[i]; return 0; }
namespace {
// port: 0x00901400 HighProcess::HasNoPendingEntriesAndExpired full: no slot 1-5 set and the hold clock has run out.
static bool HeadTrackNeedRefresh(const FNvRefState& S) { for (int32 i = 5; i > 0; --i) if (S.bHeadTrack[i]) return false; return S.HeadTrackClock < 0; }

// ================================================================ dialogue packages: the dialogue package (type 15) and the talk package it builds (type 28)
// The chain (read in the decompile and the exe bytes, 2026-11-15): step 49 of the dialogue package (0x008e8600) -> Actor_InitiateDialogueFromPackage 0x008b19c0 saves the actor's
// package and puts a talk package in its place (steps 0, 49, 13, 12, 54; it starts on 49) -> its step 49 walks the actor to the player and activates the player (ProcessActivate
// 0x008e9640) -> TESNPC::Activate 0x00607990 sets the saved package's step to 4 (54, done) and opens the talk menu (LocalDialogMenu::Create 0x00761a20: our NvStartConversation)
// -> the menu's close (0x00762160) calls the speaker's Actor_EndDialogue 0x008b1070 (the saved package comes back: InitPackageFromExtraData 0x00913250) and a forced re-check.
static FNvUnproven U_DialoguePackage(TEXT("AI"),TEXT("dialogue packages: the parts not ported"),TEXT("todo: 0x008e8600 HighProcess::vfn_840: the say-to branch (dialogue data byte +0x18: walk within the PTDT count, ProcessDialogueTopic) and the talk package's branches for a target that is not the player (0x008ec460 conversation node, 0x009ee0a0 DialoguePackage_Speak, the partner's own talk package in 0x008b19c0: such a talk is not started here); the PKDD flag and type values -> the package's no-headtrack (+0x10), do-not-control-target (+0x11) and say-to (+0x18) bytes (PkgDialogue constructor, not read: a package whose PKDD flags or type are not 0 is not started); second package locations; 0x008e9640 ProcessActivate: the far-player end (process byte +0x364, mover 0x008b3bb0), the special idle (FindSpecialIdletoPlay), the screen fade test; 0x00607990 TESNPC::Activate: hostility, combat, knocked, teammate branches, IsCurrentlyDetected and the one-line greeting (TESTopic_IsRemappedRumors 0x00619df0), the force-idle post-anim actions, the run-once day list (vfn_28c); 0x008da420 CanStartConversation: IsTargetIn360View, the height test (0x00885560 against exe data 0x01016408 / 0x0104ee98 / 0x01073828), the process values sMode and pProcessData; 0x008b1070 Actor_EndDialogue: the talking-activator extra, the process-list move, lip files, the weapon restores; 0x00676e40: the bound size and the setting-804 height rule; player +0x224 (the talk aimed at the player, set by 0x005c8a30: its reader IsImportantConversationRunning 0x00969860 is not ported)"));
bool ActorSig(const FString& Sig) { return Sig == TEXT("NPC_") || Sig == TEXT("CREA"); }
bool IsBlocking(int32 Type) { return (Type >= 18 && Type <= 25) || (Type >= 27 && Type <= 29) || (Type >= 31 && Type <= 36); }   // port: 0x00678610 TESPackage::IsPackageBlockingGreeting full
int32 CurrentType(UNvGame& G, const FNvRefState& S) { if (S.Talk) return 28; const auto* P = Package(G, S.CurrentPackage); return P ? P->Data.PackageType : -1; }
const TArray<int32>& CurrentList(UNvGame& G, const FNvRefState& S)
{
    if (S.Talk) return ProcList(10);                                              // src: 0x006777b0: type 28 -> list 10 (0, 49, 13, 12, 54)
    static const TArray<int32> None; const auto* P = Package(G, S.CurrentPackage); return P ? ProcList(ProcIndex(G, P->Data, S.LinkedRef)) : None;
}
// port: 0x005a1210 Script_GetCurrentAIProcedureConditionFunction part: an actor with a package: its step's procedure code (DAT_011a3ff0[list][step]) -> the script
//   number (the exe switch: jump table 0x005a1690 and its doubles); a Sandbox step (42): its data's state 3 -> by the picked thing (floats 0x010357c8: none 45, sit 48,
//   sleep 8, eat 10, wander 7, idle marker 46, talk 4), states 0..2 -> 45 / 21 / 0 (floats 0x010357b8), no data -> 45 (double 0x010357e8). Left out: the flee package's
//   (type 18) "fleeing" test (0x00981990 -> code 10).
bool CurrentAIProcedure(UNvGame& G, int64 Who, double& Out)
{
    Out = 0.0;
    const FNvRefState& S = G.Ref(Who);
    const TArray<int32>& List = CurrentList(G, S);
    if (!(Who == NvPlayerRef || ActorSig(S.BaseSig)) || List.IsEmpty()) return true;
    static const TMap<int32, int32> Num = { {0,0},{1,7},{2,1},{3,2},{4,8},{5,10},{6,11},{7,12},{8,14},{9,13},{10,16},{11,18},{12,4},{13,3},{14,19},{15,15},{16,5},{17,20},{18,9},
        {20,6},{22,21},{23,22},{24,23},{25,24},{27,27},{28,28},{29,29},{30,30},{31,31},{32,32},{33,33},{34,34},{35,35},{36,36},{37,37},{38,38},{39,39},{40,40},{41,47},
        {43,46},{44,41},{47,44},{49,43},{50,42},{51,49},{52,50},{54,17} };
    const int32 Code = List[FMath::Clamp(S.PackageStep, 0, List.Num() - 1)];
    if (Code == 42)
    {
        static const float ByThing[7] = { 45, 48, 8, 10, 7, 46, 4 }, ByState[3] = { 45, 21, 0 };
        Out = 45.0;
        if (S.Sandbox.IsSet())
        {
            const FNvSandbox& Sb = S.Sandbox.GetValue();
            if (Sb.State == 3) { if (uint32(Sb.Procedure + 1) < 7) Out = ByThing[Sb.Procedure + 1]; }
            else if (Sb.State >= 0 && Sb.State < 3) Out = ByState[Sb.State];
        }
        return true;
    }
    const int32* N = Num.Find(Code); Out = N ? *N : -1.0;
    return true;
}
// The location reference of a package (LocationDescriptor::ResolveLocationReference 0x0067f2a0 for "near reference" 0 and "near linked reference" 6; other types: none here).
int64 LocationRef(const FNvRefState& S, const NvForms::FPackage& P)
{
    if (P.Location1.IsEmpty()) return 0;
    return P.Location1[0].Type == 0 ? int64(P.Location1[0].Value) : P.Location1[0].Type == 6 ? S.LinkedRef : 0;
}
bool IsMarker(const FNvRefState& R) { return R.Base == 0x34 || R.Base == 0x3b; }   // DAT_011ca248 XMarkerHeading 0x34 / DAT_011ca244 XMarker 0x3b
// port: 0x0091aca0 TargetProcess::MiddleHighProcess_SetTargetForPackage part: a package with a target; the target = the process's vfn_810 (not read: only target type 0, a specific
//   reference, is taken: the PTDT value); a loading target is dropped; the target's position is kept. Left out: a deleted target's reference pointer, TESObjectREFR_SetTargeted.
int64 AcquireSearch(UNvGame& G, int64 Who, const NvForms::FPackage& P);   // below (acquire)
bool AcquireTake(UNvGame& G, int64 Who, const FNvRefState::FAcquire& A);
int64 FindTarget(UNvGame& G, int64 Who, const NvForms::FPackage& P)
{
    FNvRefState& S = G.Ref(Who); S.PackageTarget = 0;
    if (P.Target1.Num() && P.Target1[0].Type == 3 && S.LinkedRef && G.Ref(S.LinkedRef).bLoaded) { S.PackageTarget = S.LinkedRef; S.PackageTargetPos = G.Ref(S.LinkedRef).Pos; return S.PackageTarget; }   // SetTargetData: a linked reference target
    if (P.Target1.Num() && (P.Target1[0].Type == 1 || P.Target1[0].Type == 2)) { if (const int64 R = AcquireSearch(G, Who, P)) { S.PackageTarget = R; S.PackageTargetPos = G.Ref(R).Pos; } return S.PackageTarget; }
    if (P.Target1.IsEmpty() || P.Target1[0].Type != 0) return 0;
    const FNvRefState& T = G.Ref(P.Target1[0].Value); if (!T.bLoaded) return 0;
    S.PackageTarget = T.Id; S.PackageTargetPos = T.Pos; return T.Id;
}
const NvForms::FPackage* TalkSource(UNvGame& G, const FNvRefState& S) { const auto* P = S.Talk ? Package(G, S.Talk->From) : nullptr; return P ? &P->Data : nullptr; }
// port: 0x008bb520 TES::Actor_RequestRotate (a point) part: the heading toward the point, then the heading form (our RequestRotate). Left out: Actor_CanMove 0x008843a0, the process's
//   effect-caster / +0x2ac test, ActorMover::RequestRotateActor 0x009dce20 (the point form, not read).
void RequestRotateTo(UNvGame& G, FNvRefState& S, const FVector& At)
{
    const FVector D = At - S.Pos; if (D.SizeSquared2D() > 0) RequestRotate(G, S, FMath::Atan2(D.X, D.Y), false);
}
uint32 Flags(UNvGame& G, int64 Id);   // below (the PKDT general flags)
// port: 0x009130f0 LowProcess::SavePackageToExtraData part: a current package without flag 0x800 is saved with its step and target. Left out: the actor package data (the procedure's own state).
void SavePackage(UNvGame& G, FNvRefState& S)
{
    if (!S.CurrentPackage || (Flags(G, S.CurrentPackage) & 0x800)) return;
    S.SavedPackage = S.CurrentPackage; S.SavedStep = S.PackageStep; S.SavedTarget = S.PackageTarget;
}
// The fresh package state of BaseProcess::SetCurrentPackageAndTarget 0x008d08b0 + HighProcess::ResetCurrentPackage 0x008da8b0 (target 0: +0x12c).
void FreshState(UNvGame& G, FNvRefState& S)
{
    S.PackageIdleIndex = -1; S.PackageStep = 0; S.bPackageDone = false; S.MoveVel = FVector::ZeroVector; S.bMoveRun = false; S.MoveMarker = -1; S.PackageStartPos = S.Pos;
    S.PackageTarget = 0; S.Walk.Reset(); S.EatItem = 0; S.bAnimDone = false;   // 0x00915400 (the MiddleHighProcess part of 0x008da8b0): m_pCurrentWeapon 0, SetAnimationComplete(false)
}
// port: 0x00913250 LowProcess::InitPackageFromExtraData part: the saved package becomes current with its target and step (a step past its list -> 0) and is removed; none -> the
//   process has no package. The step is set as it is (SetPackageInfoState): a saved step 54 does not run the step-54 events again.
//   Left out: UpdateCurrentPackage (not read), TESForm::Revert, the saved complete / mode / condition flags and actor package data.
void RestoreSaved(UNvGame& G, int64 Who)
{
    FNvRefState& S = G.Ref(Who);
    S.Talk.Reset(); S.CurrentPackage = S.SavedPackage; FreshState(G, S);
    if (S.SavedPackage)
    {
        S.PackageTarget = S.SavedTarget;
        const int32 Count = CurrentList(G, S).Num();
        S.PackageStep = S.SavedStep >= Count ? 0 : S.SavedStep;
        S.bPackageDone = Count && CurrentList(G, S)[S.PackageStep] == 54;
        S.SavedPackage = 0; S.SavedTarget = 0; S.SavedStep = 0;
    }
    G.Changed(Who, ENvRefChange::Package); Trace(G, Who, TEXT("restore-saved"));
}
bool CanProcessActor(UNvGame& G, int64 Who, bool bForce, float Dt);   // below (the re-check)
// port: 0x008b1070 MatchActor::Actor_EndDialogue part: a current talk package: the speaker (+0xb0) gets its saved package back (process +0x214 ClearRunOncePackage: no run-once
//   here; +0x714 InitPackageFromExtraData). The target's talk package is ended too when it has one (the player never has). Head tracking (exe order: vtable +0x650 then +0x624):
//   the speaker's dialogue target is cleared with restore and the talk's target becomes its default target; with no talk package the actor's own dialogue target (+0x674(4))
//   does the same. Left out: the actor float set to 1.0 next to it (field not named), the target side for an NPC target (never started here), see U_DialoguePackage.
void EndDialogue(UNvGame& G, int64 Who)
{
    FNvRefState& S = G.Ref(Who);
    if (!S.Talk) { const int64 T = S.HeadTrack[4]; NvClearHeadTrack(G, Who, 4, true); NvSetHeadTrack(G, Who, 0, T); return; }
    const FNvTalk K = *S.Talk;
    NvClearHeadTrack(G, K.Speaker, 4, true); NvSetHeadTrack(G, K.Speaker, 0, K.Target);
    RestoreSaved(G, K.Speaker == Who ? Who : K.Speaker);
    if (K.Target != NvPlayerRef && K.Target != K.Speaker && G.Ref(K.Target).Talk) RestoreSaved(G, K.Target);
}
// port: 0x00881680 Actor_EndInterruptPackage full order, part: (not a talk run-once) Actor_EndDialogue first; then a current package that blocks greetings: leave combat,
//   StopPackage (+0x234), InitPackageFromExtraData (+0x714), no package and not clearing data -> CanProcessActor (+0x24, not forced); a stop at the end.
//   Left out: player +0x208 (the overheard talk), the run-once package (none here), the trespass count (type 0x17), MarkAsUnmodified.
void EndInterruptPackage(UNvGame& G, int64 Who, bool bNotRunOnceDialogue)
{
    if (!bNotRunOnceDialogue) EndDialogue(G, Who);
    FNvRefState& S = G.Ref(Who);
    if ((S.CurrentPackage || S.Talk) && IsBlocking(CurrentType(G, S)))
    {
        S.bInCombat = false;
        RestoreSaved(G, Who);
        if (!S.CurrentPackage) CanProcessActor(G, Who, false, 0.f);
        StopMove(G, S);                                                           // Actor_EndMovement 0x0087faa0
    }
}
// port: 0x008b19c0 MatchActor::Actor_InitiateDialogueFromPackage part: the target (found when there is none); a talking activator target: left out (no partner); the partner's own
//   talk ends (vtable +0x288, when it is not the actor); the talk package is built (constructor 0x009edd80: speaker = the actor, target = the partner) with the package's flags,
//   location, topic and target (CopyAllFlags 0x0067a1b0, type 28, procedure list 10); the actor's package is saved (+0x710) and the talk put in its place
//   (Actor_PutCreatedPackage 0x0087eac0 with (0, true): flag 0x800, leave combat, SetCurrentPackageAndTarget, fresh state); its step becomes 1 (+0x280 != 1 -> +0x238(1), exe bytes
//   0x008b1e28..0x008b1e4a); the target is set (+0x12c). A partner that is not the player is not started (U_DialoguePackage). Left out: player +0x224, ClearData x2,
//   EffectSetting_SetLight 0x0057bd60, the process Start (+0x90 = 0x00924080: a location lookup, nothing kept).
bool InitiateDialogue(UNvGame& G, int64 Who, int64 From, const NvForms::FPackage& P)
{
    FNvRefState& S = G.Ref(Who);
    if (!S.PackageTarget) FindTarget(G, Who, P);                                   // process +0x8c (0x0091aca0)
    const int64 Partner = S.PackageTarget; if (!Partner) return false;
    if (!ActorSig(G.Ref(Partner).BaseSig)) return false;
    if (Partner != NvPlayerRef) { G.NotePartial(TEXT("AI package"), TEXT("partial: a dialogue package aimed at an NPC is not started (U_DialoguePackage)")); return false; }
    if (P.Dialogue && (P.Dialogue->Flags || P.Dialogue->Type)) { G.NotePartial(TEXT("AI package"), TEXT("partial: PKDD flags / type not decoded (U_DialoguePackage); the talk is not started")); return false; }
    if (Partner != Who) EndDialogue(G, Partner);
    // src: 0x008b19c0 (vtable +0x644, +0x634): no package flag 0x100000 (0x0067a690) and no PKDD no-headtrack flag (PKDD flags are refused above) -> slot 1 cleared with
    //   restore, the partner is the dialogue head-track target (slot 4).
    if (!(Flags(G, From) & 0x100000)) { NvClearHeadTrack(G, Who, 1, true); NvSetHeadTrack(G, Who, 4, Partner); }
    FNvTalk K; K.From = From; K.Speaker = Who; K.Target = Partner; K.Topic = P.Dialogue ? P.Dialogue->Topic : 0;
    SavePackage(G, S);
    S.bInCombat = false;                                                           // Actor_ClearInCombat (type 28 is not 0x12)
    S.CurrentPackage = 0; S.Talk = K; FreshState(G, S);
    S.PackageStep = 1;
    S.PackageTarget = Partner; S.PackageTargetPos = G.Ref(Partner).Pos;
    G.Changed(Who, ENvRefChange::Package); Trace(G, Who, TEXT("talk-begin"));
    return true;
}
// port: 0x008da420 ConvoCheckOwner::CanStartConversation part (the player's process, vtable +0x3fc): not while the player runs a travel package (type 6) or sits in a way other
//   than seated (4). Left out (read to the end): VATS (none here), the target's IsTargetIn360View of the player (needs detection: not built), the height test (FUN_00885560:
//   the player's height over the ground, >= exe data 0x01073828 -> no; the logic side has no ground), the process fields sMode (-1 / 7 ok) and pProcessData (0 / 4 / 9 ok): not named.
bool CanStartConversation(UNvGame& G)
{
    const FNvRefState& P = G.Player();
    if (CurrentType(G, P) == 6) return false;
    return P.SitSleepState == 0 || P.SitSleepState == 4;
}
// port: 0x006787e0 Package::GetPackageResult part (location 1): the location's reference: furniture -> 10, an XMarker / XMarkerHeading -> 20; else a talk package uses the radius of
//   the actor's saved package's location, another package its own location radius; still 0 -> iAIDistanceRadiusMinLocation. Left out: the bound-size / eye-height sum for a
//   reference that is not a marker (not read).
double ReachRadius(UNvGame& G, const FNvRefState& S, const NvForms::FPackage& P)
{
    int32 R = 0;
    if (const int64 Loc = LocationRef(S, P))
    {
        const FNvRefState& L = G.Ref(Loc);
        if (L.BaseSig == TEXT("FURN")) R = 10;
        else if (IsMarker(L)) R = 20;
        else if (S.Talk && S.SavedPackage) { const auto* SP = Package(G, S.SavedPackage); if (SP && SP->Data.Location1.Num()) R = SP->Data.Location1[0].Radius; }
        else if (P.Location1.Num() && P.PackageType != 26) R = P.Location1[0].Radius;
    }
    if (!R) { double V = 100; if (!G.Script.GameSetting(TEXT("iAIDistanceRadiusMinLocation"), V)) V = 100; R = int32(V); }   // src: exe data 0x011cde98 iAIDistanceRadiusMinLocation (default 100, its initializer)
    return double(R);
}
// port: 0x00678670 TESPackage::GetPackageLocationRadius part + 0x00676e40 IsActorInPackageRadius part: the target in the same space (interior cell, or worldspace); the radius = the
//   location's own, or by its reference: furniture 10, a sleeping actor 90, a marker 20, an actor / other reference bound size + 20 (the bound size is not read: 0), no reference and
//   type 3 -> 10, still 0 -> iAIDistanceRadiusMinLocation; a target
//   furniture -> 10, a target actor that is not the player with radius <= 20 -> sleeping 90 / the actor seated 200 / 20, a marker target -> 20; within that distance.
bool InPackageRadius(UNvGame& G, const FNvRefState& S, const NvForms::FPackage& P)
{
    if (!S.PackageTarget) return false;
    const FNvRefState& T = G.Ref(S.PackageTarget);
    if (!(S.World && T.World ? S.World == T.World : S.Cell == T.Cell)) return false;
    int32 R = P.Location1.Num() ? P.Location1[0].Radius : 0;
    if (!R) if (const int64 Loc = LocationRef(S, P))
    {
        const FNvRefState& L = G.Ref(Loc);
        R = L.BaseSig == TEXT("FURN") ? 10 : (ActorSig(L.BaseSig) && L.SitSleepState == 9) ? 90 : 20;   // a marker 20; an actor / other reference: bound size (not read: 0) + 20
    }
    else if (!R && P.Location1.Num() && P.Location1[0].Type == 3) R = 10;          // src: 0x00678670: no reference, location type 3 (near editor location) -> 10
    if (!R && P.Location1.Num()) { double V = 100; if (!G.Script.GameSetting(TEXT("iAIDistanceRadiusMinLocation"), V)) V = 100; R = int32(V); }   // src: 0x00678670: still 0 -> g_011cde98 iAIDistanceRadiusMinLocation
    if (T.BaseSig == TEXT("FURN")) R = 10;
    else if (R <= 20 && ActorSig(T.BaseSig) && T.Id != NvPlayerRef) R = T.SitSleepState == 9 ? 90 : S.SitSleepState == 4 ? 200 : 20;
    else if (IsMarker(T)) R = 20;
    return FVector::Dist(S.Pos, T.Pos) <= R;
}
// port: 0x008e9640 HighProcess::ProcessActivate part (an actor target, the talk's path; since 2026-11-21 also a record to take and a non-mobile, non-furniture target: steps 2 and 3): standing or seated only; the target is found when there is none (none -> step + 1);
//   a deleted / disabled target -> step + 1; a dead one -> false; not within the package radius and the walk not failed: seated -> get up; else a new walk goal when the target moved more
//   than min(fAIMoveDistanceToRecalcFollowPath, reach x 0.75) (or no walk yet), and the walk toward it with the reach radius (Actor_SetPathfindingGoal 0x008b3690); within it: the
//   turn toward the target (0x008bb520), the player target asks CanStartConversation (player process +0x3fc), then the target is activated (vtable Activate, actor, true).
//   Left out: see U_DialoguePackage. "No walk yet" stands for the mover test 0x008b3bb0 (mover +0x190 -> 0x009dcd40, not read).
bool ProcessActivateActor(UNvGame& G, int64 Who, const NvForms::FPackage& P, bool bAdvance, float Dt)
{
    FNvRefState& S = G.Ref(Who);
    if (S.SitSleepState != 4 && S.SitSleepState != 0) return false;
    if (!S.PackageTarget || G.Ref(S.PackageTarget).bDeleted) FindTarget(G, Who, P);
    if (!S.PackageTarget) { if (bAdvance) Advance(G, S, 1); return false; }
    const int64 Target = S.PackageTarget; const FNvRefState& T = G.Ref(Target);
    if (T.bDeleted || !G.IsEnabled(Target)) { if (bAdvance) Advance(G, S, 1); return false; }
    if (T.bDead && !S.Acquiring) return false;                                     // HasHealth(1) && no record: the decompile's name; TESNPC::Activate reads !HasHealth as "alive" (tesnpc.cpp:7029)
    if (T.BaseSig == TEXT("FURN") && !S.Acquiring) { G.NotePartial(TEXT("AI package"), TEXT("partial: ProcessActivate's furniture branch is the travel step's (FurnitureApproach); not from this step")); return false; }
    const double Reach = ReachRadius(G, S, P);
    const bool bFailed = S.Walk && S.Walk->bStuck;                                // DidPathingFail: our walk's "a door did not let it through"
    if (!InPackageRadius(G, S, P) && !bFailed)
    {
        if (S.SitSleepState == 4 || S.SitSleepState == 9) { BeginStandUp(G, Who); return false; }
        double Recalc = 300; if (!G.Script.GameSetting(TEXT("fAIMoveDistanceToRecalcFollowPath"), Recalc)) Recalc = 300;   // src: exe data 0x011cd950 fAIMoveDistanceToRecalcFollowPath (default 300.0, exe data 0x01013dc0)
        if (!S.Walk || (S.PackageTargetPos - T.Pos).Size() > FMath::Min(Recalc, Reach * 0.75)) S.PackageTargetPos = T.Pos;
        const bool bRun = (P.GeneralFlags & 0x2000) != 0 || S.bInCombat;            // Actor_SetMoveMode 0x200: always run / combat (the 0x15 / 0x12 package types are not this one)
        WalkTo(G, Who, S.PackageTargetPos, T.Cell, T.World, Reach, bRun, Dt);
        return false;
    }
    if (!bFailed && Target != Who && S.SitSleepState != 4) RequestRotateTo(G, S, T.Pos);
    if (S.Acquiring && !ActorSig(T.BaseSig) && !bFailed)
    {   // src: 008e9640, a record whose reference is not furniture nor a mobile object. With aB: the activate idle (m_bDialogueFlag; FindSpecialIdletoPlay: none here, U_Acquire,
        //   so the timer m_fSecondProcessValue is 0) -> the record's reference is activated with its form and count, m_iValue58 - 1, at 0 -> SetProcessTarget(+1) and
        //   SetAnimationComplete; then, still, the record goes and SetTarget(0) (the end of the function). Without aB: the idle first (one update), then the target is
        //   activated: taken -> m_iValue58 <= the record count -> SetProcessTarget(+1); the record goes and SetTarget(0); not taken -> SetTarget(0).
        StopMove(G, S);
        if (bAdvance)
        {
            S.bActivateIdle = false;
            AcquireTake(G, Who, *S.Acquiring);
            if (--S.AcquireLeft <= 0) { Advance(G, S, 1); S.bAnimDone = true; }
            S.Acquiring.Reset(); S.PackageTarget = 0; return true;
        }
        if (!S.bActivateIdle) { S.bActivateIdle = true; return false; }
        S.bActivateIdle = false;
        if (AcquireTake(G, Who, *S.Acquiring)) { if (S.AcquireLeft <= S.Acquiring->Count) Advance(G, S, 1); S.Acquiring.Reset(); }
        S.PackageTarget = 0;
        return true;
    }
    if (!ActorSig(T.BaseSig) && !bFailed)
    {   // src: 008e9640, not a mobile object, not furniture, no record: the activate idle first (m_bDialogueFlag; FindSpecialIdletoPlay: U_Acquire), the next update
        //   (the idle done) -> with aB: SetProcessTarget(+1), then Activate(actor, true); without aB: Activate(actor, false)
        StopMove(G, S);
        if (!S.bActivateIdle) { S.bActivateIdle = true; return false; }
        S.bActivateIdle = false; if (bAdvance) Advance(G, S, 1);
        G.Activate(Target, Who); return true;
    }
    if (!bAdvance) return false;
    if (Target == NvPlayerRef && !bFailed && !CanStartConversation(G)) return false;
    if (bFailed) return false;                                                     // the failed-walk branch (highprocess.cpp:25612 on): not read
    StopMove(G, S);
    S.ExploreStart = float(G.GameHour);                                            // src: 008e9640: m_fFirstDialogueValue = Calendar::GetGameTime before the activation
    G.Activate(Target, Who);
    return true;
}
// port: 0x008e8600 HighProcess::vfn_840 part (procedure 49): a dialogue package (not 28): the target (none -> step + 3), a sleeping target wakes, a target not standing / seated
//   waits, then Actor_InitiateDialogueFromPackage (Character vtable +0x27c). The talk package (28) aimed at the player (+0xb4): the actor standing or seated (asleep -> wakes);
//   no second location: the +0xc2 byte is set and ProcessActivate; done and still the talk -> step + 1. A dead target ends the talk (vtable +0x288).
void DialogueStep(UNvGame& G, int64 Who, float Dt)
{
    FNvRefState& S = G.Ref(Who);
    if (!S.Talk)
    {
        const auto* P = Package(G, S.CurrentPackage); if (!P) return;
        if (!S.PackageTarget) FindTarget(G, Who, P->Data);
        if (P->Data.Dialogue && P->Data.Dialogue->Type == 1) { G.NotePartial(TEXT("AI package"), TEXT("partial: say-to dialogue packages are not ported (U_DialoguePackage)")); return; }
        if (!S.PackageTarget) { Advance(G, S, 3); return; }
        const FNvRefState& T = G.Ref(S.PackageTarget);
        if (T.SitSleepState == 9) { BeginStandUp(G, T.Id); return; }              // the target's vtable +0x418 (EnsurePackage26: get up)
        if (T.SitSleepState != 4 && T.SitSleepState != 0) return;
        InitiateDialogue(G, Who, S.CurrentPackage, P->Data);
        return;
    }
    const NvForms::FPackage* P = TalkSource(G, S); if (!P) { EndInterruptPackage(G, Who, false); return; }
    if (S.PackageTarget && G.Ref(S.PackageTarget).bDead) { EndDialogue(G, Who); return; }
    if (P->Location2.Num()) { G.NotePartial(TEXT("AI package"), TEXT("partial: second package locations are not ported (U_DialoguePackage)")); return; }
    if (S.Talk->Target != NvPlayerRef) return;                                    // not started here (InitiateDialogue)
    if (S.SitSleepState != 0 && S.SitSleepState != 4) { if (S.SitSleepState == 9) BeginStandUp(G, Who); return; }
    const int64 Loc = LocationRef(S, *P); const FNvRefState* L = Loc ? &G.Ref(Loc) : nullptr;
    const bool bFurn = L && L->BaseSig == TEXT("FURN");
    if (S.Talk->bC2 || !L || !bFurn || S.SitSleepState == 4 || S.SitSleepState == 9)
    {
        S.Talk->bC2 = true;                                                        // 0x008e9600 (byte +0xc2)
        if (ProcessActivateActor(G, Who, *P, true, Dt) && S.Talk) Advance(G, S, 1);
    }
}
// port: 0x008eeec0 HighProcess::Update part, case 13 for a talk package aimed at the player: Actor_EndInterruptPackage(false). Other packages' procedure 13 (wait): not built.
void TalkWaitStep(UNvGame& G, int64 Who)
{
    FNvRefState& S = G.Ref(Who);
    if (S.bInCombat) { Advance(G, S, 1); return; }   // src: HighProcess::Update 0x008eeec0 case 13: in combat (Actor_IsInCombat) the step moves on by one (SetProcessTarget(actor, 1))
    if (!S.PackageTarget) if (const auto* P = TalkSource(G, S)) FindTarget(G, Who, *P);
    if (!S.PackageTarget) { Advance(G, S, 1); return; }
    if (S.PackageTarget == NvPlayerRef) { EndInterruptPackage(G, Who, false); return; }
    G.NotePartial(TEXT("AI package"), TEXT("partial: procedure 13 of a talk between NPCs is not ported (U_DialoguePackage)"));
}
// port: 0x008ec460 HighProcess::HandleActorInteraction part (procedure 12, the talk with the player): not a talk -> step - 2; both face each other: the target (+0xb4) turns toward the
//   speaker when it is an actor, not seated and DoNotControlTarget is off (0x008bb520); the speaker (+0xb0), when it does not move, turns when it is off by more than
//   iActorTurnDegree degrees (exe data 0x011cd480, default 100); the timer (+0x90, 0 from 0x009edd80) is 0 here; then the talk ends (vtable +0x288).
//   Left out: the conversation node and DialoguePackage_Speak (NPC to NPC: U_DialoguePackage), the movement-complete test (process flag 2, its setter not read: taken as done), the sound handle.
void TalkStep12(UNvGame& G, int64 Who)
{
    FNvRefState& S = G.Ref(Who);
    if (!S.Talk) { Advance(G, S, -2); return; }
    const FNvTalk K = *S.Talk;
    FNvRefState& A = G.Ref(K.Target); FNvRefState& B = G.Ref(K.Speaker);
    if (ActorSig(A.BaseSig) && !A.SitSleepState && K.Target != Who) RequestRotateTo(G, A, B.Pos);
    if (ActorSig(B.BaseSig) && !B.SitSleepState && K.Speaker != K.Target && B.MoveVel.IsZero())
    {
        double Deg = 100; if (!G.Script.GameSetting(TEXT("iActorTurnDegree"), Deg)) Deg = 100;   // src: exe data 0x011cd480 iActorTurnDegree (default 100, its initializer)
        const FVector D = A.Pos - B.Pos;
        if (FMath::Abs(WrapPi(FMath::Atan2(D.X, D.Y) - B.Rot.Z)) > Deg * OneDegree) RequestRotateTo(G, B, A.Pos);
    }
    StopMove(G, S);
    EndDialogue(G, Who);
}
// ================================================================ sandbox (procedure 42; SandBoxActorPackageData, sandboxpackage.cpp + the process' sandbox update 0x00929fc0)
static FNvUnproven U_Sandbox(TEXT("AI"), TEXT("sandbox packages: the parts not ported"), TEXT("todo: 0x00929fc0 MiddleHighProcess sandbox update: left out: the eat step's own gaps (U_Eat), the child rule of the scan (Actor_CanChildUseObject 0x008859e0), the deleted-reference clean-up (SetReferenceTarget 0x009f40c0), post-anim action 0x800 after a finished idle (0x009f4300 -> 0x008daef0), the idle marker's idle timer (-1 / 0.8) and its run / walk choice by distance (0x00901c70), the two flags of the distance tests (IsWithinDistance in 0x009f56b0, GetDistanceFromReference 0x005723b0), references outside the loaded cells in the scan (TESDataHandler::GetReferencesInArea 0x0046f280)"));
static FNvUnproven U_SandboxTalk(TEXT("AI"), TEXT("sandbox packages: NPCs talking to each other"), TEXT("todo: 0x00904c80 HighProcess::IsValidCombatTarget (the talk-partner test, with 0x00901800) and 0x00901a20 HighProcess vfn_850 -> Actor vtable +0x280 0x008b2170 (the NPC to NPC conversation start), with the social timer (fAISocialTimerForConversationsMin 5 / Max 30, process +0x2c8, counted down by HighProcess::Update 0x008eeec0): not ported, so the talk choice always scores 0 and no sandbox actor starts a conversation"));
// ---- sandbox: the pieces the data unit reads
// The "same space" test of the sandbox code (0x009f56b0, 0x00929fc0): an interior cell on either side -> the same cell; else the same worldspace.
bool SbSameSpace(int64 CellA, int64 WorldA, int64 CellB, int64 WorldB) { return (WorldA || WorldB) ? WorldA == WorldB : CellA == CellB; }
// port: 0x00676280 (index name HighProcess::UpdateHighProcessState; it is the package's location radius) full: the location's radius; an activator (form type 21) as the
//   location reference with radius 0 -> half the smallest side of its bound box, cut to an unsigned int.
int32 PackageLocRadius(UNvGame& G, const FNvRefState& S, const NvForms::FPackage& P)
{
    if (P.Location1.IsEmpty()) return 0;
    const int32 Radius = P.Location1[0].Radius;
    if (Radius == 0) if (const int64 Ref = LocationRef(S, P))
    {
        const FNvRefState& T = G.Ref(Ref); FVector Lo, Hi;
        if (T.bLoaded && T.BaseSig == TEXT("ACTI") && ObjectBounds(G, T.Base, Lo, Hi)) return int32(uint32(FMath::Max(0.0, FMath::Min3(Hi.X - Lo.X, Hi.Y - Lo.Y, Hi.Z - Lo.Z) * 0.5)));
    }
    return Radius;
}
// port: 0x00675de0 TESPackage_GetLocationCoord part (+ its cell twin 0x00675c20, not read line by line: taken as the same cases): no location or "near current location"
//   (2) -> where the actor stood when the package began; a reference (0) / the linked reference (6) -> its place, the actor's editor place when it is missing; "near editor
//   location" (3) -> the actor's editor place. Left out: in cell (1) and object id / type (4, 5): false, as in Travel.
bool PackagePlace(UNvGame& G, int64 Who, const NvForms::FPackage& P, FVector& Pos, int64& Cell, int64& World)
{
    const FNvRefState& S = G.Ref(Who);
    Pos = S.PackageStartPos; Cell = S.Cell; World = S.World;
    if (P.Location1.IsEmpty()) return true;
    auto Editor = [&]() { FNvLocation Home; FString E; if (G.Reader->ReadLocation(Who, Home, E) && Home.HasPosition) { Pos = Home.GamePosition; Cell = Home.CellId; World = Home.WorldId; } else Pos = S.Pos; };
    switch (P.Location1[0].Type)
    {
    case 0: case 6: { const int64 Ref = P.Location1[0].Type == 0 ? int64(P.Location1[0].Value) : S.LinkedRef; const FNvRefState& T = G.Ref(Ref); if (Ref && T.bLoaded) { Pos = T.Pos; Cell = T.Cell; World = T.World; } else Editor(); return true; }
    case 2: return true;
    case 3: Editor(); return true;
    default: return false;
    }
}
// An idle marker's idle list (BGSIdleCollection, TESObjectIDLM +0x30; its chunk reader in bgsidlecollection.cpp): IDLF flags (+4), IDLC count (+5), IDLT timer, IDLA the idles.
struct FIdleMarkerData { uint8 Flags = 0, Count = 0; float Timer = 0.f; TArray<int64> Idles; };
const FIdleMarkerData* IdleMarkerData(UNvGame& G, int64 Base)
{
    static TMap<int64, TSharedPtr<FIdleMarkerData>> Cache;
    if (const auto* Found = Cache.Find(Base)) return Found->Get();
    TSharedPtr<FIdleMarkerData> Out; FNvRecord R; FString E;
    if (G.Reader && Base && G.Reader->ReadRecord(Base, R, E) && R.Signature == TEXT("IDLM"))
    {
        Out = MakeShared<FIdleMarkerData>();
        for (const FNvField& F : R.Fields)
        {
            if (F.Signature == TEXT("IDLF") && F.Bytes.Num() >= 1) Out->Flags = F.Bytes[0];
            else if (F.Signature == TEXT("IDLC") && F.Bytes.Num() >= 1) Out->Count = F.Bytes[0];
            else if (F.Signature == TEXT("IDLT") && F.Bytes.Num() >= 4) FMemory::Memcpy(&Out->Timer, F.Bytes.GetData(), 4);
            else if (F.Signature == TEXT("IDLA")) for (int32 O = 0; O + 4 <= F.Bytes.Num(); O += 4) { uint32 Raw = 0; FMemory::Memcpy(&Raw, F.Bytes.GetData() + O, 4); Out->Idles.Add(Raw ? G.Reader->ResolveReference(R, Raw) : 0); }
        }
    }
    return Cache.Add(Base, Out).Get();
}
// port: 0x0047a030 BGSIdleCollection::GetAvailableIdles full (and 0x00479fb0 HasIdleForActor full: the same test, any hit): the first IDLC idles that are in the actor's
//   idle folder (HasIdleInFormArray 0x008b2010) and whose conditions pass for the actor and the marker (0x005ff430).
// ponytail: InFormArray reads the actor record on each call; cache its folder if a scan with many idle markers shows in a profile.
TArray<int64> AvailableIdles(UNvGame& G, const FIdleMarkerData& M, int64 Who, int64 Target)
{
    TArray<int64> Out; const auto& All = Idles(G);
    for (int32 I = 0; I < FMath::Min(int32(M.Count), M.Idles.Num()); ++I)
    {
        const FIdleData* D = All.Find(M.Idles[I]);
        if (D && InFormArray(G, Who, M.Idles[I]) && Conditions(G, D->Record, Who, Target)) Out.Add(M.Idles[I]);
    }
    return Out;
}
// port: 0x0087f990 Actor_GetActorBaseEnergyLevel full: the energy byte of the base actor's AI data (AIDT); no AI data in the record = 0.
int32 EnergyLevel(UNvGame& G, int64 Who)
{
    static TMap<int64, int32> Cache; const int64 Base = G.Ref(Who).Base;
    if (const int32* C = Cache.Find(Base)) return *C;
    FNvRecord R; NvForms::FActor A; FString E;
    return Cache.Add(Base, Base && G.Reader->ReadRecord(Base, R, E) && NvForms::NvReadActor(*G.Reader, R, A, E) && A.HasAI ? int32(A.AI.EnergyLevel) : 0);
}
// port: 0x006435c0 AiFormulas_ComputeRandomSandboxSubProcessDuration full: fSandboxDurationBase x the procedure's duration mult, x (1 + energy x fSandboxEnergyMult x the
//   procedure's energy mult), then a random value within -/+ fSandboxDurationRangeMult of it. The per-procedure settings: exe tables 0x0119b194 / 0x0119b1ac.
float SbDuration(UNvGame& G, int32 Energy, int32 Proc)
{
    static const TCHAR* const DurName[6] = { TEXT("fSandboxDurationMultFurniture"), TEXT("fSandboxDurationMultFurniture"), TEXT("fSandboxDurationMultEating"), TEXT("fSandboxDurationMultWandering"), TEXT("fSandboxDurationMultIdleMarker"), TEXT("fSandboxDurationMultWandering") };
    static const double DurDefault[6] = { 2.0, 2.0, 0.75, 0.5, 1.0, 0.5 };          // src: the initializers of 0x011cdf90, 0x011cd390, 0x011cd944, 0x011cd598 (fld1)
    static const TCHAR* const EnName[6] = { TEXT("fSandboxEnergyMultFurniture"), TEXT("fSandboxEnergyMultFurniture"), TEXT("fSandboxEnergyMultEating"), TEXT("fSandboxEnergyMultWandering"), TEXT("fSandboxEnergyMultIdleMarker"), TEXT("fSandboxEnergyMultWandering") };
    static const double EnDefault[6] = { -0.1, -0.1, -0.05, 0.2, 0.05, 0.2 };       // src: the initializers of 0x011cdb90, 0x011cdc50, 0x011cd608, 0x011cd020
    if (Proc < 0 || Proc > 5) return 0.f;
    double Base = GameSettingOr(G, TEXT("fSandboxDurationBase"), 10.0) * GameSettingOr(G, DurName[Proc], DurDefault[Proc]);   // src: fSandboxDurationBase 0x011cdc74 (10.0)
    const double Mult = GameSettingOr(G, TEXT("fSandboxEnergyMult"), 0.05) * GameSettingOr(G, EnName[Proc], EnDefault[Proc]);   // src: fSandboxEnergyMult 0x011cdc10 (0.05)
    Base = (double(Energy) * Mult + 1.0) * Base;
    const double Range = GameSettingOr(G, TEXT("fSandboxDurationRangeMult"), 0.25);   // src: fSandboxDurationRangeMult 0x011cd1d4 (0.25)
    return FMath::FRandRange(float((1.0 - Range) * Base), float((1.0 + Range) * Base));
}
// ---- sandbox: the daily activity clock (0 sleep, 1 breakfast, 2 lunch, 3 dinner)
static const int32 GSbProcForActivity[4] = { 1, 2, 2, 2 };   // src: exe int table 0x011a5f3c: the sandbox procedure of each activity (sleep, eat, eat, eat)
// port: 0x00643540 GetSettingPairValues full + 0x006429e0 full: an activity's start hour = a random hour between its two start settings (the later one + 24 when it is the
//   smaller; a result over 24 comes back by 24), its length = a random value between its two duration settings. The setting table 0x011cd680 is filled by 0x00f5cb40.
void SbActivityWindow(UNvGame& G, int32 Activity, float& Start, float& Duration)
{
    static const TCHAR* const Name[4][4] = {
        { TEXT("fSandboxSleepStartMin"), TEXT("fSandboxSleepStartMax"), TEXT("fSandboxSleepDurationMin"), TEXT("fSandboxSleepDurationMax") },
        { TEXT("fSandboxBreakfastMin"), TEXT("fSandboxBreakfastMax"), TEXT("fSandboxMealDurationMin"), TEXT("fSandboxMealDurationMax") },
        { TEXT("fSandboxLunchMin"), TEXT("fSandboxLunchMax"), TEXT("fSandboxMealDurationMin"), TEXT("fSandboxMealDurationMax") },
        { TEXT("fSandboxDinnerMin"), TEXT("fSandboxDinnerMax"), TEXT("fSandboxMealDurationMin"), TEXT("fSandboxMealDurationMax") } };
    static const double Default[4][4] = { { 19.0, 1.0, 6.0, 10.0 }, { 6.0, 9.0, 0.5, 2.0 }, { 11.0, 14.0, 0.5, 2.0 }, { 17.0, 20.0, 0.5, 2.0 } };   // src: the initializers of 0x011cd708, 0x011cd58c (fld1), 0x011cd36c, 0x011ccf70; 0x011cdeb0, 0x011cd99c; 0x011cd9c4, 0x011cdb18; 0x011cd9a8, 0x011cde44; 0x011cd0d8, 0x011cd2a0
    auto Num = [&](int32 I) { return float(GameSettingOr(G, Name[Activity][I], Default[Activity][I])); };
    const float Min = Num(0), Max = Num(1);
    const float Pick = FMath::FRandRange(Min, Max < Min ? Max + 24.f : Max);   // src: double 0x010356d8 (24.0)
    Start = Pick - 24.f < 0.f ? Pick : Pick - 24.f;
    Duration = FMath::FRandRange(Num(2), Num(3));
}
// port: 0x009f3c90 SandBoxActorPackageData::HasActivityEnded full. bToday: the activity ended today (its end day is today and its end hour has passed).
bool SbActivityEnded(UNvGame& G, const FNvSandbox& Sb, bool* bToday)
{
    const uint32 Day = uint32(G.GameDaysPassed); const float Hour = float(G.GameHour);
    if (Sb.Activity == -1) return true;
    uint32 EndDay = uint32(Sb.ActivityDay); float End = Sb.ActivityStart + Sb.ActivityDuration;
    while (End >= 24.f) { End -= 24.f; ++EndDay; }
    bool bSameDay = false;
    if (Day == EndDay) { if (Hour < End) return false; bSameDay = true; }
    else if (Day < EndDay) return false;
    if (bToday) *bToday = bSameDay;
    return true;
}
// port: 0x009f3d50 SandBoxActorPackageData::IsActivityTime full: no activity = yes; else the day and hour are inside the activity's start .. start + length.
bool SbActivityTime(UNvGame& G, const FNvSandbox& Sb)
{
    const uint32 Day = uint32(G.GameDaysPassed); const float Hour = float(G.GameHour);
    if (Sb.Activity == -1) return true;
    uint32 EndDay = uint32(Sb.ActivityDay); float End = Sb.ActivityStart + Sb.ActivityDuration;
    while (End >= 24.f) { End -= 24.f; ++EndDay; }
    if (Day < uint32(Sb.ActivityDay) || Day > EndDay) return false;
    if (Day == uint32(Sb.ActivityDay) && Hour < Sb.ActivityStart) return false;
    if (Day == EndDay && Hour >= End) return false;
    return true;
}
// port: 0x009f3e20 SandBoxActorPackageData::IsActivityProcedure full: sleep needs a bed found by the scan, a meal needs food found; no activity = no.
bool SbActivityPossible(const FNvSandbox& Sb) { return Sb.Activity == -1 ? false : Sb.Activity == 0 ? Sb.bHasBed : Sb.Activity <= 3 ? Sb.bHasFood : true; }
// port: 0x009f3e80 SandboxPackageOperations::SelectActivity full: once the current activity is over, the next one = the first of the four (in order) that should run now,
//   else the one that starts soonest (an activity whose window is over today counts from tomorrow). The one that just ended today and is not over is skipped.
void SbSelectActivity(UNvGame& G, FNvSandbox& Sb)
{
    bool bEndedToday = false;
    if (!SbActivityEnded(G, Sb, &bEndedToday)) return;
    const uint32 Day = uint32(G.GameDaysPassed); const float Hour = float(G.GameHour);
    float BestDiff = TNumericLimits<float>::Max(), BestStart = 0.f, BestDuration = 0.f; int32 Best = -2; uint32 BestDay = 0; bool bFound = false;   // src: 0x01016970 (FLT_MAX)
    for (int32 A = 0; A < 4; ++A)
    {
        float Start = 0.f, Duration = 0.f; SbActivityWindow(G, A, Start, Duration);
        const bool bOver = Hour >= Start + Duration;
        if (bEndedToday && !bOver && A == Sb.Activity) continue;
        const float Diff = (bOver ? Start + 24.f : Start) - Hour; const bool bNow = Diff <= 0.f;
        if (bNow || Diff < BestDiff)
        {
            BestDiff = Diff; Best = A; BestStart = Start; BestDay = bOver ? Day + 1 : Day; BestDuration = Duration; bFound = true;
            if (bNow) break;
        }
    }
    if (bFound) { Sb.Activity = Best; Sb.ActivityStart = BestStart; Sb.ActivityDay = int32(BestDay); Sb.ActivityDuration = BestDuration; }
}
// port: 0x009f41f0 SandBoxActorPackageData::GetHourDifference full, with its own sums: |whole hours apart| + (the minutes of the second time counted from the FIRST
//   time's hour) - (the first time's minutes), each cut to one signed byte (the game keeps the low byte of the float-to-int result).
float SbHourDifference(float First, float Second)
{
    const int8 H1 = int8(int32(First)), M1 = int8(int32((First - float(H1)) * 60.0)), H2 = int8(int32(Second)), M2 = int8(int32((Second - float(H1)) * 60.0));   // src: double 0x01012638 (60.0)
    return float(FMath::Abs(int32(H2) - int32(H1))) + float(int32(M2) - int32(M1));
}
// The package's own "the actor is within its location" test, as the travel step makes it (IsWithinPackageLocation 0x00676390; the callers go through package vtable +0x13c).
bool WithinPackagePlace(UNvGame& G, int64 Who, const NvForms::FPackage& P)
{
    const FNvRefState& S = G.Ref(Who);
    FVector Pos; int64 Cell = 0, World = 0;
    if (!PackagePlace(G, Who, P, Pos, Cell, World)) return false;
    if (P.Location1.IsEmpty()) return true;                                          // src: 0x00676390: no location -> within
    return SbSameSpace(S.Cell, S.World, Cell, World) && FVector::Dist(S.Pos, Pos) <= ArriveRadius(G, P.Location1[0], LocationRef(S, P));
}
// ---- sandbox: the place
// The "move on" time of a place that has a linked reference: now + its patrol wait time (XPRD); with no patrol data 0 = due at once (0x009f3af0, 0x009f56b0).
void SbArmLocation(UNvGame& G, FNvSandbox& Sb) { const FPatrolPoint P = PatrolPoint(G, Sb.Location); Sb.LocationUntil = P.Data.HasPatrol ? G.AiSeconds + double(P.Data.PatrolIdleTime) : 0.0; }
// port: 0x009f3af0 SandboxPackageOperations::InitializeLocation part: the place reference by the package's location type: 0 its reference, 6 the actor's linked reference,
//   4 / 5 the process' target (a process virtual, not read: taken as the package target, as TESPackage_GetLocationCoord 0x00675de0 does for these types), else none;
//   a place with a linked reference starts its "move on" timer.
void SbInitLocation(UNvGame& G, int64 Who, const FPackageData& Pk, FNvSandbox& Sb)
{
    const FNvRefState& S = G.Ref(Who);
    switch (Pk.Data.Location1.Num() ? Pk.Data.Location1[0].Type : -1)
    {
    case 0: Sb.Location = int64(Pk.Data.Location1[0].Value); break;
    case 4: case 5: Sb.Location = S.PackageTarget; break;
    case 6: Sb.Location = S.LinkedRef; break;
    default: Sb.Location = 0; break;
    }
    if (Sb.Location && G.Ref(Sb.Location).LinkedRef) SbArmLocation(G, Sb);
}
// port: 0x009f3c10 SandBoxActorPackageData::IsLocationCheckDue full: the place's timer has passed -> the place becomes its linked reference, the timer is off.
bool SbLocationDue(UNvGame& G, FNvSandbox& Sb)
{
    if (!Sb.Location || Sb.LocationUntil < 0 || G.AiSeconds <= Sb.LocationUntil) return false;
    const int64 Next = G.Ref(Sb.Location).LinkedRef;
    if (!Next || Next == Sb.Location) return false;
    Sb.Location = Next; Sb.LocationUntil = -1.0;
    return true;
}
// port: 0x009f56b0 SandboxPackageOperations::IsObjectWithinLocationRadius part: no place reference -> the package's own "within its location" test (a package virtual:
//   taken as the travel step's test, IsWithinPackageLocation 0x00676390). Else the actor must be in the place's space and within the radius; radius 0 = a marker 20
//   (float 0x01017868), a sleeping actor 90 (0x010249d8), another actor its bound size + 20, another reference its bound size + 20 (+ 0 for form types 21, 27, 32, 33),
//   still 0 = iAIDistanceRadiusMinLocation (0x011cde98, 100). On arrival a place with a linked reference starts its "move on" timer and the picked thing gets a new duration.
bool SbWithinLocation(UNvGame& G, int64 Who, const FPackageData& Pk, FNvSandbox& Sb, float Radius)
{
    const FNvRefState& S = G.Ref(Who);
    if (!Sb.Location) return WithinPackagePlace(G, Who, Pk.Data);
    const FNvRefState& L = G.Ref(Sb.Location);
    if (!SbSameSpace(S.Cell, S.World, L.Cell, L.World)) return false;
    double R = Radius;
    if (R == 0)
    {
        if (IsMarker(L)) R = 20.0;
        else if (ActorSig(L.BaseSig)) R = L.SitSleepState == 9 ? 90.0 : BoundSize(G, L.Base) + 20.0;
        else
        {
            const bool bNoExtra = L.BaseSig == TEXT("ACTI") || L.BaseSig == TEXT("CONT") || L.BaseSig == TEXT("STAT") || L.BaseSig == TEXT("SCOL");   // form types 21, 27, 32, 33 (as ArriveRadius)
            R = FMath::Max(0.0, BoundSize(G, L.Base) + (bNoExtra ? 0.0 : 20.0));
        }
    }
    if (R == 0) R = GameSettingOr(G, TEXT("iAIDistanceRadiusMinLocation"), 100.0);
    if (FVector::Dist(S.Pos, L.Pos) > R) return false;
    if (Sb.LocationUntil < 0 && G.Ref(Sb.Location).LinkedRef)
    {
        SbArmLocation(G, Sb);
        if (Sb.Procedure >= 0 && Sb.Procedure < 6) Sb.ProcedureTime = SbDuration(G, EnergyLevel(G, Who), Sb.Procedure);
    }
    return true;
}
// ---- sandbox: the scan and the pick
// port: 0x009f4060 SandboxPackageOperations::ResetReference full: the picked reference's marker is given back.
void SbResetReference(UNvGame& G, FNvSandbox& Sb) { if (Sb.Target) ReserveMarker(G, Sb.Target, Sb.Marker, false); Sb.Target = 0; Sb.Marker = 127; }
// port: 0x009f5070 AddActivationChoice part: one reference the scan passes. Skipped: deleted, temporary (form flag 0x4000: here a PlaceAtMe reference), disabled, or
//   "ignored by sandbox" (XIBS). By its base: an idle marker (form type 48) with an idle this actor can play -> use idle marker (4); an actor (42 / 43), not the player,
//   not itself -> talk (5); a furniture (39) with markers -> sleep (1) when it can be slept on, else sit (0); food (29 ingredient, 47 ingestible) -> eat (2).
//   Each needs its sandbox flag clear (PKDT type flags: 1 no eating, 2 no sleeping, 4 no conversation, 8 no idle markers, 0x10 no furniture) and, but for the talk,
//   an owner test (no owner, or TESObjectREFR_IsAnOwner 0x005785e0 with "use faction"). Left out: the child rule (U_Sandbox).
void SbAddChoice(UNvGame& G, int64 Who, const FPackageData& Pk, FNvSandbox& Sb, int64 Ref)
{
    const FNvRefState& T = G.Ref(Ref);
    if (!T.bLoaded || T.bDeleted || T.bDynamic || T.bDisabled) return;
    const bool bIdleMarker = T.BaseSig == TEXT("IDLM"), bActor = ActorSig(T.BaseSig), bFurniture = T.BaseSig == TEXT("FURN"), bFood = T.BaseSig == TEXT("INGR") || T.BaseSig == TEXT("ALCH");
    if (!bIdleMarker && !bActor && !bFurniture && !bFood) return;
    {   // TESObjectREFR_GetIgnoredBySandbox 0x0057b500: the record's XIBS. ponytail: read once per reference; a SetIgnoredBySandbox at run time (0x0042f200, no command ported) would need the live flag
        static TMap<int64, bool> Ignored; const bool* Known = Ignored.Find(Ref);
        if (Known ? *Known : Ignored.Add(Ref, PatrolPoint(G, Ref).Data.IgnoredBySandbox)) return;
    }
    const uint16 Flags = Pk.Data.TypeFlags;
    auto Owner = [&]() { return IsAnOwner(G, T, Who, true); };
    auto Add = [&](int32 Proc) { Sb.Choices.Add(FNvSandboxChoice{ Ref, Proc, 1, 0 }); };
    if (bIdleMarker)
    {
        const FIdleMarkerData* M = IdleMarkerData(G, T.Base);
        if (!(Flags & 8) && Owner() && M && AvailableIdles(G, *M, Who, Ref).Num() > 0) Add(4);
    }
    else if (bActor) { if (!(Flags & 4) && Ref != NvPlayerRef && Ref != Who) Add(5); }
    else if (bFurniture)
    {
        const FFurn* Fu = Furn(G, T.Base);
        if (!Fu || Fu->Markers.IsEmpty()) return;                                     // no 3D, no furniture marker data or no marks: nothing
        const bool bSleep = (Fu->Mask & 0x80000000u) != 0, bSit = (Fu->Mask & 0x40000000u) != 0;   // TESFurniture::GetCanSleepOn 0x00509420 / GetCanSitOn 0x005093f0
        if (!(Flags & 2) && bSleep && Owner()) { Add(1); Sb.bHasBed = true; }
        else if (!(Flags & 0x10) && bSit && Owner()) { Add(0); Sb.bHasChair = true; }
        else if (!(Flags & 0x10) && !bSit && !bSleep && Owner()) { Add(0); Sb.bHasChair = true; }
    }
    else if (!(Flags & 1) && Owner()) { Add(2); Sb.bHasFood = true; }
}
// port: 0x009f54d0 SandboxPackageOperations::ScanSandboxTargets part: the list is emptied; every reference within the search radius (the package location's radius, else
//   fSandBoxSearchRadius 0x011cd3f0, 6000) of the place (the package location; the place reference when there is one) is passed to AddActivationChoice; then, wandering
//   allowed (flag 0x20 clear), one "wander" choice with no reference. Part: the references are the active ones of the place's space (GetReferencesInArea 0x0046f280);
//   left out: the "eat from the inventory" choice (U_Sandbox).
void SbScan(UNvGame& G, int64 Who, const FPackageData& Pk, FNvSandbox& Sb)
{
    const FNvRefState& S = G.Ref(Who);
    Sb.Choices.Reset(); Sb.bHasBed = false; Sb.bHasChair = false; Sb.bHasFood = false;
    double Radius = GameSettingOr(G, TEXT("fSandBoxSearchRadius"), 6000.0);
    FVector Pos = S.Pos; int64 Cell = S.Cell, World = S.World;
    { FVector At; int64 C2 = 0, W2 = 0; if (PackagePlace(G, Who, Pk.Data, At, C2, W2)) Pos = At; const int32 R = PackageLocRadius(G, S, Pk.Data); if (R > 0) Radius = R; }
    if (Sb.Location) { const FNvRefState& L = G.Ref(Sb.Location); Pos = L.Pos; Cell = L.Cell; World = L.World; }
    for (const int64 Id : G.GetActiveRefs().Array())
    {
        const FNvRefState& T = G.Ref(Id);
        if (T.bLoaded && SbSameSpace(T.Cell, T.World, Cell, World) && FVector::Dist(T.Pos, Pos) <= Radius) SbAddChoice(G, Who, Pk, Sb, Id);
    }
    if (!(Pk.Data.TypeFlags & 0x20)) Sb.Choices.Add(FNvSandboxChoice{ 0, 3, 1, 0 });
}
// port: 0x009f4700 SandboxPackageOperations::SelectSandboxActivity part: the daily activity is picked; the last reference is remembered so it is not taken again for
//   iSandBoxPreventRepeatedActionTime (0x011cdb3c, 30) seconds; its marker is given back; when the scan timer is up the surroundings are scanned again and the timer is set
//   to a random iMinSandboxRescanSeconds .. iMaxSandboxRescanSeconds (0x011cd0a4 3, 0x011cdf60 6). The chance of each procedure: inside the daily activity's time (and its
//   bed / food found) only that activity's procedure (10); else the six weights, sleep 0, eat + 20 with food found and - 15 with no chair found. Each choice scores
//   weight x chance (at least 0); a choice with a reference scores 0 when it is the remembered one, farther than the search radius (talk: + fSandBoxExtraDialogueRange
//   0x011ccf38, 384), has no free marker, or (talk) fails the partner tests; a reference in another space is passed over with its old score, as in the game. One choice is
//   drawn by score; its first free marker is reserved, its duration drawn, every weight goes up by 1 (to 255) and the drawn procedure's weight becomes 1.
//   Left out: the talk tests and the social timer (U_SandboxTalk: a talk choice scores 0).
void SbSelect(UNvGame& G, int64 Who, const FPackageData& Pk, FNvSandbox& Sb)
{
    const FNvRefState& S = G.Ref(Who); const double Now = G.AiSeconds;
    Sb.bNeedsUpdate = false;
    SbSelectActivity(G, Sb);
    if (Sb.ScheduleHours == 0.f)
    {
        if (Pk.Data.HasSchedule) Sb.ScheduleHours = float(int32(Pk.Data.Schedule.Duration));
        if (Sb.ScheduleHours == 0.f) Sb.ScheduleHours = 24.f;                         // src: float 0x0104e0e8 (24.0)
    }
    if (Sb.Target && Sb.LastTarget != Sb.Target) { Sb.LastTargetUntil = Now + GameSettingOr(G, TEXT("iSandBoxPreventRepeatedActionTime"), 30.0); Sb.LastTarget = Sb.Target; }
    if (Sb.LastTarget && Now > Sb.LastTargetUntil) Sb.LastTarget = 0;
    SbResetReference(G, Sb);
    Sb.Procedure = -1; Sb.ProcedureTime = 0.f;
    if (Now >= Sb.NextScan)
    {
        SbScan(G, Who, Pk, Sb);
        Sb.NextScan = Now + FMath::RandRange(int32(GameSettingOr(G, TEXT("iMinSandboxRescanSeconds"), 3.0)) * 1000, int32(GameSettingOr(G, TEXT("iMaxSandboxRescanSeconds"), 6.0)) * 1000) / 1000.0;
    }
    int32 Chance[6] = { 0, 0, 0, 0, 0, 0 };
    if (SbActivityTime(G, Sb) && SbActivityPossible(Sb)) Chance[GSbProcForActivity[Sb.Activity]] = 10;
    else
    {
        for (int32 I = 0; I < 6; ++I) Chance[I] = Sb.Weights[I];
        Chance[1] = 0;
        if (Sb.bHasFood) Chance[2] += 20;
        if (!Sb.bHasChair) Chance[2] -= 15;
    }
    double Search = GameSettingOr(G, TEXT("fSandBoxSearchRadius"), 6000.0);
    FVector Pos = S.Pos; int64 Cell = S.Cell, World = S.World;
    { FVector At; int64 C2 = 0, W2 = 0; if (PackagePlace(G, Who, Pk.Data, At, C2, W2)) { Pos = At; Cell = C2; World = W2; } const int32 R = PackageLocRadius(G, S, Pk.Data); if (R > 0) Search = R; }
    if (Sb.Location) { const FNvRefState& L = G.Ref(Sb.Location); Pos = L.Pos; Cell = L.Cell; World = L.World; }
    const double TalkSq = FMath::Square(Search + GameSettingOr(G, TEXT("fSandBoxExtraDialogueRange"), 384.0)), SearchSq = Search * Search;
    int32 Total = 0;
    for (FNvSandboxChoice& C : Sb.Choices)
    {
        const int32 Score = FMath::Max(C.Weight * Chance[C.Procedure], 0);
        if (C.Target)
        {
            if (C.Target == Sb.LastTarget) { C.Score = 0; continue; }
            const FNvRefState& T = G.Ref(C.Target);
            if (!SbSameSpace(T.Cell, T.World, Cell, World)) continue;                 // the game leaves the old score in place here
            if ((C.Procedure == 5 ? TalkSq : SearchSq) < FVector::DistSquared(T.Pos, Pos)) { C.Score = 0; continue; }
            if (!HasFreeMarker(G, C.Target, false)) { C.Score = 0; continue; }
            if (C.Procedure == 5) { C.Score = 0; continue; }                          // U_SandboxTalk: the partner tests are not ported
        }
        C.Score = Score; Total += Score;
    }
    if (Total > 0)
    {
        int32 Draw = FMath::RandHelper(Total), I = 0;
        for (; I < Sb.Choices.Num(); ++I) if ((Draw -= Sb.Choices[I].Score) < 0) break;
        const FNvSandboxChoice Picked = Sb.Choices[FMath::Min(I, Sb.Choices.Num() - 1)];
        Sb.Procedure = Picked.Procedure; Sb.Target = Picked.Target;
        const int32 Index = Sb.Target ? FirstFreeMarker(G, Sb.Target, false) : -1;
        Sb.Marker = uint8(Index < 0 ? 0 : Index);
        Sb.ProcedureTime = SbDuration(G, EnergyLevel(G, Who), Sb.Procedure);
        for (uint8& W : Sb.Weights) if (W < 255) ++W;
        Sb.Weights[Sb.Procedure] = 1;
        if (Sb.Target) ReserveMarker(G, Sb.Target, Sb.Marker, true);
    }
    else { Sb.Procedure = -1; Sb.ProcedureTime = 0.f; Sb.Target = 0; Sb.Marker = 127; }
    Sb.LastPickHour = float(G.GameHour);
}
// port: 0x009f4680 SandboxPackageOperations::ClearTargetReferences full: every choice with the picked reference loses its weight (until the next scan), then a new pick.
void SbDropTarget(UNvGame& G, int64 Who, const FPackageData& Pk, FNvSandbox& Sb)
{
    if (Sb.Target) for (FNvSandboxChoice& C : Sb.Choices) if (C.Target == Sb.Target) C.Weight = 0;
    SbSelect(G, Who, Pk, Sb);
}
// port: 0x009f4300 (index name IsActorWithinLocationRadius; it is "the actor's idle is over") part: only for sit (0) and use idle marker (4): no while the anim action is
//   12 / 13 (here: the sit-down / stand-up idle plays, sit states 2, 3, 5) or a special idle still plays (Animation_SpecialIdleDonePlaying 0x004985f0). Left out: U_Sandbox.
bool SbIdleOver(const FNvRefState& S, const FNvSandbox& Sb)
{
    if (Sb.Procedure != 0 && Sb.Procedure != 4) return true;
    if (S.SitSleepState == 2 || S.SitSleepState == 3 || S.SitSleepState == 5 || S.SitSleepState == 7 || S.SitSleepState == 8 || S.SitSleepState == 10) return false;
    return !S.CurrentIdle || S.CurrentIdle == S.FurnitureBaseIdle || NvIdleFinished(S);
}
// port: 0x009f43c0 (index name HasProcessTarget; it is "pick again?") full, in its order: a find the package no longer allows (its flag was set) -> scan now, yes; the
//   place's timer has passed (not while using an idle marker) -> yes; the actor's idle still plays -> no; a pick is owed, nothing is picked, or its time is 0 -> yes; no
//   pick made yet -> yes; someone sits on the picked marker before the actor got there -> yes; the daily activity ended -> yes; inside the daily activity: yes when the
//   picked procedure is not the activity's; else yes once more than the pick's duration has passed since the pick (GetHourDifference).
bool SbShouldPick(UNvGame& G, int64 Who, const FPackageData& Pk, FNvSandbox& Sb)
{
    const FNvRefState& S = G.Ref(Who); const uint16 Flags = Pk.Data.TypeFlags; bool bChanged = false;
    if (Sb.bHasBed && (Flags & 2)) { Sb.bHasBed = false; bChanged = true; }
    if (Sb.bHasFood && (Flags & 1)) { Sb.bHasFood = false; bChanged = true; }
    if (Sb.bHasChair && (Flags & 0x10)) { Sb.bHasChair = false; bChanged = true; }
    if (bChanged) { Sb.NextScan = G.AiSeconds; return true; }
    if (Sb.Location && Sb.Procedure != 4 && Sb.LocationUntil >= 0 && G.AiSeconds > Sb.LocationUntil) return true;
    if (!SbIdleOver(S, Sb)) return false;
    if (Sb.bNeedsUpdate) return true;
    if (Sb.Procedure == -1 || Sb.ProcedureTime <= 0.f) return true;
    if (Sb.ScheduleHours == 0.f) return true;
    if (Sb.State != 3 && Sb.Target && G.Ref(Sb.Target).BaseSig == TEXT("FURN") && MarkerSitter(G, Sb.Target, Sb.Marker, 0)) return true;   // TESObjectREFR_GetMarkerUsed 0x00567f80 (marker, ignore reservations): a sitter holds it (extra 0x12, furniture only)
    if (SbActivityEnded(G, Sb, nullptr)) return true;
    if (SbActivityTime(G, Sb) && SbActivityPossible(Sb)) return Sb.Procedure != GSbProcForActivity[Sb.Activity];
    return Sb.ProcedureTime < SbHourDifference(Sb.LastPickHour, float(G.GameHour));
}
// ================================================================ wander (procedure 1; HighProcess vfn_84c 0x008ed420) and the walk a process asks its mover for
static FNvUnproven U_Wander(TEXT("AI"), TEXT("wandering: the parts not ported"), TEXT("todo: 0x008ed420 HighProcess vfn_84c: left out: the food branches of an Eat package (Actor_GetBestFoodItem 0x00891d30: food found sends the actor back to the eat step), the process byte +0x32c that stops the step, the extra reference +0x40 used as the heading target, the rest of the step reset (MiddleHighProcess_SetProcedureIndexRunning 0x0091ef10: only 'the step becomes 0' is taken), an 'in cell' place (the travel step does not resolve it), the land height of a point picked off the navmesh (TESObjectCELL_GetLandHeight 0x005547c0: the place's height is kept), obstacles and avoid nodes in the point search (IsPathingLocationClear in 0x006a90a0), the close-point request's own actor radius (constructor 0x006e3f30 not read: the 'no large creatures' rule is off in the search), the start values of the two timers (process constructor: taken as 0)"));
// A walk the process asks the mover for (Actor PathToLocation 0x008b3880 / Actor_SetPathfindingGoal 0x008b3690): it is walked in the mover's frame of the next updates;
// a route to another goal goes. Every walk asked here is a walk, not a run (the callers set move flags 0x101).
void AskWalk(FNvRefState& S, const FVector& Goal, int64 Cell, int64 World, float Radius)
{
    if (S.Walk && (S.Walk->Goal != Goal || S.Walk->GoalCell != Cell || S.Walk->GoalWorld != World)) S.Walk.Reset();
    S.MoveMarker = -1; S.bPathAsk = true; S.bPathRun = false; S.PathGoal = Goal; S.PathCell = Cell; S.PathWorld = World; S.PathRadius = Radius;
}
// The mover's frame of an asked walk. It comes before the process' own update (Actor_Process) and does not run for a seated actor (ActorMover::Update_009dc120).
void MoverFrame(UNvGame& G, int64 Who, float Dt)
{
    FNvRefState& S = G.Ref(Who);
    if (!S.bPathAsk || S.SitSleepState != 0) return;
    if (WalkTo(G, Who, S.PathGoal, S.PathCell, S.PathWorld, S.PathRadius, S.bPathRun, Dt)) S.bPathAsk = false;   // bPathRun: the move mode a step set (Actor_SetMoveMode 0x008b39f0; the follow step), else walk 0x101
    // it stands with no route, at a door that did not open, or at the end of a route that stops short: the walk is over
    else if (S.Walk && !S.bTurning && S.MoveVel.IsZero() && (S.Walk->bStuck || !S.Walk->Path.bFound)) S.bPathAsk = false;   // the failed walk stays for the steps' DidPathingFail tests
    else if (S.Walk && !S.bTurning && S.MoveVel.IsZero() && S.Walk->Path.Legs.Last().bIncomplete && S.Walk->Leg == S.Walk->Path.Legs.Num() - 1) { S.bPathAsk = false; S.Walk.Reset(); }   // fix (review H1): the finished short route is not kept, so the sandbox's IsIncomplete test (0x006b05d0) does not see it after the walk
}
// port: 0x006434f0 AiFormulas_ComputeTimeTillNextWander full: (fAIMaxWanderTime - (energy x fAIEngergyLevelMult + fAIEnergyLevelBase)) / 2 (its second argument, the
//   fatigue ratio, is not used). Settings: 0x011cdb0c (100), 0x011cd7f0 (1.0: fld1), 0x011cd550 (0.0: fldz); the 2.0 = double 0x01011590.
float TimeTillNextWander(UNvGame& G, int32 Energy)
{
    return float((GameSettingOr(G, TEXT("fAIMaxWanderTime"), 100.0) - (double(Energy) * GameSettingOr(G, TEXT("fAIEngergyLevelMult"), 1.0) + GameSettingOr(G, TEXT("fAIEnergyLevelBase"), 0.0))) / 2.0);
}
// port: 0x006d33c0 GetObjectPosition part: a point Min .. Max from a place: the navmesh search first (Pathing_FindClosePointViaNavMesh 0x006d34d0 = NvNav::ClosePoint);
//   with no triangle under the place: a random direction (0 .. 2 pi), a random distance Min .. Max, flat. Left out: the land height there (U_Wander).
FVector WanderPoint(UNvGame& G, const FVector& At, int64 Cell, int64 World, float Min, float Max)
{
    FVector Out;
    if (NvNav::ClosePoint(G, { At, Cell, World }, Min, Max, Out)) return Out;
    const float Angle = FMath::FRandRange(0.f, 6.2831855f), Far = FMath::FRandRange(Min, Max);
    return At + FVector(FMath::Cos(Angle) * Far, FMath::Sin(Angle) * Far, 0.0);
}
// port: 0x008ed420 HighProcess vfn_84c (the wander step; process vtable +0x84c) part. Range = the override when over 0, else the package location's radius (0x00676280).
//   A package whose procedure list is not the Wander list (index 1), by its type (jump map 0x008ee20c): Find (0) / type 17: not within the package place -> stop, two
//   steps back; Eat (3): the same, and a seated actor waits; Sleep (4): the same, and asleep -> one step back; Sandbox (12) / Guard (14): a plain wander with no place test.
//   The place = the package location (the actor's own position for an 'in cell' place with no reference); an override point takes its place.
//   A plain wander with a range under 60 (float 0x01034294): not within the place -> one step back; else turn to an XMarkerHeading place; nothing more.
//   A wander inside another package: every 20 s (float 0x01017868) with the walk done -> stop, one step back.
//   While a walk runs: nothing (walk flags 0x101). The walk done and the actor standing, seated or asleep: farther than range + 250 (0x010484f0) from the place -> the
//   package step becomes 0; a new point is drawn each update (min(32, range x 0.75) .. range from the place; in an interior an 'in cell' range is 800, float 0x01022454);
//   the point within 5 units -> the wait is over; while the wait is over 10 (double 0x01020758) it counts down; then (outside, a point farther than the range from the
//   place is drawn again, range / 2 .. range) a seated actor gets up, the walk to the point is asked (radius 50, float 0x0101b268) and the wait becomes
//   TimeTillNextWander, or 0 when the point is under 50 units away (double 0x0101e2c0). Left out: U_Wander.
void WanderStep(UNvGame& G, int64 Who, const FPackageData& Pk, const FVector* Override, float RangeOverride, float Dt)
{
    FNvRefState& S = G.Ref(Who);
    bool bValidate = true, bAtCurrent = false, bSimple = true;
    float Range = RangeOverride > 0.f ? RangeOverride : float(PackageLocRadius(G, S, Pk.Data));
    auto StepBack = [&](int32 N) { S.Walk.Reset(); Advance(G, S, N); };                // StopActorMovement 0x008da9f0, then SetProcessTarget(N)
    if (ProcIndex(G, Pk.Data, S.LinkedRef) != 1)
    {
        bSimple = false;
        switch (Pk.Data.PackageType)
        {
        case 0: case 17: if (!WithinPackagePlace(G, Who, Pk.Data)) { StepBack(-2); return; } break;
        case 3: if (!WithinPackagePlace(G, Who, Pk.Data)) { StepBack(-2); return; } if (S.SitSleepState == 4) return; break;
        case 4: if (!WithinPackagePlace(G, Who, Pk.Data)) { StepBack(-2); return; } if (S.SitSleepState == 9) { Advance(G, S, -1); return; } break;
        case 12: case 14: bSimple = true; bValidate = false; break;
        default: break;
        }
    }
    FVector Dest; int64 DestCell = 0, DestWorld = 0;
    const bool bPlace = PackagePlace(G, Who, Pk.Data, Dest, DestCell, DestWorld);
    int64 Target = LocationRef(S, Pk.Data);
    if (Pk.Data.Location1.Num())
    {
        if (!Target && Pk.Data.Location1[0].Type == 1) bAtCurrent = true;
        if (!Target) Target = S.PackageTarget;
    }
    if (bAtCurrent || !bPlace) { Dest = S.Pos; DestCell = S.Cell; DestWorld = S.World; }
    if (!bPlace && !bAtCurrent && !Override) { StopMove(G, S); G.NotePartial(TEXT("AI package"), TEXT("partial: a wander round a place of type object id / object type is not resolved; the actor stays")); return; }
    if (Override) Dest = *Override;
    if (Range < 60.f && bSimple && !bAtCurrent && bValidate)
    {
        if (!WithinPackagePlace(G, Who, Pk.Data)) Advance(G, S, -1);
        else if (Target && G.Ref(Target).Base == 0x34 && !S.bTurning) RequestRotate(G, S, G.Ref(Target).Rot.Z, false);
        return;
    }
    const bool bWalkDone = !S.bPathAsk;                                               // Actor 0x008b3bb0 -> ActorMover::IsPathingComplete 0x009dcd40
    if (!bSimple && bValidate)
    {
        if (S.WanderGiveUp <= 0.f && bWalkDone) { StepBack(-1); S.WanderGiveUp = 20.f; return; }
        S.WanderGiveUp -= Dt;
    }
    if (!bWalkDone) return;
    if (S.SitSleepState != 4 && S.SitSleepState != 0 && S.SitSleepState != 9) return;
    if (double(Range) + 250.0 < FVector::Dist(Dest, S.Pos) && bValidate) { S.PackageStep = 0; return; }   // port: 0x0091ef10 MiddleHighProcess_SetProcedureIndexRunning part: the step index becomes 0
    const bool bInterior = S.World == 0 && G.IsInteriorCell(S.Cell);
    if (bInterior && bAtCurrent) Range = 800.f;
    FVector Point = WanderPoint(G, Dest, bInterior ? S.Cell : DestCell, bInterior ? 0 : S.World, FMath::Min(32.f, Range * 0.75f), Range);   // src: float 0x0101e340 (32.0), double 0x0101de30 (0.75)
    if (FVector::Dist(S.Pos, Point) <= 5.0) S.WanderTimer = 0.f;                      // src: double 0x01020998 (5.0)
    if (S.WanderTimer > 10.f) { S.WanderTimer -= Dt; return; }
    if (!bInterior && FVector::Dist(Point, Dest) > Range) Point = WanderPoint(G, Dest, S.Cell, S.World, Range / 2.f, Range);
    if (S.SitSleepState != 0) BeginStandUp(G, Who);
    AskWalk(S, Point, S.Cell, S.World, 50.f);
    S.WanderTimer = FVector::Dist(S.Pos, Point) < 50.0 ? 0.f : TimeTillNextWander(G, EnergyLevel(G, Who));
}
// ================================================================ sleep (procedure 4; process vtable +0x7b8 0x008e26e0) and the bed / chair search
static FNvUnproven U_Sleep(TEXT("AI"), TEXT("sleep step: the parts not ported"), TEXT("todo: 0x008e26e0 (index name ProcessShell::UpdateDialogueTarget; the Sleep step): left out: the second trigger of a new bed search (global 0x011ca28c against the search's time stamp: only 'the list is empty' is taken), the sleeper's face animation (eyes), process call +0x84 on a failed walk, the child rule of the search (Actor_CanChildUseObject 0x008859e0), references outside the loaded cells (GetReferencesInArea 0x0046f280), and on waking (0x00921e80): the default clothes put on again (InitDefaultWorn) and the fatigue damage"));
// port: 0x00922670 MiddleHighProcess_FindBedChairs part + 0x00922960 EvaluateReferenceforSitSleep part + 0x006728a0 TESPackage::GetPackageSearchRadius full: the search
//   radius: an Eat package: its location radius; a Sandbox package: its location radius; another package: its target's range (the float at PTDT +0xc) when over 0, else
//   fAIFindBedChairsDistance (0x011cd24c, 8000); an Eat / other package whose place is an interior cell: no limit. Taken: every furniture within that radius of BOTH
//   the actor and the package place (or, with Around, of that reference) (TESObjectCELL_EnumReferencesCloseToPoint 0x0054da20: both tests), not deleted / temporary /
//   disabled, with a free marker, owned by nobody or usable by the actor (IsAnOwner with "use faction"), in the actor's space, that can be sat on (bChairs) or slept
//   on. The list is then ordered: owned furniture before unowned. Left out: U_Sleep.
void FindBedChairs(UNvGame& G, int64 Who, const FPackageData& Pk, bool bChairs, int64 Around)
{
    FNvRefState& S = G.Ref(Who);
    const bool bCellPlace = Pk.Data.Location1.Num() && Pk.Data.Location1[0].Type == 1 && G.IsInteriorCell(Pk.Data.Location1[0].Value);
    float Radius = 0.f;
    if (Pk.Data.PackageType == 3) Radius = bCellPlace ? TNumericLimits<float>::Max() : float(PackageLocRadius(G, S, Pk.Data));
    else if (Pk.Data.PackageType == 12) Radius = float(PackageLocRadius(G, S, Pk.Data));
    else if (Pk.Data.Target1.Num() && Pk.Data.Target1[0].Unknown > 0.f) Radius = Pk.Data.Target1[0].Unknown;
    else Radius = bCellPlace ? TNumericLimits<float>::Max() : float(GameSettingOr(G, TEXT("fAIFindBedChairsDistance"), 8000.0));
    FVector First = S.Pos, Second = S.Pos; int64 Cell = 0, World = 0;
    if (Around) { First = Second = G.Ref(Around).Pos; }
    else { FVector At; if (PackagePlace(G, Who, Pk.Data, At, Cell, World)) Second = At; }
    const bool bNoLimit = Radius == TNumericLimits<float>::Max();
    TArray<int64> Owned, Free;
    for (const int64 Id : G.GetActiveRefs().Array())
    {
        const FNvRefState& T = G.Ref(Id);
        if (!T.bLoaded || T.bDeleted || T.bDynamic || T.bDisabled || T.BaseSig != TEXT("FURN") || !SbSameSpace(T.Cell, T.World, S.Cell, S.World)) continue;
        if (!bNoLimit && (FVector::Dist(T.Pos, First) >= Radius || FVector::Dist(T.Pos, Second) >= Radius)) continue;
        const FFurn* Fu = Furn(G, T.Base);
        if (!Fu || !(Fu->Mask & (bChairs ? 0x40000000u : 0x80000000u)) || !HasFreeMarker(G, Id, false)) continue;
        const bool bOwned = RefOwner(G, T) != 0;
        if (bOwned && !IsAnOwner(G, T, Who, true)) continue;
        (bOwned ? Owned : Free).Add(Id);
    }
    S.BedChairs = Owned; S.BedChairs.Append(Free);
}
// port: 0x008e26e0 (process vtable +0x7b8, procedure 4: the Sleep step) part: no furniture in hand -> an actor still in one is taken out; a standing actor with no
//   furniture and an empty list searches the beds (FindBedChairs). Not asleep yet: a seated actor gets up; with no furniture the first listed bed that has a free
//   marker is taken (beds without one leave the list), and when that bed has no owner a random one of the list instead; then the walk to it and the lie-down
//   (ProcessActivate 0x008e9640 = FurnitureApproach). Asleep: the list is emptied. No bed at all: stop, the 20 s clock (float 0x01017868) is set and the package step
//   moves on (for a Sleep package: to its wander step, which comes back here every 20 s). The walk failed: the bed is let go, the step moves on. Left out: U_Sleep.
void SleepStep(UNvGame& G, int64 Who, const FPackageData& Pk, float Dt)
{
    FNvRefState& S = G.Ref(Who);
    int64 Bed = S.FurnitureRef ? S.FurnitureRef : S.WantFurniture;
    if (!Bed) { if (S.SitSleepState != 0) NvLeaveFurniture(G, Who); S.MoveMarker = -1; }
    if (S.SitSleepState == 0 && !Bed && S.BedChairs.IsEmpty()) FindBedChairs(G, Who, Pk, false, 0);
    if (S.SitSleepState != 9)
    {
        if (S.SitSleepState == 4) { BeginStandUp(G, Who); return; }
        if (!Bed && S.BedChairs.Num())
        {
            while (S.BedChairs.Num() && !HasFreeMarker(G, S.BedChairs[0], false)) S.BedChairs.RemoveAt(0);
            if (S.BedChairs.Num()) Bed = RefOwner(G, G.Ref(S.BedChairs[0])) ? S.BedChairs[0] : S.BedChairs[FMath::RandHelper(S.BedChairs.Num())];
            S.WantFurniture = Bed; S.MoveMarker = -1;
        }
        if (Bed)
        {
            if (!S.PackageTarget) S.PackageTarget = Bed;                               // src: 0x008e26e0: SetTarget only when the process target (+0x40) is 0 (review L1)
            const int32 Result = FurnitureApproach(G, Who, Bed, false, Dt);
            if (Result == -1) { S.WantFurniture = 0; Advance(G, S, 1); return; }    // src: 0x008e9640: no free marker -> SetProcessTarget(+1)
            if (Result == -2) { G.NotePartial(TEXT("AI package"), TEXT("partial: no entry idle for the bed's marker; the bed is taken off the actor's list")); S.BedChairs.Remove(Bed); S.WantFurniture = 0; return; }
        }
    }
    if (S.SitSleepState == 9) { S.bAnimDone = true; S.BedChairs.Reset(); S.WantFurniture = 0; }   // process vtable +0x118 SetAnimationComplete(1) (review L1)
    else if (!Bed && S.BedChairs.IsEmpty()) { S.Walk.Reset(); S.WanderGiveUp = 20.f; Advance(G, S, 1); }
    else if (S.Walk && S.Walk->bStuck) { S.WantFurniture = 0; S.MoveMarker = -1; S.Walk.Reset(); Advance(G, S, 1); }
}
// ================================================================ eat (procedure 5; process vtable +0x7bc 0x008e3140) and the food
static FNvUnproven U_Eat(TEXT("AI"), TEXT("eat step: the parts not ported"), TEXT("todo: 0x008e3140 HighProcess_ProcessEat: left out: the food's effects when eaten (Actor_Eat 0x008c1de0: SetSelectedMagicItem + the caster's TryCast 0x00815380; no item-effect system here: the item only leaves the inventory), Actor_Eat's quest-item refusal and script action flag 2, a creature eating a food reference at its package place (the !IsCharacter branch: only NPCs run packages here), post-anim action 0x800 while a special idle plays (RefreshActorValues 0x008daef0), the second trigger of a new chair search (global 0x011ca28c), the walk / run flag refresh (actor flag 0x400, 0x008b3a80), the special-idle free of a failed walk (ClearFurniture 0x009287e0: only the chair and its marker are let go). With no food: ProcessAcquire 0x008ebc60 on the process target (AcquireStep, U_Acquire), the acquire list (process +0x5c) and the package's food search round its search place (GetReferencesInArea 0x0046f280 with CheckPackageMatch, vfn_818 0x008e2b00): here the list is always empty, so the default food is taken at once"));
// port: 0x0058db10 BGSDefaultObjectManager::GetDefaultObjectByIndex full: the default object at an index (the DOBJ record's DATA, BGSDefaultObjectManager::Load 0x0058d920).
int64 DefaultObject(UNvGame& G, int32 Index)
{
    static TArray<int64> Objects; static bool bRead = false;
    if (!bRead && G.Reader)
    {
        bRead = true;
        for (const int64 Id : G.Reader->ListRecords(TEXT("DOBJ"))) { FNvRecord R; FString E; NvForms::FDefaultObjects D; if (G.Reader->ReadRecord(Id, R, E) && NvForms::NvReadDefaultObjects(*G.Reader, R, D, E)) Objects = D.Objects; }
    }
    return Objects.IsValidIndex(Index) ? Objects[Index] : 0;
}
// port: 0x00402a90 AlchemyItem_IsFood full + 0x00409a10 IngredientItem_IsFood full + 0x00405da0 EffectItemList::CanBePoison full (the effect-list virtual +4 that
//   InventoryChanges_GetBestFood calls, exe vtables 0x01011900 / 0x01013224): an ingredient with ENIT flag 2 (0x00409a30, +0xa0); an aid item with ENIT flag 2
//   (0x004029d0, +0xbc) that could not be a poison: it has no effects, or one effect that is neither detrimental (MGEF flag 0x400000, 0x00405e60) nor hostile (flag 1, 0x00404710).
bool IsFood(UNvGame& G, int64 Item)
{
    const FString Sig = G.FormSig(Item);
    if (Sig != TEXT("ALCH") && Sig != TEXT("INGR")) return false;
    FNvRecord R; FString E; NvForms::FItemForm F;
    if (!G.Reader->ReadRecord(Item, R, E) || !NvForms::NvReadItemForm(*G.Reader, R, F, E) || !(F.EnitFlags & 2)) return false;
    if (Sig == TEXT("INGR") || F.Effects.IsEmpty()) return true;
    for (const auto& Ef : F.Effects)
    {
        FNvRecord MR; NvForms::FMagicEffect M;
        if (!G.Reader->ReadRecord(Ef.Effect, MR, E) || !NvForms::NvReadMagicEffect(*G.Reader, MR, M, E) || !(M.Flags & 0x400001u)) return true;
    }
    return false;
}
// port: 0x00891d30 Actor_GetBestFoodItem full + 0x004cafe0 InventoryChanges_GetBestFood part: the first food (IsFood) the actor holds a count of.
//   ponytail: the game walks the base container, then the changes; here both are the one Items map (base entries first unless one was removed). Order by CNTO if it matters.
int64 BestFood(UNvGame& G, int64 Who)
{
    for (const auto& It : G.Ref(Who).Items) if (It.Value > 0 && IsFood(G, It.Key)) return It.Key;
    return 0;
}
// The eat step's default food (both copies in 0x008e3140): the package target when it is an object id (PTDT type 1: Script::GetData 0x00671d10, GetTargetForm 0x00680050),
//   else default object 0x12 (EatPackageDefaultFood); a form list -> a random entry (GetRandomNumberInRange 0x00944460); taken only when it is an ingredient (0x1d) or an aid item (0x2f).
int64 EatDefaultFood(UNvGame& G, const FPackageData& Pk)
{
    int64 F = (Pk.Data.Target1.Num() && Pk.Data.Target1[0].Type == 1) ? int64(Pk.Data.Target1[0].Value) : 0;
    if (!F) F = DefaultObject(G, 0x12);
    if (F && G.FormSig(F) == TEXT("FLST"))
    {
        FNvRecord R; FString E; NvForms::FFormList L;
        if (G.Reader->ReadRecord(F, R, E) && NvForms::NvReadFormList(*G.Reader, R, L, E)) { L.Forms.Append(G.FormListAdds.FindRef(F)); if (L.Forms.Num()) F = L.Forms[FMath::RandRange(0, L.Forms.Num() - 1)]; }
    }
    const FString Sig = F ? G.FormSig(F) : FString();
    return (Sig == TEXT("INGR") || Sig == TEXT("ALCH")) ? F : 0;
}
// port: 0x008c1de0 Actor_Eat part (an NPC, silent): the item leaves the inventory (RemoveItem 1). Left out: U_Eat (the effects, the quest-item test, the action flags).
void ActorEat(UNvGame& G, int64 Who, int64 Item) { if (Item && G.Ref(Who).Items.FindRef(Item) > 0) G.AddItem(Who, Item, -1); }
// Animation_SpecialIdleDonePlaying 0x004985f0: no special idle is working (a seated actor's furniture idle is not one; see NvStartIdleAnimation).
bool SpecialIdleDone(const FNvRefState& S) { return !S.CurrentIdle || S.CurrentIdle == S.FurnitureBaseIdle || NvIdleFinished(S); }
// port: 0x008e3140 HighProcess_ProcessEat (process vtable +0x7bc, procedure 5) part. Asleep -> get up. "Done" (eaten or equipped): no item -> the default food (and
//   wait); then with no special idle working, every 1 to 6 s (random) an idle of the idle tree with the item as the used item. Not done: the best food held, else the
//   item already in hand. With one: outside the package place and no chair -> step 0; standing, no chair, empty list -> FindBedChairs (chairs, round Preferred or the
//   package's place reference); not seated: the first listed chair with a free marker (an unowned one -> a random one of the list), the walk and the sit-down when no
//   special idle works or always for a Sandbox (procedure list 37, package +0x18); no chair and none listed -> the held food is equipped, done; the walk failed ->
//   the chair is let go. Seated: eat (when no special idle works), done. No food and no item: the default food, else stop, the 20 s clock, the step moves on.
//   Left out: U_Eat.
void AcquireStep(UNvGame& G, int64 Who, const FPackageData& Pk, float Dt);   // below (acquire)
void EatStep(UNvGame& G, int64 Who, const FPackageData& Pk, int64 Preferred, float Dt)
{
    FNvRefState& S = G.Ref(Who);
    if (S.SitSleepState == 9) { BeginStandUp(G, Who); return; }                       // src: 0x008e3140: sit state 9 -> Unk_106 (get up)
    if (S.bAnimDone)
    {
        if (!S.EatItem) if (const int64 F = EatDefaultFood(G, Pk)) { S.EatItem = F; return; }
        if (SpecialIdleDone(S))
        {
            if (S.EatTimer <= 0.f)
            {
                G.UsedItem = S.EatItem; NvStartIdleAnimation(G, Who, 0);               // StartIdleAnimation(actor, 0, play type 2): the idle tree's pick
                S.EatTimer = FMath::FRandRange(1.f, 6.f); G.UsedItem = 0;             // src: 0x008e3140 RandomFloat(1.0f, 6.0f)
            }
            else S.EatTimer -= Dt;
        }
        return;
    }
    const int64 Food = BestFood(G, Who);
    if (Food) S.EatItem = Food;
    if (Food || S.EatItem)
    {
        int64 Chair = S.FurnitureRef ? S.FurnitureRef : S.WantFurniture;
        if (!WithinPackagePlace(G, Who, Pk.Data) && !Chair) { S.PackageStep = 0; return; }   // package vtable +0x13c; 0x0091ef10 SetProcedureIndexRunning(0)
        const int64 Around = Preferred ? Preferred : LocationRef(S, Pk.Data);
        if (S.SitSleepState == 0 && !Chair && S.BedChairs.IsEmpty()) FindBedChairs(G, Who, Pk, true, Around);
        if (S.SitSleepState != 4)
        {
            if (!Chair && S.BedChairs.Num())
            {
                while (S.BedChairs.Num() && !HasFreeMarker(G, S.BedChairs[0], false)) S.BedChairs.RemoveAt(0);
                if (S.BedChairs.Num()) Chair = RefOwner(G, G.Ref(S.BedChairs[0])) ? S.BedChairs[0] : S.BedChairs[FMath::RandHelper(S.BedChairs.Num())];
                S.WantFurniture = Chair; S.MoveMarker = -1;
            }
            S.PackageTarget = Chair;                                                   // SetTarget (process vtable +0x12c)
            if (Chair && (SpecialIdleDone(S) || ProcIndex(G, Pk.Data, S.LinkedRef) == 37))
            {
                S.bPathAsk = false;                                                    // this walk takes the place of one a sandbox asked for (as TryUseFurniture)
                const int32 Result = FurnitureApproach(G, Who, Chair, false, Dt);       // ProcessActivate 0x008e9640
                if (Result == -1) { S.WantFurniture = 0; Advance(G, S, 1); return; }     // src: 0x008e9640: no free marker -> SetProcessTarget(+1)
                if (Result == -2) { G.NotePartial(TEXT("AI package"), TEXT("partial: no entry idle for the chair's marker; the chair is taken off the actor's list")); S.BedChairs.Remove(Chair); S.WantFurniture = 0; return; }
            }
            if (!Chair && S.BedChairs.IsEmpty())
            {
                if (Food) { S.EatItem = Food; S.Equipped.Add(Food); G.Changed(Who, ENvRefChange::Equipped); }   // Actor_QueueEquipObject 0x0088c650 (the queue: at once here)
                S.bAnimDone = true; S.BedChairs.Reset(); S.EatTimer = 0.f;
            }
            if (S.Walk && S.Walk->bStuck) { S.WantFurniture = 0; S.MoveMarker = -1; S.Walk.Reset(); StopMove(G, S); S.EatTimer = 0.f; }   // DidPathingFail 0x00915ef0 -> ClearFurniture 0x009287e0, StopActorMovement
        }
        else
        {
            if (Food) S.EatItem = Food;
            if (SpecialIdleDone(S)) ActorEat(G, Who, S.EatItem);
            S.bAnimDone = true; S.BedChairs.Reset(); S.EatTimer = 0.f;
        }
        return;
    }
    if (S.PackageTarget) { AcquireStep(G, Who, Pk, Dt); return; }                   // HighProcess::ProcessAcquire 0x008ebc60 on the process target
    if (const int64 F = EatDefaultFood(G, Pk)) { S.EatItem = F; return; }
    S.Walk.Reset(); S.WanderGiveUp = 20.f; Advance(G, S, 1);                         // StopActorMovement; +0x2e0 = 20 (float 0x01017868); SetProcessTarget(+1)
}
// ================================================================ follow (procedure 6; process vtable +0x298 0x008e0f80, called (actor, 1, 0x101, 0))
static FNvUnproven U_Follow(TEXT("AI"), TEXT("follow step: the parts not ported"), TEXT("todo: 0x008e0f80 HighProcess::UpdateActorPackage: left out: the player's follower list (IsActorFollowingPlayer 0x009549a0 / Actor_AddFollower 0x008bc790: the followers of a leader are taken as the actors on a Follow step with it as their target), the never-run mark of a dead / deleted target (TESPackage_SetNeverRun 0x00674e70: the actor stays), the must-complete end (EndInterruptPackage 0x00881680: a re-pick only), swimming and falling (0x005a2030, 0x0087f350 / 0x00884b50 / 0x0087f570), the teleport of a follower when both are out of sight in a low process (Actor_MoveActorAndFollowers 0x008ad1c0), the continue-for-player branch (GetPCContinue 0x008840f0 with line of sight 0x0088b880 and detection), the combat package's target prediction (0x008e26a0, x250), the swim breadcrumbs queue (0x00437dd0 ...), the path's 'more than half done' re-path (ActorMover::GetCurrentPercent 0x009dcbf0: re-path only when the walk is over), IsWaitingOnPath (+0x74: false), the retry line-of-sight counter (retry is 0 for this caller), the follow speeds (Actor_AdjustSpeedForFollowing 0x008855f0, SetRunSpeed / SetWalkSpeed), the 'come here' greeting topic at the end (GetTopicSubTypeName(6, 2), Actor_IsContinuingPackageforPC 0x008a69d0), the followers' own radius in the spacing (GetCachedRadius 0x008be1b0 -> 0 here), the player-target line of sight of the stop test (taken as seen)"));
// The move flags of a reference as the follow code reads them (GetVtbl20Result 0x008846e0: 0x100 walk, 0x200 run, direction bits 0xf; IsMoving 0x004938e0).
uint32 MoveFlags(UNvGame& G, int64 Ref)
{
    if (Ref == NvPlayerRef) return G.bPlayerMoving ? (G.bPlayerRunning ? 0x201u : 0x101u) : (G.bPlayerRunning ? 0x200u : 0x100u);
    const FNvRefState& S = G.Ref(Ref);
    return (S.MoveVel.IsZero() ? 0u : 1u) | (S.bMoveRun ? 0x200u : 0x100u);
}
// port: 0x006787e0 Package::GetPackageResult part (the follow distance): the target a furniture -> 10, an XMarker / XMarkerHeading -> 20; else the package
//   target's distance (PTDT count / distance; not for type 26); 0 -> iAIDistanceRadiusMinLocation (0x011cde98, 100). Left out: the talk package's (type 28)
//   own extra package, the bound-size branch for a target that is not a reference.
float FollowDistance(UNvGame& G, const FPackageData& Pk, int64 Target)
{
    const FNvRefState& T = G.Ref(Target);
    int32 R = 0;
    if (Target && T.BaseSig == TEXT("FURN")) R = 10;
    else if (Target && IsMarker(T)) R = 20;
    else if (Pk.Data.Target1.Num() && Pk.Data.PackageType != 26) R = Pk.Data.Target1[0].CountOrDistance;
    if (!R) R = int32(GameSettingOr(G, TEXT("iAIDistanceRadiusMinLocation"), 100.0));
    return float(R);
}
// port: 0x00643ff0 GetFollowerOffset part: the leader's followers on a Follow package (type 1), each with its distance to the leader and its own follow distance,
//   ordered by follow distance, then distance (compare 0x00644300 / 0x00644350); walking the list, the place grows by the two radii and
//   fFollowSpaceBetweenFollowers (0x011cd65c, 100) from the second on, at least the follower's own distance; the actor's offset = its place - its distance. Left out: U_Follow.
float FollowerOffset(UNvGame& G, int64 Who, int64 Leader)
{
    if (!Leader) return 0.f;
    struct FEntry { int64 Id; float Dist, Radius; };
    TArray<FEntry> L;
    const FVector At = G.Ref(Leader).Pos;
    for (const int64 Id : G.GetActiveRefs().Array())
    {
        const FNvRefState& F = G.Ref(Id);
        if (F.BaseSig != TEXT("NPC_") || F.PackageTarget != Leader || F.Talk) continue;
        const auto* P = Package(G, F.CurrentPackage); if (!P || P->Data.PackageType != 1) continue;
        const TArray<int32>& List = ProcList(ProcIndex(G, P->Data, F.LinkedRef));
        if (!List.IsValidIndex(F.PackageStep) || List[F.PackageStep] != 6) continue;
        L.Add({ Id, float(FVector::Dist(F.Pos, At)), FollowDistance(G, *P, Leader) });
    }
    L.Sort([](const FEntry& A, const FEntry& B) { return A.Radius != B.Radius ? A.Radius < B.Radius : A.Dist < B.Dist; });
    const float Space = float(GameSettingOr(G, TEXT("fFollowSpaceBetweenFollowers"), 100.0));   // src: exe initializer 0x011cd65c (default float 0x01016410 = 100)
    float Place = 0.f;
    for (int32 I = 0; I < L.Num(); ++I)
    {
        if (I > 0) Place += 0.f + 0.f + Space;                                       // the two followers' radii (0x008be1b0): U_Follow
        Place = FMath::Max(Place, L[I].Radius);
        if (L[I].Id == Who) return Place - L[I].Radius;
    }
    return 0.f;
}
// port: 0x008e0f80 HighProcess::UpdateActorPackage (the Follow step; the follow / escort steps call it) part, with complete = 1, direction = 0x101, retry = 0:
//   the package's "waiting" flag (0x10000, TESPackage_GetWaiting 0x008a6290) -> nothing; seated -> get up. The target: the combat target in combat, else the process
//   target (FindTarget). None or disabled -> the step moves on; deleted with no linked reference -> the step moves on; dead -> a must-complete package (0x800) is
//   re-picked, a target of kind 0 / 3 stays (U_Follow), else the target is dropped and the step becomes 0. The radius: the follow distance (GetPackageResult) for the
//   player or a package with a target, under 1 -> iAIDistanceRadiusMinLocation; + the follower offset (0x00643ff0). Near = max(r - fFollowSlowdownZoneWidth,
//   r x fFollowStopZoneMinMult) (0x00643f20); the move distance = near when the target moves, else r (0x00643f90); min move = 0.75 x that, at most
//   fAIMoveDistanceToRecalcFollowPath; stop = r + fFollowMatchSpeedZoneWidth x 0.5 (0x00643fa0); 50 more outside combat. A Follow package with a place (types 0, 1, 6)
//   and the actor in it: the step moves on. Else a new walk to the target (within the move distance) when the actor moves or is past the stop distance, and the
//   target moves or is out of reach, and no walk is running (SetPathfindingGoal 0x008b3690). While walking: walk 0x101, run when the package always runs
//   (SetActorDetectionState 0x008da950); then the zones (UpdateDetectionFlags 0x008858c0): inside r x fFollowWalkZoneMult with a standing target -> walk; else
//   past r + fFollowMatchSpeedZoneWidth, or a running target -> run (Actor_SetMoveMode 0x008b39f0). Closer than near while walking -> the walk ends (Actor_EndMovement).
//   Left out: U_Follow.
void FollowStep(UNvGame& G, int64 Who, const FPackageData& Pk, float Dt)
{
    FNvRefState& S = G.Ref(Who);
    if (Pk.Data.GeneralFlags & 0x10000) return;
    if (S.SitSleepState == 4 || S.SitSleepState == 9) { BeginStandUp(G, Who); return; }
    int64 Target = (S.bInCombat && S.CombatTarget) ? S.CombatTarget : (S.PackageTarget ? S.PackageTarget : FindTarget(G, Who, Pk.Data));
    const FNvRefState& T = G.Ref(Target);
    if (!Target || T.bDisabled || (T.bDeleted && !T.LinkedRef)) { Advance(G, S, 1); return; }
    if (T.bDead)
    {
        const int32 Kind = Pk.Data.Target1.Num() ? Pk.Data.Target1[0].Type : -1;
        if (Pk.Data.GeneralFlags & 0x800) NvEvaluateActorPackage(G, Who, false);
        else if (Kind != 0 && Kind != 3) { S.PackageTarget = 0; S.PackageStep = 0; }
        return;
    }
    FVector TargetPos = T.Pos;
    S.PackageTargetPos = TargetPos;                                                   // process +0xfc
    const bool bActorTarget = ActorSig(T.BaseSig) || Target == NvPlayerRef;
    const uint32 TFlags = bActorTarget ? MoveFlags(G, Target) : 0u;
    const bool bTargetMoving = (TFlags & 0xf) != 0;
    float Distance = float(FVector::Dist(S.Pos, TargetPos));
    float Radius = 0.f;
    if (Target == NvPlayerRef || Pk.Data.Target1.Num()) Radius = FollowDistance(G, Pk, Target);
    if (Radius < 1.f) Radius = float(GameSettingOr(G, TEXT("iAIDistanceRadiusMinLocation"), 100.0));   // src: double 0x01012070 (1.0); exe initializer 0x011cde98 (100)
    Radius += FollowerOffset(G, Who, bActorTarget ? Target : 0);
    const float Near = FMath::Max(Radius - float(GameSettingOr(G, TEXT("fFollowSlowdownZoneWidth"), 150.0)), Radius * float(GameSettingOr(G, TEXT("fFollowStopZoneMinMult"), 0.5)));   // src: 0x00643f20; initializers 0x011cde74 (150, float 0x010231d0), 0x011cd420 (0.5, float 0x01016248)
    const float Move = bTargetMoving ? Near : Radius;
    const float MatchZone = float(GameSettingOr(G, TEXT("fFollowMatchSpeedZoneWidth"), 128.0));      // src: initializer 0x011cd85c (128, float 0x0101e704)
    const bool bComplete = !S.bPathAsk;                                               // IsPathingComplete 0x008b3bb0 (ActorMover 0x009dcd40): no asked walk running
    const NvForms::FPackage::FLoc* Loc = Pk.Data.Location1.Num() ? &Pk.Data.Location1[0] : nullptr;
    if (Pk.Data.PackageType == 1 && Loc && (Loc->Type < 2 || Loc->Type == 6) && WithinPackagePlace(G, Who, Pk.Data))
    {
        Advance(G, S, 1);                                                             // SetProcessTarget(+1); the must-complete stop-and-re-pick: U_Follow
        if (Pk.Data.GeneralFlags & 0x800) { NvEvaluateActorPackage(G, Who, false); return; }
        if (!bComplete) StopMove(G, S);
    }
    else
    {
        float MinMove = Move * 0.75f;                                                 // src: double 0x0101de30 (0.75)
        MinMove = FMath::Min(MinMove, float(GameSettingOr(G, TEXT("fAIMoveDistanceToRecalcFollowPath"), 300.0)));   // src: initializer 0x011cd950 (300, float 0x01013dc0)
        const float Extra = S.bInCombat ? 0.f : 50.f;                                // src: float 0x0101b268 (50) with no combat package
        const float Stop = Radius + MatchZone * 0.5f;                                 // src: 0x00643fa0 (double 0x01011588 = 0.5)
        const float TargetMovement = float(FVector::Dist(S.PackageTargetPos, TargetPos));   // +0xfc was just set: 0 (as in the exe)
        const bool bActorMoving = !S.MoveVel.IsZero();
        if ((bActorMoving || Distance > Stop) && (TargetMovement > MinMove || ((bTargetMoving || FVector::Dist(S.Pos, TargetPos) > double(Move + Extra)) && bComplete)))
        {
            AskWalk(S, TargetPos, T.Cell, T.World, Move);                            // Actor_SetPathfindingGoal(target pos, cell, world, move distance)
            S.PackageTargetPos = T.Pos;
        }
        if (S.bPathAsk)                                                               // !IsPathingComplete: the move mode
        {
            bool bRun = (Pk.Data.GeneralFlags & 0x2000) != 0 && (!bActorTarget || (TFlags & 0x200));   // SetActorDetectionState(0x101, target runs): Always Run (TESPackage::GetAlwaysRun 0x0067a480) -> 513
            const float WalkZone = Radius * float(GameSettingOr(G, TEXT("fFollowWalkZoneMult"), 1.0));   // src: 0x00643f70; initializer 0x011ce00c (1.0: fld1)
            if (bActorTarget)
            {
                if (WalkZone > Distance && !bTargetMoving) bRun = false;
                else if ((TFlags & 0x500) == 0x400 || Distance > Radius + MatchZone || (TFlags & 0x200)) bRun = true;   // 0x00643fd0 (r + match width); the player's flag 0x800: not kept
            }
            S.bPathRun = bRun;
        }
    }
    if (Distance < Near && S.bPathAsk && !S.bTurning) { S.bPathAsk = false; S.Walk.Reset(); StopMove(G, S); }   // Actor_EndMovement 0x0087faa0
}
// ================================================================ escort (procedures 17, 14, 13, 7: the Escort list 8; EscortActorPackageData, escortpackage.cpp)
static FNvUnproven U_Escort(TEXT("AI"), TEXT("escort steps: the parts not ported"), TEXT("todo: 0x008db4f0 SelectTarget (step 17): object id / object type targets (the area search GetReferencesInArea 0x0046f280 with IsValidPickTarget in TESPackage_GetEscortTargetForPackage 0x006780e0: the step moves on with no target), the 0.15-day timer, SetPackageForActor, Actor_CouldBeFollowing 0x008bc860 in GetNumEscortedActorsOfType 0x009f0a80, the follower add / player follower cap (iNumberActorsAllowedToFollowPlayer); the escorted list is not saved (EscortActorPackageData::SaveGame 0x009f0bb0); step 14: the special idle free 0x00498910 (ProcessActivate: its actor-target port ProcessActivateActor, U_DialoguePackage); step 13: the Escort branch (the other branches: WaitStep, U_Step13), the target's dead-package never-run mark, actor vfn +0x660 after ClearLookAtTarget; step 7 (vfn_7b4 0x008dfa10): the escorted item delivery with no target actor (GetObjectBeingEscorted 0x008a2d40, PutItemInReference, InitDefaultWorn), the head-track reset, ResetAlertState 0x008d8220 in the run choice, GetAttackChance 0x008daa20 (taken as run in combat), SetCanWalk; the path race of ShouldWaitForEscortTarget 0x008df1e0 is made at once (the game's path manager answers in a later frame)"));
// The length of a found route (PathingSolution::CalculatePathLength 0x006e7800: the node to node distances, door steps skipped).
float RouteLength(const NvNav::FPath& P)
{
    float L = 0.f;
    for (const NvNav::FLeg& Leg : P.Legs) for (int32 I = 1; I < Leg.Nodes.Num(); ++I) L += float(FVector::Dist(Leg.Nodes[I - 1].Pos, Leg.Nodes[I].Pos));
    return L;
}
// port: 0x008df1e0 HighProcess::ShouldWaitForEscortTarget part: range = the escort distance (TESPackage_GetEscortFollowDistance 0x006784c0: PKE2 for an Escort package,
//   else 256), at least 200; the player as the escorted one -> that range; else in an interior cell fAIEscortWaitDistanceInterior, outside range x
//   fAIEscortWaitDistanceExterior; while walking + fAIEscortHysteresisWidth. Too far = d^2 > r^2 x 0.44444 (double 0x01088140). Past r: wait when the escorter's
//   route to the place is shorter than the escorted one's (CalculatePathLength 0x006e7800), else when it is not walking. Left out: U_Escort.
bool EscortWait(UNvGame& G, int64 Who, int64 Other, const FPackageData& Pk, bool& bTooFar)
{
    const FNvRefState& S = G.Ref(Who); const FNvRefState& O = G.Ref(Other);
    int32 Range = Pk.Data.PackageType == 2 ? int32(Pk.Data.EscortDistance.Get(0)) : 0x100;
    if (Range <= 200) Range = 200;
    float R;
    if (Other == NvPlayerRef) R = float(Range);
    else if (G.IsInteriorCell(S.Cell)) R = float(GameSettingOr(G, TEXT("fAIEscortWaitDistanceInterior"), 512.0));   // src: initializer 0x011cdbac (512, float 0x010231a0)
    else R = float(Range) * float(GameSettingOr(G, TEXT("fAIEscortWaitDistanceExterior"), 2.0));               // src: initializer 0x011cd82c (2.0, float 0x010162c0)
    if (S.bPathAsk) R += float(GameSettingOr(G, TEXT("fAIEscortHysteresisWidth"), 50.0));                    // src: initializer 0x011cd1c8 (50, float 0x0101b268)
    const double D2 = FVector::DistSquared(S.Pos, O.Pos), R2 = double(R) * R;
    bTooFar = D2 > R2 * 0.44444000720977783;
    if (D2 <= R2) return false;
    bTooFar = false;
    FVector Pos; int64 Cell = 0, World = 0;
    NvNav::FWalker W1, W2; NvNav::FPath P1, P2;
    if (PackagePlace(G, Who, Pk.Data, Pos, Cell, World) && NvNav::WalkerOf(G, Who, W1) && NvNav::WalkerOf(G, Other, W2)
        && NvNav::FindPath(G, { S.Pos, S.Cell, S.World }, { Pos, Cell, World }, W1, 0.f, P1) && NvNav::FindPath(G, { O.Pos, O.Cell, O.World }, { Pos, Cell, World }, W2, 0.f, P2)
        && P1.bFound && P2.bFound && RouteLength(P1) < RouteLength(P2)) return true;
    return !S.bPathAsk;
}
bool IsActorTarget(UNvGame& G, int64 Id) { return Id == NvPlayerRef || (Id && ActorSig(G.Ref(Id).BaseSig)); }
// port: 0x008db4f0 HighProcess::SelectTarget (step 17) part + 0x006780e0 TESPackage_GetEscortTargetForPackage part (kinds 0 and 3) + 0x009f0a20
//   EscortActorPackageData::RegisterActor full: the target = the package target reference (kind 0) or the actor's linked reference (kind 3). None -> the player
//   when he is on the escorted list, the step moves on. An actor that is not the player goes on the escorted list; the player as target -> the target stays the
//   player. One target found and counted -> the step moves on. Left out: U_Escort.
void EscortSelectTarget(UNvGame& G, int64 Who, const FPackageData& Pk)
{
    FNvRefState& S = G.Ref(Who);
    if (Pk.Data.Target1.IsEmpty()) return;
    const int32 Kind = Pk.Data.Target1[0].Type;
    if (Kind != 0 && Kind != 3) { G.NotePartial(TEXT("AI package"), TEXT("partial: an escort target by object id / object type needs the area search (U_Escort); the step moves on")); Advance(G, S, 1); return; }
    bool bPlayer = S.Escorted.Contains(NvPlayerRef);
    int64 Target = Kind == 0 ? int64(Pk.Data.Target1[0].Value) : S.LinkedRef;
    if (Target && !G.Ref(Target).bLoaded && Target != NvPlayerRef) Target = 0;
    S.PackageTarget = Target;
    if (!Target) { if (bPlayer) S.PackageTarget = NvPlayerRef; Advance(G, S, 1); return; }
    int32 Left = 1;
    if (IsActorTarget(G, Target)) { if (Target != NvPlayerRef) S.Escorted.AddUnique(Target); else { bPlayer = true; --Left; } }
    if (bPlayer) S.PackageTarget = NvPlayerRef;
    if (Left > 0) Left -= S.Escorted.Contains(Target) ? 1 : 0;                   // GetNumEscortedActorsOfType (kind 0: the target form)
    if (Left <= 0) Advance(G, S, 1);
}
// port: HighProcess::Update 0x008eeec0 case 14 (exe 0x008f1388) part: ProcessActivate(actor, 0) on the target (ProcessActivateActor, the actor-target port of
//   0x008e9640); activated -> the step moves on. Left out: the special idle free (IsNodeKindSupported 0x008ba530 -> 0x00498910), U_Escort.
void ActivateActorStep(UNvGame& G, int64 Who, const FPackageData& Pk, float Dt)
{
    if (ProcessActivateActor(G, Who, Pk.Data, true, Dt)) Advance(G, G.Ref(Who), 1);
}
// port: 0x00962620 PlayerCharacter_GetNumberOfFollowers part: the actors with a Follow package (type 1) whose process target is the player. Part: the game walks the
//   player's own follower list (and drops the ones that no longer follow); that list is not kept here: the active actors are counted.
int32 PlayerFollowers(UNvGame& G)
{
    int32 N = 0;
    for (const int64 Id : G.GetActiveRefs()) { const FNvRefState& A = G.Ref(Id); const auto* AP = A.CurrentPackage ? Package(G, A.CurrentPackage) : nullptr; N += AP && AP->Data.PackageType == 1 && A.PackageTarget == NvPlayerRef; }
    return N;
}
// port: 0x00677570 IsTargetInRange part (left out: U_Step13): the process target in the space of the package's second location, and within the radius of its place
//   (TESPackage_GetSecondLocationCoord 0x00675360: read as GetLocationCoord on the second location, same cases as PackagePlace).
bool TargetInSecondRange(UNvGame& G, int64 Who, const NvForms::FPackage& P, float Radius)
{
    const FNvRefState& S = G.Ref(Who); if (!S.PackageTarget || P.Location2.IsEmpty()) return false;
    NvForms::FPackage P2 = P; P2.Location1 = P.Location2;
    FVector At; int64 Cell = 0, World = 0; if (!PackagePlace(G, Who, P2, At, Cell, World)) return false;
    const FNvRefState& T = G.Ref(S.PackageTarget);
    if (!SbSameSpace(T.Cell, T.World, Cell, World)) return false;
    return Radius >= float(int32(FVector::Dist(At, T.Pos)));
}
static FNvUnproven U_Step13(TEXT("AI"), TEXT("procedure 13 (wait): the parts not ported"), TEXT("todo: 0x008eeec0 HighProcess::Update case 13: TESPackage_SetNeverRun 0x00674e70 on a deleted / dead target (no never-run list here), the talk package (type 0x1c) between NPCs (U_DialoguePackage), the other-package Follow distance branch (the actor's current package of type 1 while the running one is not: one package here), IsActorVisibleToActor -> SetActorProcessState for the escorted actor (no detection: U_CombatDetect), the look-at clear (ClearLookAtTarget, ResetHeadTrackingTarget); 0x00677570 IsTargetInRange: the second location's own range test (0x0067f220 LookupAndStore), the radius < 0 path; 0x00962620: the player's follower list"));
// port: 0x008eeec0 HighProcess::Update case 13 (exe 0x008f0bfd .. 0x008f12f6) part (left out: U_Step13, U_Escort): in combat -> step + 1. No target -> SetTargetForPackage; still
//   none -> + 1. A Follow package: list 7 with a second location -> + 1 once the target is within the PKFD trigger radius of that place (IsTargetInRange); else + 1 while
//   the player has fewer followers than iNumberActorsAllowedToFollowPlayer. Others: a deleted / disabled target -> + 1; a dead one -> stop here; a dialogue package (0xf) -> - 1;
//   not waiting (TESPackage_GetWaiting 0x008a6290, flag 0x10000): list 22 (a Find for an NPC: travel, activate, 13) -> once the game time passes the activation time +
//   fAIConversationExploreTime -> the time is kept, - 1 (activate again); an Escort: the player as target, not to be waited for (ShouldWaitForEscortTarget) -> + 1; another
//   actor on a Follow package: its step becomes 1 (process +0x284), ours + 1; else - 2 (to SelectTarget). Then StopMoving 0x008b3ab0.
void WaitStep(UNvGame& G, int64 Who, const FPackageData& Pk)
{
    FNvRefState& S = G.Ref(Who); const NvForms::FPackage& P = Pk.Data;
    if (S.bInCombat) { Advance(G, S, 1); return; }                                  // exe 0x008f0c0a: Actor_IsInCombat -> 0x008f12da SetProcessTarget(1)
    if (!S.PackageTarget) FindTarget(G, Who, P);
    if (!S.PackageTarget) Advance(G, S, 1);
    else if (P.PackageType == 1)
    {
        if (ProcIndex(G, P, S.LinkedRef) == 7 && P.Location2.Num()) { if (TargetInSecondRange(G, Who, P, P.FollowTriggerRadius.Get(0.f))) Advance(G, S, 1); }   // GetPatrolData 0x00675950 (the Follow data) +8: PKFD
        else
        {
            double Max = 6; if (!G.Script.GameSetting(TEXT("iNumberActorsAllowedToFollowPlayer"), Max)) Max = 6;   // src: DAT_011cdad0 iNumberActorsAllowedToFollowPlayer (initializer: push 6)
            if (PlayerFollowers(G) < int32(Max)) Advance(G, S, 1);
        }
    }
    else
    {
        const int64 Target = S.PackageTarget; FNvRefState& T = G.Ref(Target);
        if (T.bDeleted || T.bDisabled) Advance(G, S, 1);
        else if (T.bDead) return;                                                   // HasHealth (vtable +0x22c, 1): SetNeverRun, then out (U_Step13)
        else if (P.PackageType == 0xf) { Advance(G, S, -1); return; }
        else if (!(P.GeneralFlags & 0x10000))
        {
            if (ProcIndex(G, P, S.LinkedRef) == 0x16)
            {
                double Explore = 0.25; if (!G.Script.GameSetting(TEXT("fAIConversationExploreTime"), Explore)) Explore = 0.25;   // src: DAT_011cd968 fAIConversationExploreTime (initializer: 0.25, exe data 0x0101622c)
                const float Now = float(G.GameHour);                                 // Calendar::GetGameTime 0x00867da0
                if (Now >= float(Explore) + S.ExploreStart) { S.ExploreStart = Now; Advance(G, S, -1); }   // process +0x294 (m_fFirstDialogueValue)
            }
            else if (P.PackageType == 2 && IsActorTarget(G, Target))
            {
                bool bTooFar = false;
                if (Target == NvPlayerRef) { if (!EscortWait(G, Who, Target, Pk, bTooFar)) Advance(G, S, 1); }
                else
                {
                    const auto* TP = Package(G, T.CurrentPackage);
                    if (TP && TP->Data.PackageType == 1) { T.PackageStep = FMath::Clamp(1, 0, FMath::Max(0, ProcList(ProcIndex(G, TP->Data, T.LinkedRef)).Num() - 1)); Advance(G, S, 1); }   // SetProcedureIndexRunning(1) on the target's process
                    else Advance(G, S, -2);
                }
            }
        }
    }
    StopMove(G, S);                                                                  // Actor StopMoving 0x008b3ab0
}
// port: 0x008dfa10 HighProcess::vfn_7b4 (the Escort step 7) part. The target: the process target, else FindTarget; no actor -> the step moves on. A target actor that
//   is not the player must be on a Follow package or a must-complete one, else step 0. A deleted / disabled target (kinds 0 and 3) -> the step moves on. In the
//   package place: the escorted one not to be waited for -> its Follow step moves on (a must-complete one is re-picked), ours moves on; then stop. Not there:
//   waiting (or a non-player target whose package blocks greetings, 0x00678610) while walking -> stop, back one step (13). The move mode: run in combat
//   (GetAttackChance 0x008daa20); too far -> walk; Always Run -> run. Standing: seated -> get up; nobody to wait for -> the walk to the package place
//   (PathToLocation, its location radius). Left out: U_Escort.
void EscortStep(UNvGame& G, int64 Who, const FPackageData& Pk, float Dt)
{
    FNvRefState& S = G.Ref(Who);
    int64 Target = S.PackageTarget;
    if (!IsActorTarget(G, Target)) { Target = FindTarget(G, Who, Pk.Data); if (!IsActorTarget(G, Target)) { Advance(G, S, 1); return; } }
    FNvRefState& T = G.Ref(Target);
    const bool bActorT = Target != Who;
    if (bActorT && Target != NvPlayerRef)
    {
        const auto* TP = Package(G, T.CurrentPackage);
        if (!TP || (TP->Data.PackageType != 1 && !(TP->Data.GeneralFlags & 0x800))) { S.PackageStep = 0; return; }   // SetProcedureIndexRunning(0)
    }
    const int32 Kind = Pk.Data.Target1.Num() ? Pk.Data.Target1[0].Type : -1;
    if (bActorT && (Kind == 0 || Kind == 3) && (T.bDisabled || (T.bDeleted && !T.LinkedRef))) { Advance(G, S, 1); return; }
    bool bTooFar = false;
    const bool bWait = bActorT && EscortWait(G, Who, Target, Pk, bTooFar);
    if (Pk.Data.Location1.Num() && WithinPackagePlace(G, Who, Pk.Data))
    {
        if (bActorT && !bWait)
        {
            const auto* TP = Package(G, T.CurrentPackage);
            const TArray<int32>& TL = TP ? ProcList(ProcIndex(G, TP->Data, T.LinkedRef)) : TArray<int32>();
            if (Target != NvPlayerRef && TL.IsValidIndex(T.PackageStep) && TL[T.PackageStep] == 6)
            {
                Advance(G, T, 1);
                if (TP->Data.GeneralFlags & 0x800) { StopMove(G, T); S.bAnimDone = true; NvEvaluateActorPackage(G, Target, false); Advance(G, S, 1); return; }   // StopPackage, EndMovement, CheckForNewPackage
            }
            Advance(G, S, 1);
        }
        else if (!bActorT) Advance(G, S, 1);                                          // the escorted item delivery: U_Escort
        if (S.bPathAsk) { S.bPathAsk = false; StopMove(G, S); }
        return;
    }
    bool bRun = S.bInCombat;
    if (bActorT)
    {
        const auto* TP = Target != NvPlayerRef ? Package(G, T.CurrentPackage) : nullptr;
        if ((bWait || (TP && IsBlocking(TP->Data.PackageType))) && S.bPathAsk) { S.bPathAsk = false; StopMove(G, S); Advance(G, S, -1); return; }
        if (bTooFar) bRun = false; else if (Pk.Data.GeneralFlags & 0x2000) bRun = true;
    }
    if (!S.bPathAsk)
    {
        if (S.SitSleepState == 4 || S.SitSleepState == 9) { BeginStandUp(G, Who); return; }
        FVector Pos; int64 Cell = 0, World = 0;
        if ((!bActorT || !bWait) && PackagePlace(G, Who, Pk.Data, Pos, Cell, World)) AskWalk(S, Pos, Cell, World, float(PackageLocRadius(G, S, Pk.Data)));
    }
    S.bPathRun = bRun;
}
// ================================================================ acquire (procedure 3; process vtable +0x7d0 0x008ebc60) and the search for things to take
static FNvUnproven U_Acquire(TEXT("AI"), TEXT("acquire step: the parts not ported"), TEXT("todo: 0x008ebc60 HighProcess::ProcessAcquire: left out: the get-up package (Actor vtable +0x418 0x008a75a0: here BeginStandUp, then the step waits), the wearable branch's InitDefaultWorn 0x006047c0 / TESCreature 0x005f9e00 (no re-equip here), the walk / run flag refresh (0x008846e0 / 0x00884f80), a list-26 package's +2 test on the package's +0x38 list (0x0041d8a0, the list's meaning not found: +1 is taken), the actor-target records: pickpocket (state 4, vfn_838 0x008ebb50), kill (state 5, LowProcess_ProcessKill), buy (state 2, vfn_830 0x008e59c0), state 3 (vfn_834); the use-item-at / type-16 object types (1, 5, 6, 10, 11, 14, 15, 21, 24, 8: m_ePackageObjectType). 0x0091ae00 MiddleHighProcess_SetTargetData: object id form lists (0x55: the f4c / f50 list walk) and factions (8 -> f90 / 0x1c), the object types 24-27 (actor effects, 0x004534f0), 0 (magic item) and the weapon / wearable types 12, 19, 20, 22, 23 out of combat (LowProcess::CollectSearchResults 0x00910e20, 2952 bytes: not read): no search is made for them; the reserve test (GetFirstFreeMarkerIndex) only on furniture; the search location's cell (GetSearchLocationCell): the references are the active ones. 0x0090dd80 CheckPackageMatch: the faction condition (f90), the levelled creature's original base, the weapon health rule (type 40 in combat), the inventory entries' worn / health tests and extra data. 0x008e2b00 vfn_818: CanBeUsed is the owner test (IsAnOwner 0x005785e0, no faction use), the vendor's buy test (TESAIForm_SellBuysItem, gold), the lockpick test (state 1, g_pLockpickItem), the 0x00566950 test (not read); TESObjectREFR_SetTargeted. 0x00679e00 MatchesObjectType: actor effects 25 / 26 / 27 (spell traits: no actor effects here). 0x008e9640 ProcessActivate's activate idle (FindSpecialIdletoPlay) is not played; a container's take moves the items at once (TESObjectREFR::Activate with an item, not read)"));
// port: 0x00679e00 MatchesObjectType part (left out: U_Acquire): a form against a package object type (form types: 21 ACTI 1, 25 BOOK 3, 27 CONT 5, 28 DOOR 6, 30 LIGH 8,
//   31 / 50 / 103 / 108 / 115 / 116 9, 38 FLOR 10, 39 FURN 11, 42 NPC_ 14 / 28, 43 CREA 15 / 28, 46 KEYM 16, 47 ALCH 17 / food 18, 29 INGR 7 / food 18, 26 CLOT 4 / 20,
//   24 ARMO 2 / 19 / 20, 40 WEAP 12 / 19 / 20, melee 22 (0x006450c0: anim type 0-2), ranged 23 (0x004c0c30: 3-13), 41 AMMO 13 / 19 / 20, 20 SPEL 24).
bool MatchesObjectType(UNvGame& G, int64 Form, int32 Type)
{
    if (!Form || !Type) return false;
    switch (FormTypeOf(G, Form))
    {
    case 21: return Type == 1;  case 25: return Type == 3;  case 27: return Type == 5;  case 28: return Type == 6;  case 30: return Type == 8;
    case 31: case 50: case 103: case 108: case 115: case 116: return Type == 9;
    case 38: return Type == 10; case 39: return Type == 11; case 42: return Type == 14 || Type == 28; case 43: return Type == 15 || Type == 28; case 46: return Type == 16;
    case 47: return Type == 17 || (Type == 18 && IsFood(G, Form));                 // the effect list's virtual +4 = AlchemyItem_IsFood 0x00402a90 (see IsFood)
    case 29: return Type == 7 || (Type == 18 && IsFood(G, Form));                  // IngredientItem_IsFood 0x00409a10
    case 26: return Type == 4 || Type == 20;
    case 24: return Type == 2 || Type == 19 || Type == 20;
    case 41: return Type == 13 || Type == 19 || Type == 20;
    case 20: return Type == 24;
    case 40:
    {
        if (Type == 12 || Type == 19 || Type == 20) return true;
        if (Type != 22 && Type != 23) return false;
        FNvRecord R; FString E; NvForms::FWeapon W; if (!G.Reader->ReadRecord(Form, R, E) || !NvForms::NvReadWeapon(*G.Reader, R, W, E)) return false;
        const uint32 A = W.Dnam.AnimationType;                                      // TESObjectWEAP data.eType = WEAP DNAM animation type
        return (Type == 22 && A <= 2) || (Type == 23 && A >= 3 && A <= 13);
    }
    default: return false;
    }
}
// The reference's count (ExtraDataList_GetCount, the XCNT extra): 1 when it has none.
int32 RefCount(const FNvRefState& T) { return T.Misc.Contains(TEXT("Count")) ? FMath::Max(1, int32(T.Misc.FindRef(TEXT("Count")))) : 1; }
// port: 0x0090dd80 CheckPackageMatch part (left out: U_Acquire): the GetReferencesInArea callback. Skipped: none, the actor itself, deleted, temporary (bDynamic), disabled.
//   A match (the process's object type: MatchesObjectType; or its object = the base; or neither set) -> a record (ref, base, its count); a light that cannot be carried
//   (LIGH flag 2, 0x0046f070) and a book that cannot be taken (BOOK flag 2, 0x0073b460) are no match. Then the inventory of a container (form type 27) or of an actor (not the
//   player) for the object types 0, 2-4, 7-10, 12, 13, 16-20, 22, 23: each item that matches -> a record (ref, item, the count held, inventory 1), same space only.
void AcquireMatch(UNvGame& G, int64 Who, int64 Object, int32 Type, int64 Ref, TArray<FNvRefState::FAcquire>& Out)
{
    if (!Ref || Ref == Who) return;
    FNvRefState& T = G.Ref(Ref);
    if (!T.bLoaded || T.bDeleted || T.bDynamic || T.bDisabled) return;
    const int32 Ft = FormTypeOf(G, T.Base); const bool bActor = ActorSig(T.BaseSig);
    auto Match = [&](int64 Form) { return Type ? MatchesObjectType(G, Form, Type) : Object ? Object == Form : true; };
    bool bMatch = Match(T.Base);
    if (bMatch && (Ft == 30 || Ft == 25))
    {
        FNvRecord R; FString E;
        if (Ft == 30) { NvForms::FWorldObject O; if (G.Reader->ReadRecord(T.Base, R, E) && NvForms::NvReadWorldObject(*G.Reader, R, O, E) && O.Light && !(O.Light->Flags & 2)) bMatch = false; }
        else { NvForms::FItemForm B; if (G.Reader->ReadRecord(T.Base, R, E) && NvForms::NvReadItemForm(*G.Reader, R, B, E) && (B.BookFlags & 2)) bMatch = false; }
    }
    if (bMatch) { FNvRefState::FAcquire A; A.Ref = Ref; A.Form = T.Base; A.Count = RefCount(T); Out.Add(A); }
    static const TSet<int32> InvTypes = { 0, 2, 3, 4, 7, 8, 9, 10, 12, 13, 16, 17, 18, 19, 20, 22, 23 };
    if ((InvTypes.Contains(Type) && bActor && Ref != NvPlayerRef) || Ft == 27)
    {
        const FNvRefState& Me = G.Ref(Who);
        if (!SbSameSpace(T.Cell, T.World, Me.Cell, Me.World)) return;
        G.ItemCount(Ref, 0);                                                       // fills the base container's items on first use
        for (const auto& It : T.Items) if (It.Value > 0 && Match(It.Key)) { FNvRefState::FAcquire A; A.Ref = Ref; A.Form = It.Key; A.Count = It.Value; A.bInventory = true; Out.Add(A); }
    }
}
// port: 0x008e2b00 HighProcess::vfn_818 part (left out: U_Acquire): each found record is weighed; an actor base as the thing (42 / 43) stays; an owned thing this actor may not
//   use, or one on an actor: alive character -> state 0, kept; dead character / owner's own... (the buy branch: U_Acquire); not an actor: take allowed (PKDT type flag 0x400) ->
//   state 3 (4 with a lock when the record's state is 1); a dead actor: kept; a living one with take -> 4 / kill (0x200) -> 5 out of combat; a creature with neither -> dropped.
//   Not owned: value = the distance. Kept ones go to the list; then the bubble sorts by state (0x0091b580) and by value (0x0091b640), as the game swaps them.
void AcquireWeigh(UNvGame& G, int64 Who, const NvForms::FPackage& P, TArray<FNvRefState::FAcquire>& Found)
{
    FNvRefState& S = G.Ref(Who);
    const bool bTake = (P.TypeFlags & 0x400) != 0, bKill = (P.TypeFlags & 0x200) != 0;   // IsFlag400Set 0x008e3120 / SearchGetAllowKilling 0x008e3100 (PKDT +0x24)
    for (FNvRefState::FAcquire& B : Found)
    {
        const FNvRefState& Q = G.Ref(B.Ref);
        const int32 Ft = FormTypeOf(G, B.Form); bool bKeep = true;
        const bool bQActor = ActorSig(Q.BaseSig), bQChar = Q.BaseSig == TEXT("NPC_");
        if (Ft == 42 || Ft == 43) bKeep = true;
        else if ((RefOwner(G, Q) && !IsAnOwner(G, Q, Who, false)) || bQActor)
        {
            bool bE = false, bJ = false, bDeferred = false;
            if (bQChar && !Q.bDead) { B.State = 0; bDeferred = true; }   // the buy branch (a living vendor) is U_Acquire: such a record stays with state 0, as the "a character" else
            if (!bDeferred)
            {
                if (!bQActor) bE = bTake;
                else if (Q.bDead) bKeep = true;
                else if (bQChar) { bE = bTake; bJ = bKill; }
                if (bE || bJ)
                {
                    if (!bQActor) { if (B.State == 1) B.State = 4; else B.State = 3; }
                    else if (bE) { if (!S.bInCombat) B.State = 4; else bKeep = false; }
                    else if (bJ) { if (!S.bInCombat) B.State = 5; else bKeep = false; }
                    B.bTake = bE; B.bSteal = bJ;
                }
                else if (S.BaseSig == TEXT("CREA")) bKeep = false;
                else if (!Q.bDead && bQActor) bKeep = false;                       // a living creature: the 0x00566950 branch is not read (U_Acquire)
                else if (!bQActor) bKeep = false;
            }
        }
        else B.Value = int32(FVector::Dist(S.Pos, Q.Pos));                          // TESObjectREFR_GetDistanceFromReference
        if (bKeep) S.AcquireList.Add(B);
    }
    auto Bubble = [&](auto Key)
    {   // the game's list sort: outer from the head, inner from the outer on, swap when the outer's key is larger, until a pass swaps nothing
        TArray<FNvRefState::FAcquire>& L = S.AcquireList; bool bChanged = true;
        for (int32 O = 0, N = L.Num(); N != 0 && bChanged && O < L.Num(); ++O, --N) { bChanged = false; for (int32 I = O; I < L.Num(); ++I) if (Key(L[O]) > Key(L[I])) { Swap(L[O], L[I]); bChanged = true; } }
    };
    Bubble([](const FNvRefState::FAcquire& A) { return A.State; });
    Bubble([](const FNvRefState::FAcquire& A) { return A.Value; });
}
// port: 0x00672930 TESPackage_GetInitialTargetCount full: no target 0; a reference / linked reference 1; the PTDT count when over 0; else list 28 -> 1, lists 2, 3, 26 -> no limit.
int32 InitialTargetCount(UNvGame& G, const FNvRefState& S, const NvForms::FPackage& P)
{
    if (P.Target1.IsEmpty()) return 0;
    const auto& T = P.Target1[0];
    if (T.Type == 0 || T.Type == 3) return 1;
    if (T.CountOrDistance > 0) return T.CountOrDistance;                         // 0x0044ddc0 on the target record: +8 = the PTDT count
    const int32 L = ProcIndex(G, P, S.LinkedRef);
    return L == 28 ? 1 : (L == 2 || L == 3 || L == 26) ? 0x7fffffff : 0;
}
// port: 0x0091ae00 MiddleHighProcess_SetTargetData part (the Find with an object id / type; left out: U_Acquire): when the acquire list is empty, the references within the
//   radius (the search location's radius, else the whole interior cell, else fAIAcquireObjectDistance) of the search place go through AcquireMatch, then AcquireWeigh; the count
//   left = GetInitialTargetCount. Then the first record is taken off the list (m_pDetectionData60); a buy record names its owner's actor; with reserving (procedure list 2-5, 26:
//   0x00678d00) a furniture with no free marker is passed over. Returns the record's reference.
int64 AcquireSearch(UNvGame& G, int64 Who, const NvForms::FPackage& P)
{
    FNvRefState& S = G.Ref(Who);
    const auto& T = P.Target1[0];
    if (S.AcquireList.IsEmpty())
    {
        int64 Object = 0; int32 Type = 0; bool bSearch = true;
        if (T.Type == 1)
        {
            const FString Sig = G.FormSig(T.Value);
            if (Sig == TEXT("FLST") || Sig == TEXT("FACT")) bSearch = false; else Object = T.Value;   // U_Acquire
        }
        else if (T.Type == 2)
        {
            Type = int32(T.Value);
            const bool bCollect = (Type == 12 || Type == 19 || Type == 20 || Type == 22 || Type == 23) && !S.bInCombat;
            if ((Type >= 24 && Type <= 27) || Type == 0 || bCollect) bSearch = false;    // U_Acquire (CollectSearchResults, actor effects)
        }
        if (bSearch)
        {
            FVector Pos = S.Pos; int64 Cell = S.Cell, World = S.World;
            double Radius = GameSettingOr(G, TEXT("fAIAcquireObjectDistance"), 4000.0);   // src: DAT_011cdebc fAIAcquireObjectDistance (initializer: default 4000.0, exe data 0x0104fabc)
            if (P.Location1.Num())
            {   // TESPackage_GetPackageSearchLocation 0x00672f20 (a Find: the first location) / GetSearchLocationRadius 0x006758a0
                FVector At; int64 C2 = 0, W2 = 0; if (PackagePlace(G, Who, P, At, C2, W2)) { Pos = At; Cell = C2; World = W2; }
                const int32 R = PackageLocRadius(G, S, P);
                Radius = R > 0 ? double(R) : (!World && G.IsInteriorCell(Cell)) ? double(FLT_MAX) : Radius;   // src: DAT_01016970 = FLT_MAX in an interior (TESObjectCELL::IsCellInterior 0x00425fd0)
            }
            TArray<FNvRefState::FAcquire> Found;
            for (const int64 Id : G.GetActiveRefs().Array())
            {
                const FNvRefState& R = G.Ref(Id);
                if (R.bLoaded && SbSameSpace(R.Cell, R.World, Cell, World) && FVector::Dist(R.Pos, Pos) <= Radius) AcquireMatch(G, Who, Object, Type, Id, Found);
            }
            AcquireWeigh(G, Who, P, Found);
        }
        S.AcquireLeft = InitialTargetCount(G, S, P);
    }
    const int32 L = ProcIndex(G, P, S.LinkedRef);
    const bool bReserve = Who != NvPlayerRef && ((L >= 2 && L <= 5) || L == 26);
    while (S.AcquireList.Num())
    {
        S.Acquiring = S.AcquireList[0]; S.AcquireList.RemoveAt(0);
        int64 R = S.Acquiring->Ref;
        if (S.Acquiring->State == 2) { const int64 O = RefOwner(G, G.Ref(R)); if (!O || !ActorSig(G.FormSig(O))) continue; R = 0; for (const int64 Id : G.GetActiveRefs()) if (G.Ref(Id).Base == O) { R = Id; break; } }   // ProcessLists_GetActorRefInHigh
        if (bReserve && R && R != S.PackageTarget && G.Ref(R).BaseSig == TEXT("FURN") && !HasFreeMarker(G, R, false)) continue;
        return R;
    }
    return 0;
}
// port: 0x008ee220 HighProcess::vfn_80c full + 0x00891db0 Actor_HasObjects full + 0x004cffe0 CheckItemRequirement part (the count): the actor holds the package's count of
//   the target: a reference / linked reference -> its base, count 1 x its own count; an object id -> that form; an object type -> any item of that type, summed.
bool HasAcquired(UNvGame& G, int64 Who, const NvForms::FPackage& P, int32 Count)
{
    if (P.Target1.IsEmpty()) return false;
    const auto& T = P.Target1[0]; FNvRefState& S = G.Ref(Who);
    G.ItemCount(Who, 0);
    auto Held = [&](int64 Form, int32 Type) { int32 N = 0; for (const auto& It : S.Items) if (It.Value > 0 && (Form ? It.Key == Form : MatchesObjectType(G, It.Key, Type))) N += It.Value; return N; };
    switch (T.Type)
    {
    case 0: case 3:
    {
        const int64 Ref = S.PackageTarget ? S.PackageTarget : T.Type == 0 ? int64(T.Value) : S.LinkedRef;   // the running package's target (+0x278), else the PTDT reference / linked reference
        if (!Ref) return false;
        const FNvRefState& R = G.Ref(Ref); return R.Base && Held(R.Base, 0) >= RefCount(R);
    }
    case 1: return Held(int64(T.Value), 0) >= Count;
    case 2: return Held(0, int32(T.Value)) >= Count;
    default: return false;
    }
}
// The take: the record's thing comes to the actor. A loose reference: its own activation (pick up, UNvGame::DefaultActivate). An inventory record: the count moves over.
bool AcquireTake(UNvGame& G, int64 Who, const FNvRefState::FAcquire& A)
{
    const FNvRefState& T = G.Ref(A.Ref);
    if (T.bDeleted || T.bDisabled) return false;
    if (!A.bInventory) return G.Activate(A.Ref, Who);                             // its OnActivate block first, as any activation
    const int32 N = FMath::Min(A.Count, G.ItemCount(A.Ref, A.Form)); if (N <= 0) return false;
    G.AddItem(A.Ref, A.Form, -N); G.AddItem(Who, A.Form, N); return true;
}
// port: 0x008ebc60 HighProcess::ProcessAcquire part (left out: U_Acquire). Seated / asleep -> get up. Holds the count already -> SetProcessTarget(+2 for a list-26 package, else +1).
//   Else no target (or a deleted / disabled one, or no record) -> the search. A Find with a weapon / wearable object type -> ProcessActivate(true); past the first step: the next
//   record (SetProcessTarget(-1), SetTarget its reference) or SetProcessTarget(+1). Else: holds the count -> StopActorMovement and +1 (outside the place of an Eat package -> step 0);
//   no target -> +1; an actor target with a record -> ProcessActivate (pickpocket / kill / buy: U_Acquire); not an actor: with a record -> ProcessActivate(true) (an Eat package:
//   false), with none -> the package's own target reference -> ProcessActivate(true), else +1.
void AcquireStep(UNvGame& G, int64 Who, const FPackageData& Pk, float Dt)
{
    FNvRefState& S = G.Ref(Who); const NvForms::FPackage& P = Pk.Data;
    if (S.SitSleepState == 4 || S.SitSleepState == 9) { BeginStandUp(G, Who); return; }
    int32 H = InitialTargetCount(G, S, P); if (H <= 0) H = 1;
    const auto* T = P.Target1.Num() ? &P.Target1[0] : nullptr;
    const int32 ObjType = T && T->Type == 2 ? int32(T->Value) : 0;                  // PackageTargetRecord::GetTargetObjectType 0x00680080
    const int32 List = ProcIndex(G, P, S.LinkedRef);
    auto Find = [&]() { FindTarget(G, Who, P); };                                    // LowProcess::FindPackageTarget = process +0x8c (0x0091aca0)
    if (!HasAcquired(G, Who, P, H))
    {
        const FNvRefState* Tg = S.PackageTarget ? &G.Ref(S.PackageTarget) : nullptr;
        if (!Tg || Tg->bDeleted || Tg->bDisabled || !S.Acquiring) Find();
    }
    else { Advance(G, S, List == 26 ? 2 : 1); return; }                             // src: 008ebc60: the package's procedure list (+0x18) is 26 -> SetProcessTarget(2)
    if (P.PackageType == 0 && (ObjType == 12 || (ObjType >= 19 && ObjType <= 23)))
    {
        ProcessActivateActor(G, Who, P, true, Dt);
        if (S.PackageStep > 1)
        {
            if (S.AcquireList.Num()) { Advance(G, S, -1); S.Acquiring = S.AcquireList[0]; S.AcquireList.RemoveAt(0); S.PackageTarget = S.Acquiring->Ref; }
            else Advance(G, S, 1);                                                  // wearables (19 / 20): InitDefaultWorn (U_Acquire)
        }
        return;
    }
    if (HasAcquired(G, Who, P, H))
    {
        S.Walk.Reset(); StopMove(G, S);                                             // StopActorMovement (+0x294)
        if (P.PackageType == 3 && !WithinPackagePlace(G, Who, P)) S.PackageStep = 0;   // package +0x13c IsActorWithinPackageRadius; 0x0091ef10 SetProcedureIndexRunning(0)
        else Advance(G, S, 1);                                                      // the list-26 +2 test: U_Acquire (no run-once package here)
        return;
    }
    if (!S.PackageTarget || G.Ref(S.PackageTarget).bDeleted || G.Ref(S.PackageTarget).bDisabled) Find();
    if (!S.PackageTarget) { Advance(G, S, 1); return; }
    const FNvRefState& Tg = G.Ref(S.PackageTarget);
    if (ActorSig(Tg.BaseSig))
    {
        if (!S.Acquiring) { Advance(G, S, 1); return; }
        const int32 St = S.Acquiring->State;
        if (St == 4 || St == 5 || St == 2) { StopMove(G, S); G.NotePartial(TEXT("AI package"), TEXT("partial: an acquire record that steals, kills or buys (U_Acquire); the actor stays")); return; }
        ProcessActivateActor(G, Who, P, false, Dt);
        return;
    }
    if (S.Acquiring)
    {
        if (S.Acquiring->State == 3) { StopMove(G, S); G.NotePartial(TEXT("AI package"), TEXT("partial: an acquire record in state 3 (vfn_834, U_Acquire); the actor stays")); return; }
        ProcessActivateActor(G, Who, P, List != 5, Dt);                           // src: 008ebc60: the current package's procedure list (+0x18 of +0x22c) is 5 (Eat) -> ProcessActivate(false)
    }
    else if (T && ((T->Type == 0 && int64(T->Value) == S.PackageTarget) || (T->Type == 3 && S.LinkedRef == S.PackageTarget))) ProcessActivateActor(G, Who, P, true, Dt);   // GetReferenceTarget 0x00680020
    else Advance(G, S, 1);
}
// ================================================================ guard (procedure 47; GuardActorPackageData, guardpackage.cpp + HighProcess::ProcessGuard 0x00902290)
static FNvUnproven U_Guard(TEXT("AI"), TEXT("guard packages: the parts not ported"), TEXT("todo: 0x00902c80 HighProcess_ProcessGuardWaitToAttack (state 2: face the intruder, draw the weapon, warn again after fGuardPackageAttackRadiusMult / the warning clock, then attack) and the intruder pick of 0x009026c0 HighProcess::SelectMoveTarget (the process' detected-actor list, hostile and within the package target's distance; HighProcess_SayGuardWarning 0x00902bd0): nothing detects yet (U_CombatDetect), so a guard never leaves state 1. Also left out of 0x00902290: a guarded target's mount and its guarded-by list (EnsureGuardedRefData 0x00421310), the run-once guard package's own data, the walk / run choice by the distance left (GetAttackChance 0x008daa20: guards walk), an immobile creature; in 0x009026c0 with nobody detected: ClearCachedTargetReferences(0), SetProcessActive(0), ClearLookAtTarget, and the turn's destination (the process target +0x40 when set, else the package's location form; a location of type 3 (editor location) turns too)"));
// port: 0x006759e0 TESPackage::GetResolvedTargetReference full: the package target when it is a reference (PTDT type 0) or the actor's linked reference (type 3).
int64 PackageTargetRef(const FNvRefState& S, const NvForms::FPackage& P)
{
    if (P.Target1.IsEmpty()) return 0;
    return P.Target1[0].Type == 0 ? int64(P.Target1[0].Value) : P.Target1[0].Type == 3 ? S.LinkedRef : 0;
}
// port: 0x00912db0 LowProcess::StartPackagePathing part (process vtable +0x7f8): a walk to the package's place is asked: the actor's editor place for a "near editor
//   location" (3), the actor itself for "near current location" (2), its linked reference (6), else the location reference; with none of these the process' target.
//   The arrival radius = half the location's radius (no location: half the package target's distance, 30 with no target), at least 15. Then the data's state is 1.
//   Left out: the extra reference +0x40.
void StartPackagePathing(UNvGame& G, int64 Who, const FPackageData& Pk, int32& State)
{
    FNvRefState& S = G.Ref(Who);
    const bool bLoc = Pk.Data.Location1.Num() > 0; const int32 Type = bLoc ? Pk.Data.Location1[0].Type : -1;
    int64 Target = 0; FVector Pos = FVector::ZeroVector; int64 Cell = 0, World = 0; bool bPos = false;
    if (Type == 3) { FNvLocation Home; FString E; if (G.Reader->ReadLocation(Who, Home, E) && Home.HasPosition) { Pos = Home.GamePosition; Cell = Home.CellId; World = Home.WorldId; bPos = true; } }
    else if (Type == 2) Target = Who;
    else if (Type == 6) Target = S.LinkedRef;
    else if (bLoc) Target = LocationRef(S, Pk.Data);
    if (!Target && Type != 3) Target = S.PackageTarget;
    const float Radius = FMath::Max((bLoc ? float(PackageLocRadius(G, S, Pk.Data)) : Pk.Data.Target1.Num() ? float(Pk.Data.Target1[0].CountOrDistance) : 30.f) * 0.5f, 15.f);
    if (Target) { const FNvRefState& T = G.Ref(Target); AskWalk(S, T.Pos, T.Cell, T.World, Radius); State = 1; }
    else if (bPos) { AskWalk(S, Pos, Cell, World, Radius); State = 1; }
}
// port: 0x00902290 HighProcess::ProcessGuard part + 0x00902640 (state 0) full + 0x009026c0 HighProcess::SelectMoveTarget part (state 1, nobody detected):
//   the guarded target = the package target reference, else the guard itself; a seated or sleeping guard gets up and starts over. "At the post" = within the package
//   place, or with no location: closer to the target than the package target's distance (30 with no target). Past state 0, a guard that stands away from the post, or
//   whose walk failed, walks back (StartPackagePathing). State 0: the walk to the post, the warning count and clock are cleared. State 1 at the post: a location with a
//   radius -> the wander step inside it; no location and a target distance -> the wander step round the target with that distance; else, standing: turn to the
//   heading of an XMarkerHeading post when off by more than 1 degree. Left out: U_Guard.
void GuardStep(UNvGame& G, int64 Who, const FPackageData& Pk, float Dt)
{
    FNvRefState& S = G.Ref(Who);
    if (!S.Guard.IsSet()) S.Guard.Emplace();
    FNvGuard& Gd = S.Guard.GetValue();
    int64 Target = PackageTargetRef(S, Pk.Data); if (!Target) Target = Who;
    if (S.PackageTarget != Target) { S.PackageTarget = Target; S.PackageTargetPos = G.Ref(Target).Pos; }
    if (S.SitSleepState == 4 || S.SitSleepState == 9) { Gd.State = 0; BeginStandUp(G, Who); return; }
    const bool bLoc = Pk.Data.Location1.Num() > 0;
    { FVector Pp; int64 Pc = 0, Pw = 0; if (bLoc && !PackagePlace(G, Who, Pk.Data, Pp, Pc, Pw)) { StopMove(G, S); G.NotePartial(TEXT("AI package"), TEXT("partial: a Guard package's in-cell / object place is not resolved (as in Travel); the guard stays")); return; } }   // fix (review M2)
    const float TargetDist = Pk.Data.Target1.Num() ? float(Pk.Data.Target1[0].CountOrDistance) : 0.f;
    const bool bAtPost = bLoc ? WithinPackagePlace(G, Who, Pk.Data) : (Pk.Data.Target1.Num() ? TargetDist : 30.f) > FVector::Dist(S.Pos, G.Ref(Target).Pos);
    if (Gd.State != 0 && ((!S.bPathAsk && !bAtPost) || (S.Walk && S.Walk->bStuck))) StartPackagePathing(G, Who, Pk, Gd.State);
    if (Gd.State == 0) { StartPackagePathing(G, Who, Pk, Gd.State); Gd.Warnings = 0; Gd.Timer = 0.f; return; }
    if (Gd.State != 1 || !bAtPost) return;                                           // state 2: U_Guard
    if (bLoc) { if (PackageLocRadius(G, S, Pk.Data) > 0) { WanderStep(G, Who, Pk, nullptr, -1.f, Dt); return; } }
    else if (TargetDist > 0.f) { const FVector At = G.Ref(Target).Pos; WanderStep(G, Who, Pk, &At, TargetDist, Dt); return; }
    const int64 Post = bLoc ? LocationRef(S, Pk.Data) : 0;
    if (Post && !S.bPathAsk && !S.bTurning && S.SitSleepState == 0 && G.Ref(Post).Base == 0x34 && FMath::Abs(WrapPi(G.Ref(Post).Rot.Z) - WrapPi(S.Rot.Z)) > 0.01745329238474369) RequestRotate(G, S, G.Ref(Post).Rot.Z, true);   // std::abs 0x00408840; fix (review M1): both headings in the one range
}
// ---- sandbox: the steps of the picked thing
// port: 0x0092a9b0 TryUseFurniture part: not a furniture -> no; in another furniture: seated -> get up, wait; then the walk to its free marker and the sit-down
//   (HighProcess::ProcessActivate 0x008e9640, the steps Travel uses: FurnitureApproach) until the actor is in the wanted state (4 seated on a chair, 9 asleep in a bed);
//   the walk failed -> the furniture is let go, the package step moves on, no. Left out: the sleeper's face animation.
bool TryUseFurniture(UNvGame& G, int64 Who, int64 Furniture, float Dt)
{
    FNvRefState& S = G.Ref(Who); const FNvRefState& F = G.Ref(Furniture);
    if (!Furniture || F.BaseSig != TEXT("FURN")) return false;
    if (S.FurnitureRef != Furniture && S.SitSleepState != 0) { if (S.SitSleepState == 4 || S.SitSleepState == 9) BeginStandUp(G, Who); return true; }
    const FFurn* Fu = Furn(G, F.Base);
    if (!Fu) return false;
    if (S.SitSleepState != ((Fu->Mask & 0x40000000u) ? 4 : 9))                        // src: 0x0092a9b0: the wanted state by TESFurniture::GetCanSitOn 0x005093f0
    {
        S.bPathAsk = false;                                                           // this walk takes the place of the one the sandbox asked for
        const int32 Result = FurnitureApproach(G, Who, Furniture, false, Dt);
        if (Result == -1) { Advance(G, S, 1); return true; }                         // src: 0x008e9640: no free marker -> SetProcessTarget(+1)
        if (Result == -2) { G.NotePartial(TEXT("AI package"), TEXT("partial: no entry idle for the picked furniture marker; the sandbox actor picks again")); return false; }
    }
    else S.bAnimDone = true;                                                          // src: 0x0092a9b0: in the wanted state -> SetAnimationComplete(true) (review L1)
    if (S.Walk && S.Walk->bStuck) { S.MoveMarker = -1; StopMove(G, S); Advance(G, S, 1); return false; }   // MiddleHighProcess_DidPathingFail
    return true;
}
// port: 0x00901c70 HighProcess vfn_868 (use idle marker) part: the marker becomes the process target; the walk failed -> stop, the package goes back one step; while
//   walking: nothing; farther than 10 units over the ground or 100 in height -> walk to it (radius 10); standing: turn to the marker's heading when off by more than 0.1
//   (double 0x0101ffa0); then, when no idle of the marker is set or the last one is done: the next idle of its list in order (IDLF bit 0) or a random one, and it plays
//   (StartIdleAnimation). Left out: U_Sandbox (idle timer, run / walk by distance), the head-track reset, the paralyzed test.
void SbIdleMarker(UNvGame& G, int64 Who, FNvSandbox& Sb, int64 Target, bool bPathing)
{
    FNvRefState& S = G.Ref(Who); const FNvRefState& T = G.Ref(Target);
    const FIdleMarkerData* M = IdleMarkerData(G, T.Base);
    S.PackageTarget = Target;
    if (S.Walk && S.Walk->bStuck) { StopMove(G, S); Advance(G, S, -1); return; }
    if (bPathing) return;
    const FVector Off = T.Pos - S.Pos;
    if (Off.SizeSquared2D() > 10.0 * 10.0 || FMath::Abs(Off.Z) > 100.0) { AskWalk(S, T.Pos, T.Cell, T.World, 10.f); return; }
    if (S.SitSleepState == 0)
    {
        if (S.bTurning) return;                                                       // the turn asked for below is running
        double Side = 0;
        if (FMath::Abs(AngleDelta(S.Rot.Z, T.Rot.Z, Side)) > 0.10000000149011612) { RequestRotate(G, S, T.Rot.Z, true); return; }
    }
    if (!M) return;
    const TArray<int64> List = AvailableIdles(G, *M, Who, Target);
    if (List.Num() > 0 && (!Sb.IdleForm || !S.CurrentIdle || S.CurrentIdle == S.FurnitureBaseIdle || NvIdleFinished(S)))
    {
        if (M->Flags & 1) S.PackageIdleIndex = (S.PackageIdleIndex == -1 || S.PackageIdleIndex + 1 >= List.Num()) ? 0 : S.PackageIdleIndex + 1;
        else S.PackageIdleIndex = FMath::RandHelper(List.Num());
        Sb.IdleForm = List[S.PackageIdleIndex];
        NvStartIdleAnimation(G, Who, Sb.IdleForm);
    }
}
// port: 0x00929fc0 (index name Proc9::UpdatePackageState; the process' sandbox update) part. Each update:
//   the picked reference is farther than radius + 150 (float 0x010231d0) from the place -> it is dropped; or the actor stands outside the place; or it walks to a goal
//   farther than that from the place -> walk back to the place (radius: the package's, at least 25, GetPackageDefaultFloat 0x006e25d0), state 1.
//   state 0: the place is set up (InitializeLocation). state 1: a seated actor gets up; when its idle is over -> 2. state 2: the picked thing has begun (sit states 1..4
//   for sit and eat, 6..9 for sleep, at once for wander, an idle set and no walk for an idle marker) -> 3. states 2 and 3: "pick again?" -> the place may move on, the
//   process' package values are reset (0x008da8b0: the idle form), a new pick, state 1. Then the picked thing's step runs: 0 / 1 TryUseFurniture, 2 eat, 3 wander, 4 idle
//   marker, 5 talk; no reference for a thing that needs one, a failed step, or a route that stops short (PathingSolution::IsIncomplete 0x006b05d0) -> the reference is
//   dropped, a new pick, state 1. Every sandbox walk is a walk (move flags 0x101).
//   Left out: talk (U_SandboxTalk: never picked), the mover's look-at reset 0x009de230.
void SandboxStep(UNvGame& G, int64 Who, const FPackageData& Pk, float Dt)
{
    FNvRefState& S = G.Ref(Who);
    if (!S.Sandbox.IsSet()) S.Sandbox.Emplace();                                      // the package's data (constructor 0x009f3900)
    FNvSandbox& Sb = S.Sandbox.GetValue();
    const bool bPathing = S.bPathAsk || (S.MoveMarker >= 0 && S.SitSleepState == 0);     // Actor IsPathing 0x008b3bd0; the asked walk itself ran in MoverFrame (RunProcedure)
    const float Radius = float(PackageLocRadius(G, S, Pk.Data));
    const bool bWithin = SbWithinLocation(G, Who, Pk, Sb, Radius);
    const float Reach = Radius + 150.f;
    bool bGoBack = false;
    if (Sb.Location && Sb.Target)
    {
        const FNvRefState& L = G.Ref(Sb.Location); const FNvRefState& T = G.Ref(Sb.Target);
        bGoBack = !SbSameSpace(L.Cell, L.World, T.Cell, T.World) || FVector::Dist(L.Pos, T.Pos) > Reach;
        if (bGoBack) SbDropTarget(G, Who, Pk, Sb);
    }
    else if (!bPathing) bGoBack = !bWithin;
    else if (Sb.Location && S.Walk)                                                   // the game also needs radius >= float 0x01012060: 0.0 in the exe, always true
    {
        const FNvRefState& L = G.Ref(Sb.Location);
        if (SbSameSpace(L.Cell, L.World, S.Walk->GoalCell, S.Walk->GoalWorld)) bGoBack = FVector::DistSquared(L.Pos, S.Walk->Goal) > double(Reach) * Reach;
    }
    if (bGoBack)
    {
        const float WalkRadius = FMath::Max(Radius, 25.f);                            // src: float 0x0119e4bc (25.0)
        FVector Pos; int64 Cell = 0, World = 0;
        if (Sb.Location) { const FNvRefState& L = G.Ref(Sb.Location); AskWalk(S, L.Pos, L.Cell, L.World, WalkRadius); }
        else if (PackagePlace(G, Who, Pk.Data, Pos, Cell, World)) AskWalk(S, Pos, Cell, World, WalkRadius);
        Sb.State = 1;
        return;
    }
    if (Sb.State == 0) { Sb.State = 1; SbInitLocation(G, Who, Pk, Sb); }
    if (Sb.State == 1)
    {
        if (S.SitSleepState == 9 || S.SitSleepState == 4) BeginStandUp(G, Who);
        else if (SbIdleOver(S, Sb)) Sb.State = 2;
        return;
    }
    if (Sb.State == 2) switch (Sb.Procedure)
    {
    case 0: case 2: if (S.SitSleepState >= 1 && S.SitSleepState <= 4) Sb.State = 3; break;
    case 1: if (S.SitSleepState >= 6 && S.SitSleepState <= 9) Sb.State = 3; break;
    case 3: Sb.State = 3; break;
    case 4: if (!bPathing && Sb.IdleForm) Sb.State = 3; break;
    default: break;
    }
    if (SbShouldPick(G, Who, Pk, Sb))
    {
        if (SbLocationDue(G, Sb))
        {
            const FNvRefState& L = G.Ref(Sb.Location);
            AskWalk(S, L.Pos, L.Cell, L.World, FMath::Max(Radius, 25.f));
        }
        Sb.IdleForm = 0;                                                              // ResetCurrentPackage 0x008da8b0: the idle form (its MiddleHighProcess part 0x00915400 sets the process target and more to 0: setters not all read)
        S.EatItem = 0; S.bAnimDone = false;                                            // 0x00915400 too: the eat item and the "done" flag
        S.MoveMarker = -1;                                                            // the walk to the last pick's furniture marker ends with the pick (the game's mover holds one path request; ours is kept per marker)
        SbSelect(G, Who, Pk, Sb); Sb.State = 1;
    }
    bool bOk = !(Sb.Target == 0 && Sb.Procedure != 2 && Sb.Procedure != 3);        // SandBoxActorPackageData_IsTargetNeededForProcedure 0x0092a980: all but eat and wander
    if (bOk) switch (Sb.Procedure)
    {
    case 0: case 1: bOk = TryUseFurniture(G, Who, Sb.Target, Dt); break;
    case 2: EatStep(G, Who, Pk, Sb.Location, Dt); break;                              // process vtable +0x7bc (actor, the place +0x10)
    case 3: WanderStep(G, Who, Pk, nullptr, -1.f, Dt); break;                         // process vtable +0x84c (actor, 0, -1.0: float 0x01012054)
    case 4: SbIdleMarker(G, Who, Sb, Sb.Target, bPathing); break;
    case 5: break;                                                                    // talk: U_SandboxTalk
    default: bOk = false; break;
    }
    bool bShort = false;
    if (S.Walk && S.Walk->Path.bFound) for (const NvNav::FLeg& Leg : S.Walk->Path.Legs) bShort |= Leg.bIncomplete;
    if (!bOk || bShort) { S.MoveMarker = -1; SbDropTarget(G, Who, Pk, Sb); Sb.State = 1; }
}
void RunProcedure(UNvGame& G, int64 Who, float Dt)
{
    FNvRefState& S = G.Ref(Who);
    if (S.Talk && Who != NvPlayerRef)
    {   // the talk package (type 28): its list 10
        const TArray<int32>& List = ProcList(10);
        S.PackageStep = FMath::Clamp(S.PackageStep, 0, List.Num() - 1);
        const int32 Code = List[S.PackageStep];
        if (Code == 0) { if (const auto* From = Package(G, S.Talk->From)) Travel(G, Who, *From, Dt); }
        else if (Code == 49) DialogueStep(G, Who, Dt);
        else if (Code == 13) TalkWaitStep(G, Who);
        else if (Code == 12) TalkStep12(G, Who);
        else { StopMove(G, S); S.bPackageDone = true; }                         // 54: the 0x400 event names the talk package (no form: no block matches); its end events: none copied
        return;
    }
    const auto* P = Package(G, S.CurrentPackage);
    if (!P || Who == NvPlayerRef) { StopMove(G, S); return; }                       // the player's own packages (script idles) never walk it: 008e7c70 skips the move mode for the player
    const int32 Index = ProcIndex(G, P->Data, S.LinkedRef);
    const TArray<int32>& List = ProcList(Index);
    if (List.IsEmpty()) { StopMove(G, S); G.NotePartial(TEXT("AI package"), TEXT("partial: a Find / Follow / Escort package with no target (or a target with no value) has no procedure list (0x006777b0); the actor stays")); return; }
    S.PackageStep = FMath::Clamp(S.PackageStep, 0, List.Num() - 1);                 // src: 009119b0 clamps the state to the list
    const int32 Code = List[S.PackageStep];
    if (Code == 0) Travel(G, Who, *P, Dt);
    else if (Code == 49) DialogueStep(G, Who, Dt);
    else if (Code == 44) PatrolStep(G, Who, *P, Dt);
    else if (Code == 42) { MoverFrame(G, Who, Dt); SandboxStep(G, Who, *P, Dt); }
    else if (Code == 1) { MoverFrame(G, Who, Dt); WanderStep(G, Who, *P, nullptr, -1.f, Dt); }
    else if (Code == 47) { MoverFrame(G, Who, Dt); GuardStep(G, Who, *P, Dt); }
    else if (Code == 4) SleepStep(G, Who, *P, Dt);
    else if (Code == 5) EatStep(G, Who, *P, 0, Dt);
    else if (Code == 3) AcquireStep(G, Who, *P, Dt);
    else if (Code == 2) ProcessActivateActor(G, Who, P->Data, true, Dt);           // HighProcess::Update case 2: ProcessActivate(actor, 1)
    else if (Code == 6) { MoverFrame(G, Who, Dt); FollowStep(G, Who, *P, Dt); }
    else if (Code == 7) { MoverFrame(G, Who, Dt); EscortStep(G, Who, *P, Dt); }
    else if (Code == 17) EscortSelectTarget(G, Who, *P);
    else if (Code == 14) ActivateActorStep(G, Who, *P, Dt);
    else if (Code == 13) WaitStep(G, Who, *P);
    else if (Code == 54)
    {
        StopMove(G, S);
        if (!S.bPackageDone)
        {   // src: LowProcess::SetProcessTarget 009119b0: step code 54 -> event flag 0x400 on the actor's script (OnPackageDone) and OnPackageEnd 00903d10 (the package's own end script / idle / topic)
            S.bPackageDone = true;
            G.RunBlock(Who, NvScr::BlockOnPackageDone, S.CurrentPackage, true);
            Event(G, Who, S.CurrentPackage, P->Data.OnEnd); Trace(G, Who, TEXT("done"));
        }
    }
    else { StopMove(G, S); G.NotePartial(TEXT("AI package"), *FString::Printf(TEXT("partial: procedure %d is not built (U_PackageScope); the actor stays"), Code)); }
}

// ================================================================ package re-pick: evaluate, reset, the 20 s re-check
// The PKDT general flags these read (TESPackage +0x1c): 2 TESPackage_GetMustReachLocation 0x008b1ff0, 4 GetMustComplete 0x0067efd0, 0x200 TESPackage_GetPCContinue 0x008840f0,
// 0x400 IsMustReachLocation 0x00670f90, 0x800 IsMustComplete 0x00674d40, 0x4000 UsesPackageAnimation 0x00674dd0 (also set at run time: SetFlag4000 0x00674e00), 0x8000 IsFlag10000Set 0x00674e40.
uint32 Flags(UNvGame& G, int64 Id) { const auto* P = Package(G, Id); return P ? (P->Data.GeneralFlags | (G.PackageFlag4000.Contains(Id) ? 0x4000u : 0u)) : 0u; }
int32 StepCode(UNvGame& G, const FNvRefState& S)   // DAT_011a3ff0[procedure type][package state]
{
    const TArray<int32>& L = CurrentList(G, S); return L.IsEmpty() ? -1 : L[FMath::Clamp(S.PackageStep, 0, L.Num() - 1)];
}
// The current package's flags; a talk package has its dialogue package's (CopyAllFlags 0x0067a1b0) and 0x800 (Actor_PutCreatedPackage 0x0087eac0, abArg3: SetFlag800 0x00674d70).
uint32 CurFlags(UNvGame& G, const FNvRefState& S) { return S.Talk ? (Flags(G, S.Talk->From) | 0x800u) : Flags(G, S.CurrentPackage); }
bool HasPackage(const FNvRefState& S) { return S.CurrentPackage || S.Talk; }
bool SitAllowsPick(const FNvRefState& S) { return S.SitSleepState == 0 || S.SitSleepState == 4 || S.SitSleepState == 9; }   // SIT_SLEEP_STATE: 0 normal, 4 is sitting, 9 is sleeping
void OnChangeEvents(UNvGame& G, int64 Who, int64 Id) { if (const auto* P = Package(G, Id)) Event(G, Who, Id, P->Data.OnChange); }   // HighProcessPackageHooks::RunPackageStart 0x00903bf0 (HighProcess vtable +0x59c)
// port: 0x00903a80 HighProcess::OnPackageChanged part: the begin script, idle and topic; with no begin idle, when the last special idle is done (Animation_SpecialIdleDonePlaying
//   0x004985f0: no idle, or ours finished; the queued slot +0x128: none kept here), the default idle restart StartIdleAnimation(actor, 0, AUTO, false, force, true) (exe call list).
//   Left out: the walk/run flag refresh (SetWalkRunFlagDirty 0x00884f80), the process byte it sets (+m_kSecondUnshownMember, not read); the "idle played" flag (SetIdleAnimationPlayed)
//   is not read by the re-check (that reads SetPlayedState).
void OnBeginEvents(UNvGame& G, int64 Who, int64 Id)
{
    const auto* P = Package(G, Id); if (!P) return;
    Event(G, Who, Id, P->Data.OnBegin);
    const FNvRefState& S = G.Ref(Who);
    if (!P->Data.OnBegin.Idle && (!S.CurrentIdle || NvIdleFinished(S))) NvStartIdleAnimation(G, Who, 0);
}

// port: 0x0067e780 PackageList::GetPackageForActor part: the actor base's list in order, the first whose conditions pass; nothing passes -> the current package stays.
//   When it picks another package: the old one gets event 0x800 (OnPackageChange) and its change events (process vtable +0x59c), the new one event 0x200 (OnPackageStart).
//   Left out: the run-once list (U_PackagePick); calendar schedules (only unrestricted ones are taken, U_PackageScope);
//   the follower hand-over of a Follow package (type 1); the debug log.
int64 PickFromList(UNvGame& G, int64 Who)
{
    FNvRefState& S = G.Ref(Who); const int64 Cur = S.CurrentPackage;   // a talk package (no form) counts as 0 here: none of its events are form events
    FNvRecord R; NvForms::FActor A; FString E;
    if (!G.Reader->ReadRecord(S.Base, R, E) || !NvForms::NvReadActor(*G.Reader, R, A, E)) return Cur;
    for (int64 Id : A.Packages)
    {
        const auto* P = Package(G, Id); if (!P) continue;
        const uint32 F = Flags(G, Id);
        // port: 0x006737a0 TESPackage_IsReadyToRun full (TESPackage vtable slot 78 = IsPackageValidForActor): travel (6) / type 13 to "near linked ref" (location type 6) with no
        //   linked ref -> not valid; sandbox (12) whose location is the linked ref (type flag 0x40: SandboxGetLocationIsLinkedRef 0x00673890) or type 6, with no linked ref -> not valid.
        const int32 LocType = P->Data.Location1.Num() ? P->Data.Location1[0].Type : -1;
        const bool bValid = (P->Data.PackageType == 6 || P->Data.PackageType == 13) ? !(LocType == 6 && !S.LinkedRef)
                          : P->Data.PackageType == 12 ? !(((P->Data.TypeFlags & 0x40) || LocType == 6) && !S.LinkedRef) : true;
        // 0x400 (once per day): picked unless the actor's run-once list holds it (HasRunOncePackage 0x0041d8c0, extra 0x1b = FNvRefState::RunOnce)
        if (!((bValid && (F & 0x8000) == 0 && (F & 0x400) == 0) || ((F & 0x400) && !S.RunOnce.Contains(Id)))) continue;
        if (P->Data.HasSchedule && (P->Data.Schedule.Month!=-1 || P->Data.Schedule.DayOfWeek!=-1 || P->Data.Schedule.Time!=-1 || P->Data.Schedule.Duration!=0)) continue;
        if (!Conditions(G, P->Record, Who, P->Data.Target1.Num() && P->Data.Target1[0].Type == 0 ? P->Data.Target1[0].Value : 0)) continue;
        if (Cur && Cur != Id) { G.RunBlock(Who, NvScr::BlockOnPackageChange, Cur, true); OnChangeEvents(G, Who, Cur); }
        if (Id != Cur) G.RunBlock(Who, NvScr::BlockOnPackageStart, Id, true);
        return Id;
    }
    return Cur;
}
// BaseProcess::SetCurrentPackageAndTarget 0x008d08b0 + HighProcess::ResetCurrentPackage 0x008da8b0: the package and a fresh procedure state (no events).
void SetCurrent(UNvGame& G, int64 Who, int64 Next)
{
    FNvRefState& S = G.Ref(Who);
    S.CurrentPackage = Next; S.Talk.Reset(); FreshState(G, S);
    if (!S.ScriptPackages.Contains(Next)) S.ScriptPackages.Reset();   // our record of "the current package came from AddScriptPackage"
    G.Changed(Who, ENvRefChange::Package); Trace(G, Who, TEXT("set"));
}
// port: 0x00907700 LowProcess::SelectNextPackage part: pick (GetPackageForActor); the same package -> false; else set it with a fresh state, clear the look-at target (none kept here).
//   Left out: the relocation when the package has no location / a type 2 location, the combat controller's package target, EvaluateActorPackage 0x00907840 (target / location lookups; its attack check).
bool SelectNext(UNvGame& G, int64 Who)
{
    const int64 Pick = PickFromList(G, Who);
    if (Pick == G.Ref(Who).CurrentPackage) return false;                   // with a talk package current: nothing picked (0) keeps it
    SetCurrent(G, Who, Pick);
    return true;
}
// port: 0x0090a1a0 LowProcess::CheckForNewPackage part: the change rules of the current package (must complete 4: only when its procedure is on step 54; must reach 2: when
//   step 54; else always), then the pick; PC-continue 0x200 keeps the old package while the player is in the actor's cell; on a change the begin events (OnPackageChanged, vtable +0x598).
//   Left out: the schedule-duration branch (calendar schedules off, U_PackageScope); IsMovementComplete (process flag 0x02, its setter not read); the must-reach radius test
//   (IsActorWithinPackageRadius 0x006768d0, step 54 only here); vfn_28c (must-reach done hour); flag 0x800's StopPackage; door lock / unlock scans; the package target; relocation.
bool CheckForNewPackage(UNvGame& G, int64 Who, bool bForce)
{
    FNvRefState& S = G.Ref(Who);
    int64 Previous = S.CurrentPackage;
    if (!bForce && (S.bDead || S.bInCombat)) return false;
    bool bChanged = false;
    if (!HasPackage(S))
    {
        bChanged = true;
        SelectNext(G, Who);
        if (!S.CurrentPackage) bChanged = false;
        Previous = S.CurrentPackage;
    }
    else
    {
        const uint32 F = CurFlags(G, S);
        if (F & 4)                                                    // GetMustComplete (schedule duration 0 here)
        {
            if (StepCode(G, S) == 54) bChanged = true; else { bChanged = false; bForce = false; }
        }
        else if ((F & 2) && !S.bInCombat)                             // TESPackage_GetMustReachLocation
        {
            if (StepCode(G, S) == 54) bChanged = true; else bForce = false;
        }
        else bChanged = true;
        if (bChanged || (bForce && !(F & 0x4000)))
        {
            if (F & 0x800) Previous = 0;                              // IsMustComplete: the old package is let go (its StopPackage: left out)
            if (!SelectNext(G, Who)) return false;
            const int64 Cur = S.CurrentPackage;
            const bool bBlocking = IsBlocking(CurrentType(G, S));            // IsPackageBlockingGreeting 0x00678610
            if (Previous && Previous != Cur && (!Cur || !bBlocking))
            {
                if ((F & 0x200) && G.Ref(NvPlayerRef).Cell == S.Cell) { SetCurrent(G, Who, Previous); return false; }
            }
            else bChanged = false;
        }
    }
    if (bChanged) OnBeginEvents(G, Who, S.CurrentPackage);
    return bChanged;
}
// port: 0x008da670 HighProcess::CanProcessActor part: only standing, seated or asleep; a package-animation / script package (0x4000) waits for its step 54; re-check when forced,
//   with no package, when the 20 s timer ran out or the whole game hour changed; then the timer is 20 again; it counts down in real seconds (g_timeGlobal) on every call.
//   Left out: the run-once package (none kept here) and the "end idle played" flag (SetPlayedState, set by OnPackageEnd 0x00903d10 with must complete: our end events do not set it),
//   RefreshActorPackage (declared in MiddleHighProcess.h, no body in the decompile).
bool CanProcessActor(UNvGame& G, int64 Who, bool bForce, float Dt)
{
    FNvRefState& S = G.Ref(Who);
    if (!SitAllowsPick(S)) return false;
    if (HasPackage(S) && (CurFlags(G, S) & 0x4000) && StepCode(G, S) != 54) return false;
    bool bChanged = false;
    const int32 Hour = int32(G.GameHour);                             // src: Calendar::GetGameTime 0x00867da0 (the GameHour global)
    if (bForce || !HasPackage(S) || S.PackageRecheck <= 0 || S.PackageRecheckHour != Hour)
    {
        bChanged = CheckForNewPackage(G, Who, bForce);
        S.PackageRecheckHour = Hour;
        S.PackageRecheck = 20.f;                                       // src: 0x008da670 m_fAnimationBlendValue = 20.0f
    }
    S.PackageRecheck -= Dt;
    return bChanged;
}
// port: 0x008a6ce0 Shell::Actor_EvaluatePackage full order, part: immediate = false only buffers it (+0x145 = 1, +0x146 = reset; the low process's last-processed time is not kept here).
//   Immediate with reset: leave combat; current = the assigned package; clear it; the quick furniture exit; process reset; the forced re-check; the old package gets 0x800 and its change
//   events when the re-check picked another; stop moving; by sit state: 0 nothing, 4 only with a package / 9 -> Refresh (vfn, not read: nothing here), other -> end the animation
//   action and free the special idle. Without reset: only standing / seated / asleep (else the flags stay and it tries again next update); stop moving; process reset; the forced re-check.
//   Left out: the door scans of flags 0x80 / 0x10, the follower removal, Actor_EndInterruptPackage 0x00881680 (no interrupt packages here), ResetProcess::ResetForActor 0x00923c60
//   (its look-at, reservations, acquire list, idle form: none kept here), the initial target count.
void EvaluateNow(UNvGame& G, int64 Who, bool bReset, float Dt)
{
    FNvRefState& S = G.Ref(Who);
    if (S.bDead) return;
    S.bInCombat = false;
    if (bReset)
    {
        const int64 Current = S.CurrentPackage;                       // Actor_GetCurrentEditorPackage 0x008814b0
        if (HasPackage(S)) SetCurrent(G, Who, 0);                     // process ClearPackage
        NvLeaveFurniture(G, Who);                                     // Actor_GetOutofFurnitureQuick 0x0088d640
        CanProcessActor(G, Who, true, Dt);                            // process vtable +0x24 (HighProcess 0x008da670) with force
        if (Current && S.CurrentPackage != Current) { G.RunBlock(Who, NvScr::BlockOnPackageChange, Current, true); OnChangeEvents(G, Who, Current); }
        StopMove(G, S);                                               // Actor_EndMovement 0x0087faa0
        if (S.SitSleepState != 0 && S.SitSleepState != 4 && S.SitSleepState != 9) { S.CurrentIdle = 0; S.IdleClip.Reset(); ++S.IdleSerial; G.Changed(Who, ENvRefChange::Anim); }   // Animation_ClearGroup(20) + SpecialIdleFree
    }
    else
    {
        if (!SitAllowsPick(S)) return;
        StopMove(G, S);                                               // Actor::StopMoving_008b3ab0
        CanProcessActor(G, Who, true, Dt);
    }
    S.bEvaluatePending = false; S.bEvaluateReset = false;
}
}

bool NvWalkTo(UNvGame& G, int64 Who, const FVector& Goal, int64 Cell, int64 World, double Arrive, bool bRun, float Dt) { return WalkTo(G, Who, Goal, Cell, World, Arrive, bRun, Dt); }
int32 NvPackageProcedures(UNvGame& G, int64 Id, TArray<int32>& Out)
{
    Out.Reset(); const auto* P = Package(G, Id); if (!P) return -1;
    const int32 Index = ProcIndex(G, P->Data, 0); Out = ProcList(Index); return Index;   // no actor: no linked reference
}
// src: Actor_GetOutofFurnitureQuick 0088d640 (the quick exit; also the end of the animated exit idle BeginStandUp: U_FurnitureExit). The actor stands at the marker it sat down from.
void NvLeaveFurniture(UNvGame& G, int64 Who)
{
    FNvRefState& S = G.Ref(Who);
    if (!S.FurnitureRef && !S.SitSleepState) return;
    S.FurnitureRef = 0; S.SitSleepState = 0; S.FurnitureMarker = -1; S.FurnitureNumber = 0; S.FurnitureBaseIdle = 0;
    S.CurrentIdle = 0; S.IdleClip.Reset(); ++S.IdleSerial; S.Misc.Remove(TEXT("SeatIdleView"));
    G.Changed(Who, ENvRefChange::Anim); Trace(G, Who, TEXT("furniture-leave"));
}
// port: 0x005095b0 TESFurniture_Activate part: closest free marker from the activator, then the walk-in SitOrSleep 0x009213e0 (not the quick placer). Left out: the sleep-marker menu branch, ClearSitHeadingDelta, GoToLocation's own steps (not followed).
// src: HighProcess::ProcessActivate 008e9640 (TESObjectREFR_GetClosestFreeMarker 005686b0 from the actor's position). The walk to the marker is skipped for an activation: the actor is put on the marker.
bool NvUseFurniture(UNvGame& G, int64 Who, int64 Furniture)
{
    FNvRefState& S = G.Ref(Who);
    if (S.FurnitureRef == Furniture) return true;
    if (S.FurnitureRef) NvLeaveFurniture(G, Who);
    const int32 M = ClosestFreeMarker(G, Who, Furniture);
    return M >= 0 && EnterFurniture(G, Who, Furniture, M);
}

int32 NvGetSitting(const FNvRefState& S)
{
    // src: Script_GetSittingConditionFunction 0059dd90 switch fallthrough.
    switch(S.SitSleepState) { case 1:return 1; case 2:case 3:return 2; case 4:return 3; case 5:return 4; default:return 0; }
}
float NvIdleKeyTime(const FNvRefState& S)
{
    if (!S.IdleClip || S.IdleClip->Seqs.IsEmpty()) return 0;
    const auto& Q=S.IdleClip->Seqs[0]; float T=Q.Start+S.IdleElapsed*Q.Freq;
    // src: TESIdleForm::GetRandomValue 005ff770 / Animation::SpecialIdlePlay_0 00498290 passes loop count; Animation_Update case2 repeats action1..action2.
    float Start=Q.Start, End=Q.Stop;
    for (const auto& K:Q.Keys) { if(K.Text.Equals(TEXT("StartLoop"),ESearchCase::IgnoreCase)) Start=K.Time; if(K.Text.Equals(TEXT("EndLoop"),ESearchCase::IgnoreCase)) End=K.Time; }
    if (End>Start && T>End && S.IdleLoops) { const int32 Repeats=FMath::FloorToInt((T-Start)/(End-Start)); T -= (End-Start)*(S.IdleLoops<0 ? Repeats : FMath::Min(Repeats,S.IdleLoops)); }
    if (Q.Cycle == 0 && !S.IdleLoops) return NifLoopTime(S.IdleElapsed,Q.Freq,0,Q.Start,Q.Stop,Q.Cycle);
    return FMath::Clamp(T,Q.Start,Q.Stop);
}
// TESPackage +0x34 = the package's idle animations (BGSIdleCollection): the getter 0x005f36f0 (shared code) is what MiddleHighProcess_PickPackageIdles 0x00929960 reads
//   (exe call list); non-null when the record has idle animations.
// port: 0x00920fd0 MiddleHighProcess_ShouldDisableCharController full: the actor's furniture marker number (FurnitureMark::QNumber 0x005094b0) is a sit marker
//   (IsFurnitureSitMarker 0x00509510: 10..20 or 26) or a sleep marker (IsFurnitureSleepMarker 0x005094f0: < 10) and the furniture's 3D has collision objects.
bool NvSeatDisablesController(UNvGame& G, int64 Who)
{
    const FNvRefState& A = G.Ref(Who); if (!A.FurnitureRef) return false;
    const FFurn* Fu = Furn(G, G.Ref(A.FurnitureRef).Base); if (!Fu) return false;
    const uint32 N = uint32(A.FurnitureNumber);
    return ((N >= 10 && N <= 20) || N == 26 || N < 10) && Fu->bCollision;
}
bool NvPackageHasIdles(UNvGame& G, int64 PackageId) { const auto* P = Package(G, PackageId); return P && P->Data.IdleAnims.Num() > 0; }
bool NvCurrentAIProcedure(UNvGame& G, int64 Who, double& Out) { return CurrentAIProcedure(G, Who, Out); }
bool NvIdleFinished(const FNvRefState& S)
{
    if (!S.IdleClip || S.IdleClip->Seqs.IsEmpty()) return true;
    const auto& Q=S.IdleClip->Seqs[0];
    return S.IdleLoops>=0 && Q.Cycle==2 && NvIdleKeyTime(S)>=Q.Stop;
}
bool NvStartIdle(UNvGame& G,int64 Who,int64 Idle);
// The gates HighProcess::StartIdleAnimation puts in front of a speaker / listener idle and a package's start / end idle (the game sends those through it:
// Actor_SpeakSoundFunction 0x008a20d0 process vfn_44, RunPackageStart 0x00903bf0, OnPackageEnd 0x00903d10). A script's PlayIdle has its own rules (Script_PlayIdleFunction 0x005cb2d0).
// port: 0x008dab40 HighProcess::StartIdleAnimation part: sit state 0 / 4 / 9 only; the current package's "no idles" flag (TESPackage_GetNoIdlesFlag 0x008dade0: general flags & 0x01000000);
//   an idle already playing is not started again (IsSpecialIdlePlaying(idle) = HasIdleForm 0x00498d30: the same idle in a playing slot, done or not; a queued slot only when not done).
//   No idle given (only OnPackageChanged's forced call here): the idle tree's pick for the process target (IdleAnimationManager::FindIdleFormForObject 0x00600950 = FindIdle) when
//   no special idle is working (Animation_SpecialIdleWorking 0x00498f80: ours not finished) and the anim action is -1 (GetAnimAction 0x008a7570: no anim actions here).
//   Left out: VATS (player), restrained / paralyzed / knocked; the gate "done playing or an idle or the player or forced" (every caller here gives an idle or forces).
//   The idle's own conditions: NvStartIdle.
bool NvStartIdleAnimation(UNvGame& G,int64 Who,int64 Idle)
{
    const auto& S=G.Ref(Who);
    if (S.SitSleepState!=0 && S.SitSleepState!=4 && S.SitSleepState!=9) return false;
    if (S.CurrentPackage) if (const auto* P=Package(G,S.CurrentPackage)) if (P->Data.GeneralFlags & 0x01000000) return false;
    // no idle given: the AUTO pick when Animation_SpecialIdleDonePlaying 0x004985f0 (exe call list of 0x008dab40) says no special idle plays.
    //   fix: a seated actor's furniture idle is our special idle, but in the game it is the movement group 1 (DynamicIdle: Actor_PickAnimations 0x00895110, special
    //   actions 4 / 5 / 9 / 10) and does not hold the special-idle slot: it does not block the pick (Doc's talk idles SitChairTalkD / A while seated, real-game log)
    if (!Idle) { if (!SpecialIdleDone(S)) return false; Idle=FindIdle(G,Who,S.PackageTarget,0); if (!Idle) return false; Trace(G,Who,TEXT("default-idle")); }
    if (Idle && !InFormArray(G,Who,Idle)) { Trace(G,Who,TEXT("idle-not-in-form-array")); return false; }   // HasIdleInFormArray 0x008b2010 (call at 0x008dace3, exe bytes): the idle is dropped
    // port: 0x00498d30 Animation HasIdleForm part (IsSpecialIdlePlaying(idle), exe call list of 0x008dab40): the idle in a playing slot (LocalOutput[0] / [1]) counts as playing with
    //   no "done" test (only the two queued slots test their flag != 1); our playing slot is CurrentIdle. Left out: the queued slots (none kept), the VATS branch.
    //   A done idle stays in its slot until another special idle replaces it: DoneIdle (the seated idle shows again over it here, see NvTickPackages). So Doc's
    //   VCG01DocGiveMirror (stage 30 PlayIdle) is not played again by the next line's speaker idle (INFO 00104BF8 SNAM = the same idle).
    if (Idle && (S.CurrentIdle==Idle || S.DoneIdle==Idle)) { Trace(G,Who,TEXT("idle-already-playing")); return false; }
    return NvStartIdle(G,Who,Idle);
}
bool NvStartIdle(UNvGame& G,int64 Who,int64 Idle)
{
    const auto* I=Idles(G).Find(Idle);
    if (!I || !Conditions(G,I->Record,Who,G.Ref(Who).FurnitureRef)) return false;
    const FString Path=I->Data.Models[0].Path;
    if (!Path.EndsWith(TEXT(".kf"),ESearchCase::IgnoreCase)) return false;
    const auto Kf=NvLoadKf(*G.Reader,TEXT("meshes/")+Path);
    if (!Kf || Kf->Seqs.IsEmpty()) return false;
    auto& S=G.Ref(Who); if(Idle!=S.FurnitureBaseIdle) S.DoneIdle=0;   // a new special idle takes the slot of the done one
    S.CurrentIdle=Idle; S.IdleClip=Kf; S.IdleElapsed=0; ++S.IdleSerial; S.bIdleDoneOnce=false;
    const int32 Min=I->Data.LoopMin, Max=I->Data.LoopMax;
    S.IdleLoops=(!Min || !Max)?0:(Min==255?-1:(Max<=Min?Max-1:FMath::RandRange(Min,Max)-1)); // src: TESIdleForm::GetRandomValue 005ff770.
    G.Changed(Who,ENvRefChange::Anim); Trace(G,Who,TEXT("idle")); return true;
}
void NvEvaluateActorPackage(UNvGame& G,int64 Who,bool bInitializeLocation)
{
    auto& S=G.Ref(Who); if (!G.Reader || !S.bLoaded || S.bDead || (S.BaseSig!=TEXT("NPC_") && Who!=NvPlayerRef)) return;
    if (S.ScriptPackages.Num()) { SetPackage(G,Who,S.ScriptPackages.Last(),false); return; }
    if (Who==NvPlayerRef) { SetPackage(G,Who,0,false); return; }
    FNvRecord R; NvForms::FActor A; FString E;
    if (!G.Reader->ReadRecord(S.Base,R,E) || !NvForms::NvReadActor(*G.Reader,R,A,E)) return;
    for (int64 Id:A.Packages)
    {
        const auto* P=Package(G,Id); if(!P) continue;
        // Only the unrestricted schedules used here are implemented; no invented calendar/schedule answers.
        if (P->Data.HasSchedule && (P->Data.Schedule.Month!=-1 || P->Data.Schedule.DayOfWeek!=-1 || P->Data.Schedule.Time!=-1 || P->Data.Schedule.Duration!=0)) continue;
        if (Conditions(G,P->Record,Who,P->Data.Target1.Num()&&P->Data.Target1[0].Type==0?P->Data.Target1[0].Value:0)) { SetPackage(G,Who,Id,bInitializeLocation); return; }
    }
    SetPackage(G,Who,0,false);
}
// port: 0x008a6ce0 Shell::Actor_EvaluatePackage part: immediate = false: the actor's +0x145 (buffered) and +0x146 (reset) bytes; the work runs in its next update (NvTickPackages).
//   Left out: BaseProcess_SetLastTimeProcessed(game hour - 1) (low-process timing; every loaded actor is updated each frame here).
void NvBufferEvaluatePackage(UNvGame& G,int64 Who,bool bReset)
{
    FNvRefState& S=G.Ref(Who); if (S.bDead) return;
    S.bEvaluatePending=true; S.bEvaluateReset=bReset;
}
void NvSetScriptPackage(UNvGame& G,int64 Who,int64 Id)
{
    // src: Cmd_AddScriptPackage 005cc4f0 replaces current package, not a stack to resume; RemoveScriptPackage 005cc7c0 reevaluates and frees special idle.
    auto& S=G.Ref(Who); S.ScriptPackages.Reset(); if(Id) { S.ScriptPackages.Add(Id); G.PackageFlag4000.Add(Id); }   // as AddScriptPackage: SetFlag4000 0x00674e00 (held until its step 54)
    NvEvaluateActorPackage(G,Who,false); G.Changed(Who,ENvRefChange::Package);
}
// port: 0x005cc4f0 Cmd_AddScriptPackage_Execute part: the old package gets event 0x800 (OnPackageChange) and its change events (process vtable +0x59c = 0x00903bf0); package state 0;
//   the new one gets event 0x200 (OnPackageStart) and its begin events (+0x598 = 0x00903a80); its start location = where the actor stands; SetFlag4000 on the package; it becomes the
//   current package (ApplyPackage). Adding the package it already runs plays its change idle (stage 7 of VCG01).
//   Left out: ResetState when FUN_009336c0 (neither read), the procedure list from the linked ref (type -1), the process-list move, the player's SetAIControlledPackage(true).
// match: Saved\real-game\NvProbe.log stage 7: only SpecialIdle_NVCG01PlayerBedsit (the change idle) starts. The begin idle (SitUp, still playing) is not started again:
//   StartIdleAnimation 0x008dab40 starts no idle that IsSpecialIdlePlaying(idle) says is already playing.
void NvAddScriptPackage(UNvGame& G,int64 Who,int64 Id)
{
    FNvRefState& S=G.Ref(Who); const auto* P=Package(G,Id); if(!P || !S.bLoaded) return;
    const int64 Old=S.CurrentPackage;
    const bool bBeginPlaying=P->Data.OnBegin.Idle && S.CurrentIdle==P->Data.OnBegin.Idle;
    if(Old) { G.RunBlock(Who,NvScr::BlockOnPackageChange,Old,true); OnChangeEvents(G,Who,Old); }
    S.PackageStep=0;
    G.RunBlock(Who,NvScr::BlockOnPackageStart,Id,true);
    NvForms::FPackage::FEvent Begin=P->Data.OnBegin; if(bBeginPlaying) Begin.Idle=0;
    Event(G,Who,Id,Begin);
    G.PackageFlag4000.Add(Id);
    S.ScriptPackages.Reset(); S.ScriptPackages.Add(Id);
    SetCurrent(G,Who,Id);                                             // SetPackageStartLocation (the actor's position) is in SetCurrent
}
// port: 0x005cc7c0 Cmd_RemoveScriptPackage_Execute part: the current package gets event 0x400 (OnPackageDone / OnPackageEnd), the process drops it (BaseProcess::StopPackage 0x008d03a0)
//   and re-checks with force (vtable +0x24 = 0x008da670); the player: its special idle is freed (1st and 3rd person).
//   Left out: actor vfn +0x434 (false) (not read); a flag 0x800 package's package-override branch; the player's SetAIControlledPackage(false).
void NvRemoveScriptPackage(UNvGame& G,int64 Who)
{
    FNvRefState& S=G.Ref(Who);
    if(const int64 Cur=S.CurrentPackage)
    {
        G.RunBlock(Who,NvScr::BlockOnPackageDone,Cur,true);
        SetCurrent(G,Who,0);
        CanProcessActor(G,Who,true,0.f);
    }
    if(Who==NvPlayerRef) { S.CurrentIdle=0; S.IdleClip.Reset(); ++S.IdleSerial; G.Changed(Who,ENvRefChange::Anim); }   // Animation_SpecialIdleFree(true, false), both views
}
// port: 0x00607990 TESNPC::Activate part (the target is the player, the activator an NPC): the activator's saved package of type 15 gets step 4 (ExtraDataList SetPackageOverride
//   (pkg, 4, ...)) and the end events (the target's process OnPackageEnd 0x00903d10); a player in combat: nothing; the activator's package blocks greetings (or is type 0 / 9):
//   the player, not seated, turns toward it (0x008bb520); the talk menu not open (menu mode 0x3f1): CanStartConversation (player process +0x3fc) or false; the activator's step + 1
//   (its package has no schedule); the menu opens with the activator as speaker (OpenDialogueMenu(4, ...) -> Interface_QueueMenuCreate 0x00709470 -> 0x00761a20).
//   Left out: see U_DialoguePackage; the menu topic of the talk package (0 for every dialogue package started here: a topic is noted, not passed).
bool NvActorActivatesPlayer(UNvGame& G, int64 Target, int64 By)
{
    FNvRefState& T = G.Ref(Target); FNvRefState& A = G.Ref(By);
    if (T.bDead || !A.bLoaded || A.bDead) return false;
    if (A.SavedPackage) if (const auto* SP = Package(G, A.SavedPackage)) if (SP->Data.PackageType == 15)
    {
        A.SavedStep = 4; A.SavedTarget = 0;                                        // its target: the player's talking-actor extra (not kept: none)
        Event(G, By, A.SavedPackage, SP->Data.OnEnd);
    }
    if (T.bInCombat) return true;
    const int32 Type = CurrentType(G, A);
    if (!(IsBlocking(Type) || Type == 0 || Type == 9)) return true;              // the activator's other packages (item hand-over, step changes): not ported
    if (!T.SitSleepState) RequestRotateTo(G, T, A.Pos);
    if (NvActiveConversation(G)) return true;
    if (!CanStartConversation(G)) return false;
    if (A.Talk && A.Talk->Topic && !A.bInCombat) G.NotePartial(TEXT("AI package"), TEXT("partial: a talk package's own topic is not passed to the talk menu (U_DialoguePackage)"));
    Advance(G, A, 1);
    extern bool NvStartConversation(UNvGame& Game, int64 SpeakerRef);              // NvDialogue.cpp (the menu's Create)
    NvStartConversation(G, By);
    return true;
}
void NvEndDialogue(UNvGame& G, int64 Who) { EndDialogue(G, Who); }
void NvEndInterruptPackage(UNvGame& G, int64 Who, bool bNotRunOnceDialogue) { EndInterruptPackage(G, Who, bNotRunOnceDialogue); }
void NvAdvancePackage(UNvGame& G, int64 Who, int32 Steps) { Advance(G, G.Ref(Who), Steps); }
void NvRecheckPackage(UNvGame& G, int64 Who, bool bForce) { CanProcessActor(G, Who, bForce, 0.f); }
bool NvHasTalkPackageWithPlayer(UNvGame& G, int64 Who) { const FNvRefState& S = G.Ref(Who); return S.Talk && S.PackageTarget == NvPlayerRef; }   // type 28 and Actor_GetCurrentTarget (vtable +0x2c8) = the player
// port: 0x00494390 Animation::GetMovement part + UpdateAccumRoot (animation.cpp:6008, the root's frame travel kept at Animation +0x1c) + the movers' use of it
//   (ActorMover::SetCurrentFrameMoveModeAndDelta 0x009ddc00, PlayerMover::Update 0x009e9e50) part: a special idle whose sequence moves its accumulation root (the "Bip01"
//   track; "Bip01 NonAccum" carries the rest of the pose) moves the actor by that root's travel of this frame, turned by the actor's facing (GetMovement with rotate).
//   Left out: the root's turn (the facing part of the accumulation), the 4x speed limit (only while moving with a move group), the scale division (sit states 3/5/8/10),
//   removeZ, the Havok character controller (collision): the actor is moved as is.
static FNvUnproven U_ForceMoveMode(TEXT("AI"), TEXT("an NPC moved by its animation's root travel (ActorMover movement data)"),
    TEXT("searched: index, decompile (src, include, build/units.json): ActorMover::SetCurrentFrameMoveModeAndDelta 0x009ddc00 takes the animation's travel only when m_bHasMovementData, which only ForceMoveMode 0x009de060 sets; no caller of it is named in the decompile, so NPC root travel is off here outside the sit-down / stand-up idles (U_SitTravel)"));
static FNvUnproven U_SitTravel(TEXT("AI"), TEXT("an NPC moved by the travel of its sit-down / stand-up idle"),
    TEXT("todo: 0x0092f260 MobileObject_Move part: built: sit states 2/3/5/7/8/10 add the idle's travel turned by the heading, no collision. Not found: the call that hands a sitting NPC's GetMovement 0x00494390 to Move (vtable +0x250); ActorMover 0x009ddc00 gives none then (Update_009dc120 skips the path handler). Taken from Actor_UpdateAnimationMovement 0x008885e0 (states 3, 5, 8, 10 fix the travel's z by scale) and SitOrSleep 0x009213e0 (no seat position at state 4). Also not found by name: the reader of post-anim action SIT_SLEEP (4) that calls SitOrSleep"));
static FNvUnproven U_BedWalkIn(TEXT("AI"), TEXT("walking to a bed marker and lying down"),
    TEXT("todo: 0x009213e0 MiddleHighProcess_SitOrSleep part: the bed states are ported 2026-11-21 (a marker number under 10, IsFurnitureSleepMarker 0x005094f0: 6 -> 7 -> 9, waking 10); left out: state 8 (waiting for the sleep animation) is not kept apart from 7, the sleeper's face animation, the bed idle started when the actor has no package"));
void ApplyRootTravel(UNvGame& G, FNvRefState& S, float PrevKey)
{
    // port: 0x009ddc00 ActorMover::SetCurrentFrameMoveModeAndDelta part: an NPC takes the animation's travel (GetMovement) only with m_bHasMovementData (ForceMoveMode
    //   0x009de060, U_ForceMoveMode); otherwise only the path handler's pathing delta moves it, so a standing or seated NPC is moved only by its path.
    // port: 0x0092f260 MobileObject_Move part: sit state != 0 -> the frame's travel, turned by the heading, is added to the position with no collision (MoveImmobile, pos +=
    //   MakeZRotation(heading) x delta, SetLocationOnReference). The player's delta: PlayerMover::Update 0x009e9e50 (GetMovementDelta -> Move). An NPC's: only while its
    //   sit-down / stand-up idle plays (src: Actor_UpdateAnimationMovement 0x008885e0 sit states 3, 5, 8, 10; ours 2 = the game's 2 + 3; U_SitTravel).
    //   Left out: the in-air test (support normal zero -> the controller path). (Was: the player's travel held in sit states 1..4.)
    const int32 Sit = S.SitSleepState;
    if (S.Id != NvPlayerRef && Sit != 2 && Sit != 3 && Sit != 5 && Sit != 7 && Sit != 8 && Sit != 10) return;
    if (!S.IdleClip || S.IdleClip->Seqs.IsEmpty()) return;
    const FKfSeq& Q = S.IdleClip->Seqs[0];
    int32 Root = -1;
    for (int32 I = 0; I < Q.Tracks.Num(); ++I) if (Q.Tracks[I].bTransform && Q.Tracks[I].Node.Equals(Q.AccumRoot, ESearchCase::IgnoreCase)) { Root = I; break; }
    const float Now = NvIdleKeyTime(S);
    if (Root < 0 || Now <= PrevKey) return;                                          // no root track; a loop wrap starts a new accumulation
    FVector3f P0, P1; FQuat4f R0, R1; float S0, S1; uint8 M0 = 0, M1 = 0;
    Q.Sample(Root, PrevKey, P0, R0, S0, M0); Q.Sample(Root, Now, P1, R1, S1, M1);
    if (!(M0 & 1) || !(M1 & 1)) return;
    const FVector D(P1 - P0); const double H = S.Rot.Z;                              // model +Y = the facing (sin z, cos z), model +X = (cos z, -sin z)
    S.Pos += FVector(D.X * FMath::Cos(H) + D.Y * FMath::Sin(H), -D.X * FMath::Sin(H) + D.Y * FMath::Cos(H), D.Z);
    G.Changed(S.Id, ENvRefChange::Moved);
}
void NvBeginStandUp(UNvGame& G, int64 Who) { BeginStandUp(G, Who); }
// measurement (seated facing): the actor's heading and the yaw (2 atan2(qz, qw), raw kf quaternion, game frame) of the accumulation root and its NonAccum node
//   at the first and last key of the playing idle, the two chair clips and the skeleton's rest pose. Read by the Packages check (section 3).
FString NvFacingReport(UNvGame& G, int64 Who, int64 Chair)
{
    const FNvRefState& S = G.Ref(Who);
    const FNvRefState& Fu = G.Ref(S.FurnitureRef);
    FString R = FString::Printf(TEXT("  facing: furniture %08X z %.3f, marker index %d number %d, sit state %d, at %s heading %.3f rad\n"), uint32(S.FurnitureRef), Fu.Rot.Z, S.FurnitureMarker, S.FurnitureNumber, S.SitSleepState, *S.Pos.ToString(), S.Rot.Z);
    if (const FNvRefState& C = G.Ref(Chair); const FFurn* N = Furn(G, C.Base))
        for (const FNif::FMarker& M : N->Markers)
        {   // EnterFurniture's seat for each marker (marker + GetMarkerOffset turned by the marker heading; heading + HeadingDelta)
            double Dx = 0, Dy = 0, Dh = 0;
            G.Script.GameSetting(FString::Printf(TEXT("fFurnitureMarker%02dDeltaX"), M.Number), Dx); G.Script.GameSetting(FString::Printf(TEXT("fFurnitureMarker%02dDeltaY"), M.Number), Dy);
            G.Script.GameSetting(FString::Printf(TEXT("fFurnitureMarker%02dHeadingDelta"), M.Number), Dh);
            const double H = double(M.Heading) + C.Rot.Z;
            const FVector Seat = MarkerPos(C, M) + FVector(Dx * FMath::Cos(H) + Dy * FMath::Sin(H), -Dx * FMath::Sin(H) + Dy * FMath::Cos(H), 0);
            R += FString::Printf(TEXT("  facing: chair %08X at %s z %.3f marker %d local %s heading %.3f -> seat %s heading %.3f\n"), uint32(Chair), *C.Pos.ToString(), C.Rot.Z, M.Number, *FVector(M.At).ToString(), M.Heading, *Seat.ToString(), H + Dh);
        }
    auto Yaw = [](const FQuat4f& Q) { return 2.f * FMath::Atan2(Q.Z, Q.W); };
    auto Clip = [&](const TCHAR* What, const FKf* Kf)
    {
        if (!Kf || Kf->Seqs.IsEmpty()) { R += FString::Printf(TEXT("  facing: %s missing\n"), What); return; }
        const FKfSeq& Q = Kf->Seqs[0];
        for (int32 T = 0; T < Q.Tracks.Num(); ++T)
        {
            const FKfTrack& K = Q.Tracks[T];
            if (!K.bTransform || !(K.Node.Equals(Q.AccumRoot, ESearchCase::IgnoreCase) || K.Node.Equals(Q.AccumRoot + TEXT(" NonAccum"), ESearchCase::IgnoreCase))) continue;
            FVector3f A = FVector3f::ZeroVector, B = FVector3f::ZeroVector; FQuat4f Ra = FQuat4f::Identity, Rb = FQuat4f::Identity; float Sa = 1, Sb = 1; uint8 Ma = 0, Mb = 0;
            Q.Sample(T, Q.Start, A, Ra, Sa, Ma); Q.Sample(T, Q.Stop, B, Rb, Sb, Mb);
            R += FString::Printf(TEXT("  facing: %s '%s' node '%s' mask %u/%u yaw start %.3f end %.3f; pos start %s end %s\n"), What, *Q.Name, *K.Node, Ma, Mb, Yaw(Ra), Yaw(Rb), *A.ToString(), *B.ToString());
        }
    };
    Clip(TEXT("playing"), S.IdleClip.Get());
    Clip(TEXT("Chair_ForwardEnter"), NvLoadKf(*G.Reader, TEXT("meshes/characters/_male/IdleAnims/Chair_ForwardEnter.kf")).Get());
    Clip(TEXT("DynamicIdle_ChairSit"), NvLoadKf(*G.Reader, TEXT("meshes/characters/_male/IdleAnims/DynamicIdle_ChairSit.kf")).Get());
    const auto Sk = NvLoadSkeleton(*G.Reader, TEXT("meshes/characters/_male/skeleton.nif"));
    for (const TCHAR* Bone : { TEXT("Bip01"), TEXT("Bip01 NonAccum"), TEXT("Bip01 Pelvis") })
        if (const int32 B = Sk->BoneOf(Bone); B >= 0) R += FString::Printf(TEXT("  facing: skeleton rest '%s' yaw %.3f q %s\n"), Bone, Yaw(Sk->Bones[B].Q), *Sk->Bones[B].Q.ToString());
    return R;
}
// ---------------------------------------------------------------- head tracking a frame
static int32 GHeadTrackPicks = 0;   // DAT_011df674: head-track target picks this frame; Main_OnIdle 0x0086e650 sets it to 0 each frame
static FNvUnproven U_HeadTrackPick(TEXT("Packages"), TEXT("head tracking: picking a new default target and turning the body to it"),
    TEXT("todo: 0x008a3ed0 SelectingActor::SelectTarget (package type 6 / 9 target, else the best GetDetectionFactor 0x008a46c0 over CanInteractWith 0x008a4810: needs line of sight and detection); "
         "0x008a40e0 Actor_ShouldRotateToTrack (Actor_Process sets actor +0x15d from it) gates the body turn (Actor_RequestRotate when off by more than iActorTurnDegree / iActorKeepTurnDegree while moving)"));
// port: 0x008a3100 Actor_HandleHeadTracking part. Run by Actor_UpdateAnimationMovement 0x008885e0 when the actor is not unconscious / dead / dying / knocked out
//   and not asleep (sit state 9, Actor_IsSleeping 0x00579670). Steps: the player has none; a running package with flag 0x100000 (0x0067a690) eases the look IK out and stops;
//   both timers count down; the update stops when this frame's picks are past iUpdateActorsPerFrame:HeadTracking or the player is past fAIMaxHeadTrackDistanceFromPC; a target
//   with no 3D left clears all slots (+0x660); when the update timer runs out (new time random fUpdateDelaySecondsMin..Max:HeadTracking) and no slot 1-5 is set and the hold
//   clock is out, a new default target is picked (U_HeadTrackPick: left out, the default target stays); then the look IK is aimed at the target's head when it is not the
//   actor, not a door (form type 0x1c = ENUM_FORM_ID_DOOR_ID 28, tesobjectacti_layout.h:84) and its distance is in (fMinTrackingDist, fMaxTrackingDist] (LookIK); with no target, bDisableHeadTracking or a package flag the look
//   IK eases out. Left out: the player-detection clear of a player target (no detection), the controller LOD distance (no physics LOD here), the body turn (U_HeadTrackPick),
//   the fAIMaxSmileDistance test (its result is not used here), the action-group / long head-sequence (>= 90 s) suppress and the process test 0x0045cd60 (not read).
static void HandleHeadTracking(UNvGame& G, int64 Who, float Dt)
{
    FNvRefState& S = G.Ref(Who);
    if (Who == NvPlayerRef || S.SitSleepState == 9) return;
    const auto EaseOut = [&S] { if (S.bLookIK && !S.bLookIKEaseOut) S.bLookIKEaseOut = true; };   // 0x00888a50 (+0xb3) and !+0xb2 -> 0x008a3bf0(true)
    const int64 Running = S.Talk ? S.Talk->From : S.CurrentPackage;
    if (Running && (Flags(G, Running) & 0x100000)) { EaseOut(); return; }
    S.HeadTrackUpdate -= Dt; S.HeadTrackClock -= Dt;
    if (GHeadTrackPicks > int32(NvIniNumber(TEXT("HeadTracking"), TEXT("iUpdateActorsPerFrame"), 1))) return;   // src: exe initializer 0x011df848 iUpdateActorsPerFrame:HeadTracking (push 1)
    if (FVector::Dist(G.Player().Pos, S.Pos) > GameSettingOr(G, TEXT("fAIMaxHeadTrackDistanceFromPC"), 2000.0)) return;   // src: exe initializer 0x011cd2f4 fAIMaxHeadTrackDistanceFromPC (default 2000.0, exe data 0x01013970)
    int64 Target = NvHeadTrackTarget(S);
    if (Target && !G.Ref(Target).bLoaded) { for (int32 i = 0; i < 6; ++i) { S.HeadTrack[i] = 0; S.bHeadTrack[i] = false; } Target = 0; }   // ResetTargetReferences 0x00901310
    S.HeadTrackNewTarget -= Dt;
    if (S.HeadTrackUpdate <= 0)
    {
        ++GHeadTrackPicks;
        // src: exe initializers 0x011df810 fUpdateDelaySecondsMin:HeadTracking (fld1 = 1.0) / 0x011df828 fUpdateDelaySecondsMax:HeadTracking (1.5, exe data 0x01016088); RandomFloat 0x00476b70
        S.HeadTrackUpdate = FMath::FRandRange(float(NvIniNumber(TEXT("HeadTracking"), TEXT("fUpdateDelaySecondsMin"), 1.0)), float(NvIniNumber(TEXT("HeadTracking"), TEXT("fUpdateDelaySecondsMax"), 1.5)));
        if (HeadTrackNeedRefresh(S) && S.HeadTrackNewTarget < 0) S.HeadTrackNewTarget = 0;   // the pick itself: U_HeadTrackPick
    }
    const bool bSuppress = NvIniNumber(TEXT("HeadTracking"), TEXT("bDisableHeadTracking"), 0) != 0;   // src: exe initializer 0x011df6d0 bDisableHeadTracking:HeadTracking (push 0)
    if (!bSuppress && Target && Target != Who && G.Ref(Target).BaseSig != TEXT("DOOR"))
    {
        const double D = FVector::Dist(S.Pos, G.Ref(Target).Pos);
        // src: exe initializers 0x01267d08 fMaxTrackingDist:LookIK (1500.0, exe data 0x010223ec) / 0x01267d14 fMinTrackingDist:LookIK (12.0, exe data 0x01018f7c)
        if (D <= NvIniNumber(TEXT("LookIK"), TEXT("fMaxTrackingDist"), 1500.0) && D > NvIniNumber(TEXT("LookIK"), TEXT("fMinTrackingDist"), 12.0))
        { S.bLookIKEaseOut = false; S.bLookIK = true; S.LookIKTarget = Target; }
    }
    else EaseOut();
}
// port: 0x0086e650 Main_OnIdle part (which updates run in menu mode): the process lists (packages, procedures, the mover) run only out of menu mode (or with a full
//   fader: not fed); a talk is menu mode (the dialogue menu is on the menu stack), but the animation pass Main_OnIdle_UpdateAnimationsAndEffects 0x0086fc60 also runs
//   while Interface_InDialog 0x007050d0 (DAT_011dea2c) is true: bAnimOnly = only head tracking and the playing idle's clock. Not followed: the NPC caller of
//   Actor_UpdateAnimationMovement 0x008885e0 (vtable +0x4c8), here taken with the animation pass by its name.
void NvTickPackages(UNvGame& G,float Dt,bool bAnimOnly)
{
    GHeadTrackPicks=0;   // Main_OnIdle 0x0086e650: DAT_011df674 = 0 each frame
    if(!bAnimOnly) G.AiSeconds+=Dt;   // the clock of the sandbox time stamps
    TArray<int64> Actors=G.GetActiveRefs().Array(); Actors.AddUnique(NvPlayerRef);
    for(int64 Who:Actors)
    {
        auto& S=G.Ref(Who); if(!S.bLoaded || S.bDead || S.bDisabled || S.BaseSig!=TEXT("NPC_")) continue;
        HandleHeadTracking(G,Who,Dt);   // Actor_UpdateAnimationMovement 0x008885e0 (vtable +0x4c8): live, not asleep
        if(bAnimOnly) { const float K0=NvIdleKeyTime(S); S.IdleElapsed+=Dt; ApplyRootTravel(G,S,K0); continue; }
        if(!S.bPackageInitialized) { S.bPackageInitialized=true; NvEvaluateActorPackage(G,Who,true); S.PackageRecheck=20.f; S.PackageRecheckHour=int32(G.GameHour); } // src: HighProcess::CanProcessActor 008da670 reevaluation interval20; the start is taken as a re-check just done (timer 20, this hour): the process constructor values are not read.
        // port: 0x0041d7b0 RemoveRunOnceItems full (called by Actor_Process 0x00886360 with the day of the month): an entry of another day goes, and so does one whose
        //   package's schedule hour + duration is 21 or more.
        if (S.RunOnce.Num()) { const uint8 Day = GameDayByte(G); for (auto It = S.RunOnce.CreateIterator(); It; ++It) { const auto* Rp = Package(G, It.Key()); if (It.Value() != Day || (Rp && Rp->Data.HasSchedule && int32(Rp->Data.Schedule.Time) + int32(Rp->Data.Schedule.Duration) >= 0x15)) It.RemoveCurrent(); } }
        // port: 0x00886360 UpdateActor::Actor_Process part: the buffered evaluation (Actor_GetBufferedPackageEvaluation 0x0087d770 = +0x145) runs with its reset byte (+0x146), then the process
        //   update re-checks the package (vtable +0x24 = HighProcess::CanProcessActor 0x008da670, not forced). Left out: everything else Actor_Process does.
        if(S.bTurning && !S.Walk && S.SitSleepState==0) UpdateRotation(G,S,Dt);                                 // src: ActorMover::Update_009dc120: GetSitSleepState (BaseProcess +0x4BC) != 0 skips the path handler. Actor_Process: the mover (Actor_UpdateActorMover) runs before the evaluation; a turn in place with no walk (RequestRotate) = NoPathUpdate state 6
        if(S.bEvaluatePending) EvaluateNow(G,Who,S.bEvaluateReset,Dt);
        if(S.SitSleepState==5 || S.SitSleepState==10) { const float K0=NvIdleKeyTime(S); S.IdleElapsed+=Dt; ApplyRootTravel(G,S,K0); if(!S.CurrentIdle || NvIdleFinished(S)) { if(S.FurnitureRef && S.FurnitureNumber<=20) { S.Rot.Z+=PI; G.Changed(Who,ENvRefChange::Moved); } NvLeaveFurniture(G,Who); } continue; }   // port: 0x00921e80 ProcessGetUp part (case 5, finished): marker number <= 20 -> heading + pi   // getting up (BeginStandUp): only the exit idle runs
        CanProcessActor(G,Who,false,Dt);
        RunProcedure(G,Who,Dt);
        { const float K0=NvIdleKeyTime(S); S.IdleElapsed+=Dt; ApplyRootTravel(G,S,K0); }
        // fix: UE side: the game's player has two Animations, 1st and 3rd person (PlayerMover::Update 0x009e9e50 takes the one of the view, PlayerCharacter_Is3rdPerson
        //   0x004eaf60 = +0x64a), and the idle tree's IsPC1stPerson 0x005a3d00 conditions give each view its own seated idle (1stP_ChairDynamicIdle / DynamicIdle_ChairSit).
        //   One body here: the seated idle is picked again (the same pick as EnterFurniture, sit state 1) when the view changes. Needed because the sit-down pick runs under
        //   the temp third person of TESFurniture_Activate 0x005095b0 (ForceTemp3rdPerson), which UpdateTemp3rdPerson 0x009503d0 ends once seated.
        if(Who==NvPlayerRef && S.SitSleepState==4 && S.FurnitureRef)
        {
            const float* View=S.Misc.Find(TEXT("FirstPerson")); const float Now=View ? *View : 1.f;
            float& Last=S.Misc.FindOrAdd(TEXT("SeatIdleView"),-1.f);
            if(Last!=Now)
            {
                Last=Now; S.SitSleepState=1; const int64 Pick=FindIdle(G,Who,S.FurnitureRef,0); S.SitSleepState=4;
                if(Pick && Pick!=S.FurnitureBaseIdle) { const bool bPlaying=S.CurrentIdle==S.FurnitureBaseIdle; S.FurnitureBaseIdle=Pick; if(bPlaying) NvStartIdle(G,Who,Pick); Trace(G,Who,TEXT("furniture-idle-view")); }
            }
        }
        const int64 IdleBefore=S.CurrentIdle;
        if(S.CurrentIdle && NvIdleFinished(S))
        {
            S.bIdleDoneOnce=true;
            if(S.SitSleepState==2 || S.SitSleepState==7)
            {
                // port: 0x009213e0 MiddleHighProcess_SitOrSleep part (case 3, SpecialIdleDonePlaying): marker number > 20 -> the furniture is left (state 0) and the package moves on
                //   (SetProcessTarget 1; left out: its procedure 44 test); else AdvanceMovement 0x00931d30 (GetFurnitureHeading 0x005099c0), state 4. No position is set: the travel did it.
                if(S.FurnitureNumber>20) { NvLeaveFurniture(G,Who); if(Who!=NvPlayerRef && S.CurrentPackage) NextStep(G,S); }
                else { S.Rot.Z+=FurnitureHeadingDelta(G,S.FurnitureNumber); S.SitSleepState=S.SitSleepState==7 ? 9 : 4; NvStartIdle(G,Who,S.FurnitureBaseIdle); G.Changed(Who,ENvRefChange::Moved); Trace(G,Who,TEXT("furniture-seated")); }   // 0x009213e0 case 3 / 8: a bed -> state 9
            }
            // fix: the game keeps two playing special-idle slots (Animation LocalOutput[0] / [1], HasIdleForm 0x00498d30): a seated actor's furniture idle (e.g. Doc's
            //   DynamicIdle_ChairSit, real-game log) keeps playing under a script / talk idle and shows again when that one is done. One idle slot is kept here, so the
            //   furniture idle is started again when another special idle ends while seated (was: the last frame stayed: Doc stuck leaning after WhoaThere).
            else if(S.SitSleepState==4 && S.FurnitureBaseIdle && S.CurrentIdle!=S.FurnitureBaseIdle) { const int64 Done=S.CurrentIdle; NvStartIdle(G,Who,S.FurnitureBaseIdle); S.DoneIdle=Done; Trace(G,Who,TEXT("furniture-idle-again")); }
            else if(const auto* P=Package(G,S.CurrentPackage))
            {
                // src: MiddleHighProcess_PickPackageIdles 00929960: sequence order; skip package OnBegin idle in collection.
                const auto& List=P->Data.IdleAnims;
                if((P->Data.IdleFlags&1) && List.Num())
                {
                    for(int32 Try=0;Try<List.Num();++Try) { S.PackageIdleIndex=(S.PackageIdleIndex+1)%List.Num(); const int64 Next=List[S.PackageIdleIndex]; if(Next!=P->Data.OnBegin.Idle && NvStartIdle(G,Who,Next)) break; }
                }
            }
            (void)IdleBefore;   // a done special idle keeps its last pose until another replaces it (real-game log: the player's PlayerBedsit holds for a minute)
        }
    }
}

// ================================================================ the Packages check
// 1. every PACK record: its type, its procedure list; 2. an NPC is given every travel-first package with a reference location and must end at the place
// (seated when the place is a chair); 3. the player activates every furniture reference of the game files and must end seated in it, then stands up.
static bool CheckPackages(UNvGameReader& Reader, const FString&, FString& Report)
{
    const double T0 = FPlatformTime::Seconds();
    TStrongObjectPtr<UGameInstance> GI(NewObject<UGameInstance>()); TStrongObjectPtr<UNvGame> GP(NewObject<UNvGame>(GI.Get())); UNvGame& G = *GP; G.Reader = &Reader;
    FString Error, R = TEXT("NEW VEGAS PACKAGES CHECK\nNPC movement from packages and furniture use, on the game's own records. Nothing here was seen on screen.\n\n");
    if (!G.StartNewGame(Error)) { Report = R + Error; return false; }
    bool bOk = true;
    auto Line = [&](bool bPass, const FString& What) { R += FString::Printf(TEXT("  [%s] %s\n"), bPass ? TEXT("ok") : TEXT("FAIL"), *What); bOk &= bPass; };
    static const TCHAR* const TypeName[] = { TEXT("Find"), TEXT("Follow"), TEXT("Escort"), TEXT("Eat"), TEXT("Sleep"), TEXT("Wander"), TEXT("Travel"), TEXT("Accompany"), TEXT("UseItemAt"), TEXT("Ambush"),
        TEXT("FleeNotCombat"), TEXT("CastMagic"), TEXT("Sandbox"), TEXT("Patrol"), TEXT("Guard"), TEXT("Dialogue"), TEXT("UseWeapon") };   // src: include/PTYPE.h
    auto Name = [&](int32 T) { return T >= 0 && T < 17 ? FString(TypeName[T]) : FString::Printf(TEXT("type %d"), T); };

    // ---- 1. census
    struct FRow { int32 N = 0, Index = 0; FString List; int32 TravelFirst = 0, LocRef = 0, LocOther = 0, NoLoc = 0; };
    TMap<int32, FRow> Rows; TArray<int64> Walk; TMap<int32, TMap<int32, int32>> ByRule;   // ByRule: Find / Follow / Escort: list index -> packages (the rule 0x006777b0 picks by the target)
    const TArray<int64> Packs = Reader.ListRecords(TEXT("PACK"));
    for (int64 Id : Packs)
    {
        const auto* P = Package(G, Id); if (!P) continue;
        TArray<int32> Steps; const int32 Index = NvPackageProcedures(G, Id, Steps);
        FRow& Row = Rows.FindOrAdd(P->Data.PackageType); ++Row.N; Row.Index = Index;
        if (P->Data.PackageType <= 2) ++ByRule.FindOrAdd(P->Data.PackageType).FindOrAdd(Index);
        Row.List.Reset(); for (int32 S : Steps) Row.List += FString::Printf(TEXT("%d "), S);
        if (Steps.Num() && Steps[0] == 0)
        {
            ++Row.TravelFirst;
            if (P->Data.Location1.IsEmpty()) ++Row.NoLoc;
            else if (P->Data.Location1[0].Type == 0) { ++Row.LocRef; Walk.Add(Id); }
            else ++Row.LocOther;
        }
    }
    R += FString::Printf(TEXT("== 1. Census: %d PACK records ==\n  type            count  list  steps (0 travel, 54 done)        travel first: reference place / other place / no place\n"), Packs.Num());
    Rows.KeySort([](int32 A, int32 B) { return A < B; });
    for (const TPair<int32, FRow>& K : Rows)
        R += FString::Printf(TEXT("  %-14s %6d  %4s  %-32s %5d / %5d / %5d\n"), *Name(K.Key), K.Value.N, K.Key <= 2 ? TEXT("rule") : *FString::FromInt(K.Value.Index), K.Key <= 2 ? TEXT("(by the target: next lines)") : *K.Value.List, K.Value.LocRef, K.Value.LocOther, K.Value.NoLoc);
    Line(Walk.Num() > 0, FString::Printf(TEXT("%d packages start with the travel step and name a reference as their place"), Walk.Num()));
    {   // Find / Follow / Escort: the list the rule 0x006777b0 gives each package (no actor here: a "linked reference" target counts as no reference)
        int32 RuleNone = 0, RuleAll = 0;
        for (const TPair<int32, TMap<int32, int32>>& K : ByRule)
        {
            FString Text; TArray<int32> Keys; K.Value.GetKeys(Keys); Keys.Sort();
            for (int32 Index : Keys) { const int32 N = K.Value[Index]; RuleAll += N; if (Index < 0) RuleNone += N; FString Steps; for (int32 Step : ProcList(Index)) Steps += FString::Printf(TEXT("%d "), Step); Text += FString::Printf(TEXT("%s%d x %s"), Text.IsEmpty() ? TEXT("") : TEXT("; "), N, Index < 0 ? TEXT("no list (no target, or a target with no value)") : *FString::Printf(TEXT("list %d (%s)"), Index, *Steps.TrimEnd())); }
            R += FString::Printf(TEXT("    %-7s %s\n"), *Name(K.Key), *Text);
        }
        Line(RuleAll > 0, FString::Printf(TEXT("%d Find / Follow / Escort packages get their list from the rule; %d have no list (no target, or a target with no value)"), RuleAll, RuleNone));
    }

    // ---- 2. worked run
    R += TEXT("\n== 2. Worked run: Doc Mitchell is given each of those packages 300 units from its place ==\n");
    const int64 Doc = 0x00104C0F;
    G.SetActiveRefs(TSet<int64>{ Doc });
    const double WalkSpeed = G.Av(Doc, NvAv::SpeedMult) * 0.01 * GameNumber(G, TEXT("fMoveBaseSpeed")), RunSpeed = WalkSpeed * GameNumber(G, TEXT("fMoveRunMult"));
    R += FString::Printf(TEXT("  his speed: walk %.1f, run %.1f units / s (SpeedMult %.0f x 0.01 x fMoveBaseSpeed %.1f; run x fMoveRunMult %.1f)\n"), WalkSpeed, RunSpeed, G.Av(Doc, NvAv::SpeedMult), GameNumber(G, TEXT("fMoveBaseSpeed")), GameNumber(G, TEXT("fMoveRunMult")));
    struct FTally { int32 N = 0, Reached = 0, Seated = 0, AtMarker = 0, Missing = 0, Bad = 0, BadSpeed = 0, Ran = 0, RouteEnd = 0, Door = 0, Short = 0, Late = 0, Routed = 0; };
    TMap<int32, FTally> Tally; FString BadList; const int32 Errors0 = G.RunLog.Errors.Num();
    for (int64 Id : Walk)
    {
        const auto* P = Package(G, Id); const auto& L = P->Data.Location1[0];
        FTally& T = Tally.FindOrAdd(P->Data.PackageType); ++T.N;
        const FNvRefState Tg = G.Ref(L.Value);
        if (!Tg.bLoaded) { ++T.Missing; continue; }
        FNvRefState& S = G.Ref(Doc);
        NvSetScriptPackage(G, Doc, 0); NvLeaveFurniture(G, Doc); S.bDead = false; S.bInCombat = false; S.bDisabled = false;
        const bool bFurn = Tg.BaseSig == TEXT("FURN");
        const FVector Start = Tg.Pos + FVector(300, 0, 0);
        G.SetPos(Doc, Tg.Cell, Tg.World, Start, FVector::ZeroVector);
        NvSetScriptPackage(G, Doc, Id);
        const bool bRun = (P->Data.GeneralFlags & 0x2000) != 0; T.Ran += bRun;
        TArray<int32> Steps; NvPackageProcedures(G, Id, Steps);
        int32 Frames = 0, MoveFrames = 0; double Moved = 0; FVector Last = S.Pos; bool bSpeedOk = true;
        const double PerFrame = (bRun ? RunSpeed : WalkSpeed) / 60.0; bool bStood = false, bRouted = false; TSharedPtr<FNvWalk> LastWalk;
        for (; Frames < 60 * 120 && S.PackageStep < Steps.Num() && Steps[S.PackageStep] == 0 && !bStood; ++Frames)
        {
            NvTickPackages(G, 1.f / 60.f);
            bRouted |= S.Walk && S.Walk->Path.bFound;
            if (S.Walk) LastWalk = S.Walk;                                               // the arrival turn (RequestRotate) drops the path, as the game's mover does: keep the last one to judge the end
            const double D = FVector::Dist2D(S.Pos, Last); Last = S.Pos;                 // over the ground: on a route the height comes from the navmesh
            if (D > PerFrame * 4) continue;                                              // a teleport door on the route: not a walked step
            if (!S.MoveVel.IsZero()) { ++MoveFrames; Moved += D; const double Want = bRun ? RunSpeed : WalkSpeed; bool bOne = false; for (double M : { 1.0, 0.5, 0.2, 0.1, 0.05 }) bOne |= FMath::IsNearlyEqual(S.MoveVel.Size(), Want * M, 0.01); if (!bOne) bSpeedOk = false; }   // the speed, or x the turn slow-down of UpdateHeading 0x009e4800
            else if (!S.bTurning && S.Walk && (S.Walk->bStuck || (S.Walk->Path.bFound && S.Walk->Path.Legs.Last().bIncomplete && S.Walk->Leg == S.Walk->Path.Legs.Num() - 1 && Frames > 2))) bStood = true;   // stands at a door that did not let him through, or at the end of a route that stops short
        }
        const bool bLeft = S.PackageStep < Steps.Num() && Steps[S.PackageStep] != 0;
        bool bGood = false;
        if (bFurn)
        {
            if (S.FurnitureRef == L.Value && S.SitSleepState == 4) { ++T.Seated; bGood = bLeft; }
            else if (bLeft && FVector::Dist(S.Pos, Tg.Pos) < 400) { ++T.AtMarker; bGood = true; }                // furniture kind not built / no free marker: he stands at it and the step moved on
        }
        else
        {
            const double Radius = ArriveRadius(G, L, L.Value);   // the same rule the walk uses (0x00676390)
            const bool bIn = FVector::Dist(S.Pos, Tg.Pos) <= Radius + 0.01;
            // the end of a whole navmesh route also counts as there (the game's "pathing complete"): a place that is off the navmesh is reached at the nearest navmesh point
            const TSharedPtr<FNvWalk> W = S.Walk ? S.Walk : LastWalk;
            const bool bRouteEnd = W && W->Path.bFound && !W->bStuck && !W->Path.Legs.Last().bIncomplete && W->Leg == W->Path.Legs.Num() - 1 && FVector::Dist2D(S.Pos, W->Path.Legs.Last().Nodes.Last().Pos) <= Radius + 0.01 && FMath::Abs(S.Pos.Z - W->Path.Legs.Last().Nodes.Last().Pos.Z) < 180.0;
            bGood = bLeft && (bIn || bRouteEnd);
            if (bGood && bIn) ++T.Reached; else if (bGood) ++T.RouteEnd;
        }
        if (!bGood && !bLeft && bSpeedOk)
        {   // not there, and the step did not move on: that is right when the route itself ends before the place
            if (S.Walk && S.Walk->bStuck) { ++T.Door; bGood = true; }
            else if (S.Walk && S.Walk->Path.bFound && S.Walk->Path.Legs.Last().bIncomplete) { ++T.Short; bGood = true; }
            else if (Frames >= 60 * 120) { ++T.Late; bGood = true; }
        }
        if (bRouted) ++T.Routed;
        if (!bSpeedOk) { ++T.BadSpeed; bGood = false; }
        if (!bGood) { ++T.Bad; if (BadList.Len() < 500) BadList += FString::Printf(TEXT("%08X(%s%s step %d dist %.0f) "), uint32(Id), *Name(P->Data.PackageType), bSpeedOk ? TEXT("") : TEXT(" speed"), S.PackageStep, FVector::Dist(S.Pos, Tg.Pos)); }
    }
    NvSetScriptPackage(G, Doc, 0); NvLeaveFurniture(G, Doc);
    R += TEXT("  type            given  reached place  end of route  seated in chair  at furniture (kind not built)  at a door / route stops short / still walking  place missing  wrong  (always-run)\n");
    Tally.KeySort([](int32 A, int32 B) { return A < B; });
    int32 AllN = 0, AllBad = 0, AllSeated = 0, AllReached = 0, AllRouted = 0, AllThere = 0;
    for (const TPair<int32, FTally>& K : Tally)
    {
        R += FString::Printf(TEXT("  %-14s %6d %14d %13d %16d %30d %16d / %d / %d %21d %6d  (%d)\n"), *Name(K.Key), K.Value.N, K.Value.Reached, K.Value.RouteEnd, K.Value.Seated, K.Value.AtMarker, K.Value.Door, K.Value.Short, K.Value.Late, K.Value.Missing, K.Value.Bad, K.Value.Ran);
        AllN += K.Value.N; AllBad += K.Value.Bad; AllSeated += K.Value.Seated; AllReached += K.Value.Reached; AllRouted += K.Value.Routed; AllThere += K.Value.Reached + K.Value.RouteEnd + K.Value.Seated + K.Value.AtMarker;
    }
    Line(AllBad == 0 && AllReached > 0 && AllSeated > 0 && AllThere * 10 >= AllN * 8, FString::Printf(TEXT("%d packages: %d end at their place and the travel step moves on; the others stand where their route ends (a door that does not let him through, a route that stops short) or are still walking after 2 minutes; every walked frame is at the sourced walk / run speed (%d wrong) %s"), AllN, AllThere, AllBad, *BadList));
    R += FString::Printf(TEXT("  a navmesh route was walked for %d of them (the start, 300 units east of the place, is often inside a wall: the route then starts at the nearest navmesh point)\n"), AllRouted);
    R += FString::Printf(TEXT("  package begin / end scripts ran; script VM errors raised by them: %d (script engine coverage, not a movement fault)\n"), G.RunLog.Errors.Num() - Errors0);
    R += TEXT("  The route comes from the navmesh search (check Navmesh proves the routes); this run proves place, speed and step.\n");

    // ---- 3. the opening's own package
    R += TEXT("\n== 3. Doc Mitchell's chair package 001055BD (the opening, after stage 80) ==\n");
    {
        if (!G.StartNewGame(Error)) { Report = R + Error; return false; } G.PackageFlag4000.Reset();   // section 2 gave every package as a script package (flag 0x4000)
        G.SetActiveRefs(TSet<int64>{ Doc });
        const int64 Chair = G.FormByEditorId(TEXT("REFR"), TEXT("DocMitchellChairREF"));
        for (int32 I = 0; I < 30; ++I) NvTickPackages(G, 1.f / 60.f);                 // his first package places him
        FNvRefState& S = G.Ref(Doc);
        R += FString::Printf(TEXT("  start: package %08X furniture %08X sit state %d at %s\n"), uint32(S.CurrentPackage), uint32(S.FurnitureRef), S.SitSleepState, *S.Pos.ToString());
        {   // measurement: how far the idles' root travel moves him off the spot the furniture entry put him on (marker + GetMarkerOffset 0x00509920)
            const FVector Spot = S.Pos; FString Path; const int32 State0 = S.SitSleepState; const int64 Idle0 = S.CurrentIdle, Base0 = S.FurnitureBaseIdle;
            R += NvFacingReport(G, Doc, Chair);   // the start: the chair's markers, the clips' root yaw, Doc's heading
            for (int32 I = 0; I < 60 * 10; ++I) { NvTickPackages(G, 1.f / 60.f); if (I % 60 == 59) Path += FString::Printf(TEXT(" %ds:%d/%.1f,%.1f,%.1f h%.3f"), I / 60 + 1, S.SitSleepState, S.Pos.X - Spot.X, S.Pos.Y - Spot.Y, S.Pos.Z - Spot.Z, S.Rot.Z); }
            R += NvFacingReport(G, Doc, Chair);   // seated (DynamicIdle_ChairSit)
            const FNvRefState& Seat = G.Ref(S.FurnitureRef);   // his start chair 001059B0 (the editor id names 001055B8, the package's chair)
            const double Out = WrapPi(S.Rot.Z - Seat.Rot.Z);   // chair 001059B0: every marker + its HeadingDelta sums to the chair's own facing (facing: lines)
            Line(State0 == 4 && Idle0 && Idle0 == Base0 && FMath::Abs(Out) < 0.01, FString::Printf(TEXT("Doc is seated at once by the quick placer (0x0088d2f0: sit state %d, idle %08X = seated idle %08X, no entry idle) and faces out of chair %08X (heading %.3f, chair %.3f; real game 0.10)"), State0, uint32(Idle0), uint32(Base0), uint32(S.FurnitureRef), WrapPi(S.Rot.Z), Seat.Rot.Z));
            Line(FVector::Dist(S.Pos, Spot) < 1.0 && S.SitSleepState == 4,FString::Printf(TEXT("Doc stays on his furniture spot while he sits down and sits (ActorMover 0x009ddc00: no NPC root travel); per second, sit state / x,y,z units from the spot:%s"), *Path));
        }
        const FNvRefState Ch = G.Ref(Chair);
        NvLeaveFurniture(G, Doc); G.SetPos(Doc, Ch.Cell, Ch.World, Ch.Pos + FVector(0, -250, 0), FVector::ZeroVector);
        NvSetScriptPackage(G, Doc, 0x001055BD);
        TArray<int32> Steps; const int32 Index = NvPackageProcedures(G, 0x001055BD, Steps);
        bool bSaw = false; FVector EnterPos = FVector::ZeroVector; double EnterHead = 0;
        int32 Frames = 0, WalkFrames = 0; for (; Frames < 60 * 30 && !(S.FurnitureRef == Chair && S.SitSleepState == 4); ++Frames) { NvTickPackages(G, 1.f / 60.f); WalkFrames += !S.MoveVel.IsZero(); if (S.SitSleepState == 2 && !bSaw) { bSaw = true; EnterPos = S.Pos; EnterHead = S.Rot.Z; } }
        Line(Index == 0 && S.FurnitureRef == Chair && S.SitSleepState == 4 && WalkFrames > 30, FString::Printf(TEXT("given 250 units away he walks %.1f s, sits down and is seated in DocMitchellChairREF %08X after %.1f s (marker %d, sit state %d)"), WalkFrames / 60.0, uint32(Chair), Frames / 60.0, S.FurnitureMarker, S.SitSleepState));
        {   // walk-in: entry from the marker point + marker heading; its travel should end on the quick placer's seat for that marker (marker + GetMarkerOffset, heading + HeadingDelta)
            const FFurn* Fu = Furn(G, Ch.Base); const bool bM = Fu && Fu->Markers.IsValidIndex(S.FurnitureMarker);
            const FNif::FMarker CM = bM ? Fu->Markers[S.FurnitureMarker] : FNif::FMarker(); const FVector MP = bM ? MarkerPos(Ch, CM) : FVector::ZeroVector; const double MH = double(CM.Heading) + Ch.Rot.Z;
            double Dx = 0, Dy = 0; G.Script.GameSetting(FString::Printf(TEXT("fFurnitureMarker%02dDeltaX"), CM.Number), Dx); G.Script.GameSetting(FString::Printf(TEXT("fFurnitureMarker%02dDeltaY"), CM.Number), Dy);
            const FVector QuickSeat = MP + FVector(Dx * FMath::Cos(MH) + Dy * FMath::Sin(MH), -Dx * FMath::Sin(MH) + Dy * FMath::Cos(MH), 0); const double QuickHead = MH + FurnitureHeadingDelta(G, CM.Number);
            // EnterPos is taken after the first tick of state 2, so it already holds one frame of travel (check tolerance 2 units, not a game value)
            Line(bSaw && bM && FVector::Dist2D(EnterPos, MP) < 2.0 && FMath::Abs(WrapPi(EnterHead - MH)) < 0.01 && FVector::Dist2D(S.Pos, QuickSeat) < 8.0 && FMath::Abs(WrapPi(S.Rot.Z - QuickHead)) < 0.01,
                FString::Printf(TEXT("walk-in (SitOrSleep 0x009213e0): the entry idle starts on marker %d (number %d), %.2f units from its point after one frame, heading %.3f (marker heading %.3f), and its travel ends %.1f units from the quick placer's seat, heading %.3f (quick %.3f)"), S.FurnitureMarker, CM.Number, FVector::Dist2D(EnterPos, MP), WrapPi(EnterHead), WrapPi(MH), FVector::Dist2D(S.Pos, QuickSeat), WrapPi(S.Rot.Z), WrapPi(QuickHead)));
        }
        for (int32 I = 0; I < 5; ++I) NvTickPackages(G, 1.f / 60.f);
        Line(S.bPackageDone && Steps.Num() && Steps[FMath::Min(S.PackageStep, Steps.Num() - 1)] == 54, TEXT("the travel step moved on to 54: the package's end ran once (OnPackageDone)"));
    }

    // ---- 3b. the opening's bedside package: Doc gets up from his first chair (stage 30, VCG01DocMitchellBedsideStandingPackage 00107238)
    R += TEXT("\n== 3b. Doc Mitchell stands up for package 00107238 (stage 30): its place is a marker 43 units from his first chair ==\n");
    {
        if (!G.StartNewGame(Error)) { Report = R + Error; return false; } G.PackageFlag4000.Reset();   // section 2 gave every package as a script package (flag 0x4000)
        G.SetActiveRefs(TSet<int64>{ Doc });
        FNvRefState& S = G.Ref(Doc);
        for (int32 I = 0; I < 60 * 10 && S.SitSleepState != 4; ++I) NvTickPackages(G, 1.f / 60.f);   // his first package seats him (sit state 4)
        const int64 Seat = S.FurnitureRef; const int32 Sit0 = S.SitSleepState;
        const FNvRefState Mk = G.Ref(0x00107235);
        NvSetScriptPackage(G, Doc, 0x00107238);
        int32 Frames = 0; FString Trail;
        for (; Frames < 60 * 15; ++Frames)
        {   // measurement: per half second after the stand-up starts: sit state, position, walk speed, turn, walk object, idle
            NvTickPackages(G, 1.f / 60.f);
            if (Frames % 30 == 29) { FNvRecord IR; FString IE; Trail += FString::Printf(TEXT("\n    %.1fs sit %d pos %.1f,%.1f d%.1f h%.2f vel %.1f turn %d walk %d stuck %d pkg %08X step %d idle %s"), (Frames + 1) / 60.0, S.SitSleepState, S.Pos.X, S.Pos.Y, FVector::Dist(S.Pos, Mk.Pos), WrapPi(S.Rot.Z), S.MoveVel.Size(), S.bTurning, S.Walk.IsValid(), S.Walk.IsValid() && S.Walk->bStuck, uint32(S.CurrentPackage), S.PackageStep, S.CurrentIdle && G.Reader->ReadRecord(S.CurrentIdle, IR, IE) ? *IR.EditorId : TEXT("-")); }
            if (S.SitSleepState == 0 && FVector::Dist(S.Pos, Mk.Pos) <= 20.0 && S.MoveVel.IsZero() && !S.bTurning && Frames > 60 * 8) break;
        }
        R += TEXT("  stand-up trail:") + Trail + TEXT("\n");
        Line(Seat && Sit0 == 4 && S.SitSleepState == 0 && !S.FurnitureRef && FVector::Dist(S.Pos, Mk.Pos) <= 20.0, FString::Printf(TEXT("seated in %08X (sit state %d), he gets up and stands %.0f units from the marker %08X (base %08X, radius 20 for XMarker / XMarkerHeading: 00676390) after %.1f s"), uint32(Seat), Sit0, FVector::Dist(S.Pos, Mk.Pos), 0x00107235u, uint32(Mk.Base), Frames / 60.f));
    }

    // ---- 3c. ResetAI at stage 55 (the real stage script: "walk doc to the tester observation spot. evp doesn't seem to get him out of the chair.")
    R += TEXT("\n== 3c. Doc seated, stage 55 runs DocMitchellREF.ResetAI: he leaves the chair and takes 00104C1E (travel to 00104C0E) ==\n");
    {
        if (!G.StartNewGame(Error)) { Report = R + Error; return false; } G.PackageFlag4000.Reset();   // section 2 gave every package as a script package (flag 0x4000)
        G.SetActiveRefs(TSet<int64>{ Doc });
        FNvRefState& S = G.Ref(Doc);
        for (int32 I = 0; I < 60 * 10 && S.SitSleepState != 4; ++I) NvTickPackages(G, 1.f / 60.f);
        const int64 Seat = S.FurnitureRef, Pack0 = S.CurrentPackage;
        G.SetQuestStage(0x00104C1C, 55);
        const bool bBuffered = S.bEvaluatePending && S.bEvaluateReset && S.FurnitureRef == Seat;   // Actor_EvaluatePackage(0, 1): nothing happens until his next update
        NvTickPackages(G, 1.f / 60.f);
        const int64 Pack1 = S.CurrentPackage; const int32 Sit1 = S.SitSleepState; const int64 Seat1 = S.FurnitureRef;
        const FVector Mk = G.Ref(0x00104C0E).Pos; const double D0 = FVector::Dist(S.Pos, Mk);
        int32 Moved = 0; for (int32 I = 0; I < 60 * 3; ++I) { NvTickPackages(G, 1.f / 60.f); Moved += !S.MoveVel.IsZero(); }
        Line(Seat && Pack0 == 0x00104C1D && bBuffered && Pack1 == 0x00104C1E && Sit1 == 0 && !Seat1 && Moved > 0 && FVector::Dist(S.Pos, Mk) < D0,
            FString::Printf(TEXT("seated in %08X with %08X; ResetAI buffered (%d); next update: package %08X, sit state %d, furniture %08X; then he walks %d frames, %.0f -> %.0f units from 00104C0E"),
                uint32(Seat), uint32(Pack0), bBuffered, uint32(Pack1), Sit1, uint32(Seat1), Moved, D0, FVector::Dist(S.Pos, Mk)));
    }
    // ---- 3d. evp while he is still sitting down (sit state 2): Actor_EvaluatePackage(1, 0) returns until the sit state is 0 / 4 / 9, the request stays
    R += TEXT("\n== 3d. evp while Doc is half-way into his chair does nothing until he is seated ==\n");
    {
        if (!G.StartNewGame(Error)) { Report = R + Error; return false; } G.PackageFlag4000.Reset();   // section 2 gave every package as a script package (flag 0x4000)
        G.SetActiveRefs(TSet<int64>{ Doc });
        FNvRefState& S = G.Ref(Doc);
        for (int32 I = 0; I < 60 * 10 && S.SitSleepState != 4; ++I) NvTickPackages(G, 1.f / 60.f);
        // the start seats him with the quick placer (0x0088d2f0: no sit state 2), so he sits down again on the same chair by the walk-in (SitOrSleep 0x009213e0), his package kept
        { const int64 Seat = S.FurnitureRef; NvLeaveFurniture(G, Doc); if (Seat) NvUseFurniture(G, Doc, Seat); }
        const int32 Sit0 = S.SitSleepState; const int64 Pack0 = S.CurrentPackage;
        G.SetQuestStage(0x00104C1C, 40);                                                   // his list now picks 00107238 (GetStage VCG01 >= 40)
        NvBufferEvaluatePackage(G, Doc, false);
        NvTickPackages(G, 1.f / 60.f);
        const bool bWaited = S.CurrentPackage == Pack0 && S.bEvaluatePending;
        int32 Frames = 0; for (; Frames < 60 * 10 && S.bEvaluatePending; ++Frames) NvTickPackages(G, 1.f / 60.f);
        const int32 SitRun = S.SitSleepState; const int64 PackRun = S.CurrentPackage;
        int32 Later = 0; for (; Later < 60 * 25 && S.CurrentPackage == Pack0; ++Later) NvTickPackages(G, 1.f / 60.f);   // must complete (flag 4): the 20 s re-check takes the new package once the chair step is done
        // SitRun: 4, or 5 when the new package's travel step stands him up in the same update (Actor_Process 0x00886360: evaluation, then the process update; HighProcess 0x008e7c70 seated + elsewhere -> get up, as in 3b)
        Line(Sit0 == 2 && Pack0 == 0x00104C1D && bWaited && !S.bEvaluatePending && (SitRun == 4 || SitRun == 5) && S.CurrentPackage == 0x00107238,
            FString::Printf(TEXT("sit state %d with %08X: evp leaves the package (still pending: %d); %.1f s later, seated (%d), it runs: package %08X (must complete, step not 54 yet); the re-check %.1f s later: %08X"),
                Sit0, uint32(Pack0), bWaited, Frames / 60.0, SitRun, uint32(PackRun), Later / 60.0, uint32(S.CurrentPackage)));
    }

    // ---- 3e. the farewell talk (stage 115): Doc's dialogue package 00105BD2 (type 15, steps 0 49 13 12 54) at the exit marker 00105BCF, the player in the house.
    //      The game's steps must build the talk package, walk Doc to the player, open the talk with the farewell GREETING INFO 001057E8, and end the way the game ends it:
    //      the talk menu's close gives Doc 00105BD2 back on step 4 (54, done; TESNPC::Activate set it) and the re-check keeps it.
    R += TEXT("\n== 3e. Stage 115: Doc's farewell package 00105BD2 opens the talk with the player (INFO 001057E8) and ends done ==\n");
    {
        if (!G.StartNewGame(Error)) { Report = R + Error; return false; } G.PackageFlag4000.Reset();
        G.SetActiveRefs(TSet<int64>{ Doc });
        G.SetQuestStage(0x00104C1C, 115);
        G.Script.Quest(0x00104C1C).Objectives.FindOrAdd(40) |= 3;                  // the check jumps to 115: VCG01 objective 40 (done in play before 115) is marked done, else
                                                                                   // the earlier GREETING 00107223 (GetObjectiveCompleted VCG01 40 == 0) is still picked
        {   // and the VCG01 lines said before 115 in play get their said mark (else the say-once word-test GREETING 0010558F, ahead of 001057E8, is picked again)
            NvDlg::FDlgMemory& Mem = NvDlg::MemoryFor(G); int32 N = 0;
            for (int64 Id : Reader.ListRecords(TEXT("INFO")))
            {
                FNvRecord Rec; NvForms::FInfo I; FString E;
                if (Id != 0x001057E8 && Reader.ReadRecord(Id, Rec, E) && NvForms::NvReadInfo(Reader, Rec, I, E) && I.Quest == 0x00104C1C) { Mem.Said.Add(Id); ++N; }
            }
            R += FString::Printf(TEXT("  (the check jumps to stage 115: %d other VCG01 INFOs marked said, objective 40 done)\n"), N);
        }
        const FNvRefState Mk = G.Ref(0x00105BCF);
        G.SetPos(Doc, Mk.Cell, Mk.World, Mk.Pos, Mk.Rot);
        // the player 300 units inside the door, on Doc's navmesh route (the bed, where a new game puts the player, is a 1,900-unit walk away: the 20 s re-check would pick
        // 00105BD2 again before he gets there, as the game's own CanProcessActor 0x008da670 does)
        G.SetPos(NvPlayerRef, Mk.Cell, Mk.World, FVector(Mk.Pos.X - 300, Mk.Pos.Y - 15, Mk.Pos.Z), FVector::ZeroVector);
        FNvRefState& S = G.Ref(Doc); FNvRefState& Pl = G.Player();
        const double D0 = FVector::Dist(Pl.Pos, S.Pos); const bool bSameCell = Pl.Cell == S.Cell;
        NvEvaluateActorPackage(G, Doc);
        const int64 Pack0 = S.CurrentPackage;
        bool bTalk = false; int32 TalkFrame = -1, OpenFrame = -1, Walked = 0; int32 SavedStep = -1; int64 Saved = 0;
        for (int32 I = 0; I < 60 * 60 && !NvActiveConversation(G); ++I)
        {
            NvTickPackages(G, 1.f / 60.f);
            if (S.Talk && !bTalk) { bTalk = true; TalkFrame = I; Saved = S.SavedPackage; }
            Walked += S.Talk && !S.MoveVel.IsZero();
            if (NvActiveConversation(G)) { OpenFrame = I; SavedStep = S.SavedStep; }
        }
        FNvConversation* C = NvActiveConversation(G);
        const int64 Info = C ? C->Current().Info : 0; const int64 Speaker = C ? C->Speaker() : 0;
        const int32 TalkStep = S.PackageStep; const bool bTalkAtEnd = S.Talk.IsSet();
        const double D1 = FVector::Dist(Pl.Pos, S.Pos);
        Line(Pack0 == 0x00105BD2 && bSameCell && bTalk && Saved == 0x00105BD2 && C && Speaker == Doc && Info == 0x001057E8 && SavedStep == 4 && bTalkAtEnd && TalkStep == 4,
            FString::Printf(TEXT("package %08X (player %.0f units away, same cell %d); talk package built at %.2f s (saved %08X); Doc walked %d frames, %.0f units from the player; talk open at %.2f s: speaker %08X, INFO %08X; saved step %d (4 = 54), talk step index %d (4 = 54)"),
                uint32(Pack0), D0, bSameCell, TalkFrame / 60.0, uint32(Saved), Walked, D1, OpenFrame / 60.0, uint32(Speaker), uint32(Info), SavedStep, TalkStep));
        // head tracking: the talk set the player as Doc's dialogue target (slot 4, Actor_InitiateDialogueFromPackage) and the look IK aims at the player
        const int64 TalkLook = NvHeadTrackTarget(S), TalkIK = S.bLookIK ? S.LookIKTarget : 0;
        const bool bLookTalk = S.bHeadTrack[4] && NvHeadTrackTarget(S) == NvPlayerRef && S.bLookIK && !S.bLookIKEaseOut && S.LookIKTarget == NvPlayerRef;
        NvEndConversation(G);                                                      // the menu closes (LocalDialogMenu::Close 0x00762160)
        // after the close: Actor_EndDialogue made the player the default target (+0x650, +0x624), then Close's own RestorePreviousReference(true) on the speaker copied the
        // now empty dialogue slot over it: no target, held fAIHoldDefaultHeadTrackTimer (the game's order, 0x00762160)
        const bool bLookAfter = !S.bHeadTrack[4] && S.bHeadTrack[0] && S.HeadTrack[0] == 0 && S.HeadTrackClock > 9.f;
        Line(bLookTalk && bLookAfter, FString::Printf(TEXT("head tracking: in the talk slot 4 %d, target %08X, look IK on %08X; after the close: slot 4 %d, default target %08X (flag %d), hold %.1f s"),
            bLookTalk, uint32(TalkLook), uint32(TalkIK), S.bHeadTrack[4], uint32(S.HeadTrack[0]), S.bHeadTrack[0], S.HeadTrackClock));
        const int64 PackEnd = S.CurrentPackage; const int32 StepEnd = StepCode(G, S); const bool bTalkGone = !S.Talk;
        for (int32 I = 0; I < 60 * 2; ++I) NvTickPackages(G, 1.f / 60.f);
        const bool bNoNewTalk = !S.Talk && !NvActiveConversation(G);
        Line(bTalkGone && PackEnd == 0x00105BD2 && StepEnd == 54 && bNoNewTalk && S.CurrentPackage == 0x00105BD2 && S.bPackageDone,
            FString::Printf(TEXT("after the close: talk package gone %d; package %08X on step %d; 2 s later: package %08X, done %d, no new talk %d"),
                bTalkGone, uint32(PackEnd), StepEnd, uint32(S.CurrentPackage), S.bPackageDone, bNoNewTalk));
    }

    // ---- 4. the player on furniture
    R += TEXT("\n== 4. The player activates every furniture reference ==\n");
    {
        if (!G.StartNewGame(Error)) { Report = R + Error; return false; }
        G.SetActiveRefs(TSet<int64>());
        TSet<int64> FurnBases(Reader.ListRecords(TEXT("FURN")));
        int32 N = 0, Sat = 0, NotBuilt = 0, Stood = 0, BadCond = 0; TMap<FString, int32> Why;
        for (int64 Id : Reader.ListRecords(TEXT("REFR")))
        {
            FNvRecord Rec; FString E; if (!Reader.ReadRecord(Id, Rec, E)) continue;
            int64 Base = 0; for (const FNvField& F : Rec.Fields) if (F.Signature == TEXT("NAME") && F.Bytes.Num() >= 4) { uint32 V; FMemory::Memcpy(&V, F.Bytes.GetData(), 4); Base = Reader.ResolveReference(Rec, V); break; }
            if (!FurnBases.Contains(Base)) continue;
            const FNvRefState F = G.Ref(Id); if (!F.bLoaded) continue;
            ++N;
            FNvRefState& P = G.Player();
            NvLeaveFurniture(G, NvPlayerRef);
            G.SetPos(NvPlayerRef, F.Cell, F.World, F.Pos + FVector(0, -100, 0), FVector::ZeroVector);
            if (!G.IsEnabled(Id)) G.SetEnabled(Id, true);                          // the check's own move
            const bool bDid = G.Activate(Id, NvPlayerRef);
            for (int32 I = 0; I < 60 * 8 && bDid && P.SitSleepState != 4; ++I) NvTickPackages(G, 1.f / 60.f);
            double Is = 0; const bool bAns = NvGameAnswer(G, TEXT("IsCurrentFurnitureRef"), NvPlayerRef, Id, 0, Is);
            if (bDid && P.FurnitureRef == Id && P.SitSleepState == 4)
            {
                ++Sat; if (!(bAns && Is == 1.0)) ++BadCond;
                NvLeaveFurniture(G, NvPlayerRef);
                double Is2 = 1; NvGameAnswer(G, TEXT("IsCurrentFurnitureRef"), NvPlayerRef, Id, 0, Is2);
                if (!P.FurnitureRef && !P.SitSleepState && Is2 == 0.0) ++Stood;
            }
            else
            {
                ++NotBuilt;
                const FFurn* Fu = Furn(G, F.Base);
                FString K = !G.IsEnabled(Id) ? TEXT("switched off by its enable parent") : !Fu ? TEXT("no model / markers") : !(Fu->Mask & 0x40000000) ? TEXT("not a sit furniture (bed ...)") : TEXT("marker kind not built (not chair 11..15) or no sit idle passes");
                ++Why.FindOrAdd(K);
            }
        }
        Line(Sat > 0 && Sat == Stood && BadCond == 0, FString::Printf(TEXT("%d furniture references: the player ends seated in %d (IsCurrentFurnitureRef answers 1 for each); standing up clears all %d"), N, Sat, Stood));
        R += FString::Printf(TEXT("  not seated: %d"), NotBuilt); for (const TPair<FString, int32>& K : Why) R += FString::Printf(TEXT("; %s %d"), *K.Key, K.Value); R += TEXT("\n");
        const int64 Couch = G.FormByEditorId(TEXT("REFR"), TEXT("DocMitchellCouchREF"));
        const FNvRefState C = G.Ref(Couch); FNvRefState& P = G.Player();
        G.SetPos(NvPlayerRef, C.Cell, C.World, C.Pos + FVector(0, -100, 0), FVector::ZeroVector);
        G.Activate(Couch, NvPlayerRef);
        const FVector PEnter = P.Pos; const double PEnterH = P.Rot.Z;
        { FNvRecord IR; FString IE; const int64 Ent = P.CurrentIdle, Base = P.FurnitureBaseIdle; R += FString::Printf(TEXT("  couch: entry idle %08X '%s' kf %s; base idle %08X '%s'\n"), uint32(Ent), G.Reader->ReadRecord(Ent, IR, IE) ? *IR.EditorId : TEXT("?"), P.IdleClip && P.IdleClip->Seqs.Num() ? *P.IdleClip->Seqs[0].Name : TEXT("-"), uint32(Base), G.Reader->ReadRecord(Base, IR, IE) ? *IR.EditorId : TEXT("?")); }
        for (int32 I = 0; I < 60 * 8 && P.SitSleepState != 4; ++I) NvTickPackages(G, 1.f / 60.f);
        Line(P.FurnitureRef == Couch && P.SitSleepState == 4, FString::Printf(TEXT("DocMitchellCouchREF %08X: the player is seated on marker %d at %s"), uint32(Couch), P.FurnitureMarker, *P.Pos.ToString()));
        const FFurn* CFu = Furn(G, C.Base); const bool bCM = CFu && CFu->Markers.IsValidIndex(P.FurnitureMarker);
        const FNif::FMarker CM = bCM ? CFu->Markers[P.FurnitureMarker] : FNif::FMarker(); const double MH = double(CM.Heading) + C.Rot.Z;
        Line(bCM && FVector::Dist2D(PEnter, MarkerPos(C, CM)) < 0.01 && FMath::Abs(WrapPi(PEnterH - MH)) < 0.01 && FMath::Abs(WrapPi(P.Rot.Z - MH - FurnitureHeadingDelta(G, CM.Number))) < 0.01,
            FString::Printf(TEXT("couch walk-in (TESFurniture_Activate 0x005095b0 -> SitOrSleep 0x009213e0): the player starts on marker number %d heading %.3f, the entry travel moves it %.1f units (MobileObject_Move 0x0092f260), seated heading %.3f = marker heading + HeadingDelta"), CM.Number, PEnterH, FVector::Dist2D(P.Pos, PEnter), P.Rot.Z));
        {   // the seated idle follows the view (IsPC1stPerson 0x005a3d00 in the idle tree): third person, then first person again
            auto Pick = [&](float First) { P.Misc.Add(TEXT("FirstPerson"), First); NvTickPackages(G, 1.f / 60.f); return P.FurnitureBaseIdle; };
            auto IdleName = [&](int64 Id) { FNvRecord IR; FString IE; return G.Reader->ReadRecord(Id, IR, IE) ? IR.EditorId : FString(TEXT("?")); };
            const int64 Third = Pick(0.f), First = Pick(1.f); P.Misc.Remove(TEXT("FirstPerson"));
            Line(Third && First && Third != First && P.CurrentIdle == First, FString::Printf(TEXT("seated idle by view: third person %08X '%s', first person %08X '%s' (playing %08X)"), uint32(Third), *IdleName(Third), uint32(First), *IdleName(First), uint32(P.CurrentIdle)));
        }
        // the stand-up: sit state 5, the exit idle from the idle tree; its accumulation root travel (0x00494390) moves the player off the seat
        const FVector Seat = P.Pos; NvBeginStandUp(G, NvPlayerRef); const int64 ExitIdle = P.CurrentIdle;
        int32 F = 0; for (; F < 60 * 8 && P.FurnitureRef; ++F) NvTickPackages(G, 1.f / 60.f);
        const double Off = FVector::Dist2D(P.Pos, Seat);
        Line(!P.FurnitureRef && P.SitSleepState == 0 && (!ExitIdle || Off > 1.0), FString::Printf(TEXT("the player stands up through exit idle %08X in %.2f s and ends %.1f units from the seat (the exit idle's root travel)"), uint32(ExitIdle), F / 60.0, Off));
        Line(!ExitIdle || CM.Number > 20 || FMath::Abs(WrapPi(P.Rot.Z - MH - PI)) < 0.01, FString::Printf(TEXT("stand-up heading (ProcessGetUp 0x00921e80): marker heading during the exit idle, + pi at its end: %.3f (marker heading %.3f)"), P.Rot.Z, MH));
        NvLeaveFurniture(G, NvPlayerRef);
    }
    {   // ---- patrol: the chain rules of PatrolActorPackageData (AdvanceToNextReference 0x009f2ea0) on made-up chains, then the game's own Patrol packages
        R += TEXT("\n== Patrol (procedure 44) ==\n");
        auto Walk5 = [&](bool bRepeat, bool bLoops, int32 LoopStart) { FNvPatrol P; P.Refs = { 101, 102, 103 }; P.bLoops = bLoops; P.LoopStart = LoopStart; FString Out; bool bEnd = false; for (int32 I = 0; I < 5 && !bEnd; ++I) { bEnd = !PatrolAdvance(G, 0, P, bRepeat, false); Out += FString::Printf(TEXT("%d%s "), P.Index, bEnd ? TEXT("(end)") : TEXT("")); } return Out.TrimEnd(); };
        const FString Once = Walk5(false, false, 0), PingPong = Walk5(true, false, 0), Loop = Walk5(true, true, 1);
        Line(Once == TEXT("1 2 0(end)"), FString::Printf(TEXT("3 points, not repeating: %s (walks to the end, then reports the end)"), *Once));
        Line(PingPong == TEXT("1 2 1 0 1"), FString::Printf(TEXT("3 points, repeating, open chain: %s (turns round at each end)"), *PingPong));
        Line(Loop == TEXT("1 2 1 2 1"), FString::Printf(TEXT("3 points, repeating, chain closed at point 1: %s (jumps back to the loop's start)"), *Loop));
        int32 NPatrol = 0, NChain = 0, NLoop = 0, NRepeat = 0, MaxLen = 0;
        for (int64 Id : Packs)
        {
            const auto* P = Package(G, Id); if (!P || P->Data.PackageType != 13) continue;
            ++NPatrol; if (P->Data.PatrolRepeatable.IsSet() && P->Data.PatrolRepeatable.GetValue()) ++NRepeat;
            if (P->Data.Location1.IsEmpty() || P->Data.Location1[0].Type != 0) continue;
            FNvPatrol Pa; if (!PatrolInit(G, 0, *P, Pa)) continue;
            ++NChain; NLoop += Pa.bLoops ? 1 : 0; MaxLen = FMath::Max(MaxLen, Pa.Refs.Num());
        }
        G.PatrolRefUser.Reset();
        Line(NPatrol > 0 && NChain > 0, FString::Printf(TEXT("%d Patrol packages, %d repeating; %d start at a reference of their own and give a chain (longest %d points, %d closed loops); the others start at the actor's linked reference"), NPatrol, NRepeat, NChain, MaxLen, NLoop));
    }
    {   // ---- sandbox: the rules of SandBoxActorPackageData on made-up data, a census of the game's Sandbox packages and idle markers, then a worked run
        R += TEXT("\n== Sandbox (procedure 42) ==\n");
        const float SxD1 = SbHourDifference(8.f, 8.5f), SxD2 = SbHourDifference(10.5f, 11.25f);
        Line(SxD1 == 30.f && SxD2 == 46.f, FString::Printf(TEXT("time passed since a pick (GetHourDifference 0x009f41f0): 8.0 -> 8.5 = %.0f, 10.5 -> 11.25 = %.0f (minutes, + 1 per whole hour crossed: the game's own sum)"), SxD1, SxD2));
        const double SxHour0 = G.GameHour; G.GameHour = 12.0;
        bool bSxNext = true; int32 SxAct[4] = {};
        for (int32 SxI = 0; SxI < 40; ++SxI)
        {   // each call draws the four windows anew: lunch when its window still runs or lies ahead, else the next thing today (dinner, or an early sleep); never breakfast, never a window that is over
            FNvSandbox SxB; SbSelectActivity(G, SxB);
            bSxNext &= SxB.Activity >= 0 && SxB.Activity <= 3 && SxB.Activity != 1 && SxB.ActivityDay == int32(G.GameDaysPassed) && 12.f < SxB.ActivityStart + SxB.ActivityDuration;
            if (SxB.Activity >= 0 && SxB.Activity <= 3) ++SxAct[SxB.Activity];
        }
        Line(bSxNext, FString::Printf(TEXT("daily activity at 12:00, 40 draws: lunch %d, dinner %d, sleep %d, breakfast %d; each is today and not over yet (a lunch drawn to end before 12:00 gives way to the next one)"), SxAct[2], SxAct[3], SxAct[0], SxAct[1]));
        {
            FNvSandbox SxB; SxB.Activity = 2; SxB.ActivityDay = int32(G.GameDaysPassed); SxB.ActivityStart = 11.5f; SxB.ActivityDuration = 1.f;
            const bool bSxIn = SbActivityTime(G, SxB) && !SbActivityEnded(G, SxB, nullptr);
            G.GameHour = 12.6; bool bSxToday = false; const bool bSxOut = !SbActivityTime(G, SxB) && SbActivityEnded(G, SxB, &bSxToday) && bSxToday;
            SxB.bHasFood = false; const bool bSxNoFood = !SbActivityPossible(SxB); SxB.bHasFood = true;
            Line(bSxIn && bSxOut && bSxNoFood && SbActivityPossible(SxB), TEXT("lunch 11:30 for 1 hour: running at 12:00, over (today) at 12:36; a meal only counts with food found by the scan"));
        }
        G.GameHour = SxHour0;
        bool bSxDur = true; float SxSitLo = 1e9f, SxSitHi = 0.f;
        // the middle value by the rule, from the settings the game files give (the exe defaults would give 15 for sitting: base 10 x 2 x (1 + 50 x 0.05 x -0.1))
        const double SxMid = GameSettingOr(G, TEXT("fSandboxDurationBase"), 10.0) * GameSettingOr(G, TEXT("fSandboxDurationMultFurniture"), 2.0) * (1.0 + 50.0 * GameSettingOr(G, TEXT("fSandboxEnergyMult"), 0.05) * GameSettingOr(G, TEXT("fSandboxEnergyMultFurniture"), -0.1));
        const double SxRange = GameSettingOr(G, TEXT("fSandboxDurationRangeMult"), 0.25);
        for (int32 SxI = 0; SxI < 40; ++SxI)
        {
            const float SxSit = SbDuration(G, 50, 0);
            bSxDur &= SxSit >= SxMid * (1.0 - SxRange) - 0.01 && SxSit <= SxMid * (1.0 + SxRange) + 0.01;
            SxSitLo = FMath::Min(SxSitLo, SxSit); SxSitHi = FMath::Max(SxSitHi, SxSit);
        }
        Line(bSxDur && SbDuration(G, 50, 9) == 0.f, FString::Printf(TEXT("duration of a sitting pick, energy 50, 40 draws: %.1f .. %.1f (rule with the game files' settings: %.2f -/+ %.0f percent; base %.1f, furniture x %.2f, energy %.3f x %.3f)"), SxSitLo, SxSitHi, SxMid, SxRange * 100.0,
            GameSettingOr(G, TEXT("fSandboxDurationBase"), 10.0), GameSettingOr(G, TEXT("fSandboxDurationMultFurniture"), 2.0), GameSettingOr(G, TEXT("fSandboxEnergyMult"), 0.05), GameSettingOr(G, TEXT("fSandboxEnergyMultFurniture"), -0.1)));
        // census
        int32 SxPacks = 0, SxFlag[6] = {}, SxLoc[8] = {}, SxNoLoc = 0, SxSched = 0; int64 SxPick = 0;
        for (int64 Id : Packs)
        {
            const auto* P = Package(G, Id); if (!P || P->Data.PackageType != 12) continue;
            ++SxPacks;
            for (int32 SxI = 0; SxI < 6; ++SxI) if (P->Data.TypeFlags & (1 << SxI)) ++SxFlag[SxI];
            if (P->Data.Location1.IsEmpty()) ++SxNoLoc; else ++SxLoc[FMath::Clamp(P->Data.Location1[0].Type, 0, 7)];
            if (P->Data.HasSchedule && P->Data.Schedule.Duration) ++SxSched;
            if (!SxPick && P->Data.TypeFlags == 0 && P->Data.Location1.Num() && P->Data.Location1[0].Type == 3) SxPick = Id;
        }
        Line(SxPacks > 0, FString::Printf(TEXT("%d Sandbox packages; no eating %d, no sleeping %d, no conversation %d, no idle markers %d, no furniture %d, no wandering %d; place: reference %d, in cell %d, current location %d, editor location %d, object id %d, object type %d, linked reference %d, none %d; %d with a schedule duration"),
            SxPacks, SxFlag[0], SxFlag[1], SxFlag[2], SxFlag[3], SxFlag[4], SxFlag[5], SxLoc[0], SxLoc[1], SxLoc[2], SxLoc[3], SxLoc[4], SxLoc[5], SxLoc[6], SxNoLoc, SxSched));
        int32 SxMarkers = 0, SxWithIdles = 0, SxIdleRefs = 0, SxIdleKnown = 0, SxSeq = 0;
        for (int64 Id : Reader.ListRecords(TEXT("IDLM")))
        {
            const FIdleMarkerData* M = IdleMarkerData(G, Id); if (!M) continue;
            ++SxMarkers; SxWithIdles += M->Idles.Num() > 0; SxSeq += M->Flags & 1;
            for (int64 Idle : M->Idles) { ++SxIdleRefs; SxIdleKnown += Idles(G).Contains(Idle); }
        }
        Line(SxMarkers > 0 && SxIdleKnown == SxIdleRefs, FString::Printf(TEXT("%d idle markers (IDLM), %d with idles, %d play them in order; %d idle entries, %d found as IDLE records"), SxMarkers, SxWithIdles, SxSeq, SxIdleRefs, SxIdleKnown));
        // worked run: Doc Mitchell at his own place, with the first Sandbox package that is "near editor location" and forbids nothing, for 150 s from 16:00
        FNvLocation SxHome; FString SxE;
        if (SxPick && G.Reader->ReadLocation(Doc, SxHome, SxE) && SxHome.HasPosition)
        {
            TSet<int64> SxActive(G.CellRefs(SxHome.CellId)); SxActive.Add(Doc); G.SetActiveRefs(SxActive);
            FNvRefState& S = G.Ref(Doc);
            NvSetScriptPackage(G, Doc, 0); NvLeaveFurniture(G, Doc); S.bDead = false; S.bInCombat = false; S.bDisabled = false;
            G.SetPos(Doc, SxHome.CellId, SxHome.WorldId, SxHome.GamePosition, FVector::ZeroVector);
            int64 SxChair = 0; for (int64 Id : G.CellRefs(SxHome.CellId)) if (G.Ref(Id).BaseSig == TEXT("FURN") && FirstFreeMarker(G, Id, false) >= 0) { SxChair = Id; break; }
            bool bSxReserve = true;
            if (SxChair)
            {
                const int32 SxM = FirstFreeMarker(G, SxChair, false);
                ReserveMarker(G, SxChair, SxM, true);
                bSxReserve = FirstFreeMarker(G, SxChair, false) != SxM && FirstFreeMarker(G, SxChair, true) == SxM && G.MarkerReserved.Num() == 1;
                ReserveMarker(G, SxChair, SxM, false);
                bSxReserve &= G.MarkerReserved.IsEmpty() && FirstFreeMarker(G, SxChair, false) == SxM;
                Line(bSxReserve, FString::Printf(TEXT("a reserved furniture marker (%08X marker %d) is not the first free one, but is when reservations are ignored; given back, the list is empty"), uint32(SxChair), SxM));
            }
            G.GameHour = 16.0;
            NvSetScriptPackage(G, Doc, SxPick);
            int32 SxPicks = 0, SxSeated = 0, SxWalk = 0, SxProc[6] = {}, SxLast = -2, SxChoices = 0, SxKinds[6] = {}; int64 SxLastTarget = -1; bool bSxStarted = false; FString SxTrace, SxKey; int32 SxSteps = 0;
            for (int32 SxF = 0; SxF < 60 * 150; ++SxF)
            {
                NvTickPackages(G, 1.f / 60.f);
                G.GameHour += (1.0 / 60.0) * G.TimeScale / 3600.0;
                if (!S.Sandbox.IsSet()) continue;
                const FNvSandbox& SxB = S.Sandbox.GetValue(); bSxStarted = true;
                if (SxB.Choices.Num() > SxChoices) { SxChoices = SxB.Choices.Num(); FMemory::Memzero(SxKinds); for (const FNvSandboxChoice& C : SxB.Choices) ++SxKinds[C.Procedure]; }
                if (SxB.Procedure != -1 && (SxB.Procedure != SxLast || SxB.Target != SxLastTarget)) { ++SxPicks; ++SxProc[SxB.Procedure]; }
                SxLast = SxB.Procedure; SxLastTarget = SxB.Target;
                SxSeated += S.SitSleepState == 4; SxWalk += !S.MoveVel.IsZero();
                const FString SxNow = FString::Printf(TEXT("state %d proc %d target %08X sit %d marker %d walk %d step %d%s"), SxB.State, SxB.Procedure, uint32(SxB.Target), S.SitSleepState, S.MoveMarker, S.bPathAsk ? 1 : 0, S.PackageStep, S.Walk ? (S.Walk->bStuck ? TEXT(" stuck") : S.Walk->Path.bFound ? TEXT(" route") : TEXT(" no-route")) : TEXT(""))
                    + (S.bTurning ? TEXT(" turning") : TEXT("")) + (S.MoveVel.IsZero() ? TEXT("") : TEXT(" moving")) + (S.Walk ? FString::Printf(TEXT(" goal %d away, leg %d of %d"), int32(FVector::Dist(S.Pos, S.Walk->Goal) / 25.0) * 25, S.Walk->Leg, S.Walk->Path.Legs.Num()) : FString());
                if (SxNow != SxKey && SxSteps < 40) { SxKey = SxNow; ++SxSteps; SxTrace += FString::Printf(TEXT("\n      %6.1f s: %s"), SxF / 60.f, *SxNow); }
            }
            R += TEXT("    the run, each change (first 40):") + SxTrace + TEXT("\n");
            G.GameHour = SxHour0;
            Line(bSxStarted && SxChoices > 0 && SxPicks > 0, FString::Printf(TEXT("Doc Mitchell with Sandbox package %08X at his own place, 150 s from 16:00: the scan found %d choices (sit %d, sleep %d, eat %d, wander %d, idle marker %d, talk %d); %d picks (sit %d, sleep %d, eat %d, wander %d, idle marker %d, talk %d); seated %.0f s, walking %.0f s"),
                uint32(SxPick), SxChoices, SxKinds[0], SxKinds[1], SxKinds[2], SxKinds[3], SxKinds[4], SxKinds[5], SxPicks, SxProc[0], SxProc[1], SxProc[2], SxProc[3], SxProc[4], SxProc[5], SxSeated / 60.f, SxWalk / 60.f));
            Line(SxProc[5] == 0 && SxProc[1] == 0, TEXT("no talk pick (U_SandboxTalk) and no sleep pick outside the sleep hours"));
            Line((SxProc[0] == 0 || SxSeated > 0) && (SxProc[3] == 0 || SxWalk > 0), TEXT("a sit pick ends seated, a wander pick walks"));
            // ---- wander (procedure 1): the wait formula, the point search on the navmesh, then Doc with the first Wander package near an editor location
            R += TEXT("\n== Wander (procedure 1) ==\n");
            const float SxWait = TimeTillNextWander(G, 50);
            Line(FMath::IsNearlyEqual(SxWait, float((GameSettingOr(G, TEXT("fAIMaxWanderTime"), 100.0) - (50.0 * GameSettingOr(G, TEXT("fAIEngergyLevelMult"), 1.0) + GameSettingOr(G, TEXT("fAIEnergyLevelBase"), 0.0))) / 2.0)), FString::Printf(TEXT("time till the next wander, energy 50: %.1f s ((fAIMaxWanderTime %.0f - (50 x %.2f + %.2f)) / 2); the walk starts once it is down to 10"), SxWait, GameSettingOr(G, TEXT("fAIMaxWanderTime"), 100.0), GameSettingOr(G, TEXT("fAIEngergyLevelMult"), 1.0), GameSettingOr(G, TEXT("fAIEnergyLevelBase"), 0.0)));
            int32 SxFound = 0, SxOnMesh = 0; double SxNear = 1e9, SxFar = 0;
            for (int32 SxI = 0; SxI < 60; ++SxI)
            {
                FVector SxP;
                if (!NvNav::ClosePoint(G, { SxHome.GamePosition, SxHome.CellId, SxHome.WorldId }, 32.f, 300.f, SxP)) continue;
                ++SxFound; SxOnMesh += NvNav::OnNavmesh(G, { SxP, SxHome.CellId, SxHome.WorldId });
                const double SxD = FVector::Dist(SxP, SxHome.GamePosition); SxNear = FMath::Min(SxNear, SxD); SxFar = FMath::Max(SxFar, SxD);
            }
            Line(SxFound == 0 || SxOnMesh == SxFound, SxFound ? FString::Printf(TEXT("60 random points 32 .. 300 from Doc's place: %d found, %d on the navmesh, %.0f .. %.0f units away (the triangle's centre is at least the drawn distance away; the point is anywhere on that triangle)"), SxFound, SxOnMesh, SxNear, SxFar)
                : FString(TEXT("no navmesh triangle under Doc's place: the point search falls back to a random direction")));
            int64 SxWanderPick = 0; int32 SxWanderPacks = 0;
            for (int64 Id : Packs) { const auto* P = Package(G, Id); if (!P || P->Data.PackageType != 5) continue; ++SxWanderPacks; if (!SxWanderPick && P->Data.Location1.Num() && P->Data.Location1[0].Type == 3 && P->Data.Location1[0].Radius >= 200) SxWanderPick = Id; }
            if (SxWanderPick)
            {
                G.SetPos(Doc, SxHome.CellId, SxHome.WorldId, SxHome.GamePosition, FVector::ZeroVector);
                S.WanderTimer = 0.f; S.WanderGiveUp = 0.f;
                NvSetScriptPackage(G, Doc, SxWanderPick);
                const float SxWanderRange = float(Package(G, SxWanderPick)->Data.Location1[0].Radius);
                int32 SxWalks = 0, SxMove = 0; double SxMax = 0; bool bSxWas = false;
                for (int32 SxF = 0; SxF < 60 * 120; ++SxF)
                {
                    NvTickPackages(G, 1.f / 60.f);
                    if (S.bPathAsk && !bSxWas) ++SxWalks;
                    bSxWas = S.bPathAsk; SxMove += !S.MoveVel.IsZero();
                    SxMax = FMath::Max(SxMax, FVector::Dist(S.Pos, SxHome.GamePosition));
                }
                Line(SxWalks > 0 && SxMove > 0 && S.PackageStep == 1, FString::Printf(TEXT("%d Wander packages; Doc with %08X (radius %.0f) at his own place for 120 s: %d walks asked, walking %.0f s, never more than %.0f units from the place, still on the wander step"), SxWanderPacks, uint32(SxWanderPick), SxWanderRange, SxWalks, SxMove / 60.f, SxMax));
                NvSetScriptPackage(G, Doc, 0);
            }
            else Line(false, TEXT("no Wander package near an editor location with a radius of 200 or more was found for the worked run"));
            // ---- guard (procedure 47): census, then Doc with the first Guard package whose post is a loaded reference, started 400 units from it
            R += TEXT("\n== Guard (procedure 47) ==\n");
            int32 SxGuards = 0, SxGuardLoc = 0, SxGuardRef = 0, SxGuardRadius = 0, SxGuardTarget = 0; int64 SxGuardPick = 0;
            for (int64 Id : Packs)
            {
                const auto* P = Package(G, Id); if (!P || P->Data.PackageType != 14) continue;
                ++SxGuards; SxGuardTarget += P->Data.Target1.Num() > 0;
                if (P->Data.Location1.IsEmpty()) continue;
                ++SxGuardLoc; SxGuardRadius += P->Data.Location1[0].Radius > 0;
                if (P->Data.Location1[0].Type != 0) continue;
                ++SxGuardRef;
                if (!SxGuardPick && G.Ref(P->Data.Location1[0].Value).bLoaded && NvNav::OnNavmesh(G, { G.Ref(P->Data.Location1[0].Value).Pos, G.Ref(P->Data.Location1[0].Value).Cell, G.Ref(P->Data.Location1[0].Value).World })) SxGuardPick = Id;
            }
            Line(SxGuards > 0, FString::Printf(TEXT("%d Guard packages: %d with a location (%d a reference, %d with a radius), %d with a target"), SxGuards, SxGuardLoc, SxGuardRef, SxGuardRadius, SxGuardTarget));
            if (SxGuardPick)
            {
                const auto* SxGp = Package(G, SxGuardPick); const FNvRefState SxPost = G.Ref(SxGp->Data.Location1[0].Value);
                G.SetPos(Doc, SxPost.Cell, SxPost.World, SxPost.Pos + FVector(400, 0, 0), FVector::ZeroVector);
                NvSetScriptPackage(G, Doc, SxGuardPick);
                int32 SxMove = 0, SxState = -1; bool bSxAt = false;
                for (int32 SxF = 0; SxF < 60 * 60; ++SxF)
                {
                    NvTickPackages(G, 1.f / 60.f); SxMove += !S.MoveVel.IsZero();
                    if (S.Guard.IsSet()) SxState = S.Guard.GetValue().State;
                    bSxAt |= WithinPackagePlace(G, Doc, SxGp->Data);
                }
                Line(SxState == 1 && SxMove > 0, FString::Printf(TEXT("Doc with Guard package %08X, 400 units from its post %08X, for 60 s: walking %.0f s, guard state %d (1 = at the post, watching), %s the package place at some time, now %.0f units from the post"),
                    uint32(SxGuardPick), uint32(SxPost.Id), SxMove / 60.f, SxState, bSxAt ? TEXT("inside") : TEXT("never inside"), FVector::Dist(S.Pos, SxPost.Pos)));
                NvSetScriptPackage(G, Doc, 0);
            }
            else Line(true, TEXT("no Guard package with a loaded reference post on the navmesh: no worked run"));
            // ---- sleep (procedure 4): Doc at his own place with a Sleep package, the beds of his house as the only loaded furniture
            R += TEXT("\n== Sleep (procedure 4) ==\n");
            int64 SxSleepPick = 0; int32 SxSleepPacks = 0;
            for (int64 Id : Packs) { const auto* P = Package(G, Id); if (!P || P->Data.PackageType != 4) continue; ++SxSleepPacks; if (!SxSleepPick && P->Data.Location1.Num() && P->Data.Location1[0].Type == 3) SxSleepPick = Id; }
            if (SxSleepPick)
            {
                G.SetActiveRefs(SxActive);
                NvLeaveFurniture(G, Doc); G.SetPos(Doc, SxHome.CellId, SxHome.WorldId, SxHome.GamePosition, FVector::ZeroVector);
                NvSetScriptPackage(G, Doc, SxSleepPick);
                int32 SxBeds = 0, SxAsleep = 0, SxLie = 0; int64 SxBed = 0;
                for (int32 SxF = 0; SxF < 60 * 90; ++SxF)
                {
                    NvTickPackages(G, 1.f / 60.f);
                    SxBeds = FMath::Max(SxBeds, S.BedChairs.Num());
                    SxLie += S.SitSleepState == 7; SxAsleep += S.SitSleepState == 9;
                    if (S.SitSleepState == 9) SxBed = S.FurnitureRef;
                }
                const bool bSxSlept = SxAsleep > 0 && S.SitSleepState == 9;
                Line(SxBeds == 0 || bSxSlept, FString::Printf(TEXT("%d Sleep packages; Doc with %08X at his own place for 90 s: the search found %d bed(s); lying down %.1f s, asleep %.0f s in %08X (marker number %d, sleep state %d, GetSleeping %s)"),
                    SxSleepPacks, uint32(SxSleepPick), SxBeds, SxLie / 60.f, SxAsleep / 60.f, uint32(SxBed), S.FurnitureNumber, S.SitSleepState, S.SitSleepState == 9 ? TEXT("3") : TEXT("-")));
                if (bSxSlept)
                {
                    NvSetScriptPackage(G, Doc, SxPick);                               // another package: he gets up (state 10, then standing)
                    int32 SxWake = 0, SxUp = 0;
                    for (int32 SxF = 0; SxF < 60 * 20; ++SxF) { NvTickPackages(G, 1.f / 60.f); SxWake += S.SitSleepState == 10; if (!SxUp && S.SitSleepState == 0) SxUp = SxF; }
                    Line(SxUp > 0, FString::Printf(TEXT("a new package wakes him: getting up (state 10) %.1f s, standing after %.1f s"), SxWake / 60.f, SxUp / 60.f));
                }
                NvSetScriptPackage(G, Doc, 0); NvLeaveFurniture(G, Doc); G.MarkerReserved.Reset(); G.SetActiveRefs(TSet<int64>{ Doc });
            }
            else Line(true, TEXT("no Sleep package near an editor location: no worked run"));
            NvSetScriptPackage(G, Doc, 0); NvLeaveFurniture(G, Doc); G.MarkerReserved.Reset(); G.SetActiveRefs(TSet<int64>{ Doc });
            // ---- eat (procedure 5): the food rules, a census of the Eat packages, then Doc at his own place with an Eat package and one food item
            R += TEXT("\n== Eat (procedure 5) ==\n");
            const int64 SxDefFood = DefaultObject(G, 0x12);
            int32 SxFoods = 0, SxAid = 0, SxIngr = 0;
            for (const TCHAR* Sig : { TEXT("ALCH"), TEXT("INGR") }) for (int64 Id : G.Reader->ListRecords(Sig)) { (FCString::Strcmp(Sig, TEXT("ALCH")) == 0 ? SxAid : SxIngr)++; SxFoods += IsFood(G, Id); }
            const FPackageData SxNoTarget; const int64 SxFood = EatDefaultFood(G, SxNoTarget);
            Line(SxDefFood && SxFood && IsFood(G, SxFood), FString::Printf(TEXT("default object 0x12 (EatPackageDefaultFood) = %08X (%s); a package with no object target takes %08X (%s, food: %s); %d of %d aid items and %d ingredients are food (ENIT flag 2, not a poison)"),
                uint32(SxDefFood), *G.FormSig(SxDefFood), uint32(SxFood), *G.FormSig(SxFood), IsFood(G, SxFood) ? TEXT("yes") : TEXT("no"), SxFoods, SxAid, SxIngr));
            {
                double SxU0 = -1, SxU1 = -1, SxT1 = -1; G.UsedItem = 0; NvGameAnswer(G, TEXT("GetIsUsedItem"), Doc, SxFood, 0, SxU0);
                G.UsedItem = SxFood; NvGameAnswer(G, TEXT("GetIsUsedItem"), Doc, SxFood, 0, SxU1); NvGameAnswer(G, TEXT("GetIsUsedItemType"), Doc, FormTypeOf(G, SxFood), 0, SxT1); G.UsedItem = 0;
                Line(SxU0 == 0 && SxU1 == 1 && SxT1 == 1, FString::Printf(TEXT("GetIsUsedItem: %.0f with no used item, %.0f while it is the food; GetIsUsedItemType (form type %d) %.0f"), SxU0, SxU1, FormTypeOf(G, SxFood), SxT1));
            }
            int64 SxEatPick = 0; int32 SxEatPacks = 0, SxEatObj = 0, SxEatHome = 0, SxChairsHome = 0; double SxChairFar = 0;
            for (const int64 Id : SxActive) { const FNvRefState& T = G.Ref(Id); const FFurn* Fu = T.BaseSig == TEXT("FURN") ? Furn(G, T.Base) : nullptr; if (Fu && (Fu->Mask & 0x40000000u)) { ++SxChairsHome; SxChairFar = FMath::Max(SxChairFar, FVector::Dist(T.Pos, SxHome.GamePosition)); } }
            for (int64 Id : Packs)
            {
                const auto* P = Package(G, Id); if (!P || P->Data.PackageType != 3) continue;
                ++SxEatPacks; SxEatObj += P->Data.Target1.Num() && P->Data.Target1[0].Type == 1;
                const bool bHome = P->Data.Location1.Num() && P->Data.Location1[0].Type == 3; SxEatHome += bHome;
                if (bHome && P->Data.Location1[0].Radius >= SxChairFar && (!SxEatPick || P->Data.Location1[0].Radius < Package(G, SxEatPick)->Data.Location1[0].Radius)) SxEatPick = Id;   // the smallest place that holds his chairs
            }
            Line(SxEatPacks > 0, FString::Printf(TEXT("%d Eat packages: %d with an object as the food, %d at the actor's editor location; Doc's cell has %d chair(s), the farthest %.0f units from his place; picked %08X (radius %d)"), SxEatPacks, SxEatObj, SxEatHome, SxChairsHome, SxChairFar, uint32(SxEatPick), SxEatPick ? Package(G, SxEatPick)->Data.Location1[0].Radius : 0));
            if (SxEatPick && SxFood)
            {
                G.SetActiveRefs(SxActive);
                NvLeaveFurniture(G, Doc); G.SetPos(Doc, SxHome.CellId, SxHome.WorldId, SxHome.GamePosition, FVector::ZeroVector);
                const int32 SxHad = S.Items.FindRef(SxFood); G.AddItem(Doc, SxFood, 1);
                NvSetScriptPackage(G, Doc, SxEatPick);
                int32 SxChairs = 0, SxEatSeated = 0, SxIdles = 0, SxDoneAt = -1, SxSerial = 0; int64 SxEatChair = 0;
                for (int32 SxF = 0; SxF < 60 * 90; ++SxF)
                {
                    NvTickPackages(G, 1.f / 60.f);
                    SxChairs = FMath::Max(SxChairs, S.BedChairs.Num()); SxEatSeated += S.SitSleepState == 4;
                    if (S.SitSleepState == 4) SxEatChair = S.FurnitureRef;
                    if (S.bAnimDone && SxDoneAt < 0) { SxDoneAt = SxF; SxSerial = S.IdleSerial; }
                    if (SxDoneAt >= 0 && S.IdleSerial != SxSerial) { ++SxIdles; SxSerial = S.IdleSerial; }
                }
                const int32 SxLeft = S.Items.FindRef(SxFood);
                G.UsedItem = S.EatItem; const int64 SxTreeIdle = FindIdle(G, Doc, S.PackageTarget, 0);
                G.UsedItem = 0;
                double SxEatProc = -9; NvGameAnswer(G, TEXT("GetCurrentAIProcedure"), Doc, 0, 0, SxEatProc);
                R += FString::Printf(TEXT("  (GetCurrentAIProcedure %.0f (10 = eat), eat item %08X, sit state %d, package target %08X, the idle tree's pick with it as the used item: %08X, current idle %08X)\n"), SxEatProc, uint32(S.EatItem), S.SitSleepState, uint32(S.PackageTarget), uint32(SxTreeIdle), uint32(S.CurrentIdle));
                Line(S.bAnimDone && (SxChairs == 0 || (SxEatSeated > 0 && SxLeft == SxHad && SxIdles > 0 && SxEatProc == 10)), FString::Printf(TEXT("Doc with Eat package %08X at his own place and one %08X for 90 s: the chair search found %d; seated %.0f s in %08X; done after %.1f s, food left %d (had %d before the gift); %d idle starts after that (the used-item idle every 1 to 6 s)"),
                    uint32(SxEatPick), uint32(SxFood), SxChairs, SxEatSeated / 60.f, uint32(SxEatChair), SxDoneAt / 60.f, SxLeft, SxHad, SxIdles));
                if (SxLeft > SxHad) G.AddItem(Doc, SxFood, SxHad - SxLeft);
                NvSetScriptPackage(G, Doc, 0); NvLeaveFurniture(G, Doc); G.MarkerReserved.Reset(); G.SetActiveRefs(TSet<int64>{ Doc });
            }
            else Line(true, TEXT("no Eat package at an editor location (or no default food): no worked run"));
            // ---- follow (procedure 6): census, then Doc with a Follow package that targets the player, the player put on the navmesh 600 units off
            R += TEXT("\n== Follow (procedure 6) ==\n");
            int64 SxFolPick = 0; int32 SxFols = 0, SxFolPlayer = 0, SxFolLoc = 0, SxFolDist = 0;
            for (int64 Id : Packs)
            {
                const auto* P = Package(G, Id); if (!P || P->Data.PackageType != 1) continue;
                ++SxFols; SxFolLoc += P->Data.Location1.Num() > 0;
                const bool bPl = P->Data.Target1.Num() && P->Data.Target1[0].Type == 0 && P->Data.Target1[0].Value == uint32(NvPlayerRef);
                SxFolPlayer += bPl; SxFolDist += P->Data.Target1.Num() && P->Data.Target1[0].CountOrDistance > 0;
                if (!SxFolPick && bPl && P->Data.Location1.IsEmpty() && !(P->Data.GeneralFlags & 0x10000)) SxFolPick = Id;
            }
            Line(SxFols > 0, FString::Printf(TEXT("%d Follow packages: %d follow the player, %d with a follow distance, %d with a place"), SxFols, SxFolPlayer, SxFolDist, SxFolLoc));
            FVector SxFolSpot;
            if (SxFolPick && NvNav::ClosePoint(G, { SxHome.GamePosition, SxHome.CellId, SxHome.WorldId }, 550.f, 650.f, SxFolSpot))
            {
                G.SetActiveRefs(SxActive);
                FNvRefState& Pl = G.Ref(NvPlayerRef); const FVector PlPos0 = Pl.Pos; const int64 PlCell0 = Pl.Cell, PlWorld0 = Pl.World;
                NvLeaveFurniture(G, Doc); G.SetPos(Doc, SxHome.CellId, SxHome.WorldId, SxHome.GamePosition, FVector::ZeroVector);
                G.SetPos(NvPlayerRef, SxHome.CellId, SxHome.WorldId, SxFolSpot, FVector::ZeroVector); G.bPlayerMoving = false; G.bPlayerRunning = false;
                NvSetScriptPackage(G, Doc, SxFolPick);
                const auto* SxFp = Package(G, SxFolPick);
                const float SxF_SxR = FollowDistance(G, *SxFp, NvPlayerRef);
                const float SxF_SxD0 = float(FVector::Dist(S.Pos, SxFolSpot));
                int32 SxF_SxWalk = 0, SxF_SxRun = 0;
                for (int32 SxF = 0; SxF < 60 * 20; ++SxF) { NvTickPackages(G, 1.f / 60.f); SxF_SxWalk += !S.MoveVel.IsZero() && !S.bMoveRun; SxF_SxRun += !S.MoveVel.IsZero() && S.bMoveRun; }
                const float SxF_SxD1 = float(FVector::Dist(S.Pos, SxFolSpot));
                Line(SxF_SxD1 < SxF_SxD0 && SxF_SxD1 <= SxF_SxR + 150.f && S.MoveVel.IsZero(), FString::Printf(TEXT("Doc with Follow package %08X (follow distance %.0f), the player standing %.0f units off: after 20 s he is %.0f units from the player and stands (walked %.1f s, ran %.1f s)"),
                    uint32(SxFolPick), SxF_SxR, SxF_SxD0, SxF_SxD1, SxF_SxWalk / 60.f, SxF_SxRun / 60.f));
                // the player runs away: past the follow distance + fFollowMatchSpeedZoneWidth he runs (UpdateDetectionFlags 0x008858c0)
                FVector SxF_SxFar; int32 SxF_SxRun2 = 0;
                if (NvNav::ClosePoint(G, { S.Pos, S.Cell, S.World }, 700.f, 900.f, SxF_SxFar))
                {
                    G.SetPos(NvPlayerRef, S.Cell, S.World, SxF_SxFar, FVector::ZeroVector); G.bPlayerMoving = true; G.bPlayerRunning = true;
                    for (int32 SxF = 0; SxF < 60 * 5; ++SxF) { NvTickPackages(G, 1.f / 60.f); SxF_SxRun2 += !S.MoveVel.IsZero() && S.bMoveRun; }
                    Line(SxF_SxRun2 > 0, FString::Printf(TEXT("the player %.0f units off and running: Doc runs %.1f s of 5 s"), FVector::Dist(S.Pos, SxF_SxFar), SxF_SxRun2 / 60.f));
                }
                G.bPlayerMoving = false; G.bPlayerRunning = false; G.SetPos(NvPlayerRef, PlCell0, PlWorld0, PlPos0, FVector::ZeroVector);
                NvSetScriptPackage(G, Doc, 0); NvLeaveFurniture(G, Doc); G.MarkerReserved.Reset(); G.SetActiveRefs(TSet<int64>{ Doc });
            }
            else Line(true, TEXT("no Follow package that follows the player with no place (or no navmesh spot): no worked run"));
            // ---- escort (list 8: steps 17, 14, 13, 7): census, then Doc escorting the player to a place in his own house
            R += TEXT("\n== Escort (steps 17, 14, 13, 7) ==\n");
            int32 SxK_SxEsc = 0, SxK_SxEscPlayer = 0, SxK_SxEscKind[4] = {}, SxK_SxEscDist = 0;
            for (int64 Id : Packs)
            {
                const auto* P = Package(G, Id); if (!P || P->Data.PackageType != 2) continue;
                ++SxK_SxEsc; SxK_SxEscDist += P->Data.EscortDistance.IsSet();
                if (P->Data.Target1.Num() && P->Data.Target1[0].Type >= 0 && P->Data.Target1[0].Type < 4) ++SxK_SxEscKind[P->Data.Target1[0].Type];
                SxK_SxEscPlayer += P->Data.Target1.Num() && P->Data.Target1[0].Type == 0 && P->Data.Target1[0].Value == uint32(NvPlayerRef);
            }
            Line(SxK_SxEsc > 0, FString::Printf(TEXT("%d Escort packages: target kind reference %d, object id %d, object type %d, linked reference %d; %d escort the player; %d with an escort distance (PKE2)"),
                SxK_SxEsc, SxK_SxEscKind[0], SxK_SxEscKind[1], SxK_SxEscKind[2], SxK_SxEscKind[3], SxK_SxEscPlayer, SxK_SxEscDist));
            {   // made-up escort package: Doc escorts the player from his place to a navmesh point 500 units off (the package place: near editor location is not used, a reference is)
                FPackageData SxK_SxE; SxK_SxE.Data.PackageType = 2; SxK_SxE.Data.GeneralFlags = 0; SxK_SxE.Data.EscortDistance = 200u;
                NvForms::FPackage::FTarget SxK_SxT; SxK_SxT.Type = 0; SxK_SxT.Value = uint32(NvPlayerRef); SxK_SxE.Data.Target1.Add(SxK_SxT);
                FVector SxK_SxGoal;
                const int64 SxK_SxMarker = [&]() { for (const int64 Id : SxActive) { const FNvRefState& M = G.Ref(Id); if (IsMarker(M) && FVector::Dist(M.Pos, SxHome.GamePosition) > 300.0) return Id; } return int64(0); }();
                if (SxK_SxMarker && NvNav::ClosePoint(G, { SxHome.GamePosition, SxHome.CellId, SxHome.WorldId }, 60.f, 120.f, SxK_SxGoal))
                {
                    NvForms::FPackage::FLoc SxK_SxL; SxK_SxL.Type = 0; SxK_SxL.Value = uint32(SxK_SxMarker); SxK_SxL.Radius = 100; SxK_SxE.Data.Location1.Add(SxK_SxL);
                    G.SetActiveRefs(SxActive);
                    FNvRefState& Pl = G.Ref(NvPlayerRef); const FVector PlPos0 = Pl.Pos; const int64 PlCell0 = Pl.Cell, PlWorld0 = Pl.World;
                    NvLeaveFurniture(G, Doc); G.SetPos(Doc, SxHome.CellId, SxHome.WorldId, SxHome.GamePosition, FVector::ZeroVector);
                    G.SetPos(NvPlayerRef, SxHome.CellId, SxHome.WorldId, SxK_SxGoal, FVector::ZeroVector);
                    NvSetScriptPackage(G, Doc, 0); FreshState(G, S); S.Escorted.Reset(); const int64 SxK_Pack0 = S.CurrentPackage; S.CurrentPackage = 0;   // the made-up package is not a record: no list clamps its step (Advance)
                    TArray<int32> SxK_SxSteps; int32 SxK_SxWait = 0, SxK_SxWalk = 0;
                    const TArray<int32>& SxK_SxList = ProcList(8);
                    for (int32 SxF = 0; SxF < 60 * 30 && S.PackageStep < SxK_SxList.Num() - 1; ++SxF)
                    {
                        MoverFrame(G, Doc, 1.f / 60.f);
                        const int32 Code = SxK_SxList[S.PackageStep];
                        if (SxK_SxSteps.IsEmpty() || SxK_SxSteps.Last() != Code) SxK_SxSteps.Add(Code);
                        if (Code == 17) EscortSelectTarget(G, Doc, SxK_SxE); else if (Code == 14) ActivateActorStep(G, Doc, SxK_SxE, 1.f / 60.f); else if (Code == 13) WaitStep(G, Doc, SxK_SxE); else if (Code == 7) EscortStep(G, Doc, SxK_SxE, 1.f / 60.f);
                        SxK_SxWalk += !S.MoveVel.IsZero();
                        // the player walks along behind him while he is more than 150 units off the player
                        if (FVector::Dist(G.Ref(NvPlayerRef).Pos, S.Pos) > 150.0) { const FVector Dir = (S.Pos - G.Ref(NvPlayerRef).Pos).GetSafeNormal2D(); G.Ref(NvPlayerRef).Pos += Dir * 2.0; } else ++SxK_SxWait;
                    }
                    FString SxK_SxPath; for (const int32 C : SxK_SxSteps) SxK_SxPath += FString::Printf(TEXT(" %d"), C);
                    const bool bSxDone = SxK_SxList.IsValidIndex(S.PackageStep) && SxK_SxList[S.PackageStep] == 54;
                    Line(bSxDone && SxK_SxSteps.Contains(7), FString::Printf(TEXT("made-up Escort package (target the player, place the marker %08X): steps%s; done %s, Doc %.0f units from the marker after walking %.1f s"),
                        uint32(SxK_SxMarker), *SxK_SxPath, bSxDone ? TEXT("yes") : TEXT("no"), FVector::Dist(S.Pos, G.Ref(SxK_SxMarker).Pos), SxK_SxWalk / 60.f));
                    NvEndConversation(G);                                                  // step 14 activates the player: a talk may have started
                    G.SetPos(NvPlayerRef, PlCell0, PlWorld0, PlPos0, FVector::ZeroVector);
                    S.CurrentPackage = SxK_Pack0; FreshState(G, S); NvLeaveFurniture(G, Doc); G.SetActiveRefs(TSet<int64>{ Doc });
                }
                else Line(true, TEXT("no marker away from Doc's place (or no navmesh spot): no worked escort run"));
            }
            // ---- acquire (step 3): census, then Doc takes a loose item in his house (a made-up Find package: object id = the item's base, count 1)
            R += TEXT("\n== Acquire (step 3) ==\n");
            {
                int32 SxA_N = 0, SxA_L26 = 0, SxA_L3 = 0, SxA_L2 = 0, SxA_Kind[4] = {};
                for (int64 Id : Packs)
                {
                    const auto* P = Package(G, Id); if (!P || P->Data.PackageType != 0) continue;
                    ++SxA_N; const int32 L = ProcIndex(G, P->Data, 0); SxA_L26 += L == 26; SxA_L3 += L == 3; SxA_L2 += L == 2;
                    if (P->Data.Target1.Num() && P->Data.Target1[0].Type >= 0 && P->Data.Target1[0].Type < 4) ++SxA_Kind[P->Data.Target1[0].Type];
                }
                Line(SxA_N > 0, FString::Printf(TEXT("%d Find packages: list 26 (travel, acquire, wander) %d, list 3 (travel, acquire) %d, list 2 (travel, activate) %d; target kind reference %d, object id %d, object type %d, linked reference %d"),
                    SxA_N, SxA_L26, SxA_L3, SxA_L2, SxA_Kind[0], SxA_Kind[1], SxA_Kind[2], SxA_Kind[3]));
                int64 SxA_Item = 0;
                for (const int64 Id : SxActive)
                {
                    const FNvRefState& I = G.Ref(Id);
                    if (I.bLoaded && !I.bDeleted && !I.bDisabled && !I.bDynamic && (I.BaseSig == TEXT("MISC") || I.BaseSig == TEXT("ALCH")) && I.Cell == SxHome.CellId && I.World == SxHome.WorldId
                        && FVector::Dist(I.Pos, SxHome.GamePosition) < 1500.0 && IsAnOwner(G, I, Doc, false)) { SxA_Item = Id; break; }
                }
                if (SxA_Item)
                {
                    FNvRefState& Item = G.Ref(SxA_Item); const int64 SxA_Base = Item.Base;
                    FPackageData SxA_P; SxA_P.Data.PackageType = 0; SxA_P.Data.GeneralFlags = 0;
                    NvForms::FPackage::FTarget SxA_T; SxA_T.Type = 1; SxA_T.Value = uint32(SxA_Base); SxA_T.CountOrDistance = 1; SxA_P.Data.Target1.Add(SxA_T);
                    NvForms::FPackage::FLoc SxA_L; SxA_L.Type = 2; SxA_L.Radius = 0; SxA_P.Data.Location1.Add(SxA_L);   // near current location, no radius (the search uses fAIAcquireObjectDistance)
                    G.SetActiveRefs(SxActive);
                    NvLeaveFurniture(G, Doc); G.SetPos(Doc, SxHome.CellId, SxHome.WorldId, SxHome.GamePosition, FVector::ZeroVector);
                    NvSetScriptPackage(G, Doc, 0); FreshState(G, S); const int64 SxA_Pack0 = S.CurrentPackage; S.CurrentPackage = 0;   // a made-up package: no list clamps its step (Advance)
                    S.PackageStep = 1;                                                     // list 26: 0 travel, 1 acquire, 2 wander, 3 done
                    const int32 SxA_Had = G.ItemCount(Doc, SxA_Base), SxA_List = ProcIndex(G, SxA_P.Data, 0);
                    int32 SxA_F = 0, SxA_Walk = 0; float SxA_Near = 1e9f;
                    for (; SxA_F < 60 * 30 && S.PackageStep == 1; ++SxA_F)
                    {
                        MoverFrame(G, Doc, 1.f / 60.f); AcquireStep(G, Doc, SxA_P, 1.f / 60.f);
                        SxA_Walk += !S.MoveVel.IsZero(); SxA_Near = FMath::Min(SxA_Near, float(FVector::Dist(S.Pos, Item.Pos)));
                    }
                    const int32 SxA_Now = G.ItemCount(Doc, SxA_Base);
                    const bool bSxA = SxA_List == 26 && S.PackageStep == 2 && SxA_Now == SxA_Had + RefCount(Item) && Item.bDeleted && !S.Acquiring && HasAcquired(G, Doc, SxA_P.Data, 1);
                    Line(bSxA, FString::Printf(TEXT("made-up Find package (object id %08X = the base of %08X, count 1; list %d): step %d after %.1f s (walked %.1f s, came within %.0f units); Doc holds %d (had %d); the item %s"),
                        uint32(SxA_Base), uint32(SxA_Item), SxA_List, S.PackageStep, SxA_F / 60.f, SxA_Walk / 60.f, SxA_Near, SxA_Now, SxA_Had, Item.bDeleted ? TEXT("left the world") : TEXT("is still there")));
                    {   // the held count moves the step on at once: list 26 -> SetProcessTarget(+2)
                        S.PackageStep = 1; AcquireStep(G, Doc, SxA_P, 1.f / 60.f);
                        Line(S.PackageStep == 3, FString::Printf(TEXT("holding the count already: the acquire step goes from 1 to %d (list 26: +2)"), S.PackageStep));
                    }
                    G.AddItem(Doc, SxA_Base, SxA_Had - SxA_Now); Item.bDeleted = false; Item.bDisabled = false; G.Changed(SxA_Item, ENvRefChange::Deleted);
                    S.CurrentPackage = SxA_Pack0; FreshState(G, S); NvLeaveFurniture(G, Doc); G.SetActiveRefs(TSet<int64>{ Doc });
                }
                else Line(true, TEXT("no unowned (or Doc's) loose MISC / ALCH item near Doc's place: no worked acquire run"));
            }
            // ---- procedure 13 (wait), the branches other than the talk: a Find for an NPC (list 22), in combat, a Follow with a second place (list 7)
            R += TEXT("\n== Procedure 13 (wait) ==\n");
            {
                const int64 SxW_Pack0 = S.CurrentPackage; NvSetScriptPackage(G, Doc, 0); FreshState(G, S); S.CurrentPackage = 0;
                const double SxW_Hour0 = G.GameHour;
                FPackageData SxW_F; SxW_F.Data.PackageType = 0; NvForms::FPackage::FTarget SxW_T; SxW_T.Type = 0; SxW_T.Value = uint32(NvPlayerRef); SxW_F.Data.Target1.Add(SxW_T);
                const int32 SxW_L = ProcIndex(G, SxW_F.Data, 0);
                S.PackageStep = 2; S.PackageTarget = NvPlayerRef; S.ExploreStart = float(G.GameHour);
                WaitStep(G, Doc, SxW_F); const int32 SxW_A = S.PackageStep;
                G.GameHour += 0.3; S.PackageTarget = NvPlayerRef; WaitStep(G, Doc, SxW_F); const int32 SxW_B = S.PackageStep;
                Line(SxW_L == 22 && SxW_A == 2 && SxW_B == 1 && S.ExploreStart == float(G.GameHour), FString::Printf(TEXT("Find for the player (list %d): step 13 waits (index %d), 0.3 game hours later (fAIConversationExploreTime 0.25) it goes back to activate (index %d)"), SxW_L, SxW_A, SxW_B));
                G.GameHour = SxW_Hour0;
                S.PackageStep = 2; S.bInCombat = true; WaitStep(G, Doc, SxW_F); const int32 SxW_C = S.PackageStep; S.bInCombat = false;
                Line(SxW_C == 3, FString::Printf(TEXT("in combat, step 13 moves on by one (exe 0x008f0c0a): index 2 -> %d"), SxW_C));
                const int64 SxW_Marker = [&]() { for (const int64 Id : SxActive) if (IsMarker(G.Ref(Id))) return Id; return int64(0); }();
                if (SxW_Marker)
                {
                    FPackageData SxW_P; SxW_P.Data.PackageType = 1; SxW_P.Data.Target1.Add(SxW_T); SxW_P.Data.FollowTriggerRadius = 200.f;
                    NvForms::FPackage::FLoc SxW_Lc; SxW_Lc.Type = 0; SxW_Lc.Value = uint32(SxW_Marker); SxW_P.Data.Location2.Add(SxW_Lc);
                    FNvRefState& Pl = G.Ref(NvPlayerRef); const FVector PlPos0 = Pl.Pos; const int64 PlCell0 = Pl.Cell, PlWorld0 = Pl.World; const FNvRefState& Mk = G.Ref(SxW_Marker);
                    G.SetPos(NvPlayerRef, Mk.Cell, Mk.World, Mk.Pos + FVector(1000, 0, 0), FVector::ZeroVector);
                    S.PackageStep = 1; S.PackageTarget = NvPlayerRef; WaitStep(G, Doc, SxW_P); const int32 SxW_D = S.PackageStep;
                    G.SetPos(NvPlayerRef, Mk.Cell, Mk.World, Mk.Pos + FVector(100, 0, 0), FVector::ZeroVector);
                    S.PackageTarget = NvPlayerRef; WaitStep(G, Doc, SxW_P); const int32 SxW_E = S.PackageStep;
                    Line(ProcIndex(G, SxW_P.Data, 0) == 7 && SxW_D == 1 && SxW_E == 2, FString::Printf(TEXT("Follow with a second place (list 7, trigger radius 200): the player 1000 units off the place -> index %d; 100 off -> index %d"), SxW_D, SxW_E));
                    G.SetPos(NvPlayerRef, PlCell0, PlWorld0, PlPos0, FVector::ZeroVector);
                }
                else Line(true, TEXT("no marker near Doc: no Follow wait run"));
                S.CurrentPackage = SxW_Pack0; FreshState(G, S);
            }
        }
        else Line(false, TEXT("no Sandbox package with an editor location and no flags was found for the worked run"));
    }
    R += TEXT("\nUNPROVEN rows of this area:");
    for (const FNvUnproven::FRow& Row : FNvUnproven::All()) if (Row.Area == TEXT("AI")) R += FString::Printf(TEXT("\n  - %s -- %s"), *Row.What, *Row.Searched);
    R += FString::Printf(TEXT("\n\nNEW VEGAS CHECK Packages %s  (%.1fs)\n"), bOk ? TEXT("PASS") : TEXT("FAIL"), FPlatformTime::Seconds() - T0);
    Report = R;
    return bOk;
}
static FNvCheck GPackagesCheck(TEXT("Packages"), &CheckPackages);
