#pragma once

#include "ArmAsrGlesResourceRegistry.hpp"
#include "../../third_party/ArmASR/include/host/ffxm_types.h"

#include <limits>
#include <tuple>
#include <vector>

#ifndef GL_IMAGE_BINDING_NAME
#define GL_IMAGE_BINDING_NAME 0x8F3A
#endif
#ifndef GL_IMAGE_BINDING_LEVEL
#define GL_IMAGE_BINDING_LEVEL 0x8F3B
#endif
#ifndef GL_IMAGE_BINDING_LAYERED
#define GL_IMAGE_BINDING_LAYERED 0x8F3C
#endif
#ifndef GL_IMAGE_BINDING_LAYER
#define GL_IMAGE_BINDING_LAYER 0x8F3D
#endif
#ifndef GL_IMAGE_BINDING_ACCESS
#define GL_IMAGE_BINDING_ACCESS 0x8F3E
#endif
#ifndef GL_IMAGE_BINDING_FORMAT
#define GL_IMAGE_BINDING_FORMAT 0x906E
#endif

namespace bv::render {

// UAV image format/access must come from the translated shader reflection.
// Never infer GLSL image layout qualifiers from an FFXM resource format.
class ArmAsrGlesImageBinder final {
public:
    using ResolveImageUnit = GLuint (*)(const wchar_t*, GLuint, void*);
    using ResolveImageFormat = GLenum (*)(const wchar_t*, GLuint, void*);
    using ResolveImageAccess = GLenum (*)(const wchar_t*, GLuint, void*);

    ArmAsrGlesImageBinder() = default;
    ArmAsrGlesImageBinder(const ArmAsrGlesImageBinder&) = delete;
    ArmAsrGlesImageBinder& operator=(const ArmAsrGlesImageBinder&) = delete;

    bool bindUavs(const arm::FfxmPipelineState& pipeline,
                  const arm::FfxmResourceInternal* resources,
                  const GLuint* mipLevels,
                  const ArmAsrGlesResourceRegistry& registry,
                  ResolveImageUnit resolveUnit,
                  ResolveImageFormat resolveFormat,
                  ResolveImageAccess resolveAccess,
                  void* userData) {
        restore();
        while (glGetError() != GL_NO_ERROR) {}
        if (pipeline.uavTextureCount > FFXM_MAX_NUM_UAVS ||
            (pipeline.uavTextureCount && (!resources || !mipLevels ||
             !resolveUnit || !resolveFormat || !resolveAccess))) return false;

        GLint maxUnits = 0;
        glGetIntegerv(GL_MAX_IMAGE_UNITS, &maxUnits);
        if (maxUnits <= 0) return false;

        for (GLuint i = 0; i < pipeline.uavTextureCount; ++i) {
            const auto& binding = pipeline.uavTextureBindings[i];
            const GLuint unit = resolveUnit(binding.name, binding.slotIndex, userData);
            if (unit == std::numeric_limits<GLuint>::max() || binding.bindSet != 1 || binding.bindCount != 1 ||
                unit >= static_cast<GLuint>(maxUnits)) {
                restore();
                return false;
            }

            for (const auto& previous : m_previous) {
                if (std::get<0>(previous) == unit) { restore(); return false; }
            }

            const auto handle = static_cast<ArmAsrResourceHandle>(resources[i].internalIndex);
            const auto* resource = registry.find(handle);
            if (!resource || resource->desc.kind != ArmAsrResourceKind::Texture2D ||
                !resource->object || mipLevels[i] >= static_cast<GLuint>(resource->desc.mipLevels)) {
                restore();
                return false;
            }

            const GLenum format = resolveFormat(binding.name, binding.slotIndex, userData);
            const GLenum access = resolveAccess(binding.name, binding.slotIndex, userData);
            if (!format || format != resource->desc.internalFormat ||
                (access != GL_READ_ONLY && access != GL_WRITE_ONLY &&
                 access != GL_READ_WRITE)) {
                restore();
                return false;
            }

            GLint previousName = 0, previousLevel = 0, previousLayered = 0;
            GLint previousLayer = 0, previousAccess = 0, previousFormat = 0;
            glGetIntegeri_v(GL_IMAGE_BINDING_NAME, unit, &previousName);
            glGetIntegeri_v(GL_IMAGE_BINDING_LEVEL, unit, &previousLevel);
            glGetIntegeri_v(GL_IMAGE_BINDING_LAYERED, unit, &previousLayered);
            glGetIntegeri_v(GL_IMAGE_BINDING_LAYER, unit, &previousLayer);
            glGetIntegeri_v(GL_IMAGE_BINDING_ACCESS, unit, &previousAccess);
            glGetIntegeri_v(GL_IMAGE_BINDING_FORMAT, unit, &previousFormat);
            m_previous.emplace_back(unit, static_cast<GLuint>(previousName),
                previousLevel, previousLayered, previousLayer, previousAccess, previousFormat);

            glBindImageTexture(unit, resource->object, static_cast<GLint>(mipLevels[i]),
                GL_FALSE, 0, access, format);
            if (glGetError() != GL_NO_ERROR) {
                restore();
                return false;
            }
        }
        return true;
    }

    void restore() {
        for (auto it = m_previous.rbegin(); it != m_previous.rend(); ++it) {
            if (std::get<1>(*it) == 0) {
                glBindImageTexture(std::get<0>(*it), 0, 0, GL_FALSE, 0,
                    GL_READ_ONLY, GL_R8);
            } else {
                glBindImageTexture(std::get<0>(*it), std::get<1>(*it),
                    std::get<2>(*it), static_cast<GLboolean>(std::get<3>(*it)),
                    std::get<4>(*it), static_cast<GLenum>(std::get<5>(*it)),
                    static_cast<GLenum>(std::get<6>(*it)));
            }
        }
        m_previous.clear();
    }

private:
    using PreviousImageBinding =
        std::tuple<GLuint, GLuint, GLint, GLint, GLint, GLint, GLint>;
    std::vector<PreviousImageBinding> m_previous;
};

} // namespace bv::render
