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
    virtual void OnWorldBeginPlay(UWorld& InWorld) override;
    virtual void Tick(float DeltaTime) override;
    virtual bool IsTickable() const override { return bBenchmarkActive || bBenchmarkComplete; }
    virtual TStatId GetStatId() const override;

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
    double BenchmarkCaseStartTime = 0.0;
    double BenchmarkSampleStartTime = 0.0;
    double BenchmarkSumCPUBoidsMs = 0.0;
    double BenchmarkSumGPUBoidMs = 0.0;
    double BenchmarkSumGPUTotalMs = 0.0;
    double BenchmarkSumFrameMs = 0.0;
    TArray<FBenchmarkCase> BenchmarkCases;
    TArray<FString> BenchmarkCsvRows;
    FString BenchmarkOutputPath;
    TWeakObjectPtr<UBoidManager> BoidManager;
};
