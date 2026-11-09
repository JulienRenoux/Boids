#include "Boid.h"
#include "BoidManager.h"
#include "Components/SceneComponent.h"
#include "Engine/World.h"
#include "Math/MathFwd.h"

ABoid::ABoid()
{
    PrimaryActorTick.bCanEverTick = false;

    RootSceneComponent = CreateDefaultSubobject<USceneComponent>(TEXT("RootSceneComponent"));
    SetRootComponent(RootSceneComponent);

    MeshComponent = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("VisualMesh"));
    MeshComponent->SetupAttachment(RootSceneComponent);
}

void ABoid::Tick(float DeltaTime)
{
    Super::Tick(DeltaTime);

    //FVector Velocity = GetVelocity().IsNearlyZero() ? GetActorForwardVector().RotateAngleAxis(FMath::FRandRange(0.f, 360.f), FVector::UpVector)
    //    : GetVelocity();
    //SetActorLocation(GetActorLocation() + Velocity.GetSafeNormal() * VMin * DeltaTime);
    //SetActorTickEnabled(false);
}

void ABoid::BeginPlay()
{
    Super::BeginPlay();

    UBoidManager* BoidManager = UWorld::GetSubsystem<UBoidManager>(GetWorld());
    if(BoidManager)
    {
        BoidManager->AddBoid(this);
    }
}

void ABoid::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
    UBoidManager* BoidManager = UWorld::GetSubsystem<UBoidManager>(GetWorld());
    if(BoidManager)
    {
        BoidManager->RemoveBoid(this);
    }
    Super::EndPlay(EndPlayReason);
}

