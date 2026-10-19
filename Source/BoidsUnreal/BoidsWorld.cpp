#include "BoidsWorld.h"
#include "Components/BrushComponent.h"

ABoidsWorld::ABoidsWorld()
{
    VisualMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("VisualMesh"));
    VisualMesh->SetupAttachment(GetBrushComponent());
    VisualMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);

    static ConstructorHelpers::FObjectFinder<UStaticMesh> DefaultCube(TEXT("/Engine/BasicShapes/Cube.Cube"));
    if (DefaultCube.Succeeded())
    {
        CustomMesh = DefaultCube.Object;
    }
}

void ABoidsWorld::OnConstruction(const FTransform& Transform)
{
    Super::OnConstruction(Transform);

    if (VisualMesh)
    {
        VisualMesh->SetStaticMesh(CustomMesh);
        VisualMesh->SetHiddenInGame(!bVisibleInGame);

        if (CustomMaterial)
        {
            VisualMesh->SetMaterial(0, CustomMaterial);
        }
    }
}