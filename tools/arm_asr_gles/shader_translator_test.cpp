#include "ArmAsrGlesShaderTranslator.hpp"

#include <cassert>
#include <string>

using bv::render::ArmAsrGlesShaderTranslator;

int main() {
    constexpr char fragment[] = R"glsl(#version 450
layout(location = 0) out vec4 o_color;
layout(set = 1, binding = 2) uniform texture2D r_color;
layout(set = 0, binding = 0) uniform sampler s_PointClamp;
layout(set = 0, binding = 1) uniform sampler s_LinearClamp;
void main() {
    vec4 pointColor = texture(sampler2D(r_color, s_PointClamp), vec2(0.5));
    vec4 linearColor = texture(sampler2D(r_color, s_LinearClamp), vec2(0.5));
    o_color = pointColor + linearColor;
}
)glsl";

    auto translated = ArmAsrGlesShaderTranslator::translateFragment(fragment);
    assert(static_cast<bool>(translated));
    assert(translated.source.find("#version 320 es") != std::string::npos);
    assert(translated.source.find("precision highp float;") != std::string::npos);
    assert(translated.source.find("layout(location = 0)") != std::string::npos);
    assert(translated.source.find("layout(set") == std::string::npos);
    assert(translated.source.find("uniform texture2D") == std::string::npos);
    assert(translated.samplerPairs.size() == 2);
    assert(translated.source.find("u_asr_r_color_s_PointClamp") != std::string::npos);
    assert(translated.source.find("u_asr_r_color_s_LinearClamp") != std::string::npos);
    assert(translated.samplerPairs[0].textureName == "r_color");
    assert(translated.samplerPairs[0].samplerName == "s_PointClamp");

    constexpr char compute[] = R"glsl(#version 450
layout(local_size_x = 8) in;
layout(set = 0, binding = 0, rgba16f) uniform image2D rw_output;
void main() { imageStore(rw_output, ivec2(0), vec4(1.0)); }
)glsl";
    auto rejected = ArmAsrGlesShaderTranslator::translateFragment(compute);
    assert(!static_cast<bool>(rejected));
    assert(rejected.error.find("compute resources") != std::string::npos);

    constexpr char unexpanded[] = R"glsl(#version 450
#include "shared.glsl"
void main() {}
)glsl";
    auto includeRejected = ArmAsrGlesShaderTranslator::translateFragment(unexpanded);
    assert(!static_cast<bool>(includeRejected));
    assert(includeRejected.error.find("include-expanded") != std::string::npos);
    return 0;
}
