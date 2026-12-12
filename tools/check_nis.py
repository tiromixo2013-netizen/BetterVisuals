#!/usr/bin/env python3
"""Static integration checks for NVIDIA Image Scaling on Android GLES 3.1."""
import json
from pathlib import Path

main = Path("src/main.cpp").read_text(encoding="utf-8")
renderer = Path("src/render/NISRenderer.cpp").read_text(encoding="utf-8")
header = Path("src/render/NISRenderer.hpp").read_text(encoding="utf-8")
shader = Path("src/shaders/upscale/NISScalerSource.hpp").read_text(encoding="utf-8")
config = Path("third_party/NVIDIAImageScaling/NIS_Config.h").read_text(encoding="utf-8")
settings = json.loads(Path("mod.json").read_text(encoding="utf-8"))["settings"]

assert "UpscaleMethod::Nis" in main
assert 'value == "NVIDIA NIS"' in main
assert "g_nisRenderer.prepare" in main
assert "g_nisRenderer.apply" in main
assert "g_nisRenderer.reset" in main
assert "GlStateGuard state;" in renderer
assert "UniformBufferBindingGuard" in renderer
assert "glBindBuffer(kGlUniformBuffer, static_cast<GLuint>(previous));" in renderer
assert "if (outputWidth <= 0 || outputHeight <= 0) return false;\n        GlStateGuard state;\n        if (!initialize()) return false;" in renderer
assert "g_upscaleSharpness.load(std::memory_order_relaxed)" in main
assert 'load<DispatchCompute>("glDispatchCompute")' in renderer
assert "memoryBarrier(kGlShaderImageAccessBarrierBit | kGlTextureFetchBarrierBit)" in renderer
assert "NVScalerUpdateConfig" in renderer
assert "coef_scale" in renderer and "coef_usm" in renderer
assert "kGlRgba32f" in renderer and "kGlRgba8" in renderer
assert "NVScaler(gl_WorkGroupID.xy, gl_LocalInvocationID.x)" in renderer
assert "textureGather(x, pos" in shader
assert "textureLod(x, pos, 0)" in shader
assert "clamp((x), NVF4(0.0f), NVF4(1.0f))" in shader
assert "const NVF g_0" not in shader
assert "const NVF g_45" not in shader
assert "const NVF g_90" not in shader
assert "const NVF g_135" not in shader
assert not __import__("re").search(r"\\bconst\\s+NV(?:F|B|I)\\d*\\b", shader)
assert "clamp((x), NVF4(0.0f), NVF4(12.5f))" in shader
assert "NISConfig" in config
assert "NVIDIA NIS" in settings["upscale-method"]["one-of"]
assert "NVIDIA NIS" in settings["upscale-sharpness"]["description"]
assert "NVIDIA NIS" in settings["upscale-quality-preset"]["description"]
assert "NVIDIA NIS" in settings["upscale-method"]["description"]
assert "third_party/NVIDIAImageScaling/NIS_Config.h" in renderer
assert tuple(map(int, json.loads(Path("mod.json").read_text(encoding="utf-8"))["version"].split("."))) >= (2, 4, 5)

print("NVIDIA NIS GLES 3.1 source wiring checks passed (static only; runtime shader validation still required).")
