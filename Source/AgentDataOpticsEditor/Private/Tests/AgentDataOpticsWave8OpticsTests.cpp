// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Analytical -NullRHI calibration tests for Wave 8 ADO upgrades:
//  1. Shared Core GetSafeAnimRateScale (0.0 -> 1.0 fallback, negative abs, valid positive)
//  2. Groom Gravity fail-closed on Strands==0 / all-NaN (GROOM_GRAVITY_NO_VALID_STRANDS + GROOM_EXPLODED_STRANDS)
//  3. Cloth Temporal Jitter BodyDriven / BodyAndGpu attribution, decoupled global gates, & slow-mo TimeDilation
//  4. Two-sided reverse BodyB apex -> coarse GarmentB triangle interior poke (and open-neckline non-false-positive)
//  5. Extreme-Pose rear-glute shelf overhang ("phantom second butt"), skin poke with nearest bone, & gravity-aligned pelvis drape
//  6. Targeted Component Visibility A/B Performance Delta Optics (null fail-closed, live visibility restoration, valid JSON)

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "ADO/ADO_BodyGloveOptics.h"
#include "ADO/ADO_ClothTemporalJitterOptics.h"
#include "ADO/ADO_ExtremePoseOptics.h"
#include "ADO/ADO_Groom.h"
#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PerfOptics.h"
#include "AgentDataOpticsSubsystem.h"
#include "Animation/AnimSequence.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Materials/Material.h"
#include "MeshDescription.h"
#include "PreviewScene.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshOperations.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
	static bool IsValidWave8Json(const FString& JsonStr, TSharedPtr<FJsonObject>& OutObj)
	{
		OutObj.Reset();
		if (JsonStr.IsEmpty()) return false;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonStr);
		return FJsonSerializer::Deserialize(Reader, OutObj) && OutObj.IsValid();
	}

	static TStrongObjectPtr<UStaticMesh> BuildWave8StaticMeshFromGrid(
		const TCHAR* Name,
		UMaterialInterface* Mat,
		int32 Rows,
		int32 Cols,
		TFunctionRef<FVector3f(int32 r, int32 c)> PosFn)
	{
		TStrongObjectPtr<UStaticMesh> Mesh(NewObject<UStaticMesh>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), FName(Name)),
			RF_Transient));
		Mesh->SetNumSourceModels(1);
		Mesh->GetSourceModel(0).BuildSettings.bRecomputeNormals = true;
		Mesh->GetSourceModel(0).BuildSettings.bRecomputeTangents = true;
		Mesh->GetSourceModel(0).BuildSettings.bRemoveDegenerates = false;
		Mesh->GetStaticMaterials().Add(FStaticMaterial(Mat, FName(TEXT("Mat0"))));

		FMeshDescription* MD = Mesh->CreateMeshDescription(0);
		FStaticMeshAttributes Attrs(*MD);
		Attrs.Register();
		const FPolygonGroupID PG = MD->CreatePolygonGroup();
		Attrs.GetPolygonGroupMaterialSlotNames()[PG] = FName(TEXT("Mat0"));

		TArray<FVertexID> VIds;
		VIds.SetNum(Rows * Cols);
		for (int32 r = 0; r < Rows; ++r)
		{
			for (int32 c = 0; c < Cols; ++c)
			{
				const FVertexID V = MD->CreateVertex();
				Attrs.GetVertexPositions()[V] = PosFn(r, c);
				VIds[r * Cols + c] = V;
			}
		}

		auto AddTri = [&](int32 A, int32 B, int32 C)
		{
			const FVertexInstanceID IA = MD->CreateVertexInstance(VIds[A]);
			const FVertexInstanceID IB = MD->CreateVertexInstance(VIds[B]);
			const FVertexInstanceID IC = MD->CreateVertexInstance(VIds[C]);
			Attrs.GetVertexInstanceUVs().Set(IA, 0, FVector2f(0.0f, 0.0f));
			Attrs.GetVertexInstanceUVs().Set(IB, 0, FVector2f(1.0f, 0.0f));
			Attrs.GetVertexInstanceUVs().Set(IC, 0, FVector2f(0.5f, 1.0f));
			MD->CreateTriangle(PG, { IA, IB, IC });
		};

		for (int32 r = 0; r + 1 < Rows; ++r)
		{
			for (int32 c = 0; c + 1 < Cols; ++c)
			{
				const int32 I00 = r * Cols + c;
				const int32 I10 = (r + 1) * Cols + c;
				const int32 I01 = r * Cols + (c + 1);
				const int32 I11 = (r + 1) * Cols + (c + 1);
				// Outward normal facing +Y in UE left-handed coordinates
				AddTri(I00, I01, I11);
				AddTri(I00, I11, I10);
			}
		}

		Mesh->CommitMeshDescription(0);
		Mesh->Build(true);
		return Mesh;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAgentDataOpticsWave8OpticsTest,
	"AgentDataOptics.Wave8Optics",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAgentDataOpticsWave8OpticsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("AgentDataOpticsSubsystem available"), Sub);
	if (!Sub) return false;

	// ============================================================================================================
	// 1. Shared Core: GetSafeAnimRateScale (0.0 -> 1.0 fallback, never 1e-3 clamp!)
	// ============================================================================================================
	{
		TestEqual(TEXT("1a Null anim RateScale falls back to 1.0"), ADO_NS::GetSafeAnimRateScale(nullptr), 1.0f);
		TStrongObjectPtr<UAnimSequence> Anim(NewObject<UAnimSequence>(GetTransientPackage(), NAME_None, RF_Transient));
		Anim->RateScale = 0.0f;
		TestEqual(TEXT("1b Zero RateScale falls back to 1.0 (not 1e-3)"), ADO_NS::GetSafeAnimRateScale(Anim.Get()), 1.0f);
		Anim->RateScale = 0.78f;
		TestTrue(TEXT("1c Positive RateScale 0.78 preserved"), FMath::IsNearlyEqual(ADO_NS::GetSafeAnimRateScale(Anim.Get()), 0.78f, 1.0e-4f));
		Anim->RateScale = -0.60f;
		TestTrue(TEXT("1d Negative RateScale -0.60 returns |RateScale| = 0.60"), FMath::IsNearlyEqual(ADO_NS::GetSafeAnimRateScale(Anim.Get()), 0.60f, 1.0e-4f));
	}

	// ============================================================================================================
	// 2. Groom Gravity: Strands == 0 / all-NaN MUST fail closed (never false-pass!)
	// ============================================================================================================
	{
		ADO_NS::FGroomGravityDrapeConfig GCfg;
		TArray<ADO_NS::FGroomGravityCheckpointInput> AllNanCps;
		for (int32 i = 0; i < 4; ++i)
		{
			ADO_NS::FGroomGravityCheckpointInput C;
			C.TimeSec = static_cast<float>(i) * 0.5f;
			C.HeadPitchDownDeg = (i == 2) ? 80.0f : 5.0f;
			C.ValidSampledStrandCount = 0;
			C.NonFiniteStrandCount = 64;
			AllNanCps.Add(C);
		}
		const ADO_NS::FGroomGravityDrapeReport NanRep = ADO_NS::EvaluateGroomGravityDrapeFromCheckpoints(AllNanCps, 0.0f, GCfg);
		TestFalse(TEXT("2a All-NaN Strands==0 groom MUST fail closed (never false-pass)"), NanRep.bPassed);
		TestTrue(TEXT("2a Flags GROOM_EXPLODED_STRANDS"), NanRep.FailureCodes.Contains(TEXT("GROOM_EXPLODED_STRANDS")));
		TestTrue(TEXT("2a Flags GROOM_GRAVITY_NO_VALID_STRANDS"), NanRep.FailureCodes.Contains(TEXT("GROOM_GRAVITY_NO_VALID_STRANDS")));

		TArray<ADO_NS::FGroomGravityCheckpointInput> EmptyCps = AllNanCps;
		for (auto& C : EmptyCps) C.NonFiniteStrandCount = 0;
		const ADO_NS::FGroomGravityDrapeReport EmptyRep = ADO_NS::EvaluateGroomGravityDrapeFromCheckpoints(EmptyCps, 0.0f, GCfg);
		TestFalse(TEXT("2b Explicit zero valid strands fails closed"), EmptyRep.bPassed);
		TestEqual(TEXT("2b FailureCode == GROOM_GRAVITY_NO_VALID_STRANDS"), EmptyRep.FailureCode, FString(TEXT("GROOM_GRAVITY_NO_VALID_STRANDS")));
	}

	// ============================================================================================================
	// 3. Cloth Temporal Jitter: BodyDriven / BodyAndGpu attribution, decoupled global gates, & slow-mo TimeDilation
	// ============================================================================================================
#if ADO_WITH_CLOTH_TEMPORAL_JITTER
	{
		constexpr int32 NumFrames = 16;
		constexpr int32 NumVerts = 24;
		TBitArray<> BustMask(false, NumVerts);
		for (int32 v = 0; v < 12; ++v) BustMask[v] = true;

		TArray<FTransform> RigidXfs;
		TArray<TArray<FVector>> BodyOscFrames, ClothFollowBodyFrames, ClothPlusGpuFrames, SkirtOnlyMildFrames, BaseStaticFrames;
		RigidXfs.SetNum(NumFrames);
		BodyOscFrames.SetNum(NumFrames);
		ClothFollowBodyFrames.SetNum(NumFrames);
		ClothPlusGpuFrames.SetNum(NumFrames);
		SkirtOnlyMildFrames.SetNum(NumFrames);
		BaseStaticFrames.SetNum(NumFrames);

		for (int32 f = 0; f < NumFrames; ++f)
		{
			RigidXfs[f] = FTransform::Identity;
			BodyOscFrames[f].SetNum(NumVerts);
			ClothFollowBodyFrames[f].SetNum(NumVerts);
			ClothPlusGpuFrames[f].SetNum(NumVerts);
			SkirtOnlyMildFrames[f].SetNum(NumVerts);
			BaseStaticFrames[f].SetNum(NumVerts);
			const double Sign = ((f % 2) == 0) ? 1.0 : -1.0;
			for (int32 v = 0; v < NumVerts; ++v)
			{
				const bool bBust = (v < 12);
				const FVector P(-6.0 + static_cast<double>(v % 6) * 2.4, 12.0, bBust ? 122.0 : 35.0);
				BaseStaticFrames[f][v] = P;
				// Bare SBP breast oscillating +/-1.2 mm -> 2.4 mm RMS
				const FVector BodyP = bBust ? (P + FVector(0.0, Sign * 0.12, 0.0)) : P;
				BodyOscFrames[f][v] = BodyP;
				ClothFollowBodyFrames[f][v] = BodyP + FVector(0.0, 0.3, 0.0); // cloth tracks body cleanly
				ClothPlusGpuFrames[f][v] = BodyP + FVector(0.0, 0.3 + (bBust ? Sign * 0.15 : 0.0), 0.0); // GPU adds extra +/-1.5 mm
				// Mild skirt motion: +/-0.75 mm on lower half -> ~1.06 mm global RMS (bust = 0.0 mm!)
				SkirtOnlyMildFrames[f][v] = bBust ? P : (P + FVector(0.0, Sign * 0.075, 0.0));
			}
		}

		// 3a: Bare-body SBP oscillation drives cloth -> BodyDriven + CLOTH_BODY_TISSUE_DRIVEN_JITTER
		ADO_NS::FClothTemporalJitterConfig Cfg;
		Cfg.TimeDilation = 0.20f;
		const ADO_NS::FClothTemporalJitterReport BodyDrvRep = ADO_NS::EvaluateClothTemporalJitterFromFrames(
			ClothFollowBodyFrames, nullptr, &ClothFollowBodyFrames, &RigidXfs, &BustMask, Cfg, nullptr, &BodyOscFrames, &BustMask);
		TestFalse(TEXT("3a Body-driven bust oscillation fails"), BodyDrvRep.bPassed);
		TestEqual(TEXT("3a PrimaryJitterSource == BodyDriven"), BodyDrvRep.PrimaryJitterSource, FString(TEXT("BodyDriven")));
		TestEqual(TEXT("3a BustPrimaryJitterSource == BodyDriven"), BodyDrvRep.BustPrimaryJitterSource, FString(TEXT("BodyDriven")));
		TestTrue(TEXT("3a FailureCodes contains CLOTH_BODY_TISSUE_DRIVEN_JITTER"),
			BodyDrvRep.FailureCodes.Contains(TEXT("CLOTH_BODY_TISSUE_DRIVEN_JITTER")));
		TestTrue(FString::Printf(TEXT("3a BodyBustRmsJitterMm > 2.0 mm (actual %.2f) & TD=0.20 (actual %.2f)"),
			BodyDrvRep.BodyBustRmsJitterMm, BodyDrvRep.AppliedTimeDilation),
			BodyDrvRep.BodyBustRmsJitterMm > 2.0f && FMath::IsNearlyEqual(BodyDrvRep.AppliedTimeDilation, 0.20f, 1.0e-3f));

		// 3b: Both Body oscillation AND GPU deformer snapping -> BodyAndGpu
		const ADO_NS::FClothTemporalJitterReport BodyGpuRep = ADO_NS::EvaluateClothTemporalJitterFromFrames(
			ClothPlusGpuFrames, nullptr, &ClothFollowBodyFrames, &RigidXfs, &BustMask, Cfg, nullptr, &BodyOscFrames, &BustMask);
		TestFalse(TEXT("3b Body+GPU oscillation fails"), BodyGpuRep.bPassed);
		TestEqual(TEXT("3b PrimaryJitterSource == BodyAndGpu"), BodyGpuRep.PrimaryJitterSource, FString(TEXT("BodyAndGpu")));
		TestTrue(TEXT("3b Flags both CLOTH_BODY_TISSUE_DRIVEN_JITTER and CLOTH_GPU_DEFORMER_TEMPORAL_JITTER"),
			BodyGpuRep.FailureCodes.Contains(TEXT("CLOTH_BODY_TISSUE_DRIVEN_JITTER")) &&
			BodyGpuRep.FailureCodes.Contains(TEXT("CLOTH_GPU_DEFORMER_TEMPORAL_JITTER")));

		// 3c: Tight bust RMS limit (0.35 mm) does NOT crush decoupled global skirt limit (2.50 mm)!
		ADO_NS::FClothTemporalJitterConfig DecoupledCfg;
		DecoupledCfg.MaxAllowedBustRmsJitterMm = 0.35f;
		DecoupledCfg.MaxAllowedGlobalRmsJitterMm = 2.50f;
		DecoupledCfg.MaxAllowedGlobalPeakSnapMm = 7.00f;
		const ADO_NS::FClothTemporalJitterReport DecRep = ADO_NS::EvaluateClothTemporalJitterFromFrames(
			SkirtOnlyMildFrames, nullptr, &SkirtOnlyMildFrames, &RigidXfs, &BustMask, DecoupledCfg);
		TestTrue(FString::Printf(TEXT("3c Decoupled global gate passes mild 1.06 mm skirt motion under tight 0.35 mm bust gate (code=%s globRms=%.2f bustRms=%.2f)"),
			*DecRep.FailureCode, DecRep.GlobalRmsJitterMm, DecRep.BustRmsJitterMm),
			DecRep.bPassed && DecRep.GlobalRmsJitterMm > 0.70f && DecRep.BustRmsJitterMm < 0.01f);
	}
#endif

	// ============================================================================================================
	// 4. Two-Sided Reverse Body-Apex -> Coarse Cloth Triangle Poke (AuditDressedProtrusionAndAnatomyPreservation)
	// ============================================================================================================
#if ADO_WITH_BODY_GLOVE_OPTICS
	{
		FPreviewScene Scene(FPreviewScene::ConstructionValues().SetCreatePhysicsScene(false));
		UWorld* W = Scene.GetWorld();
		UMaterial* DefaultMat = UMaterial::GetDefaultMaterial(MD_Surface);

		// Fine 13x13 body patch in XZ ([-3..+3] cm) with a sharp narrow +1.5 cm tall erect nipple tip at (0,0) (width ~0.6 cm)
		TStrongObjectPtr<UStaticMesh> BodyApexMesh = BuildWave8StaticMeshFromGrid(
			TEXT("W8_BodyNippleTip"), DefaultMat, 13, 13,
			[](int32 r, int32 c) -> FVector3f
			{
				const float X = FMath::Lerp(-3.0f, 3.0f, static_cast<float>(c) / 12.0f);
				const float Z = FMath::Lerp(-3.0f, 3.0f, static_cast<float>(r) / 12.0f);
				const float R2 = X * X + Z * Z;
				const float TipY = 1.50f * FMath::Exp(-R2 / (0.45f * 0.45f)); // sharp narrow tip peaking at Y=+1.50 cm!
				return FVector3f(X, TipY, Z);
			});

		// Coarse 2x2 cloth quad ([-3.5..+3.5] cm) at flat Y = +0.40 cm:
		// All 4 cloth vertices sit +4.0 mm OUTSIDE the flat surrounding body (forward clearance == +4.0 mm > 0!),
		// YET the narrow bare nipple tip at Y=+1.50 cm pierces 11.0 mm STRAIGHT THROUGH the cloth triangle interior!
		TStrongObjectPtr<UStaticMesh> CoarseClothMesh = BuildWave8StaticMeshFromGrid(
			TEXT("W8_CoarseClothOverTip"), DefaultMat, 2, 2,
			[](int32 r, int32 c) -> FVector3f
			{
				const float X = (c == 0) ? -3.5f : 3.5f;
				const float Z = (r == 0) ? -3.5f : 3.5f;
				return FVector3f(X, 0.40f, Z);
			});

		// Open-neckline cloth quad shifted completely above Z >= +1.8 cm (does NOT cover nipple at Z=0!)
		TStrongObjectPtr<UStaticMesh> OpenNeckClothMesh = BuildWave8StaticMeshFromGrid(
			TEXT("W8_OpenNeckCloth"), DefaultMat, 2, 2,
			[](int32 r, int32 c) -> FVector3f
			{
				const float X = (c == 0) ? -3.5f : 3.5f;
				const float Z = (r == 0) ? 1.8f : 4.5f;
				return FVector3f(X, 0.40f, Z);
			});

		// Grazing oblique lining quad beside/behind the bare nipple (all 4 corners at Z=+/-3 sit at Y>=+0.10 > BodyY=0
		// so Section 2a has 0 forward pokes, while plane crosses X=0 at Y=+0.59 cm behind tip Y=+1.50 with
		// Dot(FN, ApexNormal) ~ +0.20: survives GatherRoiTriangles >= -0.25, yet MUST NOT false-fire reverse pierce!).
		TStrongObjectPtr<UStaticMesh> ObliqueLiningMesh = BuildWave8StaticMeshFromGrid(
			TEXT("W8_ObliqueLiningCloth"), DefaultMat, 2, 2,
			[](int32 r, int32 c) -> FVector3f
			{
				const float X = (c == 0) ? -0.60f : 0.10f; // dX=+0.70, dY=-3.40 -> normal ~ (+0.980, +0.201, 0)
				const float Y = (c == 0) ? 3.50f : 0.10f;
				const float Z = (r == 0) ? -3.0f : 3.0f;
				return FVector3f(X, Y, Z);
			});

		// Front-facing (+Y) convex garment ridge behind the piercing nipple (2 steep faces with Dot = +0.5 meeting at
		// X=0 ridge edge directly behind the tip -> verifies shared-edge pseudonormal tie-break catches the pierce!).
		TStrongObjectPtr<UStaticMesh> ConvexRidgeMesh = BuildWave8StaticMeshFromGrid(
			TEXT("W8_ConvexRidgeCloth"), DefaultMat, 2, 3,
			[](int32 r, int32 c) -> FVector3f
			{
				const float X = (c == 0) ? -1.5f : ((c == 1) ? 0.0f : 1.5f);
				const float Y = (c == 1) ? 0.45f : (0.45f - 1.5f * 1.73205f); // 60 deg ridge -> Dot(N, +Y) = +0.50
				const float Z = (r == 0) ? -3.0f : 3.0f;
				return FVector3f(X, Y, Z);
			});

		AActor* TestAct = W->SpawnActor<AActor>();
		UStaticMeshComponent* BodyC = NewObject<UStaticMeshComponent>(TestAct, TEXT("BodyNipple"));
		BodyC->SetStaticMesh(BodyApexMesh.Get());
		TestAct->SetRootComponent(BodyC);
		BodyC->RegisterComponent();

		UStaticMeshComponent* CoarseClothC = NewObject<UStaticMeshComponent>(TestAct, TEXT("CoarseCloth"));
		CoarseClothC->SetStaticMesh(CoarseClothMesh.Get());
		CoarseClothC->SetupAttachment(BodyC);
		CoarseClothC->RegisterComponent();

		UStaticMeshComponent* OpenNeckC = NewObject<UStaticMeshComponent>(TestAct, TEXT("OpenNeckCloth"));
		OpenNeckC->SetStaticMesh(OpenNeckClothMesh.Get());
		OpenNeckC->SetupAttachment(BodyC);
		OpenNeckC->RegisterComponent();

		UStaticMeshComponent* ObliqueLiningC = NewObject<UStaticMeshComponent>(TestAct, TEXT("ObliqueLiningCloth"));
		ObliqueLiningC->SetStaticMesh(ObliqueLiningMesh.Get());
		ObliqueLiningC->SetupAttachment(BodyC);
		ObliqueLiningC->RegisterComponent();

		UStaticMeshComponent* ConvexRidgeC = NewObject<UStaticMeshComponent>(TestAct, TEXT("ConvexRidgeCloth"));
		ConvexRidgeC->SetStaticMesh(ConvexRidgeMesh.Get());
		ConvexRidgeC->SetupAttachment(BodyC);
		ConvexRidgeC->RegisterComponent();

		ADO_NS::FDressedProtrusionPreservationConfig ProtCfg;
		ProtCfg.FocusCenterWorld = FVector(0.0, 1.5, 0.0);
		ProtCfg.FocusRadiusCm = 4.5f;
		ProtCfg.bExpectRigidShellSuppression = true; // isolate pure State-B poke gate
		ProtCfg.SettleSubsteps = 0;

		const ADO_NS::FDressedProtrusionPreservationReport PokeRep =
			ADO_NS::AuditDressedProtrusionAndAnatomyPreservation(BodyC, CoarseClothC, ProtCfg);
		TestFalse(TEXT("4a Narrow nipple poking through coarse cloth triangle interior MUST fail"), PokeRep.bPassed);
		TestTrue(FString::Printf(TEXT("4a Flags GARMENT_PROTRUSION_POKE_THROUGH (code=%s verts=%d minClr=%.2fmm)"),
			*PokeRep.FailureCode, PokeRep.StateBApexPokeVertexCount, PokeRep.StateBMinClearanceMm),
			PokeRep.FailureCodes.Contains(TEXT("GARMENT_PROTRUSION_POKE_THROUGH")) &&
			PokeRep.StateBApexPokeVertexCount >= 1 &&
			PokeRep.StateBMinClearanceMm < -5.0f);

		const ADO_NS::FDressedProtrusionPreservationReport OpenRep =
			ADO_NS::AuditDressedProtrusionAndAnatomyPreservation(BodyC, OpenNeckC, ProtCfg);
		TestFalse(FString::Printf(TEXT("4b Bare nipple outside open-neckline cloth does NOT false-fire poke (code=%s verts=%d)"),
			*OpenRep.FailureCode, OpenRep.StateBApexPokeVertexCount),
			OpenRep.FailureCodes.Contains(TEXT("GARMENT_PROTRUSION_POKE_THROUGH")));

		const ADO_NS::FDressedProtrusionPreservationReport LiningRep =
			ADO_NS::AuditDressedProtrusionAndAnatomyPreservation(BodyC, ObliqueLiningC, ProtCfg);
		TestFalse(FString::Printf(TEXT("4c Grazing oblique lining (Dot~0.14) behind bare skin does NOT false-fire poke (code=%s verts=%d)"),
			*LiningRep.FailureCode, LiningRep.StateBApexPokeVertexCount),
			LiningRep.FailureCodes.Contains(TEXT("GARMENT_PROTRUSION_POKE_THROUGH")));

		const ADO_NS::FDressedProtrusionPreservationReport RidgeRep =
			ADO_NS::AuditDressedProtrusionAndAnatomyPreservation(BodyC, ConvexRidgeC, ProtCfg);
		TestTrue(FString::Printf(TEXT("4d Piercing tip over convex garment ridge catches GARMENT_PROTRUSION_POKE_THROUGH via pseudonormal tie-break (code=%s verts=%d minClr=%.2fmm)"),
			*RidgeRep.FailureCode, RidgeRep.StateBApexPokeVertexCount, RidgeRep.StateBMinClearanceMm),
			RidgeRep.FailureCodes.Contains(TEXT("GARMENT_PROTRUSION_POKE_THROUGH")) &&
			RidgeRep.StateBApexPokeVertexCount >= 1);

		TestAct->Destroy();
	}
#endif

	// ============================================================================================================
	// 5. Extreme-Pose: Rear-Glute Shelf Overhang, Skin Poke, & Gravity-Aligned Drape
	// ============================================================================================================
#if ADO_WITH_EXTREME_POSE_OPTICS
	{
		auto MakeBaseAllFours = []()
		{
			TArray<ADO_NS::FExtremePoseCheckpointSample> Cps;
			auto Add = [&](float T, float Pitch, float Hip, float Knee, float PelvH, float TentMm, float RearDrop, float ShelfMm, float PelvBalMm)
			{
				ADO_NS::FExtremePoseCheckpointSample S;
				S.TimeSec = T;
				S.TorsoPitchFromUpDeg = Pitch;
				S.bTorsoFacingDown = true;
				S.MaxHipFlexionDeg = Hip;
				S.MaxKneeFlexionDeg = Knee;
				S.PelvisHeightAboveFloorCm = PelvH;
				S.BodiceGravityTentDropMm = TentMm;
				S.RearHemGravityDropDeg = RearDrop;
				S.PosteriorPelvisShelfOverhangMm = ShelfMm;
				S.PelvisFoldBalloonDeltaMm = PelvBalMm;
				S.HemMeanAboveFloorCm = 18.0f;
				Cps.Add(S);
			};
			Add(0.0f, 3.0f, 6.0f, 5.0f, 92.0f, 0.0f, 88.0f, 0.0f, 0.0f);
			Add(1.0f, 88.8f, 92.0f, 115.0f, 48.0f, 22.0f, 43.0f, 18.0f, 0.0f);
			Add(2.0f, 4.0f, 8.0f, 6.0f, 92.0f, 0.0f, 86.0f, 0.0f, 0.0f);
			return Cps;
		};

		ADO_NS::FExtremePoseOpticsConfig EpCfg;
		EpCfg.GarmentStyle = TEXT("tunic");

		// 5a: All-Fours rigid rear-glute horizontal shelf (95 mm > 55 mm) fails EXTREME_POSE_REAR_PELVIS_SHELF_OVERHANG
		// even when bottom-hem drop angle (43 deg >= 22 deg) passes!
		{
			TArray<ADO_NS::FExtremePoseCheckpointSample> ShelfCps = MakeBaseAllFours();
			ShelfCps[1].PosteriorPelvisShelfOverhangMm = 95.0f;
			const ADO_NS::FExtremePoseOpticsReport Rep = ADO_NS::EvaluateExtremePoseFromCheckpoints(ShelfCps, 92.0f, 18.0f, true, EpCfg);
			TestFalse(TEXT("5a 95 mm rear-glute shelf overhang fails"), Rep.bPassed);
			TestEqual(TEXT("5a FailureCode == EXTREME_POSE_REAR_PELVIS_SHELF_OVERHANG"),
				Rep.FailureCode, FString(TEXT("EXTREME_POSE_REAR_PELVIS_SHELF_OVERHANG")));
			TestTrue(TEXT("5a PeakPosteriorPelvisShelfMm == 95.0"), FMath::IsNearlyEqual(Rep.PeakPosteriorPelvisShelfMm, 95.0f, 0.1f));
		}

		// 5b: Skin poke anywhere fails with one cause and says which bone is nearest; the allowed count is an option
		{
			TArray<ADO_NS::FExtremePoseCheckpointSample> AxillaCps = MakeBaseAllFours();
			AxillaCps[1].BodyPokeVertCount = 5;
			AxillaCps[1].DeepestPokeMm = 4.0f;
			AxillaCps[1].DeepestPokeNearestBone = TEXT("upperarm_l");
			const ADO_NS::FExtremePoseOpticsReport Rep = ADO_NS::EvaluateExtremePoseFromCheckpoints(AxillaCps, 92.0f, 18.0f, true, EpCfg);
			TestFalse(TEXT("5b Skin poke fails"), Rep.bPassed);
			TestEqual(TEXT("5b FailureCode == GARMENT_BODY_POKE_THROUGH"),
				Rep.FailureCode, FString(TEXT("GARMENT_BODY_POKE_THROUGH")));
			TestEqual(TEXT("5b Nearest bone reported"), Rep.DeepestPokeNearestBone, FString(TEXT("upperarm_l")));
			ADO_NS::FExtremePoseOpticsConfig LenientCfg = EpCfg;
			LenientCfg.MaxAllowedBodyPokeVertCount = 5;
			TestTrue(TEXT("5b Allowed count is an option"), ADO_NS::EvaluateExtremePoseFromCheckpoints(AxillaCps, 92.0f, 18.0f, true, LenientCfg).bPassed);
		}

		// 5c: Gravity-aligned downward pelvis sag on loose inverted tunic does NOT false-fire collider ballooning,
		// while fitted garment OR non-inverted upright kneel STILL fires EXTREME_POSE_PELVIS_COLLIDER_BALLOON!
		{
			TArray<ADO_NS::FExtremePoseCheckpointSample> LooseGravCps = MakeBaseAllFours();
			LooseGravCps[1].PelvisFoldBalloonDeltaMm = 120.0f;
			const ADO_NS::FExtremePoseOpticsReport LoosePass = ADO_NS::EvaluateExtremePoseFromCheckpoints(LooseGravCps, 92.0f, 18.0f, true, EpCfg);
			TestTrue(FString::Printf(TEXT("5c1 Loose inverted tunic ignores gravity-aligned pelvis sag (code=%s)"), *LoosePass.FailureCode),
				LoosePass.bPassed);

			ADO_NS::FExtremePoseOpticsConfig FittedCfg = EpCfg;
			FittedCfg.GarmentStyle = TEXT("fitted");
			const ADO_NS::FExtremePoseOpticsReport FittedFail = ADO_NS::EvaluateExtremePoseFromCheckpoints(LooseGravCps, 92.0f, 18.0f, true, FittedCfg);
			TestEqual(TEXT("5c2 Fitted garment still catches EXTREME_POSE_PELVIS_COLLIDER_BALLOON"),
				FittedFail.FailureCode, FString(TEXT("EXTREME_POSE_PELVIS_COLLIDER_BALLOON")));

			TArray<ADO_NS::FExtremePoseCheckpointSample> UprightKneelCps = MakeBaseAllFours();
			UprightKneelCps[1].TorsoPitchFromUpDeg = 22.0f; // upright kneeling in prayer, NOT gravity-inverted!
			UprightKneelCps[1].MaxHipFlexionDeg = 85.0f;
			UprightKneelCps[1].PelvisFoldBalloonDeltaMm = 60.0f;
			const ADO_NS::FExtremePoseOpticsReport KneelFail = ADO_NS::EvaluateExtremePoseFromCheckpoints(UprightKneelCps, 92.0f, 18.0f, true, EpCfg);
			TestEqual(TEXT("5c3 Upright kneeling loose tunic still catches EXTREME_POSE_PELVIS_COLLIDER_BALLOON"),
				KneelFail.FailureCode, FString(TEXT("EXTREME_POSE_PELVIS_COLLIDER_BALLOON")));
		}
	}
#endif

	// ============================================================================================================
	// 6. Targeted Component Visibility A/B Performance Delta Optics
	// ============================================================================================================
#if ADO_WITH_PERF_OPTICS
	{
		const FADOComponentPerfDeltaReport NullCompRep = Sub->RunComponentVisibilityPerformanceDeltaOptics(nullptr);
		TestFalse(TEXT("6a Null component fails closed"), NullCompRep.bPassed);
		TestEqual(TEXT("6a FailureCode == PERF_COMPONENT_INVALID_TARGET"),
			NullCompRep.FailureCode, FString(TEXT("PERF_COMPONENT_INVALID_TARGET")));

		FPreviewScene Scene(FPreviewScene::ConstructionValues().SetCreatePhysicsScene(false));
		UWorld* W = Scene.GetWorld();
		AActor* PerfAct = W->SpawnActor<AActor>();
		UStaticMeshComponent* PerfComp = NewObject<UStaticMeshComponent>(PerfAct, TEXT("Wave8PerfCube"));
		PerfComp->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")));
		PerfAct->SetRootComponent(PerfComp);
		PerfComp->RegisterComponent();
		PerfComp->SetVisibility(true, false);

		const FADOComponentPerfDeltaReport LiveRep = Sub->RunComponentVisibilityPerformanceDeltaOptics(
			PerfComp, 1, 3, 50.0f, 50.0f, 50.0f, 0.0f, true);
		TestTrue(FString::Printf(TEXT("6b Live component perf A/B passes with generous budget (code=%s vis=%.2fms hid=%.2fms bucket=%s)"),
			*LiveRep.FailureCode, LiveRep.VisibleMedianFrameMs, LiveRep.HiddenMedianFrameMs, *LiveRep.PrimaryCostBucket),
			LiveRep.bPassed && LiveRep.TargetComponentName == TEXT("Wave8PerfCube"));
		TestTrue(TEXT("6b Restores initial visibility == true"), PerfComp->IsVisible());
		TSharedPtr<FJsonObject> PerfJson;
		TestTrue(TEXT("6b SummaryJson valid"), IsValidWave8Json(LiveRep.SummaryJson, PerfJson));
		PerfAct->Destroy();
	}
#endif

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
