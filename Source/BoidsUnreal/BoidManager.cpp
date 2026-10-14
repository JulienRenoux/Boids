#include "BoidManager.h"
#include "UObject/WeakObjectPtrTemplates.h"



void UBoidManager::Initialize(FSubsystemCollectionBase &Collection)
{
    Super::Initialize(Collection);
}

void UBoidManager::Deinitialize()
{
    Super::Deinitialize();
}

void UBoidManager::Tick(float DeltaTime)
{
    Super::Tick(DeltaTime);

    for(TWeakObjectPtr<ABoid> Boid : Boids)
    {
        FVector NewVelocity = Boid.Get()->GetVelocity()
        + CalculateSeparation(Boid)
        + CalculateAlignement(Boid)
        + CalculateCohesion(Boid);

        Boid.Get()->SetActorLocation(Boid.Get()->GetActorLocation() + NewVelocity * DeltaTime);
    }
}

TStatId UBoidManager::GetStatId() const
{
    RETURN_QUICK_DECLARE_CYCLE_STAT(UBoidManager, STATGROUP_Tickables);
}

void UBoidManager::AddBoid(TObjectPtr<ABoid> InBoid)
{
    Boids.Add(MakeWeakObjectPtr(InBoid));
}

FVector UBoidManager::CalculateSeparation(TWeakObjectPtr<ABoid> InBoid)
{
    FVector SeparationVector = FVector::ZeroVector;
    FVector InBoidLocation = InBoid.Get()->GetActorLocation();
    for(TWeakObjectPtr<ABoid> Neighbor : Boids)
    {
        if(Neighbor == InBoid)
        {
            continue;
        }

        FVector NeighborLocation = Neighbor.Get()->GetActorLocation();
        FVector DistanceToNeighbor = InBoidLocation - NeighborLocation;
        SeparationVector += DistanceToNeighbor / (DistanceToNeighbor.Length() * DistanceToNeighbor.Length());

    }
    return SeparationVector;
}

FVector UBoidManager::CalculateAlignement(TWeakObjectPtr<ABoid> InBoid)
{
    FVector AlignementVector = FVector::ZeroVector;
    if(Boids.Num() == 0)
    {
        return AlignementVector;
    }

    for(TWeakObjectPtr<ABoid> Neighbor : Boids)
    {
        if(Neighbor == InBoid)
        {
            continue;
        }

        AlignementVector += Neighbor.Get()->GetVelocity();
    }

    AlignementVector /= Boids.Num();
    AlignementVector -= InBoid.Get()->GetVelocity();
    return AlignementVector;
}

FVector UBoidManager::CalculateCohesion(TWeakObjectPtr<ABoid> InBoid)
{
    FVector CohesionVector = FVector::ZeroVector;
    if(Boids.Num() == 0)
    {
        return CohesionVector;
    }

    for(TWeakObjectPtr<ABoid> Neighbor : Boids)
    {
        if(Neighbor == InBoid)
        {
            continue;
        }

        CohesionVector += Neighbor.Get()->GetActorLocation();
    }

    CohesionVector /= Boids.Num();
    CohesionVector -= InBoid.Get()->GetActorLocation();
    return CohesionVector;
}

