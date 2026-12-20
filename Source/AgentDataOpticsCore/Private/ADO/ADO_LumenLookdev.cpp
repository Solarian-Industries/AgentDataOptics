// Copyright Solarian Industries LLC. MIT License.

#include "ADO/ADO_LumenLookdev.h"

#if ADO_WITH_LUMEN_LOOKDEV

#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Misc/Paths.h"

namespace ADO_NS
{
	FLumenLookdevReport RunLumenLookdevDataOptics(
		AActor* TargetActor,
		int32 Resolution,
		float MaxAllowedCoalRatio,
		float MaxAllowedSnowRatio,
		float MaxAllowedHdrClipRatio,
		float MaxAllowedGrazingGlareRatio,
		const FString& OptionalDiagnosticStripPngPath)
	{
		FLumenLookdevReport Report;
		if (!TargetActor || !TargetActor->GetWorld())
		{
			Report.SummaryLog = TEXT("[AgentDataOptics — LumenLookdev] Failed: TargetActor or World is null.");
			return Report;
		}

		Report.TargetName = TargetActor->GetName();
		const int32 SafeRes = FMath::Clamp(Resolution, 128, 1024);

		TArray<UPrimitiveComponent*> Comps;
		TArray<UPrimitiveComponent*> RawPrims;
		TargetActor->GetComponents<UPrimitiveComponent>(RawPrims);
		FBox Bounds(ForceInit);
		for (UPrimitiveComponent* P : RawPrims)
		{
			if (!P || !P->IsVisible() || !P->IsRegistered()) continue;
			Comps.Add(P);
			if (CheckComponentHasFallbackOrInvalidMaterial(P))
			{
				Report.bFallbackMaterialDetected = true;
			}
			Bounds += P->CalcBounds(P->GetComponentTransform()).GetBox();
		}
		if (Comps.Num() == 0)
		{
			Report.SummaryLog = TEXT("[AgentDataOptics — LumenLookdev] Failed: Actor has no visible primitive components.");
			return Report;
		}

		FCaptureSession Session(TargetActor->GetWorld(), SafeRes);
		Report.bUsedHardwareRhi = Session.HasHardwareRhi();
		Session.PrepareFrameForComponents(Comps);

		// Refine bounds from extracted geometry if available
		TArray<const FActualGpuMeshReadbackData*> Geoms;
		for (UPrimitiveComponent* P : Comps)
		{
			if (const FActualGpuMeshReadbackData* G = Session.GetOrReadGeometry(P))
			{
				Geoms.Add(G);
				for (const FVector& V : G->WorldPositions) Bounds += V;
			}
		}

		const FVector Center = Bounds.IsValid ? Bounds.GetCenter() : TargetActor->GetActorLocation();
		const float Span = Bounds.IsValid ? FMath::Max(static_cast<float>(Bounds.GetSize().GetMax()), 25.0f) : 100.0f;
		const FVector CamLoc = Center + FVector(0.0, Span * 2.2, Span * 0.25);
		const FRotator CamRot = (Center - CamLoc).Rotation();
		const FVector ViewDir = (CamLoc - Center).GetSafeNormal();

		FAovFrame Aov;
		if (Session.HasHardwareRhi())
		{
			Session.CaptureAovFrame(Comps, CamLoc, CamRot, /*bOrtho=*/false, 35.0f, /*bBase=*/true, /*bHdr=*/true, Aov);
		}
		else
		{
			FCaptureSession::SoftwareRasterizeAovFrame(Geoms, CamLoc, CamRot, /*bOrtho=*/false, 35.0f, SafeRes, Aov);
		}

		const int32 NumPx = Aov.Width * Aov.Height;
		TArray<bool> IsFg;
		IsFg.Init(false, NumPx);
		const float MaxFgDepth = Span * 6.0f;

		int32 FgCount = 0;
		int32 CrushedCount = 0;
		int32 GrazingCount = 0;
		int32 GrazingGlareCount = 0;
		TArray<float> HdrLums;
		HdrLums.Reserve(NumPx / 2);

		for (int32 i = 0; i < NumPx; ++i)
		{
			const float D = Aov.DepthPixels.IsValidIndex(i) ? Aov.DepthPixels[i].R : 0.0f;
			if (!FMath::IsFinite(D) || D <= 0.5f || D >= MaxFgDepth) continue;
			IsFg[i] = true;
			++FgCount;

			const float BaseLum = Aov.BaseColorPixels.IsValidIndex(i) ? LinearLuminance(Aov.BaseColorPixels[i]) : 0.25f;
			const float HdrLum = Aov.HdrColorPixels.IsValidIndex(i) ? LinearLuminance(Aov.HdrColorPixels[i]) : BaseLum;
			if (FMath::IsFinite(HdrLum))
			{
				HdrLums.Add(HdrLum);
				if (HdrLum < 0.005f) ++CrushedCount;
			}
			if (Aov.NormalPixels.IsValidIndex(i))
			{
				const FVector N(Aov.NormalPixels[i].R, Aov.NormalPixels[i].G, Aov.NormalPixels[i].B);
				const double NLen = N.Size();
				if (NLen > 0.1)
				{
					const double NdotV = FMath::Abs(FVector::DotProduct(N / NLen, ViewDir));
					if (NdotV < 0.35)
					{
						++GrazingCount;
						// Grazing Fresnel glare trap (e.g., matte fabric with Specular >= 0.20 washing out to silver-white)
						if (HdrLum > FMath::Max(BaseLum * 3.5f, 0.85f))
						{
							++GrazingGlareCount;
						}
					}
				}
			}
		}

		const FBaseColorStats Stats = EvaluateBaseColorAndHdrOptics(Aov.BaseColorPixels, Aov.HdrColorPixels, IsFg, Aov.Width, Aov.Height, Comps[0]);
		Report.ForegroundPixelCount = FgCount;
		Report.MeanBaseColorLuminance = Stats.MeanLuminance;
		Report.DarkCoalRatio = Stats.DarkCoalRatio;
		Report.BlownSnowRatio = Stats.BlownWhiteRatio;
		Report.HdrClippedHighlightRatio = Stats.HdrClippedRatio;
		Report.CheckerboardScore = Stats.CheckerboardScore;
		Report.bFallbackMaterialDetected = Report.bFallbackMaterialDetected || Stats.bFallbackDetected;
		Report.CrushedBlackRatio = (FgCount > 0) ? static_cast<float>(CrushedCount) / static_cast<float>(FgCount) : 0.0f;
		Report.GrazingFresnelGlareRatio = (GrazingCount > 0) ? static_cast<float>(GrazingGlareCount) / static_cast<float>(GrazingCount) : 0.0f;

		if (HdrLums.Num() >= 10)
		{
			HdrLums.Sort();
			const float P05 = FMath::Max(HdrLums[HdrLums.Num() / 20], 1e-4f);
			const float P95 = FMath::Max(HdrLums[(HdrLums.Num() * 95) / 100], P05);
			Report.EstimatedDynamicRangeStops = FMath::Log2(P95 / P05);
		}

		Report.bDetectedCoalAlbedoTrap = (Report.bUsedHardwareRhi && Report.DarkCoalRatio > MaxAllowedCoalRatio);
		Report.bDetectedSnowAlbedoTrap = (Report.bUsedHardwareRhi && Report.BlownSnowRatio > MaxAllowedSnowRatio);
		Report.bDetectedHdrClipping = (Report.bUsedHardwareRhi && Report.HdrClippedHighlightRatio > MaxAllowedHdrClipRatio);
		Report.bDetectedGrazingFresnelGlare = (Report.bUsedHardwareRhi && Report.GrazingFresnelGlareRatio > MaxAllowedGrazingGlareRatio);

		if (Report.bFallbackMaterialDetected) Report.FailureCode = TEXT("WORLD_GRID_FALLBACK_MATERIAL");
		else if (Report.bDetectedGrazingFresnelGlare) Report.FailureCode = TEXT("LUMEN_GRAZING_FRESNEL_GLARE");
		else if (Report.bDetectedHdrClipping) Report.FailureCode = TEXT("LUMEN_HDR_HIGHLIGHT_CLIPPING");
		else if (Report.bDetectedCoalAlbedoTrap) Report.FailureCode = TEXT("LUMEN_COAL_ALBEDO_TRAP");
		else if (Report.bDetectedSnowAlbedoTrap) Report.FailureCode = TEXT("LUMEN_SNOW_ALBEDO_TRAP");

		Report.bPassed = (FgCount > 0 && Report.FailureCode.IsEmpty());

		if (!OptionalDiagnosticStripPngPath.IsEmpty() && Aov.Width > 0)
		{
			const FString Footer = FString::Printf(
				TEXT("LUMEN LOOKDEV: %s | LUM=%.2f COAL=%.1f%% SNOW=%.1f%% CLIP=%.1f%% GLARE=%.1f%% DR=%.1fEV"),
				Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
				Report.MeanBaseColorLuminance, Report.DarkCoalRatio * 100.0f, Report.BlownSnowRatio * 100.0f,
				Report.HdrClippedHighlightRatio * 100.0f, Report.GrazingFresnelGlareRatio * 100.0f, Report.EstimatedDynamicRangeStops);
			if (ComposeDiagnosticStripPng(
				OptionalDiagnosticStripPngPath, Aov, Geoms.Num() > 0 ? Geoms[0] : nullptr,
				nullptr, nullptr, nullptr, nullptr, Report.bFallbackMaterialDetected, Footer))
			{
				Report.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(OptionalDiagnosticStripPngPath);
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — LumenLookdev] %s (%s, RHI=%s, FgPx=%d) | Lum=%.2f Coal=%.1f%% Snow=%.1f%% HdrClip=%.1f%% GrazingGlare=%.1f%% DR=%.1fEV"),
			*Report.TargetName, Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
			Report.bUsedHardwareRhi ? TEXT("GPU") : TEXT("CPU"), FgCount,
			Report.MeanBaseColorLuminance, Report.DarkCoalRatio * 100.0f, Report.BlownSnowRatio * 100.0f,
			Report.HdrClippedHighlightRatio * 100.0f, Report.GrazingFresnelGlareRatio * 100.0f, Report.EstimatedDynamicRangeStops);
		return Report;
	}
}

#endif // ADO_WITH_LUMEN_LOOKDEV
