#!/usr/bin/env bash
set -euo pipefail

DEST="${1:-resources/angle}"
REUSE_DIR="${FALKANA_ANGLE_REUSE_DIR:-build/reused-angle-package/resources/tiromixo2013.bettervisuals-gsr/angle}"
ARTIFACT_ID="16619705124"
ARTIFACT_RUN_ID="48980873802"
ARTIFACT_COMMIT="95826f9b129bf4958b0ec95a73009e8947824270"
CUSTOM_LIBS=(libEGL_angle.so libGLESv2_angle.so libGLESv1_CM_angle.so libfeature_support_angle.so)

# Reuse only the exact, previously successful Android64 package artifact.
# The immutable SHA-256 values bind these binaries to the inspected artifact;
# ELF checks alone are not accepted as provenance.
declare -A EXPECTED_SHA=(
  [libEGL_angle.so]=72e2b7ef0e01da3aa7e458b29f88e93d665fd12f20a1248cb527c8b29c96352a
  [libGLESv2_angle.so]=410ebaee62b0fc397130723bfe686858135dff33a86bf7b29f83ea1f1f603d92
  [libGLESv1_CM_angle.so]=9cc7ae97827fcc29f6bb4e1de1a6fa8a56a8c91d1ffc186814f976ec402d3b59
  [libfeature_support_angle.so]=8e4a743356418e8a955cdff00b923278f28ea786f3afe9dd83fdb0707b610930
)

for library in "${CUSTOM_LIBS[@]}"; do
    source="$REUSE_DIR/$library"
    if [[ ! -s "$source" ]]; then
        echo "ERROR: reused ANGLE artifact library missing: $source" >&2
        exit 2
    fi
    actual="$(sha256sum "$source" | awk '{print $1}')"
    if [[ "$actual" != "${EXPECTED_SHA[$library]}" ]]; then
        echo "ERROR: reused ANGLE artifact hash mismatch: $library ($actual)" >&2
        exit 3
    fi
    readelf -h "$source" | grep -q 'Class:.*ELF64'
    readelf -h "$source" | grep -q 'Machine:.*AArch64'
done

if [[ ! -s "$REUSE_DIR/ANGLE-LICENSE" ]]; then
    echo "ERROR: ANGLE license missing from reused artifact" >&2
    exit 4
fi

mkdir -p "$DEST"
for library in "${CUSTOM_LIBS[@]}"; do
    cp "$REUSE_DIR/$library" "$DEST/$library"
done
cp "$REUSE_DIR/ANGLE-LICENSE" "$DEST/ANGLE-LICENSE"

{
    echo "ANGLE_CORE_LIBRARIES=REUSED_VERIFIED_ARTIFACT"
    echo "ANGLE_FEATURE_SUPPORT_LIBRARY=REUSED_VERIFIED_ARTIFACT"
    echo "ANGLE_ARTIFACT_ID=$ARTIFACT_ID"
    echo "ANGLE_ARTIFACT_RUN_ID=$ARTIFACT_RUN_ID"
    echo "ANGLE_ARTIFACT_COMMIT=$ARTIFACT_COMMIT"
    echo "ANGLE_SOURCE_REVISION=NOT_EMBEDDED_IN_ARTIFACT"
    for library in "${CUSTOM_LIBS[@]}"; do
        printf 'SHA256_%s=' "$library"
        sha256sum "$DEST/$library" | awk '{print $1}'
    done
} > "$DEST/ANGLE-BUILD-METADATA.txt"

echo "VERIFIED_ANGLE_ARTIFACT=STAGED"
