#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "BoidsGPUData.h"

#include "BoidsInstancedVisualizer.generated.h"

class UInstancedStaticMeshComponent;
class UMaterialInterface;
class UStaticMesh;

struct FBoidVisualInfo
{
    UStaticMesh* Mesh = nullptr;
    UMaterialInterface* Material = nullptr;
    FVector MeshScale = FVector::OneVector;
    FQuat MeshOrientation = FQuat::Identity;
};

/** Draws all boids through one instanced static mesh, for both CPU and GPU modes. */
UCLASS(MinimalAPI)
class ABoidsInstancedVisualizer : public AActor
{
    GENERATED_BODY()

public:
    ABoidsInstancedVisualizer();

    static FBoidVisualInfo ResolveVisualInfo(UClass* BoidClass);

    bool InitializeFromWorldStates(
        const FBoidVisualInfo& InVisualInfo,
        const TArray<FVector>& Positions,
        const TArray<FVector>& Velocities);
    bool InitializeFromGPUStates(
        const FBoidVisualInfo& InVisualInfo,
        const TArray<FBoidGPUData>& States,
        const FVector& WorldCenter);

    void UpdateFromWorldStates(
        const TArray<FVector>& Positions,
        const TArray<FVector>& Velocities);
    void UpdateFromGPUStates(
        const TArray<FBoidGPUData>& States,
        const FVector& WorldCenter);

    void ClearInstances();

    const FBoidVisualInfo& GetVisualInfo() const { return VisualInfo; }

private:
    void BuildTransformsFromWorldStates(
        const TArray<FVector>& Positions,
        const TArray<FVector>& Velocities);
    void BuildTransformsFromGPUStates(
        const TArray<FBoidGPUData>& States,
        const FVector& WorldCenter);
    void InitializeInstancesInternal(int32 Count);
    void ApplyTransforms();

    UPROPERTY(VisibleAnywhere)
    TObjectPtr<UInstancedStaticMeshComponent> Instances;

    FBoidVisualInfo VisualInfo;
    TArray<FTransform> CachedTransforms;
};
