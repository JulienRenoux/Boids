#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"

#include "BoidsBenchmarkSubsystem.generated.h"

class UBoidManager;

UCLASS()
class UBoidsBenchmarkSubsystem : public UTickableWorldSubsystem
{
    GENERATED_BODY()

public:
    void OnWorldBeginPlay(UWorld& InWorld) override;
    void Tick(float DeltaTime) override;
    bool IsTickable() const override { return bBenchmarkActive || bBenchmarkComplete; }
    TStatId GetStatId() const override;

private:
    struct FBenchmarkCase
    {
        int32 ModeIndex = 0;
        int32 BoidCount = 0;
        FString ModeName;
    };

    void BeginNextBenchmarkCase();
    void TickBenchmark();

    bool bBenchmarkActive = false;
    bool bBenchmarkComplete = false;
    bool bBenchmarkMeasuring = false;
    int32 BenchmarkCaseIndex = -1;
    int32 BenchmarkWarmupFrames = 0;
    int32 BenchmarkSampleFrames = 0;
    int32 BenchmarkWarmupFrameTarget = 5;
    int32 BenchmarkMinSampleFrames = 60;
    double BenchmarkCaseStartTime = 0.0;
    double BenchmarkSampleStartTime = 0.0;
    double BenchmarkWarmupSeconds = 0.15;
    double BenchmarkMinSampleSeconds = 3.0;
    double BenchmarkMaxSampleSeconds = 7.5;
    double BenchmarkSumCPUBoidsMs = 0.0;
    double BenchmarkSumGPUBoidMs = 0.0;
    double BenchmarkSumGPUTotalMs = 0.0;
    double BenchmarkSumFrameMs = 0.0;
    TArray<FBenchmarkCase> BenchmarkCases;
    TArray<FString> BenchmarkCsvRows;
    FString BenchmarkOutputPath;
    TWeakObjectPtr<UBoidManager> BoidManager;
};
