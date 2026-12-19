#include "ArmAsrGlesComputeBinder.hpp"

#include <algorithm>
#include <string>

#ifndef GL_UNIFORM_BUFFER_BINDING
#define GL_UNIFORM_BUFFER_BINDING 0x8A28
#endif
#ifndef GL_MAX_IMAGE_UNITS
#define GL_MAX_IMAGE_UNITS 0x8F38
#endif
#ifndef GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS
#define GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS 0x90DD
#endif
#ifndef GL_MAX_UNIFORM_BUFFER_BINDINGS
#define GL_MAX_UNIFORM_BUFFER_BINDINGS 0x8A2F
#endif
#ifndef GL_SHADER_IMAGE_ACCESS_BARRIER_BIT
#define GL_SHADER_IMAGE_ACCESS_BARRIER_BIT 0x00000020
#endif
#ifndef GL_SHADER_STORAGE_BUFFER_BINDING
#define GL_SHADER_STORAGE_BUFFER_BINDING 0x90D3
#endif
#ifndef GL_IMAGE_BINDING_NAME
#define GL_IMAGE_BINDING_NAME 0x8F3A
#define GL_IMAGE_BINDING_LEVEL 0x8F3B
#define GL_IMAGE_BINDING_LAYERED 0x8F3C
#define GL_IMAGE_BINDING_LAYER 0x8F3D
#define GL_IMAGE_BINDING_ACCESS 0x8F3E
#define GL_IMAGE_BINDING_FORMAT 0x906E
#endif

namespace bv::render {
namespace {
bool asciiName(const wchar_t* source, std::string& target) {
    target.clear();
    if (!source || !*source) return false;
    for (auto p = source; *p; ++p) {
        if (*p > 0x7f) return false;
        target.push_back(static_cast<char>(*p));
    }
    return !target.empty();
}
}

ArmAsrGlesComputeBinder::ArmAsrGlesComputeBinder(
    const ArmAsrGlesResourceRegistry& resources, ArmAsrGlesBindingApi api
) : m_resources(resources), m_api(api) {}

ArmAsrGlesComputeBinder::~ArmAsrGlesComputeBinder() {
    restore();
    glDeleteBuffers(FFXM_MAX_NUM_CONST_BUFFERS, m_constantBuffers);
}

void ArmAsrGlesComputeBinder::restoreCallback(void* userData) {
    auto* binder = static_cast<ArmAsrGlesComputeBinder*>(userData);
    if (binder) binder->restore();
}

void ArmAsrGlesComputeBinder::restore() {
    if (!m_bound) return;
    for (GLuint slot = 0; slot < m_savedTextureUnits; ++slot) {
        glActiveTexture(GL_TEXTURE0 + slot);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(m_oldTextures[slot]));
    }
    for (GLuint slot = 0; slot < m_savedSsboBindings; ++slot)
        m_api.bindBufferBase(GL_SHADER_STORAGE_BUFFER, slot, static_cast<GLuint>(m_oldSsbo[slot]));
    for (GLuint slot = 0; slot < m_savedImageUnits; ++slot) {
        auto const& image = m_oldImages[slot];
        m_api.bindImageTexture(slot, static_cast<GLuint>(image.name), image.level,
            image.layered ? GL_TRUE : GL_FALSE, image.layer, static_cast<GLenum>(image.access),
            static_cast<GLenum>(image.format));
    }
    for (GLuint slot = 0; slot < m_savedUboBindings; ++slot)
        m_api.bindBufferBase(GL_UNIFORM_BUFFER, slot, static_cast<GLuint>(m_oldUbo[slot]));
    glBindBuffer(GL_UNIFORM_BUFFER, static_cast<GLuint>(m_oldUniformBuffer));
    glActiveTexture(static_cast<GLenum>(m_oldActiveTexture));
    m_bound = false;
}

bool ArmAsrGlesComputeBinder::bind(
    const arm::FfxmFragmentJobDescription& job, GLuint program
) {
    if (!program || !m_api.ready() || !job.pipeline) return false;
    restore();
    glGetIntegerv(GL_ACTIVE_TEXTURE, &m_oldActiveTexture);
    glGetIntegerv(GL_UNIFORM_BUFFER_BINDING, &m_oldUniformBuffer);
    GLint maxTextureUnits = 0, maxUboBindings = 0;
    glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &maxTextureUnits);
    glGetIntegerv(GL_MAX_UNIFORM_BUFFER_BINDINGS, &maxUboBindings);
    m_savedTextureUnits = static_cast<GLuint>(std::min(maxTextureUnits, FFXM_MAX_NUM_SRVS));
    m_savedUboBindings = static_cast<GLuint>(std::min(maxUboBindings, FFXM_MAX_NUM_CONST_BUFFERS));
    m_savedSsboBindings = 0;
    m_savedImageUnits = 0;
    for (GLuint slot = 0; slot < m_savedTextureUnits; ++slot) {
        glActiveTexture(GL_TEXTURE0 + slot);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &m_oldTextures[slot]);
    }
    for (GLuint slot = 0; slot < m_savedUboBindings; ++slot)
        m_api.getIntegeri(GL_UNIFORM_BUFFER_BINDING, slot, &m_oldUbo[slot]);
    m_bound = true;

    const auto& pipeline = *job.pipeline;
    if (pipeline.srvTextureCount > FFXM_MAX_NUM_SRVS ||
        pipeline.constCount > FFXM_MAX_NUM_CONST_BUFFERS ||
        pipeline.srvBufferCount || pipeline.uavBufferCount || pipeline.uavTextureCount)
        goto fail;

    for (GLuint i = 0; i < pipeline.srvTextureCount; ++i) {
        const auto& binding = pipeline.srvTextureBindings[i];
        if (binding.bindSet != 1 || binding.bindCount != 1 ||
            binding.slotIndex >= m_savedTextureUnits) goto fail;
        const auto* resource = m_resources.find(
            static_cast<ArmAsrResourceHandle>(job.srvTextures[i].internalIndex));
        if (!resource || resource->desc.kind != ArmAsrResourceKind::Texture2D) goto fail;
        std::string name;
        if (!asciiName(job.srvTextureNames[i], name)) {
            for (auto p = binding.name; *p; ++p) {
                if (*p > 0x7f) goto fail;
                name.push_back(static_cast<char>(*p));
            }
        }
        const auto location = glGetUniformLocation(program, name.c_str());
        if (location < 0) goto fail;
        glActiveTexture(GL_TEXTURE0 + binding.slotIndex);
        glBindTexture(GL_TEXTURE_2D, resource->object);
        glUniform1i(location, static_cast<GLint>(binding.slotIndex));
    }

    for (GLuint i = 0; i < pipeline.constCount; ++i) {
        const auto slot = pipeline.constantBufferBindings[i].slotIndex;
        if (pipeline.constantBufferBindings[i].bindSet != 0 ||
            pipeline.constantBufferBindings[i].bindCount != 1 ||
            slot >= m_savedUboBindings) goto fail;
        const auto bytes = job.cbs[i].num32BitEntries * sizeof(uint32_t);
        if (!bytes || bytes > sizeof(job.cbs[i].data)) goto fail;
        if (!m_constantBuffers[slot]) glGenBuffers(1, &m_constantBuffers[slot]);
        if (!m_constantBuffers[slot]) goto fail;
        glBindBuffer(GL_UNIFORM_BUFFER, m_constantBuffers[slot]);
        glBufferData(GL_UNIFORM_BUFFER, bytes, job.cbs[i].data, GL_STREAM_DRAW);
        m_api.bindBufferBase(GL_UNIFORM_BUFFER, slot, m_constantBuffers[slot]);
    }

    glActiveTexture(static_cast<GLenum>(m_oldActiveTexture));
    if (glGetError() != GL_NO_ERROR) { restore(); return false; }
    return true;

fail:
    restore();
    return false;
}

bool ArmAsrGlesComputeBinder::bind(
    const arm::FfxmComputeJobDescription& job, GLuint program
) {
    if (!program || !m_api.ready()) return false;
    restore();
    glGetIntegerv(GL_ACTIVE_TEXTURE, &m_oldActiveTexture);
    glGetIntegerv(GL_UNIFORM_BUFFER_BINDING, &m_oldUniformBuffer);
    GLint maxTextureUnits=0, maxImageUnits=0, maxSsboBindings=0, maxUboBindings=0;
    glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &maxTextureUnits);
    glGetIntegerv(GL_MAX_IMAGE_UNITS, &maxImageUnits);
    glGetIntegerv(GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS, &maxSsboBindings);
    glGetIntegerv(GL_MAX_UNIFORM_BUFFER_BINDINGS, &maxUboBindings);
    m_savedTextureUnits = static_cast<GLuint>(std::min(maxTextureUnits, FFXM_MAX_NUM_SRVS));
    m_savedImageUnits = static_cast<GLuint>(std::min(maxImageUnits, FFXM_MAX_NUM_UAVS));
    m_savedSsboBindings = static_cast<GLuint>(std::min(maxSsboBindings, FFXM_MAX_NUM_SRVS));
    m_savedUboBindings = static_cast<GLuint>(std::min(maxUboBindings, FFXM_MAX_NUM_CONST_BUFFERS));
    for (GLuint slot = 0; slot < m_savedTextureUnits; ++slot) {
        glActiveTexture(GL_TEXTURE0 + slot);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &m_oldTextures[slot]);
    }
    for (GLuint slot = 0; slot < m_savedImageUnits; ++slot) {
        auto& image = m_oldImages[slot];
        m_api.getIntegeri(GL_IMAGE_BINDING_NAME, slot, &image.name);
        m_api.getIntegeri(GL_IMAGE_BINDING_LEVEL, slot, &image.level);
        m_api.getIntegeri(GL_IMAGE_BINDING_LAYERED, slot, &image.layered);
        m_api.getIntegeri(GL_IMAGE_BINDING_LAYER, slot, &image.layer);
        m_api.getIntegeri(GL_IMAGE_BINDING_ACCESS, slot, &image.access);
        m_api.getIntegeri(GL_IMAGE_BINDING_FORMAT, slot, &image.format);
    }
    for (GLuint slot = 0; slot < m_savedSsboBindings; ++slot)
        m_api.getIntegeri(GL_SHADER_STORAGE_BUFFER_BINDING, slot, &m_oldSsbo[slot]);
    for (GLuint slot = 0; slot < m_savedUboBindings; ++slot)
        m_api.getIntegeri(GL_UNIFORM_BUFFER_BINDING, slot, &m_oldUbo[slot]);
    m_bound = true;
    auto const& pipeline = job.pipeline;
    if (pipeline.srvTextureCount > FFXM_MAX_NUM_SRVS ||
        pipeline.uavTextureCount > FFXM_MAX_NUM_UAVS ||
        pipeline.srvBufferCount > FFXM_MAX_NUM_SRVS ||
        pipeline.uavBufferCount > FFXM_MAX_NUM_UAVS ||
        pipeline.constCount > FFXM_MAX_NUM_CONST_BUFFERS) { restore(); return false; }

    GLint previousActive = m_oldActiveTexture;

    for (GLuint i = 0; i < pipeline.srvTextureCount; ++i) {
        auto const& binding = pipeline.srvTextureBindings[i];
        auto const slot = binding.slotIndex;
        if (slot >= m_savedTextureUnits) goto fail;
        auto const& ref = job.srvTextures[i];
        auto const* resource = m_resources.find(static_cast<ArmAsrResourceHandle>(ref.internalIndex));
        if (!resource || resource->desc.kind != ArmAsrResourceKind::Texture2D) goto fail;
        std::string name;
        if (!asciiName(job.srvTextureNames[i], name)) {
            for (auto p = binding.name; *p; ++p) {
                if (*p > 0x7f) goto fail;
                name.push_back(static_cast<char>(*p));
            }
        }
        auto const location = glGetUniformLocation(program, name.c_str());
        if (location < 0) goto fail;
        glActiveTexture(GL_TEXTURE0 + slot);
        glBindTexture(GL_TEXTURE_2D, resource->object);
        glUniform1i(location, static_cast<GLint>(slot));
    }

    for (GLuint i = 0; i < pipeline.uavTextureCount; ++i) {
        auto const& binding = pipeline.uavTextureBindings[i];
        auto const slot = binding.slotIndex;
        if (slot >= m_savedImageUnits) goto fail;
        auto const& ref = job.uavTextures[i];
        auto const* resource = m_resources.find(static_cast<ArmAsrResourceHandle>(ref.internalIndex));
        if (!resource || resource->desc.kind != ArmAsrResourceKind::Texture2D ||
            job.uavTextureMips[i] >= static_cast<GLuint>(resource->desc.mipLevels)) goto fail;
        m_api.bindImageTexture(slot, resource->object,
            static_cast<GLint>(job.uavTextureMips[i]), GL_FALSE, 0,
            GL_WRITE_ONLY, resource->desc.internalFormat);
    }

    for (GLuint i = 0; i < pipeline.srvBufferCount; ++i) {
        auto const slot = pipeline.srvBufferBindings[i].slotIndex;
        if (slot >= m_savedSsboBindings) goto fail;
        auto const* resource = m_resources.find(
            static_cast<ArmAsrResourceHandle>(job.srvBuffers[i].internalIndex));
        if (!resource || resource->desc.kind != ArmAsrResourceKind::Buffer) goto fail;
        m_api.bindBufferBase(GL_SHADER_STORAGE_BUFFER, slot, resource->object);
    }
    for (GLuint i = 0; i < pipeline.uavBufferCount; ++i) {
        auto const slot = pipeline.uavBufferBindings[i].slotIndex;
        if (slot >= m_savedSsboBindings) goto fail;
        auto const* resource = m_resources.find(
            static_cast<ArmAsrResourceHandle>(job.uavBuffers[i].internalIndex));
        if (!resource || resource->desc.kind != ArmAsrResourceKind::Buffer) goto fail;
        m_api.bindBufferBase(GL_SHADER_STORAGE_BUFFER, slot, resource->object);
    }

    for (GLuint i = 0; i < pipeline.constCount; ++i) {
        auto const slot = pipeline.constantBufferBindings[i].slotIndex;
        if (slot >= m_savedUboBindings) goto fail;
        auto const bytes = job.cbs[i].num32BitEntries * sizeof(uint32_t);
        if (!bytes || bytes > sizeof(job.cbs[i].data)) goto fail;
        if (!m_constantBuffers[slot]) glGenBuffers(1, &m_constantBuffers[slot]);
        if (!m_constantBuffers[slot]) goto fail;
        glBindBuffer(GL_UNIFORM_BUFFER, m_constantBuffers[slot]);
        glBufferData(GL_UNIFORM_BUFFER, bytes, job.cbs[i].data, GL_STREAM_DRAW);
        m_api.bindBufferBase(GL_UNIFORM_BUFFER, slot, m_constantBuffers[slot]);
    }

    glActiveTexture(static_cast<GLenum>(previousActive));
    if (glGetError() != GL_NO_ERROR) { restore(); return false; }
    return true;

fail:
    restore();
    return false;
}

} // namespace bv::render
