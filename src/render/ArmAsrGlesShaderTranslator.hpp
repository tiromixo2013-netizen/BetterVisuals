#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace bv::render {

// The first GLES port deliberately targets fragment passes only. Compute/image
// resources require a separate capability-aware path and are rejected here.
struct ArmAsrGlesSamplerPair {
    std::string textureName;
    std::string samplerName;
    std::string uniformName;
    std::uint32_t textureBinding = 0;
};

struct ArmAsrGlesShaderTranslation {
    std::string source;
    std::vector<ArmAsrGlesSamplerPair> samplerPairs;
    std::string error;

    explicit operator bool() const { return error.empty() && !source.empty(); }
};

class ArmAsrGlesShaderTranslator final {
public:
    // Accepts a fully include-expanded Arm GLSL 450 fragment shader and emits
    // GLSL ES 3.20 with combined sampler uniforms. It does not compile or link
    // the result; the caller must bind each reported texture/sampler pair.
    static ArmAsrGlesShaderTranslation translateFragment(
        std::string_view vulkanGlsl);

    // Conservative GLES 3.2 compute dialect adapter. Supports image load/store
    // and workgroup layouts; separate texture/sampler resources remain rejected.
    static ArmAsrGlesShaderTranslation translateCompute(
        std::string_view vulkanGlsl);
};

} // namespace bv::render
