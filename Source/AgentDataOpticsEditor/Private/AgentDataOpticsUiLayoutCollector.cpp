// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "AgentDataOpticsUiLayoutCollector.h"

#if ADO_WITH_UMG_HUD

#include "Blueprint/UserWidget.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/CheckBox.h"
#include "Components/ComboBox.h"
#include "Components/ComboBoxKey.h"
#include "Components/ComboBoxString.h"
#include "Components/EditableText.h"
#include "Components/EditableTextBox.h"
#include "Components/Image.h"
#include "Components/ListView.h"
#include "Components/ListViewBase.h"
#include "Components/MultiLineEditableText.h"
#include "Components/MultiLineEditableTextBox.h"
#include "Components/RichTextBlock.h"
#include "Components/ScrollBox.h"
#include "Components/Slider.h"
#include "Components/SpinBox.h"
#include "Components/TextWidgetTypes.h"
#include "Fonts/SlateFontInfo.h"
#include "Input/HittestGrid.h"
#include "Layout/ArrangedChildren.h"
#include "Misc/App.h"
#include "Rendering/DrawElements.h"
#include "Types/ReflectionMetadata.h"
#include "UObject/UnrealType.h"
#include "Widgets/SVirtualWindow.h"
#include "Widgets/Text/SRichTextBlock.h"
#include "Widgets/Text/STextBlock.h"

namespace ADOUiLayout
{
	namespace
	{
		using ADO_NS::EUiElementKind;
		using ADO_NS::FUiLayoutElement;

		UWidget* SourceWidget(const SWidget& Slate)
		{
			const TSharedPtr<FReflectionMetaData> Meta = Slate.GetMetaData<FReflectionMetaData>();
			return Meta.IsValid() ? Cast<UWidget>(Meta->SourceObject.Get()) : nullptr;
		}

		bool IsSolid(const FSlateBrush& Brush, float ExtraAlpha = 1.0f)
		{
			return Brush.GetDrawType() != ESlateBrushDrawType::NoDrawType
				&& Brush.GetDrawType() != ESlateBrushDrawType::Border
				&& Brush.TintColor.GetSpecifiedColor().A * ExtraAlpha >= 0.5f;
		}

		class FCollector
		{
		public:
			TArray<FUiLayoutElement> Elements;

			void Walk(const SWidget& Slate, const FGeometry& Geometry, int32 Parent, FBox2f Clip, UWidget* Nearest)
			{
				if (Slate.GetRenderOpacity() < 0.05f) return;
				UWidget* Widget = SourceWidget(Slate);
				if (Widget) Nearest = Widget;

				const FSlateRect Bounds = Geometry.GetRenderBoundingRect();
				const FBox2f Rect(FVector2f(Bounds.Left, Bounds.Top), FVector2f(Bounds.Right, Bounds.Bottom));
				const FName Type = Slate.GetType();
				static const FName TextType(TEXT("STextBlock"));
				static const FName RichTextType(TEXT("SRichTextBlock"));

				int32 Index = Parent;
				if (Type == TextType || Type == RichTextType)
				{
					Index = AddText(Slate, Geometry, Parent, Clip, Rect, Nearest, Type == RichTextType);
				}
				else if (Widget)
				{
					Index = AddWidget(*Widget, Parent, Clip, Rect);
				}

				const bool bScroll = Index != INDEX_NONE && Index != Parent && Elements[Index].Kind == EUiElementKind::Scroll;
				if (bScroll || (Slate.GetClipping() != EWidgetClipping::Inherit && Slate.GetClipping() != EWidgetClipping::OnDemand))
				{
					const FBox2f Inside = Clip.Overlap(Rect);
					Clip = Inside.bIsValid ? Inside : FBox2f(Clip.Min, Clip.Min);
				}

				FArrangedChildren Arranged(EVisibility::Visible);
				Slate.ArrangeChildren(Geometry, Arranged);
				for (int32 i = 0; i < Arranged.Num(); ++i)
				{
					Walk(*Arranged[i].Widget, Arranged[i].Geometry, Index, Clip, Nearest);
				}
			}

		private:
			TMap<const UUserWidget*, TMap<const UObject*, FString>> VariableNames;

			/** "BuildListBox" rather than "VerticalBox_12", when the owning widget keeps it in a variable. */
			FString NameOf(const UWidget& Widget)
			{
				const UUserWidget* Owner = Widget.GetTypedOuter<UUserWidget>();
				if (!Owner) return Widget.GetName();
				TMap<const UObject*, FString>* Names = VariableNames.Find(Owner);
				if (!Names)
				{
					Names = &VariableNames.Add(Owner);
					for (TFieldIterator<FObjectPropertyBase> It(Owner->GetClass()); It; ++It)
					{
						if (!It->PropertyClass || !It->PropertyClass->IsChildOf(UWidget::StaticClass())) continue;
						for (int32 d = 0; d < It->ArrayDim; ++d)
						{
							const UObject* Value = It->GetObjectPropertyValue_InContainer(Owner, d);
							if (!Value || Names->Contains(Value)) continue;
							Names->Add(Value, It->ArrayDim > 1 ? FString::Printf(TEXT("%s[%d]"), *It->GetName(), d) : It->GetName());
						}
					}
				}
				const FString* Name = Names->Find(&Widget);
				return Name ? *Name : Widget.GetName();
			}

			int32 AddWidget(const UWidget& Widget, int32 Parent, const FBox2f& Clip, const FBox2f& Rect)
			{
				FUiLayoutElement El;
				El.Parent = Parent;
				El.Name = NameOf(Widget);
				El.Rect = Rect;
				El.Clip = Clip;

				if (const UButton* Button = Cast<UButton>(&Widget))
				{
					El.Kind = EUiElementKind::Control;
					El.bFocusable = Button->GetIsFocusable();
					El.bHasBacking = IsSolid(Button->GetStyle().Normal, Button->GetBackgroundColor().A);
				}
				else if (Widget.IsA<UCheckBox>() || Widget.IsA<USlider>() || Widget.IsA<USpinBox>()
					|| Widget.IsA<UComboBoxString>() || Widget.IsA<UComboBoxKey>() || Widget.IsA<UComboBox>())
				{
					El.Kind = EUiElementKind::Control;
					El.bFocusable = true;
				}
				else if (Widget.IsA<UEditableText>() || Widget.IsA<UEditableTextBox>()
					|| Widget.IsA<UMultiLineEditableText>() || Widget.IsA<UMultiLineEditableTextBox>())
				{
					El.Kind = EUiElementKind::TextInput;
					El.bFocusable = true;
				}
				else if (Widget.IsA<UScrollBox>())
				{
					El.Kind = EUiElementKind::Scroll;
				}
				else if (Widget.IsA<UListViewBase>())
				{
					El.Kind = EUiElementKind::Scroll;
					if (const UListView* List = Cast<UListView>(&Widget)) El.TotalItemCount = List->GetNumItems();
				}
				else if (const UImage* Image = Cast<UImage>(&Widget))
				{
					El.Kind = EUiElementKind::Image;
					El.bHasBacking = IsSolid(Image->GetBrush(), Image->GetColorAndOpacity().A);
				}
				else if (const UBorder* Border = Cast<UBorder>(&Widget))
				{
					El.bHasBacking = IsSolid(Border->Background, Border->GetBrushColor().A);
				}
				return Elements.Add(MoveTemp(El));
			}

			int32 AddText(const SWidget& Slate, const FGeometry& Geometry, int32 Parent, const FBox2f& Clip, const FBox2f& Rect, UWidget* Nearest, bool bRich)
			{
				FUiLayoutElement El;
				El.Kind = EUiElementKind::Text;
				El.Parent = Parent;
				El.Clip = Clip;
				El.Name = Nearest ? NameOf(*Nearest) : Slate.GetTypeAsString();

				FSlateFontInfo Font;
				bool bWraps = false;
				float Align = 0.0f;
				if (bRich)
				{
					El.Text = static_cast<const SRichTextBlock&>(Slate).GetText().ToString();
					if (const URichTextBlock* Rich = Cast<URichTextBlock>(Nearest)) Font = Rich->GetCurrentDefaultTextStyle().Font;
				}
				else
				{
					const STextBlock& Block = static_cast<const STextBlock&>(Slate);
					El.Text = Block.GetText().ToString();
					Font = Block.GetFont();
				}
				if (const UTextLayoutWidget* Layout = Cast<UTextLayoutWidget>(Nearest))
				{
					bWraps = Layout->GetAutoWrapText() || Layout->GetWrapTextAt() > 0.0f;
					static const FByteProperty* Justify = FindFProperty<FByteProperty>(UTextLayoutWidget::StaticClass(), TEXT("Justification"));
					const uint8 Value = Justify ? Justify->GetPropertyValue_InContainer(Layout) : 0;
					Align = Value == ETextJustify::Center ? 0.5f : Value == ETextJustify::Right ? 1.0f : 0.0f;
				}
				const FVector2f Slot = FVector2f(Geometry.GetLocalSize());
				const FVector2f ToPixels(
					Slot.X > 0.0f ? Rect.GetSize().X / Slot.X : Geometry.Scale,
					Slot.Y > 0.0f ? Rect.GetSize().Y / Slot.Y : Geometry.Scale);
				El.TextPx = Font.GetClampSize() * FontConstants::RenderDPI / 72.0f * ToPixels.Y;
				El.bBold = Font.TypefaceFontName.ToString().Contains(TEXT("Bold")) || Font.TypefaceFontName.ToString().Contains(TEXT("Black"));

				const FVector2f Wanted = FVector2f(Slate.GetDesiredSize());
				if (!bWraps) El.MissingWidthPx = FMath::Max(0.0f, Wanted.X - Slot.X) * ToPixels.X;
				const float InkWidth = FMath::Min(Slot.X, Wanted.X) * ToPixels.X;
				const float Left = Rect.Min.X + (Rect.GetSize().X - InkWidth) * Align;
				const float InkHeight = FMath::Min(Slot.Y, Wanted.Y) * ToPixels.Y;
				El.Rect = FBox2f(FVector2f(Left, Rect.Min.Y), FVector2f(Left + InkWidth, Rect.Min.Y + InkHeight));
				return Elements.Add(MoveTemp(El));
			}
		};
	}

	TArray<FUiLayoutElement> Collect(const TSharedRef<SWidget>& Root, int32 Width, int32 Height, float DpiScale)
	{
		const FVector2D PixelSize(Width, Height);
		const FGeometry Geometry = FGeometry::MakeRoot(PixelSize / DpiScale, FSlateLayoutTransform(DpiScale));

		const TSharedPtr<SWidget> OldParent = Root->GetParentWidget();
		const TSharedRef<SVirtualWindow> Window = SNew(SVirtualWindow).Size(PixelSize);
		Window->SetContent(Root);
		Window->Resize(PixelSize);
		// Wrapped text only learns its width when painted, and its height then moves what is below it.
		for (int32 Pass = 0; Pass < 3; ++Pass)
		{
			Window->SlatePrepass(DpiScale);
			FHittestGrid Grid;
			Grid.SetHittestArea(FVector2f::ZeroVector, FVector2f(PixelSize));
			FSlateWindowElementList DrawList(Window);
			const FPaintArgs Args(nullptr, Grid, FVector2D::ZeroVector, FApp::GetCurrentTime(), 0.0f);
			Window->Paint(Args, Geometry, FSlateRect(0.0f, 0.0f, Width, Height), DrawList, 0, FWidgetStyle(), true);
		}
		Window->SlatePrepass(DpiScale);

		FCollector Collector;
		Collector.Walk(*Root, Geometry, INDEX_NONE, FBox2f(FVector2f::ZeroVector, FVector2f(PixelSize)), nullptr);

		// SetContent made the window its parent, as FWidgetRenderer::DrawWidget notes.
		if (OldParent.IsValid()) Root->AssignParentWidget(OldParent);
		return MoveTemp(Collector.Elements);
	}

	FADOUiOrganizationReport ToReflected(const ADO_NS::FUiLayoutReport& In)
	{
		FADOUiOrganizationReport Out;
		Out.bMeasured = In.bMeasured;
		Out.bPoorlyOrganized = In.bPoorlyOrganized;
		Out.SeriousCount = In.SeriousCount;
		Out.ProblemCount = In.ProblemCount;
		Out.NoteCount = In.NoteCount;
		Out.VisibleWordCount = In.VisibleWordCount;
		Out.VisibleControlCount = In.VisibleControlCount;
		Out.DistinctTextSizeCount = In.DistinctTextSizeCount;
		Out.SmallestTextPxAt1080p = In.SmallestTextPxAt1080p;
		Out.SmallTextWordRatio = In.SmallTextWordRatio;
		Out.SummaryLog = In.SummaryLog;
		for (const ADO_NS::FUiListReport& L : In.Lists)
		{
			FADOUiListReport& To = Out.Lists.AddDefaulted_GetRef();
			To.WidgetName = L.WidgetName;
			To.FirstRowLabel = L.FirstRowLabel;
			To.RowCount = L.RowCount;
			To.FullyVisibleRowCount = L.FullyVisibleRowCount;
			To.LongestRunWithoutHeading = L.LongestRunWithoutHeading;
			To.ContentToViewRatio = L.ContentToViewRatio;
			To.MedianDetailWordsPerRow = L.MedianDetailWordsPerRow;
			To.MedianLinesPerRow = L.MedianLinesPerRow;
			To.DetailColumnSpreadPx = L.DetailColumnSpreadPx;
			To.AverageFindSeconds = L.AverageFindSeconds;
			To.WorstFindSeconds = L.WorstFindSeconds;
			To.bHasFilter = L.bHasFilter;
		}
		for (const ADO_NS::FUiLayoutFinding& F : In.Findings)
		{
			FADOUiFinding& To = Out.Findings.AddDefaulted_GetRef();
			To.Code = F.Code;
			To.Severity = F.Severity == ADO_NS::EUiFindingSeverity::Serious ? TEXT("Serious")
				: F.Severity == ADO_NS::EUiFindingSeverity::Problem ? TEXT("Problem") : TEXT("Note");
			To.WidgetName = F.WidgetName;
			To.Message = F.Message;
			To.Measured = F.Measured;
			To.Limit = F.Limit;
			To.PositionPx = FVector2D(F.Rect.Min);
			To.SizePx = FVector2D(F.Rect.GetSize());
		}
		return Out;
	}
}

#endif // ADO_WITH_UMG_HUD
