// Copyright Epic Games, Inc. All Rights Reserved.

using UnrealBuildTool;

public class BoidsUnreal : ModuleRules
{
	public BoidsUnreal(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
	
		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "Engine", "InputCore", "EnhancedInput", "RenderCore", "RHI", "BoidsShaders" });

		PrivateDependencyModuleNames.AddRange(new string[] {  });

		// Only keep Debug builds unoptimized so Development/Shipping benchmarks
		// and packaged builds run optimized code.
		if (Target.Configuration == UnrealTargetConfiguration.Debug)
		{
			OptimizeCode = CodeOptimization.Never;
		}

		// Uncomment if you are using Slate UI
		// PrivateDependencyModuleNames.AddRange(new string[] { "Slate", "SlateCore" });
		
		// Uncomment if you are using online features
		// PrivateDependencyModuleNames.Add("OnlineSubsystem");

		// To include OnlineSubsystemSteam, add it to the plugins section in your uproject file with the Enabled attribute set to true
	}
}
