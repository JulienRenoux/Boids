#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Volume.h"

#include "BoidsWorld.generated.h"

UCLASS(MinimalAPI)
class ABoidsWorld : public AVolume
{
    GENERATED_BODY()

public:
    ABoidsWorld();

protected:
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
    TObjectPtr<UStaticMeshComponent> VisualMesh;
};