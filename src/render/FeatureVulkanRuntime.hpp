#pragma once

#ifdef GEODE_IS_ANDROID
#include <vulkan/vulkan.h>

#include <cstdint>
#include <mutex>
#include <string>

namespace bv::render {

// Owns a Vulkan 1.1 compute-capable device for native feature work.
// This is deliberately separate from ANGLE: ANGLE does not expose its VkDevice
// or VkImage handles to the mod. No game texture is imported by this class yet.
class FeatureVulkanRuntime final {
public:
    FeatureVulkanRuntime() = default;
    ~FeatureVulkanRuntime();

    FeatureVulkanRuntime(const FeatureVulkanRuntime&) = delete;
    FeatureVulkanRuntime& operator=(const FeatureVulkanRuntime&) = delete;

    bool initialize();
    void reset();

    bool isReady() const { return m_device != VK_NULL_HANDLE; }
    // True when the selected GPU can import shared Android HardwareBuffers.
    // This is the capability gate for the future ANGLE/EGLImage <-> Vulkan bridge.
    bool supportsAndroidHardwareBufferInterop() const { return m_supportsAndroidHardwareBuffer; }
    VkInstance instance() const { return m_instance; }
    VkPhysicalDevice physicalDevice() const { return m_physicalDevice; }
    VkDevice device() const { return m_device; }
    VkQueue computeQueue() const { return m_computeQueue; }
    std::uint32_t computeQueueFamily() const { return m_computeQueueFamily; }
    VkCommandPool commandPool() const { return m_commandPool; }
    VkCommandBuffer commandBuffer() const { return m_commandBuffer; }
    std::string const& deviceName() const { return m_deviceName; }

    // Records one serialized compute command batch and waits for completion.
    // The caller records commands between beginCommands() and submitAndWait().
    bool beginCommands();
    bool submitAndWait();

private:
    mutable std::recursive_mutex m_mutex;
    VkInstance m_instance = VK_NULL_HANDLE;
    VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
    VkDevice m_device = VK_NULL_HANDLE;
    VkQueue m_computeQueue = VK_NULL_HANDLE;
    std::uint32_t m_computeQueueFamily = UINT32_MAX;
    VkCommandPool m_commandPool = VK_NULL_HANDLE;
    VkCommandBuffer m_commandBuffer = VK_NULL_HANDLE;
    VkFence m_fence = VK_NULL_HANDLE;
    std::string m_deviceName;
    bool m_supportsAndroidHardwareBuffer = false;
    bool m_recording = false;
    bool m_submitted = false;
};

} // namespace bv::render
#endif
