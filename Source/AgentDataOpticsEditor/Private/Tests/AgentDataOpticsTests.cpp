// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "Misc/AutomationTest.h"
#include <limits>

#include "AgentDataOpticsSubsystem.h"
#include "ADO/ADO_ClothSolverOptics.h"
#include "ADO/ADO_ContourSymmetry.h"
#include "ADO/ADO_DeformationDiff.h"
#include "ADO/ADO_GarmentFit.h"
#include "ADO/ADO_LevelGrounding.h"
#include "ADO/ADO_LocomotionVat.h"
#include "ADO/ADO_LodPoseParity.h"
#include "ADO/ADO_LumenLookdev.h"
#include "ADO/ADO_MultiComponent.h"
#include "ADO/ADO_NaniteOptics.h"
#include "ADO/ADO_NiagaraVfx.h"
#include "ADO/ADO_OptionalBackends.h"
#include "ADO/ADO_PerfOptics.h"
#include "ADO/ADO_PhysicsAssetOptics.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_PoseIntegrity.h"
#include "ADO/ADO_RhiGuards.h"
#include "ADO/ADO_SeamDiff.h"
#include "ADO/ADO_SilhouetteAndTrimOptics.h"
#include "ADO/ADO_SkinCache.h"
#include "ADO/ADO_SkinWeightOptics.h"
#include "ADO/ADO_TopologyAudit.h"
#include "ADO/ADO_UmgHud.h"

#include "AssetCompilingManager.h"
#include "Animation/AnimData/IAnimationDataController.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "Animation/MorphTarget.h"
#include "Animation/Skeleton.h"
#include "AnimationUtils.h"
#include "Blueprint/UserWidget.h"
#include "BoneWeights.h"
#include "ClothLODData.h"
#include "ClothPhysicalMeshData.h"
#include "ClothTetherData.h"
#include "ClothingAsset.h"
#include "Components/Border.h"
#include "Components/ChildActorComponent.h"
#include "Components/DynamicMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/SphereComponent.h"
#include "Components/SplineComponent.h"
#include "Components/SplineMeshComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "Editor.h"
#include "Editor/EditorPerformanceSettings.h"
#include "Engine/Level.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkeletalMeshLODSettings.h"
#include "Engine/SkinnedAssetCommon.h"
#include "Engine/StaticMesh.h"
#include "Engine/TextureCubeArray.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "Interfaces/IPluginManager.h"
#include "MaterialCachedData.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionActorPositionWS.h"
#include "Materials/MaterialExpressionAdd.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "Materials/MaterialExpressionCurveAtlasRowParameter.h"
#include "Materials/MaterialExpressionFunctionInput.h"
#include "Materials/MaterialExpressionFunctionOutput.h"
#include "Materials/MaterialExpressionMaterialFunctionCall.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionStaticSwitch.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionTextureSample.h"
#include "Materials/MaterialExpressionTextureSampleParameterCubeArray.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialFunction.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "PrimitiveSceneProxy.h"
#include "MeshDescription.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "PhysicsEngine/BoxElem.h"
#include "PhysicsEngine/ConvexElem.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/SkeletalBodySetup.h"
#include "PhysicsEngine/SphereElem.h"
#include "PhysicsEngine/SphylElem.h"
#include "PhysicsEngine/TaperedCapsuleElem.h"
#include "PointWeightMap.h"
#include "PreviewScene.h"
#include "ReferenceSkeleton.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "SkeletalMeshAttributes.h"
#include "StaticMeshAttributes.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UnrealType.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace ADOTestHelpers
{
	void CleanTestFile(const FString& FilePath)
	{
		if (!FilePath.IsEmpty() && IFileManager::Get().FileExists(*FilePath))
		{
			IFileManager::Get().Delete(*FilePath, false, true, true);
		}
	}

	struct FScopedFloatCVarOverrides
	{
		struct FSavedEntry
		{
			IConsoleVariable* Var = nullptr;
			float PrevVal = 0.0f;
			bool bWasConsolePriority = false;
		};

		FName ScopeTag;
		bool bUsedScopeTag = false;
		TArray<FSavedEntry, TInlineAllocator<8>> Saved;

		FScopedFloatCVarOverrides()
		{
			static volatile int32 GNextFloatScopeId = 0;
			const int32 TagId = FPlatformAtomics::InterlockedIncrement(&GNextFloatScopeId);
			ScopeTag = FName(*FString::Printf(TEXT("ADO_TestFloatCVar_%d"), TagId));
		}

		FScopedFloatCVarOverrides(const FScopedFloatCVarOverrides&) = delete;
		FScopedFloatCVarOverrides& operator=(const FScopedFloatCVarOverrides&) = delete;

		~FScopedFloatCVarOverrides()
		{
			RestoreAll();
		}

		void OverrideFloat(const TCHAR* Name, float TempVal)
		{
			if (!Name) return;
			IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(Name);
			if (!V) return;
			const float PrevVal = V->GetFloat();
			const EConsoleVariableFlags PrevSetBy = static_cast<EConsoleVariableFlags>(V->GetFlags() & ECVF_SetByMask);
			const bool bWasConsole = (PrevSetBy >= ECVF_SetByConsole);
			Saved.Add({ V, PrevVal, bWasConsole });
			if (bWasConsole)
			{
				V->Set(TempVal, ECVF_SetByConsole);
			}
			else
			{
				bUsedScopeTag = true;
				V->Set(TempVal, ECVF_SetByTemp, ScopeTag);
			}
		}

		void RestoreAll()
		{
			for (int32 i = Saved.Num() - 1; i >= 0; --i)
			{
				const FSavedEntry& S = Saved[i];
				if (!S.Var) continue;
				if (S.bWasConsolePriority)
				{
					S.Var->Set(S.PrevVal, ECVF_SetByConsole);
				}
				else
				{
					// Unset restores previous priority value once (avoid Set() beforehand which double-fires OnChanged).
					S.Var->Unset(ECVF_SetByTemp, ScopeTag);
				}
			}
			if (bUsedScopeTag && !ScopeTag.IsNone())
			{
				// Free the TaggedCVars[ScopeTag] bucket inside IConsoleManager (ConsoleManager.cpp:1141, 3593-3608).
				IConsoleManager::Get().UnsetAllConsoleVariablesWithTag(ScopeTag, ECVF_SetByTemp);
				bUsedScopeTag = false;
			}
			Saved.Reset();
		}
	};

	void CleanTestDir(const FString& DirPath)
	{
		if (!DirPath.IsEmpty() && IFileManager::Get().DirectoryExists(*DirPath))
		{
			IFileManager::Get().DeleteDirectory(*DirPath, false, true);
		}
	}

	// Build a clean procedural cylinder (closed or open-ended) in FDynamicMesh3 (cm units, +Z up)
	void BuildCylinderMesh(
		UE::Geometry::FDynamicMesh3& Mesh,
		double RadiusCm,
		double ZMinCm,
		double ZMaxCm,
		int32 RadialSegs,
		int32 HeightSegs,
		bool bCloseCaps,
		TFunctionRef<double(double AngleRad, double ZFrac)> OptionalRadialPerturb = [](double, double) { return 0.0; })
	{
		Mesh.Clear();
		Mesh.EnableVertexNormals(FVector3f::UnitZ());

		TArray<int32> RingVerts;
		RingVerts.SetNum((HeightSegs + 1) * RadialSegs);
		for (int32 h = 0; h <= HeightSegs; ++h)
		{
			const double ZFrac = static_cast<double>(h) / static_cast<double>(HeightSegs);
			const double Z = FMath::Lerp(ZMinCm, ZMaxCm, ZFrac);
			for (int32 r = 0; r < RadialSegs; ++r)
			{
				const double Angle = (2.0 * PI * static_cast<double>(r)) / static_cast<double>(RadialSegs);
				const double Rad = FMath::Max(1.0, RadiusCm + OptionalRadialPerturb(Angle, ZFrac));
				const FVector3d Pos(Rad * FMath::Cos(Angle), Rad * FMath::Sin(Angle), Z);
				const int32 VId = Mesh.AppendVertex(Pos);
				Mesh.SetVertexNormal(VId, FVector3f(static_cast<float>(FMath::Cos(Angle)), static_cast<float>(FMath::Sin(Angle)), 0.0f));
				RingVerts[h * RadialSegs + r] = VId;
			}
		}

		for (int32 h = 0; h < HeightSegs; ++h)
		{
			for (int32 r = 0; r < RadialSegs; ++r)
			{
				const int32 rNext = (r + 1) % RadialSegs;
				const int32 V00 = RingVerts[h * RadialSegs + r];
				const int32 V01 = RingVerts[h * RadialSegs + rNext];
				const int32 V10 = RingVerts[(h + 1) * RadialSegs + r];
				const int32 V11 = RingVerts[(h + 1) * RadialSegs + rNext];
				// Outward-facing winding in UE left-handed coordinates
				Mesh.AppendTriangle(V00, V10, V11);
				Mesh.AppendTriangle(V00, V11, V01);
			}
		}

		if (bCloseCaps)
		{
			const int32 BotCenter = Mesh.AppendVertex(FVector3d(0.0, 0.0, ZMinCm));
			Mesh.SetVertexNormal(BotCenter, FVector3f(0.0f, 0.0f, -1.0f));
			const int32 TopCenter = Mesh.AppendVertex(FVector3d(0.0, 0.0, ZMaxCm));
			Mesh.SetVertexNormal(TopCenter, FVector3f(0.0f, 0.0f, 1.0f));
			for (int32 r = 0; r < RadialSegs; ++r)
			{
				const int32 rNext = (r + 1) % RadialSegs;
				Mesh.AppendTriangle(BotCenter, RingVerts[r], RingVerts[rNext]);
				Mesh.AppendTriangle(TopCenter, RingVerts[HeightSegs * RadialSegs + rNext], RingVerts[HeightSegs * RadialSegs + r]);
			}
		}
	}

	UDynamicMeshComponent* AttachCylinder(
		AActor* Host,
		const FName& CompName,
		double RadiusCm,
		double ZMinCm,
		double ZMaxCm,
		bool bCloseCaps,
		TFunctionRef<double(double, double)> Perturb = [](double, double) { return 0.0; })
	{
		UDynamicMeshComponent* Comp = NewObject<UDynamicMeshComponent>(Host, CompName);
		UE::Geometry::FDynamicMesh3 Mesh;
		BuildCylinderMesh(Mesh, RadiusCm, ZMinCm, ZMaxCm, 32, 24, bCloseCaps, Perturb);
		Comp->SetMesh(MoveTemp(Mesh));
		// Assign a valid non-WorldGrid material by default so clean procedural test meshes don't trip
		// CheckComponentHasFallbackOrInvalidMaterial (which now catches unassigned UDynamicMeshComponents).
		if (UMaterialInterface* ValidMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial")))
		{
			Comp->SetMaterial(0, ValidMat);
		}
		if (!Host->GetRootComponent())
		{
			Host->SetRootComponent(Comp);
		}
		else
		{
			Comp->SetupAttachment(Host->GetRootComponent());
		}
		Comp->RegisterComponent();
		return Comp;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOGarmentFitTwoSidedTest,
	"AgentDataOptics.GarmentFit.TwoSidedSnugVsFloatingVsPokeThrough",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOGarmentFitTwoSidedTest::RunTest(const FString& Parameters)
{
	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("Preview world valid"), World);
	if (!World) return false;

	AActor* Host = World->SpawnActor<AActor>();
	// 170 cm tall torso/body cylinder (radius 18 cm)
	UDynamicMeshComponent* BodyComp = ADOTestHelpers::AttachCylinder(Host, TEXT("Body"), 18.0, 0.0, 170.0, true);

	// Case 1: Tailored snug dress (+6 mm clearance over body, open collar rim at Z=140 cm) -> MUST PASS
	UDynamicMeshComponent* SnugDress = ADOTestHelpers::AttachCylinder(Host, TEXT("Dress_Snug"), 18.6, 40.0, 140.0, false);
	const ADO_NS::FGarmentFitReport SnugReport = ADO_NS::RunGarmentFitDataOptics(BodyComp, SnugDress);
	TestTrue(TEXT("Snug tailored garment (+6mm) passes two-sided fit check"), SnugReport.bPassed);
	TestFalse(TEXT("Snug tailored garment not flagged floating"), SnugReport.bDetectedFloatingGarment);
	TestEqual(TEXT("Snug tailored garment has 0 poke-through vertices"), SnugReport.TotalPokeThroughVertexCount, 0);

	// Case 2: Floating / hovering dress (+45 mm clearance over body!) -> MUST FAIL with hover & write cutaway PNG
	UDynamicMeshComponent* HoverDress = ADOTestHelpers::AttachCylinder(Host, TEXT("Dress_Hover"), 22.5, 40.0, 140.0, false);
	const FString CutawayPath = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentDataOpticsTests/cutaway_hover_test.png"));
	ADOTestHelpers::CleanTestFile(CutawayPath);
	ON_SCOPE_EXIT { ADOTestHelpers::CleanTestFile(CutawayPath); };
	const ADO_NS::FGarmentFitReport HoverReport = ADO_NS::RunGarmentFitDataOptics(BodyComp, HoverDress, CutawayPath);
	TestFalse(TEXT("Floating dress (+45mm) fails two-sided fit check"), HoverReport.bPassed);
	TestTrue(TEXT("Floating dress detected as floating"), HoverReport.bDetectedFloatingGarment);
	TestTrue(TEXT("Floating dress collar rim gap P90 > 35 mm"), HoverReport.CollarRimGapP90Mm > 35.0f);
	TestTrue(TEXT("Cutaway strip PNG written"), !HoverReport.CutawayStripPngPath.IsEmpty() && IFileManager::Get().FileExists(*HoverReport.CutawayStripPngPath));

	// Case 3: Poking-through dress (-8 mm inside body!) -> MUST FAIL with poke-through
	UDynamicMeshComponent* PokeDress = ADOTestHelpers::AttachCylinder(Host, TEXT("Dress_Poke"), 17.2, 40.0, 140.0, false);
	const ADO_NS::FGarmentFitReport PokeReport = ADO_NS::RunGarmentFitDataOptics(BodyComp, PokeDress);
	TestFalse(TEXT("Poking dress (-8mm) fails two-sided fit check"), PokeReport.bPassed);
	TestTrue(TEXT("Poking dress reports > 0 poke-through vertices"), PokeReport.TotalPokeThroughVertexCount > 0);

	// Case 4: Style presets ("fitted" vs "tunic" underbust shrink-wrap check)
	const ADO_NS::FGarmentFitReport TunicTight = ADO_NS::RunGarmentFitDataOptics(BodyComp, SnugDress, TEXT(""), 256, 18.0f, 14.0f, 22.0f, 28.0f, -1.0f, TEXT("tunic"));
	TestEqual(TEXT("Tunic preset applied"), TunicTight.AppliedGarmentStyle, FString(TEXT("tunic")));
	TestTrue(TEXT("Skin-tight +6mm garment flags underbust shrink-wrap under tunic style"), TunicTight.bDetectedUnderbustShrinkWrap);

	// Case 5: Multi-layer outfit (outer coat at +18mm over body, +6mm over inner tunic at +12mm)
	UDynamicMeshComponent* InnerTunic = ADOTestHelpers::AttachCylinder(Host, TEXT("Inner_Tunic"), 19.2, 40.0, 140.0, false);
	UDynamicMeshComponent* OuterCoat = ADOTestHelpers::AttachCylinder(Host, TEXT("Outer_Coat"), 19.8, 40.0, 140.0, false);
	const ADO_NS::FGarmentFitReport CoatVsBodyOnly = ADO_NS::RunGarmentFitDataOptics(BodyComp, OuterCoat, TEXT(""), 256, 12.0f, 14.0f, 18.0f, 18.0f, -1.0f, TEXT("fitted"));
	TestFalse(TEXT("Outer coat fails fitted hover against bare body alone"), CoatVsBodyOnly.bPassed);
	const TArray<UPrimitiveComponent*> ExtraSupports = { InnerTunic };
	const ADO_NS::FGarmentFitReport CoatMultiLayer = ADO_NS::RunGarmentFitDataOptics(BodyComp, OuterCoat, TEXT(""), 256, 12.0f, 14.0f, 18.0f, 18.0f, -1.0f, TEXT("fitted"), ExtraSupports);
	TestEqual(TEXT("Multi-layer garment fit used 2 support surfaces"), CoatMultiLayer.SupportSurfaceComponentCount, 2);
	TestTrue(TEXT("Outer coat passes fitted check against body + inner tunic union"), CoatMultiLayer.bPassed);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOMultiComponentHoverDetectionTest,
	"AgentDataOptics.MultiComponent.WidenedHoverZStack",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOMultiComponentHoverDetectionTest::RunTest(const FString& Parameters)
{
	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("Preview world valid"), World);
	if (!World) return false;

	AActor* Host = World->SpawnActor<AActor>();
	ADOTestHelpers::AttachCylinder(Host, TEXT("Body"), 18.0, 0.0, 170.0, true);
	// Hovering dress at +45 mm (4.5 cm > legacy 3.5 cm blind spot!)
	ADOTestHelpers::AttachCylinder(Host, TEXT("Dress_Floating"), 22.5, 40.0, 140.0, false);

	const FString StripPath = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentDataOpticsTests/multicomp_hover_strip.png"));
	FString WorstStripPath;
	FString WorstZoomPath;
	ADOTestHelpers::CleanTestFile(StripPath);
	ON_SCOPE_EXIT
	{
		ADOTestHelpers::CleanTestFile(StripPath);
		ADOTestHelpers::CleanTestFile(WorstStripPath);
		ADOTestHelpers::CleanTestFile(WorstZoomPath);
	};
	const ADO_NS::FActorMultiComponentReport Report = ADO_NS::RunActorMultiComponentDataOptics(
		Host, /*Resolution=*/192, /*bIncludeFourCanonicalViews=*/false, StripPath, /*MaxLayerSearchDepthCm=*/25.0f, /*HoverAlertThresholdMm=*/22.0f);
	WorstStripPath = Report.WorstDefectStripPngPath;
	WorstZoomPath = Report.WorstDefectZoomPngPath;

	TestEqual(TEXT("Detected 2 visible components"), Report.VisibleComponentCount, 2);
	TestTrue(TEXT("Widened Z-stack detects hovering floating pixels (> 45mm gap)"), Report.TotalHoveringFloatingPixels > 0);
	TestTrue(TEXT("Worst P95 hover clearance > 35 mm"), Report.WorstP95HoverClearanceMm > 35.0f);
	TestTrue(TEXT("Multi-component diagnostic strip PNG written"), !Report.DiagnosticStripPngPath.IsEmpty() && IFileManager::Get().FileExists(*Report.DiagnosticStripPngPath));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOContour3DSymmetryAndFaceMatcapTest,
	"AgentDataOptics.ContourSymmetry.3DMirrorAndFaceRoughness",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOContour3DSymmetryAndFaceMatcapTest::RunTest(const FString& Parameters)
{
	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("Preview world valid"), World);
	if (!World) return false;

	// Case 1: Clean symmetric humanoid column -> near-zero 3D mirror asymmetry
	AActor* SymHost = World->SpawnActor<AActor>();
	ADOTestHelpers::AttachCylinder(SymHost, TEXT("SymmetricBody"), 16.0, 0.0, 170.0, true);
	const ADO_NS::FContourAndSymmetryReport SymReport = ADO_NS::RunContourAndSymmetryDataOptics(SymHost, 192);
	TestTrue(TEXT("Symmetric mesh has low 3D mirror asymmetry (< 5 mm)"), SymReport.Surface3DMirrorAsymmetryP95Mm < 5.0f);
	TestTrue(TEXT("Symmetric mesh has high 2D bilateral IoU (> 0.90)"), SymReport.BilateralSilhouetteOverlapIoU > 0.90f);

	// Case 2: Lumpy, asymmetric face region -> elevated Face3DMirrorAsymmetryP95Mm & FaceLaplacianRoughnessP90Mm + Face ROI Matcap PNG
	AActor* AsymHost = World->SpawnActor<AActor>();
	ADOTestHelpers::AttachCylinder(AsymHost, TEXT("LumpyAsymmetricBody"), 16.0, 0.0, 170.0, true,
		[](double AngleRad, double ZFrac) -> double
		{
			if (ZFrac >= 0.80)
			{
				// Strong one-sided lump + high-frequency wobble in the head region
				const double OneSided = (FMath::Cos(AngleRad) > 0.0) ? (3.5 * FMath::Cos(AngleRad)) : 0.0;
				const double Lump = 1.4 * FMath::Sin(AngleRad * 7.0 + ZFrac * 45.0);
				return OneSided + Lump;
			}
			return 0.0;
		});

	const FString FaceMatcapPath = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentDataOpticsTests/face_roi_matcap_test.png"));
	ADOTestHelpers::CleanTestFile(FaceMatcapPath);
	ON_SCOPE_EXIT { ADOTestHelpers::CleanTestFile(FaceMatcapPath); };
	const ADO_NS::FContourAndSymmetryReport AsymReport = ADO_NS::RunContourAndSymmetryDataOptics(
		AsymHost, 192, FString(), FaceMatcapPath, 256);

	TestTrue(TEXT("Asymmetric lumpy face raises Face3DMirrorAsymmetryP95Mm (> 15 mm)"), AsymReport.Face3DMirrorAsymmetryP95Mm > 15.0f);
	TestTrue(TEXT("Lumpy face raises FaceLaplacianRoughnessP90Mm above symmetric baseline"), AsymReport.FaceLaplacianRoughnessP90Mm > SymReport.FaceLaplacianRoughnessP90Mm);
	TestTrue(TEXT("Face ROI glossy Matcap strip PNG written"), !AsymReport.FaceRoiMatcapStripPngPath.IsEmpty() && IFileManager::Get().FileExists(*AsymReport.FaceRoiMatcapStripPngPath));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOMeshStampAndStripTest,
	"AgentDataOptics.Mesh.StampAndDiagnosticStrip",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOMeshStampAndStripTest::RunTest(const FString& Parameters)
{
	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("Preview world valid"), World);
	if (!World) return false;

	AActor* Host = World->SpawnActor<AActor>();
	UDynamicMeshComponent* MeshComp = ADOTestHelpers::AttachCylinder(Host, TEXT("TestMesh"), 15.0, 0.0, 80.0, true);

	const FString StripPath = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentDataOpticsTests/mesh_strip_test.png"));
	ADOTestHelpers::CleanTestFile(StripPath);
	ON_SCOPE_EXIT { ADOTestHelpers::CleanTestFile(StripPath); };
	const ADO_NS::FMeshValidationStamp Stamp = ADO_NS::RunMeshDataOptics(
		MeshComp,
		FVector(0.0, 15.0, 40.0),
		FVector(0.0, 1.0, 0.0),
		12.0f,
		StripPath,
		FVector::ZeroVector,
		FRotator::ZeroRotator,
		28.0f,
		nullptr,
		192);

	TestTrue(TEXT("Mesh stamp evaluated > 0 vertices"), Stamp.RenderedVertexCount > 0);
	TestTrue(TEXT("Mesh stamp evaluated > 0 triangles"), Stamp.RenderedTriangleCount > 0);
	TestEqual(TEXT("Clean cylinder has 0 folded triangles"), Stamp.GpuFoldedOrDegenerateTriangleCount, 0);
	TestTrue(TEXT("Mesh diagnostic strip PNG written"), !Stamp.DiagnosticStripPngPath.IsEmpty() && IFileManager::Get().FileExists(*Stamp.DiagnosticStripPngPath));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOLevelGroundingSliceTest,
	"AgentDataOptics.LevelGrounding.GroundedVsFloatingVsSunk",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOLevelGroundingSliceTest::RunTest(const FString& Parameters)
{
	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("Preview world valid"), World);
	if (!World) return false;

	// Floor slab with top at Z = 0 cm
	AActor* Floor = World->SpawnActor<AActor>();
	ADOTestHelpers::AttachCylinder(Floor, TEXT("FloorSlab"), 400.0, -10.0, 0.0, true);

	// Grounded prop resting cleanly at Z = 0.2 cm (+2 mm) -> PASS
	AActor* Grounded = World->SpawnActor<AActor>();
	ADOTestHelpers::AttachCylinder(Grounded, TEXT("Prop_Grounded"), 20.0, 0.2, 50.0, true);
	Grounded->SetActorLocation(FVector(-120.0, 0.0, 0.0));

	// Floating prop hovering at Z = 12.0 cm (+120 mm > 15 mm bound) -> FAIL
	AActor* Floating = World->SpawnActor<AActor>();
	ADOTestHelpers::AttachCylinder(Floating, TEXT("Prop_Floating"), 20.0, 12.0, 62.0, true);
	Floating->SetActorLocation(FVector(0.0, 0.0, 0.0));

	// Sunk prop buried at Z = -8.0 cm (-80 mm < -25 mm bound) -> FAIL
	AActor* Sunk = World->SpawnActor<AActor>();
	ADOTestHelpers::AttachCylinder(Sunk, TEXT("Prop_Sunk"), 20.0, -8.0, 42.0, true);
	Sunk->SetActorLocation(FVector(120.0, 0.0, 0.0));

	const ADO_NS::FLevelGroundingReport GoodRep = ADO_NS::RunLevelGroundingDataOptics(World, { Grounded });
	TestTrue(TEXT("Grounded prop passes level grounding"), GoodRep.bPassed);
	TestEqual(TEXT("Grounded prop has 0 floating actors"), GoodRep.FloatingActorCount, 0);

	const FString StripPath = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentDataOpticsTests/level_grounding_strip.png"));
	ADOTestHelpers::CleanTestFile(StripPath);
	ON_SCOPE_EXIT { ADOTestHelpers::CleanTestFile(StripPath); };
	const ADO_NS::FLevelGroundingReport BadRep = ADO_NS::RunLevelGroundingDataOptics(World, { Grounded, Floating, Sunk }, 15.0f, 25.0f, 200.0f, StripPath);
	TestFalse(TEXT("Mixed scene with floating & sunk props fails"), BadRep.bPassed);
	TestEqual(TEXT("Detected exactly 1 floating prop"), BadRep.FloatingActorCount, 1);
	TestEqual(TEXT("Detected exactly 1 sunk prop"), BadRep.SunkActorCount, 1);
	TestTrue(TEXT("Worst floating gap > 100 mm"), BadRep.WorstFloatingGapMm > 100.0f);
	TestTrue(TEXT("Level grounding strip PNG written"), IFileManager::Get().FileExists(*BadRep.DiagnosticStripPngPath));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOUmgHudUltrawideSafeZoneTest,
	"AgentDataOptics.UmgHud.Ultrawide32x9SafeZoneAndWcag",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOUmgHudUltrawideSafeZoneTest::RunTest(const FString& Parameters)
{
	// 32:9 ultrawide canvas (640 x 180) -> centered 16:9 safe-zone is X in [160..480)
	const int32 W = 640, H = 180;

	// Case 1: Clean HUD entirely inside centered 16:9 safe-zone with crisp dark backing (passes Snow & Dungeon WCAG)
	TArray<FColor> CleanHud;
	CleanHud.Init(FColor(0, 0, 0, 0), W * H);
	for (int32 y = 40; y < 140; ++y)
	{
		for (int32 x = 220; x < 420; ++x)
		{
			CleanHud[y * W + x] = FColor(28, 34, 48, 255); // high contrast on snow, dark panel
		}
	}
	// Mix bright crisp text band inside safe-zone so mean WCAG passes both backdrops
	for (int32 y = 70; y < 110; ++y)
	{
		for (int32 x = 240; x < 400; ++x)
		{
			CleanHud[y * W + x] = FColor(235, 210, 120, 255);
		}
	}
	const ADO_NS::FUmgHudOpticsReport CleanRep = ADO_NS::RunUmgHudBufferDataOptics(CleanHud, W, H);
	TestTrue(TEXT("32:9 canvas recognized as ultrawide"), CleanRep.bIsUltrawideCanvas);
	TestFalse(TEXT("Centered HUD has 0 outer-wing leak"), CleanRep.bDetectedOuterWingSafeZoneLeak);
	TestTrue(TEXT("Centered 32:9 HUD passes"), CleanRep.bPassed);

	// Case 2: Minimap pinned to far-left outer wing (X in [10..90]) -> MUST FAIL ULTRAWIDE_OUTER_WING_SAFEZONE_LEAK
	TArray<FColor> LeakyHud = CleanHud;
	for (int32 y = 10; y < 80; ++y)
	{
		for (int32 x = 10; x < 90; ++x)
		{
			LeakyHud[y * W + x] = FColor(230, 230, 230, 255);
		}
	}
	const FString HudStrip = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentDataOpticsTests/umg_hud_leak_strip.png"));
	ADOTestHelpers::CleanTestFile(HudStrip);
	ON_SCOPE_EXIT { ADOTestHelpers::CleanTestFile(HudStrip); };
	const ADO_NS::FUmgHudOpticsReport LeakRep = ADO_NS::RunUmgHudBufferDataOptics(LeakyHud, W, H, nullptr, 0.005f, 3.0f, 2.0f, HudStrip);
	TestFalse(TEXT("Outer-wing pinned HUD fails"), LeakRep.bPassed);
	TestTrue(TEXT("Outer-wing safe-zone leak detected"), LeakRep.bDetectedOuterWingSafeZoneLeak);
	TestTrue(TEXT("HUD diagnostic PNG written"), IFileManager::Get().FileExists(*LeakRep.DiagnosticStripPngPath));

	// Case 3: Dark high-contrast panel (passes Snow backdrop) with unreadable low-contrast dark-grey text inside -> MUST FAIL HUD_LOW_INTERNAL_TEXT_CONTRAST
	TArray<FColor> MudTextHud;
	MudTextHud.Init(FColor(0, 0, 0, 0), W * H);
	for (int32 y = 40; y < 140; ++y)
	{
		for (int32 x = 220; x < 420; ++x)
		{
			MudTextHud[y * W + x] = FColor(28, 34, 48, 255);
		}
	}
	for (int32 y = 70; y < 110; ++y)
	{
		for (int32 x = 240; x < 400; ++x)
		{
			MudTextHud[y * W + x] = FColor(62, 66, 78, 255); // ~1.5:1 local contrast against dark panel -> unreadable!
		}
	}
	const ADO_NS::FUmgHudOpticsReport MudRep = ADO_NS::RunUmgHudBufferDataOptics(MudTextHud, W, H);
	TestFalse(TEXT("Low-contrast text on dark panel fails"), MudRep.bPassed);
	TestTrue(TEXT("Internal text low-contrast flag detected"), MudRep.bDetectedLowInternalTextContrast);
	TestEqual(TEXT("Failure code is HUD_LOW_INTERNAL_TEXT_CONTRAST"), MudRep.FailureCode, FString(TEXT("HUD_LOW_INTERNAL_TEXT_CONTRAST")));

	// Case 4 (H24 regression): Mixed crisp high-contrast border + low-contrast body text -> true P10 must still catch HUD_LOW_INTERNAL_TEXT_CONTRAST!
	TArray<FColor> MixedContrastHud = MudTextHud;
	for (int32 y = 44; y < 56; ++y)
	{
		for (int32 x = 235; x < 405; ++x)
		{
			MixedContrastHud[y * W + x] = FColor(245, 245, 245, 255); // Crisp ~14:1 title strip alongside unreadable body text
		}
	}
	const ADO_NS::FUmgHudOpticsReport MixedRep = ADO_NS::RunUmgHudBufferDataOptics(MixedContrastHud, W, H);
	TestFalse(TEXT("Crisp header must not mask unreadable body text (P10 check)"), MixedRep.bPassed);
	TestTrue(TEXT("Mixed contrast panel flags low internal text contrast"), MixedRep.bDetectedLowInternalTextContrast);
	TestEqual(TEXT("Mixed contrast failure code is HUD_LOW_INTERNAL_TEXT_CONTRAST"), MixedRep.FailureCode, FString(TEXT("HUD_LOW_INTERNAL_TEXT_CONTRAST")));

	// Case 5 (M21b regression): Non-empty missing hover PNG path must fail closed with HUD_HOVER_PNG_LOAD_FAILED
	const FString MissingHoverPng = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentDataOpticsTests/definitely_missing_hover.png"));
	ADOTestHelpers::CleanTestFile(MissingHoverPng);
	const ADO_NS::FUmgHudOpticsReport HoverMissingRep = ADO_NS::RunUmgHudPngDataOptics(HudStrip, MissingHoverPng);
	TestFalse(TEXT("Missing hover PNG fails closed"), HoverMissingRep.bPassed);
	TestEqual(TEXT("Missing hover PNG failure code"), HoverMissingRep.FailureCode, FString(TEXT("HUD_HOVER_PNG_LOAD_FAILED")));

	// Case 6: Mismatched hover buffer dimensions fail with HUD_HOVER_DIMENSION_MISMATCH
	TArray<FColor> WrongSizeHover;
	WrongSizeHover.Init(FColor(255, 255, 255, 255), 16);
	const ADO_NS::FUmgHudOpticsReport HoverMismatchRep = ADO_NS::RunUmgHudBufferDataOptics(CleanHud, W, H, &WrongSizeHover);
	TestFalse(TEXT("Mismatched hover buffer fails"), HoverMismatchRep.bPassed);
	TestEqual(TEXT("Mismatched hover failure code"), HoverMismatchRep.FailureCode, FString(TEXT("HUD_HOVER_DIMENSION_MISMATCH")));

	// Case 7: Opacity-only / highlight-only hover on identical geometry produces 0 px centroid shift and bounded HoverPixelDiffRatio <= 1.0
	TArray<FColor> HighlightHover = CleanHud;
	for (int32 y = 70; y < 110; ++y)
	{
		for (int32 x = 240; x < 300; ++x)
		{
			HighlightHover[y * W + x] = FColor(255, 255, 255, 180);
		}
	}
	const ADO_NS::FUmgHudOpticsReport HighlightHoverRep = ADO_NS::RunUmgHudBufferDataOptics(CleanHud, W, H, &HighlightHover);
	TestTrue(TEXT("Opacity-only hover highlight passes with zero layout jitter"), HighlightHoverRep.bPassed);
	TestTrue(TEXT("Opacity-only hover centroid shift <= 0.05 px"), HighlightHoverRep.HoverCentroidShiftPx <= 0.05f);
	TestTrue(TEXT("HoverPixelDiffRatio bounded in (0, 1]"), HighlightHoverRep.HoverPixelDiffRatio > 0.0f && HighlightHoverRep.HoverPixelDiffRatio <= 1.0f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOLocomotionLookdevVfxSlicesTest,
	"AgentDataOptics.RoadmapSlices.LocomotionLookdevAndVfx",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOLocomotionLookdevVfxSlicesTest::RunTest(const FString& Parameters)
{
	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("Preview world valid"), World);
	if (!World) return false;

	AActor* Host = World->SpawnActor<AActor>();
	UDynamicMeshComponent* Comp = ADOTestHelpers::AttachCylinder(Host, TEXT("StaticSubject"), 25.0, 0.0, 120.0, true);

	// 1. Locomotion/VAT on a static non-moving mesh must detect FROZEN_LOCOMOTION_OR_VAT
	const FString LocoPng = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentDataOpticsTests/locomotion_frozen.png"));
	ADOTestHelpers::CleanTestFile(LocoPng);
	ON_SCOPE_EXIT { ADOTestHelpers::CleanTestFile(LocoPng); };
	const ADO_NS::FLocomotionVatReport LocoRep = ADO_NS::RunLocomotionVatDataOptics(Comp, nullptr, 4, 0.5f, 0.5f, 120.0f, 45.0f, LocoPng);
	TestFalse(TEXT("Static mesh triggers frozen locomotion detection"), LocoRep.bPassed);
	TestTrue(TEXT("Frozen motion flag set"), LocoRep.bDetectedFrozenMotion);
	TestTrue(TEXT("Locomotion strip PNG written"), IFileManager::Get().FileExists(*LocoRep.DiagnosticStripPngPath));

	// 2. LumenLookdev 4-angle polar-included orbit software path evaluates foreground pixels & writes diagnostic strip
	const FString LookdevPng = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentDataOpticsTests/lumen_lookdev.png"));
	ADOTestHelpers::CleanTestFile(LookdevPng);
	const ADO_NS::FLumenLookdevReport LookdevRep = ADO_NS::RunLumenLookdevDataOptics(Host, 160, 0.20f, 0.15f, 0.05f, 0.12f, LookdevPng);
	ON_SCOPE_EXIT
	{
		ADOTestHelpers::CleanTestFile(LookdevPng);
		ADOTestHelpers::CleanTestFile(LookdevRep.WorstViewStripPngPath);
	};
	TestEqual(TEXT("LumenLookdev evaluated 4 polar-included orbit views"), LookdevRep.EvaluatedViewCount, 4);
	TestEqual(TEXT("LumenLookdev has 0 NaN fireflies"), LookdevRep.NanOrInfPixelCount, 0);
	TestTrue(TEXT("LumenLookdev captured > 0 foreground pixels"), LookdevRep.ForegroundPixelCount > 0);
	TestTrue(TEXT("LumenLookdev strip PNG written"), IFileManager::Get().FileExists(*LookdevRep.DiagnosticStripPngPath));

	// 3. Niagara/VFX optics validates bounded component and catches bounds explosion when limit is exceeded
	const FString VfxPng = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentDataOpticsTests/vfx_optics.png"));
	ADOTestHelpers::CleanTestFile(VfxPng);
	ON_SCOPE_EXIT { ADOTestHelpers::CleanTestFile(VfxPng); };
	const ADO_NS::FNiagaraVfxOpticsReport VfxOk = ADO_NS::RunNiagaraVfxDataOptics(Comp, 128, 5000.0f, 50.0f, 0.15f, VfxPng);
	TestTrue(TEXT("Bounded VFX component passes finite bounds check"), VfxOk.bPassed);
	TestTrue(TEXT("VFX diagnostic strip PNG written"), IFileManager::Get().FileExists(*VfxOk.DiagnosticStripPngPath));

	const ADO_NS::FNiagaraVfxOpticsReport VfxExplode = ADO_NS::RunNiagaraVfxDataOptics(Comp, 128, 10.0f);
	TestFalse(TEXT("Oversized VFX component triggers bounds explosion"), VfxExplode.bPassed);
	TestTrue(TEXT("Bounds explosion flag set"), VfxExplode.bDetectedBoundsExplosion);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADODiscoveryCapabilitiesTest,
	"AgentDataOptics.Discovery.CapabilitiesJsonAndQuickstart",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADODiscoveryCapabilitiesTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("UAgentDataOpticsSubsystem registered in Editor"), Sub);
	if (!Sub) return false;

	const FString CapsJson = Sub->GetAgentCapabilitiesJson();
	TestTrue(TEXT("Capabilities JSON is non-empty"), CapsJson.Len() > 200);

	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(CapsJson);
	TestTrue(TEXT("Capabilities JSON parses cleanly"), FJsonSerializer::Deserialize(Reader, Root) && Root.IsValid());
	if (Root.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* Lenses = nullptr;
		int32 ReflectedNonDiscoveryCount = 0;
		for (TFieldIterator<UFunction> FuncIt(Sub->GetClass(), EFieldIteratorFlags::ExcludeSuper); FuncIt; ++FuncIt)
		{
			const UFunction* Func = *FuncIt;
			if (!Func || !Func->HasAnyFunctionFlags(FUNC_BlueprintCallable))
			{
				continue;
			}
			const FName FuncName = Func->GetFName();
			if (FuncName == TEXT("GetAgentCapabilitiesJson") || FuncName == TEXT("GetAgentQuickstartGuide"))
			{
				continue;
			}
			++ReflectedNonDiscoveryCount;
		}
		TestTrue(TEXT("Capabilities JSON lists >= 40 lenses"), Root->TryGetArrayField(TEXT("lenses"), Lenses) && Lenses && Lenses->Num() >= 40);
		if (Lenses)
		{
			TestEqual(TEXT("Capabilities JSON lens count matches reflected non-discovery UFUNCTION count"), Lenses->Num(), ReflectedNonDiscoveryCount);
		}
		TestTrue(TEXT("Capabilities JSON includes audit_mesh_or_garment_topology"), CapsJson.Contains(TEXT("audit_mesh_or_garment_topology")));
		TestTrue(TEXT("Capabilities JSON includes audit_physics_asset_colliders"), CapsJson.Contains(TEXT("audit_physics_asset_colliders")));
		TestTrue(TEXT("Capabilities JSON includes physics_asset_optics slice"), CapsJson.Contains(TEXT("physics_asset_optics")));
		TestTrue(TEXT("Capabilities JSON includes audit_silhouette_and_trim_fidelity"), CapsJson.Contains(TEXT("audit_silhouette_and_trim_fidelity")));
		TestTrue(TEXT("Capabilities JSON includes silhouette_trim_optics slice"), CapsJson.Contains(TEXT("silhouette_trim_optics")));
		TestTrue(TEXT("Capabilities JSON includes audit_cloth_solver_and_sub_cloth_slip"), CapsJson.Contains(TEXT("audit_cloth_solver_and_sub_cloth_slip")));
		TestTrue(TEXT("Capabilities JSON includes cloth_solver_optics slice"), CapsJson.Contains(TEXT("cloth_solver_optics")));
		TestTrue(TEXT("Capabilities JSON includes inspect_asset_topology"), CapsJson.Contains(TEXT("inspect_asset_topology")));
		TestTrue(TEXT("Capabilities JSON includes render_asset_diagnostic_views"), CapsJson.Contains(TEXT("render_asset_diagnostic_views")));
		TestTrue(TEXT("Capabilities JSON includes compare_mesh_to_geometry_cache_optics"), CapsJson.Contains(TEXT("compare_mesh_to_geometry_cache_optics")));
		TestTrue(TEXT("Capabilities JSON includes compare_mesh_surface_deformation_optics"), CapsJson.Contains(TEXT("compare_mesh_surface_deformation_optics")));
		TestTrue(TEXT("Capabilities JSON includes render_data_optics_diagnostic_strip"), CapsJson.Contains(TEXT("render_data_optics_diagnostic_strip")));
		TestTrue(TEXT("Capabilities JSON includes capture_full_detail_showcase_screenshot"), CapsJson.Contains(TEXT("capture_full_detail_showcase_screenshot")));
		const TArray<TSharedPtr<FJsonValue>>* Quirks = nullptr;
		TestTrue(TEXT("Capabilities JSON includes python_and_rhi_quirks"), Root->TryGetArrayField(TEXT("python_and_rhi_quirks"), Quirks) && Quirks && Quirks->Num() >= 3);

		const TSharedPtr<FJsonObject>* OptPlugins = nullptr;
		TestTrue(TEXT("Capabilities JSON includes optional_plugins section"), Root->TryGetObjectField(TEXT("optional_plugins"), OptPlugins) && OptPlugins && (*OptPlugins).IsValid());
		if (OptPlugins && (*OptPlugins).IsValid())
		{
			bool bHairReported = false;
			bool bGeoReported = false;
			TestTrue(TEXT("optional_plugins has hair_strands_enabled"), (*OptPlugins)->TryGetBoolField(TEXT("hair_strands_enabled"), bHairReported));
			TestTrue(TEXT("optional_plugins has geometry_cache_enabled"), (*OptPlugins)->TryGetBoolField(TEXT("geometry_cache_enabled"), bGeoReported));
			TestEqual(TEXT("hair_strands_enabled matches live Groom backend"), bHairReported, ADO_NS::IsGroomBackendAvailable());
			TestEqual(TEXT("geometry_cache_enabled matches live GeoCache backend"), bGeoReported, ADO_NS::IsGeoCacheBackendAvailable());
		}

		const TSharedPtr<FJsonObject>* NativeMcp = nullptr;
		TestTrue(TEXT("Capabilities JSON includes native_ue59_mcp section"), Root->TryGetObjectField(TEXT("native_ue59_mcp"), NativeMcp) && NativeMcp && (*NativeMcp).IsValid());
		if (NativeMcp && (*NativeMcp).IsValid())
		{
			FString SkillKey;
			TestTrue(TEXT("native_ue59_mcp.skill_key is /Skills/AgentDataOptics"), (*NativeMcp)->TryGetStringField(TEXT("skill_key"), SkillKey) && SkillKey == TEXT("/Skills/AgentDataOptics"));
		}
	}

	// Verify graceful behavior when optional plugins are disabled
	if (!ADO_NS::IsGroomBackendAvailable())
	{
		const FADOGroomValidationReport GroomFallback = Sub->InspectGroomDataOptics(nullptr);
		TestTrue(TEXT("Disabled Groom lens reports GROOM_PLUGIN_NOT_ENABLED"), GroomFallback.SummaryLog.Contains(TEXT("GROOM_PLUGIN_NOT_ENABLED")));
		const FADOGroomBindingAuditReport GroomBindFallback = Sub->AuditGroomCardBindingAndRbfHealth(nullptr);
		TestFalse(TEXT("Disabled Groom binding audit fails cleanly"), GroomBindFallback.bPassed);
		TestTrue(TEXT("Disabled Groom binding audit emits GROOM_PLUGIN_NOT_ENABLED"), GroomBindFallback.FailureCodes.Contains(TEXT("GROOM_PLUGIN_NOT_ENABLED")));
	}
	TestTrue(TEXT("Capabilities lists audit_groom_card_binding_and_rbf_health"), CapsJson.Contains(TEXT("audit_groom_card_binding_and_rbf_health")));
	TestTrue(TEXT("Capabilities lists auto_fix_meta_human_medium_groom_card_binding"), CapsJson.Contains(TEXT("auto_fix_meta_human_medium_groom_card_binding")));
	TestTrue(TEXT("Capabilities lists audit_meta_human_face_body_pose_drift"), CapsJson.Contains(TEXT("audit_meta_human_face_body_pose_drift")));
	TestTrue(TEXT("Capabilities lists auto_fix_meta_human_whole_rig_head_pose"), CapsJson.Contains(TEXT("auto_fix_meta_human_whole_rig_head_pose")));
	TestTrue(TEXT("Capabilities lists audit_uaf_meta_human_editor_pose"), CapsJson.Contains(TEXT("audit_uaf_meta_human_editor_pose")));
	TestTrue(TEXT("Capabilities lists auto_fix_uaf_meta_human_editor_pose"), CapsJson.Contains(TEXT("auto_fix_uaf_meta_human_editor_pose")));
	TestTrue(TEXT("Capabilities lists audit_skeletal_bone_stretch_and_proportions"), CapsJson.Contains(TEXT("audit_skeletal_bone_stretch_and_proportions")));
	TestTrue(TEXT("Capabilities lists pose_integrity slice"), CapsJson.Contains(TEXT("pose_integrity")));
	if (!ADO_NS::IsGeoCacheBackendAvailable())
	{
		const FADOGeometryCacheRmseReport GeoFallback = Sub->CompareMeshToGeometryCacheOptics(nullptr, nullptr);
		TestEqual(TEXT("Disabled GeoCache lens reports GEOCACHE_PLUGIN_NOT_ENABLED"), GeoFallback.FailureCode, FString(TEXT("GEOCACHE_PLUGIN_NOT_ENABLED")));
	}

	const FString Guide = Sub->GetAgentQuickstartGuide();
	TestTrue(TEXT("Quickstart guide contains subsystem call"), Guide.Contains(TEXT("AgentDataOpticsSubsystem")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOSeamDiffAndFullSphereTest,
	"AgentDataOptics.Core.SeamDifferentialAndFullSphere",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOSeamDiffAndFullSphereTest::RunTest(const FString& Parameters)
{
	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("Preview world valid"), World);
	if (!World) return false;

	// 1. Welded open-ended Body (Z=0..60) + Head (Z=60..100) cylinder seam -> PASS
	AActor* WeldedHost = World->SpawnActor<AActor>();
	UDynamicMeshComponent* BodyClean = ADOTestHelpers::AttachCylinder(WeldedHost, TEXT("Body"), 12.0, 0.0, 60.0, false);
	UDynamicMeshComponent* FaceClean = ADOTestHelpers::AttachCylinder(WeldedHost, TEXT("Face"), 12.0, 60.0, 100.0, false);
	const FString CleanSeamPng = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentDataOpticsTests/seam_clean.png"));
	ADOTestHelpers::CleanTestFile(CleanSeamPng);
	ON_SCOPE_EXIT { ADOTestHelpers::CleanTestFile(CleanSeamPng); };
	const ADO_NS::FModularSeamDifferentialReport CleanSeam = ADO_NS::RunModularSeamDifferentialOptics(BodyClean, FaceClean, 160, CleanSeamPng, false);
	TestTrue(TEXT("Welded seam pairs boundary vertices"), CleanSeam.PairedSeamVertexCount >= 16);
	TestTrue(TEXT("Welded seam has near-zero 3D gap (<= 0.2 mm)"), CleanSeam.VramPositionGapP95Mm <= 0.2f);
	TestTrue(TEXT("Welded seam has near-zero normal divergence (<= 2 deg)"), CleanSeam.VramNormalDivergenceP95Deg <= 2.0f);
	TestTrue(TEXT("Welded seam passes differential audit"), CleanSeam.bPassed);
	TestTrue(TEXT("Welded seam PNG written"), IFileManager::Get().FileExists(*CleanSeam.DiagnosticStripPngPath));

	// 2. Gapped seam (Face lifted +5 mm = +0.5 cm) -> MUST FAIL SEAM_GEOMETRY_CRACK
	AActor* GapHost = World->SpawnActor<AActor>();
	UDynamicMeshComponent* BodyGap = ADOTestHelpers::AttachCylinder(GapHost, TEXT("Body"), 12.0, 0.0, 60.0, false);
	UDynamicMeshComponent* FaceGap = ADOTestHelpers::AttachCylinder(GapHost, TEXT("Face"), 12.0, 60.5, 100.5, false);
	const ADO_NS::FModularSeamDifferentialReport GapSeam = ADO_NS::RunModularSeamDifferentialOptics(BodyGap, FaceGap, 160, TEXT(""), false);
	TestFalse(TEXT("5 mm gapped seam fails"), GapSeam.bPassed);
	TestTrue(TEXT("Gapped seam measures ~5 mm P95 gap"), GapSeam.VramPositionGapP95Mm >= 4.0f);
	TestEqual(TEXT("Gapped seam primary cause is SEAM_GEOMETRY_CRACK"), GapSeam.PrimarySeamCause, FString(TEXT("SEAM_GEOMETRY_CRACK")));

	// 3. Normal-discontinuity seam (0.000 mm position gap, Face normals tilted 35 deg upward) -> MUST FAIL SEAM_NORMAL_DISCONTINUITY
	AActor* NormHost = World->SpawnActor<AActor>();
	UDynamicMeshComponent* BodyNorm = ADOTestHelpers::AttachCylinder(NormHost, TEXT("Body"), 12.0, 0.0, 60.0, false);
	UDynamicMeshComponent* FaceNorm = ADOTestHelpers::AttachCylinder(NormHost, TEXT("Face"), 12.0, 60.0, 100.0, false);
	if (UE::Geometry::FDynamicMesh3* FaceMesh = FaceNorm->GetMesh())
	{
		for (int32 VId : FaceMesh->VertexIndicesItr())
		{
			const FVector3f N = FaceMesh->GetVertexNormal(VId);
			const FVector3f Tilted = (FVector3f(N.X, N.Y, 0.7f)).GetSafeNormal();
			FaceMesh->SetVertexNormal(VId, Tilted);
		}
		FaceNorm->NotifyMeshUpdated();
	}
	const ADO_NS::FModularSeamDifferentialReport NormSeam = ADO_NS::RunModularSeamDifferentialOptics(BodyNorm, FaceNorm, 160, TEXT(""), false);
	TestFalse(TEXT("0 mm gap with 35 deg split normal fails"), NormSeam.bPassed);
	TestTrue(TEXT("0 mm gap preserved (<= 0.2 mm)"), NormSeam.VramPositionGapP95Mm <= 0.2f);
	TestTrue(TEXT("Normal divergence >= 25 deg detected"), NormSeam.VramNormalDivergenceP95Deg >= 25.0f);
	TestEqual(TEXT("Primary cause is SEAM_NORMAL_DISCONTINUITY"), NormSeam.PrimarySeamCause, FString(TEXT("SEAM_NORMAL_DISCONTINUITY")));

	// 4. RunMeshFourAngleDataOptics -> evaluates 4 complementary views and writes all 4 strips
	const FString FourDir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentDataOpticsTests/four_angle"));
	ADOTestHelpers::CleanTestDir(FourDir);
	ON_SCOPE_EXIT { ADOTestHelpers::CleanTestDir(FourDir); };
	const ADO_NS::FFourAngleMeshReport FourRep = ADO_NS::RunMeshFourAngleDataOptics(
		BodyClean, FVector(0.0, 0.0, 30.0), FVector(0.0, 1.0, 0.0), 16.0f, FourDir, TEXT("cyl"), 28.0f, nullptr, 160);
	TestTrue(TEXT("FourAngleMesh passes on clean cylinder"), FourRep.bPassed);
	TestEqual(TEXT("FourAngleMesh evaluated 4 views"), FourRep.EvaluatedViewCount, 4);
	TestTrue(TEXT("Front strip written"), IFileManager::Get().FileExists(*FourRep.FrontStripPngPath));
	TestTrue(TEXT("Side strip written"), IFileManager::Get().FileExists(*FourRep.SideStripPngPath));
	TestTrue(TEXT("Overhead strip written"), IFileManager::Get().FileExists(*FourRep.OverheadStripPngPath));
	TestTrue(TEXT("UnderView strip written"), IFileManager::Get().FileExists(*FourRep.UnderViewStripPngPath));

	// 5. Full 8-angle sphere MultiComponent sweep + automatic off-axis worst-view surfacing
	AActor* SphereHost = World->SpawnActor<AActor>();
	ADOTestHelpers::AttachCylinder(SphereHost, TEXT("Body"), 14.0, 0.0, 120.0, true);
	// Shirt fits cleanly in front (+Y), but balloons +4.5 cm on the Back (-Y) -> Back view must auto-surface!
	ADOTestHelpers::AttachCylinder(SphereHost, TEXT("Shirt"), 14.5, 20.0, 100.0, false,
		[](double AngleRad, double) -> double { return (FMath::Sin(AngleRad) < -0.2) ? 4.5 : 0.0; });
	const FString SpherePng = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentDataOpticsTests/sphere_mc.png"));
	ADOTestHelpers::CleanTestFile(SpherePng);
	const ADO_NS::FActorMultiComponentReport SphereRep = ADO_NS::RunActorMultiComponentDataOptics(SphereHost, 160, true, SpherePng, 25.0f, 22.0f);
	ON_SCOPE_EXIT
	{
		ADOTestHelpers::CleanTestFile(SpherePng);
		ADOTestHelpers::CleanTestFile(SphereRep.WorstDefectStripPngPath);
		ADOTestHelpers::CleanTestFile(SphereRep.WorstDefectZoomPngPath);
	};
	TestEqual(TEXT("MultiComponent evaluated full 8-angle sphere"), SphereRep.EvaluatedViewCount, 8);
	TestTrue(TEXT("Off-axis hover detected on full sphere"), SphereRep.TotalHoveringFloatingPixels > 0);
	TestTrue(TEXT("WorstDefectViewName populated"), !SphereRep.WorstDefectViewName.IsEmpty());
	TestTrue(TEXT("Auto worst-offender strip PNG emitted for non-Front defect"), !SphereRep.WorstDefectStripPngPath.IsEmpty() && IFileManager::Get().FileExists(*SphereRep.WorstDefectStripPngPath));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOAutoFixModularCharacterSeamsTest,
	"AgentDataOptics.Core.AutoFixModularCharacterSeams",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOAutoFixModularCharacterSeamsTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("UAgentDataOpticsSubsystem registered in Editor"), Sub);
	if (!Sub) return false;

	auto BuildOpenSkelCylinder = [](const FString& Name, USkeleton* SharedSkel, float RadiusCm, float ZMinCm, float ZMaxCm, float NormalZTilt, int32 BoneIndex) -> USkeletalMesh*
	{
		USkeletalMesh* Mesh = NewObject<USkeletalMesh>(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), USkeletalMesh::StaticClass(), FName(*Name)), RF_Transient);
		Mesh->SetSkeleton(SharedSkel);
		Mesh->GetRefSkeleton() = SharedSkel->GetReferenceSkeleton();
		Mesh->CalculateInvRefMatrices();
		Mesh->GetMaterials().Add(FSkeletalMaterial(UMaterial::GetDefaultMaterial(MD_Surface), true, false, TEXT("Skin"), TEXT("Skin")));
		FSkeletalMeshLODInfo& LodInfo = Mesh->AddLODInfo();
		LodInfo.BuildSettings.bRecomputeNormals = false;
		LodInfo.BuildSettings.bRecomputeTangents = false;
		// UE 5.9 FSkeletalMeshOptimizationSettings defaults NumOfTrianglesPercentage to 0.5f, which triggers inline
		// simplification on LOD 0 and wipes procedural morph targets / exact topology unless set to 1.0f!
		LodInfo.ReductionSettings.NumOfTrianglesPercentage = 1.0f;
		LodInfo.ReductionSettings.NumOfVertPercentage = 1.0f;
		if (FSkeletalMeshModel* ImportedModel = Mesh->GetImportedModel())
		{
			if (ImportedModel->LODModels.Num() == 0)
			{
				ImportedModel->LODModels.Add(new FSkeletalMeshLODModel());
			}
		}

		FMeshDescription MD;
		FSkeletalMeshAttributes Attrs(MD);
		Attrs.Register();
		{
			const FReferenceSkeleton& Ref = Mesh->GetRefSkeleton();
			auto BNames = Attrs.GetBoneNames();
			auto BParents = Attrs.GetBoneParentIndices();
			auto BPoses = Attrs.GetBonePoses();
			for (int32 b = 0; b < Ref.GetRawBoneNum(); ++b)
			{
				const FBoneID BID = Attrs.CreateBone();
				BNames[BID] = Ref.GetBoneName(b);
				BParents[BID] = Ref.GetRawParentIndex(b);
				BPoses[BID] = Ref.GetRawRefBonePose()[b];
			}
		}
		const FPolygonGroupID PG = MD.CreatePolygonGroup();
		Attrs.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("Skin");
		TVertexAttributesRef<FVector3f> VPos = MD.GetVertexPositions();
		FSkinWeightsVertexAttributesRef VSW = Attrs.GetVertexSkinWeights();
		TVertexInstanceAttributesRef<FVector3f> INorm = Attrs.GetVertexInstanceNormals();
		TVertexInstanceAttributesRef<FVector3f> ITan = Attrs.GetVertexInstanceTangents();
		TVertexInstanceAttributesRef<FVector2f> IUV = Attrs.GetVertexInstanceUVs();
		IUV.SetNumChannels(1);
		const UE::AnimationCore::FBoneWeights AssignedW = UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(static_cast<FBoneIndexType>(BoneIndex), 1.0f) });

		constexpr int32 Rings = 12;
		constexpr int32 Segs = 24;
		TArray<FVertexID> Grid;
		Grid.SetNum((Rings + 1) * Segs);
		for (int32 r = 0; r <= Rings; ++r)
		{
			const float Z = FMath::Lerp(ZMinCm, ZMaxCm, static_cast<float>(r) / static_cast<float>(Rings));
			for (int32 s = 0; s < Segs; ++s)
			{
				const float Ang = (2.0f * PI * static_cast<float>(s)) / static_cast<float>(Segs);
				const FVertexID VID = MD.CreateVertex();
				VPos[VID] = FVector3f(RadiusCm * FMath::Cos(Ang), RadiusCm * FMath::Sin(Ang), Z);
				VSW.Set(VID, AssignedW);
				Grid[r * Segs + s] = VID;
			}
		}
		for (int32 r = 0; r < Rings; ++r)
		{
			for (int32 s = 0; s < Segs; ++s)
			{
				const int32 NextS = (s + 1) % Segs;
				auto MkI = [&](FVertexID V)
				{
					const FVertexInstanceID Inst = MD.CreateVertexInstance(V);
					const FVector3f P = VPos[V];
					const FVector3f RadN = FVector3f(P.X, P.Y, 0.0f).GetSafeNormal();
					INorm[Inst] = FVector3f(RadN.X, RadN.Y, NormalZTilt).GetSafeNormal();
					ITan[Inst] = FVector3f(-RadN.Y, RadN.X, 0.0f).GetSafeNormal();
					IUV.Set(Inst, 0, FVector2f(0.5f, 0.5f));
					return Inst;
				};
				// UE LH front-face winding: Cross(P2 - P0, P1 - P0) points radially outward (+R).
				MD.CreateTriangle(PG, { MkI(Grid[r * Segs + s]), MkI(Grid[(r + 1) * Segs + NextS]), MkI(Grid[r * Segs + NextS]) });
				MD.CreateTriangle(PG, { MkI(Grid[r * Segs + s]), MkI(Grid[(r + 1) * Segs + s]), MkI(Grid[(r + 1) * Segs + NextS]) });
			}
		}
		Mesh->CreateMeshDescription(0, MoveTemp(MD));
		Mesh->CommitMeshDescription(0);
		Mesh->Build();
		FAssetCompilingManager::Get().FinishAllCompilation();
		return Mesh;
	};

	TStrongObjectPtr<USkeleton> SharedSkel(NewObject<USkeleton>(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), USkeleton::StaticClass(), TEXT("ADO_SeamFixTest_Skel")), RF_Transient));
	{
		FReferenceSkeletonModifier Mod(SharedSkel.Get());
		Mod.Add(FMeshBoneInfo(TEXT("root"), TEXT("root"), INDEX_NONE), FTransform::Identity);
		Mod.Add(FMeshBoneInfo(TEXT("neck_01"), TEXT("neck_01"), 0), FTransform(FVector(0.0, 0.0, 60.0)));
	}

	// Body ends at Z=60.0 cm (weighted to root=0), Face starts at Z=60.4 cm (+4 mm crack!, weighted to neck_01=1) with +0.7 Z normal tilt (~35 deg normal kink!)
	TStrongObjectPtr<USkeletalMesh> BodyMesh(BuildOpenSkelCylinder(TEXT("ADO_SeamFixTest_Body"), SharedSkel.Get(), 12.0f, 0.0f, 60.0f, 0.0f, 0));
	TStrongObjectPtr<USkeletalMesh> FaceMesh(BuildOpenSkelCylinder(TEXT("ADO_SeamFixTest_Face"), SharedSkel.Get(), 12.0f, 60.4f, 100.0f, 0.7f, 1));

	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	AActor* Actor = Scene.GetWorld()->SpawnActor<AActor>();
	USkeletalMeshComponent* BodyComp = NewObject<USkeletalMeshComponent>(Actor, TEXT("Body"));
	BodyComp->SetSkeletalMesh(BodyMesh.Get());
	BodyComp->bCastContactShadow = true;
	Actor->SetRootComponent(BodyComp);
	BodyComp->RegisterComponent();
	BodyComp->InitAnim(true);
	BodyComp->RefreshBoneTransforms();

	USkeletalMeshComponent* FaceComp = NewObject<USkeletalMeshComponent>(Actor, TEXT("Face"));
	FaceComp->SetSkeletalMesh(FaceMesh.Get());
	FaceComp->bCastContactShadow = true;
	FaceComp->SetupAttachment(BodyComp);
	FaceComp->RegisterComponent();
	FaceComp->InitAnim(true);
	FaceComp->RefreshBoneTransforms();

	// 1. BEFORE fix: fails with ~4 mm crack and ~35 deg normal divergence
	const FADOModularSeamDifferentialReport BeforeRep = Sub->RunModularSeamDifferentialOptics(BodyComp, FaceComp, 160, TEXT(""), true);
	TestFalse(TEXT("Unfixed 4mm-gapped + 35deg-kinked seam fails differential audit"), BeforeRep.bPassed);
	TestTrue(TEXT("Before gap >= 3.5 mm"), BeforeRep.VramPositionGapP95Mm >= 3.5f);
	TestTrue(TEXT("Before normal divergence >= 25 deg"), BeforeRep.VramNormalDivergenceP95Deg >= 25.0f);

	// Flip bRecomputeNormals = true before calling AutoFix (M24d) so we verify AutoFix locks it back to false!
	BodyMesh->GetLODInfo(0)->BuildSettings.bRecomputeNormals = true;
	FaceMesh->GetLODInfo(0)->BuildSettings.bRecomputeNormals = true;

	// 2. Apply native C++ AutoFixModularCharacterSeams
	const FADOModularSeamFixReport FixRep = Sub->AutoFixModularCharacterSeams(
		BodyComp, FaceComp, true, true, true, true, true, 25.0f, 3.0f, false);
	TestTrue(TEXT("AutoFixModularCharacterSeams succeeds"), FixRep.bSuccess);
	TestEqual(TEXT("Welded 1 LOD"), FixRep.WeldedLodCount, 1);
	TestTrue(TEXT("Closed >= 3.5 mm gap"), FixRep.MaxClosedPositionGapMm >= 3.5f);
	TestTrue(TEXT("Copied seam skin weights onto >= 24 Body seam vertices"), FixRep.TotalCopiedSkinWeightVertices >= 24);
	TestFalse(TEXT("Body bCastContactShadow disabled"), BodyComp->bCastContactShadow);
	TestFalse(TEXT("Face bCastContactShadow disabled"), FaceComp->bCastContactShadow);
	TestFalse(TEXT("Body LOD0 bRecomputeNormals locked false"), BodyMesh->GetLODInfo(0)->BuildSettings.bRecomputeNormals);
	TestFalse(TEXT("Face LOD0 bRecomputeNormals locked false"), FaceMesh->GetLODInfo(0)->BuildSettings.bRecomputeNormals);

	// Verify Body seam ring vertices actually received neck_01 (bone index 1) skin weight from Face
	const FMeshDescription* BodyMD = BodyMesh->GetMeshDescription(0);
	TestNotNull(TEXT("Body LOD0 MeshDescription exists after AutoFix"), BodyMD);
	if (BodyMD)
	{
		const FSkeletalMeshConstAttributes BodyAttrs(*BodyMD);
		const TVertexAttributesConstRef<FVector3f> BPos = BodyMD->GetVertexPositions();
		const FSkinWeightsVertexAttributesConstRef BSW = BodyAttrs.GetVertexSkinWeights();
		int32 NeckWeightedSeamVerts = 0;
		for (const FVertexID VID : BodyMD->Vertices().GetElementIDs())
		{
			if (BPos[VID].Z >= 60.2f)
			{
				const FVertexBoneWeightsConst View = BSW.Get(VID);
				for (int32 i = 0; i < View.Num(); ++i)
				{
					if (View[i].GetBoneIndex() == 1 && View[i].GetWeight() >= 0.9f)
					{
						++NeckWeightedSeamVerts;
						break;
					}
				}
			}
		}
		TestTrue(TEXT("Body top seam ring inherited neck_01 skin weight (>= 24 verts)"), NeckWeightedSeamVerts >= 24);
	}

	// 3. AFTER fix: gap <= 0.1 mm, normal divergence <= 1 deg, and audit PASSES!
	const FADOModularSeamDifferentialReport AfterRep = Sub->RunModularSeamDifferentialOptics(BodyComp, FaceComp, 160, TEXT(""), true);
	TestTrue(TEXT("Fixed seam passes differential audit"), AfterRep.bPassed);
	TestTrue(TEXT("After gap <= 0.1 mm"), AfterRep.VramPositionGapP95Mm <= 0.1f);
	TestTrue(TEXT("After normal divergence <= 1.0 deg"), AfterRep.VramNormalDivergenceP95Deg <= 1.0f);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOTopologyAuditInspectAndViewsTest,
	"AgentDataOptics.Topology.Stage0AuditAssetInspectAndDiagViews",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOTopologyAuditInspectAndViewsTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("UAgentDataOpticsSubsystem registered"), Sub);
	if (!Sub) return false;

	auto BuildTestGridStaticMesh = [](const FString& Name, bool bCollapseUV, bool bInjectUnweldedSeamAndSpike) -> UStaticMesh*
	{
		UStaticMesh* SM = NewObject<UStaticMesh>(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), FName(*Name)), RF_Transient);
		SM->GetStaticMaterials().Add(FStaticMaterial(UMaterial::GetDefaultMaterial(MD_Surface), TEXT("MainMat"), TEXT("MainMat")));
		SM->SetNumSourceModels(1);
		FMeshDescription MD;
		FStaticMeshAttributes Attrs(MD);
		Attrs.Register();
		const FPolygonGroupID PG = MD.CreatePolygonGroup();
		Attrs.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("MainMat");
		TVertexAttributesRef<FVector3f> VPos = MD.GetVertexPositions();
		TVertexInstanceAttributesRef<FVector3f> INorm = Attrs.GetVertexInstanceNormals();
		TVertexInstanceAttributesRef<FVector2f> IUV = Attrs.GetVertexInstanceUVs();
		IUV.SetNumChannels(1);

		constexpr int32 N = 8;
		constexpr float StepCm = 2.0f;
		TArray<FVertexID> Grid;
		Grid.SetNum((N + 1) * (N + 1));
		for (int32 y = 0; y <= N; ++y)
		{
			for (int32 x = 0; x <= N; ++x)
			{
				const FVertexID V = MD.CreateVertex();
				float Z = 0.0f;
				if (bInjectUnweldedSeamAndSpike && x == N / 2 && y == N / 2)
				{
					Z = 12.0f; // Steep > 70 deg isolated spike (> 2.5x median edge)
				}
				VPos[V] = FVector3f((x - N * 0.5f) * StepCm, (y - N * 0.5f) * StepCm, Z);
				Grid[y * (N + 1) + x] = V;
			}
		}

		// Optional unwelded sewing-panel duplicate vertices along center column (0.01 cm split)
		TArray<FVertexID> RightColDup;
		if (bInjectUnweldedSeamAndSpike)
		{
			RightColDup.SetNum(N + 1);
			for (int32 y = 0; y <= N; ++y)
			{
				const FVertexID Dup = MD.CreateVertex();
				VPos[Dup] = VPos[Grid[y * (N + 1) + (N / 2)]] + FVector3f(0.01f, 0.0f, 0.0f);
				RightColDup[y] = Dup;
			}
		}

		auto MkI = [&](FVertexID V, int32 gx, int32 gy)
		{
			const FVertexInstanceID I = MD.CreateVertexInstance(V);
			INorm[I] = FVector3f(0.0f, 0.0f, 1.0f);
			IUV.Set(I, 0, bCollapseUV ? FVector2f(0.5f, 0.5f) : FVector2f(static_cast<float>(gx) / N, static_cast<float>(gy) / N));
			return I;
		};

		for (int32 y = 0; y < N; ++y)
		{
			for (int32 x = 0; x < N; ++x)
			{
				const FVertexID V00 = (bInjectUnweldedSeamAndSpike && x == N / 2) ? RightColDup[y] : Grid[y * (N + 1) + x];
				const FVertexID V10 = Grid[y * (N + 1) + (x + 1)];
				const FVertexID V01 = (bInjectUnweldedSeamAndSpike && x == N / 2) ? RightColDup[y + 1] : Grid[(y + 1) * (N + 1) + x];
				const FVertexID V11 = Grid[(y + 1) * (N + 1) + (x + 1)];
				// UE LH front-face winding: Cross(P2 - P0, P1 - P0) points along +Z matching INorm.
				MD.CreateTriangle(PG, { MkI(V00, x, y), MkI(V11, x + 1, y + 1), MkI(V10, x + 1, y) });
				MD.CreateTriangle(PG, { MkI(V00, x, y), MkI(V01, x, y + 1), MkI(V11, x + 1, y + 1) });
			}
		}

		SM->CreateMeshDescription(0, MoveTemp(MD));
		SM->CommitMeshDescription(0);
		SM->Build(true);
		return SM;
	};

	TStrongObjectPtr<UStaticMesh> CleanSM(BuildTestGridStaticMesh(TEXT("ADO_TopoTest_Clean"), false, false));
	TStrongObjectPtr<UStaticMesh> DirtySM(BuildTestGridStaticMesh(TEXT("ADO_TopoTest_Dirty"), true, true));

	// 1. Clean mesh audit
	const FADOMeshTopologyAuditReport CleanAudit = Sub->AuditMeshOrGarmentTopology(CleanSM.Get());
	TestTrue(TEXT("Clean audit succeeded"), CleanAudit.bSuccess);
	TestTrue(TEXT("Clean audit passed"), CleanAudit.bPassed);
	TestEqual(TEXT("Clean mesh has 0 unwelded seam verts"), CleanAudit.UnweldedPanelSeamVertCount, 0);
	TestFalse(TEXT("Clean mesh UV0 is unwrapped"), CleanAudit.bHasConstantOrCollapsedUV0);
	TestEqual(TEXT("Clean mesh has 0 isolated spikes"), CleanAudit.IsolatedSpikeVertCount, 0);
	TestEqual(TEXT("Clean open grid has 32 raw open boundary edges"), CleanAudit.RawOpenBoundaryEdgeCount, 32);
	TestFalse(TEXT("Clean single-wall grid has no watertight folded rims"), CleanAudit.bHasWatertightFoldedRims);
	TestEqual(TEXT("Clean single-wall grid has 0 watertight fold-rim edges"), CleanAudit.WatertightFoldRimEdgeCount, 0);

	// 1b. Watertight double-walled garment tube (outer wall + 2 mm inner wall closed cleanly along top/bottom rolled rims)
	{
		UStaticMesh* DoubleWallSM = NewObject<UStaticMesh>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), TEXT("ADO_TopoTest_WatertightDoubleWall")),
			RF_Transient);
		DoubleWallSM->GetStaticMaterials().Add(FStaticMaterial(UMaterial::GetDefaultMaterial(MD_Surface), TEXT("MainMat"), TEXT("MainMat")));
		DoubleWallSM->SetNumSourceModels(1);
		FMeshDescription MD;
		FStaticMeshAttributes Attrs(MD);
		Attrs.Register();
		const FPolygonGroupID PG = MD.CreatePolygonGroup();
		Attrs.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("MainMat");
		TVertexAttributesRef<FVector3f> VPos = MD.GetVertexPositions();
		TVertexInstanceAttributesRef<FVector3f> INorm = Attrs.GetVertexInstanceNormals();
		TVertexInstanceAttributesRef<FVector2f> IUV = Attrs.GetVertexInstanceUVs();
		IUV.SetNumChannels(1);

		constexpr int32 Segs = 24;
		constexpr int32 Rings = 6;
		constexpr float ROuter = 14.0f;
		constexpr float RInner = 13.8f; // 2 mm double-wall offset
		constexpr float ZBot = 90.0f;
		constexpr float ZTop = 130.0f;
		TArray<FVertexID> OuterV, InnerV;
		OuterV.SetNum((Rings + 1) * Segs);
		InnerV.SetNum((Rings + 1) * Segs);
		for (int32 r = 0; r <= Rings; ++r)
		{
			const float Z = FMath::Lerp(ZBot, ZTop, static_cast<float>(r) / static_cast<float>(Rings));
			for (int32 s = 0; s < Segs; ++s)
			{
				const float Ang = (2.0f * PI * static_cast<float>(s)) / static_cast<float>(Segs);
				const float C = FMath::Cos(Ang);
				const float S = FMath::Sin(Ang);
				const FVertexID VO = MD.CreateVertex();
				VPos[VO] = FVector3f(ROuter * C, ROuter * S, Z);
				OuterV[r * Segs + s] = VO;

				const FVertexID VI = MD.CreateVertex();
				VPos[VI] = FVector3f(RInner * C, RInner * S, Z);
				InnerV[r * Segs + s] = VI;
			}
		}

		auto MkI = [&](FVertexID V, const FVector3f& N, float u, float v)
		{
			const FVertexInstanceID I = MD.CreateVertexInstance(V);
			INorm[I] = N.GetSafeNormal();
			IUV.Set(I, 0, FVector2f(u, v));
			return I;
		};

		for (int32 r = 0; r < Rings; ++r)
		{
			const float v0 = static_cast<float>(r) / static_cast<float>(Rings);
			const float v1 = static_cast<float>(r + 1) / static_cast<float>(Rings);
			for (int32 s = 0; s < Segs; ++s)
			{
				const int32 ns = (s + 1) % Segs;
				const float u0 = static_cast<float>(s) / static_cast<float>(Segs);
				const float u1 = static_cast<float>(s + 1) / static_cast<float>(Segs);
				const float Ang0 = (2.0f * PI * static_cast<float>(s)) / static_cast<float>(Segs);
				const float Ang1 = (2.0f * PI * static_cast<float>(ns)) / static_cast<float>(Segs);
				const FVector3f N0(FMath::Cos(Ang0), FMath::Sin(Ang0), 0.0f);
				const FVector3f N1(FMath::Cos(Ang1), FMath::Sin(Ang1), 0.0f);

				// Outer wall (outward +N): Cross(P2-P0, P1-P0) points +N
				const FVertexID OA = OuterV[r * Segs + s];
				const FVertexID OB = OuterV[r * Segs + ns];
				const FVertexID OC = OuterV[(r + 1) * Segs + ns];
				const FVertexID OD = OuterV[(r + 1) * Segs + s];
				MD.CreateTriangle(PG, { MkI(OA, N0, u0, v0), MkI(OC, N1, u1, v1), MkI(OB, N1, u1, v0) });
				MD.CreateTriangle(PG, { MkI(OA, N0, u0, v0), MkI(OD, N0, u0, v1), MkI(OC, N1, u1, v1) });

				// Inner wall (inward -N, reversed winding): Cross(P2-P0, P1-P0) points -N
				const FVertexID IA = InnerV[r * Segs + s];
				const FVertexID IB = InnerV[r * Segs + ns];
				const FVertexID IC = InnerV[(r + 1) * Segs + ns];
				const FVertexID ID = InnerV[(r + 1) * Segs + s];
				MD.CreateTriangle(PG, { MkI(IA, -N0, u0, v0), MkI(IB, -N1, u1, v0), MkI(IC, -N1, u1, v1) });
				MD.CreateTriangle(PG, { MkI(IA, -N0, u0, v0), MkI(IC, -N1, u1, v1), MkI(ID, -N0, u0, v1) });
			}
		}

		// Close top collar rim (+Z) and bottom hem rim (-Z) cleanly between Outer and Inner rings -> 0 raw open edges!
		for (int32 s = 0; s < Segs; ++s)
		{
			const int32 ns = (s + 1) % Segs;
			const float u0 = static_cast<float>(s) / static_cast<float>(Segs);
			const float u1 = static_cast<float>(s + 1) / static_cast<float>(Segs);

			// Top rim (normal +Z)
			const FVertexID O0 = OuterV[Rings * Segs + s];
			const FVertexID O1 = OuterV[Rings * Segs + ns];
			const FVertexID I1 = InnerV[Rings * Segs + ns];
			const FVertexID I0 = InnerV[Rings * Segs + s];
			MD.CreateTriangle(PG, { MkI(O0, FVector3f(0, 0, 1), u0, 1.0f), MkI(I1, FVector3f(0, 0, 1), u1, 1.0f), MkI(O1, FVector3f(0, 0, 1), u1, 1.0f) });
			MD.CreateTriangle(PG, { MkI(O0, FVector3f(0, 0, 1), u0, 1.0f), MkI(I0, FVector3f(0, 0, 1), u0, 1.0f), MkI(I1, FVector3f(0, 0, 1), u1, 1.0f) });

			// Bottom rim (normal -Z)
			const FVertexID BO0 = OuterV[s];
			const FVertexID BO1 = OuterV[ns];
			const FVertexID BI1 = InnerV[ns];
			const FVertexID BI0 = InnerV[s];
			MD.CreateTriangle(PG, { MkI(BO0, FVector3f(0, 0, -1), u0, 0.0f), MkI(BO1, FVector3f(0, 0, -1), u1, 0.0f), MkI(BI1, FVector3f(0, 0, -1), u1, 0.0f) });
			MD.CreateTriangle(PG, { MkI(BO0, FVector3f(0, 0, -1), u0, 0.0f), MkI(BI1, FVector3f(0, 0, -1), u1, 0.0f), MkI(BI0, FVector3f(0, 0, -1), u0, 0.0f) });
		}

		DoubleWallSM->CreateMeshDescription(0, MoveTemp(MD));
		DoubleWallSM->CommitMeshDescription(0);
		DoubleWallSM->Build(true);
		TStrongObjectPtr<UStaticMesh> DoubleWallGuard(DoubleWallSM);

		const FADOMeshTopologyAuditReport DoubleAudit = Sub->AuditMeshOrGarmentTopology(DoubleWallSM);
		TestTrue(TEXT("Watertight double-wall audit succeeded"), DoubleAudit.bSuccess);
		TestTrue(TEXT("Watertight double-wall flagged bIsDoubleWalledMesh"), DoubleAudit.bIsDoubleWalledMesh);
		TestEqual(TEXT("Watertight double-wall has 0 raw open boundary edges"), DoubleAudit.RawOpenBoundaryEdgeCount, 0);
		TestTrue(TEXT("Watertight double-wall detects bHasWatertightFoldedRims"), DoubleAudit.bHasWatertightFoldedRims);
		TestTrue(
			FString::Printf(TEXT("Watertight double-wall fold-rim edge count >= 48 (actual %d)"), DoubleAudit.WatertightFoldRimEdgeCount),
			DoubleAudit.WatertightFoldRimEdgeCount >= 48);
		TestEqual(TEXT("Watertight double-wall has exactly 2 closed fold-rim loops (collar + hem)"), DoubleAudit.WatertightFoldRimLoopCount, 2);
		TestTrue(
			FString::Printf(TEXT("Watertight double-wall OuterShellVertexRatio in [0.35..0.65] (actual %.3f)"), DoubleAudit.OuterShellVertexRatio),
			DoubleAudit.OuterShellVertexRatio >= 0.35f && DoubleAudit.OuterShellVertexRatio <= 0.65f);
		TSharedPtr<FJsonObject> DoubleJson;
		const TSharedRef<TJsonReader<>> DoubleReader = TJsonReaderFactory<>::Create(DoubleAudit.SummaryJson);
		TestTrue(TEXT("Watertight double-wall SummaryJson parses cleanly"), FJsonSerializer::Deserialize(DoubleReader, DoubleJson) && DoubleJson.IsValid());
		if (DoubleJson.IsValid())
		{
			TestEqual(TEXT("Watertight double-wall SummaryJson reports watertightFoldRimLoopCount == 2"),
				static_cast<int32>(DoubleJson->GetNumberField(TEXT("watertightFoldRimLoopCount"))), 2);
			TestEqual(TEXT("Watertight double-wall SummaryJson reports rawOpenBoundaryEdgeCount == 0"),
				static_cast<int32>(DoubleJson->GetNumberField(TEXT("rawOpenBoundaryEdgeCount"))), 0);
		}
	}

	// 1c. Thin 0.25 mm UNSEALED double-walled garment (thickness < 0.45 mm weld tolerance) -> must NOT collapse walls
	// or fabricate watertight fold rims; RawOpenBoundaryEdgeCount must stay >= 96!
	{
		UStaticMesh* ThinOpenSM = NewObject<UStaticMesh>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), TEXT("ADO_TopoTest_ThinOpenDoubleWall")),
			RF_Transient);
		ThinOpenSM->GetStaticMaterials().Add(FStaticMaterial(UMaterial::GetDefaultMaterial(MD_Surface), TEXT("MainMat"), TEXT("MainMat")));
		ThinOpenSM->SetNumSourceModels(1);
		FMeshDescription MD;
		FStaticMeshAttributes Attrs(MD);
		Attrs.Register();
		const FPolygonGroupID PG = MD.CreatePolygonGroup();
		Attrs.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("MainMat");
		TVertexAttributesRef<FVector3f> VPos = MD.GetVertexPositions();
		TVertexInstanceAttributesRef<FVector3f> INorm = Attrs.GetVertexInstanceNormals();
		TVertexInstanceAttributesRef<FVector2f> IUV = Attrs.GetVertexInstanceUVs();
		IUV.SetNumChannels(1);

		constexpr int32 Segs = 24;
		constexpr int32 Rings = 6;
		constexpr float ROuter = 14.0f;
		constexpr float RInner = 13.975f; // 0.25 mm wall gap (< 0.45 mm weld tolerance!)
		TArray<FVertexID> OuterV, InnerV;
		OuterV.SetNum((Rings + 1) * Segs);
		InnerV.SetNum((Rings + 1) * Segs);
		for (int32 r = 0; r <= Rings; ++r)
		{
			const float Z = FMath::Lerp(90.0f, 130.0f, static_cast<float>(r) / static_cast<float>(Rings));
			for (int32 s = 0; s < Segs; ++s)
			{
				const float Ang = (2.0f * PI * static_cast<float>(s)) / static_cast<float>(Segs);
				const FVertexID VO = MD.CreateVertex();
				VPos[VO] = FVector3f(ROuter * FMath::Cos(Ang), ROuter * FMath::Sin(Ang), Z);
				OuterV[r * Segs + s] = VO;
				const FVertexID VI = MD.CreateVertex();
				VPos[VI] = FVector3f(RInner * FMath::Cos(Ang), RInner * FMath::Sin(Ang), Z);
				InnerV[r * Segs + s] = VI;
			}
		}
		auto MkI = [&](FVertexID V, const FVector3f& N, float u, float v)
		{
			const FVertexInstanceID I = MD.CreateVertexInstance(V);
			INorm[I] = N.GetSafeNormal();
			IUV.Set(I, 0, FVector2f(u, v));
			return I;
		};
		for (int32 r = 0; r < Rings; ++r)
		{
			const float v0 = static_cast<float>(r) / static_cast<float>(Rings);
			const float v1 = static_cast<float>(r + 1) / static_cast<float>(Rings);
			for (int32 s = 0; s < Segs; ++s)
			{
				const int32 ns = (s + 1) % Segs;
				const float u0 = static_cast<float>(s) / static_cast<float>(Segs);
				const float u1 = static_cast<float>(s + 1) / static_cast<float>(Segs);
				const float Ang0 = (2.0f * PI * static_cast<float>(s)) / static_cast<float>(Segs);
				const float Ang1 = (2.0f * PI * static_cast<float>(ns)) / static_cast<float>(Segs);
				const FVector3f N0(FMath::Cos(Ang0), FMath::Sin(Ang0), 0.0f);
				const FVector3f N1(FMath::Cos(Ang1), FMath::Sin(Ang1), 0.0f);
				MD.CreateTriangle(PG, { MkI(OuterV[r * Segs + s], N0, u0, v0), MkI(OuterV[(r + 1) * Segs + ns], N1, u1, v1), MkI(OuterV[r * Segs + ns], N1, u1, v0) });
				MD.CreateTriangle(PG, { MkI(OuterV[r * Segs + s], N0, u0, v0), MkI(OuterV[(r + 1) * Segs + s], N0, u0, v1), MkI(OuterV[(r + 1) * Segs + ns], N1, u1, v1) });
				MD.CreateTriangle(PG, { MkI(InnerV[r * Segs + s], -N0, u0, v0), MkI(InnerV[r * Segs + ns], -N1, u1, v0), MkI(InnerV[(r + 1) * Segs + ns], -N1, u1, v1) });
				MD.CreateTriangle(PG, { MkI(InnerV[r * Segs + s], -N0, u0, v0), MkI(InnerV[(r + 1) * Segs + ns], -N1, u1, v1), MkI(InnerV[(r + 1) * Segs + s], -N0, u0, v1) });
			}
		}
		ThinOpenSM->CreateMeshDescription(0, MoveTemp(MD));
		ThinOpenSM->CommitMeshDescription(0);
		ThinOpenSM->Build(true);
		TStrongObjectPtr<UStaticMesh> ThinOpenGuard(ThinOpenSM);

		const FADOMeshTopologyAuditReport ThinAudit = Sub->AuditMeshOrGarmentTopology(ThinOpenSM);
		TestTrue(TEXT("Thin 0.25 mm open double-wall flagged bIsDoubleWalledMesh"), ThinAudit.bIsDoubleWalledMesh);
		TestTrue(FString::Printf(TEXT("Thin 0.25 mm open double-wall preserves raw open edges >= 96 (actual %d)"), ThinAudit.RawOpenBoundaryEdgeCount),
			ThinAudit.RawOpenBoundaryEdgeCount >= 96);
		TestFalse(TEXT("Thin 0.25 mm UNSEALED double-wall does NOT falsely report watertight folded rims"), ThinAudit.bHasWatertightFoldedRims);
		TestEqual(TEXT("Thin 0.25 mm UNSEALED double-wall has 0 fold-rim edges"), ThinAudit.WatertightFoldRimEdgeCount, 0);
	}

	// 2. Dirty mesh audit (collapsed UV0 + unwelded seam + isolated spike)
	const FADOMeshTopologyAuditReport DirtyAudit = Sub->AuditMeshOrGarmentTopology(DirtySM.Get());
	TestTrue(TEXT("Dirty audit succeeded"), DirtyAudit.bSuccess);
	TestFalse(TEXT("Dirty audit fails"), DirtyAudit.bPassed);
	TestTrue(TEXT("Dirty audit flags collapsed UV0"), DirtyAudit.bHasConstantOrCollapsedUV0);
	TestTrue(TEXT("Dirty audit catches unwelded seam vertices"), DirtyAudit.UnweldedPanelSeamVertCount >= 8);
	TestTrue(TEXT("Dirty audit catches isolated spike vertex"), DirtyAudit.IsolatedSpikeVertCount >= 1);
	TestEqual(TEXT("Dirty audit grade is NeedsRepair"), DirtyAudit.OverallGrade, FString(TEXT("NeedsRepair")));

	// 3. Raw asset metadata + fallback material slot inspection (zero actor spawn!)
	const FADOAssetTopologyInspection Inspect = Sub->InspectAssetTopology(CleanSM.Get());
	TestTrue(TEXT("Asset inspection valid"), Inspect.bValid);
	TestEqual(TEXT("Exact vertex count reported"), Inspect.VertexCount, 81);
	TestEqual(TEXT("Exact triangle count reported"), Inspect.TriangleCount, 128);
	TestTrue(TEXT("Fallback default material slot flagged"), Inspect.FallbackMaterialSlotNames.Num() >= 1);
	TestTrue(TEXT("SummaryJson populated"), Inspect.SummaryJson.Contains(TEXT("vertexCount")));

	// 4. Zero-spawn 4-view orthographic diagnostic views directly on raw UStaticMesh
	const FString ViewsDir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentDataOpticsTests/DiagViews"));
	ADOTestHelpers::CleanTestDir(ViewsDir);
	ON_SCOPE_EXIT { ADOTestHelpers::CleanTestDir(ViewsDir); };
	const FADODiagnosticViewsReport Views = Sub->RenderAssetDiagnosticViews(CleanSM.Get(), ViewsDir, 128);
	TestTrue(TEXT("RenderAssetDiagnosticViews succeeded"), Views.bSuccess);
	TestTrue(TEXT("Front.png exists"), IFileManager::Get().FileExists(*Views.FrontPngPath));
	TestTrue(TEXT("Right.png exists"), IFileManager::Get().FileExists(*Views.RightPngPath));
	TestTrue(TEXT("Back.png exists"), IFileManager::Get().FileExists(*Views.BackPngPath));
	TestTrue(TEXT("ThreeQuarter.png exists"), IFileManager::Get().FileExists(*Views.ThreeQuarterPngPath));
	TestTrue(TEXT("Camera metadata JSON populated"), Views.CameraMetadataJson.Contains(TEXT("orthoWidthCm")));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOSurfaceDeformationDiffTest,
	"AgentDataOptics.Deformation.SurfaceDeformationDiff",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOSurfaceDeformationDiffTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("UAgentDataOpticsSubsystem registered"), Sub);
	if (!Sub) return false;

	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("Preview world valid"), World);
	if (!World) return false;

	AActor* Host = World->SpawnActor<AActor>();
	UDynamicMeshComponent* BaseComp = ADOTestHelpers::AttachCylinder(Host, TEXT("BaseCyl"), 16.0, 0.0, 100.0, false);

	// 1. Deformed cylinder with localized 10 mm dent centered at (16, 0, 50) inside radius 18 cm (border outside 22 cm unmoved)
	UDynamicMeshComponent* DentedComp = ADOTestHelpers::AttachCylinder(Host, TEXT("DentedCyl"), 16.0, 0.0, 100.0, false);
	const FVector DentCenter(16.0, 0.0, 50.0);
	if (UE::Geometry::FDynamicMesh3* DM = DentedComp->GetMesh())
	{
		for (int32 VId : DM->VertexIndicesItr())
		{
			FVector3d P = DM->GetVertex(VId);
			const double D = FVector::Distance(FVector(P.X, P.Y, P.Z), DentCenter);
			if (D < 18.0)
			{
				const double W = FMath::Cos((D / 18.0) * (PI * 0.5));
				const double IndentCm = 1.0 * W * W; // 10 mm peak dent inward
				FVector2D Rad(P.X, P.Y);
				if (Rad.Normalize())
				{
					P.X -= Rad.X * IndentCm;
					P.Y -= Rad.Y * IndentCm;
					DM->SetVertex(VId, P);
					// Tilt normal along dent rim
					const FVector3f OldN = DM->GetVertexNormal(VId);
					const FVector3f RimN = (OldN + FVector3f(0.0f, 0.0f, static_cast<float>(W * 0.45))).GetSafeNormal();
					DM->SetVertexNormal(VId, RimN);
				}
			}
		}
		DentedComp->NotifyMeshUpdated();
	}

	const FString DiffPng = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentDataOpticsTests/deform_diff.png"));
	ADOTestHelpers::CleanTestFile(DiffPng);
	ON_SCOPE_EXIT { ADOTestHelpers::CleanTestFile(DiffPng); };
	const FADOSurfaceDeformationDiffReport GoodDiff = Sub->CompareMeshSurfaceDeformationOptics(
		BaseComp, DentedComp, DentCenter, 22.0f, 1.0f, 2.0f, 160, DiffPng);
	TestTrue(TEXT("Localized dent diff passes"), GoodDiff.bPassed);
	TestTrue(TEXT("Peak dent displacement ~10 mm (8..12 mm)"), GoodDiff.PeakDisplacementMm >= 8.0f && GoodDiff.PeakDisplacementMm <= 12.0f);
	TestTrue(TEXT("Displaced volume > 0 cm^3"), GoodDiff.DisplacedVolumeCm3 > 0.5f);
	TestTrue(TEXT("Rim normal tilt gain > 5 deg"), GoodDiff.RimNormalTiltGainDeg > 5.0f);
	TestTrue(TEXT("Pinned outer border drift <= 0.1 mm"), GoodDiff.PinnedBorderMaxDriftMm <= 0.1f);
	TestTrue(TEXT("Deformation diff diagnostic PNG exists"), IFileManager::Get().FileExists(*GoodDiff.DiagnosticStripPngPath));

	// Shift outer border by 5 mm -> MUST fail DEFORM_PINNED_BORDER_DRIFT
	if (UE::Geometry::FDynamicMesh3* DM = DentedComp->GetMesh())
	{
		for (int32 VId : DM->VertexIndicesItr())
		{
			FVector3d P = DM->GetVertex(VId);
			if (FVector::Distance(FVector(P.X, P.Y, P.Z), DentCenter) > 25.0)
			{
				P.Z += 0.5; // +5 mm unwanted border drift
				DM->SetVertex(VId, P);
			}
		}
		DentedComp->NotifyMeshUpdated();
	}
	const FADOSurfaceDeformationDiffReport DriftDiff = Sub->CompareMeshSurfaceDeformationOptics(
		BaseComp, DentedComp, DentCenter, 22.0f, 1.0f, 0.0f, 128, TEXT(""));
	TestFalse(TEXT("Unwanted border drift fails"), DriftDiff.bPassed);
	TestEqual(TEXT("Border drift failure code"), DriftDiff.FailureCode, FString(TEXT("DEFORM_PINNED_BORDER_DRIFT")));
	TestTrue(TEXT("Measured pinned drift >= 4.5 mm"), DriftDiff.PinnedBorderMaxDriftMm >= 4.5f);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOContourPass1BandsAndUvCreaseTest,
	"AgentDataOptics.Core.Pass1BandsFallbackAndUvSeamCrease",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOContourPass1BandsAndUvCreaseTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("UAgentDataOpticsSubsystem registered"), Sub);
	if (!Sub) return false;

	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("Preview world valid"), World);
	if (!World) return false;

	// 1. Pass-1 Contour Bands: cylinder with protruding central sternum ridge + flanking mounds at Z=72%
	AActor* ContourHost = World->SpawnActor<AActor>();
	UDynamicMeshComponent* RidgeComp = ADOTestHelpers::AttachCylinder(ContourHost, TEXT("ChestRidgeBody"), 18.0, 0.0, 160.0, true,
		[](double AngleRad, double ZFrac) -> double
		{
			if (FMath::Abs(ZFrac - 0.72) > 0.08) return 0.0;
			// Front faces +Y (Angle = PI/2). Create 3 peaks across front: left, dead-center sternum ridge, right!
			const double dA = FMath::UnwindRadians(AngleRad - PI * 0.5);
			const double Wz = FMath::Cos(((ZFrac - 0.72) / 0.08) * (PI * 0.5));
			const double LeftPk = 3.2 * FMath::Exp(-FMath::Square((dA - 0.42) / 0.14));
			const double MidPk  = 4.0 * FMath::Exp(-FMath::Square(dA / 0.11));
			const double RightPk = 3.2 * FMath::Exp(-FMath::Square((dA + 0.42) / 0.14));
			return Wz * (LeftPk + MidPk + RightPk);
		});
	const FADOContourAndSymmetryReport ContourRep = Sub->RunContourAndSymmetryDataOptics(RidgeComp, 192, TEXT(""), TEXT(""), 256);
	TestEqual(TEXT("Evaluated 5 horizontal cross-section bands"), ContourRep.CrossSectionBands.Num(), 5);
	TestFalse(TEXT("Central 3-peak sternum ridge trips Pass-1 sanity check"), ContourRep.bPass1VisualSanityClean);
	TestTrue(TEXT("DetectedSanityAnomalies non-empty"), ContourRep.DetectedSanityAnomalies.Num() > 0);
	const FADOContourCrossSectionBand* ChestBand = ContourRep.CrossSectionBands.FindByPredicate(
		[](const FADOContourCrossSectionBand& B) { return B.BandName == FName(TEXT("ChestBust_72Pct")); });
	TestNotNull(TEXT("ChestBust_72Pct band present"), ChestBand);
	if (ChestBand)
	{
		TestTrue(TEXT("ChestBust_72Pct flagged bCentralRidgeAnomaly"), ChestBand->bCentralRidgeAnomaly);
	}

	// 2. Whole-actor fallback material sweep on RunActorMultiComponentDataOptics
	AActor* FallbackActor = World->SpawnActor<AActor>();
	UDynamicMeshComponent* C1 = ADOTestHelpers::AttachCylinder(FallbackActor, TEXT("Body"), 14.0, 0.0, 100.0, false);
	UDynamicMeshComponent* C2 = ADOTestHelpers::AttachCylinder(FallbackActor, TEXT("Tunic"), 15.0, 10.0, 90.0, false);
	C1->SetMaterial(0, UMaterial::GetDefaultMaterial(MD_Surface));
	C2->SetMaterial(0, UMaterial::GetDefaultMaterial(MD_Surface));
	const FADOActorMultiComponentReport MultiRep = Sub->RunActorMultiComponentDataOptics(FallbackActor, 128, false);
	TestEqual(TEXT("Fallback sweep flags both WorldGridMaterial components"), MultiRep.FallbackMaterialComponentCount, 2);
	TestEqual(TEXT("FallbackMaterialComponentNames contains 2 entries"), MultiRep.FallbackMaterialComponentNames.Num(), 2);

	// 3. UV-seam-safe position-welded dihedral crease test: two quads meeting at 90 deg along split vertex indices!
	AActor* SeamCreaseHost = World->SpawnActor<AActor>();
	UDynamicMeshComponent* BentComp = NewObject<UDynamicMeshComponent>(SeamCreaseHost, TEXT("SplitUvCrease"));
	SeamCreaseHost->SetRootComponent(BentComp);
	BentComp->RegisterComponent();
	if (UE::Geometry::FDynamicMesh3* DM = BentComp->GetMesh())
	{
		DM->Clear();
		DM->EnableVertexNormals(FVector3f::UnitZ());
		// Panel A in Y=0 plane (normal +Y), Panel B in X=0 plane (normal +X) — DUPLICATE vertices along X=0, Y=0!
		const int32 A0 = DM->AppendVertex(FVector3d(-10.0, 0.0, -10.0));
		const int32 A1 = DM->AppendVertex(FVector3d(  0.0, 0.0, -10.0));
		const int32 A2 = DM->AppendVertex(FVector3d(  0.0, 0.0,  10.0));
		const int32 A3 = DM->AppendVertex(FVector3d(-10.0, 0.0,  10.0));
		const int32 B0 = DM->AppendVertex(FVector3d(  0.0, 0.0, -10.0)); // Separate index, identical 3D position!
		const int32 B1 = DM->AppendVertex(FVector3d(  0.0,-10.0,-10.0));
		const int32 B2 = DM->AppendVertex(FVector3d(  0.0,-10.0, 10.0));
		const int32 B3 = DM->AppendVertex(FVector3d(  0.0, 0.0,  10.0)); // Separate index, identical 3D position!
		for (int32 V : { A0, A1, A2, A3 }) DM->SetVertexNormal(V, FVector3f(0.0f, 1.0f, 0.0f));
		for (int32 V : { B0, B1, B2, B3 }) DM->SetVertexNormal(V, FVector3f(1.0f, 0.0f, 0.0f));
		// UE LH front-face winding: Cross(P2 - P0, P1 - P0) points along +Y (Panel A) and +X (Panel B).
		DM->AppendTriangle(A0, A1, A2);
		DM->AppendTriangle(A0, A2, A3);
		DM->AppendTriangle(B0, B1, B2);
		DM->AppendTriangle(B0, B2, B3);
		BentComp->NotifyMeshUpdated();
	}
	const FADOMeshValidationStamp CreaseStamp = Sub->RunMeshDataOptics(
		BentComp, FVector::ZeroVector, FVector(0.707, 0.707, 0.0), 20.0f, TEXT(""), FVector::ZeroVector, FRotator::ZeroRotator, 28.0f, nullptr, 128);
	TestEqual(TEXT("Outward-wound UV-split panels have 0 folded/inverted triangles"), CreaseStamp.GpuFoldedOrDegenerateTriangleCount, 0);
	TestTrue(TEXT("UV-split 90 deg corner caught by position-welded dihedral crease (>= 85 deg)"), CreaseStamp.GpuMaxDihedralCreaseDeg >= 85.0f);
	TestTrue(TEXT("FocusRegionVertexCount populated"), CreaseStamp.FocusRegionVertexCount >= 4);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOBugHuntRegressionsTest,
	"AgentDataOptics.Regressions.MirroredScaleNullWorldAndMaterialUsage",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOBugHuntRegressionsTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("UAgentDataOpticsSubsystem registered"), Sub);
	if (!Sub) return false;

	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("Preview world valid"), World);
	if (!World) return false;

	// 1. (H2) Negative-determinant mirrored component (-1, 1, 1) must NOT report false folded triangles
	AActor* MirrorHost = World->SpawnActor<AActor>();
	UDynamicMeshComponent* MirrorBase = ADOTestHelpers::AttachCylinder(MirrorHost, TEXT("MirrorBase"), 16.0, 0.0, 80.0, false);
	MirrorBase->SetRelativeScale3D(FVector(-1.0, 1.0, 1.0));
	MirrorBase->UpdateComponentToWorld();

	const FADOMeshValidationStamp MirrorStamp = Sub->RunMeshDataOptics(
		MirrorBase, FVector(0.0, 16.0, 40.0), FVector(0.0, 1.0, 0.0), 14.0f, TEXT(""), FVector::ZeroVector, FRotator::ZeroRotator, 28.0f, nullptr, 128);
	TestTrue(TEXT("Mirrored mesh evaluated triangles"), MirrorStamp.RenderedTriangleCount > 0);
	TestEqual(TEXT("Mirrored (-1,1,1) cylinder reports 0 false folded triangles in MeshOptics"), MirrorStamp.GpuFoldedOrDegenerateTriangleCount, 0);

	AActor* MirrorDentHost = World->SpawnActor<AActor>();
	UDynamicMeshComponent* MirrorDent = ADOTestHelpers::AttachCylinder(MirrorDentHost, TEXT("MirrorDent"), 16.0, 0.0, 80.0, false);
	MirrorDent->SetRelativeScale3D(FVector(-1.0, 1.0, 1.0));
	if (UE::Geometry::FDynamicMesh3* DM = MirrorDent->GetMesh())
	{
		for (int32 VId : DM->VertexIndicesItr())
		{
			FVector3d P = DM->GetVertex(VId);
			const double D = FVector::Distance(FVector(P.X, P.Y, P.Z), FVector(16.0, 0.0, 40.0));
			if (D < 15.0)
			{
				const double W = FMath::Cos((D / 15.0) * (PI * 0.5));
				P.X -= 0.8 * W * W;
				DM->SetVertex(VId, P);
			}
		}
		MirrorDent->NotifyMeshUpdated();
	}
	MirrorDent->UpdateComponentToWorld();
	const FADOSurfaceDeformationDiffReport MirrorDiff = Sub->CompareMeshSurfaceDeformationOptics(
		MirrorBase, MirrorDent, FVector(-16.0, 0.0, 40.0), 22.0f, 1.0f, 1.0f, 128, TEXT(""));
	TestEqual(TEXT("Mirrored (-1,1,1) deformation diff reports 0 false folded triangles"), MirrorDiff.FoldedOrDegenerateTriangleCount, 0);
	TestTrue(TEXT("Mirrored deformation diff passes"), MirrorDiff.bPassed);

	// 1b. Verify unassigned UDynamicMeshComponent (0 assigned materials, >0 triangles) is caught as WorldGridMaterial fallback
	{
		AActor* UnmatHost = World->SpawnActor<AActor>();
		UDynamicMeshComponent* UnmatComp = NewObject<UDynamicMeshComponent>(UnmatHost, TEXT("UnmaterializedDynMesh"));
		UE::Geometry::FDynamicMesh3 UnmatMesh;
		ADOTestHelpers::BuildCylinderMesh(UnmatMesh, 10.0, 0.0, 20.0, 12, 4, true);
		UnmatComp->SetMesh(MoveTemp(UnmatMesh));
		UnmatHost->SetRootComponent(UnmatComp);
		UnmatComp->RegisterComponent();
		TestEqual(TEXT("Fresh UDynamicMeshComponent has 0 materials"), UnmatComp->GetNumMaterials(), 0);
		TestTrue(TEXT("Unassigned UDynamicMeshComponent with triangles triggers fallback material detection"),
			ADO_NS::CheckComponentHasFallbackOrInvalidMaterial(UnmatComp));
	}

	// 2. (H12 + H13) ContourSymmetry fails closed on null target & achieves near-1.0 IoU at even resolution
	const FADOContourAndSymmetryReport NullContour = Sub->RunContourAndSymmetryDataOptics(nullptr, 128);
	TestFalse(TEXT("Null target fails closed (bPass1VisualSanityClean == false)"), NullContour.bPass1VisualSanityClean);
	TestEqual(TEXT("Null target IoU is 0.0"), NullContour.BilateralSilhouetteOverlapIoU, 0.0f);
	TestTrue(TEXT("Null target records explicit anomaly"), NullContour.DetectedSanityAnomalies.Num() > 0);

	AActor* EvenSymHost = World->SpawnActor<AActor>();
	ADOTestHelpers::AttachCylinder(EvenSymHost, TEXT("EvenSymBody"), 16.0, 0.0, 160.0, true);
	const FADOContourAndSymmetryReport EvenSymRep = Sub->RunContourAndSymmetryDataOptics(EvenSymHost, 128);
	TestTrue(TEXT("Symmetric cylinder at even res (128) achieves IoU >= 0.96"), EvenSymRep.BilateralSilhouetteOverlapIoU >= 0.96f);

	// 3. (H19 + H21 + H25) LevelGrounding: null OptionalWorldContext fallback, hidden USphereComponent ignored, empty TargetActors excludes FloorSlab
	FActorSpawnParameters FloorParams;
	FloorParams.Name = TEXT("FloorSlab");
	AActor* Floor = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, FloorParams);
	ADOTestHelpers::AttachCylinder(Floor, TEXT("FloorMesh"), 400.0, -10.0, 0.0, true);

	AActor* GroundedProp = World->SpawnActor<AActor>();
	ADOTestHelpers::AttachCylinder(GroundedProp, TEXT("PropMesh"), 18.0, 0.2, 48.0, true);
	// Attach an oversized hidden USphereComponent trigger that extends far below the floor -> MUST be ignored (H21)!
	USphereComponent* TriggerSphere = NewObject<USphereComponent>(GroundedProp, TEXT("HiddenTrigger"));
	TriggerSphere->InitSphereRadius(60.0f);
	TriggerSphere->SetHiddenInGame(true);
	TriggerSphere->SetupAttachment(GroundedProp->GetRootComponent());
	TriggerSphere->RegisterComponent();

	const FADOLevelGroundingReport NullWorldRep = Sub->RunLevelGroundingDataOptics({ GroundedProp }, 15.0f, 25.0f, 200.0f, TEXT(""), nullptr);
	TestTrue(TEXT("Null OptionalWorldContext resolves actor world & ignores hidden USphereComponent"), NullWorldRep.bPassed);
	TestEqual(TEXT("Evaluated 1 grounded actor"), NullWorldRep.AuditedActorCount, 1);

	const FADOLevelGroundingReport AutoDiscRep = Sub->RunLevelGroundingDataOptics({}, 15.0f, 25.0f, 200.0f, TEXT(""), World);
	TestTrue(TEXT("Empty TargetActors auto-discovers props while excluding FloorSlab"), AutoDiscRep.AuditedActorCount >= 1);
	for (const FADOLevelGroundedActorMetric& Entry : AutoDiscRep.ActorMetrics)
	{
		TestFalse(TEXT("Auto-discovery excludes FloorSlab"), Entry.ActorName.Contains(TEXT("FloorSlab")));
	}

	// 4. (M16) DeformationDiff pinned border active even when OptionalFocusCenterWorld == (0,0,0)
	AActor* OriginHost = World->SpawnActor<AActor>();
	UDynamicMeshComponent* OriginBase = ADOTestHelpers::AttachCylinder(OriginHost, TEXT("OriginBase"), 14.0, -40.0, 40.0, false);
	UDynamicMeshComponent* OriginDrifted = ADOTestHelpers::AttachCylinder(OriginHost, TEXT("OriginDrifted"), 14.0, -40.0, 40.0, false);
	if (UE::Geometry::FDynamicMesh3* DM = OriginDrifted->GetMesh())
	{
		for (int32 VId : DM->VertexIndicesItr())
		{
			FVector3d P = DM->GetVertex(VId);
			if (P.Size() > 25.0)
			{
				P.Z += 0.6; // +6 mm border drift outside radius 22 cm around origin (0,0,0)
				DM->SetVertex(VId, P);
			}
		}
		OriginDrifted->NotifyMeshUpdated();
	}
	const FADOSurfaceDeformationDiffReport OriginDriftRep = Sub->CompareMeshSurfaceDeformationOptics(
		OriginBase, OriginDrifted, FVector::ZeroVector, 22.0f, 1.0f, 0.0f, 128, TEXT(""));
	TestFalse(TEXT("Pinned border check active at FocusCenter=(0,0,0)"), OriginDriftRep.bPassed);
	TestEqual(TEXT("Origin border drift failure code"), OriginDriftRep.FailureCode, FString(TEXT("DEFORM_PINNED_BORDER_DRIFT")));

	// 5. (C1) CheckComponentHasFallbackOrInvalidMaterial detects missing MATUSAGE_SkeletalMesh WITHOUT mutating the UMaterial
	TStrongObjectPtr<UMaterial> UnflaggedMat(NewObject<UMaterial>(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_ReadOnlyUsageTestMat")), RF_Transient));
	TestFalse(TEXT("Fresh transient UMaterial starts with MATUSAGE_SkeletalMesh == false"), UnflaggedMat->GetUsageByFlag(MATUSAGE_SkeletalMesh));
	TStrongObjectPtr<USkeleton> Skel(NewObject<USkeleton>(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), USkeleton::StaticClass(), TEXT("ADO_ReadOnlyUsageSkel")), RF_Transient));
	{
		FReferenceSkeletonModifier Mod(Skel.Get());
		Mod.Add(FMeshBoneInfo(TEXT("root"), TEXT("root"), INDEX_NONE), FTransform::Identity);
	}
	TStrongObjectPtr<USkeletalMesh> SkelMesh(NewObject<USkeletalMesh>(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), USkeletalMesh::StaticClass(), TEXT("ADO_ReadOnlyUsageMesh")), RF_Transient));
	SkelMesh->SetSkeleton(Skel.Get());
	SkelMesh->GetRefSkeleton() = Skel->GetReferenceSkeleton();
	SkelMesh->GetMaterials().Add(FSkeletalMaterial(UnflaggedMat.Get(), true, false, TEXT("Body"), TEXT("Body")));
	AActor* SkelHost = World->SpawnActor<AActor>();
	USkeletalMeshComponent* SkelComp = NewObject<USkeletalMeshComponent>(SkelHost, TEXT("TestSkelComp"));
	SkelComp->SetSkeletalMesh(SkelMesh.Get());
	SkelComp->SetMaterial(0, UnflaggedMat.Get());
	SkelHost->SetRootComponent(SkelComp);

	const bool bFlaggedMissingUsage = ADO_NS::CheckComponentHasFallbackOrInvalidMaterial(SkelComp);
	TestTrue(TEXT("Read-only usage check flags UMaterial missing MATUSAGE_SkeletalMesh"), bFlaggedMissingUsage);
	TestFalse(TEXT("Read-only usage check did NOT mutate UMaterial's MATUSAGE_SkeletalMesh flag"), UnflaggedMat->GetUsageByFlag(MATUSAGE_SkeletalMesh));

	// 5b. ClassifyComponentLayerRank matches modular skin followers on whole tokens (never mislabeling Leggings/Armour/Armband/Charm)
	{
		USkeletalMeshComponent* LeaderBody = NewObject<USkeletalMeshComponent>(SkelHost, TEXT("BodyMesh"));
		USkeletalMeshComponent* LeftArmSkin = NewObject<USkeletalMeshComponent>(SkelHost, TEXT("SK_LeftArm"));
		LeftArmSkin->SetLeaderPoseComponent(LeaderBody);
		USkeletalMeshComponent* MetaLegsSkin = NewObject<USkeletalMeshComponent>(SkelHost, TEXT("MetaHuman_Legs"));
		MetaLegsSkin->SetLeaderPoseComponent(LeaderBody);
		USkeletalMeshComponent* LeggingsGarment = NewObject<USkeletalMeshComponent>(SkelHost, TEXT("SK_Leggings_01"));
		LeggingsGarment->SetLeaderPoseComponent(LeaderBody);
		USkeletalMeshComponent* ArmourGarment = NewObject<USkeletalMeshComponent>(SkelHost, TEXT("SK_Armour_Chest"));
		ArmourGarment->SetLeaderPoseComponent(LeaderBody);
		USkeletalMeshComponent* CharmGarment = NewObject<USkeletalMeshComponent>(SkelHost, TEXT("SK_Charm_01"));
		CharmGarment->SetLeaderPoseComponent(LeaderBody);
		USkeletalMeshComponent* HoodieGarment = NewObject<USkeletalMeshComponent>(SkelHost, TEXT("SK_Hoodie_01"));
		HoodieGarment->SetLeaderPoseComponent(LeaderBody);
		USkeletalMeshComponent* BriefsGarment = NewObject<USkeletalMeshComponent>(SkelHost, TEXT("SK_Briefs_01"));
		BriefsGarment->SetLeaderPoseComponent(LeaderBody);
		USkeletalMeshComponent* SocksGarment = NewObject<USkeletalMeshComponent>(SkelHost, TEXT("SK_Socks_01"));
		SocksGarment->SetLeaderPoseComponent(LeaderBody);
		USkeletalMeshComponent* EyeSocketComp = NewObject<USkeletalMeshComponent>(SkelHost, TEXT("EyeSocket"));

		TestEqual(TEXT("BodyMesh classified as skin rank 0"), ADO_NS::ClassifyComponentLayerRank(LeaderBody), 0);
		TestEqual(TEXT("SK_LeftArm follower classified as skin rank 0"), ADO_NS::ClassifyComponentLayerRank(LeftArmSkin), 0);
		TestEqual(TEXT("MetaHuman_Legs follower classified as skin rank 0"), ADO_NS::ClassifyComponentLayerRank(MetaLegsSkin), 0);
		TestEqual(TEXT("SK_Leggings_01 classified as outer garment rank 2"), ADO_NS::ClassifyComponentLayerRank(LeggingsGarment), 2);
		TestEqual(TEXT("SK_Armour_Chest classified as armor rank 3"), ADO_NS::ClassifyComponentLayerRank(ArmourGarment), 3);
		TestEqual(TEXT("SK_Charm_01 follower falls through to garment rank 2 (not substring 'arm')"), ADO_NS::ClassifyComponentLayerRank(CharmGarment), 2);
		TestEqual(TEXT("SK_Hoodie_01 classified as outer garment rank 2 (not 'hood' rank 3)"), ADO_NS::ClassifyComponentLayerRank(HoodieGarment), 2);
		TestEqual(TEXT("SK_Briefs_01 classified as inner layer rank 1"), ADO_NS::ClassifyComponentLayerRank(BriefsGarment), 1);
		TestEqual(TEXT("SK_Socks_01 classified as garment rank 2"), ADO_NS::ClassifyComponentLayerRank(SocksGarment), 2);
		TestEqual(TEXT("EyeSocket stays rank 0 (not substring 'sock')"), ADO_NS::ClassifyComponentLayerRank(EyeSocketComp), 0);
	}

	// 5c. RunClothSettleDeltaOptics fails closed with FROZEN_RIGID_CLOTH_SIM & 0 substeps when USkeletalMeshComponent has no cloth interactor
	{
		USkeletalMeshComponent* NoClothSkelComp = NewObject<USkeletalMeshComponent>(SkelHost, TEXT("NoClothSkelComp"));
		NoClothSkelComp->RegisterComponent();
		const FADOClothSettleDeltaReport MissingInteractorRep = Sub->RunClothSettleDeltaOptics(OriginBase, NoClothSkelComp, 5);
		TestFalse(TEXT("USkeletalMeshComponent with no cloth interactor fails ClothSettle when substeps > 0"), MissingInteractorRep.bPassed);
		TestEqual(TEXT("Missing cloth interactor reports 0 simulated substeps"), MissingInteractorRep.SimulatedSubsteps, 0);
		TestTrue(TEXT("Missing cloth interactor flags bDetectedFrozenRigidCloth"), MissingInteractorRep.bDetectedFrozenRigidCloth);
		TestEqual(TEXT("Missing cloth interactor failure code"), MissingInteractorRep.FailureCode, FString(TEXT("FROZEN_RIGID_CLOTH_SIM")));
	}

	// 5d. CompareMeshSurfaceDeformationOptics detects flipped triangles on reindexed planar meshes with identical vertex count
	{
		auto MakePlanarSheet = [&](const TCHAR* Name, bool bReverseWinding) -> UDynamicMeshComponent*
		{
			AActor* SheetAct = World->SpawnActor<AActor>();
			UDynamicMeshComponent* Comp = NewObject<UDynamicMeshComponent>(SheetAct, Name);
			SheetAct->SetRootComponent(Comp);
			Comp->RegisterComponent();
			Comp->SetMaterial(0, LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial")));
			UE::Geometry::FDynamicMesh3 Mesh;
			Mesh.EnableVertexNormals(FVector3f(0.0f, 0.0f, 1.0f));
			const int32 V0 = Mesh.AppendVertex(FVector3d(0.0, 0.0, 0.0));
			const int32 V1 = Mesh.AppendVertex(FVector3d(20.0, 0.0, 0.0));
			const int32 V2 = Mesh.AppendVertex(FVector3d(20.0, 20.0, 0.0));
			const int32 V3 = Mesh.AppendVertex(FVector3d(0.0, 20.0, 0.0));
			// Keep uniform vertex normals (+Z) on both meshes so fold detection relies on baseline face winding!
			for (int32 V : { V0, V1, V2, V3 })
			{
				Mesh.SetVertexNormal(V, FVector3f(0.0f, 0.0f, 1.0f));
			}
			if (!bReverseWinding)
			{
				Mesh.AppendTriangle(V0, V2, V1);
				Mesh.AppendTriangle(V0, V3, V2);
			}
			else
			{
				Mesh.AppendTriangle(V0, V1, V2);
				Mesh.AppendTriangle(V0, V2, V3);
			}
			Comp->SetMesh(MoveTemp(Mesh));
			return Comp;
		};
		UDynamicMeshComponent* BaseSheet = MakePlanarSheet(TEXT("ReindexBaseSheet"), false);
		UDynamicMeshComponent* FlippedSheet = MakePlanarSheet(TEXT("ReindexFlippedSheet"), true);
		const FADOSurfaceDeformationDiffReport ReindexFlipRep = Sub->CompareMeshSurfaceDeformationOptics(
			BaseSheet, FlippedSheet, FVector::ZeroVector, 0.0f, 5.0f, 0.0f, 128, TEXT(""));
		TestTrue(TEXT("Reindexed planar mesh with same vertex count detects flipped triangles"),
			ReindexFlipRep.FoldedOrDegenerateTriangleCount >= 2);
		TestFalse(TEXT("Reindexed planar mesh with flipped triangles fails deformation diff"), ReindexFlipRep.bPassed);
	}

	// 6. RunMeshFourAngleDataOptics must fail closed (never PASS) on null target
	const FADOFourAngleMeshReport NullFourRep = Sub->RunMeshFourAngleDataOptics(nullptr, FVector::ZeroVector);
	TestFalse(TEXT("Null target fails FourAngleMesh"), NullFourRep.bPassed);
	TestEqual(TEXT("Null target FourAngleMesh failure code"), NullFourRep.FailureCode, FString(TEXT("MESH_EMPTY_OR_NOT_VISIBLE")));

	// 7. LocomotionVat must fail (never silently pass) when mesh vertices contain NaN
	// (Use a UStaticMesh with an unbuilt FMeshDescription because FDynamicMesh3::SetVertex silently drops non-finite vertices.)
	TStrongObjectPtr<UStaticMesh> NanSM(NewObject<UStaticMesh>(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), TEXT("ADO_NanLocoMesh")), RF_Transient));
	NanSM->SetNumSourceModels(1);
	{
		FMeshDescription NanMD;
		FStaticMeshAttributes NanAttrs(NanMD);
		NanAttrs.Register();
		const FPolygonGroupID PG = NanMD.CreatePolygonGroup();
		TVertexAttributesRef<FVector3f> VPos = NanMD.GetVertexPositions();
		const FVertexID V0 = NanMD.CreateVertex();
		const FVertexID V1 = NanMD.CreateVertex();
		const FVertexID V2 = NanMD.CreateVertex();
		VPos[V0] = FVector3f(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f);
		VPos[V1] = FVector3f(10.0f, 0.0f, 0.0f);
		VPos[V2] = FVector3f(0.0f, 10.0f, 20.0f);
		NanMD.CreateTriangle(PG, { NanMD.CreateVertexInstance(V0), NanMD.CreateVertexInstance(V1), NanMD.CreateVertexInstance(V2) });
		NanSM->CreateMeshDescription(0, MoveTemp(NanMD));
		NanSM->CommitMeshDescription(0);
	}
	AActor* NanHost = World->SpawnActor<AActor>();
	UStaticMeshComponent* NanComp = NewObject<UStaticMeshComponent>(NanHost, TEXT("NanStaticComp"));
	NanComp->SetStaticMesh(NanSM.Get());
	NanHost->SetRootComponent(NanComp);
	NanComp->RegisterComponent();
	const FADOLocomotionVatReport NanLocoRep = Sub->RunLocomotionVatDataOptics(NanComp, nullptr, 3, 0.25f);
	TestFalse(TEXT("NaN vertex fails LocomotionVat"), NanLocoRep.bPassed);
	TestTrue(TEXT("NaN vertex flags bDetectedSkinningSpike"), NanLocoRep.bDetectedSkinningSpike);
	TestEqual(TEXT("NaN vertex failure code is SKINNING_OR_VAT_SPIKE_EXPLOSION"), NanLocoRep.FailureCode, FString(TEXT("SKINNING_OR_VAT_SPIKE_EXPLOSION")));

	// 8. MultiComponent detects a full-width background seam crack between two adjacent rank-0 modular components
	AActor* CrackHost = World->SpawnActor<AActor>();
	ADOTestHelpers::AttachCylinder(CrackHost, TEXT("BodyLower"), 14.0, 0.0, 49.0, false);
	ADOTestHelpers::AttachCylinder(CrackHost, TEXT("HeadUpper"), 14.0, 50.2, 100.0, false);
	const FADOActorMultiComponentReport CrackRep = Sub->RunActorMultiComponentDataOptics(CrackHost, 192, false);
	TestTrue(TEXT("Full-width 1.2cm horizontal gap detected as modular seam crack"), CrackRep.TotalModularSeamCrackPixels > 0);

	// 9. DeformationDiff Asset-vs-Component transform alignment: identical mesh placed at offset world transform must report 0 mm displacement
	UStaticMesh* EngineSphere = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	UMaterialInterface* BasicMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	TestNotNull(TEXT("Engine Sphere StaticMesh loaded"), EngineSphere);
	if (EngineSphere)
	{
		AActor* OffsetHost = World->SpawnActor<AActor>();
		UStaticMeshComponent* OffsetComp = NewObject<UStaticMeshComponent>(OffsetHost, TEXT("OffsetSphereComp"));
		OffsetComp->SetStaticMesh(EngineSphere);
		if (BasicMat)
		{
			OffsetComp->SetMaterial(0, BasicMat);
		}
		OffsetHost->SetRootComponent(OffsetComp);
		OffsetHost->SetActorLocationAndRotation(FVector(500.0, -300.0, 120.0), FRotator(15.0, 40.0, -10.0));
		OffsetComp->RegisterComponent();
		OffsetComp->UpdateComponentToWorld();
		const FADOSurfaceDeformationDiffReport AlignedDiff = Sub->CompareMeshSurfaceDeformationOptics(EngineSphere, OffsetComp, FVector::ZeroVector, 0.0f, 1.0f, 0.0f, 128, TEXT(""));
		TestTrue(FString::Printf(TEXT("Asset-vs-translated-Component diff passes with matched transform (%s)"), *AlignedDiff.SummaryLog), AlignedDiff.bPassed);
		TestTrue(TEXT("Identical Asset vs offset Component has < 0.1 mm peak displacement"), AlignedDiff.PeakDisplacementMm < 0.1f);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOUE59BountyLensesTest,
	"AgentDataOptics.Core.UE59BountyLensesAndWorkarounds",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOUE59BountyLensesTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("AgentDataOpticsSubsystem available"), Sub);
	if (!Sub) return false;

	// 1. Capabilities JSON advertises all 5 new UE 5.9 bounty lenses/autofixes
	const FString CapsJson = Sub->GetAgentCapabilitiesJson();
	TestTrue(TEXT("Capabilities lists audit_meta_human_baked_texture_seams"), CapsJson.Contains(TEXT("audit_meta_human_baked_texture_seams")));
	TestTrue(TEXT("Capabilities lists auto_fix_meta_human_baked_texture_seams"), CapsJson.Contains(TEXT("auto_fix_meta_human_baked_texture_seams")));
	TestTrue(TEXT("Capabilities lists audit_skeletal_mesh_lod_pose_parity"), CapsJson.Contains(TEXT("audit_skeletal_mesh_lod_pose_parity")));
	TestTrue(TEXT("Capabilities lists auto_fix_meta_human_breast_lod_parity"), CapsJson.Contains(TEXT("auto_fix_meta_human_breast_lod_parity")));
	TestTrue(TEXT("Capabilities lists audit_nanite_assembly_and_shadow_visibility"), CapsJson.Contains(TEXT("audit_nanite_assembly_and_shadow_visibility")));

	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("Preview world valid"), World);
	if (!World) return false;

	// 2. Bounty 3: Positive vs Negative scale Nanite Assembly detection
	TStrongObjectPtr<UStaticMesh> CleanAsm(NewObject<UStaticMesh>(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), TEXT("ADO_TestCleanNaniteAsm")), RF_Transient));
	{
		FMeshNaniteSettings& NS = CleanAsm->GetNaniteSettings();
		NS.bEnabled = true;
		FNaniteAssemblyPart Part;
		Part.MeshObjectPath = FSoftObjectPath(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
		NS.NaniteAssemblyData.Parts.Add(Part);
		FNaniteAssemblyNode NodePos;
		NodePos.PartIndex = 0;
		NodePos.Transform = FTransform3f(FQuat4f::Identity, FVector3f(-50.f, 0.f, 0.f), FVector3f(1.f, 1.f, 1.f));
		NS.NaniteAssemblyData.Nodes.Add(NodePos);
	}
	const FADONaniteOpticsAuditReport CleanAsmRep = Sub->AuditNaniteAssemblyAndShadowVisibility(CleanAsm.Get());
	TestTrue(TEXT("Positive-scale Nanite Assembly passes"), CleanAsmRep.bPassed);
	TestEqual(TEXT("Positive-scale Nanite Assembly has 0 negative parts"), CleanAsmRep.NegativeScaleAssemblyPartCount, 0);

	TStrongObjectPtr<UStaticMesh> NegAsm(NewObject<UStaticMesh>(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), TEXT("ADO_TestNegNaniteAsm")), RF_Transient));
	{
		FMeshNaniteSettings& NS = NegAsm->GetNaniteSettings();
		NS.bEnabled = true;
		FNaniteAssemblyPart Part;
		Part.MeshObjectPath = FSoftObjectPath(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
		NS.NaniteAssemblyData.Parts.Add(Part);
		FNaniteAssemblyNode NodeNeg;
		NodeNeg.PartIndex = 0;
		NodeNeg.Transform = FTransform3f(FQuat4f::Identity, FVector3f(50.f, 0.f, 0.f), FVector3f(-1.f, 1.f, 1.f));
		NS.NaniteAssemblyData.Nodes.Add(NodeNeg);
	}
	const FADONaniteOpticsAuditReport NegAsmRep = Sub->AuditNaniteAssemblyAndShadowVisibility(NegAsm.Get());
	TestFalse(TEXT("Negative-scale Nanite Assembly fails"), NegAsmRep.bPassed);
	TestEqual(TEXT("Negative-scale Nanite Assembly count == 1"), NegAsmRep.NegativeScaleAssemblyPartCount, 1);
	TestTrue(TEXT("Negative-scale failure code reported"), NegAsmRep.FailureCodes.Contains(TEXT("NANITE_ASSEMBLY_NEGATIVE_SCALE_INVERTED_WINDING")));

	// 3. Bounty 4: Nanite bOnlyOwnerSee + bCastHiddenShadow VSM shadow drop detection
	{
		ADO_NS::FScopedIntCVarOverrides ScopedNaniteVsm(false);
		ScopedNaniteVsm.OverrideInt(TEXT("r.ForwardShading"), 0);
		ScopedNaniteVsm.OverrideInt(TEXT("r.Nanite"), 1);
		ScopedNaniteVsm.OverrideInt(TEXT("r.Nanite.ProjectEnabled"), 1);
		ScopedNaniteVsm.OverrideInt(TEXT("r.Nanite.AllowSkinnedMeshes"), 1);
		ScopedNaniteVsm.OverrideInt(TEXT("r.SkinnedMesh.RenderNanite"), 1);
		ScopedNaniteVsm.OverrideInt(TEXT("r.Shadow.Virtual.Enable"), 1);
		ScopedNaniteVsm.OverrideInt(TEXT("r.Shadow.Virtual.ProjectEnabled"), 1);

		AActor* ShadowActor = World->SpawnActor<AActor>();
		UStaticMeshComponent* NaniteHiddenComp = NewObject<UStaticMeshComponent>(ShadowActor, TEXT("NaniteHiddenShadowComp"));
		NaniteHiddenComp->SetStaticMesh(CleanAsm.Get());
		NaniteHiddenComp->CastShadow = true;
		NaniteHiddenComp->bOnlyOwnerSee = true;
		NaniteHiddenComp->bCastHiddenShadow = true;
		NaniteHiddenComp->bDisallowNanite = false;
		ShadowActor->SetRootComponent(NaniteHiddenComp);
		NaniteHiddenComp->RegisterComponent();

		const FADONaniteOpticsAuditReport HiddenShadowRep = Sub->AuditNaniteAssemblyAndShadowVisibility(ShadowActor);
		TestFalse(TEXT("Nanite bOnlyOwnerSee+bCastHiddenShadow fails audit"), HiddenShadowRep.bPassed);
		TestEqual(TEXT("Dropped hidden shadow primitive count == 1"), HiddenShadowRep.DroppedHiddenShadowPrimitiveCount, 1);
		TestTrue(TEXT("Hidden shadow failure code reported"), HiddenShadowRep.FailureCodes.Contains(TEXT("NANITE_OWNERSHIP_HIDDEN_SHADOW_DROPPED")));

		// Disabling Nanite on the component satisfies stock-UE-5.9 workaround
		NaniteHiddenComp->bDisallowNanite = true;
		const FADONaniteOpticsAuditReport WorkaroundShadowRep = Sub->AuditNaniteAssemblyAndShadowVisibility(ShadowActor);
		TestTrue(TEXT("bDisallowNanite=true passes hidden-shadow audit"), WorkaroundShadowRep.bPassed);
	}

	// 4. Bounty 2: Null-guard on AuditSkeletalMeshLodPoseParity
	const FADOSkeletalLodPoseParityReport NullLodRep = Sub->AuditSkeletalMeshLodPoseParity(nullptr);
	TestFalse(TEXT("Null component fails LOD parity audit gracefully"), NullLodRep.bPassed);
	TestTrue(TEXT("Null component reports LOD_PARITY_INVALID_COMPONENT"), NullLodRep.FailureCodes.Contains(TEXT("LOD_PARITY_INVALID_COMPONENT")));

	// 5. Bounty 3b: USkeletalMesh Nanite Assembly negative-scale node detection
	TStrongObjectPtr<USkeleton> NaniteSkel(NewObject<USkeleton>(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), USkeleton::StaticClass(), TEXT("ADO_TestNaniteSkel")), RF_Transient));
	{
		FReferenceSkeletonModifier Mod(NaniteSkel.Get());
		Mod.Add(FMeshBoneInfo(TEXT("root"), TEXT("root"), INDEX_NONE), FTransform::Identity);
	}
	TStrongObjectPtr<USkeletalMesh> NegSkelAsm(NewObject<USkeletalMesh>(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), USkeletalMesh::StaticClass(), TEXT("ADO_TestNegSkelNaniteAsm")), RF_Transient));
	NegSkelAsm->SetSkeleton(NaniteSkel.Get());
	NegSkelAsm->GetRefSkeleton() = NaniteSkel->GetReferenceSkeleton();
	{
		FMeshNaniteSettings& NS = NegSkelAsm->NaniteSettings;
		NS.bEnabled = true;
		FNaniteAssemblyPart Part;
		Part.MeshObjectPath = FSoftObjectPath(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
		NS.NaniteAssemblyData.Parts.Add(Part);
		FNaniteAssemblyNode NodeNeg;
		NodeNeg.PartIndex = 0;
		NodeNeg.Transform = FTransform3f(FQuat4f::Identity, FVector3f(0.f, 0.f, 20.f), FVector3f(-1.f, 1.f, 1.f));
		NS.NaniteAssemblyData.Nodes.Add(NodeNeg);
	}
	const FADONaniteOpticsAuditReport NegSkelAsmRep = Sub->AuditNaniteAssemblyAndShadowVisibility(NegSkelAsm.Get());
	TestFalse(TEXT("Negative-scale SkeletalMesh Nanite Assembly fails"), NegSkelAsmRep.bPassed);
	TestEqual(TEXT("Negative-scale SkeletalMesh Nanite Assembly count == 1"), NegSkelAsmRep.NegativeScaleAssemblyPartCount, 1);
	TestTrue(TEXT("SkeletalMesh Nanite Assembly failure code reported"), NegSkelAsmRep.FailureCodes.Contains(TEXT("NANITE_ASSEMBLY_NEGATIVE_SCALE_INVERTED_WINDING")));

	return true;
}

namespace ADOPoseTestHelpers
{
	struct FBoneDef
	{
		const TCHAR* Name;
		int32 ParentIdx;
		FTransform LocalRefPose;
	};

	USkeletalMesh* BuildSkeletonOnlyMesh(const FString& Name, const TArray<FBoneDef>& Bones, int32 NumLods = 1)
	{
		USkeleton* Skel = NewObject<USkeleton>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), USkeleton::StaticClass(), FName(*(Name + TEXT("_Skel")))),
			RF_Transient);
		{
			FReferenceSkeletonModifier Mod(Skel);
			for (const FBoneDef& B : Bones)
			{
				Mod.Add(FMeshBoneInfo(FName(B.Name), FString(B.Name), B.ParentIdx), B.LocalRefPose);
			}
		}
		USkeletalMesh* Mesh = NewObject<USkeletalMesh>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), USkeletalMesh::StaticClass(), FName(*Name)),
			RF_Transient);
		Mesh->SetSkeleton(Skel);
		Mesh->GetRefSkeleton() = Skel->GetReferenceSkeleton();
		Mesh->CalculateInvRefMatrices();
		Mesh->GetMaterials().Add(FSkeletalMaterial(UMaterial::GetDefaultMaterial(MD_Surface), true, false, TEXT("Default"), TEXT("Default")));

		const int32 SafeLodCount = FMath::Max(1, NumLods);
		for (int32 LodIdx = 0; LodIdx < SafeLodCount; ++LodIdx)
		{
			FSkeletalMeshLODInfo& LodInfo = Mesh->AddLODInfo();
			LodInfo.BuildSettings.bRecomputeNormals = false;
			LodInfo.BuildSettings.bRecomputeTangents = false;
			LodInfo.ScreenSize.Default = (LodIdx == 0) ? 1.0f : (0.5f / static_cast<float>(LodIdx));
			if (FSkeletalMeshModel* ImportedModel = Mesh->GetImportedModel())
			{
				while (ImportedModel->LODModels.Num() <= LodIdx)
				{
					ImportedModel->LODModels.Add(new FSkeletalMeshLODModel());
				}
			}

			// Attach a minimal single triangle so USkeletalMesh::Build() creates valid FSkeletalMeshRenderData
			// and USkeletalMeshComponent::RefreshBoneTransforms() evaluates real CS transforms with zero warnings.
			FMeshDescription MD;
			FSkeletalMeshAttributes Attrs(MD);
			Attrs.Register();
			{
				const FReferenceSkeleton& Ref = Mesh->GetRefSkeleton();
				auto BNames = Attrs.GetBoneNames();
				auto BParents = Attrs.GetBoneParentIndices();
				auto BPoses = Attrs.GetBonePoses();
				for (int32 b = 0; b < Ref.GetRawBoneNum(); ++b)
				{
					const FBoneID BID = Attrs.CreateBone();
					BNames[BID] = Ref.GetBoneName(b);
					BParents[BID] = Ref.GetRawParentIndex(b);
					BPoses[BID] = Ref.GetRawRefBonePose()[b];
				}
			}
			const FPolygonGroupID PG = MD.CreatePolygonGroup();
			Attrs.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("Default");
			TVertexAttributesRef<FVector3f> VPos = MD.GetVertexPositions();
			FSkinWeightsVertexAttributesRef VSW = Attrs.GetVertexSkinWeights();
			TVertexInstanceAttributesRef<FVector3f> INorm = Attrs.GetVertexInstanceNormals();
			TVertexInstanceAttributesRef<FVector3f> ITan = Attrs.GetVertexInstanceTangents();
			TVertexInstanceAttributesRef<FVector2f> IUV = Attrs.GetVertexInstanceUVs();
			IUV.SetNumChannels(1);
			const UE::AnimationCore::FBoneWeights RootW = UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(0, 1.0f) });
			const int32 LastBoneIdx = FMath::Max(0, Bones.Num() - 1);
			const int32 MidBoneIdx = FMath::Clamp(Bones.Num() - 2, 0, LastBoneIdx);
			const UE::AnimationCore::FBoneWeights MidW = UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(static_cast<FBoneIndexType>(MidBoneIdx), 1.0f) });
			const UE::AnimationCore::FBoneWeights LastW = UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(static_cast<FBoneIndexType>(LastBoneIdx), 1.0f) });
			const FVertexID V0 = MD.CreateVertex();
			const FVertexID V1 = MD.CreateVertex();
			const FVertexID V2 = MD.CreateVertex();
			VPos[V0] = FVector3f(0.0f, 0.0f, 0.0f);
			VPos[V1] = FVector3f(10.0f, 0.0f, 0.0f);
			VPos[V2] = FVector3f(0.0f, 10.0f, 0.0f);
			VSW.Set(V0, RootW);
			VSW.Set(V1, (SafeLodCount > 1) ? MidW : RootW);
			VSW.Set(V2, (SafeLodCount > 1) ? LastW : RootW);
			auto MkI = [&](FVertexID V, FVector2f UV)
			{
				const FVertexInstanceID I = MD.CreateVertexInstance(V);
				INorm[I] = FVector3f(0.0f, 0.0f, 1.0f);
				ITan[I] = FVector3f(1.0f, 0.0f, 0.0f);
				IUV.Set(I, 0, UV);
				return I;
			};
			MD.CreateTriangle(PG, { MkI(V0, FVector2f(0.0f, 0.0f)), MkI(V1, FVector2f(1.0f, 0.0f)), MkI(V2, FVector2f(0.0f, 1.0f)) });

			Mesh->CreateMeshDescription(LodIdx, MoveTemp(MD));
			Mesh->CommitMeshDescription(LodIdx);
		}

		Mesh->Build();
		FAssetCompilingManager::Get().FinishAllCompilation();
		return Mesh;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOPoseIntegrityWholeRigHeadDriftTest,
	"AgentDataOptics.PoseIntegrity.WholeRigHeadPoseDriftAndAutoFix",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOPoseIntegrityWholeRigHeadDriftTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("AgentDataOpticsSubsystem available"), Sub);
	if (!Sub) return false;

	// Body RefSkeleton has head at Z=162 cm; Face DNA RefSkeleton has head at Z=168 cm (60 mm unmatched!)
	const TArray<ADOPoseTestHelpers::FBoneDef> BodyBones = {
		{ TEXT("root"),     INDEX_NONE, FTransform::Identity },
		{ TEXT("pelvis"),   0, FTransform(FVector(0.0, 0.0, 90.0)) },
		{ TEXT("spine_05"), 1, FTransform(FVector(0.0, 0.0, 50.0)) },
		{ TEXT("neck_01"),  2, FTransform(FVector(0.0, 0.0, 10.0)) },
		{ TEXT("head"),     3, FTransform(FVector(0.0, 0.0, 12.0)) }
	};
	const TArray<ADOPoseTestHelpers::FBoneDef> FaceBones = {
		{ TEXT("root"),         INDEX_NONE, FTransform::Identity },
		{ TEXT("pelvis"),       0, FTransform(FVector(0.0, 0.0, 90.0)) },
		{ TEXT("spine_05"),     1, FTransform(FVector(0.0, 0.0, 50.0)) },
		{ TEXT("neck_01"),      2, FTransform(FVector(0.0, 0.0, 14.0)) },
		{ TEXT("head"),         3, FTransform(FVector(0.0, 0.0, 14.0)) },
		{ TEXT("FACIAL_C_Jaw"), 4, FTransform(FVector(0.0, 8.0, -4.0)) }
	};

	TStrongObjectPtr<USkeletalMesh> BodyMesh(ADOPoseTestHelpers::BuildSkeletonOnlyMesh(TEXT("ADO_WholeRig_Body"), BodyBones));
	TStrongObjectPtr<USkeletalMesh> FaceMesh(ADOPoseTestHelpers::BuildSkeletonOnlyMesh(TEXT("ADO_WholeRig_Face"), FaceBones));

	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("Preview world valid"), World);
	if (!World) return false;

	AActor* Host = World->SpawnActor<AActor>();
	USkeletalMeshComponent* BodyComp = NewObject<USkeletalMeshComponent>(Host, TEXT("Body"));
	BodyComp->SetSkeletalMesh(BodyMesh.Get());
	Host->SetRootComponent(BodyComp);
	BodyComp->RegisterComponent();
	BodyComp->InitAnim(true);
	BodyComp->RefreshBoneTransforms();

	USkeletalMeshComponent* FaceComp = NewObject<USkeletalMeshComponent>(Host, TEXT("Face"));
	FaceComp->SetSkeletalMesh(FaceMesh.Get());
	FaceComp->SetupAttachment(BodyComp);
	FaceComp->RegisterComponent();
	FaceComp->InitAnim(true);
	FaceComp->RefreshBoneTransforms();

	// Simulate CopyPoseFromMesh overwriting Face's neck_01/head with Body's unmatched CS pose + spurious 12-deg pitch offset
	{
		TArray<FTransform>& FaceCS = FaceComp->GetEditableComponentSpaceTransforms();
		FaceCS = FaceComp->GetComponentSpaceTransforms();
		const FQuat SpuriousTilt(FVector(1.0, 0.0, 0.0), FMath::DegreesToRadians(12.0));
		FaceCS[3] = FTransform(SpuriousTilt, FVector(0.0, 0.0, 150.0)); // Body's neck_01 Z=150 vs Face DNA Z=154
		FaceCS[4] = FTransform(SpuriousTilt, FVector(0.0, 0.0, 162.0)); // Body's head Z=162 vs Face DNA Z=168 (-60 mm!)
		FaceCS[5] = FTransform(FVector(0.0, 8.0, -4.0)) * FaceCS[4];
		FaceComp->ApplyEditedComponentSpaceTransforms();
	}

	// 1. BEFORE AutoFix: fails METAHUMAN_WHOLE_RIG_HEAD_DRIVEN_BY_UNMATCHED_BODY
	const FADOMetaHumanFaceBodyPoseDriftReport BeforeRep = Sub->AuditMetaHumanFaceBodyPoseDrift(BodyComp, FaceComp, 1.0f, 1.0f);
	TestFalse(TEXT("Unmatched CopyPose Face/Body fails pose drift audit"), BeforeRep.bPassed);
	TestTrue(TEXT("Before audit flags METAHUMAN_WHOLE_RIG_HEAD_DRIVEN_BY_UNMATCHED_BODY"),
		BeforeRep.FailureCodes.Contains(TEXT("METAHUMAN_WHOLE_RIG_HEAD_DRIVEN_BY_UNMATCHED_BODY")));
	TestTrue(TEXT("Before audit flags METAHUMAN_HEAD_BODY_REFSKELETON_MISMATCH"),
		BeforeRep.FailureCodes.Contains(TEXT("METAHUMAN_HEAD_BODY_REFSKELETON_MISMATCH")));
	TestTrue(TEXT("Before audit flags METAHUMAN_FACE_SPURIOUS_RBF_DRIVER_OFFSET"),
		BeforeRep.FailureCodes.Contains(TEXT("METAHUMAN_FACE_SPURIOUS_RBF_DRIVER_OFFSET")));
	TestTrue(TEXT("LiveHeadShiftFromDnaRefMm >= 55 mm"), BeforeRep.LiveHeadShiftFromDnaRefMm >= 55.0f);

	// 2. Apply Stock-UE-5.9 AutoFixMetaHumanWholeRigHeadPose
	const FADOMetaHumanWholeRigHeadPoseFixReport FixRep = Sub->AutoFixMetaHumanWholeRigHeadPose(BodyComp, FaceComp, true, true);
	TestTrue(FString::Printf(TEXT("AutoFixMetaHumanWholeRigHeadPose succeeds (%s)"), *FixRep.SummaryLog), FixRep.bSuccess);
	TestTrue(TEXT("AutoFix detached Face from Body"), FixRep.bDetachedFaceFromBody);
	TestTrue(TEXT("Face is no longer attached to Body"), FaceComp->GetAttachParent() != BodyComp);
	TestTrue(TEXT("AfterHeadShiftMm snapped to 0.00 mm (<= 0.05 mm)"), FixRep.AfterHeadShiftMm <= 0.05f);
	TestTrue(TEXT("AfterNeckShearMm snapped to 0.00 mm (<= 0.05 mm)"), FixRep.AfterNeckShearMm <= 0.05f);

	// 3. AFTER AutoFix: re-audit PASSES!
	const FADOMetaHumanFaceBodyPoseDriftReport AfterRep = Sub->AuditMetaHumanFaceBodyPoseDrift(BodyComp, FaceComp, 1.0f, 1.0f);
	TestTrue(FString::Printf(TEXT("Re-audit PASSES after AutoFix (%s)"), *AfterRep.SummaryLog), AfterRep.bPassed);
	TestTrue(TEXT("After LiveHeadShiftFromDnaRefMm <= 0.05 mm"), AfterRep.LiveHeadShiftFromDnaRefMm <= 0.05f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOPoseIntegrityBoneStretchTest,
	"AgentDataOptics.PoseIntegrity.SkeletalBoneStretchAudit",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOPoseIntegrityBoneStretchTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("AgentDataOpticsSubsystem available"), Sub);
	if (!Sub) return false;

	const TArray<ADOPoseTestHelpers::FBoneDef> LimbBones = {
		{ TEXT("root"),       INDEX_NONE, FTransform::Identity },
		{ TEXT("pelvis"),     0, FTransform(FVector(0.0, 0.0, 90.0)) },
		{ TEXT("spine_01"),   1, FTransform(FVector(0.0, 0.0, 20.0)) },
		{ TEXT("clavicle_l"), 2, FTransform(FVector(8.0, 0.0, 25.0)) },
		{ TEXT("upperarm_l"), 3, FTransform(FVector(14.0, 0.0, 0.0)) },
		{ TEXT("lowerarm_l"), 4, FTransform(FVector(24.0, 0.0, 0.0)) }, // 24.0 cm bind length
		{ TEXT("hand_l"),     5, FTransform(FVector(22.0, 0.0, 0.0)) },
		{ TEXT("ik_hand_l"),  0, FTransform(FVector(60.0, 0.0, 135.0)) } // helper skipped by default
	};

	TStrongObjectPtr<USkeletalMesh> LimbMesh(ADOPoseTestHelpers::BuildSkeletonOnlyMesh(TEXT("ADO_LimbStretch_Mesh"), LimbBones));

	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("Preview world valid"), World);
	if (!World) return false;

	AActor* Host = World->SpawnActor<AActor>();
	USkeletalMeshComponent* Comp = NewObject<USkeletalMeshComponent>(Host, TEXT("LimbComp"));
	Comp->SetSkeletalMesh(LimbMesh.Get());
	Host->SetRootComponent(Comp);
	Comp->RegisterComponent();
	Comp->InitAnim(true);
	Comp->RefreshBoneTransforms();

	// 1. Rest pose: exact 1.00x -> PASS
	const FADOSkeletalBoneStretchReport RestRep = Sub->AuditSkeletalBoneStretchAndProportions(Comp, 1.05f, 0.95f, 1.0f);
	TestTrue(FString::Printf(TEXT("Rest pose passes bone stretch audit (%s)"), *RestRep.SummaryLog), RestRep.bPassed);
	TestTrue(TEXT("Rest pose MaxBoneStretchRatio ~1.00x"), FMath::IsNearlyEqual(RestRep.MaxBoneStretchRatio, 1.0f, 0.01f));
	TestTrue(TEXT("Rest pose MinBoneCompressionRatio ~1.00x"), FMath::IsNearlyEqual(RestRep.MinBoneCompressionRatio, 1.0f, 0.01f));
	TestEqual(TEXT("Evaluated 5 non-helper bones (spine_01..hand_l, excluding root/pelvis/ik_hand_l)"), RestRep.EvaluatedBoneCount, 5);

	// 2. Artificially stretch lowerarm_l to 1.25x (24 cm -> 30 cm, shifting hand_l rigidly by +6 cm) -> FAIL
	{
		TArray<FTransform>& CS = Comp->GetEditableComponentSpaceTransforms();
		CS = Comp->GetComponentSpaceTransforms();
		CS[5].AddToTranslation(FVector(6.0, 0.0, 0.0)); // lowerarm_l 24 -> 30 cm (1.25x)
		CS[6].AddToTranslation(FVector(6.0, 0.0, 0.0)); // hand_l follows rigidly so only lowerarm_l stretches
		Comp->ApplyEditedComponentSpaceTransforms();
	}
	const FADOSkeletalBoneStretchReport StretchRep = Sub->AuditSkeletalBoneStretchAndProportions(Comp, 1.05f, 0.95f, 1.0f);
	TestFalse(TEXT("1.25x stretched lowerarm_l fails audit"), StretchRep.bPassed);
	TestEqual(TEXT("Stretch failure code is SKELETAL_POSE_BONE_STRETCH_DETECTED"),
		StretchRep.FailureCode, FString(TEXT("SKELETAL_POSE_BONE_STRETCH_DETECTED")));
	TestEqual(TEXT("WorstBoneName is lowerarm_l"), StretchRep.WorstBoneName, FString(TEXT("lowerarm_l")));
	TestTrue(TEXT("MaxBoneStretchRatio ~1.25x"), FMath::IsNearlyEqual(StretchRep.MaxBoneStretchRatio, 1.25f, 0.02f));
	TestTrue(TEXT("StretchedBoneSummaries populated"), StretchRep.StretchedBoneSummaries.Num() == 1);

	// 3. Compress lowerarm_l to 0.80x (24 cm -> 19.2 cm) -> FAIL SKELETAL_POSE_BONE_COMPRESSION_DETECTED
	{
		Comp->InitAnim(true);
		Comp->RefreshBoneTransforms();
		TArray<FTransform>& CS = Comp->GetEditableComponentSpaceTransforms();
		CS = Comp->GetComponentSpaceTransforms();
		CS[5].AddToTranslation(FVector(-4.8, 0.0, 0.0));
		CS[6].AddToTranslation(FVector(-4.8, 0.0, 0.0));
		Comp->ApplyEditedComponentSpaceTransforms();
	}
	const FADOSkeletalBoneStretchReport CompRep = Sub->AuditSkeletalBoneStretchAndProportions(Comp, 1.05f, 0.95f, 1.0f);
	TestFalse(TEXT("0.80x compressed lowerarm_l fails audit"), CompRep.bPassed);
	TestEqual(TEXT("Compression failure code is SKELETAL_POSE_BONE_COMPRESSION_DETECTED"),
		CompRep.FailureCode, FString(TEXT("SKELETAL_POSE_BONE_COMPRESSION_DETECTED")));
	TestTrue(TEXT("MinBoneCompressionRatio ~0.80x"), FMath::IsNearlyEqual(CompRep.MinBoneCompressionRatio, 0.80f, 0.02f));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOPoseIntegrityUafEditorPoseTest,
	"AgentDataOptics.PoseIntegrity.UafEditorPoseAudit",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOPoseIntegrityUafEditorPoseTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("AgentDataOpticsSubsystem available"), Sub);
	if (!Sub) return false;

	const TArray<ADOPoseTestHelpers::FBoneDef> BodyBones = {
		{ TEXT("root"),    INDEX_NONE, FTransform::Identity },
		{ TEXT("pelvis"),  0, FTransform(FVector(0.0, 0.0, 90.0)) },
		{ TEXT("neck_01"), 1, FTransform(FVector(0.0, 0.0, 60.0)) },
		{ TEXT("head"),    2, FTransform(FVector(0.0, 0.0, 14.0)) }
	};
	const TArray<ADOPoseTestHelpers::FBoneDef> FaceBones = {
		{ TEXT("root"),         INDEX_NONE, FTransform::Identity },
		{ TEXT("pelvis"),       0, FTransform(FVector(0.0, 0.0, 90.0)) },
		{ TEXT("neck_01"),      1, FTransform(FVector(0.0, 0.0, 60.0)) },
		{ TEXT("head"),         2, FTransform(FVector(0.0, 0.0, 14.0)) },
		{ TEXT("FACIAL_C_Jaw"), 3, FTransform(FVector(0.0, 7.0, -4.0)) }
	};

	TStrongObjectPtr<USkeletalMesh> BodyMesh(ADOPoseTestHelpers::BuildSkeletonOnlyMesh(TEXT("ADO_Uaf_Body"), BodyBones));
	TStrongObjectPtr<USkeletalMesh> FaceMesh(ADOPoseTestHelpers::BuildSkeletonOnlyMesh(TEXT("ADO_Uaf_Face"), FaceBones));

	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("Preview world valid"), World);
	if (!World) return false;

	AActor* Actor = World->SpawnActor<AActor>();
	USkeletalMeshComponent* BodyComp = NewObject<USkeletalMeshComponent>(Actor, TEXT("Body"));
	BodyComp->SetSkeletalMesh(BodyMesh.Get());
	Actor->SetRootComponent(BodyComp);
	BodyComp->RegisterComponent();
	BodyComp->InitAnim(true);
	BodyComp->RefreshBoneTransforms();

	// Replicate UAF MetaHuman Editor drop: bEnableAnimation = false prevents InitAnim -> bHasValidBoneTransform stays false!
	USkeletalMeshComponent* FaceComp = NewObject<USkeletalMeshComponent>(Actor, TEXT("Face"));
	FaceComp->bEnableAnimation = false;
	FaceComp->SetSkeletalMesh(FaceMesh.Get());
	FaceComp->SetupAttachment(BodyComp);
	FaceComp->RegisterComponent();

	// 1. Unfinalized Face bone transform flag MUST fail UAF_FACE_INVALID_BONE_TRANSFORM_FLAG
	const FADOUafMetaHumanEditorPoseReport FlagRep = Sub->AuditUafMetaHumanEditorPose(Actor, 1.5f, 1.5f);
	TestFalse(TEXT("Unfinalized UAF Face fails audit"), FlagRep.bPassed);
	TestFalse(TEXT("Face bHasValidBoneTransform reported false"), FlagRep.bFaceHasValidBoneTransform);
	TestTrue(TEXT("Reports UAF_FACE_INVALID_BONE_TRANSFORM_FLAG"),
		FlagRep.FailureCodes.Contains(TEXT("UAF_FACE_INVALID_BONE_TRANSFORM_FLAG")));

	// 2. AutoFix finalizes bone transforms cleanly -> PASS
	const FADOUafMetaHumanEditorPoseFixReport FixFlag = Sub->AutoFixUafMetaHumanEditorPose(Actor, true, true);
	TestTrue(FString::Printf(TEXT("AutoFixUafMetaHumanEditorPose fixes invalid bone transform flag (%s)"), *FixFlag.SummaryLog), FixFlag.bSuccess);
	TestTrue(TEXT("Finalized Face bone transforms"), FixFlag.bFinalizedFaceBoneTransforms);

	// 3. Inject facial deformation (+20 mm jaw drift) AND Body<->Face head desync (+25 mm) -> BOTH caught, then AutoFixed!
	{
		TArray<FTransform>& FaceCS = FaceComp->GetEditableComponentSpaceTransforms();
		FaceCS = FaceComp->GetComponentSpaceTransforms();
		FaceCS[3].AddToTranslation(FVector(0.0, 2.5, 0.0));  // +25 mm head desync vs Body
		FaceCS[4].AddToTranslation(FVector(0.0, 4.5, -2.0)); // +20 mm facial jaw deformation relative to head
		FaceComp->ApplyEditedComponentSpaceTransforms();
	}
	const FADOUafMetaHumanEditorPoseReport DeformedRep = Sub->AuditUafMetaHumanEditorPose(Actor, 1.5f, 1.5f);
	TestFalse(TEXT("Deformed & desynced UAF Face fails audit"), DeformedRep.bPassed);
	TestTrue(TEXT("Detects UAF_METAHUMAN_FACE_EDITOR_POSE_DEFORMED"),
		DeformedRep.FailureCodes.Contains(TEXT("UAF_METAHUMAN_FACE_EDITOR_POSE_DEFORMED")));
	TestTrue(TEXT("Detects UAF_METAHUMAN_BODY_FACE_NECK_DESYNC"),
		DeformedRep.FailureCodes.Contains(TEXT("UAF_METAHUMAN_BODY_FACE_NECK_DESYNC")));
	TestTrue(TEXT("FaceNeutralMaxDriftMm >= 15 mm"), DeformedRep.FaceNeutralMaxDriftMm >= 15.0f);
	TestTrue(TEXT("HeadNeckDesyncMm >= 20 mm"), DeformedRep.HeadNeckDesyncMm >= 20.0f);

	const FADOUafMetaHumanEditorPoseFixReport FixDef = Sub->AutoFixUafMetaHumanEditorPose(Actor, true, true);
	TestTrue(FString::Printf(TEXT("AutoFixUafMetaHumanEditorPose repairs deformation & desync (%s)"), *FixDef.SummaryLog), FixDef.bSuccess);
	TestTrue(TEXT("Aligned Face structural bones to Body"), FixDef.bAlignedFaceStructuralBones);
	TestTrue(TEXT("AfterFaceNeutralMaxDriftMm <= 0.05 mm"), FixDef.AfterFaceNeutralMaxDriftMm <= 0.05f);
	TestTrue(TEXT("AfterHeadNeckDesyncMm <= 0.05 mm"), FixDef.AfterHeadNeckDesyncMm <= 0.05f);

	const FADOUafMetaHumanEditorPoseReport AfterClean = Sub->AuditUafMetaHumanEditorPose(Actor, 1.5f, 1.5f);
	TestTrue(FString::Printf(TEXT("Re-audit PASSES after AutoFix (%s)"), *AfterClean.SummaryLog), AfterClean.bPassed);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOLumenLookdevUnlitBackdropAuditTest,
	"AgentDataOptics.LumenLookdev.UnlitBackdropShadowAndDfaoAudit",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOLumenLookdevUnlitBackdropAuditTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("AgentDataOpticsSubsystem available"), Sub);
	if (!Sub) return false;

	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("Preview world valid"), World);
	if (!World) return false;

	// Build a compiled non-fallback lit BasicShapeMaterial MID for the subject (passes both Hardware RHI and -NullRHI)
	// and an MSM_Unlit material for the backdrop plane
	UMaterialInterface* BasicShapeMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	TestNotNull(TEXT("BasicShapeMaterial loaded"), BasicShapeMat);
	if (!BasicShapeMat) return false;
	TStrongObjectPtr<UMaterialInstanceDynamic> SubjectMat(UMaterialInstanceDynamic::Create(BasicShapeMat, GetTransientPackage()));
	TestNotNull(TEXT("Subject MID created"), SubjectMat.Get());
	if (!SubjectMat.IsValid()) return false;
	SubjectMat->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.35f, 0.38f, 0.42f, 1.0f));
	TStrongObjectPtr<UMaterial> UnlitBackdropMat(NewObject<UMaterial>(
		GetTransientPackage(),
		MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_UnlitBackdropMat")),
		RF_Transient));
	UnlitBackdropMat->SetShadingModel(MSM_Unlit);

	AActor* SubjectActor = World->SpawnActor<AActor>();
	UDynamicMeshComponent* SubjectComp = ADOTestHelpers::AttachCylinder(SubjectActor, TEXT("HeroMesh"), 25.0, 0.0, 120.0, true);
	SubjectComp->SetMaterial(0, SubjectMat.Get());

	// Nearby unlit flat plane with CastShadow=true and bAffectDistanceFieldLighting=true (UE 5.9 Known Issue #5)
	UStaticMesh* PlaneMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane"));
	TestNotNull(TEXT("Engine Plane StaticMesh loaded"), PlaneMesh);
	if (!PlaneMesh) return false;

	AActor* BackdropActor = World->SpawnActor<AActor>();
	UStaticMeshComponent* BackdropComp = NewObject<UStaticMeshComponent>(BackdropActor, TEXT("UnlitCardPlane"));
	BackdropComp->SetStaticMesh(PlaneMesh);
	BackdropComp->SetMaterial(0, UnlitBackdropMat.Get());
	BackdropComp->CastShadow = true;
	BackdropComp->bAffectDistanceFieldLighting = true;
	BackdropActor->SetRootComponent(BackdropComp);
	BackdropActor->SetActorLocationAndRotation(FVector(0.0, -180.0, 60.0), FRotator(90.0, 0.0, 0.0));
	BackdropActor->SetActorScale3D(FVector(3.0, 3.0, 1.0));
	BackdropComp->RegisterComponent();

	// 1. Shadow/DFAO-casting unlit plane MUST FAIL LOOKDEV_UNLIT_BACKDROP_CASTS_SHADOW_OR_DFAO
	const FADOLumenLookdevReport FailRep = Sub->RunLumenLookdevDataOptics(SubjectActor, 128);
	TestFalse(TEXT("Unlit backdrop casting shadows/DFAO fails LumenLookdev audit"), FailRep.bPassed);
	TestEqual(TEXT("FailureCode is LOOKDEV_UNLIT_BACKDROP_CASTS_SHADOW_OR_DFAO"),
		FailRep.FailureCode, FString(TEXT("LOOKDEV_UNLIT_BACKDROP_CASTS_SHADOW_OR_DFAO")));
	TestEqual(TEXT("ShadowCastingBackdropCount == 1"), FailRep.ShadowCastingBackdropCount, 1);
	TestEqual(TEXT("ShadowCastingBackdropNames has 1 entry"), FailRep.ShadowCastingBackdropNames.Num(), 1);

	// 2. Disabling CastShadow & bAffectDistanceFieldLighting -> PASS!
	BackdropComp->CastShadow = false;
	BackdropComp->bAffectDistanceFieldLighting = false;
	const FADOLumenLookdevReport PassRep = Sub->RunLumenLookdevDataOptics(SubjectActor, 128);
	TestTrue(FString::Printf(TEXT("Disabling CastShadow & DFAO passes LumenLookdev audit (%s)"), *PassRep.SummaryLog), PassRep.bPassed);
	TestEqual(TEXT("ShadowCastingBackdropCount == 0 after fix"), PassRep.ShadowCastingBackdropCount, 0);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOBugHunt2RegressionsTest,
	"AgentDataOptics.Core.BugHunt2Regressions",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOBugHunt2RegressionsTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("AgentDataOpticsSubsystem available"), Sub);
	if (!Sub) return false;

	// (a) UMG premultiplied sRGB alpha contrast (25% white over Dark Dungeon passes WCAG > 4.5:1
	//     instead of A^1.2 darkening fail; transparent-pixel RGB diff ignored in HoverPixelDiffRatio)
	{
		constexpr int32 W = 160;
		constexpr int32 H = 90;
		TArray<FColor> PremulHud;
		PremulHud.Init(FColor(0, 0, 0, 0), W * H);
		for (int32 y = 25; y < 65; ++y)
		{
			for (int32 x = 60; x < 100; ++x)
			{
				// 25% white premultiplied in sRGB: R=G=B=A=64 -> straight white (1.0) at 25% alpha
				// Linear composite over Dark Dungeon (~0.0052) gives ~0.255 -> WCAG ~5.5:1 (> 4.5:1).
				PremulHud[y * W + x] = FColor(64, 64, 64, 64);
			}
		}
		TArray<FColor> HoverHud = PremulHud;
		for (int32 y = 0; y < 50; ++y)
		{
			for (int32 x = 0; x < 50; ++x)
			{
				// Fully transparent (A == 0) RGB garbage must NOT inflate HoverPixelDiffRatio
				HoverHud[y * W + x] = FColor(255, 128, 64, 0);
			}
		}
		const ADO_NS::FUmgHudOpticsReport PremulRep = ADO_NS::RunUmgHudBufferDataOptics(
			PremulHud, W, H, &HoverHud, 0.005f, 4.5f, 2.0f, TEXT(""), /*bPremultipliedAlpha=*/true);
		TestTrue(FString::Printf(TEXT("25%% premultiplied sRGB white over Dark Dungeon passes WCAG > 4.5:1 (Dungeon=%.2f, %s)"),
			PremulRep.MeanWcagContrastOnDungeon, *PremulRep.SummaryLog),
			PremulRep.bPassed && PremulRep.MeanWcagContrastOnDungeon > 4.5f);
		TestTrue(FString::Printf(TEXT("Transparent-pixel RGB diff ignored in HoverPixelDiffRatio (got %.4f)"),
			PremulRep.HoverPixelDiffRatio),
			PremulRep.HoverPixelDiffRatio <= 0.001f);
	}

	// (b) LevelGrounding: buried 60 cm actor detected as bSunk (not Unsupported),
	//     and attached child actor ignored (does not mask a floating parent)
	{
		FPreviewScene::ConstructionValues CV;
		CV.SetTransactional(false);
		CV.SetCreatePhysicsScene(false);
		FPreviewScene Scene(CV);
		UWorld* World = Scene.GetWorld();
		TestNotNull(TEXT("LevelGrounding regression preview world valid"), World);
		if (!World) return false;

		AActor* Floor = World->SpawnActor<AActor>();
		ADOTestHelpers::AttachCylinder(Floor, TEXT("FloorSlab"), 400.0, -10.0, 0.0, true);

		// Actor buried 60 cm below floor (bottom Z = -60 cm, top Z = +40 cm)
		AActor* BuriedProp = World->SpawnActor<AActor>();
		ADOTestHelpers::AttachCylinder(BuriedProp, TEXT("BuriedProp60cm"), 20.0, -60.0, 40.0, true);
		BuriedProp->SetActorLocation(FVector(-120.0, 0.0, 0.0));

		const FADOLevelGroundingReport BuriedRep = Sub->RunLevelGroundingDataOptics(
			{ BuriedProp }, 15.0f, 25.0f, 200.0f, TEXT(""), World);
		TestFalse(TEXT("60 cm buried actor fails grounding"), BuriedRep.bPassed);
		TestEqual(TEXT("60 cm buried actor counted as sunk"), BuriedRep.SunkActorCount, 1);
		TestEqual(TEXT("60 cm buried actor NOT misclassified as unsupported"), BuriedRep.UnsupportedActorCount, 0);
		TestTrue(TEXT("60 cm buried actor metric bSunk == true"),
			BuriedRep.ActorMetrics.Num() == 1 && BuriedRep.ActorMetrics[0].bSunk);

		// Floating parent (+30 cm above floor) with an attached child directly underneath its bottom face
		AActor* ParentFloating = World->SpawnActor<AActor>();
		ADOTestHelpers::AttachCylinder(ParentFloating, TEXT("ParentFloating"), 20.0, 30.0, 80.0, true);
		ParentFloating->SetActorLocation(FVector(120.0, 0.0, 0.0));

		AActor* AttachedChild = World->SpawnActor<AActor>();
		ADOTestHelpers::AttachCylinder(AttachedChild, TEXT("AttachedChildUnder"), 25.0, 20.0, 30.0, true);
		AttachedChild->SetActorLocation(FVector(120.0, 0.0, 0.0));
		AttachedChild->AttachToActor(ParentFloating, FAttachmentTransformRules::KeepWorldTransform);

		const FADOLevelGroundingReport ParentFloatRep = Sub->RunLevelGroundingDataOptics(
			{ ParentFloating }, 15.0f, 25.0f, 200.0f, TEXT(""), World);
		TestFalse(TEXT("Floating parent with attached child underneath fails grounding"), ParentFloatRep.bPassed);
		TestEqual(TEXT("Floating parent counted as floating (attached child ignored)"), ParentFloatRep.FloatingActorCount, 1);
		TestTrue(FString::Printf(TEXT("Floating parent gap > 250 mm to real floor (got %.1f mm)"), ParentFloatRep.WorstFloatingGapMm),
			ParentFloatRep.WorstFloatingGapMm > 250.0f);
	}

	// (c) LumenLookdev: hidden-in-game and null-mesh "Backdrop" components NOT falsely flagged
	{
		FPreviewScene::ConstructionValues CV;
		CV.SetTransactional(false);
		CV.SetCreatePhysicsScene(false);
		FPreviewScene Scene(CV);
		UWorld* World = Scene.GetWorld();
		TestNotNull(TEXT("LumenLookdev regression preview world valid"), World);
		if (!World) return false;

		UMaterialInterface* BasicShapeMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
		UStaticMesh* PlaneMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane"));
		TestNotNull(TEXT("BasicShapeMaterial loaded for BugHunt2"), BasicShapeMat);
		TestNotNull(TEXT("Engine Plane loaded for BugHunt2"), PlaneMesh);
		if (!BasicShapeMat || !PlaneMesh) return false;

		TStrongObjectPtr<UMaterialInstanceDynamic> SubjectMat(UMaterialInstanceDynamic::Create(BasicShapeMat, GetTransientPackage()));
		SubjectMat->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.35f, 0.38f, 0.42f, 1.0f));
		TStrongObjectPtr<UMaterial> UnlitMat(NewObject<UMaterial>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_BugHunt2_UnlitBackdrop")),
			RF_Transient));
		UnlitMat->SetShadingModel(MSM_Unlit);

		AActor* SubjectActor = World->SpawnActor<AActor>();
		UDynamicMeshComponent* SubjectComp = ADOTestHelpers::AttachCylinder(SubjectActor, TEXT("HeroMesh"), 25.0, 0.0, 120.0, true);
		SubjectComp->SetMaterial(0, SubjectMat.Get());

		// Actor hidden in game with a backdrop plane casting shadow/DFAO -> must be ignored
		AActor* HiddenActorBackdrop = World->SpawnActor<AActor>();
		UStaticMeshComponent* HiddenActorComp = NewObject<UStaticMeshComponent>(HiddenActorBackdrop, TEXT("BackdropHiddenActorPlane"));
		HiddenActorComp->SetStaticMesh(PlaneMesh);
		HiddenActorComp->SetMaterial(0, UnlitMat.Get());
		HiddenActorComp->CastShadow = true;
		HiddenActorComp->bAffectDistanceFieldLighting = true;
		HiddenActorBackdrop->SetRootComponent(HiddenActorComp);
		HiddenActorBackdrop->SetActorLocationAndRotation(FVector(0.0, -180.0, 60.0), FRotator(90.0, 0.0, 0.0));
		HiddenActorBackdrop->SetActorHiddenInGame(true);
		HiddenActorComp->RegisterComponent();

		// Component hidden in game -> must be ignored
		AActor* HiddenCompActor = World->SpawnActor<AActor>();
		UStaticMeshComponent* HiddenComp = NewObject<UStaticMeshComponent>(HiddenCompActor, TEXT("BackdropHiddenCompPlane"));
		HiddenComp->SetStaticMesh(PlaneMesh);
		HiddenComp->SetMaterial(0, UnlitMat.Get());
		HiddenComp->CastShadow = true;
		HiddenComp->bAffectDistanceFieldLighting = true;
		HiddenComp->SetHiddenInGame(true);
		HiddenCompActor->SetRootComponent(HiddenComp);
		HiddenCompActor->SetActorLocationAndRotation(FVector(0.0, -180.0, 60.0), FRotator(90.0, 0.0, 0.0));
		HiddenComp->RegisterComponent();

		// Visible "Backdrop" UStaticMeshComponent with null StaticMesh -> renders nothing, must NOT be flagged
		AActor* NullMeshBackdropActor = World->SpawnActor<AActor>();
		UStaticMeshComponent* NullMeshComp = NewObject<UStaticMeshComponent>(NullMeshBackdropActor, TEXT("BackdropNullMeshPlaceholder"));
		NullMeshComp->SetStaticMesh(nullptr);
		NullMeshComp->CastShadow = true;
		NullMeshComp->bAffectDistanceFieldLighting = true;
		NullMeshBackdropActor->SetRootComponent(NullMeshComp);
		NullMeshBackdropActor->SetActorLocation(FVector(0.0, -180.0, 60.0));
		NullMeshComp->RegisterComponent();

		const FADOLumenLookdevReport BackdropRep = Sub->RunLumenLookdevDataOptics(SubjectActor, 128);
		TestTrue(FString::Printf(TEXT("Hidden-in-game & null-mesh Backdrop components pass LumenLookdev (%s)"), *BackdropRep.SummaryLog),
			BackdropRep.bPassed);
		TestEqual(TEXT("ShadowCastingBackdropCount == 0 for hidden/null-mesh backdrops"), BackdropRep.ShadowCastingBackdropCount, 0);
		TestNotEqual(TEXT("FailureCode is not LOOKDEV_UNLIT_BACKDROP_CASTS_SHADOW_OR_DFAO"),
			BackdropRep.FailureCode, FString(TEXT("LOOKDEV_UNLIT_BACKDROP_CASTS_SHADOW_OR_DFAO")));
	}

	// (d) TopologyAudit: fine watertight mesh (0.3 mm edges) NOT falsely flagged as TOPO_UNWELDED_SEAMS,
	//     AND mesh with a NaN vertex rejected (!bPassed)
	{
		auto BuildGridMesh = [](const FString& Name, int32 N, float StepCm, bool bInjectNaN, bool bRunBuild) -> UStaticMesh*
		{
			UStaticMesh* SM = NewObject<UStaticMesh>(
				GetTransientPackage(),
				MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), FName(*Name)),
				RF_Transient);
			SM->GetStaticMaterials().Add(FStaticMaterial(UMaterial::GetDefaultMaterial(MD_Surface), TEXT("MainMat"), TEXT("MainMat")));
			SM->SetNumSourceModels(1);
			FMeshDescription MD;
			FStaticMeshAttributes Attrs(MD);
			Attrs.Register();
			const FPolygonGroupID PG = MD.CreatePolygonGroup();
			Attrs.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("MainMat");
			TVertexAttributesRef<FVector3f> VPos = MD.GetVertexPositions();
			TVertexInstanceAttributesRef<FVector3f> INorm = Attrs.GetVertexInstanceNormals();
			TVertexInstanceAttributesRef<FVector2f> IUV = Attrs.GetVertexInstanceUVs();
			IUV.SetNumChannels(1);

			TArray<FVertexID> Grid;
			Grid.SetNum((N + 1) * (N + 1));
			for (int32 y = 0; y <= N; ++y)
			{
				for (int32 x = 0; x <= N; ++x)
				{
					const FVertexID V = MD.CreateVertex();
					if (bInjectNaN && x == 0 && y == 0)
					{
						VPos[V] = FVector3f(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f);
					}
					else
					{
						VPos[V] = FVector3f((x - N * 0.5f) * StepCm, (y - N * 0.5f) * StepCm, 0.0f);
					}
					Grid[y * (N + 1) + x] = V;
				}
			}
			auto MkI = [&](FVertexID V, int32 gx, int32 gy)
			{
				const FVertexInstanceID I = MD.CreateVertexInstance(V);
				INorm[I] = FVector3f(0.0f, 0.0f, 1.0f);
				IUV.Set(I, 0, FVector2f(static_cast<float>(gx) / static_cast<float>(N), static_cast<float>(gy) / static_cast<float>(N)));
				return I;
			};
			for (int32 y = 0; y < N; ++y)
			{
				for (int32 x = 0; x < N; ++x)
				{
					const FVertexID V00 = Grid[y * (N + 1) + x];
					const FVertexID V10 = Grid[y * (N + 1) + (x + 1)];
					const FVertexID V01 = Grid[(y + 1) * (N + 1) + x];
					const FVertexID V11 = Grid[(y + 1) * (N + 1) + (x + 1)];
					// UE LH front-face winding: Cross(P2 - P0, P1 - P0) points along +Z matching INorm.
					MD.CreateTriangle(PG, { MkI(V00, x, y), MkI(V11, x + 1, y + 1), MkI(V10, x + 1, y) });
					MD.CreateTriangle(PG, { MkI(V00, x, y), MkI(V01, x, y + 1), MkI(V11, x + 1, y + 1) });
				}
			}
			SM->CreateMeshDescription(0, MoveTemp(MD));
			SM->CommitMeshDescription(0);
			if (bRunBuild)
			{
				SM->Build(true);
			}
			return SM;
		};

		// 0.03 cm = 0.3 mm edges (< 0.45 mm weld tolerance), fully watertight
		TStrongObjectPtr<UStaticMesh> FineSM(BuildGridMesh(TEXT("ADO_BugHunt2_FineWatertight"), 8, 0.03f, false, true));
		const FADOMeshTopologyAuditReport FineAudit = Sub->AuditMeshOrGarmentTopology(FineSM.Get());
		TestTrue(TEXT("Fine 0.3 mm watertight mesh audit succeeds"), FineAudit.bSuccess);
		TestEqual(TEXT("Fine 0.3 mm watertight mesh has 0 unwelded seam verts"), FineAudit.UnweldedPanelSeamVertCount, 0);
		TestNotEqual(TEXT("Fine 0.3 mm watertight mesh not flagged TOPO_UNWELDED_SEAMS"),
			FineAudit.FailureCode, FString(TEXT("TOPO_UNWELDED_SEAMS")));
		TestTrue(FString::Printf(TEXT("Fine 0.3 mm watertight mesh passes clean (%s)"), *FineAudit.SummaryLog), FineAudit.bPassed);

		// Mesh containing a NaN vertex position -> must fail (!bPassed)
		TStrongObjectPtr<UStaticMesh> NanSM(BuildGridMesh(TEXT("ADO_BugHunt2_NanVertMesh"), 2, 2.0f, true, false));
		const FADOMeshTopologyAuditReport NanAudit = Sub->AuditMeshOrGarmentTopology(NanSM.Get());
		TestFalse(FString::Printf(TEXT("Mesh with NaN vertex rejected (!bPassed) (%s)"), *NanAudit.SummaryLog), NanAudit.bPassed);
		TestNotEqual(TEXT("Mesh with NaN vertex FailureCode is not NONE"), NanAudit.FailureCode, FString(TEXT("NONE")));
	}

	// (e) LodPoseParity: unknown bone in OptionalBonesToAuditCsv fails with LOD_PARITY_NO_AUDITED_BONES
	{
		const TArray<ADOPoseTestHelpers::FBoneDef> LodBones = {
			{ TEXT("root"),       INDEX_NONE, FTransform::Identity },
			{ TEXT("pelvis"),     0, FTransform(FVector(0.0, 0.0, 90.0)) },
			{ TEXT("spine_04"),   1, FTransform(FVector(0.0, 0.0, 30.0)) },
			{ TEXT("clavicle_l"), 2, FTransform(FVector(8.0, 0.0, 15.0)) }
		};
		TStrongObjectPtr<USkeletalMesh> TwoLodMesh(ADOPoseTestHelpers::BuildSkeletonOnlyMesh(TEXT("ADO_BugHunt2_2Lod"), LodBones, 2));
		TestEqual(TEXT("2-LOD test SkeletalMesh has 2 LODs"), TwoLodMesh->GetLODNum(), 2);

		FPreviewScene::ConstructionValues CV;
		CV.SetTransactional(false);
		CV.SetCreatePhysicsScene(false);
		FPreviewScene Scene(CV);
		AActor* Host = Scene.GetWorld()->SpawnActor<AActor>();
		USkeletalMeshComponent* Comp = NewObject<USkeletalMeshComponent>(Host, TEXT("TwoLodComp"));
		Comp->SetSkeletalMesh(TwoLodMesh.Get());
		Host->SetRootComponent(Comp);
		Comp->RegisterComponent();
		Comp->InitAnim(true);
		Comp->RefreshBoneTransforms();

		const FADOSkeletalLodPoseParityReport NoBonesRep = Sub->AuditSkeletalMeshLodPoseParity(
			Comp, nullptr, 0.0f, TEXT("definitely_unknown_bone_xyz"));
		TestFalse(TEXT("Unknown bone name in OptionalBonesToAuditCsv fails LOD parity"), NoBonesRep.bPassed);
		TestTrue(FString::Printf(TEXT("Reports LOD_PARITY_NO_AUDITED_BONES (%s)"), *NoBonesRep.SummaryLog),
			NoBonesRep.FailureCodes.Contains(TEXT("LOD_PARITY_NO_AUDITED_BONES")));

		const FADOSkeletalLodPoseParityReport ValidBoneRep = Sub->AuditSkeletalMeshLodPoseParity(
			Comp, nullptr, 0.0f, TEXT("clavicle_l"));
		TestTrue(FString::Printf(TEXT("Valid bone on same 2-LOD mesh passes LOD parity (%s)"), *ValidBoneRep.SummaryLog),
			ValidBoneRep.bPassed);
	}

	// (f) PoseIntegrity: virtual-bone skeleton ("VB ik_foot_root" added to USkeleton) passes
	//     AuditSkeletalBoneStretchAndProportions instead of failing with live != ref
	{
		const TArray<ADOPoseTestHelpers::FBoneDef> VbBones = {
			{ TEXT("root"),    INDEX_NONE, FTransform::Identity },
			{ TEXT("pelvis"),  0, FTransform(FVector(0.0, 0.0, 90.0)) },
			{ TEXT("thigh_l"), 1, FTransform(FVector(10.0, 0.0, -5.0)) },
			{ TEXT("calf_l"),  2, FTransform(FVector(0.0, 0.0, -40.0)) },
			{ TEXT("foot_l"),  3, FTransform(FVector(0.0, 0.0, -40.0)) }
		};
		TStrongObjectPtr<USkeletalMesh> VbMesh(ADOPoseTestHelpers::BuildSkeletonOnlyMesh(TEXT("ADO_BugHunt2_VirtualBone"), VbBones));
		USkeleton* VbSkel = VbMesh->GetSkeleton();
		TestNotNull(TEXT("Virtual-bone USkeleton valid"), VbSkel);
		if (VbSkel)
		{
			const bool bAddedVb = VbSkel->AddNewNamedVirtualBone(TEXT("root"), TEXT("foot_l"), TEXT("VB ik_foot_root"));
			TestTrue(TEXT("Added virtual bone 'VB ik_foot_root' to USkeleton"), bAddedVb);
			VbMesh->GetRefSkeleton().RebuildRefSkeleton(VbSkel, true);
			VbMesh->CalculateInvRefMatrices();
		}
		TestTrue(TEXT("RefSkeleton includes virtual bone (GetNum > GetRawBoneNum)"),
			VbMesh->GetRefSkeleton().GetNum() > VbMesh->GetRefSkeleton().GetRawBoneNum());

		FPreviewScene::ConstructionValues CV;
		CV.SetTransactional(false);
		CV.SetCreatePhysicsScene(false);
		FPreviewScene Scene(CV);
		AActor* Host = Scene.GetWorld()->SpawnActor<AActor>();
		USkeletalMeshComponent* VbComp = NewObject<USkeletalMeshComponent>(Host, TEXT("VbComp"));
		VbComp->SetSkeletalMesh(VbMesh.Get());
		Host->SetRootComponent(VbComp);
		VbComp->RegisterComponent();
		VbComp->InitAnim(true);
		VbComp->RefreshBoneTransforms();

		const FADOSkeletalBoneStretchReport VbRep = Sub->AuditSkeletalBoneStretchAndProportions(VbComp, 1.05f, 0.95f, 1.0f);
		TestTrue(FString::Printf(TEXT("Virtual-bone skeleton passes bone stretch audit (%s)"), *VbRep.SummaryLog), VbRep.bPassed);
		TestTrue(TEXT("Virtual-bone skeleton evaluated >= 3 limb bones"), VbRep.EvaluatedBoneCount >= 3);
		TestTrue(TEXT("Virtual-bone skeleton FailureCode empty"), VbRep.FailureCode.IsEmpty());
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOLumenCardSharingCpdAndHazardsTest,
	"AgentDataOptics.Lumen.CardSharingCpdAndLightingHazards",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOLumenCardSharingCpdAndHazardsTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("AgentDataOpticsSubsystem is available"), Sub);
	if (!Sub) return false;

	// 1. Build a Nanite-enabled UStaticMesh and a Custom Primitive Data UMaterial (UE-313528)
	TStrongObjectPtr<UStaticMesh> NaniteMesh(NewObject<UStaticMesh>(
		GetTransientPackage(),
		MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), TEXT("ADO_Test_NaniteCpdCube")),
		RF_Transient));
	NaniteMesh->GetStaticMaterials().Add(FStaticMaterial(UMaterial::GetDefaultMaterial(MD_Surface), TEXT("MainMat"), TEXT("MainMat")));
	NaniteMesh->SetNumSourceModels(1);
	FMeshDescription* MD = NaniteMesh->CreateMeshDescription(0);
	FStaticMeshAttributes Attrs(*MD);
	Attrs.Register();
	auto VPos = MD->GetVertexPositions();
	auto INorm = Attrs.GetVertexInstanceNormals();
	auto IUV = Attrs.GetVertexInstanceUVs();
	IUV.SetNumChannels(1);
	const FPolygonGroupID PG = MD->CreatePolygonGroup();
	Attrs.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("MainMat");
	FVertexID V[4];
	V[0] = MD->CreateVertex(); VPos[V[0]] = FVector3f(-50.f, -50.f, 0.f);
	V[1] = MD->CreateVertex(); VPos[V[1]] = FVector3f( 50.f, -50.f, 0.f);
	V[2] = MD->CreateVertex(); VPos[V[2]] = FVector3f( 50.f,  50.f, 0.f);
	V[3] = MD->CreateVertex(); VPos[V[3]] = FVector3f(-50.f,  50.f, 0.f);
	auto AddTri = [&](int32 A, int32 B, int32 C)
	{
		TArray<FVertexInstanceID> VIs;
		for (int32 Idx : { A, B, C })
		{
			const FVertexInstanceID VI = MD->CreateVertexInstance(V[Idx]);
			INorm[VI] = FVector3f(0.f, 0.f, 1.f);
			IUV.Set(VI, 0, FVector2f(Idx == 1 || Idx == 2 ? 1.f : 0.f, Idx >= 2 ? 1.f : 0.f));
			VIs.Add(VI);
		}
		MD->CreatePolygon(PG, VIs);
	};
	AddTri(0, 1, 2);
	AddTri(0, 2, 3);
	NaniteMesh->CommitMeshDescription(0);
	NaniteMesh->GetNaniteSettings().bEnabled = true;
	NaniteMesh->Build(true);
	TestTrue(TEXT("Test UStaticMesh has Nanite enabled"), NaniteMesh->IsNaniteEnabled());

	// Material 1: Uses Custom Primitive Data (affected by UE-313528)
	TStrongObjectPtr<UMaterial> CpdMat(NewObject<UMaterial>(
		GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_Test_CpdMat")), RF_Transient));
	{
		UMaterialExpressionVectorParameter* VP = NewObject<UMaterialExpressionVectorParameter>(CpdMat.Get());
		VP->ParameterName = TEXT("TestCPDColor");
		VP->bUseCustomPrimitiveData = true;
		VP->PrimitiveDataIndex = 0;
		VP->DefaultValue = FLinearColor(1.f, 0.f, 0.f, 1.f);
PRAGMA_DISABLE_DEPRECATION_WARNINGS
		CpdMat->bUsedWithNanite = true;
PRAGMA_ENABLE_DEPRECATION_WARNINGS
		CpdMat->GetExpressionCollection().AddExpression(VP);
		CpdMat->GetEditorOnlyData()->BaseColor.Connect(0, VP);
		CpdMat->GetEditorOnlyData()->EmissiveColor.Connect(0, VP);
		CpdMat->UpdateCachedExpressionData();
		CpdMat->PostEditChange();
	}

	// Material 2: Plain non-CPD material (must NOT be touched or flagged)
	TStrongObjectPtr<UMaterial> PlainMat(NewObject<UMaterial>(
		GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_Test_PlainMat")), RF_Transient));
	{
		UMaterialExpressionConstant3Vector* C = NewObject<UMaterialExpressionConstant3Vector>(PlainMat.Get());
		C->Constant = FLinearColor(0.5f, 0.5f, 0.5f, 1.f);
PRAGMA_DISABLE_DEPRECATION_WARNINGS
		PlainMat->bUsedWithNanite = true;
PRAGMA_ENABLE_DEPRECATION_WARNINGS
		PlainMat->GetExpressionCollection().AddExpression(C);
		PlainMat->GetEditorOnlyData()->BaseColor.Connect(0, C);
		PlainMat->UpdateCachedExpressionData();
		PlainMat->PostEditChange();
	}

	// Material 3: Masked material + TwoSidedFoliage material for HWRT & RT Shadows hazard checks
	TStrongObjectPtr<UMaterial> MaskedFoliageMat(NewObject<UMaterial>(
		GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_Test_MaskedFoliageMat")), RF_Transient));
	{
PRAGMA_DISABLE_DEPRECATION_WARNINGS
		MaskedFoliageMat->bUsedWithNanite = true;
PRAGMA_ENABLE_DEPRECATION_WARNINGS
		MaskedFoliageMat->BlendMode = BLEND_Masked;
		MaskedFoliageMat->SetShadingModel(MSM_TwoSidedFoliage);
		MaskedFoliageMat->UpdateCachedExpressionData();
		MaskedFoliageMat->PostEditChange();
	}

	// Direct material-only audit
	{
		ADO_NS::FScopedIntCVarOverrides ScopedCardShare(false);
		ScopedCardShare.OverrideInt(TEXT("r.DynamicGlobalIlluminationMethod"), 1);
		ScopedCardShare.OverrideInt(TEXT("r.ReflectionMethod"), 1);
		ScopedCardShare.OverrideInt(TEXT("r.Lumen.DiffuseIndirect.Allow"), 1);
		ScopedCardShare.OverrideInt(TEXT("r.Lumen.Reflections.Allow"), 1);
		ScopedCardShare.OverrideInt(TEXT("r.Nanite"), 1);
		ScopedCardShare.OverrideInt(TEXT("r.Nanite.ProjectEnabled"), 1);
		ScopedCardShare.OverrideInt(TEXT("r.LumenScene.SurfaceCache.AllowCardSharing"), 1);
		ScopedCardShare.OverrideInt(TEXT("r.LumenScene.SurfaceCache.DetectCardSharingCompatibility"), 1);
		ScopedCardShare.OverrideInt(TEXT("r.LumenScene.SurfaceCache.CullUndergroundTexels"), 0);

		const FADOLumenLightingHazardsReport MatBefore = Sub->AuditLumenAndRayTracingSceneHazards(CpdMat.Get());
		TestFalse(TEXT("Direct CPD material fails card-sharing audit on stock UE 5.9"), MatBefore.bPassed);
		TestEqual(TEXT("Direct CPD material reports LUMEN_CARD_SHARING_CPD_COLLISION"),
			MatBefore.FailureCode, FString(TEXT("LUMEN_CARD_SHARING_CPD_COLLISION")));

		const FADOLumenLightingHazardsReport PlainRep = Sub->AuditLumenAndRayTracingSceneHazards(PlainMat.Get());
		TestTrue(TEXT("Plain non-CPD material passes card-sharing audit"), PlainRep.bPassed);
	}

	// Full PreviewScene audit + stock UE 5.9 AutoFix verification
	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("PreviewScene World valid"), World);
	if (!World) return false;

	{
		ADO_NS::FScopedIntCVarOverrides ScopedCardShare(false);
		ScopedCardShare.OverrideInt(TEXT("r.DynamicGlobalIlluminationMethod"), 1);
		ScopedCardShare.OverrideInt(TEXT("r.ReflectionMethod"), 1);
		ScopedCardShare.OverrideInt(TEXT("r.Lumen.DiffuseIndirect.Allow"), 1);
		ScopedCardShare.OverrideInt(TEXT("r.Lumen.Reflections.Allow"), 1);
		ScopedCardShare.OverrideInt(TEXT("r.Nanite"), 1);
		ScopedCardShare.OverrideInt(TEXT("r.Nanite.ProjectEnabled"), 1);
		ScopedCardShare.OverrideInt(TEXT("r.LumenScene.SurfaceCache.AllowCardSharing"), 1);
		ScopedCardShare.OverrideInt(TEXT("r.LumenScene.SurfaceCache.DetectCardSharingCompatibility"), 1);
		ScopedCardShare.OverrideInt(TEXT("r.LumenScene.SurfaceCache.CullUndergroundTexels"), 0);

		AActor* CpdActor = World->SpawnActor<AActor>();
		UStaticMeshComponent* CpdComp = NewObject<UStaticMeshComponent>(CpdActor, TEXT("NaniteCpdComp"));
		CpdComp->SetStaticMesh(NaniteMesh.Get());
		CpdComp->SetMaterial(0, CpdMat.Get());
		CpdActor->SetRootComponent(CpdComp);
		CpdComp->RegisterComponent();

		AActor* PlainActor = World->SpawnActor<AActor>();
		UStaticMeshComponent* PlainComp = NewObject<UStaticMeshComponent>(PlainActor, TEXT("NanitePlainComp"));
		PlainComp->SetStaticMesh(NaniteMesh.Get());
		PlainComp->SetMaterial(0, PlainMat.Get());
		PlainActor->SetRootComponent(PlainComp);
		PlainComp->RegisterComponent();

		World->SendAllEndOfFrameUpdates();
		FlushRenderingCommands();

		const FADOLumenLightingHazardsReport BeforeWorld = Sub->AuditLumenAndRayTracingSceneHazards(World);
		TestFalse(TEXT("World with Nanite CPD mesh fails UE-313528 audit before AutoFix"), BeforeWorld.bPassed);
		TestEqual(TEXT("Exactly 1 Nanite CPD collision detected before AutoFix"), BeforeWorld.CardSharingCpdCollisionCount, 1);
		TestTrue(TEXT("FailureCodes contains LUMEN_CARD_SHARING_CPD_COLLISION"),
			BeforeWorld.FailureCodes.Contains(TEXT("LUMEN_CARD_SHARING_CPD_COLLISION")));

		// Apply zero-shader-cost per-material AutoFix
		const FADOLumenCardSharingAutoFixReport FixRep = Sub->AutoFixLumenCardSharingForCustomPrimitiveData(World, false, false);
		TestTrue(FString::Printf(TEXT("AutoFixLumenCardSharingForCustomPrimitiveData succeeds (%s)"), *FixRep.SummaryLog), FixRep.bSuccess);
		TestEqual(TEXT("AutoFix BeforeCollisionCount == 1"), FixRep.BeforeCollisionCount, 1);
		TestEqual(TEXT("AutoFix AfterCollisionCount == 0"), FixRep.AfterCollisionCount, 0);
		TestEqual(TEXT("AutoFix FixedMaterialCount == 1"), FixRep.FixedMaterialCount, 1);
		TestTrue(TEXT("CPD material CachedExpressionData.bHasWorldPosition is now true"),
			CpdMat->GetCachedExpressionData().bHasWorldPosition);
		TestFalse(TEXT("Plain material CachedExpressionData.bHasWorldPosition remains false"),
			PlainMat->GetCachedExpressionData().bHasWorldPosition);

		// Verify live SceneProxy on stock UE 5.9 flipped IsCompatibleWithLumenCardSharing to false for CPD only!
		if (const FPrimitiveSceneProxy* CpdProxy = CpdComp->GetSceneProxy())
		{
			TestFalse(TEXT("Live CpdComp SceneProxy is no longer compatible with Lumen Card Sharing"),
				CpdProxy->IsCompatibleWithLumenCardSharing());
		}

		// Re-running AutoFix is idempotent
		const FADOLumenCardSharingAutoFixReport IdemRep = Sub->AutoFixLumenCardSharingForCustomPrimitiveData(World, false, false);
		TestTrue(TEXT("Second AutoFix call is idempotent no-op"), IdemRep.bSuccess && IdemRep.BeforeCollisionCount == 0 && IdemRep.FixedMaterialCount == 0);
	}

	// 2. Verify HWRT Masked Refraction Phantom Ray + Classic RT Shadows Capsule Leak hazard detectors
	{
		AActor* MaskedActor = World->SpawnActor<AActor>();
		UStaticMeshComponent* MaskedComp = NewObject<UStaticMeshComponent>(MaskedActor, TEXT("MaskedFoliageComp"));
		MaskedComp->SetStaticMesh(NaniteMesh.Get());
		MaskedComp->SetMaterial(0, MaskedFoliageMat.Get());
		MaskedActor->SetRootComponent(MaskedComp);
		MaskedComp->RegisterComponent();

		AActor* SpotActor = World->SpawnActor<AActor>();
		USpotLightComponent* SpotComp = NewObject<USpotLightComponent>(SpotActor, TEXT("ClassicRtCapsuleSpot"));
		SpotComp->SourceLength = 80.0f;
		SpotComp->CastShadows = true;
		SpotComp->bAllowMegaLights = true; // Verify default bAllowMegaLights=true still detects classic RT shadows on default UE 5.9 (EnableForProject=0, Allowed=1)!
		SpotComp->CastRaytracedShadow = ECastRayTracedShadow::Enabled;
		SpotActor->SetRootComponent(SpotComp);
		SpotComp->RegisterComponent();

		ADO_NS::FScopedIntCVarOverrides ScopedHwrt(false);
		ScopedHwrt.OverrideInt(TEXT("r.DynamicGlobalIlluminationMethod"), 1);
		ScopedHwrt.OverrideInt(TEXT("r.ReflectionMethod"), 1);
		ScopedHwrt.OverrideInt(TEXT("r.Lumen.DiffuseIndirect.Allow"), 1);
		ScopedHwrt.OverrideInt(TEXT("r.Lumen.Reflections.Allow"), 1);
		ScopedHwrt.OverrideInt(TEXT("r.RayTracing"), 1);
		ScopedHwrt.OverrideInt(TEXT("r.RayTracing.Enable"), 1);
		ScopedHwrt.OverrideInt(TEXT("r.Lumen.HardwareRayTracing"), 1);
		ScopedHwrt.OverrideInt(TEXT("r.Lumen.HardwareRayTracing.HitLighting.Allowed"), 1);
		ScopedHwrt.OverrideInt(TEXT("r.Lumen.HardwareRayTracing.LightingMode"), 2);
		ScopedHwrt.OverrideInt(TEXT("r.Lumen.Reflections.HardwareRayTracing.HitLighting"), 0);
		ScopedHwrt.OverrideInt(TEXT("r.Lumen.Reflections.HardwareRayTracing.Translucent.Refraction.EnableForProject"), 1);
		ScopedHwrt.OverrideInt(TEXT("r.Lumen.Reflections.HardwareRayTracing.Translucent.MaxRefractionBounces"), 1);
		ScopedHwrt.OverrideInt(TEXT("r.RayTracing.Shadows"), 0); // Per-light Enabled still forces classic RT shadows when project CVar is 0!
		ScopedHwrt.OverrideInt(TEXT("r.RayTracing.Shadows.Supported"), 1);
		ScopedHwrt.OverrideInt(TEXT("r.RayTracing.Shadows.Lights.Spot"), 1);
		ScopedHwrt.OverrideInt(TEXT("r.MegaLights.Supported"), 1);
		ScopedHwrt.OverrideInt(TEXT("r.MegaLights.Allowed"), 1);
		ScopedHwrt.OverrideInt(TEXT("r.MegaLights.EnableForProject"), 0);

		const FADOLumenLightingHazardsReport HazardRep = Sub->AuditLumenAndRayTracingSceneHazards(World);
		TestFalse(TEXT("World with HWRT Masked Refraction + Classic RT Capsule Spot fails hazard audit"), HazardRep.bPassed);
		TestTrue(FString::Printf(TEXT("Flags LUMEN_HWRT_MASKED_REFRACTION_PHANTOM_RAY_RISK (%s)"), *HazardRep.SummaryLog),
			HazardRep.bHwrtMaskedRefractionPhantomRayRisk && HazardRep.FailureCodes.Contains(TEXT("LUMEN_HWRT_MASKED_REFRACTION_PHANTOM_RAY_RISK")));
		TestTrue(FString::Printf(TEXT("Flags RT_SHADOWS_CAPSULE_SOURCE_LENGTH_LEAK_RISK on stock MegaLights defaults + per-light RT Enabled (%s)"), *HazardRep.SummaryLog),
			HazardRep.RtShadowCapsuleLeakLightCount == 1 && HazardRep.FailureCodes.Contains(TEXT("RT_SHADOWS_CAPSULE_SOURCE_LENGTH_LEAK_RISK")));

		// Verify passing a ULightComponent* scopes strictly to that light (not whole-world) and fails safely in AutoFix
		const FADOLumenLightingHazardsReport SingleLightRep = Sub->AuditLumenAndRayTracingSceneHazards(SpotComp);
		TestEqual(TEXT("Single ULightComponent* audit flags capsule leak on SpotComp"), SingleLightRep.RtShadowCapsuleLeakLightCount, 1);
		TestEqual(TEXT("Single ULightComponent* audit does not scan whole-world primitives"), SingleLightRep.InspectedPrimitiveCount, 0);
		const FADOLumenCardSharingAutoFixReport LightAutoFix = Sub->AutoFixLumenCardSharingForCustomPrimitiveData(SpotComp, false, false);
		TestFalse(TEXT("AutoFix rejects ULightComponent* target instead of mutating whole world"), LightAutoFix.bSuccess);
		TestEqual(TEXT("AutoFix on ULightComponent* modifies 0 materials"), LightAutoFix.FixedMaterialCount, 0);

		// Verify local (bUnbound == false) PPV does NOT flip whole-world HitLighting or MegaLights,
		// while unbound PPVs honor Priority (higher-priority SurfaceCache overrides lower-priority HitLighting).
		ScopedHwrt.OverrideInt(TEXT("r.Lumen.HardwareRayTracing.LightingMode"), 0);
		APostProcessVolume* LocalPpv = World->SpawnActor<APostProcessVolume>();
		LocalPpv->bEnabled = true;
		LocalPpv->bUnbound = false;
		LocalPpv->Priority = 100.0f;
		LocalPpv->Settings.bOverride_LumenRayLightingMode = true;
		LocalPpv->Settings.LumenRayLightingMode = ELumenRayLightingModeOverride::HitLighting;
		LocalPpv->Settings.bOverride_bMegaLights = true;
		LocalPpv->Settings.bMegaLights = true;
		const FADOLumenLightingHazardsReport LocalPpvRep = Sub->AuditLumenAndRayTracingSceneHazards(World);
		TestFalse(TEXT("Local bounded PPV does not globally activate bLumenHitLightingActive for whole-world audit"),
			LocalPpvRep.bLumenHitLightingActive);
		TestEqual(TEXT("Local bounded PPV does not globally suppress classic RT capsule leak via MegaLights"),
			LocalPpvRep.RtShadowCapsuleLeakLightCount, 1);

		// Verify collisionless/empty bounded PPV (EncompassesPoint sets Dist=-1) does not match single-target audits either
		const FADOLumenLightingHazardsReport LocalSingleLightRep = Sub->AuditLumenAndRayTracingSceneHazards(SpotComp);
		TestFalse(TEXT("Unbuilt bounded PPV does not activate bLumenHitLightingActive for single-light audit"),
			LocalSingleLightRep.bLumenHitLightingActive);
		TestEqual(TEXT("Unbuilt bounded PPV does not suppress classic RT capsule leak for single-light audit"),
			LocalSingleLightRep.RtShadowCapsuleLeakLightCount, 1);

		// Verify unbound PPV bOverride_LumenRayLightingMode = HitLighting activates bLumenHitLightingActive when LightingMode CVar == 0
		APostProcessVolume* HitLightingPpv = World->SpawnActor<APostProcessVolume>();
		HitLightingPpv->bEnabled = true;
		HitLightingPpv->bUnbound = true;
		HitLightingPpv->Priority = 1.0f;
		HitLightingPpv->Settings.bOverride_LumenRayLightingMode = true;
		HitLightingPpv->Settings.LumenRayLightingMode = ELumenRayLightingModeOverride::HitLighting;
		const FADOLumenLightingHazardsReport PpvHitLightRep = Sub->AuditLumenAndRayTracingSceneHazards(World);
		TestTrue(TEXT("Unbound PPV HitLighting override activates bLumenHitLightingActive when CVar LightingMode==0"),
			PpvHitLightRep.bLumenHitLightingActive && PpvHitLightRep.bHwrtMaskedRefractionPhantomRayRisk);

		// Verify higher-priority unbound PPV setting SurfaceCache overrides lower-priority HitLighting PPV
		APostProcessVolume* SurfaceCachePpv = World->SpawnActor<APostProcessVolume>();
		SurfaceCachePpv->bEnabled = true;
		SurfaceCachePpv->bUnbound = true;
		SurfaceCachePpv->Priority = 10.0f;
		SurfaceCachePpv->Settings.bOverride_LumenRayLightingMode = true;
		SurfaceCachePpv->Settings.LumenRayLightingMode = ELumenRayLightingModeOverride::SurfaceCache;
		const FADOLumenLightingHazardsReport SurfaceCacheOverrideRep = Sub->AuditLumenAndRayTracingSceneHazards(World);
		TestFalse(TEXT("Higher-priority unbound SurfaceCache PPV overrides lower-priority HitLighting PPV"),
			SurfaceCacheOverrideRep.bLumenHitLightingActive);

		// Verify CVar MaxRefractionBounces > 0 is NOT suppressed by an unbound PPV setting LumenMaxRefractionBounces = 0,
		// and equal-priority Default PPV wins conservatively over SurfaceCache when CVar LightingMode > 0.
		ScopedHwrt.OverrideInt(TEXT("r.Lumen.HardwareRayTracing.LightingMode"), 2);
		APostProcessVolume* DefaultModePpv = World->SpawnActor<APostProcessVolume>();
		DefaultModePpv->bEnabled = true;
		DefaultModePpv->bUnbound = true;
		DefaultModePpv->Priority = 10.0f;
		DefaultModePpv->Settings.bOverride_LumenRayLightingMode = true;
		DefaultModePpv->Settings.LumenRayLightingMode = ELumenRayLightingModeOverride::Default;
		DefaultModePpv->Settings.bOverride_LumenMaxRefractionBounces = true;
		DefaultModePpv->Settings.LumenMaxRefractionBounces = 0;
		const FADOLumenLightingHazardsReport EqualPrioRefractionRep = Sub->AuditLumenAndRayTracingSceneHazards(World);
		TestTrue(TEXT("Equal-priority Default PPV stays deterministic/conservative when CVar LightingMode > 0 and CVar MaxRefractionBounces > 0 ignores PPV 0"),
			EqualPrioRefractionRep.bLumenHitLightingActive && EqualPrioRefractionRep.bHwrtMaskedRefractionPhantomRayRisk);
	}

	// 3. Verify RunLumenLookdevDataOptics detects UE-350323 negative NoV (dot(N, V) < -0.02) on extreme-normal chrome sphere
	//    while cleanly reporting <= 0.01 on a normal sphere (Hardware RHI exercises real G-Buffer WorldNormal).
	if (!GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender())
	{
		UStaticMesh* EngineSphere = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere"));
		TestNotNull(TEXT("Built-in /Engine/BasicShapes/Sphere loaded for NegativeNoV GPU calibration"), EngineSphere);
		if (EngineSphere)
		{
			TStrongObjectPtr<UMaterial> ExtremeNormalChrome(NewObject<UMaterial>(
				GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_Test_ExtremeNormalChrome")), RF_Transient));
			UMaterialExpressionConstant3Vector* BaseC = NewObject<UMaterialExpressionConstant3Vector>(ExtremeNormalChrome.Get());
			BaseC->Constant = FLinearColor(0.5f, 0.5f, 0.5f, 1.f);
			UMaterialExpressionConstant* MetC = NewObject<UMaterialExpressionConstant>(ExtremeNormalChrome.Get());
			MetC->R = 1.0f;
			UMaterialExpressionConstant* RghC = NewObject<UMaterialExpressionConstant>(ExtremeNormalChrome.Get());
			RghC->R = 0.05f;
			UMaterialExpressionConstant3Vector* NrmC = NewObject<UMaterialExpressionConstant3Vector>(ExtremeNormalChrome.Get());
			NrmC->Constant = FLinearColor(0.98f, 0.0f, 0.2f, 1.f);
			ExtremeNormalChrome->GetExpressionCollection().AddExpression(BaseC);
			ExtremeNormalChrome->GetExpressionCollection().AddExpression(MetC);
			ExtremeNormalChrome->GetExpressionCollection().AddExpression(RghC);
			ExtremeNormalChrome->GetExpressionCollection().AddExpression(NrmC);
			ExtremeNormalChrome->GetEditorOnlyData()->BaseColor.Connect(0, BaseC);
			ExtremeNormalChrome->GetEditorOnlyData()->Metallic.Connect(0, MetC);
			ExtremeNormalChrome->GetEditorOnlyData()->Roughness.Connect(0, RghC);
			ExtremeNormalChrome->GetEditorOnlyData()->Normal.Connect(0, NrmC);
			ExtremeNormalChrome->UpdateCachedExpressionData();
			ExtremeNormalChrome->PostEditChange();
			ExtremeNormalChrome->ForceRecompileForRendering(EMaterialShaderPrecompileMode::Synchronous);

			// Negative control: identical smooth chrome sphere with neutral (0, 0, 1) tangent-space normal
			TStrongObjectPtr<UMaterial> NormalChrome(NewObject<UMaterial>(
				GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_Test_NormalChrome")), RF_Transient));
			UMaterialExpressionConstant3Vector* NBaseC = NewObject<UMaterialExpressionConstant3Vector>(NormalChrome.Get());
			NBaseC->Constant = FLinearColor(0.5f, 0.5f, 0.5f, 1.f);
			UMaterialExpressionConstant* NMetC = NewObject<UMaterialExpressionConstant>(NormalChrome.Get());
			NMetC->R = 1.0f;
			UMaterialExpressionConstant* NRghC = NewObject<UMaterialExpressionConstant>(NormalChrome.Get());
			NRghC->R = 0.05f;
			NormalChrome->GetExpressionCollection().AddExpression(NBaseC);
			NormalChrome->GetExpressionCollection().AddExpression(NMetC);
			NormalChrome->GetExpressionCollection().AddExpression(NRghC);
			NormalChrome->GetEditorOnlyData()->BaseColor.Connect(0, NBaseC);
			NormalChrome->GetEditorOnlyData()->Metallic.Connect(0, NMetC);
			NormalChrome->GetEditorOnlyData()->Roughness.Connect(0, NRghC);
			NormalChrome->UpdateCachedExpressionData();
			NormalChrome->PostEditChange();
			NormalChrome->ForceRecompileForRendering(EMaterialShaderPrecompileMode::Synchronous);
			FAssetCompilingManager::Get().FinishAllCompilation();

			FPreviewScene::ConstructionValues ChromeCV;
			ChromeCV.SetTransactional(false);
			ChromeCV.SetCreatePhysicsScene(false);
			FPreviewScene ChromeScene(ChromeCV);
			UWorld* ChromeWorld = ChromeScene.GetWorld();
			TestNotNull(TEXT("Chrome preview world valid"), ChromeWorld);
			if (!ChromeWorld) return false;
			AActor* ChromeActor = ChromeWorld->SpawnActor<AActor>();
			UStaticMeshComponent* ChromeComp = NewObject<UStaticMeshComponent>(ChromeActor, TEXT("ExtremeChromeSphere"));
			ChromeComp->SetStaticMesh(EngineSphere);
			ChromeComp->SetMaterial(0, ExtremeNormalChrome.Get());
			ChromeActor->SetRootComponent(ChromeComp);
			ChromeComp->RegisterComponent();

			const FADOLumenLookdevReport ChromeRep = Sub->RunLumenLookdevDataOptics(
				ChromeActor, 256, 0.20f, 0.15f, 0.05f, 0.12f, TEXT(""), 1.0f, 0.05f, 0.05f);
			TestTrue(FString::Printf(TEXT("Extreme-normal chrome sphere reports NegativeNoVRatio > 0.05 (%s)"), *ChromeRep.SummaryLog),
				ChromeRep.NegativeNoVRatio > 0.05f);
			TestTrue(TEXT("Extreme-normal chrome sphere sets bDetectedNegativeNoVReflectionRisk"),
				ChromeRep.bDetectedNegativeNoVReflectionRisk);
			TestEqual(TEXT("Extreme-normal chrome sphere FailureCode == LUMEN_REFLECTION_NEGATIVE_NOV_NAN_RISK"),
				ChromeRep.FailureCode, FString(TEXT("LUMEN_REFLECTION_NEGATIVE_NOV_NAN_RISK")));

			ChromeComp->SetMaterial(0, NormalChrome.Get());
			const FADOLumenLookdevReport NormalRep = Sub->RunLumenLookdevDataOptics(
				ChromeActor, 256, 0.20f, 0.15f, 0.05f, 0.12f, TEXT(""), 1.0f, 0.05f, 0.05f);
			TestTrue(FString::Printf(TEXT("Normal smooth chrome sphere reports NegativeNoVRatio <= 0.01 (%s)"), *NormalRep.SummaryLog),
				NormalRep.NegativeNoVRatio <= 0.01f);
			TestFalse(TEXT("Normal smooth chrome sphere does NOT set bDetectedNegativeNoVReflectionRisk"),
				NormalRep.bDetectedNegativeNoVReflectionRisk);
		}
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADO_Wave2VsmExposureAndRtHazardsTest,
	"AgentDataOptics.Lumen.Wave2VsmExposureAndRtHazards",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADO_Wave2VsmExposureAndRtHazardsTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("AgentDataOpticsSubsystem valid"), Sub);
	if (!Sub) return false;

	// 1. UE-263190: Direct material check for TextureSampleParameterCubeArray with MipValueMode=None vs MipLevel under HWRT
	TStrongObjectPtr<UMaterial> CubeArrayMat(NewObject<UMaterial>(
		GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_Test_CubeArrayMat")), RF_Transient));
	UMaterialExpressionTextureSampleParameterCubeArray* CubeArrayExpr =
		NewObject<UMaterialExpressionTextureSampleParameterCubeArray>(CubeArrayMat.Get());
	CubeArrayExpr->MipValueMode = TMVM_None;
	CubeArrayMat->GetExpressionCollection().AddExpression(CubeArrayExpr);
	CubeArrayMat->GetEditorOnlyData()->BaseColor.Connect(0, CubeArrayExpr);
	CubeArrayMat->UpdateCachedExpressionData();

	{
		ADO_NS::FScopedIntCVarOverrides ScopedRt(false);
		ScopedRt.OverrideInt(TEXT("r.RayTracing"), 1);
		ScopedRt.OverrideInt(TEXT("r.RayTracing.Enable"), 1);

		const FADOLumenLightingHazardsReport FailRep = Sub->AuditLumenAndRayTracingSceneHazards(CubeArrayMat.Get());
		TestFalse(TEXT("CubeArray MipValueMode=None under HWRT fails UE-263190 audit"), FailRep.bPassed);
		TestEqual(TEXT("HwrtCubeArrayOpcodeMaterialCount == 1"), FailRep.HwrtCubeArrayOpcodeMaterialCount, 1);
		TestTrue(TEXT("FailureCodes contains HWRT_TEXTURE_CUBE_ARRAY_SAMPLE_OPCODE_ERROR"),
			FailRep.FailureCodes.Contains(TEXT("HWRT_TEXTURE_CUBE_ARRAY_SAMPLE_OPCODE_ERROR")));

		// Apply stock UE 5.9 workaround (TMVM_MipLevel)
		CubeArrayExpr->MipValueMode = TMVM_MipLevel;
		const FADOLumenLightingHazardsReport PassRep = Sub->AuditLumenAndRayTracingSceneHazards(CubeArrayMat.Get());
		TestTrue(TEXT("CubeArray MipValueMode=MipLevel passes UE-263190 audit"), PassRep.bPassed);
		TestEqual(TEXT("HwrtCubeArrayOpcodeMaterialCount == 0 after workaround"), PassRep.HwrtCubeArrayOpcodeMaterialCount, 0);

		// PostProcess domain never compiles DXR closesthit -> must not false-positive even with TMVM_None
		CubeArrayExpr->MipValueMode = TMVM_None;
		CubeArrayMat->MaterialDomain = MD_PostProcess;
		const FADOLumenLightingHazardsReport PostProcRep = Sub->AuditLumenAndRayTracingSceneHazards(CubeArrayMat.Get());
		TestTrue(TEXT("Non-surface (MD_PostProcess) CubeArray material does not false-positive UE-263190"), PostProcRep.bPassed);
		CubeArrayMat->MaterialDomain = MD_Surface;

		// TextureObjectParameter holding a CubeArray wired to a TMVM_MipLevel TextureSample must NOT false-positive
		TStrongObjectPtr<UTextureCubeArray> DummyCubeArray(NewObject<UTextureCubeArray>(
			GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UTextureCubeArray::StaticClass(), TEXT("ADO_Test_DummyCubeArray")), RF_Transient));
		TStrongObjectPtr<UMaterial> TexObjParamMat(NewObject<UMaterial>(
			GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_Test_TexObjParamCubeArrayMat")), RF_Transient));
		UMaterialExpressionTextureObjectParameter* TexObjParam =
			NewObject<UMaterialExpressionTextureObjectParameter>(TexObjParamMat.Get());
		TexObjParam->Texture = DummyCubeArray.Get();
		UMaterialExpressionTextureSample* DownstreamSample =
			NewObject<UMaterialExpressionTextureSample>(TexObjParamMat.Get());
		DownstreamSample->MipValueMode = TMVM_MipLevel;
		DownstreamSample->TextureObject.Connect(0, TexObjParam);
		TexObjParamMat->GetExpressionCollection().AddExpression(TexObjParam);
		TexObjParamMat->GetExpressionCollection().AddExpression(DownstreamSample);
		TexObjParamMat->GetEditorOnlyData()->BaseColor.Connect(0, DownstreamSample);
		TexObjParamMat->UpdateCachedExpressionData();

		const FADOLumenLightingHazardsReport TexObjPassRep = Sub->AuditLumenAndRayTracingSceneHazards(TexObjParamMat.Get());
		TestTrue(TEXT("TextureObjectParameter(CubeArray) -> TextureSample(TMVM_MipLevel) passes UE-263190 audit"), TexObjPassRep.bPassed);
		TestEqual(TEXT("TextureObjectParameter does not self-flag CubeArray count"), TexObjPassRep.HwrtCubeArrayOpcodeMaterialCount, 0);

		// Flipping the downstream sample to TMVM_None MUST flag UE-263190 via traced TextureObject input
		DownstreamSample->MipValueMode = TMVM_None;
		const FADOLumenLightingHazardsReport TexObjFailRep = Sub->AuditLumenAndRayTracingSceneHazards(TexObjParamMat.Get());
		TestFalse(TEXT("TextureObjectParameter(CubeArray) -> TextureSample(TMVM_None) fails UE-263190 audit"), TexObjFailRep.bPassed);
		TestEqual(TEXT("Traced TextureObjectParameter(CubeArray) fails with count == 1"), TexObjFailRep.HwrtCubeArrayOpcodeMaterialCount, 1);

		// Unused/disconnected CubeArray sample must NOT false-positive (not reachable from any compiled output)
		TStrongObjectPtr<UMaterial> UnusedCubeArrayMat(NewObject<UMaterial>(
			GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_Test_UnusedCubeArrayMat")), RF_Transient));
		UMaterialExpressionConstant3Vector* CleanColor = NewObject<UMaterialExpressionConstant3Vector>(UnusedCubeArrayMat.Get());
		CleanColor->Constant = FLinearColor(0.25f, 0.25f, 0.25f, 1.0f);
		UMaterialExpressionTextureSampleParameterCubeArray* UnusedSample =
			NewObject<UMaterialExpressionTextureSampleParameterCubeArray>(UnusedCubeArrayMat.Get());
		UnusedSample->MipValueMode = TMVM_None;
		UnusedCubeArrayMat->GetExpressionCollection().AddExpression(CleanColor);
		UnusedCubeArrayMat->GetExpressionCollection().AddExpression(UnusedSample);
		UnusedCubeArrayMat->GetEditorOnlyData()->BaseColor.Connect(0, CleanColor);
		UnusedCubeArrayMat->UpdateCachedExpressionData();
		const FADOLumenLightingHazardsReport UnusedRep = Sub->AuditLumenAndRayTracingSceneHazards(UnusedCubeArrayMat.Get());
		TestTrue(TEXT("Unused/disconnected CubeArray sample does not false-positive UE-263190"), UnusedRep.bPassed);
		TestEqual(TEXT("Unused CubeArray sample count == 0"), UnusedRep.HwrtCubeArrayOpcodeMaterialCount, 0);

		// CubeArray supplied INTO a MaterialFunction across a FunctionInput boundary MUST be detected
		TStrongObjectPtr<UMaterialFunction> SampleFunc(NewObject<UMaterialFunction>(
			GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterialFunction::StaticClass(), TEXT("ADO_Test_CubeArraySampleFunc")), RF_Transient));
		UMaterialExpressionFunctionInput* FnIn = NewObject<UMaterialExpressionFunctionInput>(SampleFunc.Get());
		FnIn->InputName = TEXT("CubeTex");
		FnIn->InputType = FunctionInput_TextureCube;
		FnIn->Id = FGuid::NewGuid();
		UMaterialExpressionTextureSample* FnSample = NewObject<UMaterialExpressionTextureSample>(SampleFunc.Get());
		FnSample->MipValueMode = TMVM_None;
		FnSample->TextureObject.Connect(0, FnIn);
		UMaterialExpressionFunctionOutput* FnOut = NewObject<UMaterialExpressionFunctionOutput>(SampleFunc.Get());
		FnOut->OutputName = TEXT("Result");
		FnOut->Id = FGuid::NewGuid();
		FnOut->A.Connect(0, FnSample);
		SampleFunc->GetExpressionCollection().AddExpression(FnIn);
		SampleFunc->GetExpressionCollection().AddExpression(FnSample);
		SampleFunc->GetExpressionCollection().AddExpression(FnOut);

		TStrongObjectPtr<UMaterial> CallerInMat(NewObject<UMaterial>(
			GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_Test_FuncInputCubeArrayMat")), RF_Transient));
		UMaterialExpressionTextureObjectParameter* CallerCubeParam = NewObject<UMaterialExpressionTextureObjectParameter>(CallerInMat.Get());
		CallerCubeParam->Texture = DummyCubeArray.Get();
		UMaterialExpressionMaterialFunctionCall* FnCallIn = NewObject<UMaterialExpressionMaterialFunctionCall>(CallerInMat.Get());
		FnCallIn->SetMaterialFunction(SampleFunc.Get());
		if (FnCallIn->FunctionInputs.Num() > 0)
		{
			FnCallIn->FunctionInputs[0].Input.Connect(0, CallerCubeParam);
		}
		CallerInMat->GetExpressionCollection().AddExpression(CallerCubeParam);
		CallerInMat->GetExpressionCollection().AddExpression(FnCallIn);
		CallerInMat->GetEditorOnlyData()->BaseColor.Connect(0, FnCallIn);
		CallerInMat->UpdateCachedExpressionData();

		const FADOLumenLightingHazardsReport FnInFailRep = Sub->AuditLumenAndRayTracingSceneHazards(CallerInMat.Get());
		TestFalse(TEXT("CubeArray passed via FunctionInput into TMVM_None sample fails UE-263190 audit"), FnInFailRep.bPassed);
		TestEqual(TEXT("Cross-function FunctionInput CubeArray count == 1"), FnInFailRep.HwrtCubeArrayOpcodeMaterialCount, 1);

		FnSample->MipValueMode = TMVM_MipLevel;
		const FADOLumenLightingHazardsReport FnInPassRep = Sub->AuditLumenAndRayTracingSceneHazards(CallerInMat.Get());
		TestTrue(TEXT("CubeArray passed via FunctionInput into TMVM_MipLevel sample passes UE-263190 audit"), FnInPassRep.bPassed);

		// CubeArray returned OUT OF a MaterialFunction into caller's TMVM_None TextureSample MUST be detected
		TStrongObjectPtr<UMaterialFunction> ProviderFunc(NewObject<UMaterialFunction>(
			GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterialFunction::StaticClass(), TEXT("ADO_Test_CubeArrayProviderFunc")), RF_Transient));
		UMaterialExpressionTextureObjectParameter* FnCubeObj = NewObject<UMaterialExpressionTextureObjectParameter>(ProviderFunc.Get());
		FnCubeObj->Texture = DummyCubeArray.Get();
		UMaterialExpressionFunctionOutput* ProviderOut = NewObject<UMaterialExpressionFunctionOutput>(ProviderFunc.Get());
		ProviderOut->OutputName = TEXT("CubeObj");
		ProviderOut->Id = FGuid::NewGuid();
		ProviderOut->A.Connect(0, FnCubeObj);
		ProviderFunc->GetExpressionCollection().AddExpression(FnCubeObj);
		ProviderFunc->GetExpressionCollection().AddExpression(ProviderOut);

		TStrongObjectPtr<UMaterial> CallerOutMat(NewObject<UMaterial>(
			GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_Test_FuncOutputCubeArrayMat")), RF_Transient));
		UMaterialExpressionMaterialFunctionCall* FnCallOut = NewObject<UMaterialExpressionMaterialFunctionCall>(CallerOutMat.Get());
		FnCallOut->SetMaterialFunction(ProviderFunc.Get());
		UMaterialExpressionTextureSample* CallerSample = NewObject<UMaterialExpressionTextureSample>(CallerOutMat.Get());
		CallerSample->MipValueMode = TMVM_None;
		CallerSample->TextureObject.Connect(0, FnCallOut);
		CallerOutMat->GetExpressionCollection().AddExpression(FnCallOut);
		CallerOutMat->GetExpressionCollection().AddExpression(CallerSample);
		CallerOutMat->GetEditorOnlyData()->BaseColor.Connect(0, CallerSample);
		CallerOutMat->UpdateCachedExpressionData();

		const FADOLumenLightingHazardsReport FnOutFailRep = Sub->AuditLumenAndRayTracingSceneHazards(CallerOutMat.Get());
		TestFalse(TEXT("CubeArray returned via MaterialFunctionCall into TMVM_None sample fails UE-263190 audit"), FnOutFailRep.bPassed);
		TestEqual(TEXT("Cross-function FunctionOutput CubeArray count == 1"), FnOutFailRep.HwrtCubeArrayOpcodeMaterialCount, 1);

		CallerSample->MipValueMode = TMVM_MipLevel;
		const FADOLumenLightingHazardsReport FnOutPassRep = Sub->AuditLumenAndRayTracingSceneHazards(CallerOutMat.Get());
		TestTrue(TEXT("CubeArray returned via MaterialFunctionCall into TMVM_MipLevel sample passes UE-263190 audit"), FnOutPassRep.bPassed);

		// Deep graph (> 64 expression hops) must NOT be truncated by recursion depth limits
		TStrongObjectPtr<UMaterial> DeepChainMat(NewObject<UMaterial>(
			GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_Test_DeepChainCubeArrayMat")), RF_Transient));
		UMaterialExpressionTextureSampleParameterCubeArray* DeepSample =
			NewObject<UMaterialExpressionTextureSampleParameterCubeArray>(DeepChainMat.Get());
		DeepSample->MipValueMode = TMVM_None;
		DeepChainMat->GetExpressionCollection().AddExpression(DeepSample);
		UMaterialExpression* ChainTail = DeepSample;
		for (int32 Hop = 0; Hop < 75; ++Hop)
		{
			UMaterialExpressionAdd* AddNode = NewObject<UMaterialExpressionAdd>(DeepChainMat.Get());
			AddNode->A.Connect(0, ChainTail);
			DeepChainMat->GetExpressionCollection().AddExpression(AddNode);
			ChainTail = AddNode;
		}
		DeepChainMat->GetEditorOnlyData()->BaseColor.Connect(0, ChainTail);
		DeepChainMat->UpdateCachedExpressionData();

		const FADOLumenLightingHazardsReport DeepFailRep = Sub->AuditLumenAndRayTracingSceneHazards(DeepChainMat.Get());
		TestFalse(TEXT("Deep 75-hop CubeArray(TMVM_None) chain is still detected without depth truncation"), DeepFailRep.bPassed);
		TestEqual(TEXT("Deep 75-hop CubeArray count == 1"), DeepFailRep.HwrtCubeArrayOpcodeMaterialCount, 1);
	}

	// 2. Scene-wide check: UE-384626 Non-Nanite VSM ghost shadow, UE-351204 distant PointLight VSM thrash,
	//    UE-327117 LocalExposure PreExposure swing, UE-261854 DFAO ScreenPercentage offset, UE-347709/UE-347065 HZB
	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("PreviewScene World valid"), World);
	if (!World) return false;

	UStaticMesh* EngineCube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	TestNotNull(TEXT("Engine Cube loaded"), EngineCube);
	if (!EngineCube) return false;

	// Duplicate non-Nanite static mesh at two far-apart locations (reach >= 5x PointLight attenuation radius).
	// Strip RF_Public|RF_Standalone and mark RF_Transient so the duplicate never leaks across GC cycles!
	TStrongObjectPtr<UStaticMesh> NonNaniteMesh(Cast<UStaticMesh>(StaticDuplicateObject(
		EngineCube,
		GetTransientPackage(),
		MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), TEXT("ADO_Test_NonNaniteCube")),
		RF_AllFlags & ~(RF_Public | RF_Standalone))));
	TestNotNull(TEXT("NonNaniteMesh duplicate created"), NonNaniteMesh.Get());
	if (!NonNaniteMesh.IsValid()) return false;
	NonNaniteMesh->SetFlags(RF_Transient);
	NonNaniteMesh->GetNaniteSettings().bEnabled = false;

	AActor* FloorActor = World->SpawnActor<AActor>();
	UStaticMeshComponent* FloorComp = NewObject<UStaticMeshComponent>(FloorActor, TEXT("NonNaniteFloor"));
	FloorComp->SetStaticMesh(NonNaniteMesh.Get());
	FloorComp->CastShadow = true;
	FloorComp->SetWorldLocation(FVector(3000.0, 0.0, 0.0));
	FloorActor->SetRootComponent(FloorComp);
	FloorComp->RegisterComponent();

	// Composite fixture+light actor (mesh + point light) to verify single-actor audit still uses world reach bounds!
	AActor* PointActor = World->SpawnActor<AActor>();
	UPointLightComponent* PointComp = NewObject<UPointLightComponent>(PointActor, TEXT("DistantVsmPointLight"));
	PointComp->SetMobility(EComponentMobility::Movable);
	PointComp->CastShadows = true;
	PointComp->bAllowMegaLights = true; // Verify default bAllowMegaLights=true still flags VSM distant thrash when MegaLights is off for project!
	PointComp->CastRaytracedShadow = ECastRayTracedShadow::Disabled;
	PointComp->AttenuationRadius = 300.0f; // SceneReach ~3000cm >= 5 * 300cm
	PointActor->SetRootComponent(PointComp);
	PointComp->RegisterComponent();

	UStaticMeshComponent* LampFixtureComp = NewObject<UStaticMeshComponent>(PointActor, TEXT("LampFixtureMesh"));
	LampFixtureComp->SetStaticMesh(NonNaniteMesh.Get());
	LampFixtureComp->CastShadow = false; // does not affect UE-384626 shadow-caster count, but gives PointActor valid local bounds
	LampFixtureComp->SetWorldScale3D(FVector(0.25, 0.25, 0.25));
	LampFixtureComp->SetupAttachment(PointComp);
	LampFixtureComp->RegisterComponent();

	APostProcessVolume* Ppv = World->SpawnActor<APostProcessVolume>();
	Ppv->bEnabled = true;
	Ppv->bUnbound = true;
	Ppv->Settings.bOverride_AutoExposureMethod = true;
	Ppv->Settings.AutoExposureMethod = EAutoExposureMethod::AEM_Manual;
	Ppv->Settings.bOverride_LocalExposureMethod = true;
	Ppv->Settings.LocalExposureMethod = ELocalExposureMethod::Bilateral;
	Ppv->Settings.bOverride_LocalExposureShadowContrastScale = true;
	Ppv->Settings.LocalExposureShadowContrastScale = 0.0f;

	AActor* SkyActor = World->SpawnActor<AActor>();
	USkyLightComponent* SkyComp = NewObject<USkyLightComponent>(SkyActor, TEXT("MovableDfaoSkyLight"));
	SkyComp->SetMobility(EComponentMobility::Movable);
	SkyComp->CastShadows = true;
	SkyActor->SetRootComponent(SkyComp);
	SkyComp->RegisterComponent();

	World->SendAllEndOfFrameUpdates();
	FlushRenderingCommands();

	{
		ADO_NS::FScopedIntCVarOverrides ScopedInt(false);
		ADOTestHelpers::FScopedFloatCVarOverrides ScopedFloat;
		ScopedInt.OverrideInt(TEXT("r.Nanite"), 1);
		ScopedInt.OverrideInt(TEXT("r.Nanite.ProjectEnabled"), 1);
		ScopedInt.OverrideInt(TEXT("r.Nanite.AllowSkinnedMeshes"), 1);
		ScopedInt.OverrideInt(TEXT("r.SkinnedMesh.RenderNanite"), 1);
		ScopedInt.OverrideInt(TEXT("r.Shadow.Virtual.Enable"), 1);
		ScopedInt.OverrideInt(TEXT("r.Shadow.Virtual.ProjectEnabled"), 1);
		ScopedInt.OverrideInt(TEXT("r.Shadow.Virtual.Cache"), 1);
		ScopedInt.OverrideInt(TEXT("r.Shadow.Virtual.NonNanite.IncludeInCoarsePages"), 0);
		ScopedInt.OverrideInt(TEXT("r.Shadow.Virtual.DistantLightMode"), 1);
		ScopedInt.OverrideInt(TEXT("r.Shadow.Virtual.MaxDistantUpdatePerFrame"), -1); // negative = unlimited thrash
		ScopedInt.OverrideInt(TEXT("r.Shadow.Virtual.MarkPixelPagesMipModeLocal"), 0);
		ScopedInt.OverrideInt(TEXT("r.MegaLights.Allowed"), 1);
		ScopedInt.OverrideInt(TEXT("r.MegaLights.EnableForProject"), 0);
		ScopedInt.OverrideInt(TEXT("r.LocalExposure"), 1);
		ScopedInt.OverrideInt(TEXT("r.DefaultFeature.AutoExposure"), 1);
		ScopedInt.OverrideInt(TEXT("r.DynamicGlobalIlluminationMethod"), 0);
		ScopedInt.OverrideInt(TEXT("r.ReflectionMethod"), 0);
		ScopedInt.OverrideInt(TEXT("r.GenerateMeshDistanceFields"), 1);
		ScopedInt.OverrideInt(TEXT("r.DistanceFieldAO"), 1);
		ScopedInt.OverrideInt(TEXT("r.AOUseHistory"), 1);
		ScopedInt.OverrideInt(TEXT("r.AOQuality"), 2);
		ScopedInt.OverrideInt(TEXT("r.DynamicRes.OperationMode"), 1);
		ScopedInt.OverrideInt(TEXT("r.AllowOcclusionQueries"), 1);
		ScopedInt.OverrideInt(TEXT("r.HZBOcclusion"), 1);
		ScopedInt.OverrideInt(TEXT("vr.InstancedStereo"), 1);
		ScopedFloat.OverrideFloat(TEXT("r.EyeAdaptation.PreExposureOverride"), 0.0f);
		ScopedFloat.OverrideFloat(TEXT("r.ScreenPercentage"), 0.0f);
		ScopedFloat.OverrideFloat(TEXT("r.ScreenPercentage.Default"), 100.0f);
		ScopedFloat.OverrideFloat(TEXT("r.DefaultFeature.LocalExposure.ShadowContrastScale"), 1.0f);
		ScopedFloat.OverrideFloat(TEXT("r.DefaultFeature.LocalExposure.HighlightContrastScale"), 1.0f);

		const FADOLumenLightingHazardsReport Rep = Sub->AuditLumenAndRayTracingSceneHazards(World);
		TestFalse(TEXT("Wave2 hazard scene fails audit"), Rep.bPassed);
		TestEqual(TEXT("UE-384626 Non-Nanite ghost shadow count == 1"), Rep.VsmNonNaniteGhostShadowComponentCount, 1);
		TestTrue(TEXT("Flags VSM_NONNANITE_UNREFERENCED_GHOST_SHADOW_RISK"),
			Rep.FailureCodes.Contains(TEXT("VSM_NONNANITE_UNREFERENCED_GHOST_SHADOW_RISK")));
		TestEqual(TEXT("UE-351204 Distant PointLight VSM thrash count == 1 (including negative MaxDistantUpdatePerFrame)"), Rep.VsmDistantPointLightThrashCount, 1);
		TestTrue(TEXT("Flags VSM_DISTANT_POINT_LIGHT_CACHE_THRASH_RISK"),
			Rep.FailureCodes.Contains(TEXT("VSM_DISTANT_POINT_LIGHT_CACHE_THRASH_RISK")));
		TestEqual(TEXT("UE-327117 LocalExposure PreExposure PPV count == 1"), Rep.LocalExposurePreExposureHazardVolumeCount, 1);
		TestTrue(TEXT("Flags LOCAL_EXPOSURE_PREEXPOSURE_SWING_RISK"),
			Rep.FailureCodes.Contains(TEXT("LOCAL_EXPOSURE_PREEXPOSURE_SWING_RISK")));
		TestTrue(TEXT("UE-261854 flags DFAO_HISTORY_VELOCITY_UV_OFFSET_RISK"),
			Rep.bDfaoHistoryVelocityOffsetRisk && Rep.FailureCodes.Contains(TEXT("DFAO_HISTORY_VELOCITY_UV_OFFSET_RISK")));
		TestTrue(TEXT("UE-347709 / UE-347065 flags HZB_OCCLUSION_FLUSH_OR_STEREO_RISK"),
			Rep.bHzbOcclusionFlushOrStereoRisk && Rep.FailureCodes.Contains(TEXT("HZB_OCCLUSION_FLUSH_OR_STEREO_RISK")));

		// Single-actor composite fixture+light audit resolves world bounds cleanly (and skips global-only PPV/HZB leakage)
		const FADOLumenLightingHazardsReport SingleLightRep = Sub->AuditLumenAndRayTracingSceneHazards(PointActor);
		TestEqual(TEXT("Single-actor composite mesh+PointLight audit detects UE-351204 via world bounds"), SingleLightRep.VsmDistantPointLightThrashCount, 1);
		TestEqual(TEXT("Single-actor PointLight audit does not leak world PPV hazards"), SingleLightRep.LocalExposurePreExposureHazardVolumeCount, 0);
		TestFalse(TEXT("Single-actor PointLight audit does not leak global HZB flag"), SingleLightRep.bHzbOcclusionFlushOrStereoRisk);

		// Verify feature-disable CVars suppress their corresponding hazards cleanly (r.LocalExposure=0, r.AOUseHistory=0,
		// r.AllowOcclusionQueries=0, out-of-range DistantLightMode=3)
		ScopedInt.OverrideInt(TEXT("r.Shadow.Virtual.NonNanite.IncludeInCoarsePages"), 1);
		ScopedInt.OverrideInt(TEXT("r.Shadow.Virtual.DistantLightMode"), 3);
		ScopedInt.OverrideInt(TEXT("r.LocalExposure"), 0);
		ScopedInt.OverrideInt(TEXT("r.AOUseHistory"), 0);
		ScopedInt.OverrideInt(TEXT("r.AllowOcclusionQueries"), 0);
		const FADOLumenLightingHazardsReport GatedRep = Sub->AuditLumenAndRayTracingSceneHazards(World);
		TestTrue(FString::Printf(TEXT("Disabled LocalExposure/AOUseHistory/AllowOcclusionQueries + out-of-range DistantLightMode=3 pass cleanly (%s)"), *GatedRep.SummaryLog), GatedRep.bPassed);
	}

	// Verify clean settings produce ZERO false positives — INCLUDING non-Lumen DFAO at native 100% (r.ScreenPercentage=0 -> default 100%)
	// and BlendWeight == 0 disabled PPV!
	{
		Ppv->BlendWeight = 0.0f;
		ADO_NS::FScopedIntCVarOverrides ScopedClean(false);
		ADOTestHelpers::FScopedFloatCVarOverrides ScopedCleanFloat;
		ScopedClean.OverrideInt(TEXT("r.Nanite"), 1);
		ScopedClean.OverrideInt(TEXT("r.Nanite.ProjectEnabled"), 1);
		ScopedClean.OverrideInt(TEXT("r.Nanite.AllowSkinnedMeshes"), 1);
		ScopedClean.OverrideInt(TEXT("r.SkinnedMesh.RenderNanite"), 1);
		ScopedClean.OverrideInt(TEXT("r.Shadow.Virtual.Enable"), 1);
		ScopedClean.OverrideInt(TEXT("r.Shadow.Virtual.ProjectEnabled"), 1);
		ScopedClean.OverrideInt(TEXT("r.Shadow.Virtual.Cache"), 1);
		ScopedClean.OverrideInt(TEXT("r.Shadow.Virtual.NonNanite.IncludeInCoarsePages"), 1);
		ScopedClean.OverrideInt(TEXT("r.Shadow.Virtual.DistantLightMode"), 0);
		ScopedClean.OverrideInt(TEXT("r.Shadow.Virtual.MarkPixelPagesMipModeLocal"), 0);
		ScopedClean.OverrideInt(TEXT("r.MegaLights.EnableForProject"), 0);
		ScopedClean.OverrideInt(TEXT("r.LocalExposure"), 1);
		ScopedClean.OverrideInt(TEXT("r.DefaultFeature.AutoExposure"), 1);
		ScopedClean.OverrideInt(TEXT("r.DynamicGlobalIlluminationMethod"), 0);
		ScopedClean.OverrideInt(TEXT("r.ReflectionMethod"), 0);
		ScopedClean.OverrideInt(TEXT("r.GenerateMeshDistanceFields"), 1);
		ScopedClean.OverrideInt(TEXT("r.DistanceFieldAO"), 1);
		ScopedClean.OverrideInt(TEXT("r.AOUseHistory"), 1);
		ScopedClean.OverrideInt(TEXT("r.AOQuality"), 2);
		ScopedClean.OverrideInt(TEXT("r.DynamicRes.OperationMode"), 0);
		ScopedClean.OverrideInt(TEXT("r.AllowOcclusionQueries"), 1);
		ScopedClean.OverrideInt(TEXT("r.HZBOcclusion"), 0);
		ScopedCleanFloat.OverrideFloat(TEXT("r.ScreenPercentage"), 0.0f);
		ScopedCleanFloat.OverrideFloat(TEXT("r.ScreenPercentage.Default"), 100.0f);
		ScopedCleanFloat.OverrideFloat(TEXT("r.EyeAdaptation.PreExposureOverride"), 0.0f);
		ScopedCleanFloat.OverrideFloat(TEXT("r.DefaultFeature.LocalExposure.ShadowContrastScale"), 1.0f);
		ScopedCleanFloat.OverrideFloat(TEXT("r.DefaultFeature.LocalExposure.HighlightContrastScale"), 1.0f);

		const FADOLumenLightingHazardsReport CleanRep = Sub->AuditLumenAndRayTracingSceneHazards(World);
		TestTrue(FString::Printf(TEXT("Clean non-Lumen native-100%% DFAO + BlendWeight=0 PPV passes with zero false positives (%s)"), *CleanRep.SummaryLog), CleanRep.bPassed);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADO_FabReviewComplianceTest,
	"AgentDataOptics.Packaging.FabReviewCompliance",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADO_FabReviewComplianceTest::RunTest(const FString& Parameters)
{
	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("AgentDataOptics"));
	TestTrue(TEXT("AgentDataOptics plugin descriptor is registered"), Plugin.IsValid());
	if (!Plugin.IsValid()) return false;

	FString PluginRoot = FPaths::ConvertRelativePathToFull(Plugin->GetBaseDir());
	FPaths::NormalizeDirectoryName(PluginRoot);
	const bool bIsInstalledPlugin = Plugin->GetDescriptor().bInstalled;
	const bool bIsGitDevCheckout =
		IFileManager::Get().DirectoryExists(*(PluginRoot / TEXT(".git"))) ||
		IFileManager::Get().FileExists(*(PluginRoot / TEXT(".git")));
	// Treat both git clones and GitHub / `git archive` source exports (which omit .git but keep .github/
	// and tools/checks/check_fab_compliance.py) as source repo trees, while installed/staged/Fab builds are audited strictly.
	const bool bIsSourceRepoTree =
		!bIsInstalledPlugin &&
		(bIsGitDevCheckout ||
		 IFileManager::Get().DirectoryExists(*(PluginRoot / TEXT(".github"))) ||
		 IFileManager::Get().FileExists(*(PluginRoot / TEXT("tools/checks/check_fab_compliance.py"))));

	// Helper: check a dated copyright line matching `// Copyright 20XX(-20YY) Solarian Industries LLC. All Rights Reserved.`
	auto HasCompliantDatedCopyrightHeader = [](const FString& FileContent) -> bool
	{
		FString FirstLine;
		int32 NewlineIdx = INDEX_NONE;
		if (FileContent.FindChar(TEXT('\n'), NewlineIdx))
		{
			FirstLine = FileContent.Left(NewlineIdx);
		}
		else
		{
			FirstLine = FileContent;
		}
		FirstLine.TrimEndInline();
		if (FirstLine.Len() > 0 && FirstLine[0] == static_cast<TCHAR>(0xFEFF))
		{
			FirstLine.RightChopInline(1);
		}

		const FString Prefix(TEXT("// Copyright "));
		const FString Suffix(TEXT(" Solarian Industries LLC. All Rights Reserved."));
		if (FirstLine.Len() <= Prefix.Len() + Suffix.Len() ||
			!FirstLine.StartsWith(Prefix, ESearchCase::CaseSensitive) ||
			!FirstLine.EndsWith(Suffix, ESearchCase::CaseSensitive))
		{
			return false;
		}
		const FString YearPart = FirstLine.Mid(Prefix.Len(), FirstLine.Len() - Prefix.Len() - Suffix.Len()).TrimStartAndEnd();
		auto IsFourDigitYear20xx = [](const FString& S) -> bool
		{
			return S.Len() == 4 && S[0] == TEXT('2') && S[1] == TEXT('0') &&
				FChar::IsDigit(S[2]) && FChar::IsDigit(S[3]);
		};
		if (IsFourDigitYear20xx(YearPart))
		{
			return true;
		}
		int32 DashIdx = INDEX_NONE;
		if (YearPart.FindChar(TEXT('-'), DashIdx))
		{
			return IsFourDigitYear20xx(YearPart.Left(DashIdx).TrimStartAndEnd()) &&
				IsFourDigitYear20xx(YearPart.Mid(DashIdx + 1).TrimStartAndEnd());
		}
		return false;
	};

	// Assemble disallowed external-policy tokens dynamically so this Source test file stays clean of literal phrases.
	const TArray<FString> DisallowedPolicyTokens = {
		FString(TEXT("SPDX-")) + TEXT("License-Identifier"),
		FString(TEXT("MIT")) + TEXT(" License"),
		FString(TEXT("Apache")) + TEXT(" License"),
		FString(TEXT("Apache-")) + TEXT("2.0"),
		FString(TEXT("General Public")) + TEXT(" License"),
		FString(TEXT("BSD")) + TEXT(" License"),
		FString(TEXT("BSD-")) + TEXT("2-Clause"),
		FString(TEXT("BSD-")) + TEXT("3-Clause"),
		FString(TEXT("Mozilla Public")) + TEXT(" License"),
		FString(TEXT("Creative")) + TEXT(" Commons"),
		FString(TEXT("End-User ")) + TEXT("License Agreement"),
		FString(TEXT("EU")) + TEXT("LA"),
		FString(TEXT("Code of ")) + TEXT("Conduct"),
	};

	auto FindDisallowedPolicyToken = [&DisallowedPolicyTokens](const FString& Content, FString& OutToken) -> bool
	{
		for (const FString& Token : DisallowedPolicyTokens)
		{
			int32 SearchPos = 0;
			while (SearchPos < Content.Len())
			{
				const int32 FoundIdx = Content.Find(Token, ESearchCase::IgnoreCase, ESearchDir::FromStart, SearchPos);
				if (FoundIdx == INDEX_NONE) break;
				const int32 EndIdx = FoundIdx + Token.Len();
				const bool bLeftBoundary = (FoundIdx == 0) || !FChar::IsAlnum(Content[FoundIdx - 1]);
				const bool bRightBoundary = (EndIdx >= Content.Len()) || !FChar::IsAlnum(Content[EndIdx]);
				if (bLeftBoundary && bRightBoundary)
				{
					OutToken = Token;
					return true;
				}
				SearchPos = FoundIdx + 1;
			}
		}
		// Check Markdown H1-H6 License headings on any line without matching unrelated prose.
		TArray<FString> Lines;
		Content.ParseIntoArrayLines(Lines);
		const FString HeadingWord = FString(TEXT("Lic")) + TEXT("ense");
		for (FString Line : Lines)
		{
			Line.TrimStartInline();
			if (!Line.StartsWith(TEXT("#"))) continue;
			int32 HashCount = 0;
			while (HashCount < Line.Len() && Line[HashCount] == TEXT('#')) ++HashCount;
			if (HashCount >= 1 && HashCount <= 6 && HashCount < Line.Len() && FChar::IsWhitespace(Line[HashCount]))
			{
				const FString Rest = Line.Mid(HashCount).TrimStartAndEnd();
				if (Rest.Equals(HeadingWord, ESearchCase::IgnoreCase) ||
					Rest.StartsWith(HeadingWord + TEXT(" "), ESearchCase::IgnoreCase))
				{
					OutToken = FString(TEXT("# ")) + HeadingWord;
					return true;
				}
			}
		}
		return false;
	};

	// 1. Every file under Source/ (and Shaders/ if present) must carry a dated copyright notice and zero external license strings.
	TArray<FString> SourceFiles;
	for (const TCHAR* CodeRoot : { TEXT("Source"), TEXT("Shaders") })
	{
		const FString CodeDir = PluginRoot / CodeRoot;
		if (IFileManager::Get().DirectoryExists(*CodeDir))
		{
			IFileManager::Get().FindFilesRecursive(SourceFiles, *CodeDir, TEXT("*"), true, false, false);
		}
	}
	const TSet<FString> SourceExts = {
		TEXT("h"), TEXT("hpp"), TEXT("inl"), TEXT("cpp"), TEXT("c"),
		TEXT("cc"), TEXT("cxx"), TEXT("cs"), TEXT("usf"), TEXT("ush")
	};
	int32 AuditedSourceCount = 0;
	for (const FString& FullPath : SourceFiles)
	{
		const FString Ext = FPaths::GetExtension(FullPath).ToLower();
		if (!SourceExts.Contains(Ext)) continue;
		++AuditedSourceCount;

		FString Content;
		TestTrue(FString::Printf(TEXT("Read Source file %s"), *FullPath), FFileHelper::LoadFileToString(Content, *FullPath));
		TestTrue(
			FString::Printf(TEXT("Source file has dated copyright header: %s"), *FullPath),
			HasCompliantDatedCopyrightHeader(Content));

		FString BadToken;
		const bool bHasBadToken = FindDisallowedPolicyToken(Content, BadToken);
		TestFalse(
			FString::Printf(TEXT("Source file contains disallowed external policy phrase (%s): %s"), *BadToken, *FullPath),
			bHasBadToken);
	}
	TestTrue(FString::Printf(TEXT("Audited >= 50 Source files (actual=%d)"), AuditedSourceCount), AuditedSourceCount >= 50);

	// 2. Config/FilterPlugin.ini: required in source checkouts (RunUAT BuildPlugin consumes it during binary staging);
	//    whenever present, verify ordered rules include docs/skills and exclude external license files & tools/ Python scripts.
	const FString FilterIniPath = PluginRoot / TEXT("Config/FilterPlugin.ini");
	const bool bHasFilterIni = IFileManager::Get().FileExists(*FilterIniPath);
	if (!bIsInstalledPlugin || bIsSourceRepoTree)
	{
		TestTrue(TEXT("Config/FilterPlugin.ini exists in source plugin tree"), bHasFilterIni);
	}
	if (bHasFilterIni)
	{
		FString FilterIniText;
		TestTrue(TEXT("Config/FilterPlugin.ini is readable"), FFileHelper::LoadFileToString(FilterIniText, *FilterIniPath));
		TArray<FString> Lines;
		FilterIniText.ParseIntoArrayLines(Lines);
		bool bInSection = false;
		bool bHasSection = false;
		bool bHasReadme = false;
		bool bHasSkills = false;
		bool bHasAgentSkills = false;
		bool bHasDocs = false;
		bool bIncludesDisallowed = false;
		bool bMalformedTagRule = false;
		const FString LicWord = FString(TEXT("lic")) + TEXT("ense");
		const FString LicenceWord = FString(TEXT("lic")) + TEXT("ence");
		const FString EulaWord = FString(TEXT("eu")) + TEXT("la");
		const FString ConductWord = FString(TEXT("conduct"));
		for (FString Line : Lines)
		{
			Line.TrimStartAndEndInline();
			if (Line.Len() > 0 && Line[0] == static_cast<TCHAR>(0xFEFF))
			{
				Line.RightChopInline(1);
			}
			if (Line.IsEmpty() || Line.StartsWith(TEXT(";"))) continue;
			// Mirror UE 5.9 FileFilter.cs:245-248: section header switches on StartsWith('[') with exact match (no ';' comment stripping).
			if (Line.StartsWith(TEXT("[")))
			{
				bInSection = Line.Equals(TEXT("[FilterPlugin]"), ESearchCase::CaseSensitive);
				bHasSection |= bInSection;
				continue;
			}
			if (!bInSection) continue;
			bool bHasTagPrefix = false;
			if (Line.StartsWith(TEXT("{")))
			{
				int32 CloseBrace = INDEX_NONE;
				if (Line.FindChar(TEXT('}'), CloseBrace))
				{
					bHasTagPrefix = true;
					Line = Line.Mid(CloseBrace + 1).TrimStart();
				}
				else
				{
					bMalformedTagRule = true;
					continue;
				}
			}
			const bool bIsExclude = Line.StartsWith(TEXT("-"));
			FString Pattern = bIsExclude ? Line.Mid(1).TrimStart() : Line;
			Pattern.ReplaceInline(TEXT("\\"), TEXT("/"));
			if (Pattern.StartsWith(TEXT("/")))
			{
				Pattern.RightChopInline(1);
			}
			const FString PatLower = Pattern.ToLower();

			// Required packaged paths must be satisfied by UNTAGGED rules (not platform-restricted {Win64} rules);
			// later wildcard excludes (tagged or untagged) clear any affected required path.
			if (bIsExclude)
			{
				if (PatLower == TEXT("...") || PatLower == TEXT("*") || PatLower == TEXT("*.md") || PatLower == TEXT(".../*.md") || PatLower == TEXT("readme.md"))
				{
					bHasReadme = false;
				}
				if (PatLower == TEXT("...") || PatLower == TEXT(".../*.md") || PatLower == TEXT("skills/...") || PatLower == TEXT("skills/*") || PatLower == TEXT("skills/*.md"))
				{
					bHasSkills = false;
				}
				if (PatLower == TEXT("...") || PatLower == TEXT(".../*.md") || PatLower == TEXT("agentskills/...") || PatLower == TEXT("agentskills/*") || PatLower == TEXT("agentskills/.../*.md"))
				{
					bHasAgentSkills = false;
				}
				if (PatLower == TEXT("...") || PatLower == TEXT(".../*.md") || PatLower == TEXT("docs/...") || PatLower == TEXT("docs/*") || PatLower == TEXT("docs/*.md"))
				{
					bHasDocs = false;
				}
			}
			else if (!bHasTagPrefix)
			{
				if (PatLower == TEXT("readme.md")) bHasReadme = true;
				if (PatLower == TEXT("skills/...")) bHasSkills = true;
				if (PatLower == TEXT("agentskills/...")) bHasAgentSkills = true;
				if (PatLower == TEXT("docs/...")) bHasDocs = true;
			}

			if (!bIsExclude)
			{
				if (PatLower == TEXT("tools") || PatLower.StartsWith(TEXT("tools/")) ||
					PatLower.EndsWith(TEXT(".py")) ||
					PatLower.StartsWith(LicWord) || PatLower.StartsWith(LicenceWord) ||
					PatLower.Contains(EulaWord) ||
					PatLower.StartsWith(TEXT("copying")) || PatLower.Contains(ConductWord) ||
					PatLower == TEXT("fabmedia") || PatLower.StartsWith(TEXT("fabmedia/")) ||
					PatLower == TEXT("saved") || PatLower.StartsWith(TEXT("saved/")) ||
					PatLower == TEXT("binaries") || PatLower.StartsWith(TEXT("binaries/")) ||
					PatLower == TEXT("intermediate") || PatLower.StartsWith(TEXT("intermediate/")) ||
					PatLower == TEXT(".git") || PatLower.StartsWith(TEXT(".git/")))
				{
					bIncludesDisallowed = true;
				}
			}
		}
		TestTrue(TEXT("FilterPlugin.ini contains [FilterPlugin] section"), bHasSection);
		TestFalse(TEXT("FilterPlugin.ini contains no malformed unclosed {Tag rules"), bMalformedTagRule);
		TestTrue(TEXT("FilterPlugin.ini includes /README.md"), bHasReadme);
		TestTrue(TEXT("FilterPlugin.ini includes /Skills/..."), bHasSkills);
		TestTrue(TEXT("FilterPlugin.ini includes /AgentSkills/..."), bHasAgentSkills);
		TestTrue(TEXT("FilterPlugin.ini includes /docs/..."), bHasDocs);
		TestFalse(TEXT("FilterPlugin.ini does not include /tools, .py, local dev folders, or external license/policy files"), bIncludesDisallowed);
	}

	// 3. Packaged docs, skills, README, .uplugin, and Config/*.ini must be clean of external license/policy notices.
	TArray<FString> DocFilesToScan;
	for (const TCHAR* RootTextFile : { TEXT("README.md"), TEXT("AgentDataOptics.uplugin") })
	{
		const FString Path = PluginRoot / RootTextFile;
		if (IFileManager::Get().FileExists(*Path))
		{
			DocFilesToScan.Add(Path);
		}
	}
	for (const TCHAR* DocSubdir : { TEXT("Skills"), TEXT("AgentSkills"), TEXT("docs"), TEXT("Config") })
	{
		const FString SubDir = PluginRoot / DocSubdir;
		if (IFileManager::Get().DirectoryExists(*SubDir))
		{
			IFileManager::Get().FindFilesRecursive(DocFilesToScan, *SubDir, TEXT("*"), true, false, false);
		}
	}
	TestTrue(FString::Printf(TEXT("Found >= 5 packaged README/uplugin/Skills/docs files to audit (actual=%d)"), DocFilesToScan.Num()),
		DocFilesToScan.Num() >= 5);
	for (const FString& DocPath : DocFilesToScan)
	{
		FString Content;
		TestTrue(FString::Printf(TEXT("Read packaged doc/config %s"), *DocPath), FFileHelper::LoadFileToString(Content, *DocPath));
		FString BadToken;
		const bool bHasBadToken = FindDisallowedPolicyToken(Content, BadToken);
		TestFalse(
			FString::Printf(TEXT("Packaged doc/config clean of external policy phrase (%s): %s"), *BadToken, *DocPath),
			bHasBadToken);
	}

	// 4. Audit top-level plugin entries (pruning build/VCS dirs before recursion on source repo trees,
	//    while FAILING leaked Saved/Build/DerivedDataCache/HostProject/tools/FabMedia/.git on staged builds!).
	const TSet<FString> AllowedStagedBuildDirs = {
		TEXT("binaries"), TEXT("intermediate")
	};
	const TSet<FString> SourceOnlySkippedTopDirs = {
		TEXT("binaries"), TEXT("build"), TEXT("intermediate"), TEXT("saved"), TEXT("hostproject"), TEXT("deriveddatacache"),
		TEXT("tools"), TEXT("fabmedia")
	};
	const TSet<FString> ForbiddenStagedTopDirs = {
		TEXT("build"), TEXT("saved"), TEXT("hostproject"), TEXT("deriveddatacache"), TEXT("tools"), TEXT("fabmedia")
	};
	const FString DisallowedLicenseBase = FString(TEXT("lic")) + TEXT("ense");
	const FString DisallowedLicenceBase = FString(TEXT("lic")) + TEXT("ence");
	const FString DisallowedEulaWord = FString(TEXT("eu")) + TEXT("la");
	const FString DisallowedConductWord = FString(TEXT("conduct"));

	auto AuditSinglePackagedFile = [&](const FString& FullPath)
	{
		FString Rel = FullPath;
		const bool bMadeRel = FPaths::MakePathRelativeTo(Rel, *(PluginRoot + TEXT("/")));
		Rel.ReplaceInline(TEXT("\\"), TEXT("/"));
		TestTrue(FString::Printf(TEXT("Path resolves inside plugin root: %s"), *FullPath),
			bMadeRel && !Rel.StartsWith(TEXT("..")));

		const FString PluginRelPath = FString(TEXT("AgentDataOptics/")) + Rel;
		TestTrue(
			FString::Printf(TEXT("Packaged path <= 170 chars (%d): %s"), PluginRelPath.Len(), *PluginRelPath),
			PluginRelPath.Len() <= 170);
		if (Rel.StartsWith(TEXT("Content/"), ESearchCase::IgnoreCase))
		{
			TestTrue(
				FString::Printf(TEXT("Content path <= 140 chars (%d): %s"), PluginRelPath.Len(), *PluginRelPath),
				PluginRelPath.Len() <= 140);
		}

		const FString Ext = FPaths::GetExtension(Rel).ToLower();
		const FString BaseLower = FPaths::GetBaseFilename(Rel).ToLower();
		if (Ext == TEXT("py"))
		{
			TestTrue(
				FString::Printf(TEXT("Packaged Python script must live under Content/Python/: %s"), *Rel),
				Rel.StartsWith(TEXT("Content/Python/"), ESearchCase::IgnoreCase));
		}
		TestFalse(
			FString::Printf(TEXT("Packaged plugin must not contain Python cache artifacts: %s"), *Rel),
			Ext == TEXT("pyc") || Ext == TEXT("pyo") || Rel.Contains(TEXT("__pycache__"), ESearchCase::IgnoreCase));
		TestFalse(
			FString::Printf(TEXT("Packaged plugin must not ship external license/conduct file: %s"), *Rel),
			BaseLower == DisallowedLicenseBase || BaseLower.StartsWith(DisallowedLicenseBase + TEXT("_")) ||
			BaseLower.StartsWith(DisallowedLicenseBase + TEXT("-")) ||
			BaseLower == DisallowedLicenceBase || BaseLower == TEXT("copying") ||
			BaseLower.Contains(DisallowedEulaWord) || BaseLower.Contains(DisallowedConductWord) ||
			BaseLower == TEXT("notice"));
	};

	TArray<FString> RootFiles;
	IFileManager::Get().FindFiles(RootFiles, *(PluginRoot / TEXT("*")), true, false);
	for (const FString& FileName : RootFiles)
	{
		if (bIsSourceRepoTree &&
			(FileName.StartsWith(TEXT(".")) || FileName.Equals(DisallowedLicenseBase, ESearchCase::IgnoreCase)))
		{
			continue;
		}
		AuditSinglePackagedFile(PluginRoot / FileName);
	}

	TArray<FString> RootDirs;
	IFileManager::Get().FindFiles(RootDirs, *(PluginRoot / TEXT("*")), false, true);
	for (const FString& DirName : RootDirs)
	{
		const FString DirLower = DirName.ToLower();
		if (bIsSourceRepoTree)
		{
			if (DirLower.StartsWith(TEXT(".")) || SourceOnlySkippedTopDirs.Contains(DirLower)) continue;
		}
		else
		{
			if (AllowedStagedBuildDirs.Contains(DirLower)) continue;
			TestFalse(
				FString::Printf(TEXT("Staged plugin must not leak dev/cache/hidden top-level directory: %s"), *DirName),
				DirLower.StartsWith(TEXT(".")) || ForbiddenStagedTopDirs.Contains(DirLower));
			if (DirLower.StartsWith(TEXT(".")) || ForbiddenStagedTopDirs.Contains(DirLower)) continue;
		}

		TArray<FString> SubFiles;
		IFileManager::Get().FindFilesRecursive(SubFiles, *(PluginRoot / DirName), TEXT("*"), true, false, false);
		for (const FString& FullPath : SubFiles)
		{
			AuditSinglePackagedFile(FullPath);
		}
	}

	// 5. Fab Technical Requirements 4.3.7.3.a: every module declared in AgentDataOptics.uplugin must have
	//    its own <Module>.Build.cs, Public/, and Private/ folders directly under Source/<Module>/ with real files.
	const FPluginDescriptor& PluginDesc = Plugin->GetDescriptor();
	TestTrue(TEXT("AgentDataOptics.uplugin declares >= 1 code module"), PluginDesc.Modules.Num() > 0);
	for (const FModuleDescriptor& Mod : PluginDesc.Modules)
	{
		const FString ModName = Mod.Name.ToString();
		const FString ModDir = PluginRoot / TEXT("Source") / ModName;
		const FString BuildCsPath = ModDir / (ModName + TEXT(".Build.cs"));
		const FString PublicDir = ModDir / TEXT("Public");
		const FString PrivateDir = ModDir / TEXT("Private");
		TestTrue(FString::Printf(TEXT("Module %s has %s.Build.cs"), *ModName, *ModName),
			IFileManager::Get().FileExists(*BuildCsPath));
		TArray<FString> PublicFiles;
		if (IFileManager::Get().DirectoryExists(*PublicDir))
		{
			IFileManager::Get().FindFilesRecursive(PublicFiles, *PublicDir, TEXT("*"), true, false, false);
		}
		TArray<FString> PrivateFiles;
		if (IFileManager::Get().DirectoryExists(*PrivateDir))
		{
			IFileManager::Get().FindFilesRecursive(PrivateFiles, *PrivateDir, TEXT("*"), true, false, false);
		}
		TestTrue(FString::Printf(TEXT("Module %s has Public/ folder with >= 1 file (actual=%d)"), *ModName, PublicFiles.Num()),
			PublicFiles.Num() > 0);
		TestTrue(FString::Printf(TEXT("Module %s has Private/ folder with >= 1 file (actual=%d)"), *ModName, PrivateFiles.Num()),
			PrivateFiles.Num() > 0);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOClothGarmentAndMultiCompBugHuntTest,
	"AgentDataOptics.Core.ClothGarmentMultiCompBugHunt",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOClothGarmentAndMultiCompBugHuntTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("AgentDataOpticsSubsystem is available"), Sub);
	if (!Sub) return false;

	auto CreateIndexedStaticMesh = [](const FString& Name, const TArray<FVector3f>& Positions, const TArray<FIntVector>& Tris, UMaterialInterface* Mat = nullptr) -> UStaticMesh*
	{
		UStaticMesh* SM = NewObject<UStaticMesh>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), FName(*Name)),
			RF_Transient);
		UMaterialInterface* UseMat = Mat ? Mat : UMaterial::GetDefaultMaterial(MD_Surface);
		SM->GetStaticMaterials().Add(FStaticMaterial(UseMat, TEXT("MainMat"), TEXT("MainMat")));
		SM->SetNumSourceModels(1);
		FMeshDescription MD;
		FStaticMeshAttributes Attrs(MD);
		Attrs.Register();
		const FPolygonGroupID PG = MD.CreatePolygonGroup();
		Attrs.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("MainMat");
		TVertexAttributesRef<FVector3f> VPos = MD.GetVertexPositions();
		TVertexInstanceAttributesRef<FVector3f> INorm = Attrs.GetVertexInstanceNormals();
		TVertexInstanceAttributesRef<FVector2f> IUV = Attrs.GetVertexInstanceUVs();
		IUV.SetNumChannels(1);

		TArray<FVertexID> VIds;
		VIds.SetNum(Positions.Num());
		TArray<FVector3f> SmoothN;
		SmoothN.Init(FVector3f::ZeroVector, Positions.Num());
		for (int32 i = 0; i < Positions.Num(); ++i)
		{
			VIds[i] = MD.CreateVertex();
			VPos[VIds[i]] = Positions[i];
		}
		for (const FIntVector& T : Tris)
		{
			// UE uses clockwise front-face winding in LH space: Cross(P2 - P0, P1 - P0) points outward.
			const FVector3f N = FVector3f::CrossProduct(Positions[T.Z] - Positions[T.X], Positions[T.Y] - Positions[T.X]).GetSafeNormal();
			SmoothN[T.X] += N;
			SmoothN[T.Y] += N;
			SmoothN[T.Z] += N;
		}
		for (FVector3f& N : SmoothN)
		{
			if (!N.Normalize()) N = FVector3f(0.0f, 0.0f, 1.0f);
		}
		for (const FIntVector& T : Tris)
		{
			TArray<FVertexInstanceID> VIs;
			const int32 IdxArr[3] = { T.X, T.Y, T.Z };
			for (int32 k = 0; k < 3; ++k)
			{
				const FVertexInstanceID VI = MD.CreateVertexInstance(VIds[IdxArr[k]]);
				INorm[VI] = SmoothN[IdxArr[k]];
				IUV.Set(VI, 0, FVector2f(Positions[IdxArr[k]].X * 0.02f, Positions[IdxArr[k]].Z * 0.02f));
				VIs.Add(VI);
			}
			MD.CreateTriangle(PG, VIs);
		}
		SM->CreateMeshDescription(0, MoveTemp(MD));
		SM->CommitMeshDescription(0);
		SM->Build(true);
		return SM;
	};

	auto BuildCylinderMesh = [&](const FString& Name, float RadiusCm, float ZMin, float ZMax, int32 Segs, int32 Rings, UMaterialInterface* Mat = nullptr) -> UStaticMesh*
	{
		TArray<FVector3f> Pos;
		TArray<FIntVector> Tris;
		for (int32 r = 0; r <= Rings; ++r)
		{
			const float Z = FMath::Lerp(ZMin, ZMax, static_cast<float>(r) / static_cast<float>(Rings));
			for (int32 s = 0; s < Segs; ++s)
			{
				const float Ang = (2.0f * PI * static_cast<float>(s)) / static_cast<float>(Segs);
				Pos.Add(FVector3f(FMath::Cos(Ang) * RadiusCm, FMath::Sin(Ang) * RadiusCm, Z));
			}
		}
		for (int32 r = 0; r < Rings; ++r)
		{
			for (int32 s = 0; s < Segs; ++s)
			{
				const int32 NextS = (s + 1) % Segs;
				const int32 A = r * Segs + s;
				const int32 B = r * Segs + NextS;
				const int32 C = (r + 1) * Segs + NextS;
				const int32 D = (r + 1) * Segs + s;
				Tris.Add(FIntVector(A, D, C));
				Tris.Add(FIntVector(A, C, B));
			}
		}
		return CreateIndexedStaticMesh(Name, Pos, Tris, Mat);
	};

	// 1. ClassifyComponentLayerRank: interior facial anatomy (Rank 0), exact tokenization (Template/Desktop), and garment tokens (Bodice/Gown)
	{
		TStrongObjectPtr<AActor> RankOuter(NewObject<AActor>(
			GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), AActor::StaticClass(), TEXT("ADO_Test_RankOuter")), RF_Transient));
		auto CheckRank = [&RankOuter](const TCHAR* CompName) -> int32
		{
			UStaticMeshComponent* Tmp = NewObject<UStaticMeshComponent>(RankOuter.Get(), FName(CompName), RF_Transient);
			return ADO_NS::ClassifyComponentLayerRank(Tmp);
		};
		TestEqual(TEXT("Eyes -> Rank 0"), CheckRank(TEXT("Eyes")), 0);
		TestEqual(TEXT("Teeth -> Rank 0"), CheckRank(TEXT("Teeth")), 0);
		TestEqual(TEXT("Tongue -> Rank 0"), CheckRank(TEXT("Tongue")), 0);
		TestEqual(TEXT("Eyelashes -> Rank 0"), CheckRank(TEXT("Eyelashes")), 0);
		TestEqual(TEXT("TemplateMesh does not false-match plate (falls back to Rank 0)"), CheckRank(TEXT("TemplateMesh")), 0);
		TestEqual(TEXT("DesktopProp does not false-match top (falls back to Rank 0)"), CheckRank(TEXT("DesktopProp")), 0);
		TestEqual(TEXT("KneeCap does not false-match cap (falls back to Rank 0)"), CheckRank(TEXT("KneeCap")), 0);
		TestEqual(TEXT("EndCap does not false-match cap (falls back to Rank 0)"), CheckRank(TEXT("EndCap")), 0);
		TestEqual(TEXT("Breastplate -> Rank 3 armor"), CheckRank(TEXT("Breastplate")), 3);
		TestEqual(TEXT("Underwear -> Rank 1"), CheckRank(TEXT("Underwear")), 1);
		TestEqual(TEXT("Bodice -> Rank 2"), CheckRank(TEXT("Bodice")), 2);
		TestEqual(TEXT("Gown -> Rank 2"), CheckRank(TEXT("Gown")), 2);
	}

	// 2. TopologyAudit: true regular valence-6 hexagonal needle spike (all apex lateral dihedrals < 60 deg!) MUST be caught,
	//    single-walled meshes MUST report DoubleWallInnerVertCount == 0 & EstimatedWallThicknessCm == 0,
	//    and neither flat graded-density panels nor concave inward pits may false-flag radial cone spikes.
	{
		auto BuildHexPatch = [&](const FString& Name, float CenterZ) -> UStaticMesh*
		{
			// 3-ring triangular hex lattice (radius 1, 2, 3 cm; exact 60 deg sectors so every apex lateral dihedral < 60 deg!)
			TArray<FVector3f> Pos;
			TArray<FIntVector> Tris;
			Pos.Add(FVector3f(0.0f, 0.0f, CenterZ)); // idx 0 = center apex
			const int32 Rings = 3;
			// Simple concentric 6-sector fan rings (6 vertices per ring at exact 60-deg increments, r = 1, 2, 3 cm)
			for (int32 r = 1; r <= Rings; ++r)
			{
				const float Rad = static_cast<float>(r);
				for (int32 k = 0; k < 6; ++k)
				{
					const float Ang = (2.0f * PI * static_cast<float>(k)) / 6.0f;
					Pos.Add(FVector3f(FMath::Cos(Ang) * Rad, FMath::Sin(Ang) * Rad, 0.0f));
				}
			}
			// Inner fan around apex (idx 0 -> ring 1 indices 1..6), CW winding in LH so Cross(P2-P0, P1-P0) = +Z
			for (int32 k = 0; k < 6; ++k)
			{
				const int32 A = 1 + k;
				const int32 B = 1 + ((k + 1) % 6);
				Tris.Add(FIntVector(0, B, A));
			}
			// Outer rings (r=1..2 -> r+1)
			for (int32 r = 1; r < Rings; ++r)
			{
				const int32 Base0 = 1 + (r - 1) * 6;
				const int32 Base1 = 1 + r * 6;
				for (int32 k = 0; k < 6; ++k)
				{
					const int32 kn = (k + 1) % 6;
					const int32 A0 = Base0 + k, B0 = Base0 + kn;
					const int32 A1 = Base1 + k, B1 = Base1 + kn;
					Tris.Add(FIntVector(A0, B0, B1));
					Tris.Add(FIntVector(A0, B1, A1));
				}
			}
			return CreateIndexedStaticMesh(Name, Pos, Tris);
		};

		// Outward regular valence-6 needle (+4.5 cm along +Z): apex lateral dihedrals are ~59 deg (< 70 deg),
		// proving bRadialConeSpike catches true valence-6+ needles!
		TStrongObjectPtr<UStaticMesh> Valence6SpikeSM(BuildHexPatch(TEXT("ADO_BugHunt_Valence6Spike"), 4.5f));
		const FADOMeshTopologyAuditReport SpikeAudit = Sub->AuditMeshOrGarmentTopology(Valence6SpikeSM.Get());
		TestTrue(TEXT("Valence-6 spike mesh audit succeeds"), SpikeAudit.bSuccess);
		TestTrue(FString::Printf(TEXT("Valence-6 radial needle spike caught even when apex dihedrals < 60 deg (%s)"), *SpikeAudit.SummaryLog),
			SpikeAudit.IsolatedSpikeVertCount >= 1);
		TestFalse(TEXT("Single-walled spike mesh is not double-walled"), SpikeAudit.bIsDoubleWalledMesh);
		TestEqual(TEXT("Single-walled mesh reports DoubleWallInnerVertCount == 0"), SpikeAudit.DoubleWallInnerVertCount, 0);
		TestEqual(TEXT("Single-walled mesh reports EstimatedWallThicknessCm == 0"), SpikeAudit.EstimatedWallThicknessCm, 0.0f);

		// Flat graded-density coplanar panel (0 deg dihedral, transitioning 1 cm -> 12 cm quads): MUST NOT false-flag TOPO_ISOLATED_SPIKES!
		{
			TArray<FVector3f> FlatPos;
			TArray<FIntVector> FlatTris;
			const float YCoords[6] = { -3.0f, -2.0f, -1.0f, 0.0f, 12.0f, 24.0f };
			const float XCoords[5] = { -2.0f, -1.0f, 0.0f, 1.0f, 2.0f };
			for (int32 iy = 0; iy < 6; ++iy)
			{
				for (int32 ix = 0; ix < 5; ++ix)
				{
					FlatPos.Add(FVector3f(XCoords[ix], YCoords[iy], 0.0f));
				}
			}
			for (int32 iy = 0; iy < 5; ++iy)
			{
				for (int32 ix = 0; ix < 4; ++ix)
				{
					const int32 V00 = iy * 5 + ix;
					const int32 V10 = V00 + 1;
					const int32 V01 = V00 + 5;
					const int32 V11 = V01 + 1;
					FlatTris.Add(FIntVector(V00, V11, V10));
					FlatTris.Add(FIntVector(V00, V01, V11));
				}
			}
			TStrongObjectPtr<UStaticMesh> FlatGradedSM(CreateIndexedStaticMesh(TEXT("ADO_BugHunt_FlatGraded"), FlatPos, FlatTris));
			const FADOMeshTopologyAuditReport FlatAudit = Sub->AuditMeshOrGarmentTopology(FlatGradedSM.Get());
			TestTrue(TEXT("Flat graded-density panel audit succeeds"), FlatAudit.bSuccess);
			TestEqual(FString::Printf(TEXT("Flat graded-density panel has 0 false spikes (%s)"), *FlatAudit.SummaryLog),
				FlatAudit.IsolatedSpikeVertCount, 0);
		}

		// Concave inward regular valence-6 dimple/pit (-4.5 cm along -Z, opposite to +Z outward normals, apex dihedrals ~59 deg < 70 deg):
		// MUST NOT false-flag outward radial cone spike!
		{
			TStrongObjectPtr<UStaticMesh> ConcavePitSM(BuildHexPatch(TEXT("ADO_BugHunt_ConcavePit"), -4.5f));
			const FADOMeshTopologyAuditReport PitAudit = Sub->AuditMeshOrGarmentTopology(ConcavePitSM.Get());
			TestTrue(TEXT("Concave pit mesh audit succeeds"), PitAudit.bSuccess);
			TestEqual(FString::Printf(TEXT("Concave inward pit has 0 false outward radial spikes (%s)"), *PitAudit.SummaryLog),
				PitAudit.IsolatedSpikeVertCount, 0);
		}
	}

	// 3. MultiComponent: translucent outer garment fallback catches real poke-through,
	//    disjoint cross-rank AABB component does NOT fabricate cross-rank defects,
	//    and open-front back-wall garment does NOT false-flag back-wall poke-through.
	{
		FPreviewScene::ConstructionValues CV;
		CV.SetTransactional(false);
		CV.SetCreatePhysicsScene(false);
		FPreviewScene Scene(CV);
		UWorld* World = Scene.GetWorld();
		TestNotNull(TEXT("PreviewScene World valid"), World);
		if (!World) return false;

		// Opaque gray material & translucent sheer material
		TStrongObjectPtr<UMaterial> OpaqueMat(NewObject<UMaterial>(
			GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_Test_OpaqueMat")), RF_Transient));
		{
			UMaterialExpressionConstant3Vector* C = NewObject<UMaterialExpressionConstant3Vector>(OpaqueMat.Get());
			C->Constant = FLinearColor(0.55f, 0.45f, 0.40f, 1.0f);
			OpaqueMat->GetExpressionCollection().AddExpression(C);
			OpaqueMat->GetEditorOnlyData()->BaseColor.Connect(0, C);
			OpaqueMat->PostEditChange();
		}
		TStrongObjectPtr<UMaterial> SheerMat(NewObject<UMaterial>(
			GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_Test_SheerMat")), RF_Transient));
		{
			SheerMat->BlendMode = BLEND_Translucent;
			UMaterialExpressionConstant3Vector* C = NewObject<UMaterialExpressionConstant3Vector>(SheerMat.Get());
			C->Constant = FLinearColor(0.75f, 0.78f, 0.85f, 1.0f);
			UMaterialExpressionConstant* Op = NewObject<UMaterialExpressionConstant>(SheerMat.Get());
			Op->R = 0.35f;
			SheerMat->GetExpressionCollection().AddExpression(C);
			SheerMat->GetExpressionCollection().AddExpression(Op);
			SheerMat->GetEditorOnlyData()->BaseColor.Connect(0, C);
			SheerMat->GetEditorOnlyData()->Opacity.Connect(0, Op);
			SheerMat->PostEditChange();
		}

		// Translucent garment (radius 14.4 cm) poking inside Body cylinder (radius 15.0 cm) by 6 mm -> must detect poke!
		TStrongObjectPtr<UStaticMesh> BodyCyl(BuildCylinderMesh(TEXT("ADO_BugHunt_BodyCyl"), 15.0f, 0.0f, 130.0f, 24, 10, OpaqueMat.Get()));
		TStrongObjectPtr<UStaticMesh> SheerPokeCyl(BuildCylinderMesh(TEXT("ADO_BugHunt_SheerPokeCyl"), 14.4f, 55.0f, 115.0f, 24, 8, SheerMat.Get()));

		AActor* SheerActor = World->SpawnActor<AActor>();
		UStaticMeshComponent* BodyComp = NewObject<UStaticMeshComponent>(SheerActor, TEXT("Body"));
		BodyComp->SetStaticMesh(BodyCyl.Get());
		SheerActor->SetRootComponent(BodyComp);
		BodyComp->RegisterComponent();

		UStaticMeshComponent* SheerComp = NewObject<UStaticMeshComponent>(SheerActor, TEXT("TunicSheer"));
		SheerComp->SetStaticMesh(SheerPokeCyl.Get());
		SheerComp->SetupAttachment(BodyComp);
		SheerComp->RegisterComponent();

		World->SendAllEndOfFrameUpdates();
		FlushRenderingCommands();

		const FADOActorMultiComponentReport SheerRep = Sub->RunActorMultiComponentDataOptics(
			SheerActor, 128, /*bIncludeFourCanonicalViews=*/false, TEXT(""), 14.0f, 22.0f);
		int32 SheerOverlapPx = 0;
		for (const FADOLayerPairMetric& PM : SheerRep.LayerPairMetrics) SheerOverlapPx += PM.OverlappingPixelCount;
		TestTrue(FString::Printf(TEXT("Translucent TunicSheer evaluated via GPU-deformed fallback (%s)"), *SheerRep.SummaryLog),
			SheerOverlapPx > 0 && SheerRep.TotalPokeThroughPixels > 0);

		// Open-front back-wall garment behind Body (only back hemisphere of cylinder, outward normals facing -Y away from +Y Front camera):
		// must NOT false-flag back-wall poke-through!
		{
			TArray<FVector3f> BackPos;
			TArray<FIntVector> BackTris;
			const int32 Segs = 12;
			const int32 Rings = 8;
			for (int32 r = 0; r <= Rings; ++r)
			{
				const float Z = FMath::Lerp(55.0f, 115.0f, static_cast<float>(r) / static_cast<float>(Rings));
				for (int32 s = 0; s <= Segs; ++s)
				{
					// Angles in [PI, 2*PI] => Y <= 0 (back wall behind Body when viewed from +Y)
					const float Ang = FMath::Lerp(PI, 2.0f * PI, static_cast<float>(s) / static_cast<float>(Segs));
					BackPos.Add(FVector3f(FMath::Cos(Ang) * 15.8f, FMath::Sin(Ang) * 15.8f, Z));
				}
			}
			for (int32 r = 0; r < Rings; ++r)
			{
				for (int32 s = 0; s < Segs; ++s)
				{
					const int32 A = r * (Segs + 1) + s;
					const int32 B = A + 1;
					const int32 C = (r + 1) * (Segs + 1) + s + 1;
					const int32 D = (r + 1) * (Segs + 1) + s;
					BackTris.Add(FIntVector(A, D, C));
					BackTris.Add(FIntVector(A, C, B));
				}
			}
			TStrongObjectPtr<UMaterial> TwoSidedMat(NewObject<UMaterial>(
				GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_Test_TwoSidedMat")), RF_Transient));
			{
				TwoSidedMat->TwoSided = true;
				UMaterialExpressionConstant3Vector* C = NewObject<UMaterialExpressionConstant3Vector>(TwoSidedMat.Get());
				C->Constant = FLinearColor(0.45f, 0.55f, 0.70f, 1.0f);
				TwoSidedMat->GetExpressionCollection().AddExpression(C);
				TwoSidedMat->GetEditorOnlyData()->BaseColor.Connect(0, C);
				TwoSidedMat->PostEditChange();
			}
			TStrongObjectPtr<UStaticMesh> BackWallTunic(CreateIndexedStaticMesh(TEXT("ADO_BugHunt_BackWallTunic"), BackPos, BackTris, TwoSidedMat.Get()));
			AActor* BackWallActor = World->SpawnActor<AActor>();
			BackWallActor->SetActorLocation(FVector(250.0, 0.0, 0.0));
			UStaticMeshComponent* BWBody = NewObject<UStaticMeshComponent>(BackWallActor, TEXT("Body"));
			BWBody->SetStaticMesh(BodyCyl.Get());
			BackWallActor->SetRootComponent(BWBody);
			BWBody->RegisterComponent();
			UStaticMeshComponent* BWTunic = NewObject<UStaticMeshComponent>(BackWallActor, TEXT("TunicOpenFront"));
			BWTunic->SetStaticMesh(BackWallTunic.Get());
			BWTunic->SetupAttachment(BWBody);
			BWTunic->RegisterComponent();

			World->SendAllEndOfFrameUpdates();
			FlushRenderingCommands();

			const FADOActorMultiComponentReport BWRep = Sub->RunActorMultiComponentDataOptics(
				BackWallActor, 128, /*bIncludeFourCanonicalViews=*/false, TEXT(""), 25.0f, 22.0f);
			TestEqual(FString::Printf(TEXT("Open-front back-wall garment behind Body triggers 0 false poke-through pixels (%s)"), *BWRep.SummaryLog),
				BWRep.TotalPokeThroughPixels, 0);
		}

		// Disjoint cross-rank prop 90 cm away from Body: clean garment (radius 15.6 cm outside 15.0 cm Body) + far ArmorProp (Rank 3)
		TStrongObjectPtr<UStaticMesh> CleanTunicCyl(BuildCylinderMesh(TEXT("ADO_BugHunt_CleanTunicCyl"), 15.6f, 55.0f, 115.0f, 24, 8, OpaqueMat.Get()));
		TStrongObjectPtr<UStaticMesh> FarArmorCyl(BuildCylinderMesh(TEXT("ADO_BugHunt_FarArmorCyl"), 5.0f, 60.0f, 90.0f, 12, 4, OpaqueMat.Get()));

		AActor* DisjointActor = World->SpawnActor<AActor>();
		DisjointActor->SetActorLocation(FVector(500.0, 0.0, 0.0));
		UStaticMeshComponent* DBody = NewObject<UStaticMeshComponent>(DisjointActor, TEXT("Body"));
		DBody->SetStaticMesh(BodyCyl.Get());
		DisjointActor->SetRootComponent(DBody);
		DBody->RegisterComponent();

		UStaticMeshComponent* DTunic = NewObject<UStaticMeshComponent>(DisjointActor, TEXT("TunicOuter"));
		DTunic->SetStaticMesh(CleanTunicCyl.Get());
		DTunic->SetupAttachment(DBody);
		DTunic->RegisterComponent();

		UStaticMeshComponent* DFarArmor = NewObject<UStaticMeshComponent>(DisjointActor, TEXT("ArmorShield"));
		DFarArmor->SetStaticMesh(FarArmorCyl.Get());
		DFarArmor->SetupAttachment(DBody);
		DFarArmor->SetRelativeLocation(FVector(90.0, 0.0, 0.0));
		DFarArmor->RegisterComponent();

		World->SendAllEndOfFrameUpdates();
		FlushRenderingCommands();

		const FADOActorMultiComponentReport DisjointRep = Sub->RunActorMultiComponentDataOptics(
			DisjointActor, 128, /*bIncludeFourCanonicalViews=*/false, TEXT(""), 14.0f, 22.0f);
		TestEqual(FString::Printf(TEXT("Disjoint ArmorShield causes 0 false poke-through pixels (%s)"), *DisjointRep.SummaryLog),
			DisjointRep.TotalPokeThroughPixels, 0);
		TestEqual(FString::Printf(TEXT("Clean Tunic + disjoint far ArmorShield causes 0 false hover pixels (%s)"), *DisjointRep.SummaryLog),
			DisjointRep.TotalHoveringFloatingPixels, 0);

		// Floating ArmorPanel separated 4.5 cm AABB gap (> 3 cm, front-surface gap 9.5 cm <= SafeMaxSearchCm=14 cm) in front of Body: MUST be measured and catch hover!
		{
			TStrongObjectPtr<UStaticMesh> HoverPanelCyl(BuildCylinderMesh(TEXT("ADO_BugHunt_HoverPanel"), 2.5f, 70.0f, 100.0f, 16, 4, OpaqueMat.Get()));
			AActor* HoverActor = World->SpawnActor<AActor>();
			HoverActor->SetActorLocation(FVector(750.0, 0.0, 0.0));
			UStaticMeshComponent* HBody = NewObject<UStaticMeshComponent>(HoverActor, TEXT("Body"));
			HBody->SetStaticMesh(BodyCyl.Get());
			HoverActor->SetRootComponent(HBody);
			HBody->RegisterComponent();

			UStaticMeshComponent* HArmor = NewObject<UStaticMeshComponent>(HoverActor, TEXT("ArmorPanel"));
			HArmor->SetStaticMesh(HoverPanelCyl.Get());
			HArmor->SetupAttachment(HBody);
			// Body front surface at Y=+15 cm; ArmorPanel spans Y=[19.5, 24.5] cm (4.5 cm AABB gap > 3 cm; 9.5 cm surface gap <= 14 cm)
			HArmor->SetRelativeLocation(FVector(0.0, 22.0, 0.0));
			HArmor->RegisterComponent();

			World->SendAllEndOfFrameUpdates();
			FlushRenderingCommands();

			const FADOActorMultiComponentReport HoverRep = Sub->RunActorMultiComponentDataOptics(
				HoverActor, 128, /*bIncludeFourCanonicalViews=*/false, TEXT(""), 14.0f, 22.0f);
			TestTrue(FString::Printf(TEXT("Floating ArmorPanel (4.5 cm AABB / 9.5 cm surface gap) is caught by cross-rank hover check (%s)"), *HoverRep.SummaryLog),
				HoverRep.TotalHoveringFloatingPixels > 0);
		}

		// Separated same-rank siblings (LeftBoot & RightBoot, Rank 2, 12 cm apart < SafeMaxSearchCm=25 cm):
		// MUST NOT be paired as concentric layers in Side view!
		{
			TStrongObjectPtr<UStaticMesh> BootCyl(BuildCylinderMesh(TEXT("ADO_BugHunt_BootCyl"), 4.0f, 0.0f, 25.0f, 12, 4, OpaqueMat.Get()));
			AActor* BootsActor = World->SpawnActor<AActor>();
			BootsActor->SetActorLocation(FVector(875.0, 0.0, 0.0));
			UStaticMeshComponent* LBoot = NewObject<UStaticMeshComponent>(BootsActor, TEXT("LeftBoot"));
			LBoot->SetStaticMesh(BootCyl.Get());
			BootsActor->SetRootComponent(LBoot);
			LBoot->RegisterComponent();

			UStaticMeshComponent* RBoot = NewObject<UStaticMeshComponent>(BootsActor, TEXT("RightBoot"));
			RBoot->SetStaticMesh(BootCyl.Get());
			RBoot->SetupAttachment(LBoot);
			RBoot->SetRelativeLocation(FVector(16.0, 0.0, 0.0)); // 8 cm AABB gap (> 3 cm same-rank margin, < 25 cm cross-rank search)
			RBoot->RegisterComponent();

			World->SendAllEndOfFrameUpdates();
			FlushRenderingCommands();

			const FADOActorMultiComponentReport BootsRep = Sub->RunActorMultiComponentDataOptics(
				BootsActor, 128, /*bIncludeFourCanonicalViews=*/true, TEXT(""), 25.0f, 22.0f);
			TestEqual(FString::Printf(TEXT("Separated same-rank LeftBoot/RightBoot produce 0 false hover pixels across all 8 views (%s)"), *BootsRep.SummaryLog),
				BootsRep.TotalHoveringFloatingPixels, 0);
			TestEqual(FString::Printf(TEXT("Separated same-rank LeftBoot/RightBoot produce 0 false poke pixels across all 8 views (%s)"), *BootsRep.SummaryLog),
				BootsRep.TotalPokeThroughPixels, 0);
		}

		// 4. GarmentFit multi-layer support: headless Body (0..130 cm) + Face (130..155 cm) + fitted Tunic (60..124 cm, 4 mm clearance)
		TStrongObjectPtr<UStaticMesh> FaceCyl(BuildCylinderMesh(TEXT("ADO_BugHunt_FaceCyl"), 9.5f, 130.0f, 155.0f, 18, 6, OpaqueMat.Get()));
		AActor* MultiLayerActor = World->SpawnActor<AActor>();
		MultiLayerActor->SetActorLocation(FVector(1000.0, 0.0, 0.0));
		UStaticMeshComponent* MLBody = NewObject<UStaticMeshComponent>(MultiLayerActor, TEXT("Body"));
		MLBody->SetStaticMesh(BodyCyl.Get());
		MultiLayerActor->SetRootComponent(MLBody);
		MLBody->RegisterComponent();

		UStaticMeshComponent* MLFace = NewObject<UStaticMeshComponent>(MultiLayerActor, TEXT("Face"));
		MLFace->SetStaticMesh(FaceCyl.Get());
		MLFace->SetupAttachment(MLBody);
		MLFace->RegisterComponent();

		UStaticMeshComponent* MLTunic = NewObject<UStaticMeshComponent>(MultiLayerActor, TEXT("Tunic"));
		MLTunic->SetStaticMesh(CleanTunicCyl.Get());
		MLTunic->SetupAttachment(MLBody);
		MLTunic->RegisterComponent();

		World->SendAllEndOfFrameUpdates();
		FlushRenderingCommands();

		TArray<UPrimitiveComponent*> ExtraSupports = { MLFace };
		const FADOGarmentFitReport MLRep = Sub->RunMultiLayerGarmentFitDataOptics(
			MLBody, MLTunic, ExtraSupports, TEXT(""), 128, TEXT("tunic"), -1.0f);
		TestTrue(FString::Printf(TEXT("Headless Body + Face multi-layer Tunic passes GarmentFit (%s)"), *MLRep.SummaryLog),
			MLRep.bPassed);
		TestEqual(TEXT("Multi-layer fitted Tunic has 0 poke-through vertices"), MLRep.TotalPokeThroughVertexCount, 0);

		// 5. ClothSettle: bDisableClothSimulation == true MUST fail closed with FROZEN_RIGID_CLOTH_SIM & SimulatedSubsteps == 0
		const TArray<ADOPoseTestHelpers::FBoneDef> ClothBones = {
			{ TEXT("root"), INDEX_NONE, FTransform::Identity },
			{ TEXT("pelvis"), 0, FTransform(FVector(0.0, 0.0, 80.0)) }
		};
		TStrongObjectPtr<USkeletalMesh> ClothSkelMesh(ADOPoseTestHelpers::BuildSkeletonOnlyMesh(TEXT("ADO_BugHunt_DisabledCloth"), ClothBones));
		AActor* ClothActor = World->SpawnActor<AActor>();
		ClothActor->SetActorLocation(FVector(1500.0, 0.0, 0.0));
		UStaticMeshComponent* ClothBody = NewObject<UStaticMeshComponent>(ClothActor, TEXT("Body"));
		ClothBody->SetStaticMesh(BodyCyl.Get());
		ClothActor->SetRootComponent(ClothBody);
		ClothBody->RegisterComponent();

		USkeletalMeshComponent* DisabledClothComp = NewObject<USkeletalMeshComponent>(ClothActor, TEXT("DisabledCloth"));
		DisabledClothComp->SetSkeletalMesh(ClothSkelMesh.Get());
		DisabledClothComp->bDisableClothSimulation = true;
		DisabledClothComp->SetupAttachment(ClothBody);
		DisabledClothComp->RegisterComponent();
		DisabledClothComp->InitAnim(true);
		DisabledClothComp->RefreshBoneTransforms();

		const FADOClothSettleDeltaReport FrozenRep = Sub->RunClothSettleDeltaOptics(
			ClothBody, DisabledClothComp, 10, 1.0f / 60.0f, 8.0f, 2.0f);
		TestFalse(FString::Printf(TEXT("bDisableClothSimulation=true fails closed (%s)"), *FrozenRep.SummaryLog), FrozenRep.bPassed);
		TestEqual(TEXT("bDisableClothSimulation=true reports SimulatedSubsteps == 0"), FrozenRep.SimulatedSubsteps, 0);
		TestEqual(TEXT("bDisableClothSimulation=true reports FROZEN_RIGID_CLOTH_SIM"),
			FrozenRep.FailureCode, FString(TEXT("FROZEN_RIGID_CLOTH_SIM")));

		// 6. ContourSymmetry: smooth wide central sternum ridge (+14 mm at X=0) MUST yield negative CentralValleyDepthMm < -2 mm
		//    and flag bCentralRidgeAnomaly == true (previously masked by scanning LeftPeak/RightPeak right up to BandMidX +/- 1).
		{
			const int32 GridX = 24;
			const int32 GridZ = 24;
			TArray<FVector3f> RidgePos;
			TArray<FIntVector> RidgeTris;
			// Torso slab facing +Y (forward), width X in [-18, +18], height Z in [0, 160]
			for (int32 iz = 0; iz <= GridZ; ++iz)
			{
				const float Z = (160.0f * static_cast<float>(iz)) / static_cast<float>(GridZ);
				for (int32 ix = 0; ix <= GridX; ++ix)
				{
					const float X = FMath::Lerp(-18.0f, 18.0f, static_cast<float>(ix) / static_cast<float>(GridX));
					// Smooth wide central sternum ridge at chest height (Z ~ 115 cm = 72% of 160 cm): +1.6 cm (+16 mm) at X=0
					const float Gx = FMath::Exp(-(X * X) / (2.0f * 6.0f * 6.0f));
					const float Gz = FMath::Exp(-FMath::Square(Z - 115.2f) / (2.0f * 14.0f * 14.0f));
					const float Y = 10.0f + 1.6f * Gx * Gz;
					RidgePos.Add(FVector3f(X, Y, Z));
				}
			}
			for (int32 iz = 0; iz < GridZ; ++iz)
			{
				for (int32 ix = 0; ix < GridX; ++ix)
				{
					const int32 V00 = iz * (GridX + 1) + ix;
					const int32 V10 = V00 + 1;
					const int32 V01 = V00 + (GridX + 1);
					const int32 V11 = V01 + 1;
					RidgeTris.Add(FIntVector(V00, V10, V11));
					RidgeTris.Add(FIntVector(V00, V11, V01));
				}
			}
			TStrongObjectPtr<UStaticMesh> RidgeSM(CreateIndexedStaticMesh(TEXT("ADO_BugHunt_CentralRidge"), RidgePos, RidgeTris, OpaqueMat.Get()));
			AActor* RidgeActor = World->SpawnActor<AActor>();
			RidgeActor->SetActorLocation(FVector(2000.0, 0.0, 0.0));
			UStaticMeshComponent* RidgeComp = NewObject<UStaticMeshComponent>(RidgeActor, TEXT("ChestRidge"));
			RidgeComp->SetStaticMesh(RidgeSM.Get());
			RidgeActor->SetRootComponent(RidgeComp);
			RidgeComp->RegisterComponent();

			World->SendAllEndOfFrameUpdates();
			FlushRenderingCommands();

			const FADOContourAndSymmetryReport RidgeRep = Sub->RunContourAndSymmetryDataOptics(RidgeActor, 256);
			bool bFoundChestBand = false;
			bool bCaughtCentralRidge = false;
			float ChestValleyMm = 999.0f;
			for (const FADOContourCrossSectionBand& Band : RidgeRep.CrossSectionBands)
			{
				if (Band.BandName == FName(TEXT("ChestBust_72Pct")))
				{
					bFoundChestBand = true;
					bCaughtCentralRidge = Band.bCentralRidgeAnomaly;
					ChestValleyMm = Band.CentralValleyDepthMm;
				}
			}
			TestTrue(TEXT("ContourSymmetry evaluated ChestBust_72Pct band"), bFoundChestBand);
			TestTrue(FString::Printf(TEXT("Wide central sternum ridge yields CentralValleyDepthMm < -2 mm (actual=%.2f mm)"), ChestValleyMm),
				ChestValleyMm < -2.0f);
			TestTrue(FString::Printf(TEXT("Wide central sternum ridge flags bCentralRidgeAnomaly (%s)"), *RidgeRep.SummaryLog),
				bCaughtCentralRidge);

			// Smooth circular cylinder (R=16 cm) MUST NOT false-flag bCentralRidgeAnomaly under the ellipse-invariant ratio!
			TStrongObjectPtr<UStaticMesh> SmoothCyl(BuildCylinderMesh(TEXT("ADO_BugHunt_SmoothCyl"), 16.0f, 0.0f, 160.0f, 32, 16, OpaqueMat.Get()));
			AActor* SmoothActor = World->SpawnActor<AActor>();
			SmoothActor->SetActorLocation(FVector(2500.0, 0.0, 0.0));
			UStaticMeshComponent* SmoothComp = NewObject<UStaticMeshComponent>(SmoothActor, TEXT("SmoothTorso"));
			SmoothComp->SetStaticMesh(SmoothCyl.Get());
			SmoothActor->SetRootComponent(SmoothComp);
			SmoothComp->RegisterComponent();
			World->SendAllEndOfFrameUpdates();
			FlushRenderingCommands();

			const FADOContourAndSymmetryReport SmoothRep = Sub->RunContourAndSymmetryDataOptics(SmoothActor, 256);
			bool bSmoothFalseRidge = false;
			for (const FADOContourCrossSectionBand& Band : SmoothRep.CrossSectionBands)
			{
				if (Band.BandName == FName(TEXT("ChestBust_72Pct")) && Band.bCentralRidgeAnomaly)
				{
					bSmoothFalseRidge = true;
				}
			}
			TestFalse(FString::Printf(TEXT("Smooth circular cylinder does NOT false-flag bCentralRidgeAnomaly (%s)"), *SmoothRep.SummaryLog),
				bSmoothFalseRidge);
		}
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOStarshipTroopersPdVendoredLensesTest,
	"AgentDataOptics.Core.StarshipTroopersPdVendoredLenses",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOStarshipTroopersPdVendoredLensesTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("AgentDataOpticsSubsystem available"), Sub);
	if (!Sub) return false;

	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("Preview world valid"), World);
	if (!World) return false;

	// 1. SeamDiff: AccumulateAreaWeightedNormals zero-authored-normal winding MUST produce outward (+Y) normals,
	//    NOT 180-deg inverted (-Y) normals (UE 5.9 front-face winding is (P2 - P0) x (P1 - P0)).
	{
		auto BuildOpenQuadSkelMesh = [](const FString& Name, float ZMin, float ZMax) -> USkeletalMesh*
		{
			USkeleton* Skel = NewObject<USkeleton>(GetTransientPackage(),
				MakeUniqueObjectName(GetTransientPackage(), USkeleton::StaticClass(), FName(*(Name + TEXT("_Skel")))), RF_Transient);
			{
				FReferenceSkeletonModifier Mod(Skel);
				Mod.Add(FMeshBoneInfo(TEXT("root"), TEXT("root"), INDEX_NONE), FTransform::Identity);
			}
			USkeletalMesh* Mesh = NewObject<USkeletalMesh>(GetTransientPackage(),
				MakeUniqueObjectName(GetTransientPackage(), USkeletalMesh::StaticClass(), FName(*Name)), RF_Transient);
			Mesh->SetSkeleton(Skel);
			Mesh->GetRefSkeleton() = Skel->GetReferenceSkeleton();
			Mesh->CalculateInvRefMatrices();
			Mesh->GetMaterials().Add(FSkeletalMaterial(UMaterial::GetDefaultMaterial(MD_Surface), true, false, TEXT("Skin"), TEXT("Skin")));

			FSkeletalMeshLODInfo& LodInfo = Mesh->AddLODInfo();
			LodInfo.BuildSettings.bRecomputeNormals = true;
			LodInfo.BuildSettings.bRecomputeTangents = true;
			if (FSkeletalMeshModel* ImportedModel = Mesh->GetImportedModel())
			{
				ImportedModel->LODModels.Add(new FSkeletalMeshLODModel());
			}

			FMeshDescription MD;
			FSkeletalMeshAttributes Attrs(MD);
			Attrs.Register();
			{
				const FBoneID BID = Attrs.CreateBone();
				Attrs.GetBoneNames()[BID] = TEXT("root");
				Attrs.GetBoneParentIndices()[BID] = INDEX_NONE;
				Attrs.GetBonePoses()[BID] = FTransform::Identity;
			}
			const FPolygonGroupID PG = MD.CreatePolygonGroup();
			Attrs.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("Skin");
			TVertexAttributesRef<FVector3f> VPos = MD.GetVertexPositions();
			FSkinWeightsVertexAttributesRef VSW = Attrs.GetVertexSkinWeights();
			TVertexInstanceAttributesRef<FVector3f> INorm = Attrs.GetVertexInstanceNormals();
			TVertexInstanceAttributesRef<FVector3f> ITan = Attrs.GetVertexInstanceTangents();
			TVertexInstanceAttributesRef<FVector2f> IUV = Attrs.GetVertexInstanceUVs();
			IUV.SetNumChannels(1);

			const UE::AnimationCore::FBoneWeights RootW = UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(0, 1.0f) });
			const FVertexID V0 = MD.CreateVertex();
			const FVertexID V1 = MD.CreateVertex();
			const FVertexID V2 = MD.CreateVertex();
			const FVertexID V3 = MD.CreateVertex();
			// Quad on Y=0 plane: P0=(-5,0,ZMin), P1=(+5,0,ZMin), P2=(+5,0,ZMax), P3=(-5,0,ZMax)
			// UE front-face normal (P2-P0) x (P1-P0) = (10,0,dZ) x (10,0,0) = (0, +10*dZ, 0) -> +Y!
			VPos[V0] = FVector3f(-5.f, 0.f, ZMin);
			VPos[V1] = FVector3f(5.f, 0.f, ZMin);
			VPos[V2] = FVector3f(5.f, 0.f, ZMax);
			VPos[V3] = FVector3f(-5.f, 0.f, ZMax);
			VSW.Set(V0, RootW); VSW.Set(V1, RootW); VSW.Set(V2, RootW); VSW.Set(V3, RootW);
			auto MkZeroNormInst = [&](FVertexID V, FVector2f UV)
			{
				const FVertexInstanceID I = MD.CreateVertexInstance(V);
				INorm[I] = FVector3f::ZeroVector; // Simulates bRecomputeNormals=true import with zero authored normals!
				ITan[I] = FVector3f(1.f, 0.f, 0.f);
				IUV.Set(I, 0, UV);
				return I;
			};
			MD.CreateTriangle(PG, { MkZeroNormInst(V0, FVector2f(0.f, 0.f)), MkZeroNormInst(V1, FVector2f(1.f, 0.f)), MkZeroNormInst(V2, FVector2f(1.f, 1.f)) });
			MD.CreateTriangle(PG, { MkZeroNormInst(V0, FVector2f(0.f, 0.f)), MkZeroNormInst(V2, FVector2f(1.f, 1.f)), MkZeroNormInst(V3, FVector2f(0.f, 1.f)) });

			Mesh->CreateMeshDescription(0, MoveTemp(MD));
			Mesh->CommitMeshDescription(0);
			Mesh->Build();
			FAssetCompilingManager::Get().FinishAllCompilation();
			return Mesh;
		};

		TStrongObjectPtr<USkeletalMesh> BodyQuad(BuildOpenQuadSkelMesh(TEXT("ADO_ST_ZeroNormBody"), 0.f, 10.f));
		TStrongObjectPtr<USkeletalMesh> FaceQuad(BuildOpenQuadSkelMesh(TEXT("ADO_ST_ZeroNormFace"), 10.f, 20.f));
		AActor* SeamActor = World->SpawnActor<AActor>();
		USkeletalMeshComponent* BodyComp = NewObject<USkeletalMeshComponent>(SeamActor, TEXT("Body"));
		BodyComp->SetSkeletalMesh(BodyQuad.Get());
		SeamActor->SetRootComponent(BodyComp);
		BodyComp->RegisterComponent();
		USkeletalMeshComponent* FaceComp = NewObject<USkeletalMeshComponent>(SeamActor, TEXT("Face"));
		FaceComp->SetSkeletalMesh(FaceQuad.Get());
		FaceComp->SetupAttachment(BodyComp);
		FaceComp->RegisterComponent();

		const FADOModularSeamFixReport FixRep = Sub->AutoFixModularCharacterSeams(
			BodyComp, FaceComp, true, false, false, false, false, 25.0f, 1.0f, false);
		TestTrue(FString::Printf(TEXT("Zero-authored-normal seam weld succeeded (%s)"), *FixRep.SummaryLog), FixRep.bSuccess);
		const FMeshDescription* PostBodyMD = BodyQuad->GetMeshDescription(0);
		TestNotNull(TEXT("Post-weld Body MeshDescription valid"), PostBodyMD);
		if (PostBodyMD)
		{
			FStaticMeshConstAttributes PostAttrs(*PostBodyMD);
			TVertexAttributesConstRef<FVector3f> PAttr = PostBodyMD->GetVertexPositions();
			TVertexInstanceAttributesConstRef<FVector3f> NAttr = PostAttrs.GetVertexInstanceNormals();
			int32 CheckedSeamVerts = 0;
			for (const FVertexID VID : PostBodyMD->Vertices().GetElementIDs())
			{
				if (FMath::IsNearlyEqual(PAttr[VID].Z, 10.0f, 0.1f))
				{
					for (const FVertexInstanceID Inst : PostBodyMD->GetVertexVertexInstanceIDs(VID))
					{
						TestTrue(FString::Printf(TEXT("Welded zero-authored-normal points outward +Y (actual Y=%.3f)"), NAttr[Inst].Y),
							NAttr[Inst].Y > 0.8f);
						++CheckedSeamVerts;
					}
				}
			}
			TestTrue(TEXT("Checked >= 2 welded seam vertices"), CheckedSeamVerts >= 2);
		}
	}

	// 2. SeamDiff: Mirrored UV binormal handedness flip (WorldBinormalSigns) detected as 180 deg tangent divergence!
	{
		auto BuildUvHandedStaticMesh = [](const FString& Name, float ZMin, float ZMax, bool bFlipU) -> UStaticMesh*
		{
			UStaticMesh* SM = NewObject<UStaticMesh>(GetTransientPackage(),
				MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), FName(*Name)), RF_Transient);
			SM->GetStaticMaterials().Add(FStaticMaterial(UMaterial::GetDefaultMaterial(MD_Surface), TEXT("Skin")));
			SM->SetNumSourceModels(1);
			FStaticMeshSourceModel& Src = SM->GetSourceModel(0);
			Src.BuildSettings.bRecomputeNormals = false;
			Src.BuildSettings.bRecomputeTangents = false;
			FMeshDescription* MD = SM->CreateMeshDescription(0);
			FStaticMeshAttributes Attrs(*MD);
			Attrs.Register();
			const FPolygonGroupID PG = MD->CreatePolygonGroup();
			Attrs.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("Skin");
			TVertexAttributesRef<FVector3f> VPos = MD->GetVertexPositions();
			TVertexInstanceAttributesRef<FVector3f> INorm = Attrs.GetVertexInstanceNormals();
			TVertexInstanceAttributesRef<FVector3f> ITan = Attrs.GetVertexInstanceTangents();
			TVertexInstanceAttributesRef<float> IBinSign = Attrs.GetVertexInstanceBinormalSigns();
			TVertexInstanceAttributesRef<FVector2f> IUV = Attrs.GetVertexInstanceUVs();
			IUV.SetNumChannels(1);
			const FVertexID V0 = MD->CreateVertex();
			const FVertexID V1 = MD->CreateVertex();
			const FVertexID V2 = MD->CreateVertex();
			const FVertexID V3 = MD->CreateVertex();
			VPos[V0] = FVector3f(-5.f, 0.f, ZMin);
			VPos[V1] = FVector3f(5.f, 0.f, ZMin);
			VPos[V2] = FVector3f(5.f, 0.f, ZMax);
			VPos[V3] = FVector3f(-5.f, 0.f, ZMax);
			auto MkInst = [&](FVertexID V, float U, float VCoord)
			{
				const FVertexInstanceID I = MD->CreateVertexInstance(V);
				INorm[I] = FVector3f(0.f, 1.f, 0.f);
				ITan[I] = FVector3f(1.f, 0.f, 0.f); // Identical TangentX & Normal, ONLY BinormalSign flips!
				IBinSign[I] = bFlipU ? -1.0f : 1.0f;
				IUV.Set(I, 0, FVector2f(bFlipU ? (1.0f - U) : U, VCoord));
				return I;
			};
			MD->CreateTriangle(PG, { MkInst(V0, 0.f, 0.f), MkInst(V1, 1.f, 0.f), MkInst(V2, 1.f, 1.f) });
			MD->CreateTriangle(PG, { MkInst(V0, 0.f, 0.f), MkInst(V2, 1.f, 1.f), MkInst(V3, 0.f, 1.f) });
			SM->CommitMeshDescription(0);
			SM->Build(true);
			return SM;
		};

		TStrongObjectPtr<UStaticMesh> MeshPos(BuildUvHandedStaticMesh(TEXT("ADO_ST_HandPos"), 0.f, 10.f, false));
		TStrongObjectPtr<UStaticMesh> MeshNeg(BuildUvHandedStaticMesh(TEXT("ADO_ST_HandNeg"), 10.f, 20.f, true));
		AActor* HandActor = World->SpawnActor<AActor>();
		HandActor->SetActorLocation(FVector(500.0, 0.0, 0.0));
		UStaticMeshComponent* CompA = NewObject<UStaticMeshComponent>(HandActor, TEXT("PartA"));
		CompA->SetStaticMesh(MeshPos.Get());
		HandActor->SetRootComponent(CompA);
		CompA->RegisterComponent();
		UStaticMeshComponent* CompB = NewObject<UStaticMeshComponent>(HandActor, TEXT("PartB"));
		CompB->SetStaticMesh(MeshNeg.Get());
		CompB->SetupAttachment(CompA);
		CompB->RegisterComponent();

		const FADOModularSeamDifferentialReport HandRep = Sub->RunModularSeamDifferentialOptics(
			CompA, CompB, 128, TEXT(""), false);
		TestTrue(FString::Printf(TEXT("Opposite binormal handedness reports VramTangentDivergenceP95Deg >= 179 deg (actual=%.1f)"),
			HandRep.VramTangentDivergenceP95Deg), HandRep.VramTangentDivergenceP95Deg >= 179.0f);
	}

	// 3. PoseIntegrity: Unticked bHasValidBoneTransform == false MUST fail SKELETAL_BONE_STRETCH_INVALID_COMPONENT,
	//    NOT false 0.000x SKELETAL_POSE_BONE_COMPRESSION_DETECTED!
	{
		const TArray<ADOPoseTestHelpers::FBoneDef> LimbBones = {
			{ TEXT("root"),       INDEX_NONE, FTransform::Identity },
			{ TEXT("pelvis"),     0, FTransform(FVector(0.0, 0.0, 90.0)) },
			{ TEXT("upperarm_l"), 1, FTransform(FVector(14.0, 0.0, 40.0)) },
			{ TEXT("lowerarm_l"), 2, FTransform(FVector(24.0, 0.0, 0.0)) },
			{ TEXT("hand_l"),     3, FTransform(FVector(22.0, 0.0, 0.0)) }
		};
		TStrongObjectPtr<USkeletalMesh> LimbMesh(ADOPoseTestHelpers::BuildSkeletonOnlyMesh(TEXT("ADO_ST_PoseLimb"), LimbBones));
		AActor* PoseActor = World->SpawnActor<AActor>();
		PoseActor->SetActorLocation(FVector(1000.0, 0.0, 0.0));
		USkeletalMeshComponent* UntickedComp = NewObject<USkeletalMeshComponent>(PoseActor, TEXT("UntickedBody"));
		UntickedComp->bEnableAnimation = false;
		UntickedComp->SetSkeletalMesh(LimbMesh.Get());
		PoseActor->SetRootComponent(UntickedComp);
		UntickedComp->RegisterComponent();

		const FADOSkeletalBoneStretchReport UntickedRep = Sub->AuditSkeletalBoneStretchAndProportions(UntickedComp, 1.05f, 0.95f, 1.0f);
		TestFalse(TEXT("Unticked component fails bone stretch audit"), UntickedRep.bPassed);
		TestEqual(TEXT("Unticked component returns SKELETAL_BONE_STRETCH_INVALID_COMPONENT (not false compression)"),
			UntickedRep.FailureCode, FString(TEXT("SKELETAL_BONE_STRETCH_INVALID_COMPONENT")));

		// Body-only unfinalized actor in AuditUafMetaHumanEditorPose MUST fail UAF_BODY_INVALID_BONE_TRANSFORM_FLAG!
		const FADOUafMetaHumanEditorPoseReport BodyOnlyUaf = Sub->AuditUafMetaHumanEditorPose(PoseActor, 1.5f, 1.5f);
		TestFalse(TEXT("Body-only unfinalized actor fails UAF editor pose audit"), BodyOnlyUaf.bPassed);
		TestTrue(TEXT("Body-only unfinalized actor emits UAF_BODY_INVALID_BONE_TRANSFORM_FLAG"),
			BodyOnlyUaf.FailureCodes.Contains(TEXT("UAF_BODY_INVALID_BONE_TRANSFORM_FLAG")));

		// Now finalize transforms, test unevaluated LOD bone at (0,0,0) -> skipped cleanly!
		struct FTestValidPoseAccessor : public USkinnedMeshComponent
		{
			static TBitArray<>& MutableValid(USkinnedMeshComponent* C)
			{
				return static_cast<FTestValidPoseAccessor*>(C)->GetMutableValidMeshPoseTransforms();
			}
		};
		UntickedComp->bEnableAnimation = true;
		UntickedComp->InitAnim(true);
		UntickedComp->RefreshBoneTransforms();
		{
			TArray<FTransform>& CS = UntickedComp->GetEditableComponentSpaceTransforms();
			CS = UntickedComp->GetComponentSpaceTransforms();
			CS[4] = FTransform::Identity; // Unevaluated hand_l left at (0,0,0)
			UntickedComp->ApplyEditedComponentSpaceTransforms();
			TBitArray<>& ValidMask = FTestValidPoseAccessor::MutableValid(UntickedComp);
			ValidMask.Init(true, CS.Num());
			ValidMask[4] = false; // hand_l excluded at this LOD
		}
		const FADOSkeletalBoneStretchReport LodSkipRep = Sub->AuditSkeletalBoneStretchAndProportions(UntickedComp, 1.05f, 0.95f, 1.0f);
		TestTrue(FString::Printf(TEXT("Unevaluated LOD bone at (0,0,0) is skipped cleanly (%s)"), *LodSkipRep.SummaryLog), LodSkipRep.bPassed);

		// Uniform root-bone scale 1.3x -> PASSES cleanly!
		{
			UntickedComp->InitAnim(true);
			UntickedComp->RefreshBoneTransforms();
			TArray<FTransform>& CS = UntickedComp->GetEditableComponentSpaceTransforms();
			CS = UntickedComp->GetComponentSpaceTransforms();
			for (FTransform& T : CS)
			{
				T.SetLocation(T.GetLocation() * 1.3);
				T.SetScale3D(FVector(1.3, 1.3, 1.3));
			}
			UntickedComp->ApplyEditedComponentSpaceTransforms();
			FTestValidPoseAccessor::MutableValid(UntickedComp).Init(true, CS.Num());
		}
		const FADOSkeletalBoneStretchReport UniformScaleRep = Sub->AuditSkeletalBoneStretchAndProportions(UntickedComp, 1.05f, 0.95f, 1.0f);
		TestTrue(FString::Printf(TEXT("Uniform 1.3x root scale passes bone stretch (%s)"), *UniformScaleRep.SummaryLog), UniformScaleRep.bPassed);

		// Minor stretch on lowerarm_l (1.08x) + major compression on hand_l (0.50x) -> WorstBoneName == hand_l AND FailureCode == COMPRESSION!
		{
			UntickedComp->InitAnim(true);
			UntickedComp->RefreshBoneTransforms();
			TArray<FTransform>& CS = UntickedComp->GetEditableComponentSpaceTransforms();
			CS = UntickedComp->GetComponentSpaceTransforms();
			CS[3].AddToTranslation(FVector(1.92, 0.0, 0.0));     // lowerarm_l 24 -> 25.92 cm (1.08x)
			CS[4].SetLocation(CS[3].GetLocation() + FVector(11.0, 0.0, 0.0)); // hand_l 22 -> 11 cm (0.50x)
			UntickedComp->ApplyEditedComponentSpaceTransforms();
			FTestValidPoseAccessor::MutableValid(UntickedComp).Init(true, CS.Num());
		}
		const FADOSkeletalBoneStretchReport WorstDomRep = Sub->AuditSkeletalBoneStretchAndProportions(UntickedComp, 1.05f, 0.95f, 1.0f);
		TestFalse(TEXT("Mixed stretch+compression fails audit"), WorstDomRep.bPassed);
		TestEqual(TEXT("WorstBoneName is hand_l"), WorstDomRep.WorstBoneName, FString(TEXT("hand_l")));
		TestEqual(TEXT("FailureCode matches dominant compression violation"),
			WorstDomRep.FailureCode, FString(TEXT("SKELETAL_POSE_BONE_COMPRESSION_DETECTED")));
	}

	// 4. PoseIntegrity: Healthy matched ANIMATED MetaHuman (full spine_05 -> neck_01 -> neck_02 -> head chain
	//    with rigid 15-deg rotation on BOTH neck_01 and neck_02) PASSES FaceBodyPoseDrift with 0 mm direct-parent neck shear,
	//    AND NaN in neck_01 on non-FACIAL Face NEVER silently passes UAF audit!
	{
		const TArray<ADOPoseTestHelpers::FBoneDef> MatchedBones = {
			{ TEXT("root"),     INDEX_NONE, FTransform::Identity },
			{ TEXT("pelvis"),   0, FTransform(FVector(0.0, 0.0, 90.0)) },
			{ TEXT("spine_05"), 1, FTransform(FVector(0.0, 0.0, 50.0)) },
			{ TEXT("neck_01"),  2, FTransform(FVector(0.0, 0.0, 10.0)) },
			{ TEXT("neck_02"),  3, FTransform(FVector(0.0, 0.0, 6.0)) },
			{ TEXT("head"),     4, FTransform(FVector(0.0, 0.0, 6.0)) }
		};
		TStrongObjectPtr<USkeletalMesh> BodyMesh(ADOPoseTestHelpers::BuildSkeletonOnlyMesh(TEXT("ADO_ST_AnimBody"), MatchedBones));
		TStrongObjectPtr<USkeletalMesh> FaceMesh(ADOPoseTestHelpers::BuildSkeletonOnlyMesh(TEXT("ADO_ST_AnimFace"), MatchedBones));

		AActor* AnimActor = World->SpawnActor<AActor>();
		AnimActor->SetActorLocation(FVector(1500.0, 0.0, 0.0));
		USkeletalMeshComponent* BodyComp = NewObject<USkeletalMeshComponent>(AnimActor, TEXT("Body"));
		BodyComp->SetSkeletalMesh(BodyMesh.Get());
		AnimActor->SetRootComponent(BodyComp);
		BodyComp->RegisterComponent();
		BodyComp->InitAnim(true);
		BodyComp->RefreshBoneTransforms();

		USkeletalMeshComponent* FaceComp = NewObject<USkeletalMeshComponent>(AnimActor, TEXT("Face"));
		FaceComp->SetSkeletalMesh(FaceMesh.Get());
		FaceComp->SetupAttachment(BodyComp);
		FaceComp->RegisterComponent();
		FaceComp->InitAnim(true);
		FaceComp->RefreshBoneTransforms();

		// Apply identical rigid 15-deg neck_01 + 15-deg neck_02 rotation to both Body and Face (healthy animated turn!)
		const FQuat Neck1Turn(FVector(1.0, 0.0, 0.0), FMath::DegreesToRadians(15.0));
		const FQuat Neck2Turn(FVector(0.0, 1.0, 0.0), FMath::DegreesToRadians(15.0));
		auto ApplyNeckTurn = [&](USkeletalMeshComponent* C)
		{
			TArray<FTransform>& CS = C->GetEditableComponentSpaceTransforms();
			CS = C->GetComponentSpaceTransforms();
			CS[3].SetRotation(Neck1Turn * CS[3].GetRotation());
			CS[4] = FTransform(Neck2Turn, FVector(0.0, 0.0, 6.0)) * CS[3];
			CS[5] = FTransform(FVector(0.0, 0.0, 6.0)) * CS[4];
			C->ApplyEditedComponentSpaceTransforms();
		};
		ApplyNeckTurn(BodyComp);
		ApplyNeckTurn(FaceComp);

		const FADOMetaHumanFaceBodyPoseDriftReport AnimRep = Sub->AuditMetaHumanFaceBodyPoseDrift(BodyComp, FaceComp, 1.0f, 1.0f);
		TestTrue(FString::Printf(TEXT("Healthy matched animated MetaHuman passes FaceBodyPoseDrift (%s)"), *AnimRep.SummaryLog), AnimRep.bPassed);
		TestTrue(FString::Printf(TEXT("Rotation-invariant LiveNeckShearMm <= 0.1 mm (actual=%.3f)"), AnimRep.LiveNeckShearMm),
			AnimRep.LiveNeckShearMm <= 0.1f);

		// Inject NaN into Face neck_01 on non-FACIAL mesh -> AuditUafMetaHumanEditorPose MUST fail with finite 9999.0f (never NaN pass!)
		{
			TArray<FTransform>& FaceCS = FaceComp->GetEditableComponentSpaceTransforms();
			FaceCS = FaceComp->GetComponentSpaceTransforms();
			const double QuietNan = std::numeric_limits<double>::quiet_NaN();
			FaceCS[3].SetLocation(FVector(QuietNan, 0.0, 150.0));
			FaceComp->ApplyEditedComponentSpaceTransforms();
		}
		const FADOUafMetaHumanEditorPoseReport NanUafRep = Sub->AuditUafMetaHumanEditorPose(AnimActor, 1.5f, 1.5f);
		TestFalse(TEXT("NaN in Face neck_01 fails UAF editor pose audit (no FMath::Max(9999, NaN) silent pass)"), NanUafRep.bPassed);
		TestTrue(TEXT("NaN drift reports finite FaceNeutralMaxDriftMm >= 9999.0f"),
			FMath::IsFinite(NanUafRep.FaceNeutralMaxDriftMm) && NanUafRep.FaceNeutralMaxDriftMm >= 9999.0f);
		TestTrue(TEXT("NaN drift emits UAF_METAHUMAN_FACE_EDITOR_POSE_DEFORMED"),
			NanUafRep.FailureCodes.Contains(TEXT("UAF_METAHUMAN_FACE_EDITOR_POSE_DEFORMED")));
	}

	// 5. NaniteOptics: bVisibleInSceneCaptureOnly exclusion, ULevel* + UChildActorComponent traversal, and NaN assembly scale!
	{
		ADO_NS::FScopedIntCVarOverrides ScopedNaniteVsm(false);
		ScopedNaniteVsm.OverrideInt(TEXT("r.ForwardShading"), 0);
		ScopedNaniteVsm.OverrideInt(TEXT("r.Nanite"), 1);
		ScopedNaniteVsm.OverrideInt(TEXT("r.Nanite.ProjectEnabled"), 1);
		ScopedNaniteVsm.OverrideInt(TEXT("r.Nanite.AllowSkinnedMeshes"), 1);
		ScopedNaniteVsm.OverrideInt(TEXT("r.SkinnedMesh.RenderNanite"), 1);
		ScopedNaniteVsm.OverrideInt(TEXT("r.Shadow.Virtual.Enable"), 1);
		ScopedNaniteVsm.OverrideInt(TEXT("r.Shadow.Virtual.ProjectEnabled"), 1);

		TStrongObjectPtr<UStaticMesh> CleanNaniteSM(NewObject<UStaticMesh>(GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), TEXT("ADO_ST_CleanNanite")), RF_Transient));
		CleanNaniteSM->GetNaniteSettings().bEnabled = true;

		AActor* ScActor = World->SpawnActor<AActor>();
		UStaticMeshComponent* ScComp = NewObject<UStaticMeshComponent>(ScActor, TEXT("SceneCaptureOnlyComp"));
		ScComp->SetStaticMesh(CleanNaniteSM.Get());
		ScComp->CastShadow = true;
		ScComp->bOnlyOwnerSee = true;
		ScComp->bCastHiddenShadow = true;
		ScComp->bVisibleInSceneCaptureOnly = false;
		ScActor->SetRootComponent(ScComp);
		ScComp->RegisterComponent();

		// Negative control: before flipping bVisibleInSceneCaptureOnly=true, this Nanite hidden-shadow primitive MUST fail!
		const FADONaniteOpticsAuditReport ScNegRep = Sub->AuditNaniteAssemblyAndShadowVisibility(ScActor);
		TestFalse(TEXT("Negative control: non-SceneCaptureOnly Nanite bOnlyOwnerSee+bCastHiddenShadow fails audit"), ScNegRep.bPassed);
		TestTrue(TEXT("Negative control reports NANITE_OWNERSHIP_HIDDEN_SHADOW_DROPPED"),
			ScNegRep.FailureCodes.Contains(TEXT("NANITE_OWNERSHIP_HIDDEN_SHADOW_DROPPED")));

		ScComp->bVisibleInSceneCaptureOnly = true;
		const FADONaniteOpticsAuditReport ScRep = Sub->AuditNaniteAssemblyAndShadowVisibility(ScActor);
		TestTrue(FString::Printf(TEXT("bVisibleInSceneCaptureOnly Nanite primitive does not false-fail (%s)"), *ScRep.SummaryLog), ScRep.bPassed);

		// NaN assembly scale node MUST fail NANITE_ASSEMBLY_NEGATIVE_SCALE_INVERTED_WINDING
		TStrongObjectPtr<UStaticMesh> NanAsmSM(NewObject<UStaticMesh>(GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), TEXT("ADO_ST_NanNaniteAsm")), RF_Transient));
		{
			FMeshNaniteSettings& NS = NanAsmSM->GetNaniteSettings();
			NS.bEnabled = true;
			FNaniteAssemblyPart Part;
			Part.MeshObjectPath = FSoftObjectPath(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
			NS.NaniteAssemblyData.Parts.Add(Part);
			FNaniteAssemblyNode NodeNan;
			NodeNan.PartIndex = 0;
			const float QuietNanF = std::numeric_limits<float>::quiet_NaN();
			NodeNan.Transform = FTransform3f(FQuat4f::Identity, FVector3f::ZeroVector, FVector3f(QuietNanF, 1.f, 1.f));
			NS.NaniteAssemblyData.Nodes.Add(NodeNan);
		}
		const FADONaniteOpticsAuditReport NanAsmRep = Sub->AuditNaniteAssemblyAndShadowVisibility(NanAsmSM.Get());
		TestFalse(TEXT("NaN scale Nanite Assembly node fails audit"), NanAsmRep.bPassed);
		TestTrue(TEXT("NaN scale Nanite Assembly emits NANITE_ASSEMBLY_NEGATIVE_SCALE_INVERTED_WINDING"),
			NanAsmRep.FailureCodes.Contains(TEXT("NANITE_ASSEMBLY_NEGATIVE_SCALE_INVERTED_WINDING")));

		// ULevel* target succeeds and actually inspects level primitives (not NANITE_OPTICS_INVALID_TARGET)
		if (World->PersistentLevel)
		{
			const FADONaniteOpticsAuditReport LevelRep = Sub->AuditNaniteAssemblyAndShadowVisibility(World->PersistentLevel);
			TestFalse(TEXT("ULevel* target is accepted by AuditNaniteAssemblyAndShadowVisibility"),
				LevelRep.FailureCodes.Contains(TEXT("NANITE_OPTICS_INVALID_TARGET")));
			TestTrue(TEXT("ULevel* target inspected > 0 primitives"), LevelRep.InspectedPrimitiveCount > 0);
		}
	}

	// 6. LodPoseParity: component ALREADY in AnimationSingleNode playing a moving clip at PlayRate=1.0
	//    MUST evaluate at exact SampleTimeSec across all LODs (0.00 mm drift, not advancing 32 ms/LOD!).
	{
		const TArray<ADOPoseTestHelpers::FBoneDef> LodBones = {
			{ TEXT("root"),       INDEX_NONE, FTransform::Identity },
			{ TEXT("pelvis"),     0, FTransform(FVector(0.0, 0.0, 90.0)) },
			{ TEXT("spine_04"),   1, FTransform(FVector(0.0, 0.0, 40.0)) },
			{ TEXT("clavicle_l"), 2, FTransform(FVector(10.0, 0.0, 15.0)) }
		};
		TStrongObjectPtr<USkeletalMesh> TwoLodMesh(ADOPoseTestHelpers::BuildSkeletonOnlyMesh(TEXT("ADO_ST_SingleNodeLod"), LodBones, 2));
		// Register a real UMorphTarget and material/morph curve metadata so LOD parity tests also verify
		// morph-target, material-curve, and LeaderPoseComponent follower + socket restoration.
		if (TwoLodMesh.IsValid())
		{
			UMorphTarget* TestMorph = NewObject<UMorphTarget>(TwoLodMesh.Get(), FName(TEXT("ADO_TestMorph")));
			TestMorph->BaseSkelMesh = TwoLodMesh.Get();
			TArray<FMorphTargetLODModel>& MorphLods = TestMorph->GetMorphLODModels();
			MorphLods.SetNum(1);
			FMorphTargetDelta D0;
			D0.SourceIdx = 0;
			D0.PositionDelta = FVector3f(0.0f, 0.0f, 5.0f);
			MorphLods[0].Vertices.Add(D0);
			MorphLods[0].NumVertices = 1;
			MorphLods[0].NumBaseMeshVerts = 3;
			MorphLods[0].SectionIndices.Add(0);
			TwoLodMesh->RegisterMorphTarget(TestMorph, /*bInvalidateRenderData=*/false);
			TwoLodMesh->InitMorphTargets(/*bInKeepEmptyMorphTargets=*/false);
			if (USkeleton* Skel = TwoLodMesh->GetSkeleton())
			{
				Skel->AccumulateCurveMetaData(FName(TEXT("ADO_TestMorph")), /*bMaterialSet=*/false, /*bMorphtargetSet=*/true);
				Skel->AccumulateCurveMetaData(FName(TEXT("ADO_TestMatCurve")), /*bMaterialSet=*/true, /*bMorphtargetSet=*/false);
			}
		}
		TStrongObjectPtr<UAnimSequence> MovingAnim(NewObject<UAnimSequence>(GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UAnimSequence::StaticClass(), TEXT("ADO_ST_MovingAnim")), RF_Transient));
		MovingAnim->SetSkeleton(TwoLodMesh->GetSkeleton());
		MovingAnim->BoneCompressionSettings = FAnimationUtils::GetDefaultAnimationBoneCompressionSettings();
		MovingAnim->CurveCompressionSettings = FAnimationUtils::GetDefaultAnimationCurveCompressionSettings();
		MovingAnim->VariableFrameStrippingSettings = FAnimationUtils::GetDefaultVariableFrameStrippingSettings();
		{
			IAnimationDataController& Ctrl = MovingAnim->GetController();
			Ctrl.OpenBracket(FText::FromString(TEXT("ADO_ST_InitMovingAnim")), false);
			Ctrl.InitializeModel();
			Ctrl.SetFrameRate(FFrameRate(30, 1), false);
			Ctrl.SetNumberOfFrames(FFrameNumber(15), false);
			Ctrl.AddBoneCurve(FName(TEXT("clavicle_l")), false);
			TArray<FVector3f> PosKeys;
			TArray<FQuat4f> RotKeys;
			TArray<FVector3f> SclKeys;
			PosKeys.Reserve(16);
			RotKeys.Reserve(16);
			SclKeys.Reserve(16);
			for (int32 f = 0; f <= 15; ++f)
			{
				const float Alpha = static_cast<float>(f) / 15.0f;
				PosKeys.Add(FVector3f(10.0f, 0.0f, 15.0f + 30.0f * Alpha)); // 60 cm/s (~19 mm per 32 ms!)
				RotKeys.Add(FQuat4f::Identity);
				SclKeys.Add(FVector3f::OneVector);
			}
			Ctrl.SetBoneTrackKeys(FName(TEXT("clavicle_l")), PosKeys, RotKeys, SclKeys, false);
			for (const TCHAR* CurveName : { TEXT("ADO_TestMorph"), TEXT("ADO_TestMatCurve") })
			{
				const FAnimationCurveIdentifier CurveId(FName(CurveName), ERawCurveTrackTypes::RCT_Float);
				Ctrl.AddCurve(CurveId, 0x00000004, false);
				TArray<FRichCurveKey> Keys;
				Keys.Add(FRichCurveKey(0.0f, 0.9f));
				Keys.Add(FRichCurveKey(0.5f, 0.9f));
				Ctrl.SetCurveKeys(CurveId, Keys, false);
			}
			Ctrl.NotifyPopulated();
			Ctrl.CloseBracket(false);
			FAssetCompilingManager::Get().FinishAllCompilation();
		}

		AActor* LodActor = World->SpawnActor<AActor>();
		LodActor->SetActorLocation(FVector(2000.0, 0.0, 0.0));
		USkeletalMeshComponent* LodComp = NewObject<USkeletalMeshComponent>(LodActor, TEXT("LodBody"));
		LodComp->SetSkeletalMesh(TwoLodMesh.Get());
		LodActor->SetRootComponent(LodComp);
		LodComp->RegisterComponent();
		LodComp->SetAnimationMode(EAnimationMode::AnimationSingleNode);
		LodComp->SetAnimation(MovingAnim.Get());
		LodComp->SetPlayRate(1.0f);
		LodComp->Play(true);

		const FADOSkeletalLodPoseParityReport LodRep = Sub->AuditSkeletalMeshLodPoseParity(
			LodComp, MovingAnim.Get(), 0.25f, TEXT("clavicle_l"));
		TestTrue(FString::Printf(TEXT("Already-in-AnimationSingleNode moving-clip LOD parity audit passes cleanly (%s)"), *LodRep.SummaryLog), LodRep.bPassed);
		TestTrue(FString::Printf(TEXT("MaxBoneDriftMm <= 0.1 mm (actual=%.3f)"), LodRep.MaxBoneDriftMm), LodRep.MaxBoneDriftMm <= 0.1f);

		// Regression: bEnableAnimation==false components must remain disabled and preserve their exact pre-audit pose,
		// morph targets, material curves, and LeaderPoseComponent followers + socket children across all edge cases.
		{
			TStrongObjectPtr<UMaterial> CurveMat(NewObject<UMaterial>(GetTransientPackage(),
				MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_ST_CurveMat")), RF_Transient));
			UMaterialExpressionScalarParameter* CurveParam = NewObject<UMaterialExpressionScalarParameter>(CurveMat.Get());
			CurveParam->ParameterName = FName(TEXT("ADO_TestMatCurve"));
			// Deliberately distinct from MID override (0.25f) so clobber-to-parent-default bugs fail immediately!
			CurveParam->DefaultValue = 0.10f;
			CurveMat->GetExpressionCollection().AddExpression(CurveParam);
			CurveMat->GetEditorOnlyData()->EmissiveColor.Connect(0, CurveParam);
			CurveMat->PreEditChange(nullptr);
			CurveMat->PostEditChange();

			AActor* DisabledAnimActor = World->SpawnActor<AActor>();
			DisabledAnimActor->SetActorLocation(FVector(2200.0, 0.0, 0.0));
			USkeletalMeshComponent* DisabledComp = NewObject<USkeletalMeshComponent>(DisabledAnimActor, TEXT("DisabledAnimBody"));
			DisabledComp->SetSkeletalMesh(TwoLodMesh.Get());
			DisabledComp->bPropagateCurvesToFollowers = true;
			DisabledAnimActor->SetRootComponent(DisabledComp);
			DisabledComp->RegisterComponent();

			UMaterialInstanceDynamic* LeaderMid = UMaterialInstanceDynamic::Create(CurveMat.Get(), DisabledComp);
			LeaderMid->SetScalarParameterValue(FName(TEXT("ADO_TestMatCurve")), 0.25f);
			DisabledComp->SetMaterial(0, LeaderMid);

			USkeletalMeshComponent* FollowerComp = NewObject<USkeletalMeshComponent>(DisabledAnimActor, TEXT("DisabledFollowerMesh"));
			FollowerComp->SetSkeletalMesh(TwoLodMesh.Get());
			FollowerComp->SetupAttachment(DisabledComp);
			FollowerComp->RegisterComponent();
			FollowerComp->SetLeaderPoseComponent(DisabledComp);
			UMaterialInstanceDynamic* FollowerMid = UMaterialInstanceDynamic::Create(CurveMat.Get(), FollowerComp);
			FollowerMid->SetScalarParameterValue(FName(TEXT("ADO_TestMatCurve")), 0.25f);
			FollowerComp->SetMaterial(0, FollowerMid);

			USceneComponent* FollowerSocketChild = NewObject<USceneComponent>(DisabledAnimActor, TEXT("FollowerSocketChild"));
			FollowerSocketChild->SetupAttachment(FollowerComp, FName(TEXT("clavicle_l")));
			FollowerSocketChild->RegisterComponent();
			DisabledComp->RefreshFollowerComponents();

			DisabledComp->SetAnimationMode(EAnimationMode::AnimationSingleNode);
			DisabledComp->SetAnimation(MovingAnim.Get());
			DisabledComp->SetPosition(0.5f, /*bFireNotifies=*/false);
			DisabledComp->Stop();
			// Disable animation while ComponentSpaceTransforms is still at RefPose (Z=145cm); before the fix,
			// AuditSkeletalMeshLodPoseParity forced bEnableAnimation=true and ticked MovingAnim(0.5f) (+30cm drift).
			DisabledComp->bEnableAnimation = false;

			const int32 ClavBoneIdx = DisabledComp->GetBoneIndex(FName(TEXT("clavicle_l")));
			TestTrue(TEXT("DisabledAnimBody has valid clavicle_l bone"), ClavBoneIdx != INDEX_NONE);
			if (ClavBoneIdx != INDEX_NONE)
			{
				const FVector PreAuditClavCS = DisabledComp->GetBoneTransform(ClavBoneIdx, FTransform::Identity).GetLocation();
				const double PreFollowerSocketZ = FollowerSocketChild->GetComponentLocation().Z;
				TestTrue(FString::Printf(TEXT("Fixture starts at RefPose Z==145cm (actual=%.3f)"), PreAuditClavCS.Z),
					FMath::IsNearlyEqual(PreAuditClavCS.Z, 145.0, 0.01));

				// (a) Live audit (nullptr): must not tick, evaluate, or mutate frozen pose
				const FADOSkeletalLodPoseParityReport LiveDisabledRep = Sub->AuditSkeletalMeshLodPoseParity(
					DisabledComp, nullptr, 0.0f, TEXT("clavicle_l"));
				TestTrue(FString::Printf(TEXT("Disabled-anim live audit passes (%s)"), *LiveDisabledRep.SummaryLog), LiveDisabledRep.bPassed);
				TestFalse(TEXT("bEnableAnimation remains false after live audit"), static_cast<bool>(DisabledComp->bEnableAnimation));
				const double LivePoseDeltaCm = FVector::Distance(PreAuditClavCS, DisabledComp->GetBoneTransform(ClavBoneIdx, FTransform::Identity).GetLocation());
				TestTrue(FString::Printf(TEXT("Disabled-anim live audit preserves frozen pose (delta=%.4f cm)"), LivePoseDeltaCm),
					LivePoseDeltaCm <= 0.01);

				// (b) Explicit clip audit (t=0.5s -> rel Z=45cm, morph=0.9, matCurve=0.9):
				//     must evaluate animated clip AND restore leader/follower poses, sockets, morphs, and material curves!
				const FADOSkeletalLodPoseParityReport ExplicitDisabledRep = Sub->AuditSkeletalMeshLodPoseParity(
					DisabledComp, MovingAnim.Get(), 0.5f, TEXT("clavicle_l"));
				TestTrue(FString::Printf(TEXT("Disabled-anim explicit-clip audit passes (%s)"), *ExplicitDisabledRep.SummaryLog), ExplicitDisabledRep.bPassed);
				TestTrue(TEXT("Explicit clip audit actually evaluated animated pose (rel Z >= 40 cm)"),
					ExplicitDisabledRep.Samples.Num() > 0 && ExplicitDisabledRep.Samples[0].RelativePosToRefBoneCm.Z >= 40.0);
				TestFalse(TEXT("bEnableAnimation restored to false after explicit-clip audit"), static_cast<bool>(DisabledComp->bEnableAnimation));
				const double ExplicitPoseDeltaCm = FVector::Distance(PreAuditClavCS, DisabledComp->GetBoneTransform(ClavBoneIdx, FTransform::Identity).GetLocation());
				TestTrue(FString::Printf(TEXT("Disabled-anim explicit-clip audit restores exact pre-audit pose (delta=%.4f cm)"), ExplicitPoseDeltaCm),
					ExplicitPoseDeltaCm <= 0.01);
				const double PostFollowerSocketDeltaCm = FMath::Abs(FollowerSocketChild->GetComponentLocation().Z - PreFollowerSocketZ);
				TestTrue(FString::Printf(TEXT("Follower socket child restored to pre-audit Z (delta=%.4f cm)"), PostFollowerSocketDeltaCm),
					PostFollowerSocketDeltaCm <= 0.01);
				TestEqual(TEXT("Leader ActiveMorphTargets restored empty"), DisabledComp->ActiveMorphTargets.Num(), 0);
				TestEqual(TEXT("Follower ActiveMorphTargets restored empty"), FollowerComp->ActiveMorphTargets.Num(), 0);
				float PostLeaderCurve = -1.0f, PostFollowerCurve = -1.0f;
				LeaderMid->GetScalarParameterValue(FName(TEXT("ADO_TestMatCurve")), PostLeaderCurve);
				FollowerMid->GetScalarParameterValue(FName(TEXT("ADO_TestMatCurve")), PostFollowerCurve);
				TestTrue(FString::Printf(TEXT("Leader MID scalar restored to 0.25 (actual=%.3f)"), PostLeaderCurve),
					FMath::IsNearlyEqual(PostLeaderCurve, 0.25f, 0.01f));
				TestTrue(FString::Printf(TEXT("Follower MID scalar restored to 0.25 (actual=%.3f)"), PostFollowerCurve),
					FMath::IsNearlyEqual(PostFollowerCurve, 0.25f, 0.01f));

				// Verify AnimScriptInstance proxy curves were flushed (subsequent UpdateFollowerComponent must NOT re-push 0.9 curves!)
				FollowerComp->UpdateFollowerComponent();
				TestEqual(TEXT("Follower ActiveMorphTargets remain empty after subsequent UpdateFollowerComponent"),
					FollowerComp->ActiveMorphTargets.Num(), 0);
				float PostUpdateFollowerCurve = -1.0f;
				FollowerMid->GetScalarParameterValue(FName(TEXT("ADO_TestMatCurve")), PostUpdateFollowerCurve);
				TestTrue(FString::Printf(TEXT("Follower MID scalar remains 0.25 after UpdateFollowerComponent (actual=%.3f)"), PostUpdateFollowerCurve),
					FMath::IsNearlyEqual(PostUpdateFollowerCurve, 0.25f, 0.01f));

				// (d) Frozen non-RefPose preservation: pose at t=0.5s (Z=175cm), freeze with bEnableAnimation=false,
				//     then audit with MovingAnim at t=0.0s (rel Z=15cm) and verify frozen Z=175cm pose is preserved!
				DisabledComp->bEnableAnimation = true;
				DisabledComp->SetPosition(0.5f, /*bFireNotifies=*/false);
				DisabledComp->TickPose(0.0f, /*bNeedsValidRootMotion=*/false);
				DisabledComp->RefreshBoneTransforms();
				DisabledComp->RefreshFollowerComponents();
				DisabledComp->bEnableAnimation = false;
				// Confirm fixture's morph + material curves genuinely fired in UE 5.9 (non-vacuous test guard!)
				TestTrue(TEXT("Fixture morph curve actually fired during MovingAnim eval"), DisabledComp->ActiveMorphTargets.Num() > 0);
				float FiredLeaderCurve = -1.0f;
				LeaderMid->GetScalarParameterValue(FName(TEXT("ADO_TestMatCurve")), FiredLeaderCurve);
				TestTrue(FString::Printf(TEXT("Fixture material curve actually fired to ~0.9 (actual=%.3f)"), FiredLeaderCurve),
					FiredLeaderCurve >= 0.85f);
				const FVector FrozenClavCS = DisabledComp->GetBoneTransform(ClavBoneIdx, FTransform::Identity).GetLocation();
				const double FrozenFollowerSocketZ = FollowerSocketChild->GetComponentLocation().Z;
				TestTrue(FString::Printf(TEXT("Frozen non-RefPose fixture posed at Z==175cm (actual=%.3f)"), FrozenClavCS.Z),
					FMath::IsNearlyEqual(FrozenClavCS.Z, 175.0, 0.1));

				const FADOSkeletalLodPoseParityReport FrozenAuditRep = Sub->AuditSkeletalMeshLodPoseParity(
					DisabledComp, MovingAnim.Get(), 0.0f, TEXT("clavicle_l"));
				TestTrue(FString::Printf(TEXT("Frozen non-RefPose explicit audit passes (%s)"), *FrozenAuditRep.SummaryLog), FrozenAuditRep.bPassed);
				TestTrue(TEXT("Frozen non-RefPose audit actually evaluated t=0.0s clip (rel Z <= 20 cm)"),
					FrozenAuditRep.Samples.Num() > 0 && FrozenAuditRep.Samples[0].RelativePosToRefBoneCm.Z <= 20.0);
				TestFalse(TEXT("bEnableAnimation remains false after frozen non-RefPose audit"), static_cast<bool>(DisabledComp->bEnableAnimation));
				const double FrozenDeltaCm = FVector::Distance(FrozenClavCS, DisabledComp->GetBoneTransform(ClavBoneIdx, FTransform::Identity).GetLocation());
				TestTrue(FString::Printf(TEXT("Frozen non-RefPose preserved verbatim after explicit audit (delta=%.4f cm)"), FrozenDeltaCm),
					FrozenDeltaCm <= 0.01);
				const double FrozenFollowerSocketDeltaCm = FMath::Abs(FollowerSocketChild->GetComponentLocation().Z - FrozenFollowerSocketZ);
				TestTrue(FString::Printf(TEXT("Frozen follower socket child preserved verbatim (delta=%.4f cm)"), FrozenFollowerSocketDeltaCm),
					FrozenFollowerSocketDeltaCm <= 0.01);
			}

			// (e) Enabled-anim leader + follower audited with MovingAnim (curves): verify MaterialParametersToClear
			//     does NOT clobber LeaderMid (0.25 vs 0.10 default), does NOT leave stale morphs on Follower, does NOT
			//     leak OverrideMaterials MIDs on an un-overridden Follower, and preserves MaterialSlotsOverlayMaterial!
			{
				AActor* EnabledActor = World->SpawnActor<AActor>();
				EnabledActor->SetActorLocation(FVector(2600.0, 0.0, 0.0));
				USkeletalMeshComponent* EnabledLeader = NewObject<USkeletalMeshComponent>(EnabledActor, TEXT("EnabledLeaderBody"));
				EnabledLeader->SetSkeletalMesh(TwoLodMesh.Get());
				EnabledLeader->bPropagateCurvesToFollowers = true;
				EnabledActor->SetRootComponent(EnabledLeader);
				EnabledLeader->RegisterComponent();
				UMaterialInstanceDynamic* EnabledLeaderMid = UMaterialInstanceDynamic::Create(CurveMat.Get(), EnabledLeader);
				EnabledLeaderMid->SetScalarParameterValue(FName(TEXT("ADO_TestMatCurve")), 0.25f);
				EnabledLeader->SetMaterial(0, EnabledLeaderMid);

				USkeletalMeshComponent* EnabledFollower = NewObject<USkeletalMeshComponent>(EnabledActor, TEXT("EnabledFollowerOverlay"));
				EnabledFollower->SetSkeletalMesh(TwoLodMesh.Get());
				EnabledFollower->SetupAttachment(EnabledLeader);
				EnabledFollower->RegisterComponent();
				EnabledFollower->SetLeaderPoseComponent(EnabledLeader);
				// Empty OverrideMaterials + explicit MaterialSlotsOverlayMaterial entry (must survive audit!)
				EnabledFollower->MaterialSlotsOverlayMaterial.Add(CurveMat.Get());

				const FADOSkeletalLodPoseParityReport EnabledRep = Sub->AuditSkeletalMeshLodPoseParity(
					EnabledLeader, MovingAnim.Get(), 0.5f, TEXT("clavicle_l"));
				TestTrue(FString::Printf(TEXT("Enabled-anim leader+follower explicit audit passes (%s)"), *EnabledRep.SummaryLog), EnabledRep.bPassed);
				float PostEnabledLeaderCurve = -1.0f;
				EnabledLeaderMid->GetScalarParameterValue(FName(TEXT("ADO_TestMatCurve")), PostEnabledLeaderCurve);
				TestTrue(FString::Printf(TEXT("Enabled-anim leader MID preserved at 0.25 (not clobbered to 0.10 default; actual=%.3f)"), PostEnabledLeaderCurve),
					FMath::IsNearlyEqual(PostEnabledLeaderCurve, 0.25f, 0.01f));
				TestEqual(TEXT("Enabled-anim follower ActiveMorphTargets restored empty"), EnabledFollower->ActiveMorphTargets.Num(), 0);
				TestEqual(TEXT("Enabled-anim follower OverrideMaterials remains empty (no leaked MID)"), EnabledFollower->OverrideMaterials.Num(), 0);
				TestEqual(TEXT("Enabled-anim follower MaterialSlotsOverlayMaterial count preserved"), EnabledFollower->MaterialSlotsOverlayMaterial.Num(), 1);
				if (EnabledFollower->MaterialSlotsOverlayMaterial.Num() == 1)
				{
					TestEqual(TEXT("Enabled-anim follower MaterialSlotsOverlayMaterial[0] preserved"),
						EnabledFollower->MaterialSlotsOverlayMaterial[0].Get(), static_cast<UMaterialInterface*>(CurveMat.Get()));
				}
			}
		}

		// (c) Pre-registration bEnableAnimation=false in AnimationSingleNode AND AnimationBlueprint modes
		//     (AnimScriptInstance starts nullptr; explicit audit must initialize SNI to audit MovingAnim(0.5s) rather
		//     than silently auditing RefPose, and ON_SCOPE_EXIT must leave AnimScriptInstance==nullptr and RefPose intact).
		for (EAnimationMode::Type PreRegMode : { EAnimationMode::AnimationSingleNode, EAnimationMode::AnimationBlueprint })
		{
			AActor* PreRegActor = World->SpawnActor<AActor>();
			PreRegActor->SetActorLocation(FVector(2400.0, PreRegMode == EAnimationMode::AnimationSingleNode ? 0.0 : 200.0, 0.0));
			USkeletalMeshComponent* PreRegComp = NewObject<USkeletalMeshComponent>(PreRegActor, TEXT("PreRegDisabledBody"));
			PreRegComp->SetAnimationMode(PreRegMode);
			if (PreRegMode == EAnimationMode::AnimationBlueprint)
			{
				PreRegComp->AnimClass = UAnimInstance::StaticClass();
			}
			PreRegComp->bEnableAnimation = false;
			PreRegComp->SetSkeletalMesh(TwoLodMesh.Get());
			PreRegActor->SetRootComponent(PreRegComp);
			PreRegComp->RegisterComponent();

			const int32 ClavBoneIdx = PreRegComp->GetBoneIndex(FName(TEXT("clavicle_l")));
			TestTrue(TEXT("PreRegDisabledBody has valid clavicle_l bone"), ClavBoneIdx != INDEX_NONE);
			if (ClavBoneIdx != INDEX_NONE)
			{
				const FVector PreClavCS = PreRegComp->GetBoneTransform(ClavBoneIdx, FTransform::Identity).GetLocation();
				TestNull(TEXT("Pre-reg disabled component starts with null AnimScriptInstance"), PreRegComp->GetAnimInstance());

				const FADOSkeletalLodPoseParityReport PreRegRep = Sub->AuditSkeletalMeshLodPoseParity(
					PreRegComp, MovingAnim.Get(), 0.5f, TEXT("clavicle_l"));
				TestTrue(FString::Printf(TEXT("Pre-reg disabled explicit audit passes (%s)"), *PreRegRep.SummaryLog), PreRegRep.bPassed);
				TestTrue(TEXT("Pre-reg disabled explicit audit evaluated animated clip instead of RefPose (rel Z >= 40 cm)"),
					PreRegRep.Samples.Num() > 0 && PreRegRep.Samples[0].RelativePosToRefBoneCm.Z >= 40.0);
				TestFalse(TEXT("Pre-reg disabled bEnableAnimation restored to false"), static_cast<bool>(PreRegComp->bEnableAnimation));
				TestEqual(TEXT("Pre-reg disabled AnimationMode restored"), PreRegComp->GetAnimationMode(), PreRegMode);
				if (PreRegMode == EAnimationMode::AnimationBlueprint)
				{
					TestEqual(TEXT("Pre-reg disabled AnimClass preserved"), PreRegComp->AnimClass.Get(), UAnimInstance::StaticClass());
				}
				TestNull(TEXT("Pre-reg disabled AnimScriptInstance cleared back to null"), PreRegComp->GetAnimInstance());
				TestNull(TEXT("Pre-reg disabled PostProcessAnimInstance remains null"), PreRegComp->PostProcessAnimInstance.Get());
				const double PreRegDeltaCm = FVector::Distance(PreClavCS, PreRegComp->GetBoneTransform(ClavBoneIdx, FTransform::Identity).GetLocation());
				TestTrue(FString::Printf(TEXT("Pre-reg disabled RefPose restored verbatim (delta=%.4f cm)"), PreRegDeltaCm),
					PreRegDeltaCm <= 0.01);
			}
		}
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOStarshipTroopersWaveBRegressionsTest,
	"AgentDataOptics.Core.StarshipTroopersWaveBRegressions",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOStarshipTroopersWaveBRegressionsTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("AgentDataOpticsSubsystem available"), Sub);
	if (!Sub) return false;

	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(true);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("Preview world valid"), World);
	if (!World) return false;

	// 1. UMG CDO guard (must return HUD_NULL_WIDGET cleanly without crashing in UUserWidget::RebuildWidget)
	{
		UUserWidget* CdoWidget = GetMutableDefault<UUserWidget>();
		const FADOUmgHudOpticsReport CdoRep = Sub->RunUmgWidgetDataOptics(CdoWidget, 160, 90);
		TestFalse(TEXT("RunUmgWidgetDataOptics rejects CDO widget safely"), CdoRep.bPassed);
		TestEqual(TEXT("CDO widget FailureCode is HUD_NULL_WIDGET"), CdoRep.FailureCode, FString(TEXT("HUD_NULL_WIDGET")));
	}

	// 2. UMG live GPU double-gamma regression: solid #404040 UBorder must render at true single-gamma sRGB
	//    (Snow WCAG ~8.9:1 > 7.0, Dungeon WCAG ~1.8:1 < 2.6; double-gamma previously corrupted it to Snow ~3.0 / Dungeon ~5.4!)
	if (!GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender() &&
		FSlateApplication::IsInitialized() && FSlateApplication::Get().GetRenderer())
	{
		TStrongObjectPtr<UBorder> DarkBorder(NewObject<UBorder>(GetTransientPackage(), NAME_None, RF_Transient));
		// sRGB (64,64,64) = linear ~0.05127
		DarkBorder->SetBrushColor(FLinearColor::FromSRGBColor(FColor(64, 64, 64, 255)));
		const FADOUmgHudOpticsReport GammaRep = Sub->RunUmgWidgetDataOptics(DarkBorder.Get(), 160, 90, 0.005f, 4.5f);
		TestTrue(FString::Printf(TEXT("Single-gamma #404040 UBorder Snow WCAG > 7.0 (actual=%.2f, %s)"),
			GammaRep.MeanWcagContrastOnSnow, *GammaRep.SummaryLog),
			GammaRep.MeanWcagContrastOnSnow > 7.0f);
		TestTrue(FString::Printf(TEXT("Single-gamma #404040 UBorder Dungeon WCAG < 2.6 (actual=%.2f, %s)"),
			GammaRep.MeanWcagContrastOnDungeon, *GammaRep.SummaryLog),
			GammaRep.MeanWcagContrastOnDungeon < 2.6f);
	}

	// 3. UMG translucent HUD panel internal text contrast (A = 160 dark panel with illegible dark-grey text fails
	//    HUD_LOW_INTERNAL_TEXT_CONTRAST, while uniform-color outer drop shadow does not false-positive!)
	{
		constexpr int32 W = 160;
		constexpr int32 H = 90;
		TArray<FColor> TranslucentBad;
		TranslucentBad.Init(FColor(0, 0, 0, 0), W * H);
		for (int32 y = 15; y < 75; ++y)
		{
			for (int32 x = 20; x < 140; ++x)
			{
				// 63% opaque dark panel (#181C24, A=160)
				TranslucentBad[y * W + x] = FColor(24, 28, 36, 160);
			}
		}
		// Draw illegible dark-grey text strokes (#383C44, A=160) inside translucent panel
		for (int32 y = 30; y < 60; y += 6)
		{
			for (int32 x = 35; x < 125; ++x)
			{
				TranslucentBad[y * W + x] = FColor(56, 60, 68, 160);
				TranslucentBad[(y + 1) * W + x] = FColor(56, 60, 68, 160);
			}
		}
		const ADO_NS::FUmgHudOpticsReport TransBadRep = ADO_NS::RunUmgHudBufferDataOptics(
			TranslucentBad, W, H, nullptr, 0.005f, 4.5f, 2.0f, TEXT(""), /*bPremultipliedAlpha=*/false);
		TestFalse(FString::Printf(TEXT("Illegible text inside 63%% translucent panel fails (%s)"), *TransBadRep.SummaryLog), TransBadRep.bPassed);
		TestEqual(TEXT("Translucent panel illegible text FailureCode is HUD_LOW_INTERNAL_TEXT_CONTRAST"),
			TransBadRep.FailureCode, FString(TEXT("HUD_LOW_INTERNAL_TEXT_CONTRAST")));

		// Opaque dark-slate panel (#20242C, A=255) with crisp white text (#FFFFFF, A=255) AND a standard
		// #000000 translucent 6 px exterior drop shadow (A=140) -> must PASS (drop shadow must NOT trigger
		// HUD_LOW_INTERNAL_TEXT_CONTRAST despite differing RGB from panel!).
		TArray<FColor> DropShadowOk;
		DropShadowOk.Init(FColor(0, 0, 0, 0), W * H);
		for (int32 y = 12; y < 78; ++y)
		{
			for (int32 x = 17; x < 143; ++x)
			{
				const bool bCore = (y >= 18 && y < 72 && x >= 23 && x < 137);
				DropShadowOk[y * W + x] = bCore ? FColor(32, 36, 44, 255) : FColor(0, 0, 0, 140);
			}
		}
		for (int32 y = 30; y < 60; y += 8)
		{
			for (int32 x = 35; x < 125; ++x)
			{
				DropShadowOk[y * W + x] = FColor(255, 255, 255, 255);
				DropShadowOk[(y + 1) * W + x] = FColor(255, 255, 255, 255);
			}
		}
		const ADO_NS::FUmgHudOpticsReport ShadowRep = ADO_NS::RunUmgHudBufferDataOptics(
			DropShadowOk, W, H, nullptr, 0.005f, 4.5f, 2.0f, TEXT(""), /*bPremultipliedAlpha=*/false);
		TestTrue(FString::Printf(TEXT("Opaque #20242C panel with white text + #000000 (A=140) 6px drop shadow passes (%s)"), *ShadowRep.SummaryLog),
			ShadowRep.bPassed);
	}

	// 4. LumenHazards CVar/Material/Light fixes:
	//    (a) r.GenerateMeshDistanceFields==0 gates unlit-backdrop DFAO-only false positive
	//    (b) r.RayTracing.Enable==0 suppresses runtime HWRT while keeping compile-time UE-263190 active
	//    (c) r.DynamicGlobalIlluminationMethod==0 && r.ReflectionMethod==0 suppresses Lumen card-sharing & HWRT
	//    (d) r.Lumen.Reflections.HardwareRayTracing.HitLighting==1 activates bLumenHitLightingActive
	//    (e) Vertex-only MP_WorldPositionOffset CubeArray & inactive StaticSwitch branch do not false-positive UE-263190
	//    (f) Single-light audit detects UE-262054 capsule leak even when AvoidSelfIntersectionTraceDistance==0.0f,
	//        r.RayTracing.Shadows.Lights.Spot==0 suppresses SpotLight RT shadows, and r.MegaLights.DefaultShadowMethod==1 resolves to VSM
	{
		UStaticMesh* PlaneMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane"));
		UStaticMesh* CubeMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
		TestNotNull(TEXT("Engine Plane loaded"), PlaneMesh);
		TestNotNull(TEXT("Engine Cube loaded"), CubeMesh);
		if (!PlaneMesh || !CubeMesh) return false;

		TStrongObjectPtr<UMaterial> UnlitMat(NewObject<UMaterial>(GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_WB_UnlitMat")), RF_Transient));
		UnlitMat->SetShadingModel(MSM_Unlit);

		AActor* BackdropActor = World->SpawnActor<AActor>();
		UStaticMeshComponent* BackdropComp = NewObject<UStaticMeshComponent>(BackdropActor, TEXT("BackdropDfaoOnly"));
		BackdropComp->SetStaticMesh(PlaneMesh);
		BackdropComp->SetMaterial(0, UnlitMat.Get());
		BackdropComp->CastShadow = false;
		BackdropComp->bAffectDistanceFieldLighting = true;
		BackdropActor->SetRootComponent(BackdropComp);
		BackdropComp->RegisterComponent();

		{
			ADO_NS::FScopedIntCVarOverrides ScopedMdf(false);
			ScopedMdf.OverrideInt(TEXT("r.GenerateMeshDistanceFields"), 0);
			const FADOLumenLightingHazardsReport NoMdfRep = Sub->AuditLumenAndRayTracingSceneHazards(BackdropActor);
			TestEqual(TEXT("Backdrop with CastShadow=false, DFAO=true does not false-positive when r.GenerateMeshDistanceFields==0"),
				NoMdfRep.ShadowCastingBackdropCount, 0);

			ScopedMdf.OverrideInt(TEXT("r.GenerateMeshDistanceFields"), 1);
			const FADOLumenLightingHazardsReport WithMdfRep = Sub->AuditLumenAndRayTracingSceneHazards(BackdropActor);
			TestEqual(TEXT("Backdrop with CastShadow=false, DFAO=true IS flagged when r.GenerateMeshDistanceFields==1"),
				WithMdfRep.ShadowCastingBackdropCount, 1);
		}

		// Vertex-only WPO CubeArray & statically inactive StaticSwitch branch must NOT false-positive UE-263190
		TStrongObjectPtr<UMaterial> WpoCubeMat(NewObject<UMaterial>(GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_WB_WpoCubeMat")), RF_Transient));
		UMaterialExpressionTextureSampleParameterCubeArray* WpoCubeSample =
			NewObject<UMaterialExpressionTextureSampleParameterCubeArray>(WpoCubeMat.Get());
		WpoCubeSample->MipValueMode = TMVM_None;
		WpoCubeMat->GetExpressionCollection().AddExpression(WpoCubeSample);
		WpoCubeMat->GetEditorOnlyData()->WorldPositionOffset.Connect(0, WpoCubeSample);
		WpoCubeMat->UpdateCachedExpressionData();

		TStrongObjectPtr<UMaterial> SwitchOffCubeMat(NewObject<UMaterial>(GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_WB_SwitchOffCubeMat")), RF_Transient));
		UMaterialExpressionTextureSampleParameterCubeArray* InactiveCubeSample =
			NewObject<UMaterialExpressionTextureSampleParameterCubeArray>(SwitchOffCubeMat.Get());
		InactiveCubeSample->MipValueMode = TMVM_None;
		UMaterialExpressionConstant3Vector* SafeColor = NewObject<UMaterialExpressionConstant3Vector>(SwitchOffCubeMat.Get());
		SafeColor->Constant = FLinearColor(0.3f, 0.3f, 0.3f, 1.0f);
		UMaterialExpressionStaticSwitch* StaticSw = NewObject<UMaterialExpressionStaticSwitch>(SwitchOffCubeMat.Get());
		StaticSw->DefaultValue = false; // selects B (SafeColor), pruning A (InactiveCubeSample)
		StaticSw->A.Connect(0, InactiveCubeSample);
		StaticSw->B.Connect(0, SafeColor);
		SwitchOffCubeMat->GetExpressionCollection().AddExpression(InactiveCubeSample);
		SwitchOffCubeMat->GetExpressionCollection().AddExpression(SafeColor);
		SwitchOffCubeMat->GetExpressionCollection().AddExpression(StaticSw);
		SwitchOffCubeMat->GetEditorOnlyData()->BaseColor.Connect(0, StaticSw);
		SwitchOffCubeMat->UpdateCachedExpressionData();

		{
			ADO_NS::FScopedIntCVarOverrides ScopedRt(false);
			ScopedRt.OverrideInt(TEXT("r.RayTracing"), 1);
			ScopedRt.OverrideInt(TEXT("r.RayTracing.Enable"), 0);
			ScopedRt.OverrideInt(TEXT("r.DynamicGlobalIlluminationMethod"), 1);
			ScopedRt.OverrideInt(TEXT("r.ReflectionMethod"), 1);
			ScopedRt.OverrideInt(TEXT("r.Lumen.DiffuseIndirect.Allow"), 1);
			ScopedRt.OverrideInt(TEXT("r.Lumen.Reflections.Allow"), 1);
			ScopedRt.OverrideInt(TEXT("r.Lumen.HardwareRayTracing"), 1);
			ScopedRt.OverrideInt(TEXT("r.Nanite"), 1);
			ScopedRt.OverrideInt(TEXT("r.Nanite.ProjectEnabled"), 1);
			ScopedRt.OverrideInt(TEXT("r.LumenScene.SurfaceCache.AllowCardSharing"), 1);
			ScopedRt.OverrideInt(TEXT("r.LumenScene.SurfaceCache.DetectCardSharingCompatibility"), 1);
			ScopedRt.OverrideInt(TEXT("r.LumenScene.SurfaceCache.CullUndergroundTexels"), 0);

			const FADOLumenLightingHazardsReport WpoRep = Sub->AuditLumenAndRayTracingSceneHazards(WpoCubeMat.Get());
			TestTrue(TEXT("Vertex-only WPO CubeArray sample does not false-positive UE-263190"), WpoRep.bPassed);
			TestFalse(TEXT("r.RayTracing.Enable==0 disables runtime bLumenHardwareRayTracingActive"), WpoRep.bLumenHardwareRayTracingActive);

			const FADOLumenLightingHazardsReport SwOffRep = Sub->AuditLumenAndRayTracingSceneHazards(SwitchOffCubeMat.Get());
			TestTrue(TEXT("Statically inactive StaticSwitch CubeArray branch does not false-positive UE-263190"), SwOffRep.bPassed);

			// Flipping StaticSwitch DefaultValue=true MUST still catch UE-263190 even when r.RayTracing.Enable==0 (compile-time bug!)
			StaticSw->DefaultValue = true;
			const FADOLumenLightingHazardsReport SwOnRep = Sub->AuditLumenAndRayTracingSceneHazards(SwitchOffCubeMat.Get());
			TestFalse(TEXT("Active StaticSwitch CubeArray branch still fails UE-263190 when r.RayTracing==1 && r.RayTracing.Enable==0"), SwOnRep.bPassed);
			TestEqual(TEXT("Active StaticSwitch CubeArray count == 1"), SwOnRep.HwrtCubeArrayOpcodeMaterialCount, 1);

			// Non-Lumen GI & Reflections disables bLumenCardSharingActive & bLumenHardwareRayTracingActive
			ScopedRt.OverrideInt(TEXT("r.RayTracing.Enable"), 1);
			ScopedRt.OverrideInt(TEXT("r.DynamicGlobalIlluminationMethod"), 0);
			ScopedRt.OverrideInt(TEXT("r.ReflectionMethod"), 0);
			const FADOLumenLightingHazardsReport NonLumenRep = Sub->AuditLumenAndRayTracingSceneHazards(World);
			TestFalse(TEXT("Non-Lumen GI/Reflections disables bLumenCardSharingActive"), NonLumenRep.bLumenCardSharingActive);
			TestFalse(TEXT("Non-Lumen GI/Reflections disables bLumenHardwareRayTracingActive"), NonLumenRep.bLumenHardwareRayTracingActive);

			// Standalone Lumen Reflections (GI==0, Reflections==1, HWRT==1, HitLighting.Allowed==1) forces HitLighting ON even when LightingMode==0
			// while Surface Cache card sharing stays OFF (LumenSceneRendering.cpp:2185-2191 requires Lumen Diffuse GI).
			ScopedRt.OverrideInt(TEXT("r.ReflectionMethod"), 1);
			ScopedRt.OverrideInt(TEXT("r.Lumen.HardwareRayTracing.LightingMode"), 0);
			ScopedRt.OverrideInt(TEXT("r.Lumen.Reflections.HardwareRayTracing.HitLighting"), 0);
			ScopedRt.OverrideInt(TEXT("r.Lumen.HardwareRayTracing.HitLighting.Allowed"), 1);
			const FADOLumenLightingHazardsReport StandaloneReflRep = Sub->AuditLumenAndRayTracingSceneHazards(World);
			TestTrue(TEXT("Standalone Lumen Reflections forces bLumenHitLightingActive & bLumenHardwareRayTracingActive ON even when LightingMode==0"),
				StandaloneReflRep.bLumenHitLightingActive && StandaloneReflRep.bLumenHardwareRayTracingActive);
			TestFalse(TEXT("Standalone Lumen Reflections keeps bLumenCardSharingActive OFF (requires Lumen Diffuse GI)"),
				StandaloneReflRep.bLumenCardSharingActive);

			// Standalone Lumen Reflections with HitLighting.Allowed==0 disables standalone Lumen entirely in UE 5.9
			ScopedRt.OverrideInt(TEXT("r.Lumen.HardwareRayTracing.HitLighting.Allowed"), 0);
			const FADOLumenLightingHazardsReport StandaloneBlockedRep = Sub->AuditLumenAndRayTracingSceneHazards(World);
			TestFalse(TEXT("Standalone Lumen Reflections with HitLighting.Allowed==0 disables bLumenCardSharingActive"),
				StandaloneBlockedRep.bLumenCardSharingActive);
			TestFalse(TEXT("Standalone Lumen Reflections with HitLighting.Allowed==0 disables bLumenHardwareRayTracingActive"),
				StandaloneBlockedRep.bLumenHardwareRayTracingActive);

			// With Lumen GI==1 && Reflections==1 && LightingMode==0, r.Lumen.Reflections.HardwareRayTracing.HitLighting==1 isolates the CVar cleanly!
			ScopedRt.OverrideInt(TEXT("r.DynamicGlobalIlluminationMethod"), 1);
			ScopedRt.OverrideInt(TEXT("r.Lumen.HardwareRayTracing.HitLighting.Allowed"), 1);
			ScopedRt.OverrideInt(TEXT("r.Lumen.Reflections.HardwareRayTracing.HitLighting"), 1);
			const FADOLumenLightingHazardsReport ReflHitLightRep = Sub->AuditLumenAndRayTracingSceneHazards(World);
			TestTrue(TEXT("r.Lumen.Reflections.HardwareRayTracing.HitLighting==1 activates bLumenHitLightingActive under Lumen GI"),
				ReflHitLightRep.bLumenHitLightingActive);
		}

		// Single-light capsule leak scan with AvoidSelfIntersectionTraceDistance==0 + Spot RT CVar + MegaLights DefaultShadowMethod=VSM
		TStrongObjectPtr<UMaterial> SssMat(NewObject<UMaterial>(GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_WB_SssMat")), RF_Transient));
		SssMat->SetShadingModel(MSM_TwoSidedFoliage);

		AActor* FoliageActor = World->SpawnActor<AActor>();
		UStaticMeshComponent* FoliageComp = NewObject<UStaticMeshComponent>(FoliageActor, TEXT("WorldFoliage"));
		FoliageComp->SetStaticMesh(CubeMesh);
		FoliageComp->SetMaterial(0, SssMat.Get());
		FoliageComp->SetWorldLocation(FVector(3000.0, 0.0, 0.0));
		FoliageActor->SetRootComponent(FoliageComp);
		FoliageComp->RegisterComponent();

		AActor* SpotActor = World->SpawnActor<AActor>();
		USpotLightComponent* SpotComp = NewObject<USpotLightComponent>(SpotActor, TEXT("WaveBSpot"));
		SpotComp->SourceLength = 60.0f;
		SpotComp->AttenuationRadius = 300.0f;
		SpotComp->CastShadows = true;
		SpotComp->bAllowMegaLights = true;
		SpotComp->MegaLightsShadowMethod = EMegaLightsShadowMethod::Default;
		SpotComp->CastRaytracedShadow = ECastRayTracedShadow::Enabled;
		SpotActor->SetRootComponent(SpotComp);
		SpotComp->RegisterComponent();
		World->SendAllEndOfFrameUpdates();

		{
			ADO_NS::FScopedIntCVarOverrides ScopedLt(false);
			ADOTestHelpers::FScopedFloatCVarOverrides ScopedLtFloat;
			ScopedLt.OverrideInt(TEXT("r.RayTracing"), 1);
			ScopedLt.OverrideInt(TEXT("r.RayTracing.Enable"), 1);
			ScopedLt.OverrideInt(TEXT("r.RayTracing.Shadows.Supported"), 1);
			ScopedLt.OverrideInt(TEXT("r.RayTracing.Shadows.Lights.Spot"), 1);
			ScopedLt.OverrideInt(TEXT("r.MegaLights.EnableForProject"), 0);
			ScopedLtFloat.OverrideFloat(TEXT("r.RayTracing.Shadows.AvoidSelfIntersectionTraceDistance"), 0.0f);

			const FADOLumenLightingHazardsReport SpotLeakRep = Sub->AuditLumenAndRayTracingSceneHazards(SpotComp);
			TestEqual(TEXT("Single-light audit detects capsule leak via world SSS material even when AvoidSelfIntersect==0"),
				SpotLeakRep.RtShadowCapsuleLeakLightCount, 1);

			ScopedLt.OverrideInt(TEXT("r.RayTracing.Shadows.Lights.Spot"), 0);
			const FADOLumenLightingHazardsReport SpotOffRep = Sub->AuditLumenAndRayTracingSceneHazards(SpotComp);
			TestEqual(TEXT("r.RayTracing.Shadows.Lights.Spot==0 suppresses classic RT shadows on SpotLight"),
				SpotOffRep.RtShadowCapsuleLeakLightCount, 0);

			// MegaLights active + r.MegaLights.DefaultShadowMethod==1 (VSM) -> EMegaLightsShadowMethod::Default uses VSM -> distant thrash detected!
			ScopedLt.OverrideInt(TEXT("r.MegaLights.Supported"), 1);
			ScopedLt.OverrideInt(TEXT("r.MegaLights.Allowed"), 1);
			ScopedLt.OverrideInt(TEXT("r.MegaLights.EnableForProject"), 1);
			ScopedLt.OverrideInt(TEXT("r.MegaLights.DefaultShadowMethod"), 1);
			ScopedLt.OverrideInt(TEXT("r.Shadow.Virtual.Enable"), 1);
			ScopedLt.OverrideInt(TEXT("r.Shadow.Virtual.ProjectEnabled"), 1);
			ScopedLt.OverrideInt(TEXT("r.Shadow.Virtual.Cache"), 1);
			ScopedLt.OverrideInt(TEXT("r.Shadow.Virtual.MarkPixelPagesMipModeLocal"), 0);
			ScopedLt.OverrideInt(TEXT("r.Shadow.Virtual.DistantLightMode"), 1);
			ScopedLt.OverrideInt(TEXT("r.Shadow.Virtual.MaxDistantUpdatePerFrame"), 1);
			const FADOLumenLightingHazardsReport MlVsmRep = Sub->AuditLumenAndRayTracingSceneHazards(SpotComp);
			TestEqual(TEXT("MegaLights DefaultShadowMethod==1 resolves Default light to VSM (catches distant thrash)"),
				MlVsmRep.VsmDistantPointLightThrashCount, 1);
		}
	}

	// 5. LevelGrounding fixes:
	//    (a) Non-mesh USplineComponent extending to Z=-50 & unassigned UStaticMeshComponent do NOT corrupt Bounds.Min.Z
	//    (b) Actor-less floor component (GetOwner()==nullptr, like BSP UModelComponent) is accepted as a valid support floor
	//    (c) Auto-discovery excludes Editor-labeled "Floor" actor whose internal GetName() has no "floor"
	{
		FPreviewScene::ConstructionValues GroundCV;
		GroundCV.SetTransactional(false);
		GroundCV.SetCreatePhysicsScene(true);
		FPreviewScene GroundScene(GroundCV);
		UWorld* GroundWorld = GroundScene.GetWorld();
		TestNotNull(TEXT("LevelGrounding preview world valid"), GroundWorld);
		if (!GroundWorld) return false;

		UStaticMesh* CubeMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
		TestNotNull(TEXT("Engine Cube loaded for LevelGrounding"), CubeMesh);
		if (!CubeMesh) return false;

		// Actor-less floor registered directly in GroundWorld (GetOwner() == nullptr, simulating BSP UModelComponent!)
		UStaticMeshComponent* ActorlessFloor = NewObject<UStaticMeshComponent>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UStaticMeshComponent::StaticClass(), TEXT("ActorlessBspLikeFloor")),
			RF_Transient);
		ActorlessFloor->SetStaticMesh(CubeMesh);
		ActorlessFloor->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		ActorlessFloor->SetCollisionResponseToAllChannels(ECR_Block);
		GroundScene.AddComponent(ActorlessFloor, FTransform(FQuat::Identity, FVector(0.0, 0.0, -50.0), FVector(20.0, 20.0, 1.0))); // top face at Z = 0

		// Grounded prop at Z=0 carrying a USplineComponent extending down to Z=-60 cm -> MUST PASS (not false-sunk!)
		AActor* GroundedWithSpline = GroundWorld->SpawnActor<AActor>();
		UDynamicMeshComponent* MeshComp = ADOTestHelpers::AttachCylinder(GroundedWithSpline, TEXT("CampfireMesh"), 20.0, 0.0, 50.0, true);
		USplineComponent* SplineComp = NewObject<USplineComponent>(GroundedWithSpline, TEXT("FxPathSpline"));
		SplineComp->ClearSplinePoints(false);
		SplineComp->AddSplinePoint(FVector(0.0, 0.0, -60.0), ESplineCoordinateSpace::Local, false);
		SplineComp->AddSplinePoint(FVector(0.0, 0.0, 40.0), ESplineCoordinateSpace::Local, true);
		SplineComp->SetupAttachment(MeshComp);
		SplineComp->RegisterComponent();

		const FADOLevelGroundingReport GroundedRep = Sub->RunLevelGroundingDataOptics(
			{ GroundedWithSpline }, 15.0f, 25.0f, 200.0f, TEXT(""), GroundWorld);
		TestTrue(FString::Printf(TEXT("Grounded actor with deep USplineComponent over actor-less floor passes (%s)"), *GroundedRep.SummaryLog),
			GroundedRep.bPassed);
		TestEqual(TEXT("Actor-less floor accepted (UnsupportedActorCount == 0)"), GroundedRep.UnsupportedActorCount, 0);
		TestEqual(TEXT("Deep USplineComponent does not cause false SunkActorCount"), GroundedRep.SunkActorCount, 0);

		// Floating prop at Z=+50 cm carrying an unassigned empty UStaticMeshComponent at Z=0 -> MUST FAIL as floating!
		AActor* FloatingWithEmptySmc = GroundWorld->SpawnActor<AActor>();
		UDynamicMeshComponent* FloatMesh = ADOTestHelpers::AttachCylinder(FloatingWithEmptySmc, TEXT("FloatingCrate"), 20.0, 50.0, 100.0, true);
		UStaticMeshComponent* EmptySmc = NewObject<UStaticMeshComponent>(FloatingWithEmptySmc, TEXT("EmptySlotComp"));
		EmptySmc->SetStaticMesh(nullptr);
		EmptySmc->SetWorldLocation(FVector(0.0, 0.0, 0.0));
		EmptySmc->SetupAttachment(FloatMesh);
		EmptySmc->RegisterComponent();

		const FADOLevelGroundingReport FloatRep = Sub->RunLevelGroundingDataOptics(
			{ FloatingWithEmptySmc }, 15.0f, 25.0f, 200.0f, TEXT(""), GroundWorld);
		TestFalse(FString::Printf(TEXT("Floating actor with empty UStaticMeshComponent at Z=0 fails grounding (%s)"), *FloatRep.SummaryLog),
			FloatRep.bPassed);
		TestEqual(TEXT("Floating actor with empty UStaticMeshComponent counted as floating"), FloatRep.FloatingActorCount, 1);
		TestTrue(FString::Printf(TEXT("Floating gap > 400 mm (actual=%.1f mm)"), FloatRep.WorstFloatingGapMm),
			FloatRep.WorstFloatingGapMm > 400.0f);

		// Auto-discovery excludes OFPA/Editor-labeled "MainLevel_Floor" while STILL auditing normal props
		// whose labels merely contain "ground"/"floor" as substrings ("Background_Rock", "FloorLamp").
#if WITH_EDITOR
		AActor* LabeledFloorActor = GroundWorld->SpawnActor<AActor>();
		LabeledFloorActor->SetActorLabel(TEXT("MainLevel_Floor"));
		UStaticMeshComponent* LabeledFloorSmc = NewObject<UStaticMeshComponent>(LabeledFloorActor, TEXT("PlaneMesh"));
		LabeledFloorSmc->SetStaticMesh(CubeMesh);
		LabeledFloorActor->SetRootComponent(LabeledFloorSmc);
		LabeledFloorActor->SetActorLocation(FVector(0.0, 5000.0, -500.0));
		LabeledFloorSmc->RegisterComponent();

		AActor* NumberedFloorActor = GroundWorld->SpawnActor<AActor>();
		NumberedFloorActor->SetActorLabel(TEXT("Floor2"));
		UStaticMeshComponent* NumberedFloorSmc = NewObject<UStaticMeshComponent>(NumberedFloorActor, TEXT("PlaneMesh2"));
		NumberedFloorSmc->SetStaticMesh(CubeMesh);
		NumberedFloorActor->SetRootComponent(NumberedFloorSmc);
		NumberedFloorActor->SetActorLocation(FVector(0.0, 6000.0, -500.0));
		NumberedFloorSmc->RegisterComponent();

		AActor* BackgroundRockActor = GroundWorld->SpawnActor<AActor>();
		BackgroundRockActor->SetActorLabel(TEXT("Background_Rock"));
		UStaticMeshComponent* BgRockSmc = NewObject<UStaticMeshComponent>(BackgroundRockActor, TEXT("RockMesh"));
		BgRockSmc->SetStaticMesh(CubeMesh);
		BackgroundRockActor->SetRootComponent(BgRockSmc);
		BackgroundRockActor->SetActorLocation(FVector(50.0, 50.0, 50.0));
		BgRockSmc->RegisterComponent();

		AActor* FloorLampActor = GroundWorld->SpawnActor<AActor>();
		FloorLampActor->SetActorLabel(TEXT("FloorLamp2"));
		UStaticMeshComponent* LampSmc = NewObject<UStaticMeshComponent>(FloorLampActor, TEXT("LampMesh"));
		LampSmc->SetStaticMesh(CubeMesh);
		FloorLampActor->SetRootComponent(LampSmc);
		FloorLampActor->SetActorLocation(FVector(-50.0, 50.0, 50.0));
		LampSmc->RegisterComponent();

		const FADOLevelGroundingReport AutoRep = Sub->RunLevelGroundingDataOptics(
			{}, 15.0f, 25.0f, 200.0f, TEXT(""), GroundWorld);
		bool bAuditedLabeledFloor = false;
		bool bAuditedNumberedFloor = false;
		bool bAuditedBgRock = false;
		bool bAuditedFloorLamp = false;
		for (const FADOLevelGroundedActorMetric& M : AutoRep.ActorMetrics)
		{
			if (M.ActorName == LabeledFloorActor->GetName()) bAuditedLabeledFloor = true;
			if (M.ActorName == NumberedFloorActor->GetName()) bAuditedNumberedFloor = true;
			if (M.ActorName == BackgroundRockActor->GetName()) bAuditedBgRock = true;
			if (M.ActorName == FloorLampActor->GetName()) bAuditedFloorLamp = true;
		}
		TestFalse(TEXT("Auto-discovery excludes Editor-labeled 'MainLevel_Floor' actor"), bAuditedLabeledFloor);
		TestFalse(TEXT("Auto-discovery excludes UE-duplicated 'Floor2' actor"), bAuditedNumberedFloor);
		TestTrue(TEXT("Auto-discovery still audits 'Background_Rock' prop"), bAuditedBgRock);
		TestTrue(TEXT("Auto-discovery still audits 'FloorLamp2' prop"), bAuditedFloorLamp);
#endif
	}

	// 6. LocomotionVat fixes:
	//    (a) LeaderPoseComponent follower drives leader cleanly (no false FROZEN_LOCOMOTION_OR_VAT)
	//    (b) bEnableAnimation==false temporarily animates & restores bEnableAnimation==false
	//    (c) OptionalAnimationAsset->RateScale scales PhaseDt (2.0x RateScale doubles FootHorizontalSlideCmPerSec!)
	{
		const TArray<ADOPoseTestHelpers::FBoneDef> FootBones = {
			{ TEXT("root"),   INDEX_NONE, FTransform::Identity },
			{ TEXT("foot_l"), 0,          FTransform(FVector(0.0, 0.0, 0.0)) }
		};
		TStrongObjectPtr<USkeletalMesh> FootMesh(ADOPoseTestHelpers::BuildSkeletonOnlyMesh(TEXT("ADO_WB_FootSkel"), FootBones, 1));
		TStrongObjectPtr<UAnimSequence> SlideAnim(NewObject<UAnimSequence>(GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UAnimSequence::StaticClass(), TEXT("ADO_WB_FootSlideAnim")), RF_Transient));
		SlideAnim->SetSkeleton(FootMesh->GetSkeleton());
		SlideAnim->BoneCompressionSettings = FAnimationUtils::GetDefaultAnimationBoneCompressionSettings();
		SlideAnim->CurveCompressionSettings = FAnimationUtils::GetDefaultAnimationCurveCompressionSettings();
		SlideAnim->VariableFrameStrippingSettings = FAnimationUtils::GetDefaultVariableFrameStrippingSettings();
		{
			IAnimationDataController& Ctrl = SlideAnim->GetController();
			Ctrl.OpenBracket(FText::FromString(TEXT("ADO_WB_InitSlideAnim")), false);
			Ctrl.InitializeModel();
			Ctrl.SetFrameRate(FFrameRate(30, 1), false);
			Ctrl.SetNumberOfFrames(FFrameNumber(30), false); // 1.0s sequence
			Ctrl.AddBoneCurve(FName(TEXT("root")), false);
			Ctrl.AddBoneCurve(FName(TEXT("foot_l")), false);
			TArray<FVector3f> RootPos, FootPos;
			TArray<FQuat4f> Rots;
			TArray<FVector3f> Scls;
			for (int32 f = 0; f <= 30; ++f)
			{
				const float Alpha = static_cast<float>(f) / 30.0f;
				// Move both root (triangle is skinned to root in BuildSkeletonOnlyMesh) & foot_l laterally 30 cm over 1.0s -> 30 cm/s at RateScale=1, 60 cm/s at RateScale=2!
				RootPos.Add(FVector3f(30.0f * Alpha, 0.0f, 0.0f));
				FootPos.Add(FVector3f(0.0f, 0.0f, 0.0f));
				Rots.Add(FQuat4f::Identity);
				Scls.Add(FVector3f::OneVector);
			}
			Ctrl.SetBoneTrackKeys(FName(TEXT("root")), RootPos, Rots, Scls, false);
			Ctrl.SetBoneTrackKeys(FName(TEXT("foot_l")), FootPos, Rots, Scls, false);
			Ctrl.NotifyPopulated();
			Ctrl.CloseBracket(false);
			FAssetCompilingManager::Get().FinishAllCompilation();
		}

		AActor* CharActor = World->SpawnActor<AActor>();
		USkeletalMeshComponent* LeaderComp = NewObject<USkeletalMeshComponent>(CharActor, TEXT("LeaderBody"));
		LeaderComp->SetSkeletalMesh(FootMesh.Get());
		LeaderComp->bEnableAnimation = false; // Verify bEnableAnimation==false is temporarily enabled & restored!
		CharActor->SetRootComponent(LeaderComp);
		LeaderComp->RegisterComponent();

		USkeletalMeshComponent* FollowerComp = NewObject<USkeletalMeshComponent>(CharActor, TEXT("FollowerOutfit"));
		FollowerComp->SetSkeletalMesh(FootMesh.Get());
		FollowerComp->SetLeaderPoseComponent(LeaderComp);
		FollowerComp->SetupAttachment(LeaderComp);
		FollowerComp->RegisterComponent();

		SlideAnim->RateScale = 1.0f;
		const FADOLocomotionVatReport Rate1Rep = Sub->RunLocomotionVatDataOptics(
			FollowerComp, SlideAnim.Get(), 8, 1.0f, 2.0f, 250.0f, 45.0f);
		TestFalse(TEXT("Follower component with bEnableAnimation=false leader detects real motion (not frozen)"),
			Rate1Rep.bDetectedFrozenMotion);
		TestFalse(TEXT("LeaderComp->bEnableAnimation restored to false after audit"),
			static_cast<bool>(LeaderComp->bEnableAnimation));
		TestTrue(FString::Printf(TEXT("RateScale=1.0 foot slide ~30 cm/s (actual=%.1f, %s)"),
			Rate1Rep.PeakFootSlideCmPerSec, *Rate1Rep.SummaryLog),
			Rate1Rep.PeakFootSlideCmPerSec >= 24.0f && Rate1Rep.PeakFootSlideCmPerSec <= 36.0f);

		SlideAnim->RateScale = 2.0f;
		const FADOLocomotionVatReport Rate2Rep = Sub->RunLocomotionVatDataOptics(
			FollowerComp, SlideAnim.Get(), 8, 1.0f, 2.0f, 250.0f, 45.0f);
		TestTrue(FString::Printf(TEXT("RateScale=2.0 doubles foot slide to ~60 cm/s & flags FOOT_SKATE_SLIP (actual=%.1f, %s)"),
			Rate2Rep.PeakFootSlideCmPerSec, *Rate2Rep.SummaryLog),
			Rate2Rep.bDetectedFootSkate && Rate2Rep.PeakFootSlideCmPerSec >= 50.0f);

		// RateScale == 0.0f must fall back to 1.0x scrub speed (not 1e-3 -> 1000x stretched time suppressing foot slide!)
		SlideAnim->RateScale = 0.0f;
		const FADOLocomotionVatReport Rate0Rep = Sub->RunLocomotionVatDataOptics(
			FollowerComp, SlideAnim.Get(), 8, 1.0f, 2.0f, 250.0f, 45.0f);
		TestTrue(FString::Printf(TEXT("RateScale=0.0 falls back to 1.0x scrub speed (~30 cm/s, not suppressed to ~0.03 cm/s; actual=%.1f)"),
			Rate0Rep.PeakFootSlideCmPerSec),
			Rate0Rep.PeakFootSlideCmPerSec >= 24.0f && Rate0Rep.PeakFootSlideCmPerSec <= 36.0f);
	}

	// 7. DeformationDiff: reindexed same-vertex-count identical meshes must use BaseCloud (0 mm, PASS), not blind 1:1 pairing!
	{
		AActor* BaseA = World->SpawnActor<AActor>();
		UDynamicMeshComponent* BaseComp = ADOTestHelpers::AttachCylinder(BaseA, TEXT("BaseCylOrder"), 18.0, 0.0, 100.0, true);

		AActor* ReidxA = World->SpawnActor<AActor>();
		UDynamicMeshComponent* ReidxComp = NewObject<UDynamicMeshComponent>(ReidxA, TEXT("ReindexedCylOrder"));
		if (UMaterialInterface* BasicMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial")))
		{
			ReidxComp->SetMaterial(0, BasicMat);
		}
		ReidxA->SetRootComponent(ReidxComp);
		ReidxComp->RegisterComponent();

		if (const UE::Geometry::FDynamicMesh3* SrcDM = BaseComp->GetMesh())
		{
			if (UE::Geometry::FDynamicMesh3* DstDM = ReidxComp->GetMesh())
			{
				DstDM->Clear();
				DstDM->EnableVertexNormals(FVector3f::UnitZ());
				TArray<int32> SrcVids;
				for (int32 Vid : SrcDM->VertexIndicesItr()) SrcVids.Add(Vid);
				TMap<int32, int32> SrcToDst;
				for (int32 i = SrcVids.Num() - 1; i >= 0; --i)
				{
					const int32 SV = SrcVids[i];
					const int32 DV = DstDM->AppendVertex(SrcDM->GetVertex(SV));
					if (SrcDM->HasVertexNormals()) DstDM->SetVertexNormal(DV, SrcDM->GetVertexNormal(SV));
					SrcToDst.Add(SV, DV);
				}
				for (int32 Tid : SrcDM->TriangleIndicesItr())
				{
					const UE::Geometry::FIndex3i Tri = SrcDM->GetTriangle(Tid);
					DstDM->AppendTriangle(SrcToDst[Tri.A], SrcToDst[Tri.B], SrcToDst[Tri.C]);
				}
				ReidxComp->NotifyMeshUpdated();
			}
		}

		const FADOSurfaceDeformationDiffReport ReidxRep = Sub->CompareMeshSurfaceDeformationOptics(
			BaseComp, ReidxComp, FVector::ZeroVector, 0.0f, 1.0f, 0.0f, 128);
		TestTrue(FString::Printf(TEXT("Reindexed same-vertex-count identical cylinder passes with ~0 mm displacement (peak=%.3f mm, %s)"),
			ReidxRep.PeakDisplacementMm, *ReidxRep.SummaryLog),
			ReidxRep.bPassed && ReidxRep.PeakDisplacementMm <= 0.25f);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADO_FullBugHuntWave1And2RegressionsTest,
	"AgentDataOptics.Regressions.FullBugHuntWave1And2",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADO_FullBugHuntWave1And2RegressionsTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("AgentDataOpticsSubsystem valid"), Sub);
	if (!Sub) return false;

	// 1. Wave 2 #66: Every FVector/FRotator UFUNCTION parameter with CPP_Default_* metadata on
	//    UAgentDataOpticsSubsystem must have a non-empty default string (so UE 5.9 Native MCP JSON Schema
	//    never promotes optional FVector::ZeroVector / FRotator::ZeroRotator params into required args!).
	{
		int32 CheckedVectorRotatorDefaults = 0;
		for (TFieldIterator<UFunction> FuncIt(UAgentDataOpticsSubsystem::StaticClass(), EFieldIteratorFlags::ExcludeSuper); FuncIt; ++FuncIt)
		{
			const UFunction* Fn = *FuncIt;
			if (!Fn || !Fn->HasAnyFunctionFlags(FUNC_BlueprintCallable)) continue;
			for (TFieldIterator<FStructProperty> PropIt(Fn); PropIt; ++PropIt)
			{
				const FStructProperty* SP = *PropIt;
				if (!SP || SP->HasAnyPropertyFlags(CPF_ReturnParm | CPF_OutParm)) continue;
				const FName StructName = SP->Struct ? SP->Struct->GetFName() : NAME_None;
				if (StructName != NAME_Vector && StructName != NAME_Rotator && StructName != NAME_Vector2D) continue;
				const FName MetaKey(*FString::Printf(TEXT("CPP_Default_%s"), *SP->GetName()));
				if (Fn->HasMetaData(MetaKey))
				{
					const FString DefaultStr = Fn->GetMetaData(MetaKey);
					TestFalse(
						FString::Printf(TEXT("%s::%s CPP_Default metadata must be non-empty (avoids UE 5.9 MCP required-param bug)"), *Fn->GetName(), *SP->GetName()),
						DefaultStr.IsEmpty());
					++CheckedVectorRotatorDefaults;
				}
			}
		}
		TestTrue(TEXT("Verified >= 9 FVector/FRotator CPP_Default_* metadata entries on UAgentDataOpticsSubsystem"),
			CheckedVectorRotatorDefaults >= 9);
	}

	// 2. Wave 2 #40: DisplacedVolumeCm3 exact analytical pyramid volume (10x10 cm square base lifted +6 cm at center = 200.0 cm^3)
	{
		FPreviewScene::ConstructionValues CV;
		CV.SetTransactional(false);
		CV.SetCreatePhysicsScene(false);
		FPreviewScene Scene(CV);
		UWorld* World = Scene.GetWorld();
		TestNotNull(TEXT("Deform pyramid preview world valid"), World);
		if (!World) return false;

		auto SpawnPyramidMesh = [&](const TCHAR* CompName, float CenterZ) -> UDynamicMeshComponent*
		{
			AActor* Act = World->SpawnActor<AActor>();
			UDynamicMeshComponent* DMC = NewObject<UDynamicMeshComponent>(Act, CompName);
			if (UMaterialInterface* BasicMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial")))
			{
				DMC->SetMaterial(0, BasicMat);
			}
			Act->SetRootComponent(DMC);
			DMC->RegisterComponent();
			if (UE::Geometry::FDynamicMesh3* DM = DMC->GetMesh())
			{
				DM->Clear();
				DM->EnableVertexNormals(FVector3f::UnitZ());
				const int32 V0 = DM->AppendVertex(FVector3d(-5.0, -5.0, 0.0));
				const int32 V1 = DM->AppendVertex(FVector3d(+5.0, -5.0, 0.0));
				const int32 V2 = DM->AppendVertex(FVector3d(+5.0, +5.0, 0.0));
				const int32 V3 = DM->AppendVertex(FVector3d(-5.0, +5.0, 0.0));
				const int32 VC = DM->AppendVertex(FVector3d(0.0, 0.0, CenterZ));
				// CW winding in UE LH so Cross(P2-P0, P1-P0) points +Z
				DM->AppendTriangle(V0, VC, V1);
				DM->AppendTriangle(V1, VC, V2);
				DM->AppendTriangle(V2, VC, V3);
				DM->AppendTriangle(V3, VC, V0);
				for (int32 Vid : DM->VertexIndicesItr())
				{
					DM->SetVertexNormal(Vid, FVector3f::UnitZ());
				}
			}
			DMC->NotifyMeshUpdated();
			return DMC;
		};

		UDynamicMeshComponent* FlatBase = SpawnPyramidMesh(TEXT("PyramidFlatBase"), 0.0f);
		UDynamicMeshComponent* RaisedApex = SpawnPyramidMesh(TEXT("PyramidRaisedApex"), 6.0f);
		const FADOSurfaceDeformationDiffReport VolRep = Sub->CompareMeshSurfaceDeformationOptics(
			FlatBase, RaisedApex, FVector(0.0, 0.0, 3.0), 0.0f, 1.0f, 0.0f, 128);
		TestTrue(FString::Printf(TEXT("Analytical pyramid DisplacedVolumeCm3 within [195, 205] cm^3 (actual=%.2f, %s)"),
			VolRep.DisplacedVolumeCm3, *VolRep.SummaryLog),
			VolRep.DisplacedVolumeCm3 >= 195.0f && VolRep.DisplacedVolumeCm3 <= 205.0f);
	}

	// 3. Wave 2 #57 & #60: Lumen Reflections.Allow=0 suppresses Hazard 2 & multi-slot -NullRHI card-sharing opt-out!
	{
		FPreviewScene::ConstructionValues CV;
		CV.SetTransactional(false);
		CV.SetCreatePhysicsScene(false);
		FPreviewScene Scene(CV);
		UWorld* World = Scene.GetWorld();
		TestNotNull(TEXT("Lumen regression preview world valid"), World);
		if (!World) return false;

		TStrongObjectPtr<UStaticMesh> TwoSlotNaniteSM(NewObject<UStaticMesh>(
			GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), TEXT("ADO_W2Reg_TwoSlotNanite")), RF_Transient));
		TwoSlotNaniteSM->GetNaniteSettings().bEnabled = true;

		TStrongObjectPtr<UMaterial> CpdOnlyMat(NewObject<UMaterial>(
			GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_W2Reg_CpdOnlyMat")), RF_Transient));
		{
			UMaterialExpressionVectorParameter* VP = NewObject<UMaterialExpressionVectorParameter>(CpdOnlyMat.Get());
			VP->bUseCustomPrimitiveData = true;
			VP->PrimitiveDataIndex = 0;
			CpdOnlyMat->GetExpressionCollection().AddExpression(VP);
			CpdOnlyMat->GetEditorOnlyData()->BaseColor.Connect(0, VP);
			CpdOnlyMat->UpdateCachedExpressionData();
		}

		TStrongObjectPtr<UMaterial> OptOutWpMat(NewObject<UMaterial>(
			GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_W2Reg_OptOutWpMat")), RF_Transient));
		{
			UMaterialExpressionActorPositionWS* AP = NewObject<UMaterialExpressionActorPositionWS>(OptOutWpMat.Get());
			OptOutWpMat->GetExpressionCollection().AddExpression(AP);
			OptOutWpMat->GetEditorOnlyData()->BaseColor.Connect(0, AP);
			OptOutWpMat->UpdateCachedExpressionData();
		}

		TStrongObjectPtr<UMaterial> MaskedMat(NewObject<UMaterial>(
			GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_W2Reg_MaskedMat")), RF_Transient));
		MaskedMat->BlendMode = BLEND_Masked;
		MaskedMat->UpdateCachedExpressionData();

		TwoSlotNaniteSM->GetStaticMaterials().Add(FStaticMaterial(CpdOnlyMat.Get(), TEXT("Slot0_CPD")));
		TwoSlotNaniteSM->GetStaticMaterials().Add(FStaticMaterial(OptOutWpMat.Get(), TEXT("Slot1_ActorPosOptOut")));

		AActor* MultiSlotActor = World->SpawnActor<AActor>();
		UStaticMeshComponent* MultiSlotComp = NewObject<UStaticMeshComponent>(MultiSlotActor, TEXT("MultiSlotNaniteComp"));
		MultiSlotComp->SetStaticMesh(TwoSlotNaniteSM.Get());
		MultiSlotComp->SetMaterial(0, CpdOnlyMat.Get());
		MultiSlotComp->SetMaterial(1, OptOutWpMat.Get());
		MultiSlotActor->SetRootComponent(MultiSlotComp);
		MultiSlotComp->RegisterComponent();

		AActor* MaskedActor = World->SpawnActor<AActor>();
		UStaticMeshComponent* MaskedComp = NewObject<UStaticMeshComponent>(MaskedActor, TEXT("MaskedRefractionComp"));
		MaskedComp->SetStaticMesh(TwoSlotNaniteSM.Get());
		MaskedComp->SetMaterial(0, MaskedMat.Get());
		MaskedComp->SetMaterial(1, MaskedMat.Get());
		MaskedActor->SetRootComponent(MaskedComp);
		MaskedComp->RegisterComponent();

		ADO_NS::FScopedIntCVarOverrides ScopedLumen(false);
		ScopedLumen.OverrideInt(TEXT("r.DynamicGlobalIlluminationMethod"), 1);
		ScopedLumen.OverrideInt(TEXT("r.ReflectionMethod"), 1);
		ScopedLumen.OverrideInt(TEXT("r.Lumen.DiffuseIndirect.Allow"), 1);
		ScopedLumen.OverrideInt(TEXT("r.Lumen.Reflections.Allow"), 0);
		ScopedLumen.OverrideInt(TEXT("r.RayTracing"), 1);
		ScopedLumen.OverrideInt(TEXT("r.RayTracing.Enable"), 1);
		ScopedLumen.OverrideInt(TEXT("r.Lumen.HardwareRayTracing"), 1);
		ScopedLumen.OverrideInt(TEXT("r.Lumen.HardwareRayTracing.HitLighting.Allowed"), 1);
		ScopedLumen.OverrideInt(TEXT("r.Lumen.HardwareRayTracing.LightingMode"), 2);
		ScopedLumen.OverrideInt(TEXT("r.Lumen.Reflections.HardwareRayTracing.Translucent.Refraction.EnableForProject"), 1);
		ScopedLumen.OverrideInt(TEXT("r.Lumen.Reflections.HardwareRayTracing.Translucent.MaxRefractionBounces"), 1);
		ScopedLumen.OverrideInt(TEXT("r.Nanite"), 1);
		ScopedLumen.OverrideInt(TEXT("r.Nanite.ProjectEnabled"), 1);
		ScopedLumen.OverrideInt(TEXT("r.LumenScene.SurfaceCache.AllowCardSharing"), 1);
		ScopedLumen.OverrideInt(TEXT("r.LumenScene.SurfaceCache.DetectCardSharingCompatibility"), 1);
		ScopedLumen.OverrideInt(TEXT("r.LumenScene.SurfaceCache.CullUndergroundTexels"), 0);

		const FADOLumenLightingHazardsReport ReflOffRep = Sub->AuditLumenAndRayTracingSceneHazards(World);
		TestFalse(TEXT("r.Lumen.Reflections.Allow==0 suppresses LUMEN_HWRT_MASKED_REFRACTION_PHANTOM_RAY_RISK"),
			ReflOffRep.bHwrtMaskedRefractionPhantomRayRisk);
		TestEqual(TEXT("Multi-slot Nanite component with Slot 1 ActorPositionWS opt-out does not false-flag UE-313528 under -NullRHI"),
			ReflOffRep.CardSharingCpdCollisionCount, 0);

		// Positive control on the exact same two-slot Nanite fixture: replacing Slot 1 with non-opt-out CpdOnlyMat MUST flag UE-313528!
		MultiSlotComp->SetMaterial(1, CpdOnlyMat.Get());
		const FADOLumenLightingHazardsReport PosCtrlRep = Sub->AuditLumenAndRayTracingSceneHazards(World);
		TestEqual(TEXT("Positive control: same two-slot Nanite component without Slot 1 opt-out flags UE-313528"),
			PosCtrlRep.CardSharingCpdCollisionCount, 1);
		MultiSlotComp->SetMaterial(1, OptOutWpMat.Get());

		ScopedLumen.OverrideInt(TEXT("r.Lumen.Reflections.Allow"), 1);
		const FADOLumenLightingHazardsReport ReflOnRep = Sub->AuditLumenAndRayTracingSceneHazards(World);
		TestTrue(TEXT("r.Lumen.Reflections.Allow==1 enables LUMEN_HWRT_MASKED_REFRACTION_PHANTOM_RAY_RISK"),
			ReflOnRep.bHwrtMaskedRefractionPhantomRayRisk);
	}

	// 4. Wave 2 #64: UMG/HUD contrast audit catches low-contrast text on semi-translucent (A=90) dark panels!
	{
		const int32 W = 320;
		const int32 H = 180;
		TArray<FColor> Pixels;
		Pixels.Init(FColor(0, 0, 0, 0), W * H);
		auto FillRect = [&](int32 X0, int32 Y0, int32 X1, int32 Y1, FColor Col)
		{
			for (int32 y = Y0; y < Y1; ++y)
			{
				for (int32 x = X0; x < X1; ++x)
				{
					Pixels[y * W + x] = Col;
				}
			}
		};
		// Semi-translucent dark panel (A = 90 in [64, 120)) with low-contrast dark-gray text bars
		FillRect(60, 40, 260, 140, FColor(28, 30, 36, 90));
		for (int32 Row = 0; Row < 3; ++Row)
		{
			const int32 Y0 = 56 + Row * 24;
			for (int32 ColIdx = 0; ColIdx < 4; ++ColIdx)
			{
				const int32 X0 = 80 + ColIdx * 42;
				FillRect(X0, Y0, X0 + 28, Y0 + 10, FColor(44, 46, 52, 255));
			}
		}
		const ADO_NS::FUmgHudOpticsReport HudRep = ADO_NS::RunUmgHudBufferDataOptics(
			Pixels, W, H, nullptr, 0.005f, 3.0f, 2.0f, TEXT(""), false);
		TestFalse(TEXT("Low-contrast text on A=90 semi-translucent panel fails HUD audit"), HudRep.bPassed);
		TestTrue(FString::Printf(TEXT("Low-contrast text on A=90 semi-translucent panel sets bDetectedLowInternalTextContrast (%s)"), *HudRep.SummaryLog),
			HudRep.bDetectedLowInternalTextContrast);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADORealAssetFixesChildActorsTreadmillTest,
	"AgentDataOptics.RealAssetFixes.ChildActorsTreadmillAndNotifies",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADORealAssetFixesChildActorsTreadmillTest::RunTest(const FString& Parameters)
{
	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("Preview world valid"), World);
	if (!World) return false;

	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("AgentDataOpticsSubsystem available"), Sub);
	if (!Sub) return false;

	// 1. Attached child actors (standard modular armor/weapon pattern) must be discovered by
	//    CollectActorHierarchyPrimitiveComponents, MultiComponent, LumenLookdev, and ContourSymmetry,
	//    while hidden child actors remain excluded.
	{
		AActor* ParentActor = World->SpawnActor<AActor>();
		UDynamicMeshComponent* BodyComp = ADOTestHelpers::AttachCylinder(ParentActor, TEXT("BodyRoot"), 14.0, 0.0, 140.0, true);

		AActor* ChildArmorActor = World->SpawnActor<AActor>();
		UDynamicMeshComponent* ArmorComp = ADOTestHelpers::AttachCylinder(ChildArmorActor, TEXT("ArmorChild"), 16.5, 40.0, 120.0, true);
		ChildArmorActor->AttachToActor(ParentActor, FAttachmentTransformRules::KeepRelativeTransform);
		ChildArmorActor->SetActorRelativeLocation(FVector(0.0, -5.0, 0.0));

		AActor* HiddenChildActor = World->SpawnActor<AActor>();
		ADOTestHelpers::AttachCylinder(HiddenChildActor, TEXT("HiddenChild"), 18.0, 0.0, 140.0, true);
		HiddenChildActor->AttachToActor(ParentActor, FAttachmentTransformRules::KeepRelativeTransform);
		HiddenChildActor->SetActorHiddenInGame(true);

		TArray<UPrimitiveComponent*> HierarchyPrims;
		ADO_NS::CollectActorHierarchyPrimitiveComponents(ParentActor, HierarchyPrims, /*bIncludeAttachedChildActors=*/true);
		TestEqual(TEXT("CollectActorHierarchyPrimitiveComponents finds parent + visible child (skips hidden child)"), HierarchyPrims.Num(), 2);
		TestTrue(TEXT("Hierarchy includes BodyRoot"), HierarchyPrims.Contains(BodyComp));
		TestTrue(TEXT("Hierarchy includes ArmorChild"), HierarchyPrims.Contains(ArmorComp));

		const FADOActorMultiComponentReport MultiRep = Sub->RunActorMultiComponentDataOptics(ParentActor, 128, true);
		TestEqual(TEXT("MultiComponent finds 2 visible components across attached child actor"), MultiRep.VisibleComponentCount, 2);
		TestEqual(TEXT("MultiComponent evaluates full 8-angle sweep on attached child actor hierarchy"), MultiRep.EvaluatedViewCount, 8);

		const FADOLumenLookdevReport LookRep = Sub->RunLumenLookdevDataOptics(ParentActor, 128);
		TestEqual(TEXT("LumenLookdev evaluates 4 views across attached child actor hierarchy"), LookRep.EvaluatedViewCount, 4);
		TestTrue(TEXT("LumenLookdev captures foreground pixels"), LookRep.ForegroundPixelCount > 0);

		const FADOContourAndSymmetryReport ContRep = Sub->RunContourAndSymmetryDataOptics(ParentActor, 128);
		TestTrue(TEXT("ContourAndSymmetry evaluates attached child actor hierarchy height > 100cm"), ContRep.TotalHeightCm > 100.0f);

		// Verify ClassifyComponentLayerRank uses owner actor label ONLY for attached child actors
		// (never letting a root multi-component actor name like "BP_ArmorKnight" or "BP_FemaleBody" invert ranks!)
		AActor* GenericArmorChild = World->SpawnActor<AActor>();
		GenericArmorChild->SetActorLabel(TEXT("Modular_ChestArmor_Child"));
		UStaticMeshComponent* GenericSmc = NewObject<UStaticMeshComponent>(GenericArmorChild, TEXT("StaticMeshComponent0"));
		GenericArmorChild->SetRootComponent(GenericSmc);
		GenericSmc->RegisterComponent();
		GenericArmorChild->AttachToActor(ParentActor, FAttachmentTransformRules::KeepRelativeTransform);
		TestEqual(TEXT("Generic StaticMeshComponent0 on attached child actor labeled Armor classifies as rank 3"),
			ADO_NS::ClassifyComponentLayerRank(GenericSmc), 3);

		// Negative regression: root actor labeled "BP_ArmorKnight" must NOT promote base CharacterMesh0 to rank 3!
		AActor* RootKnight = World->SpawnActor<AActor>();
		RootKnight->SetActorLabel(TEXT("BP_ArmorKnight"));
		UStaticMeshComponent* BaseCharMesh = NewObject<UStaticMeshComponent>(RootKnight, TEXT("CharacterMesh0"));
		RootKnight->SetRootComponent(BaseCharMesh);
		BaseCharMesh->RegisterComponent();
		TestEqual(TEXT("CharacterMesh0 on root actor BP_ArmorKnight stays rank 0 (never inverted to armor)"),
			ADO_NS::ClassifyComponentLayerRank(BaseCharMesh), 0);

		// Negative regression: LeaderPoseComponent garment on root actor labeled "BP_FemaleBody" must stay rank 2 (not demoted to 0!)
		AActor* RootBodyActor = World->SpawnActor<AActor>();
		RootBodyActor->SetActorLabel(TEXT("BP_FemaleBody"));
		USkeletalMeshComponent* RootSkelLeader = NewObject<USkeletalMeshComponent>(RootBodyActor, TEXT("CharacterMesh0"));
		RootBodyActor->SetRootComponent(RootSkelLeader);
		RootSkelLeader->RegisterComponent();
		USkeletalMeshComponent* GenericFollower = NewObject<USkeletalMeshComponent>(RootBodyActor, TEXT("Slot01"));
		GenericFollower->SetLeaderPoseComponent(RootSkelLeader);
		GenericFollower->SetupAttachment(RootSkelLeader);
		GenericFollower->RegisterComponent();
		TestEqual(TEXT("Generic LeaderPoseComponent follower on root actor BP_FemaleBody stays rank 2"),
			ADO_NS::ClassifyComponentLayerRank(GenericFollower), 2);
	}

	// 2. LocomotionVat: in-place treadmill walk passes residual slip, while erratic foot skate AND
	//    rigid whole-character sliding fail FOOT_SKATE_SLIP; bSuppressNotifyEventDispatch is cleanly restored.
	{
		const TArray<ADOPoseTestHelpers::FBoneDef> WalkBones = {
			{ TEXT("root"),   INDEX_NONE, FTransform::Identity },
			{ TEXT("pelvis"), 0,          FTransform(FVector(0.0, 0.0, 90.0)) },
			{ TEXT("foot_l"), 0,          FTransform(FVector(-10.0, 0.0, 0.0)) },
			{ TEXT("foot_r"), 0,          FTransform(FVector(10.0, 0.0, 0.0)) },
		};
		TStrongObjectPtr<USkeletalMesh> WalkMesh(ADOPoseTestHelpers::BuildSkeletonOnlyMesh(TEXT("ADO_RA_WalkSkel"), WalkBones, 1));

		auto BuildWalkAnim = [&](const TCHAR* AnimName, TFunctionRef<void(float Alpha, FVector3f& OutPelvis, FVector3f& OutFootL, FVector3f& OutFootR)> EvalFn) -> TStrongObjectPtr<UAnimSequence>
		{
			TStrongObjectPtr<UAnimSequence> Seq(NewObject<UAnimSequence>(GetTransientPackage(),
				MakeUniqueObjectName(GetTransientPackage(), UAnimSequence::StaticClass(), FName(AnimName)), RF_Transient));
			Seq->SetSkeleton(WalkMesh->GetSkeleton());
			Seq->BoneCompressionSettings = FAnimationUtils::GetDefaultAnimationBoneCompressionSettings();
			Seq->CurveCompressionSettings = FAnimationUtils::GetDefaultAnimationCurveCompressionSettings();
			Seq->VariableFrameStrippingSettings = FAnimationUtils::GetDefaultVariableFrameStrippingSettings();
			IAnimationDataController& Ctrl = Seq->GetController();
			Ctrl.OpenBracket(FText::FromString(AnimName), false);
			Ctrl.InitializeModel();
			Ctrl.SetFrameRate(FFrameRate(30, 1), false);
			Ctrl.SetNumberOfFrames(FFrameNumber(30), false); // 1.0s clip
			const FName TrackNames[4] = { TEXT("root"), TEXT("pelvis"), TEXT("foot_l"), TEXT("foot_r") };
			for (const FName& TN : TrackNames) Ctrl.AddBoneCurve(TN, false);
			TArray<FVector3f> RootP, PelvP, FLP, FRP;
			TArray<FQuat4f> Rots;
			TArray<FVector3f> Scls;
			for (int32 f = 0; f <= 30; ++f)
			{
				const float Alpha = static_cast<float>(f) / 30.0f;
				FVector3f PPos(0.0f, 0.0f, 90.0f), LPos(-10.0f, 0.0f, 0.0f), RPos(10.0f, 0.0f, 0.0f);
				EvalFn(Alpha, PPos, LPos, RPos);
				// Give root a smooth half-sine vertical bounce (nonzero at Alpha=0.5 too!) so BuildSkeletonOnlyMesh vertices have > 0.5cm displacement even on 3-phase sweeps
				RootP.Add(FVector3f(0.0f, 0.0f, 3.0f * FMath::Sin(Alpha * PI)));
				PelvP.Add(PPos);
				FLP.Add(LPos);
				FRP.Add(RPos);
				Rots.Add(FQuat4f::Identity);
				Scls.Add(FVector3f::OneVector);
			}
			Ctrl.SetBoneTrackKeys(TEXT("root"), RootP, Rots, Scls, false);
			Ctrl.SetBoneTrackKeys(TEXT("pelvis"), PelvP, Rots, Scls, false);
			Ctrl.SetBoneTrackKeys(TEXT("foot_l"), FLP, Rots, Scls, false);
			Ctrl.SetBoneTrackKeys(TEXT("foot_r"), FRP, Rots, Scls, false);
			Ctrl.NotifyPopulated();
			Ctrl.CloseBracket(false);
			FAssetCompilingManager::Get().FinishAllCompilation();
			return Seq;
		};

		// Clip A: Clean constant-velocity in-place treadmill walk (V_belt = (0, -150 cm/s)) while pelvis stays stationary
		TStrongObjectPtr<UAnimSequence> CleanTreadmillAnim = BuildWalkAnim(TEXT("ADO_RA_CleanTreadmill"),
			[](float Alpha, FVector3f& OutPelvis, FVector3f& OutFootL, FVector3f& OutFootR)
			{
				OutPelvis = FVector3f(0.0f, 0.0f, 90.0f);
				// First half: Left planted sweeping smoothly at -150 cm/s, Right lifted (Z=18cm);
				// Second half: Right planted sweeping smoothly at -150 cm/s, Left lifted (Z=18cm).
				if (Alpha <= 0.5f)
				{
					OutFootL = FVector3f(-10.0f, 37.5f - 150.0f * Alpha, 0.0f);
					OutFootR = FVector3f(10.0f, -37.5f + 150.0f * Alpha, 18.0f);
				}
				else
				{
					const float A2 = Alpha - 0.5f;
					OutFootL = FVector3f(-10.0f, -37.5f + 150.0f * A2, 18.0f);
					OutFootR = FVector3f(10.0f, 37.5f - 150.0f * A2, 0.0f);
				}
			});

		// Clip B: Erratic in-place foot skate (planted foot oscillates +120 cm/s then -120 cm/s laterally)
		TStrongObjectPtr<UAnimSequence> ErraticSkateAnim = BuildWalkAnim(TEXT("ADO_RA_ErraticSkate"),
			[](float Alpha, FVector3f& OutPelvis, FVector3f& OutFootL, FVector3f& OutFootR)
			{
				OutPelvis = FVector3f(0.0f, 0.0f, 90.0f);
				const float SawX = (Alpha <= 0.5f) ? (120.0f * Alpha) : (60.0f - 120.0f * (Alpha - 0.5f));
				OutFootL = FVector3f(-10.0f + SawX, 0.0f, 0.0f);
				OutFootR = FVector3f(10.0f - SawX, 0.0f, 0.0f);
			});

		// Clip C: Rigid whole-character sliding without bEnableRootMotion (pelvis AND planted feet move together at +120 cm/s)
		TStrongObjectPtr<UAnimSequence> RigidSlideAnim = BuildWalkAnim(TEXT("ADO_RA_RigidSlide"),
			[](float Alpha, FVector3f& OutPelvis, FVector3f& OutFootL, FVector3f& OutFootR)
			{
				const float SlideY = 120.0f * Alpha;
				OutPelvis = FVector3f(0.0f, SlideY, 90.0f);
				OutFootL = FVector3f(-10.0f, SlideY, 0.0f);
				OutFootR = FVector3f(10.0f, SlideY, 0.0f);
			});

		AActor* WalkActor = World->SpawnActor<AActor>();
		USkeletalMeshComponent* WalkComp = NewObject<USkeletalMeshComponent>(WalkActor, TEXT("WalkChar"));
		WalkComp->SetSkeletalMesh(WalkMesh.Get());
		WalkComp->bSuppressNotifyEventDispatch = false;
		WalkActor->SetRootComponent(WalkComp);
		WalkComp->RegisterComponent();

		const FString TreadmillPng = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentDataOpticsTests/loco_treadmill.png"));
		ADOTestHelpers::CleanTestFile(TreadmillPng);
		ON_SCOPE_EXIT { ADOTestHelpers::CleanTestFile(TreadmillPng); };

		const FADOLocomotionVatReport CleanRep = Sub->RunLocomotionVatDataOptics(
			WalkComp, CleanTreadmillAnim.Get(), 9, 1.0f, 0.5f, 200.0f, 45.0f, TreadmillPng);
		TestTrue(FString::Printf(TEXT("Clean constant-velocity in-place treadmill walk PASSES (slide=%.1f, %s)"),
			CleanRep.PeakFootSlideCmPerSec, *CleanRep.SummaryLog),
			CleanRep.bPassed && CleanRep.PeakFootSlideCmPerSec < 5.0f);
		TestFalse(TEXT("bSuppressNotifyEventDispatch restored to false after RunLocomotionVatDataOptics"),
			static_cast<bool>(WalkComp->bSuppressNotifyEventDispatch));

		const FADOLocomotionVatReport ErraticRep = Sub->RunLocomotionVatDataOptics(
			WalkComp, ErraticSkateAnim.Get(), 9, 1.0f, 0.5f, 200.0f, 45.0f);
		TestFalse(FString::Printf(TEXT("Erratic oscillating foot skate FAILS (slide=%.1f, %s)"),
			ErraticRep.PeakFootSlideCmPerSec, *ErraticRep.SummaryLog),
			ErraticRep.bPassed);
		TestEqual(TEXT("Erratic foot skate failure code is FOOT_SKATE_SLIP"), ErraticRep.FailureCode, FString(TEXT("FOOT_SKATE_SLIP")));
		TestTrue(TEXT("Erratic foot skate residual > 80 cm/s"), ErraticRep.PeakFootSlideCmPerSec > 80.0f);

		const FADOLocomotionVatReport RigidRep = Sub->RunLocomotionVatDataOptics(
			WalkComp, RigidSlideAnim.Get(), 9, 1.0f, 0.5f, 200.0f, 45.0f);
		TestFalse(FString::Printf(TEXT("Rigid statue sliding without bEnableRootMotion FAILS (slide=%.1f, %s)"),
			RigidRep.PeakFootSlideCmPerSec, *RigidRep.SummaryLog),
			RigidRep.bPassed);
		TestEqual(TEXT("Rigid statue slide failure code is FOOT_SKATE_SLIP"), RigidRep.FailureCode, FString(TEXT("FOOT_SKATE_SLIP")));
		TestTrue(TEXT("Rigid statue slide reports >= 100 cm/s"), RigidRep.PeakFootSlideCmPerSec >= 100.0f);

		// Verify RunAnimationDataOptics restores bSuppressNotifyEventDispatch cleanly as well
		Sub->RunAnimationDataOptics(WalkComp, CleanTreadmillAnim.Get(), NAME_None, 45.0f, 3, 0.0f, -1.0f, false, TEXT(""));
		TestFalse(TEXT("bSuppressNotifyEventDispatch restored to false after RunAnimationDataOptics"),
			static_cast<bool>(WalkComp->bSuppressNotifyEventDispatch));

		// Negative regression: rig with pinned origin "root" and non-standard "cog" bone sliding rigidly (no named pelvis)
		// must fall back to skinned vertex centroid (never binding PelvisBone="root"!) and FAIL FOOT_SKATE_SLIP!
		{
			USkeleton* CogSkel = NewObject<USkeleton>(GetTransientPackage(),
				MakeUniqueObjectName(GetTransientPackage(), USkeleton::StaticClass(), TEXT("ADO_RA_CogSkel_Skel")), RF_Transient);
			{
				FReferenceSkeletonModifier Mod(CogSkel);
				Mod.Add(FMeshBoneInfo(TEXT("root"),   TEXT("root"),   INDEX_NONE), FTransform::Identity);
				Mod.Add(FMeshBoneInfo(TEXT("cog"),    TEXT("cog"),    0),          FTransform(FVector(0.0, 0.0, 90.0)));
				Mod.Add(FMeshBoneInfo(TEXT("foot_l"), TEXT("foot_l"), 1),          FTransform(FVector(-10.0, 0.0, -90.0)));
				Mod.Add(FMeshBoneInfo(TEXT("foot_r"), TEXT("foot_r"), 1),          FTransform(FVector(10.0, 0.0, -90.0)));
			}
			TStrongObjectPtr<USkeletalMesh> CogMesh(NewObject<USkeletalMesh>(GetTransientPackage(),
				MakeUniqueObjectName(GetTransientPackage(), USkeletalMesh::StaticClass(), TEXT("ADO_RA_CogSkel")), RF_Transient));
			CogMesh->SetSkeleton(CogSkel);
			CogMesh->GetRefSkeleton() = CogSkel->GetReferenceSkeleton();
			CogMesh->CalculateInvRefMatrices();
			CogMesh->GetMaterials().Add(FSkeletalMaterial(UMaterial::GetDefaultMaterial(MD_Surface), true, false, TEXT("Default"), TEXT("Default")));
			CogMesh->AddLODInfo();
			if (FSkeletalMeshModel* ImpModel = CogMesh->GetImportedModel(); ImpModel && ImpModel->LODModels.Num() == 0)
			{
				ImpModel->LODModels.Add(new FSkeletalMeshLODModel());
			}
			FMeshDescription CogMD;
			FSkeletalMeshAttributes CogAttrs(CogMD);
			CogAttrs.Register();
			{
				const FReferenceSkeleton& Ref = CogMesh->GetRefSkeleton();
				auto BNames = CogAttrs.GetBoneNames();
				auto BParents = CogAttrs.GetBoneParentIndices();
				auto BPoses = CogAttrs.GetBonePoses();
				for (int32 b = 0; b < Ref.GetRawBoneNum(); ++b)
				{
					const FBoneID BID = CogAttrs.CreateBone();
					BNames[BID] = Ref.GetBoneName(b);
					BParents[BID] = Ref.GetRawParentIndex(b);
					BPoses[BID] = Ref.GetRawRefBonePose()[b];
				}
			}
			const FPolygonGroupID PG = CogMD.CreatePolygonGroup();
			CogAttrs.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("Default");
			auto VPos = CogMD.GetVertexPositions();
			auto VSW = CogAttrs.GetVertexSkinWeights();
			auto INorm = CogMD.VertexInstanceAttributes().GetAttributesRef<FVector3f>(MeshAttribute::VertexInstance::Normal);
			auto IUV = CogAttrs.GetVertexInstanceUVs();
			IUV.SetNumChannels(1);
			// Skin mesh triangle strictly to bone 1 ("cog"), leaving bone 0 ("root") pinned at origin!
			const UE::AnimationCore::FBoneWeights CogWeight = UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(1, 1.0f) });
			const FVertexID V0 = CogMD.CreateVertex(), V1 = CogMD.CreateVertex(), V2 = CogMD.CreateVertex();
			VPos[V0] = FVector3f(-10.0f, 0.0f, 80.0f); VSW.Set(V0, CogWeight);
			VPos[V1] = FVector3f(10.0f, 0.0f, 80.0f);  VSW.Set(V1, CogWeight);
			VPos[V2] = FVector3f(0.0f, 0.0f, 110.0f);  VSW.Set(V2, CogWeight);
			auto MkVi = [&](FVertexID V)
			{
				const FVertexInstanceID Vi = CogMD.CreateVertexInstance(V);
				INorm[Vi] = FVector3f(0.0f, 1.0f, 0.0f);
				IUV.Set(Vi, 0, FVector2f(0.5f, 0.5f));
				return Vi;
			};
			CogMD.CreateTriangle(PG, { MkVi(V0), MkVi(V1), MkVi(V2) });
			CogMesh->CreateMeshDescription(0, MoveTemp(CogMD));
			CogMesh->CommitMeshDescription(0);
			CogMesh->Build();
			FAssetCompilingManager::Get().FinishAllCompilation();

			TStrongObjectPtr<UAnimSequence> CogRigidSlide(NewObject<UAnimSequence>(GetTransientPackage(),
				MakeUniqueObjectName(GetTransientPackage(), UAnimSequence::StaticClass(), TEXT("ADO_RA_CogRigidSlide")), RF_Transient));
			CogRigidSlide->SetSkeleton(CogMesh->GetSkeleton());
			CogRigidSlide->BoneCompressionSettings = FAnimationUtils::GetDefaultAnimationBoneCompressionSettings();
			CogRigidSlide->CurveCompressionSettings = FAnimationUtils::GetDefaultAnimationCurveCompressionSettings();
			CogRigidSlide->VariableFrameStrippingSettings = FAnimationUtils::GetDefaultVariableFrameStrippingSettings();
			{
				IAnimationDataController& Ctrl = CogRigidSlide->GetController();
				Ctrl.OpenBracket(FText::FromString(TEXT("ADO_RA_InitCogRigidSlide")), false);
				Ctrl.InitializeModel();
				Ctrl.SetFrameRate(FFrameRate(30, 1), false);
				Ctrl.SetNumberOfFrames(FFrameNumber(30), false);
				for (const FName& TN : { FName(TEXT("root")), FName(TEXT("cog")), FName(TEXT("foot_l")), FName(TEXT("foot_r")) })
				{
					Ctrl.AddBoneCurve(TN, false);
				}
				TArray<FVector3f> RootP, CogP, FLP, FRP;
				TArray<FQuat4f> Rots;
				TArray<FVector3f> Scls;
				for (int32 f = 0; f <= 30; ++f)
				{
					const float Alpha = static_cast<float>(f) / 30.0f;
					// Root stays pinned at (0,0,0) while cog & feet slide rigidly at +120 cm/s!
					RootP.Add(FVector3f::ZeroVector);
					CogP.Add(FVector3f(0.0f, 120.0f * Alpha, 90.0f));
					FLP.Add(FVector3f(-10.0f, 0.0f, -90.0f));
					FRP.Add(FVector3f(10.0f, 0.0f, -90.0f));
					Rots.Add(FQuat4f::Identity);
					Scls.Add(FVector3f::OneVector);
				}
				Ctrl.SetBoneTrackKeys(TEXT("root"), RootP, Rots, Scls, false);
				Ctrl.SetBoneTrackKeys(TEXT("cog"), CogP, Rots, Scls, false);
				Ctrl.SetBoneTrackKeys(TEXT("foot_l"), FLP, Rots, Scls, false);
				Ctrl.SetBoneTrackKeys(TEXT("foot_r"), FRP, Rots, Scls, false);
				Ctrl.NotifyPopulated();
				Ctrl.CloseBracket(false);
				FAssetCompilingManager::Get().FinishAllCompilation();
			}

			AActor* CogActor = World->SpawnActor<AActor>();
			USkeletalMeshComponent* CogComp = NewObject<USkeletalMeshComponent>(CogActor, TEXT("CogChar"));
			CogComp->SetSkeletalMesh(CogMesh.Get());
			CogActor->SetRootComponent(CogComp);
			CogComp->RegisterComponent();

			const FADOLocomotionVatReport CogRep = Sub->RunLocomotionVatDataOptics(
				CogComp, CogRigidSlide.Get(), 9, 1.0f, 0.5f, 200.0f, 45.0f);
			TestFalse(FString::Printf(TEXT("Pinned-root non-standard-cog rigid slide FAILS FOOT_SKATE_SLIP (slide=%.1f, %s)"),
				CogRep.PeakFootSlideCmPerSec, *CogRep.SummaryLog), CogRep.bPassed);
			TestEqual(TEXT("Pinned-root cog rigid slide failure code is FOOT_SKATE_SLIP"), CogRep.FailureCode, FString(TEXT("FOOT_SKATE_SLIP")));
			TestTrue(TEXT("Pinned-root cog rigid slide reports >= 100 cm/s"), CogRep.PeakFootSlideCmPerSec >= 100.0f);
		}

		// Negative regression: 2-sample overfitting guard: 3 phases (2 intervals: 0 cm/s then 85 cm/s) must NOT halve to 42.5 cm/s!
		TStrongObjectPtr<UAnimSequence> TwoIntervalSkate = BuildWalkAnim(TEXT("ADO_RA_TwoIntervalSkate"),
			[](float Alpha, FVector3f& OutPelvis, FVector3f& OutFootL, FVector3f& OutFootR)
			{
				OutPelvis = FVector3f(0.0f, 0.0f, 90.0f);
				const float SkateY = (Alpha <= 0.5f) ? 0.0f : (85.0f * (Alpha - 0.5f));
				OutFootL = FVector3f(-10.0f, SkateY, 0.0f);
				OutFootR = FVector3f(10.0f, 0.0f, 18.0f);
			});
		const FADOLocomotionVatReport TwoIvRep = Sub->RunLocomotionVatDataOptics(
			WalkComp, TwoIntervalSkate.Get(), 3, 1.0f, 0.5f, 200.0f, 45.0f);
		TestFalse(FString::Printf(TEXT("2-interval skate (0 then 85 cm/s) must NOT overfit median to 42.5 cm/s (slide=%.1f)"), TwoIvRep.PeakFootSlideCmPerSec),
			TwoIvRep.bPassed);
		TestEqual(TEXT("2-interval skate failure code is FOOT_SKATE_SLIP"), TwoIvRep.FailureCode, FString(TEXT("FOOT_SKATE_SLIP")));
		TestTrue(TEXT("2-interval skate reports >= 75 cm/s"), TwoIvRep.PeakFootSlideCmPerSec >= 75.0f);
	}

	// 3. EvaluateBaseColorAndHdrOptics detects vertical neutral-grey grid steps (not just horizontal x+1 steps)
	{
		const int32 W = 64;
		const int32 H = 64;
		TArray<FLinearColor> BaseCol;
		TArray<FLinearColor> HdrCol;
		TArray<bool> IsFg;
		BaseCol.SetNum(W * H);
		HdrCol.Init(FLinearColor(0.25f, 0.25f, 0.25f, 1.0f), W * H);
		IsFg.Init(true, W * H);
		for (int32 y = 0; y < H; ++y)
		{
			// Horizontal neutral-grey bands every 16 px (0 horizontal steps, only vertical y->y+1 steps!)
			const float V = ((y / 16) % 2 == 0) ? 0.16f : 0.36f;
			for (int32 x = 0; x < W; ++x)
			{
				BaseCol[y * W + x] = FLinearColor(V, V, V, 1.0f);
			}
		}
		const ADO_NS::FBaseColorStats VertStats = ADO_NS::EvaluateBaseColorAndHdrOptics(BaseCol, HdrCol, IsFg, W, H, nullptr);
		TestTrue(FString::Printf(TEXT("Vertical neutral-grey grid bands produce non-zero CheckerboardScore (%.3f)"), VertStats.CheckerboardScore),
			VertStats.CheckerboardScore > 0.42f && VertStats.bFallbackDetected);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADORealAssetFixesWave2Test,
	"AgentDataOptics.RealAssetFixes.Wave2UmgAndAdaptiveRelief",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADORealAssetFixesWave2Test::RunTest(const FString& Parameters)
{
	// 1. UMG dark-mode menu UI: long thin (1 px, >= 200 px) hairline separator rules (#484848 on #101010)
	//    must NOT false-fail HUD_LOW_INTERNAL_TEXT_CONTRAST when foreground text is crisp white (#FFFFFF);
	//    replacing text with illegible #34363A strokes MUST still fail!
	{
		constexpr int32 W = 320;
		constexpr int32 H = 180;
		auto BuildDarkMenu = [&](FColor TextColor) -> TArray<FColor>
		{
			TArray<FColor> Px;
			Px.Init(FColor(16, 16, 16, 255), W * H);
			// Full-width 240 px thin 1 px hairline divider rule (#484848) separating menu buttons
			for (int32 x = 40; x < 280; ++x)
			{
				Px[76 * W + x] = FColor(72, 72, 72, 255);
				Px[132 * W + x] = FColor(72, 72, 72, 255);
			}
			// Foreground text strokes (3 px tall x 40 px wide bars inside dark panel)
			for (int32 Row = 0; Row < 3; ++Row)
			{
				const int32 Y0 = 88 + Row * 14;
				for (int32 dy = 0; dy < 3; ++dy)
				{
					for (int32 x = 110; x < 150; ++x)
					{
						Px[(Y0 + dy) * W + x] = TextColor;
					}
				}
			}
			return Px;
		};

		const ADO_NS::FUmgHudOpticsReport CleanDarkRep = ADO_NS::RunUmgHudBufferDataOptics(
			BuildDarkMenu(FColor(255, 255, 255, 255)), W, H, nullptr, 0.005f, 3.0f, 2.0f, TEXT(""), false);
		TestTrue(FString::Printf(TEXT("Dark-mode menu with 240px 1px hairline dividers + white text PASSES (%s)"), *CleanDarkRep.SummaryLog),
			CleanDarkRep.bPassed);
		TestTrue(FString::Printf(TEXT("White text P10 contrast >= 10.0 (actual=%.2f)"), CleanDarkRep.InternalTextWcagContrastP10),
			CleanDarkRep.InternalTextWcagContrastP10 >= 10.0f);

		const ADO_NS::FUmgHudOpticsReport BadDarkRep = ADO_NS::RunUmgHudBufferDataOptics(
			BuildDarkMenu(FColor(52, 54, 58, 255)), W, H, nullptr, 0.005f, 3.0f, 2.0f, TEXT(""), false);
		TestFalse(FString::Printf(TEXT("Same dark-mode UI with illegible #34363A text FAILS (%s)"), *BadDarkRep.SummaryLog),
			BadDarkRep.bPassed);
		TestEqual(TEXT("Illegible text FailureCode is HUD_LOW_INTERNAL_TEXT_CONTRAST"),
			BadDarkRep.FailureCode, FString(TEXT("HUD_LOW_INTERNAL_TEXT_CONTRAST")));

		// Adversarial regression (Finding #1): ultra-dark #202020 illegible text on #101010 (linear diff 0.009 < 0.01)
		// AND a large 240x80 filled #2A2A2A card on #101010 (WCAG 1.35:1) must BOTH fail HUD_LOW_INTERNAL_TEXT_CONTRAST!
		const ADO_NS::FUmgHudOpticsReport UltraDarkTextRep = ADO_NS::RunUmgHudBufferDataOptics(
			BuildDarkMenu(FColor(32, 32, 32, 255)), W, H, nullptr, 0.005f, 3.0f, 2.0f, TEXT(""), false);
		TestFalse(FString::Printf(TEXT("Ultra-dark #202020 text on #101010 FAILS (%s)"), *UltraDarkTextRep.SummaryLog),
			UltraDarkTextRep.bPassed);
		TestEqual(TEXT("Ultra-dark text FailureCode is HUD_LOW_INTERNAL_TEXT_CONTRAST"),
			UltraDarkTextRep.FailureCode, FString(TEXT("HUD_LOW_INTERNAL_TEXT_CONTRAST")));

		TArray<FColor> DarkCardPx;
		DarkCardPx.Init(FColor(16, 16, 16, 255), W * H);
		for (int32 y = 50; y < 130; ++y)
		{
			for (int32 x = 40; x < 280; ++x)
			{
				DarkCardPx[y * W + x] = FColor(42, 42, 42, 255);
			}
		}
		const ADO_NS::FUmgHudOpticsReport DarkCardRep = ADO_NS::RunUmgHudBufferDataOptics(
			DarkCardPx, W, H, nullptr, 0.005f, 3.0f, 2.0f, TEXT(""), false);
		TestFalse(FString::Printf(TEXT("240x80 filled #2A2A2A dark card on #101010 FAILS WCAG 1.4.11 (%s)"), *DarkCardRep.SummaryLog),
			DarkCardRep.bPassed);
		TestEqual(TEXT("Dark filled card FailureCode is HUD_LOW_INTERNAL_TEXT_CONTRAST"),
			DarkCardRep.FailureCode, FString(TEXT("HUD_LOW_INTERNAL_TEXT_CONTRAST")));
	}

	// 2. ComposeDiagnosticStripPng adaptive Panel 4 relief & >8m depth window (no solid magenta saturation or far-half clip)
	{
		constexpr int32 Res = 128;
		ADO_NS::FAovFrame Aov;
		Aov.Width = Res;
		Aov.Height = Res;
		Aov.FovDeg = 35.0f;
		Aov.CamLoc = FVector::ZeroVector;
		Aov.CamRot = FRotator::ZeroRotator;
		Aov.DepthPixels.Init(FLinearColor(1.0e6f, 0.0f, 0.0f, 1.0f), Res * Res);
		Aov.NormalPixels.Init(FLinearColor(0.0f, 0.0f, 1.0f, 1.0f), Res * Res);
		Aov.BaseColorPixels.Init(FLinearColor(0.3f, 0.3f, 0.3f, 1.0f), Res * Res);

		// Simulate a 10 m deep architectural mesh spanning depth 400 cm .. 1400 cm across center columns
		for (int32 y = 24; y < 104; ++y)
		{
			for (int32 x = 24; x < 104; ++x)
			{
				const float T = static_cast<float>(x - 24) / 79.0f;
				Aov.DepthPixels[y * Res + x] = FLinearColor(400.0f + T * 1000.0f, 0.0f, 0.0f, 1.0f);
			}
		}

		ADO_NS::FActualGpuMeshReadbackData BigGeom;
		BigGeom.WorldPositions = { FVector(400.0, -500.0, -500.0), FVector(1400.0, 500.0, 500.0) };

		const FString OutPng = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("ADO_Tests"), TEXT("Wave2_AdaptiveRelief_10m.png"));
		ADOTestHelpers::CleanTestFile(OutPng);
		ON_SCOPE_EXIT { ADOTestHelpers::CleanTestFile(OutPng); };
		const bool bWrote = ADO_NS::ComposeDiagnosticStripPng(OutPng, Aov, &BigGeom, nullptr, nullptr, nullptr, nullptr, false, TEXT("ADAPTIVE RELIEF 10M"));
		TestTrue(TEXT("ComposeDiagnosticStripPng writes 10m architectural strip"), bWrote && FPaths::FileExists(OutPng));

		FImage Img;
		TestTrue(TEXT("Load generated 10m strip PNG"), FImageUtils::LoadImage(*OutPng, Img));
		const int32 Pad = 4;
		const int32 HeaderH = 26;
		const int32 Panel4OffX = Pad * 4 + Res * 3;
		if (Img.SizeX >= Panel4OffX + 104 && Img.SizeY >= HeaderH + 104)
		{
			Img.ChangeFormat(ERawImageFormat::BGRA8, EGammaSpace::sRGB);
			const int64 RequiredBytes = static_cast<int64>(Img.SizeX) * static_cast<int64>(Img.SizeY) * static_cast<int64>(sizeof(FColor));
			TestTrue(TEXT("Decoded 10m strip RawData matches dimensions"), Img.RawData.Num() >= RequiredBytes);
			if (Img.RawData.Num() >= RequiredBytes)
			{
				const FColor* Px = reinterpret_cast<const FColor*>(Img.RawData.GetData());
				int32 NonBgCount = 0;
				int32 SaturatedMagentaCount = 0;
				for (int32 y = 24; y < 104; ++y)
				{
					for (int32 x = 24; x < 104; ++x)
					{
						const FColor& C = Px[(HeaderH + y) * Img.SizeX + (Panel4OffX + x)];
						if (C.R != 24 || C.G != 27 || C.B != 34)
						{
							++NonBgCount;
							if (C.R >= 250 && C.G <= 60 && C.B >= 140)
							{
								++SaturatedMagentaCount;
							}
						}
					}
				}
				TestEqual(TEXT("All 80x80=6400 foreground pixels across 10m depth rendered (zero >8m far-half clipping)"), NonBgCount, 6400);
				TestTrue(FString::Printf(TEXT("Panel 4 adaptive relief avoids magenta saturation (%d / %d max-magenta pixels)"), SaturatedMagentaCount, NonBgCount),
					SaturatedMagentaCount < NonBgCount / 4);
			}
		}
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOBugHunt4Wave1RegressionsTest,
	"AgentDataOptics.BugHunt4.Wave1Regressions",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FADOBugHunt4Wave1RegressionsTest::RunTest(const FString& Parameters)
{
	// 1. Alternating-diagonal structured quad grid (valence 4 & 8) must NOT false-trigger TOPO_UNSTRUCTURED_DELAUNAY
	{
		UStaticMesh* CheckerGrid = NewObject<UStaticMesh>(GetTransientPackage(), NAME_None, RF_Transient);
		CheckerGrid->SetNumSourceModels(1);
		FMeshDescription* MD = CheckerGrid->CreateMeshDescription(0);
		FStaticMeshAttributes Attrs(*MD);
		Attrs.Register();
		TVertexAttributesRef<FVector3f> VPos = Attrs.GetVertexPositions();
		TVertexInstanceAttributesRef<FVector3f> INorm = Attrs.GetVertexInstanceNormals();
		TVertexInstanceAttributesRef<FVector2f> IUV = Attrs.GetVertexInstanceUVs();
		IUV.SetNumChannels(1);
		const FPolygonGroupID PG = MD->CreatePolygonGroup();

		constexpr int32 N = 10;
		TArray<FVertexID> VIds;
		VIds.SetNum((N + 1) * (N + 1));
		for (int32 r = 0; r <= N; ++r)
		{
			for (int32 c = 0; c <= N; ++c)
			{
				const FVertexID VId = MD->CreateVertex();
				VPos[VId] = FVector3f((static_cast<float>(c) - N * 0.5f) * 4.0f, 0.0f, static_cast<float>(r) * 4.0f);
				VIds[r * (N + 1) + c] = VId;
			}
		}
		auto AddTri = [&](FVertexID A, FVertexID B, FVertexID C)
		{
			TArray<FVertexInstanceID> VIs;
			for (FVertexID VId : { A, B, C })
			{
				const FVertexInstanceID VI = MD->CreateVertexInstance(VId);
				INorm[VI] = FVector3f(0.0f, 1.0f, 0.0f);
				IUV.Set(VI, 0, FVector2f(VPos[VId].X * 0.02f + 0.5f, VPos[VId].Z * 0.02f));
				VIs.Add(VI);
			}
			MD->CreatePolygon(PG, VIs);
		};
		for (int32 r = 0; r < N; ++r)
		{
			for (int32 c = 0; c < N; ++c)
			{
				const FVertexID V00 = VIds[r * (N + 1) + c];
				const FVertexID V10 = VIds[r * (N + 1) + (c + 1)];
				const FVertexID V01 = VIds[(r + 1) * (N + 1) + c];
				const FVertexID V11 = VIds[(r + 1) * (N + 1) + (c + 1)];
				if (((r + c) & 1) == 0)
				{
					AddTri(V00, V11, V10);
					AddTri(V00, V01, V11);
				}
				else
				{
					AddTri(V00, V01, V10);
					AddTri(V10, V01, V11);
				}
			}
		}
		CheckerGrid->CommitMeshDescription(0);
		CheckerGrid->Build(true);

		const ADO_NS::FMeshTopologyAuditReport TopoRep = ADO_NS::AuditMeshOrGarmentTopology(CheckerGrid, nullptr);
		TestFalse(FString::Printf(TEXT("Checkerboard structured quad grid must NOT flag bIsUnstructuredDelaunay (%s)"), *TopoRep.SummaryLog),
			TopoRep.bIsUnstructuredDelaunay);
	}

	// 2. ComposeDiagnosticStripPng with TargetGeom == nullptr renders >8m multi-component foreground without clipping
	//    AND Panel 4 excursion occlusion is independent of triangle order when non-ROI sentinel (-1) triangles occlude ROI.
	{
		constexpr int32 Res = 128;
		ADO_NS::FAovFrame Aov;
		Aov.Width = Res;
		Aov.Height = Res;
		Aov.bOrthographic = true;
		Aov.OrthoWidth = 200.0f;
		Aov.CamLoc = FVector(-500.0, 0.0, 0.0);
		Aov.CamRot = FRotator::ZeroRotator;
		Aov.DepthPixels.Init(FLinearColor(1.0e8f, 0.0f, 0.0f, 1.0f), Res * Res);
		Aov.NormalPixels.Init(FLinearColor(-1.0f, 0.0f, 0.0f, 1.0f), Res * Res);
		Aov.BaseColorPixels.Init(FLinearColor(0.35f, 0.35f, 0.35f, 1.0f), Res * Res);
		for (int32 y = 32; y < 96; ++y)
		{
			for (int32 x = 32; x < 96; ++x)
			{
				const float T = static_cast<float>(x - 32) / 63.0f;
				Aov.DepthPixels[y * Res + x] = FLinearColor(300.0f + T * 1200.0f, 0.0f, 0.0f, 1.0f);
			}
		}
		const FString NullGeomPng = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("ADO_Tests"), TEXT("BH4_NullGeom_12m.png"));
		ADOTestHelpers::CleanTestFile(NullGeomPng);
		ON_SCOPE_EXIT { ADOTestHelpers::CleanTestFile(NullGeomPng); };
		TestTrue(TEXT("ComposeDiagnosticStripPng writes TargetGeom=nullptr 12m strip"),
			ADO_NS::ComposeDiagnosticStripPng(NullGeomPng, Aov, nullptr, nullptr, nullptr, nullptr, nullptr, false, TEXT("NULLGEOM 12M")));
		FImage NullImg;
		TestTrue(TEXT("Load TargetGeom=nullptr 12m strip"), FImageUtils::LoadImage(*NullGeomPng, NullImg));
		if (NullImg.SizeX >= 4 * Res && NullImg.SizeY >= 26 + Res)
		{
			NullImg.ChangeFormat(ERawImageFormat::BGRA8, EGammaSpace::sRGB);
			const FColor* Px = reinterpret_cast<const FColor*>(NullImg.RawData.GetData());
			const int32 Panel4OffX = 4 * 4 + Res * 3;
			int32 FgCount = 0;
			for (int32 y = 32; y < 96; ++y)
			{
				for (int32 x = 32; x < 96; ++x)
				{
					const FColor& C = Px[(26 + y) * NullImg.SizeX + (Panel4OffX + x)];
					if (C.R != 24 || C.G != 27 || C.B != 34) ++FgCount;
				}
			}
			TestEqual(TEXT("TargetGeom=nullptr renders all 64x64=4096 pixels across 12m depth"), FgCount, 4096);
		}

		// Panel 4 occlusion independence: farther ROI quad (Exc=40mm magenta) first, closer sentinel quad (Exc=-1) second
		ADO_NS::FActualGpuMeshReadbackData OcclGeom;
		OcclGeom.WorldPositions = {
			// Far ROI quad at X = +100 (Depth = 600 cm), Exc = 40mm
			FVector(100.0, -50.0, -50.0), FVector(100.0, 50.0, -50.0), FVector(100.0, 50.0, 50.0), FVector(100.0, -50.0, 50.0),
			// Near non-ROI sentinel quad at X = -200 (Depth = 300 cm), Exc = -1
			FVector(-200.0, -30.0, -30.0), FVector(-200.0, 30.0, -30.0), FVector(-200.0, 30.0, 30.0), FVector(-200.0, -30.0, 30.0)
		};
		OcclGeom.WorldNormals.Init(FVector(-1.0, 0.0, 0.0), 8);
		OcclGeom.ValidSectionVertexMask.Init(true, 8);
		OcclGeom.Indices = { 0, 2, 1, 0, 3, 2, 4, 6, 5, 4, 7, 6 };
		const TArray<float> PerVertExc = { 40.0f, 40.0f, 40.0f, 40.0f, -1.0f, -1.0f, -1.0f, -1.0f };

		ADO_NS::FAovFrame FlatAov = Aov;
		FlatAov.DepthPixels.Init(FLinearColor(300.0f, 0.0f, 0.0f, 1.0f), Res * Res);
		const FString OcclPng = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("ADO_Tests"), TEXT("BH4_Panel4_Occl.png"));
		ADOTestHelpers::CleanTestFile(OcclPng);
		ON_SCOPE_EXIT { ADOTestHelpers::CleanTestFile(OcclPng); };
		TestTrue(TEXT("ComposeDiagnosticStripPng writes Panel 4 occlusion strip"),
			ADO_NS::ComposeDiagnosticStripPng(OcclPng, FlatAov, &OcclGeom, nullptr, &PerVertExc, nullptr, nullptr, false, TEXT("OCCL")));
		FImage OcclImg;
		TestTrue(TEXT("Load Panel 4 occlusion strip"), FImageUtils::LoadImage(*OcclPng, OcclImg));
		if (OcclImg.SizeX >= 4 * Res && OcclImg.SizeY >= 26 + Res)
		{
			OcclImg.ChangeFormat(ERawImageFormat::BGRA8, EGammaSpace::sRGB);
			const FColor* Px = reinterpret_cast<const FColor*>(OcclImg.RawData.GetData());
			const int32 Panel4OffX = 4 * 4 + Res * 3;
			const FColor& CenterPx = Px[(26 + Res / 2) * OcclImg.SizeX + (Panel4OffX + Res / 2)];
			// Center pixel is covered by the closer sentinel (-1) quad -> must NOT show magenta (40mm excursion)!
			const bool bIsMagentaBleed = (CenterPx.R >= 240 && CenterPx.G <= 80 && CenterPx.B >= 140);
			TestFalse(FString::Printf(TEXT("Closer sentinel triangle occludes farther excursion heatmap (center RGB=%d,%d,%d)"),
				CenterPx.R, CenterPx.G, CenterPx.B), bIsMagentaBleed);
		}
	}

	// 3. DeformationDiff coincident hard-edge normal tie-breaking (shifted hard-edged cube must NOT report 90 deg tilt)
	{
		auto MakeHardCube = [](const FVector3f& Offset, float SubdivScale) -> UStaticMesh*
		{
			UStaticMesh* SM = NewObject<UStaticMesh>(GetTransientPackage(), NAME_None, RF_Transient);
			SM->SetNumSourceModels(1);
			FMeshDescription* MD = SM->CreateMeshDescription(0);
			FStaticMeshAttributes Attrs(*MD);
			Attrs.Register();
			TVertexAttributesRef<FVector3f> VPos = Attrs.GetVertexPositions();
			TVertexInstanceAttributesRef<FVector3f> INorm = Attrs.GetVertexInstanceNormals();
			TVertexInstanceAttributesRef<FVector2f> IUV = Attrs.GetVertexInstanceUVs();
			IUV.SetNumChannels(1);
			const FPolygonGroupID PG = MD->CreatePolygonGroup();

			const float H = 10.0f * SubdivScale;
			const FVector3f FaceNormals[6] = {
				{1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1}
			};
			const FVector3f FaceU[6] = {
				{0,1,0}, {0,-1,0}, {-1,0,0}, {1,0,0}, {1,0,0}, {1,0,0}
			};
			const FVector3f FaceV[6] = {
				{0,0,1}, {0,0,1}, {0,0,1}, {0,0,1}, {0,1,0}, {0,-1,0}
			};
			for (int32 f = 0; f < 6; ++f)
			{
				const FVector3f C = Offset + FaceNormals[f] * H;
				FVertexID V[4];
				const FVector3f Corners[4] = {
					C - FaceU[f] * H - FaceV[f] * H,
					C + FaceU[f] * H - FaceV[f] * H,
					C + FaceU[f] * H + FaceV[f] * H,
					C - FaceU[f] * H + FaceV[f] * H
				};
				for (int32 k = 0; k < 4; ++k)
				{
					V[k] = MD->CreateVertex();
					VPos[V[k]] = Corners[k];
				}
				auto EmitFaceTri = [&](int32 A, int32 B, int32 D)
				{
					TArray<FVertexInstanceID> VIs;
					for (int32 Idx : { A, B, D })
					{
						const FVertexInstanceID VI = MD->CreateVertexInstance(V[Idx]);
						INorm[VI] = FaceNormals[f];
						IUV.Set(VI, 0, FVector2f((Idx == 1 || Idx == 2) ? 1.0f : 0.0f, (Idx >= 2) ? 1.0f : 0.0f));
						VIs.Add(VI);
					}
					MD->CreatePolygon(PG, VIs);
				};
				// UE left-handed front-face winding Cross(P2-P0, P1-P0) aligned with FaceNormals[f]
				const FVector3f TestCross = FVector3f::CrossProduct(Corners[2] - Corners[0], Corners[1] - Corners[0]);
				if (FVector3f::DotProduct(TestCross, FaceNormals[f]) > 0.0f)
				{
					EmitFaceTri(0, 1, 2);
					EmitFaceTri(0, 2, 3);
				}
				else
				{
					EmitFaceTri(0, 2, 1);
					EmitFaceTri(0, 3, 2);
				}
			}
			SM->CommitMeshDescription(0);
			SM->Build(true);
			return SM;
		};

		UStaticMesh* BaseCube = MakeHardCube(FVector3f::ZeroVector, 1.0f);
		// Shift slightly (0.3 cm) with reversed triangle count difference (add 1 extra tiny face or scale 1.01 -> force non-exact path)
		UStaticMesh* DefCube = MakeHardCube(FVector3f(0.3f, 0.0f, 0.0f), 1.02f);
		// Force non-exact topology pairing by duplicating the last polygon on DefCube
		if (FMeshDescription* DefMD = DefCube->GetMeshDescription(0))
		{
			FStaticMeshAttributes Attrs(*DefMD);
			TVertexAttributesRef<FVector3f> VPos = Attrs.GetVertexPositions();
			TVertexInstanceAttributesRef<FVector3f> INorm = Attrs.GetVertexInstanceNormals();
			TVertexInstanceAttributesRef<FVector2f> IUV = Attrs.GetVertexInstanceUVs();
			const FPolygonGroupID PG = *DefMD->PolygonGroups().GetElementIDs().begin();
			FVertexID ExtraV[3];
			const FVector3f EP[3] = { FVector3f(10.5f, -1.0f, -1.0f), FVector3f(10.5f, 1.0f, 1.0f), FVector3f(10.5f, 1.0f, -1.0f) };
			TArray<FVertexInstanceID> VIs;
			for (int32 k = 0; k < 3; ++k)
			{
				ExtraV[k] = DefMD->CreateVertex();
				VPos[ExtraV[k]] = EP[k];
				const FVertexInstanceID VI = DefMD->CreateVertexInstance(ExtraV[k]);
				INorm[VI] = FVector3f(1, 0, 0);
				IUV.Set(VI, 0, FVector2f(0.5f, 0.5f));
				VIs.Add(VI);
			}
			DefMD->CreatePolygon(PG, VIs);
			DefCube->CommitMeshDescription(0);
			DefCube->Build(true);
		}
		const ADO_NS::FSurfaceDeformationDiffReport DiffRep = ADO_NS::CompareMeshSurfaceDeformationOptics(
			BaseCube, DefCube, FVector::ZeroVector, 0.0f, 0.0f, 100.0f, 128, TEXT(""));
		TestTrue(FString::Printf(TEXT("Hard-edged shifted cube with coincident corner splits must not report fake 90 deg tilt (got %.2f deg, %s)"),
			DiffRep.RimNormalTiltGainDeg, *DiffRep.SummaryLog),
			DiffRep.RimNormalTiltGainDeg < 5.0f);
		TestEqual(TEXT("Hard-edged shifted cube reports zero folded triangles"), DiffRep.FoldedOrDegenerateTriangleCount, 0);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOBugHunt4Wave2RegressionsTest,
	"AgentDataOptics.BugHunt4.Wave2Regressions",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOBugHunt4Wave2RegressionsTest::RunTest(const FString& Parameters)
{
	FPreviewScene PreviewScene;
	UWorld* World = PreviewScene.GetWorld();
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	if (!TestNotNull(TEXT("Test world available"), World) || !TestNotNull(TEXT("AgentDataOpticsSubsystem available"), Sub))
	{
		return false;
	}

	// 1. Bug #34 & #38: AutoFixModularCharacterSeams rejects BodyComponent == FaceComponent AND preserves external UMorphTargets on CommitMeshDescription
	{
		auto MakeOpenCollarSkelMesh = [](const TCHAR* Name, float GapOffsetZ) -> USkeletalMesh*
		{
			USkeletalMesh* Mesh = NewObject<USkeletalMesh>(GetTransientPackage(),
				MakeUniqueObjectName(GetTransientPackage(), USkeletalMesh::StaticClass(), Name), RF_Transient);
			USkeleton* Skel = NewObject<USkeleton>(GetTransientPackage(),
				MakeUniqueObjectName(GetTransientPackage(), USkeleton::StaticClass(), *(FString(Name) + TEXT("_Skel"))), RF_Transient);
			{
				FReferenceSkeletonModifier Mod(Mesh->GetRefSkeleton(), Skel);
				Mod.Add(FMeshBoneInfo(TEXT("root"), TEXT("root"), INDEX_NONE), FTransform::Identity);
				Mod.Add(FMeshBoneInfo(TEXT("neck_01"), TEXT("neck_01"), 0), FTransform(FVector(0.0, 0.0, 10.0)));
			}
			Skel->RecreateBoneTree(Mesh);
			Mesh->SetSkeleton(Skel);
			Mesh->CalculateInvRefMatrices();

			FSkeletalMeshLODInfo& Lod0 = Mesh->AddLODInfo();
			Lod0.BuildSettings.bRecomputeNormals = false;
			Lod0.BuildSettings.bRecomputeTangents = true;
			if (FSkeletalMeshModel* ImportedModel = Mesh->GetImportedModel())
			{
				if (ImportedModel->LODModels.Num() == 0)
				{
					ImportedModel->LODModels.Add(new FSkeletalMeshLODModel());
				}
			}

			FMeshDescription MD;
			FSkeletalMeshAttributes Attrs(MD);
			Attrs.Register();
			TVertexAttributesRef<FVector3f> VPos = Attrs.GetVertexPositions();
			TVertexInstanceAttributesRef<FVector3f> INorm = Attrs.GetVertexInstanceNormals();
			TVertexInstanceAttributesRef<FVector2f> IUV = Attrs.GetVertexInstanceUVs();
			IUV.SetNumChannels(1);
			FSkinWeightsVertexAttributesRef VSW = Attrs.GetVertexSkinWeights();
			const FPolygonGroupID PG = MD.CreatePolygonGroup();

			// Open quad ring around Z = 10 + GapOffsetZ
			const FVector3f P[4] = {
				FVector3f(-5.0f, 0.0f, 5.0f + GapOffsetZ),
				FVector3f( 5.0f, 0.0f, 5.0f + GapOffsetZ),
				FVector3f( 5.0f, 0.0f, 10.0f + GapOffsetZ),
				FVector3f(-5.0f, 0.0f, 10.0f + GapOffsetZ)
			};
			FVertexID V[4];
			UE::AnimationCore::FBoneWeight W0(0, 1.0f);
			const UE::AnimationCore::FBoneWeights UnitW = UE::AnimationCore::FBoneWeights::Create({ W0 });
			for (int32 i = 0; i < 4; ++i)
			{
				V[i] = MD.CreateVertex();
				VPos[V[i]] = P[i];
				VSW.Set(V[i], UnitW);
			}
			auto EmitTri = [&](int32 A, int32 B, int32 C)
			{
				TArray<FVertexInstanceID> VIs;
				for (int32 Idx : { A, B, C })
				{
					const FVertexInstanceID VI = MD.CreateVertexInstance(V[Idx]);
					INorm[VI] = FVector3f(0.0f, -1.0f, 0.0f);
					IUV.Set(VI, 0, FVector2f((Idx == 1 || Idx == 2) ? 1.0f : 0.0f, (Idx >= 2) ? 1.0f : 0.0f));
					VIs.Add(VI);
				}
				MD.CreatePolygon(PG, VIs);
			};
			EmitTri(0, 2, 1);
			EmitTri(0, 3, 2);

			Mesh->CreateMeshDescription(0, MoveTemp(MD));
			Mesh->CommitMeshDescription(0);
			Mesh->PostEditChange();
			return Mesh;
		};

		TStrongObjectPtr<USkeletalMesh> BodyMesh(MakeOpenCollarSkelMesh(TEXT("BH4_SeamBody"), 0.0f));
		TStrongObjectPtr<USkeletalMesh> FaceMesh(MakeOpenCollarSkelMesh(TEXT("BH4_SeamFace"), 0.25f));

		// Register an external/procedural UMorphTarget NOT stored in FMeshDescription
		UMorphTarget* ExternalMorph = NewObject<UMorphTarget>(BodyMesh.Get(), FName(TEXT("ADO_BH4_ExternalMorph")));
		ExternalMorph->BaseSkelMesh = BodyMesh.Get();
		ExternalMorph->GetMorphLODModels().SetNum(1);
		FMorphTargetDelta MD0;
		MD0.SourceIdx = 0;
		MD0.PositionDelta = FVector3f(0.0f, 0.0f, 2.0f);
		ExternalMorph->GetMorphLODModels()[0].Vertices.Add(MD0);
		ExternalMorph->GetMorphLODModels()[0].NumVertices = 1;
		ExternalMorph->GetMorphLODModels()[0].NumBaseMeshVerts = 4;
		ExternalMorph->GetMorphLODModels()[0].SectionIndices.Add(0);
		BodyMesh->RegisterMorphTarget(ExternalMorph, /*bInvalidateRenderData=*/false);
		BodyMesh->InitMorphTargets(/*bInKeepEmptyMorphTargets=*/false);
		TestNotNull(TEXT("Pre-condition: External UMorphTarget registered on BodyMesh"),
			BodyMesh->FindMorphTarget(FName(TEXT("ADO_BH4_ExternalMorph"))));

		AActor* SeamActor = World->SpawnActor<AActor>();
		ON_SCOPE_EXIT { if (IsValid(SeamActor)) SeamActor->Destroy(); };
		USkeletalMeshComponent* BodyComp = NewObject<USkeletalMeshComponent>(SeamActor, TEXT("Body"));
		BodyComp->SetSkeletalMesh(BodyMesh.Get());
		SeamActor->SetRootComponent(BodyComp);
		BodyComp->RegisterComponent();

		USkeletalMeshComponent* FaceComp = NewObject<USkeletalMeshComponent>(SeamActor, TEXT("Face"));
		FaceComp->SetSkeletalMesh(FaceMesh.Get());
		FaceComp->SetupAttachment(BodyComp);
		FaceComp->RegisterComponent();

		// Bug #38: BodyComponent == FaceComponent must be rejected cleanly (no self-prerequisite tick cycle!)
		const FADOModularSeamFixReport SelfFix = Sub->AutoFixModularCharacterSeams(
			BodyComp, BodyComp, true, false, false, true, false, 25.0f, 2.5f, false);
		TestFalse(TEXT("AutoFixModularCharacterSeams rejects BodyComponent == FaceComponent"), SelfFix.bSuccess);

		// Bug #34: Welding Body<->Face must preserve external UMorphTarget on BodyMesh
		const FADOModularSeamFixReport WeldFix = Sub->AutoFixModularCharacterSeams(
			BodyComp, FaceComp, true, false, false, false, false, 25.0f, 2.5f, false);
		TestTrue(FString::Printf(TEXT("AutoFixModularCharacterSeams succeeds on distinct Body/Face (%s)"), *WeldFix.SummaryLog), WeldFix.bSuccess);
		TestNotNull(TEXT("Bug #34: External UMorphTarget survives CommitMeshDescription during seam weld"),
			BodyMesh->FindMorphTarget(FName(TEXT("ADO_BH4_ExternalMorph"))));
	}

	// 2. Bug #43: Token-aware IsSkinMaterialSlotName allows MI_Brown_Skin & MI_Skye_Head while still excluding MI_EyeLeft
	{
		UMaterial* BaseSkinMat = NewObject<UMaterial>(GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("BH4_SkinBase")), RF_Transient);
		UMaterialExpressionScalarParameter* TilingParam = NewObject<UMaterialExpressionScalarParameter>(BaseSkinMat);
		TilingParam->ParameterName = FName(TEXT("Micro Skin Tiling"));
		TilingParam->DefaultValue = 1.0f;
		BaseSkinMat->GetExpressionCollection().AddExpression(TilingParam);
		BaseSkinMat->GetEditorOnlyData()->EmissiveColor.Connect(0, TilingParam);
		BaseSkinMat->PostEditChange();

		UMaterialInstanceConstant* EyeMic = NewObject<UMaterialInstanceConstant>(GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UMaterialInstanceConstant::StaticClass(), TEXT("MI_EyeLeft")), RF_Transient);
		EyeMic->SetParentEditorOnly(BaseSkinMat);
		EyeMic->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(FName(TEXT("Micro Skin Tiling"))), 1.0f);
		EyeMic->PostEditChange();

		UMaterialInstanceConstant* BrownSkinMic = NewObject<UMaterialInstanceConstant>(GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UMaterialInstanceConstant::StaticClass(), TEXT("MI_Brown_Skin")), RF_Transient);
		BrownSkinMic->SetParentEditorOnly(BaseSkinMat);
		BrownSkinMic->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(FName(TEXT("Micro Skin Tiling"))), 10.0f);
		BrownSkinMic->PostEditChange();

		UMaterialInstanceConstant* SkyeHeadMic = NewObject<UMaterialInstanceConstant>(GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UMaterialInstanceConstant::StaticClass(), TEXT("MI_Skye_Head")), RF_Transient);
		SkyeHeadMic->SetParentEditorOnly(BaseSkinMat);
		SkyeHeadMic->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(FName(TEXT("Micro Skin Tiling"))), 2.0f);
		SkyeHeadMic->PostEditChange();

		const TArray<ADOPoseTestHelpers::FBoneDef> SimpleBones = { { TEXT("root"), INDEX_NONE, FTransform::Identity } };
		TStrongObjectPtr<USkeletalMesh> DummySkel(ADOPoseTestHelpers::BuildSkeletonOnlyMesh(TEXT("BH4_SkinMatMesh"), SimpleBones));
		DummySkel->GetMaterials().Reset();
		DummySkel->GetMaterials().Add(FSkeletalMaterial(EyeMic, FName(TEXT("EyeSlot"))));
		DummySkel->GetMaterials().Add(FSkeletalMaterial(BrownSkinMic, FName(TEXT("SkinSlot"))));

		AActor* SkinActor = World->SpawnActor<AActor>();
		ON_SCOPE_EXIT { if (IsValid(SkinActor)) SkinActor->Destroy(); };
		USkeletalMeshComponent* BodyComp = NewObject<USkeletalMeshComponent>(SkinActor, TEXT("Body"));
		BodyComp->SetSkeletalMesh(DummySkel.Get());
		BodyComp->SetMaterial(0, EyeMic);
		BodyComp->SetMaterial(1, BrownSkinMic);
		SkinActor->SetRootComponent(BodyComp);
		BodyComp->RegisterComponent();

		USkeletalMeshComponent* FaceComp = NewObject<USkeletalMeshComponent>(SkinActor, TEXT("Face"));
		FaceComp->SetSkeletalMesh(DummySkel.Get());
		FaceComp->SetMaterial(0, EyeMic);
		FaceComp->SetMaterial(1, SkyeHeadMic);
		FaceComp->SetupAttachment(BodyComp);
		FaceComp->RegisterComponent();

		const FADOMetaHumanBakedTextureSeamReport SkinRep = Sub->AuditMetaHumanBakedTextureSeams(BodyComp, FaceComp, 0.5f, 1.2f);
		TestTrue(FString::Printf(TEXT("MI_Brown_Skin selected over MI_EyeLeft (BodyMicroSkinTiling=%.1f)"), SkinRep.BodyMicroSkinTiling),
			FMath::IsNearlyEqual(SkinRep.BodyMicroSkinTiling, 10.0f, 0.1f));
		TestTrue(FString::Printf(TEXT("MI_Skye_Head selected over MI_EyeLeft (HeadMicroSkinTiling=%.1f)"), SkinRep.HeadMicroSkinTiling),
			FMath::IsNearlyEqual(SkinRep.HeadMicroSkinTiling, 2.0f, 0.1f));
		TestTrue(TEXT("Token-aware skin selection detects micro-tiling mismatch between MI_Brown_Skin and MI_Skye_Head"),
			SkinRep.bMicroTilingMismatch);
	}

	// 3. Bug #44 & #49: AutoFixMetaHumanBreastLodParity survives short/missing ImportedModel LODModels AND cleans BonesToRemove on LOD 0
	{
		const TArray<ADOPoseTestHelpers::FBoneDef> PecBones = {
			{ TEXT("root"),           INDEX_NONE, FTransform::Identity },
			{ TEXT("spine_04"),       0, FTransform(FVector(0.0, 0.0, 120.0)) },
			{ TEXT("clavicle_l"),     1, FTransform(FVector(10.0, 0.0, 15.0)) },
			{ TEXT("clavicle_pec_l"), 2, FTransform(FVector(5.0, 12.0, -4.0)) }
		};
		TStrongObjectPtr<USkeletalMesh> TwoLodPecMesh(ADOPoseTestHelpers::BuildSkeletonOnlyMesh(TEXT("BH4_ShortImportedModel"), PecBones, 2));
		// BuildSkeletonOnlyMesh populates LODInfo for 2 LODs without populating ImportedModel->LODModels[0..1] -> reproduces Bug #44 crash!
		USkeletalMeshLODSettings* SharedSettings = NewObject<USkeletalMeshLODSettings>(GetTransientPackage(), NAME_None, RF_Transient);
		TwoLodPecMesh->SetLODSettings(SharedSettings);
		for (int32 LodIdx = 0; LodIdx < 2; ++LodIdx)
		{
			if (FSkeletalMeshLODInfo* LI = TwoLodPecMesh->GetLODInfo(LodIdx))
			{
				FBoneReference BR;
				BR.BoneName = FName(TEXT("clavicle_pec_l"));
				LI->BonesToRemove.Add(BR);
			}
		}

		AActor* PecActor = World->SpawnActor<AActor>();
		ON_SCOPE_EXIT { if (IsValid(PecActor)) PecActor->Destroy(); };
		USkeletalMeshComponent* PecComp = NewObject<USkeletalMeshComponent>(PecActor, TEXT("Body"));
		PecComp->SetSkeletalMesh(TwoLodPecMesh.Get());
		PecActor->SetRootComponent(PecComp);
		PecComp->RegisterComponent();

		const FADOMetaHumanBreastLodFixReport PecFix = Sub->AutoFixMetaHumanBreastLodParity(PecComp, true, false, false, 3.0f, false);
		TestTrue(FString::Printf(TEXT("Bug #44: AutoFixMetaHumanBreastLodParity succeeds safely with missing ImportedModel LODModels (%s)"), *PecFix.SummaryLog), PecFix.bSuccess);
		TestTrue(TEXT("Bug #44: Cloned mesh-local LODSettings without crashing"), PecFix.bClonedLocalLodSettings);
		TestEqual(TEXT("Bug #49: Restored clavicle_pec_l from BonesToRemove on BOTH LOD 0 and LOD 1"), PecFix.RestoredBonesInLodInfoCount, 2);
		TestEqual(TEXT("Bug #49: LOD 0 BonesToRemove is now empty"), TwoLodPecMesh->GetLODInfo(0)->BonesToRemove.Num(), 0);
	}

	// 4. Bug #55: AuditSkeletalBoneStretchAndProportions reports violating bone (not passing bone with larger |ln(ratio)|) under asymmetric bounds
	{
		const TArray<ADOPoseTestHelpers::FBoneDef> AsymBones = {
			{ TEXT("root"),       INDEX_NONE, FTransform::Identity },
			{ TEXT("spine_03"),   0, FTransform(FVector(0.0, 0.0, 100.0)) },
			{ TEXT("upperarm_l"), 1, FTransform(FVector(20.0, 0.0, 0.0)) },
			{ TEXT("hand_l"),     2, FTransform(FVector(20.0, 0.0, 0.0)) }
		};
		TStrongObjectPtr<USkeletalMesh> AsymMesh(ADOPoseTestHelpers::BuildSkeletonOnlyMesh(TEXT("BH4_AsymStretch"), AsymBones));
		AActor* AsymActor = World->SpawnActor<AActor>();
		ON_SCOPE_EXIT { if (IsValid(AsymActor)) AsymActor->Destroy(); };
		USkeletalMeshComponent* AsymComp = NewObject<USkeletalMeshComponent>(AsymActor, TEXT("Body"));
		AsymComp->SetSkeletalMesh(AsymMesh.Get());
		AsymActor->SetRootComponent(AsymComp);
		AsymComp->RegisterComponent();
		AsymComp->InitAnim(true);
		AsymComp->RefreshBoneTransforms();
		{
			TArray<FTransform>& CS = AsymComp->GetEditableComponentSpaceTransforms();
			CS = AsymComp->GetComponentSpaceTransforms();
			// upperarm_l: 20 -> 26 cm (1.30x, |ln|=0.262, PASSES MaxAllowed=1.50)
			// hand_l: 20 -> 17 cm (0.85x, |ln|=0.163, FAILS MinAllowed=0.90)
			CS[2].SetLocation(CS[1].GetLocation() + FVector(26.0, 0.0, 0.0));
			CS[3].SetLocation(CS[2].GetLocation() + FVector(17.0, 0.0, 0.0));
			AsymComp->ApplyEditedComponentSpaceTransforms();
		}
		const FADOSkeletalBoneStretchReport AsymRep = Sub->AuditSkeletalBoneStretchAndProportions(AsymComp, 1.50f, 0.90f, 1.0f);
		TestFalse(TEXT("Asymmetric stretch/compression fails audit"), AsymRep.bPassed);
		TestEqual(TEXT("Bug #55: WorstBoneName reports threshold-violating hand_l instead of passing upperarm_l"),
			AsymRep.WorstBoneName, FString(TEXT("hand_l")));
		TestEqual(TEXT("Bug #55: FailureCode is SKELETAL_POSE_BONE_COMPRESSION_DETECTED"),
			AsymRep.FailureCode, FString(TEXT("SKELETAL_POSE_BONE_COMPRESSION_DETECTED")));
	}

	// 5. Bug #56 & #57: NaniteOptics recurses into GetAttachedActors, excludes bHideSkin, and keeps bVirtualShadowMapsEnabled when r.Nanite=0
	{
		ADO_NS::FScopedIntCVarOverrides ScopedNanite(false);
		ScopedNanite.OverrideInt(TEXT("r.ForwardShading"), 0);
		ScopedNanite.OverrideInt(TEXT("r.Nanite"), 1);
		ScopedNanite.OverrideInt(TEXT("r.Nanite.ProjectEnabled"), 1);
		ScopedNanite.OverrideInt(TEXT("r.Nanite.AllowSkinnedMeshes"), 1);
		ScopedNanite.OverrideInt(TEXT("r.SkinnedMesh.RenderNanite"), 1);
		ScopedNanite.OverrideInt(TEXT("r.Shadow.Virtual.Enable"), 1);
		ScopedNanite.OverrideInt(TEXT("r.Shadow.Virtual.ProjectEnabled"), 1);

		TStrongObjectPtr<UStaticMesh> NaniteSM(NewObject<UStaticMesh>(GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), TEXT("BH4_AttachedNaniteSM")), RF_Transient));
		NaniteSM->GetNaniteSettings().bEnabled = true;

		AActor* ParentActor = World->SpawnActor<AActor>();
		AActor* ChildActor = World->SpawnActor<AActor>();
		ON_SCOPE_EXIT
		{
			if (IsValid(ChildActor)) ChildActor->Destroy();
			if (IsValid(ParentActor)) ParentActor->Destroy();
		};
		USceneComponent* ParentRoot = NewObject<USceneComponent>(ParentActor, TEXT("Root"));
		ParentActor->SetRootComponent(ParentRoot);
		ParentRoot->RegisterComponent();

		UStaticMeshComponent* ChildSMC = NewObject<UStaticMeshComponent>(ChildActor, TEXT("AttachedNaniteWeapon"));
		ChildSMC->SetStaticMesh(NaniteSM.Get());
		ChildSMC->CastShadow = true;
		ChildSMC->bOwnerNoSee = true;
		ChildSMC->bCastHiddenShadow = true;
		ChildActor->SetRootComponent(ChildSMC);
		ChildSMC->RegisterComponent();
		ChildActor->AttachToActor(ParentActor, FAttachmentTransformRules::KeepWorldTransform);

		const FADONaniteOpticsAuditReport AttachRep = Sub->AuditNaniteAssemblyAndShadowVisibility(ParentActor);
		TestFalse(TEXT("Bug #56: AuditNaniteAssemblyAndShadowVisibility recurses into GetAttachedActors"), AttachRep.bPassed);
		TestTrue(TEXT("Bug #56: Detects NANITE_OWNERSHIP_HIDDEN_SHADOW_DROPPED on attached child actor"),
			AttachRep.FailureCodes.Contains(TEXT("NANITE_OWNERSHIP_HIDDEN_SHADOW_DROPPED")));

		// Bug #57a: bHideSkin=1 skinned Nanite mesh does not false-flag under -NullRHI
		const TArray<ADOPoseTestHelpers::FBoneDef> HideBones = { { TEXT("root"), INDEX_NONE, FTransform::Identity } };
		TStrongObjectPtr<USkeletalMesh> NaniteSkel(ADOPoseTestHelpers::BuildSkeletonOnlyMesh(TEXT("BH4_HideSkinNanite"), HideBones));
		{
			FMeshNaniteSettings HideNS = NaniteSkel->GetNaniteSettings();
			HideNS.bEnabled = true;
			NaniteSkel->SetNaniteSettings(HideNS);
		}
		AActor* HideActor = World->SpawnActor<AActor>();
		ON_SCOPE_EXIT { if (IsValid(HideActor)) HideActor->Destroy(); };
		USkeletalMeshComponent* HideComp = NewObject<USkeletalMeshComponent>(HideActor, TEXT("HiddenSkin"));
		HideComp->SetSkeletalMesh(NaniteSkel.Get());
		HideComp->CastShadow = true;
		HideComp->bOwnerNoSee = true;
		HideComp->bCastHiddenShadow = true;
		HideComp->bHideSkin = true;
		HideActor->SetRootComponent(HideComp);
		HideComp->RegisterComponent();
		const FADONaniteOpticsAuditReport HideRep = Sub->AuditNaniteAssemblyAndShadowVisibility(HideActor);
		TestTrue(FString::Printf(TEXT("Bug #57: bHideSkin=1 skinned primitive is excluded from Nanite hidden-shadow defect (%s)"), *HideRep.SummaryLog),
			HideRep.bPassed);

		// Bug #57b: bVirtualShadowMapsEnabled stays true when runtime r.Nanite=0 as long as r.Nanite.ProjectEnabled=1
		ScopedNanite.OverrideInt(TEXT("r.Nanite"), 0);
		const FADONaniteOpticsAuditReport VsmRep = Sub->AuditNaniteAssemblyAndShadowVisibility(HideActor);
		TestTrue(TEXT("Bug #57: bVirtualShadowMapsEnabled remains true when runtime r.Nanite=0 and r.Nanite.ProjectEnabled=1"),
			VsmRep.bVirtualShadowMapsEnabled);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADO_BugHunt4Wave3RegressionsTest,
	"AgentDataOptics.BugHunt4.Wave3Regressions",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADO_BugHunt4Wave3RegressionsTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("UAgentDataOpticsSubsystem registered"), Sub);
	if (!Sub) return false;

	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("Preview world valid"), World);
	if (!World) return false;

	// 1. Bug #66 & #67 & #70: Standalone Lumen Reflections must NOT set bLumenCardSharingActive;
	//    r.Lumen.DiffuseIndirect.Allow=0 must trigger DFAO_HISTORY_VELOCITY_UV_OFFSET_RISK even when DynamicGiMethod==1;
	//    r.MegaLights.HardwareRayTracing=0 must disable MegaLights so classic RT Shadows capsule leak is caught.
	{
		ADO_NS::FScopedIntCVarOverrides ScopedInt(false);
		ADOTestHelpers::FScopedFloatCVarOverrides ScopedFlt;

		// #66: Standalone Lumen Reflections (GI = None (0), Reflections = Lumen (1), HWRT + HitLighting allowed)
		ScopedInt.OverrideInt(TEXT("r.DynamicGlobalIlluminationMethod"), 0);
		ScopedInt.OverrideInt(TEXT("r.ReflectionMethod"), 1);
		ScopedInt.OverrideInt(TEXT("r.Lumen.DiffuseIndirect.Allow"), 1);
		ScopedInt.OverrideInt(TEXT("r.Lumen.Reflections.Allow"), 1);
		ScopedInt.OverrideInt(TEXT("r.RayTracing"), 1);
		ScopedInt.OverrideInt(TEXT("r.RayTracing.Enable"), 1);
		ScopedInt.OverrideInt(TEXT("r.Lumen.HardwareRayTracing"), 1);
		ScopedInt.OverrideInt(TEXT("r.Lumen.HardwareRayTracing.HitLighting.Allowed"), 1);
		ScopedInt.OverrideInt(TEXT("r.Nanite"), 1);
		ScopedInt.OverrideInt(TEXT("r.Nanite.ProjectEnabled"), 1);
		ScopedInt.OverrideInt(TEXT("r.LumenScene.SurfaceCache.AllowCardSharing"), 1);
		ScopedInt.OverrideInt(TEXT("r.LumenScene.SurfaceCache.DetectCardSharingCompatibility"), 1);
		ScopedInt.OverrideInt(TEXT("r.LumenScene.SurfaceCache.CullUndergroundTexels"), 0);

		const FADOLumenLightingHazardsReport StandaloneReflRep = Sub->AuditLumenAndRayTracingSceneHazards(World);
		TestTrue(TEXT("Bug #66: Standalone Lumen Reflections activates bLumenHardwareRayTracingActive"),
			StandaloneReflRep.bLumenHardwareRayTracingActive);
		TestFalse(TEXT("Bug #66: Standalone Lumen Reflections does NOT activate bLumenCardSharingActive (requires Lumen Diffuse GI)"),
			StandaloneReflRep.bLumenCardSharingActive);

		// #67: DynamicGiMethod == 1 with r.Lumen.DiffuseIndirect.Allow == 0 falls back to DFAO
		AActor* SkyActor = World->SpawnActor<AActor>();
		ON_SCOPE_EXIT { if (IsValid(SkyActor)) SkyActor->Destroy(); };
		USkyLightComponent* SkyComp = NewObject<USkyLightComponent>(SkyActor, TEXT("BH4_MovableSky"));
		SkyComp->Mobility = EComponentMobility::Movable;
		SkyComp->CastShadows = true;
		SkyActor->SetRootComponent(SkyComp);
		SkyComp->RegisterComponent();

		ScopedInt.OverrideInt(TEXT("r.DynamicGlobalIlluminationMethod"), 1);
		ScopedInt.OverrideInt(TEXT("r.Lumen.DiffuseIndirect.Allow"), 0);
		ScopedInt.OverrideInt(TEXT("r.GenerateMeshDistanceFields"), 1);
		ScopedInt.OverrideInt(TEXT("r.DistanceFieldAO"), 1);
		ScopedInt.OverrideInt(TEXT("r.AOUseHistory"), 1);
		ScopedInt.OverrideInt(TEXT("r.AOQuality"), 2);
		ScopedFlt.OverrideFloat(TEXT("r.ScreenPercentage"), 75.0f);

		const FADOLumenLightingHazardsReport DfaoRep = Sub->AuditLumenAndRayTracingSceneHazards(World);
		TestTrue(FString::Printf(TEXT("Bug #67: r.Lumen.DiffuseIndirect.Allow=0 trips DFAO_HISTORY_VELOCITY_UV_OFFSET_RISK (%s)"), *DfaoRep.SummaryLog),
			DfaoRep.bDfaoHistoryVelocityOffsetRisk && DfaoRep.FailureCodes.Contains(TEXT("DFAO_HISTORY_VELOCITY_UV_OFFSET_RISK")));

		// #70: r.MegaLights.HardwareRayTracing == 0 disables MegaLights even when EnableForProject == 1
		AActor* SpotActor = World->SpawnActor<AActor>();
		ON_SCOPE_EXIT { if (IsValid(SpotActor)) SpotActor->Destroy(); };
		USpotLightComponent* SpotComp = NewObject<USpotLightComponent>(SpotActor, TEXT("BH4_MegaHwrtSpot"));
		SpotComp->SourceLength = 60.0f;
		SpotComp->CastShadows = true;
		SpotComp->bAllowMegaLights = true;
		SpotComp->CastRaytracedShadow = ECastRayTracedShadow::Enabled;
		SpotActor->SetRootComponent(SpotComp);
		SpotComp->RegisterComponent();

		ScopedInt.OverrideInt(TEXT("r.RayTracing.Shadows.Supported"), 1);
		ScopedInt.OverrideInt(TEXT("r.RayTracing.Shadows.Lights.Spot"), 1);
		ScopedInt.OverrideInt(TEXT("r.MegaLights.Supported"), 1);
		ScopedInt.OverrideInt(TEXT("r.MegaLights.Allowed"), 1);
		ScopedInt.OverrideInt(TEXT("r.MegaLights.EnableForProject"), 1);
		ScopedInt.OverrideInt(TEXT("r.MegaLights.HardwareRayTracing"), 0);
		ScopedFlt.OverrideFloat(TEXT("r.RayTracing.Shadows.AvoidSelfIntersectionTraceDistance"), 1.0f);

		const FADOLumenLightingHazardsReport MegaOffRep = Sub->AuditLumenAndRayTracingSceneHazards(SpotComp);
		TestEqual(TEXT("Bug #70: r.MegaLights.HardwareRayTracing=0 falls back to classic RT shadows and flags capsule leak"),
			MegaOffRep.RtShadowCapsuleLeakLightCount, 1);
	}

	// 2. Bug #75: CurveAtlasRowParameter (bUseCustomPrimitiveData=true) inside a UMaterialFunction detected
	{
		ADO_NS::FScopedIntCVarOverrides ScopedCard(false);
		ScopedCard.OverrideInt(TEXT("r.DynamicGlobalIlluminationMethod"), 1);
		ScopedCard.OverrideInt(TEXT("r.ReflectionMethod"), 1);
		ScopedCard.OverrideInt(TEXT("r.Lumen.DiffuseIndirect.Allow"), 1);
		ScopedCard.OverrideInt(TEXT("r.Nanite"), 1);
		ScopedCard.OverrideInt(TEXT("r.Nanite.ProjectEnabled"), 1);
		ScopedCard.OverrideInt(TEXT("r.LumenScene.SurfaceCache.AllowCardSharing"), 1);
		ScopedCard.OverrideInt(TEXT("r.LumenScene.SurfaceCache.DetectCardSharingCompatibility"), 1);
		ScopedCard.OverrideInt(TEXT("r.LumenScene.SurfaceCache.CullUndergroundTexels"), 0);

		TStrongObjectPtr<UMaterialFunction> CurveFn(NewObject<UMaterialFunction>(
			GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterialFunction::StaticClass(), TEXT("BH4_CurveCpdFn")), RF_Transient));
		UMaterialExpressionCurveAtlasRowParameter* CurveParam = NewObject<UMaterialExpressionCurveAtlasRowParameter>(CurveFn.Get());
		CurveParam->bUseCustomPrimitiveData = true;
		CurveParam->PrimitiveDataIndex = 0;
		CurveFn->GetExpressionCollection().AddExpression(CurveParam);

		TStrongObjectPtr<UMaterial> MatWithFn(NewObject<UMaterial>(
			GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("BH4_MatCallingCurveFn")), RF_Transient));
		UMaterialExpressionMaterialFunctionCall* FnCall = NewObject<UMaterialExpressionMaterialFunctionCall>(MatWithFn.Get());
		FnCall->MaterialFunction = CurveFn.Get();
		MatWithFn->GetExpressionCollection().AddExpression(FnCall);

		const FADOLumenLightingHazardsReport CurveFnRep = Sub->AuditLumenAndRayTracingSceneHazards(MatWithFn.Get());
		TestFalse(TEXT("Bug #75: CurveAtlasRowParameter(CPD=true) inside UMaterialFunction fails card-sharing audit"), CurveFnRep.bPassed);
		TestEqual(TEXT("Bug #75: Reports LUMEN_CARD_SHARING_CPD_COLLISION"),
			CurveFnRep.FailureCode, FString(TEXT("LUMEN_CARD_SHARING_CPD_COLLISION")));
	}

	// 3. Bug #71: Explicit UInstancedStaticMeshComponent actor is audited by RunLevelGroundingDataOptics
	{
		UStaticMesh* EngineCube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
		TestNotNull(TEXT("Built-in /Engine/BasicShapes/Cube loaded"), EngineCube);
		if (EngineCube)
		{
			AActor* FloorActor = World->SpawnActor<AActor>();
			AActor* IsmActor = World->SpawnActor<AActor>();
			ON_SCOPE_EXIT
			{
				if (IsValid(IsmActor)) IsmActor->Destroy();
				if (IsValid(FloorActor)) FloorActor->Destroy();
			};
			UStaticMeshComponent* FloorSMC = NewObject<UStaticMeshComponent>(FloorActor, TEXT("BH4_Floor"));
			FloorSMC->SetStaticMesh(EngineCube);
			FloorSMC->SetWorldLocation(FVector(0.0, 0.0, -50.0));
			FloorSMC->SetWorldScale3D(FVector(10.0, 10.0, 1.0));
			FloorActor->SetRootComponent(FloorSMC);
			FloorSMC->RegisterComponent();

			UInstancedStaticMeshComponent* ISM = NewObject<UInstancedStaticMeshComponent>(IsmActor, TEXT("BH4_ISMProp"));
			ISM->SetStaticMesh(EngineCube);
			IsmActor->SetRootComponent(ISM);
			ISM->RegisterComponent();
			ISM->AddInstance(FTransform(FVector(0.0, 0.0, 60.0)), true); // Hovering +10 cm above Z=0 floor

			const FADOLevelGroundingReport IsmRep = Sub->RunLevelGroundingDataOptics({ IsmActor }, 15.0f, 25.0f, 200.0f, TEXT(""), World);
			TestEqual(TEXT("Bug #71: Explicit ISM actor is audited (not silently skipped)"), IsmRep.AuditedActorCount, 1);
		}
	}

	// 4. Bug #68: Translating skeletal character with backward foot skate MUST fail FOOT_SKATE_SLIP
	{
		const TArray<ADOPoseTestHelpers::FBoneDef> WalkBones = {
			{ TEXT("root"),   INDEX_NONE, FTransform::Identity },
			{ TEXT("pelvis"), 0, FTransform(FVector(0.0, 0.0, 90.0)) },
			{ TEXT("foot_l"), 1, FTransform(FVector(0.0, -12.0, -90.0)) },
			{ TEXT("foot_r"), 1, FTransform(FVector(0.0,  12.0, -90.0)) }
		};
		TStrongObjectPtr<USkeletalMesh> WalkSkel(ADOPoseTestHelpers::BuildSkeletonOnlyMesh(TEXT("BH4_SkateSkel"), WalkBones));
		TStrongObjectPtr<UAnimSequence> SkateAnim(NewObject<UAnimSequence>(
			GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UAnimSequence::StaticClass(), TEXT("BH4_BackSkateAnim")), RF_Transient));
		SkateAnim->SetSkeleton(WalkSkel->GetSkeleton());
		{
			IAnimationDataController& Ctrl = SkateAnim->GetController();
			Ctrl.OpenBracket(FText::FromString(TEXT("BuildBackSkateAnim")));
			Ctrl.InitializeModel();
			Ctrl.SetFrameRate(FFrameRate(30, 1));
			Ctrl.SetNumberOfFrames(30); // 1.0 s

			// Pelvis translates forward (+X at +200 cm/s) while BOTH planted feet skate backward (-X at -80 cm/s in world)!
			constexpr int32 NumKeys = 31;
			TArray<FVector3f> PelvisPos, FootLPos, FootRPos;
			TArray<FQuat4f> IdentRot;
			TArray<FVector3f> UnitScale;
			PelvisPos.SetNum(NumKeys);
			FootLPos.SetNum(NumKeys);
			FootRPos.SetNum(NumKeys);
			IdentRot.Init(FQuat4f::Identity, NumKeys);
			UnitScale.Init(FVector3f::OneVector, NumKeys);
			for (int32 k = 0; k < NumKeys; ++k)
			{
				const float t = static_cast<float>(k) / 30.0f;
				const float Px = 200.0f * t;       // +200 cm/s forward
				const float FxWorld = -80.0f * t;  // -80 cm/s backward foot skate
				PelvisPos[k] = FVector3f(Px, 0.0f, 90.0f);
				// Foot local relative to pelvis: FxWorld - Px
				FootLPos[k] = FVector3f(FxWorld - Px, -12.0f, -90.0f);
				FootRPos[k] = FVector3f(FxWorld - Px,  12.0f, -90.0f);
			}
			Ctrl.AddBoneCurve(TEXT("pelvis"));
			Ctrl.SetBoneTrackKeys(TEXT("pelvis"), PelvisPos, IdentRot, UnitScale);
			Ctrl.AddBoneCurve(TEXT("foot_l"));
			Ctrl.SetBoneTrackKeys(TEXT("foot_l"), FootLPos, IdentRot, UnitScale);
			Ctrl.AddBoneCurve(TEXT("foot_r"));
			Ctrl.SetBoneTrackKeys(TEXT("foot_r"), FootRPos, IdentRot, UnitScale);
			Ctrl.NotifyPopulated();
			Ctrl.CloseBracket();
		}

		AActor* SkateActor = World->SpawnActor<AActor>();
		ON_SCOPE_EXIT { if (IsValid(SkateActor)) SkateActor->Destroy(); };
		USkeletalMeshComponent* SkateComp = NewObject<USkeletalMeshComponent>(SkateActor, TEXT("BH4_SkateComp"));
		SkateComp->SetSkeletalMesh(WalkSkel.Get());
		SkateActor->SetRootComponent(SkateComp);
		SkateComp->RegisterComponent();
		SkateComp->InitAnim(true);

		const FADOLocomotionVatReport SkateRep = Sub->RunLocomotionVatDataOptics(
			SkateComp, SkateAnim.Get(), 8, 1.0f, 0.01f, 5000.0f, 25.0f, TEXT(""));
		TestFalse(FString::Printf(TEXT("Bug #68: Translating character with -80 cm/s backward foot skate fails (slide=%.1f cm/s, %s)"),
			SkateRep.PeakFootSlideCmPerSec, *SkateRep.SummaryLog), SkateRep.bPassed);
		TestTrue(TEXT("Bug #68: Detects foot skate (not masked by treadmill belt)"), SkateRep.bDetectedFootSkate);
		TestTrue(TEXT("Bug #68: Measured skate speed >= 60 cm/s"), SkateRep.PeakFootSlideCmPerSec >= 60.0f);

		// Severe skate guard: +100 cm/s forward pelvis with -300 cm/s backward foot skate must NOT loosen bPelvisStationary
		TStrongObjectPtr<UAnimSequence> SevereSkateAnim(NewObject<UAnimSequence>(
			GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UAnimSequence::StaticClass(), TEXT("BH4_SevereBackSkateAnim")), RF_Transient));
		SevereSkateAnim->SetSkeleton(WalkSkel->GetSkeleton());
		{
			IAnimationDataController& Ctrl = SevereSkateAnim->GetController();
			Ctrl.OpenBracket(FText::FromString(TEXT("BuildSevereBackSkateAnim")));
			Ctrl.InitializeModel();
			Ctrl.SetFrameRate(FFrameRate(30, 1));
			Ctrl.SetNumberOfFrames(30);
			constexpr int32 NumKeys = 31;
			TArray<FVector3f> PelvisPos, FootLPos, FootRPos;
			TArray<FQuat4f> IdentRot;
			TArray<FVector3f> UnitScale;
			PelvisPos.SetNum(NumKeys);
			FootLPos.SetNum(NumKeys);
			FootRPos.SetNum(NumKeys);
			IdentRot.Init(FQuat4f::Identity, NumKeys);
			UnitScale.Init(FVector3f::OneVector, NumKeys);
			for (int32 k = 0; k < NumKeys; ++k)
			{
				const float t = static_cast<float>(k) / 30.0f;
				const float Px = 100.0f * t;        // +100 cm/s forward
				const float FxWorld = -300.0f * t;  // -300 cm/s severe backward skate
				PelvisPos[k] = FVector3f(Px, 0.0f, 90.0f);
				FootLPos[k] = FVector3f(FxWorld - Px, -12.0f, -90.0f);
				FootRPos[k] = FVector3f(FxWorld - Px,  12.0f, -90.0f);
			}
			Ctrl.AddBoneCurve(TEXT("pelvis"));
			Ctrl.SetBoneTrackKeys(TEXT("pelvis"), PelvisPos, IdentRot, UnitScale);
			Ctrl.AddBoneCurve(TEXT("foot_l"));
			Ctrl.SetBoneTrackKeys(TEXT("foot_l"), FootLPos, IdentRot, UnitScale);
			Ctrl.AddBoneCurve(TEXT("foot_r"));
			Ctrl.SetBoneTrackKeys(TEXT("foot_r"), FootRPos, IdentRot, UnitScale);
			Ctrl.NotifyPopulated();
			Ctrl.CloseBracket();
		}
		const FADOLocomotionVatReport SevereSkateRep = Sub->RunLocomotionVatDataOptics(
			SkateComp, SevereSkateAnim.Get(), 8, 1.0f, 0.01f, 5000.0f, 25.0f, TEXT(""));
		TestFalse(FString::Printf(TEXT("Bug #68 severe skate (+100 pelvis, -300 foot) MUST fail FOOT_SKATE_SLIP (slide=%.1f cm/s)"),
			SevereSkateRep.PeakFootSlideCmPerSec), SevereSkateRep.bPassed);
		TestTrue(TEXT("Bug #68 severe skate detects foot skate >= 250 cm/s"),
			SevereSkateRep.bDetectedFootSkate && SevereSkateRep.PeakFootSlideCmPerSec >= 250.0f);
	}

	// 5. Bug #79 & #86: CDO / template objects are rejected cleanly across subsystem entry points
	{
		UStaticMeshComponent* SmcCdo = GetMutableDefault<UStaticMeshComponent>();
		AActor* ActorCdo = GetMutableDefault<AActor>();
		UBorder* WidgetCdo = GetMutableDefault<UBorder>();

		const FADONiagaraVfxOpticsReport VfxCdoRep = Sub->RunNiagaraVfxDataOptics(SmcCdo);
		TestFalse(TEXT("Bug #79/#86: RunNiagaraVfxDataOptics rejects CDO component"), VfxCdoRep.bPassed);
		TestEqual(TEXT("Bug #86: RunNiagaraVfxDataOptics sets FailureCode=VFX_CAPTURE_FAILED on template"),
			VfxCdoRep.FailureCode, FString(TEXT("VFX_CAPTURE_FAILED")));

		const FADONiagaraVfxOpticsReport VfxNullRep = Sub->RunNiagaraVfxDataOptics(nullptr);
		TestEqual(TEXT("Bug #86: RunNiagaraVfxDataOptics sets FailureCode=VFX_CAPTURE_FAILED on nullptr"),
			VfxNullRep.FailureCode, FString(TEXT("VFX_CAPTURE_FAILED")));

		const FADOUmgHudOpticsReport UmgCdoRep = Sub->RunUmgWidgetDataOptics(WidgetCdo);
		TestFalse(TEXT("Bug #79: RunUmgWidgetDataOptics rejects CDO widget"), UmgCdoRep.bPassed);
		TestEqual(TEXT("Bug #79: RunUmgWidgetDataOptics sets HUD_NULL_WIDGET on CDO"),
			UmgCdoRep.FailureCode, FString(TEXT("HUD_NULL_WIDGET")));

		const FADOLumenLookdevReport LookCdoRep = Sub->RunLumenLookdevDataOptics(ActorCdo);
		TestFalse(TEXT("Bug #79: RunLumenLookdevDataOptics rejects CDO actor"), LookCdoRep.bPassed);
		TestEqual(TEXT("Bug #79: RunLumenLookdevDataOptics sets LUMEN_NO_FOREGROUND_PIXELS on CDO"),
			LookCdoRep.FailureCode, FString(TEXT("LUMEN_NO_FOREGROUND_PIXELS")));
	}

	// 6. Bug #83: Ultrawide 3840x1080 hairline divider inside 16:9 safe-zone PASSES,
	//    while a hollow low-contrast outlined UI box border (240x80) FAILS WCAG!
	{
		const FString Dir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentDataOpticsTests/Wave3Umg"));
		ADOTestHelpers::CleanTestDir(Dir);
		ON_SCOPE_EXIT { ADOTestHelpers::CleanTestDir(Dir); };
		IFileManager::Get().MakeDirectory(*Dir, true);

		// 6a: 3840x1080 ultrawide canvas (16:9 safe zone = X in [960, 2880), width 1920 -> min divider = 480 px).
		// Draw a dark panel (600x200) centered inside the 16:9 safe zone with crisp white text-like bars + a 560 px subtle 1px grey divider.
		{
			constexpr int32 W = 3840, H = 1080;
			TArray<FColor> Px;
			Px.Init(FColor(0, 0, 0, 0), W * H);
			const int32 PanX0 = 1620, PanX1 = 2220, PanY0 = 440, PanY1 = 640;
			for (int32 y = PanY0; y < PanY1; ++y)
			{
				for (int32 x = PanX0; x < PanX1; ++x)
				{
					Px[y * W + x] = FColor(20, 22, 26, 255);
				}
			}
			// Crisp white text strokes (6px tall bars, plenty of edge pixels)
			for (int32 y = 470; y < 482; ++y)
			{
				for (int32 x = 1660; x < 1900; x += 24)
				{
					for (int32 gx = 0; gx < 14; ++gx) Px[y * W + (x + gx)] = FColor(245, 245, 245, 255);
				}
			}
			// 560 px subtle 1px grey divider (> 1920/4 = 480, < 3840/4 = 960!) with NO vertical box corners
			for (int32 x = 1640; x < 2200; ++x)
			{
				Px[540 * W + x] = FColor(62, 65, 72, 255);
			}
			const FString PngPath = Dir / TEXT("uw_hairline.png");
			TestTrue(TEXT("Saved 3840x1080 hairline PNG"), ADO_NS::SaveColorBufferToPng(PngPath, W, H, Px));
			const FADOUmgHudOpticsReport UwRep = Sub->RunUmgHudPngDataOptics(PngPath, TEXT(""), 0.01f, 3.0f, 3.0f, TEXT(""));
			TestTrue(FString::Printf(TEXT("Bug #83: 560px hairline divider inside 3840x1080 16:9 safe zone passes (%s)"), *UwRep.SummaryLog),
				UwRep.bPassed);
		}

		// 6b: 640x360 dark panel containing a 260x80 HOLLOW low-contrast outlined box (1px dark-grey outline on black, ~1.4:1 WCAG)
		{
			constexpr int32 W = 640, H = 360;
			TArray<FColor> Px;
			Px.Init(FColor(18, 20, 24, 255), W * H);
			const int32 Bx0 = 190, Bx1 = 450, By0 = 140, By1 = 220;
			const FColor LowOutline(56, 58, 64, 255);
			for (int32 x = Bx0; x <= Bx1; ++x)
			{
				Px[By0 * W + x] = LowOutline;
				Px[By1 * W + x] = LowOutline;
			}
			for (int32 y = By0; y <= By1; ++y)
			{
				Px[y * W + Bx0] = LowOutline;
				Px[y * W + Bx1] = LowOutline;
			}
			const FString BoxPath = Dir / TEXT("hollow_low_contrast_box.png");
			TestTrue(TEXT("Saved hollow box PNG"), ADO_NS::SaveColorBufferToPng(BoxPath, W, H, Px));
			const FADOUmgHudOpticsReport BoxRep = Sub->RunUmgHudPngDataOptics(BoxPath, TEXT(""), 0.01f, 3.0f, 3.0f, TEXT(""));
			TestFalse(FString::Printf(TEXT("Bug #83: Hollow low-contrast 260x80 outlined UI box border MUST fail WCAG (%s)"), *BoxRep.SummaryLog),
				BoxRep.bPassed);
			TestEqual(TEXT("Bug #83: Hollow box reports HUD_LOW_INTERNAL_TEXT_CONTRAST"),
				BoxRep.FailureCode, FString(TEXT("HUD_LOW_INTERNAL_TEXT_CONTRAST")));
		}

		// 6c: Full-width hollow low-contrast outlined box touching canvas edges (x=0..W-1) MUST also fail WCAG
		{
			constexpr int32 W = 640, H = 360;
			TArray<FColor> Px;
			Px.Init(FColor(18, 20, 24, 255), W * H);
			const int32 Bx0 = 0, Bx1 = W - 1, By0 = 120, By1 = 240;
			const FColor LowOutline(56, 58, 64, 255);
			for (int32 x = Bx0; x <= Bx1; ++x)
			{
				Px[By0 * W + x] = LowOutline;
				Px[By1 * W + x] = LowOutline;
			}
			for (int32 y = By0; y <= By1; ++y)
			{
				Px[y * W + Bx0] = LowOutline;
				Px[y * W + Bx1] = LowOutline;
			}
			const FString EdgeBoxPath = Dir / TEXT("edge_hollow_low_contrast_box.png");
			TestTrue(TEXT("Saved edge-touching hollow box PNG"), ADO_NS::SaveColorBufferToPng(EdgeBoxPath, W, H, Px));
			const FADOUmgHudOpticsReport EdgeBoxRep = Sub->RunUmgHudPngDataOptics(EdgeBoxPath, TEXT(""), 0.01f, 3.0f, 3.0f, TEXT(""));
			TestFalse(FString::Printf(TEXT("Bug #83 edge-touching full-width hollow box MUST fail WCAG (%s)"), *EdgeBoxRep.SummaryLog),
				EdgeBoxRep.bPassed);
			TestEqual(TEXT("Bug #83 edge-touching hollow box reports HUD_LOW_INTERNAL_TEXT_CONTRAST"),
				EdgeBoxRep.FailureCode, FString(TEXT("HUD_LOW_INTERNAL_TEXT_CONTRAST")));
		}
	}

	// 7. Bug #87: RunExternalLearnedCharacterOptics with empty RoiDirectory does NOT delete files
	{
		const FString SentinelDir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentDataOpticsTests/Wave3Bridge"));
		ADOTestHelpers::CleanTestDir(SentinelDir);
		ON_SCOPE_EXIT { ADOTestHelpers::CleanTestDir(SentinelDir); };
		IFileManager::Get().MakeDirectory(*SentinelDir, true);
		const FString SentinelJson = SentinelDir / TEXT("learned_optics_report.json");
		FFileHelper::SaveStringToFile(TEXT("{\"sentinel\":true}"), *SentinelJson);

		const FADOExternalLearnedOpticsReport EmptyRoiRep = Sub->RunExternalLearnedCharacterOptics(
			TEXT(""), TEXT(""), TEXT("realistic"), SentinelDir);
		TestFalse(TEXT("Bug #87: Empty RoiDirectory fails cleanly"), EmptyRoiRep.bPassed);
		TestTrue(TEXT("Bug #87: Existing report JSON was NOT deleted when RoiDirectory was empty"),
			IFileManager::Get().FileExists(*SentinelJson));
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADO_GroomRawMaterialAndCardsParityTest,
	"AgentDataOptics.Groom.RawMaterialDetectionAndCardsSlotParity",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADO_GroomRawMaterialAndCardsParityTest::RunTest(const FString& Parameters)
{
	UClass* GroomCompClass = FindFirstObject<UClass>(TEXT("GroomComponent"), EFindFirstObjectOptions::NativeFirst);
	UClass* GroomAssetClass = FindFirstObject<UClass>(TEXT("GroomAsset"), EFindFirstObjectOptions::NativeFirst);
	if (!GroomCompClass || !GroomAssetClass)
	{
		AddInfo(TEXT("HairStrandsCore plugin not loaded in this project — skipping Groom raw material parity test."));
		return true;
	}

	const FObjectPropertyBase* GroomAssetProp = CastField<FObjectPropertyBase>(GroomCompClass->FindPropertyByName(TEXT("GroomAsset")));
	const FArrayProperty* HairMatsProp = CastField<FArrayProperty>(GroomAssetClass->FindPropertyByName(TEXT("HairGroupsMaterials")));
	const FArrayProperty* HairRenProp = CastField<FArrayProperty>(GroomAssetClass->FindPropertyByName(TEXT("HairGroupsRendering")));
	const FArrayProperty* HairCardsProp = CastField<FArrayProperty>(GroomAssetClass->FindPropertyByName(TEXT("HairGroupsCards")));
	const FArrayProperty* HairLodProp = CastField<FArrayProperty>(GroomAssetClass->FindPropertyByName(TEXT("HairGroupsLOD")));
	if (!TestNotNull(TEXT("UGroomComponent::GroomAsset reflected"), GroomAssetProp) ||
		!TestNotNull(TEXT("UGroomAsset::HairGroupsMaterials reflected"), HairMatsProp) ||
		!TestNotNull(TEXT("UGroomAsset::HairGroupsRendering reflected"), HairRenProp) ||
		!TestNotNull(TEXT("UGroomAsset::HairGroupsCards reflected"), HairCardsProp) ||
		!TestNotNull(TEXT("UGroomAsset::HairGroupsLOD reflected"), HairLodProp))
	{
		return false;
	}

	const FStructProperty* MatStructProp = CastField<FStructProperty>(HairMatsProp->Inner);
	const FObjectPropertyBase* MatObjProp = (MatStructProp && MatStructProp->Struct)
		? CastField<FObjectPropertyBase>(MatStructProp->Struct->FindPropertyByName(TEXT("Material"))) : nullptr;
	const FNameProperty* MatSlotProp = (MatStructProp && MatStructProp->Struct)
		? CastField<FNameProperty>(MatStructProp->Struct->FindPropertyByName(TEXT("SlotName"))) : nullptr;
	const FStructProperty* RenStructProp = CastField<FStructProperty>(HairRenProp->Inner);
	const FNameProperty* RenSlotProp = (RenStructProp && RenStructProp->Struct)
		? CastField<FNameProperty>(RenStructProp->Struct->FindPropertyByName(TEXT("MaterialSlotName"))) : nullptr;
	const FStructProperty* CardStructProp = CastField<FStructProperty>(HairCardsProp->Inner);
	const FNameProperty* CardSlotProp = (CardStructProp && CardStructProp->Struct)
		? CastField<FNameProperty>(CardStructProp->Struct->FindPropertyByName(TEXT("MaterialSlotName"))) : nullptr;
	const FStructProperty* LodGroupStructProp = CastField<FStructProperty>(HairLodProp->Inner);
	const FArrayProperty* LodsArrProp = (LodGroupStructProp && LodGroupStructProp->Struct)
		? CastField<FArrayProperty>(LodGroupStructProp->Struct->FindPropertyByName(TEXT("LODs"))) : nullptr;
	const FStructProperty* LodStructProp = LodsArrProp ? CastField<FStructProperty>(LodsArrProp->Inner) : nullptr;
	const FBoolProperty* VisProp = (LodStructProp && LodStructProp->Struct)
		? CastField<FBoolProperty>(LodStructProp->Struct->FindPropertyByName(TEXT("bVisible"))) : nullptr;
	const FProperty* GeomProp = (LodStructProp && LodStructProp->Struct)
		? LodStructProp->Struct->FindPropertyByName(TEXT("GeometryType")) : nullptr;
	const FEnumProperty* GeomEnumProp = CastField<FEnumProperty>(GeomProp);
	const FByteProperty* GeomByteProp = CastField<FByteProperty>(GeomProp);
	if (!TestNotNull(TEXT("HairGroupsMaterials fields reflected"), MatObjProp) ||
		!TestNotNull(TEXT("HairGroupsMaterials.SlotName reflected"), MatSlotProp) ||
		!TestNotNull(TEXT("HairGroupsRendering.MaterialSlotName reflected"), RenSlotProp) ||
		!TestNotNull(TEXT("HairGroupsCards.MaterialSlotName reflected"), CardSlotProp) ||
		!TestNotNull(TEXT("HairGroupsLOD.LODs reflected"), LodsArrProp) ||
		!TestNotNull(TEXT("FHairLODSettings.bVisible reflected"), VisProp) ||
		!TestTrue(TEXT("FHairLODSettings.GeometryType reflected"), GeomEnumProp != nullptr || GeomByteProp != nullptr))
	{
		return false;
	}

	auto SetGeomType = [&](void* LodElem, int64 EnumVal)
	{
		if (GeomEnumProp && GeomEnumProp->GetUnderlyingProperty())
		{
			GeomEnumProp->GetUnderlyingProperty()->SetIntPropertyValue(
				GeomEnumProp->ContainerPtrToValuePtr<void>(LodElem), EnumVal);
		}
		else if (GeomByteProp)
		{
			GeomByteProp->SetPropertyValue_InContainer(LodElem, static_cast<uint8>(EnumVal));
		}
	};

	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("Preview world valid"), World);
	if (!World) return false;

	AActor* HostActor = World->SpawnActor<AActor>();
	ON_SCOPE_EXIT { if (IsValid(HostActor)) HostActor->Destroy(); };
	UMeshComponent* GroomComp = NewObject<UMeshComponent>(HostActor, GroomCompClass, TEXT("ADO_RawMatGroomComp"));
	HostActor->SetRootComponent(GroomComp);

	TStrongObjectPtr<UObject> GroomAsset(NewObject<UObject>(
		GetTransientPackage(), GroomAssetClass,
		MakeUniqueObjectName(GetTransientPackage(), GroomAssetClass, TEXT("ADO_RawMatGroomAsset")), RF_Transient));
	GroomAssetProp->SetObjectPropertyValue_InContainer(GroomComp, GroomAsset.Get());
	GroomComp->RegisterComponent();
	TestNotNull(TEXT("Registered GroomComp has live FSceneInterface so UGroomComponent::GetMaterial runs IsHairMaterialCompatible"), GroomComp->GetScene());

	// Materials:
	// Set bUsedWithHairStrands via UPROPERTY reflection (zero C4996 deprecation warning, zero SetMaterialUsage call).
	const FBoolProperty* HairStrandsUsageProp = FindFProperty<FBoolProperty>(UMaterial::StaticClass(), TEXT("bUsedWithHairStrands"));
	if (!TestNotNull(TEXT("UMaterial::bUsedWithHairStrands reflected"), HairStrandsUsageProp))
	{
		return false;
	}

	// 1) Valid Strands material (MATUSAGE_HairStrands + MSM_Hair + Opaque)
	TStrongObjectPtr<UMaterial> ValidStrandsMat(NewObject<UMaterial>(
		GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_ValidHairStrandsMat")), RF_Transient));
	HairStrandsUsageProp->SetPropertyValue_InContainer(ValidStrandsMat.Get(), true);
	ValidStrandsMat->SetShadingModel(MSM_Hair);
	ValidStrandsMat->BlendMode = BLEND_Opaque;

	// 2) Valid Cards material (no MATUSAGE_HairStrands, MSM_DefaultLit)
	TStrongObjectPtr<UMaterial> ValidCardsMat(NewObject<UMaterial>(
		GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_ValidHairCardsMat")), RF_Transient));
	HairStrandsUsageProp->SetPropertyValue_InContainer(ValidCardsMat.Get(), false);
	ValidCardsMat->SetShadingModel(MSM_DefaultLit);
	ValidCardsMat->BlendMode = BLEND_Masked;

	UMaterial* DefaultWorldGridMat = UMaterial::GetDefaultMaterial(MD_Surface);

	FScriptArrayHelper MatsHelper(HairMatsProp, HairMatsProp->ContainerPtrToValuePtr<void>(GroomAsset.Get()));
	FScriptArrayHelper RenHelper(HairRenProp, HairRenProp->ContainerPtrToValuePtr<void>(GroomAsset.Get()));
	FScriptArrayHelper CardsHelper(HairCardsProp, HairCardsProp->ContainerPtrToValuePtr<void>(GroomAsset.Get()));
	FScriptArrayHelper LodGroupsHelper(HairLodProp, HairLodProp->ContainerPtrToValuePtr<void>(GroomAsset.Get()));

	// Case 1: Empty HairGroupsMaterials + no OverrideMaterials -> legitimate procedural HairDefaultMaterial (valid)
	MatsHelper.EmptyValues();
	RenHelper.EmptyValues();
	CardsHelper.EmptyValues();
	LodGroupsHelper.EmptyValues();
	GroomComp->OverrideMaterials.Reset();
	TestFalse(TEXT("Case 1: Empty HairGroupsMaterials with no override is valid"),
		ADO_NS::CheckComponentHasFallbackOrInvalidMaterial(GroomComp, false));

	// Case 2: OverrideMaterials[0] = WorldGridMaterial on empty HairGroupsMaterials MUST be flagged (not masked by HairDefaultMaterial!)
	GroomComp->OverrideMaterials = { DefaultWorldGridMat };
	TestTrue(TEXT("Case 2: WorldGrid OverrideMaterials[0] on Groom is caught (not masked by UGroomComponent::GetMaterial)"),
		ADO_NS::CheckComponentHasFallbackOrInvalidMaterial(GroomComp, false));
	GroomComp->OverrideMaterials.Reset();

	// Case 3: Strands group bound to non-HairStrands material -> MUST fail
	MatsHelper.Resize(1);
	MatObjProp->SetObjectPropertyValue_InContainer(MatsHelper.GetRawPtr(0), ValidCardsMat.Get());
	MatSlotProp->SetPropertyValue_InContainer(MatsHelper.GetRawPtr(0), FName(TEXT("Hair_Strands")));
	RenHelper.Resize(1);
	RenSlotProp->SetPropertyValue_InContainer(RenHelper.GetRawPtr(0), FName(TEXT("Hair_Strands")));
	LodGroupsHelper.Resize(1);
	{
		FScriptArrayHelper LodsHelper(LodsArrProp, LodsArrProp->ContainerPtrToValuePtr<void>(LodGroupsHelper.GetRawPtr(0)));
		LodsHelper.Resize(1);
		VisProp->SetPropertyValue_InContainer(LodsHelper.GetRawPtr(0), true);
		SetGeomType(LodsHelper.GetRawPtr(0), 0); // EGroomGeometryType::Strands
	}
	TestTrue(TEXT("Case 3: Strands slot with missing MATUSAGE_HairStrands / MSM_Hair is caught"),
		ADO_NS::CheckComponentHasFallbackOrInvalidMaterial(GroomComp, false));

	// Case 4: Same Strands group with ValidStrandsMat -> MUST pass
	MatObjProp->SetObjectPropertyValue_InContainer(MatsHelper.GetRawPtr(0), ValidStrandsMat.Get());
	TestFalse(TEXT("Case 4: Strands slot with MATUSAGE_HairStrands + MSM_Hair + Opaque passes"),
		ADO_NS::CheckComponentHasFallbackOrInvalidMaterial(GroomComp, false));

	// Case 5: Cards-only GroomAsset at slot 0 with default HairGroupsRendering[0].MaterialSlotName == NAME_None -> MUST pass (no false positive!)
	MatObjProp->SetObjectPropertyValue_InContainer(MatsHelper.GetRawPtr(0), ValidCardsMat.Get());
	MatSlotProp->SetPropertyValue_InContainer(MatsHelper.GetRawPtr(0), FName(TEXT("Hair_Cards")));
	RenSlotProp->SetPropertyValue_InContainer(RenHelper.GetRawPtr(0), NAME_None);
	CardsHelper.Resize(1);
	CardSlotProp->SetPropertyValue_InContainer(CardsHelper.GetRawPtr(0), FName(TEXT("Hair_Cards")));
	{
		FScriptArrayHelper LodsHelper(LodsArrProp, LodsArrProp->ContainerPtrToValuePtr<void>(LodGroupsHelper.GetRawPtr(0)));
		LodsHelper.Resize(1);
		VisProp->SetPropertyValue_InContainer(LodsHelper.GetRawPtr(0), true);
		SetGeomType(LodsHelper.GetRawPtr(0), 1); // EGroomGeometryType::Cards
	}
	TestFalse(TEXT("Case 5: Cards-only slot 0 with default HairGroupsRendering[0]=NAME_None passes without Strands false positive"),
		ADO_NS::CheckComponentHasFallbackOrInvalidMaterial(GroomComp, false));

	// Case 6: Unbound Cards-only GroomAsset where BOTH Cards and Rendering MaterialSlotName == NAME_None -> MUST pass via HairGroupsLOD check
	CardSlotProp->SetPropertyValue_InContainer(CardsHelper.GetRawPtr(0), NAME_None);
	TestFalse(TEXT("Case 6: Unbound Cards-only slot 0 (Cards+Rendering=NAME_None) passes via HairGroupsLOD GeometryType==Cards"),
		ADO_NS::CheckComponentHasFallbackOrInvalidMaterial(GroomComp, false));

	// Case 7: Unbound Strands GroomAsset (Rendering=NAME_None, LOD=Strands) with non-HairStrands material at slot 0 -> MUST fail
	CardsHelper.EmptyValues();
	{
		FScriptArrayHelper LodsHelper(LodsArrProp, LodsArrProp->ContainerPtrToValuePtr<void>(LodGroupsHelper.GetRawPtr(0)));
		LodsHelper.Resize(1);
		VisProp->SetPropertyValue_InContainer(LodsHelper.GetRawPtr(0), true);
		SetGeomType(LodsHelper.GetRawPtr(0), 0); // EGroomGeometryType::Strands
	}
	TestTrue(TEXT("Case 7: Unbound Strands group falling back to slot 0 catches non-HairStrands material"),
		ADO_NS::CheckComponentHasFallbackOrInvalidMaterial(GroomComp, false));

	// Case 8: Explicit nullptr material entry inside HairGroupsMaterials -> MUST fail
	MatObjProp->SetObjectPropertyValue_InContainer(MatsHelper.GetRawPtr(0), nullptr);
	TestTrue(TEXT("Case 8: Explicit nullptr Material inside HairGroupsMaterials[0] is caught"),
		ADO_NS::CheckComponentHasFallbackOrInvalidMaterial(GroomComp, false));

	// Case 9: Mixed Strands+Cards group with Cards explicitly bound to slot 0 AND unbound HairGroupsRendering[0]=NAME_None ->
	// Strands LOD0 still draws using slot 0 via GetMaterialIndexWithFallback(INDEX_NONE -> 0), so ValidCardsMat MUST fail!
	MatsHelper.Resize(1);
	MatObjProp->SetObjectPropertyValue_InContainer(MatsHelper.GetRawPtr(0), ValidCardsMat.Get());
	MatSlotProp->SetPropertyValue_InContainer(MatsHelper.GetRawPtr(0), FName(TEXT("Hair_Cards")));
	RenHelper.Resize(1);
	RenSlotProp->SetPropertyValue_InContainer(RenHelper.GetRawPtr(0), NAME_None);
	CardsHelper.Resize(1);
	CardSlotProp->SetPropertyValue_InContainer(CardsHelper.GetRawPtr(0), FName(TEXT("Hair_Cards")));
	{
		FScriptArrayHelper LodsHelper(LodsArrProp, LodsArrProp->ContainerPtrToValuePtr<void>(LodGroupsHelper.GetRawPtr(0)));
		LodsHelper.Resize(2);
		VisProp->SetPropertyValue_InContainer(LodsHelper.GetRawPtr(0), true);
		SetGeomType(LodsHelper.GetRawPtr(0), 0); // LOD0 = Strands
		VisProp->SetPropertyValue_InContainer(LodsHelper.GetRawPtr(1), true);
		SetGeomType(LodsHelper.GetRawPtr(1), 1); // LOD1 = Cards
	}
	TestTrue(TEXT("Case 9: Mixed Strands+Cards with unbound Rendering=NAME_None does NOT let Cards mask Strands slot-0 requirement"),
		ADO_NS::CheckComponentHasFallbackOrInvalidMaterial(GroomComp, false));

	// Case 10: Mixed Strands+Cards with Cards at slot 0 and Strands explicitly bound to slot 1 -> MUST pass!
	MatsHelper.Resize(2);
	MatObjProp->SetObjectPropertyValue_InContainer(MatsHelper.GetRawPtr(0), ValidCardsMat.Get());
	MatSlotProp->SetPropertyValue_InContainer(MatsHelper.GetRawPtr(0), FName(TEXT("Hair_Cards")));
	MatObjProp->SetObjectPropertyValue_InContainer(MatsHelper.GetRawPtr(1), ValidStrandsMat.Get());
	MatSlotProp->SetPropertyValue_InContainer(MatsHelper.GetRawPtr(1), FName(TEXT("Hair_Strands")));
	RenSlotProp->SetPropertyValue_InContainer(RenHelper.GetRawPtr(0), FName(TEXT("Hair_Strands")));
	TestFalse(TEXT("Case 10: Mixed Strands+Cards with Cards at slot 0 and Strands explicitly bound to slot 1 passes"),
		ADO_NS::CheckComponentHasFallbackOrInvalidMaterial(GroomComp, false));

	return true;
}

#if ADO_WITH_PERF_OPTICS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOPerfOpticsJsonParsingDiffAndInventoryTest,
	"AgentDataOptics.Performance.PerfOpticsJsonParsingDiffAndInventory",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOPerfOpticsJsonParsingDiffAndInventoryTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	if (!TestNotNull(TEXT("AgentDataOpticsSubsystem available"), Sub))
	{
		return false;
	}

	// 1. Hierarchical UE 5.9 ProfileGPU JSON inclusive/exclusive self-time & multi-dispatch aggregation
	{
		const FString SampleProfileJson = TEXT(R"JSON([
			{"EventName": "<root>", "FullPath": "", "GPUDurationMs": 50.0, "Depth": 0, "Queue": "Graphics"},
			{"EventName": "Scene", "FullPath": "Scene", "GPUDurationMs": 46.0, "Depth": 1, "Queue": "Graphics"},
			{"EventName": "ComputeDeformers", "FullPath": "Scene/ComputeDeformers", "GPUDurationMs": 34.0, "Depth": 2, "Queue": "Graphics"},
			{"EventName": "PhysicsDirector_ClothSkinContact", "FullPath": "Scene/ComputeDeformers/PhysicsDirector_ClothSkinContact", "GPUDurationMs": 15.0, "Depth": 3, "Queue": "Graphics"},
			{"EventName": "PhysicsDirector_ClothSkinContact", "FullPath": "Scene/ComputeDeformers/PhysicsDirector_ClothSkinContact", "GPUDurationMs": 13.0, "Depth": 3, "Queue": "Graphics"},
			{"EventName": "BasePass", "FullPath": "Scene/BasePass", "GPUDurationMs": 8.0, "Depth": 2, "Queue": "Graphics"},
			{"EventName": "ShadowDepths", "FullPath": "Scene/ShadowDepths", "GPUDurationMs": 4.0, "Depth": 2, "Queue": "Graphics"},
			{"EventName": "<root>", "FullPath": "", "GPUDurationMs": 6.0, "Depth": 0, "Queue": "AsyncCompute"},
			{"EventName": "LumenAsync", "FullPath": "LumenAsync", "GPUDurationMs": 6.0, "Depth": 1, "Queue": "AsyncCompute"}
		])JSON");

		float TotalGpuMs = 0.0f;
		TArray<ADO_NS::FPerfGpuPassEntry> Passes;
		float UntruncatedFloorMs = 99.0f;
		TestTrue(TEXT("ParseProfileGpuJsonTree succeeds"), ADO_NS::ParseProfileGpuJsonTree(SampleProfileJson, TotalGpuMs, Passes, 24, &UntruncatedFloorMs));
		TestTrue(TEXT("Untruncated tree sets TruncatedPassFloorMs == 0.0"), FMath::IsNearlyEqual(UntruncatedFloorMs, 0.0f, 1.0e-4f));
		{
			float TruncTotal = 0.0f;
			TArray<ADO_NS::FPerfGpuPassEntry> TruncPasses;
			float TruncFloorMs = 0.0f;
			TestTrue(TEXT("ParseProfileGpuJsonTree(MaxTopPasses=2) succeeds"), ADO_NS::ParseProfileGpuJsonTree(SampleProfileJson, TruncTotal, TruncPasses, 2, &TruncFloorMs));
			TestEqual(TEXT("MaxTopPasses=2 retains 2 passes"), TruncPasses.Num(), 2);
			TestTrue(FString::Printf(TEXT("3rd pass self-time floor == 6.0 ms (got %.3f)"), TruncFloorMs), FMath::IsNearlyEqual(TruncFloorMs, 6.0f, 0.02f));
		}
		TestTrue(FString::Printf(TEXT("TotalGpuMs == 50.0 (got %.3f)"), TotalGpuMs), FMath::IsNearlyEqual(TotalGpuMs, 50.0f, 0.02f));
		if (TestTrue(TEXT("At least 4 passes parsed"), Passes.Num() >= 4))
		{
			TestEqual(TEXT("Top self pass is PhysicsDirector_ClothSkinContact"), Passes[0].EventName, FString(TEXT("PhysicsDirector_ClothSkinContact")));
			TestTrue(FString::Printf(TEXT("Top self pass ExclusiveSelfMs == 28.0 (got %.3f)"), Passes[0].ExclusiveSelfMs), FMath::IsNearlyEqual(Passes[0].ExclusiveSelfMs, 28.0f, 0.02f));
			TestEqual(TEXT("Duplicate pass dispatches aggregated to 2"), Passes[0].DispatchCount, 2);
			TestTrue(FString::Printf(TEXT("Top self pass ShareOfGpuPct == 56.0%% (got %.2f%%)"), Passes[0].ShareOfGpuPct), FMath::IsNearlyEqual(Passes[0].ShareOfGpuPct, 56.0f, 0.05f));

			const ADO_NS::FPerfGpuPassEntry* ComputeDef = Passes.FindByPredicate([](const ADO_NS::FPerfGpuPassEntry& P) { return P.EventName == TEXT("ComputeDeformers"); });
			if (TestNotNull(TEXT("ComputeDeformers parent pass found"), ComputeDef))
			{
				TestTrue(FString::Printf(TEXT("ComputeDeformers exclusive self time == 6.0 (34 - 28, got %.3f)"), ComputeDef->ExclusiveSelfMs),
					FMath::IsNearlyEqual(ComputeDef->ExclusiveSelfMs, 6.0f, 0.02f));
			}
			const ADO_NS::FPerfGpuPassEntry* ScenePass = Passes.FindByPredicate([](const ADO_NS::FPerfGpuPassEntry& P) { return P.EventName == TEXT("Scene"); });
			if (TestNotNull(TEXT("Scene root container found"), ScenePass))
			{
				TestTrue(FString::Printf(TEXT("Scene container exclusive self time == 0.0 (46 - 34 - 8 - 4, got %.3f)"), ScenePass->ExclusiveSelfMs),
					FMath::IsNearlyEqual(ScenePass->ExclusiveSelfMs, 0.0f, 0.02f));
			}
		}
	}

	// 2. Wave-to-wave CompareFramePerformanceOptics (speedup, regression, CsvFrame prefix normalization, empty JSON rejection, near-zero baseline regression)
	{
		ADO_NS::FPerfOpticsReport Base;
		Base.ExecutionMode = TEXT("HeadlessOffscreen");
		Base.MedianFrameMs = 50.0f;
		Base.MedianGpuMs = 48.0f;
		Base.DrawCalls = 420;
		Base.Primitives = 120000;
		Base.ActiveMeshDeformerCount = 4;
		Base.OffscreenActiveActorNames = { TEXT("OffscreenHero_A"), TEXT("OffscreenLight_B") };
		{
			ADO_NS::FPerfSubsystemAblationEntry Abl;
			Abl.BucketName = TEXT("OutOfFrustumActors");
			Abl.AffectedComponentCount = 2;
			Abl.BaselineMedianFrameMs = 50.0f;
			Abl.AblatedMedianFrameMs = 30.0f;
			Abl.DeltaFrameMs = 20.0f;
			Abl.DeltaGpuMs = 19.0f;
			Abl.CostSharePct = 40.0f;
			Base.AblationResults.Add(Abl);
		}
		{
			ADO_NS::FPerfGpuPassEntry P1;
			P1.EventName = TEXT("PhysicsDirector_ClothSkinContact");
			P1.FullPath = TEXT("Frame 120 (CsvFrame 4)/Scene/ComputeDeformers/PhysicsDirector_ClothSkinContact");
			P1.Queue = TEXT("Graphics");
			P1.ExclusiveSelfMs = 28.0f;
			P1.InclusiveMs = 28.0f;
			P1.DispatchCount = 2;
			Base.TopPasses.Add(P1);

			ADO_NS::FPerfGpuPassEntry P2;
			P2.EventName = TEXT("BasePass");
			P2.FullPath = TEXT("Frame 120 (CsvFrame 4)/Scene/BasePass");
			P2.Queue = TEXT("Graphics");
			P2.ExclusiveSelfMs = 8.0f;
			P2.InclusiveMs = 8.0f;
			Base.TopPasses.Add(P2);
		}

		ADO_NS::FPerfOpticsReport Opt = Base;
		Opt.MedianFrameMs = 10.0f;
		Opt.MedianGpuMs = 8.5f;
		Opt.DrawCalls = 350;
		Opt.ActiveMeshDeformerCount = 1;
		Opt.TopPasses[0].FullPath = TEXT("Frame 540/Scene/ComputeDeformers/PhysicsDirector_ClothSkinContact");
		Opt.TopPasses[0].ExclusiveSelfMs = 2.0f;
		Opt.TopPasses[0].InclusiveMs = 2.0f;
		Opt.TopPasses[0].DispatchCount = 1;
		Opt.TopPasses[1].FullPath = TEXT("Frame 540/Scene/BasePass");
		Opt.TopPasses[1].ExclusiveSelfMs = 9.0f;
		Opt.TopPasses[1].InclusiveMs = 9.0f;

		const FString BaseJson = ADO_NS::SerializePerfOpticsReportToJson(Base);
		const FString OptJson = ADO_NS::SerializePerfOpticsReportToJson(Opt);

		ADO_NS::FPerfOpticsReport RoundTrip;
		TestTrue(TEXT("DeserializePerfOpticsReportFromJson succeeds"), ADO_NS::DeserializePerfOpticsReportFromJson(BaseJson, RoundTrip));
		TestEqual(TEXT("Round-trip preserves OffscreenActiveActorNames"), RoundTrip.OffscreenActiveActorNames.Num(), 2);
		TestEqual(TEXT("Round-trip preserves AblationResults"), RoundTrip.AblationResults.Num(), 1);

		ADO_NS::FPerfOpticsReport EmptyCheck;
		TestFalse(TEXT("Empty {} JSON fails schema validation"), ADO_NS::DeserializePerfOpticsReportFromJson(TEXT("{}"), EmptyCheck));

		const FADOPerfOpticsDiffReport DiffGood = Sub->CompareFramePerformanceOptics(BaseJson, OptJson, 10.0f);
		TestTrue(TEXT("DiffGood valid"), DiffGood.bValid);
		TestFalse(TEXT("5x speedup is not a regression"), DiffGood.bRegressed);
		TestTrue(FString::Printf(TEXT("SpeedupFactor == 5.0 (got %.3f)"), DiffGood.SpeedupFactor), FMath::IsNearlyEqual(DiffGood.SpeedupFactor, 5.0f, 0.02f));
		TestTrue(TEXT("DeltaMedianFrameMs == -40.0"), FMath::IsNearlyEqual(DiffGood.DeltaMedianFrameMs, -40.0f, 0.02f));
		TestEqual(TEXT("DeltaDrawCalls == -70"), DiffGood.DeltaDrawCalls, -70);
		TestEqual(TEXT("DeltaActiveMeshDeformerCount == -3"), DiffGood.DeltaActiveMeshDeformerCount, -3);
		if (TestTrue(TEXT("TopImprovedPasses populated"), DiffGood.TopImprovedPasses.Num() >= 1))
		{
			TestEqual(TEXT("Top improved pass is ClothSkinContact"), DiffGood.TopImprovedPasses[0].EventName, FString(TEXT("PhysicsDirector_ClothSkinContact")));
			TestTrue(TEXT("ClothSkinContact improved by -26.0 ms"), FMath::IsNearlyEqual(DiffGood.TopImprovedPasses[0].DeltaSelfMs, -26.0f, 0.02f));
		}
		if (TestTrue(TEXT("TopRegressedPasses populated"), DiffGood.TopRegressedPasses.Num() >= 1))
		{
			TestEqual(TEXT("Top regressed pass is BasePass"), DiffGood.TopRegressedPasses[0].EventName, FString(TEXT("BasePass")));
			TestTrue(TEXT("BasePass regressed by +1.0 ms"), FMath::IsNearlyEqual(DiffGood.TopRegressedPasses[0].DeltaSelfMs, 1.0f, 0.02f));
		}

		const FADOPerfOpticsDiffReport DiffBad = Sub->CompareFramePerformanceOptics(OptJson, BaseJson, 10.0f);
		TestTrue(TEXT("DiffBad valid"), DiffBad.bValid);
		TestTrue(TEXT("5x slowdown flags bRegressed=true"), DiffBad.bRegressed);

		ADO_NS::FPerfOpticsReport ZeroBase;
		ZeroBase.ExecutionMode = TEXT("NullRHI");
		ZeroBase.MedianFrameMs = 0.02f;
		ZeroBase.MedianGpuMs = 0.0f;
		const ADO_NS::FPerfOpticsDiffReport ZeroSpikeDiff = ADO_NS::CompareFramePerformanceReports(ZeroBase, Base, 10.0f);
		TestTrue(TEXT("Near-zero baseline jumping to 50 ms flags bRegressed=true"), ZeroSpikeDiff.bRegressed);

		const FADOPerfOpticsDiffReport DiffMalformed = Sub->CompareFramePerformanceOptics(TEXT("not_valid_json"), OptJson, 10.0f);
		TestFalse(TEXT("Malformed baseline JSON fails closed"), DiffMalformed.bValid);
		const FADOPerfOpticsDiffReport DiffEmptyObj = Sub->CompareFramePerformanceOptics(TEXT("{}"), OptJson, 10.0f);
		TestFalse(TEXT("Empty {} baseline JSON fails closed"), DiffEmptyObj.bValid);

		// Truncated TopPasses boundary hygiene: passes hovering near the truncation cutoff must NOT emit phantom deltas,
		// while a genuinely large pass drop exceeding the truncation floor still reports conservative improvement.
		ADO_NS::FPerfOpticsReport TruncA;
		TruncA.ExecutionMode = TEXT("EditorViewport");
		TruncA.MedianFrameMs = 20.0f;
		TruncA.MedianGpuMs = 19.0f;
		TruncA.TruncatedPassFloorMs = 0.38f;
		{
			ADO_NS::FPerfGpuPassEntry Big;
			Big.EventName = TEXT("HeavyDeformer");
			Big.FullPath = TEXT("Scene/HeavyDeformer");
			Big.Queue = TEXT("Graphics");
			Big.ExclusiveSelfMs = 12.0f;
			Big.InclusiveMs = 12.0f;
			TruncA.TopPasses.Add(Big);

			ADO_NS::FPerfGpuPassEntry BorderOld;
			BorderOld.EventName = TEXT("BorderPassOld");
			BorderOld.FullPath = TEXT("Scene/BorderPassOld");
			BorderOld.Queue = TEXT("Graphics");
			BorderOld.ExclusiveSelfMs = 0.40f;
			BorderOld.InclusiveMs = 0.40f;
			TruncA.TopPasses.Add(BorderOld);
		}

		ADO_NS::FPerfOpticsReport TruncB;
		TruncB.ExecutionMode = TEXT("EditorViewport");
		TruncB.MedianFrameMs = 8.0f;
		TruncB.MedianGpuMs = 7.0f;
		TruncB.TruncatedPassFloorMs = 0.37f;
		{
			ADO_NS::FPerfGpuPassEntry BorderNew;
			BorderNew.EventName = TEXT("BorderPassNew");
			BorderNew.FullPath = TEXT("Scene/BorderPassNew");
			BorderNew.Queue = TEXT("Graphics");
			BorderNew.ExclusiveSelfMs = 0.41f;
			BorderNew.InclusiveMs = 0.41f;
			TruncB.TopPasses.Add(BorderNew);
		}

		const FString TruncAJson = ADO_NS::SerializePerfOpticsReportToJson(TruncA);
		const FString TruncBJson = ADO_NS::SerializePerfOpticsReportToJson(TruncB);
		ADO_NS::FPerfOpticsReport TruncARoundTrip;
		TestTrue(TEXT("Truncated report round-trips via JSON"), ADO_NS::DeserializePerfOpticsReportFromJson(TruncAJson, TruncARoundTrip));
		TestTrue(TEXT("TruncatedPassFloorMs preserved across JSON round-trip"), FMath::IsNearlyEqual(TruncARoundTrip.TruncatedPassFloorMs, 0.38f, 1.0e-4f));

		const FADOPerfOpticsDiffReport TruncDiff = Sub->CompareFramePerformanceOptics(TruncAJson, TruncBJson, 10.0f);
		TestTrue(TEXT("TruncDiff valid"), TruncDiff.bValid);
		TestEqual(TEXT("Border pass hovering near truncation floor produces zero phantom regressions"), TruncDiff.TopRegressedPasses.Num(), 0);
		TestEqual(TEXT("Only HeavyDeformer (not BorderPassOld) reported as improved"), TruncDiff.TopImprovedPasses.Num(), 1);
		if (TruncDiff.TopImprovedPasses.Num() == 1)
		{
			TestEqual(TEXT("Improved pass is HeavyDeformer"), TruncDiff.TopImprovedPasses[0].EventName, FString(TEXT("HeavyDeformer")));
			TestTrue(TEXT("HeavyDeformer conservatively bounded by Current TruncatedPassFloorMs (0.37 - 12.0 = -11.63 ms)"),
				FMath::IsNearlyEqual(TruncDiff.TopImprovedPasses[0].DeltaSelfMs, -11.63f, 0.02f));
		}
	}

	// 3. Null world & CDO template rejection fail closed
	{
		const ADO_NS::FPerfOpticsReport NullRep = ADO_NS::RunFramePerformanceDataOptics(nullptr);
		TestFalse(TEXT("Null world fails closed"), NullRep.bPassed);
		TestEqual(TEXT("Null world emits PERF_INVALID_WORLD"), NullRep.FailureCode, FString(TEXT("PERF_INVALID_WORLD")));

		const FADOPerfOpticsReport CdoRep = Sub->RunFramePerformanceDataOptics(
			1, 2, 33.333f, false, TEXT(""), TEXT(""), 256, 40.0f, 0.20f, 0.20f,
			false, FVector::ZeroVector, FRotator::ZeroRotator, 60.0f, AActor::StaticClass()->GetDefaultObject());
		TestFalse(TEXT("CDO world context rejected"), CdoRep.bPassed);
		TestEqual(TEXT("CDO world context emits PERF_INVALID_WORLD"), CdoRep.FailureCode, FString(TEXT("PERF_INVALID_WORLD")));

		UStaticMesh* WorldlessAsset = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
		if (TestNotNull(TEXT("Worldless UStaticMesh loaded for explicit-context check"), WorldlessAsset))
		{
			const FADOPerfOpticsReport WorldlessRep = Sub->RunFramePerformanceDataOptics(
				1, 2, 33.333f, false, TEXT(""), TEXT(""), 256, 40.0f, 0.20f, 0.20f,
				false, FVector::ZeroVector, FRotator::ZeroRotator, 60.0f, WorldlessAsset);
			TestFalse(TEXT("Unresolved explicit OptionalWorldContext fails closed"), WorldlessRep.bPassed);
			TestEqual(TEXT("Unresolved explicit OptionalWorldContext emits PERF_INVALID_WORLD"), WorldlessRep.FailureCode, FString(TEXT("PERF_INVALID_WORLD")));
		}
	}

	// 4. End-to-end -NullRHI PreviewWorld inventory, out-of-frustum detection, scoped bThrottleCPUWhenNotForeground restore,
	//    reversible ablation, strip PNG, and JSON file round-trip
	{
		FPreviewScene::ConstructionValues CV;
		CV.SetTransactional(false);
		CV.SetCreatePhysicsScene(false);
		FPreviewScene Scene(CV);
		UWorld* World = Scene.GetWorld();
		if (!TestNotNull(TEXT("Preview world created"), World))
		{
			return false;
		}

		AActor* VisibleMeshActor = World->SpawnActor<AActor>();
		AActor* InFrustumLightActor = World->SpawnActor<AActor>();
		AActor* OffscreenLightActor = World->SpawnActor<AActor>();
		ON_SCOPE_EXIT
		{
			if (IsValid(VisibleMeshActor)) VisibleMeshActor->Destroy();
			if (IsValid(InFrustumLightActor)) InFrustumLightActor->Destroy();
			if (IsValid(OffscreenLightActor)) OffscreenLightActor->Destroy();
		};

		UStaticMesh* CubeSM = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
		UStaticMeshComponent* MeshComp = NewObject<UStaticMeshComponent>(VisibleMeshActor, TEXT("ADO_PerfTestCube"));
		VisibleMeshActor->SetRootComponent(MeshComp);
		MeshComp->SetStaticMesh(CubeSM);
		MeshComp->SetWorldLocation(FVector(350.0, 0.0, 0.0));
		MeshComp->RegisterComponent();

		UPointLightComponent* InLight = NewObject<UPointLightComponent>(InFrustumLightActor, TEXT("ADO_PerfInFrustumLight"));
		InFrustumLightActor->SetRootComponent(InLight);
		InLight->SetMobility(EComponentMobility::Movable);
		InLight->SetAttenuationRadius(250.0f);
		InLight->SetCastShadows(true);
		InLight->CastDynamicShadows = true;
		InLight->SetWorldLocation(FVector(350.0, 0.0, 100.0));
		InLight->RegisterComponent();

		UPointLightComponent* OffLight = NewObject<UPointLightComponent>(OffscreenLightActor, TEXT("ADO_PerfOffscreenLight"));
		OffscreenLightActor->SetRootComponent(OffLight);
		OffLight->SetMobility(EComponentMobility::Movable);
		OffLight->SetAttenuationRadius(250.0f);
		OffLight->SetCastShadows(true);
		OffLight->CastDynamicShadows = true;
		OffLight->SetWorldLocation(FVector(-3000.0, 0.0, 0.0));
		OffLight->RegisterComponent();

		UEditorPerformanceSettings* PerfSettings = GetMutableDefault<UEditorPerformanceSettings>();
		const bool bOrigThrottle = PerfSettings ? (PerfSettings->bThrottleCPUWhenNotForeground != 0) : false;
		if (PerfSettings)
		{
			PerfSettings->bThrottleCPUWhenNotForeground = true;
		}
		ON_SCOPE_EXIT
		{
			if (PerfSettings)
			{
				PerfSettings->bThrottleCPUWhenNotForeground = bOrigThrottle;
			}
		};

		const FString TempDir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("ADO_Tests"), TEXT("PerfOpticsUnit"));
		const FString StripPng = FPaths::Combine(TempDir, TEXT("perf_unit_strip.png"));
		const FString OutJson = FPaths::Combine(TempDir, TEXT("perf_unit_report.json"));
		ON_SCOPE_EXIT
		{
			IFileManager::Get().Delete(*StripPng, false, true, true);
			IFileManager::Get().Delete(*OutJson, false, true, true);
		};

		const FADOPerfOpticsReport Rep = Sub->RunFramePerformanceDataOptics(
			/*WarmupFrames=*/1,
			/*SampleFrames=*/4,
			/*MaxFrameTimeMs=*/250.0f,
			/*bRunSubsystemAblation=*/true,
			StripPng,
			OutJson,
			/*StripResolution=*/256,
			/*MaxSinglePassDominancePct=*/40.0f,
			/*MaxShaderComplexityHotspotFraction=*/0.20f,
			/*MaxQuadOverdrawHotspotFraction=*/0.20f,
			/*bUseExplicitCamera=*/true,
			FVector::ZeroVector,
			FRotator::ZeroRotator,
			60.0f,
			World);

		TestEqual(TEXT("SampledFrameCount == 4"), Rep.SampledFrameCount, 4);
		TestTrue(TEXT("TotalVisibleMeshComponents >= 1"), Rep.TotalVisibleMeshComponents >= 1);
		TestEqual(TEXT("Exactly 1 offscreen shadow light detected (in-frustum light excluded)"), Rep.OffscreenActiveShadowLightCount, 1);
		TestTrue(TEXT("bRanSubsystemAblation is true"), Rep.bRanSubsystemAblation);
		TestTrue(TEXT("In-frustum point light CastShadows cleanly restored after ablation"), static_cast<bool>(InLight->CastShadows));
		TestTrue(TEXT("Offscreen point light CastShadows cleanly restored after ablation"), static_cast<bool>(OffLight->CastShadows));
		if (PerfSettings)
		{
			TestTrue(TEXT("UEditorPerformanceSettings::bThrottleCPUWhenNotForeground restored after run"), PerfSettings->bThrottleCPUWhenNotForeground != 0);
		}
		TestTrue(TEXT("Diagnostic strip PNG written to disk"), FPaths::FileExists(StripPng) && IFileManager::Get().FileSize(*StripPng) > 100);
		TestTrue(TEXT("Report JSON written to disk"), FPaths::FileExists(OutJson) && IFileManager::Get().FileSize(*OutJson) > 100);

		const FADOPerfOpticsDiffReport SelfDiff = Sub->CompareFramePerformanceOptics(OutJson, OutJson, 10.0f);
		TestTrue(TEXT("Self-diff from persisted JSON file succeeds"), SelfDiff.bValid);
		TestFalse(TEXT("Self-diff reports zero regression"), SelfDiff.bRegressed);
	}

	return true;
}
#endif // ADO_WITH_PERF_OPTICS

#if ADO_WITH_SKIN_WEIGHT_OPTICS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOSkinWeightContaminationAndStageAttributionTest,
	"AgentDataOptics.SkinWeight.ContaminationAndStageAttribution",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOSkinWeightContaminationAndStageAttributionTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	if (!TestNotNull(TEXT("AgentDataOpticsSubsystem available"), Sub))
	{
		return false;
	}

	// Build a realistic 17-bone UE A-pose humanoid skeleton (+X left, +Y anterior, +Z up).
	TStrongObjectPtr<USkeleton> Skel(NewObject<USkeleton>(
		GetTransientPackage(),
		MakeUniqueObjectName(GetTransientPackage(), USkeleton::StaticClass(), TEXT("ADO_SkinWeightTest_Skel")),
		RF_Transient));
	{
		FReferenceSkeletonModifier Mod(Skel.Get());
		Mod.Add(FMeshBoneInfo(TEXT("root"), TEXT("root"), INDEX_NONE), FTransform::Identity);                           // 0
		Mod.Add(FMeshBoneInfo(TEXT("pelvis"), TEXT("pelvis"), 0), FTransform(FVector(0.0, 0.0, 95.0)));                // 1
		Mod.Add(FMeshBoneInfo(TEXT("spine_01"), TEXT("spine_01"), 1), FTransform(FVector(0.0, 0.0, 10.0)));            // 2 -> (0,0,105)
		Mod.Add(FMeshBoneInfo(TEXT("spine_03"), TEXT("spine_03"), 2), FTransform(FVector(0.0, 0.0, 25.0)));            // 3 -> (0,0,130)
		Mod.Add(FMeshBoneInfo(TEXT("neck_01"), TEXT("neck_01"), 3), FTransform(FVector(0.0, 0.0, 22.0)));              // 4 -> (0,0,152)
		Mod.Add(FMeshBoneInfo(TEXT("clavicle_l"), TEXT("clavicle_l"), 3), FTransform(FVector(6.0, 0.0, 16.0)));        // 5 -> (6,0,146)
		Mod.Add(FMeshBoneInfo(TEXT("upperarm_l"), TEXT("upperarm_l"), 5), FTransform(FVector(12.0, 0.0, -2.0)));       // 6 -> (18,0,144)
		Mod.Add(FMeshBoneInfo(TEXT("lowerarm_l"), TEXT("lowerarm_l"), 6), FTransform(FVector(20.0, 0.0, -20.0)));      // 7 -> (38,0,124)
		Mod.Add(FMeshBoneInfo(TEXT("hand_l"), TEXT("hand_l"), 7), FTransform(FVector(18.0, 0.0, -18.0)));              // 8 -> (56,0,106)
		Mod.Add(FMeshBoneInfo(TEXT("clavicle_r"), TEXT("clavicle_r"), 3), FTransform(FVector(-6.0, 0.0, 16.0)));       // 9 -> (-6,0,146)
		Mod.Add(FMeshBoneInfo(TEXT("upperarm_r"), TEXT("upperarm_r"), 9), FTransform(FVector(-12.0, 0.0, -2.0)));      // 10 -> (-18,0,144)
		Mod.Add(FMeshBoneInfo(TEXT("lowerarm_r"), TEXT("lowerarm_r"), 10), FTransform(FVector(-20.0, 0.0, -20.0)));    // 11 -> (-38,0,124)
		Mod.Add(FMeshBoneInfo(TEXT("hand_r"), TEXT("hand_r"), 11), FTransform(FVector(-18.0, 0.0, -18.0)));            // 12 -> (-56,0,106)
		Mod.Add(FMeshBoneInfo(TEXT("thigh_l"), TEXT("thigh_l"), 1), FTransform(FVector(10.0, 0.0, -3.0)));             // 13 -> (10,0,92)
		Mod.Add(FMeshBoneInfo(TEXT("calf_l"), TEXT("calf_l"), 13), FTransform(FVector(0.0, 0.0, -40.0)));              // 14 -> (10,0,52)
		Mod.Add(FMeshBoneInfo(TEXT("thigh_r"), TEXT("thigh_r"), 1), FTransform(FVector(-10.0, 0.0, -3.0)));            // 15 -> (-10,0,92)
		Mod.Add(FMeshBoneInfo(TEXT("calf_r"), TEXT("calf_r"), 15), FTransform(FVector(0.0, 0.0, -40.0)));              // 16 -> (-10,0,52)
		// UE5 Manny/MetaHuman twist & corrective children to verify segment lengths & armpit/hip blend tolerances stay exact!
		Mod.Add(FMeshBoneInfo(TEXT("lowerarm_twist_01_r"), TEXT("lowerarm_twist_01_r"), 11), FTransform(FVector(-6.0, 0.0, -6.0))); // 17
		Mod.Add(FMeshBoneInfo(TEXT("lowerarm_twist_02_r"), TEXT("lowerarm_twist_02_r"), 11), FTransform(FVector(-11.0, 0.0, -11.0))); // 18
		Mod.Add(FMeshBoneInfo(TEXT("spine_04_latissimus_l"), TEXT("spine_04_latissimus_l"), 3), FTransform(FVector(9.0, -3.0, 10.0))); // 19
		Mod.Add(FMeshBoneInfo(TEXT("thigh_fwd_l"), TEXT("thigh_fwd_l"), 13), FTransform(FVector(0.0, 4.0, -2.0)));     // 20
		Mod.Add(FMeshBoneInfo(TEXT("index_01_l"), TEXT("index_01_l"), 8), FTransform(FVector(6.0, 0.0, -4.0)));        // 21 (verifies _in token guard does not misclassify finger_index/index_01)
	}
	// Add real Virtual Bones (including VB root_upperarm_l at depth 1 under root so PickPrimaryBone must skip virtual bones!)
	FName AddedVirtualBoneName;
	Skel->AddNewVirtualBone(TEXT("root"), TEXT("hand_l"), AddedVirtualBoneName);
	FName AddedVirtualArmName;
	Skel->AddNewVirtualBone(TEXT("root"), TEXT("upperarm_l"), AddedVirtualArmName);

	enum class ETestDefectMode : uint8
	{
		Clean,
		CleanWithStageCMorphTarget,
		CoWeightLeftSleeveToSpine,
		SpatialOverwriteRightSleeveToSpine,
		ThighCrossLegWebbing,
		BridgeMediatedThighWebbing,
		ClavicleToThighLeak,
		RestPoseInvertedTriangles,
		ZeroWeightVertex
	};

	auto BuildHumanoidGarmentMesh = [&](const FString& MeshName, ETestDefectMode Mode) -> USkeletalMesh*
	{
		USkeletalMesh* Mesh = NewObject<USkeletalMesh>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), USkeletalMesh::StaticClass(), FName(*MeshName)),
			RF_Transient);
		Mesh->SetSkeleton(Skel.Get());
		Mesh->GetRefSkeleton() = Skel->GetReferenceSkeleton();
		Mesh->CalculateInvRefMatrices();
		UMaterialInterface* ValidMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
		Mesh->GetMaterials().Add(FSkeletalMaterial(ValidMat ? ValidMat : UMaterial::GetDefaultMaterial(MD_Surface), true, false, TEXT("Fabric"), TEXT("Fabric")));
		FSkeletalMeshLODInfo& LodInfo = Mesh->AddLODInfo();
		LodInfo.BuildSettings.bRecomputeNormals = false;
		LodInfo.BuildSettings.bRecomputeTangents = false;
		// UE 5.9 FSkeletalMeshOptimizationSettings defaults NumOfTrianglesPercentage to 0.5f, which triggers inline
		// simplification on LOD 0 and wipes procedural morph targets / exact topology unless set to 1.0f!
		LodInfo.ReductionSettings.NumOfTrianglesPercentage = 1.0f;
		LodInfo.ReductionSettings.NumOfVertPercentage = 1.0f;
		if (FSkeletalMeshModel* ImportedModel = Mesh->GetImportedModel())
		{
			if (ImportedModel->LODModels.Num() == 0)
			{
				ImportedModel->LODModels.Add(new FSkeletalMeshLODModel());
			}
		}

		FMeshDescription MD;
		FSkeletalMeshAttributes Attrs(MD);
		Attrs.Register();
		{
			const FReferenceSkeleton& Ref = Mesh->GetRefSkeleton();
			auto BNames = Attrs.GetBoneNames();
			auto BParents = Attrs.GetBoneParentIndices();
			auto BPoses = Attrs.GetBonePoses();
			for (int32 b = 0; b < Ref.GetRawBoneNum(); ++b)
			{
				const FBoneID BID = Attrs.CreateBone();
				BNames[BID] = Ref.GetBoneName(b);
				BParents[BID] = Ref.GetRawParentIndex(b);
				BPoses[BID] = Ref.GetRawRefBonePose()[b];
			}
		}

		const FPolygonGroupID PG = MD.CreatePolygonGroup();
		Attrs.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("Fabric");
		TVertexAttributesRef<FVector3f> VPos = MD.GetVertexPositions();
		FSkinWeightsVertexAttributesRef VSW = Attrs.GetVertexSkinWeights();
		TVertexInstanceAttributesRef<FVector3f> INorm = Attrs.GetVertexInstanceNormals();
		TVertexInstanceAttributesRef<FVector3f> ITan = Attrs.GetVertexInstanceTangents();
		TVertexInstanceAttributesRef<FVector2f> IUV = Attrs.GetVertexInstanceUVs();
		IUV.SetNumChannels(1);

		const FName BlowupMorphName(TEXT("ADO_StageC_BlowupMorph"));
		TVertexAttributesRef<FVector3f> MorphPosDelta;
		if (Mode == ETestDefectMode::CleanWithStageCMorphTarget)
		{
			Attrs.RegisterMorphTargetAttribute(BlowupMorphName, /*bIncludeNormals=*/false);
			MorphPosDelta = Attrs.GetVertexMorphPositionDelta(BlowupMorphName);
		}

		auto MakeSingleW = [](int32 BoneIdx) -> UE::AnimationCore::FBoneWeights
		{
			return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(static_cast<FBoneIndexType>(BoneIdx), 1.0f) });
		};
		auto MakeDualW = [](int32 BoneA, float WA, int32 BoneB, float WB) -> UE::AnimationCore::FBoneWeights
		{
			return UE::AnimationCore::FBoneWeights::Create({
				UE::AnimationCore::FBoneWeight(static_cast<FBoneIndexType>(BoneA), WA),
				UE::AnimationCore::FBoneWeight(static_cast<FBoneIndexType>(BoneB), WB)
			});
		};

		auto AddTube = [&](
			const FVector3f& StartPt,
			const FVector3f& EndPt,
			float RadiusCm,
			int32 Rings,
			int32 Segs,
			TFunctionRef<UE::AnimationCore::FBoneWeights(int32 /*Ring*/, int32 /*Seg*/)> WeightFn,
			bool bApplyStageCMorphMidRing = false)
		{
			const FVector3f Axis = (EndPt - StartPt).GetSafeNormal();
			FVector3f BasisU, BasisV;
			Axis.FindBestAxisVectors(BasisU, BasisV);
			// Orient (BasisU, BasisV, Axis) right-handed so Cross(P2-P0, P1-P0) points radially outward (+R).
			if (FVector3f::DotProduct(FVector3f::CrossProduct(BasisU, BasisV), Axis) < 0.0f)
			{
				BasisV = -BasisV;
			}

			TArray<FVertexID> Grid;
			Grid.SetNum((Rings + 1) * Segs);
			TArray<FVector3f> GridRadN;
			GridRadN.SetNum((Rings + 1) * Segs);

			for (int32 r = 0; r <= Rings; ++r)
			{
				const float Frac = static_cast<float>(r) / static_cast<float>(Rings);
				const FVector3f Center = FMath::Lerp(StartPt, EndPt, Frac);
				for (int32 s = 0; s < Segs; ++s)
				{
					const float Ang = (2.0f * PI * static_cast<float>(s)) / static_cast<float>(Segs);
					const FVector3f Rad = (BasisU * FMath::Cos(Ang) + BasisV * FMath::Sin(Ang)).GetSafeNormal();
					const FVertexID VID = MD.CreateVertex();
					VPos[VID] = Center + Rad * RadiusCm;
					VSW.Set(VID, WeightFn(r, s));
					if (bApplyStageCMorphMidRing && MorphPosDelta.IsValid() && r == Rings / 2)
					{
						// Push the middle torso ring +35 cm along +Z (past upper rings) to fold adjacent quads inside-out & stretch edges > 5x!
						MorphPosDelta[VID] = FVector3f(0.0f, 0.0f, 35.0f);
					}
					Grid[r * Segs + s] = VID;
					GridRadN[r * Segs + s] = Rad;
				}
			}

			for (int32 r = 0; r < Rings; ++r)
			{
				for (int32 s = 0; s < Segs; ++s)
				{
					const int32 NextS = (s + 1) % Segs;
					auto MkI = [&](int32 Idx)
					{
						const FVertexInstanceID Inst = MD.CreateVertexInstance(Grid[Idx]);
						const FVector3f N = GridRadN[Idx];
						INorm[Inst] = N;
						ITan[Inst] = FVector3f::CrossProduct(Axis, N).GetSafeNormal();
						IUV.Set(Inst, 0, FVector2f(static_cast<float>(Idx % Segs) / static_cast<float>(Segs), static_cast<float>(Idx / Segs) / static_cast<float>(Rings)));
						return Inst;
					};
					const int32 A = r * Segs + s;
					const int32 B = r * Segs + NextS;
					const int32 C = (r + 1) * Segs + NextS;
					const int32 D = (r + 1) * Segs + s;
					// UE LH front-face CW winding: Cross(P2 - P0, P1 - P0) points radially outward (+Rad).
					MD.CreateTriangle(PG, { MkI(A), MkI(C), MkI(B) });
					MD.CreateTriangle(PG, { MkI(A), MkI(D), MkI(C) });
				}
			}
		};

		// 1. Torso tube (spine_03 = 3)
		AddTube(
			FVector3f(0.0f, 0.0f, 108.0f),
			FVector3f(0.0f, 0.0f, 140.0f),
			14.0f, 10, 16,
			[&](int32, int32) { return MakeSingleW(3); },
			Mode == ETestDefectMode::CleanWithStageCMorphTarget);

		// Add clean anatomical armpit (upperarm_l + spine_04_latissimus_l) and hip (thigh_fwd_l + spine_01) corrective
		// patches on Clean mode to prove zero false positives on UE5 5-spine MetaHuman correctives!
		if (Mode == ETestDefectMode::Clean)
		{
			auto AddCleanPatch = [&](const FVector3f& Origin, const FVector3f& OutNormal, const UE::AnimationCore::FBoneWeights& W)
			{
				FVector3f U, V;
				OutNormal.FindBestAxisVectors(U, V);
				if (FVector3f::DotProduct(FVector3f::CrossProduct(U, V), OutNormal) < 0.0f) V = -V;
				const FVector3f P[4] = { Origin, Origin + U * 2.0f, Origin + U * 2.0f + V * 2.0f, Origin + V * 2.0f };
				FVertexID PV[4];
				for (int32 i = 0; i < 4; ++i)
				{
					PV[i] = MD.CreateVertex();
					VPos[PV[i]] = P[i];
					VSW.Set(PV[i], W);
				}
				auto MkPI = [&](int32 i)
				{
					const FVertexInstanceID Inst = MD.CreateVertexInstance(PV[i]);
					INorm[Inst] = OutNormal;
					ITan[Inst] = U;
					IUV.Set(Inst, 0, FVector2f((i == 1 || i == 2) ? 1.0f : 0.0f, (i >= 2) ? 1.0f : 0.0f));
					return Inst;
				};
				// Cross(P2 - P0, P1 - P0) = Cross(U+V, U) = -OutNormal -> reverse to (0, 2, 1) and (0, 3, 2) for +OutNormal!
				MD.CreateTriangle(PG, { MkPI(0), MkPI(2), MkPI(1) });
				MD.CreateTriangle(PG, { MkPI(0), MkPI(3), MkPI(2) });
			};
			// Proximal shoulder/armpit seam (< 35% along upperarm_l): upperarm_l (6) + spine_04_latissimus_l (19) -> valid!
			AddCleanPatch(FVector3f(20.0f, 3.0f, 142.0f), FVector3f(0.0f, 1.0f, 0.0f), MakeDualW(6, 0.65f, 19, 0.35f));
			// Proximal hip seam: thigh_fwd_l (20) + spine_01 (2) -> valid!
			AddCleanPatch(FVector3f(10.0f, 7.0f, 92.0f), FVector3f(0.0f, 1.0f, 0.0f), MakeDualW(20, 0.60f, 2, 0.40f));
			// Downward-facing horizontal sole/hem patch (-Z normal) -> proves downward rest faces never false-fail Stage A!
			AddCleanPatch(FVector3f(0.0f, 0.0f, 108.0f), FVector3f(0.0f, 0.0f, -1.0f), MakeSingleW(3));
		}

		// For Case 5, add a detached 2-triangle front patch with outward +Y vertex normals but inverted -Y winding
		// so FMeshDescription::CreateTriangle preserves both inverted triangles cleanly (no shared half-edge collision).
		if (Mode == ETestDefectMode::RestPoseInvertedTriangles)
		{
			const FVector3f QPos[4] = {
				FVector3f(-3.0f, 16.0f, 120.0f),
				FVector3f( 3.0f, 16.0f, 120.0f),
				FVector3f( 3.0f, 16.0f, 126.0f),
				FVector3f(-3.0f, 16.0f, 126.0f)
			};
			FVertexID QV[4];
			for (int32 i = 0; i < 4; ++i)
			{
				QV[i] = MD.CreateVertex();
				VPos[QV[i]] = QPos[i];
				VSW.Set(QV[i], MakeSingleW(3));
			}
			auto MkQI = [&](int32 i)
			{
				const FVertexInstanceID Inst = MD.CreateVertexInstance(QV[i]);
				INorm[Inst] = FVector3f(0.0f, 1.0f, 0.0f); // authored outward (+Y)
				ITan[Inst] = FVector3f(1.0f, 0.0f, 0.0f);
				IUV.Set(Inst, 0, FVector2f((i == 1 || i == 2) ? 1.0f : 0.0f, (i >= 2) ? 1.0f : 0.0f));
				return Inst;
			};
			// Cross(P2 - P0, P1 - P0) = Cross((6,0,0), (6,0,6)) = (0, -36, 0) -> -Y (opposes authored +Y INorm!).
			MD.CreateTriangle(PG, { MkQI(0), MkQI(2), MkQI(1) });
			MD.CreateTriangle(PG, { MkQI(0), MkQI(3), MkQI(2) });
		}

		// 2. Left forearm sleeve tube (lowerarm_l = 7 -> hand_l = 8)
		AddTube(
			FVector3f(41.0f, 0.0f, 121.0f),
			FVector3f(54.0f, 0.0f, 108.0f),
			4.5f, 6, 12,
			[&](int32 r, int32)
			{
				if (Mode == ETestDefectMode::CoWeightLeftSleeveToSpine && r >= 2 && r <= 4)
				{
					return MakeDualW(7, 0.40f, 3, 0.60f); // Classic A-pose Dataflow sleeve <- spine_03 leak!
				}
				return MakeSingleW(7);
			});

		// 3. Right forearm sleeve tube (lowerarm_r = 11 -> hand_r = 12)
		AddTube(
			FVector3f(-41.0f, 0.0f, 121.0f),
			FVector3f(-54.0f, 0.0f, 108.0f),
			4.5f, 6, 12,
			[&](int32 r, int32)
			{
				if (Mode == ETestDefectMode::SpatialOverwriteRightSleeveToSpine && r >= 2 && r <= 4)
				{
					return MakeSingleW(3); // 100% overwritten with spine_03 (zero co-weight, caught by 3D spatial capsule host check!)
				}
				return MakeSingleW(11);
			});

		// 4. Left thigh trouser tube (thigh_l = 13, Z=[58..80] -> well below 8.8 cm crotch band)
		AddTube(
			FVector3f(10.0f, 0.0f, 58.0f),
			FVector3f(10.0f, 0.0f, 80.0f),
			7.0f, 6, 12,
			[&](int32 r, int32)
			{
				if (Mode == ETestDefectMode::ThighCrossLegWebbing && r >= 2 && r <= 4)
				{
					return MakeDualW(13, 0.50f, 15, 0.50f); // L<->R thigh webbing leak exposed by Stride!
				}
				if (Mode == ETestDefectMode::BridgeMediatedThighWebbing && r >= 2 && r <= 4)
				{
					// 3-bone bridge-mediated leak (dominant pelvis=0.50 + thigh_l=0.25 + thigh_r=0.25).
					return UE::AnimationCore::FBoneWeights::Create({
						UE::AnimationCore::FBoneWeight(1, 0.50f),
						UE::AnimationCore::FBoneWeight(13, 0.25f),
						UE::AnimationCore::FBoneWeight(15, 0.25f)
					});
				}
				if (Mode == ETestDefectMode::ClavicleToThighLeak && r >= 2 && r <= 4)
				{
					return MakeDualW(13, 0.65f, 5, 0.35f); // thigh_l <-> clavicle_l leak!
				}
				return MakeSingleW(13);
			});

		// 5. Right thigh trouser tube (thigh_r = 15)
		AddTube(
			FVector3f(-10.0f, 0.0f, 58.0f),
			FVector3f(-10.0f, 0.0f, 80.0f),
			7.0f, 6, 12,
			[&](int32, int32) { return MakeSingleW(15); });

		Mesh->CreateMeshDescription(0, MoveTemp(MD));
		Mesh->CommitMeshDescription(0);
		Mesh->Build();
		FAssetCompilingManager::Get().FinishAllCompilation();
		return Mesh;
	};

	const FString TempDir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("ADO_Tests"), TEXT("SkinWeightUnit"));
	IFileManager::Get().DeleteDirectory(*TempDir, false, true);
	ON_SCOPE_EXIT { IFileManager::Get().DeleteDirectory(*TempDir, false, true); };

	// Case 1: Clean articulated A-pose tunic -> PASS with zero leaks and zero folded triangles across all 3 synthetic stress poses.
	TStrongObjectPtr<USkeletalMesh> CleanMesh(BuildHumanoidGarmentMesh(TEXT("ADO_SW_Clean"), ETestDefectMode::Clean));
	{
		const FADOSkinWeightOpticsReport Rep = Sub->AuditSkeletalSkinWeightsAndDeformationStages(CleanMesh.Get());
		TestTrue(FString::Printf(TEXT("Case 1 (Clean A-pose tunic): passes (%s)"), *Rep.SummaryLog), Rep.bPassed);
		TestEqual(TEXT("Case 1: PrimaryDefectStage == CLEAN"), Rep.PrimaryDefectStage, FString(TEXT("CLEAN")));
		TestEqual(TEXT("Case 1: FailureCode == NONE"), Rep.FailureCode, FString(TEXT("NONE")));
		TestEqual(TEXT("Case 1: 0 cross-region leak verts"), Rep.CrossRegionLeakVertexCount, 0);
		TestEqual(TEXT("Case 1: 0 unnormalized verts"), Rep.ZeroOrUnnormalizedVertexCount, 0);
		TestEqual(TEXT("Case 1: Stage A 0 folded tris"), Rep.StageA_RestPose.FoldedOrInvertedTriangleCount, 0);
		TestEqual(TEXT("Case 1: Stage B 0 folded tris"), Rep.StageB_PosedLbs.FoldedOrInvertedTriangleCount, 0);
		TestTrue(TEXT("Case 1: Evaluated all 3 synthetic stress poses"), Rep.EvaluatedPoseNames.Num() >= 3);
	}

	// Case 2: Classic A-pose Dataflow sleeve leak (lowerarm_l <- spine_03 at 0.60 weight) -> STAGE_B_LBS_SKIN_WEIGHTS + 4-panel strip PNG.
	{
		TStrongObjectPtr<USkeletalMesh> SleeveLeakMesh(BuildHumanoidGarmentMesh(TEXT("ADO_SW_SleeveLeak"), ETestDefectMode::CoWeightLeftSleeveToSpine));
		const FString StripPng = FPaths::Combine(TempDir, TEXT("case2_sleeve_leak_strip.png"));
		const FADOSkinWeightOpticsReport Rep = Sub->AuditSkeletalSkinWeightsAndDeformationStages(
			SleeveLeakMesh.Get(), nullptr, 0, true, 0.0f, 0.05f, 1.65f, 115.0f, 0, StripPng, 320);
		TestFalse(TEXT("Case 2 (lowerarm_l <- spine_03 leak): fails"), Rep.bPassed);
		TestEqual(TEXT("Case 2: PrimaryDefectStage == STAGE_B_LBS_SKIN_WEIGHTS"), Rep.PrimaryDefectStage, FString(TEXT("STAGE_B_LBS_SKIN_WEIGHTS")));
		TestTrue(TEXT("Case 2: FailureCodes contains SKIN_WEIGHT_CROSS_REGION_LEAK"), Rep.FailureCodes.Contains(TEXT("SKIN_WEIGHT_CROSS_REGION_LEAK")));
		TestTrue(TEXT("Case 2: FailureCodes contains STAGE_B_LBS_FOLD_OR_STRETCH_SPIKE"), Rep.FailureCodes.Contains(TEXT("STAGE_B_LBS_FOLD_OR_STRETCH_SPIKE")));
		TestTrue(TEXT("Case 2: CrossRegionLeakVertexCount >= 30"), Rep.CrossRegionLeakVertexCount >= 30);
		TestTrue(TEXT("Case 2: MaxLeakedCrossRegionWeight >= 0.55"), Rep.MaxLeakedCrossRegionWeight >= 0.55f);
		if (TestTrue(TEXT("Case 2: TopBonePairOffenders populated"), Rep.TopBonePairOffenders.Num() >= 1))
		{
			TestEqual(TEXT("Case 2: Top offender HostBoneName == lowerarm_l"), Rep.TopBonePairOffenders[0].HostBoneName, FString(TEXT("lowerarm_l")));
			TestEqual(TEXT("Case 2: Top offender LeakedBoneName == spine_03"), Rep.TopBonePairOffenders[0].LeakedBoneName, FString(TEXT("spine_03")));
			TestTrue(TEXT("Case 2: Top offender verified by Stage B pose strain"), Rep.TopBonePairOffenders[0].bVerifiedByPoseStrain);
		}
		TestTrue(TEXT("Case 2: 4-panel strip PNG written to disk"), FPaths::FileExists(StripPng) && IFileManager::Get().FileSize(*StripPng) > 1000);
	}

	// Case 3: 100% spatial overwrite leak (lowerarm_r ring overwritten 100% with spine_03) -> caught by 3D bone-capsule spatial host mismatch!
	{
		TStrongObjectPtr<USkeletalMesh> SpatialMesh(BuildHumanoidGarmentMesh(TEXT("ADO_SW_SpatialOverwrite"), ETestDefectMode::SpatialOverwriteRightSleeveToSpine));
		const FADOSkinWeightOpticsReport Rep = Sub->AuditSkeletalSkinWeightsAndDeformationStages(SpatialMesh.Get());
		TestFalse(TEXT("Case 3 (100% spatial overwrite on lowerarm_r): fails"), Rep.bPassed);
		TestEqual(TEXT("Case 3: PrimaryDefectStage == STAGE_B_LBS_SKIN_WEIGHTS"), Rep.PrimaryDefectStage, FString(TEXT("STAGE_B_LBS_SKIN_WEIGHTS")));
		TestTrue(TEXT("Case 3: FailureCodes contains SKIN_WEIGHT_CROSS_REGION_LEAK"), Rep.FailureCodes.Contains(TEXT("SKIN_WEIGHT_CROSS_REGION_LEAK")));
		TestTrue(TEXT("Case 3: CrossRegionLeakVertexCount >= 24"), Rep.CrossRegionLeakVertexCount >= 24);
		if (TestTrue(TEXT("Case 3: TopBonePairOffenders populated"), Rep.TopBonePairOffenders.Num() >= 1))
		{
			TestEqual(TEXT("Case 3: HostBoneName == lowerarm_r"), Rep.TopBonePairOffenders[0].HostBoneName, FString(TEXT("lowerarm_r")));
			TestEqual(TEXT("Case 3: LeakedBoneName == spine_03"), Rep.TopBonePairOffenders[0].LeakedBoneName, FString(TEXT("spine_03")));
		}
	}

	// Case 4: Inner-thigh / skirt webbing (thigh_l <-> thigh_r below crotch) -> exposed by synthetic Stride pose!
	{
		TStrongObjectPtr<USkeletalMesh> ThighMesh(BuildHumanoidGarmentMesh(TEXT("ADO_SW_ThighWebbing"), ETestDefectMode::ThighCrossLegWebbing));
		const FADOSkinWeightOpticsReport Rep = Sub->AuditSkeletalSkinWeightsAndDeformationStages(ThighMesh.Get());
		TestFalse(TEXT("Case 4 (thigh_l <-> thigh_r webbing): fails"), Rep.bPassed);
		TestEqual(TEXT("Case 4: PrimaryDefectStage == STAGE_B_LBS_SKIN_WEIGHTS"), Rep.PrimaryDefectStage, FString(TEXT("STAGE_B_LBS_SKIN_WEIGHTS")));
		TestTrue(TEXT("Case 4: FailureCodes contains SKIN_WEIGHT_CROSS_REGION_LEAK"), Rep.FailureCodes.Contains(TEXT("SKIN_WEIGHT_CROSS_REGION_LEAK")));
		TestTrue(TEXT("Case 4: FailureCodes contains STAGE_B_LBS_FOLD_OR_STRETCH_SPIKE"), Rep.FailureCodes.Contains(TEXT("STAGE_B_LBS_FOLD_OR_STRETCH_SPIKE")));
		if (TestTrue(TEXT("Case 4: TopBonePairOffenders populated"), Rep.TopBonePairOffenders.Num() >= 1))
		{
			TestEqual(TEXT("Case 4: HostBoneName == thigh_l"), Rep.TopBonePairOffenders[0].HostBoneName, FString(TEXT("thigh_l")));
			TestEqual(TEXT("Case 4: LeakedBoneName == thigh_r"), Rep.TopBonePairOffenders[0].LeakedBoneName, FString(TEXT("thigh_r")));
		}
	}

	// Case 5: Stage A rest-pose inverted triangles (clean skin weights!) -> attributes directly to STAGE_A_REST_POSE.
	{
		TStrongObjectPtr<USkeletalMesh> RestBadMesh(BuildHumanoidGarmentMesh(TEXT("ADO_SW_RestInverted"), ETestDefectMode::RestPoseInvertedTriangles));
		const FADOSkinWeightOpticsReport Rep = Sub->AuditSkeletalSkinWeightsAndDeformationStages(RestBadMesh.Get());
		TestFalse(TEXT("Case 5 (Stage A rest-pose inverted tris): fails"), Rep.bPassed);
		TestEqual(TEXT("Case 5: PrimaryDefectStage == STAGE_A_REST_POSE"), Rep.PrimaryDefectStage, FString(TEXT("STAGE_A_REST_POSE")));
		TestEqual(TEXT("Case 5: FailureCode == STAGE_A_REST_POSE_DEFECT"), Rep.FailureCode, FString(TEXT("STAGE_A_REST_POSE_DEFECT")));
		TestTrue(TEXT("Case 5: Stage A FoldedOrInvertedTriangleCount >= 2"), Rep.StageA_RestPose.FoldedOrInvertedTriangleCount >= 2);
		TestEqual(TEXT("Case 5: 0 cross-region leak verts"), Rep.CrossRegionLeakVertexCount, 0);
	}

	// Case 6: Unnormalized / zero-weight vertex + null/CDO rejection.
	{
		TStrongObjectPtr<USkeletalMesh> ZeroWMesh(BuildHumanoidGarmentMesh(TEXT("ADO_SW_ZeroWeight"), ETestDefectMode::ZeroWeightVertex));
		// Zero out vertex 0 directly in the built LOD0 SkinWeightVertexBuffer (simulating a corrupted/unnormalized buffer
		// after SkeletalMeshBuilder's import auto-normalization).
		if (FSkeletalMeshRenderData* RD = ZeroWMesh->GetResourceForRendering(); RD && RD->LODRenderData.Num() > 0)
		{
			RD->LODRenderData[0].SkinWeightVertexBuffer.ResetVertexBoneWeights(0);
		}
		const FADOSkinWeightOpticsReport Rep = Sub->AuditSkeletalSkinWeightsAndDeformationStages(ZeroWMesh.Get());
		TestFalse(TEXT("Case 6 (zero-weight vertex): fails"), Rep.bPassed);
		TestTrue(TEXT("Case 6: ZeroOrUnnormalizedVertexCount >= 1"), Rep.ZeroOrUnnormalizedVertexCount >= 1);
		TestTrue(TEXT("Case 6: FailureCodes contains SKIN_WEIGHT_UNNORMALIZED_OR_ZERO"), Rep.FailureCodes.Contains(TEXT("SKIN_WEIGHT_UNNORMALIZED_OR_ZERO")));

		const FADOSkinWeightOpticsReport NullRep = Sub->AuditSkeletalSkinWeightsAndDeformationStages(nullptr);
		TestFalse(TEXT("Case 6 (null): fails closed"), NullRep.bPassed);
		TestEqual(TEXT("Case 6 (null): FailureCode == SKIN_WEIGHT_INVALID_TARGET"), NullRep.FailureCode, FString(TEXT("SKIN_WEIGHT_INVALID_TARGET")));
		TestEqual(TEXT("Case 6 (null): PrimaryDefectStage == INVALID_INPUT"), NullRep.PrimaryDefectStage, FString(TEXT("INVALID_INPUT")));

		const FADOSkinWeightOpticsReport CdoRep = Sub->AuditSkeletalSkinWeightsAndDeformationStages(USkeletalMesh::StaticClass()->GetDefaultObject());
		TestFalse(TEXT("Case 6 (CDO): rejected"), CdoRep.bPassed);
		TestEqual(TEXT("Case 6 (CDO): FailureCode == SKIN_WEIGHT_INVALID_TARGET"), CdoRep.FailureCode, FString(TEXT("SKIN_WEIGHT_INVALID_TARGET")));
	}

	// Case 7: Stage C Live Component MorphTarget Blowup (clean RestPose + clean SkinWeights + +35 cm MorphTarget folding torso ring)
	//         -> Stage A CLEAN, Stage B CLEAN, Stage C (LiveGPU_VRAM on Hardware RHI / LiveComponent_CPU on -NullRHI) -> STAGE_C_CLOTH_OR_DEFORMER!
	{
		TStrongObjectPtr<USkeletalMesh> StageCMesh(BuildHumanoidGarmentMesh(TEXT("ADO_SW_StageCMorph"), ETestDefectMode::CleanWithStageCMorphTarget));
		UMorphTarget* BuiltMorph = StageCMesh->FindMorphTarget(FName(TEXT("ADO_StageC_BlowupMorph")));
		if (TestNotNull(TEXT("Case 7: MorphTarget built into USkeletalMesh"), BuiltMorph))
		{
			TestTrue(FString::Printf(TEXT("Case 7: BuiltMorph has >= 16 deltas on LOD0 (got %d, HasData=%d)"),
				BuiltMorph->GetNumDeltasForLOD(0), BuiltMorph->HasDataForLOD(0) ? 1 : 0),
				BuiltMorph->GetNumDeltasForLOD(0) >= 16);
			FPreviewScene::ConstructionValues CV;
			CV.SetTransactional(false);
			CV.SetCreatePhysicsScene(false);
			FPreviewScene Scene(CV);
			UWorld* World = Scene.GetWorld();
			if (TestNotNull(TEXT("Case 7: PreviewScene world valid"), World))
			{
				AActor* HostActor = World->SpawnActor<AActor>();
				ON_SCOPE_EXIT { if (IsValid(HostActor)) HostActor->Destroy(); };
				USkeletalMeshComponent* SkelComp = NewObject<USkeletalMeshComponent>(HostActor, TEXT("ADO_SW_LiveComp"));
				HostActor->SetRootComponent(SkelComp);
				SkelComp->SetSkeletalMesh(StageCMesh.Get());
				SkelComp->SetAnimationMode(EAnimationMode::AnimationSingleNode);
				SkelComp->RegisterComponent();
				SkelComp->InitAnim(true);
				SkelComp->SetMorphTarget(FName(TEXT("ADO_StageC_BlowupMorph")), 1.0f);
				SkelComp->TickAnimation(0.016f, false);
				SkelComp->RefreshBoneTransforms();
				SkelComp->MarkRenderDynamicDataDirty();
				World->SendAllEndOfFrameUpdates();
				FlushRenderingCommands();

				TArray<FVector3f> ProbeDeltas;
				const int32 ProbeNumV = StageCMesh->GetResourceForRendering() && StageCMesh->GetResourceForRendering()->LODRenderData.Num() > 0
					? static_cast<int32>(StageCMesh->GetResourceForRendering()->LODRenderData[0].StaticVertexBuffers.PositionVertexBuffer.GetNumVertices()) : 0;
				const bool bProbeMorph = ADO_NS::AccumulateActiveMorphTargetPositionDeltas(SkelComp, 0, ProbeNumV, ProbeDeltas);
				float ProbeMaxDelta = 0.0f;
				for (const FVector3f& D : ProbeDeltas) ProbeMaxDelta = FMath::Max(ProbeMaxDelta, D.Size());
				TestTrue(FString::Printf(TEXT("Case 7: Morph probe active (bHas=%d, maxDelta=%.2fcm, ActiveMT=%d, Curves=%d, NumV=%d)"),
					bProbeMorph ? 1 : 0, ProbeMaxDelta, SkelComp->ActiveMorphTargets.Num(), SkelComp->GetMorphTargetCurves().Num(), ProbeNumV),
					bProbeMorph && ProbeMaxDelta > 30.0f);

				const FString StageCStripPng = FPaths::Combine(TempDir, TEXT("case7_stage_c_morph_strip.png"));
				const FADOSkinWeightOpticsReport Rep = Sub->AuditSkeletalSkinWeightsAndDeformationStages(
					SkelComp, nullptr, 0, true, 0.0f, 0.05f, 1.65f, 115.0f, 0, StageCStripPng, 320);

				TestFalse(FString::Printf(TEXT("Case 7 (Stage C MorphTarget blowup): fails (%s)"), *Rep.SummaryLog), Rep.bPassed);
				TestEqual(TEXT("Case 7: Stage A RestPose stays clean (0 folded)"), Rep.StageA_RestPose.FoldedOrInvertedTriangleCount, 0);
				TestEqual(TEXT("Case 7: Stage B PosedLBS stays clean (0 folded)"), Rep.StageB_PosedLbs.FoldedOrInvertedTriangleCount, 0);
				TestEqual(TEXT("Case 7: 0 cross-region skin-weight leaks"), Rep.CrossRegionLeakVertexCount, 0);
				TestTrue(TEXT("Case 7: Stage C evaluated"), Rep.StageC_LiveGpuOrSim.bEvaluated);
				TestTrue(FString::Printf(TEXT("Case 7: Stage C catches folded tris (>= 16, got %d)"), Rep.StageC_LiveGpuOrSim.FoldedOrInvertedTriangleCount),
					Rep.StageC_LiveGpuOrSim.FoldedOrInvertedTriangleCount >= 16);
				TestTrue(FString::Printf(TEXT("Case 7: Stage C catches edge stretch spike (> 3.0x, got %.2fx)"), Rep.StageC_LiveGpuOrSim.MaxEdgeStretchRatio),
					Rep.StageC_LiveGpuOrSim.MaxEdgeStretchRatio > 3.0f);
				TestEqual(TEXT("Case 7: PrimaryDefectStage == STAGE_C_CLOTH_OR_DEFORMER"), Rep.PrimaryDefectStage, FString(TEXT("STAGE_C_CLOTH_OR_DEFORMER")));
				TestEqual(TEXT("Case 7: FailureCode == STAGE_C_SIM_OR_DEFORMER_FOLD_OR_STRETCH_SPIKE"), Rep.FailureCode, FString(TEXT("STAGE_C_SIM_OR_DEFORMER_FOLD_OR_STRETCH_SPIKE")));
				TestTrue(TEXT("Case 7: LiveComponentPose ran despite Virtual Bones (GetNum() > GetRawBoneNum())"),
					Rep.EvaluatedPoseNames.Contains(TEXT("LiveComponentPose")));
				if (Rep.bUsedHardwareRhi)
				{
					TestEqual(TEXT("Case 7: Live GPU Stage C read real LiveGPU_VRAM"), Rep.StageC_LiveGpuOrSim.StageLabel, FString(TEXT("LiveGPU_VRAM")));
				}
				TestTrue(TEXT("Case 7: Stage C 4-panel strip PNG written to disk"), FPaths::FileExists(StageCStripPng) && IFileManager::Get().FileSize(*StageCStripPng) > 1000);
			}
		}
	}

	// Case 8: 3-bone bridge-mediated leak (pelvis=0.50, thigh_l=0.25, thigh_r=0.25), Clavicle<->Thigh leak,
	//         and additive UAnimSequence rejection (must NOT collapse skeleton to origin!).
	{
		TStrongObjectPtr<USkeletalMesh> BridgeMesh(BuildHumanoidGarmentMesh(TEXT("ADO_SW_BridgeThigh"), ETestDefectMode::BridgeMediatedThighWebbing));
		const FADOSkinWeightOpticsReport BridgeRep = Sub->AuditSkeletalSkinWeightsAndDeformationStages(BridgeMesh.Get());
		TestFalse(TEXT("Case 8a (3-bone bridge-mediated pelvis+thigh_l+thigh_r leak): fails"), BridgeRep.bPassed);
		TestTrue(TEXT("Case 8a: catches SKIN_WEIGHT_CROSS_REGION_LEAK"), BridgeRep.FailureCodes.Contains(TEXT("SKIN_WEIGHT_CROSS_REGION_LEAK")));
		TestTrue(TEXT("Case 8a: CrossRegionLeakVertexCount >= 24"), BridgeRep.CrossRegionLeakVertexCount >= 24);

		TStrongObjectPtr<USkeletalMesh> ClavThighMesh(BuildHumanoidGarmentMesh(TEXT("ADO_SW_ClavThigh"), ETestDefectMode::ClavicleToThighLeak));
		const FADOSkinWeightOpticsReport ClavRep = Sub->AuditSkeletalSkinWeightsAndDeformationStages(ClavThighMesh.Get());
		TestFalse(TEXT("Case 8b (clavicle_l <-> thigh_l leak): fails"), ClavRep.bPassed);
		TestTrue(TEXT("Case 8b: catches SKIN_WEIGHT_CROSS_REGION_LEAK"), ClavRep.FailureCodes.Contains(TEXT("SKIN_WEIGHT_CROSS_REGION_LEAK")));

		// Additive UAnimSequence passed on clean mesh must be safely skipped rather than collapsing bones to (0,0,0)!
		TStrongObjectPtr<UAnimSequence> AdditiveSeq(NewObject<UAnimSequence>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UAnimSequence::StaticClass(), TEXT("ADO_SW_AdditiveAnim")),
			RF_Transient));
		AdditiveSeq->SetSkeleton(Skel.Get());
		AdditiveSeq->AdditiveAnimType = AAT_LocalSpaceBase;
		const FADOSkinWeightOpticsReport AddRep = Sub->AuditSkeletalSkinWeightsAndDeformationStages(
			CleanMesh.Get(), AdditiveSeq.Get(), 0, true);
		TestTrue(FString::Printf(TEXT("Case 8c (Additive UAnimSequence cleanly skipped without false collapse): passes (%s)"), *AddRep.SummaryLog), AddRep.bPassed);
	}

	// Case 9: Unity Humanoid + underscore rig naming (LeftUpperLeg, special_thigh_r, lower_arm_l, fore_arm_r, Spine2 chest)
	//         in a TIGHT arms-down pose (arms only ~5 cm outside ribcage & outer thigh!):
	//         - Clean mesh MUST PASS with 0 false-positive spatial capsule mismatches and MUST run Stride on LeftUpperLeg/special_thigh_r.
	//         - Leaked fore_arm_r <- Spine2 MUST FAIL with STAGE_B_LBS_SKIN_WEIGHTS & HostBoneName == fore_arm_r.
	{
		TStrongObjectPtr<USkeleton> UnitySkel(NewObject<USkeleton>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), USkeleton::StaticClass(), TEXT("ADO_SW_UnityRigSkel")),
			RF_Transient));
		{
			FReferenceSkeletonModifier Mod(UnitySkel.Get());
			Mod.Add(FMeshBoneInfo(TEXT("Hips"), TEXT("Hips"), INDEX_NONE), FTransform(FVector(0.0, 0.0, 95.0)));               // 0
			Mod.Add(FMeshBoneInfo(TEXT("Spine"), TEXT("Spine"), 0), FTransform(FVector(0.0, 0.0, 12.0)));                     // 1 -> (0,0,107)
			Mod.Add(FMeshBoneInfo(TEXT("Spine1"), TEXT("Spine1"), 1), FTransform(FVector(0.0, 0.0, 14.0)));                   // 2 -> (0,0,121)
			Mod.Add(FMeshBoneInfo(TEXT("Spine2"), TEXT("Spine2"), 2), FTransform(FVector(0.0, 0.0, 14.0)));                   // 3 -> (0,0,135)
			Mod.Add(FMeshBoneInfo(TEXT("Neck"), TEXT("Neck"), 3), FTransform(FVector(0.0, 0.0, 17.0)));                       // 4 -> (0,0,152)
			Mod.Add(FMeshBoneInfo(TEXT("LeftShoulder"), TEXT("LeftShoulder"), 3), FTransform(FVector(6.0, 0.0, 10.0)));       // 5 -> (6,0,145)
			Mod.Add(FMeshBoneInfo(TEXT("LeftArm"), TEXT("LeftArm"), 5), FTransform(FVector(15.0, 0.0, -3.0)));                // 6 -> (21,0,142) (tight arms-down: 5 cm outside 16 cm ribcage!)
			Mod.Add(FMeshBoneInfo(TEXT("lower_arm_l"), TEXT("lower_arm_l"), 6), FTransform(FVector(2.0, 0.0, -28.0)));        // 7 -> (23,0,114)
			Mod.Add(FMeshBoneInfo(TEXT("LeftHand"), TEXT("LeftHand"), 7), FTransform(FVector(1.0, 0.0, -24.0)));              // 8 -> (24,0,90)
			Mod.Add(FMeshBoneInfo(TEXT("RightShoulder"), TEXT("RightShoulder"), 3), FTransform(FVector(-6.0, 0.0, 10.0)));    // 9 -> (-6,0,145)
			Mod.Add(FMeshBoneInfo(TEXT("RightArm"), TEXT("RightArm"), 9), FTransform(FVector(-15.0, 0.0, -3.0)));             // 10 -> (-21,0,142)
			Mod.Add(FMeshBoneInfo(TEXT("fore_arm_r"), TEXT("fore_arm_r"), 10), FTransform(FVector(-2.0, 0.0, -28.0)));        // 11 -> (-23,0,114)
			Mod.Add(FMeshBoneInfo(TEXT("RightHand"), TEXT("RightHand"), 11), FTransform(FVector(-1.0, 0.0, -24.0)));          // 12 -> (-24,0,90)
			Mod.Add(FMeshBoneInfo(TEXT("LeftUpperLeg"), TEXT("LeftUpperLeg"), 0), FTransform(FVector(10.0, 0.0, -3.0)));      // 13 -> (10,0,92)
			Mod.Add(FMeshBoneInfo(TEXT("LeftLowerLeg"), TEXT("LeftLowerLeg"), 13), FTransform(FVector(0.0, 0.0, -40.0)));     // 14 -> (10,0,52)
			Mod.Add(FMeshBoneInfo(TEXT("special_thigh_r"), TEXT("special_thigh_r"), 0), FTransform(FVector(-10.0, 0.0, -3.0)));// 15 -> (-10,0,92) ("pec" substring test!)
			Mod.Add(FMeshBoneInfo(TEXT("RightLowerLeg"), TEXT("RightLowerLeg"), 15), FTransform(FVector(0.0, 0.0, -40.0)));   // 16 -> (-10,0,52)
			Mod.Add(FMeshBoneInfo(TEXT("PectoralisMajor_l"), TEXT("PectoralisMajor_l"), 3), FTransform(FVector(8.0, 5.0, -4.0))); // 17 (pectoralis helper test!)
		}

		auto BuildUnityArmsDownMesh = [&](const FString& Name, bool bInjectForeArmLeak) -> USkeletalMesh*
		{
			USkeletalMesh* Mesh = NewObject<USkeletalMesh>(
				GetTransientPackage(),
				MakeUniqueObjectName(GetTransientPackage(), USkeletalMesh::StaticClass(), FName(*Name)),
				RF_Transient);
			Mesh->SetSkeleton(UnitySkel.Get());
			Mesh->GetRefSkeleton() = UnitySkel->GetReferenceSkeleton();
			Mesh->CalculateInvRefMatrices();
			UMaterialInterface* ValidMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
			Mesh->GetMaterials().Add(FSkeletalMaterial(ValidMat ? ValidMat : UMaterial::GetDefaultMaterial(MD_Surface), true, false, TEXT("Fabric"), TEXT("Fabric")));
			FSkeletalMeshLODInfo& LodInfo = Mesh->AddLODInfo();
			LodInfo.BuildSettings.bRecomputeNormals = false;
			LodInfo.BuildSettings.bRecomputeTangents = false;
			LodInfo.ReductionSettings.NumOfTrianglesPercentage = 1.0f;
			LodInfo.ReductionSettings.NumOfVertPercentage = 1.0f;
			if (FSkeletalMeshModel* ImportedModel = Mesh->GetImportedModel())
			{
				if (ImportedModel->LODModels.Num() == 0) ImportedModel->LODModels.Add(new FSkeletalMeshLODModel());
			}
			FMeshDescription MD;
			FSkeletalMeshAttributes Attrs(MD);
			Attrs.Register();
			{
				const FReferenceSkeleton& Ref = Mesh->GetRefSkeleton();
				auto BNames = Attrs.GetBoneNames();
				auto BParents = Attrs.GetBoneParentIndices();
				auto BPoses = Attrs.GetBonePoses();
				for (int32 b = 0; b < Ref.GetRawBoneNum(); ++b)
				{
					const FBoneID BID = Attrs.CreateBone();
					BNames[BID] = Ref.GetBoneName(b);
					BParents[BID] = Ref.GetRawParentIndex(b);
					BPoses[BID] = Ref.GetRawRefBonePose()[b];
				}
			}
			const FPolygonGroupID PG = MD.CreatePolygonGroup();
			Attrs.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("Fabric");
			TVertexAttributesRef<FVector3f> VPos = MD.GetVertexPositions();
			FSkinWeightsVertexAttributesRef VSW = Attrs.GetVertexSkinWeights();
			TVertexInstanceAttributesRef<FVector3f> INorm = Attrs.GetVertexInstanceNormals();
			TVertexInstanceAttributesRef<FVector3f> ITan = Attrs.GetVertexInstanceTangents();
			TVertexInstanceAttributesRef<FVector2f> IUV = Attrs.GetVertexInstanceUVs();
			IUV.SetNumChannels(1);

			auto AddTube = [&](const FVector3f& Start, const FVector3f& End, float Radius, int32 Rings, int32 Segs,
				TFunctionRef<UE::AnimationCore::FBoneWeights(int32)> WeightFn)
			{
				const FVector3f Axis = (End - Start).GetSafeNormal();
				const FVector3f RefUp = (FMath::Abs(Axis.Z) < 0.9f) ? FVector3f(0.0f, 0.0f, 1.0f) : FVector3f(0.0f, 1.0f, 0.0f);
				const FVector3f U = FVector3f::CrossProduct(RefUp, Axis).GetSafeNormal();
				const FVector3f V = FVector3f::CrossProduct(Axis, U).GetSafeNormal();
				TArray<FVertexID> Grid;
				Grid.SetNum((Rings + 1) * Segs);
				for (int32 r = 0; r <= Rings; ++r)
				{
					const float T = static_cast<float>(r) / static_cast<float>(Rings);
					const FVector3f Center = FMath::Lerp(Start, End, T);
					const UE::AnimationCore::FBoneWeights BW = WeightFn(r);
					for (int32 s = 0; s < Segs; ++s)
					{
						const float Ang = (2.0f * PI * static_cast<float>(s)) / static_cast<float>(Segs);
						const FVector3f Dir = U * FMath::Cos(Ang) + V * FMath::Sin(Ang);
						const FVertexID VID = MD.CreateVertex();
						VPos[VID] = Center + Dir * Radius;
						VSW.Set(VID, BW);
						Grid[r * Segs + s] = VID;
					}
				}
				for (int32 r = 0; r < Rings; ++r)
				{
					for (int32 s = 0; s < Segs; ++s)
					{
						const int32 NextS = (s + 1) % Segs;
						auto MkI = [&](FVertexID VID)
						{
							const FVertexInstanceID Inst = MD.CreateVertexInstance(VID);
							const FVector3f P = VPos[VID];
							const float T = FVector3f::DotProduct(P - Start, Axis);
							const FVector3f N = (P - (Start + Axis * T)).GetSafeNormal();
							INorm[Inst] = N;
							ITan[Inst] = Axis;
							IUV.Set(Inst, 0, FVector2f(0.5f, 0.5f));
							return Inst;
						};
						// Outward-facing CW winding in UE left-handed coordinates (matches Cases 1-8 AddTube)
						MD.CreateTriangle(PG, { MkI(Grid[r * Segs + s]), MkI(Grid[(r + 1) * Segs + NextS]), MkI(Grid[r * Segs + NextS]) });
						MD.CreateTriangle(PG, { MkI(Grid[r * Segs + s]), MkI(Grid[(r + 1) * Segs + s]), MkI(Grid[(r + 1) * Segs + NextS]) });
					}
				}
			};

			// Wide 16 cm ribcage (within 5 cm of hanging LeftArm at X=21!) + Spine2/LeftArm proximal armpit blend
			AddTube(FVector3f(0.0f, 0.0f, 95.0f), FVector3f(0.0f, 0.0f, 146.0f), 16.0f, 8, 16, [](int32 r) {
				if (r <= 1) return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(0, 0.7f), UE::AnimationCore::FBoneWeight(13, 0.3f) }); // Hips + LeftUpperLeg hip bridge
				if (r <= 4) return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(2, 1.0f) }); // Spine1
				return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(3, 1.0f) });             // Spine2 (chest)
			});
			// Hanging left arm (with Spine2 + LeftArm proximal armpit ring 0) + lower_arm_l
			AddTube(FVector3f(21.0f, 0.0f, 142.0f), FVector3f(23.0f, 0.0f, 114.0f), 4.0f, 4, 12, [](int32 r) {
				if (r == 0) return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(6, 0.7f), UE::AnimationCore::FBoneWeight(3, 0.3f) }); // LeftArm + Spine2 armpit!
				return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(6, 1.0f) });
			});
			AddTube(FVector3f(23.0f, 0.0f, 114.0f), FVector3f(24.0f, 0.0f, 90.0f), 3.5f, 4, 12, [](int32) {
				return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(7, 1.0f) }); // lower_arm_l
			});
			// Hanging right arm + fore_arm_r (optional Spine2 leak!)
			AddTube(FVector3f(-23.0f, 0.0f, 114.0f), FVector3f(-24.0f, 0.0f, 90.0f), 3.5f, 4, 12, [bInjectForeArmLeak](int32 r) {
				if (bInjectForeArmLeak && r >= 2)
				{
					return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(11, 0.45f), UE::AnimationCore::FBoneWeight(3, 0.55f) });
				}
				return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(11, 1.0f) }); // fore_arm_r
			});
			// Wide 21 cm hoop-skirt / robe weighted to Hips extending right alongside lower_arm_l/fore_arm_r (Z=104..55, 3 cm away)
			// AND wrapping down around the calves (verifies zero false positives on pelvis-skinned Chaos Cloth skirts/robes!).
			AddTube(FVector3f(0.0f, 0.0f, 104.0f), FVector3f(0.0f, 0.0f, 55.0f), 21.0f, 6, 16, [](int32) {
				return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(0, 1.0f) });
			});
			// Thighs (LeftUpperLeg + special_thigh_r, with outer radius 9 cm sitting only 5 cm from hanging hand at X=24!)
			AddTube(FVector3f(10.0f, 0.0f, 92.0f), FVector3f(10.0f, 0.0f, 52.0f), 9.0f, 6, 12, [](int32 r) {
				if (r == 0) return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(13, 0.6f), UE::AnimationCore::FBoneWeight(15, 0.4f) }); // Crotch blend LeftUpperLeg + special_thigh_r
				return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(13, 1.0f) });
			});
			AddTube(FVector3f(-10.0f, 0.0f, 92.0f), FVector3f(-10.0f, 0.0f, 52.0f), 9.0f, 6, 12, [](int32) {
				return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(15, 1.0f) });
			});

			Mesh->CreateMeshDescription(0, MoveTemp(MD));
			Mesh->CommitMeshDescription(0);
			Mesh->Build();
			FAssetCompilingManager::Get().FinishAllCompilation();
			return Mesh;
		};

		TStrongObjectPtr<USkeletalMesh> CleanUnityMesh(BuildUnityArmsDownMesh(TEXT("ADO_SW_UnityClean"), false));
		const FADOSkinWeightOpticsReport UnityCleanRep = Sub->AuditSkeletalSkinWeightsAndDeformationStages(CleanUnityMesh.Get());
		TestTrue(FString::Printf(TEXT("Case 9a (Unity/underscore tight arms-down rig): passes (%s)"), *UnityCleanRep.SummaryLog), UnityCleanRep.bPassed);
		TestEqual(TEXT("Case 9a: 0 false-positive spatial/region leaks"), UnityCleanRep.CrossRegionLeakVertexCount, 0);
		TestTrue(TEXT("Case 9a: Stride ran on LeftUpperLeg + special_thigh_r"), UnityCleanRep.EvaluatedPoseNames.Contains(TEXT("Stride")));

		TStrongObjectPtr<USkeletalMesh> BadUnityMesh(BuildUnityArmsDownMesh(TEXT("ADO_SW_UnityForeArmLeak"), true));
		const FADOSkinWeightOpticsReport UnityBadRep = Sub->AuditSkeletalSkinWeightsAndDeformationStages(BadUnityMesh.Get());
		TestFalse(TEXT("Case 9b (fore_arm_r <- Spine2 leak on underscore rig): fails"), UnityBadRep.bPassed);
		TestEqual(TEXT("Case 9b: PrimaryDefectStage == STAGE_B_LBS_SKIN_WEIGHTS"), UnityBadRep.PrimaryDefectStage, FString(TEXT("STAGE_B_LBS_SKIN_WEIGHTS")));
		TestTrue(TEXT("Case 9b: FailureCodes contains SKIN_WEIGHT_CROSS_REGION_LEAK"), UnityBadRep.FailureCodes.Contains(TEXT("SKIN_WEIGHT_CROSS_REGION_LEAK")));
		if (TestTrue(TEXT("Case 9b: TopBonePairOffenders populated"), UnityBadRep.TopBonePairOffenders.Num() >= 1))
		{
			TestEqual(TEXT("Case 9b: HostBoneName == fore_arm_r"), UnityBadRep.TopBonePairOffenders[0].HostBoneName, FString(TEXT("fore_arm_r")));
			TestEqual(TEXT("Case 9b: LeakedBoneName == Spine2"), UnityBadRep.TopBonePairOffenders[0].LeakedBoneName, FString(TEXT("Spine2")));
		}
	}

	return true;
}
#endif // ADO_WITH_SKIN_WEIGHT_OPTICS

#if ADO_WITH_PHYSICS_ASSET_OPTICS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOPhysicsAssetColliderEnvelopeAndMotionAuditTest,
	"AgentDataOptics.PhysicsAsset.ColliderEnvelopeAndMotionAudit",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOPhysicsAssetColliderEnvelopeAndMotionAuditTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	if (!TestNotNull(TEXT("AgentDataOpticsSubsystem available"), Sub))
	{
		return false;
	}

	// Build a realistic 10-bone humanoid skeleton (+X left, +Y forward, +Z up).
	TStrongObjectPtr<USkeleton> Skel(NewObject<USkeleton>(
		GetTransientPackage(),
		MakeUniqueObjectName(GetTransientPackage(), USkeleton::StaticClass(), TEXT("ADO_PATest_Skel")),
		RF_Transient));
	{
		FReferenceSkeletonModifier Mod(Skel.Get());
		Mod.Add(FMeshBoneInfo(TEXT("root"), TEXT("root"), INDEX_NONE), FTransform::Identity);                           // 0
		Mod.Add(FMeshBoneInfo(TEXT("pelvis"), TEXT("pelvis"), 0), FTransform(FVector(0.0, 0.0, 95.0)));                // 1 -> (0,0,95)
		Mod.Add(FMeshBoneInfo(TEXT("spine_03"), TEXT("spine_03"), 1), FTransform(FVector(0.0, 0.0, 27.0)));            // 2 -> (0,0,122)
		Mod.Add(FMeshBoneInfo(TEXT("head"), TEXT("head"), 2), FTransform(FVector(0.0, 0.0, 38.0)));                    // 3 -> (0,0,160)
		Mod.Add(FMeshBoneInfo(TEXT("thigh_l"), TEXT("thigh_l"), 1), FTransform(FVector(10.0, 0.0, -3.0)));             // 4 -> (10,0,92)
		Mod.Add(FMeshBoneInfo(TEXT("calf_l"), TEXT("calf_l"), 4), FTransform(FVector(0.0, 0.0, -40.0)));               // 5 -> (10,0,52)
		Mod.Add(FMeshBoneInfo(TEXT("thigh_r"), TEXT("thigh_r"), 1), FTransform(FVector(-10.0, 0.0, -3.0)));            // 6 -> (-10,0,92)
		Mod.Add(FMeshBoneInfo(TEXT("calf_r"), TEXT("calf_r"), 6), FTransform(FVector(0.0, 0.0, -40.0)));               // 7 -> (-10,0,52)
	}

	// Build closed-cap humanoid USkeletalMesh with distinct anatomical regions for Sphere, Box, Sphyl, TaperedCapsule, and Convex tests.
	TStrongObjectPtr<USkeletalMesh> BodyMesh(NewObject<USkeletalMesh>(
		GetTransientPackage(),
		MakeUniqueObjectName(GetTransientPackage(), USkeletalMesh::StaticClass(), TEXT("ADO_PATest_BodyMesh")),
		RF_Transient));
	{
		BodyMesh->SetSkeleton(Skel.Get());
		BodyMesh->GetRefSkeleton() = Skel->GetReferenceSkeleton();
		BodyMesh->CalculateInvRefMatrices();
		UMaterialInterface* ValidMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
		BodyMesh->GetMaterials().Add(FSkeletalMaterial(ValidMat ? ValidMat : UMaterial::GetDefaultMaterial(MD_Surface), true, false, TEXT("Skin"), TEXT("Skin")));
		FSkeletalMeshLODInfo& LodInfo = BodyMesh->AddLODInfo();
		LodInfo.BuildSettings.bRecomputeNormals = false;
		LodInfo.BuildSettings.bRecomputeTangents = false;
		LodInfo.ReductionSettings.NumOfTrianglesPercentage = 1.0f;
		LodInfo.ReductionSettings.NumOfVertPercentage = 1.0f;
		if (FSkeletalMeshModel* ImportedModel = BodyMesh->GetImportedModel())
		{
			if (ImportedModel->LODModels.Num() == 0)
			{
				ImportedModel->LODModels.Add(new FSkeletalMeshLODModel());
			}
		}

		FMeshDescription MD;
		FSkeletalMeshAttributes Attrs(MD);
		Attrs.Register();
		{
			const FReferenceSkeleton& Ref = BodyMesh->GetRefSkeleton();
			auto BNames = Attrs.GetBoneNames();
			auto BParents = Attrs.GetBoneParentIndices();
			auto BPoses = Attrs.GetBonePoses();
			for (int32 b = 0; b < Ref.GetRawBoneNum(); ++b)
			{
				const FBoneID BID = Attrs.CreateBone();
				BNames[BID] = Ref.GetBoneName(b);
				BParents[BID] = Ref.GetRawParentIndex(b);
				BPoses[BID] = Ref.GetRawRefBonePose()[b];
			}
		}

		const FPolygonGroupID PG = MD.CreatePolygonGroup();
		Attrs.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("Skin");
		TVertexAttributesRef<FVector3f> VPos = MD.GetVertexPositions();
		FSkinWeightsVertexAttributesRef VSW = Attrs.GetVertexSkinWeights();
		TVertexInstanceAttributesRef<FVector3f> INorm = Attrs.GetVertexInstanceNormals();
		TVertexInstanceAttributesRef<FVector3f> ITan = Attrs.GetVertexInstanceTangents();
		TVertexInstanceAttributesRef<FVector2f> IUV = Attrs.GetVertexInstanceUVs();
		IUV.SetNumChannels(1);

		auto MakeW = [](int32 BoneIdx) -> UE::AnimationCore::FBoneWeights
		{
			return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(static_cast<FBoneIndexType>(BoneIdx), 1.0f) });
		};

		auto AddCappedTaperedTube = [&](const FVector3f& StartPt, const FVector3f& EndPt, float RStart, float REnd, int32 Rings, int32 Segs, int32 BoneIdx)
		{
			const FVector3f Axis = (EndPt - StartPt).GetSafeNormal();
			FVector3f U, V;
			Axis.FindBestAxisVectors(U, V);
			if (FVector3f::DotProduct(FVector3f::CrossProduct(U, V), Axis) < 0.0f) V = -V;
			const UE::AnimationCore::FBoneWeights W = MakeW(BoneIdx);

			TArray<FVertexID> Grid;
			Grid.SetNum((Rings + 1) * Segs);
			TArray<FVector3f> GridN;
			GridN.SetNum((Rings + 1) * Segs);
			for (int32 r = 0; r <= Rings; ++r)
			{
				const float Frac = static_cast<float>(r) / static_cast<float>(Rings);
				const FVector3f C = FMath::Lerp(StartPt, EndPt, Frac);
				const float Rad = FMath::Lerp(RStart, REnd, Frac);
				for (int32 s = 0; s < Segs; ++s)
				{
					const float Ang = (2.0f * PI * static_cast<float>(s)) / static_cast<float>(Segs);
					const FVector3f N = (U * FMath::Cos(Ang) + V * FMath::Sin(Ang)).GetSafeNormal();
					const FVertexID VID = MD.CreateVertex();
					VPos[VID] = C + N * Rad;
					VSW.Set(VID, W);
					Grid[r * Segs + s] = VID;
					GridN[r * Segs + s] = N;
				}
			}

			auto MkI = [&](FVertexID VID, const FVector3f& N, float u, float v)
			{
				const FVertexInstanceID I = MD.CreateVertexInstance(VID);
				INorm[I] = N.GetSafeNormal();
				ITan[I] = FVector3f::CrossProduct(Axis, INorm[I]).GetSafeNormal();
				IUV.Set(I, 0, FVector2f(u, v));
				return I;
			};

			for (int32 r = 0; r < Rings; ++r)
			{
				for (int32 s = 0; s < Segs; ++s)
				{
					const int32 ns = (s + 1) % Segs;
					const int32 A = r * Segs + s;
					const int32 B = r * Segs + ns;
					const int32 C = (r + 1) * Segs + ns;
					const int32 D = (r + 1) * Segs + s;
					MD.CreateTriangle(PG, { MkI(Grid[A], GridN[A], 0, 0), MkI(Grid[C], GridN[C], 1, 1), MkI(Grid[B], GridN[B], 1, 0) });
					MD.CreateTriangle(PG, { MkI(Grid[A], GridN[A], 0, 0), MkI(Grid[D], GridN[D], 0, 1), MkI(Grid[C], GridN[C], 1, 1) });
				}
			}

			// Watertight end caps so signed-distance surface queries see a closed volume
			const FVertexID VStartCenter = MD.CreateVertex();
			VPos[VStartCenter] = StartPt;
			VSW.Set(VStartCenter, W);
			const FVertexID VEndCenter = MD.CreateVertex();
			VPos[VEndCenter] = EndPt;
			VSW.Set(VEndCenter, W);
			for (int32 s = 0; s < Segs; ++s)
			{
				const int32 ns = (s + 1) % Segs;
				// Start cap normal = -Axis
				MD.CreateTriangle(PG, { MkI(VStartCenter, -Axis, 0.5f, 0.5f), MkI(Grid[s], -Axis, 0, 0), MkI(Grid[ns], -Axis, 1, 0) });
				// End cap normal = +Axis
				MD.CreateTriangle(PG, { MkI(VEndCenter, Axis, 0.5f, 0.5f), MkI(Grid[Rings * Segs + ns], Axis, 1, 1), MkI(Grid[Rings * Segs + s], Axis, 0, 1) });
			}
		};

		auto AddSphere = [&](const FVector3f& Center, float Radius, int32 LatSteps, int32 LonSteps, int32 BoneIdx)
		{
			const UE::AnimationCore::FBoneWeights W = MakeW(BoneIdx);
			TArray<FVertexID> RingV;
			RingV.SetNum((LatSteps - 1) * LonSteps);
			for (int32 la = 1; la < LatSteps; ++la)
			{
				const float Phi = (PI * static_cast<float>(la)) / static_cast<float>(LatSteps);
				const float SinP = FMath::Sin(Phi);
				const float CosP = FMath::Cos(Phi);
				for (int32 lo = 0; lo < LonSteps; ++lo)
				{
					const float Th = (2.0f * PI * static_cast<float>(lo)) / static_cast<float>(LonSteps);
					const FVector3f Dir(SinP * FMath::Cos(Th), SinP * FMath::Sin(Th), CosP);
					const FVertexID VID = MD.CreateVertex();
					VPos[VID] = Center + Dir * Radius;
					VSW.Set(VID, W);
					RingV[(la - 1) * LonSteps + lo] = VID;
				}
			}
			const FVertexID North = MD.CreateVertex();
			VPos[North] = Center + FVector3f(0.0f, 0.0f, Radius);
			VSW.Set(North, W);
			const FVertexID South = MD.CreateVertex();
			VPos[South] = Center - FVector3f(0.0f, 0.0f, Radius);
			VSW.Set(South, W);

			auto MkI = [&](FVertexID VID)
			{
				const FVertexInstanceID I = MD.CreateVertexInstance(VID);
				const FVector3f N = (VPos[VID] - Center).GetSafeNormal();
				INorm[I] = N;
				ITan[I] = FVector3f::CrossProduct(FVector3f(0, 0, 1), N).GetSafeNormal();
				IUV.Set(I, 0, FVector2f(0.5f, 0.5f));
				return I;
			};

			for (int32 lo = 0; lo < LonSteps; ++lo)
			{
				const int32 nlo = (lo + 1) % LonSteps;
				// UE LH front-face winding: Cross(P2-P0, P1-P0) points outward (+N)
				MD.CreateTriangle(PG, { MkI(North), MkI(RingV[nlo]), MkI(RingV[lo]) });
				const int32 LastRow = (LatSteps - 2) * LonSteps;
				MD.CreateTriangle(PG, { MkI(South), MkI(RingV[LastRow + lo]), MkI(RingV[LastRow + nlo]) });
			}
			for (int32 la = 0; la < LatSteps - 2; ++la)
			{
				for (int32 lo = 0; lo < LonSteps; ++lo)
				{
					const int32 nlo = (lo + 1) % LonSteps;
					const FVertexID A = RingV[la * LonSteps + lo];
					const FVertexID B = RingV[la * LonSteps + nlo];
					const FVertexID C = RingV[(la + 1) * LonSteps + nlo];
					const FVertexID D = RingV[(la + 1) * LonSteps + lo];
					MD.CreateTriangle(PG, { MkI(A), MkI(C), MkI(D) });
					MD.CreateTriangle(PG, { MkI(A), MkI(B), MkI(C) });
				}
			}
		};

		auto AddClosedBox = [&](const FVector3f& Center, const FVector3f& HalfExt, int32 BoneIdx)
		{
			const UE::AnimationCore::FBoneWeights W = MakeW(BoneIdx);
			const FVector3f Corners[8] = {
				Center + FVector3f(-HalfExt.X, -HalfExt.Y, -HalfExt.Z), // 0
				Center + FVector3f( HalfExt.X, -HalfExt.Y, -HalfExt.Z), // 1
				Center + FVector3f( HalfExt.X,  HalfExt.Y, -HalfExt.Z), // 2
				Center + FVector3f(-HalfExt.X,  HalfExt.Y, -HalfExt.Z), // 3
				Center + FVector3f(-HalfExt.X, -HalfExt.Y,  HalfExt.Z), // 4
				Center + FVector3f( HalfExt.X, -HalfExt.Y,  HalfExt.Z), // 5
				Center + FVector3f( HalfExt.X,  HalfExt.Y,  HalfExt.Z), // 6
				Center + FVector3f(-HalfExt.X,  HalfExt.Y,  HalfExt.Z)  // 7
			};
			FVertexID CV[8];
			for (int32 i = 0; i < 8; ++i)
			{
				CV[i] = MD.CreateVertex();
				VPos[CV[i]] = Corners[i];
				VSW.Set(CV[i], W);
			}
			auto MkFace = [&](int32 a, int32 b, int32 c, int32 d, const FVector3f& N)
			{
				auto MkI = [&](int32 idx)
				{
					const FVertexInstanceID I = MD.CreateVertexInstance(CV[idx]);
					INorm[I] = N;
					ITan[I] = FVector3f(1, 0, 0);
					IUV.Set(I, 0, FVector2f(0.5f, 0.5f));
					return I;
				};
				// Ensure Cross(P2-P0, P1-P0) . N > 0
				if (FVector3f::DotProduct(FVector3f::CrossProduct(Corners[c] - Corners[a], Corners[b] - Corners[a]), N) > 0.0f)
				{
					MD.CreateTriangle(PG, { MkI(a), MkI(b), MkI(c) });
					MD.CreateTriangle(PG, { MkI(a), MkI(c), MkI(d) });
				}
				else
				{
					MD.CreateTriangle(PG, { MkI(a), MkI(c), MkI(b) });
					MD.CreateTriangle(PG, { MkI(a), MkI(d), MkI(c) });
				}
			};
			MkFace(0, 1, 2, 3, FVector3f(0, 0, -1));
			MkFace(4, 5, 6, 7, FVector3f(0, 0,  1));
			MkFace(0, 1, 5, 4, FVector3f(0, -1, 0));
			MkFace(3, 2, 6, 7, FVector3f(0,  1, 0));
			MkFace(0, 3, 7, 4, FVector3f(-1, 0, 0));
			MkFace(1, 2, 6, 5, FVector3f( 1, 0, 0));
		};

		auto AddCapsuleMesh = [&](const FVector3f& TopAxisPt, const FVector3f& BotAxisPt, float RTop, float RBot, int32 BodyRings, int32 CapRings, int32 Segs, int32 BoneIdx)
		{
			// Watertight tapered capsule matching FKSphylElem / FKTaperedCapsuleElem geometry (Axis = Top -> Bot, +Z up)
			const FVector3f Axis = (TopAxisPt - BotAxisPt).GetSafeNormal();
			FVector3f U, V;
			Axis.FindBestAxisVectors(U, V);
			if (FVector3f::DotProduct(FVector3f::CrossProduct(U, V), Axis) < 0.0f) V = -V;
			const UE::AnimationCore::FBoneWeights W = MakeW(BoneIdx);

			TArray<TArray<FVertexID>> RingList;
			TArray<TArray<FVector3f>> NormList;
			auto PushRing = [&](const FVector3f& C, float Rad, float AxialN)
			{
				TArray<FVertexID> RV;
				TArray<FVector3f> RN;
				RV.SetNum(Segs);
				RN.SetNum(Segs);
				const float RadN = FMath::Sqrt(FMath::Max(0.0f, 1.0f - AxialN * AxialN));
				for (int32 s = 0; s < Segs; ++s)
				{
					const float Ang = (2.0f * PI * static_cast<float>(s)) / static_cast<float>(Segs);
					const FVector3f RadDir = (U * FMath::Cos(Ang) + V * FMath::Sin(Ang)).GetSafeNormal();
					const FVertexID VID = MD.CreateVertex();
					VPos[VID] = C + RadDir * Rad;
					VSW.Set(VID, W);
					RV[s] = VID;
					RN[s] = (RadDir * RadN + Axis * AxialN).GetSafeNormal();
				}
				RingList.Add(MoveTemp(RV));
				NormList.Add(MoveTemp(RN));
			};

			// Bottom hemisphere (-Axis -> equator)
			for (int32 c = 1; c < CapRings; ++c)
			{
				const float Elev = -0.5f * PI + (0.5f * PI * static_cast<float>(c)) / static_cast<float>(CapRings);
				PushRing(BotAxisPt + Axis * (RBot * FMath::Sin(Elev)), RBot * FMath::Cos(Elev), FMath::Sin(Elev));
			}
			// Cylinder body (Bot -> Top)
			for (int32 r = 0; r <= BodyRings; ++r)
			{
				const float Frac = static_cast<float>(r) / static_cast<float>(BodyRings);
				PushRing(FMath::Lerp(BotAxisPt, TopAxisPt, Frac), FMath::Lerp(RBot, RTop, Frac), 0.0f);
			}
			// Top hemisphere (equator -> +Axis)
			for (int32 c = 1; c < CapRings; ++c)
			{
				const float Elev = (0.5f * PI * static_cast<float>(c)) / static_cast<float>(CapRings);
				PushRing(TopAxisPt + Axis * (RTop * FMath::Sin(Elev)), RTop * FMath::Cos(Elev), FMath::Sin(Elev));
			}

			const FVertexID BotPole = MD.CreateVertex();
			VPos[BotPole] = BotAxisPt - Axis * RBot;
			VSW.Set(BotPole, W);
			const FVertexID TopPole = MD.CreateVertex();
			VPos[TopPole] = TopAxisPt + Axis * RTop;
			VSW.Set(TopPole, W);

			auto MkI = [&](FVertexID VID, const FVector3f& N)
			{
				const FVertexInstanceID I = MD.CreateVertexInstance(VID);
				INorm[I] = N.GetSafeNormal();
				ITan[I] = FVector3f::CrossProduct(Axis, INorm[I]).GetSafeNormal();
				IUV.Set(I, 0, FVector2f(0.5f, 0.5f));
				return I;
			};

			// Bottom pole fan (outward = -Axis)
			for (int32 s = 0; s < Segs; ++s)
			{
				const int32 ns = (s + 1) % Segs;
				MD.CreateTriangle(PG, { MkI(BotPole, -Axis), MkI(RingList[0][s], NormList[0][s]), MkI(RingList[0][ns], NormList[0][ns]) });
			}
			// Quads between consecutive rings (Cross(B-A, C-A) = +Rad)
			for (int32 r = 0; r + 1 < RingList.Num(); ++r)
			{
				for (int32 s = 0; s < Segs; ++s)
				{
					const int32 ns = (s + 1) % Segs;
					MD.CreateTriangle(PG, { MkI(RingList[r][s], NormList[r][s]), MkI(RingList[r + 1][ns], NormList[r + 1][ns]), MkI(RingList[r][ns], NormList[r][ns]) });
					MD.CreateTriangle(PG, { MkI(RingList[r][s], NormList[r][s]), MkI(RingList[r + 1][s], NormList[r + 1][s]), MkI(RingList[r + 1][ns], NormList[r + 1][ns]) });
				}
			}
			// Top pole fan (outward = +Axis)
			const int32 LastR = RingList.Num() - 1;
			for (int32 s = 0; s < Segs; ++s)
			{
				const int32 ns = (s + 1) % Segs;
				MD.CreateTriangle(PG, { MkI(TopPole, Axis), MkI(RingList[LastR][ns], NormList[LastR][ns]), MkI(RingList[LastR][s], NormList[LastR][s]) });
			}
		};

		// Pelvis (bone 1): closed box at (0,0,97), half-extents (10, 10, 6) -> 20x20x12 cm
		AddClosedBox(FVector3f(0.0f, 0.0f, 97.0f), FVector3f(10.0f, 10.0f, 6.0f), 1);
		// Torso spine_03 (bone 2): capsule Z=117.5..130.5 axis, R=14.0 cm (total span Z=103.5..144.5)
		AddCapsuleMesh(FVector3f(0.0f, 0.0f, 130.5f), FVector3f(0.0f, 0.0f, 117.5f), 14.0f, 14.0f, 6, 4, 20, 2);
		// Head (bone 3): sphere at (0,0,160), R=10.0 cm
		AddSphere(FVector3f(0.0f, 0.0f, 160.0f), 10.0f, 10, 16, 3);
		// Left thigh (bone 4): tapered capsule Z=84.5..59.5 axis, RTop=8.0 -> RBot=6.0 cm
		AddCapsuleMesh(FVector3f(10.0f, 0.0f, 84.5f), FVector3f(10.0f, 0.0f, 59.5f), 8.0f, 6.0f, 8, 4, 16, 4);
		// Left calf (bone 5): capped tube Z=52..12, R=5.5 cm (for Convex prism test)
		AddCappedTaperedTube(FVector3f(10.0f, 0.0f, 52.0f), FVector3f(10.0f, 0.0f, 12.0f), 5.5f, 5.5f, 8, 16, 5);
		// Right thigh (bone 6): capsule Z=84.5..59.5 axis, R=7.5 cm
		AddCapsuleMesh(FVector3f(-10.0f, 0.0f, 84.5f), FVector3f(-10.0f, 0.0f, 59.5f), 7.5f, 7.5f, 8, 4, 16, 6);
		// Right calf (bone 7): capped tube Z=52..12, R=5.5 cm
		AddCappedTaperedTube(FVector3f(-10.0f, 0.0f, 52.0f), FVector3f(-10.0f, 0.0f, 12.0f), 5.5f, 5.5f, 8, 16, 7);

		BodyMesh->CreateMeshDescription(0, MoveTemp(MD));
		BodyMesh->CommitMeshDescription(0);
		BodyMesh->Build();
		FAssetCompilingManager::Get().FinishAllCompilation();
	}

	auto AddBodySetup = [](UPhysicsAsset* PA, const FName& BoneName) -> USkeletalBodySetup*
	{
		USkeletalBodySetup* BS = NewObject<USkeletalBodySetup>(PA, NAME_None, RF_Transient);
		BS->BoneName = BoneName;
		PA->SkeletalBodySetups.Add(BS);
		return BS;
	};

	auto BuildCleanFlushPA = [&](const FString& Name) -> UPhysicsAsset*
	{
		UPhysicsAsset* PA = NewObject<UPhysicsAsset>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UPhysicsAsset::StaticClass(), FName(*Name)),
			RF_Transient);

		// 1. Sphere on head (0,0,160), skin R=10 -> collider R=9.5 cm
		{
			USkeletalBodySetup* BS = AddBodySetup(PA, TEXT("head"));
			FKSphereElem E(9.5f);
			E.Center = FVector::ZeroVector;
			BS->AggGeom.SphereElems.Add(E);
		}
		// 2. Box on pelvis (0,0,95), skin Z=91..103 R=12.5 -> Box centered at local (0,0,+2) extents 19 x 19 x 11 cm
		{
			USkeletalBodySetup* BS = AddBodySetup(PA, TEXT("pelvis"));
			FKBoxElem E(19.0f, 19.0f, 11.0f);
			E.Center = FVector(0.0, 0.0, 2.0);
			BS->AggGeom.BoxElems.Add(E);
		}
		// 3. Sphyl on spine_03 (0,0,122), skin Z=104..144 R=14 -> Sphyl at local (0,0,+2), R=13.4, Len=13.0 (total Z span ~39.8 cm)
		{
			USkeletalBodySetup* BS = AddBodySetup(PA, TEXT("spine_03"));
			FKSphylElem E(13.4f, 13.0f);
			E.Center = FVector(0.0, 0.0, 2.0);
			BS->AggGeom.SphylElems.Add(E);
		}
		// 4. TaperedCapsule on thigh_l (10,0,92), skin Z=92..52 R=8->6 -> Top(+Z)=Radius0=7.4, Bot(-Z)=Radius1=5.6, Len=25, local Z=-20
		{
			USkeletalBodySetup* BS = AddBodySetup(PA, TEXT("thigh_l"));
			FKTaperedCapsuleElem E(7.4f, 5.6f, 25.0f);
			E.Center = FVector(0.0, 0.0, -20.0);
			BS->AggGeom.TaperedCapsuleElems.Add(E);
		}
		// 5. Convex octagonal prism on calf_l (10,0,52), skin Z=52..12 R=5.5 -> Convex R=5.0, local Z=-1..-39
		{
			USkeletalBodySetup* BS = AddBodySetup(PA, TEXT("calf_l"));
			FKConvexElem E;
			constexpr int32 Sides = 8;
			for (int32 s = 0; s < Sides; ++s)
			{
				const double Ang = (2.0 * PI * static_cast<double>(s)) / static_cast<double>(Sides);
				E.VertexData.Add(FVector(5.0 * FMath::Cos(Ang), 5.0 * FMath::Sin(Ang), -1.0));
				E.VertexData.Add(FVector(5.0 * FMath::Cos(Ang), 5.0 * FMath::Sin(Ang), -39.0));
			}
			for (int32 s = 0; s < Sides; ++s)
			{
				const int32 ns = (s + 1) % Sides;
				const int32 T0 = s * 2, B0 = s * 2 + 1, T1 = ns * 2, B1 = ns * 2 + 1;
				E.IndexData.Add(T0); E.IndexData.Add(B1); E.IndexData.Add(B0);
				E.IndexData.Add(T0); E.IndexData.Add(T1); E.IndexData.Add(B1);
			}
			// Close top & bottom octagonal prism caps so the convex hull is a watertight solid!
			for (int32 s = 1; s + 1 < Sides; ++s)
			{
				E.IndexData.Add(0); E.IndexData.Add(s * 2); E.IndexData.Add((s + 1) * 2);
				E.IndexData.Add(1); E.IndexData.Add((s + 1) * 2 + 1); E.IndexData.Add(s * 2 + 1);
			}
			E.UpdateElemBox();
			BS->AggGeom.ConvexElems.Add(E);
		}
		// 6. Sphyl on thigh_r (-10,0,92), skin Z=92..52 R=7.5 -> R=7.0, Len=25, local Z=-20
		{
			USkeletalBodySetup* BS = AddBodySetup(PA, TEXT("thigh_r"));
			FKSphylElem E(7.0f, 25.0f);
			E.Center = FVector(0.0, 0.0, -20.0);
			BS->AggGeom.SphylElems.Add(E);
		}
		return PA;
	};

	const FString TempDir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("ADO_Tests"), TEXT("PhysicsAssetUnit"));
	IFileManager::Get().MakeDirectory(*TempDir, true);
	ON_SCOPE_EXIT { ADOTestHelpers::CleanTestDir(TempDir); };

	// Case 1: Clean Flush PA exercising all 5 UE 5.9 primitive shapes (Sphere, Box, Sphyl, TaperedCapsule, Convex) -> PASS
	{
		TStrongObjectPtr<UPhysicsAsset> CleanPA(BuildCleanFlushPA(TEXT("ADO_PA_Clean")));
		const FADOPhysicsAssetOpticsReport Rep = Sub->AuditPhysicsAssetColliders(BodyMesh.Get(), CleanPA.Get());
		TestTrue(FString::Printf(TEXT("Case 1 (Clean all-5-shape PA): passes (%s)"), *Rep.SummaryLog), Rep.bPassed);
		TestEqual(TEXT("Case 1: FailureCode == NONE"), Rep.FailureCode, FString(TEXT("NONE")));
		TestEqual(TEXT("Case 1: AuditedPrimitiveCount == 6"), Rep.AuditedPrimitiveCount, 6);
		TestEqual(TEXT("Case 1: OvershootPrimitiveCount == 0"), Rep.OvershootPrimitiveCount, 0);
		TestEqual(TEXT("Case 1: DuplicateColliderPairCount == 0"), Rep.DuplicateColliderPairCount, 0);
		TestEqual(TEXT("Case 1: StepCliffCount == 0"), Rep.StepCliffCount, 0);
		TSharedPtr<FJsonObject> Case1Json;
		const TSharedRef<TJsonReader<>> Case1Reader = TJsonReaderFactory<>::Create(Rep.SummaryJson);
		TestTrue(TEXT("Case 1: SummaryJson parses cleanly"), FJsonSerializer::Deserialize(Case1Reader, Case1Json) && Case1Json.IsValid());
		if (Case1Json.IsValid())
		{
			TestTrue(TEXT("Case 1: SummaryJson passed == true"), Case1Json->GetBoolField(TEXT("passed")));
			TestEqual(TEXT("Case 1: SummaryJson auditedPrimitiveCount == 6"),
				static_cast<int32>(Case1Json->GetNumberField(TEXT("auditedPrimitiveCount"))), 6);
		}
	}

	// Case 2: +45 mm Overshoot Bulge on thigh_r -> COLLIDER_SKIN_OVERSHOOT_BULGE + 4-panel strip PNG
	{
		TStrongObjectPtr<UPhysicsAsset> BulgePA(BuildCleanFlushPA(TEXT("ADO_PA_Overshoot")));
		for (TObjectPtr<USkeletalBodySetup>& BS : BulgePA->SkeletalBodySetups)
		{
			if (BS && BS->BoneName == TEXT("thigh_r") && BS->AggGeom.SphylElems.Num() > 0)
			{
				BS->AggGeom.SphylElems[0].Radius = 12.0f; // +4.5 cm (+45 mm) past 7.5 cm thigh skin!
			}
		}
		const FString StripPath = FPaths::Combine(TempDir, TEXT("pa_overshoot.png"));
		const FADOPhysicsAssetOpticsReport Rep = Sub->AuditPhysicsAssetColliders(
			BodyMesh.Get(), BulgePA.Get(), nullptr, nullptr, 0, 5, 15.0f, 20.0f, 18.0f, 35.0f, StripPath, 256);
		TestFalse(TEXT("Case 2 (+45 mm thigh_r overshoot): fails"), Rep.bPassed);
		TestTrue(TEXT("Case 2: FailureCodes contains COLLIDER_SKIN_OVERSHOOT_BULGE"), Rep.FailureCodes.Contains(TEXT("COLLIDER_SKIN_OVERSHOOT_BULGE")));
		TestTrue(FString::Printf(TEXT("Case 2: WorstColliderSkinProtrusionMm in [35..55] (actual %.1f)"), Rep.WorstColliderSkinProtrusionMm),
			Rep.WorstColliderSkinProtrusionMm >= 35.0f && Rep.WorstColliderSkinProtrusionMm <= 55.0f);
		TestEqual(TEXT("Case 2: WorstOvershootBoneName == thigh_r"), Rep.WorstOvershootBoneName, FString(TEXT("thigh_r")));
		TestTrue(TEXT("Case 2: OvershootPrimitiveCount >= 1"), Rep.OvershootPrimitiveCount >= 1);
		TestTrue(TEXT("Case 2: Diagnostic strip PNG written (> 2 KB)"), IFileManager::Get().FileSize(*StripPath) > 2048);
	}

	// Case 3: Undersized thigh_r capsule -> COLLIDER_UNCOVERED_LIMB_GAP
	{
		TStrongObjectPtr<UPhysicsAsset> SmallPA(BuildCleanFlushPA(TEXT("ADO_PA_Uncovered")));
		for (TObjectPtr<USkeletalBodySetup>& BS : SmallPA->SkeletalBodySetups)
		{
			if (BS && BS->BoneName == TEXT("thigh_r") && BS->AggGeom.SphylElems.Num() > 0)
			{
				BS->AggGeom.SphylElems[0].Radius = 2.0f; // 55 mm radial gap inside 7.5 cm skin!
				BS->AggGeom.SphylElems[0].Length = 8.0f;
			}
		}
		const FADOPhysicsAssetOpticsReport Rep = Sub->AuditPhysicsAssetColliders(BodyMesh.Get(), SmallPA.Get());
		TestFalse(TEXT("Case 3 (undersized thigh_r capsule): fails"), Rep.bPassed);
		TestTrue(TEXT("Case 3: FailureCodes contains COLLIDER_UNCOVERED_LIMB_GAP"), Rep.FailureCodes.Contains(TEXT("COLLIDER_UNCOVERED_LIMB_GAP")));
		TestTrue(FString::Printf(TEXT("Case 3: WorstUncoveredSkinMm >= 40 mm (actual %.1f)"), Rep.WorstUncoveredSkinMm), Rep.WorstUncoveredSkinMm >= 40.0f);
		TestEqual(TEXT("Case 3: WorstUncoveredBoneName == thigh_r"), Rep.WorstUncoveredBoneName, FString(TEXT("thigh_r")));
	}

	// Case 4: Longitudinal Multi-Capsule Step Cliff on thigh_r (upper R=9.8 cm -> lower R=6.0 cm) -> COLLIDER_LONGITUDINAL_STEP_CLIFF
	{
		TStrongObjectPtr<UPhysicsAsset> StepPA(BuildCleanFlushPA(TEXT("ADO_PA_StepCliff")));
		for (TObjectPtr<USkeletalBodySetup>& BS : StepPA->SkeletalBodySetups)
		{
			if (BS && BS->BoneName == TEXT("thigh_r"))
			{
				BS->AggGeom.SphylElems.Reset();
				FKSphylElem Upper(9.8f, 10.0f);
				Upper.Center = FVector(0.0, 0.0, -10.0); // Z=82, +23 mm over skin
				FKSphylElem Lower(6.0f, 10.0f);
				Lower.Center = FVector(0.0, 0.0, -30.0); // Z=62, -15 mm under skin -> ~38 mm step cliff!
				BS->AggGeom.SphylElems.Add(Upper);
				BS->AggGeom.SphylElems.Add(Lower);
			}
		}
		const FADOPhysicsAssetOpticsReport Rep = Sub->AuditPhysicsAssetColliders(BodyMesh.Get(), StepPA.Get());
		TestFalse(TEXT("Case 4 (stepped multi-capsule thigh_r): fails"), Rep.bPassed);
		TestTrue(TEXT("Case 4: FailureCodes contains COLLIDER_LONGITUDINAL_STEP_CLIFF"), Rep.FailureCodes.Contains(TEXT("COLLIDER_LONGITUDINAL_STEP_CLIFF")));
		TestTrue(FString::Printf(TEXT("Case 4: WorstLongitudinalStepCliffMm >= 22 mm (actual %.1f)"), Rep.WorstLongitudinalStepCliffMm),
			Rep.WorstLongitudinalStepCliffMm >= 22.0f);
		TestTrue(TEXT("Case 4: StepCliffCount >= 1"), Rep.StepCliffCount >= 1);
	}

	// Case 4b: Two clean equal-radius (+3.5 mm flush) capsules on thigh_r adjacent to thigh_l -> MUST NOT false-fire STEP_CLIFF!
	{
		TStrongObjectPtr<UPhysicsAsset> FlushMultiPA(BuildCleanFlushPA(TEXT("ADO_PA_FlushMulti")));
		for (TObjectPtr<USkeletalBodySetup>& BS : FlushMultiPA->SkeletalBodySetups)
		{
			if (BS && BS->BoneName == TEXT("thigh_r"))
			{
				BS->AggGeom.SphylElems.Reset();
				FKSphylElem Upper(7.85f, 10.0f);
				Upper.Center = FVector(0.0, 0.0, -14.0);
				FKSphylElem Lower(7.85f, 10.0f);
				Lower.Center = FVector(0.0, 0.0, -26.0);
				BS->AggGeom.SphylElems.Add(Upper);
				BS->AggGeom.SphylElems.Add(Lower);
			}
		}
		const FADOPhysicsAssetOpticsReport Rep = Sub->AuditPhysicsAssetColliders(BodyMesh.Get(), FlushMultiPA.Get());
		TestFalse(FString::Printf(TEXT("Case 4b (two clean equal-radius thigh_r capsules adjacent to thigh_l): no false STEP_CLIFF (step=%.1fmm)"),
			Rep.WorstLongitudinalStepCliffMm),
			Rep.FailureCodes.Contains(TEXT("COLLIDER_LONGITUDINAL_STEP_CLIFF")));
		TestEqual(TEXT("Case 4b: StepCliffCount == 0"), Rep.StepCliffCount, 0);
	}

	// Case 5: Primary + Companion PA Stacked Duplicate Collider -> COLLIDER_DUPLICATE_OVERLAP
	{
		TStrongObjectPtr<UPhysicsAsset> CleanPA(BuildCleanFlushPA(TEXT("ADO_PA_Primary")));
		TStrongObjectPtr<UPhysicsAsset> CompanionPA(NewObject<UPhysicsAsset>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UPhysicsAsset::StaticClass(), TEXT("ADO_PA_CompanionDup")),
			RF_Transient));
		{
			USkeletalBodySetup* BS = AddBodySetup(CompanionPA.Get(), TEXT("head"));
			FKSphereElem DupSphere(9.4f);
			DupSphere.Center = FVector::ZeroVector;
			BS->AggGeom.SphereElems.Add(DupSphere);
		}
		const FADOPhysicsAssetOpticsReport Rep = Sub->AuditPhysicsAssetColliders(BodyMesh.Get(), CleanPA.Get(), CompanionPA.Get());
		TestFalse(TEXT("Case 5 (Companion PA duplicate head sphere): fails"), Rep.bPassed);
		TestTrue(TEXT("Case 5: FailureCodes contains COLLIDER_DUPLICATE_OVERLAP"), Rep.FailureCodes.Contains(TEXT("COLLIDER_DUPLICATE_OVERLAP")));
		TestTrue(TEXT("Case 5: DuplicateColliderPairCount >= 1"), Rep.DuplicateColliderPairCount >= 1);
		TestEqual(TEXT("Case 5: CompanionPrimitiveCount == 1"), Rep.CompanionPrimitiveCount, 1);
	}

	// Case 6: Animated Wide-Stride Mid-Air Protrusion (pelvis-attached collider sitting inside thigh_l at rest -> mid-air during stride!)
	{
		TStrongObjectPtr<UPhysicsAsset> MotionPA(BuildCleanFlushPA(TEXT("ADO_PA_MotionBridge")));
		// Add a pelvis-attached capsule occupying thigh_l's rest volume at (10, 0, 73) -> local (10, 0, -22) under pelvis (0,0,95).
		// Flush inside thigh_l at rest (<= 0 mm rest protrusion), but when thigh_l swings +60 deg forward in stride it sticks out > 80 mm in mid-air!
		for (TObjectPtr<USkeletalBodySetup>& BS : MotionPA->SkeletalBodySetups)
		{
			if (BS && BS->BoneName == TEXT("pelvis"))
			{
				FKSphylElem Bridge(5.5f, 12.0f);
				Bridge.Center = FVector(10.0, 0.0, -22.0);
				BS->AggGeom.SphylElems.Add(Bridge);
			}
		}

		// Author a 1.0 s stride UAnimSequence where thigh_l swings +60 deg around X and thigh_r swings -60 deg around X at t=0.5s.
		TStrongObjectPtr<UAnimSequence> StrideAnim(NewObject<UAnimSequence>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UAnimSequence::StaticClass(), TEXT("ADO_PA_StrideAnim")),
			RF_Transient));
		StrideAnim->SetSkeleton(Skel.Get());
		{
			IAnimationDataController& Ctrl = StrideAnim->GetController();
			Ctrl.OpenBracket(FText::FromString(TEXT("BuildStrideAnim")));
			Ctrl.InitializeModel();
			Ctrl.SetFrameRate(FFrameRate(10, 1));
			Ctrl.SetNumberOfFrames(FFrameNumber(10));
			const FReferenceSkeleton& Ref = Skel->GetReferenceSkeleton();
			auto AddTrack = [&](const FName& BoneName, const FQuat& PeakRot)
			{
				const int32 BIdx = Ref.FindBoneIndex(BoneName);
				const FTransform RefT = Ref.GetRefBonePose()[BIdx];
				Ctrl.AddBoneCurve(BoneName);
				TArray<FVector3f> PosKeys;
				TArray<FQuat4f> RotKeys;
				TArray<FVector3f> ScaleKeys;
				for (int32 f = 0; f <= 10; ++f)
				{
					const float S = FMath::Sin(PI * static_cast<float>(f) / 10.0f);
					PosKeys.Add(FVector3f(RefT.GetLocation()));
					RotKeys.Add(FQuat4f(FQuat::Slerp(RefT.GetRotation(), PeakRot * RefT.GetRotation(), S)));
					ScaleKeys.Add(FVector3f::OneVector);
				}
				Ctrl.SetBoneTrackKeys(BoneName, PosKeys, RotKeys, ScaleKeys);
			};
			AddTrack(TEXT("thigh_l"), FQuat(FVector::XAxisVector, FMath::DegreesToRadians(60.0)));
			AddTrack(TEXT("thigh_r"), FQuat(FVector::XAxisVector, FMath::DegreesToRadians(-60.0)));
			Ctrl.NotifyPopulated();
			Ctrl.CloseBracket();
		}

		const FString MotionStripPath = FPaths::Combine(TempDir, TEXT("pa_motion_midair.png"));
		const FADOPhysicsAssetOpticsReport Rep = Sub->AuditPhysicsAssetColliders(
			BodyMesh.Get(), MotionPA.Get(), nullptr, StrideAnim.Get(), 0, 5, 15.0f, 20.0f, 18.0f, 35.0f, MotionStripPath, 256);
		TestFalse(TEXT("Case 6 (pelvis-attached capsule mid-air during wide stride): fails"), Rep.bPassed);
		TestTrue(TEXT("Case 6: FailureCodes contains COLLIDER_MIDAIR_PROTRUSION_IN_MOTION"),
			Rep.FailureCodes.Contains(TEXT("COLLIDER_MIDAIR_PROTRUSION_IN_MOTION")));
		TestTrue(TEXT("Case 6: EvaluatedFrameCount >= 3"), Rep.EvaluatedFrameCount >= 3);
		TestTrue(FString::Printf(TEXT("Case 6: WorstMotionMidAirGapMm >= 50 mm (actual %.1f)"), Rep.WorstMotionMidAirGapMm),
			Rep.WorstMotionMidAirGapMm >= 50.0f);
		TestEqual(TEXT("Case 6: WorstMotionBoneName == pelvis"), Rep.WorstMotionBoneName, FString(TEXT("pelvis")));
		TestTrue(TEXT("Case 6: Motion diagnostic strip PNG written (> 2 KB)"), IFileManager::Get().FileSize(*MotionStripPath) > 2048);
	}

	// Case 7: Fail-Closed Invalid / Missing / Empty Inputs
	{
		const FADOPhysicsAssetOpticsReport NullRep = Sub->AuditPhysicsAssetColliders(nullptr);
		TestFalse(TEXT("Case 7a (nullptr): fails closed"), NullRep.bPassed);
		TestEqual(TEXT("Case 7a: PHYSICS_ASSET_INVALID_TARGET"), NullRep.FailureCode, FString(TEXT("PHYSICS_ASSET_INVALID_TARGET")));

		const FADOPhysicsAssetOpticsReport CdoRep = Sub->AuditPhysicsAssetColliders(USkeletalMesh::StaticClass()->GetDefaultObject());
		TestFalse(TEXT("Case 7b (CDO): fails closed"), CdoRep.bPassed);
		TestEqual(TEXT("Case 7b: PHYSICS_ASSET_INVALID_TARGET"), CdoRep.FailureCode, FString(TEXT("PHYSICS_ASSET_INVALID_TARGET")));

		const FADOPhysicsAssetOpticsReport MissingRep = Sub->AuditPhysicsAssetColliders(BodyMesh.Get());
		TestFalse(TEXT("Case 7c (missing PA): fails closed"), MissingRep.bPassed);
		TestEqual(TEXT("Case 7c: PHYSICS_ASSET_MISSING"), MissingRep.FailureCode, FString(TEXT("PHYSICS_ASSET_MISSING")));

		TStrongObjectPtr<UPhysicsAsset> EmptyPA(NewObject<UPhysicsAsset>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UPhysicsAsset::StaticClass(), TEXT("ADO_PA_Empty")),
			RF_Transient));
		const FADOPhysicsAssetOpticsReport EmptyRep = Sub->AuditPhysicsAssetColliders(BodyMesh.Get(), EmptyPA.Get());
		TestFalse(TEXT("Case 7d (empty PA): fails closed"), EmptyRep.bPassed);
		TestEqual(TEXT("Case 7d: PHYSICS_ASSET_EMPTY"), EmptyRep.FailureCode, FString(TEXT("PHYSICS_ASSET_EMPTY")));

		// Case 7e: UAnimMontage passed as OptionalAnimationAsset MUST NOT hit UE 5.9 AnimMontage.h:782 check(false)
		// AND must fail closed with PHYSICS_ASSET_UNREADABLE_ANIMATION (never silently PASS skipping the requested motion check!).
		TStrongObjectPtr<UPhysicsAsset> CleanPA(BuildCleanFlushPA(TEXT("ADO_PA_MontageSafe")));
		TStrongObjectPtr<UAnimMontage> Montage(NewObject<UAnimMontage>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UAnimMontage::StaticClass(), TEXT("ADO_PA_TestMontage")),
			RF_Transient));
		Montage->SetSkeleton(Skel.Get());
		const FADOPhysicsAssetOpticsReport MontageRep = Sub->AuditPhysicsAssetColliders(BodyMesh.Get(), CleanPA.Get(), nullptr, Montage.Get());
		TestFalse(TEXT("Case 7e (UAnimMontage): fails closed without crashing"), MontageRep.bPassed);
		TestEqual(TEXT("Case 7e: FailureCode == PHYSICS_ASSET_UNREADABLE_ANIMATION"),
			MontageRep.FailureCode, FString(TEXT("PHYSICS_ASSET_UNREADABLE_ANIMATION")));
	}

	return true;
}
#endif // ADO_WITH_PHYSICS_ASSET_OPTICS

#if ADO_WITH_SILHOUETTE_TRIM_OPTICS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOSilhouetteAndTrimFidelityTest,
	"AgentDataOptics.SilhouetteTrim.ProfilesRimsAndReferenceAudit",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOSilhouetteAndTrimFidelityTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	if (!TestNotNull(TEXT("AgentDataOpticsSubsystem available"), Sub))
	{
		return false;
	}

	// Synthetic A-line garment builder: Z = 30..140 cm, optional watertight double-wall bevel rims,
	// optional horizontal shelf step, vertical skirt ripple, pinched/bowtie neckline, and localized hem snag arch.
	auto BuildGarmentMesh = [](
		const FString& Name,
		bool bDoubleWalled,
		float ShelfStepCm,
		float RippleAmpCm,
		float NeckWidthScale,
		bool bNeckBowtieCrossover,
		float HemSnagArchCm) -> UStaticMesh*
	{
		UStaticMesh* Mesh = NewObject<UStaticMesh>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), FName(*Name)),
			RF_Transient);
		Mesh->SetNumSourceModels(1);
		FMeshDescription* MD = Mesh->CreateMeshDescription(0);
		FStaticMeshAttributes Attrs(*MD);
		Attrs.Register();
		TVertexAttributesRef<FVector3f> VPos = Attrs.GetVertexPositions();
		TVertexInstanceAttributesRef<FVector3f> INorm = Attrs.GetVertexInstanceNormals();
		TVertexInstanceAttributesRef<FVector2f> IUV = Attrs.GetVertexInstanceUVs();
		IUV.SetNumChannels(1);
		const FPolygonGroupID PG = MD->CreatePolygonGroup();

		constexpr int32 Rings = 28;
		constexpr int32 Segs = 32;
		constexpr float ZBot = 30.0f;
		constexpr float ZTop = 140.0f;
		constexpr float WallThickCm = 0.30f; // 3.0 mm double-wall lining thickness

		TArray<FVertexID> OuterGrid;
		OuterGrid.SetNum((Rings + 1) * Segs);
		TArray<FVector3f> OuterNorm;
		OuterNorm.SetNum((Rings + 1) * Segs);

		TArray<FVertexID> InnerGrid;
		if (bDoubleWalled) InnerGrid.SetNum((Rings + 1) * Segs);

		for (int32 r = 0; r <= Rings; ++r)
		{
			const float T = static_cast<float>(r) / static_cast<float>(Rings);
			const float BaseZ = FMath::Lerp(ZBot, ZTop, T);
			// Smooth A-line taper: 26 cm at hem -> 16 cm at collar
			float BaseRad = FMath::Lerp(26.0f, 16.0f, T);
			// Apply optional abrupt horizontal hip shelf at T in [0.42..0.52]
			if (ShelfStepCm > 0.0f && T >= 0.42f && T <= 0.52f)
			{
				BaseRad += ShelfStepCm;
			}
			// Apply optional sustained high-frequency vertical skirt ripple along T in [0.08..0.68]
			if (RippleAmpCm > 0.0f && T >= 0.08f && T <= 0.68f)
			{
				const float Phase = ((T - 0.08f) / 0.60f) * 4.5f * 2.0f * PI;
				BaseRad += RippleAmpCm * FMath::Sin(Phase);
			}
			// Apply optional pinched top neckline scale over top 3 rings
			const float NeckBlend = FMath::Clamp((T - 0.88f) / 0.12f, 0.0f, 1.0f);
			const float XScale = FMath::Lerp(1.0f, NeckWidthScale, NeckBlend);

			for (int32 s = 0; s < Segs; ++s)
			{
				// Angle 0 = +X (Left), PI/2 = +Y (Front), PI = -X (Right), 3PI/2 = -Y (Back)
				const float Ang = (2.0f * PI * static_cast<float>(s)) / static_cast<float>(Segs);
				float CosA = FMath::Cos(Ang);
				float SinA = FMath::Sin(Ang);
				float X = BaseRad * CosA * XScale;
				float Y = BaseRad * SinA * 0.78f;
				float Z = BaseZ;

				// Optional anterior V-neck bowtie crossover on top collar ring (swap left/right anterior vertices across X=0!)
				if (bNeckBowtieCrossover && r == Rings && SinA > 0.50f)
				{
					if (s == 7)       { X = -6.0f; Z = ZTop - 4.0f; }
					else if (s == 8)  { X =  6.0f; Z = ZTop - 1.0f; }
					else if (s == 9)  { X = -7.0f; Z = ZTop - 0.5f; }
					else if (s == 10) { X =  7.0f; Z = ZTop - 4.0f; }
				}

				// Optional localized hem snag arch on bottom 2 rings around front-left sector (s in 4..8)
				if (HemSnagArchCm > 0.0f && r <= 2)
				{
					const float RingFalloff = 1.0f - static_cast<float>(r) * 0.40f;
					const float AngDiff = FMath::Abs(static_cast<float>(s) - 6.0f);
					if (AngDiff <= 2.5f)
					{
						const float Bump = FMath::Cos((AngDiff / 2.5f) * 0.5f * PI);
						Z += HemSnagArchCm * Bump * RingFalloff;
					}
				}

				const FVector3f NOut = FVector3f(CosA, SinA, 0.0f).GetSafeNormal();
				const FVertexID OV = MD->CreateVertex();
				VPos[OV] = FVector3f(X, Y, Z);
				OuterGrid[r * Segs + s] = OV;
				OuterNorm[r * Segs + s] = NOut;

				if (bDoubleWalled)
				{
					const FVertexID IV = MD->CreateVertex();
					VPos[IV] = FVector3f(X, Y, Z) - NOut * WallThickCm;
					InnerGrid[r * Segs + s] = IV;
				}
			}
		}

		auto EmitTri = [&](FVertexID A, FVertexID B, FVertexID C, const FVector3f& NA, const FVector3f& NB, const FVector3f& NC)
		{
			const FVertexInstanceID IA = MD->CreateVertexInstance(A);
			const FVertexInstanceID IB = MD->CreateVertexInstance(B);
			const FVertexInstanceID IC = MD->CreateVertexInstance(C);
			INorm[IA] = NA; INorm[IB] = NB; INorm[IC] = NC;
			IUV.Set(IA, 0, FVector2f(0.1f, 0.1f));
			IUV.Set(IB, 0, FVector2f(0.9f, 0.1f));
			IUV.Set(IC, 0, FVector2f(0.5f, 0.9f));
			MD->CreatePolygon(PG, { IA, IB, IC });
		};

		// Outer wall triangles (UE LH outward normal = Cross(P2-P0, P1-P0))
		for (int32 r = 0; r < Rings; ++r)
		{
			for (int32 s = 0; s < Segs; ++s)
			{
				const int32 ns = (s + 1) % Segs;
				const int32 A = r * Segs + s;
				const int32 B = r * Segs + ns;
				const int32 C = (r + 1) * Segs + ns;
				const int32 D = (r + 1) * Segs + s;
				EmitTri(OuterGrid[A], OuterGrid[C], OuterGrid[B], OuterNorm[A], OuterNorm[C], OuterNorm[B]);
				EmitTri(OuterGrid[A], OuterGrid[D], OuterGrid[C], OuterNorm[A], OuterNorm[D], OuterNorm[C]);
			}
		}

		if (bDoubleWalled)
		{
			// Inner wall triangles (reversed winding, inward normal = -OuterNorm)
			for (int32 r = 0; r < Rings; ++r)
			{
				for (int32 s = 0; s < Segs; ++s)
				{
					const int32 ns = (s + 1) % Segs;
					const int32 A = r * Segs + s;
					const int32 B = r * Segs + ns;
					const int32 C = (r + 1) * Segs + ns;
					const int32 D = (r + 1) * Segs + s;
					EmitTri(InnerGrid[A], InnerGrid[B], InnerGrid[C], -OuterNorm[A], -OuterNorm[B], -OuterNorm[C]);
					EmitTri(InnerGrid[A], InnerGrid[C], InnerGrid[D], -OuterNorm[A], -OuterNorm[C], -OuterNorm[D]);
				}
			}
			// Watertight rim bridges along bottom hem (r=0) and top neckline (r=Rings)
			const FVector3f DownN(0.0f, 0.0f, -1.0f);
			const FVector3f UpN(0.0f, 0.0f, 1.0f);
			for (int32 s = 0; s < Segs; ++s)
			{
				const int32 ns = (s + 1) % Segs;
				// Bottom hem rim
				EmitTri(OuterGrid[s], OuterGrid[ns], InnerGrid[ns], DownN, DownN, DownN);
				EmitTri(OuterGrid[s], InnerGrid[ns], InnerGrid[s], DownN, DownN, DownN);
				// Top neckline rim
				const int32 TopOff = Rings * Segs;
				EmitTri(OuterGrid[TopOff + s], InnerGrid[TopOff + ns], OuterGrid[TopOff + ns], UpN, UpN, UpN);
				EmitTri(OuterGrid[TopOff + s], InnerGrid[TopOff + s], InnerGrid[TopOff + ns], UpN, UpN, UpN);
			}
		}

		Mesh->CommitMeshDescription(0);
		Mesh->Build(true);
		return Mesh;
	};

	const FString TempDir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("ADO_Tests"), TEXT("SilhouetteTrimUnit"));
	IFileManager::Get().MakeDirectory(*TempDir, true);
	ON_SCOPE_EXIT { ADOTestHelpers::CleanTestDir(TempDir); };

	TStrongObjectPtr<UStaticMesh> CleanRefGarment(BuildGarmentMesh(TEXT("ADO_Sil_CleanDoubleWall"), true, 0.0f, 0.0f, 1.0f, false, 0.0f));

	// Case 1: Clean watertight double-walled A-line garment vs unaltered reference -> PASS
	{
		const FString StripPath = FPaths::Combine(TempDir, TEXT("sil_clean.png"));
		const FADOSilhouetteAndTrimReport Rep = Sub->AuditSilhouetteAndTrimFidelity(
			CleanRefGarment.Get(), CleanRefGarment.Get(), 0, 18.0f, 8.0f, 3, 0.25f, 35.0f, StripPath, 256);
		TestTrue(FString::Printf(TEXT("Case 1 (Clean watertight double-wall garment): passes (%s)"), *Rep.SummaryLog), Rep.bPassed);
		TestEqual(TEXT("Case 1: FailureCode == NONE"), Rep.FailureCode, FString(TEXT("NONE")));
		TestTrue(TEXT("Case 1: bIsDoubleWalledMesh == true"), Rep.bIsDoubleWalledMesh);
		TestTrue(TEXT("Case 1: bDetectedNecklineLoop == true"), Rep.bDetectedNecklineLoop);
		TestTrue(TEXT("Case 1: bDetectedHemLoop == true"), Rep.bDetectedHemLoop);
		TestEqual(TEXT("Case 1: DetectedRimLoopCount == 2"), Rep.DetectedRimLoopCount, 2);
		TestTrue(TEXT("Case 1: NecklineWidthDriftRatio < 0.05"), Rep.NecklineWidthDriftRatio < 0.05f);
		TestTrue(TEXT("Case 1: 4-panel strip PNG written (> 2 KB)"), IFileManager::Get().FileSize(*StripPath) > 2048);

		bool bFoundWatertightFoldRim = false;
		for (const FADOTrimRimLoopSummary& L : Rep.RimLoops)
		{
			if (L.RimKind == TEXT("WatertightFoldRim")) bFoundWatertightFoldRim = true;
		}
		TestTrue(TEXT("Case 1: RimLoops classified as WatertightFoldRim"), bFoundWatertightFoldRim);

		TSharedPtr<FJsonObject> ParsedJson;
		const TSharedRef<TJsonReader<>> JsonReader = TJsonReaderFactory<>::Create(Rep.SummaryJson);
		TestTrue(TEXT("Case 1: SummaryJson parses cleanly"), FJsonSerializer::Deserialize(JsonReader, ParsedJson) && ParsedJson.IsValid());
		if (ParsedJson.IsValid())
		{
			TestTrue(TEXT("Case 1: SummaryJson passed == true"), ParsedJson->GetBoolField(TEXT("passed")));
			TestEqual(TEXT("Case 1: SummaryJson detectedRimLoopCount == 2"),
				static_cast<int32>(ParsedJson->GetNumberField(TEXT("detectedRimLoopCount"))), 2);
		}
	}

	// Case 2: Abrupt horizontal hip shelf (+3.5 cm) -> SILHOUETTE_SLOPE_REVERSAL_SHELF
	{
		TStrongObjectPtr<UStaticMesh> ShelfGarment(BuildGarmentMesh(TEXT("ADO_Sil_HipShelf"), false, 3.5f, 0.0f, 1.0f, false, 0.0f));
		const FADOSilhouetteAndTrimReport Rep = Sub->AuditSilhouetteAndTrimFidelity(ShelfGarment.Get());
		TestFalse(FString::Printf(TEXT("Case 2 (+3.5 cm hip shelf): fails (%s)"), *Rep.SummaryLog), Rep.bPassed);
		TestTrue(TEXT("Case 2: FailureCodes contains SILHOUETTE_SLOPE_REVERSAL_SHELF"), Rep.FailureCodes.Contains(TEXT("SILHOUETTE_SLOPE_REVERSAL_SHELF")));
		TestTrue(FString::Printf(TEXT("Case 2: WorstShelfStepMm >= 25 mm (actual %.1f)"), Rep.WorstShelfStepMm), Rep.WorstShelfStepMm >= 25.0f);
		TestTrue(TEXT("Case 2: ShelfDefectCount >= 1"), Rep.ShelfDefectCount >= 1);
	}

	// Case 3: High-frequency vertical skirt ripple oscillation (±1.6 cm, 4.5 cycles) -> SILHOUETTE_LIMB_RIPPLE_OSCILLATION
	{
		TStrongObjectPtr<UStaticMesh> RippleGarment(BuildGarmentMesh(TEXT("ADO_Sil_SkirtRipple"), false, 0.0f, 1.6f, 1.0f, false, 0.0f));
		const FADOSilhouetteAndTrimReport Rep = Sub->AuditSilhouetteAndTrimFidelity(RippleGarment.Get());
		TestFalse(FString::Printf(TEXT("Case 3 (vertical skirt ripple): fails (%s)"), *Rep.SummaryLog), Rep.bPassed);
		TestTrue(TEXT("Case 3: FailureCodes contains SILHOUETTE_LIMB_RIPPLE_OSCILLATION"), Rep.FailureCodes.Contains(TEXT("SILHOUETTE_LIMB_RIPPLE_OSCILLATION")));
		TestTrue(FString::Printf(TEXT("Case 3: WorstRippleAlternationCount >= 3 (actual %d)"), Rep.WorstRippleAlternationCount), Rep.WorstRippleAlternationCount >= 3);
		TestTrue(FString::Printf(TEXT("Case 3: WorstRippleAmplitudeMm >= 10 mm (actual %.1f)"), Rep.WorstRippleAmplitudeMm), Rep.WorstRippleAmplitudeMm >= 10.0f);
	}

	// Case 4: Pinched V-neck width drift (0.45x) + anterior bowtie crossover vs unaltered reference -> TRIM_OPENING_WIDTH_DRIFT_OR_CROSSOVER
	{
		TStrongObjectPtr<UStaticMesh> BowtieGarment(BuildGarmentMesh(TEXT("ADO_Sil_BowtieVNeck"), true, 0.0f, 0.0f, 0.45f, true, 0.0f));
		const FADOSilhouetteAndTrimReport Rep = Sub->AuditSilhouetteAndTrimFidelity(BowtieGarment.Get(), CleanRefGarment.Get());
		TestFalse(FString::Printf(TEXT("Case 4 (pinched V-neck + bowtie crossover): fails (%s)"), *Rep.SummaryLog), Rep.bPassed);
		TestTrue(TEXT("Case 4: FailureCodes contains TRIM_OPENING_WIDTH_DRIFT_OR_CROSSOVER"), Rep.FailureCodes.Contains(TEXT("TRIM_OPENING_WIDTH_DRIFT_OR_CROSSOVER")));
		TestTrue(FString::Printf(TEXT("Case 4: NecklineWidthDriftRatio >= 0.40 (actual %.2f)"), Rep.NecklineWidthDriftRatio), Rep.NecklineWidthDriftRatio >= 0.40f);
		TestTrue(FString::Printf(TEXT("Case 4: NecklineCrossoverCount >= 1 (actual %d)"), Rep.NecklineCrossoverCount), Rep.NecklineCrossoverCount >= 1);
	}

	// Case 5: Localized hem snag arch (+6.5 cm pull-up) -> HEM_LEVELNESS_OR_SNAG_ARCH
	{
		TStrongObjectPtr<UStaticMesh> SnagGarment(BuildGarmentMesh(TEXT("ADO_Sil_HemSnag"), true, 0.0f, 0.0f, 1.0f, false, 6.5f));
		const FADOSilhouetteAndTrimReport Rep = Sub->AuditSilhouetteAndTrimFidelity(SnagGarment.Get());
		TestFalse(FString::Printf(TEXT("Case 5 (+6.5 cm localized hem snag arch): fails (%s)"), *Rep.SummaryLog), Rep.bPassed);
		TestTrue(TEXT("Case 5: FailureCodes contains HEM_LEVELNESS_OR_SNAG_ARCH"), Rep.FailureCodes.Contains(TEXT("HEM_LEVELNESS_OR_SNAG_ARCH")));
		TestTrue(FString::Printf(TEXT("Case 5: HemLocalizedSnagArchMm >= 45 mm (actual %.1f)"), Rep.HemLocalizedSnagArchMm), Rep.HemLocalizedSnagArchMm >= 45.0f);
	}

	// Case 6: Fail-closed nullptr, CDO, and unreadable reference mesh -> SILHOUETTE_INVALID_TARGET / SILHOUETTE_UNREADABLE_REFERENCE
	{
		const FADOSilhouetteAndTrimReport NullRep = Sub->AuditSilhouetteAndTrimFidelity(nullptr);
		TestFalse(TEXT("Case 6a (nullptr): fails closed"), NullRep.bPassed);
		TestEqual(TEXT("Case 6a: SILHOUETTE_INVALID_TARGET"), NullRep.FailureCode, FString(TEXT("SILHOUETTE_INVALID_TARGET")));

		const FADOSilhouetteAndTrimReport CdoRep = Sub->AuditSilhouetteAndTrimFidelity(UStaticMesh::StaticClass()->GetDefaultObject());
		TestFalse(TEXT("Case 6b (CDO): fails closed"), CdoRep.bPassed);
		TestEqual(TEXT("Case 6b: SILHOUETTE_INVALID_TARGET"), CdoRep.FailureCode, FString(TEXT("SILHOUETTE_INVALID_TARGET")));

		const FADOSilhouetteAndTrimReport BadRefCdoRep = Sub->AuditSilhouetteAndTrimFidelity(
			CleanRefGarment.Get(), UStaticMesh::StaticClass()->GetDefaultObject());
		TestFalse(TEXT("Case 6c (CDO reference): fails closed"), BadRefCdoRep.bPassed);
		TestEqual(TEXT("Case 6c: SILHOUETTE_UNREADABLE_REFERENCE"), BadRefCdoRep.FailureCode, FString(TEXT("SILHOUETTE_UNREADABLE_REFERENCE")));

		TStrongObjectPtr<UStaticMesh> EmptyRef(NewObject<UStaticMesh>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), TEXT("ADO_Sil_EmptyRef")),
			RF_Transient));
		const FADOSilhouetteAndTrimReport EmptyRefRep = Sub->AuditSilhouetteAndTrimFidelity(CleanRefGarment.Get(), EmptyRef.Get());
		TestFalse(TEXT("Case 6d (empty unreadable reference): fails closed"), EmptyRefRep.bPassed);
		TestEqual(TEXT("Case 6d: SILHOUETTE_UNREADABLE_REFERENCE"), EmptyRefRep.FailureCode, FString(TEXT("SILHOUETTE_UNREADABLE_REFERENCE")));
	}

	// Case 7: Component audit honors requested ActiveLOD (LOD0 clean vs LOD1 shelf defect on UStaticMeshComponent)
	{
		TStrongObjectPtr<UStaticMesh> TwoLodMesh(NewObject<UStaticMesh>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), TEXT("ADO_Sil_TwoLod")),
			RF_Transient));
		TwoLodMesh->GetStaticMaterials().Add(FStaticMaterial(UMaterial::GetDefaultMaterial(MD_Surface), TEXT("Cloth")));
		TwoLodMesh->SetNumSourceModels(2);
		for (int32 LodIdx = 0; LodIdx < 2; ++LodIdx)
		{
			FStaticMeshSourceModel& DstSrc = TwoLodMesh->GetSourceModel(LodIdx);
			DstSrc.BuildSettings.bRecomputeNormals = false;
			DstSrc.BuildSettings.bRecomputeTangents = false;
			DstSrc.ReductionSettings.BaseLODModel = LodIdx;
			DstSrc.ReductionSettings.PercentTriangles = 1.0f;
			TStrongObjectPtr<UStaticMesh> SrcMesh(BuildGarmentMesh(
				FString::Printf(TEXT("ADO_Sil_LodSrc%d"), LodIdx),
				false,
				(LodIdx == 1) ? 3.5f : 0.0f,
				0.0f, 1.0f, false, 0.0f));
			if (const FMeshDescription* SrcMD = SrcMesh->GetMeshDescription(0))
			{
				FMeshDescription* DstMD = TwoLodMesh->CreateMeshDescription(LodIdx);
				*DstMD = *SrcMD;
				TwoLodMesh->CommitMeshDescription(LodIdx);
			}
		}
		TwoLodMesh->Build(true);

		TStrongObjectPtr<UStaticMeshComponent> LodComp(NewObject<UStaticMeshComponent>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UStaticMeshComponent::StaticClass(), TEXT("ADO_Sil_LodComp")),
			RF_Transient));
		LodComp->SetStaticMesh(TwoLodMesh.Get());

		const FADOSilhouetteAndTrimReport Lod0Rep = Sub->AuditSilhouetteAndTrimFidelity(LodComp.Get(), nullptr, 0);
		TestTrue(FString::Printf(TEXT("Case 7a (UStaticMeshComponent ActiveLOD=0 clean): passes (%s)"), *Lod0Rep.SummaryLog), Lod0Rep.bPassed);
		TestEqual(TEXT("Case 7a: EvaluatedLod == 0"), Lod0Rep.EvaluatedLod, 0);

		const FADOSilhouetteAndTrimReport Lod1Rep = Sub->AuditSilhouetteAndTrimFidelity(LodComp.Get(), nullptr, 1);
		TestFalse(FString::Printf(TEXT("Case 7b (UStaticMeshComponent ActiveLOD=1 shelf): fails (%s)"), *Lod1Rep.SummaryLog), Lod1Rep.bPassed);
		TestEqual(TEXT("Case 7b: EvaluatedLod == 1"), Lod1Rep.EvaluatedLod, 1);
		TestTrue(TEXT("Case 7b: LOD1 detects SILHOUETTE_SLOPE_REVERSAL_SHELF"), Lod1Rep.FailureCodes.Contains(TEXT("SILHOUETTE_SLOPE_REVERSAL_SHELF")));

		// Case 7c: USplineMeshComponent spline deformation (pinching top EndScale X to 0.35x) is evaluated rather than
		// falling back to undeformed StaticMesh geometry -> detects TRIM_OPENING_WIDTH_DRIFT_OR_CROSSOVER vs CleanRefGarment!
		TStrongObjectPtr<USplineMeshComponent> SplineComp(NewObject<USplineMeshComponent>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), USplineMeshComponent::StaticClass(), TEXT("ADO_Sil_SplineComp")),
			RF_Transient));
		SplineComp->SetStaticMesh(CleanRefGarment.Get());
		const FBox RefBox = CleanRefGarment->GetBoundingBox();
		const double RefH = FMath::Max(RefBox.Max.Z - RefBox.Min.Z, 10.0);
		SplineComp->SetForwardAxis(ESplineMeshAxis::Z, false);
		SplineComp->SetSplineUpDir(FVector(0.0, 1.0, 0.0), false);
		SplineComp->SetStartAndEnd(
			FVector(0.0, 0.0, RefBox.Min.Z), FVector(0.0, 0.0, RefH),
			FVector(0.0, 0.0, RefBox.Max.Z), FVector(0.0, 0.0, RefH), false);
		SplineComp->SetStartScale(FVector2D(1.0, 1.0), false);
		SplineComp->SetEndScale(FVector2D(0.35, 1.0), false);
		const FADOSilhouetteAndTrimReport SplineRep = Sub->AuditSilhouetteAndTrimFidelity(SplineComp.Get(), CleanRefGarment.Get(), 0);
		TestFalse(FString::Printf(TEXT("Case 7c (USplineMeshComponent 0.35x top pinch): fails (%s)"), *SplineRep.SummaryLog), SplineRep.bPassed);
		TestTrue(TEXT("Case 7c: spline-deformed neckline drift triggers TRIM_OPENING_WIDTH_DRIFT_OR_CROSSOVER"),
			SplineRep.FailureCodes.Contains(TEXT("TRIM_OPENING_WIDTH_DRIFT_OR_CROSSOVER")));
		TestTrue(FString::Printf(TEXT("Case 7c: NecklineWidthDriftRatio >= 0.45 (actual %.2f)"), SplineRep.NecklineWidthDriftRatio),
			SplineRep.NecklineWidthDriftRatio >= 0.45f);
	}

	return true;
}
#endif // ADO_WITH_SILHOUETTE_TRIM_OPTICS

#if ADO_WITH_CLOTH_SOLVER_OPTICS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOClothSolverAndSubClothSlipTest,
	"AgentDataOptics.ClothSolver.TethersPinsFoldsAndSuctionAudit",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOClothSolverAndSubClothSlipTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	if (!TestNotNull(TEXT("AgentDataOpticsSubsystem available"), Sub))
	{
		return false;
	}

	// Build a 10-bone humanoid skeleton (+X left, +Y forward, +Z up)
	TStrongObjectPtr<USkeleton> Skel(NewObject<USkeleton>(
		GetTransientPackage(),
		MakeUniqueObjectName(GetTransientPackage(), USkeleton::StaticClass(), TEXT("ADO_CSTest_Skel")),
		RF_Transient));
	{
		FReferenceSkeletonModifier Mod(Skel.Get());
		Mod.Add(FMeshBoneInfo(TEXT("root"), TEXT("root"), INDEX_NONE), FTransform::Identity);                           // 0
		Mod.Add(FMeshBoneInfo(TEXT("pelvis"), TEXT("pelvis"), 0), FTransform(FVector(0.0, 0.0, 95.0)));                // 1 -> (0,0,95)
		Mod.Add(FMeshBoneInfo(TEXT("spine_03"), TEXT("spine_03"), 1), FTransform(FVector(0.0, 0.0, 27.0)));            // 2 -> (0,0,122)
		Mod.Add(FMeshBoneInfo(TEXT("neck_01"), TEXT("neck_01"), 2), FTransform(FVector(0.0, 0.0, 22.0)));              // 3 -> (0,0,144)
		Mod.Add(FMeshBoneInfo(TEXT("clavicle_l"), TEXT("clavicle_l"), 2), FTransform(FVector(12.0, 0.0, 14.0)));       // 4 -> (12,0,136)
		Mod.Add(FMeshBoneInfo(TEXT("upperarm_l"), TEXT("upperarm_l"), 4), FTransform(FVector(8.0, 0.0, -4.0)));        // 5 -> (20,0,132)
		Mod.Add(FMeshBoneInfo(TEXT("lowerarm_l"), TEXT("lowerarm_l"), 5), FTransform(FVector(2.0, 0.0, -24.0)));       // 6 -> (22,0,108)
		Mod.Add(FMeshBoneInfo(TEXT("thigh_l"), TEXT("thigh_l"), 1), FTransform(FVector(10.0, 0.0, -3.0)));             // 7 -> (10,0,92)
		Mod.Add(FMeshBoneInfo(TEXT("calf_l"), TEXT("calf_l"), 7), FTransform(FVector(0.0, 0.0, -40.0)));               // 8 -> (10,0,52)
		Mod.Add(FMeshBoneInfo(TEXT("thigh_r"), TEXT("thigh_r"), 1), FTransform(FVector(-10.0, 0.0, -3.0)));            // 9 -> (-10,0,92)
		Mod.Add(FMeshBoneInfo(TEXT("calf_r"), TEXT("calf_r"), 9), FTransform(FVector(0.0, 0.0, -40.0)));               // 10 -> (-10,0,52)
	}

	auto BuildSkelMeshWithCloth = [&](
		const FString& Name,
		bool bAttachClothingAsset,
		bool bTetherToLowerArm,
		bool bDoubleWallPinDesync,
		bool bZeroSlackAnimDrive,
		bool bFoldHemBack170Deg,
		float InterThighSuctionCm) -> USkeletalMesh*
	{
		USkeletalMesh* Mesh = NewObject<USkeletalMesh>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), USkeletalMesh::StaticClass(), FName(*Name)),
			RF_Transient);
		Mesh->SetSkeleton(Skel.Get());
		Mesh->GetRefSkeleton() = Skel->GetReferenceSkeleton();
		Mesh->CalculateInvRefMatrices();
		Mesh->GetMaterials().Add(FSkeletalMaterial(UMaterial::GetDefaultMaterial(MD_Surface), true, false, TEXT("ClothMat"), TEXT("ClothMat")));
		Mesh->AddLODInfo();
		if (FSkeletalMeshModel* ImpModel = Mesh->GetImportedModel(); ImpModel && ImpModel->LODModels.Num() == 0)
		{
			ImpModel->LODModels.Add(new FSkeletalMeshLODModel());
		}

		// Minimal render geometry so USkeletalMesh builds cleanly
		{
			FMeshDescription MD;
			FSkeletalMeshAttributes Attrs(MD);
			Attrs.Register();
			const FReferenceSkeleton& Ref = Mesh->GetRefSkeleton();
			auto BNames = Attrs.GetBoneNames();
			auto BParents = Attrs.GetBoneParentIndices();
			auto BPoses = Attrs.GetBonePoses();
			for (int32 b = 0; b < Ref.GetRawBoneNum(); ++b)
			{
				const FBoneID BID = Attrs.CreateBone();
				BNames[BID] = Ref.GetBoneName(b);
				BParents[BID] = Ref.GetRawParentIndex(b);
				BPoses[BID] = Ref.GetRawRefBonePose()[b];
			}
			const FPolygonGroupID PG = MD.CreatePolygonGroup();
			Attrs.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("ClothMat");
			auto VPos = MD.GetVertexPositions();
			auto VSW = Attrs.GetVertexSkinWeights();
			auto INorm = MD.VertexInstanceAttributes().GetAttributesRef<FVector3f>(MeshAttribute::VertexInstance::Normal);
			auto IUV = Attrs.GetVertexInstanceUVs();
			IUV.SetNumChannels(1);
			const UE::AnimationCore::FBoneWeights PelvisW = UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(1, 1.0f) });
			const FVertexID V0 = MD.CreateVertex(), V1 = MD.CreateVertex(), V2 = MD.CreateVertex();
			VPos[V0] = FVector3f(-10.0f, 12.0f, 60.0f); VSW.Set(V0, PelvisW);
			VPos[V1] = FVector3f( 10.0f, 12.0f, 60.0f); VSW.Set(V1, PelvisW);
			VPos[V2] = FVector3f(  0.0f, 12.0f, 120.0f); VSW.Set(V2, PelvisW);
			auto MkI = [&](FVertexID V)
			{
				const FVertexInstanceID I = MD.CreateVertexInstance(V);
				INorm[I] = FVector3f(0.0f, 1.0f, 0.0f);
				IUV.Set(I, 0, FVector2f(0.5f, 0.5f));
				return I;
			};
			MD.CreateTriangle(PG, { MkI(V0), MkI(V1), MkI(V2) });
			Mesh->CreateMeshDescription(0, MoveTemp(MD));
			Mesh->CommitMeshDescription(0);
			Mesh->Build();
			FAssetCompilingManager::Get().FinishAllCompilation();
		}

		if (!bAttachClothingAsset)
		{
			return Mesh;
		}

		UClothingAssetCommon* Cloth = NewObject<UClothingAssetCommon>(
			Mesh,
			MakeUniqueObjectName(Mesh, UClothingAssetCommon::StaticClass(), FName(*(Name + TEXT("_Cloth")))),
			RF_Transient);
		// UsedBoneNames indices: 0=clavicle_l, 1=spine_03, 2=pelvis, 3=lowerarm_l
		Cloth->UsedBoneNames = { FName(TEXT("clavicle_l")), FName(TEXT("spine_03")), FName(TEXT("pelvis")), FName(TEXT("lowerarm_l")) };
		Cloth->UsedBoneIndices = { 4, 2, 1, 6 };

		FClothLODDataCommon& LodData = Cloth->LodData.AddDefaulted_GetRef();
		FClothPhysicalMeshData& Phys = LodData.PhysicalMeshData;

		constexpr int32 Rings = 16;
		constexpr int32 Segs = 24;
		constexpr float ZBot = 52.0f;
		constexpr float ZTop = 132.0f;
		const int32 OuterVertCount = (Rings + 1) * Segs;

		auto MakeVertBone = [](uint16 UsedBoneIdx) -> FClothVertBoneData
		{
			FClothVertBoneData BD;
			BD.NumInfluences = 1;
			BD.BoneIndices[0] = UsedBoneIdx;
			BD.BoneWeights[0] = 1.0f;
			return BD;
		};

		// Populate outer tunic/skirt shell vertices (Z = 52..132 cm, elliptical cross-section enveloping both thighs at X=±10)
		TArray<float> MaxDistVals;
		TArray<float> AnimDriveVals;
		for (int32 r = 0; r <= Rings; ++r)
		{
			const float T = static_cast<float>(r) / static_cast<float>(Rings);
			const float Z = FMath::Lerp(ZBot, ZTop, T);
			const float Rx = FMath::Lerp(19.0f, 15.0f, T);
			const float Ry = FMath::Lerp(13.0f, 11.0f, T);
			const bool bIsShoulderRing = (r == Rings);
			const uint16 UsedBoneIdx = bIsShoulderRing ? 0 : ((Z >= 100.0f) ? 1 : 2);

			for (int32 s = 0; s < Segs; ++s)
			{
				const float Ang = (2.0f * PI * static_cast<float>(s)) / static_cast<float>(Segs);
				const float CosA = FMath::Cos(Ang);
				const float SinA = FMath::Sin(Ang);
				float X = Rx * CosA;
				float Y = Ry * SinA;
				float VZ = Z;

				// Optional inter-thigh anterior vacuum concavity in thigh corridor (X in [-7..+7], Y > 0, Z in [58..86])
				if (InterThighSuctionCm > 0.0f && Y > 0.0f && Z >= 58.0f && Z <= 86.0f && FMath::Abs(X) <= 7.5f)
				{
					const float XFalloff = FMath::Cos((FMath::Abs(X) / 7.5f) * 0.5f * PI);
					Y -= InterThighSuctionCm * XFalloff;
				}

				// Optional sharp 170-deg rolled-hem back-fold on bottom ring r==0 (fold ring 0 UP behind ring 1)
				if (bFoldHemBack170Deg && r == 0)
				{
					VZ = FMath::Lerp(ZBot, ZTop, 2.0f / static_cast<float>(Rings));
					X *= 0.99f;
					Y *= 0.99f;
				}

				Phys.Vertices.Add(FVector3f(X, Y, VZ));
				Phys.Normals.Add(FVector3f(CosA, SinA, 0.0f).GetSafeNormal());
				Phys.BoneData.Add(MakeVertBone(UsedBoneIdx));
				MaxDistVals.Add(bIsShoulderRing ? 0.0f : 18.0f);
				AnimDriveVals.Add((bZeroSlackAnimDrive && !bIsShoulderRing) ? 0.95f : 0.0f);
			}
		}

		// Outer shell triangles
		for (int32 r = 0; r < Rings; ++r)
		{
			for (int32 s = 0; s < Segs; ++s)
			{
				const int32 ns = (s + 1) % Segs;
				const uint32 A = static_cast<uint32>(r * Segs + s);
				const uint32 B = static_cast<uint32>(r * Segs + ns);
				const uint32 C = static_cast<uint32>((r + 1) * Segs + ns);
				const uint32 D = static_cast<uint32>((r + 1) * Segs + s);
				Phys.Indices.Add(A); Phys.Indices.Add(C); Phys.Indices.Add(B);
				Phys.Indices.Add(A); Phys.Indices.Add(D); Phys.Indices.Add(C);
			}
		}

		// Reproduce the real Run-79 UE 5.9 Chaos Cloth Dijkstra bug: pin a mid-torso/underarm sleeve ring
		// (r == 7, Z ~= 87 cm) as kinematic (MaxDistance = 0.0) weighted to lowerarm_l so UE 5.9's own
		// PhysMesh.CalculateTethers() (triggered inside Mesh->AddClothingAsset -> PostUpdateAllAssets)
		// genuinely anchors the waist/skirt dynamic particles to lowerarm_l instead of clavicle_l!
		if (bTetherToLowerArm)
		{
			const int32 SleeveRing = 7;
			for (int32 s = 0; s < Segs; ++s)
			{
				const int32 VIdx = SleeveRing * Segs + s;
				Phys.BoneData[VIdx] = MakeVertBone(3); // lowerarm_l
				MaxDistVals[VIdx] = 0.0f;              // kinematic pin closer geodesically to skirt than shoulders!
			}
		}

		// Optional paired 2.5 mm inner lining with kinematic MaxDistance=0 while outer shell is dynamic MaxDistance=18
		if (bDoubleWallPinDesync)
		{
			const int32 InnerBase = Phys.Vertices.Num();
			Phys.Vertices.Reserve(Phys.Vertices.Num() + OuterVertCount);
			Phys.Normals.Reserve(Phys.Normals.Num() + OuterVertCount);
			Phys.BoneData.Reserve(Phys.BoneData.Num() + OuterVertCount);
			for (int32 v = 0; v < OuterVertCount; ++v)
			{
				const FVector3f P = Phys.Vertices[v];
				const FVector3f N = Phys.Normals[v];
				const FClothVertBoneData CopyBD = Phys.BoneData[v];
				Phys.Vertices.Add(P - N * 0.25f);
				Phys.Normals.Add(-N);
				Phys.BoneData.Add(CopyBD);
				MaxDistVals.Add(0.0f); // Desync: inner wall pinned kinematic while outer wall is dynamic!
				AnimDriveVals.Add(0.0f);
			}
			for (int32 r = 0; r < Rings; ++r)
			{
				for (int32 s = 0; s < Segs; ++s)
				{
					const int32 ns = (s + 1) % Segs;
					const uint32 A = static_cast<uint32>(InnerBase + r * Segs + s);
					const uint32 B = static_cast<uint32>(InnerBase + r * Segs + ns);
					const uint32 C = static_cast<uint32>(InnerBase + (r + 1) * Segs + ns);
					const uint32 D = static_cast<uint32>(InnerBase + (r + 1) * Segs + s);
					Phys.Indices.Add(A); Phys.Indices.Add(B); Phys.Indices.Add(C);
					Phys.Indices.Add(A); Phys.Indices.Add(C); Phys.Indices.Add(D);
				}
			}
		}

		// Populate WeightMaps
		FPointWeightMap& MaxDistMap = Phys.AddWeightMap(EWeightMapTargetCommon::MaxDistance);
		MaxDistMap.Values = MoveTemp(MaxDistVals);
		if (bZeroSlackAnimDrive)
		{
			FPointWeightMap& AnimDriveMap = Phys.AddWeightMap(EWeightMapTargetCommon::AnimDriveStiffness);
			AnimDriveMap.Values = MoveTemp(AnimDriveVals);
		}

		// Populate GeodesicTethers (and note Mesh->AddClothingAsset -> PostUpdateAllAssets recalculates tethers via UE 5.9 Dijkstra)
		TArray<TTuple<int32, int32, float>>& TetherBatch = Phys.GeodesicTethers.Tethers.AddDefaulted_GetRef();
		for (int32 r = 0; r < Rings; ++r)
		{
			if (bTetherToLowerArm && r == 7) continue;
			for (int32 s = 0; s < Segs; ++s)
			{
				const int32 DynIdx = r * Segs + s;
				const int32 AnchorIdx = (bTetherToLowerArm && r < 11) ? (7 * Segs + s) : (Rings * Segs + s);
				const float RefLen = FVector3f::Dist(Phys.Vertices[AnchorIdx], Phys.Vertices[DynIdx]);
				TetherBatch.Emplace(AnchorIdx, DynIdx, RefLen);
			}
		}

		Mesh->AddClothingAsset(Cloth);
		return Mesh;
	};

	const FString TempDir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("ADO_Tests"), TEXT("ClothSolverUnit"));
	IFileManager::Get().MakeDirectory(*TempDir, true);
	ON_SCOPE_EXIT { ADOTestHelpers::CleanTestDir(TempDir); };

	// Case 1: Clean shoulder-anchored cloth -> PASS + 4-panel strip PNG
	{
		TStrongObjectPtr<USkeletalMesh> CleanMesh(BuildSkelMeshWithCloth(TEXT("ADO_CS_Clean"), true, false, false, false, false, 0.0f));
		const FString StripPath = FPaths::Combine(TempDir, TEXT("cs_clean.png"));
		const FADOClothSolverOpticsReport Rep = Sub->AuditClothSolverAndSubClothSlip(
			CleanMesh.Get(), nullptr, nullptr, 0, 0.05f, 0.05f, 0.90f, 135.0f, 0.10f, 28.0f, StripPath, 256);
		TestTrue(FString::Printf(TEXT("Case 1 (Clean shoulder-anchored cloth): passes (%s)"), *Rep.SummaryLog), Rep.bPassed);
		TestEqual(TEXT("Case 1: FailureCode == NONE"), Rep.FailureCode, FString(TEXT("NONE")));
		TestEqual(TEXT("Case 1: AuditedClothingAssetCount == 1"), Rep.AuditedClothingAssetCount, 1);
		TestTrue(TEXT("Case 1: AuditedTorsoSkirtTetherCount >= 100"), Rep.AuditedTorsoSkirtTetherCount >= 100);
		TestEqual(TEXT("Case 1: LimbAnchoredTetherCount == 0"), Rep.LimbAnchoredTetherCount, 0);
		TestTrue(TEXT("Case 1: bMeasuredInterThighSuction == true"), Rep.bMeasuredInterThighSuction);
		TestTrue(TEXT("Case 1: 4-panel strip PNG written (> 2 KB)"), IFileManager::Get().FileSize(*StripPath) > 2048);

		TSharedPtr<FJsonObject> ParsedJson;
		const TSharedRef<TJsonReader<>> JsonReader = TJsonReaderFactory<>::Create(Rep.SummaryJson);
		TestTrue(TEXT("Case 1: SummaryJson parses cleanly"), FJsonSerializer::Deserialize(JsonReader, ParsedJson) && ParsedJson.IsValid());
		if (ParsedJson.IsValid())
		{
			TestTrue(TEXT("Case 1: SummaryJson passed == true"), ParsedJson->GetBoolField(TEXT("passed")));
			TestEqual(TEXT("Case 1: SummaryJson auditedClothingAssetCount == 1"),
				static_cast<int32>(ParsedJson->GetNumberField(TEXT("auditedClothingAssetCount"))), 1);
		}
	}

	// Case 2: Torso/skirt dynamic particles tethered to lowerarm_l via UE 5.9 Geodesic Dijkstra -> CLOTH_TETHER_ANCHORED_TO_LIMB
	{
		TStrongObjectPtr<USkeletalMesh> BadTetherMesh(BuildSkelMeshWithCloth(TEXT("ADO_CS_LimbTether"), true, true, false, false, false, 0.0f));
		const FADOClothSolverOpticsReport Rep = Sub->AuditClothSolverAndSubClothSlip(BadTetherMesh.Get());
		TestFalse(FString::Printf(TEXT("Case 2 (lowerarm_l limb tether): fails (%s)"), *Rep.SummaryLog), Rep.bPassed);
		TestTrue(TEXT("Case 2: FailureCodes contains CLOTH_TETHER_ANCHORED_TO_LIMB"), Rep.FailureCodes.Contains(TEXT("CLOTH_TETHER_ANCHORED_TO_LIMB")));
		TestTrue(FString::Printf(TEXT("Case 2: LimbAnchoredTetherRatio >= 0.50 (actual %.2f)"), Rep.LimbAnchoredTetherRatio), Rep.LimbAnchoredTetherRatio >= 0.50f);
		TestEqual(TEXT("Case 2: WorstLimbAnchorBoneName == lowerarm_l"), Rep.WorstLimbAnchorBoneName, FString(TEXT("lowerarm_l")));
	}

	// Case 3: Double-wall kinematic/dynamic pin desync -> CLOTH_DOUBLE_WALL_PIN_DESYNC
	{
		TStrongObjectPtr<USkeletalMesh> DesyncMesh(BuildSkelMeshWithCloth(TEXT("ADO_CS_PinDesync"), true, false, true, false, false, 0.0f));
		const FADOClothSolverOpticsReport Rep = Sub->AuditClothSolverAndSubClothSlip(DesyncMesh.Get());
		TestFalse(FString::Printf(TEXT("Case 3 (double-wall pin desync): fails (%s)"), *Rep.SummaryLog), Rep.bPassed);
		TestTrue(TEXT("Case 3: FailureCodes contains CLOTH_DOUBLE_WALL_PIN_DESYNC"), Rep.FailureCodes.Contains(TEXT("CLOTH_DOUBLE_WALL_PIN_DESYNC")));
		TestTrue(TEXT("Case 3: PairedDoubleWallVertCount >= 100"), Rep.PairedDoubleWallVertCount >= 100);
		TestTrue(FString::Printf(TEXT("Case 3: DoubleWallPinDesyncRatio >= 0.80 (actual %.2f)"), Rep.DoubleWallPinDesyncRatio), Rep.DoubleWallPinDesyncRatio >= 0.80f);
	}

	// Case 4: Zero-slack over dynamic tissue (AnimDriveStiffness=0.95) -> CLOTH_ZERO_SLACK_OVER_DYNAMIC_TISSUE
	{
		TStrongObjectPtr<USkeletalMesh> ZeroSlackMesh(BuildSkelMeshWithCloth(TEXT("ADO_CS_ZeroSlack"), true, false, false, true, false, 0.0f));
		const FADOClothSolverOpticsReport Rep = Sub->AuditClothSolverAndSubClothSlip(ZeroSlackMesh.Get());
		TestFalse(FString::Printf(TEXT("Case 4 (zero-slack AnimDriveStiffness=0.95): fails (%s)"), *Rep.SummaryLog), Rep.bPassed);
		TestTrue(TEXT("Case 4: FailureCodes contains CLOTH_ZERO_SLACK_OVER_DYNAMIC_TISSUE"), Rep.FailureCodes.Contains(TEXT("CLOTH_ZERO_SLACK_OVER_DYNAMIC_TISSUE")));
		TestTrue(TEXT("Case 4: ZeroSlackDynamicTissueVertCount >= 100"), Rep.ZeroSlackDynamicTissueVertCount >= 100);
	}

	// Case 5: Rolled-hem 170-deg self-fold back onto itself -> CLOTH_SELF_FOLD_GASH_OR_HEM_CURL
	{
		TStrongObjectPtr<USkeletalMesh> FoldMesh(BuildSkelMeshWithCloth(TEXT("ADO_CS_SelfFold"), true, false, false, false, true, 0.0f));
		const FADOClothSolverOpticsReport Rep = Sub->AuditClothSolverAndSubClothSlip(FoldMesh.Get());
		TestFalse(FString::Printf(TEXT("Case 5 (170-deg rolled hem fold): fails (%s)"), *Rep.SummaryLog), Rep.bPassed);
		TestTrue(TEXT("Case 5: FailureCodes contains CLOTH_SELF_FOLD_GASH_OR_HEM_CURL"), Rep.FailureCodes.Contains(TEXT("CLOTH_SELF_FOLD_GASH_OR_HEM_CURL")));
		TestTrue(FString::Printf(TEXT("Case 5: WorstSelfFoldCreaseDeg >= 150 deg (actual %.1f)"), Rep.WorstSelfFoldCreaseDeg), Rep.WorstSelfFoldCreaseDeg >= 150.0f);
		TestTrue(TEXT("Case 5: SelfFoldGashEdgeCount >= 4"), Rep.SelfFoldGashEdgeCount >= 4);
	}

	// Case 6: Stride-coplanar inter-thigh suction (6a narrow stance FAILS; 6b wide stride scales allowance cleanly & PASSES)
	{
		TStrongObjectPtr<USkeletalMesh> SuctionMesh(BuildSkelMeshWithCloth(TEXT("ADO_CS_SuctionNarrow"), true, false, false, false, false, 6.2f));
		const FADOClothSolverOpticsReport NarrowRep = Sub->AuditClothSolverAndSubClothSlip(SuctionMesh.Get());
		TestFalse(FString::Printf(TEXT("Case 6a (62 mm narrow-stance inter-thigh suction): fails (%s)"), *NarrowRep.SummaryLog), NarrowRep.bPassed);
		TestTrue(TEXT("Case 6a: FailureCodes contains CLOTH_STRIDE_INTER_THIGH_SUCTION"), NarrowRep.FailureCodes.Contains(TEXT("CLOTH_STRIDE_INTER_THIGH_SUCTION")));
		TestTrue(FString::Printf(TEXT("Case 6a: WorstInterThighSuctionMm >= 40 mm (actual %.1f)"), NarrowRep.WorstInterThighSuctionMm), NarrowRep.WorstInterThighSuctionMm >= 40.0f);

		// Build wide-stride UAnimSequence pitching thigh_l +45 deg and thigh_r -45 deg around X at t=0.5s
		TStrongObjectPtr<UAnimSequence> WideStrideAnim(NewObject<UAnimSequence>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UAnimSequence::StaticClass(), TEXT("ADO_CS_WideStrideAnim")),
			RF_Transient));
		WideStrideAnim->SetSkeleton(Skel.Get());
		{
			IAnimationDataController& Ctrl = WideStrideAnim->GetController();
			Ctrl.OpenBracket(FText::FromString(TEXT("BuildWideStrideAnim")));
			Ctrl.InitializeModel();
			Ctrl.SetFrameRate(FFrameRate(10, 1));
			Ctrl.SetNumberOfFrames(FFrameNumber(10));
			const FReferenceSkeleton& Ref = Skel->GetReferenceSkeleton();
			auto AddTrack = [&](const FName& BoneName, const FQuat& PeakRot)
			{
				const int32 BIdx = Ref.FindBoneIndex(BoneName);
				const FTransform RefT = Ref.GetRefBonePose()[BIdx];
				Ctrl.AddBoneCurve(BoneName);
				TArray<FVector3f> PosKeys;
				TArray<FQuat4f> RotKeys;
				TArray<FVector3f> ScaleKeys;
				for (int32 f = 0; f <= 10; ++f)
				{
					const float S = FMath::Sin(PI * static_cast<float>(f) / 10.0f);
					PosKeys.Add(FVector3f(RefT.GetLocation()));
					RotKeys.Add(FQuat4f(FQuat::Slerp(RefT.GetRotation(), PeakRot * RefT.GetRotation(), S)));
					ScaleKeys.Add(FVector3f::OneVector);
				}
				Ctrl.SetBoneTrackKeys(BoneName, PosKeys, RotKeys, ScaleKeys);
			};
			AddTrack(TEXT("thigh_l"), FQuat(FVector::XAxisVector, FMath::DegreesToRadians(45.0)));
			AddTrack(TEXT("thigh_r"), FQuat(FVector::XAxisVector, FMath::DegreesToRadians(-45.0)));
			Ctrl.NotifyPopulated();
			Ctrl.CloseBracket();
		}

		TStrongObjectPtr<USkeletalMesh> ModerateDipMesh(BuildSkelMeshWithCloth(TEXT("ADO_CS_SuctionWideStride"), true, false, false, false, false, 4.2f));
		const FADOClothSolverOpticsReport WideRep = Sub->AuditClothSolverAndSubClothSlip(ModerateDipMesh.Get(), nullptr, WideStrideAnim.Get());
		TestTrue(FString::Printf(TEXT("Case 6b (wide stride scales LiveSagittalThighSplitCm >= 15 cm; actual %.1f cm)"), WideRep.LiveSagittalThighSplitCm),
			WideRep.LiveSagittalThighSplitCm >= 15.0f);
		TestTrue(FString::Printf(TEXT("Case 6b (stride-scaled AllowedInterThighSuctionMm >= 60 mm; actual %.1f mm)"), WideRep.AllowedInterThighSuctionMm),
			WideRep.AllowedInterThighSuctionMm >= 60.0f);
		TestFalse(FString::Printf(TEXT("Case 6b (42 mm dip under wide stride does NOT false-fire suction; %s)"), *WideRep.SummaryLog),
			WideRep.FailureCodes.Contains(TEXT("CLOTH_STRIDE_INTER_THIGH_SUCTION")));

		// Case 6c: Pelvis translated +30 cm X and yawed +45 deg Z in OptionalAnimationAsset -> LBS-posed cloth MUST track
		// the animated pelvis/thigh pose so 62 mm suction is STILL accurately measured and flagged (not missed via rest mismatch!)
		TStrongObjectPtr<UAnimSequence> ShiftedTurnAnim(NewObject<UAnimSequence>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UAnimSequence::StaticClass(), TEXT("ADO_CS_ShiftedTurnAnim")),
			RF_Transient));
		ShiftedTurnAnim->SetSkeleton(Skel.Get());
		{
			IAnimationDataController& Ctrl = ShiftedTurnAnim->GetController();
			Ctrl.OpenBracket(FText::FromString(TEXT("BuildShiftedTurnAnim")));
			Ctrl.InitializeModel();
			Ctrl.SetFrameRate(FFrameRate(10, 1));
			Ctrl.SetNumberOfFrames(FFrameNumber(10));
			const FReferenceSkeleton& Ref = Skel->GetReferenceSkeleton();
			const int32 PelvisBone = Ref.FindBoneIndex(TEXT("pelvis"));
			const FTransform RefPelvis = Ref.GetRefBonePose()[PelvisBone];
			Ctrl.AddBoneCurve(TEXT("pelvis"));
			TArray<FVector3f> PosKeys;
			TArray<FQuat4f> RotKeys;
			TArray<FVector3f> ScaleKeys;
			const FQuat Yaw45(FVector::ZAxisVector, FMath::DegreesToRadians(45.0));
			for (int32 f = 0; f <= 10; ++f)
			{
				const float S = FMath::Sin(PI * static_cast<float>(f) / 10.0f);
				PosKeys.Add(FVector3f(RefPelvis.GetLocation() + FVector(30.0 * S, 0.0, 0.0)));
				RotKeys.Add(FQuat4f(FQuat::Slerp(RefPelvis.GetRotation(), Yaw45 * RefPelvis.GetRotation(), S)));
				ScaleKeys.Add(FVector3f::OneVector);
			}
			Ctrl.SetBoneTrackKeys(TEXT("pelvis"), PosKeys, RotKeys, ScaleKeys);
			Ctrl.NotifyPopulated();
			Ctrl.CloseBracket();
		}
		const FADOClothSolverOpticsReport ShiftedRep = Sub->AuditClothSolverAndSubClothSlip(SuctionMesh.Get(), nullptr, ShiftedTurnAnim.Get());
		TestTrue(FString::Printf(TEXT("Case 6c (shifted+turned anim pose-matched suction measured; %s)"), *ShiftedRep.SummaryLog),
			ShiftedRep.bMeasuredInterThighSuction);
		TestTrue(TEXT("Case 6c: FailureCodes contains CLOTH_STRIDE_INTER_THIGH_SUCTION"),
			ShiftedRep.FailureCodes.Contains(TEXT("CLOTH_STRIDE_INTER_THIGH_SUCTION")));
		TestTrue(FString::Printf(TEXT("Case 6c: WorstInterThighSuctionMm >= 40 mm (actual %.1f)"), ShiftedRep.WorstInterThighSuctionMm),
			ShiftedRep.WorstInterThighSuctionMm >= 40.0f);
	}

	// Case 7: Fail-closed invalid target, clothless mesh, and UAnimMontage (no check(false) crash!)
	{
		const FADOClothSolverOpticsReport NullRep = Sub->AuditClothSolverAndSubClothSlip(nullptr);
		TestFalse(TEXT("Case 7a (nullptr): fails closed"), NullRep.bPassed);
		TestEqual(TEXT("Case 7a: CLOTH_SOLVER_INVALID_TARGET"), NullRep.FailureCode, FString(TEXT("CLOTH_SOLVER_INVALID_TARGET")));

		const FADOClothSolverOpticsReport CdoRep = Sub->AuditClothSolverAndSubClothSlip(USkeletalMesh::StaticClass()->GetDefaultObject());
		TestFalse(TEXT("Case 7b (CDO): fails closed"), CdoRep.bPassed);
		TestEqual(TEXT("Case 7b: CLOTH_SOLVER_INVALID_TARGET"), CdoRep.FailureCode, FString(TEXT("CLOTH_SOLVER_INVALID_TARGET")));

		TStrongObjectPtr<USkeletalMesh> ClothlessMesh(BuildSkelMeshWithCloth(TEXT("ADO_CS_NoCloth"), false, false, false, false, false, 0.0f));
		const FADOClothSolverOpticsReport NoClothRep = Sub->AuditClothSolverAndSubClothSlip(ClothlessMesh.Get());
		TestFalse(TEXT("Case 7c (clothless mesh): fails closed"), NoClothRep.bPassed);
		TestEqual(TEXT("Case 7c: CLOTH_SOLVER_NO_CLOTH_DATA"), NoClothRep.FailureCode, FString(TEXT("CLOTH_SOLVER_NO_CLOTH_DATA")));

		TStrongObjectPtr<USkeletalMesh> CleanMesh(BuildSkelMeshWithCloth(TEXT("ADO_CS_MontageSafe"), true, false, false, false, false, 0.0f));
		TStrongObjectPtr<UAnimMontage> Montage(NewObject<UAnimMontage>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UAnimMontage::StaticClass(), TEXT("ADO_CS_TestMontage")),
			RF_Transient));
		Montage->SetSkeleton(Skel.Get());
		const FADOClothSolverOpticsReport MontageRep = Sub->AuditClothSolverAndSubClothSlip(CleanMesh.Get(), nullptr, Montage.Get());
		TestFalse(TEXT("Case 7d (UAnimMontage): fails closed without crashing"), MontageRep.bPassed);
		TestEqual(TEXT("Case 7d: CLOTH_SOLVER_UNREADABLE_ANIMATION"), MontageRep.FailureCode, FString(TEXT("CLOTH_SOLVER_UNREADABLE_ANIMATION")));
	}

	// Case 8: Paused-cloth render-mesh slip fallback filters out non-cloth rigid armor, kinematic collars,
	// back-facing inner linings on single-wall proxies, and 0xFFFF ClothMappingDataLODs static sentinels
	// (preventing false CLOTH_SUBCLOTH_SLIP_GLUED) while STILL catching genuinely glued dynamic outer cloth!
	{
		auto BuildBodyOrGarmentRenderMesh = [&](const FString& Name, float ZLo, float ZHi, bool bWithClothAsset, bool bFlipNormals = false, bool bBindRealClothSection = false, float RenderRadialBoostCm = 0.0f, float SimRadialInsetCm = 0.0f, bool bMultiLodMismatch = false) -> TStrongObjectPtr<USkeletalMesh>
		{
			TStrongObjectPtr<USkeletalMesh> Mesh(NewObject<USkeletalMesh>(
				GetTransientPackage(),
				MakeUniqueObjectName(GetTransientPackage(), USkeletalMesh::StaticClass(), FName(*Name)),
				RF_Transient));
			Mesh->SetSkeleton(Skel.Get());
			Mesh->GetRefSkeleton() = Skel->GetReferenceSkeleton();
			Mesh->CalculateInvRefMatrices();
			Mesh->GetMaterials().Add(FSkeletalMaterial(UMaterial::GetDefaultMaterial(MD_Surface), true, false, TEXT("Mat"), TEXT("Mat")));
			Mesh->AddLODInfo();
			if (FSkeletalMeshLODInfo* LodInfo = Mesh->GetLODInfo(0))
			{
				LodInfo->bAllowCPUAccess = true;
			}
			if (FSkeletalMeshModel* ImpModel = Mesh->GetImportedModel(); ImpModel && ImpModel->LODModels.Num() == 0)
			{
				ImpModel->LODModels.Add(new FSkeletalMeshLODModel());
			}
			FMeshDescription MD;
			FSkeletalMeshAttributes Attrs(MD);
			Attrs.Register();
			const FReferenceSkeleton& Ref = Mesh->GetRefSkeleton();
			auto BNames = Attrs.GetBoneNames();
			auto BParents = Attrs.GetBoneParentIndices();
			auto BPoses = Attrs.GetBonePoses();
			for (int32 b = 0; b < Ref.GetRawBoneNum(); ++b)
			{
				const FBoneID BID = Attrs.CreateBone();
				BNames[BID] = Ref.GetBoneName(b);
				BParents[BID] = Ref.GetRawParentIndex(b);
				BPoses[BID] = Ref.GetRawRefBonePose()[b];
			}
			const FPolygonGroupID PG = MD.CreatePolygonGroup();
			Attrs.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("Mat");
			auto VPos = MD.GetVertexPositions();
			auto VSW = Attrs.GetVertexSkinWeights();
			auto INorm = MD.VertexInstanceAttributes().GetAttributesRef<FVector3f>(MeshAttribute::VertexInstance::Normal);
			auto IUV = Attrs.GetVertexInstanceUVs();
			IUV.SetNumChannels(1);
			const UE::AnimationCore::FBoneWeights PelvisW = UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(1, 1.0f) });
			const UE::AnimationCore::FBoneWeights SpineW = UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(2, 1.0f) });
			constexpr int32 RRings = 24, RSegs = 24;
			TArray<FVertexID> Grid;
			TArray<FVector3f> Norms;
			Grid.SetNum((RRings + 1) * RSegs);
			Norms.SetNum((RRings + 1) * RSegs);
			const float NSign = bFlipNormals ? -1.0f : 1.0f;
			for (int32 r = 0; r <= RRings; ++r)
			{
				const float T = static_cast<float>(r) / static_cast<float>(RRings);
				const float Z = FMath::Lerp(ZLo, ZHi, T);
				const float Rx = (bWithClothAsset ? 16.5f : 15.5f) + RenderRadialBoostCm;
				const float Ry = (bWithClothAsset ? 11.5f : 10.5f) + RenderRadialBoostCm;
				for (int32 s = 0; s < RSegs; ++s)
				{
					const float Ang = (2.0f * PI * static_cast<float>(s)) / static_cast<float>(RSegs);
					const float CosA = FMath::Cos(Ang), SinA = FMath::Sin(Ang);
					const FVertexID VID = MD.CreateVertex();
					VPos[VID] = FVector3f(Rx * CosA, Ry * SinA, Z);
					VSW.Set(VID, (Z >= 115.0f) ? SpineW : PelvisW);
					Grid[r * RSegs + s] = VID;
					Norms[r * RSegs + s] = FVector3f(NSign * CosA, NSign * SinA, 0.0f).GetSafeNormal();
				}
			}
			auto EmitTri = [&](int32 A, int32 B, int32 C)
			{
				auto Mk = [&](int32 Idx)
				{
					const FVertexInstanceID I = MD.CreateVertexInstance(Grid[Idx]);
					INorm[I] = Norms[Idx];
					IUV.Set(I, 0, FVector2f(0.5f, 0.5f));
					return I;
				};
				if (bFlipNormals)
				{
					MD.CreateTriangle(PG, { Mk(A), Mk(C), Mk(B) });
				}
				else
				{
					MD.CreateTriangle(PG, { Mk(A), Mk(B), Mk(C) });
				}
			};
			for (int32 r = 0; r < RRings; ++r)
			{
				for (int32 s = 0; s < RSegs; ++s)
				{
					const int32 ns = (s + 1) % RSegs;
					EmitTri(r * RSegs + s, (r + 1) * RSegs + ns, r * RSegs + ns);
					EmitTri(r * RSegs + s, (r + 1) * RSegs + s, (r + 1) * RSegs + ns);
				}
			}
			Mesh->CreateMeshDescription(0, MoveTemp(MD));
			Mesh->CommitMeshDescription(0);
			Mesh->Build();
			FAssetCompilingManager::Get().FinishAllCompilation();

			if (bWithClothAsset)
			{
				// Sim mesh spans Z = 85..135 cm: top collar Z >= 127 cm is kinematic (MaxDistance = 0), below 127 cm is dynamic!
				UClothingAssetCommon* Cloth = NewObject<UClothingAssetCommon>(
					Mesh.Get(),
					MakeUniqueObjectName(Mesh.Get(), UClothingAssetCommon::StaticClass(), FName(*(Name + TEXT("_Cloth")))),
					RF_Transient);
				if (FStructProperty* GuidProp = FindFProperty<FStructProperty>(Cloth->GetClass(), TEXT("AssetGuid")))
				{
					const FGuid NewGuid = FGuid::NewGuid();
					GuidProp->CopyCompleteValue_InContainer(Cloth, &NewGuid);
				}
				Cloth->UsedBoneNames = { FName(TEXT("clavicle_l")), FName(TEXT("spine_03")), FName(TEXT("pelvis")) };
				Cloth->UsedBoneIndices = { 4, 2, 1 };

				auto PopulateSimLod = [&](FClothLODDataCommon& OutLodData, bool bAllKinematic)
				{
					FClothPhysicalMeshData& Phys = OutLodData.PhysicalMeshData;
					constexpr int32 SRings = 12, SSegs = 20;
					TArray<float> MaxDistVals;
					for (int32 r = 0; r <= SRings; ++r)
					{
						const float T = static_cast<float>(r) / static_cast<float>(SRings);
						const float Z = FMath::Lerp(85.0f, 135.0f, T);
						const bool bPinned = bAllKinematic || (Z >= 127.0f);
						FClothVertBoneData BD;
						BD.NumInfluences = 1;
						BD.BoneIndices[0] = (Z >= 127.0f) ? 0 : ((Z >= 115.0f) ? 1 : 2);
						BD.BoneWeights[0] = 1.0f;
						for (int32 s = 0; s < SSegs; ++s)
						{
							const float Ang = (2.0f * PI * static_cast<float>(s)) / static_cast<float>(SSegs);
							const float CosA = FMath::Cos(Ang), SinA = FMath::Sin(Ang);
							Phys.Vertices.Add(FVector3f((16.5f - SimRadialInsetCm) * CosA, (11.5f - SimRadialInsetCm) * SinA, Z));
							Phys.Normals.Add(FVector3f(CosA, SinA, 0.0f).GetSafeNormal());
							Phys.BoneData.Add(BD);
							MaxDistVals.Add(bPinned ? 0.0f : 18.0f);
						}
					}
					for (int32 r = 0; r < SRings; ++r)
					{
						for (int32 s = 0; s < SSegs; ++s)
						{
							const int32 ns = (s + 1) % SSegs;
							const uint32 A = static_cast<uint32>(r * SSegs + s), B = static_cast<uint32>(r * SSegs + ns);
							const uint32 C = static_cast<uint32>((r + 1) * SSegs + ns), D = static_cast<uint32>((r + 1) * SSegs + s);
							Phys.Indices.Add(A); Phys.Indices.Add(C); Phys.Indices.Add(B);
							Phys.Indices.Add(A); Phys.Indices.Add(D); Phys.Indices.Add(C);
						}
					}
					Phys.AddWeightMap(EWeightMapTargetCommon::MaxDistance).Values = MoveTemp(MaxDistVals);
				};

				if (bMultiLodMismatch)
				{
					// Cloth LOD 0 is all-kinematic; Cloth LOD 1 is dynamic and bound to Mesh LOD 0!
					PopulateSimLod(Cloth->LodData.AddDefaulted_GetRef(), /*bAllKinematic=*/true);
					PopulateSimLod(Cloth->LodData.AddDefaulted_GetRef(), /*bAllKinematic=*/false);
				}
				else
				{
					PopulateSimLod(Cloth->LodData.AddDefaulted_GetRef(), /*bAllKinematic=*/false);
				}
				Mesh->AddClothingAsset(Cloth);
				if (bBindRealClothSection)
				{
					const int32 TargetClothLod = bMultiLodMismatch ? 1 : 0;
					// Match UE 5.9 FLODUtilities::RestoreClothingFromBackup (LODUtilities.cpp:3594-3614):
					// hold FScopedSkeletalMeshPostEditChange while syncing UserSectionsData so SyncronizeUserSectionsDataArray
					// preserves CorrespondClothAssetIndex and ClothingData during the rebuild.
					{
						FScopedSkeletalMeshPostEditChange ScopedPostEdit(Mesh.Get());
						const bool bBound = Cloth->BindToSkeletalMesh(Mesh.Get(), 0, 0, TargetClothLod);
						TestTrue(FString::Printf(TEXT("%s: BindToSkeletalMesh succeeded"), *Name), bBound);
						if (bBound && Mesh->GetImportedModel() && Mesh->GetImportedModel()->LODModels.Num() > 0 &&
							Mesh->GetImportedModel()->LODModels[0].Sections.Num() > 0)
						{
							FSkeletalMeshLODModel& Lod0 = Mesh->GetImportedModel()->LODModels[0];
							const FSkelMeshSection& Sec0 = Lod0.Sections[0];
							FSkelMeshSourceSectionUserData& UserData = Lod0.UserSectionsData.FindOrAdd(Sec0.OriginalDataSectionIndex);
							UserData.CorrespondClothAssetIndex = Sec0.CorrespondClothAssetIndex;
							UserData.ClothingData = Sec0.ClothingData;
						}
					}
					if (bMultiLodMismatch)
					{
						// Map Config.ActiveLOD=1 -> Cloth LOD 0 (all-kinematic), while live render LOD 0 uses Cloth LOD 1 (dynamic)!
						Cloth->LodMap = { 1, 0 };
					}
					FAssetCompilingManager::Get().FinishAllCompilation();
				}
			}
			return Mesh;
		};

		TStrongObjectPtr<USkeletalMesh> BodyMesh = BuildBodyOrGarmentRenderMesh(TEXT("ADO_CS_SlipBody"), 85.0f, 150.0f, false);
		// 8a: Render mesh ONLY sits on kinematic collar + rigid upper neck armor (Z = 130..148 cm) -> zero dynamic outer cloth verts!
		TStrongObjectPtr<USkeletalMesh> CollarArmorOnlyMesh = BuildBodyOrGarmentRenderMesh(TEXT("ADO_CS_SlipCollarArmorOnly"), 130.0f, 148.0f, true);
		// 8b: Render mesh spans dynamic torso/skirt (Z = 88..124 cm) -> dynamic outer cloth verts glued 1:1 to moving body!
		TStrongObjectPtr<USkeletalMesh> GluedDynClothMesh = BuildBodyOrGarmentRenderMesh(TEXT("ADO_CS_SlipGluedDyn"), 88.0f, 124.0f, true);
		// 8c: Inward-facing inner-lining render mesh (Z = 88..124 cm) against single-wall outer proxy -> excluded via back-face filter!
		TStrongObjectPtr<USkeletalMesh> InnerLiningOnlyMesh = BuildBodyOrGarmentRenderMesh(TEXT("ADO_CS_SlipInnerLining"), 88.0f, 124.0f, true, /*bFlipNormals=*/true);
		// 8d: Real UE 5.9 BindToSkeletalMesh ClothMappingDataLODs[0] on dynamic outer torso -> caught!
		TStrongObjectPtr<USkeletalMesh> BoundDynOuterMesh = BuildBodyOrGarmentRenderMesh(TEXT("ADO_CS_SlipBoundDynOuter"), 88.0f, 124.0f, true, /*bFlipNormals=*/false, /*bBindRealClothSection=*/true);
		// 8e: Real BindToSkeletalMesh on inward-facing inner-lining over single-wall outer proxy -> excluded!
		TStrongObjectPtr<USkeletalMesh> BoundInnerLiningMesh = BuildBodyOrGarmentRenderMesh(TEXT("ADO_CS_SlipBoundInner"), 88.0f, 124.0f, true, /*bFlipNormals=*/true, /*bBindRealClothSection=*/true);
		// 8f: Real BindToSkeletalMesh over dynamic torso with 0xFFFF FIXED_VERTEX_INDEX static sentinels -> excluded (must NOT leak to SimTriGrid)!
		TStrongObjectPtr<USkeletalMesh> BoundStaticSentinelMesh = BuildBodyOrGarmentRenderMesh(TEXT("ADO_CS_SlipBoundStatic0xFFFF"), 88.0f, 124.0f, true, /*bFlipNormals=*/false, /*bBindRealClothSection=*/true);
		// 8g: LOD mismatch (Config.ActiveLOD=1 -> kinematic Cloth LOD 0, while live render LOD 0 is bound to dynamic Cloth LOD 1) -> still caught via Sec.ClothingData.AssetLodIndex!
		TStrongObjectPtr<USkeletalMesh> BoundLodMismatchMesh = BuildBodyOrGarmentRenderMesh(TEXT("ADO_CS_SlipBoundLodMismatch"), 88.0f, 124.0f, true, /*bFlipNormals=*/false, /*bBindRealClothSection=*/true, 0.0f, 0.0f, /*bMultiLodMismatch=*/true);
		// 8h: Padded/inset-proxy outer cloth sitting +3.0 cm outside sim surface (18.5 vs 15.5 cm, > old 2.0/2.5 cm cap) -> still matched via normal-loft cone!
		TStrongObjectPtr<USkeletalMesh> PaddedOuterClothMesh = BuildBodyOrGarmentRenderMesh(TEXT("ADO_CS_SlipPaddedOuter"), 88.0f, 124.0f, true, /*bFlipNormals=*/false, /*bBindRealClothSection=*/false, /*RenderRadialBoostCm=*/2.0f, /*SimRadialInsetCm=*/1.0f);
		auto VerifyBoundRenderSection = [&](USkeletalMesh* InMesh, const TCHAR* Label, bool bMarkAllStatic0xFFFF, int32 ExpectedAssetLod = 0)
		{
			FSkeletalMeshRenderData* RD = InMesh ? InMesh->GetResourceForRendering() : nullptr;
			const bool bHasSec0 = (RD && RD->LODRenderData.Num() > 0 && RD->LODRenderData[0].RenderSections.Num() > 0);
			TestTrue(FString::Printf(TEXT("%s: has LOD0 RenderSection[0]"), Label), bHasSec0);
			if (bHasSec0)
			{
				FSkelMeshRenderSection& Sec0 = RD->LODRenderData[0].RenderSections[0];
				TestTrue(FString::Printf(TEXT("%s: Sec0 has ClothMappingDataLODs[0]"), Label), Sec0.HasClothingData());
				TestEqual(FString::Printf(TEXT("%s: Sec0 CorrespondClothAssetIndex == 0"), Label), static_cast<int32>(Sec0.CorrespondClothAssetIndex), 0);
				TestTrue(FString::Printf(TEXT("%s: Sec0 ClothingData.IsValid()"), Label), Sec0.ClothingData.IsValid());
				TestEqual(FString::Printf(TEXT("%s: Sec0 ClothingData.AssetLodIndex == %d"), Label, ExpectedAssetLod), Sec0.ClothingData.AssetLodIndex, ExpectedAssetLod);
				if (bMarkAllStatic0xFFFF && Sec0.ClothMappingDataLODs.Num() > 0)
				{
					for (FMeshToMeshVertData& Entry : Sec0.ClothMappingDataLODs[0])
					{
						Entry.SourceMeshVertIndices[3] = 0xFFFF;
					}
				}
			}
		};
		VerifyBoundRenderSection(BoundDynOuterMesh.Get(), TEXT("Case 8d"), false);
		VerifyBoundRenderSection(BoundInnerLiningMesh.Get(), TEXT("Case 8e"), false);
		VerifyBoundRenderSection(BoundStaticSentinelMesh.Get(), TEXT("Case 8f"), true);
		VerifyBoundRenderSection(BoundLodMismatchMesh.Get(), TEXT("Case 8g"), false, 1);

		FPreviewScene::ConstructionValues CV;
		CV.SetTransactional(false);
		CV.SetCreatePhysicsScene(false);
		FPreviewScene Scene(CV);
		UWorld* World = Scene.GetWorld();
		if (TestNotNull(TEXT("Case 8 preview world created"), World))
		{
			auto SpawnShearedSkelComp = [&](USkeletalMesh* InMesh, const TCHAR* CompName) -> USkeletalMeshComponent*
			{
				AActor* Host = World->SpawnActor<AActor>();
				USkeletalMeshComponent* C = NewObject<USkeletalMeshComponent>(Host, CompName);
				C->SetSkeletalMesh(InMesh);
				Host->SetRootComponent(C);
				C->RegisterComponent();
				C->InitAnim(true);
				C->RefreshBoneTransforms();
				TArray<FTransform>& CS = C->GetEditableComponentSpaceTransforms();
				CS = C->GetComponentSpaceTransforms();
				if (CS.IsValidIndex(2))
				{
					CS[2].AddToTranslation(FVector(4.5, 0.0, 0.0)); // +4.5 cm tangential shear on spine_03 vs pelvis!
				}
				C->ApplyEditedComponentSpaceTransforms();
				return C;
			};

			USkeletalMeshComponent* BodyComp = SpawnShearedSkelComp(BodyMesh.Get(), TEXT("BodyComp"));
			USkeletalMeshComponent* CollarArmorComp = SpawnShearedSkelComp(CollarArmorOnlyMesh.Get(), TEXT("CollarArmorComp"));
			USkeletalMeshComponent* GluedDynComp = SpawnShearedSkelComp(GluedDynClothMesh.Get(), TEXT("GluedDynComp"));
			USkeletalMeshComponent* InnerLiningComp = SpawnShearedSkelComp(InnerLiningOnlyMesh.Get(), TEXT("InnerLiningComp"));
			USkeletalMeshComponent* BoundDynOuterComp = SpawnShearedSkelComp(BoundDynOuterMesh.Get(), TEXT("BoundDynOuterComp"));
			USkeletalMeshComponent* BoundInnerComp = SpawnShearedSkelComp(BoundInnerLiningMesh.Get(), TEXT("BoundInnerComp"));
			USkeletalMeshComponent* BoundStaticSentinelComp = SpawnShearedSkelComp(BoundStaticSentinelMesh.Get(), TEXT("BoundStaticSentinelComp"));
			USkeletalMeshComponent* BoundLodMismatchComp = SpawnShearedSkelComp(BoundLodMismatchMesh.Get(), TEXT("BoundLodMismatchComp"));
			USkeletalMeshComponent* PaddedOuterComp = SpawnShearedSkelComp(PaddedOuterClothMesh.Get(), TEXT("PaddedOuterComp"));

			const FADOClothSolverOpticsReport CollarOnlyRep = Sub->AuditClothSolverAndSubClothSlip(CollarArmorComp, BodyComp);
			TestFalse(FString::Printf(TEXT("Case 8a (rigid armor/kinematic collar fallback excluded, no false CLOTH_SUBCLOTH_SLIP_GLUED; %s)"), *CollarOnlyRep.SummaryLog),
				CollarOnlyRep.FailureCodes.Contains(TEXT("CLOTH_SUBCLOTH_SLIP_GLUED")));
			TestFalse(TEXT("Case 8a: bMeasuredSubClothSlip == false when only kinematic/non-cloth verts exist"), CollarOnlyRep.bMeasuredSubClothSlip);

			const FADOClothSolverOpticsReport GluedDynRep = Sub->AuditClothSolverAndSubClothSlip(GluedDynComp, BodyComp);
			TestTrue(FString::Printf(TEXT("Case 8b (glued dynamic outer cloth fallback measured; %s)"), *GluedDynRep.SummaryLog),
				GluedDynRep.bMeasuredSubClothSlip);
			TestTrue(TEXT("Case 8b: FailureCodes contains CLOTH_SUBCLOTH_SLIP_GLUED"),
				GluedDynRep.FailureCodes.Contains(TEXT("CLOTH_SUBCLOTH_SLIP_GLUED")));

			const FADOClothSolverOpticsReport InnerLiningRep = Sub->AuditClothSolverAndSubClothSlip(InnerLiningComp, BodyComp);
			TestFalse(FString::Printf(TEXT("Case 8c (SimTriGrid rejects back-facing inner lining on single-wall proxy; %s)"), *InnerLiningRep.SummaryLog),
				InnerLiningRep.FailureCodes.Contains(TEXT("CLOTH_SUBCLOTH_SLIP_GLUED")));
			TestFalse(TEXT("Case 8c: bMeasuredSubClothSlip == false for back-facing inner lining"), InnerLiningRep.bMeasuredSubClothSlip);

			const FADOClothSolverOpticsReport BoundDynOuterRep = Sub->AuditClothSolverAndSubClothSlip(BoundDynOuterComp, BodyComp);
			TestTrue(FString::Printf(TEXT("Case 8d (BindToSkeletalMesh ClothMappingDataLODs[0] catches glued dynamic outer cloth; %s)"), *BoundDynOuterRep.SummaryLog),
				BoundDynOuterRep.bMeasuredSubClothSlip);
			TestTrue(TEXT("Case 8d: FailureCodes contains CLOTH_SUBCLOTH_SLIP_GLUED"),
				BoundDynOuterRep.FailureCodes.Contains(TEXT("CLOTH_SUBCLOTH_SLIP_GLUED")));

			const FADOClothSolverOpticsReport BoundInnerRep = Sub->AuditClothSolverAndSubClothSlip(BoundInnerComp, BodyComp);
			TestFalse(FString::Printf(TEXT("Case 8e (ClothMappingDataLODs[0] rejects back-facing inner lining on single-wall proxy; %s)"), *BoundInnerRep.SummaryLog),
				BoundInnerRep.FailureCodes.Contains(TEXT("CLOTH_SUBCLOTH_SLIP_GLUED")));
			TestFalse(TEXT("Case 8e: bMeasuredSubClothSlip == false for bound back-facing inner lining"), BoundInnerRep.bMeasuredSubClothSlip);

			const FADOClothSolverOpticsReport BoundStaticRep = Sub->AuditClothSolverAndSubClothSlip(BoundStaticSentinelComp, BodyComp);
			TestFalse(FString::Printf(TEXT("Case 8f (0xFFFF static sentinel marks vertex known-static without leaking to SimTriGrid; %s)"), *BoundStaticRep.SummaryLog),
				BoundStaticRep.FailureCodes.Contains(TEXT("CLOTH_SUBCLOTH_SLIP_GLUED")));
			TestFalse(TEXT("Case 8f: bMeasuredSubClothSlip == false for 0xFFFF static sentinel mesh"), BoundStaticRep.bMeasuredSubClothSlip);

			const FADOClothSolverOpticsReport LodMismatchRep = Sub->AuditClothSolverAndSubClothSlip(
				BoundLodMismatchComp, BodyComp, nullptr, /*ActiveLOD=*/1);
			TestEqual(TEXT("Case 8g: EvaluatedLod == 0 (proving Config.ActiveLOD=1 mapped to Cloth LOD 0 while rendered LOD 0 used Cloth LOD 1)"),
				LodMismatchRep.EvaluatedLod, 0);
			TestTrue(FString::Printf(TEXT("Case 8g (LOD mismatch Config.ActiveLOD=1 vs rendered LOD0 still catches dynamic LOD1 cloth; %s)"), *LodMismatchRep.SummaryLog),
				LodMismatchRep.bMeasuredSubClothSlip);
			TestTrue(TEXT("Case 8g: FailureCodes contains CLOTH_SUBCLOTH_SLIP_GLUED"),
				LodMismatchRep.FailureCodes.Contains(TEXT("CLOTH_SUBCLOTH_SLIP_GLUED")));

			const FADOClothSolverOpticsReport PaddedOuterRep = Sub->AuditClothSolverAndSubClothSlip(PaddedOuterComp, BodyComp);
			TestTrue(FString::Printf(TEXT("Case 8h (padded/inset-proxy outer cloth +3.0cm outside sim surface still measured; %s)"), *PaddedOuterRep.SummaryLog),
				PaddedOuterRep.bMeasuredSubClothSlip);
			TestTrue(TEXT("Case 8h: FailureCodes contains CLOTH_SUBCLOTH_SLIP_GLUED"),
				PaddedOuterRep.FailureCodes.Contains(TEXT("CLOTH_SUBCLOTH_SLIP_GLUED")));
		}
	}

	return true;
}
#endif // ADO_WITH_CLOTH_SOLVER_OPTICS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADO_Wave1EngineParityAndLensFixesTest,
	"AgentDataOptics.Wave1.EngineParityAndLensFixes",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADO_Wave1EngineParityAndLensFixesTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	if (!TestNotNull(TEXT("AgentDataOpticsSubsystem available"), Sub))
	{
		return false;
	}

	const FString TempDir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("ADO_Tests"), TEXT("Wave1Parity"));
	IFileManager::Get().MakeDirectory(*TempDir, true);
	ON_SCOPE_EXIT { ADOTestHelpers::CleanTestDir(TempDir); };

	// Shared non-fallback skeletal/static surface material (bTwoSided = false)
	TStrongObjectPtr<UMaterial> CleanSingleSidedMat(NewObject<UMaterial>(
		GetTransientPackage(),
		MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("ADO_W1_CleanSingleSidedMat")),
		RF_Transient));
	CleanSingleSidedMat->TwoSided = false;
	CleanSingleSidedMat->bUsedAsSpecialEngineMaterial = true;
	{
		UMaterialExpressionConstant3Vector* BaseCol = NewObject<UMaterialExpressionConstant3Vector>(CleanSingleSidedMat.Get());
		BaseCol->Constant = FLinearColor(0.54f, 0.43f, 0.37f, 1.0f);
		CleanSingleSidedMat->GetExpressionCollection().AddExpression(BaseCol);
		CleanSingleSidedMat->GetEditorOnlyData()->BaseColor.Connect(0, BaseCol);
		CleanSingleSidedMat->UpdateCachedExpressionData();
		CleanSingleSidedMat->PostEditChange();
		if (!GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender())
		{
			CleanSingleSidedMat->ForceRecompileForRendering(EMaterialShaderPrecompileMode::Synchronous);
			FAssetCompilingManager::Get().FinishAllCompilation();
		}
	}

	// Shared 11-bone humanoid skeleton (+X left, +Y forward, +Z up)
	TStrongObjectPtr<USkeleton> Skel(NewObject<USkeleton>(
		GetTransientPackage(),
		MakeUniqueObjectName(GetTransientPackage(), USkeleton::StaticClass(), TEXT("ADO_W1_Skel")),
		RF_Transient));
	{
		FReferenceSkeletonModifier Mod(Skel.Get());
		Mod.Add(FMeshBoneInfo(TEXT("root"), TEXT("root"), INDEX_NONE), FTransform::Identity);                     // 0
		Mod.Add(FMeshBoneInfo(TEXT("pelvis"), TEXT("pelvis"), 0), FTransform(FVector(0.0, 0.0, 95.0)));          // 1 -> (0,0,95)
		Mod.Add(FMeshBoneInfo(TEXT("spine_03"), TEXT("spine_03"), 1), FTransform(FVector(0.0, 0.0, 27.0)));      // 2 -> (0,0,122)
		Mod.Add(FMeshBoneInfo(TEXT("neck_01"), TEXT("neck_01"), 2), FTransform(FVector(0.0, 0.0, 13.0)));        // 3 -> (0,0,135)
		Mod.Add(FMeshBoneInfo(TEXT("head"), TEXT("head"), 3), FTransform(FVector(0.0, 0.0, 15.0)));              // 4 -> (0,0,150)
		Mod.Add(FMeshBoneInfo(TEXT("clavicle_l"), TEXT("clavicle_l"), 2), FTransform(FVector(12.0, 0.0, 12.0))); // 5 -> (12,0,134)
		Mod.Add(FMeshBoneInfo(TEXT("upperarm_l"), TEXT("upperarm_l"), 5), FTransform(FVector(5.6, 0.0, -12.0))); // 6 -> (17.6,0,122)
		Mod.Add(FMeshBoneInfo(TEXT("lowerarm_l"), TEXT("lowerarm_l"), 6), FTransform(FVector(4.4, 0.0, -14.0))); // 7 -> (22.0,0,108)
		Mod.Add(FMeshBoneInfo(TEXT("clavicle_r"), TEXT("clavicle_r"), 2), FTransform(FVector(-12.0, 0.0, 12.0)));// 8 -> (-12,0,134)
		Mod.Add(FMeshBoneInfo(TEXT("upperarm_r"), TEXT("upperarm_r"), 8), FTransform(FVector(-5.6, 0.0, -12.0)));// 9 -> (-17.6,0,122)
		Mod.Add(FMeshBoneInfo(TEXT("lowerarm_r"), TEXT("lowerarm_r"), 9), FTransform(FVector(-4.4, 0.0, -14.0)));// 10 -> (-22.0,0,108)
	}

	auto BuildCylinderSkelMesh = [&](
		const FString& Name,
		float ZLo,
		float ZHi,
		float RadiusX,
		float RadiusY,
		bool bLockAuthoredNormals,
		bool bInvertOneCornerNormal,
		bool bInvertInteriorRings) -> TStrongObjectPtr<USkeletalMesh>
	{
		TStrongObjectPtr<USkeletalMesh> Mesh(NewObject<USkeletalMesh>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), USkeletalMesh::StaticClass(), FName(*Name)),
			RF_Transient));
		Mesh->SetSkeleton(Skel.Get());
		Mesh->GetRefSkeleton() = Skel->GetReferenceSkeleton();
		Mesh->CalculateInvRefMatrices();
		Mesh->GetMaterials().Add(FSkeletalMaterial(CleanSingleSidedMat.Get(), true, false, TEXT("SkinMat"), TEXT("SkinMat")));
		FSkeletalMeshLODInfo& LodInfo = Mesh->AddLODInfo();
		LodInfo.bAllowCPUAccess = true;
		LodInfo.BuildSettings.bRecomputeNormals = !bLockAuthoredNormals;
		LodInfo.BuildSettings.bRecomputeTangents = true;
		if (FSkeletalMeshModel* ImpModel = Mesh->GetImportedModel(); ImpModel && ImpModel->LODModels.Num() == 0)
		{
			ImpModel->LODModels.Add(new FSkeletalMeshLODModel());
		}

		FMeshDescription MD;
		FSkeletalMeshAttributes Attrs(MD);
		Attrs.Register();
		const FReferenceSkeleton& Ref = Mesh->GetRefSkeleton();
		auto BNames = Attrs.GetBoneNames();
		auto BParents = Attrs.GetBoneParentIndices();
		auto BPoses = Attrs.GetBonePoses();
		for (int32 b = 0; b < Ref.GetRawBoneNum(); ++b)
		{
			const FBoneID BID = Attrs.CreateBone();
			BNames[BID] = Ref.GetBoneName(b);
			BParents[BID] = Ref.GetRawParentIndex(b);
			BPoses[BID] = Ref.GetRawRefBonePose()[b];
		}
		const FPolygonGroupID PG = MD.CreatePolygonGroup();
		Attrs.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("SkinMat");
		auto VPos = MD.GetVertexPositions();
		auto VSW = Attrs.GetVertexSkinWeights();
		auto INorm = MD.VertexInstanceAttributes().GetAttributesRef<FVector3f>(MeshAttribute::VertexInstance::Normal);
		auto IUV = Attrs.GetVertexInstanceUVs();
		IUV.SetNumChannels(1);
		const UE::AnimationCore::FBoneWeights SpineW = UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(2, 1.0f) });
		const UE::AnimationCore::FBoneWeights NeckW = UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(3, 1.0f) });

		constexpr int32 Rings = 12, Segs = 24;
		TArray<FVertexID> Grid;
		TArray<FVector3f> Norms;
		Grid.SetNum((Rings + 1) * Segs);
		Norms.SetNum((Rings + 1) * Segs);
		for (int32 r = 0; r <= Rings; ++r)
		{
			const float T = static_cast<float>(r) / static_cast<float>(Rings);
			const float Z = FMath::Lerp(ZLo, ZHi, T);
			// Flip 2 localized interior chest rings (17% of triangles) so GlobalWindingVote > 0 while interior normals remain inverted
			const bool bFlipRing = bInvertInteriorRings && (r == 4 || r == 5);
			for (int32 s = 0; s < Segs; ++s)
			{
				const float Ang = (2.0f * PI * static_cast<float>(s)) / static_cast<float>(Segs);
				const float CosA = FMath::Cos(Ang), SinA = FMath::Sin(Ang);
				const FVertexID VID = MD.CreateVertex();
				VPos[VID] = FVector3f(RadiusX * CosA, RadiusY * SinA, Z);
				VSW.Set(VID, (Z >= 132.0f) ? NeckW : SpineW);
				Grid[r * Segs + s] = VID;
				const FVector3f OutN = FVector3f(CosA, SinA, 0.0f).GetSafeNormal();
				Norms[r * Segs + s] = bFlipRing ? -OutN : OutN;
			}
		}

		bool bInjectedOneFlip = false;
		for (int32 r = 0; r < Rings; ++r)
		{
			for (int32 s = 0; s < Segs; ++s)
			{
				const int32 ns = (s + 1) % Segs;
				const int32 A = r * Segs + s;
				const int32 B = (r + 1) * Segs + ns;
				const int32 C = r * Segs + ns;
				const int32 D = (r + 1) * Segs + s;
				auto Mk = [&](int32 Idx, bool bFlipCorner, const FVector2f& UV)
				{
					const FVertexInstanceID I = MD.CreateVertexInstance(Grid[Idx]);
					INorm[I] = bFlipCorner ? -Norms[Idx] : Norms[Idx];
					IUV.Set(I, 0, UV);
					return I;
				};
				const bool bTargetFrontTri = bInvertOneCornerNormal && !bInjectedOneFlip && (r == Rings / 2) && (s == Segs / 4);
				if (bTargetFrontTri)
				{
					bInjectedOneFlip = true;
				}
				const FVector2f UVa(static_cast<float>(s) / Segs, static_cast<float>(r) / Rings);
				const FVector2f UVb(static_cast<float>(s + 1) / Segs, static_cast<float>(r + 1) / Rings);
				const FVector2f UVc(static_cast<float>(s + 1) / Segs, static_cast<float>(r) / Rings);
				const FVector2f UVd(static_cast<float>(s) / Segs, static_cast<float>(r + 1) / Rings);
				MD.CreateTriangle(PG, { Mk(A, bTargetFrontTri, UVa), Mk(B, false, UVb), Mk(C, false, UVc) });
				MD.CreateTriangle(PG, { Mk(A, false, UVa), Mk(D, false, UVd), Mk(B, false, UVb) });
			}
		}

		Mesh->CreateMeshDescription(0, MoveTemp(MD));
		Mesh->CommitMeshDescription(0);
		Mesh->Build();
		FAssetCompilingManager::Get().FinishAllCompilation();
		return Mesh;
	};

	// -------------------------------------------------------------------------
	// Case 1a (Item #6): SoftwareRasterizeAovFrame single-sided back-face culling
	//                    + TOPO_INVERTED_SINGLE_SIDED_WINDING
	// -------------------------------------------------------------------------
	{
		// Direct software-rasterizer single-sided vs two-sided back-face check:
		// Camera at (0, +50, 0) looking along -Y (Yaw = -90 deg). Front-facing normal is +Y; back-facing is -Y.
		ADO_NS::FActualGpuMeshReadbackData BackQuad;
		BackQuad.WorldPositions = {
			FVector(-10.0, 0.0, -10.0),
			FVector( 10.0, 0.0, -10.0),
			FVector( 10.0, 0.0,  10.0),
			FVector(-10.0, 0.0,  10.0)
		};
		// UE5 left-handed Cross(P2_tri - P0_tri, P1_tri - P0_tri) for (0,2,1): Cross(P1-P0, P2-P0) = Cross((20,0,0), (20,0,20)) = (0, -400, 0) -> -Y (facing AWAY from +Y camera!)
		BackQuad.WorldNormals = { FVector(0, -1, 0), FVector(0, -1, 0), FVector(0, -1, 0), FVector(0, -1, 0) };
		BackQuad.Indices = { 0, 2, 1, 0, 3, 2 };
		BackQuad.bHasSingleSidedSections = true;
		BackQuad.TriangleTwoSidedMask.Init(false, 2);

		const TArray<const ADO_NS::FActualGpuMeshReadbackData*> Meshes = { &BackQuad };
		ADO_NS::FAovFrame SingleSidedFrame;
		ADO_NS::FCaptureSession::SoftwareRasterizeAovFrame(
			Meshes, FVector(0.0, 50.0, 0.0), FRotator(0.0, -90.0, 0.0), /*bOrthographic=*/true, 40.0f, 64, SingleSidedFrame);
		const int32 CenterPx = 32 * 64 + 32;
		TestTrue(TEXT("Case 1a: SoftwareRasterizeAovFrame culls single-sided back-facing triangles (depth remains far sentinel 1e8)"),
			SingleSidedFrame.DepthPixels.IsValidIndex(CenterPx) && SingleSidedFrame.DepthPixels[CenterPx].R >= 1.0e7f);

		BackQuad.TriangleTwoSidedMask.Init(true, 2);
		ADO_NS::FAovFrame TwoSidedFrame;
		ADO_NS::FCaptureSession::SoftwareRasterizeAovFrame(
			Meshes, FVector(0.0, 50.0, 0.0), FRotator(0.0, -90.0, 0.0), /*bOrthographic=*/true, 40.0f, 64, TwoSidedFrame);
		TestTrue(TEXT("Case 1a: SoftwareRasterizeAovFrame renders bTwoSided=true back-facing triangles (~50 cm depth)"),
			TwoSidedFrame.DepthPixels.IsValidIndex(CenterPx) && FMath::IsNearlyEqual(TwoSidedFrame.DepthPixels[CenterPx].R, 50.0f, 1.0f));

		// Inside-out closed UStaticMesh box with single-sided material -> TOPO_INVERTED_SINGLE_SIDED_WINDING
		TStrongObjectPtr<UStaticMesh> InsideOutMesh(NewObject<UStaticMesh>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), TEXT("ADO_W1_InsideOutCube")),
			RF_Transient));
		InsideOutMesh->SetNumSourceModels(1);
		InsideOutMesh->GetSourceModel(0).BuildSettings.bRecomputeNormals = true;
		InsideOutMesh->GetStaticMaterials().Add(FStaticMaterial(CleanSingleSidedMat.Get(), TEXT("Mat")));
		{
			FMeshDescription* MD = InsideOutMesh->CreateMeshDescription(0);
			FStaticMeshAttributes SMA(*MD);
			SMA.Register();
			const FPolygonGroupID PG = MD->CreatePolygonGroup();
			SMA.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("Mat");
			auto VPos = MD->GetVertexPositions();
			auto IUV = SMA.GetVertexInstanceUVs();
			IUV.SetNumChannels(1);
			UE::Geometry::FDynamicMesh3 DynCyl;
			ADOTestHelpers::BuildCylinderMesh(DynCyl, 15.0, 0.0, 40.0, 16, 8, /*bCloseCaps=*/true);
			TArray<FVertexID> VMap;
			VMap.SetNum(DynCyl.MaxVertexID());
			for (int32 vid : DynCyl.VertexIndicesItr())
			{
				const FVertexID V = MD->CreateVertex();
				VPos[V] = FVector3f(DynCyl.GetVertex(vid));
				VMap[vid] = V;
			}
			for (int32 tid : DynCyl.TriangleIndicesItr())
			{
				const UE::Geometry::FIndex3i Tri = DynCyl.GetTriangle(tid);
				auto MkI = [&](int32 vid, const FVector2f& UV)
				{
					const FVertexInstanceID I = MD->CreateVertexInstance(VMap[vid]);
					IUV.Set(I, 0, UV);
					return I;
				};
				// Reverse winding (Tri.A, Tri.C, Tri.B) so outward cylinder becomes inside-out!
				MD->CreateTriangle(PG, { MkI(Tri.A, FVector2f(0.1f, 0.1f)), MkI(Tri.C, FVector2f(0.9f, 0.1f)), MkI(Tri.B, FVector2f(0.5f, 0.9f)) });
			}
			InsideOutMesh->CommitMeshDescription(0);
			InsideOutMesh->Build(true);
		}
		const FADOMeshTopologyAuditReport TopoRep = Sub->AuditMeshOrGarmentTopology(InsideOutMesh.Get());
		TestTrue(FString::Printf(TEXT("Case 1a: Inside-out single-sided mesh sets bHasInvertedSingleSidedWinding (%s)"), *TopoRep.SummaryLog),
			TopoRep.bHasInvertedSingleSidedWinding);
		TestTrue(TEXT("Case 1a: InvertedWindingTriCount > 0"), TopoRep.InvertedWindingTriCount > 0);
		TestEqual(TEXT("Case 1a: FailureCode == TOPO_INVERTED_SINGLE_SIDED_WINDING"),
			TopoRep.FailureCode, FString(TEXT("TOPO_INVERTED_SINGLE_SIDED_WINDING")));

		// Negative control: valid front-facing open concave 90-deg quarter-cylinder cyclorama backdrop must NOT false-fire TOPO_INVERTED_SINGLE_SIDED_WINDING!
		TStrongObjectPtr<UStaticMesh> ConcaveBackdrop(NewObject<UStaticMesh>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), TEXT("ADO_W1_ConcaveCyclorama")),
			RF_Transient));
		ConcaveBackdrop->SetNumSourceModels(1);
		ConcaveBackdrop->GetSourceModel(0).BuildSettings.bRecomputeNormals = true;
		ConcaveBackdrop->GetStaticMaterials().Add(FStaticMaterial(CleanSingleSidedMat.Get(), TEXT("Mat")));
		{
			FMeshDescription* MD = ConcaveBackdrop->CreateMeshDescription(0);
			FStaticMeshAttributes SMA(*MD);
			SMA.Register();
			const FPolygonGroupID PG = MD->CreatePolygonGroup();
			SMA.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("Mat");
			auto VPos = MD->GetVertexPositions();
			auto IUV = SMA.GetVertexInstanceUVs();
			IUV.SetNumChannels(1);
			constexpr int32 ArcSegs = 12, ZSegs = 6;
			TArray<FVertexID> Grid;
			Grid.SetNum((ArcSegs + 1) * (ZSegs + 1));
			for (int32 iz = 0; iz <= ZSegs; ++iz)
			{
				const float Z = FMath::Lerp(0.0f, 120.0f, static_cast<float>(iz) / ZSegs);
				for (int32 ia = 0; ia <= ArcSegs; ++ia)
				{
					// Quarter-arc in +Y concavity facing toward (0,0,Z)
					const float Ang = FMath::Lerp(0.25f * PI, 0.75f * PI, static_cast<float>(ia) / ArcSegs);
					const FVertexID V = MD->CreateVertex();
					VPos[V] = FVector3f(80.0f * FMath::Cos(Ang), 80.0f * FMath::Sin(Ang), Z);
					Grid[iz * (ArcSegs + 1) + ia] = V;
				}
			}
			for (int32 iz = 0; iz < ZSegs; ++iz)
			{
				for (int32 ia = 0; ia < ArcSegs; ++ia)
				{
					const int32 A = iz * (ArcSegs + 1) + ia;
					const int32 B = iz * (ArcSegs + 1) + (ia + 1);
					const int32 C = (iz + 1) * (ArcSegs + 1) + (ia + 1);
					const int32 D = (iz + 1) * (ArcSegs + 1) + ia;
					auto Mk = [&](int32 Idx, const FVector2f& UV)
					{
						const FVertexInstanceID I = MD->CreateVertexInstance(Grid[Idx]);
						IUV.Set(I, 0, UV);
						return I;
					};
					// Inward-facing concave front normal toward camera at origin
					MD->CreateTriangle(PG, { Mk(A, FVector2f(0, 0)), Mk(B, FVector2f(1, 0)), Mk(C, FVector2f(1, 1)) });
					MD->CreateTriangle(PG, { Mk(A, FVector2f(0, 0)), Mk(C, FVector2f(1, 1)), Mk(D, FVector2f(0, 1)) });
				}
			}
			ConcaveBackdrop->CommitMeshDescription(0);
			ConcaveBackdrop->Build(true);
		}
		const FADOMeshTopologyAuditReport ConcaveRep = Sub->AuditMeshOrGarmentTopology(ConcaveBackdrop.Get());
		TestFalse(FString::Printf(TEXT("Case 1a negative control: Open concave cyclorama backdrop does NOT false-fire inverted winding (%s)"), *ConcaveRep.SummaryLog),
			ConcaveRep.bHasInvertedSingleSidedWinding);
	}

	// -------------------------------------------------------------------------
	// Case 1b, 1c & 1d (Item #1 + #6): 1-corner inverted normal, localized 8x8
	//   bilateral normal asymmetry patch, and SeamDiff global winding consensus
	// -------------------------------------------------------------------------
	{
		FPreviewScene::ConstructionValues CV;
		CV.SetTransactional(false);
		CV.SetCreatePhysicsScene(false);
		FPreviewScene Scene(CV);
		UWorld* World = Scene.GetWorld();
		if (TestNotNull(TEXT("Wave1 preview world valid"), World))
		{
			// 1b: 1-corner inverted shading normal + steep explicit ExpectedOutwardNormal
			TStrongObjectPtr<USkeletalMesh> OneFlipMesh = BuildCylinderSkelMesh(
				TEXT("ADO_W1_OneCornerFlip"), 100.0f, 135.0f, 14.0f, 11.0f,
				/*bLockAuthoredNormals=*/true, /*bInvertOneCornerNormal=*/true, /*bInvertInteriorRings=*/false);
			AActor* FlipHost = World->SpawnActor<AActor>();
			USkeletalMeshComponent* FlipComp = NewObject<USkeletalMeshComponent>(FlipHost, TEXT("OneFlipComp"));
			FlipComp->SetSkeletalMesh(OneFlipMesh.Get());
			FlipHost->SetRootComponent(FlipComp);
			FlipComp->RegisterComponent();

			const FVector FrontFocus(0.0, 11.0, 118.0);
			const FVector SteepUnderNormal = FVector(0.0, 0.34, -0.94).GetSafeNormal();
			const FADOMeshValidationStamp SteepStamp = Sub->RunMeshDataOptics(
				FlipComp, FrontFocus, SteepUnderNormal, 16.0f, TEXT(""), FVector::ZeroVector, FRotator::ZeroRotator, 35.0f, nullptr, 128);
			TestTrue(FString::Printf(TEXT("Case 1b: 1-corner 180-deg normal flip detected (GpuInvertedVertexNormalCount=%d)"), SteepStamp.GpuInvertedVertexNormalCount),
				SteepStamp.GpuInvertedVertexNormalCount >= 1);

			const FADOFourAngleMeshReport FourRep = Sub->RunMeshFourAngleDataOptics(
				FlipComp, FrontFocus, FVector(0.0, 1.0, 0.0), 16.0f, TEXT(""), TEXT(""), 35.0f, nullptr, 128);
			TestFalse(FString::Printf(TEXT("Case 1b: RunMeshFourAngleDataOptics fails on 1-corner inverted normal (%s)"), *FourRep.SummaryLog), FourRep.bPassed);
			TestEqual(TEXT("Case 1b: FailureCode == MESH_INVERTED_OR_STALE_SHADING_NORMALS"),
				FourRep.FailureCode, FString(TEXT("MESH_INVERTED_OR_STALE_SHADING_NORMALS")));
			TestTrue(TEXT("Case 1b: WorstInvertedVertexNormalCount >= 1"), FourRep.WorstInvertedVertexNormalCount >= 1);

			// 1c: Localized 8x8 bilateral shading-normal asymmetry patch on geometrically symmetric slab
			TStrongObjectPtr<UStaticMesh> PatchSlab(NewObject<UStaticMesh>(
				GetTransientPackage(),
				MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), TEXT("ADO_W1_LocalizedNormPatchSlab")),
				RF_Transient));
			PatchSlab->SetNumSourceModels(1);
			PatchSlab->GetSourceModel(0).BuildSettings.bRecomputeNormals = false;
			PatchSlab->GetSourceModel(0).BuildSettings.bRecomputeTangents = true;
			PatchSlab->GetStaticMaterials().Add(FStaticMaterial(CleanSingleSidedMat.Get(), TEXT("Mat")));
			{
				FMeshDescription* MD = PatchSlab->CreateMeshDescription(0);
				FStaticMeshAttributes SMA(*MD);
				SMA.Register();
				const FPolygonGroupID PG = MD->CreatePolygonGroup();
				SMA.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("Mat");
				auto VPos = MD->GetVertexPositions();
				auto INorm = SMA.GetVertexInstanceNormals();
				auto IUV = SMA.GetVertexInstanceUVs();
				IUV.SetNumChannels(1);
				constexpr int32 NX = 24, NZ = 24;
				TArray<FVertexID> Grid;
				TArray<FVector3f> GridN;
				Grid.SetNum((NX + 1) * (NZ + 1));
				GridN.SetNum((NX + 1) * (NZ + 1));
				for (int32 iz = 0; iz <= NZ; ++iz)
				{
					const float Z = FMath::Lerp(90.0f, 150.0f, static_cast<float>(iz) / NZ);
					for (int32 ix = 0; ix <= NX; ++ix)
					{
						const float X = FMath::Lerp(-20.0f, 20.0f, static_cast<float>(ix) / NX);
						const FVertexID V = MD->CreateVertex();
						VPos[V] = FVector3f(X, 10.0f, Z);
						Grid[iz * (NX + 1) + ix] = V;
						const bool bInBadLeftPatch = (X >= 4.0f && X <= 13.0f && Z >= 112.0f && Z <= 126.0f);
						GridN[iz * (NX + 1) + ix] = bInBadLeftPatch
							? FVector3f(0.76f, 0.65f, 0.0f).GetSafeNormal()
							: FVector3f(0.0f, 1.0f, 0.0f);
					}
				}
				for (int32 iz = 0; iz < NZ; ++iz)
				{
					for (int32 ix = 0; ix < NX; ++ix)
					{
						const int32 A = iz * (NX + 1) + ix;
						const int32 B = iz * (NX + 1) + (ix + 1);
						const int32 C = (iz + 1) * (NX + 1) + (ix + 1);
						const int32 D = (iz + 1) * (NX + 1) + ix;
						auto Mk = [&](int32 Idx, const FVector2f& UV)
						{
							const FVertexInstanceID I = MD->CreateVertexInstance(Grid[Idx]);
							INorm[I] = GridN[Idx];
							IUV.Set(I, 0, UV);
							return I;
						};
						// UE5 left-handed front-facing +Y normal: Cross(C-A, B-A) = (0, +dX*dZ, 0) -> (A, B, C) and (A, C, D)
						MD->CreateTriangle(PG, { Mk(A, FVector2f(0, 0)), Mk(B, FVector2f(1, 0)), Mk(C, FVector2f(1, 1)) });
						MD->CreateTriangle(PG, { Mk(A, FVector2f(0, 0)), Mk(C, FVector2f(1, 1)), Mk(D, FVector2f(0, 1)) });
					}
				}
				PatchSlab->CommitMeshDescription(0);
				PatchSlab->Build(true);
			}
			AActor* SlabActor = World->SpawnActor<AActor>();
			UStaticMeshComponent* SlabComp = NewObject<UStaticMeshComponent>(SlabActor, TEXT("LocalizedNormPatchComp"));
			SlabComp->SetStaticMesh(PatchSlab.Get());
			SlabComp->SetMaterial(0, CleanSingleSidedMat.Get());
			SlabActor->SetRootComponent(SlabComp);
			SlabComp->RegisterComponent();

			const FADOContourAndSymmetryReport SymRep = Sub->RunContourAndSymmetryDataOptics(SlabActor, 256);
			TestTrue(FString::Printf(TEXT("Case 1c: Slab geometry is depth-symmetric (P95=%.2f mm)"), SymRep.BilateralDepthAsymmetryP95Mm),
				SymRep.BilateralDepthAsymmetryP95Mm <= 1.5f);
			TestTrue(FString::Printf(TEXT("Case 1c: Localized 8x8 patch normal asymmetry > 18 deg (actual=%.1f deg, globalMean=%.1f deg)"),
				SymRep.MaxLocalizedNormalAsymmetryPatchDeg, SymRep.BilateralNormalAsymmetryMeanDeg),
				SymRep.MaxLocalizedNormalAsymmetryPatchDeg > 18.0f && SymRep.BilateralNormalAsymmetryMeanDeg < 15.0f);
			TestFalse(TEXT("Case 1c: bPass1VisualSanityClean == false on localized normal asymmetry patch"), SymRep.bPass1VisualSanityClean);
			bool bFoundNormPatchCode = false;
			for (const FString& Anom : SymRep.DetectedSanityAnomalies)
			{
				if (Anom.Contains(TEXT("LOCALIZED_SHADING_NORMAL_ASYMMETRY")))
				{
					bFoundNormPatchCode = true;
					break;
				}
			}
			TestTrue(TEXT("Case 1c: DetectedSanityAnomalies contains LOCALIZED_SHADING_NORMAL_ASYMMETRY"), bFoundNormPatchCode);

			// 1d: SeamDiff global winding consensus heals stale/inverted pre-morph interior normals without wiping custom authored Face normals,
			//     AND rebuilds attached UGroomBindingAsset targeting FaceMesh!
			TStrongObjectPtr<USkeletalMesh> StaleBodyMesh = BuildCylinderSkelMesh(
				TEXT("ADO_W1_StaleBody"), 95.0f, 135.0f, 13.0f, 10.5f,
				/*bLockAuthoredNormals=*/true, /*bInvertOneCornerNormal=*/false, /*bInvertInteriorRings=*/true);
			TStrongObjectPtr<USkeletalMesh> CleanFaceMesh = BuildCylinderSkelMesh(
				TEXT("ADO_W1_CleanFace"), 135.0f, 155.0f, 13.0f, 10.5f,
				/*bLockAuthoredNormals=*/true, /*bInvertOneCornerNormal=*/false, /*bInvertInteriorRings=*/false);
			// Author a distinctive custom upward-tilted top-ring normal on CleanFaceMesh (bRecomputeNormals == false) that must survive AutoFixModularCharacterSeams!
			FVertexInstanceID TopCustomInstID(INDEX_NONE);
			FVector3f ExpectedTopCustomNormal = FVector3f::ZeroVector;
			if (FMeshDescription* FaceEditMD = CleanFaceMesh->GetMeshDescription(0))
			{
				auto PosA = FaceEditMD->GetVertexPositions();
				auto NormA = FaceEditMD->VertexInstanceAttributes().GetAttributesRef<FVector3f>(MeshAttribute::VertexInstance::Normal);
				for (const FVertexInstanceID IID : FaceEditMD->VertexInstances().GetElementIDs())
				{
					const FVector3f P = PosA[FaceEditMD->GetVertexInstanceVertex(IID)];
					if (P.Z >= 154.5f && P.Y > 9.0f)
					{
						ExpectedTopCustomNormal = FVector3f(0.15f, 0.72f, 0.68f).GetSafeNormal();
						NormA[IID] = ExpectedTopCustomNormal;
						TopCustomInstID = IID;
						break;
					}
				}
				CleanFaceMesh->CommitMeshDescription(0);
				CleanFaceMesh->Build();
				FAssetCompilingManager::Get().FinishAllCompilation();
			}

			AActor* ModActor = World->SpawnActor<AActor>();
			USkeletalMeshComponent* ModBodyComp = NewObject<USkeletalMeshComponent>(ModActor, TEXT("ModBodyComp"));
			ModBodyComp->SetSkeletalMesh(StaleBodyMesh.Get());
			ModActor->SetRootComponent(ModBodyComp);
			ModBodyComp->RegisterComponent();
			USkeletalMeshComponent* ModFaceComp = NewObject<USkeletalMeshComponent>(ModActor, TEXT("ModFaceComp"));
			ModFaceComp->SetSkeletalMesh(CleanFaceMesh.Get());
			ModFaceComp->SetupAttachment(ModBodyComp);
			ModFaceComp->RegisterComponent();

			UClass* ModGroomCompClass = FindObject<UClass>(nullptr, TEXT("/Script/HairStrandsCore.GroomComponent"));
			UClass* ModGroomBindingClass = FindObject<UClass>(nullptr, TEXT("/Script/HairStrandsCore.GroomBindingAsset"));
			TStrongObjectPtr<UObject> AttachedBinding;
			if (ModGroomCompClass && ModGroomBindingClass)
			{
				AttachedBinding.Reset(NewObject<UObject>(
					GetTransientPackage(), ModGroomBindingClass,
					MakeUniqueObjectName(GetTransientPackage(), ModGroomBindingClass, TEXT("ADO_W1_FaceAttachedBinding")),
					RF_Transient));
				if (const FObjectPropertyBase* TgtP = CastField<FObjectPropertyBase>(ModGroomBindingClass->FindPropertyByName(TEXT("TargetSkeletalMesh"))))
				{
					TgtP->SetObjectPropertyValue_InContainer(AttachedBinding.Get(), CleanFaceMesh.Get());
				}
				UPrimitiveComponent* AttachedGroomComp = NewObject<UPrimitiveComponent>(ModActor, ModGroomCompClass, TEXT("AttachedFaceGroom"));
				if (const FObjectPropertyBase* BindP = CastField<FObjectPropertyBase>(ModGroomCompClass->FindPropertyByName(TEXT("BindingAsset"))))
				{
					BindP->SetObjectPropertyValue_InContainer(AttachedGroomComp, AttachedBinding.Get());
				}
				AttachedGroomComp->SetupAttachment(ModFaceComp);
				AttachedGroomComp->RegisterComponent();
			}

			const FADOFourAngleMeshReport BeforeBody4 = Sub->RunMeshFourAngleDataOptics(
				ModBodyComp, FVector(0.0, 10.5, 110.0), FVector(0.0, 1.0, 0.0), 9.5f, TEXT(""), TEXT(""), 35.0f, nullptr, 128);
			TestTrue(TEXT("Case 1d: Pre-fix BodyMesh has inverted interior normals"), BeforeBody4.WorstInvertedVertexNormalCount > 0);

			const FADOModularSeamFixReport SeamFix = Sub->AutoFixModularCharacterSeams(ModBodyComp, ModFaceComp);
			TestTrue(FString::Printf(TEXT("Case 1d: AutoFixModularCharacterSeams succeeds (%s)"), *SeamFix.SummaryLog), SeamFix.bSuccess);
			if (AttachedBinding.IsValid())
			{
				TestEqual(TEXT("Case 1d: AutoFixModularCharacterSeams detects and rebuilds attached UGroomBindingAsset"),
					SeamFix.RebuiltGroomBindingCount, 1);
			}
			if (TopCustomInstID.GetValue() != INDEX_NONE)
			{
				if (const FMeshDescription* PostFaceMD = CleanFaceMesh->GetMeshDescription(0))
				{
					const auto PostNormA = PostFaceMD->VertexInstanceAttributes().GetAttributesRef<FVector3f>(MeshAttribute::VertexInstance::Normal);
					if (PostNormA.IsValid() && PostFaceMD->IsVertexInstanceValid(TopCustomInstID))
					{
						TestTrue(TEXT("Case 1d: Custom non-inverted authored FaceMesh top-ring normal preserved untouched"),
							FVector3f::DotProduct(PostNormA[TopCustomInstID].GetSafeNormal(), ExpectedTopCustomNormal) > 0.99f);
					}
				}
			}

			const FADOFourAngleMeshReport AfterBody4 = Sub->RunMeshFourAngleDataOptics(
				ModBodyComp, FVector(0.0, 10.5, 110.0), FVector(0.0, 1.0, 0.0), 9.5f, TEXT(""), TEXT(""), 35.0f, nullptr, 128);
			TestEqual(FString::Printf(TEXT("Case 1d: Post-fix BodyMesh interior normals rebuilt smoothly (WorstInverted=%d; %s)"),
				AfterBody4.WorstInvertedVertexNormalCount, *AfterBody4.SummaryLog),
				AfterBody4.WorstInvertedVertexNormalCount, 0);
		}
	}

	// -------------------------------------------------------------------------
	// Case 2 (Item #2): Groom SampleCount == 0 && GlobalInterpolation RDG crash guard
	//                   across Groom, SceneHazards, and Path 2 AutoFix (incl. !bVisible LODs)
	// -------------------------------------------------------------------------
	if (UClass* GroomCompClass = FindObject<UClass>(nullptr, TEXT("/Script/HairStrandsCore.GroomComponent")))
	{
		UClass* GroomAssetClass = FindObject<UClass>(nullptr, TEXT("/Script/HairStrandsCore.GroomAsset"));
		UClass* GroomBindingClass = FindObject<UClass>(nullptr, TEXT("/Script/HairStrandsCore.GroomBindingAsset"));
		if (GroomAssetClass && GroomBindingClass)
		{
			TStrongObjectPtr<USkeletalMesh> HeadMesh = BuildCylinderSkelMesh(
				TEXT("ADO_W1_GroomHead"), 135.0f, 155.0f, 10.0f, 10.0f, false, false, false);
			TStrongObjectPtr<UObject> GroomAssetObj(NewObject<UObject>(
				GetTransientPackage(), GroomAssetClass,
				MakeUniqueObjectName(GetTransientPackage(), GroomAssetClass, TEXT("ADO_W1_ZeroRbfGroomAsset")),
				RF_Transient));
			TStrongObjectPtr<UObject> BindingObj(NewObject<UObject>(
				GetTransientPackage(), GroomBindingClass,
				MakeUniqueObjectName(GetTransientPackage(), GroomBindingClass, TEXT("ADO_W1_ZeroRbfBinding")),
				RF_Transient));

			// Configure UGroomAsset: EnableGlobalInterpolation = true, 1 HairGroupsInterpolation entry, 1 HairGroupsLOD entry with 2 LODs (LOD1 !bVisible)
			if (FBoolProperty* GlobProp = FindFProperty<FBoolProperty>(GroomAssetClass, TEXT("EnableGlobalInterpolation")))
			{
				GlobProp->SetPropertyValue_InContainer(GroomAssetObj.Get(), true);
			}
			if (const FArrayProperty* InterpArr = CastField<FArrayProperty>(GroomAssetClass->FindPropertyByName(TEXT("HairGroupsInterpolation"))))
			{
				FScriptArrayHelper Helper(InterpArr, InterpArr->ContainerPtrToValuePtr<void>(GroomAssetObj.Get()));
				Helper.AddValue();
			}
			if (const FArrayProperty* LodGroupsProp = CastField<FArrayProperty>(GroomAssetClass->FindPropertyByName(TEXT("HairGroupsLOD"))))
			{
				const FStructProperty* LodGroupStruct = CastField<FStructProperty>(LodGroupsProp->Inner);
				const FArrayProperty* LodsArrProp = (LodGroupStruct && LodGroupStruct->Struct)
					? CastField<FArrayProperty>(LodGroupStruct->Struct->FindPropertyByName(TEXT("LODs")))
					: nullptr;
				const FStructProperty* LodStruct = LodsArrProp ? CastField<FStructProperty>(LodsArrProp->Inner) : nullptr;
				const FBoolProperty* VisProp = (LodStruct && LodStruct->Struct)
					? CastField<FBoolProperty>(LodStruct->Struct->FindPropertyByName(TEXT("bVisible")))
					: nullptr;
				FScriptArrayHelper GroupHelper(LodGroupsProp, LodGroupsProp->ContainerPtrToValuePtr<void>(GroomAssetObj.Get()));
				const int32 GIdx = GroupHelper.AddValue();
				if (LodsArrProp)
				{
					FScriptArrayHelper LodsHelper(LodsArrProp, LodsArrProp->ContainerPtrToValuePtr<void>(GroupHelper.GetRawPtr(GIdx)));
					const int32 L0 = LodsHelper.AddValue();
					const int32 L1 = LodsHelper.AddValue();
					if (VisProp)
					{
						VisProp->SetPropertyValue_InContainer(LodsHelper.GetRawPtr(L0), true);
						VisProp->SetPropertyValue_InContainer(LodsHelper.GetRawPtr(L1), false); // !bVisible LOD must still be audited & fixed!
					}
				}
			}

			// Configure UGroomBindingAsset: GroomBindingType = EGroomBindingMeshType::SkeletalMesh (0), Groom = GroomAssetObj, TargetSkeletalMesh = HeadMesh, NumInterpolationPoints = 0
			if (const FProperty* TypeProp = GroomBindingClass->FindPropertyByName(TEXT("GroomBindingType")))
			{
				if (const FEnumProperty* EnumP = CastField<FEnumProperty>(TypeProp))
				{
					EnumP->GetUnderlyingProperty()->SetIntPropertyValue(EnumP->ContainerPtrToValuePtr<void>(BindingObj.Get()), static_cast<int64>(0));
				}
				else if (const FByteProperty* ByteP = CastField<FByteProperty>(TypeProp))
				{
					ByteP->SetPropertyValue_InContainer(BindingObj.Get(), 0);
				}
			}
			if (const FObjectPropertyBase* GroomObjProp = CastField<FObjectPropertyBase>(GroomBindingClass->FindPropertyByName(TEXT("Groom"))))
			{
				GroomObjProp->SetObjectPropertyValue_InContainer(BindingObj.Get(), GroomAssetObj.Get());
			}
			if (const FObjectPropertyBase* TargetSkelProp = CastField<FObjectPropertyBase>(GroomBindingClass->FindPropertyByName(TEXT("TargetSkeletalMesh"))))
			{
				TargetSkelProp->SetObjectPropertyValue_InContainer(BindingObj.Get(), HeadMesh.Get());
			}
			if (const FIntProperty* NumPtsProp = FindFProperty<FIntProperty>(GroomBindingClass, TEXT("NumInterpolationPoints")))
			{
				NumPtsProp->SetPropertyValue_InContainer(BindingObj.Get(), 0);
			}

			FPreviewScene::ConstructionValues GroomCV;
			GroomCV.SetTransactional(false);
			GroomCV.SetCreatePhysicsScene(false);
			FPreviewScene GroomScene(GroomCV);
			UWorld* GroomWorld = GroomScene.GetWorld();
			if (TestNotNull(TEXT("Case 2 Groom preview world valid"), GroomWorld))
			{
				AActor* GroomHost = GroomWorld->SpawnActor<AActor>();
				USkeletalMeshComponent* HeadComp = NewObject<USkeletalMeshComponent>(GroomHost, TEXT("HeadComp"));
				HeadComp->SetSkeletalMesh(HeadMesh.Get());
				GroomHost->SetRootComponent(HeadComp);
				HeadComp->RegisterComponent();

				UPrimitiveComponent* GroomComp = NewObject<UPrimitiveComponent>(GroomHost, GroomCompClass, TEXT("ZeroRbfGroomComp"));
				if (const FObjectPropertyBase* CompGroomProp = CastField<FObjectPropertyBase>(GroomCompClass->FindPropertyByName(TEXT("GroomAsset"))))
				{
					CompGroomProp->SetObjectPropertyValue_InContainer(GroomComp, GroomAssetObj.Get());
				}
				if (const FObjectPropertyBase* CompBindProp = CastField<FObjectPropertyBase>(GroomCompClass->FindPropertyByName(TEXT("BindingAsset"))))
				{
					CompBindProp->SetObjectPropertyValue_InContainer(GroomComp, BindingObj.Get());
				}
				GroomComp->SetupAttachment(HeadComp);
				GroomHost->AddInstanceComponent(GroomComp);
				// Do NOT register GroomComp with D3D12 scene proxy while zero-RBF GlobalInterpolation is active (that's the exact UE 5.9 RDG crash hazard!)

				const FADOLumenLightingHazardsReport SceneHaz = Sub->AuditLumenAndRayTracingSceneHazards(GroomHost);
				TestEqual(FString::Printf(TEXT("Case 2: SceneHazards detects GroomZeroRbfGlobalInterpCrashComponentCount == 1 (%s)"), *SceneHaz.SummaryLog),
					SceneHaz.GroomZeroRbfGlobalInterpCrashComponentCount, 1);
				TestTrue(TEXT("Case 2: SceneHazards emits GROOM_GLOBAL_INTERP_ZERO_RBF_RDG_CRASH_HAZARD"),
					SceneHaz.FailureCodes.Contains(TEXT("GROOM_GLOBAL_INTERP_ZERO_RBF_RDG_CRASH_HAZARD")));

				if (ADO_NS::IsGroomBackendAvailable())
				{
					const FString GroomStripPath = FPaths::Combine(TempDir, TEXT("zero_rbf_groom.png"));
					const FADOGroomValidationReport GroomRep = Sub->InspectGroomDataOptics(GroomComp, nullptr, 128, GroomStripPath);
					TestFalse(FString::Printf(TEXT("Case 2: InspectGroomDataOptics fails closed without crashing D3D12 RDG (%s)"), *GroomRep.SummaryLog),
						GroomRep.bPassed);
					TestTrue(TEXT("Case 2: InspectGroomDataOptics emits GROOM_GLOBAL_INTERP_ZERO_RBF_RDG_CRASH_HAZARD"),
						GroomRep.FailureCodes.Contains(TEXT("GROOM_GLOBAL_INTERP_ZERO_RBF_RDG_CRASH_HAZARD")));

					const FADOGroomBindingAuditReport BindRep = Sub->AuditGroomCardBindingAndRbfHealth(GroomComp, 4.0f, 0.5f, GroomStripPath, 128);
					TestFalse(TEXT("Case 2: AuditGroomCardBindingAndRbfHealth fails closed on zero-RBF hazard"), BindRep.bPassed);
					TestTrue(TEXT("Case 2: AuditGroomCardBindingAndRbfHealth emits GROOM_GLOBAL_INTERP_ZERO_RBF_RDG_CRASH_HAZARD"),
						BindRep.FailureCodes.Contains(TEXT("GROOM_GLOBAL_INTERP_ZERO_RBF_RDG_CRASH_HAZARD")));

					// Path 2 AutoFix must clear GlobalInterpolation across ALL LODs (including LOD1 !bVisible)
					const FADOGroomBindingAutoFixReport FixGroom = Sub->AutoFixMetaHumanMediumGroomCardBinding(GroomComp, false, true, false, false);
					TestTrue(FString::Printf(TEXT("Case 2: Path 2 AutoFix succeeds (%s)"), *FixGroom.SummaryLog),
						FixGroom.bSuccess && FixGroom.bDisabledGlobalInterpFallback);

					const FADOLumenLightingHazardsReport AfterHaz = Sub->AuditLumenAndRayTracingSceneHazards(GroomHost);
					TestEqual(FString::Printf(TEXT("Case 2: After Path 2 AutoFix, GroomZeroRbfGlobalInterpCrashComponentCount == 0 (%s)"), *AfterHaz.SummaryLog),
						AfterHaz.GroomZeroRbfGlobalInterpCrashComponentCount, 0);
				}
			}
		}
	}

	// -------------------------------------------------------------------------
	// Case 3 & 5 (Items #3 & #5): Bound cloth helper for RunClothSettleDeltaOptics
	//   non-destructive preservation + FMeshToMeshVertData caustic/normal/pin/leak audits
	// -------------------------------------------------------------------------
	{
		auto BuildBoundClothSkelMesh = [&](const FString& Name) -> TStrongObjectPtr<USkeletalMesh>
		{
			TStrongObjectPtr<USkeletalMesh> Mesh = BuildCylinderSkelMesh(Name, 80.0f, 134.0f, 15.0f, 12.0f, false, false, false);
			UClothingAssetCommon* Cloth = NewObject<UClothingAssetCommon>(
				Mesh.Get(),
				MakeUniqueObjectName(Mesh.Get(), UClothingAssetCommon::StaticClass(), FName(*(Name + TEXT("_Cloth")))),
				RF_Transient);
			if (FStructProperty* GuidProp = FindFProperty<FStructProperty>(Cloth->GetClass(), TEXT("AssetGuid")))
			{
				const FGuid NewGuid = FGuid::NewGuid();
				GuidProp->CopyCompleteValue_InContainer(Cloth, &NewGuid);
			}
			Cloth->UsedBoneNames = { FName(TEXT("clavicle_l")), FName(TEXT("spine_03")), FName(TEXT("pelvis")) };
			Cloth->UsedBoneIndices = { 5, 2, 1 };

			FClothLODDataCommon& LodData = Cloth->LodData.AddDefaulted_GetRef();
			FClothPhysicalMeshData& Phys = LodData.PhysicalMeshData;
			constexpr int32 SRings = 10, SSegs = 20;
			TArray<float> MaxDistVals;
			for (int32 r = 0; r <= SRings; ++r)
			{
				const float T = static_cast<float>(r) / static_cast<float>(SRings);
				const float Z = FMath::Lerp(80.0f, 134.0f, T);
				const bool bPinned = (r == SRings);
				FClothVertBoneData BD;
				BD.NumInfluences = 1;
				BD.BoneIndices[0] = bPinned ? 0 : ((Z >= 108.0f) ? 1 : 2);
				BD.BoneWeights[0] = 1.0f;
				for (int32 s = 0; s < SSegs; ++s)
				{
					const float Ang = (2.0f * PI * static_cast<float>(s)) / static_cast<float>(SSegs);
					const float CosA = FMath::Cos(Ang), SinA = FMath::Sin(Ang);
					Phys.Vertices.Add(FVector3f(15.0f * CosA, 12.0f * SinA, Z));
					Phys.Normals.Add(FVector3f(CosA, SinA, 0.0f).GetSafeNormal());
					Phys.BoneData.Add(BD);
					MaxDistVals.Add(bPinned ? 0.0f : 25.0f);
				}
			}
			for (int32 r = 0; r < SRings; ++r)
			{
				for (int32 s = 0; s < SSegs; ++s)
				{
					const int32 ns = (s + 1) % SSegs;
					const uint32 A = static_cast<uint32>(r * SSegs + s), B = static_cast<uint32>(r * SSegs + ns);
					const uint32 C = static_cast<uint32>((r + 1) * SSegs + ns), D = static_cast<uint32>((r + 1) * SSegs + s);
					Phys.Indices.Add(A); Phys.Indices.Add(C); Phys.Indices.Add(B);
					Phys.Indices.Add(A); Phys.Indices.Add(D); Phys.Indices.Add(C);
				}
			}
			Phys.AddWeightMap(EWeightMapTargetCommon::MaxDistance).Values = MoveTemp(MaxDistVals);
			Mesh->AddClothingAsset(Cloth);
			{
				FScopedSkeletalMeshPostEditChange ScopedPostEdit(Mesh.Get());
				const bool bBound = Cloth->BindToSkeletalMesh(Mesh.Get(), 0, 0, 0);
				TestTrue(FString::Printf(TEXT("%s: BindToSkeletalMesh succeeded"), *Name), bBound);
				if (bBound && Mesh->GetImportedModel() && Mesh->GetImportedModel()->LODModels.Num() > 0 &&
					Mesh->GetImportedModel()->LODModels[0].Sections.Num() > 0)
				{
					FSkeletalMeshLODModel& Lod0 = Mesh->GetImportedModel()->LODModels[0];
					const FSkelMeshSection& Sec0 = Lod0.Sections[0];
					FSkelMeshSourceSectionUserData& UserData = Lod0.UserSectionsData.FindOrAdd(Sec0.OriginalDataSectionIndex);
					UserData.CorrespondClothAssetIndex = Sec0.CorrespondClothAssetIndex;
					UserData.ClothingData = Sec0.ClothingData;
				}
			}
			FAssetCompilingManager::Get().FinishAllCompilation();
			return Mesh;
		};

		// Case 3: RunClothSettleDeltaOptics preserves active cloth sim state on exit
		{
			FPreviewScene::ConstructionValues CV;
			CV.SetTransactional(false);
			CV.SetCreatePhysicsScene(true);
			FPreviewScene Scene(CV);
			UWorld* World = Scene.GetWorld();
			if (TestNotNull(TEXT("Case 3 cloth settle world valid"), World))
			{
				TStrongObjectPtr<USkeletalMesh> BodyMesh = BuildCylinderSkelMesh(TEXT("ADO_W1_SettleBody"), 70.0f, 140.0f, 14.0f, 11.0f, false, false, false);
				TStrongObjectPtr<USkeletalMesh> ClothMesh = BuildBoundClothSkelMesh(TEXT("ADO_W1_SettleCloth"));
				AActor* Host = World->SpawnActor<AActor>();
				USkeletalMeshComponent* BodyComp = NewObject<USkeletalMeshComponent>(Host, TEXT("SettleBodyComp"));
				BodyComp->SetSkeletalMesh(BodyMesh.Get());
				Host->SetRootComponent(BodyComp);
				BodyComp->RegisterComponent();

				USkeletalMeshComponent* ClothComp = NewObject<USkeletalMeshComponent>(Host, TEXT("SettleClothComp"));
				ClothComp->SetSkeletalMesh(ClothMesh.Get());
				ClothComp->SetupAttachment(BodyComp);
				ClothComp->bDisableClothSimulation = false;
				ClothComp->SetUpdateClothInEditor(true);
				ClothComp->RegisterComponent();
				ClothComp->RecreateClothingActors();

				const FADOClothSettleDeltaReport SettleRep = Sub->RunClothSettleDeltaOptics(BodyComp, ClothComp, 6, 0.0166667f);
				TestFalse(FString::Printf(TEXT("Case 3: Already-active ClothComp retains bDisableClothSimulation == false after RunClothSettleDeltaOptics (%s)"),
					*SettleRep.SummaryLog), ClothComp->bDisableClothSimulation);
			}
		}

		// Case 5a: Caustic FMeshToMeshVertData barycentrics (+145, -98, -46) -> CLOTH_CAUSTIC_MESH_TO_MESH_BARYCENTRICS
		{
			TStrongObjectPtr<USkeletalMesh> CausticMesh = BuildBoundClothSkelMesh(TEXT("ADO_W1_CausticCloth"));
			if (FSkeletalMeshRenderData* RD = CausticMesh->GetResourceForRendering();
				RD && RD->LODRenderData.Num() > 0 && RD->LODRenderData[0].RenderSections.Num() > 0 &&
				RD->LODRenderData[0].RenderSections[0].ClothMappingDataLODs.Num() > 0 &&
				RD->LODRenderData[0].RenderSections[0].ClothMappingDataLODs[0].Num() > 0)
			{
				RD->LODRenderData[0].RenderSections[0].ClothMappingDataLODs[0][0].PositionBaryCoordsAndDist = FVector4f(145.0f, -98.0f, -46.0f, 0.0f);
			}
			const FADOClothSolverOpticsReport CausticRep = Sub->AuditClothSolverAndSubClothSlip(CausticMesh.Get());
			TestFalse(TEXT("Case 5a: Caustic FMeshToMeshVertData fails audit"), CausticRep.bPassed);
			TestTrue(TEXT("Case 5a: CausticMappingVertexCount >= 1"), CausticRep.CausticMappingVertexCount >= 1);
			TestTrue(TEXT("Case 5a: Emits CLOTH_CAUSTIC_MESH_TO_MESH_BARYCENTRICS"),
				CausticRep.FailureCodes.Contains(TEXT("CLOTH_CAUSTIC_MESH_TO_MESH_BARYCENTRICS")));
		}

		// Case 5b: Inverted +OutwardSimTriN NormalBaryCoordsAndDist & isolated 0xFFFF static pin
		{
			TStrongObjectPtr<USkeletalMesh> InvNormMesh = BuildBoundClothSkelMesh(TEXT("ADO_W1_InvNormAndPinCloth"));
			if (FSkeletalMeshRenderData* RD = InvNormMesh->GetResourceForRendering();
				RD && RD->LODRenderData.Num() > 0 && RD->LODRenderData[0].RenderSections.Num() > 0 &&
				RD->LODRenderData[0].RenderSections[0].ClothMappingDataLODs.Num() > 0)
			{
				TArray<FMeshToMeshVertData>& Map0 = RD->LODRenderData[0].RenderSections[0].ClothMappingDataLODs[0];
				// Invert normal offset sign (+0.55f in UE 5.9's -SimTriN basis evaluates along -OutwardSimTriN -> 180-deg normal flip!)
				for (int32 i = 0; i < FMath::Min(Map0.Num(), 64); ++i)
				{
					Map0[i].PositionBaryCoordsAndDist.W = 0.0f;
					Map0[i].NormalBaryCoordsAndDist = FVector4f(
						Map0[i].PositionBaryCoordsAndDist.X,
						Map0[i].PositionBaryCoordsAndDist.Y,
						Map0[i].PositionBaryCoordsAndDist.Z,
						+0.55f);
				}
				// Isolate 1 interior dynamic vertex (middle ring) with 0xFFFF static pin sentinel
				const int32 MidVert = Map0.Num() / 2;
				if (Map0.IsValidIndex(MidVert))
				{
					Map0[MidVert].SourceMeshVertIndices[3] = 0xFFFF;
				}
			}
			const FADOClothSolverOpticsReport MapRep = Sub->AuditClothSolverAndSubClothSlip(InvNormMesh.Get());
			TestFalse(FString::Printf(TEXT("Case 5b: Inverted mapping normal + isolated 0xFFFF pin fails (%s)"), *MapRep.SummaryLog), MapRep.bPassed);
			TestTrue(TEXT("Case 5b: InvertedMappingNormalVertexCount >= 16"), MapRep.InvertedMappingNormalVertexCount >= 16);
			TestTrue(TEXT("Case 5b: Emits CLOTH_MAPPING_INVERTED_SIM_NORMAL_SIGN"),
				MapRep.FailureCodes.Contains(TEXT("CLOTH_MAPPING_INVERTED_SIM_NORMAL_SIGN")));
			TestTrue(TEXT("Case 5b: IsolatedStaticPinVertexCount >= 1"), MapRep.IsolatedStaticPinVertexCount >= 1);
			TestTrue(TEXT("Case 5b: Emits CLOTH_MAPPING_ISOLATED_STATIC_PIN_PUCKER"),
				MapRep.FailureCodes.Contains(TEXT("CLOTH_MAPPING_ISOLATED_STATIC_PIN_PUCKER")));

			// Case 5c: Hidden cloth component still simulating -> CLOTH_HIDDEN_COMPONENT_SIMULATING_LEAK
			FPreviewScene::ConstructionValues CV;
			CV.SetTransactional(false);
			CV.SetCreatePhysicsScene(false);
			FPreviewScene Scene(CV);
			if (UWorld* World = Scene.GetWorld())
			{
				TStrongObjectPtr<USkeletalMesh> HiddenClothMesh = BuildBoundClothSkelMesh(TEXT("ADO_W1_HiddenSimLeakCloth"));
				AActor* HiddenHost = World->SpawnActor<AActor>();
				USkeletalMeshComponent* HiddenClothComp = NewObject<USkeletalMeshComponent>(HiddenHost, TEXT("HiddenSimClothComp"));
				HiddenClothComp->SetSkeletalMesh(HiddenClothMesh.Get());
				HiddenClothComp->SetVisibility(false);
				HiddenClothComp->SetHiddenInGame(true);
				HiddenClothComp->bDisableClothSimulation = false;
				HiddenHost->SetRootComponent(HiddenClothComp);
				HiddenClothComp->RegisterComponent();

				const FADOClothSolverOpticsReport LeakRep = Sub->AuditClothSolverAndSubClothSlip(HiddenClothComp);
				TestTrue(FString::Printf(TEXT("Case 5c: Hidden unsuspended cloth component flags bHiddenComponentSimulatingLeak (%s)"), *LeakRep.SummaryLog),
					LeakRep.bHiddenComponentSimulatingLeak);
				TestTrue(TEXT("Case 5c: Emits CLOTH_HIDDEN_COMPONENT_SIMULATING_LEAK"),
					LeakRep.FailureCodes.Contains(TEXT("CLOTH_HIDDEN_COMPONENT_SIMULATING_LEAK")));
			}
		}
	}

	// -------------------------------------------------------------------------
	// Case 4 (Item #4): PhysicsAssetOptics UE 5.9 FTaperedCapsule guillotine
	//   truncation, active UMorphTarget skin evaluation, and Frame-0 garment traps
	// -------------------------------------------------------------------------
	{
		TStrongObjectPtr<USkeletalMesh> BodyMesh = BuildCylinderSkelMesh(
			TEXT("ADO_W1_PABody"), 95.0f, 134.0f, 12.0f, 12.0f, false, false, false);

		// 4a: Guillotine tapered capsule (Length = 2.0 cm < 1.15 * |8.0 - 2.0| = 6.9 cm) leaves lower skin uncovered!
		{
			TStrongObjectPtr<UPhysicsAsset> GuillotinePA(NewObject<UPhysicsAsset>(
				GetTransientPackage(),
				MakeUniqueObjectName(GetTransientPackage(), UPhysicsAsset::StaticClass(), TEXT("ADO_W1_GuillotinePA")),
				RF_Transient));
			USkeletalBodySetup* BS = NewObject<USkeletalBodySetup>(GuillotinePA.Get(), NAME_None, RF_Transient);
			BS->BoneName = TEXT("spine_03"); // bone at (0, 0, 122)
			FKTaperedCapsuleElem TC;
			TC.Center = FVector(0.0, 0.0, 0.0);
			TC.Rotation = FRotator::ZeroRotator;
			TC.Length = 2.0f;
			TC.Radius0 = 12.5f; // Top at Z=123
			TC.Radius1 = 3.0f;  // Bottom at Z=121 -> guillotined below Z=121 so torso cylinder (R=12 at Z=95..120) is uncovered!
			BS->AggGeom.TaperedCapsuleElems.Add(TC);
			GuillotinePA->SkeletalBodySetups.Add(BS);
			GuillotinePA->UpdateBodySetupIndexMap();

			const FADOPhysicsAssetOpticsReport GRep = Sub->AuditPhysicsAssetColliders(
				BodyMesh.Get(), GuillotinePA.Get(), nullptr, nullptr, 0, 5, 25.0f, 20.0f);
			TestFalse(FString::Printf(TEXT("Case 4a: Guillotine tapered capsule fails audit (%s)"), *GRep.SummaryLog), GRep.bPassed);
			TestEqual(TEXT("Case 4a: GuillotineTruncatedTaperedCapsuleCount == 1"), GRep.GuillotineTruncatedTaperedCapsuleCount, 1);
			TestTrue(TEXT("Case 4a: Emits COLLIDER_TAPERED_CAPSULE_GUILLOTINE_TRUNCATION"),
				GRep.FailureCodes.Contains(TEXT("COLLIDER_TAPERED_CAPSULE_GUILLOTINE_TRUNCATION")));
			TestTrue(TEXT("Case 4a: Exact UE 5.9 FTaperedCapsule::PhiWithNormal catches uncovered lower skin"),
				GRep.UncoveredSkinVertexCount > 0 && GRep.FailureCodes.Contains(TEXT("COLLIDER_UNCOVERED_LIMB_GAP")));
		}

		// 4b: Active UMorphTarget expanding front chest +5.0 cm past collider
		{
			TStrongObjectPtr<UPhysicsAsset> CleanChestPA(NewObject<UPhysicsAsset>(
				GetTransientPackage(),
				MakeUniqueObjectName(GetTransientPackage(), UPhysicsAsset::StaticClass(), TEXT("ADO_W1_MorphChestPA")),
				RF_Transient));
			USkeletalBodySetup* BS = NewObject<USkeletalBodySetup>(CleanChestPA.Get(), NAME_None, RF_Transient);
			BS->BoneName = TEXT("spine_03"); // (0, 0, 122)
			FKSphylElem TorsoCap;
			TorsoCap.Center = FVector(0.0, 0.0, -7.5); // Z = 114.5
			TorsoCap.Rotation = FRotator::ZeroRotator;
			TorsoCap.Radius = 12.6f; // +6 mm over 12.0 cm rest cylinder -> clean PASS at morph=0!
			TorsoCap.Length = 39.0f;
			BS->AggGeom.SphylElems.Add(TorsoCap);
			CleanChestPA->SkeletalBodySetups.Add(BS);
			CleanChestPA->UpdateBodySetupIndexMap();

			// Register "ExtraLargeBust" UMorphTarget pushing front +Y chest vertices outward +5.0 cm (50 mm uncovered!)
			UMorphTarget* BustMorph = NewObject<UMorphTarget>(BodyMesh.Get(), TEXT("ExtraLargeBust"), RF_Transient);
			if (const FSkeletalMeshRenderData* RD = BodyMesh->GetResourceForRendering();
				RD && RD->LODRenderData.Num() > 0 &&
				BodyMesh->GetImportedModel() && BodyMesh->GetImportedModel()->LODModels.Num() > 0)
			{
				const FPositionVertexBuffer& PosVB = RD->LODRenderData[0].StaticVertexBuffers.PositionVertexBuffer;
				TArray<FMorphTargetDelta> Deltas;
				for (uint32 v = 0; v < PosVB.GetNumVertices(); ++v)
				{
					const FVector3f P = PosVB.VertexPosition(v);
					if (P.Y > 6.0f && P.Z >= 112.0f && P.Z <= 128.0f)
					{
						FMorphTargetDelta D;
						D.SourceIdx = v;
						D.PositionDelta = FVector3f(0.0f, 5.0f, 0.0f);
						D.TangentZDelta = FVector3f::ZeroVector;
						Deltas.Add(D);
					}
				}
				BustMorph->PopulateDeltas(Deltas, 0, BodyMesh->GetImportedModel()->LODModels[0].Sections);
				// Pass bInvalidateRenderData=false so UE 5.9 FFinishBuildMorphTargetData::ApplyEditorData (MorphTarget.cpp:616) does not wipe runtime GetMorphTargets()!
				BodyMesh->RegisterMorphTarget(BustMorph, /*bInvalidateRenderData=*/false);
				BodyMesh->InitMorphTargets();
			}

			FPreviewScene::ConstructionValues CV;
			CV.SetTransactional(false);
			CV.SetCreatePhysicsScene(false);
			FPreviewScene Scene(CV);
			if (UWorld* World = Scene.GetWorld())
			{
				AActor* Host = World->SpawnActor<AActor>();
				USkeletalMeshComponent* Comp = NewObject<USkeletalMeshComponent>(Host, TEXT("MorphBodyComp"));
				Comp->SetSkeletalMesh(BodyMesh.Get());
				Host->SetRootComponent(Comp);
				Comp->RegisterComponent();

				const FADOPhysicsAssetOpticsReport BaseRep = Sub->AuditPhysicsAssetColliders(Comp, CleanChestPA.Get(), nullptr, nullptr, 0, 5, 20.0f, 20.0f);
				TestTrue(FString::Printf(TEXT("Case 4b: Unmorphed body passes CleanChestPA (%s)"), *BaseRep.SummaryLog), BaseRep.bPassed);
				TestFalse(TEXT("Case 4b: bAppliedActiveMorphTargets == false when weight is 0"), BaseRep.bAppliedActiveMorphTargets);

				Comp->SetMorphTarget(TEXT("ExtraLargeBust"), 1.0f);
				const FADOPhysicsAssetOpticsReport MorphRep = Sub->AuditPhysicsAssetColliders(Comp, CleanChestPA.Get(), nullptr, nullptr, 0, 5, 20.0f, 20.0f);
				TestTrue(TEXT("Case 4b: bAppliedActiveMorphTargets == true when ExtraLargeBust=1.0"), MorphRep.bAppliedActiveMorphTargets);
				TestFalse(FString::Printf(TEXT("Case 4b: Morphed +50mm chest fails uncovered skin check (%s)"), *MorphRep.SummaryLog), MorphRep.bPassed);
				TestTrue(FString::Printf(TEXT("Case 4b: WorstUncoveredSkinMm >= 35 mm (actual %.1f mm)"), MorphRep.WorstUncoveredSkinMm),
					MorphRep.WorstUncoveredSkinMm >= 35.0f);
				TestTrue(TEXT("Case 4b: Emits COLLIDER_UNCOVERED_LIMB_GAP"),
					MorphRep.FailureCodes.Contains(TEXT("COLLIDER_UNCOVERED_LIMB_GAP")));
			}
		}

		// 4c: Frame-0 garment-vs-collider traps (center outside garment, cross-bone pinch valley, trapped distal forearm vs clean sleeve)
		{
			// Wide bell garment cylinder (Radius = 26 cm around Z = 96..134 cm) enclosing torso AND lowerarm_l at (22, 0, 108) with no sleeve wall!
			TStrongObjectPtr<USkeletalMesh> BellGarment = BuildCylinderSkelMesh(
				TEXT("ADO_W1_BellGarment"), 96.0f, 134.0f, 26.0f, 14.0f, false, false, false);
			// Narrow isolated left-arm sleeve cylinder centered at (22, 0, 108) spanning X in [19..25], Y in [-3..+3]
			TStrongObjectPtr<UStaticMesh> NarrowSleeve(NewObject<UStaticMesh>(
				GetTransientPackage(),
				MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), TEXT("ADO_W1_NarrowSleeve")),
				RF_Transient));
			NarrowSleeve->SetNumSourceModels(1);
			NarrowSleeve->GetStaticMaterials().Add(FStaticMaterial(CleanSingleSidedMat.Get(), TEXT("Mat")));
			{
				FMeshDescription* MD = NarrowSleeve->CreateMeshDescription(0);
				FStaticMeshAttributes SMA(*MD);
				SMA.Register();
				const FPolygonGroupID PG = MD->CreatePolygonGroup();
				SMA.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("Mat");
				auto VPos = MD->GetVertexPositions();
				auto IUV = SMA.GetVertexInstanceUVs();
				IUV.SetNumChannels(1);
				UE::Geometry::FDynamicMesh3 DynCyl;
				ADOTestHelpers::BuildCylinderMesh(DynCyl, 3.2, 98.0, 118.0, 16, 6, /*bCloseCaps=*/false);
				TArray<FVertexID> VMap;
				VMap.SetNum(DynCyl.MaxVertexID());
				for (int32 vid : DynCyl.VertexIndicesItr())
				{
					const FVertexID V = MD->CreateVertex();
					VPos[V] = FVector3f(DynCyl.GetVertex(vid) + FVector3d(22.0, 0.0, 0.0));
					VMap[vid] = V;
				}
				for (int32 tid : DynCyl.TriangleIndicesItr())
				{
					const UE::Geometry::FIndex3i Tri = DynCyl.GetTriangle(tid);
					auto MkI = [&](int32 vid, const FVector2f& UV)
					{
						const FVertexInstanceID I = MD->CreateVertexInstance(VMap[vid]);
						IUV.Set(I, 0, UV);
						return I;
					};
					MD->CreateTriangle(PG, { MkI(Tri.A, FVector2f(0.1f, 0.1f)), MkI(Tri.B, FVector2f(0.9f, 0.1f)), MkI(Tri.C, FVector2f(0.5f, 0.9f)) });
				}
				NarrowSleeve->CommitMeshDescription(0);
				NarrowSleeve->Build(true);
			}

			TStrongObjectPtr<UPhysicsAsset> TrapPA(NewObject<UPhysicsAsset>(
				GetTransientPackage(),
				MakeUniqueObjectName(GetTransientPackage(), UPhysicsAsset::StaticClass(), TEXT("ADO_W1_GarmentTrapPA")),
				RF_Transient));
			// 1. spine_03 (0, 0, 122): sphere at (0, +15.5, 0) -> center at Y=+15.5 is +1.5 cm OUTSIDE BellGarment front wall (Y=+14.0) while R=3.5 cm reaches garment!
			//    PLUS vertical capsule at (+23.0, 0, 0) (R=2.65 cm, L=14 cm -> outer face X=25.65) opposing upperarm_l capsule at (29.2, 0, 122) (R=2.65 cm, L=14 cm -> inner face X=26.55)
			//    pinching BellGarment lateral vertices at X=+26.0 cm inside a 9.0 mm valley (< 2 * 6.0 mm CollisionThickness) across 4+ Z-rings!
			{
				USkeletalBodySetup* SpineBS = NewObject<USkeletalBodySetup>(TrapPA.Get(), NAME_None, RF_Transient);
				SpineBS->BoneName = TEXT("spine_03");
				FKSphereElem FrontOutsideSphere;
				FrontOutsideSphere.Center = FVector(0.0, 15.5, 0.0);
				FrontOutsideSphere.Radius = 3.5f;
				SpineBS->AggGeom.SphereElems.Add(FrontOutsideSphere);

				FKSphylElem InnerPinchCap;
				InnerPinchCap.Center = FVector(23.0, 0.0, 0.0); // CS (23.0, 0, 122)
				InnerPinchCap.Rotation = FRotator::ZeroRotator;
				InnerPinchCap.Radius = 2.65f;
				InnerPinchCap.Length = 14.0f;
				SpineBS->AggGeom.SphylElems.Add(InnerPinchCap);
				TrapPA->SkeletalBodySetups.Add(SpineBS);
			}
			// 2. upperarm_l at CS (17.6, 0, 122): vertical capsule shifted +11.6 X -> CS (29.2, 0, 122), R=2.65 cm, L=14 cm opposing InnerPinchCap across garment wall at X=26.0!
			{
				USkeletalBodySetup* ArmBS = NewObject<USkeletalBodySetup>(TrapPA.Get(), NAME_None, RF_Transient);
				ArmBS->BoneName = TEXT("upperarm_l");
				FKSphylElem OuterPinchCap;
				OuterPinchCap.Center = FVector(11.6, 0.0, 0.0); // CS (29.2, 0, 122)
				OuterPinchCap.Rotation = FRotator::ZeroRotator;
				OuterPinchCap.Radius = 2.65f;
				OuterPinchCap.Length = 14.0f;
				ArmBS->AggGeom.SphylElems.Add(OuterPinchCap);
				TrapPA->SkeletalBodySetups.Add(ArmBS);
			}
			// 3. lowerarm_l at CS (22.0, 0, 108): sphere inside BellGarment (X=22 < 26, no separating sleeve wall!)
			{
				USkeletalBodySetup* ForearmBS = NewObject<USkeletalBodySetup>(TrapPA.Get(), NAME_None, RF_Transient);
				ForearmBS->BoneName = TEXT("lowerarm_l");
				FKSphereElem TrappedForearm;
				TrappedForearm.Center = FVector::ZeroVector; // CS (22.0, 0, 108)
				TrappedForearm.Radius = 2.4f;
				ForearmBS->AggGeom.SphereElems.Add(TrappedForearm);
				TrapPA->SkeletalBodySetups.Add(ForearmBS);
			}
			TrapPA->UpdateBodySetupIndexMap();

			const FADOPhysicsAssetOpticsReport TrapRep = Sub->AuditPhysicsAssetColliders(
				BodyMesh.Get(), TrapPA.Get(), nullptr, nullptr, 0, 5, 250.0f, 250.0f, 250.0f, 250.0f,
				TEXT(""), 256, BellGarment.Get(), /*ClothCollisionThicknessCm=*/0.60f);
			TestFalse(FString::Printf(TEXT("Case 4c: Frame-0 garment traps fail audit (%s)"), *TrapRep.SummaryLog), TrapRep.bPassed);
			TestTrue(TEXT("Case 4c: CenterOutsideGarmentPrimitiveCount >= 1"), TrapRep.CenterOutsideGarmentPrimitiveCount >= 1);
			TestTrue(TEXT("Case 4c: Emits COLLIDER_CENTER_OUTSIDE_REST_GARMENT_NORMAL_FLIP"),
				TrapRep.FailureCodes.Contains(TEXT("COLLIDER_CENTER_OUTSIDE_REST_GARMENT_NORMAL_FLIP")));
			TestTrue(TEXT("Case 4c: CrossBonePinchPairCount >= 1"), TrapRep.CrossBonePinchPairCount >= 1);
			TestTrue(TEXT("Case 4c: Emits COLLIDER_CROSS_BONE_PINCH_TRAP"),
				TrapRep.FailureCodes.Contains(TEXT("COLLIDER_CROSS_BONE_PINCH_TRAP")));
			TestTrue(TEXT("Case 4c: TrappedInsideGarmentPrimitiveCount >= 1"), TrapRep.TrappedInsideGarmentPrimitiveCount >= 1);
			TestTrue(TEXT("Case 4c: Emits COLLIDER_TRAPPED_INSIDE_GARMENT_AT_FRAME0"),
				TrapRep.FailureCodes.Contains(TEXT("COLLIDER_TRAPPED_INSIDE_GARMENT_AT_FRAME0")));

			// Negative control: narrow sleeve tube around lowerarm_l is NOT a midline-spanning torso/skirt cone -> 0 trapped-limb false positives!
			const FADOPhysicsAssetOpticsReport SleeveRep = Sub->AuditPhysicsAssetColliders(
				BodyMesh.Get(), TrapPA.Get(), nullptr, nullptr, 0, 5, 250.0f, 250.0f, 250.0f, 250.0f,
				TEXT(""), 256, NarrowSleeve.Get(), 0.60f);
			TestEqual(FString::Printf(TEXT("Case 4c negative control: Narrow sleeve tube has TrappedInsideGarmentPrimitiveCount == 0 (%s)"), *SleeveRep.SummaryLog),
				SleeveRep.TrappedInsideGarmentPrimitiveCount, 0);
		}
	}

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
