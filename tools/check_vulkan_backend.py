from pathlib import Path


def main() -> None:
    root = Path(__file__).resolve().parents[1]
    cmake = (root / "CMakeLists.txt").read_text(encoding="utf-8")
    angle = (root / "src/angle/FalkanaAngleRuntime.cpp").read_text(encoding="utf-8")
    mod = (root / "mod.json").read_text(encoding="utf-8")
    workflow = (root / ".github/workflows/vulkan-rebuild-android.yml").read_text(encoding="utf-8")
    stage_script = (root / "tools/stage_angle_runtime.sh").read_text(encoding="utf-8")
    shared_header = (root / "src/render/AngleSharedResourceBridge.hpp").read_text(encoding="utf-8")
    shared_cpp = (root / "src/render/AngleSharedResourceBridge.cpp").read_text(encoding="utf-8")

    # The game remains GLES -> the bundled ANGLE Vulkan backend.
    assert "/src/render/(Vulkan[^/]*|FeatureVulkanRuntime)" in cmake and "FeatureVulkanRuntime" in cmake
    assert "file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS src/*.cpp)" in cmake

    # Shared backing allocation is imported into ANGLE as EGLImage and fenced
    # through Android native-fence sync. No private ANGLE VkImage access is claimed.
    for token in ("AHardwareBuffer_allocate", "AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE",
                  "AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT", "eglGetNativeClientBufferANDROID",
                  "eglCreateImageKHR", "glEGLImageTargetTexture2DOES"):
        assert token in shared_cpp
    for token in ("eglCreateSyncKHR", "eglDupNativeFenceFDANDROID",
                  "EGL_SYNC_NATIVE_FENCE_ANDROID", "eglWaitSyncKHR"):
        assert token in shared_cpp
    assert "AHardwareBuffer* hardwareBuffer()" in shared_header
    assert "exportNativeFenceFd()" in shared_header
    assert "waitNativeFenceFd(int fd)" in shared_header

    for token in ("FALKANA_EGL_PLATFORM_ANGLE_TYPE_VULKAN",
                  "FALKANA_EGL_PLATFORM_ANGLE_DEVICE_TYPE_HARDWARE",
                  "installAngleEglHooks()", "stageAndLoadAngleRuntime()",
                  "isPinnedArm64Elf"):
        assert token in angle
    for name in ("libEGL_angle.so", "libGLESv2_angle.so",
                 "libGLESv1_CM_angle.so", "libfeature_support_angle.so"):
        assert name in angle and name in stage_script
    assert '"resources/angle"' in mod
    assert "stage_angle_runtime.sh" in workflow
    assert "ANGLE_RUNTIME_REV=5357b786820c7024f1a157c949b27c4d862e1087" in stage_script
    assert "readelf -h" in stage_script
    assert "resources/swappy" not in mod
    assert "Swappy" not in workflow

    print("ANGLE routing + AHardwareBuffer/EGLImage/native-fence bridge static checks passed.")


if __name__ == "__main__":
    main()
