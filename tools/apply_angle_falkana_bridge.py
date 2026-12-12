#!/usr/bin/env python3
"""Apply the small Falkana context-ownership handshake to pinned ANGLE source.

This exposes no Vulkan handles and submits no commands. It only lets the
Geode-side integration verify that its current EGL context is an ANGLE Vulkan
ContextVk with an active ANGLE queue serial.
"""
from pathlib import Path
import sys

def replace_once(path: Path, old: str, new: str) -> None:
    text = path.read_text()
    count = text.count(old)
    if count != 1:
        raise SystemExit(f"{path}: expected one patch anchor, found {count}: {old[:90]!r}")
    path.write_text(text.replace(old, new, 1))

def main() -> None:
    if len(sys.argv) != 2:
        raise SystemExit("usage: apply_angle_falkana_bridge.py <angle-source-dir>")
    root = Path(sys.argv[1])

    context_impl = root / "src/libANGLE/renderer/ContextImpl.h"
    replace_once(
        context_impl,
        "    ~ContextImpl() override;\n",
        "    ~ContextImpl() override;\n\n"
        "    // Falkana diagnostic handshake. Backends other than Vulkan decline.\n"
        "    // This deliberately exposes no native device, queue, or command buffer.\n"
        "    virtual bool getFalkanaBridgeInfo(unsigned int *flags) const\n"
        "    {\n"
        "        if (flags != nullptr)\n"
        "            *flags = 0;\n"
        "        return false;\n"
        "    }\n"
    )

    context_vk = root / "src/libANGLE/renderer/vulkan/ContextVk.h"
    replace_once(
        context_vk,
        "    bool hasActiveQueueSerialIndex() const\n"
        "    {\n"
        "        return mCurrentQueueSerialIndex != kInvalidQueueSerialIndex;\n"
        "    }\n",
        "    bool hasActiveQueueSerialIndex() const\n"
        "    {\n"
        "        return mCurrentQueueSerialIndex != kInvalidQueueSerialIndex;\n"
        "    }\n\n"
        "    bool getFalkanaBridgeInfo(unsigned int *flags) const override\n"
        "    {\n"
        "        if (flags == nullptr || !hasActiveQueueSerialIndex() ||\n"
        "            getDevice() == VK_NULL_HANDLE)\n"
        "        {\n"
        "            return false;\n"
        "        }\n"
        "        *flags = 1u;  // Bit 0: ANGLE Vulkan context + active ANGLE queue serial.\n"
        "        return true;\n"
        "    }\n"
    )

    bridge_cpp = root / "src/libGLESv2/egl_falkana_bridge.cpp"
    if bridge_cpp.exists():
        raise SystemExit(f"{bridge_cpp} already exists; refusing to overwrite")
    bridge_cpp.write_text(
        "// Falkana's private EGL proc-address handshake. No Vulkan handles escape ANGLE.\n"
        "#include <EGL/egl.h>\n"
        "#include \"libANGLE/renderer/ContextImpl.h\"\n"
        "#include \"libGLESv2/global_state.h\"\n"
        "\n"
        "namespace egl\n"
        "{\n"
        "EGLBoolean EGLAPIENTRY EGL_FalkanaGetBridgeInfo(EGLint *version, EGLint *flags)\n"
        "{\n"
        "    if (version == nullptr || flags == nullptr)\n"
        "        return EGL_FALSE;\n"
        "\n"
        "    *version = 0;\n"
        "    *flags   = 0;\n"
        "    Thread *thread = GetCurrentThread();\n"
        "    gl::Context *context = thread ? thread->getContext() : nullptr;\n"
        "    if (context == nullptr || context->getImplementation() == nullptr)\n"
        "        return EGL_FALSE;\n"
        "\n"
        "    unsigned int bridgeFlags = 0;\n"
        "    if (!context->getImplementation()->getFalkanaBridgeInfo(&bridgeFlags))\n"
        "        return EGL_FALSE;\n"
        "\n"
        "    *version = 1;\n"
        "    *flags = static_cast<EGLint>(bridgeFlags);\n"
        "    return EGL_TRUE;\n"
        "}\n"
        "}  // namespace egl\n"
    )

    proc_table = root / "src/libGLESv2/egl_stubs_getprocaddress_autogen.cpp"
    replace_once(
        proc_table,
        "namespace egl\n{\n\nnamespace\n{\n",
        "namespace egl\n{\n\n"
        "EGLBoolean EGLAPIENTRY EGL_FalkanaGetBridgeInfo(EGLint *version, EGLint *flags);\n\n"
        "namespace\n{\n"
    )
    replace_once(
        proc_table,
        "    if (procname == nullptr)\n"
        "    {\n"
        "        return nullptr;\n"
        "    }\n",
        "    if (procname == nullptr)\n"
        "    {\n"
        "        return nullptr;\n"
        "    }\n"
        "\n"
        "    // Falkana private handshake: query ANGLE context ownership without exporting handles.\n"
        "    if (strcmp(procname, \"eglFalkanaGetBridgeInfo\") == 0)\n"
        "    {\n"
        "        return P(EGL_FalkanaGetBridgeInfo);\n"
        "    }\n"
    )
    gni = root / "src/libGLESv2.gni"
    replace_once(
        gni,
        '  "src/libGLESv2/egl_ext_stubs.cpp",\n',
        '  "src/libGLESv2/egl_ext_stubs.cpp",\n'
        '  "src/libGLESv2/egl_falkana_bridge.cpp",\n'
    )
    print("ANGLE_FALKANA_CONTEXT_BRIDGE=PATCHED")
    print("EXPORTED_NATIVE_HANDLES=NO")
    print("PRIVATE_QUEUE_SUBMIT=NO")
    print("ANGLE_PRIVATE_VULKAN_EXTENSION=NOT_ADDED")
    print("GLES_COMPUTE_ROUTE=ANGLE_CONTEXTVK")

if __name__ == "__main__":
    main()
