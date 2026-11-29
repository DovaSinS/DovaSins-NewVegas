#pragma once
// New Vegas sound: decoders for the game's audio files (loose or in BSAs), SOUN forms, music / ambient data and a player.
//  * .wav  : PCM 16 bit only. A scan of every .wav in all 20 game archives (4,626 distinct paths, 4,638 archive entries) found only format tag 1 / 16 bit, so no other wav decoder exists.
//  * .ogg  : Vorbis I, own decoder (no library, no Build.cs change)                       decoded here (NvSound.cpp)
//  * .mp3  : radio and music. UE has no MP3 decoder and a decoder is a library-sized piece of code: music is NOT decoded (registered as unproven in
//            NvSound.cpp). Frames are read for rate / channels / length (NvProbeMp3) so the music data can be reported.
#include "CoreMinimal.h"
#include "NewVegasReader.h"
#include "NvGame.h"
#include "Subsystems/WorldSubsystem.h"
#include "NvSound.generated.h"

struct FNvPcm
{
    TArray<int16> Samples;         // interleaved
    int32 Rate = 0, Channels = 0;
    FString Format;                // "pcm16", "vorbis"
    int64 Frames() const { return Channels ? Samples.Num() / Channels : 0; }
    double Seconds() const { return Rate ? double(Frames()) / Rate : 0.0; }
};

bool NvDecodeWav(const TArray<uint8>& Bytes, FNvPcm& Out, FString& Error);
bool NvDecodeOgg(const TArray<uint8>& Bytes, FNvPcm& Out, FString& Error);
bool NvProbeMp3(const TArray<uint8>& Bytes, int32& Rate, int32& Channels, double& Seconds, FString& Error);
bool NvDecodeAudio(const TArray<uint8>& Bytes, const FString& Name, FNvPcm& Out, FString& Error);      // by extension; .mp3 fails with a plain message
TSharedPtr<FNvPcm> NvLoadAudio(UNvGameReader& Reader, const FString& RelativePath, FString& Error);    // ReadAsset + decode, cached (about 96 MB)
TSharedPtr<FNvPcm> NvLoadAudio(UNvGameReader& Reader, const FString& RelativePath, FString& Error, bool bCachedOnly);   // bCachedOnly: no read / decode, null when not cached
void NvCacheAudio(const FString& RelativePath, const TSharedPtr<FNvPcm>& Pcm);   // game thread: put a worker-decoded file into the cache
bool NvLipTiming(UNvGameReader& Reader, const FString& VoicePath, float& Wait, float& Length);   // a line with a .lip: the voice's wait after the lips start, and the line's length (0x009344d0); false = no .lip
void NvSoundUseReader(UNvGameReader& Reader);   // installs NvVoiceSeconds (NvGame.h): the decoded length of a voice file, read from the .ogg's last page (0 = missing)

// One SOUN form with what the game's code does with it (ApplySoundFormToGameSound 0x0082d400, GetSoundPathAndFlags 0x0082d150, GetFlagMask 0x005e39b0).
struct FNvSoundDef
{
    int64 Id = 0; FString EditorId;
    FString File;                  // game-relative ("sound/fx/..."), or a folder (ends with "/")
    bool bFolder = false;
    float MinDistanceCm = 0, MaxDistanceCm = 0;   // SetMinMax(min * 5, max * 100) game units (a 0 byte means 14 / 60), as UE cm (NvUnitCm)
    float StaticAttenuationDb = 0; // SetStaticAttenuation(ushort cdB): the sound is quieter by cdB / 100 dB
    float FrequencyVariance = 0;   // fraction: random frequency shift of +-(byte / 100), only with the random-frequency flag (0x01)
    int16 CurvePoints[5] = {};     // SetAttenuationCurve: five points clamped to 0..100 (defaults 100, 50, 20, 5, 0)
    int16 ReverbAttenuation = 0; uint8 Priority = 0;
    bool bLoop = false, bEnvelope = false, b2D = false, bRandomFrequency = false, b2DRadius = false, bMuteSubmerged = false, bStartRandomPosition = false;
    float StartHour = 0, EndHour = 0;   // time constraint bytes * 0.09375 (SetTimeConstraints; the region ambient test 0x0082d7c0)
    uint32 Flags = 0;
};
bool NvReadSoundDef(UNvGameReader& Reader, int64 SoundId, FNvSoundDef& Out, FString& Error);
// File of a SOUN: the file itself, or for a folder a random .ogg (else .wav) in it that is not the one picked last time (FindDialogueFile 0x005e3630).
FString NvPickSoundFile(UNvGameReader& Reader, const FNvSoundDef& Def, FRandomStream& Rng);

// ---- Music.
// What the decompile shows: the automatic music is chosen by FalloutAudioMedia::UpdateMediaLocation 0x0082fb70 from MediaSets (MSET): the player's media
// location controller (ALOC, through the nearest audio marker), else the region sound data of the current acoustic space (incidental set = explore, battle
// sets = combat). A MUSC (BGSMusicType) is played only when a script asks for it (command at tesscriptfunctions.cpp 0x005c24b0 -> PlayMusicType 0x00830010).
struct FNvMediaSet
{
    int64 Id = 0; FString Edid; int32 Type = -1; FString TypeName;   // MSET NAM1: 0 battle, 1 location, 2 dungeon, 3 incidental
    struct FFile { FString Label, Path; bool bExists = false; float Db = 0; double Seconds = 0; };
    TArray<FFile> Files;
};
bool NvReadMediaSet(UNvGameReader& Reader, int64 Id, FNvMediaSet& Out);

// The media sets a cell's regions name (REGN sound data: RDSI incidental = explore, RDSB battle) and its acoustic space; nothing is chosen between regions
// (the game's choice is not readable), all are listed.
struct FNvMusicPick
{
    struct FRegionSets { int64 Region = 0; FString Edid; uint8 Priority = 0; FNvMediaSet Incidental; TArray<FNvMediaSet> Battle; int64 Music = 0; };
    int64 CellId = 0, CellMusic = 0, AcousticSpace = 0;   // CellMusic = the cell's XCMO MUSC (data only: nothing in the game code selects it)
    TArray<FRegionSets> Regions;
    FString Report;
};
void NvPickMusic(UNvGameReader& Reader, int64 CellId, FNvMusicPick& Out);

// A MUSC played on a script's request (BGSMusicType 0x00591550 / 0x00591410 / 0x005917b0, GetLooping 0x00830050, GetAttenuation 0x00830080).
struct FNvMusicTrack
{
    int64 Music = 0; FString Edid, Folder, Track; TArray<FString> Candidates; bool bLoop = false; float Decibels = 0; double Seconds = 0; int32 Rate = 0, Channels = 0;
    FString Report;
};
bool NvPlayMusicType(UNvGameReader& Reader, int64 MusicId, FRandomStream& Rng, FNvMusicTrack& Out);

// Ambient: the region sound rows allowed at this hour (SoundPlaybackManager::ProcessPendingSounds 0x0082d7c0):
// a row plays when the sound's start/end window (0.09375 h units) contains the hour; looping sounds run all the time, others fire with chance / 20,000,000 per update.
struct FNvAmbientRow { int64 Region = 0, Sound = 0; FString Edid, File; bool bLoop = false, bAllowed = false; double Chance = 0, StartHour = 0, EndHour = 0; uint32 Weather = 0; };
TArray<FNvAmbientRow> NvPickAmbient(UNvGameReader& Reader, int64 CellId, double Hour);
// The acoustic space (ASPC) loops of a cell: dawn/default, afternoon, dusk, night, walla (SoundPlaybackManager 0x0082d7c0 picks one by the time of day).
struct FNvAcousticLoop { FString Label; int64 Sound = 0; FString Edid, File; };
TArray<FNvAcousticLoop> NvAcousticLoops(UNvGameReader& Reader, int64 CellId);
int64 NvFindExteriorCell(UNvGameReader& Reader, int64 WorldId, int32 GridX, int32 GridY);   // 0 = none
void NvPlayMenuSound(class UNvGame& Game, int32 Index);   // InterfaceManager_PlayMenuSound 0x00717280: menu sound by the game's index (1 OK, 2 cancel, 3 prev/next, 4 focus ...), -1 / unknown = none

// ---- BSAudio groups: the sound flags, the volume of a group, mute / pause by type, sound handles a caller can stop (NvSound.cpp "BSAudio groups").
// The logic side asks here (state on UNvGame::Audio + broadcasts); UNvSoundPlayer plays it.
namespace NvAudio
{
// src: BSAudioManager_InitSoundForm 0x00ae5870 (1 = 2D, 2 = 3D), ResolveAudioHandle 0x00ae5680 (0x10 = looping), BSAudioManager::GetVolumeValue 0x00adac30 (the group bits)
enum : uint32 { F2D = 0x1, F3D = 0x2, FVoice = 0x4, FFoot = 0x8, FLoop = 0x10, FMusic = 0x800, FRadio = 0x100000, FMusicOnly = 0x800000 };
float Volume(float Base, uint32 Flags);                                // BSAudioManager::GetVolumeValue 0x00adac30
int32 Play(class UNvGame& G, const TCHAR* SoundEdid, uint32 Flags);    // GetSoundHandleByEditorName 0x00ad7550 + BSSoundHandle::Play 0x00ad8830; 0 = no sound (the game's -1)
void Stop(class UNvGame& G, int32& Handle);                            // BSSoundHandle::Stop 0x00ad88f0 + Release 0x00ad8d10: the handle is 0 after
void MuteAllOfType(class UNvGame& G, uint32 Mask, bool bMute);         // BSAudioManager_MuteAllOfType 0x00adca20 / _UnMuteAllOfType 0x00adcaa0 (duration 0)
void PauseAllOfType(class UNvGame& G, uint32 Mask, bool bPause);       // BSAudioManager_PauseAllOfType 0x00adcb20 / _UnPauseAllOfType 0x00adcc10 (second argument false)
void VolumeChanged(class UNvGame& G);                                  // BSAudio::SetXVolume 0x00ad7b10..0x00ad7c00: message 14, every sound takes its group's volume again
bool StartsMuted(const struct FNvAudio& A, uint32 Flags);              // a sound with these flags starts silent now (ProcessMessage case 1: attenuation 10000)
bool StartsPaused(const struct FNvAudio& A, uint32 Flags);             // a sound with these flags starts held now (HasMatchingEntry 0x00ae6d30)
}
struct FNvAudio
{
    uint32 MuteMask = 0;             // iMuteMask (ProcessMessage 0x00adf080 cases 24 / 25)
    TArray<uint32> PausedTypes;      // the paused type masks (case 26 AddSlot, case 27 ClearPausedType)
    int32 LastHandle = 0;            // the sound ids given out (BSSoundHandle::iSoundID)
    TSet<int32> Playing;             // handles played and not stopped yet (logic side: the checks read it)
    TMulticastDelegate<void(int32 /*Handle*/, int64 /*SOUN form*/, uint32 /*Flags*/)> OnPlay;
    TMulticastDelegate<void(int32 /*Handle*/)> OnStop;
    FSimpleMulticastDelegate OnRefresh;   // a volume changed (message 14): every live sound takes its volume again
    TMulticastDelegate<void(uint32 /*Mask*/, bool /*bMute*/)> OnMute;     // messages 24 / 25
    TMulticastDelegate<void(uint32 /*Mask*/, bool /*bPause*/)> OnPause;   // messages 26 / 27
    static FNvAudio& Of(class UNvGame& G);
};

// Plays what UNvGame says: voice lines at the speaker (3D), SOUN forms at a reference (or 2D).
UCLASS()
class UNvSoundPlayer : public UWorldSubsystem
{
    GENERATED_BODY()
public:
    virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
    virtual void OnWorldBeginPlay(UWorld& InWorld) override;
    virtual void Deinitialize() override;
    void PlayVoice(int64 SpeakerRef, int64 InfoId, const FString& VoicePath);
    void PlaySound(int64 SoundId, int64 AtRef);
    // Volume = the sound's own level (before its group's volume); Flags = its BSAudio flags (NvAudio::F*); Handle = the logic side's handle, 0 = none
    bool PlayPcm(const TSharedPtr<FNvPcm>& Pcm, const FVector& Where, bool b3D, bool bLoop, float Volume, float Pitch, float MinCm, float MaxCm, AActor* Attach, uint32 Flags, int32 Handle = 0);
    void StopAll();
    int32 Played = 0, Failed = 0;
    FString LastError;
private:
    UPROPERTY(Transient) TArray<TObjectPtr<UAudioComponent>> Live;
    struct FLiveSound { uint32 Flags = 0; float Base = 1.f; int32 Handle = 0; bool bMuted = false; };   // per sound: its BSAudio flags, its volume before the group volume, its handle (0 = none), the mute flag (0x400)
    TArray<FLiveSound> LiveInfo;                                                   // same index as Live
    void PlayForm(int64 SoundId, int64 AtRef, uint32 Flags, int32 Handle);
    void PlayHandle(int32 Handle, int64 SoundId, uint32 Flags);
    void StopHandle(int32 Handle);
    void Refresh();
    void MuteType(uint32 Mask, bool bMute);
    void PauseType(uint32 Mask, bool bPause);
    FDelegateHandle AudioPlayHandle, AudioStopHandle, AudioRefreshHandle, AudioMuteHandle, AudioPauseHandle;
    TWeakObjectPtr<UNvGame> Game;
    FDelegateHandle SayHandle, SoundHandle, SayStopHandle;
    TMap<int64, TWeakObjectPtr<UAudioComponent>> Voices;   // the speaker's dialogue sound (one per actor: the process sound handle 0)
    TMap<int64, FString> VoiceDecoding;                     // UE side: the voice file each speaker waits on while a worker decodes it (newest line wins)
    void StopVoice(int64 SpeakerRef);
    FRandomStream Rng{ 4711 };   // UE side: the seed of the random pitch / file picks, not a game value
    void Prune();
};
