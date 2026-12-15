#include <Geode/Geode.hpp>
#include <Geode/modify/CCDirector.hpp>
#include <Geode/loader/Mod.hpp>
#include <Geode/loader/Tulip.hpp>
#include <EGL/egl.h>
#include <dlfcn.h>
#include <atomic>
#include <cstring>
#include <string>
#include <unistd.h>
#include <sys/syscall.h>

using namespace geode::prelude;

namespace {
using SwapFn = EGLBoolean (EGLAPIENTRY *)(EGLDisplay, EGLSurface);
using GetStringFn = const unsigned char* (*)(unsigned int);
using GetIntegervFn = void (*)(unsigned int, int*);
using GetFloatvFn = void (*)(unsigned int, float*);
using GetBooleanvFn = void (*)(unsigned int, unsigned char*);
using IsEnabledFn = unsigned char (*)(unsigned int);
using EnableFn = void (*)(unsigned int);
using DisableFn = void (*)(unsigned int);
using ColorMaskFn = void (*)(unsigned char, unsigned char, unsigned char, unsigned char);
using ClearColorFn = void (*)(float, float, float, float);
using ClearFn = void (*)(unsigned int);
using GetErrorFn = unsigned int (*)();

void* gAngleEgl = nullptr;
void* gAngleGles = nullptr;
SwapFn gOriginalAngleSwap = nullptr;
GetStringFn gGetString = nullptr;
GetIntegervFn gGetIntegerv = nullptr;
GetFloatvFn gGetFloatv = nullptr;
GetBooleanvFn gGetBooleanv = nullptr;
IsEnabledFn gIsEnabled = nullptr;
EnableFn gEnable = nullptr;
DisableFn gDisable = nullptr;
ColorMaskFn gColorMask = nullptr;
ClearColorFn gClearColor = nullptr;
ClearFn gClear = nullptr;
GetErrorFn gGetError = nullptr;
std::atomic<bool> gHookInstalled{false};
std::atomic<unsigned> gTestFramesRemaining{90};
std::atomic<unsigned> gTestFrameSequence{0};

EGLBoolean EGLAPIENTRY presentPathTestSwap(EGLDisplay display, EGLSurface surface) {
    const unsigned remaining = gTestFramesRemaining.load(std::memory_order_relaxed);
    if (remaining && gGetString && gGetIntegerv && gGetFloatv && gGetBooleanv &&
        gIsEnabled && gDisable && gEnable && gColorMask && gClearColor && gClear && gGetError) {
        const auto* rendererBytes = gGetString(0x1F01); // GL_RENDERER
        const char* renderer = reinterpret_cast<const char*>(rendererBytes);
        int framebuffer = -1;
        gGetIntegerv(0x8CA6, &framebuffer); // GL_FRAMEBUFFER_BINDING
        if (renderer && std::strstr(renderer, "ANGLE (Vulkan") && framebuffer == 0) {
            float oldClear[4]{};
            unsigned char oldMask[4]{};
            gGetFloatv(0x0C22, oldClear); // GL_COLOR_CLEAR_VALUE
            gGetBooleanv(0x0C23, oldMask); // GL_COLOR_WRITEMASK
            const bool scissorWasEnabled = gIsEnabled(0x0C11) != 0; // GL_SCISSOR_TEST
            if (scissorWasEnabled) gDisable(0x0C11);
            gColorMask(1, 1, 1, 1);
            gClearColor(1.0f, 0.0f, 1.0f, 1.0f); // unmistakable magenta test frame
            gClear(0x00004000); // GL_COLOR_BUFFER_BIT
            const unsigned glError = gGetError();
            gClearColor(oldClear[0], oldClear[1], oldClear[2], oldClear[3]);
            gColorMask(oldMask[0], oldMask[1], oldMask[2], oldMask[3]);
            if (scissorWasEnabled) gEnable(0x0C11);
            const unsigned sequence = gTestFrameSequence.fetch_add(1) + 1;
            if (sequence <= 5 || sequence % 30 == 0) {
                log::info("FALKANA_PRESENT_TEST pattern=MAGENTA sequence={} framebuffer={} renderer={} gl_error=0x{:x} remaining_before={}",
                    sequence, framebuffer, renderer, glError, remaining);
            }
            gTestFramesRemaining.fetch_sub(1, std::memory_order_relaxed);
        } else if (remaining == 90) {
            log::error("FALKANA_PRESENT_TEST status=SKIPPED renderer={} framebuffer={} reason=ANGLE_DEFAULT_FRAMEBUFFER_NOT_VERIFIED",
                renderer ? renderer : "null", framebuffer);
            gTestFramesRemaining.store(0, std::memory_order_relaxed);
        }
    }
    return gOriginalAngleSwap ? gOriginalAngleSwap(display, surface) : EGL_FALSE;
}

bool installPresentPathTestHook() {
    if (gHookInstalled.load(std::memory_order_acquire)) return true;
    auto* mod = Mod::get();
    if (!mod) return false;
    const auto runtimeDir = mod->getTempDir() / "angle-runtime";
    const auto eglPath = (runtimeDir / "libEGL_angle.so").string();
    const auto glesPath = (runtimeDir / "libGLESv2_angle.so").string();
    gAngleEgl = dlopen(eglPath.c_str(), RTLD_NOW | RTLD_NOLOAD);
    gAngleGles = dlopen(glesPath.c_str(), RTLD_NOW | RTLD_NOLOAD);
    if (!gAngleEgl || !gAngleGles) {
        log::warn("FALKANA_PRESENT_TEST status=WAIT_ANGLE_RUNTIME egl_loaded={} gles_loaded={}",
            gAngleEgl ? "yes" : "no", gAngleGles ? "yes" : "no");
        return false;
    }
    gGetString = reinterpret_cast<GetStringFn>(dlsym(gAngleGles, "glGetString"));
    gGetIntegerv = reinterpret_cast<GetIntegervFn>(dlsym(gAngleGles, "glGetIntegerv"));
    gGetFloatv = reinterpret_cast<GetFloatvFn>(dlsym(gAngleGles, "glGetFloatv"));
    gGetBooleanv = reinterpret_cast<GetBooleanvFn>(dlsym(gAngleGles, "glGetBooleanv"));
    gIsEnabled = reinterpret_cast<IsEnabledFn>(dlsym(gAngleGles, "glIsEnabled"));
    gEnable = reinterpret_cast<EnableFn>(dlsym(gAngleGles, "glEnable"));
    gDisable = reinterpret_cast<DisableFn>(dlsym(gAngleGles, "glDisable"));
    gColorMask = reinterpret_cast<ColorMaskFn>(dlsym(gAngleGles, "glColorMask"));
    gClearColor = reinterpret_cast<ClearColorFn>(dlsym(gAngleGles, "glClearColor"));
    gClear = reinterpret_cast<ClearFn>(dlsym(gAngleGles, "glClear"));
    gGetError = reinterpret_cast<GetErrorFn>(dlsym(gAngleGles, "glGetError"));
    if (!gGetString || !gGetIntegerv || !gGetFloatv || !gGetBooleanv || !gIsEnabled ||
        !gEnable || !gDisable || !gColorMask || !gClearColor || !gClear || !gGetError) {
        log::error("FALKANA_PRESENT_TEST status=FAIL reason=ANGLE_GL_ENTRYPOINT_MISSING");
        return false;
    }
    void* target = dlsym(gAngleEgl, "eglSwapBuffers");
    Dl_info ownerInfo{};
    const char* owner = target && dladdr(target, &ownerInfo) && ownerInfo.dli_fname
        ? ownerInfo.dli_fname : "unresolved";
    if (!target || !std::strstr(owner, "libEGL_angle.so")) {
        log::error("FALKANA_PRESENT_TEST status=FAIL reason=ANGLE_SWAP_OWNER_MISMATCH owner={}", owner);
        return false;
    }
    tulip::hook::WrapperMetadata metadata{
        .m_convention = geode::hook::createConvention(tulip::hook::TulipConvention::Default),
        .m_abstract = tulip::hook::AbstractFunction::from<EGLBoolean(EGLDisplay, EGLSurface)>()
    };
    auto wrapped = geode::hook::createWrapper(target, metadata);
    if (wrapped.isErr()) {
        log::error("FALKANA_PRESENT_TEST status=FAIL reason=ORIGINAL_SWAP_WRAPPER_FAILED error={}", wrapped.unwrapErr());
        return false;
    }
    gOriginalAngleSwap = reinterpret_cast<SwapFn>(wrapped.unwrap());
    auto hook = mod->hook(target, &presentPathTestSwap, "Falkana ANGLE present-path test",
                          tulip::hook::TulipConvention::Default);
    if (hook.isErr()) {
        gOriginalAngleSwap = nullptr;
        log::error("FALKANA_PRESENT_TEST status=FAIL reason=ANGLE_SWAP_HOOK_FAILED error={}", hook.unwrapErr());
        return false;
    }
    gHookInstalled.store(true, std::memory_order_release);
    log::warn("FALKANA_PRESENT_TEST status=ARMED frames=90 pattern=MAGENTA target_owner={} policy=ANGLE_ONLY_NO_GLES_FALLBACK",
        owner);
    return true;
}
} // namespace

class $modify(FalkanaPresentPathTestDirector, CCDirector) {
    void drawScene() {
        CCDirector::drawScene();
        static std::atomic<bool> attemptLogged{false};
        if (!gHookInstalled.load(std::memory_order_acquire)) {
            const bool installed = installPresentPathTestHook();
            if (!installed && !attemptLogged.exchange(true)) {
                log::warn("FALKANA_PRESENT_TEST status=INSTALL_PENDING reason=ANGLE_SWAP_HOOK_NOT_READY");
            }
        }
    }
};
