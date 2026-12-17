#pragma once

#include <Geode/cocos/platform/CCGL.h>

#ifndef GL_RGBA16F
#define GL_RGBA16F 0x881A
#endif
#ifndef GL_HALF_FLOAT
#define GL_HALF_FLOAT 0x140B
#endif
#ifndef GL_UNIFORM_BUFFER
#define GL_UNIFORM_BUFFER 0x8A11
#endif
#ifndef GL_SHADER_STORAGE_BUFFER
#define GL_SHADER_STORAGE_BUFFER 0x90D2
#endif

#include <cstdint>
#include <unordered_map>

namespace bv::render {

using ArmAsrResourceHandle = std::uint32_t;

enum class ArmAsrResourceKind : std::uint8_t {
    Texture2D,
    Buffer,
};

struct ArmAsrGlesResourceDesc {
    ArmAsrResourceKind kind = ArmAsrResourceKind::Texture2D;
    GLsizei width = 0;
    GLsizei height = 0;
    GLsizei mipLevels = 1;
    GLenum internalFormat = GL_RGBA16F;
    GLenum format = GL_RGBA;
    GLenum type = GL_HALF_FLOAT;
    GLenum bufferTarget = GL_UNIFORM_BUFFER;
    GLsizeiptr bufferSize = 0;
    GLenum usage = GL_DYNAMIC_DRAW;
};

struct ArmAsrGlesResource {
    ArmAsrGlesResourceDesc desc;
    GLuint object = 0;
    bool owned = false;
};

// Owns only resources explicitly created by the ASR backend. Imported game
// textures/buffers are registered as borrowed and are never deleted here.
class ArmAsrGlesResourceRegistry final {
public:
    ArmAsrGlesResourceRegistry() = default;
    ArmAsrGlesResourceRegistry(ArmAsrGlesResourceRegistry const&) = delete;
    ArmAsrGlesResourceRegistry& operator=(ArmAsrGlesResourceRegistry const&) = delete;
    ~ArmAsrGlesResourceRegistry();

    ArmAsrResourceHandle create(const ArmAsrGlesResourceDesc& desc,
                                const void* initialData = nullptr,
                                std::size_t initialDataSize = 0);
    ArmAsrResourceHandle registerExternal(
        const ArmAsrGlesResourceDesc& desc, GLuint object);
    const ArmAsrGlesResource* find(ArmAsrResourceHandle handle) const;
    bool destroy(ArmAsrResourceHandle handle);
    void clear();
    std::size_t size() const { return m_resources.size(); }

private:
    ArmAsrResourceHandle nextHandle();
    std::unordered_map<ArmAsrResourceHandle, ArmAsrGlesResource> m_resources;
    ArmAsrResourceHandle m_nextHandle = 1;
};

} // namespace bv::render
