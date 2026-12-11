#pragma once

#include "Boid.h"
#include "BoidsWorld.h"
#include "Delegates/DelegateCombinations.h"
#include "Engine/DataAsset.h"
#include "UObject/SoftObjectPtr.h"
#include "BoidsSettings.generated.h"

class FObjectPostSaveRootContext;
class UNiagaraSystem;

DECLARE_MULTICAST_DELEGATE_OneParam(FOnBoidsSettingsSaved, UBoidsSettings*);

UENUM(BlueprintType)
enum class EBoidsWorkMode : uint8
{
    Sequential      UMETA(DisplayName = "Sequential"),
    Parallel        UMETA(DisplayName = "Parallel"),
    ParallelFlat    UMETA(DisplayName = "ParallelFlat"),
    SpatialParition UMETA(DisplayName = "SpatialParition"),
    FlatGrid        UMETA(DisplayName = "FlatGrid"),
    FlatGridParallel UMETA(DisplayName = "FlatGridParallel"),
    GPU             UMETA(DisplayName = "GPUNiagara"),
    GPUCompute      UMETA(DisplayName = "GPUCompute")
};

UCLASS(MinimalAPI)
class UBoidsSettings : public UDataAsset
{
    GENERATED_BODY()

    public:
#if WITH_EDITOR
    virtual void PostEditChangeProperty(struct FPropertyChangedEvent& PropertyChangedEvent) override;
#endif

    FOnBoidsSettingsSaved OnSaved;
    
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
    float ReturnToCenterSpreadDeg = 50.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    float SeparationWeight = 1.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    float AlignmentWeight = 1.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    float CohesionWeight = 1.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    int BoidsToSpawn = 50;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    TSubclassOf<ABoid> BoidClassToSpawn = ABoid::StaticClass();

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    EBoidsWorkMode WorkMode = EBoidsWorkMode::Sequential;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    bool bShowSpatialPartition = false;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    TSoftObjectPtr<UNiagaraSystem> GPUBoidSystem;
};