// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_Destructible.h"

#if ADO_WITH_GEOMETRY_COLLECTION

#include "ADO/ADO_OpticsShared.h"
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
#include "HAL/IConsoleManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"
#include "MaterialShared.h"
#include "Misc/App.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "PreviewScene.h"
#include "RHI.h"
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

		// Two-pass material validation (matching ADO_MultiComponent.cpp):
		// Pass 1 runs BEFORE PrepareFrameForComponents / SendAllEndOfFrameUpdates so SceneProxy creation
		// cannot call CheckMaterialUsage_Concurrent on the Editor GameThread and silently mutate missing
		// MATUSAGE_GeometryCollections / MATUSAGE_InstancedStaticMeshes / MATUSAGE_StaticMesh flags!
		Report.bFallbackMaterialDetected = CheckComponentHasFallbackOrInvalidMaterial(GCComp, /*bVerifyRuntimeShaderMap=*/false);
		const UMaterial* DefaultSurf = UMaterial::GetDefaultMaterial(MD_Surface);
		EShaderPlatform QuerySP = GMaxRHIShaderPlatform;
		if (EvalWorld)
		{
			const EShaderPlatform WorldSP = GetFeatureLevelShaderPlatform(EvalWorld->GetFeatureLevel());
			if (WorldSP != SP_NumPlatforms)
			{
				QuerySP = WorldSP;
			}
		}
		auto IsBadGcMaterialReadOnly = [DefaultSurf](
			UMaterialInterface* Mat,
			bool bRequireGcUsage,
			bool bRequireIsmUsage,
			bool bRequireStaticMeshUsage,
			bool bAllowNaniteForStaticMesh) -> bool
		{
			UMaterial* BaseMat = Mat ? Mat->GetMaterial() : nullptr;
			if (!BaseMat || BaseMat == DefaultSurf) return true;
			const FString Name = BaseMat->GetName();
			if (Name.Contains(TEXT("WorldGridMaterial")) || Name.Equals(TEXT("DefaultMaterial"), ESearchCase::IgnoreCase)) return true;
			if (!BaseMat->bUsedAsSpecialEngineMaterial)
			{
				if (bRequireGcUsage && !BaseMat->GetUsageByFlag(MATUSAGE_GeometryCollections)) return true;
				if (bRequireIsmUsage && !BaseMat->GetUsageByFlag(MATUSAGE_InstancedStaticMeshes)) return true;
				if (bRequireStaticMeshUsage && !BaseMat->GetUsageByFlag(MATUSAGE_StaticMesh) &&
					!(bAllowNaniteForStaticMesh && BaseMat->GetUsageByFlag(MATUSAGE_Nanite)))
				{
					return true;
				}
			}
			return false;
		};
		auto HasIncompleteGpuShaderMap = [QuerySP](UMaterialInterface* Mat) -> bool
		{
			if (!Mat) return true;
			const FMaterialResource* MatRes = Mat->GetMaterialResource(QuerySP);
			return (!MatRes || !MatRes->IsGameThreadShaderMapComplete());
		};

		// Inspect exact FGeometryCollection::Internal + MaterialID arrays so internal fracture faces are checked
		// on their true material slots (handles single-material collections at slot 0 and avoids false-flagging
		// multi-material exterior slots m >= 1). Also check active RootProxyData materials according to the
		// actual custom renderer class (UGeometryCollectionISMPoolRenderer -> MATUSAGE_InstancedStaticMeshes;
		// UGeometryCollectionRootProxyRenderer -> MATUSAGE_StaticMesh or MATUSAGE_Nanite; native/null -> skipped).
		const UGeometryCollection* RestCol = GCComp->GetRestCollection();
		TSet<int32> InternalMatSlots;
		bool bInspectedInternalFlags = false;
		TArray<UMaterialInterface*> ActiveProxyMats;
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
						if (ColData->Visible.IsValidIndex(f) && !ColData->Visible[f]) continue;
						if (ColData->Internal[f])
						{
							InternalMatSlots.Add(ColData->MaterialID[f]);
						}
					}
				}
			}

			// Resolve effective custom renderer (matches GeometryCollectionComponent.cpp:3698)
			UClass* EffectiveCustomRendererClass = nullptr;
			if (IGeometryCollectionExternalRenderInterface* LiveCustom = GCComp->GetCustomRenderer())
			{
				if (UObject* LiveCustomObj = Cast<UObject>(LiveCustom))
				{
					EffectiveCustomRendererClass = LiveCustomObj->GetClass();
				}
			}
			if (!EffectiveCustomRendererClass)
			{
				bool bOverrideCustom = false;
				if (const FBoolProperty* OverProp = FindFProperty<FBoolProperty>(UGeometryCollectionComponent::StaticClass(), TEXT("bOverrideCustomRenderer")))
				{
					bOverrideCustom = OverProp->GetPropertyValue_InContainer(GCComp);
				}
				if (bOverrideCustom)
				{
					if (const FObjectPropertyBase* TypeProp = CastField<FObjectPropertyBase>(UGeometryCollectionComponent::StaticClass()->FindPropertyByName(TEXT("CustomRendererType"))))
					{
						EffectiveCustomRendererClass = Cast<UClass>(TypeProp->GetObjectPropertyValue_InContainer(GCComp));
					}
				}
				else if (const FObjectPropertyBase* RestTypeProp = CastField<FObjectPropertyBase>(UGeometryCollection::StaticClass()->FindPropertyByName(TEXT("CustomRendererType"))))
				{
					EffectiveCustomRendererClass = Cast<UClass>(RestTypeProp->GetObjectPropertyValue_InContainer(RestCol));
				}
			}
			// If an intact GC already created a native SceneProxy, custom rendering is forced off (e.g. ForceNativeRendering).
			const bool bNativeForcedOnIntact = (GCComp->SceneProxy != nullptr) && !GCComp->IsRootBroken() && !GCComp->IsForceBrokenForCustomRenderer();
			if (EffectiveCustomRendererClass != nullptr && !bNativeForcedOnIntact && RestCol->RootProxyData.ProxyMeshes.Num() > 0)
			{
				const FString RendererName = EffectiveCustomRendererClass->GetName();
				const bool bRendererUsesIsm = RendererName.Contains(TEXT("ISM"));
				const bool bRendererUsesStaticMeshProxy = !bRendererUsesIsm && RendererName.Contains(TEXT("RootProxy"));
				const IConsoleVariable* NaniteCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Nanite"));
				const IConsoleVariable* NaniteProjCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Nanite.ProjectEnabled"));
				const bool bNaniteEnabled = (!NaniteCVar || NaniteCVar->GetInt() != 0) && (!NaniteProjCVar || NaniteProjCVar->GetInt() != 0);

				for (int32 pIdx = 0; pIdx < RestCol->RootProxyData.ProxyMeshes.Num(); ++pIdx)
				{
					const UStaticMesh* ProxySM = RestCol->RootProxyData.ProxyMeshes[pIdx].Get();
					if (!ProxySM) continue;
					const bool bProxyNanite = bNaniteEnabled && ProxySM->HasValidNaniteData();
					const TArray<FStaticMaterial>& StaticMats = ProxySM->GetStaticMaterials();
					const bool bHasOverrides = RestCol->RootProxyData.MeshOverrideMaterials.IsValidIndex(pIdx);
					for (int32 sIdx = 0; sIdx < StaticMats.Num(); ++sIdx)
					{
						UMaterialInterface* ProxyMat = (bHasOverrides && RestCol->RootProxyData.MeshOverrideMaterials[pIdx].Materials.IsValidIndex(sIdx) &&
							RestCol->RootProxyData.MeshOverrideMaterials[pIdx].Materials[sIdx] != nullptr)
							? RestCol->RootProxyData.MeshOverrideMaterials[pIdx].Materials[sIdx].Get()
							: StaticMats[sIdx].MaterialInterface.Get();
						if (IsBadGcMaterialReadOnly(ProxyMat, /*bRequireGcUsage=*/false, bRendererUsesIsm, bRendererUsesStaticMeshProxy, bProxyNanite))
						{
							Report.bFallbackMaterialDetected = true;
						}
						if (ProxyMat)
						{
							ActiveProxyMats.AddUnique(ProxyMat);
						}
					}
				}
			}
		}

		if (bInspectedInternalFlags)
		{
			for (int32 SlotIdx : InternalMatSlots)
			{
				UMaterialInterface* Mat = (SlotIdx >= 0 && SlotIdx < GCComp->GetNumMaterials()) ? GCComp->GetMaterial(SlotIdx) : nullptr;
				if (IsBadGcMaterialReadOnly(Mat, /*bRequireGcUsage=*/true, /*bRequireIsmUsage=*/false, /*bRequireStaticMeshUsage=*/false, /*bAllowNaniteForStaticMesh=*/false))
				{
					Report.bInternalFractureFaceFallbackDetected = true;
				}
			}
		}
		else
		{
			for (int32 m = 1; m < GCComp->GetNumMaterials(); ++m)
			{
				if (IsBadGcMaterialReadOnly(GCComp->GetMaterial(m), /*bRequireGcUsage=*/true, /*bRequireIsmUsage=*/false, /*bRequireStaticMeshUsage=*/false, /*bAllowNaniteForStaticMesh=*/false))
				{
					Report.bInternalFractureFaceFallbackDetected = true;
				}
			}
		}

		FCaptureSession Session(EvalWorld, SafeRes);
		Report.bUsedHardwareRhi = Session.HasHardwareRhi();
		const bool bVerifyGpuShaderMap = Session.HasHardwareRhi() && !GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender();
#if WITH_EDITOR
		// Submit any pending on-demand shaders on active RootProxy materials BEFORE PrepareFrameForComponents
		// calls FinishAllCompilation(), so valid freshly-loaded proxy materials are never false-flagged.
		if (bVerifyGpuShaderMap)
		{
			for (UMaterialInterface* ProxyMat : ActiveProxyMats)
			{
				if (IsValid(ProxyMat))
				{
					ProxyMat->EnsureIsComplete();
				}
			}
		}
#endif
		Session.PrepareFrameForComponents({ GCComp });

		// Pass 2 (Hardware RHI only, AFTER PrepareFrameForComponents finishes shader compilation):
		// verify runtime GPU shader-map completeness on GCComp, internal slots, and active RootProxy materials.
		if (bVerifyGpuShaderMap)
		{
			if (CheckComponentHasFallbackOrInvalidMaterial(GCComp, /*bVerifyRuntimeShaderMap=*/true))
			{
				Report.bFallbackMaterialDetected = true;
			}
			for (UMaterialInterface* ProxyMat : ActiveProxyMats)
			{
				if (!IsValid(ProxyMat) || HasIncompleteGpuShaderMap(ProxyMat))
				{
					Report.bFallbackMaterialDetected = true;
				}
			}
			if (bInspectedInternalFlags)
			{
				for (int32 SlotIdx : InternalMatSlots)
				{
					UMaterialInterface* Mat = (SlotIdx >= 0 && SlotIdx < GCComp->GetNumMaterials()) ? GCComp->GetMaterial(SlotIdx) : nullptr;
					if (HasIncompleteGpuShaderMap(Mat))
					{
						Report.bInternalFractureFaceFallbackDetected = true;
					}
				}
			}
			else
			{
				for (int32 m = 1; m < GCComp->GetNumMaterials(); ++m)
				{
					if (HasIncompleteGpuShaderMap(GCComp->GetMaterial(m)))
					{
						Report.bInternalFractureFaceFallbackDetected = true;
					}
				}
			}
		}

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

		// 4 complementary actor-oriented angles (FrontOblique, RearOblique, SideOblique, UnderOblique) so
		// rear/side/underside RootProxy cracks, missing back faces, and fracture pops never hide behind a single view.
		const FTransform GcOrientXf = GCComp->GetComponentTransform();
		FVector GcRight = GcOrientXf.TransformVectorNoScale(FVector::ForwardVector).GetSafeNormal();
		FVector GcFwd = GcOrientXf.TransformVectorNoScale(FVector::RightVector).GetSafeNormal();
		FVector GcUp = GcOrientXf.TransformVectorNoScale(FVector::UpVector).GetSafeNormal();
		if (GcUp.IsNearlyZero()) GcUp = FVector::UpVector;
		if (GcFwd.IsNearlyZero()) GcFwd = FVector::RightVector;
		GcFwd = (GcFwd - GcUp * FVector::DotProduct(GcFwd, GcUp)).GetSafeNormal();
		if (GcFwd.IsNearlyZero()) GcFwd = FVector::RightVector;
		GcRight = FVector::CrossProduct(GcFwd, GcUp).GetSafeNormal();
		if (GcRight.IsNearlyZero()) GcRight = FVector::ForwardVector;

		struct FDestructibleViewSpec
		{
			const TCHAR* Name;
			FVector CamLoc;
			FRotator CamRot;
		};
		auto MakeDestructibleView = [&](const TCHAR* ViewName, double RightMul, double FwdMul, double UpSpanMul) -> FDestructibleViewSpec
		{
			const FVector Loc = Center + GcRight * (static_cast<double>(Dist) * RightMul) +
				GcFwd * (static_cast<double>(Dist) * FwdMul) +
				GcUp * (static_cast<double>(Span) * UpSpanMul);
			const FVector Look = (Center - Loc).GetSafeNormal();
			const FRotator Rot = FRotationMatrix::MakeFromXZ(Look, GcUp).Rotator();
			return { ViewName, Loc, Rot };
		};
		const FDestructibleViewSpec DestructibleViews[4] = {
			MakeDestructibleView(TEXT("FrontOblique"),  0.55,  0.85,  0.35),
			MakeDestructibleView(TEXT("RearOblique"),  -0.55, -0.85,  0.35),
			MakeDestructibleView(TEXT("SideOblique"),   0.85, -0.55,  0.35),
			MakeDestructibleView(TEXT("UnderOblique"), -0.45,  0.75, -0.48),
		};

		// Gate software depth-proxy strictly on PURELY translucent components/proxies so mixed opaque+translucent
		// destructibles (e.g. opaque stone shell + translucent internal crystal slot) NEVER paint over real GPU pinholes!
		const bool bGcIsPurelyTranslucent = IsComponentPurelyTranslucentMaterial(GCComp);
		bool bRootProxyIsPurelyTranslucent = bGcIsPurelyTranslucent;
		if (ActiveProxyMats.Num() > 0)
		{
			bRootProxyIsPurelyTranslucent = true;
			for (const UMaterialInterface* ProxyMat : ActiveProxyMats)
			{
				if (!IsValid(ProxyMat) || !IsTranslucentBlendMode(ProxyMat->GetBlendMode()))
				{
					bRootProxyIsPurelyTranslucent = false;
					break;
				}
			}
		}

		// Extract RootProxy geometry once for -NullRHI AND hardware-RHI purely-translucent RootProxy depth-proxy overlays.
		TArray<FActualGpuMeshReadbackData> ProxyGeoms;
		TArray<const FActualGpuMeshReadbackData*> ProxyGeomPtrs;
		if ((!Session.HasHardwareRhi() || bRootProxyIsPurelyTranslucent) && RestCol && RestCol->RootProxyData.ProxyMeshes.Num() > 0)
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

		TWeakObjectPtr<UGeometryCollectionComponent> WeakGCComp(GCComp);
		TWeakObjectPtr<UWorld> WeakEvalWorld(EvalWorld);

		// UE 5.9 UGeometryCollectionComponent renders RootProxy & intact/broken meshes through
		// UGeometryCollectionISMPoolRenderer -> UISMPoolComponent -> UInstancedStaticMeshComponents (or AISMPoolActor).
		// Include only GCComp, its attached children, and UInstancedStaticMeshComponents belonging to GCComp's ISMPool
		// renderer / per-level AISMPoolActor so unrelated sibling components on Owner never pollute the capture!
		auto CollectGcRenderComponents = [&]() -> TArray<UPrimitiveComponent*>
		{
			TArray<UPrimitiveComponent*> Comps;
			UGeometryCollectionComponent* LiveGC = WeakGCComp.Get();
			UWorld* LiveWorld = WeakEvalWorld.Get();
			if (!IsValid(LiveGC)) return Comps;
			Comps.Add(LiveGC);
			TArray<USceneComponent*> AttachedChildren;
			LiveGC->GetChildrenComponents(true, AttachedChildren);
			for (USceneComponent* Child : AttachedChildren)
			{
				if (UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(Child))
				{
					Comps.AddUnique(Prim);
				}
			}
			UObject* CustomRendererObj = Cast<UObject>(LiveGC->GetCustomRenderer());
			if (AActor* Owner = LiveGC->GetOwner())
			{
				TInlineComponentArray<UInstancedStaticMeshComponent*> OwnerIsms(Owner);
				for (UInstancedStaticMeshComponent* Ism : OwnerIsms)
				{
					if (!Ism || !Ism->IsVisible()) continue;
					if (Ism->IsIn(LiveGC) || (CustomRendererObj && Ism->IsIn(CustomRendererObj)))
					{
						Comps.AddUnique(Ism);
					}
				}
			}
			if (IsValid(LiveWorld))
			{
				// UE 5.9 UGeometryCollectionISMPoolRenderer hosts game-world ISMCs on a per-level AISMPoolActor.
				// Include visible UInstancedStaticMeshComponents from ISMPool actors in GCComp's level;
				// restrict broader GeometryCollection actor match to isolated TransientScene.
				ULevel* CompLevel = LiveGC->GetComponentLevel();
				for (TActorIterator<AActor> It(LiveWorld); It; ++It)
				{
					AActor* Act = *It;
					if (!Act || Act == LiveGC->GetOwner()) continue;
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

		const float MaxFgD = Dist * 3.5f;
		auto IsValidGcFg = [MaxFgD](float Val) -> bool
		{
			return FMath::IsFinite(Val) && Val > 0.5f && Val < MaxFgD;
		};

		FAovFrame WorstViewIntactAov;
		float WorstViewScore = -1.0f;
		int32 TotalIntactFgCount = 0;
		int32 TotalWokenFgCount = 0;
		int32 CapturedViewPairs = 0;

		auto EvaluateViewPair = [&](const FDestructibleViewSpec& View, const FAovFrame& IntactAov, const FAovFrame& WokenAov)
		{
			int32 ViewIntactFg = 0;
			int32 ViewWokenFg = 0;
			int32 ViewPinholes = 0;
			TArray<float> ViewPopMm;
			if (IntactAov.DepthPixels.Num() == SafeRes * SafeRes && WokenAov.DepthPixels.Num() == SafeRes * SafeRes)
			{
				const int32 TotalPx = SafeRes * SafeRes;
				ViewPopMm.Reserve(TotalPx / 4);
				for (int32 i = 0; i < TotalPx; ++i)
				{
					if (IsValidGcFg(IntactAov.DepthPixels[i].R)) ++ViewIntactFg;
					if (IsValidGcFg(WokenAov.DepthPixels[i].R)) ++ViewWokenFg;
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
								++ViewPinholes;
							}
						}
						else if (IsValidGcFg(D1))
						{
							const float DiffMm = FMath::Abs(D0 - D1) * 10.0f;
							if (FMath::IsFinite(DiffMm))
							{
								ViewPopMm.Add(DiffMm);
							}
						}
					}
				}
			}
			float ViewPopP95Mm = 0.0f;
			if (ViewPopMm.Num() > 0)
			{
				// Use P95 pop so localized 2-5% seam cracks or chunk offsets are never diluted below noise floor by arithmetic mean!
				ViewPopMm.Sort();
				const int32 P95Idx = FMath::Clamp((ViewPopMm.Num() * 95) / 100, 0, ViewPopMm.Num() - 1);
				ViewPopP95Mm = ViewPopMm[P95Idx];
			}
			else if (ViewIntactFg > 0 && ViewWokenFg > 0)
			{
				// Both passes rendered visible geometry with ZERO pixel overlap -> gross misalignment between RootProxy and Collection!
				ViewPopP95Mm = Span * 10.0f;
			}

			TotalIntactFgCount += ViewIntactFg;
			TotalWokenFgCount += ViewWokenFg;
			Report.IntactRootProxyPinholePixels += ViewPinholes;
			Report.RootProxyToCollectionSurfacePopMm = FMath::Max(Report.RootProxyToCollectionSurfacePopMm, ViewPopP95Mm);

			const float ViewScore = ViewPopP95Mm + static_cast<float>(ViewPinholes) * 2.0f;
			if (WorstViewIntactAov.Width == 0 || ViewScore > WorstViewScore)
			{
				WorstViewScore = ViewScore;
				WorstViewIntactAov = IntactAov;
			}
			(void)View;
		};

		if (Session.HasHardwareRhi())
		{
			const bool bPrevForceBroken = GCComp->IsForceBrokenForCustomRenderer();
			const bool bPrevTickEnabled = GCComp->PrimaryComponentTick.IsTickFunctionEnabled();
			ON_SCOPE_EXIT
			{
				if (UGeometryCollectionComponent* LiveGC = WeakGCComp.Get(); IsValid(LiveGC))
				{
					LiveGC->ForceBrokenForCustomRenderer(bPrevForceBroken);
					LiveGC->PrimaryComponentTick.SetTickFunctionEnable(bPrevTickEnabled);
				}
				if (UWorld* LiveWorld = WeakEvalWorld.Get(); IsValid(LiveWorld))
				{
					LiveWorld->SendAllEndOfFrameUpdates();
				}
				FlushRenderingCommands();
			};

			// Pass A: Capture all 4 angles in Intact mode first (avoids 4x ForceBroken state toggles)
			GCComp->ForceBrokenForCustomRenderer(false);
			if (TransientScene.IsValid())
			{
				GCComp->TickComponent(0.016f, LEVELTICK_All, nullptr);
			}
			if (!WeakGCComp.IsValid())
			{
				Report.SummaryLog = TEXT("[AgentDataOptics — Destructible] Failed: GeometryCollectionComponent was destroyed during intact tick.");
				return Report;
			}
			if (UWorld* LiveWorld = WeakEvalWorld.Get(); IsValid(LiveWorld)) LiveWorld->SendAllEndOfFrameUpdates();
			FlushRenderingCommands();
			const TArray<UPrimitiveComponent*> IntactComps = CollectGcRenderComponents();
			Session.WarmupVirtualTextures(IntactComps, DestructibleViews[0].CamLoc, DestructibleViews[0].CamRot, /*bOrtho=*/false, FovDeg, 2);

			FActualGpuMeshReadbackData LiveIntactGeom;
			if (bRootProxyIsPurelyTranslucent && ProxyGeomPtrs.Num() == 0)
			{
				Session.InvalidateComponentCache(GCComp);
				if (const FActualGpuMeshReadbackData* IG = Session.GetOrReadGeometry(GCComp))
				{
					LiveIntactGeom = *IG;
				}
			}

			FAovFrame IntactAovs[4];
			bool bGotIntact[4] = { false, false, false, false };
			for (int32 v = 0; v < 4; ++v)
			{
				if (TransientScene.IsValid())
				{
					TransientScene->SetLightDirection(FRotator(-35.0f, static_cast<float>(DestructibleViews[v].CamRot.Yaw) + 25.0f, 0.0f));
					TransientScene->SetSkyBrightness(1.2f);
				}
				bGotIntact[v] = Session.CaptureAovFrame(
					IntactComps, DestructibleViews[v].CamLoc, DestructibleViews[v].CamRot,
					/*bOrtho=*/false, FovDeg, /*bBase=*/true, /*bHdr=*/true, IntactAovs[v]);
				if (!WeakGCComp.IsValid())
				{
					Report.SummaryLog = TEXT("[AgentDataOptics — Destructible] Failed: GeometryCollectionComponent was destroyed during intact capture.");
					return Report;
				}
				if (bGotIntact[v] && bRootProxyIsPurelyTranslucent)
				{
					const FActualGpuMeshReadbackData& FallbackIntact = (LiveIntactGeom.WorldPositions.Num() > 0) ? LiveIntactGeom : IntactGeom;
					const TArray<const FActualGpuMeshReadbackData*>& IntactSwGeoms = (ProxyGeomPtrs.Num() > 0)
						? ProxyGeomPtrs
						: TArray<const FActualGpuMeshReadbackData*>{ &FallbackIntact };
					MergeSoftwareTranslucentIntoAovFrame(
						IntactAovs[v], IntactSwGeoms, DestructibleViews[v].CamLoc, DestructibleViews[v].CamRot,
						/*bOrthographic=*/false, FovDeg, SafeRes, MaxFgD, /*bPreserveExistingHdr=*/true);
				}
			}

			// Pass B: Capture all 4 angles in Woken / Collection mode
			GCComp->ForceBrokenForCustomRenderer(true);
			if (TransientScene.IsValid())
			{
				GCComp->TickComponent(0.016f, LEVELTICK_All, nullptr);
			}
			if (!WeakGCComp.IsValid())
			{
				Report.SummaryLog = TEXT("[AgentDataOptics — Destructible] Failed: GeometryCollectionComponent was destroyed during woken tick.");
				return Report;
			}
			if (UWorld* LiveWorld = WeakEvalWorld.Get(); IsValid(LiveWorld)) LiveWorld->SendAllEndOfFrameUpdates();
			FlushRenderingCommands();
			const TArray<UPrimitiveComponent*> BrokenComps = CollectGcRenderComponents();

			// Re-read live post-break GeometryCollection shard transforms after ForceBrokenForCustomRenderer(true) + tick
			// so purely translucent woken depth overlays match actual woken shards instead of pre-break IntactGeom.
			FActualGpuMeshReadbackData WokenGeom;
			if (bGcIsPurelyTranslucent)
			{
				Session.InvalidateComponentCache(GCComp);
				if (const FActualGpuMeshReadbackData* WG = Session.GetOrReadGeometry(GCComp))
				{
					WokenGeom = *WG;
				}
			}

			for (int32 v = 0; v < 4; ++v)
			{
				if (TransientScene.IsValid())
				{
					TransientScene->SetLightDirection(FRotator(-35.0f, static_cast<float>(DestructibleViews[v].CamRot.Yaw) + 25.0f, 0.0f));
					TransientScene->SetSkyBrightness(1.2f);
				}
				FAovFrame WokenAov;
				const bool bGotWoken = Session.CaptureAovFrame(
					BrokenComps, DestructibleViews[v].CamLoc, DestructibleViews[v].CamRot,
					/*bOrtho=*/false, FovDeg, /*bBase=*/true, /*bHdr=*/true, WokenAov);
				if (!WeakGCComp.IsValid())
				{
					Report.SummaryLog = TEXT("[AgentDataOptics — Destructible] Failed: GeometryCollectionComponent was destroyed during woken capture.");
					return Report;
				}
				if (bGotWoken && bGcIsPurelyTranslucent && WokenGeom.WorldPositions.Num() > 0)
				{
					MergeSoftwareTranslucentIntoAovFrame(
						WokenAov, { &WokenGeom }, DestructibleViews[v].CamLoc, DestructibleViews[v].CamRot,
						/*bOrthographic=*/false, FovDeg, SafeRes, MaxFgD, /*bPreserveExistingHdr=*/true);
				}
				if (bGotIntact[v] && bGotWoken)
				{
					++CapturedViewPairs;
					EvaluateViewPair(DestructibleViews[v], IntactAovs[v], WokenAov);
				}
			}
		}
		else
		{
			// Under -NullRHI, rasterize RootProxyData.ProxyMeshes for IntactAov when present across all 4 angles.
			for (int32 v = 0; v < 4; ++v)
			{
				FAovFrame IntactAov, WokenAov;
				if (ProxyGeomPtrs.Num() > 0)
				{
					FCaptureSession::SoftwareRasterizeAovFrame(ProxyGeomPtrs, DestructibleViews[v].CamLoc, DestructibleViews[v].CamRot, /*bOrtho=*/false, FovDeg, SafeRes, IntactAov);
					FCaptureSession::SoftwareRasterizeAovFrame({ &IntactGeom }, DestructibleViews[v].CamLoc, DestructibleViews[v].CamRot, /*bOrtho=*/false, FovDeg, SafeRes, WokenAov);
				}
				else
				{
					FCaptureSession::SoftwareRasterizeAovFrame({ &IntactGeom }, DestructibleViews[v].CamLoc, DestructibleViews[v].CamRot, /*bOrtho=*/false, FovDeg, SafeRes, IntactAov);
					WokenAov = IntactAov;
				}
				if (IntactAov.DepthPixels.Num() == SafeRes * SafeRes && WokenAov.DepthPixels.Num() == SafeRes * SafeRes)
				{
					++CapturedViewPairs;
					EvaluateViewPair(DestructibleViews[v], IntactAov, WokenAov);
				}
			}
		}

		const bool bCapturedBothAovs = (CapturedViewPairs == 4);
		const int32 IntactFgCount = TotalIntactFgCount;
		const int32 WokenFgCount = TotalWokenFgCount;
		const FAovFrame& IntactAov = WorstViewIntactAov;

		// Compute rotation-invariant fractured shard dispersion (2 * max centroid radius: live minus rest, clamped >= 0)
		// over the exact same GeometryGroup vertex set so rigid rotations yield 0.0 cm instead of AABB diagonal inflation!
		if (Bounds.IsValid && RestCol && WeakGCComp.IsValid())
		{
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
				const int32 NumVerts = ColData->Vertex.Num();
				const int32 NumGeoms = ColData->NumElements(FGeometryCollection::GeometryGroup);
				TArray<FVector> RestPts;
				TArray<FVector> LivePts;
				RestPts.Reserve(NumVerts);
				LivePts.Reserve(NumVerts);
				FVector RestSum = FVector::ZeroVector;
				FVector LiveSum = FVector::ZeroVector;
				for (int32 g = 0; g < NumGeoms; ++g)
				{
					const int32 BoneIdx = ColData->TransformIndex[g];
					if (!GlobalRestXfs.IsValidIndex(BoneIdx)) continue;
					const FTransform BoneRestWorldXf = GlobalRestXfs[BoneIdx] * GcWorldXf;
					const int32 VStart = FMath::Max(ColData->VertexStart[g], 0);
					const int32 VCount = FMath::Max(ColData->VertexCount[g], 0);
					for (int32 vi = VStart; vi < VStart + VCount && vi < NumVerts; ++vi)
					{
						if (!IntactGeom.WorldPositions.IsValidIndex(vi)) continue;
						if (IntactGeom.ValidSectionVertexMask.IsValidIndex(vi) && !IntactGeom.ValidSectionVertexMask[vi]) continue;
						const FVector& LiveP = IntactGeom.WorldPositions[vi];
						const FVector RestP = BoneRestWorldXf.TransformPosition(FVector(ColData->Vertex[vi]));
						if (LiveP.ContainsNaN() || RestP.ContainsNaN()) continue;
						RestPts.Add(RestP);
						LivePts.Add(LiveP);
						RestSum += RestP;
						LiveSum += LiveP;
					}
				}
				if (RestPts.Num() > 0)
				{
					const FVector RestCentroid = RestSum / static_cast<double>(RestPts.Num());
					const FVector LiveCentroid = LiveSum / static_cast<double>(LivePts.Num());
					double RestMaxR2 = 0.0;
					double LiveMaxR2 = 0.0;
					for (int32 i = 0; i < RestPts.Num(); ++i)
					{
						RestMaxR2 = FMath::Max(RestMaxR2, FVector::DistSquared(RestPts[i], RestCentroid));
						LiveMaxR2 = FMath::Max(LiveMaxR2, FVector::DistSquared(LivePts[i], LiveCentroid));
					}
					const double RestDiamCm = 2.0 * FMath::Sqrt(RestMaxR2);
					const double LiveDiamCm = 2.0 * FMath::Sqrt(LiveMaxR2);
					Report.FracturedShardDispersionSpanCm = static_cast<float>(FMath::Max(0.0, LiveDiamCm - RestDiamCm));
				}
			}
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
