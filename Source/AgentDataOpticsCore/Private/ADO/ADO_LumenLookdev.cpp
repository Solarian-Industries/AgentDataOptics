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
		const float MaxFgDepth = Span * 6.0f;

		// 3-angle orbit (0 deg Front Key, 120 deg 3/4 Rim, 240 deg Rear Shadow-Side)
		static const float OrbitAnglesDeg[3] = { 0.0f, 120.0f, 240.0f };
		FAovFrame StripAov;
		int32 TotalFgCount = 0;
		double BaseLumWeightedSum = 0.0;
		TArray<float> AllHdrLums;

		for (int32 v = 0; v < 3; ++v)
		{
			const float Rad = FMath::DegreesToRadians(OrbitAnglesDeg[v]);
			const FVector CamLoc = Center + FVector(FMath::Sin(Rad) * Span * 2.2, FMath::Cos(Rad) * Span * 2.2, Span * 0.25);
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

			int32 ViewFgCount = 0;
			int32 CrushedCount = 0;
			int32 GrazingCount = 0;
			int32 GrazingGlareCount = 0;

			for (int32 i = 0; i < NumPx; ++i)
			{
				if (Aov.HdrColorPixels.IsValidIndex(i))
				{
					const FLinearColor& Hc = Aov.HdrColorPixels[i];
					if (!FMath::IsFinite(Hc.R) || !FMath::IsFinite(Hc.G) || !FMath::IsFinite(Hc.B))
					{
						++Report.NanOrInfPixelCount;
					}
				}
				const float D = Aov.DepthPixels.IsValidIndex(i) ? Aov.DepthPixels[i].R : 0.0f;
				if (!FMath::IsFinite(D) || D <= 0.5f || D >= MaxFgDepth) continue;
				IsFg[i] = true;
				++ViewFgCount;

				const float BaseLum = Aov.BaseColorPixels.IsValidIndex(i) ? LinearLuminance(Aov.BaseColorPixels[i]) : 0.25f;
				const float HdrLum = Aov.HdrColorPixels.IsValidIndex(i) ? LinearLuminance(Aov.HdrColorPixels[i]) : BaseLum;
				if (FMath::IsFinite(HdrLum))
				{
					AllHdrLums.Add(HdrLum);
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
							if (HdrLum > FMath::Max(BaseLum * 3.5f, 0.85f))
							{
								++GrazingGlareCount;
							}
						}
					}
				}
			}

			const FBaseColorStats Stats = EvaluateBaseColorAndHdrOptics(Aov.BaseColorPixels, Aov.HdrColorPixels, IsFg, Aov.Width, Aov.Height, Comps[0]);
			TotalFgCount += ViewFgCount;
			BaseLumWeightedSum += static_cast<double>(Stats.MeanLuminance) * static_cast<double>(ViewFgCount);
			Report.DarkCoalRatio = FMath::Max(Report.DarkCoalRatio, Stats.DarkCoalRatio);
			Report.BlownSnowRatio = FMath::Max(Report.BlownSnowRatio, Stats.BlownWhiteRatio);
			Report.HdrClippedHighlightRatio = FMath::Max(Report.HdrClippedHighlightRatio, Stats.HdrClippedRatio);
			Report.CheckerboardScore = FMath::Max(Report.CheckerboardScore, Stats.CheckerboardScore);
			Report.bFallbackMaterialDetected = Report.bFallbackMaterialDetected || Stats.bFallbackDetected;
			const float ViewCrushed = (ViewFgCount > 0) ? static_cast<float>(CrushedCount) / static_cast<float>(ViewFgCount) : 0.0f;
			const float ViewGlare = (GrazingCount > 0) ? static_cast<float>(GrazingGlareCount) / static_cast<float>(GrazingCount) : 0.0f;
			Report.CrushedBlackRatio = FMath::Max(Report.CrushedBlackRatio, ViewCrushed);
			Report.GrazingFresnelGlareRatio = FMath::Max(Report.GrazingFresnelGlareRatio, ViewGlare);
			++Report.EvaluatedViewCount;

			if (v == 0)
			{
				StripAov = MoveTemp(Aov);
			}
		}

		Report.ForegroundPixelCount = TotalFgCount;
		Report.MeanBaseColorLuminance = (TotalFgCount > 0) ? static_cast<float>(BaseLumWeightedSum / static_cast<double>(TotalFgCount)) : 0.0f;

		if (AllHdrLums.Num() >= 10)
		{
			AllHdrLums.Sort();
			const float P05 = FMath::Max(AllHdrLums[AllHdrLums.Num() / 20], 1e-4f);
			const float P95 = FMath::Max(AllHdrLums[(AllHdrLums.Num() * 95) / 100], P05);
			Report.EstimatedDynamicRangeStops = FMath::Log2(P95 / P05);
		}

		Report.bDetectedNanOrInfFireflies = (Report.NanOrInfPixelCount > 0);
		Report.bDetectedCoalAlbedoTrap = (Report.bUsedHardwareRhi && Report.DarkCoalRatio > MaxAllowedCoalRatio);
		Report.bDetectedSnowAlbedoTrap = (Report.bUsedHardwareRhi && Report.BlownSnowRatio > MaxAllowedSnowRatio);
		Report.bDetectedHdrClipping = (Report.bUsedHardwareRhi && Report.HdrClippedHighlightRatio > MaxAllowedHdrClipRatio);
		Report.bDetectedGrazingFresnelGlare = (Report.bUsedHardwareRhi && Report.GrazingFresnelGlareRatio > MaxAllowedGrazingGlareRatio);

		if (Report.bDetectedNanOrInfFireflies) Report.FailureCode = TEXT("LUMEN_NAN_OR_INF_FIREFLIES");
		else if (Report.bFallbackMaterialDetected) Report.FailureCode = TEXT("WORLD_GRID_FALLBACK_MATERIAL");
		else if (Report.bDetectedGrazingFresnelGlare) Report.FailureCode = TEXT("LUMEN_GRAZING_FRESNEL_GLARE");
		else if (Report.bDetectedHdrClipping) Report.FailureCode = TEXT("LUMEN_HDR_HIGHLIGHT_CLIPPING");
		else if (Report.bDetectedCoalAlbedoTrap) Report.FailureCode = TEXT("LUMEN_COAL_ALBEDO_TRAP");
		else if (Report.bDetectedSnowAlbedoTrap) Report.FailureCode = TEXT("LUMEN_SNOW_ALBEDO_TRAP");

		Report.bPassed = (TotalFgCount > 0 && Report.FailureCode.IsEmpty());

		if (!OptionalDiagnosticStripPngPath.IsEmpty() && StripAov.Width > 0)
		{
			const FString Footer = FString::Printf(
				TEXT("LUMEN LOOKDEV (%dV): %s | LUM=%.2f COAL=%.1f%% SNOW=%.1f%% CLIP=%.1f%% GLARE=%.1f%% NAN=%d DR=%.1fEV"),
				Report.EvaluatedViewCount, Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
				Report.MeanBaseColorLuminance, Report.DarkCoalRatio * 100.0f, Report.BlownSnowRatio * 100.0f,
				Report.HdrClippedHighlightRatio * 100.0f, Report.GrazingFresnelGlareRatio * 100.0f,
				Report.NanOrInfPixelCount, Report.EstimatedDynamicRangeStops);
			if (ComposeDiagnosticStripPng(
				OptionalDiagnosticStripPngPath, StripAov, Geoms.Num() > 0 ? Geoms[0] : nullptr,
				nullptr, nullptr, nullptr, nullptr, Report.bFallbackMaterialDetected, Footer))
			{
				Report.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(OptionalDiagnosticStripPngPath);
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — LumenLookdev] %s (%s, %d views, RHI=%s, FgPx=%d) | Lum=%.2f Coal=%.1f%% Snow=%.1f%% HdrClip=%.1f%% GrazingGlare=%.1f%% NanPx=%d DR=%.1fEV"),
			*Report.TargetName, Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
			Report.EvaluatedViewCount, Report.bUsedHardwareRhi ? TEXT("GPU") : TEXT("CPU"), TotalFgCount,
			Report.MeanBaseColorLuminance, Report.DarkCoalRatio * 100.0f, Report.BlownSnowRatio * 100.0f,
			Report.HdrClippedHighlightRatio * 100.0f, Report.GrazingFresnelGlareRatio * 100.0f,
			Report.NanOrInfPixelCount, Report.EstimatedDynamicRangeStops);
		return Report;
	}
}

#endif // ADO_WITH_LUMEN_LOOKDEV
