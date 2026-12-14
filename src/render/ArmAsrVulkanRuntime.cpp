#include "ArmAsrVulkanRuntime.hpp"

#if defined(GEODE_IS_ANDROID64)
namespace bv::render {

ArmAsrVulkanRuntime::~ArmAsrVulkanRuntime() { reset(); }

bool ArmAsrVulkanRuntime::initialize(const AngleVulkanDeviceBridge& angle, uint32_t width, uint32_t height) {
    m_failureReason = "initializing";
    m_lastFfxmErrorCode = 0;
    if (m_ready) {
        const bool matches = m_angle == &angle && angle.ready() && m_width == width && m_height == height;
        m_failureReason = matches ? "none" : "already_initialized_for_different_device_or_size";
        return matches;
    }
    if (width < 16 || height < 16) {
        m_failureReason = "invalid_surface_dimensions";
        return false;
    }
    if (!angle.ready() || !angle.instanceProcAddr() || !angle.deviceProcAddr()) {
        m_failureReason = "angle_vulkan_device_or_proc_address_unavailable";
        return false;
    }

    // The ANGLE-adapted Arm backend requires the complete borrowed device
    // context. Supplying only VkDevice/VkPhysicalDevice leaves vkInstance and
    // the instance loader null, so ffxmGetDeviceVK rejects the interface.
    arm::VkDeviceContext deviceContext{};
    deviceContext.vkInstance = angle.instance();
    deviceContext.vkDevice = angle.device();
    deviceContext.vkPhysicalDevice = angle.physicalDevice();
    deviceContext.vkInstanceProcAddr = angle.instanceProcAddr();
    deviceContext.vkDeviceProcAddr = angle.deviceProcAddr();
    deviceContext.vkEnabledDeviceExtensions = angle.enabledDeviceExtensions();
    deviceContext.vkEnabledFeatures = angle.enabledFeatures();

    if (!deviceContext.vkInstance || !deviceContext.vkInstanceProcAddr ||
        !deviceContext.vkDeviceProcAddr || !deviceContext.vkEnabledDeviceExtensions ||
        !deviceContext.vkEnabledFeatures) {
        m_failureReason = "incomplete_angle_borrowed_vk_context";
        return false;
    }

    const arm::FfxmDevice device = arm::ffxmGetDeviceVK(&deviceContext);
    if (!device) {
        m_failureReason = "ffxmGetDeviceVK_rejected_angle_context";
        return false;
    }

    constexpr size_t kMaxContexts = 1;
    const size_t scratchBytes = arm::ffxmGetScratchMemorySizeVK(
        angle.physicalDevice(), kMaxContexts);
    if (!scratchBytes || scratchBytes > (64u * 1024u * 1024u)) {
        m_failureReason = "invalid_ffxm_vk_scratch_size";
        return false;
    }
    const size_t wordCount = (scratchBytes + sizeof(std::max_align_t) - 1) /
        sizeof(std::max_align_t);
    m_scratch.resize(wordCount);

    const auto interfaceResult = arm::ffxmGetInterfaceVK(
        &m_interface, device, m_scratch.data(),
        m_scratch.size() * sizeof(std::max_align_t), kMaxContexts);
    if (interfaceResult != arm::FFXM_OK) {
        m_lastFfxmErrorCode = static_cast<int>(interfaceResult);
        m_failureReason = "ffxmGetInterfaceVK_failed";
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
        m_failureReason = "angle_vk_fence_entrypoints_missing";
        reset();
        m_failureReason = "angle_vk_fence_entrypoints_missing";
        return false;
    }
    // The first dispatch resets this fence before queue submission. Start it
    // signaled so vkResetFences is valid on frame one as well as later frames.
    VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    if (createFence(angle.device(), &fenceInfo, nullptr, &m_fence) != VK_SUCCESS ||
        m_fence == VK_NULL_HANDLE) {
        reset();
        m_failureReason = "vkCreateFence_failed";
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
        m_failureReason = "angle_vk_command_pool_entrypoints_missing";
        return false;
    }

    VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = angle.queueFamily();
    if (createCommandPool(angle.device(), &poolInfo, nullptr, &m_commandPool) != VK_SUCCESS ||
        m_commandPool == VK_NULL_HANDLE) {
        reset();
        m_failureReason = "vkCreateCommandPool_failed";
        return false;
    }

    VkCommandBufferAllocateInfo commandInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    commandInfo.commandPool = m_commandPool;
    commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commandInfo.commandBufferCount = 1;
    if (allocateCommandBuffers(angle.device(), &commandInfo, &m_commandBuffer) != VK_SUCCESS ||
        m_commandBuffer == VK_NULL_HANDLE) {
        reset();
        m_failureReason = "vkAllocateCommandBuffers_failed";
        return false;
    }

    m_angle = &angle;

    m_width = width;
    m_height = height;
    m_maxRenderWidth = width;
    m_maxRenderHeight = height;
    m_ready = true;
    m_failureReason = "none";
    m_lastFfxmErrorCode = 0;
    return true;
}

bool ArmAsrVulkanRuntime::createEffectContext(uint32_t renderWidth, uint32_t renderHeight,
    uint32_t displayWidth, uint32_t displayHeight) {
    if (!m_ready || !m_angle || renderWidth < 16 || renderHeight < 16 ||
        displayWidth < 16 || displayHeight < 16 ||
        renderWidth > m_maxRenderWidth || renderHeight > m_maxRenderHeight)
        return false;
    if (m_contextCreated && m_width == renderWidth && m_height == renderHeight &&
        m_displayWidth == displayWidth && m_displayHeight == displayHeight)
        return true;
    if (m_contextCreated) {
        m_importedImages.clear();
        arm::ffxmFsr2ContextDestroy(&m_fsr2Context);
        m_contextCreated = false;
    }

    arm::FfxmFsr2ContextDescription description{};
    description.qualityMode = arm::FFXM_FSR2_SHADER_QUALITY_MODE_QUALITY;
    description.flags = arm::FFXM_FSR2_ENABLE_AUTO_EXPOSURE;
    description.maxRenderSize = {m_maxRenderWidth, m_maxRenderHeight};
    description.displaySize = {displayWidth, displayHeight};
    description.backendInterface = m_interface;
    const auto contextResult = arm::ffxmFsr2ContextCreate(&m_fsr2Context, &description);
    if (contextResult != arm::FFXM_OK)
        return false;
    m_width = renderWidth;
    m_height = renderHeight;
    m_displayWidth = displayWidth;
    m_displayHeight = displayHeight;
    m_resetHistory = true;
    m_contextCreated = true;
    return true;
}

void ArmAsrVulkanRuntime::invalidateFrameResources() {
    if (m_contextCreated) arm::ffxmFsr2ContextDestroy(&m_fsr2Context);
    m_contextCreated = false;
    m_importedImages.clear();
    m_resetHistory = true;
}

bool ArmAsrVulkanRuntime::importEglImage(
    EGLImageKHR image,
    const arm::FfxmResourceDescription& description,
    arm::FfxmResourceStates state,
    wchar_t const* name,
    arm::FfxmResource& outResource) {
    outResource = {};
    if (!m_ready || !m_angle || !m_angle->canExportEglImages() ||
        image == EGL_NO_IMAGE_KHR ||
        description.type != arm::FFXM_RESOURCE_TYPE_TEXTURE2D ||
        !description.width || !description.height)
        return false;

    for (auto const& existing : m_importedImages) {
        if (existing && existing->eglImage == image &&
            existing->description.width == description.width &&
            existing->description.height == description.height &&
            existing->description.format == description.format &&
            existing->description.usage == description.usage &&
            existing->state == state) {
            outResource = existing->resource;
            return outResource.resource != nullptr;
        }
    }

    auto imported = std::make_unique<ImportedImage>();
    imported->eglImage = image;
    imported->description = description;
    imported->state = state;
    if (!m_angle->exportEglImage(image, imported->image, imported->createInfo))
        return false;

    const auto& info = imported->createInfo;
    if (info.imageType != VK_IMAGE_TYPE_2D ||
        info.extent.width != description.width ||
        info.extent.height != description.height ||
        info.extent.depth != 1 || info.arrayLayers != 1 ||
        info.samples != VK_SAMPLE_COUNT_1_BIT)
        return false;

    VkFormat expectedFormat = VK_FORMAT_UNDEFINED;
    switch (description.format) {
        case arm::FFXM_SURFACE_FORMAT_R8G8B8A8_UNORM:
            expectedFormat = VK_FORMAT_R8G8B8A8_UNORM; break;
        case arm::FFXM_SURFACE_FORMAT_R16G16B16A16_FLOAT:
            expectedFormat = VK_FORMAT_R16G16B16A16_SFLOAT; break;
        case arm::FFXM_SURFACE_FORMAT_R16G16_FLOAT:
            expectedFormat = VK_FORMAT_R16G16_SFLOAT; break;
        case arm::FFXM_SURFACE_FORMAT_R32G32_FLOAT:
            expectedFormat = VK_FORMAT_R32G32_SFLOAT; break;
        case arm::FFXM_SURFACE_FORMAT_R32_FLOAT:
            expectedFormat = VK_FORMAT_R32_SFLOAT; break;
        default:
            return false;
    }
    if (info.format != expectedFormat)
        return false;

    VkImageUsageFlags requiredUsage = 0;
    if (description.usage & arm::FFXM_RESOURCE_USAGE_UAV)
        requiredUsage |= VK_IMAGE_USAGE_STORAGE_BIT;
    if (description.usage & arm::FFXM_RESOURCE_USAGE_RENDERTARGET)
        requiredUsage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (description.usage & arm::FFXM_RESOURCE_USAGE_DEPTHTARGET)
        requiredUsage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if (description.usage == arm::FFXM_RESOURCE_USAGE_READ_ONLY)
        requiredUsage |= VK_IMAGE_USAGE_SAMPLED_BIT;
    if ((info.usage & requiredUsage) != requiredUsage)
        return false;

    imported->resource = arm::ffxmGetResourceVK(
        &imported->image, description,
        const_cast<wchar_t*>(name ? name : L"ANGLE shared image"), state);
    if (!imported->resource.resource)
        return false;

    outResource = imported->resource;
    m_importedImages.push_back(std::move(imported));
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
    VkSubmitInfo submitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &m_commandBuffer;
    // Acquire ANGLE's queue lock before resetting the fence. If the lock is
    // unavailable, the still-signaled fence remains valid for the next frame.
    if (!m_angle->lockQueue()) {
        resetCommand(m_commandBuffer, 0);
        return arm::FFXM_ERROR_BACKEND_API_ERROR;
    }
    if (resetFences(m_angle->device(), 1, &m_fence) != VK_SUCCESS) {
        m_angle->unlockQueue();
        resetCommand(m_commandBuffer, 0);
        return arm::FFXM_ERROR_BACKEND_API_ERROR;
    }
    const VkResult submitResult = queueSubmit(m_angle->queue(), 1, &submitInfo, m_fence);
    m_angle->unlockQueue();
    if (submitResult != VK_SUCCESS) {
        // A failed submit leaves the reset fence unsignaled. Recreate it in
        // the signaled state so a transient queue error cannot poison retries.
        if (m_destroyFence) m_destroyFence(m_angle->device(), m_fence, nullptr);
        m_fence = VK_NULL_HANDLE;
        auto createFence = reinterpret_cast<PFN_vkCreateFence>(
            get(m_angle->device(), "vkCreateFence"));
        VkFenceCreateInfo recoveryInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        recoveryInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        if (!createFence || createFence(m_angle->device(), &recoveryInfo, nullptr, &m_fence) != VK_SUCCESS)
            m_fence = VK_NULL_HANDLE;
        resetCommand(m_commandBuffer, 0);
        return arm::FFXM_ERROR_BACKEND_API_ERROR;
    }

    if (waitForFences(m_angle->device(), 1, &m_fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS) {
        m_failureReason = "vkWaitForFences_failed";
        m_ready = false;
        return arm::FFXM_ERROR_BACKEND_API_ERROR;
    }
    return arm::FFXM_OK;
}

void ArmAsrVulkanRuntime::reset() {
    // No ASR dispatch is submitted until valid Vulkan color/depth/motion inputs
    // are imported. Context destruction therefore has no outstanding ASR work.
    if (m_contextCreated) arm::ffxmFsr2ContextDestroy(&m_fsr2Context);
    m_contextCreated = false;
    m_importedImages.clear();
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
    m_displayWidth = 0;
    m_displayHeight = 0;
    m_maxRenderWidth = 0;
    m_maxRenderHeight = 0;
    m_resetHistory = true;
    m_ready = false;
}

} // namespace bv::render
#endif
