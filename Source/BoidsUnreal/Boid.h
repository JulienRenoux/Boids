#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"

#include "Boid.generated.h"

UCLASS(Blueprintable)
class ABoid : public AActor
{
    GENERATED_BODY()

    public:
    
    ABoid();

    void Tick(float DeltaTime);
    
    void BeginPlay();

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    TObjectPtr<UStaticMeshComponent> MeshComponent;
};
