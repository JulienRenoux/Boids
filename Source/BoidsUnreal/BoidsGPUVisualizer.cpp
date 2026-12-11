#include "BoidsGPUVisualizer.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SceneComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"

ABoidsGPUVisualizer::ABoidsGPUVisualizer()
{
    PrimaryActorTick.bCanEverTick = false;

    USceneComponent* Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
    SetRootComponent(Root);

    Instances = CreateDefaultSubobject<UInstancedStaticMeshComponent>(TEXT("Instances"));
    Instances->SetupAttachment(Root);
    Instances->SetMobility(EComponentMobility::Movable);
    Instances->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Instances->SetCanEverAffectNavigation(false);
    Instances->SetCastShadow(false);
}

void ABoidsGPUVisualizer::InitializeInstances(
    UStaticMesh* Mesh,
    UMaterialInterface* Material,
    int32 Count,
    const TArray<FTransform>& InitialTransforms)
{
    Instances->ClearInstances();

    if (Mesh)
    {
        Instances->SetStaticMesh(Mesh);
    }
    if (Material)
    {
        Instances->SetMaterial(0, Material);
    }

    if (Count > 0 && InitialTransforms.Num() == Count)
    {
        Instances->AddInstances(InitialTransforms, /*bShouldReturnIndices=*/false, /*bWorldSpace=*/true);
    }
}

void ABoidsGPUVisualizer::UpdateInstances(const TArray<FTransform>& Transforms)
{
    if (Transforms.Num() == 0)
    {
        return;
    }

    Instances->BatchUpdateInstancesTransforms(
        0,
        Transforms,
        /*bWorldSpace=*/true,
        /*bMarkRenderStateDirty=*/false);
}
