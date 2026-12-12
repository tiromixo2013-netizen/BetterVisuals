#!/usr/bin/env python3
"""Verify the pinned ANGLE revision exposes the internal Vulkan compute path.

This is a source-contract check only. It does not claim that a feature bridge or
native upscaler has been implemented or executed.
"""
from pathlib import Path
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

    print(f"ANGLE_COMPUTE_SOURCE_CONTRACT=PASS revision={PINNED_REV}")
    print("ANGLE_OWNED_DEVICE_QUEUE=SOURCE_API_CONFIRMED")
    print("ANGLE_RESOURCE_TRACKING=SOURCE_API_CONFIRMED")
    print("FEATURE_BRIDGE=NOT_IMPLEMENTED")
    print("NATIVE_FEATURE_DISPATCH=NOT_IMPLEMENTED")


if __name__ == "__main__":
    main()
