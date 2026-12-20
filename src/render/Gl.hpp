#pragma once

#include <Geode/cocos/platform/CCGL.h>
#if __has_include(<EGL/egl.h>)
#include <EGL/egl.h>
#define BV_GL_HAS_EGL_GET_PROC_ADDRESS 1
#endif

namespace bv::render::gl {

    // GLES2 headers do not declare the GLES3 core invalidation entrypoint.
    // Resolve the GLES3 core symbol at runtime; silently skip on GLES2 devices.
    inline void discardFramebufferAttachment(GLenum target, GLenum attachment) {
#if defined(BV_GL_HAS_EGL_GET_PROC_ADDRESS)
        using DiscardProc = void (*)(GLenum, GLsizei, GLenum const*);
        static auto invalidate = reinterpret_cast<DiscardProc>(
            eglGetProcAddress("glInvalidateFramebuffer")
        );
        if (!invalidate) return;
        GLenum const attachments[] = {attachment};
        invalidate(target, 1, attachments);
#else
        // Framebuffer invalidation is an Android GLES optimization. Other
        // Geode targets retain their normal driver-managed attachment lifetime.
        (void)target;
        (void)attachment;
#endif
    }

    // Resolve GLES3 glClearBufferfv dynamically because Geode's shared CCGL
    // header can expose GLES2 declarations only on Android builds.
    // Cache the entrypoint once; the normal GLES3 path performs no state queries.
    inline void clearColorBuffer(GLint drawBuffer, GLfloat const color[4]) {
#if defined(BV_GL_HAS_EGL_GET_PROC_ADDRESS)
        using ClearBufferProc = void (*)(GLenum, GLint, GLfloat const*);
        static auto clearBuffer = reinterpret_cast<ClearBufferProc>(
            eglGetProcAddress("glClearBufferfv")
        );
        if (clearBuffer) {
            clearBuffer(static_cast<GLenum>(0x1800), drawBuffer, color);
            return;
        }
#endif
        // Compatibility fallback for platforms without EGL proc lookup or
        // contexts that do not expose GLES3. Preserve the caller's clear color.
        std::array<GLfloat, 4> previousClearColor = {};
        glGetFloatv(GL_COLOR_CLEAR_VALUE, previousClearColor.data());
        glClearColor(color[0], color[1], color[2], color[3]);
        glClear(GL_COLOR_BUFFER_BIT);
        glClearColor(previousClearColor[0], previousClearColor[1],
            previousClearColor[2], previousClearColor[3]);
    }

    inline void clearErrors() {
        while (glGetError() != GL_NO_ERROR) {}
    }

    inline void configureTexture(GLuint texture) {
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }

    inline bool uploadTexture(
        GLint internalFormat, GLsizei width, GLsizei height, GLenum format, void const* data
    ) {
        clearErrors();
        GLint previousUnpackAlignment = 4;
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &previousUnpackAlignment);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(
            GL_TEXTURE_2D, 0, internalFormat, width, height, 0, format, GL_UNSIGNED_BYTE, data
        );
        auto const uploadError = glGetError();
        glPixelStorei(GL_UNPACK_ALIGNMENT, previousUnpackAlignment);
        return uploadError == GL_NO_ERROR;
    }

    inline bool allocateTexture(GLuint texture, GLsizei width, GLsizei height) {
        glBindTexture(GL_TEXTURE_2D, texture);
        return uploadTexture(GL_RGBA, width, height, GL_RGBA, nullptr);
    }

} // namespace bv::render

#ifndef GL_DEPTH_STENCIL
#define GL_DEPTH_STENCIL 0x84F9
#endif
#ifndef GL_UNSIGNED_INT_24_8
#define GL_UNSIGNED_INT_24_8 0x84FA
#endif
#ifndef GL_DEPTH_STENCIL_ATTACHMENT
#define GL_DEPTH_STENCIL_ATTACHMENT 0x821A
#endif
#ifndef GL_RGBA16F
#define GL_RGBA16F 0x881A
#endif
#ifndef GL_HALF_FLOAT
#define GL_HALF_FLOAT 0x140B
#endif
#ifndef GL_RED
#define GL_RED 0x1903
#endif
#ifndef GL_R32F
#define GL_R32F 0x822E
#endif
#ifndef GL_RG
#define GL_RG 0x8227
#endif
#ifndef GL_RG16F
#define GL_RG16F 0x822F
#endif
