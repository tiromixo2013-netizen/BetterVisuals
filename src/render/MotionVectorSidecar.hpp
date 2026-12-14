#pragma once

#include "MotionVectorHistory.hpp"
#include "CpuLowOverheadInstanceBuffer.hpp"
#if defined(GEODE_IS_ANDROID)
#include "AngleSharedResourceBridge.hpp"
#endif

#include <Geode/cocos/platform/CCGL.h>
#include <vector>

namespace bv::render {

// Standalone GLES motion-vector sidecar. It does not alter the game's color pass.
class MotionVectorSidecar final {
public:
    MotionVectorSidecar() = default;
    MotionVectorSidecar(MotionVectorSidecar const&) = delete;
    MotionVectorSidecar& operator=(MotionVectorSidecar const&) = delete;

    bool render(MotionVectorHistory const& history, GLsizei width, GLsizei height);
    GLuint texture() const { return m_texture; }
#if defined(GEODE_IS_ANDROID64)
    EGLImageKHR asrEglImage();
#endif
    bool valid() const { return m_valid; }
    void discardTransientOutput();
    void reset();
    void abandonContext();

private:
    bool initialize();
    bool resize(GLsizei width, GLsizei height);
    void destroy();

    GLuint m_program = 0;
    CpuLowOverheadInstanceBuffer m_stream;
    std::vector<MotionVectorHistory::GpuVertex> m_vertices;
    GLuint m_texture = 0;
#if defined(GEODE_IS_ANDROID)
    AngleSharedResourceBridge m_sharedTexture;
    bool m_sharedTextureActive = false;
#if defined(GEODE_IS_ANDROID64)
    AngleSharedResourceBridge m_exportedTexture;
#endif
#endif
    GLuint m_framebuffer = 0;
    GLint m_positionLocation = -1;
    GLint m_motionLocation = -1;
    GLint m_confidenceLocation = -1;
    GLsizei m_width = 0;
    GLsizei m_height = 0;
    bool m_valid = false;
};

} // namespace bv::render
