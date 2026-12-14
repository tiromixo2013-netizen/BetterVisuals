# ANGLE shared Vulkan device bridge

## What is implemented

- `AngleVulkanDeviceBridge` queries the EGL device attached to the game's ANGLE display.
- It requires `EGL_EXT_device_query`, `EGL_ANGLE_device_vulkan`, the ANGLE queue-lock entry points, Vulkan 1.1, and a graphics+compute-capable ANGLE queue family.
- It borrows ANGLE's existing `VkInstance`, `VkPhysicalDevice`, `VkDevice`, and `VkQueue`. It never creates or destroys Vulkan devices, queues, instances, or swapchains.
- The game EGL make-current hook performs capability discovery on the game GL thread. If the extension is missing or the ANGLE queue cannot run compute, the bridge remains unavailable and the existing GLES path continues.
- Vulkan queue access is exposed through paired `lockQueue` / `unlockQueue` calls, mapped to ANGLE's queue mutex entry points.

## What is not yet implemented

This is the shared-device access layer, not a completed Arm ASR effect integration. The pinned `arm/accuracy-super-resolution-generic-library` revision currently exposes only `FFXM_EFFECT_FSR2` in its public interface; its standalone Vulkan backend is also disabled by the project's current CMake configuration. No ASR Vulkan pass catalog or runtime dispatch is connected by this change. Do not label FSR2 as Arm ASR.

The current `AngleSharedResourceBridge` remains an AHardwareBuffer/EGLImage GLES bridge. This change does not claim that those EGLImage objects are automatically usable as Vulkan `VkImage` objects; a separately verified external-memory import path and explicit synchronization contract are still required before sharing those image allocations with the borrowed ANGLE device.

## Verification

The source self-check validates the intended query/ownership/fallback wiring only. A successful Android ARM64 build, confirmation that the bundled ANGLE binaries export the required extension, and on-device queue/compute validation are still required.
