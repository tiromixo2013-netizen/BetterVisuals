#include "CpuLowOverheadCapabilities.hpp"

#ifdef __ANDROID__
#include <EGL/egl.h>
#include <EGL/eglext.h>
#endif

#include <cstring>
#include <cstdint>

namespace bv::render {
namespace {

#ifdef __ANDROID__
using GetStringi = GLubyte const* (GL_APIENTRYP)(GLenum, GLuint);
using DrawElementsInstanced = void (GL_APIENTRYP)(GLenum, GLsizei, GLenum, void const*, GLsizei);
using DrawArraysInstanced = void (GL_APIENTRYP)(GLenum, GLint, GLsizei, GLsizei);
using VertexAttribDivisor = void (GL_APIENTRYP)(GLuint, GLuint);
using FenceSync = void* (GL_APIENTRYP)(GLenum, GLbitfield);
using ClientWaitSync = GLenum (GL_APIENTRYP)(void*, GLbitfield, std::uint64_t);
using DeleteSync = void (GL_APIENTRYP)(void*);
using BufferStorageExt = void (GL_APIENTRYP)(GLenum, std::intptr_t, void const*, GLbitfield);

template <class T>
T resolve(char const* name) {
    return reinterpret_cast<T>(eglGetProcAddress(name));
}

bool hasExtension(GetStringi getStringi, char const* wanted) {
    if (!getStringi) return false;
    GLint count = 0;
    glGetIntegerv(0x821D /* GL_NUM_EXTENSIONS */, &count);
    for (GLint i = 0; i < count; ++i) {
        auto const* value = reinterpret_cast<char const*>(getStringi(0x1F03 /* GL_EXTENSIONS */, static_cast<GLuint>(i)));
        if (value && std::strcmp(value, wanted) == 0) return true;
    }
    return false;
}
#endif

} // namespace

CpuLowOverheadCapabilities probeCpuLowOverheadCapabilities() {
    CpuLowOverheadCapabilities result{};
#ifdef __ANDROID__
    if (eglGetCurrentContext() == EGL_NO_CONTEXT) return result;

    GLint major = 0;
    GLint minor = 0;
    glGetIntegerv(0x821B /* GL_MAJOR_VERSION */, &major);
    glGetIntegerv(0x821C /* GL_MINOR_VERSION */, &minor);
    result.gles3 = major >= 3;
    if (!result.gles3) {
        result.checked = true;
        return result;
    }

    glGetIntegerv(0x8869 /* GL_MAX_VERTEX_ATTRIBS */, &result.maxVertexAttributes);
    if (major > 3 || (major == 3 && minor >= 1)) {
        glGetIntegerv(0x82DA /* GL_MAX_VERTEX_ATTRIB_BINDINGS */, &result.maxVertexBufferBindings);
    }

    auto const getStringi = resolve<GetStringi>("glGetStringi");
    result.instancedDraw =
        resolve<DrawElementsInstanced>("glDrawElementsInstanced") != nullptr &&
        resolve<DrawArraysInstanced>("glDrawArraysInstanced") != nullptr;
    result.attributeDivisor = resolve<VertexAttribDivisor>("glVertexAttribDivisor") != nullptr;
    result.syncObjects =
        resolve<FenceSync>("glFenceSync") != nullptr &&
        resolve<ClientWaitSync>("glClientWaitSync") != nullptr &&
        resolve<DeleteSync>("glDeleteSync") != nullptr;

    result.extBufferStorage = hasExtension(getStringi, "GL_EXT_buffer_storage");
    result.persistentMapping = result.extBufferStorage &&
        resolve<BufferStorageExt>("glBufferStorage" "EXT") != nullptr;
    result.checked = true;
#endif
    return result;
}

} // namespace bv::render
