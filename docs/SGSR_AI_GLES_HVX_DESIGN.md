# SGSR AI — GLES 3.2 + Hexagon V66 design

## Target
- Snapdragon 680 / SM6225: Hexagon 686 (V66/HVX) and Adreno 610.
- Android 15, ARM64.
- OpenGL ES 3.2 presentation path.
- Output dimensions always equal the game's native display dimensions.

## Execution split
1. Game/CPU captures and schedules the source frame. CPU work is limited to lifecycle, descriptors, synchronization, and dispatch.
2. A Hexagon DSP UDO performs neural inference. The first candidate is a tile-adapted QuickSRNet-Small INT8 variant; the stock Qualcomm model artifact is not assumed V66-compatible.
3. DSP writes a completed output buffer. The Android bridge must establish a supported synchronized path for GLES consumption. Do not assume HVX writes directly into an Adreno texture or that CPU/GPU/DSP caches are physically shared.
4. GLES 3.2 imports or uploads the output as a texture, then performs final reconstruction/compositing and optional sharpness before native-resolution presentation.

## GLES 3.2 constraints
- Use vertex + fragment shaders and framebuffer objects for the portable GLES path.
- Do not require Vulkan descriptor sets, SPIR-V, Vulkan GLSL set/binding, or GLES compute shaders.
- Keep source and destination textures distinct; never sample a texture attached to the active draw framebuffer.
- Use explicit GL fences and Android-native buffer synchronization where available; verify extension availability at runtime.
- Keep GL object creation, import, and rendering on the GL context thread.

## DSP / HVX constraints
- Implement convolution and activation operators as V66-compatible HVX UDO kernels; model conversion alone is not proof of HVX execution.
- Quantization, tensor layout, padding, activation, residual paths, and tile halo must match the model exactly.
- Use HVX vector-register reuse and bounded L2/VTCM working sets. Tile dimensions must be benchmarked; RAM traffic is reduced, not eliminated.
- Avoid CPU inference fallback being reported as AI acceleration. If DSP is unavailable, disable SGSR AI and report the reason.

## First implementation milestones
1. Validate V66 UDO toolchain/runtime and a single HVX INT8 convolution micro-kernel on target.
2. Implement and numerically validate all QuickSRNet-Small operators on HVX, including border/halo handling and output layout.
3. Define and test DSP-to-GLES buffer handoff on Android 15 (AHardwareBuffer/DMA-BUF/FastRPC only if supported by the actual platform stack).
4. Add a GLES 3.2 texture consumer and native-resolution presentation pass.
5. Integrate into upscale selection, sharpness/preset controls, resource lifecycle, and fallback handling.
6. Measure image quality, DSP/GPU latency, memory bandwidth, power, and thermals on the M14.

## Acceptance criteria
- DSP profiling/log evidence confirms convolution kernels execute on Hexagon V66/HVX.
- No silent CPU inference fallback.
- No CPU pixel readback (glReadPixels) in the per-frame path.
- No repeated DSP/CPU/GPU full-frame copies where a supported shared-buffer path can avoid them.
- Final output width/height remain native.
- GLES resources are recreated safely on context loss and game resolution changes.
- Performance claims require measurements on the target device.

## Current status
Design contract only. No HVX kernels, UDO package, Android shared-buffer bridge, GLES SGSR AI renderer, build, or device validation are claimed by this document.

## Hybrid temporal/luma extension

The expanded model and GLES consumer contract are documented in `docs/SGSR_AI_HYBRID_MODEL_SPEC.md`. The standalone GLES reference consumer is `docs/snippets/sgsr_ai_gles_temporal_composite.frag`.

The intended model is a one-channel QuickSRNet-Small-derived INT8 luma network with an optional motion-gated temporal feature path. The stock spatial RGB QuickSRNet is not assumed to be directly reusable: the one-channel temporal graph requires training/fine-tuning and calibration. GLES consumes the DSP luma output, samples current UV, and may conservatively reproject prior luma only when a validated motion texture is available.

Important implementation boundary: the repository currently has CPU-side per-sprite position history only. It does not yet have a GPU motion-vector texture/MRT path, trained model weights, complete V66 UDO graph, DSP-to-GLES bridge, or renderer wiring. The new shader is a reference artifact and is not active in gameplay. Temporal accumulation must remain disabled until the motion texture and history validity are proven.


## Temporal luma model scaffold (2026-11-30)

Added:
- `tools/sgsr_ai_temporal_luma_model.py`: trainable 2x luma graph scaffold with current Y, motion-warped previous Y, and confidence inputs; ONNX export entry point.
- `docs/SGSR_AI_TEMPORAL_LUMA_OPERATOR_MAP.md`: 11-convolution graph mapping, quantization requirements, tile/halo constraints, and validation gates.

This is architecture source only. The graph has no trained weights or INT8 calibration. The current HVX source remains a single pointwise primitive and does not implement the graph's 3x3 convolutions. The model is not wired to the game renderer or GLES shader. No Android64 build or M14 device validation is claimed.
