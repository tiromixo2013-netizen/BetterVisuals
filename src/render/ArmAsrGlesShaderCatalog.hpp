#pragma once

#include "../../third_party/ArmASR/include/host/ffxm_fsr2.h"
#include "../../third_party/ArmASR/include/host/ffxm_interface.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace bv::render {

enum class ArmAsrGlesProgramStage : std::uint8_t {
    Fragment,
    Compute,
};

struct ArmAsrGlesShaderEntry {
    arm::FfxmFsr2Pass pass;
    ArmAsrGlesProgramStage stage;
    std::string_view upstreamPath;
    std::string_view label;
};

// Metadata for the exact GLSL entrypoints shipped by the pinned Arm ASR
// Generic Library revision. This is deliberately not a claim that these
// Vulkan-dialect sources are already valid GLES programs.
class ArmAsrGlesShaderCatalog final {
public:
    static ArmAsrGlesShaderEntry const* find(
        arm::FfxmEffect effect, arm::FfxmPass pass);
    static std::size_t size();

    // Returns the exact include-expanded upstream GLSL 450 source embedded at
    // build time. It is not GLES-translated or runtime-compiled by this API.
    static std::string_view source(ArmAsrGlesShaderEntry const& entry);
    static std::string_view fullscreenVertexSource();
};

} // namespace bv::render
