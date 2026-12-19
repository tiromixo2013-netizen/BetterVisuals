#pragma once

#include "ArmAsrFfxmResourceBridge.hpp"
#include "ArmAsrGlesFragmentExecutor.hpp"
#include "ArmAsrGlesComputeBinder.hpp"
#include "ArmAsrGlesJobExecutor.hpp"
#include "ArmAsrGlesJobScheduler.hpp"
#include "ArmAsrGlesPipelineRegistry.hpp"
#include "ArmAsrGlesTransferExecutor.hpp"
#include "../../third_party/ArmASR/include/host/ffxm_interface.h"

namespace bv::render {

// FFXM callback table and GLES resource/job bridge. Pipeline creation deliberately
// fails closed until the official GLES 3.2 shader permutation catalog is supplied.
class ArmAsrGlesBackend final {
public:
    ArmAsrGlesBackend(ArmAsrGlesComputeApi computeApi,
                      ArmAsrGlesFragmentApi fragmentApi,
                      void* computeUserData = nullptr,
                      void* fragmentUserData = nullptr);

    ArmAsrGlesBackend(const ArmAsrGlesBackend&) = delete;
    ArmAsrGlesBackend& operator=(const ArmAsrGlesBackend&) = delete;

    bool initialize(arm::FfxmInterface& interface);
    void reset();
    GLuint programForPipeline(const arm::FfxmPipelineState& pipeline) const;

private:
    static ArmAsrGlesBackend* self(arm::FfxmInterface*);
    static arm::FfxmUInt32 getSdkVersion(arm::FfxmInterface*);
    static arm::FfxmErrorCode createContext(arm::FfxmInterface*, arm::FfxmUInt32*);
    static arm::FfxmErrorCode getCapabilities(arm::FfxmInterface*, arm::FfxmDeviceCapabilities*);
    static arm::FfxmErrorCode destroyContext(arm::FfxmInterface*, arm::FfxmUInt32);
    static arm::FfxmErrorCode createResource(arm::FfxmInterface*, const arm::FfxmCreateResourceDescription*, arm::FfxmUInt32, arm::FfxmResourceInternal*);
    static arm::FfxmErrorCode registerResource(arm::FfxmInterface*, const arm::FfxmResource*, arm::FfxmUInt32, arm::FfxmResourceInternal*);
    static arm::FfxmResource getResource(arm::FfxmInterface*, arm::FfxmResourceInternal);
    static arm::FfxmErrorCode unregisterResources(arm::FfxmInterface*, arm::FfxmCommandList, arm::FfxmUInt32);
    static arm::FfxmResourceDescription getResourceDescription(arm::FfxmInterface*, arm::FfxmResourceInternal);
    static arm::FfxmErrorCode destroyResource(arm::FfxmInterface*, arm::FfxmResourceInternal);
    static arm::FfxmErrorCode createComputePipeline(arm::FfxmInterface*, arm::FfxmEffect, arm::FfxmPass, arm::FfxmShaderQuality, uint32_t, const arm::FfxmPipelineDescription*, arm::FfxmUInt32, arm::FfxmPipelineState*);
    static arm::FfxmErrorCode createGraphicsPipeline(arm::FfxmInterface*, arm::FfxmEffect, arm::FfxmPass, arm::FfxmShaderQuality, uint32_t, const arm::FfxmPipelineDescription*, arm::FfxmUInt32, arm::FfxmPipelineState*);
    static arm::FfxmErrorCode destroyPipeline(arm::FfxmInterface*, arm::FfxmPipelineState*, arm::FfxmUInt32);
    static arm::FfxmErrorCode scheduleJob(arm::FfxmInterface*, const arm::FfxmGpuJobDescription*);
    static arm::FfxmErrorCode executeJobs(arm::FfxmInterface*, arm::FfxmCommandList);
    static bool executeFragment(const arm::FfxmFragmentJobDescription&, void*);
    static GLuint resolveComputeProgram(const arm::FfxmPipelineState&, void*);
    static bool bindComputeResources(const arm::FfxmComputeJobDescription&, GLuint, void*);
    static bool bindFragmentResources(const arm::FfxmFragmentJobDescription&, GLuint, void*);
    static void restoreBoundResources(void*);
    static bool executeUtility(const arm::FfxmGpuJobDescription&, void*);

    bool validContext(arm::FfxmUInt32 id) const { return m_initialized && id == 0; }

    arm::FfxmInterface* m_interface = nullptr;
    ArmAsrFfxmResourceBridge m_resources;
    ArmAsrGlesPipelineRegistry m_pipelines;
    ArmAsrGlesJobScheduler m_scheduler;
    ArmAsrGlesJobExecutor m_compute;
    ArmAsrGlesFragmentExecutor m_fragment;
    ArmAsrGlesTransferExecutor m_transfer;
    ArmAsrGlesJobExecutor::SchedulerContext m_schedulerContext{};
    void* m_computeUserData = nullptr;
    void* m_fragmentUserData = nullptr;
    bool m_initialized = false;
};

} // namespace bv::render
