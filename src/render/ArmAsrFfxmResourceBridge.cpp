#include "ArmAsrFfxmResourceBridge.hpp"

#include "Gl.hpp"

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
#ifndef GL_RED_INTEGER
#define GL_RED_INTEGER 0x8D94
#endif
#ifndef GL_R16_SNORM
#define GL_R16_SNORM 0x8F98
#endif
#ifndef GL_RG8
#define GL_RG8 0x822B
#endif
#ifndef GL_R11F_G11F_B10F
#define GL_R11F_G11F_B10F 0x8C3A
#endif
#ifndef GL_UNSIGNED_INT_10F_11F_11F_REV
#define GL_UNSIGNED_INT_10F_11F_11F_REV 0x8C3B
#endif
#ifndef GL_SHORT
#define GL_SHORT 0x1402
#endif
#ifndef GL_RGB
#define GL_RGB 0x1907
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
        case arm::FFXM_SURFACE_FORMAT_R32G32_FLOAT:
            out.internalFormat = GL_RG32F; out.format = GL_RG; out.type = GL_FLOAT; return true;
        case arm::FFXM_SURFACE_FORMAT_R16G16_FLOAT:
            if (applyGlesWorkarounds) {
                out.internalFormat = GL_RGBA16F; out.format = GL_RGBA; out.type = GL_HALF_FLOAT;
            } else {
                out.internalFormat = GL_RG16F; out.format = GL_RG; out.type = GL_HALF_FLOAT;
            }
            return true;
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
        case arm::FFXM_SURFACE_FORMAT_R11G11B10_FLOAT:
            out.internalFormat = GL_R11F_G11F_B10F; out.format = GL_RGB;
            out.type = GL_UNSIGNED_INT_10F_11F_11F_REV; return true;
        case arm::FFXM_SURFACE_FORMAT_R16_SNORM:
            out.internalFormat = GL_R16_SNORM; out.format = GL_RED; out.type = GL_SHORT; return true;
        case arm::FFXM_SURFACE_FORMAT_R8G8_UNORM:
            out.internalFormat = GL_RG8; out.format = GL_RG; out.type = GL_UNSIGNED_BYTE; return true;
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
    const void* initialData = description.initData;
    std::size_t initialDataSize = description.initDataSize;
    std::vector<float> convertedR8;
    if ((initialData == nullptr) != (initialDataSize == 0)) return false;

    // Arm's GLES 3.2 workaround stores R8_UNORM as R32F. Convert the optional
    // one-byte normalized LUT payload to float instead of uploading it with a
    // mismatched pixel type. Imported textures are never rewritten here.
    if (description.resourceDescription.type == arm::FFXM_RESOURCE_TYPE_TEXTURE2D &&
        description.resourceDescription.format == arm::FFXM_SURFACE_FORMAT_R8_UNORM &&
        initialData && desc.internalFormat == GL_R32F) {
        auto const pixelCount = static_cast<std::size_t>(desc.width) *
            static_cast<std::size_t>(desc.height);
        if (initialDataSize < pixelCount) return false;
        auto const* source = static_cast<const std::uint8_t*>(initialData);
        convertedR8.resize(pixelCount);
        for (std::size_t i = 0; i < pixelCount; ++i) {
            convertedR8[i] = static_cast<float>(source[i]) * (1.f / 255.f);
        }
        initialData = convertedR8.data();
        initialDataSize = convertedR8.size() * sizeof(float);
    }

    auto const handle = m_registry.create(desc, initialData, initialDataSize);
    if (!handle || handle > static_cast<ArmAsrResourceHandle>(
            std::numeric_limits<int32_t>::max())) return false;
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
