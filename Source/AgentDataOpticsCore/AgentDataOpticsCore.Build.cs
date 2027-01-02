// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

using UnrealBuildTool;

public class AgentDataOpticsCore : ModuleRules
{
	public AgentDataOpticsCore(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;

		// Core module has ZERO non-default UE plugin dependencies!
		// GeometryCollectionEngine is a core Engine module; ChaosClothAsset is handled via
		// USkinnedAsset reflection; HairStrands (Groom) & GeometryCache are wired via optional
		// LoadingPhase=None adapter modules (AgentDataOpticsGroom / AgentDataOpticsGeoCache).
		PublicDefinitions.AddRange(new string[]
		{
			"ADO_WITH_CHAOS_CLOTH=1",
			"ADO_WITH_GROOM=0",
			"ADO_WITH_GEOMETRY_COLLECTION=1",
			"ADO_WITH_GEOMETRY_CACHE=0"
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
			"Slate",
			"SlateCore",
			"MeshDescription",
			"StaticMeshDescription",
			"SkeletalMeshDescription",
			"AnimationCore",
			"ClothingSystemRuntimeInterface",
			"ClothingSystemRuntimeCommon",
			"GeometryFramework",
			"GeometryCore",
			"Chaos",
			"GeometryCollectionEngine"
		});
	}
}
