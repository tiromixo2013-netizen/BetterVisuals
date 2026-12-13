# Repository agent instructions

## Scope
- Project: BetterVisuals Geode mod for Geometry Dash Android.
- Preserve the known-good ANGLE package path and keep experimental work isolated on feature branches.
- Do not modify the stable reference branch unless explicitly requested.

## Build and platform constraints
- Android ARM64 is the primary target; Geometry Dash uses GLES through ANGLE.
- ANGLE owns the Vulkan instance/device/queues. Do not create a second Vulkan device and pass its resources to ANGLE.
- Keep GLES-only runtime paths GLES-compatible. Query actual runtime capabilities; do not infer GLES 3.2 from a Vulkan renderer string.
- Preserve Geode .geode packaging. Do not replace it with an APK workflow unless explicitly requested.
- Do not add iOS-specific code or targets.

## Temporal data contract
- Motion is an approximate sprite-quad history, not complete per-pixel scene motion.
- For captured sprites, record clip/NDC positions using the active frame MVP so object and camera/projection changes are reflected in the displacement.
- Motion is current-minus-previous NDC. Document Y direction, scale and texture encoding at every consumer boundary.
- Reject non-finite clip coordinates, invalid W, missing prior-frame history and stale sprite pointers.
- Keep triangle uploads aligned and bounded. Do not overrun mapped buffers.
- Lower temporal confidence for large discontinuities. Do not encode confidence as 1.0 for this approximate stream.
- Depth is a painter-order proxy only. It is not true scene depth and must never be described as such.
- Temporal consumers must fail closed and fall back to the existing spatial path when inputs are invalid or unsupported.

## Engineering policy
- Prefer small, reviewable changes. Do not invent Geode/Cocos APIs; confirm them in the checked-in SDK headers.
- Do not silently replace custom game shaders or alter the normal color pass.
- Avoid CPU readbacks (glReadPixels) and avoid adding per-frame allocations.
- Add or update a deterministic source check for every important invariant.
- Never claim a build, test, benchmark, or device validation passed unless a real command/workflow/device log proves it.
- AI-generated code must be reviewed by a second pass and tested. Do not commit credentials or secrets.
