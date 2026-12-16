## 2.4.6

- Package the pinned Android ARM64 ANGLE Vulkan runtime in the standard Android64 build.
- Fix leading whitespace before explicit GLSL #version directives so SGSR2 shaders compile correctly.
- Define the missing NIS HLSL compatibility macro for the GLES shader port.
- Automatically stop frame capture and interpolation on a GL context after repeated GPU budget failures.

## 2.4.4

- Replaced the experimental AQR-4 custom reconstruction path with the open-source MWSR spatial upscaler.
- Added independent MWSR quality presets and retained SGSR 1 as the on-device comparison baseline.
- Added premultiplied-alpha-safe compositing and a linear fallback when GLES 3.0 or MWSR shader compilation is unavailable.
- MWSR performance is not assumed: use Android GPU diagnostics to compare it with SGSR 1 on the target device.

## 2.4.2

- Added experimental UltraScale2D, a dedicated four-sample diagonal edge-directed reconstruction shader operating at integer-reduced render resolutions, separate from FSR Lite.
- Added Integer Scaling with Native 1x, Performance 2x, and Ultra Performance 3x presets.
- Uses exact nearest-neighbour integer output dimensions and centered remainder borders.
- Keeps the existing FSR 1, FSR Lite, SGSR 1, frame-pacing, and frame-generation paths separate.

# Changelog

## 2.4.1

- Added Qualcomm Snapdragon Game Super Resolution 1 with its own quality preset.
- Added independent Android Frame Pacing and Low Latency swap-interval requests.
- Clarified that Frame Generation currently creates a midpoint texture but does not yet present it as an extra display frame.


## 2.3.2

- (hopefully) fixed solid textures after disabling the mod in pause menus and other bugs

## 2.3.1

- Added Node IDs to dependencies (fixed crash in pause menus)

## 2.3.0

- Added Supersampling Anti-Aliasing

## 2.2.1

- Added mobile device support for fullscreen effects

## 2.2.0

- Added invert and flip shaders
- Made pause menu buttons toggleable

## 2.1.1

- New default settings
- Mod about page improvements

## 2.1.0

- Added Bilinear Interpolation as an upscale method
- Added back full scene post-processing for non-iOS devices
- Made FSR 1 sharpness customizable

## 2.0.0

- Added master settings and render scale
- Added a button inside pause menus to open mod settings
- Added AMD FidelityFX FSR 1 (EASU) as an upscale method
- Fixed crash when changing fullscreen/windowed mode
- The mod now only works while in a level and the editor
- Optimized bloom

## 1.4.0

- Made bloom customizable and prettier

## 1.3.1

- New metadata for release

## 1.3.0

- Switched post-processing to scene visits

## 1.2.0

- Faster stacked effects with a single-copy renderer
- Fixed scaling, fullscreen, and cross-platform rendering

## 1.1.0

- Made stacked shaders run faster with ping-pong rendering
- Cleaned up the renderer to reduce unnecessary GPU work

## 1.0.0

- Initial release
