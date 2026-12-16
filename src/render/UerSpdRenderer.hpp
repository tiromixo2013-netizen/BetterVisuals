#pragma once

#include <Geode/cocos/platform/CCGL.h>

namespace bv::render {

    // UER 2.0 experimental multi-scale path. Builds a three-level mip pyramid
    // with one GLES 3.1 compute dispatch, then uses it for edge-scale analysis.
    class UerSpdRenderer final {
    public:
        bool prepare(GLsizei inputWidth, GLsizei inputHeight);
        bool apply(GLuint inputTexture, GLsizei inputWidth, GLsizei inputHeight, GLfloat sharpness);
        void reset();

    private:
        bool initialize();
        void destroyResources();

        GLuint m_computeProgram = 0;
        GLuint m_graphicsProgram = 0;
        GLuint m_mipTexture = 0;
        GLint m_sourceUniform = -1;
        GLint m_pyramidUniform = -1;
        GLint m_invResolutionUniform = -1;
        GLint m_sharpnessUniform = -1;
        GLsizei m_width = 0;
        GLsizei m_height = 0;
        bool m_attempted = false;
    };

} // namespace bv::render
