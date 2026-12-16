#pragma once

#if defined(GEODE_IS_ANDROID)
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <android/hardware_buffer.h>
#include <cstdint>

namespace bv::render {

// AHardwareBuffer-backed texture imported into the current ANGLE GLES context.
// The AHardwareBuffer is the shared allocation; EGLImage is its ANGLE-side view.
// All create/destroy/texture operations require the owning EGL context current.
class AngleSharedResourceBridge final {
public:
    AngleSharedResourceBridge() = default;
    ~AngleSharedResourceBridge();
    AngleSharedResourceBridge(const AngleSharedResourceBridge&) = delete;
    AngleSharedResourceBridge& operator=(const AngleSharedResourceBridge&) = delete;

    static bool supportsEglImageTargetTexture();
    bool createRgba8(EGLDisplay display, uint32_t width, uint32_t height);
    bool createRgba16f(EGLDisplay display, uint32_t width, uint32_t height);
    bool createRgba16fCompute(EGLDisplay display, uint32_t width, uint32_t height);
    // Wrap an existing GLES texture in an EGLImage for ANGLE Vulkan export.
    // The texture remains owned by its original renderer.
    bool createFromGlTexture(EGLDisplay display, GLuint texture);
    void reset();
    // Drop GL names after EGL context loss without issuing GL deletes in the replacement context.
    void abandonContext();

    GLuint texture() const { return m_texture; }
    uint32_t width() const { return m_width; }
    uint32_t height() const { return m_height; }
    AHardwareBuffer* hardwareBuffer() const { return m_buffer; }
    EGLImageKHR eglImage() const { return m_image; }
    bool valid() const { return m_image != EGL_NO_IMAGE_KHR && m_texture != 0; }

    // Inserts a native fence after prior ANGLE/GLES work and returns an owned FD.
    // Caller must close the returned FD.
    int exportNativeFenceFd() const;
    // Imports an owned native-fence FD, waits in EGL, then destroys the EGL sync.
    // Ownership of fd is transferred to this method.
    bool waitNativeFenceFd(int fd) const;

private:
    bool create(EGLDisplay display, uint32_t width, uint32_t height, uint32_t format, bool compute = false);
    using GetNativeClientBufferFn = EGLClientBuffer (EGLAPIENTRYP)(const AHardwareBuffer*);
    using CreateImageFn = EGLImageKHR (EGLAPIENTRYP)(EGLDisplay, EGLContext, EGLenum, EGLClientBuffer, const EGLint*);
    using DestroyImageFn = EGLBoolean (EGLAPIENTRYP)(EGLDisplay, EGLImageKHR);
    using ImageTargetTextureFn = void (GL_APIENTRYP)(GLenum, GLeglImageOES);
    using CreateSyncFn = EGLSyncKHR (EGLAPIENTRYP)(EGLDisplay, EGLenum, const EGLint*);
    using DestroySyncFn = EGLBoolean (EGLAPIENTRYP)(EGLDisplay, EGLSyncKHR);
    using DupNativeFenceFn = EGLint (EGLAPIENTRYP)(EGLDisplay, EGLSyncKHR);
    using WaitSyncFn = EGLint (EGLAPIENTRYP)(EGLDisplay, EGLSyncKHR, EGLint);

    EGLDisplay m_display = EGL_NO_DISPLAY;
    AHardwareBuffer* m_buffer = nullptr;
    EGLImageKHR m_image = EGL_NO_IMAGE_KHR;
    GLuint m_texture = 0;
    uint32_t m_width = 0;
    uint32_t m_height = 0;
    bool m_ownsTexture = false;
};

} // namespace bv::render
#endif
