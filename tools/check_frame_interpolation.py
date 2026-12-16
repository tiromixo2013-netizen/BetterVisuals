#!/usr/bin/env python3
"""Static regression checks for the current Android GLES frame-generation path.

These checks verify source wiring and key shader safeguards only. They do not
compile GLSL, execute the GPU path, measure performance, or prove visual quality.
"""
from pathlib import Path

main = Path("src/main.cpp").read_text(encoding="utf-8")
header = Path("src/render/FrameInterpolationRenderer.hpp").read_text(encoding="utf-8")
renderer = Path("src/render/FrameInterpolationRenderer.cpp").read_text(encoding="utf-8")

# Renderer ownership, motion input and EGL presentation ordering.
for token in (
    "FrameInterpolationRenderer m_interpolator",
    "m_interpolator.generate(",
    "bool presentGeneratedFrame()",
    "g_androidFrameHistory.capture(display, surface, context)",
    "g_androidFrameHistory.shouldGenerateOnThisInterval()",
    "g_androidFrameHistory.generate(factor)",
    "g_androidFrameHistory.presentAfmeFrame()",
    "g_androidFrameHistory.presentGeneratedFrame()",
    "EGLBoolean const realSwapResult = eglSwapBuffers(display, surface)",
    "EGLBoolean const generatedSwapResult = eglSwapBuffers(display, surface)",
    "if (realSwapResult == EGL_TRUE && frameReady && generateOnThisInterval)",
    "supportsAndroidPresentationTime(display)",
    "generatedSwapResult",
    "keeping the already-presented real frame",
    "result = realSwapResult;",
):
    assert token in main, f"missing Android frame-generation integration: {token}"

# The current shader uses 16x16 coarse motion blocks and 8x8 refinement.
for token in (
    "uniform sampler2D u_previous",
    "uniform sampler2D u_current",
    "uniform sampler2D u_reusedMotion",
    "uniform sampler2D u_gameMotion",
    "uniform sampler2D u_hardwareMotion",
    "vec2 searchStep = 16.0 * u_invResolution",
    "vec2 refineBlockIndex = floor(outputPixel / 8.0)",
    "float second = 1.0",
    "bool inconsistent",
    "reverseBest > 0.055",
    "if (!gameValid && !hardwareValid && !reuseValid)",
    "vec2 reverseOffset = -bestOffset",
    "uniform float u_predictionFraction",
    "u_motionTexel",
    "glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE)",
    "glDisable(GL_CULL_FACE)",
    "previousFrame == currentFrame",
):
    assert token in renderer, f"missing current reconstruction safeguard: {token}"

for token in (
    "bool prepare(GLsizei width, GLsizei height);",
    "bool generate(GLuint previousFrame, GLuint currentFrame, GLfloat factor = 0.5f, GLuint gameMotionTexture = 0);",
    "bool present();",
    "bool presentTexture(GLuint texture);",
    "void abandonContext();",
):
    assert token in header, f"missing renderer API: {token}"

hook = main.split("EGLBoolean betterVisualsEglSwapBuffers", 1)[1].split(
    "void installAndroidEglSwapHook", 1
)[0]
assert hook.index("EGLBoolean const realSwapResult = eglSwapBuffers(display, surface)") < hook.index(
    "g_androidFrameHistory.presentGeneratedFrame()"
), "the real frame must be presented before the generated frame"

# Coordinate-sign sanity check: a right-moving object matches a point to its left
# in the previous frame, so currentUV - negative displacement moves right.
current_x = 0.50
previous_offset_x = -0.02
predicted_x = current_x - previous_offset_x * 0.5
assert predicted_x > current_x

print("Android GLES frame-generation source checks passed (static only).")
