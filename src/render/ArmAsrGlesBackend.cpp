#include "ArmAsrGlesBackend.hpp"

#include "ArmAsrGlesCapabilities.hpp"
#include "ArmAsrGlesShaderCatalog.hpp"
#include "ArmAsrGlesShaderTranslator.hpp"
#include "ffxm_shader_blobs.h"

#include <algorithm>
#include <cstdint>
#include <string>


namespace {
constexpr std::string_view kFullscreenVertex = R"(#version 320 es
precision highp float;
layout(location = 0) in vec2 aPosition;
layout(location = 1) in vec2 aTexCoord;
out vec2 vTexCoord;
void main() { vTexCoord = aTexCoord; gl_Position = vec4(aPosition, 0.0, 1.0); }
)";

bool copyBindings(arm::FfxmResourceBinding* dst, std::size_t cap,
    std::uint32_t count, const char** names, const std::uint32_t* slots,
    const std::uint32_t* counts, const std::uint32_t* sets,
    std::uint32_t& setCount) {
    if (count > cap || (count && (!names || !slots || !counts || !sets))) return false;
    for (std::uint32_t i=0; i<count; ++i) {
        if (!names[i] || !counts[i]) return false;
        auto& b=dst[i]; b={}; b.slotIndex=slots[i]; b.bindCount=counts[i]; b.bindSet=sets[i];
        for (std::size_t c=0; names[i][c] && c<63; ++c)
            b.name[c]=static_cast<unsigned char>(names[i][c]);
        setCount=std::max(setCount, sets[i]+1);
    }
    return true;
}

bool populateMetadata(arm::FfxmEffect effect, arm::FfxmPass pass,
    std::uint32_t options, arm::FfxmPipelineState& out, arm::FfxmShaderBlob& blob) {
    blob={};
    if (arm::ffxmGetPermutationBlobByIndex(effect,pass,options,&blob,nullptr)!=arm::FFXM_OK ||
        !blob.data || !blob.size) return false;
    out={};
    out.srvTextureCount=blob.srvTextureCount; out.srvBufferCount=blob.srvBufferCount;
    out.uavTextureCount=blob.uavTextureCount; out.uavBufferCount=blob.uavBufferCount;
    out.constCount=blob.cbvCount; out.rtCount=blob.rtTextureCount;
    std::uint32_t sets=0;
    if (!copyBindings(out.srvTextureBindings,FFXM_MAX_NUM_SRVS,blob.srvTextureCount,
            blob.boundSRVTextureNames,blob.boundSRVTextures,blob.boundSRVTextureCounts,blob.boundSRVTextureSets,sets) ||
        !copyBindings(out.srvBufferBindings,FFXM_MAX_NUM_SRVS,blob.srvBufferCount,
            blob.boundSRVBufferNames,blob.boundSRVBuffers,blob.boundSRVBufferCounts,blob.boundSRVBufferSets,sets) ||
        !copyBindings(out.uavTextureBindings,FFXM_MAX_NUM_UAVS,blob.uavTextureCount,
            blob.boundUAVTextureNames,blob.boundUAVTextures,blob.boundUAVTextureCounts,blob.boundUAVTextureSets,sets) ||
        !copyBindings(out.uavBufferBindings,FFXM_MAX_NUM_UAVS,blob.uavBufferCount,
            blob.boundUAVBufferNames,blob.boundUAVBuffers,blob.boundUAVBufferCounts,blob.boundUAVBufferSets,sets) ||
        !copyBindings(out.constantBufferBindings,FFXM_MAX_NUM_CONST_BUFFERS,blob.cbvCount,
            blob.boundConstantBufferNames,blob.boundConstantBuffers,blob.boundConstantBufferCounts,blob.boundConstantBufferSets,sets) ||
        !copyBindings(out.rtBindings,FFXM_MAX_NUM_RTS,blob.rtTextureCount,
            blob.boundRTTextureNames,blob.boundRTTextures,blob.boundRTTextureCounts,blob.boundRTTextureSets,sets))
        return false;
    out.descriptorSetCount=sets;
    return true;
}

bool buildSamplerBindings(const arm::FfxmShaderBlob& blob,
    const arm::FfxmPipelineDescription& desc,
    const ArmAsrGlesShaderTranslation& translated,
    std::vector<ArmAsrSamplerBinding>& output) {
    output.clear();
    for (const auto& pair : translated.samplerPairs) {
        std::uint32_t unit=UINT32_MAX;
        for (std::uint32_t i=0;i<blob.srvTextureCount;++i)
            if (blob.boundSRVTextureNames && blob.boundSRVTextureNames[i] &&
                pair.textureName==blob.boundSRVTextureNames[i]) { unit=i; break; }
        bool samplerFound=false;
        for (std::uint32_t i=0;i<blob.samplerCount && blob.boundSamplerNames && blob.boundSamplers;++i) {
            if (!blob.boundSamplerNames[i] || pair.samplerName!=blob.boundSamplerNames[i]) continue;
            for (std::size_t j=0;j<desc.samplerCount;++j)
                if (desc.samplers && desc.samplers[j].binding==blob.boundSamplers[i]) samplerFound=true;
            break;
        }
        if (unit==UINT32_MAX || !samplerFound) return false;
        output.push_back({pair.uniformName,static_cast<GLint>(unit)});
    }
    return true;
}

bool buildUniformBlocks(const arm::FfxmShaderBlob& blob,
    std::vector<ArmAsrUniformBlockBinding>& output) {
    output.clear();
    if (blob.cbvCount && (!blob.boundConstantBufferNames || !blob.boundConstantBuffers)) return false;
    for (std::uint32_t i=0;i<blob.cbvCount;++i) {
        if (!blob.boundConstantBufferNames[i]) return false;
        output.push_back({blob.boundConstantBufferNames[i],blob.boundConstantBuffers[i]});
    }
    return true;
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
    m_pipelines.setApi({glGetUniformBlockIndex, glUniformBlockBinding});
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
    m_pipelines.clear();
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
    if (extensions) {
        const char* fp16 = std::strstr(extensions, "GL_EXT_shader_explicit_arithmetic_types_float16");
        capabilities->fp16Supported = fp16 != nullptr;
    }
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
    arm::FfxmInterface* interface, arm::FfxmEffect effect, arm::FfxmPass pass,
    arm::FfxmShaderQuality, uint32_t options, const arm::FfxmPipelineDescription* desc,
    arm::FfxmUInt32 contextId, arm::FfxmPipelineState* output) {
    auto* backend=self(interface);
    if(!backend||!desc||!output) return arm::FFXM_ERROR_INVALID_POINTER;
    *output={};
    if(!backend->validContext(contextId)) return arm::FFXM_ERROR_INVALID_ARGUMENT;
    const auto* entry=ArmAsrGlesShaderCatalog::find(effect,pass);
    if(!entry||entry->stage!=ArmAsrGlesProgramStage::Compute) return arm::FFXM_ERROR_BACKEND_API_ERROR;
    arm::FfxmShaderBlob blob{};
    if(!populateMetadata(effect,pass,options,*output,blob)) return arm::FFXM_ERROR_BACKEND_API_ERROR;
    auto translated=ArmAsrGlesShaderTranslator::translateCompute(ArmAsrGlesShaderCatalog::source(*entry));
    if(!translated) { *output={}; return arm::FFXM_ERROR_BACKEND_API_ERROR; }
    ArmAsrGlesPipelineDesc pd{}; pd.stage=ArmAsrShaderStage::Compute; pd.computeSource=translated.source;
    if(!buildSamplerBindings(blob,*desc,translated,pd.samplers)||!buildUniformBlocks(blob,pd.uniformBlocks)) {
        *output={}; return arm::FFXM_ERROR_BACKEND_API_ERROR;
    }
    const auto handle=backend->m_pipelines.create(pd);
    if(!handle) { *output={}; return arm::FFXM_ERROR_BACKEND_API_ERROR; }
    output->pipeline=reinterpret_cast<arm::FfxmPipeline>(static_cast<std::uintptr_t>(handle));
    return arm::FFXM_OK;
}

arm::FfxmErrorCode ArmAsrGlesBackend::createGraphicsPipeline(
    arm::FfxmInterface* interface, arm::FfxmEffect effect, arm::FfxmPass pass,
    arm::FfxmShaderQuality, uint32_t options, const arm::FfxmPipelineDescription* desc,
    arm::FfxmUInt32 contextId, arm::FfxmPipelineState* output) {
    auto* backend=self(interface);
    if(!backend||!desc||!output) return arm::FFXM_ERROR_INVALID_POINTER;
    *output={};
    if(!backend->validContext(contextId)) return arm::FFXM_ERROR_INVALID_ARGUMENT;
    const auto* entry=ArmAsrGlesShaderCatalog::find(effect,pass);
    if(!entry||entry->stage!=ArmAsrGlesProgramStage::Fragment) return arm::FFXM_ERROR_BACKEND_API_ERROR;
    arm::FfxmShaderBlob blob{};
    if(!populateMetadata(effect,pass,options,*output,blob)) return arm::FFXM_ERROR_BACKEND_API_ERROR;
    auto translated=ArmAsrGlesShaderTranslator::translateFragment(ArmAsrGlesShaderCatalog::source(*entry));
    if(!translated) { *output={}; return arm::FFXM_ERROR_BACKEND_API_ERROR; }
    ArmAsrGlesPipelineDesc pd{}; pd.stage=ArmAsrShaderStage::Graphics;
    pd.vertexSource=kFullscreenVertex; pd.fragmentSource=translated.source;
    if(!buildSamplerBindings(blob,*desc,translated,pd.samplers)||!buildUniformBlocks(blob,pd.uniformBlocks)) {
        *output={}; return arm::FFXM_ERROR_BACKEND_API_ERROR;
    }
    const auto handle=backend->m_pipelines.create(pd);
    if(!handle) { *output={}; return arm::FFXM_ERROR_BACKEND_API_ERROR; }
    output->pipeline=reinterpret_cast<arm::FfxmPipeline>(static_cast<std::uintptr_t>(handle));
    return arm::FFXM_OK;
}

arm::FfxmErrorCode ArmAsrGlesBackend::destroyPipeline(
    arm::FfxmInterface* interface, arm::FfxmPipelineState* pipeline, arm::FfxmUInt32 contextId) {
    auto* backend=self(interface);
    if(!backend||!pipeline) return arm::FFXM_ERROR_INVALID_POINTER;
    if(!backend->validContext(contextId)) return arm::FFXM_ERROR_INVALID_ARGUMENT;
    if(!pipeline->pipeline) return arm::FFXM_ERROR_INVALID_ARGUMENT;
    const auto handle=static_cast<ArmAsrPipelineHandle>(reinterpret_cast<std::uintptr_t>(pipeline->pipeline));
    if(!backend->m_pipelines.destroy(handle)) return arm::FFXM_ERROR_INVALID_ARGUMENT;
    pipeline->pipeline=nullptr;
    return arm::FFXM_OK;
}

GLuint ArmAsrGlesBackend::programForPipeline(const arm::FfxmPipelineState& pipeline) const {
    const auto handle=static_cast<ArmAsrPipelineHandle>(reinterpret_cast<std::uintptr_t>(pipeline.pipeline));
    return m_pipelines.program(handle);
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
