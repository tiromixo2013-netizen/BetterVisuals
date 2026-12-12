#include "AngleVulkanDeviceBridge.hpp"

#if defined(GEODE_IS_ANDROID)
#include <cstring>
#include <string>
#include <vector>

#ifndef EGL_DEVICE_EXT
#define EGL_DEVICE_EXT 0x322C
#endif
#ifndef EGL_VULKAN_VERSION_ANGLE
#define EGL_VULKAN_VERSION_ANGLE 0x34A8
#define EGL_VULKAN_INSTANCE_ANGLE 0x34A9
#define EGL_VULKAN_INSTANCE_EXTENSIONS_ANGLE 0x34AA
#define EGL_VULKAN_PHYSICAL_DEVICE_ANGLE 0x34AB
#define EGL_VULKAN_DEVICE_ANGLE 0x34AC
#define EGL_VULKAN_DEVICE_EXTENSIONS_ANGLE 0x34AD
#define EGL_VULKAN_FEATURES_ANGLE 0x34AE
#define EGL_VULKAN_QUEUE_ANGLE 0x34AF
#define EGL_VULKAN_QUEUE_FAMILIY_INDEX_ANGLE 0x34D0
#define EGL_VULKAN_GET_INSTANCE_PROC_ADDR 0x34D1
#endif

namespace bv::render {
namespace {
template <class T> T proc(AngleVulkanDeviceBridge::GetProcAddress get, char const* name) {
    return get ? reinterpret_cast<T>(get(name)) : nullptr;
}
bool hasExtension(char const* list, char const* wanted) {
    if (!list || !wanted || !*wanted) return false;
    const std::size_t n = std::strlen(wanted);
    for (auto p = list; (p = std::strstr(p, wanted)); p += n) {
        const bool left = p == list || p[-1] == ' ';
        const bool right = p[n] == '\0' || p[n] == ' ';
        if (left && right) return true;
    }
    return false;
}
}

bool AngleVulkanDeviceBridge::initialize(EGLDisplay display, GetProcAddress getProcAddress) {
    reset();
    auto fail = [this](char const* reason) { m_failureReason = reason; return false; };
    if (display == EGL_NO_DISPLAY || !getProcAddress) return fail("invalid_display_or_proc_address");

    using QueryDisplayAttrib = EGLBoolean (EGLAPIENTRYP)(EGLDisplay, EGLint, EGLAttrib*);
    using QueryDeviceAttrib = EGLBoolean (EGLAPIENTRYP)(EGLDeviceEXT, EGLint, EGLAttrib*);
    using QueryDeviceString = const char* (EGLAPIENTRYP)(EGLDeviceEXT, EGLint);
    using QueryString = const char* (EGLAPIENTRYP)(EGLDisplay, EGLint);
    auto queryDisplay = proc<QueryDisplayAttrib>(getProcAddress, "eglQueryDisplayAttribEXT");
    auto queryDevice = proc<QueryDeviceAttrib>(getProcAddress, "eglQueryDeviceAttribEXT");
    auto queryDeviceString = proc<QueryDeviceString>(getProcAddress, "eglQueryDeviceStringEXT");
    auto queryString = proc<QueryString>(getProcAddress, "eglQueryString");
    auto lockQueue = proc<decltype(m_lockQueue)>(getProcAddress, "eglLockVulkanQueueANGLE");
    auto unlockQueue = proc<decltype(m_unlockQueue)>(getProcAddress, "eglUnlockVulkanQueueANGLE");
    auto exportVkImage = proc<ExportVkImageFn>(getProcAddress, "eglExportVkImageANGLE");
    if (!queryDisplay || !queryDevice || !queryDeviceString || !queryString || !lockQueue || !unlockQueue)
        return fail("missing_egl_device_query_entrypoints");

    EGLAttrib rawDevice = 0;
    if (queryDisplay(display, EGL_DEVICE_EXT, &rawDevice) != EGL_TRUE || !rawDevice)
        return fail("egl_query_display_device_failed");
    auto device = reinterpret_cast<EGLDeviceEXT>(rawDevice);
    const char* deviceExtensions = queryDeviceString(device, EGL_EXTENSIONS);
    const char* displayExtensions = queryString(display, EGL_EXTENSIONS);
    // EGL_EXT_device_query is a client extension. Query it with EGL_NO_DISPLAY;
    // checking the display extension string incorrectly reports it absent on
    // conformant implementations and prevents the ANGLE Vulkan bridge entirely.
    const char* clientExtensions = queryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
    if (!hasExtension(clientExtensions, "EGL_EXT_device_query"))
        return fail("egl_ext_device_query_not_advertised_as_client_extension");
    if (!hasExtension(deviceExtensions, "EGL_ANGLE_device_vulkan") &&
        !hasExtension(displayExtensions, "EGL_ANGLE_device_vulkan"))
        return fail("egl_angle_device_vulkan_not_advertised");

    auto queryHandle = [&](EGLint attribute, EGLAttrib& value) {
        value = 0;
        return queryDevice(device, attribute, &value) == EGL_TRUE && value != 0;
    };
    EGLAttrib rawInstance = 0, rawPhysical = 0, rawVkDevice = 0, rawQueue = 0;
    EGLAttrib rawFamily = 0, rawGetInstanceProc = 0, rawVersion = 0;
    EGLAttrib rawEnabledExtensions = 0, rawEnabledFeatures = 0;
    if (queryDevice(device, EGL_VULKAN_QUEUE_FAMILIY_INDEX_ANGLE, &rawFamily) != EGL_TRUE ||
        !queryHandle(EGL_VULKAN_VERSION_ANGLE, rawVersion) ||
        !queryHandle(EGL_VULKAN_INSTANCE_ANGLE, rawInstance) ||
        !queryHandle(EGL_VULKAN_PHYSICAL_DEVICE_ANGLE, rawPhysical) ||
        !queryHandle(EGL_VULKAN_DEVICE_ANGLE, rawVkDevice) ||
        !queryHandle(EGL_VULKAN_QUEUE_ANGLE, rawQueue) ||
        !queryHandle(EGL_VULKAN_GET_INSTANCE_PROC_ADDR, rawGetInstanceProc) ||
        queryDevice(device, EGL_VULKAN_DEVICE_EXTENSIONS_ANGLE, &rawEnabledExtensions) != EGL_TRUE ||
        !rawEnabledExtensions ||
        queryDevice(device, EGL_VULKAN_FEATURES_ANGLE, &rawEnabledFeatures) != EGL_TRUE ||
        !rawEnabledFeatures)
        return fail("angle_vulkan_device_attributes_unavailable");

    auto instance = reinterpret_cast<VkInstance>(rawInstance);
    auto physical = reinterpret_cast<VkPhysicalDevice>(rawPhysical);
    auto vkDevice = reinterpret_cast<VkDevice>(rawVkDevice);
    auto queue = reinterpret_cast<VkQueue>(rawQueue);
    auto getInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(rawGetInstanceProc);
    if (!instance || !physical || !vkDevice || !queue || !getInstanceProcAddr)
        return fail("angle_returned_invalid_vulkan_handles");

    auto getDeviceProcAddr = reinterpret_cast<PFN_vkGetDeviceProcAddr>(
        getInstanceProcAddr(instance, "vkGetDeviceProcAddr"));
    auto getProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
        getInstanceProcAddr(instance, "vkGetPhysicalDeviceProperties"));
    auto getQueueFamilies = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(
        getInstanceProcAddr(instance, "vkGetPhysicalDeviceQueueFamilyProperties"));
    if (!getDeviceProcAddr || !getProperties || !getQueueFamilies)
        return fail("vulkan_device_function_lookup_failed");

    VkPhysicalDeviceProperties properties{};
    getProperties(physical, &properties);
    if (VK_VERSION_MAJOR(properties.apiVersion) != 1 ||
        VK_VERSION_MINOR(properties.apiVersion) < 1)
        return fail("angle_vulkan_api_below_1_1");

    const auto family = static_cast<std::uint32_t>(rawFamily);
    std::uint32_t count = 0;
    getQueueFamilies(physical, &count, nullptr);
    if (family >= count) return fail("angle_queue_family_index_out_of_range");
    std::vector<VkQueueFamilyProperties> families(count);
    getQueueFamilies(physical, &count, families.data());
    if (!(families[family].queueFlags & VK_QUEUE_COMPUTE_BIT) ||
        !(families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT))
        return fail("angle_queue_family_lacks_graphics_or_compute");

    m_failureReason = "none";
    m_display = display;
    m_eglDevice = device;
    m_instance = instance;
    m_physicalDevice = physical;
    m_device = vkDevice;
    m_queue = queue;
    m_queueFamily = family;
    m_getInstanceProcAddr = getInstanceProcAddr;
    m_getDeviceProcAddr = getDeviceProcAddr;
    m_enabledDeviceExtensions = reinterpret_cast<const char* const*>(rawEnabledExtensions);
    m_enabledFeatures = reinterpret_cast<const VkPhysicalDeviceFeatures2*>(rawEnabledFeatures);
    m_exportVkImage = hasExtension(displayExtensions, "EGL_ANGLE_vulkan_image") ? exportVkImage : nullptr;
    m_lockQueue = lockQueue;
    m_unlockQueue = unlockQueue;
    return true;
}

bool AngleVulkanDeviceBridge::exportEglImage(
    EGLImageKHR image, VkImage& vkImage, VkImageCreateInfo& createInfo) const {
    vkImage = VK_NULL_HANDLE;
    createInfo = {};
    if (!ready() || !m_exportVkImage || image == EGL_NO_IMAGE_KHR)
        return false;
    return m_exportVkImage(m_display, image, &vkImage, &createInfo) == EGL_TRUE &&
        vkImage != VK_NULL_HANDLE && createInfo.sType == VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
}

bool AngleVulkanDeviceBridge::hasEnabledDeviceExtension(char const* extensionName) const {
    if (!ready() || !extensionName || !*extensionName || !m_enabledDeviceExtensions)
        return false;
    for (auto extension = m_enabledDeviceExtensions; *extension; ++extension) {
        if (std::strcmp(*extension, extensionName) == 0) return true;
    }
    return false;
}

bool AngleVulkanDeviceBridge::supportsDeviceExtension(char const* extensionName) const {
    if (!ready() || !extensionName || !*extensionName || !m_getInstanceProcAddr)
        return false;
    auto enumerateExtensions = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(
        m_getInstanceProcAddr(m_instance, "vkEnumerateDeviceExtensionProperties"));
    if (!enumerateExtensions) return false;
    std::uint32_t count = 0;
    if (enumerateExtensions(m_physicalDevice, nullptr, &count, nullptr) != VK_SUCCESS || !count)
        return false;
    std::vector<VkExtensionProperties> extensions(count);
    if (enumerateExtensions(m_physicalDevice, nullptr, &count, extensions.data()) != VK_SUCCESS)
        return false;
    for (auto const& extension : extensions) {
        if (std::strcmp(extension.extensionName, extensionName) == 0)
            return true;
    }
    return false;
}

void AngleVulkanDeviceBridge::reset() {
    // All Vulkan handles are borrowed from ANGLE. Never destroy them here.
    m_failureReason = "not_initialized";
    m_display = EGL_NO_DISPLAY;
    m_eglDevice = EGL_NO_DEVICE_EXT;
    m_instance = VK_NULL_HANDLE;
    m_physicalDevice = VK_NULL_HANDLE;
    m_device = VK_NULL_HANDLE;
    m_queue = VK_NULL_HANDLE;
    m_queueFamily = UINT32_MAX;
    m_getInstanceProcAddr = nullptr;
    m_getDeviceProcAddr = nullptr;
    m_enabledDeviceExtensions = nullptr;
    m_enabledFeatures = nullptr;
    m_exportVkImage = nullptr;
    m_lockQueue = nullptr;
    m_unlockQueue = nullptr;
}

bool AngleVulkanDeviceBridge::lockQueue() const {
    if (!ready() || !m_lockQueue) return false;
    m_lockQueue(m_display);
    return true;
}

void AngleVulkanDeviceBridge::unlockQueue() const {
    if (ready() && m_unlockQueue) m_unlockQueue(m_display);
}

} // namespace bv::render
#endif
