#include "DepthProxyHistory.hpp"

#include <Geode/Geode.hpp>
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
        float const w = v.vertices.x * mvp[3] + v.vertices.y * mvp[7] +
            v.vertices.z * mvp[11] + mvp[15];
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(w) || w <= 1e-6f) return;
        result.corners[i] = {
            x / w, y / w, v.texCoords.u, v.texCoords.v,
            static_cast<float>(v.colors.a) / 255.f, 1.f
        };
    }
    m_quads.push_back(result);
}

bool DepthProxyHistory::appendGpuData(
    std::vector<GpuVertex>& vertices, std::vector<DrawSpan>& spans
) const {
    vertices.clear();
    spans.clear();
    if (m_quads.empty()) return false;

    constexpr std::array<std::size_t, 6> indices{{0, 1, 2, 1, 3, 2}};
    auto const count = static_cast<float>(m_quads.size());
    for (std::size_t i = 0; i < m_quads.size(); ++i) {
        auto const& quad = m_quads[i];
        // Later painter-order sprites are nearer. Alpha-tested texture coverage
        // means transparent texels do not occlude earlier sprites.
        float const depth = 0.95f - 0.90f *
            (static_cast<float>(i + 1) / (count + 1.f));
        bool newSpan = spans.empty() || spans.back().texture != quad.texture;
        if (newSpan) spans.push_back({quad.texture, static_cast<GLsizei>(vertices.size()), 0});
        for (auto index : indices) {
            auto vertex = quad.corners[index];
            vertex.depth = depth;
            vertices.push_back(vertex);
            ++spans.back().count;
        }
    }
    return !vertices.empty();
}

} // namespace bv::render
