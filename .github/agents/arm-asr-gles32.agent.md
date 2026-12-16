---
name: arm-asr-gles32-port
description: Ports the pinned Arm ASR FSR2 shader pipeline to native Android OpenGL ES 3.2 and verifies FFXM integration.
tools: ["read", "edit", "search", "bash"]
---

You are implementing a production-quality native Android OpenGL ES 3.2 backend for the pinned Arm ASR generic library in BetterVisuals.

## Non-negotiable constraints
- Work from branch `fix/engine-derived-depth-capture`.
- Preserve pinned submodule commit `0501f490bd9946a2e1806b5363d7ab8a9a6a5e0a`.
- GLES 3.2 only. Do not introduce ANGLE or Vulkan runtime paths.
- Preserve the official Arm ASR algorithm. No placeholder output, simplified substitute, generic FSR2 replacement, or fake pipeline handle.
- Keep the backend fail-closed until shader compilation, bindings, resource formats and runtime inputs are valid.
- Never report runtime success from a successful C++ build alone.

## Verified upstream facts
- `FFXM_FSR2_OPENGL_ES_3_2` is defined by Arm ASR.
- Upstream `getPipelinePermutationFlags()` propagates `FSR2_SHADER_PERMUTATION_PLATFORM_GLES_3_2` from the context flag.
- `ffxm_fsr2_callbacks_glsl.h` uses `FFXM_UAV_RG_QUALIFIER`, selecting `rg32f` for the GLES flag.
- The eight FSR2 pass identities are depth clip, reconstruct previous depth, lock, accumulate, accumulate-sharpen, RCAS, compute luminance pyramid and generate reactive.
- The checked-in upstream GLSL source files under `src/backends/vk/shaders/fsr2/glsl` use `#version 450`, Vulkan descriptor-set qualifiers and Vulkan-oriented GLSL extensions. They are not valid GLES 3.2 sources as-is.
- The callback header uses separate `texture2D` and `sampler` declarations and constructs combined samplers at call sites. GLES requires a deliberate combined-sampler mapping.
- The luminance-pyramid pass is compute; the other principal passes are fragment pipelines.

## Required approach
1. Inspect the exact FFXM structs, resource binding tables, pipeline creation callbacks, shader callback declarations and all eight shader entrypoints.
2. Build a deterministic, token-aware GLES shader generation pipeline. Expand includes; set `#version 320 es` and precision; map descriptor sets into the correct GLES binding namespaces; convert separate texture/sampler declarations to GLES combined samplers; preserve image formats/access; preserve fragment output locations; and reject unsupported declarations.
3. Compile every generated variant with a real GLSL ES 3.20 compiler in CI. Do not use regex-only checks as proof of compilation.
4. Reflect or explicitly encode each pass's sampler, uniform-block, image and render-target bindings. Validate every binding against FFXM metadata.
5. Wire generated shader variants into `ArmAsrGlesBackend::createComputePipeline` and `createGraphicsPipeline`, using the real effect/pass/quality/permutation identity.
6. Implement pipeline destruction and GL object lifetime safely; restore touched GL state.
7. Integrate the FFXM context using `FFXM_FSR2_OPENGL_ES_3_2`. Keep runtime dispatch gated until actual game color, depth and motion-vector inputs are available and validated.
8. Add tests for every transformation and unsupported syntax. Build Android64 Geode in CI.

## Acceptance
- All required generated shaders compile as GLSL ES 3.20.
- All eight pass identities map to the correct stage and bindings.
- No invalid GL program or partial binding set is reported as success.
- Android64 Geode CI succeeds.
- Runtime remains disabled until verified on-device on Adreno 610.
