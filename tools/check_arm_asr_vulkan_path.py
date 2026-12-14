from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ROUTER = (ROOT / "src/angle/FalkanaAngleRuntime.cpp").read_text(encoding="utf-8")
MAIN = (ROOT / "src/main.cpp").read_text(encoding="utf-8")
ASR = (ROOT / "src/render/ArmAsrVulkanRuntime.cpp").read_text(encoding="utf-8")
ASR_HEADER = (ROOT / "src/render/ArmAsrVulkanRuntime.hpp").read_text(encoding="utf-8")
ANGLE = (ROOT / "src/render/AngleVulkanDeviceBridge.cpp").read_text(encoding="utf-8")
MOTION = (ROOT / "src/render/MotionVectorSidecar.cpp").read_text(encoding="utf-8")
DEPTH = (ROOT / "src/render/DepthProxyRenderer.cpp").read_text(encoding="utf-8")
CMAKE = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")

checks = {
    "Cocos EGL GOT patch is called during mod startup":
        "const bool cocosEglGotReady = eglHooksReady && patchCocosEglRelocations();" in ROUTER,
    "Cocos EGL GOT miss keeps selective hooks armed for later context recreation":
        "if (!cocosEglGotReady) {" in ROUTER and
        "FALKANA_ANGLE_HANDOFF status=ARMED_WAITING_FOR_EGL_RECREATE" in ROUTER and
        "hooks_retained=yes" in ROUTER and
        "rollbackAngleEglHooks();" not in ROUTER.split("if (!cocosEglGotReady) {", 1)[1].split("#if defined(GEODE_IS_ANDROID64)", 1)[0],
    "ANGLE owns the borrowed Vulkan instance/device context":
        "deviceContext.vkInstance = angle.instance();" in ASR and
        "deviceContext.vkDevice = angle.device();" in ASR,
    "ASR uses ANGLE queue family and queue lock":
        "angle.queueFamily()" in ASR and "m_angle->lockQueue()" in ASR and
        "m_angle->unlockQueue()" in ASR,
    "ASR creates official FFXM interface and FSR2 context":
        "ffxmGetInterfaceVK(" in ASR and "ffxmFsr2ContextCreate(" in ASR,
    "ASR dispatch records official FSR2 work":
        "ffxmFsr2ContextDispatch(" in ASR and "ffxmGetCommandListVK(" in ASR,
    "first ASR fence is created signaled":
        "fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;" in ASR,
    "queue lock is acquired before fence reset":
        ASR.find("if (!m_angle->lockQueue())") < ASR.find("resetFences(m_angle->device()"),
    "failed submit restores a signaled fence for retry":
        "recoveryInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;" in ASR,
    "motion vectors are scaled from NDC to render pixels":
        "renderWidth) * 0.5f" in ROUTER and "-static_cast<float>(renderHeight) * 0.5f" in ROUTER,
    "ASR frame dispatch is declared and invoked":
        "bool dispatchArmAsrFrame(" in ASR_HEADER and
        "bv::render::dispatchArmAsrFrame(" in MAIN,
    "ASR receives scene color, depth, motion, and output":
        "g_postProcessPipeline.currentEglImage()" in MAIN and
        "g_depthProxyRenderer.asrDepthEglImage()" in MAIN and
        "g_motionVectorSidecar.asrEglImage()" in MAIN and
        "g_armAsrOutput.eglImage()" in MAIN,
    "Arm ASR enables motion/depth capture for the active scene":
        "activeUpscalerForCapture == UpscaleMethod::ArmAsr" in MAIN and
        "g_motionVectorHistory.beginFrame()" in MAIN,
    "motion vectors are rendered and exported as EGLImage":
        "g_motionVectorSidecar.render(g_motionVectorHistory" in MAIN and
        "EGLImageKHR MotionVectorSidecar::asrEglImage()" in MOTION,
    "depth proxy is rendered and exported for ASR":
        "g_depthProxyRenderer.render(g_depthProxyHistory" in MAIN and
        "asrDepthEglImage()" in MAIN and "m_asrDepthImage.createFromGlTexture" in DEPTH,
    "Android64 links the official Arm ASR Vulkan backend":
        "Arm_ASR_api Arm_ASR_backend" in CMAKE,
}

for label, passed in checks.items():
    if not passed:
        raise SystemExit(f"Arm ASR Vulkan integration check failed: {label}")

for forbidden in ("vkCreateInstance(", "vkCreateDevice(", "vkDestroyInstance(", "vkDestroyDevice("):
    if forbidden in ANGLE or forbidden in ASR:
        raise SystemExit(f"Arm ASR must borrow ANGLE Vulkan objects; forbidden call: {forbidden}")

print("Arm ASR Vulkan frame-path checks passed (static only; runtime extension, resource import, and device execution still require device verification).")
