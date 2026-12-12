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
        return FFXM_NULL_DEVICE;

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
        return FFXM_NULL_DEVICE;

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
print("Applied ANGLE Vulkan instance-loader adaptation to pinned Arm ASR source.")
