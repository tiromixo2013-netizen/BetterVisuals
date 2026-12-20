# ASTC Live Converter

Independent Geode mod project stored in this subdirectory of the existing repository.

## Implemented in this branch

- Hooks `cocos2d::CCTexture2D::initWithData`.
- Calls the original Cocos upload first, so the normal texture is created before conversion begins.
- Only considers RGBA8888 input, only while the mod setting is enabled, and only when the current GLES context exposes `GL_KHR_texture_compression_astc_ldr`.
- Supports ASTC LDR 4x4 and 6x6 blocks.
- Adaptive mode (enabled by default when the master feature is enabled) analyzes adjacent RGBA samples, including alpha transitions. Textures with a conservative edge ratio above the threshold use 4x4; smooth textures at least 64x64 may use 6x6. This is a content heuristic, not semantic recognition of backgrounds, UI, sprites, or particles.
- Disable **Adaptive ASTC 4x4 / 6x6** to force 4x4 for every eligible texture.
- Performs analysis and encoding on one detached, serialized background worker (one job in flight); GL upload is queued to the main thread.
- Uses Arm ASTC Encoder **5.4.0**, pinned in CMake, with NEON and `ASTCENC_PRE_FASTEST` effort.
- Uses the matching GL internal format for each block size. Cocos metadata uses separate private sentinels for 4x4 and 6x6; the bits-per-pixel accessor reports 8 and 4 respectively (4 is the integer approximation for 6x6's 3.56 bpp).
- Disk-cache keys include dimensions, source pixels, codec/config version, and selected block size, so 4x4 and 6x6 entries cannot collide.
- If ASTC upload fails, attempts to restore the original RGBA pixels.
- Optional disk cache and conversion report are available in Geode settings. The report records 4x4 and 6x6 upload counts.

## Important limitations

- This is still experimental. A successful Android64 build does not prove correct rendering, lifecycle safety, visual quality, or performance on a physical device.
- Only Android ARM64 is configured. Only RGBA8888 textures are processed; RGB888, RGB565, alpha-only, ETC/PVR, mipmapped textures, and other formats remain on the original path.
- The edge heuristic is intentionally conservative but cannot know the semantic role of a texture. Inspect screenshots and reports before relying on 6x6 for a particular asset class.
- No in-memory cache, mipmap conversion, context-loss re-upload, cache size/eviction policy, or automated device validation yet.
- The Cocos pixel-format sentinels are private compatibility shims and all code paths that inspect raw pixel format metadata still require runtime validation.
- The detached worker and queued main-thread callback still need lifecycle testing on the target Geode/GD build. Disabling the feature prevents pending uploads but does not cancel an encode already in progress.
- The original upload is performed first. RGBA restoration after an ASTC GL error is driver-dependent and must be verified on physical devices.

## Build

Configure this directory as a standalone Geode mod with `GEODE_SDK` set. CMake fetches Arm ASTC Encoder tag `5.4.0` and builds the NEON codec target. Android NDK / Geode SDK versions must match the intended Geometry Dash installation.
