#pragma once

#include "ArmAsrGlesResourceRegistry.hpp"
#include "../../third_party/ArmASR/include/host/ffxm_interface.h"

#include <unordered_map>
#include <vector>

namespace bv::render {

// Maps Arm's public FfxmResource handles to owned or borrowed GLES objects.
// External FfxmResource::resource values are interpreted as GLuint handles
// encoded through uintptr_t, which is the contract for this GLES backend.
class ArmAsrFfxmResourceBridge final {
public:
    bool createResource(
        const arm::FfxmCreateResourceDescription& description,
        arm::FfxmResourceInternal& outResource);
    bool registerResource(
        const arm::FfxmResource& resource,
        arm::FfxmResourceInternal& outResource);
    arm::FfxmResource getResource(arm::FfxmResourceInternal resource) const;
    arm::FfxmResourceDescription getResourceDescription(
        arm::FfxmResourceInternal resource) const;
    bool destroyResource(arm::FfxmResourceInternal resource);
    void unregisterExternalResources();
    void clear();

private:
    static bool convertDescription(
        const arm::FfxmResourceDescription& source,
        ArmAsrGlesResourceDesc& destination);
    static bool convertFormat(
        arm::FfxmSurfaceFormat format, ArmAsrGlesResourceDesc& destination);

    ArmAsrGlesResourceRegistry m_registry;
    std::unordered_map<ArmAsrResourceHandle, arm::FfxmResourceDescription> m_descriptions;
    std::vector<ArmAsrResourceHandle> m_externalHandles;
};

} // namespace bv::render
