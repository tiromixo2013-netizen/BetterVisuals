from pathlib import Path


def main() -> None:
    root = Path(__file__).resolve().parents[1]
    cmake = (root / "CMakeLists.txt").read_text(encoding="utf-8")
    main_cpp = (root / "src/main.cpp").read_text(encoding="utf-8")
    backend = (root / "src/render/ArmAsrGlesBackend.cpp").read_text(encoding="utf-8")

    # The current Android target is native GLES; ANGLE/Vulkan are not part of it.
    assert "find_library(BV_VULKAN_LIBRARY" not in cmake
    assert "BV_VULKAN_LIBRARY" not in cmake
    assert "target_link_libraries(${PROJECT_NAME} EGL android dl Arm_ASR_api)" in cmake
    assert "add_subdirectory(third_party/ArmASR" in cmake
    assert "UnifiedVulkanResourceManager" not in main_cpp
    assert "UnifiedVulkanResourceManager" in cmake  # explicitly excluded from the source glob
    assert "FalkanaAngleRuntime.cpp" in cmake  # explicitly removed on non-Android builds
    assert "FeatureVulkanRuntime" in cmake  # explicitly excluded from the source glob

    # Do not claim Arm ASR is active while GLES pipeline creation is fail-closed.
    assert "return arm::FFXM_ERROR_BACKEND_API_ERROR;" in backend
    assert "createComputePipeline" in backend
    assert "createGraphicsPipeline" in backend

    print("Native GLES-only build configuration checks passed (static only).")


if __name__ == "__main__":
    main()
