#include "Boid.h"

ABoid::ABoid()
{
    MeshComponent = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("VisualMesh"));
}

void ABoid::Tick(float DeltaTime)
{
    Super::Tick(DeltaTime);
}

void ABoid::BeginPlay()
{
    Super::BeginPlay();
}

