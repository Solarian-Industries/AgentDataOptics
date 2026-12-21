// Copyright Solarian Industries LLC. MIT License.
// Pure-C++ Nanite Assembly Negative-Scale & Ownership Hidden-Shadow Optics implementation (ZERO UHT macros).

#include "ADO/ADO_NaniteOptics.h"

#if ADO_WITH_NANITE_OPTICS

#include "Components/PrimitiveComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Editor.h"
#include "Engine/NaniteAssemblyData.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "PrimitiveSceneProxy.h"

#if ADO_WITH_GEOMETRY_COLLECTION
	#include "GeometryCollection/GeometryCollectionComponent.h"
	#include "GeometryCollection/GeometryCollectionObject.h"
#endif

namespace ADO_NS
{
	FNaniteOpticsAuditReport AuditNaniteAssemblyAndShadowVisibility(UObject* TargetWorldOrActorOrAsset)
	{
		FNaniteOpticsAuditReport Report;

		const IConsoleVariable* CVarVsm = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Shadow.Virtual.Enable"));
		Report.bVirtualShadowMapsEnabled = CVarVsm ? (CVarVsm->GetInt() != 0) : true;

		TSet<const UObject*> AuditedMeshes;
		TSet<const UPrimitiveComponent*> AuditedPrims;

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

			auto ComputeBoneRefDeterminant = [&](int32 BoneIndex) -> float
			{
				if (!OptionalRefSkel || !OptionalRefSkel->IsValidIndex(BoneIndex)) return 1.0f;
				const TArray<FTransform>& RefPose = OptionalRefSkel->GetRefBonePose();
				float DetProd = 1.0f;
				int32 Cur = BoneIndex;
				int32 Safety = 0;
				while (Cur != INDEX_NONE && RefPose.IsValidIndex(Cur) && Safety++ < 512)
				{
					DetProd *= static_cast<float>(RefPose[Cur].GetDeterminant());
					const int32 Parent = OptionalRefSkel->GetParentIndex(Cur);
					if (Parent == Cur) break;
					Cur = Parent;
				}
				return DetProd;
			};

			for (int32 NodeIdx = 0; NodeIdx < NS.NaniteAssemblyData.Nodes.Num(); ++NodeIdx)
			{
				const FNaniteAssemblyNode& Node = NS.NaniteAssemblyData.Nodes[NodeIdx];
				float Det = Node.Transform.GetDeterminant();
				if (Node.TransformSpace == ENaniteAssemblyNodeTransformSpace::BoneRelative && OptionalRefSkel && Node.BoneInfluences.Num() > 0)
				{
					int32 BestBone = Node.BoneInfluences[0].BoneIndex;
					float BestWeight = Node.BoneInfluences[0].BoneWeight;
					for (int32 b = 1; b < Node.BoneInfluences.Num(); ++b)
					{
						if (Node.BoneInfluences[b].BoneWeight > BestWeight)
						{
							BestWeight = Node.BoneInfluences[b].BoneWeight;
							BestBone = Node.BoneInfluences[b].BoneIndex;
						}
					}
					Det *= ComputeBoneRefDeterminant(BestBone);
				}
				if (Det < 0.0f)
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

		auto AuditStaticMesh = [&](const UStaticMesh* SM, const FString& ContextActor, const FString& ContextComp)
		{
			if (!SM || AuditedMeshes.Contains(SM)) return;
			AuditedMeshes.Add(SM);
			++Report.InspectedStaticMeshCount;
			const FMeshNaniteSettings& NS = SM->GetNaniteSettings();
			AuditNaniteAssemblyData(SM, NS, SM->IsNaniteEnabled() || NS.bEnabled, nullptr, ContextActor, ContextComp);
		};

		auto AuditSkeletalMesh = [&](const USkeletalMesh* SkelMesh, const FString& ContextActor, const FString& ContextComp)
		{
			if (!SkelMesh || AuditedMeshes.Contains(SkelMesh)) return;
			AuditedMeshes.Add(SkelMesh);
			++Report.InspectedStaticMeshCount;
			const FMeshNaniteSettings& NS = SkelMesh->GetNaniteSettings();
			AuditNaniteAssemblyData(SkelMesh, NS, SkelMesh->IsNaniteEnabled() || NS.bEnabled, &SkelMesh->GetRefSkeleton(), ContextActor, ContextComp);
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
			if (const UStaticMeshComponent* SMC = Cast<UStaticMeshComponent>(Prim))
			{
				bExplicitlyDisallowed = (SMC->bDisallowNanite != 0) || SMC->IsForceDisableNanite();
				if (const UStaticMesh* SM = SMC->GetStaticMesh())
				{
					AuditStaticMesh(SM, ActorName, CompName);
					bIsNanitePrim = (SM->IsNaniteEnabled() || SM->GetNaniteSettings().bEnabled) && !bExplicitlyDisallowed;
				}
			}
			else if (const USkinnedMeshComponent* Skinned = Cast<USkinnedMeshComponent>(Prim))
			{
				bExplicitlyDisallowed = Skinned->IsDisallowNanite() || Skinned->IsForceDisableNanite();
				if (const USkeletalMesh* SkelMesh = Cast<USkeletalMesh>(Skinned->GetSkinnedAsset()))
				{
					AuditSkeletalMesh(SkelMesh, ActorName, CompName);
					bIsNanitePrim = (SkelMesh->IsNaniteEnabled() || SkelMesh->GetNaniteSettings().bEnabled) && !bExplicitlyDisallowed;
				}
			}
#if ADO_WITH_GEOMETRY_COLLECTION
			else if (const UGeometryCollectionComponent* GCComp = Cast<UGeometryCollectionComponent>(Prim))
			{
				if (const UGeometryCollection* RestCol = GCComp->GetRestCollection())
				{
					bIsNanitePrim = RestCol->EnableNanite;
				}
			}
#endif
			if (!bExplicitlyDisallowed && !bIsNanitePrim && Prim->SceneProxy != nullptr && Prim->SceneProxy->IsNaniteMesh())
			{
				bIsNanitePrim = true;
			}

			if (bIsNanitePrim && Prim->CastShadow && Prim->bCastHiddenShadow && (Prim->bOwnerNoSee || Prim->bOnlyOwnerSee))
			{
				++Report.DroppedHiddenShadowPrimitiveCount;
				Report.FailureCodes.AddUnique(TEXT("NANITE_OWNERSHIP_HIDDEN_SHADOW_DROPPED"));

				FNaniteDefectEntry Entry;
				Entry.ActorOrAssetName = ActorName;
				Entry.ComponentName = CompName;
				Entry.IssueCode = TEXT("NANITE_OWNERSHIP_HIDDEN_SHADOW_DROPPED");
				Entry.Detail = FString::Printf(
					TEXT("Nanite primitive '%s.%s' has %s + bCastHiddenShadow=true (VSM=%s): NaniteInstanceCulling.usf culls ownership-hidden primitives during VSM shadow passes in stock UE 5.9, dropping shadows completely."),
					*ActorName,
					*CompName,
					Prim->bOwnerNoSee ? TEXT("bOwnerNoSee=true") : TEXT("bOnlyOwnerSee=true"),
					Report.bVirtualShadowMapsEnabled ? TEXT("ON") : TEXT("OFF"));
				Entry.StockUE59Workaround = TEXT("Set bDisallowNanite=true on this component (or disable Nanite on a dedicated shadow-proxy copy) on stock UE 5.9, or apply the 2-line shader fix in upstream UE PR #15582.");
				Report.Defects.Add(MoveTemp(Entry));
			}
		};

		UObject* ResolvedTarget = TargetWorldOrActorOrAsset;
		if (!ResolvedTarget && GEditor)
		{
			ResolvedTarget = GEditor->GetEditorWorldContext().World();
		}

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
			TArray<UPrimitiveComponent*> Prims;
			Actor->GetComponents<UPrimitiveComponent>(Prims);
			for (const UPrimitiveComponent* P : Prims)
			{
				AuditPrimitive(P);
			}
		}
		else if (UWorld* World = Cast<UWorld>(ResolvedTarget))
		{
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				const AActor* WorldActor = *It;
				if (!WorldActor) continue;
				TArray<UPrimitiveComponent*> Prims;
				WorldActor->GetComponents<UPrimitiveComponent>(Prims);
				for (const UPrimitiveComponent* P : Prims)
				{
					AuditPrimitive(P);
				}
			}
		}
		else
		{
			Report.FailureCodes.AddUnique(TEXT("NANITE_OPTICS_INVALID_TARGET"));
			Report.SummaryLog = TEXT("[AgentDataOptics — NaniteOptics] FAIL: Target must be UStaticMesh, USkeletalMesh, UPrimitiveComponent, AActor, UWorld, or null (active Editor world).");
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
