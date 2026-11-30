#include "CpuLowOverheadAtlasInstancedStream.hpp"

#include <Geode/cocos/include/ccTypes.h>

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
using GenVertexArrays = void (GL_APIENTRYP)(GLsizei, GLuint*);
using BindVertexArray = void (GL_APIENTRYP)(GLuint);
using DeleteVertexArrays = void (GL_APIENTRYP)(GLsizei, GLuint const*);
using VertexAttribPointer = void (GL_APIENTRYP)(GLuint, GLint, GLenum, GLboolean, GLsizei, void const*);
using VertexAttribDivisor = void (GL_APIENTRYP)(GLuint, GLuint);
using DrawArraysInstanced = void (GL_APIENTRYP)(GLenum, GLint, GLsizei, GLsizei);
using BindBuffer = void (GL_APIENTRYP)(GLenum, GLuint);

template <class T>
T proc(char const* name) {
    return reinterpret_cast<T>(eglGetProcAddress(name));
}

constexpr GLenum ArrayBuffer = 0x8892;
constexpr GLenum ArrayBufferBinding = 0x8894;
constexpr GLenum VertexArrayBinding = 0x85B5;
constexpr GLenum TriangleStrip = 0x0005;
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

    auto const genVertexArrays = proc<GenVertexArrays>("glGenVertexArrays");
    auto const bindVertexArray = proc<BindVertexArray>("glBindVertexArray");
    auto const deleteVertexArrays = proc<DeleteVertexArrays>("glDeleteVertexArrays");
    auto const vertexAttribPointer = proc<VertexAttribPointer>("glVertexAttribPointer");
    auto const vertexAttribDivisor = proc<VertexAttribDivisor>("glVertexAttribDivisor");
    auto const bindBuffer = proc<BindBuffer>("glBindBuffer");
    if (!genVertexArrays || !bindVertexArray || !deleteVertexArrays ||
        !vertexAttribPointer || !vertexAttribDivisor || !bindBuffer) return false;

    GLint previousVao = 0;
    GLint previousArrayBuffer = 0;
    glGetIntegerv(VertexArrayBinding, &previousVao);
    glGetIntegerv(ArrayBufferBinding, &previousArrayBuffer);

    GLuint vao = 0;
    genVertexArrays(1, &vao);
    if (!vao) return false;

    bindVertexArray(vao);
    bindBuffer(ArrayBuffer, atlasVertexBuffer);

    // Cocos quad layout: TL, BL, TR, BR. Each corner is position(3f),
    // color(4ub), UV(2f). Divisor 1 advances once per atlas quad.
    using Quad = ccV3F_C4B_T2F_Quad;
    using Vertex = ccV3F_C4B_T2F;
    static_assert(sizeof(Vertex) == 24, "Unexpected Cocos atlas vertex layout");
    static_assert(sizeof(Quad) == 96, "Unexpected Cocos atlas quad layout");
    constexpr std::size_t vertexStride = sizeof(Quad);
    constexpr std::array<std::size_t, 4> cornerOffsets = {
        offsetof(Quad, tl), offsetof(Quad, bl), offsetof(Quad, tr), offsetof(Quad, br)
    };
    constexpr std::array<Attribute, 3> fields = {{
        {3, GL_FLOAT, GL_FALSE, offsetof(Vertex, vertices)},
        {4, GL_UNSIGNED_BYTE, GL_TRUE, offsetof(Vertex, colors)},
        {2, GL_FLOAT, GL_FALSE, offsetof(Vertex, texCoords)}
    }};

    for (GLuint corner = 0; corner < 4; ++corner) {
        for (GLuint field = 0; field < 3; ++field) {
            GLuint const location = corner * 3 + field;
            auto const& attribute = fields[field];
            auto const offset = cornerOffsets[corner] + attribute.offset;
            vertexAttribPointer(location, attribute.size, attribute.type,
                attribute.normalized, static_cast<GLsizei>(vertexStride),
                reinterpret_cast<void const*>(offset));
            glEnableVertexAttribArray(location);
            vertexAttribDivisor(location, 1);
        }
    }

    bindVertexArray(static_cast<GLuint>(previousVao));
    bindBuffer(ArrayBuffer, static_cast<GLuint>(previousArrayBuffer));

    m_vao = vao;
    m_atlasVbo = atlasVertexBuffer;
    return true;
#else
    (void)atlasVertexBuffer;
    (void)maxVertexAttributes;
    return false;
#endif
}

bool CpuLowOverheadAtlasInstancedStream::draw(GLsizei quadCount) {
#ifdef __ANDROID__
    if (!ready() || quadCount <= 0 || eglGetCurrentContext() == EGL_NO_CONTEXT) return false;
    auto const bindVertexArray = proc<BindVertexArray>("glBindVertexArray");
    auto const drawArraysInstanced = proc<DrawArraysInstanced>("glDrawArraysInstanced");
    if (!bindVertexArray || !drawArraysInstanced) return false;

    GLint previousVao = 0;
    glGetIntegerv(VertexArrayBinding, &previousVao);
    bindVertexArray(m_vao);
    drawArraysInstanced(TriangleStrip, 0, 4, quadCount);
    bindVertexArray(static_cast<GLuint>(previousVao));
    return glGetError() == GL_NO_ERROR;
#else
    (void)quadCount;
    return false;
#endif
}

void CpuLowOverheadAtlasInstancedStream::reset() {
#ifdef __ANDROID__
    if (m_vao && eglGetCurrentContext() != EGL_NO_CONTEXT) {
        auto const deleteVertexArrays = proc<DeleteVertexArrays>("glDeleteVertexArrays");
        if (deleteVertexArrays) deleteVertexArrays(1, &m_vao);
    }
#endif
    m_vao = 0;
    m_atlasVbo = 0;
}

} // namespace bv::render
