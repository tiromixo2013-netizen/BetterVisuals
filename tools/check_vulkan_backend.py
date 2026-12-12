from pathlib import Path


def main() -> None:
    root = Path(__file__).resolve().parents[1]
    cmake = (root / "CMakeLists.txt").read_text(encoding="utf-8")
    main_cpp = (root / "src/main.cpp").read_text(encoding="utf-8")
    angle = (root / "src/angle/FalkanaAngleRuntime.cpp").read_text(encoding="utf-8")
    mod = (root / "mod.json").read_text(encoding="utf-8")
    workflow = (root / ".github/workflows/vulkan-rebuild-android.yml").read_text(encoding="utf-8")
    stage_script = (root / "tools/stage_angle_runtime.sh").read_text(encoding="utf-8")
    feature_runtime = (root / "src/render/FeatureVulkanRuntime.cpp").read_text(encoding="utf-8")

    # ANGLE must own all Vulkan objects. The Geode feature layer must not
    # create a second instance/device, own command pools, or submit queues.
    assert '"/src/render/Vulkan[^/]*\\\\.cpp$"' in cmake
    assert "FeatureVulkanRuntime.cpp" in cmake
    assert "ArmAsrFfxmResourceBridge.cpp" in cmake
    assert '"/src/render/ArmAsrGles[^/]*\\\\.cpp$"' in cmake
    assert "FeatureVulkanRuntime.hpp" not in main_cpp
    assert "g_featureVulkanRuntime" not in main_cpp
    assert "vkCreateInstance" not in main_cpp
    assert "vkCreateDevice" not in main_cpp
    assert "vkQueueSubmit" not in main_cpp
    assert "find_library(BV_VULKAN_LIBRARY vulkan REQUIRED)" not in cmake
    assert "add_subdirectory(third_party/ArmASR" not in cmake
    assert "vkCreateInstance" in feature_runtime and "vkCreateDevice" in feature_runtime
    assert "vkQueueSubmit" in feature_runtime
    assert "Vulkan 1.1" in (root / "docs/VULKAN_REBUILD.md").read_text(encoding="utf-8")
    assert "ANGLE is the sole owner" in (root / "docs/VULKAN_REBUILD.md").read_text(encoding="utf-8")
    assert "Arm ASR Vulkan is not yet integrated or running" in (root / "docs/VULKAN_REBUILD.md").read_text(encoding="utf-8")

    # ANGLE remains selected for the game's GLES context and runtime packaging.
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
    assert 'ANGLE_REV="c760e700bbbb30f92e928f02e30e12e0e0b1876c"' in stage_script
    assert 'ANGLE_CORE_LIBRARIES=CUSTOM_BUILD' in stage_script
    assert "CUSTOM_BUILD" in stage_script
    assert "curl " not in stage_script
    assert "CUSTOM_LIBS=(" in stage_script
    assert "readelf -h" in stage_script
    assert "resources/swappy" not in mod
    assert "Swappy" not in workflow

    print("BetterVisuals ANGLE ownership boundary and runtime packaging checks passed (static only).")


if __name__ == "__main__":
    main()
