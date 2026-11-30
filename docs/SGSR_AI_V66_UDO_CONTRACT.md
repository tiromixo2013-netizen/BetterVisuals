# SGSR AI — V66 UDO kernel contract

## Purpose
This contract defines the boundary between the SGSR AI model and a Qualcomm Hexagon V66 UDO. It does not claim that a UDO package has been built or registered.

## Kernel primitive
Source: `docs/snippets/sgsr_ai_hvx_pw4_v66.c`.
- Operation: one INT8 pointwise-convolution output channel.
- Activation input: unsigned INT8.
- Weights: signed INT8, four packed weights per 32-bit scalar.
- Accumulator: signed INT32 with INT32 bias.
- Reduction: four input channels per `vrmpy` operation.
- Pixel block: 32 pixels per 128-byte HVX vector.
- Channel-group input layout: `[input_group][tile_pixel][4]`.
- Output layout: `[tile_pixel]` INT32 accumulators.
- Tile pixel count: multiple of 32; edge padding must use the model's quantized zero point.

### Four-output reuse kernel

Source: `docs/snippets/sgsr_ai_hvx_pw4x4_v66.c`.
- Computes four output channels for each 32-pixel vector block.
- Loads each activation vector once per input-group iteration, then reuses it across four independent INT32 accumulators.
- Weights are laid out as `[output_channel][input_group]`; outputs as `[output_channel][tile_pixel]`.
- This reduces repeated activation-vector loads compared with invoking the one-output primitive four times, subject to compiler scheduling and measured memory behavior.
- It is still pointwise convolution only; it does not implement spatial 3x3/5x5 filters, depthwise convolution, requantization, residual fusion, or a model graph.

The build harness `tools/sgsr_ai/build_v66_pw4.sh` compiles both primitives as V66 HVX object files after running the host arithmetic oracle. Run `bash -n tools/sgsr_ai/build_v66_pw4.sh` to validate shell syntax. A successful object build is not equivalent to a UDO package or runtime dispatch.

## UDO operation interface requirements
The eventual UDO must expose tensor metadata and validate:
- input tensor type, dimensions, strides, quantization scale and zero point;
- weight tensor type, dimensions, per-tensor/per-channel quantization and packed layout;
- bias type and scale;
- output tensor type, scale, zero point, dimensions and saturation rules;
- tile dimensions, border halo and scratch-buffer requirements.

## Model mapping
QuickSRNet-Small cannot be represented by this single-output-channel primitive alone. The full graph needs kernels for every convolution layer, bias, activation, residual addition, and the model's final pixel rearrangement. Each layer must preserve its exact trained quantization parameters. Any operator not implemented on HVX must be explicitly reported; it must not silently fall back to CPU while claiming DSP acceleration.

## Runtime and memory
- UDO execution must be dispatched to the V66 DSP runtime and verified with DSP-side profiling/log evidence.
- Use VTCM only for bounded tile/scratch working sets that fit the target's available allocation; use L2/vector-register reuse where supported.
- Keep input/output buffers alive until DSP completion and use the platform's supported synchronization contract.
- Do not assume DSP, CPU and Adreno share a directly coherent cache or that a DSP buffer is automatically a GLES texture.

## GLES 3.2 handoff
The Android integration layer must prove one supported buffer handoff on the target firmware. The GLES consumer uses only GLES 3.2 vertex/fragment shaders and FBOs; no Vulkan API or GLES compute shader is required. The final presented dimensions must equal the game's native output dimensions.


## Qualcomm SDK compatibility gate (must be resolved before UDO scaffolding)
Qualcomm's published documentation shows release-dependent V66 toolchains:
- The Neural Processing SDK UDO compilation guide describes DSP UDO builds for V65/V66 with Hexagon-SDK 3.5.x and the matching Hexagon tools.
- The newer QAIRT Linux setup table lists DSP V66 with Hexagon SDK 4.1.0 and notes that the SDK tools are not pre-packaged.
- The newer QAIRT page also describes the V65/V66 UDO execution path through Qualcomm AI Direct SDK.

These instructions belong to different SDK release lines. Do not mix their headers, generated templates, registration APIs, or tool versions. Before generating package source, pin the exact runtime shipped/available for the target SM6225 firmware, download its matching SDK, and confirm that its V66 DSP UDO sample builds. The existence of a V66/HVX intrinsic alone does not establish that the current Android image exposes a usable UDO runtime.

References:
- https://docs.qualcomm.com/nav/home/compiling_udo_package.html?product=924033590759186372
- https://docs.qualcomm.com/bundle/publicresource/topics/80-63442-10/linux_setup.html
- https://docs.qualcomm.com/nav/home/udo_overview.html?product=924033590759186372

## Required validation
1. Run the host-side layout/arithmetic oracle: `cc -std=c11 -O2 -Wall -Wextra -Werror docs/snippets/sgsr_ai_pw4_reference_test.c -o sgsr_ai_ref_test && ./sgsr_ai_ref_test`. This checks boundary values and deterministic randomized tensors; it does not test HVX.
2. Build the UDO DSP library for the exact V66 target using the matching Qualcomm SDK/toolchain.
3. Run a DSP micro-test comparing each output accumulator against the host scalar reference.
4. Validate the full layer quantization against a trusted reference implementation.
5. Profile to prove the convolution executes on HVX, not ARM CPU.
6. Validate buffer synchronization and GLES consumption on Android 15 / SM6225.
7. Measure end-to-end latency, memory traffic, power and thermals before enabling the setting by default.

## Status
Two kernel source prototypes (one-output and four-output activation-reuse pointwise), a host-side reference test, and `tools/sgsr_ai/build_v66_pw4.sh` build harness now exist. The four-output kernel reuses each loaded activation vector across four output-channel accumulators. The original single-output host reference passed its boundary and deterministic-random cases. The new four-output host layout oracle also passed (4 outputs × 64 pixels × 3 input groups) under `cc -std=c11 -O2 -Wall -Wextra -Werror`. The build harness shell syntax passed `bash -n`. The Qualcomm V66 compiler was not available here, so no HVX object was built. UDO wrapper, registration package, DSP numerical test, GLES buffer import, and device measurements remain unimplemented. The script targets the QAIRT-documented V66 DSP toolchain (Hexagon SDK 4.1.0 + Hexagon Tools 8.4.06); it intentionally stops rather than silently compiling for ARM when those tools are absent.