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
    void Deinitialize() override;
    void Tick(float DeltaTime) override;
    TStatId GetStatId() const override;

    void AddBoid(TObjectPtr<ABoid>);
    void RemoveBoid(TObjectPtr<ABoid>);

    private:
    FVector ApplyWorldBoundaries(ABoid* InBoid);

    TArray<TWeakObjectPtr<ABoid>>Boids;

    float VMin = 0.f;
    float VMax = 0.f;

    float NeighbourDistanceCheck = 0.f;

    TObjectPtr<ABoidsWorld> WorldBoundaries;

    float WorldEdgeBuffer = 0.f;
    float ReturnToCenterSpreadDeg = 0.f;

    float SeparationWeight = 1.f;
    float AlignmentWeight = 1.f;
    float CohesionWeight = 1.f;

    void ApplySettings(UBoidsSettings* Settings);
};