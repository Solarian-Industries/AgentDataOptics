// Copyright Solarian Industries LLC. MIT License.

#include "ADO/ADO_LocomotionVat.h"

#if ADO_WITH_LOCOMOTION_VAT

#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Animation/AnimSequenceBase.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "Misc/Paths.h"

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

		USkeletalMeshComponent* SkelComp = Cast<USkeletalMeshComponent>(TargetComponent);
		const EAnimationMode::Type SavedAnimMode = SkelComp ? SkelComp->GetAnimationMode() : EAnimationMode::AnimationBlueprint;
		const bool bSavedUpdateInEditor = SkelComp ? SkelComp->GetUpdateAnimationInEditor() : false;

		if (SkelComp && OptionalAnimationAsset)
		{
			SafeDuration = FMath::Max(OptionalAnimationAsset->GetPlayLength(), 0.05f);
			SkelComp->SetUpdateAnimationInEditor(true);
			SkelComp->SetAnimationMode(EAnimationMode::AnimationSingleNode);
			SkelComp->PlayAnimation(OptionalAnimationAsset, false);
		}

		const float StepSec = SafeDuration / static_cast<float>(SafePhases - 1);
		TArray<FVector> FirstPositions;
		TArray<FVector> PrevPositions;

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
			}

			FActualGpuMeshReadbackData Geom;
			if (!ExtractActualWorldGeometryForPrimitive(TargetComponent, Geom) || Geom.WorldPositions.Num() == 0)
			{
				continue;
			}
			Report.bUsedHardwareRhi = Report.bUsedHardwareRhi || Geom.bReadFromGpuVram;

			if (FirstPositions.Num() == 0)
			{
				FirstPositions = Geom.WorldPositions;
			}

			// Compute mean displacement vs phase 0, max frame-to-frame jump, and mesh center X
			double DispSumCm = 0.0;
			int32 DispCount = 0;
			double MaxJumpMm = 0.0;
			double MinZ = 1e12;
			double SumX = 0.0;
			for (int32 i = 0; i < Geom.WorldPositions.Num(); ++i)
			{
				const FVector& Cur = Geom.WorldPositions[i];
				MinZ = FMath::Min(MinZ, Cur.Z);
				SumX += Cur.X;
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
			else
			{
				// Split lowest-4cm footprint vertices into Left (X < MidX) and Right (X >= MidX) clusters
				const double MidX = SumX / static_cast<double>(FMath::Max(1, Geom.WorldPositions.Num()));
				FVector LeftSum = FVector::ZeroVector, RightSum = FVector::ZeroVector;
				int32 LeftN = 0, RightN = 0;
				for (const FVector& Cur : Geom.WorldPositions)
				{
					if (Cur.Z <= MinZ + 4.0)
					{
						if (Cur.X < MidX) { LeftSum += Cur; ++LeftN; }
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

			FLocomotionPhaseSample Sample;
			Sample.TimeSec = T;
			Sample.MeanVertexDisplacementCm = (DispCount > 0) ? static_cast<float>(DispSumCm / static_cast<double>(DispCount)) : 0.0f;
			Sample.MaxVertexJumpMm = static_cast<float>(MaxJumpMm);
			Sample.MinFootZCm = static_cast<float>(MinZ);
			Sample.FootHorizontalSlideCmPerSec = 0.0f;

			Report.PeakMeanDisplacementCm = FMath::Max(Report.PeakMeanDisplacementCm, Sample.MeanVertexDisplacementCm);
			Report.PeakVertexJumpMm = FMath::Max(Report.PeakVertexJumpMm, Sample.MaxVertexJumpMm);
			Report.PhaseSamples.Add(Sample);

			PrevPositions = MoveTemp(Geom.WorldPositions);
		}

		// Measure per-foot planted horizontal skate speed (only when the SAME foot stays within 3 cm of GlobalFloorRefZ)
		const double PlantBandZ = GlobalFloorRefZ + 3.0;
		for (int32 p = 1; p < FootPhases.Num() && p < Report.PhaseSamples.Num(); ++p)
		{
			if (StepSec <= 1e-4f) break;
			const FFootPairPhase& PrevFP = FootPhases[p - 1];
			const FFootPairPhase& CurFP = FootPhases[p];
			float PhaseSlide = 0.0f;
			if (PrevFP.bHasLeft && CurFP.bHasLeft && PrevFP.LeftPos.Z <= PlantBandZ && CurFP.LeftPos.Z <= PlantBandZ)
			{
				const double Dist = FVector2D::Distance(FVector2D(CurFP.LeftPos.X, CurFP.LeftPos.Y), FVector2D(PrevFP.LeftPos.X, PrevFP.LeftPos.Y));
				PhaseSlide = FMath::Max(PhaseSlide, static_cast<float>(Dist / static_cast<double>(StepSec)));
			}
			if (PrevFP.bHasRight && CurFP.bHasRight && PrevFP.RightPos.Z <= PlantBandZ && CurFP.RightPos.Z <= PlantBandZ)
			{
				const double Dist = FVector2D::Distance(FVector2D(CurFP.RightPos.X, CurFP.RightPos.Y), FVector2D(PrevFP.RightPos.X, PrevFP.RightPos.Y));
				PhaseSlide = FMath::Max(PhaseSlide, static_cast<float>(Dist / static_cast<double>(StepSec)));
			}
			Report.PhaseSamples[p].FootHorizontalSlideCmPerSec = PhaseSlide;
			Report.PeakFootSlideCmPerSec = FMath::Max(Report.PeakFootSlideCmPerSec, PhaseSlide);
		}

		if (SkelComp && OptionalAnimationAsset)
		{
			SkelComp->SetAnimationMode(SavedAnimMode);
			SkelComp->SetUpdateAnimationInEditor(bSavedUpdateInEditor);
		}

		Report.EvaluatedPhaseCount = Report.PhaseSamples.Num();
		Report.bDetectedFrozenMotion = (Report.EvaluatedPhaseCount < 2 || Report.PeakMeanDisplacementCm < MinExpectedMotionCm);
		Report.bDetectedSkinningSpike = (Report.PeakVertexJumpMm > MaxAllowedJumpMm);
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
