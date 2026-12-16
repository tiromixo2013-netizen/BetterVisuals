#include "UnifiedVulkanResourceManager.hpp"\n\n#include <algorithm>

namespace bv::render {

bool UnifiedVulkanResourceManager::bindBorrowedDevice(
    BorrowedDevice const& device, std::string& error
) {
    std::lock_guard lock(m_mutex);
    if (m_deviceBound) {
        error = "A borrowed Vulkan device is already bound; rebinding is not permitted.";
        return false;
    }
    if (!device.instance || !device.physicalDevice || !device.device ||
        !device.graphicsQueue || device.graphicsQueueFamily == VK_QUEUE_FAMILY_IGNORED) {
        error = "Incomplete borrowed Vulkan device context.";
        return false;
    }
    m_device = device;
    m_deviceBound = true;
    error.clear();
    return true;
}

bool UnifiedVulkanResourceManager::deviceBound() const {
    std::lock_guard lock(m_mutex);
    return m_deviceBound;
}

UnifiedVulkanResourceManager::ResourceId
UnifiedVulkanResourceManager::registerBorrowedResource(
    ResourceDesc const& desc, std::string& error
) {
    std::lock_guard lock(m_mutex);
    if (!m_deviceBound) {
        error = "No verified borrowed Vulkan device is bound.";
        return 0;
    }
    if (desc.ownership != Ownership::BorrowedAngle) {
        error = "This initial manager core accepts borrowed ANGLE resources only.";
        return 0;
    }
    bool const imageKind = desc.kind == Kind::Image || desc.kind == Kind::History ||
        desc.kind == Kind::ProxyDepth || desc.kind == Kind::ReactiveMask;
    bool const bufferKind = desc.kind == Kind::Buffer || desc.kind == Kind::MotionVectors;
    if ((imageKind && (!desc.image || desc.format == VK_FORMAT_UNDEFINED ||
            !desc.extent.width || !desc.extent.height)) ||
        (bufferKind && !desc.buffer)) {
        error = "Resource handle or required image metadata is missing.";
        return 0;
    }
    ResourceId const id = m_nextId++;
    Entry entry{};
    entry.snapshot.id = id;
    entry.snapshot.generation = 1;
    entry.snapshot.desc = desc;
    m_resources.emplace(id, entry);
    error.clear();
    return id;
}

bool UnifiedVulkanResourceManager::unregisterResource(ResourceId id, std::string& error) {
    std::lock_guard lock(m_mutex);
    auto it = m_resources.find(id);
    if (it == m_resources.end()) {
        error = "Unknown resource ID.";
        return false;
    }
    if (it->second.snapshot.readers != 0) {
        error = "Resource still has active readers.";
        return false;
    }
    m_resources.erase(it); // Borrowed handles are never destroyed here.
    error.clear();
    return true;
}

bool UnifiedVulkanResourceManager::updateResourceState(
    ResourceId id, VkImageLayout layout, VkAccessFlags access,
    VkPipelineStageFlags stage, std::uint32_t queueFamily,
    std::uint64_t frameId, std::string& error
) {
    std::lock_guard lock(m_mutex);
    auto it = m_resources.find(id);
    if (it == m_resources.end()) {
        error = "Unknown resource ID.";
        return false;
    }
    auto& desc = it->second.snapshot.desc;
    if (desc.kind == Kind::Buffer || desc.kind == Kind::MotionVectors) {
        error = "Image layout updates cannot be applied to a buffer resource.";
        return false;
    }
    desc.layout = layout;
    desc.access = access;
    desc.stage = stage;
    desc.queueFamily = queueFamily;
    desc.frameId = frameId;
    ++it->second.snapshot.generation;
    error.clear();
    return true;
}

bool UnifiedVulkanResourceManager::updateBufferState(
    ResourceId id, VkAccessFlags access, VkPipelineStageFlags stage,
    std::uint32_t queueFamily, std::uint64_t frameId, std::string& error
) {
    std::lock_guard lock(m_mutex);
    auto it = m_resources.find(id);
    if (it == m_resources.end()) {
        error = "Unknown resource ID.";
        return false;
    }
    auto& desc = it->second.snapshot.desc;
    if (desc.kind != Kind::Buffer && desc.kind != Kind::MotionVectors) {
        error = "Buffer state updates require a buffer resource.";
        return false;
    }
    desc.access = access;
    desc.stage = stage;
    desc.queueFamily = queueFamily;
    desc.frameId = frameId;
    ++it->second.snapshot.generation;
    error.clear();
    return true;
}

bool UnifiedVulkanResourceManager::acquireRead(
    ResourceId id, ResourceSnapshot& out, std::string& error
) {
    std::lock_guard lock(m_mutex);
    auto it = m_resources.find(id);
    if (it == m_resources.end()) {
        error = "Unknown resource ID.";
        return false;
    }
    ++it->second.snapshot.readers;
    out = it->second.snapshot;
    error.clear();
    return true;
}

bool UnifiedVulkanResourceManager::releaseRead(ResourceId id, std::string& error) {
    std::lock_guard lock(m_mutex);
    auto it = m_resources.find(id);
    if (it == m_resources.end() || it->second.snapshot.readers == 0) {
        error = "Unknown resource ID or unmatched reader release.";
        return false;
    }
    --it->second.snapshot.readers;
    error.clear();
    return true;
}

bool UnifiedVulkanResourceManager::registerTechnology(
    TechnologyRequirements const& requirements, std::string& error
) {
    std::lock_guard lock(m_mutex);
    if (!requirements.id) {
        error = "Technology ID zero is reserved.";
        return false;
    }
    if (m_technologies.contains(requirements.id)) {
        error = "Technology is already registered.";
        return false;
    }
    m_technologies.emplace(requirements.id, requirements);
    error.clear();
    return true;
}

bool UnifiedVulkanResourceManager::addFramePass(
    FramePass const& pass, std::string& error
) {
    std::lock_guard lock(m_mutex);
    if (pass.id == 0 || pass.technology == 0) {
        error = "Frame pass and technology IDs must be non-zero.";
        return false;
    }
    if (!m_technologies.contains(pass.technology)) {
        error = "Frame pass technology is not registered.";
        return false;
    }
    if (std::any_of(m_passes.begin(), m_passes.end(),
            [&](FramePass const& existing) { return existing.id == pass.id; })) {
        error = "Frame pass ID is already registered.";
        return false;
    }
    if (pass.resources.empty()) {
        error = "Frame pass must declare at least one resource dependency.";
        return false;
    }
    for (auto const& use : pass.resources) {
        if (use.resource == 0 || !m_resources.contains(use.resource)) {
            error = "Frame pass references an unknown resource.";
            return false;
        }
    }
    m_passes.push_back(pass);
    error.clear();
    return true;
}

bool UnifiedVulkanResourceManager::buildExecutionOrder(
    std::vector<std::uint32_t>& orderedPassIds, std::string& error
) const {
    std::lock_guard lock(m_mutex);
    orderedPassIds.clear();
    const std::size_t count = m_passes.size();
    std::vector<std::vector<std::size_t>> edges(count);
    std::vector<std::size_t> indegree(count, 0);
    std::unordered_map<ResourceId, std::size_t> lastWriter;
    std::unordered_map<ResourceId, std::vector<std::size_t>> readers;

    auto addEdge = [&](std::size_t from, std::size_t to) {
        if (from == to) return;
        auto& outgoing = edges[from];
        if (std::find(outgoing.begin(), outgoing.end(), to) == outgoing.end()) {
            outgoing.push_back(to);
            ++indegree[to];
        }
    };

    for (std::size_t i = 0; i < count; ++i) {
        for (auto const& use : m_passes[i].resources) {
            auto writer = lastWriter.find(use.resource);
            if (writer != lastWriter.end()) addEdge(writer->second, i);

            bool const writes = use.mode == AccessMode::Write || use.mode == AccessMode::ReadWrite;
            bool const reads = use.mode == AccessMode::Read || use.mode == AccessMode::ReadWrite;
            if (writes) {
                auto priorReaders = readers.find(use.resource);
                if (priorReaders != readers.end()) {
                    for (auto reader : priorReaders->second) addEdge(reader, i);
                    priorReaders->second.clear();
                }
                lastWriter[use.resource] = i;
            } else if (reads) {
                readers[use.resource].push_back(i);
            }
        }
    }

    std::vector<bool> emitted(count, false);
    for (std::size_t emittedCount = 0; emittedCount < count; ++emittedCount) {
        std::size_t next = count;
        for (std::size_t i = 0; i < count; ++i) {
            if (!emitted[i] && indegree[i] == 0) { next = i; break; }
        }
        if (next == count) {
            orderedPassIds.clear();
            error = "Frame graph contains a dependency cycle.";
            return false;
        }
        emitted[next] = true;
        orderedPassIds.push_back(m_passes[next].id);
        for (auto target : edges[next]) --indegree[target];
    }
    error.clear();
    return true;
}

void UnifiedVulkanResourceManager::clearFramePasses() {
    std::lock_guard lock(m_mutex);
    m_passes.clear();
}

bool UnifiedVulkanResourceManager::publishAuxiliaryFrame(
    AuxiliaryFrame const& frame, std::string& error
) {
    std::lock_guard lock(m_mutex);
    if (frame.frameId == 0) {
        error = "Auxiliary frame ID must be non-zero.";
        return false;
    }
    if ((frame.motionValidity == AuxiliaryValidity::Missing) != (frame.motionHistory == nullptr) ||
        (frame.depthValidity == AuxiliaryValidity::Missing) != (frame.proxyDepthHistory == nullptr)) {
        error = "Auxiliary provider pointer and validity state disagree.";
        return false;
    }
    if (m_historyValid && frame.frameId <= m_auxiliary.frameId) {
        error = "Auxiliary frame IDs must increase monotonically.";
        return false;
    }
    m_auxiliary = frame;
    m_historyValid = true;
    error.clear();
    return true;
}

bool UnifiedVulkanResourceManager::getAuxiliaryFrame(
    TechnologyId consumer, AuxiliaryFrame& out, std::string& error
) const {
    std::lock_guard lock(m_mutex);
    auto tech = m_technologies.find(consumer);
    if (tech == m_technologies.end()) {
        error = "Technology is not registered.";
        return false;
    }
    if (!m_historyValid) {
        error = "No valid auxiliary frame has been published.";
        return false;
    }
    auto const& req = tech->second;
    if (req.wantsMotion) {
        if (!m_auxiliary.motionHistory ||
            m_auxiliary.motionValidity == AuxiliaryValidity::Missing ||
            m_auxiliary.motionValidity == AuxiliaryValidity::Stale ||
            m_auxiliary.motionValidity == AuxiliaryValidity::Invalid ||
            (req.requiresCompleteMotion && !m_auxiliary.motionIsPerPixel)) {
            error = "Requested motion data is unavailable or below the required quality.";
            return false;
        }
    }
    if (req.wantsDepthProxy) {
        if (!m_auxiliary.proxyDepthHistory ||
            m_auxiliary.depthValidity == AuxiliaryValidity::Missing ||
            m_auxiliary.depthValidity == AuxiliaryValidity::Stale ||
            m_auxiliary.depthValidity == AuxiliaryValidity::Invalid ||
            (req.requiresGeometricDepth && !m_auxiliary.depthIsGeometric)) {
            error = "Requested depth data is unavailable or below the required quality.";
            return false;
        }
    }
    out = m_auxiliary;
    error.clear();
    return true;
}

void UnifiedVulkanResourceManager::invalidateHistory() {
    std::lock_guard lock(m_mutex);
    m_historyValid = false;
    m_auxiliary = {};
}

void UnifiedVulkanResourceManager::clear() {
    std::lock_guard lock(m_mutex);
    m_resources.clear();
    m_technologies.clear();\n    m_passes.clear();
    m_auxiliary = {};
    m_historyValid = false;
    // Keep borrowed device binding: this manager does not own the handles.
    m_nextId = 1;
}

} // namespace bv::render
