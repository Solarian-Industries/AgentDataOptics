// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_OptionalBackends.h"

#include "HAL/CriticalSection.h"
#include "Misc/ScopeRWLock.h"
#include "Modules/ModuleManager.h"
#include <atomic>

namespace ADO_NS
{
	namespace OptionalBackendsInternal
	{
		// Function-local Meyer's singletons guarantee safe cross-TU initialization order
		// when vendored builds (ADO_WITH_GROOM=1 / ADO_WITH_GEOMETRY_CACHE=1) self-register at static init.
		static FRWLock& GetBackendLock()
		{
			static FRWLock Lock;
			return Lock;
		}
		static FGroomBackendHooks& GetGroomHooks()
		{
			static FGroomBackendHooks Hooks;
			return Hooks;
		}
		static bool& GetHasGroomHooks()
		{
			static bool bHas = false;
			return bHas;
		}
		static FGeoCacheBackendHooks& GetGeoCacheHooks()
		{
			static FGeoCacheBackendHooks Hooks;
			return Hooks;
		}
		static bool& GetHasGeoCacheHooks()
		{
			static bool bHas = false;
			return bHas;
		}

#if !defined(ADO_VENDORED) || !ADO_VENDORED
		static std::atomic<bool> GAttemptedLazyGroomLoad{ false };
		static std::atomic<bool> GAttemptedLazyGeoCacheLoad{ false };

		static void TryEnsureGroomBackendLoaded()
		{
			if (!IsInGameThread() || IsEngineExitRequested() || GAttemptedLazyGroomLoad.load(std::memory_order_acquire))
			{
				return;
			}
			{
				FReadScopeLock Lock(GetBackendLock());
				if (GetHasGroomHooks())
				{
					return;
				}
			}
			FModuleManager& MM = FModuleManager::Get();
			if (!MM.IsModuleLoaded(TEXT("HairStrandsCore")))
			{
				return;
			}
			GAttemptedLazyGroomLoad.store(true, std::memory_order_release);
			if (!MM.IsModuleLoaded(TEXT("AgentDataOpticsGroom")) && MM.ModuleExists(TEXT("AgentDataOpticsGroom")))
			{
				MM.LoadModule(TEXT("AgentDataOpticsGroom"));
			}
		}

		static void TryEnsureGeoCacheBackendLoaded()
		{
			if (!IsInGameThread() || IsEngineExitRequested() || GAttemptedLazyGeoCacheLoad.load(std::memory_order_acquire))
			{
				return;
			}
			{
				FReadScopeLock Lock(GetBackendLock());
				if (GetHasGeoCacheHooks())
				{
					return;
				}
			}
			FModuleManager& MM = FModuleManager::Get();
			if (!MM.IsModuleLoaded(TEXT("GeometryCache")))
			{
				return;
			}
			GAttemptedLazyGeoCacheLoad.store(true, std::memory_order_release);
			if (!MM.IsModuleLoaded(TEXT("AgentDataOpticsGeoCache")) && MM.ModuleExists(TEXT("AgentDataOpticsGeoCache")))
			{
				MM.LoadModule(TEXT("AgentDataOpticsGeoCache"));
			}
		}
#endif
	}

	void RegisterGroomBackend(const FGroomBackendHooks& Hooks)
	{
		FWriteScopeLock Lock(OptionalBackendsInternal::GetBackendLock());
		OptionalBackendsInternal::GetGroomHooks() = Hooks;
		OptionalBackendsInternal::GetHasGroomHooks() =
			(Hooks.InspectGroom != nullptr ||
			 Hooks.ReadStrands != nullptr ||
			 Hooks.InspectGroomAsset != nullptr ||
			 Hooks.AuditGroomCardBindingAndRbfHealth != nullptr ||
			 Hooks.AutoFixMetaHumanMediumGroomCardBinding != nullptr ||
			 Hooks.DoesMaterialSlotRequireHairStrandsUsage != nullptr ||
			 Hooks.HasZeroRbfGlobalInterpCrashHazard != nullptr ||
			 Hooks.RebuildBindingAndRefreshComponent != nullptr);
#if !defined(ADO_VENDORED) || !ADO_VENDORED
		OptionalBackendsInternal::GAttemptedLazyGroomLoad.store(false, std::memory_order_release);
#endif
	}

	void UnregisterGroomBackend()
	{
		FWriteScopeLock Lock(OptionalBackendsInternal::GetBackendLock());
		OptionalBackendsInternal::GetGroomHooks() = FGroomBackendHooks();
		OptionalBackendsInternal::GetHasGroomHooks() = false;
#if !defined(ADO_VENDORED) || !ADO_VENDORED
		// Only lock out future lazy loads during engine shutdown (allow Live Coding / hot-reload recovery!)
		OptionalBackendsInternal::GAttemptedLazyGroomLoad.store(IsEngineExitRequested(), std::memory_order_release);
#endif
	}

	bool TryGetGroomBackend(FGroomBackendHooks& OutHooks)
	{
#if !defined(ADO_VENDORED) || !ADO_VENDORED
		OptionalBackendsInternal::TryEnsureGroomBackendLoaded();
#endif
		FReadScopeLock Lock(OptionalBackendsInternal::GetBackendLock());
		if (!OptionalBackendsInternal::GetHasGroomHooks())
		{
			OutHooks = FGroomBackendHooks();
			return false;
		}
		OutHooks = OptionalBackendsInternal::GetGroomHooks();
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
		FReadScopeLock Lock(OptionalBackendsInternal::GetBackendLock());
		return OptionalBackendsInternal::GetHasGroomHooks();
#endif
	}

	void RegisterGeoCacheBackend(const FGeoCacheBackendHooks& Hooks)
	{
		FWriteScopeLock Lock(OptionalBackendsInternal::GetBackendLock());
		OptionalBackendsInternal::GetGeoCacheHooks() = Hooks;
		OptionalBackendsInternal::GetHasGeoCacheHooks() = (Hooks.CompareMeshToGeometryCache != nullptr);
#if !defined(ADO_VENDORED) || !ADO_VENDORED
		OptionalBackendsInternal::GAttemptedLazyGeoCacheLoad.store(false, std::memory_order_release);
#endif
	}

	void UnregisterGeoCacheBackend()
	{
		FWriteScopeLock Lock(OptionalBackendsInternal::GetBackendLock());
		OptionalBackendsInternal::GetGeoCacheHooks() = FGeoCacheBackendHooks();
		OptionalBackendsInternal::GetHasGeoCacheHooks() = false;
#if !defined(ADO_VENDORED) || !ADO_VENDORED
		OptionalBackendsInternal::GAttemptedLazyGeoCacheLoad.store(IsEngineExitRequested(), std::memory_order_release);
#endif
	}

	bool TryGetGeoCacheBackend(FGeoCacheBackendHooks& OutHooks)
	{
#if !defined(ADO_VENDORED) || !ADO_VENDORED
		OptionalBackendsInternal::TryEnsureGeoCacheBackendLoaded();
#endif
		FReadScopeLock Lock(OptionalBackendsInternal::GetBackendLock());
		if (!OptionalBackendsInternal::GetHasGeoCacheHooks())
		{
			OutHooks = FGeoCacheBackendHooks();
			return false;
		}
		OutHooks = OptionalBackendsInternal::GetGeoCacheHooks();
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
		FReadScopeLock Lock(OptionalBackendsInternal::GetBackendLock());
		return OptionalBackendsInternal::GetHasGeoCacheHooks();
#endif
	}
}
