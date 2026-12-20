#!/usr/bin/env python3
"""Static checks for SGSR1 alpha-safe capture and shared quality presets."""

import json
from pathlib import Path

pipeline = Path("src/render/PostProcessPipeline.cpp").read_text(encoding="utf-8")
sgsr = Path("src/render/SgsrRenderer.cpp").read_text(encoding="utf-8")
main = Path("src/main.cpp").read_text(encoding="utf-8")
settings = json.loads(Path("mod.json").read_text(encoding="utf-8"))["settings"]

# Capture clearing uses a cached GLES3 entrypoint; the compatibility fallback
# preserves global clear color only when GLES3 proc lookup is unavailable.
gl_helpers = Path("src/render/Gl.hpp").read_text(encoding="utf-8")
assert "gl::clearColorBuffer(0, transparentClear)" in pipeline
assert 'eglGetProcAddress("glClearBufferfv")' in gl_helpers
assert "static auto clearBuffer" in gl_helpers
assert "glClear(GL_COLOR_BUFFER_BIT)" in gl_helpers
assert "glClear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT)" in pipeline
assert "outColor = vec4(color, sourceAlpha)" in sgsr
assert "u_operationMode == 3" in sgsr
assert "u_operationMode == 4" in sgsr
assert "vec4 gatherLuma(vec2 uv)" in sgsr
assert "textureGather(u_texture, uv, 0)" in sgsr
assert "textureGather(u_texture, uv, 1)" in sgsr
assert "textureGather(u_texture, uv, 2)" in sgsr
assert "dot(sourceSample.rgb, vec3(0.299, 0.587, 0.114))" in sgsr
assert "float sourceAlpha = sourceSample.a;" in sgsr
assert "outColor = vec4(color, sourceAlpha)" in sgsr
assert "color = clamp(color, vec3(0.0), vec3(sourceAlpha))" in sgsr
assert "uniform float u_sharpness" in sgsr
assert "m_sharpnessUniform" in sgsr
assert "g_upscaleSharpness.load(std::memory_order_relaxed)" in main
assert "glGenFramebuffers" not in sgsr
assert "glGenTextures" not in sgsr
assert "m_rgbY" not in sgsr
assert "glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(callerFramebuffer))" in sgsr
assert "glViewport(callerViewport[0], callerViewport[1], callerViewport[2], callerViewport[3])" in sgsr
assert "glUniform1i(m_operationModeUniform, operationMode)" in sgsr
assert "glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA)" in sgsr

# SGSR1 shares the same source-resolution preset as every other method.
assert "upscale-quality-preset" in settings
assert settings["upscale-quality-preset"]["default"] == "Custom"
assert "g_upscaleQualityScale" in main
assert "updateUpscaleQualityPreset" in main
assert 'bindStringSetting("upscale-quality-preset", updateUpscaleQualityPreset)' in main
assert "config.upscaling == UpscaleMethod::Sgsr" in main
assert "g_sgsrOperationMode" in main
assert "updateSgsrOperationMode" in main
assert 'bindStringSetting("sgsr-operation-mode", updateSgsrOperationMode)' in main
assert settings["sgsr-operation-mode"]["default"] == "RGBA"
assert settings["sgsr-operation-mode"]["one-of"] == ["RGBA", "RGBY", "LERP"]

# Avoid repeating a synchronous capability query on every frame-history swap.
assert "GL_MAX_TEXTURE_SIZE is invariant for a live context" in main
assert "GLint m_maxTextureSize = 0;" in main

print("SGSR1 alpha, shared quality presets, and FG context-cache checks passed.")
