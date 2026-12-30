// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Regression & analytical calibration tests for ADO_OpticsShared primitives and
// quieter-lens hardening (Editor tick/space-base restore, AnimBP-safe morph refresh,
// translucent depth-proxy AOVs, intrinsic/prone/rotated framing, normal-gated matching,
// and 1D signed-winding ear-pinna/crevice guards).

#include "AgentDataOpticsSubsystem.h"
#include "ADO/ADO_BareSkinOptics.h"
#include "ADO/ADO_BodyGloveOptics.h"
#include "ADO/ADO_ContourSymmetry.h"
#include "ADO/ADO_DeformationDiff.h"
#include "ADO/ADO_Destructible.h"
#include "ADO/ADO_GarmentFit.h"
#include "ADO/ADO_IntraMeshDynamicsOptics.h"
#include "ADO/ADO_LocomotionVat.h"
#include "ADO/ADO_LodPoseParity.h"
#include "ADO/ADO_LumenLookdev.h"
#include "ADO/ADO_MorphologyOptics.h"
#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_RhiGuards.h"
#include "ADO/ADO_SeamDiff.h"
#include "ADO/ADO_SilhouetteAndTrimOptics.h"
#include "ADO/ADO_SkinCache.h"

#include "Animation/MorphTarget.h"
#include "Animation/Skeleton.h"
#include "Components/DynamicMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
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
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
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

	// Builds a humanoid skeletal torso mesh (Z=5..150 cm, pelvis=90, spine_03=130, neck_01=150, head=160)
	// with smooth bilateral anterior bust mounds centered at Z=130 cm, plus optional +28 cm head block
	// (or standalone open skirt tube from Z=55..92 cm) for Wave 7B ROI & rim classification parity tests.
	static TStrongObjectPtr<USkeletalMesh> BuildWave7BHumanoidTorsoOrSkirtMesh(
		const FString& Name,
		bool bIncludeHeadBlock,
		bool bStandaloneSkirtOnly,
		UMaterialInterface* OptionalMat = nullptr)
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
			const int32 Root = AddBone(TEXT("root"), INDEX_NONE, FVector::ZeroVector);
			const int32 Pelvis = AddBone(TEXT("pelvis"), Root, FVector(0.0, 0.0, 90.0));
			const int32 Spine = AddBone(TEXT("spine_03"), Pelvis, FVector(0.0, 0.0, 40.0));
			const int32 Neck = AddBone(TEXT("neck_01"), Spine, FVector(0.0, 0.0, 20.0));
			const int32 Head = AddBone(TEXT("head"), Neck, FVector(0.0, 0.0, 10.0));
			AddBone(TEXT("eye_l"), Head, FVector(3.5, 8.0, 2.0));
			AddBone(TEXT("eye_r"), Head, FVector(-3.5, 8.0, 2.0));
			AddBone(TEXT("clavicle_l"), Spine, FVector(15.0, 0.0, 15.0));
			AddBone(TEXT("clavicle_r"), Spine, FVector(-15.0, 0.0, 15.0));
			const int32 FootL = AddBone(TEXT("foot_l"), Pelvis, FVector(10.0, 0.0, -85.0));
			AddBone(TEXT("ball_l"), FootL, FVector(0.0, 12.0, -3.0));
		}

		Mesh->SetSkeleton(Skel.Get());
		Skel->MergeAllBonesToBoneTree(Mesh.Get());
		Mesh->CalculateInvRefMatrices();
		UMaterialInterface* UseMat = OptionalMat ? OptionalMat : UMaterial::GetDefaultMaterial(MD_Surface);
		Mesh->GetMaterials().Add(FSkeletalMaterial(UseMat, true, false, TEXT("Slot0"), TEXT("Slot0")));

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
		Attrs.GetPolygonGroupMaterialSlotNames()[PG] = FName(TEXT("Slot0"));
		auto PosAttr = Attrs.GetVertexPositions();
		auto SkinAttr = Attrs.GetVertexSkinWeights();
		auto NormAttr = Attrs.GetVertexInstanceNormals();
		auto UVAttr = Attrs.GetVertexInstanceUVs();
		UVAttr.SetNumChannels(1);

		const int32 NumSeg = 24;
		const int32 NumRings = bStandaloneSkirtOnly ? 10 : 28;
		const double ZStart = bStandaloneSkirtOnly ? 55.0 : 5.0;
		const double ZEnd = bStandaloneSkirtOnly ? 92.0 : 150.0;

		TArray<TArray<FVertexID>> Rings;
		Rings.SetNum(NumRings);
		for (int32 r = 0; r < NumRings; ++r)
		{
			const double Frac = static_cast<double>(r) / static_cast<double>(NumRings - 1);
			const double Z = FMath::Lerp(ZStart, ZEnd, Frac);
			Rings[r].SetNum(NumSeg);
			for (int32 s = 0; s < NumSeg; ++s)
			{
				const double Ang = (2.0 * UE_DOUBLE_PI * static_cast<double>(s)) / static_cast<double>(NumSeg);
				const double CosA = FMath::Cos(Ang);
				const double SinA = FMath::Sin(Ang);

				double Rx = bStandaloneSkirtOnly ? FMath::Lerp(22.0, 15.0, Frac) : 14.5;
				double Ry = bStandaloneSkirtOnly ? FMath::Lerp(19.0, 12.0, Frac) : 10.5;
				if (!bStandaloneSkirtOnly)
				{
					// Smooth anatomical narrowing at waist (Z~108) and widening at shoulders (Z~142) & hips (Z~90)
					const double WaistDip = FMath::Exp(-FMath::Square((Z - 108.0) / 14.0));
					const double HipWiden = FMath::Exp(-FMath::Square((Z - 90.0) / 16.0));
					Rx = 14.5 - 2.2 * WaistDip + 3.0 * HipWiden;
					Ry = 10.5 - 1.2 * WaistDip + 1.5 * HipWiden;
				}

				double X = Rx * CosA;
				double Y = Ry * SinA;
				if (!bStandaloneSkirtOnly && SinA > 0.0)
				{
					// Bilateral anterior bust mounds centered at X=+-8.5 cm, Z=130 cm, projecting +7.5 cm in +Y
					const double DZ = Z - 130.0;
					const double MoundL = FMath::Exp(-(FMath::Square((X - 8.5) / 6.0) + FMath::Square(DZ / 6.5)));
					const double MoundR = FMath::Exp(-(FMath::Square((X + 8.5) / 6.0) + FMath::Square(DZ / 6.5)));
					Y += 7.5 * (MoundL + MoundR) * SinA;
				}

				const FVertexID VId = MD.CreateVertex();
				PosAttr[VId] = FVector3f(static_cast<float>(X), static_cast<float>(Y), static_cast<float>(Z));
				const int32 BoneIdx = (Z < 115.0) ? 1 : 2; // pelvis or spine_03
				UE::AnimationCore::FBoneWeight BW(BoneIdx, 1.0f);
				SkinAttr.Set(VId, UE::AnimationCore::FBoneWeights::Create({ BW }));
				Rings[r][s] = VId;
			}
		}

		auto EmitTri = [&](FVertexID A, FVertexID B, FVertexID C)
		{
			const FVector PA(PosAttr[A]);
			const FVector PB(PosAttr[B]);
			const FVector PC(PosAttr[C]);
			const FVector OutDir = FVector(PA.X + PB.X + PC.X, PA.Y + PB.Y + PC.Y, 0.0).GetSafeNormal();
			const FVector Cross = FVector::CrossProduct(PC - PA, PB - PA);
			const bool bFlip = (FVector::DotProduct(Cross, OutDir) < 0.0);
			FVertexInstanceID I0 = MD.CreateVertexInstance(A);
			FVertexInstanceID I1 = MD.CreateVertexInstance(bFlip ? C : B);
			FVertexInstanceID I2 = MD.CreateVertexInstance(bFlip ? B : C);
			const FVector3f N3(OutDir.IsNearlyZero() ? FVector(0, 1, 0) : OutDir);
			NormAttr[I0] = NormAttr[I1] = NormAttr[I2] = N3;
			UVAttr.Set(I0, 0, FVector2f(0.1f, 0.1f));
			UVAttr.Set(I1, 0, FVector2f(0.9f, 0.1f));
			UVAttr.Set(I2, 0, FVector2f(0.9f, 0.9f));
			MD.CreatePolygon(PG, { I0, I1, I2 });
		};

		for (int32 r = 0; r + 1 < NumRings; ++r)
		{
			for (int32 s = 0; s < NumSeg; ++s)
			{
				const int32 sNext = (s + 1) % NumSeg;
				EmitTri(Rings[r][s], Rings[r][sNext], Rings[r + 1][sNext]);
				EmitTri(Rings[r][s], Rings[r + 1][sNext], Rings[r + 1][s]);
			}
		}

		if (bIncludeHeadBlock && !bStandaloneSkirtOnly)
		{
			// Add a cylindrical head from Z=150..178 cm (+28 cm taller total bbox!)
			const int32 HeadRings = 6;
			TArray<TArray<FVertexID>> HRings;
			HRings.SetNum(HeadRings);
			for (int32 r = 0; r < HeadRings; ++r)
			{
				const double Frac = static_cast<double>(r) / static_cast<double>(HeadRings - 1);
				const double Z = FMath::Lerp(150.0, 178.0, Frac);
				const double Rad = 8.5 * FMath::Sin(FMath::Clamp(Frac * 0.85 + 0.12, 0.12, 0.96) * UE_DOUBLE_PI);
				HRings[r].SetNum(NumSeg);
				for (int32 s = 0; s < NumSeg; ++s)
				{
					const double Ang = (2.0 * UE_DOUBLE_PI * static_cast<double>(s)) / static_cast<double>(NumSeg);
					const FVertexID VId = MD.CreateVertex();
					PosAttr[VId] = FVector3f(
						static_cast<float>(Rad * FMath::Cos(Ang)),
						static_cast<float>(Rad * FMath::Sin(Ang)),
						static_cast<float>(Z));
					UE::AnimationCore::FBoneWeight BW(4, 1.0f); // head
					SkinAttr.Set(VId, UE::AnimationCore::FBoneWeights::Create({ BW }));
					HRings[r][s] = VId;
				}
			}
			for (int32 r = 0; r + 1 < HeadRings; ++r)
			{
				for (int32 s = 0; s < NumSeg; ++s)
				{
					const int32 sNext = (s + 1) % NumSeg;
					EmitTri(HRings[r][s], HRings[r][sNext], HRings[r + 1][sNext]);
					EmitTri(HRings[r][s], HRings[r + 1][sNext], HRings[r + 1][s]);
				}
			}
		}

		Mesh->CreateMeshDescription(0, MoveTemp(MD));
		Mesh->CommitMeshDescription(0);
		Mesh->Build();
		return Mesh;
	}

	static bool ParseSummaryJsonHelper(const FString& JsonStr, TSharedPtr<FJsonObject>& OutObj)
	{
		if (JsonStr.IsEmpty())
		{
			return false;
		}
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonStr);
		return FJsonSerializer::Deserialize(Reader, OutObj) && OutObj.IsValid();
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

		// Shared skin-through-cloth check: skin at the origin facing +Y, flat cloth sheets facing the same way at known offsets.
		auto SkinThrough = [](std::initializer_list<double> ClothOffsetsCm, float& OutMm, double ClothFacing = 1.0, bool bNearHem = false, bool bIgnoreHem = false) -> bool
		{
			ADO_NS::FActualGpuMeshReadbackData Cloth;
			for (const double Y : ClothOffsetsCm)
			{
				const uint32 Base = static_cast<uint32>(Cloth.WorldPositions.Num());
				Cloth.WorldPositions.Append({ FVector(-5, Y, -5), FVector(5, Y, -5), FVector(5, Y, 5), FVector(-5, Y, 5) });
				for (int32 i = 0; i < 4; ++i) Cloth.WorldNormals.Add(FVector(0.0, ClothFacing, 0.0));
				Cloth.Indices.Append({ Base, Base + 1, Base + 2, Base, Base + 2, Base + 3 });
			}
			const TBitArray<> HemMask(bNearHem, Cloth.WorldPositions.Num());
			ADO_NS::FSurfaceTriangleGrid Grid;
			Grid.Build(Cloth, FVector(1.0, 2.0, 3.0), 3.5, &HemMask);
			return Grid.IsSkinThroughCloth(FVector(0.3, 0.0, 0.2), FVector::YAxisVector, OutMm, bIgnoreHem);
		};
		float SkinMm = 0.0f;
		TestFalse(TEXT("Cloth 5 mm outside the skin: covered"), SkinThrough({ 0.5 }, SkinMm));
		TestFalse(TEXT("Cloth 0.7 mm under the skin: grazing contact"), SkinThrough({ -0.07 }, SkinMm));
		TestTrue(TEXT("Cloth 1.3 mm under the skin: through"), SkinThrough({ -0.13 }, SkinMm));
		TestTrue(TEXT("Cloth 16 mm under the skin: through"), SkinThrough({ -1.6 }, SkinMm));
		TestTrue(TEXT("Depth reads 16 mm"), FMath::IsNearlyEqual(SkinMm, 16.0f, 0.01f));
		TestFalse(TEXT("Cloth 25 mm under the skin: another part"), SkinThrough({ -2.5 }, SkinMm));
		TestFalse(TEXT("Lining under the skin, outer layer 5.5 cm away: covered"), SkinThrough({ -0.5, 5.5 }, SkinMm));
		TestTrue(TEXT("Lining under the skin, outer layer 7 cm away: through"), SkinThrough({ -0.5, 7.0 }, SkinMm));
		TestFalse(TEXT("Cloth facing the other way: not this skin's cloth"), SkinThrough({ -0.5 }, SkinMm, -1.0));
		TestTrue(TEXT("Hem cloth under the skin: through by default"), SkinThrough({ -0.5 }, SkinMm, 1.0, true));
		TestFalse(TEXT("Hem cloth under a bare foot: ignored on request"), SkinThrough({ -0.5 }, SkinMm, 1.0, true, true));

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

		{
			// Shared pouch check: a front sheet of cloth described by its side profile (forward cm, height cm), 20 cm wide.
			auto MakeSheet = [](const TArray<FVector2D>& Profile, double GapHalfCm) -> ADO_NS::FActualGpuMeshReadbackData
			{
				ADO_NS::FActualGpuMeshReadbackData M;
				for (int32 Side = 0; Side < 2; ++Side)
				{
					const double X0 = (Side == 0) ? -10.0 : GapHalfCm;
					const double X1 = (Side == 0) ? -GapHalfCm : 10.0;
					const int32 Cols = 10;
					const uint32 Base = static_cast<uint32>(M.WorldPositions.Num());
					for (int32 r = 0; r < Profile.Num(); ++r)
					{
						const FVector2D T = Profile[FMath::Min(r + 1, Profile.Num() - 1)] - Profile[FMath::Max(r - 1, 0)];
						for (int32 c = 0; c <= Cols; ++c)
						{
							M.WorldPositions.Add(FVector(X0 + (X1 - X0) * c / Cols, Profile[r].X, Profile[r].Y));
							M.WorldNormals.Add(FVector(0.0, T.Y, -T.X).GetSafeNormal());
						}
					}
					for (int32 r = 0; r + 1 < Profile.Num(); ++r)
					{
						for (int32 c = 0; c < Cols; ++c)
						{
							const uint32 A = Base + static_cast<uint32>(r * (Cols + 1) + c);
							const uint32 B = A + static_cast<uint32>(Cols + 1);
							M.Indices.Append({ A, A + 1, B, A + 1, B + 1, B });
						}
					}
				}
				return M;
			};
			TArray<FVector2D> Straight, Smooth, Shelf, Folded;
			for (int32 i = 0; i <= 40; ++i)
			{
				const double Z = 0.75 * i;
				Straight.Add(FVector2D(10.0, Z));
				Smooth.Add(FVector2D(10.0 + 2.4 * FMath::Exp(-FMath::Square((Z - 15.0) / 7.0)), Z));
				Shelf.Add(FVector2D(10.0 + ((Z >= 12.0) ? 3.0 * FMath::Exp(-FMath::Square((Z - 12.0) / 6.0)) : 0.0), Z));
				if (Z <= 12.0 || Z >= 14.0) Folded.Add(FVector2D((Z <= 12.0) ? 10.0 + 2.0 * Z / 12.0 : 12.0, Z));
				if (i == 16)
				{
					// Cloth doubled back: up to 12 cm, forward, then down and back behind itself before going on up.
					Folded.Append({ FVector2D(12.8, 11.4), FVector2D(12.6, 10.0), FVector2D(11.0, 9.0), FVector2D(10.9, 11.0) });
				}
			}
			ADO_NS::FClothPouchBand Band;
			Band.TopUpCm = 28.0;
			Band.BottomUpCm = 2.0;
			const ADO_NS::FActualGpuMeshReadbackData FlatBody = MakeSheet({ FVector2D(9.0, 0.0), FVector2D(9.0, 15.0), FVector2D(9.0, 30.0) }, 0.0);
			const ADO_NS::FClothPouchLimits PouchLimits;
			const ADO_NS::FClothPouchReading RStraight = ADO_NS::MeasureClothPouch(MakeSheet(Straight, 0.0), FlatBody, Band);
			TestTrue(TEXT("Straight cloth: measured, no pouch"), RStraight.bMeasured && RStraight.BulgeMm < 0.5f && RStraight.FoldTriCount == 0 && !PouchLimits.IsBuckled(RStraight));
			const ADO_NS::FClothPouchReading RSmooth = ADO_NS::MeasureClothPouch(MakeSheet(Smooth, 0.0), FlatBody, Band);
			TestTrue(FString::Printf(TEXT("Smooth 24 mm bulge: over the bulge limit but loose, not buckled (%.1f mm, %.0f deg)"), RSmooth.BulgeMm, RSmooth.LipDeg),
				RSmooth.BulgeMm > 16.0f && !PouchLimits.IsBuckled(RSmooth));
			const ADO_NS::FClothPouchReading RSame = ADO_NS::MeasureClothPouch(MakeSheet(Smooth, 0.0), MakeSheet(Smooth, 0.0), Band);
			TestTrue(TEXT("The same bulge in the body under it is not a pouch"), RSame.BulgeMm < 1.0f);
			const ADO_NS::FClothPouchReading RShelf = ADO_NS::MeasureClothPouch(MakeSheet(Shelf, 0.0), FlatBody, Band);
			TestTrue(FString::Printf(TEXT("30 mm shelf dropping straight back: buckled (%.1f mm, %.0f deg)"), RShelf.BulgeMm, RShelf.LipDeg),
				RShelf.BulgeMm > 16.0f && RShelf.LipDeg > 38.0f && PouchLimits.IsBuckled(RShelf));
			TestTrue(TEXT("Shelf location is on the shelf"), FMath::Abs(RShelf.Location.Z - 13.0) < 2.5);
			const ADO_NS::FClothPouchReading RFolded = ADO_NS::MeasureClothPouch(MakeSheet(Folded, 0.0), FlatBody, Band);
			TestTrue(FString::Printf(TEXT("Cloth doubled back on itself: buckled (%d folded triangles)"), RFolded.FoldTriCount),
				RFolded.FoldTriCount >= 5 && PouchLimits.IsBuckled(RFolded));
			const ADO_NS::FClothPouchReading ROpen = ADO_NS::MeasureClothPouch(MakeSheet(Shelf, 4.5), FlatBody, Band);
			TestTrue(TEXT("Garment open at the front is not judged"), ROpen.bOpenFront && !ROpen.bMeasured && !PouchLimits.IsBuckled(ROpen));
			ADO_NS::FClothPouchLimits PouchOff;
			PouchOff.MaxBulgeMm = 0.0f;
			TestTrue(TEXT("A bulge limit of 0 turns the whole check off, folds included"), !PouchOff.IsBuckled(RFolded));

			// A lining 3 mm behind a coarse outer layer: the outer triangle's centre is far away, but it is still its lining.
			auto MakeFoldTri = [](const FVector& P0, const FVector& P1, const FVector& P2, const FVector& N)
			{
				ADO_NS::FClothFoldTri Tri;
				Tri.P0 = P0; Tri.P1 = P1; Tri.P2 = P2; Tri.Cent = (P0 + P1 + P2) / 3.0; Tri.Norm = N;
				return Tri;
			};
			auto MakeLining = [&](double OuterCm, double GapCm)
			{
				TArray<ADO_NS::FClothFoldTri> Outer, Inner;
				Outer.Add(MakeFoldTri(FVector(0.0, 0.0, 0.0), FVector(OuterCm, 0.0, 0.0), FVector(0.0, 0.0, OuterCm), FVector(0.0, 1.0, 0.0)));
				for (int32 i = 0; i < 6; ++i)
				{
					const FVector P(0.4 + 0.1 * i, -GapCm, 0.4);
					Inner.Add(MakeFoldTri(P, P + FVector(0.2, 0.0, 0.0), P + FVector(0.0, 0.0, 0.2), FVector(0.0, -1.0, 0.0)));
				}
				return ADO_NS::CountClothFoldsNotLining(Inner, Outer, FVector::ZeroVector);
			};
			TestEqual(TEXT("Lining of a coarse 14 cm triangle is not a fold"), MakeLining(14.0, 0.3), 0);
			TestEqual(TEXT("Lining of a huge stretched triangle is not a fold"), MakeLining(400.0, 0.3), 0);
			TestEqual(TEXT("Cloth 15 mm behind that triangle is still a fold"), MakeLining(14.0, 1.5), 6);
		}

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

	// -------------------------------------------------------------------------
	// 6. Wave 7B Hardening: FinalizeTopOpticsOffenders & BuildOpticsSummaryJson,
	//    Headless Modular Body ROI Parity (ContourSymmetry & MorphologyOptics),
	//    Standalone Skirt Waistband vs Neckline Classification (SilhouetteAndTrim),
	//    Translucent Depth-Proxy in MeshOptics, and Tier-1 SummaryJson Parity
	// -------------------------------------------------------------------------
	{
		// 6a: PushBoundedOpticsOffender late-peak retention, FinalizeTopOpticsOffenders strict weak ordering & BuildOpticsSummaryJson NaN/Inf sanitization
		TArray<ADO_NS::FOpticsVertexOffender> RawOffenders;
		for (int32 i = 0; i < 6; ++i)
		{
			ADO_NS::FOpticsVertexOffender O;
			O.VertexIndex = 100 + i;
			O.IssueType = TEXT("TEST_ISSUE");
			O.SeverityMm = (i == 3) ? -25.0f : static_cast<float>(i * 3.0f);
			O.LocationCm = (i == 2) ? FVector(NAN, INFINITY, -INFINITY) : FVector(1.0, 2.0, 3.0);
			RawOffenders.Add(O);
		}
		ADO_NS::FinalizeTopOpticsOffenders(RawOffenders, 4);
		TestEqual(TEXT("6a FinalizeTopOpticsOffenders trims to MaxKeep=4"), RawOffenders.Num(), 4);
		TestEqual(TEXT("6a Highest |SeverityMm| (-25 mm) sorts first"), RawOffenders[0].VertexIndex, 103);
		TestEqual(TEXT("6a Second highest |SeverityMm| (15 mm) sorts second"), RawOffenders[1].VertexIndex, 105);

		// Verify strict-weak-ordering stability on closely spaced values that broke epsilon comparators
		TArray<ADO_NS::FOpticsVertexOffender> CloseOffenders;
		{
			ADO_NS::FOpticsVertexOffender A; A.VertexIndex = 10; A.SeverityMm = 1.00016f; A.IssueType = TEXT("T");
			ADO_NS::FOpticsVertexOffender B; B.VertexIndex = 5;  B.SeverityMm = 1.00008f; B.IssueType = TEXT("T");
			ADO_NS::FOpticsVertexOffender C; C.VertexIndex = 1;  C.SeverityMm = 1.00000f; C.IssueType = TEXT("T");
			CloseOffenders = { C, B, A };
			ADO_NS::FinalizeTopOpticsOffenders(CloseOffenders, 16);
			TestEqual(TEXT("6a Strict weak ordering puts 1.00016 first"), CloseOffenders[0].VertexIndex, 10);
			TestEqual(TEXT("6a Strict weak ordering puts 1.00008 second"), CloseOffenders[1].VertexIndex, 5);
			TestEqual(TEXT("6a Strict weak ordering puts 1.00000 third"), CloseOffenders[2].VertexIndex, 1);
		}

		// Verify PushBoundedOpticsOffender retains a late 99 mm peak offender after filling 64 tiny 1 mm entries
		TArray<ADO_NS::FOpticsVertexOffender> BoundedOffenders;
		for (int32 i = 0; i < 64; ++i)
		{
			ADO_NS::FOpticsVertexOffender SmallOff;
			SmallOff.VertexIndex = i;
			SmallOff.SeverityMm = 1.0f;
			SmallOff.IssueType = TEXT("TINY");
			ADO_NS::PushBoundedOpticsOffender(BoundedOffenders, MoveTemp(SmallOff), 64);
		}
		{
			ADO_NS::FOpticsVertexOffender LatePeak;
			LatePeak.VertexIndex = 9999;
			LatePeak.SeverityMm = 99.0f;
			LatePeak.IssueType = TEXT("LATE_PEAK");
			ADO_NS::PushBoundedOpticsOffender(BoundedOffenders, MoveTemp(LatePeak), 64);
			ADO_NS::FinalizeTopOpticsOffenders(BoundedOffenders, 16);
			TestEqual(TEXT("6a PushBoundedOpticsOffender preserves late 99 mm peak offender"), BoundedOffenders[0].VertexIndex, 9999);
		}

		// Verify CloserDepthBiasCm protects opaque GPU normal-mapped pixels on mixed meshes (e.g. MetaHuman Face tearlines)
		{
			ADO_NS::FActualGpuMeshReadbackData MixQuad;
			MixQuad.WorldPositions = { FVector(-25, 0, -25), FVector(25, 0, -25), FVector(25, 0, 25), FVector(-25, 0, 25) };
			MixQuad.WorldNormals = { FVector(0, 1, 0), FVector(0, 1, 0), FVector(0, 1, 0), FVector(0, 1, 0) };
			MixQuad.Indices = { 0, 2, 1, 0, 3, 2 };
			MixQuad.ValidSectionVertexMask.Init(true, 4);

			const int32 MRes = 32;
			ADO_NS::FAovFrame MixFrame;
			MixFrame.Width = MRes;
			MixFrame.Height = MRes;
			// GPU rendered opaque surface at depth 100.05 cm (0.05 cm farther than software 100.0 cm jitter!) with normal (0.3, 0.9, 0.3)
			MixFrame.DepthPixels.Init(FLinearColor(100.05f, 0.0f, 0.0f, 1.0f), MRes * MRes);
			MixFrame.NormalPixels.Init(FLinearColor(0.3f, 0.9f, 0.3f, 1.0f), MRes * MRes);
			MixFrame.BaseColorPixels.Init(FLinearColor(0.5f, 0.4f, 0.3f, 1.0f), MRes * MRes);
			const FVector MCamLoc(0.0, 100.0, 0.0);
			const FRotator MCamRot = (FVector::ZeroVector - MCamLoc).Rotation();
			const int32 MCenter = (MRes / 2) * MRes + (MRes / 2);
			ADO_NS::MergeSoftwareTranslucentIntoAovFrame(MixFrame, { &MixQuad }, MCamLoc, MCamRot, false, 35.0f, MRes, 500.0f, true, nullptr, 0.25f);
			TestTrue(TEXT("6a CloserDepthBiasCm=0.25 protects opaque GPU normal map from 0.05 cm raster jitter"),
				FMath::IsNearlyEqual(MixFrame.NormalPixels[MCenter].R, 0.3f, 0.01f));
		}

		const TArray<ADO_NS::FOpticsJsonMetric> TestMetrics = {
			ADO_NS::FOpticsJsonMetric::Number(TEXT("finiteVal"), 12.5),
			ADO_NS::FOpticsJsonMetric::Number(TEXT("nanVal"), static_cast<double>(NAN)),
			ADO_NS::FOpticsJsonMetric::Number(TEXT("infVal"), static_cast<double>(INFINITY)),
			ADO_NS::FOpticsJsonMetric::Str(TEXT("tag"), TEXT("wave7b")),
			ADO_NS::FOpticsJsonMetric::Bool(TEXT("flag"), true),
		};
		const TArray<FString> TestCodes = { TEXT("SAMPLE_CODE") };
		const FString BuiltJson = ADO_NS::BuildOpticsSummaryJson(
			TEXT("UnitCalibration"), false, TEXT("SAMPLE_CODE"), TestCodes, TestMetrics, RawOffenders, 4);
		TSharedPtr<FJsonObject> ParsedJson;
		TestTrue(TEXT("6a BuildOpticsSummaryJson produces valid parseable JSON even with NaN/Inf inputs"),
			ParseSummaryJsonHelper(BuiltJson, ParsedJson));
		if (ParsedJson.IsValid())
		{
			TestEqual(TEXT("6a lensName matches"), ParsedJson->GetStringField(TEXT("lensName")), FString(TEXT("UnitCalibration")));
			TestFalse(TEXT("6a passed matches"), ParsedJson->GetBoolField(TEXT("passed")));
			TestTrue(TEXT("6a finiteVal preserved"), FMath::IsNearlyEqual(ParsedJson->GetNumberField(TEXT("finiteVal")), 12.5, 0.01));
			TestTrue(TEXT("6a nanVal sanitized to 0.0"), FMath::IsNearlyZero(ParsedJson->GetNumberField(TEXT("nanVal")), 0.01));
			TestTrue(TEXT("6a infVal sanitized to 0.0"), FMath::IsNearlyZero(ParsedJson->GetNumberField(TEXT("infVal")), 0.01));
			const TArray<TSharedPtr<FJsonValue>>* OffArr = nullptr;
			TestTrue(TEXT("6a topOffenders array present with 4 entries"),
				ParsedJson->TryGetArrayField(TEXT("topOffenders"), OffArr) && OffArr && OffArr->Num() == 4);
		}

		// 6b: Headless Modular Body ROI Anchoring Parity in ContourSymmetry & MorphologyOptics
		UMaterialInterface* NonFallbackMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
		TStrongObjectPtr<USkeletalMesh> HeadlessBodyMesh = BuildWave7BHumanoidTorsoOrSkirtMesh(TEXT("Wave7B_HeadlessBody"), false, false, NonFallbackMat);
		TStrongObjectPtr<USkeletalMesh> FullBodyMesh = BuildWave7BHumanoidTorsoOrSkirtMesh(TEXT("Wave7B_FullBody"), true, false, NonFallbackMat);

		AActor* HeadlessAct = Scene.GetWorld()->SpawnActor<AActor>();
		USkeletalMeshComponent* HeadlessComp = NewObject<USkeletalMeshComponent>(HeadlessAct, TEXT("Body"));
		HeadlessComp->SetSkeletalMesh(HeadlessBodyMesh.Get());
		HeadlessAct->SetRootComponent(HeadlessComp);
		HeadlessComp->RegisterComponent();
		HeadlessComp->AllocateTransformData();

		AActor* FullAct = Scene.GetWorld()->SpawnActor<AActor>();
		USkeletalMeshComponent* FullComp = NewObject<USkeletalMeshComponent>(FullAct, TEXT("Body"));
		FullComp->SetSkeletalMesh(FullBodyMesh.Get());
		FullAct->SetRootComponent(FullComp);
		FullComp->RegisterComponent();
		FullComp->AllocateTransformData();

		const ADO_NS::FContourAndSymmetryReport HeadlessContour = ADO_NS::RunContourAndSymmetryDataOptics(HeadlessComp, 128);
		const ADO_NS::FContourAndSymmetryReport FullContour = ADO_NS::RunContourAndSymmetryDataOptics(FullComp, 128);
		float HeadlessBustBandZ = -1.0f;
		float FullBustBandZ = -1.0f;
		for (const ADO_NS::FContourCrossSectionBand& B : HeadlessContour.CrossSectionBands)
		{
			if (B.BandName.ToString().Contains(TEXT("Bust"))) { HeadlessBustBandZ = B.WorldZCm; break; }
		}
		for (const ADO_NS::FContourCrossSectionBand& B : FullContour.CrossSectionBands)
		{
			if (B.BandName.ToString().Contains(TEXT("Bust"))) { FullBustBandZ = B.WorldZCm; break; }
		}
		TestTrue(FString::Printf(TEXT("6b ContourSymmetry Bust band anchored consistently headless (%.1f cm) vs full-with-head (%.1f cm)"),
			HeadlessBustBandZ, FullBustBandZ),
			HeadlessBustBandZ > 110.0f && FullBustBandZ > 110.0f && FMath::Abs(HeadlessBustBandZ - FullBustBandZ) <= 3.0f);
		TSharedPtr<FJsonObject> ContourJson;
		TestTrue(TEXT("6b ContourSymmetry SummaryJson valid JSON"),
			ParseSummaryJsonHelper(HeadlessContour.SummaryJson, ContourJson) &&
			ContourJson->GetStringField(TEXT("lensName")) == TEXT("RunContourAndSymmetryDataOptics"));

		const ADO_NS::FMorphologyOpticsReport HeadlessMorph = ADO_NS::AuditAnatomicalCrossSectionsAndContinuumOptics(HeadlessComp);
		const ADO_NS::FMorphologyOpticsReport FullMorph = ADO_NS::AuditAnatomicalCrossSectionsAndContinuumOptics(FullComp);
		TestTrue(FString::Printf(TEXT("6b MorphologyOptics SliceApexElevationCm parity headless (%.1f cm) vs full-with-head (%.1f cm)"),
			HeadlessMorph.SliceApexElevationCm, FullMorph.SliceApexElevationCm),
			HeadlessMorph.HorizontalLoopSegmentCount > 0 &&
			FullMorph.HorizontalLoopSegmentCount > 0 &&
			FMath::Abs(HeadlessMorph.SliceApexElevationCm - FullMorph.SliceApexElevationCm) <= 2.0f);
		TSharedPtr<FJsonObject> MorphJson;
		TestTrue(TEXT("6b MorphologyOptics SummaryJson valid JSON"),
			ParseSummaryJsonHelper(HeadlessMorph.SummaryJson, MorphJson) &&
			MorphJson->GetStringField(TEXT("lensName")) == TEXT("AuditAnatomicalCrossSectionsAndContinuumOptics"));

		// 6c: Standalone Skirt Rim Classification (SilhouetteAndTrimOptics): top rim at Z=92 cm MUST be Waistband, NOT Neckline!
		TStrongObjectPtr<USkeletalMesh> SkirtMesh = BuildWave7BHumanoidTorsoOrSkirtMesh(TEXT("Wave7B_StandaloneSkirt"), false, true, NonFallbackMat);
		AActor* SkirtAct = Scene.GetWorld()->SpawnActor<AActor>();
		USkeletalMeshComponent* SkirtComp = NewObject<USkeletalMeshComponent>(SkirtAct, TEXT("Skirt"));
		SkirtComp->SetSkeletalMesh(SkirtMesh.Get());
		SkirtAct->SetRootComponent(SkirtComp);
		SkirtComp->RegisterComponent();
		SkirtComp->AllocateTransformData();

		const ADO_NS::FSilhouetteAndTrimReport SkirtRep = ADO_NS::AuditSilhouetteAndTrimFidelity(SkirtComp);
		bool bSawWaistband = false;
		bool bSawHem = false;
		for (const ADO_NS::FTrimRimLoopSummary& Loop : SkirtRep.RimLoops)
		{
			if (Loop.LoopRole == TEXT("Waistband")) { bSawWaistband = true; }
			if (Loop.LoopRole == TEXT("Hem")) { bSawHem = true; }
		}
		TestTrue(TEXT("6c Standalone skirt top open rim classified as Waistband"), bSawWaistband);
		TestFalse(TEXT("6c Standalone skirt does NOT misclassify Waistband as Neckline"), SkirtRep.bDetectedNecklineLoop);
		TestTrue(TEXT("6c Standalone skirt bottom open rim classified as Hem"), bSawHem && SkirtRep.bDetectedHemLoop);

		// 6d: Translucent MeshFourAngle depth-proxy + Tier-1 SummaryJson parity across untouched lenses
		TStrongObjectPtr<UMaterial> SheerMat(NewObject<UMaterial>(GetTransientPackage(), NAME_None, RF_Transient));
		SheerMat->BlendMode = BLEND_Translucent;
		SheerMat->TwoSided = true;
		UMaterialExpressionConstant3Vector* SheerCol = NewObject<UMaterialExpressionConstant3Vector>(SheerMat.Get());
		SheerCol->Constant = FLinearColor(0.32f, 0.44f, 0.56f, 1.0f);
		SheerMat->GetExpressionCollection().AddExpression(SheerCol);
		SheerMat->GetEditorOnlyData()->BaseColor.Connect(0, SheerCol);
		SheerMat->PreEditChange(nullptr);
		SheerMat->PostEditChange();

		AActor* SheerOwner = nullptr;
		TArray<FSimpleQuadMeshSpec> SheerBox = {
			{ FVector(0, 18, 0), FVector::XAxisVector, FVector::ZAxisVector, FVector(0, 1, 0), 18.0, 18.0 },
			{ FVector(0, -18, 0), FVector::XAxisVector, FVector::ZAxisVector, FVector(0, -1, 0), 18.0, 18.0 },
			{ FVector(18, 0, 0), FVector::YAxisVector, FVector::ZAxisVector, FVector(1, 0, 0), 18.0, 18.0 },
			{ FVector(-18, 0, 0), FVector::YAxisVector, FVector::ZAxisVector, FVector(-1, 0, 0), 18.0, 18.0 },
			{ FVector(0, 0, 18), FVector::XAxisVector, FVector::YAxisVector, FVector(0, 0, 1), 18.0, 18.0 },
			{ FVector(0, 0, -18), FVector::XAxisVector, FVector::YAxisVector, FVector(0, 0, -1), 18.0, 18.0 },
		};
		UDynamicMeshComponent* SheerComp = SpawnDynamicQuadsComponent(Scene, SheerOwner, SheerBox, SheerMat.Get());
		const ADO_NS::FFourAngleMeshReport SheerFour = ADO_NS::RunMeshFourAngleDataOptics(
			SheerComp, FVector::ZeroVector, FVector(0.0, 1.0, 0.0), 25.0f, TEXT(""), TEXT(""), 35.0f, nullptr, 128);
		TestEqual(TEXT("6d Translucent MeshFourAngle evaluates all 4 views"), SheerFour.EvaluatedViewCount, 4);
		TestNotEqual(TEXT("6d Translucent MeshFourAngle never returns MESH_EMPTY_OR_NOT_VISIBLE"),
			SheerFour.FailureCode, FString(TEXT("MESH_EMPTY_OR_NOT_VISIBLE")));
		TSharedPtr<FJsonObject> FourJson, BareJson, GloveJson, IntraJson, PieJson, DeformJson, SettleJson;
		TestTrue(TEXT("6d MeshFourAngle SummaryJson valid"), ParseSummaryJsonHelper(SheerFour.SummaryJson, FourJson));
		TestTrue(TEXT("6d MeshDataOptics ViewStamp[0] SummaryJson valid"),
			SheerFour.ViewStamps.Num() > 0 && ParseSummaryJsonHelper(SheerFour.ViewStamps[0].SummaryJson, DeformJson));

		const ADO_NS::FBareSkinOpticsReport BareRep = ADO_NS::AuditCharacterBareSkinAndTexturePurity(HeadlessComp);
		TestTrue(TEXT("6d BareSkinOptics SummaryJson valid"), ParseSummaryJsonHelper(BareRep.SummaryJson, BareJson));

		const ADO_NS::FBodyGloveOpticsReport GloveRep = ADO_NS::RunTransitionalGarmentConformityOptics(HeadlessComp, nullptr, nullptr);
		TestTrue(TEXT("6d BodyGloveOptics SummaryJson valid"), ParseSummaryJsonHelper(GloveRep.SummaryJson, GloveJson));

		ADO_NS::FIntraMeshDynamicsConfig IntraCfg7B;
		IntraCfg7B.TemporalSubsteps = 2;
		const ADO_NS::FIntraMeshDynamicsReport IntraRep7B = ADO_NS::AuditIntraMeshCollisionAndTissueDynamicsOptics(HeadlessComp, nullptr, IntraCfg7B);
		TestTrue(TEXT("6d IntraMeshDynamics SummaryJson valid"), ParseSummaryJsonHelper(IntraRep7B.SummaryJson, IntraJson));

		const ADO_NS::FPieLifecycleReadinessReport PieRep7B = ADO_NS::AuditPieLifecycleAndPackageSyncOptics(HeadlessAct, TEXT(""), false, Scene.GetWorld());
		TestTrue(TEXT("6d PieLifecycleSync SummaryJson valid"), ParseSummaryJsonHelper(PieRep7B.SummaryJson, PieJson));

		const ADO_NS::FSurfaceDeformationDiffReport DefRep7B = ADO_NS::CompareMeshSurfaceDeformationOptics(HeadlessComp, FullComp, FVector::ZeroVector, 0.0f, 1.0f, 0.0f, 96, TEXT(""));
		TestTrue(TEXT("6d SurfaceDeformationDiff SummaryJson valid"), ParseSummaryJsonHelper(DefRep7B.SummaryJson, DeformJson));

		const ADO_NS::FClothSettleDeltaReport SettleRep7B = ADO_NS::RunClothSettleDeltaOptics(HeadlessComp, SkirtComp, 2, 1.0f / 60.0f);
		TestTrue(TEXT("6d ClothSettleDelta SummaryJson valid"), ParseSummaryJsonHelper(SettleRep7B.SummaryJson, SettleJson));
	}

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
