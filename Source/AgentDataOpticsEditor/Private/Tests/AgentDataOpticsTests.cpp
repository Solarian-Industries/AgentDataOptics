// Copyright Solarian Industries LLC. MIT License.

#include "Misc/AutomationTest.h"

#include "AgentDataOpticsSubsystem.h"
#include "ADO/ADO_ContourSymmetry.h"
#include "ADO/ADO_DeformationDiff.h"
#include "ADO/ADO_GarmentFit.h"
#include "ADO/ADO_LevelGrounding.h"
#include "ADO/ADO_LocomotionVat.h"
#include "ADO/ADO_LumenLookdev.h"
#include "ADO/ADO_MultiComponent.h"
#include "ADO/ADO_NiagaraVfx.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_SeamDiff.h"
#include "ADO/ADO_SkinCache.h"
#include "ADO/ADO_TopologyAudit.h"
#include "ADO/ADO_UmgHud.h"

#include "AssetCompilingManager.h"
#include "Animation/Skeleton.h"
#include "BoneWeights.h"
#include "Components/DynamicMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "Editor.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAssetCommon.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GeometryCache.h"
#include "GeometryCacheCodecV1.h"
#include "GeometryCacheMeshData.h"
#include "GeometryCacheTrackStreamable.h"
#include "HAL/FileManager.h"
#include "Materials/Material.h"
#include "MeshDescription.h"
#include "Misc/Paths.h"
#include "PreviewScene.h"
#include "ReferenceSkeleton.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "SkeletalMeshAttributes.h"
#include "StaticMeshAttributes.h"
#include "UObject/StrongObjectPtr.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace ADOTestHelpers
{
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
	const ADO_NS::FActorMultiComponentReport Report = ADO_NS::RunActorMultiComponentDataOptics(
		Host, /*Resolution=*/192, /*bIncludeFourCanonicalViews=*/false, StripPath, /*MaxLayerSearchDepthCm=*/25.0f, /*HoverAlertThresholdMm=*/22.0f);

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
	const ADO_NS::FLocomotionVatReport LocoRep = ADO_NS::RunLocomotionVatDataOptics(Comp, nullptr, 4, 0.5f, 0.5f, 120.0f, 45.0f, LocoPng);
	TestFalse(TEXT("Static mesh triggers frozen locomotion detection"), LocoRep.bPassed);
	TestTrue(TEXT("Frozen motion flag set"), LocoRep.bDetectedFrozenMotion);
	TestTrue(TEXT("Locomotion strip PNG written"), IFileManager::Get().FileExists(*LocoRep.DiagnosticStripPngPath));

	// 2. LumenLookdev 4-angle polar-included orbit software path evaluates foreground pixels & writes diagnostic strip
	const FString LookdevPng = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentDataOpticsTests/lumen_lookdev.png"));
	const ADO_NS::FLumenLookdevReport LookdevRep = ADO_NS::RunLumenLookdevDataOptics(Host, 160, 0.20f, 0.15f, 0.05f, 0.12f, LookdevPng);
	TestEqual(TEXT("LumenLookdev evaluated 4 polar-included orbit views"), LookdevRep.EvaluatedViewCount, 4);
	TestEqual(TEXT("LumenLookdev has 0 NaN fireflies"), LookdevRep.NanOrInfPixelCount, 0);
	TestTrue(TEXT("LumenLookdev captured > 0 foreground pixels"), LookdevRep.ForegroundPixelCount > 0);
	TestTrue(TEXT("LumenLookdev strip PNG written"), IFileManager::Get().FileExists(*LookdevRep.DiagnosticStripPngPath));

	// 3. Niagara/VFX optics validates bounded component and catches bounds explosion when limit is exceeded
	const FString VfxPng = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentDataOpticsTests/vfx_optics.png"));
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
		TestTrue(TEXT("Capabilities JSON lists >= 20 lenses"), Root->TryGetArrayField(TEXT("lenses"), Lenses) && Lenses && Lenses->Num() >= 20);
		TestTrue(TEXT("Capabilities JSON includes audit_mesh_or_garment_topology"), CapsJson.Contains(TEXT("audit_mesh_or_garment_topology")));
		TestTrue(TEXT("Capabilities JSON includes inspect_asset_topology"), CapsJson.Contains(TEXT("inspect_asset_topology")));
		TestTrue(TEXT("Capabilities JSON includes render_asset_diagnostic_views"), CapsJson.Contains(TEXT("render_asset_diagnostic_views")));
		TestTrue(TEXT("Capabilities JSON includes compare_mesh_to_geometry_cache_optics"), CapsJson.Contains(TEXT("compare_mesh_to_geometry_cache_optics")));
		TestTrue(TEXT("Capabilities JSON includes compare_mesh_surface_deformation_optics"), CapsJson.Contains(TEXT("compare_mesh_surface_deformation_optics")));
		const TArray<TSharedPtr<FJsonValue>>* Quirks = nullptr;
		TestTrue(TEXT("Capabilities JSON includes python_and_rhi_quirks"), Root->TryGetArrayField(TEXT("python_and_rhi_quirks"), Quirks) && Quirks && Quirks->Num() >= 3);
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
	const ADO_NS::FFourAngleMeshReport FourRep = ADO_NS::RunMeshFourAngleDataOptics(
		BodyClean, FVector(0.0, 0.0, 30.0), FVector(0.0, 1.0, 0.0), 16.0f, FourDir, TEXT("cyl"), 28.0f, nullptr, 160);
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
	const ADO_NS::FActorMultiComponentReport SphereRep = ADO_NS::RunActorMultiComponentDataOptics(SphereHost, 160, true, SpherePng, 25.0f, 22.0f);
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

	auto BuildOpenSkelCylinder = [](const FString& Name, USkeleton* SharedSkel, float RadiusCm, float ZMinCm, float ZMaxCm, float NormalZTilt) -> USkeletalMesh*
	{
		USkeletalMesh* Mesh = NewObject<USkeletalMesh>(GetTransientPackage(), FName(*Name), RF_Transient);
		Mesh->SetSkeleton(SharedSkel);
		Mesh->GetRefSkeleton() = SharedSkel->GetReferenceSkeleton();
		Mesh->CalculateInvRefMatrices();
		Mesh->GetMaterials().Add(FSkeletalMaterial(UMaterial::GetDefaultMaterial(MD_Surface), true, false, TEXT("Skin"), TEXT("Skin")));
		FSkeletalMeshLODInfo& LodInfo = Mesh->AddLODInfo();
		LodInfo.BuildSettings.bRecomputeNormals = false;
		LodInfo.BuildSettings.bRecomputeTangents = false;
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
		const UE::AnimationCore::FBoneWeights RootW = UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(0, 1.0f) });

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
				VSW.Set(VID, RootW);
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
				MD.CreateTriangle(PG, { MkI(Grid[r * Segs + s]), MkI(Grid[r * Segs + NextS]), MkI(Grid[(r + 1) * Segs + NextS]) });
				MD.CreateTriangle(PG, { MkI(Grid[r * Segs + s]), MkI(Grid[(r + 1) * Segs + NextS]), MkI(Grid[(r + 1) * Segs + s]) });
			}
		}
		Mesh->CreateMeshDescription(0, MoveTemp(MD));
		Mesh->CommitMeshDescription(0);
		Mesh->Build();
		FAssetCompilingManager::Get().FinishAllCompilation();
		return Mesh;
	};

	TStrongObjectPtr<USkeleton> SharedSkel(NewObject<USkeleton>(GetTransientPackage(), TEXT("ADO_SeamFixTest_Skel"), RF_Transient));
	{
		FReferenceSkeletonModifier Mod(SharedSkel.Get());
		Mod.Add(FMeshBoneInfo(TEXT("root"), TEXT("root"), INDEX_NONE), FTransform::Identity);
		Mod.Add(FMeshBoneInfo(TEXT("neck_01"), TEXT("neck_01"), 0), FTransform(FVector(0.0, 0.0, 60.0)));
	}

	// Body ends at Z=60.0 cm, Face starts at Z=60.4 cm (+4 mm crack!) with +0.7 Z normal tilt (~35 deg normal kink!)
	TStrongObjectPtr<USkeletalMesh> BodyMesh(BuildOpenSkelCylinder(TEXT("ADO_SeamFixTest_Body"), SharedSkel.Get(), 12.0f, 0.0f, 60.0f, 0.0f));
	TStrongObjectPtr<USkeletalMesh> FaceMesh(BuildOpenSkelCylinder(TEXT("ADO_SeamFixTest_Face"), SharedSkel.Get(), 12.0f, 60.4f, 100.0f, 0.7f));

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

	// 2. Apply native C++ AutoFixModularCharacterSeams
	const FADOModularSeamFixReport FixRep = Sub->AutoFixModularCharacterSeams(
		BodyComp, FaceComp, true, true, true, true, true, 25.0f, 3.0f, false);
	TestTrue(TEXT("AutoFixModularCharacterSeams succeeds"), FixRep.bSuccess);
	TestEqual(TEXT("Welded 1 LOD"), FixRep.WeldedLodCount, 1);
	TestTrue(TEXT("Closed >= 3.5 mm gap"), FixRep.MaxClosedPositionGapMm >= 3.5f);
	TestFalse(TEXT("Body bCastContactShadow disabled"), BodyComp->bCastContactShadow);
	TestFalse(TEXT("Face bCastContactShadow disabled"), FaceComp->bCastContactShadow);
	TestFalse(TEXT("Body LOD0 bRecomputeNormals locked false"), BodyMesh->GetLODInfo(0)->BuildSettings.bRecomputeNormals);
	TestFalse(TEXT("Face LOD0 bRecomputeNormals locked false"), FaceMesh->GetLODInfo(0)->BuildSettings.bRecomputeNormals);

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
		UStaticMesh* SM = NewObject<UStaticMesh>(GetTransientPackage(), FName(*Name), RF_Transient);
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
				MD.CreateTriangle(PG, { MkI(V00, x, y), MkI(V10, x + 1, y), MkI(V11, x + 1, y + 1) });
				MD.CreateTriangle(PG, { MkI(V00, x, y), MkI(V11, x + 1, y + 1), MkI(V01, x, y + 1) });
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
	FADOGeometryCacheRmseAndDeformationDiffTest,
	"AgentDataOptics.Deformation.GeometryCacheRmseAndSurfaceDiff",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOGeometryCacheRmseAndDeformationDiffTest::RunTest(const FString& Parameters)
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

	// 2. Ground-truth UGeometryCache RMSE test (exact match PASS vs 10 mm shifted FAIL)
	TStrongObjectPtr<UGeometryCache> Cache(NewObject<UGeometryCache>(GetTransientPackage(), TEXT("ADO_TestGeoCache"), RF_Transient));
	UGeometryCacheCodecV1* Codec = NewObject<UGeometryCacheCodecV1>(Cache.Get(), TEXT("ADO_TestCodecV1"), RF_Transient);
	Codec->InitializeEncoder(0.001f, 16);
	UGeometryCacheTrackStreamable* Track = NewObject<UGeometryCacheTrackStreamable>(Cache.Get(), TEXT("Track0"), RF_Transient);
	Track->BeginCoding(Codec, false, false, false);

	FGeometryCacheMeshData SampleData;
	FBox3f SampleBox(ForceInit);
	if (const UE::Geometry::FDynamicMesh3* BaseDM = BaseComp->GetMesh())
	{
		const int32 NV = BaseDM->VertexCount();
		SampleData.Positions.Reserve(NV);
		SampleData.TangentsX.Reserve(NV);
		SampleData.TangentsZ.Reserve(NV);
		SampleData.TextureCoordinates.Reserve(NV);
		SampleData.ImportedVertexNumbers.Reserve(NV);
		TMap<int32, uint32> VIdToSeq;
		uint32 Seq = 0;
		for (int32 VId : BaseDM->VertexIndicesItr())
		{
			const FVector3d P = BaseDM->GetVertex(VId);
			const FVector3f Pf(static_cast<float>(P.X), static_cast<float>(P.Y), static_cast<float>(P.Z));
			const FVector3f N = BaseDM->GetVertexNormal(VId).GetSafeNormal();
			FVector3f TanX = FVector3f(-N.Y, N.X, 0.0f).GetSafeNormal();
			if (TanX.IsNearlyZero()) TanX = FVector3f::ForwardVector;
			SampleData.Positions.Add(Pf);
			SampleData.TangentsX.Add(FPackedNormal(TanX));
			SampleData.TangentsZ.Add(FPackedNormal(N));
			SampleData.TextureCoordinates.Add(FVector2f(0.5f, 0.5f));
			SampleData.ImportedVertexNumbers.Add(Seq);
			SampleBox += Pf;
			VIdToSeq.Add(VId, Seq++);
		}
		for (int32 TId : BaseDM->TriangleIndicesItr())
		{
			const UE::Geometry::FIndex3i Tri = BaseDM->GetTriangle(TId);
			SampleData.Indices.Add(VIdToSeq.FindRef(Tri.A));
			SampleData.Indices.Add(VIdToSeq.FindRef(Tri.B));
			SampleData.Indices.Add(VIdToSeq.FindRef(Tri.C));
		}
		SampleData.BoundingBox = SampleBox;
		SampleData.VertexInfo.bHasTangentX = true;
		SampleData.VertexInfo.bHasTangentZ = true;
		SampleData.VertexInfo.bHasUV0 = true;
		SampleData.VertexInfo.bHasImportedVertexNumbers = true;
		SampleData.VertexInfo.bConstantUV0 = false;
		SampleData.VertexInfo.bConstantIndices = false;
		FGeometryCacheMeshBatchInfo Batch;
		Batch.StartIndex = 0;
		Batch.NumTriangles = static_cast<uint32>(SampleData.Indices.Num() / 3);
		Batch.MaterialIndex = 0;
		SampleData.BatchesInfo.Add(Batch);
	}
	Track->AddMeshSample(SampleData, 0.0f, false);

	// Frame 1: shift all cache positions by +1.0 cm (+10 mm)
	FGeometryCacheMeshData ShiftedData = SampleData;
	FBox3f ShiftedBox(ForceInit);
	for (FVector3f& P : ShiftedData.Positions) { P.X += 1.0f; ShiftedBox += P; }
	ShiftedData.BoundingBox = ShiftedBox;
	Track->AddMeshSample(ShiftedData, 1.0f / 30.0f, true);
	Track->EndCoding();
	Cache->AddTrack(Track);
	Cache->SetFrameStartEnd(0, 1);

	const FString GcPng = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentDataOpticsTests/geocache_rmse.png"));
	const FADOGeometryCacheRmseReport ExactRep = Sub->CompareMeshToGeometryCacheOptics(
		BaseComp, Cache.Get(), 0, 0.0f, 0, true, 1.0f, 2.0f, 160, GcPng);
	TestTrue(TEXT("Exact match GeometryCache RMSE passes"), ExactRep.bPassed);
	TestTrue(TEXT("Exact match used 1:1 vertex index pairing"), ExactRep.bUsedExactVertexIndexMatch);
	TestTrue(TEXT("Exact match RMSE <= 0.1 mm"), ExactRep.RmseMm <= 0.1f);
	TestTrue(TEXT("GeometryCache heatmap PNG emitted"), IFileManager::Get().FileExists(*ExactRep.DiagnosticStripPngPath));

	const FADOGeometryCacheRmseReport FailRep = Sub->CompareMeshToGeometryCacheOptics(
		BaseComp, Cache.Get(), 1, 0.0f, 0, true, 3.0f, 12.0f, 128, TEXT(""));
	TestFalse(TEXT("10 mm shifted GeometryCache fails"), FailRep.bPassed);
	TestEqual(TEXT("Failure code is GEOCACHE_RMSE_EXCEEDED"), FailRep.FailureCode, FString(TEXT("GEOCACHE_RMSE_EXCEEDED")));
	TestTrue(TEXT("Measured RMSE ~10 mm (9.5..10.5 mm)"), FailRep.RmseMm >= 9.5f && FailRep.RmseMm <= 10.5f);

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
	if (ContourRep.CrossSectionBands.Num() > 0)
	{
		TestTrue(TEXT("ChestBust_72Pct flagged bCentralRidgeAnomaly"), ContourRep.CrossSectionBands[0].bCentralRidgeAnomaly);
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
		DM->AppendTriangle(A0, A2, A1);
		DM->AppendTriangle(A0, A3, A2);
		DM->AppendTriangle(B0, B2, B1);
		DM->AppendTriangle(B0, B3, B2);
		BentComp->NotifyMeshUpdated();
	}
	const FADOMeshValidationStamp CreaseStamp = Sub->RunMeshDataOptics(
		BentComp, FVector::ZeroVector, FVector(0.707, 0.707, 0.0), 20.0f, TEXT(""), FVector::ZeroVector, FRotator::ZeroRotator, 28.0f, nullptr, 128);
	TestTrue(TEXT("UV-split 90 deg corner caught by position-welded dihedral crease (>= 85 deg)"), CreaseStamp.GpuMaxDihedralCreaseDeg >= 85.0f);
	TestTrue(TEXT("FocusRegionVertexCount populated"), CreaseStamp.FocusRegionVertexCount >= 4);

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
