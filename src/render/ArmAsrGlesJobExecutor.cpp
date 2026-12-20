#include "ArmAsrGlesJobExecutor.hpp"

#ifndef GL_SHADER_IMAGE_ACCESS_BARRIER_BIT
#define GL_SHADER_IMAGE_ACCESS_BARRIER_BIT 0x00000020
#endif
#ifndef GL_TEXTURE_FETCH_BARRIER_BIT
#define GL_TEXTURE_FETCH_BARRIER_BIT 0x00000008
#endif
#ifndef GL_SHADER_STORAGE_BARRIER_BIT
#define GL_SHADER_STORAGE_BARRIER_BIT 0x00002000
#endif

namespace bv::render {

bool ArmAsrGlesJobExecutor::execute(
    const arm::FfxmGpuJobDescription& job, void* userData
) const {
    if (job.jobType != arm::FFXM_GPU_JOB_COMPUTE || !m_api.ready()) return false;

    auto const& compute = job.computeJobDescriptor;

    // FFXM job arrays are packed by binding ordinal. Buffer descriptors are
    // not implemented by the current GLES ASR binder, so reject them rather
    // than dispatching with partially bound resources.
    if (!m_resources ||
        compute.pipeline.srvTextureCount > FFXM_MAX_NUM_SRVS ||
        compute.pipeline.uavTextureCount > FFXM_MAX_NUM_UAVS ||
        compute.pipeline.constCount > FFXM_MAX_NUM_CONST_BUFFERS ||
        !compute.dimensions[0] || !compute.dimensions[1] || !compute.dimensions[2] ||
        compute.pipeline.descriptorSetCount != 2)
        return false;

    // FSR2's pinned GLES callback contract uses set 1 for SRV/UAV textures
    // and set 0 for constant buffers. Reject arrays and unexpected sets.
    for (GLuint i = 0; i < compute.pipeline.srvTextureCount; ++i)
        if (compute.pipeline.srvTextureBindings[i].bindSet != 1 ||
            compute.pipeline.srvTextureBindings[i].bindCount != 1) return false;
    for (GLuint i = 0; i < compute.pipeline.uavTextureCount; ++i)
        if (compute.pipeline.uavTextureBindings[i].bindSet != 1 ||
            compute.pipeline.uavTextureBindings[i].bindCount != 1) return false;
    for (GLuint i = 0; i < compute.pipeline.constCount; ++i) {
        if (compute.pipeline.constantBufferBindings[i].bindSet != 0 ||
            compute.pipeline.constantBufferBindings[i].bindCount != 1 ||
            compute.cbs[i].num32BitEntries == 0 ||
            compute.cbs[i].num32BitEntries > FFXM_MAX_CONST_SIZE)
            return false;
    }

    // Validate packed job handles exactly as the fragment path does.
    for (GLuint i = 0; i < compute.pipeline.srvTextureCount; ++i) {
        const auto handle = static_cast<ArmAsrResourceHandle>(compute.srvTextures[i].internalIndex);
        const auto* resource = m_resources->find(handle);
        if (!resource || resource->desc.kind != ArmAsrResourceKind::Texture2D)
            return false;
    }
    for (GLuint i = 0; i < compute.pipeline.uavTextureCount; ++i) {
        const auto handle = static_cast<ArmAsrResourceHandle>(compute.uavTextures[i].internalIndex);
        const auto* resource = m_resources->find(handle);
        if (!resource || resource->desc.kind != ArmAsrResourceKind::Texture2D ||
            compute.uavTextureMips[i] >= static_cast<GLuint>(resource->desc.mipLevels))
            return false;
    }

    // FSR2's SPD luminance pyramid uses storage buffers for atomic
    // coordination. The GLES binder already binds these by their reflected
    // slot; validate every buffer handle instead of rejecting the whole pass.
    for (GLuint i = 0; i < compute.pipeline.srvBufferCount; ++i) {
        if (compute.pipeline.srvBufferBindings[i].bindSet != 1 ||
            compute.pipeline.srvBufferBindings[i].bindCount != 1) return false;
        const auto handle = static_cast<ArmAsrResourceHandle>(compute.srvBuffers[i].internalIndex);
        const auto* resource = m_resources->find(handle);
        if (!resource || resource->desc.kind != ArmAsrResourceKind::Buffer) return false;
    }
    for (GLuint i = 0; i < compute.pipeline.uavBufferCount; ++i) {
        if (compute.pipeline.uavBufferBindings[i].bindSet != 1 ||
            compute.pipeline.uavBufferBindings[i].bindCount != 1) return false;
        const auto handle = static_cast<ArmAsrResourceHandle>(compute.uavBuffers[i].internalIndex);
        const auto* resource = m_resources->find(handle);
        if (!resource || resource->desc.kind != ArmAsrResourceKind::Buffer) return false;
    }

    auto const program = m_api.resolveProgram(compute.pipeline, userData);
    if (!program) return false;

    // Ignore errors left by unrelated game rendering before measuring this job.
    while (glGetError() != GL_NO_ERROR) {}
    GLint previousProgram = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &previousProgram);
    glUseProgram(program);
    if (glGetError() != GL_NO_ERROR || !m_api.bindResources(compute, program, userData)) {
        m_api.restoreResources(userData);
        glUseProgram(static_cast<GLuint>(previousProgram));
        return false;
    }

    m_api.dispatchCompute(
        compute.dimensions[0], compute.dimensions[1], compute.dimensions[2]
    );
    m_api.memoryBarrier(
        GL_SHADER_IMAGE_ACCESS_BARRIER_BIT |
        GL_TEXTURE_FETCH_BARRIER_BIT |
        GL_SHADER_STORAGE_BARRIER_BIT
    );
    auto const dispatchError = glGetError();
    m_api.restoreResources(userData);
    glUseProgram(static_cast<GLuint>(previousProgram));
    return dispatchError == GL_NO_ERROR && glGetError() == GL_NO_ERROR;
}

bool ArmAsrGlesJobExecutor::schedulerCallback(
    const arm::FfxmGpuJobDescription& job, void* userData
) {
    auto* context = static_cast<SchedulerContext*>(userData);
    if (!context) return false;
    if (job.jobType == arm::FFXM_GPU_JOB_COMPUTE)
        return context->executor &&
            context->executor->execute(job, context->backendUserData);
    if (job.jobType == arm::FFXM_GPU_JOB_FRAGMENT)
        return context->executeFragment &&
            context->executeFragment(job.fragmentJobDescription, context->fragmentUserData);
    if (job.jobType == arm::FFXM_GPU_JOB_CLEAR_FLOAT || job.jobType == arm::FFXM_GPU_JOB_COPY)
        return context->executeUtilityJob &&
            context->executeUtilityJob(job, context->utilityUserData);
    return false;
}

} // namespace bv::render
