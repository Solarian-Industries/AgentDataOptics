// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Niagara Strand Groom (UGroomComponent) GPU VRAM readback & differential hair visibility Data Optics.
// Accepts UPrimitiveComponent* (any UGroomComponent*) so AgentDataOpticsCore has zero link dependency
// on HairStrandsCore when standalone; delegates to AgentDataOpticsGroom when HairStrands is enabled,
// or compiles inline when ADO_WITH_GROOM=1 (e.g., vendored builds).

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_Types.h"

class UAnimSequenceBase;
class UPrimitiveComponent;

namespace ADO_NS
{
	ADO_API bool ReadActualGpuGroomStrandsForComponent(
		UPrimitiveComponent* GroomComp,
		FActualGpuGroomReadbackData& OutData);

	ADO_API FGroomValidationReport InspectGroomDataOptics(
		UPrimitiveComponent* GroomComponent,
		UPrimitiveComponent* OptionalHeadgearComponent = nullptr,
		int32 Resolution = 384,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	ADO_API FGroomBindingAuditReport AuditGroomCardBindingAndRbfHealth(
		UPrimitiveComponent* GroomComponent,
		float MinRequiredRbfSamples = 4.0f,
		float MinRbfNonCoplanarThicknessCm = 0.5f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		int32 Resolution = 384);

	ADO_API FGroomBindingAutoFixReport AutoFixMetaHumanMediumGroomCardBinding(
		UPrimitiveComponent* GroomComponent,
		bool bRestoreDecimationOnGeneratedGuideGroups = true,
		bool bDisableGlobalInterpFallbackIfNoHairDesc = true,
		bool bRebuildBindingSynchronously = true,
		bool bSaveModifiedAssets = false);

	/**
	 * Steps a UGroomComponent + animated character across upright -> head-bowed/all-fours (45..90 deg pitch) ->
	 * stand-up recovery checkpoints to verify long hair responds naturally to world -Z gravity (catching
	 * GROOM_GRAVITY_FROZEN_RIGID_LACQUER), collides cleanly against live skull/face/jaw/neck/shoulder geometry
	 * without interior penetration (GROOM_DYNAMIC_HEAD_OR_BODY_PENETRATION), and slides back cleanly off the face
	 * upon standing up (GROOM_STANDUP_RECOVERY_ENTANGLEMENT) with zero exploded strands or scalp root detachment.
	 */
	ADO_API FGroomGravityDrapeReport AuditGroomGravityDrapeOptics(
		UPrimitiveComponent* GroomComponent,
		UPrimitiveComponent* BodyOrHeadMeshComponent,
		UAnimSequenceBase* OptionalAnimationAsset = nullptr,
		const FGroomGravityDrapeConfig& Config = FGroomGravityDrapeConfig());

	struct FGroomGravityCheckpointInput
	{
		float TimeSec = 0.0f;
		float HeadPitchDownDeg = 0.0f;
		float GravityTipShiftMm = 0.0f;
		float GravityAlignmentRatio = 0.0f;
		int32 DynamicPenetratingPointCount = 0;
		int32 TotalAuditedPointCount = 0;
		float WorstPenetrationMm = 0.0f;
		int32 ExplodedStrandSegmentCount = 0;
		float MaxScalpRootDetachmentMm = 0.0f;
		float AnteriorFaceStrandFraction = 0.0f;
		/** Valid finite strands sampled at this checkpoint (-1 = unspecified legacy caller; 0 = zero valid strands -> fail closed!). */
		int32 ValidSampledStrandCount = -1;
		/** Strands with non-finite (NaN/Inf) roots or zero finite segments at this checkpoint. */
		int32 NonFiniteStrandCount = 0;
	};

	/** Pure-math deterministic evaluator for animated groom gravity-drape metrics (always available even without HairStrands). */
	ADO_API FGroomGravityDrapeReport EvaluateGroomGravityDrapeFromCheckpoints(
		const TArray<FGroomGravityCheckpointInput>& Checkpoints,
		float MeanFreeStrandLengthCm,
		const FGroomGravityDrapeConfig& Config = FGroomGravityDrapeConfig());
}
