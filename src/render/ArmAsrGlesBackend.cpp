#include "ArmAsrGlesBackend.hpp"

#include "ArmAsrGlesCapabilities.hpp"
#include "ArmAsrGlesShaderCatalog.hpp"
#include "ArmAsrGlesShaderTranslator.hpp"
#include "ffxm_shader_blobs.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <EGL/egl.h>
#include <Geode/Geode.hpp>

using namespace geode::prelude;


namespace {
constexpr std::uint32_t kPermutationUseLanczos = 1u << 0;
constexpr std::uint32_t kPermutationHdr = 1u << 1;
constexpr std::uint32_t kPermutationLowResMotion = 1u << 2;
constexpr std::uint32_t kPermutationJitteredMotion = 1u << 3;
constexpr std::uint32_t kPermutationInvertedDepth = 1u << 4;
constexpr std::uint32_t kPermutationSharpen = 1u << 5;
constexpr std::uint32_t kPermutationFp16 = 1u << 7;
constexpr std::uint32_t kPermutationBalanced = 1u << 8;
constexpr std::uint32_t kPermutationPerformance = 1u << 9;
constexpr std::uint32_t kPermutationUltraPerformance = 1u << 10;

std::string applyPermutationDefines(std::string_view source, std::uint32_t options) {
    const auto versionEnd = source.find('\n');
    if (versionEnd == std::string_view::npos) return {};
    std::size_t insertAt = versionEnd + 1;
    // GLSL requires extension directives before ordinary declarations.
    while (insertAt < source.size()) {
        const auto lineEnd = source.find('\n', insertAt);
        const auto end = lineEnd == std::string_view::npos ? source.size() : lineEnd;
        auto line = source.substr(insertAt, end - insertAt);
        const auto first = line.find_first_not_of(" \t");
        if (first == std::string_view::npos || line.substr(first, 10) != "#extension")
            break;
        insertAt = lineEnd == std::string_view::npos ? source.size() : lineEnd + 1;
    }
    auto flag = [options](std::uint32_t bit) { return (options & bit) ? 1 : 0; };
    std::string defines;
    defines.reserve(640);
    defines += "#define FFXM_HALF " + std::to_string(flag(kPermutationFp16)) + "\n";
    defines += "#define FFXM_FSR2_OPTION_REPROJECT_USE_LANCZOS_TYPE " + std::to_string(flag(kPermutationUseLanczos)) + "\n";
    defines += "#define FFXM_FSR2_OPTION_HDR_COLOR_INPUT " + std::to_string(flag(kPermutationHdr)) + "\n";
    defines += "#define FFXM_FSR2_OPTION_LOW_RESOLUTION_MOTION_VECTORS " + std::to_string(flag(kPermutationLowResMotion)) + "\n";
    defines += "#define FFXM_FSR2_OPTION_JITTERED_MOTION_VECTORS " + std::to_string(flag(kPermutationJitteredMotion)) + "\n";
    defines += "#define FFXM_FSR2_OPTION_INVERTED_DEPTH " + std::to_string(flag(kPermutationInvertedDepth)) + "\n";
    defines += "#define FFXM_FSR2_OPTION_APPLY_SHARPENING " + std::to_string(flag(kPermutationSharpen)) + "\n";
    defines += "#define FFXM_FSR2_OPTION_SHADER_OPT_BALANCED " + std::to_string(flag(kPermutationBalanced)) + "\n";
    defines += "#define FFXM_FSR2_OPTION_SHADER_OPT_PERFORMANCE " + std::to_string(flag(kPermutationPerformance)) + "\n";
    defines += "#define FFXM_FSR2_OPTION_SHADER_OPT_ULTRA_PERFORMANCE " + std::to_string(flag(kPermutationUltraPerformance)) + "\n";
    std::string result;
    result.reserve(source.size() + defines.size());
    result.append(source.substr(0, insertAt));
    result += defines;
    result.append(source.substr(insertAt));
    return result;
}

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
    const bv::render::ArmAsrGlesShaderTranslation& translated,
    std::vector<bv::render::ArmAsrSamplerBinding>& output) {
    output.clear();

    // The GLES translator sees the expanded FSR2 translation unit and may
    // discover sampler pairs used by other permutations/passes. Only pairs
    // declared in this specific shader blob are active for this pipeline.
    for (const auto& pair : translated.samplerPairs) {
        std::uint32_t unit = UINT32_MAX;
        bool textureDeclared = false;
        for (std::uint32_t i = 0; i < blob.srvTextureCount; ++i) {
            if (!blob.boundSRVTextureNames || !blob.boundSRVTextureNames[i] ||
                pair.textureName != blob.boundSRVTextureNames[i]) continue;
            textureDeclared = true;
            unit = blob.boundSRVTextures[i];
            break;
        }
        if (!textureDeclared) continue;

        bool samplerDeclared = false;
        bool samplerFound = false;
        for (std::uint32_t i = 0; i < blob.samplerCount; ++i) {
            if (!blob.boundSamplerNames || !blob.boundSamplers ||
                !blob.boundSamplerNames[i] ||
                pair.samplerName != blob.boundSamplerNames[i]) continue;
            samplerDeclared = true;
            for (std::size_t j = 0; j < desc.samplerCount; ++j) {
                if (desc.samplers && desc.samplers[j].binding == blob.boundSamplers[i]) {
                    samplerFound = true;
                    break;
                }
            }
            break;
        }
        if (!samplerDeclared) continue;
        if (unit == UINT32_MAX || !samplerFound) return false;
        output.push_back({pair.uniformName, static_cast<GLint>(unit)});
    }

    // Every active SRV and sampler must have a corresponding translated
    // combined-sampler uniform; inactive pairs from other permutations are
    // intentionally ignored above.
    for (std::uint32_t i = 0; i < blob.srvTextureCount; ++i) {
        if (!blob.boundSRVTextureNames || !blob.boundSRVTextureNames[i]) return false;
        const auto& textureName = blob.boundSRVTextureNames[i];
        const bool paired = std::any_of(output.begin(), output.end(),
            [&](const auto& binding) {
                return binding.uniformName.find(textureName) != std::string::npos;
            });
        if (!paired) return false;
    }
    return true;
}

bool buildUniformBlocks(const arm::FfxmShaderBlob& blob,
    std::vector<bv::render::ArmAsrUniformBlockBinding>& output) {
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

ArmAsrGlesBackend::ArmAsrGlesBackend(ArmAsrGlesComputeApi computeApi)
    : m_binder(m_resources.registry()),
      m_fragment(m_resources.registry()),
      m_transfer(m_resources.registry()) {
    ArmAsrGlesBindingApi bindingApi{};
    bindingApi.getIntegeri = reinterpret_cast<ArmAsrGlesBindingApi::GetIntegeri>(
        eglGetProcAddress("glGetIntegeri_v"));
    bindingApi.bindBufferBase = reinterpret_cast<ArmAsrGlesBindingApi::BindBufferBase>(
        eglGetProcAddress("glBindBufferBase"));
    bindingApi.bindImageTexture = reinterpret_cast<ArmAsrGlesBindingApi::BindImageTexture>(
        eglGetProcAddress("glBindImageTexture"));
    if (!computeApi.dispatchCompute) {
        computeApi.dispatchCompute = reinterpret_cast<ArmAsrGlesComputeApi::DispatchCompute>(
            eglGetProcAddress("glDispatchCompute"));
    }
    if (!computeApi.memoryBarrier) {
        computeApi.memoryBarrier = reinterpret_cast<ArmAsrGlesComputeApi::MemoryBarrier>(
            eglGetProcAddress("glMemoryBarrier"));
    }
    m_binder.setApi(bindingApi);

    // FSR2 pipelines contain constant-buffer bindings. The pipeline registry
    // rejects pipelines with CBVs unless these GLES entry points are wired.
    ArmAsrGlesPipelineApi pipelineApi{};
    pipelineApi.getUniformBlockIndex =
        reinterpret_cast<ArmAsrGlesPipelineApi::GetUniformBlockIndex>(
            eglGetProcAddress("glGetUniformBlockIndex"));
    pipelineApi.uniformBlockBinding =
        reinterpret_cast<ArmAsrGlesPipelineApi::UniformBlockBinding>(
            eglGetProcAddress("glUniformBlockBinding"));
    m_pipelines.setApi(pipelineApi);

    computeApi.resolveProgram = &ArmAsrGlesBackend::resolveComputeProgram;
    computeApi.bindResources = &ArmAsrGlesBackend::bindComputeResources;
    computeApi.restoreResources = &ArmAsrGlesBackend::restoreBoundResources;
    m_compute.setApi(computeApi);
    m_compute.setResources(&m_resources.registry());
    m_fragment.setApi({
        &ArmAsrGlesBackend::resolveFragmentProgram,
        &ArmAsrGlesBackend::bindFragmentResources,
        &ArmAsrGlesBackend::restoreBoundResources
    });
    m_schedulerContext.executor = &m_compute;
    m_schedulerContext.backendUserData = this;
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
    if (!m_pipelines.apiReady()) {
        log::error("[Arm ASR] GLES uniform-block API unavailable; cannot create FSR2 pipelines");
        reset();
        return false;
    }
    log::info("[Arm ASR] GLES backend initialized: uniform-block API ready");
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
    m_lastExecutionSucceeded = true;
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
    log::info("[Arm ASR][GLES caps] version={}.{} compute={} imageLoadStore={} imageUnits={} textureUnits={} maxInvocations={} drawBuffers={} colorAttachments={} R32F={} RG32F={} RGBA16F={} MRT4={}",
        caps.majorVersion, caps.minorVersion, caps.computeShaders, caps.imageLoadStore,
        caps.maxImageUnits, caps.maxTextureUnits, caps.maxComputeInvocations,
        caps.maxDrawBuffers, caps.maxColorAttachments, caps.r32fRenderable,
        caps.rg32fRenderable, caps.rgba16fRenderable, caps.fourTargetFramebuffer);
    if (!caps.supportsAsrGles32()) {
        log::warn("[Arm ASR][GLES caps] Required GLES 3.2 compute/image limits are unavailable");
        return arm::FFXM_ERROR_BACKEND_API_ERROR;
    }
    *capabilities = {};
    // FFXM's shader-model field is API-neutral metadata; Arm's Vulkan backend
    // reports 5.1 as its conservative minimum for a non-DX backend.
    capabilities->minimumSupportedShaderModel = arm::FFXM_SHADER_MODEL_5_1;
    capabilities->waveLaneCountMin = 1;
    capabilities->waveLaneCountMax = 1;
    // Keep the validated GLES path on FP32 until the FP16 permutation set
    // is compiled and checked on the target drivers.
    capabilities->fp16Supported = false;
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
    const bool created = backend->m_resources.createResource(*description, *output);
    if (!created) {
        log::error("[Arm ASR][callback] createResource failed: type={} format={} size={}x{} usage={}",
            static_cast<int>(description->resourceDescription.type),
            static_cast<int>(description->resourceDescription.format),
            description->resourceDescription.width, description->resourceDescription.height,
            static_cast<int>(description->resourceDescription.usage));
    }
    return created ? arm::FFXM_OK : arm::FFXM_ERROR_BACKEND_API_ERROR;
}

arm::FfxmErrorCode ArmAsrGlesBackend::registerResource(
    arm::FfxmInterface* interface, const arm::FfxmResource* resource,
    arm::FfxmUInt32 contextId, arm::FfxmResourceInternal* output) {
    auto* backend = self(interface);
    if (!backend || !resource || !output) return arm::FFXM_ERROR_INVALID_POINTER;
    if (!backend->validContext(contextId)) return arm::FFXM_ERROR_INVALID_ARGUMENT;
    const bool registered = backend->m_resources.registerResource(*resource, *output);
    if (!registered) {
        log::error("[Arm ASR][callback] registerResource failed: texture={} size={}x{} format={} state={}",
            reinterpret_cast<std::uintptr_t>(resource->resource),
            resource->description.width, resource->description.height,
            static_cast<int>(resource->description.format), static_cast<int>(resource->state));
    }
    return registered ? arm::FFXM_OK : arm::FFXM_ERROR_BACKEND_API_ERROR;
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
    if(!entry||entry->stage!=ArmAsrGlesProgramStage::Compute) {
        log::error("[Arm ASR][callback] compute pipeline rejected: catalog entry missing effect={} pass={}",
            static_cast<int>(effect), static_cast<int>(pass));
        return arm::FFXM_ERROR_BACKEND_API_ERROR;
    }
    arm::FfxmShaderBlob blob{};
    if(!populateMetadata(effect,pass,options,*output,blob)) {
        log::error("[Arm ASR][callback] compute metadata failed: effect={} pass={} options={}",
            static_cast<int>(effect), static_cast<int>(pass), options);
        return arm::FFXM_ERROR_BACKEND_API_ERROR;
    }
    auto permutationSource = applyPermutationDefines(ArmAsrGlesShaderCatalog::source(*entry), options);
    if (permutationSource.empty()) {
        log::error("[Arm ASR][callback] compute permutation source empty: effect={} pass={}",
            static_cast<int>(effect), static_cast<int>(pass));
        return arm::FFXM_ERROR_BACKEND_API_ERROR;
    }
    auto translated=ArmAsrGlesShaderTranslator::translateCompute(permutationSource);
    if(!translated) {
        log::error("[Arm ASR][callback] compute GLSL translation failed: effect={} pass={}",
            static_cast<int>(effect), static_cast<int>(pass));
        *output={}; return arm::FFXM_ERROR_BACKEND_API_ERROR;
    }
    ArmAsrGlesPipelineDesc pd{}; pd.stage=ArmAsrShaderStage::Compute; pd.computeSource=translated.source;
    if (!buildSamplerBindings(blob, *desc, translated, pd.samplers)) {
        log::error("[Arm ASR][callback] compute sampler metadata failed: effect={} pass={} srvTextures={} samplers={} translatedPairs={} pipelineSamplers={}",
            static_cast<int>(effect), static_cast<int>(pass), blob.srvTextureCount,
            blob.samplerCount, translated.samplerPairs.size(), desc->samplerCount);
        for (std::uint32_t i = 0; i < translated.samplerPairs.size(); ++i) {
            auto const& pair = translated.samplerPairs[i];
            log::error("[Arm ASR][callback] sampler pair[{}]: texture={} sampler={} uniform={}",
                i, pair.textureName, pair.samplerName, pair.uniformName);
        }
        *output = {};
        return arm::FFXM_ERROR_BACKEND_API_ERROR;
    }
    if (!buildUniformBlocks(blob, pd.uniformBlocks)) {
        log::error("[Arm ASR][callback] compute uniform-block metadata failed: effect={} pass={} cbvCount={} namesPresent={} bindingsPresent={}",
            static_cast<int>(effect), static_cast<int>(pass), blob.cbvCount,
            blob.boundConstantBufferNames != nullptr,
            blob.boundConstantBuffers != nullptr);
        *output = {};
        return arm::FFXM_ERROR_BACKEND_API_ERROR;
    }
    const auto handle=backend->m_pipelines.create(pd);
    if(!handle) {
        log::error("[Arm ASR][callback] compute GLES program creation failed: effect={} pass={}",
            static_cast<int>(effect), static_cast<int>(pass));
        *output={}; return arm::FFXM_ERROR_BACKEND_API_ERROR;
    }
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
    if(!entry||entry->stage!=ArmAsrGlesProgramStage::Fragment) {
        log::error("[Arm ASR][callback] graphics pipeline rejected: catalog entry missing effect={} pass={}",
            static_cast<int>(effect), static_cast<int>(pass));
        return arm::FFXM_ERROR_BACKEND_API_ERROR;
    }
    arm::FfxmShaderBlob blob{};
    if(!populateMetadata(effect,pass,options,*output,blob)) {
        log::error("[Arm ASR][callback] graphics metadata failed: effect={} pass={} options={}",
            static_cast<int>(effect), static_cast<int>(pass), options);
        return arm::FFXM_ERROR_BACKEND_API_ERROR;
    }
    auto permutationSource = applyPermutationDefines(ArmAsrGlesShaderCatalog::source(*entry), options);
    if (permutationSource.empty()) {
        log::error("[Arm ASR][callback] graphics permutation source empty: effect={} pass={}",
            static_cast<int>(effect), static_cast<int>(pass));
        return arm::FFXM_ERROR_BACKEND_API_ERROR;
    }
    auto translated=ArmAsrGlesShaderTranslator::translateFragment(permutationSource);
    if(!translated) {
        log::error("[Arm ASR][callback] fragment GLSL translation failed: effect={} pass={}",
            static_cast<int>(effect), static_cast<int>(pass));
        *output={}; return arm::FFXM_ERROR_BACKEND_API_ERROR;
    }
    ArmAsrGlesPipelineDesc pd{}; pd.stage=ArmAsrShaderStage::Graphics;
    pd.vertexSource=kFullscreenVertex; pd.fragmentSource=translated.source;
    if(!buildSamplerBindings(blob,*desc,translated,pd.samplers)||!buildUniformBlocks(blob,pd.uniformBlocks)) {
        log::error("[Arm ASR][callback] graphics resource metadata failed: effect={} pass={}",
            static_cast<int>(effect), static_cast<int>(pass));
        *output={}; return arm::FFXM_ERROR_BACKEND_API_ERROR;
    }
    const auto handle=backend->m_pipelines.create(pd);
    if(!handle) {
        log::error("[Arm ASR][callback] graphics GLES program creation failed: effect={} pass={}",
            static_cast<int>(effect), static_cast<int>(pass));
        *output={}; return arm::FFXM_ERROR_BACKEND_API_ERROR;
    }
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
    const bool success = backend->m_scheduler.execute(
        &ArmAsrGlesJobExecutor::schedulerCallback, &backend->m_schedulerContext);
    backend->m_lastExecutionSucceeded = backend->m_lastExecutionSucceeded && success;
    return success ? arm::FFXM_OK : arm::FFXM_ERROR_BACKEND_API_ERROR;
}

GLuint ArmAsrGlesBackend::resolveComputeProgram(
    const arm::FfxmPipelineState& pipeline, void* userData) {
    auto* backend = static_cast<ArmAsrGlesBackend*>(userData);
    return backend ? backend->programForPipeline(pipeline) : 0;
}

GLuint ArmAsrGlesBackend::resolveFragmentProgram(
    const arm::FfxmPipelineState& pipeline, void* userData) {
    auto* backend = static_cast<ArmAsrGlesBackend*>(userData);
    return backend ? backend->programForPipeline(pipeline) : 0;
}

bool ArmAsrGlesBackend::bindComputeResources(
    const arm::FfxmComputeJobDescription& job, GLuint program, void* userData) {
    auto* backend = static_cast<ArmAsrGlesBackend*>(userData);
    return backend && backend->m_binder.bind(job, program);
}

bool ArmAsrGlesBackend::bindFragmentResources(
    const arm::FfxmFragmentJobDescription& job, GLuint program, void* userData) {
    auto* backend = static_cast<ArmAsrGlesBackend*>(userData);
    return backend && backend->m_binder.bind(job, program);
}

void ArmAsrGlesBackend::restoreBoundResources(void* userData) {
    auto* backend = static_cast<ArmAsrGlesBackend*>(userData);
    if (backend) backend->m_binder.restore();
}

bool ArmAsrGlesBackend::executeFragment(
    const arm::FfxmFragmentJobDescription& job, void* userData) {
    auto* backend = static_cast<ArmAsrGlesBackend*>(userData);
    return backend && backend->m_fragment.execute(job, backend);
}

bool ArmAsrGlesBackend::executeUtility(
    const arm::FfxmGpuJobDescription& job, void* userData) {
    auto* backend = static_cast<ArmAsrGlesBackend*>(userData);
    return backend && backend->m_transfer.execute(job);
}

} // namespace bv::render
