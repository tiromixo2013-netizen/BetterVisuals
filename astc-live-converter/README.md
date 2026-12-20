# ASTC Live Converter

Independent Geode mod project stored in this subdirectory of the existing repository.

## Implemented in this branch

- Hooks `cocos2d::CCTexture2D::initWithData`.
- Calls the original Cocos upload first, so the normal texture is created before conversion begins.
- Only considers RGBA8888 input, only while the mod setting is enabled, and only when the current GLES context exposes `GL_KHR_texture_compression_astc_ldr`.
- Copies the source pixels and performs ASTC encoding on one background worker (one job in flight).
- Uses Arm ASTC Encoder **5.4.0**, pinned in CMake, with NEON and ASTC 4x4 LDR / fastest effort.
- Queues the compressed GL upload onto Geode's main-thread queue.
- The feature is disabled by default; unsupported formats/devices and busy-worker cases are skipped.

## Not release-ready yet

- No build or device test has been run in this environment. Treat this as an integration pass, not a verified working .geode.
- Only Android ARM64 is configured by this CMake target. Other CPU architectures need matching ASTC Encoder ISA targets.
- Only RGBA8888 textures are processed. RGB888, RGB565, alpha-only, ETC/PVR and other inputs stay on the original path.
- No disk/in-memory ASTC cache, cache key, report-file export, mipmap conversion, context-loss re-upload, or shutdown worker join yet. The current report is emitted to the Geode log on unload.
- Cocos' pixel-format bookkeeping still says RGBA8888 after level-zero GL storage is replaced with ASTC. This needs a dedicated compatibility pass before shipping.
- The original upload is performed first. If the ASTC GL upload reports an error, the hook attempts to restore the saved RGBA pixels with `glTexImage2D`. This fallback is still driver-dependent and must be verified on physical devices; a second GL failure is logged.
- The current worker is deliberately serialized, but the ASTC encoder context and source copy still consume memory. Large texture limits and performance need validation on low-memory phones.

## Build

Configure this directory as a standalone Geode mod with `GEODE_SDK` set. CMake fetches Arm ASTC Encoder tag `5.4.0` and builds the NEON codec target. Android NDK / Geode SDK versions must match the intended Geometry Dash installation.
