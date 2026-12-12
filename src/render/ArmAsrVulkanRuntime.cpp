#include "ArmAsrVulkanRuntime.hpp"

#if defined(GEODE_IS_ANDROID64)
namespace bv::render {

ArmAsrVulkanRuntime::~ArmAsrVulkanRuntime() { reset(); }

bool ArmAsrVulkanRuntime::initialize(const AngleVulkanDeviceBridge& angle, uint32_t width, uint32_t height) {
    if (m_ready) return m_angle == &angle && angle.ready() && m_width == width && m_height == height;
    if (width < 16 || height < 16) return false;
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

    m_angle = &angle;
    auto createFence = reinterpret_cast<PFN_vkCreateFence>(
        angle.deviceProcAddr()(angle.device(), "vkCreateFence"));
    m_destroyFence = reinterpret_cast<PFN_vkDestroyFence>(
        angle.deviceProcAddr()(angle.device(), "vkDestroyFence"));
    if (!createFence || !m_destroyFence) {
        reset();
        return false;
    }
    VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (createFence(angle.device(), &fenceInfo, nullptr, &m_fence) != VK_SUCCESS ||
        m_fence == VK_NULL_HANDLE) {
        reset();
        return false;
    }

    auto createCommandPool = reinterpret_cast<PFN_vkCreateCommandPool>(
        angle.deviceProcAddr()(angle.device(), "vkCreateCommandPool"));
    auto allocateCommandBuffers = reinterpret_cast<PFN_vkAllocateCommandBuffers>(
        angle.deviceProcAddr()(angle.device(), "vkAllocateCommandBuffers"));
    m_destroyCommandPool = reinterpret_cast<PFN_vkDestroyCommandPool>(
        angle.deviceProcAddr()(angle.device(), "vkDestroyCommandPool"));
    if (!createCommandPool || !allocateCommandBuffers || !m_destroyCommandPool) {
        reset();
        return false;
    }

    VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = angle.queueFamily();
    if (createCommandPool(angle.device(), &poolInfo, nullptr, &m_commandPool) != VK_SUCCESS ||
        m_commandPool == VK_NULL_HANDLE) {
        reset();
        return false;
    }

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

    m_width = width;
    m_height = height;
    m_ready = true;
    return true;
}

bool ArmAsrVulkanRuntime::createEffectContext(uint32_t width, uint32_t height) {
    if (!m_ready || !m_angle || width < 16 || height < 16)
        return false;
    if (m_contextCreated && m_width == width && m_height == height)
        return true;
    if (m_contextCreated) {
        arm::ffxmFsr2ContextDestroy(&m_fsr2Context);
        m_contextCreated = false;
    }

    arm::FfxmFsr2ContextDescription description{};
    description.qualityMode = arm::FFXM_FSR2_SHADER_QUALITY_MODE_QUALITY;
    description.flags = arm::FFXM_FSR2_ENABLE_AUTO_EXPOSURE;
    description.maxRenderSize = {width, height};
    description.displaySize = {width, height};
    description.backendInterface = m_interface;
    const auto contextResult = arm::ffxmFsr2ContextCreate(&m_fsr2Context, &description);
    if (contextResult != arm::FFXM_OK)
        return false;
    m_width = width;
    m_height = height;
    m_contextCreated = true;
    return true;
}

arm::FfxmErrorCode ArmAsrVulkanRuntime::dispatch(
    const arm::FfxmFsr2DispatchDescription& description) {
    if (!m_ready || !m_contextCreated || !m_angle || !m_commandBuffer ||
        !m_fence || !m_destroyFence)
        return arm::FFXM_ERROR_NULL_DEVICE;

    auto get = m_angle->deviceProcAddr();
    auto begin = reinterpret_cast<PFN_vkBeginCommandBuffer>(
        get(m_angle->device(), "vkBeginCommandBuffer"));
    auto end = reinterpret_cast<PFN_vkEndCommandBuffer>(
        get(m_angle->device(), "vkEndCommandBuffer"));
    auto resetCommand = reinterpret_cast<PFN_vkResetCommandBuffer>(
        get(m_angle->device(), "vkResetCommandBuffer"));
    auto resetFences = reinterpret_cast<PFN_vkResetFences>(
        get(m_angle->device(), "vkResetFences"));
    auto waitForFences = reinterpret_cast<PFN_vkWaitForFences>(
        get(m_angle->device(), "vkWaitForFences"));
    auto queueSubmit = reinterpret_cast<PFN_vkQueueSubmit>(
        get(m_angle->device(), "vkQueueSubmit"));
    if (!begin || !end || !resetCommand || !resetFences ||
        !waitForFences || !queueSubmit)
        return arm::FFXM_ERROR_BACKEND_API_ERROR;

    if (resetCommand(m_commandBuffer, 0) != VK_SUCCESS)
        return arm::FFXM_ERROR_BACKEND_API_ERROR;
    VkCommandBufferBeginInfo beginInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (begin(m_commandBuffer, &beginInfo) != VK_SUCCESS)
        return arm::FFXM_ERROR_BACKEND_API_ERROR;

    auto dispatchDescription = description;
    dispatchDescription.commandList = arm::ffxmGetCommandListVK(m_commandBuffer);
    const auto dispatchResult = arm::ffxmFsr2ContextDispatch(
        &m_fsr2Context, &dispatchDescription);
    if (dispatchResult != arm::FFXM_OK) {
        resetCommand(m_commandBuffer, 0);
        return dispatchResult;
    }
    if (end(m_commandBuffer) != VK_SUCCESS) {
        resetCommand(m_commandBuffer, 0);
        return arm::FFXM_ERROR_BACKEND_API_ERROR;
    }
    if (resetFences(m_angle->device(), 1, &m_fence) != VK_SUCCESS) {
        resetCommand(m_commandBuffer, 0);
        return arm::FFXM_ERROR_BACKEND_API_ERROR;
    }

    VkSubmitInfo submitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &m_commandBuffer;
    if (!m_angle->lockQueue())
        return arm::FFXM_ERROR_BACKEND_API_ERROR;
    const VkResult submitResult = queueSubmit(m_angle->queue(), 1, &submitInfo, m_fence);
    m_angle->unlockQueue();
    if (submitResult != VK_SUCCESS)
        return arm::FFXM_ERROR_BACKEND_API_ERROR;

    return waitForFences(m_angle->device(), 1, &m_fence, VK_TRUE, UINT64_MAX) == VK_SUCCESS
        ? arm::FFXM_OK : arm::FFXM_ERROR_BACKEND_API_ERROR;
}

void ArmAsrVulkanRuntime::reset() {
    // No ASR dispatch is submitted until valid Vulkan color/depth/motion inputs
    // are imported. Context destruction therefore has no outstanding ASR work.
    if (m_contextCreated) arm::ffxmFsr2ContextDestroy(&m_fsr2Context);
    m_contextCreated = false;
    if (m_angle && m_fence && m_destroyFence)
        m_destroyFence(m_angle->device(), m_fence, nullptr);
    m_fence = VK_NULL_HANDLE;
    m_destroyFence = nullptr;
    if (m_angle && m_commandPool && m_destroyCommandPool)
        m_destroyCommandPool(m_angle->device(), m_commandPool, nullptr);
    m_commandPool = VK_NULL_HANDLE;
    m_commandBuffer = VK_NULL_HANDLE;
    m_destroyCommandPool = nullptr;
    m_angle = nullptr;
    m_scratch.clear();
    m_interface = {};
    m_width = 0;
    m_height = 0;
    m_ready = false;
}

} // namespace bv::render
#endif
