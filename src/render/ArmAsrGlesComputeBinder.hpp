#pragma once

#include "ArmAsrGlesResourceRegistry.hpp"
#include <host/ffxm_types.h>
#include <array>

#ifndef GL_READ_ONLY
#define GL_READ_ONLY 0x88B8
#endif

namespace bv::render {

struct ArmAsrGlesBindingApi {
    using GetIntegeri = void (*)(GLenum, GLuint, GLint*);
    using BindBufferBase = void (*)(GLenum, GLuint, GLuint);
    using BindImageTexture = void (*)(GLuint, GLuint, GLint, GLboolean, GLint, GLenum, GLenum);
    GetIntegeri getIntegeri = nullptr;
    BindBufferBase bindBufferBase = nullptr;
    BindImageTexture bindImageTexture = nullptr;
    bool ready() const { return getIntegeri && bindBufferBase && bindImageTexture; }
};

// Binds the concrete resources described by an FFXM compute job. FFXM
// slotIndex selects the job-array entry and the GLES binding point.
class ArmAsrGlesComputeBinder final {
public:
    explicit ArmAsrGlesComputeBinder(const ArmAsrGlesResourceRegistry& resources,
                                     ArmAsrGlesBindingApi api = {});
    ~ArmAsrGlesComputeBinder();
    ArmAsrGlesComputeBinder(const ArmAsrGlesComputeBinder&) = delete;
    ArmAsrGlesComputeBinder& operator=(const ArmAsrGlesComputeBinder&) = delete;

    void setApi(ArmAsrGlesBindingApi api) { m_api = api; }
    bool bind(const arm::FfxmComputeJobDescription& job, GLuint program);\n    bool bind(const arm::FfxmFragmentJobDescription& job, GLuint program);
    void restore();
    static void restoreCallback(void* userData);

private:
    const ArmAsrGlesResourceRegistry& m_resources;
    ArmAsrGlesBindingApi m_api;
    struct ImageState { GLint name=0, level=0, layered=0, layer=0, access=GL_READ_ONLY, format=0x8058; };
    std::array<GLint, FFXM_MAX_NUM_SRVS> m_oldTextures = {};
    std::array<GLint, FFXM_MAX_NUM_SRVS> m_oldSsbo = {};
    std::array<GLint, FFXM_MAX_NUM_UAVS> m_oldImagesName = {};
    std::array<ImageState, FFXM_MAX_NUM_UAVS> m_oldImages = {};
    std::array<GLint, FFXM_MAX_NUM_CONST_BUFFERS> m_oldUbo = {};
    GLint m_oldActiveTexture = GL_TEXTURE0;
    GLint m_oldUniformBuffer = 0;
    GLuint m_savedTextureUnits = 0, m_savedImageUnits = 0;
    GLuint m_savedSsboBindings = 0, m_savedUboBindings = 0;
    bool m_bound = false;
    GLuint m_constantBuffers[FFXM_MAX_NUM_CONST_BUFFERS] = {};
};

} // namespace bv::render
