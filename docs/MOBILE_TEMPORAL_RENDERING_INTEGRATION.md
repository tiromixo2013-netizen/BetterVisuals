# Mobile Temporal Rendering Integration Audit

Status: research/integration gate; no new renderer is advertised as implemented by this document.

## Preserve existing behavior

- Keep UltraScale UER, UerSpdRenderer, its settings, shader files, checks, and fallback path intact.
- Keep NIS, SGSR1, MWSR, FSR1, FSR Lite, Nearest, and Bilinear available as they are today.
- Do not replace the current GLES frame-interpolation renderer until a separately selectable replacement passes device tests.
- Do not expose an algorithm in the user-facing method list until its renderer is compiled, selected, and exercised.

## Frame generation target: Mob-FGSR adapted

The upstream Mob-FGSR implementation is not a drop-in GLES 3.1 module. Its documented pipeline expects color, depth, and motion-vector inputs and an OpenGL 4.3-class environment. Geometry Dash's current capture path supplies color history, not verified engine depth and motion-vector attachments.

A GLES adaptation therefore needs an explicit input adapter and a separately named implementation, **Mob-FGSR Adapted**. It must not be represented as the upstream implementation unchanged.

Input acquisition order:
1. Prefer CPU-side game/object transforms or other engine state already available during the frame.
2. Only if that is unavailable, evaluate a low-resolution CPU motion/depth estimator over existing frame data.
3. Do not use synchronous per-frame `glReadPixels` readback.
4. Label image-derived depth as estimated depth, never as engine depth.

CPU budget:
- Measure estimator CPU time against the frame budget.
- Hard ceiling: 5% CPU utilization attributable to estimation.
- If the ceiling is exceeded, reduce estimator resolution/frequency; if still exceeded, disable generated frames and present the real frame.
- Include copies, synchronization, and input preparation in the budget; CPU-only estimation is not zero-cost.

Multiplier policy:
- Preserve x2, x3, and x4 selections.
- x3/x4 must be adaptive: drop generated frames when confidence, GPU time, or presentation deadline is insufficient.
- Never delay a real frame to preserve a generated-frame multiplier.

Rollout:
- Keep the existing GLES FG implementation as fallback behind the current setting.
- Add Mob-FGSR Adapted as an independent opt-in path only after its GLES shaders, input adapter, presentation integration, and source checks exist.
- Switch the default/replacement only after Android ARM64 CI and on-device testing confirm correct output and pacing.

## Upscaling integration gates

The shared sharpness and shared quality preset remain global controls. Each algorithm must implement the shared values in its own actual reconstruction path; a UI entry alone is not implementation.

| Method | Current integration status | Required work before enabling |
|---|---|---|
| NIS | Existing renderer; user-reported working | Preserve and regression-test |
| SGSR1 | Existing renderer | Preserve and regression-test |
| MWSR | Existing renderer | Preserve and regression-test |
| FSR1 | Existing renderer | Preserve and regression-test |
| FSR Lite | Existing renderer | Preserve and regression-test |
| UltraScale UER | Existing renderer; explicitly retained | Preserve UER + SPD checks |
| SGSR2 | Not integrated | Port shader/API requirements to GLES 3.1; supply valid depth, motion, history and jitter inputs or document a reduced spatial mode honestly |
| Arm ASR | Not integrated | Verify upstream license/NOTICE; port GLES 3.2 integration to target GLES; provide temporal inputs |
| Mob-SS | Not integrated | Port the research implementation to GLES/mobile C++; replace unavailable CUDA/DirectX dependencies; supply temporal inputs |
| Nearest / Bilinear | Existing baseline paths | Preserve as fallbacks |

Do not silently downgrade a temporal method to a spatial approximation while retaining the temporal method's name.

## Shared preset and sharpness contract

- Keep one preset selector and one sharpness slider for all upscalers.
- Presets select source-resolution ratios; each renderer receives the same resolved input dimensions.
- Custom continues to use Render Scale.
- Sharpness must be consumed by the selected renderer or a measured shared post-reconstruction pass. If a method cannot support it, expose that limitation rather than silently ignoring the setting.
- Keep AMD CAS as a separate optional control.

## Licensing and attribution

- Mob-FGSR upstream is licensed CC BY-NC 4.0. Any copied or adapted upstream code must retain attribution and comply with the non-commercial restriction and share-alike/notice obligations that apply to the actual material. Do not vendor code until distribution/use compatibility is confirmed.
- Verify the exact LICENSE and NOTICE files for SGSR2, Arm ASR, and Mob-SS before copying shaders or implementation code. A public repository is not automatically permissively licensed.

## Acceptance tests

1. Android ARM64 release build succeeds.
2. Existing UER, UER-SPD, NIS, SGSR1, MWSR, FSR1, and FSR Lite checks remain enabled.
3. No new method appears as selectable until its renderer compiles and dispatches successfully.
4. No per-frame synchronous GPU readback is introduced.
5. Estimator overhead remains within the 5% CPU ceiling; otherwise generated frames are disabled.
6. x2/x3/x4 never block or postpone real frames; late generated frames are dropped.
7. Test transparency/alpha edges, fast motion, static scenes, scene transitions, and camera movement.
8. Record GPU time, CPU time, frame time, 1% low, dropped generated frames, and pacing variance on target devices.
