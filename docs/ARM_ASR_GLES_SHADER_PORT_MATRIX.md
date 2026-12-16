# Arm ASR GLES 3.2 Shader Port Matrix

Pinned upstream: `arm/accuracy-super-resolution-generic-library`
Commit: `0501f490bd9946a2e1806b5363d7ab8a9a6a5e0a`

This matrix is based on the actual pinned upstream GLSL sources and callback
header. It is an implementation contract, not a claim that the shaders have
been translated, compiled, or run on an Android driver.

## Pipeline source inventory

| Runtime pass | Stage | Upstream source | GLES 3.2 treatment |
|---|---|---|---|
| COMPUTE_LUMINANCE_PYRAMID | Compute | `ffxm_fsr2_compute_luminance_pyramid_pass.glsl` | ES 3.1 compute; preserve 256x1x1 local size and SPD mip/image semantics |
| RCAS | Graphics | `ffxm_fsr2_rcas_pass_fs.glsl` + shared `ffxm_fsr2_vs.glsl` | Fragment output location 0; rewrite image output to FBO color output |
| GENERATE_REACTIVE | Graphics | `ffxm_fsr2_autogen_reactive_pass_fs.glsl` + shared VS | Fragment output location 0 |
| DEPTH_CLIP | Graphics | `ffxm_fsr2_depth_clip_pass_fs.glsl` + shared VS | Two color outputs, locations 0 and 1 |
| RECONSTRUCT_PREVIOUS_DEPTH | Graphics | `ffxm_fsr2_reconstruct_previous_depth_pass_fs.glsl` + shared VS | Three color outputs, locations 0..2; preserve integer/float output formats |
| ACCUMULATE | Graphics | `ffxm_fsr2_accumulate_pass_fs.glsl` + shared VS | Quality/permutation-dependent MRT outputs; 3 or 4 outputs |
| ACCUMULATE_SHARPEN | Graphics | same accumulate source | Same shader family with sharpening permutation; output topology differs |
| LOCK | Compute | `ffxm_fsr2_lock_pass.glsl` | ES 3.1 compute; preserve 8x8x1 workgroup |

The shared fullscreen vertex source is already present at
`src/render/shaders/arm_asr_gles/fullscreen.vert`. The upstream source uses
`gl_VertexIndex`; the GLES file uses `gl_VertexID`.

## Required source transformations

1. Replace `#version 450` with `#version 320 es` and emit ES precision
   declarations. Do not blindly copy Vulkan extension directives.
2. Resolve all quoted includes offline in deterministic order. The
   `GL_GOOGLE_include_directive` extension is not part of GLES 3.2.
3. Replace `gl_VertexIndex` with `gl_VertexID` in the shared vertex stage.
4. Translate Vulkan descriptor declarations from `layout(set,binding)` to
   explicit GLES resource declarations and generated binding metadata.
5. Convert separate texture + sampler objects into combined sampler uniforms.
   This must preserve both `s_PointClamp` and `s_LinearClamp`. A texture
   sampled with both states needs two combined sampler uniforms/texture-unit
   bindings; one texture-unit mapping per source texture is insufficient.
6. Convert storage-image writes used by fragment passes into color outputs
   only where the upstream pass already declares an FBO render target. Compute
   storage images remain image load/store operations.
7. Preserve integer sampler/image types, image access qualifiers, output
   locations, mip selection, and all shader-quality/permutation defines.
8. Generate reflection metadata from the translated source/program link:
   sampler uniform name + texture unit, image unit + format + access, UBO
   binding + byte size, and fragment output location + format. No guessed
   resource names or slot arithmetic.

## Format fallback coupling

The GLES resource bridge applies these fallbacks only to backend-owned
textures:

| Upstream storage format | GLES allocation format | Shader image qualifier that must be translated |
|---|---|---|
| `r8` | `R32F` | `r32f` |
| `r16f` | `R32F` | `r32f` |
| `rg16f` | `RGBA16F` | `rgba16f` |

The source-level image qualifier and the allocated GLES internal format must
match exactly. This table does not authorize changing imported game textures;
their actual GL formats remain authoritative. Integer formats such as
`r32ui` must remain integer and must not pass through float fallbacks.

## Critical per-pass facts from upstream

- RCAS and ACCUMULATE declare `rw_upscaled_output` as a formatted image in
  Vulkan GLSL; on the GLES fragment path this output is represented by the
  corresponding fragment color attachment, not an image binding.
- DEPTH_CLIP has two fragment outputs.
- RECONSTRUCT_PREVIOUS_DEPTH has three fragment outputs and includes an
  integer previous-depth data path; it cannot be treated as all-float MRT.
- ACCUMULATE output count and types vary by quality and sharpening defines.
  Balanced/Performance and Quality paths do not share one fixed MRT layout.
- LOCK uses an 8x8 compute workgroup.
- COMPUTE_LUMINANCE_PYRAMID uses a 256x1 compute workgroup and SPD mip
  processing; its image/mip/atomic semantics need a dedicated ES 3.2 check.
- The callback header declares point and linear sampler states separately.
  Translation must retain both states even when they reference the same image.
- Callback declarations use multiple storage-image formats, including
  `r32ui`, `rg16f`, `r16f`, `rgba16f`, `r8`, `rgba8`, and a macro-
  selected exposure format. A single global image format resolver is invalid.

## Gate before enabling the backend

- [ ] Offline include expansion is deterministic and tested.
- [ ] GLES translation emits no Vulkan-only qualifiers/extensions.
- [ ] All eight runtime pipeline variants have exact generated metadata.
- [ ] Point/linear dual-sampler cases are represented as separate combined
      sampler bindings.
- [ ] Storage image formats match the actual GLES allocations after fallback.
- [ ] Fragment MRT count, locations, and integer/float attachment formats are
      checked against each permutation.
- [ ] Both compute shaders compile and dispatch on GLES 3.2.
- [ ] Graphics shaders compile/link and render to complete FBOs.
- [ ] Android ARM64 build and Adreno 610 device validation pass.

Until all gates pass, `createComputePipeline` and
`createGraphicsPipeline` must remain fail-closed. No renderer integration or
claim of working ASR is permitted yet.

## Implemented preparation tooling

The first offline preparation stage now exists:

- `tools/arm_asr_gles/expand_includes.py` recursively expands literal quoted
  includes in deterministic source order and removes the Vulkan
  `GL_GOOGLE_include_directive` enable line.
- It fails closed on missing includes, include cycles, non-literal include
  forms, and unreadable/non-UTF-8 sources.
- It intentionally leaves `#version 450`, Vulkan descriptor declarations,
  sampler/image declarations, and all shader semantics unchanged. It is an
  include expander, not a GLES translator.
- Host tests are in `tools/arm_asr_gles/test_expand_includes.py`.

Run the host tests with:

```sh
python3 -m unittest discover -s tools/arm_asr_gles -p 'test_*.py' -v
```

No test execution, shader compilation, Android build, or device validation is
claimed by the repository commits that add this tooling. The next stage is a
separate parser/translation layer with explicit supported-construct checks
and generated reflection; do not feed expanded Vulkan GLSL directly to GLES.
