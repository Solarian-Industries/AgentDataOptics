// Copyright Solarian Industries LLC. MIT License.
// Pure-C++ Nanite Assembly Negative-Scale & Ownership Hidden-Shadow Optics implementation (ZERO UHT macros).

#include "ADO/ADO_NaniteOptics.h"

#if ADO_WITH_NANITE_OPTICS

#include "Components/PrimitiveComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Editor.h"
#include "Engine/NaniteAssemblyData.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"

namespace ADO_NS
{
	FNaniteOpticsAuditReport AuditNaniteAssemblyAndShadowVisibility(UObject* TargetWorldOrActorOrAsset)
	{
		FNaniteOpticsAuditReport Report;

		const IConsoleVariable* CVarVsm = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Shadow.Virtual.Enable"));
		Report.bVirtualShadowMapsEnabled = CVarVsm ? (CVarVsm->GetInt() != 0) : true;

		TSet<const UStaticMesh*> AuditedMeshes;
		TSet<const UPrimitiveComponent*> AuditedPrims;

		auto AuditStaticMesh = [&](const UStaticMesh* SM, const FString& ContextActor, const FString& ContextComp)
		{
			if (!SM || AuditedMeshes.Contains(SM)) return;
			AuditedMeshes.Add(SM);
			++Report.InspectedStaticMeshCount;

			const FMeshNaniteSettings& NS = SM->GetNaniteSettings();
			if (!NS.bEnabled || !NS.NaniteAssemblyData.IsValid())
			{
				return;
			}

			for (int32 NodeIdx = 0; NodeIdx < NS.NaniteAssemblyData.Nodes.Num(); ++NodeIdx)
			{
				const FNaniteAssemblyNode& Node = NS.NaniteAssemblyData.Nodes[NodeIdx];
				const float Det = Node.Transform.GetDeterminant();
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
					Entry.ActorOrAssetName = ContextActor.IsEmpty() ? SM->GetPathName() : ContextActor;
					Entry.ComponentName = ContextComp.IsEmpty() ? SM->GetName() : ContextComp;
					Entry.IssueCode = TEXT("NANITE_ASSEMBLY_NEGATIVE_SCALE_INVERTED_WINDING");
					Entry.Detail = FString::Printf(
						TEXT("Nanite Assembly '%s' Node[%d] (%s) has negative determinant (det=%.3f, scale=(%.2f, %.2f, %.2f)): renders inside-out back-faces and corrupted normals in stock UE 5.9."),
						*SM->GetName(), NodeIdx, *PartName, Det, S.X, S.Y, S.Z);
					Entry.StockUE59Workaround = TEXT("Pre-mirror the part StaticMesh offline (baking positive scale (1,1,1) with outward normals) instead of negative-scaling the Nanite Assembly node, or apply upstream UE PR #15583.");
					Report.Defects.Add(MoveTemp(Entry));
				}
			}
		};

		auto AuditPrimitive = [&](const UPrimitiveComponent* Prim)
		{
			if (!Prim || AuditedPrims.Contains(Prim)) return;
			AuditedPrims.Add(Prim);
			++Report.InspectedPrimitiveCount;

			const FString ActorName = Prim->GetOwner() ? Prim->GetOwner()->GetActorNameOrLabel() : TEXT("<NoOwner>");
			const FString CompName = Prim->GetName();

			bool bIsNanitePrim = false;
			if (const UStaticMeshComponent* SMC = Cast<UStaticMeshComponent>(Prim))
			{
				if (const UStaticMesh* SM = SMC->GetStaticMesh())
				{
					AuditStaticMesh(SM, ActorName, CompName);
					bIsNanitePrim = SM->GetNaniteSettings().bEnabled && !SMC->bDisallowNanite;
				}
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
			Report.SummaryLog = TEXT("[AgentDataOptics — NaniteOptics] FAIL: Target must be UStaticMesh, UPrimitiveComponent, AActor, UWorld, or null (active Editor world).");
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
