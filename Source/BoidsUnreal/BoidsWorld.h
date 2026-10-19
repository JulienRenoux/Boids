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

    virtual void OnConstruction(const FTransform& Transform) override;

protected:
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
    TObjectPtr<UStaticMeshComponent> VisualMesh;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    TObjectPtr<UStaticMesh> CustomMesh;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    TObjectPtr<UMaterialInterface> CustomMaterial;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    bool bVisibleInGame = true;
};