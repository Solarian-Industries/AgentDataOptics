// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_UiLayout.h"

#if ADO_WITH_UMG_HUD

#include "ADO/ADO_PngStrip.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace ADO_NS
{
	namespace UiLayoutInternal
	{
		// Only the text size limit comes from a published guideline. The others are working limits, set so that
		// ordinary game menus stay quiet.
		constexpr int32 LongListRows = 10;
		constexpr int32 VeryLongListRows = 20;
		constexpr float HiddenListRatio = 2.5f;
		constexpr float VeryHiddenListRatio = 5.0f;
		constexpr float WordyRowWords = 10.0f;
		constexpr float VeryWordyRowWords = 25.0f;
		constexpr float VeryCrowdedRatio = 250.0f / 150.0f;
		constexpr int32 PackedNumberCount = 8;
		// Nilsen's novices, as reported by Byrne et al. (CHI 97), took about 0.1 s per one-line menu item.
		constexpr float SecondsPerLine = 0.1f;
		// Working value for moving the list by one view.
		constexpr float SecondsPerScroll = 1.0f;

		struct FRow
		{
			int32 Root = INDEX_NONE;
			int32 Label = INDEX_NONE;
			TArray<int32> Details;
			int32 TextCount = 0;
			int32 ControlCount = 0;
			bool bBacked = false;
			/** Counts up at each heading. */
			int32 Section = 0;
			FString Signature;
		};

		float Median(TArray<float> Values)
		{
			if (Values.IsEmpty()) return 0.0f;
			Values.Sort();
			return Values[Values.Num() / 2];
		}

		float Overlap(float AMin, float AMax, float BMin, float BMax)
		{
			return FMath::Min(AMax, BMax) - FMath::Max(AMin, BMin);
		}

		TArray<FString> Words(const FString& Text)
		{
			TArray<FString> Raw;
			Text.ParseIntoArrayWS(Raw);
			TArray<FString> Out;
			for (FString& Word : Raw)
			{
				bool bHasContent = false;
				for (const TCHAR C : Word) bHasContent |= FChar::IsAlnum(C);
				if (bHasContent) Out.Add(MoveTemp(Word));
			}
			return Out;
		}

		int32 LetterCount(const FString& Text)
		{
			int32 Count = 0;
			for (const TCHAR C : Text) Count += FChar::IsAlpha(C) ? 1 : 0;
			return Count;
		}

		FString Shorten(const FString& Text, int32 MaxLen = 40)
		{
			FString Out = Text.Replace(TEXT("\n"), TEXT(" ")).TrimStartAndEnd();
			return Out.Len() > MaxLen ? Out.Left(MaxLen - 3).TrimEnd() + TEXT("...") : Out;
		}

		class FAnalyzer
		{
		public:
			FAnalyzer(const TArray<FUiLayoutElement>& InElements, int32 InWidth, int32 InHeight, float InMinTextPx = 18.0f, int32 InMaxWords = 150)
				: E(InElements)
				, Screen(FVector2f::ZeroVector, FVector2f(static_cast<float>(InWidth), static_cast<float>(InHeight)))
				, Scale(FMath::Max(0.01f, FMath::Min(InWidth / 1920.0f, InHeight / 1080.0f)))
				, MinTextPx(InMinTextPx)
				, MaxWords(FMath::Max(1, InMaxWords))
			{
			}

			FUiLayoutReport Run()
			{
				Prepare();
				if (VisibleText.IsEmpty() && Report.VisibleControlCount == 0)
				{
					Report.SummaryLog = TEXT("[AgentDataOptics — UiLayout] Nothing to judge: no visible text or controls.");
					return Report;
				}
				Report.bMeasured = true;

				FindLists();
				for (int32 i = 0; i < Report.Lists.Num(); ++i) CheckList(Report.Lists[i], ListRows[i]);
				CheckTextSize();
				CheckCutOffText();
				CheckOverlaps();
				CheckCrowding();
				CheckPackedNumbers();
				CheckTextStyles();
				CheckAlignment();
				CheckFocusOrder();
				Finish();
				return Report;
			}

			TArray<FHudPanel> HudPanels()
			{
				Prepare();
				TArray<FHudPanel> Out;
				for (int32 i = 0; i < E.Num(); ++i)
				{
					if (bVisible[i] && E[i].bHasBacking) Out.Add({ E[i].Name, Seen[i] });
				}
				return Out;
			}

			TArray<FUmgHudRegion> ContrastRegions()
			{
				Prepare();
				// Symbols such as "-" and "[ ]" count here, unlike in the word checks.
				TArray<int32> Labels;
				for (int32 i = 0; i < E.Num(); ++i)
				{
					if (E[i].Kind == EUiElementKind::Text && !E[i].Text.TrimStartAndEnd().IsEmpty()) Labels.Add(i);
				}
				TArray<FUmgHudRegion> Out;
				for (int32 i = 0; i < E.Num(); ++i)
				{
					const bool bText = E[i].Kind == EUiElementKind::Text;
					if (!bVisible[i] || (bText ? !Labels.Contains(i) : E[i].Kind != EUiElementKind::Image && E[i].Kind != EUiElementKind::Control)) continue;
					// The sliver of a row at the edge of a scrolling list, often faded on purpose.
					if (Seen[i].GetArea() < 0.6f * E[i].Rect.GetArea()) continue;
					FBox2f Box = Seen[i];
					if (bText)
					{
						// The line's spare height above and below the letters can hold a neighbour's edge.
						const float LineHeight = Box.GetSize().Y / LinesOf(i);
						const float Spare = FMath::Clamp(0.5f * (LineHeight - 0.95f * E[i].TextPx), 0.0f, 0.2f * LineHeight);
						Box.Min.Y += Spare;
						Box.Max.Y -= Spare;
					}
					else
					{
						// Words on or in it already say what it is, and a big picture is a backdrop.
						bool bLabelled = Box.GetArea() > 0.1f * Screen.GetArea();
						for (const int32 Label : Labels) bLabelled |= IsAncestor(i, Label) || (bVisible[Label] && Box.Intersect(Seen[Label]));
						if (bLabelled) continue;
					}
					FUmgHudRegion Region;
					Region.WidgetName = bText ? FString::Printf(TEXT("%s \"%s\""), *E[i].Name, *Shorten(E[i].Text)) : E[i].Name;
					Region.bIsText = bText;
					Region.Rect = FIntRect(FMath::CeilToInt(Box.Min.X), FMath::CeilToInt(Box.Min.Y), FMath::FloorToInt(Box.Max.X), FMath::FloorToInt(Box.Max.Y));
					Out.Add(MoveTemp(Region));
				}
				return Out;
			}

		private:
			const TArray<FUiLayoutElement>& E;
			const FBox2f Screen;
			const float Scale;
			const float MinTextPx;
			const int32 MaxWords;
			FUiLayoutReport Report;
			TArray<TArray<int32>> Children;
			TArray<FBox2f> Seen; // the visible part of each element
			TArray<bool> bVisible;
			TArray<int32> VisibleText;
			TArray<TArray<FRow>> ListRows;
			TSet<int32> ListText;

			static bool IsControl(const FUiLayoutElement& El)
			{
				return El.Kind == EUiElementKind::Control || El.Kind == EUiElementKind::TextInput;
			}

			bool IsAncestor(int32 Ancestor, int32 Index) const
			{
				for (int32 i = E[Index].Parent; i != INDEX_NONE; i = E[i].Parent)
				{
					if (i == Ancestor) return true;
				}
				return false;
			}

			int32 FindAncestor(int32 Index, EUiElementKind Kind) const
			{
				for (int32 i = E[Index].Parent; i != INDEX_NONE; i = E[i].Parent)
				{
					if (E[i].Kind == Kind) return i;
				}
				return INDEX_NONE;
			}

			void Add(const TCHAR* Code, EUiFindingSeverity Severity, int32 Index, const FString& Message, float Measured, float Limit, const FBox2f* Rect = nullptr)
			{
				FUiLayoutFinding F;
				F.Code = Code;
				F.Severity = Severity;
				F.WidgetName = Index != INDEX_NONE ? E[Index].Name : FString(TEXT("(whole screen)"));
				F.Message = Message;
				F.Measured = Measured;
				F.Limit = Limit;
				F.Rect = Rect ? *Rect : (Index != INDEX_NONE ? Seen[Index] : Screen);
				Report.Findings.Add(MoveTemp(F));
			}

			void Prepare()
			{
				Children.SetNum(E.Num());
				Seen.SetNum(E.Num());
				bVisible.Init(false, E.Num());
				for (int32 i = 0; i < E.Num(); ++i)
				{
					if (E[i].Parent != INDEX_NONE) Children[E[i].Parent].Add(i);
					const FBox2f Clip = E[i].Clip.bIsValid ? E[i].Clip.Overlap(Screen) : Screen;
					Seen[i] = E[i].Rect.Overlap(Clip);
					const FVector2f Size = Seen[i].GetSize();
					bVisible[i] = Seen[i].bIsValid && Size.X >= 1.0f && Size.Y >= 1.0f;
				}

				// Anything mostly behind a later opaque panel, such as the HUD behind an open window, isn't on screen.
				TArray<int32> Covers;
				for (int32 i = 0; i < E.Num(); ++i)
				{
					if (bVisible[i] && E[i].bHasBacking) Covers.Add(i);
				}
				for (int32 i = 0; i < E.Num(); ++i)
				{
					if (!bVisible[i]) continue;
					const float Area = Seen[i].GetArea();
					for (int32 c = Covers.Num() - 1; c >= 0 && Covers[c] > i; --c)
					{
						const int32 Cover = Covers[c];
						const FBox2f Shared = Seen[i].Overlap(Seen[Cover]);
						if (Shared.bIsValid && Shared.GetArea() >= 0.9f * Area && !IsAncestor(i, Cover))
						{
							bVisible[i] = false;
							break;
						}
					}
				}
				for (int32 i = 0; i < E.Num(); ++i)
				{
					if (!bVisible[i]) continue;
					if (E[i].Kind == EUiElementKind::Text && !Words(E[i].Text).IsEmpty())
					{
						VisibleText.Add(i);
						Report.VisibleWordCount += Words(E[i].Text).Num();
					}
					if (IsControl(E[i])) ++Report.VisibleControlCount;
					if (E[i].Kind != EUiElementKind::Panel && !(E[i].Kind == EUiElementKind::Text && E[i].Text.TrimStartAndEnd().IsEmpty()))
					{
						Report.Widgets.Add({ E[i].Name, E[i].Kind, E[i].Text, Seen[i], E[i].ScrollOffset, E[i].ScrollEnd });
					}
				}
			}

			void DescribeRow(int32 Index, FRow& Row) const
			{
				const FUiLayoutElement& El = E[Index];
				// A button counts when it is the whole row, not when it is one line of it.
				const FVector2f RowSize = E[Row.Root].Rect.GetSize();
				Row.bBacked |= El.bHasBacking && El.Rect.GetSize().X >= 0.8f * RowSize.X && (!IsControl(El) || El.Rect.GetSize().Y >= 0.8f * RowSize.Y);
				if (El.Kind == EUiElementKind::Text && !El.Text.TrimStartAndEnd().IsEmpty())
				{
					++Row.TextCount;
					Row.Signature += TEXT("T");
					if (LetterCount(El.Text) >= 2 && Row.Label == INDEX_NONE) Row.Label = Index;
					else Row.Details.Add(Index);
				}
				else if (IsControl(El))
				{
					++Row.ControlCount;
					Row.Signature += TEXT("C");
				}
				else if (El.Kind == EUiElementKind::Image)
				{
					Row.Signature += TEXT("I");
				}
				for (const int32 Child : Children[Index]) DescribeRow(Child, Row);
			}

			FRow MakeRow(int32 Root) const
			{
				FRow Row;
				Row.Root = Root;
				DescribeRow(Root, Row);
				// A bare line of text: a heading among other lines only differs in style.
				if (Row.TextCount == 1 && Row.ControlCount == 0 && Row.Label != INDEX_NONE)
				{
					Row.Signature += FString::Printf(TEXT("%d%s"), FMath::RoundToInt(E[Row.Label].TextPx), E[Row.Label].bBold ? TEXT("b") : TEXT(""));
				}
				return Row;
			}

			void FindLists()
			{
				TSet<int32> InsideList;
				for (int32 i = 0; i < E.Num(); ++i)
				{
					if (E[i].Parent != INDEX_NONE && InsideList.Contains(E[i].Parent))
					{
						InsideList.Add(i);
						continue;
					}
					if (Children[i].Num() < 4 || !Seen[i].bIsValid) continue;

					TArray<FRow> Rows;
					TMap<FString, int32> SignatureCounts;
					for (const int32 Child : Children[i])
					{
						FRow Row = MakeRow(Child);
						if (Row.Label == INDEX_NONE || E[Child].Rect.GetSize().Y < 1.0f) continue;
						++SignatureCounts.FindOrAdd(Row.Signature);
						Rows.Add(MoveTemp(Row));
					}
					SignatureCounts.ValueSort([](int32 A, int32 B) { return A > B; });
					if (Rows.Num() < 4) continue;
					const TPair<FString, int32> Main = *SignatureCounts.CreateConstIterator();
					if (Main.Value * 2 < Rows.Num()) continue;

					// Rows run down the screen, or wrap onto several lines. A single line, such as tabs, isn't a list.
					int32 Downward = 0;
					for (int32 r = 1; r < Rows.Num(); ++r)
					{
						Downward += E[Rows[r].Root].Rect.Min.Y > E[Rows[r - 1].Root].Rect.Min.Y + 2.0f * Scale ? 1 : 0;
					}
					if (Downward == 0) continue;

					FUiListReport List;
					List.Rect = Seen[i];
					List.WidgetName = E[i].Name;
					// A line of its own. In a grid, a cell in another style beside ordinary ones is just another value.
					TArray<FBox2f> ItemRects;
					for (const FRow& Row : Rows)
					{
						if (Row.Signature == Main.Key) ItemRects.Add(E[Row.Root].Rect);
					}
					auto StandsAlone = [&](const FRow& Row)
					{
						return !ItemRects.ContainsByPredicate([&](const FBox2f& Item) { return OnSameLine(E[Row.Root].Rect, Item); });
					};
					TArray<FRow> Items;
					int32 Run = 0, Section = 0;
					for (FRow& Row : Rows)
					{
						if (Row.Signature != Main.Key && Row.ControlCount == 0 && Row.TextCount == 1 && StandsAlone(Row))
						{
							Run = 0;
							++Section;
							continue;
						}
						Row.Section = Section;
						List.LongestRunWithoutHeading = FMath::Max(List.LongestRunWithoutHeading, ++Run);
						Items.Add(MoveTemp(Row));
					}
					if (Items.Num() < 4) continue;

					int32 VisibleRows = 0;
					for (const FRow& Row : Items) VisibleRows += bVisible[Row.Root] && bVisible[Row.Label] ? 1 : 0;
					if (VisibleRows == 0) continue;
					MeasureList(i, Items, List);
					InsideList.Add(i);
					for (const FRow& Row : Items)
					{
						ListText.Add(Row.Label);
						ListText.Append(Row.Details);
					}
					Report.Lists.Add(MoveTemp(List));
					ListRows.Add(MoveTemp(Items));
				}
			}

			int32 LinesOf(int32 TextIndex) const
			{
				return FMath::Max(1, FMath::RoundToInt(E[TextIndex].Rect.GetSize().Y / FMath::Max(1.0f, E[TextIndex].TextPx * 1.2f)));
			}

			/** Lines one above the other in a row: texts side by side share a line, details under the name add to it. */
			int32 StackedLines(const FRow& Row) const
			{
				TArray<FVector2f> Spans; // top and bottom of each line
				auto AddText = [&](int32 Text)
				{
					const int32 Count = LinesOf(Text);
					const float Step = E[Text].Rect.GetSize().Y / Count;
					for (int32 k = 0; k < Count; ++k) Spans.Emplace(E[Text].Rect.Min.Y + k * Step, E[Text].Rect.Min.Y + (k + 1) * Step);
				};
				AddText(Row.Label);
				for (const int32 Detail : Row.Details) AddText(Detail);
				// The most lines that don't share any height, whatever their sizes.
				Spans.Sort([](const FVector2f& A, const FVector2f& B) { return A.Y < B.Y; });
				int32 Lines = 0;
				float Bottom = 0.0f;
				for (const FVector2f& Span : Spans)
				{
					if (Lines > 0 && Span.X < Bottom - 0.3f * (Span.Y - Span.X)) continue;
					++Lines;
					Bottom = Span.Y;
				}
				return Lines;
			}

			// Most of the shorter one lies beside the other, however the two are aligned.
			static bool OnSameLine(const FBox2f& A, const FBox2f& B)
			{
				const float Shared = FMath::Min(A.Max.Y, B.Max.Y) - FMath::Max(A.Min.Y, B.Min.Y);
				return Shared > 0.5f * FMath::Min(A.GetSize().Y, B.GetSize().Y);
			}

			void MeasureList(int32 Index, const TArray<FRow>& Rows, FUiListReport& List) const
			{
				const int32 Scroll = E[Index].Kind == EUiElementKind::Scroll ? Index : FindAncestor(Index, EUiElementKind::Scroll);
				const FBox2f View = Scroll != INDEX_NONE ? Seen[Scroll] : Seen[Index];
				List.Rect = View;
				List.FirstRowLabel = Shorten(E[Rows[0].Label].Text);
				List.RowCount = FMath::Max(Rows.Num(), FMath::Max(E[Index].TotalItemCount, Scroll != INDEX_NONE ? E[Scroll].TotalItemCount : 0));
				// No heading among the rows that were laid out: assume none further down either.
				if (List.RowCount > Rows.Num() && List.LongestRunWithoutHeading >= Rows.Num()) List.LongestRunWithoutHeading = List.RowCount;

				TArray<float> DetailWords, Lines, DetailStarts;
				bool bGrid = false;
				int32 SectionRows = 0, MostSectionRows = 0, MostLines = 1, Controls = 0;
				FBox2f Line(ForceInit);
				for (int32 r = 0; r < Rows.Num(); ++r)
				{
					const FRow& Row = Rows[r];
					const FUiLayoutElement& Root = E[Row.Root];
					List.FullyVisibleRowCount += bVisible[Row.Root] && Root.Rect.Min.Y >= View.Min.Y - 1.0f && Root.Rect.Max.Y <= View.Max.Y + 1.0f ? 1 : 0;
					bGrid |= r > 0 && Root.Rect.Min.Y <= E[Rows[r - 1].Root].Rect.Min.Y + 2.0f * Scale;

					// Lines on screen between two headings. Cells side by side share one.
					if (r > 0 && Row.Section != Rows[r - 1].Section) SectionRows = 0;
					if (SectionRows == 0 || !OnSameLine(Root.Rect, Line))
					{
						MostSectionRows = FMath::Max(MostSectionRows, ++SectionRows);
						Line = Root.Rect;
					}
					Controls += Row.ControlCount;

					int32 RowWords = 0;
					float FirstDetail = -1.0f;
					for (const int32 Detail : Row.Details)
					{
						RowWords += Words(E[Detail].Text).Num();
						if (FirstDetail < 0.0f && Detail > Row.Label && LetterCount(E[Detail].Text) > 0) FirstDetail = E[Detail].Rect.Min.X - Root.Rect.Min.X;
					}
					DetailWords.Add(RowWords);
					// Only rows on screen have wrapped their text, so only their height is real.
					if (bVisible[Row.Root])
					{
						const int32 RowLines = StackedLines(Row);
						MostLines = FMath::Max(MostLines, RowLines);
						Lines.Add(RowLines);
						if (FirstDetail >= 0.0f) DetailStarts.Add(FirstDetail);
					}
				}
				List.MedianDetailWordsPerRow = Median(DetailWords);
				List.MedianLinesPerRow = FMath::Max(1.0f, Median(Lines));
				// Short values side by side, such as the amounts in a top bar, are read a line at a time rather than searched one by one.
				if (bGrid && Controls == 0 && MostLines == 1 && List.FullyVisibleRowCount == List.RowCount)
				{
					List.LongestRunWithoutHeading = FMath::Min(List.LongestRunWithoutHeading, MostSectionRows);
				}
				if (!bGrid && DetailStarts.Num() >= 4) // a grid has no shared detail column
				{
					DetailStarts.Sort();
					List.DetailColumnSpreadPx = DetailStarts[(DetailStarts.Num() - 1) * 9 / 10] - DetailStarts[DetailStarts.Num() / 10];
				}

				// The visible rows' average height stands in for rows that were never laid out at full height.
				if (Scroll != INDEX_NONE && List.FullyVisibleRowCount > 0)
				{
					List.ContentToViewRatio = FMath::Max(1.0f, static_cast<float>(List.RowCount) / List.FullyVisibleRowCount);
				}
				else if (Scroll != INDEX_NONE)
				{
					List.ContentToViewRatio = List.RowCount;
				}

				for (int32 i = 0; i < E.Num() && !List.bHasFilter; ++i)
				{
					// A text box just above the list, or in the same panel. A panel that fills the screen doesn't count.
					if (E[i].Kind != EUiElementKind::TextInput || !bVisible[i] || IsAncestor(Index, i)) continue;
					const FBox2f& Box = Seen[i];
					const float Gap = View.Min.Y - Box.Max.Y;
					List.bHasFilter = Box.Min.X < View.Max.X && View.Min.X < Box.Max.X && Gap >= -2.0f && Gap < 0.12f * Screen.GetSize().Y;
					for (int32 p = E[i].Parent, Up = 0; p != INDEX_NONE && Up < 4; p = E[p].Parent, ++Up)
					{
						if (IsAncestor(p, Index) && Seen[p].GetArea() < 0.6f * Screen.GetArea()) List.bHasFilter = true;
					}
				}

				const float PassSeconds = List.RowCount * List.MedianLinesPerRow * SecondsPerLine + (List.ContentToViewRatio - 1.0f) * SecondsPerScroll;
				List.WorstFindSeconds = PassSeconds;
				List.AverageFindSeconds = PassSeconds * 0.5f;
			}

			void CheckList(const FUiListReport& List, const TArray<FRow>& Rows)
			{
				const int32 Index = E[Rows[0].Root].Parent;
				const FBox2f& Rect = List.Rect;
				const FString Title = FString::Printf(TEXT("The list starting with \"%s\""), *List.FirstRowLabel);

				if (List.LongestRunWithoutHeading > LongListRows && !List.bHasFilter)
				{
					Add(TEXT("UI_LIST_NEEDS_GROUPS"),
						List.LongestRunWithoutHeading > VeryLongListRows ? EUiFindingSeverity::Serious : EUiFindingSeverity::Problem, Index,
						FString::Printf(TEXT("%s runs %d rows with no heading or search box to jump to. Finding one takes a newcomer at least %.1f s on average, %.1f s at worst."),
							*Title, List.LongestRunWithoutHeading, List.AverageFindSeconds, List.WorstFindSeconds),
						List.LongestRunWithoutHeading, LongListRows, &Rect);
				}
				if (List.ContentToViewRatio > HiddenListRatio)
				{
					Add(TEXT("UI_LIST_MOSTLY_HIDDEN"),
						List.ContentToViewRatio > VeryHiddenListRatio ? EUiFindingSeverity::Serious : EUiFindingSeverity::Problem, Index,
						FString::Printf(TEXT("%s shows %d of %d rows. The rest need scrolling."), *Title, List.FullyVisibleRowCount, List.RowCount),
						List.ContentToViewRatio, HiddenListRatio, &Rect);
				}
				if (List.MedianDetailWordsPerRow > WordyRowWords)
				{
					Add(TEXT("UI_ROWS_TOO_WORDY"),
						List.MedianDetailWordsPerRow > VeryWordyRowWords ? EUiFindingSeverity::Serious : EUiFindingSeverity::Problem, Index,
						FString::Printf(TEXT("%s has about %.0f words of detail beside each name. Show them for the selected or hovered row only."), *Title, List.MedianDetailWordsPerRow),
						List.MedianDetailWordsPerRow, WordyRowWords, &Rect);
				}
				if (List.DetailColumnSpreadPx > 12.0f * Scale)
				{
					Add(TEXT("UI_RAGGED_COLUMNS"), EUiFindingSeverity::Problem, Index,
						FString::Printf(TEXT("%s starts its details at a different place in each row (%.0f px apart), so they can't be scanned as a column."), *Title, List.DetailColumnSpreadPx),
						List.DetailColumnSpreadPx, 12.0f * Scale, &Rect);
				}

				// Names
				TMap<FString, int32> FirstWords;
				TMap<TPair<int32, FString>, int32> BaseNames; // by section: a name under another heading is set apart already
				for (const FRow& Row : Rows)
				{
					const FString& Label = E[Row.Label].Text;
					const TArray<FString> LabelWords = Words(Label);
					if (LabelWords.Num() >= 2) ++FirstWords.FindOrAdd(LabelWords[0]);
					FString Base = Label;
					int32 Paren = INDEX_NONE;
					if (Label.FindChar(TEXT('('), Paren) && Paren > 0) Base = Label.Left(Paren);
					++BaseNames.FindOrAdd(TPair<int32, FString>(Row.Section, Base.TrimStartAndEnd().ToLower()));
				}
				for (const TPair<FString, int32>& Pair : FirstWords)
				{
					if (Pair.Value < 4 || Pair.Value < 0.6f * Rows.Num()) continue;
					Add(TEXT("UI_SAME_FIRST_WORD"), EUiFindingSeverity::Problem, Index,
						FString::Printf(TEXT("%s has %d of %d names starting with \"%s\", so the eye has to read past it every time."), *Title, Pair.Value, Rows.Num(), *Pair.Key),
						static_cast<float>(Pair.Value) / Rows.Num(), 0.6f, &Rect);
				}
				int32 VariantRows = 0;
				FString VariantExample;
				for (const TPair<TPair<int32, FString>, int32>& Pair : BaseNames)
				{
					if (Pair.Value < 2) continue;
					VariantRows += Pair.Value;
					if (VariantExample.IsEmpty()) VariantExample = Pair.Key.Value;
				}
				if (VariantRows >= 4 && VariantRows >= 0.3f * Rows.Num())
				{
					Add(TEXT("UI_VARIANTS_AS_ROWS"), EUiFindingSeverity::Problem, Index,
						FString::Printf(TEXT("%s spends %d of %d rows on versions of the same thing, such as \"%s\". One row with a version choice would shorten it to %d."),
							*Title, VariantRows, Rows.Num(), *VariantExample, BaseNames.Num()),
						static_cast<float>(VariantRows) / Rows.Num(), 0.3f, &Rect);
				}

				// The same facts twice in one row
				int32 RepeatingRows = 0;
				int32 DetailedRows = 0;
				for (const FRow& Row : Rows)
				{
					TSet<FString> Before;
					bool bRepeats = false;
					int32 DetailTexts = 0;
					for (const int32 Detail : Row.Details)
					{
						TArray<FString> Numbers;
						for (const FString& Word : Words(E[Detail].Text))
						{
							if (FChar::IsDigit(Word[0])) Numbers.Add(Word);
						}
						if (Numbers.IsEmpty()) continue;
						++DetailTexts;
						int32 Known = 0;
						for (const FString& Number : Numbers) Known += Before.Contains(Number) ? 1 : 0;
						bRepeats |= Numbers.Num() >= 2 && Known >= 0.5f * Numbers.Num();
						Before.Append(Numbers);
					}
					DetailedRows += DetailTexts > 0 ? 1 : 0;
					RepeatingRows += bRepeats ? 1 : 0;
				}
				if (RepeatingRows >= 3 && RepeatingRows >= 0.3f * DetailedRows)
				{
					Add(TEXT("UI_ROW_REPEATS_ITSELF"), EUiFindingSeverity::Problem, Index,
						FString::Printf(TEXT("%s gives the same amounts twice in %d of %d rows. Mark what is missing in the first line instead of listing it again."), *Title, RepeatingRows, Rows.Num()),
						static_cast<float>(RepeatingRows) / FMath::Max(1, DetailedRows), 0.3f, &Rect);
				}

				// Separation between rows of several lines
				if (List.MedianLinesPerRow >= 2.0f)
				{
					TArray<float> Gaps;
					float LinePx = 0.0f;
					bool bAllBacked = true;
					for (int32 r = 0; r < Rows.Num(); ++r)
					{
						if (!bVisible[Rows[r].Root]) continue;
						bAllBacked &= Rows[r].bBacked;
						LinePx = FMath::Max(LinePx, E[Rows[r].Label].TextPx);
						if (r == 0 || !bVisible[Rows[r - 1].Root]) continue;
						Gaps.Add(ContentTop(Rows[r]) - ContentBottom(Rows[r - 1]));
					}
					const float Gap = Median(Gaps);
					if (Gaps.Num() >= 2 && !bAllBacked && Gap < 0.5f * LinePx)
					{
						Add(TEXT("UI_ROWS_RUN_TOGETHER"), List.MedianLinesPerRow >= 3.0f ? EUiFindingSeverity::Problem : EUiFindingSeverity::Note, Index,
							FString::Printf(TEXT("%s leaves %.0f px between rows of %.0f lines, so it's hard to see where one ends. Add space, a line or a background."),
								*Title, FMath::Max(0.0f, Gap), List.MedianLinesPerRow),
							Gap, 0.5f * LinePx, &Rect);
					}
				}
			}

			float ContentTop(const FRow& Row) const
			{
				float Top = E[Row.Label].Rect.Min.Y;
				for (const int32 Detail : Row.Details) Top = FMath::Min(Top, E[Detail].Rect.Min.Y);
				return Top;
			}

			float ContentBottom(const FRow& Row) const
			{
				float Bottom = E[Row.Label].Rect.Max.Y;
				for (const int32 Detail : Row.Details) Bottom = FMath::Max(Bottom, E[Detail].Rect.Max.Y);
				return Bottom;
			}

			void CheckTextSize()
			{
				int32 SmallWords = 0;
				int32 Smallest = INDEX_NONE;
				for (const int32 i : VisibleText)
				{
					if (E[i].TextPx <= 0.0f) continue;
					if (Smallest == INDEX_NONE || E[i].TextPx < E[Smallest].TextPx) Smallest = i;
					if (E[i].TextPx < (MinTextPx - 0.5f) * Scale) SmallWords += Words(E[i].Text).Num();
				}
				if (Smallest == INDEX_NONE) return;
				Report.SmallestTextPxAt1080p = E[Smallest].TextPx / Scale;
				Report.SmallTextWordRatio = static_cast<float>(SmallWords) / FMath::Max(1, Report.VisibleWordCount);
				if (SmallWords == 0) return;
				Add(TEXT("UI_TEXT_TOO_SMALL"),
					Report.SmallTextWordRatio >= 0.5f ? EUiFindingSeverity::Serious : Report.SmallTextWordRatio >= 0.15f ? EUiFindingSeverity::Problem : EUiFindingSeverity::Note,
					Smallest,
					FString::Printf(TEXT("%.0f%% of the words are under %.0f px tall on a 1080p screen. The smallest is %.0f px: \"%s\"."),
						Report.SmallTextWordRatio * 100.0f, MinTextPx, Report.SmallestTextPxAt1080p, *Shorten(E[Smallest].Text)),
					Report.SmallestTextPxAt1080p, MinTextPx);
			}

			void CheckCutOffText()
			{
				TArray<int32> Cut;
				for (const int32 i : VisibleText)
				{
					const bool bInScroll = FindAncestor(i, EUiElementKind::Scroll) != INDEX_NONE;
					const FVector2f Lost = E[i].Rect.GetSize() - Seen[i].GetSize();
					// A row half scrolled out of view is normal.
					if (E[i].MissingWidthPx > 2.0f * Scale || (!bInScroll && Lost.GetMax() > 2.0f * Scale)) Cut.Add(i);
				}
				if (Cut.IsEmpty()) return;
				FString Examples;
				for (int32 c = 0; c < FMath::Min(3, Cut.Num()); ++c)
				{
					Examples += FString::Printf(TEXT("%s\"%s\" (%s)"), c ? TEXT(", ") : TEXT(""), *Shorten(E[Cut[c]].Text), *E[Cut[c]].Name);
				}
				Add(TEXT("UI_TEXT_CUT_OFF"), EUiFindingSeverity::Problem, Cut[0],
					FString::Printf(TEXT("%d text(s) don't fit their space and are cut off: %s."), Cut.Num(), *Examples), Cut.Num(), 0.0f);
			}

			void CheckOverlaps()
			{
				const TArray<int32>& Items = VisibleText;
				int32 Count = 0;
				int32 First = INDEX_NONE, Second = INDEX_NONE;
				for (int32 a = 0; a < Items.Num(); ++a)
				{
					for (int32 b = a + 1; b < Items.Num(); ++b)
					{
						const FBox2f& A = Seen[Items[a]];
						const FBox2f& B = Seen[Items[b]];
						const float X = Overlap(A.Min.X, A.Max.X, B.Min.X, B.Max.X);
						const float Y = Overlap(A.Min.Y, A.Max.Y, B.Min.Y, B.Max.Y);
						if (X < 3.0f * Scale || Y < 3.0f * Scale || X * Y < 0.15f * FMath::Min(A.GetArea(), B.GetArea())) continue;
						if (Count++ == 0)
						{
							First = Items[a];
							Second = Items[b];
						}
					}
				}
				if (Count == 0) return;
				const FBox2f Both = Seen[First] + Seen[Second];
				Add(TEXT("UI_TEXT_OVERLAPS"), Count >= 3 ? EUiFindingSeverity::Serious : EUiFindingSeverity::Problem, First,
					FString::Printf(TEXT("%d pair(s) of text are drawn over each other, such as \"%s\" and \"%s\" (%s)."),
						Count, *Shorten(E[First].Text), *Shorten(E[Second].Text), *E[Second].Name),
					Count, 0.0f, &Both);
			}

			void CheckCrowding()
			{
				if (Report.VisibleWordCount <= MaxWords) return;
				Add(TEXT("UI_CROWDED"), Report.VisibleWordCount > VeryCrowdedRatio * MaxWords ? EUiFindingSeverity::Serious : EUiFindingSeverity::Problem, INDEX_NONE,
					FString::Printf(TEXT("%d words and %d buttons are on screen at once."), Report.VisibleWordCount, Report.VisibleControlCount),
					Report.VisibleWordCount, MaxWords);
			}

			void CheckPackedNumbers()
			{
				for (const int32 i : VisibleText)
				{
					if (ListText.Contains(i)) continue;
					int32 Numbers = 0;
					for (const FString& Word : Words(E[i].Text)) Numbers += FChar::IsDigit(Word[0]) ? 1 : 0;
					const int32 Lines = LinesOf(i);
					if (Numbers < PackedNumberCount || Numbers < 4 * Lines) continue;
					Add(TEXT("UI_NUMBERS_PACKED_IN_TEXT"), EUiFindingSeverity::Problem, i,
						FString::Printf(TEXT("%d amounts are run together in one text: \"%s\". Separate cells in a grid keep each one in a fixed place."), Numbers, *Shorten(E[i].Text, 60)),
						Numbers, PackedNumberCount);
				}
			}

			void CheckTextStyles()
			{
				TSet<int32> Sizes;
				int32 BoldWords = 0;
				TArray<float> Emphasis;
				int32 Strongest = INDEX_NONE;
				float StrongestValue = 0.0f;
				for (const int32 i : VisibleText)
				{
					const int32 Count = Words(E[i].Text).Num();
					Sizes.Add(FMath::RoundToInt(E[i].TextPx / Scale));
					BoldWords += E[i].bBold ? Count : 0;
					const float Value = E[i].TextPx * (E[i].bBold ? 1.15f : 1.0f);
					for (int32 w = 0; w < Count; ++w) Emphasis.Add(Value);
					if (Value > StrongestValue)
					{
						StrongestValue = Value;
						Strongest = i;
					}
				}
				Report.DistinctTextSizeCount = Sizes.Num();
				if (Sizes.Num() > 5)
				{
					Add(TEXT("UI_TOO_MANY_TEXT_SIZES"), Sizes.Num() > 7 ? EUiFindingSeverity::Problem : EUiFindingSeverity::Note, INDEX_NONE,
						FString::Printf(TEXT("%d different text sizes are on screen. Three or four are enough to show what matters."), Sizes.Num()), Sizes.Num(), 5.0f);
				}
				if (Report.VisibleWordCount < 40 || Strongest == INDEX_NONE) return;
				const float BoldRatio = static_cast<float>(BoldWords) / Report.VisibleWordCount;
				if (BoldRatio > 0.6f)
				{
					Add(TEXT("UI_MOST_TEXT_IS_BOLD"), EUiFindingSeverity::Note, INDEX_NONE,
						FString::Printf(TEXT("%.0f%% of the words are bold, so bold no longer marks what matters."), BoldRatio * 100.0f), BoldRatio, 0.6f);
				}
				const float Ratio = StrongestValue / FMath::Max(1.0f, Median(Emphasis));
				if (Ratio < 1.3f)
				{
					Add(TEXT("UI_NOTHING_STANDS_OUT"), EUiFindingSeverity::Problem, Strongest,
						FString::Printf(TEXT("The strongest text, \"%s\", is only %.1f times as prominent as ordinary text, so nothing leads the eye."), *Shorten(E[Strongest].Text), Ratio), Ratio, 1.3f);
				}
			}

			void CheckAlignment()
			{
				// Children stacked in one panel whose left edges almost agree.
				int32 Misses = 0;
				int32 Example = INDEX_NONE;
				float ExamplePx = 0.0f;
				for (int32 p = 0; p < E.Num(); ++p)
				{
					TArray<int32> Stack;
					for (const int32 Child : Children[p])
					{
						if (bVisible[Child] && (E[Child].Kind != EUiElementKind::Image)) Stack.Add(Child);
					}
					for (int32 s = 1; s < Stack.Num(); ++s)
					{
						const FBox2f& A = E[Stack[s - 1]].Rect;
						const FBox2f& B = E[Stack[s]].Rect;
						if (B.Min.Y < A.Max.Y - 1.0f) continue;
						const float Left = FMath::Abs(B.Min.X - A.Min.X);
						const float Right = FMath::Abs(B.Max.X - A.Max.X);
						const float Middle = FMath::Abs(B.GetCenter().X - A.GetCenter().X);
						// Centred and right-aligned stacks don't share a left edge on purpose.
						if (Left < 1.5f * Scale || Left > 7.0f * Scale || Right < 1.5f * Scale || Middle < 1.0f * Scale) continue;
						if (Misses++ == 0)
						{
							Example = Stack[s];
							ExamplePx = Left;
						}
					}
				}
				if (Misses < 2) return;
				Add(TEXT("UI_ALMOST_ALIGNED"), EUiFindingSeverity::Note, Example,
					FString::Printf(TEXT("%d stacked widgets almost line up with the one above but miss by a few pixels, such as %s by %.0f px."), Misses, *E[Example].Name, ExamplePx),
					Misses, 1.0f);
			}

			void CheckFocusOrder()
			{
				TArray<int32> Stops;
				int32 Controls = 0;
				for (int32 i = 0; i < E.Num(); ++i)
				{
					if (!bVisible[i] || !IsControl(E[i])) continue;
					++Controls;
					if (E[i].bFocusable) Stops.Add(i);
				}
				if (Controls >= 3 && Stops.IsEmpty())
				{
					Add(TEXT("UI_NO_KEYBOARD_FOCUS"), EUiFindingSeverity::Note, INDEX_NONE,
						FString::Printf(TEXT("None of the %d buttons can take keyboard or controller focus. Fine for a mouse-only game."), Controls), Controls, 0.0f);
				}
				if (Stops.Num() < 6) return;
				int32 Jumps = 0;
				int32 Example = INDEX_NONE;
				for (int32 s = 1; s < Stops.Num(); ++s)
				{
					const FBox2f& A = Seen[Stops[s - 1]];
					const FBox2f& B = Seen[Stops[s]];
					// Going back up is fine when it starts a new column to the right.
					if (B.Max.Y <= A.Min.Y && B.Min.X < A.Max.X)
					{
						if (Jumps++ == 0) Example = Stops[s];
					}
				}
				const float Ratio = static_cast<float>(Jumps) / (Stops.Num() - 1);
				if (Jumps < 2 || Ratio < 0.15f) return;
				Add(TEXT("UI_FOCUS_ORDER_JUMPS"), EUiFindingSeverity::Problem, Example,
					FString::Printf(TEXT("Moving with Tab goes back up the screen %d times in %d steps, first at %s."), Jumps, Stops.Num() - 1, *E[Example].Name), Ratio, 0.15f);
			}

			void Finish()
			{
				Report.Findings.StableSort([](const FUiLayoutFinding& A, const FUiLayoutFinding& B) { return A.Severity > B.Severity; });
				// The same fault on several lists counts once, or a screen with many panels would fail on one habit.
				TMap<FString, EUiFindingSeverity> Kinds;
				for (const FUiLayoutFinding& F : Report.Findings)
				{
					if (!Kinds.Contains(F.Code)) Kinds.Add(F.Code, F.Severity);
				}
				for (const TPair<FString, EUiFindingSeverity>& Kind : Kinds)
				{
					if (Kind.Value == EUiFindingSeverity::Serious) ++Report.SeriousCount;
					else if (Kind.Value == EUiFindingSeverity::Problem) ++Report.ProblemCount;
					else ++Report.NoteCount;
				}
				Report.bPoorlyOrganized = Report.SeriousCount >= 2 || Report.SeriousCount + Report.ProblemCount >= 4;

				Report.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — UiLayout] %s | %d serious, %d problems, %d notes | %d words, %d buttons, %d lists on screen"),
					Report.bPoorlyOrganized ? TEXT("POORLY ORGANIZED") : TEXT("OK"),
					Report.SeriousCount, Report.ProblemCount, Report.NoteCount, Report.VisibleWordCount, Report.VisibleControlCount, Report.Lists.Num());
				for (int32 i = 0; i < Report.Findings.Num(); ++i)
				{
					Report.SummaryLog += FString::Printf(TEXT("\n  %d. %s [%s] %s"), i + 1, *Report.Findings[i].Code, *Report.Findings[i].WidgetName, *Report.Findings[i].Message);
				}
			}
		};
	}

	FUiLayoutReport RunUiLayoutOptics(const TArray<FUiLayoutElement>& Elements, int32 Width, int32 Height, float MinTextPxAt1080p, int32 MaxWordsOnScreen)
	{
		if (Width <= 0 || Height <= 0) return FUiLayoutReport();
		return UiLayoutInternal::FAnalyzer(Elements, Width, Height, MinTextPxAt1080p, MaxWordsOnScreen).Run();
	}

	TArray<FHudPanel> FindHudPanels(const TArray<FUiLayoutElement>& Elements, int32 Width, int32 Height)
	{
		if (Width <= 0 || Height <= 0) return {};
		return UiLayoutInternal::FAnalyzer(Elements, Width, Height, 0.0f).HudPanels();
	}

	float HudCoverShare(const TArray<FHudPanel>& Panels, const FBox2f& Rect, TArray<FString>* OutPanels)
	{
		if (OutPanels) OutPanels->Reset();
		if (!Rect.bIsValid || Panels.IsEmpty()) return 0.0f;
		// Panels overlap each other, so count points rather than adding areas.
		constexpr int32 Grid = 48;
		TArray<int32> Hits;
		Hits.Init(0, Panels.Num());
		int32 Covered = 0;
		for (int32 i = 0; i < Grid * Grid; ++i)
		{
			const FVector2f P = Rect.Min + Rect.GetSize() * FVector2f((i % Grid + 0.5f) / Grid, (i / Grid + 0.5f) / Grid);
			bool bCovered = false;
			for (int32 p = 0; p < Panels.Num(); ++p)
			{
				const FBox2f& B = Panels[p].Rect;
				if (P.X < B.Min.X || P.X > B.Max.X || P.Y < B.Min.Y || P.Y > B.Max.Y) continue;
				++Hits[p];
				bCovered = true;
			}
			Covered += bCovered ? 1 : 0;
		}
		if (OutPanels)
		{
			TArray<int32> Order;
			for (int32 p = 0; p < Panels.Num(); ++p)
			{
				// A button inside a panel that is listed anyway tells the reader nothing.
				bool bInsideAnother = false;
				for (int32 o = 0; o < Panels.Num() && !bInsideAnother; ++o)
				{
					const FBox2f& Outer = Panels[o].Rect;
					const FBox2f& Inner = Panels[p].Rect;
					bInsideAnother = o != p && Outer.ExpandBy(1.0f).IsInside(Inner) && (Outer.GetArea() > Inner.GetArea() || (Outer.GetArea() == Inner.GetArea() && o < p));
				}
				if (Hits[p] > 0 && !bInsideAnother) Order.Add(p);
			}
			Order.StableSort([&Hits](int32 A, int32 B) { return Hits[A] > Hits[B]; });
			for (const int32 p : Order) OutPanels->AddUnique(Panels[p].Name);
		}
		return static_cast<float>(Covered) / (Grid * Grid);
	}

	namespace UiLayoutInternal
	{
		/** "TextBlock_203" is numbered by the engine and differs from run to run, so it can't be matched by name. */
		bool IsAutoName(const FString& Name)
		{
			int32 Underscore = INDEX_NONE;
			return Name.FindLastChar(TEXT('_'), Underscore) && Underscore + 1 < Name.Len() && Name.Mid(Underscore + 1).IsNumeric();
		}

		FString DescribeWidget(const FUiVisibleWidget& W)
		{
			if (W.Text.IsEmpty()) return W.Name;
			return IsAutoName(W.Name) ? FString::Printf(TEXT("\"%s\""), *Shorten(W.Text)) : FString::Printf(TEXT("%s \"%s\""), *W.Name, *Shorten(W.Text));
		}

		/** Widgets by a name that stays the same between reports, numbered when several share it. */
		TMap<FString, const FUiVisibleWidget*> IndexWidgets(const TArray<FUiVisibleWidget>& Widgets)
		{
			TMap<FString, const FUiVisibleWidget*> Out;
			TMap<FString, int32> Used;
			for (const FUiVisibleWidget& W : Widgets)
			{
				FString Key = W.Name;
				if (IsAutoName(W.Name) && W.Kind != EUiElementKind::Scroll)
				{
					if (W.Text.IsEmpty()) continue; // an unnamed picture or button; its label is listed by itself
					Key = TEXT("text:") + W.Text;
				}
				Out.Add(FString::Printf(TEXT("%s#%d"), *Key, Used.FindOrAdd(Key)++), &W);
			}
			return Out;
		}

		bool ReadReport(const FString& JsonOrPath, FUiLayoutReport& Out)
		{
			FString Json = JsonOrPath.TrimStartAndEnd();
			if (!Json.StartsWith(TEXT("{")) && (Json.IsEmpty() || !FFileHelper::LoadFileToString(Json, *JsonOrPath.TrimStartAndEnd()))) return false;
			TSharedPtr<FJsonObject> Root;
			if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Root) || !Root.IsValid()) return false;
			const TArray<TSharedPtr<FJsonValue>>* Widgets = nullptr;
			if (!Root->TryGetArrayField(TEXT("widgets"), Widgets)) return false;
			double Number = 0.0;
			auto Read = [&Number](const TSharedPtr<FJsonObject>& Obj, const TCHAR* Key) { return Obj->TryGetNumberField(Key, Number) ? static_cast<float>(Number) : 0.0f; };
			Out.VisibleWordCount = static_cast<int32>(Read(Root, TEXT("words")));
			for (const TSharedPtr<FJsonValue>& V : *Widgets)
			{
				const TSharedPtr<FJsonObject>* Obj = nullptr;
				if (!V.IsValid() || !V->TryGetObject(Obj)) continue;
				FUiVisibleWidget& W = Out.Widgets.AddDefaulted_GetRef();
				(*Obj)->TryGetStringField(TEXT("name"), W.Name);
				(*Obj)->TryGetStringField(TEXT("text"), W.Text);
				W.Kind = static_cast<EUiElementKind>(FMath::Clamp(static_cast<int32>(Read(*Obj, TEXT("kind"))), 0, static_cast<int32>(EUiElementKind::Scroll)));
				const FVector2f Min(Read(*Obj, TEXT("x")), Read(*Obj, TEXT("y")));
				W.Rect = FBox2f(Min, Min + FVector2f(Read(*Obj, TEXT("w")), Read(*Obj, TEXT("h"))));
				W.ScrollOffset = Read(*Obj, TEXT("scroll"));
				W.ScrollEnd = Read(*Obj, TEXT("scroll_end"));
			}
			const TArray<TSharedPtr<FJsonValue>>* Items = nullptr;
			if (Root->TryGetArrayField(TEXT("lists"), Items))
			{
				for (const TSharedPtr<FJsonValue>& V : *Items)
				{
					const TSharedPtr<FJsonObject>* Obj = nullptr;
					if (!V.IsValid() || !V->TryGetObject(Obj)) continue;
					FUiListReport& L = Out.Lists.AddDefaulted_GetRef();
					(*Obj)->TryGetStringField(TEXT("name"), L.WidgetName);
					L.RowCount = static_cast<int32>(Read(*Obj, TEXT("rows")));
					L.AverageFindSeconds = Read(*Obj, TEXT("average_find_seconds"));
				}
			}
			if (Root->TryGetArrayField(TEXT("findings"), Items))
			{
				for (const TSharedPtr<FJsonValue>& V : *Items)
				{
					const TSharedPtr<FJsonObject>* Obj = nullptr;
					if (!V.IsValid() || !V->TryGetObject(Obj)) continue;
					FUiLayoutFinding& F = Out.Findings.AddDefaulted_GetRef();
					(*Obj)->TryGetStringField(TEXT("code"), F.Code);
					(*Obj)->TryGetStringField(TEXT("name"), F.WidgetName);
					(*Obj)->TryGetStringField(TEXT("message"), F.Message);
				}
			}
			return true;
		}

		TMap<FString, FString> IndexFindings(const TArray<FUiLayoutFinding>& Findings)
		{
			TMap<FString, FString> Out;
			TMap<FString, int32> Used;
			for (const FUiLayoutFinding& F : Findings)
			{
				const FString Key = F.Code + (IsAutoName(F.WidgetName) ? FString() : TEXT(" ") + F.WidgetName);
				Out.Add(FString::Printf(TEXT("%s#%d"), *Key, Used.FindOrAdd(Key)++), FString::Printf(TEXT("%s: %s"), *F.Code, *F.Message));
			}
			return Out;
		}
	}

	FString SerializeUiLayoutReport(const FUiLayoutReport& Report)
	{
		TArray<TSharedPtr<FJsonValue>> Widgets, Lists, Findings;
		for (const FUiVisibleWidget& W : Report.Widgets)
		{
			const TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
			Obj->SetStringField(TEXT("name"), W.Name);
			Obj->SetNumberField(TEXT("kind"), static_cast<int32>(W.Kind));
			if (!W.Text.IsEmpty()) Obj->SetStringField(TEXT("text"), W.Text);
			Obj->SetNumberField(TEXT("x"), FMath::RoundToInt(W.Rect.Min.X));
			Obj->SetNumberField(TEXT("y"), FMath::RoundToInt(W.Rect.Min.Y));
			Obj->SetNumberField(TEXT("w"), FMath::RoundToInt(W.Rect.GetSize().X));
			Obj->SetNumberField(TEXT("h"), FMath::RoundToInt(W.Rect.GetSize().Y));
			if (W.Kind == EUiElementKind::Scroll)
			{
				Obj->SetNumberField(TEXT("scroll"), W.ScrollOffset);
				Obj->SetNumberField(TEXT("scroll_end"), W.ScrollEnd);
			}
			Widgets.Add(MakeShared<FJsonValueObject>(Obj));
		}
		for (const FUiListReport& L : Report.Lists)
		{
			const TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
			Obj->SetStringField(TEXT("name"), L.WidgetName);
			Obj->SetNumberField(TEXT("rows"), L.RowCount);
			Obj->SetNumberField(TEXT("average_find_seconds"), L.AverageFindSeconds);
			Lists.Add(MakeShared<FJsonValueObject>(Obj));
		}
		for (const FUiLayoutFinding& F : Report.Findings)
		{
			const TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
			Obj->SetStringField(TEXT("code"), F.Code);
			Obj->SetStringField(TEXT("name"), F.WidgetName);
			Obj->SetStringField(TEXT("message"), F.Message);
			Findings.Add(MakeShared<FJsonValueObject>(Obj));
		}
		const TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetNumberField(TEXT("words"), Report.VisibleWordCount);
		Root->SetArrayField(TEXT("widgets"), Widgets);
		Root->SetArrayField(TEXT("lists"), Lists);
		Root->SetArrayField(TEXT("findings"), Findings);
		FString Json;
		FJsonSerializer::Serialize(Root, TJsonWriterFactory<>::Create(&Json));
		return Json;
	}

	FUiLayoutDiff CompareUiLayoutReports(const FString& BeforeJsonOrPath, const FString& AfterJsonOrPath)
	{
		using namespace UiLayoutInternal;
		FUiLayoutDiff Diff;
		FUiLayoutReport Before, After;
		const bool bBefore = ReadReport(BeforeJsonOrPath, Before);
		if (!bBefore || !ReadReport(AfterJsonOrPath, After))
		{
			Diff.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — UiLayout Diff] The %s report is neither UI report JSON nor a file that holds it."), bBefore ? TEXT("second") : TEXT("first"));
			return Diff;
		}
		Diff.bValid = true;
		Diff.WordsBefore = Before.VisibleWordCount;
		Diff.WordsAfter = After.VisibleWordCount;

		const TMap<FString, const FUiVisibleWidget*> Old = IndexWidgets(Before.Widgets);
		const TMap<FString, const FUiVisibleWidget*> New = IndexWidgets(After.Widgets);
		for (const TPair<FString, const FUiVisibleWidget*>& Pair : New)
		{
			const FUiVisibleWidget& Now = *Pair.Value;
			const FUiVisibleWidget* const* Found = Old.Find(Pair.Key);
			if (!Found)
			{
				Diff.Appeared.Add(DescribeWidget(Now));
				continue;
			}
			const FUiVisibleWidget& Was = **Found;
			if (Was.Text != Now.Text) Diff.TextChanged.Add(FString::Printf(TEXT("%s: \"%s\" then \"%s\""), *Now.Name, *Shorten(Was.Text), *Shorten(Now.Text)));
			if (Now.Kind == EUiElementKind::Scroll && !FMath::IsNearlyEqual(Was.ScrollOffset, Now.ScrollOffset, 0.01f))
			{
				Diff.Scrolled.Add({ Now.Name, Was.ScrollOffset, Now.ScrollOffset, Now.ScrollEnd });
			}
		}
		for (const TPair<FString, const FUiVisibleWidget*>& Pair : Old)
		{
			if (!New.Contains(Pair.Key)) Diff.Disappeared.Add(DescribeWidget(*Pair.Value));
		}
		// Scrolling moves everything in that list, which Scrolled already says.
		TArray<FBox2f> ScrolledAreas;
		for (const TPair<FString, const FUiVisibleWidget*>& Pair : New)
		{
			const FUiVisibleWidget* const* Found = Old.Find(Pair.Key);
			if (Found && Pair.Value->Kind == EUiElementKind::Scroll && !FMath::IsNearlyEqual((*Found)->ScrollOffset, Pair.Value->ScrollOffset, 0.01f)) ScrolledAreas.Add(Pair.Value->Rect);
		}
		for (const TPair<FString, const FUiVisibleWidget*>& Pair : New)
		{
			const FUiVisibleWidget* const* Found = Old.Find(Pair.Key);
			if (!Found) continue;
			const FVector2f By = Pair.Value->Rect.Min - (*Found)->Rect.Min;
			const bool bInScrolled = ScrolledAreas.ContainsByPredicate([&Pair](const FBox2f& Area)
			{
				return Area != Pair.Value->Rect && Area.IsInsideOrOn(Pair.Value->Rect.GetCenter()); // a list isn't inside itself
			});
			if (By.Size() > 4.0f && !bInScrolled) Diff.Moved.Add(FString::Printf(TEXT("%s by %.0f, %.0f px"), *DescribeWidget(*Pair.Value), By.X, By.Y));
		}

		TArray<FUiListReport> Left = Before.Lists;
		for (const bool bByName : { true, false }) // lists with the same name first, then the rest in order
		{
			for (FUiListReport& L : After.Lists)
			{
				if (L.RowCount < 0) continue;
				const int32 Match = bByName ? Left.IndexOfByPredicate([&L](const FUiListReport& B) { return B.WidgetName == L.WidgetName; }) : (Left.IsEmpty() ? INDEX_NONE : 0);
				if (Match == INDEX_NONE) continue;
				Diff.Lists.Add({ L.WidgetName, Left[Match].RowCount, L.RowCount, Left[Match].AverageFindSeconds, L.AverageFindSeconds });
				Left.RemoveAt(Match);
				L.RowCount = -1; // matched
			}
		}

		const TMap<FString, FString> OldFindings = IndexFindings(Before.Findings);
		const TMap<FString, FString> NewFindings = IndexFindings(After.Findings);
		for (const TPair<FString, FString>& F : NewFindings) (OldFindings.Contains(F.Key) ? Diff.RemainingFindings : Diff.NewFindings).Add(F.Value);
		for (const TPair<FString, FString>& F : OldFindings)
		{
			if (!NewFindings.Contains(F.Key)) Diff.FixedFindings.Add(F.Value);
		}

		Diff.bChanged = Diff.Appeared.Num() + Diff.Disappeared.Num() + Diff.TextChanged.Num() + Diff.Moved.Num() + Diff.Scrolled.Num() + Diff.FixedFindings.Num() + Diff.NewFindings.Num() > 0
			|| Before.Lists.Num() != After.Lists.Num() || Diff.Lists.ContainsByPredicate([](const FUiListChange& L) { return L.RowsBefore != L.RowsAfter; });
		Diff.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — UiLayout Diff] %s | %d appeared, %d disappeared, %d changed text, %d moved, %d scrolled | words %d then %d | findings: %d fixed, %d new, %d remain"),
			Diff.bChanged ? TEXT("CHANGED") : TEXT("NOTHING CHANGED"), Diff.Appeared.Num(), Diff.Disappeared.Num(), Diff.TextChanged.Num(), Diff.Moved.Num(), Diff.Scrolled.Num(),
			Diff.WordsBefore, Diff.WordsAfter, Diff.FixedFindings.Num(), Diff.NewFindings.Num(), Diff.RemainingFindings.Num());
		for (const FUiScrollChange& S : Diff.Scrolled) Diff.SummaryLog += FString::Printf(TEXT("\n  %s scrolled from %.0f to %.0f of %.0f"), *S.WidgetName, S.Before, S.After, S.End);
		for (const FUiListChange& L : Diff.Lists)
		{
			Diff.SummaryLog += FString::Printf(TEXT("\n  %s: %d then %d rows, average find time %.1f then %.1f s"), *L.WidgetName, L.RowsBefore, L.RowsAfter, L.AverageFindSecondsBefore, L.AverageFindSecondsAfter);
		}
		return Diff;
	}

	TArray<FUmgHudRegion> FindContrastRegions(const TArray<FUiLayoutElement>& Elements, int32 Width, int32 Height)
	{
		if (Width <= 0 || Height <= 0) return {};
		return UiLayoutInternal::FAnalyzer(Elements, Width, Height, 0.0f).ContrastRegions();
	}

	void DrawUiLayoutFindings(TArray<FColor>& Pixels, int32 Width, int32& InOutHeight, const FUiLayoutReport& Report)
	{
		const int32 Height = InOutHeight;
		if (Width <= 0 || Height <= 0 || static_cast<int64>(Pixels.Num()) != static_cast<int64>(Width) * Height) return;
		const int32 TextScale = FMath::Clamp(FMath::Min(Width / 960, Height / 540), 1, 4);
		const int32 TagH = 11 * TextScale;
		auto ColorOf = [](EUiFindingSeverity Severity)
		{
			return Severity == EUiFindingSeverity::Serious ? FColor(255, 70, 70, 255)
				: Severity == EUiFindingSeverity::Problem ? FColor(255, 170, 40, 255) : FColor(90, 190, 255, 255);
		};

		// A number goes on the emptiest spot along its outline, so it doesn't hide a label.
		const TArray<FColor> Before = Pixels;
		TArray<FIntRect> UsedTags;
		auto CostAt = [&](const FIntRect& Tag) -> int32
		{
			if (Tag.Min.X < 0 || Tag.Min.Y < 0 || Tag.Max.X > Width || Tag.Max.Y > Height) return MAX_int32;
			for (const FIntRect& Used : UsedTags)
			{
				if (Tag.Min.X < Used.Max.X && Used.Min.X < Tag.Max.X && Tag.Min.Y < Used.Max.Y && Used.Min.Y < Tag.Max.Y) return MAX_int32;
			}
			int32 Steps = 0;
			for (int32 y = Tag.Min.Y; y < Tag.Max.Y; ++y)
			{
				for (int32 x = Tag.Min.X + 1; x < Tag.Max.X; ++x)
				{
					const FColor& P = Before[y * Width + x];
					const FColor& Q = Before[y * Width + x - 1];
					if (FMath::Abs(P.R - Q.R) + FMath::Abs(P.G - Q.G) + FMath::Abs(P.B - Q.B) > 36) ++Steps;
				}
			}
			return Steps;
		};

		for (int32 i = 0; i < Report.Findings.Num(); ++i)
		{
			const FUiLayoutFinding& F = Report.Findings[i];
			if (!F.Rect.bIsValid) continue;
			const FColor Color = ColorOf(F.Severity);
			const int32 X0 = FMath::Clamp(FMath::FloorToInt(F.Rect.Min.X), 0, Width - 1);
			const int32 Y0 = FMath::Clamp(FMath::FloorToInt(F.Rect.Min.Y), 0, Height - 1);
			const int32 X1 = FMath::Clamp(FMath::CeilToInt(F.Rect.Max.X), X0, Width - 1);
			const int32 Y1 = FMath::Clamp(FMath::CeilToInt(F.Rect.Max.Y), Y0, Height - 1);
			DrawRectOutline(Pixels, Width, Height, X0, Y0, X1, Y1, Color, 2);

			const FString Number = FString::FromInt(i + 1);
			const int32 TagW = (6 * Number.Len() + 4) * TextScale;
			FIntRect Best(X0, Y0, X0 + TagW, Y0 + TagH);
			int32 BestCost = MAX_int32;
			auto Try = [&](int32 X, int32 Y)
			{
				const FIntRect Tag(X, Y, X + TagW, Y + TagH);
				const int32 Cost = CostAt(Tag);
				if (Cost < BestCost)
				{
					BestCost = Cost;
					Best = Tag;
				}
			};
			const int32 Step = FMath::Max(TagW / 2, 1);
			for (int32 X = X0; X <= FMath::Max(X0, X1 - TagW) && BestCost > 0; X += Step)
			{
				Try(X, Y0 - TagH);
				Try(X, Y0);
				Try(X, Y1 - TagH);
				Try(X, Y1);
			}
			for (int32 Y = Y0; Y <= Y1 - TagH && BestCost > 0; Y += TagH)
			{
				Try(X0 - TagW, Y);
				Try(X0, Y);
				Try(X1 - TagW, Y);
				Try(X1, Y);
			}
			UsedTags.Add(Best);
			for (int32 y = FMath::Max(0, Best.Min.Y); y < FMath::Min(Height, Best.Max.Y); ++y)
			{
				for (int32 x = FMath::Max(0, Best.Min.X); x < FMath::Min(Width, Best.Max.X); ++x) Pixels[y * Width + x] = FColor(10, 12, 16, 255);
			}
			DrawBitmapText(Pixels, Width, Height, Number, Best.Min.X + 2 * TextScale, Best.Min.Y + 2 * TextScale, Color, TextScale);
		}

		// The key goes below the picture: number, widget and what is wrong, wrapped to the picture's width.
		struct FKeyLine
		{
			FString Text;
			FColor Color;
		};
		TArray<FKeyLine> Lines;
		const int32 MaxChars = FMath::Max(16, (Width - 16 * TextScale) / (6 * TextScale));
		for (int32 i = 0; i < Report.Findings.Num(); ++i)
		{
			const FUiLayoutFinding& F = Report.Findings[i];
			FString Line = FString::Printf(TEXT("%d"), i + 1);
			if (!F.WidgetName.IsEmpty()) Line += FString::Printf(TEXT(" [%s]"), *F.WidgetName);
			TArray<FString> Words;
			F.Message.ParseIntoArrayWS(Words);
			for (const FString& Word : Words)
			{
				if (Line.Len() + 1 + Word.Len() > MaxChars)
				{
					Lines.Add({ Line, ColorOf(F.Severity) });
					Line = TEXT("  ");
				}
				Line += TEXT(" ") + Word;
			}
			Lines.Add({ Line, ColorOf(F.Severity) });
		}
		const int32 LineH = 10 * TextScale;
		const int32 KeyTop = Height + 8 * TextScale;
		InOutHeight = KeyTop + Lines.Num() * LineH + 8 * TextScale;
		const int32 OldNum = Pixels.Num();
		Pixels.SetNumUninitialized(Width * InOutHeight);
		for (int32 i = OldNum; i < Pixels.Num(); ++i) Pixels[i] = FColor(10, 12, 16, 255);
		for (int32 i = 0; i < Lines.Num(); ++i)
		{
			DrawBitmapText(Pixels, Width, InOutHeight, Lines[i].Text, 8 * TextScale, KeyTop + i * LineH, Lines[i].Color, TextScale);
		}
	}
}

#endif // ADO_WITH_UMG_HUD
