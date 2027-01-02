// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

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
		float SrgbFloatToLinear(float V)
		{
			const float Clamped = FMath::Clamp(V, 0.0f, 1.0f);
			return (Clamped <= 0.04045f) ? (Clamped / 12.92f) : FMath::Pow((Clamped + 0.055f) / 1.055f, 2.4f);
		}

		float SrgbByteToLinear(uint8 C)
		{
			return SrgbFloatToLinear(static_cast<float>(C) / 255.0f);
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
		bool bPremultipliedAlpha,
		const TArray<FUmgHudRegion>* OptionalRegions)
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
		TArray<float> PixLumStraight;
		TArray<float> PixLumSnow;
		TArray<float> PixLumDungeon;
		PixLumStraight.Init(-1.0f, TotalPixels);
		PixLumSnow.Init(-1.0f, TotalPixels);
		PixLumDungeon.Init(-1.0f, TotalPixels);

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

				FLinearColor StraightFg;
				if (bPremultipliedAlpha)
				{
					const float InvA = (Alpha > 1.0e-4f) ? (1.0f / Alpha) : 1.0f;
					const float StraightSrgbR = FMath::Clamp((static_cast<float>(Px.R) / 255.0f) * InvA, 0.0f, 1.0f);
					const float StraightSrgbG = FMath::Clamp((static_cast<float>(Px.G) / 255.0f) * InvA, 0.0f, 1.0f);
					const float StraightSrgbB = FMath::Clamp((static_cast<float>(Px.B) / 255.0f) * InvA, 0.0f, 1.0f);
					StraightFg = FLinearColor(
						UmgHudInternal::SrgbFloatToLinear(StraightSrgbR),
						UmgHudInternal::SrgbFloatToLinear(StraightSrgbG),
						UmgHudInternal::SrgbFloatToLinear(StraightSrgbB),
						1.0f);
				}
				else
				{
					StraightFg = FLinearColor(
						UmgHudInternal::SrgbByteToLinear(Px.R),
						UmgHudInternal::SrgbByteToLinear(Px.G),
						UmgHudInternal::SrgbByteToLinear(Px.B),
						1.0f);
				}
				const FLinearColor CompSnow = StraightFg * Alpha + SnowBg * (1.0f - Alpha);
				const FLinearColor CompDungeon = StraightFg * Alpha + DungeonBg * (1.0f - Alpha);

				const float CompSnowLum = UmgHudInternal::WcagRelativeLuminance(CompSnow);
				const float CompDungeonLum = UmgHudInternal::WcagRelativeLuminance(CompDungeon);
				if (Px.A >= 64)
				{
					PixLumStraight[Idx] = UmgHudInternal::WcagRelativeLuminance(StraightFg);
					// Use composited Snow & Dungeon luminances continuously across all A >= 64 (~25% opacity and above,
					// identically equal to StraightLum at A == 255, with no discontinuous binary cliff).
					PixLumSnow[Idx] = CompSnowLum;
					PixLumDungeon[Idx] = CompDungeonLum;
				}
				SnowContrastSum += UmgHudInternal::WcagContrast(CompSnowLum, SnowLum);
				DungeonContrastSum += UmgHudInternal::WcagContrast(CompDungeonLum, DungeonLum);
			}
		}

		if (Report.ActiveUiPixelCount > 0)
		{
			Report.OuterWingLeakRatio = static_cast<float>(Report.OuterWingLeakPixelCount) / static_cast<float>(Report.ActiveUiPixelCount);
			Report.MeanWcagContrastOnSnow = static_cast<float>(SnowContrastSum / static_cast<double>(Report.ActiveUiPixelCount));
			Report.MeanWcagContrastOnDungeon = static_cast<float>(DungeonContrastSum / static_cast<double>(Report.ActiveUiPixelCount));
		}

		// Local foreground-vs-panel contrast (catches low-contrast text drawn inside opaque AND translucent panels, A >= 120).
		// Filter to actual on-edge color-contrast stroke pixels via PixLumStraight (3x3 contrast >= 1.10 and non-gradient
		// Laplacian) so uniform-color alpha drop shadows and AA halos are excluded, then measure full stroke-to-panel
		// contrast across a 7x7 window (min across Snow & Dungeon for translucent panels) and take P10.
		TArray<float> InternalEdgeContrasts;
		TArray<float> ShapeEdgeContrasts;
		TMap<FIntVector, FUmgHudContrastSpot> SpotCells; // region and 48 px cell
		TMap<FIntVector, int32> SpotHits;
		if (Width >= 7 && Height >= 7)
		{
			InternalEdgeContrasts.Reserve(FMath::Min(Report.ActiveUiPixelCount / 4, 32768));
			for (int32 y = 3; y < Height - 3; ++y)
			{
				for (int32 x = 3; x < Width - 3; ++x)
				{
					const float C = PixLumStraight[y * Width + x];
					if (C < 0.0f) continue;
					int32 RegionIdx = INDEX_NONE;
					if (OptionalRegions)
					{
						for (int32 r = OptionalRegions->Num() - 1; r >= 0 && RegionIdx == INDEX_NONE; --r)
						{
							if ((*OptionalRegions)[r].Rect.Contains(FIntPoint(x, y))) RegionIdx = r;
						}
						if (RegionIdx == INDEX_NONE) continue;
					}

					// Require a true high-frequency stroke edge (3x3 straight-color contrast >= 1.10 AND sharper than a linear gradient)
					bool bAllValid3 = true;
					float Min3 = C, Max3 = C;
					for (int32 dy = -1; dy <= 1 && bAllValid3; ++dy)
					{
						const int32 Row = (y + dy) * Width;
						for (int32 dx = -1; dx <= 1; ++dx)
						{
							const float L = PixLumStraight[Row + (x + dx)];
							if (L < 0.0f) { bAllValid3 = false; break; }
							Min3 = FMath::Min(Min3, L);
							Max3 = FMath::Max(Max3, L);
						}
					}
					if (!bAllValid3 || UmgHudInternal::WcagContrast(Max3, Min3) < 1.10f) continue;

					// Reject gentle monotonic background gradients (where 2nd derivative / Laplacian is near zero)
					const float LLeft = PixLumStraight[y * Width + (x - 1)];
					const float LRight = PixLumStraight[y * Width + (x + 1)];
					const float LUp = PixLumStraight[(y - 1) * Width + x];
					const float LDown = PixLumStraight[(y + 1) * Width + x];
					const float LapMag = FMath::Abs(4.0f * C - LLeft - LRight - LUp - LDown);
					const float RelLap = LapMag / (C + 0.05f);
					if (RelLap < 0.04f) continue;

					// Exclude decorative thin (1-2 px) long straight horizontal/vertical hairline separator rules
					// (e.g. subtle full-width button/menu dividers drawn over a uniform backing) from internal text
					// contrast sampling so crisp high-contrast menus (like white text on black separated by a 1 px
					// grey rule) do not false-fail HUD_LOW_INTERNAL_TEXT_CONTRAST, while still enforcing WCAG 2.1
					// SC 1.4.11 (>= 3:1) on filled low-contrast UI blocks/slots/buttons, hollow outlined UI box borders,
					// and short text strokes.
					{
						const float Gx = LRight - LLeft;
						const float Gy = LDown - LUp;
						const float HorizLap = FMath::Abs(2.0f * C - LLeft - LRight);
						const float VertLap = FMath::Abs(2.0f * C - LUp - LDown);
						// A horizontal hairline has strong vertical curvature (VertLap > HorizLap) and horizontal tangent (1,0)
						const bool bHorizRule = (VertLap > HorizLap) || (VertLap == HorizLap && FMath::Abs(Gy) >= FMath::Abs(Gx));
						const int32 Tx = bHorizRule ? 1 : 0;
						const int32 Ty = bHorizRule ? 0 : 1;
						const int32 Nx = -Ty;
						const int32 Ny = Tx;

						// Test backing uniformity at +/-3 px (strictly inside the 7x7 sampling window since
						// 3 <= x < Width-3 and 3 <= y < Height-3, and safely covers 1-3 px hairline strokes
						// without reaching past the 7x7 window into neighboring text/widgets).
						const float LPos3 = PixLumStraight[(y + Ny * 3) * Width + (x + Nx * 3)];
						const float LNeg3 = PixLumStraight[(y - Ny * 3) * Width + (x - Nx * 3)];
						const float LPos2 = PixLumStraight[(y + Ny * 2) * Width + (x + Nx * 2)];
						const float LNeg2 = PixLumStraight[(y - Ny * 2) * Width + (x - Nx * 2)];
						// Scale tolerances relative to the local 3x3 edge step so dark-mode UIs (where linear
						// luminance compresses sRGB 0..43 into [0.000, 0.025]) never swallow illegible dark-on-dark
						// text strokes or filled low-contrast UI cards/slots.
						const float EdgeDelta = FMath::Max(0.0f, Max3 - Min3);
						const float BackingTol = FMath::Min(0.02f, EdgeDelta * 0.25f);
						const float RunTol = FMath::Min(0.01f, EdgeDelta * 0.25f);
						const bool bUniformBacking3 = (LPos3 >= 0.0f && LNeg3 >= 0.0f && FMath::Abs(LPos3 - LNeg3) <= BackingTol);
						const bool bUniformBacking2 = (LPos2 >= 0.0f && LNeg2 >= 0.0f && FMath::Abs(LPos2 - LNeg2) <= BackingTol);
						if (bUniformBacking3 || bUniformBacking2)
						{
							const float BgLum = bUniformBacking3 ? (0.5f * (LPos3 + LNeg3)) : (0.5f * (LPos2 + LNeg2));
							const float LNextN = PixLumStraight[(y + Ny) * Width + (x + Nx)];
							const float LPrevN = PixLumStraight[(y - Ny) * Width + (x - Nx)];
							// Identify the hairline's own stroke luminance (farthest from BgLum among {C, LNextN, LPrevN})
							float LineLum = C;
							if (FMath::Abs(LNextN - BgLum) > FMath::Abs(LineLum - BgLum)) LineLum = LNextN;
							if (FMath::Abs(LPrevN - BgLum) > FMath::Abs(LineLum - BgLum)) LineLum = LPrevN;

							// On ultrawide canvases (e.g. 3840x1080), measure horizontal divider proportion against
							// the 16:9 safe-zone width (SafeMaxX - SafeMinX) rather than full monitor width,
							// while scanning up to the full canvas dimension so wide outlined box borders always reach their corners.
							const int32 SafeZoneW = FMath::Max(1, SafeMaxX - SafeMinX);
							const int32 AxisLen = bHorizRule ? SafeZoneW : Height;
							const int32 MinDividerRulePx = FMath::Max(200, AxisLen / 4);
							const int32 MaxScanPx = bHorizRule ? Width : Height;
							int32 StraightRun = 1;
							int32 EndX[2] = { x, x };
							int32 EndY[2] = { y, y };
							for (int32 Side = 0; Side < 2; ++Side)
							{
								const int32 Sign = (Side == 0) ? -1 : 1;
								for (int32 ts = 1; ts <= MaxScanPx; ++ts)
								{
									const int32 Rx = x + Tx * Sign * ts;
									const int32 Ry = y + Ty * Sign * ts;
									if (Rx < 1 || Rx >= Width - 1 || Ry < 1 || Ry >= Height - 1)
									{
										break;
									}
									const float RL = PixLumStraight[Ry * Width + Rx];
									const float RNext = PixLumStraight[(Ry + Ny) * Width + (Rx + Nx)];
									const float RPrev = PixLumStraight[(Ry - Ny) * Width + (Rx - Nx)];
									if (RL < 0.0f || RNext < 0.0f || RPrev < 0.0f ||
										FMath::Abs(RL - C) > RunTol ||
										FMath::Abs(RNext - LNextN) > RunTol ||
										FMath::Abs(RPrev - LPrevN) > RunTol)
									{
										EndX[Side] = Rx;
										EndY[Side] = Ry;
										break;
									}
									EndX[Side] = Rx;
									EndY[Side] = Ry;
									++StraightRun;
								}
							}
							if (StraightRun >= MinDividerRulePx)
							{
								// Reject hollow outlined UI box borders: if either straight-run endpoint (including
								// canvas-margin endpoints at x=0/Width-1 or y=0/Height-1) turns 90 deg into a
								// perpendicular stroke of the same LineLum (distinct from BgLum) for >= 6 px along
								// +N or -N, it is a rectangular box/button border (subject to WCAG 1.4.11), NOT a
								// standalone decorative divider rule!
								bool bFormsBoxCorner = false;
								if (FMath::Abs(LineLum - BgLum) > BackingTol)
								{
									auto HasPerpCornerAt = [&](int32 Cx, int32 Cy, int32 SignT) -> bool
									{
										for (int32 Shift = 1; Shift >= -1; --Shift)
										{
											const int32 Bx = Cx + Tx * SignT * Shift;
											const int32 By = Cy + Ty * SignT * Shift;
											if (Bx < 0 || Bx >= Width || By < 0 || By >= Height) continue;
											for (int32 NSign : { -1, 1 })
											{
												int32 PerpMatch = 0;
												for (int32 k = 2; k <= 8; ++k)
												{
													const int32 Px = Bx + Nx * NSign * k;
													const int32 Py = By + Ny * NSign * k;
													if (Px < 0 || Px >= Width || Py < 0 || Py >= Height) break;
													const float PL = PixLumStraight[Py * Width + Px];
													if (PL >= 0.0f && FMath::Abs(PL - LineLum) <= FMath::Max(RunTol, BackingTol))
													{
														++PerpMatch;
													}
													else
													{
														break;
													}
												}
												if (PerpMatch >= 6) return true;
											}
										}
										return false;
									};
									if (HasPerpCornerAt(EndX[0], EndY[0], -1) ||
										HasPerpCornerAt(EndX[1], EndY[1], 1))
									{
										bFormsBoxCorner = true;
									}
								}
								if (!bFormsBoxCorner) continue;
							}
						}
					}

					bool bAllValid7 = true;
					bool bHasOpaque7 = false;
					bool bHasTranslucent7 = false;
					float MinSnow = PixLumSnow[y * Width + x], MaxSnow = MinSnow;
					float MinDung = PixLumDungeon[y * Width + x], MaxDung = MinDung;
					for (int32 dy = -3; dy <= 3 && bAllValid7; ++dy)
					{
						const int32 Row = (y + dy) * Width;
						for (int32 dx = -3; dx <= 3; ++dx)
						{
							const int32 NIdx = Row + (x + dx);
							const float LS = PixLumSnow[NIdx];
							const float LD = PixLumDungeon[NIdx];
							if (LS < 0.0f || LD < 0.0f) { bAllValid7 = false; break; }
							const uint8 NA = RgbaPixels[NIdx].A;
							if (NA >= 200) bHasOpaque7 = true;
							else bHasTranslucent7 = true;
							MinSnow = FMath::Min(MinSnow, LS);
							MaxSnow = FMath::Max(MaxSnow, LS);
							MinDung = FMath::Min(MinDung, LD);
							MaxDung = FMath::Max(MaxDung, LD);
						}
					}
					if (bAllValid7)
					{
						// When a 7x7 window straddles opaque (A >= 200) and translucent (64 <= A < 200) pixels,
						// distinguish exterior panel drop shadows (including rounded/sharp corners) from foreground
						// glyphs or opaque child widgets inside translucent containers: an exterior drop shadow steps
						// outward along an 8-way ray through DARK translucent pixels (StraightLum <= 0.08, and if wider
						// than 12 px strictly decaying in alpha) to exterior transparency (A < 64), while the opposite
						// ray enters a solid opaque panel slab (>= 6 px deep and >= 3 px wide perpendicular to the ray).
						bool bIsExteriorPanelShadow = false;
						if (bHasOpaque7 && bHasTranslucent7)
						{
							constexpr int32 RayDirs[8][2] = {
								{ 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 },
								{ 1, 1 }, { -1, 1 }, { 1, -1 }, { -1, -1 }
							};
							constexpr int32 MaxShadowRayPx = 24;
							constexpr int32 SolidPanelRayPx = 10;
							for (int32 DirIdx = 0; DirIdx < 8; ++DirIdx)
							{
								const int32 StepX = RayDirs[DirIdx][0];
								const int32 StepY = RayDirs[DirIdx][1];

								bool bSawTranslucentOnRay = false;
								bool bHitExteriorTransparent = false;
								bool bAllShadowDark = true;
								bool bMonotonicNonIncreasingAlpha = true;
								int32 TranslucentRayLen = 0;
								uint8 FirstTransAlpha = 0;
								uint8 PrevTransAlpha = 255;
								for (int32 s = 1; s <= MaxShadowRayPx; ++s)
								{
									const int32 Rx = x + StepX * s;
									const int32 Ry = y + StepY * s;
									if (Rx < 0 || Rx >= Width || Ry < 0 || Ry >= Height)
									{
										if (bSawTranslucentOnRay) bHitExteriorTransparent = true;
										break;
									}
									const int32 RIdx = Ry * Width + Rx;
									const uint8 RA = RgbaPixels[RIdx].A;
									if (RA < 64)
									{
										if (bSawTranslucentOnRay) bHitExteriorTransparent = true;
										break;
									}
									if (RA < 200)
									{
										const float RStrLum = PixLumStraight[RIdx];
										if (RStrLum < 0.0f || RStrLum > 0.08f)
										{
											bAllShadowDark = false;
											break;
										}
										if (!bSawTranslucentOnRay)
										{
											FirstTransAlpha = RA;
										}
										else if (RA > PrevTransAlpha)
										{
											bMonotonicNonIncreasingAlpha = false;
										}
										PrevTransAlpha = RA;
										++TranslucentRayLen;
										bSawTranslucentOnRay = true;
									}
									else if (bSawTranslucentOnRay)
									{
										// Re-entered opaque region before reaching exterior transparency
										break;
									}
								}
								// Uniform bright or wide (> 12 px non-decaying) translucent container borders are NOT drop shadows!
								const bool bLooksLikeDropShadow = bHitExteriorTransparent && bAllShadowDark &&
									(TranslucentRayLen <= 12 || (bMonotonicNonIncreasingAlpha && PrevTransAlpha < FirstTransAlpha));
								if (!bLooksLikeDropShadow) continue;

								// Opposite side must enter & remain inside a solid 2D opaque panel slab (not a thin glyph stroke)
								int32 OpaqueSteps = 0;
								int32 FirstOpaqueStep = 0;
								bool bOppLeftOpaque = false;
								for (int32 s = 1; s <= SolidPanelRayPx; ++s)
								{
									const int32 Ox = x - StepX * s;
									const int32 Oy = y - StepY * s;
									if (Ox < 0 || Ox >= Width || Oy < 0 || Oy >= Height) break;
									const uint8 OA = RgbaPixels[Oy * Width + Ox].A;
									if (OA >= 200)
									{
										if (FirstOpaqueStep == 0) FirstOpaqueStep = s;
										++OpaqueSteps;
									}
									else if (OpaqueSteps > 0)
									{
										bOppLeftOpaque = true;
										break;
									}
								}
								if (OpaqueSteps >= 6 && !bOppLeftOpaque)
								{
									const int32 ProbeS = FirstOpaqueStep + 3;
									const int32 PxIn = x - StepX * ProbeS;
									const int32 PyIn = y - StepY * ProbeS;
									const int32 PerpX = -StepY;
									const int32 PerpY = StepX;
									const int32 P1x = PxIn + PerpX, P1y = PyIn + PerpY;
									const int32 P2x = PxIn - PerpX, P2y = PyIn - PerpY;
									const bool bWideOpaqueSlab =
										(P1x >= 0 && P1x < Width && P1y >= 0 && P1y < Height && RgbaPixels[P1y * Width + P1x].A >= 200) &&
										(P2x >= 0 && P2x < Width && P2y >= 0 && P2y < Height && RgbaPixels[P2y * Width + P2x].A >= 200);
									if (bWideOpaqueSlab)
									{
										bIsExteriorPanelShadow = true;
										break;
									}
								}
							}
						}

						if (!bIsExteriorPanelShadow)
						{
							const float LocalContrast = FMath::Min(
								UmgHudInternal::WcagContrast(MaxSnow, MinSnow),
								UmgHudInternal::WcagContrast(MaxDung, MinDung));
							if (LocalContrast >= 1.04f)
							{
								const bool bText = RegionIdx == INDEX_NONE || (*OptionalRegions)[RegionIdx].bIsText;
								(bText ? InternalEdgeContrasts : ShapeEdgeContrasts).Add(LocalContrast);
								if (LocalContrast < MinWcagContrastRatio)
								{
									const FIntVector Cell(RegionIdx, RegionIdx == INDEX_NONE ? x / 48 : 0, RegionIdx == INDEX_NONE ? y / 48 : 0);
									++SpotHits.FindOrAdd(Cell);
									FUmgHudContrastSpot& Spot = SpotCells.FindOrAdd(Cell);
									if (Spot.Contrast == 0.0f) Spot.Rect = FIntRect(x, y, x + 1, y + 1);
									Spot.Rect.Include(FIntPoint(x, y));
									Spot.Rect.Include(FIntPoint(x + 1, y + 1));
									Spot.bIsText = bText;
									if (RegionIdx != INDEX_NONE) Spot.WidgetName = (*OptionalRegions)[RegionIdx].WidgetName;
									// The strongest contrast at the spot is its real one: blurred glyph edges always read lower.
									if (LocalContrast > Spot.Contrast)
									{
										Spot.Contrast = LocalContrast;
										float Light = -1.0f, Dark = 2.0f;
										// The colour as it was set, without the alpha already multiplied in.
										auto ColorAt = [&](int32 N)
										{
											FColor C = RgbaPixels[N];
											if (bPremultipliedAlpha && C.A > 0)
											{
												C.R = static_cast<uint8>(FMath::Min(255, C.R * 255 / C.A));
												C.G = static_cast<uint8>(FMath::Min(255, C.G * 255 / C.A));
												C.B = static_cast<uint8>(FMath::Min(255, C.B * 255 / C.A));
											}
											return C;
										};
										for (int32 dy = -3; dy <= 3; ++dy)
										{
											for (int32 dx = -3; dx <= 3; ++dx)
											{
												const int32 N = (y + dy) * Width + x + dx;
												if (PixLumSnow[N] < 0.0f) continue; // too transparent to have been measured
												if (PixLumSnow[N] > Light) { Light = PixLumSnow[N]; Spot.Lighter = ColorAt(N); }
												if (PixLumSnow[N] < Dark) { Dark = PixLumSnow[N]; Spot.Darker = ColorAt(N); }
											}
										}
									}
								}
							}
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
		if (ShapeEdgeContrasts.Num() > 0)
		{
			ShapeEdgeContrasts.Sort();
			Report.ShapeWcagContrastP10 = ShapeEdgeContrasts[ShapeEdgeContrasts.Num() / 10];
			Report.bDetectedLowShapeContrast = ShapeEdgeContrasts.Num() >= 32 && Report.ShapeWcagContrastP10 < MinWcagContrastRatio;
		}
		for (const TPair<FIntVector, FUmgHudContrastSpot>& Pair : SpotCells)
		{
			if (SpotHits[Pair.Key] >= 8) Report.LowContrastSpots.Add(Pair.Value);
		}
		Report.LowContrastSpots.Sort([](const FUmgHudContrastSpot& A, const FUmgHudContrastSpot& B) { return A.Contrast < B.Contrast; });
		if (Report.LowContrastSpots.Num() > 8) Report.LowContrastSpots.SetNum(8);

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
					if (A.A >= 20 || B.A >= 20)
					{
						++UnionActivePx;
						const int32 Delta = FMath::Abs(int32(A.R) - int32(B.R)) + FMath::Abs(int32(A.G) - int32(B.G)) +
							FMath::Abs(int32(A.B) - int32(B.B)) + FMath::Abs(int32(A.A) - int32(B.A));
						if (Delta > 24) ++DiffPx;
					}
					if (B.A >= 20)
					{
						HovCx += static_cast<double>(x);
						HovCy += static_cast<double>(y);
						HovWeight += 1.0;
					}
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
		else if (Report.bDetectedLowShapeContrast) Report.FailureCode = TEXT("HUD_LOW_SHAPE_CONTRAST");
		else if (Report.bDetectedLowContrastOnSnow && Report.bDetectedLowContrastOnDungeon) Report.FailureCode = TEXT("HUD_LOW_WCAG_CONTRAST");

		Report.bPassed = Report.FailureCode.IsEmpty();

		if (!OptionalDiagnosticStripPngPath.IsEmpty())
		{
			const int32 HeaderScale = FMath::Clamp(Width / 960, 1, 3);
			const int32 BannerH = 12 + 7 * HeaderScale + 8;
			const int64 OutH64 = static_cast<int64>(Height) + static_cast<int64>(BannerH);
			const int64 OutPixels64 = static_cast<int64>(Width) * OutH64;
			if (OutH64 > 0 && OutH64 <= INT32_MAX && OutPixels64 > 0 && OutPixels64 <= MaxSafeHudPixels)
			{
				const int32 OutH = static_cast<int32>(OutH64);
				TArray<FColor> Canvas;
				Canvas.Init(FColor(14, 16, 22, 255), static_cast<int32>(OutPixels64));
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
							// Alpha-tint outer-wing leak pixels with magenta instead of solid opaque fill so the
							// actual leaked widgets remain visually identifiable inside the diagnostic strip.
							Out = FColor(
								static_cast<uint8>(FMath::Clamp(Out.R * 0.45f + 255.0f * 0.55f, 0.0f, 255.0f)),
								static_cast<uint8>(FMath::Clamp(Out.G * 0.45f + 40.0f * 0.55f, 0.0f, 255.0f)),
								static_cast<uint8>(FMath::Clamp(Out.B * 0.45f + 190.0f * 0.55f, 0.0f, 255.0f)),
								255);
						}
						Canvas[(y + BannerH) * Width + x] = Out;
					}
				}
				for (const FUmgHudContrastSpot& Spot : Report.LowContrastSpots)
				{
					DrawRectOutline(Canvas, Width, OutH, Spot.Rect.Min.X, Spot.Rect.Min.Y + BannerH, Spot.Rect.Max.X, Spot.Rect.Max.Y + BannerH, FColor(255, 60, 200, 255), 2);
				}
				if (Report.bIsUltrawideCanvas)
				{
					DrawRectOutline(Canvas, Width, OutH, SafeMinX, BannerH + 2, FMath::Max(SafeMinX + 1, SafeMaxX - 1), OutH - 3, FColor(60, 225, 115, 255), 2);
				}
				DrawBitmapText(
					Canvas, Width, OutH,
					FString::Printf(TEXT("UMG HUD OPTICS: %s | %dX%d (%.2f:1) | LEAK=%.2f%% | SNOW=%.1f:1 DUNG=%.1f:1"),
						Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
						Width, Height, Report.AspectRatio, Report.OuterWingLeakRatio * 100.0f,
						Report.MeanWcagContrastOnSnow, Report.MeanWcagContrastOnDungeon),
					10, 10, Report.bPassed ? FColor(60, 225, 115, 255) : FColor(255, 75, 75, 255), HeaderScale);

				if (SaveColorBufferToPng(OptionalDiagnosticStripPngPath, Width, OutH, Canvas))
				{
					Report.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(OptionalDiagnosticStripPngPath);
				}
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — UmgHud] %s | %dx%d (%.2f:1) ActivePx=%d WingLeak=%d (%.2f%%) SnowWCAG=%.2f DungeonWCAG=%.2f InternalTextP10=%.2f HoverShift=%.2fpx"),
			Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
			Width, Height, Report.AspectRatio, Report.ActiveUiPixelCount,
			Report.OuterWingLeakPixelCount, Report.OuterWingLeakRatio * 100.0f,
			Report.MeanWcagContrastOnSnow, Report.MeanWcagContrastOnDungeon,
			Report.InternalTextWcagContrastP10, Report.HoverCentroidShiftPx);
		for (const FUmgHudContrastSpot& Spot : Report.LowContrastSpots)
		{
			Report.SummaryLog += FString::Printf(TEXT("\n  Low contrast %.2f:1 in %s %s at (%d, %d), %dx%d px: #%02X%02X%02X on #%02X%02X%02X"),
				Spot.Contrast, Spot.bIsText ? TEXT("text") : TEXT("shape"), Spot.WidgetName.IsEmpty() ? TEXT("(unknown widget)") : *Spot.WidgetName,
				Spot.Rect.Min.X, Spot.Rect.Min.Y, Spot.Rect.Width(), Spot.Rect.Height(),
				Spot.Lighter.R, Spot.Lighter.G, Spot.Lighter.B, Spot.Darker.R, Spot.Darker.G, Spot.Darker.B);
		}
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
