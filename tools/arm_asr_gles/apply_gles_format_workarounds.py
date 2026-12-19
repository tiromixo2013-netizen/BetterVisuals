#!/usr/bin/env python3
"""Apply narrowly scoped GLES 3.2 workarounds to the pinned Arm FSR2 sources.

GLES image load/store does not permit the upstream two-component exposure
image to be declared as a general read/write rg32f image. Represent the two
exposure floats as two adjacent R32F texels instead. The helper API remains
FfxFloat32x2, so the FSR2 algorithm still reads and writes the same two values.
"""
from __future__ import annotations

from pathlib import Path
import re
import sys


def replace_exact(path: Path, old: str, new: str, expected: int = 1) -> None:
    source = path.read_text(encoding="utf-8")
    old_count = source.count(old)
    new_count = source.count(new)
    # When the replacement embeds the original declaration (e.g. adding a
    # second format constant after an existing one), old_count also sees the
    # substring inside the replacement. Prefer the completed replacement.
    if old in new and new_count >= expected:
        return
    if old_count == expected:
        path.write_text(source.replace(old, new), encoding="utf-8")
        return
    if old_count == 0 and new_count >= expected:
        return
    raise RuntimeError(
        f"{path}: expected {expected} occurrence(s); found old={old_count}, new={new_count}"
    )


def patch_unsigned_workgroup_vector_multipliers(path: Path) -> int:
    """Make integer literals match the uint type of SPD workgroup coordinates."""
    source = path.read_text(encoding="utf-8")
    pattern = re.compile(r"(workGroupID\.(?:xy|x|y)\s*\*\s*)(\d+)(?![A-Za-z0-9_])")
    patched, count = pattern.subn(lambda match: match.group(1) + match.group(2) + "u", source)
    if count:
        path.write_text(patched, encoding="utf-8")
    elif re.search(r"workGroupID\.(?:xy|x|y)\s*\*\s*\d+(?![A-Za-z0-9_])", source):
        raise RuntimeError(f"{path}: failed to normalize unsigned workgroup multipliers")
    return count

def patch_unsigned_spd_arithmetic(path: Path) -> int:
    """Suffix integer arithmetic operands used with SPD uint coordinates."""
    source = path.read_text(encoding="utf-8")
    output = []
    count = 0
    unsigned_names = re.compile(r"\b(?:x|y|i|workGroupID|localInvocationIndex|mip|mips|baseMip|numWorkGroups|slice)\b")
    integer_operand = re.compile(r"([+*/%\\-]\s*)(\d+)(?![A-Za-z0-9_.])")
    for line in source.splitlines(keepends=True):
        stripped = line.lstrip()
        if stripped.startswith(("//", "/*", "*", "*/")) or not unsigned_names.search(line):
            output.append(line)
            continue
        patched, replacements = integer_operand.subn(
            lambda match: match.group(1) + match.group(2) + "u", line
        )
        output.append(patched)
        count += replacements
    patched_source = "".join(output)
    remaining = next(
        (
            line for line in patched_source.splitlines()
            if not line.lstrip().startswith(("//", "/*", "*", "*/"))
            and unsigned_names.search(line)
            and integer_operand.search(line)
        ),
        None,
    )
    if count < 8 and remaining:
        raise RuntimeError(
            f"{path}: expected multiple unsigned SPD arithmetic operands; found {count}"
        )
    path.write_text(patched_source, encoding="utf-8")
    return count


def main() -> int:
    root = Path(__file__).resolve().parents[2] / "third_party" / "ArmASR"
    callbacks = root / "include/gpu/fsr2/ffxm_fsr2_callbacks_glsl.h"
    fsr2_common = root / "include/gpu/fsr2/ffxm_fsr2_common.h"
    luma_header = root / "include/gpu/fsr2/ffxm_fsr2_compute_luminance_pyramid.h"
    spd_header = root / "include/gpu/spd/ffxm_spd.h"
    fsr2_cpp = root / "src/components/fsr2/ffxm_fsr2.cpp"
    fsr2_sample = root / "include/gpu/fsr2/ffxm_fsr2_sample.h"
    upsample_header = root / "include/gpu/fsr2/ffxm_fsr2_upsample.h"
    reproject_header = root / "include/gpu/fsr2/ffxm_fsr2_reproject.h"
    accumulate_header = root / "include/gpu/fsr2/ffxm_fsr2_accumulate.h"
    fsr2_depth_clip = root / "include/gpu/fsr2/ffxm_fsr2_depth_clip.h"
    fsr1_common = root / "include/gpu/fsr1/ffxm_fsr1.h"
    glsl_core = root / "include/gpu/ffxm_core_glsl.h"
    gpu_common = root / "include/gpu/ffxm_core_gpu_common.h"
    gpu_common_half = root / "include/gpu/ffxm_core_gpu_common_half.h"
    rcas_pass = root / "src/backends/vk/shaders/fsr2/glsl/ffxm_fsr2_rcas_pass_fs.glsl"
    reactive_pass = root / "src/backends/vk/shaders/fsr2/glsl/ffxm_fsr2_autogen_reactive_pass_fs.glsl"
    if not callbacks.is_file() or not fsr2_common.is_file() or not luma_header.is_file() or not spd_header.is_file() or not fsr2_cpp.is_file() or not fsr2_sample.is_file() or not upsample_header.is_file() or not reproject_header.is_file() or not accumulate_header.is_file() or not fsr2_depth_clip.is_file() or not fsr1_common.is_file() or not glsl_core.is_file() or not gpu_common.is_file() or not gpu_common_half.is_file() or not rcas_pass.is_file() or not reactive_pass.is_file():
        print("Arm ASR submodule is missing expected FSR2 sources", file=sys.stderr)
        return 2

    # Reactive flags are uint values. Normalize every bit-test in this pass,
    # not only the two tonemap flags: upstream also tests component-max and threshold.
    reactive_source = reactive_pass.read_text(encoding="utf-8")
    reactive_source, reactive_flag_count = re.subn(
        r"(GenReactiveFlags\(\)\s*&\s*)(FFXM_FSR2_AUTOREACTIVEFLAGS_[A-Z0-9_]+)(\s*\)\s*!=\s*)0(?=\s*\))",
        lambda match: f"{match.group(1)}uint({match.group(2)}){match.group(3)}0u",
        reactive_source,
    )
    normalized_flag_count = len(re.findall(
        r"GenReactiveFlags\(\)\s*&\s*uint\(FFXM_FSR2_AUTOREACTIVEFLAGS_[A-Z0-9_]+\)\s*\)\s*!=\s*0u",
        reactive_source,
    ))
    if normalized_flag_count < 4:
        raise RuntimeError(
            f"{reactive_pass}: expected at least four normalized reactive flag tests; "
            f"found {normalized_flag_count}"
        )
    reactive_source, threshold_literal_count = re.subn(
        r"(\?\s*)0(\s*:\s*GenReactiveBinaryValue\(\))",
        r"\g<1>0.0f\g<2>",
        reactive_source,
    )
    normalized_threshold_count = len(re.findall(
        r"\?\s*0\.0f\s*:\s*GenReactiveBinaryValue\(\)",
        reactive_source,
    ))
    if normalized_threshold_count != 1:
        raise RuntimeError(
            f"{reactive_pass}: expected one normalized float threshold ternary; "
            f"found {normalized_threshold_count}"
        )
    reactive_pass.write_text(reactive_source, encoding="utf-8")

    # Reactive flags are uint values. GLSL ES does not implicitly mix
    # uint and int operands in bitwise expressions.
    # RCAS constants are uints. The upstream integer zero literals compile
    # on desktop GLSL but fail strict GLSL ES 3.20 type checking.
    # RCAS() accepts an unsigned pixel coordinate (uvec2). Keep the
    # fragment entrypoint argument type consistent with that API.
    replace_exact(
        rcas_pass,
        "FfxInt32x2 uPixelCoord = FfxInt32x2(gl_FragCoord.xy);\n"
        "    RCASOutputs result = RCAS(uPixelCoord);",
        "FfxUInt32x2 uPixelCoord = FfxUInt32x2(gl_FragCoord.xy);\n"
        "    RCASOutputs result = RCAS(uPixelCoord);",
    )
    replace_exact(
        fsr1_common,
        "     con[2] = 0;\n     con[3] = 0;",
        "     con[2] = 0u;\n     con[3] = 0u;",
    )

    # GLSL ES exposes bitfieldExtract as a built-in overload with signed
    # offset/count. The upstream uint overload reuses the built-in name,
    # which glslang rejects as a redeclaration. Give the wrapper a distinct
    # name and update the two uint call sites in the quad-remap helpers.
    replace_exact(
        glsl_core,
        "FfxUInt32 bitfieldExtract(FfxUInt32 src, FfxUInt32 off, FfxUInt32 bits)\n{\n    return bitfieldExtract(src, FfxInt32(off), FfxInt32(bits));\n}",
        "FfxUInt32 ffxmBitfieldExtract(FfxUInt32 src, FfxUInt32 off, FfxUInt32 bits)\n{\n    return bitfieldExtract(src, FfxInt32(off), FfxInt32(bits));\n}",
    )
    replace_exact(
        glsl_core,
        "FfxUInt32 bitfieldInsert(FfxUInt32 src, FfxUInt32 ins, FfxUInt32 mask)\n{\n    return (ins & mask) | (src & (~mask));\n}",
        "FfxUInt32 ffxmBitfieldInsert(FfxUInt32 src, FfxUInt32 ins, FfxUInt32 mask)\n{\n    return (ins & mask) | (src & (~mask));\n}",
    )
    replace_exact(
        gpu_common,
        "return FfxUInt32x2(bitfieldExtract(a, 1u, 3u), bitfieldInsertMask(bitfieldExtract(a, 3u, 3u), a, 1u));",
        "return FfxUInt32x2(ffxmBitfieldExtract(a, 1u, 3u), bitfieldInsertMask(ffxmBitfieldExtract(a, 3u, 3u), a, 1u));",
    )
    replace_exact(
        gpu_common_half,
        "return FfxUInt16x2(bitfieldExtract(a, 1u, 3u), bitfieldInsertMask(bitfieldExtract(a, 3u, 3u), a, 1u));",
        "return FfxUInt16x2(ffxmBitfieldExtract(a, 1u, 3u), bitfieldInsertMask(ffxmBitfieldExtract(a, 3u, 3u), a, 1u));",
    )

    # All remaining uint call sites in the GLSL GPU-common helpers must use
    # the renamed wrapper too (the wave-reduction path has additional calls).
    for header in (gpu_common, gpu_common_half):
        source = header.read_text(encoding="utf-8")
        source = source.replace("bitfieldExtract(", "ffxmBitfieldExtract(")
        header.write_text(source, encoding="utf-8")

    replace_exact(
        callbacks,
        "#if FFXM_SHADER_PLATFORM_GLES_3_2\n"
        "#define FFXM_UAV_RG_QUALIFIER rg32f\n"
        "#else\n"
        "#define FFXM_UAV_RG_QUALIFIER rgba32f\n"
        "#endif",
        "#if FFXM_SHADER_PLATFORM_GLES_3_2\n"
        "#define FFXM_UAV_RG_QUALIFIER rg32f\n"
        "#define FFXM_UAV_AUTO_EXPOSURE_QUALIFIER r32f\n"
        "#else\n"
        "#define FFXM_UAV_RG_QUALIFIER rgba32f\n"
        "#define FFXM_UAV_AUTO_EXPOSURE_QUALIFIER rgba32f\n"
        "#endif",
    )
    replace_exact(
        callbacks,
        "FSR2_BIND_UAV_AUTO_EXPOSURE, FFXM_UAV_RG_QUALIFIER",
        "FSR2_BIND_UAV_AUTO_EXPOSURE, FFXM_UAV_AUTO_EXPOSURE_QUALIFIER",
    )
    # texelFetch coordinates are signed ivec2; the depth-clip path also
    # samples neighboring pixels using negative offsets at image boundaries.
    replace_exact(
        callbacks,
        "FfxFloat32 LoadTransparencyAndCompositionMask(FfxUInt32x2 iPxPos)",
        "FfxFloat32 LoadTransparencyAndCompositionMask(FfxInt32x2 iPxPos)",
    )
    replace_exact(
        callbacks,
        "return imageLoad(rw_auto_exposure, ivec2(0, 0)).xy;",
        "return FfxFloat32x2(\n"
        "        imageLoad(rw_auto_exposure, ivec2(0, 0)).x,\n"
        "        imageLoad(rw_auto_exposure, ivec2(1, 0)).x);",
    )
    replace_exact(
        callbacks,
        "imageStore(rw_auto_exposure, ivec2(0, 0), vec4(value, 0.0f, 0.0f));",
        "imageStore(rw_auto_exposure, ivec2(0, 0), vec4(value.x, 0.0f, 0.0f, 0.0f));\n"
        "    imageStore(rw_auto_exposure, ivec2(1, 0), vec4(value.y, 0.0f, 0.0f, 0.0f));",
    )
    replace_exact(
        callbacks,
        "imageAtomicAdd(rw_spd_global_atomic, ivec2(0, 0), 1);",
        "imageAtomicAdd(rw_spd_global_atomic, ivec2(0, 0), 1u);",
    )
    # GLES 3.2 image load/store only accepts the portable image formats
    # selected below. Keep the image qualifiers and FSR2 internal texture
    # formats in lockstep; changing only the shader qualifier would make
    # glBindImageTexture incompatible with the underlying texture storage.
    for old, new in (
        ("binding = FSR2_BIND_UAV_DILATED_MOTION_VECTORS, rg16f",
         "binding = FSR2_BIND_UAV_DILATED_MOTION_VECTORS, rgba16f"),
        ("binding = FSR2_BIND_UAV_DILATED_DEPTH, r16f",
         "binding = FSR2_BIND_UAV_DILATED_DEPTH, r32f"),
        ("binding = FSR2_BIND_UAV_LOCK_STATUS, rg16f",
         "binding = FSR2_BIND_UAV_LOCK_STATUS, rgba16f"),
        ("binding = FSR2_BIND_UAV_LOCK_INPUT_LUMA, r16f",
         "binding = FSR2_BIND_UAV_LOCK_INPUT_LUMA, r32f"),
        ("binding = FSR2_BIND_UAV_NEW_LOCKS, r8)",
         "binding = FSR2_BIND_UAV_NEW_LOCKS, r32f)"),
        ("binding = FSR2_BIND_UAV_PREPARED_INPUT_COLOR, rgba16)",
         "binding = FSR2_BIND_UAV_PREPARED_INPUT_COLOR, rgba16f)"),
        ("binding = FSR2_BIND_UAV_EXPOSURE_MIP_LUMA_CHANGE, r16f",
         "binding = FSR2_BIND_UAV_EXPOSURE_MIP_LUMA_CHANGE, r32f"),
        ("binding = FSR2_BIND_UAV_EXPOSURE_MIP_5, r16f",
         "binding = FSR2_BIND_UAV_EXPOSURE_MIP_5, r32f"),
        ("binding = FSR2_BIND_UAV_DILATED_REACTIVE_MASKS, rg8",
         "binding = FSR2_BIND_UAV_DILATED_REACTIVE_MASKS, rgba8"),
    ):
        replace_exact(callbacks, old, new)

    # Both Lanczos permutations share this count with signed GLSL loop indices.
    replace_exact(
        upsample_header,
        "FFXM_STATIC const FfxUInt32 iLanczos2SampleCount = 16;",
        "FFXM_STATIC const FfxInt32 iLanczos2SampleCount = 16;",
    )

    replace_exact(
        upsample_header,
        "FfxFloat32x2 fSrcSampleOffsetBiased = fSrcSampleOffset * fKernelWeight.xx;",
        "FfxFloat32x2 fSrcSampleOffsetBiased = fSrcSampleOffset * FfxFloat32x2(fKernelWeight);",
    )
    replace_exact(
        upsample_header,
        "FFXM_MIN16_F2 fSrcSampleOffsetBiased = fSrcSampleOffset * fKernelWeight.xx;",
        "FFXM_MIN16_F2 fSrcSampleOffsetBiased = fSrcSampleOffset * FFXM_MIN16_F2(fKernelWeight);",
    )

    # GLSL ES 3.20 does not support C-style aggregate initialization for structs.
    # Preserve the two LockState defaults explicitly using the declared field names.
    replace_exact(
        reproject_header,
        "LockState state = { FFXM_FALSE, FFXM_FALSE };",
        "LockState state;\n"
        "    state.NewLock = FFXM_FALSE;\n"
        "    state.WasLockedPrevFrame = FFXM_FALSE;",
        expected=2,
    )
    # GLSL ES conditional expressions require both branches to have the same scalar type.
    # The lock intensity is float, so its zero fallback must be a float literal.
    replace_exact(
        reproject_header,
        "FfxFloat32 fInPlaceLockLifetime = state.NewLock ? fNewLockIntensity : 0;",
        "FfxFloat32 fInPlaceLockLifetime = state.NewLock ? fNewLockIntensity : 0.0f;",
    )
    # DisplaySize() is an integer vector in the upstream API; velocity is float.
    # Convert dimensions before multiplying in the temporal accumulation pass.
    replace_exact(
        accumulate_header,
        "return length(fMotionVector * DisplaySize());",
        "return length(fMotionVector * FfxFloat32x2(DisplaySize()));",
    )
    replace_exact(
        accumulate_header,
        "LockState lockState = { FFXM_FALSE , FFXM_FALSE };",
        "LockState lockState;\n"
        "    lockState.NewLock = FFXM_FALSE;\n"
        "    lockState.WasLockedPrevFrame = FFXM_FALSE;",
    )
    replace_exact(
        accumulate_header,
        "FfxFloat32x2 fLockStatus32 = {fLockStatus.x, fLockStatus.y};",
        "FfxFloat32x2 fLockStatus32 = FfxFloat32x2(fLockStatus.x, fLockStatus.y);",
    )
    # GLSL ES 3.20 forbids scalar swizzles such as scalar.xxx. Expand
    # the scalar epsilon explicitly to a float3 in the temporal accumulation pass.
    replace_exact(
        accumulate_header,
        "fAccumulation = ffxMax(FSR2_EPSILON.xxx, fAccumulation + fUpsampledColorAndWeight.www);",
        "fAccumulation = ffxMax(FfxFloat32x3(FSR2_EPSILON), fAccumulation + fUpsampledColorAndWeight.www);",
    )
    replace_exact(
        accumulate_header,
        "FfxFloat32x3 fHistoryContribution = ffxMax(fLumaInstabilityFactor, fLockContributionThisFrame).xxx;",
        "FfxFloat32x3 fHistoryContribution = FfxFloat32x3(ffxMax(fLumaInstabilityFactor, fLockContributionThisFrame));",
    )
    replace_exact(
        accumulate_header,
        "return fBaseAccumulation.xxx;",
        "return FfxFloat32x3(fBaseAccumulation);",
    )
    # GLSL ES does not implicitly compare a float with an integer literal.
    replace_exact(
        accumulate_header,
        "fCurrentFrameLumaHistory[N_MINUS_4] != 0",
        "fCurrentFrameLumaHistory[N_MINUS_4] != 0.0f",
    )
    # InitParams combines integer pixel coordinates with floating UV offsets.
    replace_exact(
        accumulate_header,
        "FfxFloat32x2 fHrUv = (iPxHrPos + 0.5f) / DisplaySize();",
        "FfxFloat32x2 fHrUv = (FfxFloat32x2(iPxHrPos) + FfxFloat32x2(0.5f)) / FfxFloat32x2(DisplaySize());",
    )
    replace_exact(
        accumulate_header,
        "FfxFloat32x2 fLrUvJittered = fHrUv + Jitter() / RenderSize();",
        "FfxFloat32x2 fLrUvJittered = fHrUv + Jitter() / FfxFloat32x2(RenderSize());",
    )

    # RenderSize() is an integer vector in the pinned FSR2 source. GLES
    # rejects integer-vector / float-scalar arithmetic, so convert before
    # dividing and retain the integer mip dimensions afterward.
    mip_size_old = "FfxInt32x2 iMipRenderSize = FfxInt32x2(RenderSize() / fDiv);"
    mip_size_new = "FfxInt32x2 iMipRenderSize = FfxInt32x2(FfxFloat32x2(RenderSize()) / fDiv);"
    mip_size_old_count = 0
    mip_size_new_count = 0
    for header in (root / "include/gpu/fsr2").glob("*.h"):
        header_source = header.read_text(encoding="utf-8")
        old_count = header_source.count(mip_size_old)
        new_count = header_source.count(mip_size_new)
        mip_size_old_count += old_count
        mip_size_new_count += new_count
        if old_count:
            header.write_text(header_source.replace(mip_size_old, mip_size_new), encoding="utf-8")
    if mip_size_old_count not in (0, 1) or (mip_size_old_count == 0 and mip_size_new_count != 1):
        raise RuntimeError(
            "Expected exactly one FSR2 mip render-size division; "
            f"found old={mip_size_old_count}, new={mip_size_new_count}"
        )

    sample_source = fsr2_sample.read_text(encoding="utf-8")
    for sample_type in ("FfxFloat32x4", "FFXM_MIN16_F4"):
        deringing_marker = f"const {sample_type} fDeringingSamples[4] = {{"
        while deringing_marker in sample_source:
            marker_start = sample_source.index(deringing_marker)
            declaration_start = sample_source.rfind("\n", 0, marker_start) + 1
            declaration_indent = sample_source[declaration_start:marker_start]
            declaration_end = sample_source.find("};", marker_start)
            if declaration_end < 0:
                raise RuntimeError(f"{fsr2_sample}: unterminated deringing array initializer")
            declaration_end += 2
            deringing_replacement = (
                declaration_indent + f"{sample_type} fDeringingSamples[4];\n"
                + declaration_indent + "fDeringingSamples[0] = Samples.fColor11;\n"
                + declaration_indent + "fDeringingSamples[1] = Samples.fColor21;\n"
                + declaration_indent + "fDeringingSamples[2] = Samples.fColor12;\n"
                + declaration_indent + "fDeringingSamples[3] = Samples.fColor22;"
            )
            if declaration_end < len(sample_source) and sample_source[declaration_end] == "\n":
                declaration_end += 1
            sample_source = (
                sample_source[:declaration_start]
                + deringing_replacement
                + sample_source[declaration_end:]
            )
    if "fDeringingSamples[4] = {" in sample_source:
        raise RuntimeError(f"{fsr2_sample}: unsupported deringing array initializer remains")
    fsr2_sample.write_text(sample_source, encoding="utf-8")
    replace_exact(
        fsr2_depth_clip,
        "const FfxFloat32x3 fCenter = GetViewSpacePosition(FfxInt32x2(RenderSize() * 0.5f), RenderSize(), fPlaneDepth);",
        "const FfxFloat32x3 fCenter = GetViewSpacePosition(FfxInt32x2(FfxFloat32x2(RenderSize()) * 0.5f), RenderSize(), fPlaneDepth);",
    )
    replace_exact(
        fsr2_depth_clip,
        "return (fWeightSum > 0) ? ffxSaturate(1.0f - fDepth / fWeightSum) : 0.0f;",
        "return (fWeightSum > 0.0f) ? ffxSaturate(1.0f - fDepth / fWeightSum) : 0.0f;",
    )
    replace_exact(
        fsr2_depth_clip,
        "FfxFloat32 fNucleusVelocityLr = length(fMotionVectorNucleus * RenderSize());",
        "FfxFloat32 fNucleusVelocityLr = length(fMotionVectorNucleus * FfxFloat32x2(RenderSize()));",
    )
    replace_exact(
        fsr2_depth_clip,
        "FfxFloat32x2 fUv = FfxFloat32x2(iPxPos + 0.5f) / RenderSize();",
        "FfxFloat32x2 fUv = (FfxFloat32x2(iPxPos) + FfxFloat32x2(0.5f)) / FfxFloat32x2(RenderSize());",
    )
    replace_exact(
        fsr2_depth_clip,
        "float fPxDistance = length(fMotionVector * DisplaySize());",
        "float fPxDistance = length(fMotionVector * FfxFloat32x2(DisplaySize()));",
    )
    replace_exact(
        fsr2_depth_clip,
        "return fPxDistance > 1.0f ? ffxLerp(0.0f, 1.0f - ffxSaturate(length(fPrevMotionVector) / length(fMotionVector)), ffxSaturate(ffxPow(fPxDistance / 20.0f, 3.0f))) : 0;",
        "return fPxDistance > 1.0f ? ffxLerp(0.0f, 1.0f - ffxSaturate(length(fPrevMotionVector) / length(fMotionVector)), ffxSaturate(ffxPow(fPxDistance / 20.0f, 3.0f))) : 0.0f;",
    )
    replace_exact(
        fsr2_common,
        "return m != 0 ? ffxMin(v0, v1) / m : 0;",
        "return m != 0.0f ? ffxMin(v0, v1) / m : 0.0f;",
    )
    replace_exact(
        fsr2_common,
        "return fRgb / (ffxMax(ffxMax(0.f, fRgb.r), ffxMax(fRgb.g, fRgb.b)) + 1.f).xxx;",
        "return fRgb / FfxFloat32x3(ffxMax(ffxMax(0.f, fRgb.r), ffxMax(fRgb.g, fRgb.b)) + 1.f);",
    )
    replace_exact(
        fsr2_common,
        "return fRgb / ffxMax(FSR2_TONEMAP_EPSILON, 1.f - ffxMax(fRgb.r, ffxMax(fRgb.g, fRgb.b))).xxx;",
        "return fRgb / FfxFloat32x3(ffxMax(FSR2_TONEMAP_EPSILON, 1.f - ffxMax(fRgb.r, ffxMax(fRgb.g, fRgb.b))));",
    )
    replace_exact(
        fsr2_common,
        "return fRgb / (ffxMax(ffxMax(FFXM_MIN16_F(0.f), fRgb.r), ffxMax(fRgb.g, fRgb.b)) + FFXM_MIN16_F(1.f)).xxx;",
        "return fRgb / FFXM_MIN16_F3(ffxMax(ffxMax(FFXM_MIN16_F(0.f), fRgb.r), ffxMax(fRgb.g, fRgb.b)) + FFXM_MIN16_F(1.f));",
    )
    replace_exact(
        fsr2_common,
        "return fRgb / ffxMax(FFXM_MIN16_F(FSR2_TONEMAP_EPSILON), FFXM_MIN16_F(1.f) - ffxMax(fRgb.r, ffxMax(fRgb.g, fRgb.b))).xxx;",
        "return fRgb / FFXM_MIN16_F3(ffxMax(FFXM_MIN16_F(FSR2_TONEMAP_EPSILON), FFXM_MIN16_F(1.f) - ffxMax(fRgb.r, ffxMax(fRgb.g, fRgb.b))));",
    )
    replace_exact(
        fsr2_common,
        "const FfxFloat32x2 fSampleLocation = fUv * iTextureSize;",
        "const FfxFloat32x2 fSampleLocation = fUv * FfxFloat32x2(iTextureSize);",
    )
    replace_exact(
        fsr2_common,
        "return 1 / Lmax;",
        "return 1.0f / Lmax;",
    )
    replace_exact(
        fsr2_common,
        "FfxFloat32x2 fLrPosInHr = (fSrcJitteredPos / RenderSize()) * DisplaySize();",
        "FfxFloat32x2 fLrPosInHr = (fSrcJitteredPos / FfxFloat32x2(RenderSize())) * FfxFloat32x2(DisplaySize());",
    )
    replace_exact(
        fsr2_common,
        "FfxFloat32x2 fPxSample = (fUv * iSize) - FfxFloat32x2(0.5f, 0.5f);",
        "FfxFloat32x2 fPxSample = (fUv * FfxFloat32x2(iSize)) - FfxFloat32x2(0.5f, 0.5f);",
    )
    replace_exact(
        fsr2_common,
        "data.fWeights[0] = (1 - fPxFrac.x) * (1 - fPxFrac.y);",
        "data.fWeights[0] = (1.0f - fPxFrac.x) * (1.0f - fPxFrac.y);",
    )
    replace_exact(
        fsr2_common,
        "data.fWeights[1] = (fPxFrac.x) * (1 - fPxFrac.y);",
        "data.fWeights[1] = (fPxFrac.x) * (1.0f - fPxFrac.y);",
    )
    replace_exact(
        fsr2_common,
        "data.fWeights[2] = (1 - fPxFrac.x) * (fPxFrac.y);",
        "data.fWeights[2] = (1.0f - fPxFrac.x) * (fPxFrac.y);",
    )
    replace_exact(
        luma_header,
        "FfxFloat32x2 fUv = (tex + 0.5f + Jitter()) / RenderSize();",
        "FfxFloat32x2 fUv = (tex + 0.5f + Jitter()) / FfxFloat32x2(RenderSize());",
    )
    replace_exact(
        luma_header,
        "index == LumaMipLevelToUse()",
        "index == FfxUInt32(LumaMipLevelToUse())",
        expected=2,
    )
    replace_exact(luma_header, "index == 5", "index == 5u", expected=2)
    replace_exact(luma_header, "MipCount() - 1", "MipCount() - 1u", expected=2)
    replace_exact(
        luma_header,
        "(1 - exp(-DeltaTime() * rate))",
        "(1.0f - exp(-DeltaTime() * rate))",
        expected=2,
    )
    replace_exact(
        spd_header,
        "if (localInvocationIndex == 0)",
        "if (localInvocationIndex == 0u)",
    )
    replace_exact(
        spd_header,
        "(numWorkGroups - 1)",
        "(numWorkGroups - 1u)",
    )
    patched_multipliers = patch_unsigned_workgroup_vector_multipliers(spd_header)
    patched_arithmetic = patch_unsigned_spd_arithmetic(spd_header)
    print(f"Normalized {patched_multipliers} SPD uint-vector multiplier literal(s)")
    print(f"Normalized {patched_arithmetic} SPD uint arithmetic operand(s)")
    # The SPD source-load helper takes uvec2 coordinates; its two downsample
    # variants accidentally declare the temporary as ivec2 before calling it.
    spd_source = spd_header.read_text(encoding="utf-8")
    spd_source, tex_declarations = re.subn(
        r"FfxInt32x2(\s+tex\s*=\s*)FfxInt32x2\(",
        r"FfxUInt32x2\1FfxUInt32x2(",
        spd_source,
    )
    spd_source, tex_assignments = re.subn(
        r"(\btex\s*=\s*)FfxInt32x2\(",
        r"\1FfxUInt32x2(",
        spd_source,
    )
    if tex_declarations == 6 and tex_assignments == 18:
        spd_header.write_text(spd_source, encoding="utf-8")
    elif tex_declarations == 0 and tex_assignments == 0:
        already_patched = (
            len(re.findall(r"FfxUInt32x2\s+tex\s*=\s*FfxUInt32x2\(", spd_source)) == 6
            and len(re.findall(r"\btex\s*=\s*FfxUInt32x2\(", spd_source)) == 24
        )
        if not already_patched:
            raise RuntimeError(
                f"{spd_header}: expected six unsigned tex declarations and 24 assignments"
            )
    else:
        raise RuntimeError(
            f"{spd_header}: expected 6 tex declarations and 18 assignments; "
            f"found declarations={tex_declarations}, assignments={tex_assignments}"
        )
    spd_source = spd_header.read_text(encoding="utf-8")
    spd_source, unsigned_comparisons = re.subn(
        r"(\b(?:mip|localInvocationIndex)\s*(?:==|!=|<=|>=|<|>)\s*)(\d+)(?![A-Za-z0-9_.])",
        lambda match: match.group(1) + match.group(2) + "u",
        spd_source,
    )
    if unsigned_comparisons == 20:
        spd_source = spd_source.replace(
            "for (FfxUInt32 i = 0; i < 4; i++)",
            "for (FfxUInt32 i = 0u; i < 4u; i++)",
        )
    elif unsigned_comparisons == 0:
        if len(re.findall(
            r"\b(?:mip|localInvocationIndex)\s*(?:==|!=|<=|>=|<|>)\s*\d+u(?![A-Za-z0-9_.])",
            spd_source,
        )) != 21:
            raise RuntimeError(f"{spd_header}: unsigned SPD comparisons were not fully normalized")
    else:
        raise RuntimeError(
            f"{spd_header}: expected 20 remaining unsigned SPD comparisons; found {unsigned_comparisons}"
        )
    spd_source, mips_comparisons = re.subn(
        r"(\bmips\s*(?:<=|<)\s*)(\d+)(?![A-Za-z0-9_.])",
        lambda match: match.group(1) + match.group(2) + "u",
        spd_source,
    )
    if mips_comparisons == 0:
        if len(re.findall(
            r"\bmips\s*(?:<=|<)\s*\d+u(?![A-Za-z0-9_.])",
            spd_source,
        )) != 6:
            raise RuntimeError(f"{spd_header}: unsigned SPD mip-count comparisons were not normalized")
    elif mips_comparisons != 6:
        raise RuntimeError(
            f"{spd_header}: expected six unsigned mip-count comparisons; found {mips_comparisons}"
        )
    spd_source, modulo_comparisons = re.subn(
        r"(\blocalInvocationIndex\s*%\s*\d+u?\s*\)?\s*==\s*)(\d+)(?![A-Za-z0-9_.])",
        lambda match: match.group(1) + match.group(2) + "u",
        spd_source,
    )
    if modulo_comparisons == 0:
        if len(re.findall(
            r"\blocalInvocationIndex\s*%\s*\d+u\s*\)?\s*==\s*\d+u(?![A-Za-z0-9_.])",
            spd_source,
        )) != 10:
            raise RuntimeError(f"{spd_header}: SPD modulo comparisons were not normalized")
    elif modulo_comparisons != 10:
        raise RuntimeError(
            f"{spd_header}: expected 10 unsigned SPD modulo comparisons; found {modulo_comparisons}"
        )
    spd_header.write_text(spd_source, encoding="utf-8")

    # The entire source-coordinate expression must stay uvec2; converting only
    # the temporary declaration leaves an ivec2 operand in the vector addition.
    spd_source = spd_header.read_text(encoding="utf-8")
    spd_lines = []
    for line in spd_source.splitlines(keepends=True):
        if re.search(r"\b(?:FfxUInt32x2\s+tex|tex\s*=)", line):
            line = line.replace("FfxInt32x2", "FfxUInt32x2")
        spd_lines.append(line)
    spd_source = "".join(spd_lines)
    # SpdStore's mip parameter is uint; the upstream literal mip indices are
    # signed integer tokens and fail strict GLES overload resolution.
    spd_source, store_mips = re.subn(
        r"(SpdStoreH?\(.*?,\s*)(\d+)(\s*,\s*slice\s*\))",
        lambda match: match.group(1) + match.group(2) + "u" + match.group(3),
        spd_source,
    )
    if store_mips not in (0, 36):
        raise RuntimeError(
            f"{spd_header}: expected 36 literal SpdStore/SpdStoreH mip arguments; found {store_mips}"
        )
    if store_mips == 0 and len(re.findall(
        r"SpdStoreH?\(.*?,\s*\d+u\s*,\s*slice\s*\)", spd_source
    )) != 36:
        raise RuntimeError(f"{spd_header}: SpdStore mip literal normalization is incomplete")
    spd_source, intermediate_args = re.subn(
        r"((?:SpdStoreIntermediateH?|SpdLoadIntermediateH?)\([^,\n]*,\s*)(\d+)(\s*(?:,|\)))",
        lambda match: match.group(1) + match.group(2) + "u" + match.group(3),
        spd_source,
    )
    if intermediate_args == 0:
        already_normalized = len(re.findall(
            r"(?:SpdStoreIntermediateH?|SpdLoadIntermediateH?)\([^,\n]*,\s*\d+u\s*(?:,|\))",
            spd_source,
        ))
        if already_normalized != 6:
            raise RuntimeError(f"{spd_header}: intermediate uint arguments are incomplete")
    elif intermediate_args != 6:
        raise RuntimeError(
            f"{spd_header}: expected six literal intermediate uint arguments; found {intermediate_args}"
        )
    spd_source, base_mip_args = re.subn(
        r"(SpdDownsampleNextFourH?\(.*?,\s*)(\d+)(\s*,\s*mips\s*,\s*slice\s*\))",
        lambda match: match.group(1) + match.group(2) + "u" + match.group(3),
        spd_source,
    )
    if base_mip_args == 0:
        if len(re.findall(
            r"SpdDownsampleNextFourH?\(.*?,\s*\d+u\s*,\s*mips\s*,\s*slice\s*\)",
            spd_source,
        )) != 4:
            raise RuntimeError(f"{spd_header}: SPD base mip call arguments were not normalized")
    elif base_mip_args != 4:
        raise RuntimeError(
            f"{spd_header}: expected four unsigned base-mip arguments; found {base_mip_args}"
        )
    spd_header.write_text(spd_source, encoding="utf-8")

    # Match the portable GLES image formats used by the callback shader
    # declarations. RG16F UAVs use RGBA16F storage; scalar R16F/R8 UAVs use
    # R32F; the two-channel reactive mask uses RGBA8 storage.
    fsr2_source = fsr2_cpp.read_text(encoding="utf-8")
    rg8_declaration = (
        "const FfxmSurfaceFormat formatRG8Workaround = isOpenGLES ? "
        "FFXM_SURFACE_FORMAT_R8G8B8A8_UNORM : FFXM_SURFACE_FORMAT_R8G8_UNORM;"
    )
    rg8_declaration_count = fsr2_source.count(rg8_declaration)
    if rg8_declaration_count == 0:
        old_rg16_declaration = (
            "const FfxmSurfaceFormat formatRG16FWorkaround = isOpenGLES ? "
            "FFXM_SURFACE_FORMAT_R16G16B16A16_FLOAT : FFXM_SURFACE_FORMAT_R16G16_FLOAT;"
        )
        if fsr2_source.count(old_rg16_declaration) != 1:
            raise RuntimeError(
                f"{fsr2_cpp}: expected one RG16F workaround declaration before RG8 insertion"
            )
        fsr2_source = fsr2_source.replace(
            old_rg16_declaration,
            old_rg16_declaration + "\\n    " + rg8_declaration,
        )
        fsr2_cpp.write_text(fsr2_source, encoding="utf-8")
    elif rg8_declaration_count != 1:
        raise RuntimeError(
            f"{fsr2_cpp}: expected one RG8 workaround declaration; found {rg8_declaration_count}"
        )
    replace_exact(
        fsr2_cpp,
        "FFXM_SURFACE_FORMAT_R16G16_FLOAT, contextDescription",
        "formatRG16FWorkaround, contextDescription",
        expected=6,
    )
    replace_exact(
        fsr2_cpp,
        "FFXM_SURFACE_FORMAT_R16_FLOAT, contextDescription->maxRenderSize.width",
        "formatR16FWorkaround, contextDescription->maxRenderSize.width",
        expected=1,
    )
    replace_exact(
        fsr2_cpp,
        "FFXM_SURFACE_FORMAT_R8G8_UNORM, contextDescription",
        "formatRG8Workaround, contextDescription",
        expected=2,
    )
    replace_exact(
        fsr2_cpp,
        "FFXM_SURFACE_FORMAT_R8_UNORM, contextDescription->maxRenderSize.width",
        "formatR8Workaround, contextDescription->maxRenderSize.width",
        expected=2,
    )

    fsr2_source = fsr2_cpp.read_text(encoding="utf-8")
    declaration = "const FfxmSurfaceFormat formatAutoExposureWorkaround = isOpenGLES ? "
    declaration_count = fsr2_source.count(declaration)
    if declaration_count == 0:
        old_format = (
            "const FfxmSurfaceFormat formatRG16FWorkaround = isOpenGLES ? "
            "FFXM_SURFACE_FORMAT_R16G16B16A16_FLOAT : FFXM_SURFACE_FORMAT_R16G16_FLOAT;"
        )
        new_format = old_format + (
            "\n    const FfxmSurfaceFormat formatAutoExposureWorkaround = isOpenGLES ? "
            "FFXM_SURFACE_FORMAT_R32_FLOAT : FFXM_SURFACE_FORMAT_R16G16_FLOAT;"
        )
        if fsr2_source.count(old_format) != 1:
            raise RuntimeError(
                f"{fsr2_cpp}: expected one formatRG16FWorkaround declaration "
                f"before inserting auto-exposure format; found {fsr2_source.count(old_format)}"
            )
        fsr2_source = fsr2_source.replace(old_format, new_format)
        fsr2_cpp.write_text(fsr2_source, encoding="utf-8")
    elif declaration_count != 1:
        raise RuntimeError(
            f"{fsr2_cpp}: expected at most one formatAutoExposureWorkaround declaration; "
            f"found {declaration_count}"
        )

    old_resource = "formatRG16FWorkaround, 1, 1, 1, FFXM_RESOURCE_FLAGS_NONE"
    new_resource = "formatAutoExposureWorkaround, (isOpenGLES ? 2u : 1u), 1, 1, FFXM_RESOURCE_FLAGS_NONE"
    old_count = fsr2_source.count(old_resource)
    new_count = fsr2_source.count(new_resource)
    if old_count == 2:
        fsr2_cpp.write_text(fsr2_source.replace(old_resource, new_resource), encoding="utf-8")
    elif old_count == 0 and new_count == 2:
        pass
    else:
        raise RuntimeError(
            f"{fsr2_cpp}: expected 2 auto-exposure resource declarations; "
            f"found old={old_count}, new={new_count}"
        )

    print("Applied Arm FSR2 GLES R32F two-texel auto-exposure workaround")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
