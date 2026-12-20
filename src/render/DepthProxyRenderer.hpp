#pragma once

#include "DepthProxyHistory.hpp"

#include <Geode/cocos/platform/CCGL.h>
#include <vector>

namespace bv::render {

// Alpha-tested depth texture for 2D scenes. Uses captured engine clip-space Z
// when the scene has meaningful Z variation; otherwise falls back to draw order.
class DepthProxyRenderer final {
public:
    DepthProxyRenderer() = default;
    DepthProxyRenderer(DepthProxyRenderer const&) = delete;
    DepthProxyRenderer& operator=(DepthProxyRenderer const&) = delete;

    bool render(DepthProxyHistory const& history, GLsizei width, GLsizei height);
    GLuint depthStencilTexture() const { return m_depthStencilTexture; }
    // FSR2 requires a sampleable 32-bit floating-point depth input.
    GLuint fsrDepthTexture() const { return m_fsrDepthValid ? m_fsrDepthTexture : 0; }
    GLuint reactiveTexture() const { return m_colorTexture; }
    bool valid() const { return m_valid; }
    bool isGeometricDepth() const { return m_isGeometricDepth; }
    void reset();

private:
    bool initialize();
    bool resize(GLsizei width, GLsizei height);
    void destroy();

    GLuint m_program = 0;
    GLuint m_vbo = 0;
    GLuint m_depthStencilTexture = 0;
    GLuint m_colorTexture = 0;
    GLuint m_fsrDepthTexture = 0;
    GLuint m_framebuffer = 0;
    GLint m_spriteUniform = -1;
    GLsizei m_width = 0;
    GLsizei m_height = 0;
    bool m_valid = false;
    bool m_isGeometricDepth = false;
    bool m_fsrDepthValid = false;
    // Retain CPU staging capacity across frames.
    std::vector<DepthProxyHistory::GpuVertex> m_vertices;
    std::vector<DepthProxyHistory::DrawSpan> m_spans;
    GLsizeiptr m_vboCapacityBytes = 0;
};

} // namespace bv::render
