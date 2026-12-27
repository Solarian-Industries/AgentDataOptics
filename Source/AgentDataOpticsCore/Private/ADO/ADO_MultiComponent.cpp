// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_MultiComponent.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Components/DynamicMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/MeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/EngineTypes.h"
#include "Engine/SkinnedAsset.h"
#include "GameFramework/Actor.h"
#include "MaterialShared.h"
#include "Materials/MaterialInterface.h"
#include "Misc/Paths.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Rendering/SkinWeightVertexBuffer.h"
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

		static bool IsComponentPurelyTranslucentMaterial(const UPrimitiveComponent* Prim)
		{
			if (!Prim) return false;
			const int32 NumMats = Prim->GetNumMaterials();
			if (NumMats <= 0) return false;
			for (int32 i = 0; i < NumMats; ++i)
			{
				const UMaterialInterface* Mat = Prim->GetMaterial(i);
				// A null slot renders opaque WorldGridMaterial on GPU — do not classify as purely translucent.
				if (!Mat || !IsTranslucentBlendMode(Mat->GetBlendMode()))
				{
					return false;
				}
			}
			return true;
		}

		static bool IsNonSurfaceMeshComponent(const UPrimitiveComponent* Prim)
		{
			if (!Prim) return true;
			static const FName NameHeterogeneousVolume(TEXT("HeterogeneousVolumeComponent"));
			static const FName NameWidgetComp(TEXT("WidgetComponent"));
			static const FName NameCableComp(TEXT("CableComponent"));
			for (const UStruct* Cls = Prim->GetClass(); Cls != nullptr; Cls = Cls->GetSuperStruct())
			{
				const FName N = Cls->GetFName();
				if (N == NameHeterogeneousVolume || N == NameWidgetComp || N == NameCableComp)
				{
					return true;
				}
			}
			return false;
		}

		static void MergeSoftwareTranslucentIntoCompositeAov(
			FAovFrame& InOutComposite,
			const TArray<const FActualGpuMeshReadbackData*>& PurelyTranslucentGeoms,
			const FVector& CamLoc,
			const FRotator& CamRot,
			float OrthoWidth,
			int32 Res,
			float MaxValidDepth)
		{
			if (PurelyTranslucentGeoms.Num() == 0) return;
			const int32 TotalPx = Res * Res;
			if (InOutComposite.DepthPixels.Num() != TotalPx) return;
			FAovFrame SwOverlay;
			FCaptureSession::SoftwareRasterizeAovFrame(PurelyTranslucentGeoms, CamLoc, CamRot, /*bOrtho=*/true, OrthoWidth, Res, SwOverlay);
			if (SwOverlay.DepthPixels.Num() != TotalPx || SwOverlay.NormalPixels.Num() != TotalPx) return;
			const bool bHasBase = (InOutComposite.BaseColorPixels.Num() == TotalPx);
			const bool bHasNorm = (InOutComposite.NormalPixels.Num() == TotalPx);
			for (int32 i = 0; i < TotalPx; ++i)
			{
				const float SwD = SwOverlay.DepthPixels[i].R;
				if (!FMath::IsFinite(SwD) || SwD <= 0.5f || SwD >= MaxValidDepth) continue;
				const float GpuD = InOutComposite.DepthPixels[i].R;
				if (!FMath::IsFinite(GpuD) || GpuD <= 0.5f || GpuD >= MaxValidDepth || SwD < GpuD)
				{
					InOutComposite.DepthPixels[i].R = SwD;
					if (bHasNorm)
					{
						InOutComposite.NormalPixels[i] = SwOverlay.NormalPixels[i];
					}
					if (bHasBase && (!FMath::IsFinite(GpuD) || GpuD >= MaxValidDepth))
					{
						InOutComposite.BaseColorPixels[i] = FLinearColor(0.55f, 0.58f, 0.64f, 1.0f);
					}
				}
			}
		}

		// Rasterize TRUE unflipped geometric triangle face normals for an outer garment into an orthographic view grid.
		// Because UE 5.9's TwoSided base pass flips G-Buffer backface normals toward the camera (TwoSidedSign),
		// G-Buffer normals alone cannot distinguish a front-facing shell being poked through from the INSIDE of a
		// garment's rear wall seen through an intentional opening (V-neck, armhole, cuff, skirt hem).
		// Output: OutFaceNormals[Idx] = nearest triangle's unflipped outward geometric normal (ZeroVector if background).
		static bool DoesComponentUseAnyTwoSidedMaterial(const UPrimitiveComponent* Comp)
		{
			if (!Comp) return false;
			const int32 NumMats = Comp->GetNumMaterials();
			for (int32 i = 0; i < NumMats; ++i)
			{
				if (const UMaterialInterface* Mat = Comp->GetMaterial(i); Mat && Mat->IsTwoSided())
				{
					return true;
				}
			}
			return false;
		}

		static bool HasValidSupportedMeshAsset(const UPrimitiveComponent* Prim)
		{
			if (const USkinnedMeshComponent* Skinned = Cast<USkinnedMeshComponent>(Prim))
			{
				return Skinned->GetSkinnedAsset() != nullptr;
			}
			if (const UInstancedStaticMeshComponent* ISM = Cast<UInstancedStaticMeshComponent>(Prim))
			{
				return ISM->GetStaticMesh() != nullptr && ISM->GetInstanceCount() > 0;
			}
			if (const UStaticMeshComponent* SM = Cast<UStaticMeshComponent>(Prim))
			{
				return SM->GetStaticMesh() != nullptr;
			}
			if (const UDynamicMeshComponent* Dyn = Cast<UDynamicMeshComponent>(Prim))
			{
				return Dyn->GetMesh() != nullptr && Dyn->GetMesh()->TriangleCount() > 0;
			}
#if ADO_WITH_GEOMETRY_COLLECTION
			if (const UGeometryCollectionComponent* GC = Cast<UGeometryCollectionComponent>(Prim))
			{
				return GC->GetRestCollection() != nullptr;
			}
#endif
			return false;
		}

		static void RasterizeUnflippedGeoNormalsOrtho(
			const FActualGpuMeshReadbackData* Mesh,
			const FVector& CamLoc,
			const FRotator& CamRot,
			float OrthoWidth,
			int32 Res,
			bool bAllowBackFaces,
			TArray<FVector3f>& OutFaceNormals,
			TArray<float>& OutBestDepth,
			const TArray<FLinearColor>* OptionalRefGpuDepth = nullptr)
		{
			const int32 TotalPx = Res * Res;
			OutFaceNormals.Init(FVector3f::ZeroVector, TotalPx);
			OutBestDepth.Init(1.0e8f, TotalPx);
			if (!Mesh || Mesh->WorldPositions.Num() == 0 || Mesh->Indices.Num() < 3 || Res <= 0)
			{
				return;
			}

			const FRotationMatrix CamBasis(CamRot);
			const FVector CamFwd = CamBasis.GetScaledAxis(EAxis::X);
			const FVector CamRight = CamBasis.GetScaledAxis(EAxis::Y);
			const FVector CamUp = CamBasis.GetScaledAxis(EAxis::Z);
			const double HalfOrtho = FMath::Max(static_cast<double>(OrthoWidth) * 0.5, 1.0e-4);
			const double MaxCoord = static_cast<double>(Res - 1);

			for (int32 t = 0; t + 2 < Mesh->Indices.Num(); t += 3)
			{
				const int32 I0 = static_cast<int32>(Mesh->Indices[t]);
				const int32 I1 = static_cast<int32>(Mesh->Indices[t + 1]);
				const int32 I2 = static_cast<int32>(Mesh->Indices[t + 2]);
				if (!Mesh->WorldPositions.IsValidIndex(I0) || !Mesh->WorldPositions.IsValidIndex(I1) || !Mesh->WorldPositions.IsValidIndex(I2)) continue;
				if ((Mesh->ValidSectionVertexMask.IsValidIndex(I0) && !Mesh->ValidSectionVertexMask[I0]) ||
					(Mesh->ValidSectionVertexMask.IsValidIndex(I1) && !Mesh->ValidSectionVertexMask[I1]) ||
					(Mesh->ValidSectionVertexMask.IsValidIndex(I2) && !Mesh->ValidSectionVertexMask[I2])) continue;

				const FVector& P0 = Mesh->WorldPositions[I0];
				const FVector& P1 = Mesh->WorldPositions[I1];
				const FVector& P2 = Mesh->WorldPositions[I2];
				if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN()) continue;

				// UE left-handed CW outward geometric normal (never flipped by TwoSidedSign!)
				FVector GeoN = FVector::CrossProduct(P2 - P0, P1 - P0);
				if (!GeoN.Normalize()) continue;
				// Match hardware backface culling for single-sided meshes so culled inverted flaps never occlude front walls
				if (!bAllowBackFaces && FVector::DotProduct(GeoN, -CamFwd) <= 0.0) continue;
				// Align with authored/readback vertex normals only if winding was inverted on import
				if (Mesh->WorldNormals.IsValidIndex(I0) && Mesh->WorldNormals.IsValidIndex(I1) && Mesh->WorldNormals.IsValidIndex(I2))
				{
					const FVector AvgVN = Mesh->WorldNormals[I0] + Mesh->WorldNormals[I1] + Mesh->WorldNormals[I2];
					if (!AvgVN.ContainsNaN() && FVector::DotProduct(GeoN, AvgVN) < 0.0)
					{
						GeoN = -GeoN;
					}
				}
				const FVector3f GeoN3f(GeoN);

				auto ProjectVert = [&](const FVector& P, double& OutX, double& OutY, double& OutD) -> bool
				{
					const FVector Rel = P - CamLoc;
					OutD = FVector::DotProduct(Rel, CamFwd);
					if (!FMath::IsFinite(OutD) || OutD <= 0.5) return false;
					const double UNdc = FVector::DotProduct(Rel, CamRight) / HalfOrtho;
					const double VNdc = FVector::DotProduct(Rel, CamUp) / HalfOrtho;
					OutX = (UNdc * 0.5 + 0.5) * static_cast<double>(Res) - 0.5;
					OutY = (0.5 - VNdc * 0.5) * static_cast<double>(Res) - 0.5;
					return FMath::IsFinite(OutX) && FMath::IsFinite(OutY);
				};

				double X0, Y0, D0, X1, Y1, D1, X2, Y2, D2;
				if (!ProjectVert(P0, X0, Y0, D0) || !ProjectVert(P1, X1, Y1, D1) || !ProjectVert(P2, X2, Y2, D2)) continue;

				const double Area = (X1 - X0) * (Y2 - Y0) - (Y1 - Y0) * (X2 - X0);
				if (!FMath::IsFinite(Area) || FMath::Abs(Area) < 1.0e-5) continue;
				const double InvArea = 1.0 / Area;

				const double MinXd = FMath::Min3(X0, X1, X2);
				const double MaxXd = FMath::Max3(X0, X1, X2);
				const double MinYd = FMath::Min3(Y0, Y1, Y2);
				const double MaxYd = FMath::Max3(Y0, Y1, Y2);
				if (MaxXd < 0.0 || MinXd > MaxCoord || MaxYd < 0.0 || MinYd > MaxCoord) continue;

				const int32 MinX = FMath::FloorToInt32(FMath::Clamp(MinXd, 0.0, MaxCoord));
				const int32 MaxX = FMath::CeilToInt32(FMath::Clamp(MaxXd, 0.0, MaxCoord));
				const int32 MinY = FMath::FloorToInt32(FMath::Clamp(MinYd, 0.0, MaxCoord));
				const int32 MaxY = FMath::CeilToInt32(FMath::Clamp(MaxYd, 0.0, MaxCoord));

				for (int32 Py = MinY; Py <= MaxY; ++Py)
				{
					for (int32 Px = MinX; Px <= MaxX; ++Px)
					{
						const double W0 = ((X1 - Px) * (Y2 - Py) - (Y1 - Py) * (X2 - Px)) * InvArea;
						const double W1 = ((X2 - Px) * (Y0 - Py) - (Y2 - Py) * (X0 - Px)) * InvArea;
						const double W2 = 1.0 - W0 - W1;
						if (W0 < -1.0e-4 || W1 < -1.0e-4 || W2 < -1.0e-4) continue;
						const float DepthCm = static_cast<float>(W0 * D0 + W1 * D1 + W2 * D2);
						if (!FMath::IsFinite(DepthCm) || DepthCm <= 0.5f) continue;
						const int32 PIdx = Py * Res + Px;
						// Depth-peel past alpha-masked-out front triangles on two-sided BLEND_Masked garments
						// so we sample the exact triangle actually rendered by the GPU at OutD.
						if (OptionalRefGpuDepth && OptionalRefGpuDepth->IsValidIndex(PIdx))
						{
							const float RefD = (*OptionalRefGpuDepth)[PIdx].R;
							if (FMath::IsFinite(RefD) && RefD > 0.5f && DepthCm < RefD - 0.5f)
							{
								continue;
							}
						}
						if (DepthCm < OutBestDepth[PIdx])
						{
							OutBestDepth[PIdx] = DepthCm;
							OutFaceNormals[PIdx] = GeoN3f;
						}
					}
				}
			}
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
		if (!IsValid(TargetActor))
		{
			Report.SummaryLog = TEXT("[AgentDataOptics — MultiComponent] Failed: TargetActor is null or invalid.");
			return Report;
		}

		FGCObjectScopeGuard ActorGuard(TargetActor);
		TWeakObjectPtr<AActor> WeakTargetActor(TargetActor);
		Report.ActorName = TargetActor->GetName();

		const int32 SafeRes = FMath::Clamp(Resolution, 128, 1024);
		const float SafeMaxSearchCm = FMath::Clamp(MaxLayerSearchDepthCm, 3.5f, 80.0f);
		const float SafeHoverThresholdMm = FMath::Clamp(HoverAlertThresholdMm, 4.0f, 150.0f);

		auto FormatCompLabel = [WeakTargetActor](const UPrimitiveComponent* Prim) -> FString
		{
			if (!IsValid(Prim)) return FString();
			return (Prim->GetOwner() && Prim->GetOwner() != WeakTargetActor.Get())
				? FString::Printf(TEXT("%s.%s"), *Prim->GetOwner()->GetName(), *Prim->GetName())
				: Prim->GetName();
		};

		TArray<UPrimitiveComponent*> VisibleComps;
		TArray<TWeakObjectPtr<UPrimitiveComponent>> WeakVisibleComps;
		TArray<UPrimitiveComponent*> FallbackCheckComps;
		TArray<TWeakObjectPtr<UPrimitiveComponent>> WeakFallbackCheckComps;
		TArray<TUniquePtr<FGCObjectScopeGuard>> ExtraObjectGuards;
		TSet<UObject*> PinnedObjects;
		PinnedObjects.Add(TargetActor);
		TArray<UPrimitiveComponent*> AllPrims;
		CollectActorHierarchyPrimitiveComponents(TargetActor, AllPrims, /*bIncludeAttachedChildActors=*/true);
		for (UPrimitiveComponent* Prim : AllPrims)
		{
			if (!IsValid(Prim) || !Prim->IsRegistered() || !static_cast<const USceneComponent*>(Prim)->IsVisible()) continue;
			if (Prim->bHiddenInSceneCapture || !Prim->bRenderInMainPass) continue;
			if (Prim->ComponentHasTag(TEXT("ADO_Ignore")) || Prim->ComponentHasTag(TEXT("PP_Internal_IKRetargetSource"))) continue;
			if (MultiComponentInternal::IsIsmPoolManagedComponent(Prim)) continue;
			bool bSupported = MultiComponentInternal::HasValidSupportedMeshAsset(Prim);
			if (bSupported)
			{
				VisibleComps.Add(Prim);
				WeakVisibleComps.Add(Prim);
				if (!PinnedObjects.Contains(Prim))
				{
					PinnedObjects.Add(Prim);
					ExtraObjectGuards.Add(MakeUnique<FGCObjectScopeGuard>(Prim));
				}
				if (AActor* PrimOwner = Prim->GetOwner(); IsValid(PrimOwner) && !PinnedObjects.Contains(PrimOwner))
				{
					PinnedObjects.Add(PrimOwner);
					ExtraObjectGuards.Add(MakeUnique<FGCObjectScopeGuard>(PrimOwner));
				}
			}
			// Whole-actor fallback material scan includes UGroomComponent and solid surface UMeshComponents,
			// excluding non-surface subclasses (UHeterogeneousVolumeComponent, UWidgetComponent, UCableComponent)
			// and empty/unassigned mesh components that render nothing.
			const UClass* NativeGroomCls = FindFirstObject<UClass>(TEXT("GroomComponent"), EFindFirstObjectOptions::NativeFirst);
			const bool bIsGroomComp = (NativeGroomCls && Prim->IsA(NativeGroomCls)) ||
				Prim->GetClass()->GetName().Contains(TEXT("GroomComponent"));
			bool bIsEmptySupportedMeshType =
				(Cast<UStaticMeshComponent>(Prim) != nullptr) ||
				(Cast<USkinnedMeshComponent>(Prim) != nullptr) ||
				(Cast<UDynamicMeshComponent>(Prim) != nullptr);
#if ADO_WITH_GEOMETRY_COLLECTION
			bIsEmptySupportedMeshType = bIsEmptySupportedMeshType || (Cast<UGeometryCollectionComponent>(Prim) != nullptr);
#endif
			const bool bIsOtherValidMeshComp = !MultiComponentInternal::IsNonSurfaceMeshComponent(Prim) &&
				(Cast<UMeshComponent>(Prim) != nullptr) &&
				!bIsEmptySupportedMeshType;
			const bool bCheckFallbackMat = bSupported || bIsGroomComp || bIsOtherValidMeshComp;
			if (bCheckFallbackMat)
			{
				FallbackCheckComps.Add(Prim);
				WeakFallbackCheckComps.Add(Prim);
				if (!PinnedObjects.Contains(Prim))
				{
					PinnedObjects.Add(Prim);
					ExtraObjectGuards.Add(MakeUnique<FGCObjectScopeGuard>(Prim));
				}
				if (AActor* PrimOwner = Prim->GetOwner(); IsValid(PrimOwner) && !PinnedObjects.Contains(PrimOwner))
				{
					PinnedObjects.Add(PrimOwner);
					ExtraObjectGuards.Add(MakeUnique<FGCObjectScopeGuard>(PrimOwner));
				}
				if (CheckComponentHasFallbackOrInvalidMaterial(Prim))
				{
					const FString CompLabel = FormatCompLabel(Prim);
					if (!Report.FallbackMaterialComponentNames.Contains(CompLabel))
					{
						Report.FallbackMaterialComponentNames.Add(CompLabel);
						++Report.FallbackMaterialComponentCount;
					}
				}
			}
		}

		Report.VisibleComponentCount = VisibleComps.Num();
		if (VisibleComps.Num() < 2)
		{
			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — MultiComponent] %s: Found %d visible mesh component(s); need >= 2 for layer/seam analysis."),
				*Report.ActorName, VisibleComps.Num());
			return Report;
		}

		FCaptureSession Session(TargetActor->GetWorld(), SafeRes);
		Report.bUsedHardwareRhi = Session.HasHardwareRhi();
		Session.PrepareFrameForComponents(FallbackCheckComps);
		// Prune any components invalidated during shader/asset compilation before continuing
		VisibleComps.Reset(WeakVisibleComps.Num());
		for (const TWeakObjectPtr<UPrimitiveComponent>& W : WeakVisibleComps)
		{
			if (UPrimitiveComponent* P = W.Get(); IsValid(P))
			{
				VisibleComps.Add(P);
			}
		}
		auto BuildLiveVisibleComps = [&VisibleComps]() -> TArray<UPrimitiveComponent*>
		{
			TArray<UPrimitiveComponent*> Live;
			Live.Reserve(VisibleComps.Num());
			for (UPrimitiveComponent* P : VisibleComps)
			{
				if (IsValid(P)) Live.Add(P);
			}
			return Live;
		};
		if (VisibleComps.Num() < 2)
		{
			Report.SummaryLog = TEXT("[AgentDataOptics — MultiComponent] Failed: components became invalid during frame preparation.");
			return Report;
		}
		if (Session.HasHardwareRhi())
		{
			for (const TWeakObjectPtr<UPrimitiveComponent>& WPrim : WeakFallbackCheckComps)
			{
				UPrimitiveComponent* Prim = WPrim.Get();
				if (!IsValid(Prim)) continue;
				if (CheckComponentHasFallbackOrInvalidMaterial(Prim, /*bVerifyRuntimeShaderMap=*/true))
				{
					const FString CompLabel = FormatCompLabel(Prim);
					if (!Report.FallbackMaterialComponentNames.Contains(CompLabel))
					{
						Report.FallbackMaterialComponentNames.Add(CompLabel);
						++Report.FallbackMaterialComponentCount;
					}
				}
			}
		}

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
				if (VisibleComps[i]->Bounds.SphereRadius > UE_SMALL_NUMBER && !VisibleComps[i]->Bounds.ContainsNaN())
				{
					const FBox FallbackBox = VisibleComps[i]->Bounds.GetBox();
					if (FallbackBox.IsValid && !FallbackBox.Min.ContainsNaN() && !FallbackBox.Max.ContainsNaN())
					{
						CompBounds[i] = FallbackBox;
						CombinedBounds += FallbackBox;
					}
				}
			}
		}

		if (!CombinedBounds.IsValid)
		{
			Report.SummaryLog = TEXT("[AgentDataOptics — MultiComponent] Failed: Combined actor bounds invalid.");
			return Report;
		}

		// Determine canonical horizontal anatomical front & lateral axes with negative-scale handedness parity
		auto ComputeHorizHandedness = [](const FTransform& Xf) -> double
		{
			const double DetSign = (Xf.GetDeterminant() < 0.0) ? -1.0 : 1.0;
			const double UpSign = (Xf.TransformVector(FVector::UpVector).Z < 0.0) ? -1.0 : 1.0;
			return DetSign * UpSign;
		};
		auto ResolveHorizontalBasis = [&ComputeHorizHandedness](const FTransform& Xf, FVector& OutSide, FVector& OutFront)
		{
			const double Handedness = ComputeHorizHandedness(Xf);
			FVector Lat = Xf.TransformVector(FVector::ForwardVector);
			Lat.Z = 0.0;
			if (!Lat.Normalize())
			{
				FVector Fwd = Xf.TransformVector(FVector::RightVector);
				Fwd.Z = 0.0;
				Lat = Fwd.Normalize() ? (FVector::CrossProduct(Fwd, FVector::UpVector) * Handedness).GetSafeNormal() : FVector::ForwardVector;
			}
			OutSide = Lat;
			OutFront = (FVector::CrossProduct(FVector::UpVector, OutSide) * Handedness).GetSafeNormal();
			if (OutFront.IsNearlyZero()) OutFront = FVector::RightVector;
		};
		FVector CanonicalSideDir = FVector::ForwardVector;
		FVector CanonicalFrontDir = FVector::RightVector;
		ResolveHorizontalBasis(TargetActor->GetActorTransform(), CanonicalSideDir, CanonicalFrontDir);
		bool bResolvedFallbackSkel = false;
		for (UPrimitiveComponent* Comp : VisibleComps)
		{
			if (const USkinnedMeshComponent* SkelC = Cast<USkinnedMeshComponent>(Comp))
			{
				const FTransform SkelXf = SkelC->GetComponentTransform();
				const double SkelHandedness = ComputeHorizHandedness(SkelXf);
				FHumanoidSkeletonLandmarks Landmarks;
				ResolveHumanoidSkeletonLandmarks(SkelC, Landmarks, /*bAllowRefPoseFallback=*/true);
				if (Landmarks.bHasClavicles || Landmarks.bHasUpperArms)
				{
					FVector Lat = Landmarks.bHasClavicles
						? (Landmarks.ClavicleLLoc - Landmarks.ClavicleRLoc)
						: (Landmarks.UpperArmLLoc - Landmarks.UpperArmRLoc);
					Lat.Z = 0.0;
					if (Lat.Normalize())
					{
						CanonicalSideDir = Lat;
						CanonicalFrontDir = (FVector::CrossProduct(FVector::UpVector, CanonicalSideDir) * SkelHandedness).GetSafeNormal();
						break;
					}
				}
				if (!bResolvedFallbackSkel)
				{
					ResolveHorizontalBasis(SkelXf, CanonicalSideDir, CanonicalFrontDir);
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
		TArray<bool> CompIsPurelyTranslucent;
		CompIsPurelyTranslucent.SetNum(VisibleComps.Num());
		TArray<bool> CompIsDitheredMasked;
		CompIsDitheredMasked.Init(false, VisibleComps.Num());
		TArray<bool> CompIsTwoSided;
		CompIsTwoSided.Init(false, VisibleComps.Num());
		TArray<const FActualGpuMeshReadbackData*> PurelyTranslucentGeoms;
		for (int32 i = 0; i < VisibleComps.Num(); ++i)
		{
			LayerRanks[i] = ClassifyComponentLayerRank(VisibleComps[i]);
			CompIsPurelyTranslucent[i] = MultiComponentInternal::IsComponentPurelyTranslucentMaterial(VisibleComps[i]);
			CompIsDitheredMasked[i] = ComponentUsesDitheredMaskedOpacity(VisibleComps[i]);
			CompIsTwoSided[i] = MultiComponentInternal::DoesComponentUseAnyTwoSidedMaterial(VisibleComps[i]);
			if (CompIsDitheredMasked[i])
			{
				++Report.DitheredMaskedComponentCount;
			}
			if (CompIsPurelyTranslucent[i] && CompGeoms[i] != nullptr && CompGeoms[i]->Indices.Num() >= 3)
			{
				PurelyTranslucentGeoms.Add(CompGeoms[i]);
			}
		}

		// Precompute distal upper-limb vertex masks (forearm/wrist/hand/fingers) on rank-0 skin components and
		// 3D Body<->Garment extremity triangle intersections so bare hands resting cleanly in front of skirts
		// never trigger false poke-through pixels while actual 3D limb-hooking intersections fail closed.
		struct FDistalExtremitySpatialIndex
		{
			bool bHasDistalVerts = false;
			FVector Origin = FVector::ZeroVector;
			double CellCm = 4.0;
			TSet<FInt64Vector> DistalCells;
		};
		TArray<FDistalExtremitySpatialIndex> CompDistalExtremity;
		CompDistalExtremity.SetNum(VisibleComps.Num());
		TArray<TBitArray<>> CompDistalVertMask;
		CompDistalVertMask.SetNum(VisibleComps.Num());

		auto IsDistalUpperLimbBoneName = [](const FName& BoneName) -> bool
		{
			const FString Raw = BoneName.ToString();
			FString CurTok;
			auto MatchesDistalToken = [](const FString& Tok) -> bool
			{
				if (Tok.IsEmpty()) return false;
				if (Tok == TEXT("ring") || Tok == TEXT("ringfinger")) return true; // Exact finger token (never "spring" or "earring"!)
				return Tok.StartsWith(TEXT("lowerarm")) || Tok.StartsWith(TEXT("forearm")) ||
					Tok.StartsWith(TEXT("wrist")) || Tok.StartsWith(TEXT("hand")) ||
					Tok.StartsWith(TEXT("thumb")) || Tok.StartsWith(TEXT("index")) ||
					Tok.StartsWith(TEXT("middle")) || Tok.StartsWith(TEXT("pinky")) ||
					Tok.StartsWith(TEXT("finger")) || Tok.StartsWith(TEXT("metacarpal"));
			};
			for (int32 ci = 0; ci <= Raw.Len(); ++ci)
			{
				const TCHAR Ch = (ci < Raw.Len()) ? Raw[ci] : TEXT('\0');
				const bool bCamelSplit = FChar::IsAlpha(Ch) && FChar::IsUpper(Ch) &&
					!CurTok.IsEmpty() && ci > 0 && FChar::IsLower(Raw[ci - 1]);
				if (bCamelSplit)
				{
					if (MatchesDistalToken(CurTok)) return true;
					CurTok.Reset();
				}
				if (FChar::IsAlpha(Ch))
				{
					CurTok.AppendChar(FChar::ToLower(Ch));
				}
				else if (!CurTok.IsEmpty())
				{
					if (MatchesDistalToken(CurTok)) return true;
					CurTok.Reset();
				}
			}
			return false;
		};

		for (int32 i = 0; i < VisibleComps.Num(); ++i)
		{
			if (LayerRanks[i] != 0 || !CompGeoms[i] || CompGeoms[i]->WorldPositions.IsEmpty()) continue;
			const FActualGpuMeshReadbackData& BG = *CompGeoms[i];
			const int32 NumV = BG.WorldPositions.Num();
			CompDistalVertMask[i].Init(false, NumV);

			bool bTaggedFromSkinWeights = false;
			if (USkinnedMeshComponent* SkComp = Cast<USkinnedMeshComponent>(VisibleComps[i]))
			{
				const USkinnedAsset* SkAsset = SkComp->GetSkinnedAsset();
				const FSkeletalMeshRenderData* RD = SkComp->GetSkeletalMeshRenderData();
				if (SkAsset && RD && RD->LODRenderData.IsValidIndex(BG.ActiveLOD) && BG.bVerticesInRenderOrder)
				{
					const FReferenceSkeleton& RefSkel = SkAsset->GetRefSkeleton();
					const FSkeletalMeshLODRenderData& LodRD = RD->LODRenderData[BG.ActiveLOD];
					const FSkinWeightVertexBuffer* SW = SkComp->GetSkinWeightBuffer(BG.ActiveLOD);
					if (SW && IsSkinWeightsCPUAccessible(SW, static_cast<uint32>(NumV)) && static_cast<int32>(LodRD.StaticVertexBuffers.PositionVertexBuffer.GetNumVertices()) == NumV)
					{
						TBitArray<> BoneIsDistal(false, RefSkel.GetNum());
						bool bAnyDistalBone = false;
						for (int32 b = 0; b < RefSkel.GetNum(); ++b)
						{
							if (IsDistalUpperLimbBoneName(RefSkel.GetBoneName(b)))
							{
								BoneIsDistal[b] = true;
								bAnyDistalBone = true;
							}
						}
						if (bAnyDistalBone)
						{
							bTaggedFromSkinWeights = true;
							const int32 MaxInf = static_cast<int32>(SW->GetMaxBoneInfluences());
							for (const FSkelMeshRenderSection& Sec : LodRD.RenderSections)
							{
								if (Sec.bDisabled) continue;
								const uint32 EndV = FMath::Min<uint32>(Sec.BaseVertexIndex + Sec.NumVertices, static_cast<uint32>(NumV));
								for (uint32 v = Sec.BaseVertexIndex; v < EndV; ++v)
								{
									uint32 DistalWeightSum = 0;
									for (int32 inf = 0; inf < MaxInf; ++inf)
									{
										const uint16 W = SW->GetBoneWeight(v, inf);
										if (W == 0) continue;
										const uint32 LocB = SW->GetBoneIndex(v, inf);
										if (Sec.BoneMap.IsValidIndex(static_cast<int32>(LocB)))
										{
											const int32 RefB = Sec.BoneMap[LocB];
											if (BoneIsDistal.IsValidIndex(RefB) && BoneIsDistal[RefB])
											{
												DistalWeightSum += W;
											}
										}
									}
									if (DistalWeightSum >= 32768u) // >= 50% skin weight on forearm/wrist/hand/fingers
									{
										CompDistalVertMask[i][static_cast<int32>(v)] = true;
									}
								}
							}
						}
					}
				}
			}

			if (!bTaggedFromSkinWeights && CompBounds[i].IsValid)
			{
				// Geometric fallback for static/unweighted character mannequins: lateral outer arm extremities beyond torso core
				const FVector BCenter = CompBounds[i].GetCenter();
				const double HalfLat = FMath::Max(FMath::Abs(FVector::DotProduct(CompBounds[i].GetExtent(), CanonicalSideDir)), 10.0);
				const double MinArmZ = CompBounds[i].Min.Z + CompBounds[i].GetSize().Z * 0.34;
				const double MaxArmZ = CompBounds[i].Min.Z + CompBounds[i].GetSize().Z * 0.72;
				for (int32 v = 0; v < NumV; ++v)
				{
					if (BG.ValidSectionVertexMask.IsValidIndex(v) && !BG.ValidSectionVertexMask[v]) continue;
					const FVector& P = BG.WorldPositions[v];
					const double LatAbs = FMath::Abs(FVector::DotProduct(P - BCenter, CanonicalSideDir));
					if (P.Z >= MinArmZ && P.Z <= MaxArmZ && LatAbs >= HalfLat * 0.58)
					{
						CompDistalVertMask[i][v] = true;
					}
				}
			}

			FDistalExtremitySpatialIndex& ExtIdx = CompDistalExtremity[i];
			auto IsFiniteReasonableVec = [](const FVector& V) -> bool
			{
				return FMath::IsFinite(V.X) && FMath::IsFinite(V.Y) && FMath::IsFinite(V.Z) && V.GetAbsMax() < 1.0e8;
			};
			ExtIdx.Origin = Center;
			for (int32 v = 0; v < NumV; ++v)
			{
				if (!CompDistalVertMask[i][v]) continue;
				if (BG.ValidSectionVertexMask.IsValidIndex(v) && !BG.ValidSectionVertexMask[v]) continue;
				const FVector& P = BG.WorldPositions[v];
				if (!IsFiniteReasonableVec(P)) continue;
				ExtIdx.bHasDistalVerts = true;
				const FInt64Vector BaseCell(
					FMath::FloorToInt64((P.X - ExtIdx.Origin.X) / ExtIdx.CellCm),
					FMath::FloorToInt64((P.Y - ExtIdx.Origin.Y) / ExtIdx.CellCm),
					FMath::FloorToInt64((P.Z - ExtIdx.Origin.Z) / ExtIdx.CellCm));
				ExtIdx.DistalCells.Add(BaseCell);
			}
		}

		// Cache 3D extremity-vs-garment triangle intersection locations per (InnerIdx, OuterIdx) pair.
		TMap<TPair<int32, int32>, TArray<FVector>> PairExtremity3DHooks;
		auto GetOrComputeExtremityHooks = [&](int32 InnerIdx, int32 OuterIdx) -> const TArray<FVector>&
		{
			const TPair<int32, int32> Key(InnerIdx, OuterIdx);
			if (const TArray<FVector>* Existing = PairExtremity3DHooks.Find(Key))
			{
				return *Existing;
			}
			TArray<FVector>& Hooks = PairExtremity3DHooks.Add(Key);
			if (!CompDistalExtremity.IsValidIndex(InnerIdx) || !CompDistalExtremity[InnerIdx].bHasDistalVerts ||
				!CompGeoms[InnerIdx] || !CompGeoms[OuterIdx])
			{
				return Hooks;
			}
			const FActualGpuMeshReadbackData& InG = *CompGeoms[InnerIdx];
			const FActualGpuMeshReadbackData& OutG = *CompGeoms[OuterIdx];
			const TBitArray<>& DistalMask = CompDistalVertMask[InnerIdx];
			auto IsFiniteReasonableVec = [](const FVector& V) -> bool
			{
				return FMath::IsFinite(V.X) && FMath::IsFinite(V.Y) && FMath::IsFinite(V.Z) && V.GetAbsMax() < 1.0e8;
			};

			struct FSmallTri { FVector P0, P1, P2; FBox Box; };
			TArray<FSmallTri> LimbTris;
			FBox LimbUnionBox(ForceInit);
			for (int32 t = 0; t + 2 < InG.Indices.Num(); t += 3)
			{
				const int32 I0 = static_cast<int32>(InG.Indices[t]);
				const int32 I1 = static_cast<int32>(InG.Indices[t + 1]);
				const int32 I2 = static_cast<int32>(InG.Indices[t + 2]);
				if (!DistalMask.IsValidIndex(I0) || !DistalMask.IsValidIndex(I1) || !DistalMask.IsValidIndex(I2)) continue;
				if ((InG.ValidSectionVertexMask.IsValidIndex(I0) && !InG.ValidSectionVertexMask[I0]) ||
					(InG.ValidSectionVertexMask.IsValidIndex(I1) && !InG.ValidSectionVertexMask[I1]) ||
					(InG.ValidSectionVertexMask.IsValidIndex(I2) && !InG.ValidSectionVertexMask[I2])) continue;
				if (!DistalMask[I0] && !DistalMask[I1] && !DistalMask[I2]) continue;
				const FVector& A = InG.WorldPositions[I0];
				const FVector& B = InG.WorldPositions[I1];
				const FVector& C = InG.WorldPositions[I2];
				if (!IsFiniteReasonableVec(A) || !IsFiniteReasonableVec(B) || !IsFiniteReasonableVec(C)) continue;
				const FBox TB(A.ComponentMin(B).ComponentMin(C), A.ComponentMax(B).ComponentMax(C));
				LimbTris.Add({ A, B, C, TB });
				LimbUnionBox += TB;
			}
			if (LimbTris.IsEmpty() || !LimbUnionBox.IsValid) return Hooks;

			const double HookCellCm = FMath::Max(4.0, LimbUnionBox.GetSize().GetMax() / 12.0);
			if (!FMath::IsFinite(HookCellCm) || HookCellCm < 4.0) return Hooks;
			constexpr int64 MaxGridCellsPerTri = 216;
			auto FitsInGridCellBudget = [](int64 MinX, int64 MaxX, int64 MinY, int64 MaxY, int64 MinZ, int64 MaxZ) -> bool
			{
				return MaxX >= MinX && MaxY >= MinY && MaxZ >= MinZ &&
					(MaxX - MinX) < MaxGridCellsPerTri &&
					(MaxY - MinY) < MaxGridCellsPerTri &&
					(MaxZ - MinZ) < MaxGridCellsPerTri &&
					(MaxX - MinX + 1) * (MaxY - MinY + 1) * (MaxZ - MinZ + 1) <= MaxGridCellsPerTri;
			};
			const FBox QueryBox = LimbUnionBox.ExpandBy(0.5);
			TMap<FInt64Vector, TArray<int32>> LimbGrid;
			TArray<int32> OversizedLimbTris;
			for (int32 li = 0; li < LimbTris.Num(); ++li)
			{
				const FBox& B = LimbTris[li].Box;
				const int64 MinX = FMath::FloorToInt64((B.Min.X - Center.X) / HookCellCm);
				const int64 MaxX = FMath::FloorToInt64((B.Max.X - Center.X) / HookCellCm);
				const int64 MinY = FMath::FloorToInt64((B.Min.Y - Center.Y) / HookCellCm);
				const int64 MaxY = FMath::FloorToInt64((B.Max.Y - Center.Y) / HookCellCm);
				const int64 MinZ = FMath::FloorToInt64((B.Min.Z - Center.Z) / HookCellCm);
				const int64 MaxZ = FMath::FloorToInt64((B.Max.Z - Center.Z) / HookCellCm);
				if (FitsInGridCellBudget(MinX, MaxX, MinY, MaxY, MinZ, MaxZ))
				{
					for (int64 cz = MinZ; cz <= MaxZ; ++cz)
						for (int64 cy = MinY; cy <= MaxY; ++cy)
							for (int64 cx = MinX; cx <= MaxX; ++cx)
								LimbGrid.FindOrAdd(FInt64Vector(cx, cy, cz)).Add(li);
				}
				else
				{
					OversizedLimbTris.Add(li);
				}
			}

			auto TestOuterVsLimbTri = [](const FVector& GA, const FVector& GB, const FVector& GC, const FBox& GBx, const FSmallTri& LT, FVector& OutHit) -> bool
			{
				if (!LT.Box.Intersect(GBx)) return false;
				FVector HitN;
				return FMath::SegmentTriangleIntersection(LT.P0, LT.P1, GA, GB, GC, OutHit, HitN) ||
					FMath::SegmentTriangleIntersection(LT.P1, LT.P2, GA, GB, GC, OutHit, HitN) ||
					FMath::SegmentTriangleIntersection(LT.P2, LT.P0, GA, GB, GC, OutHit, HitN) ||
					FMath::SegmentTriangleIntersection(GA, GB, LT.P0, LT.P1, LT.P2, OutHit, HitN) ||
					FMath::SegmentTriangleIntersection(GB, GC, LT.P0, LT.P1, LT.P2, OutHit, HitN) ||
					FMath::SegmentTriangleIntersection(GC, GA, LT.P0, LT.P1, LT.P2, OutHit, HitN);
			};

			for (int32 ot = 0; ot + 2 < OutG.Indices.Num(); ot += 3)
			{
				const int32 O0 = static_cast<int32>(OutG.Indices[ot]);
				const int32 O1 = static_cast<int32>(OutG.Indices[ot + 1]);
				const int32 O2 = static_cast<int32>(OutG.Indices[ot + 2]);
				if (!OutG.WorldPositions.IsValidIndex(O0) || !OutG.WorldPositions.IsValidIndex(O1) || !OutG.WorldPositions.IsValidIndex(O2)) continue;
				if ((OutG.ValidSectionVertexMask.IsValidIndex(O0) && !OutG.ValidSectionVertexMask[O0]) ||
					(OutG.ValidSectionVertexMask.IsValidIndex(O1) && !OutG.ValidSectionVertexMask[O1]) ||
					(OutG.ValidSectionVertexMask.IsValidIndex(O2) && !OutG.ValidSectionVertexMask[O2])) continue;
				const FVector& GA = OutG.WorldPositions[O0];
				const FVector& GB = OutG.WorldPositions[O1];
				const FVector& GC = OutG.WorldPositions[O2];
				if (!IsFiniteReasonableVec(GA) || !IsFiniteReasonableVec(GB) || !IsFiniteReasonableVec(GC)) continue;
				const FBox GBx(GA.ComponentMin(GB).ComponentMin(GC), GA.ComponentMax(GB).ComponentMax(GC));
				if (!QueryBox.Intersect(GBx)) continue;

				bool bRecordedForOuterTri = false;
				for (int32 li : OversizedLimbTris)
				{
					FVector HitPt;
					if (TestOuterVsLimbTri(GA, GB, GC, GBx, LimbTris[li], HitPt))
					{
						Hooks.Add(HitPt);
						bRecordedForOuterTri = true;
						break;
					}
				}
				if (bRecordedForOuterTri) continue;

				const FBox ClippedBox = GBx.Overlap(QueryBox);
				const int64 MinX = FMath::FloorToInt64((ClippedBox.Min.X - Center.X) / HookCellCm);
				const int64 MaxX = FMath::FloorToInt64((ClippedBox.Max.X - Center.X) / HookCellCm);
				const int64 MinY = FMath::FloorToInt64((ClippedBox.Min.Y - Center.Y) / HookCellCm);
				const int64 MaxY = FMath::FloorToInt64((ClippedBox.Max.Y - Center.Y) / HookCellCm);
				const int64 MinZ = FMath::FloorToInt64((ClippedBox.Min.Z - Center.Z) / HookCellCm);
				const int64 MaxZ = FMath::FloorToInt64((ClippedBox.Max.Z - Center.Z) / HookCellCm);
				if (!FitsInGridCellBudget(MinX, MaxX, MinY, MaxY, MinZ, MaxZ))
				{
					// Fallback linear AABB scan for huge outer triangles so zero intersections are ever skipped.
					for (int32 li = 0; li < LimbTris.Num(); ++li)
					{
						FVector HitPt;
						if (TestOuterVsLimbTri(GA, GB, GC, GBx, LimbTris[li], HitPt))
						{
							Hooks.Add(HitPt);
							break;
						}
					}
					continue;
				}

				for (int64 cz = MinZ; cz <= MaxZ && !bRecordedForOuterTri; ++cz)
				{
					for (int64 cy = MinY; cy <= MaxY && !bRecordedForOuterTri; ++cy)
					{
						for (int64 cx = MinX; cx <= MaxX && !bRecordedForOuterTri; ++cx)
						{
							const TArray<int32>* Bucket = LimbGrid.Find(FInt64Vector(cx, cy, cz));
							if (!Bucket) continue;
							for (int32 li : *Bucket)
							{
								FVector HitPt;
								if (TestOuterVsLimbTri(GA, GB, GC, GBx, LimbTris[li], HitPt))
								{
									Hooks.Add(HitPt);
									bRecordedForOuterTri = true;
									break;
								}
							}
						}
					}
				}
			}
			Report.ExtremityHookIntersectionCount += Hooks.Num();
			return Hooks;
		};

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
			const int32 TotalPx = SafeRes * SafeRes;
			const float MaxValidDepth = CamDist + MaxSpan * 2.0f;
			auto IsValidFgDepth = [MaxValidDepth](float D) -> bool
			{
				return FMath::IsFinite(D) && D > 0.5f && D < MaxValidDepth;
			};

			if (Session.HasHardwareRhi())
			{
				// Only capture composite CompAllAov on view 0; off-axis worst views are recaptured with BaseColor+HDR below!
				if (vIdx == 0)
				{
					Session.CaptureAovFrame(BuildLiveVisibleComps(), CamLoc, CamRot, /*bOrtho=*/true, OrthoWidth, /*bBase=*/true, /*bHdr=*/!OptionalDiagnosticStripPngPath.IsEmpty(), CompAllAov);
					MultiComponentInternal::MergeSoftwareTranslucentIntoCompositeAov(
						CompAllAov, PurelyTranslucentGeoms, CamLoc, CamRot, OrthoWidth, SafeRes, MaxValidDepth);
				}
				for (int32 c = 0; c < VisibleComps.Num(); ++c)
				{
					// UE 5.9 excludes translucent/sheer blend modes (e.g. BLEND_Translucent) from opaque SCS_SceneDepth /
					// G-Buffer passes! Only shunt purely translucent components upfront (so mixed opaque+translucent
					// components like MetaHuman Face with opaque skin + translucent tearline/saliva stay on hardware GPU
					// with full normal maps and hardware rasterization parity).
					bool bUseSoftwareForComp = CompIsPurelyTranslucent[c] && CompGeoms[c] != nullptr && CompGeoms[c]->Indices.Num() >= 3;
					if (!bUseSoftwareForComp)
					{
						if (!IsValid(VisibleComps[c])) continue;
						TArray<UPrimitiveComponent*> Single = { VisibleComps[c] };
						Session.CaptureAovFrame(Single, CamLoc, CamRot, /*bOrtho=*/true, OrthoWidth, /*bBase=*/false, /*bHdr=*/false, PerCompAov[c]);
						if (CompGeoms[c] && CompGeoms[c]->Indices.Num() >= 3 && PerCompAov[c].DepthPixels.Num() == TotalPx)
						{
							bool bAnyFg = false;
							for (int32 pi = 0; pi < TotalPx; ++pi)
							{
								if (IsValidFgDepth(PerCompAov[c].DepthPixels[pi].R))
								{
									bAnyFg = true;
									break;
								}
							}
							if (!bAnyFg)
							{
								bUseSoftwareForComp = true;
							}
							else if (CompIsDitheredMasked[c])
							{
								// Supplement screen-door DitherOpacityMask holes with continuous GPU VRAM triangle coverage
								// so deferred dithered-masked sheer garments never drop 50% of pixels as bogus skin poke-through!
								FAovFrame SoftCover;
								TArray<const FActualGpuMeshReadbackData*> SingleGeom = { CompGeoms[c] };
								FCaptureSession::SoftwareRasterizeAovFrame(SingleGeom, CamLoc, CamRot, /*bOrtho=*/true, OrthoWidth, SafeRes, SoftCover);
								if (SoftCover.DepthPixels.Num() == TotalPx && SoftCover.NormalPixels.Num() == TotalPx &&
									PerCompAov[c].NormalPixels.Num() == TotalPx)
								{
									// Snapshot unmodified GPU buffers before hole-filling so valid front-wall GPU depths are never overwritten
									// by sub-pixel software-raster differences, while genuine screen-door dither holes (sky fallthrough or >1.5 cm
									// rear-wall fallthrough confirmed by an adjacent front-layer GPU hit or opposite backface normal) are closed.
									const TArray<FLinearColor> OrigGpuDepth = PerCompAov[c].DepthPixels;
									const TArray<FLinearColor> OrigGpuNormal = PerCompAov[c].NormalPixels;
									for (int32 py = 0; py < SafeRes; ++py)
									{
										for (int32 px = 0; px < SafeRes; ++px)
										{
											const int32 pi = py * SafeRes + px;
											const float SoftD = SoftCover.DepthPixels[pi].R;
											if (!IsValidFgDepth(SoftD)) continue;

											const float GpuD = OrigGpuDepth[pi].R;
											const bool bGpuMissedAllLayers = !IsValidFgDepth(GpuD);

											int32 BestNeighborIdx = INDEX_NONE;
											float BestNeighborDiff = 0.45f;
											for (int32 dy = -2; dy <= 2; ++dy)
											{
												const int32 ny = py + dy;
												if (ny < 0 || ny >= SafeRes) continue;
												for (int32 dx = -2; dx <= 2; ++dx)
												{
													if (dx == 0 && dy == 0) continue;
													const int32 nx = px + dx;
													if (nx < 0 || nx >= SafeRes) continue;
													const int32 ni = ny * SafeRes + nx;
													const float ND = OrigGpuDepth[ni].R;
													const float SoftND = SoftCover.DepthPixels[ni].R;
													if (!IsValidFgDepth(ND) || !IsValidFgDepth(SoftND)) continue;
													// Compare neighbor ni's GPU depth against neighbor ni's OWN software front-wall depth (slope-invariant!).
													const float DiffToFront = FMath::Abs(ND - SoftND);
													if (DiffToFront < BestNeighborDiff)
													{
														BestNeighborDiff = DiffToFront;
														BestNeighborIdx = ni;
													}
												}
											}

											bool bFrontHoleFellToRearWall = false;
											if (!bGpuMissedAllLayers && (GpuD - SoftD) > 1.5f)
											{
												const FVector GpuN(OrigGpuNormal[pi].R, OrigGpuNormal[pi].G, OrigGpuNormal[pi].B);
												const FVector SoftN(SoftCover.NormalPixels[pi].R, SoftCover.NormalPixels[pi].G, SoftCover.NormalPixels[pi].B);
												const bool bHitOppositeRearWall = (!GpuN.IsNearlyZero() && !SoftN.IsNearlyZero() && FVector::DotProduct(GpuN, SoftN) < 0.25);
												const bool bNeighborConfirmsFrontLayer = (BestNeighborIdx != INDEX_NONE && (GpuD - SoftCover.DepthPixels[BestNeighborIdx].R) > 1.5f);
												bFrontHoleFellToRearWall = bHitOppositeRearWall || bNeighborConfirmsFrontLayer;
											}

											if (bGpuMissedAllLayers || bFrontHoleFellToRearWall)
											{
												if (BestNeighborIdx != INDEX_NONE)
												{
													// Evaluate depth at center pixel pi (SoftD) plus only the clamped local sub-mm GPU-vs-software bias at ni
													// so down-slope neighbor depth offsets never manufacture fake skin poke-through!
													const float LocalBias = FMath::Clamp(
														OrigGpuDepth[BestNeighborIdx].R - SoftCover.DepthPixels[BestNeighborIdx].R,
														-0.15f, 0.15f);
													PerCompAov[c].DepthPixels[pi] = FLinearColor(SoftD + LocalBias, 0.0f, 0.0f, 1.0f);
													PerCompAov[c].NormalPixels[pi] = OrigGpuNormal[BestNeighborIdx];
												}
												else
												{
													PerCompAov[c].DepthPixels[pi] = SoftCover.DepthPixels[pi];
													PerCompAov[c].NormalPixels[pi] = SoftCover.NormalPixels[pi];
												}
											}
										}
									}
								}
							}
						}
					}
					if (bUseSoftwareForComp)
					{
						TArray<const FActualGpuMeshReadbackData*> SingleGeom = { CompGeoms[c] };
						FCaptureSession::SoftwareRasterizeAovFrame(SingleGeom, CamLoc, CamRot, /*bOrtho=*/true, OrthoWidth, SafeRes, PerCompAov[c]);
					}
				}
			}
			else
			{
				if (vIdx == 0 || !OptionalDiagnosticStripPngPath.IsEmpty())
				{
					FCaptureSession::SoftwareRasterizeAovFrame(CompGeoms, CamLoc, CamRot, /*bOrtho=*/true, OrthoWidth, SafeRes, CompAllAov);
				}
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

			bool bAllCompAovsValid = (vIdx != 0 || CompAllAov.DepthPixels.Num() == TotalPx);
			for (int32 c = 0; c < VisibleComps.Num(); ++c)
			{
				if (PerCompAov[c].DepthPixels.Num() != TotalPx || PerCompAov[c].NormalPixels.Num() != TotalPx)
				{
					bAllCompAovsValid = false;
					break;
				}
			}
			if (!bAllCompAovsValid) continue;

			// Lazily rasterize true unflipped geometric face normals for Outer components so TwoSided back-wall
			// pixels seen through intentional garment openings (necklines, armholes, cuffs, skirt hems) are never
			// misclassified as skin poke-through!
			TArray<TArray<FVector3f>> PerCompUnflippedGeoNormals;
			PerCompUnflippedGeoNormals.SetNum(VisibleComps.Num());
			TArray<TArray<float>> PerCompUnflippedGeoDepths;
			PerCompUnflippedGeoDepths.SetNum(VisibleComps.Num());
			auto EnsureUnflippedGeoNormals = [&](int32 CompIdx)
			{
				if (PerCompUnflippedGeoNormals[CompIdx].Num() != TotalPx && CompGeoms[CompIdx] != nullptr)
				{
					const bool bTwoSided = IsValid(VisibleComps[CompIdx]) && MultiComponentInternal::DoesComponentUseAnyTwoSidedMaterial(VisibleComps[CompIdx]);
					MultiComponentInternal::RasterizeUnflippedGeoNormalsOrtho(
						CompGeoms[CompIdx], CamLoc, CamRot, OrthoWidth, SafeRes, bTwoSided,
						PerCompUnflippedGeoNormals[CompIdx], PerCompUnflippedGeoDepths[CompIdx],
						&PerCompAov[CompIdx].DepthPixels);
				}
			};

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

					// Same-rank siblings (e.g. left/right boots or gloves 10-25 cm apart) are concentric garment layers only
					// when their 3D AABBs actually overlap (3 cm contact margin); cross-rank pairs (e.g. Body vs floating
					// hat/armor panel) expand by SafeMaxSearchCm so floating accessories up to MaxLayerSearchDepthCm are caught.
					const double PairAabbExpandCm = (LayerRanks[a] == LayerRanks[b])
						? 3.0
						: static_cast<double>(SafeMaxSearchCm);
					if (!CompBounds[a].IsValid || !CompBounds[b].IsValid || !CompBounds[a].ExpandBy(PairAabbExpandCm).Intersect(CompBounds[b]))
					{
						continue;
					}

					int32 InnerIdx = a, OuterIdx = b;
					bool bProvisionalCoplanarOnly = false;
					if (LayerRanks[a] > LayerRanks[b]) { InnerIdx = b; OuterIdx = a; }
					else if (LayerRanks[a] == LayerRanks[b])
					{
						const TPair<int32, int32> UnorderedKey(a, b);
						if (const TPair<int32, int32>* CachedOrder = SameRankOrderCache.Find(UnorderedKey))
						{
							InnerIdx = CachedOrder->Key;
							OuterIdx = CachedOrder->Value;
						}
						else
						{
							// Vote strictly on same-side camera-facing pixels using unflipped geometric normals so the
							// rear interior wall of an open jacket/cardigan/cape seen from Front never outvotes the shirt!
							EnsureUnflippedGeoNormals(a);
							EnsureUnflippedGeoNormals(b);
							const TArray<FVector3f>& GeoNa = PerCompUnflippedGeoNormals[a];
							const TArray<FVector3f>& GeoNb = PerCompUnflippedGeoNormals[b];
							const TArray<float>& GeoDa = PerCompUnflippedGeoDepths[a];
							const TArray<float>& GeoDb = PerCompUnflippedGeoDepths[b];
							const bool bHasGeoA = (GeoNa.Num() == TotalPx && GeoDa.Num() == TotalPx);
							const bool bHasGeoB = (GeoNb.Num() == TotalPx && GeoDb.Num() == TotalPx);
							int32 AClearVotes = 0, BClearVotes = 0, CoplanarVotes = 0;
							for (int32 i = 0; i < TotalPx; ++i)
							{
								const float Da = PerCompAov[a].DepthPixels[i].R;
								const float Db = PerCompAov[b].DepthPixels[i].R;
								if (!IsValidFgDepth(Da) || !IsValidFgDepth(Db) || FMath::Abs(Da - Db) > SafeMaxSearchCm) continue;
								FVector Na = FVector(PerCompAov[a].NormalPixels[i].R, PerCompAov[a].NormalPixels[i].G, PerCompAov[a].NormalPixels[i].B).GetSafeNormal();
								FVector Nb = FVector(PerCompAov[b].NormalPixels[i].R, PerCompAov[b].NormalPixels[i].G, PerCompAov[b].NormalPixels[i].B).GetSafeNormal();
								if (bHasGeoA && FMath::Abs(GeoDa[i] - Da) <= 0.5f && !GeoNa[i].IsNearlyZero())
								{
									Na = FVector(GeoNa[i]);
								}
								if (bHasGeoB && FMath::Abs(GeoDb[i] - Db) <= 0.5f && !GeoNb[i].IsNearlyZero())
								{
									Nb = FVector(GeoNb[i]);
								}
								if (Na.IsNearlyZero() || Nb.IsNearlyZero()) continue;
								if (FVector::DotProduct(Na, -CamFwd) < 0.15 || FVector::DotProduct(Nb, -CamFwd) < 0.15) continue;
								if (FVector::DotProduct(Na, Nb) < 0.25) continue;
								if (FMath::Abs(Da - Db) <= 0.025f) ++CoplanarVotes;
								else if (Da < Db) ++AClearVotes;
								else ++BClearVotes;
							}
							if (AClearVotes == BClearVotes)
							{
								if (CoplanarVotes == 0)
								{
									continue; // No decisive same-side overlap in this view — defer order lock without silent tie-break
								}
								// Coplanar Z-fighting overlap: audit ONLY symmetric coplanar pixels while order is undecided
								bProvisionalCoplanarOnly = true;
							}
							else
							{
								if (AClearVotes > BClearVotes) { OuterIdx = a; InnerIdx = b; }
								SameRankOrderCache.Add(UnorderedKey, TPair<int32, int32>(InnerIdx, OuterIdx));
								// Merge any earlier provisional coplanar-only entry stored under the reversed key (OuterIdx, InnerIdx)
								const TPair<int32, int32> RevKey(OuterIdx, InnerIdx);
								FLayerPairMetric RevMetric;
								if (PairMetricMap.RemoveAndCopyValue(RevKey, RevMetric))
								{
									FLayerPairMetric& DestMetric = PairMetricMap.FindOrAdd(TPair<int32, int32>(InnerIdx, OuterIdx));
									if (DestMetric.InnerComponentName.IsEmpty())
									{
										DestMetric.InnerComponentName = FormatCompLabel(VisibleComps[InnerIdx]);
										DestMetric.OuterComponentName = FormatCompLabel(VisibleComps[OuterIdx]);
										DestMetric.MinScreenSpaceClearanceMm = 9999.0f;
										DestMetric.MaxScreenSpaceClearanceMm = -9999.0f;
									}
									DestMetric.OverlappingPixelCount += RevMetric.OverlappingPixelCount;
									DestMetric.CoplanarZFightPixelCount += RevMetric.CoplanarZFightPixelCount;
									if (RevMetric.OverlappingPixelCount > 0)
									{
										DestMetric.MinScreenSpaceClearanceMm = FMath::Min(DestMetric.MinScreenSpaceClearanceMm, -RevMetric.MaxScreenSpaceClearanceMm);
										DestMetric.MaxScreenSpaceClearanceMm = FMath::Max(DestMetric.MaxScreenSpaceClearanceMm, -RevMetric.MinScreenSpaceClearanceMm);
									}
									TArray<float> RevSamples;
									if (PairClearanceSamplesMap.RemoveAndCopyValue(RevKey, RevSamples))
									{
										TArray<float>& DestSamples = PairClearanceSamplesMap.FindOrAdd(TPair<int32, int32>(InnerIdx, OuterIdx));
										DestSamples.Reserve(DestSamples.Num() + RevSamples.Num());
										for (float S : RevSamples)
										{
											DestSamples.Add(-S);
										}
									}
								}
							}
						}
					}

					const TPair<int32, int32> PairKey(InnerIdx, OuterIdx);
					FLayerPairMetric& Metric = PairMetricMap.FindOrAdd(PairKey);
					TArray<float>& Samples = PairClearanceSamplesMap.FindOrAdd(PairKey);
					if (Metric.InnerComponentName.IsEmpty())
					{
						Metric.InnerComponentName = FormatCompLabel(VisibleComps[InnerIdx]);
						Metric.OuterComponentName = FormatCompLabel(VisibleComps[OuterIdx]);
						Metric.MinScreenSpaceClearanceMm = 9999.0f;
						Metric.MaxScreenSpaceClearanceMm = -9999.0f;
					}

					const TArray<FLinearColor>& DIn = PerCompAov[InnerIdx].DepthPixels;
					const TArray<FLinearColor>& DOut = PerCompAov[OuterIdx].DepthPixels;
					const TArray<FLinearColor>& NIn = PerCompAov[InnerIdx].NormalPixels;
					const TArray<FLinearColor>& NOut = PerCompAov[OuterIdx].NormalPixels;
					EnsureUnflippedGeoNormals(OuterIdx);
					const TArray<FVector3f>& UnflippedOuterGeoN = PerCompUnflippedGeoNormals[OuterIdx];
					const TArray<float>& UnflippedOuterGeoD = PerCompUnflippedGeoDepths[OuterIdx];
					const bool bHasUnflippedOuterGeoN = (UnflippedOuterGeoN.Num() == TotalPx && UnflippedOuterGeoD.Num() == TotalPx);
					const float HoverGuardCm = FMath::Min(2.0f, SafeHoverThresholdMm * 0.1f);
					const bool bCheckBareExtremityDisambiguation =
						(LayerRanks[InnerIdx] == 0 && LayerRanks[OuterIdx] > 0 &&
						 CompDistalExtremity.IsValidIndex(InnerIdx) && CompDistalExtremity[InnerIdx].bHasDistalVerts);
					const TArray<FVector>* ExtremityHooks = bCheckBareExtremityDisambiguation
						? &GetOrComputeExtremityHooks(InnerIdx, OuterIdx)
						: nullptr;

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
							if (DepthDiffCm > SafeMaxSearchCm || DepthDiffCm < -25.0f) continue;
							if (DepthDiffCm < -3.5f && !bCheckBareExtremityDisambiguation) continue;
							if (bProvisionalCoplanarOnly && FMath::Abs(DepthDiffCm) > 0.025f) continue;

							if (bCheckBareExtremityDisambiguation && DepthDiffCm < -0.60f)
							{
								const FVector InWorld = UnprojOrtho(x, y, InD);
								const FDistalExtremitySpatialIndex& ExtIdx = CompDistalExtremity[InnerIdx];
								const FInt64Vector InCell(
									FMath::FloorToInt64((InWorld.X - ExtIdx.Origin.X) / ExtIdx.CellCm),
									FMath::FloorToInt64((InWorld.Y - ExtIdx.Origin.Y) / ExtIdx.CellCm),
									FMath::FloorToInt64((InWorld.Z - ExtIdx.Origin.Z) / ExtIdx.CellCm));
								bool bOnDistalLimb = false;
								for (int64 dz = -1; dz <= 1 && !bOnDistalLimb; ++dz)
									for (int64 dy = -1; dy <= 1 && !bOnDistalLimb; ++dy)
										for (int64 dx = -1; dx <= 1 && !bOnDistalLimb; ++dx)
											if (ExtIdx.DistalCells.Contains(InCell + FInt64Vector(dx, dy, dz)))
												bOnDistalLimb = true;
								if (bOnDistalLimb)
								{
									bool bNearActual3DHook = false;
									if (ExtremityHooks && ExtremityHooks->Num() > 0)
									{
										for (const FVector& HP : *ExtremityHooks)
										{
											if (FVector::DistSquared(InWorld, HP) <= 36.0) // <= 6.0 cm from real 3D triangle intersection
											{
												bNearActual3DHook = true;
												break;
											}
										}
									}
									if (!bNearActual3DHook)
									{
										++Report.IntentionalForegroundLimbPixels;
										continue; // Clean bare hand/forearm resting in front of skirt — zero 3D mesh intersection!
									}
								}
								else if (DepthDiffCm < -3.5f)
								{
									continue;
								}
							}

							const FVector NormIn = FVector(NIn[Idx].R, NIn[Idx].G, NIn[Idx].B).GetSafeNormal();
							const FVector NormOut = FVector(NOut[Idx].R, NOut[Idx].G, NOut[Idx].B).GetSafeNormal();

							// Check true unflipped Outer geometric normal whenever depth matches the rendered outer wall:
							// if Outer is back-facing toward the camera (Dot(GeoN, -CamFwd) < 0.15), this pixel is looking
							// at the INSIDE of the garment's back wall through an intentional opening (V-neck, armhole, cuff,
							// skirt hem) — NEVER a front-facing garment surface being poked through or hovering!
							FVector EffectiveGeoNOut = NormOut;
							if (bHasUnflippedOuterGeoN && FMath::Abs(UnflippedOuterGeoD[Idx] - OutD) <= 0.5f)
							{
								const FVector GeoNOut = FVector(UnflippedOuterGeoN[Idx]);
								if (!GeoNOut.IsNearlyZero())
								{
									const double OutFaceDotCam = FVector::DotProduct(GeoNOut, -CamFwd);
									if (FMath::Abs(DepthDiffCm) > 0.025f && OutFaceDotCam < 0.15)
									{
										continue; // Back-facing inner lining of far hem/collar/opening — neither poke nor hover!
									}
									EffectiveGeoNOut = GeoNOut;
								}
							}

							// Active normal-agreement & grazing guard for BOTH negative poke-through and positive hover > HoverGuardCm
							if (!NormIn.IsNearlyZero() && !EffectiveGeoNOut.IsNearlyZero())
							{
								const double AlignDot = FVector::DotProduct(NormIn, EffectiveGeoNOut);
								const double InCamDot = FVector::DotProduct(NormIn, -CamFwd);
								if (DepthDiffCm < -0.025f)
								{
									if (AlignDot < 0.15 || InCamDot < 0.15)
									{
										continue;
									}
								}
								else if (DepthDiffCm > HoverGuardCm)
								{
									if (AlignDot < 0.25 || FVector::DotProduct(EffectiveGeoNOut, -CamFwd) < 0.15)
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

							// Tiered severity ensures real poke-through/Z-fighting ALWAYS outranks loose-skirt hover
							// when choosing WorstViewDefectWorld / WorstDefectZoom!
							if (ClearanceMm < -0.25f)
							{
								++Metric.PokeThroughPixelCount;
								++ViewPokeCount;
								ViewDefectMask[Idx] = true;
								const float Sev = 1000.0f + FMath::Abs(ClearanceMm) * 4.0f;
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
								const float Sev = 600.0f;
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
								const float Sev = FMath::Min((ClearanceMm - SafeHoverThresholdMm) * 1.5f, 350.0f);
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
						// Reject normal anatomical occlusion silhouettes (e.g. chin/jaw occluding neck by 15-60 mm)
						if (StepMm > 15.0f) continue;

						const FVector Na = FVector(PerCompAov[OwnA].NormalPixels[Idx].R, PerCompAov[OwnA].NormalPixels[Idx].G, PerCompAov[OwnA].NormalPixels[Idx].B).GetSafeNormal();
						const FVector Nb = FVector(PerCompAov[OwnB].NormalPixels[NIdx].R, PerCompAov[OwnB].NormalPixels[NIdx].G, PerCompAov[OwnB].NormalPixels[NIdx].B).GetSafeNormal();
						// Adjacent pixels across a genuine skin seam share compatible outward orientation;
						// orthogonal/opposite normals indicate an overhanging occlusion edge (chin underside vs neck).
						if (StepMm > 2.0f && !Na.IsNearlyZero() && !Nb.IsNearlyZero() && FVector::DotProduct(Na, Nb) < 0.25)
						{
							continue;
						}

						const int32 KeyA = FMath::Min(OwnA, OwnB);
						const int32 KeyB = FMath::Max(OwnA, OwnB);
						const TPair<int32, int32> SeamKey(KeyA, KeyB);

						FModularSeamMetric& SM = SeamMetricMap.FindOrAdd(SeamKey);
						if (SM.ComponentA.IsEmpty())
						{
							SM.ComponentA = FormatCompLabel(VisibleComps[KeyA]);
							SM.ComponentB = FormatCompLabel(VisibleComps[KeyB]);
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
							const float Sev = 500.0f + StepMm * 3.0f;
							if (Sev > ViewWorstSeverity)
							{
								ViewWorstSeverity = Sev;
								ViewWorstWorld = UnprojOrtho(x, y, 0.5 * (Da + Db));
								bHasViewWorstWorld = true;
							}
						}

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
						if (FMath::Abs(DL - DR) * 10.0f > 15.0f) return false;
						const FVector NL = FVector(PerCompAov[OwnNeg].NormalPixels[IdxNeg].R, PerCompAov[OwnNeg].NormalPixels[IdxNeg].G, PerCompAov[OwnNeg].NormalPixels[IdxNeg].B).GetSafeNormal();
						const FVector NR = FVector(PerCompAov[OwnPos].NormalPixels[IdxPos].R, PerCompAov[OwnPos].NormalPixels[IdxPos].G, PerCompAov[OwnPos].NormalPixels[IdxPos].B).GetSafeNormal();
						if (!NL.IsNearlyZero() && !NR.IsNearlyZero() && FVector::DotProduct(NL, NR) < 0.25) return false;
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
						SM.ComponentA = FormatCompLabel(VisibleComps[CrackOwnA]);
						SM.ComponentB = FormatCompLabel(VisibleComps[CrackOwnB]);
					}
					++SM.BackgroundCrackPixelCount;
					++ViewCrackCount;
					ViewDefectMask[BgIdx] = true;
					const FVector CrackWorld = UnprojOrtho(x, y, CrackDepthCm);
					if (SM.WorstSeamWorldLocation.IsNearlyZero())
					{
						SM.WorstSeamWorldLocation = CrackWorld;
					}
					const float Sev = 1500.0f;
					if (Sev > ViewWorstSeverity)
					{
						ViewWorstSeverity = Sev;
						ViewWorstWorld = CrackWorld;
						bHasViewWorstWorld = true;
					}
				}
			}

			// 2c. TwoSided through-garment inner-backface slit detector: catches narrow tears/holes (calf slits, rear-hem gashes,
			// underbust butterfly slits) where rays punch through a narrow front-wall crack and hit the TwoSided garment's own rear inner wall.
			int32 ViewSlitCount = 0;
			for (int32 c = 0; c < VisibleComps.Num(); ++c)
			{
				if (LayerRanks[c] <= 0 || !CompIsTwoSided[c] || !CompGeoms[c]) continue;
				EnsureUnflippedGeoNormals(c);
				const TArray<FVector3f>& GeoN = PerCompUnflippedGeoNormals[c];
				const TArray<float>& GeoD = PerCompUnflippedGeoDepths[c];
				if (GeoN.Num() != TotalPx || GeoD.Num() != TotalPx) continue;

				auto IsFrontWallPixel = [&](int32 PIdx, float& OutFrontD) -> bool
				{
					if (OwnerId[PIdx] != c) return false;
					const float D = PerCompAov[c].DepthPixels[PIdx].R;
					if (!IsValidFgDepth(D) || FMath::Abs(GeoD[PIdx] - D) > 0.6f) return false;
					const FVector GN(GeoN[PIdx]);
					if (GN.IsNearlyZero() || FVector::DotProduct(GN, -CamFwd) <= 0.22) return false;
					OutFrontD = D;
					return true;
				};

				for (int32 y = 2; y < SafeRes - 2; ++y)
				{
					for (int32 x = 2; x < SafeRes - 2; ++x)
					{
						const int32 Idx = y * SafeRes + x;
						if (OwnerId[Idx] != c) continue;
						const float BackD = PerCompAov[c].DepthPixels[Idx].R;
						if (!IsValidFgDepth(BackD) || FMath::Abs(GeoD[Idx] - BackD) > 0.6f) continue;
						const FVector CenterGN(GeoN[Idx]);
						if (CenterGN.IsNearlyZero() || FVector::DotProduct(CenterGN, -CamFwd) >= -0.22) continue;

						auto IsBracketedByCloserFrontWall = [&](int32 StepX, int32 StepY) -> bool
						{
							float NegD = 0.0f, PosD = 0.0f;
							int32 NegDist = 0, PosDist = 0;
							for (int32 d = 1; d <= 5; ++d)
							{
								const int32 nx = x - StepX * d, ny = y - StepY * d;
								if (nx < 0 || nx >= SafeRes || ny < 0 || ny >= SafeRes) break;
								if (IsFrontWallPixel(ny * SafeRes + nx, NegD)) { NegDist = d; break; }
							}
							if (NegDist == 0) return false;
							for (int32 d = 1; d <= 5; ++d)
							{
								const int32 px = x + StepX * d, py = y + StepY * d;
								if (px < 0 || px >= SafeRes || py < 0 || py >= SafeRes) break;
								if (IsFrontWallPixel(py * SafeRes + px, PosD)) { PosDist = d; break; }
							}
							if (PosDist == 0 || (NegDist + PosDist) > 8) return false;
							return (BackD - FMath::Max(NegD, PosD)) > 1.2f;
						};

						if (IsBracketedByCloserFrontWall(1, 0) || IsBracketedByCloserFrontWall(0, 1))
						{
							++Report.ThroughHoleBackfaceSlitPixels;
							++ViewSlitCount;
							ViewDefectMask[Idx] = true;
							const float Sev = 900.0f;
							if (Sev > ViewWorstSeverity)
							{
								ViewWorstSeverity = Sev;
								ViewWorstWorld = UnprojOrtho(x, y, BackD);
								bHasViewWorstWorld = true;
							}
						}
					}
				}
			}

			// Cap loose-skirt hover contribution so real poke-through, cracks, slits, and Z-fights always win WorstDefectView!
			const int32 ViewScore = ViewPokeCount * 40 + ViewCrackCount * 80 + ViewSlitCount * 50 + ViewZFightCount * 20 + ViewSeamStepDefectCount * 30 + FMath::Min(ViewHoverCount, 500);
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

		if (Report.FallbackMaterialComponentCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("WORLD_GRID_FALLBACK_MATERIAL"));
		}
		if (Report.ExtremityHookIntersectionCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("GARMENT_EXTREMITY_HOOK_OR_INTERSECTION"));
		}
		if (Report.ThroughHoleBackfaceSlitPixels >= 6)
		{
			Report.FailureCodes.AddUnique(TEXT("GARMENT_THROUGH_HOLE_OR_INNER_BACKFACE_SLIT"));
		}
		if (Report.TotalPokeThroughPixels > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("MULTI_COMPONENT_POKE_THROUGH"));
		}
		if (Report.TotalModularSeamCrackPixels > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("MULTI_COMPONENT_MODULAR_SEAM_CRACK"));
		}

		if (!OptionalDiagnosticStripPngPath.IsEmpty() && FirstCompositeAov.DepthPixels.Num() == SafeRes * SafeRes)
		{
			const FString Footer = FString::Printf(
				TEXT("%s | C=%d V=%d W=%s | Poke=%d ZF=%d Hov=%d(P95=%.1fmm) | Crk=%d Stp=%.2fmm | FB=%d"),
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
						Session.CaptureAovFrame(BuildLiveVisibleComps(), WorstViewCamLoc, WorstViewCamRot, /*bOrtho=*/true, OrthoWidth, /*bBase=*/true, /*bHdr=*/true, WorstCompositeAov);
						MultiComponentInternal::MergeSoftwareTranslucentIntoCompositeAov(
							WorstCompositeAov, PurelyTranslucentGeoms, WorstViewCamLoc, WorstViewCamRot, OrthoWidth, SafeRes, CamDist + MaxSpan * 2.0f);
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
						Session.CaptureAovFrame(BuildLiveVisibleComps(), ZoomCamLoc, ZoomCamRot, /*bOrtho=*/true, 24.0f, /*bBase=*/true, /*bHdr=*/true, ZoomAov);
						MultiComponentInternal::MergeSoftwareTranslucentIntoCompositeAov(
							ZoomAov, PurelyTranslucentGeoms, ZoomCamLoc, ZoomCamRot, 24.0f, SafeRes, static_cast<float>(ZoomDist) + MaxSpan * 2.0f);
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

					// Project WorstDefectMask / WorstHoverMask from the parent ortho view onto the 24 cm zoom grid
					// so Panel 3 of WorstDefectZoom actually highlights the defect instead of drawing flat green!
					TArray<bool> ZoomDefectMask;
					TArray<bool> ZoomHoverMask;
					const int32 ZoomPxCount = SafeRes * SafeRes;
					if (WorstDefectMask.Num() == ZoomPxCount && WorstHoverMask.Num() == ZoomPxCount)
					{
						ZoomDefectMask.Init(false, ZoomPxCount);
						ZoomHoverMask.Init(false, ZoomPxCount);
						const FRotationMatrix ZoomBasis(ZoomCamRot);
						const FVector ZRight = ZoomBasis.GetScaledAxis(EAxis::Y);
						const FVector ZUp = ZoomBasis.GetScaledAxis(EAxis::Z);
						const double ParentHalfOrtho = static_cast<double>(OrthoWidth) * 0.5;
						const double ZoomHalfOrtho = 12.0;
						const FVector DefectRelToParent = WorstViewDefectWorld - WorstViewCamLoc;
						const double DefectU = FVector::DotProduct(DefectRelToParent, ZRight);
						const double DefectV = FVector::DotProduct(DefectRelToParent, ZUp);

						for (int32 zy = 0; zy < SafeRes; ++zy)
						{
							const double ZVNdc = 1.0 - ((static_cast<double>(zy) + 0.5) / static_cast<double>(SafeRes)) * 2.0;
							const double WorldV = DefectV + ZVNdc * ZoomHalfOrtho;
							const double ParentVNdc = WorldV / FMath::Max(ParentHalfOrtho, 1.0e-4);
							const int32 Py = FMath::RoundToInt32((1.0 - ParentVNdc) * 0.5 * static_cast<double>(SafeRes) - 0.5);
							if (Py < 0 || Py >= SafeRes) continue;
							for (int32 zx = 0; zx < SafeRes; ++zx)
							{
								const double ZUNdc = ((static_cast<double>(zx) + 0.5) / static_cast<double>(SafeRes)) * 2.0 - 1.0;
								const double WorldU = DefectU + ZUNdc * ZoomHalfOrtho;
								const double ParentUNdc = WorldU / FMath::Max(ParentHalfOrtho, 1.0e-4);
								const int32 Px = FMath::RoundToInt32((ParentUNdc + 1.0) * 0.5 * static_cast<double>(SafeRes) - 0.5);
								if (Px < 0 || Px >= SafeRes) continue;
								const int32 PIdx = Py * SafeRes + Px;
								const int32 ZIdx = zy * SafeRes + zx;
								ZoomDefectMask[ZIdx] = WorstDefectMask[PIdx];
								ZoomHoverMask[ZIdx] = WorstHoverMask[PIdx];
							}
						}
					}

					if (ZoomAov.DepthPixels.Num() == ZoomPxCount && ComposeDiagnosticStripPng(
						ZoomPngPath,
						ZoomAov,
						nullptr,
						nullptr,
						nullptr,
						ZoomDefectMask.Num() == ZoomPxCount ? &ZoomDefectMask : nullptr,
						ZoomHoverMask.Num() == ZoomPxCount ? &ZoomHoverMask : nullptr,
						false,
						ZoomFooter))
					{
						Report.WorstDefectZoomPngPath = FPaths::ConvertRelativePathToFull(ZoomPngPath);
					}
				}
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — MultiComponent] %s | Comps=%d Views=%d RHI=%s WorstView=%s(Score=%d) | Pairs=%d PokePx=%d(ExclLimb=%d Hooks3D=%d) SlitPx=%d ZFightPx=%d HoverPx=%d MinClear=%.2fmm MaxP95Hover=%.1fmm | Seams=%d Cracks=%d MaxStepP95=%.2fmm | FallbackMats=%d"),
			*TargetActor->GetName(),
			Report.VisibleComponentCount,
			Report.EvaluatedViewCount,
			Report.bUsedHardwareRhi ? TEXT("GPU") : TEXT("CPU"),
			Report.WorstDefectViewName.IsEmpty() ? TEXT("NONE") : *Report.WorstDefectViewName,
			Report.WorstDefectViewScore,
			Report.LayerPairMetrics.Num(),
			Report.TotalPokeThroughPixels,
			Report.IntentionalForegroundLimbPixels,
			Report.ExtremityHookIntersectionCount,
			Report.ThroughHoleBackfaceSlitPixels,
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
