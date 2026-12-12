#pragma once

#if defined(GEODE_IS_ANDROID64)
#include "AngleVulkanDeviceBridge.hpp"
#include "../../third_party/ArmASR/include/host/backends/vk/ffxm_vk.h"
#include "../../third_party/ArmASR/include/host/ffxm_fsr2.h"
#include <cstddef>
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
    bool createEffectContext(uint32_t width, uint32_t height);
    arm::FfxmErrorCode dispatch(const arm::FfxmFsr2DispatchDescription& description);
    void reset();
    bool ready() const { return m_ready; }
    arm::FfxmInterface* interface() { return m_ready ? &m_interface : nullptr; }
    VkCommandBuffer commandBuffer() const { return m_commandBuffer; }

private:
    arm::FfxmInterface m_interface{};
    arm::FfxmFsr2Context m_fsr2Context{};
    std::vector<std::max_align_t> m_scratch;
    VkCommandPool m_commandPool = VK_NULL_HANDLE;
    VkCommandBuffer m_commandBuffer = VK_NULL_HANDLE;
    const AngleVulkanDeviceBridge* m_angle = nullptr;
    PFN_vkDestroyCommandPool m_destroyCommandPool = nullptr;
    VkFence m_fence = VK_NULL_HANDLE;
    PFN_vkDestroyFence m_destroyFence = nullptr;
    uint32_t m_width = 0;
    uint32_t m_height = 0;
    bool m_contextCreated = false;
    bool m_ready = false;
};

} // namespace bv::render
#endif
