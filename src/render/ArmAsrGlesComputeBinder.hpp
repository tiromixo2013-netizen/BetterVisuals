#pragma once

#include "ArmAsrGlesResourceRegistry.hpp"
#include <host/ffxm_types.h>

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
    bool bind(const arm::FfxmComputeJobDescription& job, GLuint program);

private:
    const ArmAsrGlesResourceRegistry& m_resources;
    ArmAsrGlesBindingApi m_api;
    GLuint m_constantBuffers[FFXM_MAX_NUM_CONST_BUFFERS] = {};
};

} // namespace bv::render
