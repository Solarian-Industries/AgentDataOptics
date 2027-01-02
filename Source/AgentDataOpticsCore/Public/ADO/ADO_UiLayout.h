// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ UI organization optics (ZERO UHT macros).
// Reads a laid-out widget tree (rectangles, text, sizes) and names what makes a screen hard to use:
//   - small, cut-off or overlapping text
//   - long, hidden, wordy, ragged or repetitive lists, and how long an item takes to find
//   - crowding, too many text styles, near-miss alignment and a focus order that jumps around
// It measures causes of a bad UI. It can't tell whether the grouping makes sense or whether it looks good.

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_UmgHud.h"

#if ADO_WITH_UMG_HUD

namespace ADO_NS
{
	enum class EUiElementKind : uint8
	{
		Panel,
		Text,
		Control,
		TextInput,
		Image,
		Scroll
	};

	/** One laid-out widget. Parents come before their children, and the array is in paint order. */
	struct FUiLayoutElement
	{
		EUiElementKind Kind = EUiElementKind::Panel;
		/** Index of the parent element, or INDEX_NONE for a root. */
		int32 Parent = INDEX_NONE;
		FString Name;
		/** Pixels. For text, the area the glyphs cover rather than the slot they sit in. */
		FBox2f Rect = FBox2f(ForceInit);
		/** The part of the screen this element may draw in (every clipping ancestor combined). */
		FBox2f Clip = FBox2f(ForceInit);
		FString Text;
		/** Em height in pixels. */
		float TextPx = 0.0f;
		/** Pixels of width the text lacks, 0 when it fits or wraps. */
		float MissingWidthPx = 0.0f;
		bool bBold = false;
		/** Draws a mostly opaque background, so it hides what is under it and sets a row apart. */
		bool bHasBacking = false;
		bool bFocusable = false;
		/** Items in a virtualized list, which only lays out the rows on screen. 0 when not such a list. */
		int32 TotalItemCount = 0;
		/** For a scrolling list: how far it is scrolled and how far it can go, in its own units. */
		float ScrollOffset = 0.0f;
		float ScrollEnd = 0.0f;
	};

	/** A mostly opaque part of the HUD. */
	struct FHudPanel
	{
		FString Name;
		FBox2f Rect = FBox2f(ForceInit);
	};

	/** A widget on screen, kept so that two reports can be compared. */
	struct FUiVisibleWidget
	{
		FString Name;
		EUiElementKind Kind = EUiElementKind::Panel;
		FString Text;
		FBox2f Rect = FBox2f(ForceInit);
		float ScrollOffset = 0.0f;
		float ScrollEnd = 0.0f;
	};

	enum class EUiFindingSeverity : uint8
	{
		Note = 1,
		Problem = 2,
		Serious = 3
	};

	struct FUiLayoutFinding
	{
		FString Code;
		EUiFindingSeverity Severity = EUiFindingSeverity::Note;
		FString WidgetName;
		/** Plain sentence: what is wrong, where, and by how much. */
		FString Message;
		float Measured = 0.0f;
		float Limit = 0.0f;
		FBox2f Rect = FBox2f(ForceInit);
	};

	/** One list, menu or grid of similar rows. */
	struct FUiListReport
	{
		FString WidgetName;
		FString FirstRowLabel;
		int32 RowCount = 0;
		int32 FullyVisibleRowCount = 0;
		int32 LongestRunWithoutHeading = 0;
		float ContentToViewRatio = 1.0f;
		float MedianDetailWordsPerRow = 0.0f;
		float MedianLinesPerRow = 1.0f;
		float DetailColumnSpreadPx = 0.0f;
		/** Lower bounds for a newcomer, for comparing versions. Not a stopwatch. */
		float AverageFindSeconds = 0.0f;
		float WorstFindSeconds = 0.0f;
		bool bHasFilter = false;
		FBox2f Rect = FBox2f(ForceInit);
	};

	struct FUiLayoutReport
	{
		bool bMeasured = false;
		/** Several problems at once. One or two problems are listed but don't set this. */
		bool bPoorlyOrganized = false;
		int32 SeriousCount = 0;
		int32 ProblemCount = 0;
		int32 NoteCount = 0;
		int32 VisibleWordCount = 0;
		int32 VisibleControlCount = 0;
		int32 DistinctTextSizeCount = 0;
		float SmallestTextPxAt1080p = 0.0f;
		float SmallTextWordRatio = 0.0f;
		TArray<FUiListReport> Lists;
		/** Worst first. */
		TArray<FUiLayoutFinding> Findings;
		/** Visible text, controls, images and scrolling lists. */
		TArray<FUiVisibleWidget> Widgets;
		FString SummaryLog;
	};

	struct FUiScrollChange
	{
		FString WidgetName;
		float Before = 0.0f;
		float After = 0.0f;
		float End = 0.0f;
	};

	struct FUiListChange
	{
		FString WidgetName;
		int32 RowsBefore = 0;
		int32 RowsAfter = 0;
		float AverageFindSecondsBefore = 0.0f;
		float AverageFindSecondsAfter = 0.0f;
	};

	/** What changed between two reports of a UI: before and after a click, or an older and a newer version. */
	struct FUiLayoutDiff
	{
		bool bValid = false;
		bool bChanged = false;
		/** "BuildButton "Drill rig"" for widgets that are only on one of the two screens. */
		TArray<FString> Appeared;
		TArray<FString> Disappeared;
		/** "GoldText: "12" then "15"" */
		TArray<FString> TextChanged;
		TArray<FString> Moved;
		TArray<FUiScrollChange> Scrolled;
		/** Lists on both screens, matched by name. */
		TArray<FUiListChange> Lists;
		TArray<FString> FixedFindings;
		TArray<FString> NewFindings;
		TArray<FString> RemainingFindings;
		int32 WordsBefore = 0;
		int32 WordsAfter = 0;
		FString SummaryLog;
	};

	/**
	 * Judges a laid-out UI. Pixel limits are scaled from a 1920x1080 screen.
	 * MinTextPxAt1080p follows Xbox Accessibility Guideline 101: 18 for PC, 26 for a console on a TV.
	 * Above MaxWordsOnScreen the screen counts as crowded, and as seriously crowded above 1.67 times that.
	 */
	ADO_API FUiLayoutReport RunUiLayoutOptics(
		const TArray<FUiLayoutElement>& Elements,
		int32 Width,
		int32 Height,
		float MinTextPxAt1080p = 18.0f,
		int32 MaxWordsOnScreen = 150);

	/** The parts of a HUD that hide what is behind them. Panels seen as covering the whole screen are included. */
	ADO_API TArray<FHudPanel> FindHudPanels(const TArray<FUiLayoutElement>& Elements, int32 Width, int32 Height);

	/** Share (0..1) of Rect behind any of the panels. OutPanels lists them, the one covering most first, without those inside another. */
	ADO_API float HudCoverShare(const TArray<FHudPanel>& Panels, const FBox2f& Rect, TArray<FString>* OutPanels = nullptr);

	/** Everything CompareUiLayoutReports needs, as JSON. */
	ADO_API FString SerializeUiLayoutReport(const FUiLayoutReport& Report);

	/** Each argument is JSON from SerializeUiLayoutReport, or the path of a file that holds it. */
	ADO_API FUiLayoutDiff CompareUiLayoutReports(const FString& BeforeJsonOrPath, const FString& AfterJsonOrPath);

	/** Where text and bare shapes (icons, buttons without a label) are on screen, for RunUmgHudBufferDataOptics. */
	ADO_API TArray<FUmgHudRegion> FindContrastRegions(const TArray<FUiLayoutElement>& Elements, int32 Width, int32 Height);

	/**
	 * Outlines each finding on a picture of the same size and numbers it by its place in Findings, from 1.
	 * Adds a key below the picture that says what each number means; InOutHeight returns the taller height.
	 */
	ADO_API void DrawUiLayoutFindings(TArray<FColor>& Pixels, int32 Width, int32& InOutHeight, const FUiLayoutReport& Report);
}

#endif // ADO_WITH_UMG_HUD
