#include "Sgsr2DepthSidecar.hpp"

#include "Gl.hpp"
#include "GlStateGuard.hpp"

#include <Geode/Geode.hpp>

using namespace geode::prelude;

namespace bv::render {

bool Sgsr2DepthSidecar::initialize() {
    if (m_depthTexture && m_colorTexture && m_framebuffer) return true;
    glGenTextures(1, &m_depthTexture);
    glGenTextures(1, &m_colorTexture);
    glGenFramebuffers(1, &m_framebuffer);
    if (!m_depthTexture || !m_colorTexture || !m_framebuffer) {
        destroy();
        return false;
    }
    gl::configureTexture(m_colorTexture);
    glBindTexture(GL_TEXTURE_2D, m_depthTexture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return glGetError() == GL_NO_ERROR;
}

bool Sgsr2DepthSidecar::resize(GLsizei width, GLsizei height) {
    if (width == m_width && height == m_height) return true;
    glBindTexture(GL_TEXTURE_2D, m_colorTexture);
    if (!gl::allocateTexture(m_colorTexture, width, height)) return false;
    glBindTexture(GL_TEXTURE_2D, m_depthTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, width, height, 0,
        GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, nullptr);
    if (glGetError() != GL_NO_ERROR) return false;
    glBindFramebuffer(GL_FRAMEBUFFER, m_framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_colorTexture, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, m_depthTexture, 0);
    auto const status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        log::warn("[SGSR2 depth] framebuffer unavailable ({:#x})", status);
        return false;
    }
    m_width = width;
    m_height = height;
    return true;
}

bool Sgsr2DepthSidecar::prepare(GLsizei width, GLsizei height) {
    m_allocated = false;
    if (width <= 0 || height <= 0) return false;
    GlStateGuard state;
    gl::clearErrors();
    if (!initialize() || !resize(width, height)) return false;
    glBindFramebuffer(GL_FRAMEBUFFER, m_framebuffer);
    glViewport(0, 0, width, height);
    GLfloat previousDepthClear = 1.f;
    glGetFloatv(GL_DEPTH_CLEAR_VALUE, &previousDepthClear);
    glDepthMask(GL_TRUE);
    glClearDepthf(1.f);
    glClear(GL_DEPTH_BUFFER_BIT);
    glClearDepthf(previousDepthClear);
    if (glGetError() != GL_NO_ERROR) return false;
    m_allocated = true;
    return true;
}

void Sgsr2DepthSidecar::reset() { destroy(); }

void Sgsr2DepthSidecar::destroy() {
    if (m_framebuffer) glDeleteFramebuffers(1, &m_framebuffer);
    if (m_depthTexture) glDeleteTextures(1, &m_depthTexture);
    if (m_colorTexture) glDeleteTextures(1, &m_colorTexture);
    m_framebuffer = m_depthTexture = m_colorTexture = 0;
    m_width = m_height = 0;
    m_allocated = false;
}

} // namespace bv::render
