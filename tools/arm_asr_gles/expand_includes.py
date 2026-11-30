#!/usr/bin/env python3
"""Deterministic, fail-closed quoted-include expander for Arm ASR shader sources.

This is deliberately NOT a Vulkan-to-GLES translator. It expands local quoted
includes only; unsupported include syntax and unresolved files are hard errors.
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

INCLUDE_RE = re.compile(r'^\s*#\s*include\s+"([^"]+)"\s*(?://.*)?$')
ANY_INCLUDE_RE = re.compile(r'^\s*#\s*include\b')
GOOGLE_INCLUDE_RE = re.compile(
    r'^\s*#\s*extension\s+GL_GOOGLE_include_directive\s*:\s*(?:require|enable|warn|disable)\s*(?://.*)?$'
)


class ShaderPrepareError(RuntimeError):
    pass


def resolve_include(name: str, including_file: Path, include_dirs: list[Path]) -> Path:
    candidates = [including_file.parent / name, *(directory / name for directory in include_dirs)]
    for candidate in candidates:
        resolved = candidate.resolve()
        if resolved.is_file():
            return resolved
    searched = ", ".join(str(path.resolve()) for path in candidates)
    raise ShaderPrepareError(f"include not found: {name!r}; searched: {searched}")


def expand_file(path: Path, include_dirs: list[Path], stack: tuple[Path, ...] = ()) -> str:
    path = path.resolve()
    if path in stack:
        chain = " -> ".join(str(item) for item in (*stack, path))
        raise ShaderPrepareError(f"include cycle detected: {chain}")
    try:
        source = path.read_text(encoding="utf-8")
    except (OSError, UnicodeError) as error:
        raise ShaderPrepareError(f"cannot read UTF-8 shader {path}: {error}") from error

    output: list[str] = []
    next_stack = (*stack, path)
    for line_number, line in enumerate(source.splitlines(keepends=True), start=1):
        if GOOGLE_INCLUDE_RE.match(line):
            continue
        if ANY_INCLUDE_RE.match(line):
            match = INCLUDE_RE.match(line)
            if not match:
                raise ShaderPrepareError(
                    f"{path}:{line_number}: unsupported include syntax; "
                    "only literal quoted includes are accepted"
                )
            included = resolve_include(match.group(1), path, include_dirs)
            expanded = expand_file(included, include_dirs, next_stack)
            output.append(f"\n// begin include: {included.name}\n")
            output.append(expanded)
            if expanded and not expanded.endswith("\n"):
                output.append("\n")
            output.append(f"// end include: {included.name}\n")
            continue
        output.append(line)
    return "".join(output)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path, help="root shader source")
    parser.add_argument("-I", "--include-dir", action="append", default=[], type=Path)
    parser.add_argument("-o", "--output", type=Path, help="output file (default: stdout)")
    args = parser.parse_args()

    try:
        result = expand_file(args.input, [item.resolve() for item in args.include_dir])
        if args.output:
            args.output.parent.mkdir(parents=True, exist_ok=True)
            args.output.write_text(result, encoding="utf-8", newline="\n")
        else:
            sys.stdout.write(result)
    except ShaderPrepareError as error:
        print(f"arm-asr-shader-prepare: error: {error}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
