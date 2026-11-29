#pragma once
#include "CoreMinimal.h"

class ANvPlayer;
class UNvGame;

// UE presentation of the original queued player-name request; no quest stages are advanced here.
void NvTickIntro(ANvPlayer& Player);
void NvCloseIntro(ANvPlayer& Player);
void NvFinishPlayerName(UNvGame& Game, const FString& Name);
TSharedPtr<class SWidget> NvMakeNameMenu(UNvGame& Game, ANvPlayer& Player);
// The tutorial manager (NvIntro.cpp): ShowMessage 0x00718630 queues tutorial message Id (MESG form 0x168 + Id) for a menu after DelayMs; NvTickTutorials (Update 0x007182e0)
// opens it (UNvGame::TutorialToOpen -> the Tutorial Menu, NvMakeTutorialMenu in NvNameMenu.cpp).
bool NvTutorialShowMessage(UNvGame& Game, int32 Id, int32 MenuId, int32 DelayMs);
void NvTickTutorials(UNvGame& Game, float Dt);
TSharedPtr<class SWidget> NvMakeTutorialMenu(UNvGame& Game, ANvPlayer& Player, int64 Message);
void NvCloseTutorialMenu(ANvPlayer& Player);
