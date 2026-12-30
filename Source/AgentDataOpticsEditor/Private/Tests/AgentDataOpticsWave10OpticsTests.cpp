// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Analytical -NullRHI calibration tests for Wave 10 ADO upgrades:
//  1. ADO_MorphologyOptics: clinical UP/(UP+LP) upper-pole fraction, upper-pole shelf bulge (opt-in MORPH_UPPER_POLE_IMPLANT_SHELF_RATIO),
//     caliper base footprint width, lateral sidewinder reach ratio, and per-breast Left/Right/MeanSingle mound mL volumes.
//  2. ADO_MorphologyOptics (1G Pose-Delta): EvaluateAnatomicalPoseDeltaFromLandmarks + live arms-invariant Two-Mesh UStaticMesh
//     Neutral -> ArmsOverhead/ForwardLean AuditAnatomicalPoseDeltaOptics calibration + PNG strip + failure modes.
//  3. ADO_PhysicsAssetOptics: aperture-aware PP_SternumBridge audit — high closed tunic exempts sternum concavity bridge cleanly,
//     while low-cut scoop/V-neck garment exposes the bridge above the anterior neckline rim (COLLIDER_STERNUM_BRIDGE_EXPOSED_ABOVE_APERTURE).
//  4. ADO_ExtremePoseOptics (Open-Neckline Rim-Glide): EvaluateNecklineFromCheckpoints (clean lean+gape PASS, honest slip+catch
//     "Low-Cut Top Velma Rule" PASS, pinned anterior gape, floating shoulder saddle, deformer teleport snap, V-hook snag, 1D edge chord
//     pierce, illegal stand-up phase-through) + live skeletal RunExtremePoseClothAndFloorOptics(bCheckOpenNeckline) with forward-lean animation + PNG strip.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "ADO/ADO_ExtremePoseOptics.h"
#include "ADO/ADO_MorphologyOptics.h"
#include "ADO/ADO_PhysicsAssetOptics.h"
#include "AgentDataOpticsSubsystem.h"

#include "Animation/AnimData/IAnimationDataController.h"
#include "Animation/AnimSequence.h"
#include "Animation/Skeleton.h"
#include "AssetCompilingManager.h"
#include "BoneWeights.h"
#include "Components/SkeletalMeshComponent.h"
#include "Dom/JsonObject.h"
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
#include "StaticMeshAttributes.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

namespace ADOWave10TestInternal
{
	static bool IsValidJsonObj(const FString& JsonStr, TSharedPtr<FJsonObject>& OutObj)
	{
		OutObj.Reset();
		if (JsonStr.IsEmpty()) return false;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonStr);
		return FJsonSerializer::Deserialize(Reader, OutObj) && OutObj.IsValid();
	}

	static TStrongObjectPtr<UMaterial> BuildWave10Material(const FString& BaseName, const FLinearColor& ColorLinear)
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
		Mat->bUsedWithStaticLighting = false;
		PRAGMA_ENABLE_DEPRECATION_WARNINGS
		if (UMaterialEditorOnlyData* Ed = Mat->GetEditorOnlyData())
		{
			UMaterialExpressionConstant3Vector* ColorExpr = NewObject<UMaterialExpressionConstant3Vector>(Mat.Get());
			ColorExpr->Constant = ColorLinear;
			Ed->ExpressionCollection.Expressions.Add(ColorExpr);
			Ed->BaseColor.Connect(0, ColorExpr);

			UMaterialExpressionConstant* RoughExpr = NewObject<UMaterialExpressionConstant>(Mat.Get());
			RoughExpr->R = 0.55f;
			Ed->ExpressionCollection.Expressions.Add(RoughExpr);
			Ed->Roughness.Connect(0, RoughExpr);
		}
		Mat->PreEditChange(nullptr);
		Mat->PostEditChange();
		FAssetCompilingManager::Get().FinishAllCompilation();
		return Mat;
	}

	static TStrongObjectPtr<USkeleton> BuildWave10HumanoidSkeleton(const FString& Name)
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
			Mod.Add(FMeshBoneInfo(TEXT("pp_LeftBreast"), TEXT("pp_LeftBreast"), 3), FTransform(FVector(7.5, 9.5, 0.0)));    // 16 -> (7.5,9.5,122)
			Mod.Add(FMeshBoneInfo(TEXT("pp_RightBreast"), TEXT("pp_RightBreast"), 3), FTransform(FVector(-7.5, 9.5, 0.0))); // 17 -> (-7.5,9.5,122)
		}
		Skel->EnsureBoneTreeMatchesReferenceSkeleton();
		return Skel;
	}

	/** Builds a female torso UStaticMesh with controllable teardrop vs implant-shelf upper pole, lateral width, apex lift/pendulation, and optional raised overhead arms. */
	static TStrongObjectPtr<UStaticMesh> BuildWave10TorsoStaticMesh(
		const FString& Name,
		UMaterialInterface* Mat,
		float ApexCenterZCm,
		float ApexProjCm,
		float LatCenterCm,
		float LatSigmaCm,
		float UpperSigmaCm,
		float LowerSigmaCm,
		float UpperShelfExtraBulgeCm,
		bool bAddRaisedOverheadArms = false)
	{
		TStrongObjectPtr<UStaticMesh> Mesh(NewObject<UStaticMesh>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), FName(*Name)),
			RF_Transient));
		Mesh->SetNumSourceModels(1);
		Mesh->GetSourceModel(0).BuildSettings.bRecomputeNormals = true;
		Mesh->GetSourceModel(0).BuildSettings.bRecomputeTangents = true;
		Mesh->GetSourceModel(0).BuildSettings.bRemoveDegenerates = false;
		Mesh->GetStaticMaterials().Add(FStaticMaterial(Mat, TEXT("Skin")));

		FMeshDescription* MD = Mesh->CreateMeshDescription(0);
		FStaticMeshAttributes Attrs(*MD);
		Attrs.Register();
		const FPolygonGroupID PG = MD->CreatePolygonGroup();
		Attrs.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("Skin");

		constexpr int32 Rings = 64;
		constexpr int32 Segs = 48;
		TArray<FVertexID> Grid;
		Grid.SetNum((Rings + 1) * Segs);
		for (int32 r = 0; r <= Rings; ++r)
		{
			const float ZF = static_cast<float>(r) / static_cast<float>(Rings);
			const float Z = FMath::Lerp(60.0f, 152.0f, ZF);
			float RX = 13.8f;
			float RY = 9.6f;
			if (Z > 138.0f)
			{
				const float NeckT = FMath::Clamp((Z - 138.0f) / 14.0f, 0.0f, 1.0f);
				RX = FMath::Lerp(13.8f, 6.2f, NeckT);
				RY = FMath::Lerp(9.6f, 6.0f, NeckT);
			}
			else
			{
				const float WaistDip = FMath::Exp(-0.5f * FMath::Square((Z - 102.0f) / 7.5f));
				RX -= 2.2f * WaistDip;
				RY -= 1.4f * WaistDip;
			}

			for (int32 s = 0; s < Segs; ++s)
			{
				const float Ang = (2.0f * PI * static_cast<float>(s)) / static_cast<float>(Segs);
				const float X = RX * FMath::Cos(Ang);
				float Y = RY * FMath::Sin(Ang);
				if (Y > 0.5f && Z >= 108.0f && Z <= 137.0f)
				{
					const float DZ = Z - ApexCenterZCm;
					const float SigmaZ = (DZ >= 0.0f) ? UpperSigmaCm : LowerSigmaCm;
					const float ML = FMath::Exp(-0.5f * (FMath::Square((X - LatCenterCm) / LatSigmaCm) + FMath::Square(DZ / SigmaZ)));
					const float MR = FMath::Exp(-0.5f * (FMath::Square((X + LatCenterCm) / LatSigmaCm) + FMath::Square(DZ / SigmaZ)));
					float Proj = ApexProjCm * FMath::Max(ML, MR);
					if (UpperShelfExtraBulgeCm > 0.0f && DZ > 0.0f)
					{
						// Artificial upper-pole implant shelf: stays <= 94% of ApexProjCm so the apex stays at ApexCenterZCm,
						// while bulging convexly outward above the upper-entry-to-apex straight chord!
						const float LatMask = FMath::Max(
							FMath::Exp(-0.5f * FMath::Square((X - LatCenterCm) / LatSigmaCm)),
							FMath::Exp(-0.5f * FMath::Square((X + LatCenterCm) / LatSigmaCm)));
						const float ShelfZ = FMath::Sin(PI * FMath::Clamp(DZ / (UpperSigmaCm * 1.45f), 0.0f, 1.0f));
						const float RawWithShelf = Proj + UpperShelfExtraBulgeCm * ShelfZ * LatMask;
						Proj = FMath::Min(RawWithShelf, ApexProjCm * 0.96f * LatMask);
					}
					Y += Proj;
				}
				const FVertexID V = MD->CreateVertex();
				Attrs.GetVertexPositions()[V] = FVector3f(X, Y, Z);
				Grid[r * Segs + s] = V;
			}
		}

		auto AddTri = [&](FVertexID A, FVertexID B, FVertexID C)
		{
			const FVertexInstanceID IA = MD->CreateVertexInstance(A);
			const FVertexInstanceID IB = MD->CreateVertexInstance(B);
			const FVertexInstanceID IC = MD->CreateVertexInstance(C);
			Attrs.GetVertexInstanceUVs().Set(IA, 0, FVector2f(0.0f, 0.0f));
			Attrs.GetVertexInstanceUVs().Set(IB, 0, FVector2f(1.0f, 0.0f));
			Attrs.GetVertexInstanceUVs().Set(IC, 0, FVector2f(0.5f, 1.0f));
			MD->CreateTriangle(PG, { IA, IB, IC });
		};

		for (int32 r = 0; r < Rings; ++r)
		{
			for (int32 s = 0; s < Segs; ++s)
			{
				const int32 ns = (s + 1) % Segs;
				const FVertexID A = Grid[r * Segs + s];
				const FVertexID B = Grid[(r + 1) * Segs + ns];
				const FVertexID C = Grid[r * Segs + ns];
				const FVertexID D = Grid[(r + 1) * Segs + s];
				AddTri(A, B, C);
				AddTri(A, D, B);
			}
		}

		// Optional raised overhead arm cylinders extending +45 cm above the head at |X| = 19 cm
		// (tests arms-invariant midline torso Z-band alignment on static 3DScanStore ArmsOverhead scans!)
		if (bAddRaisedOverheadArms)
		{
			for (int32 Side : { -1, +1 })
			{
				const float ArmX = Side * 19.5f;
				constexpr int32 ArmRings = 10;
				constexpr int32 ArmSegs = 12;
				TArray<FVertexID> AGrid;
				AGrid.SetNum((ArmRings + 1) * ArmSegs);
				for (int32 r = 0; r <= ArmRings; ++r)
				{
					const float AZ = FMath::Lerp(134.0f, 198.0f, static_cast<float>(r) / static_cast<float>(ArmRings));
					for (int32 s = 0; s < ArmSegs; ++s)
					{
						const float Ang = (2.0f * PI * static_cast<float>(s)) / static_cast<float>(ArmSegs);
						const FVertexID V = MD->CreateVertex();
						Attrs.GetVertexPositions()[V] = FVector3f(ArmX + 3.2f * FMath::Cos(Ang), 3.2f * FMath::Sin(Ang), AZ);
						AGrid[r * ArmSegs + s] = V;
					}
				}
				for (int32 r = 0; r < ArmRings; ++r)
				{
					for (int32 s = 0; s < ArmSegs; ++s)
					{
						const int32 ns = (s + 1) % ArmSegs;
						AddTri(AGrid[r * ArmSegs + s], AGrid[(r + 1) * ArmSegs + ns], AGrid[r * ArmSegs + ns]);
						AddTri(AGrid[r * ArmSegs + s], AGrid[(r + 1) * ArmSegs + s], AGrid[(r + 1) * ArmSegs + ns]);
					}
				}
			}
		}

		Mesh->CommitMeshDescription(0);
		Mesh->Build(false);
		FAssetCompilingManager::Get().FinishAllCompilation();
		return Mesh;
	}

	static TStrongObjectPtr<USkeletalMesh> BuildWave10SkelTubeMesh(
		const FString& Name,
		USkeleton* Skel,
		UMaterialInterface* Mat,
		int32 Rings,
		int32 Segs,
		TFunctionRef<FVector3f(int32 r, int32 s, float ZFrac, float Ang)> PosFn,
		TFunctionRef<UE::AnimationCore::FBoneWeights(int32 r, int32 s, const FVector3f& P)> WeightFn,
		TFunctionRef<bool(int32 r, int32 s, float ZFrac, float Ang)> SkipQuadFn = [](int32, int32, float, float) { return false; })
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
			const float ZFracMid = (static_cast<float>(r) + 0.5f) / static_cast<float>(FMath::Max(Rings, 1));
			for (int32 s = 0; s < Segs; ++s)
			{
				const float AngMid = (2.0f * PI * (static_cast<float>(s) + 0.5f)) / static_cast<float>(Segs);
				if (SkipQuadFn(r, s, ZFracMid, AngMid))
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

		Mesh->CreateMeshDescription(0, MoveTemp(MD));
		Mesh->CommitMeshDescription(0);
		Mesh->Build();
		FAssetCompilingManager::Get().FinishAllCompilation();
		return Mesh;
	}

	static TStrongObjectPtr<UAnimSequence> BuildForwardLeanAndStandUpAnim(USkeleton* Skel, const FString& Name, float PeakLeanDeg)
	{
		TStrongObjectPtr<UAnimSequence> Anim(NewObject<UAnimSequence>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UAnimSequence::StaticClass(), FName(*Name)),
			RF_Transient));
		Anim->SetSkeleton(Skel);

		IAnimationDataController& Ctrl = Anim->GetController();
		Ctrl.OpenBracket(FText::FromString(TEXT("BuildWave10ForwardLeanAnim")));
		Ctrl.InitializeModel();
		Ctrl.SetFrameRate(FFrameRate(30, 1));
		constexpr int32 NumFrames = 36; // 1.2 sec
		Ctrl.SetNumberOfFrames(FFrameNumber(NumFrames));

		const FReferenceSkeleton& Ref = Skel->GetReferenceSkeleton();
		const int32 Spine3Idx = Ref.FindBoneIndex(TEXT("spine_03"));
		const int32 Spine4Idx = Ref.FindBoneIndex(TEXT("spine_04"));
		const FTransform Spine3Ref = Ref.GetRefBonePose()[Spine3Idx];
		const FTransform Spine4Ref = Ref.GetRefBonePose()[Spine4Idx];

		auto AddTrack = [&](FName BoneName, const FTransform& RefT, float PitchScale, float YawTwistDeg)
		{
			TArray<FVector3f> Pos;
			TArray<FQuat4f> Rot;
			TArray<FVector3f> Scale;
			Pos.Reserve(NumFrames + 1);
			Rot.Reserve(NumFrames + 1);
			Scale.Reserve(NumFrames + 1);
			for (int32 f = 0; f <= NumFrames; ++f)
			{
				const float Alpha = static_cast<float>(f) / static_cast<float>(NumFrames);
				// Smooth bell curve: 0 -> PeakLeanDeg at t=0.5 -> 0 upright at t=1.0
				const float LeanFrac = FMath::Sin(PI * Alpha);
				const float PitchRad = FMath::DegreesToRadians(PeakLeanDeg * PitchScale * LeanFrac);
				const float TwistRad = FMath::DegreesToRadians(YawTwistDeg * LeanFrac);
				// Rotate around +X by -PitchRad so local +Z pitches toward +Y (anterior forward lean)
				const FQuat PitchQ(FVector(1.0, 0.0, 0.0), -PitchRad);
				const FQuat TwistQ(FVector(0.0, 0.0, 1.0), TwistRad);
				const FQuat Q = (PitchQ * TwistQ * RefT.GetRotation()).GetNormalized();
				Pos.Add(FVector3f(RefT.GetLocation()));
				Rot.Add(FQuat4f(Q));
				Scale.Add(FVector3f(RefT.GetScale3D()));
			}
			Ctrl.AddBoneCurve(BoneName);
			Ctrl.SetBoneTrackKeys(BoneName, Pos, Rot, Scale);
		};

		AddTrack(TEXT("spine_03"), Spine3Ref, 0.55f, 8.0f);
		AddTrack(TEXT("spine_04"), Spine4Ref, 0.45f, 10.0f);
		Ctrl.NotifyPopulated();
		Ctrl.CloseBracket();
		return Anim;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAgentDataOpticsWave10OpticsTest,
	"AgentDataOptics.Wave10.MorphologyClinicalPoseDeltaApertureAndOpenNeckline",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAgentDataOpticsWave10OpticsTest::RunTest(const FString& Parameters)
{
	using namespace ADOWave10TestInternal;

	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	TestNotNull(TEXT("UAgentDataOpticsSubsystem available"), Sub);
	if (!Sub) return false;

	const FString TempDir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("ADO_Wave10Tests"));
	IFileManager::Get().MakeDirectory(*TempDir, true);
	ON_SCOPE_EXIT
	{
		IFileManager::Get().DeleteDirectory(*TempDir, false, true);
	};

	FPreviewScene Scene(FPreviewScene::ConstructionValues().SetTransactional(false));
	UWorld* TestWorld = Scene.GetWorld();
	TestNotNull(TEXT("PreviewScene UWorld valid"), TestWorld);
	if (!TestWorld) return false;

	TStrongObjectPtr<UMaterial> SkinMat = BuildWave10Material(TEXT("W10_SkinMat"), FLinearColor(0.55f, 0.34f, 0.25f));
	TStrongObjectPtr<UMaterial> ClothMat = BuildWave10Material(TEXT("W10_ClothMat"), FLinearColor(0.20f, 0.26f, 0.46f));
	TStrongObjectPtr<USkeleton> Skel = BuildWave10HumanoidSkeleton(TEXT("W10_Skel"));

	// ============================================================================================================
	// 1. MORPHOLOGY CLINICAL METRICS: UP/(UP+LP), UpperPoleShelfBulgeMm, BaseFootprintWidthCm, SidewinderReach, Per-Breast mL
	// ============================================================================================================
	{
		// Natural teardrop: fuller lower pole, gentle upper pole, wide anatomical sidewinder base
		TStrongObjectPtr<UStaticMesh> NaturalMesh = BuildWave10TorsoStaticMesh(
			TEXT("W10_NaturalTeardrop"), SkinMat.Get(),
			/*ApexCenterZCm=*/122.0f, /*ApexProjCm=*/6.2f, /*LatCenterCm=*/7.6f,
			/*LatSigmaCm=*/4.4f, /*UpperSigmaCm=*/4.2f, /*LowerSigmaCm=*/5.8f,
			/*UpperShelfExtraBulgeCm=*/0.0f);

		// Artificial implant shelf + narrow tube footprint: bloated convex upper-pole shelf & tight lateral sigma
		TStrongObjectPtr<UStaticMesh> ImplantNarrowMesh = BuildWave10TorsoStaticMesh(
			TEXT("W10_ImplantShelfNarrow"), SkinMat.Get(),
			/*ApexCenterZCm=*/122.0f, /*ApexProjCm=*/6.2f, /*LatCenterCm=*/6.0f,
			/*LatSigmaCm=*/2.7f, /*UpperSigmaCm=*/6.8f, /*LowerSigmaCm=*/4.0f,
			/*UpperShelfExtraBulgeCm=*/3.5f);

		const FADOMorphologyOpticsReport RepNat = Sub->AuditAnatomicalCrossSectionsAndContinuumOptics(
			NaturalMesh.Get(), 0, -1000.0f, TEXT(""), 45.0f, 35.0f, 35.0f, 60.0f, 4.0f, TEXT(""), 256,
			/*MaxAllowedUpperPoleFraction=*/0.56f, /*MaxAllowedUpperPoleShelfBulgeMm=*/13.0f);

		const FADOMorphologyOpticsReport RepImp = Sub->AuditAnatomicalCrossSectionsAndContinuumOptics(
			ImplantNarrowMesh.Get(), 0, -1000.0f, TEXT(""), 45.0f, 35.0f, 35.0f, 60.0f, 4.0f, TEXT(""), 256,
			/*MaxAllowedUpperPoleFraction=*/0.56f, /*MaxAllowedUpperPoleShelfBulgeMm=*/13.0f);

		TestTrue(FString::Printf(TEXT("1a Per-breast mL populated (L=%.1f R=%.1f Mean=%.1f Tot=%.1f)"),
			RepNat.LeftMoundVolumeMl, RepNat.RightMoundVolumeMl, RepNat.MeanSingleMoundVolumeMl, RepNat.TotalMoundVolumeMl),
			RepNat.LeftMoundVolumeMl > 50.0f &&
			RepNat.RightMoundVolumeMl > 50.0f &&
			FMath::IsNearlyEqual(RepNat.MeanSingleMoundVolumeMl, 0.5f * (RepNat.LeftMoundVolumeMl + RepNat.RightMoundVolumeMl), 0.5f) &&
			FMath::IsNearlyEqual(RepNat.TotalMoundVolumeMl, RepNat.LeftMoundVolumeMl + RepNat.RightMoundVolumeMl, 1.0f));

		TestTrue(FString::Printf(TEXT("1b Natural teardrop UP:LP (%.3f) & shelf bulge (%.1f mm) < Implant shelf (UP:LP=%.3f bulge=%.1f mm)"),
			RepNat.UpperPoleFraction, RepNat.UpperPoleShelfBulgeMm, RepImp.UpperPoleFraction, RepImp.UpperPoleShelfBulgeMm),
			RepNat.UpperPoleFraction > 0.25f && RepNat.UpperPoleFraction < 0.54f &&
			RepImp.UpperPoleFraction > RepNat.UpperPoleFraction + 0.08f &&
			RepImp.UpperPoleShelfBulgeMm > RepNat.UpperPoleShelfBulgeMm + 4.0f);

		TestFalse(TEXT("1c Natural teardrop does NOT trip MORPH_UPPER_POLE_IMPLANT_SHELF_RATIO"),
			RepNat.FailureCodes.Contains(TEXT("MORPH_UPPER_POLE_IMPLANT_SHELF_RATIO")));
		TestTrue(FString::Printf(TEXT("1d Implant shelf trips MORPH_UPPER_POLE_IMPLANT_SHELF_RATIO (codes=%d primary=%s)"),
			RepImp.FailureCodes.Num(), *RepImp.FailureCode),
			!RepImp.bPassed && RepImp.FailureCodes.Contains(TEXT("MORPH_UPPER_POLE_IMPLANT_SHELF_RATIO")));

		TestTrue(FString::Printf(TEXT("1e Wide sidewinder BaseFootprint (%.2f cm) & Reach (%.3f) > Narrow tube (%.2f cm / %.3f)"),
			RepNat.BaseFootprintWidthCm, RepNat.LateralSidewinderReachRatio, RepImp.BaseFootprintWidthCm, RepImp.LateralSidewinderReachRatio),
			RepNat.BaseFootprintWidthCm > RepImp.BaseFootprintWidthCm + 1.5f &&
			RepNat.LateralSidewinderReachRatio > RepImp.LateralSidewinderReachRatio + 0.08f);

		TSharedPtr<FJsonObject> JNat;
		TestTrue(TEXT("1f Morphology SummaryJson includes Wave 10 clinical keys"),
			IsValidJsonObj(RepNat.SummaryJson, JNat) &&
			JNat->HasField(TEXT("leftMoundVolumeMl")) &&
			JNat->HasField(TEXT("meanSingleMoundVolumeMl")) &&
			JNat->HasField(TEXT("upperPoleFraction")) &&
			JNat->HasField(TEXT("upperPoleShelfBulgeMm")) &&
			JNat->HasField(TEXT("baseFootprintWidthCm")) &&
			JNat->HasField(TEXT("lateralSidewinderReachRatio")));
	}

	// ============================================================================================================
	// 2. 1G POSE-DELTA BIOMECHANICS: Pure-Math Landmarks + Live Arms-Invariant Two-Mesh UStaticMesh Audit
	// ============================================================================================================
	{
		ADO_NS::FAnatomicalPoseStateLandmarks NeutralLM;
		NeutralLM.bValid = true;
		NeutralLM.LeftApexLocalCm = FVector(7.5, 15.0, 122.0);
		NeutralLM.RightApexLocalCm = FVector(-7.5, 15.0, 122.0);
		NeutralLM.LeftImfElevCm = 115.0f;
		NeutralLM.RightImfElevCm = 115.0f;
		NeutralLM.MeanUpperPoleArcCm = 10.0f;

		// 2a. Clean ArmsOverhead: +22 mm lift, +6 mm outward lateral, +4 mm anterior, +12% upper-pole stretch
		ADO_NS::FAnatomicalPoseStateLandmarks OverheadLM = NeutralLM;
		OverheadLM.LeftApexLocalCm = FVector(8.1, 15.4, 124.2);
		OverheadLM.RightApexLocalCm = FVector(-8.1, 15.4, 124.2);
		OverheadLM.LeftImfElevCm = 116.2f;
		OverheadLM.RightImfElevCm = 116.2f;
		OverheadLM.MeanUpperPoleArcCm = 11.2f;
		OverheadLM.ArmElevationDeg = 140.0f;

		ADO_NS::FAnatomicalPoseDeltaConfig PDCfg;
		PDCfg.MinExpectedApexShiftMm = 5.0f;
		PDCfg.MaxAllowedApexShiftMm = 180.0f;
		PDCfg.MaxAllowedBilateralAsymmetryMm = 25.0f;

		const ADO_NS::FAnatomicalPoseDeltaReport RepClean = ADO_NS::EvaluateAnatomicalPoseDeltaFromLandmarks(NeutralLM, OverheadLM, PDCfg);
		TestTrue(FString::Printf(TEXT("2a Clean pose-delta PASS (lift=%.1fmm lat=%.1fmm stretch=%.2f)"),
			RepClean.MeanApexLiftMm, RepClean.MeanApexLateralShiftMm, RepClean.UpperPoleStretchRatio),
			RepClean.bPassed &&
			FMath::IsNearlyEqual(RepClean.MeanApexLiftMm, 22.0f, 0.05f) &&
			FMath::IsNearlyEqual(RepClean.MeanApexLateralShiftMm, 6.0f, 0.05f) &&
			FMath::IsNearlyEqual(RepClean.MeanApexAnteriorPendulationMm, 4.0f, 0.05f) &&
			FMath::IsNearlyEqual(RepClean.MeanImfVerticalShiftMm, 12.0f, 0.05f) &&
			FMath::IsNearlyEqual(RepClean.UpperPoleStretchRatio, 1.12f, 0.01f));

		// 2b. Frozen rigid tissue
		const ADO_NS::FAnatomicalPoseDeltaReport RepFrozen = ADO_NS::EvaluateAnatomicalPoseDeltaFromLandmarks(NeutralLM, NeutralLM, PDCfg);
		TestTrue(TEXT("2b Frozen rigid tissue fails POSE_DELTA_FROZEN_RIGID_TISSUE"),
			!RepFrozen.bPassed && RepFrozen.FailureCode == TEXT("POSE_DELTA_FROZEN_RIGID_TISSUE"));

		// 2c. Excessive tissue explosion
		ADO_NS::FAnatomicalPoseStateLandmarks ExplodedLM = NeutralLM;
		ExplodedLM.LeftApexLocalCm.Z += 24.0;
		ExplodedLM.RightApexLocalCm.Z += 24.0;
		const ADO_NS::FAnatomicalPoseDeltaReport RepExplode = ADO_NS::EvaluateAnatomicalPoseDeltaFromLandmarks(NeutralLM, ExplodedLM, PDCfg);
		TestTrue(TEXT("2c Exploded tissue fails POSE_DELTA_EXCESSIVE_TISSUE_EXPLOSION"),
			!RepExplode.bPassed && RepExplode.FailureCode == TEXT("POSE_DELTA_EXCESSIVE_TISSUE_EXPLOSION"));

		// 2d. Bilateral asymmetry
		ADO_NS::FAnatomicalPoseStateLandmarks AsymLM = NeutralLM;
		AsymLM.LeftApexLocalCm.Z += 4.5;  // 45 mm
		AsymLM.RightApexLocalCm.Z += 0.5; // 5 mm -> 40 mm asymmetry > 25 mm
		const ADO_NS::FAnatomicalPoseDeltaReport RepAsym = ADO_NS::EvaluateAnatomicalPoseDeltaFromLandmarks(NeutralLM, AsymLM, PDCfg);
		TestTrue(TEXT("2d Bilateral asymmetry fails POSE_DELTA_BILATERAL_ASYMMETRY"),
			!RepAsym.bPassed && RepAsym.FailureCode == TEXT("POSE_DELTA_BILATERAL_ASYMMETRY"));

		// 2e. Live Two-Mesh UStaticMesh comparison with raised overhead arms (+46 cm taller overall Z, testing midline Z-band invariance!)
		TStrongObjectPtr<UStaticMesh> ScanNeutral = BuildWave10TorsoStaticMesh(
			TEXT("W10_ScanNeutral"), SkinMat.Get(),
			121.0f, 5.4f, 7.4f, 4.0f, 4.5f, 5.0f, 0.0f, /*bAddRaisedOverheadArms=*/false);
		TStrongObjectPtr<UStaticMesh> ScanPosed = BuildWave10TorsoStaticMesh(
			TEXT("W10_ScanPosedOverhead"), SkinMat.Get(),
			123.0f, 7.9f, 7.4f, 4.0f, 4.5f, 5.0f, 0.0f, /*bAddRaisedOverheadArms=*/true);

		const FString PoseDeltaPng = FPaths::Combine(TempDir, TEXT("w10_pose_delta.png"));
		const FADOAnatomicalPoseDeltaReport RepTwoMesh = Sub->AuditAnatomicalPoseDeltaOptics(
			ScanNeutral.Get(), ScanPosed.Get(), nullptr, 0, TEXT("TwoMesh"),
			0.0f, -1.0f, 140.0f, 5.0f, 180.0f, 25.0f, true, PoseDeltaPng, 256);

		TSharedPtr<FJsonObject> JPd;
		TestTrue(FString::Printf(TEXT("2e Live Two-Mesh ArmsOverhead pose-delta PASS (lift=%.1fmm pend=%.1fmm asym=%.1fmm code=%s)"),
			RepTwoMesh.MeanApexLiftMm, RepTwoMesh.MeanApexAnteriorPendulationMm, RepTwoMesh.BilateralApexShiftAsymmetryMm, *RepTwoMesh.FailureCode),
			RepTwoMesh.bPassed &&
			RepTwoMesh.MeanApexLiftMm >= 16.0f && RepTwoMesh.MeanApexLiftMm <= 24.0f &&
			RepTwoMesh.MeanApexAnteriorPendulationMm >= 21.0f && RepTwoMesh.MeanApexAnteriorPendulationMm <= 29.0f &&
			RepTwoMesh.BilateralApexShiftAsymmetryMm < 4.0f &&
			IFileManager::Get().FileSize(*PoseDeltaPng) > 1024 &&
			IsValidJsonObj(RepTwoMesh.SummaryJson, JPd) && JPd->HasField(TEXT("meanApexLiftMm")));

		// 2f. Null input fails closed
		const FADOAnatomicalPoseDeltaReport RepNull = Sub->AuditAnatomicalPoseDeltaOptics(nullptr);
		TestTrue(TEXT("2f Null input fails closed with POSE_DELTA_INVALID_INPUT"),
			!RepNull.bPassed && RepNull.FailureCode == TEXT("POSE_DELTA_INVALID_INPUT"));
	}

	// ============================================================================================================
	// 3. APERTURE-AWARE PP_STERNUMBRIDGE AUDIT (Closed Tunic PASS vs Low-Cut Scoop Top FAIL)
	// ============================================================================================================
	{
		const FReferenceSkeleton& Ref = Skel->GetReferenceSkeleton();
		const int32 PelvisIdx = Ref.FindBoneIndex(TEXT("pelvis"));
		const int32 Spine3Idx = Ref.FindBoneIndex(TEXT("spine_03"));
		const int32 Spine4Idx = Ref.FindBoneIndex(TEXT("spine_04"));
		const int32 NeckIdx = Ref.FindBoneIndex(TEXT("neck_01"));
		const int32 BreastLIdx = Ref.FindBoneIndex(TEXT("pp_LeftBreast"));
		const int32 BreastRIdx = Ref.FindBoneIndex(TEXT("pp_RightBreast"));

		auto BodyPosFn = [](int32, int32, float ZF, float Ang) -> FVector3f
		{
			const float Z = FMath::Lerp(85.0f, 138.0f, ZF);
			const float X = 13.5f * FMath::Cos(Ang);
			float Y = 9.2f * FMath::Sin(Ang);
			if (Y > 0.0f && Z >= 112.0f && Z <= 132.0f)
			{
				const float ML = FMath::Exp(-0.5f * (FMath::Square((X - 7.5f) / 3.8f) + FMath::Square((Z - 122.0f) / 4.2f)));
				const float MR = FMath::Exp(-0.5f * (FMath::Square((X + 7.5f) / 3.8f) + FMath::Square((Z - 122.0f) / 4.2f)));
				Y += 5.5f * FMath::Max(ML, MR);
			}
			return FVector3f(X, Y, Z);
		};
		auto BodyWeightFn = [&](int32, int32, const FVector3f& P)
		{
			if (P.Y > 9.5f && P.Z >= 115.0f && P.Z <= 129.0f && FMath::Abs(P.X) >= 2.5f)
			{
				const int32 BB = (P.X >= 0.0f) ? BreastLIdx : BreastRIdx;
				return UE::AnimationCore::FBoneWeights::Create({
					UE::AnimationCore::FBoneWeight(Spine4Idx, 0.65f),
					UE::AnimationCore::FBoneWeight(BB, 0.35f)
				});
			}
			const int32 B = (P.Z >= 134.0f) ? NeckIdx : ((P.Z >= 116.0f) ? Spine4Idx : ((P.Z >= 104.0f) ? Spine3Idx : PelvisIdx));
			return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(B, 1.0f) });
		};

		TStrongObjectPtr<USkeletalMesh> BodyMesh = BuildWave10SkelTubeMesh(
			TEXT("W10_BodyForBridge"), Skel.Get(), SkinMat.Get(), 30, 36, BodyPosFn, BodyWeightFn);

		// Closed tunic: full tube up to Z = 135 cm all around (above sternum bridge top Z = 131 cm)
		auto GarmentPosFn = [&](int32 r, int32 s, float ZF, float Ang) -> FVector3f
		{
			const FVector3f B = BodyPosFn(r, s, ZF, Ang);
			const float Z = FMath::Lerp(88.0f, 135.5f, ZF);
			const float X = 14.3f * FMath::Cos(Ang);
			float Y = 10.0f * FMath::Sin(Ang);
			if (Y > 0.0f && Z >= 112.0f && Z <= 132.0f)
			{
				const float ML = FMath::Exp(-0.5f * (FMath::Square((X - 7.5f) / 4.2f) + FMath::Square((Z - 122.0f) / 4.6f)));
				const float MR = FMath::Exp(-0.5f * (FMath::Square((X + 7.5f) / 4.2f) + FMath::Square((Z - 122.0f) / 4.6f)));
				Y += 5.9f * FMath::Max(ML, MR);
			}
			(void)B;
			return FVector3f(X, Y, Z);
		};
		auto GarmentWeightFn = [&](int32, int32, const FVector3f& P)
		{
			const int32 B = (P.Z >= 116.0f) ? Spine4Idx : ((P.Z >= 104.0f) ? Spine3Idx : PelvisIdx);
			return UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(B, 1.0f) });
		};

		// Closed crew-neck tunic: realistic 3.5 cm front jugular collar dip below shoulder top (Z = 132 cm vs 135.5 cm)
		// Must NOT be classified as a low-cut aperture (Bugbot regression guard!).
		TStrongObjectPtr<USkeletalMesh> ClosedTunicMesh = BuildWave10SkelTubeMesh(
			TEXT("W10_ClosedCrewNeckTunic"), Skel.Get(), ClothMat.Get(), 28, 36, GarmentPosFn, GarmentWeightFn,
			[](int32, int32, float ZFracMid, float AngMid) -> bool
			{
				const float ZMid = FMath::Lerp(88.0f, 135.5f, ZFracMid);
				const float SinA = FMath::Sin(AngMid);
				const float XMid = 14.3f * FMath::Cos(AngMid);
				const float CrewRimZ = 132.0f + 3.5f * FMath::Square(FMath::Clamp(FMath::Abs(XMid) / 8.0f, 0.0f, 1.0f));
				return (SinA > 0.35f) && (FMath::Abs(XMid) < 8.0f) && (ZMid > CrewRimZ);
			});

		// Ultra-coarse closed garment (only 6 radial segments rotated by 30 deg so ZERO vertices land inside |X| <= 6 cm,
		// yet triangle edges cross X = 0): must NOT be misclassified as an open-front garment (Bugbot regression guard!).
		TStrongObjectPtr<USkeletalMesh> CoarseClosedMesh = BuildWave10SkelTubeMesh(
			TEXT("W10_CoarseClosedTunic"), Skel.Get(), ClothMat.Get(), 6, 6,
			[](int32, int32 s, float ZF, float) -> FVector3f
			{
				// Angles at 0, 60, 120, 180, 240, 300 deg -> X = +-14.3, +-7.15 cm (zero vertices inside |X| <= 6 cm!)
				const float RotAng = (2.0f * PI * static_cast<float>(s)) / 6.0f;
				const float Z = FMath::Lerp(88.0f, 135.5f, ZF);
				return FVector3f(14.3f * FMath::Cos(RotAng), 14.5f * FMath::Sin(RotAng), Z);
			},
			GarmentWeightFn);

		// Low-cut scoop top: identical shoulder height (Z = 135.5 cm) EXCEPT anterior-medial chest quads cut out above Z = 121.0 cm!
		TStrongObjectPtr<USkeletalMesh> LowCutTopMesh = BuildWave10SkelTubeMesh(
			TEXT("W10_LowCutScoopTop"), Skel.Get(), ClothMat.Get(), 28, 36, GarmentPosFn, GarmentWeightFn,
			[](int32, int32, float ZFracMid, float AngMid) -> bool
			{
				const float ZMid = FMath::Lerp(88.0f, 135.5f, ZFracMid);
				const float SinA = FMath::Sin(AngMid);
				const float CosA = FMath::Cos(AngMid);
				const float XMid = 14.3f * CosA;
				// Deep anterior U-scoop: cuts anterior quads (SinA > 0.25, |X| < 8.5 cm) above Z = 121.0 cm
				const float ScoopRimZ = 121.0f + 14.0f * FMath::Square(FMath::Clamp(FMath::Abs(XMid) / 9.0f, 0.0f, 1.0f));
				return (SinA > 0.25f) && (FMath::Abs(XMid) < 9.0f) && (ZMid > ScoopRimZ);
			});

		// Build UPhysicsAsset on spine_04 containing a fitted ribcage capsule + an anterior sternum bridge capsule
		// sitting in the cleavage valley (X = 0, Y = 11.4 cm — protruding ~2.2 cm ahead of sternum skin Y=9.2 cm,
		// inside the Y=14.7 cm breast mound convex hull, spanning Z = 120..131 cm in component space -> local Z = -2..+9 cm on spine_04 @ Z=122)
		TStrongObjectPtr<UPhysicsAsset> PA(NewObject<UPhysicsAsset>(GetTransientPackage(), NAME_None, RF_Transient));
		USkeletalBodySetup* Spine4Body = NewObject<USkeletalBodySetup>(PA.Get(), NAME_None, RF_Transient);
		Spine4Body->BoneName = TEXT("spine_04");
		{
			FKSphylElem TorsoCap;
			TorsoCap.Center = FVector(0.0, 0.0, 0.0);
			TorsoCap.Radius = 9.0f;
			TorsoCap.Length = 12.0f;
			Spine4Body->AggGeom.SphylElems.Add(TorsoCap);

			// Anterior-medial sternum concavity bridge protruding ahead of sternum skin up to component Z = 131.5 cm
			FKSphylElem SternumBridge;
			SternumBridge.Center = FVector(0.0, 10.6, 4.0); // local Z=+4 -> world Z=126; Length=6, Radius=2.2 -> top Z = 126 + 3 + 2.2 = 131.2 cm, front Y = 12.8 cm
			SternumBridge.Radius = 2.2f;
			SternumBridge.Length = 6.0f;
			Spine4Body->AggGeom.SphylElems.Add(SternumBridge);
		}
		PA->SkeletalBodySetups.Add(Spine4Body);
		PA->UpdateBodySetupIndexMap();

		const FADOPhysicsAssetOpticsReport RepClosed = Sub->AuditPhysicsAssetColliders(
			BodyMesh.Get(), PA.Get(), nullptr, nullptr, 0, 2, 15.0f, 80.0f, 50.0f, 50.0f,
			TEXT(""), 256, ClosedTunicMesh.Get(), 0.5f, /*MaxAllowedSternumBridgeAboveApertureMm=*/5.0f);

		const FADOPhysicsAssetOpticsReport RepCoarse = Sub->AuditPhysicsAssetColliders(
			BodyMesh.Get(), PA.Get(), nullptr, nullptr, 0, 2, 15.0f, 80.0f, 50.0f, 50.0f,
			TEXT(""), 256, CoarseClosedMesh.Get(), 0.5f, /*MaxAllowedSternumBridgeAboveApertureMm=*/5.0f);

		const FADOPhysicsAssetOpticsReport RepLowCut = Sub->AuditPhysicsAssetColliders(
			BodyMesh.Get(), PA.Get(), nullptr, nullptr, 0, 2, 15.0f, 80.0f, 50.0f, 50.0f,
			TEXT(""), 256, LowCutTopMesh.Get(), 0.5f, /*MaxAllowedSternumBridgeAboveApertureMm=*/5.0f);

		TestTrue(FString::Printf(TEXT("3a Closed crew-neck tunic (3.5cm dip) NOT classified as low-cut & exempts bridge (detAp=%d exempt=%d exposedPrims=%d code=%s)"),
			RepClosed.bDetectedAnteriorNecklineAperture ? 1 : 0, RepClosed.ConcavityBridgeExemptSampleCount,
			RepClosed.SternumBridgeExposedPrimitiveCount, *RepClosed.FailureCode),
			!RepClosed.bDetectedAnteriorNecklineAperture &&
			RepClosed.ConcavityBridgeExemptSampleCount > 0 &&
			RepClosed.SternumBridgeExposedPrimitiveCount == 0 &&
			!RepClosed.FailureCodes.Contains(TEXT("COLLIDER_STERNUM_BRIDGE_EXPOSED_ABOVE_APERTURE")));

		TestTrue(FString::Printf(TEXT("3a2 Coarse closed tunic (zero vertices inside sternum corridor) NOT misclassified as open-front (detAp=%d apZ=%.1fcm exposedPrims=%d)"),
			RepCoarse.bDetectedAnteriorNecklineAperture ? 1 : 0, RepCoarse.DetectedAnteriorNecklineApertureZCm,
			RepCoarse.SternumBridgeExposedPrimitiveCount),
			!RepCoarse.bDetectedAnteriorNecklineAperture &&
			RepCoarse.SternumBridgeExposedPrimitiveCount == 0 &&
			!RepCoarse.FailureCodes.Contains(TEXT("COLLIDER_STERNUM_BRIDGE_EXPOSED_ABOVE_APERTURE")));

		TSharedPtr<FJsonObject> JLow;
		TestTrue(FString::Printf(TEXT("3b Low-cut scoop top flags COLLIDER_STERNUM_BRIDGE_EXPOSED_ABOVE_APERTURE (detAp=%d apZ=%.1fcm exposedMm=%.1f prims=%d code=%s)"),
			RepLowCut.bDetectedAnteriorNecklineAperture ? 1 : 0, RepLowCut.DetectedAnteriorNecklineApertureZCm,
			RepLowCut.SternumBridgeExposedAboveApertureMm, RepLowCut.SternumBridgeExposedPrimitiveCount, *RepLowCut.FailureCode),
			!RepLowCut.bPassed &&
			RepLowCut.bDetectedAnteriorNecklineAperture &&
			RepLowCut.DetectedAnteriorNecklineApertureZCm >= 119.0f && RepLowCut.DetectedAnteriorNecklineApertureZCm <= 125.5f &&
			RepLowCut.SternumBridgeExposedAboveApertureMm > 40.0f &&
			RepLowCut.SternumBridgeExposedPrimitiveCount >= 1 &&
			RepLowCut.FailureCodes.Contains(TEXT("COLLIDER_STERNUM_BRIDGE_EXPOSED_ABOVE_APERTURE")) &&
			IsValidJsonObj(RepLowCut.SummaryJson, JLow) &&
			JLow->HasField(TEXT("sternumBridgeExposedAboveApertureMm")));

		// 3c. Bugbot regression guard: subtle +5 mm sternum bridge (< 0.5 * MaxAllowedProtrusionMm = 15 mm when limit=30 mm)
		// MUST STILL trigger COLLIDER_STERNUM_BRIDGE_EXPOSED_ABOVE_APERTURE while flush/recessed TorsoCap stays clean!
		{
			TStrongObjectPtr<UPhysicsAsset> SubtlePA(NewObject<UPhysicsAsset>(GetTransientPackage(), NAME_None, RF_Transient));
			USkeletalBodySetup* S4 = NewObject<USkeletalBodySetup>(SubtlePA.Get(), NAME_None, RF_Transient);
			S4->BoneName = TEXT("spine_04");
			FKSphylElem TorsoCap;
			TorsoCap.Center = FVector(0.0, 0.0, 0.0);
			TorsoCap.Radius = 9.0f;
			TorsoCap.Length = 12.0f;
			S4->AggGeom.SphylElems.Add(TorsoCap);

			FKSphylElem SubtleBridge;
			SubtleBridge.Center = FVector(0.0, 8.7, 4.0); // front Y = 9.7 cm -> only +5.0 mm proud of sternum skin (Y = 9.2 cm)!
			SubtleBridge.Radius = 1.0f;
			SubtleBridge.Length = 6.0f;
			S4->AggGeom.SphylElems.Add(SubtleBridge);
			SubtlePA->SkeletalBodySetups.Add(S4);
			SubtlePA->UpdateBodySetupIndexMap();

			const FADOPhysicsAssetOpticsReport RepSubtle = Sub->AuditPhysicsAssetColliders(
				BodyMesh.Get(), SubtlePA.Get(), nullptr, nullptr, 0, 2, /*MaxAllowedProtrusionMm=*/30.0f, 80.0f, 50.0f, 50.0f,
				TEXT(""), 256, LowCutTopMesh.Get(), 0.5f, /*MaxAllowedSternumBridgeAboveApertureMm=*/5.0f);
			TestTrue(FString::Printf(TEXT("3c Subtle +5mm sternum bridge caught even below 0.5*MaxProtrusion=15mm (expMm=%.1f prims=%d code=%s)"),
				RepSubtle.SternumBridgeExposedAboveApertureMm, RepSubtle.SternumBridgeExposedPrimitiveCount, *RepSubtle.FailureCode),
				!RepSubtle.bPassed &&
				RepSubtle.bDetectedAnteriorNecklineAperture &&
				RepSubtle.SternumBridgeExposedPrimitiveCount == 1 &&
				RepSubtle.SternumBridgeExposedAboveApertureMm > 15.0f &&
				RepSubtle.FailureCodes.Contains(TEXT("COLLIDER_STERNUM_BRIDGE_EXPOSED_ABOVE_APERTURE")));

			// 3c2. Adversarial regression guard: a normal skin-fitted convex upper-chest/manubrium capsule sitting
			// +3.2 mm proud of convex skin (above the breast mounds, Z = 132..135 cm, NOT inside any cleavage concavity!)
			// must NEVER false-fire COLLIDER_STERNUM_BRIDGE_EXPOSED_ABOVE_APERTURE!
			TStrongObjectPtr<UPhysicsAsset> ConvexUpperPA(NewObject<UPhysicsAsset>(GetTransientPackage(), NAME_None, RF_Transient));
			USkeletalBodySetup* S4Cvx = NewObject<USkeletalBodySetup>(ConvexUpperPA.Get(), NAME_None, RF_Transient);
			S4Cvx->BoneName = TEXT("spine_04");
			FKSphylElem UpperRibCap;
			UpperRibCap.Center = FVector(0.0, 0.0, 12.0); // world Z = 134 cm (convex upper manubrium above breast mounds)
			UpperRibCap.Radius = 9.52f; // +3.2 mm proud of Y = 9.2 cm convex skin -> strictly outside SB.Hull2D!
			UpperRibCap.Length = 2.0f;
			S4Cvx->AggGeom.SphylElems.Add(UpperRibCap);
			ConvexUpperPA->SkeletalBodySetups.Add(S4Cvx);
			ConvexUpperPA->UpdateBodySetupIndexMap();

			const FADOPhysicsAssetOpticsReport RepConvexRib = Sub->AuditPhysicsAssetColliders(
				BodyMesh.Get(), ConvexUpperPA.Get(), nullptr, nullptr, 0, 2, /*MaxAllowedProtrusionMm=*/15.0f, 80.0f, 50.0f, 50.0f,
				TEXT(""), 256, LowCutTopMesh.Get(), 0.5f, /*MaxAllowedSternumBridgeAboveApertureMm=*/5.0f);
			TestTrue(FString::Printf(TEXT("3c2 Convex upper-chest +3.2mm ribcage capsule does NOT false-fire aperture bridge (exposedPrims=%d expMm=%.1f code=%s)"),
				RepConvexRib.SternumBridgeExposedPrimitiveCount, RepConvexRib.SternumBridgeExposedAboveApertureMm, *RepConvexRib.FailureCode),
				RepConvexRib.bDetectedAnteriorNecklineAperture &&
				RepConvexRib.SternumBridgeExposedPrimitiveCount == 0 &&
				!RepConvexRib.FailureCodes.Contains(TEXT("COLLIDER_STERNUM_BRIDGE_EXPOSED_ABOVE_APERTURE")));
		}

		// 3d. Bugbot regression guard: SyntheticArmsOverhead preserves live non-bind pose (paused 46-deg forward lean)
		// instead of snapping back to RefPose (which previously fabricated huge torso-pitch & breast-shift deltas!).
		{
			TStrongObjectPtr<UAnimSequence> PausedLeanAnim = BuildForwardLeanAndStandUpAnim(Skel.Get(), TEXT("W10_PausedLeanNonBind"), 46.0f);
			AActor* NonBindActor = TestWorld->SpawnActor<AActor>();
			USkeletalMeshComponent* NonBindBody = NewObject<USkeletalMeshComponent>(NonBindActor, TEXT("NonBindBody"));
			NonBindBody->SetSkeletalMeshAsset(BodyMesh.Get());
			NonBindActor->SetRootComponent(NonBindBody);
			NonBindBody->RegisterComponent();
			NonBindBody->SetAnimationMode(EAnimationMode::AnimationSingleNode);
			NonBindBody->InitAnim(true);
			NonBindBody->SetAnimation(PausedLeanAnim.Get());
			NonBindBody->SetPosition(0.6f, false); // Peak 46-deg forward lean + 18-deg twist!
			NonBindBody->Stop();
			NonBindBody->TickAnimation(0.0f, false);
			NonBindBody->RefreshBoneTransforms();
			NonBindBody->FinalizeBoneTransform();

			const int32 Spine4IdxLocal = BodyMesh->GetRefSkeleton().FindBoneIndex(TEXT("spine_04"));
			const FVector PreSpine4Loc = (Spine4IdxLocal != INDEX_NONE && NonBindBody->GetComponentSpaceTransforms().IsValidIndex(Spine4IdxLocal))
				? NonBindBody->GetComponentSpaceTransforms()[Spine4IdxLocal].GetLocation() : FVector::ZeroVector;

			const FADOAnatomicalPoseDeltaReport RepLiveSyn = Sub->AuditAnatomicalPoseDeltaOptics(
				NonBindBody, nullptr, nullptr, 0, TEXT("Auto"), 0.0f, -1.0f, 140.0f,
				/*MinExpectedApexShiftMm=*/8.0f, 180.0f, 25.0f, true);
			const FVector PostSpine4Loc = (Spine4IdxLocal != INDEX_NONE && NonBindBody->GetComponentSpaceTransforms().IsValidIndex(Spine4IdxLocal))
				? NonBindBody->GetComponentSpaceTransforms()[Spine4IdxLocal].GetLocation() : FVector::ZeroVector;

			TestTrue(FString::Printf(TEXT("3d SyntheticArmsOverhead preserves live non-bind lean pose & restores on exit (mode=%s pitchDelta=%.1fdeg shift=%.2fmm code=%s restoreErr=%.3fcm)"),
				*RepLiveSyn.AppliedPoseDeltaMode, RepLiveSyn.DetectedTorsoPitchDeltaDeg, RepLiveSyn.MeanApexTotalShiftMm,
				*RepLiveSyn.FailureCode, FVector::Dist(PreSpine4Loc, PostSpine4Loc)),
				RepLiveSyn.AppliedPoseDeltaMode == TEXT("SyntheticArmsOverhead") &&
				!RepLiveSyn.bPassed &&
				RepLiveSyn.FailureCode == TEXT("POSE_DELTA_FROZEN_RIGID_TISSUE") &&
				FMath::Abs(RepLiveSyn.DetectedTorsoPitchDeltaDeg) < 3.0f &&
				RepLiveSyn.MeanApexTotalShiftMm < 3.0f &&
				FVector::Dist(PreSpine4Loc, PostSpine4Loc) < 0.05);
		}

		// ============================================================================================================
		// 4. OPEN-NECKLINE FORWARD-LEAN & RIM-GLIDE OPTICS (Pure-Math + Live Skeletal Animation)
		// ============================================================================================================
		{
			auto MakeCleanSequence = []()
			{
				TArray<ADO_NS::FNecklineCheckpointSample> Samps;
				constexpr int32 N = 10;
				for (int32 i = 0; i < N; ++i)
				{
					const float A = static_cast<float>(i) / static_cast<float>(N - 1);
					const float Lean = FMath::Sin(PI * A);
					ADO_NS::FNecklineCheckpointSample S;
					S.TimeSec = A * 1.2f;
					S.TorsoPitchFromUpDeg = 46.0f * Lean;
					S.bTorsoFacingDown = true;
					S.TorsoAxialTwistDeg = 16.0f * Lean;
					S.ShoulderSaddleGapP90Mm = 6.5f + 1.5f * Lean;
					S.AnteriorNecklineGapeMm = 24.0f * Lean;
					S.LeftRimToApexMarginMm = FMath::Lerp(22.0f, 1.5f, Lean); // smooth grazing at peak lean
					S.RightRimToApexMarginMm = FMath::Lerp(22.0f, 8.0f, Lean);
					S.RimSingleStepSnapMm = 4.0f;
					S.RimApexSnagKinkDeg = 28.0f;
					S.RimEdgeBreastPierceCount = 0;
					S.bAnySideGrazingApex = (Lean > 0.85f);
					S.bAnySideSlippedPastApex = false;
					Samps.Add(S);
				}
				return Samps;
			};

			auto FirstCode = [](const ADO_NS::FNecklineCheckResult& R) { return R.FailureCodes.Num() > 0 ? R.FailureCodes[0] : FString(TEXT("NONE")); };
			const ADO_NS::FNecklineCheckConfig OnCfg;

			// 4a. Clean loose low-cut top + grazing + stand-up recovery PASS
			const TArray<ADO_NS::FNecklineCheckpointSample> CleanSeq = MakeCleanSequence();
			const ADO_NS::FNecklineCheckResult OnClean = ADO_NS::EvaluateNecklineFromCheckpoints(CleanSeq, OnCfg);
			TestTrue(FString::Printf(TEXT("4a Clean open-neckline lean+gape PASS (gape=%.1fmm grazing=%d recov=%d code=%s)"),
				OnClean.PeakAnteriorNecklineGapeMm, OnClean.bDetectedApexGrazing ? 1 : 0, OnClean.bRecoveredCleanlyOnStandUp ? 1 : 0, *FirstCode(OnClean)),
				OnClean.bPassed && OnClean.bReachedForwardLeanPhase && OnClean.bReachedStandUpRecoveryPhase &&
				OnClean.bDetectedApexGrazing && OnClean.bRecoveredCleanlyOnStandUp && !OnClean.bHonestlyCaughtUnderBustOnStandUp);

			// 4b. Low-Cut Top Velma Rule: honest slip past apex + stays honestly caught under bust on stand-up (zero pierce/snap) -> PASS!
			TArray<ADO_NS::FNecklineCheckpointSample> HonestCatchSeq = MakeCleanSequence();
			for (int32 i = 4; i < HonestCatchSeq.Num(); ++i)
			{
				HonestCatchSeq[i].LeftRimToApexMarginMm = -14.0f;
				HonestCatchSeq[i].bAnySideSlippedPastApex = true;
			}
			const ADO_NS::FNecklineCheckResult OnHonest = ADO_NS::EvaluateNecklineFromCheckpoints(HonestCatchSeq, OnCfg);
			TestTrue(FString::Printf(TEXT("4b Honest slip+catch under bust on stand-up PASSES (slipped=%d caught=%d code=%s)"),
				OnHonest.bDetectedRimSlippedPastApex ? 1 : 0, OnHonest.bHonestlyCaughtUnderBustOnStandUp ? 1 : 0, *FirstCode(OnHonest)),
				OnHonest.bPassed && OnHonest.bDetectedRimSlippedPastApex &&
				OnHonest.bHonestlyCaughtUnderBustOnStandUp && !OnHonest.bRecoveredCleanlyOnStandUp);

			// 4c. Pinned anterior neckline rim refuses to gape under gravity
			TArray<ADO_NS::FNecklineCheckpointSample> PinnedSeq = MakeCleanSequence();
			for (auto& S : PinnedSeq) { S.AnteriorNecklineGapeMm = 1.2f; }
			const ADO_NS::FNecklineCheckResult OnPinned = ADO_NS::EvaluateNecklineFromCheckpoints(PinnedSeq, OnCfg);
			TestTrue(TEXT("4c Frozen pinned front neckline fails CLOTH_NOT_MOVING_FREELY"),
				!OnPinned.bPassed && FirstCode(OnPinned) == TEXT("CLOTH_NOT_MOVING_FREELY"));

			// 4d. Floating shoulder saddle
			TArray<ADO_NS::FNecklineCheckpointSample> FloatSaddleSeq = MakeCleanSequence();
			FloatSaddleSeq[2].ShoulderSaddleGapP90Mm = 26.0f;
			const ADO_NS::FNecklineCheckResult OnFloat = ADO_NS::EvaluateNecklineFromCheckpoints(FloatSaddleSeq, OnCfg);
			TestTrue(TEXT("4d Floating shoulder saddle fails GARMENT_FLOATING_SUPPORT_ZONE"),
				!OnFloat.bPassed && FirstCode(OnFloat) == TEXT("GARMENT_FLOATING_SUPPORT_ZONE"));

			// 4e. GPU deformer single-step teleport snap
			TArray<ADO_NS::FNecklineCheckpointSample> SnapSeq = MakeCleanSequence();
			SnapSeq[5].RimSingleStepSnapMm = 32.0f;
			const ADO_NS::FNecklineCheckResult OnSnap = ADO_NS::EvaluateNecklineFromCheckpoints(SnapSeq, OnCfg);
			TestTrue(TEXT("4e Deformer single-step teleport snap fails NECKLINE_RIM_DEFORMER_TELEPORT_SNAP"),
				!OnSnap.bPassed && FirstCode(OnSnap) == TEXT("NECKLINE_RIM_DEFORMER_TELEPORT_SNAP"));

			// 4f. Sharp 1D rim apex V-hook snag
			TArray<ADO_NS::FNecklineCheckpointSample> VHookSeq = MakeCleanSequence();
			VHookSeq[5].RimApexSnagKinkDeg = 98.0f;
			const ADO_NS::FNecklineCheckResult OnVHook = ADO_NS::EvaluateNecklineFromCheckpoints(VHookSeq, OnCfg);
			TestTrue(TEXT("4f Apex V-hook snag fails NECKLINE_RIM_APEX_VHOOK_SNAG"),
				!OnVHook.bPassed && FirstCode(OnVHook) == TEXT("NECKLINE_RIM_APEX_VHOOK_SNAG"));

			// 4g. 1D rim edge chord piercing breast triangle during forward lean
			TArray<ADO_NS::FNecklineCheckpointSample> PierceSeq = MakeCleanSequence();
			PierceSeq[4].RimEdgeBreastPierceCount = 3;
			PierceSeq[4].WorstRimEdgePierceDepthMm = 9.5f;
			const ADO_NS::FNecklineCheckResult OnPierce = ADO_NS::EvaluateNecklineFromCheckpoints(PierceSeq, OnCfg);
			TestTrue(TEXT("4g 1D rim edge pierce fails NECKLINE_RIM_BREAST_PHASE_THROUGH"),
				!OnPierce.bPassed && FirstCode(OnPierce) == TEXT("NECKLINE_RIM_BREAST_PHASE_THROUGH"));

			// 4h. Illegal stand-up phase-through (slips past apex during lean, then teleports/pierces back over breast on stand-up)
			TArray<ADO_NS::FNecklineCheckpointSample> IllegalStandUpSeq = MakeCleanSequence();
			IllegalStandUpSeq[4].LeftRimToApexMarginMm = -15.0f;
			IllegalStandUpSeq[4].bAnySideSlippedPastApex = true;
			IllegalStandUpSeq[5].LeftRimToApexMarginMm = -15.0f;
			IllegalStandUpSeq[5].bAnySideSlippedPastApex = true;
			IllegalStandUpSeq[6].LeftRimToApexMarginMm = -15.0f;
			IllegalStandUpSeq[6].bAnySideSlippedPastApex = true;
			IllegalStandUpSeq[7].LeftRimToApexMarginMm = 18.0f;
			IllegalStandUpSeq[7].RimSingleStepSnapMm = 28.0f; // teleports back across apex during stand-up!
			IllegalStandUpSeq[8].LeftRimToApexMarginMm = 20.0f;
			IllegalStandUpSeq[9].LeftRimToApexMarginMm = 20.0f;
			const ADO_NS::FNecklineCheckResult OnStandUp = ADO_NS::EvaluateNecklineFromCheckpoints(IllegalStandUpSeq, OnCfg);
			TestTrue(FString::Printf(TEXT("4h Illegal stand-up teleport fails NECKLINE_RIM_STANDUP_PHASE_THROUGH (code=%s)"), *FirstCode(OnStandUp)),
				!OnStandUp.bPassed && OnStandUp.FailureCodes.Contains(TEXT("NECKLINE_RIM_STANDUP_PHASE_THROUGH")));

			// 4i. Live skeletal component + forward-lean animation through UAgentDataOpticsSubsystem
			TStrongObjectPtr<UAnimSequence> LeanAnim = BuildForwardLeanAndStandUpAnim(Skel.Get(), TEXT("W10_DishwashingLean"), 46.0f);
			AActor* TestActor = TestWorld->SpawnActor<AActor>();
			USkeletalMeshComponent* BodyComp = NewObject<USkeletalMeshComponent>(TestActor, TEXT("Body"));
			BodyComp->SetSkeletalMeshAsset(BodyMesh.Get());
			TestActor->SetRootComponent(BodyComp);
			BodyComp->RegisterComponent();
			BodyComp->RefreshBoneTransforms();
			BodyComp->FinalizeBoneTransform();

			USkeletalMeshComponent* GarmentComp = NewObject<USkeletalMeshComponent>(TestActor, TEXT("LowCutTop"));
			GarmentComp->SetSkeletalMeshAsset(LowCutTopMesh.Get());
			GarmentComp->SetupAttachment(BodyComp);
			GarmentComp->SetLeaderPoseComponent(BodyComp);
			GarmentComp->RegisterComponent();
			GarmentComp->RefreshBoneTransforms();
			GarmentComp->FinalizeBoneTransform();

			const FString OpenNeckPng = FPaths::Combine(TempDir, TEXT("w10_open_neckline.png"));
			const FString StripPng = FPaths::Combine(TempDir, TEXT("w10_lean.png"));
			const FString NecklinePng = FPaths::Combine(TempDir, TEXT("w10_lean_neckline.png"));
			auto RunLean = [&](bool bCheckOpenNeckline)
			{
				return Sub->RunExtremePoseClothAndFloorOptics(
					BodyComp, GarmentComp, LeanAnim.Get(), 0, TEXT("fitted"), 0.05f, 60.0f, 8, false, 0.0f,
					55.0f, 6.0f, 22.0f, 35.0f, 15.0f, 45.0f, 60.0f, true, StripPng, 256,
					55.0f, 20.0f, 12.0f, 6, 20.0f, false, 60.0f, 1.0f, 2, bCheckOpenNeckline);
			};
			const FADOExtremePoseOpticsReport LiveRep = RunLean(true);
			const FADONecklineCheckResult& OnLive = LiveRep.Neckline;
			TSharedPtr<FJsonObject> JLive;
			TestTrue(FString::Printf(TEXT("4i Pose lens with the neckline check extracts the rim & catches a front rigid with the chest (rim=%d ant=%d shldr=%d pitch=%.1f gape=%.1f kink=%.1f pierce=%d; %s)"),
				OnLive.DetectedNecklineRimVertexCount, OnLive.AnteriorRimVertexCount, OnLive.ShoulderSaddleVertexCount,
				OnLive.PeakTorsoPitchFromUpDeg, OnLive.PeakAnteriorNecklineGapeMm, OnLive.PeakRimApexSnagKinkDeg, OnLive.PeakRimEdgeBreastPierceCount, *LiveRep.SummaryLog),
				OnLive.bEvaluated &&
				OnLive.DetectedNecklineRimVertexCount >= 6 &&
				OnLive.AnteriorRimVertexCount >= 3 &&
				OnLive.ShoulderSaddleVertexCount >= 2 &&
				OnLive.bReachedForwardLeanPhase &&
				OnLive.bReachedStandUpRecoveryPhase &&
				OnLive.PeakTorsoPitchFromUpDeg >= 36.0f &&
				OnLive.PeakRimEdgeBreastPierceCount == 0 &&
				OnLive.PeakRimApexSnagKinkDeg < 60.0f &&
				OnLive.PeakShoulderSaddleGapP90Mm <= 16.0f &&
				!OnLive.bPassed && !LiveRep.bPassed &&
				OnLive.FailureCodes.Contains(TEXT("CLOTH_NOT_MOVING_FREELY")) &&
				LiveRep.FailureCodes.Contains(TEXT("CLOTH_NOT_MOVING_FREELY")));
			TestTrue(TEXT("4i Says where: a not-moving entry with the nearest bone"), LiveRep.TopOffenders.ContainsByPredicate([](const FADOOpticsVertexOffender& O)
			{
				return O.IssueType == TEXT("CLOTH_NOT_MOVING") && !O.BoneName.IsEmpty();
			}));
			TestTrue(TEXT("4i Writes both pictures and a neckline JSON block"),
				IFileManager::Get().FileSize(*StripPng) > 1024 && IFileManager::Get().FileSize(*NecklinePng) > 1024 &&
				IsValidJsonObj(LiveRep.SummaryJson, JLive) && JLive->HasField(TEXT("neckline")));

			// 4j. Off by default: same clip, no neckline verdict
			const FADOExtremePoseOpticsReport OffRep = RunLean(false);
			TestTrue(TEXT("4j Neckline check off: nothing judged"),
				!OffRep.Neckline.bEvaluated && OffRep.Neckline.FailureCodes.Num() == 0 && !OffRep.FailureCodes.Contains(TEXT("CLOTH_NOT_MOVING_FREELY")));
		}
	}

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
