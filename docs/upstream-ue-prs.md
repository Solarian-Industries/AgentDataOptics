# Upstream Unreal Engine Pull Requests & ADO Coverage

This page tracks the **27 open pull requests** submitted to `EpicGames/UnrealEngine` during Agent Data Optics (ADO) development, UE 5.9 Known Issues investigation, and lighting/rendering hazard audits — **22 paired directly with live ADO detectors** (including 6 with built-in stock-UE-5.9 AutoFixes, plus `AutoFixMetaHumanWholeRigHeadPose` for 7 AutoFixes total) and **5 companion upstream engine-only fixes** — so teams can run live detection and workarounds today while upstream PRs await Epic review and merge.

> **Access Note:** `EpicGames/UnrealEngine` is a private GitHub repository. Clicking the `github.com/EpicGames/UnrealEngine/pull/...` links below requires a GitHub account linked to an Epic Games account (otherwise GitHub returns `404`).

---

## MetaHuman, RigLogic, UAF & Groom (7 PRs)

| PR | Issue / Area | Engine Bug & Upstream Fix | ADO Detector & Stock-UE-5.9 AutoFix |
|---|---|---|---|
| [#15578](https://github.com/EpicGames/UnrealEngine/pull/15578) | MetaHuman Collar Seam | Preserves authored smooth DNA and collar-seam normals across Interchange import and SkeletalMesh rebuilds. | `RunModularSeamDifferentialOptics` + **`AutoFixModularCharacterSeams`** |
| [#15584](https://github.com/EpicGames/UnrealEngine/pull/15584) | MetaHuman Baked Skin Seams | Dilates UV gutters on baked skin textures to prevent black seam bleed across Virtual Texture mips. | `AuditMetaHumanBakedTextureSeams` + **`AutoFixMetaHumanBakedTextureSeams`** |
| [#15585](https://github.com/EpicGames/UnrealEngine/pull/15585) | MetaHuman Breast LOD Drift | Preserves DNA neutral on LOD-dropped corrective joints and retains pectoral weights across body LODs. | `AuditSkeletalMeshLodPoseParity` + **`AutoFixMetaHumanBreastLodParity`** |
| [#15589](https://github.com/EpicGames/UnrealEngine/pull/15589) | Medium MetaHuman Card Groom | Generates guides from un-decimated strands and guards against degenerate coplanar RBF bindings. | `AuditGroomCardBindingAndRbfHealth` + **`AutoFixMetaHumanMediumGroomCardBinding`** |
| [#15590](https://github.com/EpicGames/UnrealEngine/pull/15590) | UAF MetaHuman Editor Pose | Wires `UpdateControlRigRefPoseIfNeeded` in `UAFControlRig` and relinks `MetaHuman_Module` override variables during assembly. | `AuditUafMetaHumanEditorPose` + **`AutoFixUafMetaHumanEditorPose`** |
| [#15592](https://github.com/EpicGames/UnrealEngine/pull/15592) | MetaHumanAnimator View A | Fixes darkened View A lighting by disabling `FootagePlane` shadows/DFAO, matching ShowFlags, and fixing EV100 exposure sync. | `RunLumenLookdevDataOptics` & `AuditLumenAndRayTracingSceneHazards` (`LOOKDEV_UNLIT_BACKDROP_CASTS_SHADOW`, `LOOKDEV_UNLIT_BACKDROP_IN_DISTANCE_FIELD`) |
| [#15593](https://github.com/EpicGames/UnrealEngine/pull/15593) | MetaHumanAnimator Control Rig | Aligns Performance Control Rig shapes with Face skeletal mesh transform and fixes double-applied parent actor transform. | Upstream engine fix |

*Note: ADO also ships **`AutoFixMetaHumanWholeRigHeadPose`** (paired with `AuditMetaHumanFaceBodyPoseDrift`) as a stock-UE-5.9 static-pose/lookdev workaround for the Whole-Rig Head Pose Driven by Unmatched Body known issue.*

---

## Nanite (2 PRs)

| PR | Issue / Area | Engine Bug & Upstream Fix | ADO Detector |
|---|---|---|---|
| [#15582](https://github.com/EpicGames/UnrealEngine/pull/15582) | Nanite Hidden Shadows | Preserves hidden shadow casting for `bOwnerNoSee` / `bOnlyOwnerSee` Nanite primitives in Virtual Shadow Maps. | `AuditNaniteAssemblyAndShadowVisibility` (`NANITE_OWNERSHIP_HIDDEN_SHADOW_DROPPED`) |
| [#15583](https://github.com/EpicGames/UnrealEngine/pull/15583) | Nanite Assembly Negative Scale | Fixes inverted winding, normals, and tangent sign on negatively scaled Nanite Assembly parts. | `AuditNaniteAssemblyAndShadowVisibility` (`NANITE_ASSEMBLY_NEGATIVE_SCALE_INVERTED_WINDING`) |

---

## Lumen, Ray Tracing & Substrate (6 PRs)

| PR | Tracker / Area | Engine Bug & Upstream Fix | ADO Detector & Stock-UE-5.9 AutoFix |
|---|---|---|---|
| [#15600](https://github.com/EpicGames/UnrealEngine/pull/15600) | `UE-313528` (Lumen / Nanite) | Excludes Custom Primitive Data materials from Lumen Card Sharing. | `AuditLumenAndRayTracingSceneHazards` (`LUMEN_CARD_SHARING_CPD_COLLISION`) + **`AutoFixLumenCardSharingForCustomPrimitiveData`** |
| [#15601](https://github.com/EpicGames/UnrealEngine/pull/15601) | Lumen HWRT Refraction | Stops refraction loop on initial miss and one-sided backface hits. | `AuditLumenAndRayTracingSceneHazards` (`LUMEN_HWRT_MASKED_REFRACTION_PHANTOM_RAY_RISK`) |
| [#15602](https://github.com/EpicGames/UnrealEngine/pull/15602) | Lumen / Substrate Reflections | Fixes Substrate `(+1,+1)` normal offset in screen traces and guards `NoV <= 0` reflection rays. | `RunLumenLookdevDataOptics` (`LUMEN_REFLECTION_NEGATIVE_NOV_NAN_RISK`, `LUMEN_REFLECTION_SUBGEOMETRIC_BLACK_SPOTS`) |
| [#15603](https://github.com/EpicGames/UnrealEngine/pull/15603) | Lumen HWRT Mesh Cards | Initializes and clears `SceneInstanceIndexToMeshCardsIndexBuffer` for freed and dynamic GPUScene slots. | `AuditLumenAndRayTracingSceneHazards` (`LUMEN_DYNAMIC_RT_NIAGARA_MESHCARDS_ALIAS_RISK`) |
| [#15604](https://github.com/EpicGames/UnrealEngine/pull/15604) | Classic RT Shadows | Fixes uninitialized `FMinimalPayload`, unclamped `EpsilonRay.TMax`, and rejected capsule light samples in `RayTracingOcclusionRGS`. | `AuditLumenAndRayTracingSceneHazards` (`RT_SHADOWS_CAPSULE_SOURCE_LENGTH_LEAK_RISK`) |
| [#15618](https://github.com/EpicGames/UnrealEngine/pull/15618) | `UE-263190` (HWRT Shaders) | Guards `TextureCubeArraySample` with `USE_FORCE_TEXTURE_MIP` for non-pixel ray tracing stages. | `AuditLumenAndRayTracingSceneHazards` (`HWRT_TEXTURE_CUBE_ARRAY_SAMPLE_OPCODE_ERROR`) |

---

## Virtual Shadow Maps, DFAO, Local Exposure, HZB & Scene Rendering (12 PRs)

| PR | Tracker / Area | Engine Bug & Upstream Fix | ADO Detector |
|---|---|---|---|
| [#15610](https://github.com/EpicGames/UnrealEngine/pull/15610) | `UE-254119` (MoviePlayer) | Advances frame counters before ticking engine in `WaitForMovieToFinish`. | Upstream engine fix |
| [#15611](https://github.com/EpicGames/UnrealEngine/pull/15611) | `UE-328823` (VSM / Nanite) | Respects `ShadowCacheInvalidationBehavior` for Nanite skinned mesh deformation. | `AuditLumenAndRayTracingSceneHazards` (`VSM_NANITE_SKINNED_RIGID_INVALIDATION_RISK`) |
| [#15612](https://github.com/EpicGames/UnrealEngine/pull/15612) | `UE-327117` (Local Exposure) | Prevents Local Exposure and `VisualizeHDR` from causing extreme `PreExposure` swings. | `AuditLumenAndRayTracingSceneHazards` (`LOCAL_EXPOSURE_PREEXPOSURE_SWING_RISK`) |
| [#15613](https://github.com/EpicGames/UnrealEngine/pull/15613) | `UE-351204` (VSM Distant Lights) | Avoids invalidating clean distant lights every frame. | `AuditLumenAndRayTracingSceneHazards` (`VSM_DISTANT_POINT_LIGHT_CACHE_THRASH_RISK`) |
| [#15614](https://github.com/EpicGames/UnrealEngine/pull/15614) | `UE-291212` (GPULightmass) | Fixes `FLightShaderConstants` HLSL/C++ layout mismatch breaking stationary lights with Shadow Maps. | Upstream engine fix |
| [#15615](https://github.com/EpicGames/UnrealEngine/pull/15615) | `UE-295719` (Sublevel Lighting) | Preserves resolved `LightGuid` and `MapBuildDataId` across sublevel visibility toggles in cooked builds. | Upstream engine fix |
| [#15616](https://github.com/EpicGames/UnrealEngine/pull/15616) | `UE-238815` (Water) | Disables static shadows and static lighting on internal `WaterBodyMeshComponent`. | `AuditLumenAndRayTracingSceneHazards` (`WATER_BODY_STATIC_SHADOW_BAKE_RISK`) |
| [#15617](https://github.com/EpicGames/UnrealEngine/pull/15617) | `UE-237012` (Global Distance Field) | Fixes `PrimitiveModifiedBounds` memory leak when `bDisableWorldRendering` is true. | Upstream engine fix |
| [#15619](https://github.com/EpicGames/UnrealEngine/pull/15619) | `UE-261854` (DFAO) | Fixes double-scaled velocity UV and uses point sampler in DFAO history update. | `AuditLumenAndRayTracingSceneHazards` (`DFAO_HISTORY_VELOCITY_UV_OFFSET_RISK`) |
| [#15620](https://github.com/EpicGames/UnrealEngine/pull/15620) | `UE-384626` (VSM Non-Nanite) | Preserves `VSM_FLAG_DETAIL_GEOMETRY` on unreferenced cached pages for invalidation. | `AuditLumenAndRayTracingSceneHazards` (`VSM_NONNANITE_UNREFERENCED_GHOST_SHADOW_RISK`) |
| [#15621](https://github.com/EpicGames/UnrealEngine/pull/15621) | `UE-347065` (XR / HZB) | Tests both eyes in HZB occlusion under Instanced Stereo. | `AuditLumenAndRayTracingSceneHazards` (`HZB_OCCLUSION_FLUSH_OR_STEREO_RISK`) |
| [#15622](https://github.com/EpicGames/UnrealEngine/pull/15622) | `UE-347709` (HZB Occlusion) | Ring-buffers `FHZBOcclusionTester` readbacks and checks `IsReady` before `Lock` to avoid render-thread flushes. | `AuditLumenAndRayTracingSceneHazards` (`HZB_OCCLUSION_FLUSH_OR_STEREO_RISK`) |
