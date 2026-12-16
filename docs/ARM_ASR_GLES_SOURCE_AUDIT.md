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


## Unreal Engine GLES adaptation findings (2026-12-16)

The official Arm Unreal plugin confirms that Arm ASR has a real GLES 3.2 integration path, although Arm describes GLES support as limited and keeps Vulkan as its main focus.

Evidence inspected in the official `arm/accuracy-super-resolution-for-unreal` repository:

- `README.md`: lists Mobile Renderer GLES 3.2 and Vulkan; explicitly warns GLES support is limited. It requires the OpenGL deferred-shading renderer path and notes that Unreal's OpenGL mobile preview omits reactive-mask generation, while the actual Android device path uses it.
- `Source/ArmASR/Private/ArmASR.cpp`: registers the actual ASR workload families (accumulate, luminance pyramid, velocity conversion, exposure copy, reactive mask, depth clip, lock, RCAS, previous-depth reconstruction). It selects `PF_R32_FLOAT` for the mask format on OpenGL rather than Vulkan's `PF_R8`. It retains temporal history resources between frames, including upscaled color, internal reactive, luma history, dilated motion vectors, lock status, and pre-exposure.
- `Shaders/Private/fsr2/ffxm_fsr2_callbacks_hlsl.h`: has an explicit `FFXM_SHADER_PLATFORM_GLES_3_2` branch, including a GLES-compatible UAV RG qualifier and GLES-specific auto-exposure output handling.
- Unreal shader wrappers such as `Shaders/Private/AccumulatePass.usf` and `ComputeLuminancePyramidPass.usf` are thin wrappers around the Arm/FFXM algorithm shader headers; Unreal-specific parameter structs and RDG scheduling are in C++.

The official Generic Library GLES instructions are the direct implementation contract for a custom engine: use Tight Integration, set `FFXM_FSR2_OPENGL_ES_3_2` in the context initialization flags, and include `FSR2_SHADER_PERMUTATION_PLATFORM_GLES_3_2` in pipeline permutation options, compiling the shader variant with `FFXM_SHADER_PLATFORM_GLES_3_2=1`. The project must implement the `FfxmInterface` callbacks and pipeline creation in its own renderer. This is preferable to writing a generic Vulkan-to-GLES text translator.

### Revised implementation plan

1. Audit the pinned Generic Library revision for the exact GLES flag, permutation enum, conditional shader branches, and GLES resource/format restrictions. Confirm the checked-out submodule revision actually contains these paths before changing integration code.
2. Replace the current approximate GLES capability gate with requirements derived from the official GLES variant and actual device extensions/formats. Do not require Vulkan-style image load/store or compute support if the official GLES path routes those workloads through fragment passes; verify each workload individually.
3. Set the official GLES context flag and pipeline permutation in the FFXM context/pipeline creation path.
4. Adapt Unreal's useful engine-independent behavior: resource format choices, history lifetime/invalidation, pass ordering, jitter/motion-vector conventions, quality presets, reactive-mask inputs. Do not import Unreal RDG types or assume its GBuffer/reflection sources exist in Geometry Dash.
5. Keep any Unreal-only reactive-mask contribution (GBuffer roughness/reflections/translucency) optional; for Geometry Dash derive a compatible reactive mask from available color/depth/velocity inputs or explicitly disable only the unavailable contribution, documenting its quality impact.
6. Compile every selected shader permutation and validate render-target layouts, sampling, temporal history, and output on Adreno 610 before enabling the feature.

Important distinction: the official plugin's GLES support proves a feasible route, but it does not prove this repository's custom backend works yet. The current branch's existing capability probe and executor still need to be reconciled with the official GLES variant; no device validation or working .geode artifact is claimed.


## Pinned-revision verification against the Generic Library (2026-12-16)

The current BetterVisuals submodule gitlink `0501f490bd9946a2e1806b5363d7ab8a9a6a5e0a` was queried directly. This exact pinned revision already contains the official GLES 3.2 implementation switches; this is not merely a feature described by the latest README.

Verified in that exact revision:

- `include/host/ffxm_fsr2.h`: `FFXM_FSR2_OPENGL_ES_3_2 = (1 << 9)`.
- `src/components/fsr2/ffxm_fsr2_private.h`: `FSR2_SHADER_PERMUTATION_PLATFORM_GLES_3_2 = (1 << 11)`.
- `src/components/fsr2/ffxm_fsr2.cpp`: `getPipelinePermutationFlags` propagates the context flag into the GLES permutation for each pass; pipeline creation includes compute pipelines for luminance-pyramid and lock, plus graphics pipelines for RCAS, reactive generation, depth clip, previous-depth reconstruction, accumulation, and accumulate+sharpen.
- `include/gpu/fsr2/ffxm_fsr2_callbacks_glsl.h`: the GLES branch changes the exposure UAV qualifier to `rg32f`; the non-GLES branch uses `rgba32f`. The shader interface uses explicit descriptor-set/binding declarations and separate sampler objects.
- `include/gpu/fsr2/ffxm_fsr2_callbacks_hlsl.h`: the GLES branch changes the RG UAV qualifier to a four-component type and changes auto-exposure output handling.
- `include/gpu/fsr2/ffxm_fsr2_compute_luminance_pyramid.h`: disables the smooth exposure transition path under GLES 3.2.

This changes the immediate implementation strategy: do **not** build a broad source-to-source Vulkan GLSL translator as the first step. First wire the exact official context flag and permutation into the existing FFXM pipeline creation path, then implement the GLES shader variant's binding and resource-format contract. The existing shader files are still not automatically GLES-ready merely because the permutation exists: the custom pipeline compiler must compile the correct GLES variant and bind its descriptor-set/sampler/constant-buffer semantics correctly.

The compute passes are not absent: the official runtime explicitly requests compute pipelines for luminance pyramid and lock. Therefore the GLES backend must support both compute and graphics jobs. The current fragment executor alone cannot complete the port. Verify ES 3.1/3.2 compute/image load-store requirements, per-format image support, workgroup limits, and barriers against the target device before choosing a capability gate. In particular, the existing blanket four-image-unit/four-MRT requirement should be checked against each actual pass rather than assumed to be universally necessary.

Unreal-specific adaptation lessons confirmed from source:

- OpenGL/GLES selects `PF_R32_FLOAT` for the reactive/lock mask storage format, while the Vulkan path uses `PF_R8`.
- The Unreal plugin keeps temporal history textures alive across frames and validates them by quality preset; camera cuts invalidate history.
- The Unreal renderer supplies scene velocity, depth, color, view/jitter data, and engine-generated reactive-mask contributions. Geometry Dash does not have Unreal's GBuffer/reflection pipeline, so only the algorithm's generic inputs can be reused directly. Any missing reflection/translucency-derived mask contribution must be replaced with a game-appropriate mask or disabled explicitly, never silently fabricated.

Source evidence:
- Generic Library pinned revision: `https://github.com/arm/accuracy-super-resolution-generic-library/tree/0501f490bd9946a2e1806b5363d7ab8a9a6a5e0a`
- Unreal plugin: `https://github.com/arm/accuracy-super-resolution-for-unreal`
