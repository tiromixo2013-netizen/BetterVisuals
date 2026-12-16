# SGSR AI — proving Hexagon contributes to the presented image

## Non-negotiable definition

Hexagon contributes to the picture only when the tensor produced by the V66 DSP is consumed as image data by the GLES presentation path. Merely compiling HVX code, running an unrelated DSP benchmark, or reporting a DSP utilization percentage does not satisfy this requirement.

## Required end-to-end data path

1. The game frame is captured as an input luma/chroma or supported tensor representation.
2. The Android CPU submits an inference request to the Qualcomm DSP runtime. CPU work is limited to setup, validation, dispatch, and synchronization.
3. The V66 DSP executes the SGSR-AI graph (not just a standalone arithmetic test) and writes the output tile/tensor into a runtime-owned output allocation.
4. The output allocation is exported/imported through a firmware-supported shared-buffer path. AHardwareBuffer can be imported by EGL as an EGLImage, but Android's generic AHardwareBuffer API does **not** promise that a Qualcomm DSP UDO can directly write that same allocation. That capability must be proven on the exact SM6225 firmware/runtime.
5. GLES binds the imported DSP output as a texture and samples it in the final reconstruction/composition pass.
6. Adreno writes/presents the final frame at the game's native output dimensions.

## Shortest safe implementation route

- First use QAIRT/AI Direct DSP inference with a tiny deterministic test tensor and a DSP UDO.
- Record a DSP-side execution/profile event and a monotonically increasing inference sequence number.
- Export the output using the memory-sharing mechanism actually supported by the target DSP runtime. If direct AHardwareBuffer sharing is unsupported, use an explicit copy into an EGL-importable AHardwareBuffer; document and measure that copy rather than calling it zero-copy.
- Import the buffer using the supported EGL native-buffer path and sample it in a GLES test shader.
- Use a test pattern with a known per-frame sequence code and verify that the texture readback/presented output contains the DSP-generated code. This proves data provenance, not just that both DSP and GPU were active.
- Add a runtime diagnostic record containing: backend selected, DSP graph execution count, DSP output sequence, output allocation identity/format/stride, import success, GLES texture bind success, sampled sequence, and fallback reason.
- If DSP dispatch fails, do not silently run the AI graph on CPU while keeping the SGSR-AI label. Expose the fallback explicitly.

## Required proof gates

| Gate | Pass condition |
|---|---|
| DSP dispatch | Runtime reports DSP/V66 backend selected; CPU backend is not selected |
| Kernel execution | DSP profiler/log confirms the SGSR-AI UDO ran |
| Output provenance | DSP writes a changing known sequence/pattern into its output |
| Buffer handoff | The exact output allocation is imported or copied through a documented supported path |
| GLES consumption | GLES shader samples that output texture and test readback sees the DSP sequence |
| Final image | Presented native-resolution frame changes when DSP output changes |
| No hidden CPU fallback | Diagnostic reports no CPU inference fallback |

All gates must pass on the Samsung SM-M145F / SM6225 firmware before claiming Hexagon contributes to the actual Geometry Dash image.

## Important platform facts

- AHardwareBuffer is designed for sharing memory between hardware components and can be bound to EGL/OpenGL through EGLImage. This is a possible Android-side import mechanism, not proof of DSP interoperability.
- Qualcomm QAIRT documents a DSP V65/V66 UDO path based on Qualcomm AI Direct SDK APIs. The V66 toolchain matrix lists Hexagon SDK 4.1.0 and Hexagon Tools 8.4.06.
- Avoid heap allocation in hot UDO execute functions. Preallocate bounded tile/scratch buffers and reuse them.
- VTCM is useful for bounded working sets, but do not assume the entire frame or model fits there. Tile the inference and keep weights/activations staged with explicit lifetime and synchronization.
- Do not claim the system avoids RAM entirely. The realistic goal is to minimize DRAM traffic using VTCM, L2, vector-register reuse, and bounded tile transfers.

## Current repository status

The current HVX snippets are primitives, not a full model graph. The depthwise implementation still performs scalar tap gathering on the DSP before HVX dot products. No trained weights, complete UDO package, device DSP inference, DSP-to-EGL output handoff, or presented-frame proof is currently present.
