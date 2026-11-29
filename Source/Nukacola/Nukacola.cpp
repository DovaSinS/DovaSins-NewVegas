// Nukacola: New Vegas project module, forked from DovahKin.
#include "Modules/ModuleManager.h"
#include "Engine/Engine.h"
#include "Misc/CoreDelegates.h"
#include "Engine/GameViewportClient.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "NvGame.h"
#include "NvDialogue.h"

DEFINE_LOG_CATEGORY_STATIC(LogNukacola, Log, All);

class FNukacolaModule : public FDefaultGameModuleImpl
{
	virtual void StartupModule() override
	{
		UE_LOG(LogNukacola, Display, TEXT("Nukacola module loaded"));
		// UE side (our choice): a 144 fps frame limit, 60 while a menu is open (the GPU ran ~92 % busy at ~127 fps with the Reflectron's
		// 4 scene captures). Checked at the start of each frame, as a paused game (pause menu) ticks no actor or UNvGame. Set only on a change.
		FCoreDelegates::OnBeginFrame.AddLambda([]
		{
			UWorld* World = GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetWorld() : nullptr;
			UNvGame* G = World && World->GetGameInstance() ? World->GetGameInstance()->GetSubsystem<UNvGame>() : nullptr;
			const bool bMenu = G && (G->MenuModeCode != 0 || G->bUiBlocking || NvActiveConversation(*G));   // the menu part of ANvPlayer::ControlAllowed
			const float Want = bMenu ? 60.f : 144.f;
			if (GEngine && GEngine->GetMaxFPS() != Want) GEngine->SetMaxFPS(Want);
		});
	}
};

IMPLEMENT_PRIMARY_GAME_MODULE(FNukacolaModule, Nukacola, "Nukacola");
