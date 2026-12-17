#include "ArmAsrGlesShaderCatalog.hpp"
#include "ArmAsrGlesShaderSources.generated.hpp"

#include <array>

namespace bv::render {
namespace {

using Pass = arm::FfxmFsr2Pass;
using Stage = ArmAsrGlesProgramStage;

template <std::size_t N>\nconstexpr std::string_view sourceView(const char (&source)[N]) {\n    return {source, N - 1};\n}\n\nconstexpr std::array<ArmAsrGlesShaderEntry, 8> kEntries{{
    {Pass::FFXM_FSR2_PASS_DEPTH_CLIP, Stage::Fragment,
     "src/backends/vk/shaders/fsr2/glsl/ffxm_fsr2_depth_clip_pass_fs.glsl", "depth-clip"},
    {Pass::FFXM_FSR2_PASS_RECONSTRUCT_PREVIOUS_DEPTH, Stage::Fragment,
     "src/backends/vk/shaders/fsr2/glsl/ffxm_fsr2_reconstruct_previous_depth_pass_fs.glsl", "reconstruct-previous-depth"},
    {Pass::FFXM_FSR2_PASS_LOCK, Stage::Compute,
     "src/backends/vk/shaders/fsr2/glsl/ffxm_fsr2_lock_pass.glsl", "lock"},
    {Pass::FFXM_FSR2_PASS_ACCUMULATE, Stage::Fragment,
     "src/backends/vk/shaders/fsr2/glsl/ffxm_fsr2_accumulate_pass_fs.glsl", "accumulate"},
    {Pass::FFXM_FSR2_PASS_ACCUMULATE_SHARPEN, Stage::Fragment,
     "src/backends/vk/shaders/fsr2/glsl/ffxm_fsr2_accumulate_pass_fs.glsl", "accumulate-sharpen"},
    {Pass::FFXM_FSR2_PASS_RCAS, Stage::Fragment,
     "src/backends/vk/shaders/fsr2/glsl/ffxm_fsr2_rcas_pass_fs.glsl", "rcas"},
    {Pass::FFXM_FSR2_PASS_COMPUTE_LUMINANCE_PYRAMID, Stage::Compute,
     "src/backends/vk/shaders/fsr2/glsl/ffxm_fsr2_compute_luminance_pyramid_pass.glsl", "compute-luminance-pyramid"},
    {Pass::FFXM_FSR2_PASS_GENERATE_REACTIVE, Stage::Fragment,
     "src/backends/vk/shaders/fsr2/glsl/ffxm_fsr2_autogen_reactive_pass_fs.glsl", "generate-reactive"},
}};

} // namespace

ArmAsrGlesShaderEntry const* ArmAsrGlesShaderCatalog::find(
    arm::FfxmEffect effect, arm::FfxmPass pass) {
    if (effect != arm::FFXM_EFFECT_FSR2) return nullptr;
    for (auto const& entry : kEntries) {
        if (static_cast<arm::FfxmPass>(entry.pass) == pass) return &entry;
    }
    return nullptr;
}

std::size_t ArmAsrGlesShaderCatalog::size() {
    return kEntries.size();
}

std::string_view ArmAsrGlesShaderCatalog::source(
    ArmAsrGlesShaderEntry const& entry) {
    if (entry.label == "depth-clip") return sourceView(generated::kDepthClip);
    if (entry.label == "reconstruct-previous-depth") return sourceView(generated::kReconstructPreviousDepth);
    if (entry.label == "lock") return sourceView(generated::kLock);
    if (entry.label == "accumulate" || entry.label == "accumulate-sharpen")
        return sourceView(generated::kAccumulate);
    if (entry.label == "rcas") return sourceView(generated::kRcas);
    if (entry.label == "compute-luminance-pyramid") return sourceView(generated::kLuminancePyramid);
    if (entry.label == "generate-reactive") return sourceView(generated::kGenerateReactive);
    return {};
}

std::string_view ArmAsrGlesShaderCatalog::fullscreenVertexSource() {
    return sourceView(generated::kFullscreenVertex);
}

} // namespace bv::render
