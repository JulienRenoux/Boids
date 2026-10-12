#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Boid.h"

#include "BoidManager.generated.h"



UCLASS(MinimalAPI)
class UBoidManager : public UWorldSubsystem
{
    GENERATED_BODY()

    public:
    void AddBoid(TObjectPtr<ABoid>);
    void  RemoveBoid(TObjectPtr<ABoid>);

    private:
    void UpdateBoid(TWeakObjectPtr<ABoid> InBoid);

    FVector CalculateSeparation(TWeakObjectPtr<ABoid> InBoid);

    FVector CalculateAlignement(TWeakObjectPtr<ABoid> InBoid);

    FVector CalculateCohesion(TWeakObjectPtr<ABoid> InBoid);

    TArray<TWeakObjectPtr<ABoid>>Boids;
};