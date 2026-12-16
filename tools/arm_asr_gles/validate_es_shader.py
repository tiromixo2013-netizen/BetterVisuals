#!/usr/bin/env python3
"""Fail-closed validation for checked-in OpenGL ES 3.2 shader sources.

This checks the GLES source dialect only. It does not translate Vulkan GLSL,
reflect FFXM resources, or claim that a device driver has compiled a shader.
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path


class ShaderValidationError(RuntimeError):
    pass


FORBIDDEN = (
    (re.compile(r"^\s*#\s*version\s+450\b", re.M), "Vulkan/Desktop GLSL #version 450"),
    (re.compile(r"\blayout\s*\([^)]*\bset\s*="), "Vulkan descriptor-set layout"),
    (re.compile(r"\bgl_VertexIndex\b"), "Vulkan gl_VertexIndex (use GLES gl_VertexID)"),
    (re.compile(r"\bGL_GOOGLE_include_directive\b"), "Google include directive (expand includes offline)"),
    (re.compile(r"\bGL_EXT_samplerless_texture_functions\b"), "non-core samplerless texture extension"),
    (re.compile(r"\bGL_EXT_shader_image_load_formatted\b"), "non-core formatted image extension"),
)


def validate_es_shader(source: str, label: str = "<shader>") -> None:
    version = re.search(r"^\s*#\s*version\s+(\d+)\s+es\s*$", source, re.M)
    if not version or version.group(1) != "320":
        raise ShaderValidationError(f"{label}: expected #version 320 es")
    # Ignore comments so explanatory mentions of Vulkan-only tokens do not fail validation.
    code = re.sub(r"/\\*.*?\\*/|//[^\\n]*", "", source, flags=re.S)
    for pattern, description in FORBIDDEN:
        if pattern.search(code):
            raise ShaderValidationError(f"{label}: forbidden GLES-incompatible construct: {description}")
    if not re.search(r"^\s*precision\s+\w+\s+float\s*;", source, re.M):
        raise ShaderValidationError(f"{label}: missing default float precision")
    if not re.search(r"^\s*precision\s+\w+\s+int\s*;", source, re.M):
        raise ShaderValidationError(f"{label}: missing default int precision")
    if "void main" not in source:
        raise ShaderValidationError(f"{label}: missing main entry point")
    if source.count("{") != source.count("}"):
        raise ShaderValidationError(f"{label}: unbalanced braces")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("shader", type=Path)
    args = parser.parse_args()
    try:
        source = args.shader.read_text(encoding="utf-8")
        validate_es_shader(source, str(args.shader))
    except (OSError, UnicodeError, ShaderValidationError) as error:
        print(f"arm-asr-gles-validate: error: {error}", file=sys.stderr)
        return 2
    print(f"validated GLES 3.2 source dialect: {args.shader}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
