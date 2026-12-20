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
		FVector PrevFootCenter = FVector::ZeroVector;
		bool bHasPrevFoot = false;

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

			// Compute mean displacement vs phase 0, max frame-to-frame jump, and stance foot centroid
			double DispSumCm = 0.0;
			int32 DispCount = 0;
			double MaxJumpMm = 0.0;
			double MinZ = 1e12;
			for (int32 i = 0; i < Geom.WorldPositions.Num(); ++i)
			{
				const FVector& Cur = Geom.WorldPositions[i];
				MinZ = FMath::Min(MinZ, Cur.Z);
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

			// Stance foot centroid = vertices within 4 cm of MinZ
			FVector FootAccum = FVector::ZeroVector;
			int32 FootCount = 0;
			for (const FVector& Cur : Geom.WorldPositions)
			{
				if (Cur.Z <= MinZ + 4.0)
				{
					FootAccum += Cur;
					++FootCount;
				}
			}
			float FootSlideSpeed = 0.0f;
			if (FootCount > 0)
			{
				const FVector FootCenter = FootAccum / static_cast<double>(FootCount);
				if (bHasPrevFoot && StepSec > 1e-4f)
				{
					const double HorizCm = FVector2D::Distance(FVector2D(FootCenter.X, FootCenter.Y), FVector2D(PrevFootCenter.X, PrevFootCenter.Y));
					FootSlideSpeed = static_cast<float>(HorizCm / static_cast<double>(StepSec));
				}
				PrevFootCenter = FootCenter;
				bHasPrevFoot = true;
			}

			FLocomotionPhaseSample Sample;
			Sample.TimeSec = T;
			Sample.MeanVertexDisplacementCm = (DispCount > 0) ? static_cast<float>(DispSumCm / static_cast<double>(DispCount)) : 0.0f;
			Sample.MaxVertexJumpMm = static_cast<float>(MaxJumpMm);
			Sample.MinFootZCm = static_cast<float>(MinZ);
			Sample.FootHorizontalSlideCmPerSec = FootSlideSpeed;

			Report.PeakMeanDisplacementCm = FMath::Max(Report.PeakMeanDisplacementCm, Sample.MeanVertexDisplacementCm);
			Report.PeakVertexJumpMm = FMath::Max(Report.PeakVertexJumpMm, Sample.MaxVertexJumpMm);
			Report.PeakFootSlideCmPerSec = FMath::Max(Report.PeakFootSlideCmPerSec, Sample.FootHorizontalSlideCmPerSec);
			Report.PhaseSamples.Add(Sample);

			PrevPositions = MoveTemp(Geom.WorldPositions);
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
