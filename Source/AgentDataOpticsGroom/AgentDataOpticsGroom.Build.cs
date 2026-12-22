// Copyright Solarian Industries LLC. MIT License.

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
