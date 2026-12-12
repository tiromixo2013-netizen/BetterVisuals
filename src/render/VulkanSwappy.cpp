#include "VulkanSwappy.hpp"

#ifdef GEODE_IS_ANDROID
#include <dlfcn.h>

namespace bv::render {
namespace {
template <class T>
T resolve(void* library, char const* name) {
    return reinterpret_cast<T>(dlsym(library, name));
}
}

VulkanSwappy::~VulkanSwappy() { unload(); }

bool VulkanSwappy::load(std::string const& path, std::string& error) {
    unload();
    m_library = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!m_library) {
        auto const* reason = dlerror();
        error = std::string("Unable to load AndroidX Swappy Vulkan library: ") +
            (reason ? reason : "unknown dlopen error");
        return false;
    }

    m_setQueueFamilyIndex = resolve<SetQueueFamilyIndex>(m_library, "SwappyVk_setQueueFamilyIndex");
    m_initAndGetRefresh = resolve<InitAndGetRefresh>(m_library, "SwappyVk_initAndGetRefreshCycleDuration");
    m_setWindow = resolve<SetWindow>(m_library, "SwappyVk_setWindow");
    m_setSwapInterval = resolve<SetSwapInterval>(m_library, "SwappyVk_setSwapIntervalNS");
    m_queuePresent = resolve<QueuePresent>(m_library, "SwappyVk_queuePresent");
    m_destroySwapchain = resolve<DestroySwapchain>(m_library, "SwappyVk_destroySwapchain");

    if (!m_setQueueFamilyIndex || !m_initAndGetRefresh || !m_setWindow ||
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
