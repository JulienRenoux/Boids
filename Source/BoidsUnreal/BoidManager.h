#pragma once

#include "BoidsUnreal/BoidsSettings.h"
#include "BoidsGPUData.h"
#include "CoreMinimal.h"
#include "Math/MathFwd.h"
#include "Subsystems/WorldSubsystem.h"
#include "Boid.h"
#include "FlatSpatialGrid.h"

#include "BoidManager.generated.h"

class ABoidsGPUVisualizer;
class ABoidsWorld;
class FBoidsGPUSim;
class UNiagaraComponent;
class UNiagaraSystem;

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
    struct FBoidGridState
    {
        FVector Position = FVector::ZeroVector;
        FVector Velocity = FVector::ZeroVector;
        ABoid* Actor = nullptr;
    };

    FVector ApplyWorldBoundaries(ABoid* InBoid);
    FVector GetClosestPointOnBoxSurface(const FBox& Box, const FVector& Point, bool& bIsInside);
    void MoveBoid(ABoid* Boid, const FVector& Velocity, float DeltaTime);

    void ParallelWork(float DeltaTime);
    void ParallelWorkFlat(float DeltaTime);
    void SequentialWork(float DeltaTime);
    void SpatialParitionWork(float DeltaTime);
    void FlatGridWork(float DeltaTime);
    void FlatGridParallelWork(float DeltaTime);
    void DrawGridDebug();

    void RefreshWorldBounds();
    void StartGPUSimulation();
    void StopGPUSimulation();
    void PushGPUSettings();
    void StartGPUComputeSimulation();
    void StopGPUComputeSimulation();
    void UpdateGPUComputeVisualizer();
    FBoidsSimParams BuildGPUComputeParams(float DeltaTime);
    void DestroyAllCPUBoids();
    void EnsureCPUBoidCount();

    int32 PrepareFlatGrid();
    FVector ComputeFlatGridVelocity(int32 Slot) const;
    void IntegrateFlatGrid(int32 NumBoids, float DeltaTime);

    TArray<TWeakObjectPtr<ABoid>>Boids;
    TArray<TArray<TWeakObjectPtr<ABoid>>>SpatialPartition;

    FFlatSpatialGrid FlatGrid;
    TArray<FVector> FlatGridPositions;
    TArray<FVector> FlatGridVelocities;
    TArray<ABoid*> FlatGridActors;
    TArray<FBoidGridState> FlatGridSortedStates;
    TArray<FVector> FlatGridNewVelocities;

    FBox CachedWorldBounds = FBox(ForceInit);
    FVector CachedWorldCenter = FVector::ZeroVector;

    // Settings
    float VMin = 0.f;
    float VMax = 0.f;

    float NeighbourDistanceCheck = 0.f;
    float SqrNeighbourDistanceCheck = 0.f;

    TObjectPtr<ABoidsWorld> WorldBoundaries;

    float WorldEdgeBuffer = 0.f;
    float SqrWorldEdgeBuffer = 0.f;

    float SeparationWeight = 1.f;
    float AlignmentWeight = 1.f;
    float CohesionWeight = 1.f;

    int BoidsToSpawn = 50;
    TSubclassOf<ABoid> BoidClassToSpawn = ABoid::StaticClass();

    EBoidsWorkMode WorkMode = EBoidsWorkMode::Sequential;

    bool bShowSpatialPartition = false;

    UPROPERTY(Transient)
    TObjectPtr<UBoidsSettings> CachedSettings;

    UPROPERTY(Transient)
    TObjectPtr<UNiagaraComponent> GPUBoidComponent;

    UPROPERTY(Transient)
    TObjectPtr<UNiagaraSystem> GPUBoidSystem;

    UPROPERTY(Transient)
    TSoftObjectPtr<UNiagaraSystem> GPUBoidSystemAsset;

    int32 GPULastBoidCount = INDEX_NONE;
    FBox GPULastBounds = FBox(ForceInit);
    bool bGPUParamsDirty = false;
    float GPUSpawnStopTime = 0.f;

    // Hand-written RDG compute simulation (separate from the Niagara path).
    TSharedPtr<FBoidsGPUSim> GPUComputeSim;
    TArray<FBoidGPUData> GPUComputeStates;

    UPROPERTY(Transient)
    TObjectPtr<ABoidsGPUVisualizer> GPUComputeVisualizer;

    FVector GPUComputeMeshScale = FVector::OneVector;
    int32 GPUComputeLastBoidCount = INDEX_NONE;
    FBox GPUComputeLastBounds = FBox(ForceInit);
    uint32 GPUComputeFrameIndex = 0;

    void ApplySettings(UBoidsSettings* Settings);
};
