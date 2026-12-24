// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

using UnrealBuildTool;

public class AgentDataOpticsGeoCache : ModuleRules
{
	public AgentDataOpticsGeoCache(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine"
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"AgentDataOpticsCore",
			"RenderCore",
			"RHI",
			"UnrealEd",
			"MeshDescription",
			"SkeletalMeshDescription",
			"GeometryCache",
			"GeometryFramework",
			"GeometryCore"
		});
	}
}
