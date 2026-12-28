// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

using UnrealBuildTool;

public class AgentDataOpticsGroom : ModuleRules
{
	public AgentDataOpticsGroom(ReadOnlyTargetRules Target) : base(Target)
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
			"AnimationCore",
			"Json",
			"MeshDescription",
			"RenderCore",
			"RHI",
			"SkeletalMeshDescription",
			"StaticMeshDescription",
			"UnrealEd",
			"HairStrandsCore"
		});
	}
}
