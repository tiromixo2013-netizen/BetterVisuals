#pragma once

#include "ArmAsrGlesResourceRegistry.hpp"
#include "FullscreenQuad.hpp"
#include <host/ffxm_types.h>

namespace bv::render {

class ArmAsrGlesFragmentExecutor;
struct ArmAsrGlesFragmentSchedulerContext {
    ArmAsrGlesFragmentExecutor* executor = nullptr;
    void* backendUserData = nullptr;
};

struct ArmAsrGlesFragmentApi {
    using ResolveProgram = GLuint (*)(const arm::FfxmPipelineState&, void*);
    using BindResources = bool (*)(const arm::FfxmFragmentJobDescription&, GLuint, void*);
    using RestoreResources = void (*)(void*);
    ResolveProgram resolveProgram = nullptr;
    BindResources bindResources = nullptr;
    RestoreResources restoreResources = nullptr;
    bool ready() const { return resolveProgram && bindResources && restoreResources; }
};

class ArmAsrGlesFragmentExecutor final {
public:
    explicit ArmAsrGlesFragmentExecutor(
        const ArmAsrGlesResourceRegistry& resources, ArmAsrGlesFragmentApi api = {});
    ~ArmAsrGlesFragmentExecutor();
    ArmAsrGlesFragmentExecutor(const ArmAsrGlesFragmentExecutor&) = delete;
    ArmAsrGlesFragmentExecutor& operator=(const ArmAsrGlesFragmentExecutor&) = delete;
    void setApi(ArmAsrGlesFragmentApi api) { m_api = api; }
    bool execute(const arm::FfxmFragmentJobDescription& job, void* userData);
    static bool schedulerCallback(const arm::FfxmFragmentJobDescription& job, void* userData);
    void reset();
private:
    const ArmAsrGlesResourceRegistry& m_resources;
    ArmAsrGlesFragmentApi m_api;
    FullscreenQuad m_quad;
    GLuint m_framebuffer = 0;
};

} // namespace bv::render
