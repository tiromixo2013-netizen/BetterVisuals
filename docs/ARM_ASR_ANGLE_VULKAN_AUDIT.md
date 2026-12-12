# Arm ASR + ANGLE Vulkan integration audit

Status: integration design / source audit only. This document does not claim that ASR dispatch is implemented.

## Identity and API naming

The pinned dependency is Arm's `accuracy-super-resolution-generic-library` at
`0501f490bd9946a2e1806b5363d7ab8a9a6a5e0a`. Its public effect enum exposes
`FFXM_EFFECT_FSR2` and its component API is `ffxmFsr2Context*`. Arm's
generic library packages its ASR implementation through this FSR2-derived
component/API. Do not rename the public FFXM symbols to a fictional
`FFXM_EFFECT_ASR`; keep the product-facing feature label "Arm ASR" and
identify the implementation/API accurately in code and diagnostics.

## What is present in BetterVisuals

- The Arm dependency is a Git submodule at `third_party/ArmASR`.
- The Android build currently forces
  `FFXM_REMOVE_ARM_ASR_VK_STANDALONE_BACKEND=ON`, adds the Arm API target,
  and links `Arm_ASR_api`.
- `ArmAsrFfxmResourceBridge` maps FFXM resource handles to GLES objects and
  can register a borrowed shared EGLImage-backed GL texture. This is resource
  bookkeeping, not an Arm effect backend and not an ASR dispatch path.
- `AngleVulkanDeviceBridge` discovers borrowed ANGLE Vulkan instance/device/
  physical-device/queue handles and exposes ANGLE queue lock/unlock.
- No code currently calls `ffxmGetInterfaceVK`, `ffxmFsr2ContextCreate`,
  `ffxmFsr2ContextDispatch`, or `ffxmFsr2ContextDestroy` as a working
  in-game execution path.

## Exact blockers before enabling the Vulkan backend

1. **Loader is not yet ANGLE-safe.** The upstream Vulkan backend has a
   non-Volk branch that loads many device entry points through
   `vkDeviceProcAddr`, but still calls Vulkan global/instance-level functions
   directly (for example device-extension enumeration and physical-device
   memory/features/properties queries). It must use function pointers obtained
   from ANGLE's `vkGetInstanceProcAddr` / `vkGetDeviceProcAddr` consistently.
   Merely undefining `FFXM_VKLOADER_VOLK` is insufficient.
2. **Shader build wiring is unresolved.** The pinned upstream tree contains
   pre-generated shader assets, but the Vulkan CMake target still defines
   shader-generation custom commands and a dependency on the FidelityFX
   shader compiler. The Android build must explicitly consume the matching
   pre-generated permutation headers and must not try to execute the Windows
   `FidelityFX_SC.exe` on the Android build host.
3. **Host command submission is missing.** The backend accepts host-provided
   Vulkan command buffers; it does not provide the game's frame command buffer.
   The integration must create a command pool/buffer on ANGLE's borrowed
   device and queue family, record ASR work, and submit on ANGLE's borrowed
   queue while holding ANGLE's queue lock. Submission/fence sequencing must
   preserve ANGLE's frame ordering.
4. **Image interop is missing.** The current GLES shared-resource bridge exposes
   GL texture names, not Vulkan `VkImage` handles. AHardwareBuffer-backed
   resources require explicit `VK_ANDROID_external_memory_android_hardware_buffer`
   import, memory-type/format/usage validation, and explicit synchronization.
   EGLImage sharing alone does not make a GL texture a Vulkan image.
5. **Inputs are not yet valid ASR inputs.** The depth sidecar is a painter-order
   proxy, not scene depth. A motion-vector texture existing does not prove that
   Geometry Dash objects write correct per-pixel motion vectors. The integration
   must not dispatch temporal upscaling with fabricated depth/velocity data.

## Safe implementation order

1. Add an Android-specific, ANGLE-proc-address-only Vulkan loader path to the
   Arm backend; audit every Vulkan call, including physical-device queries.
2. Wire the pinned pre-generated SPIR-V permutation headers into CMake and
   remove the runtime/build-time dependency on the Windows shader compiler for
   Android.
3. Implement a host-owned command pool/buffer/fence scheduler using ANGLE's
   borrowed device, queue family, queue, and queue lock. Never create another
   VkDevice, VkQueue, or swapchain.
4. Implement AHardwareBuffer-to-VkImage import and external synchronization;
   validate format and usage support on the actual ANGLE device.
5. Supply real color, depth, motion vectors, and reactive mask as available;
   keep ASR disabled unless required inputs and synchronization are valid.
6. Build Android64 and run on the Galaxy M14. A successful compile or device
   discovery is not proof of visible upscaling; verify frame output and compare
   native vs ASR image quality/performance on device.

## Safety rule

Until all gates above pass, keep the Android standalone Vulkan backend disabled
and retain the existing GLES path as fallback. Do not report ASR as active merely
because the Arm API library or shader blobs compile.
