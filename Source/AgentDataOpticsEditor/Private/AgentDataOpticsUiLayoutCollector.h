// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#pragma once

#include "ADO/ADO_UiLayout.h"
#include "AgentDataOpticsTypes.h"

class SWidget;

#if ADO_WITH_UMG_HUD

namespace ADOUiLayout
{
	/** Lays a widget out at Width x Height pixels and lists its visible widgets in paint order. Needs Slate, not a GPU. */
	TArray<ADO_NS::FUiLayoutElement> Collect(const TSharedRef<SWidget>& Root, int32 Width, int32 Height, float DpiScale);

	FADOUiOrganizationReport ToReflected(const ADO_NS::FUiLayoutReport& In);
}

#endif // ADO_WITH_UMG_HUD
