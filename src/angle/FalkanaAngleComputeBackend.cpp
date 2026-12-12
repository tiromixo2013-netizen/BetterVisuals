#include "FalkanaAngleComputeBackend.hpp"

#include <EGL/eglext.h>

namespace bv::angle {
namespace {
constexpr EGLint kBridgeVersion = 1;
constexpr EGLint kBridgeContextVkActive = 1 << 0;
constexpr GLenum kMaxComputeWorkGroupInvocations = 0x90EB;
constexpr GLenum kMaxShaderStorageBufferBindings = 0x90DD;
constexpr GLenum kMaxImageUnits = 0x8F38;
constexpr GLenum kMaxComputeWorkGroupCount = 0x91BE;
constexpr GLenum kShaderStorageBuffer = 0x90D2;
constexpr GLenum kShaderStorageBufferBinding = 0x90D3;
constexpr GLenum kTexture2D = 0x0DE1;
constexpr GLenum kTextureBinding2D = 0x8069;
constexpr GLenum kReadWrite = 0x88BA;
constexpr GLbitfield kMapReadBit = 0x0001;
constexpr GLbitfield kShaderStorageBarrierBit = 0x2000;
constexpr GLbitfield kBufferUpdateBarrierBit = 0x0200;
constexpr GLuint kSelfTestValue = 0xFA1CA6A;
constexpr GLenum kCurrentProgram = 0x8B8D;
constexpr GLenum kComputeShader = 0x91B9;
constexpr GLenum kCompileStatus = 0x8B81;
constexpr GLenum kLinkStatus = 0x8B82;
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
    m_bindImageTexture = reinterpret_cast<BindImageTextureProc>(eglGetProcAddress("glBindImageTexture"));
    m_texStorage2D = reinterpret_cast<TexStorage2DProc>(eglGetProcAddress("glTexStorage2D"));
    m_getIntegeriV = reinterpret_cast<GetIntegeriVProc>(eglGetProcAddress("glGetIntegeri_v"));
    m_mapBufferRange = reinterpret_cast<MapBufferRangeProc>(eglGetProcAddress("glMapBufferRange"));
    m_unmapBuffer = reinterpret_cast<UnmapBufferProc>(eglGetProcAddress("glUnmapBuffer"));
    if (!m_dispatchCompute || !m_memoryBarrier || !m_bindBufferBase ||
        !m_bindImageTexture || !m_texStorage2D || !m_getIntegeriV ||
        !m_mapBufferRange || !m_unmapBuffer) {
        m_dispatchCompute = nullptr;
        m_memoryBarrier = nullptr;
        m_bindBufferBase = nullptr;
        m_bindImageTexture = nullptr;
        m_texStorage2D = nullptr;
        m_getIntegeriV = nullptr;
        m_mapBufferRange = nullptr;
        m_unmapBuffer = nullptr;
        return false;
    }

    glGetIntegerv(kMaxComputeWorkGroupInvocations, &m_maxWorkGroupInvocations);
    glGetIntegerv(kMaxShaderStorageBufferBindings, &m_maxStorageBufferBindings);
    glGetIntegerv(kMaxImageUnits, &m_maxImageUnits);
    m_getIntegeriV(kMaxComputeWorkGroupCount, 0, &m_maxWorkGroupCount[0]);
    m_getIntegeriV(kMaxComputeWorkGroupCount, 1, &m_maxWorkGroupCount[1]);
    m_getIntegeriV(kMaxComputeWorkGroupCount, 2, &m_maxWorkGroupCount[2]);
    if (glGetError() != GL_NO_ERROR ||
        m_maxWorkGroupInvocations <= 0 ||
        m_maxStorageBufferBindings <= 0 || m_maxImageUnits <= 0 ||
        m_maxWorkGroupCount[0] <= 0 || m_maxWorkGroupCount[1] <= 0 ||
        m_maxWorkGroupCount[2] <= 0) {
        m_dispatchCompute = nullptr;
        m_memoryBarrier = nullptr;
        m_bindBufferBase = nullptr;
        m_bindImageTexture = nullptr;
        m_texStorage2D = nullptr;
        m_getIntegeriV = nullptr;
        m_mapBufferRange = nullptr;
        m_unmapBuffer = nullptr;
        return false;
    }

    m_ready = true;
    if (!runComputeSelfTest()) {
        m_ready = false;
        return false;
    }
    if (limits) {
        limits->maxWorkGroupInvocations = m_maxWorkGroupInvocations;
        limits->maxStorageBufferBindings = m_maxStorageBufferBindings;
        limits->maxImageUnits = m_maxImageUnits;
        for (int i = 0; i < 3; ++i) limits->maxWorkGroupCount[i] = m_maxWorkGroupCount[i];
    }
    return true;
}


bool FalkanaAngleComputeBackend::runComputeSelfTest() {
    static constexpr char shader[] =
        "#version 310 es\\n"
        "layout(local_size_x=1, local_size_y=1, local_size_z=1) in;\\n"
        "layout(std430, binding=0) buffer Result { uint value; };\\n"
        "void main() { value = 0x0FA1CA6Au; }\\n";

    GLuint const program = createComputeProgram(shader);
    if (!program) return false;
    GLuint const buffer = createStorageBuffer(sizeof(GLuint), nullptr, 0x88E8);
    if (!buffer) {
        destroyProgram(program);
        return false;
    }

    bool ok = bindStorageBuffer(0, buffer) &&
        dispatch(program, 1, 1, 1, kShaderStorageBarrierBit | kBufferUpdateBarrierBit);
    if (ok) {
        GLint previous = 0;
        glGetIntegerv(kShaderStorageBufferBinding, &previous);
        glBindBuffer(kShaderStorageBuffer, buffer);
        auto* mapped = static_cast<const GLuint*>(
            m_mapBufferRange(kShaderStorageBuffer, 0, sizeof(GLuint), kMapReadBit));
        if (!mapped) {
            ok = false;
        } else {
            ok = (*mapped == kSelfTestValue);
            ok = (m_unmapBuffer(kShaderStorageBuffer) == GL_TRUE) && ok;
        }
        glBindBuffer(kShaderStorageBuffer, static_cast<GLuint>(previous));
        ok = (glGetError() == GL_NO_ERROR) && ok;
    }

    destroyStorageBuffer(buffer);
    destroyProgram(program);
    return ok;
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
    if (logBuffer && logCapacity > 0) logBuffer[0] = '\0';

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
            logBuffer[written < logCapacity ? written : logCapacity - 1] = '\0';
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
            logBuffer[written < logCapacity ? written : logCapacity - 1] = '\0';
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
    if (!isReady() || !program || !groupsX || !groupsY || !groupsZ ||
        groupsX > static_cast<GLuint>(m_maxWorkGroupCount[0]) ||
        groupsY > static_cast<GLuint>(m_maxWorkGroupCount[1]) ||
        groupsZ > static_cast<GLuint>(m_maxWorkGroupCount[2])) return false;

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


GLuint FalkanaAngleComputeBackend::createStorageTexture2D(
    GLsizei width, GLsizei height, GLenum internalFormat
) {
    if (!isReady() || width <= 0 || height <= 0 ||
        (internalFormat != 0x8058 && internalFormat != 0x881A &&
         internalFormat != 0x822E && internalFormat != 0x8230)) return 0;

    GLint previousTexture = 0;
    glGetIntegerv(kTextureBinding2D, &previousTexture);
    GLuint texture = 0;
    glGenTextures(1, &texture);
    if (!texture) return 0;
    glBindTexture(kTexture2D, texture);
    m_texStorage2D(kTexture2D, 1, internalFormat, width, height);
    GLenum const error = glGetError();
    glBindTexture(kTexture2D, static_cast<GLuint>(previousTexture));
    if (error != GL_NO_ERROR) {
        glDeleteTextures(1, &texture);
        return 0;
    }
    return texture;
}

bool FalkanaAngleComputeBackend::bindStorageImage(
    GLuint unit, GLuint texture, GLint level, GLenum access, GLenum format
) {
    if (!isReady() || unit >= static_cast<GLuint>(m_maxImageUnits) ||
        !texture || level < 0 ||
        (access != 0x88B8 && access != 0x88B9 && access != kReadWrite)) return false;
    m_bindImageTexture(unit, texture, level, GL_FALSE, 0, access, format);
    return glGetError() == GL_NO_ERROR;
}

void FalkanaAngleComputeBackend::destroyStorageTexture(GLuint texture) {
    if (texture && contextIsCurrent()) glDeleteTextures(1, &texture);
}

void FalkanaAngleComputeBackend::destroyStorageBuffer(GLuint buffer) {
    if (!buffer || !contextIsCurrent()) return;
    glDeleteBuffers(1, &buffer);
}

} // namespace bv::angle
