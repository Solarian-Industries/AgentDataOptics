// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_Destructible.h"

#if ADO_WITH_GEOMETRY_COLLECTION

#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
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
		for (int32 m = 1; m < GCComp->GetNumMaterials(); ++m)
		{
			UMaterialInterface* Mat = GCComp->GetMaterial(m);
			UMaterial* BaseMat = Mat ? Mat->GetMaterial() : nullptr;
			const bool bIsBad = !BaseMat ||
				BaseMat == DefaultSurf ||
				BaseMat->GetName().Contains(TEXT("WorldGridMaterial")) ||
				BaseMat->GetName().Equals(TEXT("DefaultMaterial"), ESearchCase::IgnoreCase) ||
				(!BaseMat->bUsedAsSpecialEngineMaterial && !BaseMat->GetUsageByFlag(MATUSAGE_GeometryCollections));
			if (bIsBad)
			{
				Report.bInternalFractureFaceFallbackDetected = true;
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
			FCaptureSession::SoftwareRasterizeAovFrame({ &IntactGeom }, CamLoc, CamRot, /*bOrtho=*/false, FovDeg, SafeRes, IntactAov);
			WokenAov = IntactAov;
			bCapturedBothAovs = (IntactAov.DepthPixels.Num() == SafeRes * SafeRes);
		}

		const float MaxFgD = Dist * 3.5f;
		auto IsValidGcFg = [MaxFgD](float Val) -> bool
		{
			return FMath::IsFinite(Val) && Val > 0.5f && Val < MaxFgD;
		};
		int32 IntactFgCount = 0;
		int32 WokenFgCount = 0;
		int32 PopSamples = 0;
		double PopSumMm = 0.0;
		if (IntactAov.DepthPixels.Num() == SafeRes * SafeRes && WokenAov.DepthPixels.Num() == SafeRes * SafeRes)
		{
			const int32 TotalPx = SafeRes * SafeRes;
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
						PopSumMm += FMath::Abs(D0 - D1) * 10.0;
						++PopSamples;
					}
				}
			}
		}
		if (PopSamples > 0)
		{
			Report.RootProxyToCollectionSurfacePopMm = static_cast<float>(PopSumMm / static_cast<double>(PopSamples));
		}
		if (Bounds.IsValid)
		{
			Report.FracturedShardDispersionSpanCm = static_cast<float>(Bounds.GetSize().Size());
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
