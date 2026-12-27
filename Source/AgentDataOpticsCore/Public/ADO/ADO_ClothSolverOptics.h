// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Chaos Cloth Weight-Map / Tether Graph, Self-Fold Gash, Sub-Cloth Slip & Stride Suction Optics Lens
// (ZERO UHT macros, vendor-safe via ADO_NS / ADO_API).

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"

#ifndef ADO_WITH_CLOTH_SOLVER_OPTICS
	#define ADO_WITH_CLOTH_SOLVER_OPTICS 1
#endif

#if ADO_WITH_CLOTH_SOLVER_OPTICS

class UAnimSequenceBase;
class UObject;

namespace ADO_NS
{
	struct FClothSolverOpticsConfig
	{
		/** SkeletalMesh / ClothingAsset LOD index to audit (default 0). */
		int32 ActiveLOD = 0;

		/** Max allowed fraction (0..1) of torso/pelvis/skirt dynamic cloth particles anchored to arm/forearm/hand/calf/foot limbs before flagging CLOTH_TETHER_ANCHORED_TO_LIMB. */
		float MaxAllowedLimbTetherRatio = 0.05f;

		/** Max allowed fraction (0..1) of paired double-wall vertices with mismatched kinematic/dynamic pin states before flagging CLOTH_DOUBLE_WALL_PIN_DESYNC. */
		float MaxAllowedDoubleWallPinDesyncRatio = 0.05f;

		/** Max allowed collider friction coefficient reflected from ChaosClothConfig over dynamic tissue before flagging CLOTH_ZERO_SLACK_OVER_DYNAMIC_TISSUE (UE 5.9 UChaosClothConfig default is 0.80). */
		float MaxAllowedDynamicTissueFriction = 0.90f;

		/** Max allowed welded dihedral crease angle (deg) on dynamic outer cloth triangles before flagging CLOTH_SELF_FOLD_GASH_OR_HEM_CURL. */
		float MaxAllowedSelfFoldCreaseDeg = 135.0f;

		/** Minimum expected tangential slip ratio (0..1) of dynamic cloth relative to moving underlying body skin before flagging CLOTH_SUBCLOTH_SLIP_GLUED. */
		float MinExpectedSubClothSlipRatio = 0.10f;

		/** Base max allowed inter-thigh concavity (mm) behind the thigh-to-thigh chord (automatically scales up with live sagittal thigh split so wide strides never false-fire). */
		float MaxAllowedInterThighSuctionMm = 28.0f;

		/** Optional output path for a pure-C++ 4-panel orthographic diagnostic strip PNG (Pin/Tethers / Live Sim / Self-Fold Heatmap / Inter-Thigh Slice & Slip). */
		FString OptionalDiagnosticStripPngPath;

		/** Per-panel square pixel resolution for the diagnostic strip PNG (default 384). */
		int32 StripResolution = 384;
	};

	struct FClothSolverOffender
	{
		FString AssetOrSectionName;
		/** LIMB_TETHER, DOUBLE_WALL_PIN_DESYNC, ZERO_SLACK_TISSUE, SELF_FOLD_GASH, SUBCLOTH_SLIP_GLUED, or INTER_THIGH_SUCTION. */
		FString IssueType;
		FString BoneName;
		float SeverityValue = 0.0f;
		FVector LocationCm = FVector::ZeroVector;
		FString Detail;
	};

	struct FClothSolverOpticsReport
	{
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		bool bReadLiveClothSimData = false;
		FString TargetName;
		FString UnderlyingBodyName;
		/** Primary failure code (or NONE): CLOTH_SOLVER_INVALID_TARGET, CLOTH_SOLVER_NO_CLOTH_DATA, CLOTH_SOLVER_UNREADABLE_ANIMATION, CLOTH_TETHER_ANCHORED_TO_LIMB, CLOTH_DOUBLE_WALL_PIN_DESYNC, CLOTH_ZERO_SLACK_OVER_DYNAMIC_TISSUE, CLOTH_SELF_FOLD_GASH_OR_HEM_CURL, CLOTH_SUBCLOTH_SLIP_GLUED, CLOTH_STRIDE_INTER_THIGH_SUCTION. */
		FString FailureCode = TEXT("NONE");
		TArray<FString> FailureCodes;

		int32 EvaluatedLod = 0;
		int32 AuditedClothingAssetCount = 0;
		int32 SimVertexCount = 0;
		int32 KinematicVertexCount = 0;
		int32 DynamicVertexCount = 0;

		/** Tether anchor audit (catches torso/skirt dynamic particles anchored to arms/elbows/lower legs). */
		int32 AuditedTorsoSkirtTetherCount = 0;
		int32 LimbAnchoredTetherCount = 0;
		float LimbAnchoredTetherRatio = 0.0f;
		FString WorstLimbAnchorBoneName;

		/** Double-wall kinematic vs dynamic pin desync audit. */
		int32 PairedDoubleWallVertCount = 0;
		int32 DoubleWallPinDesyncCount = 0;
		float DoubleWallPinDesyncRatio = 0.0f;

		/** Reflected Chaos cloth config & zero-slack tissue audit (zero link dependency on ChaosCloth plugin!). */
		bool bReflectedChaosConfig = false;
		float ReflectedFrictionCoefficient = -1.0f;
		float ReflectedCollisionThicknessCm = -1.0f;
		float ReflectedTetherScaleLow = -1.0f;
		float ReflectedTetherStiffnessLow = -1.0f;
		float ReflectedFlatnessRatioLow = -1.0f;
		int32 ZeroSlackDynamicTissueVertCount = 0;

		/** Live simulated/VRAM outer-shell self-fold gash & rolled-hem curl audit. */
		float WorstSelfFoldCreaseDeg = 0.0f;
		int32 SelfFoldGashEdgeCount = 0;

		/** Decoupled body-vs-cloth tangential slip ratio (measured when OptionalUnderlyingBodyComponent moves vs rest). */
		bool bMeasuredSubClothSlip = false;
		float MedianBodyTangentialDispCm = 0.0f;
		float SubClothTangentialSlipRatio = 1.0f;

		/** Stride-coplanar inter-thigh concavity/suction audit (attenuated by live sagittal thigh split). */
		bool bMeasuredInterThighSuction = false;
		float LiveSagittalThighSplitCm = 0.0f;
		float AllowedInterThighSuctionMm = 28.0f;
		float WorstInterThighSuctionMm = 0.0f;
		int32 InterThighSuctionVertCount = 0;

		TArray<FClothSolverOffender> TopOffenders;
		FString DiagnosticStripPngPath;
		FString SummaryJson;
		FString SummaryLog;
	};

	/**
	 * Audits compiled UClothingAssetCommon weight maps, Geodesic/Euclidean tether anchor graphs, reflected Chaos Cloth
	 * config parameters (Friction, TetherScale, FlatnessRatio, Backstop/AnimDrive over dynamic tissue), AND live
	 * simulated cloth geometry (USkeletalMeshComponent::GetCurrentClothingData_AnyThread() in verified Component Space
	 * or GPU VRAM fallback) for self-fold gashes/rolled-hem curls, glued sub-cloth tangential slip, and stride-coplanar
	 * inter-thigh vacuum suction. Zero link dependency on the ChaosCloth plugin; runs in both Live GPU and -NullRHI.
	 */
	ADO_API FClothSolverOpticsReport AuditClothSolverAndSubClothSlip(
		UObject* TargetClothMeshOrComponent,
		UObject* OptionalUnderlyingBodyComponent = nullptr,
		UAnimSequenceBase* OptionalAnimationAsset = nullptr,
		const FClothSolverOpticsConfig& Config = FClothSolverOpticsConfig());
}

#endif // ADO_WITH_CLOTH_SOLVER_OPTICS
