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
    const char* const* vkEnabledDeviceExtensions;/// ANGLE-enabled device extensions
    const VkPhysicalDeviceFeatures2* vkEnabledFeatures;/// ANGLE-enabled feature chain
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
static PFN_vkCmdSetViewport sAngleCmdSetViewport = nullptr;
static PFN_vkCmdSetScissor sAngleCmdSetScissor = nullptr;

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

    sAngleCmdSetViewport = reinterpret_cast<PFN_vkCmdSetViewport>(
        vkDeviceContext->vkDeviceProcAddr(vkDeviceContext->vkDevice, "vkCmdSetViewport"));
    sAngleCmdSetScissor = reinterpret_cast<PFN_vkCmdSetScissor>(
        vkDeviceContext->vkDeviceProcAddr(vkDeviceContext->vkDevice, "vkCmdSetScissor"));

    if (!vkDeviceContext->vkEnabledDeviceExtensions || !vkDeviceContext->vkEnabledFeatures ||
        !sAngleEnumerateDeviceExtensionProperties ||
        !sAngleGetPhysicalDeviceMemoryProperties ||
        !sAngleGetPhysicalDeviceProperties2 ||
        !sAngleGetPhysicalDeviceFeatures2 ||
        !sAngleCmdSetViewport || !sAngleCmdSetScissor)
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

# Vulkan prototypes are disabled in the Geode Android build. Resolve the two
# graphics commands through the borrowed ANGLE device dispatch table instead
# of relying on global loader symbols.
old_fallback = """        // if vkGetDeviceProcAddr is NULL, use the one from the vulkan header
        if (vkDeviceContext->vkDeviceProcAddr == NULL)
            vkDeviceContext->vkDeviceProcAddr = vkGetDeviceProcAddr;"""
if old_fallback not in c:
    raise SystemExit("Could not find Arm ASR global Vulkan loader fallback")
c = c.replace(old_fallback, "", 1)

old_viewport = "    vkCmdSetViewport(vkCommandBuffer, 0, 1, &viewport);"
new_viewport = "    sAngleCmdSetViewport(vkCommandBuffer, 0, 1, &viewport);"
if old_viewport in c:
    c = c.replace(old_viewport, new_viewport, 1)
elif new_viewport not in c:
    raise SystemExit("Could not find vkCmdSetViewport call")
old_scissor = "    vkCmdSetScissor(vkCommandBuffer, 0, 1, &scissor);"
new_scissor = "    sAngleCmdSetScissor(vkCommandBuffer, 0, 1, &scissor);"
if old_scissor in c:
    c = c.replace(old_scissor, new_scissor, 1)
elif new_scissor not in c:
    raise SystemExit("Could not find vkCmdSetScissor call")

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

# Replace physical-device extension enumeration with the enabled extension list
# supplied by ANGLE. The scratch allocation reserves 256 entries above.
old_enabled_enum = """sAngleEnumerateDeviceExtensionProperties(backendContext->physicalDevice, nullptr, &backendContext->numDeviceExtensions, nullptr);
        sAngleEnumerateDeviceExtensionProperties(backendContext->physicalDevice, nullptr, &backendContext->numDeviceExtensions, backendContext->extensionProperties);"""
new_enabled_enum = """backendContext->numDeviceExtensions = 0;
        if (!vkDeviceContext->vkEnabledDeviceExtensions)
            return FFXM_ERROR_BACKEND_API_ERROR;
        for (const char* const* extension = vkDeviceContext->vkEnabledDeviceExtensions;
             *extension; ++extension) {
            if (backendContext->numDeviceExtensions >= 256)
                return FFXM_ERROR_OUT_OF_RANGE;
            auto& property = backendContext->extensionProperties[backendContext->numDeviceExtensions++];
            strncpy(property.extensionName, *extension, VK_MAX_EXTENSION_NAME_SIZE - 1);
            property.extensionName[VK_MAX_EXTENSION_NAME_SIZE - 1] = '\\0';
            property.specVersion = 1;
        }"""
if old_enabled_enum not in c:
    raise SystemExit("Could not find patched extension enumeration block")
c = c.replace(old_enabled_enum, new_enabled_enum, 1)

old_fp16 = """            // check for fp16 support
            VkPhysicalDeviceShaderFloat16Int8Features shaderFloat18Int8Features = {};
            shaderFloat18Int8Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES;

            VkPhysicalDeviceFeatures2 physicalDeviceFeatures2 = {};
            physicalDeviceFeatures2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
            physicalDeviceFeatures2.pNext = &shaderFloat18Int8Features;

            sAngleGetPhysicalDeviceFeatures2(context->physicalDevice, &physicalDeviceFeatures2);

            deviceCapabilities->fp16Supported = (bool)shaderFloat18Int8Features.shaderFloat16;"""
new_fp16 = """            // Read the feature chain ANGLE actually enabled on its VkDevice.
            deviceCapabilities->fp16Supported = false;
            if (sVkDeviceContext.vkEnabledFeatures) {
                auto feature = reinterpret_cast<const VkBaseInStructure*>(
                    sVkDeviceContext.vkEnabledFeatures->pNext);
                while (feature) {
                    if (feature->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES) {
                        auto const* fp16 = reinterpret_cast<const VkPhysicalDeviceShaderFloat16Int8Features*>(feature);
                        deviceCapabilities->fp16Supported = fp16->shaderFloat16 == VK_TRUE;
                        break;
                    }
                    feature = feature->pNext;
                }
            }"""
if old_fp16 not in c:
    raise SystemExit("Could not find patched FP16 capability query")
c = c.replace(old_fp16, new_fp16, 1)

old_rt = """            VkPhysicalDeviceAccelerationStructureFeaturesKHR accelerationStructureFeatures = {};
            accelerationStructureFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;

            VkPhysicalDeviceFeatures2 physicalDeviceFeatures2 = {};
            physicalDeviceFeatures2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
            physicalDeviceFeatures2.pNext = &accelerationStructureFeatures;

            sAngleGetPhysicalDeviceFeatures2(context->physicalDevice, &physicalDeviceFeatures2);

            deviceCapabilities->raytracingSupported = (bool)accelerationStructureFeatures.accelerationStructure;"""
new_rt = """            deviceCapabilities->raytracingSupported = false;
            if (sVkDeviceContext.vkEnabledFeatures) {
                auto feature = reinterpret_cast<const VkBaseInStructure*>(
                    sVkDeviceContext.vkEnabledFeatures->pNext);
                while (feature) {
                    if (feature->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR) {
                        auto const* acceleration = reinterpret_cast<const VkPhysicalDeviceAccelerationStructureFeaturesKHR*>(feature);
                        deviceCapabilities->raytracingSupported = acceleration->accelerationStructure == VK_TRUE;
                        break;
                    }
                    feature = feature->pNext;
                }
            }"""
if old_rt not in c:
    raise SystemExit("Could not find patched raytracing capability query")
c = c.replace(old_rt, new_rt, 1)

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
