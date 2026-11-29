#pragma once
#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "NewVegasReadCommandlet.generated.h"

UCLASS()
class UNewVegasReadCommandlet : public UCommandlet
{
    GENERATED_BODY()
public:
    UNewVegasReadCommandlet();
    virtual int32 Main(const FString& Params) override;
};
