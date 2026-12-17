#include "PostProcessPipeline.hpp"

#include "Gl.hpp"

#include <Geode/Geode.hpp>
#include <cassert>

using namespace geode::prelude;

namespace bv::render {

    bool PostProcessPipeline::prepare(GLsizei width, GLsizei height) {
        if (width <= 0 || height <= 0) {
            return false;
        }
        glActiveTexture(GL_TEXTURE0);
        return initialize() && resizeTargets(width, height);
    }

    bool PostProcessPipeline::initialize() {
        if (m_framebuffers[0] != 0) {
            return true;
        }

        glGenTextures(static_cast<GLsizei>(m_textures.size()), m_textures.data());
        glGenFramebuffers(static_cast<GLsizei>(m_framebuffers.size()), m_framebuffers.data());
        glGenTextures(1, &m_depthStencilTexture);
        if (m_textures[0] == 0 || m_textures[1] == 0 || m_framebuffers[0] == 0 ||
            m_framebuffers[1] == 0 || m_depthStencilTexture == 0 ||
            !m_quad.initialize("post-process pipeline")) {
            log::error("Unable to allocate post-process pipeline OpenGL objects");
            destroyResources();
            return false;
        }

        for (auto texture : m_textures) {
            gl::configureTexture(texture);
        }
        return true;
    }

    bool PostProcessPipeline::resizeTargets(GLsizei width, GLsizei height) {
        if (width == m_width && height == m_height) {
            return true;
        }

        if (!gl::allocateTexture(m_textures[0], width, height) ||
            !gl::allocateTexture(m_textures[1], width, height)) {
            log::error("Unable to allocate {}x{} post-process textures", width, height);
            destroyResources();
            return false;
        }

        glBindTexture(GL_TEXTURE_2D, m_depthStencilTexture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, width, height, 0,
            GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, nullptr);
        if (glGetError() != GL_NO_ERROR) {
            log::error("Unable to allocate {}x{} scene depth-stencil texture", width, height);
            destroyResources();
            return false;
        }

        for (std::size_t index = 0; index < m_framebuffers.size(); ++index) {
            glBindFramebuffer(GL_FRAMEBUFFER, m_framebuffers[index]);
            glFramebufferTexture2D(
                GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_textures[index], 0
            );
            if (index == 0) {
                glFramebufferTexture2D(
                    GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D,
                    m_depthStencilTexture, 0
                );
            }
            auto const status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
            if (status != GL_FRAMEBUFFER_COMPLETE) {
                log::error(
                    "Unable to create complete post-process target {} (status {:#x})", index, status
                );
                destroyResources();
                return false;
            }
        }

        m_width = width;
        m_height = height;
        return true;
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

        // This capture is often only the GJBaseGameLayer, with the parent
        // scene/background already rendered behind it. Never inherit the
        // game's opaque clear alpha here: transparent pixels must stay
        // transparent so SGSR can composite the layer over the real background.
        std::array<GLfloat, 4> previousClearColor = {};
        glGetFloatv(GL_COLOR_CLEAR_VALUE, previousClearColor.data());
        glClearColor(0.f, 0.f, 0.f, 0.f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
        glClearColor(
            previousClearColor[0], previousClearColor[1],
            previousClearColor[2], previousClearColor[3]
        );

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
        assert(m_textures[m_currentIndex] != m_textures[1 - m_currentIndex]);
        return {m_framebuffers[1 - m_currentIndex], 0, 0, m_width, m_height};
    }

    void PostProcessPipeline::advanceStage() {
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
        glDeleteTextures(1, &m_depthStencilTexture);
        glDeleteFramebuffers(static_cast<GLsizei>(m_framebuffers.size()), m_framebuffers.data());
        glDeleteTextures(static_cast<GLsizei>(m_textures.size()), m_textures.data());
        m_depthStencilTexture = 0;
        m_framebuffers = {};
        m_textures = {};
        m_width = 0;
        m_height = 0;
        m_currentIndex = 0;
    }

} // namespace bv::render
