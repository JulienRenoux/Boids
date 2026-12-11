#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"

#include "BoidsNiagaraBuilderCommandlet.generated.h"

UCLASS()
class UBoidsNiagaraBuilderCommandlet : public UCommandlet
{
    GENERATED_BODY()

public:
    virtual int32 Main(const FString& Params) override;
};
