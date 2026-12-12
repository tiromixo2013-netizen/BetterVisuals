#!/usr/bin/env python3
"""Static checks for Cocos-scoped ANGLE EGL routing (not a runtime validation)."""
from pathlib import Path

source = Path("src/angle/FalkanaAngleRuntime.cpp").read_text(encoding="utf-8")
install = source.split("bool installAngleEglHooks()", 1)[1].split("void snapshotAtModLoad()", 1)[0]
get_display = source.split("EGLDisplay EGLAPIENTRY falkana_eglGetDisplay", 1)[1].split(
    "FWD(EGLBoolean,eglInitialize", 1
)[0]

assert "resolveSystemEglFunction" in install
assert "patchCocosEglRelocations()" in install
assert "scope=LIBCOCOS2DCPP_EGL_GOT_ONLY" in install
assert "isGlSurfaceViewThreadName" not in get_display
assert "patchCocosGlesRelocations()" in get_display
assert "gAngleGameThreadRouting.store(true)" in get_display
assert "framework_egl=UNCHANGED" in install

print("Cocos-scoped ANGLE EGL routing source checks passed (static only).")
