#include "DepthProxyRenderer.hpp"

#include "Gl.hpp"
#include "GlStateGuard.hpp"
#include "ShaderProgram.hpp"

#include <Geode/Geode.hpp>
#include <array>
#include <cstddef>
#include <string_view>

#ifdef __ANDROID__
#include <EGL/egl.h>
#endif

#ifndef GL_R32F
#define GL_R32F 0x822E
#endif
#ifndef GL_RED
#define GL_RED 0x1903
#endif
#ifndef GL_COLOR_ATTACHMENT1
#define GL_COLOR_ATTACHMENT1 0x8CE1
#endif
#ifndef GL_COLOR
#define GL_COLOR 0x1800
#endif
#ifndef GL_MAX_DRAW_BUFFERS
#define GL_MAX_DRAW_BUFFERS 0x8824
#endif
#ifndef GL_MAX_COLOR_ATTACHMENTS
#define GL_MAX_COLOR_ATTACHMENTS 0x8CDF
#endif

#ifdef __ANDROID__
namespace {
using DrawBuffersProc = void (GL_APIENTRYP)(GLsizei, const GLenum*);
using ClearBufferfvProc = void (GL_APIENTRYP)(GLenum, GLint, const GLfloat*);
DrawBuffersProc resolveDrawBuffers() {
    return reinterpret_cast<DrawBuffersProc>(eglGetProcAddress("glDrawBuffers"));
}
ClearBufferfvProc resolveClearBufferfv() {
    return reinterpret_cast<ClearBufferfvProc>(eglGetProcAddress("glClearBufferfv"));
}
}
#endif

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
layout(location = 1) out float outDepth;
void main() {
    float coverage = texture(u_sprite, v_uv).a * v_alpha;
    if (coverage <= 0.01) discard;
    float reactive = (coverage < 0.99) ? coverage : 0.0;
    outColor = vec4(reactive, 0.0, 0.0, 1.0);
    outDepth = clamp(v_depth, 0.0, 1.0);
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
    if (m_program && m_vbo && m_depthStencilTexture && m_colorTexture && m_fsrDepthTexture && m_framebuffer) return true;

    std::array<std::string_view, 1> vertex{kVertex};
    std::array<std::string_view, 1> fragment{kFragment};
    m_program = compileShaderProgram("2D alpha-aware depth proxy", vertex, fragment);
    if (!m_program) return false;
    m_spriteUniform = glGetUniformLocation(m_program, "u_sprite");
    if (m_spriteUniform < 0) { destroy(); return false; }

    glGenBuffers(1, &m_vbo);
    glGenTextures(1, &m_depthStencilTexture);
    glGenTextures(1, &m_colorTexture);
    glGenTextures(1, &m_fsrDepthTexture);
    glGenFramebuffers(1, &m_framebuffer);
    if (!m_vbo || !m_depthStencilTexture || !m_colorTexture || !m_fsrDepthTexture || !m_framebuffer) {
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

    glBindTexture(GL_TEXTURE_2D, m_colorTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0,
        GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    if (glGetError() != GL_NO_ERROR) return false;

    glBindTexture(GL_TEXTURE_2D, m_depthStencilTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, width, height, 0,
        GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, nullptr);
    if (glGetError() != GL_NO_ERROR) return false;

    bool fsrDepthAllocated = false;
#ifdef __ANDROID__
    auto const drawBuffersProc = resolveDrawBuffers();
    auto const clearBufferfvProc = resolveClearBufferfv();
    GLint maxDrawBuffers = 0;
    GLint maxColorAttachments = 0;
    while (glGetError() != GL_NO_ERROR) {}
    if (drawBuffersProc && clearBufferfvProc) {
        glGetIntegerv(GL_MAX_DRAW_BUFFERS, &maxDrawBuffers);
        glGetIntegerv(GL_MAX_COLOR_ATTACHMENTS, &maxColorAttachments);
    }
    auto const capabilityQueryError = glGetError();
    while (glGetError() != GL_NO_ERROR) {}
    bool const mrtSupported = capabilityQueryError == GL_NO_ERROR &&
        maxDrawBuffers >= 2 && maxColorAttachments >= 2;
    if (drawBuffersProc && clearBufferfvProc && mrtSupported) {
        glBindTexture(GL_TEXTURE_2D, m_fsrDepthTexture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, width, height, 0,
            GL_RED, GL_FLOAT, nullptr);
        fsrDepthAllocated = glGetError() == GL_NO_ERROR;
    }
#endif

    glBindFramebuffer(GL_FRAMEBUFFER, m_framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
        GL_TEXTURE_2D, m_colorTexture, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
        GL_TEXTURE_2D, m_depthStencilTexture, 0);
    GLenum drawBuffers[2] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
#ifdef __ANDROID__
    if (drawBuffersProc) {
        // Detach any stale R32F target before reallocating or falling back.
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1,
            GL_TEXTURE_2D, 0, 0);
        drawBuffersProc(1, drawBuffers);
    }
    if (fsrDepthAllocated && drawBuffersProc) {
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1,
            GL_TEXTURE_2D, m_fsrDepthTexture, 0);
        drawBuffersProc(2, drawBuffers);
    }
#endif
    auto status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    m_fsrDepthValid = fsrDepthAllocated && status == GL_FRAMEBUFFER_COMPLETE;
#ifdef __ANDROID__
    if (!m_fsrDepthValid && drawBuffersProc) {
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1,
            GL_TEXTURE_2D, 0, 0);
        drawBuffersProc(1, drawBuffers);
        status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    }
#endif
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        log::warn("[Depth proxy] D24S8 framebuffer unavailable ({:#x})", status);
        return false;
    }
    m_width = width;
    m_height = height;
    return true;
}

bool DepthProxyRenderer::render(
    DepthProxyHistory const& history, GLsizei width, GLsizei height
) {
    m_valid = false;
    m_isGeometricDepth = false;
    if (width <= 0 || height <= 0) return false;

    bool hasGeometricDepth = false;
    bool const hasGeometry = history.appendGpuData(m_vertices, m_spans, hasGeometricDepth);
    m_isGeometricDepth = hasGeometry && hasGeometricDepth;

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
    glClearColor(0.f, 0.f, 0.f, 0.f);
    GLfloat previousDepthClear = 1.f;
    glGetFloatv(GL_DEPTH_CLEAR_VALUE, &previousDepthClear);
    glClearDepthf(1.f);
    glStencilMask(~0u);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
#ifdef __ANDROID__
    if (m_fsrDepthValid) {
        constexpr GLfloat farDepth = 1.f;
        if (auto const clearBufferfvProc = resolveClearBufferfv())
            clearBufferfvProc(GL_COLOR, 1, &farDepth);
        else
            m_fsrDepthValid = false;
    }
#endif
    glClearDepthf(previousDepthClear);

    // A scene with no textured sprites still has a valid far-depth input.
    // Preserve the cleared depth buffer so SGSR2 can run with zero motion
    // instead of falling back solely because the sprite list is empty.
    if (!hasGeometry) {
        m_valid = glGetError() == GL_NO_ERROR;
        if (m_valid) log::info("[Depth proxy] Empty scene captured as far-depth fallback");
        return m_valid;
    }

    glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
    auto const uploadBytes = static_cast<GLsizeiptr>(m_vertices.size() * sizeof(m_vertices[0]));
    // Allocate or grow VBO storage only when required; upload current frame data in-place.
    if (uploadBytes > m_vboCapacityBytes) {
        auto const grownCapacity = std::max<GLsizeiptr>(uploadBytes, m_vboCapacityBytes * 2);
        glBufferData(GL_ARRAY_BUFFER, grownCapacity, nullptr, GL_STREAM_DRAW);
        m_vboCapacityBytes = grownCapacity;
    }
    glBufferSubData(GL_ARRAY_BUFFER, 0, uploadBytes, m_vertices.data());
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
    for (auto const& span : m_spans) {
        glBindTexture(GL_TEXTURE_2D, span.texture);
        glDrawArrays(GL_TRIANGLES, span.first, span.count);
    }

    restoreAttribute(kDepthAttribute, previousDepth);
    restoreAttribute(kAlphaAttribute, previousAlpha);
    m_valid = glGetError() == GL_NO_ERROR;
    return m_valid;
}

void DepthProxyRenderer::reset() { destroy(); }

void DepthProxyRenderer::destroy() {
    if (m_program) glDeleteProgram(m_program);
    if (m_vbo) glDeleteBuffers(1, &m_vbo);
    if (m_depthStencilTexture) glDeleteTextures(1, &m_depthStencilTexture);
    if (m_colorTexture) glDeleteTextures(1, &m_colorTexture);
    if (m_fsrDepthTexture) glDeleteTextures(1, &m_fsrDepthTexture);
    if (m_framebuffer) glDeleteFramebuffers(1, &m_framebuffer);
    m_program = m_vbo = m_depthStencilTexture = m_colorTexture = m_fsrDepthTexture = m_framebuffer = 0;
    m_spriteUniform = -1;
    m_width = m_height = 0;
    m_valid = false;
    m_isGeometricDepth = false;
    m_fsrDepthValid = false;
    m_vertices.clear();
    m_spans.clear();
    m_vboCapacityBytes = 0;
}

} // namespace bv::render
