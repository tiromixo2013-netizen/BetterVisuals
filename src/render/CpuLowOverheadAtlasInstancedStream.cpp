#include "CpuLowOverheadAtlasInstancedStream.hpp"
#include "CpuLowOverheadCapabilities.hpp"

#include <Geode/cocos/include/ccTypes.h>
#include <Geode/cocos/textures/CCTextureAtlas.h>

#ifdef __ANDROID__
#include <EGL/egl.h>
#include <EGL/eglext.h>
#endif

#include <array>
#include <cstddef>
#include <cstdint>

namespace bv::render {
namespace {

#ifdef __ANDROID__
using VertexAttribPointer = void (GL_APIENTRYP)(GLuint, GLint, GLenum, GLboolean, GLsizei, void const*);
using VertexAttribDivisor = void (GL_APIENTRYP)(GLuint, GLuint);
using DrawArraysInstanced = void (GL_APIENTRYP)(GLenum, GLint, GLsizei, GLsizei);
using BindBuffer = void (GL_APIENTRYP)(GLenum, GLuint);
using GetVertexAttribiv = void (GL_APIENTRYP)(GLuint, GLenum, GLint*);
using GetVertexAttribPointerv = void (GL_APIENTRYP)(GLuint, GLenum, void**);

template <class T>
T proc(char const* name) {
    return reinterpret_cast<T>(eglGetProcAddress(name));
}

constexpr GLenum ArrayBuffer = 0x8892;
constexpr GLenum ArrayBufferBinding = 0x8894;
constexpr GLenum VertexAttribArrayEnabled = 0x8622;
constexpr GLenum VertexAttribArraySize = 0x8623;
constexpr GLenum VertexAttribArrayStride = 0x8624;
constexpr GLenum VertexAttribArrayType = 0x8625;
constexpr GLenum VertexAttribArrayNormalized = 0x886A;
constexpr GLenum VertexAttribArrayPointer = 0x8645;
constexpr GLenum VertexAttribArrayBufferBinding = 0x889F;
constexpr GLenum VertexAttribArrayDivisor = 0x88FE;
constexpr GLenum TriangleStrip = 0x0005;

struct SavedAttribute {
    GLint enabled = 0;
    GLint size = 4;
    GLint type = GL_FLOAT;
    GLint normalized = GL_FALSE;
    GLint stride = 0;
    GLint buffer = 0;
    GLint divisor = 0;
    void* pointer = nullptr;
};

#endif

struct Attribute {
    GLint size;
    GLenum type;
    GLboolean normalized;
    std::uintptr_t offset;
};

} // namespace

bool CpuLowOverheadAtlasInstancedStream::initialize(GLuint atlasVertexBuffer, GLint maxVertexAttributes) {
    reset();
#ifdef __ANDROID__
    if (eglGetCurrentContext() == EGL_NO_CONTEXT || atlasVertexBuffer == 0 ||
        maxVertexAttributes < 12) return false;
    auto const caps = probeCpuLowOverheadCapabilities();
    if (!caps.instancingReady() || caps.maxVertexAttributes < 12) return false;
    m_atlasVbo = atlasVertexBuffer;
    m_maxVertexAttributes = maxVertexAttributes;
    return true;
#else
    (void)atlasVertexBuffer;
    (void)maxVertexAttributes;
    return false;
#endif
}

bool CpuLowOverheadAtlasInstancedStream::initializeFromAtlas(cocos2d::CCTextureAtlas* atlas) {
#ifdef __ANDROID__
    if (!atlas || atlas->isDirty() || atlas->m_pBuffersVBO[0] == 0) return false;
    auto const caps = probeCpuLowOverheadCapabilities();
    if (caps.maxVertexAttributes < 12) return false;
    return initialize(atlas->m_pBuffersVBO[0], caps.maxVertexAttributes);
#else
    (void)atlas;
    return false;
#endif
}

bool CpuLowOverheadAtlasInstancedStream::drawAtlas(cocos2d::CCTextureAtlas* atlas) {
#ifdef __ANDROID__
    if (!atlas || atlas->isDirty() || !ready() ||
        atlas->m_pBuffersVBO[0] != m_atlasVbo) return false;
    auto const count = atlas->getTotalQuads();
    if (count == 0) return false;
    return draw(static_cast<GLsizei>(count));
#else
    (void)atlas;
    return false;
#endif
}

bool CpuLowOverheadAtlasInstancedStream::draw(GLsizei quadCount) {
#ifdef __ANDROID__
    if (!ready() || quadCount <= 0 || eglGetCurrentContext() == EGL_NO_CONTEXT) return false;
    auto const vertexAttribPointer = proc<VertexAttribPointer>("glVertexAttribPointer");
    auto const vertexAttribDivisor = proc<VertexAttribDivisor>("glVertexAttribDivisor");
    auto const drawArraysInstanced = proc<DrawArraysInstanced>("glDrawArraysInstanced");
    auto const bindBuffer = proc<BindBuffer>("glBindBuffer");
    auto const getVertexAttribiv = proc<GetVertexAttribiv>("glGetVertexAttribiv");
    auto const getVertexAttribPointerv = proc<GetVertexAttribPointerv>("glGetVertexAttribPointerv");
    if (!vertexAttribPointer || !vertexAttribDivisor || !drawArraysInstanced ||
        !bindBuffer || !getVertexAttribiv || !getVertexAttribPointerv) return false;

    GLint previousArrayBuffer = 0;
    glGetIntegerv(ArrayBufferBinding, &previousArrayBuffer);
    std::array<SavedAttribute, 12> saved{};
    for (GLuint index = 0; index < saved.size(); ++index) {
        auto& state = saved[index];
        getVertexAttribiv(index, VertexAttribArrayEnabled, &state.enabled);
        getVertexAttribiv(index, VertexAttribArraySize, &state.size);
        getVertexAttribiv(index, VertexAttribArrayType, &state.type);
        getVertexAttribiv(index, VertexAttribArrayNormalized, &state.normalized);
        getVertexAttribiv(index, VertexAttribArrayStride, &state.stride);
        getVertexAttribiv(index, VertexAttribArrayBufferBinding, &state.buffer);
        getVertexAttribiv(index, VertexAttribArrayDivisor, &state.divisor);
        getVertexAttribPointerv(index, VertexAttribArrayPointer, &state.pointer);
    }

    using Quad = cocos2d::ccV3F_C4B_T2F_Quad;
    using Vertex = cocos2d::ccV3F_C4B_T2F;
    static_assert(sizeof(Vertex) == 24, "Unexpected Cocos atlas vertex layout");
    static_assert(sizeof(Quad) == 96, "Unexpected Cocos atlas quad layout");
    constexpr std::array<std::size_t, 4> cornerOffsets = {
        offsetof(Quad, tl), offsetof(Quad, bl), offsetof(Quad, tr), offsetof(Quad, br)
    };
    constexpr std::array<Attribute, 3> fields = {{
        {3, GL_FLOAT, GL_FALSE, offsetof(Vertex, vertices)},
        {4, GL_UNSIGNED_BYTE, GL_TRUE, offsetof(Vertex, colors)},
        {2, GL_FLOAT, GL_FALSE, offsetof(Vertex, texCoords)}
    }};

    bindBuffer(ArrayBuffer, m_atlasVbo);
    for (GLuint corner = 0; corner < 4; ++corner) {
        for (GLuint field = 0; field < 3; ++field) {
            GLuint const location = corner * 3 + field;
            auto const& attribute = fields[field];
            auto const offset = cornerOffsets[corner] + attribute.offset;
            vertexAttribPointer(location, attribute.size, attribute.type,
                attribute.normalized, static_cast<GLsizei>(sizeof(Quad)),
                reinterpret_cast<void const*>(offset));
            glEnableVertexAttribArray(location);
            vertexAttribDivisor(location, 1);
        }
    }

    drawArraysInstanced(TriangleStrip, 0, 4, quadCount);

    for (GLuint index = 0; index < saved.size(); ++index) {
        auto const& state = saved[index];
        bindBuffer(ArrayBuffer, static_cast<GLuint>(state.buffer));
        vertexAttribPointer(index, state.size, static_cast<GLenum>(state.type),
            static_cast<GLboolean>(state.normalized), state.stride, state.pointer);
        vertexAttribDivisor(index, static_cast<GLuint>(state.divisor));
        if (state.enabled) glEnableVertexAttribArray(index);
        else glDisableVertexAttribArray(index);
    }
    bindBuffer(ArrayBuffer, static_cast<GLuint>(previousArrayBuffer));
    return true;
#else
    (void)quadCount;
    return false;
#endif
}

void CpuLowOverheadAtlasInstancedStream::reset() {
    m_atlasVbo = 0;
    m_maxVertexAttributes = 0;
}

} // namespace bv::render
