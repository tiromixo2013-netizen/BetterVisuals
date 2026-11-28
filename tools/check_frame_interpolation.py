#!/usr/bin/env python3
"""Static checks for the Android GLES multi-frame reconstruction path."""

from pathlib import Path

main = Path("src/main.cpp").read_text(encoding="utf-8")
header = Path("src/render/FrameInterpolationRenderer.hpp").read_text(encoding="utf-8")
renderer = Path("src/render/FrameInterpolationRenderer.cpp").read_text(encoding="utf-8")

for token in (
    "g_fpsSmoothMotionEnabled",
    "g_afmeEnabled",
    "g_glesFgEnabled",
    "g_glesMultiFgMultiplier",
    "hasQcomFrameExtrapolation()",
    "glExtrapolateTex2DQCOM",
    "m_gpuTimer.shouldInterpolate()",
    "m_interpolator.prepare(width, height)",
    "m_interpolator.generate(",
    "syntheticCount",
    "presentGenerated(factor, useAfme)",
    "finishGeneration()",
    "presentNativeFrame()",
):
    assert token in main, f"missing Android integration: {token}"

for token in (
    "uniform float u_factor",
    "offset * (1.0 - clamp(u_factor, 0.0, 1.0))",
    "std::clamp(factor, 0.f, 1.f)",
    "m_factorUniform",
    "previousFrame == currentFrame",
    "glDisable(GL_CULL_FACE)",
    "glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE)",
    "Do not consume the caller's pre-existing GL error state",
):
    assert token in renderer, f"missing GLES interpolation stage: {token}"

assert "bool generate(GLuint previousFrame, GLuint currentFrame, GLfloat factor);" in header
assert "frame-history-capture" not in main
assert "g_frameHistoryEnabled" not in main
print("Android GLES multi-frame source checks passed (static checks only).")
