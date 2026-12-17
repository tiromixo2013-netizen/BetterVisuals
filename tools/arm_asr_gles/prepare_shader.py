#!/usr/bin/env python3
"""Preprocess one pinned upstream Arm ASR GLSL pass and translate it to GLES 3.20."""
from __future__ import annotations
import argparse
import json
import subprocess
import sys
from pathlib import Path
from translate_shader import translate, TranslationError
from expand_includes import expand_file, ShaderPrepareError


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("input", type=Path)
    p.add_argument("--include-dir", type=Path, required=True)
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--reflection", type=Path, required=True)
    p.add_argument("--ultra-performance", action="store_true")
    a = p.parse_args()
    try:
        expanded = expand_file(a.input, [a.include_dir.resolve()])
        source = "\n".join(
            line for line in expanded.splitlines()
            if not line.lstrip().startswith("#version")
            and not line.lstrip().startswith("#extension")
        ) + "\n"
        cmd = [
            "cpp", "-E", "-P", "-x", "c",
            "-DFFXM_HALF=1", "-DFFXM_GPU=1", "-DFFXM_GLSL=1",
            "-DFFXM_SHADER_PLATFORM_GLES_3_2=1",
            f"-DFFXM_FSR2_OPTION_SHADER_OPT_ULTRA_PERFORMANCE={1 if a.ultra_performance else 0}",
            "-DFFXM_FSR2_OPTION_INVERTED_DEPTH=0",
            "-I", str(a.include_dir.resolve()), "-"
        ]
        result = subprocess.run(cmd, input=source, text=True, capture_output=True)
        if result.returncode:
            raise TranslationError("C preprocessor failed:\n" + result.stderr[-6000:])
        translated, reflection = translate("#version 450\n" + result.stdout)
        a.output.parent.mkdir(parents=True, exist_ok=True)
        a.output.write_text(translated, encoding="utf-8", newline="\n")
        a.reflection.write_text(
            json.dumps(reflection, indent=2, sort_keys=True) + "\n",
            encoding="utf-8", newline="\n"
        )
    except (OSError, UnicodeError, TranslationError, ShaderPrepareError) as e:
        print(f"arm-asr-gles-prepare: {a.input}: {e}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
