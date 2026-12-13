#pragma once

#include <Geode/Geode.hpp>

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

class MotionVectorHistory {
public:
    MotionVectorHistory() {
        // Reserve the common visible-sprite range once, not during gameplay.
        m_entries.reserve(32768);
        m_orderedNodes.reserve(32768);
    }

    struct Point {
        float x = 0.f;
        float y = 0.f;
    };

    // GPU upload layout: clip-space position, current-minus-previous NDC motion,
    // and validity confidence. Deliberately contains no fabricated scene depth.
    struct GpuVertex {
        float positionX = 0.f;
        float positionY = 0.f;
        float motionX = 0.f;
        float motionY = 0.f;
        float confidence = 0.f;
    };

    struct Sample {
        std::array<Point, 4> previousCorners{};
        std::array<Point, 4> currentCorners{};
        // Per-corner screen-space displacement in NDC (current - previous).
        // CPU history only; this is not a GPU motion-vector attachment.
        std::array<Point, 4> motionVectorsNdc{};
        float previousVertexZ = 0.f;
        float currentVertexZ = 0.f;
        // Confidence is deliberately conservative: sprite-quad motion is an estimate,
        // not a full scene motion pass. Large jumps are marked reactive.
        float confidence = 0.f;
        float maxMotionNdc = 0.f;
        float pseudoDepth = 0.5f;
        int zOrder = 0;
        bool reactive = true;
        bool visible = false;
        bool valid = false;
    };

    void beginFrame();
    void record(cocos2d::CCSprite* sprite);
    void recordScreen(cocos2d::CCSprite* sprite, float const* modelViewProjection);
    void endFrame();
    void erase(cocos2d::CCNode* node);

    bool getSample(cocos2d::CCNode const* node, Sample& out) const;
    void appendGpuVertices(std::vector<GpuVertex>& out) const;
    std::size_t writeGpuVertices(GpuVertex* out, std::size_t capacity) const;
    std::uint64_t frame() const { return m_frame; }

private:
    struct Transform {
        float a = 1.f, b = 0.f, c = 0.f, d = 1.f, tx = 0.f, ty = 0.f;
        float width = 0.f, height = 0.f;
        float vertexZ = 0.f;
        int zOrder = 0;
        bool visible = false;
        bool projected = false;
        std::array<Point, 4> projectedCorners{};
    };

    struct Entry {
        Transform previous{};
        Transform current{};
        std::uint64_t lastSeenFrame = 0;
        std::uint64_t drawOrder = 0;
        bool valid = false;
    };

    static Transform capture(cocos2d::CCSprite* sprite);
    static std::array<Point, 4> corners(Transform const& transform);

    std::unordered_map<cocos2d::CCNode const*, Entry> m_entries;
    // Reused per-frame submission order; avoids rebuilding and sorting a temporary list.
    std::vector<cocos2d::CCNode const*> m_orderedNodes;
    std::uint64_t m_frame = 0;
    std::uint64_t m_drawSequence = 0;
};
