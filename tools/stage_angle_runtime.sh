#!/usr/bin/env bash
set -euo pipefail

# Fail closed: never silently package stock Android ANGLE core binaries.
ANGLE_REV="c760e700bbbb30f92e928f02e30e12e0e0b1876c"
ANGLE_LICENSE_REV="795f01e18772aaa051eeac8431ffbde95c68e366"
RUNTIME_BASE="https://android.googlesource.com/platform/packages/modules/ANGLE/+/$ANGLE_REV"
LICENSE_BASE="https://android.googlesource.com/platform/external/angle/+/$ANGLE_LICENSE_REV"
CUSTOM_DIR="${FALKANA_ANGLE_CUSTOM_DIR:-build/angle-custom-arm64}"
DEST="${1:-resources/angle}"
CUSTOM_LIBS=(libEGL_angle.so libGLESv2_angle.so libGLESv1_CM_angle.so)

for library in "${CUSTOM_LIBS[@]}"; do
    if [[ ! -s "$CUSTOM_DIR/$library" ]]; then
        echo "ERROR: custom ANGLE build output missing: $CUSTOM_DIR/$library" >&2
        echo "Refusing to substitute stock Android ANGLE binaries." >&2
        exit 2
    fi
done

mkdir -p "$DEST"
for library in "${CUSTOM_LIBS[@]}"; do
    cp "$CUSTOM_DIR/$library" "$DEST/$library"
done

# ANGLE's Android support helper is a platform companion library, not one of
# the three ANGLE core libraries built above. Keep it pinned and identify it.
library=libfeature_support_angle.so
curl --fail --location --retry 3 --silent --show-error \
    "$RUNTIME_BASE/lib/arm64/$library?format=TEXT" | base64 --decode > "$DEST/$library"
test -s "$DEST/$library"

for library in "${CUSTOM_LIBS[@]}" libfeature_support_angle.so; do
    test -s "$DEST/$library"
    readelf -h "$DEST/$library" | grep -q 'Class:.*ELF64'
    readelf -h "$DEST/$library" | grep -q 'Machine:.*AArch64'
done

curl --fail --location --retry 3 --silent --show-error \
    "$LICENSE_BASE/LICENSE?format=TEXT" | base64 --decode > "$DEST/ANGLE-LICENSE"
test -s "$DEST/ANGLE-LICENSE"

{
    echo "ANGLE_SOURCE_REV=$ANGLE_REV"
    echo "ANGLE_CORE_LIBRARIES=CUSTOM_BUILD"
    echo "ANGLE_BUILD=PINNED_UPSTREAM_SOURCE"
    echo "FALKANA_BRIDGE=GEODE_ANDROID_RUNTIME"
    echo "ANGLE_FEATURE_SUPPORT_LIBRARY=PINNED_PLATFORM_COMPANION"
    sha256sum "$DEST"/*.so
} > "$DEST/ANGLE-BUILD-METADATA.txt"

echo "PINNED_ANGLE_RUNTIME=STAGED"
