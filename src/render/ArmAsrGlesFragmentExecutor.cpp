#include "ArmAsrGlesFragmentExecutor.hpp"

#include <array>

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
    if (m_framebuffer) glDeleteFramebuffers(1, &m_framebuffer);
    m_framebuffer = 0;
}

bool ArmAsrGlesFragmentExecutor::execute(
    const arm::FfxmFragmentJobDescription& job, void* userData) {
    if (!m_api.ready() || !job.pipeline || !job.viewport[0] || !job.viewport[1] ||
        !job.pipeline->rtCount || job.pipeline->rtCount > FFXM_MAX_NUM_RTS)
        return false;

    const GLuint program = m_api.resolveProgram(*job.pipeline, userData);
    if (!program) return false;
    if (!m_framebuffer) glGenFramebuffers(1, &m_framebuffer);
    if (!m_framebuffer) return false;

    GLint oldFramebuffer = 0, oldProgram = 0, oldViewport[4] = {};
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &oldFramebuffer);
    glGetIntegerv(GL_CURRENT_PROGRAM, &oldProgram);
    glGetIntegerv(GL_VIEWPORT, oldViewport);
    while (glGetError() != GL_NO_ERROR) {}
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_framebuffer);

    std::array<GLenum, FFXM_MAX_NUM_RTS> drawBuffers{};
    bool valid = true;
    for (GLuint i = 0; i < job.pipeline->rtCount; ++i) {
        const GLuint slot = job.pipeline->rtBindings[i].slotIndex;
        if (slot >= FFXM_MAX_NUM_RTS) { valid = false; break; }
        const auto handle = static_cast<ArmAsrResourceHandle>(job.rtTextures[slot].internalIndex);
        const auto* resource = m_resources.find(handle);
        if (!resource || resource->desc.kind != ArmAsrResourceKind::Texture2D ||
            resource->desc.width != static_cast<GLsizei>(job.viewport[0]) ||
            resource->desc.height != static_cast<GLsizei>(job.viewport[1])) {
            valid = false;
            break;
        }
        const GLenum attachment = GL_COLOR_ATTACHMENT0 + i;
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, attachment, GL_TEXTURE_2D,
            resource->object, 0);
        drawBuffers[i] = attachment;
    }

    if (valid) {
        glDrawBuffers(static_cast<GLsizei>(job.pipeline->rtCount), drawBuffers.data());
        valid = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }

    bool resourcesBound = false;
    if (valid) {
        glViewport(0, 0, static_cast<GLsizei>(job.viewport[0]),
            static_cast<GLsizei>(job.viewport[1]));
        glUseProgram(program);
        resourcesBound = m_api.bindResources(job, program, userData);
        valid = resourcesBound && glGetError() == GL_NO_ERROR;
    }
    if (valid) {
        FullscreenQuad::draw();
        valid = glGetError() == GL_NO_ERROR;
    }

    if (resourcesBound) m_api.restoreResources(userData);
    glUseProgram(static_cast<GLuint>(oldProgram));
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(oldFramebuffer));
    glViewport(oldViewport[0], oldViewport[1], oldViewport[2], oldViewport[3]);
    return valid && glGetError() == GL_NO_ERROR;
}

} // namespace bv::render
