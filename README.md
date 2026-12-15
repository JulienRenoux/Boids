# BoidsUnreal

A comparative study of Unreal Engine parallelism mechanisms applied to a
Boids flocking simulation. The project implements the same simulation with
several CPU and GPU strategies and provides a benchmark runner to compare
their performance.

## Available Simulation Modes

| Mode | Enum value | Description |
| --- | --- | --- |
| Sequential | 0 | Naive sequential CPU simulation |
| Parallel | 1 | CPU simulation using `ParallelFor` |
| ParallelFlat | 2 | `ParallelFor` with flat arrays |
| SpatialParition | 3 | Spatial partitioning with flat arrays |
| FlatGrid | 4 | Grid-based spatial partitioning |
| FlatGridParallel | 5 | Parallel grid-based spatial partitioning |
| GPUCompute | 6 | Compute shader simulation with GPU spatial grid |

The active mode is shown at runtime by the HUD overlay, together with the
simulated boid count.

## Requirements

- **Unreal Engine 5.8.3** built from source or installed with the Linux
  toolchain.
- Linux development environment supported by Unreal Engine.
- A working Vulkan driver for GPU compute mode.
- Python 3 with **Pillow** (`PIL`) to generate the benchmark performance graph.

Set the engine root path once in your shell. The examples below use
`UE_ROOT`:

```bash
export UE_ROOT=/path/to/UnrealEngine
```

## Generate Project Files

From the engine's Linux batch files directory:

```bash
cd "$UE_ROOT/Engine/Build/BatchFiles/Linux"
./GenerateProjectFiles.sh \
  -project="/absolute/path/to/BoidsUnreal/BoidsUnreal.uproject" \
  -game \
  -engine \
  -vscode
```

This generates the project files and Visual Studio Code workspace
configuration for the project and engine.

## Build

Build the editor target in Development configuration:

```bash
"$UE_ROOT/Engine/Build/BatchFiles/RunUBT.sh" \
  BoidsUnrealEditor Linux Development \
  -Project="/absolute/path/to/BoidsUnreal/BoidsUnreal.uproject" \
  -NoHotReload
```

Build the standalone game target:

```bash
"$UE_ROOT/Engine/Build/BatchFiles/RunUBT.sh" \
  BoidsUnreal Linux Development \
  -Project="/absolute/path/to/BoidsUnreal/BoidsUnreal.uproject"
```

## Run in Editor

Launch the editor with the project:

```bash
"$UE_ROOT/Engine/Binaries/Linux/UnrealEditor" \
  "/absolute/path/to/BoidsUnreal/BoidsUnreal.uproject"
```

Then:

1. Open the `BoidsLevel` map.
2. Open the `DA_BoidsSettings` data asset from the Content Browser.
3. Configure the simulation:
   - `WorkMode`: simulation strategy to use.
   - `BoidsToSpawn`: number of boids.
   - `NeighbourDistanceCheck`, `VMin`, `VMax`: movement and neighbour rules.
   - `SeparationWeight`, `AlignmentWeight`, `CohesionWeight`: flocking weights.
   - `WorldEdgeBuffer`, `WorldBoundaries`: world boundary behavior.
4. Click **Play** to start Play In Editor.

The runtime HUD displays the active simulation mode and boid count.

You can also override the simulation mode from the console:

```text
Boids.WorkModeOverride 6
```

Values match the mode enum above; `6` selects `GPUCompute`, and `-1` uses
the mode configured in `DA_BoidsSettings`.

## Benchmark

The benchmark runs through the staged Linux build and writes its results to
the project root.

Run the full benchmark pipeline:

```bash
Tools/run_benchmark.sh
```

The script builds, cooks, stages, and runs the Linux `Test` configuration,
then generates `benchmark_data.csv` and `benchmark_graph.png`.

Reuse an existing staged build:

```bash
Tools/run_benchmark.sh --skip-build
```

Select another build configuration:

```bash
BOIDS_BENCH_CONFIG=Development Tools/run_benchmark.sh
```

Benchmark parameters are defined in `Config/DefaultGame.ini` under the
`[BoidsBenchmark]` section:

```ini
[BoidsBenchmark]
WarmupFrames=5
WarmupSeconds=0.15
MinSampleFrames=60
MinSampleSeconds=3.0
MaxSampleSeconds=7.5
Mode0=500,1000,2000,5000,10000
```

Each `ModeN` entry lists the boid counts measured for mode index `N`. The
benchmark can also be given an external configuration file:

```bash
-BoidsBenchmarkConfig=/absolute/path/to/benchmark.ini
```

Outputs:

- `benchmark_data.csv`: per-case timing and FPS measurements.
- `benchmark_graph.png`: performance graph generated from the CSV.
- `Saved/Logs/BoidsBenchmark.log`: benchmark run log.

## Packaging

Create a staged Linux package with the Unreal Automation Tool:

```bash
"$UE_ROOT/Engine/Build/BatchFiles/RunUAT.sh" BuildCookRun \
  -project="/absolute/path/to/BoidsUnreal/BoidsUnreal.uproject" \
  -noP4 \
  -platform=Linux \
  -clientconfig=Test \
  -build -cook -stage -pak -archive \
  -archivedirectory="/absolute/path/to/BoidsUnreal/Builds/LinuxTest" \
  -map=/Game/BoidsLevel \
  -nocompileeditor \
  -unattended \
  -utf8output
```

The staged executable is written under the archive directory, for example:

```bash
Builds/LinuxTest/Linux/BoidsUnreal.sh
```

## Project Structure

- `Source/BoidsUnreal/`: gameplay module containing the game mode, HUD,
  `UBoidManager`, CPU simulation, GPU simulation, spatial grid, and instanced
  visualizer.
- `Source/BoidsShaders/`: GPU shader declarations and global shader types.
- `Shaders/BoidsGrid.usf`: compute shaders for the GPU spatial grid and boid
  update passes.
- `Content/`: maps, data assets, materials, and Blueprint assets.
- `Config/`: engine, game, input, and benchmark configuration.
- `Tools/`: benchmark runner and performance report generator.
- `Builds/`: archived staged packages created by packaging or benchmark runs.
