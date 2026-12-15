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
assert "STRICT_ANGLE_ON_COCOS_GLTHREAD_FRAMEWORK_EGL_ONLY_ON_OTHER_THREADS" in install
assert "gAngleHandoffEnabled.store(true)" in install
assert "patchCocosEglRelocations()" not in install
assert "isGlSurfaceViewThreadName(threadName)" in get_display
assert "FRAMEWORK_SYSTEM_EGL" in get_display
assert "FALKANA_ANGLE_STRICT status=FAIL_CLOSED" in get_display
assert "return EGL_NO_DISPLAY;" in get_display
assert "FALLBACK_TO_SYSTEM" not in get_display
# Identify Geometry Dash EGL calls from the Cocos module even if Android
# renames/recreates the render thread; game swaps must never use system EGL.
assert "bool isCocosModuleCaller(void* returnAddress)" in source
assert "isCocosModuleCaller(__builtin_return_address(0))" in source
assert "GAME_PRESENT_WITHOUT_ANGLE_CONTEXT" in source
assert "trackedGameSurface" in source
# Recreated Android GL threads must be rebound using the Cocos module caller,
# not rejected forever because the previous render-thread TID was stale.
assert "gGlThreadTid.exchange(tid)" in get_display
assert "FALKANA_ANGLE_THREAD_REBIND source=COCOS_EGL_CALL" in get_display
assert "rebindAngleGameThreadForKnownDisplay(cocosCaller, d, \"CREATE_WINDOW_SURFACE\")" in source
assert "rebindAngleGameThreadForKnownDisplay(cocosCaller, d, \"MAKE_CURRENT\")" in source
assert "FALKANA_ANGLE_LIFECYCLE event=DESTROY_SURFACE" in source
assert "FALKANA_ANGLE_LIFECYCLE event=DESTROY_CONTEXT" in source
assert "FALKANA_ANGLE_LIFECYCLE event=MAKE_CURRENT_UNBIND" in source
assert "FALKANA_ANGLE_LIFECYCLE event=TERMINATE_DISPLAY" in source
assert "const bool angleContextCurrent = isAngleContextCurrentThread();" in source
assert "SYSTEM_PRE_HANDOFF_DIAGNOSTIC" in source
assert "auto getString = angleContextCurrent" in source
assert "reinterpret_cast<GetString>(gAngleGlGetString)" in source
assert "angleContextCurrent ? dlsym(gAngleGlesHandle, name)" in source
assert "FALKANA_ANGLE_BACKEND_PROBE status=CONTEXT_VERIFIED backend=ANGLE_VULKAN" in source
assert "FALKANA_ANGLE_EGL_INITIALIZE success=" in source
assert "FALKANA_ANGLE_EGL_CREATE_CONTEXT success=" in source
assert "Do not rewrite shared function pointers while" in source
assert "if (!gAngle_eglGetProcAddress || !gAngleGetPlatformDisplayExt || !gAngleGlGetString)" in source
assert "FALKANA_ANGLE_PRIVATE_PROBE status=DISABLED reason=AVOID_SHARED_DISPLAY_TERMINATION" in source
assert "std::thread([] { runAnglePrivateVulkanProbe(); }).detach()" not in source
assert "GAME_DISPLAY_INITIALIZE_WITHOUT_ANGLE" in source
assert "GAME_CONTEXT_CREATE_WITHOUT_ANGLE" in source
assert "BLOCKED_STRICT" in source
assert "SYSTEM_DISABLED" in source
assert "static std::atomic<bool> angleBackendReported{false}" in source
assert "inspectCurrentContext();" in source
assert "gCocosCurrentDisplay.store(0)" in source
assert "gCocosCurrentContext.store(0)" in source
assert "gCocosCurrentSurface.store(0)" in source
assert "gCocosCurrentSurface.store(0)" in source
assert "gCocosCurrentContext.store(0)" in source
assert "gCocosCurrentDisplay.store(reinterpret_cast<std::uintptr_t>(angleDisplay))" in get_display
# Strict ANGLE must fail closed on the captured game thread even if Android
# gives that render thread a non-standard name (not containing "GLThread").
assert "angleExecutionThread || isAngleGameThread() || isGlSurfaceViewThreadName(currentThreadName())" in source
assert "!isGlSurfaceViewThreadName(threadName) && !isAngleGameThread()" in get_display
assert "FALKANA_ANGLE_STRICT status=FAIL_CLOSED" in source
assert "reason=GAME_CONTEXT_NOT_ANGLE" in source
assert "Never draw Geometry Dash with system GLES in strict ANGLE mode" in source
assert "stage=RUNTIME_LOAD reason=ANGLE_DSO_LOAD_FAILED game_rendering=BLOCKED system_gles_fallback=FORBIDDEN" in source
assert "status=CONTEXT_ACTIVE backend=ANGLE_VULKAN" in source
assert "patchCocosGlesRelocations()" in get_display
assert "gAngleGameThreadRouting.store(true)" in get_display

# Rendering/presentation must follow the EGL context actually current on the calling thread,
# not only the thread ID captured during initial GLSurfaceView setup.
assert "bool isAngleContextCurrentThread()" in source
assert "bool isAngleExecutionThread()" in source
assert "angleExecutionThread = isAngleExecutionThread()" in source
assert "context_verified=yes" in source
assert "FALKANA_ANGLE_WINDOW_SURFACE" in source
# After EGL make-current, independently verify the actual current display,
# draw/read surfaces, context, and drawable dimensions against the native window.
assert "FALKANA_ANGLE_POST_MAKE_CURRENT" in source
# The final Android compositor/scanout stage is verified only when the
# platform exposes EGL_ANDROID_get_frame_timestamps through ANGLE.
assert "EGL_ANDROID_get_frame_timestamps" in source
assert "EGL_ANGLE_timestamp_surface_attribute" in source
assert '"eglGetNextFrameIdANDROID"' in source
assert '"eglGetFrameTimestampsANDROID"' in source
assert '"eglQueryTimestampSupportedANDROID"' in source
assert "EGL_DISPLAY_PRESENT_TIME_ANDROID" in source or "kDisplayPresentTimeAndroid" in source
assert "DISPLAY_PRESENT_CONFIRMED" in source
assert "gAnglePendingFrameIds" in source
damage_present = source.split("EGLBoolean angleSwapBuffersWithDamage(", 1)[1].split(
    "EGLBoolean EGLAPIENTRY falkana_eglSwapBuffersWithDamageKHR", 1
)[0]
assert "gAngleGetNextFrameIdAndroid(d, s, &submittedFrameId)" in damage_present
assert "queryPreviousAngleFrameTimestamp(d, s)" in damage_present
assert "DISPLAY_PRESENT_CONFIRMED" in source
assert "gAngleGetFrameTimestampSupportedAndroid" not in source
assert "gAngle_eglGetCurrentDisplay()" in source
assert "gAngle_eglGetCurrentSurface(EGL_DRAW)" in source
assert "gAngle_eglGetCurrentSurface(EGL_READ)" in source
assert "handles_match={}" in source
assert "size_match={}" in source
assert "gAngleLastNativeVisual" in source
assert "gAngleLastWindowFormat" in source
assert "ANativeWindow_getWidth(nativeWindow)" in source
assert "ANativeWindow_getHeight(nativeWindow)" in source
assert "ANativeWindow_getFormat(nativeWindow)" in source
assert "EGL_WIDTH, &surfaceWidth" in source
assert "EGL_HEIGHT, &surfaceHeight" in source
assert "FALKANA_ANGLE_STRICT status=FAIL_CLOSED stage=WINDOW_SURFACE" in source
assert "backend=ANGLE_VULKAN" in source
assert "const bool angleContextCurrent = isAngleContextCurrentThread();" in source
assert "const bool angleDispatchReady = gAngleGlesDispatchReady.load();" in source
assert "THREAD_ID_IS_DIAGNOSTIC_ONLY" in source
assert "FALKANA_FRAME_STATE_PROBE" in source
assert "logAngleFrameStateProbe(probeFrame)" in source
assert "GL_FRAMEBUFFER_BINDING" in source or "0x8CA6" in source
assert '"eglSwapBuffers"' in source
assert "falkana_eglSwapBuffersWithDamageKHR" in source
assert "falkana_eglSwapBuffersWithDamageEXT" in source
assert "eglSwapBuffersWithDamageKHR" in source
assert "eglSwapBuffersWithDamageEXT" in source
assert "FALKANA_ANGLE_EGL_PRESENT path=eglSwapBuffers" in source
assert "FRAMEWORK_EGL_PRESENT path={}" in source
assert "FRAMEWORK_DAMAGE_SWAP_ENTRYPOINT_MISSING" in source
assert "cocosCaller || trackedGameSurface || isGlSurfaceViewThreadName(currentThreadName())" in source
assert "gSystem_eglGetProcAddress(entry)" in source
assert "FALKANA_COCOS_FRAME sequence=" in source
assert "gAngleEglDamageSwapCalls" in source

# RELRO-safe GLES relocation transaction remains mandatory before ANGLE dispatch.
gles_patch = source.split("bool patchCocosGlesRelocations() {", 1)[1].split(
    "void auditCocosGlesGot()", 1
)[0]
assert "mprotect(" in gles_patch
assert "PROT_WRITE" in gles_patch
assert "final_permissions=RESTORED" in gles_patch or "mprotect" in gles_patch

assert "diagnosticGlesTarget(name, target)" in source
assert "falkanaGlDrawElements" in source
assert "falkanaGlDrawArrays" in source
assert "FALKANA_GL_DRAW_DIAGNOSTIC frame=" in source
assert "gDiagCompileShader" in source
assert "FALKANA_FRAME_PIXEL_READBACK" in source
assert "enabled_5_single_pixel_samples" in source
assert "glReadPixels" in source
assert "points[]" in source
assert "readback=disabled" not in source

print("GLThread-selective ANGLE EGL routing + bounded post-draw pixel readback diagnostics passed (static only).")
