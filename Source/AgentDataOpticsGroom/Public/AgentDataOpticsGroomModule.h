// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Optional LoadingPhase=None adapter module for Unreal Engine's built-in HairStrands plugin.

#pragma once

#include "Modules/ModuleInterface.h"

class FAgentDataOpticsGroomModule : public IModuleInterface
{
public:
	virtual void StartupModule() override;
	virtual void ShutdownModule() override;
};
