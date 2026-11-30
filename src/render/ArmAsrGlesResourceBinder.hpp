#pragma once

#include "ArmAsrGlesConstantBufferBinder.hpp"
#include "ArmAsrGlesImageBinder.hpp"
#include "ArmAsrGlesTextureBinder.hpp"

namespace bv::render {

// Adapter for FFXM compute/fragment BindResources and RestoreResources
// callbacks. Shader reflection supplies the combined-sampler mapping, sampler
// object, image format, and image access for the active GLES permutation.
class ArmAsrGlesResourceBinder final {
public:
    struct CallbackContext {
        ArmAsrGlesResourceBinder* binder = nullptr;
        ArmAsrGlesTextureBinder::ResolveTextureUnit resolveTextureUnit = nullptr;
        ArmAsrGlesTextureBinder::ResolveCombinedUniform resolveUniform = nullptr;
        ArmAsrGlesTextureBinder::ResolveSamplerObject resolveSampler = nullptr;
        ArmAsrGlesImageBinder::ResolveImageUnit resolveImageUnit = nullptr;
        ArmAsrGlesImageBinder::ResolveImageFormat resolveImageFormat = nullptr;
        ArmAsrGlesImageBinder::ResolveImageAccess resolveImageAccess = nullptr;
        void* reflectionUserData = nullptr;
    };

    explicit ArmAsrGlesResourceBinder(const ArmAsrGlesResourceRegistry& registry)
        : m_registry(registry) {}

    bool bind(const arm::FfxmPipelineState& pipeline,
              const arm::FfxmResourceInternal* srvs,
              const arm::FfxmResourceInternal* uavs,
              const GLuint* uavMips,
              const arm::FfxmConstantBuffer* cbs,
              GLuint program,
              CallbackContext& context) {
        restore();
        if ((pipeline.srvTextureCount &&
                (!context.resolveTextureUnit || !context.resolveUniform || !context.resolveSampler)) ||
            (pipeline.uavTextureCount &&
                (!context.resolveImageUnit || !context.resolveImageFormat || !context.resolveImageAccess)))
            return false;

        if (!m_textures.bindSrvs(pipeline, srvs, m_registry, program,
                context.resolveTextureUnit, context.resolveUniform, context.resolveSampler,
                context.reflectionUserData))
            return false;

        if (!m_images.bindUavs(pipeline, uavs, uavMips, m_registry,
                context.resolveImageUnit, context.resolveImageFormat, context.resolveImageAccess,
                context.reflectionUserData)) {
            restore();
            return false;
        }

        if (!m_constants.bind(pipeline, cbs)) {
            restore();
            return false;
        }
        if (glGetError() != GL_NO_ERROR) {
            restore();
            return false;
        }
        return true;
    }

    void restore() {
        m_constants.restore();
        m_images.restore();
        m_textures.restore();
    }

    static bool bindComputeCallback(
        const arm::FfxmComputeJobDescription& job, GLuint program, void* userData) {
        auto* context = static_cast<CallbackContext*>(userData);
        return context && context->binder &&
            context->binder->bind(job.pipeline, job.srvTextures, job.uavTextures,
                job.uavTextureMips, job.cbs, program, *context);
    }

    static bool bindFragmentCallback(
        const arm::FfxmFragmentJobDescription& job, GLuint program, void* userData) {
        auto* context = static_cast<CallbackContext*>(userData);
        return context && context->binder && job.pipeline &&
            context->binder->bind(*job.pipeline, job.srvTextures, job.uavTextures,
                job.uavTextureMips, job.cbs, program, *context);
    }

    static void restoreCallback(void* userData) {
        auto* context = static_cast<CallbackContext*>(userData);
        if (context && context->binder) context->binder->restore();
    }

private:
    const ArmAsrGlesResourceRegistry& m_registry;
    ArmAsrGlesTextureBinder m_textures;
    ArmAsrGlesImageBinder m_images;
    ArmAsrGlesConstantBufferBinder m_constants;
};

} // namespace bv::render
