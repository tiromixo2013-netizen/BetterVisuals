#pragma once

#ifdef GEODE_IS_ANDROID
#include <android/native_window.h>
#include <jni.h>
#include <vulkan/vulkan.h>
#include <cstdint>
#include <string>
#include <vector>

namespace bv::render {

// Runtime-loaded AndroidX Frame Pacing (AGDK) Vulkan API.
// The library is packaged as a Geode resource; no GL/EGL Swappy entrypoints are used.
class VulkanSwappy final {
public:
    VulkanSwappy() = default;
    ~VulkanSwappy();
    VulkanSwappy(VulkanSwappy const&) = delete;
    VulkanSwappy& operator=(VulkanSwappy const&) = delete;

    bool load(std::string const& absoluteLibraryPath, std::string& error);
    std::vector<std::string> requiredDeviceExtensions(VkPhysicalDevice physicalDevice) const;
    bool attach(JNIEnv* env, jobject activity, VkPhysicalDevice physicalDevice,
                VkDevice device, VkQueue presentQueue, std::uint32_t queueFamily,
                VkSwapchainKHR swapchain, ANativeWindow* window,
                std::uint64_t& refreshDurationNs, std::string& error);
    VkResult queuePresent(VkQueue queue, VkPresentInfoKHR const* presentInfo) const;
    void setSwapInterval(VkDevice device, VkSwapchainKHR swapchain,
                         std::uint64_t intervalNs) const;
    void destroySwapchain(VkDevice device, VkSwapchainKHR swapchain) const;
    bool loaded() const { return m_library != nullptr; }
    bool attached() const { return m_attached; }
    void unload();

private:
    void* m_library = nullptr;
    bool m_attached = false;
    using DetermineDeviceExtensions = void (*)(VkPhysicalDevice, std::uint32_t, VkExtensionProperties*, std::uint32_t*, char**);
    using SetQueueFamilyIndex = void (*)(VkDevice, VkQueue, std::uint32_t);
    using InitAndGetRefresh = bool (*)(JNIEnv*, jobject, VkPhysicalDevice,
        VkDevice, VkSwapchainKHR, std::uint64_t*);
    using SetWindow = void (*)(VkDevice, VkSwapchainKHR, ANativeWindow*);
    using SetSwapInterval = void (*)(VkDevice, VkSwapchainKHR, std::uint64_t);
    using QueuePresent = VkResult (*)(VkQueue, VkPresentInfoKHR const*);
    using DestroySwapchain = void (*)(VkDevice, VkSwapchainKHR);
    DetermineDeviceExtensions m_determineDeviceExtensions = nullptr;
    SetQueueFamilyIndex m_setQueueFamilyIndex = nullptr;
    InitAndGetRefresh m_initAndGetRefresh = nullptr;
    SetWindow m_setWindow = nullptr;
    SetSwapInterval m_setSwapInterval = nullptr;
    QueuePresent m_queuePresent = nullptr;
    DestroySwapchain m_destroySwapchain = nullptr;
};

} // namespace bv::render
#endif
