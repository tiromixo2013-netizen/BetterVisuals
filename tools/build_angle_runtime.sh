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

# Deterministic Android SDK dependency resolution for reproducible ARM64 builds.
# ANGLE DEPS currently refers to cmdline-tools via the non-unique tag
# version:24.0.0. Resolve all matching CIPD instances and pin the newest
# immutable instance ID before gclient sync. This avoids CIPD's ambiguous-tag
# failure without skipping Android SDK dependencies.
CIPD_PACKAGE="chromium/third_party/android_sdk/public/cmdline-tools/linux"
CIPD_SEARCH_JSON="$(mktemp)"
cipd search "$CIPD_PACKAGE" -tag "version:24.0.0" -json-output "$CIPD_SEARCH_JSON"
CIPD_INSTANCE_ID="$(python3 - "$CIPD_SEARCH_JSON" <<'PY'
import json, re, sys
with open(sys.argv[1], encoding="utf-8") as f:
    data = json.load(f)
items = data.get("result") or []
ids = [item.get("instance_id", "") for item in items]
ids = [value for value in ids if re.fullmatch(r"[A-Za-z0-9_-]{40,64}", value)]
if not ids:
    raise SystemExit("No immutable CIPD instance found for cmdline-tools version:24.0.0")
print(ids[0])
PY
)"
rm -f "$CIPD_SEARCH_JSON"
python3 - "$CIPD_INSTANCE_ID" <<'PY'
from pathlib import Path
import re, sys
pin = sys.argv[1]
path = Path("DEPS")
text = path.read_text()
pattern = r"('package': 'chromium/third_party/android_sdk/public/cmdline-tools/\$\{\{os\}\}',\s*'version': )'version:24\.0\.0'"
updated, count = re.subn(pattern, lambda m: m.group(1) + repr(pin), text)
if count != 1:
    raise SystemExit(f"Expected exactly one cmdline-tools DEPS entry, found {count}")
path.write_text(updated)
print(f"FALKANA_CIPD_CMDLINE_TOOLS_PIN={pin}")
PY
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
