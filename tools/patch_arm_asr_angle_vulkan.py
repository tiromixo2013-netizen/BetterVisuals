#!/usr/bin/env python3
"""Apply the ANGLE-owned Vulkan loader adaptation to the pinned Arm ASR submodule.

This is intentionally strict: it only patches the audited upstream revision and
fails closed if upstream source shape changes.
"""
from pathlib import Path
import subprocess
import sys

ROOT = Path("third_party/ArmASR")
EXPECTED = "0501f490bd9946a2e1806b5363d7ab8a9a6a5e0a"
actual = subprocess.check_output(["git", "-C", str(ROOT), "rev-parse", "HEAD"], text=True).strip()
if actual != EXPECTED:
    raise SystemExit(f"Arm ASR revision mismatch: expected {EXPECTED}, got {actual}")

header = ROOT / "include/host/backends/vk/ffxm_vk.h"
source = ROOT / "src/backends/vk/ffxm_vk.cpp"
h = header.read_text()
c = source.read_text()

old = """typedef struct VkDeviceContext {
    VkDevice                vkDevice;           /// The Vulkan device
    VkPhysicalDevice        vkPhysicalDevice;   /// The Vulkan physical device
    PFN_vkGetDeviceProcAddr vkDeviceProcAddr;   /// The device's function address table
} VkDeviceContext;"""
new = """typedef struct VkDeviceContext {
    VkInstance              vkInstance;         /// Borrowed ANGLE Vulkan instance
    VkDevice                vkDevice;           /// Borrowed ANGLE Vulkan device
    VkPhysicalDevice        vkPhysicalDevice;   /// Borrowed ANGLE physical device
    PFN_vkGetInstanceProcAddr vkInstanceProcAddr;/// ANGLE instance function loader
    PFN_vkGetDeviceProcAddr vkDeviceProcAddr;   /// ANGLE device function loader
} VkDeviceContext;"""
if old not in h:
    if "Borrowed ANGLE Vulkan instance" not in h:
        raise SystemExit("Arm VkDeviceContext layout did not match audited upstream source")
else:
    h = h.replace(old, new, 1)

marker = "FfxmDevice ffxmGetDeviceVK(VkDeviceContext* vkDeviceContext)"
if marker not in c:
    raise SystemExit("Could not locate ffxmGetDeviceVK")
if "sAngleGetInstanceProcAddr" not in c:
    # Keep the loader pointers local to this backend translation unit.
    insert = """static PFN_vkGetInstanceProcAddr sAngleGetInstanceProcAddr = nullptr;
static PFN_vkEnumerateDeviceExtensionProperties sAngleEnumerateDeviceExtensionProperties = nullptr;
static PFN_vkGetPhysicalDeviceMemoryProperties sAngleGetPhysicalDeviceMemoryProperties = nullptr;
static PFN_vkGetPhysicalDeviceProperties2 sAngleGetPhysicalDeviceProperties2 = nullptr;
static PFN_vkGetPhysicalDeviceFeatures2 sAngleGetPhysicalDeviceFeatures2 = nullptr;

"""
    c = c.replace(marker, insert + marker, 1)

old = """FfxmDevice ffxmGetDeviceVK(VkDeviceContext* vkDeviceContext)
{
    sVkDeviceContext = *vkDeviceContext;
    return reinterpret_cast<FfxmDevice>(&sVkDeviceContext);
}"""
new = """FfxmDevice ffxmGetDeviceVK(VkDeviceContext* vkDeviceContext)
{
    if (!vkDeviceContext || !vkDeviceContext->vkInstance ||
        !vkDeviceContext->vkInstanceProcAddr || !vkDeviceContext->vkDeviceProcAddr)
        return nullptr;

    sVkDeviceContext = *vkDeviceContext;
    sAngleGetInstanceProcAddr = vkDeviceContext->vkInstanceProcAddr;
    sAngleEnumerateDeviceExtensionProperties =
        reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(
            sAngleGetInstanceProcAddr(vkDeviceContext->vkInstance, "vkEnumerateDeviceExtensionProperties"));
    sAngleGetPhysicalDeviceMemoryProperties =
        reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
            sAngleGetInstanceProcAddr(vkDeviceContext->vkInstance, "vkGetPhysicalDeviceMemoryProperties"));
    sAngleGetPhysicalDeviceProperties2 =
        reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(
            sAngleGetInstanceProcAddr(vkDeviceContext->vkInstance, "vkGetPhysicalDeviceProperties2"));
    sAngleGetPhysicalDeviceFeatures2 =
        reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
            sAngleGetInstanceProcAddr(vkDeviceContext->vkInstance, "vkGetPhysicalDeviceFeatures2"));

    if (!sAngleEnumerateDeviceExtensionProperties ||
        !sAngleGetPhysicalDeviceMemoryProperties ||
        !sAngleGetPhysicalDeviceProperties2 ||
        !sAngleGetPhysicalDeviceFeatures2)
        return nullptr;

    return reinterpret_cast<FfxmDevice>(&sVkDeviceContext);
}"""
if old in c:
    c = c.replace(old, new, 1)
elif "sAngleEnumerateDeviceExtensionProperties =" not in c:
    raise SystemExit("ffxmGetDeviceVK body did not match audited upstream source")

# Scratch sizing runs before an FfxmDevice is supplied. Reserve a bounded extension
# table; the actual count is queried later through ANGLE's instance proc address.
old = """    FfxmUInt32 numExtensions = 0;

    if (physicalDevice)
        vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &numExtensions, nullptr);"""
new = """    (void)physicalDevice;
    constexpr FfxmUInt32 kMaxDeviceExtensions = 256;
    FfxmUInt32 numExtensions = kMaxDeviceExtensions;"""
if old in c:
    c = c.replace(old, new, 1)
elif "kMaxDeviceExtensions = 256" not in c:
    raise SystemExit("Scratch-size extension enumeration block not found")

repls = {
    "vkGetPhysicalDeviceMemoryProperties(physicalDevice, &memProperties);":
    "sAngleGetPhysicalDeviceMemoryProperties(physicalDevice, &memProperties);",
    "vkEnumerateDeviceExtensionProperties(backendContext->physicalDevice, nullptr, &backendContext->numDeviceExtensions, nullptr);":
    "sAngleEnumerateDeviceExtensionProperties(backendContext->physicalDevice, nullptr, &backendContext->numDeviceExtensions, nullptr);",
    "vkEnumerateDeviceExtensionProperties(backendContext->physicalDevice, nullptr, &backendContext->numDeviceExtensions, backendContext->extensionProperties);":
    "sAngleEnumerateDeviceExtensionProperties(backendContext->physicalDevice, nullptr, &backendContext->numDeviceExtensions, backendContext->extensionProperties);",
    "vkGetPhysicalDeviceProperties2(context->physicalDevice, &deviceProperties2);":
    "sAngleGetPhysicalDeviceProperties2(context->physicalDevice, &deviceProperties2);",
    "vkGetPhysicalDeviceFeatures2(context->physicalDevice, &physicalDeviceFeatures2);":
    "sAngleGetPhysicalDeviceFeatures2(context->physicalDevice, &physicalDeviceFeatures2);",
}
for old_call, new_call in repls.items():
    if old_call in c:
        c = c.replace(old_call, new_call)
    elif new_call not in c:
        raise SystemExit(f"Expected Vulkan call not found: {old_call}")

header.write_text(h)
source.write_text(c)

# Build the official Vulkan backend against Android NDK Vulkan headers and
# ANGLE's borrowed dispatch table. Do not link Volk or generate shaders with
# the upstream Windows-only FidelityFX_SC.exe in Android CI; use the pinned
# upstream prebuilt SPIR-V permutation headers instead.
vk_cmake = ROOT / "src/backends/vk/CMakeLists.txt"
vk_shader_cmake = ROOT / "src/backends/vk/CMakeShadersFSR2.txt"
vkcm = vk_cmake.read_text()
old_volk = "target_compile_definitions(Arm_ASR_backend PUBLIC FFXM_VKLOADER_VOLK=1)"
if old_volk in vkcm:
    vkcm = vkcm.replace(old_volk, "# Android uses Vulkan loader headers and ANGLE-provided vkGet*ProcAddr; no Volk.")
elif "FFXM_VKLOADER_VOLK=1" in vkcm:
    raise SystemExit("Unexpected Volk compile-definition layout")

old_shader_block = """set(FFXM_SC_DEPENDENT_TARGET ffxm_backend_hlsl_shaders)
add_custom_target(${FFXM_SC_DEPENDENT_TARGET})

if(${CMAKE_VERSION} VERSION_GREATER_EQUAL "3.20.0")
\tcmake_policy(SET CMP0116 OLD)
endif()

# add pass shaders for all the components
target_compile_definitions(Arm_ASR_backend PRIVATE FFXM_FSR)
include (CMakeShadersFSR2.txt)

add_custom_target(ffxm_shader_permutations_vk DEPENDS ${FFXM_SC_PERMUTATION_OUTPUTS})
add_dependencies(${FFXM_SC_DEPENDENT_TARGET} ffxm_shader_permutations_vk)

# Make sure shader builds are a dependency of the backend
add_dependencies(Arm_ASR_backend ffxm_shader_permutations_vk)
"""
new_shader_block = """# Use the upstream prebuilt Vulkan SPIR-V permutation metadata. This avoids
# invoking FidelityFX_SC.exe on Linux/Android builders and keeps the exact
# shader set tied to the pinned Arm ASR source revision.
target_compile_definitions(Arm_ASR_backend PRIVATE FFXM_FSR)
get_filename_component(FFXM_PASS_SHADER_OUTPUT_PATH ${CMAKE_CURRENT_BINARY_DIR}/../shaders/vk ABSOLUTE)
file(MAKE_DIRECTORY ${FFXM_PASS_SHADER_OUTPUT_PATH})
file(COPY "${FFXM_SRC_BACKENDS_PATH}/shared/blob_accessors/prebuilt_shaders/"
     DESTINATION "${FFXM_PASS_SHADER_OUTPUT_PATH}")
include_directories("${FFXM_SRC_BACKENDS_PATH}/shared/blob_accessors/prebuilt_shaders")
"""
if old_shader_block in vkcm:
    vkcm = vkcm.replace(old_shader_block, new_shader_block, 1)
elif "prebuilt_shaders" not in vkcm:
    raise SystemExit("Could not locate audited Arm ASR Vulkan shader-generation block")

vk_cmake.write_text(vkcm)
print("Applied ANGLE Vulkan loader adaptation and enabled the pinned Arm ASR Vulkan backend with upstream prebuilt SPIR-V permutations.")
