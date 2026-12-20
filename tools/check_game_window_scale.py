from pathlib import Path

source = Path("src/main.cpp").read_text()

required = {
    "Cocos frame-size control": "view->setFrameSize(targetWidth, targetHeight);",
    "Cocos screen-scale refresh": "director->updateScreenScale(CCSizeMake(targetWidth, targetHeight));",
    "full-output viewport restoration": "outputViewport[0],",
    "touch X remapping": "xs[i] *= scale;",
    "touch Y remapping": "ys[i] *= scale;",
    "native-window isolation": "system_window=UNCHANGED",
    "internal game capture": "g_postProcessPipeline.beginSceneCapture();",
}
missing = [name for name, token in required.items() if token not in source]
if missing:
    raise SystemExit("Missing game-window render-scale contract: " + ", ".join(missing))

if "ANativeWindow_setBuffersGeometry" in source:
    raise SystemExit("Game-window Render Scale must not resize Android ANativeWindow")

if "auto const gameWindowResized = applyGameWindowScale(effectiveScale);" not in source:
    raise SystemExit("Render Scale is not applied through the Cocos game view")

if "g_captureFullWidth = width;" not in source:
    raise SystemExit("Capture scissor reference must remain the Cocos internal viewport")

print("Cocos game-window Render Scale source contract passed")
