#pragma once

#include <Geode/cocos/platform/CCGL.h>
#include <array>

namespace bv::render {

    struct VertexAttributeState {
        GLint enabled = GL_FALSE;
        GLint buffer = 0;
        GLint size = 0;
        GLint stride = 0;
        GLint type = GL_FLOAT;
        GLint normalized = GL_FALSE;
        void* pointer = nullptr;

        bool operator==(VertexAttributeState const&) const = default;
    };

    struct GlState {
        GLint program = 0;
        GLint activeTexture = GL_TEXTURE0;
        std::array<GLint, 3> textures2D = {};
        GLint arrayBuffer = 0;
        std::array<GLint, 4> viewport = {};
        std::array<GLint, 4> scissorBox = {};
        std::array<GLfloat, 4> clearColor = {};
        std::array<GLfloat, 4> blendColor = {};
        std::array<GLboolean, 4> colorMask = {};
        GLboolean blend = GL_FALSE;
        GLboolean depthTest = GL_FALSE;
        GLboolean stencilTest = GL_FALSE;
        GLboolean scissorTest = GL_FALSE;
        GLboolean cullFace = GL_FALSE;
        GLint blendSrcRGB = GL_ONE;
        GLint blendDstRGB = GL_ZERO;
        GLint blendSrcAlpha = GL_ONE;
        GLint blendDstAlpha = GL_ZERO;
        GLint blendEquationRGB = GL_FUNC_ADD;
        GLint blendEquationAlpha = GL_FUNC_ADD;
        GLint depthFunc = GL_LESS;
        GLboolean depthMask = GL_TRUE;
        GLint stencilFunc = GL_ALWAYS;
        GLint stencilRef = 0;
        GLint stencilValueMask = ~0;
        GLint stencilFail = GL_KEEP;
        GLint stencilDepthFail = GL_KEEP;
        GLint stencilDepthPass = GL_KEEP;
        GLint stencilWriteMask = ~0;
        GLint stencilBackFunc = GL_ALWAYS;
        GLint stencilBackRef = 0;
        GLint stencilBackValueMask = ~0;
        GLint stencilBackFail = GL_KEEP;
        GLint stencilBackDepthFail = GL_KEEP;
        GLint stencilBackDepthPass = GL_KEEP;
        GLint stencilBackWriteMask = ~0;
        GLint cullFaceMode = GL_BACK;
        GLint frontFace = GL_CCW;
        GLint framebuffer = 0;
        GLint renderbuffer = 0;
        std::array<VertexAttributeState, 2> attributes = {};

        bool operator==(GlState const&) const = default;
    };

    // Narrow guard for the steady-state post-processing pass. It saves only
    // state that the post-process renderers actually modify; keep GlStateGuard
    // for initialization and unknown third-party GL interactions.
    class PostProcessStateGuard final {
    public:
        PostProcessStateGuard();
        ~PostProcessStateGuard();

        PostProcessStateGuard(PostProcessStateGuard const&) = delete;
        PostProcessStateGuard& operator=(PostProcessStateGuard const&) = delete;

    private:
        GLint m_program = 0;
        GLint m_activeTexture = GL_TEXTURE0;
        std::array<GLint, 3> m_textures2D = {};
        GLint m_arrayBuffer = 0;
        GLint m_framebuffer = 0;
        std::array<GLint, 4> m_viewport = {};
        std::array<GLfloat, 4> m_clearColor = {};
        std::array<GLboolean, 4> m_colorMask = {};
        GLint m_blendSrcRGB = GL_ONE;
        GLint m_blendDstRGB = GL_ZERO;
        GLint m_blendSrcAlpha = GL_ONE;
        GLint m_blendDstAlpha = GL_ZERO;
        GLboolean m_blend = GL_FALSE;
        GLboolean m_depthTest = GL_FALSE;
        GLboolean m_stencilTest = GL_FALSE;
        GLboolean m_scissorTest = GL_FALSE;
        GLboolean m_cullFace = GL_FALSE;
        std::array<VertexAttributeState, 2> m_attributes = {};
    };

    class GlStateGuard final {
    public:
        GlStateGuard();
        ~GlStateGuard();

        GlStateGuard(GlStateGuard const&) = delete;
        GlStateGuard& operator=(GlStateGuard const&) = delete;

    private:
        GlState m_state;
    };

} // namespace bv::render
