from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
caps = (ROOT / "src/render/ArmAsrGlesCapabilities.cpp").read_text(encoding="utf-8")
header = (ROOT / "src/render/ArmAsrGlesCapabilities.hpp").read_text(encoding="utf-8")
main = (ROOT / "src/main.cpp").read_text(encoding="utf-8")
vk = (ROOT / "src/render/FeatureVulkanRuntime.cpp").read_text(encoding="utf-8")
backend = (ROOT / "src/render/ArmAsrGlesBackend.cpp").read_text(encoding="utf-8")
cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")

required_gles = (
    "GL_EXT_color_buffer_float",
    "GL_EXT_color_buffer_half_float",
    "GL_OES_texture_float_linear",
    "GL_OES_texture_half_float_linear",
    "GL_EXT_shader_explicit_arithmetic_types_float16",
    "GL_EXT_disjoint_timer_query",
    "GL_KHR_texture_compression_astc_ldr",
    "GL_R8UI",
    "GL_R32UI",
    "GL_RGBA16F",
    "GL_RGBA32F",
    "GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS",
    "GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS",
    "GL_MAX_UNIFORM_BLOCK_SIZE",
    "glCheckFramebufferStatus",
    "resolveDrawBuffers()",
    "drawBuffers(static_cast<GLsizei>(attachments.size()), attachments.data())",
    "result.majorVersion < 3",
)
required_vulkan = (
    "vkGetPhysicalDeviceFormatProperties",
    "vkGetPhysicalDeviceImageFormatProperties",
    "VK_FORMAT_R8G8B8A8_UNORM",
    "VK_FORMAT_R16G16B16A16_SFLOAT",
    "VK_FORMAT_R32G32B32A32_SFLOAT",
    "VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT",
    "VK_ANDROID_external_memory_android_hardware_buffer",
    "maxComputeWorkGroupInvocations",
    "maxStorageBufferRange",
)
missing = [f"GLES probe missing: {item}" for item in required_gles if item not in caps]
missing += [f"Vulkan probe missing: {item}" for item in required_vulkan if item not in vk]
for item in ("probeArmAsrGlesCapabilities()", "[ANGLE/GLES] FBO format probes", "[EGL] interop/presentation"):
    if item not in main:
        missing.append(f"Runtime probe is not connected to active game EGL path: {item}")
if "FFXM_REMOVE_ARM_ASR_VK_STANDALONE_BACKEND ON" not in cmake:
    missing.append("Expected explicit Arm ASR backend selection is missing")
if "return arm::FFXM_ERROR_BACKEND_API_ERROR;" not in backend:
    missing.append("GLES ASR must remain fail-closed until its official shader catalog is linked")
if "supportsAsrGles32()" not in header:
    missing.append("GLES ASR capability gate is missing")

if missing:
    print("ARM ASR capability checks failed:")
    for item in missing:
        print(f"  {item}")
    raise SystemExit(1)

print("ARM ASR GLES/Vulkan capability source checks passed (static only; device support requires runtime logs).")
