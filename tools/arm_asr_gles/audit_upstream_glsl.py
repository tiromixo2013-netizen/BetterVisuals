#!/usr/bin/env python3
"""Inventory upstream Arm ASR GLSL entrypoints and report Vulkan dialect blockers.

This is an audit, not a shader translator. It succeeds only when the pinned
upstream source set matches the expected eight entrypoints and every file is
classified; actual GLES conversion remains a separate implementation step.
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

EXPECTED = (
    "ffxm_fsr2_accumulate_pass_fs.glsl",
    "ffxm_fsr2_autogen_reactive_pass_fs.glsl",
    "ffxm_fsr2_compute_luminance_pyramid_pass.glsl",
    "ffxm_fsr2_depth_clip_pass_fs.glsl",
    "ffxm_fsr2_lock_pass.glsl",
    "ffxm_fsr2_rcas_pass_fs.glsl",
    "ffxm_fsr2_reconstruct_previous_depth_pass_fs.glsl",
    "ffxm_fsr2_vs.glsl",
)

BLOCKERS = (
    (re.compile(r"^\s*#\s*version\s+450\b", re.M), "GLSL 450 source version"),
    (re.compile(r"^\s*#\s*extension\s+GL_GOOGLE_include_directive\b", re.M), "Google include extension"),
    (re.compile(r"^\s*#\s*extension\s+GL_EXT_samplerless_texture_functions\b", re.M), "samplerless texture extension"),
    (re.compile(r"^\s*#\s*extension\s+GL_EXT_shader_image_load_formatted\b", re.M), "formatted image extension"),
    (re.compile(r"\blayout\s*\([^)]*\bset\s*="), "Vulkan descriptor-set layout"),
    (re.compile(r"\bgl_VertexIndex\b"), "Vulkan vertex index builtin"),
)


def classify(source: str) -> list[str]:
    # Remove comments before checking tokens; comments are not shader syntax.
    code = re.sub(r"/\*.*?\*/|//[^\n]*", "", source, flags=re.S)
    return [description for pattern, description in BLOCKERS if pattern.search(code)]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--shader-dir",
        type=Path,
        default=Path("third_party/ArmASR/src/backends/vk/shaders/fsr2/glsl"),
    )
    args = parser.parse_args()

    missing = [name for name in EXPECTED if not (args.shader_dir / name).is_file()]
    unexpected = sorted(
        path.name for path in args.shader_dir.glob("*.glsl")
        if path.name not in EXPECTED
    )
    if missing or unexpected:
        if missing:
            print("missing upstream shader entrypoints: " + ", ".join(missing), file=sys.stderr)
        if unexpected:
            print("unexpected GLSL files require explicit review: " + ", ".join(unexpected), file=sys.stderr)
        return 2

    print(f"Auditing {len(EXPECTED)} pinned Arm ASR GLSL entrypoints:")
    for name in EXPECTED:
        source = (args.shader_dir / name).read_text(encoding="utf-8")
        blockers = classify(source)
        if not blockers:
            print(f"  {name}: no known Vulkan dialect blocker detected (manual review still required)")
        else:
            print(f"  {name}: " + "; ".join(blockers))
    print("Inventory complete. This audit does not certify GLES 3.2 compatibility.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
