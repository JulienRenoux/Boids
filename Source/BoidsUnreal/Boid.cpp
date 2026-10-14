#include "Boid.h"
#include "BoidManager.h"
#include "Engine/World.h"

ABoid::ABoid()
{
    PrimaryActorTick.bCanEverTick = true;
    MeshComponent = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("VisualMesh"));
}

void ABoid::Tick(float DeltaTime)
{
    Super::Tick(DeltaTime);

    SetActorLocation(GetActorLocation() + GetActorForwardVector() * VMin * DeltaTime);
    SetActorTickEnabled(false);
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

