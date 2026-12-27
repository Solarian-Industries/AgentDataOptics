// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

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
			"AgentDataOpticsCore"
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
			"ClothingSystemRuntimeCommon",
			"ImageCore",
			"Json",
			"JsonUtilities"
		});
	}
}
