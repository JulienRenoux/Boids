#include "BoidsSimShaders.h"

#include "Modules/ModuleManager.h"

IMPLEMENT_MODULE(FDefaultModuleImpl, BoidsShaders);

IMPLEMENT_GLOBAL_SHADER(FBoidsSimCS, "/Project/BoidsSim.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FBoidsGridClearCS, "/Project/BoidsGrid.usf", "ClearGridCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FBoidsGridCountCS, "/Project/BoidsGrid.usf", "CountGridCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FBoidsGridScanBlocksCS, "/Project/BoidsGrid.usf", "ScanBlocksCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FBoidsGridScanBlockTotalsCS, "/Project/BoidsGrid.usf", "ScanBlockTotalsCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FBoidsGridAddOffsetsCS, "/Project/BoidsGrid.usf", "AddBlockOffsetsCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FBoidsGridScatterCS, "/Project/BoidsGrid.usf", "ScatterGridCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FBoidsGridComputeCS, "/Project/BoidsGrid.usf", "GridComputeCS", SF_Compute);
