#pragma once

#include "FullscreenQuad.hpp"

#include <Geode/cocos/platform/CCGL.h>
#include <cstdint>

namespace bv::render {

struct Sgsr2GlesApi {
    using GetIntegeri = void (*)(GLenum, GLuint, GLint*);
    using GetUniformBlockIndex = GLuint (*)(GLuint, GLchar const*);
    using UniformBlockBinding = void (*)(GLuint, GLuint, GLuint);
    using BindBufferBase = void (*)(GLenum, GLuint, GLuint);
    GetIntegeri getIntegeri = nullptr;
    GetUniformBlockIndex getUniformBlockIndex = nullptr;
    UniformBlockBinding uniformBlockBinding = nullptr;
    BindBufferBase bindBufferBase = nullptr;
    bool ready() const { return getIntegeri && getUniformBlockIndex && uniformBlockBinding && bindBufferBase; }
};

class Sgsr2Renderer final {
public:
    void setGlesApi(Sgsr2GlesApi api);
    bool prepare();
    GLuint apply(
        GLuint colorTexture, GLuint depthStencilTexture, GLuint motionTexture,
        GLsizei renderWidth, GLsizei renderHeight,
        GLsizei outputWidth, GLsizei outputHeight,
        GLfloat cameraFovAngle = 1.f
    );
    void reset();
    bool valid() const { return m_valid; }

private:
    bool initialize();
    bool resize(GLsizei renderWidth, GLsizei renderHeight,
                GLsizei outputWidth, GLsizei outputHeight);
    void destroy();

    GLuint m_velocityProgram = 0;
    GLuint m_convertProgram = 0;
    GLuint m_upscaleProgram = 0;
    GLuint m_velocityTexture = 0;
    GLuint m_motionDepthTexture = 0;
    GLuint m_historyTextures[2] = {};
    GLuint m_framebuffer = 0;
    GLuint m_uniformBuffer = 0;
    GLint m_velocityInputUniform = -1;
    GLint m_convertDepthUniform = -1;
    GLint m_convertVelocityUniform = -1;
    GLint m_previousOutputUniform = -1;
    GLint m_motionDepthUniform = -1;
    GLint m_colorUniform = -1;
    GLuint m_convertParamsBlock = 0xFFFFFFFFu;
    GLuint m_upscaleParamsBlock = 0xFFFFFFFFu;
    GLsizei m_renderWidth = 0;
    GLsizei m_renderHeight = 0;
    GLsizei m_outputWidth = 0;
    GLsizei m_outputHeight = 0;
    unsigned int m_historyIndex = 0;
    bool m_historyValid = false;
    bool m_attempted = false;
    bool m_valid = false;
    FullscreenQuad m_quad;
};

} // namespace bv::render
