#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
KERNEL="$ROOT/docs/snippets/sgsr_ai_hvx_pw4_v66.c"
KERNEL_4X4="$ROOT/docs/snippets/sgsr_ai_hvx_pw4x4_v66.c"
REFERENCE="$ROOT/docs/snippets/sgsr_ai_pw4_reference_test.c"
REFERENCE_4X4="$ROOT/docs/snippets/sgsr_ai_pw4x4_reference_test.c"
OUT="${SGSR_AI_V66_OUTPUT_DIR:-$ROOT/build/sgsr-ai-v66}"
mkdir -p "$OUT"

echo "[SGSR-AI] Running host-side packed INT8 reference checks..."
HOST_CC="${CC:-cc}"
"$HOST_CC" -std=c11 -O2 -Wall -Wextra -Werror "$REFERENCE" -o "$OUT/sgsr_ai_pw4_reference_test"
"$HOST_CC" -std=c11 -O2 -Wall -Wextra -Werror "$REFERENCE_4X4" -o "$OUT/sgsr_ai_pw4x4_reference_test"
"$OUT/sgsr_ai_pw4x4_reference_test"
"$OUT/sgsr_ai_pw4_reference_test"

: "${HEXAGON_SDK_ROOT:?Set HEXAGON_SDK_ROOT to the Qualcomm Hexagon SDK 4.1.0 installation}"
: "${HEXAGON_TOOLS_ROOT:?Set HEXAGON_TOOLS_ROOT to the matching V66 Hexagon Tools 8.4.06 directory}"

if [[ ! -d "$HEXAGON_SDK_ROOT" || ! -d "$HEXAGON_TOOLS_ROOT" ]]; then
    echo "ERROR: SDK or tools directory does not exist." >&2
    exit 2
fi

HEXAGON_CLANG="${HEXAGON_CLANG:-$HEXAGON_TOOLS_ROOT/Tools/bin/hexagon-clang}"
if [[ ! -x "$HEXAGON_CLANG" ]]; then
    HEXAGON_CLANG="$HEXAGON_TOOLS_ROOT/bin/hexagon-clang"
fi
if [[ ! -x "$HEXAGON_CLANG" ]]; then
    echo "ERROR: hexagon-clang not found under HEXAGON_TOOLS_ROOT." >&2
    exit 2
fi

echo "[SGSR-AI] Hexagon compiler:"
"$HEXAGON_CLANG" --version | head -n 2

echo "[SGSR-AI] Compiling the V66 HVX pointwise INT8 kernel (object only)..."
"$HEXAGON_CLANG" \
    -c -O3 -mv66 -mhvx -mhvx-length=128B \
    -fno-strict-aliasing \
    "$KERNEL" -o "$OUT/sgsr_ai_hvx_pw4_v66.o"

echo "[SGSR-AI] Compiling the 4-output input-reuse V66 kernel..."
"$HEXAGON_CLANG" \\
    -c -O3 -mv66 -mhvx -mhvx-length=128B \\
    -fno-strict-aliasing \\
    "$KERNEL_4X4" -o "$OUT/sgsr_ai_hvx_pw4x4_v66.o"

echo "[SGSR-AI] PASS: host reference passed and both V66 kernel objects compiled."
echo "[SGSR-AI] NOTE: this is not a UDO package and does not prove on-device DSP execution."
echo "[SGSR-AI] Output: $OUT/sgsr_ai_hvx_pw4_v66.o"
