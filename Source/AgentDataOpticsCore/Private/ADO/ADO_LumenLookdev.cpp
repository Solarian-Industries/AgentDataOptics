// Copyright Solarian Industries LLC. MIT License.

#include "ADO/ADO_LumenLookdev.h"

#if ADO_WITH_LUMEN_LOOKDEV

#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Components/PrimitiveComponent.h"
#include "Components/ShapeComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialInterface.h"
#include "Misc/Paths.h"

namespace ADO_NS
{
	namespace LumenLookdevDetail
	{
		static bool IsBackdropNameMatch(const FString& Name)
		{
			return Name.Contains(TEXT("Footage"), ESearchCase::IgnoreCase) ||
				Name.Contains(TEXT("ImagePlane"), ESearchCase::IgnoreCase) ||
				Name.Contains(TEXT("MediaPlate"), ESearchCase::IgnoreCase) ||
				Name.Contains(TEXT("Backdrop"), ESearchCase::IgnoreCase);
		}

		static bool IsUnlitFlatPlaneComponent(UStaticMeshComponent* SMC)
		{
			if (!SMC) return false;
			UStaticMesh* SM = SMC->GetStaticMesh();
			if (!SM) return false;

			bool bHasUnlitMaterial = false;
			const int32 NumMats = FMath::Max(SMC->GetNumMaterials(), SM->GetStaticMaterials().Num());
			for (int32 i = 0; i < NumMats; ++i)
			{
				UMaterialInterface* Mat = SMC->GetMaterial(i);
				if (!Mat && SM->GetStaticMaterials().IsValidIndex(i))
				{
					Mat = SM->GetMaterial(i);
				}
				if (Mat && Mat->GetShadingModels().HasShadingModel(MSM_Unlit))
				{
					bHasUnlitMaterial = true;
					break;
				}
			}
			if (!bHasUnlitMaterial) return false;

			const FVector LocalExt = SM->GetBoundingBox().GetExtent() * SMC->GetComponentScale().GetAbs();
			double E[3] = { LocalExt.X, LocalExt.Y, LocalExt.Z };
			if (E[0] > E[1]) Swap(E[0], E[1]);
			if (E[1] > E[2]) Swap(E[1], E[2]);
			if (E[0] > E[1]) Swap(E[0], E[1]);
			return (E[2] >= 1.0 && E[1] >= 1.0 && (E[0] <= 2.0 || E[0] <= E[2] * 0.05));
		}

		static void AuditUnlitBackdropsForShadowAndDfao(
			AActor* TargetActor,
			const FVector& SubjectCenter,
			float SubjectSpanCm,
			FLumenLookdevReport& Report)
		{
			if (!TargetActor || !TargetActor->GetWorld()) return;
			const double MaxSearchDistCm = FMath::Max(static_cast<double>(SubjectSpanCm) * 15.0, 5000.0);

			auto InspectStaticMeshComp = [&](UStaticMeshComponent* SMC, const FString& OwnerLabel, bool bIsOnTargetActor)
			{
				if (!SMC || !SMC->GetStaticMesh() || !SMC->IsRegistered() || !SMC->IsVisible() || SMC->bHiddenInGame || SMC->IsEditorOnly()) return;
				if (SMC->ComponentHasTag(TEXT("ADO_Ignore"))) return;

				if (!bIsOnTargetActor)
				{
					const FBox CompBox = SMC->CalcBounds(SMC->GetComponentTransform()).GetBox();
					if (CompBox.IsValid && FVector::Distance(SubjectCenter, CompBox.GetCenter()) > MaxSearchDistCm)
					{
						return;
					}
				}

				const FString MeshName = SMC->GetStaticMesh() ? SMC->GetStaticMesh()->GetName() : FString();
				const bool bIsBackdrop =
					IsBackdropNameMatch(SMC->GetName()) ||
					IsBackdropNameMatch(OwnerLabel) ||
					IsBackdropNameMatch(MeshName) ||
					IsUnlitFlatPlaneComponent(SMC);

				if (bIsBackdrop && (SMC->CastShadow || SMC->bAffectDistanceFieldLighting))
				{
					++Report.ShadowCastingBackdropCount;
					Report.ShadowCastingBackdropNames.AddUnique(FString::Printf(
						TEXT("%s.%s (CastShadow=%d, DFAO=%d)"),
						*OwnerLabel,
						*SMC->GetName(),
						SMC->CastShadow ? 1 : 0,
						SMC->bAffectDistanceFieldLighting ? 1 : 0));
				}
			};

			TSet<UStaticMeshComponent*> Inspected;
			TArray<UStaticMeshComponent*> TargetStaticComps;
			TargetActor->GetComponents<UStaticMeshComponent>(TargetStaticComps);
			for (UStaticMeshComponent* SMC : TargetStaticComps)
			{
				if (SMC && !Inspected.Contains(SMC))
				{
					Inspected.Add(SMC);
					InspectStaticMeshComp(SMC, TargetActor->GetName(), true);
				}
			}

			for (TActorIterator<AActor> It(TargetActor->GetWorld()); It; ++It)
			{
				AActor* Other = *It;
				if (!Other || Other == TargetActor || Other->IsHidden()) continue;
#if WITH_EDITOR
				if (Other->IsHiddenEd()) continue;
#endif
				TArray<UStaticMeshComponent*> OtherComps;
				Other->GetComponents<UStaticMeshComponent>(OtherComps);
				for (UStaticMeshComponent* SMC : OtherComps)
				{
					if (SMC && !Inspected.Contains(SMC))
					{
						Inspected.Add(SMC);
						InspectStaticMeshComp(SMC, Other->GetName(), false);
					}
				}
			}
		}
	} // namespace LumenLookdevDetail

	FLumenLookdevReport RunLumenLookdevDataOptics(
		AActor* TargetActor,
		int32 Resolution,
		float MaxAllowedCoalRatio,
		float MaxAllowedSnowRatio,
		float MaxAllowedHdrClipRatio,
		float MaxAllowedGrazingGlareRatio,
		const FString& OptionalDiagnosticStripPngPath,
		float MaxAllowedCrushedBlackRatio)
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
			if (!P || !P->IsVisible() || !P->IsRegistered() || P->bHiddenInGame || P->IsEditorOnly()) continue;
			if (Cast<UShapeComponent>(P) != nullptr) continue;
			if (P->ComponentHasTag(TEXT("ADO_Ignore")) || P->ComponentHasTag(TEXT("PP_Internal_IKRetargetSource"))) continue;
			Comps.Add(P);
			if (CheckComponentHasFallbackOrInvalidMaterial(P))
			{
				Report.bFallbackMaterialDetected = true;
			}
			Bounds += P->CalcBounds(P->GetComponentTransform()).GetBox();
		}
		if (Comps.Num() == 0)
		{
			Report.FailureCode = TEXT("LUMEN_NO_FOREGROUND_PIXELS");
			Report.SummaryLog = TEXT("[AgentDataOptics — LumenLookdev] Failed: Actor has no visible primitive components.");
			return Report;
		}

		FCaptureSession Session(TargetActor->GetWorld(), SafeRes);
		Report.bUsedHardwareRhi = Session.HasHardwareRhi();
		Session.PrepareFrameForComponents(Comps);

		// Build per-component bounds using extracted finite geometry when available, keeping CalcBounds fallback
		// for non-extractable components (Groom, Niagara, ISM, procedural meshes) so they are never cropped!
		TArray<const FActualGpuMeshReadbackData*> Geoms;
		FBox CombinedRefinedBounds(ForceInit);
		for (UPrimitiveComponent* P : Comps)
		{
			if (const FActualGpuMeshReadbackData* G = Session.GetOrReadGeometry(P))
			{
				Geoms.Add(G);
				FBox CompGeomBounds(ForceInit);
				for (int32 vi = 0; vi < G->WorldPositions.Num(); ++vi)
				{
					if (G->ValidSectionVertexMask.IsValidIndex(vi) && !G->ValidSectionVertexMask[vi]) continue;
					const FVector& WP = G->WorldPositions[vi];
					if (!WP.ContainsNaN()) CompGeomBounds += WP;
				}
				if (CompGeomBounds.IsValid)
				{
					CombinedRefinedBounds += CompGeomBounds;
					continue;
				}
			}
			const FBox FallbackB = P->CalcBounds(P->GetComponentTransform()).GetBox();
			if (FallbackB.IsValid && !FallbackB.Min.ContainsNaN() && !FallbackB.Max.ContainsNaN())
			{
				CombinedRefinedBounds += FallbackB;
			}
		}
		if (CombinedRefinedBounds.IsValid)
		{
			Bounds = CombinedRefinedBounds;
		}

		const FVector Center = Bounds.IsValid ? Bounds.GetCenter() : TargetActor->GetActorLocation();
		const float Span = Bounds.IsValid ? FMath::Max(static_cast<float>(Bounds.GetSize().GetMax()), 25.0f) : 100.0f;
		const float MaxFgDepth = Span * 6.0f;

		// Audit TargetActor and nearby scene for unlit/image-plane backdrops casting shadow or DFAO (UE 5.9 Known Issue #5)
		LumenLookdevDetail::AuditUnlitBackdropsForShadowAndDfao(TargetActor, Center, Span, Report);

		// 4-angle polar-included orbit: 0 deg Front Key, 120 deg 3/4 Rim, 240 deg Rear Shadow, Overhead (-65 deg pitch)
		struct FLookdevViewSpec
		{
			const TCHAR* Name;
			FVector CamLoc;
			FVector UpHint;
		};
		const FLookdevViewSpec Views[4] = {
			{ TEXT("Front_0deg"),     Center + FVector(0.0, Span * 2.2, Span * 0.25), FVector::UpVector },
			{ TEXT("Rim_120deg"),     Center + FVector(FMath::Sin(FMath::DegreesToRadians(120.0)) * Span * 2.2, FMath::Cos(FMath::DegreesToRadians(120.0)) * Span * 2.2, Span * 0.25), FVector::UpVector },
			{ TEXT("Shadow_240deg"),  Center + FVector(FMath::Sin(FMath::DegreesToRadians(240.0)) * Span * 2.2, FMath::Cos(FMath::DegreesToRadians(240.0)) * Span * 2.2, Span * 0.25), FVector::UpVector },
			{ TEXT("Overhead_65deg"), Center + FVector(0.0, Span * 0.93, Span * 2.00), FVector(0.0, -1.0, 0.0) },
		};

		// Warm up Virtual Textures (e.g. MetaHuman *_VT skin/clothing) before View 0 so cold VT mips never read greyscale
		if (Session.HasHardwareRhi())
		{
			const FVector WarmLook = (Center - Views[0].CamLoc).GetSafeNormal();
			const FRotator WarmRot = FRotationMatrix::MakeFromXZ(WarmLook, Views[0].UpHint).Rotator();
			Session.WarmupVirtualTextures(Comps, Views[0].CamLoc, WarmRot, /*bOrthographic=*/false, 35.0f, 6);
		}

		FAovFrame StripAov;
		FAovFrame WorstAov;
		int32 StripViewIdx = INDEX_NONE;
		int32 WorstViewIdx = 0;
		float WorstViewScore = -1.0f;
		int32 TotalFgCount = 0;
		double BaseLumWeightedSum = 0.0;
		TArray<float> AllHdrLums;

		int32 CaptureFailureCount = 0;
		for (int32 v = 0; v < 4; ++v)
		{
			const FVector CamLoc = Views[v].CamLoc;
			const FVector LookDir = (Center - CamLoc).GetSafeNormal();
			const FRotator CamRot = FRotationMatrix::MakeFromXZ(LookDir, Views[v].UpHint).Rotator();
			const FRotationMatrix CamBasis(CamRot);
			const FVector CamFwd = CamBasis.GetScaledAxis(EAxis::X);
			const FVector CamRight = CamBasis.GetScaledAxis(EAxis::Y);
			const FVector CamUp = CamBasis.GetScaledAxis(EAxis::Z);
			const double TanHalfFov = FMath::Tan(FMath::DegreesToRadians(35.0 * 0.5));

			FAovFrame Aov;
			bool bCapturedView = false;
			if (Session.HasHardwareRhi())
			{
				bCapturedView = Session.CaptureAovFrame(Comps, CamLoc, CamRot, /*bOrtho=*/false, 35.0f, /*bBase=*/true, /*bHdr=*/true, Aov);
			}
			else
			{
				FCaptureSession::SoftwareRasterizeAovFrame(Geoms, CamLoc, CamRot, /*bOrtho=*/false, 35.0f, SafeRes, Aov);
				bCapturedView = (Aov.Width > 0 && Aov.Height > 0 && Aov.DepthPixels.Num() == Aov.Width * Aov.Height);
			}
			if (!bCapturedView)
			{
				++CaptureFailureCount;
				continue;
			}

			const int32 NumPx = Aov.Width * Aov.Height;
			TArray<bool> IsFg;
			IsFg.Init(false, NumPx);

			int32 ViewFgCount = 0;
			int32 ViewNanCount = 0;
			int32 ViewInfClipCount = 0;
			int32 CrushedCount = 0;
			int32 GrazingCount = 0;
			int32 GrazingGlareCount = 0;

			for (int32 i = 0; i < NumPx; ++i)
			{
				const float D = Aov.DepthPixels.IsValidIndex(i) ? Aov.DepthPixels[i].R : 0.0f;
				if (!FMath::IsFinite(D) || D <= 0.5f || D >= MaxFgDepth) continue;
				IsFg[i] = true;
				++ViewFgCount;

				bool bBaseFinite = true;
				if (Aov.BaseColorPixels.IsValidIndex(i))
				{
					const FLinearColor& Bc = Aov.BaseColorPixels[i];
					if (!FMath::IsFinite(Bc.R) || !FMath::IsFinite(Bc.G) || !FMath::IsFinite(Bc.B))
					{
						bBaseFinite = false;
						++Report.NanOrInfPixelCount;
						++ViewNanCount;
					}
				}
				bool bHdrFinite = true;
				bool bHdrPositiveInf = false;
				if (Aov.HdrColorPixels.IsValidIndex(i))
				{
					const FLinearColor& Hc = Aov.HdrColorPixels[i];
					if (!FMath::IsFinite(Hc.R) || !FMath::IsFinite(Hc.G) || !FMath::IsFinite(Hc.B))
					{
						bHdrFinite = false;
						if (bBaseFinite)
						{
							++Report.NanOrInfPixelCount;
							++ViewNanCount;
						}
						if ((!FMath::IsNaN(Hc.R) && Hc.R > 0.0f && !FMath::IsFinite(Hc.R)) ||
							(!FMath::IsNaN(Hc.G) && Hc.G > 0.0f && !FMath::IsFinite(Hc.G)) ||
							(!FMath::IsNaN(Hc.B) && Hc.B > 0.0f && !FMath::IsFinite(Hc.B)))
						{
							bHdrPositiveInf = true;
							++ViewInfClipCount;
						}
					}
				}

				const float BaseLum = (bBaseFinite && Aov.BaseColorPixels.IsValidIndex(i)) ? LinearLuminance(Aov.BaseColorPixels[i]) : 0.25f;
				const float HdrLum = (bHdrFinite && Aov.HdrColorPixels.IsValidIndex(i)) ? LinearLuminance(Aov.HdrColorPixels[i]) : BaseLum;
				if (bHdrFinite && FMath::IsFinite(HdrLum))
				{
					AllHdrLums.Add(HdrLum);
					if (HdrLum < 0.005f) ++CrushedCount;
				}
				if (Aov.NormalPixels.IsValidIndex(i))
				{
					const FVector N(Aov.NormalPixels[i].R, Aov.NormalPixels[i].G, Aov.NormalPixels[i].B);
					const double NLen = N.Size();
					if (FMath::IsFinite(NLen) && NLen > 0.1)
					{
						// True per-pixel perspective ray direction across the 35-deg frustum
						const int32 Px = i % Aov.Width;
						const int32 Py = i / Aov.Width;
						const double UNdc = ((static_cast<double>(Px) + 0.5) / static_cast<double>(Aov.Width)) * 2.0 - 1.0;
						const double VNdc = 1.0 - ((static_cast<double>(Py) + 0.5) / static_cast<double>(Aov.Height)) * 2.0;
						const FVector PixelRayDir = (CamFwd + CamRight * (UNdc * TanHalfFov) + CamUp * (VNdc * TanHalfFov)).GetSafeNormal();
						const double NdotV = FMath::Abs(FVector::DotProduct(N / NLen, -PixelRayDir));
						if (NdotV < 0.35)
						{
							++GrazingCount;
							if (bHdrPositiveInf || (bHdrFinite && HdrLum > FMath::Max(BaseLum * 3.5f, 0.85f)))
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
			const float ViewInfClipRatio = (ViewFgCount > 0) ? (static_cast<float>(ViewInfClipCount) / static_cast<float>(ViewFgCount)) : 0.0f;
			Report.HdrClippedHighlightRatio = FMath::Max(Report.HdrClippedHighlightRatio, FMath::Max(Stats.HdrClippedRatio, ViewInfClipRatio));
			Report.CheckerboardScore = FMath::Max(Report.CheckerboardScore, Stats.CheckerboardScore);
			Report.bFallbackMaterialDetected = Report.bFallbackMaterialDetected || Stats.bFallbackDetected;
			const float ViewCrushed = (ViewFgCount > 0) ? static_cast<float>(CrushedCount) / static_cast<float>(ViewFgCount) : 0.0f;
			const float ViewGlare = (GrazingCount > 0) ? static_cast<float>(GrazingGlareCount) / static_cast<float>(GrazingCount) : 0.0f;
			Report.CrushedBlackRatio = FMath::Max(Report.CrushedBlackRatio, ViewCrushed);
			Report.GrazingFresnelGlareRatio = FMath::Max(Report.GrazingFresnelGlareRatio, ViewGlare);
			++Report.EvaluatedViewCount;

			const float ViewScore = ViewGlare * 2.0f + Stats.HdrClippedRatio * 3.0f + ViewInfClipRatio * 3.0f +
				(MaxAllowedCrushedBlackRatio < 1.0f ? ViewCrushed * 3.0f : 0.0f) +
				Stats.DarkCoalRatio + Stats.BlownWhiteRatio +
				(Stats.bFallbackDetected ? 10.0f : 0.0f) + (ViewNanCount > 0 ? (20.0f + static_cast<float>(ViewNanCount) * 0.01f) : 0.0f);
			if (StripAov.Width == 0)
			{
				StripAov = Aov;
				StripViewIdx = v;
			}
			if (ViewScore > WorstViewScore)
			{
				WorstViewScore = ViewScore;
				WorstViewIdx = v;
				Report.WorstViewName = Views[v].Name;
				if (v != StripViewIdx)
				{
					WorstAov = MoveTemp(Aov);
				}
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
		Report.bDetectedCrushedShadows = (MaxAllowedCrushedBlackRatio < 1.0f && Report.bUsedHardwareRhi && Report.CrushedBlackRatio > MaxAllowedCrushedBlackRatio);

		if (CaptureFailureCount > 0 || Report.EvaluatedViewCount < 4) Report.FailureCode = TEXT("LUMEN_CAPTURE_FAILED");
		else if (Report.bDetectedNanOrInfFireflies) Report.FailureCode = TEXT("LUMEN_NAN_OR_INF_FIREFLIES");
		else if (Report.bFallbackMaterialDetected) Report.FailureCode = TEXT("WORLD_GRID_FALLBACK_MATERIAL");
		else if (Report.ShadowCastingBackdropCount > 0) Report.FailureCode = TEXT("LOOKDEV_UNLIT_BACKDROP_CASTS_SHADOW_OR_DFAO");
		else if (Report.bDetectedCrushedShadows) Report.FailureCode = TEXT("LUMEN_CRUSHED_SHADOWS_DARKENING");
		else if (Report.bDetectedGrazingFresnelGlare) Report.FailureCode = TEXT("LUMEN_GRAZING_FRESNEL_GLARE");
		else if (Report.bDetectedHdrClipping) Report.FailureCode = TEXT("LUMEN_HDR_HIGHLIGHT_CLIPPING");
		else if (Report.bDetectedCoalAlbedoTrap) Report.FailureCode = TEXT("LUMEN_COAL_ALBEDO_TRAP");
		else if (Report.bDetectedSnowAlbedoTrap) Report.FailureCode = TEXT("LUMEN_SNOW_ALBEDO_TRAP");
		else if (TotalFgCount == 0) Report.FailureCode = TEXT("LUMEN_NO_FOREGROUND_PIXELS");

		Report.bPassed = (Report.EvaluatedViewCount == 4 && TotalFgCount > 0 && Report.FailureCode.IsEmpty());

		if (!OptionalDiagnosticStripPngPath.IsEmpty())
		{
			if (StripAov.Width > 0)
			{
				const FString Footer = FString::Printf(
					TEXT("LUMEN LOOKDEV (%dV, WORST=%s): %s | LUM=%.2f COAL=%.1f%% SNOW=%.1f%% CLIP=%.1f%% GLARE=%.1f%% NAN=%d DR=%.1fEV"),
					Report.EvaluatedViewCount, *Report.WorstViewName, Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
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

			if (!Report.bPassed && WorstViewIdx != StripViewIdx && WorstAov.Width > 0)
			{
				const FString BaseDir = FPaths::GetPath(OptionalDiagnosticStripPngPath);
				const FString BaseStem = FPaths::GetBaseFilename(OptionalDiagnosticStripPngPath);
				const FString WorstPngPath = FPaths::Combine(BaseDir, FString::Printf(TEXT("%s_worst_%s.png"), *BaseStem, *Report.WorstViewName));
				const FString WorstFooter = FString::Printf(
					TEXT("LUMEN WORST VIEW [%s]: %s | GLARE=%.1f%% CLIP=%.1f%% COAL=%.1f%% SNOW=%.1f%%"),
					*Report.WorstViewName, *Report.FailureCode,
					Report.GrazingFresnelGlareRatio * 100.0f, Report.HdrClippedHighlightRatio * 100.0f,
					Report.DarkCoalRatio * 100.0f, Report.BlownSnowRatio * 100.0f);
				if (ComposeDiagnosticStripPng(
					WorstPngPath, WorstAov, Geoms.Num() > 0 ? Geoms[0] : nullptr,
					nullptr, nullptr, nullptr, nullptr, Report.bFallbackMaterialDetected, WorstFooter))
				{
					Report.WorstViewStripPngPath = FPaths::ConvertRelativePathToFull(WorstPngPath);
				}
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — LumenLookdev] %s (%s, %d views, Worst=%s, RHI=%s, FgPx=%d) | Lum=%.2f Coal=%.1f%% Snow=%.1f%% Crushed=%.1f%% HdrClip=%.1f%% GrazingGlare=%.1f%% NanPx=%d BackdropsShadow=%d DR=%.1fEV"),
			*Report.TargetName, Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
			Report.EvaluatedViewCount, *Report.WorstViewName, Report.bUsedHardwareRhi ? TEXT("GPU") : TEXT("CPU"), TotalFgCount,
			Report.MeanBaseColorLuminance, Report.DarkCoalRatio * 100.0f, Report.BlownSnowRatio * 100.0f,
			Report.CrushedBlackRatio * 100.0f, Report.HdrClippedHighlightRatio * 100.0f, Report.GrazingFresnelGlareRatio * 100.0f,
			Report.NanOrInfPixelCount, Report.ShadowCastingBackdropCount, Report.EstimatedDynamicRangeStops);
		return Report;
	}
}

#endif // ADO_WITH_LUMEN_LOOKDEV
