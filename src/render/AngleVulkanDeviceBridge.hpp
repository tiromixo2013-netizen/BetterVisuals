#pragma once

#if defined(GEODE_IS_ANDROID)
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <vulkan/vulkan.h>
#include <cstdint>

#ifndef EGL_NO_DEVICE_EXT
#define EGL_NO_DEVICE_EXT ((EGLDeviceEXT)0)
#endif

namespace bv::render {

// Non-owning view of ANGLE's existing Vulkan device. This class never creates
// or destroys VkInstance/VkDevice/VkQueue and never creates a second swapchain.
class AngleVulkanDeviceBridge final {
public:
    using GetProcAddress = __eglMustCastToProperFunctionPointerType (EGLAPIENTRYP)(const char*);
    using QueryString = const char* (EGLAPIENTRYP)(EGLDisplay, EGLint);

    bool initialize(EGLDisplay display, GetProcAddress getProcAddress, QueryString queryString);
    void reset();

    bool ready() const { return m_display != EGL_NO_DISPLAY && m_device != VK_NULL_HANDLE; }
    const char* failureReason() const { return m_failureReason; }
    EGLDisplay display() const { return m_display; }
    EGLDeviceEXT eglDevice() const { return m_eglDevice; }
    VkInstance instance() const { return m_instance; }
    VkPhysicalDevice physicalDevice() const { return m_physicalDevice; }
    VkDevice device() const { return m_device; }
    VkQueue queue() const { return m_queue; }
    std::uint32_t queueFamily() const { return m_queueFamily; }
    PFN_vkGetInstanceProcAddr instanceProcAddr() const { return m_getInstanceProcAddr; }
    PFN_vkGetDeviceProcAddr deviceProcAddr() const { return m_getDeviceProcAddr; }
    bool supportsDeviceExtension(char const* extensionName) const;
    bool hasEnabledDeviceExtension(char const* extensionName) const;
    bool canExportEglImages() const { return m_exportVkImage != nullptr; }
    bool exportEglImage(EGLImageKHR image, VkImage& vkImage, VkImageCreateInfo& createInfo) const;
    const char* const* enabledDeviceExtensions() const { return m_enabledDeviceExtensions; }
    const VkPhysicalDeviceFeatures2* enabledFeatures() const { return m_enabledFeatures; }

    // ANGLE protects its own queue with these paired calls. Call on the same
    // thread around submissions that use the borrowed ANGLE queue.
    bool lockQueue() const;
    void unlockQueue() const;

private:
    const char* m_failureReason = "not_initialized";
    EGLDisplay m_display = EGL_NO_DISPLAY;
    EGLDeviceEXT m_eglDevice = EGL_NO_DEVICE_EXT;
    VkInstance m_instance = VK_NULL_HANDLE;
    VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
    VkDevice m_device = VK_NULL_HANDLE;
    VkQueue m_queue = VK_NULL_HANDLE;
    std::uint32_t m_queueFamily = UINT32_MAX;
    PFN_vkGetInstanceProcAddr m_getInstanceProcAddr = nullptr;
    PFN_vkGetDeviceProcAddr m_getDeviceProcAddr = nullptr;
    const char* const* m_enabledDeviceExtensions = nullptr;
    const VkPhysicalDeviceFeatures2* m_enabledFeatures = nullptr;
    using ExportVkImageFn = EGLBoolean (EGLAPIENTRYP)(EGLDisplay, EGLImageKHR, void*, void*);
    ExportVkImageFn m_exportVkImage = nullptr;
    void (EGLAPIENTRYP m_lockQueue)(EGLDisplay) = nullptr;
    void (EGLAPIENTRYP m_unlockQueue)(EGLDisplay) = nullptr;
};

} // namespace bv::render
#endif
