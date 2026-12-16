#pragma once

#include <Geode/cocos/platform/CCGL.h>
#include <array>
#include <vector>

namespace cocos2d { class CCSprite; }

namespace bv::render {

// Prefer engine-derived clip-space Z when the captured scene contains meaningful Z variation.
// Fall back to painter order for flat 2D scenes whose sprites share one depth plane.
class DepthProxyHistory final {
public:
    struct GpuVertex {
        float x = 0.f, y = 0.f;
        float u = 0.f, v = 0.f;
        float alpha = 1.f;
        float depth = 1.f;
    };
    struct DrawSpan {
        GLuint texture = 0;
        GLsizei first = 0;
        GLsizei count = 0;
    };

    void beginFrame();
    void recordScreen(cocos2d::CCSprite* sprite, float const* modelViewProjection);
    bool appendGpuData(std::vector<GpuVertex>& vertices, std::vector<DrawSpan>& spans,
        bool& usesGeometricDepth) const;
    bool empty() const { return m_quads.empty(); }

private:
    struct Quad {
        GLuint texture = 0;
        std::array<GpuVertex, 4> corners{};
    };
    std::vector<Quad> m_quads;
};

} // namespace bv::render
