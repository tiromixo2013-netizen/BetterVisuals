#include "QcomMotionEstimator.hpp"

#include "Gl.hpp"
#include "GlStateGuard.hpp"
#include "ShaderProgram.hpp"

#include <Geode/Geode.hpp>
#include <array>
#include <cstring>
#include <string_view>

#ifndef GL_R8
#define GL_R8 0x8229
#endif

#ifdef __ANDROID__
#include <EGL/egl.h>
#endif

using namespace geode::prelude;

namespace {

constexpr char kVertex[] = R"glsl(
attribute vec2 a_position;
attribute vec2 a_texCoord;
varying vec2 v_uv;
void main() {
    v_uv = a_texCoord;
    gl_Position = vec4(a_position, 0.0, 1.0);
}
)glsl";

constexpr char kLumaFragment[] = R"glsl(
precision highp float;
varying vec2 v_uv;
uniform sampler2D u_source;
uniform vec2 u_sourceSize;
void main() {
    // The QCOM input must be GL_R8 luma. Aligned padding clamps to the last
    // source texel so the hardware block grid always has whole blocks.
    vec2 uv = clamp(gl_FragCoord.xy / u_sourceSize, 0.0, 1.0);
    vec3 rgb = texture2D(u_source, uv).rgb;
    float y = dot(rgb, vec3(0.299, 0.587, 0.114));
    gl_FragColor = vec4(y, 0.0, 0.0, 1.0);
}
)glsl";

#ifndef GL_MOTION_ESTIMATION_SEARCH_BLOCK_X_QCOM
#define GL_MOTION_ESTIMATION_SEARCH_BLOCK_X_QCOM 0x8C90
#endif
#ifndef GL_MOTION_ESTIMATION_SEARCH_BLOCK_Y_QCOM
#define GL_MOTION_ESTIMATION_SEARCH_BLOCK_Y_QCOM 0x8C91
#endif

#ifdef __ANDROID__
using TexEstimateMotionQCOM = void (GL_APIENTRYP)(GLuint, GLuint, GLuint);

TexEstimateMotionQCOM resolveMotionEstimator() {
    return reinterpret_cast<TexEstimateMotionQCOM>(
        eglGetProcAddress("glTexEstimateMotionQCOM")
    );
}

bool hasExtension(char const* wanted) {
    auto const* extensions = reinterpret_cast<char const*>(glGetString(GL_EXTENSIONS));
    if (!extensions || !wanted || !*wanted) return false;
    auto const length = std::strlen(wanted);
    auto const* at = extensions;
    while ((at = std::strstr(at, wanted)) != nullptr) {
        bool const left = at == extensions || at[-1] == ' ';
        bool const right = at[length] == '\0' || at[length] == ' ';
        if (left && right) return true;
        at += length;
    }
    return false;
}
#endif

} // namespace

namespace bv::render {

bool QcomMotionEstimator::prepare(GLsizei width, GLsizei height) {
    if (m_available && width == m_width && height == m_height) return true;
    if (width <= 0 || height <= 0) return false;
#ifdef __ANDROID__
    if (eglGetCurrentContext() == EGL_NO_CONTEXT) {
        m_available = false;
        return false;
    }
    if (!hasExtension("GL_QCOM_motion_estimation") || !hasExtension("GL_EXT_texture_rg")) {
        if (!m_failureLogged) {
            m_failureLogged = true;
            log::info("[QCOM Motion Estimation] GL_QCOM_motion_estimation is not exposed; GLES block matcher remains the fallback");
        }
        m_available = false;
        return false;
    }
    if (!resolveMotionEstimator()) {
        if (!m_failureLogged) {
            m_failureLogged = true;
            log::warn("[QCOM Motion Estimation] Extension string exists but glTexEstimateMotionQCOM could not be resolved");
        }
        m_available = false;
        return false;
    }

    GLint blockWidth = 0;
    GLint blockHeight = 0;
    glGetIntegerv(GL_MOTION_ESTIMATION_SEARCH_BLOCK_X_QCOM, &blockWidth);
    glGetIntegerv(GL_MOTION_ESTIMATION_SEARCH_BLOCK_Y_QCOM, &blockHeight);
    if (blockWidth <= 0 || blockHeight <= 0) {
        if (!m_failureLogged) {
            m_failureLogged = true;
            log::warn("[QCOM Motion Estimation] Driver returned invalid search block size {}x{}", blockWidth, blockHeight);
        }
        return false;
    }

    destroyResources();
    m_width = width;
    m_height = height;
    m_blockWidth = blockWidth;
    m_blockHeight = blockHeight;
    m_alignedWidth = ((width + blockWidth - 1) / blockWidth) * blockWidth;
    m_alignedHeight = ((height + blockHeight - 1) / blockHeight) * blockHeight;

    std::array<std::string_view, 1> vertex{kVertex};
    std::array<std::string_view, 1> fragment{kLumaFragment};
    m_program = compileShaderProgram("QCOM hardware motion luma conversion", vertex, fragment);
    if (!m_program) {
        destroyResources();
        return false;
    }
    m_sourceUniform = glGetUniformLocation(m_program, "u_source");
    m_sourceSizeUniform = glGetUniformLocation(m_program, "u_sourceSize");
    if (m_sourceUniform < 0 || m_sourceSizeUniform < 0 ||
        !m_quad.initialize("QCOM hardware motion estimation")) {
        destroyResources();
        return false;
    }

    glGenTextures(2, m_lumaTextures.data());
    glGenFramebuffers(2, m_lumaFramebuffers.data());
    glGenTextures(1, &m_motionTexture);
    if (!m_lumaTextures[0] || !m_lumaTextures[1] ||
        !m_lumaFramebuffers[0] || !m_lumaFramebuffers[1] || !m_motionTexture) {
        destroyResources();
        return false;
    }

    for (std::size_t i = 0; i < m_lumaTextures.size(); ++i) {
        glBindTexture(GL_TEXTURE_2D, m_lumaTextures[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, m_alignedWidth, m_alignedHeight,
            0, GL_RED, GL_UNSIGNED_BYTE, nullptr);
        glBindFramebuffer(GL_FRAMEBUFFER, m_lumaFramebuffers[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
            GL_TEXTURE_2D, m_lumaTextures[i], 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            destroyResources();
            return false;
        }
    }

    glBindTexture(GL_TEXTURE_2D, m_motionTexture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F,
        m_alignedWidth / m_blockWidth, m_alignedHeight / m_blockHeight,
        0, GL_RGBA, GL_HALF_FLOAT, nullptr);

    if (glGetError() != GL_NO_ERROR) {
        destroyResources();
        return false;
    }

    m_available = true;
    m_failureLogged = false;
    log::info("[QCOM Motion Estimation] Hardware block matcher enabled ({}x{} pixels per vector)",
        m_blockWidth, m_blockHeight);
    return true;
#else
    (void)width;
    (void)height;
    return false;
#endif
}

bool QcomMotionEstimator::estimate(GLuint previousFrame, GLuint currentFrame) {
#ifdef __ANDROID__
    if (!m_available || !previousFrame || !currentFrame || previousFrame == currentFrame ||
        eglGetCurrentContext() == EGL_NO_CONTEXT) return false;
    auto const estimate = resolveMotionEstimator();
    if (!estimate) {
        m_available = false;
        return false;
    }

    GlStateGuard state;
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glUseProgram(m_program);
    glUniform1i(m_sourceUniform, 0);
    glUniform2f(m_sourceSizeUniform, static_cast<GLfloat>(m_width),
        static_cast<GLfloat>(m_height));

    std::array<GLuint, 2> const sources{previousFrame, currentFrame};
    for (std::size_t i = 0; i < sources.size(); ++i) {
        glBindFramebuffer(GL_FRAMEBUFFER, m_lumaFramebuffers[i]);
        glViewport(0, 0, m_alignedWidth, m_alignedHeight);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, sources[i]);
        m_quad.bind();
        FullscreenQuad::draw();
        if (glGetError() != GL_NO_ERROR) {
            m_available = false;
            return false;
        }
    }

    gl::clearErrors();
    estimate(m_lumaTextures[0], m_lumaTextures[1], m_motionTexture);

    // Luma is only an input to this hardware estimation call. Once queued,
    // discard its temporary FBO color attachments so tile GPUs can avoid
    // storing them back to external memory.
    constexpr GLenum colorAttachment = GL_COLOR_ATTACHMENT0;
    for (auto const framebuffer : m_lumaFramebuffers) {
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        gl::discardFramebufferAttachment(GL_FRAMEBUFFER, colorAttachment);
    }

    auto const error = glGetError();
    if (error != GL_NO_ERROR) {
        if (!m_failureLogged) {
            m_failureLogged = true;
            log::warn("[QCOM Motion Estimation] Hardware call failed with GL error 0x{:04x}; using shader fallback",
                static_cast<unsigned>(error));
        }
        m_available = false;
        return false;
    }
    return true;
#else
    (void)previousFrame;
    (void)currentFrame;
    return false;
#endif
}

void QcomMotionEstimator::reset() { destroyResources(); }

void QcomMotionEstimator::abandonContext() {
    m_program = m_motionTexture = 0;
    m_lumaTextures = {};
    m_lumaFramebuffers = {};
    m_sourceUniform = m_sourceSizeUniform = -1;
    m_width = m_height = m_alignedWidth = m_alignedHeight = 0;
    m_blockWidth = m_blockHeight = 0;
    m_available = false;
    m_failureLogged = false;
    m_quad.abandonContext();
}

void QcomMotionEstimator::destroyResources() {
    m_quad.reset();
    if (m_lumaFramebuffers[0] || m_lumaFramebuffers[1]) {
        glDeleteFramebuffers(2, m_lumaFramebuffers.data());
    }
    if (m_lumaTextures[0] || m_lumaTextures[1]) {
        glDeleteTextures(2, m_lumaTextures.data());
    }
    if (m_motionTexture) glDeleteTextures(1, &m_motionTexture);
    if (m_program) glDeleteProgram(m_program);
    m_program = m_motionTexture = 0;
    m_lumaTextures = {};
    m_lumaFramebuffers = {};
    m_sourceUniform = m_sourceSizeUniform = -1;
    m_width = m_height = m_alignedWidth = m_alignedHeight = 0;
    m_blockWidth = m_blockHeight = 0;
    m_available = false;
}

} // namespace bv::render
