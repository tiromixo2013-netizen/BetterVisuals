#pragma once

#include <vulkan/vulkan.h>

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace bv::render {

// Metadata/registry core only. Handles are borrowed; this class never creates or
// destroys a Vulkan device, queue, image, buffer, or synchronization primitive.
class UnifiedVulkanResourceManager final {
public:
    using ResourceId = std::uint64_t;
    using TechnologyId = std::uint32_t;

    enum class Ownership : std::uint8_t { BorrowedAngle, ManagerOwned, TechnologyOwned };
    enum class Kind : std::uint8_t { Image, Buffer, MotionVectors, ProxyDepth, History, ReactiveMask };
    enum class AuxiliaryValidity : std::uint8_t { Missing, ValidApproximate, ValidComplete, Stale, Invalid };

    struct BorrowedDevice {
        VkInstance instance = VK_NULL_HANDLE;
        VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
        VkDevice device = VK_NULL_HANDLE;
        VkQueue graphicsQueue = VK_NULL_HANDLE;
        VkQueue computeQueue = VK_NULL_HANDLE;
        std::uint32_t graphicsQueueFamily = VK_QUEUE_FAMILY_IGNORED;
        std::uint32_t computeQueueFamily = VK_QUEUE_FAMILY_IGNORED;
    };

    struct ResourceDesc {
        Kind kind = Kind::Image;
        Ownership ownership = Ownership::BorrowedAngle;
        VkImage image = VK_NULL_HANDLE;
        VkBuffer buffer = VK_NULL_HANDLE;
        VkFormat format = VK_FORMAT_UNDEFINED;
        VkExtent2D extent{0, 0};
        VkImageUsageFlags imageUsage = 0;
        VkBufferUsageFlags bufferUsage = 0;
        VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkAccessFlags access = 0;
        VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        std::uint32_t queueFamily = VK_QUEUE_FAMILY_IGNORED;
        TechnologyId producer = 0;
        std::uint64_t frameId = 0;
        bool approximate = false;
    };

    struct ResourceSnapshot {
        ResourceId id = 0;
        std::uint32_t generation = 0;
        ResourceDesc desc{};
        std::uint32_t readers = 0;
    };

    struct AuxiliaryFrame {
        std::uint64_t frameId = 0;
        // Non-owning references to the existing CPU-side history providers.
        // They are not Vulkan images and must not be bound as such.
        void const* motionHistory = nullptr;
        void const* proxyDepthHistory = nullptr;
        AuxiliaryValidity motionValidity = AuxiliaryValidity::Missing;
        AuxiliaryValidity depthValidity = AuxiliaryValidity::Missing;
        bool motionIsPerPixel = false;
        bool depthIsGeometric = false;
    };

    enum class AccessMode : std::uint8_t { Read, Write, ReadWrite };

    struct PassResourceUse {
        ResourceId resource = 0;
        AccessMode mode = AccessMode::Read;
    };

    struct FramePass {
        std::uint32_t id = 0;
        TechnologyId technology = 0;
        std::vector<PassResourceUse> resources;
    };

    struct TechnologyRequirements {
        TechnologyId id = 0;
        bool wantsMotion = false;
        bool wantsDepthProxy = false;
        bool requiresCompleteMotion = false;
        bool requiresGeometricDepth = false;
    };

    bool bindBorrowedDevice(BorrowedDevice const& device, std::string& error);
    bool deviceBound() const;

    ResourceId registerBorrowedResource(ResourceDesc const& desc, std::string& error);
    bool unregisterResource(ResourceId id, std::string& error);
    bool updateResourceState(ResourceId id, VkImageLayout layout, VkAccessFlags access,
        VkPipelineStageFlags stage, std::uint32_t queueFamily, std::uint64_t frameId,
        std::string& error);
    bool updateBufferState(ResourceId id, VkAccessFlags access, VkPipelineStageFlags stage,
        std::uint32_t queueFamily, std::uint64_t frameId, std::string& error);
    bool acquireRead(ResourceId id, ResourceSnapshot& out, std::string& error);
    bool releaseRead(ResourceId id, std::string& error);

    bool registerTechnology(TechnologyRequirements const& requirements, std::string& error);
    bool addFramePass(FramePass const& pass, std::string& error);
    bool buildExecutionOrder(std::vector<std::uint32_t>& orderedPassIds, std::string& error) const;
    void clearFramePasses();
    bool publishAuxiliaryFrame(AuxiliaryFrame const& frame, std::string& error);
    bool getAuxiliaryFrame(TechnologyId consumer, AuxiliaryFrame& out, std::string& error) const;

    void invalidateHistory();
    void clear();

private:
    struct Entry {
        ResourceSnapshot snapshot{};
    };

    mutable std::mutex m_mutex;
    BorrowedDevice m_device{};
    bool m_deviceBound = false;
    bool m_historyValid = false;
    ResourceId m_nextId = 1;
    std::unordered_map<ResourceId, Entry> m_resources;
    std::unordered_map<TechnologyId, TechnologyRequirements> m_technologies;
    std::vector<FramePass> m_passes;
    AuxiliaryFrame m_auxiliary{};
};

} // namespace bv::render
