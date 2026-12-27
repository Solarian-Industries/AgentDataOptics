// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "Misc/AutomationTest.h"

#include "AgentDataOpticsSubsystem.h"

#include "Animation/AnimData/IAnimationDataController.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "Animation/MorphTarget.h"
#include "Animation/Skeleton.h"
#include "AssetCompilingManager.h"
#include "BoneWeights.h"
#include "ClothLODData.h"
#include "ClothPhysicalMeshData.h"
#include "ClothTetherData.h"
#include "ClothingAsset.h"
#include "Components/PoseableMeshComponent.h"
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
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "PhysicsEngine/BodySetup.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/SkeletalBodySetup.h"
#include "PointWeightMap.h"
#include "PreviewScene.h"
#include "ReferenceSkeleton.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "RenderingThread.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "SkeletalMeshAttributes.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UnrealType.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace ADOWave4TestInternal
{
	static TStrongObjectPtr<UMaterial> BuildWave4Material(
		const FString& BaseName,
		const FLinearColor& BaseColorLinear,
		float RoughnessVal = 0.55f,
		bool bTwoSided = true)
	{
		TStrongObjectPtr<UMaterial> Mat(NewObject<UMaterial>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), FName(*BaseName)),
			RF_Transient));
		Mat->TwoSided = bTwoSided;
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

	static TStrongObjectPtr<USkeleton> BuildWave4HumanoidSkeleton(const FString& Name)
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

	static void SafeRegisterMorphTargetOnBuiltMesh(USkeletalMesh* TargetMesh, UMorphTarget* MT)
	{
		if (!TargetMesh || !MT) return;
		if (FApp::CanEverRender())
		{
			TargetMesh->ReleaseResources();
			TargetMesh->ReleaseResourcesFence.Wait();
		}
		TargetMesh->RegisterMorphTarget(MT, /*bInvalidateRenderData=*/false);
		TargetMesh->InitMorphTargets();
		if (FApp::CanEverRender())
		{
			TargetMesh->InitResources();
			FlushRenderingCommands();
		}
	}

	static void SetReflectedWeightedValue(UObject* CfgObj, const TCHAR* PropName, float LowVal, float HighVal)
	{
		if (!CfgObj) return;
		if (FStructProperty* SP = FindFProperty<FStructProperty>(CfgObj->GetClass(), PropName))
		{
			void* Ptr = SP->ContainerPtrToValuePtr<void>(CfgObj);
			if (Ptr && SP->Struct)
			{
				if (FFloatProperty* LP = FindFProperty<FFloatProperty>(SP->Struct, TEXT("Low"))) LP->SetPropertyValue_InContainer(Ptr, LowVal);
				if (FFloatProperty* HP = FindFProperty<FFloatProperty>(SP->Struct, TEXT("High"))) HP->SetPropertyValue_InContainer(Ptr, HighVal);
			}
		}
	}

	static void SetReflectedFloat(UObject* CfgObj, const TCHAR* PropName, float Val)
	{
		if (!CfgObj) return;
		if (FFloatProperty* FP = FindFProperty<FFloatProperty>(CfgObj->GetClass(), PropName))
		{
			FP->SetPropertyValue_InContainer(CfgObj, Val);
		}
	}

	static TStrongObjectPtr<USkeletalMesh> BuildTubeMesh(
		const FString& Name,
		USkeleton* Skel,
		UMaterialInterface* Mat,
		int32 Rings,
		int32 Segs,
		TFunctionRef<FVector3f(int32 r, int32 s, float ZFrac, float Ang)> PosFn,
		TFunctionRef<UE::AnimationCore::FBoneWeights(int32 r, int32 s, const FVector3f& P)> WeightFn,
		TFunctionRef<void(FMeshDescription& MD, FSkeletalMeshAttributes& Attrs, FPolygonGroupID PG)> ExtraGeoFn =
			[](FMeshDescription&, FSkeletalMeshAttributes&, FPolygonGroupID) {})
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

		ExtraGeoFn(MD, Attrs, PG);

		Mesh->CreateMeshDescription(0, MoveTemp(MD));
		Mesh->CommitMeshDescription(0);
		Mesh->Build();
		FAssetCompilingManager::Get().FinishAllCompilation();
		return Mesh;
	}

	static void CopyStripIfRequested(const FString& SrcPng, const FString& KeepDir, const FString& DestName)
	{
		if (KeepDir.IsEmpty() || SrcPng.IsEmpty() || !IFileManager::Get().FileExists(*SrcPng)) return;
		IFileManager::Get().MakeDirectory(*KeepDir, true);
		IFileManager::Get().Copy(*(KeepDir / DestName), *SrcPng, true, true);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAgentDataOpticsWave4LensesTest,
	"AgentDataOptics.Wave4.ClothTransientRatchetAndUpgrades",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAgentDataOpticsWave4LensesTest::RunTest(const FString& Parameters)
{
	using namespace ADOWave4TestInternal;

	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("UAgentDataOpticsSubsystem available"), Sub);
	if (!Sub) return false;

	const FString TempDir = FPaths::ProjectSavedDir() / TEXT("Automation/Wave4Lenses");
	IFileManager::Get().DeleteDirectory(*TempDir, false, true);
	IFileManager::Get().MakeDirectory(*TempDir, true);

	const bool bKeepVisualStrips = FParse::Param(FCommandLine::Get(), TEXT("ADOKeepWave4VisualStrips"));
	const FString KeepDir = bKeepVisualStrips ? (FPaths::ProjectSavedDir() / TEXT("Automation/Wave4VisualInspect")) : FString();
	ON_SCOPE_EXIT
	{
		IFileManager::Get().DeleteDirectory(*TempDir, false, true);
	};

	// 1. Verify runtime self-discovery capabilities JSON lists Wave 4 slices, tools, and failure codes
	{
		const FString CapsJson = Sub->GetAgentCapabilitiesJson();
		TestTrue(TEXT("Capabilities JSON lists cloth_morph_transient slice"), CapsJson.Contains(TEXT("cloth_morph_transient")));
		TestTrue(TEXT("Capabilities JSON lists stride_ratchet_optics slice"), CapsJson.Contains(TEXT("stride_ratchet_optics")));
		TestTrue(TEXT("Capabilities JSON lists run_morph_expansion_cloth_transient_optics"), CapsJson.Contains(TEXT("run_morph_expansion_cloth_transient_optics")));
		TestTrue(TEXT("Capabilities JSON lists run_multi_stride_garment_ratchet_optics"), CapsJson.Contains(TEXT("run_multi_stride_garment_ratchet_optics")));
		TestTrue(TEXT("Capabilities JSON lists CLOTH_EXP_STIFFNESS_DEAD_ZONE"), CapsJson.Contains(TEXT("CLOTH_EXP_STIFFNESS_DEAD_ZONE")));
		TestTrue(TEXT("Capabilities JSON lists CLOTH_ANIM_DRIVE_BONE_SWAY_CONTAMINATION"), CapsJson.Contains(TEXT("CLOTH_ANIM_DRIVE_BONE_SWAY_CONTAMINATION")));
	}

	FPreviewScene Scene(FPreviewScene::ConstructionValues().SetCreateDefaultLighting(true));
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("PreviewScene World valid"), World);
	if (!World) return false;

	TStrongObjectPtr<USkeleton> Skel = BuildWave4HumanoidSkeleton(TEXT("W4_HumanSkel"));
	TStrongObjectPtr<UMaterial> SkinMat = BuildWave4Material(TEXT("W4_SkinMat"), FLinearColor(0.45f, 0.25f, 0.18f, 1.0f), 0.42f, false);
	TStrongObjectPtr<UMaterial> ClothMat = BuildWave4Material(TEXT("W4_ClothMat"), FLinearColor(0.50f, 0.46f, 0.38f, 1.0f), 0.72f, true);

	const FReferenceSkeleton& Ref = Skel->GetReferenceSkeleton();
	const int32 PelvisIdx = Ref.FindBoneIndex(TEXT("pelvis"));
	const int32 SpineIdx = Ref.FindBoneIndex(TEXT("spine_03"));
	const int32 ClavLIdx = Ref.FindBoneIndex(TEXT("clavicle_l"));
	const int32 LowerArmLIdx = Ref.FindBoneIndex(TEXT("lowerarm_l"));
	const int32 LowerArmRIdx = Ref.FindBoneIndex(TEXT("lowerarm_r"));
	const int32 ThighLIdx = Ref.FindBoneIndex(TEXT("thigh_l"));
	const int32 CalfLIdx = Ref.FindBoneIndex(TEXT("calf_l"));
	const int32 FootLIdx = Ref.FindBoneIndex(TEXT("foot_l"));
	const int32 ThighRIdx = Ref.FindBoneIndex(TEXT("thigh_r"));
	const int32 CalfRIdx = Ref.FindBoneIndex(TEXT("calf_r"));
	const int32 FootRIdx = Ref.FindBoneIndex(TEXT("foot_r"));
	const int32 BreastLIdx = Ref.FindBoneIndex(TEXT("pp_LeftBreast"));
	const int32 SkirtHemCtrlIdx = Ref.FindBoneIndex(TEXT("skirt_hem_ctrl"));

	// ============================================================================================================
	// 2. Upgrade #1: ADO_ClothSolverOptics — FPBDStiffness (1000^x-1)/999 Dead-Zone, ChaosClothConfig vs SharedSim
	//    CollisionThickness Priority, BoneData Soft-Body Sway Contamination & Underlying Body Stride Thigh-Split
	// ============================================================================================================
	{
		UClass* ChaosCfgClass = FindObject<UClass>(nullptr, TEXT("/Script/ChaosCloth.ChaosClothConfig"));
		UClass* SharedCfgClass = FindObject<UClass>(nullptr, TEXT("/Script/ChaosCloth.ChaosClothSharedSimConfig"));

		auto BuildClothTestMesh = [&](const FString& Name, float RawEdgeStiffness, bool bContaminateWithSoftBodyBone) -> TStrongObjectPtr<USkeletalMesh>
		{
			TStrongObjectPtr<USkeletalMesh> M = BuildTubeMesh(
				Name, Skel.Get(), ClothMat.Get(), 16, 24,
				[](int32, int32, float ZF, float Ang)
				{
					return FVector3f(14.5f * FMath::Cos(Ang), 12.0f * FMath::Sin(Ang), FMath::Lerp(54.0f, 134.0f, ZF));
				},
				[&](int32, int32, const FVector3f& P)
				{
					return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight((P.Z >= 100.0f) ? SpineIdx : PelvisIdx, 1.0f) });
				});

			UClothingAssetCommon* CA = NewObject<UClothingAssetCommon>(M.Get(), FName(*(Name + TEXT("_CA"))), RF_Transient);
			CA->UsedBoneNames = { TEXT("clavicle_l"), TEXT("spine_03"), TEXT("pelvis"), TEXT("pp_LeftBreast") };
			CA->UsedBoneIndices = { ClavLIdx, SpineIdx, PelvisIdx, BreastLIdx };

			if (ChaosCfgClass)
			{
				UClothConfigBase* PrimaryCfg = reinterpret_cast<UClothConfigBase*>(NewObject<UObject>(CA, ChaosCfgClass, TEXT("ChaosClothConfig"), RF_Transient));
				SetReflectedFloat(reinterpret_cast<UObject*>(PrimaryCfg), TEXT("CollisionThickness"), 0.40f);
				SetReflectedFloat(reinterpret_cast<UObject*>(PrimaryCfg), TEXT("FrictionCoefficient"), 0.25f);
				SetReflectedWeightedValue(reinterpret_cast<UObject*>(PrimaryCfg), TEXT("EdgeStiffnessWeighted"), RawEdgeStiffness, RawEdgeStiffness);
				SetReflectedWeightedValue(reinterpret_cast<UObject*>(PrimaryCfg), TEXT("AreaStiffnessWeighted"), 0.80f, 0.80f);
				SetReflectedWeightedValue(reinterpret_cast<UObject*>(PrimaryCfg), TEXT("TetherStiffness"), 0.85f, 0.85f);
				SetReflectedWeightedValue(reinterpret_cast<UObject*>(PrimaryCfg), TEXT("TetherScale"), 1.05f, 1.05f);
				CA->ClothConfigs.Add(ChaosCfgClass->GetFName(), PrimaryCfg);
			}
			if (SharedCfgClass)
			{
				UClothConfigBase* SharedCfg = reinterpret_cast<UClothConfigBase*>(NewObject<UObject>(CA, SharedCfgClass, TEXT("ChaosClothSharedSimConfig"), RF_Transient));
				CA->ClothConfigs.Add(SharedCfgClass->GetFName(), SharedCfg);
			}

			FClothLODDataCommon& CLod = CA->LodData.AddDefaulted_GetRef();
			FClothPhysicalMeshData& Phys = CLod.PhysicalMeshData;
			constexpr int32 Rings = 16, Segs = 24;
			TArray<float> MaxDist;
			for (int32 r = 0; r <= Rings; ++r)
			{
				const float Z = FMath::Lerp(54.0f, 134.0f, static_cast<float>(r) / Rings);
				for (int32 s = 0; s < Segs; ++s)
				{
					const float Ang = (2.0f * PI * s) / Segs;
					const FVector3f N(FMath::Cos(Ang), FMath::Sin(Ang), 0.0f);
					const FVector3f P(14.5f * N.X, 12.0f * N.Y, Z);
					Phys.Vertices.Add(P);
					Phys.Normals.Add(N);
					FClothVertBoneData BD;
					if (r == Rings)
					{
						BD.NumInfluences = 1; BD.BoneIndices[0] = 0; BD.BoneWeights[0] = 1.0f;
						MaxDist.Add(0.0f);
					}
					else if (bContaminateWithSoftBodyBone && Z >= 112.0f && Z <= 128.0f && P.Y > 4.0f && P.X > 1.0f)
					{
						BD.NumInfluences = 2;
						BD.BoneIndices[0] = 3; BD.BoneWeights[0] = 0.65f; // pp_LeftBreast soft-body bone on dynamic cloth!
						BD.BoneIndices[1] = 1; BD.BoneWeights[1] = 0.35f;
						MaxDist.Add(22.0f);
					}
					else
					{
						BD.NumInfluences = 1; BD.BoneIndices[0] = (Z >= 100.0f) ? 1 : 2; BD.BoneWeights[0] = 1.0f;
						MaxDist.Add(25.0f);
					}
					Phys.BoneData.Add(BD);
				}
			}
			for (int32 r = 0; r < Rings; ++r)
			{
				for (int32 s = 0; s < Segs; ++s)
				{
					const int32 ns = (s + 1) % Segs;
					const uint32 A = r * Segs + s, B = r * Segs + ns, C = (r + 1) * Segs + ns, D = (r + 1) * Segs + s;
					Phys.Indices.Append({ A, C, B, A, D, C });
				}
			}
			Phys.AddWeightMap(EWeightMapTargetCommon::MaxDistance).Values = MoveTemp(MaxDist);
			TArray<TTuple<int32, int32, float>>& TB = Phys.GeodesicTethers.Tethers.AddDefaulted_GetRef();
			for (int32 r = 0; r < Rings; ++r)
			{
				for (int32 s = 0; s < Segs; ++s)
				{
					const int32 Dyn = r * Segs + s, Anc = Rings * Segs + s;
					TB.Emplace(Anc, Dyn, FVector3f::Dist(Phys.Vertices[Anc], Phys.Vertices[Dyn]));
				}
			}
			M->AddClothingAsset(CA);
			return M;
		};

		// 2a: Healthy 0.78 raw EdgeStiffness -> effective (1000^0.78 - 1)/999 = 0.2180, CollisionThickness == 0.40 cm
		TStrongObjectPtr<USkeletalMesh> GoodStiffMesh = BuildClothTestMesh(TEXT("W4_CS_GoodStiff"), 0.78f, false);
		if (ChaosCfgClass)
		{
			const FADOClothSolverOpticsReport GoodCS = Sub->AuditClothSolverAndSubClothSlip(GoodStiffMesh.Get());
			TestTrue(FString::Printf(TEXT("2a Clean 0.78 EdgeStiffness passes (%s)"), *GoodCS.SummaryLog), GoodCS.bPassed);
			TestTrue(FString::Printf(TEXT("2a ReflectedCollisionThicknessCm == 0.40 cm (not clobbered by SharedSim 1.0 cm; actual %.3f)"),
				GoodCS.ReflectedCollisionThicknessCm),
				FMath::IsNearlyEqual(GoodCS.ReflectedCollisionThicknessCm, 0.40f, 0.015f));
			TestTrue(FString::Printf(TEXT("2a Analytical FPBDStiffness(0.78) == 0.2180 +- 0.004 (actual %.4f)"),
				GoodCS.ReflectedEffectiveEdgeStiffnessMin),
				GoodCS.ReflectedEffectiveEdgeStiffnessMin >= 0.214f && GoodCS.ReflectedEffectiveEdgeStiffnessMin <= 0.222f);

			// 2b: Raw EdgeStiffness = 0.16 -> effective (1000^0.16 - 1)/999 = 0.002022 (< 1.03% dead-zone!)
			TStrongObjectPtr<USkeletalMesh> DeadStiffMesh = BuildClothTestMesh(TEXT("W4_CS_DeadZone"), 0.16f, false);
			const FADOClothSolverOpticsReport DeadCS = Sub->AuditClothSolverAndSubClothSlip(DeadStiffMesh.Get());
			TestFalse(TEXT("2b Raw 0.16 EdgeStiffness fails dead-zone check"), DeadCS.bPassed);
			TestTrue(TEXT("2b Flags CLOTH_EXP_STIFFNESS_DEAD_ZONE"), DeadCS.FailureCodes.Contains(TEXT("CLOTH_EXP_STIFFNESS_DEAD_ZONE")));
			TestTrue(FString::Printf(TEXT("2b Analytical FPBDStiffness(0.16) == 0.00202 +- 0.0002 (actual %.5f)"),
				DeadCS.ReflectedEffectiveEdgeStiffnessMin),
				DeadCS.ReflectedEffectiveEdgeStiffnessMin >= 0.0018f && DeadCS.ReflectedEffectiveEdgeStiffnessMin <= 0.0023f);
		}

		// 2c: Soft-body pp_LeftBreast bone weight retained in dynamic cloth BoneData -> CLOTH_ANIM_DRIVE_BONE_SWAY_CONTAMINATION
		TStrongObjectPtr<USkeletalMesh> ContamMesh = BuildClothTestMesh(TEXT("W4_CS_BoneSwayContam"), 0.80f, true);
		const FADOClothSolverOpticsReport ContamCS = Sub->AuditClothSolverAndSubClothSlip(ContamMesh.Get());
		TestFalse(TEXT("2c pp_LeftBreast contamination on dynamic torso cloth fails"), ContamCS.bPassed);
		TestTrue(TEXT("2c Flags CLOTH_ANIM_DRIVE_BONE_SWAY_CONTAMINATION"),
			ContamCS.FailureCodes.Contains(TEXT("CLOTH_ANIM_DRIVE_BONE_SWAY_CONTAMINATION")));
		TestTrue(FString::Printf(TEXT("2c SwayContaminatedBoneWeightVertCount >= 6 & WorstBone == pp_LeftBreast (count=%d, bone=%s)"),
			ContamCS.SwayContaminatedBoneWeightVertCount, *ContamCS.WorstSwayContaminantBoneName),
			ContamCS.SwayContaminatedBoneWeightVertCount >= 6 && ContamCS.WorstSwayContaminantBoneName == TEXT("pp_LeftBreast"));

		// 2d: Modular cloth component in RefPose supplements live sagittal thigh split from OptionalUnderlyingBodyComponent
		UPoseableMeshComponent* PosedBodyComp = NewObject<UPoseableMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		PosedBodyComp->SetSkinnedAssetAndUpdate(GoodStiffMesh.Get());
		Scene.AddComponent(PosedBodyComp, FTransform::Identity);
		PosedBodyComp->SetBoneLocationByName(TEXT("thigh_l"), FVector(9.0, 16.0, 88.0), EBoneSpaces::ComponentSpace);
		PosedBodyComp->SetBoneLocationByName(TEXT("calf_l"), FVector(9.0, 16.0, 48.0), EBoneSpaces::ComponentSpace);
		PosedBodyComp->SetBoneLocationByName(TEXT("thigh_r"), FVector(-9.0, -16.0, 88.0), EBoneSpaces::ComponentSpace);
		PosedBodyComp->SetBoneLocationByName(TEXT("calf_r"), FVector(-9.0, -16.0, 48.0), EBoneSpaces::ComponentSpace);
		PosedBodyComp->RefreshBoneTransforms(nullptr);

		USkeletalMeshComponent* ModClothComp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		ModClothComp->SetSkeletalMesh(GoodStiffMesh.Get());
		Scene.AddComponent(ModClothComp, FTransform::Identity);
		ModClothComp->RefreshBoneTransforms(nullptr);

		const FADOClothSolverOpticsReport SyncedStrideCS = Sub->AuditClothSolverAndSubClothSlip(ModClothComp, PosedBodyComp);
		TestTrue(FString::Printf(TEXT("2d Underlying body 32 cm sagittal thigh split is read into ClothSolverOptics (actual %.1f cm)"),
			SyncedStrideCS.LiveSagittalThighSplitCm),
			SyncedStrideCS.LiveSagittalThighSplitCm >= 28.0f);

		Scene.RemoveComponent(ModClothComp);
		Scene.RemoveComponent(PosedBodyComp);
	}

	// ============================================================================================================
	// 3. Upgrade #2: ADO_SilhouetteAndTrimOptics — Detached Hanging-Sleeve Contour Exclusion, Partial <12%
	//    Double-Wall Hem Facing Inner-Normal Filter, Ankle NormZ Guard & Stride-Elongated Hem Tilt Detrending
	// ============================================================================================================
	{
		// 3a: Tunic dress (Z = 52..136 cm, R = 14 cm) with two detached lateral hanging sleeves (X = +-23 cm, R = 4.2 cm,
		//     Z = 84..130 cm terminating at wrist height NormH = 0.38!) AND a partial 2-ring (< 8% verts) double-walled hem facing!
		TStrongObjectPtr<USkeletalMesh> LongSleeveTunic = BuildTubeMesh(
			TEXT("W4_LongSleevePartialDoubleWallTunic"), Skel.Get(), ClothMat.Get(), 28, 28,
			[](int32, int32, float ZF, float Ang)
			{
				const float R = FMath::Lerp(16.0f, 13.0f, ZF);
				return FVector3f(R * FMath::Cos(Ang), R * FMath::Sin(Ang), FMath::Lerp(52.0f, 136.0f, ZF));
			},
			[&](int32, int32, const FVector3f& P)
			{
				return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight((P.Z >= 95.0f) ? SpineIdx : PelvisIdx, 1.0f) });
			},
			[&](FMeshDescription& MD, FSkeletalMeshAttributes& Attrs, FPolygonGroupID PG)
			{
				auto VPos = MD.GetVertexPositions();
				auto VSW = Attrs.GetVertexSkinWeights();
				auto IUV = Attrs.GetVertexInstanceUVs();
				const auto ArmLW = UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(LowerArmLIdx, 1.0f) });
				const auto ArmRW = UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(LowerArmRIdx, 1.0f) });
				const auto PelvW = UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(PelvisIdx, 1.0f) });

				// Add two detached hanging sleeve tubes at X = +-23 cm spanning Z = 84..128 cm (abrupt wrist cuff end at Z=84!)
				for (int32 side = 0; side < 2; ++side)
				{
					const float CX = (side == 0) ? 23.0f : -23.0f;
					constexpr int32 SRings = 8, SSegs = 12;
					TArray<FVertexID> SGrid;
					SGrid.SetNum((SRings + 1) * SSegs);
					for (int32 r = 0; r <= SRings; ++r)
					{
						const float Z = FMath::Lerp(84.0f, 128.0f, static_cast<float>(r) / SRings);
						for (int32 s = 0; s < SSegs; ++s)
						{
							const float Ang = (2.0f * PI * s) / SSegs;
							const FVertexID V = MD.CreateVertex();
							VPos[V] = FVector3f(CX + 4.2f * FMath::Cos(Ang), 4.2f * FMath::Sin(Ang), Z);
							VSW.Set(V, (side == 0) ? ArmLW : ArmRW);
							SGrid[r * SSegs + s] = V;
						}
					}
					for (int32 r = 0; r < SRings; ++r)
					{
						for (int32 s = 0; s < SSegs; ++s)
						{
							const int32 ns = (s + 1) % SSegs;
							auto Mk = [&](int32 Idx)
							{
								const FVertexInstanceID I = MD.CreateVertexInstance(SGrid[Idx]);
								IUV.Set(I, 0, FVector2f(0.5f, 0.5f));
								return I;
							};
							MD.CreateTriangle(PG, { Mk(r * SSegs + s), Mk((r + 1) * SSegs + ns), Mk(r * SSegs + ns) });
							MD.CreateTriangle(PG, { Mk(r * SSegs + s), Mk((r + 1) * SSegs + s), Mk((r + 1) * SSegs + ns) });
						}
					}
				}

				// Add partial 2-ring (< 6% of total mesh vertices) inward-facing double-wall bottom hem facing at Z = 52..55 cm
				constexpr int32 FSegs = 28;
				TArray<FVertexID> FGrid;
				FGrid.SetNum(3 * FSegs);
				for (int32 r = 0; r <= 2; ++r)
				{
					const float Z = 52.0f + r * 1.5f;
					const float R = 15.75f; // 2.5 mm inside outer R=16.0 cm wall
					for (int32 s = 0; s < FSegs; ++s)
					{
						const float Ang = (2.0f * PI * s) / FSegs;
						const FVertexID V = MD.CreateVertex();
						VPos[V] = FVector3f(R * FMath::Cos(Ang), R * FMath::Sin(Ang), Z);
						VSW.Set(V, PelvW);
						FGrid[r * FSegs + s] = V;
					}
				}
				for (int32 r = 0; r < 2; ++r)
				{
					for (int32 s = 0; s < FSegs; ++s)
					{
						const int32 ns = (s + 1) % FSegs;
						auto Mk = [&](int32 Idx)
						{
							const FVertexInstanceID I = MD.CreateVertexInstance(FGrid[Idx]);
							IUV.Set(I, 0, FVector2f(0.2f, 0.2f));
							return I;
						};
						// Reversed winding so inner facing normals point inward toward body axis!
						MD.CreateTriangle(PG, { Mk(r * FSegs + s), Mk(r * FSegs + ns), Mk((r + 1) * FSegs + ns) });
						MD.CreateTriangle(PG, { Mk(r * FSegs + s), Mk((r + 1) * FSegs + ns), Mk((r + 1) * FSegs + s) });
					}
				}
			});

		const FADOSilhouetteAndTrimReport SleeveSil = Sub->AuditSilhouetteAndTrimFidelity(LongSleeveTunic.Get());
		TestTrue(FString::Printf(TEXT("3a Long-sleeve tunic with wrist cuffs & partial hem facing passes (code=%s, shelf=%.1fmm, curl=%.1fdeg, exclBands=%d)"),
			*SleeveSil.FailureCode, SleeveSil.WorstShelfStepMm, SleeveSil.HemMaxBackRollCurlDeg, SleeveSil.DetachedLimbContourExcludedBandCount),
			SleeveSil.bPassed);
		TestTrue(TEXT("3a DetachedLimbContourExcludedBandCount >= 3"), SleeveSil.DetachedLimbContourExcludedBandCount >= 3);
		TestTrue(FString::Printf(TEXT("3a Partial inner hem facing normals excluded (HemMaxBackRollCurlDeg=%.1f < 60 deg)"),
			SleeveSil.HemMaxBackRollCurlDeg), SleeveSil.HemMaxBackRollCurlDeg < 60.0f);
		for (const FADOTrimRimLoopSummary& Loop : SleeveSil.RimLoops)
		{
			if (Loop.MeanHeightZCm < 65.0f)
			{
				TestFalse(FString::Printf(TEXT("3a Ankle-height loop at Z=%.1f is not misclassified as Cuff (%s)"),
					Loop.MeanHeightZCm, *Loop.LoopRole), Loop.LoopRole.StartsWith(TEXT("Cuff")));
			}
		}

		// 3b: Stride-elongated lower skirt (Depth=44 cm, Width=28 cm, smooth planar stride tilt +-2.8 cm) passes,
		//     while circular standing skirt (Depth=28 cm, Width=28 cm) with +4.8 cm localized snag spike fails!
		TStrongObjectPtr<USkeletalMesh> StrideTiltedSkirt = BuildTubeMesh(
			TEXT("W4_StrideTiltedSkirt"), Skel.Get(), ClothMat.Get(), 24, 32,
			[](int32, int32, float ZF, float Ang)
			{
				const float Rx = 14.0f;
				const float Ry = FMath::Lerp(22.0f, 12.0f, ZF); // Sagittal stride elongation at bottom hem (Depth=44, Width=28 -> 1.57x)
				const float X = Rx * FMath::Cos(Ang);
				const float Y = Ry * FMath::Sin(Ang);
				const float PlanarTiltZ = (1.0f - ZF) * (0.125f * Y); // +-27.5 mm smooth planar stride tilt (55 mm total drop)
				return FVector3f(X, Y, FMath::Lerp(54.0f, 132.0f, ZF) + PlanarTiltZ);
			},
			[&](int32, int32, const FVector3f&)
			{
				return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(PelvisIdx, 1.0f) });
			});
		const FADOSilhouetteAndTrimReport TiltSil = Sub->AuditSilhouetteAndTrimFidelity(StrideTiltedSkirt.Get());
		TestFalse(FString::Printf(TEXT("3b Smooth stride-tilted elongated hem does not false-fire HEM_LEVELNESS_OR_SNAG_ARCH (snag=%.1fmm, code=%s)"),
			TiltSil.HemLocalizedSnagArchMm, *TiltSil.FailureCode),
			TiltSil.FailureCodes.Contains(TEXT("HEM_LEVELNESS_OR_SNAG_ARCH")));

		TStrongObjectPtr<USkeletalMesh> StandingSnagSkirt = BuildTubeMesh(
			TEXT("W4_StandingSnagSkirt"), Skel.Get(), ClothMat.Get(), 24, 32,
			[](int32, int32, float ZF, float Ang)
			{
				const float X = 14.0f * FMath::Cos(Ang);
				const float Y = 14.0f * FMath::Sin(Ang);
				const float FrontFocus = FMath::Pow(FMath::Max(0.0f, FMath::Sin(Ang)), 8.0f);
				const float SnagZ = (1.0f - ZF) * 4.8f * FrontFocus; // +48 mm localized upward snag arch on circular skirt!
				return FVector3f(X, Y, FMath::Lerp(54.0f, 132.0f, ZF) + SnagZ);
			},
			[&](int32, int32, const FVector3f&)
			{
				return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(PelvisIdx, 1.0f) });
			});
		const FADOSilhouetteAndTrimReport SnagSil = Sub->AuditSilhouetteAndTrimFidelity(StandingSnagSkirt.Get());
		TestTrue(FString::Printf(TEXT("3b Localized +48mm snag on standing circular skirt flags HEM_LEVELNESS_OR_SNAG_ARCH (snag=%.1fmm)"),
			SnagSil.HemLocalizedSnagArchMm),
			SnagSil.FailureCodes.Contains(TEXT("HEM_LEVELNESS_OR_SNAG_ARCH")) && SnagSil.HemLocalizedSnagArchMm >= 38.0f);
	}

	// ============================================================================================================
	// 4. Upgrade #3: ADO_SkinCache — Authored 180-deg Double-Wall Turn-Back Bevel Sliver Exemption
	// ============================================================================================================
	{
		TStrongObjectPtr<USkeletalMesh> BevelMesh = BuildTubeMesh(
			TEXT("W4_DoubleWallBevelCollar"), Skel.Get(), ClothMat.Get(), 12, 24,
			[](int32, int32, float ZF, float Ang)
			{
				return FVector3f(14.0f * FMath::Cos(Ang), 12.0f * FMath::Sin(Ang), FMath::Lerp(100.0f, 132.0f, ZF));
			},
			[&](int32, int32, const FVector3f&)
			{
				return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(SpineIdx, 1.0f) });
			},
			[&](FMeshDescription& MD, FSkeletalMeshAttributes& Attrs, FPolygonGroupID PG)
			{
				// Append a 0.04 cm (0.4 mm) razor-thin 180-deg folded double-wall collar bevel at Z = 132 cm
				auto VPos = MD.GetVertexPositions();
				auto VSW = Attrs.GetVertexSkinWeights();
				auto IUV = Attrs.GetVertexInstanceUVs();
				const auto SW = UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(SpineIdx, 1.0f) });
				const FVertexID V0 = MD.CreateVertex(), V1 = MD.CreateVertex(), V2 = MD.CreateVertex(), V3 = MD.CreateVertex();
				VPos[V0] = FVector3f(-2.0f, 12.00f, 132.0f);
				VPos[V1] = FVector3f( 2.0f, 12.00f, 132.0f);
				VPos[V2] = FVector3f( 0.0f, 12.00f, 132.04f); // 0.4 mm bevel rim!
				VPos[V3] = FVector3f( 0.0f, 11.99f, 131.60f); // folded 179 deg straight back down inside!
				VSW.Set(V0, SW); VSW.Set(V1, SW); VSW.Set(V2, SW); VSW.Set(V3, SW);
				auto Mk = [&](FVertexID V, float U, float Vv)
				{
					const FVertexInstanceID I = MD.CreateVertexInstance(V);
					IUV.Set(I, 0, FVector2f(U, Vv));
					return I;
				};
				MD.CreateTriangle(PG, { Mk(V0, 0.1f, 0.1f), Mk(V2, 0.5f, 0.5f), Mk(V1, 0.9f, 0.1f) });
				MD.CreateTriangle(PG, { Mk(V1, 0.9f, 0.1f), Mk(V2, 0.5f, 0.5f), Mk(V3, 0.5f, 0.9f) });
			});

		// Add a morph that shifts the 0.4 mm bevel vertex V2 by 1.8 mm (4.5x ratio on 0.4 mm edge, but < 3.5 mm absolute!)
		UMorphTarget* BevelShiftMT = NewObject<UMorphTarget>(BevelMesh.Get(), TEXT("MicroBevelShift"));
		{
			const FSkeletalMeshLODRenderData& LodRD = BevelMesh->GetResourceForRendering()->LODRenderData[0];
			const uint32 NumRV = LodRD.StaticVertexBuffers.PositionVertexBuffer.GetNumVertices();
			FMorphTargetLODModel& MLod = BevelShiftMT->GetMorphLODModels().AddDefaulted_GetRef();
			MLod.NumBaseMeshVerts = NumRV;
			MLod.SectionIndices.Add(0);
			for (uint32 rv = 0; rv < NumRV; ++rv)
			{
				const FVector3f P = LodRD.StaticVertexBuffers.PositionVertexBuffer.VertexPosition(rv);
				if (P.Z > 132.02f)
				{
					FMorphTargetDelta D;
					D.SourceIdx = rv;
					D.PositionDelta = FVector3f(0.0f, -0.05f, -0.18f); // 1.8 mm shift reversing tiny bevel triangle!
					D.TangentZDelta = FVector3f::ZeroVector;
					MLod.Vertices.Add(D);
				}
			}
			MLod.NumVertices = MLod.Vertices.Num();
		}
		SafeRegisterMorphTargetOnBuiltMesh(BevelMesh.Get(), BevelShiftMT);

		USkeletalMeshComponent* BevelComp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		BevelComp->SetSkeletalMesh(BevelMesh.Get());
		Scene.AddComponent(BevelComp, FTransform::Identity);
		BevelComp->SetMorphTarget(TEXT("MicroBevelShift"), 1.0f, false);
		BevelComp->RefreshBoneTransforms(nullptr);

		const FADOMeshValidationStamp BevelStamp = Sub->RunMeshDataOptics(
			BevelComp, FVector(0.0, 12.0, 131.0), FVector(0.0, 1.0, 0.0), 14.0f, TEXT(""),
			FVector::ZeroVector, FRotator::ZeroRotator, 35.0f, nullptr, 128);
		TestEqual(FString::Printf(TEXT("4a Authored 0.4mm 180-deg turn-back collar bevel does not false-fire folded tris (%s)"),
			*BevelStamp.SummaryLog), BevelStamp.GpuFoldedOrDegenerateTriangleCount, 0);
		TestTrue(FString::Printf(TEXT("4a Authored 0.4mm bevel 1.8mm shift does not false-fire 4.5x strain (maxStretch=%.2f)"),
			BevelStamp.GpuMaxEdgeStretchRatio), BevelStamp.GpuMaxEdgeStretchRatio < 2.2f);

		Scene.RemoveComponent(BevelComp);
	}

	// ============================================================================================================
	// 5. Upgrade #4: ADO_PhysicsAssetOptics — Garment-Scoped Bare-Foot/Plantar Exclusion, Axial Inter-Thigh
	//    Concavity Bridge Exemption & Multi-Bone Thigh->Calf Capsule Handoff Continuity
	// ============================================================================================================
	{
		// Build a two-legged lower-body + circular torso skin mesh with bare feet at Z = 0..8 cm and an inter-thigh groin valley at X = 0
		TStrongObjectPtr<USkeletalMesh> LegBodyMesh = BuildTubeMesh(
			TEXT("W4_LegBodySkin"), Skel.Get(), SkinMat.Get(), 20, 24,
			[](int32, int32, float ZF, float Ang)
			{
				// Circular upper torso R = 10.0 cm, Z = 108..134 cm (covered cleanly by spine_03 R=9.8 cm cylinder axis Z=108..134)
				return FVector3f(10.0f * FMath::Cos(Ang), 10.0f * FMath::Sin(Ang), FMath::Lerp(108.0f, 134.0f, ZF));
			},
			[&](int32, int32, const FVector3f&)
			{
				return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(SpineIdx, 1.0f) });
			},
			[&](FMeshDescription& MD, FSkeletalMeshAttributes& Attrs, FPolygonGroupID PG)
			{
				auto VPos = MD.GetVertexPositions();
				auto VSW = Attrs.GetVertexSkinWeights();
				auto IUV = Attrs.GetVertexInstanceUVs();

				// Add left (X=+9) and right (X=-9) leg cylinders from Z = 2 cm (foot/sole) up to Z = 92 cm (thigh/hip), radius 5.5 cm
				for (int32 side = 0; side < 2; ++side)
				{
					const float CX = (side == 0) ? 9.0f : -9.0f;
					constexpr int32 LRings = 20, LSegs = 16;
					TArray<FVertexID> LGrid;
					LGrid.SetNum((LRings + 1) * LSegs);
					for (int32 r = 0; r <= LRings; ++r)
					{
						const float Z = FMath::Lerp(2.0f, 92.0f, static_cast<float>(r) / LRings);
						int32 BIdx = (side == 0) ? ThighLIdx : ThighRIdx;
						if (Z < 12.0f) BIdx = (side == 0) ? FootLIdx : FootRIdx;
						else if (Z < 50.0f) BIdx = (side == 0) ? CalfLIdx : CalfRIdx;
						const auto LW = UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(BIdx, 1.0f) });
						for (int32 s = 0; s < LSegs; ++s)
						{
							const float Ang = (2.0f * PI * s) / LSegs;
							// Forefoot extends forward (+Y) at Z <= 8 cm outside ankle!
							const float FwdToe = (Z <= 8.0f && FMath::Sin(Ang) > 0.0f) ? 8.0f * FMath::Sin(Ang) : 0.0f;
							const FVertexID V = MD.CreateVertex();
							VPos[V] = FVector3f(CX + 5.5f * FMath::Cos(Ang), 5.5f * FMath::Sin(Ang) + FwdToe, Z);
							VSW.Set(V, LW);
							LGrid[r * LSegs + s] = V;
						}
					}
					for (int32 r = 0; r < LRings; ++r)
					{
						for (int32 s = 0; s < LSegs; ++s)
						{
							const int32 ns = (s + 1) % LSegs;
							auto Mk = [&](int32 Idx)
							{
								const FVertexInstanceID I = MD.CreateVertexInstance(LGrid[Idx]);
								IUV.Set(I, 0, FVector2f(0.5f, 0.5f));
								return I;
							};
							MD.CreateTriangle(PG, { Mk(r * LSegs + s), Mk((r + 1) * LSegs + ns), Mk(r * LSegs + ns) });
							MD.CreateTriangle(PG, { Mk(r * LSegs + s), Mk((r + 1) * LSegs + s), Mk((r + 1) * LSegs + ns) });
						}
					}
				}
			});

		// Tunic dress covering Z = 32..134 cm (bare feet/ankles below Z = 32 cm are outside garment reach!)
		TStrongObjectPtr<USkeletalMesh> AnkleGarment = BuildTubeMesh(
			TEXT("W4_GarmentScopeTunic"), Skel.Get(), ClothMat.Get(), 20, 24,
			[](int32, int32, float ZF, float Ang)
			{
				return FVector3f(15.5f * FMath::Cos(Ang), 12.5f * FMath::Sin(Ang), FMath::Lerp(32.0f, 134.0f, ZF));
			},
			[&](int32, int32, const FVector3f&)
			{
				return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(PelvisIdx, 1.0f) });
			});

		auto BuildLegPA = [&](const FString& Name, float ThighRadiusCm) -> TStrongObjectPtr<UPhysicsAsset>
		{
			TStrongObjectPtr<UPhysicsAsset> PA(NewObject<UPhysicsAsset>(
				GetTransientPackage(),
				MakeUniqueObjectName(GetTransientPackage(), UPhysicsAsset::StaticClass(), FName(*Name)),
				RF_Transient));

			auto AddCap = [&](FName BoneName, const FVector& LocalCenter, float Radius, float Length, const FRotator& Rot = FRotator::ZeroRotator)
			{
				USkeletalBodySetup* BS = NewObject<USkeletalBodySetup>(PA.Get(), NAME_None, RF_Transient);
				BS->BoneName = BoneName;
				FKSphylElem Cap;
				Cap.Center = LocalCenter;
				Cap.Rotation = Rot;
				Cap.Radius = Radius;
				Cap.Length = Length;
				BS->AggGeom.SphylElems.Add(Cap);
				PA->SkeletalBodySetups.Add(BS);
			};

			// Pelvis bridge capsule at Z=86 spanning X=-5..+5 across the inter-thigh groin valley (Pitch=90 deg rotates capsule Z axis onto X!
			// Radius=5.0 stays strictly inside thigh_l/thigh_r Y in [-5.5..+5.5] outer convex hull while bridging the X=0 groin gap!)
			AddCap(TEXT("pelvis"), FVector(0.0, 0.0, -6.0), 5.0f, 10.0f, FRotator(90.0f, 0.0f, 0.0f));
			// Spine capsule spans Z = 98.2..143.8 cm strictly inside the Z = 98..144 cm R=10 cm upper torso
			AddCap(TEXT("spine_03"), FVector(0.0, 0.0, 1.0), 9.8f, 26.0f);
			// Smooth thigh -> calf -> ankle capsule handoff (leaving bare forefoot toes at Y=+13.5 cm & Z=2..8 cm outside garment reach!)
			AddCap(TEXT("thigh_l"), FVector(0.0, 0.0, -16.0), ThighRadiusCm, 40.0f);
			AddCap(TEXT("calf_l"), FVector(0.0, 0.0, -14.0), 5.3f, 36.0f);
			AddCap(TEXT("foot_l"), FVector(0.0, 0.0, 2.0), 5.2f, 12.0f);
			AddCap(TEXT("thigh_r"), FVector(0.0, 0.0, -16.0), 5.3f, 40.0f);
			AddCap(TEXT("calf_r"), FVector(0.0, 0.0, -14.0), 5.3f, 36.0f);
			AddCap(TEXT("foot_r"), FVector(0.0, 0.0, 2.0), 5.2f, 12.0f);
			PA->UpdateBodySetupIndexMap();
			PA->UpdateBoundsBodiesArray();
			return PA;
		};

		TStrongObjectPtr<UPhysicsAsset> CleanGarmentPA = BuildLegPA(TEXT("W4_CleanGarmentPA"), 5.3f);
		const FADOPhysicsAssetOpticsReport ScopedCleanPA = Sub->AuditPhysicsAssetColliders(
			LegBodyMesh.Get(), CleanGarmentPA.Get(), nullptr, nullptr, 0, 2,
			15.0f, 20.0f, 18.0f, 35.0f, TEXT(""), 256, AnkleGarment.Get(), 0.40f);
		TestTrue(FString::Printf(TEXT("5a Garment-scoped PA exempts groin concavity bridge & out-of-garment bare feet (%s)"),
			*ScopedCleanPA.SummaryLog), ScopedCleanPA.bPassed);
		TestTrue(FString::Printf(TEXT("5a ConcavityBridgeExemptSampleCount > 0 (actual %d) & OutOfGarmentExcludedSkinVertexCount > 0 (actual %d)"),
			ScopedCleanPA.ConcavityBridgeExemptSampleCount, ScopedCleanPA.OutOfGarmentExcludedSkinVertexCount),
			ScopedCleanPA.ConcavityBridgeExemptSampleCount > 0 && ScopedCleanPA.OutOfGarmentExcludedSkinVertexCount > 0);
		TestEqual(TEXT("5a StepCliffCount == 0 across smooth thigh->calf handoff"), ScopedCleanPA.StepCliffCount, 0);

		// 5b: True convex thigh overshoot (Radius = 8.4 cm vs 5.5 cm thigh skin -> +29 mm outward bulge!) still fails!
		TStrongObjectPtr<UPhysicsAsset> OvershootPA = BuildLegPA(TEXT("W4_OvershootLegPA"), 8.4f);
		const FADOPhysicsAssetOpticsReport ScopedBadPA = Sub->AuditPhysicsAssetColliders(
			LegBodyMesh.Get(), OvershootPA.Get(), nullptr, nullptr, 0, 2,
			15.0f, 20.0f, 18.0f, 35.0f, TEXT(""), 256, AnkleGarment.Get(), 0.40f);
		TestFalse(TEXT("5b +29mm outward convex thigh bulge fails even with garment scope"), ScopedBadPA.bPassed);

		// 5c: Diagonal 45-deg anterolateral spine_03 bulge sitting inside 2D AABB [-10..10]x[-10..10] yet +24mm outside R=10cm circular 2D convex hull fails!
		TStrongObjectPtr<UPhysicsAsset> DiagCornerPA = BuildLegPA(TEXT("W4_DiagCornerPA"), 5.3f);
		{
			USkeletalBodySetup* DiagBS = NewObject<USkeletalBodySetup>(DiagCornerPA.Get(), NAME_None, RF_Transient);
			DiagBS->BoneName = TEXT("spine_03");
			FKSphereElem DiagSph;
			DiagSph.Center = FVector(6.2, 6.2, 1.0); // (8.83, 8.83) diagonal corner = 12.48 cm > 10.0 cm skin circle, while |X|,|Y| < 9.5 cm AABB!
			DiagSph.Radius = 3.7f;
			DiagBS->AggGeom.SphereElems.Add(DiagSph);
			DiagCornerPA->SkeletalBodySetups.Add(DiagBS);
			DiagCornerPA->UpdateBodySetupIndexMap();
			DiagCornerPA->UpdateBoundsBodiesArray();
		}
		const FADOPhysicsAssetOpticsReport DiagCornerRep = Sub->AuditPhysicsAssetColliders(
			LegBodyMesh.Get(), DiagCornerPA.Get(), nullptr, nullptr, 0, 2,
			15.0f, 20.0f, 18.0f, 35.0f, TEXT(""), 256, AnkleGarment.Get(), 0.40f);
		TestFalse(FString::Printf(TEXT("5c Diagonal 45-deg spine_03 corner bulge outside 2D convex hull fails (%s)"),
			*DiagCornerRep.SummaryLog), DiagCornerRep.bPassed);
		TestTrue(TEXT("5c Diagonal corner bulge flags COLLIDER_SKIN_OVERSHOOT_BULGE"),
			DiagCornerRep.FailureCodes.Contains(TEXT("COLLIDER_SKIN_OVERSHOOT_BULGE")));
		TestTrue(TEXT("5b Flags COLLIDER_SKIN_OVERSHOOT_BULGE"),
			ScopedBadPA.FailureCodes.Contains(TEXT("COLLIDER_SKIN_OVERSHOOT_BULGE")));
	}

	// ============================================================================================================
	// 6. New Lens #1: RunMorphExpansionClothTransientOptics (ADO_ClothMorphTransientOptics)
	// ============================================================================================================
	{
		// 6a: Fail-closed invalid inputs
		const FADOClothMorphTransientReport NullMorphRep = Sub->RunMorphExpansionClothTransientOptics(nullptr, nullptr);
		TestFalse(TEXT("6a Null targets fail closed"), NullMorphRep.bPassed);
		TestEqual(TEXT("6a FailureCode == CLOTH_MORPH_INVALID_INPUT"), NullMorphRep.FailureCode, FString(TEXT("CLOTH_MORPH_INVALID_INPUT")));

		// Base body cylinder (Y = 10 cm front chest at Z = 112..132 cm) + BustExtraLarge morph expanding +8.8 cm (+88 mm) to Y = 18.8 cm!
		TStrongObjectPtr<USkeletalMesh> MorphBodyMesh = BuildTubeMesh(
			TEXT("W4_MorphBody"), Skel.Get(), SkinMat.Get(), 28, 36,
			[](int32, int32, float ZF, float Ang)
			{
				return FVector3f(13.5f * FMath::Cos(Ang), 10.0f * FMath::Sin(Ang), FMath::Lerp(60.0f, 138.0f, ZF));
			},
			[&](int32, int32, const FVector3f& P)
			{
				return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight((P.Z >= 102.0f) ? SpineIdx : PelvisIdx, 1.0f) });
			});

		UMorphTarget* BustXL = NewObject<UMorphTarget>(MorphBodyMesh.Get(), TEXT("BustExtraLarge"));
		{
			const FSkeletalMeshLODRenderData& LodRD = MorphBodyMesh->GetResourceForRendering()->LODRenderData[0];
			const uint32 NumRV = LodRD.StaticVertexBuffers.PositionVertexBuffer.GetNumVertices();
			FMorphTargetLODModel& MLod = BustXL->GetMorphLODModels().AddDefaulted_GetRef();
			MLod.NumBaseMeshVerts = NumRV;
			MLod.SectionIndices.Add(0);
			for (uint32 rv = 0; rv < NumRV; ++rv)
			{
				const FVector3f P = LodRD.StaticVertexBuffers.PositionVertexBuffer.VertexPosition(rv);
				if (P.Y > 1.0f && P.Z >= 110.0f && P.Z <= 134.0f)
				{
					const float Dz = (P.Z - 122.0f) / 6.2f;
					const float DxL = (P.X - 6.5f) / 4.2f;
					const float DxR = (P.X + 6.5f) / 4.2f;
					const float GainY = 8.8f * (FMath::Exp(-0.5f * (DxL * DxL + Dz * Dz)) + FMath::Exp(-0.5f * (DxR * DxR + Dz * Dz)));
					if (GainY > 0.02f)
					{
						FMorphTargetDelta D;
						D.SourceIdx = rv;
						D.PositionDelta = FVector3f(0.0f, GainY, 0.0f);
						D.TangentZDelta = FVector3f::ZeroVector;
						MLod.Vertices.Add(D);
					}
				}
			}
			MLod.NumVertices = MLod.Vertices.Num();
		}
		SafeRegisterMorphTargetOnBuiltMesh(MorphBodyMesh.Get(), BustXL);

		// Expanded breast collider PA: spheres centered at (X = +-6.5, Y = 15.8, Z = 122), Radius = 4.2 cm -> outer Y = 20.0 cm!
		TStrongObjectPtr<UPhysicsAsset> ExpandedBustPA(NewObject<UPhysicsAsset>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UPhysicsAsset::StaticClass(), TEXT("W4_ExpandedBustPA")),
			RF_Transient));
		{
			USkeletalBodySetup* BS = NewObject<USkeletalBodySetup>(ExpandedBustPA.Get(), NAME_None, RF_Transient);
			BS->BoneName = TEXT("spine_03"); // at (0, 0, 120)
			FKSphereElem SphL; SphL.Center = FVector(6.5, 15.8, 2.0); SphL.Radius = 4.2f;
			FKSphereElem SphR; SphR.Center = FVector(-6.5, 15.8, 2.0); SphR.Radius = 4.2f;
			BS->AggGeom.SphereElems.Add(SphL);
			BS->AggGeom.SphereElems.Add(SphR);
			ExpandedBustPA->SkeletalBodySetups.Add(BS);
			ExpandedBustPA->UpdateBodySetupIndexMap();
			ExpandedBustPA->UpdateBoundsBodiesArray();
		}

		// Clothless check -> CLOTH_MORPH_NO_CLOTH_DATA
		const FADOClothMorphTransientReport NoClothMorphRep = Sub->RunMorphExpansionClothTransientOptics(
			MorphBodyMesh.Get(), MorphBodyMesh.Get(), ExpandedBustPA.Get(), TEXT("BustExtraLarge"));
		TestEqual(TEXT("6a Clothless mesh returns CLOTH_MORPH_NO_CLOTH_DATA"),
			NoClothMorphRep.FailureCode, FString(TEXT("CLOTH_MORPH_NO_CLOTH_DATA")));

		UClass* ChaosCfgClass = FindObject<UClass>(nullptr, TEXT("/Script/ChaosCloth.ChaosClothConfig"));
		UClass* ChaosSharedCfgClass = FindObject<UClass>(nullptr, TEXT("/Script/ChaosCloth.ChaosClothSharedSimConfig"));
		auto BuildBustClothDress = [&](const FString& Name, float ChestMaxDistanceCm, float TetherScaleVal) -> TStrongObjectPtr<USkeletalMesh>
		{
			TStrongObjectPtr<USkeletalMesh> Dress = BuildTubeMesh(
				Name, Skel.Get(), ClothMat.Get(), 24, 32,
				[](int32, int32, float ZF, float Ang)
				{
					return FVector3f(14.3f * FMath::Cos(Ang), 10.8f * FMath::Sin(Ang), FMath::Lerp(62.0f, 136.0f, ZF));
				},
				[&](int32, int32, const FVector3f& P)
				{
					return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight((P.Z >= 102.0f) ? SpineIdx : PelvisIdx, 1.0f) });
				});

			UClothingAssetCommon* CA = NewObject<UClothingAssetCommon>(Dress.Get(), FName(*(Name + TEXT("_CA"))), RF_Transient);
			if (FStructProperty* GuidProp = FindFProperty<FStructProperty>(CA->GetClass(), TEXT("AssetGuid")))
			{
				const FGuid NewGuid = FGuid::NewGuid();
				GuidProp->CopyCompleteValue_InContainer(CA, &NewGuid);
			}
			CA->UsedBoneNames = { TEXT("clavicle_l"), TEXT("spine_03"), TEXT("pelvis") };
			CA->UsedBoneIndices = { ClavLIdx, SpineIdx, PelvisIdx };
			if (ChaosCfgClass)
			{
				UClothConfigBase* Cfg = reinterpret_cast<UClothConfigBase*>(NewObject<UObject>(CA, ChaosCfgClass, ChaosCfgClass->GetFName(), RF_Transient));
				SetReflectedFloat(reinterpret_cast<UObject*>(Cfg), TEXT("CollisionThickness"), 0.50f);
				SetReflectedWeightedValue(reinterpret_cast<UObject*>(Cfg), TEXT("TetherStiffness"), 0.85f, 0.85f);
				SetReflectedWeightedValue(reinterpret_cast<UObject*>(Cfg), TEXT("TetherScale"), TetherScaleVal, TetherScaleVal);
				CA->ClothConfigs.Add(ChaosCfgClass->GetFName(), Cfg);
			}
			if (ChaosSharedCfgClass)
			{
				UClothConfigBase* SharedCfg = reinterpret_cast<UClothConfigBase*>(NewObject<UObject>(CA, ChaosSharedCfgClass, ChaosSharedCfgClass->GetFName(), RF_Transient));
				CA->ClothConfigs.Add(ChaosSharedCfgClass->GetFName(), SharedCfg);
			}

			FClothLODDataCommon& CLod = CA->LodData.AddDefaulted_GetRef();
			FClothPhysicalMeshData& Phys = CLod.PhysicalMeshData;
			constexpr int32 Rings = 24, Segs = 32;
			TArray<float> MaxDist;
			TArray<float> TetherScaleWeights;
			for (int32 r = 0; r <= Rings; ++r)
			{
				const float Z = FMath::Lerp(62.0f, 136.0f, static_cast<float>(r) / Rings);
				for (int32 s = 0; s < Segs; ++s)
				{
					const float Ang = (2.0f * PI * s) / Segs;
					const FVector3f N(FMath::Cos(Ang), FMath::Sin(Ang), 0.0f);
					Phys.Vertices.Add(FVector3f(14.3f * N.X, 10.8f * N.Y, Z));
					Phys.Normals.Add(N);
					FClothVertBoneData BD;
					BD.NumInfluences = 1;
					BD.BoneIndices[0] = (r == Rings) ? 0 : ((Z >= 102.0f) ? 1 : 2);
					BD.BoneWeights[0] = 1.0f;
					Phys.BoneData.Add(BD);
					MaxDist.Add((r == Rings) ? 0.0f : ChestMaxDistanceCm);
					TetherScaleWeights.Add(ChaosCfgClass ? 1.0f : TetherScaleVal);
				}
			}
			for (int32 r = 0; r < Rings; ++r)
			{
				for (int32 s = 0; s < Segs; ++s)
				{
					const int32 ns = (s + 1) % Segs;
					const uint32 A = r * Segs + s, B = r * Segs + ns, C = (r + 1) * Segs + ns, D = (r + 1) * Segs + s;
					Phys.Indices.Append({ A, C, B, A, D, C });
				}
			}
			Phys.AddWeightMap(EWeightMapTargetCommon::MaxDistance).Values = MoveTemp(MaxDist);
			const uint8 TetherScaleTargetId = static_cast<uint8>(static_cast<uint8>(EWeightMapTargetCommon::FirstUserTarget) + 1);
			Phys.AddWeightMap(TetherScaleTargetId).Values = MoveTemp(TetherScaleWeights);

			TArray<TTuple<int32, int32, float>>& TB = Phys.GeodesicTethers.Tethers.AddDefaulted_GetRef();
			for (int32 r = 0; r < Rings; ++r)
			{
				for (int32 s = 0; s < Segs; ++s)
				{
					const int32 Dyn = r * Segs + s, Anc = Rings * Segs + s;
					TB.Emplace(Anc, Dyn, FVector3f::Dist(Phys.Vertices[Anc], Phys.Vertices[Dyn]));
				}
			}
			Dress->AddClothingAsset(CA);
			{
				FScopedSkeletalMeshPostEditChange ScopedPostEdit(Dress.Get());
				const bool bBound = CA->BindToSkeletalMesh(Dress.Get(), 0, 0, 0);
				if (bBound && Dress->GetImportedModel() && Dress->GetImportedModel()->LODModels.Num() > 0 &&
					Dress->GetImportedModel()->LODModels[0].Sections.Num() > 0)
				{
					FSkeletalMeshLODModel& Lod0 = Dress->GetImportedModel()->LODModels[0];
					const FSkelMeshSection& Sec0 = Lod0.Sections[0];
					FSkelMeshSourceSectionUserData& UserData = Lod0.UserSectionsData.FindOrAdd(Sec0.OriginalDataSectionIndex);
					UserData.CorrespondClothAssetIndex = Sec0.CorrespondClothAssetIndex;
					UserData.ClothingData = Sec0.ClothingData;
				}
			}
			FAssetCompilingManager::Get().FinishAllCompilation();
			return Dress;
		};

		// 6b: Clean MaxDistance = 22 cm (clears sphere center Y=15.8 & outer Y=20.0 from AnimP Y=10.8) + TetherScale = 1.48!
		TStrongObjectPtr<USkeletalMesh> CleanBustDress = BuildBustClothDress(TEXT("W4_CleanBustDress"), 22.0f, 1.48f);
		const FString MorphCleanPng384 = TempDir / TEXT("w4_morph_clean_384.png");
		const FString MorphCleanPng256 = TempDir / TEXT("w4_morph_clean_256.png");
		const FADOClothMorphTransientReport CleanMorphRep = Sub->RunMorphExpansionClothTransientOptics(
			MorphBodyMesh.Get(), CleanBustDress.Get(), ExpandedBustPA.Get(),
			TEXT("BustExtraLarge"), 0.0f, 1.0f, 0, 24, 0.0833f, 0.40f, 120.0f, 0.5f, true, MorphCleanPng384, 384);
		Sub->RunMorphExpansionClothTransientOptics(
			MorphBodyMesh.Get(), CleanBustDress.Get(), ExpandedBustPA.Get(),
			TEXT("BustExtraLarge"), 0.0f, 1.0f, 0, 24, 0.0833f, 0.40f, 120.0f, 0.5f, true, MorphCleanPng256, 256);

		TestTrue(FString::Printf(TEXT("6b Clean MaxDistance=22cm + TetherScale=1.48 passes (%s)"), *CleanMorphRep.SummaryLog),
			CleanMorphRep.bPassed);
		// Analytical projection of +8.8 cm Y morph onto ellipse normal at X=+-6.5 (Rx=13.5, Ry=10.0 -> cos(23 deg)*88 = 80.9 mm)
		TestTrue(FString::Printf(TEXT("6b Analytical PeakMorphOutwardExpansionMm in [78, 86] mm (actual %.1f mm)"),
			CleanMorphRep.PeakMorphOutwardExpansionMm),
			CleanMorphRep.PeakMorphOutwardExpansionMm >= 78.0f && CleanMorphRep.PeakMorphOutwardExpansionMm <= 86.0f);
		TestEqual(TEXT("6b SphereCenterInversionVertexCount == 0"), CleanMorphRep.SphereCenterInversionVertexCount, 0);
		TestEqual(TEXT("6b MaxDistanceSkinChokeVertexCount == 0"), CleanMorphRep.MaxDistanceSkinChokeVertexCount, 0);
		TestTrue(TEXT("6b 384px & 256px 4-panel PNG strips written"),
			IFileManager::Get().FileSize(*MorphCleanPng384) > 4096 && IFileManager::Get().FileSize(*MorphCleanPng256) > 2048);
		CopyStripIfRequested(MorphCleanPng384, KeepDir, TEXT("01_morph_transient_clean_384.png"));
		CopyStripIfRequested(MorphCleanPng256, KeepDir, TEXT("02_morph_transient_clean_256.png"));

		// 6c: Choked MaxDistance = 3.8 cm (AnimP Y=10.8 + 3.8 = 14.6 < SphereCenter Y=15.8 -> Volcano Crater inversion!)
		//     + TetherScale = 1.00 (chokes 1.15x+ meridian arc!) + ColliderRampSubsteps = 2 (4.4 cm/step > 0.45 cm limit!)
		TStrongObjectPtr<USkeletalMesh> ChokedBustDress = BuildBustClothDress(TEXT("W4_ChokedBustDress"), 3.8f, 1.00f);
		const FString MorphFailPng384 = TempDir / TEXT("w4_morph_choked_384.png");
		const FADOClothMorphTransientReport ChokedMorphRep = Sub->RunMorphExpansionClothTransientOptics(
			MorphBodyMesh.Get(), ChokedBustDress.Get(), ExpandedBustPA.Get(),
			TEXT("BustExtraLarge"), 0.0f, 1.0f, 0, /*ColliderRampSubsteps=*/2,
			0.0833f, 0.40f, 120.0f, 0.5f, true, MorphFailPng384, 384);
		CopyStripIfRequested(MorphFailPng384, KeepDir, TEXT("03_morph_transient_choked_384.png"));

		TestFalse(FString::Printf(TEXT("6c Choked MaxDistance=3.8cm + TetherScale=1.00 + 2-substep ramp fails (%s)"),
			*ChokedMorphRep.SummaryLog), ChokedMorphRep.bPassed);
		TestTrue(FString::Printf(TEXT("6c Flags CLOTH_MAXDISTANCE_BEHIND_EXPANDED_COLLIDER_CENTER (inv=%d, shortfall=%.1fmm)"),
			ChokedMorphRep.SphereCenterInversionVertexCount, ChokedMorphRep.WorstMaxDistanceShortfallMm),
			ChokedMorphRep.SphereCenterInversionVertexCount >= 2 &&
			ChokedMorphRep.FailureCodes.Contains(TEXT("CLOTH_MAXDISTANCE_BEHIND_EXPANDED_COLLIDER_CENTER")));
		TestTrue(FString::Printf(TEXT("6c Flags CLOTH_TETHER_CHOKES_MORPH_EXPANSION (reqArc=%.2f vs avail=%.2f)"),
			ChokedMorphRep.RequiredMeridianArcRatio, ChokedMorphRep.AvailableTetherScaleMax),
			ChokedMorphRep.RequiredMeridianArcRatio > 1.08f &&
			ChokedMorphRep.FailureCodes.Contains(TEXT("CLOTH_TETHER_CHOKES_MORPH_EXPANSION")));
		TestTrue(FString::Printf(TEXT("6c Flags CLOTH_COLLIDER_RAMP_TUNNELING_SPEED (step=%.2fcm, minReq=%d)"),
			ChokedMorphRep.EvaluatedSurfaceStepPerSubstepCm, ChokedMorphRep.MinRequiredAntiTunnelSubsteps),
			ChokedMorphRep.MinRequiredAntiTunnelSubsteps >= 15 &&
			ChokedMorphRep.FailureCodes.Contains(TEXT("CLOTH_COLLIDER_RAMP_TUNNELING_SPEED")));

		// 6d: Skin-only MaxDistance choke (no expanded collider override -> SphereCenterInversion == 0) emits CLOTH_MAXDISTANCE_CHOKES_MORPH_EXPANSION
		const FADOClothMorphTransientReport SkinOnlyChokeRep = Sub->RunMorphExpansionClothTransientOptics(
			MorphBodyMesh.Get(), ChokedBustDress.Get(), nullptr, TEXT("BustExtraLarge"));
		TestFalse(TEXT("6d Skin-only MaxDistance choke fails"), SkinOnlyChokeRep.bPassed);
		TestEqual(TEXT("6d SphereCenterInversionVertexCount == 0 without expanded collider"), SkinOnlyChokeRep.SphereCenterInversionVertexCount, 0);
		TestEqual(TEXT("6d Emits CLOTH_MAXDISTANCE_CHOKES_MORPH_EXPANSION instead of collider-center code"),
			SkinOnlyChokeRep.FailureCode, FString(TEXT("CLOTH_MAXDISTANCE_CHOKES_MORPH_EXPANSION")));

		// Also verify component morph curve AND evaluated MorphTargetWeights restoration (even when bEnableAnimation == false!)
		USkeletalMeshComponent* LiveBodyComp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		LiveBodyComp->SetSkeletalMesh(MorphBodyMesh.Get());
		LiveBodyComp->bEnableAnimation = false;
		Scene.AddComponent(LiveBodyComp, FTransform::Identity);
		LiveBodyComp->SetMorphTarget(TEXT("BustExtraLarge"), 0.25f, false);

		USkeletalMeshComponent* LiveDressComp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		LiveDressComp->SetSkeletalMesh(CleanBustDress.Get());
		Scene.AddComponent(LiveDressComp, FTransform::Identity);

		const bool bPrevWorldSim = Scene.GetWorld() ? Scene.GetWorld()->bShouldSimulatePhysics : false;
		if (Scene.GetWorld())
		{
			Scene.GetWorld()->bShouldSimulatePhysics = false;
		}
		LiveDressComp->SetUpdateClothInEditor(false);

		const FADOClothMorphTransientReport LiveMorphRep = Sub->RunMorphExpansionClothTransientOptics(
			LiveBodyComp, LiveDressComp, ExpandedBustPA.Get(),
			TEXT("BustExtraLarge"), 0.0f, 1.0f, 0, 0, 0.05f, 0.20f, 120.0f, 0.5f, /*bRestoreStateOnExit=*/true);
		if (Scene.GetWorld())
		{
			Scene.GetWorld()->bShouldSimulatePhysics = bPrevWorldSim;
		}
		TestTrue(TEXT("6c Editor world (bShouldSimulatePhysics=false) ran live 120 Hz cloth transient via SetUpdateClothInEditor"),
			LiveMorphRep.bRanLiveTransientSimulation);
		TestFalse(TEXT("6c GetUpdateClothInEditor restored to false and transient Editor cloth actors released on exit"),
			LiveDressComp->GetUpdateClothInEditor() || LiveDressComp->GetClothingSimulationInteractor() != nullptr);
		TestTrue(TEXT("6c Live component morph curve restored to 0.25 on exit"),
			FMath::IsNearlyEqual(LiveBodyComp->GetMorphTarget(TEXT("BustExtraLarge")), 0.25f, 0.01f));
		TestTrue(TEXT("6c Evaluated MorphTargetWeights[0] restored to 0.25 even with bEnableAnimation == false"),
			LiveBodyComp->MorphTargetWeights.Num() > 0 &&
			FMath::IsNearlyEqual(LiveBodyComp->MorphTargetWeights[0], 0.25f, 0.01f));

		Scene.RemoveComponent(LiveDressComp);
		Scene.RemoveComponent(LiveBodyComp);

		// 6e: Full-body morph where BOTH torso (+1.8 cm) AND an adjacent arm across a 1.7 cm open-air armpit gap (+2.5 cm out to X=27.5 cm)
		//     expand simultaneously — lateral torso rays must stop at the free-space torso exit (X=15.3 cm) instead of jumping to the morphed arm!
		TStrongObjectPtr<USkeletalMesh> FullBodyArmMesh = BuildTubeMesh(
			TEXT("W4_FullBodyWithArm"), Skel.Get(), SkinMat.Get(), 24, 32,
			[](int32, int32, float ZF, float Ang)
			{
				return FVector3f(13.5f * FMath::Cos(Ang), 10.0f * FMath::Sin(Ang), FMath::Lerp(60.0f, 138.0f, ZF));
			},
			[&](int32, int32, const FVector3f& P)
			{
				return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight((P.Z >= 102.0f) ? SpineIdx : PelvisIdx, 1.0f) });
			},
			[&](FMeshDescription& MD, FSkeletalMeshAttributes& Attrs, FPolygonGroupID PG)
			{
				auto VPos = MD.GetVertexPositions();
				auto VSW = Attrs.GetVertexSkinWeights();
				auto IUV = Attrs.GetVertexInstanceUVs();
				const auto AW = UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(SpineIdx, 1.0f) });
				constexpr int32 ARings = 16, ASegs = 16;
				TArray<FVertexID> AGrid;
				AGrid.SetNum((ARings + 1) * ASegs);
				for (int32 r = 0; r <= ARings; ++r)
				{
					const float Z = (r == ARings) ? 138.0f : ((r == ARings - 1) ? 134.75f : FMath::Lerp(96.0f, 131.5f, static_cast<float>(r) / (ARings - 2)));
					for (int32 s = 0; s < ASegs; ++s)
					{
						const float Ang = (2.0f * PI * s) / ASegs;
						const FVertexID V = MD.CreateVertex();
						// Arm cylinder centered at X = +23.0 cm, radius 4.0 cm -> base X = [19.0, 27.0] cm across armpit from X = 13.5 cm torso
						VPos[V] = FVector3f(23.0f + 4.0f * FMath::Cos(Ang), 4.0f * FMath::Sin(Ang), Z);
						VSW.Set(V, AW);
						AGrid[r * ASegs + s] = V;
					}
				}
				auto MkArmInst = [&](FVertexID VId)
				{
					const FVertexInstanceID I = MD.CreateVertexInstance(VId);
					IUV.Set(I, 0, FVector2f(0.5f, 0.5f));
					return I;
				};
				for (int32 r = 0; r < ARings; ++r)
				{
					for (int32 s = 0; s < ASegs; ++s)
					{
						const int32 ns = (s + 1) % ASegs;
						MD.CreateTriangle(PG, { MkArmInst(AGrid[r * ASegs + s]), MkArmInst(AGrid[(r + 1) * ASegs + ns]), MkArmInst(AGrid[r * ASegs + ns]) });
						MD.CreateTriangle(PG, { MkArmInst(AGrid[r * ASegs + s]), MkArmInst(AGrid[(r + 1) * ASegs + s]), MkArmInst(AGrid[(r + 1) * ASegs + ns]) });
					}
				}

				// Weld an axillary shoulder bridge (Z = 134.75..138.00 cm) between lateral torso rings 23..24 and upper-inner arm
				// rings 15..16 so torso + arm form a single connected manifold component (exercising geodesic axillary U-turn rejection!).
				const float BridgeZs[2] = { 134.75f, 138.00f };
				const int32 TorsoSegs[3] = { 31, 0, 1 };
				const int32 ArmSegs[3] = { 9, 8, 7 }; // Ang = 202.5, 180, 157.5 deg (inner arm facing torso!)
				FVertexID BGrid[2][4][3];
				for (int32 bz = 0; bz < 2; ++bz)
				{
					for (int32 bx = 0; bx <= 3; ++bx)
					{
						const float Alpha = static_cast<float>(bx) / 3.0f;
						for (int32 by = 0; by < 3; ++by)
						{
							const float TAng = (2.0f * PI * TorsoSegs[by]) / 32.0f;
							const float AAng = (2.0f * PI * ArmSegs[by]) / static_cast<float>(ASegs);
							const FVector3f TP(13.5f * FMath::Cos(TAng), 10.0f * FMath::Sin(TAng), BridgeZs[bz]);
							const FVector3f AP(23.0f + 4.0f * FMath::Cos(AAng), 4.0f * FMath::Sin(AAng), BridgeZs[bz]);
							const FVertexID V = MD.CreateVertex();
							VPos[V] = FMath::Lerp(TP, AP, Alpha);
							VSW.Set(V, AW);
							BGrid[bz][bx][by] = V;
						}
					}
				}
				for (int32 bx = 0; bx < 3; ++bx)
				{
					for (int32 by = 0; by < 2; ++by)
					{
						// Front/back/bottom walls of connected shoulder/axillary bridge (axillary vault ceiling at Z = 134.75 cm)
						MD.CreateTriangle(PG, { MkArmInst(BGrid[0][bx][by]), MkArmInst(BGrid[1][bx + 1][by]), MkArmInst(BGrid[0][bx + 1][by]) });
						MD.CreateTriangle(PG, { MkArmInst(BGrid[0][bx][by]), MkArmInst(BGrid[1][bx][by]), MkArmInst(BGrid[1][bx + 1][by]) });
						MD.CreateTriangle(PG, { MkArmInst(BGrid[0][bx][by + 1]), MkArmInst(BGrid[0][bx + 1][by + 1]), MkArmInst(BGrid[1][bx + 1][by + 1]) });
						MD.CreateTriangle(PG, { MkArmInst(BGrid[0][bx][by + 1]), MkArmInst(BGrid[1][bx + 1][by + 1]), MkArmInst(BGrid[1][bx][by + 1]) });
						MD.CreateTriangle(PG, { MkArmInst(BGrid[0][bx][by]), MkArmInst(BGrid[0][bx + 1][by]), MkArmInst(BGrid[0][bx + 1][by + 1]) });
						MD.CreateTriangle(PG, { MkArmInst(BGrid[0][bx][by]), MkArmInst(BGrid[0][bx + 1][by + 1]), MkArmInst(BGrid[0][bx][by + 1]) });
					}
				}
			});

		UMorphTarget* FullBodyHeavyMT = NewObject<UMorphTarget>(FullBodyArmMesh.Get(), TEXT("FullBodyHeavy"));
		{
			const FSkeletalMeshLODRenderData& LodRD = FullBodyArmMesh->GetResourceForRendering()->LODRenderData[0];
			const uint32 NumRV = LodRD.StaticVertexBuffers.PositionVertexBuffer.GetNumVertices();
			FMorphTargetLODModel& MLod = FullBodyHeavyMT->GetMorphLODModels().AddDefaulted_GetRef();
			MLod.NumBaseMeshVerts = NumRV;
			MLod.SectionIndices.Add(0);
			for (uint32 rv = 0; rv < NumRV; ++rv)
			{
				const FVector3f P = LodRD.StaticVertexBuffers.PositionVertexBuffer.VertexPosition(rv);
				FMorphTargetDelta D;
				D.SourceIdx = rv;
				D.TangentZDelta = FVector3f::ZeroVector;
				if (P.X > 18.0f && P.Z < 133.5f)
				{
					// Connected arm below shoulder vault also morphs outward by +2.0 cm radially (morphed arm spans X = [17.0, 29.0] cm!)
					const FVector2f ArmDir = FVector2f(P.X - 23.0f, P.Y).GetSafeNormal();
					D.PositionDelta = FVector3f(ArmDir.X * 2.0f, ArmDir.Y * 2.0f, 0.0f);
					MLod.Vertices.Add(D);
				}
				else if (P.Z >= 108.0f && P.Z <= 132.0f)
				{
					// Torso expands radially by +1.8 cm (lateral torso reaches X = 15.3 cm, leaving 1.7 cm open air before morphed inner arm X = 17.0 cm)
					const FVector2f TorsoDir = FVector2f(P.X / 13.5f, P.Y / 10.0f).GetSafeNormal();
					D.PositionDelta = FVector3f(TorsoDir.X * 1.8f, TorsoDir.Y * 1.8f, 0.0f);
					MLod.Vertices.Add(D);
				}
			}
			MLod.NumVertices = MLod.Vertices.Num();
		}
		SafeRegisterMorphTargetOnBuiltMesh(FullBodyArmMesh.Get(), FullBodyHeavyMT);

		TStrongObjectPtr<USkeletalMesh> ModerateTorsoDress = BuildBustClothDress(TEXT("W4_ModerateTorsoDress"), 3.2f, 1.25f);
		const FADOClothMorphTransientReport FullBodyArmRep = Sub->RunMorphExpansionClothTransientOptics(
			FullBodyArmMesh.Get(), ModerateTorsoDress.Get(), nullptr, TEXT("FullBodyHeavy"));
		TestTrue(FString::Printf(TEXT("6e Full-body morph stops at torso exit without jumping across armpit air gap to morphed arm (%s)"),
			*FullBodyArmRep.SummaryLog), FullBodyArmRep.bPassed && FullBodyArmRep.MaxDistanceSkinChokeVertexCount == 0);
		TestTrue(FString::Printf(TEXT("6e PeakMorphOutwardExpansionMm measures +18 mm torso expansion rather than 130+ mm outer arm (actual %.1f mm)"),
			FullBodyArmRep.PeakMorphOutwardExpansionMm),
			FullBodyArmRep.PeakMorphOutwardExpansionMm >= 15.0f && FullBodyArmRep.PeakMorphOutwardExpansionMm <= 22.0f);

		// 6f: Pure vertical (-Z) ptosis breast droop where every morphed vertex moves 100% tangentially (PositionDelta.Y == 0.0f!)
		//     sliding an upper bust contour (Y=15.4 cm at Z=127 cm) downward onto the underbust (Z=119 cm, base Y=10.2 cm -> +50 mm outward shift!)
		TStrongObjectPtr<USkeletalMesh> PtosisBodyMesh = BuildTubeMesh(
			TEXT("W4_PtosisDroopBody"), Skel.Get(), SkinMat.Get(), 32, 32,
			[](int32, int32, float ZF, float Ang)
			{
				const float Z = FMath::Lerp(60.0f, 138.0f, ZF);
				const float SinA = FMath::Sin(Ang);
				float ExtraBustY = 0.0f;
				if (SinA > 0.15f)
				{
					const float Dz = (Z - 127.0f) / 3.2f;
					ExtraBustY = 5.4f * FMath::Pow(SinA, 2.0f) * FMath::Exp(-0.5f * Dz * Dz);
				}
				return FVector3f(13.5f * FMath::Cos(Ang), 10.0f * SinA + ExtraBustY, Z);
			},
			[&](int32, int32, const FVector3f& P)
			{
				return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight((P.Z >= 102.0f) ? SpineIdx : PelvisIdx, 1.0f) });
			});

		UMorphTarget* PtosisDroopMT = NewObject<UMorphTarget>(PtosisBodyMesh.Get(), TEXT("BustPtosisDroop"));
		{
			const FSkeletalMeshLODRenderData& LodRD = PtosisBodyMesh->GetResourceForRendering()->LODRenderData[0];
			const uint32 NumRV = LodRD.StaticVertexBuffers.PositionVertexBuffer.GetNumVertices();
			FMorphTargetLODModel& MLod = PtosisDroopMT->GetMorphLODModels().AddDefaulted_GetRef();
			MLod.NumBaseMeshVerts = NumRV;
			MLod.SectionIndices.Add(0);
			for (uint32 rv = 0; rv < NumRV; ++rv)
			{
				const FVector3f P = LodRD.StaticVertexBuffers.PositionVertexBuffer.VertexPosition(rv);
				if (P.Y > 2.0f && P.Z >= 118.0f && P.Z <= 135.0f)
				{
					const float T = FMath::Sin(PI * FMath::Clamp((P.Z - 118.0f) / 17.0f, 0.0f, 1.0f));
					FMorphTargetDelta D;
					D.SourceIdx = rv;
					// Pure -Z vertical droop (X=0, Y=0!) so Dot(PositionDelta, HorizontalOutDir) == 0.0f on underbust rays!
					D.PositionDelta = FVector3f(0.0f, 0.0f, -7.5f * T);
					D.TangentZDelta = FVector3f::ZeroVector;
					MLod.Vertices.Add(D);
				}
			}
			MLod.NumVertices = MLod.Vertices.Num();
		}
		SafeRegisterMorphTargetOnBuiltMesh(PtosisBodyMesh.Get(), PtosisDroopMT);

		TStrongObjectPtr<USkeletalMesh> TightUnderbustDress = BuildBustClothDress(TEXT("W4_TightUnderbustDress"), 1.5f, 1.25f);
		const FADOClothMorphTransientReport PtosisChokeRep = Sub->RunMorphExpansionClothTransientOptics(
			PtosisBodyMesh.Get(), TightUnderbustDress.Get(), nullptr, TEXT("BustPtosisDroop"));
		TestFalse(FString::Printf(TEXT("6f Pure -Z ptosis droop onto underbust flags MaxDistance choke despite zero Y morph delta (%s)"),
			*PtosisChokeRep.SummaryLog), PtosisChokeRep.bPassed);
		TestTrue(FString::Printf(TEXT("6f Flags CLOTH_MAXDISTANCE_CHOKES_MORPH_EXPANSION with PeakExpansion >= 30 mm (actual %.1f mm)"),
			PtosisChokeRep.PeakMorphOutwardExpansionMm),
			PtosisChokeRep.PeakMorphOutwardExpansionMm >= 30.0f &&
			PtosisChokeRep.FailureCodes.Contains(TEXT("CLOTH_MAXDISTANCE_CHOKES_MORPH_EXPANSION")));

		// 6g: Overhanging IMF fold pocket arriving in front of an outside underbust cloth particle (AnimP at Y=10.8 cm outside
		//     Y=10.0 cm ribcage, while folded breast overhang enters at Y ~ 11.4 cm > AirBarrierCm and exits at Y ~ 15.6 cm!)
		TStrongObjectPtr<USkeletalMesh> OverhangPocketBody = BuildTubeMesh(
			TEXT("W4_OverhangPocketBody"), Skel.Get(), SkinMat.Get(), 40, 32,
			[](int32, int32, float ZF, float Ang)
			{
				const float Z = FMath::Lerp(60.0f, 138.0f, ZF);
				const float SinA = FMath::Sin(Ang);
				float ExtraBustY = 0.0f;
				if (SinA > 0.2f && Z >= 119.0f && Z <= 134.0f)
				{
					const float T = FMath::Sin(PI * (Z - 119.0f) / 15.0f);
					ExtraBustY = 6.0f * FMath::Pow(SinA, 2.0f) * T;
				}
				return FVector3f(13.5f * FMath::Cos(Ang), 10.0f * SinA + ExtraBustY, Z);
			},
			[&](int32, int32, const FVector3f& P)
			{
				return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight((P.Z >= 102.0f) ? SpineIdx : PelvisIdx, 1.0f) });
			});

		UMorphTarget* OverhangFoldMT = NewObject<UMorphTarget>(OverhangPocketBody.Get(), TEXT("BustOverhangFold"));
		{
			const FSkeletalMeshLODRenderData& LodRD = OverhangPocketBody->GetResourceForRendering()->LODRenderData[0];
			const uint32 NumRV = LodRD.StaticVertexBuffers.PositionVertexBuffer.GetNumVertices();
			FMorphTargetLODModel& MLod = OverhangFoldMT->GetMorphLODModels().AddDefaulted_GetRef();
			MLod.NumBaseMeshVerts = NumRV;
			MLod.SectionIndices.Add(0);
			for (uint32 rv = 0; rv < NumRV; ++rv)
			{
				const FVector3f P = LodRD.StaticVertexBuffers.PositionVertexBuffer.VertexPosition(rv);
				// Rings Z = 120..133 droop below Z = 118 (folding over stationary Z <= 118 Y=10.0 ribcage with an IMF air gap Y in [10.0..11.5]!)
				if (P.Y > 3.0f && P.Z >= 119.5f && P.Z <= 133.5f)
				{
					const float W = FMath::Sin(PI * (P.Z - 119.5f) / 14.0f);
					FMorphTargetDelta D;
					D.SourceIdx = rv;
					D.PositionDelta = FVector3f(0.0f, 0.4f * W, -9.5f * W);
					D.TangentZDelta = FVector3f::ZeroVector;
					MLod.Vertices.Add(D);
				}
			}
			MLod.NumVertices = MLod.Vertices.Num();
		}
		SafeRegisterMorphTargetOnBuiltMesh(OverhangPocketBody.Get(), OverhangFoldMT);

		const FADOClothMorphTransientReport OverhangPocketRep = Sub->RunMorphExpansionClothTransientOptics(
			OverhangPocketBody.Get(), TightUnderbustDress.Get(), nullptr, TEXT("BustOverhangFold"));
		TestFalse(FString::Printf(TEXT("6g Folded IMF overhang arriving across open air ahead of outside cloth particle flags choke (%s)"),
			*OverhangPocketRep.SummaryLog), OverhangPocketRep.bPassed);
		TestTrue(TEXT("6g Flags CLOTH_MAXDISTANCE_CHOKES_MORPH_EXPANSION"),
			OverhangPocketRep.FailureCodes.Contains(TEXT("CLOTH_MAXDISTANCE_CHOKES_MORPH_EXPANSION")));

		// 6h: Medial inner-sleeve cloth particles on a connected arm (AnimP around X=18.5..27.5 cm, medial OutDir pointing -X/+Y across
		//     the armpit into a +9.0 cm BustExtraLarge chest expansion!) must NOT treat the opposing lateral breast wall as a sleeve overhang!
		UMorphTarget* ConnectedArmBustMT = NewObject<UMorphTarget>(FullBodyArmMesh.Get(), TEXT("ConnectedArmBustXL"));
		{
			const FSkeletalMeshLODRenderData& LodRD = FullBodyArmMesh->GetResourceForRendering()->LODRenderData[0];
			const uint32 NumRV = LodRD.StaticVertexBuffers.PositionVertexBuffer.GetNumVertices();
			FMorphTargetLODModel& MLod = ConnectedArmBustMT->GetMorphLODModels().AddDefaulted_GetRef();
			MLod.NumBaseMeshVerts = NumRV;
			MLod.SectionIndices.Add(0);
			for (uint32 rv = 0; rv < NumRV; ++rv)
			{
				const FVector3f P = LodRD.StaticVertexBuffers.PositionVertexBuffer.VertexPosition(rv);
				if (P.X < 16.0f && P.Y > 1.0f && P.Z >= 112.0f && P.Z <= 133.5f)
				{
					const float Dz = (P.Z - 124.0f) / 5.5f;
					const float Dx = (P.X - 9.0f) / 4.2f;
					const float GainY = 9.5f * FMath::Exp(-0.5f * (Dx * Dx + Dz * Dz));
					if (GainY > 0.02f)
					{
						FMorphTargetDelta D;
						D.SourceIdx = rv;
						D.PositionDelta = FVector3f(1.2f * (GainY / 9.5f), GainY, 0.0f);
						D.TangentZDelta = FVector3f::ZeroVector;
						MLod.Vertices.Add(D);
					}
				}
			}
			MLod.NumVertices = MLod.Vertices.Num();
		}
		SafeRegisterMorphTargetOnBuiltMesh(FullBodyArmMesh.Get(), ConnectedArmBustMT);

		// Build a fitted sleeve cloth mesh around the connected arm (centered at X=23.0, radius 4.5 cm, MaxDistance=2.0 cm)
		TStrongObjectPtr<USkeletalMesh> FittedArmSleeve = BuildTubeMesh(
			TEXT("W4_FittedArmSleeve"), Skel.Get(), ClothMat.Get(), 12, 16,
			[](int32, int32, float ZF, float Ang)
			{
				return FVector3f(23.0f + 4.5f * FMath::Cos(Ang), 4.5f * FMath::Sin(Ang), FMath::Lerp(104.0f, 133.0f, ZF));
			},
			[&](int32, int32, const FVector3f&)
			{
				return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(SpineIdx, 1.0f) });
			});
		{
			UClothingAssetCommon* SleeveCA = NewObject<UClothingAssetCommon>(FittedArmSleeve.Get(), TEXT("W4_FittedArmSleeve_CA"), RF_Transient);
			SleeveCA->UsedBoneNames = { TEXT("spine_03") };
			SleeveCA->UsedBoneIndices = { SpineIdx };
			FClothLODDataCommon& SLod = SleeveCA->LodData.AddDefaulted_GetRef();
			FClothPhysicalMeshData& SPhys = SLod.PhysicalMeshData;
			constexpr int32 SRings = 12, SSegs = 16;
			TArray<float> SMaxDist;
			for (int32 r = 0; r <= SRings; ++r)
			{
				const float Z = FMath::Lerp(104.0f, 133.0f, static_cast<float>(r) / SRings);
				for (int32 s = 0; s < SSegs; ++s)
				{
					const float Ang = (2.0f * PI * s) / SSegs;
					const FVector3f N(FMath::Cos(Ang), FMath::Sin(Ang), 0.0f);
					SPhys.Vertices.Add(FVector3f(23.0f + 4.5f * N.X, 4.5f * N.Y, Z));
					SPhys.Normals.Add(N);
					FClothVertBoneData BD; BD.NumInfluences = 1; BD.BoneIndices[0] = 0; BD.BoneWeights[0] = 1.0f;
					SPhys.BoneData.Add(BD);
					SMaxDist.Add(2.0f);
				}
			}
			for (int32 r = 0; r < SRings; ++r)
			{
				for (int32 s = 0; s < SSegs; ++s)
				{
					const int32 ns = (s + 1) % SSegs;
					const uint32 A = r * SSegs + s, B = r * SSegs + ns, C = (r + 1) * SSegs + ns, D = (r + 1) * SSegs + s;
					SPhys.Indices.Append({ A, C, B, A, D, C });
				}
			}
			SPhys.AddWeightMap(EWeightMapTargetCommon::MaxDistance).Values = MoveTemp(SMaxDist);
			FittedArmSleeve->AddClothingAsset(SleeveCA);
		}
		const FADOClothMorphTransientReport SleeveVsBustRep = Sub->RunMorphExpansionClothTransientOptics(
			FullBodyArmMesh.Get(), FittedArmSleeve.Get(), nullptr, TEXT("ConnectedArmBustXL"));
		TestTrue(FString::Printf(TEXT("6h Medial sleeve cloth particles do not cross armpit valley onto expanding lateral breast (%s)"),
			*SleeveVsBustRep.SummaryLog),
			SleeveVsBustRep.bPassed && SleeveVsBustRep.MaxDistanceSkinChokeVertexCount == 0 && SleeveVsBustRep.ExpandingRegionClothVertexCount == 0);
	}

	// ============================================================================================================
	// 7. New Lens #2: RunMultiStrideGarmentRatchetOptics (ADO_StrideRatchetOptics)
	// ============================================================================================================
	{
		// 7a: Fail-closed invalid inputs (nullptr and UAnimMontage)
		const FADOStrideRatchetOpticsReport NullRatchetRep = Sub->RunMultiStrideGarmentRatchetOptics(nullptr, nullptr, nullptr);
		TestFalse(TEXT("7a Null inputs fail closed"), NullRatchetRep.bPassed);
		TestEqual(TEXT("7a FailureCode == STRIDE_RATCHET_INVALID_INPUT"),
			NullRatchetRep.FailureCode, FString(TEXT("STRIDE_RATCHET_INVALID_INPUT")));

		TStrongObjectPtr<UAnimMontage> BadMontage(NewObject<UAnimMontage>(GetTransientPackage(), TEXT("W4_RejectMontage"), RF_Transient));
		BadMontage->SetSkeleton(Skel.Get());

		// Build walking character body with soles at Z = 0.0 cm (FloorZ == 0.0 cm!)
		TStrongObjectPtr<USkeletalMesh> WalkBodyMesh = BuildTubeMesh(
			TEXT("W4_WalkBody"), Skel.Get(), SkinMat.Get(), 24, 24,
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

		const FADOStrideRatchetOpticsReport MontageRep = Sub->RunMultiStrideGarmentRatchetOptics(
			WalkBodyMesh.Get(), WalkBodyMesh.Get(), BadMontage.Get());
		TestEqual(TEXT("7a UAnimMontage rejected with STRIDE_RATCHET_INVALID_INPUT"),
			MontageRep.FailureCode, FString(TEXT("STRIDE_RATCHET_INVALID_INPUT")));

		// Build skirt mesh whose lower hem (Z = HemStartZ..134 cm) is weighted to skirt_hem_ctrl so we can drive
		// exact analytical periodic stride kicks vs monotonic +68 mm upward ratcheting & lateral bell collapse!
		auto BuildAnimatedSkirtMesh = [&](const FString& Name, float HemBottomZCm, float HemFlareRadiusCm = 26.0f) -> TStrongObjectPtr<USkeletalMesh>
		{
			return BuildTubeMesh(
				Name, Skel.Get(), ClothMat.Get(), 26, 28,
				[=](int32, int32, float ZF, float Ang)
				{
					const float R = FMath::Lerp(HemFlareRadiusCm, 13.5f, ZF);
					return FVector3f(R * FMath::Cos(Ang), R * FMath::Sin(Ang), FMath::Lerp(HemBottomZCm, 134.0f, ZF));
				},
				[&](int32, int32, const FVector3f& P)
				{
					const float HemBlend = FMath::Clamp(1.0f - (P.Z - HemBottomZCm) / 45.0f, 0.0f, 1.0f);
					if (HemBlend > 0.05f)
					{
						return UE::AnimationCore::FBoneWeights::Create({
							UE::AnimationCore::FBoneWeight(SkirtHemCtrlIdx, HemBlend),
							UE::AnimationCore::FBoneWeight(PelvisIdx, 1.0f - HemBlend)
						});
					}
					return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight((P.Z >= 104.0f) ? SpineIdx : PelvisIdx, 1.0f) });
				});
		};

		auto BuildStrideAnim = [&](const FString& Name, float DurationSec, bool bMonotonicRatchetAndCollapse, float SwingMaxDeg = 8.0f) -> TStrongObjectPtr<UAnimSequence>
		{
			TStrongObjectPtr<UAnimSequence> Anim(NewObject<UAnimSequence>(
				GetTransientPackage(),
				MakeUniqueObjectName(GetTransientPackage(), UAnimSequence::StaticClass(), FName(*Name)),
				RF_Transient));
			Anim->SetSkeleton(Skel.Get());
			const int32 FPS = 30;
			const int32 Frames = FMath::Max(6, FMath::RoundToInt32(DurationSec * FPS));

			IAnimationDataController& Ctrl = Anim->GetController();
			Ctrl.OpenBracket(FText::FromString(TEXT("BuildWave4StrideAnim")));
			Ctrl.InitializeModel();
			Ctrl.SetFrameRate(FFrameRate(FPS, 1));
			Ctrl.SetNumberOfFrames(FFrameNumber(Frames));

			const FTransform RefHemT = Ref.GetRefBonePose()[SkirtHemCtrlIdx];
			const FTransform RefThighLT = Ref.GetRefBonePose()[ThighLIdx];
			const FTransform RefThighRT = Ref.GetRefBonePose()[ThighRIdx];

			Ctrl.AddBoneCurve(TEXT("skirt_hem_ctrl"));
			Ctrl.AddBoneCurve(TEXT("thigh_l"));
			Ctrl.AddBoneCurve(TEXT("thigh_r"));

			TArray<FVector3f> HemPos, HemScale, TLP, TLS, TRP, TRS;
			TArray<FQuat4f> HemRot, TLR, TRR;

			for (int32 f = 0; f <= Frames; ++f)
			{
				const float Alpha = static_cast<float>(f) / static_cast<float>(Frames);
				const float Phase = 2.0f * PI * 3.0f * Alpha; // 3 stride cycles across clip

				// Alternating stride swings on thigh_l & thigh_r
				const float SwingDeg = SwingMaxDeg * FMath::Sin(Phase);
				TLP.Add(FVector3f(RefThighLT.GetLocation()));
				TLR.Add(FQuat4f(RefThighLT.GetRotation() * FQuat(FVector::XAxisVector, FMath::DegreesToRadians(SwingDeg))));
				TLS.Add(FVector3f::OneVector);

				TRP.Add(FVector3f(RefThighRT.GetLocation()));
				TRR.Add(FQuat4f(RefThighRT.GetRotation() * FQuat(FVector::XAxisVector, FMath::DegreesToRadians(-SwingDeg))));
				TRS.Add(FVector3f::OneVector);

				if (!bMonotonicRatchetAndCollapse)
				{
					// Healthy periodic stride kick: kicks up +2.4 cm at peak swing and returns cleanly to 0.0 cm at mid-stance!
					const float KickZ = 2.4f * FMath::Square(FMath::Sin(Phase));
					HemPos.Add(FVector3f(RefHemT.GetLocation() + FVector(0.0, 0.0, KickZ)));
					HemRot.Add(FQuat4f(RefHemT.GetRotation()));
					HemScale.Add(FVector3f::OneVector);
				}
				else
				{
					// Irreversible monotonic ride-up ratchet (+7.2 cm = +72 mm by late walk!) + lateral bell collapse (0.45x X scale!)
					const float RatchetZ = 7.2f * FMath::SmoothStep(0.0f, 0.75f, Alpha) + 0.8f * FMath::Square(FMath::Sin(Phase));
					const float BellCollapseX = FMath::Lerp(1.0f, 0.45f, FMath::SmoothStep(0.0f, 0.75f, Alpha));
					HemPos.Add(FVector3f(RefHemT.GetLocation() + FVector(0.0, 0.0, RatchetZ)));
					HemRot.Add(FQuat4f(RefHemT.GetRotation()));
					HemScale.Add(FVector3f(BellCollapseX, 0.55f, 1.0f));
				}
			}

			Ctrl.SetBoneTrackKeys(TEXT("skirt_hem_ctrl"), HemPos, HemRot, HemScale);
			Ctrl.SetBoneTrackKeys(TEXT("thigh_l"), TLP, TLR, TLS);
			Ctrl.SetBoneTrackKeys(TEXT("thigh_r"), TRP, TRR, TRS);
			Ctrl.NotifyPopulated();
			Ctrl.CloseBracket();
			return Anim;
		};

		TStrongObjectPtr<USkeletalMesh> CleanAnkleSkirt = BuildAnimatedSkirtMesh(TEXT("W4_CleanAnkleSkirt"), 12.0f);
		TStrongObjectPtr<UAnimSequence> HealthyWalkAnim = BuildStrideAnim(TEXT("W4_HealthyWalkAnim"), 2.4f, false);

		// 7b: Clean periodic ankle-hem walk passes (periodic +24 mm stride kicks return to ankle trough ~0 mm!)
		const FString RatchetClean384 = TempDir / TEXT("w4_ratchet_clean_384.png");
		const FString RatchetClean256 = TempDir / TEXT("w4_ratchet_clean_256.png");
		const FADOStrideRatchetOpticsReport CleanWalkRep = Sub->RunMultiStrideGarmentRatchetOptics(
			WalkBodyMesh.Get(), CleanAnkleSkirt.Get(), HealthyWalkAnim.Get(),
			0, 0.15f, 2.40f, 120.0f, 10, 0.0f, 45.0f, 18.0f, 0.62f, 0.68f, true, RatchetClean384, 384);
		Sub->RunMultiStrideGarmentRatchetOptics(
			WalkBodyMesh.Get(), CleanAnkleSkirt.Get(), HealthyWalkAnim.Get(),
			0, 0.15f, 2.40f, 120.0f, 10, 0.0f, 45.0f, 18.0f, 0.62f, 0.68f, true, RatchetClean256, 256);

		TestTrue(FString::Printf(TEXT("7b Periodic ankle-hem walk passes without false ratchet (%s)"), *CleanWalkRep.SummaryLog),
			CleanWalkRep.bPassed);
		TestTrue(FString::Printf(TEXT("7b DetectedFloorZCm == 0.0 +- 0.5 cm (actual %.2f cm)"), CleanWalkRep.DetectedFloorZCm),
			FMath::Abs(CleanWalkRep.DetectedFloorZCm) <= 0.5f);
		TestTrue(FString::Printf(TEXT("7b Periodic stride kick returns to ankle trough (NetHemRatchetRiseMm=%.1f < 15 mm)"),
			CleanWalkRep.NetHemRatchetRiseMm), CleanWalkRep.NetHemRatchetRiseMm < 15.0f);
		TestTrue(TEXT("7b 384px & 256px 4-panel Ratchet PNG strips written"),
			IFileManager::Get().FileSize(*RatchetClean384) > 4096 && IFileManager::Get().FileSize(*RatchetClean256) > 2048);
		CopyStripIfRequested(RatchetClean384, KeepDir, TEXT("04_stride_ratchet_clean_384.png"));
		CopyStripIfRequested(RatchetClean256, KeepDir, TEXT("05_stride_ratchet_clean_256.png"));

		// 7c: Floor-submerged skirt hem (-3.2 cm = 32 mm below detected floor plane Z=0) -> GARMENT_HEM_FLOOR_SAG_STEP_OVER
		TStrongObjectPtr<USkeletalMesh> FloorSagSkirt = BuildAnimatedSkirtMesh(TEXT("W4_FloorSagSkirt"), -3.2f);
		const FADOStrideRatchetOpticsReport FloorSagRep = Sub->RunMultiStrideGarmentRatchetOptics(
			WalkBodyMesh.Get(), FloorSagSkirt.Get(), HealthyWalkAnim.Get(),
			0, 0.15f, 2.40f, 120.0f, 8);
		TestFalse(TEXT("7c -32mm floor-submerged hem fails"), FloorSagRep.bPassed);
		TestTrue(FString::Printf(TEXT("7c Analytical WorstFloorSubmergenceMm == 32.0 +- 3.0 mm (actual %.1f mm)"),
			FloorSagRep.WorstFloorSubmergenceMm),
			FloorSagRep.WorstFloorSubmergenceMm >= 29.0f && FloorSagRep.WorstFloorSubmergenceMm <= 35.0f);
		TestTrue(TEXT("7c Flags GARMENT_HEM_FLOOR_SAG_STEP_OVER"),
			FloorSagRep.FailureCodes.Contains(TEXT("GARMENT_HEM_FLOOR_SAG_STEP_OVER")));

		// 7d: Monotonic +72 mm upward hem ratchet + 0.45x lower-skirt bell collapse (stepped on live registered components!)
		TStrongObjectPtr<UAnimSequence> RatchetWalkAnim = BuildStrideAnim(TEXT("W4_RatchetCollapseAnim"), 2.4f, true);
		USkeletalMeshComponent* WalkBodyComp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		WalkBodyComp->SetSkeletalMesh(WalkBodyMesh.Get());
		Scene.AddComponent(WalkBodyComp, FTransform::Identity);

		USkeletalMeshComponent* WalkSkirtComp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		WalkSkirtComp->SetSkeletalMesh(CleanAnkleSkirt.Get());
		Scene.AddComponent(WalkSkirtComp, FTransform::Identity);
		WalkSkirtComp->SetLeaderPoseComponent(WalkBodyComp); // Exercises UE 5.9 empty follower ComponentSpaceTransformsArray + LeaderBoneMap!

		const FString RatchetFail384 = TempDir / TEXT("w4_ratchet_fail_384.png");
		const FADOStrideRatchetOpticsReport RatchetRep = Sub->RunMultiStrideGarmentRatchetOptics(
			WalkBodyComp, WalkSkirtComp, RatchetWalkAnim.Get(),
			0, 0.15f, 2.40f, 120.0f, 10, 0.0f, 45.0f, 18.0f, 0.62f, 0.68f, true, RatchetFail384, 384);
		CopyStripIfRequested(RatchetFail384, KeepDir, TEXT("06_stride_ratchet_fail_384.png"));

		TestFalse(FString::Printf(TEXT("7d Monotonic hem ratchet + bell collapse fails (%s)"), *RatchetRep.SummaryLog),
			RatchetRep.bPassed);
		TestTrue(FString::Printf(TEXT("7d NetHemRatchetRiseMm >= 55 mm & Slope > 15 mm/s (rise=%.1fmm, slope=%.1fmm/s)"),
			RatchetRep.NetHemRatchetRiseMm, RatchetRep.HemElevationSlopeMmPerSec),
			RatchetRep.NetHemRatchetRiseMm >= 55.0f && RatchetRep.HemElevationSlopeMmPerSec > 15.0f);
		TestTrue(TEXT("7d Flags GARMENT_STRIDE_HEM_RIDEUP_RATCHET"),
			RatchetRep.FailureCodes.Contains(TEXT("GARMENT_STRIDE_HEM_RIDEUP_RATCHET")));
		TestTrue(FString::Printf(TEXT("7d Flags GARMENT_LOWER_LEG_WRAP_COLLAPSE (MinLateBellRet=%.2f)"),
			RatchetRep.MinLateBellWidthRetentionRatio),
			RatchetRep.MinLateBellWidthRetentionRatio <= 0.56f &&
			RatchetRep.FailureCodes.Contains(TEXT("GARMENT_LOWER_LEG_WRAP_COLLAPSE")));

		TSharedPtr<FJsonObject> ParsedJson;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(RatchetRep.SummaryJson);
		TestTrue(TEXT("7d SummaryJson deserializes cleanly"),
			FJsonSerializer::Deserialize(Reader, ParsedJson) && ParsedJson.IsValid());

		Scene.RemoveComponent(WalkSkirtComp);
		Scene.RemoveComponent(WalkBodyComp);

		// 7e: Wide 22-deg shin/foot swing spearing outside a narrow 15 cm un-pushed skirt bell -> GARMENT_FOOT_OR_SHIN_HEM_TUNNELING
		TStrongObjectPtr<USkeletalMesh> NarrowSkirt = BuildAnimatedSkirtMesh(TEXT("W4_NarrowTunnelSkirt"), 12.0f, 15.0f);
		TStrongObjectPtr<UAnimSequence> WideTunnelAnim = BuildStrideAnim(TEXT("W4_WideTunnelAnim"), 2.4f, false, 22.0f);
		const FADOStrideRatchetOpticsReport TunnelRep = Sub->RunMultiStrideGarmentRatchetOptics(
			WalkBodyMesh.Get(), NarrowSkirt.Get(), WideTunnelAnim.Get(), 0, 0.15f, 2.40f, 120.0f, 8);
		TestFalse(TEXT("7e Shin/foot spearing outside narrow skirt bell fails"), TunnelRep.bPassed);
		TestTrue(FString::Printf(TEXT("7e Flags GARMENT_FOOT_OR_SHIN_HEM_TUNNELING (TunnelVerts=%d)"),
			TunnelRep.PeakLowerLegTunnelingVertexCount),
			TunnelRep.PeakLowerLegTunnelingVertexCount >= 4 &&
			TunnelRep.FailureCodes.Contains(TEXT("GARMENT_FOOT_OR_SHIN_HEM_TUNNELING")));
	}

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
