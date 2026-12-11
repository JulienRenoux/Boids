#include "BoidsSimShaders.h"

#include "Modules/ModuleManager.h"

IMPLEMENT_MODULE(FDefaultModuleImpl, BoidsShaders);

IMPLEMENT_GLOBAL_SHADER(FBoidsSimCS, "/Project/BoidsSim.usf", "MainCS", SF_Compute);
