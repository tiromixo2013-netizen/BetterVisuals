# ASTC Live Converter

Independent Geode mod project stored in this subdirectory of the existing repository.

## Implemented in this branch

- Hooks `cocos2d::CCTexture2D::initWithData`.
- Calls the original Cocos upload first, so the normal texture is created before conversion begins.
- Only considers RGBA8888 input, only while the mod setting is enabled, and only when the current GLES context exposes `GL_KHR_texture_compression_astc_ldr`.
- Copies source pixels and performs ASTC encoding on one detached, serialized background worker (one job in flight). Geode 5.x has no `Unloaded` mod event; the loaded binary remains resident for the game process lifetime, so queued main-thread callbacks do not outlive a runtime DLL unload.
- Uses Arm ASTC Encoder **5.4.0**, pinned in CMake, with NEON and ASTC 4x4 LDR / fastest effort.
- Queues the compressed GL upload onto Geode's main-thread queue.
- The feature is disabled by default; unsupported formats/devices and busy-worker cases are skipped.
- Optional disk cache uses a content-and-dimensions key and stores encoded blocks under the mod save directory. Cache is enabled by default and can be disabled in settings.
- Writes `astc-report.txt` into the mod save directory on Geode `DataSaved` when report collection is enabled.

## Not release-ready yet

- No build or device test has been run in this environment. Treat this as an integration pass, not a verified working .geode.
- Only Android ARM64 is configured by this CMake target. Other CPU architectures need matching ASTC Encoder ISA targets.
- Only RGBA8888 textures are processed. RGB888, RGB565, alpha-only, ETC/PVR and other inputs stay on the original path.
- No in-memory cache, mipmap conversion, context-loss re-upload, cache size/eviction policy, or automated device validation yet. The report is written to the Geode log and `astc-report.txt` on unload.
- Cocos has no native ASTC pixel-format enum. The mod now assigns a private enum sentinel (`10`) after a successful ASTC upload and overrides `bitsPerPixelForFormat` / `stringForFormat` to report ASTC 4x4 (8 bits per pixel). This is a compatibility shim; all other Cocos code paths that may inspect the raw enum still require runtime validation.
- The original upload is performed first. If the ASTC GL upload reports an error, the hook attempts to restore the saved RGBA pixels with `glTexImage2D`. This fallback is still driver-dependent and must be verified on physical devices; a second GL failure is logged.
- The encoder worker is detached and permits only one in-flight job. The source copy, encoder context, and queued upload still consume memory. Geode's current mod lifecycle does not provide a runtime unload callback; disabling the setting prevents pending uploads, while process shutdown terminates the worker with the game. This behavior still needs an on-device lifecycle test.

## Build

Configure this directory as a standalone Geode mod with `GEODE_SDK` set. CMake fetches Arm ASTC Encoder tag `5.4.0` and builds the NEON codec target. Android NDK / Geode SDK versions must match the intended Geometry Dash installation.
