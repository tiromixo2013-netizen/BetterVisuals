# BetterVisuals Vulkan Rebuild

## Goal

Rebuild the Android rendering path of BetterVisuals 2.4.5 around native Vulkan 1.1. Keep the existing Geode UI/settings and port the rendering techniques behind a backend boundary. Do not treat ANGLE's GLES-to-Vulkan translation as a native Vulkan implementation.

## Baseline

- Verified source baseline: `mod.json` reports version `2.4.5` on `rebuild/vulkan-angle-sgsr2-arm-asr` (SGSR2 source is present in this exact baseline).
- Preserve the SGSR2 experiment, including its depth sidecar, motion conversion, and ping-pong history as source material; it is not considered production-ready until its Vulkan resources, descriptors, synchronization, and shaders are implemented and validated.
- Preserve the existing feature inventory (render scale, Nearest/Bilinear, FSR1, SGSR1, MWSR, AA, CAS, and optional post-processing) and port each renderer to Vulkan incrementally.
- Keep frame generation and frame pacing isolated from the upscaler backend so they can be tested independently.

## Runtime integration boundary

Falkana v1.0.3 is the proven Android ANGLE/Vulkan bootstrap reference on Geometry Dash 2.2081 / Geode 5.11.2. Reuse only the validated concepts and narrowly scoped runtime integration that BetterVisuals actually needs: runtime library discovery, EGL/GL dispatch diagnostics, lifecycle-safe initialization, and fail-closed fallback behavior. Do not copy Falkana's Geode touch/pause hooks or its whole Cocos GOT patcher into BetterVisuals. ANGLE is a compatibility route for existing GLES calls; it is not the target backend for this rebuild.

The native Vulkan backend must create/use Vulkan instance/device/queues, image and buffer resources, descriptor sets, pipelines, command buffers, barriers, fences/semaphores, and swapchain/intermediate-image integration through a separate renderer interface. Never mix ANGLE-owned EGL/GL handles with native Vulkan objects.

## Arm ASR

Use Arm's Generic Library implementation, not the Unreal-only plugin wrapper. Prefer its supplied Vulkan backend (`ffxm_vk.h` / `ffxmGetInterfaceVK`) and integrate the core API plus Vulkan backend. The algorithm needs per-frame inputs including color, depth, motion vectors, exposure/jitter and correct frame timing; depth/motion sidecars alone do not make ASR operational. Keep ASR disabled until all required inputs and dispatch completion are verified.

## Incremental implementation gates

1. **Inventory and isolation:** identify every GLES call site, render target, shader, and lifecycle hook; freeze the known-good GLES branch.
2. **Vulkan foundation:** require Android API 24+ and Vulkan 1.1; create the instance/device, graphics and compute queues, graphics command pool, reusable immediate command buffer and fence. Follow with image/buffer allocators and a diagnostic offscreen pass. No feature dispatch yet.
3. **Common Vulkan post-process layer:** image formats, descriptor/pipeline cache, command recording, synchronization, resize/recreate and safe teardown.
4. **Spatial feature ports:** Nearest/Bilinear, CAS, FSR1, SGSR1, MWSR, AA and post-effects, one independent build/test gate per family.
5. **SGSR2 Vulkan:** port shader stages and temporal history using native Vulkan resources and explicit barriers; verify reset conditions and no stale history.
6. **Arm ASR Vulkan:** integrate official Generic Library Vulkan backend; wire real color/depth/motion/jitter inputs and validate dispatch before exposing the option.
7. **ANGLE runtime bridge:** integrate only the minimal proven Falkana bootstrap/diagnostic pieces where they help select or validate the ANGLE compatibility path. Keep native Vulkan and ANGLE paths explicitly distinguished.
8. **Performance and release:** measure GPU/CPU time, memory, frame pacing, device loss and thermal behavior on Mali-G52 and Adreno 610. Do not claim zero-copy or GMEM residency without platform evidence.

## Non-negotiable safety rules

- Keep the existing working GLES build available as fallback until native Vulkan has passed device tests.
- Never switch the active renderer to Vulkan merely because Vulkan device creation succeeds.
- Every renderer must have explicit resource ownership, format/feature checks, synchronization and teardown.
- Fail closed to the known-good path on missing extensions, unsupported formats, shader/pipeline failure or device loss.
- Do not report a feature as implemented based only on headers, wrappers, shader files, or successful compilation. Require a runtime dispatch and output validation.

## Current status

- Verified baseline: BetterVisuals 2.4.5; SGSR2 renderer and Qualcomm shader sources are present.
- Native Vulkan 1.1 instance/device/queue creation is implemented.
- Graphics command pool, primary immediate command buffer, fence-backed submission helper are implemented.
- Added an owned optimal-tiled Vulkan image wrapper with format-feature validation, device-local memory allocation, image binding, image-view creation and safe teardown.
- Android mod-load now probes/initializes the native Vulkan device and logs its identity; the existing GLES renderer remains active and is not yet replaced.
- Android builds now target API 24 minimum because Android Vulkan is a public platform API from API 24.
- Existing GLES renderer is still active; native Vulkan does not yet present game frames or run SGSR2.
- Arm ASR's Vulkan backend remains deliberately disabled until the core Vulkan renderer and SGSR2 port are validated.
- SwappyVk provides Android frame pacing; it is not itself a low-latency switch. A separate low-latency Vulkan policy must be measured on the active swapchain (present mode, image count, and frames-in-flight), and must not reuse the existing EGL swap-interval control.
