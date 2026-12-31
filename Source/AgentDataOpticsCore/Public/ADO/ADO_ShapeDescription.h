// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Describes what a set of morph targets does to a surface, in numbers and short sentences, without rendering anything.
// Reads the rest pose and the morph data from the asset, so no component, pose or world state is touched.
// (ZERO UHT macros, ZERO extra UE plugin dependencies, vendor-safe via ADO_NS / ADO_API.)

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_MorphologyOptics.h"

#if ADO_WITH_MORPHOLOGY_OPTICS

class UObject;

namespace ADO_NS
{
	struct FShapeDescriptionConfig
	{
		/** Morph targets in growth order, e.g. "Small,Medium,Large". "Name:0.5" applies half of one, "A+B" or "A:0.5+B:0.5" blends. */
		FString OrderedMorphTiersCsv;

		/** Morph (same syntax) that gives the surface the shape grows out of. Empty = the mesh without morphs. For the skin between a pair it should be the shape without the forms, not a smaller size. */
		FString ReferenceMorph;

		/** Optional surface details that should sit on top of the form, one for each region: "x y z; x y z" in component space (cm), or bone names separated by ";". Snapped to the nearest vertex. */
		FString MarkerPoints;

		/** Optional mesh with the same vertices to take the reference surface from, e.g. the body before a rework. */
		UObject* OptionalReferenceMesh = nullptr;

		/** Optional earlier version with the same vertices and morph names. Its shapes are measured the same way and the changes are listed. */
		UObject* OptionalEarlierMesh = nullptr;

		int32 ActiveLOD = 0;
	};

	/** The measured numbers of one region ("left", "right" or "middle") at one size. Offsets are from the marker, or from the highest point without one; + is outward or up. */
	struct FShapeRegionSample
	{
		FString TierLabel;
		FString Side;
		float VolumeMl = 0.0f;
		float DepthCm = 0.0f;
		float InnerReachCm = 0.0f;
		float OuterReachCm = 0.0f;
		float UpperReachCm = 0.0f;
		float LowerReachCm = 0.0f;
		float OuterVolumeShare = 0.0f;
		float UpperVolumeShare = 0.0f;
		float FacingOutwardDeg = 0.0f;
		float TopOffsetOutCm = 0.0f;
		float TopOffsetUpCm = 0.0f;
		float FrontHalfOffsetOutCm = 0.0f;
		float FrontHalfOffsetUpCm = 0.0f;
		float LowerFoldDeg = 0.0f;
		/** How far the lowest point of the form lies below the fold it hides; 0 when it does not hang. */
		float HangCm = 0.0f;
		/** Height and width, seen from the front, of the part that stands out more than half the full depth. */
		float RaisedHeightCm = 0.0f;
		float RaisedWidthCm = 0.0f;
		/** Sharpest outward turn over 1 cm that the morph adds to skin in view. */
		float SharpBendDeg = 0.0f;
		/** The same inward, away from the fold under the form. */
		float CreaseDeg = 0.0f;
		/** Mesh faces turned over against the skin around them, away from that fold. */
		int32 FoldedFaces = 0;
		/** True when a fold was found below the form. Without one the next five are 0 and mean nothing. */
		bool bHasFold = false;
		/** Height of the fold at its inner and outer end against its middle; below 0 it drops toward that end. */
		float FoldInnerEndCm = 0.0f;
		float FoldOuterEndCm = 0.0f;
		/** How far the fold falls to its inner end from the highest place on the way there. */
		float FoldInnerDropCm = 0.0f;
		/** The opening behind a hanging part: how high it reaches above the lowest skin, and its usual width halfway up. */
		float ChannelDepthCm = 0.0f;
		float ChannelGapMm = 0.0f;
		/** True for a pair with folds: then BridgeCm is how far the skin between the two stands off the reference, level with the folds. */
		bool bHasBridge = false;
		float BridgeCm = 0.0f;
		float EdgeSlopeDeg = 0.0f;
		float InnerLedgeShare = 0.0f;
		TArray<FString> Sentences;
	};

	struct FShapeNote
	{
		/** SHAPE_EDGE_OUTLINE, SHAPE_INNER_LEDGE, SHAPE_MARKER_OFF_TOP, SHAPE_MASS_OFF_MARKER, SHAPE_SECOND_CORNER, SHAPE_RIDGE, SHAPE_HOLLOW, SHAPE_LOCAL_BUMP, SHAPE_STRAIGHT_EDGE, SHAPE_SECOND_LEVEL, SHAPE_TALL, SHAPE_SHARP_BEND, SHAPE_BRIDGE, SHAPE_FOLD_WRAP, SHAPE_SHARP_CREASE, SHAPE_FOLDED_SKIN or SHAPE_GROWTH_OUT_OF_ORDER. */
		FString Code;
		FString TierLabel;
		FString Side;
		FString Text;
	};

	struct FShapeDescriptionReport
	{
		/** True when the shape could be measured. Notes never make it false: they say where to look, not what is acceptable. */
		bool bPassed = false;
		FString TargetName;
		/** SHAPE_INVALID_TARGET, SHAPE_NO_TIERS, SHAPE_TOPOLOGY_MISMATCH, SHAPE_MARKER_NOT_FOUND, SHAPE_NOTHING_MOVES, or NONE. */
		FString FailureCode = TEXT("NONE");
		TArray<FShapeRegionSample> Regions;
		TArray<FShapeNote> Notes;
		TArray<FString> Growth;
		TArray<FString> ChangesFromEarlier;
		/** Everything above as readable text. */
		FString Description;
		FString SummaryJson;
		FString SummaryLog;
	};

	ADO_API FShapeDescriptionReport DescribeMorphShape(UObject* TargetMeshOrComponent, const FShapeDescriptionConfig& Config);
}

#endif // ADO_WITH_MORPHOLOGY_OPTICS
