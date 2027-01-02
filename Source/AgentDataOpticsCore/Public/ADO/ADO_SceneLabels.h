// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ check of text placed in the 3D world (ZERO UHT macros): is each label readable from the camera, over a few
// seconds of play? Also says what the HUD covers. Needs the umg_hud slice for HUD panels and the marked-up picture.

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_UiLayout.h"
#include "Templates/Function.h"

#ifndef ADO_WITH_SCENE_LABELS
	#define ADO_WITH_SCENE_LABELS 1
#endif

#if ADO_WITH_SCENE_LABELS && ADO_WITH_UMG_HUD

class AActor;
class UPrimitiveComponent;
class UWorld;

namespace ADO_NS
{
	/** A perspective view. FovDeg is horizontal. */
	struct FLabelView
	{
		FVector Location = FVector::ZeroVector;
		FRotator Rotation = FRotator::ZeroRotator;
		float FovDeg = 90.0f;
		FIntPoint Size = FIntPoint(1920, 1080);

		/** @return false when the point is behind the camera. */
		bool Project(const FVector& World, FVector2f& OutPixel) const;
		/** The part of the screen a world box covers, not yet cut off at the screen's edge. Invalid when all of it is behind the camera. */
		FBox2f ProjectBox(const FBox& LocalBox, const FTransform& ToWorld) const;
	};

	/** The view the local player has now. @return false without a local player or a game window. */
	ADO_API bool GetPlayerView(UWorld* World, FLabelView& OutView);

	/** The view from an actor: its camera component if it has one, 1080 pixels high. */
	ADO_API FLabelView GetActorView(AActor& Actor);

	struct FSceneLabelInput
	{
		TWeakObjectPtr<UPrimitiveComponent> Component;
		FString ActorLabel;
		FString Text;
		/** Height of the smallest letters' em square, in world cm. */
		float TextHeightCm = 0.0f;
		/** For a label with a panel of its own: where its texts are, in the component's space. Each is judged against the panel around it. */
		TArray<FBox> TextBoxes;
		/** Off for a curved panel: its texts can't be placed, and its edge against the world says nothing about them. */
		bool bMeasureContrast = true;
	};

	struct FSceneLabelConfig
	{
		/** Play time covered by the samples. 0 judges the current moment only. Ignored when the world isn't playing. */
		float SampleSeconds = 3.0f;
		int32 SampleCount = 8;
		float MinTextPxAt1080p = 18.0f;
		float MinContrast = 3.0f;
		float MaxHiddenShare = 0.25f;
		float MaxOverlapShare = 0.15f;
		float MaxHudCoveredShare = 0.25f;
		/** Looks from this actor, wherever it is at each sample, instead of from the player. Required when the world isn't playing. */
		TWeakObjectPtr<AActor> Camera;
		/** The HUD in front of the player at the time of the call, in pixels of a window of the given size. Not used with Camera. */
		TFunction<TArray<FHudPanel>(FIntPoint)> GetHudPanels;
		FString OptionalPngPath;
	};

	/** One label at its worst over the samples. Shares are 0..1. */
	struct FSceneLabelResult
	{
		FString ActorLabel;
		FString ComponentName;
		FString Text;
		/** Samples in which most of it was on screen. The values below only cover those. */
		int32 OnScreenSamples = 0;
		float SmallestTextPxAt1080p = 0.0f;
		/** False when no picture could be taken, or no letters were drawn. */
		bool bContrastMeasured = false;
		/** What all but a fifth of its letters reach, at the worst sample. */
		float LowestContrast = 0.0f;
		/** Largest share of its letters under the contrast limit. */
		float MostDimShare = 0.0f;
		float MostHiddenShare = 0.0f;
		/** Share of the on-screen samples in which too much of it was hidden. */
		float HiddenSampleShare = 0.0f;
		FString HiddenBy;
		float MostOverlapShare = 0.0f;
		FString OverlapsWith;
		float MostHudCoveredShare = 0.0f;
		FString HudPanel;
		TArray<FString> FailureCodes;
	};

	struct FSceneLabelReport
	{
		bool bPassed = false;
		bool bPictureMeasured = false;
		FString FailureCode;
		TArray<FString> FailureCodes;
		int32 SampleCount = 0;
		FIntPoint ViewSize = FIntPoint::ZeroValue;
		/** Failing labels first. */
		TArray<FSceneLabelResult> Labels;
		FString PngPath;
		FString SummaryLog;
	};

	ADO_API FSceneLabelReport RunSceneLabelOptics(
		UWorld* World,
		const TArray<FSceneLabelInput>& Labels,
		const FSceneLabelConfig& Config = FSceneLabelConfig());

	struct FHudCoveredActor
	{
		FString ActorLabel;
		bool bOnScreen = false;
		/** Share of the actor's box on screen that is behind HUD panels. */
		float CoveredShare = 0.0f;
		/** Panels in front of it, the one covering most first. */
		TArray<FString> Panels;
		FBox2f Rect = FBox2f(ForceInit);
	};

	/** Which actors sit behind HUD panels in this view. Goes by each actor's box, not its exact outline. */
	ADO_API TArray<FHudCoveredActor> FindActorsBehindHud(const TArray<AActor*>& Actors, const TArray<FHudPanel>& HudPanels, const FLabelView& View);
}

#endif // ADO_WITH_SCENE_LABELS && ADO_WITH_UMG_HUD
