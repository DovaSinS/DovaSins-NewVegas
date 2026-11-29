#include "NvMenu.h"
FLinearColor NvSystemColor(int32 Id);   // NvHud.cpp
#if NV_MENU_SLATE
#include "Rendering/DrawElements.h"
#include "Styling/CoreStyle.h"
#include "Styling/SlateBrush.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"

// NOT COMPILED (NV_MENU_SLATE is 0): the HUD is painted by SNvHudWidget in NvHud.cpp, which has the game's fonts, system-colour inheritance and the draw rules below this file
// lists as missing. This older painter keeps a Slate font size placeholder (22) and the system colour table; do not turn it on without porting those.
// Why a separate file: this is the only part that needs Slate and a live renderer, so it can never run in the headless check.
// Paints only what the traits say, in the menu's own virtual coordinates (a 960-high screen) scaled to the widget:
//   rect / hotrect / window / menu: containers, nothing drawn.
//   image: its filename texture at width x height (colour from red/green/blue, alpha, brightness), through TextureProvider.
//   text:  its string at x/y, justify (1 left, 2 center, 4 right, the &left;/&center;/&right; values), wrapwidth, font, zoom.
// Not done here (named so nobody thinks they work): systemcolor inheritance from parents, atlas cropping (texatlas,
// cropx/cropy), rotation, the game's real font metrics (font index -> size is a placeholder), clips/clipwindow.
namespace
{
struct FPaintCtx
{
    const FPaintArgs& Args; const FGeometry& Geo; const FSlateRect& Clip; FSlateWindowElementList& Out;
    const SNvMenu& W; float Scale, OffX; int32 Layer;
    TFunction<const FSlateBrush*(const FString&)> Tex;
};

void PaintTile(FPaintCtx& C, FNvTile* T, float PX, float PY, float PAlpha)
{
    if (T->GetFloat(NvT::Visible, 1.f) == 0.f) return;                    // a hidden tile hides its children
    const float X = PX + T->GetFloat(NvT::X), Y = PY + T->GetFloat(NvT::Y);
    const float A = PAlpha * FMath::Clamp(T->GetFloat(NvT::Alpha, 255.f), 0.f, 255.f) / 255.f;
    const float W = T->GetFloat(NvT::Width), H = T->GetFloat(NvT::Height);
    const float Br = FMath::Clamp(T->GetFloat(NvT::Brightness, 255.f), 0.f, 255.f) / 255.f;
    // the system colours: NvSystemColor (NvHud.cpp, SystemColorManager 0x00718c90: uHUDColor / uPipboyColor settings, the rest fixed)
    const int32 Sys = (int32)T->GetFloat(NvT::SystemColor, 0.f);
    const bool bRgb = T->Find(NvT::Red) || T->Find(NvT::Green) || T->Find(NvT::Blue);
    const FLinearColor SysCol = NvSystemColor(Sys);
    const FLinearColor Col = bRgb ? FLinearColor(T->GetFloat(NvT::Red, 255.f) / 255.f * Br, T->GetFloat(NvT::Green, 255.f) / 255.f * Br, T->GetFloat(NvT::Blue, 255.f) / 255.f * Br, A)
                           : (Sys >= 1 && Sys <= 6) ? FLinearColor(SysCol.R * Br, SysCol.G * Br, SysCol.B * Br, A)
                           : FLinearColor(Br, Br, Br, A);   // neither: white (a parent's system colour is not inherited here)
    const FSlateLayoutTransform Place(C.Scale, FVector2f(C.OffX + X * C.Scale, Y * C.Scale));
    if (T->Type == NvT::Image && W > 0.f && H > 0.f && A > 0.f)
    {
        const FString File = T->GetString(NvT::FileName);
        const FSlateBrush* B = (C.Tex && !File.IsEmpty()) ? C.Tex(File) : nullptr;
        FSlateDrawElement::MakeBox(C.Out, C.Layer++, C.Geo.ToPaintGeometry(FVector2f(W, H), Place), B ? B : FCoreStyle::Get().GetBrush("WhiteBrush"),
            ESlateDrawEffect::None, B ? Col : FLinearColor(Col.R, Col.G, Col.B, Col.A * 0.15f));   // missing texture: faint flat box, so layout is visible
    }
    else if (T->Type == NvT::Text && A > 0.f)
    {
        const FString Str = T->GetString(NvT::String);
        if (!Str.IsEmpty())
        {
            const float Zoom = T->GetFloat(NvT::Zoom, 1.f) > 0.f ? T->GetFloat(NvT::Zoom, 1.f) : 1.f;
            const FSlateFontInfo Font = FCoreStyle::GetDefaultFontStyle("Regular", FMath::Max(6, FMath::RoundToInt(22.f * Zoom * C.Scale)));   // placeholder size
            float Dx = 0.f; const int32 J = (int32)T->GetFloat(NvT::Justify, 1.f);
            if ((J == 2 || J == 4) && W > 0.f && FSlateApplication::IsInitialized())
            {
                const float TextW = FSlateApplication::Get().GetRenderer()->GetFontMeasureService()->Measure(Str, Font).X / FMath::Max(C.Scale, 0.001f);
                Dx = J == 2 ? (W - TextW) * 0.5f : (W - TextW);
            }
            const FSlateLayoutTransform TextPlace(C.Scale, FVector2f(C.OffX + (X + Dx) * C.Scale, Y * C.Scale));
            FSlateDrawElement::MakeText(C.Out, C.Layer++, C.Geo.ToPaintGeometry(FVector2f(FMath::Max(W, 1.f), FMath::Max(H, 1.f)), TextPlace), Str, Font, ESlateDrawEffect::None, Col);
        }
    }
    TArray<FNvTile*> Kids = T->Children;
    Kids.StableSort([](const FNvTile& L, const FNvTile& R) { return L.GetFloat(NvT::Depth) < R.GetFloat(NvT::Depth); });   // lower depth first
    const FVector2f KidBase = T->ChildBase(FVector2f(PX, PY));   // port: 0x00a04640 Tile_UpdateTile part: only a locus tile moves its children (FNvTile::ScreenPos)
    for (FNvTile* K : Kids) PaintTile(C, K, KidBase.X, KidBase.Y, A);
}
}

int32 SNvMenu::OnPaint(const FPaintArgs& Args, const FGeometry& Geo, const FSlateRect& Clip, FSlateWindowElementList& Out,
    int32 LayerId, const FWidgetStyle& Style, bool bParentEnabled) const
{
    if (!Root || !System) return LayerId;
    const float VirtH = FMath::Max(1.f, System->Screen() ? System->Screen()->GetFloat(NvT::Height, 960.f) : 960.f);
    const float VirtW = System->Screen() ? System->Screen()->GetFloat(NvT::Width, 1280.f) : 1280.f;
    const FVector2f Size = FVector2f(Geo.GetLocalSize());
    const float Scale = Size.Y / VirtH;                                   // virtual height maps to widget height
    FPaintCtx C{ Args, Geo, Clip, Out, *this, Scale, (Size.X - VirtW * Scale) * 0.5f, LayerId, TextureProvider };
    PaintTile(C, Root, 0.f, 0.f, 1.f);
    return C.Layer;
}
#endif   // NV_MENU_SLATE
