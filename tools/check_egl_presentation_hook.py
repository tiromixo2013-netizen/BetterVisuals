from pathlib import Path


def main() -> None:
    root = Path(__file__).resolve().parents[1]
    source = (root / "src/main.cpp").read_text(encoding="utf-8")
    cmake = (root / "CMakeLists.txt").read_text(encoding="utf-8")

    assert '#include "render/VulkanRuntime.hpp"' not in source
    assert '#include "render/VulkanSwappy.hpp"' not in source
    assert "g_vulkanRuntime" not in source
    assert '#include <EGL/egl.h>' in source
    assert '#include <EGL/eglext.h>' in source
    assert "EGLBoolean betterVisualsEglSwapBuffers(EGLDisplay display, EGLSurface surface)" in source
    assert "eglGetCurrentContext()" in source
    assert "eglGetCurrentDisplay()" in source
    assert "eglGetCurrentSurface(EGL_DRAW)" in source
    assert "frame processing remains disabled" in source
    detour = source.split("EGLBoolean betterVisualsEglSwapBuffers", 1)[1].split(
        "void installAndroidEglSwapHook", 1
    )[0]
    assert detour.count("eglSwapBuffers(display, surface)") == 3
    assert "presentGeneratedFrame()" in detour
    assert "g_androidFrameHistory.generate(factor)" in detour
    assert "g_androidFrameHistory.presentAfmeFrame()" in detour
    assert "g_glesMultiFgMultiplier" in detour
    assert "scheduleRealFrame" in detour
    assert "scheduleGeneratedFrame" in detour
    assert "EGL_ANDROID_presentation_time" in source
    assert "m_period * clampedFactor" in source
    assert "Submit the real frame first." in detour
    assert "shouldGenerateOnThisInterval" in detour
    assert "supportsAndroidPresentationTime(display)" in detour
    assert "frameGenerationEnabled" in detour
    real_swap_index = detour.index("EGLBoolean const realSwapResult = eglSwapBuffers(display, surface)")
    generate_index = detour.index("g_androidFrameHistory.generate(factor)")
    present_index = detour.index("presentGeneratedFrame()")
    assert real_swap_index < generate_index < present_index
    assert "presentNativeFrame()" not in detour
    assert "per-thread chain index" in detour
    assert "Mod::get()->hook(" in source
    assert "tulip::hook::TulipConvention::Cdecl" in source
    assert "installAndroidEglSwapHook();" in source
    # Feature execution is disabled at the Geode layer until ANGLE's internal
    # Vulkan bridge exists. No private Vulkan device or GLES ASR backend.
    assert '/src/render/FeatureVulkanRuntime\\\\.cpp
    assert "find_library(BV_VULKAN_LIBRARY vulkan REQUIRED)" not in cmake
    assert "target_link_libraries(${PROJECT_NAME} EGL android dl Arm_ASR_api)" in cmake
    assert "g_featureVulkanRuntime" not in source
    assert "vkCreateInstance" not in source
    assert "vkCreateDevice" not in source
    assert "vkQueueSubmit" not in source

    print("Android EGL real-first predictive presentation checks passed (static only).")


if __name__ == "__main__":
    main()
 in cmake
    assert '/src/render/ArmAsrGles' in cmake
    assert '/src/render/ArmAsrFfxmResourceBridge\\\\.cpp
    assert "find_library(BV_VULKAN_LIBRARY vulkan REQUIRED)" not in cmake
    assert "target_link_libraries(${PROJECT_NAME} EGL android dl Arm_ASR_api)" in cmake
    assert "g_featureVulkanRuntime" not in source
    assert "vkCreateInstance" not in source
    assert "vkCreateDevice" not in source
    assert "vkQueueSubmit" not in source

    print("Android EGL real-first predictive presentation checks passed (static only).")


if __name__ == "__main__":
    main()
 in cmake
    assert "find_library(BV_VULKAN_LIBRARY vulkan REQUIRED)" not in cmake
    assert "target_link_libraries(${PROJECT_NAME} EGL android dl Arm_ASR_api)" in cmake
    assert "g_featureVulkanRuntime" not in source
    assert "vkCreateInstance" not in source
    assert "vkCreateDevice" not in source
    assert "vkQueueSubmit" not in source

    print("Android EGL real-first predictive presentation checks passed (static only).")


if __name__ == "__main__":
    main()
