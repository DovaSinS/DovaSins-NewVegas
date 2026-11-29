#pragma once
#include "CoreMinimal.h"
class UNvGame;
// Blocks script continuation until native movie playback ends/skips. False means no playback was completed.
// bPauseAudio mutes the game's sounds round the movie; bFade (the game's music hold) and bBorders are not applied: U_MovieParity in NvIntroMovie.cpp.
bool NvPlayIntroMovie(UNvGame& Game, const FString& Filename, bool bSkip, bool bPauseAudio, bool bFade, bool bBorders);
