from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HEADER = (ROOT / "src/render/AngleVulkanDeviceBridge.hpp").read_text(encoding="utf-8")
SOURCE = (ROOT / "src/render/AngleVulkanDeviceBridge.cpp").read_text(encoding="utf-8")
ROUTER = (ROOT / "src/angle/FalkanaAngleRuntime.cpp").read_text(encoding="utf-8")
CMAKE = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")

required = {
    "ANGLE device query": "eglQueryDisplayAttribEXT",
    "ANGLE Vulkan device handle": "EGL_VULKAN_DEVICE_ANGLE",
    "ANGLE physical device handle": "EGL_VULKAN_PHYSICAL_DEVICE_ANGLE",
    "ANGLE queue handle": "EGL_VULKAN_QUEUE_ANGLE",
    "queue family zero-safe query": "queryDevice(device, EGL_VULKAN_QUEUE_FAMILIY_INDEX_ANGLE, &rawFamily)",
    "queue lock": "eglLockVulkanQueueANGLE",
    "queue unlock": "eglUnlockVulkanQueueANGLE",
    "compute queue capability gate": "VK_QUEUE_COMPUTE_BIT",
    "game make-current integration": "gAngleVulkanDeviceBridge.initialize(",
    "Android bridge compiled by source glob": 'file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS src/*.cpp)',
}
all_text = HEADER + SOURCE + ROUTER + CMAKE
missing = [label for label, token in required.items() if token not in all_text]
for forbidden in ("vkCreateDevice(", "vkCreateInstance(", "vkDestroyDevice(", "vkDestroyInstance("):
    if forbidden in SOURCE:
        missing.append(f"must not own/create ANGLE Vulkan object: {forbidden}")
if missing:
    raise SystemExit("ANGLE shared Vulkan bridge checks failed: " + ", ".join(missing))
print("ANGLE shared Vulkan device bridge source checks passed (static only; ANGLE runtime extension and device execution still require device verification).")
