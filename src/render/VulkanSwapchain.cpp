#include "VulkanSwapchain.hpp"

#ifdef GEODE_IS_ANDROID
#include <algorithm>\n#include <array>
#include <array>
#include <limits>

namespace bv::render {
namespace {
bool hasPresentMode(std::vector<VkPresentModeKHR> const& modes, VkPresentModeKHR wanted) {
    return std::find(modes.begin(), modes.end(), wanted) != modes.end();
}
VkCompositeAlphaFlagBitsKHR chooseCompositeAlpha(VkCompositeAlphaFlagsKHR flags) {
    constexpr std::array<VkCompositeAlphaFlagBitsKHR, 4> candidates{
        VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
        VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,
        VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR
    };
    for (auto candidate : candidates) if (flags & candidate) return candidate;
    return VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
}
}

VulkanSwapchain::~VulkanSwapchain() { destroy(); }

bool VulkanSwapchain::create(VulkanRuntime& runtime, ANativeWindow* window,
                             bool preferLowLatency, std::string& error) {
    destroy();
    if (!runtime.ready() || !window) {
        error = "Vulkan swapchain requires a ready Vulkan 1.1 runtime and ANativeWindow";
        return false;
    }

    m_instance = runtime.instance();
    m_device = runtime.device();
    VkAndroidSurfaceCreateInfoKHR surfaceInfo{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
    surfaceInfo.window = window;
    ANativeWindow_acquire(window);
    m_window = window;
    VkResult result = vkCreateAndroidSurfaceKHR(m_instance, &surfaceInfo, nullptr, &m_surface);
    if (result != VK_SUCCESS) {
        error = "vkCreateAndroidSurfaceKHR failed: " + std::to_string(result);
        destroy();
        return false;
    }

    auto const physical = runtime.physicalDevice();\n    m_physicalDevice = physical;
    auto const graphicsFamily = runtime.deviceInfo().graphicsQueueFamily;
    VkBool32 canPresent = VK_FALSE;
    result = vkGetPhysicalDeviceSurfaceSupportKHR(physical, graphicsFamily, m_surface, &canPresent);
    if (result != VK_SUCCESS || canPresent != VK_TRUE) {
        error = "Vulkan graphics queue cannot present to the Android surface";
        destroy();
        return false;
    }
    m_queueFamily = graphicsFamily;
    m_presentQueue = runtime.graphicsQueue();

    VkSurfaceCapabilitiesKHR caps{};
    result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, m_surface, &caps);
    if (result != VK_SUCCESS) {
        error = "vkGetPhysicalDeviceSurfaceCapabilitiesKHR failed: " + std::to_string(result);
        destroy();
        return false;
    }

    std::uint32_t formatCount = 0;
    result = vkGetPhysicalDeviceSurfaceFormatsKHR(physical, m_surface, &formatCount, nullptr);
    if (result != VK_SUCCESS || formatCount == 0) {
        error = "Android Vulkan surface exposes no formats";
        destroy();
        return false;
    }
    std::vector<VkSurfaceFormatKHR> formats(formatCount);
    result = vkGetPhysicalDeviceSurfaceFormatsKHR(physical, m_surface, &formatCount, formats.data());
    if (result != VK_SUCCESS) {
        error = "Could not enumerate Android surface formats";
        destroy();
        return false;
    }
    auto selected = formats.front();
    for (auto const& candidate : formats) {
        if (candidate.format == VK_FORMAT_R8G8B8A8_UNORM &&
            candidate.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            selected = candidate;
            break;
        }
        if (candidate.format == VK_FORMAT_B8G8R8A8_UNORM &&
            candidate.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) selected = candidate;
    }
    m_format = selected.format;
    m_colorSpace = selected.colorSpace;

    if (caps.currentExtent.width != std::numeric_limits<std::uint32_t>::max()) {
        m_extent = caps.currentExtent;
    } else {
        auto const width = static_cast<std::uint32_t>(std::max(1, ANativeWindow_getWidth(window)));
        auto const height = static_cast<std::uint32_t>(std::max(1, ANativeWindow_getHeight(window)));
        m_extent.width = std::clamp(width, caps.minImageExtent.width, caps.maxImageExtent.width);
        m_extent.height = std::clamp(height, caps.minImageExtent.height, caps.maxImageExtent.height);
    }

    std::uint32_t modeCount = 0;
    result = vkGetPhysicalDeviceSurfacePresentModesKHR(physical, m_surface, &modeCount, nullptr);
    if (result != VK_SUCCESS || modeCount == 0) {
        error = "Android Vulkan surface exposes no presentation modes";
        destroy();
        return false;
    }
    std::vector<VkPresentModeKHR> modes(modeCount);
    result = vkGetPhysicalDeviceSurfacePresentModesKHR(physical, m_surface, &modeCount, modes.data());
    if (result != VK_SUCCESS) {
        error = "Could not enumerate Android presentation modes";
        destroy();
        return false;
    }

    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
    if (preferLowLatency) {
        if (hasPresentMode(modes, VK_PRESENT_MODE_IMMEDIATE_KHR))
            presentMode = VK_PRESENT_MODE_IMMEDIATE_KHR;
        else if (hasPresentMode(modes, VK_PRESENT_MODE_MAILBOX_KHR))
            presentMode = VK_PRESENT_MODE_MAILBOX_KHR;
    }

    auto imageCount = std::max(caps.minImageCount, 2u);
    if (caps.maxImageCount && imageCount > caps.maxImageCount) imageCount = caps.maxImageCount;
    if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)) {
        error = "Android Vulkan surface does not support color-attachment swapchain images";
        destroy();
        return false;
    }
    VkSwapchainCreateInfoKHR createInfo{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    createInfo.surface = m_surface;
    createInfo.minImageCount = imageCount;
    createInfo.imageFormat = m_format;
    createInfo.imageColorSpace = m_colorSpace;
    createInfo.imageExtent = m_extent;
    createInfo.imageArrayLayers = 1;
    createInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT)
        createInfo.imageUsage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    createInfo.preTransform = caps.currentTransform;
    createInfo.compositeAlpha = chooseCompositeAlpha(caps.supportedCompositeAlpha);
    createInfo.presentMode = presentMode;
    createInfo.clipped = VK_TRUE;
    result = vkCreateSwapchainKHR(m_device, &createInfo, nullptr, &m_swapchain);
    if (result != VK_SUCCESS) {
        error = "vkCreateSwapchainKHR failed: " + std::to_string(result);
        destroy();
        return false;
    }

    std::uint32_t imageTotal = 0;
    result = vkGetSwapchainImagesKHR(m_device, m_swapchain, &imageTotal, nullptr);
    if (result != VK_SUCCESS || imageTotal == 0) {
        error = "Could not query Vulkan swapchain images";
        destroy();
        return false;
    }
    m_images.resize(imageTotal);
    result = vkGetSwapchainImagesKHR(m_device, m_swapchain, &imageTotal, m_images.data());
    if (result != VK_SUCCESS) {
        error = "Could not retrieve Vulkan swapchain images";
        destroy();
        return false;
    }
    error.clear();
    return true;
}

bool VulkanSwapchain::attachSwappy(VulkanSwappy& swappy, JNIEnv* env, jobject activity,
                                         std::uint64_t swapIntervalNs, std::string& error) {
    if (!valid() || !m_window || !m_presentQueue) {
        error = "Cannot attach SwappyVk before the Android Vulkan swapchain is created";
        return false;
    }
    std::uint64_t refreshDurationNs = 0;
    if (!swappy.attach(env, activity, m_physicalDevice, m_device, m_presentQueue,
                       m_queueFamily, m_swapchain, m_window, refreshDurationNs, error)) {
        return false;
    }
    swappy.setSwapInterval(m_device, m_swapchain,
        swapIntervalNs ? swapIntervalNs : refreshDurationNs);
    error.clear();
    return true;
}

VkResult VulkanSwapchain::acquire(std::uint64_t timeoutNs, VkSemaphore signalSemaphore,
                                  std::uint32_t& imageIndex) const {
    if (!m_device || !m_swapchain) return VK_ERROR_INITIALIZATION_FAILED;
    return vkAcquireNextImageKHR(m_device, m_swapchain, timeoutNs, signalSemaphore,
                                 VK_NULL_HANDLE, &imageIndex);
}

VkResult VulkanSwapchain::present(VkQueue queue, std::uint32_t imageIndex,
                                  VkSemaphore waitSemaphore, VulkanSwappy* swappy) const {
    if (!m_swapchain || imageIndex >= m_images.size()) return VK_ERROR_INITIALIZATION_FAILED;
    VkPresentInfoKHR info{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    info.waitSemaphoreCount = waitSemaphore ? 1u : 0u;
    info.pWaitSemaphores = waitSemaphore ? &waitSemaphore : nullptr;
    info.swapchainCount = 1;
    info.pSwapchains = &m_swapchain;
    info.pImageIndices = &imageIndex;
    if (swappy && swappy->attached()) return swappy->queuePresent(queue, &info);
    return vkQueuePresentKHR(queue, &info);
}

void VulkanSwapchain::destroy(VulkanSwappy* swappy) {
    if (m_device && m_swapchain) {
        if (swappy) swappy->destroySwapchain(m_device, m_swapchain);
        vkDestroySwapchainKHR(m_device, m_swapchain, nullptr);
    }
    m_swapchain = VK_NULL_HANDLE;
    m_images.clear();
    if (m_instance && m_surface) vkDestroySurfaceKHR(m_instance, m_surface, nullptr);
    m_surface = VK_NULL_HANDLE;
    m_instance = VK_NULL_HANDLE;
    m_device = VK_NULL_HANDLE;
    m_presentQueue = VK_NULL_HANDLE;
    m_format = VK_FORMAT_UNDEFINED;
    m_extent = {0, 0};
    m_queueFamily = UINT32_MAX;
    if (m_window) ANativeWindow_release(m_window);
    m_window = nullptr;
}
} // namespace bv::render
#endif
