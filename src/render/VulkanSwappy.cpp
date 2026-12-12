#include "VulkanSwappy.hpp"

#ifdef GEODE_IS_ANDROID
#include <dlfcn.h>
#include <array>

namespace bv::render {
namespace {
template <class T>
T resolve(void* library, char const* name) {
    return reinterpret_cast<T>(dlsym(library, name));
}
}

VulkanSwappy::~VulkanSwappy() { unload(); }

std::vector<std::string> VulkanSwappy::requiredDeviceExtensions(VkPhysicalDevice physicalDevice) const {
    std::vector<std::string> result;
    if (!m_library || !m_determineDeviceExtensions || !physicalDevice) return result;
    std::uint32_t availableCount = 0;
    if (vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &availableCount, nullptr) != VK_SUCCESS ||
        availableCount == 0) return result;
    std::vector<VkExtensionProperties> available(availableCount);
    if (vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &availableCount, available.data()) != VK_SUCCESS)
        return result;

    std::uint32_t requiredCount = 0;
    m_determineDeviceExtensions(physicalDevice, availableCount, available.data(), &requiredCount, nullptr);
    if (requiredCount == 0 || requiredCount > availableCount) return result;
    std::vector<std::array<char, VK_MAX_EXTENSION_NAME_SIZE + 1>> storage(requiredCount);
    std::vector<char*> names(requiredCount);
    for (std::uint32_t i = 0; i < requiredCount; ++i) names[i] = storage[i].data();
    m_determineDeviceExtensions(physicalDevice, availableCount, available.data(), &requiredCount, names.data());
    for (std::uint32_t i = 0; i < requiredCount; ++i) {
        if (storage[i][0] != '\0') result.emplace_back(storage[i].data());
    }
    return result;
}

bool VulkanSwappy::load(std::string const& path, std::string& error) {
    unload();
    m_library = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!m_library) {
        auto const* reason = dlerror();
        error = std::string("Unable to load AndroidX Swappy Vulkan library: ") +
            (reason ? reason : "unknown dlopen error");
        return false;
    }

    m_determineDeviceExtensions = resolve<DetermineDeviceExtensions>(m_library, "SwappyVk_determineDeviceExtensions");
    m_setQueueFamilyIndex = resolve<SetQueueFamilyIndex>(m_library, "SwappyVk_setQueueFamilyIndex");
    m_initAndGetRefresh = resolve<InitAndGetRefresh>(m_library, "SwappyVk_initAndGetRefreshCycleDuration");
    m_setWindow = resolve<SetWindow>(m_library, "SwappyVk_setWindow");
    m_setSwapInterval = resolve<SetSwapInterval>(m_library, "SwappyVk_setSwapIntervalNS");
    m_queuePresent = resolve<QueuePresent>(m_library, "SwappyVk_queuePresent");
    m_destroySwapchain = resolve<DestroySwapchain>(m_library, "SwappyVk_destroySwapchain");

    if (!m_determineDeviceExtensions || !m_setQueueFamilyIndex || !m_initAndGetRefresh || !m_setWindow ||
        !m_setSwapInterval || !m_queuePresent || !m_destroySwapchain) {
        error = "AndroidX Swappy library is missing one or more required SwappyVk symbols";
        unload();
        return false;
    }
    error.clear();
    return true;
}

bool VulkanSwappy::attach(JNIEnv* env, jobject activity, VkPhysicalDevice physicalDevice,
                          VkDevice device, VkQueue presentQueue, std::uint32_t queueFamily,
                          VkSwapchainKHR swapchain, ANativeWindow* window,
                          std::uint64_t& refreshDurationNs, std::string& error) {
    if (!loaded() || !env || !activity || !physicalDevice || !device ||
        !presentQueue || !swapchain || !window) {
        error = "SwappyVk attach requires a loaded library, JNI activity, Vulkan device, queue, swapchain and ANativeWindow";
        return false;
    }

    m_setQueueFamilyIndex(device, presentQueue, queueFamily);
    m_setWindow(device, swapchain, window);
    if (!m_initAndGetRefresh(env, activity, physicalDevice, device, swapchain,
                             &refreshDurationNs) || refreshDurationNs == 0) {
        error = "SwappyVk could not query the display refresh cycle";
        return false;
    }
    m_attached = true;
    error.clear();
    return true;
}

VkResult VulkanSwappy::queuePresent(VkQueue queue, VkPresentInfoKHR const* info) const {
    if (m_attached && m_queuePresent) return m_queuePresent(queue, info);
    return VK_ERROR_INITIALIZATION_FAILED;
}

void VulkanSwappy::setSwapInterval(VkDevice device, VkSwapchainKHR swapchain,
                                   std::uint64_t intervalNs) const {
    if (m_attached && m_setSwapInterval) m_setSwapInterval(device, swapchain, intervalNs);
}

void VulkanSwappy::destroySwapchain(VkDevice device, VkSwapchainKHR swapchain) const {
    if (m_attached && m_destroySwapchain) m_destroySwapchain(device, swapchain);
    m_attached = false;
}

void VulkanSwappy::unload() {
    m_attached = false;
    m_determineDeviceExtensions = nullptr;
    m_setQueueFamilyIndex = nullptr;
    m_initAndGetRefresh = nullptr;
    m_setWindow = nullptr;
    m_setSwapInterval = nullptr;
    m_queuePresent = nullptr;
    m_destroySwapchain = nullptr;
    if (m_library) dlclose(m_library);
    m_library = nullptr;
}
} // namespace bv::render
#endif
