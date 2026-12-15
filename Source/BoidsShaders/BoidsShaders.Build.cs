// Global shaders must be registered from a module loaded at PostConfigInit.

using UnrealBuildTool;

public class BoidsShaders : ModuleRules
{
    public BoidsShaders(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

        PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "RenderCore", "RHI" });

        if (Target.Configuration == UnrealTargetConfiguration.Debug)
        {
            OptimizeCode = CodeOptimization.Never;
        }
    }
}
