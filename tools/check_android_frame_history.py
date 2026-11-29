#!/usr/bin/env python3
"""Static regression checks for the opt-in Android EGL frame-history capture stage."""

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
    "g_androidFrameHistory.capture(display, surface, context)",
    "g_androidFrameHistory.generate(factor)",
    "g_androidFrameHistory.presentAfmeFrame(factor)",
    "g_afmeEnabled.load(std::memory_order_relaxed)",
    "g_glesFg2Enabled.load(std::memory_order_relaxed)",
    "std::clamp(g_glesMultiFgMultiplier.load(std::memory_order_relaxed), 2, 4) - 1",
    "static_cast<float>(i + 1) /",
    "static_cast<float>(syntheticCount + 1)",
    "m_textures[2]",
    "Forward prediction generated after the real-frame swap",
    "bool hasEglExtension(char const* extensions, std::string_view name)",
    "EGL_ANDROID_presentation_time",
    "EGL_ANDROID_get_frame_timestamps",
    'eglGetProcAddress("eglPresentationTimeANDROID")',
    'eglGetProcAddress("eglGetFrameTimestampsANDROID")',
    "logAndroidPresentationCapabilities(display)",
    "supportsAndroidPresentationTime(display)",
    "shouldGenerateOnThisInterval",
    "generatedSwapResult",
    "return true;",
)
for token in required_source:
    assert token in source, f"missing frame-history safeguard or stage: {token}"

assert '"afme-1-enabled"' in manifest
assert '"gles-fg-2-enabled"' in manifest
assert '"gles-multi-fg"' in manifest
assert '"enable-if": "gles-fg-2-enabled"' in manifest
assert '"x2"' in manifest and '"x3"' in manifest and '"x4"' in manifest
assert '"smart-frame-pacing-enabled"' in manifest
assert '"frame-pacing-enabled"' not in manifest
assert "g_smartFramePacingEnabled" in source
assert '"default": false' in manifest
assert "opt-in" in source
print("Android EGL frame-history source checks passed (static checks only).")
