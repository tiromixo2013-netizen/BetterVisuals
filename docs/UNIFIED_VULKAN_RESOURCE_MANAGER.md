# Unified Native Vulkan Resource Manager

## Binding decision

All graphics technologies in BetterVisuals must use one shared resource manager and native Vulkan execution. GLES shader translation, GLES technology backends, and automatic GLES fallback are prohibited.

The existing Cocos/ANGLE presentation path is preserved. ANGLE remains responsible for the game's current presentation and is not rebuilt or replaced as part of this migration.

## Required topology

```
Geometry Dash / Cocos
        |
        | existing presentation path (unchanged)
        v
     ANGLE
        |
        | supported, verified Vulkan device/resource interop only
        v
Unified Vulkan Resource Manager
        |
        +-- Arm ASR (official FFXM Vulkan backend + upstream SPIR-V)
        +-- SGSR2 / SGSR family (native Vulkan implementation)
        +-- MWSR / FSR / FSR Lite / NIS / other upscalers (native Vulkan)
        +-- CAS / sharpening / post-processing (native Vulkan)
        +-- FXAA / SMAA / SSAA and other AA (native Vulkan)
        +-- frame interpolation / generation (native Vulkan where supported)
        +-- depth, motion-vector, reactive-mask and history resources
        |
        v
 ANGLE presentation handoff (only through proven shared resource path)
```

The manager is the only owner of technology resource registration, lifetime tracking, synchronization metadata, and Vulkan capability checks. Individual technologies may own their pipelines and algorithm state, but may not create a separate device, queue, allocator, or parallel resource registry.

## Device and queue ownership

- The manager receives a borrowed `VkInstance`, `VkPhysicalDevice`, `VkDevice`, queue handles, and queue-family indices from a verified ANGLE integration point.
- The manager must never call `vkCreateInstance`, `vkCreateDevice`, or create another presentation queue/swapchain.
- The manager must never destroy ANGLE-owned handles.
- If the exact ANGLE binaries cannot expose or otherwise provide a supported sharing mechanism, initialization returns a clear unsupported-interoperability error. No CPU readback bridge, second device, ANGLE rebuild, or GLES fallback is silently substituted.
- Resource creation on a borrowed device is allowed only after the interop contract proves that the manager is operating on that exact device and can synchronize with ANGLE safely.

## Unified resource model

Every registered resource has:
- stable manager-owned ID and generation;
- kind: image, buffer, external image, history surface, or synchronization object;
- format, extent, mip/layer/sample counts and usage;
- Vulkan image layout, access mask, pipeline stage and queue-family ownership;
- producer/consumer technology IDs;
- ownership mode: manager-owned, technology-owned, or borrowed from ANGLE;
- lifetime/refcount and destruction callback/owner;
- synchronization state: semaphore/fence/timeline value and required acquire/release operation;
- optional Android HardwareBuffer identity and import/export metadata, only when the actual runtime supports it.

No technology may independently assume that a GL texture name is a Vulkan image or reinterpret a GLES handle as a VkImage.

## Technology interface

Each technology registers a Vulkan adapter with the manager. The adapter declares:
- input resource requirements (color, depth, motion, reactive mask, history);
- output resource requirements;
- required Vulkan features/extensions/formats;
- SPIR-V/pipeline creation and destruction;
- dispatch/record callback;
- resource state transitions and synchronization requirements;
- resize/reset handling;
- failure reason and diagnostics.

A technology is marked available only if its native Vulkan pipeline, required formats/features, input bindings, synchronization and output handoff are all valid. There is no automatic fallback to GLES.

## Common frame graph

The manager schedules one explicit frame graph:
1. acquire/validate frame inputs;
2. register and transition color/depth/motion/reactive/history resources;
3. schedule technology passes and dependencies;
4. submit work to the shared queue with correct synchronization;
5. publish the output resource for the existing ANGLE presentation path;
6. retire transient resources only after completion.

Pass ordering and barriers are explicit. A global `glFinish()` or CPU wait is not an acceptable default synchronization strategy.

## Technology migration policy

The following source paths are currently GLES-based and are not considered migrated:
- Arm ASR's current `ArmAsrGlesResourceRegistry`, `ArmAsrFfxmResourceBridge`, and `ArmAsrInputAdapter`;
- SGSR1/2, MWSR, FSR1, FSR Lite, NIS and UER;
- CAS, bloom, CRT, VHS, dithering, pixelate, grayscale, invert/flip and related post-process effects;
- FXAA/SMAA/SSAA renderers;
- current GLES frame-generation and interpolation paths.

Arm ASR must use the official FFXM Vulkan backend and upstream SPIR-V already present in the Arm ASR dependency. Do not translate the shaders to GLES.

Every migration is performed as a native Vulkan implementation and registered through this one manager. Keep per-technology commits/build checks isolated, but do not create per-technology device/resource managers.

## Data quality constraints

Current depth and motion-vector sidecars have known limits:
- depth is an approximate 2D painter-order proxy, not ground-truth scene depth;
- motion vectors are derived from available sprite transforms/history, not complete per-pixel motion vectors for every effect;
- reactive masks and history must be validated for each pass.

The manager must expose provenance/validity flags for these inputs. It must not label approximations as true depth or full motion vectors.

## Hard acceptance gates

A technology is migrated only when all are true:
1. uses native Vulkan pipelines/SPIR-V, with no GLES shader translation;
2. receives resources through the unified manager;
3. uses the verified ANGLE-owned device and queue (no second device/queue);
4. uses correct image layouts, barriers, queue ownership and synchronization;
5. returns output through a proven handoff to the existing presentation path;
6. passes Android64 build and static validation;
7. runs on the target Android device with output correctness and no presentation regression.

Until the actual ANGLE resource-sharing API is proven, the Vulkan resource manager must remain fail-closed and must not pretend that technologies are connected.
