#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"

#include "BoidsHUD.generated.h"

UCLASS()
class ABoidsHUD : public AHUD
{
    GENERATED_BODY()

public:
    void DrawHUD() override;
};
