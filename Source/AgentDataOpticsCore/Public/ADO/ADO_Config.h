// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Zero-UHT configuration header for AgentDataOpticsCore.
// Consumer plugins vendoring slices via tools/vendor_ado.py override ADO_NS and ADO_WITH_*
// so multiple plugins can coexist in the same UE project with zero UHT or linker collisions.

#pragma once

#ifndef ADO_NS
	#define ADO_NS AgentDataOpticsCore
#endif

#ifndef ADO_API
	#ifdef AGENTDATAOPTICSCORE_API
		#define ADO_API AGENTDATAOPTICSCORE_API
	#else
		#define ADO_API
	#endif
#endif

#ifndef ADO_WITH_CHAOS_CLOTH
	#define ADO_WITH_CHAOS_CLOTH 1
#endif

#ifndef ADO_WITH_GROOM
	#define ADO_WITH_GROOM 1
#endif

#ifndef ADO_WITH_GEOMETRY_COLLECTION
	#define ADO_WITH_GEOMETRY_COLLECTION 1
#endif

#ifndef ADO_WITH_GEOMETRY_CACHE
	#define ADO_WITH_GEOMETRY_CACHE 1
#endif
