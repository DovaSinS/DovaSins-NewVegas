#include "NvIntroMovie.h"
#include "NvGame.h"
#include "NvSound.h"
#include "NewVegasReader.h"
#include "MoviePlayer.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"

DEFINE_LOG_CATEGORY_STATIC(LogNvIntroMovie, Log, All);
static FNvUnproven U_MovieParity(TEXT("Intro"), TEXT("PlayBink music hold (4th argument) and borders (5th argument)"), TEXT("todo: 0x008305e0 FalloutAudioMedia_MediaPause: the game-audio mute and the world-sound pause round the movie are ported. Not ported: PlayBink's 4th argument holds the music while the movie plays (the movie player's vtable 0x01082564 slots 3 / 4 = PauseMusic 0x00867270 / UnPauseMusic 0x00867280 -> MediaPause 0x008305e0 / 0x00830610): there is no music player here yet. 5th argument, borders (NiPlaybackFile::InitPlayback 0x00ec0cd0): on = the movie is sized to the screen's width and centred up-down (0x00ec2aa0, 0x00ec2bb0), off = sized to the screen's height and centred left-right (0x00ec2b20); UE's movie player always fits the whole picture inside the screen, which is the same picture only when borders is on and the movie's shape is as wide as the screen's or wider. UE Bink SDK cannot decode original FNVIntro.bik (tested: No Bink 1 support); derived H264/AAC uses installed FFmpeg and WindowsMoviePlayer."));

// port: 0x005d15d0 Cmd_PlayBink_Execute part + 0x00ec0e00 Movie_Play part, the audio steps in the game's order:
//   pause audio on: BSAudio_Mute(0, 6000) 0x005d1720 = every sound type muted at once (mask 0xFFFFFFFF, duration 0; exe bytes of 0x005d1720 / 0x00ad8480 / 0x00adca20),
//   then in Movie_Play BGSMoviePlayer::BeginMoviePlayback 0x008671a0 = BSAudio_PauseWorldSounds 0x007eb8a0 (types 0x3002 held); after the movie
//   EndMoviePlayback 0x00867220 (types 0x3002 let go, 0x007ec380) and BSAudio_UnMute(0) 0x005d1740.
// Left out: the audio and IO thread switches (SetUseMultipleThreads 0x00ad7230, IOManager_Pause / _Resume), the music hold (4th argument) and the borders (5th): U_MovieParity.
// bFade is the command's 4th argument: in the game's code it is the music hold, not a picture fade.
bool NvPlayIntroMovie(UNvGame& Game, const FString& Filename, bool bSkip, bool bPauseAudio, bool bFade, bool bBorders)
{
    // src: Cmd_PlayBink_Execute 0x005d15d0 / Movie_Play 0x00ec0e00: the command returns only after movie playback stops.
    if (IsRunningCommandlet() || !IsMoviePlayerEnabled() || !Game.Reader) return false;
    if (Filename.IsEmpty() || FPaths::GetCleanFilename(Filename) != Filename || Filename.Contains(TEXT("\"")) || Filename.Contains(TEXT(":"))) return false;
    const FString Input = FPaths::ConvertRelativePathToFull(FPaths::Combine(Game.Reader->DataRoot, TEXT("Video"), Filename));
    if (!IFileManager::Get().FileExists(*Input)) { UE_LOG(LogNvIntroMovie, Warning, TEXT("NV_INTRO missing movie %s"), *Input); return false; }
    // UE-side derived cache only; original game files stay untouched. Version in the name invalidates old conversion settings.
    const FString Stem = TEXT("nv_intro_v1_") + FPaths::GetBaseFilename(Filename);
    const FString Output = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Movies"), Stem + TEXT(".mp4")));
    if (IFileManager::Get().FileSize(*Output) <= 0 || IFileManager::Get().GetTimeStamp(*Output) < IFileManager::Get().GetTimeStamp(*Input))
    {
        FString Encoder = FPlatformMisc::GetEnvironmentVariable(TEXT("NV_FFMPEG"));
        if (Encoder.IsEmpty())
        {
            TArray<FString> Directories; FPlatformMisc::GetEnvironmentVariable(TEXT("PATH")).ParseIntoArray(Directories, TEXT(";"), true);
            for (FString Directory : Directories) { Directory.ReplaceInline(TEXT("\""), TEXT("")); const FString Candidate = FPaths::Combine(Directory, TEXT("ffmpeg.exe")); if (IFileManager::Get().FileExists(*Candidate)) { Encoder = Candidate; break; } }
        }
        if (Encoder.IsEmpty() || !IFileManager::Get().FileExists(*Encoder)) { UE_LOG(LogNvIntroMovie, Warning, TEXT("NV_INTRO installed ffmpeg not found; set NV_FFMPEG to its executable path")); return false; }
        IFileManager::Get().MakeDirectory(*FPaths::GetPath(Output), true);
        const FString Temporary = Output + TEXT(".tmp.mp4");
        const int32 Threads = FMath::Max(1, FPlatformMisc::NumberOfCoresIncludingHyperthreads() * 8 / 10); // UE-side conversion budget, not a game value.
        const FString Arguments = FString::Printf(TEXT("-nostdin -hide_banner -loglevel error -y -threads %d -filter_threads %d -i \"%s\" -map 0:v:0 -map 0:a:0? -c:v libx264 -preset veryfast -crf 18 -pix_fmt yuv420p -threads %d -c:a aac -b:a 192k -movflags +faststart \"%s\""), Threads, Threads, *Input, Threads, *Temporary);
        void* ReadPipe = nullptr; void* WritePipe = nullptr;
        if (!FPlatformProcess::CreatePipe(ReadPipe, WritePipe)) return false;
        FProcHandle Process = FPlatformProcess::CreateProc(*Encoder, *Arguments, false, true, true, nullptr, 0, nullptr, WritePipe);
        if (!Process.IsValid()) { FPlatformProcess::ClosePipe(ReadPipe, WritePipe); return false; }
        const double Started = FPlatformTime::Seconds(); FString Errors;
        while (FPlatformProcess::IsProcRunning(Process) && FPlatformTime::Seconds() - Started < 600.0)
        {
            Errors += FPlatformProcess::ReadPipe(ReadPipe); Errors = Errors.Right(4096);
            FPlatformProcess::Sleep(0.05f);
        }
        if (FPlatformProcess::IsProcRunning(Process)) FPlatformProcess::TerminateProc(Process, true);
        int32 Code = -1; FPlatformProcess::GetProcReturnCode(Process, &Code);
        Errors += FPlatformProcess::ReadPipe(ReadPipe); FPlatformProcess::CloseProc(Process); FPlatformProcess::ClosePipe(ReadPipe, WritePipe);
        if (Code != 0 || IFileManager::Get().FileSize(*Temporary) <= 0) { UE_LOG(LogNvIntroMovie, Warning, TEXT("NV_INTRO conversion failed/timed out code=%d %s"), Code, *Errors); return false; }
        if (!IFileManager::Get().Move(*Output, *Temporary, true, true)) return false;
    }
    FModuleManager::Get().LoadModule(TEXT("WindowsMoviePlayer"));
    IGameMoviePlayer* Player = GetMoviePlayer();
    if (!Player || Player->IsMovieCurrentlyPlaying()) return false;
    FLoadingScreenAttributes Attributes;
    Attributes.MoviePaths.Add(Stem); // WindowsMovieStreamer.cpp:258,481 appends Content/Movies and .mp4.
    Attributes.bMoviesAreSkippable = bSkip;
    Attributes.bAutoCompleteWhenLoadingCompletes = false;
    Attributes.bAllowEngineTick = false; // No nested quest/script ticks while the current command is waiting.
    Player->SetupLoadingScreen(Attributes);
    UE_LOG(LogNvIntroMovie, Display, TEXT("NV_INTRO begin=%s skip=%d audioMute=%d musicHold=%d (not ported) borders=%d (not ported)"), *Filename, bSkip, bPauseAudio, bFade, bBorders);
    const uint32 AllTypes = 0xFFFFFFFF, WorldSounds = 0x3002;   // src: BSAudio_Mute 0x005d1720 (push -1); BSAudio_PauseWorldSounds 0x007eb8a0 (0x3002)
    if (bPauseAudio) { NvAudio::MuteAllOfType(Game, AllTypes, true); NvAudio::PauseAllOfType(Game, WorldSounds, true); }
    const bool bPlayed = Player->PlayMovie();
    if (bPlayed) Player->WaitForMovieToFinish(false); else UE_LOG(LogNvIntroMovie, Warning, TEXT("NV_INTRO native player could not start"));
    if (bPauseAudio) { NvAudio::PauseAllOfType(Game, WorldSounds, false); NvAudio::MuteAllOfType(Game, AllTypes, false); }
    if (bPlayed) UE_LOG(LogNvIntroMovie, Display, TEXT("NV_INTRO playback stopped=%s"), *Filename);
    return bPlayed;
}
