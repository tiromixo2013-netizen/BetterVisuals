#include "PostProcessPipeline.hpp"

#include "Gl.hpp"

#include <Geode/Geode.hpp>
#include <cassert>

using namespace geode::prelude;

namespace bv::render {

    bool PostProcessPipeline::prepare(GLsizei width, GLsizei height, bool needPingPong) {
        if (width <= 0 || height <= 0) {
            return false;
        }
        m_needsPingPong = needPingPong;
        glActiveTexture(GL_TEXTURE0);
        return initialize() && resizeTargets(width, height);
    }

    bool PostProcessPipeline::initialize() {
        if (m_framebuffers[0] == 0) {
            glGenTextures(1, &m_textures[0]);
            glGenFramebuffers(1, &m_framebuffers[0]);
            glGenRenderbuffers(1, &m_depthStencilBuffer);
            if (m_textures[0] == 0 || m_framebuffers[0] == 0 ||
                m_depthStencilBuffer == 0 ||
                !m_quad.initialize("post-process pipeline")) {
                log::error("Unable to allocate post-process pipeline OpenGL objects");
                destroyResources();
                return false;
            }
            gl::configureTexture(m_textures[0]);
        }

        if (m_needsPingPong && m_framebuffers[1] == 0) {
            glGenTextures(1, &m_textures[1]);
            glGenFramebuffers(1, &m_framebuffers[1]);
            if (m_textures[1] == 0 || m_framebuffers[1] == 0) {
                log::error("Unable to allocate post-process ping-pong target");
                destroyResources();
                return false;
            }
            gl::configureTexture(m_textures[1]);
            m_width = 0;
            m_height = 0;
        }
        else if (!m_needsPingPong && m_framebuffers[1] != 0) {
            glDeleteFramebuffers(1, &m_framebuffers[1]);
            glDeleteTextures(1, &m_textures[1]);
            m_framebuffers[1] = 0;
            m_textures[1] = 0;
            m_currentIndex = 0;
        }
        return true;
    }

    bool PostProcessPipeline::resizeTargets(GLsizei width, GLsizei height) {
        if (width == m_width && height == m_height) {
            return true;
        }

        if (!gl::allocateTexture(m_textures[0], width, height)) {
            log::error("Unable to allocate {}x{} post-process scene texture", width, height);
            destroyResources();
            return false;
        }
        if (m_needsPingPong && !gl::allocateTexture(m_textures[1], width, height)) {
            log::error("Unable to allocate {}x{} post-process ping-pong texture", width, height);
            destroyResources();
            return false;
        }

        // The game's depth/stencil is used only while drawing the captured
        // scene; no presentation shader samples it. Keep it as a renderbuffer
        // instead of a texture to avoid an unnecessary sampleable attachment.
        glBindRenderbuffer(GL_RENDERBUFFER, m_depthStencilBuffer);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, width, height);
        if (glGetError() != GL_NO_ERROR) {
            log::error("Unable to allocate {}x{} scene depth-stencil renderbuffer", width, height);
            destroyResources();
            return false;
        }

        glBindFramebuffer(GL_FRAMEBUFFER, m_framebuffers[0]);
        glFramebufferTexture2D(
            GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_textures[0], 0
        );
        glFramebufferRenderbuffer(
            GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER,
            m_depthStencilBuffer
        );
        auto const firstStatus = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        if (firstStatus != GL_FRAMEBUFFER_COMPLETE) {
            log::error("Unable to create complete post-process scene target (status {:#x})", firstStatus);
            destroyResources();
            return false;
        }

        if (m_needsPingPong) {
            glBindFramebuffer(GL_FRAMEBUFFER, m_framebuffers[1]);
            glFramebufferTexture2D(
                GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_textures[1], 0
            );
            auto const secondStatus = glCheckFramebufferStatus(GL_FRAMEBUFFER);
            if (secondStatus != GL_FRAMEBUFFER_COMPLETE) {
                log::error("Unable to create complete post-process ping-pong target (status {:#x})", secondStatus);
                destroyResources();
                return false;
            }
        }

        m_width = width;
        m_height = height;
        m_currentIndex = 0;
        return true;
    }

    void PostProcessPipeline::setTextureFiltering(bool linear) {
        auto const filter = linear ? GL_LINEAR : GL_NEAREST;
        for (auto texture : m_textures) {
            if (texture == 0) continue;
            glBindTexture(GL_TEXTURE_2D, texture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
        }
    }

    void PostProcessPipeline::beginSceneCapture() {
        assert(m_framebuffers[0] != 0 && "Post-process pipeline must be prepared before capture");
        m_currentIndex = 0;
        glBindFramebuffer(GL_FRAMEBUFFER, m_framebuffers[0]);
        glViewport(0, 0, m_width, m_height);

        std::array<GLboolean, 4> colorWriteMask = {};
        GLboolean depthWriteMask = GL_TRUE;
        GLint frontStencilWriteMask = 0;
        GLint backStencilWriteMask = 0;
        auto const scissorEnabled = glIsEnabled(GL_SCISSOR_TEST);
        glGetBooleanv(GL_COLOR_WRITEMASK, colorWriteMask.data());
        glGetBooleanv(GL_DEPTH_WRITEMASK, &depthWriteMask);
        glGetIntegerv(GL_STENCIL_WRITEMASK, &frontStencilWriteMask);
        glGetIntegerv(GL_STENCIL_BACK_WRITEMASK, &backStencilWriteMask);

        glDisable(GL_SCISSOR_TEST);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthMask(GL_TRUE);
        glStencilMask(~0u);

        // Clear the capture to transparent without querying and mutating the
        // context-wide GL_CLEAR_COLOR state on every frame.
        // This preserves the parent scene/background behind the captured layer.
        constexpr GLfloat transparentClear[4] = {0.f, 0.f, 0.f, 0.f};
        gl::clearColorBuffer(0, transparentClear);
        glClear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

        glColorMask(colorWriteMask[0], colorWriteMask[1], colorWriteMask[2], colorWriteMask[3]);
        glDepthMask(depthWriteMask);
        glStencilMaskSeparate(GL_FRONT, static_cast<GLuint>(frontStencilWriteMask));
        glStencilMaskSeparate(GL_BACK, static_cast<GLuint>(backStencilWriteMask));
        if (scissorEnabled == GL_TRUE) {
            glEnable(GL_SCISSOR_TEST);
        }
    }

    void PostProcessPipeline::bindQuad() const {
        m_quad.bind();
    }

    RenderTarget PostProcessPipeline::nextTarget() const {
        assert(m_needsPingPong && m_framebuffers[1] != 0 &&
            m_textures[m_currentIndex] != m_textures[1 - m_currentIndex]);
        return {m_framebuffers[1 - m_currentIndex], 0, 0, m_width, m_height};
    }

    void PostProcessPipeline::advanceStage() {
        assert(m_needsPingPong && m_framebuffers[1] != 0);
        m_currentIndex = 1 - m_currentIndex;
    }

    GLuint PostProcessPipeline::currentTexture() const {
        return m_textures[m_currentIndex];
    }

    void PostProcessPipeline::reset() {
        destroyResources();
    }

    void PostProcessPipeline::destroyResources() {
        m_quad.reset();
        glDeleteRenderbuffers(1, &m_depthStencilBuffer);
        glDeleteFramebuffers(static_cast<GLsizei>(m_framebuffers.size()), m_framebuffers.data());
        glDeleteTextures(static_cast<GLsizei>(m_textures.size()), m_textures.data());
        m_depthStencilBuffer = 0;
        m_framebuffers = {};
        m_textures = {};
        m_width = 0;
        m_height = 0;
        m_currentIndex = 0;
        m_needsPingPong = false;
    }

} // namespace bv::render
