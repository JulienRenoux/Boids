using System.IO;
using UnrealBuildTool;

public class BoidsUnrealEditor : ModuleRules
{
    public BoidsUnrealEditor(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

        PrivateIncludePaths.Add(Path.Combine(
            EngineDirectory, "Plugins", "FX", "Niagara", "Source", "NiagaraEditor", "Private"));

        PublicDependencyModuleNames.AddRange(new string[]
        {
            "Core",
            "CoreUObject",
            "Engine",
            "UnrealEd",
            "Projects",
            "AssetRegistry",
            "Niagara",
            "NiagaraCore",
            "NiagaraEditor",
            "BoidsUnreal"
        });
    }
}
