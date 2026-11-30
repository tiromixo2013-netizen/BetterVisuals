#pragma once

#include <Geode/cocos/platform/CCGL.h>

namespace bv::render {

// SGSR2 depth-input texture plumbing. The cleared plane is NOT scene depth.
class Sgsr2DepthSidecar final {
public:
    Sgsr2DepthSidecar() = default;
    Sgsr2DepthSidecar(Sgsr2DepthSidecar const&) = delete;
    Sgsr2DepthSidecar& operator=(Sgsr2DepthSidecar const&) = delete;

    bool prepare(GLsizei width, GLsizei height);
    GLuint texture() const { return m_depthTexture; }
    bool allocated() const { return m_allocated; }
    bool sceneDepthValid() const { return false; }
    void reset();

private:
    bool initialize();
    bool resize(GLsizei width, GLsizei height);
    void destroy();

    GLuint m_depthTexture = 0;
    GLuint m_colorTexture = 0;
    GLuint m_framebuffer = 0;
    GLsizei m_width = 0;
    GLsizei m_height = 0;
    bool m_allocated = false;
};

} // namespace bv::render
