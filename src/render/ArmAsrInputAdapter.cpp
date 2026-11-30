#include "ArmAsrInputAdapter.hpp"

#include "FullscreenQuad.hpp"
#include "Gl.hpp"
#include "GlStateGuard.hpp"
#include "ShaderProgram.hpp"

#include <Geode/Geode.hpp>
#include <array>
#include <string_view>

using namespace geode::prelude;

namespace {

constexpr char kVertex[] = R"glsl(#version 320 es
precision highp float;
layout(location = 0) in vec2 a_position;
layout(location = 1) in vec2 a_texCoord;
out highp vec2 v_uv;
void main() { v_uv = a_texCoord; gl_Position = vec4(a_position, 0.0, 1.0); }
)glsl";

constexpr char kDepthFragment[] = R"glsl(#version 320 es
precision highp float;
uniform sampler2D u_depth;
layout(location = 0) out float outDepth;
void main() {
    outDepth = texelFetch(u_depth, ivec2(gl_FragCoord.xy), 0).r;
}
)glsl";

constexpr char kMotionFragment[] = R"glsl(#version 320 es
precision highp float;
uniform sampler2D u_motion;
uniform vec2 u_renderSize;
layout(location = 0) out vec2 outMotion;
void main() {
    vec4 source = texelFetch(u_motion, ivec2(gl_FragCoord.xy), 0);
    if (source.a <= 0.0) {
        outMotion = vec2(0.0);
        return;
    }
    // History stores current-minus-previous NDC. ASR expects current-pixel
    // to previous-pixel displacement (previous-minus-current) in screen pixels.
    vec2 pixelMotion = vec2(-0.5 * u_renderSize.x * source.x,
                             0.5 * u_renderSize.y * source.y);
    outMotion = pixelMotion;
}
)glsl";

constexpr char kReactiveFragment[] = R"glsl(#version 320 es
precision highp float;
uniform sampler2D u_reactive;
layout(location = 0) out vec4 outReactive;
void main() {
    float mask = texelFetch(u_reactive, ivec2(gl_FragCoord.xy), 0).r;
    outReactive = vec4(mask, mask, mask, 1.0);
}
)glsl";

bool supportsGles32() {
    auto const raw = reinterpret_cast<char const*>(glGetString(GL_VERSION));
    if (!raw) return false;
    std::string_view version(raw);
    auto const marker = version.find("OpenGL ES ");
    if (marker == std::string_view::npos) return false;
    version.remove_prefix(marker + 10);
    return version.size() >= 3 && version[0] == '3' &&
        version[1] == '.' && version[2] >= '2';
}

} // namespace

namespace bv::render {

bool ArmAsrInputAdapter::prepare() {
    if (m_attempted) return m_depthProgram && m_motionProgram && m_reactiveProgram;
    m_attempted = true;
    if (!supportsGles32()) return false;
    GlStateGuard state;
    std::array<std::string_view, 1> vertex{kVertex};
    std::array<std::string_view, 1> depth{kDepthFragment};
    std::array<std::string_view, 1> motion{kMotionFragment};
    std::array<std::string_view, 1> reactive{kReactiveFragment};
    m_depthProgram = compileShaderProgram("Arm ASR D24S8-to-R32F depth adapter", vertex, depth);
    m_motionProgram = compileShaderProgram("Arm ASR NDC-to-pixel motion adapter", vertex, motion);
    m_reactiveProgram = compileShaderProgram("Arm ASR reactive-mask adapter", vertex, reactive);
    if (!m_depthProgram || !m_motionProgram || !m_reactiveProgram) {
        destroy();
        return false;
    }
    m_depthUniform = glGetUniformLocation(m_depthProgram, "u_depth");
    m_motionUniform = glGetUniformLocation(m_motionProgram, "u_motion");
    m_sizeUniform = glGetUniformLocation(m_motionProgram, "u_renderSize");
    m_reactiveUniform = glGetUniformLocation(m_reactiveProgram, "u_reactive");
    glGenTextures(1, &m_depthTexture);
    glGenTextures(1, &m_motionTexture);
    glGenTextures(1, &m_reactiveTexture);
    glGenFramebuffers(1, &m_framebuffer);
    if (m_depthUniform < 0 || m_motionUniform < 0 || m_sizeUniform < 0 || m_reactiveUniform < 0 ||
        !m_depthTexture || !m_motionTexture || !m_reactiveTexture || !m_framebuffer) {
        destroy();
        return false;
    }
    for (auto texture : {m_depthTexture, m_motionTexture, m_reactiveTexture}) {
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    return glGetError() == GL_NO_ERROR;
}

bool ArmAsrInputAdapter::resize(GLsizei width, GLsizei height) {
    if (width == m_width && height == m_height) return true;
    glBindTexture(GL_TEXTURE_2D, m_depthTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, width, height, 0,
        GL_RED, GL_FLOAT, nullptr);
    if (glGetError() != GL_NO_ERROR) return false;
    glBindTexture(GL_TEXTURE_2D, m_motionTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RG16F, width, height, 0,
        GL_RG, GL_HALF_FLOAT, nullptr);
    if (glGetError() != GL_NO_ERROR) return false;
    glBindTexture(GL_TEXTURE_2D, m_reactiveTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0,
        GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    if (glGetError() != GL_NO_ERROR) return false;
    glBindFramebuffer(GL_FRAMEBUFFER, m_framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
        GL_TEXTURE_2D, m_depthTexture, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return false;
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
        GL_TEXTURE_2D, m_motionTexture, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return false;
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
        GL_TEXTURE_2D, m_reactiveTexture, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return false;
    m_width = width;
    m_height = height;
    return true;
}

bool ArmAsrInputAdapter::render(
    GLuint depthStencilTexture, GLuint motionNdcTexture, GLuint reactiveMaskTexture,
    GLsizei width, GLsizei height
) {
    m_valid = false;
    if (!depthStencilTexture || !motionNdcTexture || !reactiveMaskTexture ||
        width <= 0 || height <= 0 || !prepare()) return false;
    GlStateGuard state;
    gl::clearErrors();
    if (!resize(width, height)) return false;
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0.f, 0.f, 0.f, 0.f);
    if (!m_quad.initialize("Arm ASR input adapter")) return false;
    m_quad.bind();

    glBindFramebuffer(GL_FRAMEBUFFER, m_framebuffer);
    glViewport(0, 0, width, height);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
        GL_TEXTURE_2D, m_depthTexture, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(m_depthProgram);
    glUniform1i(m_depthUniform, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, depthStencilTexture);
    FullscreenQuad::draw();

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
        GL_TEXTURE_2D, m_motionTexture, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(m_motionProgram);
    glUniform1i(m_motionUniform, 0);
    glUniform2f(m_sizeUniform, static_cast<float>(width), static_cast<float>(height));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, motionNdcTexture);
    FullscreenQuad::draw();

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
        GL_TEXTURE_2D, m_reactiveTexture, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(m_reactiveProgram);
    glUniform1i(m_reactiveUniform, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, reactiveMaskTexture);
    FullscreenQuad::draw();

    m_valid = glGetError() == GL_NO_ERROR;
    return m_valid;
}

void ArmAsrInputAdapter::reset() { destroy(); }

void ArmAsrInputAdapter::destroy() {
    m_quad.reset();
    if (m_depthProgram) glDeleteProgram(m_depthProgram);
    if (m_motionProgram) glDeleteProgram(m_motionProgram);
    if (m_reactiveProgram) glDeleteProgram(m_reactiveProgram);
    if (m_depthTexture) glDeleteTextures(1, &m_depthTexture);
    if (m_motionTexture) glDeleteTextures(1, &m_motionTexture);
    if (m_reactiveTexture) glDeleteTextures(1, &m_reactiveTexture);
    if (m_framebuffer) glDeleteFramebuffers(1, &m_framebuffer);
    m_depthProgram = m_motionProgram = m_reactiveProgram = 0;
    m_depthTexture = m_motionTexture = m_reactiveTexture = m_framebuffer = 0;
    m_depthUniform = m_motionUniform = m_reactiveUniform = m_sizeUniform = -1;
    m_width = m_height = 0;
    m_attempted = m_valid = false;
}

} // namespace bv::render
