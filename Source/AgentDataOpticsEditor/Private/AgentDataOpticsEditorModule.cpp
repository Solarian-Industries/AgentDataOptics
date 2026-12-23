// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "Interfaces/IPluginManager.h"
#include "Modules/ModuleManager.h"

class FAgentDataOpticsEditorModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		// Dynamically load optional LoadingPhase=None adapter modules ONLY when the user's
		// project actually has the corresponding built-in UE plugin enabled.
		IPluginManager& PM = IPluginManager::Get();
		if (const TSharedPtr<IPlugin> HairPlugin = PM.FindEnabledPlugin(TEXT("HairStrands")); HairPlugin.IsValid())
		{
			if (!FModuleManager::Get().IsModuleLoaded(TEXT("AgentDataOpticsGroom")))
			{
				FModuleManager::Get().LoadModule(TEXT("AgentDataOpticsGroom"));
			}
		}
		if (const TSharedPtr<IPlugin> GeoCachePlugin = PM.FindEnabledPlugin(TEXT("GeometryCache")); GeoCachePlugin.IsValid())
		{
			if (!FModuleManager::Get().IsModuleLoaded(TEXT("AgentDataOpticsGeoCache")))
			{
				FModuleManager::Get().LoadModule(TEXT("AgentDataOpticsGeoCache"));
			}
		}
	}
};

IMPLEMENT_MODULE(FAgentDataOpticsEditorModule, AgentDataOpticsEditor)
