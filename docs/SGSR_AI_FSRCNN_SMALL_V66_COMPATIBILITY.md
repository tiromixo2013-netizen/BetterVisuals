# SGSR AI — FSRCNN-Small x2 pretrained model compatibility

Status: candidate selected for conversion/profiling; **not integrated and not yet validated on SM6225**.

## Selected source artifact

- Repository: https://github.com/Saafke/FSRCNN_Tensorflow
- Artifact: `models/FSRCNN-small_x2.pb`
- Published file size: 9,595 bytes.
- The repository README states that the x2/x3/x4 models were trained on T91 and fine-tuned on General100.
- The source model is single-channel (luminance) and uses x2 sub-pixel reconstruction.
- Small architecture parameters: d=32, s=5, m=1.
- Source README says FSRCNN-small trades some quality for speed.

Do not silently substitute the full FSRCNN x2 model or another repository's checkpoint: tensor names, layer shapes, padding, PReLU parameters and output conventions can differ.

## Graph contract to preserve

1. Input: one-channel normalized luminance, NHWC.
2. Feature extraction: Conv2D 5x5, 1 -> 32, SAME; bias; channel-wise PReLU.
3. Shrinking: Conv2D 1x1, 32 -> 5; bias; PReLU.
4. Mapping: Conv2D 3x3, 5 -> 5, one mapping layer; bias; PReLU.
5. Expanding: Conv2D 1x1, 5 -> 32; bias; PReLU.
6. Reconstruction: Conv2D 1x1, 32 -> 4; bias.
7. Pixel shuffle / DepthToSpace, block size 2.
8. Output: one-channel luminance at exactly 2x width and height.

The exact padding and tensor ordering must be taken from the frozen graph, not guessed from this summary. Verify borders and output range against the original TensorFlow/OpenCV reference before conversion is accepted.

## HVX / Hexagon mapping assessment

| Operation | Proposed implementation | Assessment |
|---|---|---|
| Conv2D 5x5 / 3x3 / 1x1 | INT8 HVX convolution kernels | Candidate; validate layouts, padding and accumulation |
| Bias | folded into quantized convolution where legal | Candidate |
| PReLU | rewrite as Relu(x) - alpha * Relu(-x), or a verified quantized equivalent | Do not assume a native Hexagon PReLU op |
| DepthToSpace x2 | GLES shader or verified DSP op | Prefer GLES for final rearrangement if DSP delegate lacks it |
| Quantize/dequantize | calibrated fixed-point boundaries | Must validate saturation and scale/zero-point |

A public TensorFlow Lite Hexagon delegate operator list includes Conv2D, DepthToSpace, Mul, Add, Sub, Neg, Relu and Quantize, with constraints. That list is evidence of operator-family precedent only; it does **not** prove that the exact Qualcomm AI Direct SDK/runtime on the SM6225 accepts this graph or that this model will execute on V66 HVX.

## Required conversion and acceptance gates

1. Freeze the exact PB artifact and record SHA-256, graph input/output names, shapes, ops and tensor layouts.
2. Run reference inference on fixed luminance test images and save outputs.
3. Convert to TFLite/ONNX only through a reproducible exporter; compare FP32 output against the frozen PB.
4. Rewrite PReLU only if needed and compare numerically against original.
5. Perform representative calibration using game-like luminance frames; produce INT8 weights/activations with recorded scales and zero-points.
6. Compare INT8 output against FP32 (PSNR/SSIM and max/mean absolute error); reject quantization if artifacts exceed the agreed threshold.
7. Compile and execute using the actual V66-capable Qualcomm runtime/toolchain. Record backend identity and DSP execution counters; reject silent CPU fallback.
8. Transfer the resulting luminance buffer into the GLES renderer, verify format/stride/synchronization and compare the presented image against the reference.
9. Benchmark latency, CPU time, DSP time, memory traffic and end-to-end frame time on SM6225.

## Explicit non-claims

- This is a spatial single-frame SR model. It has no optical flow, motion vectors, temporal history or temporal confidence input.
- It does not implement the temporal branch of SGSR AI.
- The published PB file is not an INT8 Hexagon UDO.
- No V66 binary, QNN/AI Direct package, DSP-to-EGL zero-copy path or device benchmark is included here.
- BetterVisuals remains GLES-only for rendering and presentation. A DSP backend, if proven, is inference only; output returns to GLES.
- No Vulkan renderer or Vulkan compute path is introduced.

## References

- FSRCNN-TensorFlow pretrained models and training notes: https://github.com/Saafke/FSRCNN_Tensorflow
- FSRCNN source graph implementation: https://github.com/Saafke/FSRCNN_Tensorflow/blob/master/fsrcnn.py
- TensorFlow Lite Hexagon delegate operator coverage (reference only): https://android.googlesource.com/platform/external/tensorflow/+/fefc192ea12/tensorflow/lite/delegates/hexagon


## Frozen-graph details verified from upstream source

The upstream inference code feeds the luminance tensor through `IteratorGetNext:0` and reads `NHWC_output:0`. It converts the input Y plane to float32 in [0,1], and later clamps the predicted Y plane to [0,255] before recombining it with bicubic-resized Cr/Cb. Preserve this preprocessing/postprocessing for reference comparisons; do not feed raw 8-bit values to the graph.

The upstream exporter names `NCHW_output` as its optimized graph output, while the reference inference helper reads `NHWC_output`. For the GLES path, keep NHWC as the canonical reference layout and add an explicit measured layout conversion only if the selected runtime requires NCHW.

The upstream model code confirms the small configuration (d=32, s=5, m=1), five convolution stages total, channel-wise learned PReLU after the first four stages, and a final 4-channel convolution followed by DepthToSpace x2 and output bias. Do not describe the network as an 11-convolution model.

A reproducible fetch/hash/GraphDef inspection helper is now available at `tools/sgsr_ai/inspect_fsrcnn_small_x2.py`. Run:

```sh
python tools/sgsr_ai/inspect_fsrcnn_small_x2.py --download --inspect
```

It records the exact downloaded SHA-256 and inspects op counts and DepthToSpace configuration. TensorFlow is required only for graph inspection. The helper does not export ONNX/TFLite, quantize, build a UDO, or claim DSP execution.


## Reproducible ONNX export and INT8 calibration tools

- `tools/sgsr_ai/export_fsrcnn_small_x2_onnx.py` converts the frozen GraphDef to FP32 ONNX using the upstream NHWC luminance endpoints and can require TensorFlow-vs-ONNX numerical parity on a fixed non-square input.
- `tools/sgsr_ai/quantize_fsrcnn_small_x2_int8.py` creates a static QDQ INT8 candidate from representative RGB game-frame images. It extracts BT.601 YCbCr luma, calibrates activations with MinMax, uses per-channel signed INT8 weights and unsigned INT8 activations, then compares the quantized ONNX output against FP32.
- The INT8 script rejects fewer than eight usable calibration frames and fails its quality gate when either mean or maximum absolute error exceeds the configured thresholds. Those default thresholds are initial engineering gates, not a claim of perceptual equivalence; inspect visual output and tune them using representative game captures.
- Example after FP32 ONNX parity succeeds:

```sh
python tools/sgsr_ai/quantize_fsrcnn_small_x2_int8.py \
  --model build/sgsr-ai/FSRCNN-small-x2.onnx \
  --images /path/to/game-frame-calibration-set \
  --output build/sgsr-ai/FSRCNN-small-x2-int8.onnx
```

The QDQ model is only a portable quantized ONNX artifact. It is not a QNN context binary, Hexagon UDO, or proof that the model runs on V66. Promotion to a device backend still requires the Qualcomm SDK/runtime compiler, successful V66 execution without CPU fallback, and end-to-end output validation through GLES.


### INT8 calibration preprocessing is pinned to the pretrained source

The upstream FSRCNN repository's `data_utils.py` and `run.py` convert BGR
images with OpenCV `COLOR_BGR2YCrCb` and divide the Y plane by 255. The
calibration reader now mirrors that exact operation (RGB file decode, RGB to
BGR, OpenCV BGR-to-YCrCb, Y/255) rather than using a generic grayscale or
BT.709 conversion. This is important because the pretrained weights were
learned against the upstream luminance convention.

The host CI installs pinned `opencv-python-headless==4.10.0.84` and tests the
reader's NHWC shape, float32 range, BT.601 red-luma sanity value, and rewind
behavior. These are preprocessing contract tests only; they do not replace
calibration on representative game frames or the FP32-vs-INT8 model quality
gate.
