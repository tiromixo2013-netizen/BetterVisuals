#!/usr/bin/env python3
"""Generate an embedded C++ source catalog from the pinned Arm ASR GLSL files.

This step only vendors the exact, include-expanded upstream translation units.
It does not claim that they have been translated to GLES or compiled.
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

from expand_shader_includes import IncludeExpansionError, expand

SHADERS = (
    ("kDepthClip", "ffxm_fsr2_depth_clip_pass_fs.glsl"),
    ("kReconstructPreviousDepth", "ffxm_fsr2_reconstruct_previous_depth_pass_fs.glsl"),
    ("kLock", "ffxm_fsr2_lock_pass.glsl"),
    ("kAccumulate", "ffxm_fsr2_accumulate_pass_fs.glsl"),
    ("kRcas", "ffxm_fsr2_rcas_pass_fs.glsl"),
    ("kLuminancePyramid", "ffxm_fsr2_compute_luminance_pyramid_pass.glsl"),
    ("kGenerateReactive", "ffxm_fsr2_autogen_reactive_pass_fs.glsl"),
    ("kFullscreenVertex", "ffxm_fsr2_vs.glsl"),
)

HEADER = """// Generated from Arm accuracy-super-resolution-generic-library.
 // Pinned upstream revision: 0501f490bd9946a2e1806b5363d7ab8a9a6a5e0a
 // Do not edit by hand; run tools/arm_asr_gles/generate_shader_sources.py.
#pragma once

#include <string_view>

namespace bv::render::generated {
"""

def literal(name: str, source: str, index: int) -> str:
    delimiter = f"BVASR{index}"
    while f"){delimiter}\\"" in source:
        delimiter += "X"
    return f"inline constexpr std::string_view {name} = R\\"{delimiter}({source}){delimiter}\\";\\n"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repo-root", type=Path, default=Path.cwd())
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()

    root = args.repo_root.resolve()
    shader_dir = root / "third_party/ArmASR/src/backends/vk/shaders/fsr2/glsl"
    include_roots = [
        root / "third_party/ArmASR/include/gpu",
        root / "third_party/ArmASR/include",
    ]

    generated = [HEADER]
    try:
        for index, (symbol, filename) in enumerate(SHADERS):
            path = shader_dir / filename
            if not path.is_file():
                raise IncludeExpansionError(f"missing pinned shader entrypoint: {path}")
            expanded = expand(path, include_roots)
            if re.search(r"^\\s*#\\s*include\\b", expanded, re.M):
                raise IncludeExpansionError(f"unexpanded include remains in {filename}")
            if "#version 450" not in expanded:
                raise IncludeExpansionError(f"expected upstream GLSL 450 source in {filename}")
            generated.append(literal(symbol, expanded, index))
        generated.append("\\n} // namespace bv::render::generated\\n")
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text("\\n".join(generated), encoding="utf-8")
    except (OSError, UnicodeError, IncludeExpansionError) as error:
        print(f"arm-asr-source-generator: error: {error}", file=sys.stderr)
        return 2

    print(f"embedded {len(SHADERS)} include-expanded Arm ASR shaders -> {args.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
