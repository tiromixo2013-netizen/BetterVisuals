#include "ArmAsrFfxmResourceBridge.hpp"

#include "Gl.hpp"
#include "GlStateGuard.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <vector>

#ifndef GL_RGBA32F
#define GL_RGBA32F 0x8814
#endif
#ifndef GL_RG32F
#define GL_RG32F 0x8230
#endif
#ifndef GL_RG16F
#define GL_RG16F 0x822F
#endif
#ifndef GL_R16F
#define GL_R16F 0x822D
#endif
#ifndef GL_R32UI
#define GL_R32UI 0x8236
#endif
#ifndef GL_R8UI
#define GL_R8UI 0x8232
#endif
#ifndef GL_RGBA8
#define GL_RGBA8 0x8058
#endif
#ifndef GL_RED_INTEGER
#define GL_RED_INTEGER 0x8D94
#endif
#ifndef GL_UNIFORM_BUFFER_BINDING
#define GL_UNIFORM_BUFFER_BINDING 0x8A28
#endif
#ifndef GL_SHADER_STORAGE_BUFFER_BINDING
#define GL_SHADER_STORAGE_BUFFER_BINDING 0x90D3
#endif

namespace bv::render {

bool ArmAsrFfxmResourceBridge::convertFormat(
    arm::FfxmSurfaceFormat format, ArmAsrGlesResourceDesc& out,
    bool applyGlesWorkarounds
) {
    switch (format) {
        case arm::FFXM_SURFACE_FORMAT_R32G32B32A32_FLOAT:
            out.internalFormat = GL_RGBA32F; out.format = GL_RGBA; out.type = GL_FLOAT; return true;
        case arm::FFXM_SURFACE_FORMAT_R16G16B16A16_FLOAT:
            out.internalFormat = GL_RGBA16F; out.format = GL_RGBA; out.type = GL_HALF_FLOAT; return true;
        case arm::FFXM_SURFACE_FORMAT_R11G11B10_FLOAT:
            // GLES fallback for FSR2 Balanced/Performance internal color targets.
            out.internalFormat = GL_RGBA16F; out.format = GL_RGBA; out.type = GL_HALF_FLOAT; return true;
        case arm::FFXM_SURFACE_FORMAT_R32G32_FLOAT:
            out.internalFormat = GL_RG32F; out.format = GL_RG; out.type = GL_FLOAT; return true;
        case arm::FFXM_SURFACE_FORMAT_R16G16_FLOAT:
            if (applyGlesWorkarounds) {
                out.internalFormat = GL_RGBA16F; out.format = GL_RGBA; out.type = GL_HALF_FLOAT;
            } else {
                out.internalFormat = GL_RG16F; out.format = GL_RG; out.type = GL_HALF_FLOAT;
            }
            return true;
        case arm::FFXM_SURFACE_FORMAT_R16_SNORM:
            out.internalFormat = GL_R32F; out.format = GL_RED; out.type = GL_FLOAT; return true;
        case arm::FFXM_SURFACE_FORMAT_R8G8_UNORM:
            out.internalFormat = GL_RGBA8; out.format = GL_RGBA; out.type = GL_UNSIGNED_BYTE; return true;
        case arm::FFXM_SURFACE_FORMAT_R16_FLOAT:
            if (applyGlesWorkarounds) {
                out.internalFormat = GL_R32F; out.format = GL_RED; out.type = GL_FLOAT;
            } else {
                out.internalFormat = GL_R16F; out.format = GL_RED; out.type = GL_HALF_FLOAT;
            }
            return true;
        case arm::FFXM_SURFACE_FORMAT_R32_FLOAT:
            out.internalFormat = GL_R32F; out.format = GL_RED; out.type = GL_FLOAT; return true;
        case arm::FFXM_SURFACE_FORMAT_R8_UNORM:
            if (applyGlesWorkarounds) {
                out.internalFormat = GL_R32F; out.format = GL_RED; out.type = GL_FLOAT;
            } else {
                out.internalFormat = 0x8229; out.format = GL_RED; out.type = GL_UNSIGNED_BYTE;
            }
            return true;
        case arm::FFXM_SURFACE_FORMAT_R8G8B8A8_UNORM:
            out.internalFormat = 0x8058; out.format = GL_RGBA; out.type = GL_UNSIGNED_BYTE; return true;
        case arm::FFXM_SURFACE_FORMAT_R32_UINT:
            out.internalFormat = GL_R32UI; out.format = GL_RED_INTEGER; out.type = GL_UNSIGNED_INT; return true;
        case arm::FFXM_SURFACE_FORMAT_R8_UINT:
            out.internalFormat = GL_R8UI; out.format = GL_RED_INTEGER; out.type = GL_UNSIGNED_BYTE; return true;
        default:
            return false;
    }
}

bool ArmAsrFfxmResourceBridge::convertDescription(
    const arm::FfxmResourceDescription& source,
    ArmAsrGlesResourceDesc& destination,
    bool applyGlesWorkarounds
) {
    if (source.type == arm::FFXM_RESOURCE_TYPE_BUFFER) {
        if (!source.size || source.size > static_cast<uint32_t>(
                std::numeric_limits<GLsizeiptr>::max())) return false;
        destination.kind = ArmAsrResourceKind::Buffer;
        destination.bufferSize = static_cast<GLsizeiptr>(source.size);
        destination.bufferTarget = (source.usage & arm::FFXM_RESOURCE_USAGE_UAV)
            ? GL_SHADER_STORAGE_BUFFER : GL_UNIFORM_BUFFER;
        return true;
    }
    if (source.type != arm::FFXM_RESOURCE_TYPE_TEXTURE2D ||
        !source.width || !source.height ||
        source.width > static_cast<uint32_t>(std::numeric_limits<GLsizei>::max()) ||
        source.height > static_cast<uint32_t>(std::numeric_limits<GLsizei>::max())) return false;

    destination.kind = ArmAsrResourceKind::Texture2D;
    destination.width = static_cast<GLsizei>(source.width);
    destination.height = static_cast<GLsizei>(source.height);
    auto const maxDimension = std::max(source.width, source.height);
    if (source.mipCount == 0) {
        destination.mipLevels = 1;
        for (auto dimension = maxDimension; dimension > 1; dimension >>= 1)
            ++destination.mipLevels;
    } else {
        destination.mipLevels = static_cast<GLsizei>(source.mipCount);
    }
    return convertFormat(source.format, destination, applyGlesWorkarounds);
}

bool ArmAsrFfxmResourceBridge::createResource(
    const arm::FfxmCreateResourceDescription& description,
    arm::FfxmResourceInternal& outResource
) {
    ArmAsrGlesResourceDesc desc;
    // Apply Arm's GLES storage-format fallbacks only to textures allocated by
    // this backend. Imported game textures must retain their actual GL format.
    if (!convertDescription(description.resourceDescription, desc, true)) return false;
    auto const handle = m_registry.create(desc);
    if (!handle || handle > static_cast<ArmAsrResourceHandle>(
            std::numeric_limits<int32_t>::max())) return false;

    // FSR2 creates several immutable lookup/default resources with CPU data.
    // Upload those once at context creation; silently dropping them makes the
    // context appear initialized while its LUTs and atomic counter are invalid.
    if (description.initDataSize || description.initData) {
        if (!description.initData || !description.initDataSize) {
            m_registry.destroy(handle);
            return false;
        }
        auto const* resource = m_registry.find(handle);
        if (!resource) {
            m_registry.destroy(handle);
            return false;
        }
        bool uploaded = false;
        if (desc.kind == ArmAsrResourceKind::Buffer) {
            GLint previous = 0;
            GLenum bindingQuery = desc.bufferTarget == GL_SHADER_STORAGE_BUFFER
                ? GL_SHADER_STORAGE_BUFFER_BINDING : GL_UNIFORM_BUFFER_BINDING;
            glGetIntegerv(bindingQuery, &previous);
            glBindBuffer(desc.bufferTarget, resource->object);
            if (description.initDataSize <= static_cast<uint32_t>(desc.bufferSize)) {
                glBufferSubData(desc.bufferTarget, 0, description.initDataSize, description.initData);
                uploaded = glGetError() == GL_NO_ERROR;
            }
            glBindBuffer(desc.bufferTarget, static_cast<GLuint>(previous));
        }
        else {
            GlStateGuard state;
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, resource->object);
            const auto pixels = static_cast<std::size_t>(desc.width) *
                static_cast<std::size_t>(desc.height);
            if (description.resourceDescription.format == arm::FFXM_SURFACE_FORMAT_R16_SNORM &&
                description.initDataSize == pixels * sizeof(int16_t)) {
                auto const* input = static_cast<const int16_t*>(description.initData);
                std::vector<float> converted(pixels);
                for (std::size_t i = 0; i < pixels; ++i)
                    converted[i] = std::max(-1.f, static_cast<float>(input[i]) / 32767.f);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, desc.width, desc.height,
                    GL_RED, GL_FLOAT, converted.data());
            }
            else if (description.resourceDescription.format == arm::FFXM_SURFACE_FORMAT_R8_UNORM &&
                description.initDataSize == pixels) {
                auto const* input = static_cast<const uint8_t*>(description.initData);
                std::vector<float> converted(pixels);
                for (std::size_t i = 0; i < pixels; ++i)
                    converted[i] = static_cast<float>(input[i]) / 255.f;
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, desc.width, desc.height,
                    GL_RED, GL_FLOAT, converted.data());
            }
            else if (description.resourceDescription.format == arm::FFXM_SURFACE_FORMAT_R32_UINT &&
                description.initDataSize == pixels * sizeof(uint32_t)) {
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, desc.width, desc.height,
                    GL_RED_INTEGER, GL_UNSIGNED_INT, description.initData);
            }
            else if (description.resourceDescription.format == arm::FFXM_SURFACE_FORMAT_R32G32_FLOAT &&
                description.initDataSize == pixels * 2u * sizeof(float)) {
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, desc.width, desc.height,
                    GL_RG, GL_FLOAT, description.initData);
            }
            else if (description.resourceDescription.format == arm::FFXM_SURFACE_FORMAT_R32_FLOAT &&
                description.initDataSize == pixels * sizeof(float)) {
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, desc.width, desc.height,
                    GL_RED, GL_FLOAT, description.initData);
            }
            else {
                glBindTexture(GL_TEXTURE_2D, 0);
                m_registry.destroy(handle);
                return false;
            }
            uploaded = glGetError() == GL_NO_ERROR;
        }
        if (!uploaded) {
            m_registry.destroy(handle);
            return false;
        }
    }

    m_descriptions.emplace(handle, description.resourceDescription);
    outResource.internalIndex = static_cast<int32_t>(handle);
    return true;
}

bool ArmAsrFfxmResourceBridge::registerResource(
    const arm::FfxmResource& resource,
    arm::FfxmResourceInternal& outResource
) {
    ArmAsrGlesResourceDesc desc;
    if (!convertDescription(resource.description, desc, false) || !resource.resource) return false;
    auto const object = static_cast<GLuint>(
        reinterpret_cast<std::uintptr_t>(resource.resource));
    if (!object) return false;
    auto const handle = m_registry.registerExternal(desc, object);
    if (!handle || handle > static_cast<ArmAsrResourceHandle>(
            std::numeric_limits<int32_t>::max())) return false;
    m_descriptions.emplace(handle, resource.description);
    m_externalHandles.push_back(handle);
    outResource.internalIndex = static_cast<int32_t>(handle);
    return true;
}

arm::FfxmResource ArmAsrFfxmResourceBridge::getResource(
    arm::FfxmResourceInternal resource
) const {
    arm::FfxmResource result{};
    auto const handle = static_cast<ArmAsrResourceHandle>(resource.internalIndex);
    auto const* entry = m_registry.find(handle);
    auto const description = m_descriptions.find(handle);
    if (!entry || description == m_descriptions.end()) return result;
    result.resource = reinterpret_cast<void*>(static_cast<std::uintptr_t>(entry->object));
    result.description = description->second;
    result.state = arm::FFXM_RESOURCE_STATE_PIXEL_COMPUTE_READ;
    return result;
}

arm::FfxmResourceDescription ArmAsrFfxmResourceBridge::getResourceDescription(
    arm::FfxmResourceInternal resource
) const {
    auto const it = m_descriptions.find(
        static_cast<ArmAsrResourceHandle>(resource.internalIndex));
    return it == m_descriptions.end() ? arm::FfxmResourceDescription{} : it->second;
}

bool ArmAsrFfxmResourceBridge::destroyResource(arm::FfxmResourceInternal resource) {
    auto const handle = static_cast<ArmAsrResourceHandle>(resource.internalIndex);
    if (!m_registry.destroy(handle)) return false;
    m_descriptions.erase(handle);
    m_externalHandles.erase(
        std::remove(m_externalHandles.begin(), m_externalHandles.end(), handle),
        m_externalHandles.end());
    return true;
}

void ArmAsrFfxmResourceBridge::unregisterExternalResources() {
    for (auto handle : m_externalHandles) {
        m_registry.destroy(handle); // Borrowed GL objects are never deleted.
        m_descriptions.erase(handle);
    }
    m_externalHandles.clear();
}

void ArmAsrFfxmResourceBridge::clear() {
    m_externalHandles.clear();
    m_descriptions.clear();
    m_registry.clear();
}

} // namespace bv::render
