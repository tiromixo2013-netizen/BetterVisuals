from pathlib import Path

source = Path("src/angle/FalkanaAngleRuntime.cpp").read_text(encoding="utf-8")
manifest = Path("mod.json").read_text(encoding="utf-8")

required = (
    "angle-strict-no-system-fallback",
    "gStrictNoSystemFallbackEnabled.store(strictNoSystemFallback)",
    "gStrictNoSystemFallbackArmed.store(true)",
    "bool isCocosGlThread()",
    "gStrictNoSystemFallbackArmed.load() && isCocosGlThread()",
    "reason=ANGLE_CONTEXT_NOT_ROUTED system_gles_fallback=DISABLED",
    "reason=ANGLE_PRESENTATION_NOT_READY system_gles_fallback=DISABLED",
    "timing=AFTER_NATIVE_WINDOW_PREFLIGHT",
)
missing = [item for item in required if item not in source and item not in manifest]
if missing:
    raise SystemExit("Strict ANGLE test gate missing: " + ", ".join(missing))
if '"default": false' not in manifest:
    raise SystemExit("Strict no-fallback test must default OFF")
print("Strict ANGLE no-System-GLES fallback test checks passed (static only).")
