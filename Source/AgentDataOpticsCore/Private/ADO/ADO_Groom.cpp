// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_Groom.h"
#include "ADO/ADO_OptionalBackends.h"

#if ADO_WITH_GROOM
	#include "ADO/ADO_GroomImpl.inl"
#endif

namespace ADO_NS
{
#if ADO_WITH_GROOM
	namespace GroomStaticRegistrarInternal
	{
		struct FStaticGroomBackendRegistrar
		{
			FStaticGroomBackendRegistrar()
			{
				FGroomBackendHooks Hooks;
				Hooks.InspectGroom = &GroomImpl::InspectGroomDataOpticsImpl;
				Hooks.ReadStrands = &GroomImpl::ReadActualGpuGroomStrandsImpl;
				Hooks.InspectGroomAsset = &GroomImpl::InspectGroomAssetImpl;
				Hooks.AuditGroomCardBindingAndRbfHealth = &GroomImpl::AuditGroomCardBindingAndRbfHealthImpl;
				Hooks.AutoFixMetaHumanMediumGroomCardBinding = &GroomImpl::AutoFixMetaHumanMediumGroomCardBindingImpl;
				Hooks.DoesMaterialSlotRequireHairStrandsUsage = &GroomImpl::DoesGroomMaterialSlotRequireHairStrandsUsageImpl;
				Hooks.HasZeroRbfGlobalInterpCrashHazard = &GroomImpl::HasZeroRbfGlobalInterpolationRdgCrashHazardImpl;
				Hooks.RebuildBindingAndRefreshComponent = &GroomImpl::RebuildGroomBindingAndRefreshComponentImpl;
				RegisterGroomBackend(Hooks);
			}
		};
		static FStaticGroomBackendRegistrar GStaticGroomBackendRegistrar;
	}
#endif
	bool ReadActualGpuGroomStrandsForComponent(
		UPrimitiveComponent* GroomComp,
		FActualGpuGroomReadbackData& OutData)
	{
#if ADO_WITH_GROOM
		return GroomImpl::ReadActualGpuGroomStrandsImpl(GroomComp, OutData);
#else
		FGroomBackendHooks Backend;
		if (TryGetGroomBackend(Backend) && Backend.ReadStrands)
		{
			return Backend.ReadStrands(GroomComp, OutData);
		}
		OutData = FActualGpuGroomReadbackData();
		return false;
#endif
	}

	FGroomValidationReport InspectGroomDataOptics(
		UPrimitiveComponent* GroomComponent,
		UPrimitiveComponent* OptionalHeadgearComponent,
		int32 Resolution,
		const FString& OptionalDiagnosticStripPngPath)
	{
#if ADO_WITH_GROOM
		return GroomImpl::InspectGroomDataOpticsImpl(
			GroomComponent,
			OptionalHeadgearComponent,
			Resolution,
			OptionalDiagnosticStripPngPath);
#else
		FGroomBackendHooks Backend;
		if (TryGetGroomBackend(Backend) && Backend.InspectGroom)
		{
			return Backend.InspectGroom(
				GroomComponent,
				OptionalHeadgearComponent,
				Resolution,
				OptionalDiagnosticStripPngPath);
		}

		FGroomValidationReport Report;
		Report.bPassed = false;
		Report.FailureCodes.AddUnique(TEXT("GROOM_PLUGIN_NOT_ENABLED"));
		Report.SummaryLog = TEXT("[AgentDataOptics — Groom] GROOM_PLUGIN_NOT_ENABLED: Enable Unreal Engine's built-in 'HairStrands' plugin (and restart Editor) to use Groom/HairStrands Data Optics.");
		return Report;
#endif
	}

	FGroomBindingAuditReport AuditGroomCardBindingAndRbfHealth(
		UPrimitiveComponent* GroomComponent,
		float MinRequiredRbfSamples,
		float MinRbfNonCoplanarThicknessCm,
		const FString& OptionalDiagnosticStripPngPath,
		int32 Resolution)
	{
#if ADO_WITH_GROOM
		return GroomImpl::AuditGroomCardBindingAndRbfHealthImpl(
			GroomComponent,
			MinRequiredRbfSamples,
			MinRbfNonCoplanarThicknessCm,
			OptionalDiagnosticStripPngPath,
			Resolution);
#else
		FGroomBackendHooks Backend;
		if (TryGetGroomBackend(Backend) && Backend.AuditGroomCardBindingAndRbfHealth)
		{
			return Backend.AuditGroomCardBindingAndRbfHealth(
				GroomComponent,
				MinRequiredRbfSamples,
				MinRbfNonCoplanarThicknessCm,
				OptionalDiagnosticStripPngPath,
				Resolution);
		}

		FGroomBindingAuditReport Report;
		Report.bPassed = false;
		Report.FailureCodes.AddUnique(TEXT("GROOM_PLUGIN_NOT_ENABLED"));
		Report.SummaryLog = TEXT("[AgentDataOptics — GroomBinding] GROOM_PLUGIN_NOT_ENABLED: Enable Unreal Engine's built-in 'HairStrands' plugin (and restart Editor) to audit Groom Card Binding & RBF health.");
		return Report;
#endif
	}

	FGroomBindingAutoFixReport AutoFixMetaHumanMediumGroomCardBinding(
		UPrimitiveComponent* GroomComponent,
		bool bRestoreDecimationOnGeneratedGuideGroups,
		bool bDisableGlobalInterpFallbackIfNoHairDesc,
		bool bRebuildBindingSynchronously,
		bool bSaveModifiedAssets)
	{
#if ADO_WITH_GROOM
		return GroomImpl::AutoFixMetaHumanMediumGroomCardBindingImpl(
			GroomComponent,
			bRestoreDecimationOnGeneratedGuideGroups,
			bDisableGlobalInterpFallbackIfNoHairDesc,
			bRebuildBindingSynchronously,
			bSaveModifiedAssets);
#else
		FGroomBackendHooks Backend;
		if (TryGetGroomBackend(Backend) && Backend.AutoFixMetaHumanMediumGroomCardBinding)
		{
			return Backend.AutoFixMetaHumanMediumGroomCardBinding(
				GroomComponent,
				bRestoreDecimationOnGeneratedGuideGroups,
				bDisableGlobalInterpFallbackIfNoHairDesc,
				bRebuildBindingSynchronously,
				bSaveModifiedAssets);
		}

		FGroomBindingAutoFixReport Report;
		Report.bSuccess = false;
		Report.SummaryLog = TEXT("[AgentDataOptics — GroomBindingFix] GROOM_PLUGIN_NOT_ENABLED: Enable Unreal Engine's built-in 'HairStrands' plugin (and restart Editor) to run Groom Card Binding AutoFix.");
		return Report;
#endif
	}
}
