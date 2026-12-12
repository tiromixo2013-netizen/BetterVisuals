#include "DepthProxyRenderer.hpp"

#include "Gl.hpp"
#include "GlStateGuard.hpp"
#include "ShaderProgram.hpp"

#include <Geode/Geode.hpp>
#include <array>
#include <cstddef>
#include <cstring>
#if defined(GEODE_IS_ANDROID64)
#ifndef GL_COLOR_ATTACHMENT1
#define GL_COLOR_ATTACHMENT1 0x8CE1
#endif
#endif
#include <string_view>

using namespace geode::prelude;

namespace {

constexpr char kVertex[] = R"glsl(#version 300 es
precision highp float;
layout(location = 0) in vec2 a_position;
layout(location = 1) in vec2 a_texCoord;
layout(location = 4) in float a_depth;
layout(location = 5) in float a_alpha;
out highp vec2 v_uv;
out highp float v_depth;
out highp float v_alpha;
void main() {
    gl_Position = vec4(a_position, 0.0, 1.0);
    v_uv = a_texCoord;
    v_depth = a_depth;
    v_alpha = a_alpha;
}
)glsl";

constexpr char kFragment[] = R"glsl(#version 300 es
precision highp float;
uniform sampler2D u_sprite;
in highp vec2 v_uv;
in highp float v_depth;
in highp float v_alpha;
layout(location = 0) out vec4 outColor;
layout(location = 1) out float outAsrDepth;
void main() {
    float coverage = texture(u_sprite, v_uv).a * v_alpha;
    if (coverage <= 0.01) discard;
    float reactive = (coverage < 0.99) ? coverage : 0.0;
    // Preserve the D24 proxy depth exactly in a shareable RGBA8 color target.
    // RGB is a 24-bit UNORM depth code; alpha carries the reactive mask.
    float packedDepth = floor(clamp(v_depth, 0.0, 1.0) * 16777215.0 + 0.5);
    float depthR = mod(packedDepth, 256.0);
    float depthG = mod(floor(packedDepth / 256.0), 256.0);
    float depthB = floor(packedDepth / 65536.0);
    outColor = vec4(depthR, depthG, depthB, reactive) / 255.0;
    // Geometry Dash is a 2D orthographic scene. Use a single sprite plane
    // (0.5) and far background (1.0); never feed painter-order depth as camera depth.
    outAsrDepth = 0.5;
    gl_FragDepth = clamp(v_depth, 0.0, 1.0);
}
)glsl";

struct AttributeState {
    GLint enabled = GL_FALSE;
    GLint buffer = 0;
    GLint size = 0;
    GLint stride = 0;
    GLint type = GL_FLOAT;
    GLint normalized = GL_FALSE;
    void* pointer = nullptr;
};

AttributeState captureAttribute(GLuint index) {
    AttributeState state;
    glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &state.enabled);
    glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &state.buffer);
    glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_SIZE, &state.size);
    glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &state.stride);
    glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_TYPE, &state.type);
    glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &state.normalized);
    glGetVertexAttribPointerv(index, GL_VERTEX_ATTRIB_ARRAY_POINTER, &state.pointer);
    return state;
}

void restoreAttribute(GLuint index, AttributeState const& state) {
    glBindBuffer(GL_ARRAY_BUFFER, state.buffer);
    glVertexAttribPointer(index, state.size, state.type,
        static_cast<GLboolean>(state.normalized), state.stride, state.pointer);
    if (state.enabled == GL_TRUE) glEnableVertexAttribArray(index);
    else glDisableVertexAttribArray(index);
}

} // namespace

namespace bv::render {

bool DepthProxyRenderer::initialize() {
    if (m_program && m_vbo && m_depthStencilTexture && m_colorTexture && m_framebuffer) return true;

    std::array<std::string_view, 1> vertex{kVertex};
    std::array<std::string_view, 1> fragment{kFragment};
    m_program = compileShaderProgram("2D alpha-aware depth proxy", vertex, fragment);
    if (!m_program) return false;
    m_spriteUniform = glGetUniformLocation(m_program, "u_sprite");
    if (m_spriteUniform < 0) { destroy(); return false; }

    glGenBuffers(1, &m_vbo);
    glGenTextures(1, &m_depthStencilTexture);
    glGenTextures(1, &m_colorTexture);
    glGenFramebuffers(1, &m_framebuffer);
    if (!m_vbo || !m_depthStencilTexture || !m_colorTexture || !m_framebuffer) {
        destroy();
        return false;
    }

    glBindTexture(GL_TEXTURE_2D, m_colorTexture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, m_depthStencilTexture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return glGetError() == GL_NO_ERROR;
}

bool DepthProxyRenderer::resize(GLsizei width, GLsizei height) {
    if (width == m_width && height == m_height) return true;

#if defined(GEODE_IS_ANDROID)
    if (m_sharedDepthTextureActive) {
        m_sharedDepthTexture.reset();
        m_sharedDepthTextureActive = false;
        m_colorTexture = 0;
    }
    if (m_colorTexture) glDeleteTextures(1, &m_colorTexture);
    m_colorTexture = 0;
    auto const display = eglGetCurrentDisplay();
    if (display != EGL_NO_DISPLAY &&
        m_sharedDepthTexture.createRgba8(display, static_cast<uint32_t>(width), static_cast<uint32_t>(height))) {
        m_colorTexture = m_sharedDepthTexture.texture();
        m_sharedDepthTextureActive = true;
    } else {
        glGenTextures(1, &m_colorTexture);
        if (!m_colorTexture) return false;
        glBindTexture(GL_TEXTURE_2D, m_colorTexture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0,
            GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    }
#else
    glBindTexture(GL_TEXTURE_2D, m_colorTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0,
        GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
#endif
    if (glGetError() != GL_NO_ERROR) return false;

    glBindTexture(GL_TEXTURE_2D, m_depthStencilTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, width, height, 0,
        GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, nullptr);
    if (glGetError() != GL_NO_ERROR) return false;

    glBindFramebuffer(GL_FRAMEBUFFER, m_framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
        GL_TEXTURE_2D, m_colorTexture, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
        GL_TEXTURE_2D, m_depthStencilTexture, 0);
#if defined(GEODE_IS_ANDROID64)
    using DrawBuffersFn = void (GL_APIENTRYP)(GLsizei, const GLenum*);
    auto drawBuffersFn = reinterpret_cast<DrawBuffersFn>(eglGetProcAddress("glDrawBuffers"));
    if (!drawBuffersFn) drawBuffersFn = reinterpret_cast<DrawBuffersFn>(eglGetProcAddress("glDrawBuffersEXT"));
    GLenum drawBuffers[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
    bool asrDepthReady = false;
    auto const* extensions = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    if (extensions && std::strstr(extensions, "GL_EXT_color_buffer_float")) {
        if (m_asrDepthImage.valid()) m_asrDepthImage.reset();
        if (m_asrDepthTexture) glDeleteTextures(1, &m_asrDepthTexture);
        m_asrDepthTexture = 0;
        glGenTextures(1, &m_asrDepthTexture);
        glBindTexture(GL_TEXTURE_2D, m_asrDepthTexture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, width, height, 0, GL_RED, GL_FLOAT, nullptr);
        if (glGetError() == GL_NO_ERROR && m_asrDepthTexture && drawBuffersFn) {
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1,
                GL_TEXTURE_2D, m_asrDepthTexture, 0);
            drawBuffersFn(2, drawBuffers);
            asrDepthReady = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        }
        if (!asrDepthReady) {
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, 0, 0);
            drawBuffersFn(1, drawBuffers);
            if (m_asrDepthTexture) glDeleteTextures(1, &m_asrDepthTexture);
            m_asrDepthTexture = 0;
        }
    }
#endif
    auto const status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        log::warn("[Depth proxy] D24S8 framebuffer unavailable ({:#x})", status);
        return false;
    }
    m_width = width;
    m_height = height;
#if defined(GEODE_IS_ANDROID64)
    if (m_asrDepthTexture) {
        auto const display = eglGetCurrentDisplay();
        if (display != EGL_NO_DISPLAY && !m_asrDepthImage.createFromGlTexture(display, m_asrDepthTexture)) {
            log::warn("[Arm ASR] R32F depth EGLImage export unavailable; Vulkan dispatch will stay disabled");
        }
    }
#endif
    return true;
}

bool DepthProxyRenderer::render(
    DepthProxyHistory const& history, GLsizei width, GLsizei height
) {
    m_valid = false;
    if (width <= 0 || height <= 0) return false;

    std::vector<DepthProxyHistory::GpuVertex> vertices;
    std::vector<DepthProxyHistory::DrawSpan> spans;
    bool const hasGeometry = history.appendGpuData(vertices, spans);

    GlStateGuard state;
    gl::clearErrors();
    if (!initialize()) return false;

    constexpr GLuint kDepthAttribute = 4;
    constexpr GLuint kAlphaAttribute = 5;
    auto const previousDepth = captureAttribute(kDepthAttribute);
    auto const previousAlpha = captureAttribute(kAlphaAttribute);

    if (!resize(width, height)) {
        restoreAttribute(kDepthAttribute, previousDepth);
        restoreAttribute(kAlphaAttribute, previousAlpha);
        return false;
    }

    glBindFramebuffer(GL_FRAMEBUFFER, m_framebuffer);
    glViewport(0, 0, width, height);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    std::array<GLfloat, 4> previousColorClear{};
    glGetFloatv(GL_COLOR_CLEAR_VALUE, previousColorClear.data());
    // Packed far depth (0xFFFFFF) and zero reactive alpha for empty pixels.
    glClearColor(1.f, 1.f, 1.f, 0.f);
    GLfloat previousDepthClear = 1.f;
    glGetFloatv(GL_DEPTH_CLEAR_VALUE, &previousDepthClear);
    glClearDepthf(1.f);
    glStencilMask(~0u);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    glClearDepthf(previousDepthClear);
    glClearColor(previousColorClear[0], previousColorClear[1],
        previousColorClear[2], previousColorClear[3]);

    // A scene with no textured sprites still has a valid far-depth input.
    // Preserve the cleared depth buffer so SGSR2 can run with zero motion
    // instead of falling back solely because the sprite list is empty.
    if (!hasGeometry) {
        m_valid = glGetError() == GL_NO_ERROR;
        if (m_valid) log::info("[Depth proxy] Empty scene captured as far-depth fallback");
        return m_valid;
    }

    glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
    glBufferData(GL_ARRAY_BUFFER,
        static_cast<GLsizeiptr>(vertices.size() * sizeof(vertices[0])),
        vertices.data(), GL_STREAM_DRAW);
    glUseProgram(m_program);
    glUniform1i(m_spriteUniform, 0);

    constexpr GLsizei stride = sizeof(DepthProxyHistory::GpuVertex);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, stride,
        reinterpret_cast<void*>(offsetof(DepthProxyHistory::GpuVertex, x)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride,
        reinterpret_cast<void*>(offsetof(DepthProxyHistory::GpuVertex, u)));
    glEnableVertexAttribArray(kDepthAttribute);
    glVertexAttribPointer(kDepthAttribute, 1, GL_FLOAT, GL_FALSE, stride,
        reinterpret_cast<void*>(offsetof(DepthProxyHistory::GpuVertex, depth)));
    glEnableVertexAttribArray(kAlphaAttribute);
    glVertexAttribPointer(kAlphaAttribute, 1, GL_FLOAT, GL_FALSE, stride,
        reinterpret_cast<void*>(offsetof(DepthProxyHistory::GpuVertex, alpha)));

    glActiveTexture(GL_TEXTURE0);
    for (auto const& span : spans) {
        glBindTexture(GL_TEXTURE_2D, span.texture);
        glDrawArrays(GL_TRIANGLES, span.first, span.count);
    }

    restoreAttribute(kDepthAttribute, previousDepth);
    restoreAttribute(kAlphaAttribute, previousAlpha);
    m_valid = glGetError() == GL_NO_ERROR;
#if defined(GEODE_IS_ANDROID64)
    if (m_valid && m_asrDepthTexture && !m_asrDepthImage.valid()) {
        auto const display = eglGetCurrentDisplay();
        if (display != EGL_NO_DISPLAY)
            (void)m_asrDepthImage.createFromGlTexture(display, m_asrDepthTexture);
    }
#endif
    return m_valid;
}

void DepthProxyRenderer::reset() { destroy(); }

void DepthProxyRenderer::destroy() {
    if (m_program) glDeleteProgram(m_program);
    if (m_vbo) glDeleteBuffers(1, &m_vbo);
    if (m_depthStencilTexture) glDeleteTextures(1, &m_depthStencilTexture);
#if defined(GEODE_IS_ANDROID)
    m_asrDepthImage.reset();
#endif
    if (m_asrDepthTexture) glDeleteTextures(1, &m_asrDepthTexture);
#if defined(GEODE_IS_ANDROID)
    if (m_sharedDepthTextureActive) {
        m_sharedDepthTexture.reset();
        m_sharedDepthTextureActive = false;
    } else
#endif
    if (m_colorTexture) glDeleteTextures(1, &m_colorTexture);
    if (m_framebuffer) glDeleteFramebuffers(1, &m_framebuffer);
    m_program = m_vbo = m_depthStencilTexture = m_colorTexture = m_framebuffer = 0;
    m_asrDepthTexture = 0;
    m_spriteUniform = -1;
    m_width = m_height = 0;
    m_valid = false;
}

} // namespace bv::render
