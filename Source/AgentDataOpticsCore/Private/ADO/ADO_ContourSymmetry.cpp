// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_ContourSymmetry.h"
#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "AnimationRuntime.h"
#include "Components/DynamicMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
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

		struct FPointHashGrid
		{
			struct FCoarseBucket
			{
				FBox Bounds = FBox(ForceInit);
				TArray<int32> Indices;
			};

			TArray<FVector> Points;
			TMap<FInt64Vector, TArray<int32>> Cells;
			TMap<FInt64Vector, int32> CoarseCellToBucket;
			TArray<FCoarseBucket> CoarseBuckets;
			FVector Origin = FVector::ZeroVector;
			double CellSizeCm = 2.0;
			double CoarseCellSizeCm = 8.0;

			void Build(const TArray<FVector>& InPoints, double InCellSizeCm)
			{
				Points.Reset(InPoints.Num());
				FBox CloudBounds(ForceInit);
				for (const FVector& P : InPoints)
				{
					if (!P.ContainsNaN())
					{
						Points.Add(P);
						CloudBounds += P;
					}
				}
				Origin = CloudBounds.IsValid ? CloudBounds.GetCenter() : FVector::ZeroVector;
				CellSizeCm = FMath::Max(InCellSizeCm, 0.5);
				const double CloudSpan = CloudBounds.IsValid ? CloudBounds.GetSize().GetMax() : (CellSizeCm * 16.0);
				CoarseCellSizeCm = FMath::Max(CellSizeCm * 4.0, CloudSpan / 12.0);
				Cells.Reset();
				CoarseCellToBucket.Reset();
				CoarseBuckets.Reset();
				for (int32 i = 0; i < Points.Num(); ++i)
				{
					const FVector& P = Points[i];
					Cells.FindOrAdd(ToCell(P)).Add(i);
					const FInt64Vector CKey = ToCoarseCell(P);
					int32* FoundB = CoarseCellToBucket.Find(CKey);
					int32 BucketIdx = INDEX_NONE;
					if (!FoundB)
					{
						BucketIdx = CoarseBuckets.AddDefaulted();
						CoarseCellToBucket.Add(CKey, BucketIdx);
					}
					else
					{
						BucketIdx = *FoundB;
					}
					CoarseBuckets[BucketIdx].Bounds += P;
					CoarseBuckets[BucketIdx].Indices.Add(i);
				}
			}

			FInt64Vector ToCell(const FVector& P) const
			{
				return FInt64Vector(
					FMath::FloorToInt64((P.X - Origin.X) / CellSizeCm),
					FMath::FloorToInt64((P.Y - Origin.Y) / CellSizeCm),
					FMath::FloorToInt64((P.Z - Origin.Z) / CellSizeCm));
			}

			FInt64Vector ToCoarseCell(const FVector& P) const
			{
				return FInt64Vector(
					FMath::FloorToInt64((P.X - Origin.X) / CoarseCellSizeCm),
					FMath::FloorToInt64((P.Y - Origin.Y) / CoarseCellSizeCm),
					FMath::FloorToInt64((P.Z - Origin.Z) / CoarseCellSizeCm));
			}

			double QueryNearestDistCm(const FVector& Q, int32 MaxRadius = 4) const
			{
				if (Points.Num() == 0 || Q.ContainsNaN()) return 0.0;
				const FInt64Vector Base = ToCell(Q);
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
								if (const TArray<int32>* Bucket = Cells.Find(FInt64Vector(Base.X + dx, Base.Y + dy, Base.Z + dz)))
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
					if (BestD2 <= Bound * Bound) return FMath::Sqrt(BestD2);
				}

				// Stage 2: Bounded progressive shells on coarse secondary grid with AABB culling
				const FInt64Vector CoarseBase = ToCoarseCell(Q);
				constexpr int32 MaxCoarseRadius = 3;
				for (int32 cr = 0; cr <= MaxCoarseRadius; ++cr)
				{
					for (int32 dz = -cr; dz <= cr; ++dz)
					{
						for (int32 dy = -cr; dy <= cr; ++dy)
						{
							for (int32 dx = -cr; dx <= cr; ++dx)
							{
								if (cr > 0 && FMath::Abs(dx) != cr && FMath::Abs(dy) != cr && FMath::Abs(dz) != cr) continue;
								if (const int32* BucketIdx = CoarseCellToBucket.Find(FInt64Vector(CoarseBase.X + dx, CoarseBase.Y + dy, CoarseBase.Z + dz)))
								{
									const FCoarseBucket& CB = CoarseBuckets[*BucketIdx];
									if (CB.Bounds.ComputeSquaredDistanceToPoint(Q) >= BestD2) continue;
									for (int32 Idx : CB.Indices)
									{
										BestD2 = FMath::Min(BestD2, FVector::DistSquared(Q, Points[Idx]));
									}
								}
							}
						}
					}
					const double CoarseBound = FMath::Max(0.0, static_cast<double>(cr) * CoarseCellSizeCm);
					if (BestD2 <= CoarseBound * CoarseBound) return FMath::Sqrt(BestD2);
				}

				// Stage 3: Extreme-outlier exact AABB-ordered coarse-bucket scan (never scans full O(N) cloud blindly)
				const double MaxCoarseBound = static_cast<double>(MaxCoarseRadius) * CoarseCellSizeCm;
				if (BestD2 > MaxCoarseBound * MaxCoarseBound && CoarseBuckets.Num() > 0)
				{
					TArray<TPair<double, int32>> OrderedBuckets;
					OrderedBuckets.Reserve(CoarseBuckets.Num());
					for (int32 bi = 0; bi < CoarseBuckets.Num(); ++bi)
					{
						const double BoxD2 = CoarseBuckets[bi].Bounds.ComputeSquaredDistanceToPoint(Q);
						if (BoxD2 < BestD2)
						{
							OrderedBuckets.Add(TPair<double, int32>(BoxD2, bi));
						}
					}
					OrderedBuckets.Sort([](const TPair<double, int32>& A, const TPair<double, int32>& B) { return A.Key < B.Key; });
					for (const TPair<double, int32>& Entry : OrderedBuckets)
					{
						if (Entry.Key >= BestD2) break;
						for (int32 Idx : CoarseBuckets[Entry.Value].Indices)
						{
							BestD2 = FMath::Min(BestD2, FVector::DistSquared(Q, Points[Idx]));
						}
					}
				}
				return (BestD2 < 1.0e17) ? FMath::Sqrt(BestD2) : 0.0;
			}
		};

		float QuantileSorted(const TArray<float>& Sorted, float Q)
		{
			if (Sorted.Num() == 0) return 0.0f;
			const int32 Idx = FMath::Clamp(FMath::FloorToInt32(Q * static_cast<float>(Sorted.Num() - 1)), 0, Sorted.Num() - 1);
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
			TArray<UPrimitiveComponent*> AllPrims;
			CollectActorHierarchyPrimitiveComponents(Actor, AllPrims, /*bIncludeAttachedChildActors=*/true);
			for (UPrimitiveComponent* Prim : AllPrims)
			{
				if (!Prim || !Prim->IsRegistered() || !static_cast<const USceneComponent*>(Prim)->IsVisible()) continue;
				if (Prim->bHiddenInSceneCapture || !Prim->bRenderInMainPass) continue;
				if (Prim->ComponentHasTag(TEXT("ADO_Ignore")) || Prim->ComponentHasTag(TEXT("PP_Internal_IKRetargetSource"))) continue;
				if (ContourInternal::IsIsmPoolManagedComponent(Prim)) continue;
				bool bSupported = false;
				if (const USkinnedMeshComponent* Sk = Cast<USkinnedMeshComponent>(Prim)) bSupported = (Sk->GetSkinnedAsset() != nullptr);
				else if (const UInstancedStaticMeshComponent* ISM = Cast<UInstancedStaticMeshComponent>(Prim)) bSupported = (ISM->GetStaticMesh() != nullptr && ISM->GetInstanceCount() > 0);
				else if (const UStaticMeshComponent* SM = Cast<UStaticMeshComponent>(Prim)) bSupported = (SM->GetStaticMesh() != nullptr);
				else if (const UDynamicMeshComponent* DM = Cast<UDynamicMeshComponent>(Prim)) bSupported = (DM->GetMesh() != nullptr && DM->GetMesh()->TriangleCount() > 0);
#if ADO_WITH_GEOMETRY_COLLECTION
				else if (const UGeometryCollectionComponent* GC = Cast<UGeometryCollectionComponent>(Prim)) bSupported = (GC->GetRestCollection() != nullptr);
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
			if (AActor* Host = EvalWorld ? EvalWorld->SpawnActor<AActor>() : nullptr)
			{
				UGeometryCollectionComponent* Comp = NewObject<UGeometryCollectionComponent>(Host);
				Comp->SetRestCollection(GCAsset);
				Host->SetRootComponent(Comp);
				Comp->RegisterComponent();
				Comps.Add(Comp);
			}
		}
#endif

		if (Comps.Num() == 0)
		{
			Report.DetectedSanityAnomalies.Add(TEXT("No evaluable mesh components found."));
			Report.SummaryLog = TEXT("[AgentDataOptics — Contour & Symmetry] No evaluable mesh components found.");
			return Report;
		}

		SortComponentsBodyFaceFirst(Comps);
		// Pre-dispatch underlying Body & Face when auditing a single modular Garment so GPU UMeshDeformers read fresh Body VRAM.
		TArray<UPrimitiveComponent*> PreDispatchComps;
		if (Comps.Num() == 1 && IsValid(Comps[0]))
		{
			USkinnedMeshComponent* PreBody = FindCompanionBodySkinnedComponent(Comps[0]);
			USkinnedMeshComponent* PreFace = PreBody ? FindCompanionFaceSkinnedComponent(PreBody) : nullptr;
			if (IsValid(PreBody) && PreBody != Comps[0]) PreDispatchComps.AddUnique(PreBody);
			if (IsValid(PreFace) && PreFace != Comps[0]) PreDispatchComps.AddUnique(PreFace);
		}
		TArray<UPrimitiveComponent*> PrepComps = PreDispatchComps;
		for (UPrimitiveComponent* C : Comps) PrepComps.AddUnique(C);
		SortComponentsBodyFaceFirst(PrepComps);

		FCaptureSession Session(EvalWorld, SafeRes);
		Report.bUsedHardwareRhi = Session.HasHardwareRhi();
		Session.PrepareFrameForComponents(PrepComps);
		for (UPrimitiveComponent* PreC : PreDispatchComps)
		{
			if (IsValid(PreC))
			{
				(void)Session.GetOrReadGeometry(PreC);
			}
		}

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
			else if (C->Bounds.SphereRadius > UE_SMALL_NUMBER && !C->Bounds.ContainsNaN())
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
		auto ComputeHorizHandedness = [](const FTransform& Xf) -> double
		{
			const double DetSign = (Xf.GetDeterminant() < 0.0) ? -1.0 : 1.0;
			const double UpSign = (Xf.TransformVector(FVector::UpVector).Z < 0.0) ? -1.0 : 1.0;
			return DetSign * UpSign;
		};
		auto ResolveHorizontalBasisFromTransform = [&UpAxis, &ComputeHorizHandedness](const FTransform& Xf, FVector& OutLat, FVector& OutFwd)
		{
			const double Handedness = ComputeHorizHandedness(Xf);
			FVector Lat = Xf.TransformVector(FVector::ForwardVector);
			Lat.Z = 0.0;
			if (!Lat.Normalize())
			{
				FVector Fwd = Xf.TransformVector(FVector::RightVector);
				Fwd.Z = 0.0;
				if (Fwd.Normalize())
				{
					Lat = (FVector::CrossProduct(Fwd, UpAxis) * Handedness).GetSafeNormal();
				}
				else
				{
					Lat = FVector::ForwardVector;
				}
			}
			OutLat = Lat;
			OutFwd = (FVector::CrossProduct(UpAxis, OutLat) * Handedness).GetSafeNormal();
			if (OutFwd.IsNearlyZero()) OutFwd = FVector::RightVector;
		};

		FVector LateralAxis = FVector::ForwardVector;
		FVector ForwardAxis = FVector::RightVector;
		ResolveHorizontalBasisFromTransform(Comps[0]->GetComponentTransform(), LateralAxis, ForwardAxis);
		FIntrinsicCharacterFrame CharFrame;
		CharFrame.Origin = Bounds.GetCenter();
		CharFrame.UpAxis = UpAxis;
		CharFrame.LeftAxis = LateralAxis;
		CharFrame.FwdAxis = ForwardAxis;
		bool bHasIntrinsicCharFrame = false;
		const USkinnedMeshComponent* PrimaryBustSkinned = nullptr;
		const FActualGpuMeshReadbackData* PrimaryBustGeom = nullptr;
		const FActualGpuMeshReadbackData* CompanionFaceGeomForBust = nullptr;
		for (int32 ci = 0; ci < Comps.Num(); ++ci)
		{
			const USkinnedMeshComponent* SkelC = Cast<USkinnedMeshComponent>(Comps[ci]);
			if (!IsValid(SkelC) || !SkelC->GetSkinnedAsset()) continue;
			const FString CompLow = SkelC->GetName().ToLower();
			const bool bLooksFace = CompLow.Contains(TEXT("face")) || CompLow.Contains(TEXT("head"));
			if (bLooksFace && !CompanionFaceGeomForBust && Geoms.IsValidIndex(ci) && Geoms[ci])
			{
				CompanionFaceGeomForBust = Geoms[ci];
			}
			if (!bLooksFace && !PrimaryBustSkinned && Geoms.IsValidIndex(ci) && Geoms[ci])
			{
				PrimaryBustSkinned = SkelC;
				PrimaryBustGeom = Geoms[ci];
			}
			const FIntrinsicCharacterFrame CandFrame = DeriveIntrinsicCharacterFrame(SkelC, /*bAllowRefPoseFallback=*/true);
			if (CandFrame.bDerivedFromSkeleton && (!bHasIntrinsicCharFrame || (CandFrame.bPolarityVerified && !CharFrame.bPolarityVerified)))
			{
				CharFrame = CandFrame;
				bHasIntrinsicCharFrame = true;
			}
		}
		if (!PrimaryBustSkinned)
		{
			for (int32 ci = 0; ci < Comps.Num(); ++ci)
			{
				if (const USkinnedMeshComponent* SkelC = Cast<USkinnedMeshComponent>(Comps[ci]); IsValid(SkelC) && Geoms.IsValidIndex(ci) && Geoms[ci])
				{
					PrimaryBustSkinned = SkelC;
					PrimaryBustGeom = Geoms[ci];
					break;
				}
			}
		}
		if (!CompanionFaceGeomForBust && PrimaryBustSkinned)
		{
			if (USkinnedMeshComponent* AutoFace = FindCompanionFaceSkinnedComponent(PrimaryBustSkinned); IsValid(AutoFace))
			{
				CompanionFaceGeomForBust = Session.GetOrReadGeometry(AutoFace);
			}
		}
		if (bHasIntrinsicCharFrame)
		{
			UpAxis = CharFrame.UpAxis;
			LateralAxis = CharFrame.LeftAxis;
			ForwardAxis = CharFrame.FwdAxis;
		}
		FVector HeadWorldLocation = FVector::ZeroVector;
		FVector HeadLateralAxis = LateralAxis;
		FVector RefClavicleLateralAxis = FVector::ZeroVector;
		bool bHasRefClavicleLateralAxis = false;
		FVector ClavicleMidWorld = FVector::ZeroVector;
		FVector PelvisWorldLocation = FVector::ZeroVector;
		bool bHasHeadBone = false;
		bool bHasHeadLateralAxis = false;
		bool bHasExactEyeHeadAxis = false;
		bool bHasClavicleMid = false;
		bool bHasPelvisBone = false;
		bool bResolvedClavicles = bHasIntrinsicCharFrame;
		bool bResolvedFallbackSkel = bHasIntrinsicCharFrame;

		double HeadHandedness = ComputeHorizHandedness(Comps[0]->GetComponentTransform());
		for (UPrimitiveComponent* C : Comps)
		{
			if (const USkinnedMeshComponent* SkelC = Cast<USkinnedMeshComponent>(C))
			{
				const FTransform SkelXf = SkelC->GetComponentTransform();
				const double SkelHandedness = ComputeHorizHandedness(SkelXf);
				FHumanoidSkeletonLandmarks Landmarks;
				ResolveHumanoidSkeletonLandmarks(SkelC, Landmarks, /*bAllowRefPoseFallback=*/true);

				if (!bHasClavicleMid && (Landmarks.bHasClavicles || Landmarks.bHasUpperArms))
				{
					const FVector LeftPt = Landmarks.bHasClavicles ? Landmarks.ClavicleLLoc : Landmarks.UpperArmLLoc;
					const FVector RightPt = Landmarks.bHasClavicles ? Landmarks.ClavicleRLoc : Landmarks.UpperArmRLoc;
					const int32 LIdx = Landmarks.bHasClavicles ? Landmarks.ClavicleLBoneIndex : Landmarks.UpperArmLBoneIndex;
					const int32 RIdx = Landmarks.bHasClavicles ? Landmarks.ClavicleRBoneIndex : Landmarks.UpperArmRBoneIndex;
					ClavicleMidWorld = 0.5 * (LeftPt + RightPt);
					bHasClavicleMid = true;
					if (!bResolvedClavicles)
					{
						FVector Lat = LeftPt - RightPt;
						Lat -= UpAxis * FVector::DotProduct(Lat, UpAxis);
						if (Lat.Normalize())
						{
							LateralAxis = Lat;
							ForwardAxis = (FVector::CrossProduct(UpAxis, LateralAxis) * SkelHandedness).GetSafeNormal();
							bResolvedClavicles = true;
						}
					}
					if (const USkinnedAsset* ClavAsset = SkelC->GetSkinnedAsset())
					{
						const FReferenceSkeleton& ClavRef = ClavAsset->GetRefSkeleton();
						if (LIdx >= 0 && RIdx >= 0 && LIdx < ClavRef.GetRawBoneNum() && RIdx < ClavRef.GetRawBoneNum())
						{
							const FVector RefCL = FAnimationRuntime::GetComponentSpaceTransformRefPose(ClavRef, LIdx).GetLocation();
							const FVector RefCR = FAnimationRuntime::GetComponentSpaceTransformRefPose(ClavRef, RIdx).GetLocation();
							const FVector RefLatW = SkelXf.TransformVector(RefCL - RefCR).GetSafeNormal();
							if (!RefLatW.ContainsNaN() && !RefLatW.IsNearlyZero())
							{
								RefClavicleLateralAxis = RefLatW;
								bHasRefClavicleLateralAxis = true;
							}
						}
					}
				}
				else if (!bResolvedClavicles && !bResolvedFallbackSkel)
				{
					ResolveHorizontalBasisFromTransform(SkelXf, LateralAxis, ForwardAxis);
					bResolvedFallbackSkel = true;
				}
				if (!bHasPelvisBone && Landmarks.bHasPelvis)
				{
					PelvisWorldLocation = Landmarks.PelvisLoc;
					bHasPelvisBone = true;
				}
				// Always inspect subsequent components (e.g. a dedicated MetaHuman Face component after Body)
				// until exact symmetric eye landmarks are found for HeadLateralAxis (even if no literal "head" bone exists).
				if (!bHasExactEyeHeadAxis)
				{
					const bool bIsDedicatedFaceComp = C->GetName().Contains(TEXT("Face"), ESearchCase::IgnoreCase) ||
						C->GetName().Contains(TEXT("Head"), ESearchCase::IgnoreCase);

					if (Landmarks.bHasEyes)
					{
						const FVector EyeLat = (Landmarks.EyeLLoc - Landmarks.EyeRLoc).GetSafeNormal();
						if (!EyeLat.IsNearlyZero())
						{
							// Anchor face symmetry plane at the exact midpoint of the two eye landmarks
							HeadWorldLocation = 0.5 * (Landmarks.EyeLLoc + Landmarks.EyeRLoc);
							HeadLateralAxis = EyeLat;
							HeadHandedness = SkelHandedness;
							bHasHeadBone = true;
							bHasHeadLateralAxis = true;
							bHasExactEyeHeadAxis = true;
						}
					}
					if (!bHasExactEyeHeadAxis && Landmarks.bHasHead && (!bHasHeadBone || bIsDedicatedFaceComp))
					{
						const FTransform& HeadCurWorld = Landmarks.HeadWorldTransform;
						const int32 HeadIdx = Landmarks.HeadBoneIndex;
						HeadWorldLocation = HeadCurWorld.GetLocation();
						HeadHandedness = SkelHandedness;
						bHasHeadBone = true;
						if (const USkinnedAsset* SkelAsset = SkelC->GetSkinnedAsset())
						{
							const FReferenceSkeleton& RefSkel = SkelAsset->GetRefSkeleton();
							if (HeadIdx >= 0 && HeadIdx < RefSkel.GetRawBoneNum())
							{
								const FTransform HeadRefWorld = FAnimationRuntime::GetComponentSpaceTransformRefPose(RefSkel, HeadIdx) * SkelXf;
								const FQuat HeadDeltaWorld = HeadCurWorld.GetRotation() * HeadRefWorld.GetRotation().Inverse();
								FVector RestLat = SkelXf.TransformVector(FVector::ForwardVector).GetSafeNormal();
								const int32 RefClavL = Landmarks.bHasClavicles ? Landmarks.ClavicleLBoneIndex : Landmarks.UpperArmLBoneIndex;
								const int32 RefClavR = Landmarks.bHasClavicles ? Landmarks.ClavicleRBoneIndex : Landmarks.UpperArmRBoneIndex;
								if (RefClavL >= 0 && RefClavR >= 0 && RefClavL < RefSkel.GetRawBoneNum() && RefClavR < RefSkel.GetRawBoneNum())
								{
									const FVector RefCL = FAnimationRuntime::GetComponentSpaceTransformRefPose(RefSkel, RefClavL).GetLocation();
									const FVector RefCR = FAnimationRuntime::GetComponentSpaceTransformRefPose(RefSkel, RefClavR).GetLocation();
									const FVector WorldRefLat = SkelXf.TransformVector(RefCL - RefCR).GetSafeNormal();
									if (!WorldRefLat.ContainsNaN() && !WorldRefLat.IsNearlyZero())
									{
										RestLat = WorldRefLat;
									}
								}
								else if (bHasRefClavicleLateralAxis)
								{
									RestLat = RefClavicleLateralAxis;
								}
								const FVector RotLat = HeadDeltaWorld.RotateVector(RestLat).GetSafeNormal();
								if (!RotLat.ContainsNaN() && !RotLat.IsNearlyZero())
								{
									HeadLateralAxis = RotLat;
									bHasHeadLateralAxis = true;
								}
							}
						}
					}
				}
				if (bHasClavicleMid && bHasExactEyeHeadAxis && bHasPelvisBone)
				{
					break;
				}
			}
		}
		if (!bHasHeadLateralAxis)
		{
			HeadLateralAxis = LateralAxis;
		}
		if (!bHasIntrinsicCharFrame)
		{
			CharFrame.Origin = Bounds.GetCenter();
			CharFrame.UpAxis = UpAxis;
			CharFrame.LeftAxis = LateralAxis;
			CharFrame.FwdAxis = ForwardAxis;
		}

		FAnatomicalBustRegion BustRegion;
		if (PrimaryBustSkinned && PrimaryBustGeom && PrimaryBustGeom->WorldPositions.Num() > 0)
		{
			ResolveAnatomicalBustRegion(PrimaryBustSkinned, *PrimaryBustGeom, CompanionFaceGeomForBust, CharFrame, BustRegion);
		}

		const FVector Center = Bounds.GetCenter();
		const FVector Size = Bounds.GetSize();
		const float MaxSpan = static_cast<float>(FMath::Max3(Size.X, Size.Y, Size.Z));
		const float OrthoWidth = FMath::Max(MaxSpan * 1.15f, 20.0f);
		const float CamDist = FMath::Max(MaxSpan * 2.5f, 120.0f);

		const FVector FrontCamLoc = Center + ForwardAxis * CamDist;
		const FRotator FrontCamRot = FRotationMatrix::MakeFromXZ(-ForwardAxis, UpAxis).Rotator();
		const FVector SideCamLoc = Center + LateralAxis * CamDist;
		const FRotator SideCamRot = FRotationMatrix::MakeFromXZ(-LateralAxis, UpAxis).Rotator();

		const float MaxValidDepth = CamDist + MaxSpan * 2.0f;
		auto IsValidFg = [MaxValidDepth](float D) -> bool { return FMath::IsFinite(D) && D > 0.5f && D < MaxValidDepth; };
		bool bHasAnyGeomTris = false;
		TArray<const FActualGpuMeshReadbackData*> PureTranslucentGeoms;
		TArray<const FActualGpuMeshReadbackData*> MixedTranslucentGeoms;
		for (int32 gi = 0; gi < Geoms.Num(); ++gi)
		{
			const FActualGpuMeshReadbackData* G = Geoms[gi];
			if (G && G->Indices.Num() >= 3)
			{
				bHasAnyGeomTris = true;
				if (Comps.IsValidIndex(gi) && IsValid(Comps[gi]) && DoesComponentUseAnyTranslucentMaterial(Comps[gi]))
				{
					if (IsComponentPurelyTranslucentMaterial(Comps[gi]))
					{
						PureTranslucentGeoms.Add(G);
					}
					else
					{
						MixedTranslucentGeoms.Add(G);
					}
				}
			}
		}
		auto MergeContourTranslucent = [&](FAovFrame& InOutFrame, const FVector& InCamLoc, const FRotator& InCamRot, float InOrthoW, int32 InRes, float InMaxD, bool bBgOnlyForMixed)
		{
			if (PureTranslucentGeoms.Num() > 0)
			{
				MergeSoftwareTranslucentIntoAovFrame(InOutFrame, PureTranslucentGeoms, InCamLoc, InCamRot, /*bOrthographic=*/true, InOrthoW, InRes, InMaxD, /*bPreserveExistingHdr=*/true, nullptr, 0.0f);
			}
			if (MixedTranslucentGeoms.Num() > 0)
			{
				MergeSoftwareTranslucentIntoAovFrame(InOutFrame, MixedTranslucentGeoms, InCamLoc, InCamRot, /*bOrthographic=*/true, InOrthoW, InRes, InMaxD, /*bPreserveExistingHdr=*/true, nullptr, bBgOnlyForMixed ? -1.0f : 0.25f);
			}
		};
		auto HasAnyValidFg = [](const FAovFrame& Frame, float MaxD) -> bool
		{
			for (const FLinearColor& D : Frame.DepthPixels)
			{
				if (FMath::IsFinite(D.R) && D.R > 0.5f && D.R < MaxD) return true;
			}
			return false;
		};

		FAovFrame FrontAov, SideAov;
		if (Session.HasHardwareRhi())
		{
			Session.CaptureAovFrame(Comps, FrontCamLoc, FrontCamRot, /*bOrtho=*/true, OrthoWidth, /*bBase=*/true, /*bHdr=*/!OptionalDiagnosticStripPngPath.IsEmpty(), FrontAov);
			Session.CaptureAovFrame(Comps, SideCamLoc, SideCamRot, /*bOrtho=*/true, OrthoWidth, /*bBase=*/false, /*bHdr=*/false, SideAov);
			MergeContourTranslucent(FrontAov, FrontCamLoc, FrontCamRot, OrthoWidth, SafeRes, MaxValidDepth, /*bBgOnlyForMixed=*/false);
			MergeContourTranslucent(SideAov, SideCamLoc, SideCamRot, OrthoWidth, SafeRes, MaxValidDepth, /*bBgOnlyForMixed=*/false);
			// Purely translucent/sheer targets are omitted from UE 5.9 opaque SCS_SceneDepth; fall back to software rasterization of Geoms.
			if (bHasAnyGeomTris && !HasAnyValidFg(FrontAov, MaxValidDepth))
			{
				FCaptureSession::SoftwareRasterizeAovFrame(Geoms, FrontCamLoc, FrontCamRot, /*bOrtho=*/true, OrthoWidth, SafeRes, FrontAov);
			}
			if (bHasAnyGeomTris && !HasAnyValidFg(SideAov, MaxValidDepth))
			{
				FCaptureSession::SoftwareRasterizeAovFrame(Geoms, SideCamLoc, SideCamRot, /*bOrtho=*/true, OrthoWidth, SafeRes, SideAov);
			}
		}
		else
		{
			FCaptureSession::SoftwareRasterizeAovFrame(Geoms, FrontCamLoc, FrontCamRot, /*bOrtho=*/true, OrthoWidth, SafeRes, FrontAov);
			FCaptureSession::SoftwareRasterizeAovFrame(Geoms, SideCamLoc, SideCamRot, /*bOrtho=*/true, OrthoWidth, SafeRes, SideAov);
		}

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
					const int32 Row = FMath::Clamp(FMath::RoundToInt32(static_cast<float>(MaxFgRow) - Frac * FgSpanRows), 0, SafeRes - 1);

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

				const double HalfOrthoUp = FMath::Max(static_cast<double>(OrthoWidth) * 0.5, 1.0e-4);
				const double OriginRelCenterUp = FVector::DotProduct(CharFrame.Origin - Center, UpAxis);
				auto ProjectFrameUpToRow = [&](double FrameElevUp) -> int32
				{
					const double VNdc = (OriginRelCenterUp + FrameElevUp) / HalfOrthoUp;
					return FMath::Clamp(FMath::RoundToInt32((0.5 - VNdc * 0.5) * static_cast<double>(SafeRes) - 0.5), 0, SafeRes - 1);
				};

				// Anchor anatomical silhouette profile readouts to skeleton landmarks (immune to headless modular MetaHuman truncation!)
				if (BustRegion.bValid && BustRegion.bDerivedFromSkeleton)
				{
					auto MeasureRowSpanRange = [&](const FAovFrame& SrcAov, double UpLo, double UpHi, bool bTakeMax) -> float
					{
						const int32 RowTop = FMath::Clamp(ProjectFrameUpToRow(UpHi), MinFgRow, MaxFgRow);
						const int32 RowBot = FMath::Clamp(ProjectFrameUpToRow(UpLo), MinFgRow, MaxFgRow);
						const int32 R0 = FMath::Min(RowTop, RowBot);
						const int32 R1 = FMath::Max(RowTop, RowBot);
						float BestVal = bTakeMax ? 0.0f : 1.0e6f;
						bool bFound = false;
						for (int32 r = R0; r <= R1; ++r)
						{
							int32 Lx = SafeRes, Rx = -1;
							const int32 RowOff = r * SafeRes;
							for (int32 x = 0; x < SafeRes; ++x)
							{
								if (IsValidFg(SrcAov.DepthPixels[RowOff + x].R))
								{
									Lx = FMath::Min(Lx, x);
									Rx = FMath::Max(Rx, x);
								}
							}
							if (Rx >= Lx)
							{
								const float SpanCm = static_cast<float>(Rx - Lx + 1) * CmPerPx;
								if (SpanCm > 0.1f)
								{
									BestVal = bTakeMax ? FMath::Max(BestVal, SpanCm) : FMath::Min(BestVal, SpanCm);
									bFound = true;
								}
							}
						}
						return bFound ? BestVal : 0.0f;
					};
					const double TSpan = BustRegion.TorsoSpanCm;
					const float AnatShldr = MeasureRowSpanRange(FrontAov, BustRegion.ClavicleUp - TSpan * 0.10, BustRegion.ClavicleUp + TSpan * 0.06, true);
					const float AnatBust = MeasureRowSpanRange(SideAov, BustRegion.BustBandMinUp, BustRegion.BustBandMaxUp, true);
					const float AnatWaist = MeasureRowSpanRange(FrontAov, BustRegion.PelvisUp + TSpan * 0.14, BustRegion.PelvisUp + TSpan * 0.36, false);
					const float AnatHip = MeasureRowSpanRange(FrontAov, BustRegion.PelvisUp - TSpan * 0.14, BustRegion.PelvisUp + TSpan * 0.06, true);
					const float AnatNeck = MeasureRowSpanRange(FrontAov, BustRegion.ClavicleUp + TSpan * 0.04, BustRegion.ClavicleUp + TSpan * 0.20, false);
					if (AnatShldr > 0.1f) Report.ShoulderPeakWidthCm = AnatShldr;
					if (AnatBust > 0.1f) Report.BustPeakDepthCm = AnatBust;
					if (AnatWaist > 0.1f) Report.WaistMinWidthCm = AnatWaist;
					if (AnatHip > 0.1f) Report.HipPeakWidthCm = AnatHip;
					if (AnatNeck > 0.1f) Report.NeckMinWidthCm = AnatNeck;
				}

				// Bilateral Front depth & normal symmetry + vertical single-ring weight-cliff detection
				TArray<float> AsymSamplesMm;
				AnomalyMask.Init(false, SafeRes * SafeRes);
				double DepthSqSum = 0.0;
				double NormAngSum = 0.0;
				int32 SymCount = 0;
				int32 UnionFg = 0;
				int32 IntersectFg = 0;
				double CentroidX = (static_cast<double>(SafeRes) - 1.0) * 0.5;

				// Center CentroidX on the projected skeletal midline (clavicle/pelvis) when available so
				// asymmetric limbs/drape do not shift the 2D bilateral mirror plane; fallback to foreground X centroid.
				double SumX = 0.0;
				int32 CntX = 0;
				int32 GlobalMinFgX = SafeRes, GlobalMaxFgX = -1;
				const FVector FrontCamRight = FRotationMatrix(FrontCamRot).GetScaledAxis(EAxis::Y).GetSafeNormal();
				const FVector MirrorNormalAxis = FrontCamRight.IsNearlyZero() ? LateralAxis : FrontCamRight;

				for (int32 y = MinFgRow; y <= MaxFgRow; ++y)
				{
					for (int32 x = 0; x < SafeRes; ++x)
					{
						if (IsValidFg(FrontAov.DepthPixels[y * SafeRes + x].R))
						{
							SumX += static_cast<double>(x);
							++CntX;
							GlobalMinFgX = FMath::Min(GlobalMinFgX, x);
							GlobalMaxFgX = FMath::Max(GlobalMaxFgX, x);
						}
					}
				}
				if (CntX > 0)
				{
					CentroidX = FMath::Clamp(SumX / static_cast<double>(CntX), 1.0, static_cast<double>(SafeRes) - 2.0);
				}
				if ((bHasClavicleMid || bHasPelvisBone) && GlobalMaxFgX > GlobalMinFgX)
				{
					const FVector SkelMidW = (bHasClavicleMid && bHasPelvisBone)
						? (0.5 * (ClavicleMidWorld + PelvisWorldLocation))
						: (bHasClavicleMid ? ClavicleMidWorld : PelvisWorldLocation);
					const double HalfOrthoX = FMath::Max(static_cast<double>(OrthoWidth) * 0.5, 1.0e-4);
					const double UNdc = FVector::DotProduct(SkelMidW - Center, MirrorNormalAxis) / HalfOrthoX;
					const double SkelPixX = (UNdc * 0.5 + 0.5) * static_cast<double>(SafeRes) - 0.5;
					if (FMath::IsFinite(SkelPixX) &&
						SkelPixX >= static_cast<double>(GlobalMinFgX) &&
						SkelPixX <= static_cast<double>(GlobalMaxFgX))
					{
						CentroidX = FMath::Clamp(SkelPixX, 1.0, static_cast<double>(SafeRes) - 2.0);
					}
				}
				// Exact integer involution (MirrorX = TwoCentroidInt - x) guarantees no centerline column is ever skipped!
				const int32 TwoCentroidInt = FMath::RoundToInt32(2.0 * CentroidX);
				const int32 MaxLeftX = TwoCentroidInt / 2;
				TArray<float> NormAsymSamplesDeg;
				TArray<float> PatchNormAsymGrid;
				TArray<uint8> PatchNormValidGrid;
				PatchNormAsymGrid.Init(0.0f, SafeRes * SafeRes);
				PatchNormValidGrid.Init(0u, SafeRes * SafeRes);

				// Restrict vertical single-ring weight-cliff check to the interior torso band (excludes chin/nose/collar/cuff/hem overhangs)
				int32 CliffMinRow = FMath::Clamp(MinFgRow + FMath::RoundToInt32(FgSpanRows * 0.18f), 3, SafeRes - 4);
				int32 CliffMaxRow = FMath::Clamp(MinFgRow + FMath::RoundToInt32(FgSpanRows * 0.55f), CliffMinRow, SafeRes - 4);
				if (BustRegion.bValid && BustRegion.bDerivedFromSkeleton)
				{
					const double TopUp = BustRegion.ClavicleUp - BustRegion.TorsoSpanCm * 0.08;
					const double BotUp = BustRegion.PelvisUp + BustRegion.TorsoSpanCm * 0.08;
					const int32 RowTop = ProjectFrameUpToRow(TopUp);
					const int32 RowBot = ProjectFrameUpToRow(BotUp);
					if (RowBot > RowTop + 4)
					{
						CliffMinRow = FMath::Clamp(RowTop, FMath::Max(MinFgRow + 3, 3), SafeRes - 4);
						CliffMaxRow = FMath::Clamp(RowBot, CliffMinRow, FMath::Min(MaxFgRow - 3, SafeRes - 4));
					}
				}
				else if (bHasClavicleMid && bHasPelvisBone)
				{
					const double ClavUpW = FVector::DotProduct(ClavicleMidWorld - Center, UpAxis);
					const double PelvUpW = FVector::DotProduct(PelvisWorldLocation - Center, UpAxis);
					if (ClavUpW > PelvUpW + 5.0)
					{
						const double TorsoSpanUp = ClavUpW - PelvUpW;
						const double TopUpW = ClavUpW - TorsoSpanUp * 0.08;
						const double BotUpW = PelvUpW + TorsoSpanUp * 0.08;
						const int32 RowTop = FMath::RoundToInt32((0.5 - (TopUpW / HalfOrthoUp) * 0.5) * static_cast<double>(SafeRes) - 0.5);
						const int32 RowBot = FMath::RoundToInt32((0.5 - (BotUpW / HalfOrthoUp) * 0.5) * static_cast<double>(SafeRes) - 0.5);
						if (RowBot > RowTop + 4)
						{
							CliffMinRow = FMath::Clamp(RowTop, FMath::Max(MinFgRow + 3, 3), SafeRes - 4);
							CliffMaxRow = FMath::Clamp(RowBot, CliffMinRow, FMath::Min(MaxFgRow - 3, SafeRes - 4));
						}
					}
				}

				for (int32 y = MinFgRow; y <= MaxFgRow; ++y)
				{
					// Vertical weight-cliff check on front-facing interior torso pixels with normal continuity
					// (ignores grazing silhouettes, anatomical overhangs such as chin/underbust/collar/hem where normals flip, and limb occlusions >= 45 mm)
					if (y >= CliffMinRow && y <= CliffMaxRow)
					{
						for (int32 x = 4; x < SafeRes - 4; ++x)
						{
							const int32 PIdx = y * SafeRes + x;
							const float D = FrontAov.DepthPixels[PIdx].R;
							if (!IsValidFg(D)) continue;
							const float DUp = FrontAov.DepthPixels[(y - 1) * SafeRes + x].R;
							const float DDn = FrontAov.DepthPixels[(y + 1) * SafeRes + x].R;
							const float DUp3 = FrontAov.DepthPixels[(y - 3) * SafeRes + x].R;
							const float DDn3 = FrontAov.DepthPixels[(y + 3) * SafeRes + x].R;
							const float DLf4 = FrontAov.DepthPixels[y * SafeRes + (x - 4)].R;
							const float DRt4 = FrontAov.DepthPixels[y * SafeRes + (x + 4)].R;
							if (IsValidFg(DUp) && IsValidFg(DDn) && IsValidFg(DUp3) && IsValidFg(DDn3) && IsValidFg(DLf4) && IsValidFg(DRt4))
							{
								const FVector CurN = FVector(FrontAov.NormalPixels[PIdx].R, FrontAov.NormalPixels[PIdx].G, FrontAov.NormalPixels[PIdx].B).GetSafeNormal();
								const FVector UpN = FVector(FrontAov.NormalPixels[(y - 1) * SafeRes + x].R, FrontAov.NormalPixels[(y - 1) * SafeRes + x].G, FrontAov.NormalPixels[(y - 1) * SafeRes + x].B).GetSafeNormal();
								if (FVector::DotProduct(CurN, ForwardAxis) > 0.35 &&
									FVector::DotProduct(UpN, ForwardAxis) > 0.35 &&
									FVector::DotProduct(CurN, UpN) > 0.70)
								{
									const float StepMm = FMath::Abs(D - DUp) * 10.0f;
									if (StepMm < 45.0f)
									{
										// Subtract expected smooth tangent-plane depth change across 1 vertical pixel so
										// smooth curved torso/bust slopes never false-flag as single-ring weight cliffs!
										const double CliffCmPerPx = static_cast<double>(OrthoWidth) / static_cast<double>(SafeRes);
										const FVector AvgN = (CurN + UpN).GetSafeNormal();
										const double NProjFwd = FMath::Max(FVector::DotProduct(AvgN, ForwardAxis), 0.35);
										const float ExpectedSlopeStepMm = static_cast<float>((CliffCmPerPx * 10.0 * FMath::Abs(FVector::DotProduct(AvgN, UpAxis))) / NProjFwd);
										const float ResidualStepMm = FMath::Max(0.0f, StepMm - ExpectedSlopeStepMm);
										Report.MaxVerticalWeightCliffStepMm = FMath::Max(Report.MaxVerticalWeightCliffStepMm, ResidualStepMm);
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

							const FVector RawNL(FrontAov.NormalPixels[IdxL].R, FrontAov.NormalPixels[IdxL].G, FrontAov.NormalPixels[IdxL].B);
							const FVector RawNR(FrontAov.NormalPixels[IdxR].R, FrontAov.NormalPixels[IdxR].G, FrontAov.NormalPixels[IdxR].B);
							if (!RawNL.ContainsNaN() && !RawNR.ContainsNaN())
							{
								const FVector NL = RawNL.GetSafeNormal();
								const FVector NR = RawNR.GetSafeNormal();
								if (!NL.IsNearlyZero() && !NR.IsNearlyZero())
								{
									// Reflect NR across FrontCamRight (actual 2D orthographic image horizontal axis)
									const FVector NRMirrored = (NR - 2.0 * FVector::DotProduct(NR, MirrorNormalAxis) * MirrorNormalAxis).GetSafeNormal();
									const double Ang = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(NL, NRMirrored), -1.0, 1.0)));
									if (FMath::IsFinite(Ang))
									{
										NormAngSum += Ang;
										NormAsymSamplesDeg.Add(static_cast<float>(Ang));
										// Track interior front-facing mirrored pixels where geometry depth agrees (<= 15 mm)
										// so localized stale/unrecomputed shading normal bands (e.g. IMF shadow bands) aren't diluted by 50k body pixels!
										if (DiffMm <= 15.0 &&
											FVector::DotProduct(NL, ForwardAxis) > 0.30 &&
											FVector::DotProduct(NR, ForwardAxis) > 0.30)
										{
											PatchNormAsymGrid[IdxL] = static_cast<float>(Ang);
											PatchNormValidGrid[IdxL] = 1u;
										}
									}
								}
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
					if (NormAsymSamplesDeg.Num() > 0)
					{
						NormAsymSamplesDeg.Sort();
						Report.BilateralNormalAsymmetryP95Deg = ContourInternal::QuantileSorted(NormAsymSamplesDeg, 0.95f);
					}

					// Sliding 8x8 patch scan over front-facing depth-matched mirrored pixels to catch localized shading-normal corruption
					constexpr int32 PatchWin = 8;
					constexpr int32 MinValidPatchPx = 28;
					int32 BestPatchX = -1, BestPatchY = -1;
					for (int32 py = MinFgRow; py + PatchWin <= MaxFgRow + 1; py += 2)
					{
						for (int32 px = 0; px + PatchWin <= MaxLeftX + 1; px += 2)
						{
							double PatchSum = 0.0;
							int32 PatchCnt = 0;
							for (int32 dy = 0; dy < PatchWin; ++dy)
							{
								const int32 RowOff = (py + dy) * SafeRes;
								for (int32 dx = 0; dx < PatchWin; ++dx)
								{
									const int32 CellIdx = RowOff + (px + dx);
									if (PatchNormValidGrid[CellIdx])
									{
										PatchSum += static_cast<double>(PatchNormAsymGrid[CellIdx]);
										++PatchCnt;
									}
								}
							}
							if (PatchCnt >= MinValidPatchPx)
							{
								const float PatchMeanDeg = static_cast<float>(PatchSum / static_cast<double>(PatchCnt));
								if (PatchMeanDeg > Report.MaxLocalizedNormalAsymmetryPatchDeg)
								{
									Report.MaxLocalizedNormalAsymmetryPatchDeg = PatchMeanDeg;
									BestPatchX = px;
									BestPatchY = py;
								}
							}
						}
					}
					if (Report.MaxLocalizedNormalAsymmetryPatchDeg > 18.0f && BestPatchX >= 0 && BestPatchY >= 0)
					{
						for (int32 dy = 0; dy < PatchWin; ++dy)
						{
							for (int32 dx = 0; dx < PatchWin; ++dx)
							{
								const int32 Lx = BestPatchX + dx;
								const int32 Rx = TwoCentroidInt - Lx;
								const int32 RowOff = (BestPatchY + dy) * SafeRes;
								if (Lx >= 0 && Lx < SafeRes) AnomalyMask[RowOff + Lx] = true;
								if (Rx >= 0 && Rx < SafeRes) AnomalyMask[RowOff + Rx] = true;
							}
						}
					}
				}
				Report.BilateralSilhouetteOverlapIoU = (UnionFg > 0) ? (static_cast<float>(IntersectFg) / static_cast<float>(UnionFg)) : 1.0f;

				// Horizontal cross-section contour solver along UpAxis (counts prominent peaks, flags central sternum ridge & flat box-shelf)
				struct FBandDef { const TCHAR* Name; float HeightPct; float TorsoSpanFracFromPelvis; bool bCheckChestAnomalies; };
				const FBandDef BandDefs[5] = {
					{ TEXT("ChestBust_72Pct"),     0.72f,  0.62f, true  },
					{ TEXT("UnderbustRibs_64Pct"), 0.64f,  0.44f, false },
					{ TEXT("Waist_58Pct"),         0.58f,  0.22f, false },
					{ TEXT("HipsGlutes_50Pct"),    0.50f, -0.05f, false },
					{ TEXT("UpperThighs_42Pct"),   0.42f, -0.30f, false }
				};
				double MinBoundsUp = DBL_MAX, MaxBoundsUp = -DBL_MAX;
				const FVector BoundsExt = Bounds.GetExtent();
				const double HalfBoundsSpanUp =
					FMath::Abs(UpAxis.X) * BoundsExt.X +
					FMath::Abs(UpAxis.Y) * BoundsExt.Y +
					FMath::Abs(UpAxis.Z) * BoundsExt.Z;
				MinBoundsUp = -HalfBoundsSpanUp;
				MaxBoundsUp = HalfBoundsSpanUp;
				const double BoundsSpanUp = FMath::Max(MaxBoundsUp - MinBoundsUp, 1.0);
				const bool bUseBustRegionBand = (BustRegion.bValid && BustRegion.bDerivedFromSkeleton);
				const double ClavUpRelCenter = bHasClavicleMid ? FVector::DotProduct(ClavicleMidWorld - Center, UpAxis) : 0.0;
				const double PelvUpRelCenter = bHasPelvisBone ? FVector::DotProduct(PelvisWorldLocation - Center, UpAxis) : 0.0;
				const bool bUseAnatomicalBandUp = (!bUseBustRegionBand && bHasClavicleMid && bHasPelvisBone && ClavUpRelCenter > PelvUpRelCenter + 10.0);
				const double TorsoBandSpanUp = bUseAnatomicalBandUp ? (ClavUpRelCenter - PelvUpRelCenter) : 0.0;
				const double HalfOrtho = static_cast<double>(OrthoWidth) * 0.5;
				for (int32 bdIdx = 0; bdIdx < 5; ++bdIdx)
				{
					const FBandDef& BD = BandDefs[bdIdx];
					FContourCrossSectionBand Band;
					Band.BandName = FName(BD.Name);
					Band.NormalizedHeightPct = BD.HeightPct * 100.0f;
					double BandRelCenterUp = MinBoundsUp + BoundsSpanUp * static_cast<double>(BD.HeightPct);
					if (bUseBustRegionBand)
					{
						double AnatFrameUp = BustRegion.PelvisUp + BustRegion.TorsoSpanCm * static_cast<double>(BD.TorsoSpanFracFromPelvis);
						if (bdIdx == 0) AnatFrameUp = BustRegion.BustApexUp;
						else if (bdIdx == 1) AnatFrameUp = BustRegion.UnderbustUp;
						BandRelCenterUp = FMath::Clamp(OriginRelCenterUp + AnatFrameUp, MinBoundsUp + 2.0, MaxBoundsUp - 2.0);
						Band.NormalizedHeightPct = static_cast<float>(FMath::Clamp((BandRelCenterUp - MinBoundsUp) / BoundsSpanUp, 0.0, 1.0) * 100.0);
					}
					else if (bUseAnatomicalBandUp)
					{
						const double AnatRelUp = PelvUpRelCenter + TorsoBandSpanUp * static_cast<double>(BD.TorsoSpanFracFromPelvis);
						BandRelCenterUp = FMath::Clamp(AnatRelUp, MinBoundsUp + 2.0, MaxBoundsUp - 2.0);
						Band.NormalizedHeightPct = static_cast<float>(FMath::Clamp((BandRelCenterUp - MinBoundsUp) / BoundsSpanUp, 0.0, 1.0) * 100.0);
					}
					Band.WorldZCm = static_cast<float>((Center + UpAxis * BandRelCenterUp).Z);

					const double VNdc = BandRelCenterUp / FMath::Max(HalfOrtho, 1.0e-4);
					const int32 TargetRow = FMath::Clamp(FMath::RoundToInt32((0.5 - VNdc * 0.5) * static_cast<double>(SafeRes) - 0.5), 2, SafeRes - 3);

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
						const int32 RawMidX = FMath::Clamp(FMath::RoundToInt32(CentroidX), MinFgX, MaxFgX);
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
						const int32 CoreMinX = TorsoMinX + FMath::Max(2, FMath::RoundToInt32(SpanW * 0.10f));
						const int32 CoreMaxX = TorsoMaxX - FMath::Max(2, FMath::RoundToInt32(SpanW * 0.10f));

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
						// Exclude the central sternum corridor when finding lateral left/right bust peaks so a wide
						// smooth central sternum ridge cannot act as its own left/right peak and mask CentralValleyDepthMm.
						const int32 MaxExclusion = FMath::Max(1, FMath::Min(BandMidX - CoreMinX, CoreMaxX - BandMidX));
						const int32 CentralExclusion = FMath::Min(FMath::Max(3, FMath::RoundToInt32(SpanW * 0.12f)), MaxExclusion);
						float LeftPeakVal = -1.0e9f, RightPeakVal = -1.0e9f;
						for (int32 x = CoreMinX; x <= BandMidX - CentralExclusion; ++x) if (ValidCol[x]) LeftPeakVal = FMath::Max(LeftPeakVal, Smooth[x]);
						for (int32 x = BandMidX + CentralExclusion; x <= CoreMaxX; ++x) if (ValidCol[x]) RightPeakVal = FMath::Max(RightPeakVal, Smooth[x]);
						if (ValidCol[BandMidX] && LeftPeakVal > -1.0e8f && RightPeakVal > -1.0e8f)
						{
							Band.CentralValleyDepthMm = FMath::Min(LeftPeakVal, RightPeakVal) - Smooth[BandMidX];
						}

						// Resolution-invariant physical ~1 cm chord for second-difference curvature so higher capture
						// resolutions do not shrink discrete second differences quadratically into false flat shelves.
						const int32 FlatStepPx = FMath::Max(2, FMath::RoundToInt32(1.0f / FMath::Max(CmPerPx, 0.05f)));
						const float ChordScaleSq = FMath::Max(FMath::Square(static_cast<float>(FlatStepPx) * CmPerPx), 1.0e-3f);
						const int32 FlatMinX = FMath::Max(FlatStepPx, TorsoMinX + FMath::RoundToInt32(SpanW * 0.20f));
						const int32 FlatMaxX = FMath::Min(SafeRes - 1 - FlatStepPx, TorsoMaxX - FMath::RoundToInt32(SpanW * 0.20f));
						int32 FlatCount = 0, FlatTotal = 0;
						float PeakBandVal = -1.0e9f, MinBandVal = 1.0e9f;
						for (int32 x = FlatMinX; x <= FlatMaxX; ++x)
						{
							if (!ValidCol[x] || !ValidCol[x - FlatStepPx] || !ValidCol[x + FlatStepPx]) continue;
							PeakBandVal = FMath::Max(PeakBandVal, Smooth[x]);
							MinBandVal = FMath::Min(MinBandVal, Smooth[x]);
							const float NormSecondDerivMm = FMath::Abs(Smooth[x - FlatStepPx] - 2.0f * Smooth[x] + Smooth[x + FlatStepPx]) / ChordScaleSq;
							if (NormSecondDerivMm < 0.18f) ++FlatCount;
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
								const int32 CentralTol = FMath::Max(3, FMath::RoundToInt32(SpanW * 0.12f));
								bool bHasCentralPeak = false;
								for (int32 PX : PeakCols)
								{
									if (FMath::Abs(PX - BandMidX) <= CentralTol)
									{
										bHasCentralPeak = true;
										break;
									}
								}
								if (bHasCentralPeak && ValidCol[BandMidX])
								{
									// Scale- & aspect-invariant ellipse test: for ANY smooth circular/elliptical cylinder or barrel chest
									// y(x) = B*sqrt(1-(x/A)^2), (Y0 - Y(0.24A)) / (Y0 - Y(0.60A)) == 0.1461 identically (0.1600 for a parabola).
									// A localized central sternum ridge concentrates drop near x=0, yielding ratio > 0.23.
									const int32 D1 = CentralExclusion;
									const int32 D2 = FMath::Min(FMath::Max(D1 + 2, FMath::RoundToInt32(SpanW * 0.30f)), FMath::Min(BandMidX - TorsoMinX, TorsoMaxX - BandMidX));
									if (D2 > D1 &&
										BandMidX - D2 >= 0 && BandMidX + D2 < SafeRes &&
										ValidCol[BandMidX - D1] && ValidCol[BandMidX + D1] &&
										ValidCol[BandMidX - D2] && ValidCol[BandMidX + D2])
									{
										const float Y0 = Smooth[BandMidX];
										const float Y1 = 0.5f * (Smooth[BandMidX - D1] + Smooth[BandMidX + D1]);
										const float Y2 = 0.5f * (Smooth[BandMidX - D2] + Smooth[BandMidX + D2]);
										const float DropInner = Y0 - Y1;
										const float DropOuter = Y0 - Y2;
										if (DropInner > 1.5f && (DropOuter <= 1.0f || (DropInner / FMath::Max(DropOuter, 1.0e-3f)) > 0.23f))
										{
											Band.bCentralRidgeAnomaly = true;
										}
									}
									else
									{
										Band.bCentralRidgeAnomaly = true;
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
				if (Report.MaxLocalizedNormalAsymmetryPatchDeg > 18.0f)
				{
					Report.DetectedSanityAnomalies.Add(FString::Printf(
						TEXT("%s (Worst8x8Patch=%.1f deg, P95=%.1f deg)"),
						TEXT("LOCALIZED_SHADING_NORMAL_ASYMMETRY"),
						Report.MaxLocalizedNormalAsymmetryPatchDeg, Report.BilateralNormalAsymmetryP95Deg));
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
		auto IsDedicatedFaceOrHeadComponent = [](const UPrimitiveComponent* Comp) -> bool
		{
			if (!Comp) return false;
			const FString N = Comp->GetName().ToLower();
			if (!N.Contains(TEXT("face")) && !N.Contains(TEXT("head"))) return false;
			const bool bExcluded = N.Contains(TEXT("hair")) || N.Contains(TEXT("groom")) ||
				N.Contains(TEXT("hat")) || N.Contains(TEXT("helmet")) || N.Contains(TEXT("headgear")) ||
				N.Contains(TEXT("headband")) || N.Contains(TEXT("eyebrow")) || N.Contains(TEXT("eyelash")) ||
				N.Contains(TEXT("beard")) || N.Contains(TEXT("mustache")) || N.Contains(TEXT("fuzz")) ||
				N.Contains(TEXT("teeth")) || N.Contains(TEXT("eye")) || N.Contains(TEXT("saliva")) ||
				N.Contains(TEXT("glasses")) || N.Contains(TEXT("mask"));
			return !bExcluded;
		};
		TArray<bool> CompIsDedicatedFace;
		CompIsDedicatedFace.Init(false, Comps.Num());
		bool bHasDedicatedFaceComp = false;
		for (int32 ci = 0; ci < Comps.Num(); ++ci)
		{
			if (Geoms.IsValidIndex(ci) && Geoms[ci] && Geoms[ci]->WorldPositions.Num() > 0 && IsDedicatedFaceOrHeadComponent(Comps[ci]))
			{
				CompIsDedicatedFace[ci] = true;
				bHasDedicatedFaceComp = true;
			}
		}

		TArray<FVector> AllReferencePoints;
		TArray<bool> AllReferenceIsFace;
		FBox FaceBounds(ForceInit);
		const double TotalHeightCm = FMath::Max(Size.Z, 20.0);
		const double FaceMinZ = Bounds.Min.Z + TotalHeightCm * 0.82;
		// Tight ~13 cm head ROI radius prevents collar, chest, and long hair from blowing up FaceBounds or Face roughness
		const double HeadRoiRadiusCm = FMath::Clamp(TotalHeightCm * 0.075, 10.0, 14.0);
		const double HeadRoiRadiusSq = HeadRoiRadiusCm * HeadRoiRadiusCm;
		auto IsFacePosition = [&](const FVector& P) -> bool
		{
			return bHasHeadBone
				? (FVector::DistSquared(P, HeadWorldLocation) <= HeadRoiRadiusSq)
				: (P.Z >= FaceMinZ);
		};

		for (int32 gi = 0; gi < Geoms.Num(); ++gi)
		{
			const FActualGpuMeshReadbackData* G = Geoms[gi];
			if (!G || G->WorldPositions.Num() == 0) continue;
			const bool bCompEligibleForFace = !bHasDedicatedFaceComp || CompIsDedicatedFace[gi];
			AllReferencePoints.Reserve(AllReferencePoints.Num() + G->WorldPositions.Num());
			AllReferenceIsFace.Reserve(AllReferenceIsFace.Num() + G->WorldPositions.Num());
			for (int32 v = 0; v < G->WorldPositions.Num(); ++v)
			{
				if (G->ValidSectionVertexMask.IsValidIndex(v) && !G->ValidSectionVertexMask[v]) continue;
				const FVector& P = G->WorldPositions[v];
				if (P.ContainsNaN()) continue;
				AllReferencePoints.Add(P);
				const bool bIsFace = bCompEligibleForFace && IsFacePosition(P);
				AllReferenceIsFace.Add(bIsFace);
				if (bIsFace) FaceBounds += P;
			}
		}
		// If dedicated face component had no points within HeadRoiRadiusCm (e.g. non-standard head bone offset), fall back to full dedicated face component
		bool bFaceFallbackAllDedicatedVerts = false;
		if (bHasDedicatedFaceComp && !FaceBounds.IsValid)
		{
			bFaceFallbackAllDedicatedVerts = true;
			int32 RefCursor = 0;
			for (int32 gi = 0; gi < Geoms.Num(); ++gi)
			{
				const FActualGpuMeshReadbackData* G = Geoms[gi];
				if (!G || G->WorldPositions.Num() == 0) continue;
				for (int32 v = 0; v < G->WorldPositions.Num(); ++v)
				{
					if (G->ValidSectionVertexMask.IsValidIndex(v) && !G->ValidSectionVertexMask[v]) continue;
					const FVector& P = G->WorldPositions[v];
					if (P.ContainsNaN()) continue;
					if (CompIsDedicatedFace[gi] && AllReferenceIsFace.IsValidIndex(RefCursor))
					{
						AllReferenceIsFace[RefCursor] = true;
						FaceBounds += P;
					}
					++RefCursor;
				}
			}
		}

		if (AllReferencePoints.Num() >= 16)
		{
			// Anchor body symmetry midline to skeletal landmarks (clavicle midpoint or pelvis) or bounding-box Center
			// instead of unweighted vertex mean (which drifts toward high-poly unilateral props/hair).
			const FVector SymOrigin = bHasClavicleMid
				? ClavicleMidWorld
				: (bHasPelvisBone ? PelvisWorldLocation : Center);

			ContourInternal::FPointHashGrid Grid;
			Grid.Build(AllReferencePoints, FMath::Clamp(MaxSpan / 48.0, 1.0, 5.0));

			const int32 QueryStep = FMath::Max(1, AllReferencePoints.Num() / 12000);
			TArray<float> AllDistsMm;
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
			}

			AllDistsMm.Sort();
			Report.Surface3DMirrorAsymmetryRmsMm = static_cast<float>(FMath::Sqrt(SqSum / static_cast<double>(AllDistsMm.Num())));
			Report.Surface3DMirrorAsymmetryP95Mm = ContourInternal::QuantileSorted(AllDistsMm, 0.95f);

			// Build a dedicated face-only point cloud & query stride so asymmetric hair/hoods/glasses
			// cannot mask facial asymmetry and high-poly outfits cannot undersample the face.
			TArray<FVector> FaceReferencePoints;
			for (int32 i = 0; i < AllReferencePoints.Num(); ++i)
			{
				if (AllReferenceIsFace[i])
				{
					FaceReferencePoints.Add(AllReferencePoints[i]);
				}
			}
			if (FaceReferencePoints.Num() >= 8)
			{
				const FVector FaceSymOrigin = bHasHeadBone ? HeadWorldLocation : SymOrigin;
				const FVector FaceSymLat = bHasHeadBone ? HeadLateralAxis : LateralAxis;
				const double FaceSpanCm = FaceBounds.IsValid ? FaceBounds.GetSize().GetMax() : 25.0;
				ContourInternal::FPointHashGrid FaceGrid;
				FaceGrid.Build(FaceReferencePoints, FMath::Clamp(FaceSpanCm / 24.0, 0.5, 2.5));
				const int32 FaceQueryStep = FMath::Max(1, FaceReferencePoints.Num() / 8000);
				TArray<float> FaceDistsMm;
				FaceDistsMm.Reserve((FaceReferencePoints.Num() + FaceQueryStep - 1) / FaceQueryStep);
				for (int32 fi = 0; fi < FaceReferencePoints.Num(); fi += FaceQueryStep)
				{
					const FVector& P = FaceReferencePoints[fi];
					const double FaceLat = FVector::DotProduct(P - FaceSymOrigin, FaceSymLat);
					const FVector FaceMirrored = P - 2.0 * FaceLat * FaceSymLat;
					FaceDistsMm.Add(static_cast<float>(FaceGrid.QueryNearestDistCm(FaceMirrored) * 10.0));
				}
				if (FaceDistsMm.Num() > 0)
				{
					FaceDistsMm.Sort();
					Report.Face3DMirrorAsymmetryP95Mm = ContourInternal::QuantileSorted(FaceDistsMm, 0.95f);
				}
			}
		}

		// Face Laplacian surface lumpiness: 27-neighbor distance-verified welding (~0.1 mm, LWC-safe relative int64 keys),
		// interior-only (excluding open boundaries), normal-projected |Dot(P - Avg, N)| so UV seams never split across cells.
		TArray<float> FaceLaplacianMm;
		const FVector LapOrigin = Bounds.GetCenter();
		constexpr double LapWeldCellCm = 0.02; // 0.2 mm spatial hash cell
		constexpr double LapWeldTolSqCm = 0.01 * 0.01; // 0.1 mm exact Euclidean weld tolerance
		auto MakeLapEdgeKey = [](int32 A, int32 B) -> uint64
		{
			const uint32 Lo = static_cast<uint32>(FMath::Min(A, B));
			const uint32 Hi = static_cast<uint32>(FMath::Max(A, B));
			return (static_cast<uint64>(Hi) << 32) | static_cast<uint64>(Lo);
		};

		for (int32 gi = 0; gi < Geoms.Num(); ++gi)
		{
			if (bHasDedicatedFaceComp && !CompIsDedicatedFace[gi]) continue;
			const FActualGpuMeshReadbackData* G = Geoms[gi];
			if (!G || G->WorldPositions.Num() == 0 || G->Indices.Num() < 3) continue;

			TMap<FInt64Vector, TArray<int32, TInlineAllocator<4>>> CellToWelds;
			TArray<int32> OrigToWeld;
			OrigToWeld.Init(INDEX_NONE, G->WorldPositions.Num());
			TArray<FVector> WeldAnchorPos;
			TArray<FVector> WeldPosSum;
			TArray<int32> WeldPosCount;
			TArray<FVector> WeldNormSum;
			TArray<bool> WeldIsFace;

			for (int32 v = 0; v < G->WorldPositions.Num(); ++v)
			{
				if (G->ValidSectionVertexMask.IsValidIndex(v) && !G->ValidSectionVertexMask[v]) continue;
				const FVector& P = G->WorldPositions[v];
				if (P.ContainsNaN()) continue;
				const FVector Rel = P - LapOrigin;
				int32 WId = INDEX_NONE;
				FInt64Vector BaseCell(0, 0, 0);
				const bool bHashable = FMath::IsFinite(Rel.X) && FMath::IsFinite(Rel.Y) && FMath::IsFinite(Rel.Z) &&
					FMath::Abs(Rel.X) < 1.0e12 && FMath::Abs(Rel.Y) < 1.0e12 && FMath::Abs(Rel.Z) < 1.0e12;
				if (bHashable)
				{
					BaseCell = FInt64Vector(
						FMath::FloorToInt64(Rel.X / LapWeldCellCm),
						FMath::FloorToInt64(Rel.Y / LapWeldCellCm),
						FMath::FloorToInt64(Rel.Z / LapWeldCellCm));
					double BestD2 = LapWeldTolSqCm;
					for (int64 dz = -1; dz <= 1; ++dz)
					{
						for (int64 dy = -1; dy <= 1; ++dy)
						{
							for (int64 dx = -1; dx <= 1; ++dx)
							{
								if (const auto* Bucket = CellToWelds.Find(FInt64Vector(BaseCell.X + dx, BaseCell.Y + dy, BaseCell.Z + dz)))
								{
									for (int32 CandW : *Bucket)
									{
										const double D2 = FVector::DistSquared(P, WeldAnchorPos[CandW]);
										if (D2 <= BestD2)
										{
											BestD2 = D2;
											WId = CandW;
										}
									}
								}
							}
						}
					}
				}
				if (WId == INDEX_NONE)
				{
					const bool bVertInFaceRoi = bFaceFallbackAllDedicatedVerts || IsFacePosition(P);
					WId = WeldPosSum.Add(P);
					WeldAnchorPos.Add(P);
					WeldPosCount.Add(1);
					WeldNormSum.Add(FVector::ZeroVector);
					WeldIsFace.Add(bVertInFaceRoi);
					if (bHashable)
					{
						CellToWelds.FindOrAdd(BaseCell).Add(WId);
					}
				}
				else
				{
					WeldPosSum[WId] += P;
					++WeldPosCount[WId];
					if (bFaceFallbackAllDedicatedVerts || IsFacePosition(P)) WeldIsFace[WId] = true;
				}
				OrigToWeld[v] = WId;
				if (G->WorldNormals.IsValidIndex(v) && !G->WorldNormals[v].ContainsNaN())
				{
					WeldNormSum[WId] += G->WorldNormals[v];
				}
			}

			const int32 NumWelded = WeldPosSum.Num();
			if (NumWelded < 4) continue;

			TArray<FVector> WeldPos;
			WeldPos.SetNumUninitialized(NumWelded);
			for (int32 w = 0; w < NumWelded; ++w)
			{
				WeldPos[w] = WeldPosSum[w] / static_cast<double>(WeldPosCount[w]);
			}

			TMap<uint64, int32> EdgeTriCount;
			TMap<int32, TArray<int32, TInlineAllocator<8>>> FaceNeighbors;
			TArray<FVector> WeldGeomNormSum;
			WeldGeomNormSum.Init(FVector::ZeroVector, NumWelded);

			for (int32 t = 0; t + 2 < G->Indices.Num(); t += 3)
			{
				const int32 V[3] = {
					static_cast<int32>(G->Indices[t]),
					static_cast<int32>(G->Indices[t + 1]),
					static_cast<int32>(G->Indices[t + 2])
				};
				if (!OrigToWeld.IsValidIndex(V[0]) || !OrigToWeld.IsValidIndex(V[1]) || !OrigToWeld.IsValidIndex(V[2])) continue;
				const int32 W[3] = { OrigToWeld[V[0]], OrigToWeld[V[1]], OrigToWeld[V[2]] };
				if (W[0] == INDEX_NONE || W[1] == INDEX_NONE || W[2] == INDEX_NONE) continue;
				if (W[0] == W[1] || W[1] == W[2] || W[2] == W[0]) continue;

				const FVector AreaN = FVector::CrossProduct(WeldPos[W[2]] - WeldPos[W[0]], WeldPos[W[1]] - WeldPos[W[0]]);
				if (!AreaN.ContainsNaN())
				{
					WeldGeomNormSum[W[0]] += AreaN;
					WeldGeomNormSum[W[1]] += AreaN;
					WeldGeomNormSum[W[2]] += AreaN;
				}

				const bool bTriTouchesFace = WeldIsFace[W[0]] || WeldIsFace[W[1]] || WeldIsFace[W[2]];
				for (int32 e = 0; e < 3; ++e)
				{
					const int32 A = W[e];
					const int32 B = W[(e + 1) % 3];
					if (A == B) continue;
					++EdgeTriCount.FindOrAdd(MakeLapEdgeKey(A, B));
					if (bTriTouchesFace)
					{
						if (WeldIsFace[A]) FaceNeighbors.FindOrAdd(A).AddUnique(B);
						if (WeldIsFace[B]) FaceNeighbors.FindOrAdd(B).AddUnique(A);
					}
				}
			}

			TSet<int32> OpenBoundaryWelded;
			for (const auto& EKV : EdgeTriCount)
			{
				if (EKV.Value == 1)
				{
					OpenBoundaryWelded.Add(static_cast<int32>(EKV.Key & 0xFFFFFFFFull));
					OpenBoundaryWelded.Add(static_cast<int32>(EKV.Key >> 32));
				}
			}

			for (const auto& KV : FaceNeighbors)
			{
				const int32 WId = KV.Key;
				if (OpenBoundaryWelded.Contains(WId)) continue;
				if (KV.Value.Num() < 3) continue;
				FVector Avg = FVector::ZeroVector;
				for (int32 NB : KV.Value) Avg += WeldPos[NB];
				Avg /= static_cast<double>(KV.Value.Num());
				FVector N = WeldNormSum[WId];
				if (!N.Normalize())
				{
					N = WeldGeomNormSum[WId];
					N.Normalize();
				}
				const FVector Disp = WeldPos[WId] - Avg;
				const double LapCm = !N.IsNearlyZero() ? FMath::Abs(FVector::DotProduct(Disp, N)) : Disp.Size();
				FaceLaplacianMm.Add(static_cast<float>(LapCm * 10.0));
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
			const float BaseFaceCamDist = FMath::Max(FaceMaxSpan * 3.0f, 60.0f);

			const int32 SafeFaceRes = FMath::Clamp(FaceRoiResolution, 256, 1024);
			FCaptureSession FaceSession(EvalWorld, SafeFaceRes);

			// Orient Face ROI views to the live head orientation when HeadLateralAxis was resolved (turned heads),
			// and push each view camera strictly outside full actor Bounds along its look direction so T-pose arms
			// never clip behind or occlude the PROFILE camera.
			FVector FaceLat = LateralAxis;
			FVector FaceFwd = ForwardAxis;
			if (bHasHeadLateralAxis)
			{
				FVector CandLat = HeadLateralAxis - UpAxis * FVector::DotProduct(HeadLateralAxis, UpAxis);
				if (CandLat.Normalize())
				{
					FVector CandFwd = (FVector::CrossProduct(UpAxis, CandLat) * HeadHandedness).GetSafeNormal();
					if (!CandFwd.IsNearlyZero())
					{
						if (FVector::DotProduct(CandFwd, ForwardAxis) < -0.7)
						{
							CandFwd = -CandFwd;
							CandLat = -CandLat;
						}
						FaceLat = CandLat;
						FaceFwd = CandFwd;
					}
				}
			}

			const FVector FaceViewDirs[4] = {
				FaceFwd,
				(FaceFwd * 0.8192 + FaceLat * 0.5736).GetSafeNormal(),
				(FaceFwd * 0.8192 - FaceLat * 0.5736).GetSafeNormal(),
				FaceLat
			};
			const TArray<FString> FaceLabels = { TEXT("FRONT"), TEXT("3/4 LEFT"), TEXT("3/4 RIGHT"), TEXT("PROFILE") };
			TArray<FAovFrame> FaceFrames;
			FaceFrames.SetNum(4);

			const FVector ActorBoundsExt = Bounds.GetExtent();
			for (int32 i = 0; i < 4; ++i)
			{
				const FVector& Dir = FaceViewDirs[i];
				const double BoundsHalfProj =
					FMath::Abs(Dir.X) * ActorBoundsExt.X +
					FMath::Abs(Dir.Y) * ActorBoundsExt.Y +
					FMath::Abs(Dir.Z) * ActorBoundsExt.Z;
				const double FaceProj = FVector::DotProduct(FaceCenter - Center, Dir);
				const float ViewFaceCamDist = FMath::Max(BaseFaceCamDist, static_cast<float>((BoundsHalfProj - FaceProj) + 60.0));
				const FVector FCamLoc = FaceCenter + Dir * ViewFaceCamDist;
				const FRotator FCamRot = FRotationMatrix::MakeFromXZ(-Dir, UpAxis).Rotator();
				const float FaceMaxValidD = ViewFaceCamDist + MaxSpan * 2.0f;
				if (FaceSession.HasHardwareRhi())
				{
					FaceSession.CaptureAovFrame(Comps, FCamLoc, FCamRot, /*bOrtho=*/true, FaceOrthoW, /*bBase=*/true, /*bHdr=*/true, FaceFrames[i]);
					// Protect opaque Face GPU normal-mapped skin from mixed tearline/eyelash software normal overwrites.
					MergeContourTranslucent(FaceFrames[i], FCamLoc, FCamRot, FaceOrthoW, SafeFaceRes, FaceMaxValidD, /*bBgOnlyForMixed=*/true);
					if (bHasAnyGeomTris && !HasAnyValidFg(FaceFrames[i], FaceMaxValidD))
					{
						FCaptureSession::SoftwareRasterizeAovFrame(Geoms, FCamLoc, FCamRot, /*bOrtho=*/true, FaceOrthoW, SafeFaceRes, FaceFrames[i]);
					}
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

		for (const FContourCrossSectionBand& Band : Report.CrossSectionBands)
		{
			if (Band.bCentralRidgeAnomaly || Band.bFlatBoxShelfAnomaly)
			{
				FOpticsVertexOffender Off;
				Off.IssueType = Band.bCentralRidgeAnomaly ? TEXT("CONTOUR_CENTRAL_RIDGE_ANOMALY") : TEXT("CONTOUR_FLAT_BOX_SHELF_ANOMALY");
				Off.RegionName = Band.BandName.ToString();
				Off.LocationCm = FVector(Center.X, Center.Y, Band.WorldZCm);
				Off.SeverityMm = Band.bCentralRidgeAnomaly ? FMath::Abs(Band.CentralValleyDepthMm) : (Band.FlatShelfSpanRatio * 100.0f);
				Off.Detail = FString::Printf(TEXT("Band %s (Z=%.1f cm): peaks=%d valley=%.2f mm flatSpan=%.2f."),
					*Band.BandName.ToString(), Band.WorldZCm, Band.DetectedProminentPeakCount, Band.CentralValleyDepthMm, Band.FlatShelfSpanRatio);
				Report.TopOffenders.Add(MoveTemp(Off));
			}
		}
		if (Report.MaxVerticalWeightCliffStepMm > 12.0f)
		{
			FOpticsVertexOffender Off;
			Off.IssueType = TEXT("CONTOUR_VERTICAL_WEIGHT_CLIFF");
			Off.RegionName = TEXT("TorsoFront");
			Off.LocationCm = Center;
			Off.SeverityMm = Report.MaxVerticalWeightCliffStepMm;
			Off.Detail = FString::Printf(TEXT("Vertical single-ring weight cliff step=%.2f mm."), Report.MaxVerticalWeightCliffStepMm);
			Report.TopOffenders.Add(MoveTemp(Off));
		}
		if (Report.Surface3DMirrorAsymmetryP95Mm > 8.0f || Report.Face3DMirrorAsymmetryP95Mm > 5.0f)
		{
			FOpticsVertexOffender Off;
			Off.IssueType = TEXT("CONTOUR_3D_MIRROR_ASYMMETRY");
			Off.RegionName = (Report.Face3DMirrorAsymmetryP95Mm > 5.0f) ? TEXT("Face") : TEXT("FullBody");
			Off.LocationCm = bHasHeadBone ? HeadWorldLocation : Center;
			Off.SeverityMm = FMath::Max(Report.Surface3DMirrorAsymmetryP95Mm, Report.Face3DMirrorAsymmetryP95Mm);
			Off.SecondaryMetricMm = Report.BilateralDepthAsymmetryP95Mm;
			Off.Detail = FString::Printf(TEXT("3D mirror asymmetry P95=%.2f mm (Face P95=%.2f mm, 2D P95=%.2f mm)."),
				Report.Surface3DMirrorAsymmetryP95Mm, Report.Face3DMirrorAsymmetryP95Mm, Report.BilateralDepthAsymmetryP95Mm);
			Report.TopOffenders.Add(MoveTemp(Off));
		}
		if (Report.MaxLocalizedNormalAsymmetryPatchDeg > 18.0f)
		{
			FOpticsVertexOffender Off;
			Off.IssueType = TEXT("CONTOUR_LOCALIZED_NORMAL_ASYMMETRY");
			Off.RegionName = TEXT("FrontPatch");
			Off.LocationCm = Center;
			Off.SeverityMm = Report.MaxLocalizedNormalAsymmetryPatchDeg;
			Off.Detail = FString::Printf(TEXT("Localized normal asymmetry patch mean=%.1f deg."), Report.MaxLocalizedNormalAsymmetryPatchDeg);
			Report.TopOffenders.Add(MoveTemp(Off));
		}
		FinalizeTopOpticsOffenders(Report.TopOffenders, 16);
		{
			const FString PrimaryCode = Report.bPass1VisualSanityClean
				? TEXT("NONE")
				: ((Report.DetectedSanityAnomalies.Num() > 0) ? TEXT("CONTOUR_PASS1_SANITY_ANOMALY") : TEXT("CONTOUR_ANOMALY"));
			const FOpticsJsonMetric Metrics[] = {
				FOpticsJsonMetric::Bool(TEXT("usedHardwareRhi"), Report.bUsedHardwareRhi),
				FOpticsJsonMetric::Bool(TEXT("pass1VisualSanityClean"), Report.bPass1VisualSanityClean),
				FOpticsJsonMetric::Number(TEXT("totalHeightCm"), Report.TotalHeightCm),
				FOpticsJsonMetric::Number(TEXT("shoulderPeakWidthCm"), Report.ShoulderPeakWidthCm),
				FOpticsJsonMetric::Number(TEXT("bustPeakDepthCm"), Report.BustPeakDepthCm),
				FOpticsJsonMetric::Number(TEXT("waistMinWidthCm"), Report.WaistMinWidthCm),
				FOpticsJsonMetric::Number(TEXT("hipPeakWidthCm"), Report.HipPeakWidthCm),
				FOpticsJsonMetric::Number(TEXT("neckMinWidthCm"), Report.NeckMinWidthCm),
				FOpticsJsonMetric::Number(TEXT("bilateralSilhouetteOverlapIoU"), Report.BilateralSilhouetteOverlapIoU),
				FOpticsJsonMetric::Number(TEXT("bilateralDepthAsymmetryP95Mm"), Report.BilateralDepthAsymmetryP95Mm),
				FOpticsJsonMetric::Number(TEXT("maxVerticalWeightCliffStepMm"), Report.MaxVerticalWeightCliffStepMm),
				FOpticsJsonMetric::Number(TEXT("surface3DMirrorAsymmetryP95Mm"), Report.Surface3DMirrorAsymmetryP95Mm),
				FOpticsJsonMetric::Number(TEXT("face3DMirrorAsymmetryP95Mm"), Report.Face3DMirrorAsymmetryP95Mm),
				FOpticsJsonMetric::Number(TEXT("faceLaplacianRoughnessP90Mm"), Report.FaceLaplacianRoughnessP90Mm)
			};
			Report.SummaryJson = BuildOpticsSummaryJson(
				TEXT("RunContourAndSymmetryDataOptics"),
				Report.bPass1VisualSanityClean,
				PrimaryCode,
				Report.DetectedSanityAnomalies,
				Metrics,
				Report.TopOffenders,
				16);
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
