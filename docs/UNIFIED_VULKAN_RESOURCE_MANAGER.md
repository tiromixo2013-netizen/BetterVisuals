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


## Shared motion-vector and proxy-depth services

Motion vectors and proxy depth are first-class shared inputs owned and versioned by the unified manager. They are not private sidecars recreated independently by each upscaler or frame-generation feature.

### Motion-vector service

- Publish the best motion data available for each frame as a manager resource, with frame ID, extent, coordinate convention, scale, format, producer, and validity/provenance metadata.
- The initial source is the existing sprite-transform/history data. The service may derive per-object or per-region motion from current and previous transforms; it must explicitly mark coverage and confidence because this is not complete per-pixel motion.
- Preserve previous-frame transform/history data through the manager's lifetime and resize/reset rules. Invalidate history on scene changes, camera discontinuities, resolution changes, missing transforms, or other detected breaks.
- Consumers request the shared motion resource through declared frame-graph dependencies. Frame generation/interpolation and temporal reconstruction may consume it when its validity and coverage meet their requirements; upscalers and temporal/post effects may opt in where useful.
- A consumer must be able to reject, mask, or down-weight invalid/uncovered regions. Never silently treat absent motion as zero motion or claim full optical-flow quality.

### Proxy-depth service

- Publish the existing approximate 2D painter-order/alpha-aware depth proxy as a manager resource, with frame ID, extent, encoding/range, producer, and validity/provenance metadata.
- Keep its semantics explicit: it is a relative ordering/approximation derived from available 2D draw information, not reconstructed 3D scene depth, geometric depth, or a per-pixel depth buffer from the game.
- Consumers such as temporal reconstruction, frame interpolation, disocclusion handling, reactive-mask generation, and depth-aware post-processing may request it through the frame graph, but must check its approximation flag and only use it for operations whose quality tolerates that limitation.
- If an effect requires true scene depth, it must report that input as unavailable rather than reinterpret proxy depth as true depth.

### Shared access, synchronization, and lifecycle

- Motion and proxy-depth resources use the same manager IDs/generations, ownership rules, barriers, queue synchronization, resize handling, and retirement rules as color/history resources.
- Produce or update each shared resource once per frame where possible; fan it out read-only to all declared consumers. Do not create duplicate per-technology copies unless a documented format/extent conversion is required by the frame graph.
- Record producer/consumer dependencies so the manager can schedule writes before reads and insert the required Vulkan transitions and synchronization.
- Keep previous-frame motion/history distinct from the current-frame resource and retire it only after all dependent passes have completed.
- Missing, stale, mismatched, or unsupported data must be represented by explicit validity states and diagnostics. No silent GLES readback or CPU copy is permitted to manufacture a missing Vulkan resource.

### Initial consumer registration

The manager interface must allow these consumers to declare optional shared inputs:
- Arm ASR / temporal reconstruction: motion, proxy depth, and history when supported by the selected native Vulkan backend.
- SGSR family and other temporal/spatial upscalers: motion and history only where the algorithm actually consumes them; proxy depth only where supported.
- Frame generation/interpolation: motion and proxy depth for motion-aware interpolation and occlusion handling, subject to each algorithm's actual input contract.
- Reactive-mask and depth-aware post-processing passes: proxy depth and motion where their algorithms require them.
- Spatial-only filters such as CAS or simple nearest/bilinear scaling: no forced dependency on motion or depth.

Registration as a possible consumer does not mean the algorithm already supports these inputs. Each adapter must declare its real shader/backend bindings, and the manager must not invent unsupported inputs or claim an algorithm benefits from data it does not read.


## Initial manager-core implementation status

The branch now contains `src/render/UnifiedVulkanResourceManager.hpp/.cpp`. This is an initial metadata/registry core, not yet a completed ANGLE interop or frame-graph implementation.

Implemented in this core:
- one borrowed-device context (no device/instance/queue creation or destruction);
- borrowed-resource registration with stable IDs and generations;
- image state metadata updates and read leases;
- technology requirement registration;
- one shared per-frame auxiliary-data publication point for existing motion-history and proxy-depth-history providers;
- quality gates that prevent consumers requiring per-pixel motion or geometric depth from silently accepting the current approximations;
- explicit history invalidation and fail-closed errors.

Not implemented or proven yet:
- a supported way to obtain the exact `VkDevice` / queues and shared images from the audited ANGLE binaries;
- actual Vulkan semaphore/barrier submission and queue ownership transfer;
- Vulkan allocation/import/export and lifetime callbacks;
- wiring the existing `MotionVectorHistory` and `DepthProxyHistory` producers into the manager at the frame hooks;
- native Vulkan technology adapters, frame-graph scheduling, output handoff, Android build and device runtime verification.

The manager core intentionally accepts borrowed resources only. It does not convert the existing GLES sidecar textures into Vulkan images, and the auxiliary provider pointers are CPU-side history references, not GPU resource handles. The existing motion and depth approximations remain marked as such.


### Frame-hook connection added

`src/main.cpp` now publishes the existing `MotionVectorHistory` and, when SGSR2 depth capture is active, `DepthProxyHistory` to the manager once at the end of the scene frame. Both are marked `ValidApproximate`; the publication explicitly marks motion as not per-pixel and depth as not geometric. When capture is inactive, the manager invalidates the auxiliary history rather than exposing stale data.

This connects the existing CPU-side providers to the manager's shared auxiliary-data API. It does **not** make their current GLES sidecar textures into Vulkan resources, and no technology consumer is yet registered or running through a native Vulkan adapter.


### Frame-graph metadata and resource-state tracking added

The manager core now also provides:
- buffer access/stage/queue-family/frame state updates, alongside image-layout state updates;
- frame-pass registration with declared read/write/read-write resource dependencies;
- dependency ordering across producers, readers, and later writers, with cycle detection;
- explicit pass-list clearing between frame-graph rebuilds.

This is a CPU-side dependency planner only. It does not record Vulkan command buffers, emit `VkImageMemoryBarrier` / `VkBufferMemoryBarrier`, submit queues, or transfer queue ownership. Those operations require a verified ANGLE-owned command/queue integration point and remain blocked until that interface is proven from the exact bundled ANGLE libraries.
