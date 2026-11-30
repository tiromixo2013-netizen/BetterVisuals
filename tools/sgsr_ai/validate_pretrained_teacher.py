#!/usr/bin/env python3
"""Fetch and validate the public Qualcomm QuickSRNetSmall teacher artifact.

Parallel CI lane: this file is intentionally independent from HVX/GLES/Android jobs.

This artifact is a provenance-checked pretrained *teacher candidate*, not the
SGSR-AI temporal-luma x2 student. Never load it as if its tensors matched the
SGSRAITemporalLuma state_dict.
"""
from __future__ import annotations

import hashlib
import json
import pathlib
import urllib.request
import zipfile

URL = (
    "https://huggingface.co/qualcomm/QuickSRNetSmall/resolve/"
    "977fb3092a065d512cd587c210cc1341b28b7161/QuickSRNetSmall.onnx"
)
EXPECTED_SHA256 = "7426931d082aa7812c4e5bea4d675bd23c86dc1944191f62a12e508249440006"
OUT = pathlib.Path("build/sgsr-ai-pretrained-teacher")
MODEL = OUT / "QuickSRNetSmall.onnx"


def main() -> None:
    OUT.mkdir(parents=True, exist_ok=True)
    request = urllib.request.Request(URL, headers={"User-Agent": "BetterVisuals-SGSR-AI-CI"})
    with urllib.request.urlopen(request, timeout=90) as response, MODEL.open("wb") as target:
        target.write(response.read())

    digest = hashlib.sha256(MODEL.read_bytes()).hexdigest()
    if digest != EXPECTED_SHA256:
        raise SystemExit(f"SHA256 mismatch: got {digest}, expected {EXPECTED_SHA256}")

    try:
        import onnx
    except ImportError as exc:
        raise SystemExit("Install onnx to validate model graph metadata") from exc

    model = onnx.load(str(MODEL), load_external_data=True)
    onnx.checker.check_model(model)
    graph = model.graph
    inputs = []
    outputs = []
    for value in graph.input:
        dims = []
        for dim in value.type.tensor_type.shape.dim:
            dims.append(dim.dim_value if dim.dim_value else dim.dim_param or None)
        inputs.append({"name": value.name, "shape": dims})
    for value in graph.output:
        dims = []
        for dim in value.type.tensor_type.shape.dim:
            dims.append(dim.dim_value if dim.dim_value else dim.dim_param or None)
        outputs.append({"name": value.name, "shape": dims})

    manifest = {
        "artifact": "Qualcomm QuickSRNetSmall ONNX",
        "source": URL,
        "license": "BSD-3-Clause (model card)",
        "sha256": digest,
        "bytes": MODEL.stat().st_size,
        "inputs": inputs,
        "outputs": outputs,
        "role": "pretrained spatial teacher candidate only",
        "not_sgsr_ai_student": True,
        "compatibility_warning": (
            "This is the published QuickSRNetSmall 3x model. It is not the "
            "SGSR-AI temporal Y-only x2 graph and its weights must not be "
            "loaded into SGSRAITemporalLuma without an explicit compatible "
            "architecture mapping and fine-tuning."
        ),
    }
    (OUT / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    print(json.dumps(manifest, indent=2))


if __name__ == "__main__":
    main()
