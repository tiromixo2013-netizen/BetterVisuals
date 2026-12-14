#pragma once

#include "FullscreenQuad.hpp"
#if defined(GEODE_IS_ANDROID)
#include "AngleSharedResourceBridge.hpp"
#endif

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

        bool prepare(GLsizei width, GLsizei height);
        void beginSceneCapture();
        void bindQuad() const;
        RenderTarget nextTarget() const;
        void advanceStage();
        void reset();

        GLuint currentTexture() const;
#if defined(GEODE_IS_ANDROID64)
        EGLImageKHR currentEglImage();
#endif

    private:
        bool initialize();
        bool resizeTargets(GLsizei width, GLsizei height);
        void destroyResources();

        std::array<GLuint, 2> m_textures = {};
#if defined(GEODE_IS_ANDROID)
        // Ping-pong scene targets share AHardwareBuffer allocations with ANGLE consumers.
        std::array<AngleSharedResourceBridge, 2> m_sharedTargets;
        bool m_sharedTargetsActive = false;
#if defined(GEODE_IS_ANDROID64)
        std::array<AngleSharedResourceBridge, 2> m_exportedTargets;
        std::array<GLuint, 2> m_exportedTextureNames = {};
#endif
#endif
        std::array<GLuint, 2> m_framebuffers = {};
        GLuint m_depthStencilRenderbuffer = 0;
        FullscreenQuad m_quad;
        GLsizei m_width = 0;
        GLsizei m_height = 0;
        std::size_t m_currentIndex = 0;
    };

} // namespace bv::render
