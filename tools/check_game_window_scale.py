from pathlib import Path

source = Path("src/main.cpp").read_text(encoding="utf-8")

# Render Scale changes only the internal scene-capture resolution. Cocos keeps
# its native logical frame/projection so menus, popups, and scroll clipping
# continue to use the same coordinates.
required = {
    "Cocos logical frame remains native": "auto const gameWindowResized = false;",
    "no Cocos frame resize in render path": "Do not resize CCEGLView here",
    "internal width follows Render Scale": "internalWidth = scaledDimension(width, boundedScale);",
    "internal height follows Render Scale": "internalHeight = scaledDimension(height, boundedScale);",
    "shared scene capture starts": "g_postProcessPipeline.beginSceneCapture();",
    "capture tracks internal width": "g_captureWidth = internalWidth;",
    "capture tracks internal height": "g_captureHeight = internalHeight;",
    "capture retains native output width": "g_captureFullWidth = width;",
    "capture retains native output height": "g_captureFullHeight = height;",
    "upscaler presents to caller framebuffer": "g_renderScaleRenderer.apply(sourceTexture",
}
missing = [name for name, token in required.items() if token not in source]
if missing:
    raise SystemExit("Missing FBO-only Render Scale contract: " + ", ".join(missing))

if "ANativeWindow_setBuffersGeometry" in source:
    raise SystemExit("Render Scale must not resize Android ANativeWindow")

if "auto const gameWindowResized = applyGameWindowScale(effectiveScale);" in source:
    raise SystemExit("Render Scale must not resize the Cocos game view")

if "view->setFrameSize(targetWidth, targetHeight);" not in source:
    raise SystemExit("Native frame restore helper is missing")

if "if (gameWindowResized) {" not in source:
    raise SystemExit("Legacy window-size fallback branch unexpectedly missing")

print("FBO-only Render Scale source contract passed: Cocos frame stable, internal capture scaled.")
