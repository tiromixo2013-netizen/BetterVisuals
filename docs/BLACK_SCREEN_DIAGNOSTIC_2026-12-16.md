# Black-screen diagnostic — 2026-12-16

## Status
- User reports a black screen with the tested Android64 Geode package.
- Root cause is not yet proven. Do not attribute it to the resource manager without an A/B build.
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
- The log identifies the installed mod package as `BetterVisuals-2.4.8-Android64-ANGLE-preserved.geode`; it is not the later `ResourceManager-Test` package. Therefore this log cannot establish whether the newly merged manager caused the subsequent black screen.
- Private ANGLE PBUFFER probe reports PASS on Vulkan 1.1.128 / Adreno 610, with a successful 16x16 clear/finish. This validates the private probe only, not the game's full presentation.
- The log reports `eglGetDisplay` routed to ANGLE and `eglMakeCurrent call=1 success=yes`.
- It reports `gles_dispatch_ready=yes` and the renderer string `ANGLE (Vulkan 1.1.128(Adreno (TM) 610 ...))`.
- Handoff snapshot reports `egl_swap_calls=0`, but a later line reports `FALKANA_ANGLE_EGL_PRESENT swaps=1 success=yes egl_owner=ANGLE`. Thus at least one swap was observed successfully after that snapshot; continuous gameplay presentation is not proven.
- Startup explicitly reports `FALKANA_PROBE ... safe system EGL fallback retained` and `THREAD_SELECTIVE_SYSTEM_PASSTHROUGH`. This means the tested Falkana router build does contain a system-EGL passthrough/fallback policy; do not describe it as having no GLES/system path.
- Warning: `Unknown upscale method 'Arm ASR (Vulkan)', using nearest neighbour`. This is a separate configuration/method-name mismatch worth fixing, but the log does not prove it caused the black screen.
- No explicit UnifiedVulkanResourceManager error or initialization log is present in the relevant excerpts.

## Current conclusion
The uploaded log proves that ANGLE's private probe and at least one game-thread ANGLE EGL swap succeeded in the logged package. It does not prove sustained rendering. Crucially, it belongs to the earlier `ANGLE-preserved` package, not the later resource-manager test package, so it cannot identify the manager as the black-screen cause. A direct A/B test is required.

## Required next diagnostic build
1. Start from the user's known-good ~3.82 MB package and preserve all four ANGLE binaries and the existing presentation/renderer code byte-for-byte.
2. Add only the UnifiedVulkanResourceManager source and the smallest safe, inert registration/publication hook. Do not enable Falkana routing changes, ANGLE patching, private Vulkan probe, or new EGL hooks in this diagnostic variant.
3. Build a second comparison package with the manager compiled but its frame-hook publication/init disabled. This isolates manager initialization/publication from binary/link effects.
4. Compare both packages' native libraries, mod metadata, ANGLE hashes, and device logs.
5. Only attribute the black screen to manager code if the minimal manager-enabled package fails and the matched manager-disabled package succeeds under the same conditions.
6. Fix the ASR setting-name mismatch separately; do not silently switch rendering APIs.

## Evidence still required from device
- Exact installed package filename for each test.
- Full Geode log from the same launch that produced the black screen.
- Whether audio, touch, and Geode UI continue to work.
- Whether the black screen is present before the first game frame or appears after it.
- Renderer strings and EGL lifecycle counters through multiple swaps.
