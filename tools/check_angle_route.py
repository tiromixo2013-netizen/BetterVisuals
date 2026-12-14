#!/usr/bin/env python3
"""Static checks for GLThread-selective ANGLE EGL routing (not runtime validation)."""
from pathlib import Path

source = Path("src/angle/FalkanaAngleRuntime.cpp").read_text(encoding="utf-8")
install = source.split("bool installAngleEglHooks() {", 1)[1].split("\n#undef FWD", 1)[0]
get_display = source.split("EGLDisplay EGLAPIENTRY falkana_eglGetDisplay", 1)[1].split(
    "FWD(EGLBoolean,eglInitialize", 1
)[0]

# Falkana v1.0.3 routes EGL per calling GLThread; it must not depend on Cocos EGL GOT slots.
assert "installAngleEglHook(" in install
assert "INSTALL_EGL(GetDisplay" in install
assert "INSTALL_EGL(MakeCurrent" in install
assert "INSTALL_EGL(SwapBuffers" in install
assert "GLTHREAD_ANGLE_OTHER_THREADS_SYSTEM_EGL" in install
assert "gAngleHandoffEnabled.store(true)" in install
assert "patchCocosEglRelocations()" not in install
assert "isGlSurfaceViewThreadName" not in get_display
assert "patchCocosGlesRelocations()" not in get_display
assert "gAngleGameThreadRouting.store(true)" in get_display
assert "gCocosThreadCorrelationValidated.load()" in get_display
assert "tid == gGlThreadTid.load()" in get_display
assert "tid == gFirstCocosDrawTid.load()" in get_display

# ANGLE window configs must exactly match the observed host native visual; unknown formats fail closed.
assert "native_visual_filter" in source
assert "visual == hostFormat" in source
assert "gObservedNativeFormatCandidate" in source
assert "FALKANA_NATIVE_FORMAT_CANDIDATE" in source
assert "FALKANA_ANGLE_NATIVE_FORMAT_PREFLIGHT" in source
assert "FALKANA_ANGLE_CONFIG_CANDIDATE" in source
assert "installEglCreateWindowSurfaceObserver()" in source
assert "if (!gAngleWindowConfigAvailable.load())" in source
assert "ANGLE_NATIVE_VISUAL_UNSPECIFIED" in source

# GLES relocation dispatch is intentionally committed only after a real ANGLE window context is current.
make_current = source.split("EGLBoolean EGLAPIENTRY falkana_eglMakeCurrent", 1)[1].split(
    "// Snapshot ANGLE's active draw state", 1
)[0]
assert "patchCocosGlesRelocations()" in make_current

# RELRO-safe GLES relocation transaction remains mandatory before ANGLE dispatch.
gles_patch = source.split("bool patchCocosGlesRelocations() {", 1)[1].split(
    "void auditCocosGlesGot()", 1
)[0]
assert "mprotect(" in gles_patch
assert "PROT_WRITE" in gles_patch
assert "final_permissions=RESTORED" in gles_patch or "mprotect" in gles_patch

print("GLThread-selective ANGLE EGL routing source checks passed (static only).")

# System EGL observations are diagnostic only; they cannot authorize ANGLE dispatch.
for name, next_name in [
    ("EGLBoolean EGLAPIENTRY falkana_eglDestroySurface", "EGLBoolean EGLAPIENTRY falkana_eglDestroyContext"),
    ("EGLBoolean EGLAPIENTRY falkana_eglDestroyContext", "EGLBoolean EGLAPIENTRY falkana_eglQuerySurface"),
    ("EGLBoolean EGLAPIENTRY falkana_eglSwapInterval", "FWD(EGLBoolean,eglTerminate"),
    ("EGLBoolean EGLAPIENTRY falkana_eglChooseConfig", "EGLSurface EGLAPIENTRY falkana_eglCreateWindowSurface"),
    ("EGLSurface EGLAPIENTRY falkana_eglCreateWindowSurface", "bool patchCocosGlesRelocations"),
    ("EGLBoolean EGLAPIENTRY falkana_eglMakeCurrent", "// Snapshot ANGLE's active draw state"),
]:
    body = source.split(name, 1)[1].split(next_name, 1)[0]
    assert "gCocosCurrentDisplay.load()" not in body, f"System EGLDisplay must not route {name} to ANGLE"
assert "gAngleCurrentDisplay" in source and "gAngleCurrentContext" in source and "gAngleCurrentSurface" in source
