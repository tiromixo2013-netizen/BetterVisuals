#include "FalkanaAngleComputeBackend.hpp"

#include <EGL/eglext.h>

namespace bv::angle {
namespace {
constexpr EGLint kBridgeVersion = 1;
constexpr EGLint kBridgeContextVkActive = 1 << 0;
constexpr GLenum kMaxComputeWorkGroupInvocations = 0x90EB;
constexpr GLenum kMaxShaderStorageBufferBindings = 0x90DD;
constexpr GLenum kShaderStorageBuffer = 0x90D2;
constexpr GLenum kShaderStorageBufferBinding = 0x90D3;
constexpr GLenum kCurrentProgram = 0x8B8D;
constexpr GLenum kComputeShader = 0x91B9;
constexpr GLenum kCompileStatus = 0x8B81;
constexpr GLenum kLinkStatus = 0x8B82;
constexpr GLenum kInfoLogLength = 0x8B84;
}

bool FalkanaAngleComputeBackend::initialize(Limits* limits) {
    m_ready = false;
    m_context = eglGetCurrentContext();
    if (m_context == EGL_NO_CONTEXT) return false;

    // This private handshake succeeds only in the patched ANGLE ContextVk.
    // It deliberately returns status bits, never VkDevice/VkQueue handles.
    auto bridge = reinterpret_cast<BridgeInfoProc>(
        eglGetProcAddress("eglFalkanaGetBridgeInfo"));
    if (!bridge) return false;

    EGLint version = 0;
    EGLint flags = 0;
    if (bridge(&version, &flags) != EGL_TRUE ||
        version != kBridgeVersion ||
        (flags & kBridgeContextVkActive) == 0) {
        return false;
    }

    m_dispatchCompute = reinterpret_cast<DispatchComputeProc>(
        eglGetProcAddress("glDispatchCompute"));
    m_memoryBarrier = reinterpret_cast<MemoryBarrierProc>(
        eglGetProcAddress("glMemoryBarrier"));
    m_bindBufferBase = reinterpret_cast<BindBufferBaseProc>(
        eglGetProcAddress("glBindBufferBase"));
    if (!m_dispatchCompute || !m_memoryBarrier || !m_bindBufferBase) {
        m_dispatchCompute = nullptr;
        m_memoryBarrier = nullptr;
        m_bindBufferBase = nullptr;
        return false;
    }

    glGetIntegerv(kMaxComputeWorkGroupInvocations, &m_maxWorkGroupInvocations);
    glGetIntegerv(kMaxShaderStorageBufferBindings, &m_maxStorageBufferBindings);
    if (glGetError() != GL_NO_ERROR ||
        m_maxWorkGroupInvocations <= 0 ||
        m_maxStorageBufferBindings <= 0) {
        m_dispatchCompute = nullptr;
        m_memoryBarrier = nullptr;
        m_bindBufferBase = nullptr;
        return false;
    }

    m_ready = true;
    if (limits) {
        limits->maxWorkGroupInvocations = m_maxWorkGroupInvocations;
        limits->maxStorageBufferBindings = m_maxStorageBufferBindings;
    }
    return true;
}

bool FalkanaAngleComputeBackend::isReady() const {
    return m_ready && contextIsCurrent();
}

bool FalkanaAngleComputeBackend::contextIsCurrent() const {
    return m_context != EGL_NO_CONTEXT && eglGetCurrentContext() == m_context;
}


GLuint FalkanaAngleComputeBackend::createComputeProgram(
    const char* source, char* logBuffer, GLsizei logCapacity
) {
    if (!isReady() || !source || !*source) return 0;
    if (logBuffer && logCapacity > 0) logBuffer[0] = '\\0';

    GLuint shader = glCreateShader(kComputeShader);
    if (!shader) return 0;
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);

    GLint compiled = GL_FALSE;
    glGetShaderiv(shader, kCompileStatus, &compiled);
    if (compiled != GL_TRUE) {
        if (logBuffer && logCapacity > 0) {
            GLsizei written = 0;
            glGetShaderInfoLog(shader, logCapacity - 1, &written, logBuffer);
            logBuffer[written < logCapacity ? written : logCapacity - 1] = '\\0';
        }
        glDeleteShader(shader);
        return 0;
    }

    GLuint program = glCreateProgram();
    if (!program) {
        glDeleteShader(shader);
        return 0;
    }
    glAttachShader(program, shader);
    glLinkProgram(program);
    glDeleteShader(shader);

    GLint linked = GL_FALSE;
    glGetProgramiv(program, kLinkStatus, &linked);
    if (linked != GL_TRUE) {
        if (logBuffer && logCapacity > 0) {
            GLsizei written = 0;
            glGetProgramInfoLog(program, logCapacity - 1, &written, logBuffer);
            logBuffer[written < logCapacity ? written : logCapacity - 1] = '\\0';
        }
        glDeleteProgram(program);
        return 0;
    }
    return program;
}

void FalkanaAngleComputeBackend::destroyProgram(GLuint program) {
    if (program && contextIsCurrent()) glDeleteProgram(program);
}

bool FalkanaAngleComputeBackend::dispatch(
    GLuint program, GLuint groupsX, GLuint groupsY, GLuint groupsZ,
    GLbitfield barriers
) {
    if (!isReady() || !program || !groupsX || !groupsY || !groupsZ) return false;

    GLint previousProgram = 0;
    glGetIntegerv(kCurrentProgram, &previousProgram);
    glUseProgram(program);
    if (glGetError() != GL_NO_ERROR) {
        glUseProgram(static_cast<GLuint>(previousProgram));
        return false;
    }

    // glDispatchCompute enters ANGLE's normal ContextVk::dispatchCompute path.
    // ANGLE records the dispatch in its own command buffer and tracks hazards.
    m_dispatchCompute(groupsX, groupsY, groupsZ);
    m_memoryBarrier(barriers);
    GLenum const error = glGetError();

    glUseProgram(static_cast<GLuint>(previousProgram));
    return error == GL_NO_ERROR && glGetError() == GL_NO_ERROR;
}

GLuint FalkanaAngleComputeBackend::createStorageBuffer(
    GLsizeiptr size, const void* data, GLenum usage
) {
    if (!isReady() || size <= 0) return 0;

    GLint previousBuffer = 0;
    glGetIntegerv(kShaderStorageBufferBinding, &previousBuffer);
    GLuint buffer = 0;
    glGenBuffers(1, &buffer);
    if (!buffer) return 0;

    glBindBuffer(kShaderStorageBuffer, buffer);
    glBufferData(kShaderStorageBuffer, size, data, usage);
    GLenum const error = glGetError();
    glBindBuffer(kShaderStorageBuffer, static_cast<GLuint>(previousBuffer));
    if (error != GL_NO_ERROR) {
        glDeleteBuffers(1, &buffer);
        return 0;
    }
    return buffer;
}

bool FalkanaAngleComputeBackend::bindStorageBuffer(GLuint binding, GLuint buffer) {
    if (!isReady() || binding >= static_cast<GLuint>(m_maxStorageBufferBindings) ||
        !buffer) return false;
    m_bindBufferBase(kShaderStorageBuffer, binding, buffer);
    return glGetError() == GL_NO_ERROR;
}

void FalkanaAngleComputeBackend::destroyStorageBuffer(GLuint buffer) {
    if (!buffer || !contextIsCurrent()) return;
    glDeleteBuffers(1, &buffer);
}

} // namespace bv::angle
