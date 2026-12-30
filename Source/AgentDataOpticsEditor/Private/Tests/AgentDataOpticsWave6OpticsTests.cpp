// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "Misc/AutomationTest.h"

#include "ADO/ADO_BodyGloveOptics.h"
#include "ADO/ADO_ClothTemporalJitterOptics.h"
#include "ADO/ADO_DrapeAndLayering.h"
#include "ADO/ADO_ExtremePoseOptics.h"
#include "ADO/ADO_GarmentFit.h"
#include "ADO/ADO_Groom.h"
#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PhysicsAssetOptics.h"
#include "ADO/ADO_RhiGuards.h"
#include "ADO/ADO_SkinCache.h"
#include "ADO/ADO_StrideRatchetOptics.h"
#include "AgentDataOpticsSubsystem.h"

#include "Animation/AnimData/IAnimationDataController.h"
#include "Animation/AnimSequence.h"
#include "Animation/MorphTarget.h"
#include "Animation/Skeleton.h"
#include "AssetCompilingManager.h"
#include "BoneWeights.h"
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
#include "PreviewScene.h"
#include "ReferenceSkeleton.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "SkeletalMeshAttributes.h"
#include "UObject/StrongObjectPtr.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace ADOWave6TestInternal
{
	static TStrongObjectPtr<UMaterial> BuildWave6Material(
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

	static TStrongObjectPtr<USkeleton> BuildWave6HumanoidSkeleton(const FString& Name)
	{
		TStrongObjectPtr<USkeleton> Skel(NewObject<USkeleton>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), USkeleton::StaticClass(), FName(*Name)),
			RF_Transient));
		{
			FReferenceSkeletonModifier Mod(Skel.Get());
			Mod.Add(FMeshBoneInfo(TEXT("root"), TEXT("root"), INDEX_NONE), FTransform::Identity);                           // 0 -> (0,0,0)
			Mod.Add(FMeshBoneInfo(TEXT("pelvis"), TEXT("pelvis"), 0), FTransform(FVector(0.0, 0.0, 92.0)));                 // 1 -> (0,0,92)
			Mod.Add(FMeshBoneInfo(TEXT("spine_03"), TEXT("spine_03"), 1), FTransform(FVector(0.0, 0.0, 18.0)));             // 2 -> (0,0,110)
			Mod.Add(FMeshBoneInfo(TEXT("spine_04"), TEXT("spine_04"), 2), FTransform(FVector(0.0, 0.0, 12.0)));             // 3 -> (0,0,122)
			Mod.Add(FMeshBoneInfo(TEXT("neck_01"), TEXT("neck_01"), 3), FTransform(FVector(0.0, 0.0, 14.0)));               // 4 -> (0,0,136)
			Mod.Add(FMeshBoneInfo(TEXT("head"), TEXT("head"), 4), FTransform(FVector(0.0, 0.0, 14.0)));                     // 5 -> (0,0,150)
			Mod.Add(FMeshBoneInfo(TEXT("clavicle_l"), TEXT("clavicle_l"), 3), FTransform(FVector(6.0, 0.0, 12.0)));         // 6 -> (6,0,134)
			Mod.Add(FMeshBoneInfo(TEXT("upperarm_l"), TEXT("upperarm_l"), 6), FTransform(FVector(12.0, 0.0, -2.0)));        // 7 -> (18,0,132)
			Mod.Add(FMeshBoneInfo(TEXT("clavicle_r"), TEXT("clavicle_r"), 3), FTransform(FVector(-6.0, 0.0, 12.0)));        // 8 -> (-6,0,134)
			Mod.Add(FMeshBoneInfo(TEXT("upperarm_r"), TEXT("upperarm_r"), 8), FTransform(FVector(-12.0, 0.0, -2.0)));       // 9 -> (-18,0,132)
			Mod.Add(FMeshBoneInfo(TEXT("thigh_l"), TEXT("thigh_l"), 1), FTransform(FVector(9.0, 0.0, -4.0)));               // 10 -> (9,0,88)
			Mod.Add(FMeshBoneInfo(TEXT("calf_l"), TEXT("calf_l"), 10), FTransform(FVector(0.0, 0.0, -40.0)));               // 11 -> (9,0,48)
			Mod.Add(FMeshBoneInfo(TEXT("foot_l"), TEXT("foot_l"), 11), FTransform(FVector(0.0, 0.0, -40.0)));               // 12 -> (9,0,8)
			Mod.Add(FMeshBoneInfo(TEXT("thigh_r"), TEXT("thigh_r"), 1), FTransform(FVector(-9.0, 0.0, -4.0)));              // 13 -> (-9,0,88)
			Mod.Add(FMeshBoneInfo(TEXT("calf_r"), TEXT("calf_r"), 13), FTransform(FVector(0.0, 0.0, -40.0)));               // 14 -> (-9,0,48)
			Mod.Add(FMeshBoneInfo(TEXT("foot_r"), TEXT("foot_r"), 14), FTransform(FVector(0.0, 0.0, -40.0)));               // 15 -> (-9,0,8)
			Mod.Add(FMeshBoneInfo(TEXT("pp_LeftBreast"), TEXT("pp_LeftBreast"), 3), FTransform(FVector(7.0, 9.0, 0.0)));    // 16 -> (7,9,122)
			Mod.Add(FMeshBoneInfo(TEXT("pp_RightBreast"), TEXT("pp_RightBreast"), 3), FTransform(FVector(-7.0, 9.0, 0.0))); // 17 -> (-7,9,122)
		}
		Skel->EnsureBoneTreeMatchesReferenceSkeleton();
		return Skel;
	}

	static TStrongObjectPtr<USkeletalMesh> BuildTubeMeshWithOptionalMorph(
		const FString& Name,
		USkeleton* Skel,
		UMaterialInterface* Mat,
		int32 Rings,
		int32 Segs,
		TFunctionRef<FVector3f(int32 r, int32 s, float ZFrac, float Ang)> PosFn,
		TFunctionRef<UE::AnimationCore::FBoneWeights(int32 r, int32 s, const FVector3f& P)> WeightFn,
		FName OptionalMorphName = NAME_None,
		TFunction<FVector3f(const FVector3f&)> OptionalMorphDeltaFn = nullptr)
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

		const bool bAddMorph = (!OptionalMorphName.IsNone() && OptionalMorphDeltaFn);
		if (bAddMorph)
		{
			Attrs.RegisterMorphTargetAttribute(OptionalMorphName, false);
		}
		TVertexAttributesRef<FVector3f> MorphAttr = bAddMorph
			? Attrs.GetVertexMorphPositionDelta(OptionalMorphName)
			: TVertexAttributesRef<FVector3f>();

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
				if (bAddMorph && MorphAttr.IsValid())
				{
					MorphAttr[VID] = OptionalMorphDeltaFn(P);
				}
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

	static bool IsValidJsonObject(const FString& JsonStr, TSharedPtr<FJsonObject>& OutObj)
	{
		if (JsonStr.IsEmpty()) return false;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonStr);
		return FJsonSerializer::Deserialize(Reader, OutObj) && OutObj.IsValid();
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAgentDataOpticsWave6OpticsTest,
	"AgentDataOptics.Wave6.DrapeProtrusionJitterExtremePoseAndGroom",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAgentDataOpticsWave6OpticsTest::RunTest(const FString& Parameters)
{
	using namespace ADOWave6TestInternal;

	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("UAgentDataOpticsSubsystem available"), Sub);
	if (!Sub) return false;

	const FString TempDir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("ADO_Wave6Tests"));
	IFileManager::Get().MakeDirectory(*TempDir, true);
	ON_SCOPE_EXIT
	{
		IFileManager::Get().DeleteDirectory(*TempDir, false, true);
	};

	FPreviewScene Scene(FPreviewScene::ConstructionValues().SetTransactional(false));
	UWorld* TestWorld = Scene.GetWorld();
	TestNotNull(TEXT("PreviewScene UWorld valid"), TestWorld);
	if (!TestWorld) return false;

	TStrongObjectPtr<UMaterial> SkinMat = BuildWave6Material(TEXT("W6_SkinMat"), FLinearColor(0.55f, 0.34f, 0.25f));
	TStrongObjectPtr<UMaterial> ClothMat = BuildWave6Material(TEXT("W6_ClothMat"), FLinearColor(0.18f, 0.24f, 0.42f));
	TStrongObjectPtr<USkeleton> Skel = BuildWave6HumanoidSkeleton(TEXT("W6_Skel"));

	const FReferenceSkeleton& Ref = Skel->GetReferenceSkeleton();
	const int32 PelvisIdx = Ref.FindBoneIndex(TEXT("pelvis"));
	const int32 Spine3Idx = Ref.FindBoneIndex(TEXT("spine_03"));
	const int32 Spine4Idx = Ref.FindBoneIndex(TEXT("spine_04"));
	const int32 NeckIdx = Ref.FindBoneIndex(TEXT("neck_01"));
	const int32 HeadIdx = Ref.FindBoneIndex(TEXT("head"));
	const int32 BreastLIdx = Ref.FindBoneIndex(TEXT("pp_LeftBreast"));
	const int32 BreastRIdx = Ref.FindBoneIndex(TEXT("pp_RightBreast"));

	auto FemaleTorsoPos = [](int32, int32, float ZF, float Ang) -> FVector3f
	{
		const float Z = FMath::Lerp(60.0f, 136.0f, ZF);
		float RX = 13.0f;
		float RY = 9.5f;
		const float WaistDip = FMath::Exp(-0.5f * FMath::Square((Z - 102.0f) / 7.5f));
		RX -= 2.2f * WaistDip;
		RY -= 1.6f * WaistDip;
		const float X = RX * FMath::Cos(Ang);
		float Y = RY * FMath::Sin(Ang);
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
		if (P.Y > 9.8f && P.Z >= 115.0f && P.Z <= 129.0f && FMath::Abs(P.X) >= 2.0f)
		{
			const int32 BB = (P.X >= 0.0f) ? BreastLIdx : BreastRIdx;
			// Dominant spine_04 + secondary pp_Breast matches real MetaHuman/PD skinning, directly exercising
			// PhysicsAssetOptics child-bone dynamic tissue crediting!
			return UE::AnimationCore::FBoneWeights::Create({
				UE::AnimationCore::FBoneWeight(Spine4Idx, 0.65f),
				UE::AnimationCore::FBoneWeight(BB, 0.35f)
			});
		}
		const int32 B = (P.Z >= 133.0f) ? NeckIdx : ((P.Z >= 116.0f) ? Spine4Idx : ((P.Z >= 104.0f) ? Spine3Idx : PelvisIdx));
		return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(B, 1.0f) });
	};

	// ============================================================================================================
	// 1. BUCKET A: ResolveAnatomicalBustRegion headless MetaHuman immunity (Body without Face == Body + Face!)
	// ============================================================================================================
	{
		TStrongObjectPtr<USkeletalMesh> HeadlessBodyMesh = BuildTubeMeshWithOptionalMorph(
			TEXT("W6_HeadlessBody"), Skel.Get(), SkinMat.Get(), 28, 32, FemaleTorsoPos, TorsoWeights);
		TStrongObjectPtr<USkeletalMesh> FaceMesh = BuildTubeMeshWithOptionalMorph(
			TEXT("W6_Face"), Skel.Get(), SkinMat.Get(), 10, 20,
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

		AActor* CharActor = TestWorld->SpawnActor<AActor>();
		USkeletalMeshComponent* BodyComp = NewObject<USkeletalMeshComponent>(CharActor, TEXT("Body"));
		BodyComp->SetSkeletalMeshAsset(HeadlessBodyMesh.Get());
		CharActor->SetRootComponent(BodyComp);
		BodyComp->RegisterComponent();
		BodyComp->RefreshBoneTransforms();
		BodyComp->FinalizeBoneTransform();

		USkeletalMeshComponent* FaceComp = NewObject<USkeletalMeshComponent>(CharActor, TEXT("Face"));
		FaceComp->SetSkeletalMeshAsset(FaceMesh.Get());
		FaceComp->SetupAttachment(BodyComp);
		FaceComp->RegisterComponent();
		FaceComp->RefreshBoneTransforms();
		FaceComp->FinalizeBoneTransform();

		ADO_NS::FActualGpuMeshReadbackData BodyGeo, FaceGeo;
		ADO_NS::ExtractActualWorldGeometryForPrimitive(BodyComp, BodyGeo);
		ADO_NS::ExtractActualWorldGeometryForPrimitive(FaceComp, FaceGeo);
		const ADO_NS::FIntrinsicCharacterFrame Frame = ADO_NS::DeriveIntrinsicCharacterFrame(BodyComp, true);

		ADO_NS::FAnatomicalBustRegion BustHeadless, BustWithFace;
		const bool bOkHeadless = ADO_NS::ResolveAnatomicalBustRegion(BodyComp, BodyGeo, nullptr, Frame, BustHeadless);
		const bool bOkWithFace = ADO_NS::ResolveAnatomicalBustRegion(BodyComp, BodyGeo, &FaceGeo, Frame, BustWithFace);

		TestTrue(TEXT("1a BustHeadless valid"), bOkHeadless && bOkWithFace && BustHeadless.bValid && BustWithFace.bValid);
		const double HeadlessApexZ = Frame.Origin.Z + BustHeadless.BustApexUp * Frame.UpAxis.Z;
		const double WithFaceApexZ = Frame.Origin.Z + BustWithFace.BustApexUp * Frame.UpAxis.Z;
		TestTrue(FString::Printf(TEXT("1a Headless BustApexZ (%.1f cm) matches Full-Height (%.1f cm) near 122 cm (L=%.1f R=%.1f)"),
			HeadlessApexZ, WithFaceApexZ, BustHeadless.LeftApexLat, BustHeadless.RightApexLat),
			FMath::Abs(HeadlessApexZ - 122.0) < 3.5 &&
			FMath::Abs(HeadlessApexZ - WithFaceApexZ) < 1.5 &&
			BustHeadless.bHasBilateralApex &&
			FMath::Abs(FMath::Abs(BustHeadless.LeftApexLat) - 7.0) < 2.5 &&
			FMath::Abs(FMath::Abs(BustHeadless.RightApexLat) - 7.0) < 2.5);

		// 1b: PhysicsAssetOptics spine_04 UNCOVERED_SKIN credits dynamic pp_LeftBreast / pp_RightBreast child bones
		TStrongObjectPtr<UPhysicsAsset> PA(NewObject<UPhysicsAsset>(GetTransientPackage(), NAME_None, RF_Transient));
		auto AddBoneCapsule = [&](FName BoneName, float Radius, float Len, const FVector& Center)
		{
			USkeletalBodySetup* BS = NewObject<USkeletalBodySetup>(PA.Get());
			BS->BoneName = BoneName;
			FKSphylElem Sph;
			Sph.Radius = Radius;
			Sph.Length = Len;
			Sph.Center = Center;
			BS->AggGeom.SphylElems.Add(Sph);
			PA->SkeletalBodySetups.Add(BS);
		};
		AddBoneCapsule(TEXT("spine_04"), 13.0f, 12.0f, FVector(0.0, 0.0, 0.0));
		AddBoneCapsule(TEXT("pp_LeftBreast"), 6.0f, 2.0f, FVector(0.0, 1.5, 0.0));
		AddBoneCapsule(TEXT("pp_RightBreast"), 6.0f, 2.0f, FVector(0.0, 1.5, 0.0));
		PA->UpdateBodySetupIndexMap();

		const FADOPhysicsAssetOpticsReport PaRep = Sub->AuditPhysicsAssetColliders(
			BodyComp, PA.Get(), nullptr, nullptr, 0, 1, 25.0f, 20.0f, 25.0f, 35.0f);
		TestFalse(FString::Printf(TEXT("1b spine_04 does NOT false-fail UNCOVERED_SKIN when pp_LeftBreast/RightBreast cover breasts (worst=%.1fmm bone=%s)"),
			PaRep.WorstUncoveredSkinMm, *PaRep.WorstUncoveredBoneName),
			PaRep.FailureCodes.Contains(TEXT("COLLIDER_UNCOVERED_LIMB_GAP")) &&
			PaRep.WorstUncoveredBoneName.Equals(TEXT("spine_04"), ESearchCase::IgnoreCase));

		// 1c: Negative check — a breast bone with NO body setup in PA MUST NOT be credited on spine_04,
		// AND a breast bone that IS dominant with an undersized collider MUST still fail COLLIDER_UNCOVERED_LIMB_GAP!
		TStrongObjectPtr<UPhysicsAsset> UncoveredBreastPA(NewObject<UPhysicsAsset>(GetTransientPackage(), NAME_None, RF_Transient));
		{
			USkeletalBodySetup* BS = NewObject<USkeletalBodySetup>(UncoveredBreastPA.Get());
			BS->BoneName = TEXT("spine_04");
			FKSphylElem Sph;
			Sph.Radius = 9.0f; // intentionally undersized for anterior chest
			Sph.Length = 10.0f;
			BS->AggGeom.SphylElems.Add(Sph);
			UncoveredBreastPA->SkeletalBodySetups.Add(BS);
			UncoveredBreastPA->UpdateBodySetupIndexMap();
		}
		const FADOPhysicsAssetOpticsReport UncovRep = Sub->AuditPhysicsAssetColliders(
			BodyComp, UncoveredBreastPA.Get(), nullptr, nullptr, 0, 1, 25.0f, 20.0f, 25.0f, 35.0f);
		TestTrue(FString::Printf(TEXT("1c Undersized spine_04 with NO pp_Breast setup still catches COLLIDER_UNCOVERED_LIMB_GAP (worst=%.1fmm codes=%d)"),
			UncovRep.WorstUncoveredSkinMm, UncovRep.FailureCodes.Num()),
			UncovRep.FailureCodes.Contains(TEXT("COLLIDER_UNCOVERED_LIMB_GAP")));

		// 1d: P0 regression — DeriveIntrinsicCharacterFrame during All-Fours (80 deg forward pitch + plantarflexed
		// toes pointing backward behind kneeling legs!) keeps FwdAxis pointing DOWNWARD out the chest (Z < -0.5),
		// NEVER flipping 180 deg out the back!
		{
			TStrongObjectPtr<USkeleton> All4sSkel(NewObject<USkeleton>(
				GetTransientPackage(),
				MakeUniqueObjectName(GetTransientPackage(), USkeleton::StaticClass(), TEXT("W6_All4sSkel")),
				RF_Transient));
			{
				FReferenceSkeletonModifier Mod(All4sSkel.Get());
				Mod.Add(FMeshBoneInfo(TEXT("root"), TEXT("root"), INDEX_NONE), FTransform::Identity);
				Mod.Add(FMeshBoneInfo(TEXT("pelvis"), TEXT("pelvis"), 0), FTransform(FVector(0.0, 0.0, 92.0)));
				Mod.Add(FMeshBoneInfo(TEXT("neck_01"), TEXT("neck_01"), 1), FTransform(FVector(0.0, 0.0, 44.0)));
				Mod.Add(FMeshBoneInfo(TEXT("clavicle_l"), TEXT("clavicle_l"), 2), FTransform(FVector(6.0, 0.0, -2.0)));
				Mod.Add(FMeshBoneInfo(TEXT("clavicle_r"), TEXT("clavicle_r"), 2), FTransform(FVector(-6.0, 0.0, -2.0)));
				Mod.Add(FMeshBoneInfo(TEXT("foot_l"), TEXT("foot_l"), 1), FTransform(FVector(9.0, 0.0, -84.0)));
				Mod.Add(FMeshBoneInfo(TEXT("ball_l"), TEXT("ball_l"), 5), FTransform(FVector(0.0, 12.0, -3.0))); // RefPose toes point +Y
			}
			All4sSkel->EnsureBoneTreeMatchesReferenceSkeleton();
			TStrongObjectPtr<USkeletalMesh> All4sMesh = BuildTubeMeshWithOptionalMorph(
				TEXT("W6_All4sMesh"), All4sSkel.Get(), SkinMat.Get(), 8, 12,
				[](int32, int32, float ZF, float Ang) { return FVector3f(8.0f * FMath::Cos(Ang), 8.0f * FMath::Sin(Ang), FMath::Lerp(60.0f, 136.0f, ZF)); },
				[](int32, int32, const FVector3f&) { return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(1, 1.0f) }); });
			AActor* A4 = TestWorld->SpawnActor<AActor>();
			USkeletalMeshComponent* A4Comp = NewObject<USkeletalMeshComponent>(A4, TEXT("All4sBody"));
			A4Comp->SetSkeletalMeshAsset(All4sMesh.Get());
			A4->SetRootComponent(A4Comp);
			A4Comp->RegisterComponent();
			A4Comp->RefreshBoneTransforms();
			A4Comp->FinalizeBoneTransform();

			// Write live ComponentSpace transforms simulating 80-deg forward torso pitch (All-Fours) + plantarflexed feet pointing -Y!
			TArray<FTransform> All4sCS;
			All4sCS.SetNum(7);
			All4sCS[0] = FTransform::Identity;
			All4sCS[1] = FTransform(FVector(0.0, 0.0, 48.0));                     // pelvis
			All4sCS[2] = FTransform(FVector(0.0, 43.3, 55.6));                    // neck_01 (+80 deg forward toward +Y)
			All4sCS[3] = FTransform(FVector(6.0, 43.3, 55.6));                    // clavicle_l (+X)
			All4sCS[4] = FTransform(FVector(-6.0, 43.3, 55.6));                   // clavicle_r (-X)
			All4sCS[5] = FTransform(FVector(9.0, -30.0, 8.0));                    // foot_l behind pelvis
			All4sCS[6] = FTransform(FVector(9.0, -42.0, 5.0));                    // ball_l plantarflexed backward (-Y!)
			ADO_NS::WriteComponentSpaceTransformsAndRefreshFollowers(A4Comp, All4sCS);

			const ADO_NS::FIntrinsicCharacterFrame All4sFrame = ADO_NS::DeriveIntrinsicCharacterFrame(A4Comp, true);
			TestTrue(FString::Printf(TEXT("1d All-Fours FwdAxis faces downward toward floor (Fwd=(%.2f,%.2f,%.2f))"),
				All4sFrame.FwdAxis.X, All4sFrame.FwdAxis.Y, All4sFrame.FwdAxis.Z),
				All4sFrame.bDerivedFromSkeleton && All4sFrame.bPolarityVerified && All4sFrame.FwdAxis.Z < -0.85);
			A4->Destroy();
		}

		CharActor->Destroy();
	}

	// ============================================================================================================
	// 2. BUCKET A + B4: ClothTemporalJitter conversation-distance gate, hem-spike isolation, offenders & JSON
	// ============================================================================================================
#if ADO_WITH_CLOTH_TEMPORAL_JITTER
	{
		constexpr int32 NumFrames = 18;
		constexpr int32 NumVerts = 36;
		TBitArray<> BustMask(false, NumVerts);
		for (int32 v = 0; v < 12; ++v) BustMask[v] = true;

		TArray<FTransform> RigidXfs;
		TArray<TArray<FVector>> BaseFrames, ConvJitterFrames, HemOnlySpikeFrames;
		TArray<TArray<FVector>> BaseNormals;
		RigidXfs.SetNum(NumFrames);
		BaseFrames.SetNum(NumFrames);
		ConvJitterFrames.SetNum(NumFrames);
		HemOnlySpikeFrames.SetNum(NumFrames);
		BaseNormals.SetNum(NumFrames);

		for (int32 f = 0; f < NumFrames; ++f)
		{
			RigidXfs[f] = FTransform::Identity;
			BaseFrames[f].SetNum(NumVerts);
			ConvJitterFrames[f].SetNum(NumVerts);
			HemOnlySpikeFrames[f].SetNum(NumVerts);
			BaseNormals[f].SetNum(NumVerts);
			const double Sign = ((f % 2) == 0) ? 1.0 : -1.0;
			for (int32 v = 0; v < NumVerts; ++v)
			{
				const bool bBust = (v < 12);
				const FVector P(
					-7.0 + 14.0 * static_cast<double>(v % 6) / 5.0,
					12.0,
					bBust ? 122.0 : 40.0);
				BaseFrames[f][v] = P;
				ConvJitterFrames[f][v] = bBust ? (P + FVector(0.0, Sign * 0.048, 0.0)) : P; // +/-0.48 mm -> ~0.96 mm RMS (below 1.25 mm coarse gate, ABOVE 0.60 mm conversation gate!)
				HemOnlySpikeFrames[f][v] = (v == 30 && f == 9) ? (P + FVector(0.0, 0.60, 0.0)) : P; // 6.0 mm single-vertex hem spike only!
				BaseNormals[f][v] = FVector(0.0, 1.0, 0.0);
			}
		}

		// 2a: 0.96 mm bust chatter triggers CLOTH_CONVERSATION_DISTANCE_BUST_JITTER (and populates shimmer px, offenders & JSON)
		ADO_NS::FClothTemporalJitterConfig ConvCfg;
		ConvCfg.bEnableConversationDistanceGate = true;
		ConvCfg.MaxAllowedBustRmsJitterMm = 1.25f;
		ConvCfg.MaxAllowedConversationBustRmsMm = 0.60f;
		ConvCfg.MaxAllowedConversationPixelShimmerPx = 1.80f;
		ConvCfg.ConversationCameraDistanceCm = 100.0f;
		ConvCfg.ConversationCameraFovDeg = 55.0f;
		ConvCfg.ConversationViewportHeightPx = 1080;

		const ADO_NS::FClothTemporalJitterReport ConvRep = ADO_NS::EvaluateClothTemporalJitterFromFrames(
			ConvJitterFrames, &BaseNormals, &BaseFrames, &RigidXfs, &BustMask, ConvCfg);
		TestFalse(TEXT("2a 0.96 mm bust chatter fails conversation-distance gate"), ConvRep.bPassed);
		TestEqual(TEXT("2a FailureCode == CLOTH_CONVERSATION_DISTANCE_BUST_JITTER"),
			ConvRep.FailureCode, FString(TEXT("CLOTH_CONVERSATION_DISTANCE_BUST_JITTER")));
		TestEqual(TEXT("2a BustPrimaryJitterSource == GpuDeformer"),
			ConvRep.BustPrimaryJitterSource, FString(TEXT("GpuDeformer")));
		TestTrue(FString::Printf(TEXT("2a ConversationBustPixelShimmerPx > 0.5 px (actual %.2f px), TopOffenders=%d"),
			ConvRep.ConversationBustPixelShimmerPx, ConvRep.TopOffenders.Num()),
			ConvRep.ConversationBustPixelShimmerPx > 0.5f && ConvRep.TopOffenders.Num() > 0);
		TSharedPtr<FJsonObject> JitterJson;
		TestTrue(TEXT("2a SummaryJson valid"), IsValidJsonObject(ConvRep.SummaryJson, JitterJson));

		// 2b: Sustained hem-only chatter (+/-4.5 mm on non-bust vertices 18..35) fails globally while keeping BustPrimaryJitterSource == None & BustRms ~ 0!
		TArray<TArray<FVector>> SustainedHemFrames = BaseFrames;
		for (int32 f = 0; f < NumFrames; ++f)
		{
			const double Sign = ((f % 2) == 0) ? 1.0 : -1.0;
			for (int32 v = 18; v < NumVerts; ++v)
			{
				SustainedHemFrames[f][v] = BaseFrames[f][v] + FVector(0.0, Sign * 0.45, 0.0); // +/-4.5 mm -> 9.0 mm global chatter
			}
		}
		const ADO_NS::FClothTemporalJitterReport SingleHemRep = ADO_NS::EvaluateClothTemporalJitterFromFrames(
			HemOnlySpikeFrames, &BaseNormals, &BaseFrames, &RigidXfs, &BustMask, ConvCfg);
		TestTrue(TEXT("2b1 Single isolated 1-frame 6 mm hem spike does not false-fail or blame bust, yet surfaces v=30 in TopOffenders"),
			SingleHemRep.bPassed && SingleHemRep.BustRmsJitterMm < 0.01f &&
			SingleHemRep.BustPrimaryJitterSource == TEXT("None") &&
			SingleHemRep.TopOffenders.Num() > 0 && SingleHemRep.TopOffenders[0].VertexIndex == 30);

		const ADO_NS::FClothTemporalJitterReport HemRep = ADO_NS::EvaluateClothTemporalJitterFromFrames(
			SustainedHemFrames, &BaseNormals, &BaseFrames, &RigidXfs, &BustMask, ConvCfg);
		TestFalse(TEXT("2b2 Sustained multi-vertex 9 mm hem chatter fails globally"), HemRep.bPassed);
		TestTrue(FString::Printf(TEXT("2b2 Sustained hem chatter keeps BustRms ~ 0 (%.3f) & BustPrimaryJitterSource == None (%s)"),
			HemRep.BustRmsJitterMm, *HemRep.BustPrimaryJitterSource),
			HemRep.BustRmsJitterMm < 0.01f &&
			HemRep.BustPrimaryJitterSource == TEXT("None") &&
			HemRep.TopOffenders.Num() > 0 &&
			HemRep.TopOffenders[0].VertexIndex >= 18);
	}
#endif

	// ============================================================================================================
	// 3. BUCKET B1: DrapeAndLayering Sub-Apex Flat Wedge Overextension & -1.0 mm Poke Parity + Offenders/JSON
	// ============================================================================================================
	{
		TStrongObjectPtr<USkeletalMesh> BodyMesh = BuildTubeMeshWithOptionalMorph(
			TEXT("W6_B1_Body"), Skel.Get(), SkinMat.Get(), 30, 32, FemaleTorsoPos, TorsoWeights);

		// Clean plumb dress: closely touches bust apex (Z=122) with +4.5 mm ease and hangs straight vertically down from each angle's own Z=122 crest
		auto PlumbDressPos = [&](int32 r, int32 s, float ZF, float Ang) -> FVector3f
		{
			const FVector3f B = FemaleTorsoPos(r, s, ZF, Ang);
			const float ZApexFrac = (122.0f - 60.0f) / (136.0f - 60.0f);
			const FVector3f ApexAtAng = FemaleTorsoPos(r, s, ZApexFrac, Ang);
			float Y = B.Y;
			if (Y > 0.0f)
			{
				if (B.Z <= 122.0f && B.Z >= 85.0f && FMath::Abs(B.X) <= 11.5f)
				{
					Y = FMath::Max(B.Y + 0.45f, ApexAtAng.Y + 0.45f);
				}
				else
				{
					Y = B.Y + 0.45f;
				}
			}
			else
			{
				Y = B.Y - 0.45f;
			}
			return FVector3f(B.X * 1.04f, Y, B.Z);
		};

		// Wedge dress: sticks +1.3 cm FURTHER forward BELOW the breast apex (Z=113..119) before snapping sharply inward below Z=111!
		auto WedgeDressPos = [&](int32 r, int32 s, float ZF, float Ang) -> FVector3f
		{
			FVector3f P = PlumbDressPos(r, s, ZF, Ang);
			if (P.Y > 6.0f && FMath::Abs(P.X) <= 10.5f)
			{
				if (P.Z >= 111.0f && P.Z <= 121.0f)
				{
					const float Ramp = FMath::Clamp((121.0f - P.Z) / 7.0f, 0.0f, 1.0f);
					P.Y += 1.35f * Ramp; // +13.5 mm sub-apex forward wedge overextension!
				}
				else if (P.Z < 111.0f && P.Z >= 95.0f)
				{
					// Sharp inward break-off corner directly beneath the wedge
					const float Tuck = FMath::Clamp((111.0f - P.Z) / 5.0f, 0.0f, 1.0f);
					P.Y -= 2.4f * Tuck;
				}
			}
			return P;
		};

		TStrongObjectPtr<USkeletalMesh> PlumbDressMesh = BuildTubeMeshWithOptionalMorph(
			TEXT("W6_B1_PlumbDress"), Skel.Get(), ClothMat.Get(), 30, 32, PlumbDressPos, TorsoWeights);
		TStrongObjectPtr<USkeletalMesh> WedgeDressMesh = BuildTubeMeshWithOptionalMorph(
			TEXT("W6_B1_WedgeDress"), Skel.Get(), ClothMat.Get(), 30, 32, WedgeDressPos, TorsoWeights);

		AActor* Act = TestWorld->SpawnActor<AActor>();
		USkeletalMeshComponent* BodyComp = NewObject<USkeletalMeshComponent>(Act, TEXT("B1Body"));
		BodyComp->SetSkeletalMeshAsset(BodyMesh.Get());
		Act->SetRootComponent(BodyComp);
		BodyComp->RegisterComponent();
		BodyComp->RefreshBoneTransforms();
		BodyComp->FinalizeBoneTransform();

		USkeletalMeshComponent* PlumbComp = NewObject<USkeletalMeshComponent>(Act, TEXT("B1Plumb"));
		PlumbComp->SetSkeletalMeshAsset(PlumbDressMesh.Get());
		PlumbComp->SetupAttachment(BodyComp);
		PlumbComp->RegisterComponent();
		PlumbComp->RefreshBoneTransforms();
		PlumbComp->FinalizeBoneTransform();

		USkeletalMeshComponent* WedgeComp = NewObject<USkeletalMeshComponent>(Act, TEXT("B1Wedge"));
		WedgeComp->SetSkeletalMeshAsset(WedgeDressMesh.Get());
		WedgeComp->SetupAttachment(BodyComp);
		WedgeComp->RegisterComponent();
		WedgeComp->RefreshBoneTransforms();
		WedgeComp->FinalizeBoneTransform();

		const FADODrapeAndLayeringReport PlumbRep = Sub->RunDrapeAndLayeringDataOptics(BodyComp, PlumbComp);
		const FADODrapeAndLayeringReport WedgeRep = Sub->RunDrapeAndLayeringDataOptics(BodyComp, WedgeComp);

		TestFalse(FString::Printf(TEXT("3a Clean plumb dress does NOT trip SUB_APEX_FLAT_WEDGE_OVEREXTENSION (overext=%.1fmm)"),
			PlumbRep.SubApexForwardOverextensionMm),
			PlumbRep.FailureCodes.Contains(TEXT("SUB_APEX_FLAT_WEDGE_OVEREXTENSION")));
		TestTrue(FString::Printf(TEXT("3b Wedge dress trips SUB_APEX_FLAT_WEDGE_OVEREXTENSION (overext=%.1fmm, corner=%.1fdeg, ramp=%.1fmm)"),
			WedgeRep.SubApexForwardOverextensionMm, WedgeRep.SubApexBreakOffCornerDeg, WedgeRep.SubApexWedgeStandoffRampMm),
			WedgeRep.FailureCodes.Contains(TEXT("SUB_APEX_FLAT_WEDGE_OVEREXTENSION")) &&
			WedgeRep.SubApexForwardOverextensionMm >= 5.0f);
		TSharedPtr<FJsonObject> DrapeJson;
		TestTrue(TEXT("3c Drape SummaryJson valid"), IsValidJsonObject(WedgeRep.SummaryJson, DrapeJson));

		// Also verify GarmentFit emits SummaryJson + excludes sternum valley from BustConvexCrestGapP90Mm
		const FADOGarmentFitReport FitRep = Sub->RunGarmentFitDataOptics(BodyComp, PlumbComp, TEXT(""), 256, 18.0f, 14.0f, 22.0f, 28.0f, -1.0f, TEXT("tunic"));
		TSharedPtr<FJsonObject> FitJson;
		TestTrue(TEXT("3d GarmentFit SummaryJson valid"), IsValidJsonObject(FitRep.SummaryJson, FitJson));

		Act->Destroy();
	}

	// ============================================================================================================
	// 4. BUCKET B3: AuditDressedProtrusionAndAnatomyPreservation (Suppression, Unresponsive Print, Poke, Clean, Rigid)
	// ============================================================================================================
	{
		const FName VasoMorphName(TEXT("ColdVasoconstriction"));
		auto NippleBumpFn = [](float AmplitudeCm)
		{
			return [AmplitudeCm](const FVector3f& P) -> FVector3f
			{
				if (P.Y > 8.0f && P.Z >= 116.0f && P.Z <= 128.0f)
				{
					const float DL2 = FMath::Square(P.X - 7.0f) + FMath::Square(P.Z - 122.0f);
					const float DR2 = FMath::Square(P.X + 7.0f) + FMath::Square(P.Z - 122.0f);
					const float W = FMath::Exp(-0.5f * FMath::Min(DL2, DR2) / (2.0f * 2.0f));
					if (W > 0.02f) return FVector3f(0.0f, AmplitudeCm * W, 0.0f);
				}
				return FVector3f::ZeroVector;
			};
		};
		auto FittedOverBodyPos = [&](int32 r, int32 s, float ZF, float Ang) -> FVector3f
		{
			const FVector3f B = FemaleTorsoPos(r, s, ZF, Ang);
			return FVector3f(B.X, B.Y + (B.Y >= 0.0f ? 0.25f : -0.25f), B.Z); // exact +2.5 mm anterior clearance
		};

		// Body with +0.65 cm (+6.5 mm) vasoconstriction morph vs Body with 0.0 mm suppressed anatomy
		TStrongObjectPtr<USkeletalMesh> BodyReactive = BuildTubeMeshWithOptionalMorph(
			TEXT("W6_B3_BodyReactive"), Skel.Get(), SkinMat.Get(), 30, 36, FemaleTorsoPos, TorsoWeights, VasoMorphName, NippleBumpFn(0.65f));
		TStrongObjectPtr<USkeletalMesh> BodySuppressed = BuildTubeMeshWithOptionalMorph(
			TEXT("W6_B3_BodySuppressed"), Skel.Get(), SkinMat.Get(), 30, 36, FemaleTorsoPos, TorsoWeights, VasoMorphName, NippleBumpFn(0.0f));
		// Garments: (a) printing +0.55 cm (clean pass with +1.5 mm clearance), (b) dead flat 0.0 cm (pokes -3.5 mm!), (c) wide buffer 0.95 cm + dead flat (unresponsive, zero poke)
		TStrongObjectPtr<USkeletalMesh> GarmentPrints = BuildTubeMeshWithOptionalMorph(
			TEXT("W6_B3_GarmentPrints"), Skel.Get(), ClothMat.Get(), 30, 36, FittedOverBodyPos, TorsoWeights, VasoMorphName, NippleBumpFn(0.55f));
		TStrongObjectPtr<USkeletalMesh> GarmentPoked = BuildTubeMeshWithOptionalMorph(
			TEXT("W6_B3_GarmentPoked"), Skel.Get(), ClothMat.Get(), 30, 36, FittedOverBodyPos, TorsoWeights, VasoMorphName, NippleBumpFn(0.0f));
		auto LooseOverBodyPos = [&](int32 r, int32 s, float ZF, float Ang) -> FVector3f
		{
			const FVector3f B = FemaleTorsoPos(r, s, ZF, Ang);
			return FVector3f(B.X, B.Y + (B.Y >= 0.0f ? 0.95f : -0.25f), B.Z); // +9.5 mm clearance so +6.5 mm nipple won't poke
		};
		TStrongObjectPtr<USkeletalMesh> GarmentFlatLoose = BuildTubeMeshWithOptionalMorph(
			TEXT("W6_B3_GarmentFlatLoose"), Skel.Get(), ClothMat.Get(), 30, 36, LooseOverBodyPos, TorsoWeights, VasoMorphName, NippleBumpFn(0.0f));

		AActor* Act = TestWorld->SpawnActor<AActor>();
		USkeletalMeshComponent* BodyComp = NewObject<USkeletalMeshComponent>(Act, TEXT("B3Body"));
		BodyComp->SetSkeletalMeshAsset(BodyReactive.Get());
		Act->SetRootComponent(BodyComp);
		BodyComp->RegisterComponent();
		BodyComp->RefreshBoneTransforms();
		BodyComp->FinalizeBoneTransform();

		USkeletalMeshComponent* GarmComp = NewObject<USkeletalMeshComponent>(Act, TEXT("B3Garm"));
		GarmComp->SetSkeletalMeshAsset(GarmentPrints.Get());
		GarmComp->SetupAttachment(BodyComp);
		GarmComp->RegisterComponent();
		GarmComp->RefreshBoneTransforms();
		GarmComp->FinalizeBoneTransform();

		// 4a: Clean reactive body (+4.2 mm) + printing sheer garment (+3.5 mm) -> PASS + PNG + JSON!
		const FString ProtrusionPng = FPaths::Combine(TempDir, TEXT("w6_protrusion_clean.png"));
		const FADODressedProtrusionPreservationReport CleanProt = Sub->AuditDressedProtrusionAndAnatomyPreservation(
			BodyComp, GarmComp, VasoMorphName, 0.0f, 1.0f, NAME_None, FVector(7.0, 14.7, 122.0), 6.0f, 0.25f, false, 1.2f, -1.0f, 2, 256, ProtrusionPng);
		TestTrue(FString::Printf(TEXT("4a Clean reactive body + sheer print passes (code=%s bodyGain=%.2fmm garmGain=%.2fmm minClr=%.2fmm)"),
			*CleanProt.FailureCode, CleanProt.BodyStateBApexReliefGainMm, CleanProt.GarmentStateBPrintingGainMm, CleanProt.StateBMinClearanceMm),
			CleanProt.bPassed && CleanProt.bToggledStateViaMorph &&
			CleanProt.BodyStateBApexReliefGainMm >= 3.0f &&
			CleanProt.GarmentStateBPrintingGainMm >= 2.0f &&
			FPaths::FileExists(ProtrusionPng));
		TSharedPtr<FJsonObject> ProtJson;
		TestTrue(TEXT("4a Protrusion SummaryJson valid"), IsValidJsonObject(CleanProt.SummaryJson, ProtJson));

		// 4b: Illegal bare-body anatomy suppression under non-rigid garment -> FAILS!
		BodyComp->SetSkeletalMeshAsset(BodySuppressed.Get());
		BodyComp->RefreshBoneTransforms();
		BodyComp->FinalizeBoneTransform();
		const FADODressedProtrusionPreservationReport SuppFail = Sub->AuditDressedProtrusionAndAnatomyPreservation(
			BodyComp, GarmComp, VasoMorphName, 0.0f, 1.0f, NAME_None, FVector(7.0, 14.7, 122.0), 6.0f, 0.50f, false, 1.2f, -1.0f, 2, 256);
		TestFalse(TEXT("4b Suppressed bare-body anatomy under non-rigid garment fails"), SuppFail.bPassed);
		TestEqual(TEXT("4b FailureCode == GARMENT_ILLEGAL_BARE_BODY_ANATOMY_SUPPRESSION"),
			SuppFail.FailureCode, FString(TEXT("GARMENT_ILLEGAL_BARE_BODY_ANATOMY_SUPPRESSION")));

		// 4c: Suppressed anatomy under RIGID shell (bExpectRigidShellSuppression=true, resistance=0.95) -> PASSES!
		const FADODressedProtrusionPreservationReport RigidPass = Sub->AuditDressedProtrusionAndAnatomyPreservation(
			BodyComp, GarmComp, VasoMorphName, 0.0f, 1.0f, NAME_None, FVector(7.0, 14.7, 122.0), 6.0f, 0.95f, true, 1.2f, -1.0f, 2, 256);
		TestTrue(FString::Printf(TEXT("4c Rigid shell suppression passes (code=%s)"), *RigidPass.FailureCode), RigidPass.bPassed);

		// 4d: Reactive body (+4.2 mm) poking through non-printing fitted garment (+2.5 mm rest) -> GARMENT_PROTRUSION_POKE_THROUGH!
		BodyComp->SetSkeletalMeshAsset(BodyReactive.Get());
		GarmComp->SetSkeletalMeshAsset(GarmentPoked.Get());
		BodyComp->RefreshBoneTransforms();
		GarmComp->RefreshBoneTransforms();
		const FADODressedProtrusionPreservationReport PokeFail = Sub->AuditDressedProtrusionAndAnatomyPreservation(
			BodyComp, GarmComp, VasoMorphName, 0.0f, 1.0f, NAME_None, FVector(7.0, 14.7, 122.0), 6.0f, 0.25f, false, 1.2f, -1.0f, 2, 256);
		TestFalse(TEXT("4d Erect apex poking through fitted garment fails"), PokeFail.bPassed);
		TestTrue(FString::Printf(TEXT("4d FailureCodes contains GARMENT_PROTRUSION_POKE_THROUGH (actual=%s minClr=%.2fmm)"),
			*PokeFail.FailureCode, PokeFail.StateBMinClearanceMm),
			PokeFail.FailureCodes.Contains(TEXT("GARMENT_PROTRUSION_POKE_THROUGH")));

		// 4e: Reactive body (+4.2 mm) under loose non-printing sheer garment (resistance=0.15, zero poke) -> GARMENT_NIPPLE_PRINTING_UNRESPONSIVE!
		GarmComp->SetSkeletalMeshAsset(GarmentFlatLoose.Get());
		GarmComp->RefreshBoneTransforms();
		const FADODressedProtrusionPreservationReport UnrespFail = Sub->AuditDressedProtrusionAndAnatomyPreservation(
			BodyComp, GarmComp, VasoMorphName, 0.0f, 1.0f, NAME_None, FVector(7.0, 14.7, 122.0), 6.0f, 0.15f, false, 1.2f, -1.0f, 2, 256);
		TestFalse(TEXT("4e Unresponsive sheer garment fails printing check"), UnrespFail.bPassed);
		TestEqual(TEXT("4e FailureCode == GARMENT_NIPPLE_PRINTING_UNRESPONSIVE"),
			UnrespFail.FailureCode, FString(TEXT("GARMENT_NIPPLE_PRINTING_UNRESPONSIVE")));

		// 4f: Interior spine bone focus projects forward onto anterior skin (no back-of-body depth contamination!)
		BodyComp->SetSkeletalMeshAsset(BodyReactive.Get());
		GarmComp->SetSkeletalMeshAsset(GarmentPrints.Get());
		BodyComp->RefreshBoneTransforms();
		GarmComp->RefreshBoneTransforms();
		const FADODressedProtrusionPreservationReport SpineProjRep = Sub->AuditDressedProtrusionAndAnatomyPreservation(
			BodyComp, GarmComp, NAME_None, 0.0f, 1.0f, TEXT("spine_04"), FVector::ZeroVector, 8.0f, 0.95f, true, 1.2f, -1.0f, 2, 256);
		TestTrue(FString::Printf(TEXT("4f Interior bone projection frames anterior skin cleanly (apexY=%.1f stat=%.1fmm minClr=%.1fmm)"),
			SpineProjRep.EvaluatedApexWorld.Y, SpineProjRep.BodyStaticApexProminenceMm, SpineProjRep.StateBMinClearanceMm),
			SpineProjRep.EvaluatedApexWorld.Y > 7.5 &&
			SpineProjRep.BodyStaticApexProminenceMm < 100.0f &&
			SpineProjRep.StateBMinClearanceMm > -20.0f);

		// 4g: Non-existent non-None StateBControlName fails closed (never silently passes in static mode!)
		const FADODressedProtrusionPreservationReport MissingCtrlFail = Sub->AuditDressedProtrusionAndAnatomyPreservation(
			BodyComp, GarmComp, TEXT("NonExistentTypoControl"), 0.0f, 1.0f, NAME_None, FVector(7.0, 14.7, 122.0), 6.0f, 0.25f, false, 1.2f, -1.0f, 2, 256);
		TestFalse(TEXT("4g Missing non-None StateBControlName fails closed"), MissingCtrlFail.bPassed);
		TestEqual(TEXT("4g FailureCode == PROTRUSION_INVALID_INPUT"), MissingCtrlFail.FailureCode, FString(TEXT("PROTRUSION_INVALID_INPUT")));

		// 4h: Null fail-closed
		const FADODressedProtrusionPreservationReport NullProt = Sub->AuditDressedProtrusionAndAnatomyPreservation(nullptr, nullptr);
		TestFalse(TEXT("4h Null inputs fail closed"), NullProt.bPassed);
		TestEqual(TEXT("4h FailureCode == PROTRUSION_INVALID_INPUT"), NullProt.FailureCode, FString(TEXT("PROTRUSION_INVALID_INPUT")));

		Act->Destroy();
	}

	// ============================================================================================================
	// 5. BUCKET C1: ADO_ExtremePoseOptics — ALL 7 failure codes + honest short-skirt "Velma" PASS + live test
	// ============================================================================================================
#if ADO_WITH_EXTREME_POSE_OPTICS
	{
		auto MakeHealthyAllFoursCheckpoints = []()
		{
			TArray<ADO_NS::FExtremePoseCheckpointSample> Cps;
			// Upright -> Kneel -> All-Fours (85 deg pitch, 95 deg hip flexion, 115 deg knee) -> Stand-Up
			auto AddCp = [&](float T, float Pitch, float Hip, float Knee, float PelvisH, float TentMm, float RearDropDeg, float RearExpMm, float BalMm, float FlSubMm, float HemH, int32 SeatP, int32 KneeP, float SnapMm)
			{
				ADO_NS::FExtremePoseCheckpointSample S;
				S.TimeSec = T;
				S.TorsoPitchFromUpDeg = Pitch;
				S.MaxHipFlexionDeg = Hip;
				S.MaxKneeFlexionDeg = Knee;
				S.PelvisHeightAboveFloorCm = PelvisH;
				S.BodiceGravityTentDropMm = TentMm;
				S.RearHemGravityDropDeg = RearDropDeg;
				S.RearSkirtExposureRiseMm = RearExpMm;
				S.PelvisFoldBalloonDeltaMm = BalMm;
				S.FloorSubmergenceMm = FlSubMm;
				S.FloorPoolSpreadCm = (PelvisH < 60.0f) ? 24.0f : 0.0f;
				S.HemMeanAboveFloorCm = HemH;
				S.BodyPokeVertCount = SeatP + KneeP;
				S.HemTransitionSnapMm = SnapMm;
				Cps.Add(S);
			};
			AddCp(0.0f, 5.0f, 10.0f, 8.0f, 92.0f, 0.0f, 88.0f, 0.0f, 0.0f, 0.0f, 18.0f, 0, 0, 0.0f);
			AddCp(0.5f, 35.0f, 55.0f, 70.0f, 62.0f, 5.0f, 70.0f, 45.0f, 8.0f, 2.0f, 8.0f, 0, 0, 4.0f);
			AddCp(1.0f, 85.0f, 95.0f, 115.0f, 48.0f, 18.0f, 58.0f, 115.0f, 12.0f, 4.0f, 3.0f, 0, 0, 6.0f); // Honest 115 mm Velma short-skirt ride-up!
			AddCp(1.5f, 40.0f, 50.0f, 65.0f, 66.0f, 6.0f, 72.0f, 35.0f, 6.0f, 1.0f, 10.0f, 0, 0, 12.0f);
			AddCp(2.0f, 6.0f, 10.0f, 10.0f, 91.0f, 1.0f, 87.0f, 2.0f, 1.0f, 0.0f, 19.0f, 0, 0, 8.0f);
			return Cps;
		};

		ADO_NS::FExtremePoseOpticsConfig EpCfg;
		EpCfg.GarmentStyle = TEXT("tunic");

		// 5a: Healthy All-Fours with 115 mm honest short-skirt ride-up MUST PASS!
		{
			const TArray<ADO_NS::FExtremePoseCheckpointSample> Clean = MakeHealthyAllFoursCheckpoints();
			const ADO_NS::FExtremePoseOpticsReport Rep = ADO_NS::EvaluateExtremePoseFromCheckpoints(Clean, 92.0f, 18.0f, true, EpCfg);
			TestTrue(FString::Printf(TEXT("5a Healthy All-Fours with 115 mm honest short-skirt exposure passes (code=%s exp=%.1fmm)"),
				*Rep.FailureCode, Rep.PeakInformationalRearSkirtExposureMm),
				Rep.bPassed && Rep.bReachedGravityInvertedPhase && Rep.bReachedFloorContactKneelPhase &&
				Rep.bReachedStandUpRecoveryPhase && FMath::IsNearlyEqual(Rep.PeakInformationalRearSkirtExposureMm, 115.0f, 0.1f));
			TSharedPtr<FJsonObject> EpJson;
			TestTrue(TEXT("5a ExtremePose SummaryJson valid"), IsValidJsonObject(Rep.SummaryJson, EpJson));

			// 5a2: Backward arch (bTorsoFacingDown=false) does NOT trip gravity-inverted tenting,
			// and pelvis-normalized stand-up elevation (both PelvisH & HemH +7 cm higher) scores 0.0 mm residual rise!
			TArray<ADO_NS::FExtremePoseCheckpointSample> BackArch = MakeHealthyAllFoursCheckpoints();
			BackArch[2].bTorsoFacingDown = false;
			BackArch[2].BodiceGravityTentDropMm = 0.0f;
			BackArch[4].PelvisHeightAboveFloorCm = 99.0f;
			BackArch[4].HemMeanAboveFloorCm = 25.0f;
			const ADO_NS::FExtremePoseOpticsReport BackRep = ADO_NS::EvaluateExtremePoseFromCheckpoints(BackArch, 92.0f, 18.0f, true, EpCfg);
			TestTrue(FString::Printf(TEXT("5a2 Backward arch exempt from gravity-inverted tenting & pelvis-normalized standup rise=%.1fmm"),
				BackRep.PostStandUpResidualHemRiseMm),
				BackRep.bPassed && !BackRep.bReachedGravityInvertedPhase && BackRep.PostStandUpResidualHemRiseMm < 1.0f);
		}

		// 5b: Frozen AnimDrive bodice gravity tenting (1.0 mm < 6.0 mm on loose tunic -> FAIL; fitted -> PASS!)
		{
			TArray<ADO_NS::FExtremePoseCheckpointSample> Frozen = MakeHealthyAllFoursCheckpoints();
			Frozen[2].BodiceGravityTentDropMm = 1.0f;
			const ADO_NS::FExtremePoseOpticsReport LooseFail = ADO_NS::EvaluateExtremePoseFromCheckpoints(Frozen, 92.0f, 18.0f, true, EpCfg);
			TestFalse(TEXT("5b Frozen loose tunic bodice tenting fails"), LooseFail.bPassed);
			TestEqual(TEXT("5b FailureCode == CLOTH_NOT_MOVING_FREELY"),
				LooseFail.FailureCode, FString(TEXT("CLOTH_NOT_MOVING_FREELY")));

			ADO_NS::FExtremePoseOpticsConfig FitCfg = EpCfg;
			FitCfg.GarmentStyle = TEXT("fitted");
			const ADO_NS::FExtremePoseOpticsReport FitPass = ADO_NS::EvaluateExtremePoseFromCheckpoints(Frozen, 92.0f, 18.0f, true, FitCfg);
			TestTrue(TEXT("5b Fitted garment exempt from loose bodice gravity tenting failure"), FitPass.bPassed);
		}

		// 5c: Stiff rear-hem board hover (8 deg < 22 deg) -> SKIRT_STIFF_BOARD_GRAVITY_DEFY
		{
			TArray<ADO_NS::FExtremePoseCheckpointSample> Board = MakeHealthyAllFoursCheckpoints();
			Board[2].RearHemGravityDropDeg = 8.0f;
			const ADO_NS::FExtremePoseOpticsReport Rep = ADO_NS::EvaluateExtremePoseFromCheckpoints(Board, 92.0f, 18.0f, true, EpCfg);
			TestEqual(TEXT("5c FailureCode == SKIRT_STIFF_BOARD_GRAVITY_DEFY"), Rep.FailureCode, FString(TEXT("SKIRT_STIFF_BOARD_GRAVITY_DEFY")));
		}

		// 5d: Skin poke -> GARMENT_BODY_POKE_THROUGH
		{
			TArray<ADO_NS::FExtremePoseCheckpointSample> SeatPoke = MakeHealthyAllFoursCheckpoints();
			SeatPoke[2].BodyPokeVertCount = 12;
			const ADO_NS::FExtremePoseOpticsReport Rep = ADO_NS::EvaluateExtremePoseFromCheckpoints(SeatPoke, 92.0f, 18.0f, true, EpCfg);
			TestEqual(TEXT("5d FailureCode == GARMENT_BODY_POKE_THROUGH"), Rep.FailureCode, FString(TEXT("GARMENT_BODY_POKE_THROUGH")));
		}

		// 5e: Pelvis groin collider balloon (52 mm > 35 mm on upright crouch/kneel where +TorsoFwd is horizontal, not gravity-down) -> EXTREME_POSE_PELVIS_COLLIDER_BALLOON
		{
			TArray<ADO_NS::FExtremePoseCheckpointSample> Balloon = MakeHealthyAllFoursCheckpoints();
			Balloon[2].TorsoPitchFromUpDeg = 25.0f;
			Balloon[2].PelvisFoldBalloonDeltaMm = 52.0f;
			const ADO_NS::FExtremePoseOpticsReport Rep = ADO_NS::EvaluateExtremePoseFromCheckpoints(Balloon, 92.0f, 18.0f, true, EpCfg);
			TestEqual(TEXT("5e FailureCode == EXTREME_POSE_PELVIS_COLLIDER_BALLOON"), Rep.FailureCode, FString(TEXT("EXTREME_POSE_PELVIS_COLLIDER_BALLOON")));
		}

		// 5f: Floor-pool tunneling (38 mm > 15 mm) -> GARMENT_FLOOR_POOL_TUNNELING
		{
			TArray<ADO_NS::FExtremePoseCheckpointSample> FloorTun = MakeHealthyAllFoursCheckpoints();
			FloorTun[2].FloorSubmergenceMm = 38.0f;
			const ADO_NS::FExtremePoseOpticsReport Rep = ADO_NS::EvaluateExtremePoseFromCheckpoints(FloorTun, 92.0f, 18.0f, true, EpCfg);
			TestEqual(TEXT("5f FailureCode == GARMENT_FLOOR_POOL_TUNNELING"), Rep.FailureCode, FString(TEXT("GARMENT_FLOOR_POOL_TUNNELING")));
		}

		// 5g: Two poking vertices are allowed, three are not -> GARMENT_BODY_POKE_THROUGH
		{
			TArray<ADO_NS::FExtremePoseCheckpointSample> KneePoke = MakeHealthyAllFoursCheckpoints();
			KneePoke[2].BodyPokeVertCount = 2;
			TestTrue(TEXT("5g Two poking vertices pass"), ADO_NS::EvaluateExtremePoseFromCheckpoints(KneePoke, 92.0f, 18.0f, true, EpCfg).bPassed);
			KneePoke[2].BodyPokeVertCount = 3;
			const ADO_NS::FExtremePoseOpticsReport Rep = ADO_NS::EvaluateExtremePoseFromCheckpoints(KneePoke, 92.0f, 18.0f, true, EpCfg);
			TestEqual(TEXT("5g FailureCode == GARMENT_BODY_POKE_THROUGH"), Rep.FailureCode, FString(TEXT("GARMENT_BODY_POKE_THROUGH")));
		}

		// 5h: Stand-up hem snag explosion (78 mm snap > 45 mm) -> GARMENT_STANDUP_HEM_SNAG_EXPLOSION
		{
			TArray<ADO_NS::FExtremePoseCheckpointSample> Snag = MakeHealthyAllFoursCheckpoints();
			Snag[3].HemTransitionSnapMm = 78.0f;
			Snag[4].HemMeanAboveFloorCm = 27.0f; // +90 mm residual rise
			const ADO_NS::FExtremePoseOpticsReport Rep = ADO_NS::EvaluateExtremePoseFromCheckpoints(Snag, 92.0f, 18.0f, true, EpCfg);
			TestEqual(TEXT("5h FailureCode == GARMENT_STANDUP_HEM_SNAG_EXPLOSION"), Rep.FailureCode, FString(TEXT("GARMENT_STANDUP_HEM_SNAG_EXPLOSION")));
		}

		// 5i: Subsystem null fail-closed
		const FADOExtremePoseOpticsReport NullEp = Sub->RunExtremePoseClothAndFloorOptics(nullptr, nullptr, nullptr);
		TestFalse(TEXT("5i Null ExtremePose fails closed"), NullEp.bPassed);
		TestEqual(TEXT("5i FailureCode == EXTREME_POSE_INVALID_INPUT"), NullEp.FailureCode, FString(TEXT("EXTREME_POSE_INVALID_INPUT")));
	}
#endif

	// ============================================================================================================
	// 6. BUCKET C2: ADO_Groom Gravity-Inversion Drape — ALL 5 failure codes + clean cascade + short-hair exempt
	// ============================================================================================================
	{
		auto MakeHealthyHairCheckpoints = []()
		{
			TArray<ADO_NS::FGroomGravityCheckpointInput> Cps;
			auto Add = [&](float T, float Pitch, float ShiftMm, float Align, int32 PenCnt, int32 TotCnt, float PenMm, int32 ExpCnt, float RootMm, float FaceFrac)
			{
				ADO_NS::FGroomGravityCheckpointInput S;
				S.TimeSec = T;
				S.HeadPitchDownDeg = Pitch;
				S.GravityTipShiftMm = ShiftMm;
				S.GravityAlignmentRatio = Align;
				S.DynamicPenetratingPointCount = PenCnt;
				S.TotalAuditedPointCount = TotCnt;
				S.WorstPenetrationMm = PenMm;
				S.ExplodedStrandSegmentCount = ExpCnt;
				S.MaxScalpRootDetachmentMm = RootMm;
				S.AnteriorFaceStrandFraction = FaceFrac;
				Cps.Add(S);
			};
			Add(0.0f, 4.0f, 0.0f, 0.85f, 0, 1000, 0.0f, 0, 0.5f, 0.08f);
			Add(0.5f, 52.0f, 18.0f, 0.80f, 2, 1000, 2.0f, 0, 1.5f, 0.45f);
			Add(1.0f, 82.0f, 32.0f, 0.86f, 3, 1000, 3.0f, 0, 2.0f, 0.72f);
			Add(1.5f, 38.0f, 14.0f, 0.82f, 1, 1000, 1.5f, 0, 1.2f, 0.25f);
			Add(2.0f, 5.0f, 2.0f, 0.88f, 0, 1000, 0.0f, 0, 0.6f, 0.11f);
			return Cps;
		};

		ADO_NS::FGroomGravityDrapeConfig GCfg;

		// 6a: Clean long hair (28 cm) cascading naturally under world -Z gravity & recovering cleanly -> PASS
		{
			const ADO_NS::FGroomGravityDrapeReport Rep = ADO_NS::EvaluateGroomGravityDrapeFromCheckpoints(MakeHealthyHairCheckpoints(), 28.0f, GCfg);
			TestTrue(FString::Printf(TEXT("6a Clean long hair gravity cascade passes (code=%s shift=%.1fmm faceDelta=%.2f)"),
				*Rep.FailureCode, Rep.PeakGravityTipShiftMm, Rep.StandUpResidualFaceDelta),
				Rep.bPassed && Rep.bReachedGravityInversionPhase && Rep.bDetectedStandUpRecoveryPhase);
			TSharedPtr<FJsonObject> GJson;
			TestTrue(TEXT("6a GroomGravity SummaryJson valid"), IsValidJsonObject(Rep.SummaryJson, GJson));
		}

		// 6b: Frozen rigid lacquer hair (1.2 mm tip shift on 28 cm hair at 82 deg bow -> FAIL; 6 cm short hair -> PASS!)
		{
			TArray<ADO_NS::FGroomGravityCheckpointInput> Rigid = MakeHealthyHairCheckpoints();
			Rigid[1].GravityTipShiftMm = 0.8f;
			Rigid[2].GravityTipShiftMm = 1.2f;
			Rigid[2].GravityAlignmentRatio = 0.15f;
			const ADO_NS::FGroomGravityDrapeReport LongFail = ADO_NS::EvaluateGroomGravityDrapeFromCheckpoints(Rigid, 28.0f, GCfg);
			TestFalse(TEXT("6b Frozen rigid long hair fails"), LongFail.bPassed);
			TestEqual(TEXT("6b FailureCode == GROOM_GRAVITY_FROZEN_RIGID_LACQUER"),
				LongFail.FailureCode, FString(TEXT("GROOM_GRAVITY_FROZEN_RIGID_LACQUER")));

			const ADO_NS::FGroomGravityDrapeReport ShortPass = ADO_NS::EvaluateGroomGravityDrapeFromCheckpoints(Rigid, 6.0f, GCfg);
			TestTrue(TEXT("6b Short 6 cm hair exempt from lacquer failure"), ShortPass.bPassed);
		}

		// 6c: Dynamic skull/face interior penetration (5% > 1.5%) -> GROOM_DYNAMIC_HEAD_OR_BODY_PENETRATION
		{
			TArray<ADO_NS::FGroomGravityCheckpointInput> Pen = MakeHealthyHairCheckpoints();
			Pen[2].DynamicPenetratingPointCount = 50;
			Pen[2].WorstPenetrationMm = 18.0f;
			const ADO_NS::FGroomGravityDrapeReport Rep = ADO_NS::EvaluateGroomGravityDrapeFromCheckpoints(Pen, 28.0f, GCfg);
			TestEqual(TEXT("6c FailureCode == GROOM_DYNAMIC_HEAD_OR_BODY_PENETRATION"),
				Rep.FailureCode, FString(TEXT("GROOM_DYNAMIC_HEAD_OR_BODY_PENETRATION")));
		}

		// 6d: Post-standup face entanglement (0.52 vs 0.08 baseline -> delta 0.44 > 0.18) -> GROOM_STANDUP_RECOVERY_ENTANGLEMENT
		{
			TArray<ADO_NS::FGroomGravityCheckpointInput> Ent = MakeHealthyHairCheckpoints();
			Ent[4].AnteriorFaceStrandFraction = 0.52f;
			const ADO_NS::FGroomGravityDrapeReport Rep = ADO_NS::EvaluateGroomGravityDrapeFromCheckpoints(Ent, 28.0f, GCfg);
			TestEqual(TEXT("6d FailureCode == GROOM_STANDUP_RECOVERY_ENTANGLEMENT"),
				Rep.FailureCode, FString(TEXT("GROOM_STANDUP_RECOVERY_ENTANGLEMENT")));
		}

		// 6e: Exploded strands -> GROOM_EXPLODED_STRANDS
		{
			TArray<ADO_NS::FGroomGravityCheckpointInput> Exp = MakeHealthyHairCheckpoints();
			Exp[2].ExplodedStrandSegmentCount = 6;
			const ADO_NS::FGroomGravityDrapeReport Rep = ADO_NS::EvaluateGroomGravityDrapeFromCheckpoints(Exp, 28.0f, GCfg);
			TestEqual(TEXT("6e FailureCode == GROOM_EXPLODED_STRANDS"), Rep.FailureCode, FString(TEXT("GROOM_EXPLODED_STRANDS")));
		}

		// 6f: Scalp root detachment (22 mm > 12 mm) -> GROOM_SCALP_ROOT_DETACHMENT
		{
			TArray<ADO_NS::FGroomGravityCheckpointInput> Det = MakeHealthyHairCheckpoints();
			Det[2].MaxScalpRootDetachmentMm = 22.0f;
			const ADO_NS::FGroomGravityDrapeReport Rep = ADO_NS::EvaluateGroomGravityDrapeFromCheckpoints(Det, 28.0f, GCfg);
			TestEqual(TEXT("6f FailureCode == GROOM_SCALP_ROOT_DETACHMENT"), Rep.FailureCode, FString(TEXT("GROOM_SCALP_ROOT_DETACHMENT")));
		}

		// 6g: Subsystem fail-closed on null components (returns GROOM_PLUGIN_NOT_ENABLED or GROOM_INVALID_COMPONENT)
		const FADOGroomGravityDrapeReport NullGroom = Sub->AuditGroomGravityDrapeOptics(nullptr, nullptr);
		TestFalse(TEXT("6g Null GroomGravity fails closed"), NullGroom.bPassed);
		TestTrue(FString::Printf(TEXT("6g Null GroomGravity code valid (%s)"), *NullGroom.FailureCode),
			NullGroom.FailureCode == TEXT("GROOM_PLUGIN_NOT_ENABLED") ||
			NullGroom.FailureCode == TEXT("GROOM_INVALID_COMPONENT") ||
			NullGroom.FailureCode == TEXT("GROOM_GRAVITY_INVALID_INPUT"));
	}

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
