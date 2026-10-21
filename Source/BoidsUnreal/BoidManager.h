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
    void UpdateBoid(TWeakObjectPtr<ABoid> InBoid);

    FVector CalculateSeparation(ABoid* InBoid);

    FVector CalculateAlignement(ABoid* InBoid);

    FVector CalculateCohesion(ABoid* InBoid);

    TArray<TWeakObjectPtr<ABoid>>Boids;

    private:

    float VMin = 0.f;
    float VMax = 0.f;

    float NeighbourDistanceCheck = 0.f;

    TObjectPtr<ABoidsWorld> WorldBoundaries;

    float WorldEdgeBuffer = 0.f;
    float ReturnToCenterSpreadDeg = 0.f;

    float SeparationWeigh = 1.f;
    float AlignmentWeigh = 1.f;
    float CohesionWeigh = 1.f;

    void ApplySettings(UBoidsSettings* Settings);
};