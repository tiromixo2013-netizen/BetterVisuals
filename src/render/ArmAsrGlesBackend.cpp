#include "ArmAsrGlesBackend.hpp"

#include "ArmAsrGlesCapabilities.hpp"

#include <string_view>

namespace {
bool hasGlExtensionToken(const char* extensions, std::string_view token) {
    if (!extensions || token.empty()) return false;
    std::string_view list(extensions);
    std::size_t position = 0;
    while ((position = list.find(token, position)) != std::string_view::npos) {
        const bool left = position == 0 || list[position - 1] == ' ';
        const auto end = position + token.size();
        const bool right = end == list.size() || list[end] == ' ';
        if (left && right) return true;
        position = end;
    }
    return false;
}
} // namespace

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

ArmAsrGlesBackend* ArmAsrGlesBackend::self(arm::FfxmInterface* interface) {
    return interface ? static_cast<ArmAsrGlesBackend*>(interface->device) : nullptr;
}

bool ArmAsrGlesBackend::initialize(arm::FfxmInterface& interface) {
    if (m_initialized) return m_interface == &interface;
    interface.fpGetSDKVersion = &getSdkVersion;
    interface.fpCreateBackendContext = &createContext;
    interface.fpGetDeviceCapabilities = &getCapabilities;
    interface.fpDestroyBackendContext = &destroyContext;
    interface.fpCreateResource = &createResource;
    interface.fpRegisterResource = &registerResource;
    interface.fpGetResource = &getResource;
    interface.fpUnregisterResources = &unregisterResources;
    interface.fpGetResourceDescription = &getResourceDescription;
    interface.fpDestroyResource = &destroyResource;
    interface.fpCreateComputePipeline = &createComputePipeline;
    interface.fpCreateGraphicsPipeline = &createGraphicsPipeline;
    interface.fpDestroyPipeline = &destroyPipeline;
    interface.fpScheduleGpuJob = &scheduleJob;
    interface.fpExecuteGpuJobs = &executeJobs;
    interface.device = this;
    m_interface = &interface;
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
    arm::FfxmInterface* interface, arm::FfxmUInt32* contextId) {
    if (!self(interface) || !contextId) return arm::FFXM_ERROR_INVALID_POINTER;
    *contextId = 0;
    return arm::FFXM_OK;
}

arm::FfxmErrorCode ArmAsrGlesBackend::getCapabilities(
    arm::FfxmInterface* interface, arm::FfxmDeviceCapabilities* capabilities) {
    if (!self(interface) || !capabilities) return arm::FFXM_ERROR_INVALID_POINTER;
    const auto caps = probeArmAsrGlesCapabilities();
    if (!caps.supportsAsrGles32()) return arm::FFXM_ERROR_BACKEND_API_ERROR;
    *capabilities = {};
    // FFXM's shader-model field is API-neutral metadata; Arm's Vulkan backend
    // reports 5.1 as its conservative minimum for a non-DX backend.
    capabilities->minimumSupportedShaderModel = arm::FFXM_SHADER_MODEL_5_1;
    capabilities->waveLaneCountMin = 1;
    capabilities->waveLaneCountMax = 1;
    const auto* extensions = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    capabilities->fp16Supported = hasGlExtensionToken(
        extensions, "GL_EXT_shader_explicit_arithmetic_types_float16");
    capabilities->raytracingSupported = false;
    return arm::FFXM_OK;
}

arm::FfxmErrorCode ArmAsrGlesBackend::destroyContext(
    arm::FfxmInterface* interface, arm::FfxmUInt32 contextId) {
    auto* backend = self(interface);
    if (!backend) return arm::FFXM_ERROR_INVALID_POINTER;
    if (!backend->validContext(contextId)) return arm::FFXM_ERROR_INVALID_ARGUMENT;
    backend->m_scheduler.clear();
    backend->m_resources.unregisterExternalResources();
    return arm::FFXM_OK;
}

arm::FfxmErrorCode ArmAsrGlesBackend::createResource(
    arm::FfxmInterface* interface, const arm::FfxmCreateResourceDescription* description,
    arm::FfxmUInt32 contextId, arm::FfxmResourceInternal* output) {
    auto* backend = self(interface);
    if (!backend || !description || !output) return arm::FFXM_ERROR_INVALID_POINTER;
    if (!backend->validContext(contextId)) return arm::FFXM_ERROR_INVALID_ARGUMENT;
    if (description->initDataSize || description->initData)
        return arm::FFXM_ERROR_INVALID_ARGUMENT;
    return backend->m_resources.createResource(*description, *output)
        ? arm::FFXM_OK : arm::FFXM_ERROR_BACKEND_API_ERROR;
}

arm::FfxmErrorCode ArmAsrGlesBackend::registerResource(
    arm::FfxmInterface* interface, const arm::FfxmResource* resource,
    arm::FfxmUInt32 contextId, arm::FfxmResourceInternal* output) {
    auto* backend = self(interface);
    if (!backend || !resource || !output) return arm::FFXM_ERROR_INVALID_POINTER;
    if (!backend->validContext(contextId)) return arm::FFXM_ERROR_INVALID_ARGUMENT;
    return backend->m_resources.registerResource(*resource, *output)
        ? arm::FFXM_OK : arm::FFXM_ERROR_BACKEND_API_ERROR;
}

arm::FfxmResource ArmAsrGlesBackend::getResource(
    arm::FfxmInterface* interface, arm::FfxmResourceInternal resource) {
    auto* backend = self(interface);
    return backend ? backend->m_resources.getResource(resource) : arm::FfxmResource{};
}

arm::FfxmErrorCode ArmAsrGlesBackend::unregisterResources(
    arm::FfxmInterface* interface, arm::FfxmCommandList, arm::FfxmUInt32 contextId) {
    auto* backend = self(interface);
    if (!backend) return arm::FFXM_ERROR_INVALID_POINTER;
    if (!backend->validContext(contextId)) return arm::FFXM_ERROR_INVALID_ARGUMENT;
    backend->m_resources.unregisterExternalResources();
    return arm::FFXM_OK;
}

arm::FfxmResourceDescription ArmAsrGlesBackend::getResourceDescription(
    arm::FfxmInterface* interface, arm::FfxmResourceInternal resource) {
    auto* backend = self(interface);
    return backend ? backend->m_resources.getResourceDescription(resource)
                   : arm::FfxmResourceDescription{};
}

arm::FfxmErrorCode ArmAsrGlesBackend::destroyResource(
    arm::FfxmInterface* interface, arm::FfxmResourceInternal resource) {
    auto* backend = self(interface);
    if (!backend) return arm::FFXM_ERROR_INVALID_POINTER;
    return backend->m_resources.destroyResource(resource)
        ? arm::FFXM_OK : arm::FFXM_ERROR_INVALID_ARGUMENT;
}

arm::FfxmErrorCode ArmAsrGlesBackend::createComputePipeline(
    arm::FfxmInterface* interface, arm::FfxmEffect, arm::FfxmPass,
    arm::FfxmShaderQuality, uint32_t, const arm::FfxmPipelineDescription* description,
    arm::FfxmUInt32 contextId, arm::FfxmPipelineState* output) {
    if (!self(interface) || !description || !output) return arm::FFXM_ERROR_INVALID_POINTER;
    if (!self(interface)->validContext(contextId)) return arm::FFXM_ERROR_INVALID_ARGUMENT;
    // Do not substitute Vulkan SPIR-V or an unrelated shader. The GLES 3.2
    // permutation catalog must provide the exact Arm ASR pass source first.
    return arm::FFXM_ERROR_BACKEND_API_ERROR;
}

arm::FfxmErrorCode ArmAsrGlesBackend::createGraphicsPipeline(
    arm::FfxmInterface* interface, arm::FfxmEffect effect, arm::FfxmPass pass,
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
    if (!self(interface) || !description || !output)
        return arm::FFXM_ERROR_INVALID_POINTER;
    if (!self(interface)->validContext(contextId))
        return arm::FFXM_ERROR_INVALID_ARGUMENT;
    // Keep graphics pipeline creation fail-closed until the GLES catalog and
    // graphics-program linker are available.
    return arm::FFXM_ERROR_BACKEND_API_ERROR;
}

arm::FfxmErrorCode ArmAsrGlesBackend::destroyPipeline(
    arm::FfxmInterface* interface, arm::FfxmPipelineState*, arm::FfxmUInt32) {
    return self(interface) ? arm::FFXM_ERROR_INVALID_ARGUMENT : arm::FFXM_ERROR_INVALID_POINTER;
}

arm::FfxmErrorCode ArmAsrGlesBackend::scheduleJob(
    arm::FfxmInterface* interface, const arm::FfxmGpuJobDescription* job) {
    auto* backend = self(interface);
    if (!backend || !job) return arm::FFXM_ERROR_INVALID_POINTER;
    return backend->m_scheduler.schedule(*job)
        ? arm::FFXM_OK : arm::FFXM_ERROR_OUT_OF_RANGE;
}

arm::FfxmErrorCode ArmAsrGlesBackend::executeJobs(
    arm::FfxmInterface* interface, arm::FfxmCommandList) {
    auto* backend = self(interface);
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
