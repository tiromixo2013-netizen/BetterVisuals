#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
KERNEL="$ROOT/docs/snippets/sgsr_ai_hvx_pw4_v66.c"
KERNEL_4X4="$ROOT/docs/snippets/sgsr_ai_hvx_pw4x4_v66.c"
REFERENCE="$ROOT/docs/snippets/sgsr_ai_pw4_reference_test.c"
REFERENCE_4X4="$ROOT/docs/snippets/sgsr_ai_pw4x4_reference_test.c"
DEPTHWISE="$ROOT/docs/snippets/sgsr_ai_depthwise3x3_reference.c"
DEPTHWISE_TEST="$ROOT/docs/snippets/sgsr_ai_depthwise3x3_reference_test.c"
DEPTHWISE_HVX="$ROOT/docs/snippets/sgsr_ai_depthwise3x3_hvx_v66.c"
DEPTHWISE_HVX_TEST="$ROOT/docs/snippets/sgsr_ai_depthwise3x3_hvx_reference_test.c"
VALIGN_TEST="$ROOT/docs/snippets/sgsr_ai_hvx_valign_reference_test.c"
OUT="${SGSR_AI_V66_OUTPUT_DIR:-$ROOT/build/sgsr-ai-v66}"
mkdir -p "$OUT"

HOST_CC="${CC:-cc}"
echo "[SGSR-AI] Running host-side arithmetic/layout oracles..."
"$HOST_CC" -std=c11 -O2 -Wall -Wextra -Werror "$REFERENCE" -o "$OUT/pw4_test"
"$OUT/pw4_test"
"$HOST_CC" -std=c11 -O2 -Wall -Wextra -Werror "$REFERENCE_4X4" -o "$OUT/pw4x4_test"
"$OUT/pw4x4_test"
"$HOST_CC" -std=c11 -O2 -Wall -Wextra -Werror "$DEPTHWISE" "$DEPTHWISE_TEST" -o "$OUT/depthwise3x3_test"
"$OUT/depthwise3x3_test"
"$HOST_CC" -std=c11 -O2 -Wall -Wextra -Werror "$DEPTHWISE" "$DEPTHWISE_HVX_TEST" -o "$OUT/depthwise3x3_hvx_layout_test"
"$HOST_CC" -std=c11 -O2 -Wall -Wextra -Werror "$VALIGN_TEST" -o "$OUT/valign_window_test"
"$OUT/valign_window_test"
"$OUT/depthwise3x3_hvx_layout_test"

: "${HEXAGON_SDK_ROOT:?Set HEXAGON_SDK_ROOT to Qualcomm Hexagon SDK 4.1.0}"
: "${HEXAGON_TOOLS_ROOT:?Set HEXAGON_TOOLS_ROOT to matching V66 Hexagon Tools 8.4.06}"
[[ -d "$HEXAGON_SDK_ROOT" && -d "$HEXAGON_TOOLS_ROOT" ]] || {
    echo "ERROR: SDK or tools directory does not exist." >&2
    exit 2
}

HEXAGON_CLANG="${HEXAGON_CLANG:-$HEXAGON_TOOLS_ROOT/Tools/bin/hexagon-clang}"
[[ -x "$HEXAGON_CLANG" ]] || HEXAGON_CLANG="$HEXAGON_TOOLS_ROOT/bin/hexagon-clang"
[[ -x "$HEXAGON_CLANG" ]] || {
    echo "ERROR: hexagon-clang not found under HEXAGON_TOOLS_ROOT." >&2
    exit 2
}

echo "[SGSR-AI] Hexagon compiler:"
"$HEXAGON_CLANG" --version | head -n 2
echo "[SGSR-AI] Compiling V66 HVX kernel objects (not a UDO package)..."
"$HEXAGON_CLANG" -c -O3 -mv66 -mhvx -mhvx-length=128B -fno-strict-aliasing "$KERNEL" -o "$OUT/sgsr_ai_hvx_pw4_v66.o"
"$HEXAGON_CLANG" -c -O3 -mv66 -mhvx -mhvx-length=128B -fno-strict-aliasing "$KERNEL_4X4" -o "$OUT/sgsr_ai_hvx_pw4x4_v66.o"
"$HEXAGON_CLANG" -c -O3 -mv66 -mhvx -mhvx-length=128B -fno-strict-aliasing "$DEPTHWISE_HVX" -o "$OUT/sgsr_ai_depthwise3x3_hvx_v66.o"

echo "[SGSR-AI] PASS: host oracles passed and all three V66 HVX objects compiled."
echo "[SGSR-AI] NOTE: depthwise HVX uses scalar tap packing on the Hexagon DSP and HVX vrmpy for the nine-tap dot products; it is a prototype, not an optimized sliding-window kernel."
echo "[SGSR-AI] NOTE: object compilation does not prove UDO packaging or on-device DSP execution."
