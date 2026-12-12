#pragma once

#include <Geode/cocos/platform/CCGL.h>
#include <EGL/egl.h>

#include <cstddef>
#include <cstdint>

namespace bv::angle {

// GLES is the command front-end. The confirmed ANGLE Vulkan ContextVk owns
// all native Vulkan objects, command buffers, resource transitions and submits.
class FalkanaAngleComputeBackend final {
public:
    struct Limits {
        GLint maxWorkGroupInvocations = 0;
        GLint maxStorageBufferBindings = 0;
        GLint maxImageUnits = 0;
        GLint maxWorkGroupCount[3] = {0, 0, 0};
    };

    bool initialize(Limits* limits = nullptr);
    bool isReady() const;
    GLuint createComputeProgram(const char* source, char* logBuffer = nullptr,
                                GLsizei logCapacity = 0);
    void destroyProgram(GLuint program);
    bool dispatch(GLuint program, GLuint groupsX, GLuint groupsY, GLuint groupsZ,
                  GLbitfield barriers);
    GLuint createStorageBuffer(GLsizeiptr size, const void* data, GLenum usage);
    bool bindStorageBuffer(GLuint binding, GLuint buffer);
    GLuint createStorageTexture2D(GLsizei width, GLsizei height, GLenum internalFormat);
    bool bindStorageImage(GLuint unit, GLuint texture, GLint level, GLenum access, GLenum format);
    void destroyStorageTexture(GLuint texture);
    void destroyStorageBuffer(GLuint buffer);

private:
    using BridgeInfoProc = EGLBoolean (*)(EGLint*, EGLint*);
    using DispatchComputeProc = void (*)(GLuint, GLuint, GLuint);
    using MemoryBarrierProc = void (*)(GLbitfield);
    using BindBufferBaseProc = void (*)(GLenum, GLuint, GLuint);
    using BindImageTextureProc = void (*)(GLuint, GLuint, GLint, GLboolean, GLint, GLenum, GLenum);
    using TexStorage2DProc = void (*)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
    using GetIntegeriVProc = void (*)(GLenum, GLuint, GLint*);
    using MapBufferRangeProc = void* (*)(GLenum, GLintptr, GLsizeiptr, GLbitfield);
    using UnmapBufferProc = GLboolean (*)(GLenum);

    bool contextIsCurrent() const;
    bool runComputeSelfTest();

    EGLContext m_context = EGL_NO_CONTEXT;
    DispatchComputeProc m_dispatchCompute = nullptr;
    MemoryBarrierProc m_memoryBarrier = nullptr;
    BindBufferBaseProc m_bindBufferBase = nullptr;
    BindImageTextureProc m_bindImageTexture = nullptr;
    TexStorage2DProc m_texStorage2D = nullptr;
    GetIntegeriVProc m_getIntegeriV = nullptr;
    MapBufferRangeProc m_mapBufferRange = nullptr;
    UnmapBufferProc m_unmapBuffer = nullptr;
    GLint m_maxWorkGroupInvocations = 0;
    GLint m_maxStorageBufferBindings = 0;
    GLint m_maxImageUnits = 0;
    GLint m_maxWorkGroupCount[3] = {0, 0, 0};
    bool m_ready = false;
};

} // namespace bv::angle
