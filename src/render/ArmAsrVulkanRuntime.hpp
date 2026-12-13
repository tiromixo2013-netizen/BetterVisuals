#pragma once

#if defined(GEODE_IS_ANDROID64)
#include "AngleVulkanDeviceBridge.hpp"
#include "../../third_party/ArmASR/include/host/backends/vk/ffxm_vk.h"
#include "../../third_party/ArmASR/include/host/ffxm_fsr2.h"
#include <cstddef>
#include <memory>
#include <vector>

namespace bv::render {

// Owns ASR scratch memory and command-pool objects only. Vulkan
// instance/device/queue handles are borrowed from ANGLE and never destroyed.
class ArmAsrVulkanRuntime final {
public:
    ArmAsrVulkanRuntime() = default;
    ~ArmAsrVulkanRuntime();
    ArmAsrVulkanRuntime(const ArmAsrVulkanRuntime&) = delete;
    ArmAsrVulkanRuntime& operator=(const ArmAsrVulkanRuntime&) = delete;

    bool initialize(const AngleVulkanDeviceBridge& angle, uint32_t width, uint32_t height);
    bool createEffectContext(uint32_t renderWidth, uint32_t renderHeight,
        uint32_t displayWidth, uint32_t displayHeight);
    void invalidateFrameResources();
    arm::FfxmErrorCode dispatch(const arm::FfxmFsr2DispatchDescription& description);
    // Export an ANGLE-owned EGLImage as a borrowed VkImage and wrap it for FFXM.
    // The returned resource is valid while this runtime retains its import record.
    bool importEglImage(EGLImageKHR image, const arm::FfxmResourceDescription& description,
        arm::FfxmResourceStates state, wchar_t const* name, arm::FfxmResource& outResource);
    void reset();
    bool ready() const { return m_ready; }
    const char* failureReason() const { return m_failureReason; }
    int lastFfxmErrorCode() const { return m_lastFfxmErrorCode; }
    arm::FfxmInterface* interface() { return m_ready ? &m_interface : nullptr; }
    VkCommandBuffer commandBuffer() const { return m_commandBuffer; }
    bool historyNeedsReset() const { return m_resetHistory; }
    void markHistoryValid() { m_resetHistory = false; }

private:
    struct ImportedImage {
        EGLImageKHR eglImage = EGL_NO_IMAGE_KHR;
        arm::FfxmResourceDescription description{};
        arm::FfxmResourceStates state = arm::FFXM_RESOURCE_STATE_COMPUTE_READ;
        VkImage image = VK_NULL_HANDLE;
        VkImageCreateInfo createInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        arm::FfxmResource resource{};
    };
    arm::FfxmInterface m_interface{};
    arm::FfxmFsr2Context m_fsr2Context{};
    std::vector<std::max_align_t> m_scratch;
    std::vector<std::unique_ptr<ImportedImage>> m_importedImages;
    VkCommandPool m_commandPool = VK_NULL_HANDLE;
    VkCommandBuffer m_commandBuffer = VK_NULL_HANDLE;
    const AngleVulkanDeviceBridge* m_angle = nullptr;
    PFN_vkDestroyCommandPool m_destroyCommandPool = nullptr;
    VkFence m_fence = VK_NULL_HANDLE;
    PFN_vkDestroyFence m_destroyFence = nullptr;
    uint32_t m_width = 0;
    uint32_t m_height = 0;
    uint32_t m_displayWidth = 0;
    uint32_t m_displayHeight = 0;
    uint32_t m_maxRenderWidth = 0;
    uint32_t m_maxRenderHeight = 0;
    bool m_contextCreated = false;
    bool m_ready = false;
    bool m_resetHistory = true;
    const char* m_failureReason = "not_initialized";
    int m_lastFfxmErrorCode = 0;
};

// Called on the ANGLE GL thread after the GLES scene inputs have been rendered.
void resetArmAsrFrameResources();
bool dispatchArmAsrFrame(EGLImageKHR colorImage, EGLImageKHR depthImage,
    EGLImageKHR motionImage, EGLImageKHR outputImage,
    uint32_t renderWidth, uint32_t renderHeight,
    uint32_t displayWidth, uint32_t displayHeight, float frameTimeDeltaMs);

} // namespace bv::render
#endif
