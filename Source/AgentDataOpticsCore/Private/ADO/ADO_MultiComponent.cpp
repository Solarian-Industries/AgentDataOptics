// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_MultiComponent.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Components/DynamicMeshComponent.h"
#include "Components/MeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "GameFramework/Actor.h"
#include "Misc/Paths.h"
#include "UObject/GCObjectScopeGuard.h"

#if ADO_WITH_GEOMETRY_COLLECTION
	#include "GeometryCollection/GeometryCollectionComponent.h"
#endif

namespace ADO_NS
{
	namespace MultiComponentInternal
	{
		static bool IsIsmPoolManagedComponent(const UPrimitiveComponent* Prim)
		{
			if (!Prim) return false;
			static const FName NameIsmPoolComp(TEXT("ISMPoolComponent"));
			static const FName NameGcIsmPoolComp(TEXT("GeometryCollectionISMPoolComponent"));
			static const FName NameGcIsmPoolRenderer(TEXT("GeometryCollectionISMPoolRenderer"));
			for (const UObject* CurOuter = Prim->GetOuter(); CurOuter != nullptr; CurOuter = CurOuter->GetOuter())
			{
				for (const UStruct* Cls = CurOuter->GetClass(); Cls != nullptr; Cls = Cls->GetSuperStruct())
				{
					const FName ClsName = Cls->GetFName();
					if (ClsName == NameIsmPoolComp || ClsName == NameGcIsmPoolComp || ClsName == NameGcIsmPoolRenderer)
					{
						return true;
					}
				}
			}
			return false;
		}
	}

	FActorMultiComponentReport RunActorMultiComponentDataOptics(
		AActor* TargetActor,
		int32 Resolution,
		bool bIncludeFourCanonicalViews,
		const FString& OptionalDiagnosticStripPngPath,
		float MaxLayerSearchDepthCm,
		float HoverAlertThresholdMm)
	{
		FActorMultiComponentReport Report;
		if (!TargetActor)
		{
			Report.SummaryLog = TEXT("[AgentDataOptics — MultiComponent] Failed: TargetActor is null.");
			return Report;
		}

		FGCObjectScopeGuard ActorGuard(TargetActor);
		Report.ActorName = TargetActor->GetName();

		const int32 SafeRes = FMath::Clamp(Resolution, 128, 1024);
		const float SafeMaxSearchCm = FMath::Clamp(MaxLayerSearchDepthCm, 3.5f, 80.0f);
		const float SafeHoverThresholdMm = FMath::Clamp(HoverAlertThresholdMm, 4.0f, 150.0f);

		TArray<UPrimitiveComponent*> VisibleComps;
		TInlineComponentArray<UPrimitiveComponent*> AllPrims(TargetActor);
		for (UPrimitiveComponent* Prim : AllPrims)
		{
			if (!Prim || !Prim->IsRegistered() || !static_cast<const USceneComponent*>(Prim)->IsVisible()) continue;
			if (Prim->ComponentHasTag(TEXT("ADO_Ignore")) || Prim->ComponentHasTag(TEXT("PP_Internal_IKRetargetSource"))) continue;
			if (MultiComponentInternal::IsIsmPoolManagedComponent(Prim)) continue;
			bool bSupported = (Cast<USkinnedMeshComponent>(Prim) != nullptr)
				|| (Cast<UStaticMeshComponent>(Prim) != nullptr)
				|| (Cast<UDynamicMeshComponent>(Prim) != nullptr);
#if ADO_WITH_GEOMETRY_COLLECTION
			bSupported = bSupported || (Cast<UGeometryCollectionComponent>(Prim) != nullptr);
#endif
			if (bSupported)
			{
				VisibleComps.Add(Prim);
			}
			// Whole-actor fallback material scan includes UGroomComponent and any other visible UMeshComponent
			// outside the Z-stack filter so missing/default hair or accessory materials are caught.
			const bool bCheckFallbackMat = bSupported
				|| (Cast<UMeshComponent>(Prim) != nullptr)
				|| Prim->GetClass()->GetName().Contains(TEXT("GroomComponent"));
			if (bCheckFallbackMat && CheckComponentHasFallbackOrInvalidMaterial(Prim))
			{
				++Report.FallbackMaterialComponentCount;
				Report.FallbackMaterialComponentNames.Add(Prim->GetName());
			}
		}

		Report.VisibleComponentCount = VisibleComps.Num();
		if (VisibleComps.Num() < 2)
		{
			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — MultiComponent] %s: Found %d visible mesh component(s); need >= 2 for layer/seam analysis."),
				*TargetActor->GetName(), VisibleComps.Num());
			return Report;
		}

		FCaptureSession Session(TargetActor->GetWorld(), SafeRes);
		Report.bUsedHardwareRhi = Session.HasHardwareRhi();
		Session.PrepareFrameForComponents(VisibleComps);

		TArray<const FActualGpuMeshReadbackData*> CompGeoms;
		CompGeoms.SetNum(VisibleComps.Num());
		TArray<FBox> CompBounds;
		CompBounds.Init(FBox(ForceInit), VisibleComps.Num());
		FBox CombinedBounds(ForceInit);
		for (int32 i = 0; i < VisibleComps.Num(); ++i)
		{
			CompGeoms[i] = Session.GetOrReadGeometry(VisibleComps[i]);
			if (CompGeoms[i])
			{
				for (int32 v = 0; v < CompGeoms[i]->WorldPositions.Num(); ++v)
				{
					if (!CompGeoms[i]->ValidSectionVertexMask.IsValidIndex(v) || CompGeoms[i]->ValidSectionVertexMask[v])
					{
						const FVector& WP = CompGeoms[i]->WorldPositions[v];
						if (!WP.ContainsNaN())
						{
							CompBounds[i] += WP;
							CombinedBounds += WP;
						}
					}
				}
			}
			if (!CompBounds[i].IsValid)
			{
				const FBox FallbackBox = VisibleComps[i]->Bounds.GetBox();
				if (FallbackBox.IsValid && !FallbackBox.Min.ContainsNaN() && !FallbackBox.Max.ContainsNaN())
				{
					CompBounds[i] = FallbackBox;
					CombinedBounds += FallbackBox;
				}
			}
		}

		if (!CombinedBounds.IsValid)
		{
			Report.SummaryLog = TEXT("[AgentDataOptics — MultiComponent] Failed: Combined actor bounds invalid.");
			return Report;
		}

		// Determine canonical anatomical front & lateral axes (humanoid USkeletalMesh faces +Y, Lateral = +X)
		FVector CanonicalSideDir = TargetActor->GetActorForwardVector().GetSafeNormal();
		FVector CanonicalFrontDir = TargetActor->GetActorRightVector().GetSafeNormal();
		bool bResolvedFallbackSkel = false;
		for (UPrimitiveComponent* Comp : VisibleComps)
		{
			if (USkeletalMeshComponent* SkelC = Cast<USkeletalMeshComponent>(Comp))
			{
				const int32 LIdx = SkelC->GetBoneIndex(TEXT("clavicle_l"));
				const int32 RIdx = SkelC->GetBoneIndex(TEXT("clavicle_r"));
				if (LIdx != INDEX_NONE && RIdx != INDEX_NONE)
				{
					FVector Lat = SkelC->GetBoneLocation(TEXT("clavicle_l"), EBoneSpaces::WorldSpace)
						- SkelC->GetBoneLocation(TEXT("clavicle_r"), EBoneSpaces::WorldSpace);
					Lat.Z = 0.0;
					if (Lat.Normalize())
					{
						CanonicalSideDir = Lat;
						CanonicalFrontDir = FVector::CrossProduct(FVector::UpVector, CanonicalSideDir).GetSafeNormal();
						break;
					}
				}
				if (!bResolvedFallbackSkel)
				{
					const FQuat Rot = SkelC->GetComponentQuat();
					CanonicalSideDir = Rot.RotateVector(FVector::ForwardVector).GetSafeNormal();
					CanonicalFrontDir = Rot.RotateVector(FVector::RightVector).GetSafeNormal();
					bResolvedFallbackSkel = true;
				}
			}
		}

		const FVector Center = CombinedBounds.GetCenter();
		const FVector Size = CombinedBounds.GetSize();
		const float MaxSpan = static_cast<float>(FMath::Max3(Size.X, Size.Y, Size.Z));
		const float OrthoWidth = FMath::Max(MaxSpan * 1.15f, 20.0f);
		const float CamDist = FMath::Max(MaxSpan * 2.5f, 120.0f);

		struct FSphereViewSpec
		{
			const TCHAR* Name;
			FVector OutDir;
			FVector UpHint;
		};

		TArray<FSphereViewSpec> SphereViews;
		SphereViews.Add({ TEXT("Front"), CanonicalFrontDir, FVector::UpVector });
		if (bIncludeFourCanonicalViews)
		{
			SphereViews.Add({ TEXT("FrontLeft45"),  (CanonicalFrontDir * 0.7071 + CanonicalSideDir * 0.7071).GetSafeNormal(), FVector::UpVector });
			SphereViews.Add({ TEXT("FrontRight45"), (CanonicalFrontDir * 0.7071 - CanonicalSideDir * 0.7071).GetSafeNormal(), FVector::UpVector });
			SphereViews.Add({ TEXT("Left"),         CanonicalSideDir, FVector::UpVector });
			SphereViews.Add({ TEXT("Right"),        -CanonicalSideDir, FVector::UpVector });
			SphereViews.Add({ TEXT("Back"),         -CanonicalFrontDir, FVector::UpVector });
			SphereViews.Add({ TEXT("Overhead"),     (CanonicalFrontDir * 0.3420 + FVector::UpVector * 0.9397).GetSafeNormal(), -CanonicalFrontDir });
			SphereViews.Add({ TEXT("UnderView"),    (CanonicalFrontDir * 0.5736 - FVector::UpVector * 0.8192).GetSafeNormal(), CanonicalFrontDir });
		}
		Report.EvaluatedViewCount = SphereViews.Num();

		TArray<int32> LayerRanks;
		LayerRanks.SetNum(VisibleComps.Num());
		for (int32 i = 0; i < VisibleComps.Num(); ++i)
		{
			LayerRanks[i] = ClassifyComponentLayerRank(VisibleComps[i]);
		}

		TMap<TPair<int32, int32>, FLayerPairMetric> PairMetricMap;
		TMap<TPair<int32, int32>, TArray<float>> PairClearanceSamplesMap;
		TMap<TPair<int32, int32>, TPair<int32, int32>> SameRankOrderCache;
		TMap<TPair<int32, int32>, FModularSeamMetric> SeamMetricMap;
		TMap<TPair<int32, int32>, TArray<float>> SeamStepSamplesMap;
		TMap<TPair<int32, int32>, double> SeamNormSumMap;

		FAovFrame FirstCompositeAov;
		TArray<bool> FirstDefectMask;
		TArray<bool> FirstHoverMask;

		int32 WorstViewIdx = INDEX_NONE;
		int32 WorstViewDefectScore = 0;
		bool bHasWorstViewDefectWorld = false;
		FVector WorstViewCamLoc = FVector::ZeroVector;
		FRotator WorstViewCamRot = FRotator::ZeroRotator;
		FVector WorstViewDefectWorld = FVector::ZeroVector;
		FAovFrame WorstCompositeAov;
		TArray<bool> WorstDefectMask;
		TArray<bool> WorstHoverMask;

		for (int32 vIdx = 0; vIdx < SphereViews.Num(); ++vIdx)
		{
			const FVector OutDir = SphereViews[vIdx].OutDir;
			const FVector CamLoc = Center + OutDir * CamDist;
			const FRotator CamRot = FRotationMatrix::MakeFromXZ(-OutDir, SphereViews[vIdx].UpHint).Rotator();

			FAovFrame CompAllAov;
			TArray<FAovFrame> PerCompAov;
			PerCompAov.SetNum(VisibleComps.Num());

			if (Session.HasHardwareRhi())
			{
				Session.CaptureAovFrame(VisibleComps, CamLoc, CamRot, /*bOrtho=*/true, OrthoWidth, /*bBase=*/(vIdx == 0), /*bHdr=*/(vIdx == 0 && !OptionalDiagnosticStripPngPath.IsEmpty()), CompAllAov);
				for (int32 c = 0; c < VisibleComps.Num(); ++c)
				{
					TArray<UPrimitiveComponent*> Single = { VisibleComps[c] };
					Session.CaptureAovFrame(Single, CamLoc, CamRot, /*bOrtho=*/true, OrthoWidth, /*bBase=*/false, /*bHdr=*/false, PerCompAov[c]);
				}
			}
			else
			{
				FCaptureSession::SoftwareRasterizeAovFrame(CompGeoms, CamLoc, CamRot, /*bOrtho=*/true, OrthoWidth, SafeRes, CompAllAov);
				for (int32 c = 0; c < VisibleComps.Num(); ++c)
				{
					TArray<const FActualGpuMeshReadbackData*> SingleGeom = { CompGeoms[c] };
					FCaptureSession::SoftwareRasterizeAovFrame(SingleGeom, CamLoc, CamRot, /*bOrtho=*/true, OrthoWidth, SafeRes, PerCompAov[c]);
				}
			}

			int32 ViewPokeCount = 0;
			int32 ViewZFightCount = 0;
			int32 ViewHoverCount = 0;
			int32 ViewCrackCount = 0;
			int32 ViewSeamStepDefectCount = 0;
			float ViewWorstSeverity = -1.0f;
			bool bHasViewWorstWorld = false;
			FVector ViewWorstWorld = FVector::ZeroVector;

			const int32 TotalPx = SafeRes * SafeRes;
			const float MaxValidDepth = CamDist + MaxSpan * 2.0f;
			auto IsValidFgDepth = [MaxValidDepth](float D) -> bool
			{
				return FMath::IsFinite(D) && D > 0.5f && D < MaxValidDepth;
			};

			bool bAllCompAovsValid = (CompAllAov.DepthPixels.Num() == TotalPx);
			for (int32 c = 0; c < VisibleComps.Num(); ++c)
			{
				if (PerCompAov[c].DepthPixels.Num() != TotalPx || PerCompAov[c].NormalPixels.Num() != TotalPx)
				{
					bAllCompAovsValid = false;
					break;
				}
			}
			if (!bAllCompAovsValid) continue;

			TArray<int32> OwnerId;
			OwnerId.Init(INDEX_NONE, TotalPx);
			TArray<bool> ViewDefectMask;
			ViewDefectMask.Init(false, TotalPx);
			TArray<bool> ViewHoverMask;
			ViewHoverMask.Init(false, TotalPx);

			const FRotationMatrix CamBasis(CamRot);
			const FVector CamFwd = CamBasis.GetScaledAxis(EAxis::X);
			const FVector CamRight = CamBasis.GetScaledAxis(EAxis::Y);
			const FVector CamUp = CamBasis.GetScaledAxis(EAxis::Z);
			const double HalfOrtho = static_cast<double>(OrthoWidth) * 0.5;

			auto UnprojOrtho = [&](int32 Px, int32 Py, double DepthCm) -> FVector
			{
				const double UNdc = ((static_cast<double>(Px) + 0.5) / static_cast<double>(SafeRes)) * 2.0 - 1.0;
				const double VNdc = 1.0 - ((static_cast<double>(Py) + 0.5) / static_cast<double>(SafeRes)) * 2.0;
				return CamLoc + CamFwd * DepthCm + CamRight * (UNdc * HalfOrtho) + CamUp * (VNdc * HalfOrtho);
			};

			for (int32 i = 0; i < TotalPx; ++i)
			{
				float BestD = MaxValidDepth;
				int32 BestC = INDEX_NONE;
				for (int32 c = 0; c < VisibleComps.Num(); ++c)
				{
					const float D = PerCompAov[c].DepthPixels[i].R;
					if (FMath::IsFinite(D) && D > 0.5f && D < BestD)
					{
						BestD = D;
						BestC = c;
					}
				}
				OwnerId[i] = BestC;
			}

			// 1. Two-sided deep Z-stack check (poke-through + coplanar Z-fighting + floating/hovering excess clearance)
			for (int32 a = 0; a < VisibleComps.Num(); ++a)
			{
				for (int32 b = a + 1; b < VisibleComps.Num(); ++b)
				{
					const bool bBothModularSkin = (LayerRanks[a] == 0 && LayerRanks[b] == 0);
					if (bBothModularSkin) continue;

					int32 InnerIdx = a, OuterIdx = b;
					if (LayerRanks[a] > LayerRanks[b]) { InnerIdx = b; OuterIdx = a; }
					else if (LayerRanks[a] == LayerRanks[b])
					{
						// Require genuine 3D AABB overlap (expanded by 3 cm margin) before pairing two same-rank
						// components as concentric Inner/Outer layers so separated sibling props don't falsely pair in side views.
						if (!CompBounds[a].IsValid || !CompBounds[b].IsValid || !CompBounds[a].ExpandBy(3.0).Intersect(CompBounds[b]))
						{
							continue;
						}
						const TPair<int32, int32> UnorderedKey(a, b);
						if (const TPair<int32, int32>* CachedOrder = SameRankOrderCache.Find(UnorderedKey))
						{
							InnerIdx = CachedOrder->Key;
							OuterIdx = CachedOrder->Value;
						}
						else
						{
							int32 AClearVotes = 0, BClearVotes = 0;
							for (int32 i = 0; i < TotalPx; ++i)
							{
								const float Da = PerCompAov[a].DepthPixels[i].R;
								const float Db = PerCompAov[b].DepthPixels[i].R;
								if (IsValidFgDepth(Da) && IsValidFgDepth(Db) && FMath::Abs(Da - Db) <= SafeMaxSearchCm)
								{
									if (Da < Db) ++AClearVotes;
									else ++BClearVotes;
								}
							}
							if (AClearVotes + BClearVotes == 0)
							{
								continue; // No overlap in this view — defer order lock until an overlapping view is seen
							}
							if (AClearVotes > BClearVotes) { OuterIdx = a; InnerIdx = b; }
							SameRankOrderCache.Add(UnorderedKey, TPair<int32, int32>(InnerIdx, OuterIdx));
						}
					}

					const TPair<int32, int32> PairKey(InnerIdx, OuterIdx);
					FLayerPairMetric& Metric = PairMetricMap.FindOrAdd(PairKey);
					TArray<float>& Samples = PairClearanceSamplesMap.FindOrAdd(PairKey);
					if (Metric.InnerComponentName.IsEmpty())
					{
						Metric.InnerComponentName = VisibleComps[InnerIdx]->GetName();
						Metric.OuterComponentName = VisibleComps[OuterIdx]->GetName();
						Metric.MinScreenSpaceClearanceMm = 9999.0f;
						Metric.MaxScreenSpaceClearanceMm = -9999.0f;
					}

					const TArray<FLinearColor>& DIn = PerCompAov[InnerIdx].DepthPixels;
					const TArray<FLinearColor>& DOut = PerCompAov[OuterIdx].DepthPixels;
					const TArray<FLinearColor>& NIn = PerCompAov[InnerIdx].NormalPixels;
					const TArray<FLinearColor>& NOut = PerCompAov[OuterIdx].NormalPixels;

					// Erode only 1 px instead of 2 px so narrow collar rims are still sampled
					for (int32 y = 1; y < SafeRes - 1; ++y)
					{
						for (int32 x = 1; x < SafeRes - 1; ++x)
						{
							const int32 Idx = y * SafeRes + x;
							const float InD = DIn[Idx].R;
							const float OutD = DOut[Idx].R;
							if (!IsValidFgDepth(InD) || !IsValidFgDepth(OutD)) continue;

							// Guard against silhouette edge grazing pixels
							if (!IsValidFgDepth(DOut[Idx - 1].R) || !IsValidFgDepth(DOut[Idx + 1].R) ||
								!IsValidFgDepth(DOut[Idx - SafeRes].R) || !IsValidFgDepth(DOut[Idx + SafeRes].R))
							{
								continue;
							}

							const float DepthDiffCm = InD - OutD; // > 0 => Outer closer to camera (clearance); < 0 => Inner pokes through Outer
							// Positive clearance searches up to SafeMaxSearchCm (catches 2-25 cm hovering garments), while negative
							// penetration caps at -3.5 cm so foreground bare limbs (arms/hands/legs 6-25 cm closer to camera in
							// side views) passing in front of a sleeveless garment are not false-flagged as skin poke-through.
							if (DepthDiffCm > SafeMaxSearchCm || DepthDiffCm < -3.5f) continue;

							// Reject pairing front-of-outer with opposite/back-facing surfaces when gap > 3.5cm
							const FVector NormIn = FVector(NIn[Idx].R, NIn[Idx].G, NIn[Idx].B).GetSafeNormal();
							const FVector NormOut = FVector(NOut[Idx].R, NOut[Idx].G, NOut[Idx].B).GetSafeNormal();
							if (FMath::Abs(DepthDiffCm) > 3.5f)
							{
								if (!NormIn.IsNearlyZero() && !NormOut.IsNearlyZero())
								{
									if (FVector::DotProduct(NormIn, NormOut) < 0.25 || FVector::DotProduct(NormOut, -CamFwd) < 0.15)
									{
										continue;
									}
								}
							}

							const float ClearanceMm = DepthDiffCm * 10.0f;
							++Metric.OverlappingPixelCount;
							Samples.Add(ClearanceMm);

							if (ClearanceMm < Metric.MinScreenSpaceClearanceMm)
							{
								Metric.MinScreenSpaceClearanceMm = ClearanceMm;
								if (ClearanceMm < -0.25f)
								{
									Metric.WorstPokeWorldLocation = UnprojOrtho(x, y, InD);
								}
							}
							if (ClearanceMm > Metric.MaxScreenSpaceClearanceMm)
							{
								Metric.MaxScreenSpaceClearanceMm = ClearanceMm;
								if (ClearanceMm > SafeHoverThresholdMm)
								{
									Metric.WorstFloatingWorldLocation = UnprojOrtho(x, y, OutD);
								}
							}

							if (ClearanceMm < -0.25f)
							{
								++Metric.PokeThroughPixelCount;
								++ViewPokeCount;
								ViewDefectMask[Idx] = true;
								const float Sev = FMath::Abs(ClearanceMm) * 4.0f;
								if (Sev > ViewWorstSeverity)
								{
									ViewWorstSeverity = Sev;
									ViewWorstWorld = UnprojOrtho(x, y, InD);
									bHasViewWorstWorld = true;
								}
							}
							else if (FMath::Abs(ClearanceMm) <= 0.25f)
							{
								++Metric.CoplanarZFightPixelCount;
								++ViewZFightCount;
								ViewDefectMask[Idx] = true;
								const float Sev = 2.0f;
								if (Sev > ViewWorstSeverity)
								{
									ViewWorstSeverity = Sev;
									ViewWorstWorld = UnprojOrtho(x, y, 0.5 * (InD + OutD));
									bHasViewWorstWorld = true;
								}
							}
							else if (ClearanceMm > SafeHoverThresholdMm)
							{
								++Metric.HoveringFloatingPixelCount;
								++ViewHoverCount;
								ViewHoverMask[Idx] = true;
								const float Sev = (ClearanceMm - SafeHoverThresholdMm) * 1.5f;
								if (Sev > ViewWorstSeverity)
								{
									ViewWorstSeverity = Sev;
									ViewWorstWorld = UnprojOrtho(x, y, OutD);
									bHasViewWorstWorld = true;
								}
							}
						}
					}
				}
			}

			// 2. Modular body-part seam audit (same-rank skin pairs e.g. Head/Body/Hands/Feet)
			for (int32 y = 1; y < SafeRes - 1; ++y)
			{
				for (int32 x = 1; x < SafeRes - 1; ++x)
				{
					const int32 Idx = y * SafeRes + x;
					const int32 OwnA = OwnerId[Idx];
					if (OwnA == INDEX_NONE || LayerRanks[OwnA] != 0) continue;

					const int32 Neighbors[2] = { Idx + 1, Idx + SafeRes };
					for (int32 n = 0; n < 2; ++n)
					{
						const int32 NIdx = Neighbors[n];
						const int32 OwnB = OwnerId[NIdx];
						if (OwnB == INDEX_NONE || OwnB == OwnA || LayerRanks[OwnB] != 0) continue;

						const float Da = PerCompAov[OwnA].DepthPixels[Idx].R;
						const float Db = PerCompAov[OwnB].DepthPixels[NIdx].R;
						if (!IsValidFgDepth(Da) || !IsValidFgDepth(Db)) continue;
						const float StepMm = FMath::Abs(Da - Db) * 10.0f;
						if (StepMm > 60.0f) continue; // Genuine occlusion silhouette, not a seam

						const int32 KeyA = FMath::Min(OwnA, OwnB);
						const int32 KeyB = FMath::Max(OwnA, OwnB);
						const TPair<int32, int32> SeamKey(KeyA, KeyB);

						FModularSeamMetric& SM = SeamMetricMap.FindOrAdd(SeamKey);
						if (SM.ComponentA.IsEmpty())
						{
							SM.ComponentA = VisibleComps[KeyA]->GetName();
							SM.ComponentB = VisibleComps[KeyB]->GetName();
						}
						++SM.BoundaryPixelCount;
						SeamStepSamplesMap.FindOrAdd(SeamKey).Add(StepMm);

						if (StepMm > SM.MaxDepthStepMm)
						{
							SM.MaxDepthStepMm = StepMm;
							SM.WorstSeamWorldLocation = UnprojOrtho(x, y, 0.5 * (Da + Db));
						}
						if (StepMm > 2.0f)
						{
							ViewDefectMask[Idx] = true;
							++ViewSeamStepDefectCount;
							const float Sev = StepMm * 3.0f;
							if (Sev > ViewWorstSeverity)
							{
								ViewWorstSeverity = Sev;
								ViewWorstWorld = UnprojOrtho(x, y, 0.5 * (Da + Db));
								bHasViewWorstWorld = true;
							}
						}

						const FVector Na = FVector(PerCompAov[OwnA].NormalPixels[Idx].R, PerCompAov[OwnA].NormalPixels[Idx].G, PerCompAov[OwnA].NormalPixels[Idx].B).GetSafeNormal();
						const FVector Nb = FVector(PerCompAov[OwnB].NormalPixels[NIdx].R, PerCompAov[OwnB].NormalPixels[NIdx].G, PerCompAov[OwnB].NormalPixels[NIdx].B).GetSafeNormal();
						if (!Na.IsNearlyZero() && !Nb.IsNearlyZero())
						{
							const float Ang = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(Na, Nb), -1.0, 1.0))));
							SeamNormSumMap.FindOrAdd(SeamKey) += Ang;
							SM.MaxNormalDiscontinuityDeg = FMath::Max(SM.MaxNormalDiscontinuityDeg, Ang);
						}
					}
				}
			}

			// 2b. Dedicated background-pixel pass: detects BOTH partial AND full-width 1px seam cracks sandwiched
			// between two DIFFERENT rank-0 modular skin components (no double-counting and no false single-mesh pinholes).
			for (int32 y = 1; y < SafeRes - 1; ++y)
			{
				for (int32 x = 1; x < SafeRes - 1; ++x)
				{
					const int32 BgIdx = y * SafeRes + x;
					if (OwnerId[BgIdx] != INDEX_NONE) continue;

					int32 CrackOwnA = INDEX_NONE;
					int32 CrackOwnB = INDEX_NONE;
					double CrackDepthCm = 0.0;

					auto TrySpanAxis = [&](int32 StepX, int32 StepY) -> bool
					{
						int32 IdxNeg = INDEX_NONE;
						int32 OwnNeg = INDEX_NONE;
						int32 DistNeg = 0;
						for (int32 d = 1; d <= 2; ++d)
						{
							const int32 nx = x - StepX * d;
							const int32 ny = y - StepY * d;
							if (nx < 0 || nx >= SafeRes || ny < 0 || ny >= SafeRes) break;
							const int32 candIdx = ny * SafeRes + nx;
							if (OwnerId[candIdx] != INDEX_NONE)
							{
								IdxNeg = candIdx;
								OwnNeg = OwnerId[candIdx];
								DistNeg = d;
								break;
							}
						}
						if (OwnNeg == INDEX_NONE || LayerRanks[OwnNeg] != 0) return false;

						int32 IdxPos = INDEX_NONE;
						int32 OwnPos = INDEX_NONE;
						int32 DistPos = 0;
						for (int32 d = 1; d <= 2; ++d)
						{
							const int32 px = x + StepX * d;
							const int32 py = y + StepY * d;
							if (px < 0 || px >= SafeRes || py < 0 || py >= SafeRes) break;
							const int32 candIdx = py * SafeRes + px;
							if (OwnerId[candIdx] != INDEX_NONE)
							{
								IdxPos = candIdx;
								OwnPos = OwnerId[candIdx];
								DistPos = d;
								break;
							}
						}
						if (OwnPos == INDEX_NONE || OwnPos == OwnNeg || LayerRanks[OwnPos] != 0) return false;
						if (DistNeg + DistPos > 4) return false;

						const float DL = PerCompAov[OwnNeg].DepthPixels[IdxNeg].R;
						const float DR = PerCompAov[OwnPos].DepthPixels[IdxPos].R;
						if (!IsValidFgDepth(DL) || !IsValidFgDepth(DR)) return false;
						if (FMath::Abs(DL - DR) * 10.0f > 60.0f) return false;
						CrackOwnA = FMath::Min(OwnNeg, OwnPos);
						CrackOwnB = FMath::Max(OwnNeg, OwnPos);
						CrackDepthCm = 0.5 * (static_cast<double>(DL) + static_cast<double>(DR));
						return true;
					};

					if (!TrySpanAxis(1, 0))
					{
						TrySpanAxis(0, 1);
					}
					if (CrackOwnA == INDEX_NONE) continue;

					const TPair<int32, int32> SeamKey(CrackOwnA, CrackOwnB);
					FModularSeamMetric& SM = SeamMetricMap.FindOrAdd(SeamKey);
					if (SM.ComponentA.IsEmpty())
					{
						SM.ComponentA = VisibleComps[CrackOwnA]->GetName();
						SM.ComponentB = VisibleComps[CrackOwnB]->GetName();
					}
					++SM.BackgroundCrackPixelCount;
					++ViewCrackCount;
					ViewDefectMask[BgIdx] = true;
					const FVector CrackWorld = UnprojOrtho(x, y, CrackDepthCm);
					if (SM.WorstSeamWorldLocation.IsNearlyZero())
					{
						SM.WorstSeamWorldLocation = CrackWorld;
					}
					const float Sev = 250.0f;
					if (Sev > ViewWorstSeverity)
					{
						ViewWorstSeverity = Sev;
						ViewWorstWorld = CrackWorld;
						bHasViewWorstWorld = true;
					}
				}
			}

			const int32 ViewScore = ViewPokeCount * 4 + ViewCrackCount * 8 + ViewZFightCount * 2 + ViewSeamStepDefectCount * 3 + ViewHoverCount;
			if (ViewScore > WorstViewDefectScore)
			{
				WorstViewDefectScore = ViewScore;
				WorstViewIdx = vIdx;
				WorstViewCamLoc = CamLoc;
				WorstViewCamRot = CamRot;
				WorstViewDefectWorld = ViewWorstWorld;
				bHasWorstViewDefectWorld = bHasViewWorstWorld;
				WorstCompositeAov = CompAllAov;
				WorstDefectMask = ViewDefectMask;
				WorstHoverMask = ViewHoverMask;
			}

			if (vIdx == 0)
			{
				FirstCompositeAov = MoveTemp(CompAllAov);
				FirstDefectMask = MoveTemp(ViewDefectMask);
				FirstHoverMask = MoveTemp(ViewHoverMask);
			}
		}

		if (WorstViewIdx != INDEX_NONE && SphereViews.IsValidIndex(WorstViewIdx))
		{
			Report.WorstDefectViewName = SphereViews[WorstViewIdx].Name;
			Report.WorstDefectViewScore = WorstViewDefectScore;
			Report.WorstDefectWorldLocation = WorstViewDefectWorld;
		}

		auto QuantileSorted = [](const TArray<float>& Sorted, float Q) -> float
		{
			if (Sorted.Num() == 0) return 0.0f;
			const int32 Idx = FMath::Clamp(FMath::FloorToInt32(Q * static_cast<float>(Sorted.Num() - 1)), 0, Sorted.Num() - 1);
			return Sorted[Idx];
		};

		for (auto& KV : PairMetricMap)
		{
			FLayerPairMetric& M = KV.Value;
			if (M.OverlappingPixelCount <= 0) continue;
			if (TArray<float>* Samples = PairClearanceSamplesMap.Find(KV.Key))
			{
				Samples->Sort();
				M.P50ScreenSpaceClearanceMm = QuantileSorted(*Samples, 0.50f);
				M.P90ScreenSpaceClearanceMm = QuantileSorted(*Samples, 0.90f);
				M.P95ScreenSpaceClearanceMm = QuantileSorted(*Samples, 0.95f);
			}
			Report.TotalPokeThroughPixels += M.PokeThroughPixelCount;
			Report.TotalCoplanarZFightPixels += M.CoplanarZFightPixelCount;
			Report.TotalHoveringFloatingPixels += M.HoveringFloatingPixelCount;
			Report.WorstScreenSpaceClearanceMm = FMath::Min(Report.WorstScreenSpaceClearanceMm, M.MinScreenSpaceClearanceMm);
			Report.WorstP95HoverClearanceMm = FMath::Max(Report.WorstP95HoverClearanceMm, M.P95ScreenSpaceClearanceMm);
			Report.LayerPairMetrics.Add(M);
		}

		for (auto& KV : SeamMetricMap)
		{
			FModularSeamMetric& SM = KV.Value;
			if (SM.BoundaryPixelCount <= 0 && SM.BackgroundCrackPixelCount <= 0) continue;
			if (TArray<float>* Steps = SeamStepSamplesMap.Find(KV.Key))
			{
				Steps->Sort();
				SM.P95DepthStepMm = QuantileSorted(*Steps, 0.95f);
			}
			if (SM.BoundaryPixelCount > 0)
			{
				if (const double* NormSum = SeamNormSumMap.Find(KV.Key))
				{
					SM.MeanNormalDiscontinuityDeg = static_cast<float>(*NormSum / static_cast<double>(SM.BoundaryPixelCount));
				}
			}
			Report.TotalModularSeamCrackPixels += SM.BackgroundCrackPixelCount;
			Report.WorstModularSeamStepMm = FMath::Max(Report.WorstModularSeamStepMm, SM.P95DepthStepMm);
			Report.ModularSeamMetrics.Add(SM);
		}

		if (!OptionalDiagnosticStripPngPath.IsEmpty() && FirstCompositeAov.DepthPixels.Num() == SafeRes * SafeRes)
		{
			const FString Footer = FString::Printf(
				TEXT("%s | Comps=%d Views=%d Worst=%s | PokePx=%d ZFightPx=%d HoverPx=%d (P95=%.1fmm) | SeamCracks=%d StepP95=%.2fmm | Fallback=%d"),
				*TargetActor->GetName(),
				Report.VisibleComponentCount,
				Report.EvaluatedViewCount,
				Report.WorstDefectViewName.IsEmpty() ? TEXT("NONE") : *Report.WorstDefectViewName,
				Report.TotalPokeThroughPixels,
				Report.TotalCoplanarZFightPixels,
				Report.TotalHoveringFloatingPixels,
				Report.WorstP95HoverClearanceMm,
				Report.TotalModularSeamCrackPixels,
				Report.WorstModularSeamStepMm,
				Report.FallbackMaterialComponentCount);

			if (ComposeDiagnosticStripPng(
				OptionalDiagnosticStripPngPath,
				FirstCompositeAov,
				nullptr,
				nullptr,
				nullptr,
				&FirstDefectMask,
				&FirstHoverMask,
				Report.FallbackMaterialComponentCount > 0,
				Footer))
			{
				Report.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(OptionalDiagnosticStripPngPath);
			}

			// Auto-surface the worst off-axis view (when non-Front) + tight 1:1 orthographic zoom (for ANY worst view, including Front)
			if (WorstViewIdx >= 0 && WorstViewDefectScore > 0 && SphereViews.IsValidIndex(WorstViewIdx))
			{
				const FString BaseDir = FPaths::GetPath(OptionalDiagnosticStripPngPath);
				const FString BaseStem = FPaths::GetBaseFilename(OptionalDiagnosticStripPngPath);

				if (WorstViewIdx > 0)
				{
					const FString WorstPngPath = FPaths::Combine(BaseDir, FString::Printf(TEXT("%s_worst_%s.png"), *BaseStem, SphereViews[WorstViewIdx].Name));

					if (Session.HasHardwareRhi())
					{
						Session.CaptureAovFrame(VisibleComps, WorstViewCamLoc, WorstViewCamRot, /*bOrtho=*/true, OrthoWidth, /*bBase=*/true, /*bHdr=*/true, WorstCompositeAov);
					}

					const FString WorstFooter = FString::Printf(
						TEXT("AUTO WORST VIEW [%s] | Score=%d | %s | Poke=%d Hover=%d Cracks=%d"),
						SphereViews[WorstViewIdx].Name,
						WorstViewDefectScore,
						*TargetActor->GetName(),
						Report.TotalPokeThroughPixels,
						Report.TotalHoveringFloatingPixels,
						Report.TotalModularSeamCrackPixels);

					if (WorstCompositeAov.DepthPixels.Num() == SafeRes * SafeRes && ComposeDiagnosticStripPng(
						WorstPngPath,
						WorstCompositeAov,
						nullptr,
						nullptr,
						nullptr,
						&WorstDefectMask,
						&WorstHoverMask,
						false,
						WorstFooter))
					{
						Report.WorstDefectStripPngPath = FPaths::ConvertRelativePathToFull(WorstPngPath);
					}
				}

				if (bHasWorstViewDefectWorld)
				{
					const FString ZoomPngPath = FPaths::Combine(BaseDir, FString::Printf(TEXT("%s_worst_zoom_%s.png"), *BaseStem, SphereViews[WorstViewIdx].Name));
					const FVector ZoomOutDir = SphereViews[WorstViewIdx].OutDir;
					// Place orthographic zoom camera strictly outside CombinedBounds along ZoomOutDir so it never clips inside foreground limbs
					const FVector BoundsExt = CombinedBounds.GetExtent();
					const double BoundsHalfProj =
						FMath::Abs(ZoomOutDir.X) * BoundsExt.X +
						FMath::Abs(ZoomOutDir.Y) * BoundsExt.Y +
						FMath::Abs(ZoomOutDir.Z) * BoundsExt.Z;
					const double DefectProj = FVector::DotProduct(WorstViewDefectWorld - Center, ZoomOutDir);
					const double ZoomDist = FMath::Max(static_cast<double>(CamDist), (BoundsHalfProj - DefectProj) + 60.0);
					const FVector ZoomCamLoc = WorstViewDefectWorld + ZoomOutDir * ZoomDist;
					const FRotator ZoomCamRot = FRotationMatrix::MakeFromXZ(-ZoomOutDir, SphereViews[WorstViewIdx].UpHint).Rotator();

					FAovFrame ZoomAov;
					if (Session.HasHardwareRhi())
					{
						Session.CaptureAovFrame(VisibleComps, ZoomCamLoc, ZoomCamRot, /*bOrtho=*/true, 24.0f, /*bBase=*/true, /*bHdr=*/true, ZoomAov);
					}
					else
					{
						FCaptureSession::SoftwareRasterizeAovFrame(CompGeoms, ZoomCamLoc, ZoomCamRot, /*bOrtho=*/true, 24.0f, SafeRes, ZoomAov);
					}

					const FString ZoomFooter = FString::Printf(
						TEXT("WORST DEFECT ZOOM [%s] @ (%.1f, %.1f, %.1f) | %s"),
						SphereViews[WorstViewIdx].Name,
						WorstViewDefectWorld.X, WorstViewDefectWorld.Y, WorstViewDefectWorld.Z,
						*TargetActor->GetName());

					if (ZoomAov.DepthPixels.Num() == SafeRes * SafeRes && ComposeDiagnosticStripPng(
						ZoomPngPath,
						ZoomAov,
						nullptr,
						nullptr,
						nullptr,
						nullptr,
						nullptr,
						false,
						ZoomFooter))
					{
						Report.WorstDefectZoomPngPath = FPaths::ConvertRelativePathToFull(ZoomPngPath);
					}
				}
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — MultiComponent] %s | Comps=%d Views=%d RHI=%s WorstView=%s(Score=%d) | Pairs=%d PokePx=%d ZFightPx=%d HoverPx=%d MinClear=%.2fmm MaxP95Hover=%.1fmm | Seams=%d Cracks=%d MaxStepP95=%.2fmm | FallbackMats=%d"),
			*TargetActor->GetName(),
			Report.VisibleComponentCount,
			Report.EvaluatedViewCount,
			Report.bUsedHardwareRhi ? TEXT("GPU") : TEXT("CPU"),
			Report.WorstDefectViewName.IsEmpty() ? TEXT("NONE") : *Report.WorstDefectViewName,
			Report.WorstDefectViewScore,
			Report.LayerPairMetrics.Num(),
			Report.TotalPokeThroughPixels,
			Report.TotalCoplanarZFightPixels,
			Report.TotalHoveringFloatingPixels,
			Report.WorstScreenSpaceClearanceMm < 9998.0f ? Report.WorstScreenSpaceClearanceMm : 0.0f,
			Report.WorstP95HoverClearanceMm,
			Report.ModularSeamMetrics.Num(),
			Report.TotalModularSeamCrackPixels,
			Report.WorstModularSeamStepMm,
			Report.FallbackMaterialComponentCount);

		return Report;
	}
}
