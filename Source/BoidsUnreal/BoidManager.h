#pragma once

#include "BoidsUnreal/BoidsSettings.h"
#include "CoreMinimal.h"
#include "Math/MathFwd.h"
#include "Subsystems/WorldSubsystem.h"
#include "Boid.h"

#include "BoidManager.generated.h"

class ABoidsWorld;

UCLASS(MinimalAPI)
class UBoidManager : public UTickableWorldSubsystem
{
    GENERATED_BODY()

    public:
    
    void Initialize(FSubsystemCollectionBase& Collection) override;
    void OnWorldBeginPlay(UWorld& InWorld) override;
    void Tick(float DeltaTime) override;
    void Deinitialize() override;
    TStatId GetStatId() const override;

    void AddBoid(TObjectPtr<ABoid>);
    void RemoveBoid(TObjectPtr<ABoid>);

    private:
    FVector ApplyWorldBoundaries(ABoid* InBoid);
    FVector GetClosestPointOnBoxSurface(const FBox& Box, const FVector& Point, bool& bIsInside);

    void ParallelWork(float DeltaTime);
    void ParallelWorkFlat(float DeltaTime);
    void SequentialWork(float DeltaTime);

    TArray<TWeakObjectPtr<ABoid>>Boids;

    // Settings
    float VMin = 0.f;
    float VMax = 0.f;

    float SqrNeighbourDistanceCheck = 0.f;

    TObjectPtr<ABoidsWorld> WorldBoundaries;

    float SqrWorldEdgeBuffer = 0.f;
    float ReturnToCenterSpreadDeg = 0.f;

    float SeparationWeight = 1.f;
    float AlignmentWeight = 1.f;
    float CohesionWeight = 1.f;

    int BoidsToSpawn = 50;
    TSubclassOf<ABoid> BoidClassToSpawn = ABoid::StaticClass();

    EBoidsWorkMode WorkMode = EBoidsWorkMode::Sequential;

    void ApplySettings(UBoidsSettings* Settings);
};