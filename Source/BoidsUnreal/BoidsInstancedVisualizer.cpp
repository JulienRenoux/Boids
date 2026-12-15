#include "BoidsInstancedVisualizer.h"

#include "Boid.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"

namespace
{
    const UStaticMeshComponent* FindBoidVisualComponent(const ABoid* BoidCDO)
    {
        if(!BoidCDO)
        {
            return nullptr;
        }

        TArray<UStaticMeshComponent*> MeshComponents;
        BoidCDO->GetComponents(MeshComponents);

        for(UStaticMeshComponent* Component : MeshComponents)
        {
            if(Component && Component->GetFName() == TEXT("VisualMesh") && Component->GetStaticMesh())
            {
                return Component;
            }
        }

        for(UStaticMeshComponent* Component : MeshComponents)
        {
            if(Component && Component->GetStaticMesh())
            {
                return Component;
            }
        }

        if(const UStaticMeshComponent* Fallback = BoidCDO->FindComponentByClass<UStaticMeshComponent>())
        {
            if(Fallback->GetStaticMesh())
            {
                return Fallback;
            }
        }

        return nullptr;
    }
}

ABoidsInstancedVisualizer::ABoidsInstancedVisualizer()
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

FBoidVisualInfo ABoidsInstancedVisualizer::ResolveVisualInfo(UClass* BoidClass)
{
    FBoidVisualInfo Info;
    Info.Mesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cone.Cone"));

    if(BoidClass && BoidClass != ABoid::StaticClass())
    {
        if(const ABoid* BoidCDO = Cast<ABoid>(BoidClass->GetDefaultObject()))
        {
            if(const UStaticMeshComponent* VisualComponent = FindBoidVisualComponent(BoidCDO))
            {
                Info.Mesh = VisualComponent->GetStaticMesh();
                Info.MeshScale = VisualComponent->GetRelativeScale3D();
                Info.MeshOrientation = VisualComponent->GetRelativeTransform().GetRotation();
                Info.Material = VisualComponent->GetMaterial(0);
            }
        }
    }

    return Info;
}

bool ABoidsInstancedVisualizer::InitializeFromWorldStates(
    const FBoidVisualInfo& InVisualInfo,
    const TArray<FVector>& Positions,
    const TArray<FVector>& Velocities)
{
    VisualInfo = InVisualInfo;
    if(!VisualInfo.Mesh)
    {
        return false;
    }

    BuildTransformsFromWorldStates(Positions, Velocities);
    InitializeInstancesInternal(Positions.Num());
    return true;
}

bool ABoidsInstancedVisualizer::InitializeFromGPUStates(
    const FBoidVisualInfo& InVisualInfo,
    const TArray<FBoidGPUData>& States,
    const FVector& WorldCenter)
{
    VisualInfo = InVisualInfo;
    if(!VisualInfo.Mesh)
    {
        return false;
    }

    BuildTransformsFromGPUStates(States, WorldCenter);
    InitializeInstancesInternal(States.Num());
    return true;
}

void ABoidsInstancedVisualizer::UpdateFromWorldStates(
    const TArray<FVector>& Positions,
    const TArray<FVector>& Velocities)
{
    BuildTransformsFromWorldStates(Positions, Velocities);
    ApplyTransforms();
}

void ABoidsInstancedVisualizer::UpdateFromGPUStates(
    const TArray<FBoidGPUData>& States,
    const FVector& WorldCenter)
{
    BuildTransformsFromGPUStates(States, WorldCenter);
    ApplyTransforms();
}

void ABoidsInstancedVisualizer::ClearInstances()
{
    if(Instances)
    {
        Instances->ClearInstances();
    }
    CachedTransforms.Reset();
}

void ABoidsInstancedVisualizer::BuildTransformsFromWorldStates(
    const TArray<FVector>& Positions,
    const TArray<FVector>& Velocities)
{
    const int32 Count = FMath::Min(Positions.Num(), Velocities.Num());
    CachedTransforms.SetNumUninitialized(Count);

    for(int32 Index = 0; Index < Count; ++Index)
    {
        const FVector Direction = Velocities[Index].GetSafeNormal();
        const FQuat Rotation = Direction.IsNearlyZero()
            ? VisualInfo.MeshOrientation
            : FRotationMatrix::MakeFromX(Direction).ToQuat() * VisualInfo.MeshOrientation;

        CachedTransforms[Index] = FTransform(Rotation, Positions[Index], VisualInfo.MeshScale);
    }
}

void ABoidsInstancedVisualizer::BuildTransformsFromGPUStates(
    const TArray<FBoidGPUData>& States,
    const FVector& WorldCenter)
{
    CachedTransforms.SetNumUninitialized(States.Num());

    for(int32 Index = 0; Index < States.Num(); ++Index)
    {
        const FBoidGPUData& State = States[Index];
        const FVector Position = WorldCenter + FVector(
            static_cast<double>(State.Position.X),
            static_cast<double>(State.Position.Y),
            static_cast<double>(State.Position.Z));
        const FVector Velocity(
            static_cast<double>(State.Velocity.X),
            static_cast<double>(State.Velocity.Y),
            static_cast<double>(State.Velocity.Z));

        const FVector Direction = Velocity.GetSafeNormal();
        const FQuat Rotation = Direction.IsNearlyZero()
            ? VisualInfo.MeshOrientation
            : FRotationMatrix::MakeFromX(Direction).ToQuat() * VisualInfo.MeshOrientation;

        CachedTransforms[Index] = FTransform(Rotation, Position, VisualInfo.MeshScale);
    }
}

void ABoidsInstancedVisualizer::InitializeInstancesInternal(int32 Count)
{
    Instances->ClearInstances();

    if(VisualInfo.Mesh)
    {
        Instances->SetStaticMesh(VisualInfo.Mesh);
    }
    if(VisualInfo.Material)
    {
        Instances->SetMaterial(0, VisualInfo.Material);
    }

    if(Count > 0 && CachedTransforms.Num() == Count)
    {
        Instances->AddInstances(CachedTransforms, /*bShouldReturnIndices=*/false, /*bWorldSpace=*/true);
    }
}

void ABoidsInstancedVisualizer::ApplyTransforms()
{
    if(CachedTransforms.Num() == 0)
    {
        return;
    }

    Instances->BatchUpdateInstancesTransforms(
        0,
        CachedTransforms,
        /*bWorldSpace=*/true,
        /*bMarkRenderStateDirty=*/false);
}
