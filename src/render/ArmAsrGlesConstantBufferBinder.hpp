#pragma once

#include <Geode/cocos/platform/CCGL.h>
#include "../../third_party/ArmASR/include/host/ffxm_types.h"

#include <array>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

#ifndef GL_UNIFORM_BUFFER_BINDING
#define GL_UNIFORM_BUFFER_BINDING 0x8A28
#endif

namespace bv::render {

// Uploads FFXM's inline constant-buffer payloads into reusable GLES UBOs.
// The GLES shader port must flatten set 0 and preserve each reflected
// constantBufferBindings[i].slotIndex as its uniform-block binding index.
class ArmAsrGlesConstantBufferBinder final {
public:
    ArmAsrGlesConstantBufferBinder() = default;
    ArmAsrGlesConstantBufferBinder(const ArmAsrGlesConstantBufferBinder&) = delete;
    ArmAsrGlesConstantBufferBinder& operator=(const ArmAsrGlesConstantBufferBinder&) = delete;
    ~ArmAsrGlesConstantBufferBinder() { reset(); }

    bool bind(const arm::FfxmPipelineState& pipeline,
              const arm::FfxmConstantBuffer* buffers) {
        restore();
        while (glGetError() != GL_NO_ERROR) {}
        if (pipeline.constCount > FFXM_MAX_NUM_CONST_BUFFERS ||
            (pipeline.constCount && !buffers)) return false;

        GLint maxBindings = 0;
        glGetIntegerv(GL_MAX_UNIFORM_BUFFER_BINDINGS, &maxBindings);
        if (maxBindings <= 0) return false;

        GLint genericBinding = 0;
        glGetIntegerv(GL_UNIFORM_BUFFER_BINDING, &genericBinding);
        std::array<bool, FFXM_MAX_NUM_CONST_BUFFERS> seen{};
        bool ok = true;

        for (GLuint i = 0; i < pipeline.constCount; ++i) {
            const auto& binding = pipeline.constantBufferBindings[i];
            const auto& payload = buffers[i];
            const GLuint slot = binding.slotIndex;
            if (binding.bindSet != 0 || binding.bindCount != 1 ||
                slot >= static_cast<GLuint>(maxBindings) ||
                payload.num32BitEntries == 0 ||
                payload.num32BitEntries > FFXM_MAX_CONST_SIZE) {
                ok = false;
                break;
            }
            for (GLuint j = 0; j < i; ++j) {
                if (pipeline.constantBufferBindings[j].slotIndex == slot) {
                    ok = false;
                    break;
                }
            }
            if (!ok) break;

            GLint previous = 0;
            glGetIntegeri_v(GL_UNIFORM_BUFFER_BINDING, slot, &previous);
            m_previous.emplace_back(slot, static_cast<GLuint>(previous));

            GLuint& object = m_buffers[slot];
            if (!object) glGenBuffers(1, &object);
            if (!object) { ok = false; break; }

            const GLsizeiptr bytes =
                static_cast<GLsizeiptr>(payload.num32BitEntries) * sizeof(uint32_t);
            glBindBuffer(GL_UNIFORM_BUFFER, object);
            glBufferData(GL_UNIFORM_BUFFER, bytes, payload.data, GL_DYNAMIC_DRAW);
            glBindBufferBase(GL_UNIFORM_BUFFER, slot, object);
            if (glGetError() != GL_NO_ERROR) { ok = false; break; }
        }

        glBindBuffer(GL_UNIFORM_BUFFER, static_cast<GLuint>(genericBinding));
        if (!ok) restore();
        return ok;
    }

    void restore() {
        for (auto it = m_previous.rbegin(); it != m_previous.rend(); ++it)
            glBindBufferBase(GL_UNIFORM_BUFFER, it->first, it->second);
        m_previous.clear();
    }

    void reset() {
        restore();
        for (auto& entry : m_buffers) {
            if (entry.second) glDeleteBuffers(1, &entry.second);
        }
        m_buffers.clear();
    }

private:
    std::unordered_map<GLuint, GLuint> m_buffers;
    std::vector<std::pair<GLuint, GLuint>> m_previous;
};

} // namespace bv::render
