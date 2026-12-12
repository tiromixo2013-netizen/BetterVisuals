#!/usr/bin/env python3
"""Verify the single sharpness control reaches every registered upscaler."""
import json
from pathlib import Path

main = Path("src/main.cpp").read_text(encoding="utf-8")
render_scale = Path("src/shaders/RenderScaleShader.cpp").read_text(encoding="utf-8")
mwsr = Path("src/render/MwsrRenderer.cpp").read_text(encoding="utf-8")
sgsr = Path("src/render/SgsrRenderer.cpp").read_text(encoding="utf-8")
settings = json.loads(Path("mod.json").read_text(encoding="utf-8"))["settings"]

for token in (
    "g_fsrRenderer.apply(sourceTexture, g_upscaleSharpness.load",
    "g_fsrLiteRenderer.apply(sourceTexture, g_upscaleSharpness.load",
    "g_ultraScaleUerRenderer.apply(",
    "g_nisRenderer.apply(",
    "g_mwsrRenderer.apply(",
    "g_sgsrRenderer.apply(",
):
    assert token in main, f"missing sharpness routing: {token}"

assert "g_upscaleSharpness.load(std::memory_order_relaxed)" in main
assert 'bindDoubleSetting("upscale-sharpness", g_upscaleSharpness' in main
assert 'name": "Upscale Sharpness' in json.dumps(settings["upscale-sharpness"])
assert 'uniform float u_sharpness' in render_scale
assert '"u_sharpness"' in render_scale
assert "uSharpness" in mwsr
assert "u_sharpness" in sgsr
assert settings["upscale-sharpness"]["min"] == 0
assert settings["upscale-sharpness"]["max"] == 1
assert "NVIDIA NIS" in settings["upscale-sharpness"]["description"]
version = tuple(map(int, json.loads(Path("mod.json").read_text(encoding="utf-8"))["version"].split(".")))
assert version >= (2, 4, 7)

print("Shared sharpness routing passed for every registered upscaler (static only).")
