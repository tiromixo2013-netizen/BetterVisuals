#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ANGLE_REV="c760e700bbbb30f92e928f02e30e12e0e0b1876c"
DEPOT_TOOLS="$ROOT/build/depot_tools"
WORKSPACE="$ROOT/build/angle-workspace"
OUT="$ROOT/build/angle-custom-arm64"

# Falkana's EGL interception/context bridge is part of the Android Geode
# runtime (src/angle/FalkanaAngleRuntime.cpp), not an ANGLE renderer patch.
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
# The gclient solution is rooted at $WORKSPACE; ANGLE source files live under
# $WORKSPACE/src, while GN output paths are rooted at the solution root.
cd "$WORKSPACE"

# Patch the exact pinned ANGLE source used by this build. These diagnostics run
# inside ANGLE's Vulkan WSI path and report the actual acquire/present VkResults.
python3 - <<'PY'
from pathlib import Path
p = Path("src/libANGLE/renderer/vulkan/SurfaceVk.cpp")
s = p.read_text()
include = '#include "common/debug.h"'
if '#include <atomic>' not in s:
    if include not in s:
        raise SystemExit("ANGLE patch failed: common/debug.h include anchor missing")
    s = s.replace(include, include + "\n\n#include <atomic>\n#include <cstdint>", 1)

present = """    VkResult presentResult =
        renderer->queuePresent(contextVk, contextVk->getPriority(), presentInfo);
"""
present_trace = present + """
    static std::atomic<uint64_t> falkanaPresentTraceCount{0};
    const uint64_t falkanaPresentTraceSeq = ++falkanaPresentTraceCount;
    if (falkanaPresentTraceSeq <= 8 || falkanaPresentTraceSeq % 120 == 0 ||
        presentResult != VK_SUCCESS)
    {
        INFO() << "[FALKANA_ANGLE_VK_PRESENT] seq=" << falkanaPresentTraceSeq
               << " result=" << static_cast<int>(presentResult)
               << " image=" << mCurrentSwapchainImageIndex
               << " extent=" << mWidth << "x" << mHeight
               << " frame=" << mFrameCount;
    }
"""
if "[FALKANA_ANGLE_VK_PRESENT]" not in s:
    if s.count(present) != 1:
        raise SystemExit("ANGLE patch failed: vkQueuePresentKHR call anchor missing/ambiguous")
    s = s.replace(present, present_trace, 1)

acquire = """    result->result = VK_CALL(vkAcquireNextImageKHR, device, swapchain, UINT64_MAX,
                             result->acquireSemaphore, VK_NULL_HANDLE, &result->imageIndex);
"""
acquire_trace = acquire + """
    static std::atomic<uint64_t> falkanaAcquireTraceCount{0};
    const uint64_t falkanaAcquireTraceSeq = ++falkanaAcquireTraceCount;
    if (falkanaAcquireTraceSeq <= 8 || falkanaAcquireTraceSeq % 120 == 0 ||
        IsImageAcquireFailed(result->result))
    {
        INFO() << "[FALKANA_ANGLE_VK_ACQUIRE] seq=" << falkanaAcquireTraceSeq
               << " result=" << static_cast<int>(result->result)
               << " image=" << result->imageIndex;
    }
"""
if "[FALKANA_ANGLE_VK_ACQUIRE]" not in s:
    if s.count(acquire) != 1:
        raise SystemExit("ANGLE patch failed: vkAcquireNextImageKHR call anchor missing/ambiguous")
    s = s.replace(acquire, acquire_trace, 1)

p.write_text(s)
print("ANGLE_WSI_TRACE_PATCH=PASS")
PY

gn gen out/Android --args='target_os="android" target_cpu="arm64" arm_control_flow_integrity="none" is_component_build=false is_debug=false angle_enable_vulkan=true angle_libs_suffix="_angle" angle_assert_always_on=false'

# Build the four shared-library targets directly. The pinned ANGLE revision
# does not expose the historical angle_apk aggregate target in this GN config.
# Validate every label first so a missing target fails with useful diagnostics.
ANGLE_TARGETS=(
    :libEGL
    :libGLESv2
    :libGLESv1_CM
    :libfeature_support
)
for target in "${ANGLE_TARGETS[@]}"; do
    if ! gn desc out/Android "$target" >/dev/null 2>&1; then
        echo "ERROR: required ANGLE target is not generated: $target" >&2
        echo "Available ANGLE shared-library targets:" >&2
        gn ls out/Android '//third_party/angle:*' | grep -E 'lib(EGL|GLESv1_CM|GLESv2|feature_support)' >&2 || true
        exit 4
    fi
done
autoninja -C out/Android "${ANGLE_TARGETS[@]}"

mkdir -p "$OUT"
for library in libEGL_angle.so libGLESv2_angle.so libGLESv1_CM_angle.so libfeature_support_angle.so; do
    source="out/Android/$library"
    if [[ ! -s "$source" ]]; then
        echo "ERROR: expected ANGLE shared-library output missing: $source" >&2
        exit 3
    fi
    cp "$source" "$OUT/$library"
    readelf -h "$OUT/$library" | grep -q 'Class:.*ELF64'
    readelf -h "$OUT/$library" | grep -q 'Machine:.*AArch64'
done

{
    echo "ANGLE_SOURCE_REV=$ANGLE_REV"
    echo "ANGLE_BUILD=PINNED_UPSTREAM_ANDROID_SHARED_LIBRARY_TARGETS"
    echo "FALKANA_BRIDGE=GEODE_ANDROID_RUNTIME"
    echo "ANGLE_BACKEND=VULKAN"
    echo "ANGLE_ABI=ANDROID_ARM64"
    sha256sum "$OUT"/*.so
} > "$OUT/BUILD-METADATA.txt"

echo "ANGLE_ANDROID64_SOURCE_BUILD=PASS"
echo "ANGLE_FEATURE_SUPPORT_LIBRARY=CUSTOM_BUILD"
echo "FALKANA_GEODE_RUNTIME_BRIDGE=COMPILED_IN_NEXT_WORKFLOW_STEP"
echo "ANGLE_ASR_VULKAN_INTEGRATION=NOT_YET_ADDED"
echo "ARTIFACT_DIR=$OUT"
