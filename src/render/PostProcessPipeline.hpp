#pragma once

#include "FullscreenQuad.hpp"

#include <Geode/cocos/platform/CCGL.h>
#include <array>
#include <cstddef>

namespace bv::render {

    struct RenderTarget {
        GLuint framebuffer = 0;
        GLint x = 0;
        GLint y = 0;
        GLsizei width = 0;
        GLsizei height = 0;
    };

    class PostProcessPipeline final {
    public:
        PostProcessPipeline() = default;
        PostProcessPipeline(PostProcessPipeline const&) = delete;
        PostProcessPipeline& operator=(PostProcessPipeline const&) = delete;

        bool prepare(GLsizei width, GLsizei height, bool needPingPong = false);
        void setTextureFiltering(bool linear);
        void beginSceneCapture();
        void bindQuad() const;
        RenderTarget nextTarget() const;
        void advanceStage();
        void reset();

        GLuint currentTexture() const;
        GLuint currentFramebuffer() const { return m_framebuffers[m_currentIndex]; }
        // Read-only diagnostics for the shared scene-capture topology.
        GLuint sceneFramebuffer() const { return m_framebuffers[0]; }
        GLuint pingPongFramebuffer() const { return m_framebuffers[1]; }
        bool usesPingPong() const { return m_needsPingPong && m_framebuffers[1] != 0; }
        // Actual depth-stencil attachment written by the game's scene draw.
        GLuint sceneDepthTexture() const { return m_depthStencilTexture; }

    private:
        bool initialize();
        bool resizeTargets(GLsizei width, GLsizei height);
        void destroyResources();

        std::array<GLuint, 2> m_textures = {};
        std::array<GLuint, 2> m_framebuffers = {};
        GLuint m_depthStencilTexture = 0;
        FullscreenQuad m_quad;
        GLsizei m_width = 0;
        GLsizei m_height = 0;
        std::size_t m_currentIndex = 0;
        bool m_needsPingPong = false;
    };

} // namespace bv::render
