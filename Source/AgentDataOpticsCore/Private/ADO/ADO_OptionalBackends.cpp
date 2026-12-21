// Copyright Solarian Industries LLC. MIT License.

#include "ADO/ADO_OptionalBackends.h"

namespace ADO_NS
{
	namespace OptionalBackendsInternal
	{
		static FGroomBackendHooks GGroomHooks;
		static bool bHasGroomHooks = false;

		static FGeoCacheBackendHooks GGeoCacheHooks;
		static bool bHasGeoCacheHooks = false;
	}

	void RegisterGroomBackend(const FGroomBackendHooks& Hooks)
	{
		OptionalBackendsInternal::GGroomHooks = Hooks;
		OptionalBackendsInternal::bHasGroomHooks = (Hooks.InspectGroom != nullptr);
	}

	void UnregisterGroomBackend()
	{
		OptionalBackendsInternal::GGroomHooks = FGroomBackendHooks();
		OptionalBackendsInternal::bHasGroomHooks = false;
	}

	const FGroomBackendHooks* GetGroomBackend()
	{
		return OptionalBackendsInternal::bHasGroomHooks ? &OptionalBackendsInternal::GGroomHooks : nullptr;
	}

	bool IsGroomBackendAvailable()
	{
#if ADO_WITH_GROOM
		return true;
#else
		return OptionalBackendsInternal::bHasGroomHooks;
#endif
	}

	void RegisterGeoCacheBackend(const FGeoCacheBackendHooks& Hooks)
	{
		OptionalBackendsInternal::GGeoCacheHooks = Hooks;
		OptionalBackendsInternal::bHasGeoCacheHooks = (Hooks.CompareMeshToGeometryCache != nullptr);
	}

	void UnregisterGeoCacheBackend()
	{
		OptionalBackendsInternal::GGeoCacheHooks = FGeoCacheBackendHooks();
		OptionalBackendsInternal::bHasGeoCacheHooks = false;
	}

	const FGeoCacheBackendHooks* GetGeoCacheBackend()
	{
		return OptionalBackendsInternal::bHasGeoCacheHooks ? &OptionalBackendsInternal::GGeoCacheHooks : nullptr;
	}

	bool IsGeoCacheBackendAvailable()
	{
#if ADO_WITH_GEOMETRY_CACHE
		return true;
#else
		return OptionalBackendsInternal::bHasGeoCacheHooks;
#endif
	}
}
