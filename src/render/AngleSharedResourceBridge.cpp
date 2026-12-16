#include "AngleSharedResourceBridge.hpp"

#if defined(GEODE_IS_ANDROID)
#include <GLES2/gl2ext.h>
#include <unistd.h>
#include <dlfcn.h>

#ifndef EGL_NATIVE_BUFFER_ANDROID
#define EGL_NATIVE_BUFFER_ANDROID 0x3140
#endif
#ifndef EGL_SYNC_NATIVE_FENCE_ANDROID
#define EGL_SYNC_NATIVE_FENCE_ANDROID 0x3144
#endif
#ifndef EGL_SYNC_NATIVE_FENCE_FD_ANDROID
#define EGL_SYNC_NATIVE_FENCE_FD_ANDROID 0x3145
#endif
#ifndef EGL_NO_NATIVE_FENCE_FD_ANDROID
#define EGL_NO_NATIVE_FENCE_FD_ANDROID -1
#endif
#ifndef EGL_IMAGE_PRESERVED_KHR
#define EGL_IMAGE_PRESERVED_KHR 0x30D2
#endif
#ifndef EGL_GL_TEXTURE_2D_KHR
#define EGL_GL_TEXTURE_2D_KHR 0x30B1
#endif
#ifndef EGL_GL_TEXTURE_LEVEL_KHR
#define EGL_GL_TEXTURE_LEVEL_KHR 0x30BC
#endif

namespace bv::render {
namespace {
template <class T> T eglProc(char const* name) {
    return reinterpret_cast<T>(eglGetProcAddress(name));
}
using AHardwareBufferAllocateFn = int (*)(const AHardwareBuffer_Desc*, AHardwareBuffer**);
using AHardwareBufferReleaseFn = void (*)(AHardwareBuffer*);
AHardwareBufferAllocateFn hardwareBufferAllocate() {
    static auto fn = reinterpret_cast<AHardwareBufferAllocateFn>(
        dlsym(RTLD_DEFAULT, "AHardwareBuffer_allocate"));
    return fn;
}
AHardwareBufferReleaseFn hardwareBufferRelease() {
    static auto fn = reinterpret_cast<AHardwareBufferReleaseFn>(
        dlsym(RTLD_DEFAULT, "AHardwareBuffer_release"));
    return fn;
}
}

AngleSharedResourceBridge::~AngleSharedResourceBridge() {
    reset();
}

bool AngleSharedResourceBridge::supportsEglImageTargetTexture() {
    return eglProc<ImageTargetTextureFn>("glEGLImageTargetTexture2DOES") != nullptr;
}

bool AngleSharedResourceBridge::createRgba8(EGLDisplay display, uint32_t width, uint32_t height) {
    return create(display, width, height, AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM, false);
}

bool AngleSharedResourceBridge::createRgba16f(EGLDisplay display, uint32_t width, uint32_t height) {
return create(display, width, height, AHARDWAREBUFFER_FORMAT_R16G16B16A16_FLOAT, false);
}

bool AngleSharedResourceBridge::createRgba16fCompute(EGLDisplay display, uint32_t width, uint32_t height) {
    return create(display, width, height, AHARDWAREBUFFER_FORMAT_R16G16B16A16_FLOAT, true);
}

bool AngleSharedResourceBridge::create(
    EGLDisplay display, uint32_t width, uint32_t height, uint32_t format, bool compute
) {
    reset();
    if (display == EGL_NO_DISPLAY || !width || !height ||
        !eglGetCurrentContext() || eglGetCurrentDisplay() != display) return false;

    auto getClientBuffer = eglProc<GetNativeClientBufferFn>("eglGetNativeClientBufferANDROID");
    auto createImage = eglProc<CreateImageFn>("eglCreateImageKHR");
    auto imageTarget = eglProc<ImageTargetTextureFn>("glEGLImageTargetTexture2DOES");
    auto destroyImage = eglProc<DestroyImageFn>("eglDestroyImageKHR");
    if (!getClientBuffer || !createImage || !imageTarget || !destroyImage) return false;

    m_display = display;
    AHardwareBuffer_Desc desc{};
    desc.width = width;
    desc.height = height;
    desc.layers = 1;
    desc.format = format;
    desc.usage = AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE |
                 AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT;
    if (compute) desc.usage |= AHARDWAREBUFFER_USAGE_GPU_DATA_BUFFER;
    desc.stride = 0;
    desc.rfu0 = 0;
    desc.rfu1 = 0;
    auto allocateBuffer = hardwareBufferAllocate();
    if (!allocateBuffer || allocateBuffer(&desc, &m_buffer) != 0 || !m_buffer) {
        m_buffer = nullptr;
        return false;
    }

    EGLClientBuffer clientBuffer = getClientBuffer(m_buffer);
    if (!clientBuffer) {
        reset();
        return false;
    }
    const EGLint imageAttrs[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
    m_image = createImage(display, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID,
                          clientBuffer, imageAttrs);
    if (m_image == EGL_NO_IMAGE_KHR) {
        reset();
        return false;
    }

    glGenTextures(1, &m_texture);
    m_ownsTexture = m_texture != 0;
    glBindTexture(GL_TEXTURE_2D, m_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    imageTarget(GL_TEXTURE_2D, reinterpret_cast<GLeglImageOES>(m_image));
    if (glGetError() != GL_NO_ERROR) {
        reset();
        return false;
    }
    m_width = width;
    m_height = height;
    m_ownsTexture = true;
    m_display = display;
    return true;
}

bool AngleSharedResourceBridge::createFromGlTexture(EGLDisplay display, GLuint texture) {
    reset();
    EGLContext context = eglGetCurrentContext();
    if (display == EGL_NO_DISPLAY || context == EGL_NO_CONTEXT ||
        eglGetCurrentDisplay() != display || texture == 0)
        return false;
    auto createImage = eglProc<CreateImageFn>("eglCreateImageKHR");
    auto destroyImage = eglProc<DestroyImageFn>("eglDestroyImageKHR");
    if (!createImage || !destroyImage) return false;
    const EGLint attrs[] = {
        EGL_GL_TEXTURE_LEVEL_KHR, 0,
        EGL_IMAGE_PRESERVED_KHR, EGL_TRUE,
        EGL_NONE
    };
    auto clientBuffer = reinterpret_cast<EGLClientBuffer>(
        static_cast<std::uintptr_t>(texture));
    EGLImageKHR image = createImage(display, context, EGL_GL_TEXTURE_2D_KHR,
                                    clientBuffer, attrs);
    if (image == EGL_NO_IMAGE_KHR) return false;
    m_display = display;
    m_image = image;
    m_texture = texture;
    m_ownsTexture = false;
    return true;
}

void AngleSharedResourceBridge::abandonContext() {
    m_texture = 0;
    m_ownsTexture = false;
    if (m_image != EGL_NO_IMAGE_KHR) {
        auto destroyImage = eglProc<DestroyImageFn>("eglDestroyImageKHR");
        if (destroyImage && m_display != EGL_NO_DISPLAY)
            (void)destroyImage(m_display, m_image);
        m_image = EGL_NO_IMAGE_KHR;
    }
    if (m_buffer) {
        if (auto releaseBuffer = hardwareBufferRelease()) releaseBuffer(m_buffer);
        m_buffer = nullptr;
    }
    m_width = m_height = 0;
    m_display = EGL_NO_DISPLAY;
}

void AngleSharedResourceBridge::reset() {
    if (m_texture && m_ownsTexture) glDeleteTextures(1, &m_texture);
    m_texture = 0;
    m_ownsTexture = false;
    if (m_image != EGL_NO_IMAGE_KHR) {
        auto destroyImage = eglProc<DestroyImageFn>("eglDestroyImageKHR");
        if (destroyImage && m_display != EGL_NO_DISPLAY)
            (void)destroyImage(m_display, m_image);
        m_image = EGL_NO_IMAGE_KHR;
    }
    if (m_buffer) {
        if (auto releaseBuffer = hardwareBufferRelease()) releaseBuffer(m_buffer);
        m_buffer = nullptr;
    }
    m_width = m_height = 0;
    m_display = EGL_NO_DISPLAY;
}

int AngleSharedResourceBridge::exportNativeFenceFd() const {
    if (!valid() || m_display == EGL_NO_DISPLAY) return -1;
    auto createSync = eglProc<CreateSyncFn>("eglCreateSyncKHR");
    auto destroySync = eglProc<DestroySyncFn>("eglDestroySyncKHR");
    auto dupFence = eglProc<DupNativeFenceFn>("eglDupNativeFenceFDANDROID");
    if (!createSync || !destroySync || !dupFence) return -1;

    const EGLint attrs[] = {EGL_SYNC_NATIVE_FENCE_FD_ANDROID,
                            EGL_NO_NATIVE_FENCE_FD_ANDROID, EGL_NONE};
    EGLSyncKHR sync = createSync(m_display, EGL_SYNC_NATIVE_FENCE_ANDROID, attrs);
    if (sync == EGL_NO_SYNC_KHR) return -1;
    glFlush();
    EGLint fd = dupFence(m_display, sync);
    (void)destroySync(m_display, sync);
    return fd >= 0 ? fd : -1;
}

bool AngleSharedResourceBridge::waitNativeFenceFd(int fd) const {
    if (fd < 0 || m_display == EGL_NO_DISPLAY) {
        if (fd >= 0) close(fd);
        return false;
    }
    auto createSync = eglProc<CreateSyncFn>("eglCreateSyncKHR");
    auto destroySync = eglProc<DestroySyncFn>("eglDestroySyncKHR");
    auto waitSync = eglProc<WaitSyncFn>("eglWaitSyncKHR");
    if (!createSync || !destroySync || !waitSync) {
        close(fd);
        return false;
    }
    const EGLint attrs[] = {EGL_SYNC_NATIVE_FENCE_FD_ANDROID, fd, EGL_NONE};
    EGLSyncKHR sync = createSync(m_display, EGL_SYNC_NATIVE_FENCE_ANDROID, attrs);
    if (sync == EGL_NO_SYNC_KHR) {
        close(fd);
        return false;
    }
    // eglCreateSyncKHR takes ownership of fd when creation succeeds.
    EGLint result = waitSync(m_display, sync, 0);
    (void)destroySync(m_display, sync);
    return result == EGL_TRUE;
}

} // namespace bv::render
#endif
