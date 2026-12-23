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
		FModuleManager& MM = FModuleManager::Get();
		if (const TSharedPtr<IPlugin> HairPlugin = PM.FindEnabledPlugin(TEXT("HairStrands")); HairPlugin.IsValid())
		{
			if (!MM.IsModuleLoaded(TEXT("AgentDataOpticsGroom")) && MM.ModuleExists(TEXT("AgentDataOpticsGroom")))
			{
				MM.LoadModule(TEXT("AgentDataOpticsGroom"));
			}
		}
		if (const TSharedPtr<IPlugin> GeoCachePlugin = PM.FindEnabledPlugin(TEXT("GeometryCache")); GeoCachePlugin.IsValid())
		{
			if (!MM.IsModuleLoaded(TEXT("AgentDataOpticsGeoCache")) && MM.ModuleExists(TEXT("AgentDataOpticsGeoCache")))
			{
				MM.LoadModule(TEXT("AgentDataOpticsGeoCache"));
			}
		}
	}
};

IMPLEMENT_MODULE(FAgentDataOpticsEditorModule, AgentDataOpticsEditor)
