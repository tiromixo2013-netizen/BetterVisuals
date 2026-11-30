# SGSR AI temporal-luma graph: operator and quantization plan

This file maps `tools/sgsr_ai_temporal_luma_model.py` to a future Hexagon V66 UDO.
It is an implementation plan, not evidence of a compiled DSP graph.

## Fixed first graph

Input tensors (NCHW in the PyTorch training/export scaffold):
- current_y: FP32 during training; calibrated INT8 at inference.
- warped_previous_y: same shape/range as current_y, already motion-compensated by a trusted motion path.
- motion_confidence: [0,1], zero for invalid, occluded, disoccluded, or missing history.

Output:
- upscaled_y: 2x width and height, native final presentation dimensions after the game's selected render scale is accounted for.

Graph:
1. Temporal blend: current + confidence * (warped_previous - current)
2. Concatenate current, temporal blend, confidence (3 channels)
3. Stem Conv 3x3, 3 -> 24 + ReLU
4. Four residual blocks; each has Conv 3x3 24 -> 24 + ReLU, Conv 3x3 24 -> 24, residual add
5. Feature fuse Conv 3x3 24 -> 24 + residual add
6. Reconstruction Conv 3x3 24 -> 4
7. PixelShuffle x2
8. Bilinear current-Y baseline x2 + predicted residual; clamp

Total: 11 convolution layers, 10 residual/feature additions plus the temporal blend, and one PixelShuffle. The exported ONNX graph is not yet quantized.

## V66 mapping

- Implement each convolution as INT8 activation x INT8 weights -> INT32 accumulation, then calibrated requantization and ReLU where specified.
- The current `sgsr_ai_pw4_v66.c` is only a pointwise dot-product primitive. It is not a complete 3x3 convolution.
- A 3x3 implementation needs a V66-side halo-aware patch gather/im2col or a direct 9-tap kernel. Do not move im2col to the ARM CPU per frame.
- Residual adds need scale alignment and saturating requantized addition.
- Temporal blend and confidence gating need calibrated fixed-point kernels; do not silently fall back to float CPU code.
- PixelShuffle is a deterministic channel rearrangement. It still needs an implemented DSP-side layout kernel or an explicitly measured GLES alternative.
- Per-layer scales, zero-points, bias scales, activation ranges, and saturation rules must come from representative calibration and be stored with the model hash.

## Tile execution

- Begin with a small tile candidate and halo of one input pixel for each 3x3 layer; effective receptive field grows across sequential layers, so halo must be derived from the full graph, not guessed as one pixel for the whole network.
- Keep intermediate feature tiles in VTCM only if the measured allocation fits. Otherwise use bounded L2-backed scratch and report the transfers.
- Double buffering is enabled only after the exact SDK's DMA API and synchronization semantics are verified.
- No claim of zero RAM access, zero stalls, or 100% HVX occupancy.

## Model training/export gates

1. Train or fine-tune with paired low-resolution/high-resolution game captures and motion-warped previous frames.
2. Include invalid-history, camera-cut, occlusion, transparency, and fast-motion samples.
3. Calibrate INT8 with representative data; compare per-layer and end-to-end output against FP32.
4. Export ONNX and preserve a manifest of tensor layouts, scales, zero-points, graph hash, and dataset provenance.
5. Validate image quality and temporal stability before DSP integration.

## Host-side contract tests

Run from the repository root:
```sh
python -m unittest tests.test_sgsr_ai_temporal_luma
```

The tests check the 2x output shape/range, strict independence from previous-frame input when confidence is zero, rejection of unsupported scale factors, and finite training gradients. They do not validate image quality, ONNX export, quantization, HVX execution, or Android integration.

## Status

Architecture scaffold and host-side test source added. Tests have not yet been executed in this workflow. No training dataset, trained weights, ONNX artifact, INT8 calibration, full 3x3 HVX kernels, V66 UDO package, or Android runtime integration is included yet.
