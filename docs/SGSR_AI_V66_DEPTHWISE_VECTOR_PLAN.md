# SGSR AI V66 depthwise 3x3: vectorization plan

## Current verified state

`sgsr_ai_depthwise3x3_v66_hvx()` is a correctness-first prototype:
- V66 `vrmpy` performs the 4-byte unsigned-activation by signed-weight dot products.
- The nine taps are grouped as 4 + 4 + 1 (the final group is zero-padded).
- Tap address calculation and byte packing are scalar on the Hexagon DSP.
- The host packed-arithmetic oracle models the dot-product arithmetic; it does not execute HVX.

Do not describe this kernel as a fully vectorized 3x3 stencil.

## V66 primitives confirmed by the Programmer's Reference Manual

The V66 HVX manual documents:
- `Q6_V_valign_VVR(Vu, Vv, Rt)`
- `Q6_V_vlalign_VVR(Vu, Vv, Rt)`

These align two adjacent vectors to form a byte-shifted window. The manual explicitly describes `valign` as a way to implement non-aligned vector loads using two aligned loads. This makes them suitable building blocks for horizontal left/center/right windows, provided the staging allocation guarantees both aligned loads are in bounds.

Reference: Qualcomm Hexagon V66 HVX Programmer's Reference Manual, instruction-set section on `valign` / `vlalign`.

## Proposed next kernel shape

1. Stage three source rows into a 128-byte-aligned tile with an explicit one-pixel halo on both sides. Fill out-of-image halo bytes with `input_zero_point`.
2. Load aligned vector pairs for each staged row. Use `valign` / `vlalign` to form left, center, and right byte windows. Keep every vector load within the allocated padded tile.
3. Convert the nine horizontal-window streams into three groups of four bytes per output pixel (the ninth tap is zero-padded). This is the remaining packing problem: it must use V66-supported vector shuffle/interleave operations, not scalar per-pixel tap gathering.
4. Feed the three packed vectors to the existing `vrmpyacc` accumulation, preserving corrected bias, zero-point semantics, edge behavior, and INT32 overflow checks.
5. Store only valid output lanes on the final partial block.

## Incremental implementation committed

A host-only byte-window oracle now exists at
`docs/snippets/sgsr_ai_hvx_valign_reference_test.c`. It models the documented
V66 `valign(Vu,Vv,Rt)` byte ordering for 128-byte vectors and checks offset
0/1 windows across adjacent aligned vectors. The host build script runs it
before requiring the Hexagon SDK.

This is only a verified alignment primitive model. It does not execute HVX,
does not yet pack four tap streams into each 32-bit `vrmpy` lane, and does
not replace the current scalar tap gather in the depthwise kernel.

## Required correctness gates

- Compare every output against `sgsr_ai_depthwise3x3_u8s8_ref()`.
- Cover widths 1, 2, 3, 31, 32, 33, 35, 127, 128, 129 and heights 1, 2, 7.
- Cover arbitrary input/output strides, nonzero zero-points, all four borders, and final partial vectors.
- Include randomized weights and activations plus worst-case accumulator-bound cases.
- Add a host model for the exact byte-lane packing before using the new shuffle sequence in HVX code.
- Compile with the matching V66 SDK/toolchain, then benchmark DSP cycles against both the current kernel and a scalar DSP reference.

## Explicit non-claims

No vectorized tap-packing implementation is committed yet. No V66 object, UDO package, DSP runtime test, or device benchmark is claimed. The current implementation remains the correctness baseline until the new packing path passes the gates above.
