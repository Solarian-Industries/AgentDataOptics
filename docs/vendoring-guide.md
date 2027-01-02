# Vendoring Guide — Zero-Dependency Embedding of `AgentDataOpticsCore`

Plugins distributed on Fab / Unreal Engine Marketplace (such as **PhysicsDirector**) must ship with **zero external plugin dependencies**, while still allowing end users to enable **both** the consumer plugin *and* the standalone **AgentDataOptics** plugin in the same Unreal Engine 5.9+ project simultaneously.

---

## 1. Why You Cannot Vendor `USTRUCT` / `UCLASS` Verbatim

Unreal Header Tool (`UHT`) registers every `UCLASS`, `USTRUCT`, and `UENUM` in a global reflection namespace per module and generates linker exports for them. Copying reflected headers between two plugins causes immediate UHT name collisions or duplicate linker symbols when both plugins are enabled together.

`AgentDataOptics` solves this with a strict two-layer architecture:

1. **Layer A — `AgentDataOpticsCore` (`Source/AgentDataOpticsCore/Public/ADO/`):**
   - **Zero UHT macros** (`no UCLASS`, `no USTRUCT`, `no UENUM`, `no .generated.h`).
   - Every type and function lives inside the configurable namespace macro **`ADO_NS`** (defaults to `AgentDataOpticsCore`) and export macro **`ADO_API`**.
   - Feature-gated via compile-time macros (`ADO_WITH_CHAOS_CLOTH`, `ADO_WITH_GROOM`, `ADO_WITH_GEOMETRY_COLLECTION`, etc.) so a consumer plugin never pulls in engine modules it doesn't use.
2. **Layer B — `AgentDataOpticsEditor` (`Source/AgentDataOpticsEditor/`):**
   - Lives **only** in the standalone `AgentDataOptics` plugin and exposes Blueprint/Python `USTRUCT`s + `UAgentDataOpticsSubsystem`.

When you vendor Layer A into your own plugin under a private namespace (e.g. `ADO_NS=PhysicsDirectorADO`, `ADO_VENDORED=1`, empty `ADO_API`), the linker sees two completely disjoint C++ namespaces (`AgentDataOpticsCore::*` and `PhysicsDirectorADO::*`) with zero symbol or reflection overlap.

---

## 2. Available Slices

| Slice Name | Files | Extra UE Module Dependencies |
| :--- | :--- | :--- |
| `core` *(always included)* | `ADO_Types.h`, `ADO_OptionalBackends.h/.cpp`, `ADO_OpticsShared.h/.cpp`, `ADO_PngStrip`, `ADO_RhiGuards`, `ADO_SkinCache` | `Core`, `CoreUObject`, `Engine`, `RenderCore`, `RHI`, `UnrealEd`, `ImageCore`, `ImageWrapper`, `Json`, `MeshDescription`, `StaticMeshDescription`, `SkeletalMeshDescription`, `GeometryFramework`, `GeometryCore` |
| `multicomp` | `ADO_MultiComponent.h/.cpp` | *(none beyond `core`)* |
| `garment` | `ADO_GarmentFit.h/.cpp` | *(none beyond `core` — `ClothingSystemRuntimeInterface` is exported by core `Engine`; optional `ChaosClothAsset` reflection is toggled by `--no-chaos-cloth` / `ADO_WITH_CHAOS_CLOTH`)* |
| `contour` | `ADO_ContourSymmetry.h/.cpp` | *(none beyond `core`)* |
| `groom` | `ADO_Groom.h`, `ADO_GroomImpl.inl`, `ADO_Groom.cpp` | `HairStrandsCore` *(optional; disable with `--no-groom`)* |
| `destructible` | `ADO_Destructible.h/.cpp` | `GeometryCollectionEngine`, `Chaos` *(core UE Engine modules — zero UE plugin required)* |
| `seam_diff` | `ADO_SeamDiff.h/.cpp` | `AnimationCore` |
| `lod_pose_parity` | `ADO_LodPoseParity.h/.cpp` | `AnimationCore` |
| `nanite_optics` | `ADO_NaniteOptics.h/.cpp` | *(none beyond `core`)* |
| `pose_integrity` | `ADO_PoseIntegrity.h/.cpp` | *(none beyond `core` — zero RigLogic / UAF / MetaHuman plugin deps)* |
| `topology_audit` | `ADO_TopologyAudit.h/.cpp` | *(none beyond `core`)* |
| `deformation_diff` | `ADO_DeformationDiff.h`, `ADO_GeoCacheImpl.inl`, `ADO_DeformationDiff.cpp` | `GeometryCache` *(optional; disable with `--no-geometry-cache`)* |
| `level_grounding` | `ADO_LevelGrounding.h/.cpp` | *(none beyond `core`)* |
| `locomotion_vat` | `ADO_LocomotionVat.h/.cpp` | *(none beyond `core`)* |
| `lumen_lookdev` | `ADO_LumenLookdev.h/.cpp` | *(none beyond `core`)* |
| `umg_hud` | `ADO_UmgHud.h/.cpp`, `ADO_UiLayout.h/.cpp` | *(none beyond `core`)* |
| `niagara_vfx` | `ADO_NiagaraVfx.h/.cpp` | *(none beyond `core` — zero Niagara plugin link dep)* |
| `scene_labels` | `ADO_SceneLabels.h/.cpp` | `umg_hud` (HUD panels and the marked-up picture) |
| `perf_optics` | `ADO_PerfOptics.h/.cpp` | *(none beyond `core` — uses core `RHI` `GPUProfiler`, `RenderCore`, and `UnrealEd` `UEditorPerformanceSettings`; the consuming module needs `Slate` and `SlateCore` for setting the window size)* |
| `skin_weight_optics` | `ADO_SkinWeightOptics.h/.cpp` | `AnimationCore` |
| `physics_asset_optics` | `ADO_PhysicsAssetOptics.h/.cpp` | `AnimationCore` |
| `silhouette_trim_optics` | `ADO_SilhouetteAndTrimOptics.h/.cpp` | *(none beyond `core`)* |
| `cloth_solver_optics` | `ADO_ClothSolverOptics.h/.cpp` | `AnimationCore`, `ClothingSystemRuntimeCommon` *(core UE Engine modules — zero UE plugin required; ChaosCloth config read via zero-link reflection)* |
| `drape_and_layering` | `ADO_DrapeAndLayering.h/.cpp` | *(none beyond `core`)* |
| `morphology_optics` | `ADO_MorphologyOptics.h/.cpp`, `ADO_ShapeDescription.h/.cpp`, `ADO_ShapeDescriptionMath.h` | *(none beyond `core`)* |
| `bare_skin_optics` | `ADO_BareSkinOptics.h/.cpp` | *(none beyond `core`)* |
| `body_glove_optics` | `ADO_BodyGloveOptics.h/.cpp` | *(none beyond `core`)* |
| `anim_pipeline_optics` | `ADO_AnimPipelineOptics.h/.cpp` | *(none beyond `core` — zero `AnimGraph` / `RigLogic` / `ControlRig` link deps)* |
| `intramesh_dynamics_optics` | `ADO_IntraMeshDynamicsOptics.h/.cpp` | *(none beyond `core`)* |
| `cloth_morph_transient` | `ADO_ClothMorphTransientOptics.h/.cpp` | `AnimationCore`, `ClothingSystemRuntimeCommon` *(core UE Engine modules — zero UE plugin required)* |
| `stride_ratchet_optics` | `ADO_StrideRatchetOptics.h/.cpp` | `AnimationCore`, `ClothingSystemRuntimeCommon` *(core UE Engine modules — zero UE plugin required)* |
| `cloth_temporal_jitter` | `ADO_ClothTemporalJitterOptics.h/.cpp` | `AnimationCore`, `ClothingSystemRuntimeCommon` *(core UE Engine modules — zero UE plugin required)* |
| `extreme_pose_optics` | `ADO_ExtremePoseOptics.h/.cpp` | `AnimationCore`, `ClothingSystemRuntimeCommon`, `ClothingSystemRuntimeInterface`, `GeometryCore` *(core UE Engine modules — zero UE plugin required)* |

---

## 3. Step-by-Step Vendoring Workflow

### Step 1 — Export Selected Slices

Run `tools/vendor_ado.py` from `AgentDataOptics`:

```powershell
python tools/vendor_ado.py `
  --dest "C:\Path\To\MyPlugin\Source\MyPluginEditor\Private\ThirdParty\AgentDataOptics" `
  --namespace MyPluginADO `
  --slices core,multicomp,garment,contour,groom,destructible,seam_diff
```

This writes:
- `ADO/ADO_Config.h` (auto-generated with `ADO_VENDORED=1`, `ADO_NS=MyPluginADO`, empty `ADO_API`, and matching `ADO_WITH_*` flags)
- Only the requested headers (`ADO/ADO_*.h`) and `.cpp` files
- `ADO_VENDOR_STAMP.json` recording the upstream Git commit SHA, slice list, and SHA-256 hash of every vendored file

### Step 2 — Wire `PrivateIncludePaths` in Your Editor Module's `Build.cs`

```csharp
PrivateIncludePaths.Add(Path.Combine(ModuleDirectory, "Private", "ThirdParty", "AgentDataOptics"));
```

Because Unreal Build Tool automatically compiles all `.cpp` files under `Private/`, no manual source-file list is needed.

### Step 3 — Call `MyPluginADO::*` From Your Thin Subsystem Wrapper

```cpp
#include "ADO/ADO_GarmentFit.h"

const MyPluginADO::FGarmentFitReport CoreReport =
    MyPluginADO::RunGarmentFitDataOptics(BodyComp, GarmentComp, CutawayPngPath);
```

Keep all `USTRUCT` / `UFUNCTION` reflection types inside your plugin's own public headers (`MyPluginTypes.h`) and copy fields across at the boundary.

### Step 4 — Record a Consumer Manifest & Verify Parity in CI

Store a small `ado_vendor.json` at the root of your plugin (e.g. `Plugins/PhysicsDirector/ado_vendor.json`) and run `--check` in CI or pre-commit hooks to catch unintended local drift:

```powershell
python tools/vendor_ado.py `
  --dest "C:\Path\To\MyPlugin\Source\MyPluginEditor\Private\ThirdParty\AgentDataOptics" `
  --namespace MyPluginADO `
  --slices core,multicomp,garment,contour,groom,destructible,seam_diff `
  --check
```

---

## 4. Mandatory Coexistence Verification Matrix

Before shipping a vendored release, verify both configurations in UE 5.9+:

1. **Test A — Standalone Consumer (Zero External Dep):** Build and run automation tests with **only** your plugin enabled (`AgentDataOptics` absent).
2. **Test B — Side-by-Side Coexistence:** Enable **both** your plugin and standalone `AgentDataOptics` in the same `.uproject`. Verify clean compilation (0 UHT collisions, 0 duplicate symbols) and run both automation suites simultaneously:
   ```powershell
   UnrealEditor-Cmd.exe MyProject.uproject -NullRHI -Unattended -NoSplash `
     -ExecCmds="Automation RunTests AgentDataOptics+MyPlugin.DataOptics;Quit"
   ```
