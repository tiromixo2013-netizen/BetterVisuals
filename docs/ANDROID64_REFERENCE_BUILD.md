# Android64 Reference Build — ANGLE Black-Screen Fix

Status: USER-CONFIRMED WORKING BASELINE (2026-12-13)

## Canonical package

- File: `tiromixo2013.bettervisuals-gsr.geode`
- Mod ID: `tiromixo2013.bettervisuals-gsr`
- Packaged mod version: `2.4.7`
- Target: Geometry Dash Android `2.2081`, Android64 / ARM64, Geode 5.11.2 compatible (package minimum Geode version: 5.9.0).
- Device confirmation: Samsung Galaxy M14 4G, Snapdragon 680 / Adreno 610. User reports the black-screen problem disappeared after installing this package.
- SHA-256: `c201296ea24ab8539cd8b2d0eb99e5e44b9f25399ca39ff7dee2a76370044008`
- GitHub Actions workflow run: `49152927192`
- Geode artifact ID: `16693801941`
- Custom ANGLE runtime artifact ID: `16692809919`
- ANGLE source revision: `c760e700bbbb30f92e928f02e30e12e0e0b1876c`
- Source branch: `integration/angle-owned-arm-asr-vulkan`
- Build source commit: `8181fbd1bab6ba75cca2b4b073ac918a1a8c0b4c`

## Verified package contents

- Four custom ANGLE shared libraries are packaged: `libEGL_angle.so`, `libGLESv2_angle.so`, `libGLESv1_CM_angle.so`, and `libfeature_support_angle.so`.
- All packaged ANGLE libraries matched the custom ANGLE build artifact byte-for-byte.
- ELF inspection confirmed ARM64 / AArch64.
- Vulkan WSI acquire/present diagnostic markers are present in the packaged `libGLESv2_angle.so`.
- Both ZIP archives passed integrity checks.

## Important runtime qualification

The user-confirmed result is that the black screen disappeared. This is the accepted known-good package baseline for future work. Do not infer from the build alone that the Geometry Dash Cocos render thread was fully routed through ANGLE: the uploaded 2026-12-13 runtime log's snapshot still reports the game-thread route as SYSTEM and zero ANGLE EGL game calls at that snapshot, while the private ANGLE Vulkan probe succeeds on Adreno 610. Preserve this distinction in future validation.

## ARM ASR status

ARM Accuracy Super Resolution (ASR) is NOT integrated in this reference build. The build script explicitly reports `ANGLE_ASR_VULKAN_INTEGRATION=NOT_YET_ADDED`. Do not label ASR implemented until its source/shader integration, runtime invocation, and Android64 build/runtime validation are complete.

## Follow-up

Keep the keyboard/input issue separate and deferred; do not change it as part of accepting this graphics baseline.
