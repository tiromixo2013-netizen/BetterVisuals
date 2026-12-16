# SGSR AI Hybrid Model — implementation specification

## Target and division of work

Target: Geometry Dash 2.2081 on Android 15 / Snapdragon 680 (Hexagon 686 V66 + Adreno 610), with a GLES 3.2 presentation path.

- Hexagon V66/HVX: neural inference only, using INT8 UDO kernels after the exact Qualcomm SDK/runtime is pinned and validated.
- Adreno/GLES 3.2: chroma reconstruction, temporal history reprojection/composition, color conversion, and final native-resolution presentation.
- CPU: frame lifecycle, descriptors, buffer ownership/synchronization, and dispatch. No per-frame CPU pixel inference or glReadPixels.

GLES does not execute the Hexagon model. It consumes the DSP-produced luma result through a verified Android buffer bridge. The shader in `docs/snippets/sgsr_ai_gles_temporal_composite.frag` is a GLES 3.0+ consumer/reference pass, not the neural network itself.

## Model graph candidate

Start from a tile-adapted QuickSRNet-Small architecture, but do not treat the stock RGB model as a ready-made one-channel temporal model.

Proposed graph:
1. Input luma Y (one channel, normalized according to the model's calibration).
2. Shallow feature stem.
3. QuickSRNet-style efficient residual feature blocks.
4. Optional temporal feature injection: previous-frame luma features warped by a motion field, gated by confidence/occlusion.
5. Reconstruction head producing the target-resolution luma plane.
6. Quantized INT8 activations/weights with explicit per-layer scales and zero points; INT32 accumulation and calibrated requantization.

This requires training or fine-tuning and representative calibration data. A model file/weights do not exist in this repository yet. The existing HVX pointwise primitive is only a kernel prototype; it is not a complete implementation of the graph.

## Motion-vector contract

The temporal branch must consume a real, documented motion field:
- XY displacement in normalized texture coordinates, current-to-previous convention.
- A separate confidence/validity signal.
- Explicit invalidation on camera/scene discontinuity, resize, context loss, atlas reordering, or missing previous frame.
- Disocclusion and inconsistent motion must reject history.

Current repository status: per-sprite CPU corner-position history only. No GPU velocity texture/MRT capture is implemented; capture is disabled by default. Therefore temporal input must remain disabled until the GPU motion path is implemented and validated. Never reinterpret the existing CPU history as a motion texture.

## Luma/chroma contract

- DSP output: high-resolution luma Y in a documented normalized format.
- GLES input: current-frame chroma UV at source resolution (bilinear sampling is acceptable as a first baseline).
- GLES reconstructs RGB using a documented color matrix/range. The first shader uses BT.709 limited/full-range assumptions only as an explicit integration parameter to be finalized against the game's capture format.
- The one-channel model reduces network channel work, but the total pipeline saving is not assumed to be 66%; conversion, chroma, memory movement, and temporal fusion still cost time.

## Tile and memory contract

- Tile dimensions and halo are selected from measured VTCM availability, model receptive field, and UDO scratch requirements; 64x64 is a test candidate, not a fixed truth.
- Double-buffered tile input/output may overlap DMA and HVX only where the pinned SDK/runtime supports it.
- VTCM/L2 are working-set reuse, not a replacement for external memory. No zero-RAM or zero-stall claim.
- Buffer lifetime and fences must be explicit across DSP and GLES. Do not assume coherent caches or automatic texture import.

## GLES consumer

The reference fragment shader:
- consumes DSP luma and current chroma;
- optionally reprojects previous luma using a real motion texture;
- rejects history by confidence and luma disagreement;
- hard-disables temporal accumulation when motion/history validity is false;
- writes one final RGB frame at the native output dimensions.

It is not wired into the game's renderer yet. A renderer owner must create/import textures, set uniforms, validate framebuffer formats, preserve GL state, and connect the output to the actual presentation hook.

## Required gates before claiming a working SGSR AI

1. Pin and build the exact V66 SDK/UDO runtime for the M14 firmware.
2. Train/fine-tune and export the one-channel temporal model; record model hash and quantization manifest.
3. Implement all graph operators on V66/HVX; compare each layer to a scalar/reference implementation.
4. Prove DSP execution with DSP-side profiling; no silent CPU fallback.
5. Implement and validate the real motion-vector GPU path and confidence/occlusion handling.
6. Prove synchronized DSP-to-GLES buffer handoff on Android 15 / SM6225.
7. Wire the GLES consumer into the actual render/presentation path.
8. Test numerical correctness, ghosting, image quality, latency, memory traffic, power, thermals, and context loss on the M14.

## Status

This specification and the standalone GLES reference shader are source artifacts only. No trained model weights, full HVX UDO, GPU motion-vector texture, DSP/GLES bridge, renderer wiring, build, or device test is claimed.
