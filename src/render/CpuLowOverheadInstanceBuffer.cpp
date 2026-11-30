#include "CpuLowOverheadInstanceBuffer.hpp"
#include "CpuLowOverheadCapabilities.hpp"

#ifdef __ANDROID__
#include <EGL/egl.h>
#include <EGL/eglext.h>
#endif

#include <algorithm>
#include <cstring>
#include <limits>

namespace bv::render {
namespace {

#ifdef __ANDROID__
using GenBuffers = void (GL_APIENTRYP)(GLsizei, GLuint*);
using DeleteBuffers = void (GL_APIENTRYP)(GLsizei, GLuint const*);
using BindBuffer = void (GL_APIENTRYP)(GLenum, GLuint);
using BufferData = void (GL_APIENTRYP)(GLenum, std::intptr_t, void const*, GLenum);
using BufferSubData = void (GL_APIENTRYP)(GLenum, std::intptr_t, std::intptr_t, void const*);
using MapBufferRange = void* (GL_APIENTRYP)(GLenum, std::intptr_t, std::intptr_t, GLbitfield);
using BufferStorage = void (GL_APIENTRYP)(GLenum, std::intptr_t, void const*, GLbitfield);
using FenceSync = void* (GL_APIENTRYP)(GLenum, GLbitfield);
using ClientWaitSync = GLenum (GL_APIENTRYP)(void*, GLbitfield, std::uint64_t);
using DeleteSync = void (GL_APIENTRYP)(void*);

template <class T>
T proc(char const* name) {
    return reinterpret_cast<T>(eglGetProcAddress(name));
}

constexpr GLenum ArrayBuffer = 0x8892;
constexpr GLenum StreamDraw = 0x88E0;
constexpr GLenum SyncGpuCommandsComplete = 0x9117;
constexpr GLenum AlreadySignaled = 0x911A;
constexpr GLenum ConditionSatisfied = 0x911C;
constexpr GLenum TimeoutExpired = 0x911B;
constexpr GLenum WaitFailed = 0x911D;
constexpr GLbitfield MapWrite = 0x0002;
constexpr GLbitfield MapPersistent = 0x0040;
constexpr GLbitfield MapCoherent = 0x0080;
constexpr GLbitfield DynamicStorage = 0x0100;
constexpr GLbitfield SyncFlushCommands = 0x00000001;

struct ArrayBufferBindingGuard {
    using BindBuffer = void (GL_APIENTRYP)(GLenum, GLuint);
    BindBuffer bind = nullptr;
    GLint previous = 0;
    explicit ArrayBufferBindingGuard(BindBuffer fn) : bind(fn) {
        if (bind) glGetIntegerv(0x8894 /* GL_ARRAY_BUFFER_BINDING */, &previous);
    }
    ~ArrayBufferBindingGuard() {
        if (bind) bind(ArrayBuffer, static_cast<GLuint>(previous));
    }
};
#endif

} // namespace

bool CpuLowOverheadInstanceBuffer::initialize(std::size_t maxInstances) {
    reset();
#ifdef __ANDROID__
    if (eglGetCurrentContext() == EGL_NO_CONTEXT || maxInstances == 0 ||
        maxInstances > std::numeric_limits<std::size_t>::max() / 32u) return false;

    auto const caps = probeCpuLowOverheadCapabilities();
    // This is a generic CPU-to-GPU upload stream used by the motion sidecar;
    // it does not require instanced drawing. Keep buffer streaming available
    // on GLES 3 devices even when an instancing entry point is unavailable.
    if (!caps.gles3 || !caps.syncObjects) return false;

    m_capacityBytes = maxInstances * 32u;
    if (m_capacityBytes > static_cast<std::size_t>(std::numeric_limits<std::intptr_t>::max())) {
        m_capacityBytes = 0;
        return false;
    }

    auto const genBuffers = proc<GenBuffers>("glGenBuffers");
    auto const deleteBuffers = proc<DeleteBuffers>("glDeleteBuffers");
    auto const bindBuffer = proc<BindBuffer>("glBindBuffer");
    auto const bufferData = proc<BufferData>("glBufferData");
    auto const bufferSubData = proc<BufferSubData>("glBufferSubData");
    auto const mapBufferRange = proc<MapBufferRange>("glMapBufferRange");
    auto const bufferStorage = proc<BufferStorage>("glBufferStorage" "EXT");
    if (!genBuffers || !deleteBuffers || !bindBuffer || !bufferData || !bufferSubData) {
        m_capacityBytes = 0;
        return false;
    }

    ArrayBufferBindingGuard bindingGuard(bindBuffer);
    auto const fenceSync = proc<FenceSync>("glFenceSync");
    auto const clientWaitSync = proc<ClientWaitSync>("glClientWaitSync");
    auto const deleteSync = proc<DeleteSync>("glDeleteSync");
    if (!fenceSync || !clientWaitSync || !deleteSync) {
        m_capacityBytes = 0;
        return false;
    }

    genBuffers(static_cast<GLsizei>(m_buffers.size()), m_buffers.data());
    if (std::any_of(m_buffers.begin(), m_buffers.end(), [](GLuint id) { return id == 0; })) {
        if (std::any_of(m_buffers.begin(), m_buffers.end(), [](GLuint id) { return id != 0; })) {
            deleteBuffers(static_cast<GLsizei>(m_buffers.size()), m_buffers.data());
        }
        m_buffers = {};
        m_capacityBytes = 0;
        return false;
    }

    m_persistent = caps.persistentMapping && bufferStorage && mapBufferRange;
    for (std::size_t i = 0; i < BufferCount; ++i) {
        bindBuffer(ArrayBuffer, m_buffers[i]);
        if (m_persistent) {
            auto const storageFlags = MapWrite | MapPersistent | MapCoherent | DynamicStorage;
            auto const mapFlags = MapWrite | MapPersistent | MapCoherent;
            // Do not let an unsupported/failed immutable allocation disable the
            // stream: recreate the ring as mutable buffers below.
            while (glGetError() != GL_NO_ERROR) {}
            bufferStorage(ArrayBuffer, static_cast<std::intptr_t>(m_capacityBytes), nullptr, storageFlags);
            if (glGetError() == GL_NO_ERROR) {
                m_mapped[i] = mapBufferRange(ArrayBuffer, 0,
                    static_cast<std::intptr_t>(m_capacityBytes), mapFlags);
            }
            if (!m_mapped[i] || glGetError() != GL_NO_ERROR) {
                m_persistent = false;
                break;
            }
        }
        else {
            bufferData(ArrayBuffer, static_cast<std::intptr_t>(m_capacityBytes), nullptr, StreamDraw);
        }
    }

    if (!m_persistent && caps.persistentMapping && bufferStorage && mapBufferRange) {
        // Immutable storage cannot be converted back to mutable storage. Delete
        // any partially initialized persistent objects and rebuild the whole
        // ring with the portable BufferData path.
        deleteBuffers(static_cast<GLsizei>(m_buffers.size()), m_buffers.data());
        m_buffers = {};
        m_mapped = {};
        genBuffers(static_cast<GLsizei>(m_buffers.size()), m_buffers.data());
        if (std::any_of(m_buffers.begin(), m_buffers.end(), [](GLuint id) { return id == 0; })) {
            deleteBuffers(static_cast<GLsizei>(m_buffers.size()), m_buffers.data());
            m_buffers = {};
            m_capacityBytes = 0;
            return false;
        }
        for (auto id : m_buffers) {
            bindBuffer(ArrayBuffer, id);
            bufferData(ArrayBuffer, static_cast<std::intptr_t>(m_capacityBytes), nullptr, StreamDraw);
            if (glGetError() != GL_NO_ERROR) {
                deleteBuffers(static_cast<GLsizei>(m_buffers.size()), m_buffers.data());
                m_buffers = {};
                m_capacityBytes = 0;
                return false;
            }
        }
    }
    m_ready = true;
    return true;
#else
    (void)maxInstances;
    return false;
#endif
}

bool CpuLowOverheadInstanceBuffer::beginFrame() {
#ifdef __ANDROID__
    if (!m_ready || eglGetCurrentContext() == EGL_NO_CONTEXT) return false;
    auto const clientWaitSync = proc<ClientWaitSync>("glClientWaitSync");
    auto const deleteSync = proc<DeleteSync>("glDeleteSync");
    auto const bufferData = proc<BufferData>("glBufferData");
    auto const bindBuffer = proc<BindBuffer>("glBindBuffer");
    if (!clientWaitSync || !deleteSync || !bindBuffer || !bufferData) return false;
    ArrayBufferBindingGuard bindingGuard(bindBuffer);

    // Probe every ring slot, starting after the last one used. A single busy
    // fence must not stall the stream when either of the other slots is free.
    for (std::size_t offset = 1; offset <= BufferCount; ++offset) {
        auto const candidate = (m_current + offset) % BufferCount;
        auto& fence = m_fences[candidate];
        if (fence) {
            auto const status = clientWaitSync(fence, SyncFlushCommands, 0);
            if (status == TimeoutExpired) continue;
            if (status == WaitFailed) {
                // The completion state is unknown: never overwrite this ring
                // while the GPU may still be consuming it.
                m_ready = false;
                return false;
            }
            if (status != AlreadySignaled && status != ConditionSatisfied) continue;
            deleteSync(fence);
            fence = nullptr;
        }

        m_current = candidate;
        if (!m_persistent) {
            bindBuffer(ArrayBuffer, m_buffers[m_current]);
            bufferData(ArrayBuffer, static_cast<std::intptr_t>(m_capacityBytes), nullptr, StreamDraw);
            if (glGetError() != GL_NO_ERROR) {
                m_ready = false;
                return false;
            }
        }
        return true;
    }
    // All slots are still in flight. Skip this sidecar update instead of
    // blocking the render thread or touching GPU-owned memory.
    return false;
#else
    return false;
#endif
}

bool CpuLowOverheadInstanceBuffer::upload(void const* data, std::size_t bytes) {
#ifdef __ANDROID__
    if (!m_ready || !data || bytes == 0 || bytes > m_capacityBytes ||
        eglGetCurrentContext() == EGL_NO_CONTEXT) return false;
    if (m_persistent) {
        if (!m_mapped[m_current]) return false;
        // Coherent persistent mapping exposes CPU writes to subsequent GPU
        // commands without an explicit flush or glBufferSubData staging call.
        std::memcpy(m_mapped[m_current], data, bytes);
        return true;
    }
    auto const bufferSubData = proc<BufferSubData>("glBufferSubData");
    auto const bindBuffer = proc<BindBuffer>("glBindBuffer");
    if (!bindBuffer || !bufferSubData) return false;
    ArrayBufferBindingGuard bindingGuard(bindBuffer);
    bindBuffer(ArrayBuffer, m_buffers[m_current]);
    bufferSubData(ArrayBuffer, 0, static_cast<std::intptr_t>(bytes), data);
    // Do not report a successful upload when the driver rejected the write.
    return glGetError() == GL_NO_ERROR;
#else
    (void)data;
    (void)bytes;
    return false;
#endif
}

void CpuLowOverheadInstanceBuffer::endFrame() {
#ifdef __ANDROID__
    if (!m_ready || eglGetCurrentContext() == EGL_NO_CONTEXT) return;
    auto const fenceSync = proc<FenceSync>("glFenceSync");
    if (!fenceSync) return;
    if (m_fences[m_current]) {
        auto const deleteSync = proc<DeleteSync>("glDeleteSync");
        if (deleteSync) deleteSync(m_fences[m_current]);
    }
    m_fences[m_current] = fenceSync(SyncGpuCommandsComplete, 0);
    if (!m_fences[m_current]) m_ready = false;
#endif
}

void CpuLowOverheadInstanceBuffer::abandonContext() {
    m_buffers = {};
    m_fences = {};
    m_mapped = {};
    m_capacityBytes = 0;
    m_current = 0;
    m_persistent = false;
    m_ready = false;
}

void CpuLowOverheadInstanceBuffer::reset() {
#ifdef __ANDROID__
    if (eglGetCurrentContext() != EGL_NO_CONTEXT) {
        auto const deleteSync = proc<DeleteSync>("glDeleteSync");
        auto const deleteBuffers = proc<DeleteBuffers>("glDeleteBuffers");
        for (auto& fence : m_fences) {
            if (fence && deleteSync) deleteSync(fence);
            fence = nullptr;
        }
        for (std::size_t i = 0; i < BufferCount; ++i) {
            m_mapped[i] = nullptr;
        }
        if (deleteBuffers &&
            std::any_of(m_buffers.begin(), m_buffers.end(), [](GLuint id) { return id != 0; })) {
            deleteBuffers(static_cast<GLsizei>(m_buffers.size()), m_buffers.data());
        }
    }
#endif
    m_buffers = {};
    m_fences = {};
    m_mapped = {};
    m_capacityBytes = 0;
    m_current = 0;
    m_persistent = false;
    m_ready = false;
}

} // namespace bv::render
