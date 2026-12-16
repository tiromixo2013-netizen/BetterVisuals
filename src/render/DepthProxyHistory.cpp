#include "DepthProxyHistory.hpp"

#include <Geode/Geode.hpp>
#include <algorithm>
#include <array>
#include <cmath>

namespace bv::render {

void DepthProxyHistory::beginFrame() {
    m_quads.clear();
}

void DepthProxyHistory::recordScreen(cocos2d::CCSprite* sprite, float const* mvp) {
    if (!sprite || !sprite->isVisible() || !mvp) return;
    auto* texture = sprite->getTexture();
    if (!texture) return;

    auto quad = sprite->getQuad();
    if (auto* atlas = sprite->getTextureAtlas()) {
        auto const index = sprite->getAtlasIndex();
        auto* quads = atlas->getQuads();
        if (!quads || index >= atlas->getTotalQuads()) return;
        quad = quads[index];
    }

    std::array<cocos2d::ccV3F_C4B_T2F, 4> const source{{
        quad.bl, quad.br, quad.tl, quad.tr
    }};
    Quad result{};
    result.texture = texture->getName();
    if (!result.texture) return;

    for (std::size_t i = 0; i < source.size(); ++i) {
        auto const& v = source[i];
        float const x = v.vertices.x * mvp[0] + v.vertices.y * mvp[4] +
            v.vertices.z * mvp[8] + mvp[12];
        float const y = v.vertices.x * mvp[1] + v.vertices.y * mvp[5] +
            v.vertices.z * mvp[9] + mvp[13];
        float const z = v.vertices.x * mvp[2] + v.vertices.y * mvp[6] +
            v.vertices.z * mvp[10] + mvp[14];
        float const w = v.vertices.x * mvp[3] + v.vertices.y * mvp[7] +
            v.vertices.z * mvp[11] + mvp[15];
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) ||
            !std::isfinite(w) || w <= 1e-6f) return;
        // Convert OpenGL clip-space Z to window-depth [0, 1], matching gl_FragDepth.
        float const depth = std::clamp((z / w) * 0.5f + 0.5f, 0.f, 1.f);
        result.corners[i] = {
            x / w, y / w, v.texCoords.u, v.texCoords.v,
            static_cast<float>(v.colors.a) / 255.f, depth
        };
    }
    m_quads.push_back(result);
}

bool DepthProxyHistory::appendGpuData(
    std::vector<GpuVertex>& vertices, std::vector<DrawSpan>& spans,
    bool& usesGeometricDepth
) const {
    vertices.clear();
    spans.clear();
    usesGeometricDepth = false;
    if (m_quads.empty()) return false;

    // A flat 2D scene commonly places every sprite on the same Z plane.
    // Only call the input geometric when captured clip-space depth actually varies.
    float minDepth = 1.f;
    float maxDepth = 0.f;
    for (auto const& quad : m_quads) {
        for (auto const& vertex : quad.corners) {
            minDepth = std::min(minDepth, vertex.depth);
            maxDepth = std::max(maxDepth, vertex.depth);
        }
    }
    usesGeometricDepth = (maxDepth - minDepth) > 1e-5f;

    constexpr std::array<std::size_t, 6> indices{{0, 1, 2, 1, 3, 2}};
    auto const count = static_cast<float>(m_quads.size());
    for (std::size_t i = 0; i < m_quads.size(); ++i) {
        auto const& quad = m_quads[i];
        // Later painter-order sprites are nearer. Keep a tiny tie-break bias
        // when geometric Z exists; otherwise retain the full painter-order depth.
        float const order = static_cast<float>(i + 1) / (count + 1.f);
        float const painterDepth = 0.95f - 0.90f * order;
        float const orderBias = 1e-5f * (1.f - order);
        bool newSpan = spans.empty() || spans.back().texture != quad.texture;
        if (newSpan) spans.push_back({quad.texture, static_cast<GLsizei>(vertices.size()), 0});
        for (auto index : indices) {
            auto vertex = quad.corners[index];
            vertex.depth = usesGeometricDepth
                ? std::clamp(vertex.depth + orderBias, 0.f, 0.999999f)
                : painterDepth;
            vertices.push_back(vertex);
            ++spans.back().count;
        }
    }
    return !vertices.empty();
}

} // namespace bv::render
