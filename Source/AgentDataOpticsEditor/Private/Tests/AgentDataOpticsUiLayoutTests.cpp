// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Calibration tests for the organization part of RunUmgWidgetDataOptics, on real widgets laid out without a GPU.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "ADO/ADO_UmgHud.h"
#include "AgentDataOpticsSubsystem.h"
#include "AgentDataOpticsUiLayoutCollector.h"

#include "Blueprint/UserWidget.h"
#include "Brushes/SlateColorBrush.h"
#include "Brushes/SlateNoResource.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/EditableTextBox.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/UniformGridPanel.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Editor.h"
#include "Engine/UserInterfaceSettings.h"
#include "Framework/Application/SlateApplication.h"
#include "Misc/App.h"
#include "Misc/Paths.h"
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

	// 7. Before and after a click: the details window opens, a count changes, and the list is the same.
	{
		FTestScreen S;
		UTextBlock* Gold = S.Make<UTextBlock>(TEXT("GoldText"));
		Gold->SetText(FText::FromString(TEXT("12")));
		S.Place(Gold, 40.0f, 40.0f);
		S.Place(S.Button(TEXT("Open details"), 20.0f), 40.0f, 100.0f);
		UTextBlock* Hint = S.Text(TEXT("Pick something"), 20.0f);
		S.Place(Hint, 40.0f, 200.0f);
		auto Save = [&](const TCHAR* Name)
		{
			return Sub->RunUmgWidgetDataOptics(S.Root.Get(), 1920, 1080, 0.005f, 3.0f, FPaths::AutomationTransientDir() / Name).Organization.JsonPath;
		};
		const FString Before = Save(TEXT("ado_ui_before.png"));
		const FADOUiCompareReport Same = Sub->CompareUmgWidgetDataOptics(Before, Save(TEXT("ado_ui_same.png")));
		TestTrue(FString::Printf(TEXT("The same screen has no changes: %s"), *Same.SummaryLog), Same.bValid && !Same.bChanged);

		Gold->SetText(FText::FromString(TEXT("15")));
		Hint->SetVisibility(ESlateVisibility::Collapsed);
		S.Place(S.Text(TEXT("Drill rig details"), 24.0f), 800.0f, 300.0f);
		const FADOUiCompareReport Diff = Sub->CompareUmgWidgetDataOptics(Before, Save(TEXT("ado_ui_after.png")));
		TestTrue(TEXT("The click changed something"), Diff.bValid && Diff.bChanged);
		TestTrue(FString::Printf(TEXT("Only the details appeared: %s"), *FString::Join(Diff.Appeared, TEXT("; "))), Diff.Appeared.Num() == 1 && Diff.Appeared[0].Contains(TEXT("Drill rig details")));
		TestTrue(FString::Printf(TEXT("Only the hint disappeared: %s"), *FString::Join(Diff.Disappeared, TEXT("; "))), Diff.Disappeared.Num() == 1 && Diff.Disappeared[0].Contains(TEXT("Pick something")));
		TestTrue(TEXT("The count's old and new text are given"), Diff.TextChanged.Num() == 1 && Diff.TextChanged[0].Contains(TEXT("GoldText")) && Diff.TextChanged[0].Contains(TEXT("15")));
		TestEqual(TEXT("Nothing moved"), Diff.Moved.Num(), 0);
		TestFalse(TEXT("An unreadable report is said to be one"), Sub->CompareUmgWidgetDataOptics(Before, TEXT("C:/no/such/file.json")).bValid);

		ADO_NS::FUiLayoutReport A, B;
		A.Widgets.Add({ TEXT("BuildScroll"), ADO_NS::EUiElementKind::Scroll, FString(), FBox2f(FVector2f(0, 0), FVector2f(100, 100)), 0.0f, 900.0f });
		B.Widgets = A.Widgets;
		B.Widgets[0].ScrollOffset = 250.0f;
		const FADOUiCompareReport Scrolled = Sub->CompareUmgWidgetDataOptics(ADO_NS::SerializeUiLayoutReport(A), ADO_NS::SerializeUiLayoutReport(B));
		TestTrue(TEXT("Scrolling is reported with its position"), Scrolled.Scrolled.Num() == 1 && Scrolled.Scrolled[0].After == 250.0f && Scrolled.Scrolled[0].End == 900.0f);

		A.Widgets.Add({ TEXT("RowButton"), ADO_NS::EUiElementKind::Control, FString(), FBox2f(FVector2f(10, 60), FVector2f(90, 80)) });
		A.Widgets.Add({ TEXT("CloseButton"), ADO_NS::EUiElementKind::Control, FString(), FBox2f(FVector2f(300, 10), FVector2f(340, 30)) });
		B.Widgets.Add({ TEXT("RowButton"), ADO_NS::EUiElementKind::Control, FString(), FBox2f(FVector2f(10, 20), FVector2f(90, 40)) });
		B.Widgets.Add({ TEXT("CloseButton"), ADO_NS::EUiElementKind::Control, FString(), FBox2f(FVector2f(400, 10), FVector2f(440, 30)) });
		const FADOUiCompareReport Both = Sub->CompareUmgWidgetDataOptics(ADO_NS::SerializeUiLayoutReport(A), ADO_NS::SerializeUiLayoutReport(B));
		TestTrue(TEXT("Only what moved outside the scrolled list is listed"), Both.Moved.Num() == 1 && Both.Moved[0].Contains(TEXT("CloseButton")));

		A = B;
		A.Findings.AddDefaulted_GetRef().Code = TEXT("UI_CROWDED");
		TestTrue(TEXT("A fixed finding alone counts as a change"), Sub->CompareUmgWidgetDataOptics(ADO_NS::SerializeUiLayoutReport(A), ADO_NS::SerializeUiLayoutReport(B)).bChanged);
	}

	// 8. What a HUD covers: opaque panels count, bare text doesn't.
	{
		FTestScreen S;
		UBorder* Left = S.Make<UBorder>(TEXT("LeftPanel"));
		Left->SetBrushColor(FLinearColor(0.02f, 0.02f, 0.03f, 1.0f));
		S.Place(Left, 0.0f, 0.0f, 480.0f, 1080.0f);
		S.Place(S.Text(TEXT("Hull 100%"), 24.0f), 1000.0f, 500.0f);
		const TArray<ADO_NS::FHudPanel> Panels = ADO_NS::FindHudPanels(ADOUiLayout::Collect(S.Root->TakeWidget(), 1920, 1080, S.Dpi), 1920, 1080);
		TArray<FString> Names;
		TestEqual(TEXT("A quarter of the screen is covered"), ADO_NS::HudCoverShare(Panels, FBox2f(FVector2f::ZeroVector, FVector2f(1920, 1080)), &Names), 0.25f, 0.02f);
		TestTrue(TEXT("The panel is named"), Names.Num() == 1 && Names[0] == TEXT("LeftPanel"));
		TestEqual(TEXT("Half of an object across its edge is covered"), ADO_NS::HudCoverShare(Panels, FBox2f(FVector2f(430, 400), FVector2f(530, 500))), 0.5f, 0.03f);
		TestEqual(TEXT("Text alone covers nothing"), ADO_NS::HudCoverShare(Panels, FBox2f(FVector2f(1000, 500), FVector2f(1040, 520))), 0.0f);
		const ADO_NS::FHudPanel Twice[2] = { { TEXT("A"), FBox2f(FVector2f(0, 0), FVector2f(50, 100)) }, { TEXT("B"), FBox2f(FVector2f(0, 0), FVector2f(60, 100)) } };
		TestEqual(TEXT("Panels over each other count once"), ADO_NS::HudCoverShare(TArray<ADO_NS::FHudPanel>(Twice, 2), FBox2f(FVector2f(0, 0), FVector2f(100, 100)), &Names), 0.6f, 0.03f);
		TestTrue(TEXT("Only the outer one is named"), Names.Num() == 1 && Names[0] == TEXT("B"));
	}

	// 9. A long list needs no groups when a search box sits right above it, also in a menu that fills the screen.
	for (const bool bAbove : { false, true })
	{
		FTestScreen S;
		UScrollBox* Scroll = S.Make<UScrollBox>(TEXT("LongScroll"));
		for (int32 i = 0; i < 24; ++i) Scroll->AddChild(S.Button(FString::Printf(TEXT("%c part"), TEXT('A') + i), 20.0f));
		S.Place(Scroll, 200.0f, 200.0f, 500.0f, 700.0f);
		S.Place(S.Make<UEditableTextBox>(TEXT("SearchBox")), bAbove ? 200.0f : 1300.0f, bAbove ? 150.0f : 950.0f, 500.0f, 40.0f);
		const FADOUiOrganizationReport R = S.Judge(*Sub);
		TestEqual(FString::Printf(TEXT("List needs groups, search box above=%d: %s"), bAbove, *R.SummaryLog), Find(R, TEXT("UI_LIST_NEEDS_GROUPS")) != nullptr, !bAbove);
	}

	// 10. Rows of several lines that touch: fine when each row is a button with a background of its own.
	for (const bool bBacked : { false, true })
	{
		FTestScreen S;
		UVerticalBox* List = S.Make<UVerticalBox>(TEXT("TwoLineRows"));
		for (int32 i = 0; i < 8; ++i)
		{
			UVerticalBox* Lines = S.Make<UVerticalBox>();
			Lines->AddChildToVerticalBox(S.Text(FString::Printf(TEXT("%c module"), TEXT('A') + i), 20.0f));
			Lines->AddChildToVerticalBox(S.Text(FString::Printf(TEXT("Makes %d power"), i + 3), 20.0f));
			UButton* Row = S.Make<UButton>();
			FButtonStyle Style = Row->GetStyle();
			Style.Normal = bBacked ? FSlateBrush(FSlateColorBrush(FLinearColor(0.1f, 0.15f, 0.2f))) : FSlateBrush(FSlateNoResource());
			Style.NormalPadding = FMargin(0.0f);
			Row->SetStyle(Style);
			Row->SetContent(Lines);
			List->AddChildToVerticalBox(Row);
		}
		S.Place(List, 200.0f, 200.0f);
		const FADOUiOrganizationReport R = S.Judge(*Sub);
		TestEqual(FString::Printf(TEXT("Rows run together, own background=%d: %s"), bBacked, *R.SummaryLog), Find(R, TEXT("UI_ROWS_RUN_TOGETHER")) != nullptr, !bBacked);
	}

	// A small text beside a big name is on the name's line; two small lines beside it make two.
	for (const int32 SmallLines : { 1, 2 })
	{
		FTestScreen S;
		UVerticalBox* List = S.Make<UVerticalBox>(TEXT("MixedRows"));
		for (int32 i = 0; i < 8; ++i)
		{
			UVerticalBox* Details = S.Make<UVerticalBox>();
			for (int32 k = 0; k < SmallLines; ++k) Details->AddChildToVerticalBox(S.Text(FString::Printf(TEXT("Makes %d power"), i + k + 3), 14.0f));
			UHorizontalBox* Row = S.Make<UHorizontalBox>();
			Row->AddChildToHorizontalBox(S.Button(FString::Printf(TEXT("%c module"), TEXT('A') + i), 28.0f));
			Row->AddChildToHorizontalBox(Details);
			List->AddChildToVerticalBox(Row);
		}
		S.Place(List, 200.0f, 200.0f);
		const FADOUiOrganizationReport R = S.Judge(*Sub);
		if (TestEqual(FString::Printf(TEXT("List of mixed sizes found: %s"), *R.SummaryLog), R.Lists.Num(), 1))
		{
			TestEqual(TEXT("Lines per row with mixed sizes"), R.Lists[0].MedianLinesPerRow, static_cast<float>(SmallLines));
		}
	}

	// Amounts in a grid, as in a top bar, aren't a long list. The same number of buttons is.
	for (const bool bButtons : { false, true })
	{
		FTestScreen S;
		UVerticalBox* Bar = S.Make<UVerticalBox>();
		UUniformGridPanel* Grid = S.Make<UUniformGridPanel>(TEXT("AmountGrid"));
		for (int32 i = 0; i < 22; ++i)
		{
			const FString Words = FString::Printf(TEXT("Fe%c %d kg"), TEXT('a') + i, 60 + i);
			Grid->AddChildToUniformGrid(bButtons ? static_cast<UWidget*>(S.Button(Words, 20.0f)) : S.Text(Words, 20.0f), i / 11, i % 11);
		}
		Bar->AddChildToVerticalBox(Grid);
		S.Place(Bar, 50.0f, 20.0f);
		const FADOUiOrganizationReport R = S.Judge(*Sub);
		TestEqual(FString::Printf(TEXT("Grid needs groups, buttons=%d: %s"), bButtons, *R.SummaryLog), Find(R, TEXT("UI_LIST_NEEDS_GROUPS")) != nullptr, bButtons);
	}

	// A bold amount in every line of a tall grid isn't a heading, whatever its size: the grid still needs groups.
	for (const float BoldPx : { 20.0f, 44.0f })
	{
		FTestScreen S;
		UVerticalBox* Box = S.Make<UVerticalBox>();
		UUniformGridPanel* Grid = S.Make<UUniformGridPanel>(TEXT("TallGrid"));
		for (int32 i = 0; i < 42; ++i) Grid->AddChildToUniformGrid(S.Text(FString::Printf(TEXT("Fe%c %d kg"), TEXT('a') + i % 26, 60 + i), i % 3 == 1 ? BoldPx : 20.0f, i % 3 == 1), i / 3, i % 3);
		Box->AddChildToVerticalBox(Grid);
		S.Place(Box, 50.0f, 20.0f);
		const FADOUiOrganizationReport R = S.Judge(*Sub);
		TestNotNull(*FString::Printf(TEXT("A tall grid with bold cells of %.0f px needs groups: %s"), BoldPx, *R.SummaryLog), Find(R, TEXT("UI_LIST_NEEDS_GROUPS")));
	}

	// The same names again under another heading are set apart. Without the headings they are versions in a flat list.
	for (const bool bHeadings : { false, true })
	{
		FTestScreen S;
		UVerticalBox* List = S.Make<UVerticalBox>(TEXT("UnitRows"));
		for (const TCHAR* Version : { TEXT("Bootstrap"), TEXT("Standard") })
		{
			if (bHeadings) List->AddChildToVerticalBox(S.Text(Version, 26.0f, true));
			for (const TCHAR* Name : { TEXT("Miner"), TEXT("Hauler"), TEXT("Builder"), TEXT("Scout"), TEXT("Tug") })
			{
				List->AddChildToVerticalBox(S.Button(bHeadings ? FString(Name) : FString::Printf(TEXT("%s (%s)"), Name, Version), 20.0f));
			}
		}
		S.Place(List, 200.0f, 100.0f);
		const FADOUiOrganizationReport R = S.Judge(*Sub);
		TestEqual(FString::Printf(TEXT("Versions as rows, headings=%d: %s"), bHeadings, *R.SummaryLog), Find(R, TEXT("UI_VARIANTS_AS_ROWS")) != nullptr, !bHeadings);
	}

	// The crowding limit can be raised for a game that shows a lot by nature.
	for (const int32 MaxWords : { 150, 300 })
	{
		FTestScreen S;
		for (int32 i = 0; i < 20; ++i) S.Place(S.Text(TEXT("one two three four five six seven eight nine ten"), 20.0f), 100.0f + 900.0f * (i % 2), 60.0f + 90.0f * (i / 2));
		const FADOUiOrganizationReport R = Sub->RunUmgWidgetDataOptics(S.Root.Get(), 1920, 1080, 0.005f, 3.0f, TEXT(""), true, 18.0f, MaxWords).Organization;
		TestEqual(FString::Printf(TEXT("Crowded with a limit of %d words: %s"), MaxWords, *R.SummaryLog), Find(R, TEXT("UI_CROWDED")) != nullptr, MaxWords == 150);
	}

	// 11. An icon behind an open window isn't judged for contrast.
	{
		TArray<ADO_NS::FUiLayoutElement> Screen;
		auto Add = [&Screen](const TCHAR* Name, ADO_NS::EUiElementKind Kind, FVector2f Min, FVector2f Max)
		{
			ADO_NS::FUiLayoutElement& El = Screen.AddDefaulted_GetRef();
			El.Name = Name;
			El.Kind = Kind;
			El.bHasBacking = true;
			El.Rect = FBox2f(Min, Max);
			El.Clip = FBox2f(FVector2f::ZeroVector, FVector2f(1920.0f, 1080.0f));
		};
		Add(TEXT("HiddenIcon"), ADO_NS::EUiElementKind::Image, FVector2f(400, 400), FVector2f(440, 440));
		Add(TEXT("ShownIcon"), ADO_NS::EUiElementKind::Image, FVector2f(1400, 400), FVector2f(1440, 440));
		Add(TEXT("Window"), ADO_NS::EUiElementKind::Panel, FVector2f(300, 300), FVector2f(900, 900));
		const TArray<ADO_NS::FUmgHudRegion> Regions = ADO_NS::FindContrastRegions(Screen, 1920, 1080);
		TestFalse(TEXT("The covered icon is left out"), Regions.ContainsByPredicate([](const ADO_NS::FUmgHudRegion& R) { return R.WidgetName == TEXT("HiddenIcon"); }));
		TestTrue(TEXT("The one in view is judged"), Regions.ContainsByPredicate([](const ADO_NS::FUmgHudRegion& R) { return R.WidgetName == TEXT("ShownIcon"); }));
	}
	return true;
}

#endif // ADO_WITH_UMG_HUD
#endif // WITH_DEV_AUTOMATION_TESTS
