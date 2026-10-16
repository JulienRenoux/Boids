#include "BoidManager.h"
#include "Math/Vector.h"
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
        FVector NewVelocity = Boid.Get()->CustomVelocity
        + CalculateSeparation(Boid)
        + CalculateAlignement(Boid)
        + CalculateCohesion(Boid);

        NewVelocity = NewVelocity.IsNearlyZero() ? Boid.Get()->GetActorForwardVector().RotateAngleAxis(FMath::FRandRange(0.f, 360.f), FVector::UpVector) * Boid->VMin
        : NewVelocity;
        NewVelocity = NewVelocity.GetClampedToSize(Boid->VMin, Boid->VMax);
        Boid.Get()->AddActorWorldOffset(NewVelocity * DeltaTime);
        Boid.Get()->CustomVelocity = NewVelocity;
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
    int32 N = 0;
    for(TWeakObjectPtr<ABoid> Neighbor : Boids)
    {
        if(Neighbor == InBoid)
        {
            continue;
        }

        FVector NeighborLocation = Neighbor.Get()->GetActorLocation();
        FVector DistanceToNeighbor = InBoidLocation - NeighborLocation;
        double VectorLenght = DistanceToNeighbor.Length() / 100;
        if(VectorLenght > 5)
        {
            continue;
        }
        SeparationVector += DistanceToNeighbor / (VectorLenght * VectorLenght);
        ++N;

    }
    return SeparationVector;
}

FVector UBoidManager::CalculateAlignement(TWeakObjectPtr<ABoid> InBoid)
{
    FVector AlignementVector = FVector::ZeroVector;
    FVector InBoidLocation = InBoid.Get()->GetActorLocation();
    if(Boids.Num() <= 0)
    {
        return AlignementVector;
    }
    
    int32 N = 0;
    for(TWeakObjectPtr<ABoid> Neighbor : Boids)
    {
        if(Neighbor == InBoid)
        {
            continue;
        }
        FVector NeighborLocation = Neighbor.Get()->GetActorLocation();
        FVector DistanceToNeighbor = InBoidLocation - NeighborLocation;
        double VectorLenght = DistanceToNeighbor.Length() / 100;
        if(VectorLenght > 5)
        {
            continue;
        }

        AlignementVector += Neighbor.Get()->CustomVelocity;
        ++N;
    }

    if(N == 0)
    {
        return AlignementVector;
    }

    AlignementVector /= N;
    AlignementVector -= InBoid.Get()->CustomVelocity;
    return AlignementVector;
}

FVector UBoidManager::CalculateCohesion(TWeakObjectPtr<ABoid> InBoid)
{
    FVector CohesionVector = FVector::ZeroVector;
    FVector InBoidLocation = InBoid.Get()->GetActorLocation();
    if(Boids.Num() <= 0)
    {
        return CohesionVector;
    }

    int32 N = 0;
    for(TWeakObjectPtr<ABoid> Neighbor : Boids)
    {
        if(Neighbor == InBoid)
        {
            continue;
        }
        FVector NeighborLocation = Neighbor.Get()->GetActorLocation();
        FVector DistanceToNeighbor = InBoidLocation - NeighborLocation;
        double VectorLenght = DistanceToNeighbor.Length() / 100;
        if(VectorLenght > 5)
        {
            continue;
        }

        CohesionVector += Neighbor.Get()->GetActorLocation();
        ++N;
    }

    if(N == 0)
    {
        return CohesionVector;
    }

    CohesionVector /= N;
    CohesionVector -= InBoid.Get()->GetActorLocation();
    return CohesionVector;
}

