// Copyright Solarian Industries LLC. MIT License.

#include "ADO/ADO_ContourSymmetry.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Components/DynamicMeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/Actor.h"
#include "Misc/Paths.h"
#include "PreviewScene.h"
#include "UObject/GCObjectScopeGuard.h"

#if ADO_WITH_GEOMETRY_COLLECTION
	#include "GeometryCollection/GeometryCollectionComponent.h"
	#include "GeometryCollection/GeometryCollectionObject.h"
#endif

namespace ADO_NS
{
	namespace ContourInternal
	{
		struct FPointHashGrid
		{
			TArray<FVector> Points;
			TMap<FIntVector, TArray<int32>> Cells;
			double CellSizeCm = 2.0;

			void Build(const TArray<FVector>& InPoints, double InCellSizeCm)
			{
				Points = InPoints;
				CellSizeCm = FMath::Max(InCellSizeCm, 0.5);
				Cells.Reset();
				for (int32 i = 0; i < Points.Num(); ++i)
				{
					Cells.FindOrAdd(ToCell(Points[i])).Add(i);
				}
			}

			FIntVector ToCell(const FVector& P) const
			{
				return FIntVector(
					FMath::FloorToInt(P.X / CellSizeCm),
					FMath::FloorToInt(P.Y / CellSizeCm),
					FMath::FloorToInt(P.Z / CellSizeCm));
			}

			double QueryNearestDistCm(const FVector& Q, int32 MaxRadius = 4) const
			{
				if (Points.Num() == 0) return 0.0;
				const FIntVector Base = ToCell(Q);
				double BestD2 = 1.0e18;
				for (int32 r = 0; r <= MaxRadius; ++r)
				{
					for (int32 dz = -r; dz <= r; ++dz)
					{
						for (int32 dy = -r; dy <= r; ++dy)
						{
							for (int32 dx = -r; dx <= r; ++dx)
							{
								if (r > 0 && FMath::Abs(dx) != r && FMath::Abs(dy) != r && FMath::Abs(dz) != r) continue;
								if (const TArray<int32>* Bucket = Cells.Find(FIntVector(Base.X + dx, Base.Y + dy, Base.Z + dz)))
								{
									for (int32 Idx : *Bucket)
									{
										BestD2 = FMath::Min(BestD2, FVector::DistSquared(Q, Points[Idx]));
									}
								}
							}
						}
					}
					const double Bound = FMath::Max(0.0, static_cast<double>(r) * CellSizeCm);
					if (BestD2 <= Bound * Bound) break;
				}
				const double MaxBound = FMath::Max(0.0, static_cast<double>(MaxRadius) * CellSizeCm);
				if (BestD2 > MaxBound * MaxBound)
				{
					for (const FVector& P : Points)
					{
						BestD2 = FMath::Min(BestD2, FVector::DistSquared(Q, P));
					}
				}
				return FMath::Sqrt(BestD2);
			}
		};

		float QuantileSorted(const TArray<float>& Sorted, float Q)
		{
			if (Sorted.Num() == 0) return 0.0f;
			const int32 Idx = FMath::Clamp(FMath::FloorToInt(Q * static_cast<float>(Sorted.Num() - 1)), 0, Sorted.Num() - 1);
			return Sorted[Idx];
		}
	}

	FContourAndSymmetryReport RunContourAndSymmetryDataOptics(
		UObject* TargetActorOrComponentOrAsset,
		int32 Resolution,
		const FString& OptionalDiagnosticStripPngPath,
		const FString& OptionalFaceRoiMatcapPngPath,
		int32 FaceRoiResolution)
	{
		FContourAndSymmetryReport Report;
		Report.bPass1VisualSanityClean = false;
		Report.BilateralSilhouetteOverlapIoU = 0.0f;
		if (!TargetActorOrComponentOrAsset)
		{
			Report.DetectedSanityAnomalies.Add(TEXT("Target is null."));
			Report.SummaryLog = TEXT("[AgentDataOptics — Contour & Symmetry] Failed: Target is null.");
			return Report;
		}

		const int32 SafeRes = FMath::Clamp(Resolution, 128, 1024);
		FGCObjectScopeGuard TargetGuard(TargetActorOrComponentOrAsset);

		TUniquePtr<FPreviewScene> TransientScene;
		TArray<UPrimitiveComponent*> Comps;
		UWorld* EvalWorld = nullptr;

		if (AActor* Actor = Cast<AActor>(TargetActorOrComponentOrAsset))
		{
			EvalWorld = Actor->GetWorld();
			TInlineComponentArray<UPrimitiveComponent*> AllPrims(Actor);
			for (UPrimitiveComponent* Prim : AllPrims)
			{
				if (!Prim || !Prim->IsRegistered() || !static_cast<const USceneComponent*>(Prim)->IsVisible()) continue;
				if (Prim->ComponentHasTag(TEXT("ADO_Ignore")) || Prim->ComponentHasTag(TEXT("PP_Internal_IKRetargetSource"))) continue;
				bool bSupported = (Cast<USkinnedMeshComponent>(Prim) != nullptr)
					|| (Cast<UStaticMeshComponent>(Prim) != nullptr)
					|| (Cast<UDynamicMeshComponent>(Prim) != nullptr);
#if ADO_WITH_GEOMETRY_COLLECTION
				bSupported = bSupported || (Cast<UGeometryCollectionComponent>(Prim) != nullptr);
#endif
				if (bSupported) Comps.Add(Prim);
			}
		}
		else if (UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(TargetActorOrComponentOrAsset))
		{
			EvalWorld = Prim->GetWorld();
			Comps.Add(Prim);
		}
		else if (USkeletalMesh* SkelMesh = Cast<USkeletalMesh>(TargetActorOrComponentOrAsset))
		{
			FPreviewScene::ConstructionValues CV; CV.SetTransactional(false); CV.SetCreatePhysicsScene(false);
			TransientScene = MakeUnique<FPreviewScene>(CV);
			EvalWorld = TransientScene->GetWorld();
			USkeletalMeshComponent* Comp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
			Comp->SetSkeletalMesh(SkelMesh);
			TransientScene->AddComponent(Comp, FTransform::Identity);
			Comp->InitAnim(true);
			Comp->RefreshBoneTransforms();
			Comps.Add(Comp);
		}
		else if (UStaticMesh* StaticMesh = Cast<UStaticMesh>(TargetActorOrComponentOrAsset))
		{
			FPreviewScene::ConstructionValues CV; CV.SetTransactional(false); CV.SetCreatePhysicsScene(false);
			TransientScene = MakeUnique<FPreviewScene>(CV);
			EvalWorld = TransientScene->GetWorld();
			UStaticMeshComponent* Comp = NewObject<UStaticMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
			Comp->SetStaticMesh(StaticMesh);
			TransientScene->AddComponent(Comp, FTransform::Identity);
			Comps.Add(Comp);
		}
		else if (USkinnedAsset* SkinnedCloth = Cast<USkinnedAsset>(TargetActorOrComponentOrAsset))
		{
			FPreviewScene::ConstructionValues CV; CV.SetTransactional(false); CV.SetCreatePhysicsScene(false);
			TransientScene = MakeUnique<FPreviewScene>(CV);
			EvalWorld = TransientScene->GetWorld();
			if (USkinnedMeshComponent* Comp = SpawnTransientChaosClothComponent(SkinnedCloth, *TransientScene))
			{
				Comps.Add(Comp);
			}
		}
#if ADO_WITH_GEOMETRY_COLLECTION
		else if (UGeometryCollection* GCAsset = Cast<UGeometryCollection>(TargetActorOrComponentOrAsset))
		{
			FPreviewScene::ConstructionValues CV; CV.SetTransactional(false); CV.SetCreatePhysicsScene(false);
			TransientScene = MakeUnique<FPreviewScene>(CV);
			EvalWorld = TransientScene->GetWorld();
			UGeometryCollectionComponent* Comp = NewObject<UGeometryCollectionComponent>(GetTransientPackage(), NAME_None, RF_Transient);
			Comp->SetRestCollection(GCAsset);
			TransientScene->AddComponent(Comp, FTransform::Identity);
			Comps.Add(Comp);
		}
#endif

		if (Comps.Num() == 0)
		{
			Report.DetectedSanityAnomalies.Add(TEXT("No evaluable mesh components found."));
			Report.SummaryLog = TEXT("[AgentDataOptics — Contour & Symmetry] No evaluable mesh components found.");
			return Report;
		}

		FCaptureSession Session(EvalWorld, SafeRes);
		Report.bUsedHardwareRhi = Session.HasHardwareRhi();
		Session.PrepareFrameForComponents(Comps);

		TArray<const FActualGpuMeshReadbackData*> Geoms;
		FBox Bounds(ForceInit);
		for (UPrimitiveComponent* C : Comps)
		{
			const FActualGpuMeshReadbackData* G = Session.GetOrReadGeometry(C);
			Geoms.Add(G);
			if (G)
			{
				for (int32 i = 0; i < G->WorldPositions.Num(); ++i)
				{
					if ((!G->ValidSectionVertexMask.IsValidIndex(i) || G->ValidSectionVertexMask[i]) && !G->WorldPositions[i].ContainsNaN())
					{
						Bounds += G->WorldPositions[i];
					}
				}
			}
			else
			{
				Bounds += C->Bounds.GetBox();
			}
		}
		if (!Bounds.IsValid)
		{
			Report.DetectedSanityAnomalies.Add(TEXT("Invalid mesh bounds."));
			Report.SummaryLog = TEXT("[AgentDataOptics — Contour & Symmetry] Invalid mesh bounds.");
			return Report;
		}

		FVector UpAxis = FVector::UpVector;
		const FQuat InitRot = Comps[0]->GetComponentQuat();
		FVector LateralAxis = InitRot.RotateVector(FVector::ForwardVector).GetSafeNormal();
		FVector ForwardAxis = InitRot.RotateVector(FVector::RightVector).GetSafeNormal();
		if (LateralAxis.IsNearlyZero()) LateralAxis = FVector::ForwardVector;
		if (ForwardAxis.IsNearlyZero()) ForwardAxis = FVector::RightVector;
		FVector HeadWorldLocation = FVector::ZeroVector;
		bool bHasHeadBone = false;
		bool bResolvedClavicles = false;
		bool bResolvedFallbackSkel = false;

		for (UPrimitiveComponent* C : Comps)
		{
			if (USkeletalMeshComponent* SkelC = Cast<USkeletalMeshComponent>(C))
			{
				if (!bResolvedClavicles)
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
							LateralAxis = Lat;
							ForwardAxis = FVector::CrossProduct(UpAxis, LateralAxis).GetSafeNormal();
							bResolvedClavicles = true;
						}
					}
					else if (!bResolvedFallbackSkel)
					{
						const FQuat Rot = SkelC->GetComponentQuat();
						LateralAxis = Rot.RotateVector(FVector::ForwardVector).GetSafeNormal();
						ForwardAxis = Rot.RotateVector(FVector::RightVector).GetSafeNormal();
						bResolvedFallbackSkel = true;
					}
				}
				if (!bHasHeadBone)
				{
					const int32 HeadIdx = SkelC->GetBoneIndex(TEXT("head"));
					if (HeadIdx != INDEX_NONE)
					{
						HeadWorldLocation = SkelC->GetBoneLocation(TEXT("head"), EBoneSpaces::WorldSpace);
						bHasHeadBone = true;
					}
				}
				if (bResolvedClavicles && bHasHeadBone)
				{
					break;
				}
			}
		}

		const FVector Center = Bounds.GetCenter();
		const FVector Size = Bounds.GetSize();
		const float MaxSpan = static_cast<float>(FMath::Max3(Size.X, Size.Y, Size.Z));
		const float OrthoWidth = FMath::Max(MaxSpan * 1.15f, 20.0f);
		const float CamDist = FMath::Max(MaxSpan * 2.5f, 120.0f);

		const FVector FrontCamLoc = Center + ForwardAxis * CamDist;
		const FRotator FrontCamRot = (-ForwardAxis).Rotation();
		const FVector SideCamLoc = Center + LateralAxis * CamDist;
		const FRotator SideCamRot = (-LateralAxis).Rotation();

		FAovFrame FrontAov, SideAov;
		if (Session.HasHardwareRhi())
		{
			Session.CaptureAovFrame(Comps, FrontCamLoc, FrontCamRot, /*bOrtho=*/true, OrthoWidth, /*bBase=*/true, /*bHdr=*/!OptionalDiagnosticStripPngPath.IsEmpty(), FrontAov);
			Session.CaptureAovFrame(Comps, SideCamLoc, SideCamRot, /*bOrtho=*/true, OrthoWidth, /*bBase=*/false, /*bHdr=*/false, SideAov);
		}
		else
		{
			FCaptureSession::SoftwareRasterizeAovFrame(Geoms, FrontCamLoc, FrontCamRot, /*bOrtho=*/true, OrthoWidth, SafeRes, FrontAov);
			FCaptureSession::SoftwareRasterizeAovFrame(Geoms, SideCamLoc, SideCamRot, /*bOrtho=*/true, OrthoWidth, SafeRes, SideAov);
		}

		const float MaxValidDepth = CamDist + MaxSpan * 2.0f;
		auto IsValidFg = [MaxValidDepth](float D) -> bool { return FMath::IsFinite(D) && D > 0.5f && D < MaxValidDepth; };

		// 1. 2D Front/Side cross-section silhouette metrics + bilateral depth/normal symmetry
		TArray<bool> AnomalyMask;
		const int32 ExpectedPx = SafeRes * SafeRes;
		if (FrontAov.DepthPixels.Num() == ExpectedPx && FrontAov.NormalPixels.Num() == ExpectedPx &&
			SideAov.DepthPixels.Num() == ExpectedPx)
		{
			const float CmPerPx = OrthoWidth / static_cast<float>(SafeRes);
			int32 MinFgRow = SafeRes, MaxFgRow = -1;
			for (int32 y = 0; y < SafeRes; ++y)
			{
				for (int32 x = 0; x < SafeRes; ++x)
				{
					if (IsValidFg(FrontAov.DepthPixels[y * SafeRes + x].R))
					{
						MinFgRow = FMath::Min(MinFgRow, y);
						MaxFgRow = FMath::Max(MaxFgRow, y);
					}
				}
			}

			if (MaxFgRow > MinFgRow)
			{
				const float FgSpanRows = static_cast<float>(MaxFgRow - MinFgRow);
				Report.TotalHeightCm = FgSpanRows * CmPerPx;

				const int32 NumBins = 32;
				Report.FrontWidthProfileCm.SetNumZeroed(NumBins);
				Report.SideDepthProfileCm.SetNumZeroed(NumBins);
				for (int32 b = 0; b < NumBins; ++b)
				{
					const float Frac = (static_cast<float>(b) + 0.5f) / static_cast<float>(NumBins);
					// b=0 => bottom (MaxFgRow), b=31 => top (MinFgRow)
					const int32 Row = FMath::Clamp(FMath::RoundToInt(static_cast<float>(MaxFgRow) - Frac * FgSpanRows), 0, SafeRes - 1);

					int32 FL = SafeRes, FR = -1;
					int32 SL = SafeRes, SR = -1;
					for (int32 x = 0; x < SafeRes; ++x)
					{
						if (IsValidFg(FrontAov.DepthPixels[Row * SafeRes + x].R)) { FL = FMath::Min(FL, x); FR = FMath::Max(FR, x); }
						if (IsValidFg(SideAov.DepthPixels[Row * SafeRes + x].R)) { SL = FMath::Min(SL, x); SR = FMath::Max(SR, x); }
					}
					Report.FrontWidthProfileCm[b] = (FR >= FL) ? static_cast<float>(FR - FL + 1) * CmPerPx : 0.0f;
					Report.SideDepthProfileCm[b] = (SR >= SL) ? static_cast<float>(SR - SL + 1) * CmPerPx : 0.0f;
				}

				auto MaxInRange = [&](const TArray<float>& Arr, int32 B0, int32 B1) -> float
				{
					float M = 0.0f;
					for (int32 i = FMath::Clamp(B0, 0, Arr.Num() - 1); i <= FMath::Clamp(B1, 0, Arr.Num() - 1); ++i) M = FMath::Max(M, Arr[i]);
					return M;
				};
				auto MinNonZeroInRange = [&](const TArray<float>& Arr, int32 B0, int32 B1) -> float
				{
					float M = 1.0e6f;
					for (int32 i = FMath::Clamp(B0, 0, Arr.Num() - 1); i <= FMath::Clamp(B1, 0, Arr.Num() - 1); ++i)
					{
						if (Arr[i] > 0.1f) M = FMath::Min(M, Arr[i]);
					}
					return (M < 1.0e5f) ? M : 0.0f;
				};

				Report.ShoulderPeakWidthCm = MaxInRange(Report.FrontWidthProfileCm, 23, 27);
				Report.BustPeakDepthCm = MaxInRange(Report.SideDepthProfileCm, 20, 24);
				Report.WaistMinWidthCm = MinNonZeroInRange(Report.FrontWidthProfileCm, 17, 21);
				Report.HipPeakWidthCm = MaxInRange(Report.FrontWidthProfileCm, 13, 17);
				Report.NeckMinWidthCm = MinNonZeroInRange(Report.FrontWidthProfileCm, 26, 29);

				// Bilateral Front depth & normal symmetry + vertical single-ring weight-cliff detection
				TArray<float> AsymSamplesMm;
				AnomalyMask.Init(false, SafeRes * SafeRes);
				double DepthSqSum = 0.0;
				double NormAngSum = 0.0;
				int32 SymCount = 0;
				int32 UnionFg = 0;
				int32 IntersectFg = 0;
				double CentroidX = (static_cast<double>(SafeRes) - 1.0) * 0.5;

				// Center CentroidX continuously on foreground X centroid (avoids 1px rounding shift on even resolutions!)
				double SumX = 0.0;
				int32 CntX = 0;
				for (int32 y = MinFgRow; y <= MaxFgRow; ++y)
				{
					for (int32 x = 0; x < SafeRes; ++x)
					{
						if (IsValidFg(FrontAov.DepthPixels[y * SafeRes + x].R))
						{
							SumX += static_cast<double>(x);
							++CntX;
						}
					}
				}
				if (CntX > 0)
				{
					CentroidX = FMath::Clamp(SumX / static_cast<double>(CntX), 1.0, static_cast<double>(SafeRes) - 2.0);
				}
				// Exact integer involution (MirrorX = TwoCentroidInt - x) guarantees no centerline column is ever skipped!
				const int32 TwoCentroidInt = FMath::RoundToInt(2.0 * CentroidX);
				const int32 MaxLeftX = TwoCentroidInt / 2;

				for (int32 y = MinFgRow; y <= MaxFgRow; ++y)
				{
					// Vertical weight-cliff check on front-facing interior torso pixels (ignores grazing silhouettes & limb occlusions >= 45 mm)
					if (y >= 3 && y < SafeRes - 3)
					{
						for (int32 x = 2; x < SafeRes - 2; ++x)
						{
							const int32 PIdx = y * SafeRes + x;
							const float D = FrontAov.DepthPixels[PIdx].R;
							if (!IsValidFg(D)) continue;
							const float DUp = FrontAov.DepthPixels[(y - 1) * SafeRes + x].R;
							const float DDn = FrontAov.DepthPixels[(y + 1) * SafeRes + x].R;
							const float DUp3 = FrontAov.DepthPixels[(y - 3) * SafeRes + x].R;
							const float DDn3 = FrontAov.DepthPixels[(y + 3) * SafeRes + x].R;
							const float DLf2 = FrontAov.DepthPixels[y * SafeRes + (x - 2)].R;
							const float DRt2 = FrontAov.DepthPixels[y * SafeRes + (x + 2)].R;
							if (IsValidFg(DUp) && IsValidFg(DDn) && IsValidFg(DUp3) && IsValidFg(DDn3) && IsValidFg(DLf2) && IsValidFg(DRt2))
							{
								const FVector CurN = FVector(FrontAov.NormalPixels[PIdx].R, FrontAov.NormalPixels[PIdx].G, FrontAov.NormalPixels[PIdx].B).GetSafeNormal();
								const FVector UpN = FVector(FrontAov.NormalPixels[(y - 1) * SafeRes + x].R, FrontAov.NormalPixels[(y - 1) * SafeRes + x].G, FrontAov.NormalPixels[(y - 1) * SafeRes + x].B).GetSafeNormal();
								if (FVector::DotProduct(CurN, ForwardAxis) > 0.35 && FVector::DotProduct(UpN, ForwardAxis) > 0.35)
								{
									const float StepMm = FMath::Abs(D - DUp) * 10.0f;
									if (StepMm < 45.0f)
									{
										Report.MaxVerticalWeightCliffStepMm = FMath::Max(Report.MaxVerticalWeightCliffStepMm, StepMm);
									}
								}
							}
						}
					}

					TArray<bool> VisitedRight;
					VisitedRight.Init(false, SafeRes);
					for (int32 x = 0; x <= MaxLeftX; ++x)
					{
						const int32 MirrorX = TwoCentroidInt - x;
						const int32 IdxL = y * SafeRes + x;
						const bool bL = IsValidFg(FrontAov.DepthPixels[IdxL].R);
						if (MirrorX < 0 || MirrorX >= SafeRes)
						{
							if (bL) ++UnionFg;
							continue;
						}
						if (MirrorX == x) continue;
						VisitedRight[MirrorX] = true;
						const int32 IdxR = y * SafeRes + MirrorX;
						const bool bR = IsValidFg(FrontAov.DepthPixels[IdxR].R);
						if (!bL && !bR) continue;
						++UnionFg;
						if (bL && bR)
						{
							++IntersectFg;
							const double DiffMm = static_cast<double>(FMath::Abs(FrontAov.DepthPixels[IdxL].R - FrontAov.DepthPixels[IdxR].R)) * 10.0;
							AsymSamplesMm.Add(static_cast<float>(DiffMm));
							DepthSqSum += DiffMm * DiffMm;
							Report.BilateralDepthMaxAsymmetryMm = FMath::Max(Report.BilateralDepthMaxAsymmetryMm, static_cast<float>(DiffMm));
							if (DiffMm > 5.0)
							{
								AnomalyMask[IdxL] = true;
								AnomalyMask[IdxR] = true;
							}

							const FVector NL = FVector(FrontAov.NormalPixels[IdxL].R, FrontAov.NormalPixels[IdxL].G, FrontAov.NormalPixels[IdxL].B).GetSafeNormal();
							const FVector NR = FVector(FrontAov.NormalPixels[IdxR].R, FrontAov.NormalPixels[IdxR].G, FrontAov.NormalPixels[IdxR].B).GetSafeNormal();
							if (!NL.IsNearlyZero() && !NR.IsNearlyZero())
							{
								// Reflect NR across LateralAxis
								const FVector NRMirrored = (NR - 2.0 * FVector::DotProduct(NR, LateralAxis) * LateralAxis).GetSafeNormal();
								const double Ang = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(NL, NRMirrored), -1.0, 1.0)));
								NormAngSum += Ang;
							}
							++SymCount;
						}
					}
					for (int32 rx = MaxLeftX + 1; rx < SafeRes; ++rx)
					{
						if (!VisitedRight[rx] && IsValidFg(FrontAov.DepthPixels[y * SafeRes + rx].R))
						{
							++UnionFg;
						}
					}
				}

				if (SymCount > 0)
				{
					AsymSamplesMm.Sort();
					Report.BilateralDepthAsymmetryRmsMm = static_cast<float>(FMath::Sqrt(DepthSqSum / static_cast<double>(SymCount)));
					Report.BilateralDepthAsymmetryP95Mm = ContourInternal::QuantileSorted(AsymSamplesMm, 0.95f);
					Report.BilateralNormalAsymmetryMeanDeg = static_cast<float>(NormAngSum / static_cast<double>(SymCount));
				}
				Report.BilateralSilhouetteOverlapIoU = (UnionFg > 0) ? (static_cast<float>(IntersectFg) / static_cast<float>(UnionFg)) : 1.0f;

				// Horizontal Z-slice cross-section contour solver (counts prominent peaks, flags central sternum ridge & flat box-shelf)
				struct FBandDef { const TCHAR* Name; float HeightPct; bool bCheckChestAnomalies; };
				const FBandDef BandDefs[5] = {
					{ TEXT("ChestBust_72Pct"),     0.72f, true  },
					{ TEXT("UnderbustRibs_64Pct"), 0.64f, false },
					{ TEXT("Waist_58Pct"),         0.58f, false },
					{ TEXT("HipsGlutes_50Pct"),    0.50f, false },
					{ TEXT("UpperThighs_42Pct"),   0.42f, false }
				};
				const double HalfOrtho = static_cast<double>(OrthoWidth) * 0.5;
				for (const FBandDef& BD : BandDefs)
				{
					FContourCrossSectionBand Band;
					Band.BandName = FName(BD.Name);
					Band.NormalizedHeightPct = BD.HeightPct * 100.0f;
					Band.WorldZCm = static_cast<float>(Bounds.Min.Z + Size.Z * BD.HeightPct);

					const double VNdc = (static_cast<double>(Band.WorldZCm) - Center.Z) / FMath::Max(HalfOrtho, 1.0e-4);
					const int32 TargetRow = FMath::Clamp(FMath::RoundToInt((0.5 - VNdc * 0.5) * static_cast<double>(SafeRes) - 0.5), 2, SafeRes - 3);

					TArray<float> ProfileMm;
					TArray<bool> ValidCol;
					ProfileMm.Init(0.0f, SafeRes);
					ValidCol.Init(false, SafeRes);
					int32 MinFgX = SafeRes, MaxFgX = -1;

					for (int32 x = 0; x < SafeRes; ++x)
					{
						double SumProt = 0.0;
						int32 Cnt = 0;
						for (int32 dy = -2; dy <= 2; ++dy)
						{
							const float D = FrontAov.DepthPixels[(TargetRow + dy) * SafeRes + x].R;
							if (IsValidFg(D))
							{
								SumProt += (static_cast<double>(CamDist) - static_cast<double>(D)) * 10.0;
								++Cnt;
							}
						}
						if (Cnt > 0)
						{
							ProfileMm[x] = static_cast<float>(SumProt / static_cast<double>(Cnt));
							ValidCol[x] = true;
							MinFgX = FMath::Min(MinFgX, x);
							MaxFgX = FMath::Max(MaxFgX, x);
							++Band.ValidSampleCount;
						}
					}

					if (Band.ValidSampleCount >= 16 && MaxFgX > MinFgX + 12)
					{
						TArray<float> Smooth = ProfileMm;
						for (int32 x = MinFgX + 2; x <= MaxFgX - 2; ++x)
						{
							if (!ValidCol[x]) continue;
							double S = 0.0; int32 C = 0;
							for (int32 dx = -2; dx <= 2; ++dx)
							{
								if (ValidCol[x + dx]) { S += ProfileMm[x + dx]; ++C; }
							}
							if (C > 0) Smooth[x] = static_cast<float>(S / static_cast<double>(C));
						}

						TArray<int32> PeakCols;
						// Isolate the central contiguous torso segment around CentroidX so separated A/T-pose arms don't count as extra chest peaks
						const int32 RawMidX = FMath::Clamp(FMath::RoundToInt(CentroidX), MinFgX, MaxFgX);
						int32 TorsoMinX = MinFgX;
						int32 TorsoMaxX = MaxFgX;
						if (ValidCol[RawMidX])
						{
							TorsoMinX = RawMidX;
							while (TorsoMinX > MinFgX && ValidCol[TorsoMinX - 1]) --TorsoMinX;
							TorsoMaxX = RawMidX;
							while (TorsoMaxX < MaxFgX && ValidCol[TorsoMaxX + 1]) ++TorsoMaxX;
						}
						const int32 SpanW = TorsoMaxX - TorsoMinX;
						const int32 CoreMinX = TorsoMinX + FMath::Max(2, FMath::RoundToInt(SpanW * 0.10f));
						const int32 CoreMaxX = TorsoMaxX - FMath::Max(2, FMath::RoundToInt(SpanW * 0.10f));

						for (int32 x = CoreMinX + 2; x <= CoreMaxX - 2; ++x)
						{
							if (!ValidCol[x] || !ValidCol[x - 1] || !ValidCol[x + 1] || !ValidCol[x - 2] || !ValidCol[x + 2]) continue;
							const float V = Smooth[x];
							if (V >= Smooth[x - 1] && V >= Smooth[x + 1] && (V > Smooth[x - 2] || V > Smooth[x + 2]))
							{
								float LeftMin = V, RightMin = V;
								for (int32 lx = x - 1; lx >= TorsoMinX && ValidCol[lx]; --lx)
								{
									LeftMin = FMath::Min(LeftMin, Smooth[lx]);
									if (Smooth[lx] > V + 1.0f) break;
								}
								for (int32 rx = x + 1; rx <= TorsoMaxX && ValidCol[rx]; ++rx)
								{
									RightMin = FMath::Min(RightMin, Smooth[rx]);
									if (Smooth[rx] > V + 1.0f) break;
								}
								const float ProminenceMm = FMath::Min(V - LeftMin, V - RightMin);
								if (ProminenceMm >= 2.5f)
								{
									if (PeakCols.Num() == 0 || (x - PeakCols.Last()) >= FMath::Max(4, SpanW / 14))
									{
										PeakCols.Add(x);
									}
									else if (V > Smooth[PeakCols.Last()])
									{
										PeakCols.Last() = x;
									}
								}
							}
						}
						Band.DetectedProminentPeakCount = PeakCols.Num();

						const int32 BandMidX = (TorsoMinX + TorsoMaxX) / 2;
						float LeftPeakVal = -1.0e9f, RightPeakVal = -1.0e9f;
						for (int32 x = CoreMinX; x < BandMidX; ++x) if (ValidCol[x]) LeftPeakVal = FMath::Max(LeftPeakVal, Smooth[x]);
						for (int32 x = BandMidX + 1; x <= CoreMaxX; ++x) if (ValidCol[x]) RightPeakVal = FMath::Max(RightPeakVal, Smooth[x]);
						if (ValidCol[BandMidX] && LeftPeakVal > -1.0e8f && RightPeakVal > -1.0e8f)
						{
							Band.CentralValleyDepthMm = FMath::Min(LeftPeakVal, RightPeakVal) - Smooth[BandMidX];
						}

						const int32 FlatMinX = FMath::Max(2, TorsoMinX + FMath::RoundToInt(SpanW * 0.20f));
						const int32 FlatMaxX = FMath::Min(SafeRes - 3, TorsoMaxX - FMath::RoundToInt(SpanW * 0.20f));
						int32 FlatCount = 0, FlatTotal = 0;
						float PeakBandVal = -1.0e9f, MinBandVal = 1.0e9f;
						for (int32 x = FlatMinX; x <= FlatMaxX; ++x)
						{
							if (!ValidCol[x] || !ValidCol[x - 2] || !ValidCol[x + 2]) continue;
							PeakBandVal = FMath::Max(PeakBandVal, Smooth[x]);
							MinBandVal = FMath::Min(MinBandVal, Smooth[x]);
							const float SecondDerivMm = FMath::Abs(Smooth[x - 2] - 2.0f * Smooth[x] + Smooth[x + 2]);
							if (SecondDerivMm < 0.18f) ++FlatCount;
							++FlatTotal;
						}
						Band.FlatShelfSpanRatio = (FlatTotal > 0) ? (static_cast<float>(FlatCount) / static_cast<float>(FlatTotal)) : 0.0f;

						if (BD.bCheckChestAnomalies)
						{
							if (Band.DetectedProminentPeakCount >= 3)
							{
								Band.bCentralRidgeAnomaly = true;
							}
							else if (Band.CentralValleyDepthMm < -2.0f && PeakCols.Num() >= 1)
							{
								const int32 CentralTol = FMath::Max(3, FMath::RoundToInt(SpanW * 0.12f));
								for (int32 PX : PeakCols)
								{
									if (FMath::Abs(PX - BandMidX) <= CentralTol)
									{
										Band.bCentralRidgeAnomaly = true;
										break;
									}
								}
							}
							if (Band.FlatShelfSpanRatio > 0.62f && FMath::Abs(Band.CentralValleyDepthMm) < 1.2f && (PeakBandVal - MinBandVal) < 3.5f && Band.DetectedProminentPeakCount == 0)
							{
								Band.bFlatBoxShelfAnomaly = true;
							}

							if (Band.bCentralRidgeAnomaly)
							{
								Report.DetectedSanityAnomalies.Add(FString::Printf(
									TEXT("Central sternum ridge anomaly at %s (Peaks=%d, Valley=%.1f mm)"),
									BD.Name, Band.DetectedProminentPeakCount, Band.CentralValleyDepthMm));
								for (int32 x = BandMidX - 10; x <= BandMidX + 10; ++x)
								{
									if (x >= 0 && x < SafeRes) AnomalyMask[TargetRow * SafeRes + x] = true;
								}
							}
							if (Band.bFlatBoxShelfAnomaly)
							{
								Report.DetectedSanityAnomalies.Add(FString::Printf(
									TEXT("Flat horizontal box-shelf anomaly at %s (FlatRatio=%.2f)"),
									BD.Name, Band.FlatShelfSpanRatio));
							}
						}
					}
					Report.CrossSectionBands.Add(Band);
				}

				if (Report.BilateralDepthAsymmetryP95Mm > 5.0f)
				{
					Report.DetectedSanityAnomalies.Add(FString::Printf(
						TEXT("Bilateral L<->R asymmetry (RMS=%.2f mm, P95=%.2f mm, NormalMirror=%.1f deg)"),
						Report.BilateralDepthAsymmetryRmsMm, Report.BilateralDepthAsymmetryP95Mm, Report.BilateralNormalAsymmetryMeanDeg));
				}
				if (Report.MaxVerticalWeightCliffStepMm > 12.0f)
				{
					Report.DetectedSanityAnomalies.Add(FString::Printf(
						TEXT("Vertical single-ring weight cliff (MaxStep=%.2f mm)"),
						Report.MaxVerticalWeightCliffStepMm));
				}
				Report.bPass1VisualSanityClean = (Report.DetectedSanityAnomalies.Num() == 0);
			}
			else
			{
				Report.DetectedSanityAnomalies.Add(TEXT("No foreground pixels rendered in Front orthographic AOV."));
			}
		}
		else
		{
			Report.DetectedSanityAnomalies.Add(TEXT("Front/Side orthographic AOV capture failed."));
		}

		// 2. True 3D Mirrored-Surface Symmetry + Face Laplacian Roughness
		// Build the reference spatial hash over ALL valid vertices (never decimate the reference cloud!),
		// and stride only the query loop so perfectly symmetric high-poly meshes never suffer stride error.
		TArray<FVector> AllReferencePoints;
		TArray<bool> AllReferenceIsFace;
		FBox FaceBounds(ForceInit);
		const double TotalHeightCm = FMath::Max(Size.Z, 20.0);
		const double FaceMinZ = Bounds.Min.Z + TotalHeightCm * 0.82;

		for (const FActualGpuMeshReadbackData* G : Geoms)
		{
			if (!G || G->WorldPositions.Num() == 0) continue;
			AllReferencePoints.Reserve(AllReferencePoints.Num() + G->WorldPositions.Num());
			AllReferenceIsFace.Reserve(AllReferenceIsFace.Num() + G->WorldPositions.Num());
			for (int32 v = 0; v < G->WorldPositions.Num(); ++v)
			{
				if (G->ValidSectionVertexMask.IsValidIndex(v) && !G->ValidSectionVertexMask[v]) continue;
				const FVector& P = G->WorldPositions[v];
				if (P.ContainsNaN()) continue;
				AllReferencePoints.Add(P);
				const bool bIsFace = bHasHeadBone
					? (FVector::DistSquared(P, HeadWorldLocation) <= FMath::Square(TotalHeightCm * 0.14))
					: (P.Z >= FaceMinZ);
				AllReferenceIsFace.Add(bIsFace);
				if (bIsFace) FaceBounds += P;
			}
		}

		if (AllReferencePoints.Num() >= 16)
		{
			double SumLat = 0.0;
			for (const FVector& P : AllReferencePoints)
			{
				SumLat += FVector::DotProduct(P - Center, LateralAxis);
			}
			const FVector SymOrigin = Center + LateralAxis * (SumLat / static_cast<double>(AllReferencePoints.Num()));

			ContourInternal::FPointHashGrid Grid;
			Grid.Build(AllReferencePoints, FMath::Clamp(MaxSpan / 48.0, 1.0, 5.0));

			const int32 QueryStep = FMath::Max(1, AllReferencePoints.Num() / 12000);
			TArray<float> AllDistsMm;
			TArray<float> FaceDistsMm;
			AllDistsMm.Reserve((AllReferencePoints.Num() + QueryStep - 1) / QueryStep);
			double SqSum = 0.0;

			for (int32 i = 0; i < AllReferencePoints.Num(); i += QueryStep)
			{
				const FVector& P = AllReferencePoints[i];
				const double Lat = FVector::DotProduct(P - SymOrigin, LateralAxis);
				const FVector Mirrored = P - 2.0 * Lat * LateralAxis;
				const float DistMm = static_cast<float>(Grid.QueryNearestDistCm(Mirrored) * 10.0);
				AllDistsMm.Add(DistMm);
				SqSum += static_cast<double>(DistMm) * static_cast<double>(DistMm);
				if (AllReferenceIsFace[i])
				{
					FaceDistsMm.Add(DistMm);
				}
			}

			AllDistsMm.Sort();
			Report.Surface3DMirrorAsymmetryRmsMm = static_cast<float>(FMath::Sqrt(SqSum / static_cast<double>(AllDistsMm.Num())));
			Report.Surface3DMirrorAsymmetryP95Mm = ContourInternal::QuantileSorted(AllDistsMm, 0.95f);

			if (FaceDistsMm.Num() > 0)
			{
				FaceDistsMm.Sort();
				Report.Face3DMirrorAsymmetryP95Mm = ContourInternal::QuantileSorted(FaceDistsMm, 0.95f);
			}
		}

		// Face Laplacian surface lumpiness (1-ring umbrella operator magnitude on head/face region)
		TArray<float> FaceLaplacianMm;
		for (const FActualGpuMeshReadbackData* G : Geoms)
		{
			if (!G || G->WorldPositions.Num() == 0 || G->Indices.Num() < 3) continue;
			TMap<int32, TArray<int32, TInlineAllocator<8>>> FaceNeighbors;
			auto IsFaceVert = [&](int32 VIdx) -> bool
			{
				if (!G->WorldPositions.IsValidIndex(VIdx)) return false;
				if (G->ValidSectionVertexMask.IsValidIndex(VIdx) && !G->ValidSectionVertexMask[VIdx]) return false;
				const FVector& P = G->WorldPositions[VIdx];
				return bHasHeadBone
					? (FVector::DistSquared(P, HeadWorldLocation) <= FMath::Square(TotalHeightCm * 0.14))
					: (P.Z >= FaceMinZ);
			};

			for (int32 t = 0; t + 2 < G->Indices.Num(); t += 3)
			{
				const int32 V[3] = {
					static_cast<int32>(G->Indices[t]),
					static_cast<int32>(G->Indices[t + 1]),
					static_cast<int32>(G->Indices[t + 2])
				};
				if (!G->WorldPositions.IsValidIndex(V[0]) || !G->WorldPositions.IsValidIndex(V[1]) || !G->WorldPositions.IsValidIndex(V[2])) continue;
				if ((G->ValidSectionVertexMask.IsValidIndex(V[0]) && !G->ValidSectionVertexMask[V[0]]) ||
					(G->ValidSectionVertexMask.IsValidIndex(V[1]) && !G->ValidSectionVertexMask[V[1]]) ||
					(G->ValidSectionVertexMask.IsValidIndex(V[2]) && !G->ValidSectionVertexMask[V[2]]))
				{
					continue;
				}
				if (G->WorldPositions[V[0]].ContainsNaN() || G->WorldPositions[V[1]].ContainsNaN() || G->WorldPositions[V[2]].ContainsNaN()) continue;
				if (!IsFaceVert(V[0]) && !IsFaceVert(V[1]) && !IsFaceVert(V[2])) continue;
				for (int32 e = 0; e < 3; ++e)
				{
					const int32 A = V[e];
					const int32 B = V[(e + 1) % 3];
					if (IsFaceVert(A)) FaceNeighbors.FindOrAdd(A).AddUnique(B);
					if (IsFaceVert(B)) FaceNeighbors.FindOrAdd(B).AddUnique(A);
				}
			}

			for (const auto& KV : FaceNeighbors)
			{
				if (KV.Value.Num() < 3) continue;
				FVector Avg = FVector::ZeroVector;
				for (int32 NB : KV.Value) Avg += G->WorldPositions[NB];
				Avg /= static_cast<double>(KV.Value.Num());
				const float LapMm = static_cast<float>(FVector::Distance(G->WorldPositions[KV.Key], Avg) * 10.0);
				FaceLaplacianMm.Add(LapMm);
			}
		}
		if (FaceLaplacianMm.Num() > 0)
		{
			FaceLaplacianMm.Sort();
			Report.FaceLaplacianRoughnessP90Mm = ContourInternal::QuantileSorted(FaceLaplacianMm, 0.90f);
		}

		// 3. Optional full-body diagnostic strip
		if (!OptionalDiagnosticStripPngPath.IsEmpty() && FrontAov.DepthPixels.Num() == SafeRes * SafeRes)
		{
			const FString Footer = FString::Printf(
				TEXT("H=%.1fcm Pass1=%s Anom=%d | 2D-IoU=%.3f AsymP95=%.1fmm Cliff=%.1fmm 3DSymP95=%.1fmm FaceLapP90=%.2fmm"),
				Report.TotalHeightCm,
				Report.bPass1VisualSanityClean ? TEXT("CLEAN") : TEXT("FAIL"),
				Report.DetectedSanityAnomalies.Num(),
				Report.BilateralSilhouetteOverlapIoU,
				Report.BilateralDepthAsymmetryP95Mm,
				Report.MaxVerticalWeightCliffStepMm,
				Report.Surface3DMirrorAsymmetryP95Mm,
				Report.FaceLaplacianRoughnessP90Mm);

			if (ComposeDiagnosticStripPng(
				OptionalDiagnosticStripPngPath,
				FrontAov,
				nullptr,
				nullptr,
				nullptr,
				AnomalyMask.Num() == SafeRes * SafeRes ? &AnomalyMask : nullptr,
				nullptr,
				false,
				Footer))
			{
				Report.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(OptionalDiagnosticStripPngPath);
			}
		}

		// 4. Optional tight 512px Face ROI Glossy Matcap Strip (Front, 3/4 Left, 3/4 Right, Profile)
		if (!OptionalFaceRoiMatcapPngPath.IsEmpty())
		{
			if (!FaceBounds.IsValid)
			{
				FaceBounds = FBox(
					Center + UpAxis * (TotalHeightCm * 0.30) - FVector(TotalHeightCm * 0.12),
					Center + UpAxis * (TotalHeightCm * 0.50) + FVector(TotalHeightCm * 0.12));
			}

			const FVector FaceCenter = FaceBounds.GetCenter();
			const FVector FaceSize = FaceBounds.GetSize();
			const float FaceMaxSpan = static_cast<float>(FMath::Max3(FaceSize.X, FaceSize.Y, FaceSize.Z));
			const float FaceOrthoW = FMath::Max(FaceMaxSpan * 1.25f, 18.0f);
			const float FaceCamDist = FMath::Max(FaceMaxSpan * 3.0f, 60.0f);

			const int32 SafeFaceRes = FMath::Clamp(FaceRoiResolution, 256, 1024);
			FCaptureSession FaceSession(EvalWorld, SafeFaceRes);

			const FVector FaceViewDirs[4] = {
				ForwardAxis,
				(ForwardAxis * 0.8192 + LateralAxis * 0.5736).GetSafeNormal(),
				(ForwardAxis * 0.8192 - LateralAxis * 0.5736).GetSafeNormal(),
				LateralAxis
			};
			const TArray<FString> FaceLabels = { TEXT("FRONT"), TEXT("3/4 LEFT"), TEXT("3/4 RIGHT"), TEXT("PROFILE") };
			TArray<FAovFrame> FaceFrames;
			FaceFrames.SetNum(4);

			for (int32 i = 0; i < 4; ++i)
			{
				const FVector FCamLoc = FaceCenter + FaceViewDirs[i] * FaceCamDist;
				const FRotator FCamRot = (-FaceViewDirs[i]).Rotation();
				if (FaceSession.HasHardwareRhi())
				{
					FaceSession.CaptureAovFrame(Comps, FCamLoc, FCamRot, /*bOrtho=*/true, FaceOrthoW, /*bBase=*/true, /*bHdr=*/true, FaceFrames[i]);
				}
				else
				{
					FCaptureSession::SoftwareRasterizeAovFrame(Geoms, FCamLoc, FCamRot, /*bOrtho=*/true, FaceOrthoW, SafeFaceRes, FaceFrames[i]);
				}
			}

			const FString FaceFooter = FString::Printf(
				TEXT("Face3DSymP95=%.2fmm | Surface3DSymP95=%.2fmm | FaceLapP90=%.2fmm | 2DIoU=%.3f"),
				Report.Face3DMirrorAsymmetryP95Mm,
				Report.Surface3DMirrorAsymmetryP95Mm,
				Report.FaceLaplacianRoughnessP90Mm,
				Report.BilateralSilhouetteOverlapIoU);

			if (ComposeFaceRoiMatcapStripPng(OptionalFaceRoiMatcapPngPath, FaceFrames, FaceLabels, FaceFooter))
			{
				Report.FaceRoiMatcapStripPngPath = FPaths::ConvertRelativePathToFull(OptionalFaceRoiMatcapPngPath);
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — Contour & Symmetry] RHI=%s Pass1=%s(Anomalies=%d) | H=%.1fcm Shldr=%.1f BustDepth=%.1f Waist=%.1f Hip=%.1f Neck=%.1f | 2D-IoU=%.3f DepthRMS=%.2fmm P95=%.2fmm Cliff=%.2fmm NormMean=%.1fdeg | 3D-MirrorRMS=%.2fmm 3D-MirrorP95=%.2fmm FaceMirrorP95=%.2fmm FaceLapP90=%.2fmm"),
			Report.bUsedHardwareRhi ? TEXT("GPU") : TEXT("CPU"),
			Report.bPass1VisualSanityClean ? TEXT("CLEAN") : TEXT("ANOMALY"),
			Report.DetectedSanityAnomalies.Num(),
			Report.TotalHeightCm,
			Report.ShoulderPeakWidthCm,
			Report.BustPeakDepthCm,
			Report.WaistMinWidthCm,
			Report.HipPeakWidthCm,
			Report.NeckMinWidthCm,
			Report.BilateralSilhouetteOverlapIoU,
			Report.BilateralDepthAsymmetryRmsMm,
			Report.BilateralDepthAsymmetryP95Mm,
			Report.MaxVerticalWeightCliffStepMm,
			Report.BilateralNormalAsymmetryMeanDeg,
			Report.Surface3DMirrorAsymmetryRmsMm,
			Report.Surface3DMirrorAsymmetryP95Mm,
			Report.Face3DMirrorAsymmetryP95Mm,
			Report.FaceLaplacianRoughnessP90Mm);

		return Report;
	}
}
