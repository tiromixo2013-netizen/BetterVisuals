# Mobile Temporal Rendering Integration Audit

Status: research/integration gate; no new renderer is advertised as implemented by this document.

## Preserve existing behavior

- Keep UltraScale UER, UerSpdRenderer, its settings, shader files, checks, and fallback path intact.
- Keep NIS, SGSR1, MWSR, FSR1, FSR Lite, Nearest, and Bilinear available as they are today.
- Do not replace the current GLES frame-interpolation renderer until a separately selectable replacement passes device tests.
- Do not expose an algorithm in the user-facing method list until its renderer is compiled, selected, and exercised.

## Frame generation target: Mob-FGSR adapted

The upstream Mob-FGSR implementation is not a drop-in GLES 3.1 module. Its documented pipeline expects color, depth, and motion-vector inputs and an OpenGL 4.3-class environment. Geometry Dash's current capture path supplies color history, not verified engine depth and motion-vector attachments.

A GLES adaptation therefore needs an explicit input adapter and a separately named implementation, **Mob-FGSR Adapted**. It must not be represented as the upstream implementation unchanged.

Input acquisition order:
1. Prefer CPU-side game/object transforms or other engine state already available during the frame.
2. Only if that is unavailable, evaluate a low-resolution CPU motion/depth estimator over existing frame data.
3. Do not use synchronous per-frame `glReadPixels` readback.
4. Label image-derived depth as estimated depth, never as engine depth.

CPU budget:
- Measure estimator CPU time against the frame budget.
- Hard ceiling: 5% CPU utilization attributable to estimation.
- If the ceiling is exceeded, reduce estimator resolution/frequency; if still exceeded, disable generated frames and present the real frame.
- Include copies, synchronization, and input preparation in the budget; CPU-only estimation is not zero-cost.

Multiplier policy:
- Preserve x2, x3, and x4 selections.
- x3/x4 must be adaptive: drop generated frames when confidence, GPU time, or presentation deadline is insufficient.
- Never delay a real frame to preserve a generated-frame multiplier.

Rollout:
- Keep the existing GLES FG implementation as fallback behind the current setting.
- Add Mob-FGSR Adapted as an independent opt-in path only after its GLES shaders, input adapter, presentation integration, and source checks exist.
- Switch the default/replacement only after Android ARM64 CI and on-device testing confirm correct output and pacing.

## Upscaling integration gates

The shared sharpness and shared quality preset remain global controls. Each algorithm must implement the shared values in its own actual reconstruction path; a UI entry alone is not implementation.

| Method | Current integration status | Required work before enabling |
|---|---|---|
| NIS | Existing renderer; user-reported working | Preserve and regression-test |
| SGSR1 | Existing renderer | Preserve and regression-test |
| MWSR | Existing renderer | Preserve and regression-test |
| FSR1 | Existing renderer | Preserve and regression-test |
| FSR Lite | Existing renderer | Preserve and regression-test |
| UltraScale UER | Existing renderer; explicitly retained | Preserve UER + SPD checks |
| SGSR2 | Not integrated | Port shader/API requirements to GLES 3.1; supply valid depth, motion, history and jitter inputs or document a reduced spatial mode honestly |
| Arm ASR | Not integrated | Verify upstream license/NOTICE; port GLES 3.2 integration to target GLES; provide temporal inputs |
| Mob-SS | Not integrated | Port the research implementation to GLES/mobile C++; replace unavailable CUDA/DirectX dependencies; supply temporal inputs |
| Nearest / Bilinear | Existing baseline paths | Preserve as fallbacks |

Do not silently downgrade a temporal method to a spatial approximation while retaining the temporal method's name.

## Shared preset and sharpness contract

- Keep one preset selector and one sharpness slider for all upscalers.
- Presets select source-resolution ratios; each renderer receives the same resolved input dimensions.
- Custom continues to use Render Scale.
- Sharpness must be consumed by the selected renderer or a measured shared post-reconstruction pass. If a method cannot support it, expose that limitation rather than silently ignoring the setting.
- Keep AMD CAS as a separate optional control.

## Licensing and attribution

- Mob-FGSR upstream is licensed CC BY-NC 4.0. Any copied or adapted upstream code must retain attribution and comply with the non-commercial restriction and share-alike/notice obligations that apply to the actual material. Do not vendor code until distribution/use compatibility is confirmed.
- Verify the exact LICENSE and NOTICE files for SGSR2, Arm ASR, and Mob-SS before copying shaders or implementation code. A public repository is not automatically permissively licensed.

## Acceptance tests

1. Android ARM64 release build succeeds.
2. Existing UER, UER-SPD, NIS, SGSR1, MWSR, FSR1, and FSR Lite checks remain enabled.
3. No new method appears as selectable until its renderer compiles and dispatches successfully.
4. No per-frame synchronous GPU readback is introduced.
5. Estimator overhead remains within the 5% CPU ceiling; otherwise generated frames are disabled.
6. x2/x3/x4 never block or postpone real frames; late generated frames are dropped.
7. Test transparency/alpha edges, fast motion, static scenes, scene transitions, and camera movement.
8. Record GPU time, CPU time, frame time, 1% low, dropped generated frames, and pacing variance on target devices.


## Upstream implementation compatibility findings (2026-11-29)

This section records source-level integration constraints verified against the upstream project documentation. It is not a claim that these renderers have been ported.

### Mob-FGSR

- Upstream requires OpenGL 4.3 or higher; the mod's Android GLES path is not a direct target for the upstream build.
- The method consumes color, depth, and motion vectors from rendered frames. Its motion-splatting stage reconstructs bidirectional motion before interpolation/extrapolation.
- Geometry Dash capture currently gives us color history only. The current frame-interpolation shader estimates block motion on the GPU; it does not provide verified engine depth or engine motion vectors.
- Therefore, do not relabel the existing shader as Mob-FGSR. A GLES port must implement the splat-based reconstruction stage and clearly identify any image-derived depth as an estimate.
- Upstream code license is CC BY-NC 4.0. No upstream source should be copied into this mod until the distribution/use case is confirmed compatible with the non-commercial terms and attribution requirements.

### SGSR2

- Official SGSR2 offers a two-fragment-pass path as well as compute variants. The two-pass path still requires application-provided color, depth, and clip-space velocity, plus persistent history textures that are swapped every frame.
- The official performance figures are from Snapdragon 8 Gen 3 and must not be extrapolated to Adreno 610.
- SGSR2 is a realistic shader-port candidate for an Adreno-focused renderer, but without depth/velocity/history integration it cannot be enabled as temporal SGSR2. A color-only spatial fallback must have a different honest label.
- Upstream repository states BSD 3-Clause; preserve its LICENSE and notices if code is vendored.

### Arm ASR

- The generic library documents GLES 3.2 support through a tight/custom backend integration; the standalone backend is not a drop-in GLES integration.
- ASR remains temporal and requires engine integration for jitter, motion vectors, depth, history and associated resources. This mod's current color-only capture is insufficient.
- Do not mark it available until the target GLES capability is checked at runtime and all required inputs are supplied. If the target is GLES 3.1 only, ASR must remain unavailable rather than silently falling back.
- Read and retain the exact upstream LICENSES and notices before vendoring the generic library.

### Mob-SS

- The published repository's LUT super-resolution path documents a Python/PyTorch/CUDA workflow, while its frame-generation project is native C++20/DirectX 11.
- Neither published path is a ready-to-link GLES renderer. Porting the runtime kernels and temporal resource path is a separate engineering task; do not copy the training pipeline or large datasets into the Android mod.

### Current implementation decision

The next code milestone is not adding dropdown entries. It is a shared, non-blocking input-provider interface that can expose only data already available without synchronous GPU readback, with explicit validity flags for color, depth, motion, camera/jitter and history. Temporal algorithms must refuse dispatch when required inputs are invalid. This interface is the common prerequisite for Mob-FGSR Adapted, SGSR2 and Arm ASR. The 5% CPU estimator ceiling remains a hard fail-safe, not a target to consume fully.

## Upstream references

- Mob-FGSR: https://github.com/Mob-FGSR/MobFGSR and https://mob-fgsr.github.io/
- SGSR2: https://github.com/SnapdragonGameStudios/snapdragon-gsr/tree/main/sgsr/v2
- Arm ASR generic library: https://github.com/arm/accuracy-super-resolution-generic-library
- Mob-SS: https://github.com/Mob-FGSR/mob-ss

## Geometry Dash temporal-input adapter status

The current `MotionVectorHistory` is CPU-side per-sprite history in screen/NDC coordinates. It is not a per-pixel velocity texture and must not be passed directly to SGSR2 or Arm ASR.

The current `PostProcessPipeline` captures color into an RGBA texture and attaches a `DEPTH24_STENCIL8` renderbuffer. That depth attachment is not shader-readable, and the renderer has not yet established that Geometry Dash writes meaningful per-fragment depth during its 2D scene pass. Do not treat the renderbuffer allocation alone as valid temporal depth.

### Required adapter stages

1. Keep per-sprite screen-space history as metadata; validate camera-only, object-only, and combined motion on Android.
2. Add a shader-readable depth resource only after verifying actual depth writes and the game's depth convention. For 2D-only scenes, any layer-derived depth must be explicitly labeled estimated depth, not engine depth.
3. Generate a render-resolution velocity texture from the current and previous screen-space sprite geometry. Preserve texture alpha/cutout behavior and draw ordering; do not fill transparent sprite rectangles with motion.
4. Track camera/projection changes and scene resets; invalidate history on cuts, resize, pause/resume, and missing consecutive samples.
5. Validate resource formats, framebuffer completeness, orientation, velocity units, and GPU cost on Adreno 610 before enabling a temporal method.
6. Only then integrate SGSR2's GLES fragment 2-pass path. Keep its history buffers and jitter disabled until the engine can safely apply projection jitter. Treat Arm ASR as a separate later port: its upstream standalone backend is Vulkan-oriented, so GLES requires the documented custom-backend/shader integration rather than calling the Vulkan API.

No temporal upscaler may be exposed as working until its complete input adapter and output pass are compiled and exercised on the target Android device. Existing NIS, SGSR1, MWSR, FSR1, FSR Lite, UER, Nearest, and Bilinear paths remain unchanged.

### Cocos2d-x 2.2.6 draw-path audit (upstream source)

Audited the upstream 2.2.6 implementations of `CCSprite::draw`, `CCSpriteBatchNode::draw`, and `CCTextureAtlas::drawNumberOfQuads`.

- A standalone `CCSprite::draw` submits one textured quad with `glDrawArrays(GL_TRIANGLE_STRIP, 0, 4)`. Its normal shader inputs are position, color, and texture coordinates.
- A `CCSpriteBatchNode::draw` updates child transforms and submits the atlas in one indexed draw. The atlas path updates its VBO when dirty, then issues `glDrawElements`; it does not call each child's `CCSprite::draw`.
- This confirms why the two current hooks cover different paths, but also why collecting CPU-side corner history cannot create a per-pixel motion field by itself.
- The stock sprite/atlas shader has no previous-position attribute or velocity output. A velocity attachment cannot be populated in the same draw merely by attaching another framebuffer target: the shader must explicitly write that output, and the renderer must configure the matching draw buffers and output locations.
- A separate velocity raster pass could use the recorded quads, but it would be an extra GPU pass and would need to reproduce atlas UVs, alpha discard, vertex color/opacity, blend behavior, clipping/scissor, and draw order. That conflicts with the current no-extra-motion-pass constraint and risks false motion in transparent texels.

### Implementation decision

Do not add a fake velocity texture, CPU rectangle rasterizer, or `glReadPixels` readback. None is a correct low-cost substitute.

The no-extra-pass route is to instrument the existing sprite and atlas shaders/draw submission so they emit previous clip-space position alongside the normal color output. This requires a controlled shader/program replacement and a renderer-owned motion attachment; it is not a safe change to the current generic Geode hooks alone. First prototype it behind a disabled developer flag and validate standalone sprites and batched atlas sprites separately. If the stock game shader cannot be replaced without breaking compatibility, keep the current CPU history as diagnostic metadata only and do not expose SGSR2/Arm ASR as available methods.

The upstream audit is a source-level feasibility finding, not a device benchmark. It does not establish the ≤5% CPU target or visual correctness on Adreno 610.

### Per-sprite versus batched shader feasibility

A further header/API audit of Cocos2d-x 2.2.6 confirms that `CCNode` exposes `getShaderProgram()` and `setShaderProgram()`, and `CCGLProgram` supports runtime shader creation, attribute binding, linking, and uniforms.

This makes a standalone-sprite prototype plausible: keep the normal vertex inputs, provide the previous transform/clip mapping as per-sprite uniforms, and interpolate previous clip position in the vertex shader. It still requires careful preservation/restoration of the sprite's original program and all engine uniforms.

The batch path is materially different. `CCSpriteBatchNode::draw()` updates all child transforms and calls the atlas once. A per-child uniform cannot represent distinct previous transforms for every quad in that single draw. Correct batched motion requires extending the atlas vertex payload/VBO with previous-position data (or another per-vertex encoding), updating its attribute layout and upload path, and providing a compatible fragment output. This is an engine-level data-layout change, not a safe isolated Geode hook.

The current capture FBO also attaches only `GL_COLOR_ATTACHMENT0` and uses a depth-stencil renderbuffer. It does not configure a second color attachment or `glDrawBuffers`. Therefore even a shader with a velocity output would not produce a usable velocity texture in the current pipeline.

**Decision:** do not wire a half-solution into the live renderer. A standalone-only prototype could be isolated behind a developer flag, but it would not make SGSR2/ASR ready because batched gameplay sprites would have missing motion. The complete no-extra-pass implementation needs all three pieces together: (1) previous-position data in both standalone and atlas paths, (2) a shader output for motion, and (3) an MRT-capable capture target with explicit GLES capability checks. Until then, the current history remains diagnostic only and temporal upscalers stay unavailable.


## SGSR2 depth sidecar milestone

- Added a separate GLES depth-texture allocation/clear path named Sgsr2DepthSidecar.
- It allocates a sampleable GL_DEPTH_COMPONENT24 texture at the requested render resolution and clears it to the far plane for resource/plumbing validation.
- The clear-only plane is deliberately NOT reported as valid scene depth and must not be bound to temporal SGSR2 dispatch as if it described geometry.
- The next depth milestone is a coverage- and occlusion-aware 2D depth proxy. It remains independent of MotionVectorHistory and MotionVectorSidecar; the motion-vector extraction method is unchanged.
- Arm ASR does not consume this depth sidecar. Its input path remains independent.


## 2D depth proxy implementation milestone

- Added a separate DepthProxyHistory/DepthProxyRenderer path. It captures sprite quad UVs, texture handles and vertex alpha, then rasterizes texture-alpha coverage into a D24S8 depth-stencil texture.
- Batch sprites are ordered by their atlas indices for this depth-only pass. The existing MotionVectorHistory extraction path is unchanged.
- The generated values represent painter-order depth for a 2D scene, not physical camera-space geometry depth. This is an estimated proxy and remains experimental; temporal dispatch must stay gated until overlap, alpha-blend, texture-atlas and scene-transition tests pass.
- Qualcomm SGSR2's 2-pass fragment path consumes D24S8 depth, color and clip-space velocity. Arm ASR also requires a render-resolution depth texture (single-float values), color and 2D motion vectors. The D24S8 proxy can be converted to the ASR depth format by a separate adapter; it must not be described as true engine depth.
- Arm ASR GLES support requires a tight/custom backend on GLES 3.2. The stock standalone backend is Vulkan. It also requires motion vectors in current-to-previous screen-space convention, jitter handling and history resources.


## Temporal renderer port progress

- Added the official Qualcomm SGSR2 2-pass fragment shader sources in `src/render/Sgsr2Shaders.hpp`, adapting Vulkan descriptor-set qualifiers to GLES uniform/sampler bindings. The shaders retain their upstream BSD-3-Clause copyright headers; the full license is in `LICENSES/SGSR2-BSD-3-Clause.txt`.
- This is shader-source preparation only. SGSR2 is not yet dispatched: its UBO, encoded-velocity adapter, RGBA16F intermediate, ping-pong history, alpha preservation and runtime GLES 3.2 checks still need renderer integration and validation.
- The MotionVectorSidecar now stores signed current-minus-previous NDC vectors in RGBA16F rather than quantizing them to an 8-bit remapped texture. Its extraction/history method is unchanged. SGSR2 and Arm ASR require different input adapters.
- DepthProxyHistory captures each sprite's texture UV/alpha and batch atlas order; DepthProxyRenderer rasterizes that coverage into D24S8. This is painter-order depth for a 2D scene, not physical camera depth.
- Arm ASR is not a small shader-only port: its public Generic Library ships a Vulkan backend, while GLES 3.2 requires a tight custom FfxmInterface backend (resource/pipeline creation, shader compilation, scheduling and execution callbacks). It also needs float depth, current-to-previous motion vectors, temporal history and jitter configuration. Keep it unavailable until that backend exists and passes GLES 3.2 tests.


## Current SGSR2 and Arm ASR implementation state

### SGSR2 (2-pass GLES 3.2)

- The official Qualcomm 2-pass fragment shaders are included with their BSD-3-Clause license.
- `Sgsr2Renderer` compiles the shaders for GLES 3.2, creates the 128-byte std140 Params UBO, converts the current NDC motion sidecar into Qualcomm's normalized velocity encoding, runs the depth/velocity conversion pass, then the temporal upscale pass with ping-pong history.
- Motion capture is enabled only while SGSR2 is selected. Other spatial upscalers do not pay the per-sprite capture cost.
- The renderer preserves source alpha for Geometry Dash's transparent game-layer composition and falls back to the spatial scaler if the temporal inputs or renderer are unavailable.
- The current depth is an alpha-tested painter-order proxy, not geometric camera-space depth. SGSR2 is experimental until the proxy is validated on overlapping sprites, particles, level transitions and real gameplay.

### Arm ASR (GLES 3.2 input preparation)

- Arm's Generic Library explicitly supports GLES 3.2 through its tight-integration backend path using `FFXM_FSR2_OPENGL_ES_3_2` and `FSR2_SHADER_PERMUTATION_PLATFORM_GLES_3_2`.
- `ArmAsrInputAdapter` now converts the D24S8 2D depth proxy to R32F, current-minus-previous NDC motion to previous-minus-current screen-pixel motion in RG16F, and the depth proxy's alpha-derived reactive mask to an RGBA texture. This is input preparation only; it is not an Arm ASR backend or a completed ASR renderer.
- The depth remains the same 2D painter-order estimate, not true geometry depth. The current motion sidecar still rasterizes sprite quads rather than alpha-tested visible silhouettes, so its vectors can cover transparent texels.
- A GLES FfxmInterface backend is still required to implement resource registration/creation, fragment and compute pipeline creation, GPU-job scheduling/execution, shader binding and history resources. ASR must remain unavailable in the settings until that backend and its shader permutations are integrated and tested.
- ASR also needs frame-time delta, reset/jump-cut handling and a deliberate jitter policy. Geometry Dash's camera/projection path is not jittered by this patch.


### Qualcomm SGSR2 parameter parity

- The 2-pass fragment path follows Qualcomm's GLES sample for the scale parameters: `scaleRatio.x = outputWidth / renderWidth`; `scaleRatio.y = min(20, pow((outputWidth/renderWidth) * (outputHeight/renderHeight), 3))`.
- The combined X/Y scale product is cubed and clamped to 20 for `scaleRatio.y`, matching Qualcomm's reference implementation for non-square render/output dimensions.
- The SGSR2 renderer uses a provisional horizontal-FOV tangent value of 1.0 for the 2D game path until a trustworthy camera/projection value is available. Depth clipping therefore remains approximate with the painter-order depth proxy.


### Arm ASR GLES backend investigation (2026-11-30)

- The official Generic Library confirms that GLES 3.2 is supported only through tight integration: set `FFXM_FSR2_OPENGL_ES_3_2` and provide the `FSR2_SHADER_PERMUTATION_PLATFORM_GLES_3_2` shader permutation.
- The shipped standalone backend is Vulkan; no ready-made OpenGL ES backend was found in the official repository or the inspected public integrations.
- The custom backend must implement all 15 `FfxmInterface` callbacks: backend context/capabilities, resource create/register/get/unregister/describe/destroy, compute/graphics pipeline create/destroy, and GPU job schedule/execute.
- The stock shader blobs are generated for the standalone backend. Tight GLES integration must build the GLES 3.2 shader variants and bind the reflected SRV/UAV/constant-buffer resources correctly; merely linking the Generic Library or feeding the current adapter textures is insufficient.
- The ASR path should therefore remain disabled until the GLES shader variant build, full callback backend, resource binding, dispatch sequencing and on-device validation are complete. Do not substitute SGSR2 shaders or a hand-written temporal approximation and label it Arm ASR.


### Arm ASR GLES backend: shader integration path verified

- The official Generic Library's tight-integration section explicitly supports engine-owned GLSL shaders; it does not require the Vulkan prebuilt SPIR-V blobs. The GLES path must compile the library's GLSL shader variants with `FFXM_GPU=1`, `FFXM_GLSL=1`, `FFXM_HALF=1`, and `FFXM_SHADER_PLATFORM_GLES_3_2=1`, plus the pass-specific permutation defines.
- The GLES context flag also changes internal resource formats: R8 and R16 single-channel resources are promoted to R32F, and RG16F is promoted to RGBA16F. The backend must honor those formats rather than assuming desktop/Vulkan formats.
- GLES 3.2 has the required fragment and compute shader stages, so the implementation can stay on the existing OpenGL ES context; no Vulkan interop is required for this route.
- The implementation plan is now concrete: compile each FSR2/ASR pass from the official GLSL shader sources with the correct permutation; map Ffxm resources to GLES textures/buffers; implement the interface's resource, pipeline, and job callbacks; then dispatch the library's graphics and compute jobs in order while restoring all touched GL state.
- The public repository search found Vulkan backend examples (including OpenRAC and DagorEngine), but no ready-made GLES FfxmInterface implementation. Those Vulkan backends are reference material for lifecycle and dispatch semantics only, not code to transplant into this GLES renderer.
- No ASR runtime is enabled yet. This entry records the verified implementation path, not a completed backend.

## Arm ASR GLES 3.2 backend implementation audit (2026-11-30)

A direct inspection of the current Arm upstream tree narrows the GLES port requirements:

- The upstream GLSL source set contains five fragment stages: depth clip, accumulate, auto-reactive, reconstruct-previous-depth, and RCAS.
- It also contains two compute stages: luminance-pyramid/auto-exposure and lock generation. GLES 3.2 supports compute, but these passes still need ES-compatible shader source and correct image/buffer binding.
- The shared GLSL callback header declares Vulkan-style separate `texture2D` and `sampler` objects with `layout(set=..., binding=...)`. This is not directly valid GLES 3.2 source. GLES porting must combine texture/sampler declarations (or provide equivalent ES sampler bindings), flatten descriptor sets into GLES binding points, and preserve UBO/image bindings.
- Upstream fragment shaders use up to four color outputs in the accumulate path. The GLES backend must check `GL_MAX_DRAW_BUFFERS` and `GL_MAX_COLOR_ATTACHMENTS` and bind every MRT attachment in the correct order.
- The API's fragment job is a first-class job type; implementing only compute dispatch is insufficient. The backend must preserve scheduled job order, bind named SRVs/RTs/constant buffers, and execute fullscreen fragment draws as well as compute jobs.
- The interface contract has 15 callbacks: SDK version, backend context create/capabilities/destroy, resource create/register/get/unregister/describe/destroy, compute pipeline create, graphics pipeline create, pipeline destroy, job schedule, and job execute.
- The upstream MIT license is confirmed in `LICENSES/MIT.txt`; retain that notice if upstream source is vendored.

### Porting gate

Do not compile the Vulkan prebuilt shader blobs for GLES and do not merely rewrite `#version 450` to `#version 320 es`. The required sampler model, descriptor-set layout, storage-image operations, and compute/fragment pipeline bindings must all be ported. The existing `ArmAsrInputAdapter` only prepares depth, motion and reactive inputs; it does not satisfy any of the 15 backend callbacks.

Current state remains: **Arm ASR is not selectable and is not integrated**. The next code milestone is the ES shader/binding layer, followed by the resource registry and ordered GPU-job executor. Only after both are complete should the FSR2 context be created and dispatched.
