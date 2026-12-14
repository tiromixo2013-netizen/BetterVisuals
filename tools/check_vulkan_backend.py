from pathlib import Path


def main() -> None:
    root = Path(__file__).resolve().parents[1]
    cmake = (root / "CMakeLists.txt").read_text(encoding="utf-8")
    main_cpp = (root / "src/main.cpp").read_text(encoding="utf-8")
    angle = (root / "src/angle/FalkanaAngleRuntime.cpp").read_text(encoding="utf-8")
    mod = (root / "mod.json").read_text(encoding="utf-8")
    workflow = (root / ".github/workflows/vulkan-rebuild-android.yml").read_text(encoding="utf-8")
    stage_script = (root / "tools/stage_angle_runtime.sh").read_text(encoding="utf-8")

    # ANGLE remains the game's GLES presentation backend. The experimental
    # standalone Vulkan device is intentionally dormant until safe interop exists.
    assert '"/src/render/Vulkan[^/]*\\\\.cpp$"' in cmake
    assert '"/src/render/FeatureVulkanRuntime\\\\.cpp$"' in cmake
    assert "g_vulkanRuntime" not in main_cpp
    assert '#include "render/VulkanRuntime.hpp"' not in main_cpp
    assert "VulkanSwappy.hpp" not in main_cpp
    assert "FeatureVulkanRuntime.hpp" not in main_cpp
    assert "g_featureVulkanRuntime" not in main_cpp
    assert "experimental standalone Vulkan device stays dormant by default" in main_cpp
    assert "VK_API_VERSION_1_1" in (root / "src/render/FeatureVulkanRuntime.cpp").read_text(encoding="utf-8")
    assert "find_library(BV_VULKAN_LIBRARY vulkan REQUIRED)" in cmake
    feature_runtime = (root / "src/render/FeatureVulkanRuntime.cpp").read_text(encoding="utf-8")
    feature_header = (root / "src/render/FeatureVulkanRuntime.hpp").read_text(encoding="utf-8")
    assert "VK_API_VERSION_1_1" in feature_runtime
    assert "vkCreateInstance" in feature_runtime and "vkCreateDevice" in feature_runtime
    assert "vkQueueSubmit" in feature_runtime and "vkBeginCommandBuffer" in feature_runtime
    assert "VK_ANDROID_external_memory_android_hardware_buffer" in feature_runtime
    assert "supportsAndroidHardwareBufferInterop" in feature_header
    assert "m_supportsAndroidHardwareBuffer" in feature_runtime
    assert "g_featureVulkanRuntime.initialize()" not in main_cpp

    # ANGLE receives an explicit Vulkan backend selection for the game GL thread.
    assert "FALKANA_EGL_PLATFORM_ANGLE_TYPE_VULKAN" in angle
    assert "FALKANA_EGL_PLATFORM_ANGLE_DEVICE_TYPE_HARDWARE" in angle
    assert "FALKANA_EGL_PLATFORM_ANGLE_DEBUG_LAYERS_ENABLED" in angle
    assert "device=HARDWARE" in angle
    assert "validation_layers=OFF" in angle
    assert "gAngleGetPlatformDisplayExt" in angle
    assert "installAngleEglHooks()" in angle
    assert "stageAndLoadAngleRuntime()" in angle
    assert "GLTHREAD_ONLY" in angle
    assert "isPinnedArm64Elf" in angle

    # Four official ANGLE runtime libraries are packaged as Geode resources.
    for name in (
        "libEGL_angle.so",
        "libGLESv2_angle.so",
        "libGLESv1_CM_angle.so",
        "libfeature_support_angle.so",
    ):
        assert name in angle
        assert name in stage_script
    assert '"resources/angle"' in mod
    assert "stage_angle_runtime.sh" in workflow
    assert "ANGLE_RUNTIME_REV=5357b786820c7024f1a157c949b27c4d862e1087" in stage_script
    assert "readelf -h" in stage_script
    assert "resources/swappy" not in mod
    assert "Swappy" not in workflow

    print("BetterVisuals ANGLE Vulkan routing and packaging checks passed (static only).")


if __name__ == "__main__":
    main()
