#pragma once

#include "CoreMinimal.h"
#include "Math/Vector.h"
#include "Math/Vector4.h"

/**
 * Mirror of the struct declared in Shaders/BoidsGrid.usf.
 * Positions are stored relative to the world-boundary center to keep the
 * float32 shader math precise, and the struct is padded to 32 bytes so the
 * structured-buffer stride matches the HLSL layout exactly.
 */
struct alignas(16) FBoidGPUData
{
    FVector4f Position = FVector4f(0.f, 0.f, 0.f, 1.f);
    FVector4f Velocity = FVector4f(0.f, 0.f, 0.f, 0.f);
};

static_assert(sizeof(FBoidGPUData) == 32, "FBoidGPUData must match the HLSL struct layout");

/** Everything the compute shader needs for one step. */
struct FBoidsSimParams
{
    FVector3f Extent = FVector3f::ZeroVector;
    float VMin = 0.f;
    float VMax = 0.f;
    float SqrNeighbourDistance = 0.f;
    float SqrEdgeBuffer = 0.f;
    float SeparationWeight = 1.f;
    float AlignmentWeight = 1.f;
    float CohesionWeight = 1.f;
    float DeltaTime = 0.f;
    uint32 BoidCount = 0;
    uint32 FrameIndex = 0;
    FVector3f GridMin = FVector3f::ZeroVector;
    float GridCellSize = 1.f;
    uint32 GridSize = 1;
    uint32 GridCellCount = 0;
};
