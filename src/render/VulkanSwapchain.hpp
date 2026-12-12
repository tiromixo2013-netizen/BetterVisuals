#pragma once

#ifdef GEODE_IS_ANDROID
#ifndef VK_USE_PLATFORM_ANDROID_KHR
#define VK_USE_PLATFORM_ANDROID_KHR
#endif
#include <android/native_window.h>
#include <vulkan/vulkan.h>
#include <cstdint>
#include <string>
#include <vector>
#include "VulkanRuntime.hpp"
#include "VulkanSwappy.hpp"

namespace bv::render {

// Android presentation surface and swapchain. The game renderer must record
// commands into the acquired image before calling present().
class VulkanSwapchain final {
public:
    VulkanSwapchain() = default;
    ~VulkanSwapchain();
    VulkanSwapchain(VulkanSwapchain const&) = delete;
    VulkanSwapchain& operator=(VulkanSwapchain const&) = delete;

    bool create(VulkanRuntime& runtime, ANativeWindow* window,
                bool preferLowLatency, std::string& error);
    bool attachSwappy(VulkanSwappy& swappy, JNIEnv* env, jobject activity,\n                      std::uint64_t swapIntervalNs, std::string& error);\n    VkResult acquire(std::uint64_t timeoutNs, VkSemaphore signalSemaphore,
                     std::uint32_t& imageIndex) const;
    VkResult present(VkQueue queue, std::uint32_t imageIndex,
                     VkSemaphore waitSemaphore, VulkanSwappy* swappy = nullptr) const;
    void destroy(VulkanSwappy* swappy = nullptr);
    VkSurfaceKHR surface() const { return m_surface; }
    VkSwapchainKHR handle() const { return m_swapchain; }
    VkFormat format() const { return m_format; }\n    VkQueue presentQueue() const { return m_presentQueue; }\n    std::uint32_t queueFamily() const { return m_queueFamily; }
    VkExtent2D extent() const { return m_extent; }
    std::vector<VkImage> const& images() const { return m_images; }
    std::uint32_t imageCount() const { return static_cast<std::uint32_t>(m_images.size()); }
    bool valid() const { return m_surface && m_swapchain && !m_images.empty(); }

private:
    VkInstance m_instance = VK_NULL_HANDLE;\n    VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
    VkDevice m_device = VK_NULL_HANDLE;
    VkQueue m_presentQueue = VK_NULL_HANDLE;\n    ANativeWindow* m_window = nullptr;
    VkSurfaceKHR m_surface = VK_NULL_HANDLE;
    VkSwapchainKHR m_swapchain = VK_NULL_HANDLE;
    VkFormat m_format = VK_FORMAT_UNDEFINED;
    VkColorSpaceKHR m_colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    VkExtent2D m_extent{0, 0};
    std::uint32_t m_queueFamily = UINT32_MAX;
    std::vector<VkImage> m_images;
};
} // namespace bv::render
#endif
