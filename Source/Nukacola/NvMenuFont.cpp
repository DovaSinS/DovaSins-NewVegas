// NvMenuFont.cpp: the game's own bitmap fonts. Ported from src/bsmenu/font.cpp (decompile): the .fnt file is a FontData
// (fBaseLine, texture count, 8 texture names, 256 glyph records), each texture is TEXTURES\FONTS\<name>.TEX (two uint32 sizes
// then width*height*4 bytes), and the text sizing is FontManager::GetStringDimensions (0x00a1b020).
// Which files: Fallout.ini [Fonts] sFontFile_N (game folder next to Data; Fallout_default.ini when the player ini is not there).
// The decompile has no default names of its own (the names live in the ini), so there is no built-in fallback list. A font whose file or texture
// is missing is simply not loaded (font.cpp Font::LoadFont): no substitute.
#include "NvPlayer.h"
#include "Engine/Texture2D.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Styling/SlateBrush.h"

namespace
{
constexpr int32 kFontHeaderBytes = 8 + 8 * 36;          // fBaseLine + iTextureCount + 8 x (type int + 32 char name)
constexpr int32 kGlyphBytes = 56;                       // int texture, 4 x (u,v), width, height, lead, spacing, top
constexpr int32 kFntBytes = kFontHeaderBytes + 256 * kGlyphBytes;   // 14632: the size of every shipped .fnt

FString AssetPath(const FString& P)
{
    FString S = P; S.ReplaceInline(TEXT("\\"), TEXT("/")); S.TrimStartAndEndInline(); return S.ToLower();
}

// @fnv 0x00a122b0
uint8 NormalizeSmartQuotes(uint8 C)
{
    switch (C) { case 0x91: case 0x92: return '\''; case 0x93: case 0x94: return '"'; default: return C; }
}
uint8 ToByte(TCHAR C) { return C < 256 ? NormalizeSmartQuotes(uint8(C)) : uint8('?'); }
}   // namespace

FNvFonts& FNvFonts::Get() { static FNvFonts F; return F; }

FString FNvFonts::IniValue(const FString& Section, const FString& Key) const
{
    if (const FString* V = Ini.Find(Section.ToLower() + TEXT("|") + Key.ToLower())) return *V;
    return FString();
}

FString FNvFonts::PrefsPath() { return FPaths::ProjectSavedDir() / TEXT("NvPrefs.ini"); }
void FNvFonts::SetIniValue(const FString& Section, const FString& Key, const FString& Value)
{
    const FString K = Section.ToLower() + TEXT("|") + Key.ToLower();
    Ini.Add(K, Value); Prefs.Add(K, TPair<FString, FString>(Section, Key + TEXT("=") + Value));
}
bool FNvFonts::SavePrefs() const
{   // INISettingCollection_SaveAll, into our own file
    TMap<FString, TArray<FString>> By; for (const auto& P : Prefs) By.FindOrAdd(P.Value.Key).Add(P.Value.Value);
    FString Out; for (auto& S : By) { S.Value.Sort(); Out += TEXT("[") + S.Key + TEXT("]\r\n") + FString::Join(S.Value, TEXT("\r\n")) + TEXT("\r\n"); }
    return FFileHelper::SaveStringToFile(Out, *PrefsPath());
}

const FNvFont* FNvFonts::Font(int32 Index) const
{
    const int32 I = FMath::Clamp(Index, 1, 8) - 1;       // TileText::CalculateNode: ClampFont(trait) - 1
    return Fonts.IsValidIndex(I) && Fonts[I] && Fonts[I]->bLoaded ? Fonts[I].Get() : nullptr;
}

bool FNvFonts::Load(UNvGameReader& Reader, FString& Report)
{
    Fonts.Reset(); Ini.Reset(); LoadLog.Reset(); Textures.Reset(); Brushes.Reset(); bLoaded = false;
    FString Root = Reader.DataRoot; Root.ReplaceInline(TEXT("\\"), TEXT("/"));
    while (Root.EndsWith(TEXT("/"))) Root.LeftChopInline(1);
    GameDir = FPaths::GetPath(Root);
    FString IniPath = GameDir / TEXT("Fallout.ini"), Text;
    if (!FFileHelper::LoadFileToString(Text, *IniPath)) { IniPath = GameDir / TEXT("Fallout_default.ini"); if (!FFileHelper::LoadFileToString(Text, *IniPath)) IniPath.Empty(); }
    Report += FString::Printf(TEXT("fonts: ini %s\n"), IniPath.IsEmpty() ? TEXT("NOT FOUND next to Data") : *IniPath);
    FString Section;
    TArray<FString> Lines; Text.ParseIntoArrayLines(Lines, false);
    for (FString L : Lines)
    {
        L.TrimStartAndEndInline();
        if (L.IsEmpty() || L.StartsWith(TEXT(";"))) continue;
        if (L.StartsWith(TEXT("["))) { Section = L.Mid(1, L.Find(TEXT("]")) - 1); continue; }
        int32 Eq; if (!L.FindChar(TEXT('='), Eq)) continue;
        const FString K = Section.ToLower() + TEXT("|") + L.Left(Eq).TrimStartAndEnd().ToLower();
        if (!Ini.Contains(K)) Ini.Add(K, L.Mid(Eq + 1).TrimStartAndEnd());
    }
    Prefs.Reset();   // our own prefs win (the game's prefs collection is read after Fallout.ini the same way)
    if (FFileHelper::LoadFileToString(Text, *PrefsPath()))
    {
        Text.ParseIntoArrayLines(Lines, false); Section.Reset();
        for (FString L : Lines)
        {
            L.TrimStartAndEndInline(); int32 Eq;
            if (L.StartsWith(TEXT("["))) Section = L.Mid(1, L.Find(TEXT("]")) - 1);
            else if (L.FindChar(TEXT('='), Eq)) SetIniValue(Section, L.Left(Eq).TrimStartAndEnd(), L.Mid(Eq + 1).TrimStartAndEnd());
        }
        Report += FString::Printf(TEXT("prefs: %s (%d values)\n"), *PrefsPath(), Prefs.Num());
    }
    Fonts.SetNum(8);
    int32 Loaded = 0;
    for (int32 N = 1; N <= 8; ++N)
    {
        TUniquePtr<FNvFont> F = MakeUnique<FNvFont>(); F->Index = N;
        F->File = IniValue(TEXT("Fonts"), FString::Printf(TEXT("sFontFile_%d"), N));
        F->Padding = N == 3 ? 6.f : N == 7 ? 2.f : (N == 2 || N == 6) ? 4.f : 0.f;      // @fnv 0x00a1b3a0 FontManager::GetFontPadding
        TArray<uint8> B; FString Err;
        if (F->File.IsEmpty()) F->Error = TEXT("no sFontFile entry in the ini");
        else if (!Reader.ReadAsset(AssetPath(F->File), B, Err)) F->Error = TEXT("file not found: ") + Err;
        else if (B.Num() < kFntBytes) F->Error = FString::Printf(TEXT("short file (%d bytes, need %d)"), B.Num(), kFntBytes);
        else
        {
            const uint8* P = B.GetData(); int32 Count = 0;
            FMemory::Memcpy(&F->Base, P, 4); FMemory::Memcpy(&Count, P + 4, 4);
            if (Count < 0 || Count > 8) F->Error = FString::Printf(TEXT("Too many font textures (%d, max 8)"), Count);   // the game's own warning
            else
            {
                for (int32 T = 0; T < Count; ++T)
                {
                    // src: Font::LoadFont 0x00a15320 reads the whole file into one block and prints the name with "%s" (TEXTURES\FONTS\%s.TEX), so a name
                    // longer than its 32-byte field runs on to its NUL (Fixedsys_Comp_uniform_width_0_Lod_A is 35 letters). Bounded here by the header's end.
                    const char* Name = reinterpret_cast<const char*>(P) + 8 + 36 * T + 4; int32 Len = 0;
                    while (8 + 36 * T + 4 + Len < kFontHeaderBytes && Name[Len]) ++Len;
                    F->TexNames.Add(FString::ConstructFromPtrSize(Name, Len));
                }
                for (int32 C = 0; C < 256; ++C)
                {
                    const uint8* G = P + kFontHeaderBytes + C * kGlyphBytes; float V[13]; int32 Tx;
                    FMemory::Memcpy(&Tx, G, 4); FMemory::Memcpy(V, G + 4, 13 * 4);
                    FNvGlyph& O = F->G[C]; O.Tex = Tx;
                    for (int32 K = 0; K < 4; ++K) O.UV[K] = FVector2f(V[K * 2], V[K * 2 + 1]);
                    O.Width = V[8]; O.Height = V[9]; O.Lead = V[10]; O.Spacing = V[11]; O.Top = V[12];
                }
                // Font::Load (font.cpp 1944): fFontHeight / maxHeight / fMaxDrop over the 256 glyphs, then the fix-ups for 32, 160, 127 and 0.
                float MaxH = 0;
                F->FontHeight = 0; F->MaxDrop = 0;
                for (int32 C = 0; C < 256; ++C)
                {
                    const FNvGlyph& G = F->G[C];
                    F->FontHeight = FMath::Max(F->FontHeight, F->Base - G.Top + G.Height);
                    MaxH = FMath::Max(MaxH, G.Height);
                    F->MaxDrop = FMath::Min(F->MaxDrop, G.Top - G.Height);
                }
                Swap(F->G[32].Width, F->G[32].Spacing);          // the space is stored as spacing; the game swaps it into the width
                F->G[32].Height = MaxH; F->G[32].Top = F->MaxDrop + MaxH;
                F->G[160].Width = F->G[32].Width; F->G[160].Spacing = F->G[32].Spacing; F->G[160].Height = F->G[32].Height; F->G[160].Top = F->G[32].Top;
                const FNvGlyph Bar = F->G[124];
                F->G[127].Width = Bar.Width; F->G[127].Lead = Bar.Lead; F->G[127].Spacing = Bar.Spacing; F->G[127].Height = Bar.Height; F->G[127].Top = Bar.Top;
                F->G[0].Width = 0; F->G[0].Spacing = 0; F->G[0].Height = MaxH; F->G[0].Top = F->MaxDrop + MaxH;
                for (FVector2f& U : F->G[0].UV) U = FVector2f::ZeroVector;
                F->CellHeight = MaxH;
                bool bTexOk = true;
                for (const FString& TN : F->TexNames)
                {
                    TArray<uint8> Tex; FString E2;
                    // src: font.cpp Font::LoadFont 0x00a15320: a texture file that is not found logs "Font file not found" and the load stops (no fallback name).
                    // The .fnt keeps only 32 characters of a longer texture name, so fonts 4, 5 and 6 end up not loaded, as in the real game.
                    const bool bRead = Reader.ReadAsset(AssetPath(TEXT("Textures\\Fonts\\") + TN + TEXT(".TEX")), Tex, E2) && Tex.Num() >= 8;
                    if (!bRead) { F->Error = TEXT("texture missing: ") + TN + TEXT(".TEX"); bTexOk = false; break; }
                    uint32 W, H; FMemory::Memcpy(&W, Tex.GetData(), 4); FMemory::Memcpy(&H, Tex.GetData() + 4, 4);
                    if (W == 0 || H == 0 || W > 8192 || H > 8192 || int64(Tex.Num()) < 8 + int64(W) * H * 4) { F->Error = FString::Printf(TEXT("texture %s bad size %ux%u"), *TN, W, H); bTexOk = false; break; }
                    F->TexSize.Add(FIntPoint(W, H)); F->Pixels.Add(TArray<uint8>(Tex.GetData() + 8, int32(int64(W) * H * 4)));
                }
                F->bLoaded = bTexOk;
            }
        }
        if (F->bLoaded)
        {
            ++Loaded;
            int32 Glyphs = 0; for (const FNvGlyph& G : F->G) if (G.Width > 0) ++Glyphs;
            FString Sz; for (const FIntPoint& S : F->TexSize) Sz += FString::Printf(TEXT(" %dx%d"), S.X, S.Y);
            LoadLog.Add(FString::Printf(TEXT("font %d  %-52s glyphs %3d  line height %g  tallest glyph %g  padding %g  texture%s %s"), N, *F->File, Glyphs, F->Base, F->CellHeight, F->Padding, *Sz, *F->Error));
        }
        else LoadLog.Add(FString::Printf(TEXT("font %d  %-52s NOT LOADED: %s"), N, *F->File, *F->Error));
        Fonts[N - 1] = MoveTemp(F);
    }
    for (const FString& L : LoadLog) Report += L + TEXT("\n");
    bLoaded = Loaded > 0;
    return bLoaded;
}

// FontManager::GetStringDimensions @fnv 0x00a1b020, with the line breaks it implies. The game measures; here the same walk also
// records where each line starts and ends so the painter can draw them (justify is per line, relative to the tile's x).
FNvTextLayout FNvFonts::Layout(const FString& Text, int32 FontIndex, float Wrap) const
{
    FNvTextLayout Out;
    const FNvFont* F = Font(FontIndex);
    if (!F) return Out;
    const float Hyphen = F->G['-'].Advance(), Space = F->G[' '].Advance();
    float Cur = 0, WrapPt = 0, Prev = 0, MaxW = 0; bool bSoft = false; int32 LineStart = 0, WrapIdx = 0;
    const bool bWrap = Wrap > 0.f;
    auto AddLine = [&](int32 S, int32 E, float W, bool bH = false) { Out.Lines.Add({ S, FMath::Max(S, E), W, bH }); MaxW = FMath::Max(MaxW, W); };
    for (int32 I = 0; I < Text.Len(); ++I)
    {
        const uint8 C = ToByte(Text[I]);
        float CurW = F->G[C].Advance();
        switch (C)
        {
        case '\n': case ' ': WrapPt = Cur; bSoft = false; WrapIdx = I + 1; break;
        case '~': WrapPt = Cur + Hyphen; bSoft = true; WrapIdx = I + 1; break;
        case '\t': CurW = 75.f - FMath::Fmod(Cur, 75.f); break;   // src: font.cpp GetStringDimensions 0x00a1b020: DAT_010731a8 (= 75.0, exe data) - fmod(line width, TAB_WIDTH = 75.0f)
        }
        if (C != '~') Cur += CurW;
        if (C == '\n')
        {
            AddLine(LineStart, I, WrapPt); Cur = 0; WrapPt = 0; LineStart = I + 1; WrapIdx = LineStart; Prev = 0; continue;
        }
        if (bWrap && Cur > Wrap)
        {
            if (WrapPt > 0.f)
            {
                Cur -= WrapPt; if (!bSoft) Cur -= Space;
                AddLine(LineStart, WrapIdx - 1, WrapPt, bSoft);   // End excludes the space / the '~'
                LineStart = WrapIdx; WrapPt = 0;
            }
            else                                                        // one word wider than the line: break inside it (the game adds a '-')
            {
                const float W = Cur - CurW - Prev + Hyphen; Cur = CurW + Prev;
                AddLine(LineStart, FMath::Max(LineStart, I - 1), W, true); LineStart = FMath::Max(LineStart, I - 1);
            }
        }
        Prev = CurW;
    }
    AddLine(LineStart, Text.Len(), Cur);
    Out.LineCount = Out.Lines.Num();
    Out.Width = MaxW;
    Out.Height = F->G[32].Height + (Out.LineCount - 1) * (F->Padding + F->Base);
    return Out;
}

UTexture2D* FNvFonts::Texture(int32 FontIndex, int32 TexIndex)
{
    const FNvFont* F = Font(FontIndex);
    if (!F || !F->Pixels.IsValidIndex(TexIndex)) return nullptr;
    const int64 Key = int64(F->Index) * 16 + TexIndex;
    if (TStrongObjectPtr<UTexture2D>* T = Textures.Find(Key)) return T->Get();
    UTexture2D* Tex = UTexture2D::CreateTransient(F->TexSize[TexIndex].X, F->TexSize[TexIndex].Y, PF_R8G8B8A8, NAME_None, MakeArrayView<const uint8>(F->Pixels[TexIndex].GetData(), F->Pixels[TexIndex].Num()));
    if (!Tex) return nullptr;
    Tex->Filter = TF_Bilinear; Tex->NeverStream = true; Tex->UpdateResource();
    Textures.Add(Key, TStrongObjectPtr<UTexture2D>(Tex));
    return Tex;
}

FSlateBrush* FNvFonts::Brush(int32 FontIndex, int32 TexIndex)
{
    const FNvFont* F = Font(FontIndex);
    if (!F) return nullptr;
    const int64 Key = int64(F->Index) * 16 + TexIndex;
    if (TSharedPtr<FSlateBrush>* B = Brushes.Find(Key)) return B->Get();
    UTexture2D* Tex = Texture(FontIndex, TexIndex);
    if (!Tex) return nullptr;
    TSharedPtr<FSlateBrush> B = MakeShared<FSlateBrush>();
    B->SetResourceObject(Tex); B->ImageSize = FVector2f(F->TexSize[TexIndex].X, F->TexSize[TexIndex].Y); B->DrawAs = ESlateBrushDrawType::Image;
    Brushes.Add(Key, B);
    return B.Get();
}
