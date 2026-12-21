// Copyright Solarian Industries LLC. MIT License.

#include "ADO/ADO_UmgHud.h"

#if ADO_WITH_UMG_HUD

#include "ADO/ADO_PngStrip.h"

#include "ImageCore.h"
#include "ImageUtils.h"
#include "Misc/Paths.h"

namespace ADO_NS
{
	namespace UmgHudInternal
	{
		float SrgbByteToLinear(uint8 C)
		{
			const float V = static_cast<float>(C) / 255.0f;
			return (V <= 0.04045f) ? (V / 12.92f) : FMath::Pow((V + 0.055f) / 1.055f, 2.4f);
		}

		float WcagRelativeLuminance(const FLinearColor& Lin)
		{
			return 0.2126f * Lin.R + 0.7152f * Lin.G + 0.0722f * Lin.B;
		}

		float WcagContrast(float L1, float L2)
		{
			const float Hi = FMath::Max(L1, L2);
			const float Lo = FMath::Min(L1, L2);
			return (Hi + 0.05f) / (Lo + 0.05f);
		}
	}

	FUmgHudOpticsReport RunUmgHudBufferDataOptics(
		const TArray<FColor>& RgbaPixels,
		int32 Width,
		int32 Height,
		const TArray<FColor>* OptionalHoverPixels,
		float MaxAllowedOuterWingLeakRatio,
		float MinWcagContrastRatio,
		float MaxAllowedHoverJitterPx,
		const FString& OptionalDiagnosticStripPngPath,
		bool bPremultipliedAlpha)
	{
		FUmgHudOpticsReport Report;
		Report.Width = Width;
		Report.Height = Height;

		const int64 PixelCount64 = static_cast<int64>(Width) * static_cast<int64>(Height);
		constexpr int64 MaxSafeHudPixels = (1LL << 28); // 268M px cap prevents 32-bit int overflow / heap OOB
		if (Width <= 0 || Height <= 0 || PixelCount64 <= 0 || PixelCount64 > MaxSafeHudPixels || static_cast<int64>(RgbaPixels.Num()) != PixelCount64)
		{
			Report.FailureCode = TEXT("HUD_INVALID_BUFFER");
			Report.SummaryLog = TEXT("[AgentDataOptics — UmgHud] Failed: Invalid RGBA buffer dimensions.");
			return Report;
		}
		if (OptionalHoverPixels != nullptr && static_cast<int64>(OptionalHoverPixels->Num()) != PixelCount64)
		{
			Report.FailureCode = TEXT("HUD_HOVER_DIMENSION_MISMATCH");
			Report.SummaryLog = TEXT("[AgentDataOptics — UmgHud] Failed: OptionalHoverPixels length does not match base RGBA buffer.");
			return Report;
		}
		const int32 TotalPixels = static_cast<int32>(PixelCount64);

		Report.AspectRatio = static_cast<float>(Width) / static_cast<float>(Height);
		Report.bIsUltrawideCanvas = (Report.AspectRatio >= 2.2f);

		// Centered 16:9 safe-zone inside ultrawide (e.g. 32:9 Dual-4K -> center 50% width)
		const float SafeHalfW = Report.bIsUltrawideCanvas ? (static_cast<float>(Height) * (16.0f / 9.0f) * 0.5f) : (static_cast<float>(Width) * 0.5f);
		const int32 SafeMinX = FMath::Clamp(FMath::RoundToInt(static_cast<float>(Width) * 0.5f - SafeHalfW), 0, Width);
		const int32 SafeMaxX = FMath::Clamp(FMath::RoundToInt(static_cast<float>(Width) * 0.5f + SafeHalfW), 0, Width);

		// Simulated Snow (#EAEFF5) and Dark Dungeon (#0E1015) backdrop luminances
		const FLinearColor SnowBg(UmgHudInternal::SrgbByteToLinear(234), UmgHudInternal::SrgbByteToLinear(239), UmgHudInternal::SrgbByteToLinear(245), 1.0f);
		const FLinearColor DungeonBg(UmgHudInternal::SrgbByteToLinear(14), UmgHudInternal::SrgbByteToLinear(16), UmgHudInternal::SrgbByteToLinear(21), 1.0f);
		const float SnowLum = UmgHudInternal::WcagRelativeLuminance(SnowBg);
		const float DungeonLum = UmgHudInternal::WcagRelativeLuminance(DungeonBg);

		double SnowContrastSum = 0.0;
		double DungeonContrastSum = 0.0;
		double BaseCx = 0.0, BaseCy = 0.0, BaseWeight = 0.0;
		TArray<float> PixLum;
		PixLum.Init(-1.0f, TotalPixels);

		for (int32 y = 0; y < Height; ++y)
		{
			for (int32 x = 0; x < Width; ++x)
			{
				const int32 Idx = y * Width + x;
				const FColor& Px = RgbaPixels[Idx];
				if (Px.A < 20) continue; // transparent background

				++Report.ActiveUiPixelCount;
				const float Alpha = static_cast<float>(Px.A) / 255.0f;
				// Use binary visibility mask weight (1.0) so hover opacity/glow changes never create fake layout jitter shifts!
				BaseCx += static_cast<double>(x);
				BaseCy += static_cast<double>(y);
				BaseWeight += 1.0;

				if (Report.bIsUltrawideCanvas && (x < SafeMinX || x >= SafeMaxX))
				{
					++Report.OuterWingLeakPixelCount;
				}

				const FLinearColor RawLin(
					UmgHudInternal::SrgbByteToLinear(Px.R),
					UmgHudInternal::SrgbByteToLinear(Px.G),
					UmgHudInternal::SrgbByteToLinear(Px.B),
					1.0f);
				FLinearColor StraightFg = RawLin;
				FLinearColor CompSnow;
				FLinearColor CompDungeon;
				if (bPremultipliedAlpha)
				{
					const float InvA = (Alpha > 1.0e-4f) ? (1.0f / Alpha) : 1.0f;
					StraightFg = FLinearColor(
						FMath::Clamp(RawLin.R * InvA, 0.0f, 1.0f),
						FMath::Clamp(RawLin.G * InvA, 0.0f, 1.0f),
						FMath::Clamp(RawLin.B * InvA, 0.0f, 1.0f),
						1.0f);
					CompSnow = FLinearColor(
						FMath::Clamp(RawLin.R + SnowBg.R * (1.0f - Alpha), 0.0f, 1.0f),
						FMath::Clamp(RawLin.G + SnowBg.G * (1.0f - Alpha), 0.0f, 1.0f),
						FMath::Clamp(RawLin.B + SnowBg.B * (1.0f - Alpha), 0.0f, 1.0f),
						1.0f);
					CompDungeon = FLinearColor(
						FMath::Clamp(RawLin.R + DungeonBg.R * (1.0f - Alpha), 0.0f, 1.0f),
						FMath::Clamp(RawLin.G + DungeonBg.G * (1.0f - Alpha), 0.0f, 1.0f),
						FMath::Clamp(RawLin.B + DungeonBg.B * (1.0f - Alpha), 0.0f, 1.0f),
						1.0f);
				}
				else
				{
					CompSnow = StraightFg * Alpha + SnowBg * (1.0f - Alpha);
					CompDungeon = StraightFg * Alpha + DungeonBg * (1.0f - Alpha);
				}

				if (Px.A >= 200)
				{
					PixLum[Idx] = UmgHudInternal::WcagRelativeLuminance(StraightFg);
				}
				SnowContrastSum += UmgHudInternal::WcagContrast(UmgHudInternal::WcagRelativeLuminance(CompSnow), SnowLum);
				DungeonContrastSum += UmgHudInternal::WcagContrast(UmgHudInternal::WcagRelativeLuminance(CompDungeon), DungeonLum);
			}
		}

		if (Report.ActiveUiPixelCount > 0)
		{
			Report.OuterWingLeakRatio = static_cast<float>(Report.OuterWingLeakPixelCount) / static_cast<float>(Report.ActiveUiPixelCount);
			Report.MeanWcagContrastOnSnow = static_cast<float>(SnowContrastSum / static_cast<double>(Report.ActiveUiPixelCount));
			Report.MeanWcagContrastOnDungeon = static_cast<float>(DungeonContrastSum / static_cast<double>(Report.ActiveUiPixelCount));
		}

		// Local foreground-vs-panel contrast (catches low-contrast text drawn inside high-contrast opaque panels).
		// Filter to actual on-edge stroke pixels (3x3 contrast >= 1.04) so outer AA halos in empty panel space
		// are excluded, measure full stroke-to-panel contrast across a 7x7 window (±3 px reaches full glyph core
		// and solid panel background), and take the true 10th percentile (P10) so bright borders cannot mask
		// illegible body text!
		TArray<float> InternalEdgeContrasts;
		if (Width >= 7 && Height >= 7)
		{
			InternalEdgeContrasts.Reserve(FMath::Min(Report.ActiveUiPixelCount / 4, 32768));
			for (int32 y = 3; y < Height - 3; ++y)
			{
				for (int32 x = 3; x < Width - 3; ++x)
				{
					const float C = PixLum[y * Width + x];
					if (C < 0.0f) continue;

					// Require a true high-frequency stroke edge (3x3 contrast >= 1.10 AND sharper than a smooth linear panel gradient)
					bool bAllOpaque3 = true;
					float Min3 = C, Max3 = C;
					for (int32 dy = -1; dy <= 1 && bAllOpaque3; ++dy)
					{
						const int32 Row = (y + dy) * Width;
						for (int32 dx = -1; dx <= 1; ++dx)
						{
							const float L = PixLum[Row + (x + dx)];
							if (L < 0.0f) { bAllOpaque3 = false; break; }
							Min3 = FMath::Min(Min3, L);
							Max3 = FMath::Max(Max3, L);
						}
					}
					if (!bAllOpaque3 || UmgHudInternal::WcagContrast(Max3, Min3) < 1.10f) continue;

					// Reject gentle monotonic background gradients (where 2nd derivative / Laplacian is near zero)
					const float LLeft = PixLum[y * Width + (x - 1)];
					const float LRight = PixLum[y * Width + (x + 1)];
					const float LUp = PixLum[(y - 1) * Width + x];
					const float LDown = PixLum[(y + 1) * Width + x];
					const float LapMag = FMath::Abs(4.0f * C - LLeft - LRight - LUp - LDown);
					if (LapMag < 0.008f) continue;

					bool bAllOpaque7 = true;
					float MinL = C, MaxL = C;
					for (int32 dy = -3; dy <= 3 && bAllOpaque7; ++dy)
					{
						const int32 Row = (y + dy) * Width;
						for (int32 dx = -3; dx <= 3; ++dx)
						{
							const float L = PixLum[Row + (x + dx)];
							if (L < 0.0f) { bAllOpaque7 = false; break; }
							MinL = FMath::Min(MinL, L);
							MaxL = FMath::Max(MaxL, L);
						}
					}
					if (bAllOpaque7)
					{
						const float LocalContrast = UmgHudInternal::WcagContrast(MaxL, MinL);
						if (LocalContrast >= 1.04f)
						{
							InternalEdgeContrasts.Add(LocalContrast);
						}
					}
				}
			}
		}
		Report.InternalEdgePixelCount = InternalEdgeContrasts.Num();
		if (InternalEdgeContrasts.Num() > 0)
		{
			InternalEdgeContrasts.Sort();
			Report.InternalTextWcagContrastP10 = InternalEdgeContrasts[InternalEdgeContrasts.Num() / 10];
		}

		if (OptionalHoverPixels)
		{
			int32 DiffPx = 0;
			int32 UnionActivePx = 0;
			double HovCx = 0.0, HovCy = 0.0, HovWeight = 0.0;
			for (int32 y = 0; y < Height; ++y)
			{
				for (int32 x = 0; x < Width; ++x)
				{
					const int32 Idx = y * Width + x;
					const FColor& A = RgbaPixels[Idx];
					const FColor& B = (*OptionalHoverPixels)[Idx];
					if (A.A >= 20 || B.A >= 20) ++UnionActivePx;
					if (B.A >= 20)
					{
						HovCx += static_cast<double>(x);
						HovCy += static_cast<double>(y);
						HovWeight += 1.0;
					}
					const int32 Delta = FMath::Abs(int32(A.R) - int32(B.R)) + FMath::Abs(int32(A.G) - int32(B.G)) +
						FMath::Abs(int32(A.B) - int32(B.B)) + FMath::Abs(int32(A.A) - int32(B.A));
					if (Delta > 24) ++DiffPx;
				}
			}
			Report.HoverPixelDiffRatio = (UnionActivePx > 0) ? FMath::Clamp(static_cast<float>(DiffPx) / static_cast<float>(UnionActivePx), 0.0f, 1.0f) : 0.0f;
			if (BaseWeight > 1.0 && HovWeight > 1.0)
			{
				const double Dx = (HovCx / HovWeight) - (BaseCx / BaseWeight);
				const double Dy = (HovCy / HovWeight) - (BaseCy / BaseWeight);
				Report.HoverCentroidShiftPx = static_cast<float>(FMath::Sqrt(Dx * Dx + Dy * Dy));
			}
			Report.bDetectedHoverLayoutJitter = (Report.HoverCentroidShiftPx > MaxAllowedHoverJitterPx);
		}

		Report.bDetectedOuterWingSafeZoneLeak = (Report.bIsUltrawideCanvas && Report.OuterWingLeakRatio > MaxAllowedOuterWingLeakRatio);
		Report.bDetectedLowContrastOnSnow = (Report.ActiveUiPixelCount > 0 && Report.MeanWcagContrastOnSnow < MinWcagContrastRatio);
		Report.bDetectedLowContrastOnDungeon = (Report.ActiveUiPixelCount > 0 && Report.MeanWcagContrastOnDungeon < MinWcagContrastRatio);
		Report.bDetectedLowInternalTextContrast = (Report.InternalEdgePixelCount >= 32 && Report.InternalTextWcagContrastP10 < MinWcagContrastRatio);

		if (Report.ActiveUiPixelCount == 0) Report.FailureCode = TEXT("HUD_EMPTY_TRANSPARENT_CANVAS");
		else if (Report.bDetectedOuterWingSafeZoneLeak) Report.FailureCode = TEXT("ULTRAWIDE_OUTER_WING_SAFEZONE_LEAK");
		else if (Report.bDetectedHoverLayoutJitter) Report.FailureCode = TEXT("HUD_HOVER_LAYOUT_JITTER");
		else if (Report.bDetectedLowInternalTextContrast) Report.FailureCode = TEXT("HUD_LOW_INTERNAL_TEXT_CONTRAST");
		else if (Report.bDetectedLowContrastOnSnow && Report.bDetectedLowContrastOnDungeon) Report.FailureCode = TEXT("HUD_LOW_WCAG_CONTRAST");

		Report.bPassed = Report.FailureCode.IsEmpty();

		if (!OptionalDiagnosticStripPngPath.IsEmpty())
		{
			TArray<FColor> Canvas;
			Canvas.SetNum(TotalPixels);
			for (int32 y = 0; y < Height; ++y)
			{
				for (int32 x = 0; x < Width; ++x)
				{
					const int32 Idx = y * Width + x;
					const FColor& Px = RgbaPixels[Idx];
					const bool bOuter = Report.bIsUltrawideCanvas && (x < SafeMinX || x >= SafeMaxX);
					const FColor Bg = bOuter ? FColor(42, 16, 22, 255) : FColor(26, 28, 34, 255);
					const float A = static_cast<float>(Px.A) / 255.0f;
					FColor Out;
					if (bPremultipliedAlpha)
					{
						Out = FColor(
							static_cast<uint8>(FMath::Clamp(Px.R + Bg.R * (1.0f - A), 0.0f, 255.0f)),
							static_cast<uint8>(FMath::Clamp(Px.G + Bg.G * (1.0f - A), 0.0f, 255.0f)),
							static_cast<uint8>(FMath::Clamp(Px.B + Bg.B * (1.0f - A), 0.0f, 255.0f)),
							255);
					}
					else
					{
						Out = FColor(
							static_cast<uint8>(FMath::Clamp(Px.R * A + Bg.R * (1.0f - A), 0.0f, 255.0f)),
							static_cast<uint8>(FMath::Clamp(Px.G * A + Bg.G * (1.0f - A), 0.0f, 255.0f)),
							static_cast<uint8>(FMath::Clamp(Px.B * A + Bg.B * (1.0f - A), 0.0f, 255.0f)),
							255);
					}
					if (bOuter && Px.A >= 20)
					{
						Out = FColor(255, 50, 190, 255); // highlight outer-wing leak pixels in magenta
					}
					Canvas[Idx] = Out;
				}
			}
			if (Report.bIsUltrawideCanvas)
			{
				DrawRectOutline(Canvas, Width, Height, SafeMinX, 2, FMath::Max(SafeMinX + 1, SafeMaxX - 1), Height - 3, FColor(60, 225, 115, 255), 2);
			}
			DrawBitmapText(
				Canvas, Width, Height,
				FString::Printf(TEXT("UMG HUD OPTICS: %s | %dX%d (%.2f:1) | LEAK=%.2f%% | SNOW=%.1f:1 DUNG=%.1f:1"),
					Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
					Width, Height, Report.AspectRatio, Report.OuterWingLeakRatio * 100.0f,
					Report.MeanWcagContrastOnSnow, Report.MeanWcagContrastOnDungeon),
				10, 10, Report.bPassed ? FColor(60, 225, 115, 255) : FColor(255, 75, 75, 255), 1);

			if (SaveColorBufferToPng(OptionalDiagnosticStripPngPath, Width, Height, Canvas))
			{
				Report.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(OptionalDiagnosticStripPngPath);
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — UmgHud] %s | %dx%d (%.2f:1) ActivePx=%d WingLeak=%d (%.2f%%) SnowWCAG=%.2f DungeonWCAG=%.2f InternalTextP10=%.2f HoverShift=%.2fpx"),
			Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
			Width, Height, Report.AspectRatio, Report.ActiveUiPixelCount,
			Report.OuterWingLeakPixelCount, Report.OuterWingLeakRatio * 100.0f,
			Report.MeanWcagContrastOnSnow, Report.MeanWcagContrastOnDungeon,
			Report.InternalTextWcagContrastP10, Report.HoverCentroidShiftPx);
		return Report;
	}

	FUmgHudOpticsReport RunUmgHudPngDataOptics(
		const FString& HudPngPath,
		const FString& OptionalHoverPngPath,
		float MaxAllowedOuterWingLeakRatio,
		float MinWcagContrastRatio,
		float MaxAllowedHoverJitterPx,
		const FString& OptionalDiagnosticStripPngPath)
	{
		FUmgHudOpticsReport Report;
		FImage Img;
		if (HudPngPath.IsEmpty() || !FImageUtils::LoadImage(*HudPngPath, Img))
		{
			Report.FailureCode = TEXT("HUD_PNG_LOAD_FAILED");
			Report.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — UmgHud] Failed to load PNG: %s"), *HudPngPath);
			return Report;
		}
		Img.ChangeFormat(ERawImageFormat::BGRA8, EGammaSpace::sRGB);
		const int32 W = Img.SizeX;
		const int32 H = Img.SizeY;
		const int64 PixelCount64 = static_cast<int64>(W) * static_cast<int64>(H);
		constexpr int64 MaxSafePngPixels = (1LL << 28);
		const int64 ExpectedBytes = PixelCount64 * static_cast<int64>(sizeof(FColor));
		if (W <= 0 || H <= 0 || PixelCount64 <= 0 || PixelCount64 > MaxSafePngPixels || Img.RawData.Num() < ExpectedBytes)
		{
			Report.FailureCode = TEXT("HUD_PNG_LOAD_FAILED");
			Report.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — UmgHud] Invalid decoded image dimensions (%dx%d, bytes=%lld): %s"),
				W, H, static_cast<int64>(Img.RawData.Num()), *HudPngPath);
			return Report;
		}
		TArray<FColor> Pixels;
		Pixels.SetNumUninitialized(static_cast<int32>(PixelCount64));
		FMemory::Memcpy(Pixels.GetData(), Img.RawData.GetData(), static_cast<SIZE_T>(ExpectedBytes));

		TArray<FColor> HoverPixels;
		const TArray<FColor>* HoverPtr = nullptr;
		if (!OptionalHoverPngPath.IsEmpty())
		{
			FImage HovImg;
			if (!FImageUtils::LoadImage(*OptionalHoverPngPath, HovImg))
			{
				Report.FailureCode = TEXT("HUD_HOVER_PNG_LOAD_FAILED");
				Report.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — UmgHud] Failed to load hover PNG: %s"), *OptionalHoverPngPath);
				return Report;
			}
			HovImg.ChangeFormat(ERawImageFormat::BGRA8, EGammaSpace::sRGB);
			if (HovImg.SizeX != W || HovImg.SizeY != H || HovImg.RawData.Num() < ExpectedBytes)
			{
				Report.FailureCode = TEXT("HUD_HOVER_DIMENSION_MISMATCH");
				Report.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — UmgHud] Hover PNG (%dx%d) does not match base HUD PNG (%dx%d)."),
					HovImg.SizeX, HovImg.SizeY, W, H);
				return Report;
			}
			HoverPixels.SetNumUninitialized(static_cast<int32>(PixelCount64));
			FMemory::Memcpy(HoverPixels.GetData(), HovImg.RawData.GetData(), static_cast<SIZE_T>(ExpectedBytes));
			HoverPtr = &HoverPixels;
		}

		return RunUmgHudBufferDataOptics(
			Pixels, W, H, HoverPtr,
			MaxAllowedOuterWingLeakRatio, MinWcagContrastRatio, MaxAllowedHoverJitterPx,
			OptionalDiagnosticStripPngPath);
	}
}

#endif // ADO_WITH_UMG_HUD
