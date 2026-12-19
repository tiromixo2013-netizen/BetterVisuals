#include "ArmAsrGlesRuntime.hpp"

#include "GlStateGuard.hpp"

#include <Geode/Geode.hpp>
#include <algorithm>
#include <cmath>
#include <cwchar>

using namespace geode::prelude;

namespace bv::render {

void ArmAsrGlesRuntime::message(arm::FfxmMsgType type, const wchar_t* text) {
    char messageText[512] = {};
    if (text) std::wcstombs(messageText, text, sizeof(messageText) - 1);
    log::warn("[Arm ASR] FFXM message type {}: {}",
        static_cast<int>(type), messageText);
}

arm::FfxmResource ArmAsrGlesRuntime::makeTextureResource(
    GLuint texture, arm::FfxmSurfaceFormat format,
    GLsizei width, GLsizei height, arm::FfxmResourceUsage usage,
    arm::FfxmResourceStates state
) {
    arm::FfxmResource resource{};
    if (!texture || width <= 0 || height <= 0) return resource;
    resource.resource = reinterpret_cast<void*>(static_cast<std::uintptr_t>(texture));
    resource.description.type = arm::FFXM_RESOURCE_TYPE_TEXTURE2D;
    resource.description.format = format;
    resource.description.width = static_cast<std::uint32_t>(width);
    resource.description.height = static_cast<std::uint32_t>(height);
    resource.description.depth = 1;
    resource.description.mipCount = 1;
    resource.description.flags = arm::FFXM_RESOURCE_FLAGS_NONE;
    resource.description.usage = usage;
    resource.state = state;
    return resource;
}

bool ArmAsrGlesRuntime::prepare(
    GLsizei renderWidth, GLsizei renderHeight,
    GLsizei displayWidth, GLsizei displayHeight, const void* sceneToken
) {
    if (renderWidth <= 0 || renderHeight <= 0 ||
        displayWidth <= 0 || displayHeight <= 0) return false;

    const bool sameDimensions = renderWidth == m_renderWidth &&
        renderHeight == m_renderHeight && displayWidth == m_displayWidth &&
        displayHeight == m_displayHeight;
    if (m_failed && sameDimensions) return false;
    if (valid() && sameDimensions) {
        if (sceneToken != m_sceneToken) {
            m_sceneToken = sceneToken;
            m_frameIndex = 0;
            m_resetNext = true;
            m_skipJitterOnce = true;
        }
        return true;
    }

    reset();
    m_renderWidth = renderWidth;
    m_renderHeight = renderHeight;
    m_displayWidth = displayWidth;
    m_displayHeight = displayHeight;
    m_sceneToken = sceneToken;

    if (!m_backend.initialize(m_interface)) {
        reset();
        return false;
    }

    arm::FfxmFsr2ContextDescription description{};
    description.qualityMode = arm::FFXM_FSR2_SHADER_QUALITY_MODE_QUALITY;
    description.flags = arm::FFXM_FSR2_OPENGL_ES_3_2 |
        arm::FFXM_FSR2_ENABLE_MOTION_VECTORS_JITTER_CANCELLATION;
    description.maxRenderSize = {
        static_cast<std::uint32_t>(renderWidth),
        static_cast<std::uint32_t>(renderHeight)
    };
    description.displaySize = {
        static_cast<std::uint32_t>(displayWidth),
        static_cast<std::uint32_t>(displayHeight)
    };
    description.backendInterface = m_interface;
    description.fpMessage = &ArmAsrGlesRuntime::message;

    auto const createResult = arm::ffxmFsr2ContextCreate(&m_context, &description);
    if (createResult != arm::FFXM_OK) {
        log::warn("[Arm ASR] FSR2 context creation failed: {}", static_cast<int>(createResult));
        m_backend.reset();
        m_interface = {};
        m_context = {};
        m_failed = true;
        return false;
    }
    m_contextCreated = true;

    {
        GlStateGuard state;
        while (glGetError() != GL_NO_ERROR) {}
        glGenTextures(1, &m_outputTexture);
        if (m_outputTexture) {
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, m_outputTexture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            // GL_RGBA is the portable GLES spelling for the RGBA8 presentation target.
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, displayWidth, displayHeight,
                0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        }
        if (!m_outputTexture || glGetError() != GL_NO_ERROR) {
            if (m_outputTexture) glDeleteTextures(1, &m_outputTexture);
            m_outputTexture = 0;
        }
    }

    if (!m_outputTexture) {
        log::warn("[Arm ASR] Unable to allocate {}x{} output texture", displayWidth, displayHeight);
        arm::ffxmFsr2ContextDestroy(&m_context);
        m_contextCreated = false;
        m_backend.reset();
        m_interface = {};
        m_context = {};
        m_failed = true;
        return false;
    }

    m_frameIndex = 0;
    m_jitterPhaseCount = arm::ffxmFsr2GetJitterPhaseCount(renderWidth, displayWidth);
    m_jitterX = m_jitterY = 0.f;
    m_resetNext = true;
    m_skipJitterOnce = true;
    m_lastDispatch = {};
    log::info("[Arm ASR] FSR2 GLES context created: {}x{} -> {}x{}",
        renderWidth, renderHeight, displayWidth, displayHeight);
    return true;
}

bool ArmAsrGlesRuntime::nextJitter(float& x, float& y) {
    if (!valid()) return false;
    if (m_skipJitterOnce) {
        m_skipJitterOnce = false;
        return false;
    }
    if (m_jitterPhaseCount <= 0)
        m_jitterPhaseCount = arm::ffxmFsr2GetJitterPhaseCount(m_renderWidth, m_displayWidth);
    if (m_jitterPhaseCount <= 0) return false;

    auto const result = arm::ffxmFsr2GetJitterOffset(
        &m_jitterX, &m_jitterY, m_frameIndex, m_jitterPhaseCount);
    if (result != arm::FFXM_OK ||
        (m_jitterX == 0.f && m_jitterY == 0.f)) return false;
    x = m_jitterX;
    y = m_jitterY;
    return true;
}

GLuint ArmAsrGlesRuntime::dispatch(
    GLuint colorTexture, GLuint depthTexture, GLuint motionTexture,
    GLuint reactiveTexture, float sharpness
) {
    if (!valid() || !colorTexture || !depthTexture || !motionTexture) return 0;

    arm::FfxmFsr2DispatchDescription params{};
    params.commandList = &m_context;
    params.color = makeTextureResource(colorTexture,
        arm::FFXM_SURFACE_FORMAT_R8G8B8A8_UNORM,
        m_renderWidth, m_renderHeight, arm::FFXM_RESOURCE_USAGE_READ_ONLY,
        arm::FFXM_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    params.depth = makeTextureResource(depthTexture,
        arm::FFXM_SURFACE_FORMAT_R32_FLOAT,
        m_renderWidth, m_renderHeight, arm::FFXM_RESOURCE_USAGE_READ_ONLY,
        arm::FFXM_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    params.motionVectors = makeTextureResource(motionTexture,
        arm::FFXM_SURFACE_FORMAT_R16G16B16A16_FLOAT,
        m_renderWidth, m_renderHeight, arm::FFXM_RESOURCE_USAGE_READ_ONLY,
        arm::FFXM_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    if (reactiveTexture) {
        params.reactive = makeTextureResource(reactiveTexture,
            arm::FFXM_SURFACE_FORMAT_R8G8B8A8_UNORM,
            m_renderWidth, m_renderHeight, arm::FFXM_RESOURCE_USAGE_READ_ONLY,
            arm::FFXM_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    }
    params.output = makeTextureResource(m_outputTexture,
        arm::FFXM_SURFACE_FORMAT_R8G8B8A8_UNORM,
        m_displayWidth, m_displayHeight, arm::FFXM_RESOURCE_USAGE_RENDERTARGET,
        arm::FFXM_RESOURCE_STATE_PIXEL_WRITE);
    params.jitterOffset = {m_jitterX, m_jitterY};
    // MotionVectorHistory stores current-minus-previous NDC displacement.
    // FSR2 consumes previous-minus-current displacement in pixel units.
    params.motionVectorScale = {
        -0.5f * static_cast<float>(m_renderWidth),
         0.5f * static_cast<float>(m_renderHeight)
    };
    params.renderSize = {
        static_cast<std::uint32_t>(m_renderWidth),
        static_cast<std::uint32_t>(m_renderHeight)
    };
    // The final presentation pass owns the shared sharpness control. Keep
    // FSR2 RCAS disabled so it does not add a second full-screen sharpening pass.
    params.enableSharpening = false;
    params.sharpness = 0.f;
    (void)sharpness;

    auto const now = std::chrono::steady_clock::now();
    params.frameTimeDelta = m_lastDispatch.time_since_epoch().count() == 0
        ? (1000.f / 60.f)
        : std::chrono::duration<float, std::milli>(now - m_lastDispatch).count();
    params.frameTimeDelta = std::clamp(params.frameTimeDelta, 1.f, 100.f);
    params.preExposure = 1.f;
    params.reset = m_resetNext;
    // Geometry Dash is a 2D orthographic scene. Keep a stable, finite
    // projection description; depth is supplied by the engine-derived proxy.
    params.cameraNear = 0.1f;
    params.cameraFar = 1000.f;
    params.cameraFovAngleVertical = 1.f;
    params.viewSpaceToMetersFactor = 1.f;

    while (glGetError() != GL_NO_ERROR) {}
    m_backend.beginDispatch();
    auto const result = arm::ffxmFsr2ContextDispatch(&m_context, &params);
    auto const dispatchError = glGetError();
    if (result != arm::FFXM_OK || !m_backend.lastExecutionSucceeded() ||
        dispatchError != GL_NO_ERROR) {
        log::warn("[Arm ASR] Dispatch failed: result={} backend={} gl={:#x}",
            static_cast<int>(result), m_backend.lastExecutionSucceeded(), dispatchError);
        m_resetNext = true;
        m_skipJitterOnce = true;
        return 0;
    }

    m_lastDispatch = now;
    m_resetNext = false;
    m_frameIndex = (m_frameIndex + 1) % std::max(1, m_jitterPhaseCount);
    return m_outputTexture;
}

void ArmAsrGlesRuntime::reset() {
    if (m_contextCreated) {
        // Context teardown releases temporal history and backend-owned GL
        // resources; wait only on resize/disable, never on the frame path.
        if (glGetString(GL_VERSION)) glFinish();
        auto const result = arm::ffxmFsr2ContextDestroy(&m_context);
        if (result != arm::FFXM_OK)
            log::warn("[Arm ASR] FSR2 context destroy returned {}", static_cast<int>(result));
        m_contextCreated = false;
    }
    if (m_outputTexture) glDeleteTextures(1, &m_outputTexture);
    m_outputTexture = 0;
    m_backend.reset();
    m_interface = {};
    m_context = {};
    m_renderWidth = m_renderHeight = m_displayWidth = m_displayHeight = 0;
    m_sceneToken = nullptr;
    m_frameIndex = m_jitterPhaseCount = 0;
    m_jitterX = m_jitterY = 0.f;
    m_resetNext = true;
    m_skipJitterOnce = true;
    m_failed = false;
    m_lastDispatch = {};
}

} // namespace bv::render
