# AgentDataOptics

Deterministic VRAM, G-Buffer, two-sided garment fit, 3D symmetry, Groom, and Destructible metrology (**Data Optics**) for **Unreal Engine 5.9** — engineered for AI agents, automated QA gates, and zero-dependency plugin vendoring.

## Why AgentDataOptics?

Human-oriented beauty renders hide defects that autonomous pipelines must catch deterministically:
- **Floating / hovering garments** (e.g., dresses hovering 3–6 cm above shoulders or collarbones while passing one-sided poke-through checks)
- **Deformed / lumpy / asymmetric 3D characters** (e.g., melted faces hidden at 35 px resolution on full-body turnarounds or masked by bounding-box symmetry)
- **GPU SkinCache / Chaos Cloth / HairStrands VRAM divergence**, folded triangles, dihedral creases, modular body-part seam cracks, and fallback `WorldGridMaterial` regressions

`AgentDataOptics` reads back actual GPU buffers (`FGPUSkinCache`, `FHairStrandsDeformedResource`, SceneDepth / WorldNormal / BaseColor / HDR G-Buffer AOVs) on any Unreal-supported GPU (NVIDIA, AMD, Intel) with deterministic `-NullRHI` software rasterization fallbacks for headless CI, outputting both **structured numerical verdicts** and **pure-C++ diagnostic PNG strips** (zero UMG/Slate font dependencies).

**100% Native UE C++ — Zero External Dependencies:** Ready for standalone distribution (including Fab). Requires no Python runtime, no external SDKs, no local ML models, and no vendor-specific GPU hardware.

---

## Two-Module Architecture (Standalone Plugin + Zero-Collision Vendoring)

| Module | UHT Macros | Purpose |
|---|---|---|
| **`AgentDataOpticsCore`** | **Zero** (`UCLASS`/`USTRUCT`/`UENUM`-free) | 100% pure C++ metrology library inside configurable namespace `ADO_NS` (default `AgentDataOpticsCore`) with export macro `ADO_API`. Feature-gated via `ADO_WITH_CHAOS_CLOTH`, `ADO_WITH_GROOM`, `ADO_WITH_GEOMETRY_COLLECTION`. |
| **`AgentDataOpticsEditor`** | Thin UE Editor reflection layer | Exposes `UAgentDataOpticsSubsystem : public UEditorSubsystem` + `FADO*` Blueprint/Python structs + UE Automation Tests (`AgentDataOptics.*`). |

Because `AgentDataOpticsCore` has **zero UHT types**, any marketplace / FAB plugin (such as `PhysicsDirector`) can vendor `AgentDataOpticsCore` directly into its own `Private/ThirdParty/AgentDataOptics/` folder with a private `ADO_NS` namespace — shipping **zero external plugin dependencies** and **zero symbol or UHT collisions** even when a user also installs the standalone `AgentDataOptics` plugin.

---

## Lenses Included

1. **Mesh & GPU SkinCache Optics (`ADO_SkinCache`)**
   - Reads live `FGPUSkinCache` VRAM buffers (`ReadActualGpuSkinCacheGeometryForComponent`), compares CPU bone-only & CPU+MorphTarget positions against GPU VRAM, detects folded triangles, dihedral creases, edge stretch/compression strain, background pinholes, and `WorldGridMaterial` fallback regressions.
   - Sweeps animations across time (`RunAnimationDataOptics`) with an optional retarget-driver callback and emits 4-panel diagnostic strips + JSON reports.
2. **Two-Sided Garment Fit & Cloth Settle Optics (`ADO_GarmentFit`)**
   - `RunGarmentFitDataOptics`: Uniform spatial-grid 3D signed vertex-to-body-triangle clearance stratified across 7 anatomical zones (`CollarRim`, `Shoulders`, `UpperBack`, `UpperChest`, `Sleeves`, `WaistHips`, `SkirtDrape`) with 3D open-boundary collar rim detection, two-sided pass/fail bounds (poke-through AND support-zone hover), and a pure-C++ **4-Panel Tailor's Cross-Section Cutaway PNG** (`Mid-Sagittal Y-Z`, `Lateral Shoulder Y-Z`, `Coronal X-Z`, `Collar/Bust/Waist X-Y Rings`).
   - `RunClothSettleDeltaOptics`: Pre-sim vs. post-sim Chaos Cloth delta detecting `COLLIDER_CAPSULE_INFLATION_HOVER` and `FROZEN_RIGID_CLOTH_SIM`.
3. **Multi-Component Deep Z-Stack & Modular Seams (`ADO_MultiComponent`)**
   - `RunActorMultiComponentDataOptics`: Widened `MaxLayerSearchDepthCm` (default `25 cm` with normal-alignment guard) reporting `Min / P50 / P90 / P95 / Max` clearances, `HoveringFloatingPixelCount`, `WorstFloatingWorldLocation`, magenta hover highlights on diagnostic strips, plus modular skin seam step/crack checks.
4. **Contour, True 3D Mirrored-Surface Symmetry & Face ROI Matcap (`ADO_ContourSymmetry`)**
   - `RunContourAndSymmetryDataOptics`: Anatomical cross-section peaks (shoulder, bust, waist, hip, neck), 2D bilateral depth/normal symmetry, **true 3D mirrored-surface symmetry** (`Surface3DMirrorAsymmetryRmsMm`, `Surface3DMirrorAsymmetryP95Mm`, `Face3DMirrorAsymmetryP95Mm`), **Face Laplacian surface lumpiness** (`FaceLaplacianRoughnessP90Mm`), and tight **512 px Face ROI Glossy Matcap Strip** (`Front`, `3/4 Left`, `3/4 Right`, `Profile`).
5. **Groom / HairStrands Optics (`ADO_Groom`, `ADO_WITH_GROOM`)**
   - `InspectGroomDataOptics`: Differential hair visibility pass + `FHairStrandsDeformedResource` VRAM strand readback + exploded segment & headgear poke-through checks.
6. **Destructible / GeometryCollection Optics (`ADO_Destructible`, `ADO_WITH_GEOMETRY_COLLECTION`)**
   - `InspectDestructibleDataOptics`: Engine-native intact RootProxy pinhole & proxy-to-collection depth pop audit + internal fracture-face fallback material check.
7. **Full-Detail Showcase Capture (`ADO_RhiGuards`)**
   - `CaptureFullDetailShowcaseScreenshot`: Synchronous PSO guard + measured Virtual Texture Laplacian sharpness convergence gate.

---

## Standalone UE 5.9 Build & Test

**Windows (Win64 — D3D12 / NullRHI):**

```powershell
& "C:\Program Files\Epic Games\UE_5.9\Engine\Build\BatchFiles\RunUAT.bat" BuildPlugin `
    -Plugin="$PWD\AgentDataOptics.uplugin" `
    -Package="$PWD\Saved\StagedPlugin" `
    -TargetPlatforms=Win64 -Rocket
```

**macOS (Apple Silicon / Universal — Metal / NullRHI):**

```bash
"/Users/Shared/Epic Games/UE_5.9/Engine/Build/BatchFiles/RunUAT.sh" BuildPlugin \
    -Plugin="$PWD/AgentDataOptics.uplugin" \
    -Package="$PWD/Saved/StagedPlugin" \
    -TargetPlatforms=Mac -Rocket
```

Run the built-in UE Automation Test suite (`AgentDataOptics.*`) inside any UE 5.9 host project that enables `AgentDataOptics`:

```powershell
& "C:\Program Files\Epic Games\UE_5.9\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" `
    "Path\To\YourProject.uproject" `
    -ExecCmds="Automation RunTests AgentDataOptics;Quit" `
    -NullRHI -Unattended -NoSplash -NoSound -Log
```

---

## Vendoring into a Host Plugin (Zero External Dependencies)

```bash
python tools/vendor_ado.py \
    --dest "path/to/MyPlugin/Source/MyPluginEditor/Private/ThirdParty/AgentDataOptics" \
    --namespace MyPluginADO \
    --slices core,multicomp,garment,contour,groom,destructible
```

Verify zero drift in CI:

```bash
python tools/vendor_ado.py \
    --dest "path/to/MyPlugin/Source/MyPluginEditor/Private/ThirdParty/AgentDataOptics" \
    --namespace MyPluginADO \
    --slices core,multicomp,garment,contour,groom,destructible \
    --check
```

## License

MIT License — Copyright Solarian Industries LLC.
