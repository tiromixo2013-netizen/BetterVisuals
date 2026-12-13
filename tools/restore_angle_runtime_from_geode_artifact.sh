#!/usr/bin/env bash
set -euo pipefail

# Reuse the four verified custom ANGLE libraries embedded in the successful
# reference Geode artifact. This avoids rebuilding ANGLE from source.
REPO="tiromixo2013-netizen/BetterVisuals"
REFERENCE_RUN_ID="49152927192"
ARTIFACT_NAME="BetterVisuals-Patched-ANGLE-Android64"
ARTIFACT_DIR="\${FALKANA_REFERENCE_ARTIFACT_DIR:-build/reference-angle-artifact}"
PACKAGE_DIR="\${FALKANA_REFERENCE_PACKAGE_DIR:-build/reference-angle-package}"
CUSTOM_DIR="\${FALKANA_ANGLE_CUSTOM_DIR:-build/angle-custom-arm64}"
SOURCE_DIR="\${ANGLE_SOURCE_DIR:-build/angle-workspace/src}"
EXPECTED_ANGLE_REV="c760e700bbbb30f92e928f02e30e12e0e0b1876c"
LIBRARIES=(libEGL_angle.so libGLESv2_angle.so libGLESv1_CM_angle.so libfeature_support_angle.so)

if [[ ! -d "$ARTIFACT_DIR" ]]; then
    echo "ERROR: reference artifact directory missing: $ARTIFACT_DIR" >&2
    exit 2
fi

mapfile -t packages < <(find "$ARTIFACT_DIR" -maxdepth 2 -type f -name '*.geode' -print)
if [[ "\${#packages[@]}" -ne 1 ]]; then
    echo "ERROR: expected exactly one .geode package in $ARTIFACT_DIR; found \${#packages[@]}" >&2
    exit 3
fi

rm -rf "$PACKAGE_DIR"
mkdir -p "$PACKAGE_DIR" "$CUSTOM_DIR" "$SOURCE_DIR"
unzip -q "\${packages[0]}" -d "$PACKAGE_DIR"

mapfile -t metadata_files < <(find "$PACKAGE_DIR" -type f -path '*/angle/ANGLE-BUILD-METADATA.txt' -print)
if [[ "\${#metadata_files[@]}" -ne 1 ]]; then
    echo "ERROR: reference package does not contain exactly one ANGLE metadata file" >&2
    exit 4
fi
ANGLE_DIR="$(dirname "\${metadata_files[0]}")"
METADATA="\${metadata_files[0]}"

grep -qx "ANGLE_SOURCE_REV=$EXPECTED_ANGLE_REV" "$METADATA"
grep -qx 'ANGLE_CORE_LIBRARIES=CUSTOM_BUILD' "$METADATA"
grep -qx 'ANGLE_FEATURE_SUPPORT_LIBRARY=CUSTOM_BUILD' "$METADATA"

for library in "\${LIBRARIES[@]}"; do
    source_file="$ANGLE_DIR/$library"
    [[ -s "$source_file" ]] || { echo "ERROR: missing $source_file" >&2; exit 5; }

    expected="$(awk -v path="resources/angle/$library" '$2 == path {print $1}' "$METADATA")"
    actual="$(sha256sum "$source_file" | awk '{print $1}')"
    [[ -n "$expected" && "$actual" == "$expected" ]] || {
        echo "ERROR: SHA-256 mismatch for $library (expected=$expected actual=$actual)" >&2
        exit 6
    }

    readelf -h "$source_file" | grep -q 'Class:.*ELF64'
    readelf -h "$source_file" | grep -q 'Machine:.*AArch64'
    cp "$source_file" "$CUSTOM_DIR/$library"
done

[[ -s "$ANGLE_DIR/ANGLE-LICENSE" ]] || {
    echo "ERROR: pinned ANGLE license missing from reference package" >&2
    exit 7
}
cp "$ANGLE_DIR/ANGLE-LICENSE" "$SOURCE_DIR/LICENSE"

{
    echo "REFERENCE_RUN_ID=$REFERENCE_RUN_ID"
    echo "REFERENCE_ARTIFACT=$ARTIFACT_NAME"
    echo "ANGLE_SOURCE_REV=$EXPECTED_ANGLE_REV"
    for library in "\${LIBRARIES[@]}"; do
        sha256sum "$CUSTOM_DIR/$library"
    done
} > "$CUSTOM_DIR/REFERENCE-ARTIFACT-VERIFICATION.txt"

echo "REFERENCE_ANGLE_RUNTIME=RESTORED_AND_VERIFIED"
echo "ANGLE_SOURCE_BUILD=SKIPPED"
