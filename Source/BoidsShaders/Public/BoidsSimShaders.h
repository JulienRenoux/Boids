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
