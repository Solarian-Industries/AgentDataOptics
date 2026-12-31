// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Garment Drape, Woven Sternum Bridge (Cleft & Outward Bow), Underbust Drape-Lip,
// Gore-Flute Convexity, Walk-Cycle Bodice Sway Slip & Cinch-Belt Layering Optics Lens
// (ZERO UHT macros, ZERO extra UE plugin dependencies, vendor-safe via ADO_NS / ADO_API).

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_Types.h"

#ifndef ADO_WITH_DRAPE_AND_LAYERING
	#define ADO_WITH_DRAPE_AND_LAYERING 1
#endif

#if ADO_WITH_DRAPE_AND_LAYERING

class UAnimSequenceBase;
class UPrimitiveComponent;
class USkeletalMeshComponent;

namespace ADO_NS
{
	struct FDrapeAndLayeringConfig
	{
		/** Target timestamp (sec) in OptionalStrideAnimation; < 0 auto-detects peak sagittal leg split across the clip. */
		float StrideSampleTimeSec = -1.0f;

		/** Optional output path for a pure-C++ 4-panel diagnostic strip PNG (Lit Drape / Unlit Clay / 3-Tier Polar Slices / Mid-Sagittal Lip & Cinch). */
		FString OptionalDiagnosticStripPngPath;

		/** Per-panel square pixel resolution for AOV capture and diagnostic strip PNG (default 512). */
		int32 Resolution = 512;

		/** Max allowed inter-thigh inward curtain concavity (mm) behind the thigh-to-thigh outer tangent chord (0 disables check). */
		float MaxAllowedInterThighConcavityMm = 28.0f;

		/** Min expected woven sternum-bridge span ratio [0..1] across bilateral chest crests (0 = skin-painted vacuum cleft, 1 = straight L-R tangent chord; <= 0 disables lower-bound check). */
		float MinExpectedWovenSternumBridgeRatio = 0.25f;

		/** Max allowed sternum-bridge span ratio before flagging outward convex bow ahead of the L-R bust-apex tangent chord (<= 0 disables upper-bound check; default 1.04). */
		float MaxAllowedSternumBridgeSpanRatio = 1.04f;

		/** Max allowed outward convex bow (mm) ahead of the straight L-R bust-apex tangent chord before flagging STERNUM_BRIDGE_OUTWARD_BOW (default 3.0 mm). */
		float MaxAllowedSternumBridgeOutwardBowMm = 3.0f;

		/** Max allowed inward underbust drape-lip departure angle (deg) from vertical gravity plumb on unbelted woven garments (<= 0 disables check). */
		float MaxAllowedUnbeltedLipDepartureDeg = 32.0f;

		/** Max allowed bodice-to-breast lateral drag ratio (0..1) during walk-cycle breast sway on unbelted woven garments (default 0.45). */
		float MaxAllowedBodiceLateralDragRatio = 0.45f;

		/** Max allowed radial 90th-percentile gap (mm) between an optional cinch belt and the underlying garment before flagging CINCH_FLOATING_BAND (default 18.0 mm). */
		float MaxAllowedCinchHorizonGapP90Mm = 18.0f;

		/** Max allowed anterior waist/abdomen outward pouch bulge (mm) ahead of the bust-to-pelvis plumb chord before flagging CLOTH_BUCKLED_OR_FOLDED when paired with a sharp lower fold lip (default 16.0 mm; <= 0 disables). */
		float MaxAllowedWaistPouchBulgeMm = 16.0f;

		/** Max allowed backward/inward lower fold-lip angle (deg) beneath a protruding waist pouch before flagging CLOTH_BUCKLED_OR_FOLDED (default 38.0 deg; <= 0 disables). */
		float MaxAllowedWaistPouchLipDeg = 38.0f;

		/** Minimum expected ribcage-relative local bust-mound anterior relief travel (mm) during walk-cycle breast sway (>= 6 mm excursion) on unbelted woven garments so dead/frozen mid-air bust pockets flag CLOTH_NOT_MOVING_FREELY (default 1.2 mm; <= 0 disables). */
		float MinExpectedLocalBustSwayReliefMm = 1.2f;

		/** Max allowed sub-apex forward overextension (mm) where cloth BELOW the live breast apex juts further forward than the apex itself before kinking inward, flagging SUB_APEX_FLAT_WEDGE_OVEREXTENSION (default 5.0 mm; <= 0 disables). */
		float MaxAllowedSubApexOverextensionMm = 5.0f;

		/** Max allowed sharp inward break-off corner turn angle (deg) beneath a sub-apex overhang ramp (>= 8 mm standoff ramp) before flagging SUB_APEX_FLAT_WEDGE_OVEREXTENSION (default 28.0 deg; <= 0 disables). */
		float MaxAllowedSubApexBreakCornerDeg = 28.0f;

		/** Minimum expected correlated tracking ratio (0..1) of the live cloth drape break-off point relative to live moving breast apex excursion (>= 4 mm) during animation before flagging STATIC_DRAPE_POINT_PINNED_TO_SPINE (default 0.35; <= 0 disables). */
		float MinExpectedDrapePointTrackingRatio = 0.35f;

		/** Optional external IKRetarget / CopyPoseFromMesh source driver USkeletalMeshComponent to scrub instead of overwriting Body's AnimationMode (auto-discovered via reflection when null). */
		USkeletalMeshComponent* OptionalAnimationDriverComponent = nullptr;
	};

	struct FDrapeAndLayeringReport
	{
		bool bSuccess = false;
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		FString BodyComponentName;
		FString GarmentComponentName;
		FString CinchBeltComponentName;

		/** Primary failure code (or NONE): DRAPE_INVALID_INPUT, DRAPE_COMPONENT_DESTROYED, GARMENT_BODY_POKE_THROUGH, CINCH_INNER_POKE_THROUGH, CINCH_FLOATING_BAND, CLOTH_PULLED_BETWEEN_LEGS, WOVEN_BUST_VACUUM_CLEFT, STERNUM_BRIDGE_OUTWARD_BOW, UNBELTED_IMF_SHRINK_WRAP, CLOTH_BUCKLED_OR_FOLDED, SUB_APEX_FLAT_WEDGE_OVEREXTENSION, STATIC_DRAPE_POINT_PINNED_TO_SPINE, BODICE_LATERAL_SWAY_GLUE, CLOTH_NOT_MOVING_FREELY. */
		FString FailureCode = TEXT("NONE");
		TArray<FString> FailureCodes;

		/** Inward curtain concavity (mm) between the left-to-right mid-thigh outer tangent chord and the central inter-thigh cloth column (> 0 = sucked inward). */
		float InterThighInwardConcavityMm = 0.0f;

		/** Woven sternum-bridge span ratio: 0.0 = vacuum-painted down to skin sternum, 1.0 = taut drumhead chord across L-R bust crests, > 1.03 = outward convex bow. */
		float SternumBridgeSpanRatio = 1.0f;

		/** Outward convex bow distance (mm) of the central sternum cloth bridge ahead of the straight L-R bust-apex tangent chord (> 0 = bowed outward). */
		float SternumBridgeOutwardBowMm = 0.0f;

		/** Vertical mid-bridge saddle concavity (mm) along the central sternum bridge column between upper and lower bust horizons. */
		float SternumBridgeMidSaddleMm = 0.0f;

		/** Inward departure angle (deg) from vertical gravity plumb across the 6 cm band immediately below the underbust drape lip (0 deg = plumb hang, > 32 deg = IMF shrink-wrap). */
		float UnderbustLipDepartureDeg = 0.0f;

		/** Azimuthal polar convexity score [0..1] across 36 mid-thigh sectors (1.0 = smooth convex bell/gore flutes, < 0.45 = sharp V-crease collapse). */
		float GoreFluteConvexityScore = 1.0f;

		/** Peak-to-peak ribcage-relative lateral breast sway excursion (mm) measured across the 120 Hz stride sweep when dynamic breast bones are present. */
		float BreastLateralSwayExcursionMm = 0.0f;

		/** Peak-to-peak ribcage-relative lateral drag (mm) of the central anterior bodice cloth over the same 120 Hz stride sweep. */
		float BodiceLateralDragMm = 0.0f;

		/** Ratio BodiceLateralDragMm / BreastLateralSwayExcursionMm (0 = free tangential slip / Medieval Sway; > 0.45 = bodice glued to lateral breast sway). */
		float BodiceLateralDragRatio = 0.0f;

		/** Peak-to-peak ribcage-relative local anterior/surface relief travel (mm) on cloth directly over the moving left/right breast domes during the walk sweep (catches frozen mid-air pockets when ~0 despite large breast sway). */
		float LocalBustMoundReliefExcursionMm = 0.0f;

		/** Ratio LocalBustMoundReliefExcursionMm / BreastLateralSwayExcursionMm. */
		float LocalBustMoundReliefRatio = 0.0f;

		/** True when the waist was checked for a pouch in every pose sampled. False: a zero below doesn't mean the waist is fine. */
		bool bWaistPouchMeasured = false;

		/** Peak outward anterior waist/abdomen pouch bulge (mm) beyond the underbust-to-pelvis chord across standing or walking stride phases. */
		float WaistPouchOutwardBulgeMm = 0.0f;

		/** Peak sharp inward/backward bottom fold-lip angle (deg) immediately beneath a protruding anterior waist pouch. */
		float WaistPouchBottomLipDeg = 0.0f;

		/** Count of anterior waist/abdomen backward-folded pouch-lip triangles (filtered against double-wall inner linings). */
		int32 WaistPouchFoldTriCount = 0;

		/** Sub-apex flat overextension wedge & coarse silhouette faceting metrics along left/right breast sagittal meridians. */
		float SubApexForwardOverextensionMm = 0.0f;
		float SubApexWedgeStandoffRampMm = 0.0f;
		float SubApexBreakOffCornerDeg = 0.0f;
		float UpperBustSilhouetteFacetMaxDeg = 0.0f;

		/** Dynamic animation drape-point alignment tracking (detects AnimDrive pinning the anterior drape lip to static spine_04 while breasts move behind it). */
		float BreastApexDynamicExcursionMm = 0.0f;
		float ClothDrapePointTravelMm = 0.0f;
		float DrapePointTrackingRatio = 1.0f;
		float PeakDrapePointLagMm = 0.0f;

		/** 90th-percentile radial gap (mm) between an optional cinch belt's inner waist hoop and the underlying garment along the cinch horizon. */
		float CinchHorizonGapP90Mm = 0.0f;

		/** Garment vertices protruding outward beyond an optional cinch belt's outer wall along the cinch horizon. */
		int32 CinchInnerPokeVertexCount = 0;

		/** Body/Face skin vertices poking outward through the garment shell away from open cuffs/collars/hems. */
		int32 BodyPokeThroughVertexCount = 0;

		bool bDetectedBifurcatedLowerGarment = false;
		bool bDetectedOpenVerticalFront = false;

		TArray<FOpticsVertexOffender> TopOffenders;
		FString DiagnosticStripPngPath;
		FString SummaryJson;
		FString SummaryLog;
	};

	/**
	 * Evaluates woven garment drape, two-sided sternum bridge tension (catching both vacuum-cleft shrink-wrap AND >1.03 outward
	 * convex bow), unbelted underbust drape-lip departure angle, stride-weighted inter-thigh curtain concavity, azimuthal
	 * gore-flute convexity, 120 Hz walk-cycle ribcage-relative breast-vs-bodice lateral slip, and optional cinch-belt waist
	 * hoop flushness/poke-through. Emits a pure-C++ 4-panel Polar Slice & Sagittal Cutaway PNG (Live GPU & -NullRHI).
	 */
	ADO_API FDrapeAndLayeringReport RunDrapeAndLayeringDataOptics(
		UPrimitiveComponent* BodyComponent,
		UPrimitiveComponent* GarmentComponent,
		UPrimitiveComponent* OptionalCinchBeltComponent = nullptr,
		UAnimSequenceBase* OptionalStrideAnimation = nullptr,
		const FDrapeAndLayeringConfig& Config = FDrapeAndLayeringConfig());
}

#endif // ADO_WITH_DRAPE_AND_LAYERING
