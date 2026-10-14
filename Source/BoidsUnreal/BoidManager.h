#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Boid.h"

#include "BoidManager.generated.h"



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

    FVector CalculateSeparation(TWeakObjectPtr<ABoid> InBoid);

    FVector CalculateAlignement(TWeakObjectPtr<ABoid> InBoid);

    FVector CalculateCohesion(TWeakObjectPtr<ABoid> InBoid);

    TArray<TWeakObjectPtr<ABoid>>Boids;
};