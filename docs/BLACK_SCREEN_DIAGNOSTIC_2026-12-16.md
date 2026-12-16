# Black-screen diagnostic — 2026-12-16

## Status
- User confirms the Resource Manager Test package produces a black screen, with Geometry Dash music audible but touch input not responding.
- The exact uploaded log is `Geode 2026-12-16 10.46.32.log` (113,128 bytes). Its Geode mod graph explicitly discovers `BetterVisuals-2.4.8-Falkana-ANGLE-ResourceManager-Test.geode`, ID `tiromixo2013.bettervisuals-gsr`, version `2.4.8`.
- This is now the correct log for the Resource Manager Test launch. It supersedes the earlier 09:43 log for diagnosis of this test.
- Root cause remains unproven. Do not attribute the failure to the resource manager without a controlled A/B build.
- Do not declare any package usable until the user confirms a successful device launch.

## Non-negotiable constraints
- Preserve the exact ANGLE libraries from the known-good package.
- Do not rebuild, replace, or silently restage ANGLE.
- Preserve the previously working presentation path.
- Do not add or rely on a silent GLES fallback.
- Do not create a second VkInstance, VkDevice, queue, or swapchain.
- Do not claim Vulkan integration is complete without device evidence.

## Uploaded 10:46 log analysis
File: `Geode 2026-12-16 10.46.32.log` (113,128 bytes).

Observed:
- Geode v5.11.2 / Geometry Dash v2.2081 / Android64.
- The exact Resource Manager Test filename is listed by Geode. The native mod is loaded as version 2.4.8.
- No `UnifiedVulkanResourceManager` initialization, registration, or error message appears anywhere in the log. This does not prove the code is absent (it may be silent), but there is no runtime evidence here that the manager initialized or was used.
- BetterVisuals installs hooks for `CCDirector::drawScene`, `setViewport`, `setProjection`, `CCEGLViewProtocol::setScissorInPoints`, sprite/node drawing, and a Cocos `CCNode::visit` hook which the log then says was disabled. This makes the graphics-hook lifecycle a priority for inspection.
- Falkana installs a touch guard with policy `DROP_TOUCH_ONLY_WHEN_DIRECTOR_OR_OPENGL_VIEW_NULL`. This is a guard, not evidence that touches were actually dropped. User's report that touch does not respond is consistent with a null/unavailable Cocos director or OpenGL view, but the log does not report their live state at the time of touch.
- ANGLE runtime libraries load successfully. The log reports a private PBUFFER probe PASS on Vulkan 1.1.128 / Adreno 610; this is only a private offscreen probe, not proof of game-window presentation.
- On GLThread 2084, first Cocos draw is observed; the selective EGL router validates thread identity and routes that thread to ANGLE. `eglGetDisplay` and `eglMakeCurrent` succeed.
- The report snapshot has `egl_swap_calls=0`, followed later by exactly one logged `FALKANA_ANGLE_EGL_PRESENT swaps=1 success=yes egl_owner=ANGLE`. No sustained swap/frame count is logged after that. One successful swap is not proof of a working continuous frame loop.
- The router policy is explicitly `GLTHREAD_ONLY_ANGLE_OTHER_THREADS_SYSTEM_EGL`, with `safe system EGL fallback retained`. This build does retain system EGL passthrough for non-GLThread threads.
- Warning: `Unknown upscale method 'Arm ASR (Vulkan)', using nearest neighbour`. Fix this configuration-name mismatch separately; it is not proven to cause the black screen.
- The later Geode errors concern network update checks (`ERR_HANDSHAKE_TIMEOUT`) and are not evidence of the rendering/input failure.
- The log ends shortly after mod/resource initialization and contains no crash backtrace or explicit fatal error.

## Current conclusion
The symptom (audio continues, no image, no touch) indicates that the process and audio subsystem remain alive, but the visible Cocos/game interaction path is not functioning normally. The log confirms ANGLE initialization and one successful swap, but does not show sustained presentation. It also shows a broad thread-selective EGL router with system EGL passthrough and several graphics hooks. The touch guard may be relevant only if its null-condition is met; this is not established. The manager itself has no explicit runtime trace, so it cannot yet be named as the cause.

The strongest next investigation is the presentation/input lifecycle around the Cocos director, OpenGL view, GLThread routing, and the drawScene hook. Do not modify ANGLE binaries or assume the manager is guilty.

## Required next diagnostic build
1. Start from the user's known-good ~3.82 MB package and preserve all four ANGLE binaries and the existing presentation/renderer code byte-for-byte.
2. Create a baseline control build that has no manager initialization/publication and no new renderer/EGL/touch hooks; verify it renders and accepts touch.
3. Create a matched test with only the UnifiedVulkanResourceManager inert construction/registration enabled. Keep all Vulkan resource operations inert (no image import, queue submit, barriers, or swapchain changes).
4. If the known-good package's working ANGLE path is different from the Resource Manager Test router, do not transplant the router into the control build. Keep the renderer path unchanged.
5. Add diagnostic-only logging for live Cocos director/OpenGL view pointers, current GL thread/context/surface, touch callback entry/exit, drawScene entry/exit, and every EGL swap result/count. Do not add behavior changes to these probes.
6. Only attribute the black screen to manager code if the matched manager-enabled build fails while the manager-disabled control succeeds under the same conditions.
7. Investigate the EGL passthrough policy, drawScene/CCNode visit hook lifecycle, and ASR setting-name mismatch as separate variables.

## Evidence still useful from device
- Whether the game can be force-closed normally while the black screen is present (avoid assuming the main thread is dead).
- Whether the screen remains black before the first scene/menu or turns black after a transition.
- A fresh log after one launch with only the Resource Manager Test enabled, plus any Android system ANR/tombstone evidence if available.
