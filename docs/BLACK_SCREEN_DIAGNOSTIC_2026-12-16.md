# Black-screen diagnostic — 2026-12-16

## Status
- User reports a black screen with the Resource Manager Test Geode package.
- User confirms Geometry Dash music continues playing while the screen is black. This indicates the app/game audio and at least part of its runtime continue; it does not prove that the render loop or presentation is healthy.
- Treat the uploaded `Geode 2026-12-16 09.43.56.log` as the log for the Resource Manager Test, per the user's clarification. The package label printed inside the log (`BetterVisuals-2.4.8-Android64-ANGLE-preserved.geode`) may be inherited/internal metadata and must not override the user's identification of the tested package.
- Root cause remains unproven. Do not attribute the failure to the manager without a controlled A/B build.
- Do not declare any package usable until the user confirms a successful device launch.

## Non-negotiable constraints
- Preserve the exact ANGLE libraries from the known-good package.
- Do not rebuild, replace, or silently restage ANGLE.
- Preserve the previously working presentation path.
- Do not add or rely on a silent GLES fallback.
- Do not create a second VkInstance, VkDevice, queue, or swapchain.
- Do not claim Vulkan integration is complete without device evidence.

## Uploaded device log analysis
File: `Geode 2026-12-16 09.43.56.log` (110,124 bytes).

Observed:
- Private ANGLE PBUFFER probe reports PASS on Vulkan 1.1.128 / Adreno 610, with a successful 16x16 clear/finish. This validates the private probe only, not sustained game presentation.
- The log reports `eglGetDisplay` routed to ANGLE and `eglMakeCurrent call=1 success=yes`.
- It reports `gles_dispatch_ready=yes` and renderer `ANGLE (Vulkan 1.1.128(Adreno (TM) 610 ...)`.
- An early handoff snapshot reports `egl_swap_calls=0`, but a later line reports `FALKANA_ANGLE_EGL_PRESENT swaps=1 success=yes egl_owner=ANGLE`. At least one ANGLE swap was observed; continuous frame presentation is not proven.
- Startup explicitly reports `safe system EGL fallback retained` and `THREAD_SELECTIVE_SYSTEM_PASSTHROUGH`. This build therefore has a system-EGL passthrough/fallback policy. Do not describe it as having no system GLES/EGL path.
- Warning: `Unknown upscale method 'Arm ASR (Vulkan)', using nearest neighbour`. This configuration/method-name mismatch should be corrected separately; the log does not prove it caused the black screen.
- No explicit UnifiedVulkanResourceManager error or initialization failure appears in the relevant excerpts.
- User confirms game music remains audible during the black screen. This narrows the symptom to a likely graphics/presentation-side failure rather than a complete process termination, but is not enough to identify the failing component.

## Current conclusion
The Resource Manager Test package produces a black screen while music continues. The log shows ANGLE initialization and at least one successful ANGLE swap, but not sustained visible presentation. This is consistent with a render/presentation-path problem; it does not yet prove the resource manager itself is responsible. The system-EGL passthrough policy and ASR method-name mismatch are additional findings to investigate without changing the known-good ANGLE libraries or renderer.

## Required next diagnostic build
1. Start from the user's known-good ~3.82 MB package and preserve all four ANGLE binaries and the existing presentation/renderer code byte-for-byte.
2. Create a manager-disabled control build and a manager-enabled minimal build from the exact same baseline; change no ANGLE, EGL hooks, renderer, or presentation code between them.
3. First test the manager-disabled control package to confirm the baseline still renders.
4. Then test the manager-enabled minimal package with only resource-manager construction/registration/publication enabled, keeping all Vulkan resource operations inert (no image import, queue submit, barriers, or swapchain changes).
5. Only attribute the black screen to manager code if the matched manager-enabled build fails while the manager-disabled control succeeds under the same conditions.
6. Investigate the EGL passthrough policy and ASR setting-name mismatch as separate variables, one at a time.
7. Compare package contents and hashes; ANGLE libraries and renderer/presentation files must remain byte-identical in both variants.

## Evidence still useful from device
- Whether touch input and Geode UI respond while the screen is black.
- Whether music starts immediately or only after a menu/level transition.
- Full log from the exact Resource Manager Test launch, including lines after the first ANGLE swap.
- EGL swap count over time and any GL/Vulkan errors after scene startup.
