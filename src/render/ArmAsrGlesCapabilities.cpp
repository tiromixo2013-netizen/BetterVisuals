#include "ArmAsrGlesCapabilities.hpp"

#if !defined(__ANDROID__)
namespace bv::render {
ArmAsrGlesCapabilities probeArmAsrGlesCapabilities() { return {}; }
} // namespace bv::render
#else

#include "Gl.hpp"
#include "GlStateGuard.hpp"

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
#ifndef GL_RG32F
#define GL_RG32F 0x8230
#endif
#ifndef GL_MAX_IMAGE_UNITS
#define GL_MAX_IMAGE_UNITS 0x8F38
#endif
#ifndef GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS
#define GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS 0x90EB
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

bool framebufferSupports(GLuint framebuffer, GLuint texture, GLenum internalFormat,
                          GLenum format, GLenum type) {
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(internalFormat),
        1, 1, 0, format, type, nullptr);
    if (glGetError() != GL_NO_ERROR) return false;
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
        GL_TEXTURE_2D, texture, 0);
    return glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}

} // namespace

namespace bv::render {

ArmAsrGlesCapabilities probeArmAsrGlesCapabilities() {
    ArmAsrGlesCapabilities result;
    if (!parseGlesVersion(result.majorVersion, result.minorVersion)) return result;

    glGetIntegerv(GL_MAX_DRAW_BUFFERS, &result.maxDrawBuffers);
    glGetIntegerv(GL_MAX_COLOR_ATTACHMENTS, &result.maxColorAttachments);
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &result.maxTextureUnits);

    auto const version31 = result.majorVersion > 3 ||
        (result.majorVersion == 3 && result.minorVersion >= 1);
    if (version31) {
        glGetIntegerv(GL_MAX_IMAGE_UNITS, &result.maxImageUnits);
        glGetIntegerv(GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS, &result.maxComputeInvocations);
        result.computeShaders = result.maxComputeInvocations >= 64;
        result.imageLoadStore = result.maxImageUnits > 0;
    }

    GlStateGuard state;
    // The guard tracks texture bindings on units 0..2. Probe on unit 0 so
    // restoring the guard also restores the texture binding we modify.
    glActiveTexture(GL_TEXTURE0);
    while (glGetError() != GL_NO_ERROR) {}
    GLuint framebuffer = 0;
    std::array<GLuint, 4> textures{};
    glGenFramebuffers(1, &framebuffer);
    glGenTextures(static_cast<GLsizei>(textures.size()), textures.data());
    if (!framebuffer || textures[0] == 0 || textures[1] == 0 ||
        textures[2] == 0 || textures[3] == 0) {
        if (framebuffer) glDeleteFramebuffers(1, &framebuffer);
        glDeleteTextures(static_cast<GLsizei>(textures.size()), textures.data());
        return result;
    }

    result.r32fRenderable = framebufferSupports(
        framebuffer, textures[0], GL_R32F, GL_RED, GL_FLOAT);
    result.rg32fRenderable = framebufferSupports(
        framebuffer, textures[1], GL_RG32F, GL_RG, GL_FLOAT);
    result.rgba16fRenderable = framebufferSupports(
        framebuffer, textures[2], GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT);

    if (result.maxDrawBuffers >= 4 && result.maxColorAttachments >= 4) {
        std::array<GLenum, 4> attachments = {
            GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1,
            GL_COLOR_ATTACHMENT2, GL_COLOR_ATTACHMENT3
        };
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        for (std::size_t i = 0; i < attachments.size(); ++i) {
            glBindTexture(GL_TEXTURE_2D, textures[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0,
                GL_RGBA, GL_HALF_FLOAT, nullptr);
            glFramebufferTexture2D(GL_FRAMEBUFFER, attachments[i],
                GL_TEXTURE_2D, textures[i], 0);
        }
        result.fourTargetFramebuffer =
            glGetError() == GL_NO_ERROR &&
            glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }

    glDeleteTextures(static_cast<GLsizei>(textures.size()), textures.data());
    glDeleteFramebuffers(1, &framebuffer);
    return result;
}

} // namespace bv::render

#endif // defined(__ANDROID__)
