#!/usr/bin/env python3
"""Preprocess the pinned upstream Depth Clip GLSL variant and translate it to GLES 3.20."""
from __future__ import annotations
import argparse
import re
import subprocess
import sys
from pathlib import Path
from translate_shader import translate, TranslationError
from expand_includes import expand_file, ShaderPrepareError

EXTENSION_RE = re.compile(r"^\\s*#\\s*extension\\b.*$", re.MULTILINE)


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("input", type=Path)
    p.add_argument("--include-dir", type=Path, required=True)
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--reflection", type=Path, required=True)
    a = p.parse_args()
    try:
        # Expand quoted GLSL includes first. GCC cpp does not understand GLSL's
        # #extension directive, including directives nested in upstream headers.
        expanded = expand_file(a.input, [a.include_dir.resolve()])
        # Extension requirements are validated later by the GLES shader compiler;
        # remove them only from the C-preprocessor input, not from final GLSL.
        source = "\\n".join(
            line for line in expanded.splitlines()
            if not line.lstrip().startswith("#version")
            and not line.lstrip().startswith("#extension")
        ) + "\\n"
        cmd = [
            "cpp", "-E", "-P", "-x", "c",
            "-DFFXM_HALF=1", "-DFFXM_GPU=1", "-DFFXM_GLSL=1",
            "-DFFXM_SHADER_PLATFORM_GLES_3_2=1",
            "-DFFXM_FSR2_OPTION_SHADER_OPT_ULTRA_PERFORMANCE=0",
            "-DFFXM_FSR2_OPTION_INVERTED_DEPTH=0",
            "-I", str(a.include_dir.resolve()), "-"
        ]
        result = subprocess.run(cmd, input=source, text=True, capture_output=True)
        if result.returncode:
            raise TranslationError("C preprocessor failed:\\n" + result.stderr[-6000:])
        translated, reflection = translate("#version 450\\n" + result.stdout)
        a.output.parent.mkdir(parents=True, exist_ok=True)
        a.output.write_text(translated, encoding="utf-8", newline="\\n")
        a.reflection.write_text(__import__("json").dumps(reflection, indent=2, sort_keys=True) + "\\n", encoding="utf-8", newline="\\n")
    except (OSError, UnicodeError, TranslationError, ShaderPrepareError) as e:
        print(f"arm-asr-depth-clip: error: {e}", file=sys.stderr)
        return 2
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
