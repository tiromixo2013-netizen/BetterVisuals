#!/usr/bin/env python3
"""Apply the pinned Arm FSR2 GLES exposure-image format workaround.

GLES 3.2 requires the auto-exposure image to use a format that supports
read/write access in one image variable. The upstream GLES allocation used
RGBA16F while the FSR2 shader reads and writes the same image. Keep this
1x1 resource in RGBA32F instead; this is negligible in memory and preserves
the algorithm's read/modify/write behavior without adding readonly/writeonly
semantics that would change the shader.
"""
from __future__ import annotations

from pathlib import Path
import sys


def replace_exact(path: Path, old: str, new: str, expected: int = 1) -> None:
    source = path.read_text(encoding="utf-8")
    old_count = source.count(old)
    if old_count == expected:
        path.write_text(source.replace(old, new), encoding="utf-8")
        return
    if source.count(new) >= expected and old_count == 0:
        return
    raise RuntimeError(
        f"{path}: expected {expected} occurrence(s) of target source; "
        f"found old={old_count}, new={source.count(new)}"
    )


def main() -> int:
    root = Path(__file__).resolve().parents[2] / "third_party" / "ArmASR"
    callback = root / "include/gpu/fsr2/ffxm_fsr2_callbacks_glsl.h"
    fsr2_cpp = root / "src/components/fsr2/ffxm_fsr2.cpp"
    if not callback.is_file() or not fsr2_cpp.is_file():
        print("Arm ASR submodule is missing expected FSR2 sources", file=sys.stderr)
        return 2

    replace_exact(
        callback,
        "#if FFXM_SHADER_PLATFORM_GLES_3_2\n"
        "#define FFXM_UAV_RG_QUALIFIER rg32f\n"
        "#else",
        "#if FFXM_SHADER_PLATFORM_GLES_3_2\n"
        "#define FFXM_UAV_RG_QUALIFIER rgba32f\n"
        "#else",
    )

    replace_exact(
        fsr2_cpp,
        "const FfxmSurfaceFormat formatRG16FWorkaround = isOpenGLES ? "
        "FFXM_SURFACE_FORMAT_R16G16B16A16_FLOAT : FFXM_SURFACE_FORMAT_R16G16_FLOAT;",
        "const FfxmSurfaceFormat formatRG32FWorkaround = isOpenGLES ? "
        "FFXM_SURFACE_FORMAT_R32G32B32A32_FLOAT : FFXM_SURFACE_FORMAT_R16G16_FLOAT;",
    )
    replace_exact(
        fsr2_cpp,
        "formatRG16FWorkaround",
        "formatRG32FWorkaround",
        expected=2,
    )

    print("Applied Arm FSR2 GLES auto-exposure RGBA32F read/write workaround")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
