#include "ArmAsrGlesShaderTranslator.hpp"

#include <cassert>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

using bv::render::ArmAsrGlesShaderTranslator;

int main(int argc, char** argv) {
    constexpr char fragment[] = R"glsl(#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
layout(location = 0) out vec4 o_color;
layout(set = 1, binding = 2) uniform texture2D r_color;
layout(set = 0, binding = 0) uniform sampler s_PointClamp;
layout(set = 0, binding = 1) uniform sampler s_LinearClamp;
void main() {
    vec4 pointColor = texture(sampler2D(r_color, s_PointClamp), vec2(0.5));
    vec4 linearColor = texture(sampler2D(r_color, s_LinearClamp), vec2(0.5));
    vec4 lodColor = textureLod(r_color, vec2(0.5), 0.0);
    float depthLikeFetch = texelFetch(r_color, ivec2(0), 0).r;
    o_color = pointColor + linearColor + lodColor + vec4(depthLikeFetch);
}
)glsl";

    auto translated = ArmAsrGlesShaderTranslator::translateFragment(fragment);
    assert(static_cast<bool>(translated));
    assert(translated.source.find("#version 320 es") != std::string::npos);
    assert(translated.source.find("precision highp float;") != std::string::npos);
    assert(translated.source.find("layout(location = 0)") != std::string::npos);
    assert(translated.source.find("layout(set") == std::string::npos);
    assert(translated.source.find("uniform texture2D") == std::string::npos);
    assert(translated.source.find("GL_GOOGLE_include_directive") == std::string::npos);
    assert(translated.source.find("GL_EXT_samplerless_texture_functions") == std::string::npos);
    assert(translated.source.find("texelFetch(u_asr_r_color_s_PointClamp") != std::string::npos);
    assert(translated.samplerPairs.size() == 2);
    assert(translated.source.find("u_asr_r_color_s_PointClamp") != std::string::npos);
    assert(translated.source.find("u_asr_r_color_s_LinearClamp") != std::string::npos);
    assert(translated.source.find("textureLod(u_asr_r_color_s_LinearClamp") != std::string::npos);
    assert(translated.samplerPairs[0].textureName == "r_color");
    assert(translated.samplerPairs[0].samplerName == "s_PointClamp");

    constexpr char floatLiteralFixture[] = R"glsl(#version 450
#define FfxFloat32 float
layout(location = 0) out vec4 o_color;
void main() {
    FfxFloat32 x2 = 0.5;
    FfxFloat32 a = (2.0f / 5.0f) * x2 - 1;
    FfxFloat32 lanczos = ((25.0f / 16.0f) * a * a - (25.0f / 16.0f - 1)) * (x2 * x2);
    int keepInteger = 1;
    o_color = vec4(a + float(keepInteger));
}
)glsl";
    auto floatLiteralTranslated =
        ArmAsrGlesShaderTranslator::translateFragment(floatLiteralFixture);
    assert(static_cast<bool>(floatLiteralTranslated));
    assert(floatLiteralTranslated.source.find(
        "FfxFloat32 a = (2.0f / 5.0f) * x2 - 1.0;") != std::string::npos);
    assert(floatLiteralTranslated.source.find(
        "(25.0f / 16.0f - 1.0)") != std::string::npos);
    assert(floatLiteralTranslated.source.find("int keepInteger = 1;") != std::string::npos);

    constexpr char arrayInitializerFixture[] = R"glsl(#version 450
layout(location = 0) out vec4 o_color;
void main() {
    vec4 samples[2] = {
        vec4(1.0),
        vec4(0.0)
    };
    o_color = samples[0] + samples[1];
}
)glsl";
    auto arrayInitializerTranslated =
        ArmAsrGlesShaderTranslator::translateFragment(arrayInitializerFixture);
    assert(static_cast<bool>(arrayInitializerTranslated));
    assert(arrayInitializerTranslated.source.find("vec4 samples[2];") != std::string::npos);
    assert(arrayInitializerTranslated.source.find("samples[0] = vec4(1.0);") != std::string::npos);
    assert(arrayInitializerTranslated.source.find("samples[1] = vec4(0.0);") != std::string::npos);
    assert(arrayInitializerTranslated.source.find("vec4 samples[2] = {") == std::string::npos);

    constexpr char fragmentTokenPaste[] = R"glsl(#version 450
#define FFXM_HALF 1
#define FFXM_FSR2_CONCAT_ID(x, y) x ## y
#define FFXM_FSR2_CONCAT(x, y) FFXM_FSR2_CONCAT_ID(x, y)
#define FFXM_FSR2_SAMPLER_1D_0 Lanczos2
#define FFXM_FSR2_GET_LANCZOS_SAMPLER1D(x) FFXM_FSR2_CONCAT(FFXM_FSR2_SAMPLER_1D_, x)
#define Lanczos2 1
layout(location = 0) out vec4 o_color;
void main() {
    int samplerMode = FFXM_FSR2_GET_LANCZOS_SAMPLER1D(0);
    o_color = vec4(float(samplerMode));
}
)glsl";
    auto tokenPasteTranslated =
        ArmAsrGlesShaderTranslator::translateFragment(fragmentTokenPaste);
    if (!tokenPasteTranslated) {
        std::fprintf(stderr, "token-paste fixture translation failed: %s\\n",
            tokenPasteTranslated.error.c_str());
    }
    assert(static_cast<bool>(tokenPasteTranslated));
    assert(tokenPasteTranslated.source.find("##") == std::string::npos);
    assert(tokenPasteTranslated.source.find("#define FFXM_HALF 0") != std::string::npos);
    assert(tokenPasteTranslated.source.find("#define FFXM_HALF 1") == std::string::npos);
    assert(tokenPasteTranslated.source.find(
        "#define FFXM_FSR2_GET_LANCZOS_SAMPLER1D(x) Lanczos2") != std::string::npos);

    constexpr char bitfieldInsertWrapper[] = R"glsl(#version 450
#define FfxUInt32 uint
FfxUInt32 bitfieldInsert(FfxUInt32 src, FfxUInt32 ins, FfxUInt32 mask) {
    return (ins & mask) | (src & (~mask));
}
layout(location = 0) out vec4 o_color;
void main() {
    uint v = bitfieldInsert(15u, 3u, 7u);
    uint builtin = bitfieldInsert(15u, 3u, 0u, 2u);
    o_color = vec4(float(v + builtin));
}
)glsl";
    auto bitfieldInsertTranslated =
        ArmAsrGlesShaderTranslator::translateFragment(bitfieldInsertWrapper);
    assert(static_cast<bool>(bitfieldInsertTranslated));
    assert(bitfieldInsertTranslated.source.find("FfxUInt32 ffxmBitfieldInsert(") != std::string::npos);
    assert(bitfieldInsertTranslated.source.find("FfxUInt32 bitfieldInsert(") == std::string::npos);
    assert(bitfieldInsertTranslated.source.find("uint v = ffxmBitfieldInsert(15u, 3u, 7u);") != std::string::npos);
    assert(bitfieldInsertTranslated.source.find("uint builtin = bitfieldInsert(15u, 3u, 0u, 2u);") != std::string::npos);

    constexpr char bitfieldWrapper[] = R"glsl(#version 450
#define FfxUInt32 uint
#define FfxInt32 int
FfxUInt32 bitfieldExtract(FfxUInt32 src, FfxUInt32 off, FfxUInt32 bits) {
    return bitfieldExtract(src, FfxInt32(off), FfxInt32(bits));
}
layout(location = 0) out vec4 o_color;
void main() {
    uint v = bitfieldExtract(255u, 0u, 4u);
    o_color = vec4(float(v));
}
)glsl";
    auto bitfieldTranslated =
        ArmAsrGlesShaderTranslator::translateFragment(bitfieldWrapper);
    assert(static_cast<bool>(bitfieldTranslated));
    assert(bitfieldTranslated.source.find("FfxUInt32 ffxmBitfieldExtract(") != std::string::npos);
    assert(bitfieldTranslated.source.find("return bitfieldExtract(src, FfxInt32(off), FfxInt32(bits));") != std::string::npos);
    assert(bitfieldTranslated.source.find("FfxUInt32 bitfieldExtract(") == std::string::npos);
    assert(bitfieldTranslated.source.find("uint v = ffxmBitfieldExtract(255u, 0u, 4u);") != std::string::npos);

    constexpr char vectorBraceInitializer[] = R"glsl(#version 450
layout(location = 0) out vec4 o_color;
void main() {
    vec2 sharpness = {0.25, 0.75};
    o_color = vec4(sharpness, 0.0, 1.0);
}
)glsl";
    auto vectorBraceTranslated =
        ArmAsrGlesShaderTranslator::translateFragment(vectorBraceInitializer);
    assert(static_cast<bool>(vectorBraceTranslated));
    assert(vectorBraceTranslated.source.find("vec2 sharpness = vec2(0.25, 0.75);") != std::string::npos);

    constexpr char rcasUnsignedZeros[] = R"glsl(#version 450
layout(location = 0) out vec4 o_color;
void FsrRcasCon(uvec4 con, float sharpness) {
    con[2] = 0;
    con[3] = 0;
}
void main() { o_color = vec4(1.0); }
)glsl";
    auto rcasZeroTranslated =
        ArmAsrGlesShaderTranslator::translateFragment(rcasUnsignedZeros);
    assert(static_cast<bool>(rcasZeroTranslated));
    assert(rcasZeroTranslated.source.find("con[2] = 0u;") != std::string::npos);
    assert(rcasZeroTranslated.source.find("con[3] = 0u;") != std::string::npos);

    constexpr char continuedMacroPaste[] = R"glsl(#version 450
#define FFXM_HLSL_TYPE_ALIAS(Prefix) \
    typedef FFXM_MIN16_F Prefix##_F;
layout(location = 0) out vec4 o_color;
void main() {
    o_color = vec4(1.0);
}
)glsl";
    auto continuedMacroTranslated =
        ArmAsrGlesShaderTranslator::translateFragment(continuedMacroPaste);
    assert(static_cast<bool>(continuedMacroTranslated));
    assert(continuedMacroTranslated.source.find("##") == std::string::npos);
    assert(continuedMacroTranslated.source.find("Prefix___F") != std::string::npos);

    constexpr char compute[] = R"glsl(#version 450
#define FFXM_HALF 1
layout(local_size_x = 8) in;
layout(set = 0, binding = 0, rgba16f) writeonly uniform image2D rw_output;
const float kGlobalValue = 2.0;
void main() {
    const float runtimeValue = float(gl_GlobalInvocationID.x);
    imageStore(rw_output, ivec2(0), vec4(runtimeValue + kGlobalValue));
}
)glsl";
    auto computeTranslated = ArmAsrGlesShaderTranslator::translateCompute(compute);
    assert(static_cast<bool>(computeTranslated));
    assert(computeTranslated.source.find("#version 320 es") != std::string::npos);
    assert(computeTranslated.source.find("#define FFXM_HALF 0") != std::string::npos);
    assert(computeTranslated.source.find("#define FFXM_HALF 1") == std::string::npos);
    assert(computeTranslated.source.find("#define FFXM_FSR2_OPTION_INVERTED_DEPTH 0") != std::string::npos);
    assert(computeTranslated.source.find("#ifndef FFXM_FSR2_OPTION_HDR_COLOR_INPUT\n#define FFXM_FSR2_OPTION_HDR_COLOR_INPUT 0\n#endif\n") != std::string::npos);
    assert(computeTranslated.source.find("\\n") == std::string::npos);
    assert(computeTranslated.source.find("layout(local_size_x = 8)") != std::string::npos);
    assert(computeTranslated.source.find("precision highp image2D;") != std::string::npos);
    assert(computeTranslated.source.find("precision highp uimage2D;") != std::string::npos);
    assert(computeTranslated.source.find("precision highp iimage2D;") != std::string::npos);
    assert(computeTranslated.source.find("layout(rgba16f)") != std::string::npos);
    assert(computeTranslated.source.find("const float kGlobalValue = 2.0;") != std::string::npos);
    assert(computeTranslated.source.find("const float runtimeValue") == std::string::npos);
    assert(computeTranslated.source.find("float runtimeValue = float(gl_GlobalInvocationID.x);") != std::string::npos);
    assert(computeTranslated.source.find("imageStore") != std::string::npos);

    constexpr char computeSpdBarrier[] = R"glsl(#version 450
#define FFXM_SPD_NO_WAVE_OPERATIONS 0
#define FFXM_GROUP_MEMORY_BARRIER
layout(local_size_x = 8) in;
void ffxSpdWorkgroupShuffleBarrier() {
    FFXM_GROUP_MEMORY_BARRIER();
}
void main() {
    ffxSpdWorkgroupShuffleBarrier();
}
)glsl";
    auto spdBarrierTranslated =
        ArmAsrGlesShaderTranslator::translateCompute(computeSpdBarrier);
    assert(static_cast<bool>(spdBarrierTranslated));
    assert(spdBarrierTranslated.source.find(
        "#define FFXM_GROUP_MEMORY_BARRIER() groupMemoryBarrier(); barrier()") != std::string::npos);
    assert(spdBarrierTranslated.source.find("memoryBarrier(); barrier();") == std::string::npos);
    assert(spdBarrierTranslated.source.find("groupMemoryBarrier()") == std::string::npos);
    assert(spdBarrierTranslated.source.find("FFXM_GROUP_MEMORY_BARRIER();") != std::string::npos);
    assert(spdBarrierTranslated.source.find("barrier()") != std::string::npos);
    assert(spdBarrierTranslated.source.find(
        "#undef FFXM_SPD_NO_WAVE_OPERATIONS\n#define FFXM_SPD_NO_WAVE_OPERATIONS 1") != std::string::npos);

    constexpr char computeWithTexture[] = R"glsl(#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(local_size_x = 8) in;
layout(set = 1, binding = 0) uniform texture2D r_input;
layout(set = 0, binding = 0, rgba16f) writeonly uniform image2D rw_output;
layout(set = 0, binding = 1) uniform sampler s_PointClamp;
void main() {
    vec4 c = texture(sampler2D(r_input, s_PointClamp), vec2(0.5));
    vec4 d = texelFetch(r_input, ivec2(0), 0);
    imageStore(rw_output, ivec2(0), c + d);
}
)glsl";
    auto computeTextureTranslated =
        ArmAsrGlesShaderTranslator::translateCompute(computeWithTexture);
    assert(static_cast<bool>(computeTextureTranslated));
    assert(computeTextureTranslated.samplerPairs.size() == 1);
    assert(computeTextureTranslated.source.find("uniform sampler2D u_asr_r_input_s_PointClamp;") != std::string::npos);
    assert(computeTextureTranslated.source.find("sampler2D(r_input") == std::string::npos);
    assert(computeTextureTranslated.source.find("texelFetch(u_asr_r_input_s_PointClamp") != std::string::npos);
    assert(computeTextureTranslated.source.find("GL_EXT_samplerless_texture_functions") == std::string::npos);

    constexpr char fragmentImage[] = R"glsl(#version 450
layout(location = 0) out vec4 o_color;
layout(set = 1, binding = 3, rgba32f) uniform image2D rw_history;
void main() {
    vec4 history = imageLoad(rw_history, ivec2(0));
    imageStore(rw_history, ivec2(0), history + vec4(0.01));
    o_color = history;
}
)glsl";
    auto fragmentImageTranslated =
        ArmAsrGlesShaderTranslator::translateFragment(fragmentImage);
    assert(static_cast<bool>(fragmentImageTranslated));
    assert(fragmentImageTranslated.source.find("#version 320 es") != std::string::npos);
    assert(fragmentImageTranslated.source.find("layout(rgba32f)") != std::string::npos);
    assert(fragmentImageTranslated.source.find("imageLoad") != std::string::npos);
    assert(fragmentImageTranslated.source.find("imageStore") != std::string::npos);
    assert(fragmentImageTranslated.source.find("precision highp image2D;") != std::string::npos);

    auto rejected = ArmAsrGlesShaderTranslator::translateFragment(compute);
    assert(!static_cast<bool>(rejected));
    assert(rejected.error.find("compute-stage resources") != std::string::npos);

    constexpr char unexpanded[] = R"glsl(#version 450
#include "shared.glsl"
void main() {}
)glsl";
    auto includeRejected = ArmAsrGlesShaderTranslator::translateFragment(unexpanded);
    assert(!static_cast<bool>(includeRejected));
    assert(includeRejected.error.find("include-expanded") != std::string::npos);
    if (argc == 4 && std::string(argv[1]) == "--fragment") {
        std::ifstream input(argv[2], std::ios::binary);
        assert(input.good());
        std::string source((std::istreambuf_iterator<char>(input)),
            std::istreambuf_iterator<char>());
        auto translatedFragment = ArmAsrGlesShaderTranslator::translateFragment(source);
        if (!translatedFragment) {
            std::fprintf(stderr, "fragment shader translation failed: %s\\n",
                translatedFragment.error.c_str());
            return 2;
        }
        std::ofstream output(argv[3], std::ios::binary);
        assert(output.good());
        output << translatedFragment.source;
        assert(output.good());
    }
    if (argc == 4 && std::string(argv[1]) == "--compute") {
        std::ifstream input(argv[2], std::ios::binary);
        assert(input.good());
        std::string source((std::istreambuf_iterator<char>(input)),
            std::istreambuf_iterator<char>());
        auto translatedCompute = ArmAsrGlesShaderTranslator::translateCompute(source);
        if (!translatedCompute) {
            std::fprintf(stderr, "compute shader translation failed: %s\\n",
                translatedCompute.error.c_str());
            return 2;
        }
        std::ofstream output(argv[3], std::ios::binary);
        assert(output.good());
        output << translatedCompute.source;
        assert(output.good());
    }
    return 0;
}
