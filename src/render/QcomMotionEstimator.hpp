#pragma once

#include "FullscreenQuad.hpp"

#include <Geode/cocos/platform/CCGL.h>
#include <array>

namespace bv::render {

// Optional Adreno block-matching path. Inputs are converted to GL_R8 luma,
// then GL_QCOM_motion_estimation writes one RGBA16F vector per hardware block.
class QcomMotionEstimator final {
public:
    bool prepare(GLsizei width, GLsizei height);
    bool estimate(GLuint previousFrame, GLuint currentFrame);
    GLuint motionTexture() const { return m_motionTexture; }
    bool available() const { return m_available; }
    void reset();
    void abandonContext();

private:
    void destroyResources();

    GLuint m_program = 0;
    GLuint m_framebuffer = 0;
    std::array<GLuint, 2> m_lumaTextures = {};
    std::array<GLuint, 2> m_lumaFramebuffers = {};
    GLuint m_motionTexture = 0;
    GLint m_sourceUniform = -1;
    GLint m_sourceSizeUniform = -1;
    GLsizei m_width = 0;
    GLsizei m_height = 0;
    GLsizei m_alignedWidth = 0;
    GLsizei m_alignedHeight = 0;
    GLsizei m_blockWidth = 0;
    GLsizei m_blockHeight = 0;
    bool m_available = false;
    bool m_failureLogged = false;
    FullscreenQuad m_quad;
};

} // namespace bv::render
