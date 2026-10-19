#include "BoidsWorld.h"
#include "BoidManager.h"
#include "BoidsSettings.h"
#include "Math/Vector.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/WeakObjectPtrTemplates.h"



void UBoidManager::Initialize(FSubsystemCollectionBase &Collection)
{
    Super::Initialize(Collection);
    UWorld* World = GetWorld();
    if (!World || !World->IsGameWorld())
    {
        return;
    }
    
    UBoidsSettings* Settings = LoadObject<UBoidsSettings>(nullptr, TEXT("/Game/DA_BoidsSettings.DA_BoidsSettings"));
    if(Settings)
    {
        VMin = Settings->VMin;
        VMax = Settings->VMax;

        NeighbourDistanceCheck = Settings->NeighbourDistanceCheck;

        WorldBoundaries = Settings->WorldBoundaries.LoadSynchronous();
    }
}

void UBoidManager::Deinitialize()
{
    Super::Deinitialize();
}

void UBoidManager::Tick(float DeltaTime)
{
    Super::Tick(DeltaTime);

    for(TWeakObjectPtr<ABoid> WeakBoid : Boids)
    {
        ABoid* Boid = WeakBoid.Get();
        if(!Boid)
        {
            return;
        }

        FVector NewVelocity = Boid->CustomVelocity
        + CalculateSeparation(Boid)
        + CalculateAlignement(Boid)
        + CalculateCohesion(Boid);

        NewVelocity = NewVelocity.IsNearlyZero() ? Boid->GetActorForwardVector().RotateAngleAxis(FMath::FRandRange(0.f, 360.f), FVector::UpVector) * VMin
        : NewVelocity;
        NewVelocity = NewVelocity.GetClampedToSize(VMin, VMax);

        Boid->AddActorWorldOffset(NewVelocity * DeltaTime);
        Boid->SetActorRotation(NewVelocity.Rotation());

        Boid->CustomVelocity = NewVelocity;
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

FVector UBoidManager::CalculateSeparation(ABoid* InBoid)
{
    FVector SeparationVector = FVector::ZeroVector;
    FVector InBoidLocation = InBoid->GetActorLocation();
    for(TWeakObjectPtr<ABoid> Neighbor : Boids)
    {
        if(Neighbor == InBoid)
        {
            continue;
        }

        FVector NeighborLocation = Neighbor.Get()->GetActorLocation();
        FVector DistanceToNeighbor = InBoidLocation - NeighborLocation;
        double VectorLenght = DistanceToNeighbor.Length();
        if(VectorLenght > NeighbourDistanceCheck)
        {
            continue;
        }
        SeparationVector += DistanceToNeighbor / (VectorLenght * 0.01f * VectorLenght * 0.01f);
    }
    return SeparationVector;
}

FVector UBoidManager::CalculateAlignement(ABoid* InBoid)
{
    FVector AlignementVector = FVector::ZeroVector;
    FVector InBoidLocation = InBoid->GetActorLocation();
    int32 N = 0;
    for(TWeakObjectPtr<ABoid> Neighbor : Boids)
    {
        if(Neighbor == InBoid)
        {
            continue;
        }
        FVector NeighborLocation = Neighbor.Get()->GetActorLocation();
        FVector DistanceToNeighbor = InBoidLocation - NeighborLocation;
        double VectorLenght = DistanceToNeighbor.Length();
        if(VectorLenght > NeighbourDistanceCheck)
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
    AlignementVector -= InBoid->CustomVelocity;
    return AlignementVector;
}

FVector UBoidManager::CalculateCohesion(ABoid* InBoid)
{
    FVector CohesionVector = FVector::ZeroVector;
    FVector InBoidLocation = InBoid->GetActorLocation();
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
        double VectorLenght = DistanceToNeighbor.Length();
        if(VectorLenght > NeighbourDistanceCheck)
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
    CohesionVector -= InBoid->GetActorLocation();
    return CohesionVector;
}

