# Motion Vector GPU Atlas Design (Geometry Dash 2.2081)

## Verified engine interfaces

The Geode Cocos headers expose the pieces needed to prototype a sidecar stream without rewriting Cocos source:

- `CCSprite::getTextureAtlas()` identifies the atlas used by a batched sprite.
- `CCSprite::getAtlasIndex()` identifies the exact quad slot.
- `CCTextureAtlas::getQuads()` and `getTotalQuads()` expose the CPU quad array and valid slot count.
- `CCTextureAtlas::m_pBuffersVBO[0]` is the atlas vertex VBO; `m_pBuffersVBO[1]` is its index VBO.
- `CCTextureAtlas::drawNumberOfQuads(...)` is the draw boundary for atlas geometry.
- `CCNode::getShaderProgram()` / `setShaderProgram()` and `CCGLProgram::initWithVertexShaderByteArray`, `addAttribute`, `link` permit a custom compatible program.

These interfaces are present in the Geode Cocos headers and Geometry Dash 2.2081 bindings. They establish feasibility of a plugin-side prototype, not proof that every game batch can safely be replaced.

## Proposed single-pass data path

1. At the batch draw boundary, obtain the atlas, its current quad count, and the batch MVP used for this draw.
2. Build a sidecar previous-clip-position stream with four `vec4` values per atlas quad. Use the same atlas slot as `getAtlasIndex()`; never key temporal history by an unstable draw-order index alone.
3. Update the sidecar only when atlas capacity/count changes or when a tracked quad changes. Use a dynamic GLES buffer first; persistent mapping is a separate optional optimization and must be capability-gated.
4. Bind the sidecar as an additional vertex attribute (attribute index 3) while the atlas draw is active. Preserve the engine's position, color, UV, index, texture, blend, and ordering state.
5. Use a batch-compatible vertex shader retaining the standard Cocos position/color/UV behavior and additionally exporting current and previous clip positions.
6. Write scene color and motion to separate attachments in the same draw via MRT. Restore the original shader and GL state after the draw.

The sidecar should contain previous clip coordinates, not only previous local positions. This accounts for camera/projection movement. For 2D orthographic rendering, interpolated clip coordinates can provide screen-space velocity; perspective paths require perspective-correct reconstruction and validation.

## Hard gates before implementation is enabled

- Confirm Geometry Dash's actual GLES context version and `GL_EXT_draw_buffers` / GLES 3 MRT support at runtime.
- Confirm the active default sprite shader variant and exact attribute indices/stride on Android.
- Confirm whether the active capture target can use a shader-readable depth texture while preserving stencil behavior. The current render target's depth-stencil renderbuffer is not itself a sampleable depth input.
- Validate atlas reordering, insertion/removal, capacity growth, hidden descendants, nested batch transforms, texture changes, blend modes, and context loss.
- Verify that the extra attribute is active in the linked program and that the sidecar VBO is rebound after any engine VAO setup. Do not assume attribute state survives Cocos VAO binding.
- Keep temporal capture disabled by default until all validation passes. No CPU rasterizer, `glReadPixels`, guessed depth from z-order, or fake velocity texture.

## Important constraints

- A motion attachment alone does not satisfy SGSR2 or Arm ASR: both also need correct depth, jitter/history handling, and their expected velocity conventions.
- Geometry Dash's `zOrder` is draw ordering, not geometric depth.
- A separate motion draw pass is not the target path; prefer MRT in the original sprite draw so geometry is not submitted twice.
- If a batch uses a custom game shader, do not overwrite it blindly. The integration must preserve or explicitly reject unsupported shader variants.
- Do not enable the prototype on Adreno 610 until GPU cost, correctness, and visual output are measured.

## Current status

CPU-side history and atlas-quad lookup exist, but no sidecar GPU stream, compatible batch shader, MRT velocity output, or sampleable scene depth is implemented. The capture gate remains off. Existing spatial upscalers remain unchanged.
