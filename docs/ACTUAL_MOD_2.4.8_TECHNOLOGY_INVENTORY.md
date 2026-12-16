# BetterVisuals 2.4.8 — Technology Inventory

Audited against source commit `742fea000985f57813ecf0bdb54de35a20235dbf` and the inspected Android64 package recorded in `ACTUAL_MOD_2.4.8_BASELINE.md`.

This is an implementation inventory, not a claim that the listed technologies have been migrated to native Vulkan.

| Subsystem | Current implementation in the baseline | Required destination |
|---|---|---|
| Game presentation | Cocos issues GLES/EGL; Falkana selectively routes the game GL thread to bundled ANGLE configured for its Vulkan backend | Preserve this path unchanged |
| ANGLE runtime | Pinned AOSP ARM64 prebuilts are staged by `tools/stage_angle_runtime.sh` | Preserve exact runtime files; do not rebuild/replace ANGLE |
| Upscalers | SGSR1/2, MWSR, FSR1, FSR Lite, NIS, Nearest/Bilinear and UER are currently GLES shader/render paths | Native Vulkan implementations using SPIR-V |
| Anti-aliasing | FXAA/SMAA/SSAA renderer paths are GLES | Native Vulkan pipelines |
| Post effects | CAS, bloom, VHS, CRT, dithering, grayscale, pixelate, invert and flip use the existing GLES post-process path | Native Vulkan pipelines |
| Frame generation | AFME 1.0 uses `GL_QCOM_frame_extrapolation`; GLES FG uses GLES motion-estimation/block-search paths and EGL presentation timing | Vulkan-native frame interpolation / vendor path where a supported API exists |
| Motion vectors | Cocos sprite-transform sidecar/history; not a full per-pixel motion-vector attachment | Unified resource-manager input; retain documented validity limits |
| Depth | Alpha-aware 2D painter-order depth proxy/history; not ground-truth scene depth | Unified resource-manager input; retain documented validity limits |
| Arm ASR | Arm ASR is present as a Git submodule at `0501f490bd9946a2e1806b5363d7ab8a9a6a5e0a`; the current FFXM bridge maps resources to `ArmAsrGlesResourceRegistry` and GLES descriptors | Use official Vulkan backend/SPIR-V directly; no GLES shader translation |
| CPU draw optimization | CPU atlas diagnostics and instanced-stream support exist; current setting explicitly says diagnostics do not replace the original renderer or enable instancing | Audit separately; do not claim object-draw CPU reduction is active without runtime evidence |

## Standalone Vulkan runtime removal

The baseline `src/main.cpp` initialized `FeatureVulkanRuntime` on Android. That class creates its own `VkInstance`, `VkDevice`, and compute queue. It was not the ANGLE-owned device and did not provide the requested unified resource path.

The baseline branch now:
- removes the runtime include, global instance, and startup initialization from `src/main.cpp`;
- excludes `FeatureVulkanRuntime.cpp` from CMake sources;
- retains the source files for audit/reference only.

The other `VulkanRuntime.cpp` path was already excluded by the existing CMake filter. No second Vulkan device should be added.

## Migration guardrails

1. No GLES shader translation or GLES fallback for a Vulkan technology.
2. Keep Cocos/ANGLE presentation untouched.
3. No second VkInstance/VkDevice/queue/swapchain.
4. A single resource manager owns resource descriptions, lifetime, barriers, fences/semaphores, and interop metadata.
5. Before dispatching Vulkan work, prove that the actual bundled ANGLE build exposes a supported way to share the required VkDevice and image resources. If it does not, report the blocker; do not substitute CPU copies or a second device.
6. A technology is considered migrated only after native Vulkan pipeline creation, resource binding, synchronization, output handoff, Android64 build, and device runtime verification.

## Current status

- Source baseline and package hashes recorded.
- Standalone feature Vulkan device initialization removed from startup and excluded from the build.
- Native Vulkan resource sharing with the actual bundled ANGLE runtime is not yet proven.
- No upscaler, AA, post-effect, or frame-generation technology is claimed to be migrated.
- No device runtime test is claimed.
