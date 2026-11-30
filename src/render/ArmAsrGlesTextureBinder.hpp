#pragma once

#include "ArmAsrGlesResourceRegistry.hpp"
#include "../../third_party/ArmASR/include/host/ffxm_types.h"

#include <cwchar>
#include <limits>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#ifndef GL_SAMPLER_BINDING
#define GL_SAMPLER_BINDING 0x8919
#endif

namespace bv::render {

// Binds FFXM texture SRVs to GLES texture units. The shader translator may
// rename split texture/sampler expressions into combined sampler uniforms;
// callers provide that mapping and the sampler object selected by reflection.
class ArmAsrGlesTextureBinder final {
public:
    using ResolveTextureUnit = GLuint (*)(const wchar_t*, GLuint, void*);
    using ResolveCombinedUniform = const char* (*)(const wchar_t*, GLuint, void*);
    using ResolveSamplerObject = GLuint (*)(const wchar_t*, GLuint, void*);

    ArmAsrGlesTextureBinder() = default;
    ArmAsrGlesTextureBinder(const ArmAsrGlesTextureBinder&) = delete;
    ArmAsrGlesTextureBinder& operator=(const ArmAsrGlesTextureBinder&) = delete;

    bool bindSrvs(const arm::FfxmPipelineState& pipeline,
                  const arm::FfxmResourceInternal* resources,
                  const ArmAsrGlesResourceRegistry& registry,
                  GLuint program,
                  ResolveTextureUnit resolveUnit,
                  ResolveCombinedUniform resolveUniform,
                  ResolveSamplerObject resolveSampler,
                  void* userData) {
        restore();
        while (glGetError() != GL_NO_ERROR) {}
        if (!program || pipeline.srvTextureCount > FFXM_MAX_NUM_SRVS ||
            (pipeline.srvTextureCount && (!resources || !resolveUnit || !resolveUniform || !resolveSampler)))
            return false;

        GLint maxUnits = 0;
        glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &maxUnits);
        if (maxUnits <= 0) return false;
        glGetIntegerv(GL_ACTIVE_TEXTURE, &m_previousActiveTexture);

        for (GLuint i = 0; i < pipeline.srvTextureCount; ++i) {
            const auto& binding = pipeline.srvTextureBindings[i];
            if (binding.bindSet != 1 || binding.bindCount != 1 ||
                binding.slotIndex >= static_cast<GLuint>(maxUnits)) {
                restore();
                return false;
            }

            const auto handle = static_cast<ArmAsrResourceHandle>(resources[i].internalIndex);
            const auto* resource = registry.find(handle);
            if (!resource || resource->desc.kind != ArmAsrResourceKind::Texture2D ||
                !resource->object) {
                restore();
                return false;
            }

            const char* uniformName = resolveUniform(binding.name, binding.slotIndex, userData);
            const GLuint sampler = resolveSampler(binding.name, binding.slotIndex, userData);
            if (!uniformName || !*uniformName) {
                restore();
                return false;
            }
            const GLint location = glGetUniformLocation(program, uniformName);
            if (location < 0) {
                restore();
                return false;
            }

            const GLuint unit = resolveUnit(binding.name, binding.slotIndex, userData);
            if (unit == std::numeric_limits<GLuint>::max() || unit >= static_cast<GLuint>(maxUnits)) {
                restore();
                return false;
            }
            for (const auto& previous : m_previous) {
                if (previous.unit == unit) { restore(); return false; }
            }
            GLint previousTexture = 0;
            GLint previousSampler = 0;
            glActiveTexture(GL_TEXTURE0 + unit);
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);
            glGetIntegeri_v(GL_SAMPLER_BINDING, unit, &previousSampler);
            m_previous.emplace_back(unit, static_cast<GLuint>(previousTexture),
                                    static_cast<GLuint>(previousSampler));

            GLint previousUniform = 0;
            glGetUniformiv(program, location, &previousUniform);
            m_previousUniforms.emplace_back(location, previousUniform);

            glBindTexture(GL_TEXTURE_2D, resource->object);
            glBindSampler(unit, sampler);
            glUniform1i(location, static_cast<GLint>(unit));
            if (glGetError() != GL_NO_ERROR) {
                restore();
                return false;
            }
        }
        glActiveTexture(static_cast<GLenum>(m_previousActiveTexture));
        return true;
    }

    void restore() {
        for (auto it = m_previousUniforms.rbegin(); it != m_previousUniforms.rend(); ++it)
            glUniform1i(it->first, it->second);
        m_previousUniforms.clear();
        for (auto it = m_previous.rbegin(); it != m_previous.rend(); ++it) {
            glActiveTexture(GL_TEXTURE0 + std::get<0>(*it));
            glBindTexture(GL_TEXTURE_2D, std::get<1>(*it));
            glBindSampler(std::get<0>(*it), std::get<2>(*it));
        }
        m_previous.clear();
        if (m_previousActiveTexture)
            glActiveTexture(static_cast<GLenum>(m_previousActiveTexture));
        m_previousActiveTexture = 0;
    }

private:
    struct PreviousTextureBinding {
        GLuint unit;
        GLuint texture;
        GLuint sampler;
    };
    std::vector<PreviousTextureBinding> m_previous;
    std::vector<std::pair<GLint, GLint>> m_previousUniforms;
    GLint m_previousActiveTexture = 0;
};

} // namespace bv::render
