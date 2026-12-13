# Motion-vector implementation status

## Implemented source path

The Android code now captures per-sprite screen-space quad positions for consecutive frames:

- Standalone sprites are sampled from their current quad.
- Batched sprites are sampled from the exact active CCTextureAtlas slot (getAtlasIndex() / getQuads()).
- The active frame MVP is applied to every sampled quad. Frame-to-frame MVP changes therefore contribute camera/projection motion for captured sprites, while per-sprite quad changes contribute object motion.
- Clip-space W and all projected coordinates are checked for invalid/non-finite values.
- A sample is valid only when the same sprite was captured in the immediately preceding frame.
- The sidecar emits current-minus-previous NDC displacement as triangles into a bounded GLES RGBA16F texture.
- Upload capacity is kept triangle-aligned and the mapped-buffer path avoids a temporary CPU upload copy when available.
- Motion confidence is conservative: 0.65 for small displacements, 0.35 for larger changes, and 0.15 for very large jumps. It is intentionally never 1.0 because the data is an approximation.
- The confidence channel is preserved through SGSR2 velocity encoding and multiplied into SGSR2's depth-clip confidence. Pixels without a valid sprite sample use a low-confidence fallback rather than being treated as fully trusted motion.

## Known coverage limits

This is the best available sprite-based proxy without changing Geometry Dash's original renderer:

- It covers captured CCSprite quads, including the sprites discovered under batch nodes. It does not guarantee coverage of every Cocos primitive, custom draw call, shader-generated effect, particle path, or all non-sprite geometry.
- It is a separate sidecar pass, not a true per-pixel velocity MRT output from the original color draw.
- Motion is current-minus-previous NDC. It includes the captured frame MVP change, but there is no independent camera-motion decomposition or exact per-object motion for unsupported draw paths.
- Newly appearing sprites, missing prior-frame samples, invalid clip coordinates and large discontinuities are rejected or assigned lower confidence.
- No physical depth is derived from this motion history.

## Consumer status

The sidecar texture is wired into the SGSR2 call path and temporal frame-generation capture path. That wiring does not prove that a device is consuming valid temporal inputs. Runtime logs must still confirm:

1. motion_valid=true and nonzero valid-pixel coverage on consecutive frames.
2. Matching render dimensions and documented NDC sign/scale conventions.
3. Successful SGSR2 temporal pass without fallback, or an actual FG consumer submission.
4. Stable output, no ghosting/disocclusion artifacts, and acceptable GPU/CPU cost on each target device.

The current Adreno 610 runtime report exposed GLES 3.1, while the current SGSR2 implementation requires GLES 3.2. The sidecar's existence does not bypass that capability gate. Mali-G52 and Adreno 610 results must be recorded separately.

## Depth relationship

Depth remains the separate painter-order proxy. It is approximate and cannot be promoted to true scene depth. Temporal consumers must treat it as low-confidence auxiliary data, use reactive/disocclusion safeguards, and fall back to spatial upscaling when their algorithm requires real depth or when proxy validity is insufficient.

## Safety rules

- Do not infer geometric depth from Cocos z-order.
- Do not label the sidecar as complete per-pixel game motion.
- Do not enable a temporal algorithm based only on nonzero texture handles.
- Keep existing spatial upscalers and normal game rendering intact whenever a temporal input or capability check fails.
