#!/usr/bin/env python3
"""Fetch and inspect the published FSRCNN-small x2 frozen GraphDef.

This is a provenance/graph-contract checker, not an ONNX exporter or a
Hexagon compiler. TensorFlow is an optional dependency used only to parse
and inspect the frozen graph.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import urllib.request
from collections import Counter
from pathlib import Path

MODEL_URL = (
    "https://raw.githubusercontent.com/Saafke/FSRCNN_Tensorflow/"
    "master/models/FSRCNN-small_x2.pb"
)


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def fetch_model(destination: Path) -> None:
    destination.parent.mkdir(parents=True, exist_ok=True)
    request = urllib.request.Request(
        MODEL_URL, headers={"User-Agent": "BetterVisuals-SGSR-AI-model-check/1.0"}
    )
    with urllib.request.urlopen(request, timeout=60) as response:
        payload = response.read()
    if len(payload) < 1024:
        raise RuntimeError(f"Refusing suspiciously small model payload: {len(payload)} bytes")
    destination.write_bytes(payload)


def inspect_graph(path: Path) -> dict:
    try:
        import tensorflow.compat.v1 as tf
    except ImportError as exc:
        raise RuntimeError(
            "Graph inspection requires tensorflow (use a compatible TF1 GraphDef "
            "reader environment); the model download and SHA-256 can be checked "
            "without TensorFlow."
        ) from exc

    graph_def = tf.GraphDef()
    graph_def.ParseFromString(path.read_bytes())
    graph = tf.Graph()
    with graph.as_default():
        tf.import_graph_def(graph_def, name="")

    ops = Counter(node.op for node in graph_def.node)
    names = {node.name for node in graph_def.node}
    required = ["IteratorGetNext", "NHWC_output"]
    missing = [name for name in required if name not in names]
    if missing:
        raise RuntimeError(f"Expected reference graph tensors not found: {missing}")

    depth_to_space = [
        {
            "name": node.name,
            "block_size": int(node.attr["block_size"].i),
            "data_format": (
                node.attr["data_format"].s.decode("ascii")
                if "data_format" in node.attr
                else "NHWC(default)"
            ),
        }
        for node in graph_def.node
        if node.op == "DepthToSpace"
    ]
    if not any(item["block_size"] == 2 for item in depth_to_space):
        raise RuntimeError(f"Expected DepthToSpace x2; found {depth_to_space}")

    return {
        "node_count": len(graph_def.node),
        "op_counts": dict(sorted(ops.items())),
        "input_tensor": "IteratorGetNext:0",
        "reference_output_tensor": "NHWC_output:0",
        "exported_output_tensor_note": (
            "The upstream exporter also creates NCHW_output; keep NHWC_output "
            "for the GLES NHWC/Luma reference path unless a measured layout "
            "conversion is explicitly added."
        ),
        "depth_to_space": depth_to_space,
    }


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--model", type=Path, default=Path("artifacts/FSRCNN-small_x2.pb")
    )
    parser.add_argument("--download", action="store_true")
    parser.add_argument("--inspect", action="store_true")
    args = parser.parse_args()

    if args.download or not args.model.exists():
        fetch_model(args.model)

    result = {
        "source_url": MODEL_URL,
        "file": str(args.model),
        "size_bytes": args.model.stat().st_size,
        "sha256": sha256_file(args.model),
        "inspection": inspect_graph(args.model) if args.inspect else None,
        "limitations": [
            "Upstream artifact is a frozen TensorFlow GraphDef, not ONNX/TFLite.",
            "This script does not quantize, export, compile HVX, or run on-device.",
            "Do not claim Hexagon execution until the V66 runtime reports DSP execution.",
        ],
    }
    print(json.dumps(result, indent=2, sort_keys=True))


if __name__ == "__main__":
    main()
