// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_PngStrip.h"

#include "HAL/FileManager.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace ADO_NS
{
	namespace Internal
	{
		const TCHAR* GetGlyphRows5x7(TCHAR Ch)
		{
			switch (FChar::ToUpper(Ch))
			{
			case TEXT('A'): return TEXT("01110100011000111111100011000110001");
			case TEXT('B'): return TEXT("11110100011000111110100011000111110");
			case TEXT('C'): return TEXT("01111100001000010000100001000001111");
			case TEXT('D'): return TEXT("11110100011000110001100011000111110");
			case TEXT('E'): return TEXT("11111100001000011110100001000011111");
			case TEXT('F'): return TEXT("11111100001000011110100001000010000");
			case TEXT('G'): return TEXT("01111100001000010011100011000101111");
			case TEXT('H'): return TEXT("10001100011000111111100011000110001");
			case TEXT('I'): return TEXT("01110001000010000100001000010001110");
			case TEXT('J'): return TEXT("00111000100001000010100101001001100");
			case TEXT('K'): return TEXT("10001100101010011000101001001010001");
			case TEXT('L'): return TEXT("10000100001000010000100001000011111");
			case TEXT('M'): return TEXT("10001110111010110101100011000110001");
			case TEXT('N'): return TEXT("10001110011010110011100011000110001");
			case TEXT('O'): return TEXT("01110100011000110001100011000101110");
			case TEXT('P'): return TEXT("11110100011000111110100001000010000");
			case TEXT('Q'): return TEXT("01110100011000110001101011001001101");
			case TEXT('R'): return TEXT("11110100011000111110101001001010001");
			case TEXT('S'): return TEXT("01111100001000001110000010000111110");
			case TEXT('T'): return TEXT("11111001000010000100001000010000100");
			case TEXT('U'): return TEXT("10001100011000110001100011000101110");
			case TEXT('V'): return TEXT("10001100011000110001100010101000100");
			case TEXT('W'): return TEXT("10001100011000110101101011101110001");
			case TEXT('X'): return TEXT("10001100010101000100010101000110001");
			case TEXT('Y'): return TEXT("10001100010101000100001000010000100");
			case TEXT('Z'): return TEXT("11111000010001000100010001000011111");
			case TEXT('0'): return TEXT("01110100111010110101110011000101110");
			case TEXT('1'): return TEXT("00100011000010000100001000010001110");
			case TEXT('2'): return TEXT("01110100010000100110010001000011111");
			case TEXT('3'): return TEXT("11110000010000101110000010000111110");
			case TEXT('4'): return TEXT("00010001100101010010111110001000010");
			case TEXT('5'): return TEXT("11111100001111000001000011000101110");
			case TEXT('6'): return TEXT("01110100001111010001100011000101110");
			case TEXT('7'): return TEXT("11111000010001000100010000100001000");
			case TEXT('8'): return TEXT("01110100011000101110100011000101110");
			case TEXT('9'): return TEXT("01110100011000101111000010000101110");
			case TEXT(':'): return TEXT("00000001000010000000001000010000000");
			case TEXT('.'): return TEXT("00000000000000000000000000011000110");
			case TEXT(','): return TEXT("00000000000000000000000000010001000");
			case TEXT('-'): return TEXT("00000000000000011111000000000000000");
			case TEXT('+'): return TEXT("00000001000010011111001000010000000");
			case TEXT('/'): return TEXT("00001000100010000100010001000000000");
			case TEXT('|'): return TEXT("00100001000010000100001000010000100");
			case TEXT('('): return TEXT("00010001000100001000010000010000010");
			case TEXT(')'): return TEXT("01000001000001000010000100010001000");
			case TEXT('%'): return TEXT("11001110100010000100010111001100000");
			case TEXT('='): return TEXT("00000000001111100000111110000000000");
			case TEXT('_'): return TEXT("00000000000000000000000000000011111");
			case TEXT('['): return TEXT("01110010000100001000010000100001110");
			case TEXT(']'): return TEXT("01110000100001000010000100001001110");
			case TEXT('<'): return TEXT("00010001000100010000010000010000010");
			case TEXT('>'): return TEXT("01000001000001000001000100010001000");
			case TEXT('"'): return TEXT("01010010100101000000000000000000000");
			case TEXT('\''): return TEXT("00100001000010000000000000000000000");
			case TEXT('&'): return TEXT("01100100101010001000101011001001101");
			default:        return TEXT("00000000000000000000000000000000000");
			}
		}
	}

	bool SaveColorBufferToPng(const FString& FilePath, int32 Width, int32 Height, const TArray<FColor>& Pixels)
	{
		if (FilePath.IsEmpty() || Width <= 0 || Height <= 0 ||
			static_cast<int64>(Pixels.Num()) != static_cast<int64>(Width) * static_cast<int64>(Height))
		{
			return false;
		}
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(FilePath), true);
		FImageView ImageView(const_cast<FColor*>(Pixels.GetData()), Width, Height, ERawImageFormat::BGRA8);
		TArray64<uint8> PngBytes;
		return FImageUtils::CompressImage(PngBytes, TEXT("png"), ImageView) &&
			FFileHelper::SaveArrayToFile(PngBytes, *FilePath);
	}

	float LinearLuminance(const FLinearColor& C)
	{
		const float R = FMath::IsFinite(C.R) ? FMath::Max(0.0f, C.R) : 0.0f;
		const float G = FMath::IsFinite(C.G) ? FMath::Max(0.0f, C.G) : 0.0f;
		const float B = FMath::IsFinite(C.B) ? FMath::Max(0.0f, C.B) : 0.0f;
		return 0.2126f * R + 0.7152f * G + 0.0722f * B;
	}

	uint8 LinearToSrgbByte(float V)
	{
		if (!FMath::IsFinite(V) || V <= 0.0f) return 0;
		if (V >= 1.0f) return 255;
		const float S = (V <= 0.0031308f) ? (V * 12.92f) : (1.055f * FMath::Pow(V, 1.0f / 2.4f) - 0.055f);
		return static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(S * 255.0f), 0, 255));
	}

	FColor TonemapAcesToSrgb(const FLinearColor& Hdr)
	{
		auto Aces = [](float X) -> float
		{
			X = FMath::IsFinite(X) ? FMath::Max(0.0f, X) : 0.0f;
			return FMath::Clamp((X * (2.51f * X + 0.03f)) / (X * (2.43f * X + 0.59f) + 0.14f), 0.0f, 1.0f);
		};
		return FColor(
			LinearToSrgbByte(Aces(Hdr.R)),
			LinearToSrgbByte(Aces(Hdr.G)),
			LinearToSrgbByte(Aces(Hdr.B)),
			255);
	}

	void DrawBitmapText(
		TArray<FColor>& Canvas,
		int32 CanvasW,
		int32 CanvasH,
		const FString& Text,
		int32 StartX,
		int32 StartY,
		const FColor& Color,
		int32 Scale)
	{
		const int64 RequiredPx = static_cast<int64>(CanvasW) * static_cast<int64>(CanvasH);
		if (CanvasW <= 0 || CanvasH <= 0 || RequiredPx <= 0 || static_cast<int64>(Canvas.Num()) < RequiredPx)
		{
			return;
		}
		int32 CurX = StartX;
		const int32 SafeScale = FMath::Max(1, Scale);
		for (int32 i = 0; i < Text.Len(); ++i)
		{
			const TCHAR* Bits = Internal::GetGlyphRows5x7(Text[i]);
			for (int32 gy = 0; gy < 7; ++gy)
			{
				for (int32 gx = 0; gx < 5; ++gx)
				{
					if (Bits[gy * 5 + gx] == TEXT('1'))
					{
						for (int32 sy = 0; sy < SafeScale; ++sy)
						{
							const int32 Py = StartY + gy * SafeScale + sy;
							if (Py < 0 || Py >= CanvasH) continue;
							for (int32 sx = 0; sx < SafeScale; ++sx)
							{
								const int32 Px = CurX + gx * SafeScale + sx;
								if (Px >= 0 && Px < CanvasW)
								{
									Canvas[Py * CanvasW + Px] = Color;
								}
							}
						}
					}
				}
			}
			CurX += 6 * SafeScale;
		}
	}

	void DrawRectOutline(
		TArray<FColor>& Canvas,
		int32 CanvasW,
		int32 CanvasH,
		int32 MinX,
		int32 MinY,
		int32 MaxX,
		int32 MaxY,
		const FColor& Color,
		int32 Thickness)
	{
		const int64 RequiredPx = static_cast<int64>(CanvasW) * static_cast<int64>(CanvasH);
		if (CanvasW <= 0 || CanvasH <= 0 || RequiredPx <= 0 || static_cast<int64>(Canvas.Num()) < RequiredPx || MinX > MaxX || MinY > MaxY)
		{
			return;
		}
		const int32 T = FMath::Max(1, Thickness);
		for (int32 k = 0; k < T; ++k)
		{
			const int32 RawX0 = MinX + k;
			const int32 RawX1 = MaxX - k;
			const int32 RawY0 = MinY + k;
			const int32 RawY1 = MaxY - k;
			if (RawX0 > RawX1 || RawY0 > RawY1) break;

			const int32 ClampedX0 = FMath::Max(RawX0, 0);
			const int32 ClampedX1 = FMath::Min(RawX1, CanvasW - 1);
			if (ClampedX0 <= ClampedX1)
			{
				if (RawY0 >= 0 && RawY0 < CanvasH)
				{
					for (int32 x = ClampedX0; x <= ClampedX1; ++x) Canvas[RawY0 * CanvasW + x] = Color;
				}
				if (RawY1 >= 0 && RawY1 < CanvasH)
				{
					for (int32 x = ClampedX0; x <= ClampedX1; ++x) Canvas[RawY1 * CanvasW + x] = Color;
				}
			}
			const int32 ClampedY0 = FMath::Max(RawY0, 0);
			const int32 ClampedY1 = FMath::Min(RawY1, CanvasH - 1);
			if (ClampedY0 <= ClampedY1)
			{
				if (RawX0 >= 0 && RawX0 < CanvasW)
				{
					for (int32 y = ClampedY0; y <= ClampedY1; ++y) Canvas[y * CanvasW + RawX0] = Color;
				}
				if (RawX1 >= 0 && RawX1 < CanvasW)
				{
					for (int32 y = ClampedY0; y <= ClampedY1; ++y) Canvas[y * CanvasW + RawX1] = Color;
				}
			}
		}
	}

	void DrawLineSegment(
		TArray<FColor>& Canvas,
		int32 CanvasW,
		int32 CanvasH,
		int32 X0,
		int32 Y0,
		int32 X1,
		int32 Y1,
		const FColor& Color,
		int32 Thickness)
	{
		const int64 RequiredPx = static_cast<int64>(CanvasW) * static_cast<int64>(CanvasH);
		if (CanvasW <= 0 || CanvasH <= 0 || RequiredPx <= 0 || static_cast<int64>(Canvas.Num()) < RequiredPx)
		{
			return;
		}
		const int32 Steps = FMath::Max(1, FMath::Max(FMath::Abs(X1 - X0), FMath::Abs(Y1 - Y0)));
		const int32 HalfT = FMath::Max(0, Thickness / 2);
		for (int32 s = 0; s <= Steps; ++s)
		{
			const float T = static_cast<float>(s) / static_cast<float>(Steps);
			const int32 Px = FMath::RoundToInt(FMath::Lerp(static_cast<float>(X0), static_cast<float>(X1), T));
			const int32 Py = FMath::RoundToInt(FMath::Lerp(static_cast<float>(Y0), static_cast<float>(Y1), T));
			for (int32 dy = -HalfT; dy <= HalfT; ++dy)
			{
				const int32 yy = Py + dy;
				if (yy < 0 || yy >= CanvasH) continue;
				for (int32 dx = -HalfT; dx <= HalfT; ++dx)
				{
					const int32 xx = Px + dx;
					if (xx >= 0 && xx < CanvasW)
					{
						Canvas[yy * CanvasW + xx] = Color;
					}
				}
			}
		}
	}

	FColor ColorFromStrainRatio(float Ratio)
	{
		if (!FMath::IsFinite(Ratio))
		{
			return FColor(255, 0, 255, 255);
		}
		if (Ratio < 0.72f)
		{
			const float T = FMath::Clamp((0.72f - Ratio) / 0.42f, 0.0f, 1.0f);
			return FColor(
				static_cast<uint8>(FMath::Lerp(40.0f, 20.0f, T)),
				static_cast<uint8>(FMath::Lerp(145.0f, 65.0f, T)),
				static_cast<uint8>(FMath::Lerp(225.0f, 255.0f, T)),
				255);
		}
		if (Ratio <= 1.28f)
		{
			return FColor(44, 185, 108, 255);
		}
		const float T = FMath::Clamp((Ratio - 1.28f) / 1.15f, 0.0f, 1.0f);
		if (T < 0.5f)
		{
			const float U = T * 2.0f;
			return FColor(
				static_cast<uint8>(FMath::Lerp(235.0f, 250.0f, U)),
				static_cast<uint8>(FMath::Lerp(205.0f, 115.0f, U)),
				static_cast<uint8>(FMath::Lerp(38.0f, 24.0f, U)),
				255);
		}
		const float U = (T - 0.5f) * 2.0f;
		return FColor(
			255,
			static_cast<uint8>(FMath::Lerp(115.0f, 28.0f, U)),
			static_cast<uint8>(FMath::Lerp(24.0f, 36.0f, U)),
			255);
	}

	FColor ColorFromMillimetersRamp(float Mm, float MaxMm)
	{
		if (!FMath::IsFinite(Mm) || !FMath::IsFinite(MaxMm))
		{
			return FColor(255, 0, 255, 255);
		}
		const float T = FMath::Clamp(Mm / FMath::Max(MaxMm, 1.0f), 0.0f, 1.0f);
		if (T < 0.33f)
		{
			const float U = T / 0.33f;
			return FColor(
				static_cast<uint8>(FMath::Lerp(24.0f, 36.0f, U)),
				static_cast<uint8>(FMath::Lerp(36.0f, 178.0f, U)),
				static_cast<uint8>(FMath::Lerp(68.0f, 198.0f, U)),
				255);
		}
		if (T < 0.66f)
		{
			const float U = (T - 0.33f) / 0.33f;
			return FColor(
				static_cast<uint8>(FMath::Lerp(36.0f, 248.0f, U)),
				static_cast<uint8>(FMath::Lerp(178.0f, 198.0f, U)),
				static_cast<uint8>(FMath::Lerp(198.0f, 36.0f, U)),
				255);
		}
		const float U = (T - 0.66f) / 0.34f;
		return FColor(
			255,
			static_cast<uint8>(FMath::Lerp(198.0f, 52.0f, U)),
			static_cast<uint8>(FMath::Lerp(36.0f, 148.0f, U)),
			255);
	}

	FColor ColorFromSignedClearanceMm(float ClearanceMm, bool bIsSupportZone, float UpperLimitMm, float PokeFloorMm)
	{
		if (!FMath::IsFinite(ClearanceMm))
		{
			return FColor(255, 0, 255, 255); // Magenta error sentinel for NaN/Inf
		}
		if (ClearanceMm < PokeFloorMm)
		{
			return FColor(245, 36, 48, 255); // Red = Poke-through
		}
		if (ClearanceMm <= FMath::Min(12.0f, UpperLimitMm))
		{
			return FColor(44, 196, 112, 255); // Green = Tailored contact
		}
		if (bIsSupportZone && ClearanceMm > UpperLimitMm)
		{
			return FColor(255, 32, 224, 255); // Magenta = Support-zone floating hover!
		}
		if (ClearanceMm <= 30.0f)
		{
			return FColor(242, 198, 42, 255); // Yellow = Natural ease
		}
		return FColor(48, 188, 224, 255); // Muted Cyan = Free-drape clearance
	}

	FColor ShadeClayNormal(const FVector& WorldNormal, const FVector& CamFwd, const FVector& CamRight, const FVector& CamUp)
	{
		const FVector N = WorldNormal.GetSafeNormal();
		const FVector KeyDir = (-CamFwd * 0.72 + CamRight * 0.42 + CamUp * 0.55).GetSafeNormal();
		const FVector RimDir = (CamFwd * 0.35 - CamRight * 0.65 + CamUp * 0.67).GetSafeNormal();
		const float Key = FMath::Max(0.0f, static_cast<float>(FVector::DotProduct(N, KeyDir)));
		const float Rim = FMath::Pow(FMath::Max(0.0f, static_cast<float>(FVector::DotProduct(N, RimDir))), 2.5f) * 0.28f;
		const float Hemi = 0.18f + 0.12f * static_cast<float>(FVector::DotProduct(N, CamUp));
		const float Lum = FMath::Clamp(Hemi + Key * 0.72f + Rim, 0.0f, 1.0f);
		return FColor(
			LinearToSrgbByte(Lum * 0.96f),
			LinearToSrgbByte(Lum * 0.98f),
			LinearToSrgbByte(Lum * 1.02f),
			255);
	}

	FColor ShadeGlossyMatcapNormal(const FVector& WorldNormal, const FVector& CamFwd, const FVector& CamRight, const FVector& CamUp)
	{
		// Glossy dark-studio specular Matcap + subtle zebra-reflection bands:
		// exposes lumpy cheeks, pinched noses, and asymmetric AI sculpts 10x clearer than matte clay.
		const FVector N = WorldNormal.GetSafeNormal();
		const FVector V = (-CamFwd).GetSafeNormal();
		const float Nx = static_cast<float>(FVector::DotProduct(N, CamRight));
		const float Ny = static_cast<float>(FVector::DotProduct(N, CamUp));
		const float Nz = FMath::Max(0.0f, static_cast<float>(FVector::DotProduct(N, V)));

		const FVector L1 = (-CamFwd * 0.62 + CamRight * 0.48 + CamUp * 0.62).GetSafeNormal();
		const FVector L2 = (-CamFwd * 0.55 - CamRight * 0.68 + CamUp * 0.48).GetSafeNormal();
		const FVector H1 = (L1 + V).GetSafeNormal();
		const FVector H2 = (L2 + V).GetSafeNormal();

		const float Diff = 0.10f + 0.32f * FMath::Max(0.0f, static_cast<float>(FVector::DotProduct(N, L1)))
			+ 0.16f * FMath::Max(0.0f, static_cast<float>(FVector::DotProduct(N, L2)));
		const float Spec1 = FMath::Pow(FMath::Max(0.0f, static_cast<float>(FVector::DotProduct(N, H1))), 48.0f) * 1.35f;
		const float Spec2 = FMath::Pow(FMath::Max(0.0f, static_cast<float>(FVector::DotProduct(N, H2))), 32.0f) * 0.72f;
		const float Fresnel = FMath::Pow(1.0f - Nz, 3.0f) * 0.35f;
		// Subtle studio softbox reflection bands along view-space normal elevation
		const float Band = 0.06f * (0.5f + 0.5f * FMath::Sin((Ny * 11.0f + Nx * 3.5f) * PI));

		const float R = FMath::Clamp(Diff * 0.68f + Spec1 * 0.98f + Spec2 * 0.85f + Fresnel * 0.90f + Band, 0.0f, 1.0f);
		const float G = FMath::Clamp(Diff * 0.72f + Spec1 * 0.98f + Spec2 * 0.92f + Fresnel * 0.95f + Band, 0.0f, 1.0f);
		const float B = FMath::Clamp(Diff * 0.80f + Spec1 * 1.00f + Spec2 * 1.00f + Fresnel * 1.00f + Band * 1.15f, 0.0f, 1.0f);
		return FColor(LinearToSrgbByte(R), LinearToSrgbByte(G), LinearToSrgbByte(B), 255);
	}

	bool ComposeDiagnosticStripPng(
		const FString& OutputPngPath,
		const FAovFrame& Aov,
		const FActualGpuMeshReadbackData* TargetGeom,
		const TArray<float>* OptionalPerVertStrain,
		const TArray<float>* OptionalPerVertExcursionMm,
		const TArray<bool>* OptionalDefectMaskPixels,
		const TArray<bool>* OptionalHoverMaskPixels,
		bool bFallbackMaterialWarning,
		const FString& FooterSummaryText)
	{
		if (OutputPngPath.IsEmpty() || Aov.Width <= 0 || Aov.Height <= 0)
		{
			return false;
		}
		const int64 PanelPixelCount64 = static_cast<int64>(Aov.Width) * static_cast<int64>(Aov.Height);
		if (PanelPixelCount64 <= 0 || PanelPixelCount64 > MAX_int32 || Aov.DepthPixels.Num() != static_cast<int32>(PanelPixelCount64))
		{
			return false;
		}

		const int32 PanelW = Aov.Width;
		const int32 PanelH = Aov.Height;
		const int32 HeaderH = 26;
		const int32 FooterH = 26;
		const int32 Pad = 4;
		const int64 TotalW64 = static_cast<int64>(PanelW) * 4 + static_cast<int64>(Pad) * 5;
		const int64 TotalH64 = static_cast<int64>(HeaderH) + static_cast<int64>(PanelH) + static_cast<int64>(FooterH);
		if (TotalW64 <= 0 || TotalH64 <= 0 || TotalW64 > MAX_int32 || TotalH64 > MAX_int32 || (TotalW64 * TotalH64) > MAX_int32)
		{
			return false;
		}
		const int32 TotalW = static_cast<int32>(TotalW64);
		const int32 TotalH = static_cast<int32>(TotalH64);

		TArray<FColor> Canvas;
		Canvas.Init(FColor(18, 20, 26, 255), TotalW * TotalH);

		const FRotationMatrix CamBasis(Aov.CamRot);
		const FVector CamFwd = CamBasis.GetScaledAxis(EAxis::X);
		const FVector CamRight = CamBasis.GetScaledAxis(EAxis::Y);
		const FVector CamUp = CamBasis.GetScaledAxis(EAxis::Z);
		const double HalfOrtho = static_cast<double>(Aov.OrthoWidth) * 0.5;
		const double TanHalfFov = FMath::Tan(FMath::DegreesToRadians(static_cast<double>(Aov.FovDeg) * 0.5));

		const float DepthCeiling = 5.0e5f;
		double MinValidDepth = 1.0e12;
		double MaxValidDepth = 0.0;
		for (const FLinearColor& D : Aov.DepthPixels)
		{
			if (FMath::IsFinite(D.R) && D.R > 0.5f && D.R < DepthCeiling)
			{
				const double Dv = static_cast<double>(D.R);
				MinValidDepth = FMath::Min(MinValidDepth, Dv);
				MaxValidDepth = FMath::Max(MaxValidDepth, Dv);
			}
		}
		// Scale foreground depth acceptance window from actual TargetGeom span (or observed show-only depth span
		// when TargetGeom == nullptr) so large architectural/environment/destructible meshes (> 8m deep) never clip.
		double MaxObjDepthExtentCm = 800.0;
		if (TargetGeom && TargetGeom->WorldPositions.Num() > 0)
		{
			FBox GeomBounds(ForceInit);
			for (int32 vi = 0; vi < TargetGeom->WorldPositions.Num(); ++vi)
			{
				if (TargetGeom->ValidSectionVertexMask.IsValidIndex(vi) && !TargetGeom->ValidSectionVertexMask[vi]) continue;
				const FVector& WP = TargetGeom->WorldPositions[vi];
				if (!WP.ContainsNaN())
				{
					GeomBounds += WP;
				}
			}
			if (GeomBounds.IsValid)
			{
				MaxObjDepthExtentCm = FMath::Max(MaxObjDepthExtentCm, GeomBounds.GetSize().Size() * 1.5);
			}
		}
		else if (MinValidDepth < 1.0e11 && MaxValidDepth > MinValidDepth)
		{
			MaxObjDepthExtentCm = FMath::Clamp((MaxValidDepth - MinValidDepth) * 1.05 + 10.0, 800.0, 50000.0);
		}
		const double MaxFgDepth = (MinValidDepth < 1.0e11)
			? FMath::Min(MinValidDepth + MaxObjDepthExtentCm, static_cast<double>(DepthCeiling))
			: 1000.0;

		// Derive Panel 4's depth-relief upper bound from the foreground P95 depth span (flooring at 180 mm to
		// preserve calibrated millimeter parity on small anatomical/garment ROIs while preventing large
		// multi-meter buildings, columns, and props from saturating solid hot magenta).
		float AutoReliefMaxMm = 180.0f;
		if (!OptionalPerVertExcursionMm && MinValidDepth < 1.0e11)
		{
			TArray<float> FgReliefMm;
			FgReliefMm.Reserve(FMath::Min(PanelW * PanelH, 65536));
			for (const FLinearColor& D : Aov.DepthPixels)
			{
				if (FMath::IsFinite(D.R) && D.R > 0.5f && D.R < MaxFgDepth)
				{
					FgReliefMm.Add(static_cast<float>(FMath::Max(0.0, (static_cast<double>(D.R) - MinValidDepth) * 10.0)));
				}
			}
			if (FgReliefMm.Num() > 0)
			{
				FgReliefMm.Sort();
				const int32 P95Idx = static_cast<int32>(FMath::Clamp<int64>((static_cast<int64>(FgReliefMm.Num()) * 95) / 100, 0, FgReliefMm.Num() - 1));
				const float ReliefCeilingMm = FMath::Max(15000.0f, static_cast<float>(MaxObjDepthExtentCm * 10.0));
				AutoReliefMaxMm = FMath::Clamp(FgReliefMm[P95Idx] * 1.05f, 180.0f, ReliefCeilingMm);
			}
		}

		const int32 OffX[4] = { Pad, Pad * 2 + PanelW, Pad * 3 + PanelW * 2, Pad * 4 + PanelW * 3 };
		const TCHAR* FullTitles[4] = {
			TEXT("1: LIT / ALBEDO OPTICS"),
			TEXT("2: UNLIT G-BUFFER CLAY"),
			TEXT("3: STRAIN / POKE / HOVER"),
			TEXT("4: EXCURSION / RELIEF MM")
		};
		const TCHAR* CompactTitles[4] = {
			TEXT("1: LIT"),
			TEXT("2: CLAY"),
			TEXT("3: DEFECTS"),
			TEXT("4: RELIEF")
		};
		const TCHAR** Titles = (PanelW >= 160) ? FullTitles : CompactTitles;
		const int32 TitleScale = (PanelW >= 320) ? 2 : 1;
		for (int32 p = 0; p < 4; ++p)
		{
			DrawBitmapText(Canvas, TotalW, TotalH, Titles[p], OffX[p] + 6, (TitleScale == 2) ? 6 : 9, FColor(232, 238, 248, 255), TitleScale);
		}

		const bool bHasBase = (Aov.BaseColorPixels.Num() == PanelW * PanelH);
		const bool bHasHdr = (Aov.HdrColorPixels.Num() == PanelW * PanelH);
		const bool bHasNorm = (Aov.NormalPixels.Num() == PanelW * PanelH);

		TArray<uint8> FinalDefectPixels;
		FinalDefectPixels.SetNumZeroed(PanelW * PanelH);
		TArray<FColor> BasePanel4;
		if (OptionalPerVertExcursionMm != nullptr)
		{
			BasePanel4.SetNumUninitialized(PanelW * PanelH);
		}

		for (int32 y = 0; y < PanelH; ++y)
		{
			for (int32 x = 0; x < PanelW; ++x)
			{
				const int32 PIdx = y * PanelW + x;
				const float DepthCm = Aov.DepthPixels[PIdx].R;
				const bool bFg = FMath::IsFinite(DepthCm) && DepthCm > 0.5f && DepthCm < MaxFgDepth;
				const int32 DstY = HeaderH + y;

				FColor C1(24, 27, 34, 255);
				FColor C2(24, 27, 34, 255);
				FColor C3(24, 27, 34, 255);
				FColor C4(24, 27, 34, 255);

				if (bFg)
				{
					if (bHasHdr) C1 = TonemapAcesToSrgb(Aov.HdrColorPixels[PIdx]);
					else if (bHasBase)
					{
						const FLinearColor& B = Aov.BaseColorPixels[PIdx];
						C1 = FColor(LinearToSrgbByte(B.R), LinearToSrgbByte(B.G), LinearToSrgbByte(B.B), 255);
					}
					else C1 = FColor(160, 165, 175, 255);

					FVector WN = -CamFwd;
					if (bHasNorm)
					{
						const FLinearColor& NC = Aov.NormalPixels[PIdx];
						FVector Cand(NC.R, NC.G, NC.B);
						if (Cand.Normalize()) WN = Cand;
					}
					C2 = ShadeClayNormal(WN, CamFwd, CamRight, CamUp);
					C3 = FColor(44, 185, 108, 255);

					const float ReliefMm = static_cast<float>(FMath::Max(0.0, (static_cast<double>(DepthCm) - MinValidDepth) * 10.0));
					C4 = ColorFromMillimetersRamp(ReliefMm, AutoReliefMaxMm);
				}

				const bool bHoverPx = OptionalHoverMaskPixels && OptionalHoverMaskPixels->IsValidIndex(PIdx) && (*OptionalHoverMaskPixels)[PIdx];
				const bool bDefectPx = OptionalDefectMaskPixels && OptionalDefectMaskPixels->IsValidIndex(PIdx) && (*OptionalDefectMaskPixels)[PIdx];
				if (bHoverPx)
				{
					C3 = FColor(255, 32, 224, 255); // Electric Magenta = Floating / Hovering support gap
					FinalDefectPixels[PIdx] = 1u;
				}
				if (bDefectPx)
				{
					C3 = FColor(255, 42, 52, 255); // Bright Red = Poke-through / seam / fold defect
					FinalDefectPixels[PIdx] = 1u;
				}

				Canvas[DstY * TotalW + (OffX[0] + x)] = C1;
				Canvas[DstY * TotalW + (OffX[1] + x)] = C2;
				Canvas[DstY * TotalW + (OffX[2] + x)] = C3;
				Canvas[DstY * TotalW + (OffX[3] + x)] = C4;
				if (BasePanel4.IsValidIndex(PIdx))
				{
					BasePanel4[PIdx] = C4;
				}
			}
		}

		if (TargetGeom && TargetGeom->WorldPositions.Num() > 0 && TargetGeom->Indices.Num() >= 3 &&
			(OptionalPerVertStrain != nullptr || OptionalPerVertExcursionMm != nullptr))
		{
			TArray<float> ZBuf;
			ZBuf.Init(1.0e8f, PanelW * PanelH);
			const double Aspect = static_cast<double>(PanelW) / static_cast<double>(FMath::Max(1, PanelH));
			constexpr double NearClipCm = 0.5;

			struct FStripClipVert
			{
				double Rx = 0.0, Ry = 0.0, Depth = 0.0;
				float Strain = 1.0f;
				float ExcMm = -1.0f;
			};

			auto RasterizeStripTri = [&](const FStripClipVert& V0, const FStripClipVert& V1, const FStripClipVert& V2, bool bFolded, bool bAllValidExc)
			{
				auto ProjVert = [&](const FStripClipVert& V, double& Px, double& Py) -> bool
				{
					if (!FMath::IsFinite(V.Rx) || !FMath::IsFinite(V.Ry) || !FMath::IsFinite(V.Depth) || V.Depth < NearClipCm) return false;
					const double DenomX = Aov.bOrthographic ? FMath::Max(HalfOrtho, 1.0e-4) : FMath::Max(V.Depth * TanHalfFov, 1.0e-4);
					const double DenomY = FMath::Max(DenomX / FMath::Max(Aspect, 1.0e-4), 1.0e-4);
					const double UNdc = V.Rx / DenomX;
					const double VNdc = V.Ry / DenomY;
					Px = (UNdc * 0.5 + 0.5) * static_cast<double>(PanelW) - 0.5;
					Py = (0.5 - VNdc * 0.5) * static_cast<double>(PanelH) - 0.5;
					return FMath::IsFinite(Px) && FMath::IsFinite(Py);
				};

				double X0, Y0, X1, Y1, X2, Y2;
				if (!ProjVert(V0, X0, Y0) || !ProjVert(V1, X1, Y1) || !ProjVert(V2, X2, Y2)) return;
				const double Area = (X1 - X0) * (Y2 - Y0) - (Y1 - Y0) * (X2 - X0);
				if (!FMath::IsFinite(Area) || FMath::Abs(Area) < 1.0e-5) return;
				const double InvArea = 1.0 / Area;

				const double MaxCoordX = static_cast<double>(PanelW - 1);
				const double MaxCoordY = static_cast<double>(PanelH - 1);
				const double MinXd = FMath::Min3(X0, X1, X2);
				const double MaxXd = FMath::Max3(X0, X1, X2);
				const double MinYd = FMath::Min3(Y0, Y1, Y2);
				const double MaxYd = FMath::Max3(Y0, Y1, Y2);
				if (MaxXd < 0.0 || MinXd > MaxCoordX || MaxYd < 0.0 || MinYd > MaxCoordY) return;

				const int32 MinX = FMath::FloorToInt32(FMath::Clamp(MinXd, 0.0, MaxCoordX));
				const int32 MaxX = FMath::CeilToInt32(FMath::Clamp(MaxXd, 0.0, MaxCoordX));
				const int32 MinY = FMath::FloorToInt32(FMath::Clamp(MinYd, 0.0, MaxCoordY));
				const int32 MaxY = FMath::CeilToInt32(FMath::Clamp(MaxYd, 0.0, MaxCoordY));

				const double InvZ0 = 1.0 / V0.Depth;
				const double InvZ1 = 1.0 / V1.Depth;
				const double InvZ2 = 1.0 / V2.Depth;

				for (int32 Py = MinY; Py <= MaxY; ++Py)
				{
					for (int32 Px = MinX; Px <= MaxX; ++Px)
					{
						const double W0 = ((X1 - Px) * (Y2 - Py) - (Y1 - Py) * (X2 - Px)) * InvArea;
						const double W1 = ((X2 - Px) * (Y0 - Py) - (Y2 - Py) * (X0 - Px)) * InvArea;
						const double W2 = 1.0 - W0 - W1;
						if (W0 < -1.0e-4 || W1 < -1.0e-4 || W2 < -1.0e-4) continue;

						double DepthD = 0.0;
						double BW0 = W0, BW1 = W1, BW2 = W2;
						if (Aov.bOrthographic)
						{
							DepthD = W0 * V0.Depth + W1 * V1.Depth + W2 * V2.Depth;
						}
						else
						{
							const double InvZ = W0 * InvZ0 + W1 * InvZ1 + W2 * InvZ2;
							if (InvZ <= 1.0e-9) continue;
							DepthD = 1.0 / InvZ;
							BW0 = (W0 * InvZ0) * DepthD;
							BW1 = (W1 * InvZ1) * DepthD;
							BW2 = (W2 * InvZ2) * DepthD;
						}
						const float D = static_cast<float>(DepthD);
						if (!FMath::IsFinite(D) || D <= 0.5f) continue;

						const int32 PIdx = Py * PanelW + Px;
						if (D < ZBuf[PIdx])
						{
							ZBuf[PIdx] = D;
							const int32 DstY = HeaderH + Py;
							if (OptionalPerVertStrain)
							{
								const bool bAlreadyDefect = (OptionalDefectMaskPixels && OptionalDefectMaskPixels->IsValidIndex(PIdx) && (*OptionalDefectMaskPixels)[PIdx]);
								const bool bAlreadyHover = (OptionalHoverMaskPixels && OptionalHoverMaskPixels->IsValidIndex(PIdx) && (*OptionalHoverMaskPixels)[PIdx]);
								if (bFolded || bAlreadyDefect)
								{
									Canvas[DstY * TotalW + (OffX[2] + Px)] = FColor(255, 42, 52, 255);
									FinalDefectPixels[PIdx] = 1u;
								}
								else if (bAlreadyHover)
								{
									Canvas[DstY * TotalW + (OffX[2] + Px)] = FColor(255, 32, 224, 255);
									FinalDefectPixels[PIdx] = 1u;
								}
								else
								{
									const float S = static_cast<float>(BW0 * V0.Strain + BW1 * V1.Strain + BW2 * V2.Strain);
									Canvas[DstY * TotalW + (OffX[2] + Px)] = ColorFromStrainRatio(S);
									FinalDefectPixels[PIdx] = 0u;
								}
							}
							if (OptionalPerVertExcursionMm)
							{
								if (bAllValidExc)
								{
									const float E = static_cast<float>(BW0 * V0.ExcMm + BW1 * V1.ExcMm + BW2 * V2.ExcMm);
									Canvas[DstY * TotalW + (OffX[3] + Px)] = ColorFromMillimetersRamp(E, 40.0f);
								}
								else
								{
									// Closer non-ROI / sentinel triangle must occlude any farther excursion pixel
									// previously written in triangle order.
									const FColor BaseRelief = BasePanel4.IsValidIndex(PIdx)
										? BasePanel4[PIdx]
										: ColorFromMillimetersRamp(FMath::Max(0.0f, static_cast<float>((static_cast<double>(D) - MinValidDepth) * 10.0)), AutoReliefMaxMm);
									Canvas[DstY * TotalW + (OffX[3] + Px)] = BaseRelief;
								}
							}
						}
					}
				}
			};

			for (int32 t = 0; t + 2 < TargetGeom->Indices.Num(); t += 3)
			{
				const int32 I0 = static_cast<int32>(TargetGeom->Indices[t]);
				const int32 I1 = static_cast<int32>(TargetGeom->Indices[t + 1]);
				const int32 I2 = static_cast<int32>(TargetGeom->Indices[t + 2]);
				if (!TargetGeom->WorldPositions.IsValidIndex(I0) || !TargetGeom->WorldPositions.IsValidIndex(I1) || !TargetGeom->WorldPositions.IsValidIndex(I2)) continue;
				if ((TargetGeom->ValidSectionVertexMask.IsValidIndex(I0) && !TargetGeom->ValidSectionVertexMask[I0]) ||
					(TargetGeom->ValidSectionVertexMask.IsValidIndex(I1) && !TargetGeom->ValidSectionVertexMask[I1]) ||
					(TargetGeom->ValidSectionVertexMask.IsValidIndex(I2) && !TargetGeom->ValidSectionVertexMask[I2]))
				{
					continue;
				}
				const FVector& P0 = TargetGeom->WorldPositions[I0];
				const FVector& P1 = TargetGeom->WorldPositions[I1];
				const FVector& P2 = TargetGeom->WorldPositions[I2];
				if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN()) continue;

				const FVector RawCross = FVector::CrossProduct(P2 - P0, P1 - P0);
				FVector AvgN = FVector::ZeroVector;
				if (TargetGeom->WorldNormals.IsValidIndex(I0) && TargetGeom->WorldNormals.IsValidIndex(I1) && TargetGeom->WorldNormals.IsValidIndex(I2))
				{
					AvgN = (TargetGeom->WorldNormals[I0] + TargetGeom->WorldNormals[I1] + TargetGeom->WorldNormals[I2]).GetSafeNormal();
				}
				const bool bFolded = (RawCross.Size() < 1.0e-7) || (!AvgN.IsNearlyZero() && FVector::DotProduct(RawCross.GetSafeNormal(), AvgN) < -0.20);

				const float S0 = (OptionalPerVertStrain && OptionalPerVertStrain->IsValidIndex(I0)) ? (*OptionalPerVertStrain)[I0] : 1.0f;
				const float S1 = (OptionalPerVertStrain && OptionalPerVertStrain->IsValidIndex(I1)) ? (*OptionalPerVertStrain)[I1] : 1.0f;
				const float S2 = (OptionalPerVertStrain && OptionalPerVertStrain->IsValidIndex(I2)) ? (*OptionalPerVertStrain)[I2] : 1.0f;

				const float E0 = (OptionalPerVertExcursionMm && OptionalPerVertExcursionMm->IsValidIndex(I0)) ? (*OptionalPerVertExcursionMm)[I0] : -1.0f;
				const float E1 = (OptionalPerVertExcursionMm && OptionalPerVertExcursionMm->IsValidIndex(I1)) ? (*OptionalPerVertExcursionMm)[I1] : -1.0f;
				const float E2 = (OptionalPerVertExcursionMm && OptionalPerVertExcursionMm->IsValidIndex(I2)) ? (*OptionalPerVertExcursionMm)[I2] : -1.0f;
				const bool bAllValidExc = (E0 >= 0.0f && E1 >= 0.0f && E2 >= 0.0f);

				auto MakeClipVert = [&](const FVector& WPos, float S, float E) -> FStripClipVert
				{
					FStripClipVert CV;
					const FVector Rel = WPos - Aov.CamLoc;
					CV.Rx = FVector::DotProduct(Rel, CamRight);
					CV.Ry = FVector::DotProduct(Rel, CamUp);
					CV.Depth = FVector::DotProduct(Rel, CamFwd);
					CV.Strain = S;
					CV.ExcMm = E;
					return CV;
				};

				const FStripClipVert InPoly[3] = { MakeClipVert(P0, S0, E0), MakeClipVert(P1, S1, E1), MakeClipVert(P2, S2, E2) };
				FStripClipVert Clipped[4];
				int32 ClipCount = 0;
				for (int32 e = 0; e < 3; ++e)
				{
					const FStripClipVert& A = InPoly[e];
					const FStripClipVert& B = InPoly[(e + 1) % 3];
					const bool bAIn = (A.Depth >= NearClipCm);
					const bool bBIn = (B.Depth >= NearClipCm);
					if (bAIn && ClipCount < 4) Clipped[ClipCount++] = A;
					if (bAIn != bBIn && ClipCount < 4)
					{
						const double Alpha = (NearClipCm - A.Depth) / (B.Depth - A.Depth);
						FStripClipVert Mid;
						Mid.Rx = FMath::Lerp(A.Rx, B.Rx, Alpha);
						Mid.Ry = FMath::Lerp(A.Ry, B.Ry, Alpha);
						Mid.Depth = NearClipCm;
						Mid.Strain = FMath::Lerp(A.Strain, B.Strain, static_cast<float>(Alpha));
						Mid.ExcMm = FMath::Lerp(A.ExcMm, B.ExcMm, static_cast<float>(Alpha));
						Clipped[ClipCount++] = Mid;
					}
				}
				if (ClipCount >= 3)
				{
					RasterizeStripTri(Clipped[0], Clipped[1], Clipped[2], bFolded, bAllValidExc);
					if (ClipCount == 4)
					{
						RasterizeStripTri(Clipped[0], Clipped[2], Clipped[3], bFolded, bAllValidExc);
					}
				}
			}
		}

		int32 DefectMinX = PanelW, DefectMinY = PanelH, DefectMaxX = -1, DefectMaxY = -1;
		int32 DefectPixelCount = 0;
		for (int32 y = 0; y < PanelH; ++y)
		{
			for (int32 x = 0; x < PanelW; ++x)
			{
				if (FinalDefectPixels[y * PanelW + x] != 0u)
				{
					DefectMinX = FMath::Min(DefectMinX, x);
					DefectMinY = FMath::Min(DefectMinY, y);
					DefectMaxX = FMath::Max(DefectMaxX, x);
					DefectMaxY = FMath::Max(DefectMaxY, y);
					++DefectPixelCount;
				}
			}
		}

		if (bFallbackMaterialWarning)
		{
			DrawRectOutline(Canvas, TotalW, TotalH, OffX[0] + 2, HeaderH + 2, OffX[0] + PanelW - 3, HeaderH + PanelH - 3, FColor(255, 165, 24, 255), 3);
			const FString WarnLabel = TEXT("FALLBACK WORLDGRID");
			const int32 WarnScale = (WarnLabel.Len() * 12 + 20 <= PanelW) ? 2 : 1;
			DrawBitmapText(Canvas, TotalW, TotalH, WarnLabel, OffX[0] + 8, HeaderH + 10, FColor(255, 195, 42, 255), WarnScale);
		}
		if (DefectPixelCount > 0 && DefectMaxX >= DefectMinX && DefectMaxY >= DefectMinY)
		{
			const int32 PadBox = 8;
			DrawRectOutline(
				Canvas,
				TotalW,
				TotalH,
				OffX[2] + FMath::Max(0, DefectMinX - PadBox),
				HeaderH + FMath::Max(0, DefectMinY - PadBox),
				OffX[2] + FMath::Min(PanelW - 1, DefectMaxX + PadBox),
				HeaderH + FMath::Min(PanelH - 1, DefectMaxY + PadBox),
				FColor(38, 245, 255, 255),
				2);
		}

		const FString ClampedFooter = FooterSummaryText.Left(140);
		const int32 FooterScale = (ClampedFooter.Len() * 12 + Pad * 2 + 8 <= TotalW) ? 2 : 1;
		DrawBitmapText(Canvas, TotalW, TotalH, ClampedFooter, Pad + 4, HeaderH + PanelH + ((FooterScale == 2) ? 6 : 9), FColor(205, 218, 236, 255), FooterScale);
		return SaveColorBufferToPng(FPaths::ConvertRelativePathToFull(OutputPngPath), TotalW, TotalH, Canvas);
	}

	bool ComposeFaceRoiMatcapStripPng(
		const FString& OutputPngPath,
		const TArray<FAovFrame>& ViewFrames,
		const TArray<FString>& ViewLabels,
		const FString& FooterSummaryText)
	{
		if (OutputPngPath.IsEmpty() || ViewFrames.Num() == 0)
		{
			return false;
		}
		const int32 NumCols = FMath::Min(ViewFrames.Num(), 4);
		const int32 PanelW = ViewFrames[0].Width;
		const int32 PanelH = ViewFrames[0].Height;
		if (PanelW <= 0 || PanelH <= 0)
		{
			return false;
		}
		const int64 PanelPixels64 = static_cast<int64>(PanelW) * static_cast<int64>(PanelH);
		if (PanelPixels64 <= 0 || PanelPixels64 > MAX_int32)
		{
			return false;
		}

		const int32 HeaderH = 26;
		const int32 RowHdrH = 22;
		const int32 FooterH = 26;
		const int32 Pad = 4;
		const int64 TotalW64 = static_cast<int64>(NumCols) * static_cast<int64>(PanelW) + static_cast<int64>(NumCols + 1) * static_cast<int64>(Pad);
		const int64 TotalH64 = static_cast<int64>(HeaderH) + 2 * (static_cast<int64>(RowHdrH) + static_cast<int64>(PanelH)) + static_cast<int64>(Pad) + static_cast<int64>(FooterH);
		if (TotalW64 <= 0 || TotalH64 <= 0 || TotalW64 > MAX_int32 || TotalH64 > MAX_int32 || (TotalW64 * TotalH64) > MAX_int32)
		{
			return false;
		}
		const int32 TotalW = static_cast<int32>(TotalW64);
		const int32 TotalH = static_cast<int32>(TotalH64);

		TArray<FColor> Canvas;
		Canvas.Init(FColor(16, 18, 24, 255), TotalW * TotalH);

		auto PickScaleForWidth = [](const FString& Txt, int32 AvailW) -> int32
		{
			return (Txt.Len() * 12 <= AvailW) ? 2 : 1;
		};
		const int32 FullTextAvailW = TotalW - Pad * 2 - 8;
		const FString TopHeader = TEXT("FACE ROI AUTO-ZOOM: ROW 1 GLOSSY MATCAP | ROW 2 LIT PBR BEAUTY");
		const int32 TopHdrScale = PickScaleForWidth(TopHeader, FullTextAvailW);
		DrawBitmapText(Canvas, TotalW, TotalH, TopHeader, Pad + 4, (TopHdrScale == 2) ? 6 : 9, FColor(232, 238, 248, 255), TopHdrScale);

		const int32 Row1Y = HeaderH + RowHdrH;
		const int32 Row2Y = Row1Y + PanelH + Pad + RowHdrH;
		const FString Row1Hdr = TEXT("ROW 1: GLOSSY SPECULAR MATCAP (EXPOSES LUMPY CLAY & ASYMMETRY)");
		const int32 Row1HdrScale = PickScaleForWidth(Row1Hdr, FullTextAvailW);
		DrawBitmapText(Canvas, TotalW, TotalH, Row1Hdr, Pad + 4, HeaderH + ((Row1HdrScale == 2) ? 4 : 7), FColor(160, 212, 255, 255), Row1HdrScale);
		const FString Row2Hdr = TEXT("ROW 2: LIT PBR / BASECOLOR BEAUTY");
		const int32 Row2HdrScale = PickScaleForWidth(Row2Hdr, FullTextAvailW);
		DrawBitmapText(Canvas, TotalW, TotalH, Row2Hdr, Pad + 4, Row1Y + PanelH + Pad + ((Row2HdrScale == 2) ? 4 : 7), FColor(220, 226, 238, 255), Row2HdrScale);

		for (int32 c = 0; c < NumCols; ++c)
		{
			const FAovFrame& F = ViewFrames[c];
			if (F.Width != PanelW || F.Height != PanelH || F.DepthPixels.Num() != PanelW * PanelH) continue;

			const int32 BaseX = Pad + c * (PanelW + Pad);
			const FRotationMatrix CamBasis(F.CamRot);
			const FVector CamFwd = CamBasis.GetScaledAxis(EAxis::X);
			const FVector CamRight = CamBasis.GetScaledAxis(EAxis::Y);
			const FVector CamUp = CamBasis.GetScaledAxis(EAxis::Z);

			const float DepthCeiling = 5.0e5f;
			double MinD = 1.0e12;
			for (const FLinearColor& D : F.DepthPixels)
			{
				if (FMath::IsFinite(D.R) && D.R > 0.5f && D.R < DepthCeiling)
				{
					MinD = FMath::Min(MinD, static_cast<double>(D.R));
				}
			}
			const double MaxFgD = (MinD < 1.0e11) ? (MinD + 250.0) : 400.0;
			const bool bHasNorm = (F.NormalPixels.Num() == PanelW * PanelH);
			const bool bHasHdr = (F.HdrColorPixels.Num() == PanelW * PanelH);
			const bool bHasBase = (F.BaseColorPixels.Num() == PanelW * PanelH);

			for (int32 y = 0; y < PanelH; ++y)
			{
				for (int32 x = 0; x < PanelW; ++x)
				{
					const int32 Idx = y * PanelW + x;
					const float Depth = F.DepthPixels[Idx].R;
					const bool bFg = FMath::IsFinite(Depth) && Depth > 0.5f && Depth < MaxFgD;
					FColor MatcapCol(22, 24, 30, 255);
					FColor BeautyCol(22, 24, 30, 255);
					if (bFg)
					{
						FVector WN = -CamFwd;
						if (bHasNorm)
						{
							const FLinearColor& NC = F.NormalPixels[Idx];
							FVector Cand(NC.R, NC.G, NC.B);
							if (Cand.Normalize()) WN = Cand;
						}
						MatcapCol = ShadeGlossyMatcapNormal(WN, CamFwd, CamRight, CamUp);
						if (bHasHdr) BeautyCol = TonemapAcesToSrgb(F.HdrColorPixels[Idx]);
						else if (bHasBase)
						{
							const FLinearColor& B = F.BaseColorPixels[Idx];
							BeautyCol = FColor(LinearToSrgbByte(B.R), LinearToSrgbByte(B.G), LinearToSrgbByte(B.B), 255);
						}
						else BeautyCol = ShadeClayNormal(WN, CamFwd, CamRight, CamUp);
					}
					Canvas[(Row1Y + y) * TotalW + (BaseX + x)] = MatcapCol;
					Canvas[(Row2Y + y) * TotalW + (BaseX + x)] = BeautyCol;
				}
			}

			if (ViewLabels.IsValidIndex(c))
			{
				const int32 ViewScale = PickScaleForWidth(ViewLabels[c], PanelW - 16);
				DrawBitmapText(Canvas, TotalW, TotalH, ViewLabels[c], BaseX + 8, Row1Y + 8, FColor(236, 242, 250, 255), ViewScale);
				DrawBitmapText(Canvas, TotalW, TotalH, ViewLabels[c], BaseX + 8, Row2Y + 8, FColor(236, 242, 250, 255), ViewScale);
			}
		}

		const FString ClampedFooter = FooterSummaryText.Left(140);
		const int32 FooterScale = PickScaleForWidth(ClampedFooter, FullTextAvailW);
		DrawBitmapText(Canvas, TotalW, TotalH, ClampedFooter, Pad + 4, Row2Y + PanelH + ((FooterScale == 2) ? 6 : 9), FColor(205, 218, 236, 255), FooterScale);
		return SaveColorBufferToPng(FPaths::ConvertRelativePathToFull(OutputPngPath), TotalW, TotalH, Canvas);
	}
}
