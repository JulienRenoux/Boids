#include "BoidsWorld.h"
#include "Components/BrushComponent.h"

ABoidsWorld::ABoidsWorld()
{
    VisualMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("VisualMesh"));
    VisualMesh->SetupAttachment(GetBrushComponent());
    VisualMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
}