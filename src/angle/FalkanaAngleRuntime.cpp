#include <Geode/Geode.hpp>
#include "../render/AngleVulkanDeviceBridge.hpp"
#include "../render/ArmAsrVulkanRuntime.hpp"
#include <Geode/utils/AndroidEvent.hpp>
#include <Geode/modify/CCDirector.hpp>
#include <Geode/loader/Mod.hpp>
#include <Geode/loader/Tulip.hpp>
#include <Geode/utils/file.hpp>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <android/native_window.h>
#include <sys/utsname.h>
#include <dlfcn.h>
#include <link.h>
#include <elf.h>
#include <time.h>
#include <algorithm>
#include <cerrno>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <sys/syscall.h>
#include <sys/prctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <string>
#include <unordered_set>
#include <array>
#include <vector>
#include <thread>

using namespace geode::prelude;

#if defined(GEODE_IS_ANDROID64)
namespace {
 bv::render::AngleVulkanDeviceBridge gAngleVulkanDeviceBridge;
 bv::render::ArmAsrVulkanRuntime gArmAsrVulkanRuntime;
}
#endif

namespace {
using EDisplay = void*;
using EContext = void*;
using EInt = int;
using EEnum = unsigned int;
using GetCurrentDisplay = EDisplay (*)();
using GetCurrentContext = EContext (*)();
using GetCurrentSurface = void* (*)(EEnum);
using QueryApi = EEnum (*)();
using GetProcAddress = void* (*)(const char*);
using QueryString = const char* (*)(EDisplay, EInt);
using GetString = const unsigned char* (*)(EEnum);

constexpr EInt FALKANA_EGL_VENDOR = 0x3053;
constexpr EInt FALKANA_EGL_VERSION = 0x3054;
constexpr EEnum FALKANA_EGL_DRAW = 0x3059;
constexpr EEnum FALKANA_GL_VENDOR = 0x1F00;
constexpr EEnum FALKANA_GL_RENDERER = 0x1F01;
constexpr EEnum FALKANA_GL_VERSION = 0x1F02;

std::atomic<std::uint64_t> modLoadedNs{0};
geode::ListenerHandle gTouchSafetyListener;
using NativePauseFn = void (*)(void*, void*);
NativePauseFn gOriginalNativeOnPause = nullptr;
std::vector<geode::Hook*> gPauseLifecycleHooks;

std::uint64_t nowNs() {
    timespec t{};
    if (clock_gettime(CLOCK_MONOTONIC, &t) != 0) return 0;
    return std::uint64_t(t.tv_sec) * 1000000000ull + std::uint64_t(t.tv_nsec);
}

std::string currentThreadName() {
    char name[64]{};
    const int result = prctl(PR_GET_NAME, name, 0, 0, 0);
    return result == 0 && name[0] ? std::string(name) : std::string("unavailable");
}

bool isGlSurfaceViewThreadName(const std::string& name) {
    // Android commonly names GLSurfaceView render threads "GLThread <n>".
    // This is only a candidate marker, never sufficient authorization to route EGL.
    return name.find("GLThread") != std::string::npos;
}

struct ModuleInfo {
    std::uintptr_t base = 0;
    std::uintptr_t low = UINTPTR_MAX;
    std::uintptr_t high = 0;
    const ElfW(Phdr)* phdr = nullptr;
    ElfW(Half) phnum = 0;
    std::string path;
    bool found = false;
};

int findCocosModule(dl_phdr_info* info, size_t, void* opaque) {
    auto* out = static_cast<ModuleInfo*>(opaque);
    const char* name = info->dlpi_name ? info->dlpi_name : "";
    if (!std::strstr(name, "libcocos2dcpp.so")) return 0;
    out->base = static_cast<std::uintptr_t>(info->dlpi_addr);
    out->phdr = info->dlpi_phdr;
    out->phnum = info->dlpi_phnum;
    out->path = name;
    for (ElfW(Half) i = 0; i < info->dlpi_phnum; ++i) {
        const auto& p = info->dlpi_phdr[i];
        if (p.p_type != PT_LOAD) continue;
        const auto begin = out->base + p.p_vaddr;
        const auto end = begin + p.p_memsz;
        if (begin < out->low) out->low = begin;
        if (end > out->high) out->high = end;
    }
    out->found = out->high > out->low;
    return 1;
}

const char* symbolOwner(void* symbol, Dl_info& info) {
    if (!symbol || dladdr(symbol, &info) == 0 || !info.dli_fname) return "unresolved";
    return info.dli_fname;
}




struct AngleRuntimeLibrary {
    const char* name;
};

constexpr std::array<AngleRuntimeLibrary, 4> kAngleRuntimeLibraries{{
    {"libEGL_angle.so"},
    {"libGLESv2_angle.so"},
    {"libGLESv1_CM_angle.so"},
    {"libfeature_support_angle.so"},
}};

std::vector<void*> gAngleRuntimeHandles;
void* gAngleEglHandle = nullptr;
void* gAngleGlesHandle = nullptr;
std::atomic<bool> gAngleHandoffEnabled{false};
std::atomic<bool> gAngleGameThreadRouting{false};
std::atomic<bool> gAngleGlesDispatchReady{false};
std::atomic<bool> gGlesSystemFallbackSafe{true};
std::atomic<unsigned> gAngleEglGetDisplayCalls{0};
std::atomic<unsigned> gAngleEglMakeCurrentCalls{0};
std::atomic<unsigned> gAngleEglSwapCalls{0};
struct GlesRelocationRecord { std::uintptr_t slot; std::uintptr_t oldTarget; std::uintptr_t newTarget; };
std::vector<GlesRelocationRecord> gGlesRelocationPatches;

// Count the game's real GLES draw submissions at the Cocos ELF boundary.
// These wrappers forward unchanged to ANGLE and never alter draw arguments/state.
using AngleDrawArraysFn = void (GL_APIENTRY *)(GLenum, GLint, GLsizei);
using AngleDrawElementsFn = void (GL_APIENTRY *)(GLenum, GLsizei, GLenum, const void*);
AngleDrawArraysFn gAngleOriginalDrawArrays = nullptr;
AngleDrawElementsFn gAngleOriginalDrawElements = nullptr;
std::atomic<std::uint64_t> gCocosDrawArraysAttempts{0};
std::atomic<std::uint64_t> gCocosDrawElementsAttempts{0};
std::atomic<std::uint64_t> gCocosDrawArraysCalls{0};
std::atomic<std::uint64_t> gCocosDrawElementsCalls{0};
std::atomic<GLenum> gCocosLastDrawMode{0};
std::atomic<GLsizei> gCocosLastDrawCount{0};

void GL_APIENTRY traceCocosDrawArrays(GLenum mode, GLint first, GLsizei count) {
    gCocosDrawArraysAttempts.fetch_add(1, std::memory_order_relaxed);
    gCocosLastDrawMode.store(mode, std::memory_order_relaxed);
    gCocosLastDrawCount.store(count, std::memory_order_relaxed);
    auto original = gAngleOriginalDrawArrays;
    if (!original) return;
    original(mode, first, count);
    gCocosDrawArraysCalls.fetch_add(1, std::memory_order_relaxed);
}

void GL_APIENTRY traceCocosDrawElements(GLenum mode, GLsizei count, GLenum type, const void* indices) {
    gCocosDrawElementsAttempts.fetch_add(1, std::memory_order_relaxed);
    gCocosLastDrawMode.store(mode, std::memory_order_relaxed);
    gCocosLastDrawCount.store(count, std::memory_order_relaxed);
    auto original = gAngleOriginalDrawElements;
    if (!original) return;
    original(mode, count, type, indices);
    gCocosDrawElementsCalls.fetch_add(1, std::memory_order_relaxed);
}
std::vector<geode::Patch*> gEglRelocationPatches;
std::vector<geode::Hook*> gAngleEglHooks;
using CreateWindowSurfaceFn = EGLSurface (EGLAPIENTRY *)(EGLDisplay, EGLConfig, EGLNativeWindowType, const EGLint*);
CreateWindowSurfaceFn gOriginalCreateWindowSurface = nullptr;
using GetDisplayFn = EGLDisplay (EGLAPIENTRY *)(EGLNativeDisplayType);
using InitializeFn = EGLBoolean (EGLAPIENTRY *)(EGLDisplay, EGLint*, EGLint*);
using CreateContextFn = EGLContext (EGLAPIENTRY *)(EGLDisplay, EGLConfig, EGLContext, const EGLint*);
using DestroyContextFn = EGLBoolean (EGLAPIENTRY *)(EGLDisplay, EGLContext);
GetDisplayFn gOriginalGetDisplay = nullptr;
InitializeFn gOriginalInitialize = nullptr;
CreateContextFn gOriginalCreateContext = nullptr;
DestroyContextFn gOriginalDestroyContext = nullptr;
std::atomic<unsigned> gObservedGetDisplayCount{0}, gObservedInitializeCount{0};
// Diagnostic-only capture of the first GLSurfaceView GLThread seen at eglGetDisplay.
// Kept separate from gGlThreadTid, which is updated later at window-surface creation.
std::atomic<long long> gFirstGlThreadTid{0};
std::atomic<long long> gGlThreadTid{0};
std::atomic<long long> gFirstCocosDrawTid{0};
std::atomic<bool> gCocosThreadCorrelationValidated{false};
std::atomic<unsigned> gObservedCreateContextCount{0}, gObservedDestroyContextCount{0};

EGLDisplay EGLAPIENTRY observeEglGetDisplay(EGLNativeDisplayType nativeDisplay) {
    auto original = gOriginalGetDisplay;
    if (!original) return EGL_NO_DISPLAY;
    EGLDisplay display = original(nativeDisplay);
    const unsigned count = gObservedGetDisplayCount.fetch_add(1) + 1;
    const auto tid = static_cast<long long>(syscall(SYS_gettid));
    const auto threadName = currentThreadName();
    if (isGlSurfaceViewThreadName(threadName)) {
        long long expectedTid = 0;
        const bool firstCapture = gFirstGlThreadTid.compare_exchange_strong(expectedTid, tid);
        long long expectedLockedTid = 0;
        const bool routingTidLocked = gGlThreadTid.compare_exchange_strong(expectedLockedTid, tid);
        const long long lockedTid = routingTidLocked ? tid : expectedLockedTid;
        log::info("FALKANA_GLTHREAD_EARLY_CAPTURE source=eglGetDisplay state={} tid={} first_tid={} routing_tid_state={} routing_tid={} thread={} display_success={}",
            firstCapture ? "LOCKED" : (expectedTid == tid ? "SAME_THREAD" : "CANDIDATE_CONFLICT"),
            tid, firstCapture ? tid : expectedTid,
            routingTidLocked ? "LOCKED" : (lockedTid == tid ? "SAME_THREAD" : "TID_CONFLICT"),
            lockedTid, threadName, display != EGL_NO_DISPLAY ? "yes" : "no");
    }
    log::info("FALKANA_EGL_GET_DISPLAY event={} success={} tid={} thread={} native_display={} system_display={}",
        count, display != EGL_NO_DISPLAY ? "yes" : "no",
        tid, threadName, static_cast<void*>(nativeDisplay), static_cast<void*>(display));
    return display;
}

EGLBoolean EGLAPIENTRY observeEglInitialize(EGLDisplay display, EGLint* major, EGLint* minor) {
    auto original = gOriginalInitialize;
    if (!original) return EGL_FALSE;
    const EGLBoolean result = original(display, major, minor);
    const char* vendor = result == EGL_TRUE ? eglQueryString(display, EGL_VENDOR) : nullptr;
    const char* version = result == EGL_TRUE ? eglQueryString(display, EGL_VERSION) : nullptr;
    const unsigned count = gObservedInitializeCount.fetch_add(1) + 1;
    log::info("FALKANA_EGL_INITIALIZE event={} success={} tid={} thread={} display={} version={}.{} vendor={} egl_version={}",
        count, result == EGL_TRUE ? "yes" : "no",
        static_cast<long long>(syscall(SYS_gettid)), currentThreadName(),
        static_cast<void*>(display), major ? *major : 0, minor ? *minor : 0,
        vendor ? vendor : "unknown", version ? version : "unknown");
    return result;
}

EGLContext EGLAPIENTRY observeEglCreateContext(
    EGLDisplay display, EGLConfig config, EGLContext shareContext, const EGLint* attributes
) {
    auto original = gOriginalCreateContext;
    if (!original) return EGL_NO_CONTEXT;
    EGLContext context = original(display, config, shareContext, attributes);
    EGLint clientVersion = 0;
    if (attributes) {
        for (unsigned i = 0; i < 64 && attributes[i] != EGL_NONE; i += 2) {
            if (attributes[i] == EGL_CONTEXT_CLIENT_VERSION) clientVersion = attributes[i + 1];
        }
    }
    const unsigned count = gObservedCreateContextCount.fetch_add(1) + 1;
    log::info("FALKANA_EGL_CREATE_CONTEXT event={} success={} tid={} thread={} display={} config={} share_context={} context={} client_version={} current_context={}",
        count, context != EGL_NO_CONTEXT ? "yes" : "no",
        static_cast<long long>(syscall(SYS_gettid)), currentThreadName(),
        static_cast<void*>(display), static_cast<void*>(config),
        static_cast<void*>(shareContext), static_cast<void*>(context),
        clientVersion, static_cast<void*>(eglGetCurrentContext()));
    return context;
}

EGLBoolean EGLAPIENTRY observeEglDestroyContext(EGLDisplay display, EGLContext context) {
    auto original = gOriginalDestroyContext;
    if (!original) return EGL_FALSE;
    const EGLBoolean result = original(display, context);
    const unsigned count = gObservedDestroyContextCount.fetch_add(1) + 1;
    log::info("FALKANA_EGL_DESTROY_CONTEXT event={} success={} tid={} thread={} display={} context={} current_context={}",
        count, result == EGL_TRUE ? "yes" : "no",
        static_cast<long long>(syscall(SYS_gettid)), currentThreadName(),
        static_cast<void*>(display), static_cast<void*>(context),
        static_cast<void*>(eglGetCurrentContext()));
    return result;
}

using ChooseConfigFn = EGLBoolean (EGLAPIENTRY *)(EGLDisplay, const EGLint*, EGLConfig*, EGLint, EGLint*);
using MakeCurrentFn = EGLBoolean (EGLAPIENTRY *)(EGLDisplay, EGLSurface, EGLSurface, EGLContext);
using SwapBuffersFn = EGLBoolean (EGLAPIENTRY *)(EGLDisplay, EGLSurface);
ChooseConfigFn gOriginalChooseConfig = nullptr;
std::atomic<unsigned> gObservedChooseConfigCount{0};
MakeCurrentFn gOriginalMakeCurrent = nullptr;
SwapBuffersFn gOriginalSwapBuffers = nullptr;
std::atomic<unsigned> gObservedMakeCurrentCount{0}, gObservedSwapCount{0};
std::vector<geode::Hook*> gEglObservationHooks;
std::atomic<unsigned> gWindowSurfaceObservationCount{0};
std::atomic<unsigned> gGlThreadWindowCount{0};
std::atomic<std::uintptr_t> gCocosCurrentContext{0}, gCocosCurrentSurface{0}, gCocosCurrentDisplay{0};
std::atomic<std::uintptr_t> gLastGlWindow{0}, gLastGlSurface{0}, gLastGlDisplay{0}, gLastGlContext{0};
std::atomic<int> gLastNativeWidth{0}, gLastNativeHeight{0}, gLastNativeFormat{0};
std::atomic<int> gLastSurfaceWidth{0}, gLastSurfaceHeight{0};
std::atomic<int> gLastRed{0}, gLastGreen{0}, gLastBlue{0}, gLastAlpha{0}, gLastDepth{0}, gLastStencil{0};
std::atomic<unsigned> gAngleWindowSurfaceCount{0};
std::atomic<std::uintptr_t> gAngleNativeWindow{0}, gAngleWindowConfig{0};
std::atomic<int> gAngleNativeVisual{0}, gAngleConfigId{0};
std::atomic<int> gAngleNativeFormatBefore{0}, gAngleNativeFormatAfter{0};
std::atomic<unsigned> gDeepCaptureCount{0};

EGLSurface EGLAPIENTRY observeEglCreateWindowSurface(
    EGLDisplay display, EGLConfig config, EGLNativeWindowType window, const EGLint* attributes
) {
    auto original = gOriginalCreateWindowSurface;
    if (!original) return EGL_NO_SURFACE;

    // Preserve the system EGL call and its exact arguments/result. This observer
    // does not substitute displays, surfaces, contexts, or GLES dispatch.
    EGLSurface surface = original(display, config, window, attributes);
    const unsigned count = gWindowSurfaceObservationCount.fetch_add(1) + 1;
    const auto threadName = currentThreadName();
    const auto tid = static_cast<long long>(syscall(SYS_gettid));
    const bool glThreadCandidate = isGlSurfaceViewThreadName(threadName);
    int nw = 0, nh = 0, nf = 0, sw = 0, sh = 0;
    int red = 0, green = 0, blue = 0, alpha = 0, depth = 0, stencil = 0;
    EGLint value = 0;
    if (surface != EGL_NO_SURFACE) {
        (void)eglQuerySurface(display, surface, EGL_WIDTH, &sw);
        (void)eglQuerySurface(display, surface, EGL_HEIGHT, &sh);
    }
    if (config) {
        if (eglGetConfigAttrib(display, config, EGL_RED_SIZE, &value)) red = value;
        if (eglGetConfigAttrib(display, config, EGL_GREEN_SIZE, &value)) green = value;
        if (eglGetConfigAttrib(display, config, EGL_BLUE_SIZE, &value)) blue = value;
        if (eglGetConfigAttrib(display, config, EGL_ALPHA_SIZE, &value)) alpha = value;
        if (eglGetConfigAttrib(display, config, EGL_DEPTH_SIZE, &value)) depth = value;
        if (eglGetConfigAttrib(display, config, EGL_STENCIL_SIZE, &value)) stencil = value;
    }
#if defined(GEODE_IS_ANDROID64)
    if (window) {
        auto* nativeWindow = reinterpret_cast<ANativeWindow*>(window);
        nw = ANativeWindow_getWidth(nativeWindow);
        nh = ANativeWindow_getHeight(nativeWindow);
        nf = ANativeWindow_getFormat(nativeWindow);
    }
#endif
    const auto currentContext = eglGetCurrentContext();
    if (glThreadCandidate) {
        gGlThreadWindowCount.fetch_add(1);
        long long expectedGlTid = 0;
        const bool glTidLockedHere = gGlThreadTid.compare_exchange_strong(expectedGlTid, tid);
        if (!glTidLockedHere && expectedGlTid != tid) {
            log::error("FALKANA_GLTHREAD_TID_CONFLICT source=eglCreateWindowSurface candidate_tid={} locked_tid={} thread={}",
                tid, expectedGlTid, threadName);
        }
        gLastGlWindow.store(reinterpret_cast<std::uintptr_t>(window));
        gLastGlSurface.store(reinterpret_cast<std::uintptr_t>(surface));
        gLastGlDisplay.store(reinterpret_cast<std::uintptr_t>(display));
        gLastGlContext.store(reinterpret_cast<std::uintptr_t>(currentContext));
        gLastNativeWidth.store(nw); gLastNativeHeight.store(nh); gLastNativeFormat.store(nf);
        gLastSurfaceWidth.store(sw); gLastSurfaceHeight.store(sh);
        gLastRed.store(red); gLastGreen.store(green); gLastBlue.store(blue);
        gLastAlpha.store(alpha); gLastDepth.store(depth); gLastStencil.store(stencil);
    }
    if (count <= 16 || glThreadCandidate) {
        const char* eglVendor = eglQueryString(display, EGL_VENDOR);
        const char* eglVersion = eglQueryString(display, EGL_VERSION);
        log::info("FALKANA_EGL_WINDOW_OBSERVER event={} success={} tid={} thread={} gl_thread_candidate={} display={} config={} native_window={} native_size={}x{} native_format={} surface={} surface_size={}x{} current_context={}",
            count, surface != EGL_NO_SURFACE ? "yes" : "no", tid, threadName,
            glThreadCandidate ? "yes" : "no", static_cast<void*>(display),
            static_cast<void*>(config), static_cast<void*>(window), nw, nh, nf,
            static_cast<void*>(surface), sw, sh, static_cast<void*>(currentContext));
        log::info("FALKANA_EGL_WINDOW_CONFIG event={} rgba={}/{}/{}/{} depth={} stencil={} egl_vendor={} egl_version={}",
            count, red, green, blue, alpha, depth, stencil,
            eglVendor ? eglVendor : "unknown", eglVersion ? eglVersion : "unknown");
    }
    return surface;
}


EGLBoolean EGLAPIENTRY observeEglChooseConfig(
    EGLDisplay display, const EGLint* attributes, EGLConfig* configs,
    EGLint configSize, EGLint* numConfig
) {
    auto original = gOriginalChooseConfig;
    if (!original) return EGL_FALSE;
    const EGLBoolean result = original(display, attributes, configs, configSize, numConfig);
    const unsigned event = gObservedChooseConfigCount.fetch_add(1) + 1;
    const auto tid = static_cast<long long>(syscall(SYS_gettid));
    const auto threadName = currentThreadName();
    const bool selectedThread = tid != 0 && tid == gGlThreadTid.load();
    if (selectedThread || event <= 8) {
        EGLint requestedRenderable = 0, requestedSurface = 0;
        if (attributes) {
            for (unsigned i = 0; i < 128 && attributes[i] != EGL_NONE; i += 2) {
                if (attributes[i] == EGL_RENDERABLE_TYPE) requestedRenderable = attributes[i + 1];
                if (attributes[i] == EGL_SURFACE_TYPE) requestedSurface = attributes[i + 1];
            }
        }
        log::info("FALKANA_EGL_CHOOSE_CONFIG event={} success={} tid={} thread={} selected_glthread={} returned={} capacity={} display={} renderable_request=0x{:x} surface_request=0x{:x}",
            event, result == EGL_TRUE ? "yes" : "no", tid, threadName,
            selectedThread ? "yes" : "no", numConfig ? *numConfig : 0, configSize,
            static_cast<void*>(display), requestedRenderable, requestedSurface);
        if (result == EGL_TRUE && configs && numConfig && *numConfig > 0) {
            const EGLint keys[] = {EGL_RED_SIZE,EGL_GREEN_SIZE,EGL_BLUE_SIZE,EGL_ALPHA_SIZE,
                EGL_DEPTH_SIZE,EGL_STENCIL_SIZE,EGL_SURFACE_TYPE,EGL_RENDERABLE_TYPE,
                EGL_SAMPLE_BUFFERS,EGL_SAMPLES};
            for (EGLint i = 0; i < *numConfig && i < configSize && i < 8; ++i) {
                EGLint values[10]{};
                for (unsigned k = 0; k < 10; ++k) {
                    if (!eglGetConfigAttrib(display, configs[i], keys[k], &values[k])) values[k] = -1;
                }
                log::info("FALKANA_EGL_CONFIG_CAPTURE event={} index={} config={} rgba={}/{}/{}/{} depth={} stencil={} surface_bits=0x{:x} renderable_bits=0x{:x} sample_buffers={} samples={}",
                    event, i, static_cast<void*>(configs[i]), values[0], values[1], values[2], values[3],
                    values[4], values[5], values[6], values[7], values[8], values[9]);
                const EGLint extraKeys[] = {EGL_CONFIG_ID, EGL_NATIVE_VISUAL_ID, EGL_CONFIG_CAVEAT,
                    EGL_COLOR_BUFFER_TYPE, EGL_LEVEL, EGL_CONFORMANT, EGL_MIN_SWAP_INTERVAL,
                    EGL_MAX_SWAP_INTERVAL, EGL_MAX_PBUFFER_WIDTH, EGL_MAX_PBUFFER_HEIGHT};
                EGLint extra[10]{};
                for (unsigned k = 0; k < 10; ++k) {
                    if (!eglGetConfigAttrib(display, configs[i], extraKeys[k], &extra[k])) extra[k] = -1;
                }
                log::info("FALKANA_EGL_CONFIG_EXTRA event={} index={} config_id={} native_visual_id={} caveat=0x{:x} color_buffer_type=0x{:x} level={} conformant=0x{:x} swap_interval={}/{} max_pbuffer={}x{}",
                    event, i, extra[0], extra[1], extra[2], extra[3], extra[4], extra[5],
                    extra[6], extra[7], extra[8], extra[9]);
            }
        }
    }
    return result;
}

EGLBoolean EGLAPIENTRY observeEglMakeCurrent(
    EGLDisplay display, EGLSurface draw, EGLSurface read, EGLContext context
) {
    auto original = gOriginalMakeCurrent;
    if (!original) return EGL_FALSE;
    const EGLBoolean result = original(display, draw, read, context);
    const unsigned count = gObservedMakeCurrentCount.fetch_add(1) + 1;
    const auto threadName = currentThreadName();
    const auto tid = static_cast<long long>(syscall(SYS_gettid));
    const bool glThread = isGlSurfaceViewThreadName(threadName);
    const bool sameCocosTid = tid == gGlThreadTid.load() && tid != 0;
    if (result == EGL_TRUE && context != EGL_NO_CONTEXT && (glThread || sameCocosTid)) {
        gCocosCurrentContext.store(reinterpret_cast<std::uintptr_t>(context));
        gCocosCurrentSurface.store(reinterpret_cast<std::uintptr_t>(draw));
        gCocosCurrentDisplay.store(reinterpret_cast<std::uintptr_t>(display));
    }
    // This observer deliberately calls only the original system EGL function.
    // It never substitutes a handle or changes the current context.
    if (count <= 32 || glThread || sameCocosTid) {
        log::info("FALKANA_EGL_MAKE_CURRENT_OBSERVER event={} success={} tid={} thread={} gl_thread_candidate={} same_cocos_tid={} display={} draw={} read={} requested_context={} current_system_context={}",
            count, result == EGL_TRUE ? "yes" : "no", tid, threadName,
            glThread ? "yes" : "no", sameCocosTid ? "yes" : "no", static_cast<void*>(display),
            static_cast<void*>(draw), static_cast<void*>(read),
            static_cast<void*>(context), static_cast<void*>(eglGetCurrentContext()));
    }
    return result;
}

void captureWindowDefaultFramebufferBeforeSwap(EGLDisplay display, EGLSurface surface, unsigned swapEvent) {
    // Read-only diagnostic of the actual EGL window surface immediately before
    // the platform swap. Temporarily bind framebuffer 0 only for readback, then
    // restore the exact prior binding. No clear, draw, finish, or buffer mutation.
    if (swapEvent > 5 && swapEvent % 300 != 0) return;
    if (!gAngleGlesHandle || eglGetCurrentContext() == EGL_NO_CONTEXT) {
        log::warn("FALKANA_WINDOW_FB_READBACK event={} status=SKIPPED reason=NO_ANGLE_HANDLE_OR_CONTEXT", swapEvent);
        return;
    }
    using GetIntegervFn = void (GL_APIENTRY *)(GLenum, GLint*);
    using BindFramebufferFn = void (GL_APIENTRY *)(GLenum, GLuint);
    using ReadPixelsFn = void (GL_APIENTRY *)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*);
    using GetErrorFn = GLenum (GL_APIENTRY *)();
    auto getInt = reinterpret_cast<GetIntegervFn>(dlsym(gAngleGlesHandle, "glGetIntegerv"));
    auto bindFramebuffer = reinterpret_cast<BindFramebufferFn>(dlsym(gAngleGlesHandle, "glBindFramebuffer"));
    auto readPixels = reinterpret_cast<ReadPixelsFn>(dlsym(gAngleGlesHandle, ("gl" "Read" "Pixels")));
    auto getError = reinterpret_cast<GetErrorFn>(dlsym(gAngleGlesHandle, "glGetError"));
    if (!getInt || !bindFramebuffer || !readPixels || !getError) {
        log::warn("FALKANA_WINDOW_FB_READBACK event={} status=SKIPPED reason=GL_ENTRYPOINT_MISSING get_int={} bind_fbo={} read_pixels={} get_error={}",
            swapEvent, getInt ? "yes" : "no", bindFramebuffer ? "yes" : "no",
            readPixels ? "yes" : "no", getError ? "yes" : "no");
        return;
    }
    EGLint width = 0, height = 0;
    const EGLBoolean sizeOk = eglQuerySurface(display, surface, EGL_WIDTH, &width) &&
        eglQuerySurface(display, surface, EGL_HEIGHT, &height);
    if (!sizeOk || width <= 0 || height <= 0) {
        log::warn("FALKANA_WINDOW_FB_READBACK event={} status=SKIPPED reason=SURFACE_SIZE_UNAVAILABLE egl_error=0x{:x}",
            swapEvent, eglGetError());
        return;
    }
    GLint previousFramebuffer = 0;
    GLint viewport[4]{};
    getInt(GL_FRAMEBUFFER_BINDING, &previousFramebuffer);
    getInt(GL_VIEWPORT, viewport);
    const GLenum errorBefore = getError();
    if (previousFramebuffer != 0) bindFramebuffer(GL_FRAMEBUFFER, 0);
    const GLint xs[3] = {width / 4, width / 2, (width * 3) / 4};
    const GLint ys[3] = {height / 2, height / 2, height / 2};
    unsigned nonBlack = 0;
    std::uint64_t hash = 1469598103934665603ull;
    for (int i = 0; i < 3; ++i) {
        GLubyte rgba[4]{};
        readPixels(xs[i], ys[i], 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        if (rgba[0] || rgba[1] || rgba[2]) ++nonBlack;
        for (GLubyte channel : rgba) { hash ^= channel; hash *= 1099511628211ull; }
        log::info("FALKANA_WINDOW_FB_PIXEL event={} sample={} xy={},{} rgba={},{},{},{}",
            swapEvent, i, xs[i], ys[i], rgba[0], rgba[1], rgba[2], rgba[3]);
    }
    // A single compact thumbnail distinguishes a genuinely rendered game frame
    // from isolated non-black pixels. This is a one-shot read-only diagnostic at
    // swap 300, after startup/loading has settled; it does not draw or clear.
    if (swapEvent == 300) {
        const std::size_t fullBytes = static_cast<std::size_t>(width) *
            static_cast<std::size_t>(height) * 4u;
        std::vector<GLubyte> fullPixels(fullBytes);
        readPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, fullPixels.data());
        const GLenum thumbnailReadError = getError();
        if (thumbnailReadError == GL_NO_ERROR) {
            constexpr int thumbWidth = 48;
            constexpr int thumbHeight = 27;
            std::string ppm = "P6\\n48 27\\n255\\n";
            ppm.reserve(ppm.size() + thumbWidth * thumbHeight * 3);
            for (int ty = 0; ty < thumbHeight; ++ty) {
                const int sy = std::min(height - 1, ((ty * 2 + 1) * height) / (thumbHeight * 2));
                for (int tx = 0; tx < thumbWidth; ++tx) {
                    const int sx = std::min(width - 1, ((tx * 2 + 1) * width) / (thumbWidth * 2));
                    const std::size_t offset = (static_cast<std::size_t>(sy) *
                        static_cast<std::size_t>(width) + static_cast<std::size_t>(sx)) * 4u;
                    ppm.push_back(static_cast<char>(fullPixels[offset]));
                    ppm.push_back(static_cast<char>(fullPixels[offset + 1]));
                    ppm.push_back(static_cast<char>(fullPixels[offset + 2]));
                }
            }
            static constexpr char b64[] =
                "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            std::string encoded;
            encoded.reserve(((ppm.size() + 2) / 3) * 4);
            for (std::size_t i = 0; i < ppm.size(); i += 3) {
                const unsigned a = static_cast<unsigned char>(ppm[i]);
                const unsigned b = i + 1 < ppm.size() ? static_cast<unsigned char>(ppm[i + 1]) : 0u;
                const unsigned c = i + 2 < ppm.size() ? static_cast<unsigned char>(ppm[i + 2]) : 0u;
                const unsigned triple = (a << 16) | (b << 8) | c;
                encoded.push_back(b64[(triple >> 18) & 63]);
                encoded.push_back(b64[(triple >> 12) & 63]);
                encoded.push_back(i + 1 < ppm.size() ? b64[(triple >> 6) & 63] : '=');
                encoded.push_back(i + 2 < ppm.size() ? b64[triple & 63] : '=');
            }
            log::info("FALKANA_WINDOW_FB_THUMBNAIL event={} source={}x{} thumbnail={}x{} encoding=PPM_BASE64 data={}",
                swapEvent, width, height, thumbWidth, thumbHeight, encoded);
        } else {
            log::warn("FALKANA_WINDOW_FB_THUMBNAIL event={} status=READ_FAILED gl_error=0x{:x}",
                swapEvent, thumbnailReadError);
        }
    }
    if (previousFramebuffer != 0) bindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previousFramebuffer));
    const GLenum errorAfter = getError();
    log::info("FALKANA_WINDOW_FB_READBACK event={} status=CAPTURED surface={}x{} framebuffer_before={} framebuffer_read=0 viewport={},{},{},{} samples=3 non_black={} fnv64={:x} gl_error_before=0x{:x} gl_error_after=0x{:x} context={} method=DEFAULT_FB_PRE_SWAP_NO_FINISH_RESTORE_FBO",
        swapEvent, width, height, previousFramebuffer,
        viewport[0], viewport[1], viewport[2], viewport[3], nonBlack, hash,
        errorBefore, errorAfter, static_cast<void*>(eglGetCurrentContext()));
}

EGLBoolean EGLAPIENTRY observeEglSwapBuffers(EGLDisplay display, EGLSurface surface) {
    auto original = gOriginalSwapBuffers;
    if (!original) return EGL_FALSE;
    const unsigned nextSwapEvent = gObservedSwapCount.load(std::memory_order_relaxed) + 1;
    const EGLBoolean result = original(display, surface);
    const unsigned count = gObservedSwapCount.fetch_add(1) + 1;
    const auto threadName = currentThreadName();
    const auto tid = static_cast<long long>(syscall(SYS_gettid));
    const bool glThread = isGlSurfaceViewThreadName(threadName);
    const auto currentContext = eglGetCurrentContext();
    const bool sameCocosTid = tid == gGlThreadTid.load() && tid != 0;
    const bool cocosSurfaceMatch = reinterpret_cast<std::uintptr_t>(surface) == gLastGlSurface.load() ||
        reinterpret_cast<std::uintptr_t>(surface) == gCocosCurrentSurface.load();
    const bool cocosContextMatch = reinterpret_cast<std::uintptr_t>(currentContext) == gCocosCurrentContext.load() && currentContext != EGL_NO_CONTEXT;
    const bool cocosCandidate = sameCocosTid || cocosSurfaceMatch || cocosContextMatch;
    if (count <= 8 || count % 300 == 0 || cocosCandidate) {
        log::info("FALKANA_EGL_SWAP_OBSERVER event={} success={} tid={} thread={} gl_thread_candidate={} same_cocos_tid={} cocos_surface_match={} cocos_context_match={} cocos_candidate={} display={} surface={} current_system_context={} tracked_cocos_context={} tracked_cocos_surface={}",
            count, result == EGL_TRUE ? "yes" : "no", tid, threadName,
            glThread ? "yes" : "no", sameCocosTid ? "yes" : "no",
            cocosSurfaceMatch ? "yes" : "no", cocosContextMatch ? "yes" : "no",
            cocosCandidate ? "yes" : "no", static_cast<void*>(display),
            static_cast<void*>(surface), static_cast<void*>(currentContext),
            reinterpret_cast<void*>(gCocosCurrentContext.load()),
            reinterpret_cast<void*>(gCocosCurrentSurface.load()));
    }
    return result;
}

template<class Fn, class Detour>
bool installPassThroughEglObserver(const char* name, Detour detour, Fn& originalOut,
                                   tulip::hook::AbstractFunction abstract) {
    void* target = dlsym(RTLD_DEFAULT, name);
    if (!target) {
        log::error("FALKANA_EGL_LIFECYCLE_OBSERVER symbol={} status=SKIPPED reason=SYSTEM_SYMBOL_NOT_FOUND", name);
        return false;
    }
    Dl_info ownerInfo{};
    const char* owner = symbolOwner(target, ownerInfo);
    if (!owner || !std::strstr(owner, "libEGL.so")) {
        log::error("FALKANA_EGL_LIFECYCLE_OBSERVER symbol={} status=SKIPPED reason=UNEXPECTED_OWNER owner={}", name, owner ? owner : "unknown");
        return false;
    }
    tulip::hook::WrapperMetadata metadata{
        .m_convention = geode::hook::createConvention(tulip::hook::TulipConvention::Default),
        .m_abstract = abstract
    };
    auto wrapped = geode::hook::createWrapper(target, metadata);
    if (wrapped.isErr()) {
        log::error("FALKANA_EGL_LIFECYCLE_OBSERVER symbol={} status=SKIPPED reason=ORIGINAL_WRAPPER_FAILED error={}", name, wrapped.unwrapErr());
        return false;
    }
    originalOut = reinterpret_cast<Fn>(wrapped.unwrap());
    auto hook = Mod::get()->hook(target, detour, std::string("Falkana observe ") + name,
                                 tulip::hook::TulipConvention::Default);
    if (hook.isErr()) {
        originalOut = nullptr;
        log::error("FALKANA_EGL_LIFECYCLE_OBSERVER symbol={} status=SKIPPED reason=HOOK_INSTALL_FAILED error={}", name, hook.unwrapErr());
        return false;
    }
    gEglObservationHooks.push_back(hook.unwrap());
    log::info("FALKANA_EGL_LIFECYCLE_OBSERVER symbol={} status=INSTALLED owner={} mode=PASS_THROUGH_ONLY", name, owner);
    return true;
}

bool installEglLifecycleObservers() {
#if defined(GEODE_IS_ANDROID64)
    const bool getDisplayOk = installPassThroughEglObserver(
        "eglGetDisplay", &observeEglGetDisplay, gOriginalGetDisplay,
        tulip::hook::AbstractFunction::from<EGLDisplay(EGLNativeDisplayType)>());
    const bool initializeOk = installPassThroughEglObserver(
        "eglInitialize", &observeEglInitialize, gOriginalInitialize,
        tulip::hook::AbstractFunction::from<EGLBoolean(EGLDisplay, EGLint*, EGLint*)>());
    const bool chooseConfigOk = installPassThroughEglObserver(
        "eglChooseConfig", &observeEglChooseConfig, gOriginalChooseConfig,
        tulip::hook::AbstractFunction::from<EGLBoolean(EGLDisplay, const EGLint*, EGLConfig*, EGLint, EGLint*)>());
    const bool createContextOk = installPassThroughEglObserver(
        "eglCreateContext", &observeEglCreateContext, gOriginalCreateContext,
        tulip::hook::AbstractFunction::from<EGLContext(EGLDisplay, EGLConfig, EGLContext, const EGLint*)>());
    const bool destroyContextOk = installPassThroughEglObserver(
        "eglDestroyContext", &observeEglDestroyContext, gOriginalDestroyContext,
        tulip::hook::AbstractFunction::from<EGLBoolean(EGLDisplay, EGLContext)>());
    const bool makeCurrentOk = installPassThroughEglObserver(
        "eglMakeCurrent", &observeEglMakeCurrent, gOriginalMakeCurrent,
        tulip::hook::AbstractFunction::from<EGLBoolean(EGLDisplay, EGLSurface, EGLSurface, EGLContext)>());
    const bool swapOk = installPassThroughEglObserver(
        "eglSwapBuffers", &observeEglSwapBuffers, gOriginalSwapBuffers,
        tulip::hook::AbstractFunction::from<EGLBoolean(EGLDisplay, EGLSurface)>());
    log::info("FALKANA_EGL_LIFECYCLE_OBSERVER summary get_display={} initialize={} choose_config={} create_context={} destroy_context={} make_current={} swap_buffers={} policy=ORIGINAL_SYSTEM_EGL_PASSTHROUGH angle_redirect=NONE",
        getDisplayOk ? "installed" : "missing", initializeOk ? "installed" : "missing",
        chooseConfigOk ? "installed" : "missing", createContextOk ? "installed" : "missing", destroyContextOk ? "installed" : "missing",
        makeCurrentOk ? "installed" : "missing", swapOk ? "installed" : "missing");
    return getDisplayOk && initializeOk && chooseConfigOk && createContextOk && destroyContextOk && makeCurrentOk && swapOk;
#else
    return false;
#endif
}

bool installEglCreateWindowSurfaceObserver() {
#if defined(GEODE_IS_ANDROID64)
    void* target = dlsym(RTLD_DEFAULT, "eglCreateWindowSurface");
    if (!target) {
        log::error("FALKANA_EGL_WINDOW_OBSERVER status=SKIPPED reason=SYSTEM_SYMBOL_NOT_FOUND");
        return false;
    }

    Dl_info ownerInfo{};
    const char* owner = symbolOwner(target, ownerInfo);
    if (!owner || !std::strstr(owner, "libEGL.so")) {
        log::error("FALKANA_EGL_WINDOW_OBSERVER status=SKIPPED reason=UNEXPECTED_SYMBOL_OWNER owner={}",
                   owner ? owner : "unknown");
        return false;
    }

    // Prepare a callable original-function wrapper before enabling the hook.
    // The hook observes the system call; it never redirects it to ANGLE.
    tulip::hook::WrapperMetadata metadata{
        .m_convention = geode::hook::createConvention(tulip::hook::TulipConvention::Default),
        .m_abstract = tulip::hook::AbstractFunction::from<EGLSurface(EGLDisplay, EGLConfig, EGLNativeWindowType, const EGLint*)>()
    };
    auto wrapped = geode::hook::createWrapper(target, metadata);
    if (wrapped.isErr()) {
        log::error("FALKANA_EGL_WINDOW_OBSERVER status=SKIPPED reason=ORIGINAL_WRAPPER_FAILED error={}",                   wrapped.unwrapErr());
        return false;
    }

    gOriginalCreateWindowSurface = reinterpret_cast<CreateWindowSurfaceFn>(wrapped.unwrap());
    auto hook = Mod::get()->hook(
        target, &observeEglCreateWindowSurface,
        "Falkana observe eglCreateWindowSurface",
        tulip::hook::TulipConvention::Default
    );
    if (hook.isErr()) {
        gOriginalCreateWindowSurface = nullptr;
        log::error("FALKANA_EGL_WINDOW_OBSERVER status=SKIPPED reason=HOOK_INSTALL_FAILED error={}",
                   hook.unwrapErr());
        return false;
    }

    gEglObservationHooks.push_back(hook.unwrap());
    log::info("FALKANA_EGL_WINDOW_OBSERVER status=INSTALLED symbol_owner={} mode=PASS_THROUGH_ONLY egl_redirect=NONE makecurrent_hook=NO swap_hook=NO",
              owner);
    return true;
#else
    return false;
#endif
}

void rollbackAngleEglHooks();
bool resolveAngleEglFunctions();
void runAnglePrivateVulkanProbe();
bool installAngleEglHooks();
#define FALKANA_DECLARE_EGL(name) decltype(&::name) gAngle_##name = nullptr; decltype(&::name) gSystem_##name = nullptr
FALKANA_DECLARE_EGL(eglGetDisplay); FALKANA_DECLARE_EGL(eglInitialize); FALKANA_DECLARE_EGL(eglTerminate); FALKANA_DECLARE_EGL(eglGetConfigs); FALKANA_DECLARE_EGL(eglChooseConfig); FALKANA_DECLARE_EGL(eglGetConfigAttrib); FALKANA_DECLARE_EGL(eglCreateWindowSurface); FALKANA_DECLARE_EGL(eglCreatePbufferSurface); FALKANA_DECLARE_EGL(eglDestroySurface); FALKANA_DECLARE_EGL(eglQuerySurface); FALKANA_DECLARE_EGL(eglCreateContext); FALKANA_DECLARE_EGL(eglDestroyContext); FALKANA_DECLARE_EGL(eglMakeCurrent); FALKANA_DECLARE_EGL(eglGetCurrentContext); FALKANA_DECLARE_EGL(eglGetCurrentSurface); FALKANA_DECLARE_EGL(eglGetCurrentDisplay); FALKANA_DECLARE_EGL(eglQueryContext); FALKANA_DECLARE_EGL(eglWaitGL); FALKANA_DECLARE_EGL(eglWaitNative); FALKANA_DECLARE_EGL(eglSwapBuffers); FALKANA_DECLARE_EGL(eglCopyBuffers); FALKANA_DECLARE_EGL(eglGetError); FALKANA_DECLARE_EGL(eglQueryString); FALKANA_DECLARE_EGL(eglBindAPI); FALKANA_DECLARE_EGL(eglQueryAPI); FALKANA_DECLARE_EGL(eglReleaseThread); FALKANA_DECLARE_EGL(eglSurfaceAttrib); FALKANA_DECLARE_EGL(eglBindTexImage); FALKANA_DECLARE_EGL(eglReleaseTexImage); FALKANA_DECLARE_EGL(eglSwapInterval); FALKANA_DECLARE_EGL(eglGetProcAddress);
#undef FALKANA_DECLARE_EGL

bool isAngleGameThread() {
    const auto tid = static_cast<long long>(syscall(SYS_gettid));
    return gAngleGameThreadRouting.load() && tid != 0 && tid == gGlThreadTid.load();
}

// eglSwapBuffers is surface-scoped, not context-scoped. Android may dispatch
// the final Surface swap from a framework thread different from the GLThread.
// Route only the exact EGLDisplay/EGLSurface pair previously made current by
// Cocos; never send unrelated framework surfaces to ANGLE.
bool isAngleTrackedGameSurface(EGLDisplay display, EGLSurface surface) {
    return gAngleGameThreadRouting.load() &&
        display != EGL_NO_DISPLAY && surface != EGL_NO_SURFACE &&
        reinterpret_cast<std::uintptr_t>(display) == gCocosCurrentDisplay.load() &&
        reinterpret_cast<std::uintptr_t>(surface) == gCocosCurrentSurface.load();
}

using AngleGlGetString = const unsigned char* (*)(unsigned int);
using AngleGetPlatformDisplay = EGLDisplay (*)(EGLenum, void*, const EGLint*);
AngleGlGetString gAngleGlGetString = nullptr;
AngleGetPlatformDisplay gAngleGetPlatformDisplayExt = nullptr;
constexpr EGLenum FALKANA_EGL_PLATFORM_ANGLE = 0x3202;
constexpr EGLint FALKANA_EGL_PLATFORM_ANGLE_TYPE = 0x3203;
constexpr EGLint FALKANA_EGL_PLATFORM_ANGLE_TYPE_VULKAN = 0x3450;
constexpr EGLint FALKANA_EGL_PLATFORM_ANGLE_DEVICE_TYPE = 0x3209;
constexpr EGLint FALKANA_EGL_PLATFORM_ANGLE_DEVICE_TYPE_HARDWARE = 0x320A;
constexpr EGLint FALKANA_EGL_PLATFORM_ANGLE_DEBUG_LAYERS_ENABLED = 0x3451;

bool isPinnedArm64Elf(const geode::ByteVector& bytes) {
    if (bytes.size() < sizeof(Elf64_Ehdr)) return false;
    Elf64_Ehdr header{};
    std::memcpy(&header, bytes.data(), sizeof(header));
    return header.e_ident[EI_MAG0] == ELFMAG0 &&
           header.e_ident[EI_MAG1] == ELFMAG1 &&
           header.e_ident[EI_MAG2] == ELFMAG2 &&
           header.e_ident[EI_MAG3] == ELFMAG3 &&
           header.e_ident[EI_CLASS] == ELFCLASS64 &&
           header.e_ident[EI_DATA] == ELFDATA2LSB &&
           header.e_machine == EM_AARCH64;
}

void logAngleSymbol(void* handle, const char* library, const char* symbol) {
    void* address = handle ? dlsym(handle, symbol) : nullptr;
    Dl_info info{};
    const char* owner = symbolOwner(address, info);
    log::info("FALKANA_ANGLE_RUNTIME_SYMBOL library={} symbol={} available={} owner={}",
              library, symbol, address ? "yes" : "no", owner);
}

void stageAndLoadAngleRuntime() {
#if defined(GEODE_IS_ANDROID64)
    auto* mod = Mod::get();
    if (!mod) {
        log::error("FALKANA_ANGLE_RUNTIME status=FAIL reason=MOD_HANDLE_UNAVAILABLE");
        return;
    }

    const auto resourceDir = mod->getResourcesDir() / "angle";
    const auto runtimeDir = mod->getTempDir() / "angle-runtime";
    if (!utils::file::createDirectoryAll(runtimeDir)) {
        log::error("FALKANA_ANGLE_RUNTIME status=FAIL reason=RUNTIME_DIRECTORY_CREATE_FAILED path={}",
                   runtimeDir.string());
        return;
    }

    // The four libraries are embedded in the .geode package by CI. Copy them
    // into Geode's app-private per-mod runtime directory before dlopen.
    for (const auto& library : kAngleRuntimeLibraries) {
        const auto source = resourceDir / library.name;
        const auto destination = runtimeDir / library.name;
        auto readResult = utils::file::readBinary(source);
        if (!readResult) {
            log::error("FALKANA_ANGLE_RUNTIME status=FAIL reason=RESOURCE_READ_FAILED file={} path={}",
                       library.name, source.string());
            return;
        }

        auto bytes = std::move(readResult).unwrap();
        // The CI workflow pins the upstream ANGLE prebuilts to an immutable
        // source revision. Validate ABI here rather than hard-coding file sizes,
        // which legitimately change between ANGLE revisions.
        if (bytes.size() < sizeof(Elf64_Ehdr) || bytes.size() > 64u * 1024u * 1024u ||
            !isPinnedArm64Elf(bytes)) {
            log::error("FALKANA_ANGLE_RUNTIME status=FAIL reason=RESOURCE_VALIDATION_FAILED file={} bytes={} arm64_elf=no_or_invalid",
                       library.name, bytes.size());
            return;
        }

        auto writeResult = utils::file::writeBinary(destination, bytes);
        if (!writeResult) {
            log::error("FALKANA_ANGLE_RUNTIME status=FAIL reason=RUNTIME_COPY_FAILED file={} path={}",
                       library.name, destination.string());
            return;
        }
        log::info("FALKANA_ANGLE_RUNTIME staged file={} bytes={} path={}",
                  library.name, bytes.size(), destination.string());
    }

    // Load only uniquely named ANGLE DSOs, locally scoped. This does not
    // interpose system GLES, create an EGL context, or change Cocos GOT slots.
    struct LoadedLibrary { const char* name; void* handle; };
    std::vector<LoadedLibrary> loaded;
    const char* loadOrder[] = {
        "libGLESv2_angle.so",
        "libEGL_angle.so",
        "libGLESv1_CM_angle.so",
        "libfeature_support_angle.so"
    };

    for (const char* name : loadOrder) {
        const auto path = runtimeDir / name;
        dlerror();
        void* handle = dlopen(path.string().c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!handle) {
            const char* error = dlerror();
            log::error("FALKANA_ANGLE_RUNTIME load=FAIL file={} error={}",
                       name, error ? error : "unknown dlopen error");
            log::warn("FALKANA_ANGLE_RUNTIME no EGL/GLES dispatch changes were made; Cocos remains on its current driver");
            return;
        }
        gAngleRuntimeHandles.push_back(handle);
        loaded.push_back({name, handle});
        if (std::strcmp(name, "libEGL_angle.so") == 0) gAngleEglHandle = handle;
        if (std::strcmp(name, "libGLESv2_angle.so") == 0) gAngleGlesHandle = handle;
        log::info("FALKANA_ANGLE_RUNTIME load=PASS file={} path={}", name, path.string());
    }

    auto findHandle = [&loaded](const char* name) -> void* {
        for (const auto& item : loaded) {
            if (std::strcmp(item.name, name) == 0) return item.handle;
        }
        return nullptr;
    };

    logAngleSymbol(findHandle("libEGL_angle.so"), "libEGL_angle.so", "eglGetProcAddress");
    logAngleSymbol(findHandle("libEGL_angle.so"), "libEGL_angle.so", "eglGetDisplay");
    logAngleSymbol(findHandle("libEGL_angle.so"), "libEGL_angle.so", "eglInitialize");
    logAngleSymbol(findHandle("libEGL_angle.so"), "libEGL_angle.so", "eglCreateContext");
    logAngleSymbol(findHandle("libEGL_angle.so"), "libEGL_angle.so", "eglMakeCurrent");
    logAngleSymbol(findHandle("libGLESv2_angle.so"), "libGLESv2_angle.so", "glGetString");
    logAngleSymbol(findHandle("libGLESv2_angle.so"), "libGLESv2_angle.so", "glDrawElements");
    logAngleSymbol(findHandle("libGLESv2_angle.so"), "libGLESv2_angle.so", "glDrawArrays");

    // Resolve ANGLE entry points now, while the runtime is loaded. The selective
    // EGL router is armed after all system-original trampolines are installed;
    // only the validated game GLThread will receive ANGLE handles.
    if (!resolveAngleEglFunctions()) {
        gAngleHandoffEnabled.store(false);
        log::error("FALKANA_ANGLE_RUNTIME status=READY_FAILED reason=ANGLE_EGL_ENTRYPOINT_RESOLUTION");
    } else {
        log::info("FALKANA_ANGLE_RUNTIME status=READY_FOR_THREAD_SELECTIVE_ROUTING backend=VULKAN");
    }
    log::info("FALKANA_ANGLE_RUNTIME status=LIBRARIES_LOADED_BEFORE_ROUTER egl_context_created=no frame_presented=no");
#else
    log::info("FALKANA_ANGLE_RUNTIME status=SKIPPED reason=ANDROID64_ONLY");
#endif
}



bool patchCocosGlesRelocations();
bool rollbackGlesRelocationPatches(const char* reason);

#define FWD(ret, name, params, args, fallback) ret EGLAPIENTRY falkana_##name params { if (gAngleHandoffEnabled.load() && isAngleGameThread() && gAngle_##name) return gAngle_##name args; return gSystem_##name ? gSystem_##name args : fallback; }
EGLDisplay EGLAPIENTRY falkana_eglGetDisplay(EGLNativeDisplayType d) {
    const auto tid = static_cast<long long>(syscall(SYS_gettid));
    // This entry point is installed only in libcocos2dcpp.so's EGL GOT slots.
    // Therefore its caller scope, not a Java/GLSurfaceView thread-name guess,
    // identifies the game's EGL lifecycle.
    if (gAngleHandoffEnabled.load()) {
        long long expected = 0;
        (void)gGlThreadTid.compare_exchange_strong(expected, tid);
        long long firstExpected = 0;
        (void)gFirstGlThreadTid.compare_exchange_strong(firstExpected, tid);
        if (gGlThreadTid.load() == tid && gAngleGetPlatformDisplayExt) {
            // Patch Cocos GLES imports before it creates the first context, so
            // every GL entry point and the EGL context belong to the same ANGLE
            // Vulkan backend from the beginning.
            if (!gAngleGlesDispatchReady.load()) {
                if (!patchCocosGlesRelocations()) {
                    gAngleHandoffEnabled.store(false);
                    if (!gGlesSystemFallbackSafe.load()) {
                        log::error("FALKANA_ANGLE_ROUTE status=BLOCKED reason=PARTIAL_GLES_PATCH_ROLLBACK_FAILED tid={}", tid);
                        return EGL_NO_DISPLAY;
                    }
                    log::error("FALKANA_ANGLE_ROUTE status=FALLBACK_TO_SYSTEM reason=GLES_RELOCATION_COMMIT_FAILED tid={}", tid);
                    return gSystem_eglGetDisplay ? gSystem_eglGetDisplay(d) : EGL_NO_DISPLAY;
                }
                gAngleGlesDispatchReady.store(true);
                log::info("FALKANA_ANGLE_GLES_PATCH status=COMMITTED slots=85");
            }
            const EGLint attrs[] = {
                FALKANA_EGL_PLATFORM_ANGLE_TYPE, FALKANA_EGL_PLATFORM_ANGLE_TYPE_VULKAN,
                FALKANA_EGL_PLATFORM_ANGLE_DEVICE_TYPE, FALKANA_EGL_PLATFORM_ANGLE_DEVICE_TYPE_HARDWARE,
                FALKANA_EGL_PLATFORM_ANGLE_DEBUG_LAYERS_ENABLED, EGL_FALSE,
                EGL_NONE
            };
            EGLDisplay angleDisplay = gAngleGetPlatformDisplayExt(
                FALKANA_EGL_PLATFORM_ANGLE, EGL_DEFAULT_DISPLAY, attrs);
            if (angleDisplay != EGL_NO_DISPLAY) {
                gAngleGameThreadRouting.store(true);
                if (gAngleEglGetDisplayCalls.fetch_add(1) == 0) {
                    log::info("FALKANA_ANGLE_EGL_CALL eglGetDisplay routed=ANGLE backend=VULKAN device=HARDWARE validation_layers=OFF tid={} display={}",
                        tid, static_cast<void*>(angleDisplay));
                }
                return angleDisplay;
            }
            const bool restored = rollbackGlesRelocationPatches("ANGLE_GET_PLATFORM_DISPLAY_FAILED");
            gGlesSystemFallbackSafe.store(restored);
            gAngleHandoffEnabled.store(false);
            if (!restored) {
                log::error("FALKANA_ANGLE_ROUTE status=BLOCKED reason=GLES_ROLLBACK_FAILED stage=GET_PLATFORM_DISPLAY tid={}", tid);
                return EGL_NO_DISPLAY;
            }
            log::error("FALKANA_ANGLE_ROUTE status=FALLBACK_TO_SYSTEM stage=GET_PLATFORM_DISPLAY tid={}", tid);
        }
        else {
            log::warn("FALKANA_ANGLE_ROUTE status=SYSTEM_FALLBACK reason=NON_PRIMARY_COCOS_EGL_THREAD tid={} primary_tid={}",
                tid, gGlThreadTid.load());
        }
    }
    return gSystem_eglGetDisplay ? gSystem_eglGetDisplay(d) : EGL_NO_DISPLAY;
}
FWD(EGLBoolean,eglInitialize,(EGLDisplay d,EGLint* a,EGLint* b),(d,a,b),EGL_FALSE)
EGLBoolean EGLAPIENTRY falkana_eglDestroySurface(EGLDisplay d, EGLSurface s) {
    const bool angleOwned = isAngleGameThread() || isAngleTrackedGameSurface(d, s) ||
        (d != EGL_NO_DISPLAY && reinterpret_cast<std::uintptr_t>(d) == gCocosCurrentDisplay.load());
    auto fn = angleOwned ? gAngle_eglDestroySurface : gSystem_eglDestroySurface;
    if (!fn) return EGL_FALSE;
    const EGLBoolean result = fn(d, s);
    if (angleOwned && result == EGL_TRUE) {
        auto expected = reinterpret_cast<std::uintptr_t>(s);
        (void)gCocosCurrentSurface.compare_exchange_strong(expected, 0);
        if (reinterpret_cast<std::uintptr_t>(s) == gLastGlSurface.load()) {
            gLastGlSurface.store(0);
            gLastGlWindow.store(0);
        }
        log::info("FALKANA_ANGLE_EGL_LIFECYCLE destroy_surface=ANGLE success=yes tracked_surface_cleared=yes");
    }
    return result;
}
EGLBoolean EGLAPIENTRY falkana_eglDestroyContext(EGLDisplay d, EGLContext c) {
    const bool angleOwned = isAngleGameThread() ||
        (d != EGL_NO_DISPLAY && reinterpret_cast<std::uintptr_t>(d) == gCocosCurrentDisplay.load()) ||
        (c != EGL_NO_CONTEXT && reinterpret_cast<std::uintptr_t>(c) == gCocosCurrentContext.load());
    auto fn = angleOwned ? gAngle_eglDestroyContext : gSystem_eglDestroyContext;
    if (!fn) return EGL_FALSE;
    const EGLBoolean result = fn(d, c);
    if (angleOwned && result == EGL_TRUE &&
        reinterpret_cast<std::uintptr_t>(c) == gCocosCurrentContext.load()) {
        gCocosCurrentContext.store(0);
        gCocosCurrentSurface.store(0);
        gCocosCurrentDisplay.store(0);
        log::info("FALKANA_ANGLE_EGL_LIFECYCLE destroy_context=ANGLE success=yes tracked_context_cleared=yes");
    }
    return result;
}
EGLBoolean EGLAPIENTRY falkana_eglQuerySurface(EGLDisplay d, EGLSurface s, EGLint a, EGLint* v) {
    const bool angleOwned = isAngleGameThread() || isAngleTrackedGameSurface(d, s);
    auto fn = angleOwned ? gAngle_eglQuerySurface : gSystem_eglQuerySurface;
    return fn ? fn(d, s, a, v) : EGL_FALSE;
}
EGLBoolean EGLAPIENTRY falkana_eglSwapInterval(EGLDisplay d, EGLint i) {
    const bool angleOwned = isAngleGameThread() ||
        (d != EGL_NO_DISPLAY && reinterpret_cast<std::uintptr_t>(d) == gCocosCurrentDisplay.load());
    auto fn = angleOwned ? gAngle_eglSwapInterval : gSystem_eglSwapInterval;
    return fn ? fn(d, i) : EGL_FALSE;
}

FWD(EGLBoolean,eglTerminate,(EGLDisplay d),(d),EGL_FALSE)
FWD(EGLBoolean,eglGetConfigs,(EGLDisplay d,EGLConfig* c,EGLint n,EGLint* count),(d,c,n,count),EGL_FALSE)
FWD(EGLBoolean,eglGetConfigAttrib,(EGLDisplay d,EGLConfig c,EGLint a,EGLint* v),(d,c,a,v),EGL_FALSE)
EGLBoolean EGLAPIENTRY falkana_eglChooseConfig(
    EGLDisplay d, const EGLint* attrs, EGLConfig* configs, EGLint capacity, EGLint* count
) {
    const bool angleRoute = isAngleGameThread() ||
        (d != EGL_NO_DISPLAY && reinterpret_cast<std::uintptr_t>(d) == gCocosCurrentDisplay.load());
    auto fn = angleRoute ? gAngle_eglChooseConfig : gSystem_eglChooseConfig;
    if (!fn) return EGL_FALSE;
    EGLint found = 0;
    EGLBoolean ok = fn(d, attrs, configs, capacity, &found);
    if (count) *count = found;
    if (angleRoute) {
        log::info("FALKANA_ANGLE_EGL_CONFIG choose success={} capacity={} returned={} first_config={}",
            ok == EGL_TRUE ? "yes" : "no", capacity, found,
            (ok == EGL_TRUE && found > 0 && configs) ? "present" : "none");
    }
    return ok;
}
EGLSurface EGLAPIENTRY falkana_eglCreateWindowSurface(
    EGLDisplay d, EGLConfig config, EGLNativeWindowType window, const EGLint* attrs
) {
    const bool angleRoute = isAngleGameThread() ||
        (d != EGL_NO_DISPLAY && reinterpret_cast<std::uintptr_t>(d) == gCocosCurrentDisplay.load());
    auto fn = angleRoute ? gAngle_eglCreateWindowSurface : gSystem_eglCreateWindowSurface;
    if (!fn) return EGL_NO_SURFACE;

    EGLint visual = 0, configId = 0, surfaceBits = 0;
    EGLint configRed = 0, configGreen = 0, configBlue = 0, configAlpha = 0;
    if (angleRoute && config != nullptr && gAngle_eglGetConfigAttrib) {
        (void)gAngle_eglGetConfigAttrib(d, config, EGL_NATIVE_VISUAL_ID, &visual);
        (void)gAngle_eglGetConfigAttrib(d, config, EGL_CONFIG_ID, &configId);
        (void)gAngle_eglGetConfigAttrib(d, config, EGL_SURFACE_TYPE, &surfaceBits);
        (void)gAngle_eglGetConfigAttrib(d, config, EGL_RED_SIZE, &configRed);
        (void)gAngle_eglGetConfigAttrib(d, config, EGL_GREEN_SIZE, &configGreen);
        (void)gAngle_eglGetConfigAttrib(d, config, EGL_BLUE_SIZE, &configBlue);
        (void)gAngle_eglGetConfigAttrib(d, config, EGL_ALPHA_SIZE, &configAlpha);
    }

    int nativeFormatBefore = 0, nativeFormatAfter = 0;
    int nativeWidth = 0, nativeHeight = 0, geometryResult = 0;
#if defined(GEODE_IS_ANDROID64)
    if (angleRoute && window) {
        auto* nativeWindow = reinterpret_cast<ANativeWindow*>(window);
        nativeFormatBefore = ANativeWindow_getFormat(nativeWindow);
        nativeFormatAfter = nativeFormatBefore;
        nativeWidth = ANativeWindow_getWidth(nativeWindow);
        nativeHeight = ANativeWindow_getHeight(nativeWindow);

        // If ANGLE leaves EGL_NATIVE_VISUAL_ID unspecified, use the selected
        // EGLConfig's explicit channel sizes to choose the Android buffer format.
        // Adreno 610 reported an RGBA8 config with an RGB565 native window;
        // ANGLE then changed that window during surface creation. Align it first
        // so BufferQueue and ANGLE agree before the first presented frame.
        if (visual > 0 && nativeFormatBefore != visual) {
            geometryResult = ANativeWindow_setBuffersGeometry(nativeWindow, 0, 0, visual);
            nativeFormatAfter = ANativeWindow_getFormat(nativeWindow);
            log::warn("FALKANA_ANGLE_NATIVE_FORMAT action=ALIGN_VISUAL result={} visual={} before={} after={} size={}x{}",
                geometryResult == 0 ? "SUCCESS" : "FAILED", visual,
                nativeFormatBefore, nativeFormatAfter, nativeWidth, nativeHeight);
        } else if (visual == 0 && configRed >= 8 && configGreen >= 8 &&
                   configBlue >= 8 && configAlpha >= 8 &&
                   nativeFormatBefore != WINDOW_FORMAT_RGBA_8888) {
            geometryResult = ANativeWindow_setBuffersGeometry(
                nativeWindow, 0, 0, WINDOW_FORMAT_RGBA_8888);
            nativeFormatAfter = ANativeWindow_getFormat(nativeWindow);
            log::warn("FALKANA_ANGLE_NATIVE_FORMAT action=ALIGN_UNSPECIFIED_RGBA8 result={} before={} after={} config_rgba={}/{}/{}/{} size={}x{}",
                geometryResult == 0 ? "SUCCESS" : "FAILED",
                nativeFormatBefore, nativeFormatAfter,
                configRed, configGreen, configBlue, configAlpha,
                nativeWidth, nativeHeight);
        } else {
            log::info("FALKANA_ANGLE_NATIVE_FORMAT action=KEEP reason={} visual={} format={} config_rgba={}/{}/{}/{} size={}x{}",
                visual == 0 ? "CONFIG_FORMAT_ALREADY_COMPATIBLE_OR_UNSPECIFIED" : "ALREADY_MATCHED",
                visual, nativeFormatBefore,
                configRed, configGreen, configBlue, configAlpha,
                nativeWidth, nativeHeight);
        }
    }
#endif

    EGLSurface surface = fn(d, config, window, attrs);
    if (angleRoute) {
        EGLint width = 0, height = 0;
        if (surface != EGL_NO_SURFACE && gAngle_eglQuerySurface) {
            (void)gAngle_eglQuerySurface(d, surface, EGL_WIDTH, &width);
            (void)gAngle_eglQuerySurface(d, surface, EGL_HEIGHT, &height);
        }
#if defined(GEODE_IS_ANDROID64)
        if (window) nativeFormatAfter = ANativeWindow_getFormat(reinterpret_cast<ANativeWindow*>(window));
#endif
        if (surface != EGL_NO_SURFACE && window) {
            gAngleWindowSurfaceCount.fetch_add(1);
            gAngleNativeWindow.store(reinterpret_cast<std::uintptr_t>(window));
            gAngleWindowConfig.store(reinterpret_cast<std::uintptr_t>(config));
            gAngleNativeVisual.store(visual);
            gAngleConfigId.store(configId);
            gAngleNativeFormatBefore.store(nativeFormatBefore);
            gAngleNativeFormatAfter.store(nativeFormatAfter);
            gLastGlWindow.store(reinterpret_cast<std::uintptr_t>(window));
            gLastGlSurface.store(reinterpret_cast<std::uintptr_t>(surface));
            gLastGlDisplay.store(reinterpret_cast<std::uintptr_t>(d));
            gLastGlContext.store(reinterpret_cast<std::uintptr_t>(
                gAngle_eglGetCurrentContext ? gAngle_eglGetCurrentContext() : EGL_NO_CONTEXT));
            gLastNativeWidth.store(nativeWidth);
            gLastNativeHeight.store(nativeHeight);
            gLastNativeFormat.store(nativeFormatAfter);
            gLastSurfaceWidth.store(width);
            gLastSurfaceHeight.store(height);
            gLastRed.store(configRed); gLastGreen.store(configGreen);
            gLastBlue.store(configBlue); gLastAlpha.store(configAlpha);
        }
        const EGLint error = gAngle_eglGetError ? gAngle_eglGetError() : EGL_NOT_INITIALIZED;
        log::info("FALKANA_ANGLE_EGL_WINDOW_SURFACE success={} surface={} native_window={} native_size={}x{} native_format_before={} native_format_after={} geometry_result={} config_id={} native_visual_id={} visual_match={} surface_size={}x{} surface_bits=0x{:x} egl_error=0x{:x}",
            surface != EGL_NO_SURFACE ? "yes" : "no", static_cast<void*>(surface),
            static_cast<void*>(window), nativeWidth, nativeHeight,
            nativeFormatBefore, nativeFormatAfter, geometryResult, configId, visual,
            visual == 0 ? "unspecified" : (nativeFormatAfter == visual ? "yes" : "no"),
            width, height, static_cast<unsigned>(surfaceBits), static_cast<unsigned>(error));
    }
    return surface;
}
FWD(EGLSurface,eglCreatePbufferSurface,(EGLDisplay d,EGLConfig c,const EGLint* a),(d,c,a),EGL_NO_SURFACE)

FWD(EGLContext,eglCreateContext,(EGLDisplay d,EGLConfig c,EGLContext share,const EGLint* a),(d,c,share,a),EGL_NO_CONTEXT)

FWD(EGLContext,eglGetCurrentContext,(),(),EGL_NO_CONTEXT)
FWD(EGLSurface,eglGetCurrentSurface,(EGLint w),(w),EGL_NO_SURFACE)
FWD(EGLDisplay,eglGetCurrentDisplay,(),(),EGL_NO_DISPLAY)
FWD(EGLBoolean,eglQueryContext,(EGLDisplay d,EGLContext c,EGLint a,EGLint* v),(d,c,a,v),EGL_FALSE)
FWD(EGLBoolean,eglWaitGL,(),(),EGL_FALSE)
FWD(EGLBoolean,eglWaitNative,(EGLint e),(e),EGL_FALSE)
FWD(EGLBoolean,eglCopyBuffers,(EGLDisplay d,EGLSurface s,EGLNativePixmapType p),(d,s,p),EGL_FALSE)
FWD(EGLint,eglGetError,(),(),EGL_NOT_INITIALIZED)
FWD(const char*,eglQueryString,(EGLDisplay d,EGLint n),(d,n),nullptr)
FWD(EGLBoolean,eglBindAPI,(EGLenum a),(a),EGL_FALSE)
FWD(EGLenum,eglQueryAPI,(),(),EGL_OPENGL_ES_API)
FWD(EGLBoolean,eglReleaseThread,(),(),EGL_FALSE)
FWD(EGLBoolean,eglSurfaceAttrib,(EGLDisplay d,EGLSurface s,EGLint a,EGLint v),(d,s,a,v),EGL_FALSE)
FWD(EGLBoolean,eglBindTexImage,(EGLDisplay d,EGLSurface s,EGLint b),(d,s,b),EGL_FALSE)
FWD(EGLBoolean,eglReleaseTexImage,(EGLDisplay d,EGLSurface s,EGLint b),(d,s,b),EGL_FALSE)

__eglMustCastToProperFunctionPointerType EGLAPIENTRY falkana_eglGetProcAddress(const char* n) {
    if (gAngleHandoffEnabled.load() && isAngleGameThread() && gAngle_eglGetProcAddress) return gAngle_eglGetProcAddress(n);
    return gSystem_eglGetProcAddress ? gSystem_eglGetProcAddress(n) : nullptr;
}
bool patchCocosGlesRelocations();
bool patchCocosEglRelocations();
bool rollbackCocosEglRelocations(const char* reason);

EGLBoolean EGLAPIENTRY falkana_eglMakeCurrent(EGLDisplay d,EGLSurface draw,EGLSurface read,EGLContext c) {
    const bool angleOwned = isAngleGameThread() ||
        (d != EGL_NO_DISPLAY && reinterpret_cast<std::uintptr_t>(d) == gCocosCurrentDisplay.load()) ||
        (c != EGL_NO_CONTEXT && reinterpret_cast<std::uintptr_t>(c) == gCocosCurrentContext.load()) ||
        isAngleTrackedGameSurface(d, draw) || isAngleTrackedGameSurface(d, read);
    if (!angleOwned) return gSystem_eglMakeCurrent ? gSystem_eglMakeCurrent(d, draw, read, c) : EGL_FALSE;
    if (!gAngle_eglMakeCurrent) return EGL_FALSE;
    EGLBoolean r = gAngle_eglMakeCurrent(d, draw, read, c);
    unsigned n = gAngleEglMakeCurrentCalls.fetch_add(1) + 1;
    if (n <= 4) log::info("FALKANA_ANGLE_EGL_CALL eglMakeCurrent call={} success={} display={} draw={} context={}", n, r == EGL_TRUE ? "yes" : "no", static_cast<void*>(d), static_cast<void*>(draw), static_cast<void*>(c));
    if (r == EGL_TRUE && c != EGL_NO_CONTEXT) {
#if defined(GEODE_IS_ANDROID64)
        // Borrow ANGLE's existing Vulkan device only when its official EGL
        // device-query extension is present. No VkDevice or swapchain is created.
        if (!gAngleVulkanDeviceBridge.ready() ||
            gAngleVulkanDeviceBridge.display() != d) {
            gArmAsrVulkanRuntime.reset();
            gAngleVulkanDeviceBridge.reset();
            const bool sharedVkReady = gAngleVulkanDeviceBridge.initialize(
                d, gAngle_eglGetProcAddress, gAngle_eglQueryString);
            if (sharedVkReady) {
                const bool ahbImportEnabled = gAngleVulkanDeviceBridge.hasEnabledDeviceExtension(
                    "VK_ANDROID_external_memory_android_hardware_buffer");
                const bool semaphoreFdEnabled = gAngleVulkanDeviceBridge.hasEnabledDeviceExtension(
                    "VK_KHR_external_semaphore_fd");
                EGLint asrWidth = 0, asrHeight = 0;
                const bool surfaceSizeReady =
                    falkana_eglQuerySurface(d, draw, EGL_WIDTH, &asrWidth) == EGL_TRUE &&
                    falkana_eglQuerySurface(d, draw, EGL_HEIGHT, &asrHeight) == EGL_TRUE &&
                    asrWidth > 0 && asrHeight > 0;
                const bool asrBackendReady = surfaceSizeReady &&
                    gArmAsrVulkanRuntime.initialize(gAngleVulkanDeviceBridge,
                        static_cast<uint32_t>(asrWidth), static_cast<uint32_t>(asrHeight));
                log::info("FALKANA_ANGLE_SHARED_VULKAN status=READY api=1.1 device={} queue_family={} ahb_import_enabled={} semaphore_fd_enabled={} egl_image_export_enabled={} owns_device=no owns_queue=no",
                    gAngleVulkanDeviceBridge.device() != VK_NULL_HANDLE ? "ANGLE" : "none",
                    gAngleVulkanDeviceBridge.queueFamily(),
                    ahbImportEnabled ? "yes" : "no",
                    semaphoreFdEnabled ? "yes" : "no",
                    gAngleVulkanDeviceBridge.canExportEglImages() ? "yes" : "no");
                if (asrBackendReady) {
                    log::info("FALKANA_ARM_ASR_VULKAN_BACKEND status=READY interface=OFFICIAL_FFXM command_buffer=READY effect_context=LAZY device_owner=ANGLE");
                } else {
                    log::warn("FALKANA_ARM_ASR_VULKAN_BACKEND status=UNAVAILABLE reason={} ffxm_error={} surface_size_ready={} surface={}x{}",
                        gArmAsrVulkanRuntime.failureReason(),
                        gArmAsrVulkanRuntime.lastFfxmErrorCode(),
                        surfaceSizeReady ? "yes" : "no", asrWidth, asrHeight);
                }
            } else {
                log::warn("FALKANA_ANGLE_SHARED_VULKAN status=UNAVAILABLE reason={} fallback=EXISTING_GLES_PATH", gAngleVulkanDeviceBridge.failureReason());
            }
        }
#endif
        gCocosCurrentContext.store(reinterpret_cast<std::uintptr_t>(c));
        gCocosCurrentSurface.store(reinterpret_cast<std::uintptr_t>(draw));
        gCocosCurrentDisplay.store(reinterpret_cast<std::uintptr_t>(d));
        if (!gAngleGlesDispatchReady.load()) {
            if (!patchCocosGlesRelocations()) {
                log::error("FALKANA_ANGLE_HANDOFF status=STOPPED reason=UNEXPECTED_POST_PREFLIGHT_GLES_PATCH_FAILURE");
                return EGL_FALSE;
            }
            gAngleGlesDispatchReady.store(true);
            log::info("FALKANA_ANGLE_HANDOFF status=GLES_DISPATCH_READY timing=AFTER_ANGLE_EGL_MAKE_CURRENT_BEFORE_COCOS_RENDERER_CALLBACK");
        }
    }
    return r;
}
// Snapshot ANGLE's active draw state immediately before presentation.
// Query-only: no framebuffer readback, resource mutation, or GL state changes.
void inspectAnglePresentationState(EGLDisplay display, EGLSurface surface) {
    static std::atomic<unsigned> probeCount{0};
    const unsigned probe = probeCount.fetch_add(1) + 1;
    if (probe > 3) return;

    using GetIntegervFn = void (*)(unsigned int, int*);
    using IsEnabledFn = unsigned char (*)(unsigned int);
    auto getIntegerv = reinterpret_cast<GetIntegervFn>(
        gAngleGlesHandle ? dlsym(gAngleGlesHandle, "glGetIntegerv") : nullptr);
    auto isEnabled = reinterpret_cast<IsEnabledFn>(
        gAngleGlesHandle ? dlsym(gAngleGlesHandle, "glIsEnabled") : nullptr);
    if (!getIntegerv || !isEnabled || !gAngle_eglQuerySurface) {
        log::warn("FALKANA_ANGLE_PRESENT_STATE probe={} status=SKIPPED reason=GL_QUERY_ENTRYPOINT_UNAVAILABLE",
            probe);
        return;
    }

    EGLint width = 0, height = 0;
    const bool sizeOk =
        gAngle_eglQuerySurface(display, surface, EGL_WIDTH, &width) == EGL_TRUE &&
        gAngle_eglQuerySurface(display, surface, EGL_HEIGHT, &height) == EGL_TRUE &&
        width > 0 && height > 0;
    if (!sizeOk) {
        log::warn("FALKANA_ANGLE_PRESENT_STATE probe={} status=SKIPPED reason=SURFACE_SIZE_UNAVAILABLE",
            probe);
        return;
    }

    int framebuffer = -1, program = -1, arrayBuffer = -1, elementBuffer = -1;
    int viewport[4]{}, scissor[4]{};
    getIntegerv(0x8CA6u, &framebuffer); // GL_FRAMEBUFFER_BINDING
    getIntegerv(0x8B8Du, &program);     // GL_CURRENT_PROGRAM
    getIntegerv(0x8894u, &arrayBuffer); // GL_ARRAY_BUFFER_BINDING
    getIntegerv(0x8895u, &elementBuffer); // GL_ELEMENT_ARRAY_BUFFER_BINDING
    getIntegerv(0x0BA2u, viewport);     // GL_VIEWPORT
    getIntegerv(0x0C10u, scissor);      // GL_SCISSOR_BOX

    log::info("FALKANA_ANGLE_PRESENT_STATE probe={} status=QUERY surface={}x{} framebuffer={} program={} array_buffer={} element_buffer={} viewport={},{},{},{} scissor={},{},{},{} blend={} scissor_test={} depth_test={} stencil_test={}",
        probe, width, height, framebuffer, program, arrayBuffer, elementBuffer,
        viewport[0], viewport[1], viewport[2], viewport[3],
        scissor[0], scissor[1], scissor[2], scissor[3],
        isEnabled(0x0BE2u) ? "yes" : "no", // GL_BLEND
        isEnabled(0x0C11u) ? "yes" : "no", // GL_SCISSOR_TEST
        isEnabled(0x0B71u) ? "yes" : "no", // GL_DEPTH_TEST
        isEnabled(0x0B90u) ? "yes" : "no"); // GL_STENCIL_TEST

    // Read-only diagnostics for the active program, default framebuffer,
    // blend state and color write mask. These queries do not mutate GL state.
    if (probe == 1) {
        using GetFloatvFn = void (*)(unsigned int, float*);
        using GetBooleanvFn = void (*)(unsigned int, unsigned char*);
        using GetProgramivFn = void (*)(unsigned int, unsigned int, int*);
        using GetProgramInfoLogFn = void (*)(unsigned int, int, int*, char*);
        using CheckFramebufferStatusFn = unsigned int (*)(unsigned int);
        auto getFloatv = reinterpret_cast<GetFloatvFn>(
            gAngleGlesHandle ? dlsym(gAngleGlesHandle, "glGetFloatv") : nullptr);
        auto getBooleanv = reinterpret_cast<GetBooleanvFn>(
            gAngleGlesHandle ? dlsym(gAngleGlesHandle, "glGetBooleanv") : nullptr);
        auto getProgramiv = reinterpret_cast<GetProgramivFn>(
            gAngleGlesHandle ? dlsym(gAngleGlesHandle, "glGetProgramiv") : nullptr);
        auto getProgramInfoLog = reinterpret_cast<GetProgramInfoLogFn>(
            gAngleGlesHandle ? dlsym(gAngleGlesHandle, "glGetProgramInfoLog") : nullptr);
        auto checkFramebufferStatus = reinterpret_cast<CheckFramebufferStatusFn>(
            gAngleGlesHandle ? dlsym(gAngleGlesHandle, "glCheckFramebufferStatus") : nullptr);

        float clearColor[4]{};
        unsigned char colorMask[4]{};
        int blendSrcRgb = -1, blendDstRgb = -1, blendSrcAlpha = -1, blendDstAlpha = -1;
        int blendEquationRgb = -1, blendEquationAlpha = -1;
        int activeTexture = -1, texture2d = -1;
        if (getFloatv) getFloatv(0x0C22u, clearColor); // GL_COLOR_CLEAR_VALUE
        if (getBooleanv) getBooleanv(0x0C23u, colorMask); // GL_COLOR_WRITEMASK
        getIntegerv(0x80C9u, &blendSrcRgb);      // GL_BLEND_SRC_RGB
        getIntegerv(0x80C8u, &blendDstRgb);      // GL_BLEND_DST_RGB
        getIntegerv(0x80CBu, &blendSrcAlpha);    // GL_BLEND_SRC_ALPHA
        getIntegerv(0x80CAu, &blendDstAlpha);    // GL_BLEND_DST_ALPHA
        getIntegerv(0x8009u, &blendEquationRgb); // GL_BLEND_EQUATION_RGB
        getIntegerv(0x883Du, &blendEquationAlpha); // GL_BLEND_EQUATION_ALPHA
        getIntegerv(0x84E0u, &activeTexture);    // GL_ACTIVE_TEXTURE
        getIntegerv(0x8069u, &texture2d);        // GL_TEXTURE_BINDING_2D

        const unsigned int framebufferStatus = checkFramebufferStatus
            ? checkFramebufferStatus(0x8D40u) // GL_FRAMEBUFFER
            : 0u;
        int linkStatus = -1, infoLogLength = 0;
        if (program > 0 && getProgramiv) {
            getProgramiv(static_cast<unsigned int>(program), 0x8B82u, &linkStatus); // GL_LINK_STATUS
            getProgramiv(static_cast<unsigned int>(program), 0x8B84u, &infoLogLength); // GL_INFO_LOG_LENGTH
        }
        log::info("FALKANA_ANGLE_OUTPUT_DIAGNOSTIC framebuffer_status=0x{:x} framebuffer_complete={} current_program={} link_status={} program_log_length={} color_mask={},{},{},{} blend_src={}/{} blend_dst={}/{} blend_equation={}/{} active_texture=0x{:x} texture_2d={}",
            framebufferStatus, framebufferStatus == 0x8CD5u ? "yes" : "no",
            program, linkStatus, infoLogLength,
            colorMask[0] ? 1 : 0, colorMask[1] ? 1 : 0,
            colorMask[2] ? 1 : 0, colorMask[3] ? 1 : 0,
            blendSrcRgb, blendSrcAlpha, blendDstRgb, blendDstAlpha,
            blendEquationRgb, blendEquationAlpha, activeTexture, texture2d);

        if (program > 0 && linkStatus == 0 && infoLogLength > 1 && getProgramInfoLog) {
            char infoLog[1024]{};
            int written = 0;
            getProgramInfoLog(static_cast<unsigned int>(program),
                static_cast<int>(sizeof(infoLog) - 1), &written, infoLog);
            log::error("FALKANA_ANGLE_PROGRAM_LINK_FAILURE program={} info={}",
                program, infoLog);
        }
        if (getFloatv) {
            log::info("FALKANA_ANGLE_CLEAR_STATE framebuffer={} program={} clear_color={},{},{},{}",
                framebuffer, program, clearColor[0], clearColor[1], clearColor[2], clearColor[3]);
        } else {
            log::warn("FALKANA_ANGLE_CLEAR_STATE status=SKIPPED reason=GL_GET_FLOATV_UNAVAILABLE");
        }
    }
}



void runFullGraphicsStateCapture(EGLDisplay display, EGLSurface surface) {
#if defined(GEODE_IS_ANDROID64)
    const unsigned capture = gDeepCaptureCount.fetch_add(1) + 1;
    if (capture > 2) return;

    const EGLContext context = gAngle_eglGetCurrentContext
        ? gAngle_eglGetCurrentContext() : EGL_NO_CONTEXT;
    const EGLSurface drawSurface = gAngle_eglGetCurrentSurface
        ? gAngle_eglGetCurrentSurface(EGL_DRAW) : EGL_NO_SURFACE;
    const EGLSurface readSurface = gAngle_eglGetCurrentSurface
        ? gAngle_eglGetCurrentSurface(EGL_READ) : EGL_NO_SURFACE;
    const EGLDisplay currentDisplay = gAngle_eglGetCurrentDisplay
        ? gAngle_eglGetCurrentDisplay() : EGL_NO_DISPLAY;
    const auto tid = static_cast<long long>(syscall(SYS_gettid));
    const auto threadName = currentThreadName();
    EGLint surfaceWidth = 0, surfaceHeight = 0, renderBuffer = -1, swapBehavior = -1;
    EGLint contextClientType = -1, contextClientVersion = -1, contextConfigId = -1;
    const EGLBoolean widthOk = gAngle_eglQuerySurface
        ? gAngle_eglQuerySurface(display, surface, EGL_WIDTH, &surfaceWidth) : EGL_FALSE;
    const EGLBoolean heightOk = gAngle_eglQuerySurface
        ? gAngle_eglQuerySurface(display, surface, EGL_HEIGHT, &surfaceHeight) : EGL_FALSE;
    if (gAngle_eglQuerySurface) {
        (void)gAngle_eglQuerySurface(display, surface, EGL_RENDER_BUFFER, &renderBuffer);
        (void)gAngle_eglQuerySurface(display, surface, EGL_SWAP_BEHAVIOR, &swapBehavior);
    }
    if (gAngle_eglQueryContext && context != EGL_NO_CONTEXT) {
        (void)gAngle_eglQueryContext(display, context, EGL_CONTEXT_CLIENT_TYPE, &contextClientType);
        (void)gAngle_eglQueryContext(display, context, EGL_CONTEXT_CLIENT_VERSION, &contextClientVersion);
        (void)gAngle_eglQueryContext(display, context, EGL_CONFIG_ID, &contextConfigId);
    }
    const char* eglVendor = gAngle_eglQueryString ? gAngle_eglQueryString(display, EGL_VENDOR) : nullptr;
    const char* eglVersion = gAngle_eglQueryString ? gAngle_eglQueryString(display, EGL_VERSION) : nullptr;
    const char* eglExtensions = gAngle_eglQueryString ? gAngle_eglQueryString(display, EGL_EXTENSIONS) : nullptr;
    log::info("FALKANA_DEEP_EGL capture={} tid={} thread={} display={} current_display={} context={} draw_surface={} read_surface={} requested_surface={} size_ok={}/{} size={}x{} render_buffer=0x{:x} swap_behavior=0x{:x} context_client_type=0x{:x} context_client_version={} context_config_id={} egl_vendor={} egl_version={}",
        capture, tid, threadName, static_cast<void*>(display), static_cast<void*>(currentDisplay),
        static_cast<void*>(context), static_cast<void*>(drawSurface), static_cast<void*>(readSurface),
        static_cast<void*>(surface), widthOk == EGL_TRUE ? "yes" : "no",
        heightOk == EGL_TRUE ? "yes" : "no", surfaceWidth, surfaceHeight,
        renderBuffer, swapBehavior, contextClientType, contextClientVersion, contextConfigId,
        eglVendor ? eglVendor : "unknown", eglVersion ? eglVersion : "unknown");
    if (eglExtensions) {
        log::info("FALKANA_DEEP_EGL_EXTENSIONS capture={} value={}", capture, eglExtensions);
    }

    auto* nativeWindow = reinterpret_cast<ANativeWindow*>(gAngleNativeWindow.load());
    if (nativeWindow) {
        const int nw = ANativeWindow_getWidth(nativeWindow);
        const int nh = ANativeWindow_getHeight(nativeWindow);
        const int nf = ANativeWindow_getFormat(nativeWindow);
        log::info("FALKANA_DEEP_NATIVE_WINDOW capture={} ptr={} width={} height={} format={} visual_id={} config_id={} format_before={} format_after={} surface_create_count={}",
            capture, static_cast<void*>(nativeWindow), nw, nh, nf,
            gAngleNativeVisual.load(), gAngleConfigId.load(),
            gAngleNativeFormatBefore.load(), gAngleNativeFormatAfter.load(),
            gAngleWindowSurfaceCount.load());
    } else {
        log::warn("FALKANA_DEEP_NATIVE_WINDOW capture={} status=UNAVAILABLE reason=ANGLE_WINDOW_POINTER_NOT_CAPTURED", capture);
    }

    using GetStringFn = const GLubyte* (GL_APIENTRYP)(GLenum);
    using GetIntegervFn = void (GL_APIENTRYP)(GLenum, GLint*);
    using GetFloatvFn = void (GL_APIENTRYP)(GLenum, GLfloat*);
    using GetBooleanvFn = void (GL_APIENTRYP)(GLenum, GLboolean*);
    using IsEnabledFn = GLboolean (GL_APIENTRYP)(GLenum);
    using GetErrorFn = GLenum (GL_APIENTRYP)();
    using GetProgramivFn = void (GL_APIENTRYP)(GLuint, GLenum, GLint*);
    using GetAttachedShadersFn = void (GL_APIENTRYP)(GLuint, GLsizei, GLsizei*, GLuint*);
    using GetShaderivFn = void (GL_APIENTRYP)(GLuint, GLenum, GLint*);
    using GetShaderInfoLogFn = void (GL_APIENTRYP)(GLuint, GLsizei, GLsizei*, GLchar*);
    using GetShaderSourceFn = void (GL_APIENTRYP)(GLuint, GLsizei, GLsizei*, GLchar*);
    using GetActiveAttribFn = void (GL_APIENTRYP)(GLuint, GLuint, GLsizei, GLsizei*, GLint*, GLenum*, GLchar*);
    using GetActiveUniformFn = void (GL_APIENTRYP)(GLuint, GLuint, GLsizei, GLsizei*, GLint*, GLenum*, GLchar*);
    using GetAttribLocationFn = GLint (GL_APIENTRYP)(GLuint, const GLchar*);
    using GetUniformLocationFn = GLint (GL_APIENTRYP)(GLuint, const GLchar*);
    using GetVertexAttribivFn = void (GL_APIENTRYP)(GLuint, GLenum, GLint*);
    using ActiveTextureFn = void (GL_APIENTRYP)(GLenum);
    using BindFramebufferFn = void (GL_APIENTRYP)(GLenum, GLuint);
    using CheckFramebufferStatusFn = GLenum (GL_APIENTRYP)(GLenum);
    using GetFramebufferAttachmentParameterivFn = void (GL_APIENTRYP)(GLenum, GLenum, GLenum, GLint*);
    using FinishFn = void (GL_APIENTRYP)();
    using ReadPixelsFn = void (GL_APIENTRYP)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*);

    auto sym = [&](const char* name) -> void* {
        return gAngleGlesHandle ? dlsym(gAngleGlesHandle, name) : nullptr;
    };
    auto getString = reinterpret_cast<GetStringFn>(sym("glGetString"));
    auto getInt = reinterpret_cast<GetIntegervFn>(sym("glGetIntegerv"));
    auto getFloat = reinterpret_cast<GetFloatvFn>(sym("glGetFloatv"));
    auto getBool = reinterpret_cast<GetBooleanvFn>(sym("glGetBooleanv"));
    auto isEnabled = reinterpret_cast<IsEnabledFn>(sym("glIsEnabled"));
    auto getError = reinterpret_cast<GetErrorFn>(sym("glGetError"));
    auto getProgramiv = reinterpret_cast<GetProgramivFn>(sym("glGetProgramiv"));
    auto getAttachedShaders = reinterpret_cast<GetAttachedShadersFn>(sym("glGetAttachedShaders"));
    auto getShaderiv = reinterpret_cast<GetShaderivFn>(sym("glGetShaderiv"));
    auto getShaderInfoLog = reinterpret_cast<GetShaderInfoLogFn>(sym("glGetShaderInfoLog"));
    auto getShaderSource = reinterpret_cast<GetShaderSourceFn>(sym("glGetShaderSource"));
    auto getActiveAttrib = reinterpret_cast<GetActiveAttribFn>(sym("glGetActiveAttrib"));
    auto getActiveUniform = reinterpret_cast<GetActiveUniformFn>(sym("glGetActiveUniform"));
    auto getAttribLocation = reinterpret_cast<GetAttribLocationFn>(sym("glGetAttribLocation"));
    auto getUniformLocation = reinterpret_cast<GetUniformLocationFn>(sym("glGetUniformLocation"));
    auto getVertexAttribiv = reinterpret_cast<GetVertexAttribivFn>(sym("glGetVertexAttribiv"));
    auto activeTexture = reinterpret_cast<ActiveTextureFn>(sym("glActiveTexture"));
    auto bindFramebuffer = reinterpret_cast<BindFramebufferFn>(sym("glBindFramebuffer"));
    auto checkFramebufferStatus = reinterpret_cast<CheckFramebufferStatusFn>(sym("glCheckFramebufferStatus"));
    auto getFramebufferAttachment = reinterpret_cast<GetFramebufferAttachmentParameterivFn>(sym("glGetFramebufferAttachmentParameteriv"));
    auto finish = reinterpret_cast<FinishFn>(sym("glFinish"));
    auto readPixels = reinterpret_cast<ReadPixelsFn>(sym(("gl" "Read" "Pixels")));
    if (!getString || !getInt || !getError) {
        log::error("FALKANA_DEEP_GL capture={} status=ABORT reason=CORE_QUERY_ENTRYPOINT_MISSING get_string={} get_integer={} get_error={}",
            capture, getString ? "yes" : "no", getInt ? "yes" : "no", getError ? "yes" : "no");
        return;
    }

    const auto glVendor = reinterpret_cast<const char*>(getString(GL_VENDOR));
    const auto glRenderer = reinterpret_cast<const char*>(getString(GL_RENDERER));
    const auto glVersion = reinterpret_cast<const char*>(getString(GL_VERSION));
    const auto glslVersion = reinterpret_cast<const char*>(getString(0x8B8Cu));
    const auto glExtensions = reinterpret_cast<const char*>(getString(GL_EXTENSIONS));
    GLint maxTexture = 0, maxCube = 0, maxRenderbuffer = 0, maxAttribs = 0;
    GLint maxCombinedUnits = 0, maxFragmentUnits = 0, maxVertexUnits = 0;
    GLint maxVaryings = 0, maxVertexUniforms = 0, maxFragmentUniforms = 0;
    getInt(0x0D33u, &maxTexture);
    getInt(0x851Cu, &maxCube);
    getInt(0x84E8u, &maxRenderbuffer);
    getInt(0x8869u, &maxAttribs);
    getInt(0x8B4Du, &maxCombinedUnits);
    getInt(0x8872u, &maxFragmentUnits);
    getInt(0x8B4Cu, &maxVertexUnits);
    getInt(0x8DFCu, &maxVaryings);
    getInt(0x8DFBu, &maxVertexUniforms);
    getInt(0x8DFDu, &maxFragmentUniforms);
    log::info("FALKANA_DEEP_GL_DEVICE capture={} vendor={} renderer={} version={} glsl={} limits_texture={} cube={} renderbuffer={} attribs={} texture_units_combined={} fragment={} vertex={} varyings={} vertex_uniform_vectors={} fragment_uniform_vectors={}",
        capture, glVendor ? glVendor : "unknown", glRenderer ? glRenderer : "unknown",
        glVersion ? glVersion : "unknown", glslVersion ? glslVersion : "unknown",
        maxTexture, maxCube, maxRenderbuffer, maxAttribs, maxCombinedUnits,
        maxFragmentUnits, maxVertexUnits, maxVaryings, maxVertexUniforms, maxFragmentUniforms);
    if (glExtensions) log::info("FALKANA_DEEP_GL_EXTENSIONS capture={} value={}", capture, glExtensions);

    GLint framebuffer = 0, program = 0, arrayBuffer = 0, elementBuffer = 0;
    GLint viewport[4]{}, scissor[4]{}, activeUnit = 0, packAlignment = 0, unpackAlignment = 0;
    GLint depthFunc = 0, cullMode = 0, frontFace = 0, blendSrcRgb = 0, blendDstRgb = 0;
    GLint blendSrcAlpha = 0, blendDstAlpha = 0, blendEqRgb = 0, blendEqAlpha = 0;
    GLint renderbuffer = 0, currentActiveTexture = 0;
    GLfloat clearColor[4]{}, lineWidth = 0.f, depthRange[2]{};
    GLboolean colorMask[4]{}, depthMask = GL_FALSE, stencilMask = GL_FALSE;
    getInt(0x8CA6u, &framebuffer);
    getInt(0x8B8Du, &program);
    getInt(0x8894u, &arrayBuffer);
    getInt(0x8895u, &elementBuffer);
    getInt(0x0BA2u, viewport);
    getInt(0x0C10u, scissor);
    getInt(0x84E0u, &activeUnit);
    getInt(0x0D05u, &packAlignment);
    getInt(0x0CF5u, &unpackAlignment);
    getInt(0x0B74u, &depthFunc);
    getInt(0x0B45u, &cullMode);
    getInt(0x0B46u, &frontFace);
    getInt(0x80C9u, &blendSrcRgb);
    getInt(0x80C8u, &blendDstRgb);
    getInt(0x80CBu, &blendSrcAlpha);
    getInt(0x80CAu, &blendDstAlpha);
    getInt(0x8009u, &blendEqRgb);
    getInt(0x883Du, &blendEqAlpha);
    getInt(0x8CA7u, &renderbuffer);
    if (getFloat) {
        getFloat(0x0C22u, clearColor);
        getFloat(0x0B70u, depthRange);
        getFloat(0x0B21u, &lineWidth);
    }
    if (getBool) {
        getBool(0x0C23u, colorMask);
        getBool(0x0B72u, &depthMask);
        getBool(0x0B98u, &stencilMask);
    }
    log::info("FALKANA_DEEP_GL_STATE capture={} tid={} thread={} context={} surface={} framebuffer={} program={} array_buffer={} element_buffer={} renderbuffer={} viewport={},{},{},{} scissor={},{},{},{} active_texture=0x{:x} pack={} unpack={} clear_color={},{},{},{} color_mask={},{},{},{} depth_mask={} depth_func=0x{:x} depth_range={},{} stencil_mask={} cull={} cull_mode=0x{:x} front_face=0x{:x} blend={} blend_src={}/{} blend_dst={}/{} blend_equation={}/{} line_width={}",
        capture, tid, threadName, static_cast<void*>(context), static_cast<void*>(surface),
        framebuffer, program, arrayBuffer, elementBuffer, renderbuffer,
        viewport[0], viewport[1], viewport[2], viewport[3],
        scissor[0], scissor[1], scissor[2], scissor[3], activeUnit, packAlignment, unpackAlignment,
        clearColor[0], clearColor[1], clearColor[2], clearColor[3],
        colorMask[0] ? 1 : 0, colorMask[1] ? 1 : 0, colorMask[2] ? 1 : 0, colorMask[3] ? 1 : 0,
        depthMask ? 1 : 0, depthFunc, depthRange[0], depthRange[1],
        stencilMask ? 1 : 0, isEnabled && isEnabled(0x0B44u) ? "yes" : "no", cullMode,
        frontFace, isEnabled && isEnabled(0x0BE2u) ? "yes" : "no",
        blendSrcRgb, blendSrcAlpha, blendDstRgb, blendDstAlpha, blendEqRgb, blendEqAlpha, lineWidth);
    log::info("FALKANA_DEEP_GL_ENABLES capture={} scissor={} depth={} stencil={} blend={} cull={} dither={} polygon_offset={} sample_alpha_to_coverage={}",
        capture, isEnabled && isEnabled(0x0C11u) ? "yes" : "no",
        isEnabled && isEnabled(0x0B71u) ? "yes" : "no",
        isEnabled && isEnabled(0x0B90u) ? "yes" : "no",
        isEnabled && isEnabled(0x0BE2u) ? "yes" : "no",
        isEnabled && isEnabled(0x0B44u) ? "yes" : "no",
        isEnabled && isEnabled(0x0BD0u) ? "yes" : "no",
        isEnabled && isEnabled(0x8037u) ? "yes" : "no",
        isEnabled && isEnabled(0x809Eu) ? "yes" : "no");

    if (framebuffer != 0 && getFramebufferAttachment) {
        GLint colorType = -1, colorName = -1, depthType = -1, depthName = -1;
        getFramebufferAttachment(0x8D40u, 0x8CE0u, 0x8CD0u, &colorType);
        getFramebufferAttachment(0x8D40u, 0x8CE0u, 0x8CD1u, &colorName);
        getFramebufferAttachment(0x8D40u, 0x8D00u, 0x8CD0u, &depthType);
        getFramebufferAttachment(0x8D40u, 0x8D00u, 0x8CD1u, &depthName);
        const GLenum status = checkFramebufferStatus ? checkFramebufferStatus(0x8D40u) : 0;
        log::info("FALKANA_DEEP_GL_FBO capture={} status=0x{:x} color_type=0x{:x} color_name={} depth_type=0x{:x} depth_name={}",
            capture, status, colorType, colorName, depthType, depthName);
    } else {
        const GLenum status = checkFramebufferStatus ? checkFramebufferStatus(0x8D40u) : 0;
        log::info("FALKANA_DEEP_GL_FBO capture={} target=DEFAULT status=0x{:x}", capture, status);
    }

    if (program > 0 && getProgramiv) {
        GLint link = -1, attachedCount = 0, activeAttribs = 0, activeUniforms = 0;
        GLint attribNameMax = 0, uniformNameMax = 0, programLogLength = 0;
        getProgramiv(static_cast<GLuint>(program), 0x8B82u, &link);
        getProgramiv(static_cast<GLuint>(program), 0x8B85u, &attachedCount);
        getProgramiv(static_cast<GLuint>(program), 0x8B89u, &activeAttribs);
        getProgramiv(static_cast<GLuint>(program), 0x8B86u, &activeUniforms);
        getProgramiv(static_cast<GLuint>(program), 0x8B8Au, &attribNameMax);
        getProgramiv(static_cast<GLuint>(program), 0x8B87u, &uniformNameMax);
        getProgramiv(static_cast<GLuint>(program), 0x8B84u, &programLogLength);
        log::info("FALKANA_DEEP_GL_PROGRAM capture={} program={} link={} attached_shaders={} active_attribs={} active_uniforms={} attrib_name_max={} uniform_name_max={} log_length={}",
            capture, program, link, attachedCount, activeAttribs, activeUniforms,
            attribNameMax, uniformNameMax, programLogLength);
        if (link == 0 && programLogLength > 0) {
            using GetProgramInfoLogFn = void (GL_APIENTRYP)(GLuint, GLsizei, GLsizei*, GLchar*);
            auto getProgramInfoLog = reinterpret_cast<GetProgramInfoLogFn>(sym("glGetProgramInfoLog"));
            if (getProgramInfoLog) {
                char info[2048]{}; GLsizei written = 0;
                getProgramInfoLog(static_cast<GLuint>(program), sizeof(info)-1, &written, info);
                log::error("FALKANA_DEEP_GL_PROGRAM_LOG capture={} program={} text={}", capture, program, info);
            }
        }
        if (getAttachedShaders && getShaderiv) {
            std::array<GLuint, 32> shaders{};
            GLsizei found = 0;
            getAttachedShaders(static_cast<GLuint>(program), static_cast<GLsizei>(shaders.size()), &found, shaders.data());
            for (GLsizei i = 0; i < found && i < static_cast<GLsizei>(shaders.size()); ++i) {
                GLint type = 0, compiled = -1, logLength = 0, sourceLength = 0;
                getShaderiv(shaders[i], 0x8B4F, &type);
                getShaderiv(shaders[i], 0x8B81, &compiled);
                getShaderiv(shaders[i], 0x8B84, &logLength);
                getShaderiv(shaders[i], 0x8B88, &sourceLength);
                char shaderLog[2048]{}; GLsizei written = 0;
                if (getShaderInfoLog && logLength > 1)
                    getShaderInfoLog(shaders[i], sizeof(shaderLog)-1, &written, shaderLog);
                std::uint64_t sourceHash = 1469598103934665603ull;
                if (getShaderSource && sourceLength > 1 && sourceLength < 262144) {
                    std::vector<GLchar> source(static_cast<std::size_t>(sourceLength) + 1);
                    GLsizei sourceWritten = 0;
                    getShaderSource(shaders[i], sourceLength, &sourceWritten, source.data());
                    for (GLsizei j = 0; j < sourceWritten; ++j) {
                        sourceHash ^= static_cast<unsigned char>(source[static_cast<std::size_t>(j)]);
                        sourceHash *= 1099511628211ull;
                    }
                }
                log::info("FALKANA_DEEP_GL_SHADER capture={} program={} shader={} type=0x{:x} compiled={} source_length={} source_fnv64={:x} log_length={} log={}",
                    capture, program, shaders[i], type, compiled, sourceLength, sourceHash,
                    logLength, shaderLog);
            }
        }
        if (getActiveAttrib && getAttribLocation) {
            for (GLint i = 0; i < activeAttribs && i < 64; ++i) {
                char name[256]{}; GLsizei length = 0; GLint size = 0; GLenum type = 0;
                getActiveAttrib(static_cast<GLuint>(program), static_cast<GLuint>(i),
                    sizeof(name)-1, &length, &size, &type, name);
                if (length > 0) log::info("FALKANA_DEEP_GL_ATTRIB capture={} index={} name={} size={} type=0x{:x} location={}",
                    capture, i, name, size, type, getAttribLocation(static_cast<GLuint>(program), name));
            }
        }
        if (getActiveUniform && getUniformLocation) {
            for (GLint i = 0; i < activeUniforms && i < 96; ++i) {
                char name[256]{}; GLsizei length = 0; GLint size = 0; GLenum type = 0;
                getActiveUniform(static_cast<GLuint>(program), static_cast<GLuint>(i),
                    sizeof(name)-1, &length, &size, &type, name);
                if (length > 0) log::info("FALKANA_DEEP_GL_UNIFORM capture={} index={} name={} size={} type=0x{:x} location={}",
                    capture, i, name, size, type, getUniformLocation(static_cast<GLuint>(program), name));
            }
        }
    }

    if (getVertexAttribiv) {
        const GLint count = std::min(maxAttribs, 16);
        for (GLint i = 0; i < count; ++i) {
            GLint enabled = 0, size = 0, type = 0, stride = 0, buffer = 0;
            getVertexAttribiv(static_cast<GLuint>(i), 0x8622u, &enabled);
            getVertexAttribiv(static_cast<GLuint>(i), 0x8623u, &size);
            getVertexAttribiv(static_cast<GLuint>(i), 0x8625u, &type);
            getVertexAttribiv(static_cast<GLuint>(i), 0x8624u, &stride);
            getVertexAttribiv(static_cast<GLuint>(i), 0x889Fu, &buffer);
            log::info("FALKANA_DEEP_GL_VERTEX_ATTRIB capture={} index={} enabled={} size={} type=0x{:x} stride={} buffer={}",
                capture, i, enabled, size, type, stride, buffer);
        }
    }

    if (activeTexture && maxCombinedUnits > 0) {
        const GLint limit = std::min(maxCombinedUnits, 16);
        for (GLint unit = 0; unit < limit; ++unit) {
            GLint tex2d = 0, cube = 0;
            activeTexture(0x84C0u + static_cast<GLenum>(unit));
            getInt(0x8069u, &tex2d);
            getInt(0x8514u, &cube);
            log::info("FALKANA_DEEP_GL_TEXTURE_UNIT capture={} unit={} texture_2d={} texture_cube={}",
                capture, unit, tex2d, cube);
        }
        activeTexture(static_cast<GLenum>(activeUnit));
    }

    if (readPixels && bindFramebuffer && finish && surfaceWidth > 0 && surfaceHeight > 0) {
        GLint previousFramebuffer = framebuffer;
        bindFramebuffer(0x8D40u, 0);
        finish();
        const GLint xs[] = {0, surfaceWidth / 2, surfaceWidth - 1};
        const GLint ys[] = {0, surfaceHeight / 2, surfaceHeight - 1};
        unsigned black = 0, nonBlack = 0, failed = 0;
        std::uint64_t pixelHash = 1469598103934665603ull;
        for (GLint yi = 0; yi < 3; ++yi) {
            for (GLint xi = 0; xi < 3; ++xi) {
                GLubyte px[4]{};
                readPixels(xs[xi], ys[yi], 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
                if (px[0] == 0 && px[1] == 0 && px[2] == 0 && px[3] == 255) ++black;
                else ++nonBlack;
                for (GLubyte channel : px) {
                    pixelHash ^= channel;
                    pixelHash *= 1099511628211ull;
                }
                log::info("FALKANA_DEEP_GL_PIXEL capture={} x={} y={} rgba={},{},{},{}",
                    capture, xs[xi], ys[yi], px[0], px[1], px[2], px[3]);
            }
        }
        const GLenum readError = getError();
        bindFramebuffer(0x8D40u, static_cast<GLuint>(previousFramebuffer));
        log::info("FALKANA_DEEP_GL_READBACK capture={} samples=9 black={} non_black={} failed={} fnv64={:x} gl_error=0x{:x} framebuffer_restored={}",
            capture, black, nonBlack, failed, pixelHash, readError, previousFramebuffer);
    }

    std::array<GLenum, 16> errors{};
    unsigned errorCount = 0;
    while (errorCount < errors.size()) {
        const GLenum error = getError();
        if (error == GL_NO_ERROR) break;
        errors[errorCount++] = error;
    }
    std::string errorList;
    for (unsigned i = 0; i < errorCount; ++i) {
        if (!errorList.empty()) errorList += ",";
        char errorText[16]{};
        std::snprintf(errorText, sizeof(errorText), "0x%x", errors[i]);
        errorList += errorText;
    }
    log::info("FALKANA_DEEP_GL_ERRORS capture={} pending_count={} values={} overflow_possible={}",
        capture, errorCount, errorList.empty() ? "none" : errorList,
        errorCount == errors.size() ? "yes" : "no");

    if (gAngleVulkanDeviceBridge.ready()) {
        auto gipa = gAngleVulkanDeviceBridge.instanceProcAddr();
        const VkInstance instance = gAngleVulkanDeviceBridge.instance();
        const VkPhysicalDevice physical = gAngleVulkanDeviceBridge.physicalDevice();
        auto getProps = gipa ? reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
            gipa(instance, "vkGetPhysicalDeviceProperties")) : nullptr;
        auto getMemory = gipa ? reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
            gipa(instance, "vkGetPhysicalDeviceMemoryProperties")) : nullptr;
        auto getQueues = gipa ? reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(
            gipa(instance, "vkGetPhysicalDeviceQueueFamilyProperties")) : nullptr;
        if (getProps) {
            VkPhysicalDeviceProperties props{};
            getProps(physical, &props);
            log::info("FALKANA_DEEP_VULKAN_DEVICE capture={} ready=yes api_version={}.{}.{} driver_version={} vendor_id=0x{:x} device_id=0x{:x} device_type={} name={} max_image_2d={} max_memory_allocations={} queue_family={} borrowed_device={} borrowed_queue={}",
                capture, VK_VERSION_MAJOR(props.apiVersion), VK_VERSION_MINOR(props.apiVersion),
                VK_VERSION_PATCH(props.apiVersion), props.driverVersion, props.vendorID,
                props.deviceID, static_cast<unsigned>(props.deviceType), props.deviceName,
                props.limits.maxImageDimension2D, props.limits.maxMemoryAllocationCount,
                gAngleVulkanDeviceBridge.queueFamily(),
                static_cast<void*>(gAngleVulkanDeviceBridge.device()),
                static_cast<void*>(gAngleVulkanDeviceBridge.queue()));
        }
        if (getMemory) {
            VkPhysicalDeviceMemoryProperties memory{};
            getMemory(physical, &memory);
            for (uint32_t i = 0; i < memory.memoryHeapCount; ++i) {
                log::info("FALKANA_DEEP_VULKAN_HEAP capture={} index={} size_mib={} flags=0x{:x}",
                    capture, i, memory.memoryHeaps[i].size / (1024ull * 1024ull),
                    memory.memoryHeaps[i].flags);
            }
        }
        if (getQueues) {
            uint32_t count = 0;
            getQueues(physical, &count, nullptr);
            std::vector<VkQueueFamilyProperties> queues(count);
            if (count) getQueues(physical, &count, queues.data());
            for (uint32_t i = 0; i < count; ++i) {
                log::info("FALKANA_DEEP_VULKAN_QUEUE capture={} index={} flags=0x{:x} count={} timestamp_bits={} transfer_granularity={}x{}x{}",
                    capture, i, queues[i].queueFlags, queues[i].queueCount,
                    queues[i].timestampValidBits, queues[i].minImageTransferGranularity.width,
                    queues[i].minImageTransferGranularity.height,
                    queues[i].minImageTransferGranularity.depth);
            }
        }
        log::info("FALKANA_DEEP_ARM_ASR capture={} ready={} history_reset={} failure_reason={}",
            capture, gArmAsrVulkanRuntime.ready() ? "yes" : "no",
            gArmAsrVulkanRuntime.historyNeedsReset() ? "yes" : "no",
            gAngleVulkanDeviceBridge.failureReason());
    } else {
        log::warn("FALKANA_DEEP_VULKAN_DEVICE capture={} ready=no reason={}",
            capture, gAngleVulkanDeviceBridge.failureReason());
    }
#else
    (void)display; (void)surface;
#endif
}

void runRedScreenPixelProbe(EGLDisplay display, EGLSurface surface) {
    static std::atomic<unsigned> probeFrame{0};
    const unsigned frame = probeFrame.fetch_add(1) + 1;
    if (frame < 300 || frame >= 420) return;

    if (eglGetCurrentContext() == EGL_NO_CONTEXT) {
        if (frame == 300) log::warn("FALKANA_RED_PROBE status=SKIPPED reason=NO_CURRENT_EGL_CONTEXT");
        return;
    }
    if (!gAngleGlesHandle) {
        if (frame == 300) log::warn("FALKANA_RED_PROBE status=SKIPPED reason=ANGLE_GLES_HANDLE_MISSING");
        return;
    }

    using GetIntegervFn = void (*)(GLenum, GLint*);
    using GetBooleanvFn = void (*)(GLenum, GLboolean*);
    using GetFloatvFn = void (*)(GLenum, GLfloat*);
    using IsEnabledFn = GLboolean (*)(GLenum);
    using BindFramebufferFn = void (GL_APIENTRY *)(GLenum, GLuint);
    using EnableDisableFn = void (GL_APIENTRY *)(GLenum);
    using ScissorFn = void (GL_APIENTRY *)(GLint, GLint, GLsizei, GLsizei);
    using ColorMaskFn = void (GL_APIENTRY *)(GLboolean, GLboolean, GLboolean, GLboolean);
    using ClearColorFn = void (GL_APIENTRY *)(GLfloat, GLfloat, GLfloat, GLfloat);
    using ClearFn = void (GL_APIENTRY *)(GLbitfield);
    using ReadPixelsFn = void (GL_APIENTRY *)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*);
    using GetErrorFn = GLenum (GL_APIENTRY *)();

    auto getInt = reinterpret_cast<GetIntegervFn>(dlsym(gAngleGlesHandle, "glGetIntegerv"));
    auto getBool = reinterpret_cast<GetBooleanvFn>(dlsym(gAngleGlesHandle, "glGetBooleanv"));
    auto getFloat = reinterpret_cast<GetFloatvFn>(dlsym(gAngleGlesHandle, "glGetFloatv"));
    auto isEnabled = reinterpret_cast<IsEnabledFn>(dlsym(gAngleGlesHandle, "glIsEnabled"));
    auto bindFramebuffer = reinterpret_cast<BindFramebufferFn>(dlsym(gAngleGlesHandle, "glBindFramebuffer"));
    auto enable = reinterpret_cast<EnableDisableFn>(dlsym(gAngleGlesHandle, "glEnable"));
    auto disable = reinterpret_cast<EnableDisableFn>(dlsym(gAngleGlesHandle, "glDisable"));
    auto scissor = reinterpret_cast<ScissorFn>(dlsym(gAngleGlesHandle, "glScissor"));
    auto colorMask = reinterpret_cast<ColorMaskFn>(dlsym(gAngleGlesHandle, "glColorMask"));
    auto clearColor = reinterpret_cast<ClearColorFn>(dlsym(gAngleGlesHandle, "glClearColor"));
    auto clear = reinterpret_cast<ClearFn>(dlsym(gAngleGlesHandle, "glClear"));
    auto readPixels = reinterpret_cast<ReadPixelsFn>(dlsym(gAngleGlesHandle, ("gl" "Read" "Pixels")));
    auto getError = reinterpret_cast<GetErrorFn>(dlsym(gAngleGlesHandle, "glGetError"));

    if (!getInt || !getBool || !getFloat || !isEnabled || !bindFramebuffer ||
        !enable || !disable || !scissor || !colorMask || !clearColor ||
        !clear || !readPixels || !getError) {
        if (frame == 300) log::warn("FALKANA_RED_PROBE status=SKIPPED reason=ANGLE_GL_ENTRYPOINT_MISSING");
        return;
    }

    GLint previousFramebuffer = 0;
    GLint previousScissorBox[4]{};
    GLboolean previousColorMask[4]{};
    GLfloat previousClearColor[4]{};
    const bool scissorWasEnabled = isEnabled(GL_SCISSOR_TEST) == GL_TRUE;
    getInt(GL_FRAMEBUFFER_BINDING, &previousFramebuffer);
    getInt(GL_SCISSOR_BOX, previousScissorBox);
    getBool(GL_COLOR_WRITEMASK, previousColorMask);
    getFloat(GL_COLOR_CLEAR_VALUE, previousClearColor);

    // Read from the EGL window's default framebuffer, not an intermediate Cocos FBO.
    bindFramebuffer(GL_FRAMEBUFFER, 0);
    if (frame == 300) {
        GLint viewport[4]{};
        getInt(GL_VIEWPORT, viewport);
        const GLint x = viewport[2] > 0 ? viewport[2] / 2 : 0;
        const GLint y = viewport[3] > 0 ? viewport[3] / 2 : 0;
        GLubyte pixel[4]{};
        const GLenum errorBeforeRead = getError();
        readPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        const GLenum errorAfterRead = getError();
        log::info("FALKANA_RED_PROBE_PIXEL frame={} xy={},{} rgba={},{},{},{} framebuffer_before={} viewport={},{},{},{} gl_error_before=0x{:x} gl_error_after=0x{:x} display={} surface={}",
            frame, x, y, pixel[0], pixel[1], pixel[2], pixel[3],
            previousFramebuffer, viewport[0], viewport[1], viewport[2], viewport[3],
            errorBeforeRead, errorAfterRead,
            static_cast<void*>(display), static_cast<void*>(surface));
    }

    // Force a visible red diagnostic frame while preserving all touched GL state.
    disable(GL_SCISSOR_TEST);
    colorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    clearColor(1.f, 0.f, 0.f, 1.f);
    clear(GL_COLOR_BUFFER_BIT);
    const GLenum clearError = getError();

    clearColor(previousClearColor[0], previousClearColor[1],
        previousClearColor[2], previousClearColor[3]);
    colorMask(previousColorMask[0], previousColorMask[1],
        previousColorMask[2], previousColorMask[3]);
    scissor(previousScissorBox[0], previousScissorBox[1],
        previousScissorBox[2], previousScissorBox[3]);
    if (scissorWasEnabled) enable(GL_SCISSOR_TEST);
    else disable(GL_SCISSOR_TEST);
    bindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previousFramebuffer));

    if (frame == 300 || frame == 419) {
        log::info("FALKANA_RED_PROBE_CLEAR frame={} active=yes clear_error=0x{:x} framebuffer_restored={} scissor_restored={} color_mask_restored=yes clear_color_restored=yes",
            frame, clearError, previousFramebuffer, scissorWasEnabled ? "enabled" : "disabled");
    }
}

#if defined(GEODE_IS_ANDROID64)
#ifndef EGL_REQUESTED_PRESENT_TIME_ANDROID
#define EGL_REQUESTED_PRESENT_TIME_ANDROID 0x3140
#define EGL_RENDERING_COMPLETE_TIME_ANDROID 0x3141
#define EGL_COMPOSITION_LATCH_TIME_ANDROID 0x3142
#define EGL_DISPLAY_PRESENT_TIME_ANDROID 0x3146
#define EGL_DEQUEUE_READY_TIME_ANDROID 0x3147
#define EGL_READS_DONE_TIME_ANDROID 0x3148
#endif
namespace {
using GetNextFrameIdAndroidFn = EGLBoolean (EGLAPIENTRYP)(EGLDisplay, EGLSurface, EGLuint64KHR*);
using GetFrameTimestampsAndroidFn = EGLBoolean (EGLAPIENTRYP)(
    EGLDisplay, EGLSurface, EGLuint64KHR, EGLint, const EGLint*, EGLnsecsANDROID*);
struct AndroidPresentationProbe {
    bool initialized = false;
    bool available = false;
    GetNextFrameIdAndroidFn getNextFrameId = nullptr;
    GetFrameTimestampsAndroidFn getFrameTimestamps = nullptr;
    EGLuint64KHR previousFrameId = 0;
};
AndroidPresentationProbe gAndroidPresentationProbe;

EGLuint64KHR beginAndroidPresentationProbe(EGLDisplay display, EGLSurface surface) {
    auto& probe = gAndroidPresentationProbe;
    if (!probe.initialized) {
        probe.initialized = true;
        const char* extensions = gAngle_eglQueryString
            ? gAngle_eglQueryString(display, EGL_EXTENSIONS) : nullptr;
        const bool advertised = extensions &&
            std::strstr(extensions, "EGL_ANDROID_get_frame_timestamps");
        if (advertised && gAngle_eglGetProcAddress) {
            probe.getNextFrameId = reinterpret_cast<GetNextFrameIdAndroidFn>(
                gAngle_eglGetProcAddress("eglGetNextFrameIdANDROID"));
            probe.getFrameTimestamps = reinterpret_cast<GetFrameTimestampsAndroidFn>(
                gAngle_eglGetProcAddress("eglGetFrameTimestampsANDROID"));
        }
        probe.available = advertised && probe.getNextFrameId && probe.getFrameTimestamps;
        log::info("FALKANA_ANDROID_PRESENT_TIMESTAMPS support={} get_next={} get_timestamps={}",
            probe.available ? "yes" : "no",
            probe.getNextFrameId ? "yes" : "no",
            probe.getFrameTimestamps ? "yes" : "no");
    }

    if (!probe.available) return 0;
    if (probe.previousFrameId) {
        constexpr EGLint keys[] = {
            EGL_REQUESTED_PRESENT_TIME_ANDROID,
            EGL_RENDERING_COMPLETE_TIME_ANDROID,
            EGL_COMPOSITION_LATCH_TIME_ANDROID,
            EGL_DISPLAY_PRESENT_TIME_ANDROID,
            EGL_DEQUEUE_READY_TIME_ANDROID,
            EGL_READS_DONE_TIME_ANDROID
        };
        EGLnsecsANDROID values[sizeof(keys) / sizeof(keys[0])]{};
        const EGLBoolean ok = probe.getFrameTimestamps(
            display, surface, probe.previousFrameId,
            static_cast<EGLint>(sizeof(keys) / sizeof(keys[0])), keys, values);
        log::info("FALKANA_ANDROID_PRESENT_FRAME frame_id={} query={} requested={} render_done={} latch={} display_present={} dequeue_ready={} reads_done={}",
            static_cast<unsigned long long>(probe.previousFrameId),
            ok == EGL_TRUE ? "ok" : "not_ready_or_unavailable",
            static_cast<long long>(values[0]), static_cast<long long>(values[1]),
            static_cast<long long>(values[2]), static_cast<long long>(values[3]),
            static_cast<long long>(values[4]), static_cast<long long>(values[5]));
    }
    EGLuint64KHR frameId = 0;
    if (probe.getNextFrameId(display, surface, &frameId) != EGL_TRUE) {
        log::warn("FALKANA_ANDROID_PRESENT_FRAME_ID status=UNAVAILABLE");
        return 0;
    }
    return frameId;
}

void endAndroidPresentationProbe(EGLuint64KHR frameId, EGLBoolean swapResult) {
    if (!frameId) return;
    if (swapResult == EGL_TRUE) gAndroidPresentationProbe.previousFrameId = frameId;
    else log::warn("FALKANA_ANDROID_PRESENT_FRAME_ID frame_id={} swap=FAILED",
        static_cast<unsigned long long>(frameId));
}
} // namespace
#endif

EGLBoolean EGLAPIENTRY falkana_eglSwapBuffers(EGLDisplay d,EGLSurface s) {
    const bool gameThreadRoute = isAngleGameThread();
    const bool trackedSurfaceRoute = isAngleTrackedGameSurface(d, s);
    if (!gameThreadRoute && !trackedSurfaceRoute) {
        return gSystem_eglSwapBuffers ? gSystem_eglSwapBuffers(d, s) : EGL_FALSE;
    }
    if (!gAngle_eglSwapBuffers) return EGL_FALSE;
    runFullGraphicsStateCapture(d, s);
    inspectAnglePresentationState(d, s);
    // Correlate ANGLE swaps with Android's compositor-side frame timestamps.
    // This is query-only and does not alter the native window or swap behavior.
#if defined(GEODE_IS_ANDROID64)
    const EGLuint64KHR androidFrameId = beginAndroidPresentationProbe(d, s);
#endif
    // The former red-flash probe modified 120 presented frames and could
    // obscure the original symptom. Keep this path non-invasive; the new
    // post-scene pixel sampler observes the bound framebuffer without clearing it.
    static std::atomic<bool> redProbeDisabledLogged{false};
    if (!redProbeDisabledLogged.exchange(true))
        log::info("FALKANA_RED_PROBE status=DISABLED reason=NON_INVASIVE_POST_SCENE_READBACK");
    // Emit a pre-call marker: if ANGLE blocks inside Vulkan acquire/present,
    // this line survives in logcat even though the post-call marker never runs.
    const unsigned attempt = gAngleEglSwapCalls.load(std::memory_order_relaxed) + 1;
    const auto swapStartNs = nowNs();
    const auto swapTid = static_cast<long long>(syscall(SYS_gettid));
    if (attempt == 1 || attempt % 120 == 0) {
        log::info("FALKANA_ANGLE_SWAP_BEGIN attempt={} tid={} route={} display={} surface={} start_ns={}",
            attempt, swapTid, gameThreadRoute ? "GLTHREAD" : "TRACKED_SURFACE",
            static_cast<void*>(d), static_cast<void*>(s),
            static_cast<unsigned long long>(swapStartNs));
    }
    // Sample the ANGLE-owned window framebuffer on the same GL thread, immediately
    // before the actual ANGLE swap. The system EGL observer is bypassed on this route.
    const unsigned windowProbeEvent = gAngleEglSwapCalls.load(std::memory_order_relaxed) + 1;
    captureWindowDefaultFramebufferBeforeSwap(d, s, windowProbeEvent);
    EGLBoolean r = gAngle_eglSwapBuffers(d, s);
    const auto swapEndNs = nowNs();
#if defined(GEODE_IS_ANDROID64)
    // App-side handoff checkpoint: snapshot the exact ANativeWindow associated
    // with the ANGLE EGL window surface on both sides of eglSwapBuffers.
    // This does NOT claim visibility into BufferQueue's private dequeue/queue
    // callbacks; it records the native-window identity and post-swap EGL status.
    if (attempt <= 8 || attempt % 120 == 0 || r != EGL_TRUE) {
        auto* nativeWindow = reinterpret_cast<ANativeWindow*>(gAngleNativeWindow.load(
            std::memory_order_acquire));
        int nativeWidth = 0, nativeHeight = 0, nativeFormat = 0;
        if (nativeWindow) {
            nativeWidth = ANativeWindow_getWidth(nativeWindow);
            nativeHeight = ANativeWindow_getHeight(nativeWindow);
            nativeFormat = ANativeWindow_getFormat(nativeWindow);
        }
        EGLint surfaceWidth = 0, surfaceHeight = 0;
        const EGLBoolean widthOk = gAngle_eglQuerySurface
            ? gAngle_eglQuerySurface(d, s, EGL_WIDTH, &surfaceWidth) : EGL_FALSE;
        const EGLBoolean heightOk = gAngle_eglQuerySurface
            ? gAngle_eglQuerySurface(d, s, EGL_HEIGHT, &surfaceHeight) : EGL_FALSE;
        const EGLint postSwapError = gAngle_eglGetError
            ? gAngle_eglGetError() : EGL_BAD_ACCESS;
        log::info("FALKANA_NATIVE_HANDOFF_CHECK attempt={} swap_success={} native_window={} native_size={}x{} native_format={} surface={} surface_query={} surface_size={}x{} post_swap_egl_error=0x{:x} evidence=NATIVE_WINDOW_SNAPSHOT_ONLY bufferqueue_callbacks=NOT_OBSERVED",
            attempt, r == EGL_TRUE ? "yes" : "no",
            static_cast<void*>(nativeWindow), nativeWidth, nativeHeight,
            nativeFormat, static_cast<void*>(s),
            widthOk == EGL_TRUE && heightOk == EGL_TRUE ? "ok" : "failed",
            surfaceWidth, surfaceHeight, postSwapError);
    }
#endif
    static std::uint64_t lastLoggedArrays = 0;
    static std::uint64_t lastLoggedElements = 0;
    const auto totalArrays = gCocosDrawArraysCalls.load(std::memory_order_relaxed);
    const auto totalElements = gCocosDrawElementsCalls.load(std::memory_order_relaxed);
    const auto attemptsArrays = gCocosDrawArraysAttempts.load(std::memory_order_relaxed);
    const auto attemptsElements = gCocosDrawElementsAttempts.load(std::memory_order_relaxed);
    const auto deltaArrays = totalArrays - lastLoggedArrays;
    const auto deltaElements = totalElements - lastLoggedElements;
    if (attempt <= 8 || attempt % 60 == 0 || deltaArrays == 0 && deltaElements == 0) {
        log::info("FALKANA_COCOS_DRAW_SUMMARY swap_attempt={} arrays_attempts={} elements_attempts={} arrays_completed={} elements_completed={} arrays_since_previous={} elements_since_previous={} last_mode=0x{:x} last_count={} swap_success={}",
            attempt, static_cast<unsigned long long>(attemptsArrays),
            static_cast<unsigned long long>(attemptsElements),
            static_cast<unsigned long long>(totalArrays),
            static_cast<unsigned long long>(totalElements),
            static_cast<unsigned long long>(deltaArrays),
            static_cast<unsigned long long>(deltaElements),
            gCocosLastDrawMode.load(std::memory_order_relaxed),
            gCocosLastDrawCount.load(std::memory_order_relaxed),
            r == EGL_TRUE ? "yes" : "no");
    }
    lastLoggedArrays = totalArrays;
    lastLoggedElements = totalElements;
    const auto swapDurationUs = swapStartNs && swapEndNs >= swapStartNs
        ? (swapEndNs - swapStartNs) / 1000ull : 0ull;
#if defined(GEODE_IS_ANDROID64)
    endAndroidPresentationProbe(androidFrameId, r);
#endif
    unsigned n = gAngleEglSwapCalls.fetch_add(1) + 1;
    if (n == 1 || n % 120 == 0 || swapDurationUs >= 50000ull || r != EGL_TRUE) {
        log::info("FALKANA_ANGLE_SWAP_END swaps={} success={} duration_us={} egl_owner=ANGLE route={} tid={} display_match={} surface_match={}",
            n, r == EGL_TRUE ? "yes" : "no",
            static_cast<unsigned long long>(swapDurationUs),
            gameThreadRoute ? "GLTHREAD" : "TRACKED_SURFACE",
            swapTid,
            reinterpret_cast<std::uintptr_t>(d) == gCocosCurrentDisplay.load() ? "yes" : "no",
            reinterpret_cast<std::uintptr_t>(s) == gCocosCurrentSurface.load() ? "yes" : "no");
    }
    return r;
}
template<class Fn, class Detour>
bool installAngleEglHook(const char* name, Detour detour, Fn& originalOut,
                         tulip::hook::AbstractFunction abstract,
                         std::vector<geode::Hook*>& installed) {
    void* target = dlsym(RTLD_DEFAULT, name);
    if (!target) return false;
    Dl_info info{};
    const char* owner = symbolOwner(target, info);
    if (!owner || !std::strstr(owner, "libEGL.so")) {
        log::error("FALKANA_ANGLE_EGL_HOOK unexpected_owner symbol={} owner={}", name, owner ? owner : "unknown");
        return false;
    }
    tulip::hook::WrapperMetadata metadata{
        .m_convention = geode::hook::createConvention(tulip::hook::TulipConvention::Default),
        .m_abstract = abstract
    };
    auto wrapped = geode::hook::createWrapper(target, metadata);
    if (wrapped.isErr()) {
        log::error("FALKANA_ANGLE_EGL_HOOK original_wrapper_failed symbol={} error={}", name, wrapped.unwrapErr());
        return false;
    }
    originalOut = reinterpret_cast<Fn>(wrapped.unwrap());
    auto hook = Mod::get()->hook(target, detour, std::string("Falkana selective ANGLE EGL ") + name,
                                 tulip::hook::TulipConvention::Default);
    if (hook.isErr()) {
        originalOut = nullptr;
        log::error("FALKANA_ANGLE_EGL_HOOK install_failed symbol={} error={}", name, hook.unwrapErr());
        return false;
    }
    installed.push_back(hook.unwrap());
    log::info("FALKANA_ANGLE_EGL_HOOK installed symbol={} mode=THREAD_SELECTIVE_SYSTEM_PASSTHROUGH", name);
    return true;
}
template<class Fn> bool resolveAngleEgl(Fn& fn,const char* name) {
    fn=reinterpret_cast<Fn>(dlsym(gAngleEglHandle,name));
    if(!fn && gAngle_eglGetProcAddress) fn=reinterpret_cast<Fn>(gAngle_eglGetProcAddress(name));
    if(!fn) log::error("FALKANA_ANGLE_EGL_RESOLVE missing={}",name);
    return fn!=nullptr;
}
bool resolveAngleEglFunctions() {
    if(!gAngleEglHandle) return false;
    if(!resolveAngleEgl(gAngle_eglGetProcAddress,"eglGetProcAddress")) return false;
#define RESOLVE(name) if(!resolveAngleEgl(gAngle_##name,#name)) return false
    RESOLVE(eglGetDisplay); RESOLVE(eglInitialize); RESOLVE(eglTerminate); RESOLVE(eglGetConfigs); RESOLVE(eglChooseConfig); RESOLVE(eglGetConfigAttrib); RESOLVE(eglCreateWindowSurface); RESOLVE(eglCreatePbufferSurface); RESOLVE(eglDestroySurface); RESOLVE(eglQuerySurface); RESOLVE(eglCreateContext); RESOLVE(eglDestroyContext); RESOLVE(eglMakeCurrent); RESOLVE(eglGetCurrentContext); RESOLVE(eglGetCurrentSurface); RESOLVE(eglGetCurrentDisplay); RESOLVE(eglQueryContext); RESOLVE(eglWaitGL); RESOLVE(eglWaitNative); RESOLVE(eglSwapBuffers); RESOLVE(eglCopyBuffers); RESOLVE(eglGetError); RESOLVE(eglQueryString); RESOLVE(eglBindAPI); RESOLVE(eglQueryAPI); RESOLVE(eglReleaseThread); RESOLVE(eglSurfaceAttrib); RESOLVE(eglBindTexImage); RESOLVE(eglReleaseTexImage); RESOLVE(eglSwapInterval);
#undef RESOLVE
    gAngleGlGetString=reinterpret_cast<AngleGlGetString>(dlsym(gAngleGlesHandle,"glGetString"));
    gAngleGetPlatformDisplayExt=reinterpret_cast<AngleGetPlatformDisplay>(gAngle_eglGetProcAddress("eglGetPlatformDisplayEXT"));
    if (!gAngleGetPlatformDisplayExt) log::error("FALKANA_ANGLE_EGL_RESOLVE missing=eglGetPlatformDisplayEXT; Vulkan backend selection is mandatory");
    return gAngleGlGetString!=nullptr && gAngleGetPlatformDisplayExt!=nullptr;
}

// Isolated ANGLE validation: this owns a private pbuffer context on a worker
// thread. It never touches the game's EGLDisplay/EGLSurface/EGLContext and
// never patches Cocos GLES relocations. A PASS proves only that ANGLE's
// Vulkan-backed offscreen context can execute GL commands, not that Cocos
// has been redirected to ANGLE.
void runAnglePrivateVulkanProbe() {
#if defined(GEODE_IS_ANDROID64)
    log::info("FALKANA_ANGLE_PRIVATE_PROBE status=START backend=VULKAN device=HARDWARE validation_layers=OFF surface=PBUFFER thread=WORKER");
    if (!resolveAngleEglFunctions()) {
        log::error("FALKANA_ANGLE_PRIVATE_PROBE status=FAIL stage=RESOLVE_ANGLE_EGL");
        return;
    }

    const EGLint displayAttrs[] = {
        FALKANA_EGL_PLATFORM_ANGLE_TYPE, FALKANA_EGL_PLATFORM_ANGLE_TYPE_VULKAN,
        FALKANA_EGL_PLATFORM_ANGLE_DEVICE_TYPE, FALKANA_EGL_PLATFORM_ANGLE_DEVICE_TYPE_HARDWARE,
        FALKANA_EGL_PLATFORM_ANGLE_DEBUG_LAYERS_ENABLED, EGL_FALSE,
        EGL_NONE
    };
    EGLDisplay display = gAngleGetPlatformDisplayExt(
        FALKANA_EGL_PLATFORM_ANGLE, EGL_DEFAULT_DISPLAY, displayAttrs);
    if (display == EGL_NO_DISPLAY) {
        const EGLint err = gAngle_eglGetError ? gAngle_eglGetError() : EGL_NOT_INITIALIZED;
        log::error("FALKANA_ANGLE_PRIVATE_PROBE status=FAIL stage=GET_PLATFORM_DISPLAY egl_error=0x{:x}", err);
        return;
    }

    EGLint major = 0, minor = 0;
    if (gAngle_eglInitialize(display, &major, &minor) != EGL_TRUE) {
        const EGLint err = gAngle_eglGetError ? gAngle_eglGetError() : EGL_NOT_INITIALIZED;
        log::error("FALKANA_ANGLE_PRIVATE_PROBE status=FAIL stage=INITIALIZE egl_error=0x{:x}", err);
        return;
    }

    // Check whether this ANGLE/Vulkan display exposes a window-capable ES2
    // config compatible with the retail GLThread's observed RGBA8/depth24/stencil8
    // request. This is still a config-only probe: it does not touch the game's
    // ANativeWindow or create a game surface.
    EGLConfig windowConfig = nullptr;
    EGLint windowConfigCount = 0;
    const EGLint windowAttrs[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8,
        EGL_NONE
    };
    const EGLBoolean windowConfigOk = gAngle_eglChooseConfig(
        display, windowAttrs, &windowConfig, 1, &windowConfigCount);
    if (windowConfigOk == EGL_TRUE && windowConfigCount > 0 && windowConfig) {
        const EGLint keys[] = {EGL_CONFIG_ID, EGL_RED_SIZE, EGL_GREEN_SIZE, EGL_BLUE_SIZE,
            EGL_ALPHA_SIZE, EGL_DEPTH_SIZE, EGL_STENCIL_SIZE, EGL_SURFACE_TYPE,
            EGL_RENDERABLE_TYPE, EGL_NATIVE_VISUAL_ID, EGL_CONFORMANT};
        EGLint values[11]{};
        for (unsigned i = 0; i < 11; ++i) {
            if (!gAngle_eglGetConfigAttrib(display, windowConfig, keys[i], &values[i])) values[i] = -1;
        }
        log::info("FALKANA_ANGLE_WINDOW_CONFIG status=PASS config_id={} rgba={}/{}/{}/{} depth={} stencil={} surface_bits=0x{:x} renderable_bits=0x{:x} native_visual_id={} conformant=0x{:x} game_window_used=no",
            values[0], values[1], values[2], values[3], values[4], values[5], values[6],
            values[7], values[8], values[9], values[10]);
    } else {
        const EGLint err = gAngle_eglGetError ? gAngle_eglGetError() : EGL_NOT_INITIALIZED;
        log::error("FALKANA_ANGLE_WINDOW_CONFIG status=FAIL stage=CHOOSE_WINDOW_ES2_CONFIG returned={} egl_error=0x{:x}",
            windowConfigCount, err);
    }

    EGLConfig config = nullptr;
    EGLint configCount = 0;
    const EGLint configAttrs[] = {
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_NONE
    };
    if (gAngle_eglChooseConfig(display, configAttrs, &config, 1, &configCount) != EGL_TRUE || configCount < 1) {
        const EGLint err = gAngle_eglGetError ? gAngle_eglGetError() : EGL_NOT_INITIALIZED;
        gAngle_eglTerminate(display);
        log::error("FALKANA_ANGLE_PRIVATE_PROBE status=FAIL stage=CHOOSE_PBUFFER_CONFIG egl_error=0x{:x}", err);
        return;
    }

    if (gAngle_eglBindAPI(EGL_OPENGL_ES_API) != EGL_TRUE) {
        const EGLint err = gAngle_eglGetError ? gAngle_eglGetError() : EGL_NOT_INITIALIZED;
        gAngle_eglTerminate(display);
        log::error("FALKANA_ANGLE_PRIVATE_PROBE status=FAIL stage=BIND_GLES_API egl_error=0x{:x}", err);
        return;
    }

    const EGLint surfaceAttrs[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
    EGLSurface surface = gAngle_eglCreatePbufferSurface(display, config, surfaceAttrs);
    if (surface == EGL_NO_SURFACE) {
        const EGLint err = gAngle_eglGetError ? gAngle_eglGetError() : EGL_NOT_INITIALIZED;
        gAngle_eglTerminate(display);
        log::error("FALKANA_ANGLE_PRIVATE_PROBE status=FAIL stage=CREATE_PBUFFER egl_error=0x{:x}", err);
        return;
    }

    const EGLint contextAttrs[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    EGLContext context = gAngle_eglCreateContext(display, config, EGL_NO_CONTEXT, contextAttrs);
    if (context == EGL_NO_CONTEXT) {
        const EGLint err = gAngle_eglGetError ? gAngle_eglGetError() : EGL_NOT_INITIALIZED;
        gAngle_eglDestroySurface(display, surface);
        gAngle_eglTerminate(display);
        log::error("FALKANA_ANGLE_PRIVATE_PROBE status=FAIL stage=CREATE_CONTEXT egl_error=0x{:x}", err);
        return;
    }

    if (gAngle_eglMakeCurrent(display, surface, surface, context) != EGL_TRUE) {
        const EGLint err = gAngle_eglGetError ? gAngle_eglGetError() : EGL_NOT_INITIALIZED;
        gAngle_eglDestroyContext(display, context);
        gAngle_eglDestroySurface(display, surface);
        gAngle_eglTerminate(display);
        log::error("FALKANA_ANGLE_PRIVATE_PROBE status=FAIL stage=MAKE_CURRENT egl_error=0x{:x}", err);
        return;
    }

    using ClearColorFn = void (*)(float, float, float, float);
    using ClearFn = void (*)(unsigned int);
    using FinishFn = void (*)();
    auto clearColor = reinterpret_cast<ClearColorFn>(dlsym(gAngleGlesHandle, "glClearColor"));
    auto clear = reinterpret_cast<ClearFn>(dlsym(gAngleGlesHandle, "glClear"));
    auto finish = reinterpret_cast<FinishFn>(dlsym(gAngleGlesHandle, "glFinish"));
    const auto vendor = reinterpret_cast<const char*>(gAngleGlGetString(0x1F00));
    const auto renderer = reinterpret_cast<const char*>(gAngleGlGetString(0x1F01));
    const auto version = reinterpret_cast<const char*>(gAngleGlGetString(0x1F02));

    if (!clearColor || !clear || !finish || !renderer || !version) {
        log::error("FALKANA_ANGLE_PRIVATE_PROBE status=FAIL stage=GLES_ENTRYPOINTS_OR_CONTEXT");
    } else {
        clearColor(0.08f, 0.18f, 0.32f, 1.0f);
        clear(0x00004000u); // GL_COLOR_BUFFER_BIT
        finish();
        log::info("FALKANA_ANGLE_PRIVATE_PROBE status=PASS backend=VULKAN egl_version={}.{} vendor={} renderer={} gles_version={} pbuffer=16x16 clear_finish=PASS cocos_dispatch=UNCHANGED",
                  major, minor, vendor ? vendor : "unknown", renderer, version);
    }

    (void)gAngle_eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    (void)gAngle_eglDestroyContext(display, context);
    (void)gAngle_eglDestroySurface(display, surface);
    (void)gAngle_eglTerminate(display);
#else
    log::info("FALKANA_ANGLE_PRIVATE_PROBE status=SKIPPED reason=ANDROID64_ONLY");
#endif
}

template <class Fn>
bool resolveSystemEglFunction(Fn& output, const char* name) {
    void* const address = dlsym(RTLD_DEFAULT, name);
    Dl_info info{};
    const char* const owner = symbolOwner(address, info);
    if (!address || !owner || !std::strstr(owner, "libEGL.so")) {
        log::error("FALKANA_ANGLE_SYSTEM_EGL_RESOLVE failed symbol={} owner={}",
            name, owner ? owner : "unresolved");
        return false;
    }
    output = reinterpret_cast<Fn>(address);
    return true;
}

bool installAngleEglHooks() {
    if (!gAngleEglHandle || !gAngleGlesHandle || !gAngleGetPlatformDisplayExt) {
        log::error("FALKANA_ANGLE_EGL_HOOK status=BLOCKED reason=ANGLE_RUNTIME_NOT_READY");
        return false;
    }
    auto* mod = Mod::get();
    if (!mod) {
        log::error("FALKANA_ANGLE_EGL_HOOK status=BLOCKED reason=MOD_HANDLE_UNAVAILABLE");
        return false;
    }
    auto& installed = gAngleEglHooks;
    installed.clear();
    bool ok = true;
#define INSTALL_EGL(name, signature) if (ok) ok = installAngleEglHook("egl" #name, &falkana_egl##name, gSystem_egl##name, tulip::hook::AbstractFunction::from<signature>(), installed)
    INSTALL_EGL(GetDisplay, EGLDisplay(EGLNativeDisplayType));
    INSTALL_EGL(Initialize, EGLBoolean(EGLDisplay, EGLint*, EGLint*));
    INSTALL_EGL(Terminate, EGLBoolean(EGLDisplay));
    INSTALL_EGL(GetConfigs, EGLBoolean(EGLDisplay, EGLConfig*, EGLint, EGLint*));
    INSTALL_EGL(ChooseConfig, EGLBoolean(EGLDisplay, const EGLint*, EGLConfig*, EGLint, EGLint*));
    INSTALL_EGL(GetConfigAttrib, EGLBoolean(EGLDisplay, EGLConfig, EGLint, EGLint*));
    INSTALL_EGL(CreateWindowSurface, EGLSurface(EGLDisplay, EGLConfig, EGLNativeWindowType, const EGLint*));
    INSTALL_EGL(CreatePbufferSurface, EGLSurface(EGLDisplay, EGLConfig, const EGLint*));
    INSTALL_EGL(DestroySurface, EGLBoolean(EGLDisplay, EGLSurface));
    INSTALL_EGL(QuerySurface, EGLBoolean(EGLDisplay, EGLSurface, EGLint, EGLint*));
    INSTALL_EGL(CreateContext, EGLContext(EGLDisplay, EGLConfig, EGLContext, const EGLint*));
    INSTALL_EGL(DestroyContext, EGLBoolean(EGLDisplay, EGLContext));
    INSTALL_EGL(MakeCurrent, EGLBoolean(EGLDisplay, EGLSurface, EGLSurface, EGLContext));
    INSTALL_EGL(GetCurrentContext, EGLContext());
    INSTALL_EGL(GetCurrentSurface, EGLSurface(EGLint));
    INSTALL_EGL(GetCurrentDisplay, EGLDisplay());
    INSTALL_EGL(QueryContext, EGLBoolean(EGLDisplay, EGLContext, EGLint, EGLint*));
    INSTALL_EGL(WaitGL, EGLBoolean());
    INSTALL_EGL(WaitNative, EGLBoolean(EGLint));
    INSTALL_EGL(SwapBuffers, EGLBoolean(EGLDisplay, EGLSurface));
    INSTALL_EGL(CopyBuffers, EGLBoolean(EGLDisplay, EGLSurface, EGLNativePixmapType));
    INSTALL_EGL(GetError, EGLint());
    INSTALL_EGL(QueryString, const char*(EGLDisplay, EGLint));
    INSTALL_EGL(BindAPI, EGLBoolean(EGLenum));
    INSTALL_EGL(QueryAPI, EGLenum());
    INSTALL_EGL(ReleaseThread, EGLBoolean());
    INSTALL_EGL(SurfaceAttrib, EGLBoolean(EGLDisplay, EGLSurface, EGLint, EGLint));
    INSTALL_EGL(BindTexImage, EGLBoolean(EGLDisplay, EGLSurface, EGLint));
    INSTALL_EGL(ReleaseTexImage, EGLBoolean(EGLDisplay, EGLSurface, EGLint));
    INSTALL_EGL(SwapInterval, EGLBoolean(EGLDisplay, EGLint));
    INSTALL_EGL(GetProcAddress, __eglMustCastToProperFunctionPointerType(const char*));
#undef INSTALL_EGL
    if (!ok) {
        for (auto* hook : installed) (void)mod->disownHook(hook);
        installed.clear();
        gAngleHandoffEnabled.store(false);
        log::error("FALKANA_ANGLE_EGL_HOOK status=FAILED_AND_ROLLED_BACK");
        return false;
    }
    gAngleHandoffEnabled.store(true);
    log::warn("FALKANA_ANGLE_EGL_HOOK status=ARMED hook_count={} policy=GLTHREAD_ANGLE_OTHER_THREADS_SYSTEM_EGL", installed.size());
    return true;
}
#undef FWD

void snapshotAtModLoad() {
    ModuleInfo module{};
    dl_iterate_phdr(findCocosModule, &module);

    auto getDisplay = reinterpret_cast<GetCurrentDisplay>(dlsym(RTLD_DEFAULT, "eglGetCurrentDisplay"));
    auto getContext = reinterpret_cast<GetCurrentContext>(dlsym(RTLD_DEFAULT, "eglGetCurrentContext"));
    auto getProc = dlsym(RTLD_DEFAULT, "eglGetProcAddress");

    Dl_info displayInfo{}, contextInfo{}, procInfo{};
    const char* displayOwner = symbolOwner(reinterpret_cast<void*>(getDisplay), displayInfo);
    const char* contextOwner = symbolOwner(reinterpret_cast<void*>(getContext), contextInfo);
    const char* procOwner = symbolOwner(getProc, procInfo);

    const auto display = getDisplay ? getDisplay() : nullptr;
    const auto context = getContext ? getContext() : nullptr;
    const auto stamp = modLoadedNs.load();
    const auto loaderTid = static_cast<long long>(syscall(SYS_gettid));
    const auto loaderName = currentThreadName();

    log::info("FALKANA_TIMING MOD_LOAD_SNAPSHOT monotonic_ns={} cocos_module_loaded={} cocos_path={}",
              stamp, module.found ? "yes" : "no",
              module.path.empty() ? "unknown" : module.path);
    log::info("FALKANA_TIMING MOD_LOAD_EGL_SYMBOLS getCurrentDisplay_owner={} getCurrentContext_owner={} getProcAddress_owner={}",
              displayOwner, contextOwner, procOwner);
    log::info("FALKANA_TIMING MOD_LOAD_CALLER_EGL display={} context={} context_present={}",
              static_cast<const void*>(display), static_cast<const void*>(context),
              context ? "yes" : "no");
    log::info("FALKANA_THREAD mod_load tid={} name={} glsurfaceview_name_candidate=no",
              loaderTid, loaderName);
    log::info("FALKANA_TIMING MOD_LOAD_NOTE context query is on the Geode loader callback thread; it does not inspect the separate GL render thread");
}

bool inModule(const ModuleInfo& m, std::uintptr_t p, std::size_t n) {
    return m.found && p >= m.low && p <= m.high && n <= m.high - p;
}

template <class T>
T* dynPtr(const ModuleInfo& m, ElfW(Addr) value, std::size_t count = 1) {
    const auto p = m.base + static_cast<std::uintptr_t>(value);
    return inModule(m, p, sizeof(T) * count) ? reinterpret_cast<T*>(p) : nullptr;
}

struct DynamicInfo {
    ElfW(Sym)* symtab = nullptr;
    const char* strtab = nullptr;
    std::size_t strsz = 0;
    ElfW(Rela)* rela = nullptr;
    std::size_t relasz = 0;
    ElfW(Rela)* jmprela = nullptr;
    std::size_t pltrelsz = 0;
    bool pltIsRela = false;
};

bool readDynamic(const ModuleInfo& m, DynamicInfo& d) {
    const ElfW(Phdr)* dynamicPhdr = nullptr;
    for (ElfW(Half) i = 0; i < m.phnum; ++i) {
        if (m.phdr[i].p_type == PT_DYNAMIC) {
            dynamicPhdr = &m.phdr[i];
            break;
        }
    }
    if (!dynamicPhdr) return false;
    auto* entries = reinterpret_cast<ElfW(Dyn)*>(m.base + dynamicPhdr->p_vaddr);
    const std::size_t maxEntries = dynamicPhdr->p_memsz / sizeof(ElfW(Dyn));
    ElfW(Addr) sym = 0, str = 0, rela = 0, jmp = 0;
    std::size_t relaSize = 0, pltSize = 0, strSize = 0;
    ElfW(Sword) pltRel = DT_REL;
    for (std::size_t i = 0; i < maxEntries && entries[i].d_tag != DT_NULL; ++i) {
        switch (entries[i].d_tag) {
            case DT_SYMTAB: sym = entries[i].d_un.d_ptr; break;
            case DT_STRTAB: str = entries[i].d_un.d_ptr; break;
            case DT_STRSZ: strSize = entries[i].d_un.d_val; break;
            case DT_RELA: rela = entries[i].d_un.d_ptr; break;
            case DT_RELASZ: relaSize = entries[i].d_un.d_val; break;
            case DT_JMPREL: jmp = entries[i].d_un.d_ptr; break;
            case DT_PLTRELSZ: pltSize = entries[i].d_un.d_val; break;
            case DT_PLTREL: pltRel = entries[i].d_un.d_val; break;
            default: break;
        }
    }
    d.symtab = dynPtr<ElfW(Sym)>(m, sym);
    d.strtab = dynPtr<char>(m, str);
    d.strsz = strSize;
    d.rela = relaSize && relaSize % sizeof(ElfW(Rela)) == 0
        ? dynPtr<ElfW(Rela)>(m, rela, relaSize / sizeof(ElfW(Rela))) : nullptr;
    d.relasz = relaSize;
    d.pltrelsz = pltSize;
    d.pltIsRela = pltRel == DT_RELA;
    d.jmprela = d.pltIsRela && pltSize && pltSize % sizeof(ElfW(Rela)) == 0
        ? dynPtr<ElfW(Rela)>(m, jmp, pltSize / sizeof(ElfW(Rela))) : nullptr;
    return d.symtab && d.strtab && d.strsz;
}

bool isGlesImport(const char* name) {
    return name && std::strncmp(name, "gl", 2) == 0;
}

struct EglImportTarget {
    const char* name;
    void* target;
};

std::vector<EglImportTarget> cocosEglImportTargets() {
    return {
        {"eglGetDisplay", reinterpret_cast<void*>(&falkana_eglGetDisplay)},
        {"eglInitialize", reinterpret_cast<void*>(&falkana_eglInitialize)},
        {"eglTerminate", reinterpret_cast<void*>(&falkana_eglTerminate)},
        {"eglGetConfigs", reinterpret_cast<void*>(&falkana_eglGetConfigs)},
        {"eglChooseConfig", reinterpret_cast<void*>(&falkana_eglChooseConfig)},
        {"eglGetConfigAttrib", reinterpret_cast<void*>(&falkana_eglGetConfigAttrib)},
        {"eglCreateWindowSurface", reinterpret_cast<void*>(&falkana_eglCreateWindowSurface)},
        {"eglCreatePbufferSurface", reinterpret_cast<void*>(&falkana_eglCreatePbufferSurface)},
        {"eglDestroySurface", reinterpret_cast<void*>(&falkana_eglDestroySurface)},
        {"eglQuerySurface", reinterpret_cast<void*>(&falkana_eglQuerySurface)},
        {"eglCreateContext", reinterpret_cast<void*>(&falkana_eglCreateContext)},
        {"eglDestroyContext", reinterpret_cast<void*>(&falkana_eglDestroyContext)},
        {"eglMakeCurrent", reinterpret_cast<void*>(&falkana_eglMakeCurrent)},
        {"eglGetCurrentContext", reinterpret_cast<void*>(&falkana_eglGetCurrentContext)},
        {"eglGetCurrentSurface", reinterpret_cast<void*>(&falkana_eglGetCurrentSurface)},
        {"eglGetCurrentDisplay", reinterpret_cast<void*>(&falkana_eglGetCurrentDisplay)},
        {"eglQueryContext", reinterpret_cast<void*>(&falkana_eglQueryContext)},
        {"eglWaitGL", reinterpret_cast<void*>(&falkana_eglWaitGL)},
        {"eglWaitNative", reinterpret_cast<void*>(&falkana_eglWaitNative)},
        {"eglSwapBuffers", reinterpret_cast<void*>(&falkana_eglSwapBuffers)},
        {"eglCopyBuffers", reinterpret_cast<void*>(&falkana_eglCopyBuffers)},
        {"eglGetError", reinterpret_cast<void*>(&falkana_eglGetError)},
        {"eglQueryString", reinterpret_cast<void*>(&falkana_eglQueryString)},
        {"eglBindAPI", reinterpret_cast<void*>(&falkana_eglBindAPI)},
        {"eglQueryAPI", reinterpret_cast<void*>(&falkana_eglQueryAPI)},
        {"eglReleaseThread", reinterpret_cast<void*>(&falkana_eglReleaseThread)},
        {"eglSurfaceAttrib", reinterpret_cast<void*>(&falkana_eglSurfaceAttrib)},
        {"eglBindTexImage", reinterpret_cast<void*>(&falkana_eglBindTexImage)},
        {"eglReleaseTexImage", reinterpret_cast<void*>(&falkana_eglReleaseTexImage)},
        {"eglSwapInterval", reinterpret_cast<void*>(&falkana_eglSwapInterval)},
        {"eglGetProcAddress", reinterpret_cast<void*>(&falkana_eglGetProcAddress)}
    };
}

void* findCocosEglDetour(const char* name, const std::vector<EglImportTarget>& targets) {
    for (const auto& item : targets) {
        if (std::strcmp(item.name, name) == 0) return item.target;
    }
    return nullptr;
}

bool patchCocosEglRelocations() {
    if (!gAngleEglHandle || !gAngleGlesHandle || !gAngleGetPlatformDisplayExt) {
        log::error("FALKANA_ANGLE_EGL_GOT_PATCH status=BLOCKED reason=ANGLE_RUNTIME_NOT_READY");
        return false;
    }
    ModuleInfo module{};
    dl_iterate_phdr(findCocosModule, &module);
    if (!module.found) {
        log::error("FALKANA_ANGLE_EGL_GOT_PATCH status=BLOCKED reason=COCOS_MODULE_NOT_FOUND");
        return false;
    }
    DynamicInfo dyn{};
    if (!readDynamic(module, dyn)) {
        log::error("FALKANA_ANGLE_EGL_GOT_PATCH status=BLOCKED reason=COCOS_DYNAMIC_TABLE_INVALID");
        return false;
    }

    const auto targets = cocosEglImportTargets();
    std::unordered_set<std::uintptr_t> seen;
    struct PendingEglPatch { std::uintptr_t slot; std::uintptr_t oldTarget; std::uintptr_t newTarget; std::string name; };
    std::vector<PendingEglPatch> pending;
    bool valid = true;
    auto collect = [&](const ElfW(Rela)& rel) {
        if (!valid) return;
        const auto type = ELF64_R_TYPE(rel.r_info);
        if (type != R_AARCH64_JUMP_SLOT && type != R_AARCH64_GLOB_DAT) return;
        const auto symIndex = ELF64_R_SYM(rel.r_info);
        if (!inModule(module, reinterpret_cast<std::uintptr_t>(dyn.symtab + symIndex), sizeof(ElfW(Sym)))) return;
        const auto nameOffset = dyn.symtab[symIndex].st_name;
        if (nameOffset >= dyn.strsz) return;
        const char* name = dyn.strtab + nameOffset;
        if (!name || std::strncmp(name, "egl", 3) != 0) return;
        const auto slot = module.base + static_cast<std::uintptr_t>(rel.r_offset);
        if (!inModule(module, slot, sizeof(std::uintptr_t)) || !seen.insert(slot).second) return;
        void* detour = findCocosEglDetour(name, targets);
        if (!detour) {
            log::error("FALKANA_ANGLE_EGL_GOT_PATCH status=BLOCKED reason=UNSUPPORTED_COCOS_EGL_IMPORT symbol={}", name);
            valid = false;
            return;
        }
        std::uintptr_t oldTarget = 0;
        std::memcpy(&oldTarget, reinterpret_cast<const void*>(slot), sizeof(oldTarget));
        pending.push_back({slot, oldTarget, reinterpret_cast<std::uintptr_t>(detour), name});
    };
    if (dyn.rela) for (std::size_t i = 0; i < dyn.relasz / sizeof(ElfW(Rela)) && valid; ++i) collect(dyn.rela[i]);
    if (dyn.jmprela) for (std::size_t i = 0; i < dyn.pltrelsz / sizeof(ElfW(Rela)) && valid; ++i) collect(dyn.jmprela[i]);
    if (!valid || pending.empty()) {
        log::error("FALKANA_ANGLE_EGL_GOT_PATCH status=BLOCKED reason=PREFLIGHT_FAILED slots={} supported_imports={}",
                   pending.size(), targets.size());
        return false;
    }

    for (const auto& item : pending) {
        geode::ByteVector bytes(sizeof(item.newTarget));
        std::memcpy(bytes.data(), &item.newTarget, sizeof(item.newTarget));
        auto result = Mod::get()->patch(reinterpret_cast<void*>(item.slot), bytes);
        if (!result) {
            log::error("FALKANA_ANGLE_EGL_GOT_PATCH status=FAILED symbol={} error={}", item.name, result.unwrapErr());
            for (auto* patch : gEglRelocationPatches) (void)patch->toggle(false);
            gEglRelocationPatches.clear();
            return false;
        }
        gEglRelocationPatches.push_back(result.unwrap());
    }
    log::info("FALKANA_ANGLE_EGL_GOT_PATCH status=PASS cocos_egl_slots={} scope=LIBCOCOS2DCPP_ONLY android_framework_egl=UNCHANGED",
              pending.size());
    return true;
}

bool rollbackCocosEglRelocations(const char* reason) {
    std::vector<geode::Patch*> stillActive;
    unsigned restored = 0, failed = 0;
    for (auto* patch : gEglRelocationPatches) {
        if (!patch) continue;
        auto result = patch->toggle(false);
        if (result) ++restored;
        else { ++failed; stillActive.push_back(patch); }
    }
    gEglRelocationPatches.swap(stillActive);
    log::warn("FALKANA_ANGLE_EGL_GOT_ROLLBACK reason={} restored={} failed={} retained_active={}",
              reason, restored, failed, gEglRelocationPatches.size());
    return failed == 0;
}

void inspectRelocation(const ModuleInfo& m, const DynamicInfo& d,
                       const ElfW(Rela)& rel, std::unordered_set<std::uintptr_t>& seen,
                       unsigned& total, unsigned& resolved, unsigned& angle,
                       unsigned& system, unsigned& unknown) {
    const auto type = ELF64_R_TYPE(rel.r_info);
    if (type != R_AARCH64_JUMP_SLOT && type != R_AARCH64_GLOB_DAT) return;
    const auto symIndex = ELF64_R_SYM(rel.r_info);
    if (!inModule(m, reinterpret_cast<std::uintptr_t>(d.symtab + symIndex), sizeof(ElfW(Sym)))) return;
    const auto nameOffset = d.symtab[symIndex].st_name;
    if (nameOffset >= d.strsz) return;
    const char* name = d.strtab + nameOffset;
    if (!isGlesImport(name)) return;
    const auto slotAddress = m.base + static_cast<std::uintptr_t>(rel.r_offset);
    if (!inModule(m, slotAddress, sizeof(std::uintptr_t)) || !seen.insert(slotAddress).second) return;

    ++total;
    std::uintptr_t target = 0;
    std::memcpy(&target, reinterpret_cast<const void*>(slotAddress), sizeof(target));
    Dl_info owner{};
    const bool hasOwner = target && dladdr(reinterpret_cast<void*>(target), &owner) != 0;
    const char* path = hasOwner && owner.dli_fname ? owner.dli_fname : "unresolved";
    if (hasOwner) {
        ++resolved;
        if (std::strstr(path, "libGLESv2_angle.so")) ++angle;
        else if (std::strstr(path, "libGLESv2.so")) ++system;
        else ++unknown;
    }
    log::info("FALKANA_GOT symbol={} owner={} address=0x{:x}", name, path,
              static_cast<unsigned long long>(target));
}

void auditCocosGlesGot() {
    ModuleInfo module{};
    dl_iterate_phdr(findCocosModule, &module);
    if (!module.found) {
        log::warn("FALKANA_GOT libcocos2dcpp.so not found in loaded modules");
        return;
    }
    DynamicInfo dyn{};
    if (!readDynamic(module, dyn)) {
        log::warn("FALKANA_GOT could not safely parse Cocos dynamic relocation tables");
        return;
    }
    std::unordered_set<std::uintptr_t> seen;
    unsigned total = 0, resolved = 0, angle = 0, system = 0, unknown = 0;
    if (dyn.rela) {
        const auto count = dyn.relasz / sizeof(ElfW(Rela));
        for (std::size_t i = 0; i < count; ++i)
            inspectRelocation(module, dyn, dyn.rela[i], seen, total, resolved, angle, system, unknown);
    }
    if (dyn.jmprela) {
        const auto count = dyn.pltrelsz / sizeof(ElfW(Rela));
        for (std::size_t i = 0; i < count; ++i)
            inspectRelocation(module, dyn, dyn.jmprela[i], seen, total, resolved, angle, system, unknown);
    }
    log::info("FALKANA_GOT SUMMARY cocos_gles_slots={} resolved={} angle={} system_gles={} other_owner={} unresolved={}",
              total, resolved, angle, system, unknown, total - resolved);
    log::info("FALKANA_GOT audit_complete dispatch_ready={} ; owner counts cover function relocations found in loaded Cocos ELF tables", gAngleGlesDispatchReady.load() ? "yes" : "no");
}


bool rollbackGlesRelocationPatches(const char* reason);

void rollbackAngleEglHooks() {
    auto* mod = Mod::get();
    if (mod) {
        for (auto* hook : gAngleEglHooks) (void)mod->disownHook(hook);
    }
    gAngleEglHooks.clear();
    const bool glesRestored = rollbackGlesRelocationPatches("ANGLE_EGL_HANDOFF_ROLLBACK");
    const bool eglRestored = rollbackCocosEglRelocations("ANGLE_EGL_HANDOFF_ROLLBACK");
    gAngleHandoffEnabled.store(false);
    log::warn("FALKANA_ANGLE_HANDOFF status=ROLLED_BACK reason=EGL_LIFECYCLE_NOT_REDIRECTED egl_patches_restored={} gles_patches_restored={}",
              eglRestored ? "yes" : "no", glesRestored ? "yes" : "no");
}

struct MemoryMapInfo {
    std::uintptr_t begin = 0;
    std::uintptr_t end = 0;
    char permissions[5] = "????";
    bool found = false;
};

MemoryMapInfo findMemoryMapForAddress(std::uintptr_t address) {
    MemoryMapInfo result{};
    FILE* maps = std::fopen("/proc/self/maps", "r");
    if (!maps) return result;
    char line[512]{};
    while (std::fgets(line, sizeof(line), maps)) {
        unsigned long long begin = 0, end = 0;
        char perms[5]{};
        if (std::sscanf(line, "%llx-%llx %4s", &begin, &end, perms) != 3) continue;
        if (address >= begin && address < end) {
            result.begin = static_cast<std::uintptr_t>(begin);
            result.end = static_cast<std::uintptr_t>(end);
            std::memcpy(result.permissions, perms, sizeof(result.permissions));
            result.found = true;
            break;
        }
    }
    std::fclose(maps);
    return result;
}

bool isCocosRelroAddress(const ModuleInfo& module, std::uintptr_t address) {
#if defined(PT_GNU_RELRO)
    for (ElfW(Half) i = 0; i < module.phnum; ++i) {
        const auto& header = module.phdr[i];
        if (header.p_type != PT_GNU_RELRO) continue;
        const auto begin = module.base + static_cast<std::uintptr_t>(header.p_vaddr);
        const auto end = begin + static_cast<std::uintptr_t>(header.p_memsz);
        if (address >= begin && address < end) return true;
    }
#endif
    return false;
}
bool rollbackGlesRelocationPatches(const char* reason) {
    const long rawPageSize = sysconf(_SC_PAGESIZE);
    const std::uintptr_t pageSize = rawPageSize > 0 ? static_cast<std::uintptr_t>(rawPageSize) : 4096u;
    struct PageState { std::uintptr_t page; int protection; };
    std::vector<PageState> pages;
    for (const auto& record : gGlesRelocationPatches) {
        const auto page = record.slot & ~(pageSize - 1u);
        if (std::any_of(pages.begin(), pages.end(), [page](const PageState& p) { return p.page == page; })) continue;
        const auto mapping = findMemoryMapForAddress(record.slot);
        if (!mapping.found || mapping.permissions[2] == 'x') return false;
        int protection = PROT_READ;
        if (mapping.permissions[1] == 'w') protection |= PROT_WRITE;
        pages.push_back({page, protection});
    }
    std::size_t opened = 0;
    for (const auto& page : pages) {
        if (mprotect(reinterpret_cast<void*>(page.page), pageSize, page.protection | PROT_WRITE) != 0) {
            for (std::size_t i = 0; i < opened; ++i)
                (void)mprotect(reinterpret_cast<void*>(pages[i].page), pageSize, pages[i].protection);
            log::error("FALKANA_ANGLE_GLES_PATCH_ROLLBACK open_failed errno={}", errno);
            return false;
        }
        ++opened;
    }
    for (const auto& record : gGlesRelocationPatches) {
        auto* slot = reinterpret_cast<std::uintptr_t*>(record.slot);
        __atomic_store_n(slot, record.oldTarget, __ATOMIC_RELEASE);
    }
    bool restored = true;
    for (const auto& page : pages)
        if (mprotect(reinterpret_cast<void*>(page.page), pageSize, page.protection) != 0) restored = false;
    if (restored) {
        const auto count = gGlesRelocationPatches.size();
        gGlesRelocationPatches.clear();
        gAngleGlesDispatchReady.store(false);
        log::warn("FALKANA_ANGLE_GLES_PATCH_ROLLBACK reason={} restored={} failed=0 retained_active=0", reason, count);
    } else {
        log::error("FALKANA_ANGLE_GLES_PATCH_ROLLBACK reason={} protection_restore_failed records_retained={}", reason, gGlesRelocationPatches.size());
    }
    return restored;
}


struct PendingGlesPatch {
    std::uintptr_t slot;
    std::uintptr_t oldTarget;
    std::uintptr_t newTarget;
    std::string name;
};

bool collectGlesPatch(const ModuleInfo& m, const DynamicInfo& d, const ElfW(Rela)& rel,
                      std::unordered_set<std::uintptr_t>& seen,
                      std::vector<PendingGlesPatch>& pending) {
    const auto type = ELF64_R_TYPE(rel.r_info);
    if (type != R_AARCH64_JUMP_SLOT && type != R_AARCH64_GLOB_DAT) return true;
    const auto symIndex = ELF64_R_SYM(rel.r_info);
    if (!inModule(m, reinterpret_cast<std::uintptr_t>(d.symtab + symIndex), sizeof(ElfW(Sym)))) return true;
    const auto nameOffset = d.symtab[symIndex].st_name;
    if (nameOffset >= d.strsz) return true;
    const char* name = d.strtab + nameOffset;
    if (!isGlesImport(name)) return true;
    const auto slot = m.base + static_cast<std::uintptr_t>(rel.r_offset);
    if (!inModule(m, slot, sizeof(std::uintptr_t)) || !seen.insert(slot).second) return true;

    void* target = dlsym(gAngleGlesHandle, name);
    if (!target && gAngle_eglGetProcAddress)
        target = reinterpret_cast<void*>(gAngle_eglGetProcAddress(name));
    Dl_info ownerInfo{};
    const char* owner = symbolOwner(target, ownerInfo);
    if (!target || !owner || !std::strstr(owner, "angle")) {
        log::error("FALKANA_ANGLE_GLES_PATCH missing_or_non_angle_symbol={} owner={}", name, owner);
        return false;
    }
    // Preserve ANGLE's real entry points and instrument only Cocos draw calls.
    // The wrappers forward arguments verbatim; all other GLES imports stay direct.
    if (std::strcmp(name, "glDrawArrays") == 0) {
        gAngleOriginalDrawArrays = reinterpret_cast<AngleDrawArraysFn>(target);
        target = reinterpret_cast<void*>(&traceCocosDrawArrays);
    } else if (std::strcmp(name, "glDrawElements") == 0) {
        gAngleOriginalDrawElements = reinterpret_cast<AngleDrawElementsFn>(target);
        target = reinterpret_cast<void*>(&traceCocosDrawElements);
    }
    std::uintptr_t oldTarget = 0;
    std::memcpy(&oldTarget, reinterpret_cast<const void*>(slot), sizeof(oldTarget));
    pending.push_back({slot, oldTarget, reinterpret_cast<std::uintptr_t>(target), name});
    return true;
}

bool patchCocosGlesRelocations() {
    if (gAngleGlesDispatchReady.load()) return true;
    ModuleInfo module{};
    dl_iterate_phdr(findCocosModule, &module);
    if (!module.found) {
        log::error("FALKANA_ANGLE_GLES_PATCH Cocos module unavailable");
        return false;
    }
    DynamicInfo dyn{};
    if (!readDynamic(module, dyn)) {
        log::error("FALKANA_ANGLE_GLES_PATCH dynamic relocation tables unavailable");
        return false;
    }
    std::unordered_set<std::uintptr_t> seen;
    std::vector<PendingGlesPatch> pending;
    bool valid = true;
    if (dyn.rela) {
        const auto count = dyn.relasz / sizeof(ElfW(Rela));
        for (std::size_t i = 0; i < count && valid; ++i)
            valid = collectGlesPatch(module, dyn, dyn.rela[i], seen, pending);
    }
    if (dyn.jmprela) {
        const auto count = dyn.pltrelsz / sizeof(ElfW(Rela));
        for (std::size_t i = 0; i < count && valid; ++i)
            valid = collectGlesPatch(module, dyn, dyn.jmprela[i], seen, pending);
    }
    if (!valid || pending.size() != 85) { log::error("FALKANA_ANGLE_GLES_PATCH preflight_failed slots={} expected=85", pending.size()); return false; }

    const long pageSizeRaw = sysconf(_SC_PAGESIZE);
    const std::uintptr_t pageSize = pageSizeRaw > 0 ? static_cast<std::uintptr_t>(pageSizeRaw) : 4096u;
    std::unordered_set<std::uintptr_t> inspectedPages;
    unsigned relroSlots = 0, readOnlySlots = 0, unmappedSlots = 0;
    for (const auto& item : pending) {
        const auto mapping = findMemoryMapForAddress(item.slot);
        const bool inRelro = isCocosRelroAddress(module, item.slot);
        if (inRelro) ++relroSlots;
        if (!mapping.found) ++unmappedSlots;
        else if (mapping.permissions[1] != 'w') ++readOnlySlots;
        const auto page = item.slot & ~(pageSize - 1u);
        if (inspectedPages.insert(page).second) {
            log::info("FALKANA_GLES_PAGE_DIAGNOSTIC page=0x{:x} map_found={} map_start=0x{:x} map_end=0x{:x} perms={} relro={} page_size={}",
                static_cast<unsigned long long>(page), mapping.found ? "yes" : "no",
                static_cast<unsigned long long>(mapping.begin),
                static_cast<unsigned long long>(mapping.end),
                mapping.found ? mapping.permissions : "????",
                inRelro ? "yes" : "no", static_cast<unsigned long long>(pageSize));
        }
    }
    log::info("FALKANA_GLES_MEMORY_PREFLIGHT slots={} unique_pages={} relro_slots={} read_only_slots={} unmapped_slots={} policy=NO_WRITE_UNLESS_ALL_SLOTS_WRITABLE",
        pending.size(), inspectedPages.size(), relroSlots, readOnlySlots, unmappedSlots);

    if (unmappedSlots != 0) {
        log::error("FALKANA_ANGLE_GLES_PATCH aborted_before_write reason=UNMAPPED_SLOT unmapped_slots={}", unmappedSlots);
        return false;
    }

    // RELRO GOT pages are made writable only for the bounded pointer-update
    // transaction. No page is ever granted execute permission, and each page's
    // exact original protection is restored before the route can be enabled.
    struct PageState { std::uintptr_t page; int originalProtection; };
    std::vector<PageState> pages;
    for (const auto& item : pending) {
        const auto page = item.slot & ~(pageSize - 1u);
        if (std::any_of(pages.begin(), pages.end(), [page](const PageState& p) { return p.page == page; })) continue;
        const auto mapping = findMemoryMapForAddress(item.slot);
        if (!mapping.found || mapping.permissions[2] == 'x') {
            log::error("FALKANA_ANGLE_GLES_PATCH aborted_before_write reason=UNSAFE_PAGE page=0x{:x} perms={}",
                static_cast<unsigned long long>(page), mapping.found ? mapping.permissions : "????");
            return false;
        }
        int protection = PROT_READ;
        if (mapping.permissions[1] == 'w') protection |= PROT_WRITE;
        if (mapping.permissions[2] == 'x') protection |= PROT_EXEC;
        pages.push_back({page, protection});
    }

    std::size_t writablePages = 0;
    for (const auto& page : pages) {
        if (mprotect(reinterpret_cast<void*>(page.page), pageSize, page.originalProtection | PROT_WRITE) != 0) {
            const int error = errno;
            for (std::size_t i = 0; i < writablePages; ++i)
                (void)mprotect(reinterpret_cast<void*>(pages[i].page), pageSize, pages[i].originalProtection);
            log::error("FALKANA_ANGLE_GLES_PATCH aborted_before_write reason=RELRO_MPROTECT_FAILED page=0x{:x} errno={}",
                static_cast<unsigned long long>(page.page), error);
            return false;
        }
        ++writablePages;
    }

    for (const auto& item : pending) {
        auto* slot = reinterpret_cast<std::uintptr_t*>(item.slot);
        __atomic_store_n(slot, item.newTarget, __ATOMIC_RELEASE);
    }

    bool protectionsRestored = true;
    for (const auto& page : pages) {
        if (mprotect(reinterpret_cast<void*>(page.page), pageSize, page.originalProtection) != 0) {
            protectionsRestored = false;
            log::error("FALKANA_ANGLE_GLES_PATCH restore_protection_failed page=0x{:x} errno={}",
                static_cast<unsigned long long>(page.page), errno);
        }
    }
    if (!protectionsRestored) {
        // Re-open all transaction pages, restore the original function pointers,
        // then make a final best-effort restoration of their original protections.
        bool rollbackWritable = true;
        for (const auto& page : pages)
            if (mprotect(reinterpret_cast<void*>(page.page), pageSize, page.originalProtection | PROT_WRITE) != 0)
                rollbackWritable = false;
        if (rollbackWritable) {
            for (const auto& item : pending) {
                auto* slot = reinterpret_cast<std::uintptr_t*>(item.slot);
                __atomic_store_n(slot, item.oldTarget, __ATOMIC_RELEASE);
            }
        }
        bool finalRestore = true;
        for (const auto& page : pages)
            if (mprotect(reinterpret_cast<void*>(page.page), pageSize, page.originalProtection) != 0)
                finalRestore = false;
        gGlesSystemFallbackSafe.store(rollbackWritable && finalRestore);
        log::error("FALKANA_ANGLE_GLES_PATCH transaction_aborted rollback_writable={} final_protection_restore={}",
            rollbackWritable ? "yes" : "no", finalRestore ? "yes" : "no");
        return false;
    }

    for (const auto& item : pending)
        gGlesRelocationPatches.push_back({item.slot, item.oldTarget, item.newTarget});
    log::info("FALKANA_ANGLE_GLES_PATCH status=PASS slots={} pages={} relro_pages_temporarily_writable={} final_permissions=RESTORED",
        pending.size(), pages.size(), pages.size());
    return true;
}


// Read-only inventory of Cocos EGL imports. This establishes which lifecycle
// calls can be selectively intercepted at the Cocos ELF boundary without
// touching Android HWUI/Skia EGL callers. No slots are modified here.
void auditCocosEglGot() {
    ModuleInfo module{};
    dl_iterate_phdr(findCocosModule, &module);
    if (!module.found) {
        log::warn("FALKANA_EGL_GOT libcocos2dcpp.so not found");
        return;
    }
    DynamicInfo dyn{};
    if (!readDynamic(module, dyn)) {
        log::warn("FALKANA_EGL_GOT dynamic relocation tables unavailable");
        return;
    }
    std::unordered_set<std::uintptr_t> seen;
    unsigned total = 0, resolved = 0, system = 0, angle = 0, unknown = 0;
    auto inspect = [&](const ElfW(Rela)& rel) {
        const auto type = ELF64_R_TYPE(rel.r_info);
        if (type != R_AARCH64_JUMP_SLOT && type != R_AARCH64_GLOB_DAT) return;
        const auto symIndex = ELF64_R_SYM(rel.r_info);
        if (!inModule(module, reinterpret_cast<std::uintptr_t>(dyn.symtab + symIndex), sizeof(ElfW(Sym)))) return;
        const auto nameOffset = dyn.symtab[symIndex].st_name;
        if (nameOffset >= dyn.strsz) return;
        const char* name = dyn.strtab + nameOffset;
        if (!name || std::strncmp(name, "egl", 3) != 0) return;
        const auto slot = module.base + static_cast<std::uintptr_t>(rel.r_offset);
        if (!inModule(module, slot, sizeof(std::uintptr_t)) || !seen.insert(slot).second) return;
        ++total;
        std::uintptr_t target = 0;
        std::memcpy(&target, reinterpret_cast<const void*>(slot), sizeof(target));
        Dl_info owner{};
        const bool hasOwner = target && dladdr(reinterpret_cast<void*>(target), &owner) != 0;
        const char* path = hasOwner && owner.dli_fname ? owner.dli_fname : "unresolved";
        if (hasOwner) {
            ++resolved;
            if (std::strstr(path, "libEGL_angle.so")) ++angle;
            else if (std::strstr(path, "libEGL.so")) ++system;
            else ++unknown;
        }
        log::info("FALKANA_EGL_GOT symbol={} owner={} slot=0x{:x}", name, path,
                  static_cast<unsigned long long>(slot));
    };
    if (dyn.rela) for (std::size_t i = 0; i < dyn.relasz / sizeof(ElfW(Rela)); ++i) inspect(dyn.rela[i]);
    if (dyn.jmprela) for (std::size_t i = 0; i < dyn.pltrelsz / sizeof(ElfW(Rela)); ++i) inspect(dyn.jmprela[i]);
    log::info("FALKANA_EGL_GOT SUMMARY cocos_egl_slots={} resolved={} system_egl={} angle_egl={} other_owner={} unresolved={} policy=READ_ONLY",
              total, resolved, system, angle, unknown, total - resolved);
}


void inspectCurrentContext() {
    auto getDisplay = reinterpret_cast<GetCurrentDisplay>(dlsym(RTLD_DEFAULT, "eglGetCurrentDisplay"));
    auto getContext = reinterpret_cast<GetCurrentContext>(dlsym(RTLD_DEFAULT, "eglGetCurrentContext"));
    auto getSurface = reinterpret_cast<GetCurrentSurface>(dlsym(RTLD_DEFAULT, "eglGetCurrentSurface"));
    auto queryApi = reinterpret_cast<QueryApi>(dlsym(RTLD_DEFAULT, "eglQueryAPI"));
    auto queryString = reinterpret_cast<QueryString>(dlsym(RTLD_DEFAULT, "eglQueryString"));
    auto getString = gAngleHandoffEnabled.load() ? reinterpret_cast<GetString>(gAngleGlGetString) : reinterpret_cast<GetString>(dlsym(RTLD_DEFAULT, "glGetString"));
    auto getProc = reinterpret_cast<GetProcAddress>(dlsym(RTLD_DEFAULT, "eglGetProcAddress"));
    if (!getDisplay || !getContext || !getSurface || !queryString || !getString) {
        log::warn("FALKANA_PROBE passive EGL/GL query exports unavailable");
        return;
    }

    const auto display = getDisplay();
    const auto context = getContext();
    const auto drawSurface = getSurface(FALKANA_EGL_DRAW);
    const auto clientApi = queryApi ? queryApi() : 0;
    const auto threadId = static_cast<long long>(syscall(SYS_gettid));
    const auto threadName = currentThreadName();
    const bool glThreadNameCandidate = isGlSurfaceViewThreadName(threadName);
    log::info("FALKANA_GLTHREAD tid={} name={} glsurfaceview_name_candidate={} display={} context={} draw_surface={} client_api=0x{:x}",
              threadId, threadName, glThreadNameCandidate ? "yes" : "no",
              display, context, drawSurface, clientApi);
    if (!display || !context) {
        log::warn("FALKANA_PROBE no current EGL context on Cocos render thread");
        return;
    }

    const auto eglVendor = queryString(display, FALKANA_EGL_VENDOR);
    const auto eglVersion = queryString(display, FALKANA_EGL_VERSION);
    const auto glVendor = reinterpret_cast<const char*>(getString(FALKANA_GL_VENDOR));
    const auto glRenderer = reinterpret_cast<const char*>(getString(FALKANA_GL_RENDERER));
    const auto glVersion = reinterpret_cast<const char*>(getString(FALKANA_GL_VERSION));
    log::info("FALKANA_PROBE EGL_vendor={} EGL_version={}", eglVendor ? eglVendor : "unknown",
              eglVersion ? eglVersion : "unknown");
    log::info("FALKANA_PROBE GL_vendor={} renderer={} version={}", glVendor ? glVendor : "unknown",
              glRenderer ? glRenderer : "unknown", glVersion ? glVersion : "unknown");

    // Compare passive loader lookup with EGL proc lookup; neither pointer is called or patched.
    const char* probeNames[] = {"glDrawElements", "glDrawArrays", "glBindTexture", "glUseProgram"};
    for (const char* name : probeNames) {
        void* direct = gAngleHandoffEnabled.load() ? dlsym(gAngleGlesHandle, name) : dlsym(RTLD_DEFAULT, name);
        void* viaEgl = getProc ? getProc(name) : nullptr;
        Dl_info directInfo{}, eglInfo{};
        const char* directOwner = symbolOwner(direct, directInfo);
        const char* eglOwner = symbolOwner(viaEgl, eglInfo);
        log::info("FALKANA_PROC symbol={} dlsym_owner={} egl_proc_owner={} same_address={}",
                  name, directOwner, eglOwner,
                  direct && viaEgl && direct == viaEgl ? "yes" : "no");
    }
}

void auditLoadedAngleLibraries() {
#if defined(RTLD_NOLOAD)
    struct LibraryProbe {
        const char* name;
        const char* symbols[4];
    };
    static const LibraryProbe probes[] = {
        {"libEGL_angle.so", {"eglGetDisplay", "eglInitialize", "eglCreateContext", "eglMakeCurrent"}},
        {"libGLESv2_angle.so", {"glGetString", "glDrawElements", "glDrawArrays", nullptr}},
        {"libGLESv1_CM_angle.so", {"glGetString", "glDrawArrays", nullptr, nullptr}},
        {"libfeature_support_angle.so", {nullptr, nullptr, nullptr, nullptr}}
    };

    for (const auto& probe : probes) {
        // RTLD_NOLOAD is deliberately used: this checks an existing mapping only.
        // It must not load ANGLE or run its constructors as part of this diagnostic.
        void* handle = dlopen(probe.name, RTLD_NOW | RTLD_NOLOAD);
        if (!handle) {
            log::info("FALKANA_ANGLE_LIBRARY name={} loaded=no mode=RTLD_NOLOAD_ONLY", probe.name);
            continue;
        }

        log::info("FALKANA_ANGLE_LIBRARY name={} loaded=yes mode=RTLD_NOLOAD_ONLY", probe.name);

        for (const char* symbol : probe.symbols) {
            if (!symbol) continue;
            void* address = dlsym(handle, symbol);
            Dl_info symbolInfo{};
            const char* owner = symbolOwner(address, symbolInfo);
            log::info("FALKANA_ANGLE_SYMBOL library={} symbol={} available={} owner={}",
                      probe.name, symbol, address ? "yes" : "no", owner);
        }
        dlclose(handle);
    }
#else
    log::warn("FALKANA_ANGLE_LIBRARY RTLD_NOLOAD is unavailable on this platform; no load attempt was made");
#endif
}

void falkanaNativeOnPause(void* env, void* thiz) {
    auto* director = cocos2d::CCDirector::sharedDirector();
    if (!env || !thiz || !director) {
        static std::atomic<unsigned> skipped{0};
        const unsigned count = skipped.fetch_add(1) + 1;
        log::warn("FALKANA_PAUSE_GUARD action=SKIP_NATIVE_PAUSE reason={} env={} receiver={} director={} count={}",
                  !env ? "JNI_ENV_NULL" : (!thiz ? "JNI_RECEIVER_NULL" : "COCOS_DIRECTOR_NULL"),
                  env, thiz, static_cast<void*>(director), count);
        return;
    }
    if (gOriginalNativeOnPause) gOriginalNativeOnPause(env, thiz);
}

void installPauseSafetyGuard() {
#if defined(GEODE_IS_ANDROID)
    constexpr const char* symbol = "Java_org_cocos2dx_lib_Cocos2dxRenderer_nativeOnPause";
    void* target = dlsym(RTLD_DEFAULT, symbol);
    if (!target) {
        log::warn("FALKANA_PAUSE_GUARD status=SKIPPED reason=JNI_SYMBOL_NOT_FOUND symbol={}", symbol);
        return;
    }
    Dl_info info{};
    const char* owner = symbolOwner(target, info);
    if (!owner || !std::strstr(owner, "libcocos2dcpp.so")) {
        log::warn("FALKANA_PAUSE_GUARD status=SKIPPED reason=UNEXPECTED_SYMBOL_OWNER owner={}", owner ? owner : "unknown");
        return;
    }
    tulip::hook::WrapperMetadata metadata{
        .m_convention = geode::hook::createConvention(tulip::hook::TulipConvention::Default),
        .m_abstract = tulip::hook::AbstractFunction::from<void(void*, void*)>()
    };
    auto wrapped = geode::hook::createWrapper(target, metadata);
    if (wrapped.isErr()) {
        log::error("FALKANA_PAUSE_GUARD status=FAILED reason=ORIGINAL_WRAPPER_FAILED error={}", wrapped.unwrapErr());
        return;
    }
    gOriginalNativeOnPause = reinterpret_cast<NativePauseFn>(wrapped.unwrap());
    auto hook = Mod::get()->hook(target, &falkanaNativeOnPause,
                                 "Falkana Cocos nativeOnPause null guard",
                                 tulip::hook::TulipConvention::Default);
    if (hook.isErr()) {
        gOriginalNativeOnPause = nullptr;
        log::error("FALKANA_PAUSE_GUARD status=FAILED reason=HOOK_INSTALL_FAILED error={}", hook.unwrapErr());
        return;
    }
    gPauseLifecycleHooks.push_back(hook.unwrap());
    log::info("FALKANA_PAUSE_GUARD status=INSTALLED owner={} policy=SKIP_ONLY_IF_JNI_OR_COCOS_DIRECTOR_NULL", owner);
#endif
}

void installTouchSafetyGuard() {
#if defined(GEODE_IS_ANDROID)
    // Geode's Android JNI touch path dispatches through
    // CCDirector::sharedDirector()->getOpenGLView() without null checks.
    // Stop only touch events while that Cocos target is unavailable.
    gTouchSafetyListener = geode::AndroidRichInputEvent().listen(
        [](std::int64_t timestamp, int deviceId, int eventSource, geode::AndroidRichInput input) -> bool {
            const auto* touch = std::get_if<geode::AndroidTouchInput>(&input);
            if (!touch) return false;

            auto* director = cocos2d::CCDirector::sharedDirector();
            auto* view = director ? director->getOpenGLView() : nullptr;
            if (director && view) return false;

            static std::atomic<unsigned> suppressed{0};
            const unsigned event = suppressed.fetch_add(1) + 1;
            if (event <= 16) {
                log::warn(
                    "FALKANA_TOUCH_GUARD action=SUPPRESS reason={} event={} timestamp={} device_id={} source={} touch_type={} touch_count={} director={} view={}",
                    director ? "OPENGL_VIEW_NULL" : "DIRECTOR_NULL",
                    event, timestamp, deviceId, eventSource,
                    static_cast<int>(touch->type()), touch->touches().size(),
                    static_cast<void*>(director), static_cast<void*>(view)
                );
            }
            return true; // ListenerResult::Stop: prevent Geode's unsafe Cocos dereference.
        },
        1000000
    );
    log::info("FALKANA_TOUCH_GUARD status=INSTALLED priority=1000000 policy=DROP_TOUCH_ONLY_WHEN_DIRECTOR_OR_OPENGL_VIEW_NULL");
#endif
}

}

class $modify(FalkanaProbeDirector, CCDirector) {
    void drawScene() {
        static std::atomic<bool> reported{false};        if (!reported.exchange(true)) {
            // Geode mods load after Android/Cocos has usually created its first EGL
            // context. Missing ANGLE swaps on the first draw is not a failure:
            // keep hooks alive so a later Activity/Surface recreation can be routed.
            if (gAngleHandoffEnabled.load() && !gAngleGlesDispatchReady.load()) {
                log::info("FALKANA_ANGLE_HANDOFF status=ARMED_WAITING_FOR_EGL_RECREATE reason=GEODE_LOADED_AFTER_INITIAL_CONTEXT");
            }
            const auto loaded = modLoadedNs.load();
            const auto now = nowNs();
            const auto drawTid = static_cast<long long>(syscall(SYS_gettid));
            const auto drawThreadName = currentThreadName();
            log::info("FALKANA_PROBE FIRST_COCOS_DRAW monotonic_ns={} geode_to_first_draw_ms={:.3f}",
                      now, loaded && now >= loaded ? double(now - loaded) / 1e6 : -1.0);
            log::info("FALKANA_THREAD first_cocos_draw tid={} name={} glsurfaceview_name_candidate={}",
                      drawTid, drawThreadName,
                      isGlSurfaceViewThreadName(drawThreadName) ? "yes" : "no");
            auditCocosGlesGot();
            auditCocosEglGot();
            inspectCurrentContext();

            // Correlate the early GLSurfaceView thread capture with the actual
            // Cocos draw callback and its current EGL context/surface. A matching
            // thread name alone is never enough to authorize future routing.
            const auto firstDrawTid = drawTid;
            gFirstCocosDrawTid.store(firstDrawTid);
            auto getCurrentContext = reinterpret_cast<GetCurrentContext>(dlsym(RTLD_DEFAULT, "eglGetCurrentContext"));
            auto getCurrentSurface = reinterpret_cast<GetCurrentSurface>(dlsym(RTLD_DEFAULT, "eglGetCurrentSurface"));
            const bool angleContextRouted = isAngleGameThread() && gAngle_eglGetCurrentContext && gAngle_eglGetCurrentSurface;
            const auto currentContext = angleContextRouted ? gAngle_eglGetCurrentContext() :
                (getCurrentContext ? getCurrentContext() : EGL_NO_CONTEXT);
            const auto currentDrawSurface = angleContextRouted ? gAngle_eglGetCurrentSurface(FALKANA_EGL_DRAW) :
                (getCurrentSurface ? getCurrentSurface(FALKANA_EGL_DRAW) : EGL_NO_SURFACE);
            auto getCurrentDisplay = reinterpret_cast<GetCurrentDisplay>(dlsym(RTLD_DEFAULT, "eglGetCurrentDisplay"));
            const auto currentDisplay = angleContextRouted ? gAngle_eglGetCurrentDisplay() :
                (getCurrentDisplay ? getCurrentDisplay() : EGL_NO_DISPLAY);

            // Cocos draw executes on the thread issuing game draws, with the
            // game's EGL context and surface current. This is stronger than a
            // thread-name guess and lets us capture identity after Geode loads.
            if (currentDisplay != EGL_NO_DISPLAY &&
                currentContext != EGL_NO_CONTEXT &&
                currentDrawSurface != EGL_NO_SURFACE) {
                long long expectedTid = 0;
                const bool lockedHere = gGlThreadTid.compare_exchange_strong(expectedTid, drawTid);
                const bool sameLockedTid = lockedHere || expectedTid == drawTid;
                long long firstExpectedTid = 0;
                (void)gFirstGlThreadTid.compare_exchange_strong(firstExpectedTid, drawTid);
                if (sameLockedTid) {
                    gCocosCurrentDisplay.store(reinterpret_cast<std::uintptr_t>(currentDisplay));
                    gCocosCurrentContext.store(reinterpret_cast<std::uintptr_t>(currentContext));
                    gCocosCurrentSurface.store(reinterpret_cast<std::uintptr_t>(currentDrawSurface));
                    log::info("FALKANA_GLTHREAD_LOCK source=CDirector::drawScene tid={} display={} context={} surface={} policy=WAIT_FOR_NEXT_EGL_LIFECYCLE",
                        drawTid, static_cast<void*>(currentDisplay),
                        static_cast<void*>(currentContext), static_cast<void*>(currentDrawSurface));
                } else {
                    log::error("FALKANA_GLTHREAD_LOCK status=CONFLICT draw_tid={} locked_tid={} routing_disabled=yes",
                        drawTid, expectedTid);
                }
            } else {
                log::warn("FALKANA_GLTHREAD_LOCK status=NO_CURRENT_GAME_EGL_CONTEXT tid={} display={} context={} surface={}",
                    drawTid, static_cast<void*>(currentDisplay),
                    static_cast<void*>(currentContext), static_cast<void*>(currentDrawSurface));
            }
            const auto earlyTid = gFirstGlThreadTid.load();
            const auto lockedTid = gGlThreadTid.load();
            const auto trackedContext = reinterpret_cast<EGLContext>(gCocosCurrentContext.load());
            const auto trackedSurface = reinterpret_cast<EGLSurface>(gCocosCurrentSurface.load());
            const bool earlyTidMatch = earlyTid != 0 && earlyTid == firstDrawTid;
            const bool lockedTidMatch = lockedTid != 0 && lockedTid == firstDrawTid;
            const bool contextMatch = currentContext != EGL_NO_CONTEXT &&
                trackedContext != EGL_NO_CONTEXT && currentContext == trackedContext;
            const bool surfaceMatch = currentDrawSurface != EGL_NO_SURFACE &&
                trackedSurface != EGL_NO_SURFACE && currentDrawSurface == trackedSurface;
            const bool correlationValidated = earlyTidMatch && lockedTidMatch && contextMatch && surfaceMatch;
            gCocosThreadCorrelationValidated.store(correlationValidated);
            log::info("FALKANA_GLTHREAD_CORRELATION status={} early_tid={} locked_tid={} first_draw_tid={} early_tid_match={} locked_tid_match={} context_match={} surface_match={} current_context={} tracked_context={} current_surface={} tracked_surface={} routing_authorized={}",
                correlationValidated ? "VALIDATED" : "INCOMPLETE",
                earlyTid, lockedTid, firstDrawTid,
                earlyTidMatch ? "yes" : "no", lockedTidMatch ? "yes" : "no",
                contextMatch ? "yes" : "no", surfaceMatch ? "yes" : "no",
                static_cast<void*>(currentContext), static_cast<void*>(trackedContext),
                static_cast<void*>(currentDrawSurface), static_cast<void*>(trackedSurface),
                gAngleGameThreadRouting.load() ? "yes" : "no");
            struct utsname systemInfo{};
            const bool unameOk = uname(&systemInfo) == 0;
            // Single-run report: aggregate host EGL, native window, Cocos dispatch, and ANGLE probe evidence.
            log::info("FALKANA_REPORT_BEGIN schema=1 report=CONSOLIDATED_GRAPHICS_RUNTIME");
            log::info("FALKANA_REPORT_DEVICE machine={} sysname={} release={} version={} cpu_cores={} page_size={}",
                unameOk ? systemInfo.machine : "unknown", unameOk ? systemInfo.sysname : "unknown",
                unameOk ? systemInfo.release : "unknown", unameOk ? systemInfo.version : "unknown",
                sysconf(_SC_NPROCESSORS_ONLN), sysconf(_SC_PAGESIZE));
            log::info("FALKANA_REPORT_WINDOW_SUMMARY total_create_events={} glthread_events={} gl_native_window={} gl_egl_surface={} gl_egl_display={} context_at_create={} native_size={}x{} native_format={} egl_surface_size={}x{} config_rgba={}/{}/{}/{} depth={} stencil={}",
                gWindowSurfaceObservationCount.load(), gGlThreadWindowCount.load(),
                reinterpret_cast<void*>(gLastGlWindow.load()), reinterpret_cast<void*>(gLastGlSurface.load()),
                reinterpret_cast<void*>(gLastGlDisplay.load()), reinterpret_cast<void*>(gLastGlContext.load()),
                gLastNativeWidth.load(), gLastNativeHeight.load(), gLastNativeFormat.load(),
                gLastSurfaceWidth.load(), gLastSurfaceHeight.load(),
                gLastRed.load(), gLastGreen.load(), gLastBlue.load(), gLastAlpha.load(),
                gLastDepth.load(), gLastStencil.load());
            log::info("FALKANA_REPORT_ANGLE_WINDOW surface_events={} native_window={} surface={} display={} config={} visual_id={} config_id={} native_format_before={} native_format_after={}",
                gAngleWindowSurfaceCount.load(), reinterpret_cast<void*>(gAngleNativeWindow.load()),
                reinterpret_cast<void*>(gLastGlSurface.load()), reinterpret_cast<void*>(gLastGlDisplay.load()),
                reinterpret_cast<void*>(gAngleWindowConfig.load()), gAngleNativeVisual.load(),
                gAngleConfigId.load(), gAngleNativeFormatBefore.load(), gAngleNativeFormatAfter.load());
            log::info("FALKANA_REPORT_THREAD_CORRELATION validated={} early_tid={} first_cocos_draw_tid={} routing_tid={} policy=GLTHREAD_ONLY_ANGLE_OTHER_THREADS_SYSTEM",
                gCocosThreadCorrelationValidated.load() ? "yes" : "no",
                gFirstGlThreadTid.load(), gFirstCocosDrawTid.load(), gGlThreadTid.load());
            const char* handoffStatus = gAngleGlesDispatchReady.load() ? "ANGLE_GLES_DISPATCH_READY" :
                (gAngleGameThreadRouting.load() ? "ANGLE_EGL_ROUTED_GLES_PENDING" :
                 (gAngleHandoffEnabled.load() ? "ROUTER_ARMED_NO_GAME_CALLS" : "NOT_ARMED"));
            log::info("FALKANA_REPORT_HANDOFF status={} thread_identity_validated={} egl_router_hooks={} game_thread_routed={} cocos_gles_patch={}",
                handoffStatus, gCocosThreadCorrelationValidated.load() ? "yes" : "no",
                gAngleHandoffEnabled.load() ? "installed" : "missing",
                gAngleGameThreadRouting.load() ? "ANGLE" : "SYSTEM",
                gAngleGlesDispatchReady.load() ? "APPLIED" : "NOT_APPLIED");
            log::info("FALKANA_REPORT_END status=COMPLETE scope=THREAD_SELECTIVE_ANGLE_EGL_ROUTER_PLUS_PRIVATE_VULKAN_PROBE");
            log::info("FALKANA_ANGLE_FEASIBILITY first_cocos_draw_context_observed={} glthread_identity={} selective_egl_routing={} renderthread_policy=SYSTEM_EGL",
                currentContext != EGL_NO_CONTEXT && currentDrawSurface != EGL_NO_SURFACE ? "yes" : "no",
                gCocosThreadCorrelationValidated.load() ? "VALIDATED" : "INCOMPLETE",
                gAngleGameThreadRouting.load() ? "ANGLE" : "WAITING_FOR_EGL_RECREATE");
            log::info("FALKANA_ANGLE_HANDOFF_STATE hooks_enabled={} game_thread_routed={} egl_getdisplay_calls={} egl_makecurrent_calls={} egl_swap_calls={} gles_dispatch_ready={}",
                      gAngleHandoffEnabled.load() ? "yes" : "no", gAngleGameThreadRouting.load() ? "yes" : "no",
                      gAngleEglGetDisplayCalls.load(), gAngleEglMakeCurrentCalls.load(), gAngleEglSwapCalls.load(),
                      gAngleGlesDispatchReady.load() ? "yes" : "no");
            auditLoadedAngleLibraries();
        }
        CCDirector::drawScene();

        // Capture GL state after Cocos has completed its scene draw, on the
        // actual drawScene caller thread. This avoids interpreting swap-time
        // state as proof of what the scene renderer submitted.
        static std::atomic<unsigned> postSceneProbeFrames{0};
        const unsigned postSceneFrame = postSceneProbeFrames.fetch_add(1) + 1;
        if (postSceneFrame <= 5 && gAngleGlesDispatchReady.load() && gAngleGlesHandle) {
            using GetIntegervFn = void (*)(unsigned int, int*);
            using GetFloatvFn = void (*)(unsigned int, float*);
            using IsEnabledFn = unsigned char (*)(unsigned int);
            using GetErrorFn = unsigned int (GL_APIENTRY *)();
            using ReadPixelsFn = void (GL_APIENTRY *)(int, int, int, int, unsigned int, unsigned int, void*);
            auto getInt = reinterpret_cast<GetIntegervFn>(dlsym(gAngleGlesHandle, "glGetIntegerv"));
            auto getFloat = reinterpret_cast<GetFloatvFn>(dlsym(gAngleGlesHandle, "glGetFloatv"));
            auto isEnabled = reinterpret_cast<IsEnabledFn>(dlsym(gAngleGlesHandle, "glIsEnabled"));
            auto getError = reinterpret_cast<GetErrorFn>(dlsym(gAngleGlesHandle, "glGetError"));
            auto readPixels = reinterpret_cast<ReadPixelsFn>(dlsym(gAngleGlesHandle, ("gl" "Read" "Pixels")));
            if (getInt && getFloat && isEnabled) {
                int program = -1, framebuffer = -1, arrayBuffer = -1, elementBuffer = -1;
                int viewport[4]{}, activeTexture = -1, texture2d = -1;
                float clearColor[4]{};
                getInt(0x8B8Du, &program);       // GL_CURRENT_PROGRAM
                getInt(0x8CA6u, &framebuffer);   // GL_FRAMEBUFFER_BINDING
                getInt(0x8894u, &arrayBuffer);   // GL_ARRAY_BUFFER_BINDING
                getInt(0x8895u, &elementBuffer); // GL_ELEMENT_ARRAY_BUFFER_BINDING
                getInt(0x0BA2u, viewport);       // GL_VIEWPORT
                getInt(0x84E0u, &activeTexture); // GL_ACTIVE_TEXTURE
                getInt(0x8069u, &texture2d);     // GL_TEXTURE_BINDING_2D
                getFloat(0x0C22u, clearColor);   // GL_COLOR_CLEAR_VALUE
                const auto tid = static_cast<long long>(syscall(SYS_gettid));
                log::info("FALKANA_POST_SCENE_GL_STATE frame={} tid={} thread={} context={} surface={} program={} framebuffer={} array_buffer={} element_buffer={} viewport={},{},{},{} active_texture=0x{:x} texture_2d={} blend={} scissor_test={} clear_color={},{},{},{}",
                    postSceneFrame, tid, currentThreadName(),
                    reinterpret_cast<void*>(gCocosCurrentContext.load()),
                    reinterpret_cast<void*>(gCocosCurrentSurface.load()),
                    program, framebuffer, arrayBuffer, elementBuffer,
                    viewport[0], viewport[1], viewport[2], viewport[3],
                    activeTexture, texture2d,
                    isEnabled(0x0BE2u) ? "yes" : "no",
                    isEnabled(0x0C11u) ? "yes" : "no",
                    clearColor[0], clearColor[1], clearColor[2], clearColor[3]);

                // Sample the framebuffer Cocos actually left bound after drawing.
                // This is read-only, runs on the drawScene/GL thread, and avoids
                // glFinish or framebuffer rebinding to keep the probe low-impact.
                if (readPixels && getError && viewport[2] > 0 && viewport[3] > 0) {
                    const int xs[3] = {
                        viewport[0] + viewport[2] / 4,
                        viewport[0] + viewport[2] / 2,
                        viewport[0] + (viewport[2] * 3) / 4
                    };
                    const int ys[3] = {
                        viewport[1] + viewport[3] / 4,
                        viewport[1] + viewport[3] / 2,
                        viewport[1] + (viewport[3] * 3) / 4
                    };
                    const unsigned int errorBefore = getError();
                    unsigned nonBlack = 0;
                    std::uint64_t pixelHash = 1469598103934665603ull;
                    for (int sample = 0; sample < 3; ++sample) {
                        GLubyte pixel[4]{};
                        readPixels(xs[sample], ys[sample], 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
                        if (pixel[0] || pixel[1] || pixel[2]) ++nonBlack;
                        for (const GLubyte channel : pixel) {
                            pixelHash ^= channel;
                            pixelHash *= 1099511628211ull;
                        }
                        log::info("FALKANA_POST_SCENE_PIXEL frame={} sample={} xy={},{} rgba={},{},{},{}",
                            postSceneFrame, sample, xs[sample], ys[sample],
                            pixel[0], pixel[1], pixel[2], pixel[3]);
                    }
                    const unsigned int errorAfter = getError();
                    log::info("FALKANA_POST_SCENE_READBACK frame={} framebuffer={} viewport={},{},{},{} samples=3 non_black={} fnv64={:x} gl_error_before=0x{:x} gl_error_after=0x{:x} context={} surface={} method=BOUND_FBO_NO_FINISH_NO_REBIND",
                        postSceneFrame, framebuffer,
                        viewport[0], viewport[1], viewport[2], viewport[3],
                        nonBlack, pixelHash, errorBefore, errorAfter,
                        reinterpret_cast<void*>(gCocosCurrentContext.load()),
                        reinterpret_cast<void*>(gCocosCurrentSurface.load()));
                } else {
                    log::warn("FALKANA_POST_SCENE_READBACK frame={} status=SKIPPED read_pixels={} get_error={} viewport={}x{}",
                        postSceneFrame, readPixels ? "yes" : "no", getError ? "yes" : "no",
                        viewport[2], viewport[3]);
                }
            } else {
                log::warn("FALKANA_POST_SCENE_GL_STATE frame={} status=SKIPPED reason=ANGLE_QUERY_ENTRYPOINT_MISSING",
                    postSceneFrame);
            }
        }
    }
};

#if defined(GEODE_IS_ANDROID64)
namespace bv::render {
namespace { std::array<EGLImageKHR, 4> gArmAsrPreviousImages{}; }

void resetArmAsrFrameResources() {
    gArmAsrVulkanRuntime.invalidateFrameResources();
    gArmAsrPreviousImages = {};
}

bool dispatchArmAsrFrame(
    EGLImageKHR colorImage, EGLImageKHR depthImage,
    EGLImageKHR motionImage, EGLImageKHR outputImage,
    uint32_t renderWidth, uint32_t renderHeight,
    uint32_t displayWidth, uint32_t displayHeight, float frameTimeDeltaMs) {
    if (!gAngleVulkanDeviceBridge.ready() || !gArmAsrVulkanRuntime.ready() ||
        !gAngleVulkanDeviceBridge.canExportEglImages() ||
        colorImage == EGL_NO_IMAGE_KHR || depthImage == EGL_NO_IMAGE_KHR ||
        motionImage == EGL_NO_IMAGE_KHR || outputImage == EGL_NO_IMAGE_KHR ||
        renderWidth < 16 || renderHeight < 16 ||
        displayWidth < 16 || displayHeight < 16)
        return false;

    if (!gArmAsrVulkanRuntime.createEffectContext(
        renderWidth, renderHeight, displayWidth, displayHeight))
        return false;

    std::array<EGLImageKHR, 4> currentImages{{colorImage, depthImage, motionImage, outputImage}};
    if (gArmAsrPreviousImages[0] != EGL_NO_IMAGE_KHR && gArmAsrPreviousImages != currentImages)
        gArmAsrVulkanRuntime.invalidateFrameResources();
    gArmAsrPreviousImages = currentImages;

    auto makeDescription = [](arm::FfxmSurfaceFormat format, uint32_t width,
        uint32_t height, arm::FfxmResourceUsage usage) {
        arm::FfxmResourceDescription description{};
        description.type = arm::FFXM_RESOURCE_TYPE_TEXTURE2D;
        description.format = format;
        description.width = width;
        description.height = height;
        description.depth = 1;
        description.mipCount = 1;
        description.flags = arm::FFXM_RESOURCE_FLAGS_NONE;
        description.usage = usage;
        return description;
    };

    arm::FfxmResource color{}, depth{}, motion{}, output{};
    const auto readOnly = arm::FFXM_RESOURCE_USAGE_READ_ONLY;
    const auto colorDesc = makeDescription(arm::FFXM_SURFACE_FORMAT_R8G8B8A8_UNORM,
        renderWidth, renderHeight, readOnly);
    const auto depthDesc = makeDescription(arm::FFXM_SURFACE_FORMAT_R32_FLOAT,
        renderWidth, renderHeight, readOnly);
    const auto motionDesc = makeDescription(arm::FFXM_SURFACE_FORMAT_R16G16B16A16_FLOAT,
        renderWidth, renderHeight, readOnly);
    const auto outputDesc = makeDescription(arm::FFXM_SURFACE_FORMAT_R16G16B16A16_FLOAT,
        displayWidth, displayHeight, arm::FFXM_RESOURCE_USAGE_UAV);

    if (!gArmAsrVulkanRuntime.importEglImage(colorImage, colorDesc,
            arm::FFXM_RESOURCE_STATE_COMPUTE_READ, L"Geometry Dash scene color", color) ||
        !gArmAsrVulkanRuntime.importEglImage(depthImage, depthDesc,
            arm::FFXM_RESOURCE_STATE_COMPUTE_READ, L"2D orthographic depth plane", depth) ||
        !gArmAsrVulkanRuntime.importEglImage(motionImage, motionDesc,
            arm::FFXM_RESOURCE_STATE_COMPUTE_READ, L"Geometry Dash motion vectors", motion) ||
        !gArmAsrVulkanRuntime.importEglImage(outputImage, outputDesc,
            arm::FFXM_RESOURCE_STATE_UNORDERED_ACCESS, L"Arm ASR output", output)) {
        return false;
    }

    arm::FfxmFsr2DispatchDescription dispatch{};
    dispatch.color = color;
    dispatch.depth = depth;
    dispatch.motionVectors = motion;
    dispatch.output = output;
    dispatch.jitterOffset = {0.f, 0.f};
    // The GLES sidecar stores NDC displacement; convert it to render pixels.
    dispatch.motionVectorScale = {
        static_cast<float>(renderWidth) * 0.5f,
        -static_cast<float>(renderHeight) * 0.5f
    };
    dispatch.renderSize = {renderWidth, renderHeight};
    dispatch.enableSharpening = false;
    dispatch.sharpness = 0.f;
    dispatch.frameTimeDelta = std::clamp(frameTimeDeltaMs, 1.f, 100.f);
    dispatch.preExposure = 1.f;
    dispatch.reset = gArmAsrVulkanRuntime.historyNeedsReset();
    dispatch.cameraNear = 0.1f;
    dispatch.cameraFar = 1000.f;
    dispatch.cameraFovAngleVertical = 1.f;
    dispatch.viewSpaceToMetersFactor = 1.f;

    // The ANGLE EGLImage producer must finish before the borrowed Vulkan queue
    // consumes the images. dispatch() waits its Vulkan fence before GL samples output.
    glFinish();
    const auto result = gArmAsrVulkanRuntime.dispatch(dispatch);
    if (result == arm::FFXM_OK) {
        gArmAsrVulkanRuntime.markHistoryValid();
        return true;
    }
    log::warn("[Arm ASR] FFXM dispatch failed code={}; keep GLES fallback", static_cast<int>(result));
    return false;
}
} // namespace bv::render
#endif

$on_mod(Loaded) {
    installPauseSafetyGuard();
    installTouchSafetyGuard();
    modLoadedNs.store(nowNs());
    const bool angleEnabled = Mod::get()->getSettingValue<bool>("angle-vulkan-experimental");
    log::info("BETTERVISUALS_ANGLE startup enabled={} backend=VULKAN device=HARDWARE validation_layers=OFF policy=GLTHREAD_ONLY",
        angleEnabled ? "yes" : "no");
    if (!angleEnabled) {
        log::info("BETTERVISUALS_ANGLE status=DISABLED system_gles=UNCHANGED");
        return;
    }
    log::info("FALKANA_PROBE GEODE_MOD_LOADED monotonic_ns={}", modLoadedNs.load());
    log::info("FALKANA_THREAD_DIAGNOSTICS mode=PASSIVE egl_hooks=UNARMED egl_redirect=NONE dispatch=SYSTEM_ONLY policy=GLOBAL_INTERCEPT_SELECTIVE_CONTEXT_ROUTE");
    snapshotAtModLoad();
    stageAndLoadAngleRuntime();
    const bool eglHooksReady = installAngleEglHooks();
    log::info("FALKANA_EGL_ROUTER startup hooks={} policy=GLTHREAD_ONLY framework_and_renderthread=SYSTEM_EGL",
        eglHooksReady ? "armed" : "blocked");
    if (!eglHooksReady) gAngleHandoffEnabled.store(false);
#if defined(GEODE_IS_ANDROID64)
    std::thread([] { runAnglePrivateVulkanProbe(); }).detach();
#endif
    log::info("FALKANA_PROBE v1.0.3 thread-selective ANGLE EGL router; safe system EGL fallback retained");
}