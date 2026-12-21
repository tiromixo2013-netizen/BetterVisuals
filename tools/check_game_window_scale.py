from pathlib import Path

source = Path("src/main.cpp").read_text(encoding="utf-8")

# Native EGL buffer scaling is the only no-extra-FBO Render Scale route.
# It must not alter Cocos frame dimensions, viewport setup, or touch mapping.
required = {
    "Android native-window API is included": "#include <android/native_window.h>",
    "native buffer geometry is reset before applying a scale": "ANativeWindow_setBuffersGeometry(window, 0, 0, nativeFormat)",
    "scaled native buffer geometry is applied": "window, bufferWidth, bufferHeight, nativeFormat",
    "exclusive native-buffer state is tracked": "g_androidNativeBufferScaleApplied",
    "shader upscaling must be disabled": "!g_upscalingEnabled.load(std::memory_order_relaxed)",
    "post-processing must be disabled": "post.effectCount() == 0",
    "native path bypasses scene capture": "Direct scene rendering active",
    "native EGL surface hook is installed": "installAndroidEglCreateWindowSurfaceHook();",
}
missing = [name for name, token in required.items() if token not in source]
if missing:
    raise SystemExit("Missing native-buffer Render Scale contract: " + ", ".join(missing))

for forbidden in (
    "view->setFrameSize(",
    "applyGameWindowScale(",
    "CCDirector::setOpenGLView",
    "void dispatchScaledTouches(",
):
    if forbidden in source:
        raise SystemExit("Cocos window/touch mutation must remain absent: " + forbidden)

# No manual touch hooks are allowed; Cocos keeps its original coordinate path.
for method in (
    "handleTouchesBegin(",
    "handleTouchesMove(",
    "handleTouchesEnd(",
    "handleTouchesCancel(",
):
    if method in source[source.index("class $modify(BetterVisualsScissorHook"):]:
        raise SystemExit("BetterVisuals must not override " + method)

print("Native-buffer Render Scale contract passed: no Cocos frame, viewport, or touch-coordinate changes.")
