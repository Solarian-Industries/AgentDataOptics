// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "Misc/AutomationTest.h"

#include "ADO/ADO_ClothTemporalJitterOptics.h"
#include "ADO/ADO_DrapeAndLayering.h"
#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_StrideRatchetOptics.h"
#include "AgentDataOpticsSubsystem.h"

#include "Animation/AnimData/IAnimationDataController.h"
#include "Animation/AnimSequence.h"
#include "Animation/Skeleton.h"
#include "AssetCompilingManager.h"
#include "BoneWeights.h"
#include "ClothLODData.h"
#include "ClothPhysicalMeshData.h"
#include "ClothingAsset.h"
#include "Components/SkeletalMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAssetCommon.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "MeshDescription.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/SkeletalBodySetup.h"
#include "PointWeightMap.h"
#include "PreviewScene.h"
#include "ReferenceSkeleton.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "SkeletalMeshAttributes.h"
#include "UObject/StrongObjectPtr.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace ADOWave5TestInternal
{
	static TStrongObjectPtr<UMaterial> BuildWave5Material(
		const FString& BaseName,
		const FLinearColor& BaseColorLinear,
		float RoughnessVal = 0.55f)
	{
		TStrongObjectPtr<UMaterial> Mat(NewObject<UMaterial>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), FName(*BaseName)),
			RF_Transient));
		Mat->TwoSided = true;
		Mat->bAutomaticallySetUsageInEditor = true;
		PRAGMA_DISABLE_DEPRECATION_WARNINGS
		Mat->bUsedWithSkeletalMesh = true;
		Mat->bUsedWithClothing = true;
		Mat->bUsedWithMorphTargets = true;
		Mat->bUsedWithStaticLighting = false;
		PRAGMA_ENABLE_DEPRECATION_WARNINGS

		if (UMaterialEditorOnlyData* Ed = Mat->GetEditorOnlyData())
		{
			UMaterialExpressionConstant3Vector* ColorExpr = NewObject<UMaterialExpressionConstant3Vector>(Mat.Get());
			ColorExpr->Constant = BaseColorLinear;
			Ed->ExpressionCollection.Expressions.Add(ColorExpr);
			Ed->BaseColor.Connect(0, ColorExpr);

			UMaterialExpressionConstant* RoughExpr = NewObject<UMaterialExpressionConstant>(Mat.Get());
			RoughExpr->R = RoughnessVal;
			Ed->ExpressionCollection.Expressions.Add(RoughExpr);
			Ed->Roughness.Connect(0, RoughExpr);
		}
		Mat->PreEditChange(nullptr);
		Mat->PostEditChange();
		FAssetCompilingManager::Get().FinishAllCompilation();
		return Mat;
	}

	static TStrongObjectPtr<USkeleton> BuildWave5HumanoidSkeleton(const FString& Name)
	{
		TStrongObjectPtr<USkeleton> Skel(NewObject<USkeleton>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), USkeleton::StaticClass(), FName(*Name)),
			RF_Transient));
		{
			FReferenceSkeletonModifier Mod(Skel.Get());
			Mod.Add(FMeshBoneInfo(TEXT("root"), TEXT("root"), INDEX_NONE), FTransform::Identity);                           // 0 -> (0,0,0)
			Mod.Add(FMeshBoneInfo(TEXT("pelvis"), TEXT("pelvis"), 0), FTransform(FVector(0.0, 0.0, 92.0)));                 // 1 -> (0,0,92)
			Mod.Add(FMeshBoneInfo(TEXT("spine_03"), TEXT("spine_03"), 1), FTransform(FVector(0.0, 0.0, 28.0)));             // 2 -> (0,0,120)
			Mod.Add(FMeshBoneInfo(TEXT("neck_01"), TEXT("neck_01"), 2), FTransform(FVector(0.0, 0.0, 16.0)));               // 3 -> (0,0,136)
			Mod.Add(FMeshBoneInfo(TEXT("head"), TEXT("head"), 3), FTransform(FVector(0.0, 0.0, 14.0)));                     // 4 -> (0,0,150)
			Mod.Add(FMeshBoneInfo(TEXT("clavicle_l"), TEXT("clavicle_l"), 2), FTransform(FVector(6.0, 0.0, 14.0)));         // 5 -> (6,0,134)
			Mod.Add(FMeshBoneInfo(TEXT("upperarm_l"), TEXT("upperarm_l"), 5), FTransform(FVector(12.0, 0.0, -2.0)));        // 6 -> (18,0,132)
			Mod.Add(FMeshBoneInfo(TEXT("lowerarm_l"), TEXT("lowerarm_l"), 6), FTransform(FVector(5.0, 0.0, -24.0)));        // 7 -> (23,0,108)
			Mod.Add(FMeshBoneInfo(TEXT("clavicle_r"), TEXT("clavicle_r"), 2), FTransform(FVector(-6.0, 0.0, 14.0)));        // 8 -> (-6,0,134)
			Mod.Add(FMeshBoneInfo(TEXT("upperarm_r"), TEXT("upperarm_r"), 8), FTransform(FVector(-12.0, 0.0, -2.0)));       // 9 -> (-18,0,132)
			Mod.Add(FMeshBoneInfo(TEXT("lowerarm_r"), TEXT("lowerarm_r"), 9), FTransform(FVector(-5.0, 0.0, -24.0)));       // 10 -> (-23,0,108)
			Mod.Add(FMeshBoneInfo(TEXT("thigh_l"), TEXT("thigh_l"), 1), FTransform(FVector(9.0, 0.0, -4.0)));               // 11 -> (9,0,88)
			Mod.Add(FMeshBoneInfo(TEXT("calf_l"), TEXT("calf_l"), 11), FTransform(FVector(0.0, 0.0, -40.0)));               // 12 -> (9,0,48)
			Mod.Add(FMeshBoneInfo(TEXT("foot_l"), TEXT("foot_l"), 12), FTransform(FVector(0.0, 0.0, -40.0)));               // 13 -> (9,0,8)
			Mod.Add(FMeshBoneInfo(TEXT("ball_l"), TEXT("ball_l"), 13), FTransform(FVector(0.0, 12.0, -6.0)));               // 14 -> (9,12,2)
			Mod.Add(FMeshBoneInfo(TEXT("thigh_r"), TEXT("thigh_r"), 1), FTransform(FVector(-9.0, 0.0, -4.0)));              // 15 -> (-9,0,88)
			Mod.Add(FMeshBoneInfo(TEXT("calf_r"), TEXT("calf_r"), 15), FTransform(FVector(0.0, 0.0, -40.0)));               // 16 -> (-9,0,48)
			Mod.Add(FMeshBoneInfo(TEXT("foot_r"), TEXT("foot_r"), 16), FTransform(FVector(0.0, 0.0, -40.0)));               // 17 -> (-9,0,8)
			Mod.Add(FMeshBoneInfo(TEXT("ball_r"), TEXT("ball_r"), 17), FTransform(FVector(0.0, 12.0, -6.0)));               // 18 -> (-9,12,2)
			Mod.Add(FMeshBoneInfo(TEXT("pp_LeftBreast"), TEXT("pp_LeftBreast"), 2), FTransform(FVector(7.0, 8.5, 2.0)));    // 19 -> (7,8.5,122)
			Mod.Add(FMeshBoneInfo(TEXT("pp_RightBreast"), TEXT("pp_RightBreast"), 2), FTransform(FVector(-7.0, 8.5, 2.0))); // 20 -> (-7,8.5,122)
			Mod.Add(FMeshBoneInfo(TEXT("skirt_hem_ctrl"), TEXT("skirt_hem_ctrl"), 1), FTransform(FVector(0.0, 0.0, -78.0))); // 21 -> (0,0,14)
		}
		Skel->EnsureBoneTreeMatchesReferenceSkeleton();
		return Skel;
	}

	static TStrongObjectPtr<USkeletalMesh> BuildTubeMesh(
		const FString& Name,
		USkeleton* Skel,
		UMaterialInterface* Mat,
		int32 Rings,
		int32 Segs,
		TFunctionRef<FVector3f(int32 r, int32 s, float ZFrac, float Ang)> PosFn,
		TFunctionRef<UE::AnimationCore::FBoneWeights(int32 r, int32 s, const FVector3f& P)> WeightFn)
	{
		TStrongObjectPtr<USkeletalMesh> Mesh(NewObject<USkeletalMesh>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), USkeletalMesh::StaticClass(), FName(*Name)),
			RF_Transient));
		Mesh->SetSkeleton(Skel);
		Mesh->GetRefSkeleton() = Skel->GetReferenceSkeleton();
		Mesh->CalculateInvRefMatrices();
		Mesh->GetMaterials().Add(FSkeletalMaterial(Mat, true, false, TEXT("Mat0"), TEXT("Mat0")));

		FSkeletalMeshLODInfo& LodInfo = Mesh->AddLODInfo();
		LodInfo.bAllowCPUAccess = true;
		LodInfo.BuildSettings.bRecomputeNormals = true;
		LodInfo.BuildSettings.bRecomputeTangents = true;
		LodInfo.ReductionSettings.NumOfTrianglesPercentage = 1.0f;
		LodInfo.ReductionSettings.NumOfVertPercentage = 1.0f;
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
		Attrs.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("Mat0");
		auto VPos = MD.GetVertexPositions();
		auto VSW = Attrs.GetVertexSkinWeights();
		auto IUV = Attrs.GetVertexInstanceUVs();
		IUV.SetNumChannels(1);

		TArray<FVertexID> Grid;
		Grid.SetNum((Rings + 1) * Segs);
		for (int32 r = 0; r <= Rings; ++r)
		{
			const float ZFrac = static_cast<float>(r) / static_cast<float>(FMath::Max(Rings, 1));
			for (int32 s = 0; s < Segs; ++s)
			{
				const float Ang = (2.0f * PI * static_cast<float>(s)) / static_cast<float>(Segs);
				const FVector3f P = PosFn(r, s, ZFrac, Ang);
				const FVertexID VID = MD.CreateVertex();
				VPos[VID] = P;
				VSW.Set(VID, WeightFn(r, s, P));
				Grid[r * Segs + s] = VID;
			}
		}

		for (int32 r = 0; r < Rings; ++r)
		{
			for (int32 s = 0; s < Segs; ++s)
			{
				const int32 ns = (s + 1) % Segs;
				const int32 A = r * Segs + s;
				const int32 B = (r + 1) * Segs + ns;
				const int32 C = r * Segs + ns;
				const int32 D = (r + 1) * Segs + s;
				auto Mk = [&](int32 Idx, const FVector2f& UV)
				{
					const FVertexInstanceID I = MD.CreateVertexInstance(Grid[Idx]);
					IUV.Set(I, 0, UV);
					return I;
				};
				const FVector2f UVa(static_cast<float>(s) / Segs, static_cast<float>(r) / Rings);
				const FVector2f UVb(static_cast<float>(s + 1) / Segs, static_cast<float>(r + 1) / Rings);
				const FVector2f UVc(static_cast<float>(s + 1) / Segs, static_cast<float>(r) / Rings);
				const FVector2f UVd(static_cast<float>(s) / Segs, static_cast<float>(r + 1) / Rings);
				MD.CreateTriangle(PG, { Mk(A, UVa), Mk(B, UVb), Mk(C, UVc) });
				MD.CreateTriangle(PG, { Mk(A, UVa), Mk(D, UVd), Mk(B, UVb) });
			}
		}

		Mesh->CreateMeshDescription(0, MoveTemp(MD));
		Mesh->CommitMeshDescription(0);
		Mesh->Build();
		FAssetCompilingManager::Get().FinishAllCompilation();
		return Mesh;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAgentDataOpticsWave5ClothPieParityTest,
	"AgentDataOptics.Wave5.ClothPieParityJitterAndDrape",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAgentDataOpticsWave5ClothPieParityTest::RunTest(const FString& Parameters)
{
	using namespace ADOWave5TestInternal;

	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("UAgentDataOpticsSubsystem available"), Sub);
	if (!Sub) return false;

	const FString TempDir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("ADO_Wave5Tests"));
	IFileManager::Get().MakeDirectory(*TempDir, true);
	ON_SCOPE_EXIT
	{
		IFileManager::Get().DeleteDirectory(*TempDir, false, true);
	};

	FPreviewScene Scene(FPreviewScene::ConstructionValues().SetTransactional(false));
	UWorld* TestWorld = Scene.GetWorld();
	TestNotNull(TEXT("PreviewScene UWorld valid"), TestWorld);
	if (!TestWorld) return false;

	TStrongObjectPtr<UMaterial> SkinMat = BuildWave5Material(TEXT("W5_SkinMat"), FLinearColor(0.55f, 0.34f, 0.25f));
	TStrongObjectPtr<UMaterial> ClothMat = BuildWave5Material(TEXT("W5_ClothMat"), FLinearColor(0.18f, 0.24f, 0.42f));
	TStrongObjectPtr<USkeleton> Skel = BuildWave5HumanoidSkeleton(TEXT("W5_Skel"));

	const FReferenceSkeleton& Ref = Skel->GetReferenceSkeleton();
	const int32 PelvisIdx = Ref.FindBoneIndex(TEXT("pelvis"));
	const int32 SpineIdx = Ref.FindBoneIndex(TEXT("spine_03"));
	const int32 NeckIdx = Ref.FindBoneIndex(TEXT("neck_01"));
	const int32 HeadIdx = Ref.FindBoneIndex(TEXT("head"));
	const int32 ThighLIdx = Ref.FindBoneIndex(TEXT("thigh_l"));
	const int32 CalfLIdx = Ref.FindBoneIndex(TEXT("calf_l"));
	const int32 FootLIdx = Ref.FindBoneIndex(TEXT("foot_l"));
	const int32 ThighRIdx = Ref.FindBoneIndex(TEXT("thigh_r"));
	const int32 CalfRIdx = Ref.FindBoneIndex(TEXT("calf_r"));
	const int32 FootRIdx = Ref.FindBoneIndex(TEXT("foot_r"));
	const int32 BreastLIdx = Ref.FindBoneIndex(TEXT("pp_LeftBreast"));
	const int32 BreastRIdx = Ref.FindBoneIndex(TEXT("pp_RightBreast"));
	const int32 SkirtHemCtrlIdx = Ref.FindBoneIndex(TEXT("skirt_hem_ctrl"));

	// ============================================================================================================
	// 1. NEW Lens: ADO_ClothTemporalJitterOptics (pure-math analytical calibration + live subsystem call)
	// ============================================================================================================
#if ADO_WITH_CLOTH_TEMPORAL_JITTER
	{
		constexpr int32 NumFrames = 16;
		constexpr int32 NumVerts = 32;
		TBitArray<> BustMask(false, NumVerts);
		for (int32 v = 0; v < 12; ++v) BustMask[v] = true;

		TArray<FTransform> RigidRefXfs;
		TArray<TArray<FVector>> SmoothFrames;
		TArray<TArray<FVector>> SmoothNormals;
		RigidRefXfs.SetNum(NumFrames);
		SmoothFrames.SetNum(NumFrames);
		SmoothNormals.SetNum(NumFrames);

		for (int32 f = 0; f < NumFrames; ++f)
		{
			// Large continuous rigid translation + yaw rotation proves strict torso-local rigid-motion invariance!
			RigidRefXfs[f] = FTransform(
				FQuat(FVector::UpVector, FMath::DegreesToRadians(4.0f * f)),
				FVector(12.0 * f, -6.5 * f, 2.0 * f));
			SmoothFrames[f].SetNum(NumVerts);
			SmoothNormals[f].SetNum(NumVerts);
			for (int32 v = 0; v < NumVerts; ++v)
			{
				const FVector LocalP(
					-8.0 + 16.0 * (static_cast<double>(v % 8) / 7.0),
					12.0 + 0.08 * f, // Smooth constant-velocity breathing advance (0.8 mm/frame -> 0.0 mm 2nd-diff!)
					118.0 + 2.0 * static_cast<double>(v / 8));
				SmoothFrames[f][v] = RigidRefXfs[f].TransformPositionNoScale(LocalP);
				SmoothNormals[f][v] = RigidRefXfs[f].TransformVectorNoScale(FVector(0.0, 1.0, 0.0));
			}
		}

		// 1a: Smooth linear + rotating rigid motion must score 0.0 mm RMS jitter
		ADO_NS::FClothTemporalJitterConfig PureCfg;
		PureCfg.MaxAllowedBustRmsJitterMm = 1.25f;
		PureCfg.MaxAllowedPeakFrameSnapMm = 3.50f;
		PureCfg.MaxAllowedNormalFlickerP95Deg = 12.0f;
		const ADO_NS::FClothTemporalJitterReport SmoothRep = ADO_NS::EvaluateClothTemporalJitterFromFrames(
			SmoothFrames, &SmoothNormals, &SmoothFrames, &RigidRefXfs, &BustMask, PureCfg);
		TestTrue(TEXT("1a Rigidly translating/rotating smooth motion passes with ~0 mm jitter"),
			SmoothRep.bPassed && SmoothRep.BustRmsJitterMm < 0.01f && SmoothRep.BustPeakSnapMm < 0.01f &&
			SmoothRep.BustNormalFlickerP95Deg < 0.05f && SmoothRep.PrimaryJitterSource == TEXT("None"));

		// 1b: +/-1.5 mm GPU bust ping-pong (3.0 mm peak-to-peak midpoint deviation) while CPU is smooth -> GpuDeformer!
		TArray<TArray<FVector>> GpuJitterFrames = SmoothFrames;
		for (int32 f = 0; f < NumFrames; ++f)
		{
			const double Sign = ((f % 2) == 0) ? 1.0 : -1.0;
			const FVector DeltaLocal(0.0, Sign * 0.15, 0.0); // +/-1.5 mm -> 3.0 mm midpoint deviation
			for (int32 v = 0; v < 12; ++v)
			{
				GpuJitterFrames[f][v] = RigidRefXfs[f].TransformPositionNoScale(
					RigidRefXfs[f].InverseTransformPositionNoScale(SmoothFrames[f][v]) + DeltaLocal);
			}
		}
		const ADO_NS::FClothTemporalJitterReport GpuAttrRep = ADO_NS::EvaluateClothTemporalJitterFromFrames(
			GpuJitterFrames, &SmoothNormals, &SmoothFrames, &RigidRefXfs, &BustMask, PureCfg);
		TestFalse(TEXT("1b +/-1.5 mm GPU ping-pong over smooth CPU fails"), GpuAttrRep.bPassed);
		TestEqual(TEXT("1b FailureCode == CLOTH_GPU_DEFORMER_TEMPORAL_JITTER"),
			GpuAttrRep.FailureCode, FString(TEXT("CLOTH_GPU_DEFORMER_TEMPORAL_JITTER")));
		TestEqual(TEXT("1b PrimaryJitterSource == GpuDeformer"),
			GpuAttrRep.PrimaryJitterSource, FString(TEXT("GpuDeformer")));
		TestTrue(FString::Printf(TEXT("1b Analytical BustRmsJitterMm == 3.0 +- 0.15 mm (actual %.2f mm) & ChatterRate >= 0.95 (%.2f)"),
			GpuAttrRep.BustRmsJitterMm, GpuAttrRep.BustSignFlipChatterRate),
			FMath::IsNearlyEqual(GpuAttrRep.BustRmsJitterMm, 3.0f, 0.15f) &&
			GpuAttrRep.BustSignFlipChatterRate >= 0.95f &&
			GpuAttrRep.PreDeformerBustRmsJitterMm < 0.05f &&
			GpuAttrRep.GpuDeformerAddedJitterMm >= 2.8f);

		// 1c: +/-1.5 mm CPU+GPU shared ping-pong -> CpuClothSolver!
		const ADO_NS::FClothTemporalJitterReport CpuAttrRep = ADO_NS::EvaluateClothTemporalJitterFromFrames(
			GpuJitterFrames, &SmoothNormals, &GpuJitterFrames, &RigidRefXfs, &BustMask, PureCfg);
		TestFalse(TEXT("1c CPU+GPU shared ping-pong fails"), CpuAttrRep.bPassed);
		TestEqual(TEXT("1c FailureCode == CLOTH_CPU_SOLVER_TEMPORAL_JITTER"),
			CpuAttrRep.FailureCode, FString(TEXT("CLOTH_CPU_SOLVER_TEMPORAL_JITTER")));
		TestEqual(TEXT("1c PrimaryJitterSource == CpuClothSolver"),
			CpuAttrRep.PrimaryJitterSource, FString(TEXT("CpuClothSolver")));

		// 1c2: Missing CPU baseline -> CLOTH_UNATTRIBUTED_TEMPORAL_JITTER + PrimaryJitterSource == Unknown (never misblames CPU solver!)
		const ADO_NS::FClothTemporalJitterReport UnattrRep = ADO_NS::EvaluateClothTemporalJitterFromFrames(
			GpuJitterFrames, &SmoothNormals, nullptr, &RigidRefXfs, &BustMask, PureCfg);
		TestFalse(TEXT("1c2 Missing CPU baseline fails"), UnattrRep.bPassed);
		TestEqual(TEXT("1c2 FailureCode == CLOTH_UNATTRIBUTED_TEMPORAL_JITTER"),
			UnattrRep.FailureCode, FString(TEXT("CLOTH_UNATTRIBUTED_TEMPORAL_JITTER")));
		TestEqual(TEXT("1c2 PrimaryJitterSource == Unknown"),
			UnattrRep.PrimaryJitterSource, FString(TEXT("Unknown")));

		// 1d: Smooth positions with alternating +/-14 deg normal flicker (28 deg vs midpoint!) -> CLOTH_SHADING_NORMAL_FLICKER_JITTER
		TArray<TArray<FVector>> FlickerNormals = SmoothNormals;
		for (int32 f = 0; f < NumFrames; ++f)
		{
			const float TiltDeg = ((f % 2) == 0) ? 14.0f : -14.0f;
			// Rotate (0, 1, 0) around ForwardVector (1, 0, 0) so the normal genuinely tilts +/-14 deg vertically!
			const FVector LocalN = FQuat(FVector::ForwardVector, FMath::DegreesToRadians(TiltDeg)).RotateVector(FVector(0.0, 1.0, 0.0));
			for (int32 v = 0; v < 12; ++v)
			{
				FlickerNormals[f][v] = RigidRefXfs[f].TransformVectorNoScale(LocalN);
			}
		}
		const ADO_NS::FClothTemporalJitterReport NormFlickerRep = ADO_NS::EvaluateClothTemporalJitterFromFrames(
			SmoothFrames, &FlickerNormals, &SmoothFrames, &RigidRefXfs, &BustMask, PureCfg);
		TestFalse(TEXT("1d 28 deg alternating normal flicker fails"), NormFlickerRep.bPassed);
		TestEqual(TEXT("1d FailureCode == CLOTH_SHADING_NORMAL_FLICKER_JITTER"),
			NormFlickerRep.FailureCode, FString(TEXT("CLOTH_SHADING_NORMAL_FLICKER_JITTER")));
		TestTrue(FString::Printf(TEXT("1d Analytical BustNormalFlickerP95Deg == 28 +- 1 deg (actual %.2f)"),
			NormFlickerRep.BustNormalFlickerP95Deg),
			FMath::IsNearlyEqual(NormFlickerRep.BustNormalFlickerP95Deg, 28.0f, 1.0f));

		// 1e: Variable-dt PIE hitch pulses (1.75x frame-time spikes) on smooth constant-velocity motion must still score 0.00 mm jitter!
		TArray<double> VarTimesSec;
		TArray<TArray<FVector>> VarSmoothFrames;
		VarTimesSec.SetNum(NumFrames);
		VarSmoothFrames.SetNum(NumFrames);
		double TAccum = 0.0;
		for (int32 f = 0; f < NumFrames; ++f)
		{
			const double Dt = (f > 0 && (f % 4 == 0)) ? (1.75 / 45.0) : (1.0 / 45.0);
			TAccum += Dt;
			VarTimesSec[f] = TAccum;
			VarSmoothFrames[f].SetNum(NumVerts);
			for (int32 v = 0; v < NumVerts; ++v)
			{
				const FVector LocalP(
					-8.0 + 16.0 * (static_cast<double>(v % 8) / 7.0),
					12.0 + 18.0 * TAccum, // Smooth 18 cm/s forward drift sampled at uneven PIE hitch timestamps!
					118.0 + 2.0 * static_cast<double>(v / 8));
				VarSmoothFrames[f][v] = RigidRefXfs[f].TransformPositionNoScale(LocalP);
			}
		}
		const ADO_NS::FClothTemporalJitterReport VarDtRep = ADO_NS::EvaluateClothTemporalJitterFromFrames(
			VarSmoothFrames, nullptr, &VarSmoothFrames, &RigidRefXfs, &BustMask, PureCfg, &VarTimesSec);
		TestTrue(FString::Printf(TEXT("1e Variable-dt 1.75x PIE hitch timestamps on smooth motion produce ~0.00 mm jitter (actual %.4f mm)"),
			VarDtRep.BustRmsJitterMm),
			VarDtRep.bPassed && VarDtRep.BustRmsJitterMm < 0.01f && VarDtRep.BustPeakSnapMm < 0.01f);

		// 1f: Subsystem fail-closed invalid input
		const FADOClothTemporalJitterReport NullJitterRep = Sub->RunClothTemporalJitterOptics(nullptr, nullptr);
		TestFalse(TEXT("1f Null inputs fail closed"), NullJitterRep.bPassed);
		TestEqual(TEXT("1f FailureCode == JITTER_INVALID_INPUT"),
			NullJitterRep.FailureCode, FString(TEXT("JITTER_INVALID_INPUT")));
	}
#endif // ADO_WITH_CLOTH_TEMPORAL_JITTER

	// ============================================================================================================
	// 2. ADO_GarmentFit: Companion Face Auto-Discovery, Bust-Apex Air Buffer, Waist Pouch Lip & Deformer Ablation
	// ============================================================================================================
	{
		// Build a realistic headless female torso (Z = 60..136 cm) with prominent bilateral breasts (+4.5 cm mounds at Z=122, X=+-7.5)
		// PLUS a separate Face/Head sibling component (Z = 136..162 cm) on the same actor!
		auto FemaleTorsoPos = [](int32, int32, float ZF, float Ang) -> FVector3f
		{
			const float Z = FMath::Lerp(60.0f, 136.0f, ZF);
			float RX = 13.0f;
			float RY = 9.5f;
			// Narrow slightly at waist (Z ~ 102)
			const float WaistDip = FMath::Exp(-0.5f * FMath::Square((Z - 102.0f) / 7.5f));
			RX -= 2.2f * WaistDip;
			RY -= 1.6f * WaistDip;
			float X = RX * FMath::Cos(Ang);
			float Y = RY * FMath::Sin(Ang);
			// Bilateral anterior breast mounds on +Y side centered at X = +-7.0, Z = 122, prominence = +5.2 cm
			if (Y > 0.0f)
			{
				const float MoundL = FMath::Exp(-0.5f * (FMath::Square((X - 7.0f) / 4.2f) + FMath::Square((Z - 122.0f) / 4.5f)));
				const float MoundR = FMath::Exp(-0.5f * (FMath::Square((X + 7.0f) / 4.2f) + FMath::Square((Z - 122.0f) / 4.5f)));
				Y += 5.2f * FMath::Max(MoundL, MoundR);
			}
			return FVector3f(X, Y, Z);
		};
		auto TorsoWeights = [&](int32, int32, const FVector3f& P)
		{
			const int32 B = (P.Z >= 133.0f) ? NeckIdx : ((P.Z >= 106.0f) ? SpineIdx : PelvisIdx);
			return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(B, 1.0f) });
		};

		TStrongObjectPtr<USkeletalMesh> HeadlessBodyMesh = BuildTubeMesh(
			TEXT("W5_HeadlessFemaleBody"), Skel.Get(), SkinMat.Get(), 28, 32, FemaleTorsoPos, TorsoWeights);
		TStrongObjectPtr<USkeletalMesh> SiblingFaceMesh = BuildTubeMesh(
			TEXT("W5_Face_Head"), Skel.Get(), SkinMat.Get(), 10, 20,
			[](int32, int32, float ZF, float Ang)
			{
				const float Z = FMath::Lerp(136.0f, 162.0f, ZF);
				const float R = FMath::Lerp(5.8f, 8.5f, FMath::Sin(PI * FMath::Clamp(ZF, 0.05f, 0.95f)));
				return FVector3f(R * FMath::Cos(Ang), R * FMath::Sin(Ang), Z);
			},
			[&](int32, int32, const FVector3f&)
			{
				return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(HeadIdx, 1.0f) });
			});

		auto BuildFittedBodice = [&](const FString& Name, float BustApexExtraBufferCm, bool bAddWaistFoldedPouch) -> TStrongObjectPtr<USkeletalMesh>
		{
			return BuildTubeMesh(
				Name, Skel.Get(), ClothMat.Get(), 30, 32,
				[=](int32 r, int32 s, float ZF, float Ang) -> FVector3f
				{
					// Garment extends Z = 72..134 cm (collar sits right below headless neck split at Z=136)
					const float Z = FMath::Lerp(72.0f, 134.0f, ZF);
					const float BodyZF = FMath::Clamp((Z - 60.0f) / 76.0f, 0.0f, 1.0f);
					FVector3f BodyP = FemaleTorsoPos(r, s, BodyZF, Ang);
					const FVector2f Radial = FVector2f(BodyP.X, BodyP.Y).GetSafeNormal();
					// Base 4 mm contact clearance everywhere
					FVector3f P = BodyP + FVector3f(Radial.X * 0.4f, Radial.Y * 0.4f, 0.0f);
					if (BustApexExtraBufferCm > 0.0f && BodyP.Y > 3.0f)
					{
						const float CapL = FMath::Exp(-0.5f * (FMath::Square((BodyP.X - 7.0f) / 5.5f) + FMath::Square((Z - 122.0f) / 5.5f)));
						const float CapR = FMath::Exp(-0.5f * (FMath::Square((BodyP.X + 7.0f) / 5.5f) + FMath::Square((Z - 122.0f) / 5.5f)));
						P.Y += BustApexExtraBufferCm * FMath::Max(CapL, CapR);
					}
					if (bAddWaistFoldedPouch && BodyP.Y > 2.0f && FMath::Abs(BodyP.X) <= 10.0f)
					{
						// Prominent +2.8 cm anterior waist pouch at Z = 104 cm with a sharp backward tuck back toward skin at Z = 101 cm!
						const float LatFade = FMath::Clamp(1.0f - FMath::Square(BodyP.X / 10.0f), 0.0f, 1.0f);
						if (Z >= 101.0f && Z <= 109.0f)
						{
							const float PouchBell = FMath::Sin(PI * FMath::Clamp((Z - 101.0f) / 8.0f, 0.0f, 1.0f));
							P.Y += 2.8f * PouchBell * LatFade;
						}
						// Sharp tucked fold lip right beneath pouch: lift Z by +3.4 cm (> 2.07 cm ring spacing) so triangles
						// genuinely invert/fold backward behind the protruding waist pouch lip!
						if (Z >= 99.0f && Z < 101.2f)
						{
							P.Y -= 0.1f;
							P.Z += 3.4f * LatFade;
						}
					}
					return P;
				},
				TorsoWeights);
		};

		TStrongObjectPtr<USkeletalMesh> CleanBodiceMesh = BuildFittedBodice(TEXT("W5_CleanBodice"), 0.0f, false);
		TStrongObjectPtr<USkeletalMesh> AirBufferBodiceMesh = BuildFittedBodice(TEXT("W5_AirBufferBodice"), 1.85f, false);
		TStrongObjectPtr<USkeletalMesh> WaistPouchBodiceMesh = BuildFittedBodice(TEXT("W5_WaistPouchBodice"), 0.0f, true);

		AActor* CharActor = TestWorld->SpawnActor<AActor>(FVector::ZeroVector, FRotator::ZeroRotator);
		TestNotNull(TEXT("2a Spawned modular character actor"), CharActor);
		if (!CharActor) return false;
		ON_SCOPE_EXIT
		{
			if (IsValid(CharActor)) CharActor->Destroy();
		};

		USkeletalMeshComponent* BodyComp = NewObject<USkeletalMeshComponent>(CharActor, TEXT("Body"));
		BodyComp->SetSkeletalMesh(HeadlessBodyMesh.Get());
		CharActor->SetRootComponent(BodyComp);
		BodyComp->RegisterComponent();

		USkeletalMeshComponent* FaceComp = NewObject<USkeletalMeshComponent>(CharActor, TEXT("Face"));
		FaceComp->SetSkeletalMesh(SiblingFaceMesh.Get());
		FaceComp->SetupAttachment(BodyComp);
		FaceComp->RegisterComponent();

		USkeletalMeshComponent* GarmentComp = NewObject<USkeletalMeshComponent>(CharActor, TEXT("Tunic"));
		GarmentComp->SetSkeletalMesh(CleanBodiceMesh.Get());
		GarmentComp->SetupAttachment(BodyComp);
		GarmentComp->RegisterComponent();

		// 2a: Clean 4 mm bodice on headless body + sibling Face -> auto-includes Face and passes cleanly!
		const FADOGarmentFitReport CleanFitRep = Sub->RunGarmentFitDataOptics(
			BodyComp, GarmentComp, TEXT(""), 256, 18.0f, 14.0f, 22.0f, 28.0f, -1.0f, TEXT("fitted"));
		TestTrue(FString::Printf(TEXT("2a Companion Face auto-discovered (bAutoIncludedCompanionFace=%d) and clean bodice passes (%s)"),
			CleanFitRep.bAutoIncludedCompanionFace ? 1 : 0, *CleanFitRep.SummaryLog),
			CleanFitRep.bAutoIncludedCompanionFace && CleanFitRep.bPassed && CleanFitRep.BustApexCapGapP50Mm < 10.0f);

		// 2b: 18.5 mm floating front air buffer (+4 mm base = ~22.5 mm at bust apex) -> GARMENT_BUST_APEX_AIR_BUFFER!
		GarmentComp->SetSkeletalMesh(AirBufferBodiceMesh.Get());
		const FADOGarmentFitReport BufferFitRep = Sub->RunGarmentFitDataOptics(
			BodyComp, GarmentComp, TEXT(""), 256, 18.0f, 14.0f, 22.0f, 28.0f, -1.0f, TEXT("tunic"));
		TestFalse(FString::Printf(TEXT("2b 22 mm front bust-apex air buffer fails (%s)"), *BufferFitRep.SummaryLog), BufferFitRep.bPassed);
		TestTrue(FString::Printf(TEXT("2b Detects GARMENT_BUST_APEX_AIR_BUFFER (BustApexCapGapP50Mm=%.1f mm, Code=%s)"),
			BufferFitRep.BustApexCapGapP50Mm, *BufferFitRep.FailureCode),
			BufferFitRep.BustApexCapGapP50Mm >= 16.0f &&
			(BufferFitRep.FailureCode == TEXT("GARMENT_BUST_APEX_AIR_BUFFER") || BufferFitRep.SummaryLog.Contains(TEXT("GARMENT_BUST_APEX_AIR_BUFFER"))));

		// 2c: Anterior waist backward-folded pouch lip -> CLOTH_BUCKLED_OR_FOLDED!
		GarmentComp->SetSkeletalMesh(WaistPouchBodiceMesh.Get());
		const FADOGarmentFitReport PouchFitRep = Sub->RunGarmentFitDataOptics(
			BodyComp, GarmentComp, TEXT(""), 256, 18.0f, 14.0f, 22.0f, 28.0f, -1.0f, TEXT("tunic"));
		TestFalse(FString::Printf(TEXT("2c Anterior waist folded pouch lip fails (%s)"), *PouchFitRep.SummaryLog), PouchFitRep.bPassed);
		TestTrue(FString::Printf(TEXT("2c Detects waist folded pouch flaps (WaistFoldedFlapCount=%d, Code=%s)"),
			PouchFitRep.WaistFoldedFlapCount, *PouchFitRep.FailureCode),
			PouchFitRep.WaistFoldedFlapCount >= 3);
		TestEqual(TEXT("2c Named by cause"), PouchFitRep.FailureCode, FString(TEXT("CLOTH_BUCKLED_OR_FOLDED")));
		TestTrue(TEXT("2c Says where: a buckled entry with the nearest bone"), PouchFitRep.TopOffenders.ContainsByPredicate([](const FADOOpticsVertexOffender& O)
		{
			return O.IssueType == TEXT("CLOTH_BUCKLED") && !O.BoneName.IsEmpty();
		}));

		// 2d: Single-call GPU-Deformer Ablation Diff (clean bodice + fail-closed null + 4-panel PNG)
		GarmentComp->SetSkeletalMesh(CleanBodiceMesh.Get());
		const FString AblationPng = TempDir / TEXT("w5_deformer_ablation_256.png");
		const FADOGarmentDeformerAblationReport AblationRep = Sub->RunGarmentDeformerAblationOptics(
			BodyComp, GarmentComp, AblationPng, 256, 25.0f, 75.0f);
		TestTrue(FString::Printf(TEXT("2d Clean deformer ablation passes with >100 compared verts and writes PNG (%s)"), *AblationRep.SummaryLog),
			AblationRep.bPassed && AblationRep.ComparedVertexCount > 100 && IFileManager::Get().FileSize(*AblationPng) > 2048);

		const FADOGarmentDeformerAblationReport NullAblationRep = Sub->RunGarmentDeformerAblationOptics(nullptr, nullptr);
		TestFalse(TEXT("2d Null deformer ablation fails closed"), NullAblationRep.bPassed);
		TestEqual(TEXT("2d Null FailureCode == DEFORMER_ABLATION_INVALID_INPUT"),
			NullAblationRep.FailureCode, FString(TEXT("DEFORMER_ABLATION_INVALID_INPUT")));

		// 2e: Live subsystem calm ClothTemporalJitterOptics call writes 4-panel PNG + valid JSON
		const FString JitterPng = TempDir / TEXT("w5_jitter_calm_256.png");
		const FADOClothTemporalJitterReport LiveJitterRep = Sub->RunClothTemporalJitterOptics(
			BodyComp, GarmentComp, nullptr, 0, 0.05f, 8, 45.0f, true, true, 1.25f, 3.50f, 12.0f, true, JitterPng, 256);
		TestTrue(FString::Printf(TEXT("2e Calm live component temporal jitter passes & writes 4-panel PNG (%s)"), *LiveJitterRep.SummaryLog),
			LiveJitterRep.bPassed && LiveJitterRep.EvaluatedFrameCount == 8 &&
			LiveJitterRep.BustRmsJitterMm < 0.05f && IFileManager::Get().FileSize(*JitterPng) > 2048);
		TSharedPtr<FJsonObject> JitterJson;
		const TSharedRef<TJsonReader<>> JitterReader = TJsonReaderFactory<>::Create(LiveJitterRep.SummaryJson);
		TestTrue(TEXT("2e SummaryJson deserializes cleanly"),
			FJsonSerializer::Deserialize(JitterReader, JitterJson) && JitterJson.IsValid());

		// ============================================================================================================
		// 3. ADO_DrapeAndLayering: Waist Pouch Buckle Overhang + Two-Sided Medieval Sway Dead Pocket
		// ============================================================================================================
		{
			// 3a: Anterior waist pouch (+26 mm bulge + sharp lower lip) -> CLOTH_BUCKLED_OR_FOLDED
			TStrongObjectPtr<USkeletalMesh> DrapePouchGarment = BuildTubeMesh(
				TEXT("W5_DrapeWaistPouch"), Skel.Get(), ClothMat.Get(), 30, 32,
				[&](int32 r, int32 s, float ZF, float Ang) -> FVector3f
				{
					const float Z = FMath::Lerp(68.0f, 134.0f, ZF);
					const float BodyZF = FMath::Clamp((Z - 60.0f) / 76.0f, 0.0f, 1.0f);
					FVector3f BodyP = FemaleTorsoPos(r, s, BodyZF, Ang);
					const FVector2f Radial = FVector2f(BodyP.X, BodyP.Y).GetSafeNormal();
					FVector3f P = BodyP + FVector3f(Radial.X * 0.6f, Radial.Y * 0.6f, 0.0f);
					// Smooth straight sternum bridge across bust (so sternum test doesn't obscure waist pouch)
					if (BodyP.Y > 2.0f && FMath::Abs(BodyP.X) <= 7.0f && Z >= 117.0f && Z <= 127.0f)
					{
						P.Y = FMath::Max(P.Y, 14.6f);
					}
					// Big outward anterior waist pouch at Z = 104 cm with crisp 55-deg inward fold lip at Z = 100..104 cm
					if (BodyP.Y > 2.0f && FMath::Abs(BodyP.X) <= 10.0f)
					{
						const float Lat = FMath::Clamp(1.0f - FMath::Square(BodyP.X / 10.0f), 0.0f, 1.0f);
						if (Z >= 100.0f && Z <= 112.0f)
						{
							const float Bell = (Z >= 103.0f)
								? 1.0f - FMath::SmoothStep(103.5f, 112.0f, Z)
								: FMath::SmoothStep(100.0f, 103.0f, Z);
							P.Y += 4.0f * Bell * Lat;
						}
					}
					return P;
				},
				TorsoWeights);

			GarmentComp->SetSkeletalMesh(DrapePouchGarment.Get());
			const FString DrapePng = TempDir / TEXT("w5_drape_waist_pouch_256.png");
			const FADODrapeAndLayeringReport PouchDrapeRep = Sub->RunDrapeAndLayeringDataOptics(
				BodyComp, GarmentComp, nullptr, nullptr, -1.0f, DrapePng, 256);
			TestFalse(FString::Printf(TEXT("3a Waist pouch buckle overhang fails drape (%s)"), *PouchDrapeRep.SummaryLog),
				PouchDrapeRep.bPassed);
			TestTrue(FString::Printf(TEXT("3a Flags CLOTH_BUCKLED_OR_FOLDED (Bulge=%.1f mm, Lip=%.1f deg)"),
				PouchDrapeRep.WaistPouchOutwardBulgeMm, PouchDrapeRep.WaistPouchBottomLipDeg),
				PouchDrapeRep.WaistPouchOutwardBulgeMm >= 16.0f &&
				PouchDrapeRep.FailureCodes.Contains(TEXT("CLOTH_BUCKLED_OR_FOLDED")) &&
				IFileManager::Get().FileSize(*DrapePng) > 2048);

			// 3a2: A hand held in front of the waist reaches further forward than the chest. It must not move where drape and
			// garment fit look for the pouch, or change what they read there.
			{
				const FADOGarmentFitReport PlainFitRep = Sub->RunGarmentFitDataOptics(BodyComp, GarmentComp);
				const int32 LowerArmIdx = Ref.FindBoneIndex(TEXT("lowerarm_l"));
				auto IsHandVert = [](int32 r, int32 s) { return r == 28 && s >= 6 && s <= 10; };
				TStrongObjectPtr<USkeletalMesh> HandBodyMesh = BuildTubeMesh(
					TEXT("W5_HandInFrontBody"), Skel.Get(), SkinMat.Get(), 28, 32,
					[&](int32 r, int32 s, float ZF, float Ang) -> FVector3f
					{
						if (IsHandVert(r, s)) return FVector3f(static_cast<float>(8 - s), 30.0f, 106.0f);
						return FemaleTorsoPos(r, s, ZF, Ang);
					},
					[&](int32 r, int32 s, const FVector3f& P)
					{
						if (IsHandVert(r, s))
						{
							return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(LowerArmIdx, 1.0f) });
						}
						return TorsoWeights(r, s, P);
					});
				BodyComp->SetSkeletalMesh(HandBodyMesh.Get());
				const FADODrapeAndLayeringReport HandDrapeRep = Sub->RunDrapeAndLayeringDataOptics(BodyComp, GarmentComp);
				TestTrue(FString::Printf(TEXT("3a2 Hand in front leaves drape's pouch reading alone (%.1f mm, without the hand %.1f mm)"),
					HandDrapeRep.WaistPouchOutwardBulgeMm, PouchDrapeRep.WaistPouchOutwardBulgeMm),
					HandDrapeRep.FailureCodes.Contains(TEXT("CLOTH_BUCKLED_OR_FOLDED")) &&
					FMath::IsNearlyEqual(HandDrapeRep.WaistPouchOutwardBulgeMm, PouchDrapeRep.WaistPouchOutwardBulgeMm, 0.5f));
				const FADOGarmentFitReport HandFitRep = Sub->RunGarmentFitDataOptics(BodyComp, GarmentComp);
				TestTrue(FString::Printf(TEXT("3a2 Hand in front leaves garment fit's pouch reading alone (%.1f mm, without the hand %.1f mm)"),
					HandFitRep.WaistPouchBulgeMm, PlainFitRep.WaistPouchBulgeMm),
					FMath::IsNearlyEqual(HandFitRep.WaistPouchBulgeMm, PlainFitRep.WaistPouchBulgeMm, 0.5f));
				TestTrue(FString::Printf(TEXT("3a2 Drape and garment fit read the same pouch (%.1f and %.1f mm)"),
					PouchDrapeRep.WaistPouchOutwardBulgeMm, PlainFitRep.WaistPouchBulgeMm),
					FMath::IsNearlyEqual(PouchDrapeRep.WaistPouchOutwardBulgeMm, PlainFitRep.WaistPouchBulgeMm, 0.5f));
				TestTrue(TEXT("3a2 Both say the waist was measured"), HandDrapeRep.bWaistPouchMeasured && HandFitRep.bWaistPouchMeasured);

				// Hips bent past 90 degrees: the lap hides the waist, so the lenses must say so rather than report a clean 0.
				TStrongObjectPtr<USkeleton> BentSkel = BuildWave5HumanoidSkeleton(TEXT("W5_BentHipSkel"));
				{
					FReferenceSkeletonModifier Mod(BentSkel.Get());
					Mod.UpdateRefPoseTransform(CalfLIdx, FTransform(FVector(0.0, 40.0, 6.0)));
					Mod.UpdateRefPoseTransform(CalfRIdx, FTransform(FVector(0.0, 40.0, 6.0)));
				}
				TStrongObjectPtr<USkeletalMesh> BentBodyMesh = BuildTubeMesh(
					TEXT("W5_BentHipBody"), BentSkel.Get(), SkinMat.Get(), 28, 32, FemaleTorsoPos, TorsoWeights);
				BodyComp->SetSkeletalMesh(BentBodyMesh.Get());
				const FADODrapeAndLayeringReport BentDrapeRep = Sub->RunDrapeAndLayeringDataOptics(BodyComp, GarmentComp);
				const FADOGarmentFitReport BentFitRep = Sub->RunGarmentFitDataOptics(BodyComp, GarmentComp);
				TestTrue(TEXT("3a2 With the hips bent past 90 degrees both say the waist was not measured"),
					!BentDrapeRep.bWaistPouchMeasured && !BentFitRep.bWaistPouchMeasured);
				BodyComp->SetSkeletalMesh(HeadlessBodyMesh.Get());

				// Bent forward to all fours, the band follows the spine: along it, facing the floor.
				ADO_NS::FClothPouchBand Bent;
				TestTrue(TEXT("3a2 Band resolves with the spine level"), ADO_NS::MakeFrontWaistBand(
					FVector(0.0, 0.0, 60.0), FVector(0.0, 44.0, 60.0), FVector(1.0, 0.0, 0.0), FVector(0.0, 0.2, -1.0), Bent));
				TestTrue(TEXT("3a2 Band runs along the spine and faces down"),
					Bent.Up.Equals(FVector(0.0, 1.0, 0.0), 0.001) && Bent.Fwd.Equals(FVector(0.0, 0.0, -1.0), 0.001) &&
					Bent.BottomUpCm > 0.0 && Bent.TopUpCm < 22.0);
			}

			// 3b: Dead/frozen Medieval Sway pocket — pp_LeftBreast & pp_RightBreast sway +/-1.2 cm (24 mm peak-to-peak!)
			// while bodice cloth stays 100% rigid on spine_03 (0.0 mm local bust mound relief!) -> CLOTH_NOT_MOVING_FREELY!
			TStrongObjectPtr<USkeletalMesh> SwayBodyMesh = BuildTubeMesh(
				TEXT("W5_SwayBody"), Skel.Get(), SkinMat.Get(), 28, 32, FemaleTorsoPos,
				[&](int32, int32, const FVector3f& P)
				{
					if (P.Y > 3.0f && P.Z >= 116.0f && P.Z <= 128.0f && FMath::Abs(P.X) >= 2.0f && FMath::Abs(P.X) <= 13.0f)
					{
						return UE::AnimationCore::FBoneWeights::Create({
							UE::AnimationCore::FBoneWeight((P.X >= 0.0f) ? BreastLIdx : BreastRIdx, 1.0f)
						});
					}
					return TorsoWeights(0, 0, P);
				});
			TStrongObjectPtr<UAnimSequence> SwayAnim(NewObject<UAnimSequence>(GetTransientPackage(), TEXT("W5_BreastSwayAnim"), RF_Transient));
			SwayAnim->SetSkeleton(Skel.Get());
			{
				IAnimationDataController& Ctrl = SwayAnim->GetController();
				Ctrl.OpenBracket(FText::FromString(TEXT("BuildW5SwayAnim")));
				Ctrl.InitializeModel();
				Ctrl.SetFrameRate(FFrameRate(30, 1));
				Ctrl.SetNumberOfFrames(FFrameNumber(30));
				Ctrl.AddBoneCurve(TEXT("pp_LeftBreast"));
				Ctrl.AddBoneCurve(TEXT("pp_RightBreast"));
				const FTransform RefBL = Ref.GetRefBonePose()[BreastLIdx];
				const FTransform RefBR = Ref.GetRefBonePose()[BreastRIdx];
				TArray<FVector3f> PL, PR, SL, SR;
				TArray<FQuat4f> RL, RR;
				for (int32 f = 0; f <= 30; ++f)
				{
					const float Phase = 2.0f * PI * (static_cast<float>(f) / 30.0f);
					const float SwayX = 1.2f * FMath::Sin(Phase); // 24 mm peak-to-peak lateral breast sway!
					PL.Add(FVector3f(RefBL.GetLocation() + FVector(SwayX, 0.0, 0.0)));
					PR.Add(FVector3f(RefBR.GetLocation() + FVector(SwayX, 0.0, 0.0)));
					RL.Add(FQuat4f(RefBL.GetRotation()));
					RR.Add(FQuat4f(RefBR.GetRotation()));
					SL.Add(FVector3f::OneVector);
					SR.Add(FVector3f::OneVector);
				}
				Ctrl.SetBoneTrackKeys(TEXT("pp_LeftBreast"), PL, RL, SL);
				Ctrl.SetBoneTrackKeys(TEXT("pp_RightBreast"), PR, RR, SR);
				Ctrl.NotifyPopulated();
				Ctrl.CloseBracket();
			}
			// Rigid oversized bodice hovering 1.5 cm off breast domes weighted purely to spine_03 (zero local bust relief during sway!)
			TStrongObjectPtr<USkeletalMesh> FrozenPocketBodice = BuildFittedBodice(TEXT("W5_FrozenPocketBodice"), 1.5f, false);
			BodyComp->SetSkeletalMesh(SwayBodyMesh.Get());
			GarmentComp->SetSkeletalMesh(FrozenPocketBodice.Get());
			const FADODrapeAndLayeringReport DeadSwayRep = Sub->RunDrapeAndLayeringDataOptics(
				BodyComp, GarmentComp, nullptr, SwayAnim.Get(), -1.0f, TEXT(""), 256);
			TestTrue(FString::Printf(TEXT("3b Flags CLOTH_NOT_MOVING_FREELY (BreastSway=%.1f mm, LocalRelief=%.2f mm, Codes=%s)"),
				DeadSwayRep.BreastLateralSwayExcursionMm, DeadSwayRep.LocalBustMoundReliefExcursionMm, *DeadSwayRep.SummaryLog),
				DeadSwayRep.BreastLateralSwayExcursionMm >= 12.0f &&
				DeadSwayRep.LocalBustMoundReliefExcursionMm < 1.2f &&
				DeadSwayRep.FailureCodes.Contains(TEXT("CLOTH_NOT_MOVING_FREELY")));

			// 3c: Skirt front pulled in between the thighs -> CLOTH_PULLED_BETWEEN_LEGS; a straight skirt, or a smaller dip
			// under a long stride where cloth runs diagonally between the legs, is normal.
			auto BuildSkirt = [&](const TCHAR* Name, float DipCm)
			{
				return BuildTubeMesh(Name, Skel.Get(), ClothMat.Get(), 40, 96,
					[DipCm](int32, int32, float ZF, float Ang) -> FVector3f
					{
						FVector3f P(17.0f * FMath::Cos(Ang), 13.0f * FMath::Sin(Ang), FMath::Lerp(36.0f, 104.0f, ZF));
						if (P.Y > 0.0f && P.Z < 88.0f && FMath::Abs(P.X) <= 7.0f)
						{
							P.Y -= DipCm * (0.5f + 0.5f * FMath::Cos(PI * P.X / 7.0f));
						}
						return P;
					},
					[&](int32, int32, const FVector3f&)
					{
						return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(PelvisIdx, 1.0f) });
					});
			};
			const TCHAR* ThighCode = TEXT("CLOTH_PULLED_BETWEEN_LEGS");
			TStrongObjectPtr<USkeletalMesh> StraightSkirt = BuildSkirt(TEXT("W5_StraightSkirt"), 0.0f);
			GarmentComp->SetSkeletalMesh(StraightSkirt.Get());
			const FADODrapeAndLayeringReport StraightRep = Sub->RunDrapeAndLayeringDataOptics(BodyComp, GarmentComp, nullptr, nullptr, -1.0f, TEXT(""), 256);
			TestFalse(FString::Printf(TEXT("3c Straight skirt is not flagged (%.1f mm; %s)"), StraightRep.InterThighInwardConcavityMm, *StraightRep.SummaryLog),
				StraightRep.FailureCodes.Contains(ThighCode));
			TStrongObjectPtr<USkeletalMesh> DippedSkirt = BuildSkirt(TEXT("W5_DippedSkirt"), 6.2f);
			GarmentComp->SetSkeletalMesh(DippedSkirt.Get());
			const FADODrapeAndLayeringReport DippedRep = Sub->RunDrapeAndLayeringDataOptics(BodyComp, GarmentComp, nullptr, nullptr, -1.0f, TEXT(""), 256);
			TestTrue(FString::Printf(TEXT("3c 62 mm groove between the thighs is flagged (%.1f mm; %s)"), DippedRep.InterThighInwardConcavityMm, *DippedRep.SummaryLog),
				DippedRep.InterThighInwardConcavityMm > 28.0f && DippedRep.FailureCodes.Contains(ThighCode));
			TestTrue(TEXT("3c Says where"), DippedRep.TopOffenders.ContainsByPredicate([&](const FADOOpticsVertexOffender& O)
			{
				return O.IssueType == ThighCode && O.LocationCm.Y > 0.0 && FMath::Abs(O.LocationCm.X) < 5.0;
			}));

			TStrongObjectPtr<UAnimSequence> LongStride(NewObject<UAnimSequence>(GetTransientPackage(), TEXT("W5_LongStride"), RF_Transient));
			LongStride->SetSkeleton(Skel.Get());
			{
				IAnimationDataController& Ctrl = LongStride->GetController();
				Ctrl.OpenBracket(FText::FromString(TEXT("BuildW5LongStride")));
				Ctrl.InitializeModel();
				Ctrl.SetFrameRate(FFrameRate(10, 1));
				Ctrl.SetNumberOfFrames(FFrameNumber(10));
				for (const TPair<FName, double>& Leg : { TPair<FName, double>(TEXT("thigh_l"), 45.0), TPair<FName, double>(TEXT("thigh_r"), -45.0) })
				{
					const FTransform RefT = Ref.GetRefBonePose()[Ref.FindBoneIndex(Leg.Key)];
					TArray<FVector3f> P, S;
					TArray<FQuat4f> R;
					for (int32 f = 0; f <= 10; ++f)
					{
						P.Add(FVector3f(RefT.GetLocation()));
						R.Add(FQuat4f(FQuat(FVector::XAxisVector, FMath::DegreesToRadians(Leg.Value)) * RefT.GetRotation()));
						S.Add(FVector3f::OneVector);
					}
					Ctrl.AddBoneCurve(Leg.Key);
					Ctrl.SetBoneTrackKeys(Leg.Key, P, R, S);
				}
				Ctrl.NotifyPopulated();
				Ctrl.CloseBracket();
			}
			TStrongObjectPtr<USkeletalMesh> SmallDipSkirt = BuildSkirt(TEXT("W5_SmallDipSkirt"), 4.2f);
			GarmentComp->SetSkeletalMesh(SmallDipSkirt.Get());
			const FADODrapeAndLayeringReport StrideRep = Sub->RunDrapeAndLayeringDataOptics(BodyComp, GarmentComp, nullptr, LongStride.Get(), 0.5f, TEXT(""), 256);
			TestFalse(FString::Printf(TEXT("3c 42 mm dip under a long stride is normal (%.1f mm; %s)"), StrideRep.InterThighInwardConcavityMm, *StrideRep.SummaryLog),
				StrideRep.FailureCodes.Contains(ThighCode));
		}
	}

	// ============================================================================================================
	// 4. ADO_ClothSolverOptics: External AddClothCollisionSource Substep-Interp & Low-FPS Tunnel Risk
	// ============================================================================================================
	{
		TStrongObjectPtr<USkeletalMesh> SolverBodyMesh = BuildTubeMesh(
			TEXT("W5_SolverBody"), Skel.Get(), SkinMat.Get(), 20, 20,
			[](int32, int32, float ZF, float Ang)
			{
				return FVector3f(12.0f * FMath::Cos(Ang), 9.0f * FMath::Sin(Ang), FMath::Lerp(0.0f, 138.0f, ZF));
			},
			[&](int32, int32, const FVector3f& P)
			{
				int32 B = SpineIdx;
				if (P.Z < 10.0f) B = (P.X >= 0.0f) ? FootLIdx : FootRIdx;
				else if (P.Z < 50.0f) B = (P.X >= 0.0f) ? CalfLIdx : CalfRIdx;
				else if (P.Z < 90.0f) B = (P.X >= 0.0f) ? ThighLIdx : ThighRIdx;
				else if (P.Z < 106.0f) B = PelvisIdx;
				return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(B, 1.0f) });
			});

		TStrongObjectPtr<USkeletalMesh> SolverClothMesh = BuildTubeMesh(
			TEXT("W5_SolverCloth"), Skel.Get(), ClothMat.Get(), 16, 20,
			[](int32, int32, float ZF, float Ang)
			{
				return FVector3f(15.0f * FMath::Cos(Ang), 12.0f * FMath::Sin(Ang), FMath::Lerp(20.0f, 134.0f, ZF));
			},
			[&](int32, int32, const FVector3f&)
			{
				return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(SpineIdx, 1.0f) });
			});
		{
			UClothingAssetCommon* CA = NewObject<UClothingAssetCommon>(SolverClothMesh.Get(), TEXT("W5_SolverCA"), RF_Transient);
			CA->UsedBoneNames = { TEXT("spine_03") };
			CA->UsedBoneIndices = { SpineIdx };
			FClothLODDataCommon& Lod = CA->LodData.AddDefaulted_GetRef();
			FClothPhysicalMeshData& Phys = Lod.PhysicalMeshData;
			TArray<float> MaxDist;
			for (int32 r = 0; r <= 10; ++r)
			{
				const float Z = FMath::Lerp(20.0f, 134.0f, static_cast<float>(r) / 10.0f);
				for (int32 s = 0; s < 16; ++s)
				{
					const float Ang = (2.0f * PI * s) / 16.0f;
					Phys.Vertices.Add(FVector3f(15.0f * FMath::Cos(Ang), 12.0f * FMath::Sin(Ang), Z));
					Phys.Normals.Add(FVector3f(FMath::Cos(Ang), FMath::Sin(Ang), 0.0f));
					FClothVertBoneData BD; BD.NumInfluences = 1; BD.BoneIndices[0] = 0; BD.BoneWeights[0] = 1.0f;
					Phys.BoneData.Add(BD);
					MaxDist.Add((r >= 9) ? 0.0f : 35.0f);
				}
			}
			for (int32 r = 0; r < 10; ++r)
			{
				for (int32 s = 0; s < 16; ++s)
				{
					const int32 ns = (s + 1) % 16;
					const uint32 A = r * 16 + s, B = r * 16 + ns, C = (r + 1) * 16 + ns, D = (r + 1) * 16 + s;
					Phys.Indices.Append({ A, C, B, A, D, C });
				}
			}
			Phys.AddWeightMap(EWeightMapTargetCommon::MaxDistance).Values = MoveTemp(MaxDist);
			SolverClothMesh->AddClothingAsset(CA);
		}

		// External UPhysicsAsset attached via AddClothCollisionSource with an oversized dynamic thigh_l capsule!
		TStrongObjectPtr<UPhysicsAsset> ExternalPA(NewObject<UPhysicsAsset>(GetTransientPackage(), TEXT("W5_ExternalDynamicPA"), RF_Transient));
		{
			USkeletalBodySetup* BS = NewObject<USkeletalBodySetup>(ExternalPA.Get(), TEXT("BS_ThighL"), RF_Transient);
			BS->BoneName = TEXT("thigh_l");
			FKSphylElem Cap;
			Cap.Center = FVector(0.0, 0.0, -20.0);
			Cap.Radius = 11.5f;
			Cap.Length = 30.0f;
			BS->AggGeom.SphylElems.Add(Cap);
			ExternalPA->SkeletalBodySetups.Add(BS);
			ExternalPA->UpdateBodySetupIndexMap();
		}

		// High-speed kicking stride animation (thigh_l swings +/-55 deg in 0.25s -> peak distal speed >> 100 cm/s!)
		TStrongObjectPtr<UAnimSequence> FastStrideAnim(NewObject<UAnimSequence>(GetTransientPackage(), TEXT("W5_FastStrideAnim"), RF_Transient));
		FastStrideAnim->SetSkeleton(Skel.Get());
		{
			IAnimationDataController& Ctrl = FastStrideAnim->GetController();
			Ctrl.OpenBracket(FText::FromString(TEXT("BuildW5FastStride")));
			Ctrl.InitializeModel();
			Ctrl.SetFrameRate(FFrameRate(30, 1));
			Ctrl.SetNumberOfFrames(FFrameNumber(15));
			Ctrl.AddBoneCurve(TEXT("thigh_l"));
			const FTransform RefTL = Ref.GetRefBonePose()[ThighLIdx];
			TArray<FVector3f> P, S;
			TArray<FQuat4f> R;
			for (int32 f = 0; f <= 15; ++f)
			{
				const float Phase = 2.0f * PI * (static_cast<float>(f) / 15.0f);
				const float AngDeg = 55.0f * FMath::Sin(Phase);
				P.Add(FVector3f(RefTL.GetLocation()));
				R.Add(FQuat4f(RefTL.GetRotation() * FQuat(FVector::XAxisVector, FMath::DegreesToRadians(AngDeg))));
				S.Add(FVector3f::OneVector);
			}
			Ctrl.SetBoneTrackKeys(TEXT("thigh_l"), P, R, S);
			Ctrl.NotifyPopulated();
			Ctrl.CloseBracket();
		}

		USkeletalMeshComponent* SolverBodyComp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		SolverBodyComp->SetSkeletalMesh(SolverBodyMesh.Get());
		Scene.AddComponent(SolverBodyComp, FTransform::Identity);

		USkeletalMeshComponent* SolverClothComp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		SolverClothComp->SetSkeletalMesh(SolverClothMesh.Get());
		Scene.AddComponent(SolverClothComp, FTransform::Identity);
		SolverClothComp->AddClothCollisionSource(SolverBodyComp, ExternalPA.Get());
		ON_SCOPE_EXIT
		{
			Scene.RemoveComponent(SolverClothComp);
			Scene.RemoveComponent(SolverBodyComp);
		};

		const FADOClothSolverOpticsReport SolverRep = Sub->AuditClothSolverAndSubClothSlip(
			SolverClothComp, SolverBodyComp, FastStrideAnim.Get(), 0,
			0.05f, 0.05f, 0.90f, 135.0f, 0.10f, TEXT(""), 256,
			true, true, 30.0f, 3.0f);
		TestFalse(TEXT("4a Dynamic external AddClothCollisionSource + fast low-FPS limb swing fails"), SolverRep.bPassed);
		TestTrue(FString::Printf(TEXT("4a Flags CLOTH_EXTERNAL_COLLIDER_NO_SUBSTEP_INTERP (Sources=%d, DynPrims=%d)"),
			SolverRep.ExternalCollisionSourceCount, SolverRep.ExternalDynamicBoneCollisionCount),
			SolverRep.ExternalCollisionSourceCount == 1 &&
			SolverRep.ExternalDynamicBoneCollisionCount >= 1 &&
			SolverRep.FailureCodes.Contains(TEXT("CLOTH_EXTERNAL_COLLIDER_NO_SUBSTEP_INTERP")));
		TestTrue(FString::Printf(TEXT("4b Flags CLOTH_FIXED_SUBSTEPS_LOW_FPS_TUNNEL_RISK (Speed=%.1f cm/s, Travel=%.2f cm/substep)"),
			SolverRep.PeakAnimatedLimbSpeedCmPerSec, SolverRep.EstimatedLowFpsTravelPerSubstepCm),
			SolverRep.PeakAnimatedLimbSpeedCmPerSec > 200.0f &&
			SolverRep.EstimatedLowFpsTravelPerSubstepCm > 3.0f &&
			SolverRep.FailureCodes.Contains(TEXT("CLOTH_FIXED_SUBSTEPS_LOW_FPS_TUNNEL_RISK")));
	}

	// ============================================================================================================
	// 5. ADO_StrideRatchetOptics: PIE Hitch Stress Profile, Hem Girth vs Stride Envelope & Anterior Knee-Snag
	// ============================================================================================================
	{
		TStrongObjectPtr<USkeletalMesh> WalkBodyMesh = BuildTubeMesh(
			TEXT("W5_WalkBody"), Skel.Get(), SkinMat.Get(), 24, 24,
			[](int32, int32, float ZF, float Ang)
			{
				return FVector3f(12.5f * FMath::Cos(Ang), 9.5f * FMath::Sin(Ang), FMath::Lerp(0.0f, 138.0f, ZF));
			},
			[&](int32, int32, const FVector3f& P)
			{
				int32 B = SpineIdx;
				if (P.Z < 10.0f) B = (P.X >= 0.0f) ? FootLIdx : FootRIdx;
				else if (P.Z < 50.0f) B = (P.X >= 0.0f) ? CalfLIdx : CalfRIdx;
				else if (P.Z < 90.0f) B = (P.X >= 0.0f) ? ThighLIdx : ThighRIdx;
				else if (P.Z < 106.0f) B = PelvisIdx;
				return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(B, 1.0f) });
			});

		auto BuildSkirt = [&](const FString& Name, float HemFlareRadiusCm, bool bFrontOnlyHemCtrl) -> TStrongObjectPtr<USkeletalMesh>
		{
			return BuildTubeMesh(
				Name, Skel.Get(), ClothMat.Get(), 24, 28,
				[=](int32, int32, float ZF, float Ang)
				{
					const float R = FMath::Lerp(HemFlareRadiusCm, 13.5f, ZF);
					return FVector3f(R * FMath::Cos(Ang), R * FMath::Sin(Ang), FMath::Lerp(12.0f, 134.0f, ZF));
				},
				[&](int32, int32, const FVector3f& P)
				{
					const float HemBlend = FMath::Clamp(1.0f - (P.Z - 12.0f) / 40.0f, 0.0f, 1.0f);
					const bool bApplyCtrl = (!bFrontOnlyHemCtrl || P.Y > 2.0f);
					if (bApplyCtrl && HemBlend > 0.05f)
					{
						return UE::AnimationCore::FBoneWeights::Create({
							UE::AnimationCore::FBoneWeight(SkirtHemCtrlIdx, HemBlend),
							UE::AnimationCore::FBoneWeight(PelvisIdx, 1.0f - HemBlend)
						});
					}
					return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight((P.Z >= 104.0f) ? SpineIdx : PelvisIdx, 1.0f) });
				});
		};

		auto BuildWalkAnim = [&](const FString& Name, float SwingMaxDeg, float HemLiftCm) -> TStrongObjectPtr<UAnimSequence>
		{
			TStrongObjectPtr<UAnimSequence> Anim(NewObject<UAnimSequence>(GetTransientPackage(), FName(*Name), RF_Transient));
			Anim->SetSkeleton(Skel.Get());
			IAnimationDataController& Ctrl = Anim->GetController();
			Ctrl.OpenBracket(FText::FromString(TEXT("BuildW5Walk")));
			Ctrl.InitializeModel();
			Ctrl.SetFrameRate(FFrameRate(30, 1));
			Ctrl.SetNumberOfFrames(FFrameNumber(60));
			Ctrl.AddBoneCurve(TEXT("thigh_l"));
			Ctrl.AddBoneCurve(TEXT("thigh_r"));
			Ctrl.AddBoneCurve(TEXT("skirt_hem_ctrl"));
			const FTransform RefTL = Ref.GetRefBonePose()[ThighLIdx];
			const FTransform RefTR = Ref.GetRefBonePose()[ThighRIdx];
			const FTransform RefHem = Ref.GetRefBonePose()[SkirtHemCtrlIdx];
			TArray<FVector3f> TLP, TLS, TRP, TRS, HP, HS;
			TArray<FQuat4f> TLR, TRR, HR;
			for (int32 f = 0; f <= 60; ++f)
			{
				const float Alpha = static_cast<float>(f) / 60.0f;
				const float Phase = 2.0f * PI * 2.0f * Alpha;
				const float Deg = SwingMaxDeg * FMath::Sin(Phase);
				TLP.Add(FVector3f(RefTL.GetLocation()));
				TLR.Add(FQuat4f(RefTL.GetRotation() * FQuat(FVector::XAxisVector, FMath::DegreesToRadians(Deg))));
				TLS.Add(FVector3f::OneVector);
				TRP.Add(FVector3f(RefTR.GetLocation()));
				TRR.Add(FQuat4f(RefTR.GetRotation() * FQuat(FVector::XAxisVector, FMath::DegreesToRadians(-Deg))));
				TRS.Add(FVector3f::OneVector);
				HP.Add(FVector3f(RefHem.GetLocation() + FVector(0.0, 0.0, HemLiftCm * FMath::SmoothStep(0.0f, 0.75f, Alpha))));
				HR.Add(FQuat4f(RefHem.GetRotation()));
				HS.Add(FVector3f::OneVector);
			}
			Ctrl.SetBoneTrackKeys(TEXT("thigh_l"), TLP, TLR, TLS);
			Ctrl.SetBoneTrackKeys(TEXT("thigh_r"), TRP, TRR, TRS);
			Ctrl.SetBoneTrackKeys(TEXT("skirt_hem_ctrl"), HP, HR, HS);
			Ctrl.NotifyPopulated();
			Ctrl.CloseBracket();
			return Anim;
		};

		// 5a: Narrow ankle skirt (R = 13.5 cm -> girth ~ 84.8 cm) vs wide 32-deg stride (ankle sep ~ 86 cm -> envelope ~ 192 cm, ratio ~ 0.44 < 0.85!)
		// + PIE hitch stress profile enabled!
		TStrongObjectPtr<USkeletalMesh> NarrowGirthSkirt = BuildSkirt(TEXT("W5_NarrowGirthSkirt"), 13.5f, false);
		TStrongObjectPtr<UAnimSequence> WideStrideAnim = BuildWalkAnim(TEXT("W5_WideStride"), 32.0f, 0.0f);
		const FADOStrideRatchetOpticsReport NarrowRep = Sub->RunMultiStrideGarmentRatchetOptics(
			WalkBodyMesh.Get(), NarrowGirthSkirt.Get(), WideStrideAnim.Get(),
			0, 0.15f, 2.0f, 120.0f, 6, 0.0f, 45.0f, 18.0f, 0.62f, 0.68f, true, TEXT(""), 256,
			/*bEnablePieHitchStressProfile=*/true, /*TargetPieFps=*/45.0f, /*bUseGpuVramReadback=*/true,
			/*MaxAllowedAnteriorHemRiseMm=*/55.0f, /*MinAllowedHemGirthToStrideRatio=*/0.85f);
		TestFalse(TEXT("5a Narrow closed ankle skirt fails against wide stride"), NarrowRep.bPassed);
		TestTrue(FString::Printf(TEXT("5a PIE hitch profile active & flags GARMENT_HEM_GIRTH_TOO_NARROW_FOR_STRIDE (Girth=%.1fcm, StrideSep=%.1fcm, Ratio=%.2f)"),
			NarrowRep.MeasuredHemCircumferenceCm, NarrowRep.PeakAnkleStrideSepCm, NarrowRep.HemGirthToStrideEnvelopeRatio),
			NarrowRep.bUsedPieHitchProfile &&
			NarrowRep.MeasuredHemCircumferenceCm > 60.0f &&
			NarrowRep.HemGirthToStrideEnvelopeRatio < 0.85f &&
			NarrowRep.FailureCodes.Contains(TEXT("GARMENT_HEM_GIRTH_TOO_NARROW_FOR_STRIDE")));

		// 5b: Localized front-only knee-snag ratchet (+72 mm anterior lift, 0 mm posterior -> 360-deg mean ~36 mm < 45 mm, but AnteriorSectorNetHemRiseMm >= 55 mm!)
		TStrongObjectPtr<USkeletalMesh> FrontSnagSkirt = BuildSkirt(TEXT("W5_FrontSnagSkirt"), 28.0f, true);
		TStrongObjectPtr<UAnimSequence> FrontSnagAnim = BuildWalkAnim(TEXT("W5_FrontSnagAnim"), 8.0f, 7.2f);
		const FADOStrideRatchetOpticsReport FrontSnagRep = Sub->RunMultiStrideGarmentRatchetOptics(
			WalkBodyMesh.Get(), FrontSnagSkirt.Get(), FrontSnagAnim.Get(),
			0, 0.15f, 2.0f, 120.0f, 8, 0.0f, 45.0f, 18.0f, 0.62f, 0.68f, true, TEXT(""), 256,
			false, 45.0f, true, 55.0f, 0.0f);
		TestFalse(FString::Printf(TEXT("5b Localized anterior knee-snag ratchet fails (%s)"), *FrontSnagRep.SummaryLog),
			FrontSnagRep.bPassed);
		TestTrue(FString::Printf(TEXT("5b AnteriorSectorNetHemRiseMm >= 55 mm (actual %.1f mm; 360-deg mean=%.1f mm) -> GARMENT_STRIDE_HEM_RIDEUP_RATCHET"),
			FrontSnagRep.AnteriorSectorNetHemRiseMm, FrontSnagRep.NetHemRatchetRiseMm),
			FrontSnagRep.AnteriorSectorNetHemRiseMm >= 55.0f &&
			FrontSnagRep.FailureCodes.Contains(TEXT("GARMENT_STRIDE_HEM_RIDEUP_RATCHET")));

		// =========================================================================
		// 6. External IKRetarget / CopyPose Animation Driver Preservation (Core)
		// =========================================================================
		{
			FPreviewScene::ConstructionValues ExtCV;
			ExtCV.SetTransactional(false);
			ExtCV.SetCreatePhysicsScene(false);
			FPreviewScene ExtScene(ExtCV);
			UWorld* ExtWorld = ExtScene.GetWorld();
			AActor* ExtHost = ExtWorld ? ExtWorld->SpawnActor<AActor>() : nullptr;
			if (ExtHost)
			{
				USkeletalMeshComponent* DriverComp = NewObject<USkeletalMeshComponent>(ExtHost, TEXT("IKRetargetSourceDriver"));
				DriverComp->SetSkeletalMeshAsset(WalkBodyMesh.Get());
				DriverComp->SetAnimationMode(EAnimationMode::AnimationSingleNode);
				DriverComp->SetVisibility(false);
				ExtHost->SetRootComponent(DriverComp);
				DriverComp->RegisterComponent();

				USkeletalMeshComponent* RetargetBodyComp = NewObject<USkeletalMeshComponent>(ExtHost, TEXT("RetargetedBlendableBody"));
				RetargetBodyComp->SetSkeletalMeshAsset(WalkBodyMesh.Get());
				RetargetBodyComp->SetAnimationMode(EAnimationMode::AnimationBlueprint);
				RetargetBodyComp->SetupAttachment(DriverComp);
				RetargetBodyComp->RegisterComponent();

				USkeletalMeshComponent* FollowerGarmentComp = NewObject<USkeletalMeshComponent>(ExtHost, TEXT("FollowerSkirt"));
				FollowerGarmentComp->SetSkeletalMeshAsset(FrontSnagSkirt.Get());
				FollowerGarmentComp->SetLeaderPoseComponent(RetargetBodyComp);
				FollowerGarmentComp->SetupAttachment(RetargetBodyComp);
				FollowerGarmentComp->RegisterComponent();

				TestEqual(TEXT("6a ResolveExternalAnimationDriverComponent honors explicit driver"),
					AgentDataOpticsCore::ResolveExternalAnimationDriverComponent(RetargetBodyComp, DriverComp), DriverComp);

				AgentDataOpticsCore::FClothTemporalJitterConfig JitCfg;
				JitCfg.MeasuredFrameCount = 6;
				JitCfg.WarmupSettleSec = 0.0f;
				JitCfg.OptionalAnimationDriverComponent = DriverComp;
				const AgentDataOpticsCore::FClothTemporalJitterReport JitExtRep =
					AgentDataOpticsCore::RunClothTemporalJitterOptics(RetargetBodyComp, FollowerGarmentComp, WideStrideAnim.Get(), JitCfg);
				TestTrue(TEXT("6b TemporalJitter with external driver completes and preserves Body AnimationBlueprint mode"),
					JitExtRep.EvaluatedFrameCount >= 3 &&
					RetargetBodyComp->GetAnimationMode() == EAnimationMode::AnimationBlueprint &&
					DriverComp->GetAnimationMode() == EAnimationMode::AnimationSingleNode);

				AgentDataOpticsCore::FStrideRatchetOpticsConfig RatCfg;
				RatCfg.InitialSettleSec = 0.05f;
				RatCfg.TotalWalkDurationSec = 0.5f;
				RatCfg.CheckpointCount = 4;
				RatCfg.OptionalAnimationDriverComponent = DriverComp;
				const AgentDataOpticsCore::FStrideRatchetOpticsReport RatExtRep =
					AgentDataOpticsCore::RunMultiStrideGarmentRatchetOptics(RetargetBodyComp, FollowerGarmentComp, WideStrideAnim.Get(), RatCfg);
				TestTrue(TEXT("6c StrideRatchet with external driver completes and preserves Body AnimationBlueprint mode"),
					RatExtRep.EvaluatedCheckpointCount >= 4 &&
					RetargetBodyComp->GetAnimationMode() == EAnimationMode::AnimationBlueprint &&
					DriverComp->GetAnimationMode() == EAnimationMode::AnimationSingleNode);

				AgentDataOpticsCore::FDrapeAndLayeringConfig DrapeCfg;
				DrapeCfg.Resolution = 128;
				DrapeCfg.OptionalAnimationDriverComponent = DriverComp;
				const AgentDataOpticsCore::FDrapeAndLayeringReport DrapeExtRep =
					AgentDataOpticsCore::RunDrapeAndLayeringDataOptics(RetargetBodyComp, FollowerGarmentComp, nullptr, WideStrideAnim.Get(), DrapeCfg);
				TestTrue(TEXT("6d DrapeAndLayering with external driver completes and preserves Body AnimationBlueprint mode"),
					DrapeExtRep.bSuccess &&
					RetargetBodyComp->GetAnimationMode() == EAnimationMode::AnimationBlueprint &&
					DriverComp->GetAnimationMode() == EAnimationMode::AnimationSingleNode);
			}
		}
	}

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
