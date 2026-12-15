#include "BoidsBenchmarkSubsystem.h"

#include "BoidManager.h"
#include "BoidsSettings.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Stats/Stats.h"

void UBoidsBenchmarkSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
    Super::OnWorldBeginPlay(InWorld);

    if(!FParse::Param(FCommandLine::Get(), TEXT("BoidsBenchmark")))
    {
        return;
    }

    BoidManager = InWorld.GetSubsystem<UBoidManager>();
    if(!BoidManager.IsValid())
    {
        UE_LOG(LogTemp, Warning, TEXT("BoidsBenchmark: UBoidManager subsystem is not available."));
        return;
    }

    BenchmarkOutputPath = FPaths::Combine(FPaths::ProjectDir(), TEXT("PERF_DATA.csv"));
    FParse::Value(FCommandLine::Get(), TEXT("BoidsBenchmarkOutput="), BenchmarkOutputPath);
    BenchmarkOutputPath = FPaths::ConvertRelativePathToFull(BenchmarkOutputPath);
    const FString OutputDirectory = FPaths::GetPath(BenchmarkOutputPath);
    if(!OutputDirectory.IsEmpty())
    {
        IFileManager::Get().MakeDirectory(*OutputDirectory, true);
    }

    if(IConsoleVariable* MaxFPS = IConsoleManager::Get().FindConsoleVariable(TEXT("t.MaxFPS")))
    {
        MaxFPS->Set(0, ECVF_SetByConsole);
    }
    if(IConsoleVariable* VSync = IConsoleManager::Get().FindConsoleVariable(TEXT("r.VSync")))
    {
        VSync->Set(0, ECVF_SetByConsole);
    }

    const int32 AllCounts[] = {500, 1000, 2000, 5000, 10000};
    const int32 MidCounts[] = {15000, 20000};
    const int32 FastCounts[] = {15000, 20000, 30000, 40000, 50000};
    const TCHAR* ModeNames[] = {
        TEXT("Sequential"),
        TEXT("Parallel"),
        TEXT("ParallelFlat"),
        TEXT("SpatialParition"),
        TEXT("FlatGrid"),
        TEXT("FlatGridParallel"),
        TEXT("GPUCompute")
    };

    BenchmarkCases.Reset();
    const int32 NumModes = static_cast<int32>(sizeof(ModeNames) / sizeof(ModeNames[0]));
    for(int32 ModeIndex = 0; ModeIndex < NumModes; ++ModeIndex)
    {
        for(int32 Count : AllCounts)
        {
            FBenchmarkCase& Case = BenchmarkCases.AddDefaulted_GetRef();
            Case.ModeIndex = ModeIndex;
            Case.BoidCount = Count;
            Case.ModeName = ModeNames[ModeIndex];
        }
        if(ModeIndex >= static_cast<int32>(EBoidsWorkMode::SpatialParition))
        {
            for(int32 Count : FastCounts)
            {
                FBenchmarkCase& Case = BenchmarkCases.AddDefaulted_GetRef();
                Case.ModeIndex = ModeIndex;
                Case.BoidCount = Count;
                Case.ModeName = ModeNames[ModeIndex];
            }
        }
        else if(ModeIndex == static_cast<int32>(EBoidsWorkMode::Parallel)
            || ModeIndex == static_cast<int32>(EBoidsWorkMode::ParallelFlat))
        {
            for(int32 Count : MidCounts)
            {
                FBenchmarkCase& Case = BenchmarkCases.AddDefaulted_GetRef();
                Case.ModeIndex = ModeIndex;
                Case.BoidCount = Count;
                Case.ModeName = ModeNames[ModeIndex];
            }
        }
    }

    BenchmarkCsvRows.Reset();
    BenchmarkCsvRows.Add(TEXT("ModeIndex,Mode,Boids,CPUBoidsMs,GPUBoidMs,GPUTotalMs,FrameMs,FPS,Frames"));
    BenchmarkCaseIndex = -1;
    bBenchmarkActive = true;
    bBenchmarkComplete = false;
    bBenchmarkMeasuring = false;

    UE_LOG(LogTemp, Display, TEXT("BoidsSettings: benchmark starting with %d cases, output '%s'."),
        BenchmarkCases.Num(), *BenchmarkOutputPath);
}

void UBoidsBenchmarkSubsystem::Tick(float DeltaTime)
{
    Super::Tick(DeltaTime);

    if(!bBenchmarkActive && !bBenchmarkComplete)
    {
        return;
    }

    if(!BoidManager.IsValid())
    {
        if(UWorld* World = GetWorld())
        {
            BoidManager = World->GetSubsystem<UBoidManager>();
        }
        if(!BoidManager.IsValid())
        {
            return;
        }
    }

    if(BenchmarkCaseIndex < 0)
    {
        BeginNextBenchmarkCase();
        return;
    }

    TickBenchmark();
}

TStatId UBoidsBenchmarkSubsystem::GetStatId() const
{
    RETURN_QUICK_DECLARE_CYCLE_STAT(UBoidsBenchmarkSubsystem, STATGROUP_Tickables);
}

void UBoidsBenchmarkSubsystem::BeginNextBenchmarkCase()
{
    if(!bBenchmarkActive)
    {
        return;
    }

    UBoidManager* Manager = BoidManager.Get();
    if(!Manager)
    {
        bBenchmarkActive = false;
        return;
    }

    ++BenchmarkCaseIndex;
    if(!BenchmarkCases.IsValidIndex(BenchmarkCaseIndex))
    {
        bBenchmarkActive = false;
        bBenchmarkComplete = true;

        FString Output;
        for(const FString& Row : BenchmarkCsvRows)
        {
            Output += Row;
            Output += TEXT("\n");
        }
        const bool bSaved = FFileHelper::SaveStringToFile(
            Output, *BenchmarkOutputPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
        if(bSaved)
        {
            UE_LOG(LogTemp, Display, TEXT("BoidsSettings: benchmark complete, wrote %d rows to '%s'."),
                BenchmarkCsvRows.Num() - 1, *BenchmarkOutputPath);
        }
        else
        {
            UE_LOG(LogTemp, Warning, TEXT("BoidsSettings: benchmark failed to write '%s'."), *BenchmarkOutputPath);
        }
        return;
    }

    const FBenchmarkCase& Case = BenchmarkCases[BenchmarkCaseIndex];
    if(!Manager->ApplySimulationConfig(static_cast<EBoidsWorkMode>(Case.ModeIndex), Case.BoidCount))
    {
        UE_LOG(LogTemp, Warning,
            TEXT("BoidsBenchmark: failed to apply case %d/%d mode %d (%s), boids %d."),
            BenchmarkCaseIndex + 1, BenchmarkCases.Num(), Case.ModeIndex, *Case.ModeName, Case.BoidCount);
    }

    bBenchmarkMeasuring = false;
    BenchmarkWarmupFrames = 0;
    BenchmarkSampleFrames = 0;
    BenchmarkCaseStartTime = FPlatformTime::Seconds();
    BenchmarkSumCPUBoidsMs = 0.0;
    BenchmarkSumGPUBoidMs = 0.0;
    BenchmarkSumGPUTotalMs = 0.0;
    BenchmarkSumFrameMs = 0.0;

    UE_LOG(LogTemp, Display, TEXT("BoidsSettings: benchmark case %d/%d mode %d (%s), boids %d."),
        BenchmarkCaseIndex + 1, BenchmarkCases.Num(), Case.ModeIndex, *Case.ModeName, Case.BoidCount);
}

void UBoidsBenchmarkSubsystem::TickBenchmark()
{
    if(bBenchmarkComplete)
    {
        bBenchmarkComplete = false;
        UE_LOG(LogTemp, Display, TEXT("BoidsSettings: benchmark exiting."));
        FPlatformMisc::RequestExit(false);
        return;
    }

    if(!bBenchmarkActive || !BenchmarkCases.IsValidIndex(BenchmarkCaseIndex))
    {
        return;
    }

    UBoidManager* Manager = BoidManager.Get();
    if(!Manager)
    {
        return;
    }

    const FBoidsFrameStats& Stats = Manager->GetLastFrameStats();
    const double Now = FPlatformTime::Seconds();

    if(!bBenchmarkMeasuring)
    {
        ++BenchmarkWarmupFrames;
        if(BenchmarkWarmupFrames < 5 || (Now - BenchmarkCaseStartTime) < 0.15)
        {
            return;
        }

        bBenchmarkMeasuring = true;
        BenchmarkSampleFrames = 0;
        BenchmarkSampleStartTime = Now;
        BenchmarkSumCPUBoidsMs = 0.0;
        BenchmarkSumGPUBoidMs = 0.0;
        BenchmarkSumGPUTotalMs = 0.0;
        BenchmarkSumFrameMs = 0.0;
        return;
    }

    ++BenchmarkSampleFrames;
    BenchmarkSumCPUBoidsMs += Stats.CPUBoidsMs;
    BenchmarkSumGPUBoidMs += Stats.GPUBoidMs;
    BenchmarkSumGPUTotalMs += Stats.GPUTotalMs;
    BenchmarkSumFrameMs += Stats.FrameMs;

    const double Elapsed = Now - BenchmarkSampleStartTime;
    if((BenchmarkSampleFrames >= 60 && Elapsed >= 3.0) || Elapsed >= 7.5)
    {
        const FBenchmarkCase& Case = BenchmarkCases[BenchmarkCaseIndex];
        const double InvSamples = 1.0 / static_cast<double>(FMath::Max(1, BenchmarkSampleFrames));
        const double AvgCPUBoidsMs = BenchmarkSumCPUBoidsMs * InvSamples;
        const double AvgGPUBoidMs = BenchmarkSumGPUBoidMs * InvSamples;
        const double AvgGPUTotalMs = BenchmarkSumGPUTotalMs * InvSamples;
        const double AvgFrameMs = BenchmarkSumFrameMs * InvSamples;
        const double FPS = AvgFrameMs > 0.0 ? 1000.0 / AvgFrameMs : 0.0;

        const FString Row = FString::Printf(
            TEXT("%d,%s,%d,%.4f,%.4f,%.4f,%.4f,%.2f,%d"),
            Case.ModeIndex, *Case.ModeName, Case.BoidCount,
            AvgCPUBoidsMs, AvgGPUBoidMs, AvgGPUTotalMs, AvgFrameMs, FPS, BenchmarkSampleFrames);
        BenchmarkCsvRows.Add(Row);
        UE_LOG(LogTemp, Display, TEXT("BOIDS_PERF,%s"), *Row);

        BeginNextBenchmarkCase();
    }
}
