# ARM Accuracy Super Resolution GLES source audit

Audit date: 2026-12-16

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

- Confirm with the project owner whether the official Arm Unreal ASR algorithm (which uses FFXM FSR2 pass sources) is acceptable despite the project's earlier exclusion of FSR2, or whether a genuinely separate Arm ASR implementation is intended.
- If the Unreal ASR lineage is accepted, port from the official Arm repository with exact source attribution and license notices. Build an ES 3.20 translation path from the HLSL/FFXM pass sources, preserving all quality permutations, formats, temporal inputs, and pass dependencies. Do not port the unrelated FSR2 submodule and call it ASR.
- If that lineage is not accepted, do not enable this backend. Identify the intended standalone Arm ASR SDK/source before writing shader code.
- Keep the runtime capability gate closed until all required shaders compile and link on GLES 3.2, pass an off-screen correctness test, and are verified on the target Adreno 610 device.

## Status

**Not implemented / not enabled.** This audit prevents the current FSR2-based scaffold from being misrepresented as a working ARM ASR GLES port.
