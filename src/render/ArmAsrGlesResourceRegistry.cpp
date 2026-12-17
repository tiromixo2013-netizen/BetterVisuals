#include "ArmAsrGlesResourceRegistry.hpp"
#include "GlStateGuard.hpp"

#include <limits>
#include <algorithm>
#include <cstddef>

#ifndef GL_UNIFORM_BUFFER_BINDING
#define GL_UNIFORM_BUFFER_BINDING 0x8A28
#endif
#ifndef GL_SHADER_STORAGE_BUFFER_BINDING
#define GL_SHADER_STORAGE_BUFFER_BINDING 0x90D3
#endif
#ifndef GL_RED
#define GL_RED 0x1903
#endif
#ifndef GL_RED_INTEGER
#define GL_RED_INTEGER 0x8D94
#endif
#ifndef GL_RG
#define GL_RG 0x8227
#endif
#ifndef GL_RGB
#define GL_RGB 0x1907
#endif
#ifndef GL_SHORT
#define GL_SHORT 0x1402
#endif


namespace bv::render {

ArmAsrGlesResourceRegistry::~ArmAsrGlesResourceRegistry() {
    clear();
}

ArmAsrResourceHandle ArmAsrGlesResourceRegistry::nextHandle() {
    // Skip zero (the invalid handle) and any still-live handle after wraparound.
    for (std::uint64_t attempts = 0;
         attempts < std::numeric_limits<ArmAsrResourceHandle>::max(); ++attempts) {
        auto handle = m_nextHandle++;
        if (m_nextHandle == 0) m_nextHandle = 1;
        if (handle != 0 && !m_resources.contains(handle)) return handle;
    }
    return 0;
}

namespace {
std::size_t textureBytesPerPixel(GLenum format, GLenum type) {
    if (type == 0x8C3B /* GL_UNSIGNED_INT_10F_11F_11F_REV */) return 4;
    std::size_t channels = 0;
    switch (format) {
        case GL_RED:
        case GL_RED_INTEGER: channels = 1; break;
        case GL_RG: channels = 2; break;
        case GL_RGB: channels = 3; break;
        case GL_RGBA: channels = 4; break;
        default: return 0;
    }
    if (type == GL_UNSIGNED_BYTE) return channels;
    if (type == GL_SHORT || type == GL_HALF_FLOAT) return channels * 2;
    if (type == GL_UNSIGNED_INT || type == GL_FLOAT) return channels * 4;
    return 0;
}
}

ArmAsrResourceHandle ArmAsrGlesResourceRegistry::create(
    const ArmAsrGlesResourceDesc& desc,
    const void* initialData,
    std::size_t initialDataSize
) {
    if ((initialData == nullptr) != (initialDataSize == 0)) return 0;
    if (desc.kind == ArmAsrResourceKind::Texture2D) {
        if (desc.width <= 0 || desc.height <= 0 || desc.mipLevels <= 0 || desc.mipLevels > 16) return 0;
        if (initialData) {
            auto const pixelBytes = textureBytesPerPixel(desc.format, desc.type);
            if (!pixelBytes) return 0;
            auto const required = static_cast<std::uint64_t>(desc.width) *
                static_cast<std::uint64_t>(desc.height) * pixelBytes;
            if (required > initialDataSize) return 0;
        }
    } else if (desc.bufferSize <= 0 ||
               (initialData && initialDataSize < static_cast<std::size_t>(desc.bufferSize))) {
        return 0;
    }

    while (glGetError() != GL_NO_ERROR) {}
    GlStateGuard state;
    GLuint object = 0;
    bool allocationSucceeded = true;
    if (desc.kind == ArmAsrResourceKind::Texture2D) {
        auto maxLevels = 1;
        for (auto dimension = std::max(desc.width, desc.height); dimension > 1; dimension >>= 1)
            ++maxLevels;
        if (desc.mipLevels > maxLevels) return 0;
        glActiveTexture(GL_TEXTURE0);
        glGenTextures(1, &object);
        if (!object) return 0;
        glBindTexture(GL_TEXTURE_2D, object);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        for (GLint level = 0; level < desc.mipLevels; ++level) {
            auto const levelWidth = std::max<GLsizei>(1, desc.width >> level);
            auto const levelHeight = std::max<GLsizei>(1, desc.height >> level);
            auto const* levelData = level == 0 ? initialData : nullptr;
            glTexImage2D(GL_TEXTURE_2D, level, static_cast<GLint>(desc.internalFormat),
                levelWidth, levelHeight, 0, desc.format, desc.type, levelData);
            if (glGetError() != GL_NO_ERROR) { allocationSucceeded = false; break; }
        }
    } else {
        GLenum bindingQuery = 0;
        if (desc.bufferTarget == GL_ARRAY_BUFFER) bindingQuery = GL_ARRAY_BUFFER_BINDING;
        else if (desc.bufferTarget == GL_UNIFORM_BUFFER) bindingQuery = GL_UNIFORM_BUFFER_BINDING;
        else if (desc.bufferTarget == GL_SHADER_STORAGE_BUFFER) bindingQuery = GL_SHADER_STORAGE_BUFFER_BINDING;
        if (!bindingQuery) return 0;
        GLint previousBinding = 0;
        glGetIntegerv(bindingQuery, &previousBinding);
        glGenBuffers(1, &object);
        if (!object) return 0;
        glBindBuffer(desc.bufferTarget, object);
        glBufferData(desc.bufferTarget, desc.bufferSize, initialData, desc.usage);
        glBindBuffer(desc.bufferTarget, static_cast<GLuint>(previousBinding));
    }

    if (!allocationSucceeded || glGetError() != GL_NO_ERROR) {
        if (desc.kind == ArmAsrResourceKind::Texture2D) glDeleteTextures(1, &object);
        else glDeleteBuffers(1, &object);
        return 0;
    }

    auto handle = nextHandle();
    if (!handle) {
        if (desc.kind == ArmAsrResourceKind::Texture2D) glDeleteTextures(1, &object);
        else glDeleteBuffers(1, &object);
        return 0;
    }
    m_resources.emplace(handle, ArmAsrGlesResource{desc, object, true});
    return handle;
}

ArmAsrResourceHandle ArmAsrGlesResourceRegistry::registerExternal(
    const ArmAsrGlesResourceDesc& desc, GLuint object
) {
    if (!object) return 0;
    auto handle = nextHandle();
    if (!handle) return 0;
    m_resources.emplace(handle, ArmAsrGlesResource{desc, object, false});
    return handle;
}

const ArmAsrGlesResource* ArmAsrGlesResourceRegistry::find(
    ArmAsrResourceHandle handle
) const {
    auto const it = m_resources.find(handle);
    return it == m_resources.end() ? nullptr : &it->second;
}

bool ArmAsrGlesResourceRegistry::destroy(ArmAsrResourceHandle handle) {
    auto const it = m_resources.find(handle);
    if (it == m_resources.end()) return false;
    auto const resource = it->second;
    if (resource.owned) {
        if (resource.desc.kind == ArmAsrResourceKind::Texture2D)
            glDeleteTextures(1, &resource.object);
        else
            glDeleteBuffers(1, &resource.object);
    }
    m_resources.erase(it);
    return true;
}

void ArmAsrGlesResourceRegistry::clear() {
    for (auto const& [handle, resource] : m_resources) {
        (void)handle;
        if (!resource.owned) continue;
        if (resource.desc.kind == ArmAsrResourceKind::Texture2D)
            glDeleteTextures(1, &resource.object);
        else
            glDeleteBuffers(1, &resource.object);
    }
    m_resources.clear();
}

} // namespace bv::render
