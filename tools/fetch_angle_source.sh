#!/usr/bin/env bash
set -euo pipefail

# Pin the upstream ANGLE source used as the integration base. This is separate
# from the AOSP prebuilts currently packaged for the working GL-thread route.
ANGLE_SOURCE_URL="https://chromium.googlesource.com/angle/angle.git"
ANGLE_SOURCE_REV="c760e700bbbb30f92e928f02e30e12e0e0b1876c"
DEST="${1:-build/angle-source}"

if [[ -e "$DEST/.git" ]]; then
    git -C "$DEST" fetch --depth=1 origin "$ANGLE_SOURCE_REV"
else
    mkdir -p "$(dirname "$DEST")"
    git init "$DEST"
    git -C "$DEST" remote add origin "$ANGLE_SOURCE_URL"
    git -C "$DEST" fetch --depth=1 origin "$ANGLE_SOURCE_REV"
fi

git -C "$DEST" checkout --detach FETCH_HEAD
ACTUAL="$(git -C "$DEST" rev-parse HEAD)"
test "$ACTUAL" = "$ANGLE_SOURCE_REV"

# Confirm the pinned source contains the Vulkan backend entry points that the
# integration patch will target. Do not assume the class/API names from older
# ANGLE revisions.
test -s "$DEST/src/libANGLE/renderer/vulkan/README.md"
test -d "$DEST/src/libANGLE/renderer/vulkan"
find "$DEST/src/libANGLE/renderer/vulkan" -maxdepth 1 -type f -name '*ContextVk*' | grep -q .
find "$DEST/src/libANGLE/renderer/vulkan" -maxdepth 1 -type f -iname '*renderer*' | grep -q .
echo "ANGLE_VULKAN_BACKEND_SOURCE=PASS"

echo "ANGLE_SOURCE_REV=$ACTUAL"
echo "ANGLE_SOURCE_CHECKOUT=PASS"
