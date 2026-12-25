// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Optional LoadingPhase=None adapter module for Unreal Engine's built-in GeometryCache plugin.

#pragma once

#include "Modules/ModuleInterface.h"

class FAgentDataOpticsGeoCacheModule : public IModuleInterface
{
public:
	virtual void StartupModule() override;
	virtual void ShutdownModule() override;
};
