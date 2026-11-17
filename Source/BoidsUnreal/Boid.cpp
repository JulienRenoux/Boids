#include "Boid.h"
#include "BoidManager.h"
#include "Components/SceneComponent.h"
#include "Engine/World.h"
#include "Math/MathFwd.h"

ABoid::ABoid()
{
    RootSceneComponent = CreateDefaultSubobject<USceneComponent>(TEXT("RootSceneComponent"));
    SetRootComponent(RootSceneComponent);

    MeshComponent = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("VisualMesh"));
    MeshComponent->SetupAttachment(RootSceneComponent);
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

