// Copyright Solarian Industries LLC. MIT License.

#include "ADO/ADO_NiagaraVfx.h"

#if ADO_WITH_NIAGARA_VFX

#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
#include "Misc/Paths.h"

namespace ADO_NS
{
	FNiagaraVfxOpticsReport RunNiagaraVfxDataOptics(
		UPrimitiveComponent* VfxComponent,
		int32 Resolution,
		float MaxAllowedBoundsSpanCm,
		float MaxAllowedPeakHdrLuminance,
		float MaxAllowedOverbrightRatio,
		const FString& OptionalDiagnosticStripPngPath)
	{
		FNiagaraVfxOpticsReport Report;
		if (!VfxComponent || !VfxComponent->GetWorld())
		{
			Report.SummaryLog = TEXT("[AgentDataOptics — NiagaraVfx] Failed: VfxComponent or World is null.");
			return Report;
		}

		Report.ComponentName = VfxComponent->GetName();
		const int32 SafeRes = FMath::Clamp(Resolution, 128, 1024);

		const FBoxSphereBounds BSB = VfxComponent->CalcBounds(VfxComponent->GetComponentTransform());
		const FBox Bounds = BSB.GetBox();
		const FVector Center = Bounds.IsValid ? Bounds.GetCenter() : VfxComponent->GetComponentLocation();
		Report.BoundsSpanCm = Bounds.IsValid ? static_cast<float>(Bounds.GetSize().Size()) : 0.0f;
		Report.bDetectedBoundsExplosion = (!FMath::IsFinite(Report.BoundsSpanCm) || Report.BoundsSpanCm > MaxAllowedBoundsSpanCm);

		const float SafeSpan = FMath::Clamp(Report.BoundsSpanCm, 40.0f, 1500.0f);
		const FVector CamLoc = Center + FVector(0.0, SafeSpan * 1.9, SafeSpan * 0.25);
		const FRotator CamRot = (Center - CamLoc).Rotation();

		FCaptureSession Session(VfxComponent->GetWorld(), SafeRes);
		Report.bUsedHardwareRhi = Session.HasHardwareRhi();

		FAovFrame BgAov, VfxAov0, VfxAov1;
		if (Session.HasHardwareRhi())
		{
			const bool bWasVisible = VfxComponent->IsVisible();
			VfxComponent->SetVisibility(false, true);
			Session.CaptureAovFrame({}, CamLoc, CamRot, /*bOrtho=*/false, 45.0f, /*bBase=*/false, /*bHdr=*/true, BgAov);

			VfxComponent->SetVisibility(true, true);
			Session.CaptureAovFrame({ VfxComponent }, CamLoc, CamRot, /*bOrtho=*/false, 45.0f, /*bBase=*/false, /*bHdr=*/true, VfxAov0);

			VfxComponent->TickComponent(0.05f, LEVELTICK_All, nullptr);
			Session.CaptureAovFrame({ VfxComponent }, CamLoc, CamRot, /*bOrtho=*/false, 45.0f, /*bBase=*/false, /*bHdr=*/true, VfxAov1);
			VfxComponent->SetVisibility(bWasVisible, true);
		}
		else
		{
			// Software fallback (-NullRHI): rasterize extracted primitive geometry if present, else rely on finite bounds check
			FActualGpuMeshReadbackData Geom;
			if (ExtractActualWorldGeometryForPrimitive(VfxComponent, Geom) && Geom.WorldPositions.Num() > 0)
			{
				FCaptureSession::SoftwareRasterizeAovFrame({ &Geom }, CamLoc, CamRot, /*bOrtho=*/false, 45.0f, SafeRes, VfxAov0);
				VfxAov1 = VfxAov0;
			}
		}

		const int32 TotalPx = SafeRes * SafeRes;
		int32 ActivePx = 0;
		int32 OverbrightPx = 0;
		double TemporalSqSum = 0.0;
		int32 TemporalCount = 0;

		if (VfxAov0.HdrColorPixels.Num() == TotalPx)
		{
			for (int32 i = 0; i < TotalPx; ++i)
			{
				const FLinearColor& C0 = VfxAov0.HdrColorPixels[i];
				if (!FMath::IsFinite(C0.R) || !FMath::IsFinite(C0.G) || !FMath::IsFinite(C0.B))
				{
					++Report.NanOrInfPixelCount;
					continue;
				}
				const FLinearColor Bg = BgAov.HdrColorPixels.IsValidIndex(i) ? BgAov.HdrColorPixels[i] : FLinearColor::Black;
				const float Diff = FMath::Abs(C0.R - Bg.R) + FMath::Abs(C0.G - Bg.G) + FMath::Abs(C0.B - Bg.B);
				if (Diff > 0.03f)
				{
					++ActivePx;
					const float Lum = LinearLuminance(C0);
					Report.PeakHdrLuminance = FMath::Max(Report.PeakHdrLuminance, Lum);
					if (Lum > MaxAllowedPeakHdrLuminance * 0.5f)
					{
						++OverbrightPx;
					}
					if (VfxAov1.HdrColorPixels.IsValidIndex(i))
					{
						const FLinearColor& C1 = VfxAov1.HdrColorPixels[i];
						if (FMath::IsFinite(C1.R) && FMath::IsFinite(C1.G) && FMath::IsFinite(C1.B))
						{
							const double dR = C1.R - C0.R, dG = C1.G - C0.G, dB = C1.B - C0.B;
							TemporalSqSum += (dR * dR + dG * dG + dB * dB) / 3.0;
							++TemporalCount;
						}
					}
				}
			}
		}
		else if (VfxAov0.DepthPixels.Num() == TotalPx)
		{
			const float MaxFg = SafeSpan * 6.0f;
			for (int32 i = 0; i < TotalPx; ++i)
			{
				const float D = VfxAov0.DepthPixels[i].R;
				if (FMath::IsFinite(D) && D > 0.5f && D < MaxFg)
				{
					++ActivePx;
				}
			}
		}

		Report.DifferentialActivePixelCount = ActivePx;
		Report.ActiveScreenCoverageRatio = static_cast<float>(ActivePx) / static_cast<float>(FMath::Max(1, TotalPx));
		Report.OverbrightPixelRatio = (ActivePx > 0) ? static_cast<float>(OverbrightPx) / static_cast<float>(ActivePx) : 0.0f;
		Report.TemporalDeltaRms = (TemporalCount > 0) ? static_cast<float>(FMath::Sqrt(TemporalSqSum / static_cast<double>(TemporalCount))) : 0.0f;

		Report.bDetectedNanOrInfPixels = (Report.NanOrInfPixelCount > 0);
		Report.bDetectedOverbrightBlowout = (Report.PeakHdrLuminance > MaxAllowedPeakHdrLuminance || Report.OverbrightPixelRatio > MaxAllowedOverbrightRatio);
		Report.bDetectedInvisibleOrDeadEmitter = (Report.bUsedHardwareRhi && ActivePx == 0) || (!Report.bUsedHardwareRhi && Report.BoundsSpanCm < 0.1f && ActivePx == 0);

		if (Report.bDetectedNanOrInfPixels) Report.FailureCode = TEXT("VFX_NAN_OR_INF_SHADER_EXPLOSION");
		else if (Report.bDetectedBoundsExplosion) Report.FailureCode = TEXT("VFX_BOUNDS_EXPLOSION");
		else if (Report.bDetectedInvisibleOrDeadEmitter) Report.FailureCode = TEXT("VFX_INVISIBLE_OR_DEAD_EMITTER");
		else if (Report.bDetectedOverbrightBlowout) Report.FailureCode = TEXT("VFX_HDR_BLOOM_BLOWOUT");

		Report.bPassed = Report.FailureCode.IsEmpty();

		if (!OptionalDiagnosticStripPngPath.IsEmpty())
		{
			const int32 W = SafeRes * 2;
			const int32 H = SafeRes + 36;
			TArray<FColor> Canvas;
			Canvas.Init(FColor(16, 18, 22, 255), W * H);
			for (int32 y = 0; y < SafeRes; ++y)
			{
				for (int32 x = 0; x < SafeRes; ++x)
				{
					const int32 Idx = y * SafeRes + x;
					const FLinearColor C0 = VfxAov0.HdrColorPixels.IsValidIndex(Idx) ? VfxAov0.HdrColorPixels[Idx] : FLinearColor::Black;
					const FLinearColor Bg = BgAov.HdrColorPixels.IsValidIndex(Idx) ? BgAov.HdrColorPixels[Idx] : FLinearColor::Black;
					const bool bNan = !FMath::IsFinite(C0.R) || !FMath::IsFinite(C0.G) || !FMath::IsFinite(C0.B);
					Canvas[y * W + x] = bNan ? FColor(255, 0, 255, 255) : TonemapAcesToSrgb(C0);
					const float Diff = bNan ? 1.0f : FMath::Clamp((FMath::Abs(C0.R - Bg.R) + FMath::Abs(C0.G - Bg.G) + FMath::Abs(C0.B - Bg.B)) * 0.5f, 0.0f, 1.0f);
					Canvas[y * W + (SafeRes + x)] = bNan
						? FColor(255, 0, 255, 255)
						: FColor(static_cast<uint8>(Diff * 255.0f), static_cast<uint8>(Diff * 180.0f), static_cast<uint8>(Diff * 40.0f), 255);
				}
			}
			DrawBitmapText(Canvas, W, H, TEXT("1: VFX HDR"), 8, 8, FColor(235, 240, 248, 255), 1);
			DrawBitmapText(Canvas, W, H, TEXT("2: DIFFERENTIAL MASK"), SafeRes + 8, 8, FColor(235, 240, 248, 255), 1);
			DrawBitmapText(
				Canvas, W, H,
				FString::Printf(TEXT("VFX OPTICS: %s | ACTIVE=%d PX | PEAK=%.1f | BOUNDS=%.1fCM | NAN=%d"),
					Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
					Report.DifferentialActivePixelCount, Report.PeakHdrLuminance, Report.BoundsSpanCm, Report.NanOrInfPixelCount),
				8, SafeRes + 10, Report.bPassed ? FColor(60, 225, 115, 255) : FColor(245, 75, 75, 255), 1);
			if (SaveColorBufferToPng(OptionalDiagnosticStripPngPath, W, H, Canvas))
			{
				Report.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(OptionalDiagnosticStripPngPath);
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — NiagaraVfx] %s (%s, RHI=%s) | ActivePx=%d (%.1f%%) PeakHdr=%.2f Overbright=%.1f%% NanPx=%d Bounds=%.1fcm"),
			*Report.ComponentName, Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
			Report.bUsedHardwareRhi ? TEXT("GPU") : TEXT("CPU"),
			Report.DifferentialActivePixelCount, Report.ActiveScreenCoverageRatio * 100.0f,
			Report.PeakHdrLuminance, Report.OverbrightPixelRatio * 100.0f,
			Report.NanOrInfPixelCount, Report.BoundsSpanCm);
		return Report;
	}
}

#endif // ADO_WITH_NIAGARA_VFX
