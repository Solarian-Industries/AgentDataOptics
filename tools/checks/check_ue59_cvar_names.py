#!/usr/bin/env python3
"""Fail when C++ code references an unverified or non-existent UE 5.9 CVar string.

UE 5.9 IConsoleManager::FindConsoleVariable() silently returns nullptr for typos or
non-existent CVars (e.g., r.ParallelMeshDrawCommands), turning safety/PSO guards into
silent no-ops. Every CVar referenced under Source/ must exist in VERIFIED_UE59_CVARS
with its defining UE 5.9 Engine source file recorded.

Locally (when UE 5.9 Engine source is installed), run with:
  python tools/checks/check_ue59_cvar_names.py --ue-engine-dir "C:/Program Files/Epic Games/UE_5.9/Engine"
to directly verify every catalog entry is registered in UE 5.9 Engine source on disk.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

SOURCE_SUFFIXES = {".h", ".hpp", ".inl", ".cpp"}

_STR_ARG = r'(?:TEXT\s*\(\s*"([^"]+)"\s*\)|L"([^"]+)")'
CVAR_CALL_RE = re.compile(
    r"(?:"
    r"\b(?:FindConsoleVariable|FindConsoleObject|FindTConsoleVariableData\w+|"
    r"GetCVar\w*|GetConsoleVariable(?:Int|Float|Bool)Value|"
    r"Override(?:Int|Float|Bool|String)\w*)"
    r"|"
    r"\b(?:TGuardConsoleVariable|FScopedCVar)\s*<[^>]+>\s+\w+"
    r")"
    r"\s*\(\s*" + _STR_ARG
)

# Maps every UE 5.9 CVar referenced in Source/ to its UE 5.9 Engine defining file.
VERIFIED_UE59_CVARS: dict[str, str] = {
    "fx.Niagara.Batcher.TickFlush.MaxQueuedFrames": "Plugins/FX/Niagara/Source/Niagara/Private/NiagaraGpuComputeDispatch.cpp",
    "fx.Niagara.Batcher.TickFlush.Mode": "Plugins/FX/Niagara/Source/Niagara/Private/NiagaraGpuComputeDispatch.cpp",
    "fx.Niagara.ForceWaitForCompilationOnActivate": "Plugins/FX/Niagara/Source/Niagara/Private/NiagaraComponent.cpp",
    "fx.NiagaraStateless.ComputeManager.CPUThreshold": "Plugins/FX/Niagara/Source/Niagara/Private/Stateless/NiagaraStatelessComputeManager.cpp",
    "p.Chaos.GC.UseCustomRenderer": "Source/Runtime/Experimental/GeometryCollectionEngine/Private/GeometryCollection/GeometryCollectionComponent.cpp",
    "p.ChaosCloth.UseTimeStepSmoothing": "Plugins/ChaosCloth/Source/ChaosCloth/Private/ChaosCloth/ChaosClothingSimulation.cpp",
    "p.ClothPhysics": "Source/Runtime/Engine/Private/SkeletalMeshComponentPhysics.cpp",
    "p.ClothPhysics.WaitForParallelClothTask": "Source/Runtime/Engine/Private/SkeletalMeshComponentPhysics.cpp",
    "r.AOQuality": "Source/Runtime/Renderer/Private/DistanceFieldAmbientOcclusion.cpp",
    "r.AOUseHistory": "Source/Runtime/Renderer/Private/DistanceFieldLightingPost.cpp",
    "r.AllowOcclusionQueries": "Source/Runtime/Renderer/Private/SceneVisibility.cpp",
    "r.AllowStaticLighting": "Source/Runtime/Core/Private/HAL/ConsoleManager.cpp",
    "r.AsyncPipelineCompile": "Source/Runtime/RHI/Private/PipelineStateCache.cpp",
    "r.DefaultFeature.AutoExposure": "Source/Runtime/Engine/Private/SceneView.cpp",
    "r.DefaultFeature.AutoExposure.ExtendDefaultLuminanceRange": "Source/Runtime/Engine/Private/SceneView.cpp",
    "r.DefaultFeature.AutoExposure.Method": "Source/Runtime/Engine/Private/SceneView.cpp",
    "r.DefaultFeature.LocalExposure.HighlightContrastScale": "Source/Runtime/Engine/Private/SceneView.cpp",
    "r.DefaultFeature.LocalExposure.ShadowContrastScale": "Source/Runtime/Engine/Private/SceneView.cpp",
    "r.DistanceFieldAO": "Source/Runtime/Renderer/Private/DistanceFieldAmbientOcclusion.cpp",
    "r.DynamicGlobalIlluminationMethod": "Source/Runtime/Renderer/Private/IndirectLightRendering.cpp",
    "r.DynamicRes.OperationMode": "Source/Runtime/Engine/Private/UnrealEngine.cpp",
    "r.EyeAdaptation.PreExposureOverride": "Source/Runtime/Renderer/Private/PostProcess/PostProcessEyeAdaptation.cpp",
    "r.ForwardShading": "Source/Runtime/RenderCore/Private/RenderUtils.cpp",
    "r.GenerateMeshDistanceFields": "Source/Runtime/Engine/Private/DistanceFieldAtlas.cpp",
    "r.GeometryCollection.Nanite": "Source/Runtime/Experimental/GeometryCollectionEngine/Private/GeometryCollection/GeometryCollectionComponent.cpp",
    "r.HZBOcclusion": "Source/Runtime/Renderer/Private/SceneVisibility.cpp",
    "r.HairStrands.AutoLOD.Bias": "Plugins/Runtime/HairStrands/Source/HairStrandsCore/Private/GroomManager.cpp",
    "r.HairStrands.SwapType": "Plugins/Runtime/HairStrands/Source/HairStrandsCore/Private/GroomManager.cpp",
    "r.HairStrands.WriteGBufferData": "Source/Runtime/Renderer/Private/HairStrands/HairStrandsComposition.cpp",
    "r.LocalExposure": "Source/Runtime/Core/Private/HAL/ConsoleManager.cpp",
    "r.Lumen.DiffuseIndirect.Allow": "Source/Runtime/Renderer/Private/Lumen/LumenDiffuseIndirect.cpp",
    "r.Lumen.HardwareRayTracing": "Source/Runtime/Renderer/Private/Lumen/LumenHardwareRayTracingCommon.cpp",
    "r.Lumen.HardwareRayTracing.HitLighting.Allowed": "Source/Runtime/Renderer/Private/Lumen/LumenHardwareRayTracingCommon.cpp",
    "r.Lumen.HardwareRayTracing.LightingMode": "Source/Runtime/Renderer/Private/Lumen/LumenHardwareRayTracingCommon.cpp",
    "r.Lumen.Reflections.Allow": "Source/Runtime/Renderer/Private/Lumen/LumenReflections.cpp",
    "r.Lumen.Reflections.HardwareRayTracing.HitLighting": "Source/Runtime/Renderer/Private/Lumen/LumenReflectionHardwareRayTracing.cpp",
    "r.Lumen.Reflections.HardwareRayTracing.Translucent.MaxRefractionBounces": "Source/Runtime/Renderer/Private/Lumen/LumenReflectionTracing.cpp",
    "r.Lumen.Reflections.HardwareRayTracing.Translucent.Refraction.EnableForProject": "Source/Runtime/RenderCore/Private/RenderUtils.cpp",
    "r.LumenScene.SurfaceCache.AllowCardSharing": "Source/Runtime/Renderer/Private/Lumen/LumenSceneRendering.cpp",
    "r.LumenScene.SurfaceCache.CullUndergroundTexels": "Source/Runtime/Renderer/Private/Lumen/LumenSurfaceCache.cpp",
    "r.LumenScene.SurfaceCache.DetectCardSharingCompatibility": "Source/Runtime/Renderer/Private/Lumen/LumenSceneRendering.cpp",
    "r.MegaLights.Allowed": "Source/Runtime/Renderer/Private/MegaLights/MegaLights.cpp",
    "r.MegaLights.DefaultShadowMethod": "Source/Runtime/Renderer/Private/MegaLights/MegaLights.cpp",
    "r.MegaLights.EnableForProject": "Source/Runtime/Renderer/Private/MegaLights/MegaLights.cpp",
    "r.MegaLights.HardwareRayTracing": "Source/Runtime/Renderer/Private/MegaLights/MegaLightsRayTracing.cpp",
    "r.MegaLights.Supported": "Source/Runtime/Renderer/Private/MegaLights/MegaLights.cpp",
    "r.MeshDrawCommands.AllowOnDemandShaderCreation": "Source/Runtime/Renderer/Private/MeshDrawCommands.cpp",
    "r.MeshDrawCommands.ParallelPassSetup": "Source/Runtime/Renderer/Private/MeshDrawCommands.cpp",
    "r.Nanite": "Source/Runtime/Engine/Private/StaticMeshSceneProxy.cpp",
    "r.Nanite.AllowSkinnedMeshes": "Source/Runtime/Engine/Private/Rendering/NaniteResources.cpp",
    "r.Nanite.AllowTranslucency": "Source/Runtime/Engine/Private/Rendering/NaniteResources.cpp",
    "r.Nanite.ProjectEnabled": "Source/Runtime/RenderCore/Private/RenderUtils.cpp",
    "r.PSOPrecaching": "Source/Runtime/RHI/Private/PipelineStateCache.cpp",
    "r.ProfileGPU.ShowUI": "Source/Runtime/RHI/Private/GPUProfiler.cpp",
    "r.RDG.ParallelExecute": "Source/Runtime/RenderCore/Private/RenderGraphPrivate.cpp",
    "r.RayTracing": "Source/Runtime/Renderer/Private/DeferredShadingRenderer.cpp",
    "r.RayTracing.Enable": "Source/Runtime/Engine/Private/Rendering/RayTracingGeometryManager.cpp",
    "r.RayTracing.Geometry.Landscape.VertexMask": "Source/Runtime/Landscape/Private/LandscapeRender.cpp",
    "r.RayTracing.NonBlockingPipelineCreation": "Source/Runtime/Renderer/Private/RayTracing/RayTracingMaterialHitShaders.cpp",
    "r.RayTracing.Shadows": "Source/Runtime/Renderer/Private/LightRendering.cpp",
    "r.RayTracing.Shadows.AvoidSelfIntersectionTraceDistance": "Source/Runtime/Renderer/Private/RayTracing/RayTracingShadows.cpp",
    "r.RayTracing.Shadows.Lights.Point": "Source/Runtime/Renderer/Private/LightRendering.cpp",
    "r.RayTracing.Shadows.Lights.Rect": "Source/Runtime/Renderer/Private/LightRendering.cpp",
    "r.RayTracing.Shadows.Lights.Spot": "Source/Runtime/Renderer/Private/LightRendering.cpp",
    "r.RayTracing.Shadows.Supported": "Source/Runtime/Renderer/Private/LightRendering.cpp",
    "r.ReflectionMethod": "Source/Runtime/Renderer/Private/IndirectLightRendering.cpp",
    "r.SceneCapture.DepthPrepassOptimization": "Source/Runtime/Renderer/Private/SceneRendering.cpp",
    "r.ScreenPercentage": "Source/Runtime/Engine/Private/LegacyScreenPercentageDriver.cpp",
    "r.ScreenPercentage.Default": "Source/Runtime/Engine/Private/LegacyScreenPercentageDriver.cpp",
    "r.Shadow.Virtual.Cache": "Source/Runtime/Renderer/Private/VirtualShadowMaps/VirtualShadowMapCacheManager.cpp",
    "r.Shadow.Virtual.DistantLightMode": "Source/Runtime/Renderer/Private/Shadows/ShadowSceneRenderer.cpp",
    "r.Shadow.Virtual.Enable": "Source/Runtime/Renderer/Private/VirtualShadowMaps/VirtualShadowMapArray.cpp",
    "r.Shadow.Virtual.MarkPixelPagesMipModeLocal": "Source/Runtime/Renderer/Private/VirtualShadowMaps/VirtualShadowMapArray.cpp",
    "r.Shadow.Virtual.MaxDistantUpdatePerFrame": "Source/Runtime/Renderer/Private/Shadows/ShadowSceneRenderer.cpp",
    "r.Shadow.Virtual.NonNanite.IncludeInCoarsePages": "Source/Runtime/Renderer/Private/VirtualShadowMaps/VirtualShadowMapArray.cpp",
    "r.Shadow.Virtual.ProjectEnabled": "Source/Runtime/RenderCore/Private/RenderUtils.cpp",
    "r.SkeletalMeshForceLOD": "Source/Runtime/Engine/Private/Components/SkinnedMeshComponent.cpp",
    "r.SkinCache.Mode": "Source/Runtime/Engine/Private/GPUSkinCache.cpp",
    "r.SkinnedMesh.RenderNanite": "Source/Runtime/Engine/Private/Components/SkinnedMeshComponent.cpp",
    "r.Streaming.FullyLoadUsedTextures": "Source/Runtime/Engine/Private/Streaming/TextureStreamingHelpers.cpp",
    "r.Streaming.PoolSize": "Source/Runtime/Engine/Private/Streaming/TextureStreamingHelpers.cpp",
    "r.VSync": "Source/Runtime/Core/Private/HAL/ConsoleManager.cpp",
    "r.VSyncEditor": "Source/Runtime/Core/Private/HAL/ConsoleManager.cpp",
    "r.VT.AsyncPageRequestTask": "Source/Runtime/Renderer/Private/VT/VirtualTextureSystem.cpp",
    "r.vt.FeedbackLatency": "Source/Runtime/Renderer/Private/VT/VirtualTextureFeedback.cpp",
    "sg.AntiAliasingQuality": "Source/Runtime/Engine/Private/Scalability.cpp",
    "sg.EffectsQuality": "Source/Runtime/Engine/Private/Scalability.cpp",
    "sg.GlobalIlluminationQuality": "Source/Runtime/Engine/Private/Scalability.cpp",
    "sg.PostProcessQuality": "Source/Runtime/Engine/Private/Scalability.cpp",
    "sg.ReflectionQuality": "Source/Runtime/Engine/Private/Scalability.cpp",
    "sg.ShadingQuality": "Source/Runtime/Engine/Private/Scalability.cpp",
    "sg.ShadowQuality": "Source/Runtime/Engine/Private/Scalability.cpp",
    "sg.TextureQuality": "Source/Runtime/Engine/Private/Scalability.cpp",
    "sg.ViewDistanceQuality": "Source/Runtime/Engine/Private/Scalability.cpp",
    "t.MaxFPS": "Source/Runtime/Engine/Private/UnrealEngine.cpp",
    "vr.InstancedStereo": "Source/Runtime/Renderer/Private/SceneRendering.cpp",
}


def _match_raw_string(text: str, i: int) -> int:
    if i > 0 and (text[i - 1].isalnum() or text[i - 1] == "_"):
        return -1
    if text.startswith('R"', i):
        r_pos = i
    elif text.startswith(('LR"', 'uR"', 'UR"'), i):
        r_pos = i + 1
    elif text.startswith('u8R"', i):
        r_pos = i + 2
    else:
        return -1
    open_paren = text.find("(", r_pos + 2)
    if open_paren == -1:
        return -1
    delim = text[r_pos + 2 : open_paren]
    if len(delim) > 16 or any(c.isspace() or c in ("\\", "(", ")") for c in delim):
        return -1
    closing = ")" + delim + '"'
    end = text.find(closing, open_paren + 1)
    return len(text) if end == -1 else end + len(closing)


def _is_digit_separator(text: str, i: int) -> bool:
    if i <= 0 or i + 1 >= len(text) or text[i] != "'":
        return False
    if not (text[i - 1].isalnum() and text[i + 1].isalnum()):
        return False
    j = i - 1
    while j > 0 and (text[j - 1].isalnum() or text[j - 1] in ("_", "'", ".")):
        j -= 1
    return text[j].isdigit() or (text[j] == "." and j + 1 < len(text) and text[j + 1].isdigit())


def strip_comments_preserve_strings(text: str) -> str:
    """Strip C/C++ comments and raw-string bodies while preserving normal strings and line numbers."""
    out: list[str] = []
    i = 0
    n = len(text)
    while i < n:
        ch = text[i]
        if ch in ("R", "L", "u", "U"):
            raw_end = _match_raw_string(text, i)
            if raw_end != -1:
                out.append('""' + ("\n" * text[i:raw_end].count("\n")))
                i = raw_end
                continue
        if ch == "'" and _is_digit_separator(text, i):
            out.append(ch)
            i += 1
            continue
        if ch in ('"', "'"):
            quote = ch
            out.append(ch)
            i += 1
            while i < n:
                c = text[i]
                out.append(c)
                if c == "\\" and i + 1 < n:
                    out.append(text[i + 1])
                    i += 2
                    continue
                i += 1
                if c == quote:
                    break
            continue
        if text.startswith("//", i):
            while i < n:
                nl = text.find("\n", i)
                if nl == -1:
                    i = n
                    break
                # Continue across backslash line-splices (ignoring optional CR before LF).
                k = nl - 1
                if k >= i and text[k] == "\r":
                    k -= 1
                spliced = k >= i and text[k] == "\\"
                out.append("\n")
                i = nl + 1
                if not spliced:
                    break
            continue
        if text.startswith("/*", i):
            end = text.find("*/", i + 2)
            if end == -1:
                out.append("\n" * text[i:].count("\n"))
                break
            nl_count = text[i : end + 2].count("\n")
            out.append(" " if nl_count == 0 else ("\n" * nl_count))
            i = end + 2
            continue
        out.append(ch)
        i += 1
    return "".join(out)


def find_cvar_references_in_text(text: str) -> list[tuple[int, str]]:
    cleaned = strip_comments_preserve_strings(text)
    hits: list[tuple[int, str]] = []
    for m in CVAR_CALL_RE.finditer(cleaned):
        cvar = m.group(1) if m.group(1) is not None else m.group(2)
        line_no = cleaned.count("\n", 0, m.start()) + 1
        hits.append((line_no, cvar))
    return hits


def _is_cvar_registered_in_engine_source(cleaned_engine_text: str, cvar: str) -> bool:
    escaped = re.escape(cvar)
    reg_re = re.compile(
        r"(?:"
        r"\b(?:TAuto(?:Ranged)?ConsoleVariable|FAutoConsoleVariable(?:Ref)?|TAutoConsoleVariableBitRef)"
        r'[^;{}"]{0,240}?'
        r"|"
        r'\bRegisterConsoleVariable(?:Ref|BitRef|Delegate)?\s*\([^;{}"]{0,120}?'
        r"|"
        r"\bConsoleVariable\s*=\s*"
        r")"
        r'(?:TEXT\s*\(\s*)?"' + escaped + r'"'
    )
    return reg_re.search(cleaned_engine_text) is not None


def check_repo(repo_root: Path, ue_engine_dir: Path | None = None) -> tuple[list[str], int]:
    src_root = repo_root / "Source"
    if not src_root.is_dir():
        return [f"Source directory not found: {src_root}"], 0

    errors: list[str] = []
    seen_cvars: set[str] = set()
    scanned_files = 0

    for path in sorted(src_root.rglob("*")):
        if not path.is_file() or path.suffix.lower() not in SOURCE_SUFFIXES:
            continue
        scanned_files += 1
        rel = path.relative_to(repo_root).as_posix()
        text = path.read_text(encoding="utf-8", errors="replace")
        for line_no, cvar in find_cvar_references_in_text(text):
            seen_cvars.add(cvar)
            if cvar not in VERIFIED_UE59_CVARS:
                errors.append(
                    f"{rel}:{line_no}: unverified CVar '{cvar}' — verify it exists in UE 5.9 Engine source "
                    f"and add its defining UE 5.9 source path to VERIFIED_UE59_CVARS in tools/checks/check_ue59_cvar_names.py"
                )

    if scanned_files == 0:
        errors.append(f"No C++ source files found under {src_root}")

    if ue_engine_dir is not None:
        if not ue_engine_dir.is_dir():
            errors.append(f"--ue-engine-dir does not exist: {ue_engine_dir}")
        else:
            file_cache: dict[str, str] = {}
            for cvar, eng_rel in sorted(VERIFIED_UE59_CVARS.items()):
                full = ue_engine_dir / eng_rel
                if not full.is_file():
                    errors.append(
                        f"VERIFIED_UE59_CVARS['{cvar}'] points to missing UE 5.9 file: {eng_rel}"
                    )
                    continue
                if eng_rel not in file_cache:
                    raw_text = full.read_text(encoding="utf-8", errors="ignore")
                    file_cache[eng_rel] = strip_comments_preserve_strings(raw_text)
                if not _is_cvar_registered_in_engine_source(file_cache[eng_rel], cvar):
                    errors.append(
                        f"VERIFIED_UE59_CVARS['{cvar}'] is not registered as a CVar definition in {eng_rel}"
                    )

    return errors, len(seen_cvars)


def run_self_test() -> int:
    sample = r'''
    // FindConsoleVariable(TEXT("r.FakeCommentedCVar"))
    // spliced comment \
    FindConsoleVariable(TEXT("r.FakeSplicedComment"));
    /* OverrideInt(TEXT("r.FakeBlockCommentCVar"), 0); */
    constexpr int32 Big = 100'000;
    // FindConsoleVariable(TEXT("r.FakeAfterDigitSep"))
    const char* Raw1 = R"(hello " /* )";
    const char* Raw2 = R"(FindConsoleVariable(TEXT("r.FakeInRawString")))";
    auto* V1 = IConsoleManager::Get().FindConsoleVariable(TEXT("r.RayTracing"));
    return/*comment*/FindConsoleVariable(TEXT("r.ParallelMeshDrawCommands"));
    int32 X = GetCVarIntOrDefault(L"r.AllowStaticLighting", 1);
    TGuardConsoleVariable<int32> Guard(TEXT("r.Nanite"), 1);
    FScopedCVar<int32> Scoped(TEXT("r.HZBOcclusion"), 0);
    auto* Obj = IConsoleManager::Get().FindConsoleObject(TEXT("r.Lumen.HardwareRayTracing"));
    '''
    hits = find_cvar_references_in_text(sample)
    names = [name for _, name in hits]
    expected = [
        "r.RayTracing",
        "r.ParallelMeshDrawCommands",
        "r.AllowStaticLighting",
        "r.Nanite",
        "r.HZBOcclusion",
        "r.Lumen.HardwareRayTracing",
    ]
    assert names == expected, f"Unexpected self-test hits: {hits} (expected {expected})"
    assert "r.ParallelMeshDrawCommands" not in VERIFIED_UE59_CVARS
    missing_errs, _ = check_repo(Path("__nonexistent_repo_root_for_self_test__"))
    assert missing_errs, "Expected missing Source/ directory to report an error"
    print("OK: check_ue59_cvar_names self-test passed.")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repo-root", type=Path, default=Path(__file__).resolve().parents[2])
    parser.add_argument(
        "--ue-engine-dir",
        type=Path,
        default=None,
        help="Optional path to UE 5.9 Engine/ directory to directly verify every catalog entry is registered on disk.",
    )
    parser.add_argument("--self-test", action="store_true", help="Run built-in unit self-test and exit.")
    args = parser.parse_args()

    if args.self_test:
        return run_self_test()

    errors, count = check_repo(args.repo_root, ue_engine_dir=args.ue_engine_dir)
    if errors:
        for err in errors:
            print(f"FAIL: {err}", file=sys.stderr)
        return 1

    suffix = f" (and verified against CVar registrations in {args.ue_engine_dir})" if args.ue_engine_dir else ""
    print(f"OK: All {count} unique UE 5.9 CVar references in Source/ are verified{suffix}.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
