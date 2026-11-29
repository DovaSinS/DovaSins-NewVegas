#pragma once
#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Containers/Ticker.h"
#include "NewVegasReader.generated.h"

USTRUCT(BlueprintType)
struct FNvField
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly) FString Signature;
    UPROPERTY(BlueprintReadOnly) TArray<uint8> Bytes;
};

USTRUCT(BlueprintType)
struct FNvRecord
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly) int64 FormId = 0;
    UPROPERTY(BlueprintReadOnly) FString Signature;
    UPROPERTY(BlueprintReadOnly) FString Plugin;
    UPROPERTY(BlueprintReadOnly) FString EditorId;
    UPROPERTY(BlueprintReadOnly) FString Name;
    UPROPERTY(BlueprintReadOnly) int64 Flags = 0;
    UPROPERTY(BlueprintReadOnly) int64 WorldId = 0;
    UPROPERTY(BlueprintReadOnly) int64 CellId = 0;
    UPROPERTY(BlueprintReadOnly) int64 TopicId = 0;
    UPROPERTY(BlueprintReadOnly) TArray<FNvField> Fields;
};

USTRUCT(BlueprintType)
struct FNvLocation
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly) int64 ReferenceId = 0;
    UPROPERTY(BlueprintReadOnly) int64 BaseId = 0;
    UPROPERTY(BlueprintReadOnly) int64 CellId = 0;
    UPROPERTY(BlueprintReadOnly) int64 WorldId = 0;
    UPROPERTY(BlueprintReadOnly) FString CellEditorId;
    UPROPERTY(BlueprintReadOnly) FString CellName;
    UPROPERTY(BlueprintReadOnly) FString WorldEditorId;
    UPROPERTY(BlueprintReadOnly) FString WorldName;
    // Native New Vegas units and radians. Never silently apply Skyrim's scale.
    UPROPERTY(BlueprintReadOnly) FVector GamePosition = FVector::ZeroVector;
    UPROPERTY(BlueprintReadOnly) FVector RotationRadians = FVector::ZeroVector;
    UPROPERTY(BlueprintReadOnly) FIntPoint ExteriorGrid = FIntPoint::ZeroValue;
    UPROPERTY(BlueprintReadOnly) bool HasExteriorGrid = false;
    UPROPERTY(BlueprintReadOnly) bool HasPosition = false;
};

USTRUCT(BlueprintType)
struct FNvQuestEntry
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly) int32 Index = -1;
    UPROPERTY(BlueprintReadOnly) FString Text;
    UPROPERTY(BlueprintReadOnly) bool IsObjective = false;
};

USTRUCT(BlueprintType)
struct FNvScript
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly) FString Source;
    UPROPERTY(BlueprintReadOnly) TArray<uint8> Bytecode;
    UPROPERTY(BlueprintReadOnly) TArray<int64> References;
    UPROPERTY(BlueprintReadOnly) int32 Stage = -1;
    UPROPERTY(BlueprintReadOnly) int32 Objective = -1;
    UPROPERTY(BlueprintReadOnly) int32 Type = -1;
    UPROPERTY(BlueprintReadOnly) bool CanExecute = false;
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FNvReloaded, int32, Generation);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FNvLocationChanged, const FNvLocation&, Location);

// An independent New Vegas adapter. The copied Skyrim readers remain intact.
UCLASS()
class UNvGameReader : public UGameInstanceSubsystem
{
    GENERATED_BODY()
public:
    virtual void Initialize(FSubsystemCollectionBase& Collection) override;
    virtual void Deinitialize() override;
    UFUNCTION(BlueprintCallable, Category="New Vegas|Files")
    bool OpenGame(const FString& DataDirectory, const TArray<FString>& LoadOrder, FString& Error);
    UFUNCTION(BlueprintCallable, Category="New Vegas|Files")
    bool OpenConfiguredGame(FString& Error);
    UFUNCTION(BlueprintCallable, Category="New Vegas|Files")
    bool RefreshIfChanged(bool& Changed, FString& Error);
    UFUNCTION(BlueprintCallable, Category="New Vegas|Records")
    bool ReadRecord(int64 FormId, FNvRecord& Record, FString& Error) const;
    UFUNCTION(BlueprintPure, Category="New Vegas|Records")
    TArray<int64> ListRecords(const FString& Signature) const;
    UFUNCTION(BlueprintPure, Category="New Vegas|Records")
    TMap<FString,int32> RecordCounts() const;
    UFUNCTION(BlueprintPure, Category="New Vegas|Records")
    int64 ResolveReference(const FNvRecord& Record, int64 FileRelativeId) const;
    UFUNCTION(BlueprintPure, Category="New Vegas|Records")
    static FString TextField(const FNvRecord& Record, const FString& Signature, int32 Occurrence=0);
    UFUNCTION(BlueprintPure, Category="New Vegas|Story")
    static TArray<FNvQuestEntry> QuestEntries(const FNvRecord& Record);
    UFUNCTION(BlueprintCallable, Category="New Vegas|Story")
    TArray<FNvScript> ReadScripts(const FNvRecord& Record) const;
    UFUNCTION(BlueprintCallable, Category="New Vegas|Location")
    bool ReadLocation(int64 FormId, FNvLocation& Location, FString& Error) const;
    UFUNCTION(BlueprintCallable, Category="New Vegas|Location")
    bool ReadConfiguredWorld(FNvRecord& World, FString& Error) const;
    UFUNCTION(BlueprintPure, Category="New Vegas|Location")
    TArray<int64> ListWorldCells(int64 WorldId) const;
    UFUNCTION(BlueprintPure, Category="New Vegas|Location")
    TArray<int64> ListCellReferences(int64 CellId) const;
    UFUNCTION(BlueprintCallable, Category="New Vegas|Location")
    void TrackReference(int64 FormId);
    UFUNCTION(BlueprintCallable, Category="New Vegas|Assets")
    bool ReadAsset(const FString& RelativePath, TArray<uint8>& Bytes, FString& Error) const;
    UFUNCTION(BlueprintPure, Category="New Vegas|Assets")
    TArray<FString> ListAssets(const FString& Prefix) const;
    UFUNCTION(BlueprintCallable, Category="New Vegas|UI")
    bool ReadMenu(const FString& RelativePath, FString& Xml, TArray<FString>& Includes, FString& Error) const;
    UPROPERTY(BlueprintReadOnly, Category="New Vegas") FString DataRoot;
    UPROPERTY(BlueprintReadOnly, Category="New Vegas") TArray<FString> Plugins;
    UPROPERTY(BlueprintReadOnly, Category="New Vegas") int32 Generation=0;
    UPROPERTY(BlueprintReadOnly, Category="New Vegas") FString LastError;
    UPROPERTY(BlueprintAssignable, Category="New Vegas") FNvReloaded OnReloaded;
    UPROPERTY(BlueprintAssignable, Category="New Vegas") FNvLocationChanged OnLocationChanged;
    TArray<FNvRecord> ReadNavInfos() const;   // the NAVI record of every plugin, load order (ReadRecord gives only the last plugin's)
private:
    bool ReadEntry(const void* Entry,int64 FormId,FNvRecord& Record,FString& Error) const;
    TSharedPtr<struct FNvStore> Store;
    TArray<FString> RequestedOrder;
    FTSTicker::FDelegateHandle TickHandle;
    int64 TrackedId=0;
};

// Headless checks. An area file registers one: static FNvCheck X(TEXT("Name"), &Fn);
// Run: Check-Reader.ps1 -Check Name  (report lands in Saved/nv-check-Name.txt).
struct FNvCheck
{
    using FRun = bool(*)(UNvGameReader& Reader, const FString& Params, FString& Report);
    static TMap<FString,FRun>& All() { static TMap<FString,FRun> M; return M; }
    FNvCheck(const TCHAR* Name, FRun Run) { All().Add(Name, Run); }
};

// The no-guessing list. A value or rule with no source in the game's code, files or documentation is NOT invented:
// the behaviour stays off (or the raw record value is used) and it is registered here. Check-Reader.ps1 -Check Unproven prints all.
// static FNvUnproven U(TEXT("Player"), TEXT("eye height"), TEXT("searched: playercharacter*.cpp GetEyeHeight, Fallout.ini; no formula found"));
struct FNvUnproven
{
    struct FRow { FString Area, What, Searched; };
    static TArray<FRow>& All() { static TArray<FRow> A; return A; }
    FNvUnproven(const TCHAR* Area, const TCHAR* What, const TCHAR* Searched) { All().Add({Area, What, Searched}); }
};

// Generated Blueprint assets inherit this and bind a real form, not a Skyrim script.
UCLASS(Blueprintable, BlueprintType)
class UNvFormReader : public UObject
{
    GENERATED_BODY()
public:
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="New Vegas") int64 FormId=0;
    UFUNCTION(BlueprintCallable, Category="New Vegas")
    bool Read(UNvGameReader* Reader, FNvRecord& Record, FString& Error) const;
};
