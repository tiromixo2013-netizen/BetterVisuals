#include "MotionVectorHistory.hpp"

#include <algorithm>
#include <array>
#include <cmath>

void MotionVectorHistory::beginFrame() {
    ++m_frame;
    m_drawSequence = 0;
    m_orderedNodes.clear();
}

MotionVectorHistory::Transform MotionVectorHistory::capture(cocos2d::CCSprite* sprite) {
    auto const world = sprite->nodeToWorldTransform();
    auto const size = sprite->getContentSize();
    auto const quad = sprite->getQuad();

    // Keep the engine's actual per-vertex Z and draw-order metadata. Z-order
    // is only a 2D ordering hint; it is not physical/geometric scene depth.
    float const vertexZ = (quad.bl.vertices.z + quad.br.vertices.z +
        quad.tl.vertices.z + quad.tr.vertices.z) * 0.25f;
    bool const quadHasArea =
        (quad.bl.vertices.x != quad.br.vertices.x || quad.bl.vertices.y != quad.br.vertices.y) &&
        (quad.bl.vertices.x != quad.tl.vertices.x || quad.bl.vertices.y != quad.tl.vertices.y);

    return {
        world.a, world.b, world.c, world.d, world.tx, world.ty,
        size.width, size.height, vertexZ, sprite->getZOrder(), quadHasArea
    };
}

std::array<MotionVectorHistory::Point, 4>
MotionVectorHistory::corners(Transform const& t) {
    if (t.projected) return t.projectedCorners;

    // Cocos2d affine convention:
    // x' = a*x + c*y + tx; y' = b*x + d*y + ty.
    std::array<Point, 4> result{};
    constexpr std::array<Point, 4> local{{
        {0.f, 0.f}, {1.f, 0.f}, {0.f, 1.f}, {1.f, 1.f}
    }};
    for (std::size_t i = 0; i < local.size(); ++i) {
        float const x = local[i].x * t.width;
        float const y = local[i].y * t.height;
        result[i] = {
            t.a * x + t.c * y + t.tx,
            t.b * x + t.d * y + t.ty
        };
    }
    return result;
}

void MotionVectorHistory::record(cocos2d::CCSprite* sprite) {
    if (!sprite || m_frame == 0) return;

    auto const current = capture(sprite);
    auto& entry = m_entries[sprite];
    if (entry.lastSeenFrame == m_frame) return;
    m_orderedNodes.push_back(sprite);

    bool const consecutive = entry.lastSeenFrame + 1 == m_frame;
    entry.previous = consecutive ? entry.current : current;
    entry.current = current;
    entry.valid = consecutive && current.visible && entry.previous.visible;
    entry.lastSeenFrame = m_frame;
    entry.drawOrder = ++m_drawSequence;
}


void MotionVectorHistory::recordScreen(cocos2d::CCSprite* sprite, float const* mvp) {
    // Batch nodes expose descendants that may be present in the atlas list but
    // explicitly hidden. Do not create temporal history for non-rendered sprites.
    if (!sprite || !sprite->isVisible() || !mvp || m_frame == 0) return;
    // Batched sprites are submitted from CCTextureAtlas, not directly from
    // CCSprite::m_sQuad. Read the exact atlas slot consumed by the batch draw.
    // Standalone sprites have no atlas and continue to use their own quad.
    auto quad = sprite->getQuad();
    if (auto* atlas = sprite->getTextureAtlas()) {
        auto const atlasIndex = sprite->getAtlasIndex();
        auto* atlasQuads = atlas->getQuads();
        if (!atlasQuads || atlasIndex >= atlas->getTotalQuads()) return;
        quad = atlasQuads[atlasIndex];
    }
    std::array<cocos2d::ccVertex3F, 4> const vertices{{
        quad.bl.vertices, quad.br.vertices, quad.tl.vertices, quad.tr.vertices
    }};
    Transform current{};
    current.vertexZ = (vertices[0].z + vertices[1].z + vertices[2].z + vertices[3].z) * 0.25f;
    current.zOrder = sprite->getZOrder();
    current.visible = (vertices[0].x != vertices[1].x || vertices[0].y != vertices[1].y) &&
        (vertices[0].x != vertices[2].x || vertices[0].y != vertices[2].y);
    current.projected = true;
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        auto const& v = vertices[i];
        float const x = v.x * mvp[0] + v.y * mvp[4] + v.z * mvp[8] + mvp[12];
        float const y = v.x * mvp[1] + v.y * mvp[5] + v.z * mvp[9] + mvp[13];
        float const w = v.x * mvp[3] + v.y * mvp[7] + v.z * mvp[11] + mvp[15];
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(w) || w <= 1e-6f) {
            current.visible = false;
            break;
        }
        current.projectedCorners[i] = {x / w, y / w};
        if (!std::isfinite(current.projectedCorners[i].x) ||
            !std::isfinite(current.projectedCorners[i].y)) {
            current.visible = false;
            break;
        }
    }
    auto& entry = m_entries[sprite];
    if (entry.lastSeenFrame == m_frame) return;
    m_orderedNodes.push_back(sprite);
    bool const consecutive = entry.lastSeenFrame + 1 == m_frame;
    entry.previous = consecutive ? entry.current : current;
    entry.current = current;
    entry.valid = consecutive && current.visible && entry.previous.visible && entry.previous.projected;
    entry.lastSeenFrame = m_frame;
    entry.drawOrder = ++m_drawSequence;
}

void MotionVectorHistory::endFrame() {
    // Drop sprites not submitted this frame, preventing stale pointer history
    // and invalid motion after an object disappears or is detached.
    for (auto it = m_entries.begin(); it != m_entries.end();) {
        if (it->second.lastSeenFrame != m_frame) it = m_entries.erase(it);
        else ++it;
    }

    // No depth normalization pass: zOrder is draw ordering, not geometric depth.
    // Keep endFrame to one pruning pass instead of a second O(N) walk.

}

void MotionVectorHistory::erase(cocos2d::CCNode* node) {
    m_entries.erase(node);
    auto const it = std::find(m_orderedNodes.begin(), m_orderedNodes.end(), node);
    if (it != m_orderedNodes.end()) m_orderedNodes.erase(it);
}

bool MotionVectorHistory::getSample(cocos2d::CCNode const* node, Sample& out) const {
    auto const it = m_entries.find(node);
    if (it == m_entries.end()) return false;

    auto const& entry = it->second;
    out.valid = entry.valid;
    out.visible = entry.current.visible;
    out.previousCorners = corners(entry.previous);
    out.currentCorners = corners(entry.current);
    out.motionVectorsNdc = {};
    out.confidence = 0.f;
    out.maxMotionNdc = 0.f;
    out.reactive = true;
    if (entry.valid) {
        float maxMotionSquared = 0.f;
        for (std::size_t i = 0; i < out.motionVectorsNdc.size(); ++i) {
            auto const dx = out.currentCorners[i].x - out.previousCorners[i].x;
            auto const dy = out.currentCorners[i].y - out.previousCorners[i].y;
            out.motionVectorsNdc[i] = {dx, dy};
            maxMotionSquared = std::max(maxMotionSquared, dx * dx + dy * dy);
        }
        out.maxMotionNdc = std::sqrt(maxMotionSquared);
        // Conservative proxy confidence: this stream covers sprite quads, not every
        // possible Cocos draw primitive. Large discontinuities reduce temporal trust.
        out.confidence = out.maxMotionNdc > 1.0f ? 0.15f :
            (out.maxMotionNdc > 0.5f ? 0.35f : 0.65f);
        out.reactive = out.maxMotionNdc > 0.5f;
    }
    out.previousVertexZ = entry.previous.vertexZ;
    out.currentVertexZ = entry.current.vertexZ;
    out.zOrder = entry.current.zOrder;

    // zOrder is not physical depth; keep this field neutral.
    out.pseudoDepth = 0.5f;
    return true;
}

std::size_t MotionVectorHistory::writeGpuVertices(GpuVertex* out, std::size_t capacity) const {
    if (!out || capacity == 0) return 0;
    std::size_t written = 0;
    // Emit in the exact order sprites were first submitted this frame.
    // m_orderedNodes retains capacity across frames and avoids a temporary
    // pointer vector plus O(N log N) sorting on every SGSR2 frame.
    constexpr std::array<std::size_t, 6> indices{{0, 1, 2, 1, 3, 2}};
    for (auto const* node : m_orderedNodes) {
        auto const found = m_entries.find(node);
        if (found == m_entries.end()) continue;
        auto const& entry = found->second;
        if (!entry.valid || !entry.current.visible || !entry.current.projected || !entry.previous.projected) continue;
        auto const current = corners(entry.current);
        auto const previous = corners(entry.previous);
        float maxMotionSquared = 0.f;
        bool finiteQuad = true;
        for (std::size_t i = 0; i < current.size(); ++i) {
            auto const dx = current[i].x - previous[i].x;
            auto const dy = current[i].y - previous[i].y;
            finiteQuad = finiteQuad && std::isfinite(current[i].x) &&
                std::isfinite(current[i].y) && std::isfinite(dx) && std::isfinite(dy);
            maxMotionSquared = std::max(maxMotionSquared, dx * dx + dy * dy);
        }
        if (!finiteQuad) continue;
        float const maxMotion = std::sqrt(maxMotionSquared);
        // This is a sprite-only approximation. Never advertise it as perfect
        // per-pixel motion: confidence is intentionally below 1.0.
        float const confidence = maxMotion > 1.0f ? 0.15f :
            (maxMotion > 0.5f ? 0.35f : 0.65f);
        if (written + indices.size() > capacity) return written;
        for (auto index : indices) {
            auto const& position = current[index];
            auto const& before = previous[index];
            auto const dx = position.x - before.x;
            auto const dy = position.y - before.y;
            out[written++] = {position.x, position.y, dx, dy, confidence};
        }
    }
    return written;
}

void MotionVectorHistory::appendGpuVertices(std::vector<GpuVertex>& out) const {
    // Compatibility path for non-persistent upload buffers.
    constexpr std::array<std::size_t, 6> indices{{0, 1, 2, 1, 3, 2}};
    for (auto const* node : m_orderedNodes) {
        auto const found = m_entries.find(node);
        if (found == m_entries.end()) continue;
        auto const& entry = found->second;
        if (!entry.valid || !entry.current.visible || !entry.current.projected || !entry.previous.projected) continue;
        auto const current = corners(entry.current);
        auto const previous = corners(entry.previous);
        float maxMotionSquared = 0.f;
        bool finiteQuad = true;
        for (std::size_t i = 0; i < current.size(); ++i) {
            auto const dx = current[i].x - previous[i].x;
            auto const dy = current[i].y - previous[i].y;
            finiteQuad = finiteQuad && std::isfinite(current[i].x) &&
                std::isfinite(current[i].y) && std::isfinite(dx) && std::isfinite(dy);
            maxMotionSquared = std::max(maxMotionSquared, dx * dx + dy * dy);
        }
        if (!finiteQuad) continue;
        float const maxMotion = std::sqrt(maxMotionSquared);
        float const confidence = maxMotion > 1.0f ? 0.15f :
            (maxMotion > 0.5f ? 0.35f : 0.65f);
        for (auto index : indices) {
            auto const& position = current[index];
            auto const& before = previous[index];
            auto const dx = position.x - before.x;
            auto const dy = position.y - before.y;
            out.push_back({position.x, position.y, dx, dy, confidence});
        }
    }
}
