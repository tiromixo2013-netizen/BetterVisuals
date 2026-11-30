#pragma once

#include "ArmAsrGlesJobScheduler.hpp"
#include <Geode/cocos/platform/CCGL.h>

namespace bv::render {

// GLES 3.1+ entry points are loaded from the active EGL context. Resource
// binding remains an explicit backend callback because FFXM resource indices
// are backend-owned and must never be mistaken for raw GL object names.
struct ArmAsrGlesComputeApi {
    using DispatchCompute = void (*)(GLuint, GLuint, GLuint);
    using MemoryBarrier = void (*)(GLbitfield);
    using ResolveProgram = GLuint (*)(const arm::FfxmPipelineState&, void*);
    using BindResources = bool (*)(const arm::FfxmComputeJobDescription&, GLuint, void*);
    using RestoreResources = void (*)(void*);

    DispatchCompute dispatchCompute = nullptr;
    MemoryBarrier memoryBarrier = nullptr;
    ResolveProgram resolveProgram = nullptr;
    BindResources bindResources = nullptr;
    RestoreResources restoreResources = nullptr;

    bool ready() const {
        return dispatchCompute && memoryBarrier && resolveProgram && bindResources && restoreResources;
    }
};

class ArmAsrGlesJobExecutor final {
public:
    explicit ArmAsrGlesJobExecutor(ArmAsrGlesComputeApi api = {}) : m_api(api) {}
    void setApi(ArmAsrGlesComputeApi api) { m_api = api; }

    // Executes a real GLES compute dispatch. Unsupported FFXM job kinds fail
    // closed; they are never reported as successful no-ops.
    bool execute(const arm::FfxmGpuJobDescription& job, void* userData) const;
    struct SchedulerContext {
        ArmAsrGlesJobExecutor* executor = nullptr;
        void* backendUserData = nullptr;
        bool (*executeFragment)(const arm::FfxmFragmentJobDescription&, void*) = nullptr;
        void* fragmentUserData = nullptr;
        bool (*executeUtilityJob)(const arm::FfxmGpuJobDescription&, void*) = nullptr;
        void* utilityUserData = nullptr;
    };
    static bool schedulerCallback(const arm::FfxmGpuJobDescription& job, void* userData);

private:
    ArmAsrGlesComputeApi m_api;
};

} // namespace bv::render
