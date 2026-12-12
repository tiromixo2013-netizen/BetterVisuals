from pathlib import Path


def main() -> None:
    root = Path(__file__).resolve().parents[1]
    cmake = (root / "CMakeLists.txt").read_text(encoding="utf-8")
    runtime_h = (root / "src/render/VulkanRuntime.hpp").read_text(encoding="utf-8")
    runtime_cpp = (root / "src/render/VulkanRuntime.cpp").read_text(encoding="utf-8")
    image_h = (root / "src/render/VulkanImage.hpp").read_text(encoding="utf-8")
    image_cpp = (root / "src/render/VulkanImage.cpp").read_text(encoding="utf-8")
    main = (root / "src/main.cpp").read_text(encoding="utf-8")
    swapchain = (root / "src/render/VulkanSwapchain.cpp").read_text(encoding="utf-8")
    swappy = (root / "src/render/VulkanSwappy.cpp").read_text(encoding="utf-8")
    mod = (root / "mod.json").read_text(encoding="utf-8")

    assert '"version": "2.4.5"' in mod
    assert "VK_API_VERSION_1_1" in runtime_cpp
    assert "VK_VERSION_MINOR(loaderVersion) < 1" in runtime_cpp
    assert "VK_QUEUE_GRAPHICS_BIT" in runtime_cpp
    assert "VK_QUEUE_COMPUTE_BIT" in runtime_cpp
    assert "vkCreateCommandPool" in runtime_cpp
    assert "vkAllocateCommandBuffers" in runtime_cpp
    assert "VK_FENCE_CREATE_SIGNALED_BIT" in runtime_cpp
    assert "vkQueueSubmit" in runtime_cpp
    assert "executeImmediate" in runtime_h
    assert "VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT" in image_cpp
    assert "vkGetImageMemoryRequirements" in image_cpp
    assert "vkAllocateMemory" in image_cpp
    assert "vkBindImageMemory" in image_cpp
    assert "vkCreateImageView" in image_cpp
    assert "VulkanImage" in image_h
    assert "g_vulkanRuntime.initialize(vulkanError, &g_vulkanSwappy)" in main
    assert "loadAndroidSwappyVulkanRuntime();" in main
    assert "requiredDeviceExtensions(chosen)" in runtime_cpp
    assert "Cocos/GLES presentation remains active until native renderer validation" in main
    assert "loadAndroidSwappyVulkanRuntime();" in main
    assert "BV_ANDROID_API_LEVEL LESS 24" in cmake
    assert "find_library(VULKAN_LIBRARY NAMES vulkan REQUIRED)" in cmake
    assert "VulkanRuntime.cpp" in cmake and "VulkanImage.cpp" in cmake
    assert "VK_KHR_android_surface" in runtime_cpp
    assert "VK_KHR_swapchain" in runtime_cpp
    assert "vkCreateAndroidSurfaceKHR" in swapchain
    assert "vkCreateSwapchainKHR" in swapchain
    assert "vkAcquireNextImageKHR" in swapchain
    assert "SwappyVk_queuePresent" in swappy
    assert "SwappyVk_setSwapIntervalNS" in swappy
    assert "SwappyVk_destroySwapchain" in swappy

    print("BetterVisuals Vulkan 1.1 foundation source checks passed (static only).")


if __name__ == "__main__":
    main()
