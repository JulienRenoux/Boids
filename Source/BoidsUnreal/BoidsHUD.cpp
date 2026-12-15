#include "BoidsHUD.h"

#include "BoidManager.h"

void ABoidsHUD::DrawHUD()
{
    Super::DrawHUD();

    if(!Canvas || !GetWorld())
    {
        return;
    }

    const UBoidManager* BoidManager = GetWorld()->GetSubsystem<UBoidManager>();
    if(!BoidManager)
    {
        return;
    }

    const FString StatusText = FString::Printf(
        TEXT("Simulation : %s | Boids : %d"),
        *BoidManager->GetActiveSimulationName(),
        BoidManager->GetSimulatedBoidCount());

    DrawText(StatusText, FLinearColor::White, 24.f, 24.f, nullptr, 1.2f, false);
}
