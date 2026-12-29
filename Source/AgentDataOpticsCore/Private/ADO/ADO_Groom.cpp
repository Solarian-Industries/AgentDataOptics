// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_Groom.h"
#include "ADO/ADO_OptionalBackends.h"

#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

#if ADO_WITH_GROOM
	#include "ADO/ADO_GroomImpl.inl"
#endif

namespace ADO_NS
{
#if ADO_WITH_GROOM
	namespace GroomStaticRegistrarInternal
	{
		struct FStaticGroomBackendRegistrar
		{
			FStaticGroomBackendRegistrar()
			{
				FGroomBackendHooks Hooks;
				Hooks.InspectGroom = &GroomImpl::InspectGroomDataOpticsImpl;
				Hooks.ReadStrands = &GroomImpl::ReadActualGpuGroomStrandsImpl;
				Hooks.InspectGroomAsset = &GroomImpl::InspectGroomAssetImpl;
				Hooks.AuditGroomCardBindingAndRbfHealth = &GroomImpl::AuditGroomCardBindingAndRbfHealthImpl;
				Hooks.AutoFixMetaHumanMediumGroomCardBinding = &GroomImpl::AutoFixMetaHumanMediumGroomCardBindingImpl;
				Hooks.DoesMaterialSlotRequireHairStrandsUsage = &GroomImpl::DoesGroomMaterialSlotRequireHairStrandsUsageImpl;
				Hooks.HasZeroRbfGlobalInterpCrashHazard = &GroomImpl::HasZeroRbfGlobalInterpolationRdgCrashHazardImpl;
				Hooks.RebuildBindingAndRefreshComponent = &GroomImpl::RebuildGroomBindingAndRefreshComponentImpl;
				Hooks.AuditGroomGravityDrape = &GroomImpl::AuditGroomGravityDrapeOpticsImpl;
				RegisterGroomBackend(Hooks);
			}
		};
		static FStaticGroomBackendRegistrar GStaticGroomBackendRegistrar;
	}
#endif
	bool ReadActualGpuGroomStrandsForComponent(
		UPrimitiveComponent* GroomComp,
		FActualGpuGroomReadbackData& OutData)
	{
#if ADO_WITH_GROOM
		return GroomImpl::ReadActualGpuGroomStrandsImpl(GroomComp, OutData);
#else
		FGroomBackendHooks Backend;
		if (TryGetGroomBackend(Backend) && Backend.ReadStrands)
		{
			return Backend.ReadStrands(GroomComp, OutData);
		}
		OutData = FActualGpuGroomReadbackData();
		return false;
#endif
	}

	FGroomValidationReport InspectGroomDataOptics(
		UPrimitiveComponent* GroomComponent,
		UPrimitiveComponent* OptionalHeadgearComponent,
		int32 Resolution,
		const FString& OptionalDiagnosticStripPngPath)
	{
#if ADO_WITH_GROOM
		return GroomImpl::InspectGroomDataOpticsImpl(
			GroomComponent,
			OptionalHeadgearComponent,
			Resolution,
			OptionalDiagnosticStripPngPath);
#else
		FGroomBackendHooks Backend;
		if (TryGetGroomBackend(Backend) && Backend.InspectGroom)
		{
			return Backend.InspectGroom(
				GroomComponent,
				OptionalHeadgearComponent,
				Resolution,
				OptionalDiagnosticStripPngPath);
		}

		FGroomValidationReport Report;
		Report.bPassed = false;
		Report.FailureCodes.AddUnique(TEXT("GROOM_PLUGIN_NOT_ENABLED"));
		Report.SummaryLog = TEXT("[AgentDataOptics — Groom] GROOM_PLUGIN_NOT_ENABLED: Enable Unreal Engine's built-in 'HairStrands' plugin (and restart Editor) to use Groom/HairStrands Data Optics.");
		return Report;
#endif
	}

	FGroomBindingAuditReport AuditGroomCardBindingAndRbfHealth(
		UPrimitiveComponent* GroomComponent,
		float MinRequiredRbfSamples,
		float MinRbfNonCoplanarThicknessCm,
		const FString& OptionalDiagnosticStripPngPath,
		int32 Resolution)
	{
#if ADO_WITH_GROOM
		return GroomImpl::AuditGroomCardBindingAndRbfHealthImpl(
			GroomComponent,
			MinRequiredRbfSamples,
			MinRbfNonCoplanarThicknessCm,
			OptionalDiagnosticStripPngPath,
			Resolution);
#else
		FGroomBackendHooks Backend;
		if (TryGetGroomBackend(Backend) && Backend.AuditGroomCardBindingAndRbfHealth)
		{
			return Backend.AuditGroomCardBindingAndRbfHealth(
				GroomComponent,
				MinRequiredRbfSamples,
				MinRbfNonCoplanarThicknessCm,
				OptionalDiagnosticStripPngPath,
				Resolution);
		}

		FGroomBindingAuditReport Report;
		Report.bPassed = false;
		Report.FailureCodes.AddUnique(TEXT("GROOM_PLUGIN_NOT_ENABLED"));
		Report.SummaryLog = TEXT("[AgentDataOptics — GroomBinding] GROOM_PLUGIN_NOT_ENABLED: Enable Unreal Engine's built-in 'HairStrands' plugin (and restart Editor) to audit Groom Card Binding & RBF health.");
		return Report;
#endif
	}

	FGroomBindingAutoFixReport AutoFixMetaHumanMediumGroomCardBinding(
		UPrimitiveComponent* GroomComponent,
		bool bRestoreDecimationOnGeneratedGuideGroups,
		bool bDisableGlobalInterpFallbackIfNoHairDesc,
		bool bRebuildBindingSynchronously,
		bool bSaveModifiedAssets)
	{
#if ADO_WITH_GROOM
		return GroomImpl::AutoFixMetaHumanMediumGroomCardBindingImpl(
			GroomComponent,
			bRestoreDecimationOnGeneratedGuideGroups,
			bDisableGlobalInterpFallbackIfNoHairDesc,
			bRebuildBindingSynchronously,
			bSaveModifiedAssets);
#else
		FGroomBackendHooks Backend;
		if (TryGetGroomBackend(Backend) && Backend.AutoFixMetaHumanMediumGroomCardBinding)
		{
			return Backend.AutoFixMetaHumanMediumGroomCardBinding(
				GroomComponent,
				bRestoreDecimationOnGeneratedGuideGroups,
				bDisableGlobalInterpFallbackIfNoHairDesc,
				bRebuildBindingSynchronously,
				bSaveModifiedAssets);
		}

		FGroomBindingAutoFixReport Report;
		Report.bSuccess = false;
		Report.SummaryLog = TEXT("[AgentDataOptics — GroomBindingFix] GROOM_PLUGIN_NOT_ENABLED: Enable Unreal Engine's built-in 'HairStrands' plugin (and restart Editor) to run Groom Card Binding AutoFix.");
		return Report;
#endif
	}

	namespace GroomGravityJsonInternal
	{
		static void PopulateGroomGravityReportJson(FGroomGravityDrapeReport& Report)
		{
			TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
			Root->SetBoolField(TEXT("passed"), Report.bPassed);
			Root->SetStringField(TEXT("failure_code"), Report.FailureCode);
			TArray<TSharedPtr<FJsonValue>> JCodes;
			for (const FString& C : Report.FailureCodes) JCodes.Add(MakeShared<FJsonValueString>(C));
			Root->SetArrayField(TEXT("failure_codes"), JCodes);
			Root->SetNumberField(TEXT("evaluated_checkpoint_count"), Report.EvaluatedCheckpointCount);
			Root->SetNumberField(TEXT("mean_free_strand_length_cm"), Report.MeanFreeStrandLengthCm);
			Root->SetNumberField(TEXT("peak_head_pitch_down_deg"), Report.PeakHeadPitchDownDeg);
			Root->SetNumberField(TEXT("peak_gravity_tip_shift_mm"), Report.PeakGravityTipShiftMm);
			Root->SetNumberField(TEXT("peak_gravity_alignment_ratio"), Report.PeakGravityAlignmentRatio);
			Root->SetNumberField(TEXT("peak_dynamic_penetrating_point_count"), Report.PeakDynamicPenetratingPointCount);
			Root->SetNumberField(TEXT("peak_dynamic_penetrating_ratio"), Report.PeakDynamicPenetratingRatio);
			Root->SetNumberField(TEXT("worst_dynamic_penetration_mm"), Report.WorstDynamicPenetrationMm);
			Root->SetNumberField(TEXT("standup_residual_face_delta"), Report.StandUpResidualFaceDelta);
			Root->SetNumberField(TEXT("peak_exploded_strand_segment_count"), Report.PeakExplodedStrandSegmentCount);
			Root->SetNumberField(TEXT("max_scalp_root_detachment_mm"), Report.MaxScalpRootDetachmentMm);
			Report.SummaryJson.Reset();
			TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Report.SummaryJson);
			FJsonSerializer::Serialize(Root, Writer);
		}
	}

	FGroomGravityDrapeReport EvaluateGroomGravityDrapeFromCheckpoints(
		const TArray<FGroomGravityCheckpointInput>& Checkpoints,
		float MeanFreeStrandLengthCm,
		const FGroomGravityDrapeConfig& Config)
	{
		FGroomGravityDrapeReport Report;
		Report.MeanFreeStrandLengthCm = FMath::Max(MeanFreeStrandLengthCm, 0.0f);
		Report.EvaluatedCheckpointCount = Checkpoints.Num();
		if (Checkpoints.Num() < 2)
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("GROOM_GRAVITY_INVALID_INPUT");
			Report.FailureCodes.AddUnique(Report.FailureCode);
			GroomGravityJsonInternal::PopulateGroomGravityReportJson(Report);
			return Report;
		}

		Report.BaselineAnteriorFaceStrandFraction = Checkpoints[0].AnteriorFaceStrandFraction;
		int32 PeakPitchIdx = 0;
		bool bAnyExplicitStrandCounts = false;
		int32 MaxValidStrands = 0;
		int32 TotalNonFiniteStrands = 0;
		for (int32 i = 0; i < Checkpoints.Num(); ++i)
		{
			const FGroomGravityCheckpointInput& C = Checkpoints[i];
			if (C.ValidSampledStrandCount >= 0)
			{
				bAnyExplicitStrandCounts = true;
				MaxValidStrands = FMath::Max(MaxValidStrands, C.ValidSampledStrandCount);
			}
			TotalNonFiniteStrands += FMath::Max(0, C.NonFiniteStrandCount);
			if (C.HeadPitchDownDeg > Report.PeakHeadPitchDownDeg)
			{
				Report.PeakHeadPitchDownDeg = C.HeadPitchDownDeg;
				Report.PeakHeadPitchTimeSec = C.TimeSec;
				PeakPitchIdx = i;
			}
			if (C.HeadPitchDownDeg >= Config.MinHeadPitchForGravityCheckDeg)
			{
				Report.bReachedGravityInversionPhase = true;
				Report.PeakGravityTipShiftMm = FMath::Max(Report.PeakGravityTipShiftMm, C.GravityTipShiftMm);
				Report.PeakGravityAlignmentRatio = FMath::Max(Report.PeakGravityAlignmentRatio, C.GravityAlignmentRatio);
			}
			const float PenRatio = (C.TotalAuditedPointCount > 0)
				? (static_cast<float>(C.DynamicPenetratingPointCount) / static_cast<float>(C.TotalAuditedPointCount))
				: 0.0f;
			if (C.DynamicPenetratingPointCount > Report.PeakDynamicPenetratingPointCount)
			{
				Report.PeakDynamicPenetratingPointCount = C.DynamicPenetratingPointCount;
			}
			if (PenRatio > Report.PeakDynamicPenetratingRatio)
			{
				Report.PeakDynamicPenetratingRatio = PenRatio;
				Report.WorstPenetrationTimeSec = C.TimeSec;
			}
			Report.WorstDynamicPenetrationMm = FMath::Max(Report.WorstDynamicPenetrationMm, C.WorstPenetrationMm);
			Report.PeakExplodedStrandSegmentCount = FMath::Max(Report.PeakExplodedStrandSegmentCount, C.ExplodedStrandSegmentCount);
			Report.MaxScalpRootDetachmentMm = FMath::Max(Report.MaxScalpRootDetachmentMm, C.MaxScalpRootDetachmentMm);
		}
		if (bAnyExplicitStrandCounts)
		{
			Report.AuditedStrandCount = MaxValidStrands;
		}

		// Stand-up recovery: after peak pitch >= MinHeadPitchForGravityCheckDeg, head returns upright (<= 18 deg)
		if (Report.bReachedGravityInversionPhase)
		{
			for (int32 i = PeakPitchIdx + 1; i < Checkpoints.Num(); ++i)
			{
				if (Checkpoints[i].HeadPitchDownDeg <= 18.0f)
				{
					Report.bDetectedStandUpRecoveryPhase = true;
					Report.PostStandUpAnteriorFaceStrandFraction = Checkpoints[i].AnteriorFaceStrandFraction;
					Report.StandUpResidualFaceDelta = FMath::Max(0.0f,
						Report.PostStandUpAnteriorFaceStrandFraction - Report.BaselineAnteriorFaceStrandFraction);
				}
			}
		}

		if (Report.PeakExplodedStrandSegmentCount > 0 || TotalNonFiniteStrands > 0)
		{
			Report.PeakExplodedStrandSegmentCount = FMath::Max(Report.PeakExplodedStrandSegmentCount, TotalNonFiniteStrands);
			Report.FailureCodes.AddUnique(TEXT("GROOM_EXPLODED_STRANDS"));
		}
		if (bAnyExplicitStrandCounts && MaxValidStrands == 0)
		{
			Report.FailureCodes.AddUnique(TEXT("GROOM_GRAVITY_NO_VALID_STRANDS"));
		}
		if (!Report.bReachedGravityInversionPhase && !Config.bAllowStaticLivePose && Config.MinHeadPitchForGravityCheckDeg > 0.0f)
		{
			Report.FailureCodes.AddUnique(TEXT("GROOM_GRAVITY_NO_HEAD_PITCH"));
		}
		if (Report.MaxScalpRootDetachmentMm > 15.0f)
		{
			Report.FailureCodes.AddUnique(TEXT("GROOM_SCALP_ROOT_DETACHMENT"));
		}
		if (Report.bReachedGravityInversionPhase &&
			Report.MeanFreeStrandLengthCm >= Config.MinFreeStrandLengthCm &&
			Config.MinExpectedGravityTipShiftMm > 0.0f &&
			Report.PeakGravityTipShiftMm < Config.MinExpectedGravityTipShiftMm)
		{
			Report.FailureCodes.AddUnique(TEXT("GROOM_GRAVITY_FROZEN_RIGID_LACQUER"));
		}
		if (Config.MaxAllowedDynamicPenetrationRatio > 0.0f &&
			Report.PeakDynamicPenetratingPointCount >= 4 &&
			Report.PeakDynamicPenetratingRatio > Config.MaxAllowedDynamicPenetrationRatio)
		{
			Report.FailureCodes.AddUnique(TEXT("GROOM_DYNAMIC_HEAD_OR_BODY_PENETRATION"));
		}
		if (Report.bDetectedStandUpRecoveryPhase &&
			Config.MaxAllowedStandUpResidualFaceFractionDelta > 0.0f &&
			Report.StandUpResidualFaceDelta > Config.MaxAllowedStandUpResidualFaceFractionDelta)
		{
			Report.FailureCodes.AddUnique(TEXT("GROOM_STANDUP_RECOVERY_ENTANGLEMENT"));
		}

		Report.bPassed = (Report.FailureCodes.Num() == 0);
		Report.FailureCode = Report.bPassed ? TEXT("NONE") : Report.FailureCodes[0];
		GroomGravityJsonInternal::PopulateGroomGravityReportJson(Report);
		return Report;
	}

	FGroomGravityDrapeReport AuditGroomGravityDrapeOptics(
		UPrimitiveComponent* GroomComponent,
		UPrimitiveComponent* BodyOrHeadMeshComponent,
		UAnimSequenceBase* OptionalAnimationAsset,
		const FGroomGravityDrapeConfig& Config)
	{
#if ADO_WITH_GROOM
		return GroomImpl::AuditGroomGravityDrapeOpticsImpl(
			GroomComponent,
			BodyOrHeadMeshComponent,
			OptionalAnimationAsset,
			Config);
#else
		FGroomBackendHooks Backend;
		if (TryGetGroomBackend(Backend) && Backend.AuditGroomGravityDrape)
		{
			return Backend.AuditGroomGravityDrape(
				GroomComponent,
				BodyOrHeadMeshComponent,
				OptionalAnimationAsset,
				Config);
		}

		FGroomGravityDrapeReport Report;
		Report.bPassed = false;
		Report.FailureCode = TEXT("GROOM_PLUGIN_NOT_ENABLED");
		Report.FailureCodes.AddUnique(Report.FailureCode);
		Report.SummaryLog = TEXT("[AgentDataOptics — GroomGravity] GROOM_PLUGIN_NOT_ENABLED: Enable Unreal Engine's built-in 'HairStrands' plugin (and restart Editor) to run animated Groom Gravity Drape Data Optics.");
		GroomGravityJsonInternal::PopulateGroomGravityReportJson(Report);
		return Report;
#endif
	}
}
