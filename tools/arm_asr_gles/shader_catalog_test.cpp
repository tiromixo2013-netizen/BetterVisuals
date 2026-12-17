#include "ArmAsrGlesShaderCatalog.hpp"

#include <cassert>

int main() {
    using namespace bv::render;
    using Pass = arm::FfxmFsr2Pass;
    assert(ArmAsrGlesShaderCatalog::size() == 8);

    auto const* depth = ArmAsrGlesShaderCatalog::find(
        arm::FFXM_EFFECT_FSR2, Pass::FFXM_FSR2_PASS_DEPTH_CLIP);
    assert(depth);
    assert(depth->stage == ArmAsrGlesProgramStage::Fragment);
    assert(depth->label == "depth-clip");

    auto const* luminance = ArmAsrGlesShaderCatalog::find(
        arm::FFXM_EFFECT_FSR2, Pass::FFXM_FSR2_PASS_COMPUTE_LUMINANCE_PYRAMID);
    assert(luminance);
    assert(luminance->stage == ArmAsrGlesProgramStage::Compute);

    auto const* lock = ArmAsrGlesShaderCatalog::find(
        arm::FFXM_EFFECT_FSR2, Pass::FFXM_FSR2_PASS_LOCK);
    assert(lock);
    assert(lock->stage == ArmAsrGlesProgramStage::Compute);

    auto const* sharpen = ArmAsrGlesShaderCatalog::find(
        arm::FFXM_EFFECT_FSR2, Pass::FFXM_FSR2_PASS_ACCUMULATE_SHARPEN);
    assert(sharpen);
    assert(sharpen->upstreamPath.find("accumulate_pass_fs.glsl") != std::string_view::npos);

    assert(!ArmAsrGlesShaderCatalog::find(
        static_cast<arm::FfxmEffect>(99), Pass::FFXM_FSR2_PASS_DEPTH_CLIP));
    assert(!ArmAsrGlesShaderCatalog::find(
        arm::FFXM_EFFECT_FSR2, static_cast<arm::FfxmPass>(99)));
    return 0;
}
