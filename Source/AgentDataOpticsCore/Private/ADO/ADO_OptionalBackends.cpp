// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_OptionalBackends.h"

#include "HAL/CriticalSection.h"
#include "Misc/ScopeRWLock.h"
#include "Modules/ModuleManager.h"

namespace ADO_NS
{
	namespace OptionalBackendsInternal
	{
		static FRWLock GBackendLock;
		static FGroomBackendHooks GGroomHooks;
		static bool bHasGroomHooks = false;

		static FGeoCacheBackendHooks GGeoCacheHooks;
		static bool bHasGeoCacheHooks = false;

#if !defined(ADO_VENDORED) || !ADO_VENDORED
		static bool bAttemptedLazyGroomLoad = false;
		static bool bAttemptedLazyGeoCacheLoad = false;

		static void TryEnsureGroomBackendLoaded()
		{
			if (!IsInGameThread() || IsEngineExitRequested() || bAttemptedLazyGroomLoad)
			{
				return;
			}
			{
				FReadScopeLock Lock(GBackendLock);
				if (bHasGroomHooks)
				{
					return;
				}
			}
			FModuleManager& MM = FModuleManager::Get();
			if (!MM.IsModuleLoaded(TEXT("HairStrandsCore")))
			{
				return;
			}
			bAttemptedLazyGroomLoad = true;
			if (!MM.IsModuleLoaded(TEXT("AgentDataOpticsGroom")) && MM.ModuleExists(TEXT("AgentDataOpticsGroom")))
			{
				MM.LoadModule(TEXT("AgentDataOpticsGroom"));
			}
		}

		static void TryEnsureGeoCacheBackendLoaded()
		{
			if (!IsInGameThread() || IsEngineExitRequested() || bAttemptedLazyGeoCacheLoad)
			{
				return;
			}
			{
				FReadScopeLock Lock(GBackendLock);
				if (bHasGeoCacheHooks)
				{
					return;
				}
			}
			FModuleManager& MM = FModuleManager::Get();
			if (!MM.IsModuleLoaded(TEXT("GeometryCache")))
			{
				return;
			}
			bAttemptedLazyGeoCacheLoad = true;
			if (!MM.IsModuleLoaded(TEXT("AgentDataOpticsGeoCache")) && MM.ModuleExists(TEXT("AgentDataOpticsGeoCache")))
			{
				MM.LoadModule(TEXT("AgentDataOpticsGeoCache"));
			}
		}
#endif
	}

	void RegisterGroomBackend(const FGroomBackendHooks& Hooks)
	{
		FWriteScopeLock Lock(OptionalBackendsInternal::GBackendLock);
		OptionalBackendsInternal::GGroomHooks = Hooks;
		OptionalBackendsInternal::bHasGroomHooks =
			(Hooks.InspectGroom != nullptr ||
			 Hooks.ReadStrands != nullptr ||
			 Hooks.InspectGroomAsset != nullptr ||
			 Hooks.AuditGroomCardBindingAndRbfHealth != nullptr ||
			 Hooks.AutoFixMetaHumanMediumGroomCardBinding != nullptr ||
			 Hooks.DoesMaterialSlotRequireHairStrandsUsage != nullptr);
	}

	void UnregisterGroomBackend()
	{
		FWriteScopeLock Lock(OptionalBackendsInternal::GBackendLock);
		OptionalBackendsInternal::GGroomHooks = FGroomBackendHooks();
		OptionalBackendsInternal::bHasGroomHooks = false;
#if !defined(ADO_VENDORED) || !ADO_VENDORED
		OptionalBackendsInternal::bAttemptedLazyGroomLoad = true;
#endif
	}

	bool TryGetGroomBackend(FGroomBackendHooks& OutHooks)
	{
#if !defined(ADO_VENDORED) || !ADO_VENDORED
		OptionalBackendsInternal::TryEnsureGroomBackendLoaded();
#endif
		FReadScopeLock Lock(OptionalBackendsInternal::GBackendLock);
		if (!OptionalBackendsInternal::bHasGroomHooks)
		{
			OutHooks = FGroomBackendHooks();
			return false;
		}
		OutHooks = OptionalBackendsInternal::GGroomHooks;
		return true;
	}

	bool IsGroomBackendAvailable()
	{
#if ADO_WITH_GROOM
		return true;
#else
#if !defined(ADO_VENDORED) || !ADO_VENDORED
		OptionalBackendsInternal::TryEnsureGroomBackendLoaded();
#endif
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
#if !defined(ADO_VENDORED) || !ADO_VENDORED
		OptionalBackendsInternal::bAttemptedLazyGeoCacheLoad = true;
#endif
	}

	bool TryGetGeoCacheBackend(FGeoCacheBackendHooks& OutHooks)
	{
#if !defined(ADO_VENDORED) || !ADO_VENDORED
		OptionalBackendsInternal::TryEnsureGeoCacheBackendLoaded();
#endif
		FReadScopeLock Lock(OptionalBackendsInternal::GBackendLock);
		if (!OptionalBackendsInternal::bHasGeoCacheHooks)
		{
			OutHooks = FGeoCacheBackendHooks();
			return false;
		}
		OutHooks = OptionalBackendsInternal::GGeoCacheHooks;
		return true;
	}

	bool IsGeoCacheBackendAvailable()
	{
#if ADO_WITH_GEOMETRY_CACHE
		return true;
#else
#if !defined(ADO_VENDORED) || !ADO_VENDORED
		OptionalBackendsInternal::TryEnsureGeoCacheBackendLoaded();
#endif
		FReadScopeLock Lock(OptionalBackendsInternal::GBackendLock);
		return OptionalBackendsInternal::bHasGeoCacheHooks;
#endif
	}
}
