// Copyright Solarian Industries LLC. MIT License.

#include "ADO/ADO_Groom.h"
#include "ADO/ADO_OptionalBackends.h"

#if ADO_WITH_GROOM
	#include "ADO/ADO_GroomImpl.inl"
#endif

namespace ADO_NS
{
	bool ReadActualGpuGroomStrandsForComponent(
		UPrimitiveComponent* GroomComp,
		FActualGpuGroomReadbackData& OutData)
	{
#if ADO_WITH_GROOM
		return GroomImpl::ReadActualGpuGroomStrandsImpl(GroomComp, OutData);
#else
		if (const FGroomBackendHooks* Backend = GetGroomBackend(); Backend && Backend->ReadStrands)
		{
			return Backend->ReadStrands(GroomComp, OutData);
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
		if (const FGroomBackendHooks* Backend = GetGroomBackend(); Backend && Backend->InspectGroom)
		{
			return Backend->InspectGroom(
				GroomComponent,
				OptionalHeadgearComponent,
				Resolution,
				OptionalDiagnosticStripPngPath);
		}

		FGroomValidationReport Report;
		Report.SummaryLog = TEXT("[AgentDataOptics — Groom] GROOM_PLUGIN_NOT_ENABLED: Enable Unreal Engine's built-in 'HairStrands' plugin (and restart Editor) to use Groom/HairStrands Data Optics.");
		return Report;
#endif
	}
}
