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

    void Tick(float DeltaTime) override;
    
    void BeginPlay() override;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
    USceneComponent* RootSceneComponent;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    TObjectPtr<UStaticMeshComponent> MeshComponent;
    
    FVector GetCustomVelocity() const { return CustomVelocity; }

    FVector CustomVelocity;
    private:
};
