#include "BoidManager.h"

#include "Async/ParallelFor.h"
#include "BoidsWorld.h"
#include "BoidsSettings.h"
#include "Components/BrushComponent.h"
#include "Containers/Array.h"
#include "Engine/World.h"
#include "Math/MathFwd.h"
#include "Math/Vector.h"
#include "Stats/Stats.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/WeakObjectPtrTemplates.h"

DECLARE_STATS_GROUP(TEXT("BoidsStats"), STATGROUP_Boids, STATCAT_Advanced);
DECLARE_CYCLE_STAT(TEXT("BoidManagerTick"), STAT_BoidManagerTick, STATGROUP_Boids);

void UBoidManager::Initialize(FSubsystemCollectionBase &Collection)
{
    Super::Initialize(Collection);
    UWorld* World = GetWorld();
    if (!World || !World->IsGameWorld())
    {
        return;
    }
}

void UBoidManager::OnWorldBeginPlay(UWorld& InWorld)
{
    UBoidsSettings* Settings = LoadObject<UBoidsSettings>(nullptr, TEXT("/Game/DA_BoidsSettings.DA_BoidsSettings"));
    if(Settings)
    {
        Settings->OnSaved.AddUObject(this, &UBoidManager::ApplySettings);
        ApplySettings(Settings);
    }
    Super::OnWorldBeginPlay(InWorld);
}

void UBoidManager::Deinitialize()
{
    Super::Deinitialize();
}

void UBoidManager::Tick(float DeltaTime)
{
    SCOPE_CYCLE_COUNTER(STAT_BoidManagerTick);

    Super::Tick(DeltaTime);

    if(bIsParallel)
    {
        TArray<FVector> NewVelocities;
        NewVelocities.SetNumZeroed(Boids.Num());
        ParallelFor(Boids.Num(), [&](int32 Idx)
        {
            TWeakObjectPtr<ABoid> WeakBoid = Boids[Idx];

            ABoid* Boid = WeakBoid.Get();
            if(!Boid)
            {
                return;
            }

            FVector BoidLocation = Boid->GetActorLocation();
            FVector SeparationVector = FVector::ZeroVector;
            FVector AlignmentVector = FVector::ZeroVector;
            FVector CohesionVector = FVector::ZeroVector;
            int32 n = 0;
            for(TWeakObjectPtr<ABoid> WeakNeighbour : Boids)
            {
                // self check
                ABoid* Neighbour = WeakNeighbour.Get();
                if(!Neighbour || Boid == Neighbour)
                {
                    continue;
                }

                // distance check
                FVector NeighborLocation = Neighbour->GetActorLocation();
                FVector DistanceToNeighbor = BoidLocation - NeighborLocation;
                double VectorLenght = DistanceToNeighbor.Length();
                if(VectorLenght > NeighbourDistanceCheck)
                {
                    continue;
                }

                SeparationVector += DistanceToNeighbor / (VectorLenght * 0.01f * VectorLenght * 0.01f);
                AlignmentVector += Neighbour->CustomVelocity;
                CohesionVector += Neighbour->GetActorLocation();
                ++n;
            }

            if(n > 0)
            {
                AlignmentVector /= n;
                AlignmentVector -= Boid->CustomVelocity;
                CohesionVector /= n;
                CohesionVector -= Boid->GetActorLocation();
            }

            FVector NewVelocity = Boid->CustomVelocity
            + SeparationWeight * SeparationVector
            + AlignmentWeight * AlignmentVector
            + CohesionWeight * CohesionVector;

            //Random initial Boid velocity
            if(NewVelocity.IsNearlyZero())
            {
                FVector RandomDirection = FMath::VRandCone(Boid->GetActorForwardVector(), FMath::DegreesToRadians(180));
                NewVelocity = RandomDirection * VMin;
            }

            NewVelocity += ApplyWorldBoundaries(Boid);
            NewVelocity = NewVelocity.GetClampedToSize(VMin, VMax);

            NewVelocities[Idx] = NewVelocity;
        });

        for(int i = 0; i < NewVelocities.Num(); ++i)
        {
            if(ABoid* Boid = Boids[i].Get();
            Boid)
            {
                FVector V = NewVelocities[i];
                Boid->AddActorWorldOffset(V * DeltaTime);
                Boid->SetActorRotation(V.Rotation());
                Boid->CustomVelocity = V;
            }
        }
    }
    else
    {
        for(TWeakObjectPtr<ABoid> WeakBoid : Boids)
        {
            ABoid* Boid = WeakBoid.Get();
            if(!Boid)
            {
                return;
            }

            FVector BoidLocation = Boid->GetActorLocation();
            FVector SeparationVector = FVector::ZeroVector;
            FVector AlignmentVector = FVector::ZeroVector;
            FVector CohesionVector = FVector::ZeroVector;
            int32 n = 0;
            for(TWeakObjectPtr<ABoid> WeakNeighbour : Boids)
            {
                // self check
                ABoid* Neighbour = WeakNeighbour.Get();
                if(!Neighbour || Boid == Neighbour)
                {
                    continue;
                }

                // distance check
                FVector NeighborLocation = Neighbour->GetActorLocation();
                FVector DistanceToNeighbor = BoidLocation - NeighborLocation;
                double VectorLenght = DistanceToNeighbor.Length();
                if(VectorLenght > NeighbourDistanceCheck)
                {
                    continue;
                }

                SeparationVector += DistanceToNeighbor / (VectorLenght * 0.01f * VectorLenght * 0.01f);
                AlignmentVector += Neighbour->CustomVelocity;
                CohesionVector += Neighbour->GetActorLocation();
                ++n;
            }

            if(n > 0)
            {
                AlignmentVector /= n;
                AlignmentVector -= Boid->CustomVelocity;
                CohesionVector /= n;
                CohesionVector -= Boid->GetActorLocation();
            }

            FVector NewVelocity = Boid->CustomVelocity
            + SeparationWeight * SeparationVector
            + AlignmentWeight * AlignmentVector
            + CohesionWeight * CohesionVector;

            //Random initial Boid velocity
            if(NewVelocity.IsNearlyZero())
            {
                FVector RandomDirection = FMath::VRandCone(Boid->GetActorForwardVector(), FMath::DegreesToRadians(180));
                NewVelocity = RandomDirection * VMin;
            }

            NewVelocity += ApplyWorldBoundaries(Boid);
            NewVelocity = NewVelocity.GetClampedToSize(VMin, VMax);

            Boid->AddActorWorldOffset(NewVelocity * DeltaTime);
            Boid->SetActorRotation(NewVelocity.Rotation());
            Boid->CustomVelocity = NewVelocity;
        }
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

void UBoidManager::RemoveBoid(TObjectPtr<ABoid> InBoid)
{
    Boids.Remove(InBoid);
}


FVector UBoidManager::ApplyWorldBoundaries(ABoid* InBoid)
{
    FVector CourseCorrection = FVector::ZeroVector;

    FVector BoidLocation = InBoid->GetActorLocation();
    FVector WorldCenter = WorldBoundaries->GetActorLocation();
    FBox BoundingBox = WorldBoundaries->GetComponentsBoundingBox();
    bool bIsInside;
    FVector ClosestPointToBoid = GetClosestPointOnBoxSurface(BoundingBox, BoidLocation, bIsInside);

    FVector BoidDistanceToWorldEdge = BoidLocation - ClosestPointToBoid;
    float DistanceToWorldEdgeDistance = BoidDistanceToWorldEdge.Length();
    if(DistanceToWorldEdgeDistance < WorldEdgeBuffer || !bIsInside)
    {
        FVector TowardWorldCenter = WorldCenter - BoidLocation;
        TowardWorldCenter.Normalize();
        if(FMath::IsNearlyZero(ReturnToCenterSpreadDeg) == false)
        {
            TowardWorldCenter = FMath::VRandCone(TowardWorldCenter, FMath::DegreesToRadians(ReturnToCenterSpreadDeg));
        }
        if(bIsInside)
        {
            CourseCorrection = TowardWorldCenter * WorldEdgeBuffer / (DistanceToWorldEdgeDistance * 0.01 * DistanceToWorldEdgeDistance * 0.01);
        }
        else 
        {
            CourseCorrection =  TowardWorldCenter * VMax;
        }
    }

    return CourseCorrection;
}

FVector UBoidManager::GetClosestPointOnBoxSurface(const FBox& Box, const FVector& Point, bool& bIsInside)
{
    if (bIsInside = Box.IsInside(Point);
        !bIsInside)
    {
        return Box.GetClosestPointTo(Point);
    }

    const FVector& Min = Box.Min;
    const FVector& Max = Box.Max;

    // -X
    double BestDist = Point.X - Min.X;
    FVector BestPoint(Min.X, Point.Y, Point.Z);

    auto ConsiderFace = [&](double Dist, const FVector& Candidate)
    {
        if (Dist < BestDist)
        {
            BestDist = Dist;
            BestPoint = Candidate;
        }
    };

    ConsiderFace(Max.X - Point.X, FVector(Max.X, Point.Y, Point.Z)); // +X
    ConsiderFace(Point.Y - Min.Y, FVector(Point.X, Min.Y, Point.Z)); // -Y
    ConsiderFace(Max.Y - Point.Y, FVector(Point.X, Max.Y, Point.Z)); // +Y
    ConsiderFace(Point.Z - Min.Z, FVector(Point.X, Point.Y, Min.Z)); // -Z
    ConsiderFace(Max.Z - Point.Z, FVector(Point.X, Point.Y, Max.Z)); // +Z

    return BestPoint;
}

void UBoidManager::ApplySettings(UBoidsSettings* Settings)
{
    if(!Settings)
    {
        return;
    }

    VMin = Settings->VMin;
    VMax = Settings->VMax;

    NeighbourDistanceCheck = Settings->NeighbourDistanceCheck;

    WorldBoundaries = Settings->WorldBoundaries.LoadSynchronous();
    WorldEdgeBuffer = Settings->WorldEdgeBuffer;
    ReturnToCenterSpreadDeg = Settings->ReturnToCenterSpreadDeg;

    SeparationWeight = Settings->SeparationWeight;
    AlignmentWeight = Settings-> AlignmentWeight;
    CohesionWeight = Settings->CohesionWeight;

    BoidsToSpawn = Settings->BoidsToSpawn;
    BoidClassToSpawn = Settings->BoidClassToSpawn;

    int32 BoidsAlive = Boids.Num();
    while(BoidsToSpawn > BoidsAlive)
    {
        FVector RandomPosition = FMath::RandPointInBox(WorldBoundaries->GetBrushComponent()->Bounds.GetBox());
        GetWorld()->SpawnActor<AActor>(BoidClassToSpawn, RandomPosition, FRotator::ZeroRotator, FActorSpawnParameters());
        ++BoidsAlive;
    }

    while(BoidsToSpawn < BoidsAlive)
    {
        GetWorld()->DestroyActor(Boids[BoidsAlive - 1].Get());
        --BoidsAlive;
    }

    bIsParallel = Settings->bIsParallel;
}
