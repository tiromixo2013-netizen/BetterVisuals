# ARM ASR / SGSR2 / ANGLE integration audit

Date: 2026-12-13
Branch: feature/arm-asr-angle-vulkan
Stable package: BetterVisuals-Patched-ANGLE-Android64 (kept unchanged)

## Evidence reviewed

### Latest uploaded ANGLE report: falkana-angle-report(1).txt
This report describes an ARM Mali-G52 MC2 test device, not the primary Galaxy M14 / Adreno 610:
- ANGLE renderer: Vulkan 1.3.278 (Mali-G52 MC2)
- ANGLE exposes OpenGL ES 3.2
- ANGLE Vulkan context ready
- GLES proxy: 84/84 symbols resolved
- Cocos GLES import interposition: PASS
- Cocos native render and first EGL swap: PASS
- EGL_SWAP_BUFFERS_STATUS remains PENDING; this report does not establish sustained presentation/queue throughput.

### Latest Geode log: Geode 2026-12-13 21.21.43.log
This log is the M14 / Adreno 610 run:
- Private ANGLE Vulkan pbuffer probe: PASS
- Renderer: ANGLE (Qualcomm, Vulkan 1.1.128, Adreno 610)
- ANGLE GLES profile: OpenGL ES 3.1
- Private probe explicitly reports cocos_dispatch=UNCHANGED.
- Cocos GOT audit: 85/85 resolved, angle=0, system_gles=85; dispatch_ready=no.
- Report handoff: ROUTER_ARMED_NO_GAME_CALLS; game_thread_routed=SYSTEM; cocos_gles_patch=NOT_APPLIED.
- SGSR2 temporal pass: motion_valid=false, depth_valid=false, motion_texture=0, depth_texture=0, input=1048x486, output=2328x1080.
- Presentation logs show swap interval restored to default and later set to 0 for low-latency request. This is swap-interval control, not ownership of ANGLE's internal presentation queue.

## Source audit

### Build exclusion
Current CMakeLists deliberately excludes:
- all src/render/Vulkan*.cpp
- FeatureVulkanRuntime.cpp
- ArmAsrFfxmResourceBridge.cpp
- all src/render/ArmAsrGles*.cpp

The CMake comments state ANGLE owns the Vulkan instance/device/queues and native Vulkan feature code must be integrated inside ANGLE. Therefore the Geode mod currently does not compile or execute the native Vulkan runtime or the ASR backend scaffolding.

### ANGLE ownership boundary
FeatureVulkanRuntime/VulkanRuntime create their own Vulkan instance/device/queue. They are not ANGLE's VkDevice or queues and have no imported game render targets. They cannot safely submit work against ANGLE-owned resources as currently written. Do not enable them as a shortcut.

The existing custom ANGLE package contains runtime libraries, not the ANGLE source/build integration required to add the official Arm ASR Vulkan backend to ANGLE's renderer.

### ARM ASR scaffolding
ArmAsrGlesBackend currently returns FFXM_ERROR_BACKEND_API_ERROR from both compute and graphics pipeline creation until a complete shader permutation catalog and program linker are supplied. Its GLES capability gate requires GLES 3.2, compute/image load-store, 4 image units, 16 texture units, four draw buffers/attachments and tested float render targets. The primary M14 ANGLE profile in the latest log is GLES 3.1.

ArmAsrInputAdapter is a GLES 3.2 fragment-shader adapter, not a Vulkan ASR implementation. It is excluded from the current build and cannot be called proof of ASR execution.

The ArmASR submodule is pinned at 0501f490bd9946a2e1806b5363d7ab8a9a6a5e0a. Confirm that CI initializes this submodule and that the exact upstream Vulkan backend, shader permutations, compiler outputs and licenses are present before linking it.

## SGSR2 and temporal input correctness

- The latest M14 log proves SGSR2 did not receive valid motion or depth; it entered the temporal fallback.
- Sgsr2Renderer compiles GLSL ES 3.20 shaders and requires GLES 3.2 UBO entry points. The M14 ANGLE context is GLES 3.1, so this path cannot be assumed runnable there.
- MotionVectorHistory stores per-sprite transform history and emits projected 2D sprite motion. It does not represent complete scene motion for all Cocos draw calls, particles, shaders, camera changes, or arbitrary geometry.
- DepthProxyHistory synthesizes painter-order depth values. That is an occlusion heuristic, not hardware scene depth.
- Sgsr2DepthSidecar allocates/clears a depth-stencil target, but allocation and clearing alone do not prove the actual game scene writes valid depth into it.
- The SGSR2 parameter block currently initializes clipToPrevClip to identity and bSameCamera=1. Correct temporal reprojection requires valid previous/current camera transforms, jitter, depth convention and per-frame reset handling. These must be validated before calling the temporal output correct.

## ANGLE presentation / queues / node management

ANGLE owns its Vulkan queues, command submission, synchronization, swapchain/surface integration and presentation path. The Geode mod's EGL swap-interval calls can request pacing/low latency but do not manage or replace ANGLE's internal queue or Android BufferQueue/SurfaceFlinger presentation. The latest logs do not prove the mod owns ANGLE's queue, presentation nodes, or native window lifecycle.

## Safe implementation gates

1. Keep the known-good .geode package and its reference commit untouched.
2. Obtain/build the exact ANGLE source revision matching the packaged libraries, then integrate the official Arm ASR Vulkan backend inside ANGLE's renderer so it uses ANGLE's existing VkDevice, queues, image layouts, fences and resource lifetime.
3. Define a versioned, narrow ANGLE-to-mod feature interface; expose only supported render-target handles/metadata and synchronization tokens. Do not pass raw foreign VkImage/VkDevice handles from an unrelated device.
4. Add a render-graph pass at the correct pre-present point, with explicit input/output resource ownership and safe fallback to the existing ANGLE presentation path.
5. Supply actual motion vectors and depth. Motion must include camera/object motion with documented coordinate space, scale, sign, jitter and invalid-pixel mask. Depth must be sampled from the real scene depth attachment with documented near/far and reversed-Z convention. Synthetic painter-order depth must remain clearly marked as fallback only.
6. Feed the same validated motion/depth resources to SGSR2 and Arm ASR where their respective SDK contracts require them; do not assume the formats or motion conventions are interchangeable.
7. Validate dispatch, shader/pipeline creation, input validity, output image checksum/dimensions, synchronization, frame pacing and fallback on both Adreno 610 GLES 3.1 and Mali-G52 GLES 3.2/Vulkan 1.3.
8. Do not label ASR or SGSR2 temporal as active until device logs show successful ASR pass submissions and non-fallback SGSR2 inputs/output.

## Current result
This commit records a source-and-runtime audit only. No ARM ASR Vulkan dispatch is active yet, no shared ANGLE queue/device integration has been built, and no new device-tested .geode artifact is produced by this audit.
