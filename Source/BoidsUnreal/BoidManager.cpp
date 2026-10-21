#include "BoidManager.h"
#include "BoidsWorld.h"
#include "BoidsSettings.h"
#include "Components/BrushComponent.h"
#include "Math/Vector.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/WeakObjectPtrTemplates.h"

namespace
{
    static FVector GetClosestPointOnBoxSurface(const FBox& Box, const FVector& Point, bool& bIsInside)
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
}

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
        Settings->OnSaved.AddUObject(this, &UBoidManager::ApplySettings);
        ApplySettings(Settings);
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
        FVector BoidLocation = Boid->GetActorLocation();

        FVector NewVelocity = Boid->CustomVelocity
        + SeparationWeigh * CalculateSeparation(Boid)
        + AlignmentWeigh * CalculateAlignement(Boid)
        + CohesionWeigh * CalculateCohesion(Boid);

        //Random initial Boid velocity
        if(NewVelocity.IsNearlyZero())
        {
            FVector RandomDirection = FMath::VRandCone(Boid->GetActorForwardVector(), FMath::DegreesToRadians(180));
            NewVelocity = RandomDirection * VMin;
        }

        //Boid->GetActorForwardVector().RotateAngleAxis(FMath::FRandRange(0.f, 360.f), FVector::UpVector)
        //FMath::VRandCone(Boid->GetActorForwardVector(), FMath::DegreesToRadians(180));
        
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
                FVector CourseCorrection = TowardWorldCenter * WorldEdgeBuffer / (DistanceToWorldEdgeDistance * 0.01 * DistanceToWorldEdgeDistance * 0.01);
                NewVelocity += CourseCorrection;
            }
            else 
            {
                NewVelocity += TowardWorldCenter * VMax;
            }
        }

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

    SeparationWeigh = Settings->SeparationWeigh;
    AlignmentWeigh = Settings -> AlignmentWeigh;
    CohesionWeigh = Settings->CohesionWeigh;
}

