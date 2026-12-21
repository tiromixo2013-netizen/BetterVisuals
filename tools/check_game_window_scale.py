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

# CCEGLViewProtocol::setFrameSize changes frame/design sizes but leaves its
# existing scale factors and viewport origin intact. Preserve Android's native
# touch coordinates by not overriding or pre-scaling handleTouches*.
if "void dispatchScaledTouches(" in source:
    raise SystemExit("Manual touch coordinate scaling must remain removed")
for method in ("handleTouchesBegin(", "handleTouchesMove(", "handleTouchesEnd(", "handleTouchesCancel("):
    if method in source[source.index("class $modify(BetterVisualsScissorHook"):]:
        raise SystemExit("BetterVisuals must not override " + method)
if "CCEGLViewProtocol::setFrameSize updates" not in source:
    raise SystemExit("Touch coordinate rationale is missing")

print("Hybrid Render Scale source contract passed: scaled Cocos frame with native Android touch coordinates preserved.")
