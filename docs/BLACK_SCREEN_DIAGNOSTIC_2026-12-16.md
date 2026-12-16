# Black-screen diagnostic — 2026-12-16

## Status
- User test result: the Android64 Geode build produced a black screen on launch.
- Runtime failure is confirmed by user report; root cause is not yet identified.
- Do not declare the build usable until a device test succeeds.

## Non-negotiable constraints
- Preserve the exact ANGLE libraries from the known-good package.
- Do not rebuild, replace, or silently restage ANGLE.
- Preserve the presentation path that previously opened successfully.
- Do not add or rely on a silent GLES fallback.
- Do not create a second VkInstance, VkDevice, queue, or swapchain.
- Do not claim Vulkan integration is complete without device evidence.

## Relevant prior evidence
- A known-good BetterVisuals 2.4.6 Android64 package previously opened.
- Earlier diagnostics showed ANGLE's internal test could pass while the game's actual EGL/GLES presentation remained on the system path.
- The previous ANGLE handoff attempt was rolled back because EGL lifecycle redirection was not established.
- Required runtime evidence before any presentation-path change:
  - egl_getdisplay_calls > 0
  - egl_makecurrent_calls > 0
  - egl_swap_calls > 0
  - gles_dispatch_ready = yes
  - game's renderer string confirms ANGLE (Vulkan ...)
- The recent manager work only adds resource metadata/registry and CPU-side publication of approximate motion-vector/proxy-depth histories; it does not yet provide complete Vulkan resource interop, barriers, frame graph execution, or technology adapters.

## Initial fault-isolation plan
1. Reproduce with the failing package and capture the Geode/mod log from the same launch.
2. Compare startup sequence against the known-good package without changing ANGLE binaries or presentation routing.
3. Check whether failure occurs before EGL display/context/surface creation, during scene startup, or after first swap.
4. Temporarily isolate only the newly added manager initialization/publication code in a separate diagnostic build; do not alter ANGLE or the existing renderer.
5. Keep any diagnostic change isolated and reversible. No automatic rollback and no silent GLES fallback.

## Evidence still required from device
- Exact package filename/version installed.
- Geode log covering process start through black screen.
- Whether audio plays, touch responds, and Geode overlay/log UI appears.
- Whether the black screen occurs before or after the game's first visible frame.
- Renderer/vendor strings and EGL lifecycle counters, if available.

## Current conclusion
The black screen is a regression in the tested build, but available evidence does not yet identify its cause. ANGLE replacement or GLES fallback must not be assumed. Do not mark this build fixed until the log identifies the failing stage and a corrected package passes a device launch test.
