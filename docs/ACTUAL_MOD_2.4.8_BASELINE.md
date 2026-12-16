# Actual Mod 2.4.8 — Reverse-Engineering Baseline

This branch is a protected working baseline for the Android64 BetterVisuals package inspected on 2026-12-16.

## Source baseline

- Repository: `tiromixo2013-netizen/BetterVisuals`
- Source commit: `742fea000985f57813ecf0bdb54de35a20235dbf`
- Source tree: `8d42657a01992c0154f5ddc2d165a061befd41cf`
- Package metadata: Geode 5.9.0, Geometry Dash 2.2081, mod version 2.4.8.
- The `mod.json` in the package and the source metadata have the same mod identity/version and settings inventory; byte-level equality has not been asserted.

## Inspected package

- File: `tiromixo2013.bettervisuals-gsr(20261215-194952).geode`
- Size: 2,269,105 bytes
- SHA-256: `c86419b90b5bce1973c2d645066ba783b8fff150f5710b76bd74062e335241e8`

## Extracted package file hashes

| Package path | Bytes | SHA-256 |
|---|---:|---|
| `mod.json` | 12,731 | `b0292f5fe967b8865e43aa03ee93c21ec50dcce34ed95cf863336f9362f1c9e8` |
| `tiromixo2013.bettervisuals-gsr.android64.so` | 1,294,200 | `d8fbf65d2a202eda079af1d00f856e6022ff0b723b6cb25720192c66f9a1fec4` |
| `resources/tiromixo2013.bettervisuals-gsr/angle/libfeature_support_angle.so` | 220,080 | `8e4a743356418e8a955cdff00b923278f28ea786f3afe9dd83fdb0707b610930` |
| `resources/tiromixo2013.bettervisuals-gsr/angle/libGLESv2_angle.so` | 4,334,296 | `410ebaee62b0fc397130723bfe686858135dff33a86bf7b29f83ea1f1f603d92` |
| `resources/tiromixo2013.bettervisuals-gsr/angle/libGLESv1_CM_angle.so` | 211,888 | `9cc7ae97827fcc29f6bb4e1de1a6fa8a56a8c91d1ffc186814f976ec402d3b59` |
| `resources/tiromixo2013.bettervisuals-gsr/angle/libEGL_angle.so` | 203,696 | `72e2b7ef0e01da3aa7e458b29f88e93d665fd12f20a1248cb527c8b29c96352a` |

## Important packaging detail

The source tree has the ANGLE runtime staging script at `tools/stage_angle_runtime.sh`. It fetches pinned AOSP ANGLE ARM64 prebuilts at revision `5357b786820c7024f1a157c949b27c4d862e1087`; the four runtime shared libraries are generated into the package during Android64 packaging and are not checked into the source `resources/` directory at this baseline. The archive's extracted ANGLE binaries are recorded above and must remain the reference copies during integration.

## Vulkan/ANGLE audit guardrails

- Do not rebuild or replace the ANGLE runtime as part of the technology-manager work.
- Do not create a second VkDevice, queue, or swapchain.
- Do not route a failed Vulkan technology back through GLES.
- Keep the existing Cocos/ANGLE presentation path intact.
- Implement technology execution using native Vulkan/SPIR-V; no GLES shader translation.
- Before connecting a technology, prove the resource-sharing and synchronization route available from the actual embedded ANGLE binaries.
- This document records inspection only. It does not claim Arm ASR Vulkan is integrated or runtime-tested.

## Branch purpose

All subsequent resource-manager, Vulkan interop, and technology migrations should be committed after this baseline, in small independently buildable commits. The original source commit remains the parent of this branch's first audit commit.


## Build artifact preservation warning

The source workflow on this branch currently runs `tools/stage_angle_runtime.sh` for Android64. That script downloads a different pinned AOSP ANGLE runtime revision (`5357b786820c7024f1a157c949b27c4d862e1087`) into `resources/angle`. It does **not** reproduce the four ANGLE binary hashes recorded from the inspected actual mod package above.

Therefore, although the Android64 CI build at commit `75500b4f9564a8c10a17d173e837f08a3109a647` completed successfully, its artifact is **not approved for installation** and must not be represented as preserving the user's actual ANGLE runtime. The next packaging correction must package the exact audited runtime binaries, or otherwise prove byte-identical preservation, before a Geode artifact is delivered.
