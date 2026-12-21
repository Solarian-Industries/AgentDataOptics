// Copyright Solarian Industries LLC. MIT License.

#include "ADO/ADO_LocomotionVat.h"

#if ADO_WITH_LOCOMOTION_VAT

#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Animation/AnimSequenceBase.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Engine/World.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"

namespace ADO_NS
{
	FLocomotionVatReport RunLocomotionVatDataOptics(
		UPrimitiveComponent* TargetComponent,
		UAnimSequenceBase* OptionalAnimationAsset,
		int32 NumPhases,
		float DurationSec,
		float MinExpectedMotionCm,
		float MaxAllowedJumpMm,
		float MaxAllowedFootSlideCmPerSec,
		const FString& OptionalDiagnosticStripPngPath)
	{
		FLocomotionVatReport Report;
		if (!TargetComponent || !TargetComponent->GetWorld())
		{
			Report.SummaryLog = TEXT("[AgentDataOptics — LocomotionVat] Failed: TargetComponent or World is null.");
			return Report;
		}

		Report.ComponentName = TargetComponent->GetName();
		const int32 SafePhases = FMath::Clamp(NumPhases, 2, 64);
		float SafeDuration = FMath::Max(DurationSec, 0.05f);

		USkinnedMeshComponent* SkinnedComp = Cast<USkinnedMeshComponent>(TargetComponent);
		USkeletalMeshComponent* SkelComp = Cast<USkeletalMeshComponent>(TargetComponent);
		const EAnimationMode::Type SavedAnimMode = SkelComp ? SkelComp->GetAnimationMode() : EAnimationMode::AnimationBlueprint;
		const FSingleAnimationPlayData SavedAnimData = SkelComp ? SkelComp->AnimationData : FSingleAnimationPlayData();
		const bool bSavedUpdateInEditor = SkelComp ? SkelComp->GetUpdateAnimationInEditor() : false;
		const bool bModifiedSkelAnim = (SkelComp && OptionalAnimationAsset);

		ON_SCOPE_EXIT
		{
			if (bModifiedSkelAnim && SkelComp)
			{
				SkelComp->SetAnimationMode(SavedAnimMode);
				SkelComp->AnimationData = SavedAnimData;
				SkelComp->SetUpdateAnimationInEditor(bSavedUpdateInEditor);
				if (SavedAnimMode == EAnimationMode::AnimationSingleNode && SavedAnimData.AnimToPlay)
				{
					SkelComp->SetPosition(SavedAnimData.SavedPosition, false);
				}
				SkelComp->TickAnimation(0.0f, false);
				SkelComp->RefreshBoneTransforms();
				SkelComp->RefreshFollowerComponents();
				SkelComp->MarkRenderDynamicDataDirty();
			}
		};

		if (bModifiedSkelAnim)
		{
			SafeDuration = FMath::Max(OptionalAnimationAsset->GetPlayLength(), 0.05f);
			SkelComp->SetUpdateAnimationInEditor(true);
			SkelComp->SetAnimationMode(EAnimationMode::AnimationSingleNode);
			SkelComp->PlayAnimation(OptionalAnimationAsset, false);
		}

		const float StepSec = SafeDuration / static_cast<float>(SafePhases - 1);

		FCaptureSession Session(TargetComponent->GetWorld(), 128);
		const TArray<UPrimitiveComponent*> TargetList = { TargetComponent };
		const bool bUseGpuDepthVat = (Session.HasHardwareRhi() && SkinnedComp == nullptr);
		TArray<FLinearColor> FirstVatDepth;
		TArray<FLinearColor> PrevVatDepth;
		float VatMaxDepthFg = 5000.0f;

		TArray<FVector> FirstPositions;
		TArray<FVector> PrevPositions;
		float PrevValidTimeSec = -1.0f;
		const FVector CompLateralAxis = TargetComponent->GetRightVector().GetSafeNormal();
		struct FRestEdge { int32 A; int32 B; float RestLenCm; };
		TArray<FRestEdge> SampledRestEdges;
		bool bDetectedEdgeTearExplosion = false;

		// Resolve left/right foot bones if evaluating a skeletal character (avoids false skate from L<->R weight transfer)
		FName LeftFootBone = NAME_None;
		FName RightFootBone = NAME_None;
		if (SkelComp)
		{
			static const FName LeftCandidates[] = { FName("foot_l"), FName("LeftFoot"), FName("ball_l"), FName("calf_l") };
			static const FName RightCandidates[] = { FName("foot_r"), FName("RightFoot"), FName("ball_r"), FName("calf_r") };
			for (const FName& N : LeftCandidates)
			{
				if (SkelComp->GetBoneIndex(N) != INDEX_NONE) { LeftFootBone = N; break; }
			}
			for (const FName& N : RightCandidates)
			{
				if (SkelComp->GetBoneIndex(N) != INDEX_NONE) { RightFootBone = N; break; }
			}
			Report.bUsedSkeletalFootBones = (LeftFootBone != NAME_None || RightFootBone != NAME_None);
		}

		struct FFootPairPhase
		{
			FVector LeftPos = FVector::ZeroVector;
			bool bHasLeft = false;
			FVector RightPos = FVector::ZeroVector;
			bool bHasRight = false;
		};
		TArray<FFootPairPhase> FootPhases;
		FootPhases.Reserve(SafePhases);
		double GlobalFloorRefZ = 1e12;

		for (int32 p = 0; p < SafePhases; ++p)
		{
			const float T = static_cast<float>(p) * StepSec;
			if (SkelComp && OptionalAnimationAsset)
			{
				SkelComp->SetPosition(T, false);
				SkelComp->TickAnimation(0.0f, false);
				SkelComp->RefreshBoneTransforms();
				SkelComp->RefreshFollowerComponents();
				SkelComp->UpdateComponentToWorld();
				SkelComp->MarkRenderDynamicDataDirty();
			}
			else if (p > 0)
			{
				TargetComponent->TickComponent(StepSec, LEVELTICK_All, nullptr);
				if (UWorld* W = TargetComponent->GetWorld())
				{
					// Advance world shader time for GPU WPO / AnimToTexture VAT materials
					W->TimeSeconds += StepSec;
					W->RealTimeSeconds += StepSec;
					W->SendAllEndOfFrameUpdates();
				}
			}

			FActualGpuMeshReadbackData Geom;
			if (Session.HasHardwareRhi() && SkinnedComp)
			{
				Session.PrepareFrameForComponents(TargetList);
				const FBox B = TargetComponent->Bounds.GetBox();
				const FVector C = B.IsValid ? B.GetCenter() : TargetComponent->GetComponentLocation();
				const FVector WarmCam = C + FVector(0.0, 120.0, 0.0);
				FAovFrame WarmAov;
				Session.CaptureAovFrame(TargetList, WarmCam, (C - WarmCam).Rotation(), true, 160.0f, false, false, WarmAov);
				Session.InvalidateComponentCache(TargetComponent);
				if (const FActualGpuMeshReadbackData* GpuG = Session.GetOrReadGeometry(TargetComponent))
				{
					Geom = *GpuG;
				}
			}
			else if (bUseGpuDepthVat)
			{
				Session.PrepareFrameForComponents(TargetList);
				const FBox B = TargetComponent->Bounds.GetBox();
				const FVector C = B.IsValid ? B.GetCenter() : TargetComponent->GetComponentLocation();
				const float Span = B.IsValid ? FMath::Max(static_cast<float>(B.GetSize().GetMax()), 40.0f) : 160.0f;
				const FVector VatCam = C + FVector(0.0, Span * 2.2, 0.0);
				VatMaxDepthFg = Span * 6.0f;
				FAovFrame VatAov;
				if (Session.CaptureAovFrame(TargetList, VatCam, (C - VatCam).Rotation(), true, Span * 1.4f, false, false, VatAov) &&
					VatAov.DepthPixels.Num() == VatAov.Width * VatAov.Height)
				{
					Report.bUsedHardwareRhi = true;
					const float ActualStepSec = (PrevValidTimeSec >= 0.0f) ? FMath::Max(T - PrevValidTimeSec, 1.0f / 60.0f) : FMath::Max(StepSec, 1.0f / 60.0f);
					const float LocalFrameNorm = FMath::Min(1.0f, (1.0f / 30.0f) / ActualStepSec);
					double DepthDispSumCm = 0.0;
					int32 DepthDispCount = 0;
					double MaxDepthJumpMm = 0.0;
					if (FirstVatDepth.Num() == VatAov.DepthPixels.Num())
					{
						for (int32 i = 0; i < VatAov.DepthPixels.Num(); ++i)
						{
							const float D = VatAov.DepthPixels[i].R;
							const float D0 = FirstVatDepth[i].R;
							if (FMath::IsFinite(D) && D > 0.5f && D < VatMaxDepthFg && FMath::IsFinite(D0) && D0 > 0.5f && D0 < VatMaxDepthFg)
							{
								DepthDispSumCm += FMath::Abs(D - D0);
								++DepthDispCount;
							}
							if (PrevVatDepth.IsValidIndex(i))
							{
								const float DP = PrevVatDepth[i].R;
								if (FMath::IsFinite(D) && D > 0.5f && D < VatMaxDepthFg && FMath::IsFinite(DP) && DP > 0.5f && DP < VatMaxDepthFg)
								{
									MaxDepthJumpMm = FMath::Max(MaxDepthJumpMm, static_cast<double>(FMath::Abs(D - DP)) * 10.0);
								}
							}
						}
					}
					else
					{
						FirstVatDepth = VatAov.DepthPixels;
					}
					PrevVatDepth = MoveTemp(VatAov.DepthPixels);

					FLocomotionPhaseSample Sample;
					Sample.TimeSec = T;
					Sample.MeanVertexDisplacementCm = (DepthDispCount > 0) ? static_cast<float>(DepthDispSumCm / static_cast<double>(DepthDispCount)) : 0.0f;
					Sample.MaxVertexJumpMm = static_cast<float>(MaxDepthJumpMm) * LocalFrameNorm;
					Sample.MinFootZCm = B.IsValid ? static_cast<float>(B.Min.Z) : 0.0f;
					Sample.FootHorizontalSlideCmPerSec = 0.0f;
					Report.PeakMeanDisplacementCm = FMath::Max(Report.PeakMeanDisplacementCm, Sample.MeanVertexDisplacementCm);
					Report.PeakVertexJumpMm = FMath::Max(Report.PeakVertexJumpMm, Sample.MaxVertexJumpMm);
					Report.PhaseSamples.Add(Sample);
					FootPhases.Add(FFootPairPhase());
					PrevValidTimeSec = T;
					continue;
				}
			}
			if (Geom.WorldPositions.Num() == 0)
			{
				if (!ExtractActualWorldGeometryForPrimitive(TargetComponent, Geom) || Geom.WorldPositions.Num() == 0)
				{
					continue;
				}
			}
			Report.bUsedHardwareRhi = Report.bUsedHardwareRhi || Geom.bReadFromGpuVram;

			if (FirstPositions.Num() == 0)
			{
				FirstPositions = Geom.WorldPositions;
				// Sample up to 6000 rest triangle edges to detect genuine skinning/VAT tear explosions (frame-step invariant!)
				const int32 NumTris = Geom.Indices.Num() / 3;
				const int32 TriStride = FMath::Max(1, NumTris / 2000);
				SampledRestEdges.Reserve(FMath::Min(NumTris * 3, 6000));
				for (int32 t = 0; t < NumTris; t += TriStride)
				{
					const int32 I0 = static_cast<int32>(Geom.Indices[t * 3 + 0]);
					const int32 I1 = static_cast<int32>(Geom.Indices[t * 3 + 1]);
					const int32 I2 = static_cast<int32>(Geom.Indices[t * 3 + 2]);
					if (!FirstPositions.IsValidIndex(I0) || !FirstPositions.IsValidIndex(I1) || !FirstPositions.IsValidIndex(I2)) continue;
					if ((Geom.ValidSectionVertexMask.IsValidIndex(I0) && !Geom.ValidSectionVertexMask[I0]) ||
						(Geom.ValidSectionVertexMask.IsValidIndex(I1) && !Geom.ValidSectionVertexMask[I1]) ||
						(Geom.ValidSectionVertexMask.IsValidIndex(I2) && !Geom.ValidSectionVertexMask[I2])) continue;
					const float L01 = static_cast<float>(FVector::Dist(FirstPositions[I0], FirstPositions[I1]));
					const float L12 = static_cast<float>(FVector::Dist(FirstPositions[I1], FirstPositions[I2]));
					const float L20 = static_cast<float>(FVector::Dist(FirstPositions[I2], FirstPositions[I0]));
					if (L01 > 0.2f) SampledRestEdges.Add({ I0, I1, L01 });
					if (L12 > 0.2f) SampledRestEdges.Add({ I1, I2, L12 });
					if (L20 > 0.2f) SampledRestEdges.Add({ I2, I0, L20 });
				}
			}
			else if (SampledRestEdges.Num() > 0)
			{
				for (const FRestEdge& E : SampledRestEdges)
				{
					if (Geom.WorldPositions.IsValidIndex(E.A) && Geom.WorldPositions.IsValidIndex(E.B))
					{
						if ((Geom.ValidSectionVertexMask.IsValidIndex(E.A) && !Geom.ValidSectionVertexMask[E.A]) ||
							(Geom.ValidSectionVertexMask.IsValidIndex(E.B) && !Geom.ValidSectionVertexMask[E.B])) continue;
						const float CurLen = static_cast<float>(FVector::Dist(Geom.WorldPositions[E.A], Geom.WorldPositions[E.B]));
						if (CurLen > E.RestLenCm * 4.5f && (CurLen - E.RestLenCm) > 8.0f)
						{
							bDetectedEdgeTearExplosion = true;
							break;
						}
					}
				}
			}

			// Compute mean displacement vs phase 0, max frame-to-frame jump, and mesh lateral center (valid vertices only!)
			double DispSumCm = 0.0;
			int32 DispCount = 0;
			double MaxJumpMm = 0.0;
			double MinZ = 1e12;
			double SumLat = 0.0;
			int32 ValidVertCount = 0;
			for (int32 i = 0; i < Geom.WorldPositions.Num(); ++i)
			{
				if (Geom.ValidSectionVertexMask.IsValidIndex(i) && !Geom.ValidSectionVertexMask[i]) continue;
				const FVector& Cur = Geom.WorldPositions[i];
				MinZ = FMath::Min(MinZ, Cur.Z);
				SumLat += FVector::DotProduct(Cur, CompLateralAxis);
				++ValidVertCount;
				if (FirstPositions.IsValidIndex(i))
				{
					DispSumCm += FVector::Dist(Cur, FirstPositions[i]);
					++DispCount;
				}
				if (PrevPositions.IsValidIndex(i))
				{
					MaxJumpMm = FMath::Max(MaxJumpMm, FVector::Dist(Cur, PrevPositions[i]) * 10.0);
				}
			}

			FFootPairPhase FP;
			if (Report.bUsedSkeletalFootBones && SkelComp)
			{
				if (LeftFootBone != NAME_None)
				{
					FP.LeftPos = SkelComp->GetBoneLocation(LeftFootBone);
					FP.bHasLeft = true;
					GlobalFloorRefZ = FMath::Min(GlobalFloorRefZ, FP.LeftPos.Z);
				}
				if (RightFootBone != NAME_None)
				{
					FP.RightPos = SkelComp->GetBoneLocation(RightFootBone);
					FP.bHasRight = true;
					GlobalFloorRefZ = FMath::Min(GlobalFloorRefZ, FP.RightPos.Z);
				}
			}
			else if (ValidVertCount > 0)
			{
				// Split lowest-4cm footprint vertices along component lateral axis (not World X!)
				const double MidLat = SumLat / static_cast<double>(ValidVertCount);
				FVector LeftSum = FVector::ZeroVector, RightSum = FVector::ZeroVector;
				int32 LeftN = 0, RightN = 0;
				for (int32 i = 0; i < Geom.WorldPositions.Num(); ++i)
				{
					if (Geom.ValidSectionVertexMask.IsValidIndex(i) && !Geom.ValidSectionVertexMask[i]) continue;
					const FVector& Cur = Geom.WorldPositions[i];
					if (Cur.Z <= MinZ + 4.0)
					{
						if (FVector::DotProduct(Cur, CompLateralAxis) < MidLat) { LeftSum += Cur; ++LeftN; }
						else { RightSum += Cur; ++RightN; }
					}
				}
				if (LeftN > 0)
				{
					FP.LeftPos = LeftSum / static_cast<double>(LeftN);
					FP.bHasLeft = true;
					GlobalFloorRefZ = FMath::Min(GlobalFloorRefZ, FP.LeftPos.Z);
				}
				if (RightN > 0)
				{
					FP.RightPos = RightSum / static_cast<double>(RightN);
					FP.bHasRight = true;
					GlobalFloorRefZ = FMath::Min(GlobalFloorRefZ, FP.RightPos.Z);
				}
			}
			FootPhases.Add(FP);

			const float ActualDt = (PrevValidTimeSec >= 0.0f) ? FMath::Max(T - PrevValidTimeSec, 1.0f / 60.0f) : FMath::Max(StepSec, 1.0f / 60.0f);
			const float LocalFrameNorm = FMath::Min(1.0f, (1.0f / 30.0f) / ActualDt);

			FLocomotionPhaseSample Sample;
			Sample.TimeSec = T;
			Sample.MeanVertexDisplacementCm = (DispCount > 0) ? static_cast<float>(DispSumCm / static_cast<double>(DispCount)) : 0.0f;
			Sample.MaxVertexJumpMm = static_cast<float>(MaxJumpMm) * LocalFrameNorm;
			Sample.MinFootZCm = (ValidVertCount > 0) ? static_cast<float>(MinZ) : 0.0f;
			Sample.FootHorizontalSlideCmPerSec = 0.0f;

			Report.PeakMeanDisplacementCm = FMath::Max(Report.PeakMeanDisplacementCm, Sample.MeanVertexDisplacementCm);
			Report.PeakVertexJumpMm = FMath::Max(Report.PeakVertexJumpMm, Sample.MaxVertexJumpMm);
			Report.PhaseSamples.Add(Sample);

			PrevPositions = MoveTemp(Geom.WorldPositions);
			PrevValidTimeSec = T;
		}

		// Measure per-foot planted horizontal skate speed using actual elapsed phase Dt
		const double PlantBandZ = GlobalFloorRefZ + 3.0;
		for (int32 p = 1; p < FootPhases.Num() && p < Report.PhaseSamples.Num(); ++p)
		{
			const float PhaseDt = Report.PhaseSamples[p].TimeSec - Report.PhaseSamples[p - 1].TimeSec;
			if (PhaseDt <= 1e-4f) continue;
			const FFootPairPhase& PrevFP = FootPhases[p - 1];
			const FFootPairPhase& CurFP = FootPhases[p];
			float PhaseSlide = 0.0f;
			if (PrevFP.bHasLeft && CurFP.bHasLeft && PrevFP.LeftPos.Z <= PlantBandZ && CurFP.LeftPos.Z <= PlantBandZ)
			{
				const double Dist = FVector2D::Distance(FVector2D(CurFP.LeftPos.X, CurFP.LeftPos.Y), FVector2D(PrevFP.LeftPos.X, PrevFP.LeftPos.Y));
				PhaseSlide = FMath::Max(PhaseSlide, static_cast<float>(Dist / static_cast<double>(PhaseDt)));
			}
			if (PrevFP.bHasRight && CurFP.bHasRight && PrevFP.RightPos.Z <= PlantBandZ && CurFP.RightPos.Z <= PlantBandZ)
			{
				const double Dist = FVector2D::Distance(FVector2D(CurFP.RightPos.X, CurFP.RightPos.Y), FVector2D(PrevFP.RightPos.X, PrevFP.RightPos.Y));
				PhaseSlide = FMath::Max(PhaseSlide, static_cast<float>(Dist / static_cast<double>(PhaseDt)));
			}
			Report.PhaseSamples[p].FootHorizontalSlideCmPerSec = PhaseSlide;
			Report.PeakFootSlideCmPerSec = FMath::Max(Report.PeakFootSlideCmPerSec, PhaseSlide);
		}

		// SkelComp animation state is restored cleanly via ON_SCOPE_EXIT above.

		Report.EvaluatedPhaseCount = Report.PhaseSamples.Num();
		Report.bDetectedFrozenMotion = (Report.EvaluatedPhaseCount < 2 || Report.PeakMeanDisplacementCm < MinExpectedMotionCm);
		Report.bDetectedSkinningSpike = (Report.PeakVertexJumpMm > MaxAllowedJumpMm) || bDetectedEdgeTearExplosion;
		Report.bDetectedFootSkate = (Report.PeakFootSlideCmPerSec > MaxAllowedFootSlideCmPerSec);
		Report.bPassed = (!Report.bDetectedFrozenMotion && !Report.bDetectedSkinningSpike && !Report.bDetectedFootSkate);

		if (Report.bDetectedSkinningSpike) Report.FailureCode = TEXT("SKINNING_OR_VAT_SPIKE_EXPLOSION");
		else if (Report.bDetectedFrozenMotion) Report.FailureCode = TEXT("FROZEN_LOCOMOTION_OR_VAT");
		else if (Report.bDetectedFootSkate) Report.FailureCode = TEXT("FOOT_SKATE_SLIP");

		if (!OptionalDiagnosticStripPngPath.IsEmpty() && Report.PhaseSamples.Num() > 0)
		{
			const int32 W = 768;
			const int32 H = 220;
			TArray<FColor> Canvas;
			Canvas.Init(FColor(18, 20, 24, 255), W * H);
			DrawBitmapText(
				Canvas, W, H,
				FString::Printf(TEXT("LOCOMOTION/VAT: %s | DISP=%.2fCM JUMP=%.1fMM SLIDE=%.1fCM/S"),
					Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
					Report.PeakMeanDisplacementCm, Report.PeakVertexJumpMm, Report.PeakFootSlideCmPerSec),
				12, 12, Report.bPassed ? FColor(60, 220, 110, 255) : FColor(245, 70, 70, 255), 2);

			// Plot phase jump bars
			const int32 PlotX0 = 24, PlotY0 = 56, PlotW = W - 48, PlotH = 136;
			DrawRectOutline(Canvas, W, H, PlotX0, PlotY0, PlotX0 + PlotW, PlotY0 + PlotH, FColor(70, 75, 85, 255), 1);
			const float MaxScale = FMath::Max(MaxAllowedJumpMm * 1.25f, Report.PeakVertexJumpMm * 1.1f);
			const int32 N = Report.PhaseSamples.Num();
			for (int32 i = 0; i < N; ++i)
			{
				const int32 Bx0 = PlotX0 + 6 + (i * (PlotW - 12)) / FMath::Max(1, N);
				const int32 Bx1 = PlotX0 + 6 + ((i + 1) * (PlotW - 12)) / FMath::Max(1, N) - 6;
				const float Norm = FMath::Clamp(Report.PhaseSamples[i].MaxVertexJumpMm / FMath::Max(MaxScale, 1.0f), 0.0f, 1.0f);
				const int32 By0 = PlotY0 + PlotH - FMath::RoundToInt(Norm * (PlotH - 8));
				const FColor BarCol = (Report.PhaseSamples[i].MaxVertexJumpMm > MaxAllowedJumpMm)
					? FColor(245, 70, 70, 255) : FColor(75, 195, 245, 255);
				for (int32 y = By0; y < PlotY0 + PlotH - 2; ++y)
				{
					for (int32 x = Bx0; x <= FMath::Max(Bx0, Bx1); ++x)
					{
						Canvas[y * W + x] = BarCol;
					}
				}
			}
			if (SaveColorBufferToPng(OptionalDiagnosticStripPngPath, W, H, Canvas))
			{
				Report.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(OptionalDiagnosticStripPngPath);
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — LocomotionVat] %s (%s, %d phases) | PeakDisp=%.2fcm PeakJump=%.1fmm PeakFootSlide=%.1fcm/s"),
			*Report.ComponentName, Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
			Report.EvaluatedPhaseCount, Report.PeakMeanDisplacementCm, Report.PeakVertexJumpMm, Report.PeakFootSlideCmPerSec);
		return Report;
	}
}

#endif // ADO_WITH_LOCOMOTION_VAT
