# Motion-vector implementation status

## Current state

The Android source currently captures per-sprite screen-space corner positions on the CPU.
For batched sprites, the capture reads the quad from the active `CCTextureAtlas` slot after
the batch draw. Consecutive-frame samples expose per-corner NDC displacement through
`MotionVectorHistory::getSample`.

This is CPU-side history only. It is not a GPU velocity texture and is not yet consumed by
SGSR2, Arm ASR, or a frame-generation renderer. Capture remains disabled by default through
`g_motionVectorCaptureEnabled` to avoid per-sprite bookkeeping overhead when no temporal
consumer is active.

## Next implementation gate

Before enabling temporal reconstruction, implement and validate all of the following:

1. A previous-position stream for standalone sprites and atlas batches.
2. A compatible shader path that writes motion data without replacing custom game shaders.
3. An MRT capture target with runtime capability and framebuffer-completeness checks.
4. Correct atlas-slot updates when batch ordering or atlas indices change.
5. A fallback that leaves the existing spatial upscalers and normal rendering untouched.

Do not infer geometric depth from Cocos z-order. Do not expose the CPU history as a GPU motion
texture, and do not enable capture by default until a temporal consumer is integrated.
