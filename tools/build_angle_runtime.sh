#!/usr/bin/env bash
set -euo pipefail

# Build ANGLE itself instead of shipping Android platform prebuilts that may
# omit the optional device-query / shared-Vulkan entry points.
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="${RUNNER_TEMP:-/tmp}/angle-android"
DEPOT="${RUNNER_TEMP:-/tmp}/depot_tools"
OUT="$WORK/out/Android"
DEST="$ROOT/resources/angle"

sudo apt-get update
sudo apt-get install -y git python3 curl pkg-config ninja-build clang lld \
    libx11-dev libx11-xcb-dev libxcomposite-dev libxcursor-dev libxdamage-dev \
    libxi-dev libxrandr-dev libxrender-dev libxtst-dev libxss-dev \
    libglib2.0-dev libnss3-dev libasound2-dev libpulse-dev libudev-dev \
    libpci-dev libdrm-dev libgbm-dev libegl1-mesa-dev libgles2-mesa-dev

if [[ ! -d "$DEPOT" ]]; then
    git clone --depth 1 https://chromium.googlesource.com/chromium/tools/depot_tools.git "$DEPOT"
fi
export PATH="$DEPOT:$PATH"
# Initialize depot_tools' managed Python bootstrap explicitly. Chromium's
# install-build-deps.py expects python3_bin_reldir.txt; merely adding depot_tools
# to PATH is not sufficient on a fresh runner.
update_depot_tools
ensure_bootstrap
gclient --version

if [[ ! -d "$WORK/.git" ]]; then
    git clone https://chromium.googlesource.com/angle/angle.git "$WORK"
fi
cd "$WORK"
git fetch --depth 1 origin main
ANGLE_SHA="$(git rev-parse FETCH_HEAD)"
git checkout --detach "$ANGLE_SHA"
echo "FALKANA_ANGLE_SOURCE_COMMIT=$ANGLE_SHA"

python3 scripts/bootstrap.py
python3 - <<'PY'
from pathlib import Path
p = Path(".gclient")
s = p.read_text()
if "target_os" not in s:
    s += "\ntarget_os = ['android']\n"
elif "android" not in s:
    s = s.replace("target_os = [", "target_os = ['android', ")
p.write_text(s)
PY

# ANGLE's upstream DEPS currently uses the non-unique CIPD tag version:24.0.0
# for Linux cmdline-tools. Pin the immutable Linux instance used by Chromium's
# Android SDK DEPS so gclient cannot fail on an ambiguous tag resolution.
python3 - <<'PY'
from pathlib import Path
p = Path("DEPS")
s = p.read_text()
old = "'version': 'version:24.0.0'"
new = "'version': 'wHWB9RnuqfRvgikpCf-UwlPHuGRuBzvxzVBMQI0tHtEC'"
count = s.count(old)
if count != 1:
    raise SystemExit(f"Expected exactly one ANGLE cmdline-tools CIPD tag, found {count}")
p.write_text(s.replace(old, new, 1))
print("FALKANA_ANGLE_CMDLINE_TOOLS_CIPD_PIN=Chromium-Linux-instance")
PY
gclient sync --no-history

# Install ANGLE's documented Linux build prerequisites.
./build/install-build-deps.sh

gn gen "$OUT" --args='
target_os = "android"
target_cpu = "arm64"
arm_control_flow_integrity = "none"
is_component_build = false
is_debug = false
angle_enable_vulkan = true
angle_enable_vulkan_validation_layers = false
angle_expose_non_conformant_extensions_and_versions = true
angle_force_thread_safety = true
angle_libs_suffix = "_angle"
build_angle_deqp_tests = false
'

autoninja -C "$OUT" angle_apks

mkdir -p "$DEST"
for library in libEGL_angle.so libGLESv2_angle.so libGLESv1_CM_angle.so libfeature_support_angle.so; do
    source="$OUT/$library"
    if [[ ! -s "$source" ]]; then
        source="$(find "$OUT" -type f -name "$library" -print -quit)"
    fi
    test -n "$source" && test -s "$source"
    install -m 0644 "$source" "$DEST/$library"
    readelf -h "$DEST/$library" | grep -q 'Class:.*ELF64'
    readelf -h "$DEST/$library" | grep -q 'Machine:.*AArch64'
done

# Fail the build if the compiled EGL library does not export the required
# shared-device API. Runtime extension-string checks still happen on-device.
for symbol in eglQueryDisplayAttribEXT eglQueryDeviceAttribEXT eglLockVulkanQueueANGLE eglUnlockVulkanQueueANGLE; do
    readelf -Ws "$DEST/libEGL_angle.so" | grep -q "$symbol" || {
        echo "Missing required ANGLE EGL symbol: $symbol" >&2
        exit 1
    }
done

echo "FALKANA_ANGLE_RUNTIME_SOURCE_BUILD=PASS"
echo "FALKANA_ANGLE_SOURCE_COMMIT=$ANGLE_SHA"
