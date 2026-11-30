# Mobile hardware offload assessment: DPU, video motion estimation, sensor hub

Target: BetterVisuals / Geometry Dash 2.2081, Android 15, Samsung Galaxy M14 4G (Snapdragon 680 / SM6225, Adreno 610).

## Executive decision

Investigate hardware motion estimation first, keep the Android Hardware Composer as a possible system-level composition optimization only, and reject MediaCodec-encoder and sensor-hub frame-generation paths as primary designs.

No claims of free upscaling, zero latency, zero RAM traffic, or sub-0.5 ms motion extraction are accepted without device measurements.

## 1. Display Processing Unit / Hardware Composer

Qualcomm documents DPU capabilities such as layer composition, scaling, format conversion, and color processing. Android's Hardware Composer HAL is a system/vendor interface used by SurfaceFlinger to negotiate device/client composition. It is not a normal app-level API that lets a game mod submit arbitrary intermediate frames and command a private scaler or frame interpolator.

Implications:
- The system compositor may scale/composite eligible layers in hardware, depending on vendor implementation, plane constraints, format, and layer state.
- A normal Geode mod running inside Geometry Dash cannot assume it can control the device HWC/DPU policy.
- SurfaceControl/Surface APIs can affect app surfaces and transactions, but do not expose a portable DPU programming interface for custom per-frame interpolation.
- DPU scaling could be useful only if the game is rendered to a separate Surface/layer that Android can present and the vendor HWC accepts the desired scaling path. That is a different architecture from the current in-process GLES framebuffer hook and may add copies, buffering, and latency.
- No claim that DPU scaling is free or zero-latency. It still reads/writes buffers and consumes memory bandwidth/power.

Status: research-only; do not wire into the current renderer.

## 2. Qualcomm GL_QCOM_motion_estimation

Qualcomm's documented GLES extension takes reference and target images and writes motion vectors to an output texture. This is a much more direct candidate for FG than routing frames through a video encoder.

Implementation gate:
- At runtime query the exact extension string and resolve every required entry point.
- Confirm extension availability on the M14's actual Adreno driver; SoC/GPU family alone is not proof.
- Validate supported texture formats, dimensions, search range, vector units, synchronization, and measured GPU time.
- Keep the existing block-matching path as fallback.
- Compare vector quality on Geometry Dash: fast camera motion, particles, alpha sprites, occlusion, UI, and scene cuts.
- Do not label this "free": it is a GPU operation and its output must be consumed/synchronized.

Status: already connected as an optional source inside FrameInterpolationRenderer::generate(). QcomMotionEstimator checks the extension at runtime, converts both captured frames to GL_R8 luma, allocates the required GL_RGBA16F vector texture at the driver's reported block grid, invokes glTexEstimateMotionQCOM, and passes the vectors into the existing motion reconstruction shader. If unavailable or failing, the existing shader/game-motion fallback remains. Device availability and measured performance are still unverified.

## 3. MediaCodec / video encoder motion engine

Android MediaCodec is an asynchronous encoder/decoder interface. The public API does not promise a generic per-frame motion-vector map from hardware encoders. Codec-specific metadata or private extensions must not be assumed portable.

Why not use it as FG's motion source:
- Frames must be submitted to an encoder pipeline, which introduces input/output buffering and synchronization.
- The encoder's motion decisions are optimized for compression, not necessarily accurate scene flow for interpolation.
- Encoder block vectors may be quantized, sparse, mode-dependent, and unavailable to the app.
- No evidence supports a guaranteed <0.5 ms extraction path on this phone.

Status: reject as primary FG design unless a vendor-documented API and on-device latency/quality tests prove otherwise.

## 4. Sensor hub / ASensorDirectChannel

Direct sensor channels deliver supported sensor samples through shared memory for sensor streaming. They do not provide a general GPU cache read interface and do not expose game camera transforms or dense pixel motion.

A gyro may help predict camera rotation in a game that explicitly exposes camera pose and timestamps, but it cannot correct arbitrary object motion, collisions, particles, or UI. It is not a general solution to generated-frame input latency.

Status: not part of SGSR AI or general Geometry Dash FG.

## 5. Claims rejected from the proposed fused shader

The illustrative shader is not ready to integrate:
- `samplerExternalOES` requires the relevant external-image EGL/GL import path and is not automatically a generic Hexagon output texture.
- AHardwareBuffer import, pixel format, YUV plane layout, color range, transfer function, fences, and cache visibility must be explicitly established.
- A single `mat3` warp is only a global projective transform; it is not a dense motion field and cannot represent independent sprite/object motion.
- Reusing current low-resolution chroma with warped high-resolution luma needs correct coordinate scaling, chroma siting, filtering, and color conversion.
- `GMEM` is an internal tile memory managed by the Adreno driver. GLES shaders cannot directly command arbitrary buffers to remain resident in GMEM across passes.
- A 540p-to-1080p 2x path and its 8–11 ms / 1.5–2.5 ms estimates are hypotheses, not measurements on the M14.
- Pipelining may improve throughput, but does not erase the DSP-to-GPU dependency or its added frame latency. A motion warp does not automatically cancel touch/input latency.

## 6. SGSR AI + FG architecture decision

Keep the current architecture:
1. Game scene capture through the existing GLES path.
2. Hexagon V66 AI inference only after a real trained/calibrated model, working UDO, and verified DSP/GLES buffer bridge exist.
3. Adreno GLES reconstructs/composites the result and presents at native output resolution.
4. FG uses a real motion texture. Probe GL_QCOM_motion_estimation first; otherwise retain the current tested/fallback motion estimator.
5. Schedule AI and FG with explicit fences and frame pacing. Never assume the tasks are parallel merely because they target different IP blocks.
6. Keep SGSR1 independent. Do not append it after SGSR AI by default.

## 7. Device validation checklist

- [ ] Record GL_VENDOR, GL_RENDERER, GL_VERSION, and full GL extension list on the M14.
- [x] Runtime-gate GL_QCOM_motion_estimation, resolve glTexEstimateMotionQCOM, and query the driver's block dimensions.\n- [ ] Verify extension availability and output behavior on the actual M14 driver.
- [ ] Measure luma-conversion + hardware-estimation + reconstruction GPU time asynchronously; avoid glFinish in the normal path.
- [ ] Inspect device HWC capabilities/logs only as diagnostics; do not modify system HAL.
- [ ] Confirm no video encoder or sensor-hub dependency is introduced.
- [ ] Measure end-to-end frame latency, GPU/DSP time, memory bandwidth proxies, power, and thermals.
- [ ] Keep native output resolution and existing SGSR1 path intact.

Document status: design assessment only. No new runtime feature, build, or device test is claimed.
