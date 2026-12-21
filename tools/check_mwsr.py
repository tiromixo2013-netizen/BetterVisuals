#!/usr/bin/env python3
"""Static integration checks for the MWSR + SGSR1 bake-off path."""
import json
from pathlib import Path

main = Path("src/main.cpp").read_text(encoding="utf-8")
renderer = Path("src/render/MwsrRenderer.cpp").read_text(encoding="utf-8")
header = Path("src/render/MwsrRenderer.hpp").read_text(encoding="utf-8")
shader_header = Path("src/shaders/PostProcessShaders.hpp").read_text(encoding="utf-8")
settings = json.loads(Path("mod.json").read_text(encoding="utf-8"))["settings"]

assert "UpscaleMethod::Mwsr" in main
assert "g_mwsrRenderer.apply(" in main
assert "g_mwsrChroma444.load(std::memory_order_relaxed)" in main
assert "g_upscaleSharpness.load(std::memory_order_relaxed)" in main
assert "uSharpness" in renderer
assert "m_sharpnessUniform" in header
assert "sourceTexture, internalWidth, internalHeight, outputWidth, outputHeight" in main
assert 'bindStringSetting("upscale-quality-preset", updateUpscaleQualityPreset)' in main
assert "g_aqr4Renderer" not in main and "UpscaleMethod::Aqr4" not in main
assert "textureLod(uTex, uv, 0.0).a" in renderer
assert "glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA" in renderer
assert "uniform bool uChroma444" in renderer
assert "if (uChroma444)" in renderer
assert "mwsr-chroma444" in main
assert settings["mwsr-chroma444"]["default"] is False
assert "mwsrLaw(" in renderer
assert "m_cachedInputWidth != inputWidth" in renderer
assert "m_cachedOutputHeight != outputHeight" in renderer
assert "m_cachedKernel = {p.kc, p.ft, p.kg, p.kr, p.kwc, p.kl}" in renderer
assert "class MwsrRenderer final" in header
assert "bool prepare();" in header
assert "auto const fallbackPrepared = g_renderScaleRenderer.prepare(" in main
assert "auto const mwsrPrepared = g_mwsrRenderer.prepare();" in main
assert "if (!mwsrPrepared)" in main
assert "linear fallback remains active" in main
# SGSR1 is compiled during post-process preparation, not on the first visible frame.
assert "auto const sgsrPrepared = g_sgsrRenderer.prepare();" in main
assert "if (!sgsrPrepared)" in main
assert "SGSR1] Renderer unavailable during preparation; linear fallback remains active" in main
assert main.index("auto const sgsrPrepared = g_sgsrRenderer.prepare();") < main.index("g_sgsrRenderer.apply(")
assert "if (config.upscaling != UpscaleMethod::Sgsr)" in main
assert main.index("auto const mwsrPrepared = g_mwsrRenderer.prepare();") < main.index("g_mwsrRenderer.apply(")
assert "kAqr4Shader" not in shader_header
assert "MWSR" in settings["upscale-method"]["one-of"]
assert "AQR-4" not in settings["upscale-method"]["one-of"]
assert "Integer Scaling" not in settings["upscale-method"]["one-of"]
assert "UltraScale2D" not in settings["upscale-method"]["one-of"]
assert "integer-scaling-quality-preset" not in settings
assert "ultrascale2d-quality-preset" not in settings
assert "SmartInteger" not in main and "UltraScale2D" not in main
assert "Integer Scaling" not in main and "integerScaling" not in main
assert "fsr-quality-preset" not in settings
assert "sgsr-quality-preset" not in settings
assert "mwsr-quality-preset" not in settings
assert settings["upscale-quality-preset"]["default"] == "Custom"
assert settings["upscale-quality-preset"]["one-of"] == [
    "Custom", "Native", "Ultra Quality", "Quality", "Balanced", "Performance", "Ultra Performance"
]
assert "g_upscaleQualityScale" in main
assert "updateUpscaleQualityPreset" in main
assert "g_fsrPresetScale" not in main
assert "g_sgsrPresetScale" not in main
assert "g_mwsrPresetScale" not in main
print("MWSR registration, early shader preparation, safe fallback, preset, alpha-compositing and AQR-4 removal checks passed.")
