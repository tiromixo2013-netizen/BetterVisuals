# ARM Accuracy Super Resolution GLES source audit

Audit date: 2026-12-16

## Project decision

The project owner has explicitly approved implementing the official Arm ASR integration even though its generic-library runtime and shader passes are FFXM/FSR2-derived. This approval is for a faithful functional port of the complete algorithm and its pass graph to OpenGL ES 3.2; it is not approval to copy Unreal Engine wrappers verbatim, relabel a generic FSR2 demo as ASR, or ship an incomplete shader subset. The implementation must preserve the official Arm integration's algorithmic behavior, temporal inputs, quality permutations, resource formats, and pass dependencies while adapting the engine/API boundary to Geode and GLES.


## Source identity

The current `third_party/ArmASR` git submodule is **not** the Unreal Engine Arm ASR plugin repository. It points to:

- Repository: `arm/accuracy-super-resolution-generic-library`
- Pinned commit: `0501f490bd9946a2e1806b5363d7ab8a9a6a5e0a`

The pinned repository tree exposes the FFXM FSR2 runtime and Vulkan GLSL shader sources under `src/backends/vk/shaders/fsr2/glsl/`. It does not contain an ASR-specific shader directory or an independent GLES shader set. The current GLES pipeline inventory therefore describes FSR2/FFXM passes, not a verified standalone ASR shader implementation.

The separate official Unreal plugin repository is `arm/accuracy-super-resolution-for-unreal`. Its shader entry files (for example `Shaders/Private/AccumulatePass.usf`) include the shared FFXM FSR2 HLSL pass sources (for example `ffxm_fsr2_accumulate_pass_fs.hlsl`). The plugin wrappers and Unreal render-graph integration are not directly reusable in a Geode/OpenGL ES mod.

## Consequence for this project

Do not label the existing FFXM FSR2 GLES pipeline as a completed ARM ASR implementation. Do not silently enable it under an ARM ASR setting. This would also violate the project's constraint against substituting an FSR2 implementation for the requested lightweight GLES path.

The existing `ArmAsrGlesBackend` resource/job bridge remains experimental scaffolding. Its compute and graphics pipeline callbacks intentionally return `FFXM_ERROR_BACKEND_API_ERROR`; this fail-closed behavior must remain until the exact approved ARM ASR source, licensing/provenance, shader translation, resource formats, and runtime integration are verified.

## Verified findings

1. The pinned generic-library submodule is the FFXM FSR2 codebase, not a separate ASR GLES implementation.
2. The official Unreal plugin's top-level shader wrappers include FFXM FSR2 HLSL pass headers.
3. The Unreal plugin also depends on Unreal shader parameter declarations, render graph resources, samplers, and engine shader compilation. Those wrappers cannot be copied directly into GLES.
4. The current project has no complete ARM ASR GLES shader catalog, no generated per-permutation reflection metadata, and no demonstrated GLES pipeline compile/link or device execution.
5. A successful build of the existing Geode mod would not prove ARM ASR works; the ASR backend remains unavailable until the above conditions are met.

## Safe next implementation gate

- Port the approved official Arm ASR integration and its FFXM pass implementation with exact source attribution and license notices. Do not copy Unreal render-graph wrappers verbatim; recreate their resource lifetime, scheduling, constants, and pipeline setup in the existing Geode/GLES bridge.
- Implement a real source-to-GLES adaptation pipeline. It must preserve all quality permutations, temporal inputs, resource formats, sampler states, MRT layouts, and pass dependencies. Unsupported constructs must fail the port step with a diagnostic rather than be rewritten approximately.
- Complete and validate all eight runtime pass families before exposing the feature as available. Do not ship an incomplete subset as the full technique.
- Keep the runtime capability gate closed until all required shaders compile and link on GLES 3.2, pass an off-screen correctness test, and are verified on the target Adreno 610 device.

## Status

**Approved for faithful GLES implementation; not yet implemented or enabled.** The existing bridge remains scaffolding. The next engineering work is the actual shader/resource/pipeline port, followed by host compilation tests and Adreno 610 runtime validation.
