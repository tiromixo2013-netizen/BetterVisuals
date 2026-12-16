#!/usr/bin/env bash
set -euo pipefail

# Immutable AOSP ANGLE prebuilt revision; these binaries include ANGLE's Vulkan backend.
ANGLE_RUNTIME_REV=5357b786820c7024f1a157c949b27c4d862e1087
ANGLE_LICENSE_REV=795f01e18772aaa051eeac8431ffbde95c68e366
RUNTIME_BASE="https://android.googlesource.com/platform/packages/modules/ANGLE/+/$ANGLE_RUNTIME_REV"
LICENSE_BASE="https://android.googlesource.com/platform/external/angle/+/$ANGLE_LICENSE_REV"
DEST="${1:-resources/angle}"

mkdir -p "$DEST"
for library in libEGL_angle.so libGLESv2_angle.so libGLESv1_CM_angle.so libfeature_support_angle.so; do
    echo "Fetching pinned ANGLE runtime: $library"
    curl --fail --location --retry 3 --silent --show-error \
        "$RUNTIME_BASE/lib/arm64/$library?format=TEXT" | base64 --decode > "$DEST/$library"
    test -s "$DEST/$library"
    readelf -h "$DEST/$library" | grep -q 'Class:.*ELF64'
    readelf -h "$DEST/$library" | grep -q 'Machine:.*AArch64'
done

# Include the upstream ANGLE license text with the bundled prebuilts.
curl --fail --location --retry 3 --silent --show-error \
    "$LICENSE_BASE/LICENSE?format=TEXT" | base64 --decode > "$DEST/ANGLE-LICENSE"
test -s "$DEST/ANGLE-LICENSE"

echo "FALKANA_ANGLE_RUNTIME_RESOURCES=PASS"
