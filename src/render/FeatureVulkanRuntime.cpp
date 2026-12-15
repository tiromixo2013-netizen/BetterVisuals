#include "FeatureVulkanRuntime.hpp"

#ifdef GEODE_IS_ANDROID
#include <Geode/Geode.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

namespace bv::render {

using namespace geode::prelude;

namespace {

struct VulkanFormatProbe {
    VkFormat format;
    char const* name;
};

void logVulkanFormat(VkPhysicalDevice device, VulkanFormatProbe probe) {
    VkFormatProperties properties{};
    vkGetPhysicalDeviceFormatProperties(device, probe.format, &properties);
    auto const features = properties.optimalTilingFeatures;
    const bool sampled = (features & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) != 0;
    const bool storage = (features & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) != 0;
    const bool color = (features & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) != 0;
    const bool linear = (features & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;
    const bool transferSrc = (features & VK_FORMAT_FEATURE_TRANSFER_SRC_BIT) != 0;
    const bool transferDst = (features & VK_FORMAT_FEATURE_TRANSFER_DST_BIT) != 0;

    VkImageFormatProperties imageProperties{};
    const VkImageUsageFlags asrUsage =
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    const auto imageResult = vkGetPhysicalDeviceImageFormatProperties(
        device, probe.format, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
        asrUsage, 0, &imageProperties);

    log::info(
        "[VulkanFeatures][Format] {}: optimal=0x{:x}, sampled={}, storage={}, colorAttachment={}, "
        "linearFilter={}, transferSrc={}, transferDst={}, sampled+storage+transfer2D={}",
        probe.name, features, sampled, storage, color, linear, transferSrc, transferDst,
        imageResult == VK_SUCCESS);
}

void logVulkanDeviceCapabilities(
    VkPhysicalDevice device, std::uint32_t queueFamily,
    const std::vector<VkExtensionProperties>& extensions
) {
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(device, &properties);
    VkPhysicalDeviceMemoryProperties memory{};
    vkGetPhysicalDeviceMemoryProperties(device, &memory);

    log::info(
        "[VulkanFeatures] device='{}' vendor=0x{:x} deviceId=0x{:x} type={} "
        "api={}.{}.{} driverVersion={} maxImage2D={} maxStorageBuffer={} "
        "maxPushConstants={} computeInvocations={} computeShared={} "
        "computeGroupSize={}/{}/{}",
        properties.deviceName, properties.vendorID, properties.deviceID,
        static_cast<int>(properties.deviceType),
        VK_VERSION_MAJOR(properties.apiVersion), VK_VERSION_MINOR(properties.apiVersion),
        VK_VERSION_PATCH(properties.apiVersion), properties.driverVersion,
        properties.limits.maxImageDimension2D, properties.limits.maxStorageBufferRange,
        properties.limits.maxPushConstantsSize, properties.limits.maxComputeWorkGroupInvocations,
        properties.limits.maxComputeSharedMemorySize,
        properties.limits.maxComputeWorkGroupSize[0],
        properties.limits.maxComputeWorkGroupSize[1],
        properties.limits.maxComputeWorkGroupSize[2]);

    std::uint32_t queueCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(device, &queueCount, nullptr);
    std::vector<VkQueueFamilyProperties> queues(queueCount);
    if (queueCount) vkGetPhysicalDeviceQueueFamilyProperties(device, &queueCount, queues.data());
    if (queueFamily < queues.size()) {
        const auto flags = queues[queueFamily].queueFlags;
        log::info("[VulkanFeatures] queueFamily={} flags=0x{:x} count={} graphics={} compute={} transfer={}",
            queueFamily, flags, queues[queueFamily].queueCount,
            (flags & VK_QUEUE_GRAPHICS_BIT) != 0,
            (flags & VK_QUEUE_COMPUTE_BIT) != 0,
            (flags & VK_QUEUE_TRANSFER_BIT) != 0);
    }

    log::info("[VulkanFeatures] memory: heaps={} types={}", memory.memoryHeapCount, memory.memoryTypeCount);
    for (std::uint32_t i = 0; i < memory.memoryHeapCount; ++i) {
        log::info("[VulkanFeatures] memoryHeap{} sizeMiB={} flags=0x{:x}", i,
            memory.memoryHeaps[i].size / (1024u * 1024u), memory.memoryHeaps[i].flags);
    }

    auto hasExtension = [&](char const* name) {
        return std::any_of(extensions.begin(), extensions.end(),
            [&](VkExtensionProperties const& extension) {
                return std::strcmp(extension.extensionName, name) == 0;
            });
    };
    log::info(
        "[VulkanFeatures] extensions count={} AHB={} externalMemoryFd={} "
        "externalSemaphoreFd={} samplerYcbcr={} timelineSemaphore={} maintenance1={} "
        "imageDrmFormatModifier={} astcDecodeMode={}",
        extensions.size(),
        hasExtension("VK_ANDROID_external_memory_android_hardware_buffer"),
        hasExtension("VK_KHR_external_memory_fd"),
        hasExtension("VK_KHR_external_semaphore_fd"),
        hasExtension("VK_KHR_sampler_ycbcr_conversion"),
        hasExtension("VK_KHR_timeline_semaphore"),
        hasExtension("VK_KHR_maintenance1"),
        hasExtension("VK_EXT_image_drm_format_modifier"),
        hasExtension("VK_EXT_astc_decode_mode"));

    constexpr std::array<VulkanFormatProbe, 12> formats{{
        {VK_FORMAT_R8_UNORM, "R8_UNORM"},
        {VK_FORMAT_R8G8_UNORM, "RG8_UNORM"},
        {VK_FORMAT_R8G8B8A8_UNORM, "RGBA8_UNORM"},
        {VK_FORMAT_R16_SFLOAT, "R16_SFLOAT"},
        {VK_FORMAT_R16G16_SFLOAT, "RG16_SFLOAT"},
        {VK_FORMAT_R16G16B16A16_SFLOAT, "RGBA16_SFLOAT"},
        {VK_FORMAT_R32_SFLOAT, "R32_SFLOAT"},
        {VK_FORMAT_R32G32_SFLOAT, "RG32_SFLOAT"},
        {VK_FORMAT_R32G32B32A32_SFLOAT, "RGBA32_SFLOAT"},
        {VK_FORMAT_R8_UINT, "R8_UINT"},
        {VK_FORMAT_R32_UINT, "R32_UINT"},
        {VK_FORMAT_D32_SFLOAT, "D32_SFLOAT"}
    }};
    for (auto const& format : formats) logVulkanFormat(device, format);
}

} // namespace

FeatureVulkanRuntime::~FeatureVulkanRuntime() {
    reset();
}

bool FeatureVulkanRuntime::initialize() {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (m_device != VK_NULL_HANDLE) return true;

    std::uint32_t loaderVersion = VK_API_VERSION_1_0;
    auto const enumerateVersion = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
        vkGetInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceVersion"));
    if (!enumerateVersion || enumerateVersion(&loaderVersion) != VK_SUCCESS ||
        loaderVersion < VK_API_VERSION_1_1) {
        log::warn("[VulkanFeatures] Vulkan 1.1 loader unavailable");
        return false;
    }

    VkApplicationInfo appInfo{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    appInfo.pApplicationName = "BetterVisuals Vulkan Feature Layer";
    appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.pEngineName = "BetterVisuals";
    appInfo.engineVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.apiVersion = VK_API_VERSION_1_1;

    VkInstanceCreateInfo instanceInfo{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    instanceInfo.pApplicationInfo = &appInfo;
    if (vkCreateInstance(&instanceInfo, nullptr, &m_instance) != VK_SUCCESS) {
        m_instance = VK_NULL_HANDLE;
        log::warn("[VulkanFeatures] vkCreateInstance failed");
        return false;
    }

    std::uint32_t physicalCount = 0;
    if (vkEnumeratePhysicalDevices(m_instance, &physicalCount, nullptr) != VK_SUCCESS ||
        physicalCount == 0) {
        log::warn("[VulkanFeatures] no Vulkan physical devices found");
        reset();
        return false;
    }

    std::vector<VkPhysicalDevice> physicalDevices(physicalCount);
    if (vkEnumeratePhysicalDevices(m_instance, &physicalCount, physicalDevices.data()) != VK_SUCCESS) {
        log::warn("[VulkanFeatures] physical-device enumeration failed");
        reset();
        return false;
    }

    for (auto candidate : physicalDevices) {
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(candidate, &properties);
        if (properties.apiVersion < VK_API_VERSION_1_1) continue;

        std::uint32_t queueCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &queueCount, nullptr);
        if (!queueCount) continue;
        std::vector<VkQueueFamilyProperties> queues(queueCount);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &queueCount, queues.data());

        for (std::uint32_t i = 0; i < queueCount; ++i) {
            if (queues[i].queueCount &&
                (queues[i].queueFlags & VK_QUEUE_COMPUTE_BIT)) {
                m_physicalDevice = candidate;
                m_computeQueueFamily = i;
                m_deviceName = properties.deviceName;
                break;
            }
        }
        if (m_physicalDevice != VK_NULL_HANDLE) break;
    }

    if (m_physicalDevice == VK_NULL_HANDLE) {
        log::warn("[VulkanFeatures] no Vulkan 1.1 compute queue found");
        reset();
        return false;
    }

    // Android HardwareBuffer import is the intended zero-copy hand-off between
    // EGL/ANGLE and the native feature device. Enable it only when advertised.
    std::uint32_t extensionCount = 0;
    if (vkEnumerateDeviceExtensionProperties(m_physicalDevice, nullptr,
            &extensionCount, nullptr) != VK_SUCCESS) {
        log::warn("[VulkanFeatures] device extension enumeration failed");
        reset();
        return false;
    }
    std::vector<VkExtensionProperties> extensions(extensionCount);
    if (extensionCount && vkEnumerateDeviceExtensionProperties(m_physicalDevice,
            nullptr, &extensionCount, extensions.data()) != VK_SUCCESS) {
        log::warn("[VulkanFeatures] device extension list failed");
        reset();
        return false;
    }
    logVulkanDeviceCapabilities(m_physicalDevice, m_computeQueueFamily, extensions);

    constexpr char ahbExtension[] = "VK_ANDROID_external_memory_android_hardware_buffer";
    m_supportsAndroidHardwareBuffer = std::any_of(extensions.begin(), extensions.end(),
        [](VkExtensionProperties const& extension) {
            return std::strcmp(extension.extensionName,
                "VK_ANDROID_external_memory_android_hardware_buffer") == 0;
        });
    std::vector<char const*> enabledExtensions;
    if (m_supportsAndroidHardwareBuffer) {
        enabledExtensions.push_back(ahbExtension);
    }

    float const queuePriority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queueInfo.queueFamilyIndex = m_computeQueueFamily;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &queuePriority;

    VkPhysicalDeviceFeatures enabledFeatures{};
    VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    deviceInfo.queueCreateInfoCount = 1;
    deviceInfo.pQueueCreateInfos = &queueInfo;
    deviceInfo.pEnabledFeatures = &enabledFeatures;
    deviceInfo.enabledExtensionCount = static_cast<std::uint32_t>(enabledExtensions.size());
    deviceInfo.ppEnabledExtensionNames = enabledExtensions.empty() ? nullptr : enabledExtensions.data();
    if (vkCreateDevice(m_physicalDevice, &deviceInfo, nullptr, &m_device) != VK_SUCCESS) {
        log::warn("[VulkanFeatures] vkCreateDevice failed");
        reset();
        return false;
    }

    vkGetDeviceQueue(m_device, m_computeQueueFamily, 0, &m_computeQueue);
    VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = m_computeQueueFamily;
    if (vkCreateCommandPool(m_device, &poolInfo, nullptr, &m_commandPool) != VK_SUCCESS) {
        log::warn("[VulkanFeatures] command-pool creation failed");
        reset();
        return false;
    }

    VkCommandBufferAllocateInfo commandInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    commandInfo.commandPool = m_commandPool;
    commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commandInfo.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(m_device, &commandInfo, &m_commandBuffer) != VK_SUCCESS) {
        log::warn("[VulkanFeatures] command-buffer allocation failed");
        reset();
        return false;
    }

    VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (vkCreateFence(m_device, &fenceInfo, nullptr, &m_fence) != VK_SUCCESS) {
        log::warn("[VulkanFeatures] fence creation failed");
        reset();
        return false;
    }

    log::info(
        "[VulkanFeatures] separate Vulkan 1.1 feature device ready: {} "
        "(AHardwareBuffer extension enabled: {}). This is not ANGLE's VkDevice.",
        m_deviceName, m_supportsAndroidHardwareBuffer ? "yes" : "no");
    return true;
}

void FeatureVulkanRuntime::reset() {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (m_device != VK_NULL_HANDLE) vkDeviceWaitIdle(m_device);
    if (m_fence != VK_NULL_HANDLE) vkDestroyFence(m_device, m_fence, nullptr);
    if (m_commandPool != VK_NULL_HANDLE) vkDestroyCommandPool(m_device, m_commandPool, nullptr);
    if (m_device != VK_NULL_HANDLE) vkDestroyDevice(m_device, nullptr);
    if (m_instance != VK_NULL_HANDLE) vkDestroyInstance(m_instance, nullptr);
    m_instance = VK_NULL_HANDLE;
    m_physicalDevice = VK_NULL_HANDLE;
    m_device = VK_NULL_HANDLE;
    m_computeQueue = VK_NULL_HANDLE;
    m_computeQueueFamily = UINT32_MAX;
    m_commandPool = VK_NULL_HANDLE;
    m_commandBuffer = VK_NULL_HANDLE;
    m_fence = VK_NULL_HANDLE;
    m_deviceName.clear();
    m_supportsAndroidHardwareBuffer = false;
    m_recording = false;
    m_submitted = false;
}

bool FeatureVulkanRuntime::beginCommands() {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (m_device == VK_NULL_HANDLE || m_recording) return false;
    if (m_submitted) {
        if (vkWaitForFences(m_device, 1, &m_fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS)
            return false;
        m_submitted = false;
    }
    if (vkResetCommandBuffer(m_commandBuffer, 0) != VK_SUCCESS) return false;
    VkCommandBufferBeginInfo beginInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(m_commandBuffer, &beginInfo) != VK_SUCCESS) return false;
    m_recording = true;
    return true;
}

bool FeatureVulkanRuntime::submitAndWait() {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (m_device == VK_NULL_HANDLE || !m_recording) return false;
    if (vkEndCommandBuffer(m_commandBuffer) != VK_SUCCESS) {
        m_recording = false;
        return false;
    }
    if (vkResetFences(m_device, 1, &m_fence) != VK_SUCCESS) {
        m_recording = false;
        return false;
    }
    VkSubmitInfo submitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &m_commandBuffer;
    if (vkQueueSubmit(m_computeQueue, 1, &submitInfo, m_fence) != VK_SUCCESS) {
        m_recording = false;
        return false;
    }
    m_recording = false;
    m_submitted = true;
    if (vkWaitForFences(m_device, 1, &m_fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS)
        return false;
    m_submitted = false;
    return true;
}

} // namespace bv::render
#endif
