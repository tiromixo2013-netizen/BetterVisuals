#pragma once

#include "FullscreenQuad.hpp"

#include <Geode/cocos/platform/CCGL.h>

namespace bv::render {

// Converts the shared motion/depth sidecars to Arm ASR's render-resolution inputs.
// Motion output is previous-minus-current in screen pixels; depth output is R32F.
class ArmAsrInputAdapter final {
public:
    bool prepare();
    bool render(GLuint depthStencilTexture, GLuint motionNdcTexture,
                GLuint reactiveMaskTexture, GLsizei width, GLsizei height);
    GLuint depthTexture() const { return m_depthTexture; }
    GLuint motionTexture() const { return m_motionTexture; }
    GLuint reactiveTexture() const { return m_reactiveTexture; }
    bool valid() const { return m_valid; }
    void reset();

private:
    bool resize(GLsizei width, GLsizei height);
    void destroy();

    GLuint m_depthProgram = 0;
    GLuint m_motionProgram = 0;
    GLuint m_reactiveProgram = 0;
    GLint m_depthUniform = -1;
    GLint m_motionUniform = -1;
    GLint m_reactiveUniform = -1;
    GLint m_sizeUniform = -1;
    GLuint m_depthTexture = 0;
    GLuint m_motionTexture = 0;
    GLuint m_reactiveTexture = 0;
    GLuint m_framebuffer = 0;
    GLsizei m_width = 0;
    GLsizei m_height = 0;
    FullscreenQuad m_quad;
    bool m_attempted = false;
    bool m_valid = false;
};

} // namespace bv::render
