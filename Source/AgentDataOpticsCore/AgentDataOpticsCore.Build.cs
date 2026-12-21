// Copyright Solarian Industries LLC. MIT License.

using UnrealBuildTool;

public class AgentDataOpticsCore : ModuleRules
{
	public AgentDataOpticsCore(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDefinitions.AddRange(new string[]
		{
			"ADO_WITH_CHAOS_CLOTH=1",
			"ADO_WITH_GROOM=1",
			"ADO_WITH_GEOMETRY_COLLECTION=1",
			"ADO_WITH_GEOMETRY_CACHE=1"
		});

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"RenderCore",
			"RHI",
			"UnrealEd"
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"ImageCore",
			"ImageWrapper",
			"Json",
			"JsonUtilities",
			"MeshDescription",
			"StaticMeshDescription",
			"SkeletalMeshDescription",
			"AnimationCore",
			"GeometryFramework",
			"GeometryCore",
			"ChaosCloth",
			"ChaosClothAsset",
			"ChaosClothAssetEngine",
			"HairStrandsCore",
			"Chaos",
			"GeometryCollectionEngine",
			"GeometryCache"
		});
	}
}
