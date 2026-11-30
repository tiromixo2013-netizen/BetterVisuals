#!/usr/bin/env python3
"""Static QDQ INT8 calibration for the exported FSRCNN-small x2 ONNX model.

Calibration images are RGB files. Their Y plane is extracted using the
BT.601 YCbCr transform and normalized to float32 [0,1], matching the model's
single-channel luminance input contract. This produces a portable ONNX QDQ
candidate; it does NOT prove Qualcomm QNN/Hexagon V66 compatibility.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path

import numpy as np
from PIL import Image
import cv2


class LumaCalibrationReader:
    def __init__(self, image_paths: list[Path], input_name: str):
        self.input_name = input_name
        self.samples: list[np.ndarray] = []
        for path in image_paths:
            with Image.open(path) as image:
                rgb = np.asarray(image.convert("RGB"), dtype=np.uint8)
            # Match the pretrained upstream's OpenCV BGR->YCrCb preprocessing.
            bgr = cv2.cvtColor(rgb, cv2.COLOR_RGB2BGR)
            y = cv2.cvtColor(bgr, cv2.COLOR_BGR2YCrCb)[..., 0]
            if y.ndim != 2 or min(y.shape) < 8:
                continue
            self.samples.append((y.astype(np.float32) / 255.0)[None, ..., None])
        if not self.samples:
            raise RuntimeError("No usable calibration images (need images at least 8x8)")
        self._index = 0

    def get_next(self):
        if self._index >= len(self.samples):
            return None
        sample = self.samples[self._index]
        self._index += 1
        return {self.input_name: sample}

    def rewind(self):
        self._index = 0


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--model", type=Path, required=True, help="FP32 ONNX model")
    parser.add_argument("--images", type=Path, required=True, help="Folder of representative game frames")
    parser.add_argument("--output", type=Path, default=Path("build/sgsr-ai/FSRCNN-small-x2-int8.onnx"))
    parser.add_argument("--max-mean-abs-error", type=float, default=0.025)
    parser.add_argument("--max-absolute-error", type=float, default=0.25)
    args = parser.parse_args()

    import onnx
    import onnxruntime as ort
    from onnxruntime.quantization import (
        CalibrationMethod,
        QuantFormat,
        QuantType,
        quantize_static,
    )

    paths = sorted(
        p for p in args.images.rglob("*")
        if p.suffix.lower() in {".png", ".jpg", ".jpeg", ".bmp", ".webp"}
    )
    if len(paths) < 8:
        raise RuntimeError(f"Need at least 8 representative frames; found {len(paths)}")

    fp32 = ort.InferenceSession(str(args.model), providers=["CPUExecutionProvider"])
    if len(fp32.get_inputs()) != 1 or len(fp32.get_outputs()) != 1:
        raise RuntimeError("Expected one luminance input and one luminance output")
    input_meta = fp32.get_inputs()[0]
    output_meta = fp32.get_outputs()[0]
    if len(input_meta.shape) != 4 or len(output_meta.shape) != 4:
        raise RuntimeError(
            f"Expected rank-4 NHWC tensors; input={input_meta.shape}, output={output_meta.shape}"
        )
    if input_meta.shape[-1] not in (1, "1", None):
        raise RuntimeError(f"Expected single-channel luma input, got {input_meta.shape}")
    if output_meta.shape[-1] not in (1, "1", None):
        raise RuntimeError(f"Expected single-channel luma output, got {output_meta.shape}")
    input_name = input_meta.name
    output_name = output_meta.name

    reader = LumaCalibrationReader(paths, input_name)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    quantize_static(
        model_input=str(args.model),
        model_output=str(args.output),
        calibration_data_reader=reader,
        quant_format=QuantFormat.QDQ,
        activation_type=QuantType.QUInt8,
        weight_type=QuantType.QInt8,
        calibrate_method=CalibrationMethod.MinMax,
        per_channel=True,
        reduce_range=False,
    )
    onnx.checker.check_model(onnx.load(str(args.output)))

    int8 = ort.InferenceSession(str(args.output), providers=["CPUExecutionProvider"])
    # Rewind and compare a bounded but representative subset against FP32.
    chosen = reader.samples[: min(32, len(reader.samples))]
    max_abs = 0.0
    sum_abs = 0.0
    count = 0
    max_rel = 0.0
    for sample in chosen:
        reference = fp32.run([output_name], {input_name: sample})[0]
        quantized = int8.run([int8.get_outputs()[0].name],
                             {int8.get_inputs()[0].name: sample})[0]
        expected_shape = (sample.shape[0], sample.shape[1] * 2, sample.shape[2] * 2, 1)
        if reference.shape != expected_shape:
            raise RuntimeError(
                f"FP32 model violated x2 NHWC contract: expected={expected_shape}, got={reference.shape}"
            )
        if reference.shape != quantized.shape:
            raise RuntimeError(
                f"INT8 output shape mismatch: FP32={reference.shape}, INT8={quantized.shape}"
            )
        delta = np.abs(reference.astype(np.float32) - quantized.astype(np.float32))
        max_abs = max(max_abs, float(delta.max()))
        sum_abs += float(delta.sum())
        count += int(delta.size)
        max_rel = max(max_rel, float((delta / np.maximum(np.abs(reference), 1e-4)).max()))

    mean_abs = sum_abs / max(count, 1)
    def file_sha256(path: Path) -> str:
        digest = hashlib.sha256()
        with path.open("rb") as stream:
            for chunk in iter(lambda: stream.read(1024 * 1024), b""):
                digest.update(chunk)
        return digest.hexdigest()

    report = {
        "fp32_model": str(args.model),
        "fp32_model_sha256": file_sha256(args.model),
        "calibration_image_manifest": [
            {"path": str(path), "sha256": file_sha256(path)} for path in paths
        ],
        "int8_qdq_model": str(args.output),
        "calibration_images_found": len(paths),
        "calibration_samples_used": len(reader.samples),
        "parity_samples_compared": len(chosen),
        "max_absolute_error": max_abs,
        "mean_absolute_error": mean_abs,
        "max_relative_error_clamped": max_rel,
        "limits": {
            "max_mean_absolute_error": args.max_mean_abs_error,
            "max_absolute_error": args.max_absolute_error,
        },
        "quality_gate_passed": (
            mean_abs <= args.max_mean_abs_error and max_abs <= args.max_absolute_error
        ),
        "backend_status": "portable ONNX Runtime CPU validation only; no Hexagon execution",
        "notes": [
            "Calibration should use frames from the target game's actual render content and resolutions.",
            "OpenCV BGR->YCrCb luma preprocessing matches the upstream FSRCNN training/inference convention; verify game capture color range before deployment.",
            "QDQ output is not a Qualcomm QNN context binary or Hexagon UDO.",
            "No temporal motion estimation or history is part of this spatial model.",
        ],
    }
    report_path = args.output.with_suffix(".calibration-report.json")
    report_path.write_text(json.dumps(report, indent=2, sort_keys=True) + "\n")
    print(json.dumps(report, indent=2, sort_keys=True))
    if not report["quality_gate_passed"]:
        raise SystemExit("INT8 quality gate failed; do not promote this quantized model")


if __name__ == "__main__":
    main()
