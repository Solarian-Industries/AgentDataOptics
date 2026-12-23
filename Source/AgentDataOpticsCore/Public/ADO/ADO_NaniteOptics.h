// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Nanite Assembly Negative-Scale & Ownership Hidden-Shadow Optics slice (ZERO UHT macros).
// Diagnoses two UE 5.9 Known Issues (no official workaround):
//   - Nanite Assembly negative (mirrored) scale inverted back-faces (upstream PR #15583)
//   - Nanite primitives with bOwnerNoSee/bOnlyOwnerSee + bCastHiddenShadow dropping VSM shadows (upstream PR #15582)

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_Types.h"

#ifndef ADO_WITH_NANITE_OPTICS
	#define ADO_WITH_NANITE_OPTICS 1
#endif

#if ADO_WITH_NANITE_OPTICS

class UObject;

namespace ADO_NS
{
	struct FNaniteDefectEntry
	{
		FString ActorOrAssetName;
		FString ComponentName;
		FString IssueCode;
		FString Detail;
		FString StockUE59Workaround;
	};

	struct FNaniteOpticsAuditReport
	{
		bool bPassed = false;
		bool bVirtualShadowMapsEnabled = false;
		int32 InspectedStaticMeshCount = 0;
		int32 InspectedPrimitiveCount = 0;
		int32 NegativeScaleAssemblyPartCount = 0;
		int32 DroppedHiddenShadowPrimitiveCount = 0;
		TArray<FString> FailureCodes;
		TArray<FNaniteDefectEntry> Defects;
		FString SummaryLog;
	};

	/**
	 * Audits a UStaticMesh, UPrimitiveComponent, AActor, or UWorld (defaults to the active Editor world
	 * when TargetWorldOrActorOrAsset is null) for known UE 5.9 Nanite rendering bugs:
	 *   1. NANITE_ASSEMBLY_NEGATIVE_SCALE_INVERTED_WINDING: detects FNaniteAssemblyData nodes with
	 *      det(Transform) < 0 (renders inside-out back-faces and corrupted normals in stock UE 5.9; PR #15583).
	 *   2. NANITE_OWNERSHIP_HIDDEN_SHADOW_DROPPED: detects VSM-active Nanite primitives with
	 *      CastShadow && bCastDynamicShadow && !GetShadowIndirectOnly() && bCastHiddenShadow &&
	 *      (bOwnerNoSee || bOnlyOwnerSee) && FirstPersonPrimitiveType == None (drops VSM shadows in stock UE 5.9; PR #15582).
	 * Works under both hardware RHI and -NullRHI headless CI.
	 */
	ADO_API FNaniteOpticsAuditReport AuditNaniteAssemblyAndShadowVisibility(
		UObject* TargetWorldOrActorOrAsset = nullptr);
}

#endif // ADO_WITH_NANITE_OPTICS
