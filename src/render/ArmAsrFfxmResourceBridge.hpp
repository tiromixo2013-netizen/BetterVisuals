#pragma once

#include "ArmAsrGlesResourceRegistry.hpp"
#include "AngleSharedResourceBridge.hpp"
#include "../../third_party/ArmASR/include/host/ffxm_interface.h"

#include <unordered_map>
#include <vector>

namespace bv::render {

// Maps Arm's public FfxmResource handles to owned or borrowed GLES objects.
class ArmAsrFfxmResourceBridge final {
public:
    bool createResource(const arm::FfxmCreateResourceDescription&, arm::FfxmResourceInternal&);
    bool registerResource(const arm::FfxmResource&, arm::FfxmResourceInternal&);
    // Registers the ANGLE-imported shared EGLImage texture as a borrowed ASR resource.
    bool registerSharedTexture(const AngleSharedResourceBridge&, const arm::FfxmResourceDescription&, arm::FfxmResourceInternal&);
    arm::FfxmResource getResource(arm::FfxmResourceInternal) const;
    arm::FfxmResourceDescription getResourceDescription(arm::FfxmResourceInternal) const;
    bool destroyResource(arm::FfxmResourceInternal);
    void unregisterExternalResources();
    void clear();

    const ArmAsrGlesResourceRegistry& registry() const { return m_registry; }

private:
    static bool convertDescription(const arm::FfxmResourceDescription&, ArmAsrGlesResourceDesc&, bool applyGlesWorkarounds);
    static bool convertFormat(arm::FfxmSurfaceFormat, ArmAsrGlesResourceDesc&, bool applyGlesWorkarounds);
    ArmAsrGlesResourceRegistry m_registry;
    std::unordered_map<ArmAsrResourceHandle, arm::FfxmResourceDescription> m_descriptions;
    std::vector<ArmAsrResourceHandle> m_externalHandles;
};

} // namespace bv::render
