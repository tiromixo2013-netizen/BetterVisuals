from pathlib import Path


def main() -> None:
    root = Path(__file__).resolve().parents[1]
    cmake = (root / "CMakeLists.txt").read_text(encoding="utf-8")
    main_cpp = (root / "src/main.cpp").read_text(encoding="utf-8")
    angle = (root / "src/angle/FalkanaAngleRuntime.cpp").read_text(encoding="utf-8")
    mod = (root / "mod.json").read_text(encoding="utf-8")
    workflow = (root / ".github/workflows/vulkan-rebuild-android.yml").read_text(encoding="utf-8")
    stage_script = (root / "tools/stage_angle_runtime.sh").read_text(encoding="utf-8")

    # ANGLE owns the game's Vulkan device and GLES presentation route.
    # No standalone Vulkan instance/device/queue may be initialized by the mod.
    assert '"/src/render/Vulkan[^/]*\\\\.cpp$"' in cmake
    assert '"/src/render/FeatureVulkanRuntime\\\\.cpp$"' in cmake
    assert "FeatureVulkanRuntime.hpp" not in main_cpp
    assert "g_featureVulkanRuntime" not in main_cpp
    assert "g_vulkanRuntime" not in main_cpp
    assert '#include "render/VulkanRuntime.hpp"' not in main_cpp
    assert "VulkanSwappy.hpp" not in main_cpp
    feature_runtime = (root / "src/render/FeatureVulkanRuntime.cpp").read_text(encoding="utf-8")
    assert "vkCreateInstance" in feature_runtime and "vkCreateDevice" in feature_runtime
    assert "FeatureVulkanRuntime.cpp" in cmake
    assert "find_library(BV_VULKAN_LIBRARY vulkan REQUIRED)" in cmake

    # The unified registry is compiled by the src/*.cpp glob and receives
    # the existing CPU-side motion/depth histories at the scene-frame boundary.
    manager_h = (root / "src/render/UnifiedVulkanResourceManager.hpp").read_text(encoding="utf-8")
    manager_cpp = (root / "src/render/UnifiedVulkanResourceManager.cpp").read_text(encoding="utf-8")
    assert "UnifiedVulkanResourceManager.hpp" in main_cpp
    assert "g_unifiedVulkanResources.publishAuxiliaryFrame(shared, publishError)" in main_cpp
    assert "g_unifiedVulkanResources.invalidateHistory()" in main_cpp
    assert "bindBorrowedDevice" in manager_h and "registerBorrowedResource" in manager_h
    assert "registerTechnology" in manager_h and "getAuxiliaryFrame" in manager_h
    assert "vkCreateInstance" not in manager_cpp and "vkCreateDevice" not in manager_cpp
    assert "vkDestroyDevice" not in manager_cpp and "vkDestroyInstance" not in manager_cpp
    assert "ValidApproximate" in manager_h and "requiresCompleteMotion" in manager_h and "requiresCompleteMotion" in manager_cpp
    assert "requiresGeometricDepth" in manager_cpp
    assert "updateBufferState" in manager_cpp
    assert "addFramePass" in manager_cpp and "buildExecutionOrder" in manager_cpp
    assert "Frame graph contains a dependency cycle" in manager_cpp
    assert "m_passes.clear()" in manager_cpp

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
    assert "ANGLE_RUNTIME_REV=9a0834cc8a5f3427dae2f6e87de4dfae50cb781c" in stage_script
    assert "readelf -h" in stage_script
    assert "readelf -d" in stage_script and "libvulkan.so" in stage_script
    assert "sha256sum" in stage_script
    assert "resources/swappy" not in mod
    assert "Swappy" not in workflow

    print("BetterVisuals ANGLE Vulkan routing and packaging checks passed (static only).")


if __name__ == "__main__":
    main()
