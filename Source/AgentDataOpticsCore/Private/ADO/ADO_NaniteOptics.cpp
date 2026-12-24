// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Nanite Assembly Negative-Scale & Ownership Hidden-Shadow Optics implementation (ZERO UHT macros).

#include "ADO/ADO_NaniteOptics.h"

#if ADO_WITH_NANITE_OPTICS

#include "Components/ChildActorComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/SplineMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#if WITH_EDITOR
	#include "Editor.h"
#endif
#include "Engine/Level.h"
#include "Engine/NaniteAssemblyData.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "PrimitiveSceneProxy.h"
#include "RHI.h"

#if ADO_WITH_GEOMETRY_COLLECTION
	#include "GeometryCollection/GeometryCollectionComponent.h"
	#include "GeometryCollection/GeometryCollectionExternalRenderInterface.h"
	#include "GeometryCollection/GeometryCollectionObject.h"
#endif

namespace ADO_NS
{
#if ADO_WITH_GEOMETRY_COLLECTION
	namespace NaniteOpticsDetail
	{
		struct FGeometryCollectionProtectedAccessor : public UGeometryCollectionComponent
		{
			static bool ReadIsUsingCustomRenderer(const UGeometryCollectionComponent* GCComp, bool bCustomRendererCVarOn)
			{
				if (!GCComp) return false;
				const FGeometryCollectionProtectedAccessor* Acc = static_cast<const FGeometryCollectionProtectedAccessor*>(GCComp);
				// Mirrors UE 5.9 GeometryCollectionComponent.cpp:6516-6524:
				// IsCustomRendererAvailable() && !(bCustomRendererCanUseNativeFallback && bCustomRendererShouldUseNativeFallback) && !bForceNativeRenderer.
				// Use CVar + CustomRenderer directly so -NullRHI (where FApp::CanEverRender() may be false) stays consistent with live GPU.
				const bool bAvailable = bCustomRendererCVarOn && (const_cast<UGeometryCollectionComponent*>(GCComp)->GetCustomRenderer() != nullptr);
				return bAvailable && !(Acc->bCustomRendererCanUseNativeFallback && Acc->bCustomRendererShouldUseNativeFallback) && !Acc->bForceNativeRenderer;
			}
		};
	}
#endif

	FNaniteOpticsAuditReport AuditNaniteAssemblyAndShadowVisibility(UObject* TargetWorldOrActorOrAsset)
	{
		FNaniteOpticsAuditReport Report;

		const IConsoleVariable* CVarForwardShading = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ForwardShading"));
		const bool bForwardShadingEnabled = CVarForwardShading ? (CVarForwardShading->GetInt() != 0) : false;
		const IConsoleVariable* CVarNanite = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Nanite"));
		const IConsoleVariable* CVarNaniteProject = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Nanite.ProjectEnabled"));
		const IConsoleVariable* CVarNaniteAllowSkinned = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Nanite.AllowSkinnedMeshes"));
		const IConsoleVariable* CVarSkinnedRenderNanite = IConsoleManager::Get().FindConsoleVariable(TEXT("r.SkinnedMesh.RenderNanite"));
		const bool bNaniteProjectEnabled =
			!bForwardShadingEnabled &&
			(!CVarNaniteProject || CVarNaniteProject->GetInt() != 0);
		const bool bGlobalNaniteEnabled =
			bNaniteProjectEnabled &&
			(!CVarNanite || CVarNanite->GetInt() != 0);
		const bool bSkinnedNaniteEnabled =
			bGlobalNaniteEnabled &&
			(!CVarNaniteAllowSkinned || CVarNaniteAllowSkinned->GetInt() != 0) &&
			(!CVarSkinnedRenderNanite || CVarSkinnedRenderNanite->GetInt() != 0);
		const IConsoleVariable* CVarVsm = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Shadow.Virtual.Enable"));
		const IConsoleVariable* CVarVsmProject = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Shadow.Virtual.ProjectEnabled"));
		// Matches UE 5.9 RenderUtils.cpp:1694-1715 (UseVirtualShadowMaps): requires Nanite.ProjectEnabled (NOT runtime r.Nanite) + VSM ProjectEnabled + Enable != 0
		Report.bVirtualShadowMapsEnabled =
			bNaniteProjectEnabled &&
			(CVarVsm ? (CVarVsm->GetInt() != 0) : false) &&
			(!CVarVsmProject || CVarVsmProject->GetInt() != 0);
#if ADO_WITH_GEOMETRY_COLLECTION
		const IConsoleVariable* CVarGcNanite = IConsoleManager::Get().FindConsoleVariable(TEXT("r.GeometryCollection.Nanite"));
		const bool bGcNaniteCVarEnabled = CVarGcNanite ? (CVarGcNanite->GetInt() != 0) : true;
#endif

		TSet<const UObject*> AuditedMeshes;
		TSet<const UPrimitiveComponent*> AuditedPrims;

#if WITH_EDITORONLY_DATA
		auto AuditNaniteAssemblyData = [&](
			const UObject* MeshAsset,
			const FMeshNaniteSettings& NS,
			bool bMeshNaniteEnabled,
			const FReferenceSkeleton* OptionalRefSkel,
			const FString& ContextActor,
			const FString& ContextComp)
		{
			if (!MeshAsset || !bMeshNaniteEnabled || !NS.NaniteAssemblyData.IsValid())
			{
				return;
			}

			// Precompute exact composed mesh-space reference-pose 4x4 matrices matching UE 5.9 SkeletalMeshBuilder.cpp:678
			// (raw bones only — excludes virtual bones) and NaniteAssemblyBuild.cpp
			TArray<FMatrix44f> ComposedRefPose;
			if (OptionalRefSkel)
			{
				const TArray<FTransform>& RefPose = OptionalRefSkel->GetRefBonePose();
				const int32 NumBones = FMath::Min(OptionalRefSkel->GetRawBoneNum(), RefPose.Num());
				ComposedRefPose.SetNum(NumBones);
				TArray<uint8> Computed;
				Computed.SetNumZeroed(NumBones);
				for (int32 b = 0; b < NumBones; ++b)
				{
					if (Computed[b]) continue;
					TArray<int32, TInlineAllocator<32>> Chain;
					int32 Cur = b;
					int32 Safety = 0;
					while (Cur != INDEX_NONE && Cur < NumBones && !Computed[Cur] && Safety++ < 512)
					{
						Chain.Add(Cur);
						const int32 Parent = OptionalRefSkel->GetParentIndex(Cur);
						if (Parent == Cur || Parent >= NumBones) break;
						Cur = Parent;
					}
					for (int32 k = Chain.Num() - 1; k >= 0; --k)
					{
						const int32 Idx = Chain[k];
						const FMatrix44f LocalM = FMatrix44f(RefPose[Idx].ToMatrixWithScale());
						const int32 Parent = OptionalRefSkel->GetParentIndex(Idx);
						if (Parent != INDEX_NONE && Parent != Idx && ComposedRefPose.IsValidIndex(Parent) && Computed[Parent])
						{
							ComposedRefPose[Idx] = LocalM * ComposedRefPose[Parent];
						}
						else
						{
							ComposedRefPose[Idx] = LocalM;
						}
						Computed[Idx] = 1;
					}
				}
			}

			static constexpr int32 MaxClusterBoneInfluences = 16; // UE 5.9 NaniteDefinitions.h:34 NANITE_MAX_CLUSTER_BONE_INFLUENCES
			for (int32 NodeIdx = 0; NodeIdx < NS.NaniteAssemblyData.Nodes.Num(); ++NodeIdx)
			{
				const FNaniteAssemblyNode& Node = NS.NaniteAssemblyData.Nodes[NodeIdx];
				FMatrix44f NodeTransform = Node.Transform.ToMatrixWithScale();
				if (Node.TransformSpace == ENaniteAssemblyNodeTransformSpace::BoneRelative && OptionalRefSkel && Node.BoneInfluences.Num() > 0)
				{
					TArray<FNaniteAssemblyBoneInfluence, TInlineAllocator<16>> CappedInfluences;
					float TotalWeight = 0.0f;
					for (const FNaniteAssemblyBoneInfluence& Inf : Node.BoneInfluences)
					{
						if (CappedInfluences.Num() >= MaxClusterBoneInfluences) break;
						if (FMath::IsFinite(Inf.BoneWeight) && !FMath::IsNearlyZero(Inf.BoneWeight))
						{
							CappedInfluences.Add(Inf);
							TotalWeight += Inf.BoneWeight;
						}
					}
					if (!FMath::IsNearlyZero(TotalWeight))
					{
						const float InvTotalWeight = 1.0f / TotalWeight;
						FMatrix44f BindPose(ForceInitToZero);
						for (const FNaniteAssemblyBoneInfluence& Inf : CappedInfluences)
						{
							const float NormWeight = Inf.BoneWeight * InvTotalWeight;
							const FMatrix44f BoneMat = ComposedRefPose.IsValidIndex(Inf.BoneIndex)
								? ComposedRefPose[Inf.BoneIndex]
								: FMatrix44f::Identity;
							BindPose += BoneMat * NormWeight;
						}
						NodeTransform = NodeTransform * BindPose;
					}
				}
				const float Det = NodeTransform.Determinant();
				if (!FMath::IsFinite(Det) || Det < 0.0f)
				{
					++Report.NegativeScaleAssemblyPartCount;
					Report.FailureCodes.AddUnique(TEXT("NANITE_ASSEMBLY_NEGATIVE_SCALE_INVERTED_WINDING"));

					const FVector3f S = Node.Transform.GetScale3D();
					FString PartName = FString::Printf(TEXT("Part[%d]"), Node.PartIndex);
					if (NS.NaniteAssemblyData.Parts.IsValidIndex(Node.PartIndex))
					{
						PartName = NS.NaniteAssemblyData.Parts[Node.PartIndex].MeshObjectPath.GetAssetName();
					}

					FNaniteDefectEntry Entry;
					Entry.ActorOrAssetName = ContextActor.IsEmpty() ? MeshAsset->GetPathName() : ContextActor;
					Entry.ComponentName = ContextComp.IsEmpty() ? MeshAsset->GetName() : ContextComp;
					Entry.IssueCode = TEXT("NANITE_ASSEMBLY_NEGATIVE_SCALE_INVERTED_WINDING");
					Entry.Detail = FString::Printf(
						TEXT("Nanite Assembly '%s' Node[%d] (%s) has negative determinant (det=%.3f, scale=(%.2f, %.2f, %.2f)): renders inside-out back-faces and corrupted normals in stock UE 5.9."),
						*MeshAsset->GetName(), NodeIdx, *PartName, Det, S.X, S.Y, S.Z);
					Entry.StockUE59Workaround = TEXT("Pre-mirror the part mesh offline (baking positive scale (1,1,1) with outward normals) instead of negative-scaling the Nanite Assembly node, or apply upstream UE PR #15583.");
					Report.Defects.Add(MoveTemp(Entry));
				}
			}
		};
#endif // WITH_EDITORONLY_DATA

		auto AuditStaticMesh = [&](const UStaticMesh* SM, const FString& ContextActor, const FString& ContextComp)
		{
			if (!SM || AuditedMeshes.Contains(SM)) return;
			AuditedMeshes.Add(SM);
			++Report.InspectedStaticMeshCount;
#if WITH_EDITORONLY_DATA
			const FMeshNaniteSettings& NS = SM->GetNaniteSettings();
			AuditNaniteAssemblyData(SM, NS, SM->IsNaniteEnabled() || NS.bEnabled, nullptr, ContextActor, ContextComp);
#else
			(void)ContextActor;
			(void)ContextComp;
#endif
		};

		auto AuditSkeletalMesh = [&](const USkeletalMesh* SkelMesh, const FString& ContextActor, const FString& ContextComp)
		{
			if (!SkelMesh || AuditedMeshes.Contains(SkelMesh)) return;
			AuditedMeshes.Add(SkelMesh);
#if WITH_EDITORONLY_DATA
			const FMeshNaniteSettings& NS = SkelMesh->GetNaniteSettings();
			AuditNaniteAssemblyData(SkelMesh, NS, SkelMesh->IsNaniteEnabled() || NS.bEnabled, &SkelMesh->GetRefSkeleton(), ContextActor, ContextComp);
#else
			(void)ContextActor;
			(void)ContextComp;
#endif
		};

		auto AuditPrimitive = [&](const UPrimitiveComponent* Prim)
		{
			if (!Prim || AuditedPrims.Contains(Prim)) return;
			AuditedPrims.Add(Prim);
			++Report.InspectedPrimitiveCount;

			const FString ActorName = Prim->GetOwner() ? Prim->GetOwner()->GetActorNameOrLabel() : TEXT("<NoOwner>");
			const FString CompName = Prim->GetName();

			bool bIsNanitePrim = false;
			bool bExplicitlyDisallowed = false;
			bool bIsGeometryCollection = false;
			bool bUncompiledSyntheticMesh = false;
			if (const UStaticMeshComponent* SMC = Cast<UStaticMeshComponent>(Prim))
			{
				bExplicitlyDisallowed = (SMC->bDisallowNanite != 0) || SMC->IsForceDisableNanite()
#if WITH_EDITORONLY_DATA
					|| SMC->IsDisplayNaniteFallbackMesh()
#endif
					;
				if (Cast<USplineMeshComponent>(SMC) && !USplineMeshComponent::ShouldRenderNaniteSplineMeshes())
				{
					bExplicitlyDisallowed = true;
				}
				bool bHasInstances = true;
				if (const UInstancedStaticMeshComponent* ISM = Cast<UInstancedStaticMeshComponent>(SMC))
				{
					bHasInstances = (ISM->GetInstanceCount() > 0);
				}
				if (const UStaticMesh* SM = SMC->GetStaticMesh())
				{
					AuditStaticMesh(SM, ActorName, CompName);
					bUncompiledSyntheticMesh = (SM->GetRenderData() == nullptr);
#if WITH_EDITORONLY_DATA
					const bool bAssetNanite = SM->IsNaniteEnabled() || SM->GetNaniteSettings().bEnabled;
#else
					const bool bAssetNanite = SM->HasValidNaniteData();
#endif
					bIsNanitePrim = bGlobalNaniteEnabled && bHasInstances && bAssetNanite && !bExplicitlyDisallowed;
				}
			}
			else if (const USkinnedMeshComponent* Skinned = Cast<USkinnedMeshComponent>(Prim))
			{
				bExplicitlyDisallowed = Skinned->IsDisallowNanite() || Skinned->IsForceDisableNanite() || Skinned->ShouldCPUSkin() || (Skinned->bHideSkin != 0);
				if (const USkeletalMesh* SkelMesh = Cast<USkeletalMesh>(Skinned->GetSkinnedAsset()))
				{
					AuditSkeletalMesh(SkelMesh, ActorName, CompName);
					bUncompiledSyntheticMesh = (SkelMesh->GetResourceForRendering() == nullptr);
#if WITH_EDITORONLY_DATA
					const bool bAssetNanite = SkelMesh->IsNaniteEnabled() || SkelMesh->GetNaniteSettings().bEnabled;
#else
					const bool bAssetNanite = SkelMesh->HasValidNaniteData();
#endif
					bIsNanitePrim = bSkinnedNaniteEnabled && bAssetNanite && !bExplicitlyDisallowed;
				}
			}
#if ADO_WITH_GEOMETRY_COLLECTION
			else if (const UGeometryCollectionComponent* GCComp = Cast<UGeometryCollectionComponent>(Prim))
			{
				bIsGeometryCollection = true;
				if (const UGeometryCollection* RestCol = GCComp->GetRestCollection())
				{
					// UE 5.9 GeometryCollectionComponent.cpp:1158, 6516-6524: custom-renderer GCs return nullptr from CreateSceneProxy()
					// only while IsUsingCustomRenderer() is true (respecting bForceNativeRenderer and native fallback state).
					const IConsoleVariable* CVarGcCustomRenderer = IConsoleManager::Get().FindConsoleVariable(TEXT("p.Chaos.GC.UseCustomRenderer"));
					const bool bCustomRendererCVarOn = !CVarGcCustomRenderer || (CVarGcCustomRenderer->GetInt() != 0);
					const bool bUsingCustomRenderer = NaniteOpticsDetail::FGeometryCollectionProtectedAccessor::ReadIsUsingCustomRenderer(GCComp, bCustomRendererCVarOn);
					bIsNanitePrim = bGlobalNaniteEnabled && bGcNaniteCVarEnabled && !bUsingCustomRenderer && RestCol->EnableNanite && RestCol->HasNaniteData();
				}
			}
#endif
			if (bExplicitlyDisallowed || !bGlobalNaniteEnabled)
			{
				bIsNanitePrim = false;
			}
			else if (!GUsingNullRHI && Prim->IsRenderStateCreated() && !Prim->IsRenderStateDirty())
			{
				if (Prim->SceneProxy != nullptr)
				{
					bIsNanitePrim = Prim->SceneProxy->IsNaniteMesh();
				}
				else if (Prim->IsRegistered() && Prim->ShouldComponentAddToScene() && !bUncompiledSyntheticMesh)
				{
					bIsNanitePrim = false;
				}
			}
			else if (!bIsNanitePrim && Prim->IsRenderStateCreated() && !Prim->IsRenderStateDirty() && Prim->SceneProxy != nullptr && Prim->SceneProxy->IsNaniteMesh())
			{
				bIsNanitePrim = true;
			}

			// Exclude bVisibleInSceneCaptureOnly (NaniteInstanceCulling.usf:107-113 culls before bCastHiddenShadow)
			// and Editor-only primitives (NaniteOwnershipVisibilitySceneExtension.cpp:109 disables ownership hiding in Editor views).
			const bool bIsEditorOnlyPrim = Prim->IsEditorOnly() || (Prim->GetOwner() && Prim->GetOwner()->IsEditorOnly());
			if (Report.bVirtualShadowMapsEnabled &&
				bIsNanitePrim &&
				!bIsEditorOnlyPrim &&
				!Prim->bVisibleInSceneCaptureOnly &&
				Prim->CastShadow &&
				Prim->bCastDynamicShadow &&
				!Prim->GetShadowIndirectOnly() &&
				Prim->bCastHiddenShadow &&
				(Prim->bOwnerNoSee || Prim->bOnlyOwnerSee) &&
				Prim->FirstPersonPrimitiveType == EFirstPersonPrimitiveType::None)
			{
				++Report.DroppedHiddenShadowPrimitiveCount;
				Report.FailureCodes.AddUnique(TEXT("NANITE_OWNERSHIP_HIDDEN_SHADOW_DROPPED"));

				const TCHAR* OwnerFlagDesc = (Prim->bOwnerNoSee && Prim->bOnlyOwnerSee)
					? TEXT("bOwnerNoSee=true + bOnlyOwnerSee=true")
					: (Prim->bOwnerNoSee ? TEXT("bOwnerNoSee=true") : TEXT("bOnlyOwnerSee=true"));

				FNaniteDefectEntry Entry;
				Entry.ActorOrAssetName = ActorName;
				Entry.ComponentName = CompName;
				Entry.IssueCode = TEXT("NANITE_OWNERSHIP_HIDDEN_SHADOW_DROPPED");
				Entry.Detail = FString::Printf(
					TEXT("Nanite primitive '%s.%s' has %s + bCastHiddenShadow=true (VSM=%s): NaniteInstanceCulling.usf culls ownership-hidden primitives during VSM shadow passes in stock UE 5.9, dropping shadows completely."),
					*ActorName,
					*CompName,
					OwnerFlagDesc,
					Report.bVirtualShadowMapsEnabled ? TEXT("ON") : TEXT("OFF"));
				Entry.StockUE59Workaround = bIsGeometryCollection
					? TEXT("Disable EnableNanite on the UGeometryCollection asset (or set r.GeometryCollection.Nanite 0 / use a non-Nanite shadow proxy) on stock UE 5.9, or apply the 2-line shader fix in upstream UE PR #15582.")
					: TEXT("Set bDisallowNanite=true on this component (or disable Nanite on a dedicated shadow-proxy copy) on stock UE 5.9, or apply the 2-line shader fix in upstream UE PR #15582.");
				Report.Defects.Add(MoveTemp(Entry));
			}
		};

		TSet<const AActor*> AuditedActors;
		auto AuditActorRecursive = [&](const AActor* Actor, auto&& SelfRef) -> void
		{
			if (!Actor || AuditedActors.Contains(Actor)) return;
			AuditedActors.Add(Actor);
			TArray<UPrimitiveComponent*> Prims;
			Actor->GetComponents<UPrimitiveComponent>(Prims);
			for (const UPrimitiveComponent* P : Prims)
			{
				AuditPrimitive(P);
			}
			TArray<UChildActorComponent*> ChildActorComps;
			Actor->GetComponents<UChildActorComponent>(ChildActorComps);
			for (const UChildActorComponent* CAC : ChildActorComps)
			{
				if (CAC && CAC->GetChildActor())
				{
					SelfRef(CAC->GetChildActor(), SelfRef);
				}
			}
			TArray<AActor*> AttachedActors;
			Actor->GetAttachedActors(AttachedActors, /*bResetArray=*/true, /*bRecursivelyIncludeAttachedActors=*/false);
			for (const AActor* Attached : AttachedActors)
			{
				if (Attached)
				{
					SelfRef(Attached, SelfRef);
				}
			}
		};

		UObject* ResolvedTarget = TargetWorldOrActorOrAsset;
#if WITH_EDITOR
		if (!ResolvedTarget && GEditor)
		{
			ResolvedTarget = GEditor->GetEditorWorldContext().World();
		}
#endif

		if (const UStaticMesh* SM = Cast<UStaticMesh>(ResolvedTarget))
		{
			AuditStaticMesh(SM, SM->GetPathName(), SM->GetName());
		}
		else if (const USkeletalMesh* SkelMesh = Cast<USkeletalMesh>(ResolvedTarget))
		{
			AuditSkeletalMesh(SkelMesh, SkelMesh->GetPathName(), SkelMesh->GetName());
		}
		else if (const UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(ResolvedTarget))
		{
			AuditPrimitive(Prim);
		}
		else if (const AActor* Actor = Cast<AActor>(ResolvedTarget))
		{
			AuditActorRecursive(Actor, AuditActorRecursive);
		}
		else if (const ULevel* Level = Cast<ULevel>(ResolvedTarget))
		{
			for (const AActor* LevelActor : Level->Actors)
			{
				if (LevelActor)
				{
					AuditActorRecursive(LevelActor, AuditActorRecursive);
				}
			}
		}
		else if (UWorld* World = Cast<UWorld>(ResolvedTarget))
		{
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				if (const AActor* WorldActor = *It)
				{
					AuditActorRecursive(WorldActor, AuditActorRecursive);
				}
			}
		}
		else
		{
			Report.FailureCodes.AddUnique(TEXT("NANITE_OPTICS_INVALID_TARGET"));
			Report.SummaryLog = TEXT("[AgentDataOptics — NaniteOptics] FAIL: Target must be UStaticMesh, USkeletalMesh, UPrimitiveComponent, AActor, ULevel, UWorld, or null (active Editor world).");
			return Report;
		}

		Report.bPassed = Report.FailureCodes.IsEmpty();
		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — NaniteOptics] %s | StaticMeshes=%d Primitives=%d VSM=%s | NegScaleAssemblyParts=%d DroppedHiddenShadowPrims=%d | Failures=[%s]"),
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			Report.InspectedStaticMeshCount,
			Report.InspectedPrimitiveCount,
			Report.bVirtualShadowMapsEnabled ? TEXT("ON") : TEXT("OFF"),
			Report.NegativeScaleAssemblyPartCount,
			Report.DroppedHiddenShadowPrimitiveCount,
			*FString::Join(Report.FailureCodes, TEXT(", ")));
		return Report;
	}
}

#endif // ADO_WITH_NANITE_OPTICS
