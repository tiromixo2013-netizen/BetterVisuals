#include "VulkanRuntime.hpp"
#include "VulkanSwappy.hpp"
#include <string>
#include <vector>
#include <algorithm>
#include <array>
#include <cstring>
namespace bv::render {
namespace {
std::string versionString(std::uint32_t v) {
    return std::to_string(VK_VERSION_MAJOR(v)) + "." + std::to_string(VK_VERSION_MINOR(v)) +
           "." + std::to_string(VK_VERSION_PATCH(v));
}
bool hasInstanceExtension(char const* name) {
    std::uint32_t count = 0;
    if (vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr) != VK_SUCCESS) return false;
    std::vector<VkExtensionProperties> properties(count);
    if (vkEnumerateInstanceExtensionProperties(nullptr, &count, properties.data()) != VK_SUCCESS) return false;
    return std::any_of(properties.begin(), properties.end(),
        [name](VkExtensionProperties const& p) { return std::strcmp(p.extensionName, name) == 0; });
}
bool hasDeviceExtension(VkPhysicalDevice device, char const* name) {
    std::uint32_t count = 0;
    if (vkEnumerateDeviceExtensionProperties(device, nullptr, &count, nullptr) != VK_SUCCESS) return false;
    std::vector<VkExtensionProperties> properties(count);
    if (vkEnumerateDeviceExtensionProperties(device, nullptr, &count, properties.data()) != VK_SUCCESS) return false;
    return std::any_of(properties.begin(), properties.end(),
        [name](VkExtensionProperties const& p) { return std::strcmp(p.extensionName, name) == 0; });
}
}
VulkanRuntime::~VulkanRuntime() { shutdown(); }
bool VulkanRuntime::initialize(std::string& error, VulkanSwappy* swappy) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_device && m_instance) { error.clear(); return true; }
    std::uint32_t loaderVersion = VK_API_VERSION_1_0;
    auto enumerateVersion = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
        vkGetInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceVersion"));
    if (enumerateVersion) {
        VkResult r = enumerateVersion(&loaderVersion);
        if (r != VK_SUCCESS) { error = "vkEnumerateInstanceVersion failed: " + std::to_string(r); return false; }
    }
    if (VK_VERSION_MAJOR(loaderVersion) != 1 || VK_VERSION_MINOR(loaderVersion) < 1) {
        error = "Vulkan 1.1 loader unavailable; loader=" + versionString(loaderVersion); return false;
    }
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "BetterVisuals";
    app.applicationVersion = VK_MAKE_VERSION(2, 4, 5);
    app.pEngineName = "BetterVisuals Native Vulkan";
    app.engineVersion = VK_MAKE_VERSION(1, 0, 0);
    app.apiVersion = VK_API_VERSION_1_1;
    constexpr char const* kSurfaceExt = "VK_KHR_surface";
    constexpr char const* kAndroidSurfaceExt = "VK_KHR_android_surface";
    if (!hasInstanceExtension(kSurfaceExt) || !hasInstanceExtension(kAndroidSurfaceExt)) {
        error = "Android Vulkan surface extensions are unavailable";
        return false;
    }
    std::array<char const*, 2> instanceExtensions{kSurfaceExt, kAndroidSurfaceExt};
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = static_cast<std::uint32_t>(instanceExtensions.size());
    ici.ppEnabledExtensionNames = instanceExtensions.data();
    VkResult result = vkCreateInstance(&ici, nullptr, &m_instance);
    if (result != VK_SUCCESS) { error = "vkCreateInstance failed: " + std::to_string(result); m_instance = VK_NULL_HANDLE; return false; }
    std::uint32_t count = 0;
    result = vkEnumeratePhysicalDevices(m_instance, &count, nullptr);
    if (result != VK_SUCCESS || !count) {
        error = result == VK_SUCCESS ? "No Vulkan physical devices found" : "vkEnumeratePhysicalDevices failed: " + std::to_string(result);
        shutdownUnlocked(); return false;
    }
    std::vector<VkPhysicalDevice> devices(count);
    result = vkEnumeratePhysicalDevices(m_instance, &count, devices.data());
    if (result != VK_SUCCESS) { error = "Physical-device enumeration failed: " + std::to_string(result); shutdownUnlocked(); return false; }
    VkPhysicalDevice chosen = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties chosenProps{};
    std::uint32_t graphics = UINT32_MAX, compute = UINT32_MAX;
    int bestScore = -1;
    for (auto physical : devices) {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(physical, &props);
        if (VK_VERSION_MAJOR(props.apiVersion) != 1 || VK_VERSION_MINOR(props.apiVersion) < 1) continue;
        if (!hasDeviceExtension(physical, "VK_KHR_swapchain")) continue;
        std::uint32_t n = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &n, nullptr);
        std::vector<VkQueueFamilyProperties> q(n);
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &n, q.data());
        std::uint32_t g = UINT32_MAX, c = UINT32_MAX;
        for (std::uint32_t i=0; i<n; ++i) {
            if (!q[i].queueCount) continue;
            if (g == UINT32_MAX && (q[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) g=i;
            if (c == UINT32_MAX && (q[i].queueFlags & VK_QUEUE_COMPUTE_BIT)) c=i;
        }
        if (g == UINT32_MAX || c == UINT32_MAX) continue;
        int score = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 300 :
                    props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 200 : 100;
        if (g == c) score += 10;
        if (score > bestScore) { bestScore=score; chosen=physical; chosenProps=props; graphics=g; compute=c; }
    }
    if (!chosen) { error = "No Vulkan 1.1 physical device with graphics and compute queues"; shutdownUnlocked(); return false; }
    const float priority=1.f;
    VkDeviceQueueCreateInfo qg{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qg.queueFamilyIndex=graphics; qg.queueCount=1; qg.pQueuePriorities=&priority;
    std::vector<VkDeviceQueueCreateInfo> qinfos{qg};
    if (compute != graphics) {
        VkDeviceQueueCreateInfo qc{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qc.queueFamilyIndex=compute; qc.queueCount=1; qc.pQueuePriorities=&priority; qinfos.push_back(qc);
    }
    VkPhysicalDeviceFeatures enabled{};
    std::vector<std::string> ownedDeviceExtensions{"VK_KHR_swapchain"};
    if (swappy && swappy->loaded()) {
        for (auto const& extension : swappy->requiredDeviceExtensions(chosen)) {
            if (std::find(ownedDeviceExtensions.begin(), ownedDeviceExtensions.end(), extension) ==
                ownedDeviceExtensions.end()) ownedDeviceExtensions.push_back(extension);
        }
    }
    // SwappyVk benefits from GOOGLE_display_timing, but its fallback mode works without it.
    if (hasDeviceExtension(chosen, "VK_GOOGLE_display_timing") &&
        std::find(ownedDeviceExtensions.begin(), ownedDeviceExtensions.end(), "VK_GOOGLE_display_timing") ==
            ownedDeviceExtensions.end())
        ownedDeviceExtensions.emplace_back("VK_GOOGLE_display_timing");
    std::vector<char const*> deviceExtensions;
    deviceExtensions.reserve(ownedDeviceExtensions.size());
    for (auto const& extension : ownedDeviceExtensions) deviceExtensions.push_back(extension.c_str());
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount=static_cast<std::uint32_t>(qinfos.size());
    dci.pQueueCreateInfos=qinfos.data();
    dci.enabledExtensionCount=static_cast<std::uint32_t>(deviceExtensions.size());
    dci.ppEnabledExtensionNames=deviceExtensions.data();
    dci.pEnabledFeatures=&enabled;
    result=vkCreateDevice(chosen,&dci,nullptr,&m_device);
    if (result != VK_SUCCESS) { error="vkCreateDevice failed: "+std::to_string(result); shutdownUnlocked(); return false; }
    m_physicalDevice=chosen;
    vkGetDeviceQueue(m_device,graphics,0,&m_graphicsQueue);
    vkGetDeviceQueue(m_device,compute,0,&m_computeQueue);
    VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    poolInfo.queueFamilyIndex = graphics;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT |
                     VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    result = vkCreateCommandPool(m_device, &poolInfo, nullptr, &m_graphicsCommandPool);
    if (result != VK_SUCCESS) {
        error = "vkCreateCommandPool failed: " + std::to_string(result);
        shutdownUnlocked(); return false;
    }
    VkCommandBufferAllocateInfo commandInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    commandInfo.commandPool = m_graphicsCommandPool;
    commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commandInfo.commandBufferCount = 1;
    result = vkAllocateCommandBuffers(m_device, &commandInfo, &m_immediateCommandBuffer);
    if (result != VK_SUCCESS) {
        error = "vkAllocateCommandBuffers failed: " + std::to_string(result);
        shutdownUnlocked(); return false;
    }
    VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    result = vkCreateFence(m_device, &fenceInfo, nullptr, &m_immediateFence);
    if (result != VK_SUCCESS) {
        error = "vkCreateFence failed: " + std::to_string(result);
        shutdownUnlocked(); return false;
    }
    m_info.name=chosenProps.deviceName; m_info.driver=versionString(chosenProps.driverVersion);
    m_info.apiVersion=chosenProps.apiVersion; m_info.vendorID=chosenProps.vendorID; m_info.deviceID=chosenProps.deviceID;
    m_info.graphicsQueueFamily=graphics; m_info.computeQueueFamily=compute;
    m_info.supportsGraphics=m_graphicsQueue!=VK_NULL_HANDLE; m_info.supportsCompute=m_computeQueue!=VK_NULL_HANDLE;
    error.clear(); return true;
}
void VulkanRuntime::shutdownUnlocked() {
    if (m_device) {
        vkDeviceWaitIdle(m_device);
        if (m_immediateFence) vkDestroyFence(m_device, m_immediateFence, nullptr);
        m_immediateFence = VK_NULL_HANDLE;
        m_immediateCommandBuffer = VK_NULL_HANDLE;
        if (m_graphicsCommandPool) vkDestroyCommandPool(m_device, m_graphicsCommandPool, nullptr);
        m_graphicsCommandPool = VK_NULL_HANDLE;
        vkDestroyDevice(m_device,nullptr);
    }
    m_device=VK_NULL_HANDLE; m_graphicsQueue=VK_NULL_HANDLE; m_computeQueue=VK_NULL_HANDLE; m_physicalDevice=VK_NULL_HANDLE;
    m_graphicsCommandPool = VK_NULL_HANDLE; m_immediateCommandBuffer = VK_NULL_HANDLE; m_immediateFence = VK_NULL_HANDLE;
    if (m_instance) vkDestroyInstance(m_instance,nullptr);
    m_instance=VK_NULL_HANDLE; m_info={};
}
void VulkanRuntime::shutdown() { std::lock_guard<std::mutex> lock(m_mutex); shutdownUnlocked(); }
bool VulkanRuntime::ready() const { std::lock_guard<std::mutex> lock(m_mutex); return m_instance && m_device && m_graphicsQueue && m_computeQueue; }
VulkanDeviceInfo VulkanRuntime::deviceInfo() const { std::lock_guard<std::mutex> lock(m_mutex); return m_info; }
VkInstance VulkanRuntime::instance() const { std::lock_guard<std::mutex> lock(m_mutex); return m_instance; }
VkPhysicalDevice VulkanRuntime::physicalDevice() const { std::lock_guard<std::mutex> lock(m_mutex); return m_physicalDevice; }
VkDevice VulkanRuntime::device() const { std::lock_guard<std::mutex> lock(m_mutex); return m_device; }
VkQueue VulkanRuntime::graphicsQueue() const { std::lock_guard<std::mutex> lock(m_mutex); return m_graphicsQueue; }
VkQueue VulkanRuntime::computeQueue() const { std::lock_guard<std::mutex> lock(m_mutex); return m_computeQueue; }
VkCommandPool VulkanRuntime::graphicsCommandPool() const { std::lock_guard<std::mutex> lock(m_mutex); return m_graphicsCommandPool; }
VkCommandBuffer VulkanRuntime::immediateCommandBuffer() const { std::lock_guard<std::mutex> lock(m_mutex); return m_immediateCommandBuffer; }
bool VulkanRuntime::executeImmediate(void (*record)(VkCommandBuffer, void*), void* userData, std::string& error) {
    if (!record) { error = "Immediate command callback is null"; return false; }
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_device || !m_graphicsQueue || !m_graphicsCommandPool || !m_immediateCommandBuffer || !m_immediateFence) {
        error = "Vulkan runtime is not ready"; return false;
    }
    VkResult result = vkWaitForFences(m_device, 1, &m_immediateFence, VK_TRUE, UINT64_MAX);
    if (result != VK_SUCCESS) { error = "vkWaitForFences failed: " + std::to_string(result); return false; }
    result = vkResetCommandBuffer(m_immediateCommandBuffer, 0);
    if (result != VK_SUCCESS) { error = "vkResetCommandBuffer failed: " + std::to_string(result); return false; }
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    result = vkBeginCommandBuffer(m_immediateCommandBuffer, &begin);
    if (result != VK_SUCCESS) { error = "vkBeginCommandBuffer failed: " + std::to_string(result); return false; }
    record(m_immediateCommandBuffer, userData);
    result = vkEndCommandBuffer(m_immediateCommandBuffer);
    if (result != VK_SUCCESS) { error = "vkEndCommandBuffer failed: " + std::to_string(result); return false; }
    result = vkResetFences(m_device, 1, &m_immediateFence);
    if (result != VK_SUCCESS) { error = "vkResetFences failed: " + std::to_string(result); return false; }
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1; submit.pCommandBuffers = &m_immediateCommandBuffer;
    result = vkQueueSubmit(m_graphicsQueue, 1, &submit, m_immediateFence);
    if (result != VK_SUCCESS) {
        error = "vkQueueSubmit failed: " + std::to_string(result);
        vkDestroyFence(m_device, m_immediateFence, nullptr);
        m_immediateFence = VK_NULL_HANDLE;
        VkFenceCreateInfo recoveryFence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        recoveryFence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        if (vkCreateFence(m_device, &recoveryFence, nullptr, &m_immediateFence) != VK_SUCCESS)
            shutdownUnlocked();
        return false;
    }
    result = vkWaitForFences(m_device, 1, &m_immediateFence, VK_TRUE, UINT64_MAX);
    if (result != VK_SUCCESS) { error = "Immediate Vulkan submission did not complete: " + std::to_string(result); return false; }
    error.clear(); return true;
}
} // namespace bv::render
