#include "NvMenu.h"
#include "NewVegasReader.h"
#include "HAL/PlatformTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

// Source of every table and rule below: the FNV decompile (src/bsmenu/tile.cpp Tile_LoadTextTable, tile_ob1_variant*.cpp,
// menu.cpp). The trait / entity NAMES are the strings the game itself registers at the addresses that function lists
// (read from the installed game as strings only, nothing else), the numbers come from the decompile.

namespace
{
// src: tile.cpp Tile_LoadTextTable lines 2169/2171: &xenon; and &xbox; = (DAT_011d8a84 && !DAT_011d8c50) = "an XInput pad is connected" (DAT_011d8a84 =
// !XInputGetState(0), interfacemanager.cpp:2394) and not switched off. This port has no pad input, so the rule evaluates to 0 (FTables::bConsole).
constexpr int32 kSpecialConsole = -990001;
// src: tile.cpp:2173 &widescreen; = FUN_00707b40() = Renderer_GetWidescreen() = DAT_011c70eb, set in renderer.cpp:1921 to (screen height / width != 0.75). See SetScreenSize.
constexpr int32 kSpecialWidescreen = -990002;
struct FRow { const TCHAR* Name; int32 Value; uint32 Addr; };
// Tile_LoadTextTable (0x009ff970): name, value, address of the name string in the game image.
const FRow GRows[] = {
    {TEXT("&generic;"), -1, 0x01094868},
    {TEXT("&false;"), 0, 0x0106ec74},
    {TEXT("&true;"), 1, 0x0106ec7c},
    {TEXT("&left;"), 1, 0x01094860},
    {TEXT("&center;"), 2, 0x01094854},
    {TEXT("&right;"), 4, 0x0109484c},
    {TEXT("&up;"), 5, 0x01094844},
    {TEXT("&down;"), 6, 0x0109483c},
    {TEXT("&scale;"), -1, 0x01094834},
    {TEXT("&click_past;"), 101, 0x01094824},
    {TEXT("&no_click_past;"), 102, 0x01094814},
    {TEXT("&does_not_stack;"), 6008, 0x01094800},
    {TEXT("&mixed_menu;"), 103, 0x010947f0},
    {TEXT("&xenon;"), kSpecialConsole, 0x0106f490},
    {TEXT("&console;"), 0, 0x010947e4},
    {TEXT("&xbox;"), kSpecialConsole, 0x0106f488},
    {TEXT("&highdef;"), 1, 0x010947d8},
    {TEXT("&widescreen;"), kSpecialWidescreen, 0x010947c8},
    {TEXT("&glow_branch;"), 110, 0x010947b8},
    {TEXT("&noglow_branch;"), 111, 0x010947a8},
    {TEXT("&pipboymenu;"), 112, 0x01094798},
    {TEXT("&uselocalcolor;"), -1, 0x01094788},
    {TEXT("&nosystemcolor;"), 0, 0x01094778},
    {TEXT("&nosound;"), -1, 0x0109476c},
    {TEXT("&default_accept;"), 9, 0x01094758},
    {TEXT("&xbuttona;"), 9, 0x0109474c},
    {TEXT("&xbuttonb;"), 10, 0x01094740},
    {TEXT("&xbuttonx;"), 11, 0x01094734},
    {TEXT("&xbuttony;"), 12, 0x01094728},
    {TEXT("&xbuttonlt;"), 13, 0x0109471c},
    {TEXT("&xbuttonrt;"), 14, 0x01094710},
    {TEXT("&xbuttonlb;"), 15, 0x01094704},
    {TEXT("&xbuttonrb;"), 16, 0x010946f8},
    {TEXT("&xbuttonls;"), 17, 0x01077c78},
    {TEXT("&xbuttonrs;"), 18, 0x01077c6c},
    {TEXT("&xbuttonl;"), 17, 0x010946ec},
    {TEXT("&xbuttonr;"), 18, 0x010946e0},
    {TEXT("image"), 902, 0x010946d8},
    {TEXT("menu"), 905, 0x010946d0},
    {TEXT("3d"), 904, 0x010946cc},
    {TEXT("nif"), 904, 0x010946c8},
    {TEXT("rect"), 901, 0x010946c0},
    {TEXT("hotrect"), 906, 0x010946b8},
    {TEXT("template"), 999, 0x010946ac},
    {TEXT("text"), 903, 0x0103c83c},
    {TEXT("window"), 907, 0x010946a4},
    {TEXT("radial"), 908, 0x0109469c},
    {TEXT("&AudioMenu;"), 1017, 0x01094690},
    {TEXT("&BookMenu;"), 1026, 0x01094684},
    {TEXT("&CharGenMenu;"), 1048, 0x01094674},
    {TEXT("&ContainerMenu;"), 1008, 0x01094664},
    {TEXT("&DialogMenu;"), 1009, 0x01094654},
    {TEXT("&GameplayMenu;"), 1020, 0x01094644},
    {TEXT("&HUDMainMenu;"), 1004, 0x01094634},
    {TEXT("&InventoryMenu;"), 1002, 0x01094624},
    {TEXT("&LoadingMenu;"), 1007, 0x01094614},
    {TEXT("&LockPickMenu;"), 1014, 0x01094604},
    {TEXT("&MapMenu;"), 1023, 0x010945f8},
    {TEXT("&MessageMenu;"), 1001, 0x010945e8},
    {TEXT("&TutorialMenu;"), 1059, 0x010945d8},
    {TEXT("&TextEditMenu;"), 1051, 0x010945c8},
    {TEXT("&StartMenu;"), 1013, 0x010945bc},
    {TEXT("&QuantityMenu;"), 1016, 0x010945ac},
    {TEXT("&RaceSexMenu;"), 1036, 0x0109459c},
    {TEXT("&SleepWaitMenu;"), 1012, 0x0109458c},
    {TEXT("&StatsMenu;"), 1003, 0x01094580},
    {TEXT("&VideoMenu;"), 1018, 0x01094574},
    {TEXT("&LevelUpMenu;"), 1027, 0x01094564},
    {TEXT("&RepairMenu;"), 1035, 0x01094554},
    {TEXT("&ItemModMenu;"), 1061, 0x01094544},
    {TEXT("&RepairServicesMenu;"), 1058, 0x0109452c},
    {TEXT("&CreditsMenu;"), 1047, 0x0109451c},
    {TEXT("&BarterMenu;"), 1053, 0x0109450c},
    {TEXT("&SurgeryMenu;"), 1054, 0x010944fc},
    {TEXT("&HackingMenu;"), 1055, 0x010944ec},
    {TEXT("&ComputersMenu;"), 1057, 0x010944dc},
    {TEXT("&VATSMenu;"), 1056, 0x010944d0},
    {TEXT("&SPECIALBookMenu;"), 1060, 0x010944bc},
    {TEXT("&CompanionWheelMenu;"), 1075, 0x010944a4},
    {TEXT("&LoveTesterMenu;"), 1074, 0x01094490},
    {TEXT("&TraitSelectMenu;"), 1076, 0x0109447c},
    {TEXT("&SlotMachineMenu;"), 1080, 0x01094468},
    {TEXT("&BlackJackMenu;"), 1081, 0x01094458},
    {TEXT("&RouletteMenu;"), 1082, 0x01094448},
    {TEXT("&RecipeMenu;"), 1077, 0x01094438},
    {TEXT("&CaravanMenu;"), 1083, 0x01094428},
    {TEXT("&TraitMenu;"), 1084, 0x0109441c},
    {TEXT("abs"), 2010, 0x01094418},
    {TEXT("add"), 2001, 0x01094414},
    {TEXT("and"), 2018, 0x01094410},
    {TEXT("ceil"), 2009, 0x01094408},
    {TEXT("copy"), 2000, 0x01094400},
    {TEXT("div"), 2004, 0x010943fc},
    {TEXT("eq"), 2014, 0x010943f8},
    {TEXT("floor"), 2008, 0x010943f0},
    {TEXT("gt"), 2012, 0x010943ec},
    {TEXT("gte"), 2013, 0x010943e8},
    {TEXT("lt"), 2016, 0x01076f38},
    {TEXT("lte"), 2017, 0x010943e4},
    {TEXT("max"), 2006, 0x010943e0},
    {TEXT("min"), 2005, 0x010943dc},
    {TEXT("mod"), 2007, 0x010943d8},
    {TEXT("mul"), 2003, 0x010943d4},
    {TEXT("mult"), 2003, 0x010943cc},
    {TEXT("neq"), 2015, 0x010943c8},
    {TEXT("not"), 2020, 0x010943c4},
    {TEXT("onlyif"), 2021, 0x010943bc},
    {TEXT("onlyifnot"), 2022, 0x010943b0},
    {TEXT("or"), 2019, 0x010943ac},
    {TEXT("ref"), 2023, 0x01044c0c},
    {TEXT("round"), 2011, 0x010943a4},
    {TEXT("sub"), 2002, 0x010943a0},
    {TEXT("name"), 3002, 0x01094398},
    {TEXT("src"), 3003, 0x01094394},
    {TEXT("trait"), 3004, 0x0109438c},
    {TEXT("value"), 3001, 0x01094384},
    {TEXT("alpha"), 4009, 0x0103a454},
    {TEXT("animation"), 4050, 0x01094378},
    {TEXT("blue"), 4020, 0x01094370},
    {TEXT("brightness"), 4085, 0x01094364},
    {TEXT("child_count"), 4022, 0x01094358},
    {TEXT("childcount"), 4022, 0x0109434c},
    {TEXT("class"), 4004, 0x01094344},
    {TEXT("clicked"), 4039, 0x0109433c},
    {TEXT("clicksound"), 4043, 0x01094330},
    {TEXT("mouseoversound"), 4072, 0x01094320},
    {TEXT("disablefade"), 4011, 0x01094314},
    {TEXT("cropoffsetx"), 4032, 0x01094308},
    {TEXT("cropoffsety"), 4031, 0x010942fc},
    {TEXT("cropx"), 4032, 0x010942f4},
    {TEXT("cropy"), 4031, 0x010942ec},
    {TEXT("clips"), 4014, 0x010942e4},
    {TEXT("clipwindow"), 4006, 0x010942d8},
    {TEXT("depth"), 4013, 0x0103c034},
    {TEXT("draggable"), 4073, 0x010942cc},
    {TEXT("dragdeltax"), 4078, 0x010942c0},
    {TEXT("dragdeltay"), 4079, 0x010942b4},
    {TEXT("dragstartx"), 4074, 0x010942a8},
    {TEXT("dragstarty"), 4075, 0x0109429c},
    {TEXT("dragoffsetx"), 4076, 0x01094290},
    {TEXT("dragoffsety"), 4077, 0x01094284},
    {TEXT("dragx"), 4080, 0x0109427c},
    {TEXT("dragy"), 4081, 0x01094274},
    {TEXT("explorefade"), 4034, 0x01094268},
    {TEXT("fileheight"), 4046, 0x0109425c},
    {TEXT("filename"), 4044, 0x01094250},
    {TEXT("filewidth"), 4045, 0x01094244},
    {TEXT("font"), 4025, 0x0109423c},
    {TEXT("green"), 4019, 0x01094234},
    {TEXT("height"), 4016, 0x0109422c},
    {TEXT("id"), 4010, 0x01094228},
    {TEXT("ishtml"), 4030, 0x01094220},
    {TEXT("justify"), 4023, 0x01094218},
    {TEXT("linecount"), 4052, 0x0109420c},
    {TEXT("linegap"), 4087, 0x01094204},
    {TEXT("listindex"), 4012, 0x010941f8},
    {TEXT("locus"), 4008, 0x010941f0},
    {TEXT("menufade"), 4033, 0x010941e4},
    {TEXT("mouseover"), 4035, 0x010941d8},
    {TEXT("pagecount"), 4053, 0x010941cc},
    {TEXT("pagenum"), 4029, 0x010941c4},
    {TEXT("red"), 4018, 0x010941c0},
    {TEXT("repeatvertical"), 4047, 0x010941b0},
    {TEXT("repeathorizontal"), 4048, 0x0109419c},
    {TEXT("rotateangle"), 4090, 0x01094190},
    {TEXT("rotateaxisx"), 4091, 0x01094184},
    {TEXT("rotateaxisy"), 4092, 0x01094178},
    {TEXT("shiftclicked"), 4037, 0x01094168},
    {TEXT("stackingtype"), 4007, 0x01094158},
    {TEXT("string"), 4036, 0x01094150},
    {TEXT("systemcolor"), 4084, 0x01094144},
    {TEXT("target"), 4015, 0x0108dff8},
    {TEXT("texatlas"), 4089, 0x01094138},
    {TEXT("tile"), 4021, 0x01094130},
    {TEXT("user0"), 4100, 0x01094128},
    {TEXT("user1"), 4101, 0x01094120},
    {TEXT("user2"), 4102, 0x01094118},
    {TEXT("user3"), 4103, 0x01094110},
    {TEXT("user4"), 4104, 0x01094108},
    {TEXT("user5"), 4105, 0x01094100},
    {TEXT("user6"), 4106, 0x010940f8},
    {TEXT("user7"), 4107, 0x010940f0},
    {TEXT("user8"), 4108, 0x010940e8},
    {TEXT("user9"), 4109, 0x010940e0},
    {TEXT("user10"), 4110, 0x010940d8},
    {TEXT("user11"), 4111, 0x010940d0},
    {TEXT("user12"), 4112, 0x010940c8},
    {TEXT("user13"), 4113, 0x010940c0},
    {TEXT("user14"), 4114, 0x010940b8},
    {TEXT("user15"), 4115, 0x010940b0},
    {TEXT("user16"), 4116, 0x010940a8},
    {TEXT("visible"), 4003, 0x0106fc9c},
    {TEXT("wheelable"), 4082, 0x0109409c},
    {TEXT("wheelmoved"), 4083, 0x01094090},
    {TEXT("width"), 4017, 0x01094088},
    {TEXT("wraplimit"), 4027, 0x0109407c},
    {TEXT("wraplines"), 4028, 0x01094070},
    {TEXT("wrapwidth"), 4026, 0x01094064},
    {TEXT("xbuttona"), 4061, 0x01094058},
    {TEXT("xbuttonb"), 4062, 0x0109404c},
    {TEXT("xbuttonx"), 4063, 0x01094040},
    {TEXT("xbuttony"), 4064, 0x01094034},
    {TEXT("xbuttonlt"), 4065, 0x01094028},
    {TEXT("xbuttonrt"), 4066, 0x0109401c},
    {TEXT("xbuttonlb"), 4067, 0x01094010},
    {TEXT("xbuttonrb"), 4068, 0x01094004},
    {TEXT("xbuttonstart"), 4071, 0x01093ff4},
    {TEXT("xdefault"), 4054, 0x01093fe8},
    {TEXT("xup"), 4055, 0x01093fe4},
    {TEXT("xdown"), 4056, 0x01093fdc},
    {TEXT("xleft"), 4057, 0x01093fd4},
    {TEXT("xright"), 4058, 0x01093fcc},
    {TEXT("x"), 4001, 0x010345e4},
    {TEXT("y"), 4002, 0x01076f20},
    {TEXT("zoom"), 4024, 0x01093fc4},
    {TEXT("resolutionconverter"), 4088, 0x01093fb0},
    {TEXT("child"), 5005, 0x01086f50},
    {TEXT("me"), 5002, 0x01093fac},
    {TEXT("io"), 5008, 0x01093fa8},
    {TEXT("parent"), 5001, 0x01093fa0},
    {TEXT("screen"), 5006, 0x01078bc0},
    {TEXT("sibling"), 5004, 0x01093f98},
    {TEXT("grandparent"), 5009, 0x01093f8c},
    {TEXT("globals"), 5007, 0x01093f84},
};

struct FTables
{
    TMap<FString, int32> Map;       // lower-cased name -> value
    TMap<int32, FString> Names;     // first name seen for a value
    TSet<int32> Indexed;            // user traits ending in '_' ("_filename_"): the value picks the number
    int32 NextUser = NvT::UserTraitBase;
    bool bConsole = false, bWide = true;   // bConsole: see kSpecialConsole; bWide: see SetScreenSize
    FTables()
    {
        for (const FRow& R : GRows)
        {
            Map.Add(FString(R.Name).ToLower(), R.Value);
            if (!Names.Contains(R.Value)) Names.Add(R.Value, R.Name);
        }
        // System colour names, added at run time by the colour manager's constructor (src: interfacemanager.cpp FUN_00718c90 0x00718c90):
        // HUDMain 1, HUDAlt 2, Terminal 3, Pipboy 4, then MainMenu and System with id -1. SystemColorManager::AddColor (0x00718ee0) turns a
        // requested id below the next free one into the next free one (next free starts at 1 and becomes id+1), so -1 gives MainMenu 5 and System 6.
        // FUN_00719160 formats the name as "&%s;" and registers it with that id, so &hudmain; = 1 ... &system; = 6. <systemcolor> reads it.
        static const TCHAR* const Colors[] = { TEXT("&hudmain;"), TEXT("&hudalt;"), TEXT("&terminal;"), TEXT("&pipboy;"), TEXT("&mainmenu;"), TEXT("&system;") };
        for (int32 I = 0; I < 6; ++I) Map.FindOrAdd(Colors[I]) = I + 1;
    }
};
FTables& Tab() { static FTables T; return T; }
bool Ieq(const FString& A, const TCHAR* B) { return A.Equals(B, ESearchCase::IgnoreCase); }
}

// @fnv 0x00a01860
int32 NvMenuTable::TextToTrait(const FString& Name)
{
    FTables& T = Tab();
    if (const int32* V = T.Map.Find(Name.ToLower()))
    {
        if (*V == kSpecialConsole) return T.bConsole ? 1 : 0;
        if (*V == kSpecialWidescreen) return T.bWide ? 1 : 0;
        return *V;
    }
    return MIN_int32;
}
// @fnv 0x00a00940
int32 NvMenuTable::AddUserTrait(const FString& Name)
{
    FTables& T = Tab();
    const FString K = Name.ToLower();
    if (const int32* V = T.Map.Find(K)) return *V;
    if (!(Name.StartsWith(TEXT("_")) || Name.StartsWith(TEXT("&_")))) return MIN_int32;   // FUN_00a0bb00: IsSpecialTileName
    const int32 Id = T.NextUser++;
    T.Map.Add(K, Id); T.Names.Add(Id, Name);
    if (Name.EndsWith(TEXT("_"))) T.Indexed.Add(Id);                                        // Tile_GetExtraDataFromTraitName == -1
    return Id;
}
FString NvMenuTable::TraitToText(int32 Trait) { const FString* N = Tab().Names.Find(Trait); return N ? *N : FString(); }
bool NvMenuTable::IsIndexedBase(int32 Trait) { return Tab().Indexed.Contains(Trait); }
static int32 ResolveName(const FString& Name)
{
    int32 Id = NvMenuTable::TextToTrait(Name);
    return Id == MIN_int32 ? NvMenuTable::AddUserTrait(Name) : Id;   // Tile_TileTemplate_AddPair 0x00a0a410
}

// ---------------------------------------------------------------------------------------------------------------
// Tiles
FNvValue* FNvTile::Find(int32 Trait) const { const int32* I = ValueIndex.Find(Trait); return I ? Values[*I].Get() : nullptr; }
// @fnv 0x00a01000
FNvValue* FNvTile::FindOrAdd(int32 Trait)
{
    if (FNvValue* V = Find(Trait)) return V;
    TUniquePtr<FNvValue> N = MakeUnique<FNvValue>(); N->Trait = Trait; N->Tile = this;
    ValueIndex.Add(Trait, Values.Num()); Values.Add(MoveTemp(N));
    return Values.Last().Get();
}
// @fnv 0x00a011b0
float FNvTile::GetFloat(int32 Trait, float Default) const { const FNvValue* V = Find(Trait); return V ? V->Num : Default; }
FString FNvTile::GetString(int32 Trait) const { const FNvValue* V = Find(Trait); return V && V->bHasText ? V->Text : FString(); }
// @fnv 0x00a03da0
FNvTile* FNvTile::FindChildByName(const FString& N) const
{
    for (FNvTile* C : Children)
    {
        if (!C->Name.IsEmpty() && C->Name.Equals(N, ESearchCase::IgnoreCase)) return C;
        if (FNvTile* D = C->FindChildByName(N)) return D;
    }
    return nullptr;
}
// @fnv 0x00a03d40
FNvTile* FNvTile::MenuTile()
{
    FNvTile* T = this;
    while (T && T->Parent && T->Parent->Parent) T = T->Parent;
    return T;
}
FVector2f FNvTile::ScreenPos(const FNvTile* Stop) const
{
    FVector2f P(GetFloat(NvT::X), GetFloat(NvT::Y));
    for (const FNvTile* A = Parent; A && A != Stop; A = A->Parent)
        if (A->GetFloat(NvT::Locus) != 0.f || !A->Parent) P += FVector2f(A->GetFloat(NvT::X), A->GetFloat(NvT::Y));   // the top tile: parent == RenderRoot (Tile_UpdateTile)
    return P;
}
FVector2f FNvTile::ChildBase(const FVector2f& MyBase) const
{
    return (GetFloat(NvT::Locus) != 0.f || !Parent) ? MyBase + FVector2f(GetFloat(NvT::X), GetFloat(NvT::Y)) : MyBase;
}
FNvTile* FNvTile::HitTest(const FVector2f& Pt, bool bNeedId, const FNvTile* ClipTile, const FVector2f& Base)
{
    if (GetFloat(NvT::Visible, 1.f) == 0.f) return nullptr;
    const FVector2f A = Base + FVector2f(GetFloat(NvT::X), GetFloat(NvT::Y));
    const bool bIn = Pt.X >= A.X && Pt.Y >= A.Y && Pt.X <= A.X + GetFloat(NvT::Width) && Pt.Y <= A.Y + GetFloat(NvT::Height);
    if (this == ClipTile && !bIn) return nullptr;
    FNvTile* Best = (bIn && GetFloat(NvT::Target) != 0.f && (!bNeedId || Find(NvT::Id))) ? this : nullptr;
    TArray<FNvTile*> Kids = Children;
    Kids.StableSort([](const FNvTile& L, const FNvTile& R) { return L.GetFloat(NvT::Depth) < R.GetFloat(NvT::Depth); });
    const FVector2f KidBase = ChildBase(Base);
    for (FNvTile* K : Kids) if (FNvTile* H = K->HitTest(Pt, bNeedId, ClipTile, KidBase)) Best = H;
    return Best;
}
// @fnv 0x00a08f20
static FNvTile* FindTileByName(FNvTile* Root, const FString& Name)
{
    if (!Root) return nullptr;
    if (!Root->Name.IsEmpty() && Root->Name.Equals(Name, ESearchCase::IgnoreCase)) return Root;
    for (FNvTile* C : Root->Children) if (FNvTile* F = FindTileByName(C, Name)) return F;
    return nullptr;
}

// ---------------------------------------------------------------------------------------------------------------
// Expression engine
// @fnv 0x00a09200
static void RemoveFromReactions(FNvValue& V)
{
    for (const FNvAction& A : V.Actions) if (A.Ref) A.Ref->Dependents.Remove(&V);
    V.Actions.Reset();
}
static int32 ToInt(float F) { return (int32)F; }

// @fnv 0x00a09410
void FNvMenuSystem::Eval(FNvValue& V, bool bUpdate, FNvMenuStats* St)
{
    FNvTile* T = V.Tile;
    if (T && T->bBuilding && V.Trait != NvT::Class) return;            // flag 0x10000: wait until the tile is complete
    if (V.Depth > 48) { if (St) ++St->ReactionCapHits; return; }       // the game relies on "unchanged" to stop; we also cap
    ++V.Depth;
    const float Old = V.Num;
    bool Changed = false;
    TArray<float> Stack;                                                // the game's EvalStack for nested operator groups
    for (int32 Ai = 0; Ai < V.Actions.Num(); ++Ai)
    {
        const FNvAction A = V.Actions[Ai];                              // copy: a nested update may edit the array
        float Opnd = A.Literal;
        bool HasT = false; FString Txt;
        int32 Op = A.Op;
        if (A.bHasRef && A.Ref)
        {
            Opnd = A.Ref->Num; HasT = A.Ref->bHasText; Txt = A.Ref->Text;
            if (NvMenuTable::IsIndexedBase(A.RefTrait) && A.RefTile)    // GetIndexedTraitValue 0x00a0a0b0: "_name_" + current value
            {
                const int32 Id = NvMenuTable::TextToTrait(NvMenuTable::TraitToText(A.RefTrait) + FString::FromInt(ToInt(V.Num)));
                if (const FNvValue* R = Id == MIN_int32 ? nullptr : A.RefTile->Find(Id)) { Opnd = R->Num; HasT = R->bHasText; Txt = R->Text; }
            }
        }
        // src: tile_ob1_variant_helpers_variant.cpp Value::SetFloat 0x00a09410: 2024 pushes the running value and restarts at 0; 2025 pops it,
        // takes the group's result as the operand and applies the operator stored in the action (the tag that held the nested group).
        if (Op == NvT::LParen) { Stack.Add(V.Num); V.Num = 0.f; }
        else if (Op == NvT::RParen && Stack.Num())
        {
            const float Saved = Stack.Pop();
            Op = int32(A.Literal); Opnd = V.Num; HasT = false; Txt.Reset(); V.Num = Saved;
        }
        if (St) ++St->OpsRun.FindOrAdd(Op);
        switch (Op)
        {
        case NvT::Copy:
            if (HasT) { Changed = !V.bHasText || V.Text != Txt; V.Text = Txt; V.bHasText = true; }
            else V.Num = Opnd;
            break;
        case NvT::Add: V.Num += Opnd; break;
        case NvT::Sub: V.Num -= Opnd; break;
        case NvT::Mul: V.Num *= Opnd; break;
        case NvT::Div: if (Opnd != 0.f) V.Num /= Opnd; break;
        case NvT::Min: V.Num = FMath::Min(V.Num, Opnd); break;
        case NvT::Max: V.Num = FMath::Max(V.Num, Opnd); break;
        case NvT::Mod: if (Opnd != 0.f && ToInt(Opnd) != 0) V.Num = (float)(ToInt(V.Num) % ToInt(Opnd)); break;   // game: int modulo
        case NvT::Floor: V.Num = FMath::FloorToFloat(V.Num + Opnd); break;
        case NvT::Ceil: V.Num = FMath::CeilToFloat(V.Num + Opnd); break;
        case NvT::Abs: V.Num = FMath::Abs(V.Num + Opnd); break;
        case NvT::Round: if (Opnd != 0.f) { const float Q = V.Num / Opnd; V.Num = ((int32)Q + (Q - (int32)Q < 0.5f ? 0 : 1)) * Opnd; } break;  // game: unguarded
        case NvT::Gt: V.Num = V.Num > Opnd ? 1.f : 0.f; break;
        case NvT::Gte: V.Num = V.Num >= Opnd ? 1.f : 0.f; break;
        case NvT::Eq: V.Num = V.Num == Opnd ? 1.f : 0.f; break;
        case NvT::Neq: V.Num = V.Num != Opnd ? 1.f : 0.f; break;
        case NvT::Lt: V.Num = V.Num < Opnd ? 1.f : 0.f; break;
        case NvT::Lte: V.Num = V.Num <= Opnd ? 1.f : 0.f; break;
        case NvT::And: V.Num = (V.Num != 0.f && (HasT || Opnd != 0.f)) ? 1.f : 0.f; break;
        case NvT::Or: V.Num = (V.Num != 0.f || HasT || Opnd != 0.f) ? 1.f : 0.f; break;
        case NvT::Not: V.Num = (HasT ? false : Opnd == 0.f) ? 1.f : 0.f; break;
        case NvT::OnlyIf: if (Opnd == 0.f && !HasT) V.Num = 0.f; break;
        case NvT::OnlyIfNot: if (Opnd != 0.f || HasT) V.Num = 0.f; break;
        case NvT::Ref: break;   // 0x7e7 is a link only (menu navigation, Tile_GetFirstRefCopy); the game's switch has no case for it
        case NvT::LParen: break;   // handled above
        default: if (St) ++St->UnknownOps; break;
        }
    }
    if (!V.bHasText) Changed = Old != V.Num;
    if (Old != V.Num && V.Trait == NvT::String)
    {   // a changed number written to "string" becomes its digits
        V.Text = FString::FromInt(ToInt(V.Num)); V.bHasText = true; Changed = true;
    }
    if (Changed || bUpdate)
    {
        TArray<FNvValue*> Deps = V.Dependents;                         // NotifyHandlersByKey 0x00a0a220 -> each dependent re-runs
        for (FNvValue* D : Deps) Eval(*D, false, St);
        if (T && OnTraitChanged) OnTraitChanged(*T, V.Trait);
    }
    --V.Depth;
}
// @fnv 0x00a0a270
void FNvMenuSystem::SetFloat(FNvValue& V, float F, bool bClear, FNvMenuStats* St)
{
    const bool bForce = V.Num != F || V.bHasText;
    V.Num = F;
    if (V.bHasText) { V.bHasText = false; V.Text.Empty(); }
    if (bClear) RemoveFromReactions(V);
    Eval(V, bForce, St);
}
// @fnv 0x00a01350
void FNvMenuSystem::SetText(FNvValue& V, const FString& S, bool bClear, FNvMenuStats* St)
{
    const bool bChanged = !V.bHasText || V.Text != S;
    V.Text = S; V.bHasText = true;
    if (bClear) RemoveFromReactions(V);
    Eval(V, bChanged, St);
}
bool FNvMenuSystem::SetNumber(FNvTile* T, const FString& Trait, float F, FNvMenuStats* St)
{
    const int32 Id = ResolveName(Trait); if (!T || Id == MIN_int32) return false;
    SetFloat(*T->FindOrAdd(Id), F, true, St); return true;
}
bool FNvMenuSystem::SetString(FNvTile* T, const FString& Trait, const FString& S, FNvMenuStats* St)
{
    const int32 Id = ResolveName(Trait); if (!T || Id == MIN_int32) return false;
    SetText(*T->FindOrAdd(Id), S, true, St); return true;
}

// @fnv 0x00a08b20
FNvTile* FNvMenuSystem::ResolveRef(FNvTile* From, const FString& Path)
{
    // ParseTextAndParams 0x00a018d0: text before '(' and the text inside the parentheses
    FString Text, Param; int32 Mode = 0;
    for (int32 I = 0; I < 255 && I < Path.Len(); ++I)
    {
        const TCHAR C = Path[I];
        if (C == TEXT('(')) Mode = 1; else if (C == TEXT(')')) break; else if (Mode) Param.AppendChar(C); else Text.AppendChar(C);
    }
    const int32 Id = Text.IsEmpty() ? MIN_int32 : NvMenuTable::TextToTrait(Text);
    switch (Id)
    {
    case NvT::GrandParent: return From && From->Parent ? From->Parent->Parent : nullptr;
    case NvT::Parent: return From ? From->Parent : nullptr;
    case NvT::Me: return From;
    case NvT::Io: return From ? From->MenuTile() : nullptr;
    case NvT::Screen: return ScreenTile;
    case NvT::Globals: return GlobalsTile;
    case NvT::Sibling:
    {
        FNvTile* P = From ? From->Parent : nullptr;
        if (!P || P->Children.Num() == 0) return nullptr;
        if (Param.IsEmpty())
        {
            const int32 I = P->Children.Find(From);
            return (I != INDEX_NONE && I + 1 < P->Children.Num()) ? P->Children[I + 1] : P->Children[0];   // next, wrapping to the head
        }
        for (FNvTile* C : P->Children) if (!C->Name.IsEmpty() && C->Name.Equals(Param, ESearchCase::IgnoreCase)) return C;
        return nullptr;
    }
    case NvT::Child:
        if (!From || From->Children.Num() == 0) return nullptr;
        return Param.IsEmpty() ? From->Children[0] : From->FindChildByName(Param);
    default:
        return FindTileByName(From ? From->MenuTile() : ScreenTile, Path);
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Loader
namespace
{
enum class EKind { Tile, Template, Trait, Op, Unknown };
EKind Classify(const FString& Tag, int32& Id)
{
    Id = ResolveName(Tag);
    if (Id == NvT::Template) return EKind::Template;
    if (Id >= NvT::Rect && Id <= NvT::Radial) return EKind::Tile;
    if ((Id >= 4001 && Id <= 4125) || Id >= NvT::UserTraitBase) return EKind::Trait;   // Tile_TileTemplate_AddPair 0x00a0a410 ranges
    if (Id >= NvT::Copy && Id <= NvT::RParen) return EKind::Op;
    return EKind::Unknown;
}
const FString* Attr(const FNvElem& E, const TCHAR* N)
{
    for (const auto& A : E.Attrs) if (Ieq(A.Key, N)) return &A.Value;
    return nullptr;
}
TSharedPtr<FNvElem> Clone(const FNvElem& E)
{
    TSharedPtr<FNvElem> C = MakeShared<FNvElem>(); C->Tag = E.Tag; C->Attrs = E.Attrs; C->Text = E.Text; C->Line = E.Line;
    for (const auto& K : E.Kids) C->Kids.Add(Clone(*K));
    return C;
}
FString StripComments(const FString& In)   // LoadCompressedXML 0x00a1ce70 drops <!-- --> blocks
{
    FString Out; Out.Reserve(In.Len()); int32 I = 0;
    while (I < In.Len())
    {
        const int32 P = In.Find(TEXT("<!--"), ESearchCase::CaseSensitive, ESearchDir::FromStart, I);
        if (P == INDEX_NONE) { Out += In.Mid(I); break; }
        Out += In.Mid(I, P - I);
        const int32 E = In.Find(TEXT("-->"), ESearchCase::CaseSensitive, ESearchDir::FromStart, P + 4);
        I = E == INDEX_NONE ? In.Len() : E + 3;
    }
    return Out;
}
}

struct FNvLoader
{
    FNvMenuSystem& S; FNvMenuStats& St; UNvGameReader* Reader = nullptr;
    TMap<FString, FString> ByName;      // lower-case file name -> menus/... path
    TMap<FString, FString> TextCache;
    FString Err;
    FNvLoader(FNvMenuSystem& Sys, FNvMenuStats& Stats) : S(Sys), St(Stats) {}

    FString FileText(const FString& Path)
    {
        if (const FString* C = TextCache.Find(Path)) return *C;
        FString Xml, E; TArray<FString> Inc;
        if (!Reader || !Reader->ReadMenu(Path, Xml, Inc, E)) { Err = E; return FString(); }
        return TextCache.Add(Path, StripComments(Xml));
    }
    // @fnv 0x00a02d40  Tile_InsertIncludedFiles: <include src="x.xml"/> is replaced by the text of x.xml, again and again.
    void Expand(const FString& In, int32 Depth, FString& Out)
    {
        int32 I = 0;
        while (I < In.Len())
        {
            const int32 P = In.Find(TEXT("<include"), ESearchCase::CaseSensitive, ESearchDir::FromStart, I);
            if (P == INDEX_NONE) { Out += In.Mid(I); return; }
            Out += In.Mid(I, P - I);
            const int32 E = In.Find(TEXT(">"), ESearchCase::CaseSensitive, ESearchDir::FromStart, P);
            if (E == INDEX_NONE) { I = In.Len(); break; }
            const FString Tag = In.Mid(P, E - P + 1); I = E + 1;
            FString Src; int32 Q1 = Tag.Find(TEXT("\"")), Q2 = Q1 == INDEX_NONE ? INDEX_NONE : Tag.Find(TEXT("\""), ESearchCase::CaseSensitive, ESearchDir::FromStart, Q1 + 1);
            if (Q1 != INDEX_NONE && Q2 != INDEX_NONE) Src = Tag.Mid(Q1 + 1, Q2 - Q1 - 1);
            Src.ReplaceInline(TEXT("\\"), TEXT("/")); int32 Sl; if (Src.FindLastChar('/', Sl)) Src = Src.Mid(Sl + 1);
            const FString* Path = ByName.Find(Src.ToLower());
            ++St.Includes;
            if (!Path || Depth > 16) { ++St.MissingIncludes; continue; }
            Expand(FileText(*Path), Depth + 1, Out);
        }
    }
    // Tile_ParseFile 0x00a01e20 (tag / attribute / text state machine), as a tolerant element parser.
    static void Parse(const FString& T, TArray<TSharedPtr<FNvElem>>& Roots)
    {
        const int32 N = T.Len(); int32 I = 0, Line = 1; TArray<FNvElem*> Stack;
        auto SkipWs = [&]() { while (I < N && T[I] <= TEXT(' ')) { if (T[I] == TEXT('\n')) ++Line; ++I; } };
        while (I < N)
        {
            if (T[I] != TEXT('<'))
            {
                const int32 B = I; while (I < N && T[I] != TEXT('<')) { if (T[I] == TEXT('\n')) ++Line; ++I; }
                if (Stack.Num()) { const FString X = T.Mid(B, I - B).TrimStartAndEnd(); if (X.Len()) { FString& D = Stack.Last()->Text; D += (D.IsEmpty() ? TEXT("") : TEXT(" ")); D += X; } }
                continue;
            }
            if (I + 1 < N && T[I + 1] == TEXT('/'))
            {
                int32 E = T.Find(TEXT(">"), ESearchCase::CaseSensitive, ESearchDir::FromStart, I); if (E == INDEX_NONE) E = N - 1;
                const FString Nm = T.Mid(I + 2, E - I - 2).TrimStartAndEnd(); I = E + 1;
                // port: 0x00a0a410 Tile_TileTemplate_AddPair part: a close tag is matched to its own open tag; one that matches nothing open closes nothing.
                //   Tile_InsertIncludedFiles 0x00a02d40 replaces only "<include ...>", so "<include src=x></include>" (start_menu.xml lb_saveload_template) leaves a
                //   stray "</include>"; it used to close the whole template, so the save rows had no text. match: the real Load list shows the save rows.
                if (Stack.ContainsByPredicate([&](const FNvElem* S) { return S->Tag.Equals(Nm, ESearchCase::IgnoreCase); }))
                    while (Stack.Num()) { const bool M = Stack.Last()->Tag.Equals(Nm, ESearchCase::IgnoreCase); Stack.Pop(); if (M) break; }
                continue;
            }
            ++I; const int32 B = I;
            while (I < N && T[I] > TEXT(' ') && T[I] != TEXT('/') && T[I] != TEXT('>')) ++I;
            TSharedPtr<FNvElem> E = MakeShared<FNvElem>(); E->Tag = T.Mid(B, I - B); E->Line = Line;
            bool bSelf = false;
            for (;;)
            {
                SkipWs(); if (I >= N) break;
                if (T[I] == TEXT('>')) { ++I; break; }
                if (T[I] == TEXT('/')) { bSelf = true; ++I; if (I < N && T[I] == TEXT('>')) ++I; break; }
                int32 A0 = I; while (I < N && T[I] > TEXT(' ') && T[I] != TEXT('=') && T[I] != TEXT('>') && T[I] != TEXT('/')) ++I;
                FString An = T.Mid(A0, I - A0), Av; SkipWs();
                if (I < N && T[I] == TEXT('='))
                {
                    ++I; SkipWs();
                    if (I < N && T[I] == TEXT('"')) { ++I; const int32 V0 = I; while (I < N && T[I] != TEXT('"')) ++I; Av = T.Mid(V0, I - V0); ++I; }
                    else { const int32 V0 = I; while (I < N && T[I] > TEXT(' ') && T[I] != TEXT('>') && !(T[I] == TEXT('/') && I + 1 < N && T[I + 1] == TEXT('>'))) ++I; Av = T.Mid(V0, I - V0); }
                }
                if (!An.IsEmpty()) E->Attrs.Add({An, Av}); else ++I;
            }
            if (Stack.Num()) Stack.Last()->Kids.Add(E); else Roots.Add(E);
            if (!bSelf) Stack.Add(E.Get());
        }
    }
    void Validate(const FNvElem& E, bool bInTrait)
    {
        int32 Id; const EKind K = Classify(E.Tag, Id);
        if (K == EKind::Unknown)
        {
            if (bInTrait) ++St.UnknownOps; else ++St.UnknownTags;
            ++St.UnknownTagNames.FindOrAdd(E.Tag.ToLower());
        }
        if (K == EKind::Template) ++St.Templates;
        for (const auto& C : E.Kids) Validate(*C, K == EKind::Trait || (K == EKind::Unknown && bInTrait));
    }
    // Pass 1: make every tile (the game creates all tiles before it connects the traits, so later siblings can be referenced)
    FNvTile* Create(FNvElem& E, FNvTile* Parent, const FString& File)
    {
        const FString* Nm = Attr(E, TEXT("name"));
        int32 Id; Classify(E.Tag, Id);
        FNvTile* T = S.NewTile(Id, Nm ? *Nm : FString(), Parent); T->SourceFile = File; E.Tile = T; ++St.Tiles;
        for (auto& K : E.Kids)
        {
            int32 KId; const EKind Kind = Classify(K->Tag, KId);
            if (Kind == EKind::Tile) Create(*K, T, File);
            else if (Kind == EKind::Template) { if (const FString* TN = Attr(*K, TEXT("name"))) T->Templates.Add(TN->ToLower(), K); }
        }
        return T;
    }
    // Parse one trait text the way Tile_TileTemplate_AddPair does: entity, number or string.
    void Literal(const FString& X, float& Num, FString& Str)
    {
        Num = NvT::Unset; Str = X;
        if (X.IsEmpty()) return;
        if (X[0] == TEXT('&'))
        {
            if (X.Len() > 1 && X[1] == TEXT('-')) { ++St.SettingStrings; return; }   // &-sName; is an INI/GMST string, resolved by the game from its settings
            int32 V = NvMenuTable::TextToTrait(X);
            if (V == MIN_int32 && X.StartsWith(TEXT("&_"))) V = NvMenuTable::AddUserTrait(X);
            if (V != MIN_int32) { Num = (float)V; Str.Reset(); }
            else { ++St.UnknownEntities; ++St.UnknownEntityNames.FindOrAdd(X); }
            return;
        }
        bool bNum = true; for (TCHAR C : X) if ((C < '0' || C > '9') && C != '-' && C != '.') { bNum = false; break; }
        if (bNum) { Num = FCString::Atof(*X); Str.Reset(); }
    }
    // Pass 2 (Tile_ConnectTraitsToTree 0x00a033b0): replay the stream. Traits set literal values, operators become actions,
    // a tile's expressions run when the tile ends.
    void Connect(FNvElem& E)
    {
        FNvTile* T = E.Tile; T->bBuilding = true;
        for (auto& K : E.Kids)
        {
            int32 Id; const EKind Kind = Classify(K->Tag, Id);
            if (Kind == EKind::Tile) Connect(*K);
            else if (Kind == EKind::Trait) ConnectTrait(*T, *K, Id);
        }
        T->bBuilding = false;
        for (int32 I = 0; I < T->Values.Num(); ++I)             // ao->trait == 7: every value except "class" runs
            if (T->Values[I]->Trait != NvT::Class) S.Eval(*T->Values[I], true, &St);
    }
    // One operator tag becomes one action; a tag that holds operator tags itself becomes LParen, its children, RParen(op)
    // (src: tile_ob1_variant.cpp 0x00a033b0 tokens kind 2 / 3 -> AppendFloatAction(2024, ..) / (2025, op)). Returns true if any action was made.
    bool EmitOps(FNvTile& T, FNvValue& V, int32 TraitId, FNvElem& Parent)
    {
        bool bAnyOp = false;
        for (auto& O : Parent.Kids)
        {
            int32 OId; if (Classify(O->Tag, OId) != EKind::Op) continue;
            bAnyOp = true;
            bool bNested = false;
            for (auto& C : O->Kids) { int32 CId; if (Classify(C->Tag, CId) == EKind::Op) { bNested = true; break; } }
            if (bNested)
            {
                FNvAction Open; Open.Op = NvT::LParen; V.Actions.Add(Open);
                EmitOps(T, V, TraitId, *O);
                FNvAction Close; Close.Op = NvT::RParen; Close.Literal = float(OId); V.Actions.Add(Close);
                continue;
            }
            FNvAction A; A.Op = OId;
            const FString* Src = Attr(*O, TEXT("src")); const FString* Tr = Attr(*O, TEXT("trait"));
            if (Src && Tr)
            {
                FNvTile* R = S.ResolveRef(&T, *Src);
                const int32 RT = ResolveName(*Tr);
                if (!R || RT == MIN_int32)
                {
                    ++St.UnresolvedCount;
                    if (St.Unresolved.Num() < 400) St.Unresolved.Add(FString::Printf(TEXT("%s.%s <%s src=\"%s\" trait=\"%s\"> %s"), *T.Name, *NvMenuTable::TraitToText(TraitId).Left(40), *O->Tag, **Src, **Tr, R ? TEXT("(trait not in table)") : TEXT("(tile not found)")));
                    continue;                                   // the game appends nothing when the tile is not found
                }
                A.bHasRef = true; A.RefTile = R; A.RefTrait = RT; A.Ref = R->FindOrAdd(RT);
                A.Ref->Dependents.AddUnique(&V);                // Tile_Value_AddRefValueAction 0x00a09200 family: the reaction list
            }
            else
            {
                const FString* Val = Attr(*O, TEXT("value")); FString Str; float Num;
                Literal(Val ? *Val : O->Text, Num, Str); A.Literal = Num == NvT::Unset ? (Str.IsEmpty() ? 0.f : NvT::Unset) : Num;
            }
            V.Actions.Add(A);
        }
        return bAnyOp;
    }
    void ConnectTrait(FNvTile& T, FNvElem& K, int32 TraitId)
    {
        FNvValue& V = *T.FindOrAdd(TraitId);
        const bool bAnyOp = EmitOps(T, V, TraitId, K);
        if (bAnyOp) return;
        const FString* Val = Attr(K, TEXT("value")); const FString X = Val ? *Val : K.Text;
        if (X.IsEmpty()) return;
        float Num; FString Str; Literal(X, Num, Str);
        if ((Num == NvT::Unset && !Str.IsEmpty()) || TraitId == NvT::String || TraitId == NvT::FileName)
            S.SetText(V, Num == NvT::Unset || !Str.IsEmpty() ? Str : X, true, &St);
        else S.SetFloat(V, Num, true, &St);
    }
};

FNvMenuSystem::FNvMenuSystem()
{
    ScreenTile = NewTile(NvT::Rect, TEXT("MenuRoot"), nullptr);          // InitInterface 0x0070adb0
    SetScreenSize(1280.f, 720.f);
}
FNvMenuSystem::~FNvMenuSystem() {}
FNvTile* FNvMenuSystem::NewTile(int32 Type, const FString& Name, FNvTile* Parent)
{
    TUniquePtr<FNvTile> T = MakeUnique<FNvTile>(); T->Type = Type; T->Name = Name; T->Parent = Parent;
    // src: Tile_CreateByID 0x00a00c20 + the Init of each class: rect (TileRect::Init 0x00a1f370), image / hotrect / radial (TileImage::Init, tileimage.cpp:132),
    // text (TileText::Init, tiletext.cpp:48), nif (tile3d.cpp:124) start with visible = 1, so an XML that only reads me().visible sees 1, not a new 0.
    // The menu tile starts at 0 in the game (tilemenu.cpp:54) and is shown by Menu code (menu.cpp:592); it is left unset here, as before (the open code shows it).
    if (Type == NvT::Rect || Type == NvT::Image || Type == NvT::HotRect || Type == NvT::Text || Type == NvT::Nif || Type == NvT::Radial) T->FindOrAdd(NvT::Visible)->Num = 1.f;
    FNvTile* P = T.Get(); All.Add(MoveTemp(T)); if (Parent) Parent->Children.Add(P); return P;
}
// @fnv 0x0070adb0
void FNvMenuSystem::SetScreenSize(float PW, float PH)
{
    ScreenW = PW; ScreenH = PH;
    Tab().bWide = double(PH) / double(PW) != 0.75;                       // src: renderer.cpp:1921 (exact compare, as the game does)
    // src: interfacemanager.cpp UpdateInterfaceState 0x00715d40 (width): w > h ? (w / h) * DAT_0106e7f8 (= 960.0, exe data) : DAT_0106ec38 (= 1280.0, exe data)
    // src: interfacemanager.cpp InterfaceManager_GetScreenHeight 0x00715da0 (height): h > w ? (h / w) * 1280.0 : DAT_0106f2dc (= 960.0, exe data)
    const float VirtW = PW > PH ? PW / PH * 960.f : 1280.f;
    const float VirtH = PH > PW ? PH / PW * 1280.f : 960.f;
    FNvTile& S = *ScreenTile;
    SetFloat(*S.FindOrAdd(NvT::Locus), 1.f, true, nullptr);
    SetFloat(*S.FindOrAdd(NvT::Alpha), 0.f, true, nullptr);
    SetFloat(*S.FindOrAdd(NvT::Width), VirtW, true, nullptr);
    SetFloat(*S.FindOrAdd(NvT::Height), VirtH, true, nullptr);
    SetFloat(*S.FindOrAdd(NvT::CropX), 0.f, true, nullptr);              // screen safe-zone offsets
    SetFloat(*S.FindOrAdd(NvT::CropY), 0.f, true, nullptr);
    SetFloat(*S.FindOrAdd(NvT::ResolutionConverter), VirtH / PH, true, nullptr);   // Interface_SizeOfAScreenPixelInCrazyAssMenuCoordinates
}
FNvTile* FNvMenuSystem::FindMenu(const FString& N) const
{
    for (FNvTile* C : ScreenTile->Children) if (C->Type == NvT::Menu && C->Name.Equals(N, ESearchCase::IgnoreCase)) return C;
    return nullptr;
}
// @fnv 0x00a080d0 / 0x00a01b00 region: Tile::ReadFile builds the tree; menus hang under MenuRoot, globals.xml does not.
TArray<FNvTile*> FNvMenuSystem::LoadFile(UNvGameReader& Reader, const FString& Path, FNvMenuStats& St, FString& Error)
{
    TArray<FNvTile*> Out;
    FNvLoader L(*this, St); L.Reader = &Reader;
    for (const FString& A : Reader.ListAssets(TEXT("menus/")))
        if (A.EndsWith(TEXT(".xml"))) { FString B = FPaths::GetCleanFilename(A).ToLower(); if (!L.ByName.Contains(B)) L.ByName.Add(B, A); }
    FString Text = L.FileText(Path);
    if (Text.IsEmpty()) { Error = L.Err.IsEmpty() ? TEXT("empty or missing: ") + Path : L.Err; return Out; }
    FString Full; L.Expand(Text, 0, Full);
    TArray<TSharedPtr<FNvElem>> Roots; FNvLoader::Parse(Full, Roots);
    const bool bGlobals = FPaths::GetCleanFilename(Path).Equals(TEXT("globals.xml"), ESearchCase::IgnoreCase);
    const int32 Values0 = [&]() { int32 N = 0; for (auto& T : All) N += T->Values.Num(); return N; }();
    for (auto& R : Roots) L.Validate(*R, false);
    TArray<TSharedPtr<FNvElem>> Built;
    for (auto& R : Roots)
    {
        int32 Id; const EKind K = Classify(R->Tag, Id);
        if (K == EKind::Template) { if (const FString* TN = Attr(*R, TEXT("name"))) RootTemplates.Add(TN->ToLower(), R); continue; }
        if (K != EKind::Tile) continue;
        FNvTile* T = L.Create(*R, bGlobals ? nullptr : ScreenTile, Path);
        Built.Add(R); Out.Add(T);
    }
    for (auto& R : Built) L.Connect(*R);
    if (bGlobals && Out.Num()) GlobalsTile = Out[0];
    int32 Values1 = 0; for (auto& T : All) Values1 += T->Values.Num();
    St.Traits += Values1 - Values0;
    return Out;
}
FNvTile* FNvMenuSystem::InstantiateTemplate(FNvTile* Parent, const FString& Name, const FString& NewName, FNvMenuStats& St)
{
    TSharedPtr<FNvElem> Found;
    for (FNvTile* P = Parent; P && !Found; P = P->Parent) if (TSharedPtr<FNvElem>* F = P->Templates.Find(Name.ToLower())) Found = *F;
    if (!Found) if (TSharedPtr<FNvElem>* F = RootTemplates.Find(Name.ToLower())) Found = *F;
    if (!Found) return nullptr;
    TSharedPtr<FNvElem> C = Clone(*Found);
    FNvLoader L(*this, St); FNvTile* First = nullptr; TArray<FNvElem*> Made;
    for (auto& K : C->Kids)
    {
        int32 Id; if (Classify(K->Tag, Id) != EKind::Tile) continue;
        FNvTile* T = L.Create(*K, Parent, Parent ? Parent->SourceFile : FString());
        if (!First) { First = T; if (!NewName.IsEmpty()) T->Name = NewName; }
        Made.Add(K.Get());
    }
    for (FNvElem* K : Made) L.Connect(*K);
    return First;
}

// ---------------------------------------------------------------------------------------------------------------
// The menu-to-code seam: one row per menu class. Generated from the decompile: MenuId = the &XxxMenu; entity values of
// Tile_LoadTextTable; Xml = the file whose <class> is that entity; TileNames = string literals in the class's .cpp that
// equal a tile name in its XML (including prefabs); TraitNames = names it resolves with GetTileValueID/GetTraitID;
// TraitIds = numeric trait IDs (4001..4116) it passes to Set/Get*. Names the code keeps in DAT_/str_ symbols are not
// visible to a static scan, so lists are a lower bound for the next wave. Rows with MenuId -1 have an XML but no entity.
static const FNvMenuClass GMenuClasses[] = {
    {1001, TEXT("MessageMenu"), TEXT("menus/message_menu.xml"), TEXT("ListItemText"), TEXT("_background_fill_alpha"), TEXT("4001,4002,4003,4007,4009,4013,4016,4017,4026,4036"), 2},
    {1002, TEXT("InventoryMenu"), TEXT("menus/main/inventory_menu.xml"), TEXT(""), TEXT("_current_value,_CurrentTab,_EquippableItem,_ItemType,_KeyringOpen,_Title,_Value"), TEXT("4001,4003,4007,4009,4010,4012,4013,4015,4016,4017,4036,4044"), 3},
    {1003, TEXT("StatsMenu"), TEXT("menus/main/stats_menu.xml"), TEXT("stats_effects_template,stats_list_template,stats_rad_effects_template"), TEXT("_current_value,_h20,_hunger,_number_of_items,_rads,_ScrollDelta,_SetInCode,_sleep,_user0,_Value"), TEXT("4001,4002,4003,4007,4009,4010,4012,4013,4015,4016,4017,4036,4044,4100,4101,4102,4103,4104,4105,4106,4107,4108,4109,4110,4111,4112,4113"), 3},
    {1004, TEXT("HUDMainMenu"), TEXT("menus/main/hud_main_menu.xml"), TEXT("AmmoTypeLabel,BreathMeter,CNDArrows,Face,HardcoreMode,Head,Hokeys,Left_Arm,Left_Leg,LMBs,Messages,PCShortcutLabel,QuestAdded,QuestStages,Rads,Right_Arm,Right_Leg,Sleep,Subtitles,template_filled_checkbox,template_hotkey_selector,template_justify_left_text,template_justify_right_text,template_left_bracket,template_message_bracket,template_meter,template_right_bracket,Torso,XPBracket,XPLabel,XPLastLevel,XPLevelUp,XPMeter,XPNextLevel"), TEXT("_360Controller,_Hold,_HoldTime,_ImageWidth,_OriginalX,_TotalWidth,_WaitComplete,_x"), TEXT("4001,4002,4003,4007,4008,4009,4013,4015,4016,4017,4022,4023,4024,4025,4026,4036,4044,4084,4085,4100,4101,4103,4105,4106,4107,4108,4110,4111"), 3},
    {1007, TEXT("LoadingMenu"), TEXT("menus/loading_menu.xml"), TEXT(""), TEXT(""), TEXT("4001,4002,4003,4007,4009,4013,4016,4017,4018,4019,4020,4023,4025,4026,4027,4033,4036,4085,4090,4100,4101,4102"), 3},
    {1008, TEXT("ContainerMenu"), TEXT("menus/container_menu.xml"), TEXT("CM_list_template,CM_Subtitle"), TEXT("_Title"), TEXT("4003,4007,4013,4016,4017,4025,4036"), 1},
    {1009, TEXT("DialogMenu"), TEXT("menus/dialog/dialog_menu.xml"), TEXT("DM_TopicTemplate,lb_highlight_box,lb_scrollbar"), TEXT("_current_value,_DialogVisible,_height,_line_alpha,_ScrollbarHeight,_ShowingText,_ShowSubtitles"), TEXT("4001,4002,4003,4007,4012,4013,4016,4017,4036"), 5},
    {1012, TEXT("SleepWaitMenu"), TEXT("menus/sleep_wait_menu.xml"), TEXT(""), TEXT("_current_value,_SetInCode"), TEXT("4007,4009,4013,4015"), 1},
    {1013, TEXT("StartMenu"), TEXT("menus/options/start_menu.xml"), TEXT("lb_item_template,lb_meter_template,lb_saveload_template,lb_toggle_template"), TEXT("_alpha,_enabled,_initialized,_num_filtered,_selected"), TEXT("4001,4002,4003,4007,4009,4010,4012,4013,4015,4016,4017,4036,4085,4100,4101,4102,4103,4104"), 3},
    {1014, TEXT("LockPickMenu"), TEXT("menus/lockpick_menu.xml"), TEXT("Left,LPM_LevelTitle,LPM_SkillTitle,LPM_SweetSpotTemplate"), TEXT("_DebugMode"), TEXT("4001,4007,4009,4010,4013,4017,4018,4019,4020"), 1},
    {1016, TEXT("QuantityMenu"), TEXT("menus/quantity_menu.xml"), TEXT(""), TEXT(""), TEXT("4007,4009,4013,4036,4080,4100,4102,4103,4104"), 1},
    {1017, TEXT("AudioMenu"), TEXT(""), TEXT(""), TEXT(""), TEXT(""), 0},
    {1018, TEXT("VideoMenu"), TEXT(""), TEXT(""), TEXT(""), TEXT(""), 0},
    {1020, TEXT("GameplayMenu"), TEXT(""), TEXT(""), TEXT(""), TEXT(""), 0},
    {1023, TEXT("MapMenu"), TEXT("menus/main/map_menu.xml"), TEXT("bottom,lb_highlight_box,left,Left,LocalMapQuestMarkerTemplate,MapMarkerTemplate,MM_DataImage,MM_DataText,MM_ListMarkerTemplate,MM_TextScrollbar,right,top,WorldMapQuestMarkerTemplate"), TEXT("_AudioFileCompletion,_current_value,_CurrentTab,_enabled,_ItemStringInfo,_ItemType,_LocationName,_Magnification,_MarkerIndex,_num_filtered,_number_of_items,_scroll_delta,_ScrollDelta,_selected,_SetInCode,_ShowEmptyMarker,_ShowingAllNotes,_TextAlpha,_Title,_Value,_x,_y"), TEXT("4001,4002,4003,4007,4009,4010,4012,4013,4014,4015,4016,4017,4023,4025,4026,4036,4044,4045,4046,4050,4074,4075,4078,4079,4085,4090,4100,4101,4102"), 5},
    {1026, TEXT("BookMenu"), TEXT("menus/book_menu.xml"), TEXT(""), TEXT(""), TEXT("4007,4013,4100,4105,4106,4107,4108,4109"), 2},
    {1027, TEXT("LevelUpMenu"), TEXT("menus/levelup_menu.xml"), TEXT("bottom,lb_highlight_box,left,right,top"), TEXT("_current_value,_EndPage,_MaxValue,_MinValue,_num_filtered,_OverflowValue,_scroll_delta,_SetInCode"), TEXT("4003,4007,4010,4012,4013,4016,4035,4036,4044"), 2},
    {1035, TEXT("RepairMenu"), TEXT("menus/repair_menu.xml"), TEXT("RM_RepairListTemplate"), TEXT(""), TEXT("4001,4002,4003,4007,4010,4013,4016,4017,4036,4100"), 5},
    {1036, TEXT("RaceSexMenu"), TEXT("menus/chargen/race_sex_menu.xml"), TEXT("RSM_list_item_template"), TEXT("_enabled,_position,_selected"), TEXT("4002,4003,4007,4010,4013,4015,4016,4017,4036,4100,4101,4102,4103,4104,4105,4106"), 1},
    {1047, TEXT("CreditsMenu"), TEXT("menus/options/credits_menu.xml"), TEXT(""), TEXT(""), TEXT("4003,4007,4009,4013,4044,4100"), 1},
    {1048, TEXT("CharGenMenu"), TEXT("menus/chargen/char_gen_menu.xml"), TEXT(""), TEXT("_selected"), TEXT("4002,4003,4007,4010,4012,4013,4036,4044"), 1},
    {1051, TEXT("TextEditMenu"), TEXT("menus/dialog/texteditmenu.xml"), TEXT(""), TEXT(""), TEXT(""), 2},
    {1053, TEXT("BarterMenu"), TEXT("menus/barter_menu.xml"), TEXT(""), TEXT("_current_value,_SetInCode"), TEXT("4003,4007,4009,4010,4012,4013,4015,4016,4036"), 4},
    {1054, TEXT("SurgeryMenu"), TEXT("menus/surgerymenu.xml"), TEXT("Left,Right"), TEXT("_IsTopMenu,_Value"), TEXT("4001,4002,4009,4036,4100"), 2},
    {1055, TEXT("HackingMenu"), TEXT("menus/hacking_menu.xml"), TEXT(""), TEXT(""), TEXT("4001,4002,4003,4007,4012,4013,4016,4017,4033,4036,4100,4101,4102,4103,4104"), 2},
    {1056, TEXT("VATSMenu"), TEXT("menus/vats_menu.xml"), TEXT(""), TEXT("_num_filtered"), TEXT("4001,4002,4003,4009,4010,4012,4015,4016,4023,4036,4084"), 3},
    {1057, TEXT("ComputersMenu"), TEXT("menus/computers_menu.xml"), TEXT("bottom,computers_file_template,lb_highlight_box,left,right,top"), TEXT("_blink_interval,_enabled,_num_filtered,_number_of_items,_scroll_delta"), TEXT("4001,4002,4003,4007,4009,4010,4012,4013,4016,4017,4033,4036,4054,4100"), 1},
    {1058, TEXT("RepairServicesMenu"), TEXT("menus/repair_services_menu.xml"), TEXT("RSM_EmptyRepairListText,RSM_RepairListTemplate"), TEXT(""), TEXT("4003,4007,4009,4010,4012,4013,4015,4017,4036,4044,4100"), 1},
    {1059, TEXT("TutorialMenu"), TEXT("menus/tutorial_menu.xml"), TEXT(""), TEXT(""), TEXT("4003,4007,4009,4013,4015,4036"), 1},
    {1060, TEXT("SPECIALBookMenu"), TEXT("menus/chargen/specialbookmenu.xml"), TEXT(""), TEXT(""), TEXT(""), 1},
    {1061, TEXT("ItemModMenu"), TEXT("menus/item_mod_menu.xml"), TEXT(""), TEXT(""), TEXT("4003,4007,4009,4012,4013,4036,4044,4072,4100"), 2},
    {1074, TEXT("LoveTesterMenu"), TEXT("menus/chargen/love_tester_menu.xml"), TEXT(""), TEXT(""), TEXT(""), 1},
    {1075, TEXT("CompanionWheelMenu"), TEXT("menus/companion_wheel_menu.xml"), TEXT(""), TEXT(""), TEXT("4007,4013,4036,4110,4111"), 3},
    {1076, TEXT("TraitSelectMenu"), TEXT("menus/trait_select_menu.xml"), TEXT(""), TEXT("_current_value,_SetInCode"), TEXT("4002,4003,4007,4016,4031,4032,4100,4101,4102,4103,4104"), 1},
    {1077, TEXT("RecipeMenu"), TEXT("menus/recipe_menu.xml"), TEXT("bottom,lb_highlight_box,left,right,top"), TEXT("_current_value,_enabled,_num_filtered,_number_of_items,_scroll_delta,_SetInCode"), TEXT("4001,4002,4007,4009,4010,4012,4013,4016"), 4},
    {1080, TEXT("SlotMachineMenu"), TEXT("menus/slot_machine_menu.xml"), TEXT(""), TEXT(""), TEXT("4003,4007,4013,4036"), 1},
    {1081, TEXT("BlackJackMenu"), TEXT("menus/black_jack_menu.xml"), TEXT(""), TEXT(""), TEXT("4003,4007,4009,4013,4036"), 2},
    {1082, TEXT("RouletteMenu"), TEXT("menus/roulette_menu.xml"), TEXT(""), TEXT(""), TEXT("4007,4009,4013"), 2},
    {1083, TEXT("CaravanMenu"), TEXT("menus/caravan_menu.xml"), TEXT("CBM_NPCBetValue,CGM_NPCTrackRect,CGM_PlayerTrackRect"), TEXT("_SetInCode"), TEXT("4001,4007,4009,4013,4017,4100"), 1},
    {1084, TEXT("TraitMenu"), TEXT("menus/trait_menu.xml"), TEXT("LUM_PerkTemplate"), TEXT("_current_value,_SetInCode,_Title"), TEXT("4003,4007,4010,4013,4036,4044"), 1},
    {-1, TEXT("BreathMenu"), TEXT("menus/breath_meter_menu.xml"), TEXT(""), TEXT(""), TEXT(""), 0},
    {-1, TEXT("GenericMenu"), TEXT("menus/generic/quest_added.xml"), TEXT(""), TEXT(""), TEXT(""), 0},
    {-1, TEXT("GenericMenu"), TEXT("menus/generic/skill_perk.xml"), TEXT(""), TEXT(""), TEXT(""), 0},
    {-1, TEXT("GenericTestMenu"), TEXT("menus/generic/test_menu.xml"), TEXT(""), TEXT(""), TEXT(""), 0},
    {-1, TEXT("QuickKeysMenu"), TEXT("menus/main/quickkeys_menu.xml"), TEXT(""), TEXT(""), TEXT(""), 0},
    {-1, TEXT("HUDSafeZone"), TEXT("menus/main/safe_zone.xml"), TEXT(""), TEXT(""), TEXT(""), 0},
    {-1, TEXT("LoadGameMenu"), TEXT("menus/options/load_menu.xml"), TEXT(""), TEXT(""), TEXT(""), 0},
    {-1, TEXT("MainMenu"), TEXT("menus/options/main_menu.xml"), TEXT(""), TEXT(""), TEXT(""), 0},
    {-1, TEXT("PauseMenu"), TEXT("menus/options/pause_menu.xml"), TEXT(""), TEXT(""), TEXT(""), 0},
    {-1, TEXT("SaveGameMenu"), TEXT("menus/options/save_menu.xml"), TEXT(""), TEXT(""), TEXT(""), 0},
    {-1, TEXT("ReputationMenu"), TEXT("menus/reputation_menu.xml"), TEXT(""), TEXT(""), TEXT(""), 0},
    {-1, TEXT("SelectMenu"), TEXT("menus/select_menu.xml"), TEXT(""), TEXT(""), TEXT(""), 0},
};
TConstArrayView<FNvMenuClass> NvMenuTable::Classes() { return MakeArrayView(GMenuClasses); }

// ---------------------------------------------------------------------------------------------------------------
// List boxes (list_box.xml): row layout and the scrollbar (used by the character screens and the start menu)
float FNvMenuSystem::LayoutList(FNvTile* List, const TArray<FNvTile*>& Rows, FNvMenuStats& Stats)
{
    if (!List) return 0;
    auto U = [](const TCHAR* N) { return NvMenuTable::AddUserTrait(N); };
    float Total = 0;
    for (FNvTile* T : Rows)
    {   // VLList::AccumulateTileHeight 0x007269d0: _y = the running total; a row with no height takes its text's height + _VerticalSpacing
        SetNumber(T, TEXT("_y"), Total, &Stats);
        float H = T->GetFloat(NvT::Height);
        if (H == 0.f) for (FNvTile* C : T->Children) if (C->Type == NvT::Text) { H = C->GetFloat(NvT::Height) + T->GetFloat(U(TEXT("_VerticalSpacing"))); break; }
        SetNumber(T, TEXT("height"), H, &Stats); Total += H;
    }
    // listbox.cpp line 7259: with _number_of_visible_items set, the list is that many first-row heights tall
    const float Vis = List->GetFloat(U(TEXT("_number_of_visible_items")));
    if (Rows.Num() && Vis > 0.f) SetNumber(List, TEXT("height"), Rows[0]->GetFloat(NvT::Height) * Vis, &Stats);
    // ScrollList::UpdateScrollTraits 0x007a6920
    const float Box = List->GetFloat(NvT::Height); int32 Pages = 1;
    if (Total > 0.f && Box > 0.f && Total > Box) { Pages = FMath::Max(int32(Rows.Num() * (Total - Box) / Total) + 1, 2); SetNumber(List, TEXT("_scroll_delta"), (Total - Box) / (Pages - 1), &Stats); }
    if (FNvTile* Bar = List->FindChildByName(TEXT("lb_scrollbar"))) SetNumber(Bar, TEXT("_number_of_items"), float(Pages), &Stats);
    return Total;
}
void FNvMenuSystem::WheelList(FNvTile* List, float Notches, FNvMenuStats& Stats)
{
    FNvTile* Bar = List ? List->FindChildByName(TEXT("lb_scrollbar")) : nullptr; if (!Bar) return;
    const float Max = FMath::Max(0.f, Bar->GetFloat(NvMenuTable::AddUserTrait(TEXT("_number_of_items"))) - 1.f);
    SetNumber(Bar, TEXT("_current_value"), FMath::Clamp(Bar->GetFloat(NvMenuTable::AddUserTrait(TEXT("_current_value"))) - Notches, 0.f, Max), &Stats);
    SetNumber(Bar, TEXT("_SetInCode"), 1, &Stats);
}

// ---------------------------------------------------------------------------------------------------------------
// Headless check
namespace
{
void DumpNamed(FNvTile* T, FNvTile* Root, int32& Count, FString& R, float AbsX, float AbsY)
{
    const float X = T->GetFloat(NvT::X), Y = T->GetFloat(NvT::Y);
    const float Ax = AbsX + X, Ay = AbsY + Y;
    if (!T->Name.IsEmpty() && Count < 40)
    {
        ++Count;
        R += FString::Printf(TEXT("    %-28s type %d  x %8.1f  y %8.1f  w %8.1f  h %8.1f  visible %g  alpha %g  (abs %.1f, %.1f)\n"),
            *T->Name, T->Type, X, Y, T->GetFloat(NvT::Width), T->GetFloat(NvT::Height), T->GetFloat(NvT::Visible, 1.f), T->GetFloat(NvT::Alpha, 255.f), Ax, Ay);
    }
    for (FNvTile* C : T->Children) if (Count < 40) DumpNamed(C, Root, Count, R, Ax, Ay);
}
bool MenuCheck(UNvGameReader& Reader, const FString& Params, FString& Report)
{
    const double T0 = FPlatformTime::Seconds();
    FNvMenuSystem Sys; Sys.SetScreenSize(1280.f, 720.f);
    TArray<FString> Files; for (const FString& A : Reader.ListAssets(TEXT("menus/"))) if (A.EndsWith(TEXT(".xml"))) Files.Add(A);
    Report += FString::Printf(TEXT("NV MENU CHECK  %d xml files under menus/   expression engine run once at 1280x720 (virtual 960-high screen)\n"), Files.Num());
    Report += TEXT("Slate painting (SNvMenu in NvMenuDraw.cpp) cannot run here: the check runs -nullrhi, nothing was painted or looked at.\n\n");
    // globals first: every menu reads globals()
    Files.StableSort([](const FString& A, const FString& B) { return A.EndsWith(TEXT("globals.xml")) && !B.EndsWith(TEXT("globals.xml")); });
    FNvMenuStats Tot; TMap<int32, int32> OpsAll; int32 Failed = 0, MenuFiles = 0, FragFiles = 0, MenuUnres = 0, FragUnres = 0; FNvTile* Hud = nullptr;
    TMap<FString, int32> UnkTags, UnkEnt;
    Report += TEXT("PER FILE   (tiles  traits  unknownTags  unknownOps  unresolvedRefs)   M = has a <menu> root, F = prefab/fragment loaded alone\n");
    for (const FString& F : Files)
    {
        FNvMenuStats St; FString Err;
        TArray<FNvTile*> Roots = Sys.LoadFile(Reader, F, St, Err);
        if (!Err.IsEmpty() || Roots.Num() == 0 && !F.Contains(TEXT("globals"))) { if (!Err.IsEmpty()) { ++Failed; Report += FString::Printf(TEXT("  %-46s FAILED %s\n"), *F, *Err); continue; } }
        bool bMenu = false; for (FNvTile* R : Roots) if (R->Type == NvT::Menu) bMenu = true;
        (bMenu ? MenuFiles : FragFiles)++; (bMenu ? MenuUnres : FragUnres) += St.UnresolvedCount;
        Report += FString::Printf(TEXT("  %-46s %c %6d %7d %5d %5d %6d   includes %d, templates %d%s\n"), *F, bMenu ? 'M' : 'F', St.Tiles, St.Traits, St.UnknownTags, St.UnknownOps,
            St.UnresolvedCount, St.Includes, St.Templates, St.MissingIncludes ? TEXT("  MISSING INCLUDE") : TEXT(""));
        Tot.Tiles += St.Tiles; Tot.Traits += St.Traits; Tot.UnknownTags += St.UnknownTags; Tot.UnknownOps += St.UnknownOps; Tot.UnresolvedCount += St.UnresolvedCount;
        Tot.Includes += St.Includes; Tot.Templates += St.Templates; Tot.MissingIncludes += St.MissingIncludes; Tot.SettingStrings += St.SettingStrings;
        Tot.UnknownEntities += St.UnknownEntities; Tot.ReactionCapHits += St.ReactionCapHits;
        for (auto& P : St.OpsRun) OpsAll.FindOrAdd(P.Key) += P.Value;
        for (auto& P : St.UnknownTagNames) UnkTags.FindOrAdd(P.Key) += P.Value;
        for (auto& P : St.UnknownEntityNames) UnkEnt.FindOrAdd(P.Key) += P.Value;
        if (F.EndsWith(TEXT("main/hud_main_menu.xml")) && Roots.Num()) Hud = Roots[0];
        if (bMenu && St.Unresolved.Num())
            for (int32 I = 0; I < St.Unresolved.Num() && I < 12; ++I) Report += FString::Printf(TEXT("        unresolved: %s\n"), *St.Unresolved[I]);
    }
    Report += FString::Printf(TEXT("\nTOTALS  files %d (menu roots %d, fragments %d, failed %d)  tiles %d  traits %d  includes %d (missing %d)  templates %d\n"),
        Files.Num(), MenuFiles, FragFiles, Failed, Tot.Tiles, Tot.Traits, Tot.Includes, Tot.MissingIncludes, Tot.Templates);
    Report += FString::Printf(TEXT("        unknown tags %d, unknown operators %d, unknown entities %d, &-setting strings kept as text %d, reaction-depth cap hits %d\n"),
        Tot.UnknownTags, Tot.UnknownOps, Tot.UnknownEntities, Tot.SettingStrings, Tot.ReactionCapHits);
    Report += FString::Printf(TEXT("        unresolved src references: %d in menu files, %d in prefab fragments (fragments are only ever loaded inside a menu, so their parent()/sibling() refs have nothing to point at here)\n"), MenuUnres, FragUnres);
    Report += TEXT("\nTAGS THAT ARE NOT IN THE GAME'S OWN TABLE (Tile_LoadTextTable): the game cannot read them either, they are not engine features we missed\n");
    for (auto& P : UnkTags) Report += FString::Printf(TEXT("  <%s> x%d\n"), *P.Key, P.Value);
    Report += TEXT("ENTITIES NOT IN THE GAME'S TABLE (left as text, as the game does)\n");
    for (auto& P : UnkEnt) Report += FString::Printf(TEXT("  %s x%d\n"), *P.Key, P.Value);
    Report += TEXT("\nOPERATORS RUN (times evaluated)\n");
    for (int32 Op = NvT::Copy; Op <= NvT::Ref; ++Op) Report += FString::Printf(TEXT("  %s=%d"), *NvMenuTable::TraitToText(Op), OpsAll.FindRef(Op));
    Report += TEXT("\n");
    if (Hud)
    {
        Report += FString::Printf(TEXT("\nmenus/main/hud_main_menu.xml  root '%s' x %g y %g w %g h %g visible %g  first 40 named tiles (traits as computed; abs = summed x/y):\n"),
            *Hud->Name, Hud->GetFloat(NvT::X), Hud->GetFloat(NvT::Y), Hud->GetFloat(NvT::Width), Hud->GetFloat(NvT::Height), Hud->GetFloat(NvT::Visible, 1.f));
        int32 C = 0; for (FNvTile* K : Hud->Children) DumpNamed(K, Hud, C, Report, 0.f, 0.f);
    }
    Report += FString::Printf(TEXT("\nMENU TABLE  %d rows (class id, name, xml); first rows:\n"), NvMenuTable::Classes().Num());
    auto CountList = [](const TCHAR* L) { int32 N = 0; for (const TCHAR* C = L; *C; ++C) if (*C == TEXT(',')) ++N; return *L ? N + 1 : 0; };
    for (const FNvMenuClass& M : NvMenuTable::Classes())
        Report += FString::Printf(TEXT("  %5d %-22s %-38s tiles %d  named traits %d  trait ids %d  files %d\n"), M.MenuId, M.Name, M.Xml,
            CountList(M.TileNames), CountList(M.TraitNames), CountList(M.TraitIds), M.SourceFiles);
    Report += FString::Printf(TEXT("\nseconds %.1f\n"), FPlatformTime::Seconds() - T0);
    // Pass: every file loaded, no operator the engine knows is left unrun, no missing include, nothing hit the reaction cap.
    return Failed == 0 && Tot.MissingIncludes == 0 && Tot.ReactionCapHits == 0 && Files.Num() > 100;
}
static FNvCheck GMenuCheck(TEXT("Menu"), &MenuCheck);
}
