#include "Sgsr2Renderer.hpp"

#include "Gl.hpp"
#include "GlStateGuard.hpp"
#include "Sgsr2Shaders.hpp"
#include "ShaderProgram.hpp"

#include <Geode/Geode.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>
#ifdef GEODE_IS_ANDROID
#include <EGL/egl.h>
#endif

using namespace geode::prelude;

namespace {

constexpr char kVelocityVertex[] = R"glsl(#version 320 es
precision highp float;
layout(location = 0) in vec2 a_position;
layout(location = 1) in vec2 a_texCoord;
out highp vec2 v_uv;
void main() { v_uv = a_texCoord; gl_Position = vec4(a_position, 0.0, 1.0); }
)glsl";

constexpr char kVelocityFragment[] = R"glsl(#version 320 es
precision highp float;
uniform sampler2D u_motion;
in highp vec2 v_uv;
layout(location = 0) out vec4 outVelocity;
void main() {
    vec4 rawMotion = texelFetch(u_motion, ivec2(gl_FragCoord.xy), 0);
    if (rawMotion.a <= 0.0) {
        outVelocity = vec4(0.0);
        return;
    }
    // SGSR2 expects velocity in its 16-bit normalized encoding, not signed NDC.
    // Decode in Qualcomm's convert pass maps this back to signed NDC motion.
    vec2 encoded = rawMotion.xy * 0.2495 + vec2(32767.0 / 65535.0);
    outVelocity = vec4(encoded, 0.0, 1.0);
}
)glsl";

struct alignas(16) Sgsr2Params {
    float clipToPrevClip[16];
    float renderSize[2];
    float outputSize[2];
    float renderSizeRcp[2];
    float outputSizeRcp[2];
    float jitterOffset[2];
    float scaleRatio[2];
    float cameraFovAngleHor;
    float minLerpContribution;
    float reset;
    std::uint32_t bSameCamera;
};
static_assert(sizeof(Sgsr2Params) == 128);

bool supportsGles32() {
    auto const raw = reinterpret_cast<char const*>(glGetString(GL_VERSION));
    if (!raw) return false;
    std::string_view version(raw);
    auto const marker = version.find("OpenGL ES ");
    if (marker == std::string_view::npos) return false;
    version.remove_prefix(marker + 10);
    if (version.size() < 3 || version[0] < '0' || version[0] > '9' ||
        version[1] != '.' || version[2] < '0' || version[2] > '9') return false;
    return version[0] > '3' || (version[0] == '3' && version[2] >= '2');
}

constexpr GLenum kGlUniformBuffer = 0x8A11;
constexpr GLenum kGlUniformBufferBinding = 0x8A28;
constexpr GLuint kGlInvalidIndex = 0xFFFFFFFFu;

struct Gles32Api {
    using GetIntegeri = void (*)(GLenum, GLuint, GLint*);
    using GetUniformBlockIndex = GLuint (*)(GLuint, GLchar const*);
    using UniformBlockBinding = void (*)(GLuint, GLuint, GLuint);
    using BindBufferBase = void (*)(GLenum, GLuint, GLuint);
    GetIntegeri getIntegeri = nullptr;
    GetUniformBlockIndex getUniformBlockIndex = nullptr;
    UniformBlockBinding uniformBlockBinding = nullptr;
    BindBufferBase bindBufferBase = nullptr;
    bool ready = false;
    bool initialize() {
#ifdef GEODE_IS_ANDROID
        if (ready) return true;
        getIntegeri = reinterpret_cast<GetIntegeri>(eglGetProcAddress("glGetIntegeri_v"));
        getUniformBlockIndex = reinterpret_cast<GetUniformBlockIndex>(eglGetProcAddress("glGetUniformBlockIndex"));
        uniformBlockBinding = reinterpret_cast<UniformBlockBinding>(eglGetProcAddress("glUniformBlockBinding"));
        bindBufferBase = reinterpret_cast<BindBufferBase>(eglGetProcAddress("glBindBufferBase"));
        ready = getIntegeri && getUniformBlockIndex && uniformBlockBinding && bindBufferBase;
#endif
        return ready;
    }
};
Gles32Api g_gles32;

struct UniformBufferBindingGuard {
    GLint generic = 0;
    GLint indexed = 0;
    UniformBufferBindingGuard() {
        glGetIntegerv(kGlUniformBufferBinding, &generic);
        g_gles32.getIntegeri(kGlUniformBufferBinding, 0, &indexed);
    }
    ~UniformBufferBindingGuard() {
        g_gles32.bindBufferBase(kGlUniformBuffer, 0, static_cast<GLuint>(indexed));
        glBindBuffer(kGlUniformBuffer, static_cast<GLuint>(generic));
    }
};

void configureFloatTexture(GLuint texture, GLsizei width, GLsizei height) {
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, width, height, 0,
        GL_RGBA, GL_HALF_FLOAT, nullptr);
}

} // namespace

namespace bv::render {

bool Sgsr2Renderer::prepare() {
    if (m_attempted) return m_velocityProgram && m_convertProgram && m_upscaleProgram;
    m_attempted = true;
    if (!supportsGles32() || !g_gles32.initialize()) {
        log::warn("[SGSR2] OpenGL ES 3.2 UBO entry points are unavailable; temporal SGSR2 is disabled");
        return false;
    }
    GlStateGuard state;
    UniformBufferBindingGuard uniformState;
    std::array<std::string_view, 1> vertex{kVelocityVertex};
    std::array<std::string_view, 1> velocityFragment{kVelocityFragment};
    std::array<std::string_view, 1> sgsrVertex{sgsr2::kVertex};
    std::array<std::string_view, 1> convertFragment{sgsr2::kConvertFragment};
    std::array<std::string_view, 1> upscaleFragment{sgsr2::kUpscaleFragment};
    m_velocityProgram = compileShaderProgram("SGSR2 velocity encoding", vertex, velocityFragment);
    m_convertProgram = compileShaderProgram("Qualcomm SGSR2 2-pass convert", sgsrVertex, convertFragment);
    m_upscaleProgram = compileShaderProgram("Qualcomm SGSR2 2-pass temporal upscale", sgsrVertex, upscaleFragment);
    if (!m_velocityProgram || !m_convertProgram || !m_upscaleProgram) {
        destroy();
        return false;
    }

    m_velocityInputUniform = glGetUniformLocation(m_velocityProgram, "u_motion");
    m_convertDepthUniform = glGetUniformLocation(m_convertProgram, "InputDepth");
    m_convertVelocityUniform = glGetUniformLocation(m_convertProgram, "InputVelocity");
    m_previousOutputUniform = glGetUniformLocation(m_upscaleProgram, "PrevOutput");
    m_motionDepthUniform = glGetUniformLocation(m_upscaleProgram, "MotionDepthClipAlphaBuffer");
    m_colorUniform = glGetUniformLocation(m_upscaleProgram, "InputColor");
    m_convertParamsBlock = g_gles32.getUniformBlockIndex(m_convertProgram, "Params");
    m_upscaleParamsBlock = g_gles32.getUniformBlockIndex(m_upscaleProgram, "Params");
    if (m_velocityInputUniform < 0 || m_convertDepthUniform < 0 ||
        m_convertVelocityUniform < 0 || m_previousOutputUniform < 0 ||
        m_motionDepthUniform < 0 || m_colorUniform < 0 ||
        m_convertParamsBlock == kGlInvalidIndex || m_upscaleParamsBlock == kGlInvalidIndex) {
        log::error("[SGSR2] Required shader uniforms or Params UBO were optimized out");
        destroy();
        return false;
    }
    g_gles32.uniformBlockBinding(m_convertProgram, m_convertParamsBlock, 0);
    g_gles32.uniformBlockBinding(m_upscaleProgram, m_upscaleParamsBlock, 0);

    glGenTextures(1, &m_velocityTexture);
    glGenTextures(1, &m_motionDepthTexture);
    glGenTextures(2, m_historyTextures);
    glGenFramebuffers(1, &m_framebuffer);
    glGenBuffers(1, &m_uniformBuffer);
    if (!m_velocityTexture || !m_motionDepthTexture || !m_historyTextures[0] ||
        !m_historyTextures[1] || !m_framebuffer || !m_uniformBuffer ||
        !m_quad.initialize("SGSR2 temporal pipeline")) {
        destroy();
        return false;
    }
    for (auto texture : {m_velocityTexture, m_motionDepthTexture, m_historyTextures[0], m_historyTextures[1]}) {
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }
    glBindBuffer(kGlUniformBuffer, m_uniformBuffer);
    glBufferData(kGlUniformBuffer, sizeof(Sgsr2Params), nullptr, GL_DYNAMIC_DRAW);
    return glGetError() == GL_NO_ERROR;
}

bool Sgsr2Renderer::resize(
    GLsizei rw, GLsizei rh, GLsizei ow, GLsizei oh
) {
    if (rw == m_renderWidth && rh == m_renderHeight &&
        ow == m_outputWidth && oh == m_outputHeight) return true;

    configureFloatTexture(m_velocityTexture, rw, rh);
    configureFloatTexture(m_motionDepthTexture, rw, rh);
    configureFloatTexture(m_historyTextures[0], ow, oh);
    configureFloatTexture(m_historyTextures[1], ow, oh);
    glBindFramebuffer(GL_FRAMEBUFFER, m_framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_velocityTexture, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return false;
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_motionDepthTexture, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return false;
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_historyTextures[0], 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return false;
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_historyTextures[1], 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return false;
    // Initialize both history surfaces; the first reset frame must never sample undefined memory.
    glViewport(0, 0, ow, oh);
    glClearColor(0.f, 0.f, 0.f, 0.f);
    glClear(GL_COLOR_BUFFER_BIT);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_historyTextures[0], 0);
    glClear(GL_COLOR_BUFFER_BIT);
    m_renderWidth = rw; m_renderHeight = rh; m_outputWidth = ow; m_outputHeight = oh;
    m_historyIndex = 0; m_historyValid = false;
    return glGetError() == GL_NO_ERROR;
}

GLuint Sgsr2Renderer::apply(
    GLuint colorTexture, GLuint depthTexture, GLuint motionTexture,
    GLsizei rw, GLsizei rh, GLsizei ow, GLsizei oh, GLfloat fov
) {
    m_valid = false;
    if (!colorTexture || !depthTexture || !motionTexture ||
        rw <= 0 || rh <= 0 || ow <= 0 || oh <= 0 || !std::isfinite(fov)) return 0;
    if (!prepare()) return 0;
    GlStateGuard state;
    UniformBufferBindingGuard uniformState;
    gl::clearErrors();
    if (!resize(rw, rh, ow, oh)) return 0;

    Sgsr2Params params{};
    params.clipToPrevClip[0] = params.clipToPrevClip[5] =
        params.clipToPrevClip[10] = params.clipToPrevClip[15] = 1.f;
    params.renderSize[0] = static_cast<float>(rw);
    params.renderSize[1] = static_cast<float>(rh);
    params.outputSize[0] = static_cast<float>(ow);
    params.outputSize[1] = static_cast<float>(oh);
    params.renderSizeRcp[0] = 1.f / rw;
    params.renderSizeRcp[1] = 1.f / rh;
    params.outputSizeRcp[0] = 1.f / ow;
    params.outputSizeRcp[1] = 1.f / oh;
    params.scaleRatio[0] = static_cast<float>(ow) / rw;
    params.scaleRatio[1] = static_cast<float>(rw) / ow;
    params.cameraFovAngleHor = std::clamp(fov, 0.01f, 3.13f);
    params.minLerpContribution = 0.f;
    params.reset = m_historyValid ? 0.f : 1.f;
    params.bSameCamera = 1;

    glBindBuffer(kGlUniformBuffer, m_uniformBuffer);
    glBufferSubData(kGlUniformBuffer, 0, sizeof(params), &params);
    g_gles32.bindBufferBase(kGlUniformBuffer, 0, m_uniformBuffer);

    m_quad.bind();
    glBindFramebuffer(GL_FRAMEBUFFER, m_framebuffer);
    glViewport(0, 0, rw, rh);
    glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0.f, 0.f, 0.f, 0.f);

    // Pass 0: convert raw signed NDC motion into Qualcomm's encoded velocity.
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_velocityTexture, 0);
    glClearColor(0.f, 0.f, 0.f, 0.f); glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(m_velocityProgram);
    glUniform1i(m_velocityInputUniform, 0);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, motionTexture);
    FullscreenQuad::draw();

    // Pass 1: dilate velocity and calculate depth-clip confidence.
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_motionDepthTexture, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(m_convertProgram);
    glUniform1i(m_convertDepthUniform, 0);
    glUniform1i(m_convertVelocityUniform, 1);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, depthTexture);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, m_velocityTexture);
    FullscreenQuad::draw();

    // On a reset frame, clear both history surfaces so no undefined or
    // partially rendered history can leak through the temporal blend.
    if (!m_historyValid) {
        for (auto texture : m_historyTextures) {
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
            glClear(GL_COLOR_BUFFER_BIT);
        }
    }

    // Pass 2: temporal upscale with ping-pong history.
    unsigned int const next = 1u - m_historyIndex;
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_historyTextures[next], 0);
    glViewport(0, 0, ow, oh);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(m_upscaleProgram);
    glUniform1i(m_previousOutputUniform, 0);
    glUniform1i(m_motionDepthUniform, 1);
    glUniform1i(m_colorUniform, 2);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, m_historyTextures[m_historyIndex]);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, m_motionDepthTexture);
    glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, colorTexture);
    FullscreenQuad::draw();

    if (glGetError() != GL_NO_ERROR) {
        m_historyValid = false;
        return 0;
    }
    m_historyIndex = next;
    m_historyValid = true;
    m_valid = true;
    return m_historyTextures[m_historyIndex];
}

void Sgsr2Renderer::reset() { destroy(); }

void Sgsr2Renderer::destroy() {
    m_quad.reset();
    if (m_velocityProgram) glDeleteProgram(m_velocityProgram);
    if (m_convertProgram) glDeleteProgram(m_convertProgram);
    if (m_upscaleProgram) glDeleteProgram(m_upscaleProgram);
    if (m_velocityTexture) glDeleteTextures(1, &m_velocityTexture);
    if (m_motionDepthTexture) glDeleteTextures(1, &m_motionDepthTexture);
    glDeleteTextures(2, m_historyTextures);
    if (m_framebuffer) glDeleteFramebuffers(1, &m_framebuffer);
    if (m_uniformBuffer) glDeleteBuffers(1, &m_uniformBuffer);
    m_velocityProgram = m_convertProgram = m_upscaleProgram = 0;
    m_velocityTexture = m_motionDepthTexture = m_framebuffer = m_uniformBuffer = 0;
    m_historyTextures[0] = m_historyTextures[1] = 0;
    m_velocityInputUniform = m_convertDepthUniform = m_convertVelocityUniform = -1;
    m_previousOutputUniform = m_motionDepthUniform = m_colorUniform = -1;
    m_convertParamsBlock = m_upscaleParamsBlock = kGlInvalidIndex;
    m_renderWidth = m_renderHeight = m_outputWidth = m_outputHeight = 0;
    m_historyIndex = 0; m_historyValid = false; m_attempted = false; m_valid = false;
}

} // namespace bv::render
