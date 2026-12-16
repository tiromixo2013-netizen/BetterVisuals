#pragma once

#include "PostProcessRenderer.hpp"

namespace bv::render {

    class NISRenderer final {
    public:
        bool prepare(GLsizei outputWidth, GLsizei outputHeight);
        bool apply(
            GLuint inputTexture, GLsizei inputWidth, GLsizei inputHeight,
            GLsizei outputWidth, GLsizei outputHeight, GLfloat sharpness
        );
        void reset();

    private:
        bool initialize();
        void destroyResources();

        GLuint m_program = 0;
        GLuint m_configBuffer = 0;
        GLuint m_scalerCoefficients = 0;
        GLuint m_usmCoefficients = 0;
        GLuint m_outputTexture = 0;
        GLint m_inputUniform = -1;
        GLint m_scalerUniform = -1;
        GLint m_usmUniform = -1;
        GLsizei m_outputWidth = 0;
        GLsizei m_outputHeight = 0;
        bool m_attempted = false;
        PostProcessRenderer m_presentRenderer;
    };

} // namespace bv::render
