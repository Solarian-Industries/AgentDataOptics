// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_SkinCache.h"
#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Animation/AnimSequenceBase.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "ClothingSystemRuntimeTypes.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkeletalMeshSocket.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "Materials/MaterialInterface.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "RenderingThread.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/GCObjectScopeGuard.h"

namespace ADO_NS
{
	namespace SkinCacheInternal
	{
		static FVector ResolveFocusWithOptionalBone(
			UPrimitiveComponent* TargetComponent,
			UPrimitiveComponent* OptionalUnderlyingBodyComponent,
			const FVector& WorldFocusPoint,
			FName OptionalFocusBoneName)
		{
			if (OptionalFocusBoneName.IsNone())
			{
				return WorldFocusPoint;
			}
			FVector BoneWorld = FVector::ZeroVector;
			auto TryResolveOn = [&](UPrimitiveComponent* Prim) -> bool
			{
				const USkinnedMeshComponent* Skinned = Cast<USkinnedMeshComponent>(Prim);
				if (!Skinned) return false;
				if (TryGetValidBoneWorldLocation(Skinned, OptionalFocusBoneName, BoneWorld, /*bAllowRefPoseFallback=*/true))
				{
					return true;
				}
				if (const USkinnedMeshComponent* Leader = Cast<USkinnedMeshComponent>(Skinned->LeaderPoseComponent.Get()))
				{
					if (TryGetValidBoneWorldLocation(Leader, OptionalFocusBoneName, BoneWorld, /*bAllowRefPoseFallback=*/true))
					{
						return true;
					}
				}
				return false;
			};
			if (TryResolveOn(TargetComponent) || TryResolveOn(OptionalUnderlyingBodyComponent))
			{
				// WorldFocusPoint acts as a world-axis offset from the resolved bone (ZeroVector centers directly on the bone).
				return BoneWorld + WorldFocusPoint;
			}
			return WorldFocusPoint;
		}

		static bool TryGetTriCornerUV0(const FActualGpuMeshReadbackData& Mesh, int32 TriBaseIdx, int32 CornerOffset, FVector2f& OutUV)
		{
			const int32 FlatIdx = TriBaseIdx + CornerOffset;
			if (Mesh.CornerUVs0.Num() == Mesh.Indices.Num() && Mesh.CornerUVs0.IsValidIndex(FlatIdx))
			{
				OutUV = Mesh.CornerUVs0[FlatIdx];
				return FMath::IsFinite(OutUV.X) && FMath::IsFinite(OutUV.Y);
			}
			if (Mesh.Indices.IsValidIndex(FlatIdx))
			{
				const int32 VIdx = static_cast<int32>(Mesh.Indices[FlatIdx]);
				if (Mesh.UVs0.IsValidIndex(VIdx))
				{
					OutUV = Mesh.UVs0[VIdx];
					return FMath::IsFinite(OutUV.X) && FMath::IsFinite(OutUV.Y);
				}
			}
			return false;
		}

		static void EvaluateUv0JacobianMetrics(
			const FActualGpuMeshReadbackData& Mesh,
			const FVector& FocusCenter,
			double FocusRadSq,
			float& OutMaxAreaStretch,
			float& OutP95AreaStretch,
			float& OutMaxAnisotropy,
			float& OutP95Anisotropy)
		{
			OutMaxAreaStretch = 1.0f;
			OutP95AreaStretch = 1.0f;
			OutMaxAnisotropy = 1.0f;
			OutP95Anisotropy = 1.0f;

			const bool bHasUV = (Mesh.UVs0.Num() == Mesh.WorldPositions.Num()) || (Mesh.CornerUVs0.Num() == Mesh.Indices.Num());
			if (!bHasUV || Mesh.Indices.Num() < 3)
			{
				return;
			}

			TArray<float> AllAreaDensities;
			TArray<float> FocusRawAreaDensities;
			TArray<float> FocusAnisotropies;
			const int32 NumTris = Mesh.Indices.Num() / 3;
			AllAreaDensities.Reserve(NumTris);

			for (int32 t = 0; t + 2 < Mesh.Indices.Num(); t += 3)
			{
				const int32 I0 = static_cast<int32>(Mesh.Indices[t]);
				const int32 I1 = static_cast<int32>(Mesh.Indices[t + 1]);
				const int32 I2 = static_cast<int32>(Mesh.Indices[t + 2]);
				if (!Mesh.WorldPositions.IsValidIndex(I0) || !Mesh.WorldPositions.IsValidIndex(I1) || !Mesh.WorldPositions.IsValidIndex(I2)) continue;
				if ((Mesh.ValidSectionVertexMask.IsValidIndex(I0) && !Mesh.ValidSectionVertexMask[I0]) ||
					(Mesh.ValidSectionVertexMask.IsValidIndex(I1) && !Mesh.ValidSectionVertexMask[I1]) ||
					(Mesh.ValidSectionVertexMask.IsValidIndex(I2) && !Mesh.ValidSectionVertexMask[I2])) continue;

				FVector2f U0, U1, U2;
				if (!TryGetTriCornerUV0(Mesh, t, 0, U0) ||
					!TryGetTriCornerUV0(Mesh, t, 1, U1) ||
					!TryGetTriCornerUV0(Mesh, t, 2, U2))
				{
					continue;
				}
				const double du1x = static_cast<double>(U1.X) - static_cast<double>(U0.X);
				const double du1y = static_cast<double>(U1.Y) - static_cast<double>(U0.Y);
				const double du2x = static_cast<double>(U2.X) - static_cast<double>(U0.X);
				const double du2y = static_cast<double>(U2.Y) - static_cast<double>(U0.Y);
				const double DetUv = du1x * du2y - du1y * du2x;
				if (!FMath::IsFinite(DetUv) || FMath::Abs(DetUv) <= 1.0e-8) continue;

				const FVector& P0 = Mesh.WorldPositions[I0];
				const FVector& P1 = Mesh.WorldPositions[I1];
				const FVector& P2 = Mesh.WorldPositions[I2];
				if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN()) continue;

				const FVector E1 = P1 - P0;
				const double X11 = E1.Size();
				if (X11 <= 1.0e-5) continue;
				const FVector E1Hat = E1 / X11;
				const FVector RawN = FVector::CrossProduct(P2 - P0, E1);
				const double RawNLen = RawN.Size();
				if (RawNLen <= 1.0e-7) continue;
				const FVector NHat = RawN / RawNLen;
				const FVector E2Hat = FVector::CrossProduct(E1Hat, NHat);
				const FVector E2 = P2 - P0;
				const double X12 = FVector::DotProduct(E2, E1Hat);
				const double X22 = FMath::Abs(FVector::DotProduct(E2, E2Hat));
				if (X22 <= 1.0e-5) continue;

				const double InvDet = 1.0 / DetUv;
				const double J00 = (X11 * du2y - X12 * du1y) * InvDet;
				const double J01 = (-X11 * du2x + X12 * du1x) * InvDet;
				const double J10 = (-X22 * du1y) * InvDet;
				const double J11 = (X22 * du1x) * InvDet;

				const double AreaRatioRaw = (X11 * X22) / FMath::Abs(DetUv);
				if (!FMath::IsFinite(AreaRatioRaw) || AreaRatioRaw <= 1.0e-8) continue;
				AllAreaDensities.Add(static_cast<float>(AreaRatioRaw));

				const FVector Centroid = (P0 + P1 + P2) / 3.0;
				if (FVector::DistSquared(Centroid, FocusCenter) <= FocusRadSq)
				{
					FocusRawAreaDensities.Add(static_cast<float>(AreaRatioRaw));
					const double TrS = J00 * J00 + J01 * J01 + J10 * J10 + J11 * J11;
					const double DetS = AreaRatioRaw * AreaRatioRaw;
					const double Disc = FMath::Sqrt(FMath::Max(0.0, TrS * TrS - 4.0 * DetS));
					const double SigmaMax = FMath::Sqrt(FMath::Max(0.0, 0.5 * (TrS + Disc)));
					const double SigmaMin = FMath::Sqrt(FMath::Max(0.0, 0.5 * (TrS - Disc)));
					if (SigmaMin > 1.0e-5)
					{
						FocusAnisotropies.Add(static_cast<float>(FMath::Clamp(SigmaMax / SigmaMin, 1.0, 100.0)));
					}
				}
			}

			if (AllAreaDensities.Num() == 0) return;
			AllAreaDensities.Sort();
			const float MedianDensity = FMath::Max(AllAreaDensities[AllAreaDensities.Num() / 2], 1.0e-6f);

			TArray<float>& EvalArea = (FocusRawAreaDensities.Num() > 0) ? FocusRawAreaDensities : AllAreaDensities;
			for (float& V : EvalArea)
			{
				V = V / MedianDensity;
			}
			EvalArea.Sort();
			OutMaxAreaStretch = EvalArea.Last();
			OutP95AreaStretch = EvalArea[FMath::Clamp((EvalArea.Num() * 95) / 100, 0, EvalArea.Num() - 1)];

			if (FocusAnisotropies.Num() > 0)
			{
				FocusAnisotropies.Sort();
				OutMaxAnisotropy = FocusAnisotropies.Last();
				OutP95Anisotropy = FocusAnisotropies[FMath::Clamp((FocusAnisotropies.Num() * 95) / 100, 0, FocusAnisotropies.Num() - 1)];
			}
		}
	}

	FMeshValidationStamp EvaluateMeshWithSession(
		FCaptureSession& Session,
		UPrimitiveComponent* TargetComponent,
		FVector WorldFocusPoint,
		FVector ExpectedOutwardNormal,
		float FocusRadiusCm,
		const FString& OptionalDiagnosticStripPngPath,
		FVector OptionalCameraLocation,
		FRotator OptionalCameraRotation,
		float CameraFovDeg,
		UPrimitiveComponent* OptionalUnderlyingBodyComponent,
		const TArray<FVector>* OptionalPrevPositionsForExcursion)
	{
		FMeshValidationStamp Stamp;
		if (!TargetComponent)
		{
			Stamp.SummaryLog = TEXT("[AgentDataOptics — Mesh] Failed: TargetComponent is null.");
			return Stamp;
		}

		USkinnedMeshComponent* TargetSkinned = Cast<USkinnedMeshComponent>(TargetComponent);
		if (TargetSkinned && !TargetSkinned->GetSkinnedAsset())
		{
			Stamp.SummaryLog = TEXT("[AgentDataOptics — Mesh] Failed: TargetComponent SkinnedAsset is null.");
			return Stamp;
		}

		const bool bCallerSpecifiedOutwardAxis = !ExpectedOutwardNormal.IsNearlyZero();
		const FVector SafeOutAxis = bCallerSpecifiedOutwardAxis ? ExpectedOutwardNormal.GetSafeNormal() : FVector::ForwardVector;
		FVector TanU, TanV;
		SafeOutAxis.FindBestAxisVectors(TanU, TanV);
		const float SafeFocusRad = FMath::Clamp(FocusRadiusCm, 0.75f, 250.0f);
		const float SafeFov = FMath::Clamp(CameraFovDeg, 10.0f, 75.0f);

		const bool bAutoGbufferCamera = OptionalCameraLocation.IsNearlyZero() && OptionalCameraRotation.IsNearlyZero();
		const float AutoTanHalf = FMath::Max(FMath::Tan(FMath::DegreesToRadians(SafeFov * 0.5f)), 0.08f);
		const float AutoCamDist = FMath::Max((SafeFocusRad * 1.15f) / AutoTanHalf + SafeFocusRad * 0.55f, 18.0f);
		FVector EvalOutAxis = SafeOutAxis;
		FVector EvalCamLoc = OptionalCameraLocation.IsNearlyZero()
			? (WorldFocusPoint + EvalOutAxis * AutoCamDist)
			: OptionalCameraLocation;
		const FVector AutoLookDir = (WorldFocusPoint - EvalCamLoc).GetSafeNormal();
		FRotator EvalCamRot = OptionalCameraRotation.IsNearlyZero()
			? (AutoLookDir.IsNearlyZero() ? (-EvalOutAxis).Rotation() : AutoLookDir.Rotation())
			: OptionalCameraRotation;

		TWeakObjectPtr<UPrimitiveComponent> WeakTarget(TargetComponent);
		TWeakObjectPtr<UPrimitiveComponent> WeakBody(OptionalUnderlyingBodyComponent);
		const bool bHasHardwareRhi = Session.HasHardwareRhi();
		if (bHasHardwareRhi)
		{
			// Dispatch underlying Body (and companion Face) FGPUSkinCache strictly BEFORE TargetComponent so
			// any FSceneViewExtension / UMeshDeformer reading Body VRAM sees current-frame geometry!
			if (WeakBody.IsValid() && WeakBody.Get() != WeakTarget.Get())
			{
				(void)Session.GetOrReadGeometry(WeakBody.Get());
				if (WeakBody.IsValid())
				{
					TWeakObjectPtr<USkinnedMeshComponent> WeakCompanionFace = FindCompanionFaceSkinnedComponent(WeakBody.Get());
					if (WeakCompanionFace.IsValid() && WeakCompanionFace.Get() != WeakTarget.Get())
					{
						Session.InvalidateComponentCache(WeakCompanionFace.Get());
						(void)Session.GetOrReadGeometry(WeakCompanionFace.Get());
					}
				}
			}
			TArray<UPrimitiveComponent*> WarmComps;
			if (WeakBody.IsValid()) WarmComps.AddUnique(WeakBody.Get());
			if (WeakTarget.IsValid()) WarmComps.AddUnique(WeakTarget.Get());
			if (WarmComps.Num() > 0)
			{
				FAovFrame WarmAov;
				Session.CaptureAovFrame(WarmComps, EvalCamLoc, EvalCamRot, /*bOrtho=*/false, SafeFov, /*bBase=*/false, /*bHdr=*/false, WarmAov);
			}
		}

		TargetComponent = WeakTarget.Get();
		OptionalUnderlyingBodyComponent = WeakBody.Get();
		TargetSkinned = Cast<USkinnedMeshComponent>(TargetComponent);
		if (!IsValid(TargetComponent))
		{
			return Stamp;
		}
		const FActualGpuMeshReadbackData* TargetGpuPtr = Session.GetOrReadGeometry(TargetComponent);
		TArray<float> PerVertStrain;
		TArray<float> PerVertExcursionMm;

		if (TargetGpuPtr)
		{
			const FActualGpuMeshReadbackData& TargetGpu = *TargetGpuPtr;
			Stamp.bReadActualGpuSkinCacheVram = TargetGpu.bReadFromGpuVram;
			Stamp.ActiveRenderedLOD = TargetGpu.ActiveLOD;
			Stamp.RenderedVertexCount = TargetGpu.WorldPositions.Num();
			Stamp.RenderedTriangleCount = TargetGpu.Indices.Num() / 3;
			PerVertStrain.Init(1.0f, TargetGpu.WorldPositions.Num());
			if (OptionalPrevPositionsForExcursion && OptionalPrevPositionsForExcursion->Num() == TargetGpu.WorldPositions.Num())
			{
				PerVertExcursionMm.SetNumZeroed(TargetGpu.WorldPositions.Num());
				for (int32 v = 0; v < TargetGpu.WorldPositions.Num(); ++v)
				{
					const FVector& CurP = TargetGpu.WorldPositions[v];
					const FVector& PrevP = (*OptionalPrevPositionsForExcursion)[v];
					if (CurP.ContainsNaN() || PrevP.ContainsNaN()) continue;
					const float ExcMm = static_cast<float>(FVector::Distance(CurP, PrevP) * 10.0);
					if (FMath::IsFinite(ExcMm))
					{
						PerVertExcursionMm[v] = ExcMm;
					}
				}
			}

			// CPU-vs-GPU divergence comparison (bone-only vs full CPU skinning + MorphTargets)
			const FSkeletalMeshRenderData* SkelRD = TargetSkinned ? TargetSkinned->GetSkeletalMeshRenderData() : nullptr;
			if (TargetSkinned && TargetGpu.bVerticesInRenderOrder && SkelRD && SkelRD->LODRenderData.IsValidIndex(TargetGpu.ActiveLOD))
			{
				const FSkeletalMeshLODRenderData& LODData = SkelRD->LODRenderData[TargetGpu.ActiveLOD];
				const FPositionVertexBuffer& PosVB = LODData.StaticVertexBuffers.PositionVertexBuffer;
				const FSkinWeightVertexBuffer* SWBuf = TargetSkinned->GetSkinWeightBuffer(TargetGpu.ActiveLOD);
				const bool bPosCpuAccessible =
					PosVB.GetNumVertices() == static_cast<uint32>(TargetGpu.WorldPositions.Num()) &&
					PosVB.GetVertexData() != nullptr &&
					(!FPlatformProperties::RequiresCookedData() || PosVB.GetAllowCPUAccess());
				if (SWBuf && bPosCpuAccessible && IsSkinWeightsCPUAccessible(SWBuf, static_cast<uint32>(TargetGpu.WorldPositions.Num())))
				{
					TArray<FMatrix44f> RefToLocals;
					TargetSkinned->GetCurrentRefToLocalMatrices(RefToLocals, TargetGpu.ActiveLOD);
					TArray<FVector3f> CpuBoneLocalPos;
					const bool bLeaderMapValidForComputeSkinned =
						!TargetSkinned->LeaderPoseComponent.IsValid() ||
						(TargetSkinned->GetSkinnedAsset() != nullptr &&
						 TargetSkinned->GetLeaderBoneMap().Num() == TargetSkinned->GetSkinnedAsset()->GetRefSkeleton().GetNum());
					if (RefToLocals.Num() > 0 && bLeaderMapValidForComputeSkinned)
					{
						USkinnedMeshComponent::ComputeSkinnedPositions(TargetSkinned, CpuBoneLocalPos, RefToLocals, LODData, *SWBuf);
					}

					TArray<FVector3f> PreSkinMorphDelta;
					const bool bHasMorphDeltas = (CpuBoneLocalPos.Num() > 0) &&
						AccumulateActiveMorphTargetPositionDeltas(TargetSkinned, TargetGpu.ActiveLOD, CpuBoneLocalPos.Num(), PreSkinMorphDelta);

					// Detect active Chaos Cloth sections and active MeshDeformer LODs so CPU bone+morph divergence
					// (MaxCpuFullVsGpuMm) does not report expected cloth drape or deformer offsets as skinning bugs.
					const bool bHasActiveMeshDeformer = (TargetSkinned->GetMeshDeformerInstanceForLOD(TargetGpu.ActiveLOD) != nullptr);
					TMap<int32, FClothSimulData> ActiveClothData;
					FMatrix UnusedClothXform = FMatrix::Identity;
					float ActiveClothBlendWeight = 0.0f;
					TargetSkinned->GetUpdateClothSimulationData_AnyThread(ActiveClothData, UnusedClothXform, ActiveClothBlendWeight);
					const bool bHasActiveCloth = (ActiveClothBlendWeight > KINDA_SMALL_NUMBER && ActiveClothData.Num() > 0);

					TArray<int32> VertToSectionIdx;
					TArray<bool> VertDrivenByCloth;
					if (bHasMorphDeltas || bHasActiveCloth)
					{
						VertToSectionIdx.Init(INDEX_NONE, CpuBoneLocalPos.Num());
						if (bHasActiveCloth)
						{
							VertDrivenByCloth.Init(false, CpuBoneLocalPos.Num());
						}
						for (int32 s = 0; s < LODData.RenderSections.Num(); ++s)
						{
							const FSkelMeshRenderSection& Sec = LODData.RenderSections[s];
							const int32 EndV = FMath::Min<int32>(static_cast<int32>(Sec.BaseVertexIndex + Sec.NumVertices), CpuBoneLocalPos.Num());
							const bool bSecHasActiveCloth = bHasActiveCloth &&
								Sec.HasClothingData() &&
								ActiveClothData.Contains(Sec.CorrespondClothAssetIndex);
							for (int32 vi = static_cast<int32>(Sec.BaseVertexIndex); vi < EndV; ++vi)
							{
								VertToSectionIdx[vi] = s;
								if (bSecHasActiveCloth)
								{
									VertDrivenByCloth[vi] = true;
								}
							}
						}
					}

					const FTransform CompXf = TargetComponent->GetComponentTransform();
					if (CpuBoneLocalPos.Num() == TargetGpu.WorldPositions.Num() &&
						TargetGpu.ValidSectionVertexMask.Num() == TargetGpu.WorldPositions.Num())
					{
						for (int32 v = 0; v < CpuBoneLocalPos.Num(); ++v)
						{
							if (!TargetGpu.ValidSectionVertexMask[v]) continue;
							const FVector GpuW = TargetGpu.WorldPositions[v];
							if (GpuW.ContainsNaN() || FVector::DistSquared(GpuW, WorldFocusPoint) > FMath::Square(SafeFocusRad)) continue;

							const FVector CpuBoneW = CompXf.TransformPosition(FVector(CpuBoneLocalPos[v]));
							if (!CpuBoneW.ContainsNaN())
							{
								const float BoneDiffMm = static_cast<float>(FVector::Distance(GpuW, CpuBoneW)) * 10.0f;
								if (FMath::IsFinite(BoneDiffMm))
								{
									Stamp.MaxCpuBoneOnlyVsGpuMm = FMath::Max(Stamp.MaxCpuBoneOnlyVsGpuMm, BoneDiffMm);
								}
							}

							if (bHasActiveMeshDeformer || (VertDrivenByCloth.IsValidIndex(v) && VertDrivenByCloth[v]))
							{
								continue;
							}

							FVector3f FullLocal = CpuBoneLocalPos[v];
							if (bHasMorphDeltas && !PreSkinMorphDelta[v].IsNearlyZero(1.0e-5f))
							{
								const int32 FoundSec = VertToSectionIdx.IsValidIndex(v) ? VertToSectionIdx[v] : INDEX_NONE;
								if (FoundSec != INDEX_NONE)
								{
									FullLocal += ComputeSkinnedMorphPositionDelta(
										static_cast<uint32>(v),
										PreSkinMorphDelta[v],
										LODData.RenderSections[FoundSec],
										*SWBuf,
										RefToLocals);
								}
							}
							const FVector CpuFullW = CompXf.TransformPosition(FVector(FullLocal));
							if (!CpuFullW.ContainsNaN())
							{
								const float FullDiffMm = static_cast<float>(FVector::Distance(GpuW, CpuFullW)) * 10.0f;
								if (FMath::IsFinite(FullDiffMm))
								{
									Stamp.MaxCpuFullVsGpuMm = FMath::Max(Stamp.MaxCpuFullVsGpuMm, FullDiffMm);
								}
							}
						}
					}
				}
			}

			// Reference positions for edge-strain computation
			TArray<FVector> RefLocalPos;
			if (TargetSkinned && TargetGpu.bVerticesInRenderOrder && SkelRD && SkelRD->LODRenderData.IsValidIndex(TargetGpu.ActiveLOD))
			{
				const FPositionVertexBuffer& RefPosVB = SkelRD->LODRenderData[TargetGpu.ActiveLOD].StaticVertexBuffers.PositionVertexBuffer;
				if (RefPosVB.GetNumVertices() == static_cast<uint32>(TargetGpu.WorldPositions.Num()) &&
					RefPosVB.GetVertexData() != nullptr &&
					(!FPlatformProperties::RequiresCookedData() || IsRunningCommandlet() || RefPosVB.GetAllowCPUAccess()))
				{
					RefLocalPos.SetNumUninitialized(TargetGpu.WorldPositions.Num());
					for (int32 v = 0; v < TargetGpu.WorldPositions.Num(); ++v)
					{
						RefLocalPos[v] = FVector(RefPosVB.VertexPosition(v));
					}
				}
			}
			const FVector CompScale = TargetComponent->GetComponentTransform().GetScale3D();
			const FVector AbsCompScale(
				FMath::Abs(CompScale.X) > 1.0e-4 ? FMath::Abs(CompScale.X) : 1.0,
				FMath::Abs(CompScale.Y) > 1.0e-4 ? FMath::Abs(CompScale.Y) : 1.0,
				FMath::Abs(CompScale.Z) > 1.0e-4 ? FMath::Abs(CompScale.Z) : 1.0);

			// Filter triangles within 1.5x focus radius & compute folded count, face slope, dihedral creases, edge strain
			struct FLocalTriInfo
			{
				int32 I0 = 0, I1 = 0, I2 = 0;
				FVector GeoNormal = FVector::ForwardVector;
			};
			TArray<FVector> AnnularSamplesUVW;
			TArray<FVector> LocalFocusPoints;
			FVector LocalAvgNormal = FVector::ZeroVector;
			double MaxOutwardProjCm = -1.0e9;
			bool bFoundFrontApex = false;
			FVector ApexWorldPos = WorldFocusPoint;

			const double FocusRadSq = FMath::Square(static_cast<double>(SafeFocusRad));
			const double RingInnerSq = FMath::Square(static_cast<double>(SafeFocusRad * 0.85f));
			const double RingOuterSq = FMath::Square(static_cast<double>(SafeFocusRad * 1.65f));

			TArray<int32> FocusVertIndices;
			for (int32 v = 0; v < TargetGpu.WorldPositions.Num(); ++v)
			{
				if (!TargetGpu.ValidSectionVertexMask[v]) continue;
				const FVector& P = TargetGpu.WorldPositions[v];
				if (P.ContainsNaN()) continue;
				const double DistSq = FVector::DistSquared(P, WorldFocusPoint);
				if (!FMath::IsFinite(DistSq)) continue;

				const bool bHasValidNormal = TargetGpu.WorldNormals.IsValidIndex(v) && !TargetGpu.WorldNormals[v].ContainsNaN() && !TargetGpu.WorldNormals[v].IsNearlyZero();
				// Reject opposite back-wall torso/double-wall vertices so they never cancel LocalAvgNormal or pollute annular prominence baselines
				const bool bFacesOutward = !bHasValidNormal || (FVector::DotProduct(TargetGpu.WorldNormals[v], SafeOutAxis) > 0.15);

				if (DistSq <= FocusRadSq)
				{
					FocusVertIndices.Add(v);
					LocalFocusPoints.Add(P);
					if (bHasValidNormal && bFacesOutward)
					{
						LocalAvgNormal += TargetGpu.WorldNormals[v];
					}
					if (bFacesOutward)
					{
						const double ProjOut = FVector::DotProduct(P - WorldFocusPoint, SafeOutAxis);
						if (FMath::IsFinite(ProjOut) && ProjOut > MaxOutwardProjCm)
						{
							MaxOutwardProjCm = ProjOut;
							ApexWorldPos = P;
							bFoundFrontApex = true;
						}
					}
				}
				if (DistSq >= RingInnerSq && DistSq <= RingOuterSq && bFacesOutward)
				{
					const FVector D = P - WorldFocusPoint;
					AnnularSamplesUVW.Add(FVector(
						FVector::DotProduct(D, TanU),
						FVector::DotProduct(D, TanV),
						FVector::DotProduct(D, SafeOutAxis)));
				}
			}
			Stamp.FocusRegionVertexCount = FocusVertIndices.Num();
			Stamp.GpuApexWorldLocation = ApexWorldPos;

			if (!LocalAvgNormal.IsNearlyZero())
			{
				LocalAvgNormal.Normalize();
				// Only auto-snap EvalOutAxis to LocalAvgNormal when the caller omitted ExpectedOutwardNormal;
				// preserve explicit steep Overhead / UnderView inspection axes without snapping back to horizontal front normals!
				if (bAutoGbufferCamera && !bCallerSpecifiedOutwardAxis && FVector::DotProduct(LocalAvgNormal, SafeOutAxis) > 0.25)
				{
					EvalOutAxis = LocalAvgNormal;
					EvalOutAxis.FindBestAxisVectors(TanU, TanV);
					EvalCamLoc = WorldFocusPoint + EvalOutAxis * FMath::Max(SafeFocusRad * 4.5f, 18.0f);
					EvalCamRot = (-EvalOutAxis).Rotation();
				}
			}
			else
			{
				LocalAvgNormal = SafeOutAxis;
			}

			for (int32 v : FocusVertIndices)
			{
				if (!TargetGpu.WorldNormals.IsValidIndex(v)) continue;
				const FVector& NW = TargetGpu.WorldNormals[v];
				if (NW.ContainsNaN() || FVector::DotProduct(NW, EvalOutAxis) < -0.10) continue;
				const float TiltDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(
					FMath::Clamp(FVector::DotProduct(NW.GetSafeNormal(), LocalAvgNormal), -1.0, 1.0))));
				if (FMath::IsFinite(TiltDeg))
				{
					Stamp.GpuMaxShadingNormalTiltDeg = FMath::Max(Stamp.GpuMaxShadingNormalTiltDeg, TiltDeg);
				}
			}

			if (bFoundFrontApex && AnnularSamplesUVW.Num() > 0)
			{
				const double BaselineCm = EvaluateTiltInvariantAnnularBaselineCm(AnnularSamplesUVW);
				Stamp.GpuLocalApexProminenceMm = static_cast<float>((MaxOutwardProjCm - BaselineCm) * 10.0);
			}

			// UV-seam-safe 27-neighbor distance-verified position-welded edge-to-triangle adjacency
			const double TriCheckRadSq = FMath::Square(static_cast<double>(SafeFocusRad * 1.45f));
			constexpr double WeldCellSizeCm = 0.02; // 0.2 mm spatial hash cell
			constexpr double WeldTolSqCm = 0.01 * 0.01; // 0.1 mm exact Euclidean weld tolerance
			TMap<FInt64Vector, TArray<uint32, TInlineAllocator<4>>> CellToCanonVerts;
			TArray<FVector> CanonVertPositions;
			auto GetCanonVertId = [&CellToCanonVerts, &CanonVertPositions, &WorldFocusPoint](const FVector& P) -> uint32
			{
				const FVector Rel = P - WorldFocusPoint;
				if (!FMath::IsFinite(Rel.X) || !FMath::IsFinite(Rel.Y) || !FMath::IsFinite(Rel.Z) ||
					FMath::Abs(Rel.X) > 1.0e12 || FMath::Abs(Rel.Y) > 1.0e12 || FMath::Abs(Rel.Z) > 1.0e12)
				{
					const uint32 UnweldedId = static_cast<uint32>(CanonVertPositions.Num());
					CanonVertPositions.Add(P);
					return UnweldedId;
				}
				const FInt64Vector BaseCell(
					FMath::FloorToInt64(Rel.X / WeldCellSizeCm),
					FMath::FloorToInt64(Rel.Y / WeldCellSizeCm),
					FMath::FloorToInt64(Rel.Z / WeldCellSizeCm));
				uint32 BestId = UINT32_MAX;
				double BestD2 = WeldTolSqCm;
				for (int64 dz = -1; dz <= 1; ++dz)
				{
					for (int64 dy = -1; dy <= 1; ++dy)
					{
						for (int64 dx = -1; dx <= 1; ++dx)
						{
							if (const auto* Bucket = CellToCanonVerts.Find(FInt64Vector(BaseCell.X + dx, BaseCell.Y + dy, BaseCell.Z + dz)))
							{
								for (uint32 CandId : *Bucket)
								{
									const double D2 = FVector::DistSquared(P, CanonVertPositions[CandId]);
									if (D2 <= BestD2)
									{
										BestD2 = D2;
										BestId = CandId;
									}
								}
							}
						}
					}
				}
				if (BestId != UINT32_MAX) return BestId;
				const uint32 NewId = static_cast<uint32>(CanonVertPositions.Num());
				CanonVertPositions.Add(P);
				CellToCanonVerts.FindOrAdd(BaseCell).Add(NewId);
				return NewId;
			};

			TMap<uint64, TArray<FVector, TInlineAllocator<2>>> EdgeNormals;
			TArray<FVector> CanonGeoNormalSum;
			TSet<int32> InvertedNormalVerts;
			float MinCompress = 999.0f;
			float MaxStretch = 0.0f;

			auto MakeEdgeKey = [](uint32 A, uint32 B) -> uint64
			{
				return (A < B) ? ((static_cast<uint64>(A) << 32) | B) : ((static_cast<uint64>(B) << 32) | A);
			};

			// Precompute rest-pose canonical weld IDs, median rest edge length, authored double-wall fold-rim edges
			// (RefDihedral >= 145 deg), and narrow turn-back bevel cap triangles from RefLocalPos so sub-millimeter
			// Marvelous Designer collar/hem turn-back bevels never false-fire FOLD / DIHED=180 / STRAIN>6 on clean chests!
			TMap<uint64, float> RefEdgeMaxDihedralDeg;
			TSet<uint64> AuthoredFoldRimCanonEdges;
			TArray<uint32> VertToRefCanon;
			double MedianRefEdgeLenCm = 1.0;
			if (RefLocalPos.Num() == TargetGpu.WorldPositions.Num())
			{
				const int32 NumRV = RefLocalPos.Num();
				VertToRefCanon.Init(UINT32_MAX, NumRV);
				TMap<FInt64Vector, TArray<uint32, TInlineAllocator<4>>> RefCellMap;
				TArray<FVector> RefCanonPts;
				const FVector RefOrigin = (FocusVertIndices.Num() > 0 && RefLocalPos.IsValidIndex(FocusVertIndices[0]))
					? (RefLocalPos[FocusVertIndices[0]] * AbsCompScale)
					: FVector::ZeroVector;
				auto GetRefCanonId = [&](int32 VIdx) -> uint32
				{
					if (VertToRefCanon[VIdx] != UINT32_MAX) return VertToRefCanon[VIdx];
					const FVector RP = RefLocalPos[VIdx] * AbsCompScale;
					const FVector Rel = RP - RefOrigin;
					if (!FMath::IsFinite(Rel.X) || !FMath::IsFinite(Rel.Y) || !FMath::IsFinite(Rel.Z) ||
						FMath::Abs(Rel.X) > 1.0e9 || FMath::Abs(Rel.Y) > 1.0e9 || FMath::Abs(Rel.Z) > 1.0e9)
					{
						const uint32 Id = static_cast<uint32>(RefCanonPts.Add(RP));
						VertToRefCanon[VIdx] = Id;
						return Id;
					}
					const FInt64Vector Cell(
						FMath::FloorToInt64(Rel.X / WeldCellSizeCm),
						FMath::FloorToInt64(Rel.Y / WeldCellSizeCm),
						FMath::FloorToInt64(Rel.Z / WeldCellSizeCm));
					uint32 Best = UINT32_MAX;
					double BestD2 = WeldTolSqCm;
					for (int64 dz = -1; dz <= 1; ++dz)
					{
						for (int64 dy = -1; dy <= 1; ++dy)
						{
							for (int64 dx = -1; dx <= 1; ++dx)
							{
								if (const auto* B = RefCellMap.Find(FInt64Vector(Cell.X + dx, Cell.Y + dy, Cell.Z + dz)))
								{
									for (uint32 Cand : *B)
									{
										const double D2 = FVector::DistSquared(RP, RefCanonPts[Cand]);
										if (D2 <= BestD2) { BestD2 = D2; Best = Cand; }
									}
								}
							}
						}
					}
					if (Best == UINT32_MAX)
					{
						Best = static_cast<uint32>(RefCanonPts.Add(RP));
						RefCellMap.FindOrAdd(Cell).Add(Best);
					}
					VertToRefCanon[VIdx] = Best;
					return Best;
				};

				TMap<uint64, TArray<FVector, TInlineAllocator<2>>> RefEdgeNormals;
				TArray<double> SampleRefEdgeLens;
				SampleRefEdgeLens.Reserve(512);
				for (int32 t = 0; t + 2 < TargetGpu.Indices.Num(); t += 3)
				{
					const int32 I0 = static_cast<int32>(TargetGpu.Indices[t]);
					const int32 I1 = static_cast<int32>(TargetGpu.Indices[t + 1]);
					const int32 I2 = static_cast<int32>(TargetGpu.Indices[t + 2]);
					if (!TargetGpu.WorldPositions.IsValidIndex(I0) || !TargetGpu.WorldPositions.IsValidIndex(I1) || !TargetGpu.WorldPositions.IsValidIndex(I2)) continue;
					if (!TargetGpu.ValidSectionVertexMask[I0] || !TargetGpu.ValidSectionVertexMask[I1] || !TargetGpu.ValidSectionVertexMask[I2]) continue;
					const FVector Cent = (TargetGpu.WorldPositions[I0] + TargetGpu.WorldPositions[I1] + TargetGpu.WorldPositions[I2]) / 3.0;
					if (!FMath::IsFinite(Cent.X) || FVector::DistSquared(Cent, WorldFocusPoint) > TriCheckRadSq) continue;

					const FVector RP0 = RefLocalPos[I0] * AbsCompScale;
					const FVector RP1 = RefLocalPos[I1] * AbsCompScale;
					const FVector RP2 = RefLocalPos[I2] * AbsCompScale;
					const FVector RefCross = FVector::CrossProduct(RP2 - RP0, RP1 - RP0);
					const double RefCrossLen = RefCross.Size();
					if (!FMath::IsFinite(RefCrossLen) || RefCrossLen < 1.0e-8) continue;
					const FVector RefN = RefCross / RefCrossLen;
					if (SampleRefEdgeLens.Num() < 2048)
					{
						const double EL = FVector::Distance(RP0, RP1);
						if (FMath::IsFinite(EL) && EL > 0.05) SampleRefEdgeLens.Add(EL);
					}
					const uint32 RC0 = GetRefCanonId(I0);
					const uint32 RC1 = GetRefCanonId(I1);
					const uint32 RC2 = GetRefCanonId(I2);
					const uint32 RPairs[3][2] = { { RC0, RC1 }, { RC1, RC2 }, { RC2, RC0 } };
					for (int32 e = 0; e < 3; ++e)
					{
						if (RPairs[e][0] == RPairs[e][1]) continue;
						const uint64 RK = MakeEdgeKey(RPairs[e][0], RPairs[e][1]);
						auto& RList = RefEdgeNormals.FindOrAdd(RK);
						for (const FVector& PrevRN : RList)
						{
							const float RDih = static_cast<float>(FMath::RadiansToDegrees(
								FMath::Acos(FMath::Clamp(FVector::DotProduct(PrevRN, RefN), -1.0, 1.0))));
							float& CurMax = RefEdgeMaxDihedralDeg.FindOrAdd(RK, 0.0f);
							CurMax = FMath::Max(CurMax, RDih);
							if (RDih >= 145.0f)
							{
								AuthoredFoldRimCanonEdges.Add(RK);
							}
						}
						if (RList.Num() < 3) RList.Add(RefN);
					}
				}
				if (SampleRefEdgeLens.Num() > 0)
				{
					SampleRefEdgeLens.Sort();
					MedianRefEdgeLenCm = FMath::Clamp(SampleRefEdgeLens[SampleRefEdgeLens.Num() / 2], 0.10, 10.0);
				}
			}

			for (int32 t = 0; t + 2 < TargetGpu.Indices.Num(); t += 3)
			{
				const int32 I0 = static_cast<int32>(TargetGpu.Indices[t]);
				const int32 I1 = static_cast<int32>(TargetGpu.Indices[t + 1]);
				const int32 I2 = static_cast<int32>(TargetGpu.Indices[t + 2]);
				if (!TargetGpu.WorldPositions.IsValidIndex(I0) || !TargetGpu.WorldPositions.IsValidIndex(I1) || !TargetGpu.WorldPositions.IsValidIndex(I2)) continue;
				if (!TargetGpu.ValidSectionVertexMask[I0] || !TargetGpu.ValidSectionVertexMask[I1] || !TargetGpu.ValidSectionVertexMask[I2]) continue;

				const FVector& P0 = TargetGpu.WorldPositions[I0];
				const FVector& P1 = TargetGpu.WorldPositions[I1];
				const FVector& P2 = TargetGpu.WorldPositions[I2];
				if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN())
				{
					++Stamp.GpuFoldedOrDegenerateTriangleCount;
					continue;
				}
				const FVector Centroid = (P0 + P1 + P2) / 3.0;
				const double CentroidDistSq = FVector::DistSquared(Centroid, WorldFocusPoint);
				if (!FMath::IsFinite(CentroidDistSq) || CentroidDistSq > TriCheckRadSq) continue;

				// Detect narrow turn-back bevel cap triangles bridging an authored >=145 deg double-wall fold rim
				bool bIsAuthoredTurnBackBevelTri = false;
				bool bTouchesAuthoredFoldRim = false;
				double MinTriRefAltitudeCm = 999.0;
				if (VertToRefCanon.Num() == TargetGpu.WorldPositions.Num() && AuthoredFoldRimCanonEdges.Num() > 0)
				{
					const uint32 RC0 = VertToRefCanon[I0];
					const uint32 RC1 = VertToRefCanon[I1];
					const uint32 RC2 = VertToRefCanon[I2];
					if (RC0 != UINT32_MAX && RC1 != UINT32_MAX && RC2 != UINT32_MAX)
					{
						bTouchesAuthoredFoldRim =
							AuthoredFoldRimCanonEdges.Contains(MakeEdgeKey(RC0, RC1)) ||
							AuthoredFoldRimCanonEdges.Contains(MakeEdgeKey(RC1, RC2)) ||
							AuthoredFoldRimCanonEdges.Contains(MakeEdgeKey(RC2, RC0));
						if (bTouchesAuthoredFoldRim)
						{
							const FVector RP0 = RefLocalPos[I0] * AbsCompScale;
							const FVector RP1 = RefLocalPos[I1] * AbsCompScale;
							const FVector RP2 = RefLocalPos[I2] * AbsCompScale;
							const double MaxRefE = FMath::Max3(FVector::Distance(RP0, RP1), FVector::Distance(RP1, RP2), FVector::Distance(RP2, RP0));
							const double RefDoubleArea = FVector::CrossProduct(RP2 - RP0, RP1 - RP0).Size();
							MinTriRefAltitudeCm = (MaxRefE > 1.0e-6) ? (RefDoubleArea / MaxRefE) : 0.0;
							// Narrow turn-back bevel strip (aspect <= 0.30 and altitude <= Max(3.5 mm, 0.25 * MedianRefEdgeLenCm))
							// bridging outer shell to inner lining across an authored >=145-deg fold rim
							if (MaxRefE > 1.0e-6 &&
								MinTriRefAltitudeCm <= 0.30 * MaxRefE &&
								MinTriRefAltitudeCm <= FMath::Max(0.35, MedianRefEdgeLenCm * 0.25))
							{
								bIsAuthoredTurnBackBevelTri = true;
							}
						}
					}
				}

				const FVector RawCross = FVector::CrossProduct(P2 - P0, P1 - P0);
				const double CrossLen = RawCross.Size();
				if (!FMath::IsFinite(CrossLen) || CrossLen < 1.0e-7)
				{
					if (!bIsAuthoredTurnBackBevelTri)
					{
						++Stamp.GpuFoldedOrDegenerateTriangleCount;
					}
					continue;
				}
				const FVector GeoN = RawCross / CrossLen;
				const bool bTriInsideStrictFocus = (CentroidDistSq <= FocusRadSq);
				FVector AvgVN = FVector::ZeroVector;
				if (TargetGpu.WorldNormals.IsValidIndex(I0) && TargetGpu.WorldNormals.IsValidIndex(I1) && TargetGpu.WorldNormals.IsValidIndex(I2))
				{
					const FVector& N0 = TargetGpu.WorldNormals[I0];
					const FVector& N1 = TargetGpu.WorldNormals[I1];
					const FVector& N2 = TargetGpu.WorldNormals[I2];
					if (!N0.ContainsNaN() && !N1.ContainsNaN() && !N2.ContainsNaN())
					{
						AvgVN = (N0 + N1 + N2).GetSafeNormal();
					}
					// Record candidate per-corner inverted normals inside strict focus; verify against welded SmoothGeoN after loop
					// so valid high-curvature smooth fold-rims/bevels (where CornerN == SmoothGeoN) never false-fire!
					if (bTriInsideStrictFocus && !bIsAuthoredTurnBackBevelTri)
					{
						const int32 CornerIdx[3] = { I0, I1, I2 };
						for (int32 c = 0; c < 3; ++c)
						{
							const FVector CornerN = TargetGpu.WorldNormals[CornerIdx[c]].GetSafeNormal();
							if (!CornerN.IsNearlyZero() && FVector::DotProduct(CornerN, GeoN) < -0.08)
							{
								InvertedNormalVerts.Add(CornerIdx[c]);
							}
						}
					}
				}
				if (!bIsAuthoredTurnBackBevelTri && !AvgVN.IsNearlyZero() && FVector::DotProduct(GeoN, AvgVN) < -0.20)
				{
					++Stamp.GpuFoldedOrDegenerateTriangleCount;
				}

				const double DotOut = FMath::Clamp(FMath::Abs(FVector::DotProduct(GeoN, LocalAvgNormal)), 0.0, 1.0);
				const float SlopeDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(DotOut)));
				Stamp.GpuMaxGeometricFaceSlopeDeg = FMath::Max(Stamp.GpuMaxGeometricFaceSlopeDeg, SlopeDeg);

				const uint32 C0 = GetCanonVertId(P0);
				const uint32 C1 = GetCanonVertId(P1);
				const uint32 C2 = GetCanonVertId(P2);
				const int32 ReqCanonNum = static_cast<int32>(FMath::Max3(C0, C1, C2)) + 1;
				if (CanonGeoNormalSum.Num() < ReqCanonNum)
				{
					CanonGeoNormalSum.SetNumZeroed(CanonVertPositions.Num());
				}
				CanonGeoNormalSum[C0] += RawCross;
				CanonGeoNormalSum[C1] += RawCross;
				CanonGeoNormalSum[C2] += RawCross;
				const uint32 CanonPairs[3][2] = { { C0, C1 }, { C1, C2 }, { C2, C0 } };
				const int32 OrigPairs[3][2] = { { I0, I1 }, { I1, I2 }, { I2, I0 } };
				for (int32 e = 0; e < 3; ++e)
				{
					if (CanonPairs[e][0] == CanonPairs[e][1]) continue;
					bool bSkipAuthoredFoldEdge = bIsAuthoredTurnBackBevelTri;
					float RefDihDeg = 0.0f;
					if (!bSkipAuthoredFoldEdge && VertToRefCanon.Num() == TargetGpu.WorldPositions.Num())
					{
						const uint32 RA = VertToRefCanon[OrigPairs[e][0]];
						const uint32 RB = VertToRefCanon[OrigPairs[e][1]];
						if (RA != UINT32_MAX && RB != UINT32_MAX && RA != RB)
						{
							const uint64 RK = MakeEdgeKey(RA, RB);
							if (AuthoredFoldRimCanonEdges.Contains(RK))
							{
								bSkipAuthoredFoldEdge = true;
							}
							else if (const float* FoundRD = RefEdgeMaxDihedralDeg.Find(RK))
							{
								RefDihDeg = *FoundRD;
							}
						}
					}
					auto& List = EdgeNormals.FindOrAdd(MakeEdgeKey(CanonPairs[e][0], CanonPairs[e][1]));
					if (!bSkipAuthoredFoldEdge)
					{
						for (const FVector& PrevN : List)
						{
							const float Dihedral = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(PrevN, GeoN), -1.0, 1.0))));
							// Smoothly blend net deformation crease on pre-creased authored seams (RefDih ~ 85..105 deg) with zero threshold cliff
							const float SeamAlpha = FMath::SmoothStep(85.0f, 105.0f, RefDihDeg) *
								(1.0f - FMath::SmoothStep(15.0f, 30.0f, Dihedral - RefDihDeg));
							const float EffectiveCrease = FMath::Lerp(Dihedral, FMath::Max(0.0f, Dihedral - RefDihDeg), SeamAlpha);
							Stamp.GpuMaxDihedralCreaseDeg = FMath::Max(Stamp.GpuMaxDihedralCreaseDeg, EffectiveCrease);
						}
					}
					if (List.Num() < 2 && !bIsAuthoredTurnBackBevelTri) List.Add(GeoN);
				}

				if (RefLocalPos.Num() == TargetGpu.WorldPositions.Num())
				{
					const int32 Pairs[3][2] = { { I0, I1 }, { I1, I2 }, { I2, I0 } };
					for (int32 e = 0; e < 3; ++e)
					{
						const int32 A = Pairs[e][0];
						const int32 B = Pairs[e][1];
						const FVector RefDelta = (RefLocalPos[B] - RefLocalPos[A]) * AbsCompScale;
						const double RefLen = RefDelta.Size();
						if (RefLen > 0.05)
						{
							const double LiveLen = FVector::Distance(TargetGpu.WorldPositions[A], TargetGpu.WorldPositions[B]);
							// On sub-2mm micro-bevel edges or authored double-wall turn-back bevel caps, only count extreme stretch/compress
							// ratios when absolute elongation also exceeds a physical 3.5 mm floor (preventing 0.5 mm collar bevels shifting 2.5 mm from firing 6x tear!)
							if ((bIsAuthoredTurnBackBevelTri || (bTouchesAuthoredFoldRim && RefLen < 0.20)) &&
								FMath::Abs(LiveLen - RefLen) < FMath::Max(0.35, MedianRefEdgeLenCm * 0.65))
							{
								continue;
							}
							const float Ratio = static_cast<float>(LiveLen / RefLen);
							if (FMath::IsFinite(Ratio))
							{
								MinCompress = FMath::Min(MinCompress, Ratio);
								MaxStretch = FMath::Max(MaxStretch, Ratio);
								auto UpdateWorstStrain = [&PerVertStrain](int32 VertIdx, float R)
								{
									const float Cur = PerVertStrain[VertIdx];
									const float CurDev = FMath::Abs(FMath::Loge(FMath::Max(Cur, 1.0e-3f)));
									const float NewDev = FMath::Abs(FMath::Loge(FMath::Max(R, 1.0e-3f)));
									if (NewDev > CurDev)
									{
										PerVertStrain[VertIdx] = R;
									}
								};
								UpdateWorstStrain(A, Ratio);
								UpdateWorstStrain(B, Ratio);
							}
						}
					}
				}
			}

			if (InvertedNormalVerts.Num() > 0 && CanonGeoNormalSum.Num() > 0)
			{
				TSet<int32> ConfirmedInvertedVerts;
				for (int32 CandV : InvertedNormalVerts)
				{
					if (!TargetGpu.WorldNormals.IsValidIndex(CandV) || !TargetGpu.WorldPositions.IsValidIndex(CandV)) continue;
					const FVector CornerN = TargetGpu.WorldNormals[CandV].GetSafeNormal();
					if (CornerN.IsNearlyZero()) continue;
					const uint32 CId = GetCanonVertId(TargetGpu.WorldPositions[CandV]);
					const FVector SmoothGeoN = CanonGeoNormalSum.IsValidIndex(static_cast<int32>(CId))
						? CanonGeoNormalSum[static_cast<int32>(CId)].GetSafeNormal()
						: FVector::ZeroVector;
					if (SmoothGeoN.IsNearlyZero() || FVector::DotProduct(CornerN, SmoothGeoN) < 0.50)
					{
						ConfirmedInvertedVerts.Add(CandV);
					}
				}
				InvertedNormalVerts = MoveTemp(ConfirmedInvertedVerts);
			}
			Stamp.GpuInvertedVertexNormalCount = InvertedNormalVerts.Num();
			if (FocusVertIndices.Num() > 0 && CanonGeoNormalSum.Num() > 0)
			{
				TArray<float> ShadingVsGeoAnglesDeg;
				ShadingVsGeoAnglesDeg.Reserve(FocusVertIndices.Num());
				for (int32 fv : FocusVertIndices)
				{
					if (!TargetGpu.WorldNormals.IsValidIndex(fv) || !TargetGpu.WorldPositions.IsValidIndex(fv)) continue;
					const FVector ShadN = TargetGpu.WorldNormals[fv].GetSafeNormal();
					if (ShadN.IsNearlyZero() || ShadN.ContainsNaN()) continue;
					const uint32 CId = GetCanonVertId(TargetGpu.WorldPositions[fv]);
					if (!CanonGeoNormalSum.IsValidIndex(static_cast<int32>(CId))) continue;
					const FVector SmoothGeoN = CanonGeoNormalSum[static_cast<int32>(CId)].GetSafeNormal();
					if (SmoothGeoN.IsNearlyZero()) continue;
					const float DivDeg = static_cast<float>(FMath::RadiansToDegrees(
						FMath::Acos(FMath::Clamp(FVector::DotProduct(ShadN, SmoothGeoN), -1.0, 1.0))));
					if (FMath::IsFinite(DivDeg))
					{
						ShadingVsGeoAnglesDeg.Add(DivDeg);
					}
				}
				if (ShadingVsGeoAnglesDeg.Num() > 0)
				{
					ShadingVsGeoAnglesDeg.Sort();
					const int32 P95Idx = FMath::Clamp((ShadingVsGeoAnglesDeg.Num() * 95) / 100, 0, ShadingVsGeoAnglesDeg.Num() - 1);
					Stamp.GpuShadingVsSmoothGeoNormalP95Deg = ShadingVsGeoAnglesDeg[P95Idx];
				}
			}

			if (MaxStretch > 0.0f)
			{
				Stamp.GpuMaxEdgeStretchRatio = MaxStretch;
				Stamp.GpuMinEdgeCompressionRatio = (MinCompress < 998.0f) ? MinCompress : 1.0f;
			}

			// Evaluate 2D UV0 Jacobian SVD (Area3D/AreaUV0 stretch + sigma_max/sigma_min oval anisotropy) & Micro Skin Tiling compensation.
			SkinCacheInternal::EvaluateUv0JacobianMetrics(
				TargetGpu,
				WorldFocusPoint,
				FocusRadSq,
				Stamp.MaxUvAreaStretchRatio,
				Stamp.P95UvAreaStretchRatio,
				Stamp.MaxUvAnisotropyRatio,
				Stamp.P95UvAnisotropyRatio);
			for (int32 MatIdx = 0; MatIdx < TargetComponent->GetNumMaterials(); ++MatIdx)
			{
				if (UMaterialInterface* MatIf = TargetComponent->GetMaterial(MatIdx))
				{
					float TilingVal = 0.0f;
					if (MatIf->GetScalarParameterValue(FHashedMaterialParameterInfo(FName(TEXT("Micro Skin Tiling"))), TilingVal) ||
						MatIf->GetScalarParameterValue(FHashedMaterialParameterInfo(FName(TEXT("MicroSkinTiling"))), TilingVal))
					{
						Stamp.MicroSkinTilingParameter = FMath::Max(Stamp.MicroSkinTilingParameter, TilingVal);
					}
				}
			}

			// Optional underlying body poke-through check in 3D focus region (closest-triangle projection + proximity/normal guards)
			if (OptionalUnderlyingBodyComponent)
			{
				if (const FActualGpuMeshReadbackData* BodyGpu = Session.GetOrReadGeometry(OptionalUnderlyingBodyComponent))
				{
					// Precompute true mesh-wide open boundary vertices on both Target (collar/strap/hem borders) and Body
					// (open neck/arm cuts) so spherical chest/shoulder ROIs never misclassify open collar rims overhanging
					// an open body neck cut as -20 mm poke-through!
					auto BuildMeshOpenBoundaryVertMask = [](const FActualGpuMeshReadbackData& G, const FVector& Origin, TBitArray<>& OutOpenVerts)
					{
						const int32 NV = G.WorldPositions.Num();
						OutOpenVerts.Init(false, NV);
						if (NV == 0 || G.Indices.Num() < 3) return;
						constexpr double CellCm = 0.05;
						constexpr double TolSq = CellCm * CellCm;
						TArray<int32> ToW;
						ToW.Init(INDEX_NONE, NV);
						TArray<FVector> WPos;
						TMap<FInt64Vector, TArray<int32>> Grid;
						for (int32 v = 0; v < NV; ++v)
						{
							if (G.ValidSectionVertexMask.IsValidIndex(v) && !G.ValidSectionVertexMask[v]) continue;
							const FVector& P = G.WorldPositions[v];
							if (P.ContainsNaN()) continue;
							const FInt64Vector K(
								FMath::FloorToInt64((P.X - Origin.X) / CellCm),
								FMath::FloorToInt64((P.Y - Origin.Y) / CellCm),
								FMath::FloorToInt64((P.Z - Origin.Z) / CellCm));
							int32 Found = INDEX_NONE;
							for (int64 dz = -1; dz <= 1 && Found == INDEX_NONE; ++dz)
								for (int64 dy = -1; dy <= 1 && Found == INDEX_NONE; ++dy)
									for (int64 dx = -1; dx <= 1 && Found == INDEX_NONE; ++dx)
										if (const TArray<int32>* B = Grid.Find(K + FInt64Vector(dx, dy, dz)))
											for (int32 C : *B)
												if (FVector::DistSquared(P, WPos[C]) <= TolSq) { Found = C; break; }
							if (Found != INDEX_NONE) ToW[v] = Found;
							else { const int32 NW = WPos.Add(P); Grid.FindOrAdd(K).Add(NW); ToW[v] = NW; }
						}
						TMap<uint64, int32> EdgeCnt;
						for (int32 t = 0; t + 2 < G.Indices.Num(); t += 3)
						{
							const int32 I0 = static_cast<int32>(G.Indices[t]), I1 = static_cast<int32>(G.Indices[t + 1]), I2 = static_cast<int32>(G.Indices[t + 2]);
							if (!ToW.IsValidIndex(I0) || !ToW.IsValidIndex(I1) || !ToW.IsValidIndex(I2)) continue;
							const int32 W0 = ToW[I0], W1 = ToW[I1], W2 = ToW[I2];
							if (W0 == INDEX_NONE || W1 == INDEX_NONE || W2 == INDEX_NONE || W0 == W1 || W1 == W2 || W2 == W0) continue;
							const int32 E[3][2] = { { W0, W1 }, { W1, W2 }, { W2, W0 } };
							for (int32 e = 0; e < 3; ++e)
							{
								const uint32 Lo = static_cast<uint32>(FMath::Min(E[e][0], E[e][1]));
								const uint32 Hi = static_cast<uint32>(FMath::Max(E[e][0], E[e][1]));
								++EdgeCnt.FindOrAdd((static_cast<uint64>(Lo) << 32) | Hi);
							}
						}
						TBitArray<> WIsOpen(false, WPos.Num());
						for (const TPair<uint64, int32>& KV : EdgeCnt)
						{
							if (KV.Value == 1)
							{
								WIsOpen[static_cast<int32>(KV.Key >> 32)] = true;
								WIsOpen[static_cast<int32>(KV.Key & 0xFFFFFFFFu)] = true;
							}
						}
						for (int32 v = 0; v < NV; ++v)
						{
							if (ToW[v] != INDEX_NONE && WIsOpen[ToW[v]]) OutOpenVerts[v] = true;
						}
					};

					TBitArray<> TargetOpenVertMask;
					TBitArray<> BodyOpenVertMask;
					BuildMeshOpenBoundaryVertMask(TargetGpu, WorldFocusPoint, TargetOpenVertMask);
					BuildMeshOpenBoundaryVertMask(*BodyGpu, WorldFocusPoint, BodyOpenVertMask);

					struct FLocalBodyTri
					{
						FVector A, B, C;
						FVector OutNormal;
						FVector NA, NB, NC;
						bool bHasVertNormals = false;
						bool bTouchesOpenBodyCut = false;
					};
					constexpr double BodyGridCellCm = 2.5;
					constexpr double MaxBodyProxCm = 4.0;
					constexpr double MaxBodyProxSq = MaxBodyProxCm * MaxBodyProxCm;
					const double BodySearchSq = FMath::Square(static_cast<double>(SafeFocusRad * 1.6f) + MaxBodyProxCm);

					TArray<FLocalBodyTri> LocalBodyTris;
					TMap<FIntVector, TArray<int32>> BodyTriGrid;
					// Shift coordinates relative to WorldFocusPoint before cell quantization (LWC int32 overflow safety)
					// and clamp to the focus ROI box so a single giant/exploded triangle cannot OOM BodyTriGrid.
					const int32 MaxRoiCellRadius = FMath::CeilToInt32((static_cast<double>(SafeFocusRad * 1.6f) + MaxBodyProxCm) / BodyGridCellCm) + 2;
					auto ToBodyCell = [BodyGridCellCm, &WorldFocusPoint](const FVector& P) -> FIntVector
					{
						const FVector Rel = P - WorldFocusPoint;
						return FIntVector(
							FMath::FloorToInt32(Rel.X / BodyGridCellCm),
							FMath::FloorToInt32(Rel.Y / BodyGridCellCm),
							FMath::FloorToInt32(Rel.Z / BodyGridCellCm));
					};

					for (int32 t = 0; t + 2 < BodyGpu->Indices.Num(); t += 3)
					{
						const int32 B0 = static_cast<int32>(BodyGpu->Indices[t]);
						const int32 B1 = static_cast<int32>(BodyGpu->Indices[t + 1]);
						const int32 B2 = static_cast<int32>(BodyGpu->Indices[t + 2]);
						if (!BodyGpu->WorldPositions.IsValidIndex(B0) || !BodyGpu->WorldPositions.IsValidIndex(B1) || !BodyGpu->WorldPositions.IsValidIndex(B2)) continue;
						if (BodyGpu->ValidSectionVertexMask.IsValidIndex(B0) && !BodyGpu->ValidSectionVertexMask[B0]) continue;
						if (BodyGpu->ValidSectionVertexMask.IsValidIndex(B1) && !BodyGpu->ValidSectionVertexMask[B1]) continue;
						if (BodyGpu->ValidSectionVertexMask.IsValidIndex(B2) && !BodyGpu->ValidSectionVertexMask[B2]) continue;

						const FVector& PA = BodyGpu->WorldPositions[B0];
						const FVector& PB = BodyGpu->WorldPositions[B1];
						const FVector& PC = BodyGpu->WorldPositions[B2];
						if (PA.ContainsNaN() || PB.ContainsNaN() || PC.ContainsNaN()) continue;
						const FVector Cent = (PA + PB + PC) / 3.0;
						if (FVector::DistSquared(Cent, WorldFocusPoint) > BodySearchSq) continue;

						FVector GeoN = FVector::CrossProduct(PC - PA, PB - PA).GetSafeNormal();
						if (GeoN.IsNearlyZero()) continue;

						FLocalBodyTri Tri;
						Tri.A = PA; Tri.B = PB; Tri.C = PC;
						if (BodyGpu->WorldNormals.IsValidIndex(B0) && BodyGpu->WorldNormals.IsValidIndex(B1) && BodyGpu->WorldNormals.IsValidIndex(B2) &&
							!BodyGpu->WorldNormals[B0].ContainsNaN() && !BodyGpu->WorldNormals[B1].ContainsNaN() && !BodyGpu->WorldNormals[B2].ContainsNaN())
						{
							Tri.NA = BodyGpu->WorldNormals[B0].GetSafeNormal();
							Tri.NB = BodyGpu->WorldNormals[B1].GetSafeNormal();
							Tri.NC = BodyGpu->WorldNormals[B2].GetSafeNormal();
							const FVector AvgVN = (Tri.NA + Tri.NB + Tri.NC).GetSafeNormal();
							if (!AvgVN.IsNearlyZero())
							{
								if (FVector::DotProduct(GeoN, AvgVN) < 0.0) GeoN = -GeoN;
								Tri.bHasVertNormals = true;
							}
						}
						Tri.OutNormal = GeoN;
						Tri.bTouchesOpenBodyCut =
							(BodyOpenVertMask.IsValidIndex(B0) && BodyOpenVertMask[B0]) ||
							(BodyOpenVertMask.IsValidIndex(B1) && BodyOpenVertMask[B1]) ||
							(BodyOpenVertMask.IsValidIndex(B2) && BodyOpenVertMask[B2]);

						FIntVector CMin = ToBodyCell(PA.ComponentMin(PB).ComponentMin(PC));
						FIntVector CMax = ToBodyCell(PA.ComponentMax(PB).ComponentMax(PC));
						CMin.X = FMath::Max(CMin.X, -MaxRoiCellRadius);
						CMin.Y = FMath::Max(CMin.Y, -MaxRoiCellRadius);
						CMin.Z = FMath::Max(CMin.Z, -MaxRoiCellRadius);
						CMax.X = FMath::Min(CMax.X, MaxRoiCellRadius);
						CMax.Y = FMath::Min(CMax.Y, MaxRoiCellRadius);
						CMax.Z = FMath::Min(CMax.Z, MaxRoiCellRadius);
						if (CMin.X > CMax.X || CMin.Y > CMax.Y || CMin.Z > CMax.Z) continue;
						const int64 CellCount = static_cast<int64>(CMax.X - CMin.X + 1) * static_cast<int64>(CMax.Y - CMin.Y + 1) * static_cast<int64>(CMax.Z - CMin.Z + 1);
						if (CellCount > 4096) continue;

						const int32 TriIdx = LocalBodyTris.Add(Tri);
						for (int32 cz = CMin.Z; cz <= CMax.Z; ++cz)
						{
							for (int32 cy = CMin.Y; cy <= CMax.Y; ++cy)
							{
								for (int32 cx = CMin.X; cx <= CMax.X; ++cx)
								{
									BodyTriGrid.FindOrAdd(FIntVector(cx, cy, cz)).Add(TriIdx);
								}
							}
						}
					}

					if (LocalBodyTris.Num() > 0)
					{
						float MinClearMm = 9999.0f;
						int32 PokeCount = 0;
						TSet<int32> VisitedTris;
						for (int32 gv : FocusVertIndices)
						{
							const FVector& GP = TargetGpu.WorldPositions[gv];
							const bool bHasGN = TargetGpu.WorldNormals.IsValidIndex(gv) && !TargetGpu.WorldNormals[gv].ContainsNaN();
							const FVector GN = bHasGN ? TargetGpu.WorldNormals[gv].GetSafeNormal() : FVector::ZeroVector;
							const FIntVector BaseCell = ToBodyCell(GP);

							double BestDistSq = MaxBodyProxSq;
							FVector BestQ = FVector::ZeroVector;
							FVector BestNormalSum = FVector::ZeroVector;
							bool bBestTouchesOpenBodyCut = false;
							bool bFoundHit = false;
							VisitedTris.Reset();

							for (int32 dz = -2; dz <= 2; ++dz)
							{
								for (int32 dy = -2; dy <= 2; ++dy)
								{
									for (int32 dx = -2; dx <= 2; ++dx)
									{
										const TArray<int32>* Bucket = BodyTriGrid.Find(BaseCell + FIntVector(dx, dy, dz));
										if (!Bucket) continue;
										for (int32 TriIdx : *Bucket)
										{
											bool bAlready = false;
											VisitedTris.Add(TriIdx, &bAlready);
											if (bAlready) continue;

											const FLocalBodyTri& Tri = LocalBodyTris[TriIdx];
											// Reject opposite back-wall body triangles
											if (bHasGN && !GN.IsNearlyZero() && FVector::DotProduct(GN, Tri.OutNormal) < -0.15)
											{
												continue;
											}

											const FVector Q = FMath::ClosestPointOnTriangleToPoint(GP, Tri.A, Tri.B, Tri.C);
											const double D2 = FVector::DistSquared(GP, Q);
											const double TieEpsSq = FMath::Max(1.0e-4, BestDistSq * 2.0e-3 + 1.0e-4);
											if (D2 > BestDistSq + TieEpsSq) continue;

											FVector UseN = Tri.OutNormal;
											if (Tri.bHasVertNormals)
											{
												// Direct silent 3D barycentric solve (avoids FMath::ComputeBaryCentric2D LogUnrealMath warning spam on sliver tris)
												const FVector V0 = Tri.B - Tri.A;
												const FVector V1 = Tri.C - Tri.A;
												const FVector V2 = Q - Tri.A;
												const double D00 = FVector::DotProduct(V0, V0);
												const double D01 = FVector::DotProduct(V0, V1);
												const double D11 = FVector::DotProduct(V1, V1);
												const double D20 = FVector::DotProduct(V2, V0);
												const double D21 = FVector::DotProduct(V2, V1);
												const double Denom = D00 * D11 - D01 * D01;
												if (FMath::Abs(Denom) > 1.0e-12)
												{
													const double BaryV = (D11 * D20 - D01 * D21) / Denom;
													const double BaryW = (D00 * D21 - D01 * D20) / Denom;
													const double BaryU = 1.0 - BaryV - BaryW;
													if (FMath::IsFinite(BaryU) && FMath::IsFinite(BaryV) && FMath::IsFinite(BaryW) &&
														BaryU >= -0.02 && BaryV >= -0.02 && BaryW >= -0.02)
													{
														const FVector InterpN = (Tri.NA * BaryU + Tri.NB * BaryV + Tri.NC * BaryW).GetSafeNormal();
														if (!InterpN.IsNearlyZero() && FVector::DotProduct(InterpN, Tri.OutNormal) > 0.25)
														{
															UseN = InterpN;
														}
													}
												}
											}

											if (!bFoundHit || D2 + TieEpsSq < BestDistSq)
											{
												BestDistSq = D2;
												BestQ = Q;
												BestNormalSum = UseN;
												bBestTouchesOpenBodyCut = Tri.bTouchesOpenBodyCut;
												bFoundHit = true;
											}
											else
											{
												BestNormalSum += UseN;
												bBestTouchesOpenBodyCut = bBestTouchesOpenBodyCut || Tri.bTouchesOpenBodyCut;
												if (D2 < BestDistSq)
												{
													BestDistSq = D2;
													BestQ = Q;
												}
											}
										}
									}
								}
							}

							if (bFoundHit && BestDistSq <= MaxBodyProxSq)
							{
								const FVector FinalN = BestNormalSum.GetSafeNormal();
								if (!FinalN.IsNearlyZero())
								{
									float SignedMm = static_cast<float>(FVector::DotProduct(GP - BestQ, FinalN) * 10.0);
									if (FMath::IsFinite(SignedMm))
									{
										// Confirm interior penetration via 1D signed ray winding so points outside thin shells
										// or opposing cleavage/axilla/ear crevices never false-fire from a single tangent plane dot test.
										if (SignedMm < -0.5f && LocalBodyTris.Num() >= 4 && VisitedTris.Num() > 0)
										{
											TArray<int32, TInlineAllocator<64>> CandTris;
											CandTris.Reserve(VisitedTris.Num());
											for (int32 TIdx : VisitedTris)
											{
												CandTris.Add(TIdx);
											}
											FVector RayDir = (BestQ - GP).GetSafeNormal();
											if (RayDir.IsNearlyZero()) RayDir = FinalN;
											const double MaxRayCm = FMath::Max(FMath::Sqrt(MaxBodyProxSq) * 2.0, 8.0);
											const bool bConfirmedInterior = ConfirmInteriorPointBySignedRayWinding(
												GP,
												RayDir,
												MaxRayCm,
												CandTris,
												[&](int32 TriIdx, FVector& OutP0, FVector& OutP1, FVector& OutP2, FVector& OutUnitN) -> bool
												{
													if (!LocalBodyTris.IsValidIndex(TriIdx)) return false;
													const FLocalBodyTri& T = LocalBodyTris[TriIdx];
													OutP0 = T.A;
													OutP1 = T.B;
													OutP2 = T.C;
													OutUnitN = T.OutNormal;
													return !OutUnitN.IsNearlyZero();
												});
											if (!bConfirmedInterior)
											{
												SignedMm = FMath::Abs(SignedMm);
											}
										}
										const bool bTargetIsOpenRim = TargetOpenVertMask.IsValidIndex(gv) && TargetOpenVertMask[gv];
										const bool bExcludeOpenCollarFalsePoke =
											(SignedMm < -0.5f) &&
											(bBestTouchesOpenBodyCut ||
											 (bTargetIsOpenRim && bHasGN && !GN.IsNearlyZero() && FVector::DotProduct(GN, FinalN) < 0.55));
										if (bExcludeOpenCollarFalsePoke)
										{
											++Stamp.OpenBoundaryExcludedPokeCount;
										}
										else
										{
											MinClearMm = FMath::Min(MinClearMm, SignedMm);
											if (SignedMm < -0.5f)
											{
												++PokeCount;
												FOpticsVertexOffender Off;
												Off.VertexIndex = gv;
												Off.IssueType = TEXT("MESH_GARMENT_POKE_THROUGH");
												Off.RegionName = TEXT("FocusROI");
												Off.LocationCm = GP;
												Off.SeverityMm = FMath::Abs(SignedMm);
												Off.SecondaryMetricMm = SignedMm;
												Off.Detail = FString::Printf(TEXT("Vertex %d penetrates body surface by %.2f mm."), gv, FMath::Abs(SignedMm));
												PushBoundedOpticsOffender(Stamp.TopOffenders, MoveTemp(Off), 64);
											}
										}
									}
								}
							}
						}
						if (MinClearMm < 9998.0f)
						{
							Stamp.GpuMinGarmentToBodyClearanceMm = MinClearMm;
							Stamp.bMeasuredGarmentBodyClearance = true;
							Stamp.GpuPokeThroughVertexCount = PokeCount;
						}
					}
				}
			}
		}

		// Stage 2: G-Buffer AOV capture (hardware GPU RHI or software fallback)
		// When OptionalUnderlyingBodyComponent is supplied, capture TargetOnlyAov for pinhole/relief/BaseColor
		// metrology so underlying skin pixels cannot hide garment tears or contaminate garment material stats,
		// while still rendering Target + Body together in Aov for the visual diagnostic strip.
		FAovFrame Aov;
		FAovFrame TargetOnlyAov;
		const bool bWantStrip = !OptionalDiagnosticStripPngPath.IsEmpty();
		bool bCapturedTargetOnly = false;
		if (bHasHardwareRhi)
		{
			TArray<UPrimitiveComponent*> CompsToDraw;
			CompsToDraw.Add(TargetComponent);
			if (OptionalUnderlyingBodyComponent) CompsToDraw.Add(OptionalUnderlyingBodyComponent);
			Stamp.bCapturedGbufferAovs = Session.CaptureAovFrame(
				CompsToDraw,
				EvalCamLoc,
				EvalCamRot,
				/*bOrtho=*/false,
				SafeFov,
				/*bBase=*/true,
				/*bHdr=*/true,
				Aov);
			if (OptionalUnderlyingBodyComponent && Stamp.bCapturedGbufferAovs)
			{
				TArray<UPrimitiveComponent*> TargetOnlyComps = { TargetComponent };
				bCapturedTargetOnly = Session.CaptureAovFrame(
					TargetOnlyComps,
					EvalCamLoc,
					EvalCamRot,
					/*bOrtho=*/false,
					SafeFov,
					/*bBase=*/true,
					/*bHdr=*/true,
					TargetOnlyAov);
			}
		}
		else if (TargetGpuPtr)
		{
			TArray<const FActualGpuMeshReadbackData*> Geoms = { TargetGpuPtr };
			if (OptionalUnderlyingBodyComponent)
			{
				if (const FActualGpuMeshReadbackData* BG = Session.GetOrReadGeometry(OptionalUnderlyingBodyComponent))
				{
					Geoms.Add(BG);
				}
			}
			FCaptureSession::SoftwareRasterizeAovFrame(Geoms, EvalCamLoc, EvalCamRot, /*bOrtho=*/false, SafeFov, Session.GetResolution(), Aov);
			Stamp.bCapturedGbufferAovs = true;
			if (OptionalUnderlyingBodyComponent)
			{
				TArray<const FActualGpuMeshReadbackData*> TargetOnlyGeoms = { TargetGpuPtr };
				FCaptureSession::SoftwareRasterizeAovFrame(TargetOnlyGeoms, EvalCamLoc, EvalCamRot, /*bOrtho=*/false, SafeFov, Session.GetResolution(), TargetOnlyAov);
				bCapturedTargetOnly = true;
			}
		}

		const FAovFrame& RawMetricsAov = bCapturedTargetOnly ? TargetOnlyAov : Aov;
		// Snapshot unmodified opaque/masked GPU depths BEFORE MergeSoftwareTranslucentIntoAovFrame mutates Aov
		// (when !bCapturedTargetOnly, RawMetricsAov aliases Aov!).
		TArray<float> PreMergeRawGpuDepths;
		if (bHasHardwareRhi && Stamp.bCapturedGbufferAovs && RawMetricsAov.DepthPixels.Num() == RawMetricsAov.Width * RawMetricsAov.Height)
		{
			PreMergeRawGpuDepths.SetNumUninitialized(RawMetricsAov.DepthPixels.Num());
			for (int32 pi = 0; pi < RawMetricsAov.DepthPixels.Num(); ++pi)
			{
				PreMergeRawGpuDepths[pi] = RawMetricsAov.DepthPixels[pi].R;
			}
		}
		FAovFrame DitherPatchedMetricsAov;
		const FAovFrame* MetricsAovPtr = &RawMetricsAov;
		if (bHasHardwareRhi &&
			Stamp.bCapturedGbufferAovs &&
			TargetGpuPtr != nullptr &&
			TargetGpuPtr->Indices.Num() >= 3 &&
			RawMetricsAov.DepthPixels.Num() == RawMetricsAov.Width * RawMetricsAov.Height)
		{
			const bool bTargetIsDithered = ComponentUsesDitheredMaskedOpacity(TargetComponent);
			const bool bTargetHasTranslucent = DoesComponentUseAnyTranslucentMaterial(TargetComponent);
			if (bTargetHasTranslucent)
			{
				// UE 5.9 omits BLEND_Translucent / sheer / glass materials from opaque SCS_SceneDepth;
				// supplement depth & geometric normals from live GPU VRAM while preserving live GPU HDR shading
				// and protecting opaque normal-mapped pixels on mixed meshes (e.g. MetaHuman Face tearlines) with a 0.25 cm bias!
				const float TranslucentBiasCm = IsComponentPurelyTranslucentMaterial(TargetComponent) ? 0.0f : 0.25f;
				const TArray<const FActualGpuMeshReadbackData*> SingleG = { TargetGpuPtr };
				DitherPatchedMetricsAov = RawMetricsAov;
				MergeSoftwareTranslucentIntoAovFrame(
					DitherPatchedMetricsAov,
					SingleG,
					EvalCamLoc,
					EvalCamRot,
					/*bOrthographic=*/false,
					SafeFov,
					RawMetricsAov.Width,
					5.0e5f,
					/*bPreserveExistingHdr=*/true,
					nullptr,
					TranslucentBiasCm);
				MetricsAovPtr = &DitherPatchedMetricsAov;
				if (Aov.DepthPixels.Num() == Aov.Width * Aov.Height)
				{
					MergeSoftwareTranslucentIntoAovFrame(
						Aov,
						SingleG,
						EvalCamLoc,
						EvalCamRot,
						/*bOrthographic=*/false,
						SafeFov,
						Aov.Width,
						5.0e5f,
						/*bPreserveExistingHdr=*/true,
						nullptr,
						TranslucentBiasCm);
				}
			}
			else if (bTargetIsDithered)
			{
				// Screen-door DitherOpacityMask intentionally discards ~50% of checkerboard pixels in SCS_SceneDepth;
				// supplement dither holes from live GPU VRAM triangle coverage so real mesh tears still fire while dither sheer passes!
				DitherPatchedMetricsAov = RawMetricsAov;
				FAovFrame SoftCover;
				TArray<const FActualGpuMeshReadbackData*> SingleG = { TargetGpuPtr };
				FCaptureSession::SoftwareRasterizeAovFrame(SingleG, EvalCamLoc, EvalCamRot, /*bOrtho=*/false, SafeFov, RawMetricsAov.Width, SoftCover);
				const int32 NumPx = RawMetricsAov.Width * RawMetricsAov.Height;
				if (SoftCover.DepthPixels.Num() == NumPx && SoftCover.NormalPixels.Num() == NumPx)
				{
					for (int32 pi = 0; pi < NumPx; ++pi)
					{
						const float GpuD = DitherPatchedMetricsAov.DepthPixels[pi].R;
						const float SwD = SoftCover.DepthPixels[pi].R;
						if (FMath::IsFinite(SwD) && SwD > 0.5f && SwD < 5.0e5f &&
							(!FMath::IsFinite(GpuD) || GpuD <= 0.5f || GpuD >= 5.0e5f || SwD + 0.25f < GpuD))
						{
							DitherPatchedMetricsAov.DepthPixels[pi] = SoftCover.DepthPixels[pi];
							if (DitherPatchedMetricsAov.NormalPixels.Num() == NumPx)
							{
								DitherPatchedMetricsAov.NormalPixels[pi] = SoftCover.NormalPixels[pi];
							}
						}
					}
					MetricsAovPtr = &DitherPatchedMetricsAov;
				}
			}
		}
		const FAovFrame& MetricsAov = *MetricsAovPtr;
		if (Stamp.bCapturedGbufferAovs && MetricsAov.DepthPixels.Num() == MetricsAov.Width * MetricsAov.Height)
		{
			const int32 W = MetricsAov.Width;
			const int32 H = MetricsAov.Height;
			const int32 TotalPx = W * H;

			const float DepthCeiling = MetricsAov.bOrthographic ? 65000.0f : 5.0e5f;
			double MinD = 1.0e12;
			for (const FLinearColor& D : MetricsAov.DepthPixels)
			{
				if (FMath::IsFinite(D.R) && D.R > 0.5f && D.R < DepthCeiling)
				{
					MinD = FMath::Min(MinD, static_cast<double>(D.R));
				}
			}
			const double MaxFgD = (MinD < 1.0e11) ? (MinD + 500.0) : 1000.0;

			TArray<bool> IsFg;
			IsFg.SetNumZeroed(TotalPx);
			TArray<bool> DefectMaskPixels;
			DefectMaskPixels.SetNumZeroed(TotalPx);
			TArray<FVector> PixWorldNormals;
			PixWorldNormals.Init(EvalOutAxis, TotalPx);
			TArray<bool> PixInMicroPatch;
			PixInMicroPatch.SetNumZeroed(TotalPx);

			const FRotationMatrix CamBasis(EvalCamRot);
			const FVector CamFwd = CamBasis.GetScaledAxis(EAxis::X);
			const FVector CamRight = CamBasis.GetScaledAxis(EAxis::Y);
			const FVector CamUp = CamBasis.GetScaledAxis(EAxis::Z);
			const double TanHalfFov = FMath::Tan(FMath::DegreesToRadians(static_cast<double>(SafeFov) * 0.5));
			const double OuterRingMinCm = FMath::Min(1.25, static_cast<double>(SafeFocusRad) * 0.45);
			const double OuterRingMaxCm = FMath::Min(2.35, static_cast<double>(SafeFocusRad));
			const double MicroPatchRadCm = FMath::Min(2.20, static_cast<double>(SafeFocusRad));
			const double InnerCrownRadCm = FMath::Min(0.65, static_cast<double>(SafeFocusRad) * 0.25);

			TArray<FVector> GbufAnnulusUVW;
			FVector GbufRingNormalAccum = FVector::ZeroVector;
			double GbufCrownPeakCm = -1.0e18;
			bool bFoundGbufCrown = false;

			int32 FgPixels = 0;
			int32 PinholeCount = 0;
			float MaxNormalStep = 0.0f;

			for (int32 y = 0; y < H; ++y)
			{
				const double V_ndc = 1.0 - ((static_cast<double>(y) + 0.5) / static_cast<double>(H)) * 2.0;
				for (int32 x = 0; x < W; ++x)
				{
					const int32 Idx = y * W + x;
					const float D = MetricsAov.DepthPixels[Idx].R;
					if (!FMath::IsFinite(D) || D <= 0.5f || D >= MaxFgD) continue;
					IsFg[Idx] = true;
					++FgPixels;

					FVector PixN = EvalOutAxis;
					if (MetricsAov.NormalPixels.Num() == TotalPx)
					{
						PixN = FVector(MetricsAov.NormalPixels[Idx].R, MetricsAov.NormalPixels[Idx].G, MetricsAov.NormalPixels[Idx].B);
						if (!PixN.Normalize()) PixN = EvalOutAxis;
					}
					PixWorldNormals[Idx] = PixN;

					const double U_ndc = ((static_cast<double>(x) + 0.5) / static_cast<double>(W)) * 2.0 - 1.0;
					const FVector UnprojWorld = EvalCamLoc + static_cast<double>(D) * (CamFwd + CamRight * (U_ndc * TanHalfFov) + CamUp * (V_ndc * TanHalfFov));
					const FVector Rel = UnprojWorld - WorldFocusPoint;
					if (Rel.SizeSquared() > FMath::Square(static_cast<double>(SafeFocusRad))) continue;

					const double HCm = FVector::DotProduct(Rel, EvalOutAxis);
					const double UCm = FVector::DotProduct(Rel, TanU);
					const double VCm = FVector::DotProduct(Rel, TanV);
					const double RPerp = FMath::Sqrt(UCm * UCm + VCm * VCm);
					if (RPerp <= MicroPatchRadCm) PixInMicroPatch[Idx] = true;
					if (RPerp <= InnerCrownRadCm && HCm > GbufCrownPeakCm)
					{
						GbufCrownPeakCm = HCm;
						bFoundGbufCrown = true;
					}
					if (RPerp >= OuterRingMinCm && RPerp <= OuterRingMaxCm)
					{
						GbufAnnulusUVW.Add(FVector(UCm, VCm, HCm));
						GbufRingNormalAccum += PixN;
					}
				}
			}

			if (bFoundGbufCrown && GbufAnnulusUVW.Num() > 0)
			{
				Stamp.GbufferLocalApexProminenceMm = static_cast<float>((GbufCrownPeakCm - EvaluateTiltInvariantAnnularBaselineCm(GbufAnnulusUVW)) * 10.0);
			}
			const FVector GbufRefNormal = GbufRingNormalAccum.IsNearlyZero() ? EvalOutAxis : GbufRingNormalAccum.GetSafeNormal();

			// Detect both 1-px pinholes and small multi-pixel interior micro-tears via border-seeded exterior BFS
			// (ignores large anatomical openings such as arm-to-torso gaps whose enclosed area exceeds MaxHoleAreaPx).
			{
				TArray<uint8> BgVisited;
				BgVisited.SetNumZeroed(TotalPx);
				TArray<int32> BfsQueue;
				BfsQueue.Reserve(TotalPx / 4);
				auto PushExterior = [&](int32 Idx)
				{
					if (!IsFg[Idx] && !BgVisited[Idx])
					{
						BgVisited[Idx] = 1;
						BfsQueue.Add(Idx);
					}
				};
				for (int32 x = 0; x < W; ++x)
				{
					PushExterior(x);
					PushExterior((H - 1) * W + x);
				}
				for (int32 y = 1; y < H - 1; ++y)
				{
					PushExterior(y * W);
					PushExterior(y * W + (W - 1));
				}
				for (int32 q = 0; q < BfsQueue.Num(); ++q)
				{
					const int32 Cur = BfsQueue[q];
					const int32 cx = Cur % W;
					const int32 cy = Cur / W;
					if (cx > 0) PushExterior(Cur - 1);
					if (cx + 1 < W) PushExterior(Cur + 1);
					if (cy > 0) PushExterior(Cur - W);
					if (cy + 1 < H) PushExterior(Cur + W);
				}

				const int32 MaxHoleAreaPx = FMath::Clamp((W * H) / 1024, 16, 128);
				TArray<int32> CompPixels;
				for (int32 y = 1; y < H - 1; ++y)
				{
					for (int32 x = 1; x < W - 1; ++x)
					{
						const int32 StartIdx = y * W + x;
						if (IsFg[StartIdx] || BgVisited[StartIdx]) continue;
						CompPixels.Reset();
						BgVisited[StartIdx] = 2;
						CompPixels.Add(StartIdx);
						for (int32 q = 0; q < CompPixels.Num(); ++q)
						{
							const int32 Cur = CompPixels[q];
							const int32 cx = Cur % W;
							const int32 cy = Cur / W;
							const int32 Nbrs[4] = {
								(cx > 0) ? (Cur - 1) : -1,
								(cx + 1 < W) ? (Cur + 1) : -1,
								(cy > 0) ? (Cur - W) : -1,
								(cy + 1 < H) ? (Cur + W) : -1
							};
							for (int32 n : Nbrs)
							{
								if (n >= 0 && !IsFg[n] && !BgVisited[n])
								{
									BgVisited[n] = 2;
									CompPixels.Add(n);
								}
							}
						}
						if (CompPixels.Num() <= MaxHoleAreaPx)
						{
							PinholeCount += CompPixels.Num();
							for (int32 p : CompPixels)
							{
								DefectMaskPixels[p] = true;
							}
						}
					}
				}
			}

			double MicroAngleSumDeg = 0.0;
			int32 MicroPairCount = 0;
			for (int32 y = 1; y < H - 1; ++y)
			{
				const double V_ndc = 1.0 - ((static_cast<double>(y) + 0.5) / static_cast<double>(H)) * 2.0;
				for (int32 x = 1; x < W - 1; ++x)
				{
					const int32 Idx = y * W + x;
					if (IsFg[Idx] && MetricsAov.NormalPixels.Num() == TotalPx)
					{
						const FVector& N0 = PixWorldNormals[Idx];
						if (IsFg[Idx + 1])
						{
							const float Ang = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(N0, PixWorldNormals[Idx + 1]), -1.0, 1.0))));
							MaxNormalStep = FMath::Max(MaxNormalStep, Ang);
						}
						if (IsFg[Idx + W])
						{
							const float Ang = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(N0, PixWorldNormals[Idx + W]), -1.0, 1.0))));
							MaxNormalStep = FMath::Max(MaxNormalStep, Ang);
						}

						if (PixInMicroPatch[Idx])
						{
							const double U_ndc = ((static_cast<double>(x) + 0.5) / static_cast<double>(W)) * 2.0 - 1.0;
							const FVector UnprojWorld = EvalCamLoc + static_cast<double>(MetricsAov.DepthPixels[Idx].R) * (CamFwd + CamRight * (U_ndc * TanHalfFov) + CamUp * (V_ndc * TanHalfFov));
							const FVector Rel = UnprojWorld - WorldFocusPoint;
							const double RPerp = (Rel - EvalOutAxis * FVector::DotProduct(Rel, EvalOutAxis)).Size();
							if (RPerp <= FMath::Min(1.25, static_cast<double>(SafeFocusRad) * 0.45))
							{
								const float PixTiltDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(N0, GbufRefNormal), -1.0, 1.0))));
								Stamp.GbufferMaxWorldNormalTiltDeg = FMath::Max(Stamp.GbufferMaxWorldNormalTiltDeg, PixTiltDeg);
							}
							if (PixInMicroPatch[Idx + 1] && FMath::Abs(MetricsAov.DepthPixels[Idx].R - MetricsAov.DepthPixels[Idx + 1].R) < 0.25f)
							{
								MicroAngleSumDeg += FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(N0, PixWorldNormals[Idx + 1]), -1.0, 1.0)));
								++MicroPairCount;
							}
							if (PixInMicroPatch[Idx + W] && FMath::Abs(MetricsAov.DepthPixels[Idx].R - MetricsAov.DepthPixels[Idx + W].R) < 0.25f)
							{
								MicroAngleSumDeg += FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(N0, PixWorldNormals[Idx + W]), -1.0, 1.0)));
								++MicroPairCount;
							}
						}
					}
				}
			}
			if (MicroPairCount > 0)
			{
				Stamp.GbufferMicroNormalRoughnessDeg = static_cast<float>(MicroAngleSumDeg / static_cast<double>(MicroPairCount));
			}

			Stamp.GbufferTargetForegroundPixelCount = FgPixels;
			Stamp.GbufferBackgroundPinholePixelCount = PinholeCount;
			Stamp.GbufferMaxAdjacentNormalStepDeg = MaxNormalStep;

			const FBaseColorStats BCStats = EvaluateBaseColorAndHdrOptics(MetricsAov.BaseColorPixels, MetricsAov.HdrColorPixels, IsFg, W, H, TargetComponent);
			Stamp.GbufferBaseColorMeanLuminance = BCStats.MeanLuminance;
			Stamp.GbufferBaseColorDarkCoalRatio = BCStats.DarkCoalRatio;
			Stamp.GbufferBaseColorBlownWhiteRatio = BCStats.BlownWhiteRatio;
			Stamp.GbufferHdrClippedPixelRatio = BCStats.HdrClippedRatio;
			Stamp.GbufferFallbackCheckerboardScore = BCStats.CheckerboardScore;
			Stamp.bGbufferFallbackMaterialDetected = BCStats.bFallbackDetected ||
				CheckComponentHasFallbackOrInvalidMaterial(TargetComponent, Session.HasHardwareRhi());

			// 2-px frame-border crop guard: check if strict camera-facing focus ROI vertices project outside [-0.98, +0.98] NDC.
			if (TargetGpuPtr && Stamp.FocusRegionVertexCount >= 8)
			{
				const double StrictCropRadSq = FMath::Square(static_cast<double>(SafeFocusRad * 0.85f));
				int32 FrontFacingStrictVerts = 0;
				int32 CroppedStrictVerts = 0;
				for (int32 fv = 0; fv < TargetGpuPtr->WorldPositions.Num(); ++fv)
				{
					if (TargetGpuPtr->ValidSectionVertexMask.IsValidIndex(fv) && !TargetGpuPtr->ValidSectionVertexMask[fv]) continue;
					const FVector& WP = TargetGpuPtr->WorldPositions[fv];
					if (WP.ContainsNaN() || FVector::DistSquared(WP, WorldFocusPoint) > StrictCropRadSq) continue;
					if (TargetGpuPtr->WorldNormals.IsValidIndex(fv))
					{
						const FVector& WN = TargetGpuPtr->WorldNormals[fv];
						if (!WN.ContainsNaN() && FVector::DotProduct(WN, -CamFwd) < 0.15) continue;
					}
					const FVector RelCam = WP - EvalCamLoc;
					const double ZDepth = FVector::DotProduct(RelCam, CamFwd);
					if (ZDepth <= 0.5)
					{
						++FrontFacingStrictVerts;
						++CroppedStrictVerts;
						continue;
					}
					++FrontFacingStrictVerts;
					const double InvDen = 1.0 / (ZDepth * FMath::Max(TanHalfFov, 1.0e-4));
					const double UNdc = FVector::DotProduct(RelCam, CamRight) * InvDen;
					const double VNdc = FVector::DotProduct(RelCam, CamUp) * InvDen;
					const double BorderNdc = 1.0 - (4.0 / static_cast<double>(FMath::Max(W, 16)));
					if (FMath::Abs(UNdc) >= BorderNdc || FMath::Abs(VNdc) >= BorderNdc)
					{
						++CroppedStrictVerts;
					}
				}
				if (FrontFacingStrictVerts >= 8 && CroppedStrictVerts * 10 > FrontFacingStrictVerts)
				{
					Stamp.bRoiCroppedAtFrameBorder = true;
				}
			}

			// Hardware G-Buffer Roughness & Subsurface/Thin-Surface luminance response.
			if (bHasHardwareRhi && FgPixels > 0)
			{
				TArray<UPrimitiveComponent*> SingleTarget = { TargetComponent };
				TArray<FLinearColor> RoughPixels;
				if (Session.CaptureBufferVisualizationPass(SingleTarget, EvalCamLoc, EvalCamRot, /*bOrtho=*/false, SafeFov, FName(TEXT("Roughness")), RoughPixels) &&
					RoughPixels.Num() == TotalPx &&
					PreMergeRawGpuDepths.Num() == TotalPx)
				{
					// Gate deferred Roughness sampling strictly on pre-merge opaque/masked GPU depth hits
					// so software-filled translucent / dither-hole pixels never inject clear-value 0.0f roughness!
					auto IsOpaqueGpuRoughFg = [&](int32 PixIdx) -> bool
					{
						const float RawD = PreMergeRawGpuDepths[PixIdx];
						return FMath::IsFinite(RawD) && RawD > 0.5f && RawD < MaxFgD;
					};
					TArray<float> RoughSamples;
					for (int32 pi = 0; pi < TotalPx; ++pi)
					{
						if (PixInMicroPatch[pi] && IsOpaqueGpuRoughFg(pi))
						{
							const float RVal = RoughPixels[pi].R;
							if (FMath::IsFinite(RVal)) RoughSamples.Add(FMath::Clamp(RVal, 0.0f, 1.0f));
						}
					}
					if (RoughSamples.Num() < 8)
					{
						RoughSamples.Reset();
						for (int32 pi = 0; pi < TotalPx; ++pi)
						{
							if (IsFg[pi] && IsOpaqueGpuRoughFg(pi))
							{
								const float RVal = RoughPixels[pi].R;
								if (FMath::IsFinite(RVal)) RoughSamples.Add(FMath::Clamp(RVal, 0.0f, 1.0f));
							}
						}
					}
					if (RoughSamples.Num() > 0)
					{
						RoughSamples.Sort();
						double RSum = 0.0;
						for (float V : RoughSamples) RSum += V;
						Stamp.GbufferRoughnessMean = static_cast<float>(RSum / static_cast<double>(RoughSamples.Num()));
						Stamp.GbufferRoughnessP10 = RoughSamples[FMath::Clamp((RoughSamples.Num() * 10) / 100, 0, RoughSamples.Num() - 1)];
					}
				}

				bool bUsesSubsurfaceOrThin = false;
				for (int32 m = 0; m < TargetComponent->GetNumMaterials(); ++m)
				{
					if (UMaterialInterface* MatIf = TargetComponent->GetMaterial(m))
					{
						const FMaterialShadingModelField SM = MatIf->GetShadingModels();
						if (MatIf->IsThinSurface() ||
							SM.HasShadingModel(MSM_Subsurface) ||
							SM.HasShadingModel(MSM_PreintegratedSkin) ||
							SM.HasShadingModel(MSM_SubsurfaceProfile) ||
							SM.HasShadingModel(MSM_TwoSidedFoliage))
						{
							bUsesSubsurfaceOrThin = true;
							break;
						}
					}
				}
				if (bUsesSubsurfaceOrThin && MetricsAov.HdrColorPixels.Num() == TotalPx)
				{
					FCaptureShowFlagOverrides NoSssFlags;
					NoSssFlags.bSubsurfaceScattering = false;
					TArray<FLinearColor> NoSssHdr;
					if (Session.CaptureHdrPassWithShowFlags(SingleTarget, EvalCamLoc, EvalCamRot, /*bOrtho=*/false, SafeFov, NoSssFlags, NoSssHdr) &&
						NoSssHdr.Num() == TotalPx)
					{
						double FullLumSum = 0.0;
						double DiffLumSum = 0.0;
						for (int32 pi = 0; pi < TotalPx; ++pi)
						{
							if (!IsFg[pi]) continue;
							const double LFull = LinearLuminance(MetricsAov.HdrColorPixels[pi]);
							const double LNoSss = LinearLuminance(NoSssHdr[pi]);
							if (FMath::IsFinite(LFull) && FMath::IsFinite(LNoSss))
							{
								FullLumSum += LFull;
								DiffLumSum += FMath::Abs(LFull - LNoSss);
							}
						}
						if (FullLumSum > 1.0e-4)
						{
							Stamp.GbufferSubsurfaceLuminanceRatio = static_cast<float>(FMath::Clamp(DiffLumSum / FullLumSum, 0.0, 2.0));
						}
					}
				}
			}

			if (bWantStrip)
			{
				const FString Footer = FString::Printf(
					TEXT("%s | VRAM=%s LOD=%d Fold=%d Dihed=%.1fdeg Strain=[%.2f..%.2f] Poke=%d MicroN=%.2fdeg Fallback=%s"),
					*TargetComponent->GetName(),
					Stamp.bReadActualGpuSkinCacheVram ? TEXT("YES") : TEXT("CPU"),
					Stamp.ActiveRenderedLOD,
					Stamp.GpuFoldedOrDegenerateTriangleCount,
					Stamp.GpuMaxDihedralCreaseDeg,
					Stamp.GpuMinEdgeCompressionRatio,
					Stamp.GpuMaxEdgeStretchRatio,
					Stamp.GpuPokeThroughVertexCount,
					Stamp.GbufferMicroNormalRoughnessDeg,
					Stamp.bGbufferFallbackMaterialDetected ? TEXT("YES") : TEXT("NO"));

				if (ComposeDiagnosticStripPng(
					OptionalDiagnosticStripPngPath,
					Aov,
					TargetGpuPtr,
					PerVertStrain.Num() > 0 ? &PerVertStrain : nullptr,
					PerVertExcursionMm.Num() > 0 ? &PerVertExcursionMm : nullptr,
					&DefectMaskPixels,
					nullptr,
					Stamp.bGbufferFallbackMaterialDetected,
					Footer))
				{
					Stamp.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(OptionalDiagnosticStripPngPath);
				}
			}
		}

		if (Stamp.GpuFoldedOrDegenerateTriangleCount > 0)
		{
			FOpticsVertexOffender Off;
			Off.IssueType = TEXT("MESH_FOLDED_OR_DEGENERATE_TRIANGLES");
			Off.RegionName = TEXT("FocusROI");
			Off.LocationCm = Stamp.GpuApexWorldLocation;
			Off.SeverityMm = static_cast<float>(Stamp.GpuFoldedOrDegenerateTriangleCount);
			Off.SecondaryMetricMm = Stamp.GpuMaxDihedralCreaseDeg;
			Off.Detail = FString::Printf(TEXT("%d folded/degenerate triangles (max dihedral %.1f deg)."), Stamp.GpuFoldedOrDegenerateTriangleCount, Stamp.GpuMaxDihedralCreaseDeg);
			Stamp.TopOffenders.Add(MoveTemp(Off));
		}
		if (Stamp.GpuInvertedVertexNormalCount > 0)
		{
			FOpticsVertexOffender Off;
			Off.IssueType = TEXT("MESH_INVERTED_OR_STALE_SHADING_NORMALS");
			Off.RegionName = TEXT("FocusROI");
			Off.LocationCm = Stamp.GpuApexWorldLocation;
			Off.SeverityMm = static_cast<float>(Stamp.GpuInvertedVertexNormalCount);
			Off.SecondaryMetricMm = Stamp.GpuShadingVsSmoothGeoNormalP95Deg;
			Off.Detail = FString::Printf(TEXT("%d inverted vertex normals (ShadingVsGeoP95=%.1f deg)."), Stamp.GpuInvertedVertexNormalCount, Stamp.GpuShadingVsSmoothGeoNormalP95Deg);
			Stamp.TopOffenders.Add(MoveTemp(Off));
		}
		if (Stamp.bGbufferFallbackMaterialDetected)
		{
			FOpticsVertexOffender Off;
			Off.IssueType = TEXT("WORLD_GRID_FALLBACK_MATERIAL");
			Off.RegionName = TEXT("GBuffer");
			Off.LocationCm = Stamp.GpuApexWorldLocation;
			Off.SeverityMm = Stamp.GbufferFallbackCheckerboardScore * 100.0f;
			Off.Detail = FString::Printf(TEXT("Fallback/WorldGridMaterial detected (checkerboardScore=%.3f)."), Stamp.GbufferFallbackCheckerboardScore);
			Stamp.TopOffenders.Add(MoveTemp(Off));
		}
		FinalizeTopOpticsOffenders(Stamp.TopOffenders, 16);
		{
			TArray<FString> StampCodes;
			if (Stamp.RenderedVertexCount == 0 || Stamp.GbufferTargetForegroundPixelCount == 0) StampCodes.Add(TEXT("MESH_EMPTY_OR_NOT_VISIBLE"));
			if (Stamp.bGbufferFallbackMaterialDetected) StampCodes.Add(TEXT("WORLD_GRID_FALLBACK_MATERIAL"));
			if (Stamp.GpuPokeThroughVertexCount > 0) StampCodes.Add(TEXT("MESH_GARMENT_POKE_THROUGH"));
			if (Stamp.GpuFoldedOrDegenerateTriangleCount > 0) StampCodes.Add(TEXT("MESH_FOLDED_OR_DEGENERATE_TRIANGLES"));
			if (Stamp.GpuInvertedVertexNormalCount > 0) StampCodes.Add(TEXT("MESH_INVERTED_OR_STALE_SHADING_NORMALS"));
			if (Stamp.GbufferBackgroundPinholePixelCount > 8) StampCodes.Add(TEXT("MESH_SURFACE_PINHOLES"));
			const FString PrimaryStampCode = (StampCodes.Num() > 0) ? StampCodes[0] : TEXT("NONE");
			const FOpticsJsonMetric Metrics[] = {
				FOpticsJsonMetric::Str(TEXT("componentName"), TargetComponent->GetName()),
				FOpticsJsonMetric::Bool(TEXT("readActualGpuVram"), Stamp.bReadActualGpuSkinCacheVram),
				FOpticsJsonMetric::Number(TEXT("activeLod"), Stamp.ActiveRenderedLOD),
				FOpticsJsonMetric::Number(TEXT("renderedVertexCount"), Stamp.RenderedVertexCount),
				FOpticsJsonMetric::Number(TEXT("foldedTriangles"), Stamp.GpuFoldedOrDegenerateTriangleCount),
				FOpticsJsonMetric::Number(TEXT("invertedVertexNormals"), Stamp.GpuInvertedVertexNormalCount),
				FOpticsJsonMetric::Number(TEXT("maxDihedralDeg"), Stamp.GpuMaxDihedralCreaseDeg),
				FOpticsJsonMetric::Number(TEXT("maxEdgeStretchRatio"), Stamp.GpuMaxEdgeStretchRatio),
				FOpticsJsonMetric::Number(TEXT("minEdgeCompressionRatio"), Stamp.GpuMinEdgeCompressionRatio),
				FOpticsJsonMetric::Number(TEXT("pokeThroughVertexCount"), Stamp.GpuPokeThroughVertexCount),
				FOpticsJsonMetric::Number(TEXT("minClearanceMm"), Stamp.GpuMinGarmentToBodyClearanceMm),
				FOpticsJsonMetric::Number(TEXT("foregroundPixels"), Stamp.GbufferTargetForegroundPixelCount),
				FOpticsJsonMetric::Number(TEXT("pinholePixels"), Stamp.GbufferBackgroundPinholePixelCount),
				FOpticsJsonMetric::Number(TEXT("microNormalRoughnessDeg"), Stamp.GbufferMicroNormalRoughnessDeg),
				FOpticsJsonMetric::Bool(TEXT("fallbackMaterialDetected"), Stamp.bGbufferFallbackMaterialDetected)
			};
			Stamp.SummaryJson = BuildOpticsSummaryJson(
				TEXT("RunMeshDataOptics"),
				StampCodes.Num() == 0,
				PrimaryStampCode,
				StampCodes,
				Metrics,
				Stamp.TopOffenders,
				16);
		}

		Stamp.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — Mesh] %s | VRAM=%s LOD=%d Verts=%d Tris=%d | Folded=%d InvVertN=%d ShadVsGeoP95=%.1fdeg MaxDihed=%.1fdeg MaxSlope=%.1fdeg ShadingTilt=%.1fdeg Strain=[%.2fx..%.2fx] Prominence=%.1fmm Poke=%d Clear=%.1fmm | GBufferFg=%d Pinholes=%d GbufProm=%.1fmm MicroN=%.2fdeg NormStep=%.1fdeg BaseLum=%.3f Fallback=%s"),
			*TargetComponent->GetName(),
			Stamp.bReadActualGpuSkinCacheVram ? TEXT("YES") : TEXT("NO"),
			Stamp.ActiveRenderedLOD,
			Stamp.RenderedVertexCount,
			Stamp.RenderedTriangleCount,
			Stamp.GpuFoldedOrDegenerateTriangleCount,
			Stamp.GpuInvertedVertexNormalCount,
			Stamp.GpuShadingVsSmoothGeoNormalP95Deg,
			Stamp.GpuMaxDihedralCreaseDeg,
			Stamp.GpuMaxGeometricFaceSlopeDeg,
			Stamp.GpuMaxShadingNormalTiltDeg,
			Stamp.GpuMinEdgeCompressionRatio,
			Stamp.GpuMaxEdgeStretchRatio,
			Stamp.GpuLocalApexProminenceMm,
			Stamp.GpuPokeThroughVertexCount,
			Stamp.GpuMinGarmentToBodyClearanceMm,
			Stamp.GbufferTargetForegroundPixelCount,
			Stamp.GbufferBackgroundPinholePixelCount,
			Stamp.GbufferLocalApexProminenceMm,
			Stamp.GbufferMicroNormalRoughnessDeg,
			Stamp.GbufferMaxAdjacentNormalStepDeg,
			Stamp.GbufferBaseColorMeanLuminance,
			Stamp.bGbufferFallbackMaterialDetected ? TEXT("YES") : TEXT("NO"));

		return Stamp;
	}

	FMeshValidationStamp RunMeshDataOptics(
		UPrimitiveComponent* TargetComponent,
		FVector WorldFocusPoint,
		FVector ExpectedOutwardNormal,
		float FocusRadiusCm,
		const FString& OptionalDiagnosticStripPngPath,
		FVector OptionalCameraLocation,
		FRotator OptionalCameraRotation,
		float CameraFovDeg,
		UPrimitiveComponent* OptionalUnderlyingBodyComponent,
		int32 Resolution,
		FName OptionalFocusBoneName)
	{
		FMeshValidationStamp Stamp;
		if (!TargetComponent)
		{
			Stamp.SummaryLog = TEXT("[AgentDataOptics — Mesh] Failed: TargetComponent is null.");
			return Stamp;
		}
		UPrimitiveComponent* EffectiveBody = OptionalUnderlyingBodyComponent
			? OptionalUnderlyingBodyComponent
			: FindCompanionBodySkinnedComponent(TargetComponent);
		USkinnedMeshComponent* CompanionFace = EffectiveBody
			? FindCompanionFaceSkinnedComponent(EffectiveBody)
			: nullptr;
		FGCObjectScopeGuard TargetGuard(TargetComponent);
		FGCObjectScopeGuard BodyGuard(EffectiveBody);
		const FVector ResolvedFocus = SkinCacheInternal::ResolveFocusWithOptionalBone(
			TargetComponent, OptionalUnderlyingBodyComponent, WorldFocusPoint, OptionalFocusBoneName);
		FCaptureSession Session(TargetComponent->GetWorld(), Resolution);
		TArray<UPrimitiveComponent*> Comps;
		if (IsValid(EffectiveBody) && EffectiveBody != TargetComponent) Comps.AddUnique(EffectiveBody);
		if (IsValid(CompanionFace) && CompanionFace != TargetComponent) Comps.AddUnique(CompanionFace);
		Comps.AddUnique(TargetComponent);
		SortComponentsBodyFaceFirst(Comps);
		Session.PrepareFrameForComponents(Comps);
		if (Session.HasHardwareRhi() && EffectiveBody != OptionalUnderlyingBodyComponent && IsValid(EffectiveBody) && EffectiveBody != TargetComponent)
		{
			(void)Session.GetOrReadGeometry(EffectiveBody);
			if (IsValid(CompanionFace) && CompanionFace != TargetComponent)
			{
				(void)Session.GetOrReadGeometry(CompanionFace);
			}
		}
		return EvaluateMeshWithSession(
			Session,
			TargetComponent,
			ResolvedFocus,
			ExpectedOutwardNormal,
			FocusRadiusCm,
			OptionalDiagnosticStripPngPath,
			OptionalCameraLocation,
			OptionalCameraRotation,
			CameraFovDeg,
			OptionalUnderlyingBodyComponent);
	}

	FFourAngleMeshReport RunMeshFourAngleDataOptics(
		UPrimitiveComponent* TargetComponent,
		FVector WorldFocusPoint,
		FVector ForwardHint,
		float FocusRadiusCm,
		const FString& OutputDirectory,
		const FString& FilePrefix,
		float CameraFovDeg,
		UPrimitiveComponent* OptionalUnderlyingBodyComponent,
		int32 Resolution,
		FName OptionalFocusBoneName)
	{
		FFourAngleMeshReport Report;
		if (!TargetComponent)
		{
			Report.FailureCode = TEXT("MESH_EMPTY_OR_NOT_VISIBLE");
			Report.SummaryLog = TEXT("[AgentDataOptics — FourAngleMesh] Failed: TargetComponent is null.");
			return Report;
		}
		if (const USkinnedMeshComponent* TargetSkinnedCheck = Cast<USkinnedMeshComponent>(TargetComponent))
		{
			if (!TargetSkinnedCheck->GetSkinnedAsset())
			{
				Report.ComponentName = TargetComponent->GetName();
				Report.FailureCode = TEXT("MESH_EMPTY_OR_NOT_VISIBLE");
				Report.SummaryLog = TEXT("[AgentDataOptics — FourAngleMesh] Failed: TargetComponent SkinnedAsset is null.");
				return Report;
			}
		}

		FGCObjectScopeGuard TargetGuard(TargetComponent);
		FGCObjectScopeGuard BodyGuard(OptionalUnderlyingBodyComponent);
		Report.ComponentName = TargetComponent->GetName();
		WorldFocusPoint = SkinCacheInternal::ResolveFocusWithOptionalBone(
			TargetComponent, OptionalUnderlyingBodyComponent, WorldFocusPoint, OptionalFocusBoneName);

		const int32 SafeRes = FMath::Clamp(Resolution, 128, 1024);
		const float SafeRadiusCm = FMath::Clamp(FocusRadiusCm, 2.0f, 35.0f);
		const float SafeFov = FMath::Clamp(CameraFovDeg, 12.0f, 65.0f);
		const float FourAngleTanHalf = FMath::Max(FMath::Tan(FMath::DegreesToRadians(SafeFov * 0.5f)), 0.10f);
		const float CamDist = FMath::Max((SafeRadiusCm * 1.15f) / FourAngleTanHalf + SafeRadiusCm * 0.55f, 38.0f);

		FVector FrontDir = ForwardHint.GetSafeNormal();
		FVector SideDir = FVector::ZeroVector;
		FVector UpDir = FVector::UpVector;
		if (FrontDir.IsNearlyZero())
		{
			const USkinnedMeshComponent* FrameSkinned = Cast<USkinnedMeshComponent>(TargetComponent);
			if (!FrameSkinned)
			{
				FrameSkinned = Cast<USkinnedMeshComponent>(OptionalUnderlyingBodyComponent);
			}
			FIntrinsicCharacterFrame CharFrame;
			if (FrameSkinned)
			{
				CharFrame = DeriveIntrinsicCharacterFrame(FrameSkinned, /*bAllowRefPoseFallback=*/true);
			}
			else if (TargetComponent->GetOwner())
			{
				CharFrame = DeriveActorLookdevFrame(TargetComponent->GetOwner());
			}
			if (CharFrame.bDerivedFromSkeleton || (!CharFrame.FwdAxis.IsNearlyZero() && TargetComponent->GetOwner() != nullptr))
			{
				FrontDir = CharFrame.FwdAxis;
				SideDir = CharFrame.LeftAxis;
				UpDir = CharFrame.UpAxis;
			}
		}
		if (FrontDir.IsNearlyZero())
		{
			const FTransform CompXf = TargetComponent->GetComponentTransform();
			FVector FwdH = CompXf.TransformVector(FVector::RightVector);
			FwdH.Z = 0.0;
			FVector SideH = CompXf.TransformVector(FVector::ForwardVector);
			SideH.Z = 0.0;
			FrontDir = FwdH.Normalize() ? FwdH : TargetComponent->GetComponentQuat().RotateVector(FVector::RightVector).GetSafeNormal();
			SideDir = SideH.Normalize() ? SideH : TargetComponent->GetComponentQuat().RotateVector(FVector::ForwardVector).GetSafeNormal();
		}
		if (SideDir.IsNearlyZero())
		{
			SideDir = FVector::CrossProduct(FrontDir, UpDir).GetSafeNormal();
			if (SideDir.IsNearlyZero())
			{
				SideDir = FVector::ForwardVector;
			}
		}

		FString FullOutDir;
		if (!OutputDirectory.IsEmpty())
		{
			FullOutDir = FPaths::ConvertRelativePathToFull(OutputDirectory);
			IFileManager::Get().MakeDirectory(*FullOutDir, true);
		}
		const FString SafePrefix = FilePrefix.IsEmpty() ? TEXT("mesh_4angle") : FilePrefix;

		struct FAngleSpec
		{
			const TCHAR* Name;
			FVector OffsetDir;
			FVector UpHint;
		};
		const FAngleSpec Angles[4] = {
			{ TEXT("Front"),     FrontDir, UpDir },
			{ TEXT("Side"),      (SideDir * 0.8660 + FrontDir * 0.5000).GetSafeNormal(), UpDir },
			{ TEXT("Overhead"),  (FrontDir * 0.2588 + UpDir * 0.9659).GetSafeNormal(), -FrontDir },
			{ TEXT("UnderView"), (FrontDir * 0.5000 - UpDir * 0.8660).GetSafeNormal(), FrontDir },
		};

		FCaptureSession Session(TargetComponent->GetWorld(), SafeRes);
		Report.bUsedHardwareRhi = Session.HasHardwareRhi();
		UPrimitiveComponent* EffectiveBodyForDispatch = OptionalUnderlyingBodyComponent
			? OptionalUnderlyingBodyComponent
			: FindCompanionBodySkinnedComponent(TargetComponent);
		USkinnedMeshComponent* CompanionFaceForDispatch = EffectiveBodyForDispatch
			? FindCompanionFaceSkinnedComponent(EffectiveBodyForDispatch)
			: nullptr;
		TArray<UPrimitiveComponent*> Comps;
		if (IsValid(EffectiveBodyForDispatch) && EffectiveBodyForDispatch != TargetComponent) Comps.AddUnique(EffectiveBodyForDispatch);
		if (IsValid(CompanionFaceForDispatch) && CompanionFaceForDispatch != TargetComponent) Comps.AddUnique(CompanionFaceForDispatch);
		Comps.AddUnique(TargetComponent);
		SortComponentsBodyFaceFirst(Comps);
		Session.PrepareFrameForComponents(Comps);

		// Dispatch Body and companion Face FGPUSkinCache strictly BEFORE TargetComponent's PreGpu idempotence snapshot
		// so any active GPU UMeshDeformer / FSceneViewExtension on TargetComponent reads fresh current-frame Body VRAM!
		if (Report.bUsedHardwareRhi)
		{
			if (IsValid(EffectiveBodyForDispatch) && EffectiveBodyForDispatch != TargetComponent)
			{
				(void)Session.GetOrReadGeometry(EffectiveBodyForDispatch);
			}
			if (IsValid(CompanionFaceForDispatch) && CompanionFaceForDispatch != TargetComponent)
			{
				(void)Session.GetOrReadGeometry(CompanionFaceForDispatch);
			}
		}

		// Snapshot GPU SkinCache VRAM before View 1 on paused/editor worlds so non-idempotent RDG deformers
		// accumulating 4x across multi-view dispatches or corrupting |TanZ.w| handedness are caught automatically.
		UWorld* TargetWorld = TargetComponent->GetWorld();
		const bool bStaticWorldForIdempotence = (!TargetWorld || !TargetWorld->IsGameWorld() || TargetWorld->IsPaused());
		TArray<FVector> PreViewPositions;
		TArray<float> PreViewBinormalSigns;
		if (Report.bUsedHardwareRhi && bStaticWorldForIdempotence)
		{
			if (const FActualGpuMeshReadbackData* PreGpu = Session.GetOrReadGeometry(TargetComponent))
			{
				if (PreGpu->bReadFromGpuVram)
				{
					PreViewPositions = PreGpu->WorldPositions;
					PreViewBinormalSigns = PreGpu->WorldBinormalSigns;
				}
			}
		}

		double WorstScore = -1.0;
		bool bAnyViewRenderedVerts = false;
		bool bAnyViewForegroundPixels = false;
		bool bAnyNonFiniteMetric = false;
		bool bAnyFrontViewCropped = false;
		float WorstUvAreaStretch = 1.0f;
		float WorstUvAnisotropy = 1.0f;
		float DetectedMicroSkinTiling = 0.0f;
		for (int32 i = 0; i < 4; ++i)
		{
			const FVector CamLoc = WorldFocusPoint + Angles[i].OffsetDir * CamDist;
			const FVector LookDir = (WorldFocusPoint - CamLoc).GetSafeNormal();
			const FRotator CamRot = FRotationMatrix::MakeFromXZ(LookDir, Angles[i].UpHint).Rotator();
			const FString StripPath = FullOutDir.IsEmpty()
				? FString()
				: FPaths::Combine(FullOutDir, FString::Printf(TEXT("%s_%s.png"), *SafePrefix, Angles[i].Name));

			FMeshValidationStamp Stamp = EvaluateMeshWithSession(
				Session,
				TargetComponent,
				WorldFocusPoint,
				Angles[i].OffsetDir,
				SafeRadiusCm,
				StripPath,
				CamLoc,
				CamRot,
				SafeFov,
				OptionalUnderlyingBodyComponent);

			Report.EvaluatedViewCount++;
			if (Stamp.RenderedVertexCount > 0) bAnyViewRenderedVerts = true;
			if (Stamp.bCapturedGbufferAovs && Stamp.GbufferTargetForegroundPixelCount > 0) bAnyViewForegroundPixels = true;
			if (!FMath::IsFinite(Stamp.GpuMaxDihedralCreaseDeg) ||
				!FMath::IsFinite(Stamp.GpuMaxGeometricFaceSlopeDeg) ||
				!FMath::IsFinite(Stamp.GpuMaxShadingNormalTiltDeg) ||
				!FMath::IsFinite(Stamp.GpuShadingVsSmoothGeoNormalP95Deg) ||
				!FMath::IsFinite(Stamp.GpuMaxEdgeStretchRatio) ||
				!FMath::IsFinite(Stamp.GpuMinEdgeCompressionRatio))
			{
				bAnyNonFiniteMetric = true;
			}
			Report.WorstFoldedTriangleCount = FMath::Max(Report.WorstFoldedTriangleCount, Stamp.GpuFoldedOrDegenerateTriangleCount);
			Report.WorstInvertedVertexNormalCount = FMath::Max(Report.WorstInvertedVertexNormalCount, Stamp.GpuInvertedVertexNormalCount);
			Report.WorstShadingVsSmoothGeoNormalP95Deg = FMath::Max(Report.WorstShadingVsSmoothGeoNormalP95Deg, Stamp.GpuShadingVsSmoothGeoNormalP95Deg);
			Report.WorstDihedralCreaseDeg = FMath::Max(Report.WorstDihedralCreaseDeg, Stamp.GpuMaxDihedralCreaseDeg);
			Report.WorstEdgeStretchRatio = FMath::Max(Report.WorstEdgeStretchRatio, Stamp.GpuMaxEdgeStretchRatio);
			Report.MinEdgeCompressionRatio = FMath::Min(Report.MinEdgeCompressionRatio, Stamp.GpuMinEdgeCompressionRatio);
			if (OptionalUnderlyingBodyComponent && Stamp.bMeasuredGarmentBodyClearance)
			{
				Report.MinGarmentToBodyClearanceMm = FMath::Min(Report.MinGarmentToBodyClearanceMm, Stamp.GpuMinGarmentToBodyClearanceMm);
				Report.TotalPokeThroughVertexCount = FMath::Max(Report.TotalPokeThroughVertexCount, Stamp.GpuPokeThroughVertexCount);
			}
			Report.TotalBackgroundPinholePixels += Stamp.GbufferBackgroundPinholePixelCount;
			Report.bFallbackMaterialDetected = Report.bFallbackMaterialDetected || Stamp.bGbufferFallbackMaterialDetected;
			if (i == 0 && Stamp.bRoiCroppedAtFrameBorder)
			{
				bAnyFrontViewCropped = true;
			}
			WorstUvAreaStretch = FMath::Max(WorstUvAreaStretch, Stamp.P95UvAreaStretchRatio);
			WorstUvAnisotropy = FMath::Max(WorstUvAnisotropy, Stamp.P95UvAnisotropyRatio);
			DetectedMicroSkinTiling = FMath::Max(DetectedMicroSkinTiling, Stamp.MicroSkinTilingParameter);

			const double SafeNormalStep = FMath::IsFinite(Stamp.GbufferMaxAdjacentNormalStepDeg)
				? static_cast<double>(Stamp.GbufferMaxAdjacentNormalStepDeg)
				: 0.0;
			const double ViewScore =
				static_cast<double>(Stamp.GpuFoldedOrDegenerateTriangleCount) * 50.0 +
				static_cast<double>(Stamp.GpuInvertedVertexNormalCount) * 25.0 +
				static_cast<double>(Stamp.GpuPokeThroughVertexCount) * 20.0 +
				static_cast<double>(Stamp.GbufferBackgroundPinholePixelCount) * 10.0 +
				SafeNormalStep +
				(Stamp.bGbufferFallbackMaterialDetected ? 500.0 : 0.0);
			if (ViewScore > WorstScore)
			{
				WorstScore = ViewScore;
				Report.WorstViewName = Angles[i].Name;
			}

			if (i == 0) Report.FrontStripPngPath = Stamp.DiagnosticStripPngPath;
			else if (i == 1) Report.SideStripPngPath = Stamp.DiagnosticStripPngPath;
			else if (i == 2) Report.OverheadStripPngPath = Stamp.DiagnosticStripPngPath;
			else if (i == 3) Report.UnderViewStripPngPath = Stamp.DiagnosticStripPngPath;

			Report.ViewStamps.Add(MoveTemp(Stamp));
		}

		// Re-read live GPU SkinCache VRAM after View 4's CaptureScene() dispatches to check multi-view deformer idempotence.
		if (Report.bUsedHardwareRhi && bStaticWorldForIdempotence && PreViewPositions.Num() > 0)
		{
			if (USkinnedMeshComponent* SkinnedComp = Cast<USkinnedMeshComponent>(TargetComponent))
			{
				FActualGpuMeshReadbackData PostGpu;
				if (ReadActualGpuSkinCacheGeometryForComponent(SkinnedComp, PostGpu) &&
					PostGpu.bReadFromGpuVram &&
					PostGpu.WorldPositions.Num() == PreViewPositions.Num())
				{
					for (int32 v = 0; v < PreViewPositions.Num(); ++v)
					{
						if (PostGpu.ValidSectionVertexMask.IsValidIndex(v) && !PostGpu.ValidSectionVertexMask[v]) continue;
						const float DriftMm = static_cast<float>(FVector::Distance(PreViewPositions[v], PostGpu.WorldPositions[v]) * 10.0);
						if (FMath::IsFinite(DriftMm))
						{
							Report.MaxMultiViewStaticDriftMm = FMath::Max(Report.MaxMultiViewStaticDriftMm, DriftMm);
						}
						if (PreViewBinormalSigns.IsValidIndex(v) && PostGpu.WorldBinormalSigns.IsValidIndex(v))
						{
							if (PreViewBinormalSigns[v] * PostGpu.WorldBinormalSigns[v] < 0.0f)
							{
								++Report.FlippedTangentHandednessVertexCount;
							}
						}
					}
					if (Report.MaxMultiViewStaticDriftMm > 0.75f || Report.FlippedTangentHandednessVertexCount > 0)
					{
						Report.bDetectedNonIdempotentDeformer = true;
					}
				}
			}
		}

		const bool bHasNonFiniteMetric = bAnyNonFiniteMetric ||
			!FMath::IsFinite(Report.WorstDihedralCreaseDeg) ||
			!FMath::IsFinite(Report.WorstEdgeStretchRatio) ||
			!FMath::IsFinite(Report.MinEdgeCompressionRatio);

		if (!bAnyViewRenderedVerts || !bAnyViewForegroundPixels) Report.FailureCode = TEXT("MESH_EMPTY_OR_NOT_VISIBLE");
		else if (Report.bFallbackMaterialDetected) Report.FailureCode = TEXT("WORLD_GRID_FALLBACK_MATERIAL");
		else if (Report.bDetectedNonIdempotentDeformer) Report.FailureCode = TEXT("DEFORMER_NON_IDEMPOTENT_MULTI_VIEW_ACCUMULATION");
		else if (Report.TotalPokeThroughVertexCount > 0) Report.FailureCode = TEXT("MESH_GARMENT_POKE_THROUGH");
		else if (Report.WorstFoldedTriangleCount > 0) Report.FailureCode = TEXT("MESH_FOLDED_OR_DEGENERATE_TRIANGLES");
		else if (Report.WorstInvertedVertexNormalCount > 0) Report.FailureCode = TEXT("MESH_INVERTED_OR_STALE_SHADING_NORMALS");
		else if (Report.TotalBackgroundPinholePixels > 8) Report.FailureCode = TEXT("MESH_SURFACE_PINHOLES");
		else if (bAnyFrontViewCropped) Report.FailureCode = TEXT("MESH_ROI_CROPPED_OR_OUT_OF_FRAME");
		else if (WorstUvAreaStretch > 4.0f && DetectedMicroSkinTiling <= 1.05f) Report.FailureCode = TEXT("MESH_UV_TEXEL_STRETCH_EXCESSIVE");
		else if (WorstUvAnisotropy > 3.5f) Report.FailureCode = TEXT("MESH_UV_ANISOTROPIC_OVAL_WARP");
		else if (bHasNonFiniteMetric) Report.FailureCode = TEXT("MESH_NON_FINITE_METRICS");

		Report.bPassed = (Report.EvaluatedViewCount == 4 && Report.FailureCode.IsEmpty() && !bHasNonFiniteMetric);
		{
			const TCHAR* ViewNames[4] = { TEXT("Front"), TEXT("Side"), TEXT("Overhead"), TEXT("UnderView") };
			for (int32 vi = 0; vi < Report.ViewStamps.Num(); ++vi)
			{
				const TCHAR* VName = (vi < 4) ? ViewNames[vi] : TEXT("View");
				for (FOpticsVertexOffender Off : Report.ViewStamps[vi].TopOffenders)
				{
					Off.FrameIndex = vi;
					if (Off.RegionName.IsEmpty() || Off.RegionName == TEXT("FocusROI"))
					{
						Off.RegionName = VName;
					}
					Report.TopOffenders.Add(MoveTemp(Off));
				}
			}
			if (Report.bDetectedNonIdempotentDeformer)
			{
				FOpticsVertexOffender Off;
				Off.IssueType = TEXT("DEFORMER_NON_IDEMPOTENT_MULTI_VIEW_ACCUMULATION");
				Off.RegionName = TEXT("MultiView");
				Off.SeverityMm = Report.MaxMultiViewStaticDriftMm;
				Off.SecondaryMetricMm = static_cast<float>(Report.FlippedTangentHandednessVertexCount);
				Off.Detail = FString::Printf(TEXT("Static multi-view GPU drift=%.2f mm, flipped tangent handedness verts=%d."),
					Report.MaxMultiViewStaticDriftMm, Report.FlippedTangentHandednessVertexCount);
				Report.TopOffenders.Add(MoveTemp(Off));
			}
			FinalizeTopOpticsOffenders(Report.TopOffenders, 16);
			TArray<FString> FourCodes;
			if (!Report.FailureCode.IsEmpty() && Report.FailureCode != TEXT("NONE")) FourCodes.Add(Report.FailureCode);
			const FOpticsJsonMetric Metrics[] = {
				FOpticsJsonMetric::Str(TEXT("componentName"), Report.ComponentName),
				FOpticsJsonMetric::Bool(TEXT("usedHardwareRhi"), Report.bUsedHardwareRhi),
				FOpticsJsonMetric::Number(TEXT("evaluatedViewCount"), Report.EvaluatedViewCount),
				FOpticsJsonMetric::Str(TEXT("worstViewName"), Report.WorstViewName),
				FOpticsJsonMetric::Number(TEXT("worstFoldedTriangleCount"), Report.WorstFoldedTriangleCount),
				FOpticsJsonMetric::Number(TEXT("worstInvertedVertexNormalCount"), Report.WorstInvertedVertexNormalCount),
				FOpticsJsonMetric::Number(TEXT("worstDihedralCreaseDeg"), Report.WorstDihedralCreaseDeg),
				FOpticsJsonMetric::Number(TEXT("worstEdgeStretchRatio"), Report.WorstEdgeStretchRatio),
				FOpticsJsonMetric::Number(TEXT("minEdgeCompressionRatio"), Report.MinEdgeCompressionRatio),
				FOpticsJsonMetric::Number(TEXT("minClearanceMm"), Report.MinGarmentToBodyClearanceMm),
				FOpticsJsonMetric::Number(TEXT("totalPokeThroughVertexCount"), Report.TotalPokeThroughVertexCount),
				FOpticsJsonMetric::Number(TEXT("totalBackgroundPinholePixels"), Report.TotalBackgroundPinholePixels),
				FOpticsJsonMetric::Number(TEXT("maxMultiViewStaticDriftMm"), Report.MaxMultiViewStaticDriftMm),
				FOpticsJsonMetric::Bool(TEXT("fallbackMaterialDetected"), Report.bFallbackMaterialDetected)
			};
			Report.SummaryJson = BuildOpticsSummaryJson(
				TEXT("RunMeshFourAngleDataOptics"),
				Report.bPassed,
				Report.FailureCode.IsEmpty() ? TEXT("NONE") : Report.FailureCode,
				FourCodes,
				Metrics,
				Report.TopOffenders,
				16);
		}
		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — FourAngleMesh] %s (%s, 4V: Front/Side/Overhead/UnderView, RHI=%s) | WorstView=%s Folded=%d Dihedral=%.1fdeg Strain=[%.2fx..%.2fx] PokeVerts=%d Pinholes=%d Fallback=%s"),
			*Report.ComponentName,
			Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
			Report.bUsedHardwareRhi ? TEXT("GPU") : TEXT("CPU"),
			*Report.WorstViewName,
			Report.WorstFoldedTriangleCount,
			Report.WorstDihedralCreaseDeg,
			Report.MinEdgeCompressionRatio,
			Report.WorstEdgeStretchRatio,
			Report.TotalPokeThroughVertexCount,
			Report.TotalBackgroundPinholePixels,
			Report.bFallbackMaterialDetected ? TEXT("YES") : TEXT("NO"));

		return Report;
	}

	FAnimationValidationReport RunAnimationDataOptics(
		USkeletalMeshComponent* TargetComponent,
		UAnimSequenceBase* AnimationAsset,
		FName FocusSocketOrBoneName,
		float FocusRadiusCm,
		int32 NumTimeSamples,
		float StartTimeSec,
		float EndTimeSec,
		bool bRenderWorstKeyframeScreenshots,
		const FString& OutputDirectory,
		UPrimitiveComponent* OptionalUnderlyingBodyComponent,
		TFunctionRef<USkeletalMeshComponent*(USkeletalMeshComponent*, UAnimSequenceBase*)> OptionalRetargetDriverResolver,
		FVector LocalFocusOffset,
		FVector LocalOutwardAxis,
		float SubstepHz)
	{
		FAnimationValidationReport Report;
		if (!TargetComponent || !AnimationAsset)
		{
			Report.SummaryLog = TEXT("[AgentDataOptics — Animation] Failed: TargetComponent or AnimationAsset is null.");
			return Report;
		}

		FGCObjectScopeGuard TargetGuard(TargetComponent);
		FGCObjectScopeGuard AnimGuard(AnimationAsset);
		FGCObjectScopeGuard BodyGuard(OptionalUnderlyingBodyComponent);
		Report.ComponentName = TargetComponent->GetName();
		Report.AnimationAssetName = AnimationAsset->GetName();

		const float FullLengthSec = FMath::Max(AnimationAsset->GetPlayLength(), 0.01f);
		const float SafeRateScale = GetSafeAnimRateScale(AnimationAsset);
		const float SafeStartSec = FMath::Clamp(StartTimeSec, 0.0f, FullLengthSec);
		const float SafeEndSec = (EndTimeSec > SafeStartSec) ? FMath::Min(EndTimeSec, FullLengthSec) : FullLengthSec;
		const int32 SafeSamples = FMath::Clamp(NumTimeSamples, 2, 120);
		const float SafeRadiusCm = FMath::Clamp(FocusRadiusCm, 2.0f, 120.0f);
		const FVector SafeLocalOut = LocalOutwardAxis.IsNearlyZero() ? FVector(0.0, 1.0, 0.0) : LocalOutwardAxis.GetSafeNormal();
		const float SafeSubstepHz = FMath::Clamp(SubstepHz, 0.0f, 240.0f);

		USkeletalMeshComponent* CustomResolvedDriver = OptionalRetargetDriverResolver(TargetComponent, AnimationAsset);
		TArray<USkeletalMeshComponent*> IntermediateAnimComps;
		USkeletalMeshComponent* AnimDriver = ResolveExternalAnimationDriverComponent(
			TargetComponent,
			(CustomResolvedDriver && CustomResolvedDriver != TargetComponent) ? CustomResolvedDriver : nullptr,
			&IntermediateAnimComps);
		if (!AnimDriver) AnimDriver = TargetComponent;
		FGCObjectScopeGuard AnimDriverGuard(AnimDriver);
		TWeakObjectPtr<USkeletalMeshComponent> WeakAnimDriver(AnimDriver);
		TWeakObjectPtr<USkeletalMeshComponent> WeakTargetComponent(TargetComponent);
		TWeakObjectPtr<UWorld> WeakTargetWorld(TargetComponent->GetWorld());
		TArray<TWeakObjectPtr<USkeletalMeshComponent>> WeakIntermediateComps;
		TArray<FScopedSkeletalAuditGuard> IntermediateGuards;
		{
			FSkeletalAuditGuardOptions IntermOpts;
			IntermOpts.bEnableEditorAnimation = true;
			IntermOpts.bSuppressNotifies = true;
			IntermOpts.bDisableURO = true;
			IntermOpts.bUnpauseAnims = true;
			IntermOpts.bForceAlwaysTickPose = true;
			IntermOpts.bForceEnableAnimation = true;
			for (USkeletalMeshComponent* IC : IntermediateAnimComps)
			{
				if (IsValid(IC) && IC != AnimDriver && IC != TargetComponent)
				{
					WeakIntermediateComps.Add(IC);
					IntermediateGuards.Emplace(IC, IntermOpts);
				}
			}
		}

		TArray<TWeakObjectPtr<USkinnedMeshComponent>> FollowerSkinnedComps;
		TArray<TWeakObjectPtr<USkeletalMeshComponent>> SiblingSkelComps;
		if (AActor* OwnerActor = TargetComponent->GetOwner())
		{
			TArray<UPrimitiveComponent*> HierarchyPrims;
			CollectActorHierarchyPrimitiveComponents(OwnerActor, HierarchyPrims, /*bIncludeAttachedChildActors=*/true);
			for (UPrimitiveComponent* Prim : HierarchyPrims)
			{
				USkinnedMeshComponent* Skinned = Cast<USkinnedMeshComponent>(Prim);
				if (!Skinned || Skinned == TargetComponent || Skinned == AnimDriver || Skinned->ComponentHasTag(TEXT("PP_Internal_IKRetargetSource"))) continue;
				if (IntermediateAnimComps.Contains(Cast<USkeletalMeshComponent>(Skinned))) continue;
				if (Skinned->LeaderPoseComponent.Get() == TargetComponent || Skinned->LeaderPoseComponent.Get() == AnimDriver)
				{
					FollowerSkinnedComps.Add(Skinned);
				}
				else if (Skinned->GetOwner() == OwnerActor)
				{
					if (USkeletalMeshComponent* SibSkel = Cast<USkeletalMeshComponent>(Skinned))
					{
						SiblingSkelComps.Add(SibSkel);
					}
				}
			}
		}

		const EAnimationMode::Type PrevAnimMode = AnimDriver->GetAnimationMode();
		const FSingleAnimationPlayData PrevAnimData = AnimDriver->AnimationData;
		const bool bPrevDriverEnableAnim = AnimDriver->bEnableAnimation;
		const bool bPrevTargetEnableAnim = TargetComponent->bEnableAnimation;
		const bool bPrevDriverPauseAnims = static_cast<bool>(AnimDriver->bPauseAnims);
		const bool bPrevTargetPauseAnims = static_cast<bool>(TargetComponent->bPauseAnims);
		const bool bPrevDriverEnableURO = static_cast<bool>(AnimDriver->bEnableUpdateRateOptimizations);
		const bool bPrevTargetEnableURO = static_cast<bool>(TargetComponent->bEnableUpdateRateOptimizations);
		const bool bPrevDriverSuppressNotifies = static_cast<bool>(AnimDriver->bSuppressNotifyEventDispatch);
		const bool bPrevTargetSuppressNotifies = static_cast<bool>(TargetComponent->bSuppressNotifyEventDispatch);
		const bool bPrevDriverUpdateInEditor = GetSkelUpdateAnimationInEditor(AnimDriver);
		const bool bPrevTargetUpdateInEditor = GetSkelUpdateAnimationInEditor(TargetComponent);
		const bool bPrevDriverClothInEditor = GetSkelUpdateClothInEditor(AnimDriver);
		const bool bPrevTargetClothInEditor = GetSkelUpdateClothInEditor(TargetComponent);
		const EVisibilityBasedAnimTickOption PrevDriverVisTick = AnimDriver->VisibilityBasedAnimTickOption;
		const bool bPrevDriverWaitParallelCloth = AnimDriver->bWaitForParallelClothTask;
		const EVisibilityBasedAnimTickOption PrevTargetVisTick = TargetComponent->VisibilityBasedAnimTickOption;
		const bool bPrevTargetWaitParallelCloth = TargetComponent->bWaitForParallelClothTask;
		UAnimSingleNodeInstance* PrevSNI = (PrevAnimMode == EAnimationMode::AnimationSingleNode) ? AnimDriver->GetSingleNodeInstance() : nullptr;
		const bool bHadPrevSNI = (PrevSNI != nullptr);
		const bool bHadPrevDriverAnimInstance = (AnimDriver->GetAnimInstance() != nullptr);
		const bool bHadPrevDriverPostProc = (AnimDriver->GetPostProcessInstance() != nullptr);
		const bool bHadPrevTargetAnimInstance = (TargetComponent->GetAnimInstance() != nullptr);
		const bool bHadPrevTargetPostProc = (TargetComponent->GetPostProcessInstance() != nullptr);
		TWeakObjectPtr<UAnimationAsset> PrevSNIAsset = PrevSNI ? PrevSNI->GetCurrentAsset() : PrevAnimData.AnimToPlay.Get();
		const float PrevSNITime = PrevSNI ? PrevSNI->GetCurrentTime() : PrevAnimData.SavedPosition;
		const bool bPrevSNIPlaying = PrevSNI ? PrevSNI->IsPlaying() : PrevAnimData.bSavedPlaying;
		const bool bPrevSNILooping = PrevSNI ? PrevSNI->IsLooping() : PrevAnimData.bSavedLooping;
		const float PrevSNIPlayRate = PrevSNI ? PrevSNI->GetPlayRate() : PrevAnimData.SavedPlayRate;

		struct FSavedSibClothState
		{
			TWeakObjectPtr<USkeletalMeshComponent> Comp;
			bool bUpdateClothInEditor = false;
			bool bSuppressNotifies = false;
			EVisibilityBasedAnimTickOption VisTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
			bool bWaitForParallelClothTask = false;
			bool bCreatedTempClothActors = false;
		};
		bool bCreatedTempDriverClothActors = false;
		bool bCreatedTempTargetClothActors = false;
		TArray<FSavedSibClothState> SavedSibClothStates;
		for (const TWeakObjectPtr<USkeletalMeshComponent>& SibWeak : SiblingSkelComps)
		{
			if (USkeletalMeshComponent* Sib = SibWeak.Get())
			{
				FSavedSibClothState State;
				State.Comp = SibWeak;
#if WITH_EDITOR
				State.bUpdateClothInEditor = Sib->GetUpdateClothInEditor();
#endif
				State.bSuppressNotifies = static_cast<bool>(Sib->bSuppressNotifyEventDispatch);
				State.VisTickOption = Sib->VisibilityBasedAnimTickOption;
				State.bWaitForParallelClothTask = Sib->bWaitForParallelClothTask;
				SavedSibClothStates.Add(State);
			}
		}

		// Keep p.ClothPhysics.WaitForParallelClothTask = 0 during USkeletalMeshComponent::TickClothing so UE 5.9
		// does not hit fatal check(Task) on ThisTickFunction.GetCompletionHandle()->DontCompleteUntil(...), and
		// disable dt smoothing so deterministic substeps advance by exact SubDt.
		// Follower UChaosClothComponent ticks override WaitForParallelClothTask = 1 strictly inside their TickComponent scope.
		FScopedIntCVarOverrides ScopedClothSync(/*bInFlushBeforeAndAfter=*/false);
		ScopedClothSync.OverrideInt(TEXT("p.ChaosCloth.UseTimeStepSmoothing"), 0);
		ScopedClothSync.OverrideInt(TEXT("p.ClothPhysics.WaitForParallelClothTask"), 0);

		ON_SCOPE_EXIT
		{
			USkeletalMeshComponent* Driver = WeakAnimDriver.Get();
			USkeletalMeshComponent* Target = WeakTargetComponent.Get();
			if (Driver)
			{
				if (PrevAnimMode == EAnimationMode::AnimationSingleNode)
				{
					if (Driver->GetAnimationMode() != EAnimationMode::AnimationSingleNode)
					{
						Driver->SetAnimationMode(EAnimationMode::AnimationSingleNode);
					}
					Driver->AnimationData = PrevAnimData;
					UAnimationAsset* RestoreAsset = bHadPrevSNI ? PrevSNIAsset.Get() : PrevAnimData.AnimToPlay.Get();
					Driver->SetAnimation(RestoreAsset);
					Driver->SetPlayRate(PrevSNIPlayRate);
					Driver->SetPosition(PrevSNITime, /*bFireNotifies=*/false);
					if (bPrevSNIPlaying)
					{
						Driver->Play(bPrevSNILooping);
					}
					else
					{
						Driver->Stop();
						if (UAnimSingleNodeInstance* RestoredSNI = Driver->GetSingleNodeInstance())
						{
							RestoredSNI->SetLooping(bPrevSNILooping);
						}
					}
				}
				else
				{
					Driver->AnimationData = PrevAnimData;
					Driver->SetAnimationMode(PrevAnimMode);
				}
				if (USkeletalMeshComponent* DTick = WeakAnimDriver.Get(); IsValid(DTick))
				{
					DTick->TickAnimation(0.0f, false);
					if (USkeletalMeshComponent* DRef = WeakAnimDriver.Get(); IsValid(DRef))
					{
						DRef->RefreshBoneTransforms(nullptr);
						if (USkeletalMeshComponent* DFin = WeakAnimDriver.Get(); IsValid(DFin))
						{
							FinalizeBoneTransformsAndRefreshFollowers(DFin, /*bMarkRenderDirty=*/true);
						}
					}
				}
				for (const TWeakObjectPtr<USkeletalMeshComponent>& WeakIC : WeakIntermediateComps)
				{
					if (USkeletalMeshComponent* IC = WeakIC.Get(); IsValid(IC))
					{
						IC->TickAnimation(0.0f, false);
						if (USkeletalMeshComponent* IC2 = WeakIC.Get(); IsValid(IC2))
						{
							IC2->RefreshBoneTransforms(nullptr);
							if (USkeletalMeshComponent* IC3 = WeakIC.Get(); IsValid(IC3))
							{
								FinalizeBoneTransformsAndRefreshFollowers(IC3, /*bMarkRenderDirty=*/true);
							}
						}
					}
				}
				if (USkeletalMeshComponent* Tgt = WeakTargetComponent.Get(); IsValid(Tgt) && Tgt != WeakAnimDriver.Get())
				{
					Tgt->TickAnimation(0.0f, false);
					if (USkeletalMeshComponent* Tgt2 = WeakTargetComponent.Get(); IsValid(Tgt2))
					{
						Tgt2->RefreshBoneTransforms(nullptr);
						if (USkeletalMeshComponent* Tgt3 = WeakTargetComponent.Get(); IsValid(Tgt3))
						{
							FinalizeBoneTransformsAndRefreshFollowers(Tgt3, /*bMarkRenderDirty=*/true);
						}
					}
				}
				if (USkeletalMeshComponent* DRest = WeakAnimDriver.Get(); IsValid(DRest))
				{
					SetSkelUpdateAnimationInEditor(DRest, bPrevDriverUpdateInEditor);
					DRest->bSuppressNotifyEventDispatch = bPrevDriverSuppressNotifies;
					DRest->bPauseAnims = bPrevDriverPauseAnims;
					DRest->bEnableUpdateRateOptimizations = bPrevDriverEnableURO;
					DRest->bEnableAnimation = bPrevDriverEnableAnim;
					if (!bPrevDriverEnableAnim && !bHadPrevDriverAnimInstance)
					{
						DRest->ClearAnimScriptInstance();
					}
					if (!bPrevDriverEnableAnim && !bHadPrevDriverPostProc)
					{
						if (UAnimInstance* TempDriverPostProc = DRest->GetPostProcessInstance())
						{
							TempDriverPostProc->UninitializeAnimation();
							if (const FObjectPropertyBase* PostProcProp = CastField<FObjectPropertyBase>(
								USkeletalMeshComponent::StaticClass()->FindPropertyByName(TEXT("PostProcessAnimInstance"))))
							{
								PostProcProp->SetObjectPropertyValue_InContainer(DRest, nullptr);
							}
						}
					}
					if (DRest != WeakTargetComponent.Get())
					{
						SetSkelUpdateClothInEditor(DRest, bPrevDriverClothInEditor);
						DRest->VisibilityBasedAnimTickOption = PrevDriverVisTick;
						DRest->bWaitForParallelClothTask = bPrevDriverWaitParallelCloth;
						if (bCreatedTempDriverClothActors)
						{
							DRest->RecreateClothingActors();
						}
						else
						{
							ResetClothSimulationAfterPoseRestore(DRest);
						}
					}
				}
			}
			if (USkeletalMeshComponent* TRest = WeakTargetComponent.Get(); IsValid(TRest))
			{
				if (TRest != WeakAnimDriver.Get())
				{
					SetSkelUpdateAnimationInEditor(TRest, bPrevTargetUpdateInEditor);
					TRest->bSuppressNotifyEventDispatch = bPrevTargetSuppressNotifies;
					TRest->bPauseAnims = bPrevTargetPauseAnims;
					TRest->bEnableUpdateRateOptimizations = bPrevTargetEnableURO;
					TRest->bEnableAnimation = bPrevTargetEnableAnim;
					if (!bPrevTargetEnableAnim && !bHadPrevTargetAnimInstance)
					{
						TRest->ClearAnimScriptInstance();
					}
					if (!bPrevTargetEnableAnim && !bHadPrevTargetPostProc)
					{
						if (UAnimInstance* TempPostProc = TRest->GetPostProcessInstance())
						{
							// ClearAnimScriptInstance does not clear PostProcessAnimInstance (SkeletalMeshComponent.cpp:1424-1441),
							// and SetDisablePostProcessBlueprint only toggles a flag without destroying it.
							TempPostProc->UninitializeAnimation();
							if (const FObjectPropertyBase* PostProcProp = CastField<FObjectPropertyBase>(
								USkeletalMeshComponent::StaticClass()->FindPropertyByName(TEXT("PostProcessAnimInstance"))))
							{
								PostProcProp->SetObjectPropertyValue_InContainer(TRest, nullptr);
							}
						}
					}
				}
				SetSkelUpdateClothInEditor(TRest, bPrevTargetClothInEditor);
				TRest->VisibilityBasedAnimTickOption = PrevTargetVisTick;
				TRest->bWaitForParallelClothTask = bPrevTargetWaitParallelCloth;
				if (bCreatedTempTargetClothActors)
				{
					// RecreateClothingActors() releases temporary Editor cloth instances when bUpdateClothInEditor is restored to false
					TRest->RecreateClothingActors();
				}
				else
				{
					ResetClothSimulationAfterPoseRestore(TRest);
				}
			}
			for (const TWeakObjectPtr<USkinnedMeshComponent>& FolWeak : FollowerSkinnedComps)
			{
				if (USkinnedMeshComponent* Fol = FolWeak.Get(); IsValid(Fol) && Fol->IsRegistered())
				{
					Fol->UpdateComponentToWorld();
					ResetClothSimulationAfterPoseRestore(Fol);
					if (USkinnedMeshComponent* Fol2 = FolWeak.Get(); IsValid(Fol2))
					{
						Fol2->MarkRenderTransformDirty();
						Fol2->MarkRenderDynamicDataDirty();
					}
				}
			}
			for (const FSavedSibClothState& Saved : SavedSibClothStates)
			{
				if (USkeletalMeshComponent* Sib = Saved.Comp.Get(); IsValid(Sib))
				{
					if (Sib->IsRegistered() && Sib->GetSkeletalMeshAsset())
					{
						Sib->TickAnimation(0.0f, false);
						if (USkeletalMeshComponent* Sib2 = Saved.Comp.Get(); IsValid(Sib2))
						{
							Sib2->RefreshBoneTransforms(nullptr);
							if (USkeletalMeshComponent* Sib3 = Saved.Comp.Get(); IsValid(Sib3))
							{
								FinalizeBoneTransformsAndRefreshFollowers(Sib3, /*bMarkRenderDirty=*/true);
							}
						}
					}
					if (USkeletalMeshComponent* Sib4 = Saved.Comp.Get(); IsValid(Sib4))
					{
						SetSkelUpdateClothInEditor(Sib4, Saved.bUpdateClothInEditor);
						Sib4->VisibilityBasedAnimTickOption = Saved.VisTickOption;
						Sib4->bWaitForParallelClothTask = Saved.bWaitForParallelClothTask;
						if (Saved.bCreatedTempClothActors)
						{
							Sib4->RecreateClothingActors();
						}
						else
						{
							ResetClothSimulationAfterPoseRestore(Sib4);
						}
						if (USkeletalMeshComponent* Sib5 = Saved.Comp.Get(); IsValid(Sib5))
						{
							Sib5->bSuppressNotifyEventDispatch = Saved.bSuppressNotifies;
						}
					}
				}
			}
			if (UWorld* RestoreWorld = WeakTargetWorld.Get())
			{
				RestoreWorld->SendAllEndOfFrameUpdates();
			}
		};

		// Suppress AnimNotify dispatch (VFX/Audio/Gameplay notifies) during read-only diagnostic scrubbing
		// so animations like Ability_Dash never leak permanent ParticleSystemComponents onto the audited actor!
		AnimDriver->bSuppressNotifyEventDispatch = true;
		AnimDriver->bPauseAnims = false;
		AnimDriver->bEnableUpdateRateOptimizations = false;
		TargetComponent->bSuppressNotifyEventDispatch = true;
		TargetComponent->bPauseAnims = false;
		TargetComponent->bEnableUpdateRateOptimizations = false;
		for (const TWeakObjectPtr<USkeletalMeshComponent>& SibWeak : SiblingSkelComps)
		{
			if (USkeletalMeshComponent* Sib = SibWeak.Get())
			{
				Sib->bSuppressNotifyEventDispatch = true;
			}
		}

		// Synchronously enable bEnableAnimation (SetEnableAnimation(true) defers via FTSTicker on registered components;
		// UE 5.9 SetAnimationMode/SetAnimation/SetPosition/TickAnimation/RefreshBoneTransforms all early-return when false).
		AnimDriver->bEnableAnimation = true;
		SetSkelUpdateAnimationInEditor(AnimDriver, true);
		if (AnimDriver != TargetComponent)
		{
			TargetComponent->bEnableAnimation = true;
			SetSkelUpdateAnimationInEditor(TargetComponent, true);
			if (!bPrevTargetEnableAnim && TargetComponent->GetSkeletalMeshAsset() != nullptr &&
				TargetComponent->GetAnimInstance() == nullptr && TargetComponent->GetPostProcessInstance() == nullptr)
			{
				TargetComponent->InitAnim(/*bForceReinit=*/false);
			}
		}
		AnimDriver->SetAnimationMode(EAnimationMode::AnimationSingleNode);
		// UE 5.9 SkeletalMeshComponent.cpp:4258-4274: SetAnimationMode is a no-op when AnimationMode was already
		// AnimationSingleNode (e.g., bEnableAnimation==false skipped OnRegister()->InitAnim), leaving SingleNodeInstance null.
		if (AnimDriver->GetSingleNodeInstance() == nullptr && AnimDriver->GetSkeletalMeshAsset() != nullptr)
		{
			AnimDriver->InitAnim(/*bForceReinit=*/true);
		}
		AnimDriver->SetAnimation(AnimationAsset);
		AnimDriver->Stop();

		UWorld* TargetWorld = TargetComponent->GetWorld();
		bool bAnyFollowerHasCloth = false;
		for (const TWeakObjectPtr<USkinnedMeshComponent>& FolWeak : FollowerSkinnedComps)
		{
			if (USkinnedMeshComponent* Fol = FolWeak.Get(); IsChaosClothComponent(Fol))
			{
				bAnyFollowerHasCloth = true;
				break;
			}
		}
		auto HasSkelClothAssets = [](const USkeletalMeshComponent* SkelC) -> bool
		{
			if (!SkelC || SkelC->bDisableClothSimulation) return false;
			if (SkelC->GetClothingSimulationInteractor() != nullptr) return true;
			const USkeletalMesh* SM = SkelC->GetSkeletalMeshAsset();
			return SM != nullptr && SM->GetMeshClothingAssets().Num() > 0;
		};
		const bool bNeedsPhysicsSettle = (SafeSubstepHz > 0.0f) &&
			(TargetComponent->GetPostProcessInstance() != nullptr ||
			 HasSkelClothAssets(TargetComponent) ||
			 (AnimDriver != TargetComponent && HasSkelClothAssets(AnimDriver)) ||
			 bAnyFollowerHasCloth ||
			 SiblingSkelComps.Num() > 0);

		if (bNeedsPhysicsSettle)
		{
			if (AnimDriver != TargetComponent && HasSkelClothAssets(AnimDriver))
			{
				AnimDriver->bWaitForParallelClothTask = false;
				AnimDriver->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
				SetSkelUpdateClothInEditor(AnimDriver, true);
				if (AnimDriver->GetClothingSimulationInteractor() == nullptr)
				{
					AnimDriver->RecreateClothingActors();
					bCreatedTempDriverClothActors = (AnimDriver->GetClothingSimulationInteractor() != nullptr);
				}
			}
			if (HasSkelClothAssets(TargetComponent))
			{
				TargetComponent->bWaitForParallelClothTask = false;
				TargetComponent->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
				SetSkelUpdateClothInEditor(TargetComponent, true);
				if (TargetComponent->GetClothingSimulationInteractor() == nullptr)
				{
					TargetComponent->RecreateClothingActors();
					bCreatedTempTargetClothActors = (TargetComponent->GetClothingSimulationInteractor() != nullptr);
				}
			}
			for (FSavedSibClothState& Saved : SavedSibClothStates)
			{
				if (USkeletalMeshComponent* Sib = Saved.Comp.Get(); HasSkelClothAssets(Sib))
				{
					Sib->bWaitForParallelClothTask = false;
					Sib->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
					SetSkelUpdateClothInEditor(Sib, true);
					if (Sib->GetClothingSimulationInteractor() == nullptr)
					{
						Sib->RecreateClothingActors();
						Saved.bCreatedTempClothActors = (Sib->GetClothingSimulationInteractor() != nullptr);
					}
				}
			}
		}

		auto StepSkelClothIfActive = [](USkeletalMeshComponent* SkelC, float Dt)
		{
			if (!SkelC || Dt <= 0.0f || SkelC->bDisableClothSimulation || SkelC->GetClothingSimulationInteractor() == nullptr) return;
			SkelC->bWaitForParallelClothTask = false;
			SkelC->TickClothing(Dt, SkelC->ClothTickFunction);
			SkelC->WaitForExistingParallelClothSimulation_GameThread();
		};

		auto StepToAnimTime = [&](float PrevTime, float TargetTime, bool bIsFirstFrame)
		{
			if (bIsFirstFrame)
			{
				AnimDriver->SetPosition(TargetTime, /*bFireNotifies=*/false);
				AnimDriver->Stop();
			}
			const float SpanDt = bIsFirstFrame
				? (bNeedsPhysicsSettle ? 0.15f : 0.0f)
				: (FMath::Max(TargetTime - PrevTime, 0.0f) / SafeRateScale);
			const int32 SubSteps = (SafeSubstepHz > 0.0f && SpanDt > 1.0e-4f)
				? FMath::Clamp(FMath::CeilToInt32(FMath::Min(SpanDt * SafeSubstepHz, 2400.0f)), 1, 2400)
				: 1;
			const float RawSubDt = (SubSteps > 0 && SpanDt > 0.0f) ? (SpanDt / static_cast<float>(SubSteps)) : 0.0f;
			const float SubDt = (SafeSubstepHz > 0.0f) ? FMath::Min(RawSubDt, 1.0f / SafeSubstepHz) : RawSubDt;

			for (int32 sub = 0; sub < SubSteps; ++sub)
			{
				const float Frac = static_cast<float>(sub + 1) / static_cast<float>(SubSteps);
				const float CurT = bIsFirstFrame ? TargetTime : FMath::Lerp(PrevTime, TargetTime, Frac);
				AnimDriver->SetPosition(CurT, /*bFireNotifies=*/false);
				if (AnimDriver != TargetComponent)
				{
					AnimDriver->TickAnimation(SubDt, false);
					if (!WeakAnimDriver.IsValid() || !WeakTargetComponent.IsValid()) break;
					AnimDriver->RefreshBoneTransforms(nullptr);
					if (!WeakAnimDriver.IsValid() || !WeakTargetComponent.IsValid()) break;
					AnimDriver->UpdateComponentToWorld();
					FinalizeBoneTransformsAndRefreshFollowers(AnimDriver, /*bMarkRenderDirty=*/true);
					if (!WeakAnimDriver.IsValid() || !WeakTargetComponent.IsValid()) break;
					StepSkelClothIfActive(WeakAnimDriver.Get(), SubDt);
					if (USkeletalMeshComponent* DPost = WeakAnimDriver.Get(); IsValid(DPost))
					{
						DPost->MarkRenderTransformDirty();
						DPost->MarkRenderDynamicDataDirty();
					}
				}
				for (const TWeakObjectPtr<USkeletalMeshComponent>& WeakIC : WeakIntermediateComps)
				{
					if (USkeletalMeshComponent* IC = WeakIC.Get(); IsValid(IC) && IC->IsRegistered())
					{
						IC->TickAnimation(SubDt, false);
						if (!WeakIC.IsValid()) break;
						IC->RefreshBoneTransforms(nullptr);
						if (!WeakIC.IsValid()) break;
						IC->UpdateComponentToWorld();
						FinalizeBoneTransformsAndRefreshFollowers(IC, /*bMarkRenderDirty=*/true);
						if (USkeletalMeshComponent* ICPost = WeakIC.Get(); IsValid(ICPost))
						{
							ICPost->MarkRenderTransformDirty();
						}
					}
				}
				if (!WeakTargetComponent.IsValid()) break;
				TargetComponent->TickAnimation(SubDt, false);
				if (!WeakTargetComponent.IsValid()) break;
				TargetComponent->RefreshBoneTransforms(nullptr);
				if (!WeakTargetComponent.IsValid()) break;
				TargetComponent->UpdateComponentToWorld();
				FinalizeBoneTransformsAndRefreshFollowers(TargetComponent, /*bMarkRenderDirty=*/true);
				if (!WeakTargetComponent.IsValid()) break;
				if (SubDt > 0.0f)
				{
					TickActorNonSkeletalHelperComponents(TargetComponent->GetOwner(), SubDt);
					if (!WeakTargetComponent.IsValid()) break;
				}
				StepSkelClothIfActive(WeakTargetComponent.Get(), SubDt);
				if (USkeletalMeshComponent* TPost = WeakTargetComponent.Get(); IsValid(TPost))
				{
					TPost->MarkRenderTransformDirty();
					TPost->MarkRenderDynamicDataDirty();
				}

				for (const TWeakObjectPtr<USkinnedMeshComponent>& FolWeak : FollowerSkinnedComps)
				{
					if (USkinnedMeshComponent* Fol = FolWeak.Get(); Fol && Fol->IsRegistered())
					{
						if (SubDt > 0.0f && IsChaosClothComponent(Fol))
						{
							StepChaosClothComponentSync(Fol, SubDt);
						}
						if (USkinnedMeshComponent* Fol2 = FolWeak.Get(); IsValid(Fol2))
						{
							Fol2->UpdateComponentToWorld();
							Fol2->MarkRenderTransformDirty();
							Fol2->MarkRenderDynamicDataDirty();
						}
					}
				}
				for (const TWeakObjectPtr<USkeletalMeshComponent>& SibWeak : SiblingSkelComps)
				{
					if (USkeletalMeshComponent* Sib = SibWeak.Get(); Sib && Sib->IsRegistered() && Sib->GetSkeletalMeshAsset())
					{
						Sib->TickAnimation(SubDt, false);
						if (!SibWeak.IsValid()) continue;
						Sib->RefreshBoneTransforms(nullptr);
						if (!SibWeak.IsValid()) continue;
						Sib->UpdateComponentToWorld();
						FinalizeBoneTransformsAndRefreshFollowers(Sib, /*bMarkRenderDirty=*/true);
						if (!SibWeak.IsValid()) continue;
						StepSkelClothIfActive(SibWeak.Get(), SubDt);
						if (USkeletalMeshComponent* SibPost = SibWeak.Get(); IsValid(SibPost))
						{
							SibPost->MarkRenderTransformDirty();
							SibPost->MarkRenderDynamicDataDirty();
						}
					}
				}
			}
			if (TargetWorld)
			{
				TargetWorld->SendAllEndOfFrameUpdates();
			}
			FlushRenderingCommands();
		};

		auto ResolveTrackedFocusFrame = [&](FTransform& OutFocusXf, FVector& OutFocusWorld, FVector& OutNormalWorld)
		{
			OutFocusXf = TargetComponent->GetComponentTransform();
			if (!FocusSocketOrBoneName.IsNone())
			{
				if (const USkeletalMeshSocket* Sock = TargetComponent->GetSocketByName(FocusSocketOrBoneName))
				{
					FTransform BoneWorldXf;
					const int32 SockBoneIdx = TargetComponent->GetBoneIndex(Sock->BoneName);
					if (SockBoneIdx != INDEX_NONE &&
						TryGetValidBoneWorldTransform(TargetComponent, SockBoneIdx, BoneWorldXf, /*bAllowRefPoseFallback=*/true))
					{
						OutFocusXf = Sock->GetSocketLocalTransform() * BoneWorldXf;
					}
				}
				else
				{
					const int32 BoneIdx = TargetComponent->GetBoneIndex(FocusSocketOrBoneName);
					FTransform BoneWorldXf;
					if (BoneIdx != INDEX_NONE &&
						TryGetValidBoneWorldTransform(TargetComponent, BoneIdx, BoneWorldXf, /*bAllowRefPoseFallback=*/true))
					{
						OutFocusXf = BoneWorldXf;
					}
				}
			}
			OutFocusWorld = LocalFocusOffset.IsNearlyZero() && FocusSocketOrBoneName.IsNone()
				? TargetComponent->Bounds.Origin
				: OutFocusXf.TransformPosition(LocalFocusOffset);
			OutNormalWorld = OutFocusXf.TransformVectorNoScale(SafeLocalOut).GetSafeNormal();
			if (OutNormalWorld.IsNearlyZero())
			{
				OutNormalWorld = TargetComponent->GetComponentQuat().RotateVector(FVector::RightVector).GetSafeNormal();
			}
		};

		FCaptureSession Session(TargetWorld, 256);
		UPrimitiveComponent* EffectiveBodyAnim = OptionalUnderlyingBodyComponent
			? OptionalUnderlyingBodyComponent
			: FindCompanionBodySkinnedComponent(TargetComponent);
		USkinnedMeshComponent* CompanionFaceAnim = EffectiveBodyAnim
			? FindCompanionFaceSkinnedComponent(EffectiveBodyAnim)
			: nullptr;
		TWeakObjectPtr<UPrimitiveComponent> WeakEffectiveBodyAnim(EffectiveBodyAnim);
		TWeakObjectPtr<USkinnedMeshComponent> WeakCompanionFaceAnim(CompanionFaceAnim);
		TWeakObjectPtr<UPrimitiveComponent> WeakExplicitBodyAnim(OptionalUnderlyingBodyComponent);

		TArray<FVector> BaselineWorldPositions;
		TArray<FVector> PrevLocalPositions;
		TArray<bool> PrevValidFocusVerts;
		float PrevTimeSec = SafeStartSec;
		int32 WorstFoldFrameIdx = INDEX_NONE;
		int32 WorstStrainFrameIdx = INDEX_NONE;
		int32 WorstJumpFrameIdx = INDEX_NONE;
		float BestWorstStrainDelta = 0.0f;

		FString FullOutDir;
		if (!OutputDirectory.IsEmpty())
		{
			FullOutDir = FPaths::ConvertRelativePathToFull(OutputDirectory);
			IFileManager::Get().MakeDirectory(*FullOutDir, true);
		}

		for (int32 s = 0; s < SafeSamples; ++s)
		{
			const float Alpha = (SafeSamples > 1) ? (static_cast<float>(s) / static_cast<float>(SafeSamples - 1)) : 0.0f;
			const float T = FMath::Lerp(SafeStartSec, SafeEndSec, Alpha);
			const float FrameDt = FMath::Max(T - PrevTimeSec, 1.0e-4f);

			StepToAnimTime(PrevTimeSec, T, s == 0);
			if (!WeakTargetComponent.IsValid()) break;
			USkeletalMeshComponent* LiveTgt = WeakTargetComponent.Get();
			UPrimitiveComponent* LiveEffBody = WeakEffectiveBodyAnim.Get();
			USkinnedMeshComponent* LiveCompFace = WeakCompanionFaceAnim.Get();
			UPrimitiveComponent* LiveExplicitBody = WeakExplicitBodyAnim.Get();

			TArray<UPrimitiveComponent*> FrameComps;
			if (IsValid(LiveEffBody) && LiveEffBody != LiveTgt) FrameComps.AddUnique(LiveEffBody);
			if (IsValid(LiveCompFace) && LiveCompFace != LiveTgt) FrameComps.AddUnique(LiveCompFace);
			FrameComps.AddUnique(LiveTgt);
			SortComponentsBodyFaceFirst(FrameComps);
			Session.PrepareFrameForComponents(FrameComps);
			// When Body was auto-discovered (OptionalUnderlyingBodyComponent == nullptr), explicitly dispatch
			// Body & Face SkinCache VRAM BEFORE EvaluateMeshWithSession so GPU UMeshDeformers read current-frame Body!
			if (Session.HasHardwareRhi() && LiveEffBody != LiveExplicitBody)
			{
				if (IsValid(LiveEffBody) && LiveEffBody != LiveTgt)
				{
					(void)Session.GetOrReadGeometry(LiveEffBody);
				}
				if (IsValid(LiveCompFace) && LiveCompFace != LiveTgt)
				{
					(void)Session.GetOrReadGeometry(LiveCompFace);
				}
				if (!WeakTargetComponent.IsValid()) break;
				LiveTgt = WeakTargetComponent.Get();
				LiveExplicitBody = WeakExplicitBodyAnim.Get();
			}

			FTransform FocusXf;
			FVector FocusPt, OutAxis;
			ResolveTrackedFocusFrame(FocusXf, FocusPt, OutAxis);

			FAnimationFrameStamp FS;
			FS.TimeSec = T;
			FS.FocusWorldLocation = FocusPt;
			FS.MeshStamp = EvaluateMeshWithSession(
				Session,
				LiveTgt,
				FocusPt,
				OutAxis,
				SafeRadiusCm,
				FString(),
				FVector::ZeroVector,
				FRotator::ZeroRotator,
				28.0f,
				LiveExplicitBody,
				BaselineWorldPositions.Num() > 0 ? &BaselineWorldPositions : nullptr);

			// Compute jump & speed strictly inside FocusXf's local frame (so rigid locomotion never false-triggers!)
			if (const FActualGpuMeshReadbackData* CurGeom = Session.GetOrReadGeometry(TargetComponent))
			{
				if (s == 0)
				{
					BaselineWorldPositions = CurGeom->WorldPositions;
				}
				const int32 NumV = CurGeom->WorldPositions.Num();
				TArray<FVector> CurLocalPos;
				TArray<bool> CurValidFocus;
				CurLocalPos.SetNumZeroed(NumV);
				CurValidFocus.Init(false, NumV);

				float MaxJumpMm = 0.0f;
				float MaxSpeedCmS = 0.0f;
				for (int32 v = 0; v < NumV; ++v)
				{
					if (!CurGeom->ValidSectionVertexMask[v]) continue;
					const FVector& PW = CurGeom->WorldPositions[v];
					if (PW.ContainsNaN() || FVector::DistSquared(PW, FocusPt) > FMath::Square(SafeRadiusCm)) continue;
					CurLocalPos[v] = FocusXf.InverseTransformPositionNoScale(PW);
					if (CurLocalPos[v].ContainsNaN()) continue;
					CurValidFocus[v] = true;
					if (s > 0 && PrevLocalPositions.Num() == NumV && PrevValidFocusVerts[v])
					{
						const float JumpCm = static_cast<float>(FVector::Distance(CurLocalPos[v], PrevLocalPositions[v]));
						if (FMath::IsFinite(JumpCm))
						{
							MaxJumpMm = FMath::Max(MaxJumpMm, JumpCm * 10.0f);
							MaxSpeedCmS = FMath::Max(MaxSpeedCmS, JumpCm / FrameDt);
						}
					}
				}
				FS.LocalMaxVertexJumpMm = MaxJumpMm;
				FS.LocalMaxVertexSpeedCmPerSec = MaxSpeedCmS;
				PrevLocalPositions = MoveTemp(CurLocalPos);
				PrevValidFocusVerts = MoveTemp(CurValidFocus);
			}

			if (FS.MeshStamp.GpuFoldedOrDegenerateTriangleCount > 0)
			{
				++Report.TotalFoldedTriangleFrames;
				if (FS.MeshStamp.GpuFoldedOrDegenerateTriangleCount > Report.PeakFoldedTriangleCount)
				{
					Report.PeakFoldedTriangleCount = FS.MeshStamp.GpuFoldedOrDegenerateTriangleCount;
					Report.WorstFoldedFrameTimeSec = T;
					WorstFoldFrameIdx = s;
				}
			}
			if (FS.MeshStamp.GpuMaxDihedralCreaseDeg > Report.PeakDihedralCreaseDeg)
			{
				Report.PeakDihedralCreaseDeg = FS.MeshStamp.GpuMaxDihedralCreaseDeg;
				Report.WorstDihedralFrameTimeSec = T;
			}
			if (FS.MeshStamp.GpuMaxEdgeStretchRatio > Report.PeakEdgeStretchRatio)
			{
				Report.PeakEdgeStretchRatio = FS.MeshStamp.GpuMaxEdgeStretchRatio;
				Report.WorstEdgeStretchFrameTimeSec = T;
			}
			if (FS.MeshStamp.GpuMinEdgeCompressionRatio < Report.MinEdgeCompressionRatio)
			{
				Report.MinEdgeCompressionRatio = FS.MeshStamp.GpuMinEdgeCompressionRatio;
				Report.WorstEdgeCompressionFrameTimeSec = T;
			}
			const float StrainDelta = FMath::Max(FS.MeshStamp.GpuMaxEdgeStretchRatio - 1.0f, 1.0f - FS.MeshStamp.GpuMinEdgeCompressionRatio);
			if (StrainDelta > BestWorstStrainDelta)
			{
				BestWorstStrainDelta = StrainDelta;
				WorstStrainFrameIdx = s;
			}
			if (FS.LocalMaxVertexJumpMm > Report.PeakLocalVertexJumpMm)
			{
				Report.PeakLocalVertexJumpMm = FS.LocalMaxVertexJumpMm;
				Report.WorstJumpFrameTimeSec = T;
				WorstJumpFrameIdx = s;
			}
			if (FS.MeshStamp.GpuPokeThroughVertexCount > 0)
			{
				++Report.TotalPokeThroughFrames;
			}

			Report.FrameStamps.Add(MoveTemp(FS));
			PrevTimeSec = T;
		}

		Report.SampledFrameCount = Report.FrameStamps.Num();

		if (bRenderWorstKeyframeScreenshots && !FullOutDir.IsEmpty() && Report.FrameStamps.Num() > 0)
		{
			TArray<int32> KeyIndices;
			auto AddKey = [&KeyIndices](int32 Idx)
			{
				if (Idx != INDEX_NONE) KeyIndices.AddUnique(Idx);
			};
			AddKey(0);
			AddKey(WorstFoldFrameIdx);
			AddKey(WorstStrainFrameIdx);
			AddKey(WorstJumpFrameIdx);
			if (KeyIndices.Num() <= 1) AddKey(Report.FrameStamps.Num() / 2);
			KeyIndices.Sort();

			float ReplayPrevT = SafeStartSec;
			for (int32 k = 0; k < KeyIndices.Num(); ++k)
			{
				const int32 KIdx = KeyIndices[k];
				const FAnimationFrameStamp& KFS = Report.FrameStamps[KIdx];
				StepToAnimTime(ReplayPrevT, KFS.TimeSec, k == 0);
				ReplayPrevT = KFS.TimeSec;
				if (!WeakTargetComponent.IsValid()) break;
				USkeletalMeshComponent* LiveKTgt = WeakTargetComponent.Get();
				UPrimitiveComponent* LiveKEffBody = WeakEffectiveBodyAnim.Get();
				USkinnedMeshComponent* LiveKFace = WeakCompanionFaceAnim.Get();
				UPrimitiveComponent* LiveKExplicitBody = WeakExplicitBodyAnim.Get();
				TArray<UPrimitiveComponent*> KeyFrameComps;
				if (IsValid(LiveKEffBody) && LiveKEffBody != LiveKTgt) KeyFrameComps.AddUnique(LiveKEffBody);
				if (IsValid(LiveKFace) && LiveKFace != LiveKTgt) KeyFrameComps.AddUnique(LiveKFace);
				KeyFrameComps.AddUnique(LiveKTgt);
				SortComponentsBodyFaceFirst(KeyFrameComps);
				Session.PrepareFrameForComponents(KeyFrameComps);
				if (Session.HasHardwareRhi() && LiveKEffBody != LiveKExplicitBody)
				{
					if (IsValid(LiveKEffBody) && LiveKEffBody != LiveKTgt) (void)Session.GetOrReadGeometry(LiveKEffBody);
					if (IsValid(LiveKFace) && LiveKFace != LiveKTgt) (void)Session.GetOrReadGeometry(LiveKFace);
					if (!WeakTargetComponent.IsValid()) break;
					LiveKTgt = WeakTargetComponent.Get();
					LiveKExplicitBody = WeakExplicitBodyAnim.Get();
				}

				FTransform FocusXf;
				FVector FocusPt, OutAxis;
				ResolveTrackedFocusFrame(FocusXf, FocusPt, OutAxis);

				const FVector CamLoc = FocusPt + OutAxis * FMath::Max(SafeRadiusCm * 4.2f, 55.0f);
				const FRotator CamRot = (FocusPt - CamLoc).Rotation();
				if (Session.HasHardwareRhi() && WeakTargetWorld.IsValid())
				{
					const FString KeyframePng = FPaths::Combine(FullOutDir, FString::Printf(TEXT("anim_keyframe_%s_f%02d_t%.2fs.png"), *AnimationAsset->GetName(), KIdx, KFS.TimeSec));
					if (CaptureFullDetailShowcaseScreenshot(WeakTargetWorld.Get(), KeyframePng, CamLoc, CamRot, 32.0f, 1920, 1080, 12, 0.15f))
					{
						Report.SavedKeyframePaths.Add(FPaths::ConvertRelativePathToFull(KeyframePng));
					}
				}
				if (!WeakTargetComponent.IsValid()) break;
				LiveKTgt = WeakTargetComponent.Get();
				LiveKExplicitBody = WeakExplicitBodyAnim.Get();

				const FString StripPath = FPaths::Combine(FullOutDir, FString::Printf(TEXT("anim_strip_%s_f%02d_t%.2fs.png"), *AnimationAsset->GetName(), KIdx, KFS.TimeSec));
				const FMeshValidationStamp StripStamp = EvaluateMeshWithSession(
					Session, LiveKTgt, FocusPt, OutAxis, SafeRadiusCm, StripPath,
					CamLoc, CamRot, 28.0f, LiveKExplicitBody,
					BaselineWorldPositions.Num() > 0 ? &BaselineWorldPositions : nullptr);
				if (!StripStamp.DiagnosticStripPngPath.IsEmpty())
				{
					Report.SavedDataOpticsStripPaths.Add(StripStamp.DiagnosticStripPngPath);
				}
			}
		}

		if (!FullOutDir.IsEmpty())
		{
			auto SafeJsonNum = [](double V) -> double { return FMath::IsFinite(V) ? V : 0.0; };
			TSharedRef<FJsonObject> RootJson = MakeShared<FJsonObject>();
			RootJson->SetStringField(TEXT("component"), Report.ComponentName);
			RootJson->SetStringField(TEXT("animation"), Report.AnimationAssetName);
			RootJson->SetNumberField(TEXT("sampled_frames"), Report.SampledFrameCount);
			RootJson->SetNumberField(TEXT("peak_folded_triangles"), Report.PeakFoldedTriangleCount);
			RootJson->SetNumberField(TEXT("peak_dihedral_deg"), SafeJsonNum(Report.PeakDihedralCreaseDeg));
			RootJson->SetNumberField(TEXT("peak_edge_stretch"), SafeJsonNum(Report.PeakEdgeStretchRatio));
			RootJson->SetNumberField(TEXT("min_edge_compression"), SafeJsonNum(Report.MinEdgeCompressionRatio));
			RootJson->SetNumberField(TEXT("peak_vertex_jump_mm"), SafeJsonNum(Report.PeakLocalVertexJumpMm));

			TArray<TSharedPtr<FJsonValue>> FramesJson;
			for (const FAnimationFrameStamp& FS : Report.FrameStamps)
			{
				TSharedRef<FJsonObject> FObj = MakeShared<FJsonObject>();
				FObj->SetNumberField(TEXT("time_sec"), SafeJsonNum(FS.TimeSec));
				FObj->SetNumberField(TEXT("folded_tris"), FS.MeshStamp.GpuFoldedOrDegenerateTriangleCount);
				FObj->SetNumberField(TEXT("max_dihedral_deg"), SafeJsonNum(FS.MeshStamp.GpuMaxDihedralCreaseDeg));
				FObj->SetNumberField(TEXT("max_edge_stretch"), SafeJsonNum(FS.MeshStamp.GpuMaxEdgeStretchRatio));
				FObj->SetNumberField(TEXT("min_edge_compress"), SafeJsonNum(FS.MeshStamp.GpuMinEdgeCompressionRatio));
				FObj->SetNumberField(TEXT("local_vertex_jump_mm"), SafeJsonNum(FS.LocalMaxVertexJumpMm));
				FObj->SetNumberField(TEXT("local_vertex_speed_cm_s"), SafeJsonNum(FS.LocalMaxVertexSpeedCmPerSec));
				FObj->SetNumberField(TEXT("poke_through_verts"), FS.MeshStamp.GpuPokeThroughVertexCount);
				FramesJson.Add(MakeShared<FJsonValueObject>(FObj));
			}
			RootJson->SetArrayField(TEXT("frames"), FramesJson);

			FString JsonStr;
			TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&JsonStr);
			if (FJsonSerializer::Serialize(RootJson, Writer))
			{
				const FString JsonPath = FPaths::Combine(FullOutDir, FString::Printf(TEXT("anim_gpu_report_%s.json"), *AnimationAsset->GetName()));
				FFileHelper::SaveStringToFile(JsonStr, *JsonPath);
			}
		}

		// AnimDriver state is restored automatically by ON_SCOPE_EXIT above.
		{
			for (int32 fi = 0; fi < Report.FrameStamps.Num(); ++fi)
			{
				const FAnimationFrameStamp& FS = Report.FrameStamps[fi];
				for (FOpticsVertexOffender Off : FS.MeshStamp.TopOffenders)
				{
					Off.FrameIndex = fi;
					Report.TopOffenders.Add(MoveTemp(Off));
				}
				if (FS.LocalMaxVertexJumpMm > 5.0f)
				{
					FOpticsVertexOffender JumpOff;
					JumpOff.FrameIndex = fi;
					JumpOff.IssueType = TEXT("ANIM_VERTEX_JUMP_SPIKE");
					JumpOff.RegionName = FocusSocketOrBoneName.ToString();
					JumpOff.LocationCm = FS.FocusWorldLocation;
					JumpOff.SeverityMm = FS.LocalMaxVertexJumpMm;
					JumpOff.SecondaryMetricMm = FS.LocalMaxVertexSpeedCmPerSec;
					JumpOff.Detail = FString::Printf(TEXT("Frame %d (t=%.2fs) local vertex jump=%.2f mm (speed=%.1f cm/s)."),
						fi, FS.TimeSec, FS.LocalMaxVertexJumpMm, FS.LocalMaxVertexSpeedCmPerSec);
					Report.TopOffenders.Add(MoveTemp(JumpOff));
				}
			}
			FinalizeTopOpticsOffenders(Report.TopOffenders, 16);
			TArray<FString> AnimCodes;
			if (Report.TotalFoldedTriangleFrames > 0) AnimCodes.Add(TEXT("ANIM_FOLDED_TRIANGLES"));
			if (Report.TotalPokeThroughFrames > 0) AnimCodes.Add(TEXT("ANIM_GARMENT_POKE_THROUGH"));
			const bool bAnimClean = (AnimCodes.Num() == 0 && Report.SampledFrameCount > 0);
			const FOpticsJsonMetric Metrics[] = {
				FOpticsJsonMetric::Str(TEXT("componentName"), Report.ComponentName),
				FOpticsJsonMetric::Str(TEXT("animationAssetName"), Report.AnimationAssetName),
				FOpticsJsonMetric::Number(TEXT("sampledFrameCount"), Report.SampledFrameCount),
				FOpticsJsonMetric::Number(TEXT("totalFoldedTriangleFrames"), Report.TotalFoldedTriangleFrames),
				FOpticsJsonMetric::Number(TEXT("peakFoldedTriangleCount"), Report.PeakFoldedTriangleCount),
				FOpticsJsonMetric::Number(TEXT("peakDihedralCreaseDeg"), Report.PeakDihedralCreaseDeg),
				FOpticsJsonMetric::Number(TEXT("peakEdgeStretchRatio"), Report.PeakEdgeStretchRatio),
				FOpticsJsonMetric::Number(TEXT("minEdgeCompressionRatio"), Report.MinEdgeCompressionRatio),
				FOpticsJsonMetric::Number(TEXT("peakLocalVertexJumpMm"), Report.PeakLocalVertexJumpMm),
				FOpticsJsonMetric::Number(TEXT("totalPokeThroughFrames"), Report.TotalPokeThroughFrames)
			};
			Report.SummaryJson = BuildOpticsSummaryJson(
				TEXT("RunAnimationDataOptics"),
				bAnimClean,
				(AnimCodes.Num() > 0) ? AnimCodes[0] : TEXT("NONE"),
				AnimCodes,
				Metrics,
				Report.TopOffenders,
				16);
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — Animation] %s on %s (%d frames, %.2f..%.2fs / %.2fs, Focus=%s r=%.1fcm) | FoldedFrames=%d (Peak=%d @ %.2fs), PeakDihedral=%.1fdeg, Strain=[%.2fx..%.2fx], PeakLocalJump=%.2fmm, PokeFrames=%d, Keyframes=%d, Strips=%d"),
			*AnimationAsset->GetName(),
			*TargetComponent->GetName(),
			Report.SampledFrameCount,
			SafeStartSec,
			SafeEndSec,
			FullLengthSec,
			*FocusSocketOrBoneName.ToString(),
			SafeRadiusCm,
			Report.TotalFoldedTriangleFrames,
			Report.PeakFoldedTriangleCount,
			Report.WorstFoldedFrameTimeSec,
			Report.PeakDihedralCreaseDeg,
			Report.MinEdgeCompressionRatio,
			Report.PeakEdgeStretchRatio,
			Report.PeakLocalVertexJumpMm,
			Report.TotalPokeThroughFrames,
			Report.SavedKeyframePaths.Num(),
			Report.SavedDataOpticsStripPaths.Num());

		return Report;
	}

	bool RenderDiagnosticStrip(
		UPrimitiveComponent* TargetComponent,
		const FString& OutputPngPath,
		FVector FocusPointWorld,
		float FocusRadiusCm,
		FVector CameraLocation,
		FRotator CameraRotation,
		float CameraFovDeg,
		UPrimitiveComponent* OptionalUnderlyingBodyComponent,
		int32 Resolution)
	{
		if (!TargetComponent || OutputPngPath.IsEmpty()) return false;
		const FVector OutAxis = CameraLocation.IsNearlyZero()
			? TargetComponent->GetComponentQuat().RotateVector(FVector::RightVector).GetSafeNormal()
			: (CameraLocation - FocusPointWorld).GetSafeNormal();
		const FMeshValidationStamp Stamp = RunMeshDataOptics(
			TargetComponent,
			FocusPointWorld,
			OutAxis,
			FocusRadiusCm,
			OutputPngPath,
			CameraLocation,
			CameraRotation,
			CameraFovDeg,
			OptionalUnderlyingBodyComponent,
			Resolution);
		return !Stamp.DiagnosticStripPngPath.IsEmpty();
	}
}
