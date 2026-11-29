#!/usr/bin/env python3
from pathlib import Path

root = Path(__file__).resolve().parents[1]
renderer = (root / "src/render/UerSpdRenderer.cpp").read_text()
header = (root / "src/render/UerSpdRenderer.hpp").read_text()
main = (root / "src/main.cpp").read_text()

required_renderer = [
    "layout(local_size_x = 16, local_size_y = 16",
    "shared vec4 s0[256]",
    "shared vec4 s1[64]",
    "shared vec4 s2[16]",
    "shared vec4 s3[4]",
    "barrier();",
    "api.dispatchCompute(",
    "api.memoryBarrier(kGlShaderImageAccessBarrierBit | kGlTextureFetchBarrierBit)",
    "imageStore(u_mip1",
    "imageStore(u_mip2",
    "imageStore(u_mip3",
    "textureLod(u_mipPyramid",
    "GLES 3.1",
]
for token in required_renderer:
    assert token in renderer, f"Missing UER SPD renderer token: {token}"

for level in ("1.0", "2.0", "3.0"):
    assert f", {level}).rgb" in renderer, f"Missing mip level {level} sampling"

assert "class UerSpdRenderer final" in header
assert '#include "render/UerSpdRenderer.hpp"' in main
assert "g_uerSpdRenderer.prepare(key.width, key.height)" in main
assert "g_uerSpdRenderer.apply(sourceTexture, internalWidth, internalHeight, sharpness)" in main
assert "switching to legacy UER" in main
assert "g_uerSpdRenderer.reset();" in main

print("UER SPD source checks passed: single-dispatch 3-level pyramid, multi-scale sampling, and legacy fallback.")
