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
    void destroyStorageBuffer(GLuint buffer);

private:
    using BridgeInfoProc = EGLBoolean (*)(EGLint*, EGLint*);
    using DispatchComputeProc = void (*)(GLuint, GLuint, GLuint);
    using MemoryBarrierProc = void (*)(GLbitfield);
    using BindBufferBaseProc = void (*)(GLenum, GLuint, GLuint);

    bool contextIsCurrent() const;

    EGLContext m_context = EGL_NO_CONTEXT;
    DispatchComputeProc m_dispatchCompute = nullptr;
    MemoryBarrierProc m_memoryBarrier = nullptr;
    BindBufferBaseProc m_bindBufferBase = nullptr;
    GLint m_maxWorkGroupInvocations = 0;
    GLint m_maxStorageBufferBindings = 0;
    bool m_ready = false;
};

} // namespace bv::angle
