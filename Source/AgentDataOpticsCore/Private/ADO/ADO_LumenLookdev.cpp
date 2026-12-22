// Copyright Solarian Industries LLC. MIT License.

#include "ADO/ADO_LumenLookdev.h"

#if ADO_WITH_LUMEN_LOOKDEV

#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Components/LightComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/ShapeComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Editor.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "MaterialCachedData.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionActorPositionWS.h"
#include "Materials/MaterialExpressionCurveAtlasRowParameter.h"
#include "Materials/MaterialInstance.h"
#include "Materials/MaterialInterface.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "PrimitiveSceneProxy.h"
#include "RenderingThread.h"
#include "UObject/SavePackage.h"
#include "UObject/UnrealType.h"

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
		float MaxAllowedCrushedBlackRatio,
		float MaxAllowedNegativeNoVRatio,
		float MaxAllowedSubGeoBlackSpotRatio)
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
			int32 InteriorPixelCount = 0;
			int32 NegativeNoVCount = 0;
			int32 SubGeoBlackSpotCount = 0;

			auto ReconstructWorldPosFromViewDepth = [&](int32 PxCoord, int32 PyCoord, float DepthVal) -> FVector
			{
				const double U = ((static_cast<double>(PxCoord) + 0.5) / static_cast<double>(Aov.Width)) * 2.0 - 1.0;
				const double V = 1.0 - ((static_cast<double>(PyCoord) + 0.5) / static_cast<double>(Aov.Height)) * 2.0;
				return CamLoc + static_cast<double>(DepthVal) * (CamFwd + CamRight * (U * TanHalfFov) + CamUp * (V * TanHalfFov));
			};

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
						const FVector NUnit = N / NLen;
						// True per-pixel perspective ray direction across the 35-deg frustum
						const int32 Px = i % Aov.Width;
						const int32 Py = i / Aov.Width;
						const double UNdc = ((static_cast<double>(Px) + 0.5) / static_cast<double>(Aov.Width)) * 2.0 - 1.0;
						const double VNdc = 1.0 - ((static_cast<double>(Py) + 0.5) / static_cast<double>(Aov.Height)) * 2.0;
						const FVector PixelRayDir = (CamFwd + CamRight * (UNdc * TanHalfFov) + CamUp * (VNdc * TanHalfFov)).GetSafeNormal();
						const double SignedNdotV = FVector::DotProduct(NUnit, -PixelRayDir);
						const double NdotV = FMath::Abs(SignedNdotV);
						if (NdotV < 0.35)
						{
							++GrazingCount;
							if (bHdrPositiveInf || (bHdrFinite && HdrLum > FMath::Max(BaseLum * 3.5f, 0.85f)))
							{
								++GrazingGlareCount;
							}
						}

						// Interior non-silhouette normal-vs-depth consistency check (UE-350323 reflection black-spot detector)
						if (Px > 0 && Px + 1 < Aov.Width && Py > 0 && Py + 1 < Aov.Height)
						{
							const float DL = Aov.DepthPixels[i - 1].R;
							const float DR = Aov.DepthPixels[i + 1].R;
							const float DU = Aov.DepthPixels[i - Aov.Width].R;
							const float DD = Aov.DepthPixels[i + Aov.Width].R;
							// Exclude silhouette depth discontinuities (> 5% relative jump) so thin edges never false-positive
							const float MaxNbJump = FMath::Max(D * 0.05f, 0.5f);
							if (FMath::IsFinite(DL) && FMath::IsFinite(DR) && FMath::IsFinite(DU) && FMath::IsFinite(DD) &&
								DL > 0.5f && DR > 0.5f && DU > 0.5f && DD > 0.5f &&
								DL < MaxFgDepth && DR < MaxFgDepth && DU < MaxFgDepth && DD < MaxFgDepth &&
								FMath::Abs(DL - D) < MaxNbJump && FMath::Abs(DR - D) < MaxNbJump &&
								FMath::Abs(DU - D) < MaxNbJump && FMath::Abs(DD - D) < MaxNbJump)
							{
								++InteriorPixelCount;
								// 1.1 deg epsilon (-0.02) ignores benign low-poly smooth vertex normal overshoot at grazing limbs
								if (SignedNdotV < -0.02)
								{
									++NegativeNoVCount;
								}
								if (bHdrFinite && HdrLum < 0.015f)
								{
									const FVector PL = ReconstructWorldPosFromViewDepth(Px - 1, Py, DL);
									const FVector PR = ReconstructWorldPosFromViewDepth(Px + 1, Py, DR);
									const FVector PU = ReconstructWorldPosFromViewDepth(Px, Py - 1, DU);
									const FVector PD = ReconstructWorldPosFromViewDepth(Px, Py + 1, DD);
									FVector GeoN = FVector::CrossProduct(PU - PD, PR - PL);
									if (GeoN.Normalize(1e-6))
									{
										if (FVector::DotProduct(GeoN, -PixelRayDir) < 0.0)
										{
											GeoN = -GeoN;
										}
										const FVector ReflDir = PixelRayDir - 2.0 * FVector::DotProduct(PixelRayDir, NUnit) * NUnit;
										if (FVector::DotProduct(ReflDir, GeoN) < -0.05)
										{
											++SubGeoBlackSpotCount;
										}
									}
								}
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
			const float ViewNegNoV = (InteriorPixelCount > 0) ? static_cast<float>(NegativeNoVCount) / static_cast<float>(InteriorPixelCount) : 0.0f;
			const float ViewSubGeoBlack = (InteriorPixelCount > 0) ? static_cast<float>(SubGeoBlackSpotCount) / static_cast<float>(InteriorPixelCount) : 0.0f;
			Report.CrushedBlackRatio = FMath::Max(Report.CrushedBlackRatio, ViewCrushed);
			Report.GrazingFresnelGlareRatio = FMath::Max(Report.GrazingFresnelGlareRatio, ViewGlare);
			Report.NegativeNoVRatio = FMath::Max(Report.NegativeNoVRatio, ViewNegNoV);
			Report.SubGeometricReflectionBlackSpotRatio = FMath::Max(Report.SubGeometricReflectionBlackSpotRatio, ViewSubGeoBlack);
			++Report.EvaluatedViewCount;

			const float ViewScore = ViewGlare * 2.0f + Stats.HdrClippedRatio * 3.0f + ViewInfClipRatio * 3.0f +
				(MaxAllowedCrushedBlackRatio < 1.0f ? ViewCrushed * 3.0f : 0.0f) +
				(MaxAllowedNegativeNoVRatio < 1.0f ? ViewNegNoV * 4.0f : 0.0f) +
				(MaxAllowedSubGeoBlackSpotRatio < 1.0f ? ViewSubGeoBlack * 4.0f : 0.0f) +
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
		Report.bDetectedNegativeNoVReflectionRisk = (MaxAllowedNegativeNoVRatio < 1.0f && Report.bUsedHardwareRhi && Report.NegativeNoVRatio > MaxAllowedNegativeNoVRatio);
		Report.bDetectedSubGeometricReflectionBlackSpots = (MaxAllowedSubGeoBlackSpotRatio < 1.0f && Report.bUsedHardwareRhi && Report.SubGeometricReflectionBlackSpotRatio > MaxAllowedSubGeoBlackSpotRatio);

		if (CaptureFailureCount > 0 || Report.EvaluatedViewCount < 4) Report.FailureCode = TEXT("LUMEN_CAPTURE_FAILED");
		else if (Report.bDetectedNanOrInfFireflies) Report.FailureCode = TEXT("LUMEN_NAN_OR_INF_FIREFLIES");
		else if (Report.bFallbackMaterialDetected) Report.FailureCode = TEXT("WORLD_GRID_FALLBACK_MATERIAL");
		else if (Report.ShadowCastingBackdropCount > 0) Report.FailureCode = TEXT("LOOKDEV_UNLIT_BACKDROP_CASTS_SHADOW_OR_DFAO");
		else if (Report.bDetectedCrushedShadows) Report.FailureCode = TEXT("LUMEN_CRUSHED_SHADOWS_DARKENING");
		else if (Report.bDetectedNegativeNoVReflectionRisk) Report.FailureCode = TEXT("LUMEN_REFLECTION_NEGATIVE_NOV_NAN_RISK");
		else if (Report.bDetectedSubGeometricReflectionBlackSpots) Report.FailureCode = TEXT("LUMEN_REFLECTION_SUBGEOMETRIC_BLACK_SPOTS");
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
			TEXT("[AgentDataOptics — LumenLookdev] %s (%s, %d views, Worst=%s, RHI=%s, FgPx=%d) | Lum=%.2f Coal=%.1f%% Snow=%.1f%% Crushed=%.1f%% NegNoV=%.1f%% SubGeoBlk=%.1f%% HdrClip=%.1f%% GrazingGlare=%.1f%% NanPx=%d BackdropsShadow=%d DR=%.1fEV"),
			*Report.TargetName, Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
			Report.EvaluatedViewCount, *Report.WorstViewName, Report.bUsedHardwareRhi ? TEXT("GPU") : TEXT("CPU"), TotalFgCount,
			Report.MeanBaseColorLuminance, Report.DarkCoalRatio * 100.0f, Report.BlownSnowRatio * 100.0f,
			Report.CrushedBlackRatio * 100.0f, Report.NegativeNoVRatio * 100.0f, Report.SubGeometricReflectionBlackSpotRatio * 100.0f,
			Report.HdrClippedHighlightRatio * 100.0f, Report.GrazingFresnelGlareRatio * 100.0f,
			Report.NanOrInfPixelCount, Report.ShadowCastingBackdropCount, Report.EstimatedDynamicRangeStops);
		return Report;
	}

	namespace LumenHazardsDetail
	{
		static const TCHAR* CpdWorkaroundNodeDesc = TEXT("ADO_Workaround_UE313528_DisableLumenCardSharingForCPD");

		static int32 GetCVarIntOrDefault(const TCHAR* Name, int32 DefaultVal)
		{
			const IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name);
			return Var ? Var->GetInt() : DefaultVal;
		}

		static float GetCVarFloatOrDefault(const TCHAR* Name, float DefaultVal)
		{
			const IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name);
			return Var ? Var->GetFloat() : DefaultVal;
		}

		static UWorld* ResolveTargetWorld(UObject* Target)
		{
			if (UWorld* W = Cast<UWorld>(Target)) return W;
			if (AActor* A = Cast<AActor>(Target)) return A->GetWorld();
			if (UActorComponent* C = Cast<UActorComponent>(Target)) return C->GetWorld();
#if WITH_EDITOR
			if (GEditor)
			{
				return GEditor->GetEditorWorldContext().World();
			}
#endif
			return nullptr;
		}

		static bool CachedDataUsesCustomPrimitiveData(const FMaterialCachedExpressionData& Data)
		{
			for (int32 Idx : Data.ScalarPrimitiveDataIndexValues)
			{
				if (Idx != INDEX_NONE) return true;
			}
			for (int32 Idx : Data.VectorPrimitiveDataIndexValues)
			{
				if (Idx != INDEX_NONE) return true;
			}
			return false;
		}

		static bool MaterialUsesCustomPrimitiveData(const UMaterialInterface* Mat)
		{
			if (!Mat) return false;
			if (CachedDataUsesCustomPrimitiveData(Mat->GetCachedExpressionData()))
			{
				return true;
			}
			if (const UMaterial* BaseMat = Mat->GetMaterial())
			{
				if (BaseMat != Mat && CachedDataUsesCustomPrimitiveData(BaseMat->GetCachedExpressionData()))
				{
					return true;
				}
#if WITH_EDITORONLY_DATA
				// UE 5.9 bug companion: UMaterialExpressionCurveAtlasRowParameter::GetParameterValue omits OutMeta.PrimitiveDataIndex
				for (const UMaterialExpression* Expr : BaseMat->GetExpressions())
				{
					if (const UMaterialExpressionCurveAtlasRowParameter* CurveParam = Cast<UMaterialExpressionCurveAtlasRowParameter>(Expr))
					{
						if (CurveParam->bUseCustomPrimitiveData)
						{
							return true;
						}
					}
				}
#endif
			}
			return false;
		}

		static bool IsMaterialAffectedByCardSharingCpdBug(const UMaterialInterface* Mat)
		{
			if (!Mat) return false;
			if (Mat->IsCompatibleWithLumenCardSharing())
			{
				// Explicitly opted in by author
				return false;
			}
			if (!MaterialUsesCustomPrimitiveData(Mat))
			{
				return false;
			}
			// Match UE 5.9 NaniteResourcesHelper.h:266,304-308 auto-detection logic:
			// checks base UMaterial cached expression data for bHasPerInstanceRandom / bHasPerInstanceCustomData / bHasWorldPosition.
			const UMaterial* BaseMat = Mat->GetMaterial();
			const FMaterialCachedExpressionData& Cached = BaseMat ? BaseMat->GetCachedExpressionData() : Mat->GetCachedExpressionData();
			if (Cached.bHasPerInstanceRandom || Cached.bHasPerInstanceCustomData || Cached.bHasWorldPosition)
			{
				return false;
			}
			return true;
		}

		static bool IsPrimitiveNaniteEnabled(const UPrimitiveComponent* Prim)
		{
			if (const UStaticMeshComponent* SMC = Cast<UStaticMeshComponent>(Prim))
			{
				if (const UStaticMesh* SM = SMC->GetStaticMesh())
				{
					return SM->IsNaniteEnabled();
				}
			}
			if (const USkinnedMeshComponent* SkC = Cast<USkinnedMeshComponent>(Prim))
			{
				if (const USkeletalMesh* SkM = Cast<USkeletalMesh>(SkC->GetSkinnedAsset()))
				{
					return SkM->IsNaniteEnabled();
				}
			}
			return false;
		}

		static bool IsShadingModelNonBackfaceCulledInRtShadows(const UMaterialInterface* Mat)
		{
			if (!Mat) return false;
			const FMaterialShadingModelField SM = Mat->GetShadingModels();
			return SM.HasShadingModel(MSM_Subsurface) ||
				SM.HasShadingModel(MSM_TwoSidedFoliage) ||
				SM.HasShadingModel(MSM_Eye) ||
				SM.HasShadingModel(MSM_Hair);
		}

		static bool CanModifyMaterialAsset(const UMaterial* Mat)
		{
			if (!Mat) return false;
			const UPackage* Pkg = Mat->GetOutermost();
			if (!Pkg) return false;
			const FString PkgName = Pkg->GetName();
			if (PkgName.StartsWith(TEXT("/Engine/Transient")))
			{
				return true;
			}
			if (PkgName.StartsWith(TEXT("/Engine/")) || PkgName.StartsWith(TEXT("/Script/")))
			{
				return false;
			}
			return true;
		}

		static bool SaveUserMaterialPackage(UMaterial* Mat)
		{
			if (!Mat) return false;
			UPackage* Pkg = Mat->GetOutermost();
			if (!Pkg) return false;
			const FString PkgName = Pkg->GetName();
			if (PkgName.StartsWith(TEXT("/Engine/")) || PkgName.StartsWith(TEXT("/Script/")) || PkgName.StartsWith(TEXT("/Temp/")))
			{
				return false;
			}
			FString Filename;
			if (!FPackageName::TryConvertLongPackageNameToFilename(PkgName, Filename, FPackageName::GetAssetPackageExtension()))
			{
				return false;
			}
			FSavePackageArgs SaveArgs;
			SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
			return UPackage::SavePackage(Pkg, Mat, *Filename, SaveArgs);
		}
	} // namespace LumenHazardsDetail

	FLumenLightingHazardsReport AuditLumenAndRayTracingSceneHazards(UObject* TargetWorldOrActorOrMaterial)
	{
		FLumenLightingHazardsReport Report;

		const bool bAllowCardSharing = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.LumenScene.SurfaceCache.AllowCardSharing"), 1) != 0;
		const bool bDetectCardSharing = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.LumenScene.SurfaceCache.DetectCardSharingCompatibility"), 1) != 0;
		const bool bCullUnderground = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.LumenScene.SurfaceCache.CullUndergroundTexels"), 0) != 0;
		Report.bLumenCardSharingActive = (bAllowCardSharing && bDetectCardSharing && !bCullUnderground);

		const bool bRayTracingEnabled = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.RayTracing"), 0) != 0;
		const bool bLumenHwrt = bRayTracingEnabled && (LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.Lumen.HardwareRayTracing"), 0) != 0);
		const int32 HwrtLightingMode = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.Lumen.HardwareRayTracing.LightingMode"), 0);
		Report.bLumenHardwareRayTracingActive = bLumenHwrt;
		Report.bLumenHitLightingActive = (bLumenHwrt && HwrtLightingMode > 0);
		Report.bRayTracedShadowsEnabled = bRayTracingEnabled && (LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.RayTracing.Shadows"), 1) != 0);

		const bool bRefractionEnabledForProject = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.Lumen.Reflections.HardwareRayTracing.Translucent.Refraction.EnableForProject"), 1) != 0;
		int32 EffectiveMaxRefractionBounces = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.Lumen.Reflections.HardwareRayTracing.Translucent.MaxRefractionBounces"), 0);
		const bool bLandscapeVertexMask = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.RayTracing.Geometry.Landscape.VertexMask"), 0) != 0;
		const bool bMegaLightsAllowed = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.MegaLights.Allowed"), 0) != 0;
		const bool bVsmEnabled = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.Shadow.Virtual.Enable"), 1) != 0;
		const float AvoidSelfIntersectDist = LumenHazardsDetail::GetCVarFloatOrDefault(TEXT("r.RayTracing.Shadows.AvoidSelfIntersectionTraceDistance"), 1.0f);

		// Direct UMaterialInterface* audit path (no world required)
		if (UMaterialInterface* DirectMat = Cast<UMaterialInterface>(TargetWorldOrActorOrMaterial))
		{
			Report.TargetName = DirectMat->GetName();
			Report.InspectedMaterialCount = 1;
			if (Report.bLumenCardSharingActive && LumenHazardsDetail::IsMaterialAffectedByCardSharingCpdBug(DirectMat))
			{
				Report.CardSharingCpdCollisionCount = 1;
				Report.CardSharingCpdOffendingMaterials.AddUnique(DirectMat->GetPathName());
				Report.FailureCodes.AddUnique(TEXT("LUMEN_CARD_SHARING_CPD_COLLISION"));
				Report.RecommendedActions.Add(TEXT("Run auto_fix_lumen_card_sharing_for_custom_primitive_data (zero-shader-cost per-material workaround) or set r.LumenScene.SurfaceCache.DetectCardSharingCompatibility 0."));
			}
			Report.FailureCode = Report.FailureCodes.Num() > 0 ? Report.FailureCodes[0] : FString();
			Report.bPassed = Report.FailureCodes.IsEmpty();
			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — LumenLightingHazards] Material %s (%s) | CardSharingActive=%d CpdCollisions=%d"),
				*Report.TargetName, Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
				Report.bLumenCardSharingActive ? 1 : 0, Report.CardSharingCpdCollisionCount);
			return Report;
		}

		UWorld* World = LumenHazardsDetail::ResolveTargetWorld(TargetWorldOrActorOrMaterial);
		if (!World)
		{
			Report.FailureCode = TEXT("LUMEN_HAZARDS_INVALID_TARGET");
			Report.FailureCodes.Add(Report.FailureCode);
			Report.SummaryLog = TEXT("[AgentDataOptics — LumenLightingHazards] Failed: could not resolve UWorld from TargetWorldOrActorOrMaterial.");
			return Report;
		}

		AActor* SingleActor = Cast<AActor>(TargetWorldOrActorOrMaterial);
		UPrimitiveComponent* SingleComp = Cast<UPrimitiveComponent>(TargetWorldOrActorOrMaterial);
		Report.TargetName = SingleComp ? SingleComp->GetName() : (SingleActor ? SingleActor->GetName() : World->GetName());

		// Check PostProcessVolumes in world for LumenMaxRefractionBounces > 0 overrides
		for (TActorIterator<APostProcessVolume> It(World); It; ++It)
		{
			const APostProcessVolume* PPV = *It;
			if (!PPV || !PPV->bEnabled) continue;
			if (PPV->Settings.bOverride_LumenMaxRefractionBounces && PPV->Settings.LumenMaxRefractionBounces > EffectiveMaxRefractionBounces)
			{
				EffectiveMaxRefractionBounces = PPV->Settings.LumenMaxRefractionBounces;
			}
		}

		TArray<UPrimitiveComponent*> Prims;
		TArray<ULightComponent*> Lights;
		TArray<AActor*> LandscapeActors;

		auto CollectFromActor = [&](AActor* Actor)
		{
			if (!Actor || Actor->IsHidden()) return;
#if WITH_EDITOR
			if (Actor->IsHiddenEd()) return;
#endif
			const FString ClassName = Actor->GetClass() ? Actor->GetClass()->GetName() : FString();
			if (ClassName.Contains(TEXT("Landscape"), ESearchCase::IgnoreCase))
			{
				LandscapeActors.AddUnique(Actor);
			}
			TArray<UPrimitiveComponent*> ActorPrims;
			Actor->GetComponents<UPrimitiveComponent>(ActorPrims);
			for (UPrimitiveComponent* P : ActorPrims)
			{
				if (!P || !P->IsRegistered() || !P->IsVisible() || P->bHiddenInGame || P->IsEditorOnly()) continue;
				if (Cast<UShapeComponent>(P) != nullptr) continue;
				if (P->ComponentHasTag(TEXT("ADO_Ignore"))) continue;
				Prims.AddUnique(P);
			}
			TArray<ULightComponent*> ActorLights;
			Actor->GetComponents<ULightComponent>(ActorLights);
			for (ULightComponent* L : ActorLights)
			{
				if (!L || !L->IsRegistered() || !L->IsVisible() || L->bHiddenInGame || L->IsEditorOnly()) continue;
				Lights.AddUnique(L);
			}
		};

		if (SingleComp)
		{
			if (SingleComp->IsRegistered() && SingleComp->IsVisible() && !SingleComp->bHiddenInGame)
			{
				Prims.Add(SingleComp);
			}
		}
		else if (SingleActor)
		{
			CollectFromActor(SingleActor);
		}
		else
		{
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				CollectFromActor(*It);
			}
		}

		Report.InspectedPrimitiveCount = Prims.Num();
		Report.InspectedLightCount = Lights.Num();

		TSet<const UMaterialInterface*> UniqueMaterials;
		bool bHasNonBackfaceCulledRtMaterial = false;

		for (UPrimitiveComponent* P : Prims)
		{
			const FString OwnerName = P->GetOwner() ? P->GetOwner()->GetName() : TEXT("Component");
			const FString CompLabel = FString::Printf(TEXT("%s.%s"), *OwnerName, *P->GetName());

			// 5. Niagara Mesh Particles + CastShadow under HWRT (SceneInstanceIndexToMeshCardsIndexBuffer aliasing)
			const FString CompClassName = P->GetClass() ? P->GetClass()->GetName() : FString();
			if (Report.bLumenHardwareRayTracingActive && P->CastShadow && CompClassName.Contains(TEXT("NiagaraComponent"), ESearchCase::IgnoreCase))
			{
				++Report.NiagaraHwrtShadowAliasComponentCount;
				Report.NiagaraHwrtShadowAliasNames.AddUnique(CompLabel);
			}

			// 6. Unlit backdrop casting shadow or DFAO
			if (UStaticMeshComponent* SMC = Cast<UStaticMeshComponent>(P))
			{
				if (SMC->GetStaticMesh())
				{
					const FString MeshName = SMC->GetStaticMesh()->GetName();
					const bool bIsBackdrop =
						LumenLookdevDetail::IsBackdropNameMatch(SMC->GetName()) ||
						LumenLookdevDetail::IsBackdropNameMatch(OwnerName) ||
						LumenLookdevDetail::IsBackdropNameMatch(MeshName) ||
						LumenLookdevDetail::IsUnlitFlatPlaneComponent(SMC);
					if (bIsBackdrop && (SMC->CastShadow || SMC->bAffectDistanceFieldLighting))
					{
						++Report.ShadowCastingBackdropCount;
						Report.ShadowCastingBackdropNames.AddUnique(FString::Printf(
							TEXT("%s (CastShadow=%d, DFAO=%d)"),
							*CompLabel, SMC->CastShadow ? 1 : 0, SMC->bAffectDistanceFieldLighting ? 1 : 0));
					}
				}
			}

			const bool bIsNanite = LumenHazardsDetail::IsPrimitiveNaniteEnabled(P);
			const int32 NumMats = P->GetNumMaterials();
			bool bCompHitCpdCollision = false;
			for (int32 SlotIdx = 0; SlotIdx < NumMats; ++SlotIdx)
			{
				UMaterialInterface* Mat = P->GetMaterial(SlotIdx);
				if (!Mat) continue;
				UniqueMaterials.Add(Mat);

				// 1. UE-313528: Nanite + Lumen Card Sharing + Custom Primitive Data
				if (bIsNanite && Report.bLumenCardSharingActive && LumenHazardsDetail::IsMaterialAffectedByCardSharingCpdBug(Mat))
				{
					// Cross-check live SceneProxy when present: if upstream UE-313528 PR is already patched in the engine,
					// SceneProxy->IsCompatibleWithLumenCardSharing() will be false and we won't false-positive!
					bool bProxyConfirmsCollision = true;
					if (const FPrimitiveSceneProxy* Proxy = P->GetSceneProxy())
					{
						bProxyConfirmsCollision = Proxy->IsCompatibleWithLumenCardSharing();
					}
					if (bProxyConfirmsCollision)
					{
						bCompHitCpdCollision = true;
						Report.CardSharingCpdOffendingMaterials.AddUnique(Mat->GetPathName());
					}
				}

				// 2. HWRT HitLighting + MaxRefractionBounces > 0 + BLEND_Masked phantom camera-origin ray / 2x sky bug
				if (Mat->GetBlendMode() == BLEND_Masked)
				{
					if (Report.bLumenHitLightingActive && bRefractionEnabledForProject && EffectiveMaxRefractionBounces > 0)
					{
						Report.bHwrtMaskedRefractionPhantomRayRisk = true;
						Report.MaskedRefractionHazardNames.AddUnique(FString::Printf(TEXT("%s [%s]"), *CompLabel, *Mat->GetName()));
					}
				}

				if (LumenHazardsDetail::IsShadingModelNonBackfaceCulledInRtShadows(Mat))
				{
					bHasNonBackfaceCulledRtMaterial = true;
				}
			}
			if (bCompHitCpdCollision)
			{
				++Report.CardSharingCpdCollisionCount;
				Report.CardSharingCpdOffendingComponents.AddUnique(CompLabel);
			}
		}

		Report.InspectedMaterialCount = UniqueMaterials.Num();
		Report.MaskedRefractionHazardMaterialCount = Report.MaskedRefractionHazardNames.Num();

		// 3. Classic RT Shadows: Point/Spot lights with SourceLength > 0 (RayTracingOcclusionRGS.usf uninit MinimalPayload & zero-ray leak)
		if (Report.bRayTracedShadowsEnabled)
		{
			for (ULightComponent* Light : Lights)
			{
				const UPointLightComponent* PointOrSpot = Cast<UPointLightComponent>(Light);
				if (!PointOrSpot || !PointOrSpot->CastShadows || PointOrSpot->SourceLength <= 0.0f) continue;

				const bool bLightUsesMegaLights = bMegaLightsAllowed && PointOrSpot->bAllowMegaLights;
				const ECastRayTracedShadow::Type RtMode = PointOrSpot->GetCastRaytracedShadow();
				const bool bUsesClassicRtShadows = !bLightUsesMegaLights &&
					(RtMode == ECastRayTracedShadow::Enabled || (RtMode == ECastRayTracedShadow::UseProjectSetting && !bVsmEnabled));

				if (bUsesClassicRtShadows && (bHasNonBackfaceCulledRtMaterial || AvoidSelfIntersectDist > 0.0f))
				{
					++Report.RtShadowCapsuleLeakLightCount;
					const FString LightOwner = PointOrSpot->GetOwner() ? PointOrSpot->GetOwner()->GetName() : TEXT("Light");
					Report.RtShadowCapsuleLeakLightNames.AddUnique(FString::Printf(
						TEXT("%s.%s (SourceLength=%.1fcm)"), *LightOwner, *PointOrSpot->GetName(), PointOrSpot->SourceLength));
				}
			}
		}

		// 4. UE-347428 opt-in reminder: Masked Landscape with HWRT Lumen when r.RayTracing.Geometry.Landscape.VertexMask == 0
		if (Report.bLumenHardwareRayTracingActive && !bLandscapeVertexMask)
		{
			for (AActor* Land : LandscapeActors)
			{
				bool bHasMaskOrHoleMat = false;
				if (FObjectPropertyBase* HoleProp = FindFProperty<FObjectPropertyBase>(Land->GetClass(), TEXT("LandscapeHoleMaterial")))
				{
					if (HoleProp->GetObjectPropertyValue_InContainer(Land) != nullptr)
					{
						bHasMaskOrHoleMat = true;
					}
				}
				if (!bHasMaskOrHoleMat)
				{
					if (FObjectPropertyBase* MatProp = FindFProperty<FObjectPropertyBase>(Land->GetClass(), TEXT("LandscapeMaterial")))
					{
						if (UMaterialInterface* LandMat = Cast<UMaterialInterface>(MatProp->GetObjectPropertyValue_InContainer(Land)))
						{
							if (LandMat->GetBlendMode() == BLEND_Masked)
							{
								bHasMaskOrHoleMat = true;
							}
						}
					}
				}
				if (bHasMaskOrHoleMat)
				{
					++Report.MaskedLandscapeBlockingLumenCount;
					Report.MaskedLandscapeNames.AddUnique(Land->GetName());
				}
			}
		}

		if (Report.CardSharingCpdCollisionCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("LUMEN_CARD_SHARING_CPD_COLLISION"));
			Report.RecommendedActions.Add(TEXT("UE-313528: Run auto_fix_lumen_card_sharing_for_custom_primitive_data() (zero-shader-cost per-material workaround) or set r.LumenScene.SurfaceCache.DetectCardSharingCompatibility 0."));
		}
		if (Report.bHwrtMaskedRefractionPhantomRayRisk)
		{
			Report.FailureCodes.AddUnique(TEXT("LUMEN_HWRT_MASKED_REFRACTION_PHANTOM_RAY_RISK"));
			Report.RecommendedActions.Add(TEXT("UE 5.9 HWRT HitLighting + MaxRefractionBounces > 0 fires phantom camera-origin (0,0,0) rays & 2x sky inside BLEND_Masked cutouts (LumenHardwareRayTracingCommon.ush:1121). Set MaxRefractionBounces=0 in stock UE 5.9 or apply upstream shader fix."));
		}
		if (Report.RtShadowCapsuleLeakLightCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("RT_SHADOWS_CAPSULE_SOURCE_LENGTH_LEAK_RISK"));
			Report.RecommendedActions.Add(TEXT("Classic RT Shadows with SourceLength > 0 leak noisy light into shadows on SSS/TwoSidedFoliage/Eye/Hair and hit uninitialized FMinimalPayload in RayTracingOcclusionRGS.usf. Enable MegaLights or VSM for these lights, or set SourceLength=0 in stock UE 5.9."));
		}
		if (Report.MaskedLandscapeBlockingLumenCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("LUMEN_HWRT_MASKED_LANDSCAPE_SHADOW_BLOCK"));
			Report.RecommendedActions.Add(TEXT("UE-347428: Masked Landscape visibility holes block HWRT Lumen Scene direct lighting while r.RayTracing.Geometry.Landscape.VertexMask=0. Enable r.RayTracing.Geometry.Landscape.VertexMask 1 for caves/holes."));
		}
		if (Report.NiagaraHwrtShadowAliasComponentCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("LUMEN_DYNAMIC_RT_NIAGARA_MESHCARDS_ALIAS_RISK"));
			Report.RecommendedActions.Add(TEXT("CastShadow Niagara components allocate dynamic GPUScene RT slots that can alias uninitialized/stale entries in Lumen.SceneInstanceIndexToMeshCardsIndexBuffer and bake lingering shadow trails into Surface Cache cards."));
		}
		if (Report.ShadowCastingBackdropCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("LOOKDEV_UNLIT_BACKDROP_CASTS_SHADOW_OR_DFAO"));
			Report.RecommendedActions.Add(TEXT("Disable CastShadow and bAffectDistanceFieldLighting on unlit backdrop/footage plane components."));
		}

		Report.FailureCode = Report.FailureCodes.Num() > 0 ? Report.FailureCodes[0] : FString();
		Report.bPassed = Report.FailureCodes.IsEmpty();
		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — LumenLightingHazards] %s (%s) | Prims=%d Mats=%d Lights=%d | CpdCardShare=%d HwrtMaskedRefract=%d RtCapsuleLeak=%d MaskedLand=%d NiagaraHwrt=%d Backdrops=%d"),
			*Report.TargetName, Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
			Report.InspectedPrimitiveCount, Report.InspectedMaterialCount, Report.InspectedLightCount,
			Report.CardSharingCpdCollisionCount, Report.MaskedRefractionHazardMaterialCount,
			Report.RtShadowCapsuleLeakLightCount, Report.MaskedLandscapeBlockingLumenCount,
			Report.NiagaraHwrtShadowAliasComponentCount, Report.ShadowCastingBackdropCount);
		return Report;
	}

	FLumenCardSharingAutoFixReport AutoFixLumenCardSharingForCustomPrimitiveData(
		UObject* TargetWorldOrActorOrMaterial,
		bool bUseGlobalCVarFallback,
		bool bSaveModifiedAssets)
	{
		FLumenCardSharingAutoFixReport Report;

		const FLumenLightingHazardsReport BeforeAudit = AuditLumenAndRayTracingSceneHazards(TargetWorldOrActorOrMaterial);
		Report.BeforeCollisionCount = BeforeAudit.CardSharingCpdCollisionCount;

		if (BeforeAudit.FailureCode == TEXT("LUMEN_HAZARDS_INVALID_TARGET"))
		{
			Report.SummaryLog = TEXT("[AgentDataOptics — AutoFixLumenCardSharingCPD] Failed: could not resolve target world/actor/material.");
			return Report;
		}
		if (BeforeAudit.CardSharingCpdCollisionCount == 0)
		{
			Report.bSuccess = true;
			Report.AfterCollisionCount = 0;
			Report.SummaryLog = TEXT("[AgentDataOptics — AutoFixLumenCardSharingCPD] No UE-313528 Nanite Custom Primitive Data card-sharing collisions detected; nothing to fix.");
			return Report;
		}

		if (bUseGlobalCVarFallback)
		{
			if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("r.LumenScene.SurfaceCache.DetectCardSharingCompatibility")))
			{
				Var->Set(0, ECVF_SetByConsole);
				Report.bAppliedGlobalCVarFallback = true;
			}
			FlushRenderingCommands();
			const FLumenLightingHazardsReport AfterAudit = AuditLumenAndRayTracingSceneHazards(TargetWorldOrActorOrMaterial);
			Report.AfterCollisionCount = AfterAudit.CardSharingCpdCollisionCount;
			Report.bSuccess = (Report.AfterCollisionCount == 0);
			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — AutoFixLumenCardSharingCPD] Applied global CVar fallback (r.LumenScene.SurfaceCache.DetectCardSharingCompatibility=0): Before=%d After=%d"),
				Report.BeforeCollisionCount, Report.AfterCollisionCount);
			return Report;
		}

		// Collect offending base UMaterial* assets and affected UPrimitiveComponent*s
		TSet<UMaterial*> OffendingBaseMaterials;
		TArray<UPrimitiveComponent*> AffectedComps;

		auto CollectMaterial = [&](UMaterialInterface* Mat, UPrimitiveComponent* Comp)
		{
			if (!Mat) return;
			if (!LumenHazardsDetail::IsMaterialAffectedByCardSharingCpdBug(Mat)) return;
			if (UMaterial* BaseMat = Mat->GetMaterial())
			{
				OffendingBaseMaterials.Add(BaseMat);
				if (Comp)
				{
					AffectedComps.AddUnique(Comp);
				}
			}
		};

		if (UMaterialInterface* DirectMat = Cast<UMaterialInterface>(TargetWorldOrActorOrMaterial))
		{
			CollectMaterial(DirectMat, nullptr);
		}
		else if (UPrimitiveComponent* SingleComp = Cast<UPrimitiveComponent>(TargetWorldOrActorOrMaterial))
		{
			if (LumenHazardsDetail::IsPrimitiveNaniteEnabled(SingleComp))
			{
				for (int32 i = 0; i < SingleComp->GetNumMaterials(); ++i)
				{
					CollectMaterial(SingleComp->GetMaterial(i), SingleComp);
				}
			}
		}
		else if (AActor* SingleActor = Cast<AActor>(TargetWorldOrActorOrMaterial))
		{
			TArray<UPrimitiveComponent*> Comps;
			SingleActor->GetComponents<UPrimitiveComponent>(Comps);
			for (UPrimitiveComponent* P : Comps)
			{
				if (!P || !LumenHazardsDetail::IsPrimitiveNaniteEnabled(P)) continue;
				for (int32 i = 0; i < P->GetNumMaterials(); ++i)
				{
					CollectMaterial(P->GetMaterial(i), P);
				}
			}
		}
		else if (UWorld* World = LumenHazardsDetail::ResolveTargetWorld(TargetWorldOrActorOrMaterial))
		{
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				AActor* Actor = *It;
				if (!Actor || Actor->IsHidden()) continue;
#if WITH_EDITOR
				if (Actor->IsHiddenEd()) continue;
#endif
				TArray<UPrimitiveComponent*> Comps;
				Actor->GetComponents<UPrimitiveComponent>(Comps);
				for (UPrimitiveComponent* P : Comps)
				{
					if (!P || !P->IsRegistered() || !P->IsVisible() || P->bHiddenInGame || !LumenHazardsDetail::IsPrimitiveNaniteEnabled(P)) continue;
					for (int32 i = 0; i < P->GetNumMaterials(); ++i)
					{
						CollectMaterial(P->GetMaterial(i), P);
					}
				}
			}
		}

#if WITH_EDITOR
		for (UMaterial* BaseMat : OffendingBaseMaterials)
		{
			if (!BaseMat) continue;
			if (!LumenHazardsDetail::CanModifyMaterialAsset(BaseMat))
			{
				++Report.SkippedReadOnlyEngineMaterialCount;
				Report.SkippedMaterialNames.AddUnique(BaseMat->GetPathName());
				continue;
			}

			bool bAlreadyHasWorkaroundNode = false;
			for (const UMaterialExpression* Expr : BaseMat->GetExpressions())
			{
				if (Expr && Expr->Desc == LumenHazardsDetail::CpdWorkaroundNodeDesc)
				{
					bAlreadyHasWorkaroundNode = true;
					break;
				}
			}

			if (!bAlreadyHasWorkaroundNode)
			{
				BaseMat->Modify();
				BaseMat->PreEditChange(nullptr);
				UMaterialExpressionActorPositionWS* Node = NewObject<UMaterialExpressionActorPositionWS>(BaseMat);
				Node->Desc = LumenHazardsDetail::CpdWorkaroundNodeDesc;
				Node->MaterialExpressionEditorX = -600;
				Node->MaterialExpressionEditorY = -400;
				BaseMat->GetExpressionCollection().AddExpression(Node);
				BaseMat->UpdateCachedExpressionData();
				BaseMat->PostEditChange();
				BaseMat->MarkPackageDirty();
				if (bSaveModifiedAssets)
				{
					LumenHazardsDetail::SaveUserMaterialPackage(BaseMat);
				}
			}
			else
			{
				BaseMat->UpdateCachedExpressionData();
			}

			++Report.FixedMaterialCount;
			Report.FixedMaterialNames.AddUnique(BaseMat->GetPathName());
		}
#endif

		TSet<UWorld*> DirtyWorlds;
		for (UPrimitiveComponent* P : AffectedComps)
		{
			if (P && P->IsRegistered())
			{
				P->MarkRenderStateDirty();
				if (UWorld* CompWorld = P->GetWorld())
				{
					DirtyWorlds.Add(CompWorld);
				}
			}
		}
		for (UWorld* DirtyWorld : DirtyWorlds)
		{
			DirtyWorld->SendAllEndOfFrameUpdates();
		}
		FlushRenderingCommands();

		const FLumenLightingHazardsReport AfterAudit = AuditLumenAndRayTracingSceneHazards(TargetWorldOrActorOrMaterial);
		Report.AfterCollisionCount = AfterAudit.CardSharingCpdCollisionCount;
		Report.bSuccess = (Report.AfterCollisionCount == 0);
		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — AutoFixLumenCardSharingCPD] %s | Before=%d After=%d FixedMats=%d SkippedEngineMats=%d"),
			Report.bSuccess ? TEXT("SUCCESS") : TEXT("PARTIAL"),
			Report.BeforeCollisionCount, Report.AfterCollisionCount,
			Report.FixedMaterialCount, Report.SkippedReadOnlyEngineMaterialCount);
		return Report;
	}
}

#endif // ADO_WITH_LUMEN_LOOKDEV
