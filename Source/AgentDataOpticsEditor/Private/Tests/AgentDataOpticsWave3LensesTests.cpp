// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "Misc/AutomationTest.h"

#include "AgentDataOpticsSubsystem.h"
#include "ADO/ADO_RhiGuards.h"

#include "Animation/AnimBlueprintGeneratedClass.h"
#include "Animation/AnimData/IAnimationDataController.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimNode_CustomProperty.h"
#include "Animation/AnimNode_LinkedAnimGraph.h"
#include "Animation/AnimSequence.h"
#include "Animation/MorphTarget.h"
#include "Animation/PoseAsset.h"
#include "Animation/Skeleton.h"
#include "AssetCompilingManager.h"
#include "BoneWeights.h"
#include "Components/PoseableMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Editor.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAssetCommon.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialInstanceConstant.h"
#include "MeshDescription.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "PreviewScene.h"
#include "RHI.h"
#include "ReferenceSkeleton.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "RenderingThread.h"
#include "SkeletalMeshAttributes.h"
#include "StaticMeshAttributes.h"
#include "TextureCompiler.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UnrealType.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace ADOWave3TestInternal
{
	static TStrongObjectPtr<UMaterial> BuildConstantMaterial(
		const FString& BaseName,
		const FLinearColor& BaseColorLinear,
		float RoughnessVal = 0.45f,
		bool bTwoSided = false)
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

	static TStrongObjectPtr<UTexture2D> BuildProceduralBgra8Texture(
		const FString& Name,
		int32 SizeX,
		int32 SizeY,
		bool bSRGB,
		TextureCompressionSettings Compression,
		TFunctionRef<FColor(int32 X, int32 Y)> PixelFn)
	{
		TStrongObjectPtr<UTexture2D> Tex(NewObject<UTexture2D>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UTexture2D::StaticClass(), FName(*Name)),
			RF_Transient));
		Tex->SRGB = bSRGB ? 1 : 0;
		Tex->CompressionSettings = Compression;
		Tex->MipGenSettings = TMGS_NoMipmaps;
		Tex->NeverStream = true;

		Tex->Source.Init(SizeX, SizeY, 1, 1, TSF_BGRA8);
		uint8* MipData = Tex->Source.LockMip(0);
		if (MipData)
		{
			for (int32 y = 0; y < SizeY; ++y)
			{
				for (int32 x = 0; x < SizeX; ++x)
				{
					const FColor C = PixelFn(x, y);
					uint8* Px = MipData + (static_cast<SIZE_T>(y) * SizeX + x) * 4u;
					Px[0] = C.B;
					Px[1] = C.G;
					Px[2] = C.R;
					Px[3] = C.A;
				}
			}
			Tex->Source.UnlockMip(0);
		}
		Tex->UpdateResource();
		FTextureCompilingManager::Get().FinishCompilation({ Tex.Get() });
		return Tex;
	}

	static TStrongObjectPtr<UMaterial> BuildTexturedBareSkinMaterial(
		const FString& Name,
		UTexture2D* AlbedoTex,
		UTexture2D* NormalTex,
		UTexture2D* SrmfRoughTex,
		float DefaultUnderwearOpacity = 0.0f)
	{
		TStrongObjectPtr<UMaterial> Mat(NewObject<UMaterial>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), FName(*Name)),
			RF_Transient));
		Mat->bAutomaticallySetUsageInEditor = true;
		PRAGMA_DISABLE_DEPRECATION_WARNINGS
		Mat->bUsedWithSkeletalMesh = true;
		Mat->bUsedWithMorphTargets = true;
		PRAGMA_ENABLE_DEPRECATION_WARNINGS

		if (UMaterialEditorOnlyData* Ed = Mat->GetEditorOnlyData())
		{
			UMaterialExpressionTextureSampleParameter2D* AlbedoSample = NewObject<UMaterialExpressionTextureSampleParameter2D>(Mat.Get());
			AlbedoSample->ExpressionGUID = FGuid::NewGuid();
			AlbedoSample->ParameterName = FName(TEXT("SkinBaseColorMap"));
			AlbedoSample->Texture = AlbedoTex;
			AlbedoSample->SamplerType = SAMPLERTYPE_Color;
			Mat->GetExpressionCollection().AddExpression(AlbedoSample);
			Ed->BaseColor.Connect(0, AlbedoSample);

			UMaterialExpressionTextureSampleParameter2D* NormalSample = NewObject<UMaterialExpressionTextureSampleParameter2D>(Mat.Get());
			NormalSample->ExpressionGUID = FGuid::NewGuid();
			NormalSample->ParameterName = FName(TEXT("SkinNormalMap"));
			NormalSample->Texture = NormalTex;
			NormalSample->SamplerType = SAMPLERTYPE_Normal;
			Mat->GetExpressionCollection().AddExpression(NormalSample);
			Ed->Normal.Connect(0, NormalSample);

			UMaterialExpressionTextureSampleParameter2D* RoughSample = NewObject<UMaterialExpressionTextureSampleParameter2D>(Mat.Get());
			RoughSample->ExpressionGUID = FGuid::NewGuid();
			RoughSample->ParameterName = FName(TEXT("SkinSRMFMap"));
			RoughSample->Texture = SrmfRoughTex;
			RoughSample->SamplerType = SAMPLERTYPE_Masks;
			Mat->GetExpressionCollection().AddExpression(RoughSample);
			// Connect Green channel (OutputIndex 2: 0=RGB, 1=R, 2=G, 3=B, 4=A) matching MetaHuman SRMF Roughness!
			Ed->Roughness.Connect(2, RoughSample);

			UMaterialExpressionScalarParameter* UnderwearParam = NewObject<UMaterialExpressionScalarParameter>(Mat.Get());
			UnderwearParam->ExpressionGUID = FGuid::NewGuid();
			UnderwearParam->ParameterName = FName(TEXT("Underwear_Opacity"));
			UnderwearParam->DefaultValue = DefaultUnderwearOpacity;
			Mat->GetExpressionCollection().AddExpression(UnderwearParam);
			// Connect at 0.0001x to Metallic or Specular so the parameter is live in compiled parameter tables without altering BaseColor/Roughness
			Ed->Metallic.Connect(0, UnderwearParam);
		}

		Mat->UpdateCachedExpressionData();
		Mat->PreEditChange(nullptr);
		Mat->PostEditChange();
		FAssetCompilingManager::Get().FinishAllCompilation();
		return Mat;
	}

	static TStrongObjectPtr<USkeleton> BuildWave3HumanoidSkeleton(
		const FString& Name,
		bool bAddRibbonAuxChain = false,
		bool bAddDuplicateProceduralBone = false)
	{
		TStrongObjectPtr<USkeleton> Skel(NewObject<USkeleton>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), USkeleton::StaticClass(), FName(*Name)),
			RF_Transient));
		{
			FReferenceSkeletonModifier Mod(Skel.Get());
			Mod.Add(FMeshBoneInfo(TEXT("root"), TEXT("root"), INDEX_NONE), FTransform::Identity);                                  // 0
			Mod.Add(FMeshBoneInfo(TEXT("pelvis"), TEXT("pelvis"), 0), FTransform(FVector(0.0, 0.0, 95.0)));                       // 1 -> (0,0,95)
			Mod.Add(FMeshBoneInfo(TEXT("spine_03"), TEXT("spine_03"), 1), FTransform(FVector(0.0, 0.0, 27.0)));                   // 2 -> (0,0,122)
			Mod.Add(FMeshBoneInfo(TEXT("neck_01"), TEXT("neck_01"), 2), FTransform(FVector(0.0, 0.0, 15.0)));                     // 3 -> (0,0,137)
			Mod.Add(FMeshBoneInfo(TEXT("head"), TEXT("head"), 3), FTransform(FVector(0.0, 0.0, 14.0)));                           // 4 -> (0,0,151)
			Mod.Add(FMeshBoneInfo(TEXT("clavicle_l"), TEXT("clavicle_l"), 2), FTransform(FVector(6.0, 0.0, 13.0)));               // 5 -> (6,0,135)
			Mod.Add(FMeshBoneInfo(TEXT("clavicle_pec_l"), TEXT("clavicle_pec_l"), 5), FTransform(FVector(1.5, 8.0, -13.0)));      // 6 -> (7.5,8,122)
			Mod.Add(FMeshBoneInfo(TEXT("upperarm_l"), TEXT("upperarm_l"), 5), FTransform(FVector(11.0, 0.0, -2.0)));              // 7 -> (17,0,133)
			Mod.Add(FMeshBoneInfo(TEXT("upperarm_twist_01_l"), TEXT("upperarm_twist_01_l"), 7), FTransform(FVector(6.0, 0.0, -6.0))); // 8 -> (23,0,127)
			Mod.Add(FMeshBoneInfo(TEXT("lowerarm_l"), TEXT("lowerarm_l"), 7), FTransform(FVector(12.0, 0.0, -12.0)));             // 9 -> (29,0,121)
			Mod.Add(FMeshBoneInfo(TEXT("clavicle_r"), TEXT("clavicle_r"), 2), FTransform(FVector(-6.0, 0.0, 13.0)));              // 10 -> (-6,0,135)
			Mod.Add(FMeshBoneInfo(TEXT("clavicle_pec_r"), TEXT("clavicle_pec_r"), 10), FTransform(FVector(-1.5, 8.0, -13.0)));    // 11 -> (-7.5,8,122)
			Mod.Add(FMeshBoneInfo(TEXT("upperarm_r"), TEXT("upperarm_r"), 10), FTransform(FVector(-11.0, 0.0, -2.0)));            // 12 -> (-17,0,133)
			Mod.Add(FMeshBoneInfo(TEXT("lowerarm_r"), TEXT("lowerarm_r"), 12), FTransform(FVector(-12.0, 0.0, -12.0)));           // 13 -> (-29,0,121)
			Mod.Add(FMeshBoneInfo(TEXT("thigh_l"), TEXT("thigh_l"), 1), FTransform(FVector(9.0, 0.0, -5.0)));                     // 14 -> (9,0,90)
			Mod.Add(FMeshBoneInfo(TEXT("calf_l"), TEXT("calf_l"), 14), FTransform(FVector(0.0, 0.0, -40.0)));                     // 15 -> (9,0,50)
			Mod.Add(FMeshBoneInfo(TEXT("thigh_r"), TEXT("thigh_r"), 1), FTransform(FVector(-9.0, 0.0, -5.0)));                    // 16 -> (-9,0,90)
			Mod.Add(FMeshBoneInfo(TEXT("calf_r"), TEXT("calf_r"), 16), FTransform(FVector(0.0, 0.0, -40.0)));                     // 17 -> (-9,0,50)
			Mod.Add(FMeshBoneInfo(TEXT("pp_LeftBreast"), TEXT("pp_LeftBreast"), 2), FTransform(FVector(7.5, 9.0, 0.0)));          // 18 -> (7.5,9,122)
			Mod.Add(FMeshBoneInfo(TEXT("pp_RightBreast"), TEXT("pp_RightBreast"), 2), FTransform(FVector(-7.5, 9.0, 0.0)));        // 19 -> (-7.5,9,122)

			if (bAddRibbonAuxChain)
			{
				Mod.Add(FMeshBoneInfo(TEXT("ribbon_front_01"), TEXT("ribbon_front_01"), 1), FTransform(FVector(0.0, 14.5, 8.0))); // -> (0,14.5,103)
				const int32 Rib01Idx = Mod.FindBoneIndex(TEXT("ribbon_front_01"));
				Mod.Add(FMeshBoneInfo(TEXT("ribbon_front_02"), TEXT("ribbon_front_02"), Rib01Idx), FTransform(FVector(0.0, 0.0, -16.0))); // -> (0,14.5,87)
			}
			if (bAddDuplicateProceduralBone)
			{
				Mod.Add(FMeshBoneInfo(TEXT("pp_LeftBreast_1"), TEXT("pp_LeftBreast_1"), 2), FTransform(FVector(7.5, 9.0, 0.0)));
			}
		}
		Skel->EnsureBoneTreeMatchesReferenceSkeleton();
		return Skel;
	}

	static TStrongObjectPtr<USkeletalMesh> BuildGridCylinderSkelMesh(
		const FString& Name,
		USkeleton* Skel,
		UMaterialInterface* Mat,
		int32 Rings,
		int32 Segs,
		TFunctionRef<FVector3f(int32 RingIdx, int32 SegIdx, float ZFrac, float AngleRad)> PosFn,
		TFunctionRef<UE::AnimationCore::FBoneWeights(int32 RingIdx, int32 SegIdx, const FVector3f& Pos)> WeightFn,
		bool bAppendArmIslands = false,
		bool bAppendRibbonSash = false,
		float RibbonSashWorldY = 16.0f,
		int32 NumLods = 1,
		UPackage* OptionalOuterPkg = nullptr)
	{
		UObject* Outer = OptionalOuterPkg ? static_cast<UObject*>(OptionalOuterPkg) : static_cast<UObject*>(GetTransientPackage());
		const EObjectFlags Flags = OptionalOuterPkg ? (RF_Public | RF_Standalone) : RF_Transient;
		TStrongObjectPtr<USkeletalMesh> Mesh(NewObject<USkeletalMesh>(
			Outer,
			MakeUniqueObjectName(Outer, USkeletalMesh::StaticClass(), FName(*Name)),
			Flags));
		Mesh->SetSkeleton(Skel);
		Mesh->GetRefSkeleton() = Skel->GetReferenceSkeleton();
		Mesh->CalculateInvRefMatrices();
		Mesh->GetMaterials().Add(FSkeletalMaterial(Mat, true, false, TEXT("Mat0"), TEXT("Mat0")));

		const FReferenceSkeleton& Ref = Mesh->GetRefSkeleton();

		for (int32 LodIdx = 0; LodIdx < FMath::Max(1, NumLods); ++LodIdx)
		{
			FSkeletalMeshLODInfo& LodInfo = Mesh->AddLODInfo();
			LodInfo.bAllowCPUAccess = true;
			LodInfo.BuildSettings.bRecomputeNormals = true;
			LodInfo.BuildSettings.bRecomputeTangents = true;
			LodInfo.ReductionSettings.NumOfTrianglesPercentage = 1.0f;
			LodInfo.ReductionSettings.NumOfVertPercentage = 1.0f;
			if (FSkeletalMeshModel* ImpModel = Mesh->GetImportedModel(); ImpModel && ImpModel->LODModels.Num() <= LodIdx)
			{
				ImpModel->LODModels.Add(new FSkeletalMeshLODModel());
			}

			FMeshDescription MD;
			FSkeletalMeshAttributes Attrs(MD);
			Attrs.Register();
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
					// Map V = 1.0 at top (ZHi) down to 0.0 at bottom (ZLo)
					const float Va = 1.0f - static_cast<float>(r) / Rings;
					const float Vb = 1.0f - static_cast<float>(r + 1) / Rings;
					const FVector2f UVa(static_cast<float>(s) / Segs, Va);
					const FVector2f UVb(static_cast<float>(s + 1) / Segs, Vb);
					const FVector2f UVc(static_cast<float>(s + 1) / Segs, Va);
					const FVector2f UVd(static_cast<float>(s) / Segs, Vb);
					// Outward cylinder winding in UE left-handed coords (matches AgentDataOpticsWave2UpgradesTests.cpp:198-199)
					MD.CreateTriangle(PG, { Mk(A, UVa), Mk(B, UVb), Mk(C, UVc) });
					MD.CreateTriangle(PG, { Mk(A, UVa), Mk(D, UVd), Mk(B, UVb) });
				}
			}

			auto AppendWeightedBox = [&](const FVector3f& BoxMin, const FVector3f& BoxMax, int32 BoneIndex)
			{
				const int32 SafeBone = FMath::Clamp(BoneIndex, 0, Ref.GetRawBoneNum() - 1);
				const UE::AnimationCore::FBoneWeights BW = UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(SafeBone, 1.0f) });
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
					VSW.Set(BV[i], BW);
				}
				const int32 Quads[6][4] = {
					{ 3, 2, 6, 7 }, { 1, 0, 4, 5 }, { 2, 1, 5, 6 },
					{ 0, 3, 7, 4 }, { 7, 6, 5, 4 }, { 0, 1, 2, 3 }
				};
				for (int32 q = 0; q < 6; ++q)
				{
					auto MkB = [&](int32 CIdx, const FVector2f& UV)
					{
						const FVertexInstanceID I = MD.CreateVertexInstance(BV[CIdx]);
						IUV.Set(I, 0, UV);
						return I;
					};
					MD.CreateTriangle(PG, { MkB(Quads[q][0], FVector2f(0.1f, 0.1f)), MkB(Quads[q][1], FVector2f(0.2f, 0.1f)), MkB(Quads[q][2], FVector2f(0.2f, 0.2f)) });
					MD.CreateTriangle(PG, { MkB(Quads[q][0], FVector2f(0.1f, 0.1f)), MkB(Quads[q][2], FVector2f(0.2f, 0.2f)), MkB(Quads[q][3], FVector2f(0.1f, 0.2f)) });
				}
			};

			if (bAppendArmIslands)
			{
				const int32 UpArmL = Ref.FindBoneIndex(TEXT("upperarm_l"));
				const int32 UpArmR = Ref.FindBoneIndex(TEXT("upperarm_r"));
				AppendWeightedBox(FVector3f(17.5f, -4.0f, 114.0f), FVector3f(23.5f, 4.0f, 130.0f), UpArmL != INDEX_NONE ? UpArmL : 7);
				AppendWeightedBox(FVector3f(-23.5f, -4.0f, 114.0f), FVector3f(-17.5f, 4.0f, 130.0f), UpArmR != INDEX_NONE ? UpArmR : 12);
			}

			if (bAppendRibbonSash)
			{
				const int32 RibBone = Ref.FindBoneIndex(TEXT("ribbon_front_02"));
				AppendWeightedBox(
					FVector3f(-2.2f, RibbonSashWorldY - 0.5f, 84.0f),
					FVector3f(2.2f, RibbonSashWorldY + 0.5f, 99.0f),
					RibBone != INDEX_NONE ? RibBone : 0);
			}

			Mesh->CreateMeshDescription(LodIdx, MoveTemp(MD));
			Mesh->CommitMeshDescription(LodIdx);
		}

		Mesh->Build();
		FAssetCompilingManager::Get().FinishAllCompilation();
		return Mesh;
	}

	static void RegisterMorphTargetAndRebuildGpuResources(USkeletalMesh* TargetMesh, UMorphTarget* MT)
	{
		if (!TargetMesh || !MT)
		{
			return;
		}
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

	static void CopyStripIfRequested(const FString& SrcPng, const FString& KeepDir, const FString& DestFileName)
	{
		if (KeepDir.IsEmpty() || SrcPng.IsEmpty() || !IFileManager::Get().FileExists(*SrcPng))
		{
			return;
		}
		IFileManager::Get().MakeDirectory(*KeepDir, true);
		IFileManager::Get().Copy(*(KeepDir / DestFileName), *SrcPng, true, true);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAgentDataOpticsWave3LensesTest,
	"AgentDataOptics.Wave3.NewStandaloneLenses",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAgentDataOpticsWave3LensesTest::RunTest(const FString& Parameters)
{
	using namespace ADOWave3TestInternal;

	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("UAgentDataOpticsSubsystem available"), Sub);
	if (!Sub) return false;

	const FString TempDir = FPaths::ProjectSavedDir() / TEXT("Automation/Wave3Lenses");
	IFileManager::Get().DeleteDirectory(*TempDir, false, true);
	IFileManager::Get().MakeDirectory(*TempDir, true);

	const bool bKeepVisualStrips = FParse::Param(FCommandLine::Get(), TEXT("ADOKeepWave3VisualStrips"));
	const FString KeepDir = bKeepVisualStrips ? (FPaths::ProjectSavedDir() / TEXT("Automation/Wave3VisualInspect")) : FString();
	ON_SCOPE_EXIT
	{
		IFileManager::Get().DeleteDirectory(*TempDir, false, true);
	};

	// Verify runtime self-discovery capabilities JSON advertises all 6 new compiled slices & 7 new lenses
	{
		const FString CapsJson = Sub->GetAgentCapabilitiesJson();
		TestTrue(TEXT("Capabilities JSON lists run_drape_and_layering_data_optics"), CapsJson.Contains(TEXT("run_drape_and_layering_data_optics")));
		TestTrue(TEXT("Capabilities JSON lists audit_anatomical_cross_sections_and_continuum_optics"), CapsJson.Contains(TEXT("audit_anatomical_cross_sections_and_continuum_optics")));
		TestTrue(TEXT("Capabilities JSON lists audit_character_bare_skin_and_texture_purity"), CapsJson.Contains(TEXT("audit_character_bare_skin_and_texture_purity")));
		TestTrue(TEXT("Capabilities JSON lists run_transitional_garment_conformity_optics"), CapsJson.Contains(TEXT("run_transitional_garment_conformity_optics")));
		TestTrue(TEXT("Capabilities JSON lists audit_anim_blueprint_and_corrective_pipeline_optics"), CapsJson.Contains(TEXT("audit_anim_blueprint_and_corrective_pipeline_optics")));
		TestTrue(TEXT("Capabilities JSON lists audit_intra_mesh_collision_and_tissue_dynamics_optics"), CapsJson.Contains(TEXT("audit_intra_mesh_collision_and_tissue_dynamics_optics")));
		TestTrue(TEXT("Capabilities JSON lists audit_pie_lifecycle_and_package_sync_optics"), CapsJson.Contains(TEXT("audit_pie_lifecycle_and_package_sync_optics")));
	}

	FPreviewScene Scene(FPreviewScene::ConstructionValues().SetCreateDefaultLighting(true));
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("PreviewScene World valid"), World);
	if (!World) return false;

	TStrongObjectPtr<USkeleton> BaseSkel = BuildWave3HumanoidSkeleton(TEXT("W3_HumanSkel"), /*bAddRibbonAuxChain=*/true);
	TStrongObjectPtr<UMaterial> SkinMat = BuildConstantMaterial(TEXT("W3_SkinMat"), FLinearColor(0.46f, 0.25f, 0.17f, 1.0f), 0.42f);
	TStrongObjectPtr<UMaterial> LinenMat = BuildConstantMaterial(TEXT("W3_LinenMat"), FLinearColor(0.55f, 0.50f, 0.42f, 1.0f), 0.72f, /*bTwoSided=*/true);

	const FReferenceSkeleton& BaseRef = BaseSkel->GetReferenceSkeleton();
	const int32 BasePelvisBone = BaseRef.FindBoneIndex(TEXT("pelvis"));
	const int32 BaseSpine03Bone = BaseRef.FindBoneIndex(TEXT("spine_03"));
	const int32 BaseThighLBone = BaseRef.FindBoneIndex(TEXT("thigh_l"));
	const int32 BaseThighRBone = BaseRef.FindBoneIndex(TEXT("thigh_r"));
	const int32 BaseBreastLBone = BaseRef.FindBoneIndex(TEXT("pp_LeftBreast"));
	const int32 BaseBreastRBone = BaseRef.FindBoneIndex(TEXT("pp_RightBreast"));

	auto SimpleTorsoWeights = [=](int32 /*r*/, int32 /*s*/, const FVector3f& P) -> UE::AnimationCore::FBoneWeights
	{
		if (P.Z < 92.0f)
		{
			const int32 ThighBone = (P.X >= 0.0f) ? BaseThighLBone : BaseThighRBone;
			return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(ThighBone, 1.0f) });
		}
		if (P.Z >= 114.0f && P.Z <= 130.0f && P.Y > 4.0f && FMath::Abs(P.X) > 2.0f)
		{
			const int32 BreastBone = (P.X >= 0.0f) ? BaseBreastLBone : BaseBreastRBone;
			return UE::AnimationCore::FBoneWeights::Create({
				UE::AnimationCore::FBoneWeight(BreastBone, 0.75f),
				UE::AnimationCore::FBoneWeight(BaseSpine03Bone, 0.25f)
			});
		}
		const int32 Bone = (P.Z >= 110.0f) ? BaseSpine03Bone : BasePelvisBone;
		return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(Bone, 1.0f) });
	};

	// ============================================================================================================
	// ITEM 13: ADO_DrapeAndLayering (Two-Sided Sternum Bridge Vacuum Cleft vs Clean Chord vs Outward Bow + Cinch)
	// ============================================================================================================
	{
		auto BodyMoundPos = [](int32 /*r*/, int32 /*s*/, float ZFrac, float Ang) -> FVector3f
		{
			const float Z = FMath::Lerp(55.0f, 140.0f, ZFrac);
			const float BaseRx = 14.0f;
			const float BaseRy = 10.0f;
			float X = BaseRx * FMath::Cos(Ang);
			float Y = BaseRy * FMath::Sin(Ang);
			// Add bilateral anterior bust mounds centered at X = +-7.5 cm, Z = 122 cm (+6.8 cm forward relief with distinct 38 mm sternum valley)
			if (Y > 0.0f && Z >= 110.0f && Z <= 134.0f)
			{
				const float Dz = (Z - 122.0f) / 7.2f;
				const float DxL = (X - 7.5f) / 3.2f;
				const float DxR = (X + 7.5f) / 3.2f;
				const float Bump = 6.8f * (FMath::Exp(-0.5f * (DxL * DxL + Dz * Dz)) + FMath::Exp(-0.5f * (DxR * DxR + Dz * Dz)));
				Y += Bump;
			}
			return FVector3f(X, Y, Z);
		};

		TStrongObjectPtr<USkeletalMesh> BodyMesh = BuildGridCylinderSkelMesh(
			TEXT("W3_DrapeBody"), BaseSkel.Get(), SkinMat.Get(), 40, 48, BodyMoundPos, SimpleTorsoWeights);

		// 13a: Clean taut woven tunic spanning straight across sternum & hanging plumb below bust
		auto CleanTunicPos = [&](int32 r, int32 s, float ZFrac, float Ang) -> FVector3f
		{
			FVector3f P = BodyMoundPos(r, s, ZFrac, Ang);
			const FVector2f RadDir(FMath::Cos(Ang), FMath::Sin(Ang));
			P.X += RadDir.X * 0.7f;
			P.Y += RadDir.Y * 0.7f;
			if (P.Y > 0.0f)
			{
				// Straight woven sternum bridge across |X| <= 7.5 cm at bust height + plumb hang below Z=122
				// Note: at X = +-7.5 cm on BaseRx=14/BaseRy=10, BaseY = 10 * sqrt(1 - (7.5/14)^2) = 8.44 cm -> CrestY = 8.44 + 6.8 + 0.6 = 15.84 cm
				const float BustCrestY = 15.84f;
				if (P.Z >= 112.0f && P.Z <= 132.0f && FMath::Abs(P.X) <= 7.5f)
				{
					const float Dz = FMath::Clamp(1.0f - FMath::Abs(P.Z - 122.0f) / 10.0f, 0.0f, 1.0f);
					const float SpanTargetY = FMath::Lerp(P.Y, BustCrestY - 0.15f, Dz);
					P.Y = FMath::Max(P.Y, SpanTargetY);
				}
				else if (P.Z < 122.0f && P.Z >= 62.0f && FMath::Abs(P.X) <= 10.0f)
				{
					const float LatFade = FMath::Clamp(1.0f - (FMath::Abs(P.X) - 6.0f) / 5.0f, 0.0f, 1.0f);
					P.Y = FMath::Max(P.Y, FMath::Lerp(P.Y, BustCrestY - 0.35f, LatFade * 0.85f));
				}
			}
			return P;
		};
		TStrongObjectPtr<USkeletalMesh> CleanTunicMesh = BuildGridCylinderSkelMesh(
			TEXT("W3_CleanTunic"), BaseSkel.Get(), LinenMat.Get(), 40, 48, CleanTunicPos, SimpleTorsoWeights);

		// 13b: Vacuum-cleft shrink-wrapped tunic (sternum glued down to ribcage valley)
		auto CleftTunicPos = [&](int32 r, int32 s, float ZFrac, float Ang) -> FVector3f
		{
			FVector3f P = BodyMoundPos(r, s, ZFrac, Ang);
			const FVector2f RadDir(FMath::Cos(Ang), FMath::Sin(Ang));
			P.X += RadDir.X * 0.55f;
			P.Y += RadDir.Y * 0.55f;
			return P;
		};
		TStrongObjectPtr<USkeletalMesh> CleftTunicMesh = BuildGridCylinderSkelMesh(
			TEXT("W3_CleftTunic"), BaseSkel.Get(), LinenMat.Get(), 40, 48, CleftTunicPos, SimpleTorsoWeights);

		// 13c: Outward-bowed sternum bridge (+1.85 cm ahead of L-R bust crest chord!) + floating waist cinch belt (+3.4 cm hover)
		auto BowedTunicPos = [&](int32 r, int32 s, float ZFrac, float Ang) -> FVector3f
		{
			FVector3f P = CleanTunicPos(r, s, ZFrac, Ang);
			if (P.Y > 0.0f && P.Z >= 113.0f && P.Z <= 131.0f && FMath::Abs(P.X) < 7.2f)
			{
				const float MidFactor = FMath::Cos((P.X / 7.2f) * (0.5f * PI));
				const float ZFactor = FMath::Clamp(1.0f - FMath::Abs(P.Z - 122.0f) / 9.0f, 0.0f, 1.0f);
				P.Y += 1.85f * MidFactor * ZFactor; // +18.5 mm outward convex sternum bow!
			}
			return P;
		};
		TStrongObjectPtr<USkeletalMesh> BowedTunicMesh = BuildGridCylinderSkelMesh(
			TEXT("W3_BowedTunic"), BaseSkel.Get(), LinenMat.Get(), 40, 48, BowedTunicPos, SimpleTorsoWeights);

		auto FloatingCinchPos = [&](int32 r, int32 s, float ZFrac, float Ang) -> FVector3f
		{
			const float Z = FMath::Lerp(101.0f, 108.0f, ZFrac);
			const float TunicFrac = (Z - 55.0f) / (140.0f - 55.0f);
			FVector3f Base = BowedTunicPos(r, s, TunicFrac, Ang);
			Base.Z = Z;
			Base.X += FMath::Cos(Ang) * 3.4f;
			Base.Y += FMath::Sin(Ang) * 3.4f;
			return Base;
		};
		TStrongObjectPtr<USkeletalMesh> FloatingCinchMesh = BuildGridCylinderSkelMesh(
			TEXT("W3_FloatingCinch"), BaseSkel.Get(), LinenMat.Get(), 8, 36, FloatingCinchPos, SimpleTorsoWeights);

		USkeletalMeshComponent* BodyComp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		BodyComp->SetSkeletalMesh(BodyMesh.Get());
		Scene.AddComponent(BodyComp, FTransform::Identity);
		BodyComp->RefreshBoneTransforms(nullptr);

		USkeletalMeshComponent* CleanComp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		CleanComp->SetSkeletalMesh(CleanTunicMesh.Get());
		Scene.AddComponent(CleanComp, FTransform::Identity);
		CleanComp->RefreshBoneTransforms(nullptr);

		const FString DrapePng = TempDir / TEXT("w3_drape_clean.png");
		const FADODrapeAndLayeringReport CleanRep = Sub->RunDrapeAndLayeringDataOptics(
			BodyComp, CleanComp, nullptr, nullptr, -1.0f, DrapePng, 384);
		TestTrue(FString::Printf(TEXT("13a Clean woven tunic passes (code=%s, span=%.3f, bow=%.2fmm, lip=%.1fdeg)"),
			*CleanRep.FailureCode, CleanRep.SternumBridgeSpanRatio, CleanRep.SternumBridgeOutwardBowMm, CleanRep.UnderbustLipDepartureDeg),
			CleanRep.bPassed);
		TestTrue(FString::Printf(TEXT("13a SternumBridgeSpanRatio in [0.70, 1.04] (actual %.3f)"), CleanRep.SternumBridgeSpanRatio),
			CleanRep.SternumBridgeSpanRatio >= 0.70f && CleanRep.SternumBridgeSpanRatio <= 1.04f);
		TestTrue(TEXT("13a 4-panel Drape PNG written (> 4 KB)"), IFileManager::Get().FileSize(*DrapePng) > 4096);
		CopyStripIfRequested(DrapePng, KeepDir, TEXT("01_drape_and_layering.png"));

		USkeletalMeshComponent* CleftComp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		CleftComp->SetSkeletalMesh(CleftTunicMesh.Get());
		Scene.AddComponent(CleftComp, FTransform::Identity);
		CleftComp->RefreshBoneTransforms(nullptr);

		const FADODrapeAndLayeringReport CleftRep = Sub->RunDrapeAndLayeringDataOptics(BodyComp, CleftComp, nullptr, nullptr, -1.0f, TEXT(""), 384);
		TestFalse(TEXT("13b Vacuum-cleft shrink-wrapped tunic fails"), CleftRep.bPassed);
		TestTrue(FString::Printf(TEXT("13b SternumBridgeSpanRatio < 0.25 (actual %.3f)"), CleftRep.SternumBridgeSpanRatio),
			CleftRep.SternumBridgeSpanRatio < 0.25f);
		TestTrue(TEXT("13b Flags WOVEN_BUST_VACUUM_CLEFT"), CleftRep.FailureCodes.Contains(TEXT("WOVEN_BUST_VACUUM_CLEFT")));

		USkeletalMeshComponent* BowedComp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		BowedComp->SetSkeletalMesh(BowedTunicMesh.Get());
		Scene.AddComponent(BowedComp, FTransform::Identity);
		BowedComp->RefreshBoneTransforms(nullptr);

		USkeletalMeshComponent* CinchComp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		CinchComp->SetSkeletalMesh(FloatingCinchMesh.Get());
		Scene.AddComponent(CinchComp, FTransform::Identity);
		CinchComp->RefreshBoneTransforms(nullptr);

		const FADODrapeAndLayeringReport BowedRep = Sub->RunDrapeAndLayeringDataOptics(BodyComp, BowedComp, CinchComp, nullptr, -1.0f, TEXT(""), 384);
		TestFalse(TEXT("13c Outward-bowed sternum + floating cinch fails"), BowedRep.bPassed);
		TestTrue(FString::Printf(TEXT("13c SternumBridgeOutwardBowMm >= 5.0 mm (actual %.2f)"), BowedRep.SternumBridgeOutwardBowMm),
			BowedRep.SternumBridgeOutwardBowMm >= 5.0f);
		TestTrue(TEXT("13c Flags STERNUM_BRIDGE_OUTWARD_BOW"), BowedRep.FailureCodes.Contains(TEXT("STERNUM_BRIDGE_OUTWARD_BOW")));
		TestTrue(FString::Printf(TEXT("13c CinchHorizonGapP90Mm >= 24.0 mm (actual %.2f)"), BowedRep.CinchHorizonGapP90Mm),
			BowedRep.CinchHorizonGapP90Mm >= 24.0f);
		TestTrue(TEXT("13c Flags CINCH_FLOATING_BAND"), BowedRep.FailureCodes.Contains(TEXT("CINCH_FLOATING_BAND")));

		Scene.RemoveComponent(CinchComp);
		Scene.RemoveComponent(BowedComp);
		Scene.RemoveComponent(CleftComp);
		Scene.RemoveComponent(CleanComp);
		Scene.RemoveComponent(BodyComp);
	}

	// ============================================================================================================
	// ITEM 14: ADO_MorphologyOptics (Arm-Free Horizontal Loops + Double-Valued Overhang Sagittal + mL Continuum)
	// ============================================================================================================
	{
		auto BaseChestPos = [](int32 /*r*/, int32 /*s*/, float ZFrac, float Ang) -> FVector3f
		{
			const float Z = FMath::Lerp(80.0f, 142.0f, ZFrac);
			float X = 14.0f * FMath::Cos(Ang);
			float Y = 9.5f * FMath::Sin(Ang);
			if (Y > 0.0f && Z >= 110.0f && Z <= 134.0f)
			{
				const float Dz = (Z - 122.0f) / 6.2f;
				const float DxL = (X - 6.5f) / 3.1f;
				const float DxR = (X + 6.5f) / 3.1f;
				Y += 2.6f * (FMath::Exp(-0.5f * (DxL * DxL + Dz * Dz)) + FMath::Exp(-0.5f * (DxR * DxR + Dz * Dz)));
			}
			return FVector3f(X, Y, Z);
		};

		TStrongObjectPtr<USkeletalMesh> MorphMesh = BuildGridCylinderSkelMesh(
			TEXT("W3_MorphBody"), BaseSkel.Get(), SkinMat.Get(), 48, 56, BaseChestPos, SimpleTorsoWeights, /*bAppendArmIslands=*/true);

		// Register clean teardrop overhanging UMorphTarget ("BustClean") on LOD0
		const FSkeletalMeshRenderData* MorphRD = MorphMesh->GetResourceForRendering();
		if (MorphRD && MorphRD->LODRenderData.Num() > 0)
		{
			const FSkeletalMeshLODRenderData& L0 = MorphRD->LODRenderData[0];
			const int32 NumV = static_cast<int32>(L0.StaticVertexBuffers.PositionVertexBuffer.GetNumVertices());

			UMorphTarget* CleanMT = NewObject<UMorphTarget>(MorphMesh.Get(), FName(TEXT("BustClean")));
			TArray<FMorphTargetLODModel>& CleanModels = CleanMT->GetMorphLODModels();
			CleanModels.SetNum(1);
			CleanModels[0].NumBaseMeshVerts = NumV;
			CleanModels[0].bGeneratedByEngine = false;
			for (int32 v = 0; v < NumV; ++v)
			{
				const FVector3f P = L0.StaticVertexBuffers.PositionVertexBuffer.VertexPosition(v);
				if (FMath::Abs(P.X) > 15.5f || P.Y <= 0.0f || P.Z < 109.0f || P.Z > 135.0f) continue;
				const float Dz = (P.Z - 122.0f) / 6.2f;
				const float DxL = (P.X - 6.5f) / 3.4f;
				const float DxR = (P.X + 6.5f) / 3.4f;
				const float W = FMath::Exp(-0.5f * (DxL * DxL + Dz * Dz)) + FMath::Exp(-0.5f * (DxR * DxR + Dz * Dz));
				if (W > 0.02f)
				{
					// Smooth forward + slight natural gravity teardrop droop (creating true double-valued IMF overhang!)
					FMorphTargetDelta D;
					D.SourceIdx = static_cast<uint32>(v);
					D.PositionDelta = FVector3f(0.0f, 5.2f * W, -1.6f * W * FMath::Clamp((124.0f - P.Z) / 8.0f, 0.0f, 1.0f));
					D.TangentZDelta = FVector3f::ZeroVector;
					CleanModels[0].Vertices.Add(D);
					if (!CleanModels[0].SectionIndices.Contains(0)) CleanModels[0].SectionIndices.Add(0);
				}
			}
			RegisterMorphTargetAndRebuildGpuResources(MorphMesh.Get(), CleanMT);
		}

		USkeletalMeshComponent* MorphComp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		MorphComp->SetSkeletalMesh(MorphMesh.Get());
		MorphComp->SetMorphTarget(FName(TEXT("BustClean")), 0.33f);
		Scene.AddComponent(MorphComp, FTransform::Identity);
		MorphComp->RefreshBoneTransforms(nullptr);

		const FString MorphPng = TempDir / TEXT("w3_morphology_continuum.png");
		const FADOMorphologyOpticsReport CleanMorphRep = Sub->AuditAnatomicalCrossSectionsAndContinuumOptics(
			MorphComp, 0, -1000.0f, TEXT("Base:0.0,BustClean:0.5,BustClean:1.0"),
			38.0f, 28.0f, 26.0f, 72.0f, 2.5f, MorphPng, 384);
		TestTrue(FString::Printf(TEXT("14a Clean teardrop continuum passes (code=%s, splay=%.1fdeg, plank=%.1fmm, vol=%.1fmL)"),
			*CleanMorphRep.FailureCode, CleanMorphRep.BilateralApexSplayAngleDeg, CleanMorphRep.BottomFlatPlankSpanMm, CleanMorphRep.TotalMoundVolumeMl),
			CleanMorphRep.bPassed);
		TestTrue(TEXT("14a Excluded arm-weighted triangles (>= 16)"), CleanMorphRep.ArmExcludedTriangleCount >= 16);
		TestEqual(TEXT("14a Evaluated 3 continuum tiers"), CleanMorphRep.ContinuumTiers.Num(), 3);
		if (CleanMorphRep.ContinuumTiers.Num() == 3)
		{
			TestTrue(FString::Printf(TEXT("14a Strictly monotonic mL volume growth (%.1f < %.1f < %.1f)"),
				CleanMorphRep.ContinuumTiers[0].TotalMoundVolumeMl,
				CleanMorphRep.ContinuumTiers[1].TotalMoundVolumeMl,
				CleanMorphRep.ContinuumTiers[2].TotalMoundVolumeMl),
				CleanMorphRep.bContinuumMonotonic &&
				CleanMorphRep.ContinuumTiers[0].TotalMoundVolumeMl < CleanMorphRep.ContinuumTiers[1].TotalMoundVolumeMl &&
				CleanMorphRep.ContinuumTiers[1].TotalMoundVolumeMl < CleanMorphRep.ContinuumTiers[2].TotalMoundVolumeMl);
		}
		TestTrue(TEXT("14a Restored caller's pre-audit MorphTarget curve weight (0.33)"),
			FMath::IsNearlyEqual(MorphComp->GetMorphTarget(FName(TEXT("BustClean"))), 0.33f, 0.01f));
		TestTrue(TEXT("14a 4-panel Morphology PNG written (> 4 KB)"), IFileManager::Get().FileSize(*MorphPng) > 4096);
		CopyStripIfRequested(MorphPng, KeepDir, TEXT("02_morphology_cross_sections.png"));

		// 14b: Defective ~50-deg splayed + ~50 mm flat horizontal bottom box-shelf chest + non-monotonic tier order
		auto BoxySplayedChestPos = [](int32 /*r*/, int32 /*s*/, float ZFrac, float Ang) -> FVector3f
		{
			const float Z = FMath::Lerp(80.0f, 142.0f, ZFrac);
			float X = 14.0f * FMath::Cos(Ang);
			float Y = 9.5f * FMath::Sin(Ang);
			if (Y > 0.0f && Z >= 114.0f && Z <= 132.0f && FMath::Abs(X) >= 3.0f)
			{
				const float LatNorm = FMath::Clamp((FMath::Abs(X) - 3.0f) / 10.0f, 0.0f, 1.0f);
				const float BoxProfile = FMath::Sin(LatNorm * PI);
				const float SignX = (X >= 0.0f) ? 1.0f : -1.0f;
				// Across Z in [114.0 .. 118.5], keep Z dead-flat at 114.0 while ramping protrusion 0->1 from ribcage wall to outer box edge!
				const float UndersideRamp = (Z < 118.5f) ? FMath::Clamp((Z - 114.0f) / 4.5f, 0.0f, 1.0f) : 1.0f;
				X += SignX * 10.4f * BoxProfile * UndersideRamp;
				Y += 4.3f * BoxProfile * UndersideRamp;
				if (Z < 118.5f)
				{
					return FVector3f(X, Y, 114.0f);
				}
			}
			return FVector3f(X, Y, Z);
		};
		TStrongObjectPtr<USkeletalMesh> BadMorphMesh = BuildGridCylinderSkelMesh(
			TEXT("W3_BadMorphBody"), BaseSkel.Get(), SkinMat.Get(), 56, 64, BoxySplayedChestPos, SimpleTorsoWeights);

		const FADOMorphologyOpticsReport BadMorphRep = Sub->AuditAnatomicalCrossSectionsAndContinuumOptics(
			BadMorphMesh.Get(), 0, 122.0f, TEXT(""), 38.0f, 28.0f, 26.0f, 72.0f, 2.5f, TEXT(""), 384);
		TestFalse(TEXT("14b Splayed + flat-bottom plank chest fails"), BadMorphRep.bPassed);
		TestTrue(FString::Printf(TEXT("14b BilateralApexSplayAngleDeg > 38 deg (actual %.1f)"), BadMorphRep.BilateralApexSplayAngleDeg),
			BadMorphRep.BilateralApexSplayAngleDeg > 38.0f);
		TestTrue(FString::Printf(TEXT("14b BottomFlatPlankSpanMm > 28 mm (actual %.1f)"), BadMorphRep.BottomFlatPlankSpanMm),
			BadMorphRep.BottomFlatPlankSpanMm > 28.0f);
		TestTrue(TEXT("14b Flags MORPH_EXCESSIVE_LATERAL_APEX_SPLAY"),
			BadMorphRep.FailureCodes.Contains(TEXT("MORPH_EXCESSIVE_LATERAL_APEX_SPLAY")));
		TestTrue(TEXT("14b Flags MORPH_FLAT_HORIZONTAL_UNDERSIDE_PLANK"),
			BadMorphRep.FailureCodes.Contains(TEXT("MORPH_FLAT_HORIZONTAL_UNDERSIDE_PLANK")));

		// Non-monotonic continuum order check on MorphComp
		const FADOMorphologyOpticsReport NonMonoRep = Sub->AuditAnatomicalCrossSectionsAndContinuumOptics(
			MorphComp, 0, -1000.0f, TEXT("Base:0.0,BustClean:1.0,BustClean:0.2"),
			38.0f, 28.0f, 26.0f, 72.0f, 2.5f, TEXT(""), 256);
		TestFalse(TEXT("14c Non-monotonic continuum fails"), NonMonoRep.bPassed);
		TestFalse(TEXT("14c bContinuumMonotonic == false"), NonMonoRep.bContinuumMonotonic);
		TestTrue(TEXT("14c Flags MORPH_CONTINUUM_VOLUME_NON_MONOTONIC"),
			NonMonoRep.FailureCodes.Contains(TEXT("MORPH_CONTINUUM_VOLUME_NON_MONOTONIC")));

		Scene.RemoveComponent(MorphComp);
	}

	// ============================================================================================================
	// ITEM 15: ADO_BareSkinOptics (Live-GPU + -NullRHI Analytical Baked Grey Underwear + Waistband Seam + Params)
	// ============================================================================================================
	{
		// Smooth humanoid trunk Z in [55 .. 142]: V = 1.0 at Z=142, V = 0.0 at Z=55.
		// PelvisZ = 95, TorsoLen = 42 -> BriefLegZ ~= 85.8 (V ~= 0.646), WaistbandZ ~= 101.7 (V ~= 0.463).
		auto SmoothTrunkPos = [](int32 /*r*/, int32 /*s*/, float ZFrac, float Ang) -> FVector3f
		{
			const float Z = FMath::Lerp(55.0f, 142.0f, ZFrac);
			return FVector3f(14.0f * FMath::Cos(Ang), 10.5f * FMath::Sin(Ang), Z);
		};

		TStrongObjectPtr<UTexture2D> CleanAlbedoTex = BuildProceduralBgra8Texture(
			TEXT("W3_CleanSkinBC"), 128, 256, /*bSRGB=*/true, TC_Default,
			[](int32 /*x*/, int32 /*y*/) -> FColor { return FColor(206, 146, 118, 255); });
		TStrongObjectPtr<UTexture2D> CleanNormalTex = BuildProceduralBgra8Texture(
			TEXT("W3_CleanSkinN"), 128, 256, /*bSRGB=*/false, TC_Normalmap,
			[](int32 /*x*/, int32 /*y*/) -> FColor { return FColor(128, 128, 255, 255); });
		TStrongObjectPtr<UTexture2D> CleanSrmfTex = BuildProceduralBgra8Texture(
			TEXT("W3_CleanSkinSRMF"), 128, 256, /*bSRGB=*/false, TC_Masks,
			[](int32 /*x*/, int32 /*y*/) -> FColor { return FColor(128, 115, 0, 255); }); // G = 115/255 = 0.45 roughness

		TStrongObjectPtr<UMaterial> CleanBareSkinMat = BuildTexturedBareSkinMaterial(
			TEXT("W3_CleanBareSkinMat"), CleanAlbedoTex.Get(), CleanNormalTex.Get(), CleanSrmfTex.Get(), /*DefaultUnderwearOpacity=*/0.0f);
		TStrongObjectPtr<USkeletalMesh> CleanSkinMesh = BuildGridCylinderSkelMesh(
			TEXT("W3_CleanBareSkinMesh"), BaseSkel.Get(), CleanBareSkinMat.Get(), 48, 40, SmoothTrunkPos, SimpleTorsoWeights);

		USkeletalMeshComponent* CleanSkinComp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		CleanSkinComp->SetSkeletalMesh(CleanSkinMesh.Get());
		Scene.AddComponent(CleanSkinComp, FTransform::Identity);
		CleanSkinComp->RefreshBoneTransforms(nullptr);

		const FString BareSkinPng = TempDir / TEXT("w3_bare_skin_clean.png");
		const FADOBareSkinOpticsReport CleanSkinRep = Sub->AuditCharacterBareSkinAndTexturePurity(
			CleanSkinComp, 384, 0.48f, 0.22f, 14.0f, 0.18f, 6.5f, BareSkinPng);
		TestTrue(FString::Printf(TEXT("15a Clean chromatic bare skin passes (code=%s, refChroma=%.3f, ratio=%.2f, normStep=%.1fdeg)"),
			*CleanSkinRep.FailureCode, CleanSkinRep.ReferenceSkinChroma, CleanSkinRep.PelvisToSkinChromaRatio, CleanSkinRep.MaxGarmentHorizonNormalStepDeg),
			CleanSkinRep.bPassed);
		TestTrue(FString::Printf(TEXT("15a ReferenceSkinChroma in [0.35, 0.52] (actual %.3f | %s)"), CleanSkinRep.ReferenceSkinChroma, *CleanSkinRep.SummaryLog),
			CleanSkinRep.ReferenceSkinChroma >= 0.35f && CleanSkinRep.ReferenceSkinChroma <= 0.52f);
		TestTrue(FString::Printf(TEXT("15a PelvisToSkinChromaRatio in [0.90, 1.10] (actual %.3f)"), CleanSkinRep.PelvisToSkinChromaRatio),
			CleanSkinRep.PelvisToSkinChromaRatio >= 0.90f && CleanSkinRep.PelvisToSkinChromaRatio <= 1.10f);
		TestTrue(TEXT("15a 4-panel Bare-Skin Purity PNG written (> 4 KB)"), IFileManager::Get().FileSize(*BareSkinPng) > 4096);
		CopyStripIfRequested(BareSkinPng, KeepDir, TEXT("03_bare_skin_purity.png"));

		// 15b: Baked MetaHuman grey underwear shorts in pelvis UV band + baked waistband normal/SRMF seam + Underwear_Opacity=1.0
		// WaistbandZ ~= 101.7 -> ZFrac = (101.7-55)/(142-55) = 0.537 -> V = 1 - 0.537 = 0.463 (Y ~= 118 in 256-tall texture)
		// BriefLegZ  ~= 85.8  -> ZFrac = (85.8-55)/87 = 0.354 -> V = 0.646 (Y ~= 165 in 256-tall texture)
		TStrongObjectPtr<UTexture2D> GreyUnderwearAlbedoTex = BuildProceduralBgra8Texture(
			TEXT("W3_GreyUnderwearBC"), 128, 256, /*bSRGB=*/true, TC_Default,
			[](int32 /*x*/, int32 y) -> FColor
			{
				if (y >= 118 && y <= 165)
				{
					return FColor(118, 118, 120, 255); // Achromatic grey underwear shorts!
				}
				return FColor(206, 146, 118, 255);
			});
		TStrongObjectPtr<UTexture2D> WaistbandSeamNormalTex = BuildProceduralBgra8Texture(
			TEXT("W3_WaistbandSeamN"), 128, 256, /*bSRGB=*/false, TC_Normalmap,
			[](int32 /*x*/, int32 y) -> FColor
			{
				// Sharp 35-deg vertical waistband normal ridge right across smooth 3D mesh at y in [117..119]
				if (y >= 117 && y <= 119)
				{
					return FColor(128, 212, 205, 255);
				}
				return FColor(128, 128, 255, 255);
			});
		TStrongObjectPtr<UTexture2D> WaistbandSeamSrmfTex = BuildProceduralBgra8Texture(
			TEXT("W3_WaistbandSeamSRMF"), 128, 256, /*bSRGB=*/false, TC_Masks,
			[](int32 /*x*/, int32 y) -> FColor
			{
				const uint8 RoughG = (y >= 118 && y <= 165) ? 225 : 105; // 0.41 skin -> 0.88 matte cotton briefs!
				return FColor(128, RoughG, 0, 255);
			});

		TStrongObjectPtr<UMaterial> DirtyBareSkinMat = BuildTexturedBareSkinMaterial(
			TEXT("W3_DirtyBareSkinMat"), GreyUnderwearAlbedoTex.Get(), WaistbandSeamNormalTex.Get(), WaistbandSeamSrmfTex.Get(), /*DefaultUnderwearOpacity=*/1.0f);
		TStrongObjectPtr<USkeletalMesh> DirtySkinMesh = BuildGridCylinderSkelMesh(
			TEXT("W3_DirtyBareSkinMesh"), BaseSkel.Get(), DirtyBareSkinMat.Get(), 48, 40, SmoothTrunkPos, SimpleTorsoWeights);

		USkeletalMeshComponent* DirtySkinComp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		DirtySkinComp->SetSkeletalMesh(DirtySkinMesh.Get());
		Scene.AddComponent(DirtySkinComp, FTransform::Identity);
		DirtySkinComp->RefreshBoneTransforms(nullptr);

		const FADOBareSkinOpticsReport DirtySkinRep = Sub->AuditCharacterBareSkinAndTexturePurity(
			DirtySkinComp, 384, 0.48f, 0.22f, 14.0f, 0.18f, 6.5f, TEXT(""));
		TestFalse(TEXT("15b Baked grey underwear + waistband seam + Underwear_Opacity=1.0 fails"), DirtySkinRep.bPassed);
		TestTrue(FString::Printf(TEXT("15b PelvisToSkinChromaRatio < 0.25 (actual %.3f | %s)"), DirtySkinRep.PelvisToSkinChromaRatio, *DirtySkinRep.SummaryLog),
			DirtySkinRep.PelvisToSkinChromaRatio < 0.25f);
		TestTrue(TEXT("15b Flags SKIN_ACTIVE_UNDERWEAR_MASK_OR_BODY_HIDER"),
			DirtySkinRep.FailureCodes.Contains(TEXT("SKIN_ACTIVE_UNDERWEAR_MASK_OR_BODY_HIDER")));
		TestTrue(TEXT("15b Flags SKIN_BAKED_GREY_UNDERWEAR_ALBEDO"),
			DirtySkinRep.FailureCodes.Contains(TEXT("SKIN_BAKED_GREY_UNDERWEAR_ALBEDO")));
		TestTrue(FString::Printf(TEXT("15b Flags SKIN_BAKED_GARMENT_NORMAL_OR_ROUGHNESS_IMPRESSION (normStep=%.1fdeg, roughStep=%.2f)"),
			DirtySkinRep.MaxGarmentHorizonNormalStepDeg, DirtySkinRep.MaxGarmentHorizonRoughnessStep),
			DirtySkinRep.FailureCodes.Contains(TEXT("SKIN_BAKED_GARMENT_NORMAL_OR_ROUGHNESS_IMPRESSION")));

		Scene.RemoveComponent(DirtySkinComp);
		Scene.RemoveComponent(CleanSkinComp);
	}

	// ============================================================================================================
	// ITEM 16: ADO_BodyGloveOptics (Dual-State Conformity, Radial Slack, Air Pocket, LOD Collapse & Sheer X-Ray)
	// ============================================================================================================
	{
		// Dense chest patch around (X=7.5, Y=12.0, Z=122.0) with 2 LODs so cross-LOD MorphLODModels survival is tested!
		auto SmoothChestApexPos = [](int32 /*r*/, int32 /*s*/, float ZFrac, float Ang) -> FVector3f
		{
			const float Z = FMath::Lerp(110.0f, 134.0f, ZFrac);
			return FVector3f(14.0f * FMath::Cos(Ang), 12.0f * FMath::Sin(Ang), Z);
		};

		TStrongObjectPtr<USkeletalMesh> GloveBodyMesh = BuildGridCylinderSkelMesh(
			TEXT("W3_GloveBody"), BaseSkel.Get(), SkinMat.Get(), 48, 72, SmoothChestApexPos, SimpleTorsoWeights, false, false, 16.0f, /*NumLods=*/2);

		auto GarmentBasePos = [&](int32 r, int32 s, float ZFrac, float Ang) -> FVector3f
		{
			FVector3f P = SmoothChestApexPos(r, s, ZFrac, Ang);
			P.X += 0.08f * FMath::Cos(Ang);
			P.Y += 0.08f * FMath::Sin(Ang); // 0.8 mm flush skin-tight knit offset
			return P;
		};
		TStrongObjectPtr<USkeletalMesh> CleanGloveMesh = BuildGridCylinderSkelMesh(
			TEXT("W3_CleanGlove"), BaseSkel.Get(), LinenMat.Get(), 48, 72, GarmentBasePos, SimpleTorsoWeights, false, false, 16.0f, /*NumLods=*/2);
		TStrongObjectPtr<USkeletalMesh> BadGloveMesh = BuildGridCylinderSkelMesh(
			TEXT("W3_BadGlove"), BaseSkel.Get(), LinenMat.Get(), 48, 72, GarmentBasePos, SimpleTorsoWeights, false, false, 16.0f, /*NumLods=*/2);

		const FVector3f ApexTarget(0.0f, 12.0f, 122.0f); // Ang = PI/2 front midline

		auto PopulateColdMorph = [&](USkeletalMesh* TargetMesh, bool bAddAirPocketAndRadialSlack, bool bDropLod1Deltas)
		{
			const FSkeletalMeshRenderData* RD = TargetMesh->GetResourceForRendering();
			if (!RD) return;
			UMorphTarget* MT = NewObject<UMorphTarget>(TargetMesh, FName(TEXT("ColdApex")));
			TArray<FMorphTargetLODModel>& Models = MT->GetMorphLODModels();
			Models.SetNum(RD->LODRenderData.Num());

			for (int32 LodIdx = 0; LodIdx < RD->LODRenderData.Num(); ++LodIdx)
			{
				Models[LodIdx].NumBaseMeshVerts = static_cast<int32>(RD->LODRenderData[LodIdx].StaticVertexBuffers.PositionVertexBuffer.GetNumVertices());
				Models[LodIdx].bGeneratedByEngine = false;
				if (LodIdx == 1 && bDropLod1Deltas)
				{
					continue; // Simulates LOD1 MorphLODModels collapse during UV0/LOD remap!
				}
				for (int32 v = 0; v < Models[LodIdx].NumBaseMeshVerts; ++v)
				{
					const FVector3f P = RD->LODRenderData[LodIdx].StaticVertexBuffers.PositionVertexBuffer.VertexPosition(v);
					if (P.Y < 4.0f) continue;
					const float Du = P.X - ApexTarget.X;
					const float Dv = P.Z - ApexTarget.Z;
					const float R = FMath::Sqrt(Du * Du + Dv * Dv);
					if (R > 5.5f) continue;

					float OutCm = 0.50f * FMath::Exp(-0.5f * (R / 1.15f) * (R / 1.15f)); // +5.0 mm smooth Gaussian apex
					if (bAddAirPocketAndRadialSlack)
					{
						// Add +4.8 mm floating tent air-pocket at crown + 6-wave 2.4 mm radial slack wedges on skirt!
						OutCm += 0.48f * FMath::Exp(-0.5f * (R / 1.8f) * (R / 1.8f));
						if (R >= 0.7f && R <= 3.2f)
						{
							const float Theta = FMath::Atan2(Dv, Du);
							OutCm += 0.24f * FMath::Cos(6.0f * Theta);
						}
					}
					if (FMath::Abs(OutCm) > 0.015f)
					{
						FMorphTargetDelta D;
						D.SourceIdx = static_cast<uint32>(v);
						D.PositionDelta = FVector3f(0.0f, OutCm, 0.0f);
						// Also tilt shading normal on flanks so clean control rotates normals with 3D geometry
						const FVector3f GradDir = (R > 0.1f) ? FVector3f(-Du / R, 0.0f, -Dv / R) : FVector3f::ZeroVector;
						D.TangentZDelta = GradDir * (OutCm * 0.65f);
						Models[LodIdx].Vertices.Add(D);
						if (!Models[LodIdx].SectionIndices.Contains(0)) Models[LodIdx].SectionIndices.Add(0);
					}
				}
			}
			RegisterMorphTargetAndRebuildGpuResources(TargetMesh, MT);
		};

		PopulateColdMorph(GloveBodyMesh.Get(), /*bAddAirPocketAndRadialSlack=*/false, /*bDropLod1Deltas=*/false);
		PopulateColdMorph(CleanGloveMesh.Get(), /*bAddAirPocketAndRadialSlack=*/false, /*bDropLod1Deltas=*/false);
		PopulateColdMorph(BadGloveMesh.Get(), /*bAddAirPocketAndRadialSlack=*/true, /*bDropLod1Deltas=*/true);

		USkeletalMeshComponent* GloveBodyComp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		GloveBodyComp->SetSkeletalMesh(GloveBodyMesh.Get());
		Scene.AddComponent(GloveBodyComp, FTransform::Identity);
		GloveBodyComp->RefreshBoneTransforms(nullptr);

		USkeletalMeshComponent* CleanGloveComp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		CleanGloveComp->SetSkeletalMesh(CleanGloveMesh.Get());
		Scene.AddComponent(CleanGloveComp, FTransform::Identity);
		CleanGloveComp->RefreshBoneTransforms(nullptr);

		const FString BodyGlovePng = TempDir / TEXT("w3_body_glove_xray.png");
		const FADOBodyGloveOpticsReport CleanGloveRep = Sub->RunTransitionalGarmentConformityOptics(
			GloveBodyComp, CleanGloveComp, nullptr, FName(TEXT("ColdApex")), 1.0f,
			NAME_None, FVector(0.0, 12.0, 122.0), 5.0f, 1.2f, 2.2f, 3.0f, 384, BodyGlovePng);
		TestTrue(FString::Printf(TEXT("16a Clean dual-state body-glove passes (code=%s, relief=%.2fmm, airGap=%.2fmm, slack=%dw/%.2fmm)"),
			*CleanGloveRep.FailureCode, CleanGloveRep.StateBApexReliefGainMm, CleanGloveRep.TipAirPocketGapMm,
			CleanGloveRep.RadialSlackWedgeWaveCount, CleanGloveRep.MaxRadialSlackAmplitudeMm),
			CleanGloveRep.bPassed);
		TestTrue(FString::Printf(TEXT("16a StateBApexReliefGainMm in [4.0, 6.0] mm (actual %.2f)"), CleanGloveRep.StateBApexReliefGainMm),
			CleanGloveRep.StateBApexReliefGainMm >= 4.0f && CleanGloveRep.StateBApexReliefGainMm <= 6.0f);
		TestTrue(FString::Printf(TEXT("16a TipAirPocketGapMm in [0.2, 1.8] mm (actual %.2f)"), CleanGloveRep.TipAirPocketGapMm),
			CleanGloveRep.TipAirPocketGapMm >= 0.2f && CleanGloveRep.TipAirPocketGapMm <= 1.8f);
		TestEqual(TEXT("16a CollapsedOrExplodedMorphLodCount == 0"), CleanGloveRep.CollapsedOrExplodedMorphLodCount, 0);
		TestTrue(TEXT("16a 4-panel Digital Sheer X-Ray PNG written (> 4 KB)"), IFileManager::Get().FileSize(*BodyGlovePng) > 4096);
		CopyStripIfRequested(BodyGlovePng, KeepDir, TEXT("04_body_glove_sheer_xray.png"));

		USkeletalMeshComponent* BadGloveComp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		BadGloveComp->SetSkeletalMesh(BadGloveMesh.Get());
		Scene.AddComponent(BadGloveComp, FTransform::Identity);
		BadGloveComp->RefreshBoneTransforms(nullptr);

		const FADOBodyGloveOpticsReport BadGloveRep = Sub->RunTransitionalGarmentConformityOptics(
			GloveBodyComp, BadGloveComp, nullptr, FName(TEXT("ColdApex")), 1.0f,
			NAME_None, FVector(0.0, 12.0, 122.0), 5.0f, 1.2f, 2.2f, 3.0f, 384, TEXT(""));
		TestFalse(TEXT("16b Air-pocket + 6-wave radial slack + dropped LOD1 morph fails"), BadGloveRep.bPassed);
		TestTrue(FString::Printf(TEXT("16b TipAirPocketGapMm >= 4.0 mm (actual %.2f)"), BadGloveRep.TipAirPocketGapMm),
			BadGloveRep.TipAirPocketGapMm >= 4.0f);
		TestTrue(TEXT("16b Flags CONFORM_APEX_TIP_AIR_POCKET_OR_LEDGE"),
			BadGloveRep.FailureCodes.Contains(TEXT("CONFORM_APEX_TIP_AIR_POCKET_OR_LEDGE")));
		TestTrue(TEXT("16b Flags CONFORM_RADIAL_SLACK_WEDGE_BUNCHING"),
			BadGloveRep.FailureCodes.Contains(TEXT("CONFORM_RADIAL_SLACK_WEDGE_BUNCHING")));
		TestTrue(TEXT("16b Flags CONFORM_MORPH_LOD_REMAP_COLLAPSE"),
			BadGloveRep.FailureCodes.Contains(TEXT("CONFORM_MORPH_LOD_REMAP_COLLAPSE")));

		Scene.RemoveComponent(BadGloveComp);
		Scene.RemoveComponent(CleanGloveComp);
		Scene.RemoveComponent(GloveBodyComp);
	}

	// ============================================================================================================
	// ITEM 17: ADO_AnimPipelineOptics (Linked CDO Pin-Clobber, Skeleton Retarget Starve, Twist & Girdle Plunge)
	// ============================================================================================================
	{
		TStrongObjectPtr<USkeleton> CleanAnimSkel = BuildWave3HumanoidSkeleton(TEXT("W3_CleanAnimSkel"));
		const int32 PecLIdx = CleanAnimSkel->GetReferenceSkeleton().FindBoneIndex(TEXT("clavicle_pec_l"));
		const int32 PecRIdx = CleanAnimSkel->GetReferenceSkeleton().FindBoneIndex(TEXT("clavicle_pec_r"));
		if (PecLIdx != INDEX_NONE) CleanAnimSkel->SetBoneTranslationRetargetingMode(PecLIdx, EBoneTranslationRetargetingMode::Animation);
		if (PecRIdx != INDEX_NONE) CleanAnimSkel->SetBoneTranslationRetargetingMode(PecRIdx, EBoneTranslationRetargetingMode::Animation);

		auto SimpleCyl = [](int32 /*r*/, int32 /*s*/, float ZFrac, float Ang) -> FVector3f
		{
			return FVector3f(12.0f * FMath::Cos(Ang), 10.0f * FMath::Sin(Ang), FMath::Lerp(60.0f, 142.0f, ZFrac));
		};
		TStrongObjectPtr<USkeletalMesh> CleanRigMesh = BuildGridCylinderSkelMesh(
			TEXT("W3_CleanAnimMesh"), CleanAnimSkel.Get(), SkinMat.Get(), 20, 24, SimpleCyl, SimpleTorsoWeights);

		USkeletalMeshComponent* CleanRigComp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		CleanRigComp->SetSkeletalMesh(CleanRigMesh.Get());
		Scene.AddComponent(CleanRigComp, FTransform::Identity);
		CleanRigComp->RefreshBoneTransforms(nullptr);

		const FString AnimPipePng = TempDir / TEXT("w3_anim_pipeline.png");
		const FADOAnimPipelineOpticsReport CleanAnimRep = Sub->AuditAnimBlueprintAndCorrectivePipelineOptics(
			CleanRigComp, nullptr, true, 105.0f, 0.045f, 12.0f, AnimPipePng, 384);
		TestTrue(FString::Printf(TEXT("17a Clean humanoid rig passes (code=%s)"), *CleanAnimRep.FailureCode), CleanAnimRep.bPassed);
		TestTrue(TEXT("17a 4-panel AnimPipeline PNG written (> 4 KB)"), IFileManager::Get().FileSize(*AnimPipePng) > 4096);
		CopyStripIfRequested(AnimPipePng, KeepDir, TEXT("05_anim_pipeline_optics.png"));

		// 17b: Construct zero-UHT transient UAnimBlueprintGeneratedClass pair reproducing UE 5.9's
		// FCustomPropertyOptionalPinManager zero-default CDO pin clobber (SubCDO.bEnableBodyCorrectives=true -> Outer=false)
		// AND PostProcess TargetSkeleton mismatch + Skeleton retarget starvation + 135-deg twist + 45 mm clavicle plunge!
		TStrongObjectPtr<USkeleton> MismatchedSkel = BuildWave3HumanoidSkeleton(TEXT("W3_MismatchedPPSkel"));

		UAnimBlueprintGeneratedClass* SubAnimClass = NewObject<UAnimBlueprintGeneratedClass>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UAnimBlueprintGeneratedClass::StaticClass(), TEXT("ABP_SubCorrectives_C")),
			RF_Public | RF_Transient);
		SubAnimClass->SetSuperStruct(UAnimInstance::StaticClass());
		SubAnimClass->TargetSkeleton = CleanAnimSkel.Get();
		FBoolProperty* SubEnableProp = new FBoolProperty(SubAnimClass, FName(TEXT("bEnableBodyCorrectives")));
		SubEnableProp->PropertyFlags |= (CPF_Edit | CPF_BlueprintVisible);
		SubEnableProp->SetBoolSize(sizeof(bool), true);
		SubAnimClass->AddCppProperty(SubEnableProp);
		SubAnimClass->Bind();
		SubAnimClass->StaticLink(true);
		SubAnimClass->AssembleReferenceTokenStream(true);
		UObject* SubCDO = SubAnimClass->GetDefaultObject();
		SubEnableProp->SetPropertyValue_InContainer(SubCDO, true); // Authored true on sub-graph!

		UAnimBlueprintGeneratedClass* OuterPPClass = NewObject<UAnimBlueprintGeneratedClass>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UAnimBlueprintGeneratedClass::StaticClass(), TEXT("ABP_OuterPostProc_C")),
			RF_Public | RF_Transient);
		OuterPPClass->SetSuperStruct(UAnimInstance::StaticClass());
		OuterPPClass->TargetSkeleton = MismatchedSkel.Get(); // Intentional skeleton mismatch!

		FBoolProperty* OuterPinProp = new FBoolProperty(OuterPPClass, FName(TEXT("__CustomProperty_bEnableBodyCorrectives_01")));
		OuterPinProp->PropertyFlags |= CPF_Edit;
		OuterPinProp->SetBoolSize(sizeof(bool), true);
		FStructProperty* LinkedNodeProp = new FStructProperty(OuterPPClass, FName(TEXT("AnimGraphNode_LinkedAnimGraph_0")));
		LinkedNodeProp->Struct = FAnimNode_LinkedAnimGraph::StaticStruct();
		OuterPPClass->AddCppProperty(OuterPinProp);
		OuterPPClass->AddCppProperty(LinkedNodeProp);
		OuterPPClass->Bind();
		OuterPPClass->StaticLink(true);
		OuterPPClass->AssembleReferenceTokenStream(true);
		UObject* OuterCDO = OuterPPClass->GetDefaultObject();
		OuterPinProp->SetPropertyValue_InContainer(OuterCDO, false); // Compiler-generated zero default clobbers true -> false!

		FAnimNode_LinkedAnimGraph* LinkedNode = LinkedNodeProp->ContainerPtrToValuePtr<FAnimNode_LinkedAnimGraph>(OuterCDO);
		LinkedNode->InstanceClass = SubAnimClass;
		if (FArrayProperty* SrcArr = CastField<FArrayProperty>(FAnimNode_CustomProperty::StaticStruct()->FindPropertyByName(TEXT("SourcePropertyNames"))))
		{
			TArray<FName>* Ptr = SrcArr->ContainerPtrToValuePtr<TArray<FName>>(LinkedNode);
			if (Ptr) Ptr->Add(FName(TEXT("__CustomProperty_bEnableBodyCorrectives_01")));
		}
		if (FArrayProperty* DstArr = CastField<FArrayProperty>(FAnimNode_CustomProperty::StaticStruct()->FindPropertyByName(TEXT("DestPropertyNames"))))
		{
			TArray<FName>* Ptr = DstArr->ContainerPtrToValuePtr<TArray<FName>>(LinkedNode);
			if (Ptr) Ptr->Add(FName(TEXT("bEnableBodyCorrectives")));
		}

		// Starve clavicle_pec_l with EBoneTranslationRetargetingMode::Skeleton, assign OuterPPClass,
		// plunge clavicles/upperarms -4.5 cm downward (keeping neck_01->head at 1.00x!), and twist upperarm_twist_01_l by 135 deg
		// via UPoseableMeshComponent leader so ComponentSpaceTransforms updates hierarchically through UE 5.9 public API!
		if (PecLIdx != INDEX_NONE) CleanAnimSkel->SetBoneTranslationRetargetingMode(PecLIdx, EBoneTranslationRetargetingMode::Skeleton);
		CleanRigMesh->SetPostProcessAnimBlueprint(OuterPPClass);

		UPoseableMeshComponent* PoseLeaderComp = NewObject<UPoseableMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		PoseLeaderComp->SetSkinnedAssetAndUpdate(CleanRigMesh.Get());
		Scene.AddComponent(PoseLeaderComp, FTransform::Identity);
		PoseLeaderComp->RefreshBoneTransforms(nullptr);
		PoseLeaderComp->SetBoneLocationByName(TEXT("clavicle_l"), FVector(6.0, 0.0, 130.5), EBoneSpaces::ComponentSpace);
		PoseLeaderComp->SetBoneLocationByName(TEXT("clavicle_r"), FVector(-6.0, 0.0, 130.5), EBoneSpaces::ComponentSpace);
		const FVector ArmAxisCS = FVector(6.0, 0.0, -6.0).GetSafeNormal();
		PoseLeaderComp->SetBoneRotationByName(
			TEXT("upperarm_twist_01_l"),
			FQuat(ArmAxisCS, FMath::DegreesToRadians(135.0)).Rotator(),
			EBoneSpaces::ComponentSpace);
		PoseLeaderComp->RefreshBoneTransforms(nullptr);
		CleanRigComp->SetLeaderPoseComponent(PoseLeaderComp);

		const FADOAnimPipelineOpticsReport BadAnimRep = Sub->AuditAnimBlueprintAndCorrectivePipelineOptics(
			CleanRigComp, nullptr, false, 105.0f, 0.045f, 12.0f, TEXT(""), 384);
		TestFalse(TEXT("17b Defective AnimPipeline fails"), BadAnimRep.bPassed);
		TestTrue(TEXT("17b Flags ANIM_POSTPROCESS_SKELETON_MISMATCH"),
			BadAnimRep.FailureCodes.Contains(TEXT("ANIM_POSTPROCESS_SKELETON_MISMATCH")));
		TestTrue(FString::Printf(TEXT("17b Flags ANIM_LINKED_GRAPH_CDO_ZERO_PIN_CLOBBER (count=%d)"), BadAnimRep.ClobberedLinkedGraphPinCount),
			BadAnimRep.ClobberedLinkedGraphPinCount >= 1 &&
			BadAnimRep.FailureCodes.Contains(TEXT("ANIM_LINKED_GRAPH_CDO_ZERO_PIN_CLOBBER")));
		TestTrue(TEXT("17b Flags ANIM_SKELETON_RETARGET_STARVES_CORRECTIVE_TRANSLATION"),
			BadAnimRep.FailureCodes.Contains(TEXT("ANIM_SKELETON_RETARGET_STARVES_CORRECTIVE_TRANSLATION")));
		TestTrue(FString::Printf(TEXT("17b Twist counter-rotation in [125, 145] deg (actual %.1f)"), BadAnimRep.MaxTwistBoneCounterRotDeg),
			BadAnimRep.MaxTwistBoneCounterRotDeg >= 125.0f && BadAnimRep.MaxTwistBoneCounterRotDeg <= 145.0f &&
			BadAnimRep.FailureCodes.Contains(TEXT("ANIM_TWIST_BONE_COUNTER_ROTATION_COLLAPSE")));
		TestTrue(FString::Printf(TEXT("17b Girdle plunge in [42, 48] mm while NeckRatio==1.00x (plunge=%.1fmm, neck=%.3fx)"),
			BadAnimRep.ShoulderGirdleVerticalPlungeMm, BadAnimRep.NeckSegmentLengthRatio),
			BadAnimRep.ShoulderGirdleVerticalPlungeMm >= 42.0f &&
			BadAnimRep.ShoulderGirdleVerticalPlungeMm <= 48.0f &&
			FMath::IsNearlyEqual(BadAnimRep.NeckSegmentLengthRatio, 1.0f, 0.02f) &&
			BadAnimRep.FailureCodes.Contains(TEXT("ANIM_SHOULDER_GIRDLE_PLUNGE_OR_PEC_SKEW")));

		Scene.RemoveComponent(CleanRigComp);
		Scene.RemoveComponent(PoseLeaderComp);
	}

	// ============================================================================================================
	// ITEM 18: ADO_IntraMeshDynamicsOptics (Aux Ribbon Stab + 120 Hz Underdamped Jiggle + PIE Lifecycle Readiness)
	// ============================================================================================================
	{
		auto TorsoWithTissueDomePos = [](int32 /*r*/, int32 /*s*/, float ZFrac, float Ang) -> FVector3f
		{
			const float Z = FMath::Lerp(60.0f, 142.0f, ZFrac);
			float X = 14.0f * FMath::Cos(Ang);
			float Y = 11.0f * FMath::Sin(Ang);
			if (Y > 0.0f && X > 1.0f && Z >= 113.0f && Z <= 131.0f)
			{
				const float Dz = (Z - 122.0f) / 5.5f;
				const float Dx = (X - 7.5f) / 4.5f;
				Y += 4.5f * FMath::Exp(-0.5f * (Dx * Dx + Dz * Dz));
			}
			return FVector3f(X, Y, Z);
		};

		// 18a: Clean monolithic mesh (ribbon sash resting +5 cm outside front abdomen Y=16.0 > CoreBody Y=11.0)
		TStrongObjectPtr<USkeletalMesh> CleanMonoMesh = BuildGridCylinderSkelMesh(
			TEXT("W3_CleanMonoMesh"), BaseSkel.Get(), SkinMat.Get(), 36, 40, TorsoWithTissueDomePos, SimpleTorsoWeights,
			/*bAppendArmIslands=*/false, /*bAppendRibbonSash=*/true, /*RibbonSashWorldY=*/16.5f);

		USkeletalMeshComponent* CleanMonoComp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		CleanMonoComp->SetSkeletalMesh(CleanMonoMesh.Get());
		Scene.AddComponent(CleanMonoComp, FTransform::Identity);
		CleanMonoComp->RefreshBoneTransforms(nullptr);

		const FString IntraMeshPng = TempDir / TEXT("w3_intramesh_clean.png");
		const FADOIntraMeshDynamicsReport CleanIntraRep = Sub->AuditIntraMeshCollisionAndTissueDynamicsOptics(
			CleanMonoComp, nullptr, 0, 0, 2.5f, 0.85f, 0.18f, 42.0f, 18.0f, IntraMeshPng, 384);
		TestTrue(FString::Printf(TEXT("18a Clean monolithic body + exterior front ribbon passes (code=%s, auxVerts=%d)"),
			*CleanIntraRep.FailureCode, CleanIntraRep.AuxiliaryChainVertexCount),
			CleanIntraRep.bPassed);
		TestTrue(TEXT("18a Partitioned CoreBody and AuxiliaryChain vertices"),
			CleanIntraRep.CoreBodyVertexCount > 100 && CleanIntraRep.AuxiliaryChainVertexCount >= 8);
		TestTrue(TEXT("18a 4-panel IntraMesh PNG written (> 4 KB)"), IFileManager::Get().FileSize(*IntraMeshPng) > 4096);
		CopyStripIfRequested(IntraMeshPng, KeepDir, TEXT("06_intramesh_and_tissue_dynamics.png"));

		// 18b: Auxiliary ribbon sash stabbing 35 mm inside CoreBody abdomen (Y=7.5 inside Y=11.0 abdomen wall!) +
		// 120 Hz underdamped 4-cycle sinusoidal jiggle on pp_LeftBreast (zeta ~= 0.01 < 0.18)!
		TStrongObjectPtr<USkeletalMesh> StabMonoMesh = BuildGridCylinderSkelMesh(
			TEXT("W3_StabMonoMesh"), BaseSkel.Get(), SkinMat.Get(), 36, 40, TorsoWithTissueDomePos, SimpleTorsoWeights,
			/*bAppendArmIslands=*/false, /*bAppendRibbonSash=*/true, /*RibbonSashWorldY=*/7.5f);

		TStrongObjectPtr<UAnimSequence> JiggleAnim(NewObject<UAnimSequence>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UAnimSequence::StaticClass(), TEXT("W3_UnderdampedJiggleAnim")),
			RF_Transient));
		JiggleAnim->SetSkeleton(BaseSkel.Get());
		{
			IAnimationDataController& Ctrl = JiggleAnim->GetController();
			Ctrl.OpenBracket(FText::FromString(TEXT("BuildUnderdampedJiggleAnim")));
			Ctrl.InitializeModel();
			Ctrl.SetFrameRate(FFrameRate(60, 1));
			Ctrl.SetNumberOfFrames(FFrameNumber(36)); // 0.60 sec
			const FReferenceSkeleton& Ref = BaseSkel->GetReferenceSkeleton();
			const int32 BreastIdx = Ref.FindBoneIndex(TEXT("pp_LeftBreast"));
			const FTransform RefT = Ref.GetRefBonePose()[BreastIdx];
			Ctrl.AddBoneCurve(TEXT("pp_LeftBreast"));
			TArray<FVector3f> PosKeys;
			TArray<FQuat4f> RotKeys;
			TArray<FVector3f> ScaleKeys;
			for (int32 f = 0; f <= 36; ++f)
			{
				const float T = static_cast<float>(f) / 36.0f;
				// 4.5 full undamped cycles of +-1.2 cm vertical oscillation (zero decay -> zeta ~= 0.0!)
				const float OscZ = 1.2f * FMath::Cos(2.0f * PI * 4.5f * T);
				PosKeys.Add(FVector3f(RefT.GetLocation() + FVector(0.0, 0.0, OscZ)));
				RotKeys.Add(FQuat4f(RefT.GetRotation()));
				ScaleKeys.Add(FVector3f::OneVector);
			}
			Ctrl.SetBoneTrackKeys(TEXT("pp_LeftBreast"), PosKeys, RotKeys, ScaleKeys);
			Ctrl.NotifyPopulated();
			Ctrl.CloseBracket();
		}

		USkeletalMeshComponent* StabMonoComp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		StabMonoComp->SetSkeletalMesh(StabMonoMesh.Get());
		Scene.AddComponent(StabMonoComp, FTransform::Identity);
		StabMonoComp->RefreshBoneTransforms(nullptr);

		const FString JigglePng = TempDir / TEXT("w3_intramesh_jiggle.png");
		const FADOIntraMeshDynamicsReport BadIntraRep = Sub->AuditIntraMeshCollisionAndTissueDynamicsOptics(
			StabMonoComp, JiggleAnim.Get(), 0, 64, 2.5f, 0.85f, 0.18f, 42.0f, 18.0f, JigglePng, 384);
		TestFalse(TEXT("18b Ribbon stomach stab + underdamped tissue ringing fails"), BadIntraRep.bPassed);
		TestTrue(FString::Printf(TEXT("18b MaxAuxChainPenetrationMm >= 20 mm (actual %.1f, bone=%s)"),
			BadIntraRep.MaxAuxChainPenetrationMm, *BadIntraRep.WorstAuxChainBoneName),
			BadIntraRep.AuxChainPenetratingVertexCount > 0 &&
			BadIntraRep.MaxAuxChainPenetrationMm >= 20.0f &&
			BadIntraRep.FailureCodes.Contains(TEXT("INTRAMESH_AUX_CHAIN_BODY_PENETRATION")));
		TestTrue(FString::Printf(TEXT("18b Underdamped ring cycles >= 3 & zeta < 0.12 (cycles=%d, zeta=%.3f)"),
			BadIntraRep.PostImpulseRingCycles, BadIntraRep.EstimatedDampingRatioZeta),
			BadIntraRep.PostImpulseRingCycles >= 3 &&
			BadIntraRep.EstimatedDampingRatioZeta < 0.12f &&
			BadIntraRep.FailureCodes.Contains(TEXT("TISSUE_UNDERDAMPED_OSCILLATION_JIGGLE")));
		if (bKeepVisualStrips)
		{
			CopyStripIfRequested(JigglePng, KeepDir, TEXT("06b_intramesh_jiggle_waveform.png"));
		}

		Scene.RemoveComponent(StabMonoComp);
		Scene.RemoveComponent(CleanMonoComp);

		// 18c: AuditPieLifecycleAndPackageSyncOptics (clean actor vs dirty /Game/ pkg + duplicate pp_* bone + missing LeaderPose + IgnoreLookInput)
		AActor* CleanPieAct = World->SpawnActor<AActor>();
		USkeletalMeshComponent* CleanPieBody = NewObject<USkeletalMeshComponent>(CleanPieAct, TEXT("Body"));
		CleanPieBody->SetSkeletalMesh(CleanMonoMesh.Get());
		CleanPieAct->SetRootComponent(CleanPieBody);
		CleanPieBody->RegisterComponent();

		const FADOPieLifecycleReadinessReport CleanPieRep = Sub->AuditPieLifecycleAndPackageSyncOptics(
			CleanPieAct, TEXT(""), true, World);
		TestTrue(FString::Printf(TEXT("18c Clean PIE actor passes (code=%s)"), *CleanPieRep.FailureCode), CleanPieRep.bPassed);

		UPackage* DirtyGamePkg = CreatePackage(TEXT("/Game/__ADOTest_TransientDirtyWave3Pkg"));
		DirtyGamePkg->SetFlags(RF_Transient);
		TStrongObjectPtr<USkeleton> DupSkel = BuildWave3HumanoidSkeleton(TEXT("W3_DupBoneSkel"), false, /*bAddDuplicateProceduralBone=*/true);
		auto SimpleSmallCyl = [](int32 /*r*/, int32 /*s*/, float ZFrac, float Ang) -> FVector3f
		{
			return FVector3f(10.0f * FMath::Cos(Ang), 10.0f * FMath::Sin(Ang), FMath::Lerp(90.0f, 130.0f, ZFrac));
		};
		TStrongObjectPtr<USkeletalMesh> DirtyBodyMesh = BuildGridCylinderSkelMesh(
			TEXT("W3_DirtyGameMesh"), DupSkel.Get(), SkinMat.Get(), 8, 12, SimpleSmallCyl, SimpleTorsoWeights,
			false, false, 16.0f, 1, DirtyGamePkg);
		DirtyGamePkg->SetDirtyFlag(true);

		AActor* BadPieAct = World->SpawnActor<AActor>();
		USkeletalMeshComponent* BadLeadBody = NewObject<USkeletalMeshComponent>(BadPieAct, TEXT("Body"));
		BadLeadBody->SetSkeletalMesh(DirtyBodyMesh.Get());
		BadPieAct->SetRootComponent(BadLeadBody);
		BadLeadBody->RegisterComponent();

		USkeletalMeshComponent* UnsyncedTunic = NewObject<USkeletalMeshComponent>(BadPieAct, TEXT("TunicOutfit"));
		UnsyncedTunic->SetSkeletalMesh(CleanMonoMesh.Get()); // Shares humanoid skeleton, LeaderPoseComponent left null!
		UnsyncedTunic->SetupAttachment(BadLeadBody);
		UnsyncedTunic->RegisterComponent();

		APlayerController* LeakedPC = World->SpawnActor<APlayerController>();
		if (LeakedPC)
		{
			LeakedPC->SetIgnoreLookInput(true);
		}

		ON_SCOPE_EXIT
		{
			if (IsValid(LeakedPC))
			{
				LeakedPC->ResetIgnoreLookInput();
				LeakedPC->Destroy();
			}
			if (IsValid(BadPieAct)) BadPieAct->Destroy();
			if (IsValid(CleanPieAct)) CleanPieAct->Destroy();
			if (DirtyGamePkg)
			{
				DirtyGamePkg->SetDirtyFlag(false);
			}
		};

		const FADOPieLifecycleReadinessReport BadPieRep = Sub->AuditPieLifecycleAndPackageSyncOptics(
			BadPieAct, TEXT(""), true, World);
		TestFalse(TEXT("18d Defective PIE actor + world fails"), BadPieRep.bPassed);
		TestTrue(TEXT("18d Flags PIE_DIRTY_UNSAVED_GAME_PACKAGES"),
			BadPieRep.FailureCodes.Contains(TEXT("PIE_DIRTY_UNSAVED_GAME_PACKAGES")));
		TestTrue(TEXT("18d Flags PIE_NON_IDEMPOTENT_DUPLICATE_RIG_ARTIFACTS"),
			BadPieRep.FailureCodes.Contains(TEXT("PIE_NON_IDEMPOTENT_DUPLICATE_RIG_ARTIFACTS")));
		TestTrue(TEXT("18d Flags PIE_FOLLOWER_MISSING_LEADER_POSE_SYNC"),
			BadPieRep.FailureCodes.Contains(TEXT("PIE_FOLLOWER_MISSING_LEADER_POSE_SYNC")));
		TestTrue(TEXT("18d Flags PIE_CONTROLLER_INPUT_LOCK_LEAK"),
			BadPieRep.FailureCodes.Contains(TEXT("PIE_CONTROLLER_INPUT_LOCK_LEAK")));
	}

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
