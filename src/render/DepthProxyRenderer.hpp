#pragma once

#include "DepthProxyHistory.hpp"
#if defined(GEODE_IS_ANDROID)
#include "AngleSharedResourceBridge.hpp"
#endif

#include <Geode/cocos/platform/CCGL.h>
#include <vector>

namespace bv::render {

// Alpha-tested painter-order depth texture for 2D scenes.
// This is an estimated 2D depth proxy, not engine geometric depth.
class DepthProxyRenderer final {
public:
    DepthProxyRenderer() = default;
    DepthProxyRenderer(DepthProxyRenderer const&) = delete;
    DepthProxyRenderer& operator=(DepthProxyRenderer const&) = delete;

    bool render(DepthProxyHistory const& history, GLsizei width, GLsizei height);
    GLuint depthStencilTexture() const { return m_depthStencilTexture; }
    // Shared RGBA8 texture: RGB stores the exact 24-bit painter-depth proxy; A stores reactivity.
    GLuint depthTexture() const { return m_colorTexture; }
    // R32F depth plane for Vulkan ASR; this remains a 2D painter-depth proxy,
    // not camera-space geometric depth, and must not be used as such.
    GLuint asrDepthTexture() const { return m_asrDepthTexture; }
    #if defined(GEODE_IS_ANDROID)
    EGLImageKHR asrDepthEglImage() const { return m_asrDepthImage.eglImage(); }
    #endif
    GLuint reactiveTexture() const { return m_colorTexture; }
    bool valid() const { return m_valid; }
    bool isGeometricDepth() const { return false; }
    void reset();

private:
    bool initialize();
    bool resize(GLsizei width, GLsizei height);
    void destroy();

    GLuint m_program = 0;
    GLuint m_vbo = 0;
    GLuint m_depthStencilTexture = 0;
    GLuint m_colorTexture = 0;
    GLuint m_asrDepthTexture = 0;
#if defined(GEODE_IS_ANDROID)
    AngleSharedResourceBridge m_asrDepthImage;
#endif
#if defined(GEODE_IS_ANDROID)
    AngleSharedResourceBridge m_sharedDepthTexture;
    bool m_sharedDepthTextureActive = false;
#endif
    GLuint m_framebuffer = 0;
    GLint m_spriteUniform = -1;
    GLsizei m_width = 0;
    GLsizei m_height = 0;
    bool m_valid = false;
};

} // namespace bv::render
