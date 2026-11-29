#include "NvIntro.h"
#include "NvPlayer.h"
#include "NvGame.h"
#include "NvForms.h"
#include "Engine/GameViewportClient.h"
#include "Widgets/SCompoundWidget.h"
#include "Input/Events.h"
#include "InputCoreTypes.h"

static FNvUnproven U_NameSelectAll(TEXT("Intro"), TEXT("name box: what turns select-all on"), TEXT("searched: index (TextInputField 0x00716b00 reads +0x22 bSelectAll), exe byte stores to +0x22 in 0x00716000-0x00718000 / TextEditMenu 0x007e6000-0x007e7800 / PlayerNameEntryMenu: none found; select-all stays off (the old Ctrl+A was ours)"));
static FNvUnproven U_NameCursorBlink(TEXT("Intro"), TEXT("name box cursor blink"), TEXT("searched: index, settings, game files: TextEditMenu_Update 0x007e65f0 calls ToggleFlagOnInterval 0x00717050 (flip +0x20 when g_timeGlobal.GetSection() moved more than 500 since the last flip); GetDisplayText 0x007170a0 then draws '|' (on) or 0x7f (off). The unit of GetSection is not named anywhere in the decompile, so the cursor stays '|' (no blink). Real game: not measured"));

namespace {
class SNvNameMenu : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SNvNameMenu) {} SLATE_END_ARGS()
    void Construct(const FArguments&) {}
    bool Load(UNvGame& G,ANvPlayer& P)
    {
        Game=&G; Player=&P; FVector2D Size; P.GetWorld()->GetGameViewport()->GetViewportSize(Size);
        FString E; if(!Menu.Load(*G.Reader,Size.X,Size.Y,E,TEXT("menus/dialog/texteditmenu.xml"))) { UE_LOG(LogTemp,Error,TEXT("NV_NAME_MENU %s"),*E); return false; }
        Root=Menu.MenuTile(); Text=Root->FindChildByName(TEXT("textedit_text")); Ok=Root->FindChildByName(TEXT("textedit_button_ok"));
        if(!Text || !Ok) return false;
        // port: 0x007e6320 TextEditMenu_Create part: texteditmenu.xml, title / input / accept strings, the editor on. Left out: the menu fade-in (shown at once here).
        Menu.System().SetNumber(Root,TEXT("alpha"),255); Menu.System().SetNumber(Root,TEXT("visible"),1);
        Value=G.PlayerName; Cursor=Value.Len(); Refresh(); ChildSlot[Menu.MakeWidget()];
        UE_LOG(LogTemp,Display,TEXT("NV_NAME_MENU originalXml=menus/dialog/texteditmenu.xml prompt=%s accept=%s"),*Menu.ResolveText(Root->FindChildByName(TEXT("textedit_prompt"))->GetString(NvT::String)),*Menu.ResolveText(Ok->GetString(NvT::String)));
        return true;
    }
    bool SupportsKeyboardFocus() const override { return true; }
    FReply OnKeyDown(const FGeometry&,const FKeyEvent& Event) override
    {
        const FKey K=Event.GetKey();
        // port: 0x00716b00 TextInputField::TextEditMenu_Data_HandleKey part (read to the end): Enter (select-all -> clear, else done), Left / Right / Home / End, Up / Down (0x80000009 / A:
        //   select-all off), Backspace / Delete (select-all -> clear); a character: OnKeyChar. Select-all is never set here (U_NameSelectAll).
        if(K==EKeys::Enter) { if(bSelected) { Value.Empty(); Cursor=0; bSelected=false; Refresh(); } else Accept(); }
        else if(K==EKeys::Left) { Cursor=FMath::Max(0,Cursor-1); bSelected=false; }
        else if(K==EKeys::Right) { Cursor=FMath::Min(Value.Len(),Cursor+1); bSelected=false; }
        else if(K==EKeys::Home) { Cursor=0; bSelected=false; }
        else if(K==EKeys::End) { Cursor=Value.Len(); bSelected=false; }
        else if(K==EKeys::Up || K==EKeys::Down) bSelected=false;
        else if(K==EKeys::BackSpace || K==EKeys::Delete)
        {
            if(bSelected) { Value.Empty(); Cursor=0; bSelected=false; }
            else if(K==EKeys::BackSpace && Cursor>0) Value.RemoveAt(--Cursor);
            else if(K==EKeys::Delete && Cursor<Value.Len()) Value.RemoveAt(Cursor);
        }
        Refresh(); return FReply::Handled();
    }
    FReply OnKeyChar(const FGeometry&,const FCharacterEvent& Event) override
    {
        TCHAR C=Event.GetCharacter(); if(C<32 || C>255) return FReply::Handled();
        FString Next=bSelected?FString():Value; const int32 At=bSelected?0:Cursor; Next.InsertAt(At,C);
        // port: 0x00717230 EditableTextField::EvaluateValue part: a character is taken while the text fits the XML wrapwidth in its font (and under 1022 characters).
        const float Width=Text->GetFloat(NvT::WrapWidth,-1); const int32 Font=int32(Text->GetFloat(NvT::Font,1));
        if(Next.Len()<1022 && (Width<0 || FNvFonts::Get().Layout(Next,Font,0).Width<=Width)) { Value=Next; Cursor=At+1; bSelected=false; Refresh(); }
        return FReply::Handled();
    }
    FReply OnMouseButtonDown(const FGeometry& Geo,const FPointerEvent& Event) override
    {
        if(Event.GetEffectingButton()!=EKeys::LeftMouseButton) return FReply::Handled();
        const float Scale=Geo.GetLocalSize().Y/Menu.ScreenH();
        FVector2D P=Geo.AbsoluteToLocal(Event.GetScreenSpacePosition()); P.X-=(Geo.GetLocalSize().X-Menu.ScreenW()*Scale)*0.5f; P/=Scale;
        const FVector2D A(Ok->ScreenPos());   // GetTotalFloat 0x00a013d0
        if(P.X>=A.X && P.Y>=A.Y && P.X<=A.X+Ok->GetFloat(NvT::Width) && P.Y<=A.Y+Ok->GetFloat(NvT::Height)) Accept();
        return FReply::Handled().SetUserFocus(SharedThis(this));
    }
private:
    FNvHud Menu; FNvTile *Root=nullptr,*Text=nullptr,*Ok=nullptr;
    TWeakObjectPtr<UNvGame> Game; TWeakObjectPtr<ANvPlayer> Player;
    FString Value; int32 Cursor=0; bool bSelected=false;
    void Refresh()
    {
        FString Display=Value; Display.InsertAt(Cursor,TEXT('|')); // port: 0x007170a0 TextEditString::GetDisplayText part: the cursor glyph 0x7c; its blink: U_NameCursorBlink.
        Menu.System().SetString(Text,TEXT("string"),Display);
        Menu.System().SetNumber(Ok,TEXT("target"),Valid()?1.f:0.f); // port: 0x007e6700 TextEditMenu::ProcessState part: the validation callback -> trait 0xfaf of the OK button.
    }
    bool Valid() const
    {
        // port: 0x007ab820 IsTextRenderable full (read to the end): not spaces only, no backslash / tilde, every glyph in fonts 0 and 6 (tile indices 1 / 7);
        // port: 0x00a122b0 NormalizeSmartQuotes full: the test (not the stored name) reads bytes 0x91 / 0x92 as ' and 0x93 / 0x94 as ".
        bool NonSpace=false; for(TCHAR C:Value)
        {
            if(C==0x91 || C==0x92) C='\''; else if(C==0x93 || C==0x94) C='"';
            if(C>255 || C=='\\' || C=='~') return false;
            for(int32 Index:{1,7}) { const FNvFont* F=FNvFonts::Get().Font(Index); if(F && F->G[uint8(C)].Width==0) return false; }
            NonSpace|=C!=' ';
        }
        return NonSpace;
    }
    void Accept()
    {
        if(!Valid()) return;
        if(auto* G=Game.Get()) NvFinishPlayerName(*G,Value);
        if(auto* P=Player.Get()) NvCloseIntro(*P);
    }
};
}
TSharedPtr<SWidget> NvMakeNameMenu(UNvGame& G,ANvPlayer& P)
{
    auto W=SNew(SNvNameMenu); if(!W->Load(G,P)) return nullptr; return W;
}

// ---------------------------------------------------------------- the Tutorial Menu (TutorialMenu, menu 1059: Data\Menus\tutorial_menu.xml)
FString NvExpandTextCodes(FNvHud& H, UNvGame* G, const FString& In);   // NvHud.cpp: Font::CollectTo's &...; codes
namespace {
class SNvTutorialMenu : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SNvTutorialMenu) {} SLATE_END_ARGS()
    void Construct(const FArguments&) {}
    // port: 0x007e8890 InitTutorialMenu part (aFlag false: one message, no pages) + 0x007e9060 ApplyRecordToTiles full + 0x007e9010 UpdatePrevNext full: tile 7 = sVDSGManual,
    //   tiles 1 / 2 (next / previous) hidden, tile 3 = sCloseButton, the page counter (tile 5) hidden (no page list), tile 4 = the MESG's name, tile 0 = its description
    //   (ishtml when it starts with '<'), tile 6 = a new user trait; next / previous not clickable. Left out: the help-list form 0x163 / 0x165 pages (aFlag true: the Pip-Boy's
    //   help), the 360 pad strings, the menu fade-in (shown at once), the cursor.
    bool Load(UNvGame& G, ANvPlayer& P, int64 Msg)
    {
        Game = &G; Player = &P; FVector2D Size; P.GetWorld()->GetGameViewport()->GetViewportSize(Size);
        FString E; if (!Menu.Load(*G.Reader, Size.X, Size.Y, E, TEXT("menus/tutorial_menu.xml"))) { UE_LOG(LogTemp, Error, TEXT("NV_TUTORIAL %s"), *E); return false; }   // src: exe string 0x01077ba4
        Root = Menu.MenuTile(); if (!Root) return false;
        FNvRecord R; NvForms::FMessage M; if (!G.Reader->ReadRecord(Msg, R, E) || !NvForms::NvReadMessage(*G.Reader, R, M, E)) return false;
        auto& Sys = Menu.System();
        if (FNvTile* T = ById(Root, 7)) Sys.SetString(T, TEXT("string"), Menu.GameString(TEXT("sVDSGManual")));      // src: 0x011d2340 sVDSGManual "VDSG MANUAL"
        for (int32 I : {1, 2}) if (FNvTile* T = ById(Root, I)) { Sys.SetNumber(T, TEXT("visible"), 0); Sys.SetNumber(T, TEXT("target"), 0); }
        if (FNvTile* T = ById(Root, 3)) Sys.SetString(T, TEXT("string"), Menu.GameString(TEXT("sCloseButton")));     // src: 0x011d22b0 sCloseButton "Close"
        if (FNvTile* T = ById(Root, 5)) Sys.SetNumber(T, TEXT("visible"), 0);
        if (FNvTile* T = ById(Root, 4)) Sys.SetString(T, TEXT("string"), M.Name);
        if (FNvTile* T = ById(Root, 0)) { const FString D = NvExpandTextCodes(Menu, &G, M.Description); Sys.SetNumber(T, TEXT("ishtml"), D.StartsWith(TEXT("<")) ? 1.f : 0.f); Sys.SetString(T, TEXT("string"), D); }
        Sys.SetNumber(Root, TEXT("alpha"), 255); Sys.SetNumber(Root, TEXT("visible"), 1);
        ChildSlot[Menu.MakeWidget()];
        UE_LOG(LogTemp, Display, TEXT("NV_TUTORIAL opened message=%08X '%s'"), uint32(Msg), *M.Name);
        return true;
    }
    bool SupportsKeyboardFocus() const override { return true; }
    // port: 0x007e8db0 TutorialMenu::DoClick part: id 3 closes (TutorialMenu_Close 0x007e8d60); ids 1 / 2 (next / previous page) have no pages here.
    FReply OnMouseButtonDown(const FGeometry& Geo, const FPointerEvent& Event) override
    {
        if (Event.GetEffectingButton() != EKeys::LeftMouseButton) return FReply::Handled();
        const float Scale = Geo.GetLocalSize().Y / Menu.ScreenH();
        FVector2D P = Geo.AbsoluteToLocal(Event.GetScreenSpacePosition()); P.X -= (Geo.GetLocalSize().X - Menu.ScreenW() * Scale) * 0.5f; P /= Scale;
        if (FNvTile* Close = ById(Root, 3))
        {
            const FVector2D A(Close->ScreenPos());   // GetTotalFloat 0x00a013d0
            if (P.X >= A.X && P.Y >= A.Y && P.X <= A.X + Close->GetFloat(NvT::Width) && P.Y <= A.Y + Close->GetFloat(NvT::Height)) if (auto* Pl = Player.Get()) NvCloseTutorialMenu(*Pl);
        }
        return FReply::Handled().SetUserFocus(SharedThis(this));
    }
private:
    FNvHud Menu; FNvTile* Root = nullptr; TWeakObjectPtr<UNvGame> Game; TWeakObjectPtr<ANvPlayer> Player;
    static FNvTile* ById(FNvTile* T, int32 Id)   // Menu::AssignTileByID: the tile whose id trait is Id
    {
        if (T->Find(NvT::Id) && int32(T->GetFloat(NvT::Id)) == Id) return T;
        for (FNvTile* C : T->Children) if (FNvTile* F = ById(C, Id)) return F;
        return nullptr;
    }
};
}
TSharedPtr<SWidget> NvMakeTutorialMenu(UNvGame& G, ANvPlayer& P, int64 Msg)
{
    auto W = SNew(SNvTutorialMenu); if (!W->Load(G, P, Msg)) return nullptr; return W;
}
