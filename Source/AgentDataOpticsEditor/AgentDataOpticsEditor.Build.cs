// Copyright Solarian Industries LLC. MIT License.

using UnrealBuildTool;

public class AgentDataOpticsEditor : ModuleRules
{
	public AgentDataOpticsEditor(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"EditorSubsystem",
			"UnrealEd",
			"AgentDataOpticsCore",
			"HairStrandsCore",
			"GeometryCollectionEngine"
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"RenderCore",
			"RHI",
			"Slate",
			"SlateCore",
			"UMG",
			"ChaosClothAssetEngine",
			"GeometryFramework",
			"GeometryCore",
			"GeometryCache",
			"MeshDescription",
			"StaticMeshDescription",
			"SkeletalMeshDescription",
			"AnimationCore",
			"Json",
			"JsonUtilities"
		});
	}
}
