#include "BoidsBenchmarkSubsystem.h"

#include "BoidManager.h"
#include "BoidsSettings.h"
#include "CoreGlobals.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Stats/Stats.h"

namespace
{
    const TCHAR* const BoidsBenchmarkSection = TEXT("BoidsBenchmark");

    const TCHAR* const ModeNames[] = {
        TEXT("Sequential"),
        TEXT("Parallel"),
        TEXT("ParallelFlat"),
        TEXT("SpatialParition"),
        TEXT("FlatGrid"),
        TEXT("FlatGridParallel"),
        TEXT("GPUCompute")
    };

    bool ParseNonNegativeInt(const FString& Text, int32& OutValue)
    {
        const FString Trimmed = Text.TrimStartAndEnd();
        if(Trimmed.IsEmpty() || !Trimmed.IsNumeric())
        {
            return false;
        }

        const int32 Value = FCString::Atoi(*Trimmed);
        if(Value < 0)
        {
            return false;
        }

        OutValue = Value;
        return true;
    }

    bool ParseNonNegativeDouble(const FString& Text, double& OutValue)
    {
        const FString Trimmed = Text.TrimStartAndEnd();
        if(Trimmed.IsEmpty() || !Trimmed.IsNumeric())
        {
            return false;
        }

        const double Value = FCString::Atod(*Trimmed);
        if(Value < 0.0 || !FMath::IsFinite(Value))
        {
            return false;
        }

        OutValue = Value;
        return true;
    }

    bool ParseCountList(const FString& Value, TArray<int32>& OutCounts)
    {
        TArray<FString> Parts;
        Value.ParseIntoArray(Parts, TEXT(","), true);

        TArray<int32> Counts;
        for(FString Part : Parts)
        {
            Part.TrimStartAndEndInline();
            if(Part.IsEmpty())
            {
                continue;
            }

            int32 Count = 0;
            if(!ParseNonNegativeInt(Part, Count) || Count <= 0)
            {
                return false;
            }
            Counts.Add(Count);
        }

        if(Counts.Num() == 0)
        {
            return false;
        }

        OutCounts = MoveTemp(Counts);
        return true;
    }

    void AddDefaultCountsForMode(int32 ModeIndex, TArray<int32>& OutCounts)
    {
        static const int32 AllCounts[] = {500, 1000, 2000, 5000, 10000};
        static const int32 MidCounts[] = {15000, 20000};
        static const int32 FastCounts[] = {15000, 20000, 30000, 40000, 50000};

        OutCounts.Reset();
        for(int32 Count : AllCounts)
        {
            OutCounts.Add(Count);
        }

        if(ModeIndex >= static_cast<int32>(EBoidsWorkMode::SpatialParition))
        {
            for(int32 Count : FastCounts)
            {
                OutCounts.Add(Count);
            }
        }
        else if(ModeIndex == static_cast<int32>(EBoidsWorkMode::Parallel)
            || ModeIndex == static_cast<int32>(EBoidsWorkMode::ParallelFlat))
        {
            for(int32 Count : MidCounts)
            {
                OutCounts.Add(Count);
            }
        }
    }

    void LoadIniValues(TMap<FString, FString>& OutValues, FString& OutSource)
    {
        OutValues.Reset();

        FString OverridePath;
        if(FParse::Value(FCommandLine::Get(), TEXT("BoidsBenchmarkConfig="), OverridePath) && !OverridePath.IsEmpty())
        {
            OverridePath = FPaths::ConvertRelativePathToFull(OverridePath);
            TArray<FString> Lines;
            if(FFileHelper::LoadFileToStringArray(Lines, *OverridePath))
            {
                bool bInSection = false;
                for(FString Line : Lines)
                {
                    Line.TrimStartAndEndInline();
                    if(Line.IsEmpty() || Line.StartsWith(TEXT(";")) || Line.StartsWith(TEXT("#")))
                    {
                        continue;
                    }

                    if(Line.StartsWith(TEXT("[")) && Line.EndsWith(TEXT("]")))
                    {
                        bInSection = Line.Mid(1, Line.Len() - 2).TrimStartAndEnd().Equals(
                            BoidsBenchmarkSection, ESearchCase::IgnoreCase);
                        continue;
                    }

                    if(!bInSection)
                    {
                        continue;
                    }

                    FString Key;
                    FString Value;
                    if(Line.Split(TEXT("="), &Key, &Value))
                    {
                        Key.TrimStartAndEndInline();
                        Value.TrimStartAndEndInline();
                        OutValues.Add(Key.ToLower(), Value);
                    }
                }

                OutSource = OverridePath;
                return;
            }

            UE_LOG(LogTemp, Warning,
                TEXT("BoidsSettings: could not read benchmark config '%s'; falling back to DefaultGame.ini."),
                *OverridePath);
        }

        static const TCHAR* Keys[] = {
            TEXT("WarmupFrames"),
            TEXT("WarmupSeconds"),
            TEXT("MinSampleFrames"),
            TEXT("MinSampleSeconds"),
            TEXT("MaxSampleSeconds"),
            TEXT("Mode0"),
            TEXT("Mode1"),
            TEXT("Mode2"),
            TEXT("Mode3"),
            TEXT("Mode4"),
            TEXT("Mode5"),
            TEXT("Mode6")
        };

        for(const TCHAR* Key : Keys)
        {
            FString Value;
            if(GConfig && GConfig->GetString(BoidsBenchmarkSection, Key, Value, GGameIni))
            {
                OutValues.Add(FString(Key).ToLower(), Value);
            }
        }

        OutSource = TEXT("DefaultGame.ini [BoidsBenchmark]");
    }
}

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
        UE_LOG(LogTemp, Warning, TEXT("BoidsSettings: benchmark requested but UBoidManager is unavailable."));
        return;
    }

    BenchmarkOutputPath = FPaths::Combine(FPaths::ProjectDir(), TEXT("benchmark_data.csv"));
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

    TMap<FString, FString> IniValues;
    FString IniSource;
    LoadIniValues(IniValues, IniSource);

    auto ReadIntValue = [&IniValues](const TCHAR* Key, int32 DefaultValue, int32 MinValue)
    {
        const FString* Raw = IniValues.Find(FString(Key).ToLower());
        if(!Raw)
        {
            return DefaultValue;
        }

        int32 Parsed = 0;
        if(ParseNonNegativeInt(*Raw, Parsed) && Parsed >= MinValue)
        {
            return Parsed;
        }

        UE_LOG(LogTemp, Warning,
            TEXT("BoidsSettings: invalid benchmark config value for %s ('%s'); using default %d."),
            Key, **Raw, DefaultValue);
        return DefaultValue;
    };

    auto ReadDoubleValue = [&IniValues](const TCHAR* Key, double DefaultValue, double MinValue)
    {
        const FString* Raw = IniValues.Find(FString(Key).ToLower());
        if(!Raw)
        {
            return DefaultValue;
        }

        double Parsed = 0.0;
        if(ParseNonNegativeDouble(*Raw, Parsed) && Parsed >= MinValue)
        {
            return Parsed;
        }

        UE_LOG(LogTemp, Warning,
            TEXT("BoidsSettings: invalid benchmark config value for %s ('%s'); using default %.3f."),
            Key, **Raw, DefaultValue);
        return DefaultValue;
    };

    BenchmarkWarmupFrameTarget = ReadIntValue(TEXT("WarmupFrames"), 5, 0);
    BenchmarkWarmupSeconds = ReadDoubleValue(TEXT("WarmupSeconds"), 0.15, 0.0);
    BenchmarkMinSampleFrames = ReadIntValue(TEXT("MinSampleFrames"), 60, 1);
    BenchmarkMinSampleSeconds = ReadDoubleValue(TEXT("MinSampleSeconds"), 3.0, 0.0);
    BenchmarkMaxSampleSeconds = ReadDoubleValue(TEXT("MaxSampleSeconds"), 7.5, BenchmarkMinSampleSeconds);

    BenchmarkCases.Reset();
    for(int32 ModeIndex = 0; ModeIndex < static_cast<int32>(UE_ARRAY_COUNT(ModeNames)); ++ModeIndex)
    {
        TArray<int32> Counts;
        AddDefaultCountsForMode(ModeIndex, Counts);

        const FString Key = FString::Printf(TEXT("Mode%d"), ModeIndex);
        const FString* Raw = IniValues.Find(Key.ToLower());
        if(Raw)
        {
            TArray<int32> ParsedCounts;
            if(ParseCountList(*Raw, ParsedCounts))
            {
                Counts = MoveTemp(ParsedCounts);
            }
            else
            {
                UE_LOG(LogTemp, Warning,
                    TEXT("BoidsSettings: invalid benchmark counts for %s ('%s'); using default counts."),
                    *Key, **Raw);
            }
        }

        for(int32 Count : Counts)
        {
            FBenchmarkCase& Case = BenchmarkCases.AddDefaulted_GetRef();
            Case.ModeIndex = ModeIndex;
            Case.BoidCount = Count;
            Case.ModeName = ModeNames[ModeIndex];
        }
    }

    BenchmarkCsvRows.Reset();
    BenchmarkCsvRows.Add(TEXT("ModeIndex,Mode,Boids,CPUBoidsMs,GPUBoidMs,GPUTotalMs,FrameMs,FPS,Frames"));

    BenchmarkCaseIndex = -1;
    bBenchmarkMeasuring = false;
    BenchmarkWarmupFrames = 0;
    BenchmarkSampleFrames = 0;
    bBenchmarkActive = true;
    bBenchmarkComplete = false;

    UE_LOG(LogTemp, Display,
        TEXT("BoidsSettings: benchmark starting with %d cases (config: %s), output '%s'."),
        BenchmarkCases.Num(), *IniSource, *BenchmarkOutputPath);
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
        BoidManager = GetWorld() ? GetWorld()->GetSubsystem<UBoidManager>() : nullptr;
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

        if(FFileHelper::SaveStringToFile(Output, *BenchmarkOutputPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
        {
            UE_LOG(LogTemp, Display,
                TEXT("BoidsSettings: benchmark complete, wrote %d rows to '%s'."),
                BenchmarkCsvRows.Num() - 1, *BenchmarkOutputPath);
        }
        else
        {
            UE_LOG(LogTemp, Error,
                TEXT("BoidsSettings: benchmark failed to write '%s'."),
                *BenchmarkOutputPath);
        }
        return;
    }

    const FBenchmarkCase& Case = BenchmarkCases[BenchmarkCaseIndex];
    if(!Manager->ApplySimulationConfig(static_cast<EBoidsWorkMode>(Case.ModeIndex), Case.BoidCount))
    {
        UE_LOG(LogTemp, Warning,
            TEXT("BoidsSettings: benchmark could not configure mode %d (%s) with %d boids."),
            Case.ModeIndex, *Case.ModeName, Case.BoidCount);
    }

    bBenchmarkMeasuring = false;
    BenchmarkWarmupFrames = 0;
    BenchmarkSampleFrames = 0;
    BenchmarkCaseStartTime = FPlatformTime::Seconds();
    BenchmarkSampleStartTime = 0.0;
    BenchmarkSumCPUBoidsMs = 0.0;
    BenchmarkSumGPUBoidMs = 0.0;
    BenchmarkSumGPUTotalMs = 0.0;
    BenchmarkSumFrameMs = 0.0;

    UE_LOG(LogTemp, Display,
        TEXT("BoidsSettings: benchmark case %d/%d mode %d (%s) boids %d."),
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

    const FBoidsFrameStats Stats = Manager->GetLastFrameStats();
    const double Now = FPlatformTime::Seconds();

    if(!bBenchmarkMeasuring)
    {
        ++BenchmarkWarmupFrames;
        if(BenchmarkWarmupFrames < BenchmarkWarmupFrameTarget
            || (Now - BenchmarkCaseStartTime) < BenchmarkWarmupSeconds)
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
    if((BenchmarkSampleFrames >= BenchmarkMinSampleFrames && Elapsed >= BenchmarkMinSampleSeconds)
        || Elapsed >= BenchmarkMaxSampleSeconds)
    {
        const FBenchmarkCase& Case = BenchmarkCases[BenchmarkCaseIndex];
        const double InvSampleCount = 1.0 / FMath::Max(1, BenchmarkSampleFrames);
        const double AvgCPUBoidsMs = BenchmarkSumCPUBoidsMs * InvSampleCount;
        const double AvgGPUBoidMs = BenchmarkSumGPUBoidMs * InvSampleCount;
        const double AvgGPUTotalMs = BenchmarkSumGPUTotalMs * InvSampleCount;
        const double AvgFrameMs = BenchmarkSumFrameMs * InvSampleCount;
        const double FPS = AvgFrameMs > 0.0 ? 1000.0 / AvgFrameMs : 0.0;

        const FString Row = FString::Printf(
            TEXT("%d,%s,%d,%.4f,%.4f,%.4f,%.4f,%.2f,%d"),
            Case.ModeIndex,
            *Case.ModeName,
            Case.BoidCount,
            AvgCPUBoidsMs,
            AvgGPUBoidMs,
            AvgGPUTotalMs,
            AvgFrameMs,
            FPS,
            BenchmarkSampleFrames);
        BenchmarkCsvRows.Add(Row);
        UE_LOG(LogTemp, Display, TEXT("BOIDS_BENCHMARK,%s"), *Row);

        BeginNextBenchmarkCase();
    }
}
