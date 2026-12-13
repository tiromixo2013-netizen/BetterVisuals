#!/usr/bin/env bash
set -euo pipefail

ANGLE_REV="c760e700bbbb30f92e928f02e30e12e0e0b1876c"
CUSTOM_DIR="${FALKANA_ANGLE_CUSTOM_DIR:-build/angle-custom-arm64}"
ANGLE_SOURCE_DIR="${ANGLE_SOURCE_DIR:-build/angle-workspace/src}"
DEST="${1:-resources/angle}"
CUSTOM_LIBS=(libEGL_angle.so libGLESv2_angle.so libGLESv1_CM_angle.so libfeature_support_angle.so)

# Every ANGLE shared object, including feature support, must come from the
# same pinned custom source build. Never fetch or substitute platform prebuilts.
for library in "${CUSTOM_LIBS[@]}"; do
    if [[ ! -s "$CUSTOM_DIR/$library" ]]; then
        echo "ERROR: custom ANGLE build output missing: $CUSTOM_DIR/$library" >&2
        exit 2
    fi
done

mkdir -p "$DEST"
for library in "${CUSTOM_LIBS[@]}"; do
    cp "$CUSTOM_DIR/$library" "$DEST/$library"
    readelf -h "$DEST/$library" | grep -q 'Class:.*ELF64'
    readelf -h "$DEST/$library" | grep -q 'Machine:.*AArch64'
done

# gclient may leave the checked-out source tree without a worktree copy of
# LICENSE. Read the exact pinned file from the ANGLE git object database instead.
if [[ -s "$ANGLE_SOURCE_DIR/LICENSE" ]]; then
    cp "$ANGLE_SOURCE_DIR/LICENSE" "$DEST/ANGLE-LICENSE"
elif git -C "$ANGLE_SOURCE_DIR" cat-file -e "$ANGLE_REV:LICENSE" 2>/dev/null; then
    git -C "$ANGLE_SOURCE_DIR" show "$ANGLE_REV:LICENSE" > "$DEST/ANGLE-LICENSE"
else
    echo "ERROR: pinned ANGLE LICENSE is unavailable in the worktree and git object database." >&2
    echo "ANGLE_SOURCE_DIR=$ANGLE_SOURCE_DIR" >&2
    git -C "$ANGLE_SOURCE_DIR" rev-parse --show-toplevel >&2 || true
    exit 3
fi

{
    echo "ANGLE_SOURCE_REV=$ANGLE_REV"
    echo "ANGLE_CORE_LIBRARIES=CUSTOM_BUILD"
    echo "ANGLE_FEATURE_SUPPORT_LIBRARY=CUSTOM_BUILD"
    echo "ANGLE_BUILD=PINNED_UPSTREAM_ANDROID_SHARED_LIBRARY_TARGETS"
    echo "FALKANA_BRIDGE=GEODE_ANDROID_RUNTIME"
    sha256sum "$DEST"/*.so
} > "$DEST/ANGLE-BUILD-METADATA.txt"

echo "PINNED_ANGLE_RUNTIME=STAGED"
