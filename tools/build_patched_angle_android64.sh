#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ANGLE_REV="c760e700bbbb30f92e928f02e30e12e0e0b1876c"
DEPOT_TOOLS="$ROOT/build/depot_tools"
WORKSPACE="$ROOT/build/angle-workspace"
OUT="$ROOT/build/angle-custom-arm64"

# Falkana's EGL interception/context bridge is part of the Android Geode
# runtime (src/angle/FalkanaAngleRuntime.cpp), not a patch applied to ANGLE's
# upstream renderer source. Fail early if that runtime source is absent.
if [[ ! -s "$ROOT/src/angle/FalkanaAngleRuntime.cpp" ]]; then
    echo "ERROR: Falkana Android runtime bridge source is missing." >&2
    exit 2
fi

if [[ ! -d "$DEPOT_TOOLS/.git" ]]; then
    mkdir -p "$(dirname "$DEPOT_TOOLS")"
    git clone --depth=1 https://chromium.googlesource.com/chromium/tools/depot_tools.git "$DEPOT_TOOLS"
fi
export PATH="$DEPOT_TOOLS:$PATH"

mkdir -p "$WORKSPACE"
cd "$WORKSPACE"
if [[ ! -d src/.git ]]; then
    fetch --nohooks angle
fi
cd src
git fetch --depth=1 origin "$ANGLE_REV"
git checkout --detach "$ANGLE_REV"
cd "$WORKSPACE"

# Android is explicitly enabled for the dependency sync.
python3 - <<'PY'
from pathlib import Path
p = Path(".gclient")
s = p.read_text()
if "target_os" not in s:
    s += "\ntarget_os = ['android']\n"
elif "'android'" not in s and '"android"' not in s:
    s = s.replace("target_os = [", "target_os = ['android', ", 1)
p.write_text(s)
PY

gclient sync --no-history
cd "$WORKSPACE/src"

# Do not call repository-local patch/check scripts here: neither exists in
# this repository. Falkana is compiled with the Geode Android target below.
# ANGLE itself is built from the exact pinned upstream revision.
gn gen out/Android --args='target_os="android" target_cpu="arm64" arm_control_flow_integrity="none" is_component_build=false is_debug=false angle_enable_vulkan=true angle_libs_suffix="_angle" angle_assert_always_on=false'
autoninja -C out/Android angle

mkdir -p "$OUT"
for library in libEGL_angle.so libGLESv2_angle.so libGLESv1_CM_angle.so; do
    source="out/Android/$library"
    test -s "$source"
    cp "$source" "$OUT/$library"
    readelf -h "$OUT/$library" | grep -q 'Class:.*ELF64'
    readelf -h "$OUT/$library" | grep -q 'Machine:.*AArch64'
done

{
    echo "ANGLE_SOURCE_REV=$ANGLE_REV"
    echo "ANGLE_BUILD=PINNED_UPSTREAM_SOURCE"
    echo "FALKANA_BRIDGE=GEODE_ANDROID_RUNTIME"
    echo "ANGLE_BACKEND=VULKAN"
    echo "ANGLE_ABI=ANDROID_ARM64"
    sha256sum "$OUT"/*.so
} > "$OUT/BUILD-METADATA.txt"

echo "ANGLE_ANDROID64_SOURCE_BUILD=PASS"
echo "FALKANA_GEODe_RUNTIME_BRIDGE=COMPILED_IN_NEXT_WORKFLOW_STEP"
echo "ANGLE_ASR_VULKAN_INTEGRATION=NOT_YET_ADDED"
echo "ARTIFACT_DIR=$OUT"
