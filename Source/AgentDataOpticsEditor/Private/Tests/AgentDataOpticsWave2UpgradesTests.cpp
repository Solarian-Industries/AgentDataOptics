// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "Misc/AutomationTest.h"

#include "AgentDataOpticsSubsystem.h"
#include "ADO/ADO_OptionalBackends.h"
#include "ADO/ADO_PerfOptics.h"
#include "ADO/ADO_RhiGuards.h"

#include "Animation/MorphTarget.h"
#include "Animation/Skeleton.h"
#include "AssetCompilingManager.h"
#include "BoneWeights.h"
#include "ClothLODData.h"
#include "ClothPhysicalMeshData.h"
#include "ClothingAsset.h"
#include "Components/PoseableMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Editor.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAssetCommon.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "MeshDescription.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "PointWeightMap.h"
#include "PreviewScene.h"
#include "RHI.h"
#include "ReferenceSkeleton.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "Rendering/SkeletalMeshModel.h"
#include "SkeletalMeshAttributes.h"
#include "StaticMeshAttributes.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UnrealType.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace ADOWave2TestInternal
{
	static TStrongObjectPtr<UMaterial> BuildConstantRoughnessMaterial(
		const FString& BaseName,
		const FLinearColor& BaseColorLinear,
		float RoughnessVal,
		bool bTwoSided = false,
		bool bEnableSkeletalMeshUsage = true)
	{
		TStrongObjectPtr<UMaterial> Mat(NewObject<UMaterial>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), FName(*BaseName)),
			RF_Transient));
		Mat->TwoSided = bTwoSided;
		Mat->bAutomaticallySetUsageInEditor = bEnableSkeletalMeshUsage;
		PRAGMA_DISABLE_DEPRECATION_WARNINGS
		Mat->bUsedWithSkeletalMesh = bEnableSkeletalMeshUsage;
		Mat->bUsedWithClothing = bEnableSkeletalMeshUsage;
		Mat->bUsedWithMorphTargets = bEnableSkeletalMeshUsage;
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

	static TStrongObjectPtr<USkeleton> BuildHumanoidTestSkeleton(const FString& Name, float HeadShiftYCm = 0.0f)
	{
		TStrongObjectPtr<USkeleton> Skel(NewObject<USkeleton>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), USkeleton::StaticClass(), FName(*Name)),
			RF_Transient));
		FReferenceSkeletonModifier Mod(Skel.Get());
		Mod.Add(FMeshBoneInfo(TEXT("root"), TEXT("root"), INDEX_NONE), FTransform::Identity);                                // 0
		Mod.Add(FMeshBoneInfo(TEXT("pelvis"), TEXT("pelvis"), 0), FTransform(FVector(0.0, 0.0, 95.0)));                     // 1 -> (0,0,95)
		Mod.Add(FMeshBoneInfo(TEXT("spine_03"), TEXT("spine_03"), 1), FTransform(FVector(0.0, 0.0, 27.0)));                 // 2 -> (0,0,122)
		Mod.Add(FMeshBoneInfo(TEXT("neck_01"), TEXT("neck_01"), 2), FTransform(FVector(0.0, 0.0, 13.0)));                   // 3 -> (0,0,135)
		Mod.Add(FMeshBoneInfo(TEXT("head"), TEXT("head"), 3), FTransform(FVector(0.0, HeadShiftYCm, 15.0)));                // 4 -> (0,HeadShiftY,150)
		Mod.Add(FMeshBoneInfo(TEXT("clavicle_l"), TEXT("clavicle_l"), 2), FTransform(FVector(12.0, 0.0, 12.0)));            // 5 -> (12,0,134)
		Mod.Add(FMeshBoneInfo(TEXT("clavicle_pec_l"), TEXT("clavicle_pec_l"), 5), FTransform(FVector(-3.0, 6.0, -10.0)));   // 6 -> (9,6,124)
		Mod.Add(FMeshBoneInfo(TEXT("upperarm_l"), TEXT("upperarm_l"), 5), FTransform(FVector(5.6, 0.0, -12.0)));            // 7 -> (17.6,0,122)
		Mod.Add(FMeshBoneInfo(TEXT("lowerarm_l"), TEXT("lowerarm_l"), 7), FTransform(FVector(4.4, 0.0, -14.0)));            // 8 -> (22.0,0,108)
		Mod.Add(FMeshBoneInfo(TEXT("hand_l"), TEXT("hand_l"), 8), FTransform(FVector(1.0, 0.0, -14.0)));                    // 9 -> (23.0,0,94)
		Mod.Add(FMeshBoneInfo(TEXT("clavicle_r"), TEXT("clavicle_r"), 2), FTransform(FVector(-12.0, 0.0, 12.0)));           // 10 -> (-12,0,134)
		Mod.Add(FMeshBoneInfo(TEXT("upperarm_r"), TEXT("upperarm_r"), 10), FTransform(FVector(-5.6, 0.0, -12.0)));          // 11 -> (-17.6,0,122)
		Mod.Add(FMeshBoneInfo(TEXT("lowerarm_r"), TEXT("lowerarm_r"), 11), FTransform(FVector(-4.4, 0.0, -14.0)));          // 12 -> (-22.0,0,108)
		Mod.Add(FMeshBoneInfo(TEXT("thigh_l"), TEXT("thigh_l"), 1), FTransform(FVector(9.0, 0.0, -5.0)));                   // 13 -> (9,0,90)
		Mod.Add(FMeshBoneInfo(TEXT("thigh_r"), TEXT("thigh_r"), 1), FTransform(FVector(-9.0, 0.0, -5.0)));                  // 14 -> (-9,0,90)
		return Skel;
	}

	static TStrongObjectPtr<USkeletalMesh> BuildParameterizedCylinderSkelMesh(
		const FString& Name,
		USkeleton* Skel,
		UMaterialInterface* Mat,
		float ZLo,
		float ZHi,
		int32 Rings,
		int32 Segs,
		TFunctionRef<FVector3f(int32 RingIdx, int32 SegIdx, float ZFrac, float AngleRad)> PosFn,
		TFunctionRef<UE::AnimationCore::FBoneWeights(int32 RingIdx, int32 SegIdx, const FVector3f& Pos)> WeightFn,
		bool bOmitFrontMidSlit = false,
		bool bAppendForearmBox = false,
		float ForearmBoxCenterY = 18.0f)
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
				// Front (+Y) is near s == Segs / 4 (Ang == PI / 2): omit 1 narrow column to create a narrow through-garment slit
				if (bOmitFrontMidSlit &&
					(r >= Rings / 4 && r <= (Rings * 3) / 4) &&
					(s == (Segs / 4)))
				{
					continue;
				}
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

		if (bAppendForearmBox)
		{
			// Distal hand/forearm block weighted 100% to hand_l (bone 9) resting in front (+Y) of the lower torso/skirt
			const UE::AnimationCore::FBoneWeights HandW = UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(9, 1.0f) });
			const FVector3f BoxMin(2.0f, ForearmBoxCenterY - 1.5f, 84.0f);
			const FVector3f BoxMax(9.0f, ForearmBoxCenterY + 1.5f, 94.0f);
			const FVector3f Corners[8] = {
				FVector3f(BoxMin.X, BoxMin.Y, BoxMin.Z),
				FVector3f(BoxMax.X, BoxMin.Y, BoxMin.Z),
				FVector3f(BoxMax.X, BoxMax.Y, BoxMin.Z),
				FVector3f(BoxMin.X, BoxMax.Y, BoxMin.Z),
				FVector3f(BoxMin.X, BoxMin.Y, BoxMax.Z),
				FVector3f(BoxMax.X, BoxMin.Y, BoxMax.Z),
				FVector3f(BoxMax.X, BoxMax.Y, BoxMax.Z),
				FVector3f(BoxMin.X, BoxMax.Y, BoxMax.Z)
			};
			FVertexID BV[8];
			for (int32 i = 0; i < 8; ++i)
			{
				BV[i] = MD.CreateVertex();
				VPos[BV[i]] = Corners[i];
				VSW.Set(BV[i], HandW);
			}
			const int32 Quads[6][4] = {
				{ 3, 2, 6, 7 }, // +Y front
				{ 1, 0, 4, 5 }, // -Y back
				{ 2, 1, 5, 6 }, // +X
				{ 0, 3, 7, 4 }, // -X
				{ 7, 6, 5, 4 }, // +Z
				{ 0, 1, 2, 3 }  // -Z
			};
			for (int32 q = 0; q < 6; ++q)
			{
				auto MkB = [&](int32 CornerIdx, const FVector2f& UV)
				{
					const FVertexInstanceID I = MD.CreateVertexInstance(BV[CornerIdx]);
					IUV.Set(I, 0, UV);
					return I;
				};
				MD.CreateTriangle(PG, { MkB(Quads[q][0], FVector2f(0.1f, 0.1f)), MkB(Quads[q][1], FVector2f(0.9f, 0.1f)), MkB(Quads[q][2], FVector2f(0.9f, 0.9f)) });
				MD.CreateTriangle(PG, { MkB(Quads[q][0], FVector2f(0.1f, 0.1f)), MkB(Quads[q][2], FVector2f(0.9f, 0.9f)), MkB(Quads[q][3], FVector2f(0.1f, 0.9f)) });
			}
		}

		Mesh->CreateMeshDescription(0, MoveTemp(MD));
		Mesh->CommitMeshDescription(0);
		Mesh->Build();
		FAssetCompilingManager::Get().FinishAllCompilation();
		return Mesh;
	}

	static TStrongObjectPtr<UStaticMesh> BuildUvStretchGridStaticMesh(
		const FString& Name,
		UMaterialInterface* Mat,
		float FocusUvUScale,
		float DeformXScale = 1.0f,
		float DeformYOffsetCm = 0.0f)
	{
		TStrongObjectPtr<UStaticMesh> SM(NewObject<UStaticMesh>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), FName(*Name)),
			RF_Transient));
		SM->bAllowCPUAccess = true;
		SM->SetNumSourceModels(1);
		SM->GetSourceModel(0).BuildSettings.bRecomputeNormals = true;
		SM->GetSourceModel(0).BuildSettings.bRecomputeTangents = true;
		SM->GetStaticMaterials().Add(FStaticMaterial(Mat, TEXT("GridMat")));

		FMeshDescription* MD = SM->CreateMeshDescription(0);
		FStaticMeshAttributes SMA(*MD);
		SMA.Register();
		const FPolygonGroupID PG = MD->CreatePolygonGroup();
		SMA.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("GridMat");
		auto VPos = MD->GetVertexPositions();
		auto IUV = SMA.GetVertexInstanceUVs();
		IUV.SetNumChannels(1);

		constexpr int32 NX = 16, NZ = 16;
		TArray<FVertexID> Grid;
		Grid.SetNum((NX + 1) * (NZ + 1));
		for (int32 iz = 0; iz <= NZ; ++iz)
		{
			const float Z = FMath::Lerp(104.0f, 136.0f, static_cast<float>(iz) / NZ);
			for (int32 ix = 0; ix <= NX; ++ix)
			{
				const float X = FMath::Lerp(-16.0f, 16.0f, static_cast<float>(ix) / NX) * DeformXScale;
				const float RadialSq = FMath::Square(X / FMath::Max(DeformXScale, 0.01f)) + FMath::Square(Z - 120.0f);
				const float BumpY = (DeformYOffsetCm != 0.0f) ? (DeformYOffsetCm * FMath::Exp(-RadialSq / 64.0f)) : 0.0f;
				const FVertexID V = MD->CreateVertex();
				VPos[V] = FVector3f(X, 10.0f + BumpY, Z);
				Grid[iz * (NX + 1) + ix] = V;
			}
		}

		for (int32 iz = 0; iz < NZ; ++iz)
		{
			const float V0 = static_cast<float>(iz) / NZ;
			const float V1 = static_cast<float>(iz + 1) / NZ;
			for (int32 ix = 0; ix < NX; ++ix)
			{
				// Central 4x4 quads sit inside [-4..+4, 116..124] -> compress dU by 1/FocusUvUScale so 3D/UV stretch == FocusUvUScale!
				const bool bInStretchedPatch = (ix >= 6 && ix < 10 && iz >= 6 && iz < 10);
				const float BaseU0 = static_cast<float>(ix) / NX;
				const float StepU = (1.0f / NX) / (bInStretchedPatch ? FMath::Max(FocusUvUScale, 0.05f) : 1.0f);
				const float U0 = BaseU0;
				const float U1 = BaseU0 + StepU;

				const int32 A = iz * (NX + 1) + ix;
				const int32 B = iz * (NX + 1) + (ix + 1);
				const int32 C = (iz + 1) * (NX + 1) + (ix + 1);
				const int32 D = (iz + 1) * (NX + 1) + ix;
				auto Mk = [&](int32 Idx, float U, float V)
				{
					const FVertexInstanceID I = MD->CreateVertexInstance(Grid[Idx]);
					IUV.Set(I, 0, FVector2f(U, V));
					return I;
				};
				// UE5 left-handed front-facing (+Y) winding: (A, B, C) and (A, C, D)
				MD->CreateTriangle(PG, { Mk(A, U0, V0), Mk(B, U1, V0), Mk(C, U1, V1) });
				MD->CreateTriangle(PG, { Mk(A, U0, V0), Mk(C, U1, V1), Mk(D, U0, V1) });
			}
		}

		SM->CommitMeshDescription(0);
		SM->Build(true);
		FAssetCompilingManager::Get().FinishAllCompilation();
		return SM;
	}
} // namespace ADOWave2TestInternal

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOWave2ExistingLensUpgradesTest,
	"AgentDataOptics.Wave2.ExistingLensUpgrades",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOWave2ExistingLensUpgradesTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	if (!TestNotNull(TEXT("AgentDataOpticsSubsystem available"), Sub))
	{
		return false;
	}

	const FString TempDir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("ADO_Wave2Tests"));
	IFileManager::Get().MakeDirectory(*TempDir, /*Tree=*/true);
	ON_SCOPE_EXIT
	{
		if (IFileManager::Get().DirectoryExists(*TempDir))
		{
			IFileManager::Get().DeleteDirectory(*TempDir, false, true);
		}
	};

	const bool bHasHardwareRhi = (!GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender());

	// Realistic non-toy skin/cloth materials with analytically known Roughness values (0.25 vs 0.80)
	TStrongObjectPtr<UMaterial> GlossMat = ADOWave2TestInternal::BuildConstantRoughnessMaterial(
		TEXT("ADO_W2_GlossMat025"), FLinearColor(0.38f, 0.24f, 0.19f, 1.0f), 0.25f, /*bTwoSided=*/false, /*bEnableSkeletalMeshUsage=*/true);
	TStrongObjectPtr<UMaterial> MatteMat = ADOWave2TestInternal::BuildConstantRoughnessMaterial(
		TEXT("ADO_W2_MatteMat080"), FLinearColor(0.36f, 0.28f, 0.24f, 1.0f), 0.80f, /*bTwoSided=*/false, /*bEnableSkeletalMeshUsage=*/true);
	TStrongObjectPtr<UMaterial> TwoSidedClothMat = ADOWave2TestInternal::BuildConstantRoughnessMaterial(
		TEXT("ADO_W2_TwoSidedClothMat"), FLinearColor(0.22f, 0.31f, 0.44f, 1.0f), 0.65f, /*bTwoSided=*/true, /*bEnableSkeletalMeshUsage=*/true);
	TStrongObjectPtr<UMaterial> MissingSkelUsageMat = ADOWave2TestInternal::BuildConstantRoughnessMaterial(
		TEXT("ADO_W2_MissingSkelUsageMat"), FLinearColor(0.42f, 0.35f, 0.28f, 1.0f), 0.55f, /*bTwoSided=*/false, /*bEnableSkeletalMeshUsage=*/false);

	TStrongObjectPtr<USkeleton> BaseSkel = ADOWave2TestInternal::BuildHumanoidTestSkeleton(TEXT("ADO_W2_BaseSkel"), 0.0f);
	const UE::AnimationCore::FBoneWeights SpineW = UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(2, 1.0f) });
	const UE::AnimationCore::FBoneWeights PelvisW = UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(1, 1.0f) });

	// =========================================================================
	// Item #7: ADO_PerfOptics — Hidden Simulating Cloth Leak, Ablation, TopActorCosts,
	//          MaxSingleDispatchMs JSON Skew & JSON Round-Trip
	// =========================================================================
	{
		// 7a: ParseProfileGpuJsonTree preserves MaxSingleDispatchMs & WorstInstanceEventLabel across multi-dispatch UE 5.9 ProfileGPU flat DFS JSON
		TArray<ADO_NS::FPerfGpuPassEntry> ParsedPasses;
		float TotalGpuMs = 0.0f;
		const FString SameNameDispatchJson = TEXT(
			"["
			"{\"EventName\":\"Scene\",\"FullPath\":\"Scene\",\"Queue\":\"Graphics\",\"Depth\":0,\"GPUDurationMs\":24.0},"
			"{\"EventName\":\"MuscleComputeDispatch\",\"FullPath\":\"Scene/MuscleComputeDispatch\",\"Queue\":\"Graphics\",\"Depth\":1,\"GPUDurationMs\":2.5},"
			"{\"EventName\":\"MuscleComputeDispatch\",\"FullPath\":\"Scene/MuscleComputeDispatch\",\"Queue\":\"Graphics\",\"Depth\":1,\"GPUDurationMs\":16.5}"
			"]");
		TestTrue(TEXT("Case 7a: ParseProfileGpuJsonTree parses multi-dispatch GPU JSON"),
			ADO_NS::ParseProfileGpuJsonTree(SameNameDispatchJson, TotalGpuMs, ParsedPasses));
		const ADO_NS::FPerfGpuPassEntry* MusclePass = ParsedPasses.FindByPredicate([](const ADO_NS::FPerfGpuPassEntry& E)
		{
			return E.EventName == TEXT("MuscleComputeDispatch");
		});
		if (TestNotNull(TEXT("Case 7a: MuscleComputeDispatch aggregated entry present"), MusclePass))
		{
			TestEqual(TEXT("Case 7a: DispatchCount == 2"), MusclePass->DispatchCount, 2);
			TestTrue(FString::Printf(TEXT("Case 7a: MaxSingleDispatchMs tracks worst 16.5ms instance (actual %.2f)"), MusclePass->MaxSingleDispatchMs),
				FMath::IsNearlyEqual(MusclePass->MaxSingleDispatchMs, 16.5f, 0.05f));
		}

		// 7b: Live world hidden unsuspended cloth leak vs culled OnlyTickPoseWhenRendered negative control
		FPreviewScene::ConstructionValues CV;
		CV.SetTransactional(false);
		CV.SetCreatePhysicsScene(true);
		FPreviewScene PerfScene(CV);
		if (UWorld* PerfWorld = PerfScene.GetWorld())
		{
			TStrongObjectPtr<USkeletalMesh> ClothDress = ADOWave2TestInternal::BuildParameterizedCylinderSkelMesh(
				TEXT("ADO_W2_PerfHiddenCloth"), BaseSkel.Get(), MatteMat.Get(), 80.0f, 134.0f, 8, 16,
				[](int32, int32, float ZF, float Ang) { return FVector3f(14.0f * FMath::Cos(Ang), 12.0f * FMath::Sin(Ang), FMath::Lerp(80.0f, 134.0f, ZF)); },
				[&](int32, int32, const FVector3f& P) { return (P.Z >= 105.0f) ? SpineW : PelvisW; });
			UClothingAssetCommon* ClothAsset = NewObject<UClothingAssetCommon>(ClothDress.Get(), TEXT("PerfClothAsset"), RF_Transient);
			ClothAsset->UsedBoneNames = { TEXT("spine_03"), TEXT("pelvis") };
			ClothAsset->UsedBoneIndices = { 2, 1 };
			FClothLODDataCommon& CLod = ClothAsset->LodData.AddDefaulted_GetRef();
			CLod.PhysicalMeshData.Vertices = { FVector3f(-8, 12, 130), FVector3f(8, 12, 130), FVector3f(0, 12, 85) };
			CLod.PhysicalMeshData.Normals = { FVector3f(0, 1, 0), FVector3f(0, 1, 0), FVector3f(0, 1, 0) };
			CLod.PhysicalMeshData.Indices = { 0, 1, 2 };
			CLod.PhysicalMeshData.BoneData.SetNum(3);
			for (FClothVertBoneData& BD : CLod.PhysicalMeshData.BoneData) { BD.NumInfluences = 1; BD.BoneIndices[0] = 0; BD.BoneWeights[0] = 1.0f; }
			CLod.PhysicalMeshData.AddWeightMap(EWeightMapTargetCommon::MaxDistance).Values = { 0.0f, 0.0f, 25.0f };
			ClothDress->AddClothingAsset(ClothAsset);

			AActor* VisAct = PerfWorld->SpawnActor<AActor>();
			USkeletalMeshComponent* VisComp = NewObject<USkeletalMeshComponent>(VisAct, TEXT("VisibleHeroComp"));
			VisComp->SetSkeletalMesh(ClothDress.Get());
			VisComp->bDisableClothSimulation = true;
			VisAct->SetRootComponent(VisComp);
			VisComp->RegisterComponent();

			AActor* HiddenAct = PerfWorld->SpawnActor<AActor>();
			USkeletalMeshComponent* HiddenClothComp = NewObject<USkeletalMeshComponent>(HiddenAct, TEXT("HiddenDressLeakComp"));
			HiddenClothComp->SetSkeletalMesh(ClothDress.Get());
			HiddenClothComp->SetVisibility(false);
			HiddenClothComp->SetHiddenInGame(true);
			HiddenClothComp->bDisableClothSimulation = false;
			HiddenClothComp->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
			HiddenAct->SetRootComponent(HiddenClothComp);
			HiddenClothComp->RegisterComponent();

			const FString JsonLeakPath = FPaths::Combine(TempDir, TEXT("perf_leak.json"));
			const FADOPerfOpticsReport LeakPerf = Sub->RunFramePerformanceDataOptics(
				1, 3, 200.0f, /*bRunSubsystemAblation=*/true, TEXT(""), JsonLeakPath, 128,
				99.0f, 1.0f, 1.0f, true, FVector(0.0, 220.0, 110.0), FRotator(0.0, -90.0, 0.0), 60.0f, 0, 0, PerfWorld);
			TestEqual(FString::Printf(TEXT("Case 7b: HiddenSimulatingClothCount == 1 (%s)"), *LeakPerf.SummaryLog),
				LeakPerf.HiddenSimulatingClothCount, 1);
			TestTrue(TEXT("Case 7b: Emits PERF_HIDDEN_COMPONENT_SIMULATION_LEAK"),
				LeakPerf.FailureCodes.Contains(TEXT("PERF_HIDDEN_COMPONENT_SIMULATION_LEAK")));
			TestTrue(TEXT("Case 7b: ActiveTickingComponentCount >= 1 and TopTickingActorSummary populated"),
				LeakPerf.ActiveTickingComponentCount >= 1 && !LeakPerf.TopTickingActorSummary.IsEmpty());
			const bool bHasHiddenAblationBucket = LeakPerf.AblationResults.ContainsByPredicate([](const FADOPerfSubsystemAblationEntry& E)
			{
				return E.BucketName == TEXT("HiddenSimulatingComponents");
			});
			TestTrue(TEXT("Case 7b: AblationResults includes HiddenSimulatingComponents bucket"), bHasHiddenAblationBucket);
			TestTrue(TEXT("Case 7b: TopActorCosts populated by per-actor ablation"), LeakPerf.TopActorCosts.Num() >= 1);

			// Negative control: switching hidden component to OnlyTickPoseWhenRendered stops hidden simulation leak!
			HiddenClothComp->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;
			const FString JsonCleanPath = FPaths::Combine(TempDir, TEXT("perf_clean.json"));
			const FADOPerfOpticsReport CleanPerf = Sub->RunFramePerformanceDataOptics(
				1, 3, 200.0f, /*bRunSubsystemAblation=*/false, TEXT(""), JsonCleanPath, 128,
				99.0f, 1.0f, 1.0f, true, FVector(0.0, 220.0, 110.0), FRotator(0.0, -90.0, 0.0), 60.0f, 0, 0, PerfWorld);
			TestEqual(TEXT("Case 7b negative control: OnlyTickPoseWhenRendered clears HiddenSimulatingClothCount"),
				CleanPerf.HiddenSimulatingClothCount, 0);
			TestFalse(TEXT("Case 7b negative control: Does not emit PERF_HIDDEN_COMPONENT_SIMULATION_LEAK"),
				CleanPerf.FailureCodes.Contains(TEXT("PERF_HIDDEN_COMPONENT_SIMULATION_LEAK")));

			const FADOPerfOpticsDiffReport PerfDiff = Sub->CompareFramePerformanceOptics(JsonLeakPath, JsonCleanPath, 10.0f);
			TestTrue(TEXT("Case 7b: JSON round-trip diff succeeds"), PerfDiff.bValid);
		}
	}

	// =========================================================================
	// Item #8: ADO_Groom — Cross-Mesh GetSourceSkeletalMesh RefPose Shift &
	//          Uncooked Strands MaxLOD Mismatch
	// =========================================================================
	if (ADO_NS::IsGroomBackendAvailable())
	{
		UClass* GroomCompClass = FindObject<UClass>(nullptr, TEXT("/Script/HairStrandsCore.GroomComponent"));
		UClass* GroomAssetClass = FindObject<UClass>(nullptr, TEXT("/Script/HairStrandsCore.GroomAsset"));
		UClass* GroomBindingClass = FindObject<UClass>(nullptr, TEXT("/Script/HairStrandsCore.GroomBindingAsset"));
		if (GroomCompClass && GroomAssetClass && GroomBindingClass)
		{
			TStrongObjectPtr<USkeleton> ShiftedSourceSkel = ADOWave2TestInternal::BuildHumanoidTestSkeleton(TEXT("ADO_W2_ShiftedHeadSkel"), /*HeadShiftYCm=*/4.6f);
			TStrongObjectPtr<USkeletalMesh> SourceHeadMesh = ADOWave2TestInternal::BuildParameterizedCylinderSkelMesh(
				TEXT("ADO_W2_SourceHead"), ShiftedSourceSkel.Get(), MatteMat.Get(), 135.0f, 156.0f, 6, 16,
				[](int32, int32, float ZF, float Ang) { return FVector3f(9.0f * FMath::Cos(Ang), 9.0f * FMath::Sin(Ang) + 4.6f, FMath::Lerp(135.0f, 156.0f, ZF)); },
				[&](int32, int32, const FVector3f&) { return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(4, 1.0f) }); });
			TStrongObjectPtr<USkeletalMesh> TargetHeadMesh = ADOWave2TestInternal::BuildParameterizedCylinderSkelMesh(
				TEXT("ADO_W2_TargetHead"), BaseSkel.Get(), MatteMat.Get(), 135.0f, 156.0f, 6, 16,
				[](int32, int32, float ZF, float Ang) { return FVector3f(9.0f * FMath::Cos(Ang), 9.0f * FMath::Sin(Ang), FMath::Lerp(135.0f, 156.0f, ZF)); },
				[&](int32, int32, const FVector3f&) { return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(4, 1.0f) }); });

			TStrongObjectPtr<UObject> GroomObj(NewObject<UObject>(
				GetTransientPackage(), GroomAssetClass,
				MakeUniqueObjectName(GetTransientPackage(), GroomAssetClass, TEXT("ADO_W2_CrossMeshGroom")),
				RF_Transient));
			if (FBoolProperty* GlobProp = FindFProperty<FBoolProperty>(GroomAssetClass, TEXT("EnableGlobalInterpolation")))
			{
				GlobProp->SetPropertyValue_InContainer(GroomObj.Get(), false);
			}
			// Configure 1 HairGroupsLOD group with 2 visible Strands LODs while HairGroupsData cooked clusters remain empty (MaxLOD=0)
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
				FScriptArrayHelper GroupHelper(LodGroupsProp, LodGroupsProp->ContainerPtrToValuePtr<void>(GroomObj.Get()));
				const int32 GIdx = GroupHelper.AddValue();
				if (LodsArrProp)
				{
					FScriptArrayHelper LodsHelper(LodsArrProp, LodsArrProp->ContainerPtrToValuePtr<void>(GroupHelper.GetRawPtr(GIdx)));
					const int32 L0 = LodsHelper.AddValue();
					const int32 L1 = LodsHelper.AddValue();
					if (VisProp)
					{
						VisProp->SetPropertyValue_InContainer(LodsHelper.GetRawPtr(L0), true);
						VisProp->SetPropertyValue_InContainer(LodsHelper.GetRawPtr(L1), true);
					}
				}
			}

			TStrongObjectPtr<UObject> BindObj(NewObject<UObject>(
				GetTransientPackage(), GroomBindingClass,
				MakeUniqueObjectName(GetTransientPackage(), GroomBindingClass, TEXT("ADO_W2_CrossMeshBind")),
				RF_Transient));
			if (const FObjectPropertyBase* GroomP = CastField<FObjectPropertyBase>(GroomBindingClass->FindPropertyByName(TEXT("Groom"))))
			{
				GroomP->SetObjectPropertyValue_InContainer(BindObj.Get(), GroomObj.Get());
			}
			if (const FObjectPropertyBase* SrcP = CastField<FObjectPropertyBase>(GroomBindingClass->FindPropertyByName(TEXT("SourceSkeletalMesh"))))
			{
				SrcP->SetObjectPropertyValue_InContainer(BindObj.Get(), SourceHeadMesh.Get());
			}
			if (const FObjectPropertyBase* TgtP = CastField<FObjectPropertyBase>(GroomBindingClass->FindPropertyByName(TEXT("TargetSkeletalMesh"))))
			{
				TgtP->SetObjectPropertyValue_InContainer(BindObj.Get(), TargetHeadMesh.Get());
			}

			FPreviewScene::ConstructionValues CV;
			CV.SetTransactional(false);
			CV.SetCreatePhysicsScene(false);
			FPreviewScene GroomScene(CV);
			if (UWorld* GW = GroomScene.GetWorld())
			{
				AActor* Host = GW->SpawnActor<AActor>();
				USkeletalMeshComponent* HeadComp = NewObject<USkeletalMeshComponent>(Host, TEXT("FaceComp"));
				HeadComp->SetSkeletalMesh(TargetHeadMesh.Get());
				Host->SetRootComponent(HeadComp);
				HeadComp->RegisterComponent();

				UPrimitiveComponent* GroomComp = NewObject<UPrimitiveComponent>(Host, GroomCompClass, TEXT("CrossMeshGroomComp"));
				if (const FObjectPropertyBase* CompGroomP = CastField<FObjectPropertyBase>(GroomCompClass->FindPropertyByName(TEXT("GroomAsset"))))
				{
					CompGroomP->SetObjectPropertyValue_InContainer(GroomComp, GroomObj.Get());
				}
				if (const FObjectPropertyBase* CompBindP = CastField<FObjectPropertyBase>(GroomCompClass->FindPropertyByName(TEXT("BindingAsset"))))
				{
					CompBindP->SetObjectPropertyValue_InContainer(GroomComp, BindObj.Get());
				}
				GroomComp->SetupAttachment(HeadComp);
				Host->AddInstanceComponent(GroomComp);

				const FADOGroomValidationReport GRep = Sub->InspectGroomDataOptics(GroomComp, nullptr, 128, TEXT(""));
				TestFalse(FString::Printf(TEXT("Case 8: Cross-mesh 46mm RefPose head shift fails (%s)"), *GRep.SummaryLog), GRep.bPassed);
				TestTrue(FString::Printf(TEXT("Case 8: CrossMeshBindingRefPoseOffsetMm ~= 46 mm (actual %.2f mm)"), GRep.CrossMeshBindingRefPoseOffsetMm),
					GRep.CrossMeshBindingRefPoseOffsetMm >= 44.0f && GRep.CrossMeshBindingRefPoseOffsetMm <= 48.0f);
				TestTrue(TEXT("Case 8: Emits GROOM_CROSS_MESH_BINDING_REFPOSE_OFFSET"),
					GRep.FailureCodes.Contains(TEXT("GROOM_CROSS_MESH_BINDING_REFPOSE_OFFSET")));
			}
		}
	}

	// =========================================================================
	// Item #9: ADO_GarmentFit (13-Point Sub-Triangle Chord Poke & Flat Phantom Cup)
	//          & ADO_MultiComponent (Bare Hand vs 3D Limb Hook & TwoSided Slit)
	// =========================================================================
	{
		FPreviewScene::ConstructionValues CV;
		CV.SetTransactional(false);
		CV.SetCreatePhysicsScene(false);
		FPreviewScene FitScene(CV);
		if (UWorld* FitWorld = FitScene.GetWorld())
		{
			// 9a: 13-point Lipschitz-culled sub-triangle chord poke:
			//     32-seg smooth body cylinder R = 12.0 cm vs 6-seg hexagonal garment prism R_vertex = 12.6 cm:
			//     Every garment vertex sits +6.0 mm OUTSIDE body (TotalPokeThroughVertexCount == 0!),
			//     while chord midpoints sit at 12.6 * cos(30 deg) = 10.91 cm (-10.9 mm INSIDE body!).
			TStrongObjectPtr<USkeletalMesh> SmoothBody = ADOWave2TestInternal::BuildParameterizedCylinderSkelMesh(
				TEXT("ADO_W2_SmoothBody12"), BaseSkel.Get(), MatteMat.Get(), 80.0f, 136.0f, 14, 32,
				[](int32, int32, float ZF, float Ang) { return FVector3f(12.0f * FMath::Cos(Ang), 12.0f * FMath::Sin(Ang), FMath::Lerp(80.0f, 136.0f, ZF)); },
				[&](int32, int32, const FVector3f& P) { return (P.Z >= 105.0f) ? SpineW : PelvisW; });
			TStrongObjectPtr<USkeletalMesh> HexChordGarment = ADOWave2TestInternal::BuildParameterizedCylinderSkelMesh(
				TEXT("ADO_W2_HexChordTunic"), BaseSkel.Get(), TwoSidedClothMat.Get(), 82.0f, 134.0f, 10, 6,
				[](int32, int32, float ZF, float Ang) { return FVector3f(12.6f * FMath::Cos(Ang), 12.6f * FMath::Sin(Ang), FMath::Lerp(82.0f, 134.0f, ZF)); },
				[&](int32, int32, const FVector3f& P) { return (P.Z >= 105.0f) ? SpineW : PelvisW; });

			AActor* ChordActor = FitWorld->SpawnActor<AActor>();
			USkeletalMeshComponent* ChordBodyComp = NewObject<USkeletalMeshComponent>(ChordActor, TEXT("BodyComp"));
			ChordBodyComp->SetSkeletalMesh(SmoothBody.Get());
			ChordActor->SetRootComponent(ChordBodyComp);
			ChordBodyComp->RegisterComponent();

			USkeletalMeshComponent* ChordGarmComp = NewObject<USkeletalMeshComponent>(ChordActor, TEXT("GarmentTunicComp"));
			ChordGarmComp->SetSkeletalMesh(HexChordGarment.Get());
			ChordGarmComp->SetupAttachment(ChordBodyComp);
			ChordGarmComp->RegisterComponent();

			const FADOGarmentFitReport ChordRep = Sub->RunGarmentFitDataOptics(
				ChordBodyComp, ChordGarmComp, TEXT(""), 128, 30.0f, 30.0f, 30.0f, 30.0f, -1.0f, TEXT("custom"));
			TestEqual(FString::Printf(TEXT("Case 9a: All 6-gon corners clear body (TotalPokeThroughVertexCount == 0; %s)"), *ChordRep.SummaryLog),
				ChordRep.TotalPokeThroughVertexCount, 0);
			TestTrue(TEXT("Case 9a: 13-point sub-triangle chord sampling catches interior slice (SubTriangleChordPokeCount > 0)"),
				ChordRep.SubTriangleChordPokeCount > 0);
			TestTrue(FString::Printf(TEXT("Case 9a: WorstChordPokeMm <= -5.0 mm (actual %.2f mm)"), ChordRep.WorstChordPokeMm),
				ChordRep.WorstChordPokeMm <= -5.0f);
			TestEqual(TEXT("Case 9a: FailureCode == GARMENT_TRIANGLE_CHORD_POKE_THROUGH"),
				ChordRep.FailureCode, FString(TEXT("GARMENT_TRIANGLE_CHORD_POKE_THROUGH")));

			// 9b: Flat-chest body + rigid dual C-cup phantom tent-poles on garment -> GARMENT_FLAT_MORPH_PHANTOM_CUP_TENTPOLE
			TStrongObjectPtr<USkeletalMesh> FlatBody = ADOWave2TestInternal::BuildParameterizedCylinderSkelMesh(
				TEXT("ADO_W2_FlatChestBody"), BaseSkel.Get(), MatteMat.Get(), 80.0f, 136.0f, 16, 32,
				[](int32, int32, float ZF, float Ang)
				{
					// Flat anterior chest wall at Y = min(12*sin, 9.5) so lateral vs sternum prominence == 0 mm!
					const float X = 13.0f * FMath::Cos(Ang);
					const float RawY = 10.5f * FMath::Sin(Ang);
					const float Y = (RawY > 9.0f) ? 9.0f : RawY;
					return FVector3f(X, Y, FMath::Lerp(80.0f, 136.0f, ZF));
				},
				[&](int32, int32, const FVector3f& P) { return (P.Z >= 105.0f) ? SpineW : PelvisW; });
			TStrongObjectPtr<USkeletalMesh> PhantomCupGarment = ADOWave2TestInternal::BuildParameterizedCylinderSkelMesh(
				TEXT("ADO_W2_PhantomCupTop"), BaseSkel.Get(), TwoSidedClothMat.Get(), 82.0f, 134.0f, 16, 32,
				[](int32, int32, float ZF, float Ang)
				{
					const float Z = FMath::Lerp(82.0f, 134.0f, ZF);
					const float X = 13.5f * FMath::Cos(Ang);
					const float RawY = 11.0f * FMath::Sin(Ang);
					float Y = (RawY > 9.5f) ? 9.5f : RawY;
					// Inject dual rigid +3.2 cm (32 mm) breast tent-poles at X = +-5.5 cm, Z = 118 cm!
					if (RawY > 0.0f)
					{
						const float CupL = FMath::Exp(-(FMath::Square(X - 5.5f) + FMath::Square(Z - 118.0f)) / 18.0f);
						const float CupR = FMath::Exp(-(FMath::Square(X + 5.5f) + FMath::Square(Z - 118.0f)) / 18.0f);
						Y += 3.2f * FMath::Max(CupL, CupR);
					}
					return FVector3f(X, Y, Z);
				},
				[&](int32, int32, const FVector3f& P) { return (P.Z >= 105.0f) ? SpineW : PelvisW; });

			AActor* PhantomAct = FitWorld->SpawnActor<AActor>();
			USkeletalMeshComponent* FlatBodyComp = NewObject<USkeletalMeshComponent>(PhantomAct, TEXT("FlatBodyComp"));
			FlatBodyComp->SetSkeletalMesh(FlatBody.Get());
			PhantomAct->SetRootComponent(FlatBodyComp);
			FlatBodyComp->RegisterComponent();

			USkeletalMeshComponent* PhantomGarmComp = NewObject<USkeletalMeshComponent>(PhantomAct, TEXT("PhantomTopComp"));
			PhantomGarmComp->SetSkeletalMesh(PhantomCupGarment.Get());
			PhantomGarmComp->SetupAttachment(FlatBodyComp);
			PhantomGarmComp->RegisterComponent();

			const FADOGarmentFitReport PhantomRep = Sub->RunGarmentFitDataOptics(
				FlatBodyComp, PhantomGarmComp, TEXT(""), 128, 35.0f, 35.0f, 35.0f, 45.0f, -1.0f, TEXT("custom"));
			TestTrue(FString::Printf(TEXT("Case 9b: Detects Flat-morph phantom C-cup tent-pole (%s)"), *PhantomRep.SummaryLog),
				PhantomRep.bDetectedFlatMorphPhantomCup);

			// 9c: Bare hand cleanly in front of skirt (0 pokes, IntentionalForegroundLimbPixels > 0) vs 3D limb hook intersection!
			TStrongObjectPtr<USkeletalMesh> CleanHandBody = ADOWave2TestInternal::BuildParameterizedCylinderSkelMesh(
				TEXT("ADO_W2_CleanHandBody"), BaseSkel.Get(), MatteMat.Get(), 74.0f, 134.0f, 12, 24,
				[](int32, int32, float ZF, float Ang) { return FVector3f(11.0f * FMath::Cos(Ang), 11.0f * FMath::Sin(Ang), FMath::Lerp(74.0f, 134.0f, ZF)); },
				[&](int32, int32, const FVector3f& P) { return (P.Z >= 105.0f) ? SpineW : PelvisW; },
				/*bOmitFrontMidSlit=*/false, /*bAppendForearmBox=*/true, /*ForearmBoxCenterY=*/17.5f); // Skirt is at R=14.5 -> hand box Y=[16..19] clears skirt with 0 intersections!
			TStrongObjectPtr<USkeletalMesh> HookHandBody = ADOWave2TestInternal::BuildParameterizedCylinderSkelMesh(
				TEXT("ADO_W2_HookHandBody"), BaseSkel.Get(), MatteMat.Get(), 74.0f, 134.0f, 12, 24,
				[](int32, int32, float ZF, float Ang) { return FVector3f(11.0f * FMath::Cos(Ang), 11.0f * FMath::Sin(Ang), FMath::Lerp(74.0f, 134.0f, ZF)); },
				[&](int32, int32, const FVector3f& P) { return (P.Z >= 105.0f) ? SpineW : PelvisW; },
				/*bOmitFrontMidSlit=*/false, /*bAppendForearmBox=*/true, /*ForearmBoxCenterY=*/14.5f); // Hand box Y=[13..16] slices straight through R=14.5 skirt wall!
			TStrongObjectPtr<USkeletalMesh> OuterSkirt = ADOWave2TestInternal::BuildParameterizedCylinderSkelMesh(
				TEXT("ADO_W2_OuterSkirt145"), BaseSkel.Get(), TwoSidedClothMat.Get(), 72.0f, 108.0f, 10, 28,
				[](int32, int32, float ZF, float Ang) { return FVector3f(14.5f * FMath::Cos(Ang), 14.5f * FMath::Sin(Ang), FMath::Lerp(72.0f, 108.0f, ZF)); },
				[&](int32, int32, const FVector3f&) { return PelvisW; });

			AActor* HandCleanAct = FitWorld->SpawnActor<AActor>();
			USkeletalMeshComponent* HandCleanBodyComp = NewObject<USkeletalMeshComponent>(HandCleanAct, TEXT("BodySkinComp"));
			HandCleanBodyComp->SetSkeletalMesh(CleanHandBody.Get());
			HandCleanAct->SetRootComponent(HandCleanBodyComp);
			HandCleanBodyComp->RegisterComponent();
			USkeletalMeshComponent* HandCleanSkirtComp = NewObject<USkeletalMeshComponent>(HandCleanAct, TEXT("OuterSkirtGarmentComp"));
			HandCleanSkirtComp->SetSkeletalMesh(OuterSkirt.Get());
			HandCleanSkirtComp->SetupAttachment(HandCleanBodyComp);
			HandCleanSkirtComp->RegisterComponent();

			const FADOActorMultiComponentReport HandCleanRep = Sub->RunActorMultiComponentDataOptics(
				HandCleanAct, 192, /*bIncludeFourCanonicalViews=*/false, TEXT(""), 25.0f, 50.0f);
			TestEqual(FString::Printf(TEXT("Case 9c: Clean bare hand in front of skirt has 0 3D hooks (%s)"), *HandCleanRep.SummaryLog),
				HandCleanRep.ExtremityHookIntersectionCount, 0);
			TestTrue(FString::Printf(TEXT("Case 9c: Clean bare hand in front of skirt records IntentionalForegroundLimbPixels > 0 (actual %d)"),
				HandCleanRep.IntentionalForegroundLimbPixels), HandCleanRep.IntentionalForegroundLimbPixels > 0);
			TestEqual(TEXT("Case 9c: Clean bare hand in front of skirt causes 0 false TotalPokeThroughPixels"),
				HandCleanRep.TotalPokeThroughPixels, 0);

			AActor* HandHookAct = FitWorld->SpawnActor<AActor>();
			USkeletalMeshComponent* HandHookBodyComp = NewObject<USkeletalMeshComponent>(HandHookAct, TEXT("BodySkinComp"));
			HandHookBodyComp->SetSkeletalMesh(HookHandBody.Get());
			HandHookAct->SetRootComponent(HandHookBodyComp);
			HandHookBodyComp->RegisterComponent();
			USkeletalMeshComponent* HandHookSkirtComp = NewObject<USkeletalMeshComponent>(HandHookAct, TEXT("OuterSkirtGarmentComp"));
			HandHookSkirtComp->SetSkeletalMesh(OuterSkirt.Get());
			HandHookSkirtComp->SetupAttachment(HandHookBodyComp);
			HandHookSkirtComp->RegisterComponent();

			const FADOActorMultiComponentReport HandHookRep = Sub->RunActorMultiComponentDataOptics(
				HandHookAct, 192, /*bIncludeFourCanonicalViews=*/false, TEXT(""), 25.0f, 50.0f);
			TestTrue(FString::Printf(TEXT("Case 9c: Intersecting forearm trips ExtremityHookIntersectionCount > 0 (%s)"), *HandHookRep.SummaryLog),
				HandHookRep.ExtremityHookIntersectionCount > 0);
			TestTrue(TEXT("Case 9c: Emits GARMENT_EXTREMITY_HOOK_OR_INTERSECTION"),
				HandHookRep.FailureCodes.Contains(TEXT("GARMENT_EXTREMITY_HOOK_OR_INTERSECTION")));

			// 9d: TwoSided outer skirt with front-wall slit exposing inner back-face (with no body behind lower skirt)
			TStrongObjectPtr<USkeletalMesh> UpperTorsoOnly = ADOWave2TestInternal::BuildParameterizedCylinderSkelMesh(
				TEXT("ADO_W2_UpperTorsoOnly"), BaseSkel.Get(), MatteMat.Get(), 106.0f, 134.0f, 6, 20,
				[](int32, int32, float ZF, float Ang) { return FVector3f(10.5f * FMath::Cos(Ang), 10.5f * FMath::Sin(Ang), FMath::Lerp(106.0f, 134.0f, ZF)); },
				[&](int32, int32, const FVector3f&) { return SpineW; });
			TStrongObjectPtr<USkeletalMesh> SlitSkirt = ADOWave2TestInternal::BuildParameterizedCylinderSkelMesh(
				TEXT("ADO_W2_TwoSidedSlitSkirt"), BaseSkel.Get(), TwoSidedClothMat.Get(), 72.0f, 110.0f, 12, 64,
				[](int32, int32, float ZF, float Ang) { return FVector3f(15.0f * FMath::Cos(Ang), 15.0f * FMath::Sin(Ang), FMath::Lerp(72.0f, 110.0f, ZF)); },
				[&](int32, int32, const FVector3f&) { return PelvisW; },
				/*bOmitFrontMidSlit=*/true);

			AActor* SlitAct = FitWorld->SpawnActor<AActor>();
			USkeletalMeshComponent* SlitBodyComp = NewObject<USkeletalMeshComponent>(SlitAct, TEXT("BodySkinComp"));
			SlitBodyComp->SetSkeletalMesh(UpperTorsoOnly.Get());
			SlitAct->SetRootComponent(SlitBodyComp);
			SlitBodyComp->RegisterComponent();
			USkeletalMeshComponent* SlitSkirtComp = NewObject<USkeletalMeshComponent>(SlitAct, TEXT("OuterDressGarmentComp"));
			SlitSkirtComp->SetSkeletalMesh(SlitSkirt.Get());
			SlitSkirtComp->SetupAttachment(SlitBodyComp);
			SlitSkirtComp->RegisterComponent();

			const FADOActorMultiComponentReport SlitRep = Sub->RunActorMultiComponentDataOptics(
				SlitAct, 256, /*bIncludeFourCanonicalViews=*/false, TEXT(""), 25.0f, 50.0f);
			TestTrue(FString::Printf(TEXT("Case 9d: TwoSided front slit exposing inner back-face detected (ThroughHoleBackfaceSlitPixels=%d; %s)"),
				SlitRep.ThroughHoleBackfaceSlitPixels, *SlitRep.SummaryLog),
				SlitRep.ThroughHoleBackfaceSlitPixels > 0);
			TestTrue(TEXT("Case 9d: Emits GARMENT_THROUGH_HOLE_OR_INNER_BACKFACE_SLIT"),
				SlitRep.FailureCodes.Contains(TEXT("GARMENT_THROUGH_HOLE_OR_INNER_BACKFACE_SLIT")));
		}
	}

	// =========================================================================
	// Item #10: ADO_SkinCache & ADO_DeformationDiff — Analytical 2x2 UV0 Jacobian SVD,
	//           OptionalFocusBoneName, ROI Frame-Border Crop Guard, & Live-GPU Roughness Calibration
	// =========================================================================
	{
		FPreviewScene::ConstructionValues CV;
		CV.SetTransactional(false);
		CV.SetCreatePhysicsScene(false);
		FPreviewScene MeshScene(CV);
		if (UWorld* MeshWorld = MeshScene.GetWorld())
		{
			// 10a: Analytical 3.0x uniaxial UV0 stretch -> MaxUvAnisotropyRatio == 3.0 +- 0.15, MaxUvAreaStretchRatio == 3.0 +- 0.20
			TStrongObjectPtr<UStaticMesh> StretchGrid = ADOWave2TestInternal::BuildUvStretchGridStaticMesh(
				TEXT("ADO_W2_UvStretch3xGrid"), GlossMat.Get(), /*FocusUvUScale=*/3.0f, 1.0f, 0.0f);
			TStrongObjectPtr<UStaticMesh> BaseGrid = ADOWave2TestInternal::BuildUvStretchGridStaticMesh(
				TEXT("ADO_W2_Base1xGrid"), MatteMat.Get(), /*FocusUvUScale=*/1.0f, 1.0f, 0.0f);
			TStrongObjectPtr<UStaticMesh> Deformed2xGrid = ADOWave2TestInternal::BuildUvStretchGridStaticMesh(
				TEXT("ADO_W2_Deformed2xGrid"), GlossMat.Get(), /*FocusUvUScale=*/1.0f, /*DeformXScale=*/2.0f, /*DeformYOffsetCm=*/0.8f);

			AActor* GridAct = MeshWorld->SpawnActor<AActor>();
			UStaticMeshComponent* StretchComp = NewObject<UStaticMeshComponent>(GridAct, TEXT("StretchGridComp"));
			StretchComp->SetStaticMesh(StretchGrid.Get());
			StretchComp->SetMaterial(0, GlossMat.Get());
			GridAct->SetRootComponent(StretchComp);
			StretchComp->RegisterComponent();

			UStaticMeshComponent* BaseComp = NewObject<UStaticMeshComponent>(GridAct, TEXT("BaseMatteComp"));
			BaseComp->SetStaticMesh(BaseGrid.Get());
			BaseComp->SetMaterial(0, MatteMat.Get());
			BaseComp->SetupAttachment(StretchComp);
			BaseComp->RegisterComponent();

			UStaticMeshComponent* DefComp = NewObject<UStaticMeshComponent>(GridAct, TEXT("DefGlossComp"));
			DefComp->SetStaticMesh(Deformed2xGrid.Get());
			DefComp->SetMaterial(0, GlossMat.Get());
			DefComp->SetupAttachment(StretchComp);
			DefComp->RegisterComponent();

			const FADOMeshValidationStamp StretchStamp = Sub->RunMeshDataOptics(
				StretchComp, FVector(0.0, 10.0, 120.0), FVector(0.0, 1.0, 0.0), 14.0f, TEXT(""),
				FVector(0.0, 75.0, 120.0), FRotator(0.0, -90.0, 0.0), 32.0f, nullptr, 192);
			TestTrue(FString::Printf(TEXT("Case 10a: Analytical 3.0x uniaxial UV0 anisotropy in [2.85, 3.15] (actual %.3f)"),
				StretchStamp.MaxUvAnisotropyRatio),
				StretchStamp.MaxUvAnisotropyRatio >= 2.85f && StretchStamp.MaxUvAnisotropyRatio <= 3.15f);
			TestTrue(FString::Printf(TEXT("Case 10a: Analytical 3.0x normalized UV0 area stretch in [2.80, 3.20] (actual %.3f)"),
				StretchStamp.MaxUvAreaStretchRatio),
				StretchStamp.MaxUvAreaStretchRatio >= 2.80f && StretchStamp.MaxUvAreaStretchRatio <= 3.20f);
			TestFalse(TEXT("Case 10a: Centered grid is NOT cropped at frame border"), StretchStamp.bRoiCroppedAtFrameBorder);

			// 10b: Explicit tight camera aimed at right edge so mesh crosses outer 2-px frame border -> bRoiCroppedAtFrameBorder == true
			const FADOMeshValidationStamp CroppedStamp = Sub->RunMeshDataOptics(
				BaseComp, FVector(0.0, 10.0, 120.0), FVector(0.0, 1.0, 0.0), 14.0f, TEXT(""),
				FVector(0.0, 32.0, 120.0), FRotator(0.0, -90.0, 0.0), 22.0f, nullptr, 128);
			TestTrue(FString::Printf(TEXT("Case 10b: Tight close-up crossing frame edge sets bRoiCroppedAtFrameBorder (%s)"),
				*CroppedStamp.SummaryLog), CroppedStamp.bRoiCroppedAtFrameBorder);

			// 10c: Analytical 2.0x Base->Deformed relative triangle stretch & anisotropy + Live-GPU Roughness (0.25 vs 0.80) calibration!
			const FADOSurfaceDeformationDiffReport DefRep = Sub->CompareMeshSurfaceDeformationOptics(
				BaseComp, DefComp, FVector(0.0, 10.0, 120.0), 0.0f, 1.0f, 1.0f, 192, TEXT(""));
			TestTrue(FString::Printf(TEXT("Case 10c: Analytical 2.0x relative area stretch in [1.90, 2.15] (actual %.3f)"),
				DefRep.P95RelativeUvAreaStretchRatio),
				DefRep.P95RelativeUvAreaStretchRatio >= 1.90f && DefRep.P95RelativeUvAreaStretchRatio <= 2.15f);
			TestTrue(FString::Printf(TEXT("Case 10c: Analytical 2.0x relative anisotropy in [1.90, 2.15] (actual %.3f)"),
				DefRep.MaxRelativeUvAnisotropyRatio),
				DefRep.MaxRelativeUvAnisotropyRatio >= 1.90f && DefRep.MaxRelativeUvAnisotropyRatio <= 2.15f);

			if (bHasHardwareRhi)
			{
				const FADOMeshValidationStamp MatteStamp = Sub->RunMeshDataOptics(
					BaseComp, FVector(0.0, 10.0, 120.0), FVector(0.0, 1.0, 0.0), 14.0f, TEXT(""),
					FVector(0.0, 75.0, 120.0), FRotator(0.0, -90.0, 0.0), 32.0f, nullptr, 192);
				TestTrue(FString::Printf(TEXT("Case 10c Live-GPU Calibration: GlossMat Roughness=0.25 reads in [0.20, 0.30] (actual %.3f)"),
					StretchStamp.GbufferRoughnessMean),
					StretchStamp.GbufferRoughnessMean >= 0.20f && StretchStamp.GbufferRoughnessMean <= 0.30f);
				TestTrue(FString::Printf(TEXT("Case 10c Live-GPU Calibration: MatteMat Roughness=0.80 reads in [0.75, 0.85] (actual %.3f)"),
					MatteStamp.GbufferRoughnessMean),
					MatteStamp.GbufferRoughnessMean >= 0.75f && MatteStamp.GbufferRoughnessMean <= 0.85f);
				TestTrue(FString::Printf(TEXT("Case 10c Live-GPU Calibration: RoughnessStrainDelta ~= -0.55 in [-0.63, -0.47] (actual %.3f)"),
					DefRep.RoughnessStrainDelta),
					DefRep.RoughnessStrainDelta >= -0.63f && DefRep.RoughnessStrainDelta <= -0.47f);
			}

			// 10d: OptionalFocusBoneName anchors focus onto posed head bone even when WorldFocusPoint == ZeroVector
			TStrongObjectPtr<USkeletalMesh> HeadCyl = ADOWave2TestInternal::BuildParameterizedCylinderSkelMesh(
				TEXT("ADO_W2_BoneFocusMesh"), BaseSkel.Get(), MatteMat.Get(), 138.0f, 158.0f, 6, 16,
				[](int32, int32, float ZF, float Ang) { return FVector3f(8.0f * FMath::Cos(Ang), 8.0f * FMath::Sin(Ang), FMath::Lerp(138.0f, 158.0f, ZF)); },
				[&](int32, int32, const FVector3f&) { return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(4, 1.0f) }); });
			AActor* BoneAct = MeshWorld->SpawnActor<AActor>();
			UPoseableMeshComponent* PoseFocusComp = NewObject<UPoseableMeshComponent>(BoneAct, TEXT("PoseFocusComp"));
			PoseFocusComp->SetSkinnedAssetAndUpdate(HeadCyl.Get());
			BoneAct->SetRootComponent(PoseFocusComp);
			PoseFocusComp->RegisterComponent();
			PoseFocusComp->SetBoneLocationByName(TEXT("head"), FVector(35.0, 0.0, 150.0), EBoneSpaces::ComponentSpace);
			PoseFocusComp->RefreshBoneTransforms();

			const FADOMeshValidationStamp BoneFocusStamp = Sub->RunMeshDataOptics(
				PoseFocusComp, FVector::ZeroVector, FVector(0.0, 1.0, 0.0), 12.0f, TEXT(""),
				FVector::ZeroVector, FRotator::ZeroRotator, 28.0f, nullptr, 128, FName(TEXT("head")));
			TestTrue(FString::Printf(TEXT("Case 10d: OptionalFocusBoneName='head' tracks posed head at X=+35cm (FocusRegionVertexCount=%d)"),
				BoneFocusStamp.FocusRegionVertexCount), BoneFocusStamp.FocusRegionVertexCount > 16);
		}
	}

	// =========================================================================
	// Item #11: ADO_SilhouetteAndTrimOptics — Asymmetric Lateral Wing Spike &
	//           1D Rim Sawtooth/V-Notch Jaggedness vs Smooth Polygon Negative Control
	// =========================================================================
	{
		// 11a: Clean smooth 24-gon cylinder -> 0 wing outliers, 0 sawtooth notches
		TStrongObjectPtr<USkeletalMesh> CleanTunic = ADOWave2TestInternal::BuildParameterizedCylinderSkelMesh(
			TEXT("ADO_W2_CleanSmoothTunic"), BaseSkel.Get(), TwoSidedClothMat.Get(), 75.0f, 135.0f, 20, 24,
			[](int32, int32, float ZF, float Ang) { return FVector3f(14.0f * FMath::Cos(Ang), 12.0f * FMath::Sin(Ang), FMath::Lerp(75.0f, 135.0f, ZF)); },
			[&](int32, int32, const FVector3f& P) { return (P.Z >= 105.0f) ? SpineW : PelvisW; });
		const FADOSilhouetteAndTrimReport CleanSil = Sub->AuditSilhouetteAndTrimFidelity(CleanTunic.Get());
		TestFalse(FString::Printf(TEXT("Case 11a negative control: Smooth 24-gon cylinder has no wing spike or sawtooth (%s)"), *CleanSil.SummaryLog),
			CleanSil.FailureCodes.Contains(TEXT("SILHOUETTE_ASYMMETRIC_WING_OR_SPIKE")) ||
			CleanSil.FailureCodes.Contains(TEXT("TRIM_SAWTOOTH_OR_V_NOTCH_JAGGEDNESS")));

		// 11b: One-sided +3.6 cm (+36 mm) left lateral wing bulge + +-1.1 cm (+-11 mm) alternating sawtooth hem teeth
		TStrongObjectPtr<USkeletalMesh> WingSawTunic = ADOWave2TestInternal::BuildParameterizedCylinderSkelMesh(
			TEXT("ADO_W2_WingSawtoothTunic"), BaseSkel.Get(), TwoSidedClothMat.Get(), 75.0f, 135.0f, 24, 24,
			[](int32 RingIdx, int32 SegIdx, float ZF, float Ang)
			{
				float Z = FMath::Lerp(75.0f, 135.0f, ZF);
				float X = 14.0f * FMath::Cos(Ang);
				const float Y = 12.0f * FMath::Sin(Ang);
				// Localized left-only (+X) wing spike around ZFrac = 0.50 (Z = 105 cm)
				if (X > 8.0f && FMath::Abs(ZF - 0.50f) <= 0.09f)
				{
					X += 3.6f * (1.0f - FMath::Abs(ZF - 0.50f) / 0.09f);
				}
				// Alternating sawtooth jagged teeth along bottom hem ring (RingIdx == 0)
				if (RingIdx == 0)
				{
					Z += ((SegIdx % 2) == 0) ? 1.1f : -1.1f;
				}
				return FVector3f(X, Y, Z);
			},
			[&](int32, int32, const FVector3f& P) { return (P.Z >= 105.0f) ? SpineW : PelvisW; });

		const FADOSilhouetteAndTrimReport BadSil = Sub->AuditSilhouetteAndTrimFidelity(WingSawTunic.Get());
		TestFalse(FString::Printf(TEXT("Case 11b: Asymmetric wing + sawtooth hem fails (%s)"), *BadSil.SummaryLog), BadSil.bPassed);
		TestTrue(FString::Printf(TEXT("Case 11b: MaxBilateralWingOutlierMm >= 22 mm (actual %.1f mm)"), BadSil.MaxBilateralWingOutlierMm),
			BadSil.MaxBilateralWingOutlierMm >= 22.0f);
		TestTrue(TEXT("Case 11b: Emits SILHOUETTE_ASYMMETRIC_WING_OR_SPIKE"),
			BadSil.FailureCodes.Contains(TEXT("SILHOUETTE_ASYMMETRIC_WING_OR_SPIKE")));
		TestTrue(FString::Printf(TEXT("Case 11b: MaxRimSawtoothStepMm >= 10 mm (actual %.1f mm)"), BadSil.MaxRimSawtoothStepMm),
			BadSil.MaxRimSawtoothStepMm >= 10.0f);
		TestTrue(TEXT("Case 11b: Emits TRIM_SAWTOOTH_OR_V_NOTCH_JAGGEDNESS"),
			BadSil.FailureCodes.Contains(TEXT("TRIM_SAWTOOTH_OR_V_NOTCH_JAGGEDNESS")));
	}

	// =========================================================================
	// Item #12: ADO_TopologyAudit, SceneHazards & ADO_SkinWeightOptics Pre-Flight Guards
	// =========================================================================
	{
		// 12a: USkeleton missing injected bone in SkelMesh->GetRefSkeleton() -> TOPO_READONLY_SKELETON_BONE_DESYNC
		TStrongObjectPtr<USkeletalMesh> DesyncSkelMesh = ADOWave2TestInternal::BuildParameterizedCylinderSkelMesh(
			TEXT("ADO_W2_DesyncBoneMesh"), BaseSkel.Get(), MatteMat.Get(), 90.0f, 130.0f, 8, 16,
			[](int32, int32, float ZF, float Ang) { return FVector3f(12.0f * FMath::Cos(Ang), 12.0f * FMath::Sin(Ang), FMath::Lerp(90.0f, 130.0f, ZF)); },
			[&](int32, int32, const FVector3f&) { return SpineW; });
		{
			// Inject an extra SBP bone directly into DesyncSkelMesh->GetRefSkeleton() WITHOUT merging into BaseSkel!
			FReferenceSkeletonModifier MeshOnlyMod(DesyncSkelMesh->GetRefSkeleton(), BaseSkel.Get());
			MeshOnlyMod.Add(FMeshBoneInfo(TEXT("injected_sbp_breast_l"), TEXT("injected_sbp_breast_l"), 2), FTransform(FVector(6.0, 10.0, 0.0)));
		}
		// Wait: FReferenceSkeletonModifier(RefSkel, Skeleton) updates RefSkel; verify BaseSkel does not contain the bone
		TStrongObjectPtr<USkeleton> UnmergedSkel = ADOWave2TestInternal::BuildHumanoidTestSkeleton(TEXT("ADO_W2_UnmergedSharedSkel"), 0.0f);
		DesyncSkelMesh->SetSkeleton(UnmergedSkel.Get());
		const FADOMeshTopologyAuditReport DesyncRep = Sub->AuditMeshOrGarmentTopology(DesyncSkelMesh.Get());
		TestTrue(FString::Printf(TEXT("Case 12a: Missing USkeleton bone detected (%s)"), *DesyncRep.SummaryLog),
			DesyncRep.bHasReadOnlySkeletonBoneDesync && DesyncRep.MissingSkeletonBoneCount == 1);
		TestEqual(TEXT("Case 12a: FailureCode == TOPO_READONLY_SKELETON_BONE_DESYNC"),
			DesyncRep.FailureCode, FString(TEXT("TOPO_READONLY_SKELETON_BONE_DESYNC")));

		// 12b: Accidental LOD0 reduction (PercentOfTriangles = 0.50) -> TOPO_ACCIDENTAL_LOD0_REDUCTION
		TStrongObjectPtr<USkeletalMesh> ReducedLod0Mesh = ADOWave2TestInternal::BuildParameterizedCylinderSkelMesh(
			TEXT("ADO_W2_ReducedLod0Mesh"), BaseSkel.Get(), MatteMat.Get(), 90.0f, 130.0f, 8, 16,
			[](int32, int32, float ZF, float Ang) { return FVector3f(12.0f * FMath::Cos(Ang), 12.0f * FMath::Sin(Ang), FMath::Lerp(90.0f, 130.0f, ZF)); },
			[&](int32, int32, const FVector3f&) { return SpineW; });
		if (FSkeletalMeshLODInfo* Lod0Info = ReducedLod0Mesh->GetLODInfo(0))
		{
			Lod0Info->ReductionSettings.NumOfTrianglesPercentage = 0.50f;
		}
		const FADOMeshTopologyAuditReport Lod0Rep = Sub->AuditMeshOrGarmentTopology(ReducedLod0Mesh.Get());
		TestTrue(FString::Printf(TEXT("Case 12b: Accidental LOD0 50%% reduction detected (%s)"), *Lod0Rep.SummaryLog),
			Lod0Rep.bHasAccidentalLod0Reduction);
		TestEqual(TEXT("Case 12b: FailureCode == TOPO_ACCIDENTAL_LOD0_REDUCTION"),
			Lod0Rep.FailureCode, FString(TEXT("TOPO_ACCIDENTAL_LOD0_REDUCTION")));

		// 12c: Collinear triangle failing ClothingAssetFactory.cpp:493 (((B-A)^(C-A)).SizeSquared() <= SMALL_NUMBER)
		TStrongObjectPtr<USkeletalMesh> CollinearClothMesh = ADOWave2TestInternal::BuildParameterizedCylinderSkelMesh(
			TEXT("ADO_W2_CollinearClothMesh"), BaseSkel.Get(), MatteMat.Get(), 90.0f, 130.0f, 6, 16,
			[](int32, int32, float ZF, float Ang) { return FVector3f(12.0f * FMath::Cos(Ang), 12.0f * FMath::Sin(Ang), FMath::Lerp(90.0f, 130.0f, ZF)); },
			[&](int32, int32, const FVector3f&) { return SpineW; });
		if (FMeshDescription* ColMD = CollinearClothMesh->GetMeshDescription(0))
		{
			FSkeletalMeshAttributes Attrs(*ColMD);
			auto VPos = ColMD->GetVertexPositions();
			auto VSW = Attrs.GetVertexSkinWeights();
			auto IUV = Attrs.GetVertexInstanceUVs();
			const FPolygonGroupID PG = *ColMD->PolygonGroups().GetElementIDs().begin();
			const FVertexID VA = ColMD->CreateVertex(), VB = ColMD->CreateVertex(), VC = ColMD->CreateVertex();
			VPos[VA] = FVector3f(0.0f, 12.0f, 110.0f);
			VPos[VB] = FVector3f(1.0f, 12.0f, 110.0f);
			VPos[VC] = FVector3f(2.0f, 12.0f, 110.0f); // Exact collinear points -> Cross == 0 <= SMALL_NUMBER!
			VSW.Set(VA, SpineW); VSW.Set(VB, SpineW); VSW.Set(VC, SpineW);
			auto MkC = [&](FVertexID V, float U)
			{
				const FVertexInstanceID I = ColMD->CreateVertexInstance(V);
				IUV.Set(I, 0, FVector2f(U, 0.5f));
				return I;
			};
			ColMD->CreateTriangle(PG, { MkC(VA, 0.1f), MkC(VB, 0.5f), MkC(VC, 0.9f) });
			CollinearClothMesh->CommitMeshDescription(0);
		}
		const FADOMeshTopologyAuditReport ColRep = Sub->AuditMeshOrGarmentTopology(CollinearClothMesh.Get());
		TestTrue(FString::Printf(TEXT("Case 12c: Collinear ClothingAssetFactory reject triangle detected (count=%d; %s)"),
			ColRep.ClothFactoryRejectTriCount, *ColRep.SummaryLog), ColRep.ClothFactoryRejectTriCount >= 1);
		TestEqual(TEXT("Case 12c: FailureCode == TOPO_CLOTH_FACTORY_REJECT_DEGENERATE_TRIS"),
			ColRep.FailureCode, FString(TEXT("TOPO_CLOTH_FACTORY_REJECT_DEGENERATE_TRIS")));

		// 12d: > 500 sub-1.5mm micro-triangles packed inside 2 cm^3 -> TOPO_EXTREME_MICRO_TRIANGLE_CLUSTER
		TStrongObjectPtr<UStaticMesh> MicroClusterSM(NewObject<UStaticMesh>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), TEXT("ADO_W2_MicroClusterSM")),
			RF_Transient));
		MicroClusterSM->SetNumSourceModels(1);
		MicroClusterSM->GetStaticMaterials().Add(FStaticMaterial(MatteMat.Get(), TEXT("Mat")));
		{
			FMeshDescription* MD = MicroClusterSM->CreateMeshDescription(0);
			FStaticMeshAttributes SMA(*MD);
			SMA.Register();
			const FPolygonGroupID PG = MD->CreatePolygonGroup();
			SMA.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("Mat");
			auto VPos = MD->GetVertexPositions();
			auto IUV = SMA.GetVertexInstanceUVs();
			IUV.SetNumChannels(1);
			// 18 x 16 grid of 0.04 cm (0.4 mm) quads = 576 micro-triangles inside a 0.72 x 0.64 cm patch (< 1 cm^3)!
			constexpr int32 MX = 18, MZ = 16;
			TArray<FVertexID> MGrid;
			MGrid.SetNum((MX + 1) * (MZ + 1));
			for (int32 iz = 0; iz <= MZ; ++iz)
			{
				for (int32 ix = 0; ix <= MX; ++ix)
				{
					const FVertexID V = MD->CreateVertex();
					VPos[V] = FVector3f(ix * 0.04f, 5.0f, 100.0f + iz * 0.04f);
					MGrid[iz * (MX + 1) + ix] = V;
				}
			}
			for (int32 iz = 0; iz < MZ; ++iz)
			{
				for (int32 ix = 0; ix < MX; ++ix)
				{
					const int32 A = iz * (MX + 1) + ix, B = A + 1, C = A + (MX + 1) + 1, D = A + (MX + 1);
					auto MkM = [&](int32 Idx, float U, float V)
					{
						const FVertexInstanceID I = MD->CreateVertexInstance(MGrid[Idx]);
						IUV.Set(I, 0, FVector2f(U, V));
						return I;
					};
					MD->CreateTriangle(PG, { MkM(A, 0, 0), MkM(B, 1, 0), MkM(C, 1, 1) });
					MD->CreateTriangle(PG, { MkM(A, 0, 0), MkM(C, 1, 1), MkM(D, 0, 1) });
				}
			}
			MicroClusterSM->CommitMeshDescription(0);
			MicroClusterSM->Build(true);
		}
		const FADOMeshTopologyAuditReport MicroRep = Sub->AuditMeshOrGarmentTopology(MicroClusterSM.Get());
		TestTrue(FString::Printf(TEXT("Case 12d: >500 micro-triangles in 2 cm^3 detected (MaxMicroTris=%d; %s)"),
			MicroRep.MaxMicroTrisPer2Cm3Cell, *MicroRep.SummaryLog), MicroRep.MaxMicroTrisPer2Cm3Cell > 500);
		TestEqual(TEXT("Case 12d: FailureCode == TOPO_EXTREME_MICRO_TRIANGLE_CLUSTER"),
			MicroRep.FailureCode, FString(TEXT("TOPO_EXTREME_MICRO_TRIANGLE_CLUSTER")));

		// 12e: SceneHazards — Floating TextRenderComponent shadow + read-only GetUsageByFlag missing MATUSAGE_SkeletalMesh
		//      & SkinWeightOptics — posed co-weighted parent/child helper bone scale buckling (0.70x vs 1.00x)
		FPreviewScene::ConstructionValues CV;
		CV.SetTransactional(false);
		CV.SetCreatePhysicsScene(false);
		FPreviewScene HazScene(CV);
		if (UWorld* HazWorld = HazScene.GetWorld())
		{
			const UE::AnimationCore::FBoneWeights CoWeightedClavPec = UE::AnimationCore::FBoneWeights::Create({
				UE::AnimationCore::FBoneWeight(5, 0.50f), // clavicle_l
				UE::AnimationCore::FBoneWeight(6, 0.50f)  // clavicle_pec_l (direct child of clavicle_l)
			});
			TStrongObjectPtr<USkeletalMesh> HelperBuckleMesh = ADOWave2TestInternal::BuildParameterizedCylinderSkelMesh(
				TEXT("ADO_W2_HelperBuckleMesh"), BaseSkel.Get(), MissingSkelUsageMat.Get(), 100.0f, 136.0f, 8, 16,
				[](int32, int32, float ZF, float Ang) { return FVector3f(12.0f * FMath::Cos(Ang), 12.0f * FMath::Sin(Ang), FMath::Lerp(100.0f, 136.0f, ZF)); },
				[&](int32, int32, const FVector3f& P) { return (P.X > 2.0f && P.Z >= 118.0f) ? CoWeightedClavPec : SpineW; });

			AActor* HazAct = HazWorld->SpawnActor<AActor>();
			UPoseableMeshComponent* BuckleComp = NewObject<UPoseableMeshComponent>(HazAct, TEXT("BucklePoseComp"));
			BuckleComp->SetSkinnedAssetAndUpdate(HelperBuckleMesh.Get());
			BuckleComp->SetMaterial(0, MissingSkelUsageMat.Get());
			HazAct->SetRootComponent(BuckleComp);
			BuckleComp->RegisterComponent();

			if (UClass* TextRenderClass = FindObject<UClass>(nullptr, TEXT("/Script/Engine.TextRenderComponent")))
			{
				UPrimitiveComponent* DebugLabel = NewObject<UPrimitiveComponent>(HazAct, TextRenderClass, TEXT("FloatingDebugLabel"));
				DebugLabel->SetCastShadow(true);
				DebugLabel->SetupAttachment(BuckleComp);
				DebugLabel->RegisterComponent();
			}

			const FADOLumenLightingHazardsReport HazRep = Sub->AuditLumenAndRayTracingSceneHazards(HazAct);
			TestTrue(FString::Printf(TEXT("Case 12e: Floating TextRender shadow detected (%s)"), *HazRep.SummaryLog),
				HazRep.FloatingDebugTextOrWidgetShadowCount >= 1 &&
				HazRep.FailureCodes.Contains(TEXT("FLOATING_DEBUG_TEXT_OR_WIDGET_CASTS_SHADOW")));
			TestTrue(TEXT("Case 12e: Missing MATUSAGE_SkeletalMesh detected read-only"),
				HazRep.MissingMaterialUsageFlagCount >= 1 &&
				HazRep.FailureCodes.Contains(TEXT("MATERIAL_MISSING_REQUIRED_USAGE_FLAG")));
			TestFalse(TEXT("Case 12e: MissingSkelUsageMat was NOT mutated by read-only audit"),
				MissingSkelUsageMat->GetUsageByFlag(MATUSAGE_SkeletalMesh));

			// Also verify a material that HAS MATUSAGE_SkeletalMesh (so CheckComponentHasFallbackOrInvalidMaterial is false!)
			// still catches missing MATUSAGE_MorphTargets when active morph weights exist.
			TStrongObjectPtr<UMaterial> SkelOnlyNoMorphMat = ADOWave2TestInternal::BuildConstantRoughnessMaterial(
				TEXT("ADO_W2_SkelOnlyNoMorphMat"), FLinearColor(0.5f, 0.5f, 0.5f, 1.0f), 0.50f, /*bTwoSided=*/false, /*bEnableSkeletalMeshUsage=*/true);
			SkelOnlyNoMorphMat->bAutomaticallySetUsageInEditor = false;
			PRAGMA_DISABLE_DEPRECATION_WARNINGS
			SkelOnlyNoMorphMat->bUsedWithMorphTargets = false;
			PRAGMA_ENABLE_DEPRECATION_WARNINGS
			UMorphTarget* TestMorph = NewObject<UMorphTarget>(HelperBuckleMesh.Get(), TEXT("TestActiveMorph"));
			{
				FMorphTargetLODModel& MorphLod0 = TestMorph->GetMorphLODModels().AddDefaulted_GetRef();
				MorphLod0.NumBaseMeshVerts = 144;
				MorphLod0.SectionIndices.Add(0);
				FMorphTargetDelta MorphD;
				MorphD.PositionDelta = FVector3f(0.0f, 0.0f, 1.0f);
				MorphD.SourceIdx = 0u;
				MorphLod0.Vertices.Add(MorphD);
				MorphLod0.NumVertices = 1;
			}
			HelperBuckleMesh->RegisterMorphTarget(TestMorph, /*bInvalidateRenderData=*/false);
			HelperBuckleMesh->InitMorphTargets();
			AActor* MorphHazAct = HazWorld->SpawnActor<AActor>();
			USkeletalMeshComponent* MorphSkelComp = NewObject<USkeletalMeshComponent>(MorphHazAct, TEXT("MorphUsageSkelComp"));
			MorphSkelComp->SetSkeletalMesh(HelperBuckleMesh.Get());
			MorphSkelComp->SetMaterial(0, SkelOnlyNoMorphMat.Get());
			MorphHazAct->SetRootComponent(MorphSkelComp);
			MorphSkelComp->RegisterComponent();
			MorphSkelComp->SetMorphTarget(TEXT("TestActiveMorph"), 0.75f);
			const FADOLumenLightingHazardsReport MorphHazRep = Sub->AuditLumenAndRayTracingSceneHazards(MorphHazAct);
			TestTrue(FString::Printf(TEXT("Case 12e: Valid skeletal material missing MATUSAGE_MorphTargets is caught (%s)"), *MorphHazRep.SummaryLog),
				MorphHazRep.MissingMaterialUsageFlagCount >= 1 &&
				MorphHazRep.FailureCodes.Contains(TEXT("MATERIAL_MISSING_REQUIRED_USAGE_FLAG")));
			MorphSkelComp->UnregisterComponent();
			MorphHazAct->Destroy();
			HelperBuckleMesh->UnregisterMorphTarget(TestMorph, /*bInvalidateRenderData=*/false);
			HelperBuckleMesh->InitMorphTargets();

			// Clean at uniform 1.00x scale -> 0 helper bone scale buckles
			const FADOSkinWeightOpticsReport CleanBuckle = Sub->AuditSkeletalSkinWeightsAndDeformationStages(
				BuckleComp, nullptr, 0, /*bRunSyntheticStressPoses=*/false);
			TestEqual(TEXT("Case 12e negative control: Uniform 1.00x scale has HelperBoneScaleBuckleCount == 0"),
				CleanBuckle.HelperBoneScaleBuckleCount, 0);

			// Compress clavicle_l to 0.70x while keeping child clavicle_pec_l at 1.00x component-space scale -> accordion buckle!
			BuckleComp->SetBoneScaleByName(TEXT("clavicle_l"), FVector(0.70, 0.70, 0.70), EBoneSpaces::ComponentSpace);
			BuckleComp->SetBoneScaleByName(TEXT("clavicle_pec_l"), FVector(1.00, 1.00, 1.00), EBoneSpaces::ComponentSpace);
			BuckleComp->RefreshBoneTransforms();

			const FADOSkinWeightOpticsReport BuckleRep = Sub->AuditSkeletalSkinWeightsAndDeformationStages(
				BuckleComp, nullptr, 0, /*bRunSyntheticStressPoses=*/false);
			TestFalse(FString::Printf(TEXT("Case 12e: 0.70x vs 1.00x parent/helper scale divergence fails (%s)"), *BuckleRep.SummaryLog),
				BuckleRep.bPassed);
			TestTrue(FString::Printf(TEXT("Case 12e: HelperBoneScaleBuckleCount >= 1 & MaxHelperBoneScaleDivergence >= 0.40 (actual %.2f)"),
				BuckleRep.MaxHelperBoneScaleDivergence),
				BuckleRep.HelperBoneScaleBuckleCount >= 1 && BuckleRep.MaxHelperBoneScaleDivergence >= 0.40f);
			TestTrue(TEXT("Case 12e: Emits SKIN_WEIGHT_HELPER_BONE_SCALE_BUCKLE"),
				BuckleRep.FailureCodes.Contains(TEXT("SKIN_WEIGHT_HELPER_BONE_SCALE_BUCKLE")));
		}
	}

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
