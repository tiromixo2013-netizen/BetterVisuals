#include "ArmAsrGlesShaderCatalog.hpp"

#include <array>

namespace bv::render {
namespace {

using Pass = arm::FfxmFsr2Pass;
using Stage = ArmAsrGlesProgramStage;

constexpr std::array<ArmAsrGlesShaderEntry, 8> kEntries{{
    {Pass::FFXM_FSR2_PASS_DEPTH_CLIP, Stage::Fragment,
     "src/backends/vk/shaders/fsr2/glsl/ffxm_fsr2_depth_clip_pass_fs.glsl", "depth-clip"},
    {Pass::FFXM_FSR2_PASS_RECONSTRUCT_PREVIOUS_DEPTH, Stage::Fragment,
     "src/backends/vk/shaders/fsr2/glsl/ffxm_fsr2_reconstruct_previous_depth_pass_fs.glsl", "reconstruct-previous-depth"},
    {Pass::FFXM_FSR2_PASS_LOCK, Stage::Fragment,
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

} // namespace bv::render
