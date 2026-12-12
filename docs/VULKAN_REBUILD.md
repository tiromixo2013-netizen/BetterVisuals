# BetterVisuals ANGLE-owned Arm ASR Vulkan Integration

## Required architecture

- Target Vulkan API level: Vulkan 1.1 on Android ARM64.

- Geometry Dash continues to issue GLES commands through the validated ANGLE runtime.
- ANGLE is the sole owner of the Vulkan instance, physical device, logical device, queues, command pools, command buffers, resource tracking, barriers and submissions.
- Arm ASR must use the official Generic Library Vulkan backend and its original Vulkan/SPIR-V shader permutations. Do not translate the shaders to GLES.
- The Arm backend must be integrated into ANGLE Vulkan renderer source/build, not linked as a second Vulkan runtime in the Geode mod.
- SGSR2 remains a separate renderer and feature.

## Why the previous feature runtime is rejected

The former FeatureVulkanRuntime called vkCreateInstance, vkCreateDevice, allocated its own queue/command pool and submitted directly with vkQueueSubmit. That creates a second Vulkan ownership domain beside ANGLE. Its AHardwareBuffer extension probe does not make the two devices interchangeable and does not provide safe ANGLE resource tracking. The mod no longer compiles or initializes that runtime.

The incomplete ArmAsrGlesBackend is also excluded from the build. It returned backend errors for pipeline creation and cannot execute the original Vulkan shader permutations. It is not a fallback implementation.

## Arm backend API findings

The pinned Arm Generic Library submodule revision is 0501f490bd9946a2e1806b5363d7ab8a9a6a5e0a. Its Vulkan backend accepts an existing VkDeviceContext through ffxmGetDeviceVK, and ffxmGetCommandListVK wraps a caller-supplied VkCommandBuffer. ExecuteGpuJobsVK records jobs into that supplied command buffer; the backend does not call vkQueueSubmit. This makes an ANGLE-owned command-buffer integration feasible in principle, without creating a second device or queue. It does not make direct integration safe by itself: ANGLE image/buffer state, layout transitions, resource lifetime, queue serial tracking and synchronization still need an ANGLE-side adapter. The backend also owns internal allocation/pipeline objects, which must be tied to ANGLE device lifetime.

## Required ANGLE-side bridge

1. Pin an exact ANGLE source revision and build it for Android ARM64 with Vulkan enabled.
2. Add an internal ANGLE renderer integration point that supplies Arm ASR with ANGLE-owned device/queue context and compatible resource wrappers. Do not export raw Vulkan handles to Geode or let the Arm backend submit independently.
3. Compile and package the official Arm ASR Vulkan shader permutations as SPIR-V for the target Vulkan version.
4. Route Arm ASR command recording through ANGLE command-buffer and resource-state machinery. Synchronization must use ANGLE resource access/barrier tracking; no independent queue submission.
5. Import or wrap color/depth/motion/exposure resources only when formats, usage flags, layouts, ownership and lifetime are compatible. Avoid CPU/RAM readback.
6. Wire actual per-frame color, depth, motion vectors, jitter/exposure and frame timing. If required inputs are unavailable, ASR remains disabled and the existing renderer remains active.
7. Verify on Mali-G52 MC2 (Galaxy A05) and Adreno 610 (Galaxy M14): successful ASR dispatch, valid output, no validation errors, stable lifecycle/resize/device-loss handling, and measured performance.

## Current status

- The previously working ANGLE GLES-to-Vulkan launch path remains the compatibility baseline.
- The Geode mod no longer creates a second Vulkan instance/device or submits Vulkan work independently.
- The incomplete GLES ASR backend is excluded.
- Arm ASR Vulkan is not yet integrated or running. No claim is made that its SPIR-V shaders are currently dispatched.
- A verified ANGLE source revision, ANGLE-side backend integration, Android ARM64 build, and device output validation are still required before enabling ASR.

## Acceptance rules

- No vkCreateInstance, vkCreateDevice, vkQueueSubmit or Vulkan command-pool ownership in the Geode feature layer.
- No GLES shader conversion for Arm ASR.
- No raw Vulkan-handle bridge exposed to the mod.
- Build success alone is insufficient: require device-side dispatch/output proof before marking ASR available.
