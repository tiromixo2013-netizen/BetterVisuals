#include <Geode/Geode.hpp>
#include <Geode/utils/AndroidEvent.hpp>
#include <Geode/modify/CCDirector.hpp>
#include <Geode/loader/Mod.hpp>
#include <Geode/loader/Tulip.hpp>
#include <Geode/utils/file.hpp>
#include <EGL/egl.h>
#include <EGL/eglext.h>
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

using namespace geode::prelude;

namespace {
using EDisplay = void*;
using EContext = void*;
using EInt = int;
using EEnum = unsigned int;
using GetCurrentDisplay = EDisplay (*)();
using GetCurrentContext = EContext (*)();
using GetCurrentSurface = void* (*)(EInt);
using QueryApi = EEnum (*)();
using GetProcAddress = void* (*)(const char*);
using QueryString = const char* (*)(EDisplay, EInt);
using GetString = const unsigned char* (*)(EEnum);

// Lightweight Cocos draw-pipeline instrumentation. Original ANGLE entry
// points are called unchanged; counters observe calls routed through Cocos.
using GlDrawElementsFn = void (*)(unsigned int, int, unsigned int, const void*);
using GlDrawArraysFn = void (*)(unsigned int, int, int);
using GlClearFn = void (*)(unsigned int);
using GlUseProgramFn = void (*)(unsigned int);
using GlBindTextureFn = void (*)(unsigned int, unsigned int);
using GlCompileShaderFn = void (*)(unsigned int);
using GlLinkProgramFn = void (*)(unsigned int);
using GlTexImage2DFn = void (*)(unsigned int, int, int, int, int, int, unsigned int, unsigned int, const void*);
using GlCompressedTexImage2DFn = void (*)(unsigned int, int, unsigned int, int, int, int, int, const void*);
using GlGetShaderivFn = void (*)(unsigned int, unsigned int, int*);
using GlGetProgramivFn = void (*)(unsigned int, unsigned int, int*);
using GlGetShaderInfoLogFn = void (*)(unsigned int, int, int*, char*);
using GlGetProgramInfoLogFn = void (*)(unsigned int, int, int*, char*);
GlDrawElementsFn gAngleOriginalDrawElements = nullptr;
GlDrawArraysFn gAngleOriginalDrawArrays = nullptr;
GlClearFn gAngleOriginalClear = nullptr;
GlUseProgramFn gAngleOriginalUseProgram = nullptr;
GlBindTextureFn gAngleOriginalBindTexture = nullptr;
GlCompileShaderFn gAngleOriginalCompileShader = nullptr;
GlLinkProgramFn gAngleOriginalLinkProgram = nullptr;
GlTexImage2DFn gAngleOriginalTexImage2D = nullptr;
GlCompressedTexImage2DFn gAngleOriginalCompressedTexImage2D = nullptr;
GlGetShaderivFn gAngleGetShaderiv = nullptr;
GlGetProgramivFn gAngleGetProgramiv = nullptr;
GlGetShaderInfoLogFn gAngleGetShaderInfoLog = nullptr;
GlGetProgramInfoLogFn gAngleGetProgramInfoLog = nullptr;
std::atomic<std::uint64_t> gDiagDrawElements{0}, gDiagDrawArrays{0}, gDiagClear{0};
std::atomic<unsigned> gDiagDetailedDraws{0}, gDiagTextureUploads{0};
std::atomic<unsigned> gDiagShaderChecks{0}, gDiagProgramChecks{0};
std::atomic<unsigned> gDiagCurrentProgram{0};
std::atomic<std::uint64_t> gDiagUseProgram{0}, gDiagBindTexture{0};
std::atomic<std::uint64_t> gDiagCompileShader{0}, gDiagLinkProgram{0};

void falkanaGlDrawElements(unsigned int mode, int count, unsigned int type, const void* indices) {
    if (!gAngleOriginalDrawElements) return;
    gDiagDrawElements.fetch_add(1, std::memory_order_relaxed);
    const unsigned event = gDiagDetailedDraws.fetch_add(1) + 1;
    if (event <= 20) log::info("FALKANA_DRAW_DETAIL kind=Elements event={} mode=0x{:x} count={} index_type=0x{:x} indices={} program={}",
        event, mode, count, type, indices, gDiagCurrentProgram.load());
    gAngleOriginalDrawElements(mode, count, type, indices);
}
void falkanaGlDrawArrays(unsigned int mode, int first, int count) {
    if (!gAngleOriginalDrawArrays) return;
    gDiagDrawArrays.fetch_add(1, std::memory_order_relaxed);
    const unsigned event = gDiagDetailedDraws.fetch_add(1) + 1;
    if (event <= 20) log::info("FALKANA_DRAW_DETAIL kind=Arrays event={} mode=0x{:x} first={} count={} program={}",
        event, mode, first, count, gDiagCurrentProgram.load());
    gAngleOriginalDrawArrays(mode, first, count);
}
void falkanaGlClear(unsigned int mask) {
    if (gAngleOriginalClear) {
        gDiagClear.fetch_add(1, std::memory_order_relaxed);
        gAngleOriginalClear(mask);
    }
}
void falkanaGlUseProgram(unsigned int program) {
    if (gAngleOriginalUseProgram) {
        gDiagUseProgram.fetch_add(1, std::memory_order_relaxed);
        gDiagCurrentProgram.store(program, std::memory_order_relaxed);
        gAngleOriginalUseProgram(program);
    }
}
void falkanaGlBindTexture(unsigned int target, unsigned int texture) {
    if (gAngleOriginalBindTexture) {
        gDiagBindTexture.fetch_add(1, std::memory_order_relaxed);
        gAngleOriginalBindTexture(target, texture);
    }
}
void falkanaGlCompileShader(unsigned int shader) {
    if (!gAngleOriginalCompileShader) return;
    gDiagCompileShader.fetch_add(1, std::memory_order_relaxed);
    gAngleOriginalCompileShader(shader);
    if (gAngleGetShaderiv && gDiagShaderChecks.fetch_add(1) < 24) {
        int compiled = 0, logLength = 0;
        gAngleGetShaderiv(shader, 0x8B81, &compiled); // GL_COMPILE_STATUS
        gAngleGetShaderiv(shader, 0x8B84, &logLength); // GL_INFO_LOG_LENGTH
        if (!compiled) {
            char info[768]{};
            int written = 0;
            if (gAngleGetShaderInfoLog) gAngleGetShaderInfoLog(shader, 767, &written, info);
            log::error("FALKANA_SHADER_COMPILE status=FAIL shader={} info_log_length={} log={}",
                shader, logLength, info[0] ? info : "unavailable");
        } else {
            log::info("FALKANA_SHADER_COMPILE status=PASS shader={} info_log_length={}", shader, logLength);
        }
    }
}
void falkanaGlLinkProgram(unsigned int program) {
    if (!gAngleOriginalLinkProgram) return;
    gDiagLinkProgram.fetch_add(1, std::memory_order_relaxed);
    gAngleOriginalLinkProgram(program);
    if (gAngleGetProgramiv && gDiagProgramChecks.fetch_add(1) < 24) {
        int linked = 0, logLength = 0;
        gAngleGetProgramiv(program, 0x8B82, &linked); // GL_LINK_STATUS
        gAngleGetProgramiv(program, 0x8B84, &logLength); // GL_INFO_LOG_LENGTH
        if (!linked) {
            char info[768]{};
            int written = 0;
            if (gAngleGetProgramInfoLog) gAngleGetProgramInfoLog(program, 767, &written, info);
            log::error("FALKANA_PROGRAM_LINK status=FAIL program={} info_log_length={} log={}",
                program, logLength, info[0] ? info : "unavailable");
        } else {
            log::info("FALKANA_PROGRAM_LINK status=PASS program={} info_log_length={}", program, logLength);
        }
    }
}
void falkanaGlTexImage2D(unsigned int target, int level, int internalFormat,
                         int width, int height, int border, unsigned int format,
                         unsigned int type, const void* pixels) {
    if (!gAngleOriginalTexImage2D) return;
    const unsigned event = gDiagTextureUploads.fetch_add(1) + 1;
    if (event <= 24) log::info("FALKANA_TEXTURE_UPLOAD kind=TexImage2D event={} target=0x{:x} level={} internal=0x{:x} size={}x{} border={} format=0x{:x} type=0x{:x} data_present={}",
        event, target, level, internalFormat, width, height, border, format, type, pixels ? "yes" : "no");
    gAngleOriginalTexImage2D(target, level, internalFormat, width, height, border, format, type, pixels);
}
void falkanaGlCompressedTexImage2D(unsigned int target, int level, unsigned int internalFormat,
                                   int width, int height, int border, int imageSize, const void* data) {
    if (!gAngleOriginalCompressedTexImage2D) return;
    const unsigned event = gDiagTextureUploads.fetch_add(1) + 1;
    if (event <= 24) log::info("FALKANA_TEXTURE_UPLOAD kind=CompressedTexImage2D event={} target=0x{:x} level={} internal=0x{:x} size={}x{} border={} bytes={} data_present={}",
        event, target, level, internalFormat, width, height, border, imageSize, data ? "yes" : "no");
    gAngleOriginalCompressedTexImage2D(target, level, internalFormat, width, height, border, imageSize, data);
}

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

// Thread names are not a reliable identity for the game render thread.
// Classify EGL calls originating in the Geometry Dash Cocos module as game
// calls, so a renamed/recreated GL thread can never silently take system EGL.
bool isCocosModuleCaller(void* returnAddress) {
    Dl_info info{};
    return returnAddress && dladdr(returnAddress, &info) != 0 &&
        info.dli_fname && std::strstr(info.dli_fname, "libcocos2dcpp.so");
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
// Strict mode makes ANGLE failure visible on the Cocos GL thread instead of silently using system GLES.
std::atomic<bool> gAngleStrictMode{false};
std::atomic<bool> gAngleGameThreadRouting{false};
std::atomic<bool> gAngleGlesDispatchReady{false};
std::atomic<bool> gGlesSystemFallbackSafe{true};
std::atomic<unsigned> gAngleEglGetDisplayCalls{0};
std::atomic<unsigned> gAngleEglMakeCurrentCalls{0};
std::atomic<unsigned> gAngleEglSwapCalls{0};
std::atomic<unsigned> gAngleWindowSurfaceCalls{0};
struct GlesRelocationRecord { std::uintptr_t slot; std::uintptr_t oldTarget; std::uintptr_t newTarget; };
std::vector<GlesRelocationRecord> gGlesRelocationPatches;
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
std::atomic<int> gAngleLastWindowWidth{-1}, gAngleLastWindowHeight{-1}, gAngleLastWindowFormat{-1};
std::atomic<int> gAngleLastSurfaceWidth{-1}, gAngleLastSurfaceHeight{-1}, gAngleLastNativeVisual{-1};
std::atomic<int> gAngleLastConfigId{-1};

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
    int renderBuffer = -1, swapBehavior = -1;
    EGLint value = 0;
    EGLint renderBufferOk = EGL_FALSE, swapBehaviorOk = EGL_FALSE;
    if (surface != EGL_NO_SURFACE) {
        (void)eglQuerySurface(display, surface, EGL_WIDTH, &sw);
        (void)eglQuerySurface(display, surface, EGL_HEIGHT, &sh);
        renderBufferOk = eglQuerySurface(display, surface, EGL_RENDER_BUFFER, &renderBuffer);
        swapBehaviorOk = eglQuerySurface(display, surface, EGL_SWAP_BEHAVIOR, &swapBehavior);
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
    int nwQuery = -1, nhQuery = -1, formatQuery = -1;
    int minUndequeued = -1, queuesToComposer = -1, consumerBehind = -1;
    int consumerUsage = -1, defaultDataspace = -1, bufferAge = -1, transformHint = -1;
    int qWidth = -1, qHeight = -1, qFormat = -1, qMinUndequeued = -1;
    int qQueuesToComposer = -1, qConsumerBehind = -1, qConsumerUsage = -1;
    int qDefaultDataspace = -1, qBufferAge = -1, qTransformHint = -1;
    if (window) {
        auto* nativeWindow = reinterpret_cast<ANativeWindow*>(window);
        nw = ANativeWindow_getWidth(nativeWindow);
        nh = ANativeWindow_getHeight(nativeWindow);
        nf = ANativeWindow_getFormat(nativeWindow);
        // ANativeWindow_query is read-only. Query IDs follow the public NDK
        // native-window contract: width=0, height=1, format=2,
        // min-undequeued=3, queues-to-composer=4, consumer-behind=5,
        // consumer-usage=6, default-dataspace=7, buffer-age=8, transform-hint=11.
        qWidth = ANativeWindow_query(nativeWindow, 0, &nwQuery);
        qHeight = ANativeWindow_query(nativeWindow, 1, &nhQuery);
        qFormat = ANativeWindow_query(nativeWindow, 2, &formatQuery);
        qMinUndequeued = ANativeWindow_query(nativeWindow, 3, &minUndequeued);
        qQueuesToComposer = ANativeWindow_query(nativeWindow, 4, &queuesToComposer);
        qConsumerBehind = ANativeWindow_query(nativeWindow, 5, &consumerBehind);
        qConsumerUsage = ANativeWindow_query(nativeWindow, 6, &consumerUsage);
        qDefaultDataspace = ANativeWindow_query(nativeWindow, 7, &defaultDataspace);
        qBufferAge = ANativeWindow_query(nativeWindow, 8, &bufferAge);
        qTransformHint = ANativeWindow_query(nativeWindow, 11, &transformHint);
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
        gLastGlDisplay.store(reinterpret_cast<std::uintptr_t>(display));        gLastGlContext.store(reinterpret_cast<std::uintptr_t>(currentContext));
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
        log::info("FALKANA_EGL_WINDOW_CONFIG event={} rgba={}/{}/{}/{} depth={} stencil={} egl_vendor={} egl_version={} render_buffer={} render_buffer_query={} swap_behavior={} swap_behavior_query={}",
            count, red, green, blue, alpha, depth, stencil,
            eglVendor ? eglVendor : "unknown", eglVersion ? eglVersion : "unknown",
            renderBuffer, renderBufferOk == EGL_TRUE ? "ok" : "fail",
            swapBehavior, swapBehaviorOk == EGL_TRUE ? "ok" : "fail");
        if (window) {
            log::info("FALKANA_NATIVE_WINDOW_QUEUE event={} direct={}x{} format={} query_status={}/{}/{} query_values={}x{} format={} min_undequeued={} queues_to_composer={} consumer_running_behind={} consumer_usage=0x{:x} default_dataspace={} buffer_age={} transform_hint={} query_results={}/{}/{}/{}/{}/{}/{}/{}/{}/{}",
                count, nw, nh, nf, qWidth, qHeight, qFormat, nwQuery, nhQuery, formatQuery,
                minUndequeued, queuesToComposer, consumerBehind,
                static_cast<unsigned>(consumerUsage), defaultDataspace, bufferAge, transformHint,
                qMinUndequeued, qQueuesToComposer, qConsumerBehind, qConsumerUsage,
                qDefaultDataspace, qBufferAge, qTransformHint,
                qWidth, qHeight, qFormat);
        }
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

EGLBoolean EGLAPIENTRY observeEglSwapBuffers(EGLDisplay display, EGLSurface surface) {
    auto original = gOriginalSwapBuffers;
    if (!original) return EGL_FALSE;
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
[[maybe_unused]] void runAnglePrivateVulkanProbe();
bool installAngleEglHooks();
#define FALKANA_DECLARE_EGL(name) decltype(&::name) gAngle_##name = nullptr; decltype(&::name) gSystem_##name = nullptr
FALKANA_DECLARE_EGL(eglGetDisplay); FALKANA_DECLARE_EGL(eglInitialize); FALKANA_DECLARE_EGL(eglTerminate); FALKANA_DECLARE_EGL(eglGetConfigs); FALKANA_DECLARE_EGL(eglChooseConfig); FALKANA_DECLARE_EGL(eglGetConfigAttrib); FALKANA_DECLARE_EGL(eglCreateWindowSurface); FALKANA_DECLARE_EGL(eglCreatePbufferSurface); FALKANA_DECLARE_EGL(eglDestroySurface); FALKANA_DECLARE_EGL(eglQuerySurface); FALKANA_DECLARE_EGL(eglCreateContext); FALKANA_DECLARE_EGL(eglDestroyContext); FALKANA_DECLARE_EGL(eglMakeCurrent); FALKANA_DECLARE_EGL(eglGetCurrentContext); FALKANA_DECLARE_EGL(eglGetCurrentSurface); FALKANA_DECLARE_EGL(eglGetCurrentDisplay); FALKANA_DECLARE_EGL(eglQueryContext); FALKANA_DECLARE_EGL(eglWaitGL); FALKANA_DECLARE_EGL(eglWaitNative); FALKANA_DECLARE_EGL(eglSwapBuffers); FALKANA_DECLARE_EGL(eglCopyBuffers); FALKANA_DECLARE_EGL(eglGetError); FALKANA_DECLARE_EGL(eglQueryString); FALKANA_DECLARE_EGL(eglBindAPI); FALKANA_DECLARE_EGL(eglQueryAPI); FALKANA_DECLARE_EGL(eglReleaseThread); FALKANA_DECLARE_EGL(eglSurfaceAttrib); FALKANA_DECLARE_EGL(eglBindTexImage); FALKANA_DECLARE_EGL(eglReleaseTexImage); FALKANA_DECLARE_EGL(eglSwapInterval); FALKANA_DECLARE_EGL(eglGetProcAddress);
#undef FALKANA_DECLARE_EGL

bool isAngleGameThread() {
    const auto tid = static_cast<long long>(syscall(SYS_gettid));
    return gAngleGameThreadRouting.load() && tid != 0 && tid == gGlThreadTid.load();
}

// EGL contexts are thread-current, not process-thread-ID properties. A valid
// ANGLE context may be current on the Cocos draw thread even if Android recreated
// or rebound the render thread after the initial GLThread was identified.
bool isAngleContextCurrentThread() {
    return gAngleGameThreadRouting.load() &&
        gAngle_eglGetCurrentContext &&
        gAngle_eglGetCurrentContext() != EGL_NO_CONTEXT;
}

bool isAngleExecutionThread() {
    return isAngleGameThread() || isAngleContextCurrentThread();
}

bool rebindAngleGameThreadForKnownDisplay(bool cocosCaller, EGLDisplay display, const char* stage) {
    if (!cocosCaller || !gAngleStrictMode.load() || !gAngleHandoffEnabled.load() ||
        display == EGL_NO_DISPLAY ||
        reinterpret_cast<std::uintptr_t>(display) != gCocosCurrentDisplay.load()) {
        return false;
    }
    const auto tid = static_cast<long long>(syscall(SYS_gettid));
    const auto previousTid = gGlThreadTid.exchange(tid);
    gAngleGameThreadRouting.store(true);
    if (previousTid != tid) {
        log::info("FALKANA_ANGLE_THREAD_REBIND source=COCOS_EGL_LIFECYCLE stage={} old_tid={} new_tid={} thread={} display_match=yes",
            stage, previousTid, tid, currentThreadName());
    }
    return true;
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

    const auto resourceDir = mod->getResourcesDir() / "angle";    const auto runtimeDir = mod->getTempDir() / "angle-runtime";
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
            log::error("FALKANA_ANGLE_STRICT status=FAIL_CLOSED stage=RUNTIME_LOAD reason=ANGLE_DSO_LOAD_FAILED game_rendering=BLOCKED system_gles_fallback=FORBIDDEN");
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

#define FWD(ret, name, params, args, fallback) ret EGLAPIENTRY falkana_##name params { \
    const bool cocosCaller = isCocosModuleCaller(__builtin_return_address(0)); \
    const bool angleExecutionThread = isAngleExecutionThread(); \
    const bool angleCandidate = gAngleStrictMode.load() && (cocosCaller || angleExecutionThread || isAngleGameThread() || isGlSurfaceViewThreadName(currentThreadName())); \
    if (angleExecutionThread && gAngleHandoffEnabled.load() && gAngle_##name) return gAngle_##name args; \
    if (angleCandidate) { \
        log::error("FALKANA_ANGLE_STRICT status=FAIL_CLOSED egl_call={} reason=ANGLE_CONTEXT_NOT_CURRENT tid={}", #name, static_cast<long long>(syscall(SYS_gettid))); \
        return fallback; \
    } \
    return gSystem_##name ? gSystem_##name args : fallback; \
}
EGLDisplay EGLAPIENTRY falkana_eglGetDisplay(EGLNativeDisplayType d) {
    const auto tid = static_cast<long long>(syscall(SYS_gettid));
    const auto threadName = currentThreadName();
    const bool cocosCaller = isCocosModuleCaller(__builtin_return_address(0));
    if (gAngleStrictMode.load() && isAngleContextCurrentThread() && gAngle_eglGetCurrentDisplay) {
        return gAngle_eglGetCurrentDisplay();
    }
    // Never lock the ANGLE routing identity to the first arbitrary EGL caller.
    // Android may make EGL calls from UI/framework threads before Cocos' GLThread.
    // Routing GLES on that early thread can pair ANGLE function pointers with a
    // system-EGL context, which produces a black frame or invalid GL resources.
    if (gAngleStrictMode.load() && !cocosCaller && !isGlSurfaceViewThreadName(threadName) && !isAngleGameThread()) {
        static std::atomic<unsigned> skippedNonGlThread{0};
        const unsigned event = skippedNonGlThread.fetch_add(1) + 1;
        if (event <= 8) {
            log::info("FALKANA_ANGLE_ROUTE status=FRAMEWORK_SYSTEM_EGL reason=NOT_COCOS_GLTHREAD tid={} thread={} policy=NON_GAME_FRAMEWORK_ONLY",
                tid, threadName);
        }
        return gSystem_eglGetDisplay ? gSystem_eglGetDisplay(d) : EGL_NO_DISPLAY;
    }
    if (gAngleStrictMode.load() && (!gAngleHandoffEnabled.load() || !gAngleGetPlatformDisplayExt)) {
        log::error("FALKANA_ANGLE_STRICT status=FAIL_CLOSED stage=GET_DISPLAY reason=ANGLE_RUNTIME_OR_ROUTER_NOT_READY tid={} thread={}", tid, threadName);
        return EGL_NO_DISPLAY;
    }
    if (gAngleHandoffEnabled.load()) {
        long long expected = 0;
        if (cocosCaller) {
            // A real Cocos-originated EGL call is stronger evidence than a
            // stale GLThread TID after Android pause/resume or Surface loss.
            const long long previousTid = gGlThreadTid.exchange(tid);
            gAngleGameThreadRouting.store(true);
            if (previousTid != tid) {
                log::info("FALKANA_ANGLE_THREAD_REBIND source=COCOS_EGL_CALL old_tid={} new_tid={} thread={} context_must_be_revalidated=yes",
                    previousTid, tid, threadName);
            }
        } else {
            (void)gGlThreadTid.compare_exchange_strong(expected, tid);
        }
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
                    log::error("FALKANA_ANGLE_STRICT status=FAIL_CLOSED stage=GLES_RELOCATION reason=COMMIT_FAILED tid={}", tid);
                    return EGL_NO_DISPLAY;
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
                FALKANA_EGL_PLATFORM_ANGLE, reinterpret_cast<void*>(d), attrs);
            if (angleDisplay != EGL_NO_DISPLAY) {
                gAngleGameThreadRouting.store(true);
                gCocosCurrentDisplay.store(reinterpret_cast<std::uintptr_t>(angleDisplay));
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
            log::error("FALKANA_ANGLE_STRICT status=FAIL_CLOSED stage=GET_PLATFORM_DISPLAY tid={} rollback_ok={}", tid, restored ? "yes" : "no");
            return EGL_NO_DISPLAY;
        }
        else {
            log::error("FALKANA_ANGLE_STRICT status=FAIL_CLOSED reason=NON_PRIMARY_COCOS_GLTHREAD tid={} primary_tid={}",
                tid, gGlThreadTid.load());
            return EGL_NO_DISPLAY;
        }
    }
    if (gAngleStrictMode.load()) {
        log::error("FALKANA_ANGLE_STRICT status=FAIL_CLOSED stage=GET_DISPLAY reason=ANGLE_ROUTE_NOT_ESTABLISHED tid={} thread={}", tid, threadName);
        return EGL_NO_DISPLAY;
    }
    return gSystem_eglGetDisplay ? gSystem_eglGetDisplay(d) : EGL_NO_DISPLAY;
}
EGLBoolean EGLAPIENTRY falkana_eglInitialize(EGLDisplay d, EGLint* major, EGLint* minor) {
    const bool cocosCaller = isCocosModuleCaller(__builtin_return_address(0));
    const bool angleThread = isAngleExecutionThread();
    const bool gameCandidate = gAngleStrictMode.load() &&
        (cocosCaller || angleThread || isAngleGameThread() || isGlSurfaceViewThreadName(currentThreadName()));
    if (angleThread && gAngleHandoffEnabled.load() && gAngle_eglInitialize) {
        const EGLBoolean result = gAngle_eglInitialize(d, major, minor);
        const char* vendor = result == EGL_TRUE && gAngle_eglQueryString
            ? gAngle_eglQueryString(d, EGL_VENDOR) : nullptr;
        const char* version = result == EGL_TRUE && gAngle_eglQueryString
            ? gAngle_eglQueryString(d, EGL_VERSION) : nullptr;
        const EGLint err = result == EGL_TRUE || !gAngle_eglGetError
            ? EGL_SUCCESS : gAngle_eglGetError();
        log::info("FALKANA_ANGLE_EGL_INITIALIZE success={} display={} version={}.{} vendor={} egl_version={} egl_error=0x{:x} tid={} thread={}",
            result == EGL_TRUE ? "yes" : "no", static_cast<void*>(d),
            major ? *major : 0, minor ? *minor : 0,
            vendor ? vendor : "unknown", version ? version : "unknown", err,
            static_cast<long long>(syscall(SYS_gettid)), currentThreadName());
        return result;
    }
    if (gameCandidate) {
        log::error("FALKANA_ANGLE_STRICT status=FAIL_CLOSED egl_call=eglInitialize reason=GAME_DISPLAY_INITIALIZE_WITHOUT_ANGLE");
        return EGL_FALSE;
    }
    return gSystem_eglInitialize ? gSystem_eglInitialize(d, major, minor) : EGL_FALSE;
}
EGLBoolean EGLAPIENTRY falkana_eglTerminate(EGLDisplay d) {
    const bool cocosCaller = isCocosModuleCaller(__builtin_return_address(0));
    (void)rebindAngleGameThreadForKnownDisplay(cocosCaller, d, "TERMINATE_DISPLAY");
    const bool angleThread = isAngleExecutionThread();
    const bool gameCandidate = gAngleStrictMode.load() &&
        (cocosCaller || angleThread || isAngleGameThread() || isGlSurfaceViewThreadName(currentThreadName()));
    if (angleThread && gAngleHandoffEnabled.load() && gAngle_eglTerminate) {
        const EGLBoolean result = gAngle_eglTerminate(d);
        const bool tracked = reinterpret_cast<std::uintptr_t>(d) == gCocosCurrentDisplay.load();
        if (result == EGL_TRUE && tracked) {
            gCocosCurrentContext.store(0);
            gCocosCurrentSurface.store(0);
            gCocosCurrentDisplay.store(0);
        }
        log::info("FALKANA_ANGLE_LIFECYCLE event=TERMINATE_DISPLAY success={} display={} tracked_display={} tid={} thread={}",
            result == EGL_TRUE ? "yes" : "no", static_cast<void*>(d), tracked ? "yes" : "no",
            static_cast<long long>(syscall(SYS_gettid)), currentThreadName());
        return result;
    }
    if (gameCandidate) {
        log::error("FALKANA_ANGLE_STRICT status=FAIL_CLOSED egl_call=eglTerminate reason=GAME_DISPLAY_TERMINATE_WITHOUT_ANGLE");
        return EGL_FALSE;
    }
    return gSystem_eglTerminate ? gSystem_eglTerminate(d) : EGL_FALSE;
}
FWD(EGLBoolean,eglGetConfigs,(EGLDisplay d,EGLConfig* c,EGLint n,EGLint* count),(d,c,n,count),EGL_FALSE)
FWD(EGLBoolean,eglChooseConfig,(EGLDisplay d,const EGLint* a,EGLConfig* c,EGLint n,EGLint* count),(d,a,c,n,count),EGL_FALSE)
FWD(EGLBoolean,eglGetConfigAttrib,(EGLDisplay d,EGLConfig c,EGLint a,EGLint* v),(d,c,a,v),EGL_FALSE)
void enableAngleFrameTimestampDiagnostics(EGLDisplay display, EGLSurface surface);

EGLSurface EGLAPIENTRY falkana_eglCreateWindowSurface(
    EGLDisplay d, EGLConfig c, EGLNativeWindowType w, const EGLint* a
) {
    const bool cocosCaller = isCocosModuleCaller(__builtin_return_address(0));
    (void)rebindAngleGameThreadForKnownDisplay(cocosCaller, d, "CREATE_WINDOW_SURFACE");
    if (isAngleExecutionThread() && gAngleHandoffEnabled.load() && gAngle_eglCreateWindowSurface) {
        EGLSurface surface = gAngle_eglCreateWindowSurface(d, c, w, a);
        const unsigned event = gAngleWindowSurfaceCalls.fetch_add(1) + 1;
        EGLint surfaceWidth = -1;
        EGLint surfaceHeight = -1;
        EGLint surfaceConfigId = -1;
        EGLint surfaceColorType = -1;
        EGLint surfaceRenderBuffer = -1;
        EGLint surfaceWidthOk = EGL_FALSE;
        EGLint surfaceHeightOk = EGL_FALSE;
        EGLint configRed = -1, configGreen = -1, configBlue = -1, configAlpha = -1;
        EGLint configNativeVisual = -1, configSurfaceBits = -1, configRenderableBits = -1;
        if (surface != EGL_NO_SURFACE) {
            surfaceWidthOk = gAngle_eglQuerySurface
                ? gAngle_eglQuerySurface(d, surface, EGL_WIDTH, &surfaceWidth) : EGL_FALSE;
            surfaceHeightOk = gAngle_eglQuerySurface
                ? gAngle_eglQuerySurface(d, surface, EGL_HEIGHT, &surfaceHeight) : EGL_FALSE;
            if (gAngle_eglQuerySurface) {
                gAngle_eglQuerySurface(d, surface, EGL_RENDER_BUFFER, &surfaceRenderBuffer);
            }
            if (gAngle_eglGetConfigAttrib) {
                gAngle_eglGetConfigAttrib(d, c, EGL_CONFIG_ID, &surfaceConfigId);
                gAngle_eglGetConfigAttrib(d, c, EGL_COLOR_BUFFER_TYPE, &surfaceColorType);
                gAngle_eglGetConfigAttrib(d, c, EGL_RED_SIZE, &configRed);
                gAngle_eglGetConfigAttrib(d, c, EGL_GREEN_SIZE, &configGreen);
                gAngle_eglGetConfigAttrib(d, c, EGL_BLUE_SIZE, &configBlue);
                gAngle_eglGetConfigAttrib(d, c, EGL_ALPHA_SIZE, &configAlpha);
                gAngle_eglGetConfigAttrib(d, c, EGL_NATIVE_VISUAL_ID, &configNativeVisual);
                gAngle_eglGetConfigAttrib(d, c, EGL_SURFACE_TYPE, &configSurfaceBits);
                gAngle_eglGetConfigAttrib(d, c, EGL_RENDERABLE_TYPE, &configRenderableBits);
            }
        }
        int windowWidth = -1, windowHeight = -1, windowFormat = -1;
#if defined(GEODE_IS_ANDROID64)
        if (w) {
            auto* nativeWindow = reinterpret_cast<ANativeWindow*>(w);
            windowWidth = ANativeWindow_getWidth(nativeWindow);
            windowHeight = ANativeWindow_getHeight(nativeWindow);
            windowFormat = ANativeWindow_getFormat(nativeWindow);
        }
#endif
        if (surface != EGL_NO_SURFACE) {
            enableAngleFrameTimestampDiagnostics(d, surface);
            gAngleLastWindowWidth.store(windowWidth);
            gAngleLastWindowHeight.store(windowHeight);
            gAngleLastWindowFormat.store(windowFormat);
            gAngleLastSurfaceWidth.store(surfaceWidth);
            gAngleLastSurfaceHeight.store(surfaceHeight);
            gAngleLastNativeVisual.store(configNativeVisual);
            gAngleLastConfigId.store(surfaceConfigId);
        }
        const EGLint surfaceError = surface == EGL_NO_SURFACE && gAngle_eglGetError
            ? gAngle_eglGetError() : EGL_SUCCESS;
        log::info("FALKANA_ANGLE_WINDOW_SURFACE event={} success={} display={} config={} native_window={} window={}x{} format={} surface={}x{} query_ok={}/{} config_id={} rgba={}/{}/{}/{} native_visual={} color_type=0x{:x} surface_bits=0x{:x} renderable_bits=0x{:x} render_buffer=0x{:x} egl_error=0x{:x} tid={} thread={}",
            event, surface != EGL_NO_SURFACE ? "yes" : "no", static_cast<void*>(d),
            static_cast<void*>(c), static_cast<void*>(w), windowWidth, windowHeight, windowFormat,
            surfaceWidth, surfaceHeight, surfaceWidthOk == EGL_TRUE ? "yes" : "no",
            surfaceHeightOk == EGL_TRUE ? "yes" : "no", surfaceConfigId,
            configRed, configGreen, configBlue, configAlpha, configNativeVisual,
            surfaceColorType, configSurfaceBits, configRenderableBits, surfaceRenderBuffer,
            surfaceError, static_cast<long long>(syscall(SYS_gettid)), currentThreadName());
        if (gAngleStrictMode.load() && surface == EGL_NO_SURFACE) {
            log::error("FALKANA_ANGLE_STRICT status=FAIL_CLOSED stage=WINDOW_SURFACE reason=ANGLE_CREATE_WINDOW_SURFACE_FAILED egl_error=0x{:x}", surfaceError);
        }
        return surface;
    }
    const bool candidate = gAngleStrictMode.load() &&
        (isCocosModuleCaller(__builtin_return_address(0)) ||
         isGlSurfaceViewThreadName(currentThreadName()) || isAngleGameThread());
    if (candidate) {
        log::error("FALKANA_ANGLE_STRICT status=FAIL_CLOSED egl_call=eglCreateWindowSurface reason=ANGLE_CONTEXT_NOT_CURRENT");
        return EGL_NO_SURFACE;
    }
    return gSystem_eglCreateWindowSurface ? gSystem_eglCreateWindowSurface(d, c, w, a) : EGL_NO_SURFACE;
}
FWD(EGLSurface,eglCreatePbufferSurface,(EGLDisplay d,EGLConfig c,const EGLint* a),(d,c,a),EGL_NO_SURFACE)
EGLBoolean EGLAPIENTRY falkana_eglDestroySurface(EGLDisplay d, EGLSurface surface) {
    const bool cocosCaller = isCocosModuleCaller(__builtin_return_address(0));
    (void)rebindAngleGameThreadForKnownDisplay(cocosCaller, d, "DESTROY_SURFACE");
    const bool angleThread = isAngleExecutionThread();
    const bool gameCandidate = gAngleStrictMode.load() &&
        (cocosCaller || angleThread || isAngleGameThread() || isGlSurfaceViewThreadName(currentThreadName()));
    if (angleThread && gAngleHandoffEnabled.load() && gAngle_eglDestroySurface) {
        const EGLBoolean result = gAngle_eglDestroySurface(d, surface);
        const bool tracked = reinterpret_cast<std::uintptr_t>(surface) == gCocosCurrentSurface.load();
        if (result == EGL_TRUE && tracked) gCocosCurrentSurface.store(0);
        log::info("FALKANA_ANGLE_LIFECYCLE event=DESTROY_SURFACE success={} display={} surface={} tracked_surface={} tid={} thread={}",
            result == EGL_TRUE ? "yes" : "no", static_cast<void*>(d), static_cast<void*>(surface),
            tracked ? "yes" : "no", static_cast<long long>(syscall(SYS_gettid)), currentThreadName());
        return result;
    }
    if (gameCandidate) {
        log::error("FALKANA_ANGLE_STRICT status=FAIL_CLOSED egl_call=eglDestroySurface reason=GAME_SURFACE_DESTROY_WITHOUT_ANGLE");
        return EGL_FALSE;
    }
    return gSystem_eglDestroySurface ? gSystem_eglDestroySurface(d, surface) : EGL_FALSE;
}
FWD(EGLBoolean,eglQuerySurface,(EGLDisplay d,EGLSurface s,EGLint a,EGLint* v),(d,s,a,v),EGL_FALSE)
EGLContext EGLAPIENTRY falkana_eglCreateContext(
    EGLDisplay d, EGLConfig config, EGLContext share, const EGLint* attributes
) {
    const bool cocosCaller = isCocosModuleCaller(__builtin_return_address(0));
    (void)rebindAngleGameThreadForKnownDisplay(cocosCaller, d, "CREATE_CONTEXT");
    const bool angleThread = isAngleExecutionThread();
    const bool gameCandidate = gAngleStrictMode.load() &&
        (cocosCaller || angleThread || isAngleGameThread() || isGlSurfaceViewThreadName(currentThreadName()));
    if (angleThread && gAngleHandoffEnabled.load() && gAngle_eglCreateContext) {
        EGLint clientVersion = 0, flags = 0;
        if (attributes) {
            for (unsigned i = 0; i < 64 && attributes[i] != EGL_NONE; i += 2) {
                if (attributes[i] == EGL_CONTEXT_CLIENT_VERSION) clientVersion = attributes[i + 1];
#ifdef EGL_CONTEXT_FLAGS
                if (attributes[i] == EGL_CONTEXT_FLAGS) flags = attributes[i + 1];
#endif
            }
        }
        EGLContext context = gAngle_eglCreateContext(d, config, share, attributes);
        const EGLint err = context != EGL_NO_CONTEXT || !gAngle_eglGetError
            ? EGL_SUCCESS : gAngle_eglGetError();
        log::info("FALKANA_ANGLE_EGL_CREATE_CONTEXT success={} display={} config={} share_context={} context={} client_version={} flags=0x{:x} egl_error=0x{:x} tid={} thread={}",
            context != EGL_NO_CONTEXT ? "yes" : "no", static_cast<void*>(d),
            static_cast<void*>(config), static_cast<void*>(share),
            static_cast<void*>(context), clientVersion, flags, err,
            static_cast<long long>(syscall(SYS_gettid)), currentThreadName());
        return context;
    }
    if (gameCandidate) {
        log::error("FALKANA_ANGLE_STRICT status=FAIL_CLOSED egl_call=eglCreateContext reason=GAME_CONTEXT_CREATE_WITHOUT_ANGLE");
        return EGL_NO_CONTEXT;
    }
    return gSystem_eglCreateContext
        ? gSystem_eglCreateContext(d, config, share, attributes) : EGL_NO_CONTEXT;
}
EGLBoolean EGLAPIENTRY falkana_eglDestroyContext(EGLDisplay d, EGLContext context) {
    const bool cocosCaller = isCocosModuleCaller(__builtin_return_address(0));
    (void)rebindAngleGameThreadForKnownDisplay(cocosCaller, d, "DESTROY_CONTEXT");
    const bool angleThread = isAngleExecutionThread();
    const bool gameCandidate = gAngleStrictMode.load() &&
        (cocosCaller || angleThread || isAngleGameThread() || isGlSurfaceViewThreadName(currentThreadName()));
    if (angleThread && gAngleHandoffEnabled.load() && gAngle_eglDestroyContext) {
        const EGLBoolean result = gAngle_eglDestroyContext(d, context);
        const bool tracked = reinterpret_cast<std::uintptr_t>(context) == gCocosCurrentContext.load();
        if (result == EGL_TRUE && tracked) gCocosCurrentContext.store(0);
        log::info("FALKANA_ANGLE_LIFECYCLE event=DESTROY_CONTEXT success={} display={} context={} tracked_context={} tid={} thread={}",
            result == EGL_TRUE ? "yes" : "no", static_cast<void*>(d), static_cast<void*>(context),
            tracked ? "yes" : "no", static_cast<long long>(syscall(SYS_gettid)), currentThreadName());
        return result;
    }
    if (gameCandidate) {
        log::error("FALKANA_ANGLE_STRICT status=FAIL_CLOSED egl_call=eglDestroyContext reason=GAME_CONTEXT_DESTROY_WITHOUT_ANGLE");
        return EGL_FALSE;
    }
    return gSystem_eglDestroyContext ? gSystem_eglDestroyContext(d, context) : EGL_FALSE;
}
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
FWD(EGLBoolean,eglSwapInterval,(EGLDisplay d,EGLint i),(d,i),EGL_FALSE)
using SwapBuffersWithDamageFn = EGLBoolean (EGLAPIENTRY *)(EGLDisplay, EGLSurface, const EGLint*, EGLint);
using GetNextFrameIdAndroidFn = EGLBoolean (EGLAPIENTRY *)(EGLDisplay, EGLSurface, EGLuint64KHR*);
using GetFrameTimestampsAndroidFn = EGLBoolean (EGLAPIENTRY *)(EGLDisplay, EGLSurface, EGLuint64KHR, EGLint, const EGLint*, EGLnsecsANDROID*);
using QueryTimestampSupportedAndroidFn = EGLBoolean (EGLAPIENTRY *)(EGLDisplay, EGLSurface, EGLint);
GetNextFrameIdAndroidFn gAngleGetNextFrameIdAndroid = nullptr;
GetFrameTimestampsAndroidFn gAngleGetFrameTimestampsAndroid = nullptr;
QueryTimestampSupportedAndroidFn gAngleQueryTimestampSupportedAndroid = nullptr;
std::atomic<bool> gAngleFrameTimestampsEnabled{false};
std::atomic<bool> gAngleTimestampRenderCompleteSupported{false};
std::atomic<bool> gAngleTimestampCompositionLatchSupported{false};
std::atomic<bool> gAngleTimestampDisplayPresentSupported{false};
std::array<EGLuint64KHR, 4> gAnglePendingFrameIds{};
std::atomic<std::uintptr_t> gAngleTimestampDisplay{0}, gAngleTimestampSurface{0};
std::atomic<unsigned> gAngleTimestampQueryCount{0};

bool hasEglExtensionToken(const char* extensions, const char* token) {
    if (!extensions || !token || !*token) return false;
    const std::size_t tokenLength = std::strlen(token);
    const char* cursor = extensions;
    while ((cursor = std::strstr(cursor, token)) != nullptr) {
        const bool leftBoundary = cursor == extensions || cursor[-1] == ' ';
        const char after = cursor[tokenLength];
        const bool rightBoundary = after == '\0' || after == ' ';
        if (leftBoundary && rightBoundary) return true;
        cursor += tokenLength;
    }
    return false;
}

void enableAngleFrameTimestampDiagnostics(EGLDisplay display, EGLSurface surface) {
    gAngleFrameTimestampsEnabled.store(false);
    gAngleTimestampRenderCompleteSupported.store(false);
    gAngleTimestampCompositionLatchSupported.store(false);
    gAngleTimestampDisplayPresentSupported.store(false);
    gAnglePendingFrameIds.fill(0);
    if (!gAngle_eglQueryString || !gAngle_eglGetProcAddress || !gAngle_eglSurfaceAttrib) return;
    const char* extensions = gAngle_eglQueryString(display, EGL_EXTENSIONS);
    const bool androidTimestampExtension =
        hasEglExtensionToken(extensions, "EGL_ANDROID_get_frame_timestamps");
    const bool angleTimestampSurfaceAttribute =
        hasEglExtensionToken(extensions, "EGL_ANGLE_timestamp_surface_attribute");
    if (!androidTimestampExtension || !angleTimestampSurfaceAttribute) {
        log::info("FALKANA_ANGLE_COMPOSITOR_TIMESTAMPS status=UNAVAILABLE reason=REQUIRED_EXTENSION_MISSING android_timestamps={} angle_surface_attribute={}",
            androidTimestampExtension ? "yes" : "no",
            angleTimestampSurfaceAttribute ? "yes" : "no");
        return;
    }
    gAngleGetNextFrameIdAndroid = reinterpret_cast<GetNextFrameIdAndroidFn>(
        gAngle_eglGetProcAddress("eglGetNextFrameIdANDROID"));
    gAngleGetFrameTimestampsAndroid = reinterpret_cast<GetFrameTimestampsAndroidFn>(
        gAngle_eglGetProcAddress("eglGetFrameTimestampsANDROID"));
    gAngleQueryTimestampSupportedAndroid = reinterpret_cast<QueryTimestampSupportedAndroidFn>(
        gAngle_eglGetProcAddress("eglQueryTimestampSupportedANDROID"));
    if (!gAngleGetNextFrameIdAndroid || !gAngleGetFrameTimestampsAndroid ||
        !gAngleQueryTimestampSupportedAndroid) {
        log::warn("FALKANA_ANGLE_COMPOSITOR_TIMESTAMPS status=UNAVAILABLE reason=ENTRYPOINT_MISSING");
        return;
    }
    constexpr EGLint kRenderingCompleteTimeAndroid = 0x3435;
    constexpr EGLint kCompositionLatchTimeAndroid = 0x3436;
    constexpr EGLint kDisplayPresentTimeAndroid = 0x343A;
    const bool renderSupported = gAngleQueryTimestampSupportedAndroid(
        display, surface, kRenderingCompleteTimeAndroid) == EGL_TRUE;
    const bool latchSupported = gAngleQueryTimestampSupportedAndroid(
        display, surface, kCompositionLatchTimeAndroid) == EGL_TRUE;
    const bool presentSupported = gAngleQueryTimestampSupportedAndroid(
        display, surface, kDisplayPresentTimeAndroid) == EGL_TRUE;
    gAngleTimestampRenderCompleteSupported.store(renderSupported);
    gAngleTimestampCompositionLatchSupported.store(latchSupported);
    gAngleTimestampDisplayPresentSupported.store(presentSupported);
    if (!presentSupported) {
        log::info("FALKANA_ANGLE_COMPOSITOR_TIMESTAMPS status=UNAVAILABLE reason=DISPLAY_PRESENT_TIMESTAMP_UNSUPPORTED");
        return;
    }
    constexpr EGLint kTimestampsAndroid = 0x3430;
    if (gAngle_eglSurfaceAttrib(display, surface, kTimestampsAndroid, EGL_TRUE) != EGL_TRUE) {
        const EGLint error = gAngle_eglGetError ? gAngle_eglGetError() : EGL_SUCCESS;
        log::warn("FALKANA_ANGLE_COMPOSITOR_TIMESTAMPS status=UNAVAILABLE reason=ENABLE_FAILED egl_error=0x{:x}", error);
        return;
    }
    gAngleTimestampDisplay.store(reinterpret_cast<std::uintptr_t>(display));
    gAngleTimestampSurface.store(reinterpret_cast<std::uintptr_t>(surface));
    gAnglePendingFrameIds.fill(0);
    gAngleFrameTimestampsEnabled.store(true);
    log::info("FALKANA_ANGLE_COMPOSITOR_TIMESTAMPS status=ENABLED backend=ANGLE_ANDROID_LOADER metric=DISPLAY_PRESENT_TIME_ANDROID");
}

void queryPreviousAngleFrameTimestamp(EGLDisplay display, EGLSurface surface) {
    if (!gAngleFrameTimestampsEnabled.load() ||
        reinterpret_cast<std::uintptr_t>(display) != gAngleTimestampDisplay.load() ||
        reinterpret_cast<std::uintptr_t>(surface) != gAngleTimestampSurface.load()) return;
    constexpr EGLint kRenderingComplete = 0x3435;
    constexpr EGLint kCompositionLatch = 0x3436;
    constexpr EGLint kDisplayPresent = 0x343A;
    constexpr EGLnsecsANDROID kPending = static_cast<EGLnsecsANDROID>(-2);
    constexpr EGLnsecsANDROID kInvalid = static_cast<EGLnsecsANDROID>(-1);
    for (auto& frameId : gAnglePendingFrameIds) {
        if (!frameId || !gAngleGetFrameTimestampsAndroid) continue;
        EGLint names[3]{};
        EGLnsecsANDROID values[3]{};
        int count = 0, renderIndex = -1, latchIndex = -1, presentIndex = -1;
        if (gAngleTimestampRenderCompleteSupported.load()) {
            renderIndex = count; names[count++] = kRenderingComplete;
        }
        if (gAngleTimestampCompositionLatchSupported.load()) {
            latchIndex = count; names[count++] = kCompositionLatch;
        }
        if (gAngleTimestampDisplayPresentSupported.load()) {
            presentIndex = count; names[count++] = kDisplayPresent;
        }
        if (count == 0 || presentIndex < 0) { frameId = 0; continue; }
        if (gAngleGetFrameTimestampsAndroid(display, surface, frameId, count, names, values) != EGL_TRUE) {
            const EGLint error = gAngle_eglGetError ? gAngle_eglGetError() : EGL_SUCCESS;
            if (gAngleTimestampQueryCount.fetch_add(1) < 8)
                log::warn("FALKANA_ANGLE_COMPOSITOR_FRAME frame_id={} status=QUERY_FAILED egl_error=0x{:x}", static_cast<std::uint64_t>(frameId), error);
            frameId = 0;
            continue;
        }
        const auto renderTime = renderIndex >= 0 ? values[renderIndex] : kInvalid;
        const auto latchTime = latchIndex >= 0 ? values[latchIndex] : kInvalid;
        const auto presentTime = values[presentIndex];
        const unsigned event = gAngleTimestampQueryCount.fetch_add(1) + 1;
        if (event <= 16 || presentTime > 0) {
            log::info("FALKANA_ANGLE_COMPOSITOR_FRAME frame_id={} render_complete_ns={} composition_latch_ns={} display_present_ns={} status={}",
                static_cast<std::uint64_t>(frameId), static_cast<std::int64_t>(renderTime),
                static_cast<std::int64_t>(latchTime), static_cast<std::int64_t>(presentTime),
                presentTime > 0 ? "DISPLAY_PRESENT_CONFIRMED" :
                presentTime == kPending ? "PENDING" :
                presentTime == kInvalid ? "INVALID_OR_NOT_OCCURRED" : "UNKNOWN");
        }
        if (presentTime != kPending && renderTime != kPending && latchTime != kPending)
            frameId = 0;
    }
}
EGLBoolean EGLAPIENTRY falkana_eglSwapBuffers(EGLDisplay, EGLSurface);
EGLBoolean EGLAPIENTRY falkana_eglSwapBuffersWithDamageKHR(EGLDisplay, EGLSurface, const EGLint*, EGLint);
EGLBoolean EGLAPIENTRY falkana_eglSwapBuffersWithDamageEXT(EGLDisplay, EGLSurface, const EGLint*, EGLint);

__eglMustCastToProperFunctionPointerType EGLAPIENTRY falkana_eglGetProcAddress(const char* n) {
    const bool angleExecutionThread = isAngleExecutionThread();
    const bool angleCandidate = gAngleStrictMode.load() &&
        (isCocosModuleCaller(__builtin_return_address(0)) ||
         angleExecutionThread || isAngleGameThread() || isGlSurfaceViewThreadName(currentThreadName()));
    if (angleExecutionThread && gAngleHandoffEnabled.load() && gAngle_eglGetProcAddress) {
        // EGL implementations commonly hand clients cached function pointers from
        // eglGetProcAddress. Return our presentation trampolines for every swap
        // entry point so those calls cannot bypass the ANGLE presentation audit.
        if (n && std::strcmp(n, "eglSwapBuffers") == 0)
            return reinterpret_cast<__eglMustCastToProperFunctionPointerType>(&falkana_eglSwapBuffers);
        if (n && std::strcmp(n, "eglSwapBuffersWithDamageKHR") == 0) {
            if (gAngle_eglGetProcAddress(n))
                return reinterpret_cast<__eglMustCastToProperFunctionPointerType>(&falkana_eglSwapBuffersWithDamageKHR);
            return nullptr;
        }
        if (n && std::strcmp(n, "eglSwapBuffersWithDamageEXT") == 0) {
            if (gAngle_eglGetProcAddress(n))
                return reinterpret_cast<__eglMustCastToProperFunctionPointerType>(&falkana_eglSwapBuffersWithDamageEXT);
            return nullptr;
        }
        return gAngle_eglGetProcAddress(n);
    }
    if (angleCandidate) {
        log::error("FALKANA_ANGLE_STRICT status=FAIL_CLOSED egl_call=eglGetProcAddress reason=ANGLE_CONTEXT_NOT_CURRENT tid={}",
            static_cast<long long>(syscall(SYS_gettid)));
        return nullptr;
    }
    return gSystem_eglGetProcAddress ? gSystem_eglGetProcAddress(n) : nullptr;
}
bool patchCocosGlesRelocations();
bool patchCocosEglRelocations();
bool rollbackCocosEglRelocations(const char* reason);

EGLBoolean EGLAPIENTRY falkana_eglMakeCurrent(EGLDisplay d,EGLSurface draw,EGLSurface read,EGLContext c) {
    const bool cocosCaller = isCocosModuleCaller(__builtin_return_address(0));
    (void)rebindAngleGameThreadForKnownDisplay(cocosCaller, d, "MAKE_CURRENT");
    const bool angleAlreadyCurrent = isAngleContextCurrentThread();
    const bool angleRouteThread = isAngleGameThread() || angleAlreadyCurrent;
    const bool angleCandidate = gAngleStrictMode.load() &&
        (cocosCaller || angleRouteThread || isGlSurfaceViewThreadName(currentThreadName()));
    if (angleCandidate && !angleRouteThread) {
        log::error("FALKANA_ANGLE_STRICT status=FAIL_CLOSED egl_call=eglMakeCurrent reason=ANGLE_CONTEXT_NOT_ROUTED tid={} thread={}",
            static_cast<long long>(syscall(SYS_gettid)), currentThreadName());
        return EGL_FALSE;
    }
    if (!angleRouteThread) return gSystem_eglMakeCurrent ? gSystem_eglMakeCurrent(d, draw, read, c) : EGL_FALSE;
    if (!gAngle_eglMakeCurrent) {
        log::error("FALKANA_ANGLE_STRICT status=FAIL_CLOSED egl_call=eglMakeCurrent reason=ANGLE_ENTRYPOINT_MISSING");
        return EGL_FALSE;
    }
    const EGLContext previousTrackedContext =
        reinterpret_cast<EGLContext>(gCocosCurrentContext.load());
    const EGLSurface previousTrackedSurface =
        reinterpret_cast<EGLSurface>(gCocosCurrentSurface.load());
    EGLBoolean r = gAngle_eglMakeCurrent(d, draw, read, c);
    unsigned n = gAngleEglMakeCurrentCalls.fetch_add(1) + 1;
    const EGLContext current = gAngle_eglGetCurrentContext ? gAngle_eglGetCurrentContext() : EGL_NO_CONTEXT;
    if (r == EGL_TRUE && c == EGL_NO_CONTEXT) {
        gCocosCurrentContext.store(0);
        gCocosCurrentSurface.store(0);
        log::info("FALKANA_ANGLE_LIFECYCLE event=MAKE_CURRENT_UNBIND success=yes display={} previous_context={} previous_surface={} current_context={} tid={} thread={}",
            static_cast<void*>(d), static_cast<void*>(previousTrackedContext),
            static_cast<void*>(previousTrackedSurface), static_cast<void*>(current),
            static_cast<long long>(syscall(SYS_gettid)), currentThreadName());
    } else if (r != EGL_TRUE && (c == EGL_NO_CONTEXT || draw == EGL_NO_SURFACE)) {
        const EGLint err = gAngle_eglGetError ? gAngle_eglGetError() : EGL_NOT_INITIALIZED;
        log::error("FALKANA_ANGLE_LIFECYCLE event=MAKE_CURRENT_UNBIND success=no egl_error=0x{:x} display={} requested_context={} requested_draw_surface={} tid={} thread={}",
            err, static_cast<void*>(d), static_cast<void*>(c), static_cast<void*>(draw),
            static_cast<long long>(syscall(SYS_gettid)), currentThreadName());
    }
    if (r == EGL_TRUE && c != EGL_NO_CONTEXT && current == c) {
        gCocosCurrentContext.store(reinterpret_cast<std::uintptr_t>(c));
        gCocosCurrentSurface.store(reinterpret_cast<std::uintptr_t>(draw));
        gCocosCurrentDisplay.store(reinterpret_cast<std::uintptr_t>(d));
        const EGLDisplay actualDisplay = gAngle_eglGetCurrentDisplay
            ? gAngle_eglGetCurrentDisplay() : EGL_NO_DISPLAY;
        const EGLSurface actualDraw = gAngle_eglGetCurrentSurface
            ? gAngle_eglGetCurrentSurface(EGL_DRAW) : EGL_NO_SURFACE;
        const EGLSurface actualRead = gAngle_eglGetCurrentSurface
            ? gAngle_eglGetCurrentSurface(EGL_READ) : EGL_NO_SURFACE;
        EGLint actualWidth = -1, actualHeight = -1;
        const EGLBoolean widthOk = gAngle_eglQuerySurface
            ? gAngle_eglQuerySurface(d, actualDraw, EGL_WIDTH, &actualWidth) : EGL_FALSE;
        const EGLBoolean heightOk = gAngle_eglQuerySurface
            ? gAngle_eglQuerySurface(d, actualDraw, EGL_HEIGHT, &actualHeight) : EGL_FALSE;
        const bool handlesMatch = actualDisplay == d && actualDraw == draw &&
            actualRead == read && current == c;
        const int nativeWidth = gAngleLastWindowWidth.load();
        const int nativeHeight = gAngleLastWindowHeight.load();
        const int nativeFormat = gAngleLastWindowFormat.load();
        const int nativeVisual = gAngleLastNativeVisual.load();
        const bool sizeMatch = actualWidth > 0 && actualHeight > 0 &&
            (nativeWidth <= 0 || nativeWidth == actualWidth) &&
            (nativeHeight <= 0 || nativeHeight == actualHeight);
        log::info("FALKANA_ANGLE_POST_MAKE_CURRENT backend=ANGLE_VULKAN requested_display={} actual_display={} requested_draw={} actual_draw={} requested_read={} actual_read={} requested_context={} actual_context={} surface_size={}x{} query_ok={}/{} native_window_size={}x{} native_format={} native_visual={} config_id={} handles_match={} size_match={} tid={} thread={}",
            static_cast<void*>(d), static_cast<void*>(actualDisplay),
            static_cast<void*>(draw), static_cast<void*>(actualDraw),
            static_cast<void*>(read), static_cast<void*>(actualRead),
            static_cast<void*>(c), static_cast<void*>(current),
            actualWidth, actualHeight, widthOk == EGL_TRUE ? "yes" : "no",
            heightOk == EGL_TRUE ? "yes" : "no", nativeWidth, nativeHeight,
            nativeFormat, nativeVisual, gAngleLastConfigId.load(),
            handlesMatch ? "yes" : "no", sizeMatch ? "yes" : "no",
            static_cast<long long>(syscall(SYS_gettid)), currentThreadName());
        if (!handlesMatch || !sizeMatch) {
            log::warn("FALKANA_ANGLE_POST_MAKE_CURRENT status=VERIFY_REQUIRED reason={}{}",
                !handlesMatch ? "CURRENT_HANDLE_MISMATCH" : "",
                !sizeMatch ? "SURFACE_SIZE_MISMATCH_OR_UNAVAILABLE" : "");
        }
        log::info("FALKANA_ANGLE_STRICT status=CONTEXT_ACTIVE backend=ANGLE_VULKAN display={} surface={} context={} tid={} thread={} context_verified=yes",
            static_cast<void*>(d), static_cast<void*>(draw), static_cast<void*>(c),
            static_cast<long long>(syscall(SYS_gettid)), currentThreadName());
        if (!gAngleGlesDispatchReady.load()) {
            if (!patchCocosGlesRelocations()) {
                log::error("FALKANA_ANGLE_HANDOFF status=STOPPED reason=UNEXPECTED_POST_PREFLIGHT_GLES_PATCH_FAILURE");
                return EGL_FALSE;
            }
            gAngleGlesDispatchReady.store(true);
            log::info("FALKANA_ANGLE_HANDOFF status=GLES_DISPATCH_READY timing=AFTER_ANGLE_EGL_MAKE_CURRENT_BEFORE_COCOS_RENDERER_CALLBACK");
        }
    } else if (r == EGL_TRUE && c != EGL_NO_CONTEXT) {
        log::error("FALKANA_ANGLE_STRICT status=FAIL_CLOSED egl_call=eglMakeCurrent reason=ANGLE_CURRENT_CONTEXT_MISMATCH requested={} actual={}",
            static_cast<void*>(c), static_cast<void*>(current));
        return EGL_FALSE;
    }
    if (n <= 4) log::info("FALKANA_ANGLE_EGL_CALL eglMakeCurrent call={} success={} verified_context={}",
        n, r == EGL_TRUE ? "yes" : "no", static_cast<void*>(current));
    return r;
}
std::atomic<unsigned> gAngleEglDamageSwapCalls{0};

EGLBoolean EGLAPIENTRY falkana_eglSwapBuffers(EGLDisplay d, EGLSurface s) {
    const bool cocosCaller = isCocosModuleCaller(__builtin_return_address(0));
    const bool trackedGameSurface =
        reinterpret_cast<std::uintptr_t>(d) == gCocosCurrentDisplay.load() &&
        reinterpret_cast<std::uintptr_t>(s) == gCocosCurrentSurface.load() &&
        d != EGL_NO_DISPLAY && s != EGL_NO_SURFACE;
    if (!isAngleExecutionThread()) {
        if (gAngleStrictMode.load() &&
            (cocosCaller || trackedGameSurface || isGlSurfaceViewThreadName(currentThreadName()))) {
            log::error("FALKANA_ANGLE_STRICT status=FAIL_CLOSED egl_call=eglSwapBuffers reason=GAME_PRESENT_WITHOUT_ANGLE_CONTEXT cocos_caller={} tracked_surface={} tid={} thread={}",
                cocosCaller ? "yes" : "no", trackedGameSurface ? "yes" : "no",
                static_cast<long long>(syscall(SYS_gettid)), currentThreadName());
            return EGL_FALSE;
        }
        return gSystem_eglSwapBuffers ? gSystem_eglSwapBuffers(d, s) : EGL_FALSE;
    }
    if (!gAngle_eglSwapBuffers) {
        log::error("FALKANA_ANGLE_STRICT status=FAIL_CLOSED egl_call=eglSwapBuffers reason=ANGLE_ENTRYPOINT_MISSING");
        return EGL_FALSE;
    }
    const auto tid = static_cast<long long>(syscall(SYS_gettid));
    EGLuint64KHR submittedFrameId = 0;
    const bool timestampSurface = gAngleFrameTimestampsEnabled.load() &&
        reinterpret_cast<std::uintptr_t>(d) == gAngleTimestampDisplay.load() &&
        reinterpret_cast<std::uintptr_t>(s) == gAngleTimestampSurface.load();
    if (timestampSurface && gAngleGetNextFrameIdAndroid)
        (void)gAngleGetNextFrameIdAndroid(d, s, &submittedFrameId);
    const auto before = nowNs();
    const EGLBoolean r = gAngle_eglSwapBuffers(d, s);
    const unsigned n = gAngleEglSwapCalls.fetch_add(1) + 1;
    if (r == EGL_TRUE && timestampSurface) {
        queryPreviousAngleFrameTimestamp(d, s);
        if (submittedFrameId) {
            bool stored = false;
            for (auto& pendingId : gAnglePendingFrameIds) {
                if (!pendingId) { pendingId = submittedFrameId; stored = true; break; }
            }
            if (!stored && n <= 8)
                log::warn("FALKANA_ANGLE_COMPOSITOR_FRAME status=QUEUE_FULL frame_id={}", static_cast<std::uint64_t>(submittedFrameId));
        }
    }
    if (n <= 10 || n % 120 == 0 || r != EGL_TRUE) {
        const EGLint err = r == EGL_TRUE || !gAngle_eglGetError ? EGL_SUCCESS : gAngle_eglGetError();
        log::info("FALKANA_ANGLE_EGL_PRESENT path=eglSwapBuffers sequence={} success={} egl_error=0x{:x} display={} surface={} elapsed_us={} backend=ANGLE_VULKAN tid={} thread={}",
            n, r == EGL_TRUE ? "yes" : "no", err, static_cast<void*>(d), static_cast<void*>(s),
            (nowNs() - before) / 1000, tid, currentThreadName());
    }
    return r;
}

EGLBoolean angleSwapBuffersWithDamage(const char* entry, EGLDisplay d, EGLSurface s,
                                      const EGLint* rects, EGLint rectCount, bool cocosCaller) {
    if (!isAngleExecutionThread()) {
        const bool trackedGameSurface =
            reinterpret_cast<std::uintptr_t>(d) == gCocosCurrentDisplay.load() &&
            reinterpret_cast<std::uintptr_t>(s) == gCocosCurrentSurface.load() &&
            d != EGL_NO_DISPLAY && s != EGL_NO_SURFACE;
        if (gAngleStrictMode.load() &&
            (cocosCaller || trackedGameSurface || isGlSurfaceViewThreadName(currentThreadName()))) {
            log::error("FALKANA_ANGLE_STRICT status=FAIL_CLOSED egl_call={} reason=GAME_PRESENT_WITHOUT_ANGLE_CONTEXT cocos_caller={} tracked_surface={}",
                entry, cocosCaller ? "yes" : "no", trackedGameSurface ? "yes" : "no");
            return EGL_FALSE;
        }
        // Android framework surfaces remain on their original system EGL
        // implementation. This branch is never available to Cocos-originated
        // game presentation in strict ANGLE mode.
        auto systemFn = gSystem_eglGetProcAddress
            ? reinterpret_cast<SwapBuffersWithDamageFn>(gSystem_eglGetProcAddress(entry)) : nullptr;
        if (!systemFn) {
            log::error("FALKANA_ANGLE_PRESENT status=BLOCKED reason=FRAMEWORK_DAMAGE_SWAP_ENTRYPOINT_MISSING entry={}", entry);
            return EGL_FALSE;
        }
        const EGLBoolean systemResult = systemFn(d, s, rects, rectCount);
        log::info("FALKANA_FRAMEWORK_EGL_PRESENT path={} success={} backend=SYSTEM_EGL tid={} thread={}",
            entry, systemResult == EGL_TRUE ? "yes" : "no",
            static_cast<long long>(syscall(SYS_gettid)), currentThreadName());
        return systemResult;
    }
    auto fn = gAngle_eglGetProcAddress
        ? reinterpret_cast<SwapBuffersWithDamageFn>(gAngle_eglGetProcAddress(entry)) : nullptr;
    if (!fn) {
        log::error("FALKANA_ANGLE_PRESENT status=BLOCKED reason=ANGLE_DAMAGE_SWAP_ENTRYPOINT_MISSING entry={}", entry);
        return EGL_FALSE;
    }
    EGLuint64KHR submittedFrameId = 0;
    const bool timestampSurface = gAngleFrameTimestampsEnabled.load() &&
        reinterpret_cast<std::uintptr_t>(d) == gAngleTimestampDisplay.load() &&
        reinterpret_cast<std::uintptr_t>(s) == gAngleTimestampSurface.load();
    if (timestampSurface && gAngleGetNextFrameIdAndroid)
        (void)gAngleGetNextFrameIdAndroid(d, s, &submittedFrameId);
    const auto before = nowNs();
    const EGLBoolean r = fn(d, s, rects, rectCount);
    const unsigned n = gAngleEglDamageSwapCalls.fetch_add(1) + 1;
    if (r == EGL_TRUE && timestampSurface) {
        queryPreviousAngleFrameTimestamp(d, s);
        if (submittedFrameId) {
            bool stored = false;
            for (auto& pendingId : gAnglePendingFrameIds) {
                if (!pendingId) { pendingId = submittedFrameId; stored = true; break; }
            }
            if (!stored && n <= 8)
                log::warn("FALKANA_ANGLE_COMPOSITOR_FRAME status=QUEUE_FULL frame_id={}", static_cast<std::uint64_t>(submittedFrameId));
        }
    }
    if (n <= 10 || n % 120 == 0 || r != EGL_TRUE) {
        const EGLint err = r == EGL_TRUE || !gAngle_eglGetError ? EGL_SUCCESS : gAngle_eglGetError();
        log::info("FALKANA_ANGLE_EGL_PRESENT path={} sequence={} success={} egl_error=0x{:x} display={} surface={} damage_rects={} elapsed_us={} backend=ANGLE_VULKAN tid={} thread={}",
            entry, n, r == EGL_TRUE ? "yes" : "no", err, static_cast<void*>(d), static_cast<void*>(s),
            rectCount, (nowNs() - before) / 1000,
            static_cast<long long>(syscall(SYS_gettid)), currentThreadName());
    }
    return r;
}

EGLBoolean EGLAPIENTRY falkana_eglSwapBuffersWithDamageKHR(
    EGLDisplay d, EGLSurface s, const EGLint* rects, EGLint rectCount
) {
    const bool cocosCaller = isCocosModuleCaller(__builtin_return_address(0));
    return angleSwapBuffersWithDamage("eglSwapBuffersWithDamageKHR", d, s, rects, rectCount, cocosCaller);
}

EGLBoolean EGLAPIENTRY falkana_eglSwapBuffersWithDamageEXT(
    EGLDisplay d, EGLSurface s, const EGLint* rects, EGLint rectCount
) {
    const bool cocosCaller = isCocosModuleCaller(__builtin_return_address(0));
    return angleSwapBuffersWithDamage("eglSwapBuffersWithDamageEXT", d, s, rects, rectCount, cocosCaller);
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
    if (hook.isErr()) {        originalOut = nullptr;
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
[[maybe_unused]] void runAnglePrivateVulkanProbe() {
#if defined(GEODE_IS_ANDROID64)
    log::info("FALKANA_ANGLE_PRIVATE_PROBE status=START backend=VULKAN device=HARDWARE validation_layers=OFF surface=PBUFFER thread=WORKER");
    // stageAndLoadAngleRuntime resolves the immutable ANGLE dispatch before
    // this worker is launched. Do not rewrite shared function pointers while
    // the game GL thread may already be using them.
    if (!gAngle_eglGetProcAddress || !gAngleGetPlatformDisplayExt || !gAngleGlGetString) {
        if (!resolveAngleEglFunctions()) {
            log::error("FALKANA_ANGLE_PRIVATE_PROBE status=FAIL stage=RESOLVE_ANGLE_EGL");
            return;
        }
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
    if ((!gAngleEglHandle || !gAngleGlesHandle || !gAngleGetPlatformDisplayExt) && !gAngleStrictMode.load()) {
        log::error("FALKANA_ANGLE_EGL_HOOK status=BLOCKED reason=ANGLE_RUNTIME_NOT_READY");
        return false;
    }
    if (gAngleStrictMode.load() && (!gAngleEglHandle || !gAngleGlesHandle || !gAngleGetPlatformDisplayExt)) {
        log::error("FALKANA_ANGLE_EGL_HOOK status=STRICT_FAIL_CLOSED runtime_ready=no; hooks will intercept the game GLThread and return EGL_NO_DISPLAY");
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
    log::warn("FALKANA_ANGLE_EGL_HOOK status=ARMED hook_count={} policy=STRICT_ANGLE_ON_COCOS_GLTHREAD_FRAMEWORK_EGL_ONLY_ON_OTHER_THREADS", installed.size());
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
        if (std::any_of(pages.begin(), pages.end(), [page](const PageState& p) { return p.page == page; })) continue;        const auto mapping = findMemoryMapForAddress(record.slot);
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


void* diagnosticGlesTarget(const char* name, void* angleTarget) {
    if (std::strcmp(name, "glDrawElements") == 0) {
        gAngleOriginalDrawElements = reinterpret_cast<GlDrawElementsFn>(angleTarget);
        return reinterpret_cast<void*>(&falkanaGlDrawElements);
    }
    if (std::strcmp(name, "glDrawArrays") == 0) {
        gAngleOriginalDrawArrays = reinterpret_cast<GlDrawArraysFn>(angleTarget);
        return reinterpret_cast<void*>(&falkanaGlDrawArrays);
    }
    if (std::strcmp(name, "glClear") == 0) {
        gAngleOriginalClear = reinterpret_cast<GlClearFn>(angleTarget);
        return reinterpret_cast<void*>(&falkanaGlClear);
    }
    if (std::strcmp(name, "glUseProgram") == 0) {
        gAngleOriginalUseProgram = reinterpret_cast<GlUseProgramFn>(angleTarget);
        return reinterpret_cast<void*>(&falkanaGlUseProgram);
    }
    if (std::strcmp(name, "glBindTexture") == 0) {
        gAngleOriginalBindTexture = reinterpret_cast<GlBindTextureFn>(angleTarget);
        return reinterpret_cast<void*>(&falkanaGlBindTexture);
    }
    if (std::strcmp(name, "glCompileShader") == 0) {
        gAngleOriginalCompileShader = reinterpret_cast<GlCompileShaderFn>(angleTarget);
        return reinterpret_cast<void*>(&falkanaGlCompileShader);
    }
    if (std::strcmp(name, "glLinkProgram") == 0) {
        gAngleOriginalLinkProgram = reinterpret_cast<GlLinkProgramFn>(angleTarget);
        return reinterpret_cast<void*>(&falkanaGlLinkProgram);
    }
    if (std::strcmp(name, "glTexImage2D") == 0) {
        gAngleOriginalTexImage2D = reinterpret_cast<GlTexImage2DFn>(angleTarget);
        return reinterpret_cast<void*>(&falkanaGlTexImage2D);
    }
    if (std::strcmp(name, "glCompressedTexImage2D") == 0) {
        gAngleOriginalCompressedTexImage2D = reinterpret_cast<GlCompressedTexImage2DFn>(angleTarget);
        return reinterpret_cast<void*>(&falkanaGlCompressedTexImage2D);
    }
    return angleTarget;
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
    if (std::strcmp(name, "glGetShaderiv") == 0) gAngleGetShaderiv = reinterpret_cast<GlGetShaderivFn>(target);
    if (std::strcmp(name, "glGetProgramiv") == 0) gAngleGetProgramiv = reinterpret_cast<GlGetProgramivFn>(target);
    if (std::strcmp(name, "glGetShaderInfoLog") == 0) gAngleGetShaderInfoLog = reinterpret_cast<GlGetShaderInfoLogFn>(target);
    if (std::strcmp(name, "glGetProgramInfoLog") == 0) gAngleGetProgramInfoLog = reinterpret_cast<GlGetProgramInfoLogFn>(target);
    Dl_info ownerInfo{};
    const char* owner = symbolOwner(target, ownerInfo);
    if (!target || !owner || !std::strstr(owner, "angle")) {
        log::error("FALKANA_ANGLE_GLES_PATCH missing_or_non_angle_symbol={} owner={}", name, owner);
        return false;
    }
    std::uintptr_t oldTarget = 0;
    std::memcpy(&oldTarget, reinterpret_cast<const void*>(slot), sizeof(oldTarget));
    void* routedTarget = diagnosticGlesTarget(name, target);
    pending.push_back({slot, oldTarget, reinterpret_cast<std::uintptr_t>(routedTarget), name});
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
    // Never query an ANGLE dispatch table against a system-EGL context.
    // The mod loads after the original Cocos context may already exist.
    const bool angleContextCurrent = isAngleContextCurrentThread();
    auto getDisplay = angleContextCurrent
        ? reinterpret_cast<GetCurrentDisplay>(gAngle_eglGetCurrentDisplay)
        : reinterpret_cast<GetCurrentDisplay>(dlsym(RTLD_DEFAULT, "eglGetCurrentDisplay"));
    auto getContext = angleContextCurrent
        ? reinterpret_cast<GetCurrentContext>(gAngle_eglGetCurrentContext)
        : reinterpret_cast<GetCurrentContext>(dlsym(RTLD_DEFAULT, "eglGetCurrentContext"));
    auto getSurface = angleContextCurrent
        ? reinterpret_cast<GetCurrentSurface>(gAngle_eglGetCurrentSurface)
        : reinterpret_cast<GetCurrentSurface>(dlsym(RTLD_DEFAULT, "eglGetCurrentSurface"));
    auto queryApi = angleContextCurrent
        ? reinterpret_cast<QueryApi>(gAngle_eglQueryAPI)
        : reinterpret_cast<QueryApi>(dlsym(RTLD_DEFAULT, "eglQueryAPI"));
    auto queryString = angleContextCurrent
        ? reinterpret_cast<QueryString>(gAngle_eglQueryString)
        : reinterpret_cast<QueryString>(dlsym(RTLD_DEFAULT, "eglQueryString"));
    auto getString = angleContextCurrent
        ? reinterpret_cast<GetString>(gAngleGlGetString)
        : reinterpret_cast<GetString>(dlsym(RTLD_DEFAULT, "glGetString"));
    auto getProc = angleContextCurrent
        ? reinterpret_cast<GetProcAddress>(gAngle_eglGetProcAddress)
        : reinterpret_cast<GetProcAddress>(dlsym(RTLD_DEFAULT, "eglGetProcAddress"));
    if (!getDisplay || !getContext || !getSurface || !queryString || !getString) {
        log::warn("FALKANA_PROBE passive EGL/GL query exports unavailable backend={}",
            angleContextCurrent ? "ANGLE_VULKAN" : "SYSTEM_PRE_HANDOFF_DIAGNOSTIC");
        return;
    }

    const auto display = getDisplay();
    const auto context = getContext();
    const auto drawSurface = getSurface(FALKANA_EGL_DRAW);
    const auto clientApi = queryApi ? queryApi() : 0;
    const auto threadId = static_cast<long long>(syscall(SYS_gettid));
    const auto threadName = currentThreadName();
    const bool glThreadNameCandidate = isGlSurfaceViewThreadName(threadName);
    log::info("FALKANA_GLTHREAD tid={} name={} glsurfaceview_name_candidate={} display={} context={} draw_surface={} client_api=0x{:x} backend={}",
              threadId, threadName, glThreadNameCandidate ? "yes" : "no",
              display, context, drawSurface, clientApi,
              angleContextCurrent ? "ANGLE_VULKAN" : "SYSTEM_PRE_HANDOFF_DIAGNOSTIC");
    if (!display || !context) {
        log::warn("FALKANA_PROBE no current EGL context on Cocos render thread backend={}",
            angleContextCurrent ? "ANGLE_VULKAN" : "SYSTEM_PRE_HANDOFF_DIAGNOSTIC");
        return;
    }

    const auto eglVendor = queryString(display, FALKANA_EGL_VENDOR);
    const auto eglVersion = queryString(display, FALKANA_EGL_VERSION);
    const auto glVendor = reinterpret_cast<const char*>(getString(FALKANA_GL_VENDOR));
    const auto glRenderer = reinterpret_cast<const char*>(getString(FALKANA_GL_RENDERER));
    const auto glVersion = reinterpret_cast<const char*>(getString(FALKANA_GL_VERSION));
    log::info("FALKANA_PROBE EGL_vendor={} EGL_version={} backend={}", eglVendor ? eglVendor : "unknown",
              eglVersion ? eglVersion : "unknown",
              angleContextCurrent ? "ANGLE_VULKAN" : "SYSTEM_PRE_HANDOFF_DIAGNOSTIC");
    log::info("FALKANA_PROBE GL_vendor={} renderer={} version={} backend={}", glVendor ? glVendor : "unknown",
              glRenderer ? glRenderer : "unknown", glVersion ? glVersion : "unknown",
              angleContextCurrent ? "ANGLE_VULKAN" : "SYSTEM_PRE_HANDOFF_DIAGNOSTIC");

    // Compare backend-matched passive loader lookup with EGL proc lookup;
    // neither pointer is called or patched.
    const char* probeNames[] = {"glDrawElements", "glDrawArrays", "glBindTexture", "glUseProgram"};
    for (const char* name : probeNames) {
        void* direct = angleContextCurrent ? dlsym(gAngleGlesHandle, name) : dlsym(RTLD_DEFAULT, name);
        void* viaEgl = getProc ? getProc(name) : nullptr;
        Dl_info directInfo{}, procInfo{};
        const char* directOwner = symbolOwner(direct, directInfo);
        const char* procOwner = symbolOwner(viaEgl, procInfo);
        log::info("FALKANA_PROBE GL_PROC name={} direct={} direct_owner={} egl_proc={} egl_owner={} same_pointer={} backend={}",
                  name, direct, directOwner, viaEgl, procOwner, direct == viaEgl ? "yes" : "no",
                  angleContextCurrent ? "ANGLE_VULKAN" : "SYSTEM_PRE_HANDOFF_DIAGNOSTIC");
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


void logAngleFrameStateProbe(unsigned frame) {
    using GlGetIntegervFn = void (*)(unsigned int, int*);
    using GlGetFloatvFn = void (*)(unsigned int, float*);
    using GlGetBooleanvFn = void (*)(unsigned int, unsigned char*);
    using GlGetErrorFn = unsigned int (*)();
    using GlIsEnabledFn = unsigned char (*)(unsigned int);
    using GlReadPixelsFn = void (*)(int, int, int, int, unsigned int, unsigned int, void*);
    auto getInteger = reinterpret_cast<GlGetIntegervFn>(dlsym(gAngleGlesHandle, "glGetIntegerv"));
    auto getFloat = reinterpret_cast<GlGetFloatvFn>(dlsym(gAngleGlesHandle, "glGetFloatv"));
    auto getBoolean = reinterpret_cast<GlGetBooleanvFn>(dlsym(gAngleGlesHandle, "glGetBooleanv"));
    auto getError = reinterpret_cast<GlGetErrorFn>(dlsym(gAngleGlesHandle, "glGetError"));
    auto isEnabled = reinterpret_cast<GlIsEnabledFn>(dlsym(gAngleGlesHandle, "glIsEnabled"));
    auto readPixels = reinterpret_cast<GlReadPixelsFn>(dlsym(gAngleGlesHandle, "glReadPixels"));
    if (!getInteger || !getFloat || !getBoolean || !getError || !isEnabled ||
        !gAngle_eglGetCurrentDisplay || !gAngle_eglGetCurrentSurface || !gAngle_eglQuerySurface) {
        log::error("FALKANA_FRAME_STATE_PROBE status=UNAVAILABLE frame={} get_integer={} get_float={} get_boolean={} get_error={} is_enabled={} read_pixels={}",
            frame, getInteger ? "yes" : "no", getFloat ? "yes" : "no",
            getBoolean ? "yes" : "no", getError ? "yes" : "no", isEnabled ? "yes" : "no",
            readPixels ? "yes" : "no");
        return;
    }
    const EGLDisplay display = gAngle_eglGetCurrentDisplay();
    const EGLSurface surface = gAngle_eglGetCurrentSurface(FALKANA_EGL_DRAW);
    EGLint width = 0, height = 0;
    const EGLBoolean widthOk = gAngle_eglQuerySurface(display, surface, EGL_WIDTH, &width);
    const EGLBoolean heightOk = gAngle_eglQuerySurface(display, surface, EGL_HEIGHT, &height);
    int viewport[4]{}, framebuffer = -1, currentProgram = 0, activeTexture = 0, boundTexture2D = 0;
    float clearColor[4]{};
    unsigned char colorMask[4]{};
    getInteger(0x0BA2, viewport);             // GL_VIEWPORT
    getInteger(0x8CA6, &framebuffer);          // GL_FRAMEBUFFER_BINDING
    getInteger(0x8B8D, &currentProgram);       // GL_CURRENT_PROGRAM
    getInteger(0x84E0, &activeTexture);        // GL_ACTIVE_TEXTURE
    getInteger(0x8069, &boundTexture2D);       // GL_TEXTURE_BINDING_2D
    getFloat(0x0C22, clearColor);              // GL_COLOR_CLEAR_VALUE
    getBoolean(0x0C23, colorMask);             // GL_COLOR_WRITEMASK
    const unsigned char blendEnabled = isEnabled(0x0BE2);   // GL_BLEND
    const unsigned char scissorEnabled = isEnabled(0x0C11); // GL_SCISSOR_TEST
    const unsigned int glErrorBeforeRead = getError();
    log::info("FALKANA_FRAME_STATE_PROBE frame={} display={} surface={} surface_size={}x{} surface_query={}/{} viewport={},{},{},{} framebuffer={} current_program={} active_texture=0x{:x} bound_texture_2d={} blend={} scissor={} color_mask={}/{}/{}/{} clear_color={:.3f}/{:.3f}/{:.3f}/{:.3f} gl_error_before_read=0x{:x} readback={}",
        frame, static_cast<void*>(display), static_cast<void*>(surface),
        width, height, widthOk == EGL_TRUE ? "ok" : "fail", heightOk == EGL_TRUE ? "ok" : "fail",
        viewport[0], viewport[1], viewport[2], viewport[3], framebuffer,
        currentProgram, activeTexture, boundTexture2D,
        blendEnabled ? "yes" : "no", scissorEnabled ? "yes" : "no",
        colorMask[0], colorMask[1], colorMask[2], colorMask[3],
        clearColor[0], clearColor[1], clearColor[2], clearColor[3],
        glErrorBeforeRead, readPixels ? "enabled_5_single_pixel_samples" : "unavailable");

    // Read five RGBA pixels from the current draw target after Cocos drawScene()
    // and before EGL swap. This is a bounded, read-only probe: it changes no GL
    // state and avoids glFinish; glReadPixels itself synchronizes only as required.
    if (!readPixels || width <= 0 || height <= 0) {
        log::warn("FALKANA_FRAME_PIXEL_READBACK status=SKIPPED frame={} reason={} size={}x{}",
            frame, !readPixels ? "GL_READ_PIXELS_UNAVAILABLE" : "INVALID_SURFACE_SIZE", width, height);
        return;
    }
    struct PixelPoint { const char* name; int x; int y; };
    const PixelPoint points[] = {
        {"center", width / 2, height / 2},
        {"quarter", width / 4, height / 4},
        {"three_quarter", (width * 3) / 4, (height * 3) / 4},
        {"left_center", width / 8, height / 2},
        {"right_center", (width * 7) / 8, height / 2}
    };
    for (const auto& point : points) {
        unsigned char rgba[4]{0, 0, 0, 0};
        readPixels(point.x, point.y, 1, 1, 0x1908, 0x1401, rgba); // GL_RGBA, GL_UNSIGNED_BYTE
        const unsigned int readError = getError();
        log::info("FALKANA_FRAME_PIXEL_READBACK frame={} point={} xy={},{} rgba={}/{}/{}/{} result={} gl_error=0x{:x} framebuffer={}",
            frame, point.name, point.x, point.y, rgba[0], rgba[1], rgba[2], rgba[3],
            readError == 0 ? "ok" : "gl_error", readError, framebuffer);
    }
}
class $modify(FalkanaProbeDirector, CCDirector) {
    void drawScene() {
        static std::atomic<bool> reported{false};
        if (!reported.exchange(true)) {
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
            log::info("FALKANA_REPORT_THREAD_CORRELATION validated={} early_tid={} first_cocos_draw_tid={} routing_tid={} policy=GLTHREAD_ONLY_ANGLE_OTHER_THREADS_SYSTEM",
                gCocosThreadCorrelationValidated.load() ? "yes" : "no",
                gFirstGlThreadTid.load(), gFirstCocosDrawTid.load(), gGlThreadTid.load());
            const char* handoffStatus = gAngleGlesDispatchReady.load() ? "ANGLE_GLES_DISPATCH_READY" :
                (gAngleGameThreadRouting.load() ? "ANGLE_EGL_ROUTED_GLES_PENDING" :
                 (gAngleHandoffEnabled.load() ? "ROUTER_ARMED_NO_GAME_CALLS" : "NOT_ARMED"));
            log::info("FALKANA_REPORT_HANDOFF status={} thread_identity_validated={} egl_router_hooks={} game_thread_routed={} cocos_gles_patch={}",
                handoffStatus, gCocosThreadCorrelationValidated.load() ? "yes" : "no",
                gAngleHandoffEnabled.load() ? "installed" : "missing",
                gAngleGameThreadRouting.load() ? "ANGLE" :
                    (gAngleStrictMode.load() ? "BLOCKED_STRICT" : "SYSTEM_DISABLED"),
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
        const bool angleContextCurrent = isAngleContextCurrentThread();
        const bool angleDispatchReady = gAngleGlesDispatchReady.load();
        static std::atomic<bool> angleBackendReported{false};
        if (gAngleStrictMode.load() && angleContextCurrent && angleDispatchReady &&
            !angleBackendReported.exchange(true)) {
            log::info("FALKANA_ANGLE_BACKEND_PROBE status=CONTEXT_VERIFIED backend=ANGLE_VULKAN renderer_query=BEGIN tid={} thread={}",
                static_cast<long long>(syscall(SYS_gettid)), currentThreadName());
            inspectCurrentContext();
        }
        if (gAngleStrictMode.load() && (!angleContextCurrent || !angleDispatchReady)) {
            static std::atomic<unsigned> blockedFrames{0};
            const unsigned frame = blockedFrames.fetch_add(1) + 1;
            if (frame <= 8 || frame % 300 == 0) {
                log::error("FALKANA_ANGLE_STRICT status=FAIL_CLOSED stage=COCOS_DRAW reason=GAME_CONTEXT_NOT_ANGLE frame={} tid={} thread={} angle_context_current={} gles_dispatch_ready={} routing_tid={}",
                    frame, static_cast<long long>(syscall(SYS_gettid)), currentThreadName(),
                    angleContextCurrent ? "yes" : "no", angleDispatchReady ? "yes" : "no",
                    gGlThreadTid.load());
            }
            return; // Never draw Geometry Dash with system GLES in strict ANGLE mode.
        }
        if (gAngleStrictMode.load() && angleContextCurrent &&
            static_cast<long long>(syscall(SYS_gettid)) != gGlThreadTid.load()) {
            static std::atomic<bool> reportedContextBoundThread{false};
            if (!reportedContextBoundThread.exchange(true)) {
                log::info("FALKANA_ANGLE_THREAD_BIND status=CONTEXT_VERIFIED source=EGL_CURRENT_CONTEXT policy=THREAD_ID_IS_DIAGNOSTIC_ONLY draw_tid={} initial_route_tid={}",
                    static_cast<long long>(syscall(SYS_gettid)), gGlThreadTid.load());
            }
        }
        const auto drawBeginNs = nowNs();
        const auto drawsBefore = gDiagDrawElements.load(std::memory_order_relaxed);
        const auto arraysBefore = gDiagDrawArrays.load(std::memory_order_relaxed);
        const auto clearsBefore = gDiagClear.load(std::memory_order_relaxed);
        const auto programsBefore = gDiagUseProgram.load(std::memory_order_relaxed);
        const auto texturesBefore = gDiagBindTexture.load(std::memory_order_relaxed);
        const auto compilesBefore = gDiagCompileShader.load(std::memory_order_relaxed);
        const auto linksBefore = gDiagLinkProgram.load(std::memory_order_relaxed);
        CCDirector::drawScene();
        if (gAngleStrictMode.load() && angleContextCurrent && angleDispatchReady) {
            static std::atomic<unsigned> cocosFrameCount{0};
            const unsigned cocosFrame = cocosFrameCount.fetch_add(1) + 1;
            if (cocosFrame <= 10 || cocosFrame % 120 == 0) {
                log::info("FALKANA_GL_DRAW_DIAGNOSTIC frame={} draw_elements={} draw_arrays={} clear={} use_program={} bind_texture={} compile_shader={} link_program={}",
                    cocosFrame,
                    gDiagDrawElements.load(std::memory_order_relaxed) - drawsBefore,
                    gDiagDrawArrays.load(std::memory_order_relaxed) - arraysBefore,
                    gDiagClear.load(std::memory_order_relaxed) - clearsBefore,
                    gDiagUseProgram.load(std::memory_order_relaxed) - programsBefore,
                    gDiagBindTexture.load(std::memory_order_relaxed) - texturesBefore,
                    gDiagCompileShader.load(std::memory_order_relaxed) - compilesBefore,
                    gDiagLinkProgram.load(std::memory_order_relaxed) - linksBefore);
                const auto currentContext = gAngle_eglGetCurrentContext
                    ? gAngle_eglGetCurrentContext() : EGL_NO_CONTEXT;
                const auto currentSurface = gAngle_eglGetCurrentSurface
                    ? gAngle_eglGetCurrentSurface(FALKANA_EGL_DRAW) : EGL_NO_SURFACE;
                log::info("FALKANA_COCOS_FRAME sequence={} draw_elapsed_us={} context_current={} surface_current={} tid={} thread={}",
                    cocosFrame, (nowNs() - drawBeginNs) / 1000,
                    static_cast<void*>(currentContext), static_cast<void*>(currentSurface),
                    static_cast<long long>(syscall(SYS_gettid)), currentThreadName());
            }
            static std::atomic<unsigned> frameContentProbeCount{0};
            const unsigned probeFrame = frameContentProbeCount.fetch_add(1) + 1;
            if (probeFrame <= 5) logAngleFrameStateProbe(probeFrame);
        }
    }
};

$on_mod(Loaded) {
    installPauseSafetyGuard();
    installTouchSafetyGuard();
    modLoadedNs.store(nowNs());
    const bool angleEnabled = Mod::get()->getSettingValue<bool>("angle-vulkan-enabled");
    gAngleStrictMode.store(angleEnabled);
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
    log::info("FALKANA_EGL_ROUTER startup hooks={} policy=STRICT_ANGLE_ON_COCOS_GLTHREAD framework_only=SYSTEM_EGL",
        eglHooksReady ? "armed" : "blocked");
    if (!eglHooksReady) gAngleHandoffEnabled.store(false);
#if defined(GEODE_IS_ANDROID64)
    // Do not run an offscreen worker that could terminate the same ANGLE
    // EGLDisplay later adopted by the game. The verified in-game context probe
    // below is the authoritative Vulkan/Adreno proof and has no second display.
    log::info("FALKANA_ANGLE_PRIVATE_PROBE status=DISABLED reason=AVOID_SHARED_DISPLAY_TERMINATION actual_game_context_probe=ENABLED");
#endif
    log::info("FALKANA_PROBE strict ANGLE routing: system GLES rendering is blocked until ANGLE context is current; framework EGL remains isolated");
}