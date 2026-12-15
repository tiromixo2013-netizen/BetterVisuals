from __future__ import annotations

import re
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "src"
SHADERS = SRC / "shaders"
RENDER = SRC / "render"
SHADER_PROGRAM = RENDER / "ShaderProgram.cpp"
SOURCE_SUFFIXES = {".cpp", ".hpp"}

# Optional implementations that deliberately use core GLES 3.x APIs.
# The GLES 2 portability rule remains strict for every other source file.
ANDROID_VULKAN_FILES = {
    "src/render/VulkanSwapchain.cpp",
    "src/render/VulkanSwapchain.hpp",
    "src/render/VulkanSwappy.cpp",
    "src/render/VulkanSwappy.hpp",
    "src/render/FeatureVulkanRuntime.cpp",
    "src/render/FeatureVulkanRuntime.hpp",
    "src/render/AngleVulkanDeviceBridge.cpp",
    "src/render/AngleVulkanDeviceBridge.hpp",
    "src/render/ArmAsrVulkanRuntime.cpp",
    "src/render/ArmAsrVulkanRuntime.hpp",
}

ANDROID_EGL_INTEROP_FILES = {
    "src/render/AngleSharedResourceBridge.cpp",
    "src/render/AngleSharedResourceBridge.hpp",
    "src/render/PostProcessPipeline.cpp",
    "src/render/PostProcessPipeline.hpp",
    "src/render/MotionVectorSidecar.cpp",
    "src/render/MotionVectorSidecar.hpp",
    "src/render/DepthProxyRenderer.cpp",
    "src/render/DepthProxyRenderer.hpp",
}

OPTIONAL_GLES3_FILES = {
    # Capability-only probes use sized GLES 3.x formats to test real FBO support.
    "src/render/ArmAsrGlesCapabilities.cpp",
    "src/render/ArmAsrGlesCapabilities.hpp",
    "src/render/ArmAsrGlesFragmentExecutor.cpp",
    "src/render/ArmAsrGlesTransferExecutor.cpp",
    "src/render/ArmAsrGlesImageBinder.hpp",
    "src/render/CpuLowOverheadAtlasInstancedStream.cpp",
    "src/render/QcomMotionEstimator.cpp",
    "src/render/QcomMotionEstimator.hpp",
}

BANNED_GL = {
    "GLEW symbol": re.compile(r"\bGLEW_[A-Z0-9_]+\b"),
    "extension GL entry point": re.compile(r"\bgl[A-Za-z0-9_]+(?:ARB|APPLE|EXT|OES)\b"),
    "extension GL enum": re.compile(r"\bGL_[A-Z0-9_]+_(?:ARB|APPLE|EXT|OES)\b"),
    "separate read/draw framebuffer": re.compile(
        r"\bGL_(?:READ|DRAW)_FRAMEBUFFER(?:_BINDING)?\b"
    ),
    "framebuffer blit": re.compile(r"\bglBlit(?:Named)?Framebuffer\b"),
    "framebuffer copy": re.compile(
        r"\b(?:glCopyTexImage[12]D|glCopyTexSubImage[13]D|"
        r"glCopyTextureSubImage[123]D|glCopyImageSubData)\b"
    ),
    "framebuffer readback": re.compile(
        r"\b(?:glReadn?Pixels|glGetn?(?:Compressed)?TexImage|"
        r"glGet(?:Compressed)?Texture(?:Sub)?Image)\b"
    ),
    "framebuffer fetch": re.compile(
        r"\b(?:GL_[A-Za-z0-9]+_shader_framebuffer_fetch(?:_non_?coherent)?|"
        r"gl_LastFrag(?:Data|ColorARM))\b"
    ),
    "framebuffer sRGB": re.compile(r"\bGL_(?:FRAMEBUFFER_SRGB|SRGB[A-Z0-9_]*)\b"),
    "sized texture format": re.compile(
        r"\bGL_(?:R8|RG8|RGB8|RGBA8|LUMINANCE8|LUMINANCE8_ALPHA8)\b"
    ),
    "texture-level query": re.compile(
        r"\b(?:glGetTexLevelParameter(?:f|i)v|GL_TEXTURE_(?:WIDTH|HEIGHT))\b"
    ),
    "non-GLES2 vertex array": re.compile(
        r"\b(?:gl(?:Bind|Delete|Gen)VertexArrays?|GL_VERTEX_ARRAY_BINDING)\b"
    ),
    "non-GLES2 buffer mapping": re.compile(r"\bgl(?:MapBuffer|UnmapBuffer)\b"),
    "non-GLES2 immutable texture storage": re.compile(r"\bglTexStorage[23]D\b"),
}


def sources_below(directory: Path) -> list[Path]:
    return sorted(
        path for path in directory.rglob("*") if path.suffix in SOURCE_SUFFIXES
    )


def relative(path: Path) -> str:
    return path.relative_to(ROOT).as_posix()


def main() -> int:
    failures: list[str] = []
    source_files = sources_below(SRC)
    shader_files = sources_below(SHADERS)
    renderer_files = sources_below(RENDER)

    for path in shader_files:
        for line_number, line in enumerate(
            path.read_text(encoding="utf-8").splitlines(), 1
        ):
            if "#version" in line:
                failures.append(
                    f"{relative(path)}:{line_number}: embedded shader #version directive"
                )

    shader_program = SHADER_PROGRAM.read_text(encoding="utf-8")
    required_prelude = (
        '"#version 100\\n"',
        '"precision highp float;\\n"',
        '"precision highp int;\\n"',
        '"#version 120\\n"',
        "#ifdef GEODE_IS_MOBILE",
    )
    for required in required_prelude:
        if required not in shader_program:
            failures.append(
                f"{relative(SHADER_PROGRAM)}: missing centralized prelude {required}"
            )
    if shader_program.count('"#version 100\\n"') != 1 or shader_program.count('"#version 120\\n"') != 1 or "starts_with(\"#version\")" not in shader_program:
        failures.append(
            f"{relative(SHADER_PROGRAM)}: expected exactly two shader preludes"
        )

    sgsr2 = (RENDER / "Sgsr2Renderer.cpp").read_text(encoding="utf-8")
    required_sgsr2_contracts = (
        "params.scaleRatio[0] = static_cast<float>(ow) / rw;",
        "params.scaleRatio[1] = std::min(20.f, std::pow((static_cast<float>(ow) / rw) * (static_cast<float>(oh) / rh), 3.f));",
        "params.renderSizeRcp[0] = 1.f / rw;",
        "params.renderSizeRcp[1] = 1.f / rh;",
    )
    for required in required_sgsr2_contracts:
        if required not in sgsr2:
            failures.append(
                f"{relative(RENDER / 'Sgsr2Renderer.cpp')}: missing SGSR2 dimension contract {required}"
            )

    arm_asr = (RENDER / "ArmAsrInputAdapter.cpp").read_text(encoding="utf-8")
    required_asr_contracts = (
        "GL_R32F",
        "GL_RG16F",
        "-0.5 * u_renderSize.x * source.x",
        "0.5 * u_renderSize.y * source.y",
    )
    for required in required_asr_contracts:
        if required not in arm_asr:
            failures.append(
                f"{relative(RENDER / 'ArmAsrInputAdapter.cpp')}: missing Arm ASR input contract {required}"
            )

    for path in source_files:
        text = path.read_text(encoding="utf-8")
        rel = relative(path)
        for label, pattern in BANNED_GL.items():
            for match in pattern.finditer(text):
                if (rel in OPTIONAL_GLES3_FILES and label in {
                    "separate read/draw framebuffer",
                    "framebuffer blit",
                    "sized texture format",
                    "non-GLES2 vertex array",
                }) or (rel in ANDROID_EGL_INTEROP_FILES and label == "extension GL entry point"):
                    continue
                line_number = text.count("\\n", 0, match.start()) + 1
                failures.append(
                    f"{rel}:{line_number}: banned {label}: {match.group(0)}"
                )

    render_and_shader_files = renderer_files + shader_files
    for path in render_and_shader_files:
        text = path.read_text(encoding="utf-8")
        platform_macros = re.finditer(r"\bGEODE_IS_[A-Z0-9_]+\b", text)
        for match in platform_macros:
            allowed = (
                path == SHADER_PROGRAM and match.group(0) == "GEODE_IS_MOBILE"
            ) or (
                path in {RENDER / "NISRenderer.cpp", RENDER / "UerSpdRenderer.cpp"} | {ROOT / p for p in ANDROID_VULKAN_FILES} | {ROOT / p for p in ANDROID_EGL_INTEROP_FILES}
                and match.group(0) in {"GEODE_IS_ANDROID", "GEODE_IS_ANDROID64"}
            )
            if not allowed:
                line_number = text.count("\n", 0, match.start()) + 1
                failures.append(
                    f"{relative(path)}:{line_number}: renderer platform branch: {match.group(0)}"
                )

    if failures:
        print("Portability check failed:")
        for failure in failures:
            print(f"  {failure}")
        return 1

    print(f"Portability check passed ({len(source_files)} source files checked).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
