from pathlib import Path

source = Path("src/main.cpp").read_text(encoding="utf-8")

# Keep the efficient scaled Cocos frame path, but preserve the native logical
# winSize so UI layout and scroll containers are not resized with the viewport.
required = {
    "scaled Cocos frame is applied": "auto const gameWindowResized = applyGameWindowScale(effectiveScale);",
    "Cocos frame resize helper remains": "view->setFrameSize(targetWidth, targetHeight);",
    "logical winSize is not recomputed from the scaled frame": "Keep the logical",
    "scaled viewport is refreshed": "director->setViewport();",
    "projection is rebuilt from unchanged logical dimensions": "director->setProjection(static_cast<ccDirectorProjection>(0));",
    "full-scene post-process capture remains shared": "g_postProcessPipeline.beginSceneCapture();",
    "capture uses current scaled frame width": "g_captureWidth = internalWidth;",
    "native output dimensions are restored": "g_nativeGameFrameWidth.load(std::memory_order_relaxed)",
}
missing = [name for name, token in required.items() if token not in source]
if missing:
    raise SystemExit("Missing hybrid Render Scale contract: " + ", ".join(missing))

helper_start = source.find("bool applyGameWindowScale(float requestedScale)")
helper_end = source.find("void resetRenderResources()", helper_start)
if helper_start < 0 or helper_end < 0:
    raise SystemExit("Render Scale helper boundaries are missing")
helper = source[helper_start:helper_end]
if "updateScreenScale(" in helper:
    raise SystemExit("Scaled frame must not change Cocos logical winSize")
if "ANativeWindow_setBuffersGeometry" in source:
    raise SystemExit("Render Scale must not resize Android ANativeWindow")
if "auto const gameWindowResized = false;" in source:
    raise SystemExit("FBO-only capture path unexpectedly enabled")

# Native Android touch coordinates must be mapped into the scaled Cocos
# frame before CCEGLViewProtocol applies its frame-derived scale factors.
touch_hook_start = source.find("void dispatchScaledTouches(")
touch_hook_end = source.find("void setScissorInPoints(float x, float y, float w, float h)", touch_hook_start)
if touch_hook_start < 0 or touch_hook_end <= touch_hook_start:
    raise SystemExit("Scaled-frame touch coordinate adapter is missing")
touch_block = source[touch_hook_start:touch_hook_end]
for token in (
    "getFrameSize()",
    "g_nativeGameFrameWidth",
    "g_nativeGameFrameHeight",
    "viewport.origin.x + (xs[i] - viewport.origin.x) * scaleX",
    "viewport.origin.y + (ys[i] - viewport.origin.y) * scaleY",
    "handleTouchesBegin",
    "handleTouchesMove",
    "handleTouchesEnd",
    "handleTouchesCancel",
):
    if token not in touch_block:
        raise SystemExit("Touch coordinate adapter is missing: " + token)

print("Hybrid Render Scale source contract passed: scaled viewport with compensated native touch coordinates.")
