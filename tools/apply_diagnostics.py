#!/usr/bin/env python3
"""Diagnostic branch only: black-screen probe + Arm ASR fix/self-test."""
from pathlib import Path


def edit(path, anchor, text, mode):
    p = Path(path)
    s = p.read_text()
    if s.count(anchor) != 1:
        raise SystemExit(f"{path}: anchor count {s.count(anchor)}: {anchor!r}")
    new = {"before": text + anchor, "after": anchor + text}[mode]
    p.write_text(s.replace(anchor, new, 1))


ASR = "src/render/ArmAsrVulkanRuntime.cpp"
ANGLE = "src/angle/FalkanaAngleRuntime.cpp"

edit(ASR, '#include "ArmAsrVulkanRuntime.hpp"\n', '#include <Geode/loader/Log.hpp>\n', "after")

# The patched FfxmDevice requires these four fields; they were never set.
edit(ASR, "    deviceContext.vkDeviceProcAddr = angle.deviceProcAddr();\n", r'''    deviceContext.vkInstance = angle.instance();
    deviceContext.vkInstanceProcAddr = angle.instanceProcAddr();
    deviceContext.vkEnabledDeviceExtensions = angle.enabledDeviceExtensions();
    deviceContext.vkEnabledFeatures = angle.enabledFeatures();
    geode::log::info("DIAG_ASR inputs instance={} extensions={} features={}",
        deviceContext.vkInstance != VK_NULL_HANDLE,
        deviceContext.vkEnabledDeviceExtensions != nullptr,
        deviceContext.vkEnabledFeatures != nullptr);
''', "after")

edit(ASR, "    if (!device) return false;\n",
     '    geode::log::info("DIAG_ASR ffxm_device={}", device != nullptr);\n', "before")

edit(ASR, "    if (interfaceResult != arm::FFXM_OK) {\n",
     '    geode::log::info("DIAG_ASR interface_result={}", static_cast<int>(interfaceResult));\n', "before")

edit(ASR, "    if (contextResult != arm::FFXM_OK)\n        return false;\n",
     '    geode::log::info("DIAG_ASR context_result={}", static_cast<int>(contextResult));\n', "before")

edit(ANGLE, 'log::info("FALKANA_ARM_ASR_VULKAN_BACKEND status=READY interface=OFFICIAL_FFXM command_buffer=READY effect_context=LAZY device_owner=ANGLE");\n', r'''                    log::info("DIAG_ASR context_test=START");
                    const bool asrContext = gArmAsrVulkanRuntime.createEffectContext(
                        static_cast<uint32_t>(asrWidth * 0.67f), static_cast<uint32_t>(asrHeight * 0.67f),
                        static_cast<uint32_t>(asrWidth), static_cast<uint32_t>(asrHeight));
                    log::info("DIAG_ASR context_test={}", asrContext ? "PASS" : "FAIL");
                    gArmAsrVulkanRuntime.invalidateFrameResources();
''', "after")

edit(ANGLE, "EGLBoolean EGLAPIENTRY falkana_eglSwapBuffers(", r'''void diagBlackScreen(EGLDisplay d, EGLSurface s) {
    static unsigned frame = 0;
    ++frame;
    auto sym = [](char const* n) { return dlsym(gAngleGlesHandle, n); };
    auto getError = reinterpret_cast<decltype(&::glGetError)>(sym("glGetError"));
    auto readPixels = reinterpret_cast<decltype(&::glReadPixels)>(sym("glReadPixels"));
    auto getFloat = reinterpret_cast<decltype(&::glGetFloatv)>(sym("glGetFloatv"));
    auto clearColor = reinterpret_cast<decltype(&::glClearColor)>(sym("glClearColor"));
    auto clear = reinterpret_cast<decltype(&::glClear)>(sym("glClear"));
    if (!getError || !readPixels || !getFloat || !clearColor || !clear) return;

    if (frame == 1 || frame % 120 == 0) {
        const unsigned error = getError();
        log::info("DIAG_GL frame={} error=0x{:x}", frame, error);
        EGLint w = 0, h = 0;
        gAngle_eglQuerySurface(d, s, EGL_WIDTH, &w);
        gAngle_eglQuerySurface(d, s, EGL_HEIGHT, &h);
        const int points[5][2] = {{w / 2, h / 2}, {w / 4, h / 4}, {3 * w / 4, h / 4},
                                  {w / 4, 3 * h / 4}, {3 * w / 4, 3 * h / 4}};
        for (auto const& pt : points) {
            unsigned char px[4]{};
            readPixels(pt[0], pt[1], 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
            log::info("DIAG_PIXEL frame={} x={} y={} rgba={},{},{},{}",
                frame, pt[0], pt[1], px[0], px[1], px[2], px[3]);
        }
    }
    if (frame >= 300 && frame < 480) {
        float old[4]{};
        getFloat(GL_COLOR_CLEAR_VALUE, old);
        clearColor(1.f, 0.f, 0.f, 1.f);
        clear(GL_COLOR_BUFFER_BIT);
        clearColor(old[0], old[1], old[2], old[3]);
        if (frame == 300) log::info("DIAG_RED_TEST active frames=300-479");
    }
}

''', "before")

edit(ANGLE, "    inspectAnglePresentationState(d, s);\n",
     "    if (gameThreadRoute) diagBlackScreen(d, s);\n", "after")
print("Diagnostics applied")
