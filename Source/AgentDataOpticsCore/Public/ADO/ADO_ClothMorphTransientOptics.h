// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Dynamic Morph-Expansion vs Chaos Cloth MaxDistance Sphere-Center Inversion ("Volcano Crater"),
// Meridian Tether Choke, Per-Substep Collider Ramp Anti-Tunneling & Two-Phase Transient Settle Optics Lens
// (ZERO UHT macros, ZERO ChaosCloth plugin link dependency, vendor-safe via ADO_NS / ADO_API).

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"

#ifndef ADO_WITH_CLOTH_MORPH_TRANSIENT_OPTICS
	#define ADO_WITH_CLOTH_MORPH_TRANSIENT_OPTICS 1
#endif

#if ADO_WITH_CLOTH_MORPH_TRANSIENT_OPTICS

class UObject;
class UPhysicsAsset;

namespace ADO_NS
{
	struct FClothMorphTransientConfig
	{
		/** SkeletalMesh / ClothingAsset LOD index to audit (default 0). */
		int32 ActiveLOD = 0;

		/** Optional MorphTarget name on BodyMeshOrComponent to transition from BaseMorphWeight -> TargetMorphWeight (restored on exit). If None, audits the body's currently active morphed state / OptionalExpandedPhysicsAssetOverride against the cloth's baked base AnimationPositions & MaxDistance. */
		FName OptionalTargetMorphName = NAME_None;

		/** Baseline morph weight representing the state at which cloth PhysicalMeshData / MaxDistance was authored (default 0.0). */
		float BaseMorphWeight = 0.0f;

		/** Expanded target morph weight to evaluate against cloth MaxDistance, tethers, colliders, and transient settle (default 1.0). */
		float TargetMorphWeight = 1.0f;

		/** Optional explicit collider ramp substep count (> 0 audits per-substep front-surface advance <= 0.90 * CollisionThicknessCm; 0 only reports MinRequiredAntiTunnelSubsteps without enforcing an assumed caller ramp duration). */
		int32 ColliderRampSubsteps = 0;

		/** Early transient live-simulation checkpoint duration in seconds (default 0.0833s = 10 substeps @ 120 Hz, catching Frame-0 morph-snap vs delayed collider-ramp poke bursts). */
		float EarlyTransientSettleSec = 0.0833f;

		/** Full settled live-simulation duration in seconds (default 1.20s = 144 substeps @ 120 Hz, catching settled volcano-crater inversions and tether chokes). */
		float FullSettleDurationSec = 1.20f;

		/** Physics sub-stepping frequency in Hz when stepping live USkeletalMeshComponent cloth (default 120.0 Hz). */
		float SubstepHz = 120.0f;

		/** Signed clearance threshold below which garment-below-skin penetration counts as poke-through in mm (default 0.5 mm -> -0.5 mm). */
		float MaxAllowedPokeDepthMm = 0.5f;

		/** Whether to restore morph curve weights and cloth simulation state on exit when stepping live components (default true). */
		bool bRestoreStateOnExit = true;

		/** When true, ticks Body's PostProcessAnimInstance (and registered actor sim helper components) during live transient stepping while keeping OptionalTargetMorphName locked so dynamic breast/morph colliders stay synchronized (default true). */
		bool bTickPostProcessAnimDuringTransient = true;

		/** When true on Hardware RHI, reads post-deformer GPU FGPUSkinCache VRAM (with Body dispatched before Cloth) at Early & Settled checkpoints so SceneViewExtension/MeshDeformer clearances are reflected (default true). */
		bool bUseGpuVramReadback = true;

		/** Optional output path for a pure-C++ 4-panel diagnostic strip PNG (Early 83ms Clay / Settled Clay & Strain / Sagittal MaxDistance-Collider-Cloth Cutaway / Substep Trajectory). */
		FString OptionalDiagnosticStripPngPath;

		/** Per-panel square pixel resolution for the diagnostic strip PNG (default 384). */
		int32 StripResolution = 384;
	};

	struct FMorphTransientTrajectorySample
	{
		float TimeSec = 0.0f;
		float MorphedSkinApexProjCm = 0.0f;
		float MaxDistanceHorizonProjCm = 0.0f;
		float ClothFrontProjCm = 0.0f;
		int32 PokeVertexCount = 0;
	};

	struct FClothMorphTransientReport
	{
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		bool bRanLiveTransientSimulation = false;
		bool bUsedGpuVramCheckpoints = false;
		FString BodyTargetName;
		FString ClothTargetName;
		FString EvaluatedMorphName;

		/**
		 * Primary failure code (or NONE):
		 * CLOTH_MORPH_INVALID_INPUT,
		 * CLOTH_MORPH_NO_CLOTH_DATA,
		 * CLOTH_MAXDISTANCE_BEHIND_EXPANDED_COLLIDER_CENTER,
		 * CLOTH_MAXDISTANCE_CHOKES_MORPH_EXPANSION,
		 * CLOTH_TETHER_CHOKES_MORPH_EXPANSION,
		 * CLOTH_COLLIDER_RAMP_TUNNELING_SPEED,
		 * CLOTH_MORPH_TRANSIENT_EARLY_POKE,
		 * CLOTH_MORPH_SETTLED_POKE_OR_CRATER.
		 */
		FString FailureCode = TEXT("NONE");
		TArray<FString> FailureCodes;

		int32 EvaluatedLod = 0;
		int32 ExpandingRegionClothVertexCount = 0;

		/** Peak outward skin surface expansion from Base state to Target morphed state (mm). */
		float PeakMorphOutwardExpansionMm = 0.0f;

		/** Reflected or fallback Chaos Cloth CollisionThickness (cm). */
		float EffectiveCollisionThicknessCm = 0.5f;

		/** Count of dynamic cloth particles whose AnimPos + MaxDistance sphere horizon sits BEHIND an expanded collider primitive's center/axis (180-deg inward Chaos Cloth normal flip -> square volcano crater!). */
		int32 SphereCenterInversionVertexCount = 0;

		/** Count of dynamic cloth particles whose AnimPos + MaxDistance sphere horizon cannot reach ExpandedSkin + CollisionThickness. */
		int32 MaxDistanceSkinChokeVertexCount = 0;

		/** Worst shortfall (mm) by which AnimPos + MaxDistance falls behind ExpandedSkin + CollisionThickness (> 0 = choked). */
		float WorstMaxDistanceShortfallMm = 0.0f;

		/** Minimum recommended MaxDistance (cm) over the expanding region so cloth clears both morphed skin and collider thickness with safety margin. */
		float RecommendedMinMaxDistanceCm = 0.0f;

		/** Ratio of expanded 3D meridian surface arc length to base meridian surface arc length across the morphed region (>= 1.0). */
		float RequiredMeridianArcRatio = 1.0f;

		/** Maximum effective TetherScale available over the expanding region (1.0 = zero extra slack). */
		float AvailableTetherScaleMax = 1.0f;

		/** Minimum ramp substeps required so per-substep outward surface travel stays <= 0.90 * EffectiveCollisionThicknessCm. */
		int32 MinRequiredAntiTunnelSubsteps = 1;

		/** Per-substep outward surface advance (cm) when Config.ColliderRampSubsteps > 0. */
		float EvaluatedSurfaceStepPerSubstepCm = 0.0f;

		/** Live early-transient (e.g. 83 ms) poke-through vertex count & worst penetration depth (mm, >= 0). */
		int32 EarlyTransientPokeVertexCount = 0;
		float EarlyWorstPokeDepthMm = 0.0f;

		/** Live settled (e.g. 1.2 s) poke-through vertex count, worst penetration depth (mm, >= 0), and inward volcano-crater vertex count. */
		int32 SettledPokeVertexCount = 0;
		float SettledWorstPokeDepthMm = 0.0f;
		int32 SettledCraterInversionVertexCount = 0;

		TArray<FMorphTransientTrajectorySample> TrajectorySamples;
		FString DiagnosticStripPngPath;
		FString SummaryJson;
		FString SummaryLog;
	};

	/**
	 * Audits dynamic anatomical/volume morph expansion (e.g. 360 mL -> 1450 mL bust scaling, muscle flex, heavy-build morphs)
	 * under Chaos Cloth, combining analytical constraint geometry (MaxDistance sphere-center volcano-crater inversion against
	 * expanded colliders & skin, 3D meridian arc expansion vs compiled TetherScale slack, and per-substep collider-ramp
	 * anti-tunneling speed vs 0.90 * CollisionThickness) with an optional 120 Hz two-stage live simulation transient
	 * (Early 83 ms morph-snap lag check + Settled 1.2 s crater/poke check). Works in both Live GPU and -NullRHI.
	 */
	ADO_API FClothMorphTransientReport RunMorphExpansionClothTransientOptics(
		UObject* BodyMeshOrComponent,
		UObject* ClothGarmentMeshOrComponent,
		UPhysicsAsset* OptionalExpandedPhysicsAssetOverride = nullptr,
		const FClothMorphTransientConfig& Config = FClothMorphTransientConfig());
}

#endif // ADO_WITH_CLOTH_MORPH_TRANSIENT_OPTICS
