// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#pragma once

#include "ADO/ADO_SceneLabels.h"
#include "ADO/ADO_UiLayout.h"
#include "AgentDataOpticsTypes.h"

class SWidget;
class UWorld;

#if ADO_WITH_UMG_HUD

namespace ADOUiLayout
{
	/** Lays a widget out at Width x Height pixels and lists its visible widgets in paint order. Needs Slate, not a GPU. */
	TArray<ADO_NS::FUiLayoutElement> Collect(const TSharedRef<SWidget>& Root, int32 Width, int32 Height, float DpiScale);

	/** The same for a widget already on screen in its own window, left where it is. */
	TArray<ADO_NS::FUiLayoutElement> CollectInPlace(const SWidget& Root, int32 Width, int32 Height, float Scale);

	/** Everything opaque in the game window now, in pixels of a window of ViewSize. */
	TArray<ADO_NS::FHudPanel> FindGameHudPanels(UWorld& World, FIntPoint ViewSize);

	FADOUiOrganizationReport ToReflected(const ADO_NS::FUiLayoutReport& In);

#if ADO_WITH_SCENE_LABELS
	/** The visible text render components and world-space widgets with text. */
	TArray<ADO_NS::FSceneLabelInput> GatherSceneLabels(UWorld& World);
#endif
}

#endif // ADO_WITH_UMG_HUD
