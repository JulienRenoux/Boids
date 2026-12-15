#pragma once

#include "BoidsGPUData.h"
#include "CoreMinimal.h"
#include "GlobalShader.h"
#include "ShaderParameterStruct.h"

/** One thread per boid, brute-force neighbour loop (same math as the CPU modes). */
class BOIDSSHADERS_API FBoidsSimCS : public FGlobalShader
{
public:
    DECLARE_GLOBAL_SHADER(FBoidsSimCS);
    SHADER_USE_PARAMETER_STRUCT(FBoidsSimCS, FGlobalShader);

    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER(uint32, BoidCount)
        SHADER_PARAMETER(uint32, FrameIndex)
        SHADER_PARAMETER(float, DeltaTime)
        SHADER_PARAMETER(FVector3f, Extent)
        SHADER_PARAMETER(float, VMin)
        SHADER_PARAMETER(float, VMax)
        SHADER_PARAMETER(float, SqrNeighbourDistance)
        SHADER_PARAMETER(float, SqrEdgeBuffer)
        SHADER_PARAMETER(float, SeparationWeight)
        SHADER_PARAMETER(float, AlignmentWeight)
        SHADER_PARAMETER(float, CohesionWeight)
        SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<FBoidGPUData>, InBoids)
        SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<FBoidGPUData>, OutBoids)
    END_SHADER_PARAMETER_STRUCT()

    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
    {
        return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
    }
};

class BOIDSSHADERS_API FBoidsGridClearCS : public FGlobalShader
{
public:
    DECLARE_GLOBAL_SHADER(FBoidsGridClearCS);
    SHADER_USE_PARAMETER_STRUCT(FBoidsGridClearCS, FGlobalShader);

    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER(uint32, GridCellCount)
        SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, CellStarts)
        SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, Cursors)
    END_SHADER_PARAMETER_STRUCT()

    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
    {
        return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
    }
};

class BOIDSSHADERS_API FBoidsGridCountCS : public FGlobalShader
{
public:
    DECLARE_GLOBAL_SHADER(FBoidsGridCountCS);
    SHADER_USE_PARAMETER_STRUCT(FBoidsGridCountCS, FGlobalShader);

    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER(uint32, BoidCount)
        SHADER_PARAMETER(uint32, GridSize)
        SHADER_PARAMETER(float, GridCellSize)
        SHADER_PARAMETER(FVector3f, GridMin)
        SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<FBoidGPUData>, InBoids)
        SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, CellStarts)
    END_SHADER_PARAMETER_STRUCT()

    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
    {
        return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
    }
};

class BOIDSSHADERS_API FBoidsGridScanBlocksCS : public FGlobalShader
{
public:
    DECLARE_GLOBAL_SHADER(FBoidsGridScanBlocksCS);
    SHADER_USE_PARAMETER_STRUCT(FBoidsGridScanBlocksCS, FGlobalShader);

    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER(uint32, GridCellCount)
        SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, CellStarts)
        SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, BlockTotals)
    END_SHADER_PARAMETER_STRUCT()

    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
    {
        return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
    }
};

class BOIDSSHADERS_API FBoidsGridScanBlockTotalsCS : public FGlobalShader
{
public:
    DECLARE_GLOBAL_SHADER(FBoidsGridScanBlockTotalsCS);
    SHADER_USE_PARAMETER_STRUCT(FBoidsGridScanBlockTotalsCS, FGlobalShader);

    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER(uint32, GridCellCount)
        SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, BlockTotals)
    END_SHADER_PARAMETER_STRUCT()

    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
    {
        return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
    }
};

class BOIDSSHADERS_API FBoidsGridAddOffsetsCS : public FGlobalShader
{
public:
    DECLARE_GLOBAL_SHADER(FBoidsGridAddOffsetsCS);
    SHADER_USE_PARAMETER_STRUCT(FBoidsGridAddOffsetsCS, FGlobalShader);

    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER(uint32, GridCellCount)
        SHADER_PARAMETER(uint32, BoidCount)
        SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, CellStarts)
        SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint>, BlockTotalsSRV)
    END_SHADER_PARAMETER_STRUCT()

    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
    {
        return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
    }
};

class BOIDSSHADERS_API FBoidsGridScatterCS : public FGlobalShader
{
public:
    DECLARE_GLOBAL_SHADER(FBoidsGridScatterCS);
    SHADER_USE_PARAMETER_STRUCT(FBoidsGridScatterCS, FGlobalShader);

    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER(uint32, BoidCount)
        SHADER_PARAMETER(uint32, GridSize)
        SHADER_PARAMETER(float, GridCellSize)
        SHADER_PARAMETER(FVector3f, GridMin)
        SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<FBoidGPUData>, InBoids)
        SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint>, CellStartsSRV)
        SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, Cursors)
        SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, SortedIndices)
        SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<FBoidGPUData>, SortedBoids)
    END_SHADER_PARAMETER_STRUCT()

    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
    {
        return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
    }
};

class BOIDSSHADERS_API FBoidsGridComputeCS : public FGlobalShader
{
public:
    DECLARE_GLOBAL_SHADER(FBoidsGridComputeCS);
    SHADER_USE_PARAMETER_STRUCT(FBoidsGridComputeCS, FGlobalShader);

    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER(uint32, BoidCount)
        SHADER_PARAMETER(uint32, FrameIndex)
        SHADER_PARAMETER(float, DeltaTime)
        SHADER_PARAMETER(FVector3f, Extent)
        SHADER_PARAMETER(float, VMin)
        SHADER_PARAMETER(float, VMax)
        SHADER_PARAMETER(float, SqrNeighbourDistance)
        SHADER_PARAMETER(float, SqrEdgeBuffer)
        SHADER_PARAMETER(float, SeparationWeight)
        SHADER_PARAMETER(float, AlignmentWeight)
        SHADER_PARAMETER(float, CohesionWeight)
        SHADER_PARAMETER(uint32, GridSize)
        SHADER_PARAMETER(float, GridCellSize)
        SHADER_PARAMETER(FVector3f, GridMin)
        SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<FBoidGPUData>, InBoids)
        SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint>, CellStartsSRV)
        SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint>, SortedIndicesSRV)
        SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<FBoidGPUData>, SortedBoidsSRV)
        SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<FBoidGPUData>, OutBoids)
    END_SHADER_PARAMETER_STRUCT()

    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
    {
        return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
    }
};
