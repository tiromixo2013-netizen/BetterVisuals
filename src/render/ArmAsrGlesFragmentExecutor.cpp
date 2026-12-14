#include "ArmAsrGlesFragmentExecutor.hpp"
#include "GlStateGuard.hpp"

#include <array>
#include <algorithm>
#if defined(__ANDROID__)
#include <EGL/egl.h>
#endif

#ifndef GL_MAX_DRAW_BUFFERS
#define GL_MAX_DRAW_BUFFERS 0x8824
#endif
#ifndef GL_MAX_COLOR_ATTACHMENTS
#define GL_MAX_COLOR_ATTACHMENTS 0x8CDF
#endif
namespace {
#if defined(__ANDROID__)
using DrawBuffersProc = void (GL_APIENTRYP)(GLsizei, const GLenum*);
#else
using DrawBuffersProc = void (*)(GLsizei, const GLenum*);
#endif
DrawBuffersProc resolveDrawBuffers() {
#if defined(__ANDROID__)
    return reinterpret_cast<DrawBuffersProc>(eglGetProcAddress("glDrawBuffers"));
#else
    // The Arm ASR GLES bridge is Android-only; keep other platform builds
    // linkable without importing EGL symbols into their binaries.
    return nullptr;
#endif
}
}

#ifndef GL_DRAW_FRAMEBUFFER
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#endif
#ifndef GL_DRAW_FRAMEBUFFER_BINDING
#define GL_DRAW_FRAMEBUFFER_BINDING 0x8CA6
#endif

namespace bv::render {

ArmAsrGlesFragmentExecutor::ArmAsrGlesFragmentExecutor(
    const ArmAsrGlesResourceRegistry& resources, ArmAsrGlesFragmentApi api)
    : m_resources(resources), m_api(api) {}

ArmAsrGlesFragmentExecutor::~ArmAsrGlesFragmentExecutor() { reset(); }

bool ArmAsrGlesFragmentExecutor::schedulerCallback(
    const arm::FfxmFragmentJobDescription& job, void* userData) {
    auto* context = static_cast<ArmAsrGlesFragmentSchedulerContext*>(userData);
    return context && context->executor &&
        context->executor->execute(job, context->backendUserData);
}

void ArmAsrGlesFragmentExecutor::reset() {
    m_quad.reset();
    if (m_framebuffer) glDeleteFramebuffers(1, &m_framebuffer);
    m_framebuffer = 0;
}

bool ArmAsrGlesFragmentExecutor::execute(
    const arm::FfxmFragmentJobDescription& job, void* userData) {
    if (!m_api.ready() || !job.pipeline || !job.viewport[0] || !job.viewport[1] ||
        !job.pipeline->rtCount || job.pipeline->rtCount > FFXM_MAX_NUM_RTS ||
        job.pipeline->srvTextureCount > FFXM_MAX_NUM_SRVS ||
        job.pipeline->uavTextureCount > FFXM_MAX_NUM_UAVS ||
        job.pipeline->constCount > FFXM_MAX_NUM_CONST_BUFFERS ||
        job.pipeline->srvBufferCount != 0 || job.pipeline->uavBufferCount != 0 ||
        job.pipeline->descriptorSetCount != 2)
        return false;

    // Pinned FSR2 shader declarations use set 1 for texture SRV/UAV and set 0
    // for CBs. Array bindings are not supported by this FSR2 GLES path.
    for (GLuint i = 0; i < job.pipeline->srvTextureCount; ++i)
        if (job.pipeline->srvTextureBindings[i].bindSet != 1 ||
            job.pipeline->srvTextureBindings[i].bindCount != 1) return false;
    for (GLuint i = 0; i < job.pipeline->uavTextureCount; ++i)
        if (job.pipeline->uavTextureBindings[i].bindSet != 1 ||
            job.pipeline->uavTextureBindings[i].bindCount != 1) return false;
    for (GLuint i = 0; i < job.pipeline->constCount; ++i) {
        if (job.pipeline->constantBufferBindings[i].bindSet != 0 ||
            job.pipeline->constantBufferBindings[i].bindCount != 1 ||
            job.cbs[i].num32BitEntries == 0 ||
            job.cbs[i].num32BitEntries > FFXM_MAX_CONST_SIZE)
            return false;
    }

    // FFXM packs job resources by binding-array ordinal. Validate those
    // handles before invoking the GL binder; slotIndex is not an array index.
    for (GLuint i = 0; i < job.pipeline->srvTextureCount; ++i) {
        const auto handle = static_cast<ArmAsrResourceHandle>(job.srvTextures[i].internalIndex);
        const auto* resource = m_resources.find(handle);
        if (!resource || resource->desc.kind != ArmAsrResourceKind::Texture2D)
            return false;
    }
    for (GLuint i = 0; i < job.pipeline->uavTextureCount; ++i) {
        const auto handle = static_cast<ArmAsrResourceHandle>(job.uavTextures[i].internalIndex);
        const auto* resource = m_resources.find(handle);
        if (!resource || resource->desc.kind != ArmAsrResourceKind::Texture2D ||
            job.uavTextureMips[i] >= static_cast<GLuint>(resource->desc.mipLevels))
            return false;
    }

    const GLuint program = m_api.resolveProgram(*job.pipeline, userData);
    if (!program) return false;
    if (!m_framebuffer) glGenFramebuffers(1, &m_framebuffer);
    if (!m_framebuffer || !m_quad.initialize("Arm ASR fragment executor")) return false;

    GlStateGuard state;
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    while (glGetError() != GL_NO_ERROR) {}
    auto const drawBuffersProc = resolveDrawBuffers();
    if (!drawBuffersProc) return false;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_framebuffer);

    // FFXM job arrays are packed in pipeline-binding order. slotIndex is
    // the shader output/attachment location, not an index into job.rtTextures.
    std::array<GLenum, FFXM_MAX_NUM_RTS> drawBuffers{};
    std::array<bool, FFXM_MAX_NUM_RTS> occupiedSlots{};
    GLint maxDrawBuffers = 0;
    GLint maxColorAttachments = 0;
    glGetIntegerv(GL_MAX_DRAW_BUFFERS, &maxDrawBuffers);
    glGetIntegerv(GL_MAX_COLOR_ATTACHMENTS, &maxColorAttachments);
    bool valid = maxDrawBuffers > 0 && maxColorAttachments > 0;
    GLuint drawBufferCount = 0;

    // Detach stale attachments from a previous pass before validating this one.
    const auto attachmentLimit = static_cast<GLuint>(
        std::min<GLint>(FFXM_MAX_NUM_RTS, maxColorAttachments));
    for (GLuint slot = 0; slot < attachmentLimit; ++slot) {
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + slot,
            GL_TEXTURE_2D, 0, 0);
    }

    for (GLuint i = 0; valid && i < job.pipeline->rtCount; ++i) {
        const GLuint outputSlot = job.pipeline->rtBindings[i].slotIndex;
        if (outputSlot >= FFXM_MAX_NUM_RTS ||
            outputSlot >= static_cast<GLuint>(maxDrawBuffers) ||
            outputSlot >= attachmentLimit || occupiedSlots[outputSlot]) {
            valid = false;
            break;
        }

        // scheduleFragment() writes rtTextures by binding-array ordinal (i).
        const auto handle = static_cast<ArmAsrResourceHandle>(job.rtTextures[i].internalIndex);
        const auto* resource = m_resources.find(handle);
        if (!resource || resource->desc.kind != ArmAsrResourceKind::Texture2D ||
            resource->desc.width != static_cast<GLsizei>(job.viewport[0]) ||
            resource->desc.height != static_cast<GLsizei>(job.viewport[1])) {
            valid = false;
            break;
        }

        const GLenum attachment = GL_COLOR_ATTACHMENT0 + outputSlot;
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, attachment, GL_TEXTURE_2D,
            resource->object, 0);
        drawBuffers[outputSlot] = attachment;
        occupiedSlots[outputSlot] = true;
        drawBufferCount = std::max(drawBufferCount, outputSlot + 1);
    }

    if (valid) {
        drawBuffersProc(static_cast<GLsizei>(drawBufferCount), drawBuffers.data());
        valid = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }

    bool bindingAttempted = false;
    if (valid) {
        glViewport(0, 0, static_cast<GLsizei>(job.viewport[0]),
            static_cast<GLsizei>(job.viewport[1]));
        m_quad.bind();
        glUseProgram(program);
        bindingAttempted = true;
        valid = m_api.bindResources(job, program, userData) && glGetError() == GL_NO_ERROR;
    }
    if (valid) {
        FullscreenQuad::draw();
        valid = glGetError() == GL_NO_ERROR;
    }

    if (bindingAttempted) m_api.restoreResources(userData);
    return valid && glGetError() == GL_NO_ERROR;
}

} // namespace bv::render
