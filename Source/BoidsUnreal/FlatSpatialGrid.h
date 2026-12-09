#pragma once

#include "CoreMinimal.h"
#include "Math/Box.h"
#include "Math/IntVector.h"

/**
 * Uniform 3D grid over an axis-aligned box, stored as one flat counting-sorted array.
 *
 * Build pipeline for N item positions:
 *   1. CellStarts[c] holds the number of items in cell c.
 *   2. Exclusive prefix sum turns those counts into start offsets.
 *      CellStarts has CellCount + 1 entries; the last one is the total count.
 *   3. Scatter item indices into Items using Cursors as per-cell write heads.
 *
 * After Build, cell c owns Items[CellStarts[c] .. CellStarts[c+1]).
 *
 * CellSize must be >= the neighbour search radius; that is what makes a 3x3x3
 * cell ring sufficient to find every neighbour within that radius.
 */
struct FFlatSpatialGrid
{
public:
    /** Minimum corner of the grid. */
    FVector BoundsMin = FVector::ZeroVector;

    /** Edge length of one cell, in world units. */
    float CellSize = 1.f;

    /** Number of cells along each axis. */
    int32 GridSize = 1;

    /** Total number of cells: GridSize^3. */
    int32 CellCount = 0;

    /**
     * CellCount + 1 entries.
     * During Build: item counts per cell, then start offsets.
     * After Build: CellStarts[c] is the first slot of cell c, and
     * CellStarts[CellCount] is the total item count.
     */
    TArray<int32> CellStarts;

    /** Scratch write heads, one per cell. Reused between builds. */
    TArray<int32> Cursors;

    /** Item indices grouped by cell. Size is the number of items passed to Build. */
    TArray<int32> Items;

    /**
     * Resize the grid to cover Bounds with cells of InCellSize.
     * Reuses all buffers when the configuration has not changed.
     *
     * The grid is every so slightly enlarged (CellSize increased) if the
     * requested cell size would produce more than MaxGridSize cells per axis.
     * Growing cells never breaks the 3x3x3 neighbourhood guarantee.
     */
    void Configure(const FBox& Bounds, float InCellSize)
    {
        static constexpr int32 MaxGridSize = 128;

        float NewCellSize = FMath::Max(InCellSize, 1.f);
        const float SpanX = Bounds.Max.X - Bounds.Min.X;
        const float SpanY = Bounds.Max.Y - Bounds.Min.Y;
        const float SpanZ = Bounds.Max.Z - Bounds.Min.Z;
        const float Span = FMath::Max3(SpanX, SpanY, SpanZ);
        int32 NewGridSize = FMath::Max(1, FMath::CeilToInt32(Span / NewCellSize));

        if (NewGridSize > MaxGridSize)
        {
            // Larger cells still cover the same volume; neighbours stay reachable.
            NewGridSize = MaxGridSize;
            NewCellSize = FMath::Max(NewCellSize, Span / static_cast<float>(MaxGridSize));
        }

        if (bConfigured
            && NewGridSize == GridSize
            && NewCellSize == CellSize
            && Bounds.Min.Equals(BoundsMin))
        {
            return;
        }

        BoundsMin = Bounds.Min;
        CellSize = NewCellSize;
        GridSize = NewGridSize;
        CellCount = GridSize * GridSize * GridSize;

        CellStarts.SetNumZeroed(CellCount + 1);
        Cursors.SetNumUninitialized(CellCount);
        Items.Reset();

        bConfigured = true;
    }

    /**
     * Rebuild the grid from Positions. Index i in Items refers to Positions[i].
     * Serial by design: the scatter pass does a read-modify-write per cell cursor.
     */
    void Build(const TArray<FVector>& Positions)
    {
        checkSlow(bConfigured);
        checkSlow(CellStarts.Num() == CellCount + 1);

        const int32 Num = Positions.Num();

        // 1. Count items per cell.
        for (int32& Slot : CellStarts)
        {
            Slot = 0;
        }
        for (int32 i = 0; i < Num; ++i)
        {
            ++CellStarts[CellIndex(Positions[i])];
        }

        // 2. Prefix sum: counts -> start offsets.
        int32 Running = 0;
        for (int32 Cell = 0; Cell < CellCount; ++Cell)
        {
            const int32 Count = CellStarts[Cell];
            CellStarts[Cell] = Running;
            Running += Count;
        }
        CellStarts[CellCount] = Running;

        // 3. Scatter item indices into their cell's block.
        for (int32 Cell = 0; Cell < CellCount; ++Cell)
        {
            Cursors[Cell] = CellStarts[Cell];
        }
        Items.SetNumUninitialized(Num);
        for (int32 i = 0; i < Num; ++i)
        {
            const int32 Cell = CellIndex(Positions[i]);
            Items[Cursors[Cell]++] = i;
        }

        checkSlow(CellStarts[0] == 0);
        checkSlow(CellStarts[CellCount] == Num);
        checkSlow(Items.Num() == Num);
    }

    /** Cell coordinates of a position, clamped to the grid on every axis. */
    FIntVector CellCoords(const FVector& Position) const
    {
        const int32 Max = GridSize - 1;
        return FIntVector(
            FMath::Clamp(FMath::FloorToInt32((Position.X - BoundsMin.X) / CellSize), 0, Max),
            FMath::Clamp(FMath::FloorToInt32((Position.Y - BoundsMin.Y) / CellSize), 0, Max),
            FMath::Clamp(FMath::FloorToInt32((Position.Z - BoundsMin.Z) / CellSize), 0, Max));
    }

    /** Flattened cell index. Layout is Y major, then X, then Z. */
    int32 CellIndex(const FVector& Position) const
    {
        const FIntVector Coords = CellCoords(Position);
        return (Coords.Y * GridSize + Coords.X) * GridSize + Coords.Z;
    }

    /** World-space center of a cell. */
    FVector GetCellCenter(int32 Cell) const
    {
        const int32 Z = Cell % GridSize;
        const int32 X = (Cell / GridSize) % GridSize;
        const int32 Y = Cell / (GridSize * GridSize);
        return BoundsMin + FVector(
            (static_cast<float>(X) + 0.5f) * CellSize,
            (static_cast<float>(Y) + 0.5f) * CellSize,
            (static_cast<float>(Z) + 0.5f) * CellSize);
    }

    /** Half-open slot range [OutBegin, OutEnd) owned by Cell. */
    void CellRange(int32 Cell, int32& OutBegin, int32& OutEnd) const
    {
        OutBegin = CellStarts[Cell];
        OutEnd = CellStarts[Cell + 1];
    }

    /**
     * Visit every slot in the 3x3x3 block of cells around Position.
     * Slots index the item array passed to Build, or any parallel array
     * sorted into the same order.
     */
    template <typename Fn>
    void ForEachSlotNear(const FVector& Position, Fn&& Visit) const
    {
        const FIntVector C = CellCoords(Position);
        const int32 Max = GridSize - 1;

        const int32 X0 = FMath::Max(C.X - 1, 0);
        const int32 X1 = FMath::Min(C.X + 1, Max);
        const int32 Y0 = FMath::Max(C.Y - 1, 0);
        const int32 Y1 = FMath::Min(C.Y + 1, Max);
        const int32 Z0 = FMath::Max(C.Z - 1, 0);
        const int32 Z1 = FMath::Min(C.Z + 1, Max);

        for (int32 Y = Y0; Y <= Y1; ++Y)
        {
            for (int32 X = X0; X <= X1; ++X)
            {
                for (int32 Z = Z0; Z <= Z1; ++Z)
                {
                    const int32 Cell = (Y * GridSize + X) * GridSize + Z;
                    const int32 Begin = CellStarts[Cell];
                    const int32 End = CellStarts[Cell + 1];
                    for (int32 Slot = Begin; Slot < End; ++Slot)
                    {
                        Visit(Slot);
                    }
                }
            }
        }
    }

    /** Visit every item index in the 3x3x3 block of cells around Position. */
    template <typename Fn>
    void ForEachItemNear(const FVector& Position, Fn&& Visit) const
    {
        ForEachSlotNear(Position, [this, &Visit](int32 Slot)
        {
            Visit(Items[Slot]);
        });
    }

    int32 NumItems() const { return Items.Num(); }
    int32 GetGridSize() const { return GridSize; }
    float GetCellSize() const { return CellSize; }

private:
    bool bConfigured = false;
};
