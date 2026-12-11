#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"

#include "BoidsGPUVisualizer.generated.h"

class UInstancedStaticMeshComponent;
class UMaterialInterface;
class UStaticMesh;

/** Draws the GPU-simulated boids through a single instanced static mesh. */
UCLASS(MinimalAPI)
class ABoidsGPUVisualizer : public AActor
{
    GENERATED_BODY()

public:
    ABoidsGPUVisualizer();

    void InitializeInstances(
        UStaticMesh* Mesh,
        UMaterialInterface* Material,
        int32 Count,
        const TArray<FTransform>& InitialTransforms);

    void UpdateInstances(const TArray<FTransform>& Transforms);

private:
    UPROPERTY(VisibleAnywhere)
    TObjectPtr<UInstancedStaticMeshComponent> Instances;
};
