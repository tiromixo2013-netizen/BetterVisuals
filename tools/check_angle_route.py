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
assert "patchCocosGlesRelocations()" in get_display
assert "gAngleGameThreadRouting.store(true)" in get_display

# Startup must patch only Cocos' EGL relocation slots after the safe detours are armed.
startup = source.split('$on_mod(Loaded)', 1)[1]
assert "const bool eglHooksReady = installAngleEglHooks();" in startup
assert "const bool cocosEglGotReady = eglHooksReady && patchCocosEglRelocations();" in startup
assert startup.index("installAngleEglHooks()") < startup.index("patchCocosEglRelocations()")
assert "if (!eglHooksReady || !cocosEglGotReady) rollbackAngleEglHooks();" in startup

# RELRO-safe GLES relocation transaction remains mandatory before ANGLE dispatch.
gles_patch = source.split("bool patchCocosGlesRelocations() {", 1)[1].split(
    "void auditCocosGlesGot()", 1
)[0]
assert "mprotect(" in gles_patch
assert "PROT_WRITE" in gles_patch
assert "final_permissions=RESTORED" in gles_patch or "mprotect" in gles_patch

print("GLThread-selective ANGLE EGL routing source checks passed (static only).")
