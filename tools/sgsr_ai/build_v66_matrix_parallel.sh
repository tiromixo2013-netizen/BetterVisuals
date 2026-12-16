#!/usr/bin/env bash
# Parallel SGSR-AI V66 build matrix.
# Host arithmetic oracles and V66 object compilation are independent build lanes.
# This deliberately stops before UDO packaging/runtime: those require the exact
# target QAIRT/AI Direct SDK and a device-side registration/inference test.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="${SGSR_AI_V66_OUTPUT_DIR:-$ROOT/build/sgsr-ai-v66-matrix}"
HOST_OUT="$OUT/host"
DSP_OUT="$OUT/dsp"
LOG_OUT="$OUT/logs"
mkdir -p "$HOST_OUT" "$DSP_OUT" "$LOG_OUT"

HOST_CC="${CC:-cc}"
HOST_PIDS=()
DSP_PIDS=()
FAIL=0

run_host() {
  local name="$1"; shift
  (
    set -euo pipefail
    "$@"
  ) >"$LOG_OUT/$name.log" 2>&1 &
  HOST_PIDS+=("$!")
}

run_dsp() {
  local name="$1"; shift
  (
    set -euo pipefail
    "$@"
  ) >"$LOG_OUT/$name.log" 2>&1 &
  DSP_PIDS+=("$!")
}

wait_lane() {
  local lane="$1"; shift
  local -n pids="$lane"
  local i=0
  for pid in "${pids[@]}"; do
    if wait "$pid"; then
      echo "[PASS] $lane job $i"
    else
      echo "[FAIL] $lane job $i (see $LOG_OUT)"
      FAIL=1
    fi
    i=$((i + 1))
  done
}

echo "[SGSR-AI] Launching independent host correctness builds..."
run_host "host_pw4" bash -c '"$1" -std=c11 -O2 -Wall -Wextra -Werror "$2" -o "$3" && "$3"' _ "$HOST_CC" "$ROOT/docs/snippets/sgsr_ai_pw4_reference_test.c" "$HOST_OUT/pw4_test"
run_host "host_pw4x4" bash -c '"$1" -std=c11 -O2 -Wall -Wextra -Werror "$2" -o "$3" && "$3"' _ "$HOST_CC" "$ROOT/docs/snippets/sgsr_ai_pw4x4_reference_test.c" "$HOST_OUT/pw4x4_test"
run_host "host_depthwise" bash -c '"$1" -std=c11 -O2 -Wall -Wextra -Werror "$2" "$3" -o "$4" && "$4"' _ "$HOST_CC" "$ROOT/docs/snippets/sgsr_ai_depthwise3x3_reference.c" "$ROOT/docs/snippets/sgsr_ai_depthwise3x3_reference_test.c" "$HOST_OUT/depthwise_test"
run_host "host_depthwise_hvx_layout" bash -c '"$1" -std=c11 -O2 -Wall -Wextra -Werror "$2" "$3" -o "$4" && "$4"' _ "$HOST_CC" "$ROOT/docs/snippets/sgsr_ai_depthwise3x3_reference.c" "$ROOT/docs/snippets/sgsr_ai_depthwise3x3_hvx_reference_test.c" "$HOST_OUT/depthwise_hvx_layout_test"
run_host "host_valign" bash -c '"$1" -std=c11 -O2 -Wall -Wextra -Werror "$2" -o "$3" && "$3"' _ "$HOST_CC" "$ROOT/docs/snippets/sgsr_ai_hvx_valign_reference_test.c" "$HOST_OUT/valign_test"
run_host "host_backend_contract" bash -c '"$1" -std=c++14 -O2 -Wall -Wextra -Werror "$2" -o "$3" && "$3"' _ "${CXX:-c++}" "$ROOT/docs/snippets/sgsr_ai_backend_contract_test.cpp" "$HOST_OUT/backend_contract_test"

if [[ -z "${HEXAGON_SDK_ROOT:-}" || -z "${HEXAGON_TOOLS_ROOT:-}" ]]; then
  wait_lane HOST_PIDS
  echo "[SKIP] V66 object lane: set HEXAGON_SDK_ROOT and HEXAGON_TOOLS_ROOT (V66 SDK 4.1.0 / Tools 8.4.06)."
  if [[ "$FAIL" -ne 0 ]]; then exit 1; fi
  echo "[SGSR-AI] Host lane complete; DSP lane not run. No UDO/runtime claim."
  exit 0
fi

[[ -d "$HEXAGON_SDK_ROOT" && -d "$HEXAGON_TOOLS_ROOT" ]] || {
  echo "ERROR: SDK/tools path does not exist." >&2
  exit 2
}
HEXAGON_CLANG="${HEXAGON_CLANG:-$HEXAGON_TOOLS_ROOT/Tools/bin/hexagon-clang}"
[[ -x "$HEXAGON_CLANG" ]] || HEXAGON_CLANG="$HEXAGON_TOOLS_ROOT/bin/hexagon-clang"
[[ -x "$HEXAGON_CLANG" ]] || { echo "ERROR: hexagon-clang not found." >&2; exit 2; }

echo "[SGSR-AI] Launching independent V66 HVX object builds..."
run_dsp "dsp_pw4" "$HEXAGON_CLANG" -c -O3 -mv66 -mhvx -mhvx-length=128B -fno-strict-aliasing "$ROOT/docs/snippets/sgsr_ai_hvx_pw4_v66.c" -o "$DSP_OUT/sgsr_ai_hvx_pw4_v66.o"
run_dsp "dsp_pw4x4" "$HEXAGON_CLANG" -c -O3 -mv66 -mhvx -mhvx-length=128B -fno-strict-aliasing "$ROOT/docs/snippets/sgsr_ai_hvx_pw4x4_v66.c" -o "$DSP_OUT/sgsr_ai_hvx_pw4x4_v66.o"
run_dsp "dsp_depthwise3x3" "$HEXAGON_CLANG" -c -O3 -mv66 -mhvx -mhvx-length=128B -fno-strict-aliasing "$ROOT/docs/snippets/sgsr_ai_depthwise3x3_hvx_v66.c" -o "$DSP_OUT/sgsr_ai_depthwise3x3_hvx_v66.o"

wait_lane HOST_PIDS
wait_lane DSP_PIDS
if [[ "$FAIL" -ne 0 ]]; then
  echo "[SGSR-AI] One or more matrix jobs failed. Inspect $LOG_OUT."
  exit 1
fi

{
  echo "build_matrix=sgsr-ai-v66"
  echo "hexagon_sdk_root=$HEXAGON_SDK_ROOT"
  echo "hexagon_tools_root=$HEXAGON_TOOLS_ROOT"
  echo "hexagon_clang=$HEXAGON_CLANG"
  "$HEXAGON_CLANG" --version | head -n 1
  echo "host_lane=passed"
  echo "dsp_object_lane=passed"
  echo "udo_package=not-built"
  echo "device_dsp_execution=not-tested"
  echo "gles_image_handoff=not-proven"
} > "$OUT/build_manifest.txt"

echo "[SGSR-AI] PASS: host oracle lane and V66 object lane completed."
echo "[SGSR-AI] This is not a UDO package, model inference, or device image proof."
