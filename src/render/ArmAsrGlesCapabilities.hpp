#pragma once

#include <Geode/cocos/platform/CCGL.h>

namespace bv::render {

struct ArmAsrGlesCapabilities {
    GLint majorVersion = 0;
    GLint minorVersion = 0;
    GLint maxDrawBuffers = 0;
    GLint maxColorAttachments = 0;
    GLint maxTextureUnits = 0;
    GLint maxImageUnits = 0;
    GLint maxComputeInvocations = 0;
    bool computeShaders = false;
    bool imageLoadStore = false;
    bool r32fRenderable = false;
    bool rg32fRenderable = false;
    bool rgba16fRenderable = false;
    bool fourTargetFramebuffer = false;

    bool supportsAsrGles32() const {
        return (majorVersion > 3 || (majorVersion == 3 && minorVersion >= 2)) &&
            computeShaders && imageLoadStore &&
            maxImageUnits >= 4 && maxTextureUnits >= 16 &&
            maxDrawBuffers >= 4 && maxColorAttachments >= 4 &&
            r32fRenderable && rg32fRenderable && rgba16fRenderable &&
            fourTargetFramebuffer;
    }
};

// Probes the current GLES context. It creates only temporary 1x1 textures/FBOs
// and restores the GL state before returning.
ArmAsrGlesCapabilities probeArmAsrGlesCapabilities();

} // namespace bv::render
