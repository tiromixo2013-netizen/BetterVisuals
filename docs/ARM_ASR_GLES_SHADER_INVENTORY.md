# Arm ASR GLES shader inventory

Reference upstream: `arm/accuracy-super-resolution-generic-library`
Pinned revision: `0501f490bd9946a2e1806b5363d7ab8a9a6a5e0a`

This is an inventory, not a claim that the shaders have been ported or compiled
for GLES. The upstream files are under
`src/backends/vk/shaders/fsr2/glsl/` and are Vulkan GLSL (not GLES GLSL ES).

## Runtime pipeline contract (verified in src/components/fsr2/ffxm_fsr2.cpp)

| Runtime pipeline | Type | Pass enum | Upstream shader source |
|---|---|---|---|
| FSR2-LUM_PYRAMID | Compute | `FFXM_FSR2_PASS_COMPUTE_LUMINANCE_PYRAMID` | `ffxm_fsr2_compute_luminance_pyramid_pass.glsl` |
| FSR2-RCAS | Graphics | `FFXM_FSR2_PASS_RCAS` | `ffxm_fsr2_vs.glsl` + `ffxm_fsr2_rcas_pass_fs.glsl` |
| FSR2-GEN_REACTIVE | Graphics | `FFXM_FSR2_PASS_GENERATE_REACTIVE` | `ffxm_fsr2_vs.glsl` + `ffxm_fsr2_autogen_reactive_pass_fs.glsl` |
| FSR2-DEPTH_CLIP | Graphics | `FFXM_FSR2_PASS_DEPTH_CLIP` | `ffxm_fsr2_vs.glsl` + `ffxm_fsr2_depth_clip_pass_fs.glsl` |
| FSR2-RECON_PREV_DEPTH | Graphics | `FFXM_FSR2_PASS_RECONSTRUCT_PREVIOUS_DEPTH` | `ffxm_fsr2_vs.glsl` + `ffxm_fsr2_reconstruct_previous_depth_pass_fs.glsl` |
| FSR2-LOCK | Compute | `FFXM_FSR2_PASS_LOCK` | `ffxm_fsr2_lock_pass.glsl` |
| FSR2-ACCUMULATE | Graphics | `FFXM_FSR2_PASS_ACCUMULATE` | `ffxm_fsr2_vs.glsl` + `ffxm_fsr2_accumulate_pass_fs.glsl` |
| FSR2-ACCUM_SHARP | Graphics | `FFXM_FSR2_PASS_ACCUMULATE_SHARPEN` | same accumulate fragment shader with sharpen permutation |

The common fullscreen vertex shader is shared by all six graphics pipelines.
There are two compute pipelines and six graphics pipelines.

## Verified GLES adaptation blockers

- All listed upstream shader files start with desktop `#version 450`; GLES
  requires an ES shader version such as `#version 320 es`.
- The shaders require `GL_GOOGLE_include_directive`; GLES runtime drivers do
  not provide this as a portable core feature. Includes must be expanded by an
  offline preprocessor/compiler step.
- The GLSL callback header contains Vulkan descriptor-set declarations
  (`layout(set=...)`) and separate texture/sampler objects. These need an
  explicit GLES binding model and combined sampler mapping.
- Compute shaders use Vulkan-style `gl_WorkGroupID`,
  `gl_LocalInvocationID`, and `gl_LocalInvocationIndex`, which are available
  in GLES 3.1+ compute, but their resource declarations and memory semantics
  still need a valid ES 3.20 translation.
- The fullscreen vertex shader uses `gl_VertexIndex`; GLES uses
  `gl_VertexID`. This is a concrete source-level port requirement.
- Extensions `GL_EXT_samplerless_texture_functions` and
  `GL_EXT_shader_image_load_formatted` are required by some fragment shaders.
  They cannot be assumed on Adreno 610; each use needs an ES-compatible
  replacement or a verified extension path.
- Runtime permutation flags are produced by
  `getPipelinePermutationFlags()`: HDR, low-resolution motion vectors,
  jittered motion vectors, inverted depth, sharpen, FP16, Balanced,
  Performance, Ultra Performance, and GLES 3.2. Force-wave64 is also a bit
  in the public enum but the FSR2 runtime currently sets it false.

## GLES-specific resource format workarounds already in upstream runtime

When `FFXM_FSR2_OPENGL_ES_3_2` is set, upstream selects:
- R8 workaround: `R32_FLOAT`
- R16F workaround: `R32_FLOAT`
- RG16F workaround: `R16G16B16A16_FLOAT`

These are part of the algorithm's GLES resource contract and must be preserved
when checking device format support and creating textures.

## Next implementation gate

1. Add a GLES ES 3.20 preprocessor/translation path for the shared callback
   interface and the eight shader source files above.
2. Produce reflection/binding metadata per pass and map all 58 FSR2 resource
   identifiers to the correct GL texture/image units.
3. Compile and link every required permutation on a GLES 3.2 context; do not
   infer success from desktop GLSL validation.
4. Implement separate compute and graphics pipeline creation, destruction,
   uniform/sampler/image binding, framebuffer routing, and barriers.
5. Keep the ASR entry point unavailable until every pipeline required by the
   selected quality mode compiles and passes a native-resolution test.

No shader has been ported, compiled, or run on the target phone as part of this
inventory update.


## First GLES-native source added

`src/render/shaders/arm_asr_gles/fullscreen.vert` is now added as the first
native ES 3.20 shader in the port. It replaces Vulkan GLSL's
`gl_VertexIndex` with GLES `gl_VertexID` and emits the same three-vertex
fullscreen triangle without a vertex buffer.

This is only the fullscreen vertex stage. It has not yet been compiled by an
Android GLES driver, and it does not make any FSR2 fragment/compute pipeline
available.
