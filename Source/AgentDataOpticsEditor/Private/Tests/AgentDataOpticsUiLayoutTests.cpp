// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Calibration tests for the organization part of RunUmgWidgetDataOptics, on real widgets laid out without a GPU.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "ADO/ADO_UmgHud.h"
#include "AgentDataOpticsSubsystem.h"

#include "Blueprint/UserWidget.h"
#include "Brushes/SlateColorBrush.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Editor.h"
#include "Engine/UserInterfaceSettings.h"
#include "Framework/Application/SlateApplication.h"
#include "Misc/App.h"
#include "RHI.h"
#include "UObject/StrongObjectPtr.h"

#if ADO_WITH_UMG_HUD

namespace
{
	/** Builds throwaway widgets under one canvas that keeps them alive. Font sizes are em pixels at 1080p. */
	struct FTestScreen
	{
		TStrongObjectPtr<UCanvasPanel> Root;
		float Dpi = 1.0f;

		FTestScreen()
			: Root(NewObject<UCanvasPanel>(GetTransientPackage(), NAME_None, RF_Transient))
		{
			Dpi = FMath::Max(0.1f, GetDefault<UUserInterfaceSettings>()->GetDPIScaleBasedOnSize(FIntPoint(1920, 1080)));
		}

		template<class T>
		T* Make(const TCHAR* Name = nullptr)
		{
			return NewObject<T>(Root.Get(), Name ? FName(Name) : NAME_None, RF_Transient);
		}

		UTextBlock* Text(const FString& Value, float Px, bool bBold = false, bool bWrap = false)
		{
			UTextBlock* Block = Make<UTextBlock>();
			Block->SetText(FText::FromString(Value));
			FSlateFontInfo Font = Block->GetFont();
			Font.Size = Px * 72.0f / 96.0f / Dpi;
			Font.TypefaceFontName = bBold ? TEXT("Bold") : TEXT("Regular");
			Block->SetFont(Font);
			Block->SetAutoWrapText(bWrap);
			return Block;
		}

		UButton* Button(const FString& Label, float Px, bool bBold = false)
		{
			UButton* B = Make<UButton>();
			B->SetContent(Text(Label, Px, bBold));
			return B;
		}

		void Place(UWidget* Widget, float X, float Y, float W = 0.0f, float H = 0.0f)
		{
			UCanvasPanelSlot* CanvasSlot = Root->AddChildToCanvas(Widget);
			CanvasSlot->SetPosition(FVector2D(X, Y) / Dpi);
			if (W > 0.0f) CanvasSlot->SetSize(FVector2D(W, H) / Dpi);
			else CanvasSlot->SetAutoSize(true);
		}

		FADOUiOrganizationReport Judge(UAgentDataOpticsSubsystem& Sub)
		{
			return Sub.RunUmgWidgetDataOptics(Root.Get(), 1920, 1080).Organization;
		}
	};

	const FADOUiFinding* Find(const FADOUiOrganizationReport& Report, const TCHAR* Code)
	{
		return Report.Findings.FindByPredicate([Code](const FADOUiFinding& F) { return F.Code == Code; });
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FADOUiOrganizationTest,
	"AgentDataOptics.UmgHud.Organization",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FADOUiOrganizationTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	if (!TestNotNull(TEXT("AgentDataOpticsSubsystem available"), Sub)) return false;
	if (!FSlateApplication::IsInitialized() || !FSlateApplication::Get().GetRenderer())
	{
		AddInfo(TEXT("Skipped: no Slate application in this run."));
		return true;
	}

	// 1. A build menu done well: a title, three groups of four, one short cost each, in a column.
	{
		FTestScreen S;
		UVerticalBox* List = S.Make<UVerticalBox>(TEXT("GoodList"));
		const TCHAR* Groups[3] = { TEXT("Power"), TEXT("Mining"), TEXT("Storage") };
		const TCHAR* Names[12] = { TEXT("Solar array"), TEXT("Reactor"), TEXT("Battery bank"), TEXT("Radiator"),
			TEXT("Drill rig"), TEXT("Ore sorter"), TEXT("Hauler bay"), TEXT("Smelter"),
			TEXT("Depot"), TEXT("Tank farm"), TEXT("Cold vault"), TEXT("Cargo mast") };
		for (int32 i = 0; i < 12; ++i)
		{
			if (i % 4 == 0) List->AddChildToVerticalBox(S.Text(Groups[i / 4], 22.0f, true))->SetPadding(FMargin(0.0f, 14.0f, 0.0f, 4.0f));
			UHorizontalBox* Row = S.Make<UHorizontalBox>();
			USizeBox* NameColumn = S.Make<USizeBox>();
			NameColumn->SetWidthOverride(240.0f);
			NameColumn->AddChild(S.Button(Names[i], 18.0f));
			Row->AddChildToHorizontalBox(NameColumn);
			Row->AddChildToHorizontalBox(S.Text(TEXT("200 Fe"), 18.0f));
			List->AddChildToVerticalBox(Row)->SetPadding(FMargin(0.0f, 3.0f));
		}
		S.Place(S.Text(TEXT("Build"), 32.0f, true), 60.0f, 40.0f);
		S.Place(List, 60.0f, 100.0f);
		const FADOUiOrganizationReport R = S.Judge(*Sub);
		TestTrue(TEXT("Good menu is measured"), R.bMeasured);
		TestFalse(FString::Printf(TEXT("Good menu isn't called poorly organized: %s"), *R.SummaryLog), R.bPoorlyOrganized);
		TestEqual(FString::Printf(TEXT("Good menu has no problems: %s"), *R.SummaryLog), R.SeriousCount + R.ProblemCount, 0);
		if (TestEqual(TEXT("Good menu has one list"), R.Lists.Num(), 1))
		{
			TestEqual(TEXT("Good menu rows, headings left out"), R.Lists[0].RowCount, 12);
			TestEqual(TEXT("Good menu longest group"), R.Lists[0].LongestRunWithoutHeading, 4);
		}
	}

	// 2. The same kind of menu done badly: 24 rows with no groups in a short window, tiny text, each cost given twice.
	{
		FTestScreen S;
		UScrollBox* Scroll = S.Make<UScrollBox>(TEXT("BadScroll"));
		for (int32 i = 0; i < 24; ++i)
		{
			UHorizontalBox* Row = S.Make<UHorizontalBox>();
			// Short and long names in turn, also among the few rows on screen.
			const FString Base = (i / 2) % 2 ? TEXT("Structural frame piece ") : TEXT("Dock ");
			Row->AddChildToHorizontalBox(S.Button(FString::Printf(TEXT("Place: %s%d (%s)"), *Base, i / 2, i % 2 ? TEXT("standard") : TEXT("bootstrap")), 12.0f, true));
			UVerticalBox* Info = S.Make<UVerticalBox>();
			Info->AddChildToVerticalBox(S.Text(TEXT("330 kg Al, 120 kg Mg, 110 kg C, 90 kg Fe, 80 kg Ti, 20 kg O, 12 kg H, 8 kg N"), 12.0f, false, true));
			Info->AddChildToVerticalBox(S.Text(TEXT("Need: 330 kg Al, 120 kg Mg, 80 kg Ti, 8 kg N, locked until you build a refinery"), 12.0f, true, true));
			Row->AddChildToHorizontalBox(Info)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
			Scroll->AddChild(Row);
		}
		S.Place(Scroll, 1300.0f, 700.0f, 560.0f, 300.0f);
		S.Place(S.Text(TEXT("H 68 kg C 500 kg N 0 kg O 498 kg Mg 0 kg Al 0 kg Si 510 kg Ti 0 kg Fe 2100 kg"), 13.0f), 260.0f, 20.0f);
		const FADOUiOrganizationReport R = S.Judge(*Sub);
		TestTrue(FString::Printf(TEXT("Bad menu is called poorly organized: %s"), *R.SummaryLog), R.bPoorlyOrganized);
		for (const TCHAR* Code : { TEXT("UI_TEXT_TOO_SMALL"), TEXT("UI_LIST_NEEDS_GROUPS"), TEXT("UI_LIST_MOSTLY_HIDDEN"), TEXT("UI_ROWS_TOO_WORDY"),
			TEXT("UI_RAGGED_COLUMNS"), TEXT("UI_ROW_REPEATS_ITSELF"), TEXT("UI_ROWS_RUN_TOGETHER"), TEXT("UI_SAME_FIRST_WORD"), TEXT("UI_VARIANTS_AS_ROWS"),
			TEXT("UI_NUMBERS_PACKED_IN_TEXT") })
		{
			TestNotNull(FString::Printf(TEXT("Bad menu reports %s: %s"), Code, *R.SummaryLog), Find(R, Code));
		}
		if (const FADOUiFinding* Groups = Find(R, TEXT("UI_LIST_NEEDS_GROUPS")))
		{
			TestEqual(TEXT("The finding names the widget"), Groups->WidgetName, FString(TEXT("BadScroll")));
		}
		if (TestEqual(TEXT("Bad menu has one list"), R.Lists.Num(), 1))
		{
			TestEqual(TEXT("Rows out of view still count"), R.Lists[0].RowCount, 24);
			TestTrue(TEXT("Finding an item takes longer than the good menu's"), R.Lists[0].WorstFindSeconds > 5.0f);
		}
	}

	// 3. Overlapping and cut-off text, and text hidden behind an open window.
	{
		FTestScreen S;
		S.Place(S.Text(TEXT("Shield generator"), 20.0f), 200.0f, 200.0f);
		S.Place(S.Text(TEXT("Power low"), 20.0f), 210.0f, 205.0f);
		S.Place(S.Text(TEXT("A label far too long for its box"), 20.0f), 200.0f, 400.0f, 90.0f, 30.0f);
		S.Place(S.Text(TEXT("Hidden one"), 20.0f), 900.0f, 500.0f);
		S.Place(S.Text(TEXT("Hidden two"), 20.0f), 905.0f, 502.0f);
		UBorder* Window = S.Make<UBorder>();
		Window->SetBrushColor(FLinearColor(0.02f, 0.02f, 0.03f, 1.0f));
		S.Place(Window, 800.0f, 400.0f, 500.0f, 300.0f);
		const FADOUiOrganizationReport R = S.Judge(*Sub);
		const FADOUiFinding* Overlap = Find(R, TEXT("UI_TEXT_OVERLAPS"));
		if (TestNotNull(FString::Printf(TEXT("Overlapping text is reported: %s"), *R.SummaryLog), Overlap))
		{
			TestEqual(TEXT("Text behind a window isn't counted as overlapping"), Overlap->Measured, 1.0f);
		}
		const FADOUiFinding* Cut = Find(R, TEXT("UI_TEXT_CUT_OFF"));
		if (TestNotNull(TEXT("Cut-off text is reported"), Cut)) TestEqual(TEXT("Only one text is cut off"), Cut->Measured, 1.0f);
		TestFalse(TEXT("Two faults alone don't fail the screen"), R.bPoorlyOrganized);
	}

	// 4. Focus order: down two columns is fine, zigzagging up and down isn't.
	for (const bool bJumpy : { false, true })
	{
		FTestScreen S;
		const int32 Jumpy[8] = { 0, 3, 1, 2, 0, 3, 1, 2 };
		for (int32 i = 0; i < 8; ++i)
		{
			const int32 Row = bJumpy ? Jumpy[i] : i % 4;
			S.Place(S.Button(FString::Printf(TEXT("Option %c"), TEXT('A') + i), 20.0f), 200.0f + 300.0f * (i / 4), 200.0f + 80.0f * Row);
		}
		const FADOUiOrganizationReport R = S.Judge(*Sub);
		TestEqual(FString::Printf(TEXT("Focus order, jumpy=%d: %s"), bJumpy, *R.SummaryLog), Find(R, TEXT("UI_FOCUS_ORDER_JUMPS")) != nullptr, bJumpy);
	}

	// 5. Contrast: a dark button on a dark panel is fine when its label reads well, and dim text is found by name.
	if (!GUsingNullRHI && FApp::CanEverRender())
	{
		for (const bool bDimText : { false, true })
		{
			FTestScreen S;
			UBorder* Panel = S.Make<UBorder>();
			Panel->SetBrushColor(FLinearColor(0.022f, 0.036f, 0.068f));
			S.Place(Panel, 200.0f, 200.0f, 600.0f, 300.0f);
			UButton* Button = S.Button(TEXT("Build the refinery"), 24.0f, true);
			FButtonStyle Style = Button->GetStyle();
			Style.Normal = FSlateColorBrush(FLinearColor(0.075f, 0.115f, 0.185f));
			Button->SetStyle(Style);
			UTextBlock* Label = CastChecked<UTextBlock>(Button->GetContent());
			Label->SetColorAndOpacity(FSlateColor(bDimText ? FLinearColor(0.14f, 0.19f, 0.28f) : FLinearColor(0.9f, 0.92f, 0.95f)));
			S.Place(Button, 300.0f, 300.0f);
			// A label without letters is still a label, and a neighbour's edge in the gap above a text isn't the text.
			UButton* Minus = S.Button(TEXT("-"), 24.0f, true);
			Minus->SetStyle(Style);
			S.Place(Minus, 700.0f, 300.0f);
			const FADOUmgHudOpticsReport R = Sub->RunUmgWidgetDataOptics(S.Root.Get(), 1920, 1080);
			TestEqual(FString::Printf(TEXT("Low text contrast, dim=%d: %s"), bDimText, *R.SummaryLog), R.bDetectedLowInternalTextContrast, bDimText);
			TestFalse(TEXT("A labelled button's fill isn't judged as a shape"), R.bDetectedLowShapeContrast);
			if (bDimText && TestTrue(TEXT("The dim text has a spot"), R.LowContrastSpots.Num() > 0))
			{
				TestTrue(TEXT("The spot names the text"), R.LowContrastSpots[0].bIsText && R.LowContrastSpots[0].WidgetName.Contains(TEXT("Build the refinery")));
			}
		}
	}

	// 6. Switched off
	{
		FTestScreen S;
		S.Place(S.Text(TEXT("Tiny"), 8.0f), 10.0f, 10.0f);
		TestFalse(TEXT("bCheckOrganization=false leaves it out"),
			Sub->RunUmgWidgetDataOptics(S.Root.Get(), 1920, 1080, 0.005f, 3.0f, TEXT(""), false).Organization.bMeasured);
	}
	return true;
}

#endif // ADO_WITH_UMG_HUD
#endif // WITH_DEV_AUTOMATION_TESTS
