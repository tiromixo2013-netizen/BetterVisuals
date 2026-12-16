# Arm ASR GLES binding manifest

Reference upstream: `arm/accuracy-super-resolution-generic-library`
Pinned revision: `0501f490bd9946a2e1806b5363d7ab8a9a6a5e0a`

This manifest records the source-level binding contracts extracted from the
pinned upstream revision. It is not a GLES shader port, a GL binding
implementation, or evidence of a successful shader compile.

## Binding model

The upstream GLSL callback header declares:

- Descriptor set 0: constant buffers at
  `FSR2_BIND_CB_* + SET_0_CB_START`, where `SET_0_CB_START = 2`.
- Descriptor set 0 bindings 0 and 1: point-clamp and linear-clamp samplers.
- Descriptor set 1: per-pass SRV texture and UAV image bindings.
- GLES must flatten these namespaces into its own texture-unit, image-unit,
  and UBO-binding plan. The numeric Vulkan binding values below are source
  metadata, not final GLES unit assignments.
- Separate Vulkan texture/sampler objects must become GLES combined sampler
  uniforms. A sampled texture may need both point and linear sampler variants.
- Image format qualifiers must be translated with the upstream GLES format
  workarounds preserved.

## Verified per-pass shader slots

Slot numbers below are the exact `FSR2_BIND_*` values in the corresponding
upstream shader source. Resource IDs are resolved using the upstream FSR2
resource identifiers and the runtime binding-name tables in
`src/components/fsr2/ffxm_fsr2.cpp`.

### LUM_PYRAMID — Compute

Source: `ffxm_fsr2_compute_luminance_pyramid_pass.glsl`

| Kind | Slot | Binding name | FSR2 resource ID |
|---|---:|---|---:|
| SRV | 0 | `r_input_color_jittered` | 2 |
| UAV | 1 | `rw_spd_global_atomic` | 18 |
| UAV | 2 | `rw_img_mip_shading_change` | 33 (mip 4) |
| UAV | 3 | `rw_img_mip_5` | 34 |
| UAV | 4 | `rw_auto_exposure` | 43 |
| CB | 0 (+2 set-0 base) | `cbFSR2` | CB ID 0 |
| CB | 1 (+2 set-0 base) | `cbSPD` | CB ID 1 |

### RCAS — Graphics

Source: `ffxm_fsr2_rcas_pass_fs.glsl`

| Kind | Slot | Binding name | FSR2 resource ID |
|---|---:|---|---:|
| SRV | 0 | `r_input_exposure` | 5 |
| SRV | 1 | `r_rcas_input` | 20 |
| CB | 0 (+2 set-0 base) | `cbFSR2` | CB ID 0 |
| CB | 1 (+2 set-0 base) | `cbRCAS` | CB ID 2 |

### GEN_REACTIVE — Graphics

Source: `ffxm_fsr2_autogen_reactive_pass_fs.glsl`

| Kind | Slot | Binding name | FSR2 resource ID |
|---|---:|---|---:|
| SRV | 0 | `r_input_opaque_only` | 1 |
| SRV | 1 | `r_input_color_jittered` | 2 |
| CB | 0 (+2 set-0 base) | `cbFSR2` | CB ID 0 |
| CB | 1 (+2 set-0 base) | `cbGenerateReactive` | CB ID 3 |

### DEPTH_CLIP — Graphics

Source: `ffxm_fsr2_depth_clip_pass_fs.glsl`

| Kind | Slot | Binding name | FSR2 resource ID |
|---|---:|---|---:|
| SRV | 0 | `r_reconstructed_previous_nearest_depth` | 8 |
| SRV | 1 | `r_dilated_motion_vectors` | 9 |
| SRV | 2 | `r_dilatedDepth` | 10 |
| SRV | 3 | `r_reactive_mask` | 6 |
| SRV | 4 | `r_transparency_and_composition_mask` | 7 |
| SRV | 5 | `r_previous_dilated_motion_vectors` | 45 |
| SRV | 6 | `r_input_motion_vectors` | 3 |
| SRV | 7 | `r_input_color_jittered` | 2 |
| SRV | 8 | `r_input_depth` | 4 |
| SRV | 9 | `r_input_exposure` | 5 |
| CB | 0 (+2 set-0 base) | `cbFSR2` | CB ID 0 |

### RECON_PREV_DEPTH — Graphics

Source: `ffxm_fsr2_reconstruct_previous_depth_pass_fs.glsl`

| Kind | Slot | Binding name | FSR2 resource ID |
|---|---:|---|---:|
| SRV | 0 | `r_input_motion_vectors` | 3 |
| SRV | 1 | `r_input_depth` | 4 |
| SRV | 2 | `r_input_color_jittered` | 2 |
| SRV | 3 | `r_input_exposure` | 5 |
| UAV | 4 | `rw_reconstructed_previous_nearest_depth` | 8 |
| CB | 0 (+2 set-0 base) | `cbFSR2` | CB ID 0 |

### LOCK — Compute

Source: `ffxm_fsr2_lock_pass.glsl`

| Kind | Slot | Binding name | FSR2 resource ID |
|---|---:|---|---:|
| SRV | 0 | `r_lock_input_luma` | 50 |
| UAV | 1 | `rw_new_locks` | 13 |
| UAV | 2 | `rw_reconstructed_previous_nearest_depth` | 8 |
| CB | 0 (+2 set-0 base) | `cbFSR2` | CB ID 0 |

### ACCUMULATE and ACCUM_SHARP — Graphics

Source: `ffxm_fsr2_accumulate_pass_fs.glsl`
The sharp pass uses the same fragment source with the sharpening permutation.

| Kind | Slot | Binding name | FSR2 resource ID |
|---|---:|---|---:|
| SRV | 0 | `r_input_exposure` | 5 |
| SRV | 1 | `r_dilated_reactive_masks` | 28 |
| SRV | 2 | `r_dilated_motion_vectors` OR `r_input_motion_vectors` | 9 OR 3 |
| SRV | 3 | `r_internal_upscaled_color` | 11 |
| SRV | 4 | `r_lock_status` | 12 |
| SRV | 5 | `r_prepared_input_color` | 14 |
| SRV | 6 | `r_lanczos_lut` | 17 |
| SRV | 7 | `r_upsample_maximum_bias_lut` | 27 (`FFXM_FSR2_RESOURCE_IDENTITIER_UPSAMPLE_MAXIMUM_BIAS_LUT`; upstream spelling contains `IDENTITIER`) |
| SRV | 8 | `r_imgMips` | 29 (scene luminance base) |
| SRV | 9 | `r_auto_exposure` | 43 |
| SRV | 10 | `r_luma_history` | 15 |
| SRV | 11 | `r_internal_temporal_reactive` | 51 |
| UAV | 12 | `rw_new_locks` | 13 |
| CB | 0 (+2 set-0 base) | `cbFSR2` | CB ID 0 |

Important: slot 2 is intentionally shared by two conditional declarations in
the upstream shader. The active permutation must select the matching resource;
a GLES translator must not bind both declarations simultaneously.

## Runtime resource-ID facts

The pinned upstream `ffxm_fsr2_resources.h` defines 58 resource identifiers
(numbered 0 through 57, with some reserved/alias entries). The runtime
`patchResourceBindings()` tables map shader binding names to resource IDs.
The constant-buffer IDs are FSR2=0, SPD=1, RCAS=2, GENREACTIVE=3.

The runtime SRV patch table maps `r_upsample_maximum_bias_lut` using the
upstream-spelled identifier `FFXM_FSR2_RESOURCE_IDENTITIER_UPSAMPLE_MAXIMUM_BIAS_LUT`
(ID 27). Preserve this spelling when referring to the pinned SDK symbol.


## Fragment job routing contract

The pinned upstream `scheduleFragment()` copies all pipeline SRV names and
resource handles, all UAV names and handles, all render-target names and
handles, the viewport, the pipeline pointer, and constant-buffer names/data
into `FfxmFragmentJobDescription`. Each resource array is packed by its
binding-array ordinal: element `i` corresponds to pipeline binding
`*_Bindings[i]`. The binding's `slotIndex` is a separate shader binding or
output location and must never be used to index the packed job array.

The same ordinal rule is visible in upstream `scheduleCompute()`: SRV,
UAV, and constant-buffer job arrays are populated using their respective
pipeline-binding loop indices. The GLES binders must therefore read job
resources by ordinal. `slotIndex` is passed to a per-permutation resolver;
it is not treated as a GLES texture or image unit. The resolver returns the
flattened GLES unit chosen by the shader translator. The GLES fragment executor now validates packed
SRV/UAV handles, texture kinds, mip ranges, and unsupported buffer-binding
counts before calling the resource binder.

The GLES fragment executor must honor all four resource classes; treating
fragment passes as SRV-only draws would silently omit writable images and
render targets.

The pinned upstream Vulkan pipeline builder copies each shader-reflected
binding's `slotIndex`, `bindCount`, and `bindSet` into the matching
`FfxmResourceBinding`. The callback GLSL source declares sampler objects and
constant buffers in set 0, and texture SRV/UAV declarations in set 1. The
current GLES preflight therefore requires exactly two descriptor sets,
`bindSet == 1` and `bindCount == 1` for texture SRV/UAV entries, and
`bindSet == 0` and `bindCount == 1` for CB entries. These checks validate the
pinned FSR2 layout; they do not reuse Vulkan binding numbers as GLES unit IDs.

The compute executor follows the same ordinal rule. Upstream
`scheduleCompute()` copies SRVs, UAVs, and constant buffers into their job
arrays using the corresponding pipeline-binding loop index. The current GLES
compute executor now rejects out-of-range descriptor counts, unsupported
buffer SRV/UAV counts, and zero-sized dispatch dimensions before dispatch.
Its `BindResources` callback contract explicitly requires ordinal array
access, `slotIndex`/ `bindSet`-based GLES location selection, and preservation
of each `uavTextureMips[i]` value. The compute executor now receives the
backend resource registry and validates every packed SRV/UAV handle, texture
kind, and UAV mip range before resolving or dispatching the program. The
fragment path performs the corresponding checks. This is preflight validation
and a binding contract; it is not yet a concrete texture/image/UBO binder.

For UAVs whose resource IDs are scene-luminance mip IDs 29 through 41,
upstream binds the shared scene-luminance texture (resource 29) and supplies
the actual mip level as `resourceId - 29`. A GLES executor must preserve this
mip selection rather than allocating or binding thirteen unrelated textures.

The upstream render-target name-to-resource table is:

| Render-target name | FSR2 resource ID |
|---|---:|
| `rw_internal_upscaled_color` | 11 |
| `rw_internal_temporal_reactive` | 51 |
| `rw_lock_status` | 12 |
| `rw_luma_history` | 15 |
| `rw_upscaled_output` | 19 |
| `rw_dilated_reactive_masks` | 28 |
| `rw_prepared_input_color` | 14 |
| `rw_dilated_motion_vectors` | 9 |
| `rw_dilatedDepth` | 10 |
| `rw_lock_input_luma` | 50 |
| `rw_output_autoreactive` | 44 |
| `rw_dilated_depth_motion_vectors_input_luma` | 54 |

This table is the complete runtime RT name map, not a claim that every listed
resource is an attachment in every pass. The exact per-pipeline `rtCount`,
ordering, and attachment formats still come from each resolved pipeline
description and must be captured when the shader catalog is integrated.

## GLES implementation constraints

1. Treat each shader's slot as a per-pass descriptor index, not a global GL
   texture unit.
2. Build separate per-pass tables for sampled textures, storage images,
   UBOs, and framebuffer/render-target outputs.
3. Convert `texture2D` / `utexture2D` declarations to combined GLES sampler
   types with explicit uniform-to-texture-unit assignments.
4. Preserve image numeric class and format (float vs unsigned integer); do
   not bind `r32ui` resources as float images.
5. Preserve the upstream GLES 3.2 resource format workarounds:
   R8 -> R32_FLOAT, R16F -> R32_FLOAT, RG16F -> RGBA16F where the upstream
   runtime selects them.
6. Graphics render-target attachment routing is a separate contract from
   these shader SRV/UAV slots and still needs to be extracted from each
   `FfxmPipelineState` / fragment job description.
7. No GLES shader in this manifest has been compiled or run on Android.

## Upstream source files used

- `include/gpu/fsr2/ffxm_fsr2_callbacks_glsl.h`
  blob: `573b793664d3daa3d1bfa7e6a3fe521cf0ac6898`
- `include/gpu/fsr2/ffxm_fsr2_resources.h`
  blob: `c5e62e051cbcd66a6ba1f7cc665108977b0160ad`
- `src/components/fsr2/ffxm_fsr2.cpp`
  blob: `bc65d970921ded1195cd27f8111fe1133117303f`
- Shader blob IDs are recorded in the pinned upstream commit and the source
  paths listed in the tables above.


## GLES constant-buffer upload helper

`src/render/ArmAsrGlesConstantBufferBinder.hpp` now provides a reusable
`ArmAsrGlesConstantBufferBinder`. FFXM constant buffers are inline payloads
(`num32BitEntries` plus `data[]`), not registry handles. The helper validates
the reflected set/count and payload size, uploads each payload into a reusable
`GL_UNIFORM_BUFFER`, and binds it at the reflected `slotIndex`. It saves and
restores the indexed UBO bindings touched by the job; its buffer objects are
owned by the helper and must be reset/destroyed while the GLES context is
current.

The GLES shader translator must flatten descriptor set 0 while preserving the
reflected constant-buffer binding number as the ES uniform-block
`layout(binding = N)`. The helper does not translate shader declarations and is not yet wired
as the default backend callback. SRV combined-sampler assignment and image/UAV
binding are now covered by the additional helpers below, but they still depend
on a real per-permutation shader-reflection resolver. Pipeline creation stays
fail-closed until that resolver and the GLES shader catalog are implemented.


## GLES resource-format fallback implementation

`ArmAsrFfxmResourceBridge` applies the documented GLES storage-format
fallbacks only when allocating backend-owned ASR textures: `R8_UNORM` and
`R16_FLOAT` become `R32F`, while `R16G16_FLOAT` becomes `RGBA16F`. Imported
textures keep their declared format because the bridge cannot change the
actual storage format of a borrowed game GL object. The public FFXM resource
description remains the original upstream description; the registry records
the actual GLES allocation format used by image binding validation.

This is source-level wiring only. Driver format support, shader image
qualifiers, texture sampling semantics, and actual GLES execution still need
validation against the compiled per-pass shader variants.

## GLES SRV/UAV and unified resource binder

Three helper headers now cover the GLES resource-binding operations:

- `ArmAsrGlesTextureBinder.hpp` binds packed SRV texture handles to texture
  units selected by a per-permutation resolver from the reflected name and
  `slotIndex`, assigns the translated combined sampler uniform, and binds a sampler object supplied by the shader-reflection
  resolver. It saves/restores texture, sampler, active-unit, and uniform state.
- `ArmAsrGlesImageBinder.hpp` binds packed UAV texture handles and their exact
  `uavTextureMips[i]` through `glBindImageTexture`, using a separate resolver
  to map reflected `slotIndex` values to GLES image units. It requires the translated
  shader reflection to provide the image format and access qualifier, and
  rejects a format that differs from the registered texture's internal format.
  It saves/restores the indexed image-unit state.
- `ArmAsrGlesResourceBinder.hpp` composes SRV, UAV, and inline-CB binding and
  exposes ready-made compute/fragment `BindResources` callbacks plus a shared
  `RestoreResources` callback.

The callbacks use a caller-owned `CallbackContext`; its reflection resolvers
must map each FFXM wide resource name and binding slot to the GLES texture
unit, combined sampler uniform, sampler object, GLES image unit, image format,
and image access for the exact
compiled permutation. This is necessary because the upstream GLSL declares
separate `texture2D` and `sampler` objects, and one texture may be sampled with
more than one sampler state. The generic helper deliberately does not guess
that mapping. Reusing Vulkan `slotIndex` values directly as GLES units is
explicitly unsupported.

These helpers are now usable by the backend callback interface, but the
application must still construct the reflection resolver/context and supply it
as the compute/fragment user data. They are not automatically wired into the
backend, the GLES shader translator/catalog is still absent, and the pipeline
creation callbacks remain fail-closed. No Android build or device execution
has been performed.
