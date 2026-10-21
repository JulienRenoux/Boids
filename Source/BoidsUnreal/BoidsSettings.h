#pragma once

#include "BoidsWorld.h"
#include "Engine/DataAsset.h"
#include "UObject/SoftObjectPtr.h"
#include "BoidsSettings.generated.h"

UCLASS(MinimalAPI)
class UBoidsSettings : public UDataAsset
{
    GENERATED_BODY()

    public:
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    float VMin = 500.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    float VMax = 1000.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    float NeighbourDistanceCheck = 500.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    TSoftObjectPtr<ABoidsWorld> WorldBoundaries;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    float WorldEdgeBuffer = 200.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    float SeparationWeigh = 1.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    float AlignmentWeigh = 1.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    float CohesionWeigh = 1.f;

};