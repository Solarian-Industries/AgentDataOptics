// Copyright Solarian Industries LLC. MIT License.

#include "ADO/ADO_OptionalBackends.h"

#include "HAL/CriticalSection.h"
#include "Misc/ScopeRWLock.h"

namespace ADO_NS
{
	namespace OptionalBackendsInternal
	{
		static FRWLock GBackendLock;
		static FGroomBackendHooks GGroomHooks;
		static bool bHasGroomHooks = false;

		static FGeoCacheBackendHooks GGeoCacheHooks;
		static bool bHasGeoCacheHooks = false;
	}

	void RegisterGroomBackend(const FGroomBackendHooks& Hooks)
	{
		FWriteScopeLock Lock(OptionalBackendsInternal::GBackendLock);
		OptionalBackendsInternal::GGroomHooks = Hooks;
		OptionalBackendsInternal::bHasGroomHooks =
			(Hooks.InspectGroom != nullptr || Hooks.ReadStrands != nullptr || Hooks.InspectGroomAsset != nullptr);
	}

	void UnregisterGroomBackend()
	{
		FWriteScopeLock Lock(OptionalBackendsInternal::GBackendLock);
		OptionalBackendsInternal::GGroomHooks = FGroomBackendHooks();
		OptionalBackendsInternal::bHasGroomHooks = false;
	}

	bool TryGetGroomBackend(FGroomBackendHooks& OutHooks)
	{
		FReadScopeLock Lock(OptionalBackendsInternal::GBackendLock);
		if (!OptionalBackendsInternal::bHasGroomHooks)
		{
			OutHooks = FGroomBackendHooks();
			return false;
		}
		OutHooks = OptionalBackendsInternal::GGroomHooks;
		return true;
	}

	const FGroomBackendHooks* GetGroomBackend()
	{
		FReadScopeLock Lock(OptionalBackendsInternal::GBackendLock);
		return OptionalBackendsInternal::bHasGroomHooks ? &OptionalBackendsInternal::GGroomHooks : nullptr;
	}

	bool IsGroomBackendAvailable()
	{
#if ADO_WITH_GROOM
		return true;
#else
		FReadScopeLock Lock(OptionalBackendsInternal::GBackendLock);
		return OptionalBackendsInternal::bHasGroomHooks;
#endif
	}

	void RegisterGeoCacheBackend(const FGeoCacheBackendHooks& Hooks)
	{
		FWriteScopeLock Lock(OptionalBackendsInternal::GBackendLock);
		OptionalBackendsInternal::GGeoCacheHooks = Hooks;
		OptionalBackendsInternal::bHasGeoCacheHooks = (Hooks.CompareMeshToGeometryCache != nullptr);
	}

	void UnregisterGeoCacheBackend()
	{
		FWriteScopeLock Lock(OptionalBackendsInternal::GBackendLock);
		OptionalBackendsInternal::GGeoCacheHooks = FGeoCacheBackendHooks();
		OptionalBackendsInternal::bHasGeoCacheHooks = false;
	}

	bool TryGetGeoCacheBackend(FGeoCacheBackendHooks& OutHooks)
	{
		FReadScopeLock Lock(OptionalBackendsInternal::GBackendLock);
		if (!OptionalBackendsInternal::bHasGeoCacheHooks)
		{
			OutHooks = FGeoCacheBackendHooks();
			return false;
		}
		OutHooks = OptionalBackendsInternal::GGeoCacheHooks;
		return true;
	}

	const FGeoCacheBackendHooks* GetGeoCacheBackend()
	{
		FReadScopeLock Lock(OptionalBackendsInternal::GBackendLock);
		return OptionalBackendsInternal::bHasGeoCacheHooks ? &OptionalBackendsInternal::GGeoCacheHooks : nullptr;
	}

	bool IsGeoCacheBackendAvailable()
	{
#if ADO_WITH_GEOMETRY_CACHE
		return true;
#else
		FReadScopeLock Lock(OptionalBackendsInternal::GBackendLock);
		return OptionalBackendsInternal::bHasGeoCacheHooks;
#endif
	}
}
