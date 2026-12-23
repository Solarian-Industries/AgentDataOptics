// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_Destructible.h"

#if ADO_WITH_GEOMETRY_COLLECTION

#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "GeometryCollection/GeometryCollection.h"
#include "GeometryCollection/GeometryCollectionAlgo.h"
#include "GeometryCollection/GeometryCollectionComponent.h"
#include "GeometryCollection/GeometryCollectionExternalRenderInterface.h"
#include "GeometryCollection/GeometryCollectionObject.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "PreviewScene.h"
#include "RenderingThread.h"
#include "UObject/GCObjectScopeGuard.h"

namespace ADO_NS
{
	FDestructibleValidationReport InspectDestructibleDataOptics(
		UObject* TargetGeometryCollectionOrComponent,
		int32 Resolution,
		const FString& OptionalDiagnosticStripPngPath)
	{
		FDestructibleValidationReport Report;
		if (!TargetGeometryCollectionOrComponent)
		{
			Report.SummaryLog = TEXT("[AgentDataOptics — Destructible] Failed: Target is null.");
			return Report;
		}

		FGCObjectScopeGuard TargetGuard(TargetGeometryCollectionOrComponent);
		const int32 SafeRes = FMath::Clamp(Resolution, 128, 1024);

		TUniquePtr<FPreviewScene> TransientScene;
		UGeometryCollectionComponent* GCComp = Cast<UGeometryCollectionComponent>(TargetGeometryCollectionOrComponent);
		UWorld* EvalWorld = GCComp ? GCComp->GetWorld() : nullptr;

		if (!GCComp)
		{
			UGeometryCollection* GCAsset = Cast<UGeometryCollection>(TargetGeometryCollectionOrComponent);
			if (!GCAsset)
			{
				Report.SummaryLog = TEXT("[AgentDataOptics — Destructible] Failed: Target must be UGeometryCollection or UGeometryCollectionComponent.");
				return Report;
			}
			FPreviewScene::ConstructionValues CV;
			CV.SetTransactional(false);
			CV.SetCreatePhysicsScene(false);
			TransientScene = MakeUnique<FPreviewScene>(CV);
			EvalWorld = TransientScene->GetWorld();
			AActor* Host = EvalWorld ? EvalWorld->SpawnActor<AActor>() : nullptr;
			if (!Host)
			{
				Report.SummaryLog = TEXT("[AgentDataOptics — Destructible] Failed: Could not spawn transient preview actor.");
				return Report;
			}
			GCComp = NewObject<UGeometryCollectionComponent>(Host);
			GCComp->SetRestCollection(GCAsset);
			Host->SetRootComponent(GCComp);
			GCComp->RegisterComponent();
		}

		Report.bFallbackMaterialDetected = CheckComponentHasFallbackOrInvalidMaterial(GCComp);
		const UMaterial* DefaultSurf = UMaterial::GetDefaultMaterial(MD_Surface);
		auto IsBadGcMaterial = [DefaultSurf](UMaterialInterface* Mat, bool bRequireGcUsage) -> bool
		{
			UMaterial* BaseMat = Mat ? Mat->GetMaterial() : nullptr;
			if (!BaseMat || BaseMat == DefaultSurf) return true;
			const FString Name = BaseMat->GetName();
			if (Name.Contains(TEXT("WorldGridMaterial")) || Name.Equals(TEXT("DefaultMaterial"), ESearchCase::IgnoreCase)) return true;
			if (bRequireGcUsage && !BaseMat->bUsedAsSpecialEngineMaterial && !BaseMat->GetUsageByFlag(MATUSAGE_GeometryCollections)) return true;
			return false;
		};

		// Inspect exact FGeometryCollection::Internal + MaterialID arrays so internal fracture faces are checked
		// on their true material slots (handles single-material collections at slot 0 and avoids false-flagging
		// multi-material exterior slots m >= 1). Also check RootProxyData materials!
		const UGeometryCollection* RestCol = GCComp->GetRestCollection();
		TSet<int32> InternalMatSlots;
		bool bInspectedInternalFlags = false;
		if (RestCol)
		{
			if (const TSharedPtr<FGeometryCollection, ESPMode::ThreadSafe> ColData = RestCol->GetGeometryCollection(); ColData.IsValid())
			{
				const int32 NumFaces = ColData->Internal.Num();
				if (NumFaces > 0 && ColData->MaterialID.Num() == NumFaces)
				{
					bInspectedInternalFlags = true;
					for (int32 f = 0; f < NumFaces; ++f)
					{
						if (ColData->Internal[f])
						{
							InternalMatSlots.Add(ColData->MaterialID[f]);
						}
					}
				}
			}
			// Check RootProxyData proxy meshes & override materials (rendered while intact instead of GCComp materials)
			for (int32 pIdx = 0; pIdx < RestCol->RootProxyData.ProxyMeshes.Num(); ++pIdx)
			{
				const UStaticMesh* ProxySM = RestCol->RootProxyData.ProxyMeshes[pIdx].Get();
				if (!ProxySM) continue;
				const TArray<FStaticMaterial>& StaticMats = ProxySM->GetStaticMaterials();
				const bool bHasOverrides = RestCol->RootProxyData.MeshOverrideMaterials.IsValidIndex(pIdx);
				for (int32 sIdx = 0; sIdx < StaticMats.Num(); ++sIdx)
				{
					UMaterialInterface* ProxyMat = (bHasOverrides && RestCol->RootProxyData.MeshOverrideMaterials[pIdx].Materials.IsValidIndex(sIdx) &&
						RestCol->RootProxyData.MeshOverrideMaterials[pIdx].Materials[sIdx] != nullptr)
						? RestCol->RootProxyData.MeshOverrideMaterials[pIdx].Materials[sIdx].Get()
						: StaticMats[sIdx].MaterialInterface.Get();
					if (IsBadGcMaterial(ProxyMat, /*bRequireGcUsage=*/false))
					{
						Report.bFallbackMaterialDetected = true;
					}
				}
			}
		}

		if (bInspectedInternalFlags)
		{
			for (int32 SlotIdx : InternalMatSlots)
			{
				UMaterialInterface* Mat = (SlotIdx >= 0 && SlotIdx < GCComp->GetNumMaterials()) ? GCComp->GetMaterial(SlotIdx) : nullptr;
				if (IsBadGcMaterial(Mat, /*bRequireGcUsage=*/true))
				{
					Report.bInternalFractureFaceFallbackDetected = true;
				}
			}
		}
		else
		{
			for (int32 m = 1; m < GCComp->GetNumMaterials(); ++m)
			{
				if (IsBadGcMaterial(GCComp->GetMaterial(m), /*bRequireGcUsage=*/true))
				{
					Report.bInternalFractureFaceFallbackDetected = true;
				}
			}
		}

		FCaptureSession Session(EvalWorld, SafeRes);
		Report.bUsedHardwareRhi = Session.HasHardwareRhi();
		Session.PrepareFrameForComponents({ GCComp });

		FActualGpuMeshReadbackData IntactGeom;
		if (const FActualGpuMeshReadbackData* G = Session.GetOrReadGeometry(GCComp))
		{
			IntactGeom = *G;
		}

		FBox Bounds(ForceInit);
		for (int32 iv = 0; iv < IntactGeom.WorldPositions.Num(); ++iv)
		{
			if (!IntactGeom.ValidSectionVertexMask.IsValidIndex(iv) || IntactGeom.ValidSectionVertexMask[iv])
			{
				const FVector& WP = IntactGeom.WorldPositions[iv];
				if (!WP.ContainsNaN())
				{
					Bounds += WP;
				}
			}
		}
		const FVector Center = Bounds.IsValid ? Bounds.GetCenter() : GCComp->GetComponentLocation();
		const float Span = Bounds.IsValid ? FMath::Max(static_cast<float>(Bounds.GetSize().GetMax()), 25.0f) : 60.0f;
		const float FovDeg = 32.0f;
		const float Dist = (Span * 0.90f) / FMath::Max(FMath::Tan(FMath::DegreesToRadians(FovDeg * 0.5f)), 0.1f);
		const FVector CamLoc = Center + FVector(Dist * 0.55, Dist * 0.85, Span * 0.35);
		const FRotator CamRot = (Center - CamLoc).Rotation();

		// UE 5.9 UGeometryCollectionComponent renders RootProxy & intact/broken meshes through
		// UGeometryCollectionISMPoolRenderer -> UISMPoolComponent -> UInstancedStaticMeshComponents (or AISMPoolActor).
		// Include only GCComp, its attached children, and UInstancedStaticMeshComponents belonging to GCComp's ISMPool
		// renderer / per-level AISMPoolActor so unrelated sibling components on Owner never pollute the capture!
		auto CollectGcRenderComponents = [&]() -> TArray<UPrimitiveComponent*>
		{
			TArray<UPrimitiveComponent*> Comps;
			Comps.Add(GCComp);
			TArray<USceneComponent*> AttachedChildren;
			GCComp->GetChildrenComponents(true, AttachedChildren);
			for (USceneComponent* Child : AttachedChildren)
			{
				if (UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(Child))
				{
					Comps.AddUnique(Prim);
				}
			}
			UObject* CustomRendererObj = Cast<UObject>(GCComp->GetCustomRenderer());
			if (AActor* Owner = GCComp->GetOwner())
			{
				TInlineComponentArray<UInstancedStaticMeshComponent*> OwnerIsms(Owner);
				for (UInstancedStaticMeshComponent* Ism : OwnerIsms)
				{
					if (!Ism || !Ism->IsVisible()) continue;
					if (Ism->IsIn(GCComp) || (CustomRendererObj && Ism->IsIn(CustomRendererObj)))
					{
						Comps.AddUnique(Ism);
					}
				}
			}
			if (EvalWorld)
			{
				// UE 5.9 UGeometryCollectionISMPoolRenderer hosts game-world ISMCs on a per-level AISMPoolActor.
				// Include visible UInstancedStaticMeshComponents from ISMPool actors in GCComp's level;
				// restrict broader GeometryCollection actor match to isolated TransientScene.
				ULevel* CompLevel = GCComp->GetComponentLevel();
				for (TActorIterator<AActor> It(EvalWorld); It; ++It)
				{
					AActor* Act = *It;
					if (!Act || Act == GCComp->GetOwner()) continue;
					const FString ClsName = Act->GetClass()->GetName();
					const bool bIsIsmPool = ClsName.Contains(TEXT("ISMPool")) && (!CompLevel || Act->GetLevel() == CompLevel);
					const bool bIsTransientGc = TransientScene.IsValid() && ClsName.Contains(TEXT("GeometryCollection"));
					if (bIsIsmPool)
					{
						TInlineComponentArray<UInstancedStaticMeshComponent*> PoolIsms(Act);
						for (UInstancedStaticMeshComponent* Ism : PoolIsms)
						{
							if (Ism && Ism->IsVisible()) Comps.AddUnique(Ism);
						}
					}
					else if (bIsTransientGc)
					{
						TInlineComponentArray<UPrimitiveComponent*> PoolPrims(Act);
						for (UPrimitiveComponent* Prim : PoolPrims)
						{
							if (Prim && Prim->IsVisible()) Comps.AddUnique(Prim);
						}
					}
				}
			}
			return Comps;
		};

		FAovFrame IntactAov, WokenAov;
		bool bCapturedBothAovs = false;
		if (Session.HasHardwareRhi())
		{
			const bool bPrevForceBroken = GCComp->IsForceBrokenForCustomRenderer();
			const bool bPrevTickEnabled = GCComp->PrimaryComponentTick.IsTickFunctionEnabled();
			ON_SCOPE_EXIT
			{
				GCComp->ForceBrokenForCustomRenderer(bPrevForceBroken);
				GCComp->PrimaryComponentTick.SetTickFunctionEnable(bPrevTickEnabled);
				if (EvalWorld) EvalWorld->SendAllEndOfFrameUpdates();
				FlushRenderingCommands();
			};

			GCComp->ForceBrokenForCustomRenderer(false);
			if (TransientScene.IsValid())
			{
				GCComp->TickComponent(0.016f, LEVELTICK_All, nullptr);
			}
			if (EvalWorld) EvalWorld->SendAllEndOfFrameUpdates();
			FlushRenderingCommands();
			const TArray<UPrimitiveComponent*> IntactComps = CollectGcRenderComponents();
			Session.WarmupVirtualTextures(IntactComps, CamLoc, CamRot, /*bOrtho=*/false, FovDeg, 2);
			const bool bGotIntact = Session.CaptureAovFrame(IntactComps, CamLoc, CamRot, /*bOrtho=*/false, FovDeg, /*bBase=*/true, /*bHdr=*/true, IntactAov);

			GCComp->ForceBrokenForCustomRenderer(true);
			if (TransientScene.IsValid())
			{
				GCComp->TickComponent(0.016f, LEVELTICK_All, nullptr);
			}
			if (EvalWorld) EvalWorld->SendAllEndOfFrameUpdates();
			FlushRenderingCommands();
			const TArray<UPrimitiveComponent*> BrokenComps = CollectGcRenderComponents();
			const bool bGotWoken = Session.CaptureAovFrame(BrokenComps, CamLoc, CamRot, /*bOrtho=*/false, FovDeg, /*bBase=*/true, /*bHdr=*/true, WokenAov);
			bCapturedBothAovs = bGotIntact && bGotWoken;
		}
		else
		{
			// Under -NullRHI, rasterize RootProxyData.ProxyMeshes for IntactAov when present so Intact vs Woken
			// genuinely measures RootProxy-to-GeometryCollection surface pop instead of comparing IntactGeom to itself!
			TArray<FActualGpuMeshReadbackData> ProxyGeoms;
			TArray<const FActualGpuMeshReadbackData*> ProxyGeomPtrs;
			if (RestCol && RestCol->RootProxyData.ProxyMeshes.Num() > 0 && EvalWorld)
			{
				const FTransform GcWorldXf = GCComp->GetComponentTransform();
				// UE 5.9 GeometryCollectionComponent.cpp:6570-6585 & GeometryCollectionISMPoolRenderer.cpp:98-100:
				// RootProxy meshes render at ProxyRelXf * CompSpaceRootTransform * GcWorldXf.
				FTransform CompSpaceRootXf = FTransform::Identity;
				const int32 RootIdx = GCComp->GetRootIndex();
				const TArray<FTransform3f>& LiveCST = GCComp->GetComponentSpaceTransforms3f();
				if (LiveCST.IsValidIndex(RootIdx))
				{
					CompSpaceRootXf = FTransform(LiveCST[RootIdx]);
				}
				else if (const TSharedPtr<FGeometryCollection, ESPMode::ThreadSafe> ColData = RestCol->GetGeometryCollection(); ColData.IsValid())
				{
					int32 ResolvedRoot = (RootIdx != INDEX_NONE && ColData->Transform.IsValidIndex(RootIdx)) ? RootIdx : INDEX_NONE;
					if (ResolvedRoot == INDEX_NONE)
					{
						for (int32 ti = 0; ti < ColData->Parent.Num(); ++ti)
						{
							if (ColData->Parent[ti] == FTransformCollection::Invalid)
							{
								ResolvedRoot = ti;
								break;
							}
						}
					}
					if (ColData->Transform.IsValidIndex(ResolvedRoot))
					{
						CompSpaceRootXf = FTransform(ColData->Transform[ResolvedRoot]);
					}
				}
				for (int32 pIdx = 0; pIdx < RestCol->RootProxyData.ProxyMeshes.Num(); ++pIdx)
				{
					UStaticMesh* ProxySM = RestCol->RootProxyData.ProxyMeshes[pIdx].Get();
					if (!ProxySM) continue;
					UStaticMeshComponent* TmpProxyComp = NewObject<UStaticMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
					TmpProxyComp->SetStaticMesh(ProxySM);
					const FTransform ProxyRelXf(RestCol->RootProxyData.GetMeshTransform(pIdx));
					TmpProxyComp->SetWorldTransform(ProxyRelXf * CompSpaceRootXf * GcWorldXf);
					FActualGpuMeshReadbackData ProxyData;
					if (ExtractActualWorldGeometryForPrimitive(TmpProxyComp, ProxyData) && ProxyData.WorldPositions.Num() > 0)
					{
						ProxyGeoms.Add(MoveTemp(ProxyData));
					}
				}
				for (const FActualGpuMeshReadbackData& PG : ProxyGeoms)
				{
					ProxyGeomPtrs.Add(&PG);
				}
			}
			if (ProxyGeomPtrs.Num() > 0)
			{
				FCaptureSession::SoftwareRasterizeAovFrame(ProxyGeomPtrs, CamLoc, CamRot, /*bOrtho=*/false, FovDeg, SafeRes, IntactAov);
				FCaptureSession::SoftwareRasterizeAovFrame({ &IntactGeom }, CamLoc, CamRot, /*bOrtho=*/false, FovDeg, SafeRes, WokenAov);
			}
			else
			{
				FCaptureSession::SoftwareRasterizeAovFrame({ &IntactGeom }, CamLoc, CamRot, /*bOrtho=*/false, FovDeg, SafeRes, IntactAov);
				WokenAov = IntactAov;
			}
			bCapturedBothAovs = (IntactAov.DepthPixels.Num() == SafeRes * SafeRes && WokenAov.DepthPixels.Num() == SafeRes * SafeRes);
		}

		const float MaxFgD = Dist * 3.5f;
		auto IsValidGcFg = [MaxFgD](float Val) -> bool
		{
			return FMath::IsFinite(Val) && Val > 0.5f && Val < MaxFgD;
		};
		int32 IntactFgCount = 0;
		int32 WokenFgCount = 0;
		int32 PopSamples = 0;
		TArray<float> PopSamplesMm;
		if (IntactAov.DepthPixels.Num() == SafeRes * SafeRes && WokenAov.DepthPixels.Num() == SafeRes * SafeRes)
		{
			const int32 TotalPx = SafeRes * SafeRes;
			PopSamplesMm.Reserve(TotalPx / 4);
			for (int32 i = 0; i < TotalPx; ++i)
			{
				if (IsValidGcFg(IntactAov.DepthPixels[i].R)) ++IntactFgCount;
				if (IsValidGcFg(WokenAov.DepthPixels[i].R)) ++WokenFgCount;
			}
			for (int32 y = 2; y < SafeRes - 2; ++y)
			{
				for (int32 x = 2; x < SafeRes - 2; ++x)
				{
					const int32 Idx = y * SafeRes + x;
					const float D0 = IntactAov.DepthPixels[Idx].R;
					const float D1 = WokenAov.DepthPixels[Idx].R;
					if (!IsValidGcFg(D0))
					{
						if (IsValidGcFg(IntactAov.DepthPixels[y * SafeRes + (x - 2)].R) && IsValidGcFg(IntactAov.DepthPixels[y * SafeRes + (x + 2)].R) &&
							IsValidGcFg(IntactAov.DepthPixels[(y - 2) * SafeRes + x].R) && IsValidGcFg(IntactAov.DepthPixels[(y + 2) * SafeRes + x].R))
						{
							++Report.IntactRootProxyPinholePixels;
						}
					}
					else if (IsValidGcFg(D1))
					{
						const float DiffMm = FMath::Abs(D0 - D1) * 10.0f;
						if (FMath::IsFinite(DiffMm))
						{
							PopSamplesMm.Add(DiffMm);
							++PopSamples;
						}
					}
				}
			}
		}
		if (PopSamplesMm.Num() > 0)
		{
			// Use P95 pop so localized 2-5% seam cracks or chunk offsets are never diluted below noise floor by arithmetic mean!
			PopSamplesMm.Sort();
			const int32 P95Idx = FMath::Clamp((PopSamplesMm.Num() * 95) / 100, 0, PopSamplesMm.Num() - 1);
			Report.RootProxyToCollectionSurfacePopMm = PopSamplesMm[P95Idx];
		}
		else if (IntactFgCount > 0 && WokenFgCount > 0)
		{
			// Both passes rendered visible geometry with ZERO pixel overlap -> gross misalignment between RootProxy and Collection!
			Report.RootProxyToCollectionSurfacePopMm = Span * 10.0f;
		}

		// Compute true fractured shard dispersion (live span minus rest collection span, clamped >= 0; 0.0 cm when intact!)
		if (Bounds.IsValid && RestCol)
		{
			FBox RestLocalBounds(ForceInit);
			if (const TSharedPtr<FGeometryCollection, ESPMode::ThreadSafe> ColData = RestCol->GetGeometryCollection(); ColData.IsValid())
			{
				const int32 NumXfs = ColData->Transform.Num();
				TArray<FTransform> GlobalRestXfs;
				GlobalRestXfs.SetNum(NumXfs);
				TArray<uint8> ComputedXfs;
				ComputedXfs.SetNumZeroed(NumXfs);
				for (int32 ti = 0; ti < NumXfs; ++ti)
				{
					if (ComputedXfs[ti]) continue;
					TArray<int32, TInlineAllocator<16>> Chain;
					int32 Cur = ti;
					int32 Guard = 0;
					while (Cur != INDEX_NONE && Cur >= 0 && Cur < NumXfs && !ComputedXfs[Cur] && Guard++ < 512)
					{
						Chain.Add(Cur);
						const int32 ParentIdx = ColData->Parent.IsValidIndex(Cur) ? ColData->Parent[Cur] : INDEX_NONE;
						if (ParentIdx == Cur) break;
						Cur = ParentIdx;
					}
					for (int32 k = Chain.Num() - 1; k >= 0; --k)
					{
						const int32 Idx = Chain[k];
						const FTransform LocalXf(ColData->Transform[Idx]);
						const int32 ParentIdx = ColData->Parent.IsValidIndex(Idx) ? ColData->Parent[Idx] : INDEX_NONE;
						if (ParentIdx != INDEX_NONE && GlobalRestXfs.IsValidIndex(ParentIdx) && ComputedXfs[ParentIdx])
						{
							GlobalRestXfs[Idx] = LocalXf * GlobalRestXfs[ParentIdx];
						}
						else
						{
							GlobalRestXfs[Idx] = LocalXf;
						}
						ComputedXfs[Idx] = 1;
					}
				}
				const FTransform GcWorldXf = GCComp->GetComponentTransform();
				for (int32 vi = 0; vi < ColData->Vertex.Num(); ++vi)
				{
					const int32 BoneIdx = ColData->BoneMap.IsValidIndex(vi) ? ColData->BoneMap[vi] : INDEX_NONE;
					FVector P = FVector(ColData->Vertex[vi]);
					if (GlobalRestXfs.IsValidIndex(BoneIdx))
					{
						P = GlobalRestXfs[BoneIdx].TransformPosition(P);
					}
					RestLocalBounds += GcWorldXf.TransformPosition(P);
				}
			}
			const double RestDiagCm = RestLocalBounds.IsValid ? RestLocalBounds.GetSize().Size() : Bounds.GetSize().Size();
			const double LiveDiagCm = Bounds.GetSize().Size();
			Report.FracturedShardDispersionSpanCm = static_cast<float>(FMath::Max(0.0, LiveDiagCm - RestDiagCm));
		}

		if (!OptionalDiagnosticStripPngPath.IsEmpty() && IntactAov.Width > 0)
		{
			const FString Footer = FString::Printf(
				TEXT("DESTRUCTIBLE: PINHOLES=%d POP=%.2fMM INT_FALLBACK=%s SPAN=%.1fCM"),
				Report.IntactRootProxyPinholePixels,
				Report.RootProxyToCollectionSurfacePopMm,
				Report.bInternalFractureFaceFallbackDetected ? TEXT("YES") : TEXT("NO"),
				Report.FracturedShardDispersionSpanCm);

			if (ComposeDiagnosticStripPng(
				OptionalDiagnosticStripPngPath,
				IntactAov,
				&IntactGeom,
				nullptr,
				nullptr,
				nullptr,
				nullptr,
				Report.bFallbackMaterialDetected || Report.bInternalFractureFaceFallbackDetected,
				Footer))
			{
				Report.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(OptionalDiagnosticStripPngPath);
			}
		}

		const bool bHasBothFg = (IntactFgCount > 0 && WokenFgCount > 0);
		Report.bSuccess = (IntactGeom.WorldPositions.Num() > 0 && bCapturedBothAovs && bHasBothFg);
		if (bCapturedBothAovs && !bHasBothFg)
		{
			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — Destructible] %s (RHI=%s) FAILED: Pass rendered zero foreground pixels (IntactFgPx=%d, WokenFgPx=%d) | IntactPinholes=%d ProxyToGCPop=%.2fmm InternalFaceFallback=%s DispersionSpan=%.1fcm"),
				*TargetGeometryCollectionOrComponent->GetName(),
				Report.bUsedHardwareRhi ? TEXT("GPU") : TEXT("CPU"),
				IntactFgCount,
				WokenFgCount,
				Report.IntactRootProxyPinholePixels,
				Report.RootProxyToCollectionSurfacePopMm,
				Report.bInternalFractureFaceFallbackDetected ? TEXT("YES") : TEXT("NO"),
				Report.FracturedShardDispersionSpanCm);
		}
		else
		{
			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — Destructible] %s (RHI=%s) | IntactFgPx=%d WokenFgPx=%d | IntactPinholes=%d ProxyToGCPop=%.2fmm InternalFaceFallback=%s DispersionSpan=%.1fcm"),
				*TargetGeometryCollectionOrComponent->GetName(),
				Report.bUsedHardwareRhi ? TEXT("GPU") : TEXT("CPU"),
				IntactFgCount,
				WokenFgCount,
				Report.IntactRootProxyPinholePixels,
				Report.RootProxyToCollectionSurfacePopMm,
				Report.bInternalFractureFaceFallbackDetected ? TEXT("YES") : TEXT("NO"),
				Report.FracturedShardDispersionSpanCm);
		}

		return Report;
	}
}

#endif // ADO_WITH_GEOMETRY_COLLECTION
