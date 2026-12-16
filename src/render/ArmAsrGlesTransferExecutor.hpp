#pragma once

#include "ArmAsrGlesResourceRegistry.hpp"
#include <host/ffxm_types.h>

namespace bv::render {

struct ArmAsrGlesTransferSchedulerContext {
    class ArmAsrGlesTransferExecutor* executor = nullptr;
    void* backendUserData = nullptr;
};

class ArmAsrGlesTransferExecutor final {
public:
    explicit ArmAsrGlesTransferExecutor(const ArmAsrGlesResourceRegistry& resources)
        : m_resources(resources) {}
    ~ArmAsrGlesTransferExecutor();
    ArmAsrGlesTransferExecutor(const ArmAsrGlesTransferExecutor&) = delete;
    ArmAsrGlesTransferExecutor& operator=(const ArmAsrGlesTransferExecutor&) = delete;

    bool execute(const arm::FfxmGpuJobDescription& job);
    static bool schedulerCallback(const arm::FfxmGpuJobDescription& job, void* userData);
    void reset();

private:
    bool clear(const arm::FfxmClearFloatJobDescription& job);
    bool copy(const arm::FfxmCopyJobDescription& job);

    const ArmAsrGlesResourceRegistry& m_resources;
    GLuint m_readFramebuffer = 0;
    GLuint m_drawFramebuffer = 0;
};

} // namespace bv::render
