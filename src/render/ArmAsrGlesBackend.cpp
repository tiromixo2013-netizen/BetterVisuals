#include "ArmAsrGlesBackend.hpp"

#include "ArmAsrGlesCapabilities.hpp"

#include <cstring>

namespace bv::render {

ArmAsrGlesBackend::ArmAsrGlesBackend(
    ArmAsrGlesComputeApi computeApi, ArmAsrGlesFragmentApi fragmentApi,
    void* computeUserData, void* fragmentUserData)
    : m_compute(computeApi),
      m_fragment(m_resources.registry(), fragmentApi),
      m_transfer(m_resources.registry()),
      m_computeUserData(computeUserData),
      m_fragmentUserData(fragmentUserData) {
    m_compute.setResources(&m_resources.registry());
    m_schedulerContext.executor = &m_compute;
    m_schedulerContext.backendUserData = m_computeUserData;
    m_schedulerContext.executeFragment = &ArmAsrGlesBackend::executeFragment;
    m_schedulerContext.fragmentUserData = this;
    m_schedulerContext.executeUtilityJob = &ArmAsrGlesBackend::executeUtility;
    m_schedulerContext.utilityUserData = this;
}

ArmAsrGlesBackend* ArmAsrGlesBackend::self(arm::FfxmInterface* ffxmInterface) {
    return ffxmInterface ? static_cast<ArmAsrGlesBackend*>(ffxmInterface->device) : nullptr;
}

bool ArmAsrGlesBackend::initialize(arm::FfxmInterface& ffxmInterface) {
    if (m_initialized) return m_interface == &ffxmInterface;
    ffxmInterface.fpGetSDKVersion = &getSdkVersion;
    ffxmInterface.fpCreateBackendContext = &createContext;
    ffxmInterface.fpGetDeviceCapabilities = &getCapabilities;
    ffxmInterface.fpDestroyBackendContext = &destroyContext;
    ffxmInterface.fpCreateResource = &createResource;
    ffxmInterface.fpRegisterResource = &registerResource;
    ffxmInterface.fpGetResource = &getResource;
    ffxmInterface.fpUnregisterResources = &unregisterResources;
    ffxmInterface.fpGetResourceDescription = &getResourceDescription;
    ffxmInterface.fpDestroyResource = &destroyResource;
    ffxmInterface.fpCreateComputePipeline = &createComputePipeline;
    ffxmInterface.fpCreateGraphicsPipeline = &createGraphicsPipeline;
    ffxmInterface.fpDestroyPipeline = &destroyPipeline;
    ffxmInterface.fpScheduleGpuJob = &scheduleJob;
    ffxmInterface.fpExecuteGpuJobs = &executeJobs;
    ffxmInterface.device = this;
    m_interface = &ffxmInterface;
    m_initialized = true;
    return true;
}

void ArmAsrGlesBackend::reset() {
    if (!m_initialized) return;
    m_scheduler.clear();
    m_resources.clear();
    if (m_interface && m_interface->device == this) m_interface->device = nullptr;
    m_interface = nullptr;
    m_initialized = false;
}

arm::FfxmUInt32 ArmAsrGlesBackend::getSdkVersion(arm::FfxmInterface*) {
    return FFXM_SDK_MAKE_VERSION(FFXM_SDK_VERSION_MAJOR,
        FFXM_SDK_VERSION_MINOR, FFXM_SDK_VERSION_PATCH);
}

arm::FfxmErrorCode ArmAsrGlesBackend::createContext(
    arm::FfxmInterface* ffxmInterface, arm::FfxmUInt32* contextId) {
    if (!self(ffxmInterface) || !contextId) return arm::FFXM_ERROR_INVALID_POINTER;
    *contextId = 0;
    return arm::FFXM_OK;
}

arm::FfxmErrorCode ArmAsrGlesBackend::getCapabilities(
    arm::FfxmInterface* ffxmInterface, arm::FfxmDeviceCapabilities* capabilities) {
    if (!self(ffxmInterface) || !capabilities) return arm::FFXM_ERROR_INVALID_POINTER;
    const auto caps = probeArmAsrGlesCapabilities();
    if (!caps.supportsAsrGles32()) return arm::FFXM_ERROR_BACKEND_API_ERROR;
    *capabilities = {};
    // FFXM's shader-model field is API-neutral metadata; Arm's Vulkan backend
    // reports 5.1 as its conservative minimum for a non-DX backend.
    capabilities->minimumSupportedShaderModel = arm::FFXM_SHADER_MODEL_5_1;
    capabilities->waveLaneCountMin = 1;
    capabilities->waveLaneCountMax = 1;
    const auto* extensions = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    if (extensions) {
        const char* fp16 = std::strstr(extensions, "GL_EXT_shader_explicit_arithmetic_types_float16");
        capabilities->fp16Supported = fp16 != nullptr;
    }
    capabilities->raytracingSupported = false;
    return arm::FFXM_OK;
}

arm::FfxmErrorCode ArmAsrGlesBackend::destroyContext(
    arm::FfxmInterface* ffxmInterface, arm::FfxmUInt32 contextId) {
    auto* backend = self(ffxmInterface);
    if (!backend) return arm::FFXM_ERROR_INVALID_POINTER;
    if (!backend->validContext(contextId)) return arm::FFXM_ERROR_INVALID_ARGUMENT;
    backend->m_scheduler.clear();
    backend->m_resources.unregisterExternalResources();
    return arm::FFXM_OK;
}

arm::FfxmErrorCode ArmAsrGlesBackend::createResource(
    arm::FfxmInterface* ffxmInterface, const arm::FfxmCreateResourceDescription* description,
    arm::FfxmUInt32 contextId, arm::FfxmResourceInternal* output) {
    auto* backend = self(ffxmInterface);
    if (!backend || !description || !output) return arm::FFXM_ERROR_INVALID_POINTER;
    if (!backend->validContext(contextId)) return arm::FFXM_ERROR_INVALID_ARGUMENT;
    if (description->initDataSize || description->initData)
        return arm::FFXM_ERROR_INVALID_ARGUMENT;
    return backend->m_resources.createResource(*description, *output)
        ? arm::FFXM_OK : arm::FFXM_ERROR_BACKEND_API_ERROR;
}

arm::FfxmErrorCode ArmAsrGlesBackend::registerResource(
    arm::FfxmInterface* ffxmInterface, const arm::FfxmResource* resource,
    arm::FfxmUInt32 contextId, arm::FfxmResourceInternal* output) {
    auto* backend = self(ffxmInterface);
    if (!backend || !resource || !output) return arm::FFXM_ERROR_INVALID_POINTER;
    if (!backend->validContext(contextId)) return arm::FFXM_ERROR_INVALID_ARGUMENT;
    return backend->m_resources.registerResource(*resource, *output)
        ? arm::FFXM_OK : arm::FFXM_ERROR_BACKEND_API_ERROR;
}

arm::FfxmResource ArmAsrGlesBackend::getResource(
    arm::FfxmInterface* ffxmInterface, arm::FfxmResourceInternal resource) {
    auto* backend = self(ffxmInterface);
    return backend ? backend->m_resources.getResource(resource) : arm::FfxmResource{};
}

arm::FfxmErrorCode ArmAsrGlesBackend::unregisterResources(
    arm::FfxmInterface* ffxmInterface, arm::FfxmCommandList, arm::FfxmUInt32 contextId) {
    auto* backend = self(ffxmInterface);
    if (!backend) return arm::FFXM_ERROR_INVALID_POINTER;
    if (!backend->validContext(contextId)) return arm::FFXM_ERROR_INVALID_ARGUMENT;
    backend->m_resources.unregisterExternalResources();
    return arm::FFXM_OK;
}

arm::FfxmResourceDescription ArmAsrGlesBackend::getResourceDescription(
    arm::FfxmInterface* ffxmInterface, arm::FfxmResourceInternal resource) {
    auto* backend = self(ffxmInterface);
    return backend ? backend->m_resources.getResourceDescription(resource)
                   : arm::FfxmResourceDescription{};
}

arm::FfxmErrorCode ArmAsrGlesBackend::destroyResource(
    arm::FfxmInterface* ffxmInterface, arm::FfxmResourceInternal resource) {
    auto* backend = self(ffxmInterface);
    if (!backend) return arm::FFXM_ERROR_INVALID_POINTER;
    return backend->m_resources.destroyResource(resource)
        ? arm::FFXM_OK : arm::FFXM_ERROR_INVALID_ARGUMENT;
}

arm::FfxmErrorCode ArmAsrGlesBackend::createComputePipeline(
    arm::FfxmInterface* ffxmInterface, arm::FfxmEffect, arm::FfxmPass,
    arm::FfxmShaderQuality, uint32_t, const arm::FfxmPipelineDescription* description,
    arm::FfxmUInt32 contextId, arm::FfxmPipelineState* output) {
    if (!self(ffxmInterface) || !description || !output) return arm::FFXM_ERROR_INVALID_POINTER;
    if (!self(ffxmInterface)->validContext(contextId)) return arm::FFXM_ERROR_INVALID_ARGUMENT;
    // Do not substitute Vulkan SPIR-V or an unrelated shader. The GLES 3.2
    // permutation catalog must provide the exact Arm ASR pass source first.
    return arm::FFXM_ERROR_BACKEND_API_ERROR;
}

arm::FfxmErrorCode ArmAsrGlesBackend::createGraphicsPipeline(
    arm::FfxmInterface* ffxmInterface, arm::FfxmEffect effect, arm::FfxmPass pass,
    arm::FfxmShaderQuality quality, uint32_t permutationOptions,
    const arm::FfxmPipelineDescription* description,
    arm::FfxmUInt32 contextId, arm::FfxmPipelineState* output) {
    // Preserve the ASR pass identity and permutation metadata. The shared
    // pipeline resolver must distinguish graphics from compute when the GLES
    // shader catalog is connected; never silently replace these with zeros.
    (void)effect;
    (void)pass;
    (void)quality;
    (void)permutationOptions;
    if (!self(ffxmInterface) || !description || !output)
        return arm::FFXM_ERROR_INVALID_POINTER;
    if (!self(ffxmInterface)->validContext(contextId))
        return arm::FFXM_ERROR_INVALID_ARGUMENT;
    // Keep graphics pipeline creation fail-closed until the GLES catalog and
    // graphics-program linker are available.
    return arm::FFXM_ERROR_BACKEND_API_ERROR;
}

arm::FfxmErrorCode ArmAsrGlesBackend::destroyPipeline(
    arm::FfxmInterface* ffxmInterface, arm::FfxmPipelineState*, arm::FfxmUInt32) {
    return self(ffxmInterface) ? arm::FFXM_ERROR_INVALID_ARGUMENT : arm::FFXM_ERROR_INVALID_POINTER;
}

arm::FfxmErrorCode ArmAsrGlesBackend::scheduleJob(
    arm::FfxmInterface* ffxmInterface, const arm::FfxmGpuJobDescription* job) {
    auto* backend = self(ffxmInterface);
    if (!backend || !job) return arm::FFXM_ERROR_INVALID_POINTER;
    return backend->m_scheduler.schedule(*job)
        ? arm::FFXM_OK : arm::FFXM_ERROR_OUT_OF_RANGE;
}

arm::FfxmErrorCode ArmAsrGlesBackend::executeJobs(
    arm::FfxmInterface* ffxmInterface, arm::FfxmCommandList) {
    auto* backend = self(ffxmInterface);
    if (!backend) return arm::FFXM_ERROR_INVALID_POINTER;
    return backend->m_scheduler.execute(&ArmAsrGlesJobExecutor::schedulerCallback,
        &backend->m_schedulerContext)
        ? arm::FFXM_OK : arm::FFXM_ERROR_BACKEND_API_ERROR;
}

bool ArmAsrGlesBackend::executeFragment(
    const arm::FfxmFragmentJobDescription& job, void* userData) {
    auto* backend = static_cast<ArmAsrGlesBackend*>(userData);
    return backend && backend->m_fragment.execute(job, backend->m_fragmentUserData);
}

bool ArmAsrGlesBackend::executeUtility(
    const arm::FfxmGpuJobDescription& job, void* userData) {
    auto* backend = static_cast<ArmAsrGlesBackend*>(userData);
    return backend && backend->m_transfer.execute(job);
}

} // namespace bv::render
