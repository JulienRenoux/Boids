#include "BoidManager.h"
#include "UObject/WeakObjectPtrTemplates.h"

void UBoidManager::AddBoid(TObjectPtr<ABoid> InBoid)
{
    Boids.Add(MakeWeakObjectPtr(InBoid));
}

FVector UBoidManager::CalculateSeparation(TWeakObjectPtr<ABoid> InBoid)
{
    FVector SepStr = FVector::ZeroVector;
    FVector InBoidLocation = InBoid.Get()->GetActorLocation();
    for(TWeakObjectPtr<ABoid> Neighbor : Boids)
    {
        if(Neighbor == InBoid)
        {
            continue;
        }

        FVector NeighborLocation = Neighbor.Get()->GetActorLocation();
        FVector DistanceToNeighbor = InBoidLocation - NeighborLocation;
        SepStr += DistanceToNeighbor / (DistanceToNeighbor.Length() * DistanceToNeighbor.Length());

    }
    return SepStr;
}

FVector UBoidManager::CalculateAlignement(TWeakObjectPtr<ABoid> InBoid)
{
    return FVector::ZeroVector;
}

FVector UBoidManager::CalculateCohesion(TWeakObjectPtr<ABoid> InBoid)
{
    return FVector::ZeroVector;
}

