// Copyright Solarian Industries LLC. MIT License.

#include "ADO/ADO_SkinCache.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Animation/AnimSequenceBase.h"
#include "Animation/MorphTarget.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "RenderingThread.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/GCObjectScopeGuard.h"

namespace ADO_NS
{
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

		const FVector SafeOutAxis = ExpectedOutwardNormal.IsNearlyZero() ? FVector::ForwardVector : ExpectedOutwardNormal.GetSafeNormal();
		FVector TanU, TanV;
		SafeOutAxis.FindBestAxisVectors(TanU, TanV);
		const float SafeFocusRad = FMath::Clamp(FocusRadiusCm, 0.75f, 35.0f);
		const float SafeFov = FMath::Clamp(CameraFovDeg, 10.0f, 75.0f);

		const bool bAutoGbufferCamera = OptionalCameraLocation.IsNearlyZero() && OptionalCameraRotation.IsNearlyZero();
		FVector EvalOutAxis = SafeOutAxis;
		FVector EvalCamLoc = OptionalCameraLocation.IsNearlyZero()
			? (WorldFocusPoint + EvalOutAxis * FMath::Max(SafeFocusRad * 4.5f, 18.0f))
			: OptionalCameraLocation;
		FRotator EvalCamRot = bAutoGbufferCamera ? (-EvalOutAxis).Rotation() : OptionalCameraRotation;

		const bool bHasHardwareRhi = Session.HasHardwareRhi();
		if (bHasHardwareRhi)
		{
			TArray<UPrimitiveComponent*> WarmComps;
			WarmComps.Add(TargetComponent);
			if (OptionalUnderlyingBodyComponent) WarmComps.Add(OptionalUnderlyingBodyComponent);
			FAovFrame WarmAov;
			Session.CaptureAovFrame(WarmComps, EvalCamLoc, EvalCamRot, /*bOrtho=*/false, SafeFov, /*bBase=*/false, /*bHdr=*/false, WarmAov);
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
					PerVertExcursionMm[v] = static_cast<float>(FVector::Distance(TargetGpu.WorldPositions[v], (*OptionalPrevPositionsForExcursion)[v]) * 10.0);
				}
			}

			// CPU-vs-GPU divergence comparison (bone-only vs full CPU skinning + MorphTargets)
			const FSkeletalMeshRenderData* SkelRD = TargetSkinned ? TargetSkinned->GetSkeletalMeshRenderData() : nullptr;
			if (TargetSkinned && SkelRD && SkelRD->LODRenderData.IsValidIndex(TargetGpu.ActiveLOD))
			{
				const FSkeletalMeshLODRenderData& LODData = SkelRD->LODRenderData[TargetGpu.ActiveLOD];
				const FSkinWeightVertexBuffer* SWBuf = TargetSkinned->GetSkinWeightBuffer(TargetGpu.ActiveLOD);
				if (SWBuf && IsSkinWeightsCPUAccessible(SWBuf, static_cast<uint32>(TargetGpu.WorldPositions.Num())))
				{
					TArray<FMatrix44f> RefToLocals;
					TargetSkinned->GetCurrentRefToLocalMatrices(RefToLocals, TargetGpu.ActiveLOD);
					TArray<FVector3f> CpuBoneLocalPos;
					USkinnedMeshComponent::ComputeSkinnedPositions(TargetSkinned, CpuBoneLocalPos, RefToLocals, LODData, *SWBuf);

					TArray<FVector3f> PreSkinMorphDelta;
					PreSkinMorphDelta.SetNumZeroed(CpuBoneLocalPos.Num());
					if (USkeletalMeshComponent* TargetSkelComp = Cast<USkeletalMeshComponent>(TargetSkinned))
					{
						if (USkeletalMesh* MeshAsset = TargetSkelComp->GetSkeletalMeshAsset())
						{
							for (const auto& CurveKV : TargetSkelComp->GetMorphTargetCurves())
							{
								if (FMath::IsNearlyZero(CurveKV.Value, 1.0e-4f)) continue;
								const UMorphTarget* MT = MeshAsset->FindMorphTarget(CurveKV.Key);
								if (!MT || !MT->GetMorphLODModels().IsValidIndex(TargetGpu.ActiveLOD)) continue;
								for (const FMorphTargetDelta& DeltaItem : MT->GetMorphTargetDeltas(TargetGpu.ActiveLOD))
								{
									const uint32 SrcV = DeltaItem.SourceIdx;
									if (PreSkinMorphDelta.IsValidIndex(static_cast<int32>(SrcV)))
									{
										PreSkinMorphDelta[SrcV] += DeltaItem.PositionDelta * CurveKV.Value;
									}
								}
							}
						}
					}

					const FTransform CompXf = TargetComponent->GetComponentTransform();
					const int32 MaxInf = static_cast<int32>(SWBuf->GetMaxBoneInfluences());
					for (int32 v = 0; v < CpuBoneLocalPos.Num(); ++v)
					{
						if (!TargetGpu.ValidSectionVertexMask[v]) continue;
						const FVector GpuW = TargetGpu.WorldPositions[v];
						if (FVector::DistSquared(GpuW, WorldFocusPoint) > FMath::Square(SafeFocusRad)) continue;

						const FVector CpuBoneW = CompXf.TransformPosition(FVector(CpuBoneLocalPos[v]));
						Stamp.MaxCpuBoneOnlyVsGpuMm = FMath::Max(Stamp.MaxCpuBoneOnlyVsGpuMm, static_cast<float>(FVector::Distance(GpuW, CpuBoneW)) * 10.0f);

						FVector3f FullLocal = CpuBoneLocalPos[v];
						if (!PreSkinMorphDelta[v].IsNearlyZero(1.0e-5f))
						{
							int32 FoundSec = INDEX_NONE;
							for (int32 s = 0; s < LODData.RenderSections.Num(); ++s)
							{
								const FSkelMeshRenderSection& Sec = LODData.RenderSections[s];
								if (v >= static_cast<int32>(Sec.BaseVertexIndex) && v < static_cast<int32>(Sec.BaseVertexIndex + Sec.NumVertices))
								{
									FoundSec = s;
									break;
								}
							}
							if (FoundSec != INDEX_NONE)
							{
								const FSkelMeshRenderSection& Sec = LODData.RenderSections[FoundSec];
								FVector3f SkinnedDelta = FVector3f::ZeroVector;
								for (int32 inf = 0; inf < MaxInf; ++inf)
								{
									const uint16 RawW = SWBuf->GetBoneWeight(v, inf);
									if (RawW == 0) continue;
									const float W = static_cast<float>(RawW) / 65535.0f;
									const uint16 LocBone = SWBuf->GetBoneIndex(v, inf);
									if (Sec.BoneMap.IsValidIndex(LocBone))
									{
										const FBoneIndexType RefBone = Sec.BoneMap[LocBone];
										if (RefToLocals.IsValidIndex(RefBone))
										{
											SkinnedDelta += RefToLocals[RefBone].TransformVector(PreSkinMorphDelta[v]) * W;
										}
									}
								}
								FullLocal += SkinnedDelta;
							}
						}
						const FVector CpuFullW = CompXf.TransformPosition(FVector(FullLocal));
						Stamp.MaxCpuFullVsGpuMm = FMath::Max(Stamp.MaxCpuFullVsGpuMm, static_cast<float>(FVector::Distance(GpuW, CpuFullW)) * 10.0f);
					}
				}
			}

			// Reference positions for edge-strain computation
			TArray<FVector> RefLocalPos;
			if (TargetSkinned && SkelRD && SkelRD->LODRenderData.IsValidIndex(TargetGpu.ActiveLOD))
			{
				const FPositionVertexBuffer& RefPosVB = SkelRD->LODRenderData[TargetGpu.ActiveLOD].StaticVertexBuffers.PositionVertexBuffer;
				if (RefPosVB.GetNumVertices() == static_cast<uint32>(TargetGpu.WorldPositions.Num()) && RefPosVB.GetVertexData() != nullptr)
				{
					RefLocalPos.SetNumUninitialized(TargetGpu.WorldPositions.Num());
					for (int32 v = 0; v < TargetGpu.WorldPositions.Num(); ++v)
					{
						RefLocalPos[v] = FVector(RefPosVB.VertexPosition(v));
					}
				}
			}
			const FVector CompScale = TargetComponent->GetComponentTransform().GetScale3D();
			const double MeanCompScale = (FMath::Abs(CompScale.X) + FMath::Abs(CompScale.Y) + FMath::Abs(CompScale.Z)) / 3.0;
			const double SafeRefScale = (MeanCompScale > 1.0e-4) ? MeanCompScale : 1.0;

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
			FVector ApexWorldPos = WorldFocusPoint;

			const double FocusRadSq = FMath::Square(static_cast<double>(SafeFocusRad));
			const double RingInnerSq = FMath::Square(static_cast<double>(SafeFocusRad * 0.85f));
			const double RingOuterSq = FMath::Square(static_cast<double>(SafeFocusRad * 1.65f));

			for (int32 v = 0; v < TargetGpu.WorldPositions.Num(); ++v)
			{
				if (!TargetGpu.ValidSectionVertexMask[v]) continue;
				const FVector& P = TargetGpu.WorldPositions[v];
				const double DistSq = FVector::DistSquared(P, WorldFocusPoint);
				if (DistSq <= FocusRadSq)
				{
					LocalFocusPoints.Add(P);
					LocalAvgNormal += TargetGpu.WorldNormals[v];
					const double ProjOut = FVector::DotProduct(P - WorldFocusPoint, SafeOutAxis);
					if (ProjOut > MaxOutwardProjCm)
					{
						MaxOutwardProjCm = ProjOut;
						ApexWorldPos = P;
					}
				}
				if (DistSq >= RingInnerSq && DistSq <= RingOuterSq)
				{
					const FVector D = P - WorldFocusPoint;
					AnnularSamplesUVW.Add(FVector(
						FVector::DotProduct(D, TanU),
						FVector::DotProduct(D, TanV),
						FVector::DotProduct(D, SafeOutAxis)));
				}
			}

			if (!LocalAvgNormal.IsNearlyZero())
			{
				LocalAvgNormal.Normalize();
				if (bAutoGbufferCamera && FVector::DotProduct(LocalAvgNormal, SafeOutAxis) > 0.25)
				{
					EvalOutAxis = LocalAvgNormal;
					EvalCamLoc = WorldFocusPoint + EvalOutAxis * FMath::Max(SafeFocusRad * 4.5f, 18.0f);
					EvalCamRot = (-EvalOutAxis).Rotation();
				}
			}
			else
			{
				LocalAvgNormal = SafeOutAxis;
			}

			if (LocalFocusPoints.Num() > 0 && AnnularSamplesUVW.Num() > 0)
			{
				const double BaselineCm = EvaluateTiltInvariantAnnularBaselineCm(AnnularSamplesUVW);
				Stamp.GpuLocalApexProminenceMm = static_cast<float>((MaxOutwardProjCm - BaselineCm) * 10.0);
			}

			// Edge-to-triangle adjacency for dihedral crease & edge stretch/compression
			const double TriCheckRadSq = FMath::Square(static_cast<double>(SafeFocusRad * 1.45f));
			TMap<uint64, TArray<FVector, TInlineAllocator<2>>> EdgeNormals;
			float MinCompress = 999.0f;
			float MaxStretch = 0.0f;

			auto MakeEdgeKey = [](uint32 A, uint32 B) -> uint64
			{
				return (A < B) ? ((static_cast<uint64>(A) << 32) | B) : ((static_cast<uint64>(B) << 32) | A);
			};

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
				const FVector Centroid = (P0 + P1 + P2) / 3.0;
				if (FVector::DistSquared(Centroid, WorldFocusPoint) > TriCheckRadSq) continue;

				const FVector RawCross = FVector::CrossProduct(P2 - P0, P1 - P0);
				const double CrossLen = RawCross.Size();
				const FVector AvgVN = (TargetGpu.WorldNormals[I0] + TargetGpu.WorldNormals[I1] + TargetGpu.WorldNormals[I2]).GetSafeNormal();
				if (CrossLen < 1.0e-7)
				{
					++Stamp.GpuFoldedOrDegenerateTriangleCount;
					continue;
				}
				const FVector GeoN = RawCross / CrossLen;
				if (!AvgVN.IsNearlyZero() && FVector::DotProduct(GeoN, AvgVN) < -0.20)
				{
					++Stamp.GpuFoldedOrDegenerateTriangleCount;
				}

				const double DotOut = FMath::Clamp(FMath::Abs(FVector::DotProduct(GeoN, LocalAvgNormal)), 0.0, 1.0);
				const float SlopeDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(DotOut)));
				Stamp.GpuMaxGeometricFaceSlopeDeg = FMath::Max(Stamp.GpuMaxGeometricFaceSlopeDeg, SlopeDeg);

				const uint64 Edges[3] = {
					MakeEdgeKey(static_cast<uint32>(I0), static_cast<uint32>(I1)),
					MakeEdgeKey(static_cast<uint32>(I1), static_cast<uint32>(I2)),
					MakeEdgeKey(static_cast<uint32>(I2), static_cast<uint32>(I0))
				};
				for (int32 e = 0; e < 3; ++e)
				{
					auto& List = EdgeNormals.FindOrAdd(Edges[e]);
					for (const FVector& PrevN : List)
					{
						const float Dihedral = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(PrevN, GeoN), -1.0, 1.0))));
						Stamp.GpuMaxDihedralCreaseDeg = FMath::Max(Stamp.GpuMaxDihedralCreaseDeg, Dihedral);
					}
					if (List.Num() < 2) List.Add(GeoN);
				}

				if (RefLocalPos.Num() == TargetGpu.WorldPositions.Num())
				{
					const int32 Pairs[3][2] = { { I0, I1 }, { I1, I2 }, { I2, I0 } };
					for (int32 e = 0; e < 3; ++e)
					{
						const int32 A = Pairs[e][0];
						const int32 B = Pairs[e][1];
						const double RefLen = FVector::Distance(RefLocalPos[A], RefLocalPos[B]) * SafeRefScale;
						if (RefLen > 0.05)
						{
							const float Ratio = static_cast<float>(FVector::Distance(TargetGpu.WorldPositions[A], TargetGpu.WorldPositions[B]) / RefLen);
							MinCompress = FMath::Min(MinCompress, Ratio);
							MaxStretch = FMath::Max(MaxStretch, Ratio);
							PerVertStrain[A] = FMath::Max(PerVertStrain[A], Ratio);
							PerVertStrain[B] = FMath::Max(PerVertStrain[B], Ratio);
						}
					}
				}
			}

			if (MaxStretch > 0.0f)
			{
				Stamp.GpuMaxEdgeStretchRatio = MaxStretch;
				Stamp.GpuMinEdgeCompressionRatio = (MinCompress < 998.0f) ? MinCompress : 1.0f;
			}

			// Optional underlying body poke-through check in 3D focus region
			if (OptionalUnderlyingBodyComponent)
			{
				if (const FActualGpuMeshReadbackData* BodyGpu = Session.GetOrReadGeometry(OptionalUnderlyingBodyComponent))
				{
					TArray<int32> BodyVertsInRange;
					const double BodySearchSq = FMath::Square(static_cast<double>(SafeFocusRad * 1.6f));
					for (int32 bv = 0; bv < BodyGpu->WorldPositions.Num(); ++bv)
					{
						if (BodyGpu->ValidSectionVertexMask.IsValidIndex(bv) && !BodyGpu->ValidSectionVertexMask[bv]) continue;
						if (FVector::DistSquared(BodyGpu->WorldPositions[bv], WorldFocusPoint) <= BodySearchSq)
						{
							BodyVertsInRange.Add(bv);
						}
					}
					if (BodyVertsInRange.Num() > 0)
					{
						float MinClearMm = 9999.0f;
						int32 PokeCount = 0;
						for (int32 gv = 0; gv < TargetGpu.WorldPositions.Num(); ++gv)
						{
							if (!TargetGpu.ValidSectionVertexMask[gv]) continue;
							const FVector& GP = TargetGpu.WorldPositions[gv];
							if (FVector::DistSquared(GP, WorldFocusPoint) > FocusRadSq) continue;

							double BestDistSq = 1.0e12;
							int32 BestB = INDEX_NONE;
							for (int32 bv : BodyVertsInRange)
							{
								const double D2 = FVector::DistSquared(GP, BodyGpu->WorldPositions[bv]);
								if (D2 < BestDistSq)
								{
									BestDistSq = D2;
									BestB = bv;
								}
							}
							if (BestB != INDEX_NONE)
							{
								const FVector& BP = BodyGpu->WorldPositions[BestB];
								const FVector& BN = BodyGpu->WorldNormals[BestB];
								const float SignedMm = static_cast<float>(FVector::DotProduct(GP - BP, BN) * 10.0);
								MinClearMm = FMath::Min(MinClearMm, SignedMm);
								if (SignedMm < -0.5f)
								{
									++PokeCount;
								}
							}
						}
						if (MinClearMm < 9998.0f)
						{
							Stamp.GpuMinGarmentToBodyClearanceMm = MinClearMm;
							Stamp.GpuPokeThroughVertexCount = PokeCount;
						}
					}
				}
			}
		}

		// Stage 2: G-Buffer AOV capture (hardware GPU RHI or software fallback)
		FAovFrame Aov;
		const bool bWantStrip = !OptionalDiagnosticStripPngPath.IsEmpty();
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
		}

		if (Stamp.bCapturedGbufferAovs && Aov.DepthPixels.Num() == Aov.Width * Aov.Height)
		{
			const int32 W = Aov.Width;
			const int32 H = Aov.Height;
			const int32 TotalPx = W * H;

			double MinD = 1.0e12;
			for (const FLinearColor& D : Aov.DepthPixels)
			{
				if (FMath::IsFinite(D.R) && D.R > 0.5f && D.R < 5.0e5f)
				{
					MinD = FMath::Min(MinD, static_cast<double>(D.R));
				}
			}
			const double MaxFgD = (MinD < 1.0e11) ? (MinD + 500.0) : 1000.0;

			TArray<bool> IsFg;
			IsFg.SetNumZeroed(TotalPx);
			int32 FgPixels = 0;
			int32 PinholeCount = 0;
			float MaxNormalStep = 0.0f;

			for (int32 i = 0; i < TotalPx; ++i)
			{
				const float D = Aov.DepthPixels[i].R;
				if (FMath::IsFinite(D) && D > 0.5f && D < MaxFgD)
				{
					IsFg[i] = true;
					++FgPixels;
				}
			}

			for (int32 y = 1; y < H - 1; ++y)
			{
				for (int32 x = 1; x < W - 1; ++x)
				{
					const int32 Idx = y * W + x;
					if (!IsFg[Idx])
					{
						if (IsFg[Idx - 1] && IsFg[Idx + 1] && IsFg[Idx - W] && IsFg[Idx + W])
						{
							++PinholeCount;
						}
					}
					else if (Aov.NormalPixels.Num() == TotalPx)
					{
						const FVector N0(Aov.NormalPixels[Idx].R, Aov.NormalPixels[Idx].G, Aov.NormalPixels[Idx].B);
						if (IsFg[Idx + 1])
						{
							const FVector N1(Aov.NormalPixels[Idx + 1].R, Aov.NormalPixels[Idx + 1].G, Aov.NormalPixels[Idx + 1].B);
							const float Ang = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(N0.GetSafeNormal(), N1.GetSafeNormal()), -1.0, 1.0))));
							MaxNormalStep = FMath::Max(MaxNormalStep, Ang);
						}
						if (IsFg[Idx + W])
						{
							const FVector N2(Aov.NormalPixels[Idx + W].R, Aov.NormalPixels[Idx + W].G, Aov.NormalPixels[Idx + W].B);
							const float Ang = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(N0.GetSafeNormal(), N2.GetSafeNormal()), -1.0, 1.0))));
							MaxNormalStep = FMath::Max(MaxNormalStep, Ang);
						}
					}
				}
			}

			Stamp.GbufferTargetForegroundPixelCount = FgPixels;
			Stamp.GbufferBackgroundPinholePixelCount = PinholeCount;
			Stamp.GbufferMaxAdjacentNormalStepDeg = MaxNormalStep;

			const FBaseColorStats BCStats = EvaluateBaseColorAndHdrOptics(Aov.BaseColorPixels, Aov.HdrColorPixels, IsFg, W, H, TargetComponent);
			Stamp.GbufferBaseColorMeanLuminance = BCStats.MeanLuminance;
			Stamp.GbufferBaseColorDarkCoalRatio = BCStats.DarkCoalRatio;
			Stamp.GbufferBaseColorBlownWhiteRatio = BCStats.BlownWhiteRatio;
			Stamp.GbufferHdrClippedPixelRatio = BCStats.HdrClippedRatio;
			Stamp.GbufferFallbackCheckerboardScore = BCStats.CheckerboardScore;
			Stamp.bGbufferFallbackMaterialDetected = BCStats.bFallbackDetected;

			if (bWantStrip)
			{
				const FString Footer = FString::Printf(
					TEXT("%s | VRAM=%s LOD=%d Fold=%d Dihed=%.1fdeg Strain=[%.2f..%.2f] Poke=%d Fallback=%s"),
					*TargetComponent->GetName(),
					Stamp.bReadActualGpuSkinCacheVram ? TEXT("YES") : TEXT("CPU"),
					Stamp.ActiveRenderedLOD,
					Stamp.GpuFoldedOrDegenerateTriangleCount,
					Stamp.GpuMaxDihedralCreaseDeg,
					Stamp.GpuMinEdgeCompressionRatio,
					Stamp.GpuMaxEdgeStretchRatio,
					Stamp.GpuPokeThroughVertexCount,
					Stamp.bGbufferFallbackMaterialDetected ? TEXT("YES") : TEXT("NO"));

				if (ComposeDiagnosticStripPng(
					OptionalDiagnosticStripPngPath,
					Aov,
					TargetGpuPtr,
					PerVertStrain.Num() > 0 ? &PerVertStrain : nullptr,
					PerVertExcursionMm.Num() > 0 ? &PerVertExcursionMm : nullptr,
					nullptr,
					nullptr,
					Stamp.bGbufferFallbackMaterialDetected,
					Footer))
				{
					Stamp.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(OptionalDiagnosticStripPngPath);
				}
			}
		}

		Stamp.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — Mesh] %s | VRAM=%s LOD=%d Verts=%d Tris=%d | Folded=%d MaxDihed=%.1fdeg MaxSlope=%.1fdeg Strain=[%.2fx..%.2fx] Prominence=%.1fmm Poke=%d Clear=%.1fmm | GBufferFg=%d Pinholes=%d NormStep=%.1fdeg BaseLum=%.3f Fallback=%s"),
			*TargetComponent->GetName(),
			Stamp.bReadActualGpuSkinCacheVram ? TEXT("YES") : TEXT("NO"),
			Stamp.ActiveRenderedLOD,
			Stamp.RenderedVertexCount,
			Stamp.RenderedTriangleCount,
			Stamp.GpuFoldedOrDegenerateTriangleCount,
			Stamp.GpuMaxDihedralCreaseDeg,
			Stamp.GpuMaxGeometricFaceSlopeDeg,
			Stamp.GpuMinEdgeCompressionRatio,
			Stamp.GpuMaxEdgeStretchRatio,
			Stamp.GpuLocalApexProminenceMm,
			Stamp.GpuPokeThroughVertexCount,
			Stamp.GpuMinGarmentToBodyClearanceMm,
			Stamp.GbufferTargetForegroundPixelCount,
			Stamp.GbufferBackgroundPinholePixelCount,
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
		int32 Resolution)
	{
		FMeshValidationStamp Stamp;
		if (!TargetComponent)
		{
			Stamp.SummaryLog = TEXT("[AgentDataOptics — Mesh] Failed: TargetComponent is null.");
			return Stamp;
		}
		FGCObjectScopeGuard TargetGuard(TargetComponent);
		FCaptureSession Session(TargetComponent->GetWorld(), Resolution);
		TArray<UPrimitiveComponent*> Comps = { TargetComponent };
		if (OptionalUnderlyingBodyComponent) Comps.Add(OptionalUnderlyingBodyComponent);
		Session.PrepareFrameForComponents(Comps);
		return EvaluateMeshWithSession(
			Session,
			TargetComponent,
			WorldFocusPoint,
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
		int32 Resolution)
	{
		FFourAngleMeshReport Report;
		if (!TargetComponent)
		{
			Report.SummaryLog = TEXT("[AgentDataOptics — FourAngleMesh] Failed: TargetComponent is null.");
			return Report;
		}

		FGCObjectScopeGuard TargetGuard(TargetComponent);
		Report.ComponentName = TargetComponent->GetName();

		const int32 SafeRes = FMath::Clamp(Resolution, 128, 1024);
		const float SafeRadiusCm = FMath::Clamp(FocusRadiusCm, 2.0f, 35.0f);
		const float SafeFov = FMath::Clamp(CameraFovDeg, 12.0f, 65.0f);
		const float CamDist = FMath::Max(SafeRadiusCm * 3.8f, 38.0f);

		FVector FrontDir = ForwardHint.GetSafeNormal();
		FVector SideDir = FVector::ZeroVector;
		if (FrontDir.IsNearlyZero())
		{
			if (USkeletalMeshComponent* SkelC = Cast<USkeletalMeshComponent>(TargetComponent))
			{
				const int32 LIdx = SkelC->GetBoneIndex(TEXT("clavicle_l"));
				const int32 RIdx = SkelC->GetBoneIndex(TEXT("clavicle_r"));
				if (LIdx != INDEX_NONE && RIdx != INDEX_NONE)
				{
					FVector Lat = SkelC->GetBoneLocation(TEXT("clavicle_l"), EBoneSpaces::WorldSpace)
						- SkelC->GetBoneLocation(TEXT("clavicle_r"), EBoneSpaces::WorldSpace);
					Lat.Z = 0.0;
					if (Lat.Normalize())
					{
						SideDir = Lat;
						FrontDir = FVector::CrossProduct(FVector::UpVector, SideDir).GetSafeNormal();
					}
				}
			}
		}
		if (FrontDir.IsNearlyZero())
		{
			const FQuat Rot = TargetComponent->GetComponentQuat();
			FrontDir = Rot.RotateVector(FVector::RightVector).GetSafeNormal();
			SideDir = Rot.RotateVector(FVector::ForwardVector).GetSafeNormal();
		}
		if (SideDir.IsNearlyZero())
		{
			SideDir = FVector::CrossProduct(FrontDir, FVector::UpVector).GetSafeNormal();
			if (SideDir.IsNearlyZero())
			{
				SideDir = FVector::ForwardVector;
			}
		}
		const FVector UpDir = FVector::UpVector;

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
		TArray<UPrimitiveComponent*> Comps = { TargetComponent };
		if (OptionalUnderlyingBodyComponent) Comps.Add(OptionalUnderlyingBodyComponent);
		Session.PrepareFrameForComponents(Comps);

		double WorstScore = -1.0;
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
			Report.WorstFoldedTriangleCount = FMath::Max(Report.WorstFoldedTriangleCount, Stamp.GpuFoldedOrDegenerateTriangleCount);
			Report.WorstDihedralCreaseDeg = FMath::Max(Report.WorstDihedralCreaseDeg, Stamp.GpuMaxDihedralCreaseDeg);
			Report.WorstEdgeStretchRatio = FMath::Max(Report.WorstEdgeStretchRatio, Stamp.GpuMaxEdgeStretchRatio);
			Report.MinEdgeCompressionRatio = FMath::Min(Report.MinEdgeCompressionRatio, Stamp.GpuMinEdgeCompressionRatio);
			if (OptionalUnderlyingBodyComponent)
			{
				Report.MinGarmentToBodyClearanceMm = FMath::Min(Report.MinGarmentToBodyClearanceMm, Stamp.GpuMinGarmentToBodyClearanceMm);
				Report.TotalPokeThroughVertexCount = FMath::Max(Report.TotalPokeThroughVertexCount, Stamp.GpuPokeThroughVertexCount);
			}
			Report.TotalBackgroundPinholePixels += Stamp.GbufferBackgroundPinholePixelCount;
			Report.bFallbackMaterialDetected = Report.bFallbackMaterialDetected || Stamp.bGbufferFallbackMaterialDetected;

			const double ViewScore =
				static_cast<double>(Stamp.GpuFoldedOrDegenerateTriangleCount) * 50.0 +
				static_cast<double>(Stamp.GpuPokeThroughVertexCount) * 20.0 +
				static_cast<double>(Stamp.GbufferBackgroundPinholePixelCount) * 10.0 +
				static_cast<double>(Stamp.GbufferMaxAdjacentNormalStepDeg) +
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

		if (Report.bFallbackMaterialDetected) Report.FailureCode = TEXT("WORLD_GRID_FALLBACK_MATERIAL");
		else if (Report.TotalPokeThroughVertexCount > 0) Report.FailureCode = TEXT("MESH_GARMENT_POKE_THROUGH");
		else if (Report.WorstFoldedTriangleCount > 0) Report.FailureCode = TEXT("MESH_FOLDED_OR_DEGENERATE_TRIANGLES");
		else if (Report.TotalBackgroundPinholePixels > 8) Report.FailureCode = TEXT("MESH_SURFACE_PINHOLES");

		Report.bPassed = (Report.EvaluatedViewCount == 4 && Report.FailureCode.IsEmpty());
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
		TFunctionRef<USkeletalMeshComponent*(USkeletalMeshComponent*, UAnimSequenceBase*)> OptionalRetargetDriverResolver)
	{
		FAnimationValidationReport Report;
		if (!TargetComponent || !AnimationAsset)
		{
			Report.SummaryLog = TEXT("[AgentDataOptics — Animation] Failed: TargetComponent or AnimationAsset is null.");
			return Report;
		}

		FGCObjectScopeGuard TargetGuard(TargetComponent);
		FGCObjectScopeGuard AnimGuard(AnimationAsset);
		Report.ComponentName = TargetComponent->GetName();
		Report.AnimationAssetName = AnimationAsset->GetName();

		const float FullLengthSec = FMath::Max(AnimationAsset->GetPlayLength(), 0.01f);
		const float SafeStartSec = FMath::Clamp(StartTimeSec, 0.0f, FullLengthSec);
		const float SafeEndSec = (EndTimeSec > SafeStartSec) ? FMath::Min(EndTimeSec, FullLengthSec) : FullLengthSec;
		const int32 SafeSamples = FMath::Clamp(NumTimeSamples, 2, 64);
		const float SafeRadiusCm = FMath::Clamp(FocusRadiusCm, 2.0f, 35.0f);

		USkeletalMeshComponent* AnimDriver = OptionalRetargetDriverResolver(TargetComponent, AnimationAsset);
		if (!AnimDriver) AnimDriver = TargetComponent;

		const EAnimationMode::Type PrevAnimMode = AnimDriver->GetAnimationMode();
		AnimDriver->SetAnimationMode(EAnimationMode::AnimationSingleNode);
		AnimDriver->SetAnimation(AnimationAsset);
		AnimDriver->Stop();

		FCaptureSession Session(TargetComponent->GetWorld(), 256);
		TArray<UPrimitiveComponent*> FrameComps = { TargetComponent };
		if (OptionalUnderlyingBodyComponent) FrameComps.Add(OptionalUnderlyingBodyComponent);

		TArray<FVector> PrevPositions;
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

			AnimDriver->SetPosition(T, /*bFireNotifies=*/false);
			AnimDriver->TickAnimation(0.0f, false);
			AnimDriver->RefreshBoneTransforms();
			AnimDriver->RefreshFollowerComponents();
			if (TargetComponent != AnimDriver)
			{
				TargetComponent->TickAnimation(0.0f, false);
				TargetComponent->RefreshBoneTransforms();
				TargetComponent->RefreshFollowerComponents();
			}
			Session.PrepareFrameForComponents(FrameComps);

			FVector FocusPt = TargetComponent->Bounds.Origin;
			if (!FocusSocketOrBoneName.IsNone() && TargetComponent->DoesSocketExist(FocusSocketOrBoneName))
			{
				FocusPt = TargetComponent->GetSocketLocation(FocusSocketOrBoneName);
			}
			else if (!FocusSocketOrBoneName.IsNone() && TargetComponent->GetBoneIndex(FocusSocketOrBoneName) != INDEX_NONE)
			{
				FocusPt = TargetComponent->GetBoneLocation(FocusSocketOrBoneName, EBoneSpaces::WorldSpace);
			}
			const FVector OutAxis = TargetComponent->GetComponentQuat().RotateVector(FVector::RightVector).GetSafeNormal();

			FAnimationFrameStamp FS;
			FS.TimeSec = T;
			FS.FocusWorldLocation = FocusPt;
			FS.MeshStamp = EvaluateMeshWithSession(
				Session,
				TargetComponent,
				FocusPt,
				OutAxis,
				SafeRadiusCm,
				FString(),
				FVector::ZeroVector,
				FRotator::ZeroRotator,
				28.0f,
				OptionalUnderlyingBodyComponent,
				PrevPositions.Num() > 0 ? &PrevPositions : nullptr);

			if (const FActualGpuMeshReadbackData* CurGeom = Session.GetOrReadGeometry(TargetComponent))
			{
				if (PrevPositions.Num() == CurGeom->WorldPositions.Num())
				{
					float MaxJumpMm = 0.0f;
					for (int32 v = 0; v < CurGeom->WorldPositions.Num(); ++v)
					{
						if (!CurGeom->ValidSectionVertexMask[v]) continue;
						if (FVector::DistSquared(CurGeom->WorldPositions[v], FocusPt) > FMath::Square(SafeRadiusCm)) continue;
						MaxJumpMm = FMath::Max(MaxJumpMm, static_cast<float>(FVector::Distance(CurGeom->WorldPositions[v], PrevPositions[v]) * 10.0));
					}
					FS.LocalMaxVertexJumpMm = MaxJumpMm;
				}
				PrevPositions = CurGeom->WorldPositions;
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
		}

		Report.SampledFrameCount = Report.FrameStamps.Num();

		if (bRenderWorstKeyframeScreenshots && !FullOutDir.IsEmpty() && Report.FrameStamps.Num() > 0)
		{
			TSet<int32> KeyIndices;
			if (WorstFoldFrameIdx != INDEX_NONE) KeyIndices.Add(WorstFoldFrameIdx);
			if (WorstStrainFrameIdx != INDEX_NONE) KeyIndices.Add(WorstStrainFrameIdx);
			if (WorstJumpFrameIdx != INDEX_NONE) KeyIndices.Add(WorstJumpFrameIdx);
			if (KeyIndices.Num() == 0) KeyIndices.Add(Report.FrameStamps.Num() / 2);

			for (int32 KIdx : KeyIndices)
			{
				const FAnimationFrameStamp& KFS = Report.FrameStamps[KIdx];
				AnimDriver->SetPosition(KFS.TimeSec, false);
				AnimDriver->TickAnimation(0.0f, false);
				AnimDriver->RefreshBoneTransforms();
				AnimDriver->RefreshFollowerComponents();
				if (TargetComponent != AnimDriver)
				{
					TargetComponent->TickAnimation(0.0f, false);
					TargetComponent->RefreshBoneTransforms();
					TargetComponent->RefreshFollowerComponents();
				}
				Session.PrepareFrameForComponents(FrameComps);

				const FVector OutAxis = TargetComponent->GetComponentQuat().RotateVector(FVector::RightVector).GetSafeNormal();
				const FString StripPath = FPaths::Combine(FullOutDir, FString::Printf(TEXT("anim_strip_%s_f%02d_t%.2fs.png"), *AnimationAsset->GetName(), KIdx, KFS.TimeSec));
				const FMeshValidationStamp StripStamp = EvaluateMeshWithSession(
					Session, TargetComponent, KFS.FocusWorldLocation, OutAxis, SafeRadiusCm, StripPath,
					FVector::ZeroVector, FRotator::ZeroRotator, 28.0f, OptionalUnderlyingBodyComponent);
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
				FObj->SetNumberField(TEXT("vertex_jump_mm"), SafeJsonNum(FS.LocalMaxVertexJumpMm));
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

		AnimDriver->SetAnimationMode(PrevAnimMode);

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — Animation] %s on %s (%d frames, %.2f..%.2fs / %.2fs, Focus=%s r=%.1fcm) | FoldedFrames=%d (Peak=%d @ %.2fs), PeakDihedral=%.1fdeg, Strain=[%.2fx..%.2fx], PeakJump=%.2fmm, PokeFrames=%d, Strips=%d"),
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
