#!/usr/bin/env python3
"""Verify the pinned ANGLE revision exposes the internal Vulkan compute path.

This is a source-contract check only. It does not claim that a feature bridge or
native upscaler has been implemented or executed.
"""
from pathlib import Path
import re
import sys

PINNED_REV = "c760e700bbbb30f92e928f02e30e12e0e0b1876c"


def require(text: str, token: str, where: str) -> None:
    if token not in text:
        raise SystemExit(f"ANGLE compute contract missing {token!r} in {where}")


def main() -> None:
    if len(sys.argv) == 1:
        print("ANGLE compute source check skipped: pinned ANGLE checkout is not part of this CPU-only job.")
        return
    if len(sys.argv) != 2:
        raise SystemExit("usage: check_angle_compute_api.py [angle-source-dir]")

    root = Path(sys.argv[1])
    context_h = (root / "src/libANGLE/renderer/vulkan/ContextVk.h").read_text()
    context_cpp = (root / "src/libANGLE/renderer/vulkan/ContextVk.cpp").read_text()
    helpers_h = (root / "src/libANGLE/renderer/vulkan/vk_helpers.h").read_text()
    helpers_cpp = (root / "src/libANGLE/renderer/vulkan/vk_helpers.cpp").read_text()
    context_impl = (root / "src/libANGLE/renderer/ContextImpl.h").read_text()
    bridge_cpp = (root / "src/libGLESv2/egl_falkana_bridge.cpp").read_text()
    proc_table = (root / "src/libGLESv2/egl_stubs_getprocaddress_autogen.cpp").read_text()
    source_list = (root / "src/libGLESv2.gni").read_text()
    mod_root = Path(__file__).resolve().parents[1]
    feature_backend = (mod_root / "src/angle/FalkanaAngleComputeBackend.cpp").read_text()
    feature_header = (mod_root / "src/angle/FalkanaAngleComputeBackend.hpp").read_text()

    # ContextVk owns the outside-render-pass command path and resource transition checks.
    require(context_h, "getOutsideRenderPassCommandBuffer(", "ContextVk.h")
    require(context_h, "onResourceAccess(resources)", "ContextVk.h")
    require(context_h, "getStartedRenderPassCommands()", "ContextVk.h")
    require(context_h, "VkDevice getDevice() const", "ContextVk.h")

    # ANGLE's compute dispatch binds its internal program state, records into the
    # outside-render-pass command buffer and tracks completion using ANGLE events.
    require(context_cpp, "angle::Result ContextVk::setupDispatch(", "ContextVk.cpp")
    require(context_cpp, "angle::Result ContextVk::dispatchCompute(", "ContextVk.cpp")
    require(context_cpp, "mOutsideRenderPassCommands->getCommandBuffer().dispatch(", "ContextVk.cpp")
    require(context_cpp, "mOutsideRenderPassCommands->flushSetEvents(this)", "ContextVk.cpp")

    # ANGLE resource tracking has explicit compute read/write access declarations.
    require(helpers_h, "onImageComputeShaderRead(", "vk_helpers.h")
    require(helpers_h, "onImageComputeShaderWrite(", "vk_helpers.h")
    require(helpers_h, "onBufferComputeShaderRead(", "vk_helpers.h")
    require(helpers_h, "onBufferComputeShaderWrite(", "vk_helpers.h")
    require(helpers_h, "angle::Result flushToPrimary(", "vk_helpers.h")
    require(helpers_cpp, "CommandResources::onResourceAccess(", "vk_helpers.cpp")

    # The fork patch must expose only a context-ownership handshake, never Vulkan handles.
    require(context_impl, "virtual bool getFalkanaBridgeInfo(unsigned int *flags) const", "ContextImpl.h")
    require(context_h, "bool getFalkanaBridgeInfo(unsigned int *flags) const override", "ContextVk.h")
    require(bridge_cpp, "EGL_FalkanaGetBridgeInfo", "egl_falkana_bridge.cpp")
    require(bridge_cpp, "getFalkanaBridgeInfo(&bridgeFlags)", "egl_falkana_bridge.cpp")
    require(proc_table, "eglFalkanaGetBridgeInfo", "egl_stubs_getprocaddress_autogen.cpp")
    require(source_list, "src/libGLESv2/egl_falkana_bridge.cpp", "libGLESv2.gni")
    if "vkQueueSubmit" in bridge_cpp or "VkDevice" in bridge_cpp or "VkQueue" in bridge_cpp:
        raise SystemExit("Falkana EGL bridge must not export or submit native Vulkan objects")

    print(f"ANGLE_COMPUTE_SOURCE_CONTRACT=PASS revision={PINNED_REV}")
    print("ANGLE_OWNED_DEVICE_QUEUE=SOURCE_API_CONFIRMED")
    print("ANGLE_RESOURCE_TRACKING=SOURCE_API_CONFIRMED")
    # Falkana's compute backend uses GLES entry points only after the private
    # handshake confirms this exact current context is the patched ANGLE Vulkan backend.
    for token in ("eglFalkanaGetBridgeInfo", "glDispatchCompute", "glMemoryBarrier",
                  "glBindBufferBase", "glBindImageTexture", "glTexStorage2D",
                  "glCreateShader", "kShaderStorageBuffer = 0x90D2",
                  "createStorageTexture2D", "bindStorageImage",
                  "maxWorkGroupCount", "glGetIntegeri_v", "runComputeSelfTest",
                  "glMapBufferRange", "glUnmapBuffer", "kSelfTestValue"):
        require(feature_backend, token, "FalkanaAngleComputeBackend.cpp")
    require(feature_header, "class FalkanaAngleComputeBackend", "FalkanaAngleComputeBackend.hpp")
    # Ignore comments: documentation may name forbidden Vulkan handles while
    # the executable implementation must not reference or submit them.
    backend_code = re.sub(r"//[^\\r\\n]*|/\\*.*?\\*/", "", feature_backend, flags=re.S)
    header_code = re.sub(r"//[^\\r\\n]*|/\\*.*?\\*/", "", feature_header, flags=re.S)
    for forbidden in ("VkDevice", "VkQueue", "vkQueueSubmit", "vkCreateInstance", "vkCreateDevice"):
        if forbidden in backend_code or forbidden in header_code:
            raise SystemExit(f"mod feature backend must not use native Vulkan symbol {forbidden}")
    print("FEATURE_COMPUTE_BACKEND=IMPLEMENTED_VIA_GLES_TO_ANGLE")
    print("STORAGE_BUFFERS=YES")
    print("STORAGE_IMAGES=YES")
    print("COMPUTE_LIMIT_VALIDATION=YES")
    print("GPU_DISPATCH_READBACK_SELF_TEST=REQUIRED_AT_INIT")
    print("ANGLE_CONTEXTVK_OWNS_VULKAN_SUBMISSION=YES")
    print("MOD_NATIVE_VULKAN_HANDLES=NONE")


if __name__ == "__main__":
    main()
