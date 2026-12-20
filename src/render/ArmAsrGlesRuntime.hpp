#pragma once

#include "ArmAsrGlesBackend.hpp"
#include "../../third_party/ArmASR/include/host/ffxm_fsr2.h"

#include <Geode/cocos/platform/CCGL.h>
#include <chrono>
#include <cstdint>

namespace bv::render {

// Owns the FFXM FSR2 context and its full-resolution presentation texture.
// Inputs are borrowed game textures and are registered only for each dispatch.
class ArmAsrGlesRuntime final {
public:
    ArmAsrGlesRuntime() = default;
    ArmAsrGlesRuntime(ArmAsrGlesRuntime const&) = delete;
    ArmAsrGlesRuntime& operator=(ArmAsrGlesRuntime const&) = delete;

    bool prepare(GLsizei renderWidth, GLsizei renderHeight,
        GLsizei displayWidth, GLsizei displayHeight, const void* sceneToken);
    bool nextJitter(float& x, float& y);
    GLuint dispatch(GLuint colorTexture, GLuint depthTexture,
        GLuint motionTexture, GLuint reactiveTexture,
        float sharpness);

    void reset();
    bool valid() const { return m_contextCreated && m_outputTexture != 0; }
    // A failed context creation is cached for the current dimensions; callers
    // can avoid producing motion/depth sidecars that cannot be consumed.
    bool failed() const { return m_failed; }
    GLuint outputTexture() const { return m_outputTexture; }

private:
    static void message(arm::FfxmMsgType type, const wchar_t* text);
    static arm::FfxmResource makeTextureResource(GLuint texture,
        arm::FfxmSurfaceFormat format, GLsizei width, GLsizei height,
        arm::FfxmResourceUsage usage, arm::FfxmResourceStates state);

    ArmAsrGlesBackend m_backend;
    arm::FfxmInterface m_interface{};
    arm::FfxmFsr2Context m_context{};
    GLuint m_outputTexture = 0;
    GLsizei m_renderWidth = 0;
    GLsizei m_renderHeight = 0;
    GLsizei m_displayWidth = 0;
    GLsizei m_displayHeight = 0;
    const void* m_sceneToken = nullptr;
    std::int32_t m_frameIndex = 0;
    std::int32_t m_jitterPhaseCount = 0;
    float m_jitterX = 0.f;
    float m_jitterY = 0.f;
    bool m_contextCreated = false;
    bool m_failed = false;
    bool m_resetNext = true;
    bool m_skipJitterOnce = true;
    std::chrono::steady_clock::time_point m_lastDispatch{};
};

} // namespace bv::render
