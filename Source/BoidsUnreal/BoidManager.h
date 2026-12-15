#pragma once

#include "BoidsUnreal/BoidsSettings.h"
#include "BoidsGPUData.h"
#include "BoidsCPUSim.h"
#include "CoreMinimal.h"
#include "Math/MathFwd.h"
#include "Subsystems/WorldSubsystem.h"
#include "Boid.h"
#include "FlatSpatialGrid.h"

#include "BoidManager.generated.h"

class ABoidsInstancedVisualizer;
class ABoidsWorld;
class FBoidsGPUSim;

struct FBoidsRuntimeConfig
{
    float VMin = 0.f;
    float VMax = 0.f;
    float NeighbourDistanceCheck = 0.f;
    float SqrNeighbourDistanceCheck = 0.f;
    float WorldEdgeBuffer = 0.f;
    float SqrWorldEdgeBuffer = 0.f;
    float SeparationWeight = 1.f;
    float AlignmentWeight = 1.f;
    float CohesionWeight = 1.f;
    int32 BoidsToSpawn = 50;
    TSubclassOf<ABoid> BoidClassToSpawn = ABoid::StaticClass();
    EBoidsWorkMode WorkMode = EBoidsWorkMode::Sequential;
    bool bShowSpatialPartition = false;
};

struct FBoidsFrameStats
{
    double CPUBoidsMs = 0.0;
    double GPUBoidMs = 0.0;
    double GPUTotalMs = 0.0;
    double FrameMs = 0.0;
};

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

    /** @deprecated Legacy ABoid actor registration kept for compatibility; simulation uses CPUSimulation arrays. */
    void AddBoid(TObjectPtr<ABoid>);
    /** @deprecated Legacy ABoid actor unregistration kept for compatibility. */
    void RemoveBoid(TObjectPtr<ABoid>);

    const FBoidsFrameStats& GetLastFrameStats() const { return LastFrameStats; }

    bool ApplySimulationConfig(EBoidsWorkMode InMode, int32 InBoidCount);
    bool IsSimulationReady() const;

    FString GetActiveSimulationName() const;
    int32 GetSimulatedBoidCount() const;

    private:


    void DrawGridDebug();

    void RefreshWorldBounds();
    void SyncCPUSimulationParameters();
    void StartGPUComputeSimulation();
    void StopGPUComputeSimulation();
    FBoidsSimParams BuildGPUComputeParams(float DeltaTime);
    void DestroyAllCPUBoids();
    void EnsureCPUBoidCount();


    /** @deprecated Legacy ABoid actor list kept for compatibility; simulation no longer uses ABoid actors. */
    TArray<TWeakObjectPtr<ABoid>>Boids;
    FBoidsCPUSim CPUSimulation;



    FBox CachedWorldBounds = FBox(ForceInit);
    FVector CachedWorldCenter = FVector::ZeroVector;

    // Runtime configuration derived from UBoidsSettings.
    FBoidsRuntimeConfig RuntimeConfig;

    TObjectPtr<ABoidsWorld> WorldBoundaries;

    UPROPERTY(Transient)
    TObjectPtr<UBoidsSettings> CachedSettings;

    // Hand-written RDG compute simulation (GPU mode).
    TSharedPtr<FBoidsGPUSim> GPUComputeSim;
    TArray<FBoidGPUData> GPUComputeStates;

    UPROPERTY(Transient)
    TObjectPtr<ABoidsInstancedVisualizer> Visualizer;
    double GPUComputeLastTimeMs = 0.0;
    int32 GPUComputeLastBoidCount = INDEX_NONE;
    FBox GPUComputeLastBounds = FBox(ForceInit);
    uint32 GPUComputeFrameIndex = 0;

    FBoidsFrameStats LastFrameStats;
    double LastFrameStatsTimeSeconds = 0.0;

    void ApplySettings(UBoidsSettings* Settings);
};
