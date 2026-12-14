# SGSR AI renderer integration contract

Target branch: `feature/gles-fg-2-smart-frame-pacing`

## Decision

SGSR AI is a separate upscale method, not a replacement or alias for SGSR1.
The current SGSR1 renderer remains independently selectable and unchanged.
Do not chain SGSR1 after SGSR AI by default: the AI path must produce the
requested native output dimensions itself. An optional post-sharpen stage may
be evaluated later, but it must not be labeled Qualcomm GSR unless it uses
the verified Qualcomm implementation and is separately benchmarked.

## Exact insertion point

The live presentation path is in `src/main.cpp`, inside
`renderSceneWithPostProcessing()`:

1. The game scene is captured into `g_postProcessPipeline` at
   `internalWidth x internalHeight`.
2. Optional post-process effects run on the captured texture.
3. The final presentation branch binds the caller framebuffer and native
   viewport (`width x height`).
4. The selected upscaler consumes `sourceTexture` and must write the final
   image to that caller framebuffer.

SGSR AI belongs beside the existing SGSR1/SGSR2/MWSR branches in step 4.
It must not run after the caller framebuffer has already been presented,
must not read pixels back to the CPU, and must not alter the caller viewport.

## Required renderer contract

A future `SgsrAiRenderer` may expose:

- `prepare(inputWidth, inputHeight, outputWidth, outputHeight)`
- `apply(sourceTexture, inputWidth, inputHeight, outputWidth, outputHeight)`
- `reset()`
- explicit capability/status reporting (DSP runtime, UDO, model, buffer bridge)

The renderer must return failure unless every required stage is genuinely
available. On failure, the caller uses the existing GLES render-scale fallback
and logs one precise reason. No CPU inference fallback may be reported as AI.

## DSP/GLES ownership

- CPU: lifecycle, buffer descriptors, synchronization, dispatch only.
- Hexagon V66/HVX: INT8 neural inference through a built and validated UDO.
- GLES 3.2 / Adreno: consume the completed DSP output texture/buffer, perform
  chroma reconstruction/compositing, and present at native output size.
- DSP-to-GLES sharing must use a path proven on the target Android 15 firmware.
  Do not assume direct HVX-to-Adreno cache visibility, zero-copy, or coherent
  caches. If the supported bridge requires a copy, measure and document it.
- The current reference fragment shader is not a renderer and must not be
  activated until its input format, range, transfer function, and textures
  are supplied by a real capture path.

## Temporal gate

Temporal fusion remains disabled until a real GPU motion-vector texture and
confidence/occlusion handling are produced for the captured scene. The current
per-sprite CPU position history is not a substitute for a dense GPU motion
field. Do not pass it to the temporal shader as if it were one.

## SGSR1 coexistence

- `UpscaleMethod::Sgsr` remains the existing Qualcomm SGSR1 selection.
- SGSR AI must receive a distinct enum/configuration value and distinct
  renderer instance only after the UDO and buffer bridge are implemented.
- Switching between SGSR1 and SGSR AI must reset only the inactive renderer's
  transient resources; it must not mutate SGSR1 shader code or settings.
- Do not run SGSR1 as a second spatial upscale after SGSR AI. Native-resolution
  output is the terminal result.

## Current implementation status (2026-11-30)

This document records the verified integration boundary. The repository does
not yet contain a complete trained temporal-luma model, calibrated INT8
weights, complete V66 UDO operators, Android DSP-to-GLES bridge, or a wired
SGSR AI renderer. Therefore SGSR AI is not exposed as a working game setting
and no build/device test is claimed.

## Acceptance checklist

- [ ] V66 UDO builds with the matching Qualcomm SDK/runtime and executes on
      Hexagon (profiling evidence required).
- [ ] All model operators, quantization, tile halo, and border behavior pass
      numerical reference tests.
- [ ] DSP output buffer is synchronized and imported/consumed by GLES on the
      actual Android 15 target.
- [ ] Native-resolution GLES presentation works without CPU pixel readback.
- [ ] Temporal mode stays off unless dense motion/confidence textures validate.
- [ ] SGSR1 continues to work independently and unchanged.
- [ ] Frame time, power, thermals, memory traffic, and image quality are
      measured on the Samsung M14 4G before performance claims.
