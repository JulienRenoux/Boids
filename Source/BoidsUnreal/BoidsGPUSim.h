#pragma once

#include "BoidsGPUData.h"
#include "CoreMinimal.h"

/**
 * Game-thread handle for the persistent GPU boid simulation.
 *
 * All RHI work (pooled state buffers, readback staging buffers) lives in a
 * render-thread-only state object held by shared pointer, so render commands
 * queued at teardown cannot outlive their resources.
 */
class FBoidsGPUSim
{
public:
    FBoidsGPUSim() = default;
    ~FBoidsGPUSim();

    FBoidsGPUSim(const FBoidsGPUSim&) = delete;
    FBoidsGPUSim& operator=(const FBoidsGPUSim&) = delete;

    /** Allocates the persistent state buffers and uploads the initial boid state. */
    void Initialize(uint32 InNumBoids, const TArray<FBoidGPUData>& InitialStates);

    /** Re-uploads a fresh state (spawn-count or world-bounds change). */
    void Reset(uint32 InNumBoids, const TArray<FBoidGPUData>& InitialStates);

    /** Queues one simulation step on the render thread. */
    void EnqueueFrame(const FBoidsSimParams& Params);

    /** Non-blocking: moves the latest completed readback into OutStates. */
    bool ConsumeReadback(TArray<FBoidGPUData>& OutStates);

    /** Non-blocking: returns true when a new GPU timing sample is available. */
    bool ConsumeGPUTimeMs(double& OutTimeMs);

    /** Queues render-thread resource release. Safe to call more than once. */
    void Release();

private:
    struct FState;

    TSharedPtr<FState> State;
};
