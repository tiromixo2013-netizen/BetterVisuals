#!/usr/bin/env python3
"""Static regression checks for Android EGL frame capture and motion modes."""

from pathlib import Path

source = Path("src/main.cpp").read_text(encoding="utf-8")
manifest = Path("mod.json").read_text(encoding="utf-8")

required_source = (
    "class AndroidFrameHistory final",
    "eglQuerySurface(display, surface, EGL_WIDTH, &width)",
    "eglQuerySurface(display, surface, EGL_HEIGHT, &height)",
    "GL_MAX_TEXTURE_SIZE",
    "m_context != context",
    "glTexImage2D(",
    "glCopyTexSubImage2D(",
    "glBindFramebuffer(GL_FRAMEBUFFER, 0)",
    "previousFramebuffer",
    "previousActiveTexture",
    "previousTexture",
    "g_fpsSmoothMotionEnabled.load(std::memory_order_relaxed)",
    "g_androidFrameHistory.capture(display, surface, context)",
    "hasQcomFrameExtrapolation()",
    "GL_QCOM_frame_extrapolation",
    "glExtrapolateTex2DQCOM",
    "bv::render::GlStateGuard state",
    "g_androidFrameHistory.presentGenerated(factor, useAfme)",
    "g_androidFrameHistory.presentNativeFrame()",
    "g_androidFrameHistory.finishGeneration()",
    "bool hasEglExtension(char const* extensions, std::string_view name)",
    "EGL_ANDROID_presentation_time",
    "EGL_ANDROID_get_frame_timestamps",
    'eglGetProcAddress("eglPresentationTimeANDROID")',
    'eglGetProcAddress("eglGetFrameTimestampsANDROID")',
    "logAndroidPresentationCapabilities(display)",
    "Display pacing is separate.",
)
for token in required_source:
    assert token in source, f"missing frame-history safeguard or motion stage: {token}"

for token in (
    '"fps-smooth-motion"',
    '"afme-1-enabled"',
    '"gles-fg-enabled"',
    '"gles-multi-fg"',
    '"name": "AFME 1.0"',
    '"name": "GLES FG"',
    '"name": "GLES Multi FG"',
):
    assert token in manifest, f"missing motion setting: {token}"

assert '"frame-history-capture"' not in manifest
assert "g_frameHistoryEnabled" not in source
print("Android EGL capture and AFME/GLES motion source checks passed (static checks only).")
