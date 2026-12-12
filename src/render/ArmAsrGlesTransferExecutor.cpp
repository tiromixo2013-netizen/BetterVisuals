#include "ArmAsrGlesTransferExecutor.hpp"
#include "GlStateGuard.hpp"
#if defined(__ANDROID__)
#include <EGL/egl.h>
#endif
#ifndef GL_COLOR
#define GL_COLOR 0x1800
#endif
namespace {
#if defined(__ANDROID__)
using ReadBufferProc = void (GL_APIENTRYP)(GLenum);
using DrawBuffersProc = void (GL_APIENTRYP)(GLsizei, const GLenum*);
using BlitFramebufferProc = void (GL_APIENTRYP)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
using ClearBufferfvProc = void (GL_APIENTRYP)(GLenum, GLint, const GLfloat*);
ReadBufferProc resolveReadBuffer() { return reinterpret_cast<ReadBufferProc>(eglGetProcAddress("glReadBuffer")); }
DrawBuffersProc resolveDrawBuffers() { return reinterpret_cast<DrawBuffersProc>(eglGetProcAddress("glDrawBuffers")); }
BlitFramebufferProc resolveBlitFramebuffer() { return reinterpret_cast<BlitFramebufferProc>(eglGetProcAddress("glBlitFramebuffer")); }
ClearBufferfvProc resolveClearBufferfv() { return reinterpret_cast<ClearBufferfvProc>(eglGetProcAddress("glClearBufferfv")); }
#else
using ReadBufferProc = void (*)(GLenum);
using DrawBuffersProc = void (*)(GLsizei, const GLenum*);
using BlitFramebufferProc = void (*)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
using ClearBufferfvProc = void (*)(GLenum, GLint, const GLfloat*);
ReadBufferProc resolveReadBuffer() { return nullptr; }
DrawBuffersProc resolveDrawBuffers() { return nullptr; }
BlitFramebufferProc resolveBlitFramebuffer() { return nullptr; }
ClearBufferfvProc resolveClearBufferfv() { return nullptr; }
#endif
}

#ifndef GL_READ_FRAMEBUFFER
#define GL_READ_FRAMEBUFFER 0x8CA8
#endif
#ifndef GL_DRAW_FRAMEBUFFER
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#endif
#ifndef GL_READ_FRAMEBUFFER_BINDING
#define GL_READ_FRAMEBUFFER_BINDING 0x8CAA
#endif
#ifndef GL_DRAW_FRAMEBUFFER_BINDING
#define GL_DRAW_FRAMEBUFFER_BINDING 0x8CA6
#endif

namespace bv::render {

ArmAsrGlesTransferExecutor::~ArmAsrGlesTransferExecutor() { reset(); }

void ArmAsrGlesTransferExecutor::reset() {
    if (m_readFramebuffer) glDeleteFramebuffers(1, &m_readFramebuffer);
    if (m_drawFramebuffer) glDeleteFramebuffers(1, &m_drawFramebuffer);
    m_readFramebuffer = m_drawFramebuffer = 0;
}

bool ArmAsrGlesTransferExecutor::schedulerCallback(
    const arm::FfxmGpuJobDescription& job, void* userData) {
    auto* context = static_cast<ArmAsrGlesTransferSchedulerContext*>(userData);
    return context && context->executor && context->executor->execute(job);
}

bool ArmAsrGlesTransferExecutor::execute(const arm::FfxmGpuJobDescription& job) {
    switch (job.jobType) {
        case arm::FFXM_GPU_JOB_CLEAR_FLOAT:
            return clear(job.clearJobDescriptor);
        case arm::FFXM_GPU_JOB_COPY:
            return copy(job.copyJobDescriptor);
        default:
            return false;
    }
}

bool ArmAsrGlesTransferExecutor::clear(const arm::FfxmClearFloatJobDescription& job) {
    const auto handle = static_cast<ArmAsrResourceHandle>(job.target.internalIndex);
    const auto* resource = m_resources.find(handle);
    if (!resource || resource->desc.kind != ArmAsrResourceKind::Texture2D ||
        resource->desc.width <= 0 || resource->desc.height <= 0)
        return false;
    if (!m_drawFramebuffer) glGenFramebuffers(1, &m_drawFramebuffer);
    if (!m_drawFramebuffer) return false;
    auto const clearBufferfv = resolveClearBufferfv();
    if (!clearBufferfv) return false;

    GlStateGuard state;
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    GLint previous = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previous);
    while (glGetError() != GL_NO_ERROR) {}
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_drawFramebuffer);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
        GL_TEXTURE_2D, resource->object, 0);
    const bool complete =
        glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (complete) clearBufferfv(GL_COLOR, 0, job.color);
    const bool success = complete && glGetError() == GL_NO_ERROR;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(previous));
    return success && glGetError() == GL_NO_ERROR;
}

bool ArmAsrGlesTransferExecutor::copy(const arm::FfxmCopyJobDescription& job) {
    const auto srcHandle = static_cast<ArmAsrResourceHandle>(job.src.internalIndex);
    const auto dstHandle = static_cast<ArmAsrResourceHandle>(job.dst.internalIndex);
    const auto* src = m_resources.find(srcHandle);
    const auto* dst = m_resources.find(dstHandle);
    if (!src || !dst || src->desc.kind != ArmAsrResourceKind::Texture2D ||
        dst->desc.kind != ArmAsrResourceKind::Texture2D ||
        srcHandle == dstHandle || src->desc.width <= 0 || src->desc.height <= 0 ||
        src->desc.width != dst->desc.width || src->desc.height != dst->desc.height ||
        src->desc.internalFormat != dst->desc.internalFormat)
        return false;

    if (!m_readFramebuffer) glGenFramebuffers(1, &m_readFramebuffer);
    if (!m_drawFramebuffer) glGenFramebuffers(1, &m_drawFramebuffer);
    if (!m_readFramebuffer || !m_drawFramebuffer) return false;
    auto const readBuffer = resolveReadBuffer();
    auto const drawBuffers = resolveDrawBuffers();
    auto const blitFramebuffer = resolveBlitFramebuffer();
    if (!readBuffer || !drawBuffers || !blitFramebuffer) return false;

    GlStateGuard state;
    glDisable(GL_SCISSOR_TEST);
    GLint oldRead = 0, oldDraw = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &oldRead);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &oldDraw);
    while (glGetError() != GL_NO_ERROR) {}

    glBindFramebuffer(GL_READ_FRAMEBUFFER, m_readFramebuffer);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
        GL_TEXTURE_2D, src->object, 0);
    readBuffer(GL_COLOR_ATTACHMENT0);
    bool complete =
        glCheckFramebufferStatus(GL_READ_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_drawFramebuffer);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
        GL_TEXTURE_2D, dst->object, 0);
    const GLenum drawBuffer = GL_COLOR_ATTACHMENT0;
    drawBuffers(1, &drawBuffer);
    complete = complete &&
        glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;

    if (complete) {
        blitFramebuffer(0, 0, src->desc.width, src->desc.height,
            0, 0, dst->desc.width, dst->desc.height,
            GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }
    const bool success = complete && glGetError() == GL_NO_ERROR;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(oldRead));
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(oldDraw));
    return success && glGetError() == GL_NO_ERROR;
}

} // namespace bv::render
