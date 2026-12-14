#pragma once
#include <vulkan/vulkan.h>
#include <cstdint>
#include <mutex>
#include <string>
namespace bv::render {
class VulkanSwappy;
struct VulkanDeviceInfo {
    std::string name, driver;
    std::uint32_t apiVersion = 0, vendorID = 0, deviceID = 0;
    std::uint32_t graphicsQueueFamily = UINT32_MAX, computeQueueFamily = UINT32_MAX;
    bool supportsGraphics = false, supportsCompute = false;
};
class VulkanRuntime final {
public:
    VulkanRuntime() = default;
    ~VulkanRuntime();
    VulkanRuntime(const VulkanRuntime&) = delete;
    VulkanRuntime& operator=(const VulkanRuntime&) = delete;
    // Legacy independent Vulkan runtime. Excluded from the Android mod build;
    // game feature work must use the borrowed ANGLE device bridge.
    bool initialize(std::string& error, VulkanSwappy* swappy = nullptr);
    void shutdown();
    bool ready() const;
    VulkanDeviceInfo deviceInfo() const;
    VkInstance instance() const;
    VkPhysicalDevice physicalDevice() const;
    VkDevice device() const;
    VkQueue graphicsQueue() const;
    VkQueue computeQueue() const;
    VkCommandPool graphicsCommandPool() const;
    VkCommandBuffer immediateCommandBuffer() const;
    bool executeImmediate(void (*record)(VkCommandBuffer, void*), void* userData, std::string& error);
private:
    void shutdownUnlocked();
    mutable std::mutex m_mutex;
    VkInstance m_instance = VK_NULL_HANDLE;
    VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
    VkDevice m_device = VK_NULL_HANDLE;
    VkQueue m_graphicsQueue = VK_NULL_HANDLE, m_computeQueue = VK_NULL_HANDLE;
    VkCommandPool m_graphicsCommandPool = VK_NULL_HANDLE;
    VkCommandBuffer m_immediateCommandBuffer = VK_NULL_HANDLE;
    VkFence m_immediateFence = VK_NULL_HANDLE;
    VulkanDeviceInfo m_info{};
};
} // namespace bv::render
