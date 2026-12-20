// Copyright Solarian Industries LLC. MIT License.

#include "ADO/ADO_LevelGrounding.h"

#if ADO_WITH_LEVEL_GROUNDING

#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Components/PrimitiveComponent.h"
#include "Engine/HitResult.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "Misc/Paths.h"

namespace ADO_NS
{
	namespace LevelGroundingInternal
	{
		bool RayTriangleDownZ(
			const FVector& Origin,
			const FVector& V0,
			const FVector& V1,
			const FVector& V2,
			double& OutHitZ,
			FVector& OutNormal)
		{
			// Vertical ray along (0, 0, -1) from Origin: barycentric test in XY
			const double MinX = FMath::Min3(V0.X, V1.X, V2.X);
			const double MaxX = FMath::Max3(V0.X, V1.X, V2.X);
			const double MinY = FMath::Min3(V0.Y, V1.Y, V2.Y);
			const double MaxY = FMath::Max3(V0.Y, V1.Y, V2.Y);
			if (Origin.X < MinX - 1e-4 || Origin.X > MaxX + 1e-4 || Origin.Y < MinY - 1e-4 || Origin.Y > MaxY + 1e-4)
			{
				return false;
			}
			const double D00 = (V1.X - V0.X) * (V2.Y - V0.Y) - (V2.X - V0.X) * (V1.Y - V0.Y);
			if (FMath::Abs(D00) < 1e-9)
			{
				return false;
			}
			const double Inv = 1.0 / D00;
			const double W1 = ((Origin.X - V0.X) * (V2.Y - V0.Y) - (V2.X - V0.X) * (Origin.Y - V0.Y)) * Inv;
			const double W2 = ((V1.X - V0.X) * (Origin.Y - V0.Y) - (Origin.X - V0.X) * (V1.Y - V0.Y)) * Inv;
			const double W0 = 1.0 - W1 - W2;
			if (W0 < -1e-4 || W1 < -1e-4 || W2 < -1e-4)
			{
				return false;
			}
			OutHitZ = W0 * V0.Z + W1 * V1.Z + W2 * V2.Z;
			// UE left-handed outward triangle winding: Cross(V2 - V0, V1 - V0)
			OutNormal = FVector::CrossProduct(V2 - V0, V1 - V0).GetSafeNormal();
			return true;
		}
	}

	FLevelGroundingReport RunLevelGroundingDataOptics(
		UWorld* World,
		const TArray<AActor*>& TargetActors,
		float MaxAllowedHoverMm,
		float MaxAllowedSinkMm,
		float TraceSearchDistanceCm,
		const FString& OptionalDiagnosticStripPngPath)
	{
		FLevelGroundingReport Report;
		if (!World)
		{
			Report.SummaryLog = TEXT("[AgentDataOptics — LevelGrounding] Failed: World is null.");
			return Report;
		}

		TArray<AActor*> ActorsToAudit;
		if (TargetActors.Num() > 0)
		{
			for (AActor* Act : TargetActors)
			{
				if (Act && !Act->IsPendingKillPending())
				{
					ActorsToAudit.AddUnique(Act);
				}
			}
		}
		else
		{
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				AActor* Act = *It;
				if (!Act || Act->IsHidden()) continue;
				TArray<UPrimitiveComponent*> Prims;
				Act->GetComponents<UPrimitiveComponent>(Prims);
				for (UPrimitiveComponent* P : Prims)
				{
					if (P && P->IsVisible() && P->IsRegistered())
					{
						ActorsToAudit.Add(Act);
						break;
					}
				}
			}
		}

		TSet<AActor*> TargetSet(ActorsToAudit);
		// Pre-extract non-target floor/support meshes as fallback when physics scene is absent (e.g. -NullRHI PreviewScene)
		TArray<FActualGpuMeshReadbackData> SupportMeshes;
		TArray<FBox> SupportBounds;
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			AActor* Act = *It;
			if (!Act || TargetSet.Contains(Act)) continue;
			TArray<UPrimitiveComponent*> Prims;
			Act->GetComponents<UPrimitiveComponent>(Prims);
			for (UPrimitiveComponent* P : Prims)
			{
				if (!P || !P->IsVisible() || !P->IsRegistered()) continue;
				FActualGpuMeshReadbackData Geom;
				if (ExtractActualWorldGeometryForPrimitive(P, Geom) && Geom.WorldPositions.Num() > 0)
				{
					FBox B(ForceInit);
					for (const FVector& V : Geom.WorldPositions) B += V;
					SupportMeshes.Add(MoveTemp(Geom));
					SupportBounds.Add(B);
				}
			}
		}

		const float SafeSearchCm = FMath::Max(TraceSearchDistanceCm, 20.0f);

		for (AActor* Act : ActorsToAudit)
		{
			TArray<UPrimitiveComponent*> Prims;
			Act->GetComponents<UPrimitiveComponent>(Prims);

			TArray<FVector> AllVerts;
			FBox Bounds(ForceInit);
			for (UPrimitiveComponent* P : Prims)
			{
				if (!P || !P->IsVisible() || !P->IsRegistered()) continue;
				FActualGpuMeshReadbackData Geom;
				if (ExtractActualWorldGeometryForPrimitive(P, Geom) && Geom.WorldPositions.Num() > 0)
				{
					for (int32 i = 0; i < Geom.WorldPositions.Num(); ++i)
					{
						if (Geom.ValidSectionVertexMask.IsValidIndex(i) && !Geom.ValidSectionVertexMask[i]) continue;
						const FVector& Pos = Geom.WorldPositions[i];
						Bounds += Pos;
						AllVerts.Add(Pos);
					}
				}
				else
				{
					const FBoxSphereBounds BSB = P->CalcBounds(P->GetComponentTransform());
					Bounds += BSB.GetBox();
				}
			}
			if (!Bounds.IsValid) continue;

			// Select bottom footprint vertices (within bottom 3 cm of bounding box min Z), capped to 32 points
			TArray<FVector> FootprintPts;
			const double FootBandZ = Bounds.Min.Z + 3.0;
			for (const FVector& V : AllVerts)
			{
				if (V.Z <= FootBandZ)
				{
					FootprintPts.Add(V);
				}
			}
			if (FootprintPts.Num() == 0)
			{
				const FVector C = Bounds.GetCenter();
				const FVector E = Bounds.GetExtent();
				FootprintPts.Add(FVector(C.X, C.Y, Bounds.Min.Z));
				FootprintPts.Add(FVector(C.X - E.X * 0.7, C.Y - E.Y * 0.7, Bounds.Min.Z));
				FootprintPts.Add(FVector(C.X + E.X * 0.7, C.Y - E.Y * 0.7, Bounds.Min.Z));
				FootprintPts.Add(FVector(C.X - E.X * 0.7, C.Y + E.Y * 0.7, Bounds.Min.Z));
				FootprintPts.Add(FVector(C.X + E.X * 0.7, C.Y + E.Y * 0.7, Bounds.Min.Z));
			}
			else if (FootprintPts.Num() > 32)
			{
				TArray<FVector> Sub;
				const int32 Step = FMath::Max(1, FootprintPts.Num() / 32);
				for (int32 i = 0; i < FootprintPts.Num(); i += Step) Sub.Add(FootprintPts[i]);
				FootprintPts = MoveTemp(Sub);
			}

			FCollisionQueryParams QueryParams(SCENE_QUERY_STAT(ADOLevelGrounding), true);
			QueryParams.AddIgnoredActor(Act);

			TArray<float> SignedGapsMm;
			double SlopeSumDeg = 0.0;
			int32 SlopeCount = 0;

			for (const FVector& Pt : FootprintPts)
			{
				// Start above the bottom vertex by 40 cm so sunk/buried footprints still hit the floor above them
				const FVector Start(Pt.X, Pt.Y, Pt.Z + FMath::Min(SafeSearchCm * 0.5f, 40.0f));
				const FVector End(Pt.X, Pt.Y, Pt.Z - SafeSearchCm);

				bool bGotHit = false;
				double BestSurfaceZ = -1e12;
				FVector BestNormal = FVector::UpVector;

				FHitResult Hit;
				if (World->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, QueryParams) && Hit.bBlockingHit)
				{
					bGotHit = true;
					BestSurfaceZ = Hit.ImpactPoint.Z;
					BestNormal = Hit.ImpactNormal.GetSafeNormal();
				}

				if (!bGotHit)
				{
					// Software geometry fallback against non-target world meshes:
					// Prefer upward-facing support surfaces closest to Pt.Z (avoids overhead ceilings/shelves
					// and ignores closed floor-slab underside faces).
					bool bGotUpward = false;
					double BestUpwardDist = 1e12;
					double BestUpwardZ = -1e12;
					FVector BestUpwardN = FVector::UpVector;

					bool bGotAny = false;
					double BestAnyDist = 1e12;
					double BestAnyZ = -1e12;
					FVector BestAnyN = FVector::UpVector;

					for (int32 m = 0; m < SupportMeshes.Num(); ++m)
					{
						const FBox& SB = SupportBounds[m];
						if (Pt.X < SB.Min.X - 1.0 || Pt.X > SB.Max.X + 1.0 || Pt.Y < SB.Min.Y - 1.0 || Pt.Y > SB.Max.Y + 1.0)
						{
							continue;
						}
						const FActualGpuMeshReadbackData& SM = SupportMeshes[m];
						const int32 NumTris = SM.Indices.Num() / 3;
						for (int32 t = 0; t < NumTris; ++t)
						{
							const uint32 I0 = SM.Indices[t * 3 + 0];
							const uint32 I1 = SM.Indices[t * 3 + 1];
							const uint32 I2 = SM.Indices[t * 3 + 2];
							if (!SM.WorldPositions.IsValidIndex(I0) || !SM.WorldPositions.IsValidIndex(I1) || !SM.WorldPositions.IsValidIndex(I2)) continue;
							double HitZ = 0.0;
							FVector HitN;
							if (LevelGroundingInternal::RayTriangleDownZ(Pt, SM.WorldPositions[I0], SM.WorldPositions[I1], SM.WorldPositions[I2], HitZ, HitN))
							{
								if (HitZ <= Start.Z && HitZ >= End.Z)
								{
									const double Dist = FMath::Abs(Pt.Z - HitZ);
									if (HitN.Z > 0.1)
									{
										if (!bGotUpward || Dist < BestUpwardDist)
										{
											bGotUpward = true;
											BestUpwardDist = Dist;
											BestUpwardZ = HitZ;
											BestUpwardN = HitN;
										}
									}
									else if (!bGotAny || Dist < BestAnyDist)
									{
										bGotAny = true;
										BestAnyDist = Dist;
										BestAnyZ = HitZ;
										BestAnyN = (HitN.Z < 0.0) ? -HitN : HitN;
									}
								}
							}
						}
					}

					if (bGotUpward)
					{
						bGotHit = true;
						BestSurfaceZ = BestUpwardZ;
						BestNormal = BestUpwardN;
					}
					else if (bGotAny)
					{
						bGotHit = true;
						BestSurfaceZ = BestAnyZ;
						BestNormal = BestAnyN;
					}
				}

				if (bGotHit)
				{
					// Positive = floating above surface, Negative = sunk below surface
					const float GapMm = static_cast<float>((Pt.Z - BestSurfaceZ) * 10.0);
					SignedGapsMm.Add(GapMm);
					SlopeSumDeg += FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(BestNormal.Z, -1.0, 1.0)));
					++SlopeCount;
				}
			}

			FLevelGroundedActorMetric M;
			M.ActorName = Act->GetName();
			M.BottomCenterWorld = FVector(Bounds.GetCenter().X, Bounds.GetCenter().Y, Bounds.Min.Z);
			M.bHasSupportingSurface = (SignedGapsMm.Num() > 0);
			if (M.bHasSupportingSurface)
			{
				SignedGapsMm.Sort();
				M.MinGapToSurfaceMm = SignedGapsMm[0];
				M.P50GapToSurfaceMm = SignedGapsMm[SignedGapsMm.Num() / 2];
				M.MaxGapToSurfaceMm = SignedGapsMm.Last();
				M.SurfaceSlopeDeg = (SlopeCount > 0) ? static_cast<float>(SlopeSumDeg / static_cast<double>(SlopeCount)) : 0.0f;
				M.bFloating = (M.MinGapToSurfaceMm > MaxAllowedHoverMm);
				M.bSunk = (M.P50GapToSurfaceMm < -MaxAllowedSinkMm);
			}
			else
			{
				++Report.UnsupportedActorCount;
			}

			if (M.bFloating)
			{
				++Report.FloatingActorCount;
				if (M.MinGapToSurfaceMm > Report.WorstFloatingGapMm)
				{
					Report.WorstFloatingGapMm = M.MinGapToSurfaceMm;
					Report.WorstActorName = M.ActorName;
				}
			}
			if (M.bSunk)
			{
				++Report.SunkActorCount;
				const float DepthMm = -M.P50GapToSurfaceMm;
				if (DepthMm > Report.WorstSunkDepthMm)
				{
					Report.WorstSunkDepthMm = DepthMm;
					if (Report.WorstActorName.IsEmpty()) Report.WorstActorName = M.ActorName;
				}
			}

			Report.ActorMetrics.Add(MoveTemp(M));
		}

		Report.AuditedActorCount = Report.ActorMetrics.Num();
		Report.bPassed = (Report.AuditedActorCount > 0 && Report.FloatingActorCount == 0 && Report.SunkActorCount == 0 && Report.UnsupportedActorCount == 0);

		if (!OptionalDiagnosticStripPngPath.IsEmpty() && Report.ActorMetrics.Num() > 0)
		{
			const int32 W = 1080;
			const int32 RowH = 26;
			const int32 H = FMath::Clamp(72 + Report.ActorMetrics.Num() * RowH, 160, 1024);
			TArray<FColor> Canvas;
			Canvas.Init(FColor(18, 20, 24, 255), W * H);
			DrawBitmapText(
				Canvas, W, H,
				FString::Printf(TEXT("LEVEL GROUNDING: %s | AUDITED=%d FLOAT=%d SUNK=%d UNSUP=%d"),
					Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
					Report.AuditedActorCount, Report.FloatingActorCount, Report.SunkActorCount, Report.UnsupportedActorCount),
				12, 12, Report.bPassed ? FColor(60, 220, 110, 255) : FColor(245, 70, 70, 255), 2);

			const int32 MaxRows = (H - 56) / RowH;
			for (int32 i = 0; i < FMath::Min(Report.ActorMetrics.Num(), MaxRows); ++i)
			{
				const FLevelGroundedActorMetric& M = Report.ActorMetrics[i];
				const FColor Col = M.bFloating ? FColor(255, 65, 230, 255)
					: (M.bSunk ? FColor(245, 70, 70, 255)
					: (!M.bHasSupportingSurface ? FColor(245, 195, 50, 255) : FColor(60, 220, 110, 255)));
				const FString Line = FString::Printf(
					TEXT("%s | MIN=%+.1fMM P50=%+.1fMM SLOPE=%.1fDEG | %s"),
					*M.ActorName.Left(24), M.MinGapToSurfaceMm, M.P50GapToSurfaceMm, M.SurfaceSlopeDeg,
					M.bFloating ? TEXT("FLOAT") : (M.bSunk ? TEXT("SUNK") : (!M.bHasSupportingSurface ? TEXT("NO_FLOOR") : TEXT("OK"))));
				DrawBitmapText(Canvas, W, H, Line, 12, 48 + i * RowH, Col, 2);
			}
			if (SaveColorBufferToPng(OptionalDiagnosticStripPngPath, W, H, Canvas))
			{
				Report.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(OptionalDiagnosticStripPngPath);
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — LevelGrounding] %s | Audited=%d Floating=%d (Worst=%.1fmm) Sunk=%d (Worst=%.1fmm) Unsupported=%d"),
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			Report.AuditedActorCount, Report.FloatingActorCount, Report.WorstFloatingGapMm,
			Report.SunkActorCount, Report.WorstSunkDepthMm, Report.UnsupportedActorCount);
		return Report;
	}
}

#endif // ADO_WITH_LEVEL_GROUNDING
