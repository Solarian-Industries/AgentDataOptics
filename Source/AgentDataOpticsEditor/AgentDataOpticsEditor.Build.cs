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
			"ToolsetCore",
			"AgentDataOpticsCore",
			"GeometryCollectionEngine"
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"RenderCore",
			"RHI",
			"Projects",
			"Slate",
			"SlateCore",
			"UMG",
			"GeometryFramework",
			"GeometryCore",
			"MeshDescription",
			"StaticMeshDescription",
			"SkeletalMeshDescription",
			"AnimationCore",
			"Json",
			"JsonUtilities"
		});
	}
}
