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

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    TObjectPtr<UStaticMeshComponent> MeshComponent;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    float VMin = 500.f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    float VMax = 1000.f;

    FVector GetCustomVelocity() const { return CustomVelocity; }

    FVector CustomVelocity;
    private:
};
