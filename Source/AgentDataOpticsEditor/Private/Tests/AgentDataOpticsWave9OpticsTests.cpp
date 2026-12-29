// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Analytical -NullRHI calibration tests for Wave 9 ADO fixes & blind-spot upgrades:
//  1. ADO_PerfOptics: multi-frame median ProfileGPU pass aggregation (drops 1-frame spikes),
//     untruncated baseline (BaselineDispatchCount==0 -> BaselineSelfMs==0.0), and ClothGpuOrPostDeformer vs ChaosClothCpu bucketing
//  2. ADO_Groom: GROOM_GRAVITY_NO_HEAD_PITCH fail-closed when head never pitches >= MinHeadPitch (unless bAllowStaticLivePose=true)
//  3. ADO_ClothTemporalJitterOptics: TopOffenders sorts failing Skirt/Hem offenders ahead of passing Bust vertices
//  4. ADO_OpticsShared + ADO_GarmentFit: IsExcludedMetaHumanInternalSlotName & BuildExcludedHiddenMaterialVertexMask exclude M_Hide/Face shells
//  5. ADO_GarmentFit: gravity-inverted pose detection (bDetectedGravityInvertedPose) defers standing chest hover on loose styles
//  6. ADO_ExtremePoseOptics: quadruped floating hands / thumb kickstand (EXTREME_POSE_FLOATING_HANDS_GAP, zero false positive on KneelPrayer)
//     and floor-pooled hem self-intersection (EXTREME_POSE_FLOOR_HEM_SELF_INTERSECTION)

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "ADO/ADO_ClothTemporalJitterOptics.h"
#include "ADO/ADO_ExtremePoseOptics.h"
#include "ADO/ADO_GarmentFit.h"
#include "ADO/ADO_Groom.h"
#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PerfOptics.h"
#include "AgentDataOpticsSubsystem.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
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
	static bool IsValidWave9Json(const FString& JsonStr, TSharedPtr<FJsonObject>& OutObj)
	{
		OutObj.Reset();
		if (JsonStr.IsEmpty()) return false;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonStr);
		return FJsonSerializer::Deserialize(Reader, OutObj) && OutObj.IsValid();
	}

	static TStrongObjectPtr<UStaticMesh> BuildWave9TwoSectionCylinder(
		const TCHAR* Name,
		UMaterialInterface* Mat0,
		FName Slot0Name,
		UMaterialInterface* Mat1,
		FName Slot1Name,
		float RadiusCm,
		float HeightCm,
		float HiddenSpikeOutwardCm,
		float AnteriorChestBulgeCm = 0.0f)
	{
		TStrongObjectPtr<UStaticMesh> Mesh(NewObject<UStaticMesh>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), FName(Name)),
			RF_Transient));
		Mesh->SetNumSourceModels(1);
		Mesh->GetSourceModel(0).BuildSettings.bRecomputeNormals = true;
		Mesh->GetSourceModel(0).BuildSettings.bRecomputeTangents = true;
		Mesh->GetSourceModel(0).BuildSettings.bRemoveDegenerates = false;
		Mesh->GetStaticMaterials().Add(FStaticMaterial(Mat0, Slot0Name));
		if (Mat1 != nullptr && HiddenSpikeOutwardCm > 0.0f)
		{
			Mesh->GetStaticMaterials().Add(FStaticMaterial(Mat1, Slot1Name));
		}

		FMeshDescription* MD = Mesh->CreateMeshDescription(0);
		FStaticMeshAttributes Attrs(*MD);
		Attrs.Register();
		const FPolygonGroupID PG0 = MD->CreatePolygonGroup();
		Attrs.GetPolygonGroupMaterialSlotNames()[PG0] = Slot0Name;

		constexpr int32 Rings = 12;
		constexpr int32 Segs = 16;
		TArray<FVertexID> VIds;
		VIds.SetNum(Rings * Segs);
		for (int32 r = 0; r < Rings; ++r)
		{
			const float Z = HeightCm * static_cast<float>(r) / static_cast<float>(Rings - 1);
			const float ZNorm = static_cast<float>(r) / static_cast<float>(Rings - 1);
			const float ChestWeight = (AnteriorChestBulgeCm > 0.0f && ZNorm >= 0.45f && ZNorm <= 0.80f)
				? FMath::Sin(PI * (ZNorm - 0.45f) / 0.35f)
				: 0.0f;
			for (int32 s = 0; s < Segs; ++s)
			{
				const float Ang = 2.0f * PI * static_cast<float>(s) / static_cast<float>(Segs);
				const float CosA = FMath::Cos(Ang);
				const float SinA = FMath::Sin(Ang);
				const float ExtraY = (SinA > 0.25f) ? (AnteriorChestBulgeCm * ChestWeight * SinA) : 0.0f;
				const FVertexID V = MD->CreateVertex();
				Attrs.GetVertexPositions()[V] = FVector3f(RadiusCm * CosA, RadiusCm * SinA + ExtraY, Z);
				VIds[r * Segs + s] = V;
			}
		}

		auto AddTri = [&](FPolygonGroupID PG, FVertexID A, FVertexID B, FVertexID C)
		{
			const FVertexInstanceID IA = MD->CreateVertexInstance(A);
			const FVertexInstanceID IB = MD->CreateVertexInstance(B);
			const FVertexInstanceID IC = MD->CreateVertexInstance(C);
			Attrs.GetVertexInstanceUVs().Set(IA, 0, FVector2f(0.0f, 0.0f));
			Attrs.GetVertexInstanceUVs().Set(IB, 0, FVector2f(1.0f, 0.0f));
			Attrs.GetVertexInstanceUVs().Set(IC, 0, FVector2f(0.5f, 1.0f));
			MD->CreateTriangle(PG, { IA, IB, IC });
		};

		for (int32 r = 0; r + 1 < Rings; ++r)
		{
			for (int32 s = 0; s < Segs; ++s)
			{
				const int32 sNext = (s + 1) % Segs;
				const FVertexID V00 = VIds[r * Segs + s];
				const FVertexID V01 = VIds[r * Segs + sNext];
				const FVertexID V10 = VIds[(r + 1) * Segs + s];
				const FVertexID V11 = VIds[(r + 1) * Segs + sNext];
				// Outward normal pointing radially outward in UE LH coordinates
				AddTri(PG0, V00, V10, V11);
				AddTri(PG0, V00, V11, V01);
			}
		}

		// Optional second section (e.g. M_Hide) protruding outward past the outer garment shell along +Y
		if (Mat1 != nullptr && HiddenSpikeOutwardCm > 0.0f)
		{
			const FPolygonGroupID PG1 = MD->CreatePolygonGroup();
			Attrs.GetPolygonGroupMaterialSlotNames()[PG1] = Slot1Name;
			const float BaseY = RadiusCm + HiddenSpikeOutwardCm;
			const float MidZ = HeightCm * 0.72f;
			const FVertexID H0 = MD->CreateVertex();
			const FVertexID H1 = MD->CreateVertex();
			const FVertexID H2 = MD->CreateVertex();
			const FVertexID H3 = MD->CreateVertex();
			Attrs.GetVertexPositions()[H0] = FVector3f(-3.0f, BaseY, MidZ - 3.0f);
			Attrs.GetVertexPositions()[H1] = FVector3f(3.0f, BaseY, MidZ - 3.0f);
			Attrs.GetVertexPositions()[H2] = FVector3f(3.0f, BaseY, MidZ + 3.0f);
			Attrs.GetVertexPositions()[H3] = FVector3f(-3.0f, BaseY, MidZ + 3.0f);
			AddTri(PG1, H0, H1, H2);
			AddTri(PG1, H0, H2, H3);
		}

		Mesh->CommitMeshDescription(0);
		Mesh->Build(true);
		return Mesh;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAgentDataOpticsWave9OpticsTest,
	"AgentDataOptics.Wave9Optics",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAgentDataOpticsWave9OpticsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("AgentDataOpticsSubsystem available"), Sub);
	if (!Sub) return false;

	// ============================================================================================================
	// 1. ADO_PerfOptics: Multi-frame median ProfileGPU pass aggregation, untruncated baseline & bucket attribution
	// ============================================================================================================
#if ADO_WITH_PERF_OPTICS
	{
		auto MakePass = [](const TCHAR* Name, const TCHAR* Path, float SelfMs, int32 Dispatches)
		{
			ADO_NS::FPerfGpuPassEntry E;
			E.EventName = Name;
			E.FullPath = Path;
			E.Queue = TEXT("Graphics");
			E.ExclusiveSelfMs = SelfMs;
			E.InclusiveMs = SelfMs;
			E.DispatchCount = Dispatches;
			return E;
		};

		// 1a: 3-frame median drops 1-frame transient InstanceCull/ScatterUpload spike (0, 14.5, 0 -> median 0)
		TArray<TArray<ADO_NS::FPerfGpuPassEntry>> Frames;
		Frames.SetNum(3);
		Frames[0].Add(MakePass(TEXT("PhysicsDirector_ClothSkinContact"), TEXT("Scene/ClothSkinContact"), 2.0f, 1));
		Frames[0].Add(MakePass(TEXT("BasePass"), TEXT("Scene/BasePass"), 1.0f, 1));
		Frames[1].Add(MakePass(TEXT("PhysicsDirector_ClothSkinContact"), TEXT("Scene/ClothSkinContact"), 2.2f, 1));
		Frames[1].Add(MakePass(TEXT("BasePass"), TEXT("Scene/BasePass"), 1.2f, 1));
		Frames[1].Add(MakePass(TEXT("InstanceCull_OneFrameSpike"), TEXT("Scene/InstanceCull_OneFrameSpike"), 14.5f, 1));
		Frames[2].Add(MakePass(TEXT("PhysicsDirector_ClothSkinContact"), TEXT("Scene/ClothSkinContact"), 2.1f, 1));
		Frames[2].Add(MakePass(TEXT("BasePass"), TEXT("Scene/BasePass"), 1.1f, 1));

		TArray<ADO_NS::FPerfGpuPassEntry> MedianPasses;
		ADO_NS::AggregateProfileGpuPassSamplesMedian(Frames, MedianPasses);
		float ClothContactMs = -1.0f;
		float SpikeMs = -1.0f;
		for (const ADO_NS::FPerfGpuPassEntry& P : MedianPasses)
		{
			if (P.EventName == TEXT("PhysicsDirector_ClothSkinContact")) ClothContactMs = P.ExclusiveSelfMs;
			if (P.EventName == TEXT("InstanceCull_OneFrameSpike")) SpikeMs = P.ExclusiveSelfMs;
		}
		TestTrue(FString::Printf(TEXT("1a ClothSkinContact median == 2.10 ms (actual %.3f)"), ClothContactMs),
			FMath::IsNearlyEqual(ClothContactMs, 2.10f, 0.01f));
		TestTrue(FString::Printf(TEXT("1a 1-frame spike median dropped to 0.0 ms (actual %.3f)"), SpikeMs),
			SpikeMs <= 0.001f);

		// 1b: Untruncated pass diff -> BaselineDispatchCount==0 has BaselineSelfMs==0.0 (never fake 0.0522!),
		//     and GPU post-cloth FSceneViewExtension classifies as ClothGpuOrPostDeformer (NOT ChaosClothCpu!)
		TArray<ADO_NS::FPerfGpuPassEntry> VisPasses;
		VisPasses.Add(MakePass(TEXT("PhysicsDirector_ClothSkinContact"), TEXT("Scene/ClothSkinContact"), 3.50f, 1));
		VisPasses.Add(MakePass(TEXT("BasePass"), TEXT("Scene/BasePass"), 1.20f, 1));
		TArray<ADO_NS::FPerfGpuPassEntry> HidPasses;
		HidPasses.Add(MakePass(TEXT("BasePass"), TEXT("Scene/BasePass"), 1.00f, 1));

		ADO_NS::FComponentPerfDeltaReport GpuPostClothRep;
		GpuPostClothRep.AddedFrameMs = 4.0f;
		GpuPostClothRep.AddedGpuMs = 3.8f;
		GpuPostClothRep.AddedGameThreadMs = -0.02f;
		GpuPostClothRep.bHasActiveClothSim = true;
		GpuPostClothRep.ClothSimOnlyDeltaFrameMs = 3.2f;
		GpuPostClothRep.ClothSimOnlyDeltaGameThreadMs = 0.04f;
		GpuPostClothRep.ClothSimOnlyDeltaGpuMs = 3.1f;
		ADO_NS::EvaluateComponentPerfPassDeltasAndBucket(VisPasses, HidPasses, GpuPostClothRep);

		TestTrue(TEXT("1b TopAddedGpuPasses non-empty"), GpuPostClothRep.TopAddedGpuPasses.Num() >= 1);
		if (GpuPostClothRep.TopAddedGpuPasses.Num() >= 1)
		{
			const ADO_NS::FPerfPassDeltaEntry& Top = GpuPostClothRep.TopAddedGpuPasses[0];
			TestEqual(TEXT("1b Top pass is ClothSkinContact"), Top.EventName, FString(TEXT("PhysicsDirector_ClothSkinContact")));
			TestEqual(TEXT("1b BaselineDispatchCount == 0"), Top.BaselineDispatchCount, 0);
			TestTrue(FString::Printf(TEXT("1b BaselineSelfMs == 0.0 when absent (actual %.4f)"), Top.BaselineSelfMs),
				FMath::IsNearlyZero(Top.BaselineSelfMs, 1.0e-5f));
			TestTrue(FString::Printf(TEXT("1b DeltaSelfMs == 3.50 ms (actual %.3f)"), Top.DeltaSelfMs),
				FMath::IsNearlyEqual(Top.DeltaSelfMs, 3.50f, 0.01f));
		}
		TestTrue(FString::Printf(TEXT("1b AddedSceneExtensionOrSkinCacheGpuMs >= 3.4 ms (actual %.2f)"),
			GpuPostClothRep.AddedSceneExtensionOrSkinCacheGpuMs),
			GpuPostClothRep.AddedSceneExtensionOrSkinCacheGpuMs >= 3.4f);
		TestEqual(TEXT("1b PrimaryCostBucket == ClothGpuOrPostDeformer (not ChaosClothCpu!)"),
			GpuPostClothRep.PrimaryCostBucket, FString(TEXT("ClothGpuOrPostDeformer")));

		// 1c: Genuine CPU Chaos Cloth GameThread spike STILL classifies as ChaosClothCpu
		ADO_NS::FComponentPerfDeltaReport CpuClothRep;
		CpuClothRep.AddedFrameMs = 4.2f;
		CpuClothRep.AddedGpuMs = 0.3f;
		CpuClothRep.AddedGameThreadMs = 3.5f;
		CpuClothRep.bHasActiveClothSim = true;
		CpuClothRep.ClothSimOnlyDeltaFrameMs = 3.8f;
		CpuClothRep.ClothSimOnlyDeltaGameThreadMs = 3.4f;
		CpuClothRep.ClothSimOnlyDeltaGpuMs = 0.1f;
		ADO_NS::EvaluateComponentPerfPassDeltasAndBucket(HidPasses, HidPasses, CpuClothRep);
		TestEqual(TEXT("1c CPU ChaosCloth GameThread bottleneck still classifies as ChaosClothCpu"),
			CpuClothRep.PrimaryCostBucket, FString(TEXT("ChaosClothCpu")));

		// 1d: Partial ProfileGPU failure (VisPasses populated, HidPasses empty) MUST NOT diff against empty baseline
		ADO_NS::FComponentPerfDeltaReport PartialFailRep;
		PartialFailRep.AddedFrameMs = 3.0f;
		PartialFailRep.AddedGpuMs = 3.0f;
		PartialFailRep.bHasActiveClothSim = true;
		TArray<ADO_NS::FPerfGpuPassEntry> EmptyPasses;
		ADO_NS::EvaluateComponentPerfPassDeltasAndBucket(VisPasses, EmptyPasses, PartialFailRep);
		TestEqual(TEXT("1d Partial ProfileGPU failure emits 0 TopAddedGpuPasses"), PartialFailRep.TopAddedGpuPasses.Num(), 0);
		TestTrue(TEXT("1d Partial ProfileGPU failure emits 0.0 AddedSceneExtensionOrSkinCacheGpuMs"),
			FMath::IsNearlyZero(PartialFailRep.AddedSceneExtensionOrSkinCacheGpuMs, 1.0e-5f));

		// 1e: bClothDeltaIsGpuDriven (bUsedHardwareRhi=true, GT=1.2ms, GPU=4.0ms > 2*GT, empty passes -> ClothGpuOrPostDeformer)
		ADO_NS::FComponentPerfDeltaReport GpuDrivenNoPassRep;
		GpuDrivenNoPassRep.bUsedHardwareRhi = true;
		GpuDrivenNoPassRep.bHasActiveClothSim = true;
		GpuDrivenNoPassRep.AddedFrameMs = 4.5f;
		GpuDrivenNoPassRep.AddedGpuMs = 4.2f;
		GpuDrivenNoPassRep.AddedGameThreadMs = 1.2f;
		GpuDrivenNoPassRep.ClothSimOnlyDeltaFrameMs = 4.0f;
		GpuDrivenNoPassRep.ClothSimOnlyDeltaGameThreadMs = 1.2f;
		GpuDrivenNoPassRep.ClothSimOnlyDeltaGpuMs = 4.0f;
		ADO_NS::EvaluateComponentPerfPassDeltasAndBucket(EmptyPasses, EmptyPasses, GpuDrivenNoPassRep);
		TestEqual(TEXT("1e GPU-driven cloth delta (GT=1.2ms, GPU=4.0ms) classifies as ClothGpuOrPostDeformer without hard 1ms cliff"),
			GpuDrivenNoPassRep.PrimaryCostBucket, FString(TEXT("ClothGpuOrPostDeformer")));

		// 1f: Plain non-cloth StaticMesh with UpdateAllPrimitiveSceneInfos spike MUST NOT classify as ClothGpuOrPostDeformer
		TArray<ADO_NS::FPerfGpuPassEntry> StaticVisPasses;
		StaticVisPasses.Add(MakePass(TEXT("UpdateAllPrimitiveSceneInfos"), TEXT("Scene/UpdateAllPrimitiveSceneInfos"), 3.2f, 1));
		StaticVisPasses.Add(MakePass(TEXT("BasePass"), TEXT("Scene/BasePass"), 1.0f, 1));
		ADO_NS::FComponentPerfDeltaReport StaticMeshRep;
		StaticMeshRep.bUsedHardwareRhi = true;
		StaticMeshRep.bHasActiveClothSim = false;
		StaticMeshRep.bHasMeshDeformer = false;
		StaticMeshRep.AddedFrameMs = 3.5f;
		StaticMeshRep.AddedGpuMs = 3.4f;
		ADO_NS::EvaluateComponentPerfPassDeltasAndBucket(StaticVisPasses, HidPasses, StaticMeshRep);
		TestEqual(TEXT("1f Plain StaticMesh with UpdateAllPrimitiveSceneInfos classifies as ShaderOrGeometry"),
			StaticMeshRep.PrimaryCostBucket, FString(TEXT("ShaderOrGeometry")));
	}
#endif

	// ============================================================================================================
	// 2. ADO_Groom: GROOM_GRAVITY_NO_HEAD_PITCH fail-closed when head never pitches >= MinHeadPitch
	// ============================================================================================================
	{
		TArray<ADO_NS::FGroomGravityCheckpointInput> FlatCps;
		for (int32 i = 0; i < 4; ++i)
		{
			ADO_NS::FGroomGravityCheckpointInput C;
			C.TimeSec = static_cast<float>(i) * 0.5f;
			C.HeadPitchDownDeg = 4.0f; // upright — never bows!
			C.ValidSampledStrandCount = 64;
			FlatCps.Add(C);
		}
		ADO_NS::FGroomGravityDrapeConfig DefaultCfg;
		DefaultCfg.bAllowStaticLivePose = false;
		const ADO_NS::FGroomGravityDrapeReport FailRep = ADO_NS::EvaluateGroomGravityDrapeFromCheckpoints(FlatCps, 20.0f, DefaultCfg);
		TestFalse(TEXT("2a Unpitched static groom fails closed by default"), FailRep.bPassed);
		TestEqual(TEXT("2a FailureCode == GROOM_GRAVITY_NO_HEAD_PITCH"),
			FailRep.FailureCode, FString(TEXT("GROOM_GRAVITY_NO_HEAD_PITCH")));

		ADO_NS::FGroomGravityDrapeConfig OptInCfg = DefaultCfg;
		OptInCfg.bAllowStaticLivePose = true;
		const ADO_NS::FGroomGravityDrapeReport OptInRep = ADO_NS::EvaluateGroomGravityDrapeFromCheckpoints(FlatCps, 20.0f, OptInCfg);
		TestTrue(FString::Printf(TEXT("2b Explicit bAllowStaticLivePose=true permits static pose (code=%s)"), *OptInRep.FailureCode),
			OptInRep.bPassed);

		TArray<ADO_NS::FGroomGravityCheckpointInput> BowedCps = FlatCps;
		BowedCps[2].HeadPitchDownDeg = 78.0f;
		BowedCps[2].GravityTipShiftMm = 26.0f;
		BowedCps[2].GravityAlignmentRatio = 0.85f;
		const ADO_NS::FGroomGravityDrapeReport BowedRep = ADO_NS::EvaluateGroomGravityDrapeFromCheckpoints(BowedCps, 20.0f, DefaultCfg);
		TestTrue(FString::Printf(TEXT("2c Properly bowed clip passes with bAllowStaticLivePose=false (code=%s)"), *BowedRep.FailureCode),
			BowedRep.bPassed);
	}

	// ============================================================================================================
	// 3. ADO_ClothTemporalJitterOptics: TopOffenders ranks failing Skirt ahead of passing Bust
	// ============================================================================================================
#if ADO_WITH_CLOTH_TEMPORAL_JITTER
	{
		constexpr int32 NumFrames = 16;
		constexpr int32 NumVerts = 24;
		TBitArray<> BustMask(false, NumVerts);
		for (int32 v = 0; v < 12; ++v) BustMask[v] = true;

		TArray<FTransform> RigidXfs;
		TArray<TArray<FVector>> Frames;
		RigidXfs.SetNum(NumFrames);
		Frames.SetNum(NumFrames);
		for (int32 f = 0; f < NumFrames; ++f)
		{
			RigidXfs[f] = FTransform::Identity;
			Frames[f].SetNum(NumVerts);
			const double Sign = ((f % 2) == 0) ? 1.0 : -1.0;
			for (int32 v = 0; v < NumVerts; ++v)
			{
				const bool bBust = (v < 12);
				const FVector P(-6.0 + static_cast<double>(v % 6) * 2.4, 12.0, bBust ? 122.0 : 30.0);
				// Bust oscillates mildly (+/-0.10 mm -> passes bust gate); Skirt snaps violently (+/-2.0 cm = 40 mm!)
				Frames[f][v] = bBust ? (P + FVector(0.0, Sign * 0.01, 0.0)) : (P + FVector(0.0, Sign * 2.0, 0.0));
			}
		}

		ADO_NS::FClothTemporalJitterConfig Cfg;
		const ADO_NS::FClothTemporalJitterReport Rep = ADO_NS::EvaluateClothTemporalJitterFromFrames(
			Frames, nullptr, &Frames, &RigidXfs, &BustMask, Cfg);
		TestFalse(TEXT("3a Violent skirt snap fails global gate"), Rep.bPassed);
		TestTrue(TEXT("3a TopOffenders populated"), Rep.TopOffenders.Num() > 0);
		if (Rep.TopOffenders.Num() > 0)
		{
			TestTrue(FString::Printf(TEXT("3a TopOffenders[0] is failing non-Bust skirt snap >= 20 mm (actual region=%s sev=%.1fmm)"),
				*Rep.TopOffenders[0].RegionName, Rep.TopOffenders[0].SeverityMm),
				Rep.TopOffenders[0].RegionName != TEXT("Bust") && Rep.TopOffenders[0].SeverityMm >= 20.0f);
		}
	}
#endif

	// ============================================================================================================
	// 4 & 5. MetaHuman M_Hide exclusion + GarmentFit gravity-inverted pose detection
	// ============================================================================================================
	{
		// 4a: Slot name filter exact calibration
		TestTrue(TEXT("4a Excludes M_Hide"), ADO_NS::IsExcludedMetaHumanInternalSlotName(TEXT("M_Hide")));
		TestTrue(TEXT("4a Excludes MID_M_Hide_0"), ADO_NS::IsExcludedMetaHumanInternalSlotName(TEXT("MID_M_Hide_0")));
		TestTrue(TEXT("4a Excludes MI_EyeOcclusion on Face"), ADO_NS::IsExcludedMetaHumanInternalSlotName(TEXT("MI_EyeOcclusion"), true));
		TestTrue(TEXT("4a Excludes M_Tearline on Face"), ADO_NS::IsExcludedMetaHumanInternalSlotName(TEXT("M_Tearline"), true));
		TestTrue(TEXT("4a Excludes MI_Teeth on Face"), ADO_NS::IsExcludedMetaHumanInternalSlotName(TEXT("MI_Teeth"), true));
		TestFalse(TEXT("4a Keeps MI_Body_Skin"), ADO_NS::IsExcludedMetaHumanInternalSlotName(TEXT("MI_Body_Skin"), false));
		TestFalse(TEXT("4a Keeps MI_Head_Skin on Face"), ADO_NS::IsExcludedMetaHumanInternalSlotName(TEXT("MI_Head_Skin"), true));
		TestFalse(TEXT("4a Keeps M_Leather_Cowhide (must not substring-match 'hide')"),
			ADO_NS::IsExcludedMetaHumanInternalSlotName(TEXT("M_Leather_Cowhide"), false));

		// 4b & 5: Spawn two-section body (MI_Body_Skin + protruding M_Hide spike) and outer tunic cylinder
		FPreviewScene Scene(FPreviewScene::ConstructionValues().SetCreatePhysicsScene(false));
		UWorld* W = Scene.GetWorld();
		UMaterial* DefaultMat = UMaterial::GetDefaultMaterial(MD_Surface);

		TStrongObjectPtr<UStaticMesh> BodyMesh = BuildWave9TwoSectionCylinder(
			TEXT("W9_BodyWithMHide"), DefaultMat, FName(TEXT("MI_Body_Skin")),
			DefaultMat, FName(TEXT("M_Hide")), 15.0f, 120.0f, 8.0f);
		TStrongObjectPtr<UStaticMesh> TunicMesh = BuildWave9TwoSectionCylinder(
			TEXT("W9_TunicCylinder"), DefaultMat, FName(TEXT("MI_Tunic")),
			nullptr, NAME_None, 16.0f, 120.0f, 0.0f);

		AActor* Act = W->SpawnActor<AActor>();
		UStaticMeshComponent* BodyC = NewObject<UStaticMeshComponent>(Act, TEXT("W9Body"));
		BodyC->SetStaticMesh(BodyMesh.Get());
		Act->SetRootComponent(BodyC);
		BodyC->RegisterComponent();

		UStaticMeshComponent* TunicC = NewObject<UStaticMeshComponent>(Act, TEXT("W9Tunic"));
		TunicC->SetStaticMesh(TunicMesh.Get());
		TunicC->SetupAttachment(BodyC);
		TunicC->RegisterComponent();

		TBitArray<> HiddenMask;
		const bool bFoundHidden = ADO_NS::BuildExcludedHiddenMaterialVertexMask(BodyC, 0, HiddenMask, false);
		TestTrue(TEXT("4b BuildExcludedHiddenMaterialVertexMask detects M_Hide section"), bFoundHidden && HiddenMask.CountSetBits() >= 4);

		// Upright check: M_Hide spike (+8 cm past body, +7 cm past tunic) MUST NOT trigger poke-through!
		const FADOGarmentFitReport UprightRep = Sub->RunGarmentFitDataOptics(BodyC, TunicC, TEXT(""), 128, 18.0f, 14.0f, 22.0f, 28.0f, -1.0f, TEXT("tunic"));
		TestFalse(TEXT("4b Upright pose is not gravity-inverted"), UprightRep.bDetectedGravityInvertedPose);
		TestEqual(FString::Printf(TEXT("4b M_Hide spike excluded -> 0 poke vertices (actual %d, code=%s)"),
			UprightRep.TotalPokeThroughVertexCount, *UprightRep.FailureCode),
			UprightRep.TotalPokeThroughVertexCount, 0);

		// Inverted check: use a loose tunic whose shoulders/collar stay seated (+10 mm) while anterior chest tents
		// +45 mm along +Y (downward -Z when pitched 85 deg forward via Roll=+85 deg in UE RotationTranslationMatrix).
		TStrongObjectPtr<UStaticMesh> TentedTunicMesh = BuildWave9TwoSectionCylinder(
			TEXT("W9_TentedTunic"), DefaultMat, FName(TEXT("MI_Tunic")),
			nullptr, NAME_None, 16.0f, 120.0f, 0.0f, 4.5f);
		TunicC->SetStaticMesh(TentedTunicMesh.Get());
		const FADOGarmentFitReport UprightTentedRep = Sub->RunGarmentFitDataOptics(BodyC, TunicC, TEXT(""), 128, 18.0f, 14.0f, 22.0f, 28.0f, -1.0f, TEXT("tunic"));
		TestFalse(FString::Printf(TEXT("5a Same +45 mm chest tenting fails upright (code=%s upperChestP90=%.1fmm)"),
			*UprightTentedRep.FailureCode, UprightTentedRep.UpperChestP90Mm),
			UprightTentedRep.bPassed);

		BodyC->SetWorldRotation(FRotator(0.0, 0.0, 85.0));
		const FADOGarmentFitReport InvertedRep = Sub->RunGarmentFitDataOptics(BodyC, TunicC, TEXT(""), 128, 18.0f, 14.0f, 22.0f, 28.0f, -1.0f, TEXT("tunic"));
		TestTrue(FString::Printf(TEXT("5b 85-deg forward pitch sets bDetectedGravityInvertedPose (pitch=%.1fdeg)"),
			InvertedRep.DetectedTorsoPitchFromUpDeg),
			InvertedRep.bDetectedGravityInvertedPose && InvertedRep.DetectedTorsoPitchFromUpDeg >= 80.0f && InvertedRep.DetectedTorsoPitchFromUpDeg <= 90.0f);
		TestTrue(FString::Printf(TEXT("5c Loose tunic inverted pose passes & defers chest hover (code=%s upperChestP90=%.1fmm)"),
			*InvertedRep.FailureCode, InvertedRep.UpperChestP90Mm),
			InvertedRep.bPassed && InvertedRep.SummaryLog.Contains(TEXT("GravityInverted:UseExtremePose")));

		// Verify Deformer Ablation report exposes Wave 9 collar-rim fields & valid JSON
		const FADOGarmentDeformerAblationReport AblRep = Sub->RunGarmentDeformerAblationOptics(BodyC, TunicC, TEXT(""), 128, 25.0f, 75.0f, 8.0f, 10.0f);
		TSharedPtr<FJsonObject> AblJson;
		TestTrue(TEXT("5c Deformer ablation SummaryJson valid and includes max_collar_rim_over_push_mm"),
			IsValidWave9Json(AblRep.SummaryJson, AblJson) && AblJson->HasField(TEXT("max_collar_rim_over_push_mm")));

		Act->Destroy();
	}

	// ============================================================================================================
	// 6. ADO_ExtremePoseOptics: Quadruped floating hands / thumb kickstand & floor-pooled hem self-intersection
	// ============================================================================================================
#if ADO_WITH_EXTREME_POSE_OPTICS
	{
		auto MakeCleanAllFours = []()
		{
			TArray<ADO_NS::FExtremePoseCheckpointSample> Cps;
			auto Add = [&](float T, float Pitch, float Hip, float Knee, float PelvH, float TentMm, float RearDrop, bool bQuadHands, float HandGapMm, float ThumbDropMm, int32 HemCrossings)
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
				S.HemMeanAboveFloorCm = 18.0f;
				S.bQuadrupedHandsLowered = bQuadHands;
				S.QuadrupedHandFloorGapMm = HandGapMm;
				S.QuadrupedThumbBelowPalmMm = ThumbDropMm;
				S.FloorHemSelfIntersectionCount = HemCrossings;
				Cps.Add(S);
			};
			Add(0.0f, 3.0f, 6.0f, 5.0f, 92.0f, 0.0f, 88.0f, false, 0.0f, 0.0f, 0);
			Add(1.0f, 86.0f, 90.0f, 112.0f, 48.0f, 22.0f, 42.0f, true, 5.0f, 3.0f, 2);
			Add(2.0f, 4.0f, 8.0f, 6.0f, 92.0f, 0.0f, 86.0f, false, 0.0f, 0.0f, 0);
			return Cps;
		};

		ADO_NS::FExtremePoseOpticsConfig EpCfg;
		EpCfg.GarmentStyle = TEXT("tunic");

		// 6a: Clean All-Fours passes (5 mm hand gap, 3 mm thumb drop, 2 hem crossings)
		{
			const ADO_NS::FExtremePoseOpticsReport PassRep = ADO_NS::EvaluateExtremePoseFromCheckpoints(MakeCleanAllFours(), 92.0f, 18.0f, true, EpCfg);
			TestTrue(FString::Printf(TEXT("6a Clean All-Fours passes (code=%s)"), *PassRep.FailureCode),
				PassRep.bPassed && PassRep.bReachedQuadrupedHandSupportPhase);
		}

		// 6b: Floating quadruped palms (38 mm > 20 mm) -> EXTREME_POSE_FLOATING_HANDS_GAP
		{
			TArray<ADO_NS::FExtremePoseCheckpointSample> FloatCps = MakeCleanAllFours();
			FloatCps[1].QuadrupedHandFloorGapMm = 38.0f;
			const ADO_NS::FExtremePoseOpticsReport Rep = ADO_NS::EvaluateExtremePoseFromCheckpoints(FloatCps, 92.0f, 18.0f, true, EpCfg);
			TestFalse(TEXT("6b 38 mm floating hands fails"), Rep.bPassed);
			TestEqual(TEXT("6b FailureCode == EXTREME_POSE_FLOATING_HANDS_GAP"),
				Rep.FailureCode, FString(TEXT("EXTREME_POSE_FLOATING_HANDS_GAP")));
			TestTrue(TEXT("6b PeakQuadrupedHandFloorGapMm == 38.0"), FMath::IsNearlyEqual(Rep.PeakQuadrupedHandFloorGapMm, 38.0f, 0.1f));
		}

		// 6c: Palm close to floor (4 mm) but vertical thumb kickstand (22 mm > 12 mm) -> EXTREME_POSE_FLOATING_HANDS_GAP
		{
			TArray<ADO_NS::FExtremePoseCheckpointSample> ThumbCps = MakeCleanAllFours();
			ThumbCps[1].QuadrupedHandFloorGapMm = 4.0f;
			ThumbCps[1].QuadrupedThumbBelowPalmMm = 22.0f;
			const ADO_NS::FExtremePoseOpticsReport Rep = ADO_NS::EvaluateExtremePoseFromCheckpoints(ThumbCps, 92.0f, 18.0f, true, EpCfg);
			TestFalse(TEXT("6c 22 mm vertical thumb kickstand fails"), Rep.bPassed);
			TestEqual(TEXT("6c FailureCode == EXTREME_POSE_FLOATING_HANDS_GAP"),
				Rep.FailureCode, FString(TEXT("EXTREME_POSE_FLOATING_HANDS_GAP")));
		}

		// 6d: KneelPrayer (hands raised to chest -> bQuadrupedHandsLowered == false) MUST NOT false-fire floating hands!
		{
			TArray<ADO_NS::FExtremePoseCheckpointSample> PrayerCps = MakeCleanAllFours();
			PrayerCps[1].TorsoPitchFromUpDeg = 18.0f;
			PrayerCps[1].bQuadrupedHandsLowered = false;
			PrayerCps[1].QuadrupedHandFloorGapMm = 850.0f;
			const ADO_NS::FExtremePoseOpticsReport Rep = ADO_NS::EvaluateExtremePoseFromCheckpoints(PrayerCps, 92.0f, 18.0f, true, EpCfg);
			TestTrue(FString::Printf(TEXT("6d KneelPrayer with raised hands does not false-fire floating hands (code=%s)"), *Rep.FailureCode),
				Rep.bPassed && !Rep.bReachedQuadrupedHandSupportPhase);
		}

		// 6e: Floor-pooled hem self-intersection (12 > 6) -> EXTREME_POSE_FLOOR_HEM_SELF_INTERSECTION
		{
			TArray<ADO_NS::FExtremePoseCheckpointSample> HemCps = MakeCleanAllFours();
			HemCps[1].FloorHemSelfIntersectionCount = 12;
			const ADO_NS::FExtremePoseOpticsReport Rep = ADO_NS::EvaluateExtremePoseFromCheckpoints(HemCps, 92.0f, 18.0f, true, EpCfg);
			TestFalse(TEXT("6e 12 floor-pooled hem crossings fails"), Rep.bPassed);
			TestEqual(TEXT("6e FailureCode == EXTREME_POSE_FLOOR_HEM_SELF_INTERSECTION"),
				Rep.FailureCode, FString(TEXT("EXTREME_POSE_FLOOR_HEM_SELF_INTERSECTION")));
			TestEqual(TEXT("6e PeakFloorHemSelfIntersectionCount == 12"), Rep.PeakFloorHemSelfIntersectionCount, 12);
		}
	}
#endif

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
