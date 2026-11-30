# SGSR-AI luma x2 training pipeline

## Reproducible trainer

`tools/sgsr_ai/train_sgsr_ai_temporal_luma.py` trains the repository's
`SGSRAITemporalLuma` student from a folder of high-resolution RGB images.
It creates random high-resolution crops, converts them to full-range BT.709
luma, synthesizes a 2x bicubic low-resolution input, and optimizes the model
against the high-resolution luma target with L1 plus a small edge loss.

Example (after placing a suitable HR training set such as DIV2K train HR in
`data/div2k/DIV2K_train_HR`):

```bash
python -m pip install torch pillow numpy onnx
python tools/sgsr_ai/train_sgsr_ai_temporal_luma.py \
  --dataset data/div2k/DIV2K_train_HR \
  --output-dir build/sgsr-ai-trained \
  --steps 20000 --batch-size 16 --patch 96
```

Outputs:
- `sgsr_ai_luma_x2_fp32.pt`: trained PyTorch checkpoint.
- `sgsr_ai_luma_x2_fp32.onnx`: exported FP32 graph.
- `manifest.json`: architecture/training metadata and SHA256 hashes.

## Important scope limits

This trainer deliberately sets `warped_previous_y=current_y` and
`motion_confidence=0`. It trains a spatial luma x2 student only; it does not
invent optical flow, temporal training pairs, or claim temporal quality.
Real temporal training requires paired game frames and validated dense
current-to-previous motion plus occlusion/confidence labels.

The trainer does NOT emit calibrated INT8 weights, a Qualcomm QNN/AI Direct
UDO, or a V66 executable. FP32 ONNX is an intermediate training artifact.
INT8 calibration/export must use representative game captures and the exact
pinned Qualcomm toolchain/runtime. Per-layer scales, zero-points, accumulators,
and numerical tolerances must be recorded and tested against the host oracle.

## Current truth

A training pipeline is now checked into the feature branch, but no dataset was
provided or trained checkpoint produced by this change. No production weights,
V66 inference, DSP-to-GLES handoff, or on-device presentation is claimed.
