# Agent Data Optics

**GPU render-data, VRAM buffer, and AOV metrology for AI coding & 3D agents** (Unreal Engine 5.9+ & 3D asset pipelines).

## Why Agent Data Optics?

AI agents working in 3D engines usually stop at one of two blind spots:
1. **CPU / log confirmation** (*"import succeeded, 0 errors"*) — completely blind to `WorldGridMaterial` fallbacks, frozen `GPUSkinCache` revisions, stripped morph normals, or broken Substrate pins.
2. **Eyeballing lit RGB screenshots with a VLM** — vision models struggle with sub-centimeter 3D metrology and suffer confirmation bias when defects hide in dark fabric, shadows, or grazing angles.

**Agent Data Optics** gives AI agents deterministic mathematical "eyes" by reading back actual GPU render data — post-compute VRAM vertex/tangent/strand buffers, float32 G-Buffers (`SceneDepth`, `WorldNormal`, `BaseColor`, `SceneColorHDR`), multi-component pixel-owner deep Z-stacks, and uncamouflaged 4-panel AOV/strain/excursion diagnostic strips.

## Planned Scope

- **Core UE 5.9+ Editor Plugin (`AgentDataOptics.uplugin`, 100% Native C++, zero `.uasset` dependencies):**
  - Persistent batched RHI readback session (`GPUSkinCache` VRAM, Niagara `UGroomComponent` strand buffers, float32 G-Buffers)
  - Multi-component pixel-owner deep Z-stack poke-through, coplanar Z-fighting (`<= 0.15 mm`), and modular seam metrology
  - Whole-silhouette cross-section contour & bilateral symmetry verification
  - Measured Virtual Texture (`_VT`) convergence & `WorldGridMaterial` / PBR albedo fallback detection
  - Pure-C++ 4-panel Data Optics Diagnostic Strip PNG generator
- **Cross-Engine & Game-Wide Lenses (Roadmap):**
  - Level / PCG prop grounding & modular seam light-leak optics
  - Locomotion foot-sliding & `AnimToTexture` (VAT) crowd GPU verification
  - Lumen GI, VSM, & HDR exposure lookdev optics
  - UMG / Slate HUD ultrawide safe-zone & legibility optics
  - Niagara VFX visibility & overdraw optics
  - Deterministic Python / MCP tool surface & Agent Skills

## License

MIT License — see [LICENSE](LICENSE).
