---
trigger: always_on
description: UE 5.9 engine-contract verification, live-GPU calibration tests, component/OFPA traps, heuristic hygiene, and cross-platform packaging discipline for AgentDataOptics
---

# UE 5.9 Engineering Invariants (AgentDataOptics)

1. **Verify UE 5.9 `.cpp` Contracts Over Header Assumptions:**
   - Before calling UE 5.9 rendering, capture, material, animation, or physics APIs (or referencing any CVar), inspect the actual `.cpp` implementation in local Launcher UE 5.9 (`C:\Program Files\Epic Games\UE_5.9\Engine\Source\` and `Engine\Plugins\`).
   - Confirm exact CVar names/defaults (every CVar in `Source/` must pass `tools/checks/check_ue59_cvar_names.py`), silent `USceneCaptureComponent2D` / `UTextureRenderTarget2D::IsSRGB()` / `ExtendDefaultLuminanceRange` overrides, unchecked preconditions (`GetEditorOnlyData()`, `AreBoneTransformsValid()`, CDO `check()`), and hidden mutations/destruction (`Hit.GetActor()` Lightweight Instance hydration, `bAutoDestroy` under `-NullRHI`, `Broadcast()` async derived-data races).
2. **Live-GPU Analytical Calibration Tests:**
   - Every GPU/render/optics lens must include at least one live-GPU test with an analytically known input and tight numeric bounds (e.g., solid `#404040` `UBorder` single-gamma WCAG bounds, `10 mm` shifted GeometryCache RMSE `9.5..10.5 mm`, extreme-normal `NegativeNoV`), not merely `bPassed == true` or synthetic CPU buffers.
   - Use realistic contrasting fixtures in negative/sanity tests (e.g., `#20242C` panel with `#FFFFFF` text + `#000000` translucent drop shadow, not identical toy colors).
3. **Component, OFPA & Topology Hygiene:**
   - Resolve `LeaderPoseComponent` from `USkinnedMeshComponent` (covers both `USkeletalMeshComponent` and `UChaosClothComponent`) and temporarily enable/restore `bEnableAnimation` when scrubbing an explicit animation asset.
   - Do not treat `Cast<UMeshComponent>` as "solid groundable prop" (`UGroomComponent`, `UWidgetComponent`, `UHeterogeneousVolumeComponent`, `UCableComponent`, and Paper2D sprites inherit `UMeshComponent`); verify valid assets on `StaticMesh`/`SkinnedMesh`/`DynamicMesh` before accumulating `Bounds`.
   - For OFPA / World Partition labels, check `GetActorLabel()` alongside `GetName()` and tokenize with `FChar::IsAlpha` (handles UE-numbered `"Floor2"` without skipping `"Background_Rock"` / `"FloorLamp2"`).
   - Hold `TWeakObjectPtr` across any `TickComponent()` / `ProcessEvent()` / `CaptureScene()` call and guard `ON_SCOPE_EXIT` restores with `IsValid()`.
   - Honor `ValidSectionVertexMask` consistently in every vertex/triangle loop, and gate `MeshToImportVertexMap` indexed pairing strictly on `ActiveLOD == 0` with `FSkeletalMeshConstAttributes` part validation.
4. **Heuristic & Cross-Platform Build Hygiene:**
   - Never ship discontinuous threshold cliffs, non-invariant motion heuristics (subtract rigid centroid shift; fall back to `1.0` when `RateScale == 0` instead of clamping to `1e-3`), or silent tie-breaks on ambiguous matches (`MatchCount == 1`, else fall back).
   - Sweep every `static` helper/constant in a namespace whenever adding `#if WITH_EDITOR` guards for `!WITH_EDITOR` / Apple Clang `-Werror,-Wunused-function`.
   - Stage `RunUAT BuildPlugin` to a short repo-local path (`Saved\StagedPlugin_*`) for Windows 260-char safety; never pass `-NoLoadStartupPackages` to UE 5.9 `UnrealEditor-Cmd.exe`.
