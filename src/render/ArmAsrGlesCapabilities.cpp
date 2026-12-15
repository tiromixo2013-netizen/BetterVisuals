#include "ArmAsrGlesCapabilities.hpp"

#include "Gl.hpp"
#include "GlStateGuard.hpp"

#include <algorithm>
#include <array>
#include <string_view>

#ifndef GL_MAX_DRAW_BUFFERS
#define GL_MAX_DRAW_BUFFERS 0x8824
#endif
#ifndef GL_MAX_COLOR_ATTACHMENTS
#define GL_MAX_COLOR_ATTACHMENTS 0x8CDF
#endif
#ifndef GL_COLOR_ATTACHMENT1
#define GL_COLOR_ATTACHMENT1 0x8CE1
#endif
#ifndef GL_COLOR_ATTACHMENT2
#define GL_COLOR_ATTACHMENT2 0x8CE2
#endif
#ifndef GL_COLOR_ATTACHMENT3
#define GL_COLOR_ATTACHMENT3 0x8CE3
#endif
#ifndef GL_R8
#define GL_R8 0x8229
#endif
#ifndef GL_RG8
#define GL_RG8 0x822B
#endif
#ifndef GL_RGBA8
#define GL_RGBA8 0x8058
#endif
#ifndef GL_R16F
#define GL_R16F 0x822D
#endif
#ifndef GL_RG16F
#define GL_RG16F 0x822F
#endif
#ifndef GL_RGBA16F
#define GL_RGBA16F 0x881A
#endif
#ifndef GL_R32F
#define GL_R32F 0x822E
#endif
#ifndef GL_RG32F
#define GL_RG32F 0x8230
#endif
#ifndef GL_RGBA32F
#define GL_RGBA32F 0x8814
#endif
#ifndef GL_R8UI
#define GL_R8UI 0x8232
#endif
#ifndef GL_R32UI
#define GL_R32UI 0x8236
#endif
#ifndef GL_RED_INTEGER
#define GL_RED_INTEGER 0x8D94
#endif
#ifndef GL_MAX_IMAGE_UNITS
#define GL_MAX_IMAGE_UNITS 0x8F38
#endif
#ifndef GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS
#define GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS 0x90EB
#endif
#ifndef GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS
#define GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS 0x90DD
#endif
#ifndef GL_MAX_UNIFORM_BUFFER_BINDINGS
#define GL_MAX_UNIFORM_BUFFER_BINDINGS 0x8A2F
#endif
#ifndef GL_MAX_UNIFORM_BLOCK_SIZE
#define GL_MAX_UNIFORM_BLOCK_SIZE 0x8A30
#endif
#ifndef GL_MAX_SHADER_STORAGE_BLOCK_SIZE
#define GL_MAX_SHADER_STORAGE_BLOCK_SIZE 0x90DE
#endif
#ifndef GL_MAX_UNIFORM_BLOCK_SIZE
#define GL_MAX_UNIFORM_BLOCK_SIZE 0x8A30
#endif
#ifndef GL_NUM_EXTENSIONS
#define GL_NUM_EXTENSIONS 0x821D
#endif

namespace {

bool parseGlesVersion(GLint& major, GLint& minor) {
    auto const* raw = reinterpret_cast<char const*>(glGetString(GL_VERSION));
    if (!raw) return false;
    std::string_view version(raw);
    auto const marker = version.find("OpenGL ES ");
    if (marker == std::string_view::npos) return false;
    version.remove_prefix(marker + 10);
    if (version.size() < 3 || version[0] < '0' || version[0] > '9' ||
        version[1] != '.' || version[2] < '0' || version[2] > '9') return false;
    major = version[0] - '0';
    minor = version[2] - '0';
    return true;
}

bool hasExtension(const char* extensions, std::string_view name) {
    if (!extensions || name.empty()) return false;
    std::string_view list(extensions);
    std::size_t position = 0;
    while ((position = list.find(name, position)) != std::string_view::npos) {
        const bool left = position == 0 || list[position - 1] == ' ';
        const auto end = position + name.size();
        const bool right = end == list.size() || list[end] == ' ';
        if (left && right) return true;
        position = end;
    }
    return false;
}

bool framebufferSupports(GLuint framebuffer, GLuint texture, GLenum internalFormat,
                          GLenum format, GLenum type) {
    bv::render::gl::clearErrors();
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(internalFormat),
        1, 1, 0, format, type, nullptr);
    if (glGetError() != GL_NO_ERROR) return false;
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
        GL_TEXTURE_2D, texture, 0);
    return glGetError() == GL_NO_ERROR &&
        glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}

#if defined(BV_GL_HAS_EGL_GET_PROC_ADDRESS)
using DrawBuffersProc = void (GL_APIENTRY *)(GLsizei, const GLenum*);
DrawBuffersProc resolveDrawBuffers() {
    return reinterpret_cast<DrawBuffersProc>(eglGetProcAddress("glDrawBuffers"));
}
#endif

} // namespace

namespace bv::render {

ArmAsrGlesCapabilities probeArmAsrGlesCapabilities() {
    ArmAsrGlesCapabilities result;
    if (!parseGlesVersion(result.majorVersion, result.minorVersion)) return result;

    auto const* extensions = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    result.colorBufferFloat = hasExtension(extensions, "GL_EXT_color_buffer_float");
    result.colorBufferHalfFloat = hasExtension(extensions, "GL_EXT_color_buffer_half_float");
    result.floatLinearFiltering = hasExtension(extensions, "GL_OES_texture_float_linear");
    result.halfFloatLinearFiltering = hasExtension(extensions, "GL_OES_texture_half_float_linear");
    result.explicitFloat16Arithmetic = hasExtension(extensions, "GL_EXT_shader_explicit_arithmetic_types_float16");
    result.disjointTimerQuery = hasExtension(extensions, "GL_EXT_disjoint_timer_query");
    result.textureStorage = hasExtension(extensions, "GL_EXT_texture_storage") ||
        result.majorVersion >= 3;
    result.bufferStorage = hasExtension(extensions, "GL_EXT_buffer_storage");
    result.astcLdr = hasExtension(extensions, "GL_KHR_texture_compression_astc_ldr");
    result.etc2 = result.majorVersion >= 3 ||
        hasExtension(extensions, "GL_OES_compressed_ETC2_RGB8_texture");
    result.s3tc = hasExtension(extensions, "GL_EXT_texture_compression_s3tc") ||
        hasExtension(extensions, "GL_EXT_texture_compression_dxt1");
    result.eglImage = hasExtension(extensions, "GL_OES_EGL_image") ||
        hasExtension(extensions, "GL_EXT_EGL_image_storage");

    glGetIntegerv(GL_MAX_DRAW_BUFFERS, &result.maxDrawBuffers);
    glGetIntegerv(GL_MAX_COLOR_ATTACHMENTS, &result.maxColorAttachments);
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &result.maxTextureUnits);
    glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &result.maxCombinedTextureUnits);
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &result.maxTextureSize);
    glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &result.maxRenderbufferSize);

    const bool version31 = result.majorVersion > 3 ||
        (result.majorVersion == 3 && result.minorVersion >= 1);
    if (version31) {
        glGetIntegerv(GL_MAX_IMAGE_UNITS, &result.maxImageUnits);
        glGetIntegerv(GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS, &result.maxComputeInvocations);
        glGetIntegerv(GL_MAX_UNIFORM_BUFFER_BINDINGS, &result.maxUniformBufferBindings);
        glGetIntegerv(GL_MAX_UNIFORM_BLOCK_SIZE, &result.maxUniformBlockSize);
        glGetIntegerv(GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS, &result.maxStorageBufferBindings);
        glGetIntegerv(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &result.maxStorageBlockSize);
        result.computeShaders = result.maxComputeInvocations >= 64;
        result.imageLoadStore = result.maxImageUnits > 0;
    }

    // Sized single/dual-channel formats and MRT probing require GLES 3.x.
    // Do not issue these enums on an older context.
    if (result.majorVersion < 3) return result;

    GlStateGuard state;
    glActiveTexture(GL_TEXTURE0);
    gl::clearErrors();

    constexpr std::size_t formatCount = 14;
    GLuint framebuffer = 0;
    std::array<GLuint, formatCount> textures{};
    glGenFramebuffers(1, &framebuffer);
    glGenTextures(static_cast<GLsizei>(textures.size()), textures.data());
    if (!framebuffer || std::any_of(textures.begin(), textures.end(),
            [](GLuint texture) { return texture == 0; })) {
        if (framebuffer) glDeleteFramebuffers(1, &framebuffer);
        glDeleteTextures(static_cast<GLsizei>(textures.size()), textures.data());
        return result;
    }

    result.r8Renderable = framebufferSupports(framebuffer, textures[0], GL_R8, GL_RED, GL_UNSIGNED_BYTE);
    result.rg8Renderable = framebufferSupports(framebuffer, textures[1], GL_RG8, GL_RG, GL_UNSIGNED_BYTE);
    result.rgba8Renderable = framebufferSupports(framebuffer, textures[2], GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE);
    result.r16fRenderable = framebufferSupports(framebuffer, textures[3], GL_R16F, GL_RED, GL_HALF_FLOAT);
    result.rg16fRenderable = framebufferSupports(framebuffer, textures[4], GL_RG16F, GL_RG, GL_HALF_FLOAT);
    result.rgba16fRenderable = framebufferSupports(framebuffer, textures[5], GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT);
    result.r32fRenderable = framebufferSupports(framebuffer, textures[6], GL_R32F, GL_RED, GL_FLOAT);
    result.rg32fRenderable = framebufferSupports(framebuffer, textures[7], GL_RG32F, GL_RG, GL_FLOAT);
    result.rgba32fRenderable = framebufferSupports(framebuffer, textures[8], GL_RGBA32F, GL_RGBA, GL_FLOAT);
    result.r8uiRenderable = framebufferSupports(framebuffer, textures[9], GL_R8UI, GL_RED_INTEGER, GL_UNSIGNED_BYTE);
    result.r32uiRenderable = framebufferSupports(framebuffer, textures[10], GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT);

    if (result.maxDrawBuffers >= 4 && result.maxColorAttachments >= 4 &&
        result.rgba16fRenderable) {
        constexpr std::array<GLenum, 4> attachments = {
            GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1,
            GL_COLOR_ATTACHMENT2, GL_COLOR_ATTACHMENT3
        };
#if defined(BV_GL_HAS_EGL_GET_PROC_ADDRESS)
        auto const drawBuffers = resolveDrawBuffers();
        if (drawBuffers) {
            gl::clearErrors();
            glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
            drawBuffers(static_cast<GLsizei>(attachments.size()), attachments.data());
            for (std::size_t i = 0; i < attachments.size(); ++i) {
            const GLuint texture = i < 3 ? textures[11 + i] : textures[5];
            glBindTexture(GL_TEXTURE_2D, texture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0,
                GL_RGBA, GL_HALF_FLOAT, nullptr);
            glFramebufferTexture2D(GL_FRAMEBUFFER, attachments[i],
                GL_TEXTURE_2D, texture, 0);
        }
            result.fourTargetFramebuffer =
                glGetError() == GL_NO_ERROR &&
                glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        }
#endif
    }

    glDeleteTextures(static_cast<GLsizei>(textures.size()), textures.data());
    glDeleteFramebuffers(1, &framebuffer);
    return result;
}

} // namespace bv::render
