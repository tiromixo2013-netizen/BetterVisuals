from pathlib import Path


def main() -> None:
    root = Path(__file__).resolve().parents[1]
    cmake = (root / "CMakeLists.txt").read_text(encoding="utf-8")
    main_cpp = (root / "src/main.cpp").read_text(encoding="utf-8")
    angle = (root / "src/angle/FalkanaAngleRuntime.cpp").read_text(encoding="utf-8")
    mod = (root / "mod.json").read_text(encoding="utf-8")
    workflow = (root / ".github/workflows/vulkan-rebuild-android.yml").read_text(encoding="utf-8")
    stage_script = (root / "tools/stage_angle_runtime.sh").read_text(encoding="utf-8")

    # The mod must not create or submit work on a private Vulkan device.
    assert "FeatureVulkanRuntime" not in main_cpp
    assert "g_featureVulkanRuntime" not in main_cpp
    assert "g_featureVulkanRuntime.initialize()" not in main_cpp
    assert '"/src/render/FeatureVulkanRuntime\\\\.cpp$"' in cmake
    assert '"/src/render/ArmAsrGles[^/]*\\\\.cpp$"' in cmake
    assert '"/src/render/ArmAsrFfxmResourceBridge\\\\.cpp$"' in cmake
    assert "find_library(BV_VULKAN_LIBRARY vulkan REQUIRED)" not in cmake
    assert "vkCreateInstance" not in main_cpp
    assert "vkCreateDevice" not in main_cpp
    assert "vkQueueSubmit" not in main_cpp

    # The ASR API is retained, but neither the GLES backend nor the standalone
    # Vulkan backend is built into the Geode mod.
    assert "FFXM_REMOVE_ARM_ASR_VK_STANDALONE_BACKEND ON" in cmake
    asr_gles = (root / "src/render/ArmAsrGlesBackend.cpp").read_text(encoding="utf-8")
    assert "return arm::FFXM_ERROR_BACKEND_API_ERROR" in asr_gles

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
