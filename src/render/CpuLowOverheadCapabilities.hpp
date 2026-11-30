#pragma once

#include <Geode/cocos/platform/CCGL.h>

namespace bv::render {

struct CpuLowOverheadCapabilities {
    bool checked = false;
    bool gles3 = false;
    bool instancedDraw = false;
    bool attributeDivisor = false;
    bool syncObjects = false;
    bool extBufferStorage = false;
    bool persistentMapping = false;
    GLint maxVertexAttributes = 0;
    GLint maxVertexBufferBindings = 0;

    bool instancingReady() const {
        return gles3 && instancedDraw && attributeDivisor && syncObjects;
    }

    bool persistentMappingReady() const {
        return instancingReady() && extBufferStorage && persistentMapping;
    }
};

// Queries the current context only. It does not allocate buffers or alter GL state.
CpuLowOverheadCapabilities probeCpuLowOverheadCapabilities();

} // namespace bv::render
