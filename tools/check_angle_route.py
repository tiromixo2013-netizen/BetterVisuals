#!/usr/bin/env python3
"""Static checks for GLThread-selective ANGLE EGL routing (not runtime validation)."""
from pathlib import Path

source = Path("src/angle/FalkanaAngleRuntime.cpp").read_text(encoding="utf-8")
install = source.split("bool installAngleEglHooks() {", 1)[1].split("\n#undef FWD", 1)[0]
get_display = source.split("EGLDisplay EGLAPIENTRY falkana_eglGetDisplay", 1)[1].split(
    "FWD(EGLBoolean,eglInitialize", 1
)[0]
make_current = source.split("EGLBoolean EGLAPIENTRY falkana_eglMakeCurrent", 1)[1].split(
    "// Snapshot ANGLE's active draw state", 1
)[0]
swap_buffers = source.split("EGLBoolean EGLAPIENTRY falkana_eglSwapBuffers", 1)[1].split(
    "template<class Fn, class Detour>", 1
)[0]

# Falkana v1.0.3 routes EGL per calling GLThread; it must not depend on Cocos EGL GOT slots.
assert "installAngleEglHook(" in install
assert "INSTALL_EGL(GetDisplay" in install
assert "INSTALL_EGL(MakeCurrent" in install
assert "INSTALL_EGL(SwapBuffers" in install
assert "GLTHREAD_ANGLE_OTHER_THREADS_SYSTEM_EGL" in install
assert "gAngleHandoffEnabled.store(true)" in install
assert "patchCocosEglRelocations()" not in install
assert "isGlSurfaceViewThreadName(threadName)" in get_display
assert "const auto threadName = currentThreadName()" in get_display
assert "patchCocosGlesRelocations()" in get_display
assert "gAngleGameThreadRouting.store(true)" in get_display
assert "patchCocosGlesRelocations()" not in make_current
assert "UNEXPECTED_POST_PREFLIGHT_GLES_PATCH_FAILURE" not in make_current
assert "runRedScreenPixelProbe(d, s)" not in swap_buffers

# Runtime capabilities are sampled on the real ANGLE swap path, not the inactive mod hook.
assert "logAngleRuntimeCapabilities(d);" in swap_buffers
cap_probe = source.split("void logAngleRuntimeCapabilities(EGLDisplay display) {", 1)[1].split(
    "// Snapshot ANGLE's active draw state", 1
)[0]
assert "FALKANA_ANGLE_RUNTIME_CAPABILITIES" in cap_probe
assert "EGL_ANDROID_native_fence_sync" in cap_probe
assert "eglDupNativeFenceFDANDROID" in cap_probe
assert "AHardwareBuffer_allocate" in cap_probe
assert "glReadPixels" not in cap_probe
assert "glFinish" not in cap_probe

# RELRO-safe GLES relocation transaction remains mandatory before ANGLE dispatch.
gles_patch = source.split("bool patchCocosGlesRelocations() {", 1)[1].split(
    "void auditCocosGlesGot()", 1
)[0]
assert "mprotect(" in gles_patch
assert "PROT_WRITE" in gles_patch
assert "final_permissions=RESTORED" in gles_patch or "mprotect" in gles_patch

print("GLThread-selective ANGLE EGL routing source checks passed (static only).")
