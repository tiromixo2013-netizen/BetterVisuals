#pragma once

#include <Geode/cocos/platform/CCGL.h>

#include <cstdint>

namespace cocos2d { class CCTextureAtlas; }

namespace bv::render {

// Experimental zero-copy view of a Cocos CCTextureAtlas vertex VBO.
// One instance consumes one complete ccV3F_C4B_T2F_Quad (TL, BL, TR, BR).
// It intentionally does not replace Cocos drawing until visual/state parity is verified.
class CpuLowOverheadAtlasInstancedStream final {
public:
    bool initialize(GLuint atlasVertexBuffer, GLint maxVertexAttributes);
    bool initializeFromAtlas(cocos2d::CCTextureAtlas* atlas);
    bool drawAtlas(cocos2d::CCTextureAtlas* atlas);
    bool draw(GLsizei quadCount);
    void reset();

    bool ready() const { return m_atlasVbo != 0 && m_maxVertexAttributes >= 12; }
    GLuint atlasBuffer() const { return m_atlasVbo; }

private:
    GLuint m_atlasVbo = 0;
    GLint m_maxVertexAttributes = 0;
};

} // namespace bv::render
