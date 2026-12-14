#include "MotionVectorSidecar.hpp"

#include "Gl.hpp"
#include "GlStateGuard.hpp"
#include "ShaderProgram.hpp"

#include <Geode/Geode.hpp>
#include <array>
#include <cstddef>

using namespace geode::prelude;

namespace {

constexpr char kVertex[] = R"glsl(
attribute vec2 a_position;
attribute vec2 a_motion;
attribute float a_confidence;
varying vec2 v_motion;
varying float v_confidence;
void main() {
    gl_Position = vec4(a_position, 0.0, 1.0);
    v_motion = a_motion;
    v_confidence = a_confidence;
}
)glsl";

constexpr char kFragment[] = R"glsl(
precision highp float;
varying vec2 v_motion;
varying float v_confidence;
void main() {
    // RG stores signed current-minus-previous NDC motion in float precision.
    // B is reserved (zero); A is validity/confidence.
    gl_FragColor = vec4(v_motion, 0.0, clamp(v_confidence, 0.0, 1.0));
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

class VertexAttributeStateGuard final {
public:
    explicit VertexAttributeStateGuard(std::array<GLuint, 3> indices) : m_indices(indices) {
        for (std::size_t i = 0; i < m_indices.size(); ++i)
            m_states[i] = captureAttribute(m_indices[i]);
    }
    ~VertexAttributeStateGuard() {
        for (std::size_t i = 0; i < m_indices.size(); ++i)
            restoreAttribute(m_indices[i], m_states[i]);
    }
    VertexAttributeStateGuard(VertexAttributeStateGuard const&) = delete;
    VertexAttributeStateGuard& operator=(VertexAttributeStateGuard const&) = delete;
private:
    std::array<GLuint, 3> m_indices{};
    std::array<AttributeState, 3> m_states{};
};

} // namespace

namespace bv::render {

bool MotionVectorSidecar::initialize() {
    if (m_program && m_stream.ready() && m_texture && m_framebuffer) return true;
    std::array<std::string_view, 1> vertex{kVertex};
    std::array<std::string_view, 1> fragment{kFragment};
    m_program = compileShaderProgram("motion vector sidecar", vertex, fragment);
    if (!m_program) return false;

    m_positionLocation = glGetAttribLocation(m_program, "a_position");
    m_motionLocation = glGetAttribLocation(m_program, "a_motion");
    m_confidenceLocation = glGetAttribLocation(m_program, "a_confidence");
    if (m_positionLocation < 0 || m_motionLocation < 0 || m_confidenceLocation < 0) {
        destroy();
        return false;
    }
    glGenTextures(1, &m_texture);
    glGenFramebuffers(1, &m_framebuffer);
    if (!m_texture || !m_framebuffer || !m_stream.initialize(131072)) {
        destroy();
        return false;
    }
    gl::configureTexture(m_texture);
    m_vertices.reserve(65536);
    return true;
}

bool MotionVectorSidecar::resize(GLsizei width, GLsizei height) {
    if (width == m_width && height == m_height) return true;
#if defined(GEODE_IS_ANDROID64)
    m_exportedTexture.reset();
#endif
#if defined(GEODE_IS_ANDROID)
    if (m_sharedTextureActive) {
        m_sharedTexture.reset();
        m_sharedTextureActive = false;
        m_texture = 0;
    }
    if (m_texture) glDeleteTextures(1, &m_texture);
    m_texture = 0;
    auto const display = eglGetCurrentDisplay();
    if (display != EGL_NO_DISPLAY &&
        m_sharedTexture.createRgba16f(display, static_cast<uint32_t>(width), static_cast<uint32_t>(height))) {
        m_texture = m_sharedTexture.texture();
        m_sharedTextureActive = true;
    } else {
        glGenTextures(1, &m_texture);
        if (!m_texture) return false;
        gl::configureTexture(m_texture);
        glBindTexture(GL_TEXTURE_2D, m_texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, width, height, 0,
            GL_RGBA, GL_HALF_FLOAT, nullptr);
    }
#else
    glBindTexture(GL_TEXTURE_2D, m_texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, width, height, 0,
        GL_RGBA, GL_HALF_FLOAT, nullptr);
#endif
    if (glGetError() != GL_NO_ERROR) return false;
    glBindFramebuffer(GL_FRAMEBUFFER, m_framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_texture, 0);
    auto const status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        log::warn("Motion sidecar framebuffer unavailable ({:#x})", status);
        m_valid = false;
        return false;
    }
    m_width = width;
    m_height = height;
    return true;
}

bool MotionVectorSidecar::render(
    MotionVectorHistory const& history, GLsizei width, GLsizei height
) {
    m_valid = false;
    if (width <= 0 || height <= 0) return false;
    GlStateGuard state;
    gl::clearErrors();
    if (!initialize()) return false;

    if (!m_stream.beginFrame()) return false;

    auto* const mapped = static_cast<MotionVectorHistory::GpuVertex*>(m_stream.mappedData());
    std::size_t vertexCount = 0;
    auto const vertexCapacity =
        m_stream.capacityBytes() / sizeof(MotionVectorHistory::GpuVertex);
    // Keep the output count triangle-aligned. A hard capacity boundary must
    // never leave a partial triangle for glDrawArrays.
    auto const safeVertexCapacity = vertexCapacity - (vertexCapacity % 3u);
    if (mapped) {
        // Persistent path: write straight into the fenced mapped ring slot.
        vertexCount = history.writeGpuVertices(mapped, safeVertexCapacity);
    }
    else {
        // Portable path: reuse bounded vector storage and upload only complete
        // triangles, preventing oversized scenes from overrunning the ring.
        m_vertices.resize(safeVertexCapacity);
        vertexCount = history.writeGpuVertices(m_vertices.data(), safeVertexCapacity);
        m_vertices.resize(vertexCount);
    }

    auto const positionAttribute = static_cast<GLuint>(m_positionLocation);
    auto const motionAttribute = static_cast<GLuint>(m_motionLocation);
    auto const confidenceAttribute = static_cast<GLuint>(m_confidenceLocation);
    VertexAttributeStateGuard attributeState({
        positionAttribute, motionAttribute, confidenceAttribute
    });
    glBindFramebuffer(GL_FRAMEBUFFER, m_framebuffer);
    if (!resize(width, height)) return false;

    glViewport(0, 0, width, height);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0.f, 0.f, 0.f, 0.f);
    glClear(GL_COLOR_BUFFER_BIT);
    if (vertexCount == 0) {
        m_valid = glGetError() == GL_NO_ERROR;
        return m_valid;
    }
    if (!mapped) {
        auto const uploadBytes = vertexCount * sizeof(m_vertices[0]);
        if (!m_stream.upload(m_vertices.data(), uploadBytes)) return false;
    }

    glBindBuffer(GL_ARRAY_BUFFER, m_stream.currentBuffer());
    glUseProgram(m_program);

    constexpr GLsizei stride = sizeof(MotionVectorHistory::GpuVertex);
    glEnableVertexAttribArray(static_cast<GLuint>(m_positionLocation));
    glVertexAttribPointer(static_cast<GLuint>(m_positionLocation), 2, GL_FLOAT, GL_FALSE,
        stride, reinterpret_cast<void*>(offsetof(MotionVectorHistory::GpuVertex, positionX)));
    glEnableVertexAttribArray(static_cast<GLuint>(m_motionLocation));
    glVertexAttribPointer(static_cast<GLuint>(m_motionLocation), 2, GL_FLOAT, GL_FALSE,
        stride, reinterpret_cast<void*>(offsetof(MotionVectorHistory::GpuVertex, motionX)));
    glEnableVertexAttribArray(confidenceAttribute);
    glVertexAttribPointer(confidenceAttribute, 1, GL_FLOAT, GL_FALSE,
        stride, reinterpret_cast<void*>(offsetof(MotionVectorHistory::GpuVertex, confidence)));

    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(vertexCount));
    m_stream.endFrame();
    m_valid = glGetError() == GL_NO_ERROR;
    return m_valid;
}

#if defined(GEODE_IS_ANDROID64)
EGLImageKHR MotionVectorSidecar::asrEglImage() {
    if (!m_valid || !m_texture) return EGL_NO_IMAGE_KHR;
    if (m_sharedTextureActive) return m_sharedTexture.eglImage();
    if (!m_exportedTexture.valid()) {
        auto const display = eglGetCurrentDisplay();
        if (display == EGL_NO_DISPLAY ||
            !m_exportedTexture.createFromGlTexture(display, m_texture))
            return EGL_NO_IMAGE_KHR;
    }
    return m_exportedTexture.eglImage();
}
#endif

void MotionVectorSidecar::discardTransientOutput() {
    if (!m_valid || !m_framebuffer) return;
    GlStateGuard state;
    glBindFramebuffer(GL_FRAMEBUFFER, m_framebuffer);
    constexpr GLenum colorAttachment = GL_COLOR_ATTACHMENT0;
    bv::render::gl::discardFramebufferAttachment(GL_FRAMEBUFFER, colorAttachment);
    m_valid = false;
}

void MotionVectorSidecar::reset() { destroy(); }

void MotionVectorSidecar::abandonContext() {
    m_stream.abandonContext();
#if defined(GEODE_IS_ANDROID)
    if (m_sharedTextureActive) m_sharedTexture.abandonContext();
    m_sharedTextureActive = false;
#if defined(GEODE_IS_ANDROID64)
    m_exportedTexture.abandonContext();
#endif
#endif
    m_program = m_texture = m_framebuffer = 0;
    m_positionLocation = m_motionLocation = m_confidenceLocation = -1;
    m_width = m_height = 0;
    m_valid = false;
}

void MotionVectorSidecar::destroy() {
    if (m_program) glDeleteProgram(m_program);
    m_stream.reset();
    m_vertices.clear();
#if defined(GEODE_IS_ANDROID64)
    m_exportedTexture.reset();
#endif
#if defined(GEODE_IS_ANDROID)
    if (m_sharedTextureActive) {
        m_sharedTexture.reset();
        m_sharedTextureActive = false;
    } else
#endif
    if (m_texture) glDeleteTextures(1, &m_texture);
    if (m_framebuffer) glDeleteFramebuffers(1, &m_framebuffer);
    m_program = m_texture = m_framebuffer = 0;
    m_positionLocation = m_motionLocation = m_confidenceLocation = -1;
    m_width = m_height = 0;
    m_valid = false;
}

} // namespace bv::render
