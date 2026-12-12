#!/usr/bin/env python3
"""Static regression checks for the UltraScale UER integration.

These checks validate source wiring and shader intent only. They do not compile
GLSL, measure performance, or prove visual quality on an Android device.
"""
import json
from pathlib import Path

shader = Path("src/shaders/upscale/UltraScaleUerShader.cpp").read_text(encoding="utf-8")
header = Path("src/shaders/PostProcessShaders.hpp").read_text(encoding="utf-8")
main = Path("src/main.cpp").read_text(encoding="utf-8")
settings = json.loads(Path("mod.json").read_text(encoding="utf-8"))["settings"]

for token in (
    "vec4 nw = texture2D", "vec4 ne = texture2D",
    "vec4 sw = texture2D", "vec4 se = texture2D",
    "float gx =", "float gy =", "float g1 =", "float g2 =",
    "float wa = exp(", "float wb = exp(",
    "bilateral = clamp(bilateral, lo, hi)",
    "float edge = smoothstep",
    "result = min(result, vec3(alpha))",
    "gl_FragColor = vec4(result, alpha)",
):
    assert token in shader, f"missing UER shader stage: {token}"

assert "kUltraScaleUerShader" in header
assert "UpscaleMethod::UltraScaleUer" in main
assert "g_ultraScaleUerRenderer.prepare" in main
assert "g_ultraScaleUerRenderer.apply" in main
assert "upscale-sharpness" in main
assert "g_upscaleSharpness" in main
assert "g_fsrLiteRenderer.apply(sourceTexture, g_upscaleSharpness" in main
assert "sourceTexture, g_upscaleSharpness.load" in main
assert "UltraScale UER" in settings["upscale-method"]["one-of"]
assert "upscale-sharpness" in settings
assert "fsr-sharpness" not in settings
assert "UltraScale UER" in settings["upscale-quality-preset"]["description"]
version = tuple(int(part) for part in json.loads(Path("mod.json").read_text(encoding="utf-8"))["version"].split("."))
assert version >= (2, 4, 5), "UER integration requires the 2.4.5+ mod baseline"

print("UltraScale UER wiring, shared sharpness and version checks passed (static only).")
