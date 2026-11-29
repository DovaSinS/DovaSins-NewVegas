#include "NvIntro.h"
#include "NvGame.h"
#include "NvPlayer.h"
#include "NvForms.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Framework/Application/SlateApplication.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Text/STextBlock.h"
#include "Misc/CommandLine.h"
#include "UnrealClient.h"

namespace
{
    static FNvUnproven U_PlayerNameConsumers(TEXT("Intro"), TEXT("player name override in all original text substitution and save paths"), TEXT("todo: 0x007ab9a0 PlayerNameEntryMenu::Finish part: it writes the player's base TESFullName; the port keeps PlayerName as live state. Ported: the text code &PCName; in every text a menu lays out or draws (dialogue, messages, notes: Font::CheckForVariablesInText 0x00a12fb0 = FNvHud::ResolveText), the Pip-Boy name line, the save name and header. Not yet: code that asks the player's base form for its full name directly (TESFullName_GetFullName 0x00482720 on the player: container / barter titles, the console), since the base record's name is not written."));
    // One local player: this project has one pawn/viewport. Cleared in its EndPlay.
    TWeakObjectPtr<ANvPlayer> NameOwner;
    TSharedPtr<SWidget> NameOverlay;
    TWeakObjectPtr<ANvPlayer> TutorialOwner; TSharedPtr<SWidget> TutorialOverlay;   // the Tutorial Menu over another menu
}

// ---------------------------------------------------------------- the tutorial manager
static FNvUnproven U_TutorialMode(TEXT("Intro"), TEXT("tutorial manager: the interface mode it needs (InterfaceManager m_iMode == 2)"), TEXT("searched: interfacemanager.cpp UpdateInterface 0x0070c4a0 (modes 1 / 5 read there), TutorialManager_Update 0x007182e0: the meaning of mode 2 is not named; taken as 'a menu is up' (MenuModeCode != 0)"));
// port: 0x00718630 InterfaceManager_TutorialManager_ShowMessage full: id 0..40; the delay; menu 1001..1084 (stored - 1001) or 0; pending = the MESG form 0x168 + id exists, its flag 2 is set
//   (BGSMessage::IsFlagSet 0x00590ed0), tutorials are on (Cmd_Default_Execute 0x005d4a40 returns 1) and it was not seen.
bool NvTutorialShowMessage(UNvGame& G, int32 Id, int32 MenuId, int32 DelayMs)
{
    if (Id < 0 || Id >= 41 || !G.Reader) return false;
    UNvGame::FNvTutorial& T = G.Tutorials[Id]; bool bShow = false;
    T.DelayMs = DelayMs;
    if ((MenuId >= 1001 && MenuId <= 1084) || MenuId == 0)
    {
        T.Menu = MenuId ? MenuId - 1001 : 0;
        FNvRecord R; FString E; NvForms::FMessage M;
        bShow = G.Reader->ReadRecord(0x168 + Id, R, E) && NvForms::NvReadMessage(*G.Reader, R, M, E) && (M.Flags & 2) && !T.bSeen;
    }
    T.bPending = bShow;
    return bShow;
}
// port: 0x007182e0 InterfaceManager_TutorialManager_Update part (each frame): with tutorials on and the interface mode 2 (U_TutorialMode), when the current entry's due time
//   (session ms) has come and its menu (or any) is on top, its MESG (0x168 + id) opens the Tutorial Menu (InitTutorialMenu 0x007e8890) and it is marked seen; otherwise the
//   first pending, not seen entry whose menu is on top becomes current, due after its delay (no delay -> at once). Left out: the start-menu / queued-menu early return, the fade-in test.
void NvTickTutorials(UNvGame& G, float Dt)
{
    G.SessionMs += double(Dt) * 1000.0;
    const auto OnTop = [&G](int32 Menu) { return !Menu || G.MenuModeCode == Menu + 1001; };
    for (bool bRepeat = true; bRepeat;)
    {
        bRepeat = false;
        if (G.MenuModeCode == 0) { G.TutorialDue = 0; G.TutorialCurrent = 41; }
        else if (G.TutorialDue && G.SessionMs >= G.TutorialDue && G.TutorialCurrent < 41 && OnTop(G.Tutorials[G.TutorialCurrent].Menu))
        {
            G.TutorialToOpen = 0x168 + G.TutorialCurrent; G.Tutorials[G.TutorialCurrent].bSeen = true;   // InitTutorialMenu, SetFlag2 (seen)
            G.TutorialDue = 0; G.TutorialCurrent = 41;
        }
        else
            for (int32 I = 0; I < 41; ++I)
            {
                UNvGame::FNvTutorial& T = G.Tutorials[I];
                if (T.bPending && !T.bSeen && G.TutorialCurrent != I && OnTop(T.Menu))
                {
                    if (G.TutorialCurrent < 41 && OnTop(G.Tutorials[G.TutorialCurrent].Menu)) G.Tutorials[G.TutorialCurrent].bPending = false;
                    G.TutorialCurrent = I; G.TutorialDue = G.SessionMs + T.DelayMs; bRepeat = T.DelayMs == 0;
                }
            }
    }
}

// port: 0x007ab9a0 PlayerNameEntryMenu::Finish part: the typed name becomes the player's name (a live override: the base TESFullName is not written; its readers: U_PlayerNameConsumers).
void NvFinishPlayerName(UNvGame& Game, const FString& Name)
{
    // src: playernameentrymenu.cpp PlayerNameEntryMenu::Finish 0x007ab9a0 writes the player's base full name.
    // The source records are immutable here; this is the live player's name override.
    Game.PlayerName = Name;
    UE_LOG(LogTemp, Display, TEXT("NV_INTRO name-entry completed"));
}

// The name menu's close: the overlay goes, menu mode 0, game input back. UE side of TextEditMenu's close (todo: the menu's own close function not read).
void NvCloseIntro(ANvPlayer& Player)
{
    if (NameOwner.Get() != &Player) return;
    UWorld* World = Player.GetWorld();
    if (World && World->GetGameViewport() && NameOverlay) World->GetGameViewport()->RemoveViewportWidgetContent(NameOverlay.ToSharedRef());
    if (World && World->GetGameInstance())
        if (UNvGame* Game = World->GetGameInstance()->GetSubsystem<UNvGame>()) { Game->bUiBlocking = false; Game->MenuModeCode=0; }
    if (APlayerController* PC = Cast<APlayerController>(Player.GetController()))
    {
        PC->bShowMouseCursor = false;
        PC->SetInputMode(FInputModeGameOnly());
    }
    NameOverlay.Reset(); NameOwner.Reset();
}

// port: 0x007094f0 Interface_HandleQueuedMenuOpen part (queued type 9 = the name entry: TextEditMenu_Create 0x007e6320, menu 1051) + 0x005da540 Cmd_GetPlayerName part (it queues type 9).
//   Left out: the other queued menu types (opened by their own code here), the menu's layout (NvNameMenu.cpp).
void NvTickIntro(ANvPlayer& Player)
{
    UWorld* World = Player.GetWorld();
    if (!World || !World->GetGameInstance() || !World->GetGameViewport()) return;
    UNvGame* Game = World->GetGameInstance()->GetSubsystem<UNvGame>();
    APlayerController* PC = Cast<APlayerController>(Player.GetController());
    if (Game && PC)
    {
        NvTickTutorials(*Game, World->GetDeltaSeconds());
        if (Game->TutorialToOpen && !TutorialOverlay)
        {   // InitTutorialMenu 0x007e8890: the Tutorial Menu (1059 = TutorialMenu_GetMenuID 0x0071f2d0) over the menu that asked for it
            const int64 Msg = Game->TutorialToOpen; Game->TutorialToOpen = 0;
            TutorialOverlay = NvMakeTutorialMenu(*Game, Player, Msg);
            if (TutorialOverlay) { TutorialOwner = &Player; World->GetGameViewport()->AddViewportWidgetContent(TutorialOverlay.ToSharedRef(), 120); Game->MenuModeCode = 1059; PC->bShowMouseCursor = true; PC->SetInputMode(FInputModeUIOnly().SetWidgetToFocus(TutorialOverlay)); FSlateApplication::Get().SetKeyboardFocus(TutorialOverlay); }
        }
    }
    if (!Game || !PC || Game->PendingMenuRequest != 9 || NameOverlay || (Game->MenuModeCode != 0 && Game->MenuModeCode != 1009)) return;   // the game opens it over a talk too (0x007094f0 case 9 tests only the Pip-Boy)
    // src: tesscriptfunctions.cpp Cmd_GetPlayerName_Execute 0x005da540 queues type 9.
    // src: interface.cpp Interface_HandleQueuedMenuOpen 0x007094f0 consumes type 9 only after creating its name-entry UI.
    NameOverlay = NvMakeNameMenu(*Game,Player);
    if(!NameOverlay) return;
    NameOwner = &Player;
    World->GetGameViewport()->AddViewportWidgetContent(NameOverlay.ToSharedRef(), 110);
    Game->PendingMenuRequest = 0;
    Game->bUiBlocking = true;
    Game->MenuModeCode = 1051; // src: TextEditMenu_Create 0x007e6320, original menu class 0x41b. Original scripts must see MenuMode while typing.
    PC->bShowMouseCursor = true;
    PC->SetInputMode(FInputModeUIOnly().SetWidgetToFocus(NameOverlay));
    FSlateApplication::Get().SetKeyboardFocus(NameOverlay);
    UE_LOG(LogTemp, Display, TEXT("NV_INTRO name-entry opened queue=9"));
    if(FParse::Param(FCommandLine::Get(),TEXT("NvSpeechTest"))) FScreenshotRequest::RequestScreenshot(FPaths::ProjectSavedDir()/TEXT("Screenshots/SpeechTest/name-menu.png"),true,false);
}

// port: 0x007e8d60 TutorialMenu_Close part: the menu goes (the fade-out and HandleBackAction: the menu under it is on top again).
void NvCloseTutorialMenu(ANvPlayer& Player)
{
    UWorld* World = Player.GetWorld();
    if (World && World->GetGameViewport() && TutorialOverlay) World->GetGameViewport()->RemoveViewportWidgetContent(TutorialOverlay.ToSharedRef());
    TutorialOverlay.Reset(); TutorialOwner.Reset();
    if (World && World->GetGameInstance()) if (UNvGame* G = World->GetGameInstance()->GetSubsystem<UNvGame>()) if (G->MenuModeCode == 1059) G->MenuModeCode = 0;   // the menu under it sets its code again
    if (APlayerController* PC = Cast<APlayerController>(Player.GetController())) PC->SetInputMode(FInputModeGameAndUI());
}
