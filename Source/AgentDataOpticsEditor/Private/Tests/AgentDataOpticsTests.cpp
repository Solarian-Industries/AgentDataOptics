// Copyright Solarian Industries LLC. MIT License.

#include "Misc/AutomationTest.h"

#include "ADO/ADO_ContourSymmetry.h"
#include "ADO/ADO_GarmentFit.h"
#include "ADO/ADO_MultiComponent.h"
#include "ADO/ADO_SkinCache.h"

#include "Components/DynamicMeshComponent.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "PreviewScene.h"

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

#endif // WITH_DEV_AUTOMATION_TESTS
