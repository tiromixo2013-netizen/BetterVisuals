# ASTC Live Converter (Geode / Android)

This is an isolated Geode mod project stored in the `astc-live-converter/`
subdirectory. It does not alter BetterVisuals' mod identity or rendering code.

## Current implementation

- Separate Geode metadata and build entry point.
- ASTC LDR capability detection through
  `GL_KHR_texture_compression_astc_ldr`.
- Master enable switch defaults to **off**.
- Runtime counters for inspected/converted/failed/fallback textures, byte
  totals, and encoder time.
- No edits to Geometry Dash asset files.

## Not integrated yet

This commit is the safe runtime foundation, **not a completed converter**.
The original Geometry Dash/Cocos2d texture creation and upload path has not
yet been intercepted. No ASTC encoding is currently performed, and the
counters remain zero until that hook and the encoder are connected.

Next integration work:
1. Add Arm ASTC Encoder as a pinned, reproducible dependency and build the
   Android ARM64 NEON encoder.
2. Hook the actual Cocos2d texture upload path and capture decoded source
   pixels before GPU upload.
3. Encode off the render thread with bounded worker count and memory.
4. Upload ASTC only when the extension is present; otherwise retain the
   original texture.
5. Add a cache keyed by source content, dimensions, format, and ASTC profile.
6. Verify context-loss handling, texture lifetime, fallback, and report output.

## Safety invariants

- Disabled: original texture path, with no conversion work.
- Unsupported device or failed conversion: original texture.
- Mod removal: no persistent changes to game assets.
- No conversion on the render thread.
