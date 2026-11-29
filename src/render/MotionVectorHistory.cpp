#include "MotionVectorHistory.hpp"

#include <array>

void MotionVectorHistory::beginFrame() {
    ++m_frame;
}

MotionVectorHistory::Transform MotionVectorHistory::capture(cocos2d::CCSprite* sprite) {
    auto const world = sprite->nodeToWorldTransform();
    auto const size = sprite->getContentSize();
    return {
        world.a, world.b, world.c, world.d, world.tx, world.ty,
        size.width, size.height
    };
}

std::array<MotionVectorHistory::Point, 4>
MotionVectorHistory::corners(Transform const& t) {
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

    bool const consecutive = entry.lastSeenFrame + 1 == m_frame;
    entry.previous = consecutive ? entry.current : current;
    entry.current = current;
    entry.valid = consecutive;
    entry.lastSeenFrame = m_frame;
}

void MotionVectorHistory::endFrame() {
    // Keep only sprites visited in this frame; hidden/removed sprites cannot
    // leave stale pointer history that could be mistaken for a new object.
    for (auto it = m_entries.begin(); it != m_entries.end();) {
        if (it->second.lastSeenFrame != m_frame) it = m_entries.erase(it);
        else ++it;
    }
}

void MotionVectorHistory::erase(cocos2d::CCNode* node) {
    m_entries.erase(node);
}

bool MotionVectorHistory::getSample(cocos2d::CCNode const* node, Sample& out) const {
    auto const it = m_entries.find(node);
    if (it == m_entries.end()) return false;

    auto const& entry = it->second;
    out.valid = entry.valid;
    out.previousCorners = corners(entry.previous);
    out.currentCorners = corners(entry.current);
    return true;
}
