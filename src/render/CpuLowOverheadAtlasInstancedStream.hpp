#pragma once

#include <Geode/cocos/platform/CCGL.h>

#include <cstdint>

namespace cocos2d { class CCTextureAtlas; }

namespace bv::render {

// Experimental zero-copy view of a Cocos CCTextureAtlas vertex VBO.
// A private GLES 3 VAO caches the 12 corner attributes so draws avoid querying
// and rebuilding the entire vertex-input state on every batch.
class CpuLowOverheadAtlasInstancedStream final {
public:
    bool initialize(GLuint atlasVertexBuffer, GLint maxVertexAttributes);
    bool initializeFromAtlas(cocos2d::CCTextureAtlas* atlas);
    bool drawAtlas(cocos2d::CCTextureAtlas* atlas);
    bool draw(GLsizei quadCount);
    void reset();

    bool ready() const {
        return m_atlasVbo != 0 && m_vao != 0 && m_maxVertexAttributes >= 12;
    }
    GLuint atlasBuffer() const { return m_atlasVbo; }

private:
    GLuint m_atlasVbo = 0;
    GLuint m_vao = 0;
    GLint m_maxVertexAttributes = 0;
};

} // namespace bv::render
