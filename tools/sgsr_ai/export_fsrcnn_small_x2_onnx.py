#!/usr/bin/env python3
"""Convert the pinned FSRCNN-small x2 GraphDef to ONNX and verify parity.

Requires a TensorFlow/tf2onnx-compatible Python environment and onnxruntime.
This tool deliberately exports the original NHWC luminance output. It does
not quantize the model or compile/run Hexagon code.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path

INPUT_NAME = "IteratorGetNext:0"
OUTPUT_NAME = "NHWC_output:0"


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--model", type=Path, required=True)
    parser.add_argument("--output", type=Path, default=Path("build/sgsr-ai/FSRCNN-small-x2.onnx"))
    parser.add_argument("--parity", action="store_true",
                        help="Run deterministic TensorFlow-vs-ONNX numerical parity")
    parser.add_argument("--atol", type=float, default=2e-5)
    parser.add_argument("--rtol", type=float, default=2e-4)
    args = parser.parse_args()

    import numpy as np
    import onnx
    import tensorflow.compat.v1 as tf
    import tf2onnx

    tf.disable_eager_execution()
    graph_def = tf.GraphDef()
    graph_def.ParseFromString(args.model.read_bytes())

    graph = tf.Graph()
    with graph.as_default():
        tf.import_graph_def(graph_def, name="")

    # Confirm the exact upstream reference endpoints before conversion.
    input_tensor = graph.get_tensor_by_name(INPUT_NAME)
    output_tensor = graph.get_tensor_by_name(OUTPUT_NAME)
    if input_tensor.dtype != tf.float32 or output_tensor.dtype != tf.float32:
        raise RuntimeError("Expected float32 input and output in the upstream graph")

    args.output.parent.mkdir(parents=True, exist_ok=True)
    model_proto, _ = tf2onnx.convert.from_graph_def(
        graph_def,
        input_names=[INPUT_NAME],
        output_names=[OUTPUT_NAME],
        # The upstream PB was frozen from a Dataset Iterator and leaves the
        # iterator output shape unknown. tf2onnx otherwise re-imports it as a
        # scalar, causing Conv2D rank errors. Constrain batch/channel while
        # preserving dynamic spatial dimensions for GLES frame sizes.
        shape_override={INPUT_NAME: [1, None, None, 1]},
        opset=13,
        output_path=str(args.output),
    )
    onnx.checker.check_model(model_proto)

    input_shapes = [
        {"name": item.name, "shape": [d.dim_value if d.dim_value else None
                                      for d in item.type.tensor_type.shape.dim]}
        for item in model_proto.graph.input
    ]
    output_shapes = [
        {"name": item.name, "shape": [d.dim_value if d.dim_value else None
                                      for d in item.type.tensor_type.shape.dim]}
        for item in model_proto.graph.output
    ]

    report = {
        "source_graphdef": str(args.model),
        "source_sha256": sha256(args.model),
        "onnx": str(args.output),
        "onnx_sha256": sha256(args.output),
        "opset": 13,
        "inputs": input_shapes,
        "outputs": output_shapes,
        "op_counts": {},
        "parity": None,
        "limitations": [
            "FP32 export only; no INT8 calibration or quantization.",
            "No Hexagon V66 compilation or device execution.",
            "No temporal motion estimation/history is added by this spatial model.",
        ],
    }
    from collections import Counter
    report["op_counts"] = dict(sorted(Counter(n.op_type for n in model_proto.graph.node).items()))

    if args.parity:
        import onnxruntime as ort

        # Fixed, non-square input catches accidental width/height or layout swaps.
        rng = np.random.default_rng(20261130)
        sample = rng.random((1, 13, 19, 1), dtype=np.float32)
        with tf.Session(graph=graph) as session:
            reference = session.run(output_tensor, feed_dict={input_tensor: sample})

        runtime = ort.InferenceSession(str(args.output), providers=["CPUExecutionProvider"])
        onnx_input = runtime.get_inputs()[0].name
        onnx_output = runtime.get_outputs()[0].name
        converted = runtime.run([onnx_output], {onnx_input: sample})[0]

        if reference.shape != converted.shape:
            raise RuntimeError(
                f"Output shape mismatch: TensorFlow={reference.shape}, ONNX={converted.shape}"
            )
        max_abs = float(np.max(np.abs(reference - converted)))
        mean_abs = float(np.mean(np.abs(reference - converted)))
        np.testing.assert_allclose(converted, reference, atol=args.atol, rtol=args.rtol)
        report["parity"] = {
            "passed": True,
            "input_shape_nhwc": list(sample.shape),
            "output_shape_nhwc": list(reference.shape),
            "max_absolute_error": max_abs,
            "mean_absolute_error": mean_abs,
            "atol": args.atol,
            "rtol": args.rtol,
        }

    report_path = args.output.with_suffix(".report.json")
    report_path.write_text(json.dumps(report, indent=2, sort_keys=True) + "\n")
    print(json.dumps(report, indent=2, sort_keys=True))


if __name__ == "__main__":
    main()
