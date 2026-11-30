# SGSR AI — portable accelerator backends

## Goal

Keep one trained SGSR-AI model contract and one image-quality reference while allowing device-specific execution adapters. Portability means sharing the model/core and dispatch contract; it does **not** mean one vendor binary or one UDO runs on every chipset.

The backend boundary is defined in `docs/snippets/sgsr_ai_backend_contract.hpp`. Vendor SDK headers stay inside their adapter targets. The core exchanges explicit tensor metadata and receives diagnostics describing the backend that actually executed.

## Backend routes

| Backend ID | Target | Integration route | Enablement rule |
|---|---|---|---|
| `QualcommHexagonV66Hvx` | Snapdragon SM6225 / Hexagon V66 | Existing direct HVX kernels, then a QAIRT / AI Engine Direct V66 UDO adapter | Keep experimental until matching SDK UDO, DSP execution and output handoff are proven on the target firmware |
| `QualcommQnnHexagon` | Supported Qualcomm Hexagon devices | Qualcomm AI Engine Direct / QAIRT Hexagon backend | Runtime must expose the backend and support every graph operator and quantization used |
| `QualcommQnnAdreno` | Supported Qualcomm Adreno devices | Qualcomm AI Engine Direct GPU backend | Use only where the installed QAIRT/runtime exposes the GPU backend; do not assume it exists on every Snapdragon |
| `MediaTekNeuroPilotNpu` | MediaTek devices with an accessible APU/MDLA/VPU path | NeuroPilot / device-supported vendor runtime adapter | Probe actual runtime, accelerator and operator coverage; do not infer an NPU from the MediaTek brand or GPU model |
| `ArmEthosNpu` | Devices exposing a supported Arm Ethos runtime | Arm/vendor delegate adapter | Ethos-U/N support is SKU, firmware and integration dependent; no generic Android NPU access is assumed |
| `SamsungExynosEnn` | Supported Exynos devices | Samsung ENN adapter | Optional vendor adapter; require ENN runtime and a supported Exynos target |
| `VulkanCompute` | Vulkan-capable Android GPUs (including supported Mali/Adreno) | Vulkan compute adapter | Query physical-device features, storage formats, limits and shader support before enabling |
| `GlesFragment` | GLES 3.x devices | Existing GLES fragment/FBO path | Portable GPU fallback; fragment shaders only, no assumption of GLES compute |
| `CpuReference` | Any compatible CPU | Correctness/reference implementation | Explicit fallback only; diagnostics must report it as CPU inference |

## Dispatch policy

1. Build only adapters whose SDK/runtime is available for the target build.
2. Probe the live device and runtime at startup. A chipset string alone is not proof.
3. Reject an adapter unless it supports the required INT8/Luma format, all required operators, dimensions and memory contract.
4. Select the highest-priority eligible backend. Keep the preference configurable for benchmarking.
5. If the selected adapter fails initialization or execution, report the failure and select another eligible adapter only through an explicit fallback transition. Never label CPU inference as DSP/NPU/GPU inference.
6. Record backend ID, runtime/device identity, operator coverage, precision, execution count, latency, fallback reason and buffer-transfer mode for every test session.

## Model and data portability

- Train/finetune and validate the model once against a canonical reference; export/quantize separately for each runtime.
- Preserve identical scale/zero-point semantics and output dimensions across adapters.
- Vendor compilers may partition or reject unsupported operators. A backend is eligible only when the complete SGSR-AI graph is covered, or when any partition boundary is explicit and separately measured.
- Do not assume shared DSP/GPU/NPU memory. Report zero-copy only after proving the exact allocation/import path; otherwise account for staging copies and their cost.
- Keep bounded tiles and reusable scratch buffers. VTCM, GPU-local memory and vendor-managed heaps are backend-specific optimizations, not a universal shared cache.
- Final image presentation remains a separate GLES integration step. An inference backend is not considered connected to the displayed frame until its output is sampled by the renderer and verified by a sequence/readback test.

## Current target policy

### Samsung Galaxy M14 4G — Snapdragon 680 / SM6225

- Keep the direct Hexagon V66 HVX route as the target-specific experimental path.
- QNN Hexagon and QNN Adreno are separate optional adapters, not assumed available. Check the exact QAIRT release and firmware support before enabling.
- GLES fragment remains the broadly usable GPU route.
- Vulkan is opt-in only after runtime feature probing and shader validation.
- Do not claim HTP availability merely because the device has Hexagon V66.

### Samsung Galaxy A05 — Helio G85 / Mali-G52

- Do not assume MDLA/APU/VPU availability to third-party apps.
- Probe NeuroPilot/vendor runtime first; otherwise use Vulkan if supported, then GLES fragment.
- CPU reference remains available for correctness and explicit fallback reporting.

## Implementation status

This change adds the backend IDs, capability contract, selection gate and platform integration plan. It does **not** add vendor SDK binaries, implement the vendor adapters, train/export model weights, build a V66 UDO, or prove DSP/NPU-to-GLES memory sharing. Those remain separate implementation and device-validation tasks.

## References

- Qualcomm AI Engine Direct SDK: https://www.qualcomm.com/developer/software/qualcomm-ai-engine-direct-sdk
- Qualcomm QAIRT overview and target/toolchain matrix: https://docs.qualcomm.com/nav/home/QNN_general_overview.html?product=924033590759186372
- ExecuTorch Qualcomm backend overview: https://android.googlesource.com/platform/external/executorch/+/ef1a3e500aa995c6517ef84b03ef83deb307691b/docs/source/backends-qualcomm.md
