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