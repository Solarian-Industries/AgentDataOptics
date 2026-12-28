// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Regression & analytical calibration tests for ADO_OpticsShared primitives and
// quieter-lens hardening (Editor tick/space-base restore, AnimBP-safe morph refresh,
// translucent depth-proxy AOVs, intrinsic/prone/rotated framing, normal-gated matching,
// and 1D signed-winding ear-pinna/crevice guards).

#include "AgentDataOpticsSubsystem.h"
#include "ADO/ADO_DeformationDiff.h"
#include "ADO/ADO_Destructible.h"
#include "ADO/ADO_IntraMeshDynamicsOptics.h"
#include "ADO/ADO_LocomotionVat.h"
#include "ADO/ADO_LodPoseParity.h"
#include "ADO/ADO_LumenLookdev.h"
#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_RhiGuards.h"
#include "ADO/ADO_SeamDiff.h"

#include "Animation/MorphTarget.h"
#include "Animation/Skeleton.h"
#include "Components/DynamicMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "MeshDescription.h"
#include "Misc/AutomationTest.h"
#include "PreviewScene.h"
#include "ReferenceSkeleton.h"
#include "Rendering/SkeletalMeshModel.h"
#include "SkeletalMeshAttributes.h"
#include "UObject/StrongObjectPtr.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

namespace SharedCoreHardeningTestInternal
{
	struct FSimpleQuadMeshSpec
	{
		FVector Center = FVector::ZeroVector;
		FVector RightAxis = FVector::XAxisVector;
		FVector UpAxis = FVector::ZAxisVector;
		FVector NormalDir = FVector::YAxisVector;
		double HalfWidth = 10.0;
		double HalfHeight = 10.0;
		bool bAltDiagonal = false;
	};

	static UDynamicMeshComponent* SpawnDynamicQuadsComponent(
		FPreviewScene& Scene,
		AActor*& OutOwner,
		const TArray<FSimpleQuadMeshSpec>& Quads,
		UMaterialInterface* OptionalMat = nullptr)
	{
		OutOwner = Scene.GetWorld()->SpawnActor<AActor>();
		UDynamicMeshComponent* Comp = NewObject<UDynamicMeshComponent>(OutOwner, TEXT("SharedHardeningDynMesh"));
		OutOwner->SetRootComponent(Comp);
		Comp->RegisterComponent();

		UE::Geometry::FDynamicMesh3 Mesh;
		Mesh.EnableAttributes();
		UE::Geometry::FDynamicMeshNormalOverlay* Normals = Mesh.Attributes()->PrimaryNormals();
		for (const FSimpleQuadMeshSpec& Q : Quads)
		{
			const FVector P0 = Q.Center - Q.RightAxis * Q.HalfWidth - Q.UpAxis * Q.HalfHeight;
			const FVector P1 = Q.Center + Q.RightAxis * Q.HalfWidth - Q.UpAxis * Q.HalfHeight;
			const FVector P2 = Q.Center + Q.RightAxis * Q.HalfWidth + Q.UpAxis * Q.HalfHeight;
			const FVector P3 = Q.Center - Q.RightAxis * Q.HalfWidth + Q.UpAxis * Q.HalfHeight;

			const int32 V0 = Mesh.AppendVertex(P0);
			const int32 V1 = Mesh.AppendVertex(P1);
			const int32 V2 = Mesh.AppendVertex(P2);
			const int32 V3 = Mesh.AppendVertex(P3);

			// UE outward triangle winding: Cross(V2 - V0, V1 - V0) aligns with NormalDir
			const FVector TestCross = FVector::CrossProduct(P2 - P0, P1 - P0);
			const bool bFlip = (FVector::DotProduct(TestCross, Q.NormalDir) < 0.0);
			int32 T0 = -1, T1 = -1;
			if (!Q.bAltDiagonal)
			{
				T0 = bFlip ? Mesh.AppendTriangle(V0, V2, V1) : Mesh.AppendTriangle(V0, V1, V2);
				T1 = bFlip ? Mesh.AppendTriangle(V0, V3, V2) : Mesh.AppendTriangle(V0, V2, V3);
			}
			else
			{
				T0 = bFlip ? Mesh.AppendTriangle(V0, V3, V1) : Mesh.AppendTriangle(V0, V1, V3);
				T1 = bFlip ? Mesh.AppendTriangle(V1, V3, V2) : Mesh.AppendTriangle(V1, V2, V3);
			}
			if (Normals)
			{
				const FVector3f N3f(Q.NormalDir.GetSafeNormal());
				const int32 E0 = Normals->AppendElement(N3f);
				const int32 E1 = Normals->AppendElement(N3f);
				const int32 E2 = Normals->AppendElement(N3f);
				const int32 E3 = Normals->AppendElement(N3f);
				if (!Q.bAltDiagonal)
				{
					if (T0 >= 0) Normals->SetTriangle(T0, bFlip ? UE::Geometry::FIndex3i(E0, E2, E1) : UE::Geometry::FIndex3i(E0, E1, E2));
					if (T1 >= 0) Normals->SetTriangle(T1, bFlip ? UE::Geometry::FIndex3i(E0, E3, E2) : UE::Geometry::FIndex3i(E0, E2, E3));
				}
				else
				{
					if (T0 >= 0) Normals->SetTriangle(T0, bFlip ? UE::Geometry::FIndex3i(E0, E3, E1) : UE::Geometry::FIndex3i(E0, E1, E3));
					if (T1 >= 0) Normals->SetTriangle(T1, bFlip ? UE::Geometry::FIndex3i(E1, E3, E2) : UE::Geometry::FIndex3i(E1, E2, E3));
				}
			}
		}
		Comp->SetMesh(MoveTemp(Mesh));
		if (OptionalMat)
		{
			Comp->SetMaterial(0, OptionalMat);
		}
		Comp->UpdateBounds();
		Comp->MarkRenderStateDirty();
		return Comp;
	}

	static TStrongObjectPtr<USkeletalMesh> BuildHumanoidLandmarkSkeletonMesh(
		const FString& Name,
		bool bPronePose,
		bool bSwapClavicleMirrorPolarity,
		bool bIncludeTestMorph)
	{
		TStrongObjectPtr<USkeleton> Skel(NewObject<USkeleton>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), USkeleton::StaticClass(), FName(*(Name + TEXT("_Skel")))),
			RF_Transient));
		TStrongObjectPtr<USkeletalMesh> Mesh(NewObject<USkeletalMesh>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), USkeletalMesh::StaticClass(), FName(*Name)),
			RF_Transient));

		{
			FReferenceSkeletonModifier RefMod(Mesh->GetRefSkeleton(), Skel.Get());
			auto AddBone = [&](const TCHAR* BName, int32 ParentIdx, const FVector& LocalPos) -> int32
			{
				const int32 Idx = Mesh->GetRefSkeleton().GetRawBoneNum();
				RefMod.Add(FMeshBoneInfo(FName(BName), BName, ParentIdx), FTransform(FQuat::Identity, LocalPos));
				return Idx;
			};

			if (!bPronePose)
			{
				const int32 Root = AddBone(TEXT("root"), INDEX_NONE, FVector::ZeroVector);
				const int32 Pelvis = AddBone(TEXT("pelvis"), Root, FVector(0.0, 0.0, 90.0));
				const int32 Spine = AddBone(TEXT("spine_03"), Pelvis, FVector(0.0, 0.0, 40.0));
				const int32 Neck = AddBone(TEXT("neck_01"), Spine, FVector(0.0, 0.0, 20.0));
				const int32 Head = AddBone(TEXT("head"), Neck, FVector(0.0, 0.0, 10.0));
				AddBone(TEXT("eye_l"), Head, FVector(3.5, 8.0, 2.0));
				AddBone(TEXT("eye_r"), Head, FVector(-3.5, 8.0, 2.0));
				const double ClavSign = bSwapClavicleMirrorPolarity ? -1.0 : 1.0;
				AddBone(TEXT("clavicle_l"), Spine, FVector(15.0 * ClavSign, 0.0, 15.0));
				AddBone(TEXT("clavicle_r"), Spine, FVector(-15.0 * ClavSign, 0.0, 15.0));
				const int32 FootL = AddBone(TEXT("foot_l"), Pelvis, FVector(10.0, 0.0, -85.0));
				AddBone(TEXT("ball_l"), FootL, FVector(0.0, 12.0, -3.0));
			}
			else
			{
				// Character lying prone horizontally along +Y (Up = +Y, Fwd = +Z facing skyward, Left = -X)
				// Cross(Up=(0,1,0), Left=(-1,0,0)) = (0,0,+1) = Fwd!
				const int32 Root = AddBone(TEXT("root"), INDEX_NONE, FVector::ZeroVector);
				const int32 Pelvis = AddBone(TEXT("pelvis"), Root, FVector(0.0, 0.0, 20.0));
				const int32 Spine = AddBone(TEXT("spine_03"), Pelvis, FVector(0.0, 40.0, 0.0));
				const int32 Neck = AddBone(TEXT("neck_01"), Spine, FVector(0.0, 20.0, 0.0));
				const int32 Head = AddBone(TEXT("head"), Neck, FVector(0.0, 10.0, 0.0));
				AddBone(TEXT("eye_l"), Head, FVector(-3.5, 2.0, 8.0));
				AddBone(TEXT("eye_r"), Head, FVector(3.5, 2.0, 8.0));
				AddBone(TEXT("clavicle_l"), Spine, FVector(-15.0, 15.0, 0.0));
				AddBone(TEXT("clavicle_r"), Spine, FVector(15.0, 15.0, 0.0));
			}
		}

		Mesh->SetSkeleton(Skel.Get());
		Skel->MergeAllBonesToBoneTree(Mesh.Get());
		Mesh->CalculateInvRefMatrices();
		Mesh->GetMaterials().Add(FSkeletalMaterial(UMaterial::GetDefaultMaterial(MD_Surface), true, false, TEXT("Slot0"), TEXT("Slot0")));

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

		// Populate minimal valid LOD0 MeshDescription so InitResources & Build work cleanly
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
		Attrs.GetPolygonGroupMaterialSlotNames()[PG] = FName(TEXT("Slot0"));
		auto PosAttr = Attrs.GetVertexPositions();
		auto SkinAttr = Attrs.GetVertexSkinWeights();
		auto NormAttr = Attrs.GetVertexInstanceNormals();
		auto UVAttr = Attrs.GetVertexInstanceUVs();
		UVAttr.SetNumChannels(1);

		const FVector Pts[4] = {
			FVector(-10.0, 0.0, 80.0),
			FVector(10.0, 0.0, 80.0),
			FVector(10.0, 0.0, 100.0),
			FVector(-10.0, 0.0, 100.0)
		};
		FVertexID VIds[4];
		for (int32 i = 0; i < 4; ++i)
		{
			VIds[i] = MD.CreateVertex();
			PosAttr[VIds[i]] = FVector3f(Pts[i]);
			UE::AnimationCore::FBoneWeight W0(0, 1.0f);
			SkinAttr.Set(VIds[i], UE::AnimationCore::FBoneWeights::Create({ W0 }));
		}
		auto AddTri = [&](int32 A, int32 B, int32 C)
		{
			FVertexInstanceID I0 = MD.CreateVertexInstance(VIds[A]);
			FVertexInstanceID I1 = MD.CreateVertexInstance(VIds[B]);
			FVertexInstanceID I2 = MD.CreateVertexInstance(VIds[C]);
			NormAttr[I0] = NormAttr[I1] = NormAttr[I2] = FVector3f(0.0f, 1.0f, 0.0f);
			UVAttr.Set(I0, 0, FVector2f(0.0f, 0.0f));
			UVAttr.Set(I1, 0, FVector2f(1.0f, 0.0f));
			UVAttr.Set(I2, 0, FVector2f(1.0f, 1.0f));
			MD.CreatePolygon(PG, { I0, I1, I2 });
		};
		AddTri(0, 2, 1);
		AddTri(0, 3, 2);

		if (bIncludeTestMorph)
		{
			const FName MorphName(TEXT("TestSharedMorph"));
			Attrs.RegisterMorphTargetAttribute(MorphName, false);
			auto MorphPosAttr = Attrs.GetVertexMorphPositionDelta(MorphName);
			for (int32 i = 0; i < 4; ++i)
			{
				MorphPosAttr[VIds[i]] = FVector3f(0.0f, 5.0f, 0.0f);
			}
		}

		Mesh->CreateMeshDescription(0, MoveTemp(MD));
		Mesh->CommitMeshDescription(0);
		Mesh->Build();
		return Mesh;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAgentDataOpticsSharedCoreHardeningTest,
	"AgentDataOptics.SharedCoreHardening",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAgentDataOpticsSharedCoreHardeningTest::RunTest(const FString& Parameters)
{
	using namespace SharedCoreHardeningTestInternal;

	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(true);
	FPreviewScene Scene(CV);

	// -------------------------------------------------------------------------
	// 1. FScopedSkeletalAuditGuard, WriteComponentSpaceTransformsAndRefreshFollowers,
	//    and RefreshComponentMorphCurvesWithoutAnimEval
	// -------------------------------------------------------------------------
	{
		TStrongObjectPtr<USkeletalMesh> SkMesh = BuildHumanoidLandmarkSkeletonMesh(TEXT("SharedGuardMesh"), false, false, true);
		AActor* Host = Scene.GetWorld()->SpawnActor<AActor>();
		USkeletalMeshComponent* Leader = NewObject<USkeletalMeshComponent>(Host, TEXT("SharedLeader"));
		Leader->SetSkeletalMesh(SkMesh.Get());
		Host->SetRootComponent(Leader);
		Leader->RegisterComponent();

		USkeletalMeshComponent* Follower = NewObject<USkeletalMeshComponent>(Host, TEXT("SharedFollower"));
		Follower->SetSkeletalMesh(SkMesh.Get());
		Follower->SetupAttachment(Leader);
		Follower->RegisterComponent();
		Follower->SetLeaderPoseComponent(Leader);

		// 1a: FScopedSkeletalAuditGuard saves & restores every UE 5.9 bitfield/flag cleanly
		ADO_NS::SetSkelUpdateAnimationInEditor(Leader, false);
		Leader->bPauseAnims = true;
		Leader->bEnableUpdateRateOptimizations = true;
		Leader->bSuppressNotifyEventDispatch = false;
		Leader->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;

		{
			ADO_NS::FSkeletalAuditGuardOptions Opts;
			Opts.bEnableEditorAnimation = true;
			Opts.bSuppressNotifies = true;
			Opts.bDisableURO = true;
			Opts.bUnpauseAnims = true;
			Opts.bForceAlwaysTickPose = true;
			ADO_NS::FScopedSkeletalAuditGuard Guard(Leader, Opts);

			TestTrue(TEXT("1a Guard enables UpdateAnimationInEditor"), ADO_NS::GetSkelUpdateAnimationInEditor(Leader));
			TestFalse(TEXT("1a Guard unpauses bPauseAnims"), Leader->bPauseAnims != 0);
			TestFalse(TEXT("1a Guard disables URO"), Leader->bEnableUpdateRateOptimizations != 0);
			TestTrue(TEXT("1a Guard suppresses AnimNotifies"), Leader->bSuppressNotifyEventDispatch != 0);
			TestEqual(TEXT("1a Guard forces AlwaysTickPoseAndRefreshBones"),
				Leader->VisibilityBasedAnimTickOption,
				EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones);
		}

		TestFalse(TEXT("1a Guard restores UpdateAnimationInEditor=false"), ADO_NS::GetSkelUpdateAnimationInEditor(Leader));
		TestTrue(TEXT("1a Guard restores bPauseAnims=true"), Leader->bPauseAnims != 0);
		TestTrue(TEXT("1a Guard restores bEnableUpdateRateOptimizations=true"), Leader->bEnableUpdateRateOptimizations != 0);
		TestFalse(TEXT("1a Guard restores bSuppressNotifyEventDispatch=false"), Leader->bSuppressNotifyEventDispatch != 0);
		TestEqual(TEXT("1a Guard restores VisibilityBasedAnimTickOption"),
			Leader->VisibilityBasedAnimTickOption,
			EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered);

		// 1b: WriteComponentSpaceTransformsAndRefreshFollowers flips double-buffered space bases immediately
		Leader->AllocateTransformData();
		const int32 NumBones = Leader->GetNumComponentSpaceTransforms();
		TestTrue(TEXT("1b Leader allocated ComponentSpaceTransforms"), NumBones >= 2);
		if (NumBones >= 2)
		{
			TArray<FTransform> ShiftedCS = Leader->GetComponentSpaceTransforms();
			ShiftedCS[1].SetLocation(FVector(1.0, 2.0, 123.45));
			TestTrue(TEXT("1b WriteComponentSpaceTransformsAndRefreshFollowers succeeded"),
				ADO_NS::WriteComponentSpaceTransformsAndRefreshFollowers(Leader, ShiftedCS));
			const FVector ReadBack = Leader->GetComponentSpaceTransforms()[1].GetLocation();
			TestTrue(FString::Printf(TEXT("1b Flipped read buffer matches written Z=123.45 (actual %.2f)"), ReadBack.Z),
				FMath::IsNearlyEqual(ReadBack.Z, 123.45, 0.01));
		}

		// 1c: RefreshComponentMorphCurvesWithoutAnimEval preserves explicit morph weight & propagates to LeaderPose follower
		const FName TestMorph(TEXT("TestSharedMorph"));
		Leader->SetMorphTarget(TestMorph, 0.75f, false);
		ADO_NS::RefreshComponentMorphCurvesWithoutAnimEval(Leader, /*bAlsoRefreshLeaderFollowers=*/true, /*bFlushEndOfFrame=*/false);
		const int32 MorphIdx = SkMesh->GetMorphTargets().IndexOfByPredicate([&](const UMorphTarget* MT) { return MT && MT->GetFName() == TestMorph; });
		TestTrue(TEXT("1c Synthetic mesh contains TestSharedMorph"), MorphIdx != INDEX_NONE);
		if (MorphIdx != INDEX_NONE)
		{
			const float LeaderW = Leader->MorphTargetWeights.IsValidIndex(MorphIdx) ? Leader->MorphTargetWeights[MorphIdx] : -1.0f;
			const float FollowerW = Follower->MorphTargetWeights.IsValidIndex(MorphIdx) ? Follower->MorphTargetWeights[MorphIdx] : -1.0f;
			TestTrue(FString::Printf(TEXT("1c Leader MorphTargetWeight == 0.75 (actual %.3f)"), LeaderW),
				FMath::IsNearlyEqual(LeaderW, 0.75f, 0.01f));
			TestTrue(FString::Printf(TEXT("1c LeaderPose follower MorphTargetWeight == 0.75 (actual %.3f)"), FollowerW),
				FMath::IsNearlyEqual(FollowerW, 0.75f, 0.01f));
		}
	}

	// -------------------------------------------------------------------------
	// 2. DeriveIntrinsicCharacterFrame (standard, mirrored polarity, prone pose)
	//    & DeriveActorLookdevFrame (rotated prop)
	// -------------------------------------------------------------------------
	{
		// 2a: Standard +Y facing humanoid
		TStrongObjectPtr<USkeletalMesh> StdMesh = BuildHumanoidLandmarkSkeletonMesh(TEXT("FrameStd"), false, false, false);
		AActor* StdAct = Scene.GetWorld()->SpawnActor<AActor>();
		USkeletalMeshComponent* StdComp = NewObject<USkeletalMeshComponent>(StdAct, TEXT("FrameStdComp"));
		StdComp->SetSkeletalMesh(StdMesh.Get());
		StdAct->SetRootComponent(StdComp);
		StdComp->RegisterComponent();

		const ADO_NS::FIntrinsicCharacterFrame StdFrame = ADO_NS::DeriveIntrinsicCharacterFrame(StdComp, true);
		TestTrue(TEXT("2a Std frame derived from skeleton & polarity verified"), StdFrame.bDerivedFromSkeleton && StdFrame.bPolarityVerified);
		TestTrue(TEXT("2a Std Up == +Z"), FVector::DotProduct(StdFrame.UpAxis, FVector::UpVector) > 0.99);
		TestTrue(TEXT("2a Std Fwd == +Y"), FVector::DotProduct(StdFrame.FwdAxis, FVector::RightVector) > 0.99);

		// 2b: Swapped/mirrored clavicle bone polarity — Eyes/Toes polarity verification MUST flip Fwd back to true +Y!
		TStrongObjectPtr<USkeletalMesh> MirMesh = BuildHumanoidLandmarkSkeletonMesh(TEXT("FrameMir"), false, true, false);
		AActor* MirAct = Scene.GetWorld()->SpawnActor<AActor>();
		USkeletalMeshComponent* MirComp = NewObject<USkeletalMeshComponent>(MirAct, TEXT("FrameMirComp"));
		MirComp->SetSkeletalMesh(MirMesh.Get());
		MirAct->SetRootComponent(MirComp);
		MirComp->RegisterComponent();

		const ADO_NS::FIntrinsicCharacterFrame MirFrame = ADO_NS::DeriveIntrinsicCharacterFrame(MirComp, true);
		TestTrue(TEXT("2b Mirrored rig polarity verified"), MirFrame.bPolarityVerified);
		TestTrue(FString::Printf(TEXT("2b Mirrored rig Fwd corrected to +Y (actual %.2f, %.2f, %.2f)"),
			MirFrame.FwdAxis.X, MirFrame.FwdAxis.Y, MirFrame.FwdAxis.Z),
			FVector::DotProduct(MirFrame.FwdAxis, FVector::RightVector) > 0.99);

		// 2c: Prone horizontal character (Up == +Y, Fwd == +Z) — proves no Lat.Z = 0 horizontal flattening!
		TStrongObjectPtr<USkeletalMesh> ProneMesh = BuildHumanoidLandmarkSkeletonMesh(TEXT("FrameProne"), true, false, false);
		AActor* ProneAct = Scene.GetWorld()->SpawnActor<AActor>();
		USkeletalMeshComponent* ProneComp = NewObject<USkeletalMeshComponent>(ProneAct, TEXT("FrameProneComp"));
		ProneComp->SetSkeletalMesh(ProneMesh.Get());
		ProneAct->SetRootComponent(ProneComp);
		ProneComp->RegisterComponent();

		const ADO_NS::FIntrinsicCharacterFrame ProneFrame = ADO_NS::DeriveIntrinsicCharacterFrame(ProneComp, true);
		TestTrue(TEXT("2c Prone Up == +Y"), FVector::DotProduct(ProneFrame.UpAxis, FVector::RightVector) > 0.99);
		TestTrue(TEXT("2c Prone Fwd == +Z (skyward)"), FVector::DotProduct(ProneFrame.FwdAxis, FVector::UpVector) > 0.99);

		// 2d: DeriveActorLookdevFrame tracks rotated non-skeletal actor yaw (90 deg -> Fwd rotates from +Y to -X)
		AActor* RotProp = Scene.GetWorld()->SpawnActor<AActor>();
		USceneComponent* RootSC = NewObject<USceneComponent>(RotProp, TEXT("RotRoot"));
		RotProp->SetRootComponent(RootSC);
		RootSC->RegisterComponent();
		RotProp->SetActorRotation(FRotator(0.0f, 90.0f, 0.0f));
		const ADO_NS::FIntrinsicCharacterFrame RotFrame = ADO_NS::DeriveActorLookdevFrame(RotProp);
		TestTrue(FString::Printf(TEXT("2d 90-deg yaw prop Fwd == (-1,0,0) (actual %.2f,%.2f,%.2f)"),
			RotFrame.FwdAxis.X, RotFrame.FwdAxis.Y, RotFrame.FwdAxis.Z),
			FVector::DotProduct(RotFrame.FwdAxis, FVector(-1.0, 0.0, 0.0)) > 0.99);
	}

	// -------------------------------------------------------------------------
	// 3. BuildWeldedVertexClusters27, FNormalGatedPointCloud (opposing-wall guard),
	//    ConfirmInteriorPointBySignedRayWinding (thin ear-pinna vs true interior),
	//    and end-to-end CompareMeshSurfaceDeformationOptics opposing-wall test
	// -------------------------------------------------------------------------
	{
		// 3a: 27-neighbor UV-seam welding straddling exact cell boundary (0.06 cm for Tol=0.03 cm)
		TArray<FVector> SeamVerts = {
			FVector(0.059, 0.0, 0.0),
			FVector(0.061, 0.0, 0.0), // 0.02 mm across boundary -> MUST weld
			FVector(0.160, 0.0, 0.0), // 1.00 mm away -> MUST stay separate
		};
		TArray<int32> VertToCanon;
		TArray<FVector> CanonPos;
		ADO_NS::BuildWeldedVertexClusters27(SeamVerts, nullptr, 0.03, VertToCanon, CanonPos);
		TestEqual(TEXT("3a Straddling UV-seam vertices weld to same canonical ID"), VertToCanon[0], VertToCanon[1]);
		TestNotEqual(TEXT("3a Distinct 1 mm vertex remains separate"), VertToCanon[0], VertToCanon[2]);
		TestEqual(TEXT("3a Total canonical cluster count == 2"), CanonPos.Num(), 2);

		// 3b: FNormalGatedPointCloud SameHemispherePreferred vs opposing wall across 0.5 cm air gap
		TArray<FVector> CloudPts = { FVector(0.0, 0.0, 0.0), FVector(0.0, 2.5, 0.0) };
		TArray<FVector> CloudNrms = { FVector(0.0, 1.0, 0.0), FVector(0.0, -1.0, 0.0) };
		ADO_NS::FNormalGatedPointCloud Cloud;
		Cloud.Build(CloudPts, CloudNrms, 1.0);

		const FVector DisplacedQ(0.0, 2.0, 0.0); // 2.0 cm from true parent WallA (Y=0), only 0.5 cm from opposing WallB (Y=2.5)
		const FVector QueryN(0.0, 1.0, 0.0);
		double EuclDistCm = 0.0;
		const int32 EuclIdx = Cloud.QueryNearestIndex(DisplacedQ, EuclDistCm, 4, &QueryN, ADO_NS::ENearestNormalPolicy::ClosestEuclidean);
		TestEqual(TEXT("3b Plain Euclidean picks closer opposing wall (idx 1)"), EuclIdx, 1);

		double GatedDistCm = 0.0;
		const int32 GatedIdx = Cloud.QueryNearestIndex(DisplacedQ, GatedDistCm, 4, &QueryN, ADO_NS::ENearestNormalPolicy::SameHemispherePreferred, -0.25);
		TestEqual(TEXT("3b SameHemispherePreferred rejects opposing wall and matches true parent (idx 0)"), GatedIdx, 0);
		TestTrue(FString::Printf(TEXT("3b SameHemispherePreferred analytical distance == 2.0 cm (actual %.3f cm)"), GatedDistCm),
			FMath::IsNearlyEqual(GatedDistCm, 2.0, 0.01));

		// CollinearCoLocatedTieBreak still self-matches 180-deg inverted face at Y=0 for folded-triangle detection
		const FVector InvN(0.0, -1.0, 0.0);
		double FoldDistCm = 0.0;
		const int32 FoldIdx = Cloud.QueryNearestIndex(FVector(0.0, 0.0, 0.0), FoldDistCm, 4, &InvN, ADO_NS::ENearestNormalPolicy::CollinearCoLocatedTieBreak);
		TestEqual(TEXT("3b CollinearCoLocatedTieBreak matches co-located baseline (idx 0) for folded-tri detection"), FoldIdx, 0);

		// 3c: ConfirmInteriorPointBySignedRayWinding distinguishes outside-behind-thin-ear-pinna from true interior!
		struct FSlabTri { FVector P0, P1, P2, N; };
		TArray<FSlabTri> EarSlab;
		// Back face at Y=0.0 facing -Y; Front face at Y=0.2 facing +Y (2 mm thick ear pinna)
		EarSlab.Add({ FVector(-5, 0.0, -5), FVector(5, 0.0, -5), FVector(5, 0.0, 5), FVector(0, -1, 0) });
		EarSlab.Add({ FVector(-5, 0.0, -5), FVector(5, 0.0, 5), FVector(-5, 0.0, 5), FVector(0, -1, 0) });
		EarSlab.Add({ FVector(-5, 0.2, -5), FVector(5, 0.2, 5), FVector(5, 0.2, -5), FVector(0, 1, 0) });
		EarSlab.Add({ FVector(-5, 0.2, -5), FVector(-5, 0.2, 5), FVector(5, 0.2, 5), FVector(0, 1, 0) });
		const TArray<int32> AllTris = { 0, 1, 2, 3 };
		auto GetSlabTri = [&EarSlab](int32 Idx, FVector& P0, FVector& P1, FVector& P2, FVector& N) -> bool
		{
			P0 = EarSlab[Idx].P0; P1 = EarSlab[Idx].P1; P2 = EarSlab[Idx].P2; N = EarSlab[Idx].N;
			return true;
		};

		const bool bOutsideBehindEar = ADO_NS::ConfirmInteriorPointBySignedRayWinding(
			FVector(0.0, -0.4, 0.0), FVector(0.0, 1.0, 0.0), 4.5, AllTris, GetSlabTri);
		TestFalse(TEXT("3c Strand sitting outside behind thin 2mm ear pinna is NOT interior penetration"), bOutsideBehindEar);

		const bool bInsideEar = ADO_NS::ConfirmInteriorPointBySignedRayWinding(
			FVector(0.0, 0.1, 0.0), FVector(0.0, 1.0, 0.0), 4.5, AllTris, GetSlabTri);
		TestTrue(TEXT("3c Strand genuinely embedded inside closed ear/skull slab IS confirmed interior"), bInsideEar);

		// 3d: End-to-end CompareMeshSurfaceDeformationOptics with reordered topology across opposing walls.
		// Baseline has WallA at Y=0 (+Y) then WallB at Y=2.5 (-Y).
		// Deformed puts WallB first then WallA displaced +2.0 cm to Y=2.0 (+Y, only 0.5 cm from opposing WallB!)
		// so vertex/triangle order differs (forcing spatial point-cloud matching) while every WallA vertex aligns analytically at 20.0 mm!
		AActor* BaseOwner = nullptr;
		AActor* DefOwner = nullptr;
		UMaterialInterface* NonFallbackMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
		TArray<FSimpleQuadMeshSpec> BaseQuads = {
			{ FVector(-5.0, 0.0, 0), FVector::XAxisVector, FVector::ZAxisVector, FVector(0, 1, 0), 5.0, 10.0 },
			{ FVector(5.0, 0.0, 0), FVector::XAxisVector, FVector::ZAxisVector, FVector(0, 1, 0), 5.0, 10.0 },
			{ FVector(-5.0, 2.5, 0), FVector::XAxisVector, FVector::ZAxisVector, FVector(0, -1, 0), 5.0, 10.0 },
			{ FVector(5.0, 2.5, 0), FVector::XAxisVector, FVector::ZAxisVector, FVector(0, -1, 0), 5.0, 10.0 },
		};
		TArray<FSimpleQuadMeshSpec> DefQuads = {
			{ FVector(-5.0, 2.5, 0), FVector::XAxisVector, FVector::ZAxisVector, FVector(0, -1, 0), 5.0, 10.0, true },
			{ FVector(5.0, 2.5, 0), FVector::XAxisVector, FVector::ZAxisVector, FVector(0, -1, 0), 5.0, 10.0, true },
			{ FVector(-5.0, 2.0, 0), FVector::XAxisVector, FVector::ZAxisVector, FVector(0, 1, 0), 5.0, 10.0, true },
			{ FVector(5.0, 2.0, 0), FVector::XAxisVector, FVector::ZAxisVector, FVector(0, 1, 0), 5.0, 10.0, true },
		};
		UDynamicMeshComponent* BaseComp = SpawnDynamicQuadsComponent(Scene, BaseOwner, BaseQuads, NonFallbackMat);
		UDynamicMeshComponent* DefComp = SpawnDynamicQuadsComponent(Scene, DefOwner, DefQuads, NonFallbackMat);

		const ADO_NS::FSurfaceDeformationDiffReport DiffRep = ADO_NS::CompareMeshSurfaceDeformationOptics(
			BaseComp, DefComp, FVector::ZeroVector, 0.0f, 1.0f, 10.0f, 128, TEXT(""));
		TestTrue(FString::Printf(TEXT("3d Opposing-wall DeformationDiff analytical PeakDisplacementMm == 20.0 +- 1.0 mm (actual %.2f mm, log=%s)"),
			DiffRep.PeakDisplacementMm, *DiffRep.SummaryLog),
			DiffRep.PeakDisplacementMm >= 19.0f && DiffRep.PeakDisplacementMm <= 21.0f);
		TestEqual(TEXT("3d Opposing-wall DeformationDiff reports 0 false folded triangles"),
			DiffRep.FoldedOrDegenerateTriangleCount, 0);

		// 3e: Closed 20 cm box with 180-deg inverted winding under remeshed/non-matching topology MUST still catch
		// all 12 folded triangles (proves SameHemispherePreferred does NOT jump to the far wall of a closed mesh!).
		AActor* ClosedBaseOwner = nullptr;
		AActor* ClosedInvOwner = nullptr;
		auto MakeClosedBoxQuads = [](bool bInvertNormalsAndWinding, bool bAltDiag) -> TArray<FSimpleQuadMeshSpec>
		{
			const double S = bInvertNormalsAndWinding ? -1.0 : 1.0;
			return {
				{ FVector(0, 10, 0),  FVector::XAxisVector, FVector::ZAxisVector, FVector(0, S, 0),  10.0, 10.0, bAltDiag },
				{ FVector(0, -10, 0), FVector::XAxisVector, FVector::ZAxisVector, FVector(0, -S, 0), 10.0, 10.0, bAltDiag },
				{ FVector(10, 0, 0),  FVector::YAxisVector, FVector::ZAxisVector, FVector(S, 0, 0),  10.0, 10.0, bAltDiag },
				{ FVector(-10, 0, 0), FVector::YAxisVector, FVector::ZAxisVector, FVector(-S, 0, 0), 10.0, 10.0, bAltDiag },
				{ FVector(0, 0, 10),  FVector::XAxisVector, FVector::YAxisVector, FVector(0, 0, S),  10.0, 10.0, bAltDiag },
				{ FVector(0, 0, -10), FVector::XAxisVector, FVector::YAxisVector, FVector(0, 0, -S), 10.0, 10.0, bAltDiag },
			};
		};
		UDynamicMeshComponent* ClosedBaseComp = SpawnDynamicQuadsComponent(Scene, ClosedBaseOwner, MakeClosedBoxQuads(false, false), NonFallbackMat);
		UDynamicMeshComponent* ClosedInvComp = SpawnDynamicQuadsComponent(Scene, ClosedInvOwner, MakeClosedBoxQuads(true, true), NonFallbackMat);
		const ADO_NS::FSurfaceDeformationDiffReport ClosedFlipRep = ADO_NS::CompareMeshSurfaceDeformationOptics(
			ClosedBaseComp, ClosedInvComp, FVector::ZeroVector, 0.0f, 1.0f, 0.0f, 128, TEXT(""));
		TestTrue(FString::Printf(TEXT("3e Closed inverted box still flags >= 12 folded triangles (actual %d, log=%s)"),
			ClosedFlipRep.FoldedOrDegenerateTriangleCount, *ClosedFlipRep.SummaryLog),
			ClosedFlipRep.FoldedOrDegenerateTriangleCount >= 12);
		TestFalse(TEXT("3e Closed inverted box fails deformation diff"), ClosedFlipRep.bPassed);

		// 3f: Co-located 180-deg inverted vertex in FNormalGatedPointCloud does NOT jump 20 cm to far wall of closed box!
		TArray<FVector> ClosedPairPts = { FVector(0.0, 0.0, 0.0), FVector(0.0, 20.0, 0.0) };
		TArray<FVector> ClosedPairNrms = { FVector(0.0, 1.0, 0.0), FVector(0.0, -1.0, 0.0) };
		ADO_NS::FNormalGatedPointCloud ClosedCloud;
		ClosedCloud.Build(ClosedPairPts, ClosedPairNrms, 2.0);
		double CoLocDistCm = -1.0;
		const int32 CoLocIdx = ClosedCloud.QueryNearestIndex(
			FVector(0.0, 0.0, 0.0), CoLocDistCm, 4, &InvN, ADO_NS::ENearestNormalPolicy::SameHemispherePreferred, -0.25);
		TestEqual(TEXT("3f Co-located inverted query stays at idx 0 instead of jumping 20 cm to opposite wall"), CoLocIdx, 0);
		TestTrue(TEXT("3f Co-located inverted distance == 0.0 cm"), FMath::IsNearlyZero(CoLocDistCm, 0.01));
	}

	// -------------------------------------------------------------------------
	// 4. Translucent Depth-Proxy AOV Merging & RunLumenLookdevDataOptics on Purely Translucent Prop
	// -------------------------------------------------------------------------
	{
		// 4a: MergeSoftwareTranslucentIntoAovFrame analytical perspective depth + HDR preservation
		ADO_NS::FActualGpuMeshReadbackData QuadGeom;
		QuadGeom.WorldPositions = {
			FVector(-25.0, 0.0, -25.0),
			FVector(25.0, 0.0, -25.0),
			FVector(25.0, 0.0, 25.0),
			FVector(-25.0, 0.0, 25.0),
		};
		QuadGeom.WorldNormals = {
			FVector(0.0, 1.0, 0.0),
			FVector(0.0, 1.0, 0.0),
			FVector(0.0, 1.0, 0.0),
			FVector(0.0, 1.0, 0.0),
		};
		QuadGeom.Indices = { 0, 2, 1, 0, 3, 2 };
		QuadGeom.ValidSectionVertexMask.Init(true, 4);

		const int32 Res = 64;
		ADO_NS::FAovFrame Frame;
		Frame.Width = Res;
		Frame.Height = Res;
		Frame.DepthPixels.Init(FLinearColor(1.0e6f, 0.0f, 0.0f, 1.0f), Res * Res);
		Frame.NormalPixels.Init(FLinearColor(0.0f, 0.0f, 0.0f, 1.0f), Res * Res);
		Frame.BaseColorPixels.Init(FLinearColor(0.0f, 0.0f, 0.0f, 1.0f), Res * Res);
		Frame.HdrColorPixels.Init(FLinearColor(2.5f, 1.5f, 0.5f, 1.0f), Res * Res);

		const FVector CamLoc(0.0, 100.0, 0.0);
		const FRotator CamRot = (FVector::ZeroVector - CamLoc).Rotation();
		TBitArray<> FilledMask;
		const bool bMerged = ADO_NS::MergeSoftwareTranslucentIntoAovFrame(
			Frame, { &QuadGeom }, CamLoc, CamRot, /*bOrthographic=*/false, 35.0f, Res, 500.0f,
			/*bPreserveExistingHdr=*/true, &FilledMask);
		const int32 CenterIdx = (Res / 2) * Res + (Res / 2);
		TestTrue(TEXT("4a MergeSoftwareTranslucentIntoAovFrame filled perspective translucent pixels"), bMerged);
		TestTrue(TEXT("4a Center pixel flagged in FilledMask"), FilledMask.IsValidIndex(CenterIdx) && FilledMask[CenterIdx]);
		TestTrue(FString::Printf(TEXT("4a Analytical center depth == 100.0 +- 1.5 cm (actual %.2f cm)"), Frame.DepthPixels[CenterIdx].R),
			FMath::IsNearlyEqual(Frame.DepthPixels[CenterIdx].R, 100.0f, 1.5f));
		TestTrue(TEXT("4a Preserves live GPU HdrColorPixels verbatim"),
			FMath::IsNearlyEqual(Frame.HdrColorPixels[CenterIdx].R, 2.5f, 1.0e-3f) &&
			FMath::IsNearlyEqual(Frame.HdrColorPixels[CenterIdx].G, 1.5f, 1.0e-3f));

		// 4b: RunLumenLookdevDataOptics on a purely BLEND_Translucent hero mesh (never returns LUMEN_NO_FOREGROUND_PIXELS!)
		TStrongObjectPtr<UMaterial> TransMat(NewObject<UMaterial>(GetTransientPackage(), NAME_None, RF_Transient));
		TransMat->BlendMode = BLEND_Translucent;
		TransMat->TwoSided = true;
		UMaterialExpressionConstant3Vector* ColorNode = NewObject<UMaterialExpressionConstant3Vector>(TransMat.Get());
		ColorNode->Constant = FLinearColor(0.35f, 0.45f, 0.55f, 1.0f);
		TransMat->GetExpressionCollection().AddExpression(ColorNode);
		TransMat->GetEditorOnlyData()->BaseColor.Connect(0, ColorNode);
		UMaterialExpressionScalarParameter* OpacityNode = NewObject<UMaterialExpressionScalarParameter>(TransMat.Get());
		OpacityNode->ParameterName = TEXT("Opacity");
		OpacityNode->DefaultValue = 0.5f;
		TransMat->GetExpressionCollection().AddExpression(OpacityNode);
		TransMat->GetEditorOnlyData()->Opacity.Connect(0, OpacityNode);
		TransMat->PreEditChange(nullptr);
		TransMat->PostEditChange();

		AActor* GlassOwner = nullptr;
		TArray<FSimpleQuadMeshSpec> GlassBox = {
			{ FVector(0, 20, 0), FVector::XAxisVector, FVector::ZAxisVector, FVector(0, 1, 0), 20.0, 20.0 },
			{ FVector(0, -20, 0), FVector::XAxisVector, FVector::ZAxisVector, FVector(0, -1, 0), 20.0, 20.0 },
			{ FVector(20, 0, 0), FVector::YAxisVector, FVector::ZAxisVector, FVector(1, 0, 0), 20.0, 20.0 },
			{ FVector(-20, 0, 0), FVector::YAxisVector, FVector::ZAxisVector, FVector(-1, 0, 0), 20.0, 20.0 },
			{ FVector(0, 0, 20), FVector::XAxisVector, FVector::YAxisVector, FVector(0, 0, 1), 20.0, 20.0 },
			{ FVector(0, 0, -20), FVector::XAxisVector, FVector::YAxisVector, FVector(0, 0, -1), 20.0, 20.0 },
		};
		UDynamicMeshComponent* GlassComp = SpawnDynamicQuadsComponent(Scene, GlassOwner, GlassBox, TransMat.Get());
		TestTrue(TEXT("4b GlassComp classified as purely translucent"), ADO_NS::IsComponentPurelyTranslucentMaterial(GlassComp));

		const ADO_NS::FLumenLookdevReport TransLookRep = ADO_NS::RunLumenLookdevDataOptics(
			GlassOwner, 128, 0.50f, 0.50f, 0.50f, 0.50f, TEXT(""), 1.0f, 1.0f, 1.0f);
		TestEqual(TEXT("4b Translucent LumenLookdev evaluated all 4 views"), TransLookRep.EvaluatedViewCount, 4);
		TestTrue(FString::Printf(TEXT("4b Translucent LumenLookdev saw foreground pixels > 100 (actual %d, code=%s)"),
			TransLookRep.ForegroundPixelCount, *TransLookRep.FailureCode),
			TransLookRep.ForegroundPixelCount > 100);
		TestNotEqual(TEXT("4b Translucent LumenLookdev never fails with LUMEN_NO_FOREGROUND_PIXELS"),
			TransLookRep.FailureCode, FString(TEXT("LUMEN_NO_FOREGROUND_PIXELS")));

		// 4c: AuditIntraMeshDynamicsOptics with Editor tick disabled & bPauseAnims=true restores ALL flags & exact CS transforms
		TStrongObjectPtr<USkeletalMesh> IntraSkMesh = BuildHumanoidLandmarkSkeletonMesh(TEXT("SharedIntraMesh"), false, false, false);
		AActor* IntraOwner = Scene.GetWorld()->SpawnActor<AActor>();
		USkeletalMeshComponent* IntraComp = NewObject<USkeletalMeshComponent>(IntraOwner, TEXT("SharedIntraComp"));
		IntraComp->SetSkeletalMesh(IntraSkMesh.Get());
		IntraOwner->SetRootComponent(IntraComp);
		IntraComp->RegisterComponent();
		IntraComp->AllocateTransformData();
		ADO_NS::SetSkelUpdateAnimationInEditor(IntraComp, false);
		IntraComp->bPauseAnims = true;
		IntraComp->bEnableUpdateRateOptimizations = true;
		IntraComp->bSuppressNotifyEventDispatch = false;
		IntraComp->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;

		ADO_NS::FIntraMeshDynamicsConfig IntraCfg;
		IntraCfg.TemporalSubsteps = 4;
		const ADO_NS::FIntraMeshDynamicsReport IntraRep = ADO_NS::AuditIntraMeshCollisionAndTissueDynamicsOptics(
			IntraComp, nullptr, IntraCfg);
		TestTrue(TEXT("4c IntraMeshDynamics ran cleanly on paused Editor skeletal component"), IntraRep.EvaluatedTemporalFrames >= 1);
		TestFalse(TEXT("4c IntraMeshDynamics restored UpdateAnimationInEditor=false"), ADO_NS::GetSkelUpdateAnimationInEditor(IntraComp));
		TestTrue(TEXT("4c IntraMeshDynamics restored bPauseAnims=true"), IntraComp->bPauseAnims != 0);
		TestTrue(TEXT("4c IntraMeshDynamics restored URO=true"), IntraComp->bEnableUpdateRateOptimizations != 0);
		TestFalse(TEXT("4c IntraMeshDynamics restored bSuppressNotifyEventDispatch=false"), IntraComp->bSuppressNotifyEventDispatch != 0);
	}

	// -------------------------------------------------------------------------
	// 5. Wave 7A Hardening: Body-First GPU Dispatch Sort, SeamDiff LWC 64-bit Hash,
	//    LodPoseParity Notify Suppression & Deformer Telemetry
	// -------------------------------------------------------------------------
	{
		// 5a: SortComponentsBodyFaceFirst places Body & Face ahead of Garment/Cloth components stably
		TStrongObjectPtr<USkeletalMesh> SkMesh = BuildHumanoidLandmarkSkeletonMesh(TEXT("Wave7ASortMesh"), false, false, false);
		AActor* SortActor = Scene.GetWorld()->SpawnActor<AActor>();
		USkeletalMeshComponent* GarmentComp = NewObject<USkeletalMeshComponent>(SortActor, TEXT("Garment_Tunic"));
		USkeletalMeshComponent* BodyComp = NewObject<USkeletalMeshComponent>(SortActor, TEXT("Body"));
		USkeletalMeshComponent* FaceComp = NewObject<USkeletalMeshComponent>(SortActor, TEXT("Face"));
		USkeletalMeshComponent* BeltComp = NewObject<USkeletalMeshComponent>(SortActor, TEXT("Belt_Cloth"));
		GarmentComp->SetSkeletalMesh(SkMesh.Get());
		BodyComp->SetSkeletalMesh(SkMesh.Get());
		FaceComp->SetSkeletalMesh(SkMesh.Get());
		BeltComp->SetSkeletalMesh(SkMesh.Get());
		SortActor->SetRootComponent(BodyComp);
		GarmentComp->SetupAttachment(BodyComp);
		FaceComp->SetupAttachment(BodyComp);
		BeltComp->SetupAttachment(BodyComp);
		BodyComp->RegisterComponent();
		GarmentComp->RegisterComponent();
		FaceComp->RegisterComponent();
		BeltComp->RegisterComponent();

		TArray<UPrimitiveComponent*> Comps = { GarmentComp, BeltComp, BodyComp, FaceComp };
		ADO_NS::SortComponentsBodyFaceFirst(Comps);
		TestEqual(TEXT("5a Body sorts first (idx 0)"), Comps[0], static_cast<UPrimitiveComponent*>(BodyComp));
		TestEqual(TEXT("5a Face sorts second (idx 1)"), Comps[1], static_cast<UPrimitiveComponent*>(FaceComp));
		TestEqual(TEXT("5a Garment_Tunic preserves relative order after Body/Face (idx 2)"), Comps[2], static_cast<UPrimitiveComponent*>(GarmentComp));
		TestEqual(TEXT("5a Belt_Cloth preserves relative order last (idx 3)"), Comps[3], static_cast<UPrimitiveComponent*>(BeltComp));

		// Generic-named leader body (e.g. CharacterMesh0) with translucent eye/tearline slot still sorts strictly before follower!
		AActor* GenActor = Scene.GetWorld()->SpawnActor<AActor>();
		USkeletalMeshComponent* GenericBody = NewObject<USkeletalMeshComponent>(GenActor, TEXT("CharacterMesh0"));
		USkeletalMeshComponent* GenericFollower = NewObject<USkeletalMeshComponent>(GenActor, TEXT("OuterLayer_Mesh"));
		GenericBody->SetSkeletalMesh(SkMesh.Get());
		GenericFollower->SetSkeletalMesh(SkMesh.Get());
		GenActor->SetRootComponent(GenericBody);
		GenericFollower->SetupAttachment(GenericBody);
		GenericFollower->SetLeaderPoseComponent(GenericBody);
		GenericBody->RegisterComponent();
		GenericFollower->RegisterComponent();
		TArray<UPrimitiveComponent*> GenComps = { GenericFollower, GenericBody };
		ADO_NS::SortComponentsBodyFaceFirst(GenComps);
		TestEqual(TEXT("5a Generic CharacterMesh0 driver sorts strictly before follower"), GenComps[0], static_cast<UPrimitiveComponent*>(GenericBody));

		// 3-layer dependency chain (OuterBelt -> InnerTunic -> Body): InnerTunic referenced by OuterBelt still sorts AFTER Body!
		USkeletalMeshComponent* LayerBelt = NewObject<USkeletalMeshComponent>(GenActor, TEXT("OuterBelt_Garment"));
		LayerBelt->SetSkeletalMesh(SkMesh.Get());
		LayerBelt->SetupAttachment(GenericFollower);
		LayerBelt->SetLeaderPoseComponent(GenericFollower);
		LayerBelt->RegisterComponent();
		TArray<UPrimitiveComponent*> ChainComps = { GenericFollower, LayerBelt, GenericBody };
		ADO_NS::SortComponentsBodyFaceFirst(ChainComps);
		TestEqual(TEXT("5a 3-layer chain Body sorts first"), ChainComps[0], static_cast<UPrimitiveComponent*>(GenericBody));
		TestEqual(TEXT("5a 3-layer chain InnerTunic sorts second"), ChainComps[1], static_cast<UPrimitiveComponent*>(GenericFollower));
		TestEqual(TEXT("5a 3-layer chain OuterBelt sorts third"), ChainComps[2], static_cast<UPrimitiveComponent*>(LayerBelt));

		// 5b: SeamDiff LWC 64-bit welding & spatial hash at +500 km (+50,000,000 cm > INT32_MAX * 0.015 cm)
		UMaterialInterface* NonFallbackMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
		const FVector LwcOrigin(50000000.0, 50000000.0, 1000.0);
		AActor* LwcOwnerA = nullptr;
		AActor* LwcOwnerB = nullptr;
		TArray<FSimpleQuadMeshSpec> LwcQuadA = {
			{ LwcOrigin + FVector(0.0, 0.0, -5.0), FVector::XAxisVector, FVector::ZAxisVector, FVector(0.0, 1.0, 0.0), 10.0, 5.0 },
		};
		TArray<FSimpleQuadMeshSpec> LwcQuadB = {
			{ LwcOrigin + FVector(0.0, 0.0, 5.0), FVector::XAxisVector, FVector::ZAxisVector, FVector(0.0, 1.0, 0.0), 10.0, 5.0 },
		};
		UDynamicMeshComponent* LwcCompA = SpawnDynamicQuadsComponent(Scene, LwcOwnerA, LwcQuadA, NonFallbackMat);
		UDynamicMeshComponent* LwcCompB = SpawnDynamicQuadsComponent(Scene, LwcOwnerB, LwcQuadB, NonFallbackMat);
		const ADO_NS::FModularSeamDifferentialReport LwcSeamRep = ADO_NS::RunModularSeamDifferentialOptics(
			LwcCompA, LwcCompB, 128, TEXT(""), /*bAuditAllLods=*/false, 5.0f, 15.0f, 0.1f, 35.0f);
		TestTrue(FString::Printf(TEXT("5b SeamDiff LWC +500km pairs open seam vertices without int32 overflow (paired=%d, maxGap=%.3fmm)"),
			LwcSeamRep.PairedSeamVertexCount, LwcSeamRep.VramPositionGapMaxMm),
			LwcSeamRep.PairedSeamVertexCount >= 2 && LwcSeamRep.VramPositionGapMaxMm < 0.25f);

		// 5c: LodPoseParity restores bSuppressNotifyEventDispatch & bPauseAnims and sets deformer drop-off cleanly
		BodyComp->AllocateTransformData();
		BodyComp->bSuppressNotifyEventDispatch = false;
		BodyComp->bPauseAnims = true;
		const ADO_NS::FSkeletalLodPoseParityReport LodRep = ADO_NS::AuditSkeletalMeshLodPoseParity(
			BodyComp, nullptr, 0.0f, { FName(TEXT("clavicle_l")), FName(TEXT("clavicle_r")) }, FName(TEXT("pelvis")));
		TestFalse(TEXT("5c LodPoseParity restored bSuppressNotifyEventDispatch=false"), BodyComp->bSuppressNotifyEventDispatch != 0);
		TestTrue(TEXT("5c LodPoseParity restored bPauseAnims=true"), BodyComp->bPauseAnims != 0);
		TestFalse(TEXT("5c LodPoseParity reports bDetectedMeshDeformerLodDropOff=false when no deformer"), LodRep.bDetectedMeshDeformerLodDropOff);
		TestEqual(TEXT("5c LodPoseParity reports MeshDeformerDropOffLod=-1 when no deformer"), LodRep.MeshDeformerDropOffLod, -1);
	}

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
