#include "Boid.h"

ABoid::ABoid()
{
    PrimaryActorTick.bCanEverTick = true;
    MeshComponent = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("VisualMesh"));
}

void ABoid::Tick(float DeltaTime)
{
    Super::Tick(DeltaTime);

    SetActorLocation(GetActorLocation() + GetActorForwardVector() * VMin * DeltaTime);
}

void ABoid::BeginPlay()
{
    Super::BeginPlay();
}

