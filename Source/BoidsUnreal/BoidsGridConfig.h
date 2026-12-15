#pragma once

#include "CoreMinimal.h"
#include "Math/Box.h"
#include "Math/Vector.h"

struct FBoidsGridConfig
{
    FVector BoundsMin = FVector::ZeroVector;
    float CellSize = 1.f;
    int32 GridSize = 1;
    int32 CellCount = 0;

    static constexpr int32 MaxGridSize = 128;

    static FBoidsGridConfig FromBounds(const FBox& Bounds, float InCellSize)
    {
        FBoidsGridConfig Config;
        Config.BoundsMin = Bounds.Min;
        float NewCellSize = FMath::Max(InCellSize, 1.f);
        const float SpanX = Bounds.Max.X - Bounds.Min.X;
        const float SpanY = Bounds.Max.Y - Bounds.Min.Y;
        const float SpanZ = Bounds.Max.Z - Bounds.Min.Z;
        const float Span = FMath::Max3(SpanX, SpanY, SpanZ);
        int32 NewGridSize = FMath::Max(1, FMath::CeilToInt32(Span / NewCellSize));
        if(NewGridSize > MaxGridSize)
        {
            NewGridSize = MaxGridSize;
            NewCellSize = FMath::Max(NewCellSize, Span / static_cast<float>(MaxGridSize));
        }

        Config.CellSize = NewCellSize;
        Config.GridSize = NewGridSize;
        Config.CellCount = NewGridSize * NewGridSize * NewGridSize;
        return Config;
    }
};
