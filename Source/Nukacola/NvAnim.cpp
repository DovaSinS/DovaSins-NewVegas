// New Vegas animation: the game's animation group system (names, file -> group, group resolution), .kf clips, skeletons, pose sampling and blending, and the
// animation half of the "Actors" check (a: every .kf parses, b: group table + file resolution, d: an idle sampled at t = 0 and 1 s). No UE objects are made here.
// Ported from the decompile (fnv_decomp): include\ANIM_GROUP_ENUM.h, src\fallout_shared\tesanimgroup.cpp, animation.cpp (ResolveAnimGroup).
#include "NvActors.h"
#include "HAL/CriticalSection.h"

namespace
{
    // Group names, in ANIM_GROUP_ENUM order (names from the enum header; the spellings checked against the strings in the game's exe: 242 of 245 found there
    // ("Unequip", "Talking", "PipBoy" are not in that block); every sequence name in every .kf is checked against this table by the "Actors" check).
    const TCHAR* const GGroupNames[NvGroupCount] = {
        TEXT("Idle"), TEXT("DynamicIdle"), TEXT("SpecialIdle"), TEXT("Forward"), TEXT("Backward"), TEXT("Left"), TEXT("Right"), TEXT("FastForward"), TEXT("FastBackward"), TEXT("FastLeft"),
        TEXT("FastRight"), TEXT("DodgeForward"), TEXT("DodgeBack"), TEXT("DodgeLeft"), TEXT("DodgeRight"), TEXT("TurnLeft"), TEXT("TurnRight"), TEXT("Aim"), TEXT("AimUp"), TEXT("AimDown"),
        TEXT("AimIS"), TEXT("AimISUp"), TEXT("AimISDown"), TEXT("Holster"), TEXT("Equip"), TEXT("Unequip"), TEXT("AttackLeft"), TEXT("AttackLeftUp"), TEXT("AttackLeftDown"), TEXT("AttackLeftIS"),
        TEXT("AttackLeftISUp"), TEXT("AttackLeftISDown"), TEXT("AttackRight"), TEXT("AttackRightUp"), TEXT("AttackRightDown"), TEXT("AttackRightIS"), TEXT("AttackRightISUp"), TEXT("AttackRightISDown"), TEXT("Attack3"), TEXT("Attack3Up"),
        TEXT("Attack3Down"), TEXT("Attack3IS"), TEXT("Attack3ISUp"), TEXT("Attack3ISDown"), TEXT("Attack4"), TEXT("Attack4Up"), TEXT("Attack4Down"), TEXT("Attack4IS"), TEXT("Attack4ISUp"), TEXT("Attack4ISDown"),
        TEXT("Attack5"), TEXT("Attack5Up"), TEXT("Attack5Down"), TEXT("Attack5IS"), TEXT("Attack5ISUp"), TEXT("Attack5ISDown"), TEXT("Attack6"), TEXT("Attack6Up"), TEXT("Attack6Down"), TEXT("Attack6IS"),
        TEXT("Attack6ISUp"), TEXT("Attack6ISDown"), TEXT("Attack7"), TEXT("Attack7Up"), TEXT("Attack7Down"), TEXT("Attack7IS"), TEXT("Attack7ISUp"), TEXT("Attack7ISDown"), TEXT("Attack8"), TEXT("Attack8Up"),
        TEXT("Attack8Down"), TEXT("Attack8IS"), TEXT("Attack8ISUp"), TEXT("Attack8ISDown"), TEXT("AttackLoop"), TEXT("AttackLoopUp"), TEXT("AttackLoopDown"), TEXT("AttackLoopIS"), TEXT("AttackLoopISUp"), TEXT("AttackLoopISDown"),
        TEXT("AttackSpin"), TEXT("AttackSpinUp"), TEXT("AttackSpinDown"), TEXT("AttackSpinIS"), TEXT("AttackSpinISUp"), TEXT("AttackSpinISDown"), TEXT("AttackSpin2"), TEXT("AttackSpin2Up"), TEXT("AttackSpin2Down"), TEXT("AttackSpin2IS"),
        TEXT("AttackSpin2ISUp"), TEXT("AttackSpin2ISDown"), TEXT("AttackPower"), TEXT("AttackForwardPower"), TEXT("AttackBackPower"), TEXT("AttackLeftPower"), TEXT("AttackRightPower"), TEXT("AttackCustom1Power"), TEXT("AttackCustom2Power"), TEXT("AttackCustom3Power"),
        TEXT("AttackCustom4Power"), TEXT("AttackCustom5Power"), TEXT("PlaceMine"), TEXT("PlaceMineUp"), TEXT("PlaceMineDown"), TEXT("PlaceMineIS"), TEXT("PlaceMineISUp"), TEXT("PlaceMineISDown"), TEXT("PlaceMine2"), TEXT("PlaceMine2Up"),
        TEXT("PlaceMine2Down"), TEXT("PlaceMine2IS"), TEXT("PlaceMine2ISUp"), TEXT("PlaceMine2ISDown"), TEXT("AttackThrow"), TEXT("AttackThrowUp"), TEXT("AttackThrowDown"), TEXT("AttackThrowIS"), TEXT("AttackThrowISUp"), TEXT("AttackThrowISDown"),
        TEXT("AttackThrow2"), TEXT("AttackThrow2Up"), TEXT("AttackThrow2Down"), TEXT("AttackThrow2IS"), TEXT("AttackThrow2ISUp"), TEXT("AttackThrow2ISDown"), TEXT("AttackThrow3"), TEXT("AttackThrow3Up"), TEXT("AttackThrow3Down"), TEXT("AttackThrow3IS"),
        TEXT("AttackThrow3ISUp"), TEXT("AttackThrow3ISDown"), TEXT("AttackThrow4"), TEXT("AttackThrow4Up"), TEXT("AttackThrow4Down"), TEXT("AttackThrow4IS"), TEXT("AttackThrow4ISUp"), TEXT("AttackThrow4ISDown"), TEXT("AttackThrow5"), TEXT("AttackThrow5Up"),
        TEXT("AttackThrow5Down"), TEXT("AttackThrow5IS"), TEXT("AttackThrow5ISUp"), TEXT("AttackThrow5ISDown"), TEXT("Attack9"), TEXT("Attack9Up"), TEXT("Attack9Down"), TEXT("Attack9IS"), TEXT("Attack9ISUp"), TEXT("Attack9ISDown"),
        TEXT("AttackThrow6"), TEXT("AttackThrow6Up"), TEXT("AttackThrow6Down"), TEXT("AttackThrow6IS"), TEXT("AttackThrow6ISUp"), TEXT("AttackThrow6ISDown"), TEXT("AttackThrow7"), TEXT("AttackThrow7Up"), TEXT("AttackThrow7Down"), TEXT("AttackThrow7IS"),
        TEXT("AttackThrow7ISUp"), TEXT("AttackThrow7ISDown"), TEXT("AttackThrow8"), TEXT("AttackThrow8Up"), TEXT("AttackThrow8Down"), TEXT("AttackThrow8IS"), TEXT("AttackThrow8ISUp"), TEXT("AttackThrow8ISDown"), TEXT("Counter"), TEXT("stomp"),
        TEXT("BlockIdle"), TEXT("BlockHit"), TEXT("Recoil"), TEXT("ReloadWStart"), TEXT("ReloadXStart"), TEXT("ReloadYStart"), TEXT("ReloadZStart"), TEXT("ReloadA"), TEXT("ReloadB"), TEXT("ReloadC"),
        TEXT("ReloadD"), TEXT("ReloadE"), TEXT("ReloadF"), TEXT("ReloadG"), TEXT("ReloadH"), TEXT("ReloadI"), TEXT("ReloadJ"), TEXT("ReloadK"), TEXT("ReloadL"), TEXT("ReloadM"),
        TEXT("ReloadN"), TEXT("ReloadO"), TEXT("ReloadP"), TEXT("ReloadQ"), TEXT("ReloadR"), TEXT("ReloadS"), TEXT("ReloadW"), TEXT("ReloadX"), TEXT("ReloadY"), TEXT("ReloadZ"),
        TEXT("JamA"), TEXT("JamB"), TEXT("JamC"), TEXT("JamD"), TEXT("JamE"), TEXT("JamF"), TEXT("JamG"), TEXT("JamH"), TEXT("JamI"), TEXT("JamJ"),
        TEXT("JamK"), TEXT("JamL"), TEXT("JamM"), TEXT("JamN"), TEXT("JamO"), TEXT("JamP"), TEXT("JamQ"), TEXT("JamR"), TEXT("JamS"), TEXT("JamW"),
        TEXT("JamX"), TEXT("JamY"), TEXT("JamZ"), TEXT("Stagger"), TEXT("Death"), TEXT("Talking"), TEXT("PipBoy"), TEXT("JumpStart"), TEXT("JumpLoop"), TEXT("JumpLand"),
        TEXT("HandGrip1"), TEXT("HandGrip2"), TEXT("HandGrip3"), TEXT("HandGrip4"), TEXT("HandGrip5"), TEXT("HandGrip6"), TEXT("JumpLoopForward"), TEXT("JumpLoopBackward"), TEXT("JumpLoopLeft"), TEXT("JumpLoopRight"),
        TEXT("PipBoyChild"), TEXT("JumpLandForward"), TEXT("JumpLandBackward"), TEXT("JumpLandLeft"), TEXT("JumpLandRight"),
    };
    // Weapon prefixes of .kf file names, index = ANIM_GROUP_WEAPON_ENUM (names from the strings in the game's exe, in the order its WEAP animation types use)
    const TCHAR* const GWeaponPrefix[12] = {TEXT(""), TEXT("H2H"), TEXT("1HM"), TEXT("2HM"), TEXT("1HP"), TEXT("2HR"), TEXT("2HA"), TEXT("2HH"), TEXT("2HL"), TEXT("1GT"), TEXT("1MD"), TEXT("1LM")};
    const TCHAR* const GMovePrefix[4] = {TEXT(""), TEXT("Sneak"), TEXT("Swim"), TEXT("Fly")};

    const TMap<FString, int32>& GroupMap()
    {
        static TMap<FString, int32> M;
        if (M.IsEmpty()) for (int32 i = 0; i < NvGroupCount; ++i) M.Add(FString(GGroupNames[i]).ToLower(), i);
        return M;
    }
    FString BaseName(const FString& Path) { int32 S = INDEX_NONE; Path.FindLastChar(TEXT('/'), S); int32 B = INDEX_NONE; Path.FindLastChar(TEXT('\\'), B); const int32 C = FMath::Max(S, B); return C >= 0 ? Path.Mid(C + 1) : Path; }
    FString Slashes(FString P) { P.ReplaceInline(TEXT("\\"), TEXT("/")); P.ToLowerInline(); return P; }

    // The game's animation group table (exe data cell DAT_011977d8, 245 entries of 0x24 bytes), the field ResolveAnimGroup (animation.cpp 0x00495740) calls "sequenceType" and Animation_PlayGroup
    // (0x00494740) calls the section index: +8 of each entry. It says which layer ("section") a group plays in: 0 idle, 1 movement / jump / death, 2 block, 3 talking, 4 weapon (aim, equip, attack ...),
    // 5 weapon pitch up, 6 weapon pitch down, 7 special idle (20 = death -> section 1 and 21 -> section 4 in Animation_PlayGroup). Read from FalloutNV.exe as numbers: the 245 names in the same table
    // equal GGroupNames (checked entry by entry).
    // src: exe data 0x011977d8 + group * 0x24 + 8; decompile animation.cpp ResolveAnimGroup / Animation_PlayGroup
    const uint8 GGroupSection[NvGroupCount] = {
        0, 0, 7, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 4, 5, 6, 4, 5, 6, 4, 4, 4, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4,
        5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6,
        4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 5, 6, 4, 4, 2, 4, 4, 4, 4, 4, 4, 4, 4, 4,
        4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 1, 20, 3, 2, 1, 1, 1, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1,
        2, 1, 1, 1, 1,
    };
    // ResolveAnimGroup: sections 5 and 6 (the pitch up / down layers) get no fallback ("case 5: case 6: return 0")
    bool IsPitchSection(int32 G) { return G >= 0 && G < NvGroupCount && (GGroupSection[G] == 5 || GGroupSection[G] == 6); }
    // TESAnimGroup_IsIronSightsAction @fnv 0x005f2750 (tesanimgroup.cpp): the game's own list of the iron-sights groups (60)
    bool IsIronSights(int32 G)
    {
        static const uint8 List[] = {0x14, 0x15, 0x16, 0x1d, 0x1e, 0x1f, 0x23, 0x24, 0x25, 0x29, 0x2a, 0x2b, 0x2f, 0x30, 0x31, 0x35, 0x36, 0x37, 0x3b, 0x3c, 0x3d, 0x41, 0x42, 0x43, 0x47, 0x48, 0x49, 0x4d, 0x4e, 0x4f, 0x53, 0x54, 0x55,
            0x59, 0x5a, 0x5b, 0x69, 0x6a, 0x6b, 0x6f, 0x70, 0x71, 0x75, 0x76, 0x77, 0x7b, 0x7c, 0x7d, 0x81, 0x82, 0x83, 0x87, 0x88, 0x89, 0x8d, 0x8e, 0x8f, 0x93, 0x94, 0x95};
        for (const uint8 L : List) if (L == G) return true;
        return false;
    }
}

int32 NvGroupSection(int32 G) { return G >= 0 && G < NvGroupCount ? GGroupSection[G] : -1; }

const TCHAR* NvWeaponPrefix(int32 W) { return W >= 0 && W < 12 ? GWeaponPrefix[W] : TEXT(""); }
const TCHAR* NvGroupName(int32 G) { return G >= 0 && G < NvGroupCount ? GGroupNames[G] : TEXT(""); }

// port: 0x005f3a20 TESAnimGroup_LoadAnimGroup part (the group): the sequence name equals a group table name, case-insensitive (_stricmp against DAT_011977d8[m].pName);
//   no match = no group ("AnimGroup unable to find sequence": the _A / _B attack variants and the _Hurt walks are not groups; Locomotion\Hurt goes to the idle manager).
//   todo (read to the end, not ported): the group is made only when a note key matches the group's action note (DAT_01199a50[action][type]; the table's row width and the entry
//   fields at 0x011977d8 +0xc.. are not settled from the bytes), the action times, Decal:, Sound:, Enum:, morph and prn: keys. Also left out: the note keys
//   (prn:, Decal:, Sound:, Enum:, action times), the NonAccum priority copy (FNvPlayer::Sample), the loop-type warnings.
int32 NvGroupByName(const FString& Name)
{
    const int32* G = GroupMap().Find(Name.ToLower());
    return G ? *G : -1;
}

// port: 0x005f38d0 TESAnimGroup_ParseAnimGroupFilename full (after the last slash: "PA", the move prefix table 0x01197794, the weapon prefix table 0x011977a4).
void NvParseAnimFile(const FString& FileName, int32& Move, int32& Weapon, bool& bPowerArmor)
{
    FString F = BaseName(FileName);
    bPowerArmor = false; Move = 0; Weapon = 0;
    if (F.StartsWith(TEXT("PA"), ESearchCase::IgnoreCase)) { bPowerArmor = true; F = F.Mid(2); }
    for (int32 n = 1; n < 4; ++n) if (F.StartsWith(GMovePrefix[n], ESearchCase::IgnoreCase)) { Move = n; F = F.Mid(FCString::Strlen(GMovePrefix[n])); break; }
    for (int32 n = 1; n < 12; ++n) if (F.StartsWith(GWeaponPrefix[n], ESearchCase::IgnoreCase)) { Weapon = n; break; }
}

// The group a .kf file NAME suggests: only the Actors check uses it, to compare with the sequence name (the game has no file-name fallback: LoadAnimGroup 0x005f3a20).
int32 NvGroupOfFileName(const FString& FileName)
{
    FString F = BaseName(FileName);
    if (F.EndsWith(TEXT(".kf"), ESearchCase::IgnoreCase)) F.LeftChopInline(3);
    if (F.StartsWith(TEXT("PA"), ESearchCase::IgnoreCase)) F = F.Mid(2);
    for (int32 n = 1; n < 4; ++n) if (F.StartsWith(GMovePrefix[n], ESearchCase::IgnoreCase)) { F = F.Mid(FCString::Strlen(GMovePrefix[n])); break; }
    bool bW = false;
    for (int32 n = 1; n < 12 && !bW; ++n) if (F.StartsWith(GWeaponPrefix[n], ESearchCase::IgnoreCase)) { F = F.Mid(3); bW = true; }
    if (!bW && F.StartsWith(TEXT("mt"), ESearchCase::IgnoreCase)) F = F.Mid(2);       // "mt" = no weapon ("mtforward")
    int32 U = INDEX_NONE;
    if (F.FindLastChar(TEXT('_'), U) && (F.Len() - U - 1 == 1 || F.Mid(U + 1).Equals(TEXT("hurt"), ESearchCase::IgnoreCase))) F.LeftInline(U);
    if (const int32* G = GroupMap().Find(F.ToLower())) return *G;
    if (F.FindChar(TEXT('_'), U)) if (const int32* H = GroupMap().Find(F.Left(U).ToLower())) return *H;   // "handgrip1_plasmarifle": the group, then the weapon it is for
    return -1;
}

// ---------------------------------------------------------------- group resolution
// port: 0x00495740 ResolveAnimGroup part: every step in its order. Left out: the player-only branch (the player's own animation, a move flag 0x7000, a weapon section 4-6:
//   the group without its move flags first, before the iron-sights fallback); the player's groups are not resolved through this here.
namespace
{
    uint16 Res(const FNvAnimSet& S, uint16 A, bool bRec)
    {
        auto Has = [&](uint16 g) { const TArray<FString>* F = S.Files.Find(g); return F && F->Num() > 0; };
        const int32 Type = A & 0xFF;
        if (Has(A)) return A;
        if (A & 0x8000)
        {
            const uint16 R = Res(S, A & 0x7FFF, true);
            if ((R & 0xFF) == Type || (IsIronSights(Type) && (R & 0xFF) == ((A - 3) & 0xFF))) return R;
        }
        if (IsIronSights(Type)) return Res(S, A - 3, true);
        if (IsPitchSection(Type)) return 0;                                           // case 5, 6 of the game switch on the table field at +8 (ResolveAnimGroup)
        if (A & 0xF00)
        {
            const int32 W = (A & 0xF00) >> 8;
            if (W == 3) { if (Has((A & 0xF0FF) | 0x200)) return (A & 0xF0FF) | 0x200; }   // 2HM falls back to 1HM
            else if (W != 2 && W != 4) { if (Has((A & 0xF0FF) | 0x400)) return (A & 0xF0FF) | 0x400; }   // others to 1HP; 1HM, 1HP straight to no weapon
            if (Has(A & 0xF0FF)) return A & 0xF0FF;
        }
        if (A & 0x8000)
        {
            const uint16 R = Res(S, A & 0x7FFF, true);
            if ((R & 0xFF) == Type) return R;
        }
        if (A != 0)                                                                    // the original tests "asAnimGroup && 0x7f00" (always true for a non-zero group)
        {
            int32 T = 0xFF;
            switch (Type) { case 7: T = (A & 0x7F00) | 3; break; case 8: T = (A & 0x7F00) | 4; break; case 9: T = (A & 0x7F00) | 5; break; case 10: T = (A & 0x7F00) | 6; break; default: break; }
            if (T != 0xFF) { const uint16 R = Res(S, uint16(T), true); if ((R & 0xFF) == (T & 0xFF)) return R; }   // fast moves fall back to the normal speed
        }
        if (bRec) return 0;
        if (A & 0x7000) { const uint16 R = Res(S, A & 0xFFF, true); if ((R & 0xFF) == Type) return R; }
        if (Type) return Res(S, A & 0x7F00, false);                                    // last resort: the idle of the same move / weapon
        return 0;
    }
}
uint16 FNvAnimSet::Resolve(uint16 Packed, bool bRecursive) const
{
    const uint16 R = Res(*this, Packed, bRecursive);
    const TArray<FString>* F = Files.Find(R);
    return F && F->Num() ? R : uint16(0xFFFF);
}

// ---------------------------------------------------------------- file sets, clips, skeletons (cached)
namespace
{
    FCriticalSection GLock;
    int32 GKfGeneration = -1;
    TMap<FString, TArray<FString>> GKfByFolder;                // "meshes/characters/_male" -> its .kf files (full lower-case game paths)
    TMap<FString, TSharedPtr<const FNvAnimSet>> GSets;
    TMap<FString, TSharedPtr<const FKf>> GKfs;
    TMap<FString, TSharedPtr<const FNvSkeleton>> GSkels;
    TMap<FString, int32> GFileGroup;                           // .kf path -> group (-1 = none): the game names the group by the sequence inside the file, not by the file name

    void EnsureIndex(UNvGameReader& Reader)                    // caller holds GLock
    {
        if (GKfGeneration == Reader.Generation && !GKfByFolder.IsEmpty()) return;
        GKfByFolder.Reset(); GSets.Reset(); GKfs.Reset(); GSkels.Reset(); GFileGroup.Reset(); GKfGeneration = Reader.Generation;
        for (const FString& A : Reader.ListAssets(TEXT("meshes/")))
        {
            if (!A.EndsWith(TEXT(".kf"))) continue;
            int32 S = INDEX_NONE; A.FindLastChar(TEXT('/'), S);
            GKfByFolder.FindOrAdd(A.Left(S)).Add(A);
        }
    }
}

TSharedPtr<const FNvAnimSet> NvAnimSetFor(UNvGameReader& Reader, const FString& SkeletonPath, bool bFemale, const TArray<FString>& ExtraKf)
{
    FScopeLock Lock(&GLock);
    EnsureIndex(Reader);
    FString Sk = Slashes(SkeletonPath); int32 S = INDEX_NONE; Sk.FindLastChar(TEXT('/'), S);
    const FString Folder = S > 0 ? Sk.Left(S) : Sk;
    const FString Key = Folder + (bFemale ? TEXT("|f|") : TEXT("|m|")) + FString::Join(ExtraKf, TEXT(","));
    if (const TSharedPtr<const FNvAnimSet>* Have = GSets.Find(Key)) return *Have;
    TSharedRef<FNvAnimSet> Set = MakeShared<FNvAnimSet>();
    Set->Folder = Folder;
    // port: 0x00447330 ModelLoader_BuildKFFileList part: the skeleton folder's *.KF, then Locomotion\*.KF into the same list (Locomotion\Hurt goes to the idle manager, not here).
    //   + port: 0x008b73f0 (the actor's locomotion load) part: after it, Locomotion\Female (sex 1) else Locomotion\Male (Locomotion\Child for a child, the player's Toddler and the Hurt set: left out) and the name sort (FUN_00447300's file order not read).
    // later files replace earlier ones for the same group. ("IdleAnims" holds the IDLE records' animations: not groups, left to the AI.)
    TArray<FString> Folders = {Folder, Folder + TEXT("/locomotion"), Folder + (bFemale ? TEXT("/locomotion/female") : TEXT("/locomotion/male"))};
    auto Add = [&](const FString& File, TSet<uint16>& Fresh)
    {
        int32 Move, Weapon; bool bPa; NvParseAnimFile(File, Move, Weapon, bPa);
        int32 G;
        if (const int32* Known = GFileGroup.Find(File)) G = *Known;
        else
        {
            // TESAnimGroup_LoadAnimGroup @fnv 0x005f3a20: the group is the sequence name ("FastRight" even inside a file called ...fastbackward.kf); the file name only gives a fallback
            TArray<uint8> Bytes; FString E; FKf K; K.bNamesOnly = true;
            G = Reader.ReadAsset(File, Bytes, E) && K.Parse(Bytes, E) && K.Seqs.Num() ? NvGroupByName(K.Seqs[0].Name) : -1;
            GFileGroup.Add(File, G);
        }
        if (G < 0) return;
        const uint16 P = NvPackGroup(Move, Weapon, G, bPa);
        if (!Fresh.Contains(P)) { Fresh.Add(P); Set->Files.FindOrAdd(P).Reset(); }
        Set->Files.FindOrAdd(P).Add(File); ++Set->FileCount;
    };
    for (const FString& F : Folders)
    {
        const TArray<FString>* L = GKfByFolder.Find(F);
        if (!L) continue;
        TSet<uint16> Fresh;
        TArray<FString> Sorted = *L; Sorted.Sort();                                   // "_a" before "_b"
        for (const FString& File : Sorted) Add(File, Fresh);
    }
    { TSet<uint16> Fresh; for (const FString& E : ExtraKf) Add(Slashes(E.StartsWith(TEXT("meshes"), ESearchCase::IgnoreCase) ? E : TEXT("meshes\\") + E), Fresh); }   // KFFZ of a creature
    GSets.Add(Key, Set);
    return Set;
}

FString NvAnimFileFor(UNvGameReader& Reader, const FString& SkeletonPath, int32 Group, int32 AnimWeapon, int32 Move, bool bPowerArmor, bool bFemale)
{
    const TSharedPtr<const FNvAnimSet> Set = NvAnimSetFor(Reader, SkeletonPath, bFemale);
    const uint16 R = Set->Resolve(NvPackGroup(Move, AnimWeapon, Group, bPowerArmor));
    const FString* F = R == 0xFFFF ? nullptr : Set->File(R);
    return F ? *F : FString();
}

TSharedPtr<const FKf> NvLoadKf(UNvGameReader& Reader, const FString& Path, FString* Error)
{
    const FString Key = Slashes(Path);
    {
        FScopeLock Lock(&GLock);
        EnsureIndex(Reader);
        if (const TSharedPtr<const FKf>* Have = GKfs.Find(Key)) return *Have;
    }
    TArray<uint8> Bytes; FString E; TSharedPtr<FKf> K = MakeShared<FKf>();
    if (!Reader.ReadAsset(Key, Bytes, E) || !K->Parse(Bytes, E)) { K.Reset(); if (Error) *Error = E; }
    FScopeLock Lock(&GLock);
    GKfs.Add(Key, K);
    return K;
}

FTransform NvBoneToUE(const FNvBoneLocal& B)
{
    return FTransform(FQuat(-B.Q.X, B.Q.Y, -B.Q.Z, B.Q.W), FVector(B.T.X, -B.T.Y, B.T.Z) * NvUnitCm, FVector(B.S));
}

TSharedPtr<const FNvSkeleton> NvLoadSkeleton(UNvGameReader& Reader, const FString& Path)
{
    const FString Key = Slashes(Path);
    {
        FScopeLock Lock(&GLock);
        EnsureIndex(Reader);
        if (const TSharedPtr<const FNvSkeleton>* Have = GSkels.Find(Key)) return *Have;
    }
    TSharedRef<FNvSkeleton> Sk = MakeShared<FNvSkeleton>();
    Sk->Path = Key;
    TArray<uint8> Bytes; FString E; FNif N; N.bBones = true;
    if (!Reader.ReadAsset(Key, Bytes, E)) Sk->Error = E;
    else if (!N.Parse(Bytes, E)) Sk->Error = E;
    else
    {
        Sk->Bones = MoveTemp(N.Bones);
        Sk->Bound = N.Bound; Sk->Bodies = MoveTemp(N.Bodies);                         // the root's BSBound and the skeleton's own Havok bodies (collision, see NvActors.cpp)
        if (Sk->Bones.Num()) { Sk->Bones[0].T = FVector3f::ZeroVector; Sk->Bones[0].Q = FQuat4f::Identity; Sk->Bones[0].S = 1; }   // the game ignores the root node's transform (as the model reader does)
        TSet<FName> Used;
        for (int32 i = 0; i < Sk->Bones.Num(); ++i)
        {
            const FString L = Sk->Bones[i].Name.ToLower();
            if (!Sk->Index.Contains(L)) Sk->Index.Add(L, i);
            FName Nm(*Sk->Bones[i].Name);
            if (Nm.IsNone() || Used.Contains(Nm)) Nm = FName(*FString::Printf(TEXT("%s_dup%d"), *Sk->Bones[i].Name, i));
            Used.Add(Nm); Sk->Names.Add(Nm);
            FNvBoneLocal Lc; Lc.T = Sk->Bones[i].T; Lc.Q = Sk->Bones[i].Q; Lc.S = Sk->Bones[i].S;
            const FTransform Local = NvBoneToUE(Lc);
            Sk->ModelUE.Add(Sk->Bones[i].Parent < 0 ? Local : Local * Sk->ModelUE[Sk->Bones[i].Parent]);
        }
    }
    FScopeLock Lock(&GLock);
    GSkels.Add(Key, Sk);
    return Sk;
}

// ---------------------------------------------------------------- playing
namespace
{
    // atol of a text key's value after its label ("Blend: 6" -> 6): TESAnimGroup parsing @fnv 0x005f3a20 (frames, a byte); 0 when the sequence has no such key
    int32 KeyFrames(const FKfSeq& S, const TCHAR* Label)
    {
        for (const FNif::FTextKey& K : S.Keys)
            if (K.Text.StartsWith(Label, ESearchCase::IgnoreCase)) return FCString::Atoi(*K.Text.Mid(FCString::Strlen(Label)).TrimStart());
        return 0;
    }
}
// port: 0x004949a0 Animation_StartGroup part (the duration): fAnimationDefaultBlend; the fading group's GetMaxByte 0x00495520 and the new group's GetMaxOfTwoBytes 0x004954e0
//   (text-key frames), the larger one / 30 (exe data 0x0101db88); divided by fAnimationMult. Left out: the menu-mode / menu 1036 blend (fMenuModeAnimBlend), an NPC's movement
//   groups 177-199 switching between moving and not (0.5 s, DAT_01016248), the player's special idle -> 0, force -> 0.
float NvBlendTime(const FKfSeq* Prev, const FKfSeq& Next, float DefaultBlend, float AnimMult)
{
    const int32 Blend = KeyFrames(Next, TEXT("Blend:")), In = KeyFrames(Next, TEXT("BlendIn:"));
    int32 Frames = FMath::Max(In, Blend);                                           // GetMaxOfTwoBytes: max(BlendIn, Blend) of the new group
    if (Prev) Frames = FMath::Max(Frames, FMath::Max(KeyFrames(*Prev, TEXT("BlendOut:")), KeyFrames(*Prev, TEXT("Blend:"))));   // GetMaxByte: max(BlendOut, Blend) of the group that fades out
    const float Duration = Frames > 0 ? Frames / 30.f : DefaultBlend;               // 30.0: exe data 0x0101db88
    return AnimMult > 1e-6f ? Duration / AnimMult : Duration;
}
// port: 0x004994f0 Animation_BlendOut part (the duration): fAnimationDefaultBlend, or the fading group's GetMaxByte 0x00495520 frames / 30; divided by fAnimationMult.
float NvBlendOutTime(const FKfSeq& Out, float DefaultBlend, float AnimMult)
{
    const int32 Frames = FMath::Max(KeyFrames(Out, TEXT("BlendOut:")), KeyFrames(Out, TEXT("Blend:")));
    const float Duration = Frames > 0 ? Frames / 30.f : DefaultBlend;
    return AnimMult > 1e-6f ? Duration / AnimMult : Duration;
}

// port: NiControllerSequence time (NifLoopTime in NifFile.cpp: frequency, start / stop, cycle loop / reverse / clamp) part: phase offsets and sync sequences left out.
float FNvPlayer::KeyTime() const
{
    if (!Valid()) return 0;
    const FKfSeq& Q = S();
    return NifLoopTime(Elapsed * Speed, Q.Freq, 0.f, Q.Start, Q.Stop, Q.Cycle);
}

void FNvPlayer::Bind(const FNvSkeleton& Sk)
{
    TrackBone.Reset(); BoneTrack.Init(-1, Sk.Bones.Num());
    if (!Valid()) return;
    for (const FKfTrack& T : S().Tracks) TrackBone.Add(T.bTransform ? Sk.BoneOf(T.Node) : INDEX_NONE);
    for (int32 i = 0; i < TrackBone.Num(); ++i) if (TrackBone[i] >= 0 && BoneTrack[TrackBone[i]] < 0) BoneTrack[TrackBone[i]] = i;   // the first track named for a bone drives it
    // Sample removes accumulated travel from the root even when the KF only contains NonAccum.
    // Include that resulting root in the UE blend; otherwise Eval silently restores the skeleton's standing root height.
    // src: NiBlendAccumTransformInterpolator::UpdateAccumulatedTransform 00a397b0; Animation reset 004964d0 (same removal as Sample).
    const int32 Root = Sk.BoneOf(S().AccumRoot), NonAccum = Sk.BoneOf(S().AccumRoot + TEXT(" NonAccum"));
    if (Root >= 0 && NonAccum >= 0 && BoneTrack[Root] < 0 && BoneTrack[NonAccum] >= 0) BoneTrack[Root] = BoneTrack[NonAccum];
}

// port: 0x00a397b0 NiBlendAccumTransformInterpolator::UpdateAccumulatedTransform part: the accumulation root's travel is not in the drawn pose (the actor moves by it:
//   ApplyRootTravel in NvPackages.cpp); with a NonAccum track the root stays at the origin. Left out: UpdateAccumulation's 'relative to the start' transform and its facing part
//   (without a NonAccum track the root's horizontal travel is held at the first key instead).
void FNvPlayer::Sample(const FNvSkeleton& Sk, TArray<FNvBoneLocal>& Pose) const
{
    if (Pose.Num() != Sk.Bones.Num())
    {
        Pose.SetNum(Sk.Bones.Num());
        for (int32 i = 0; i < Sk.Bones.Num(); ++i) { Pose[i].T = Sk.Bones[i].T; Pose[i].Q = Sk.Bones[i].Q; Pose[i].S = Sk.Bones[i].S; }
    }
    if (!Valid()) return;
    const FKfSeq& Q = S();
    const float T = KeyTime();
    // Accumulation. The accumulation root ("Bip01") track is the actor's TRAVEL: the game takes it out of the pose and moves the reference by it (NiBlendAccumTransformInterpolator::UpdateAccumulatedTransform
    // @fnv 0x00a397b0 accumulates the root's motion and hands the node the pose relative to the start; Animation reset @fnv 0x004964d0 clears the accumulated translation; the root node's rotation is set to
    // identity), and LoadAnimGroup (tesanimgroup.cpp 0x005f3a20) gives the "<root> NonAccum" track the same priority as the root track: that node carries the pelvis pose and facing. So while a clip with a
    // NonAccum track plays, the root node itself stays at the origin (measured too: in the idle the NonAccum node has T z 66.3 and the root keeps its rest z 67.8: doubled). Proven: the travel is removed and
    // the NonAccum track pairs with the root; the "relative to the start" maths and the facing part of the accumulation are not ported (root motion belongs to the AI wave).
    const int32 AccumBone = Sk.BoneOf(Q.AccumRoot);
    const FString NonAccum = Q.AccumRoot + TEXT(" NonAccum");
    bool bNonAccum = false;
    for (const FKfTrack& K : Q.Tracks) if (K.bTransform && K.Node.Equals(NonAccum, ESearchCase::IgnoreCase)) { bNonAccum = true; break; }
    if (bNonAccum && AccumBone >= 0) { Pose[AccumBone].T = FVector3f::ZeroVector; Pose[AccumBone].Q = FQuat4f::Identity; Pose[AccumBone].S = 1.f; }
    for (int32 i = 0; i < Q.Tracks.Num() && i < TrackBone.Num(); ++i)
    {
        const int32 B = TrackBone[i];
        if (B < 0) continue;
        const bool bAccum = B == AccumBone;
        if (bAccum && bNonAccum) continue;                                              // its travel is for the actor (FKfSeq::Sample gives it: root motion comes with the AI wave)
        FVector3f P = Pose[B].T; FQuat4f R = Pose[B].Q; float Sc = Pose[B].S; uint8 Mask;
        Q.Sample(i, T, P, R, Sc, Mask);
        if (bInPlace && bAccum && (Mask & 1))                                           // an accumulation root with no NonAccum track: hold its horizontal travel at the first key
        {
            FVector3f P0 = P; FQuat4f R0 = R; float S0 = Sc; uint8 M0;
            Q.Sample(i, Q.Start, P0, R0, S0, M0);
            P.X = P0.X; P.Y = P0.Y;
        }
        if (Mask & 1) Pose[B].T = P;
        if (Mask & 2) Pose[B].Q = R;
        if (Mask & 4) Pose[B].S = Sc;
    }
}

// port: 0x004949a0 Animation_StartGroup part (the section): the group table's section, 20 -> 1 and 21 -> 4; idle (0) and movement (1) are separate sections, both run.
int32 FNvPoser::SectionOf(int32 Group)
{
    int32 Sec = NvGroupSection(Group);
    if (Sec == 20) Sec = 1; else if (Sec == 21) Sec = 4;
    return Sec >= 0 && Sec < Sections ? Sec : -1;
}

// port: 0x004949a0 Animation_StartGroup part: the section's sequence is replaced; the same sequence still running is left as it is (an active sequence returns at once);
//   a duration under 0.01 s (DAT_01016408) puts the new one in at full weight; with the previous one running it cross-fades from it (NiControllerManager_CrossFade), with none it
//   blends from the nodes' current transforms (NiControllerManager_BlendFromPose); the previous one is then deactivated. The duration: NvBlendTime.
//   Left out: the weapon sections' weights (4-6), the menu / Pip-Boy branches, the block-group (section 2) and reload clears, sync of same-type groups (CanSyncTo / 0x00a351d0),
//   the foot-IK bone refresh before BlendFromPose.
bool FNvPoser::Start(int32 Section, const FNvPlayer& Next, float BlendSeconds)
{
    if (Section < 0 || Section >= Sections) return false;
    FNvLayer& Ly = L[Section];
    if (Ly.Cur.Valid() && Ly.Cur.Kf == Next.Kf && Ly.Cur.Seq == Next.Seq) return true;
    Ly.Prev = FNvPlayer(); Ly.From.Reset();
    if (BlendSeconds >= 0.01f) { if (Ly.Cur.Valid()) Ly.Prev = Ly.Cur; else if (Last.Num()) Ly.From = Last; }
    Ly.Blend = (Ly.Prev.Valid() || Ly.From.Num()) ? 0.f : 1.f; Ly.BlendTime = BlendSeconds;
    Ly.Cur = Next;
    return true;
}

// port: 0x004994f0 Animation_BlendOut part: the section's sequence fades out (Animation_ClearGroup(section, time)) over fAnimationDefaultBlend or its GetMaxByte frames / 30,
//   divided by fAnimationMult (the caller passes NvBlendTime(Seq, nothing)). Left out: the weapon sections (4 / 20 with a weapon drawn: groups 5 / 6 cleared, the action restore).
void FNvPoser::BlendOut(int32 Section, float Seconds)
{
    if (Section < 0 || Section >= Sections || !L[Section].Cur.Valid()) return;
    FNvLayer& Ly = L[Section];
    if (Seconds < 0.01f) { Ly = FNvLayer(); return; }
    Ly.Prev = Ly.Cur; Ly.Cur = FNvPlayer(); Ly.From.Reset(); Ly.Blend = 0; Ly.BlendTime = Seconds;
}

void FNvPoser::Advance(float Dt, uint32 SectionMask)
{
    for (FNvLayer& Ly : L)
    {
        if (!(SectionMask & (1u << (&Ly - L)))) continue;   // port: 0x00491180 Animation_Update part: a section not updated keeps its time (SetTime(last - step))
        if (!Ly.Cur.Valid())
        {   // a section fading out (BlendOut): the old sequence runs with weight 1 - Blend until it is gone
            if (Ly.Prev.Valid()) { Ly.Prev.Elapsed += Dt; Ly.Blend = Ly.BlendTime > 1e-4f ? FMath::Min(1.f, Ly.Blend + Dt / Ly.BlendTime) : 1.f; if (Ly.Blend >= 1) Ly = FNvLayer(); }
            continue;
        }
        Ly.Cur.Elapsed += Dt;
        if (Ly.Blend < 1 && Ly.BlendTime > 1e-4f) { Ly.Blend = FMath::Min(1.f, Ly.Blend + Dt / Ly.BlendTime); if (Ly.Prev.Valid()) Ly.Prev.Elapsed += Dt; }
        if (Ly.Blend >= 1) { Ly.Prev = FNvPlayer(); Ly.From.Reset(); }
    }
}

// port: 0x00a36bd0 NiBlendInterpolator::UpdatePriorityData part (per bone): every running sequence with a track for the bone is an item at that track's priority; the highest priority
//   takes the bone weighted by its ease (a section's new sequence fades in with Blend; the one it cross-fades from, or the pose it blends from, fades out with 1 - Blend); the next
//   priority gets what the first leaves; equal priorities share by weight. A bone no running sequence drives keeps its last transform (Last; the rest pose before the first frame).
//   Left out: priority levels below the top two.
void FNvPoser::Eval(const FNvSkeleton& Sk, TArray<FNvBoneLocal>& Pose) const
{
    struct FItem { const FNvPlayer* P; float W; const TArray<FNvBoneLocal>* Fixed = nullptr; TArray<FNvBoneLocal> Pose; };   // Fixed: a BlendFromPose start pose, at its section's priority
    TArray<FItem> Items;
    for (const FNvLayer& Ly : L)
    {
        if (!Ly.Cur.Valid()) { if (Ly.Prev.Valid()) { FItem& Out = Items.AddDefaulted_GetRef(); Out.P = &Ly.Prev; Out.W = 1.f - Ly.Blend; } continue; }   // BlendOut
        const bool bFade = Ly.Blend < 1 && (Ly.Prev.Valid() || Ly.From.Num());
        FItem& C = Items.AddDefaulted_GetRef(); C.P = &Ly.Cur; C.W = bFade ? Ly.Blend : 1.f;
        if (bFade && Ly.Prev.Valid()) { FItem& Pv = Items.AddDefaulted_GetRef(); Pv.P = &Ly.Prev; Pv.W = 1.f - Ly.Blend; }
        else if (bFade) { FItem& Fr = Items.AddDefaulted_GetRef(); Fr.P = &Ly.Cur; Fr.W = 1.f - Ly.Blend; Fr.Fixed = &Ly.From; }
    }
    const bool bHaveLast = Last.Num() == Sk.Bones.Num();
    Pose.SetNum(Sk.Bones.Num());
    for (int32 i = 0; i < Pose.Num(); ++i) { if (bHaveLast) Pose[i] = Last[i]; else { Pose[i].T = Sk.Bones[i].T; Pose[i].Q = Sk.Bones[i].Q; Pose[i].S = Sk.Bones[i].S; } }
    for (FItem& It : Items) if (!It.Fixed) It.P->Sample(Sk, It.Pose);
    for (int32 B = 0; B < Pose.Num(); ++B)
    {
        int32 Top = INT32_MIN, Next = INT32_MIN;
        for (const FItem& It : Items) if (It.P->Drives(B)) { const int32 Pr = It.P->BonePriority(B); if (Pr > Top) { Next = Top; Top = Pr; } else if (Pr < Top && Pr > Next) Next = Pr; }
        if (Top == INT32_MIN) continue;
        float EaseTop = 0; for (const FItem& It : Items) if (It.P->Drives(B) && It.P->BonePriority(B) == Top) EaseTop += It.W;
        EaseTop = FMath::Min(EaseTop, 1.f);
        FVector3f T = FVector3f::ZeroVector; FQuat4f Q(0, 0, 0, 0); float Sc = 0, Wsum = 0; bool bHave = false; FQuat4f Ref = FQuat4f::Identity;
        for (const FItem& It : Items)
        {
            if (!It.P->Drives(B)) continue;
            const int32 Pr = It.P->BonePriority(B);
            const float W = Pr == Top ? It.W : (Pr == Next && Next != INT32_MIN ? It.W * (1.f - EaseTop) : 0.f);
            if (W <= 0.f) continue;
            const FNvBoneLocal& V = It.Fixed ? (*It.Fixed)[FMath::Min(B, It.Fixed->Num() - 1)] : It.Pose[B];
            if (!bHave) { Ref = V.Q; bHave = true; }
            FQuat4f Qv = V.Q; if ((Qv | Ref) < 0.f) Qv = FQuat4f(-Qv.X, -Qv.Y, -Qv.Z, -Qv.W);
            T += V.T * W; Q = FQuat4f(Q.X + Qv.X * W, Q.Y + Qv.Y * W, Q.Z + Qv.Z * W, Q.W + Qv.W * W); Sc += V.S * W; Wsum += W;
        }
        if (Wsum <= 1e-6f) continue;
        Pose[B].T = T / Wsum; Pose[B].S = Sc / Wsum;
        const float N = FMath::Sqrt(Q.X * Q.X + Q.Y * Q.Y + Q.Z * Q.Z + Q.W * Q.W);
        Pose[B].Q = N > 1e-8f ? FQuat4f(Q.X / N, Q.Y / N, Q.Z / N, Q.W / N) : Ref;
    }
    Last = Pose;
}

// ---------------------------------------------------------------- the animation half of the "Actors" check
// a: every .kf under meshes/ parses (99% needed); b: the group table and 25 resolved files for the human male skeleton; d: an idle sampled at 0 and 1 s.
bool NvAnimCheck(UNvGameReader& Reader, FString& Report)
{
    bool bOk = true;
    // ---- a
    const double T0 = FPlatformTime::Seconds();
    TArray<FString> Files;
    for (const FString& A : Reader.ListAssets(TEXT("meshes/"))) if (A.EndsWith(TEXT(".kf"))) Files.Add(A);
    int32 Parsed = 0, Failed = 0, Seqs = 0, NoGroup = 0, NameMismatch = 0, NameMatch = 0, FileNameOnly = 0;
    int64 Keys = 0, Tracks = 0;
    TArray<FString> Fails; TMap<FString, int32> FailKinds, Skipped, Kinds, UnknownNames, BsVersions;
    TMap<int32, int32> PerGroup;
    TArray<FString> Mismatch;
    for (int32 i = 0; i < Files.Num(); ++i)
    {
        TArray<uint8> Bytes; FString E; FKf K;
        if (!Reader.ReadAsset(Files[i], Bytes, E)) { ++Failed; if (Fails.Num() < 30) Fails.Add(Files[i] + TEXT(": read: ") + E); FailKinds.FindOrAdd(TEXT("read: ") + E.Left(40))++; continue; }
        if (!K.Parse(Bytes, E)) { ++Failed; if (Fails.Num() < 30) Fails.Add(Files[i] + TEXT(": ") + E); FailKinds.FindOrAdd(E.Left(40))++; continue; }
        ++Parsed; Seqs += K.Seqs.Num(); Keys += K.TotalKeys(); BsVersions.FindOrAdd(FString::FromInt(int32(K.BsVersion)))++;
        for (const TPair<FString, int32>& P : K.NotRead) Skipped.FindOrAdd(P.Key) += P.Value;
        for (const TPair<FString, int32>& P : K.KeyKinds) Kinds.FindOrAdd(P.Key) += P.Value;
        const int32 FileGroup = NvGroupOfFileName(Files[i]);
        for (const FKfSeq& S : K.Seqs)
        {
            Tracks += S.Tracks.Num();
            const int32 G = NvGroupByName(S.Name);
            if (G < 0) { ++NoGroup; UnknownNames.FindOrAdd(S.Name)++; }
            else { PerGroup.FindOrAdd(G)++; if (FileGroup < 0) ++FileNameOnly; else if (FileGroup == G) ++NameMatch; else { ++NameMismatch; if (Mismatch.Num() < 10) Mismatch.Add(FString::Printf(TEXT("%s: file says %s, sequence says %s"), *Files[i], NvGroupName(FileGroup), *S.Name)); } }
        }
    }
    const double Pct = Files.Num() ? 100.0 * Parsed / Files.Num() : 0.0;
    if (Pct < 99.0) bOk = false;
    Report += FString::Printf(TEXT("A. ANIMATION FILES (.kf under meshes/)\nfiles %d, parsed OK %d (%.2f%%), failed %d, time %.1fs\nsequences %d, controlled blocks %lld, total keys (key + spline control points) %lld\n"), Files.Num(), Parsed, Pct, Failed, FPlatformTime::Seconds() - T0, Seqs, Tracks, Keys);
    Report += TEXT("nif streams (bs version): "); for (const TPair<FString, int32>& P : BsVersions) Report += FString::Printf(TEXT(" %s x%d"), *P.Key, P.Value); Report += TEXT("\n");
    Report += TEXT("failure kinds:\n"); for (const TPair<FString, int32>& P : FailKinds) Report += FString::Printf(TEXT("  %5d  %s\n"), P.Value, *P.Key);
    Report += TEXT("first failures (up to 30):\n"); for (const FString& F : Fails) Report += TEXT("  ") + F + TEXT("\n");
    Report += TEXT("block types in the files that no reader opened (skipped), by name -> blocks:\n");
    Skipped.KeySort([](const FString& A, const FString& B) { return A < B; }); for (const TPair<FString, int32>& P : Skipped) Report += FString::Printf(TEXT("  %-40s %d\n"), *P.Key, P.Value);
    Report += TEXT("key channels read, by kind -> count:\n");
    Kinds.KeySort([](const FString& A, const FString& B) { return A < B; }); for (const TPair<FString, int32>& P : Kinds) Report += FString::Printf(TEXT("  %-24s %d\n"), *P.Key, P.Value);
    Report += FString::Printf(TEXT("sequence names that are not in the group table: %d sequences%s\n"), NoGroup, UnknownNames.Num() ? TEXT(" (name x count)") : TEXT(""));
    { int32 N = 0; UnknownNames.ValueSort([](int32 A, int32 B) { return A > B; }); for (const TPair<FString, int32>& P : UnknownNames) { if (N++ >= 30) break; Report += FString::Printf(TEXT("  %-32s %d\n"), *P.Key, P.Value); } }
    Report += FString::Printf(TEXT("file-name group vs sequence-name group: agree %d, differ %d, file name gives none %d\n"), NameMatch, NameMismatch, FileNameOnly);
    for (const FString& M : Mismatch) Report += TEXT("  ") + M + TEXT("\n");
    const int32 Used = PerGroup.Num();
    Report += FString::Printf(TEXT("groups seen in the files: %d of %d\n\n"), Used, NvGroupCount);

    // ---- b
    Report += FString::Printf(TEXT("B. ANIMATION GROUP TABLE\ngroups in the table: %d (ANIM_GROUP_COUNT 245); weapon prefixes: "), NvGroupCount);
    for (int32 w = 0; w < 12; ++w) Report += FString::Printf(TEXT("%d=%s "), w, w ? NvWeaponPrefix(w) : TEXT("(none)"));
    const FString Skel = TEXT("meshes\\characters\\_male\\skeleton.nif");
    const TSharedPtr<const FNvAnimSet> Set = NvAnimSetFor(Reader, Skel, false);
    const TSharedPtr<const FNvAnimSet> SetF = NvAnimSetFor(Reader, Skel, true);
    Report += FString::Printf(TEXT("\nhuman male skeleton folder %s: %d files in %d packed groups (female: %d files in %d)\n"), *Set->Folder, Set->FileCount, Set->Files.Num(), SetF->FileCount, SetF->Files.Num());
    struct FAsk { int32 Group, Weapon, Move; bool bPa; const TCHAR* Say; };
    const FAsk Ask[] = {
        {NvGIdle, 0, 0, false, TEXT("standing idle")}, {NvGForward, 0, 0, false, TEXT("walk forward")}, {NvGBackward, 0, 0, false, TEXT("walk back")}, {NvGLeft, 0, 0, false, TEXT("walk left")}, {NvGRight, 0, 0, false, TEXT("walk right")},
        {NvGFastForward, 0, 0, false, TEXT("run forward")}, {NvGFastBackward, 0, 0, false, TEXT("run back")}, {NvGFastLeft, 0, 0, false, TEXT("run left")}, {NvGFastRight, 0, 0, false, TEXT("run right")},
        {NvGTurnLeft, 0, 0, false, TEXT("turn left")}, {NvGTurnRight, 0, 0, false, TEXT("turn right")}, {NvGIdle, 0, NvMoveSneak, false, TEXT("sneak idle")}, {NvGForward, 0, NvMoveSneak, false, TEXT("sneak forward")},
        {NvGIdle, 0, NvMoveSwim, false, TEXT("swim idle")}, {NvGDeath, 0, 0, false, TEXT("death (no weapon)")}, {NvGIdle, 1, 0, false, TEXT("hand to hand idle")}, {NvGIdle, 2, 0, false, TEXT("1HM idle")},
        {NvGIdle, 4, 0, false, TEXT("1HP idle")}, {NvGIdle, 5, 0, false, TEXT("2HR idle")}, {NvGAim, 4, 0, false, TEXT("1HP aim")}, {NvGAim, 5, 0, false, TEXT("2HR aim")}, {NvGEquip, 4, 0, false, TEXT("1HP equip")},
        {NvGHolster, 5, 0, false, TEXT("2HR holster")}, {NvGAttackLeft, 2, 0, false, TEXT("1HM attack left")}, {NvGForward, 4, 0, false, TEXT("1HP walk forward")},
        {NvGForward, 0, 0, true, TEXT("PA walk forward")}, {NvGFastForward, 5, 0, false, TEXT("2HR run forward")},
    };
    int32 Yes = 0, N = 0;
    for (const FAsk& A : Ask)
    {
        const uint16 P = NvPackGroup(A.Move, A.Weapon, A.Group, A.bPa), R = Set->Resolve(P);
        const FString* F = R == 0xFFFF ? nullptr : Set->File(R);
        TArray<uint8> Bytes; FString E; const bool bThere = F && Reader.ReadAsset(*F, Bytes, E);
        const bool bLastResort = R != 0xFFFF && (R & 0xFF) != A.Group;                 // ResolveAnimGroup ended at the idle: for Death / Recoil ... that is "no clip" (ANvActor::StartGroup refuses it)
        ++N; if (bThere) ++Yes;
        Report += FString::Printf(TEXT("  %-20s group %3d %-12s weapon %-4s move %d%s packed %04X -> %04X  %s  exists %s%s\n"), A.Say, A.Group, NvGroupName(A.Group), A.Weapon ? NvWeaponPrefix(A.Weapon) : TEXT("-"), A.Move, A.bPa ? TEXT(" PA") : TEXT(""), P, R, F ? **F : TEXT("(none)"), bThere ? TEXT("yes") : TEXT("NO"), bLastResort ? TEXT("  [last-resort idle: no clip for this group]") : TEXT(""));
    }
    Report += FString::Printf(TEXT("%d of %d asked groups resolved to a file that exists\n"), Yes, N);
    if (Yes < N - 3) bOk = false;                                                       // a few (PA, swim) may be missing from the human set: more than 3 is a rule bug

    // ---- d
    Report += TEXT("\nD. IDLE SAMPLED (human male skeleton, standing idle)\n");
    const TSharedPtr<const FNvSkeleton> Sk = NvLoadSkeleton(Reader, Skel);
    Report += FString::Printf(TEXT("skeleton %s: %d bones%s%s\n"), *Sk->Path, Sk->Bones.Num(), Sk->Error.IsEmpty() ? TEXT("") : TEXT(", ERROR "), *Sk->Error);
    const FString IdleFile = NvAnimFileFor(Reader, Skel, NvGIdle);
    const TSharedPtr<const FKf> Kf = IdleFile.IsEmpty() ? nullptr : NvLoadKf(Reader, IdleFile);
    if (!Sk->Ok() || !Kf.IsValid() || Kf->Seqs.IsEmpty()) { Report += TEXT("idle or skeleton not loaded\n"); return false; }
    FNvPlayer Pl; Pl.Kf = Kf; Pl.Seq = 0; Pl.Bind(*Sk);
    int32 Bound = 0; for (int32 B : Pl.TrackBone) if (B >= 0) ++Bound;
    Report += FString::Printf(TEXT("clip %s: sequence '%s', %.2f..%.2f s, cycle %u, %d tracks (%d bound to skeleton bones), %d text keys, accumulation root '%s', blend %.3f s (the clip's own text keys; 0 = the GMST default applies)\n"), *IdleFile, *Pl.S().Name, Pl.S().Start, Pl.S().Stop, Pl.S().Cycle, Pl.S().Tracks.Num(), Bound, Pl.S().Keys.Num(), *Pl.S().AccumRoot, NvBlendTime(nullptr, Pl.S(), 0.f, 1.f));
    const TCHAR* Names5[5] = {TEXT("Bip01 Pelvis"), TEXT("Bip01 Spine1"), TEXT("Bip01 Head"), TEXT("Bip01 L Hand"), TEXT("Bip01 R Thigh")};
    TArray<FNvBoneLocal> P0, P1; Pl.Elapsed = 0; Pl.Sample(*Sk, P0); Pl.Elapsed = 1.f; Pl.Sample(*Sk, P1);
    float MaxMove = 0; bool bAnyMove = false;
    for (const TCHAR* Nm : Names5)
    {
        const int32 B = Sk->BoneOf(Nm);
        if (B < 0) { Report += FString::Printf(TEXT("  %-16s not in the skeleton\n"), Nm); bOk = false; continue; }
        const FRotator R0 = FRotator(FQuat(P0[B].Q.X, P0[B].Q.Y, P0[B].Q.Z, P0[B].Q.W)), R1 = FRotator(FQuat(P1[B].Q.X, P1[B].Q.Y, P1[B].Q.Z, P1[B].Q.W));
        Report += FString::Printf(TEXT("  %-16s rest T(%.3f %.3f %.3f)  t=0: T(%.3f %.3f %.3f) turn(p %.2f y %.2f r %.2f)  t=1s: T(%.3f %.3f %.3f) turn(p %.2f y %.2f r %.2f)\n"), Nm,
            Sk->Bones[B].T.X, Sk->Bones[B].T.Y, Sk->Bones[B].T.Z, P0[B].T.X, P0[B].T.Y, P0[B].T.Z, R0.Pitch, R0.Yaw, R0.Roll, P1[B].T.X, P1[B].T.Y, P1[B].T.Z, R1.Pitch, R1.Yaw, R1.Roll);
        const float Mv = FVector3f::Dist(P0[B].T, P1[B].T) + FMath::RadiansToDegrees(P0[B].Q.AngularDistance(P1[B].Q));
        MaxMove = FMath::Max(MaxMove, Mv); bAnyMove |= Mv > 1e-4f;
    }
    Report += FString::Printf(TEXT("largest change between t=0 and t=1s over these bones: %.4f (units + degrees): %s\n"), MaxMove, bAnyMove ? TEXT("the pose moves") : TEXT("NO CHANGE (check the sampler)"));
    if (!bAnyMove) bOk = false;
    // model-space spots (UE cm, feet at z = 0) at rest and in the idle pose: a standing idle keeps the head high and brings the hands down to the hips (a wrong quaternion or composition order would not)
    TArray<FNvBoneLocal> Rest; FNvPlayer NoClip; NoClip.Sample(*Sk, Rest);
    auto At = [&](const TArray<FNvBoneLocal>& Ps, int32 B)
    {
        FTransform M = NvBoneToUE(Ps[B]);
        for (int32 p = Sk->Bones[B].Parent; p >= 0; p = Sk->Bones[p].Parent) M = M * NvBoneToUE(Ps[p]);
        return M.GetLocation();
    };
    float HeadZ = 0, HandZ = 0, RestHeadZ = 0;
    for (const TCHAR* Nm : {TEXT("Bip01 Head"), TEXT("Bip01 L Hand"), TEXT("Bip01 R Hand"), TEXT("Bip01 L Foot")})
    {
        const int32 B = Sk->BoneOf(Nm); if (B < 0) continue;
        const FVector A = At(Rest, B), I = At(P0, B);
        if (FCString::Strcmp(Nm, TEXT("Bip01 Head")) == 0) { HeadZ = I.Z; RestHeadZ = A.Z; }
        if (FCString::Strcmp(Nm, TEXT("Bip01 L Hand")) == 0) HandZ = I.Z;
        Report += FString::Printf(TEXT("  model space %-14s rest (%.1f, %.1f, %.1f) cm   idle t=0 (%.1f, %.1f, %.1f) cm\n"), Nm, A.X, A.Y, A.Z, I.X, I.Y, I.Z);
    }
    for (int32 p = Sk->BoneOf(TEXT("Bip01 Head")); p >= 0; p = Sk->Bones[p].Parent)       // the chain head -> root: where the pose leaves the rest pose
    {
        const FQuat4f Qr = Rest[p].Q, Qi = P0[p].Q;
        Report += FString::Printf(TEXT("    chain %-18s local T rest (%.2f %.2f %.2f) idle (%.2f %.2f %.2f)  turn off rest by %.1f deg  scale %.3f / %.3f\n"), *Sk->Bones[p].Name, Rest[p].T.X, Rest[p].T.Y, Rest[p].T.Z, P0[p].T.X, P0[p].T.Y, P0[p].T.Z, FMath::RadiansToDegrees(Qr.AngularDistance(Qi)), Rest[p].S, P0[p].S);
    }
    const bool bStanding = FMath::Abs(HeadZ - RestHeadZ) < 25.f && HandZ < HeadZ - 40.f;   // head within 25 cm of its rest height, hands brought down
    Report += FString::Printf(TEXT("standing pose %s (head %.0f cm high, left hand %.0f cm below it)\n"), bStanding ? TEXT("looks right") : TEXT("DOES NOT LOOK RIGHT"), HeadZ, HeadZ - HandZ);
    if (!bStanding) bOk = false;
    return bOk;
}
