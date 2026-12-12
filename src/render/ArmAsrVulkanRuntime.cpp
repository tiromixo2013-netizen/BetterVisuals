#include "ArmAsrVulkanRuntime.hpp"

#if defined(GEODE_IS_ANDROID64)
namespace bv::render {

ArmAsrVulkanRuntime::~ArmAsrVulkanRuntime() { reset(); }

bool ArmAsrVulkanRuntime::initialize(const AngleVulkanDeviceBridge& angle) {
    if (m_ready) return m_angle == &angle && angle.ready();
    if (!angle.ready() || !angle.instanceProcAddr() || !angle.deviceProcAddr())
        return false;

    arm::VkDeviceContext deviceContext{};
    deviceContext.vkInstance = angle.instance();
    deviceContext.vkDevice = angle.device();
    deviceContext.vkPhysicalDevice = angle.physicalDevice();
    deviceContext.vkInstanceProcAddr = angle.instanceProcAddr();
    deviceContext.vkDeviceProcAddr = angle.deviceProcAddr();
    deviceContext.vkEnabledDeviceExtensions = angle.enabledDeviceExtensions();
    deviceContext.vkEnabledFeatures = angle.enabledFeatures();

    const arm::FfxmDevice device = arm::ffxmGetDeviceVK(&deviceContext);
    if (!device) return false;

    constexpr size_t kMaxContexts = 1;
    const size_t scratchBytes = arm::ffxmGetScratchMemorySizeVK(
        angle.physicalDevice(), kMaxContexts);
    if (!scratchBytes || scratchBytes > (64u * 1024u * 1024u))
        return false;
    const size_t wordCount = (scratchBytes + sizeof(std::max_align_t) - 1) /
        sizeof(std::max_align_t);
    m_scratch.resize(wordCount);

    const auto interfaceResult = arm::ffxmGetInterfaceVK(
        &m_interface, device, m_scratch.data(),
        m_scratch.size() * sizeof(std::max_align_t), kMaxContexts);
    if (interfaceResult != arm::FFXM_OK) {
        m_scratch.clear();
        m_interface = {};
        return false;
    }

    auto createCommandPool = reinterpret_cast<PFN_vkCreateCommandPool>(
        angle.deviceProcAddr()(angle.device(), "vkCreateCommandPool"));
    auto allocateCommandBuffers = reinterpret_cast<PFN_vkAllocateCommandBuffers>(
        angle.deviceProcAddr()(angle.device(), "vkAllocateCommandBuffers"));
    m_destroyCommandPool = reinterpret_cast<PFN_vkDestroyCommandPool>(
        angle.deviceProcAddr()(angle.device(), "vkDestroyCommandPool"));
    if (!createCommandPool || !allocateCommandBuffers || !m_destroyCommandPool) {
        m_scratch.clear();
        m_interface = {};
        return false;
    }

    VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = angle.queueFamily();
    if (createCommandPool(angle.device(), &poolInfo, nullptr, &m_commandPool) != VK_SUCCESS ||
        m_commandPool == VK_NULL_HANDLE) {
        m_scratch.clear();
        m_interface = {};
        return false;
    }
    // Set the borrowed-device owner before any later failure can call reset().
    m_angle = &angle;

    VkCommandBufferAllocateInfo commandInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    commandInfo.commandPool = m_commandPool;
    commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commandInfo.commandBufferCount = 1;
    if (allocateCommandBuffers(angle.device(), &commandInfo, &m_commandBuffer) != VK_SUCCESS ||
        m_commandBuffer == VK_NULL_HANDLE) {
        reset();
        return false;
    }

    m_angle = &angle;
    m_ready = true;
    return true;
}

void ArmAsrVulkanRuntime::reset() {
    if (m_angle && m_commandPool && m_destroyCommandPool)
        m_destroyCommandPool(m_angle->device(), m_commandPool, nullptr);
    m_commandPool = VK_NULL_HANDLE;
    m_commandBuffer = VK_NULL_HANDLE;
    m_destroyCommandPool = nullptr;
    m_angle = nullptr;
    m_scratch.clear();
    m_interface = {};
    m_ready = false;
}

} // namespace bv::render
#endif
