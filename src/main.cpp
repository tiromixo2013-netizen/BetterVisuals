#include "render/BloomRenderer.hpp"
#include "render/FrameInterpolationRenderer.hpp"
#include "render/GlStateGuard.hpp"
#include "render/Gl.hpp"
#include "render/CpuLowOverheadCapabilities.hpp"
#include "render/PostProcessPipeline.hpp"
#include "render/PostProcessRenderer.hpp"
#include "render/UerSpdRenderer.hpp"
#include "render/SmaaRenderer.hpp"
#include "render/SgsrRenderer.hpp"
#include "render/Sgsr2Renderer.hpp"
#include "render/ArmAsrGlesRuntime.hpp"
#include "render/MwsrRenderer.hpp"
#include "render/NISRenderer.hpp"
#include "render/MotionVectorHistory.hpp"
#include "render/MotionVectorSidecar.hpp"
#include "render/DepthProxyHistory.hpp"
#include "render/DepthProxyRenderer.hpp"
#include "shaders/PostProcessShaders.hpp"
#include "shaders/aa/SmaaShader.hpp"

#include <Geode/Geode.hpp>
#include <Geode/cocos/kazmath/include/kazmath/kazmath.h>
#include <Geode/cocos/kazmath/include/kazmath/GL/matrix.h>
#include <Geode/loader/Hook.hpp>
#include <Geode/loader/SettingV3.hpp>
#include <Geode/modify/CCDirector.hpp>
#include <Geode/modify/CCEGLViewProtocol.hpp>
#include <Geode/modify/CCNode.hpp>
#include <Geode/modify/CCSprite.hpp>
#include <Geode/modify/CCSpriteBatchNode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/platform/cplatform.h>
#include <Geode/ui/PopupManager.hpp>
#ifdef GEODE_IS_ANDROID
    #include <EGL/egl.h>
    #include <EGL/eglext.h>
#endif
#ifdef GEODE_IS_WINDOWS
    #include <Geode/modify/CCEGLView.hpp>
#endif
#ifdef GEODE_IS_MOBILE
    #include <Geode/modify/AppDelegate.hpp>
#endif
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cmath>
#include <filesystem>
#include <system_error>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace geode::prelude;

namespace {

    enum class AntiAliasingMethod {
        Off,
        Fxaa,
        Ssaa150,
        Ssaa200,
        Ssaa300,
        SmaaHigh,
        SmaaUltra,
    };

    float ssaaFactor(AntiAliasingMethod method) {
        switch (method) {
            case AntiAliasingMethod::Ssaa150: return 1.5f;
            case AntiAliasingMethod::Ssaa200: return 2.f;
            case AntiAliasingMethod::Ssaa300: return 3.f;
            default: return 1.f;
        }
    }

    enum class UpscaleMethod {
        Nearest,
        Bilinear,
        Fsr,
        FsrLite,
        UltraScaleUer,
        Nis,
        Sgsr,
        Sgsr2,
        ArmAsr,
        Mwsr,
    };

    struct PostProcessConfig {
        AntiAliasingMethod aa = AntiAliasingMethod::Off;
        bool cas = false;
        bool bloom = false;
        float bloomThreshold = 0.7f;
        float bloomIntensity = 0.3f;
        float bloomRadius = 8.f;
        bool grayscale = false;
        bool pixelate = false;
        bool invert = false;
        bool flip = false;
        bool dithering = false;
        bool vhs = false;
        bool crt = false;
        UpscaleMethod upscaling = UpscaleMethod::Nearest;

        bool operator==(PostProcessConfig const&) const = default;

        int effectCount() const {
            // SSAA is performed by the final presentation/downsample pass, not
            // by renderEffects(). Counting it here can leave an unpresented
            // capture when the combined render scale resolves to native size.
            auto const hasPostProcessAa =
                aa == AntiAliasingMethod::Fxaa || aa == AntiAliasingMethod::SmaaHigh ||
                aa == AntiAliasingMethod::SmaaUltra;
            return hasPostProcessAa + cas + bloom + grayscale + pixelate + invert + flip +
                dithering + vhs + crt;
        }
    };

    struct PostProcessKey {
        PostProcessConfig config;
        GLsizei width = 0;
        GLsizei height = 0;
        bool needsPresentation = false;
        bool needsDownsample = false;

        bool operator==(PostProcessKey const&) const = default;
    };

    struct PostProcessFailureKey {
        PostProcessKey postProcess;
        GLuint framebuffer = 0;
        std::array<GLint, 4> viewport = {};

        bool operator==(PostProcessFailureKey const&) const = default;
    };

    std::atomic<AntiAliasingMethod> g_antiAliasingMethod = AntiAliasingMethod::SmaaHigh;
    std::atomic<UpscaleMethod> g_upscaleMethod = UpscaleMethod::Nearest;
    std::atomic<bool> g_upscalingEnabled = true;
    // Zero selects Custom (Render Scale); positive values are exact shared
    // source-resolution ratios used by every upscaling method.
    std::atomic<float> g_upscaleQualityScale = 0.f;
    std::atomic<int> g_sgsrOperationMode = 1;
    std::atomic<bool> g_sgsr2FallbackLogged = false;
    std::atomic<bool> g_sgsr2MotionCaptureFailureLogged = false;
    std::atomic<bool> g_sgsr2DepthCaptureFailureLogged = false;
    std::atomic<float> g_renderScale = 1.f;
    std::atomic<bool> g_casEnabled = false;
    std::atomic<float> g_casSharpness = 0.f;
    std::atomic<float> g_upscaleSharpness = 1.f;
    std::atomic<bool> g_bloomEnabled = false;
    std::atomic<float> g_bloomThreshold = 0.7f;
    std::atomic<float> g_bloomIntensity = 0.3f;
    std::atomic<float> g_bloomRadius = 8.f;
    std::atomic<bool> g_grayscaleEnabled = false;
    std::atomic<bool> g_pixelateEnabled = false;
    std::atomic<bool> g_invertEnabled = false;
    std::atomic<bool> g_flipEnabled = false;
    std::atomic<bool> g_ditheringEnabled = false;
    std::atomic<bool> g_vhsEnabled = false;
    std::atomic<bool> g_crtEnabled = false;
    std::atomic<bool> g_modEnabled = true;
    std::atomic<bool> g_funEnabled = true;
    std::atomic<bool> g_fullSceneEnabled = false;
    geode::Hook* g_sceneVisitHook = nullptr;
    geode::Hook* g_gameLayerVisitHook = nullptr;
    MotionVectorHistory g_motionVectorHistory;
    bv::render::MotionVectorSidecar g_motionVectorSidecar;
    bv::render::DepthProxyHistory g_depthProxyHistory;
    // Retain capacity across frames; SGSR2 batch traversal can contain many sprites.
    std::vector<CCSprite*> g_depthSpritesScratch;
    bv::render::DepthProxyRenderer g_depthProxyRenderer;
    // Keep CPU motion capture dormant until SGSR2 or Android frame generation consumes it.
    // This avoids per-sprite map/projection work in ordinary spatial-only rendering.
    bool g_motionHistoryFrameActive = false;
    bool g_depthProxyFrameActive = false;
    std::atomic<bool> g_cpuAtlasDiagnosticsEnabled = false;
    std::atomic<std::uint32_t> g_cpuAtlasDiagnosticSamples = 0;
    std::atomic<std::uint64_t> g_cpuAtlasDiagnosticNanoseconds = 0;
    std::atomic<std::uint64_t> g_cpuAtlasDiagnosticQuads = 0;
    std::atomic<bool> g_temporarilyDisabled = false;
    std::atomic<bool> g_disablePopupShown = false;
    bv::render::PostProcessPipeline g_postProcessPipeline;
    bv::render::PostProcessRenderer g_fxaaRenderer;
    bv::render::PostProcessRenderer g_ssaaRenderer;
    bv::render::PostProcessRenderer g_renderScaleRenderer;
    bv::render::PostProcessRenderer g_fsrRenderer;
    bv::render::PostProcessRenderer g_fsrLiteRenderer;
    bv::render::PostProcessRenderer g_ultraScaleUerRenderer;
    bv::render::UerSpdRenderer g_uerSpdRenderer;
    std::atomic<bool> g_uerSpdFallbackLogged = false;
    std::atomic<bool> g_uerPrepareLogged = false;
    std::atomic<bool> g_uerApplyLogged = false;
    std::atomic<bool> g_uerBypassLogged = false;
    bv::render::MwsrRenderer g_mwsrRenderer;
    bv::render::NISRenderer g_nisRenderer;
    std::atomic<bool> g_mwsrChroma444 = false;
    bv::render::SgsrRenderer g_sgsrRenderer;
    bv::render::Sgsr2Renderer g_sgsr2Renderer;
    bv::render::ArmAsrGlesRuntime g_armAsrRuntime;
    const void* g_armAsrSceneToken = nullptr;
#ifdef GEODE_IS_ANDROID
#endif
    bv::render::PostProcessRenderer g_casRenderer;
    bv::render::BloomRenderer g_bloomRenderer;
    bv::render::PostProcessRenderer g_grayscaleRenderer;
    bv::render::PostProcessRenderer g_pixelateRenderer;
    bv::render::PostProcessRenderer g_invertRenderer;
    bv::render::PostProcessRenderer g_flipRenderer;
    bv::render::PostProcessRenderer g_ditheringRenderer;
    bv::render::PostProcessRenderer g_vhsRenderer;
    bv::render::PostProcessRenderer g_crtRenderer;
    bv::render::SmaaRenderer g_smaaRenderer;
    std::optional<PostProcessKey> g_preparedPostProcessKey;
    std::optional<PostProcessFailureKey> g_failedPostProcessKey;
    bool g_isSceneVisitActive = false;
    bool g_isSceneCaptureActive = false;
    GLsizei g_captureWidth = 0;
    GLsizei g_captureHeight = 0;
    GLsizei g_captureFullWidth = 0;
    GLsizei g_captureFullHeight = 0;

    // Cocos game-render window size, independent of Android's ANativeWindow.
    std::atomic<float> g_nativeGameFrameWidth = 0.f;
    std::atomic<float> g_nativeGameFrameHeight = 0.f;
    std::atomic<float> g_appliedGameWindowScale = 1.f;
    std::atomic<bool> g_applyingGameWindowFrameSize = false;

    void recordCpuAtlasBatchSample(CCSpriteBatchNode* batch,
        std::chrono::steady_clock::time_point started) {
        auto const elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - started).count();
        auto* atlas = batch ? batch->getTextureAtlas() : nullptr;
        auto const quads = atlas ? atlas->getTotalQuads() : 0u;
        g_cpuAtlasDiagnosticNanoseconds.fetch_add(
            static_cast<std::uint64_t>(std::max<std::int64_t>(elapsed, 0)),
            std::memory_order_relaxed);
        g_cpuAtlasDiagnosticQuads.fetch_add(quads, std::memory_order_relaxed);
        auto const samples = g_cpuAtlasDiagnosticSamples.fetch_add(1, std::memory_order_relaxed) + 1;
        if (samples >= 128) {
            auto const totalNs = g_cpuAtlasDiagnosticNanoseconds.exchange(0, std::memory_order_relaxed);
            auto const totalQuads = g_cpuAtlasDiagnosticQuads.exchange(0, std::memory_order_relaxed);
            g_cpuAtlasDiagnosticSamples.store(0, std::memory_order_relaxed);
            log::info("[CPU Atlas] 128 batch draws: avg {:.2f} us/draw, {} quads total",
                static_cast<double>(totalNs) / 128000.0, totalQuads);
        }
    }

    void applyCaptureViewport() {
        if (g_isSceneCaptureActive) {
            glViewport(0, 0, g_captureWidth, g_captureHeight);
        }
    }

    void scaleCaptureScissor(float& x, float& y, float& w, float& h) {
        if (g_isSceneCaptureActive && g_captureFullWidth > 0 && g_captureWidth != g_captureFullWidth) {
            auto const scaleX = static_cast<float>(g_captureWidth) / g_captureFullWidth;
            auto const scaleY = static_cast<float>(g_captureHeight) / g_captureFullHeight;
            x *= scaleX;
            y *= scaleY;
            w *= scaleX;
            h *= scaleY;
        }
    }

    bool applyGameWindowScale(float requestedScale) {
#ifdef GEODE_IS_MOBILE
        auto* director = CCDirector::sharedDirector();
        auto* view = director ? director->getOpenGLView() : nullptr;
        if (!director || !view) return false;

        auto const frameSize = view->getFrameSize();
        float nativeWidth = g_nativeGameFrameWidth.load(std::memory_order_relaxed);
        float nativeHeight = g_nativeGameFrameHeight.load(std::memory_order_relaxed);
        if (nativeWidth <= 0.f || nativeHeight <= 0.f) {
            nativeWidth = frameSize.width;
            nativeHeight = frameSize.height;
            if (nativeWidth <= 0.f || nativeHeight <= 0.f) return false;
            g_nativeGameFrameWidth.store(nativeWidth, std::memory_order_relaxed);
            g_nativeGameFrameHeight.store(nativeHeight, std::memory_order_relaxed);
        }

        static GLint cachedMaxTextureSize = 0;
        if (cachedMaxTextureSize <= 0) glGetIntegerv(GL_MAX_TEXTURE_SIZE, &cachedMaxTextureSize);
        if (cachedMaxTextureSize <= 0) return false;

        auto const maxScale = std::min(
            static_cast<float>(cachedMaxTextureSize) / nativeWidth,
            static_cast<float>(cachedMaxTextureSize) / nativeHeight
        );
        auto const scale = std::clamp(requestedScale, std::min(0.25f, maxScale), maxScale);
        auto const targetWidth = std::max(1.f, std::round(nativeWidth * scale));
        auto const targetHeight = std::max(1.f, std::round(nativeHeight * scale));
        auto const actualScale = std::min(targetWidth / nativeWidth, targetHeight / nativeHeight);

        if (std::abs(actualScale - g_appliedGameWindowScale.load(std::memory_order_relaxed)) < 0.001f &&
            std::abs(frameSize.width - targetWidth) < 0.5f &&
            std::abs(frameSize.height - targetHeight) < 0.5f) return true;

        g_applyingGameWindowFrameSize.store(true, std::memory_order_relaxed);
        view->setFrameSize(targetWidth, targetHeight);
        g_applyingGameWindowFrameSize.store(false, std::memory_order_relaxed);

        // Resize only the physical Cocos game frame/viewport. Keep the logical
        // winSize at its native dimensions so menus, scroll views, and popup
        // layout continue to use their original coordinates. Rebuild projection
        // from that unchanged logical size; Android's system surface is untouched.
        director->setViewport();
        director->setProjection(static_cast<ccDirectorProjection>(0));

        auto const appliedFrame = view->getFrameSize();
        if (appliedFrame.width <= 0.f || appliedFrame.height <= 0.f) {
            log::warn("[RenderScale][GameWindow] invalid Cocos frame after resize request={}x{} actual={}x{}",
                targetWidth, targetHeight, appliedFrame.width, appliedFrame.height);
            return false;
        }

        auto const verifiedScale = std::min(
            appliedFrame.width / nativeWidth, appliedFrame.height / nativeHeight);
        if (std::abs(appliedFrame.width - targetWidth) > 1.f ||
            std::abs(appliedFrame.height - targetHeight) > 1.f) {
            log::warn("[RenderScale][GameWindow] resize adjusted requested={}x{} actual={}x{}; presenting from actual Cocos scale",
                targetWidth, targetHeight, appliedFrame.width, appliedFrame.height);
        }
        g_appliedGameWindowScale.store(verifiedScale, std::memory_order_relaxed);
        log::info("[RenderScale][GameWindow] frame={}x{} native={}x{} scale={:.3f} system_window=UNCHANGED",
            appliedFrame.width, appliedFrame.height, nativeWidth, nativeHeight, verifiedScale);
        return true;
#else
        (void)requestedScale;
        return false;
#endif
    }

    void resetRenderResources() {
        g_postProcessPipeline.reset();
        g_fxaaRenderer.reset();
        g_ssaaRenderer.reset();
        g_renderScaleRenderer.reset();
        g_fsrRenderer.reset();
        g_fsrLiteRenderer.reset();
        g_ultraScaleUerRenderer.reset();
        g_uerSpdRenderer.reset();
        g_mwsrRenderer.reset();
        g_nisRenderer.reset();
        g_sgsrRenderer.reset();
        g_sgsr2Renderer.reset();
        g_armAsrRuntime.reset();
        g_armAsrSceneToken = nullptr;
        g_motionVectorSidecar.reset();
        g_depthProxyRenderer.reset();
        g_casRenderer.reset();
        g_bloomRenderer.reset();
        g_grayscaleRenderer.reset();
        g_pixelateRenderer.reset();
        g_invertRenderer.reset();
        g_flipRenderer.reset();
        g_ditheringRenderer.reset();
        g_vhsRenderer.reset();
        g_crtRenderer.reset();
        g_smaaRenderer.reset();
        g_preparedPostProcessKey.reset();
        g_failedPostProcessKey.reset();
    }

    void teardownDisabledPostProcess() {
        if ((!g_modEnabled.load(std::memory_order_relaxed) ||
             g_temporarilyDisabled.load(std::memory_order_relaxed)) &&
            (g_preparedPostProcessKey || g_failedPostProcessKey)) {
            // Restore the original Cocos game frame when the mod is disabled.
            (void)applyGameWindowScale(1.f);
            resetRenderResources();
        }
    }

    void showSsaaWarning() {
        auto popup = PopupManager::get().quickPopup(
            "SSAA Warning",
            "SSAA renders the game at a higher resolution before downsampling, "
            "which is extremely demanding. "
            "Use it only for showcasing or on top-of-the-line GPUs!!!",
            "Ok"
        );
        popup->show();
    }

    void updateAntiAliasingMethod(std::string_view value) {
        if (value == "SMAA High") {
            g_antiAliasingMethod.store(AntiAliasingMethod::SmaaHigh, std::memory_order_relaxed);
            return;
        }
        if (value == "SMAA Ultra") {
            g_antiAliasingMethod.store(AntiAliasingMethod::SmaaUltra, std::memory_order_relaxed);
            return;
        }
        if (value == "SSAA 1.5x") {
            g_antiAliasingMethod.store(AntiAliasingMethod::Ssaa150, std::memory_order_relaxed);
            return;
        }
        if (value == "SSAA 2x") {
            g_antiAliasingMethod.store(AntiAliasingMethod::Ssaa200, std::memory_order_relaxed);
            return;
        }
        if (value == "SSAA 3x") {
            g_antiAliasingMethod.store(AntiAliasingMethod::Ssaa300, std::memory_order_relaxed);
            return;
        }
        if (value == "FXAA") {
            g_antiAliasingMethod.store(AntiAliasingMethod::Fxaa, std::memory_order_relaxed);
            return;
        }

        if (value != "Off") {
            log::warn("Unknown AA method '{}', disabling AA", value);
        }
        g_antiAliasingMethod.store(AntiAliasingMethod::Off, std::memory_order_relaxed);
    }

    void updateUpscaleMethod(std::string_view value) {
        if (value == "Bilinear") {
            g_upscaleMethod.store(UpscaleMethod::Bilinear, std::memory_order_relaxed);
            return;
        }
        if (value == "FSR 1") {
            g_upscaleMethod.store(UpscaleMethod::Fsr, std::memory_order_relaxed);
            return;
        }
        if (value == "FSR Lite (6-Tap)") {
            g_upscaleMethod.store(UpscaleMethod::FsrLite, std::memory_order_relaxed);
            return;
        }
        if (value == "UltraScale UER") {
            g_upscaleMethod.store(UpscaleMethod::UltraScaleUer, std::memory_order_relaxed);
            return;
        }
        if (value == "NVIDIA NIS") {
            g_upscaleMethod.store(UpscaleMethod::Nis, std::memory_order_relaxed);
            return;
        }
        if (value == "SGSR 1") {
            g_upscaleMethod.store(UpscaleMethod::Sgsr, std::memory_order_relaxed);
            return;
        }
        if (value == "SGSR 2") {
            g_upscaleMethod.store(UpscaleMethod::Sgsr2, std::memory_order_relaxed);
            return;
        }
        if (value == "Arm ASR") {
            g_upscaleMethod.store(UpscaleMethod::ArmAsr, std::memory_order_relaxed);
            return;
        }
        if (value == "MWSR") {
            g_upscaleMethod.store(UpscaleMethod::Mwsr, std::memory_order_relaxed);
            return;
        }

        if (value != "Nearest") {
            log::warn("Unknown upscale method '{}', using nearest neighbour", value);
        }
        g_upscaleMethod.store(UpscaleMethod::Nearest, std::memory_order_relaxed);
    }

    void updateUpscaleQualityPreset(std::string_view value) {
        float scale = 0.f;
        if (value == "Native") scale = 1.00f;
        else if (value == "Ultra Quality") scale = 0.90f;
        else if (value == "Quality") scale = 0.82f;
        else if (value == "Balanced") scale = 0.75f;
        else if (value == "Performance") scale = 0.67f;
        else if (value == "Ultra Performance") scale = 0.59f;
        else if (value != "Custom") {
            log::warn("Unknown upscaling quality preset '{}', using Custom", value);
        }
        g_upscaleQualityScale.store(scale, std::memory_order_relaxed);
    }

    void updateSgsrOperationMode(std::string_view value) {
        if (value == "RGBY") {
            g_sgsrOperationMode.store(3, std::memory_order_relaxed);
        }
        else if (value == "LERP") {
            g_sgsrOperationMode.store(4, std::memory_order_relaxed);
        }
        else {
            if (value != "RGBA") {
                log::warn("Unknown SGSR1 operation mode '{}', using RGBA", value);
            }
            g_sgsrOperationMode.store(1, std::memory_order_relaxed);
        }
    }

    void bindBoolSetting(char const* name, std::atomic<bool>& value) {
        value.store(Mod::get()->getSettingValue<bool>(name), std::memory_order_relaxed);
        listenForSettingChanges<bool>(name, [&value](bool updated) {
            value.store(updated, std::memory_order_relaxed);
        });
    }

    void bindDoubleSetting(
        char const* name, std::atomic<float>& value,
        float minimum, float maximum, float fallback
    ) {
        auto update = [&value, minimum, maximum, fallback](double input) {
            auto const converted = static_cast<float>(input);
            auto const safeValue = std::isfinite(converted) ?
                std::clamp(converted, minimum, maximum) : fallback;
            value.store(safeValue, std::memory_order_relaxed);
        };
        update(Mod::get()->getSettingValue<double>(name));
        listenForSettingChanges<double>(name, [update](double input) {
            update(input);
        });
    }

    void bindStringSetting(char const* name, void (*update)(std::string_view)) {
        update(Mod::get()->getSettingValue<std::string>(name));
        listenForSettingChanges<std::string>(name, [update](std::string value) {
            update(value);
        });
    }

    GLsizei scaledDimension(GLsizei output, float scale) {
        return static_cast<GLsizei>(
            std::max<long>(1, std::lround(static_cast<double>(output) * scale))
        );
    }


    PostProcessConfig selectedPostProcessConfig() {
        bool const fun = g_funEnabled.load(std::memory_order_relaxed);
        return {
            g_antiAliasingMethod.load(std::memory_order_relaxed),
            g_casEnabled.load(std::memory_order_relaxed),
            fun && g_bloomEnabled.load(std::memory_order_relaxed),
            g_bloomThreshold.load(std::memory_order_relaxed),
            g_bloomIntensity.load(std::memory_order_relaxed),
            g_bloomRadius.load(std::memory_order_relaxed),
            fun && g_grayscaleEnabled.load(std::memory_order_relaxed),
            fun && g_pixelateEnabled.load(std::memory_order_relaxed),
            fun && g_invertEnabled.load(std::memory_order_relaxed),
            fun && g_flipEnabled.load(std::memory_order_relaxed),
            fun && g_ditheringEnabled.load(std::memory_order_relaxed),
            fun && g_vhsEnabled.load(std::memory_order_relaxed),
            fun && g_crtEnabled.load(std::memory_order_relaxed),
            g_upscalingEnabled.load(std::memory_order_relaxed) ?
                g_upscaleMethod.load(std::memory_order_relaxed) : UpscaleMethod::Nearest,
        };
    }

    bool preparePostProcess(PostProcessKey const& key) {
        if (g_preparedPostProcessKey == key) {
            return true;
        }

        bv::render::GlStateGuard prepareState;
        auto const& config = key.config;
        if (config.upscaling != UpscaleMethod::ArmAsr) {
            g_armAsrRuntime.reset();
            g_armAsrSceneToken = nullptr;
        }
        bool const needsPingPong = key.config.effectCount() > (key.needsPresentation ? 0 : 1);
        bool prepared = g_postProcessPipeline.prepare(key.width, key.height, needsPingPong);
        if (prepared && key.needsPresentation) {
            bool const linearSampling =
                key.needsDownsample || config.upscaling == UpscaleMethod::Bilinear ||
                config.upscaling == UpscaleMethod::FsrLite ||
                config.upscaling == UpscaleMethod::UltraScaleUer ||
                config.upscaling == UpscaleMethod::Nis ||
                config.upscaling == UpscaleMethod::Sgsr ||
                config.upscaling == UpscaleMethod::ArmAsr ||
                config.upscaling == UpscaleMethod::Mwsr;
            g_postProcessPipeline.setTextureFiltering(linearSampling);
        }
        switch (config.aa) {
            case AntiAliasingMethod::Fxaa:
                g_smaaRenderer.reset();
                prepared = prepared &&
                    g_fxaaRenderer.prepare(bv::shaders::kFxaaShader, key.width, key.height);
                break;
            case AntiAliasingMethod::Ssaa150:
            case AntiAliasingMethod::Ssaa200:
            case AntiAliasingMethod::Ssaa300:
                g_fxaaRenderer.reset();
                g_smaaRenderer.reset();
                break;
            case AntiAliasingMethod::SmaaHigh:
                g_fxaaRenderer.reset();
                prepared = prepared &&
                    g_smaaRenderer.prepare(
                        bv::shaders::smaa::kSmaaHighShaderSet, key.width, key.height
                    );
                break;
            case AntiAliasingMethod::SmaaUltra:
                g_fxaaRenderer.reset();
                prepared = prepared &&
                    g_smaaRenderer.prepare(
                        bv::shaders::smaa::kSmaaUltraShaderSet, key.width, key.height
                    );
                break;
            case AntiAliasingMethod::Off:
                g_fxaaRenderer.reset();
                g_smaaRenderer.reset();
                break;
        }
        if (prepared && config.cas) {
            prepared = g_casRenderer.prepare(bv::shaders::kCasShader, key.width, key.height);
        }
        else if (!config.cas) {
            g_casRenderer.reset();
        }
        if (prepared && config.bloom) {
            prepared = g_bloomRenderer.prepare(key.width, key.height);
            if (prepared) {
                g_bloomRenderer.setParams(
                    config.bloomThreshold, config.bloomIntensity, config.bloomRadius
                );
            }
        }
        else if (!config.bloom) {
            g_bloomRenderer.reset();
        }

        struct Effect {
            bool enabled;
            bv::render::PostProcessRenderer* renderer;
            bv::render::PostProcessShader const* shader;
        };

        std::array<Effect, 7> const effects{{
            {config.grayscale, &g_grayscaleRenderer, &bv::shaders::kGrayscaleShader},
            {config.pixelate, &g_pixelateRenderer, &bv::shaders::kPixelateShader},
            {config.invert, &g_invertRenderer, &bv::shaders::kInvertShader},
            {config.flip, &g_flipRenderer, &bv::shaders::kFlipShader},
            {config.dithering, &g_ditheringRenderer, &bv::shaders::kDitheringShader},
            {config.vhs, &g_vhsRenderer, &bv::shaders::kVhsShader},
            {config.crt, &g_crtRenderer, &bv::shaders::kCrtShader},
        }};
        for (auto const& effect : effects) {
            if (prepared && effect.enabled) {
                prepared = effect.renderer->prepare(*effect.shader, key.width, key.height);
            }
            else if (!effect.enabled) {
                effect.renderer->reset();
            }
        }

        if (prepared && key.needsPresentation) {
            if (config.upscaling != UpscaleMethod::Nis) {
                g_nisRenderer.reset();
            }
            if (config.upscaling != UpscaleMethod::Sgsr) {
                g_sgsrRenderer.reset();
            }
            if (config.upscaling != UpscaleMethod::Sgsr2) {
                g_sgsr2Renderer.reset();
            }
            if (key.needsDownsample) {
                g_fsrRenderer.reset();
                g_fsrLiteRenderer.reset();
                g_ultraScaleUerRenderer.reset();
        g_uerSpdRenderer.reset();
                        g_mwsrRenderer.reset();
                g_renderScaleRenderer.reset();
                g_ssaaRenderer.reset();
                auto const& ssaaShader = config.aa == AntiAliasingMethod::Ssaa300 ?
                    bv::shaders::kSsaa3xShader :
                    bv::shaders::kSsaaShader;
                prepared = g_ssaaRenderer.prepare(ssaaShader, key.width, key.height);
            }
            else if (config.upscaling == UpscaleMethod::Fsr) {
                g_renderScaleRenderer.reset();
                g_fsrLiteRenderer.reset();
                g_ultraScaleUerRenderer.reset();
        g_uerSpdRenderer.reset();
                        g_mwsrRenderer.reset();
                g_ssaaRenderer.reset();
                prepared = g_fsrRenderer.prepare(bv::shaders::kFsrShader, key.width, key.height);
            }
            else if (config.upscaling == UpscaleMethod::FsrLite) {
                g_renderScaleRenderer.reset();
                g_fsrRenderer.reset();
                        g_mwsrRenderer.reset();
                g_ssaaRenderer.reset();
                prepared = g_fsrLiteRenderer.prepare(bv::shaders::kFsrLiteShader, key.width, key.height);
            }
            else if (config.upscaling == UpscaleMethod::UltraScaleUer) {
                g_renderScaleRenderer.reset();
                g_fsrRenderer.reset();
                g_fsrLiteRenderer.reset();
                g_ultraScaleUerRenderer.reset();
        g_uerSpdRenderer.reset();
                g_mwsrRenderer.reset();
                g_ssaaRenderer.reset();
                auto const spdPrepared = g_uerSpdRenderer.prepare(key.width, key.height);
                auto const legacyPrepared = g_ultraScaleUerRenderer.prepare(
                    bv::shaders::kUltraScaleUerShader, key.width, key.height
                );
                prepared = spdPrepared || legacyPrepared;
                if (spdPrepared) {
                    log::info("[UltraScale UER 2.0] Multi-scale SPD-inspired path prepared at {}x{}; shared preset scale {:.2f}",
                        key.width, key.height, g_upscaleQualityScale.load(std::memory_order_relaxed));
                }
                else if (legacyPrepared) {
                    log::warn("[UltraScale UER 2.0] GLES compute path unavailable; prepared legacy UER fallback");
                }
                else {
                    log::error("[UltraScale UER] Both multi-scale and legacy shader preparation failed at {}x{}",
                        key.width, key.height);
                }
                if (prepared) g_uerPrepareLogged.store(true, std::memory_order_relaxed);
            }
            else if (config.upscaling == UpscaleMethod::Nis) {
                g_fsrRenderer.reset();
                g_fsrLiteRenderer.reset();
                g_ultraScaleUerRenderer.reset();
        g_uerSpdRenderer.reset();
                g_mwsrRenderer.reset();
                g_sgsrRenderer.reset();
                g_ssaaRenderer.reset();
                prepared = g_renderScaleRenderer.prepare(
                    bv::shaders::kRenderScaleShader, key.width, key.height
                );
                if (prepared) {
                    // NIS may be unavailable on non-GLES31 devices or when the
                    // requested ratio is outside NVScaler's supported 1x-2x range.
                    (void)g_nisRenderer.prepare(key.width, key.height);
                }
            }
            else if (config.upscaling == UpscaleMethod::Sgsr) {
                g_renderScaleRenderer.reset();
                g_fsrRenderer.reset();
                g_fsrLiteRenderer.reset();
                g_ultraScaleUerRenderer.reset();
                g_uerSpdRenderer.reset();
                g_mwsrRenderer.reset();
                g_nisRenderer.reset();
                g_ssaaRenderer.reset();
                // Compile SGSR1 before the first presented frame and keep the
                // linear renderer ready if the Qualcomm shader cannot initialize.
                auto const fallbackPrepared = g_renderScaleRenderer.prepare(
                    bv::shaders::kRenderScaleShader, key.width, key.height
                );
                auto const sgsrPrepared = g_sgsrRenderer.prepare();
                if (!sgsrPrepared) {
                    log::warn("[SGSR1] Renderer unavailable during preparation; linear fallback remains active");
                }
                prepared = fallbackPrepared;
            }
            else if (config.upscaling == UpscaleMethod::Sgsr2) {
                g_renderScaleRenderer.reset();
                g_fsrRenderer.reset();
                g_fsrLiteRenderer.reset();
                g_ultraScaleUerRenderer.reset();
                g_uerSpdRenderer.reset();
                g_mwsrRenderer.reset();
                g_nisRenderer.reset();
                g_ssaaRenderer.reset();
                // Compile SGSR1 before the first presented frame and keep the
                // linear renderer ready if the Qualcomm shader cannot initialize.
                auto const fallbackPrepared = g_renderScaleRenderer.prepare(
                    bv::shaders::kRenderScaleShader, key.width, key.height
                );
#ifdef GEODE_IS_ANDROID
                g_sgsr2Renderer.setGlesApi({
                    reinterpret_cast<bv::render::Sgsr2GlesApi::GetIntegeri>(eglGetProcAddress("glGetIntegeri_v")),
                    reinterpret_cast<bv::render::Sgsr2GlesApi::GetUniformBlockIndex>(eglGetProcAddress("glGetUniformBlockIndex")),
                    reinterpret_cast<bv::render::Sgsr2GlesApi::UniformBlockBinding>(eglGetProcAddress("glUniformBlockBinding")),
                    reinterpret_cast<bv::render::Sgsr2GlesApi::BindBufferBase>(eglGetProcAddress("glBindBufferBase"))
                });
#endif
                auto const sgsrPrepared = g_sgsr2Renderer.prepare();
                if (!sgsrPrepared) {
                    log::warn("[SGSR2] Renderer unavailable during preparation; linear fallback remains active");
                }
                prepared = fallbackPrepared;
            }
            else if (config.upscaling == UpscaleMethod::ArmAsr) {
                g_renderScaleRenderer.reset();
                g_fsrRenderer.reset();
                g_fsrLiteRenderer.reset();
                g_ultraScaleUerRenderer.reset();
                g_uerSpdRenderer.reset();
                g_mwsrRenderer.reset();
                g_nisRenderer.reset();
                g_sgsrRenderer.reset();
                g_sgsr2Renderer.reset();
                g_ssaaRenderer.reset();
                // Keep a spatial presenter ready while the temporal context
                // validates GLES capabilities and its first complete input set.
                prepared = g_renderScaleRenderer.prepare(
                    bv::shaders::kRenderScaleShader, key.width, key.height
                );
            }
            else if (config.upscaling == UpscaleMethod::Mwsr) {
                g_fsrRenderer.reset();
                g_fsrLiteRenderer.reset();
                g_ultraScaleUerRenderer.reset();
                g_uerSpdRenderer.reset();
                g_sgsrRenderer.reset();
                g_nisRenderer.reset();
                g_ssaaRenderer.reset();
                // Compile MWSR during preparation, not on its first presented
                // frame. Keep the linear renderer ready as a safe fallback.
                auto const fallbackPrepared = g_renderScaleRenderer.prepare(
                    bv::shaders::kRenderScaleShader, key.width, key.height
                );
                auto const mwsrPrepared = g_mwsrRenderer.prepare();
                if (!mwsrPrepared) {
                    log::warn("[MWSR] Renderer unavailable during preparation; linear fallback remains active");
                }
                prepared = fallbackPrepared;
            }
            else {
                g_fsrRenderer.reset();
                g_fsrLiteRenderer.reset();
                g_ultraScaleUerRenderer.reset();
        g_uerSpdRenderer.reset();
                g_mwsrRenderer.reset();
                g_ssaaRenderer.reset();
                prepared = g_renderScaleRenderer.prepare(
                    bv::shaders::kRenderScaleShader, key.width, key.height
                );
            }
        }
        else if (!key.needsPresentation) {
            g_renderScaleRenderer.reset();
            g_fsrRenderer.reset();
            g_fsrLiteRenderer.reset();
            g_ultraScaleUerRenderer.reset();
        g_uerSpdRenderer.reset();
            g_mwsrRenderer.reset();
            g_nisRenderer.reset();
            g_ssaaRenderer.reset();
        }

        if (prepared) {
            g_preparedPostProcessKey = key;
        }
        return prepared;
    }

    void renderEffects(
        PostProcessConfig const& config, GLfloat casSharpness,
        bv::render::RenderTarget const& frameTarget, bool needsPresentation
    ) {
        auto remaining = config.effectCount();
        assert(remaining > 0);

        auto runStage = [&](auto&& render) {
            auto const terminal = --remaining == 0;
            auto const writeToCaller = terminal && !needsPresentation;
            auto const target = writeToCaller ? frameTarget : g_postProcessPipeline.nextTarget();
            render(target);
            if (!writeToCaller) {
                g_postProcessPipeline.advanceStage();
            }
        };
        auto runPost = [&](bv::render::PostProcessRenderer& renderer, GLfloat scalar = 0.f) {
            runStage([&](bv::render::RenderTarget const& target) {
                glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
                glViewport(target.x, target.y, target.width, target.height);
                renderer.apply(g_postProcessPipeline.currentTexture(), scalar);
            });
        };

        switch (config.aa) {
            case AntiAliasingMethod::Fxaa: runPost(g_fxaaRenderer); break;
            case AntiAliasingMethod::SmaaHigh:
            case AntiAliasingMethod::SmaaUltra:
                runStage([&](bv::render::RenderTarget const& target) {
                    g_smaaRenderer.apply(g_postProcessPipeline.currentTexture(), target);
                });
                break;
            case AntiAliasingMethod::Ssaa150:
            case AntiAliasingMethod::Ssaa200:
            case AntiAliasingMethod::Ssaa300:
            case AntiAliasingMethod::Off: break;
        }
        if (config.cas) {
            runPost(g_casRenderer, casSharpness);
        }
        if (config.bloom) {
            runStage([&](bv::render::RenderTarget const& target) {
                g_bloomRenderer.apply(g_postProcessPipeline.currentTexture(), target);
            });
        }
        if (config.grayscale) {
            runPost(g_grayscaleRenderer);
        }
        if (config.pixelate) {
            runPost(g_pixelateRenderer);
        }
        if (config.invert) {
            runPost(g_invertRenderer);
        }
        if (config.flip) {
            runPost(g_flipRenderer);
        }
        if (config.dithering) {
            runPost(g_ditheringRenderer);
        }
        if (config.vhs) {
            static auto const clockStart = std::chrono::steady_clock::now();
            auto const elapsed =
                std::chrono::duration<GLfloat>(std::chrono::steady_clock::now() - clockStart).count();
            runPost(g_vhsRenderer, elapsed);
        }
        if (config.crt) {
            runPost(g_crtRenderer);
        }
    }


#ifdef GEODE_IS_ANDROID
    // Independent, opt-in render-stage GPU profiler. Queries are asynchronous;
    // a busy ring slot is skipped rather than stalling the render thread.
    class AndroidRenderGpuProfiler final {
    public:
        void beginFrame() {
            if (!m_enabled.load(std::memory_order_relaxed)) return;
            initialize();
            if (!m_supported) return;
            poll();
            m_slot = m_next;
            if (m_pending[m_slot]) { m_slot = -1; return; }
            m_frameActive = true;
        }
        void beginCapture() { beginStage(m_captureQueries); }
        void endCapture() { endStage(); }
        void beginUpscale() { beginStage(m_upscaleQueries); }
        void endUpscale() {
            endStage();
            completeFrame();
        }
        void finishWithoutUpscale() {
            // No presentation query was issued, so do not enqueue an incomplete pair.
            m_frameActive = false;
            m_slot = -1;
        }
        void setEnabled(bool enabled) {
            m_enabled.store(enabled, std::memory_order_relaxed);
            if (!enabled) m_frameActive = false;
        }
        void abandonContext() {
            m_captureQueries = {}; m_upscaleQueries = {}; m_pending = {};
            m_checked = false; m_supported = false; m_frameActive = false;
            m_active = false; m_slot = -1; m_next = 0;
            m_gen = nullptr; m_del = nullptr; m_begin = nullptr; m_end = nullptr;
            m_get = nullptr; m_get64 = nullptr;
        }
    private:
        using Gen = void (*)(GLsizei, GLuint*);
        using Del = void (*)(GLsizei, GLuint const*);
        using Begin = void (*)(GLenum, GLuint);
        using End = void (*)(GLenum);
        using Get = void (*)(GLuint, GLenum, GLuint*);
        using Get64 = void (*)(GLuint, GLenum, GLuint64*);
        static constexpr std::size_t kSlots = 4;
        static constexpr GLenum kElapsed = 0x88BF;
        static constexpr GLenum kAvailable = 0x8867;
        static constexpr GLenum kResult = 0x8866;
        static constexpr GLenum kDisjoint = 0x8FBB;
        std::atomic<bool> m_enabled = false;
        bool m_checked = false, m_supported = false, m_frameActive = false, m_active = false;
        int m_slot = -1;
        std::size_t m_next = 0, m_samples = 0;
        std::array<GLuint, kSlots> m_captureQueries{}, m_upscaleQueries{};
        std::array<bool, kSlots> m_pending{};
        Gen m_gen = nullptr; Del m_del = nullptr; Begin m_begin = nullptr; End m_end = nullptr;
        Get m_get = nullptr; Get64 m_get64 = nullptr;
        std::uint64_t m_captureTotal = 0, m_upscaleTotal = 0;
        void initialize() {
            if (m_checked) return;
            m_checked = true;
            auto const ext = reinterpret_cast<char const*>(glGetString(GL_EXTENSIONS));
            if (!ext || std::string_view(ext).find("GL_EXT_disjoint_timer_query") == std::string_view::npos) {
                log::info("[RenderGPU] GL_EXT_disjoint_timer_query unavailable; diagnostics disabled");
                return;
            }
            m_gen = reinterpret_cast<Gen>(eglGetProcAddress("glGenQueries" "EXT"));
            m_del = reinterpret_cast<Del>(eglGetProcAddress("glDeleteQueries" "EXT"));
            m_begin = reinterpret_cast<Begin>(eglGetProcAddress("glBeginQuery" "EXT"));
            m_end = reinterpret_cast<End>(eglGetProcAddress("glEndQuery" "EXT"));
            m_get = reinterpret_cast<Get>(eglGetProcAddress("glGetQueryObjectuiv" "EXT"));
            m_get64 = reinterpret_cast<Get64>(eglGetProcAddress("glGetQueryObjectui64v" "EXT"));
            m_supported = m_gen && m_del && m_begin && m_end && m_get && m_get64;
            if (!m_supported) {
                log::warn("[RenderGPU] Timer-query entry points incomplete; diagnostics disabled");
                return;
            }
            m_gen(static_cast<GLsizei>(kSlots), m_captureQueries.data());
            m_gen(static_cast<GLsizei>(kSlots), m_upscaleQueries.data());
            log::info("[RenderGPU] Independent render-stage GPU timer enabled");
        }
        void beginStage(std::array<GLuint, kSlots> const& queries) {
            if (!m_frameActive || m_slot < 0 || m_active) return;
            m_begin(kElapsed, queries[static_cast<std::size_t>(m_slot)]);
            m_active = true;
        }
        void endStage() {
            if (!m_active) return;
            m_end(kElapsed);
            m_active = false;
        }
        void completeFrame() {
            if (!m_frameActive || m_slot < 0) return;
            m_pending[static_cast<std::size_t>(m_slot)] = true;
            m_next = (static_cast<std::size_t>(m_slot) + 1) % kSlots;
            m_frameActive = false;
            m_slot = -1;
        }
        void poll() {
            for (std::size_t i = 0; i < kSlots; ++i) {
                if (!m_pending[i]) continue;
                GLuint captureReady = 0, upscaleReady = 0;
                m_get(m_captureQueries[i], kAvailable, &captureReady);
                m_get(m_upscaleQueries[i], kAvailable, &upscaleReady);
                if (!captureReady || !upscaleReady) continue;
                GLint disjoint = GL_FALSE;
                glGetIntegerv(kDisjoint, &disjoint);
                if (disjoint != GL_TRUE) {
                    GLuint64 captureNs = 0, upscaleNs = 0;
                    m_get64(m_captureQueries[i], kResult, &captureNs);
                    m_get64(m_upscaleQueries[i], kResult, &upscaleNs);
                    m_captureTotal += captureNs;
                    m_upscaleTotal += upscaleNs;
                    if (++m_samples == 60) {
                        auto const captureUs = static_cast<double>(m_captureTotal) / 60000.0;
                        auto const upscaleUs = static_cast<double>(m_upscaleTotal) / 60000.0;
                        log::info("[RenderGPU] 60-frame avg: Scene capture {:.1f} us | Upscale {:.1f} us | Measured total {:.1f} us",
                            captureUs, upscaleUs, captureUs + upscaleUs);
                        m_captureTotal = 0; m_upscaleTotal = 0; m_samples = 0;
                    }
                }
                m_pending[i] = false;
            }
        }
    };
    AndroidRenderGpuProfiler g_renderGpuProfiler;
#endif

    void renderSceneWithPostProcessing(auto&& visitNext) {
        auto const config = selectedPostProcessConfig();
        auto const effectCount = config.effectCount();
        auto const configuredScale = g_renderScale.load(std::memory_order_relaxed);
        auto const presetScale = g_upscaleQualityScale.load(std::memory_order_relaxed);
        // A named quality preset is an exact shared input-resolution choice.
        // Render Scale is only used for Custom, so every algorithm receives the
        // same source dimensions when the same preset is selected.
        auto const upscalingEnabled = g_upscalingEnabled.load(std::memory_order_relaxed);
        // Render Scale stays independent of the upscaler master switch.
        // A quality preset overrides it only while upscaling is enabled.
        auto const requestedScale = upscalingEnabled && presetScale > 0.f ?
            presetScale : configuredScale;
        auto const usesSpatialUpscaler =
            config.upscaling == UpscaleMethod::Fsr || config.upscaling == UpscaleMethod::FsrLite ||
            config.upscaling == UpscaleMethod::UltraScaleUer || config.upscaling == UpscaleMethod::Nis ||
            config.upscaling == UpscaleMethod::Sgsr || config.upscaling == UpscaleMethod::Sgsr2 ||
            config.upscaling == UpscaleMethod::ArmAsr || config.upscaling == UpscaleMethod::Mwsr;
        auto const renderScale =
            std::clamp(requestedScale, 0.25f, usesSpatialUpscaler ? 1.f : 1.2f);
        // A selected spatial-upscaler quality preset owns the base resolution.
        // SSAA must not override its input size or route it through downsampling.
        auto const aaScale = ((upscalingEnabled && presetScale > 0.f) ||
            config.upscaling == UpscaleMethod::ArmAsr) ? 1.f : ssaaFactor(config.aa);
        auto const effectiveScale = renderScale * aaScale;
        // Scale the Cocos render frame while preserving its native logical winSize.
        // This keeps the low-overhead window-scale path without shrinking UI layout coordinates.
        // The shared scene hook still applies to gameplay and menus alike.
        auto const gameWindowResized = applyGameWindowScale(effectiveScale);

        GLint callerFramebuffer = 0;
        std::array<GLint, 4> callerViewport = {};
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &callerFramebuffer);
        glGetIntegerv(GL_VIEWPORT, callerViewport.data());
        auto const width = static_cast<GLsizei>(callerViewport[2]);
        auto const height = static_cast<GLsizei>(callerViewport[3]);
        if (width <= 0 || height <= 0) {
            visitNext();
            return;
        }

        auto outputViewport = callerViewport;
        GLsizei outputWidth = width;
        GLsizei outputHeight = height;
        GLsizei internalWidth = width;
        GLsizei internalHeight = height;
        if (gameWindowResized) {
            auto const appliedScale = std::max(
                g_appliedGameWindowScale.load(std::memory_order_relaxed), 0.001f);
            outputViewport[0] = static_cast<GLint>(std::lround(
                static_cast<float>(callerViewport[0]) / appliedScale));
            outputViewport[1] = static_cast<GLint>(std::lround(
                static_cast<float>(callerViewport[1]) / appliedScale));
            // The scaled GL viewport can round one pixel away from Cocos' frame.
            // Restore the exact native Cocos frame dimensions for presentation.
            auto const nativeOutputWidth = g_nativeGameFrameWidth.load(std::memory_order_relaxed);
            auto const nativeOutputHeight = g_nativeGameFrameHeight.load(std::memory_order_relaxed);
            outputViewport[2] = static_cast<GLint>(std::lround(nativeOutputWidth));
            outputViewport[3] = static_cast<GLint>(std::lround(nativeOutputHeight));
            outputWidth = static_cast<GLsizei>(outputViewport[2]);
            outputHeight = static_cast<GLsizei>(outputViewport[3]);
        }
        else {
            static GLint cachedMaxTextureSize = 0;
            if (cachedMaxTextureSize <= 0) glGetIntegerv(GL_MAX_TEXTURE_SIZE, &cachedMaxTextureSize);
            if (cachedMaxTextureSize <= 0) {
                visitNext();
                return;
            }
            auto const maxDimensionScale = std::min(
                static_cast<float>(cachedMaxTextureSize) / static_cast<float>(width),
                static_cast<float>(cachedMaxTextureSize) / static_cast<float>(height)
            );
            auto const boundedScale = std::min(effectiveScale, maxDimensionScale);
            internalWidth = scaledDimension(width, boundedScale);
            internalHeight = scaledDimension(height, boundedScale);
        }
        if (outputWidth <= 0 || outputHeight <= 0) {
            visitNext();
            return;
        }
        auto const needsPresentation = internalWidth != outputWidth || internalHeight != outputHeight;
        auto const needsDownsample = internalWidth > outputWidth || internalHeight > outputHeight;
        if (config.upscaling == UpscaleMethod::UltraScaleUer && !needsPresentation &&
            !g_uerBypassLogged.exchange(true, std::memory_order_relaxed)) {
            log::warn("[UltraScale UER] Selected but bypassed: source and output sizes are equal. Choose a preset below Native or Render Scale below 1.0.");
        }
        if (effectCount == 0 && !needsPresentation) {
            if (g_preparedPostProcessKey || g_failedPostProcessKey) {
                resetRenderResources();
            }
            visitNext();
            return;
        }

        PostProcessKey const key{
            config, internalWidth, internalHeight, needsPresentation, needsDownsample
        };
        PostProcessFailureKey const failureKey{
            key,
            static_cast<GLuint>(callerFramebuffer),
            outputViewport,
        };

        if (g_failedPostProcessKey && *g_failedPostProcessKey == failureKey) {
            visitNext();
            return;
        }
        if (!preparePostProcess(key)) {
            resetRenderResources();
            g_failedPostProcessKey = failureKey;
            log::warn("Post-processing disabled for this configuration");
            visitNext();
            return;
        }

        if (config.upscaling == UpscaleMethod::Sgsr) {
            static std::atomic<bool> routeLogged = false;
            if (!routeLogged.exchange(true, std::memory_order_relaxed)) {
                log::info("[SGSR1][capture] caller_fbo={} capture_fbo={} capture_texture={} pingpong={} pingpong_fbo={} depth_stencil=renderbuffer input={}x{} output={}x{}",
                    callerFramebuffer, g_postProcessPipeline.sceneFramebuffer(),
                    g_postProcessPipeline.currentTexture(), g_postProcessPipeline.usesPingPong(),
                    g_postProcessPipeline.pingPongFramebuffer(),
                    internalWidth, internalHeight, outputWidth, outputHeight);
            }
        }

        bv::render::RenderTarget const callerTarget{
            static_cast<GLuint>(callerFramebuffer),
            outputViewport[0],
            outputViewport[1],
            outputWidth,
            outputHeight,
        };

#ifdef GEODE_IS_ANDROID
        g_renderGpuProfiler.beginFrame();
        g_renderGpuProfiler.beginCapture();
#endif
        g_postProcessPipeline.beginSceneCapture();
        g_isSceneCaptureActive = true;
        g_captureWidth = internalWidth;
        g_captureHeight = internalHeight;
        g_captureFullWidth = width;
        g_captureFullHeight = height;

        bool armAsrJitterApplied = false;
        if (config.upscaling == UpscaleMethod::ArmAsr) {
            auto* director = CCDirector::get();
            auto const sceneToken = director ? director->getRunningScene() : nullptr;
            bool const runtimeReady = g_armAsrRuntime.prepare(
                internalWidth, internalHeight, outputWidth, outputHeight, sceneToken);
            // Do not jitter the first frame: it establishes valid motion/depth
            // history. Start temporal dispatch only after both sidecars exist.
            if (runtimeReady && director && g_motionVectorSidecar.valid() &&
                g_depthProxyRenderer.fsrDepthTexture() != 0) {
                float jitterX = 0.f, jitterY = 0.f;
                if (g_armAsrRuntime.nextJitter(jitterX, jitterY)) {
                    auto const winSize = director->getWinSize();
                    auto const translateX = jitterX * winSize.width / internalWidth;
                    auto const translateY = -jitterY * winSize.height / internalHeight;
                    kmGLMatrixMode(KM_GL_MODELVIEW);
                    kmGLPushMatrix();
                    kmGLTranslatef(translateX, translateY, 0.f);
                    visitNext();
                    kmGLPopMatrix();
                    armAsrJitterApplied = true;
                }
                else {
                    visitNext();
                }
            }
            else {
                visitNext();
            }
        }
        else {
            visitNext();
        }
        g_isSceneCaptureActive = false;
        // Generate a separate alpha-aware 2D depth proxy only when temporal
        // input capture is active. Motion-vector history is not modified.
        if (g_motionHistoryFrameActive) {
            const bool motionCaptured =
                g_motionVectorSidecar.render(g_motionVectorHistory, internalWidth, internalHeight);
            if (!motionCaptured &&
                !g_sgsr2MotionCaptureFailureLogged.exchange(true, std::memory_order_relaxed)) {
                log::warn("[SGSR2] Motion-vector sidecar capture failed at {}x{}",
                    internalWidth, internalHeight);
            }
        }
        if (g_depthProxyFrameActive) {
            const bool depthCaptured =
                g_depthProxyRenderer.render(g_depthProxyHistory, internalWidth, internalHeight);
            if (!depthCaptured &&
                !g_sgsr2DepthCaptureFailureLogged.exchange(true, std::memory_order_relaxed)) {
                log::warn("[SGSR2] Depth-proxy capture failed at {}x{}",
                    internalWidth, internalHeight);
            }
        }
        // The game has finished using the capture target's depth/stencil.
        // Upscaling samples only its color texture, so discard depth/stencil
        // now to avoid storing tile-local attachment data on mobile GPUs.
        bv::render::gl::discardFramebufferAttachment(
            GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT
        );
#ifdef GEODE_IS_ANDROID
        g_renderGpuProfiler.endCapture();
        if (!needsPresentation) g_renderGpuProfiler.finishWithoutUpscale();
#endif

        {
            bv::render::PostProcessStateGuard postSceneState;
            glDisable(GL_BLEND);
            glDisable(GL_DEPTH_TEST);
            glDisable(GL_STENCIL_TEST);
            glDisable(GL_SCISSOR_TEST);
            glDisable(GL_CULL_FACE);
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            g_postProcessPipeline.bindQuad();

            if (effectCount > 0) {
                renderEffects(
                    config,
                    config.cas ? g_casSharpness.load(std::memory_order_relaxed) : 0.f,
                    callerTarget,
                    needsPresentation
                );
            }

            if (needsPresentation) {
                auto const sourceTexture = g_postProcessPipeline.currentTexture();
#ifdef GEODE_IS_ANDROID
                g_renderGpuProfiler.beginUpscale();
#endif
                {
                    glActiveTexture(GL_TEXTURE0);
                    glBindTexture(GL_TEXTURE_2D, sourceTexture);

                    // Filtering is configured once when the render key changes.
                    glBindFramebuffer(GL_FRAMEBUFFER, callerTarget.framebuffer);
                    glViewport(callerTarget.x, callerTarget.y, callerTarget.width, callerTarget.height);

                    if (needsDownsample) {
                        g_ssaaRenderer.apply(sourceTexture);
                    }
                    else if (config.upscaling == UpscaleMethod::Fsr) {
                        g_fsrRenderer.apply(sourceTexture, g_upscaleSharpness.load(std::memory_order_relaxed));
                    }
                    else if (config.upscaling == UpscaleMethod::FsrLite) {
                        g_fsrLiteRenderer.apply(sourceTexture, g_upscaleSharpness.load(std::memory_order_relaxed));
                    }
                    else if (config.upscaling == UpscaleMethod::UltraScaleUer) {
                        auto const sharpness = g_upscaleSharpness.load(std::memory_order_relaxed);
                        if (!g_uerApplyLogged.exchange(true, std::memory_order_relaxed)) {
                            log::info("[UltraScale UER] APPLY reached; input {}x{}, output {}x{}, sharpness {:.2f}",
                                internalWidth, internalHeight, outputWidth, outputHeight, sharpness);
                        }
                        if (!g_uerSpdRenderer.apply(sourceTexture, internalWidth, internalHeight, sharpness)) {
                            if (!g_uerSpdFallbackLogged.exchange(true, std::memory_order_relaxed)) {
                                log::warn("[UltraScale UER 2.0] Multi-scale dispatch failed; switching to legacy UER");
                            }
                            g_ultraScaleUerRenderer.apply(sourceTexture, sharpness);
                        }
                    }
                    else if (config.upscaling == UpscaleMethod::Nis) {
                        if (!g_nisRenderer.apply(
                            sourceTexture, internalWidth, internalHeight, outputWidth, outputHeight,
                            g_upscaleSharpness.load(std::memory_order_relaxed)
                        )) {
                            g_renderScaleRenderer.apply(
                                sourceTexture, g_upscaleSharpness.load(std::memory_order_relaxed)
                            );
                        }
                    }
                    else if (config.upscaling == UpscaleMethod::Sgsr2) {
                        const bool motionReady = g_motionVectorSidecar.valid();
                        const bool depthReady = g_depthProxyRenderer.valid();
                        auto const sgsr2Texture = (motionReady && depthReady) ?
                            g_sgsr2Renderer.apply(
                                sourceTexture, g_depthProxyRenderer.depthStencilTexture(),
                                g_motionVectorSidecar.texture(),
                                internalWidth, internalHeight, outputWidth, outputHeight
                            ) : 0;
                        if (sgsr2Texture) {
                            g_renderScaleRenderer.apply(sgsr2Texture, g_upscaleSharpness.load(std::memory_order_relaxed));
                        }
                        else {
                            if (!g_sgsr2FallbackLogged.exchange(true, std::memory_order_relaxed)) {
                                log::warn("[SGSR2] Temporal pass fallback: motion_valid={} depth_valid={} motion_texture={} depth_texture={} input={}x{} output={}x{}",
                                    motionReady, depthReady, g_motionVectorSidecar.texture(),
                                    g_depthProxyRenderer.depthStencilTexture(),
                                    internalWidth, internalHeight, outputWidth, outputHeight);
                            }
                            g_renderScaleRenderer.apply(sourceTexture, g_upscaleSharpness.load(std::memory_order_relaxed));
                        }
                    }
                    else if (config.upscaling == UpscaleMethod::ArmAsr) {
                        const bool inputsReady = armAsrJitterApplied &&
                            g_motionVectorSidecar.valid() && g_depthProxyRenderer.valid() &&
                            g_depthProxyRenderer.fsrDepthTexture() != 0;
                        auto const asrTexture = inputsReady ? g_armAsrRuntime.dispatch(
                            sourceTexture, g_depthProxyRenderer.fsrDepthTexture(),
                            g_motionVectorSidecar.texture(), g_depthProxyRenderer.reactiveTexture(),
                            g_upscaleSharpness.load(std::memory_order_relaxed)
                        ) : 0;
                        if (asrTexture) {
                            g_renderScaleRenderer.apply(
                                asrTexture, g_upscaleSharpness.load(std::memory_order_relaxed));
                        }
                        else {
                            g_renderScaleRenderer.apply(
                                sourceTexture, g_upscaleSharpness.load(std::memory_order_relaxed));
                        }
                    }
                    else if (config.upscaling == UpscaleMethod::Mwsr) {
                        if (!g_mwsrRenderer.apply(
                            sourceTexture, internalWidth, internalHeight, outputWidth, outputHeight,
                            g_mwsrChroma444.load(std::memory_order_relaxed),
                            g_upscaleSharpness.load(std::memory_order_relaxed)
                        )) {
                            g_renderScaleRenderer.apply(sourceTexture, g_upscaleSharpness.load(std::memory_order_relaxed));
                        }
                    }
                    else if (config.upscaling == UpscaleMethod::Sgsr) {
                        if (!g_sgsrRenderer.apply(
                            sourceTexture, internalWidth, internalHeight, outputWidth, outputHeight,
                            g_sgsrOperationMode.load(std::memory_order_relaxed),
                            g_upscaleSharpness.load(std::memory_order_relaxed)
                        )) {
                            g_renderScaleRenderer.apply(sourceTexture, g_upscaleSharpness.load(std::memory_order_relaxed));
                        }
                    }
                    else {
                        g_renderScaleRenderer.apply(sourceTexture, g_upscaleSharpness.load(std::memory_order_relaxed));
                    }


                }

#ifdef GEODE_IS_ANDROID
                g_renderGpuProfiler.endUpscale();
#endif
            }
        }
        glBindFramebuffer(GL_FRAMEBUFFER, callerTarget.framebuffer);
        glViewport(callerTarget.x, callerTarget.y, callerTarget.width, callerTarget.height);
        g_failedPostProcessKey.reset();
    }

} // namespace

#ifdef GEODE_IS_ANDROID
namespace {
    std::atomic<bool> g_eglSwapHookReached = false;
    std::atomic<bool> g_eglSwapContextMismatchLogged = false;
    std::atomic<bool> g_eglPresentationDiagnosticsLogged = false;
    std::atomic<bool> g_eglPresentationTimeUnavailableLogged = false;
    std::atomic<bool> g_generatedSwapAcceptedLogged = false;
    std::atomic<bool> g_afmeEnabled = false;
    std::atomic<bool> g_glesFg3Enabled = false;
    std::atomic<int> g_glesMultiFgMultiplier = 2;
    using QcomFrameExtrapolate = void (*)(GLuint, GLuint, GLuint, GLfloat);
    QcomFrameExtrapolate g_qcomFrameExtrapolate = nullptr;
    bool g_qcomFrameExtrapolateChecked = false;
    // Independent presentation smoothing: requests display-synchronized EGL swaps.
    // It does not enable or depend on frame generation.
    std::atomic<bool> g_fpsSmoothMotionEnabled = false;
    std::atomic<bool> g_cameraSmoothMotionEnabled = false;
    GJBaseGameLayer* g_cameraSmoothLayer = nullptr;
    CCPoint g_cameraSmoothPosition = { 0.f, 0.f };
    bool g_cameraSmoothInitialized = false;
    std::atomic<bool> g_smartFramePacingEnabled = false;
    std::atomic<bool> g_lowLatencyEnabled = false;
    EGLDisplay g_swapPolicyDisplay = EGL_NO_DISPLAY;
    EGLint g_appliedSwapInterval = -1;

    bool hasEglExtension(char const* extensions, std::string_view name) {
        if (!extensions || name.empty()) return false;
        std::string_view list(extensions);
        std::size_t position = 0;
        while ((position = list.find(name, position)) != std::string_view::npos) {
            auto const leftBoundary = position == 0 || list[position - 1] == ' ';
            auto const end = position + name.size();
            auto const rightBoundary = end == list.size() || list[end] == ' ';
            if (leftBoundary && rightBoundary) return true;
            position = end;
        }
        return false;
    }

    bool hasQcomFrameExtrapolation() {
        if (!g_qcomFrameExtrapolateChecked) {
            g_qcomFrameExtrapolateChecked = true;
            auto const extensions = reinterpret_cast<char const*>(glGetString(GL_EXTENSIONS));
            if (hasEglExtension(extensions, "GL_QCOM_frame_extrapolation")) {
                g_qcomFrameExtrapolate = reinterpret_cast<QcomFrameExtrapolate>(
                    eglGetProcAddress("glExtrapolateTex2DQCOM")
                );
            }
            log::info("[AFME 1.0] Qualcomm frame extrapolation {}",
                g_qcomFrameExtrapolate ? "available" : "not supported by this GLES driver");
        }
        return g_qcomFrameExtrapolate != nullptr;
    }

    bool supportsAndroidPresentationTime(EGLDisplay display) {
        static EGLDisplay cachedDisplay = EGL_NO_DISPLAY;
        static bool cachedAvailable = false;
        if (display != cachedDisplay) {
            cachedDisplay = display;
            auto const extensions = eglQueryString(display, EGL_EXTENSIONS);
            cachedAvailable =
                hasEglExtension(extensions, "EGL_ANDROID_presentation_time") &&
                eglGetProcAddress("eglPresentationTimeANDROID") != nullptr;
        }
        return display != EGL_NO_DISPLAY && cachedAvailable;
    }

    void logAndroidPresentationCapabilities(EGLDisplay display) {
        if (g_eglPresentationDiagnosticsLogged.exchange(true, std::memory_order_relaxed)) {
            return;
        }

        auto const extensions = eglQueryString(display, EGL_EXTENSIONS);
        auto const hasPresentationTime =
            hasEglExtension(extensions, "EGL_ANDROID_presentation_time");
        auto const hasFrameTimestamps =
            hasEglExtension(extensions, "EGL_ANDROID_get_frame_timestamps");
        auto const presentationTimeProc =
            eglGetProcAddress("eglPresentationTimeANDROID") != nullptr;
        auto const frameTimestampsProc =
            eglGetProcAddress("eglGetFrameTimestampsANDROID") != nullptr;

        log::info(
            "[FrameGeneration] EGL pacing capabilities: presentation-time extension={}, "
            "entry-point={}, frame-timestamps extension={}, entry-point={}",
            hasPresentationTime, presentationTimeProc,
            hasFrameTimestamps, frameTimestampsProc
        );
    }

    void applyAndroidSwapPolicy(EGLDisplay display) {
        bool const lowLatency = g_lowLatencyEnabled.load(std::memory_order_relaxed);
        bool const fpsSmoothMotion = g_fpsSmoothMotionEnabled.load(std::memory_order_relaxed);
        bool const smartFramePacing =
            g_smartFramePacingEnabled.load(std::memory_order_relaxed) &&
            supportsAndroidPresentationTime(display);
        bool const frameGeneration =
            (g_afmeEnabled.load(std::memory_order_relaxed) ||
             g_glesFg3Enabled.load(std::memory_order_relaxed)) &&
            supportsAndroidPresentationTime(display);
        // Frame generation submits a second buffer between real frames. It must
        // not wait for another full swap interval; EGL presentation timestamps
        // control when that buffer is eligible for display. Low Latency keeps
        // its existing precedence and also requests interval 0.
        // Generated-frame timestamp scheduling still requires interval 0.
        // Smart Frame Pacing uses timestamp scheduling for real frames; FPS Smooth Motion
        // remains the simple EGL-vsync option when Smart Frame Pacing is disabled.
        EGLint const requestedInterval = lowLatency || frameGeneration || smartFramePacing ? 0 :
            (fpsSmoothMotion ? 1 : -1);

        if (requestedInterval < 0) {
            if (g_appliedSwapInterval >= 0 && g_swapPolicyDisplay == display) {
                if (eglSwapInterval(display, 1) == EGL_TRUE) {
                    g_appliedSwapInterval = -1;
                    g_swapPolicyDisplay = EGL_NO_DISPLAY;
                    log::info("[Presentation] Restored default EGL swap interval");
                }
            }
            return;
        }

        if (g_swapPolicyDisplay == display && g_appliedSwapInterval == requestedInterval) {
            return;
        }
        if (eglSwapInterval(display, requestedInterval) == EGL_TRUE) {
            g_swapPolicyDisplay = display;
            g_appliedSwapInterval = requestedInterval;
            log::info("[Presentation] EGL swap interval set to {} ({})",
                requestedInterval,
                lowLatency ? "low-latency request" :
                (frameGeneration ? "frame-generation timestamp submission" :
                (smartFramePacing ? "Smart Frame Pacing timestamp scheduler" : "FPS Smooth Motion request")));
        }
        else {
            log::warn("[Presentation] eglSwapInterval({}) failed: {}",
                requestedInterval, eglGetError());
        }
    }

    class AndroidGpuTimer final {
    public:
        void begin() {
            initialize();
            if (!m_supported || m_active >= 0) return;
            poll();
            auto const index = m_next;
            if (m_pending[index]) return;
            m_beginQuery(0x88BF, m_queries[index]);
            m_active = static_cast<int>(index);
        }
        bool permanentlyDisabled() const { return m_permanentlyDisabled; }
        bool shouldInterpolate() {
            // If timer queries are unavailable, preserve the user-requested
            // behavior rather than guessing at GPU load. A device that fails
            // two measured probes is disabled for this GL context to avoid
            // repeatedly spending frames on work that misses its deadline.
            if (!m_supported) return true;
            if (m_permanentlyDisabled) return false;
            if (m_interpolationAllowed) return true;
            if (m_framesUntilProbe > 0) {
                --m_framesUntilProbe;
                return false;
            }
            // Associate the probe with this capture's own timer query. Do not
            // mistake a queued capture-only query for the probe result.
            if (m_active < 0) return false;
            m_probeQuery = m_active;
            m_interpolationAllowed = true;
            return true;
        }
        void abandonContext() {
            // Query names belong to the lost GL context; do not delete them in a replacement context.
            m_queries = {};
            m_pending = {};
            m_checked = false;
            m_supported = false;
            m_active = -1;
            m_next = 0;
            m_totalNs = 0;
            m_windowSamples = 0;
            m_lastAverageNs = 0;
            m_interpolationAllowed = true;
            m_framesUntilProbe = 0;
            m_probeQuery = -1;
            m_overBudgetCount = 0;
            m_permanentlyDisabled = false;
            m_genQueries = nullptr;
            m_deleteQueries = nullptr;
            m_beginQuery = nullptr;
            m_endQuery = nullptr;
            m_getQueryObjectuiv = nullptr;
            m_getQueryObjectui64v = nullptr;
        }
        void end() {
            if (m_active < 0) return;
            m_endQuery(0x88BF);
            m_pending[static_cast<std::size_t>(m_active)] = true;
            m_next = (static_cast<std::size_t>(m_active) + 1) % m_queries.size();
            m_active = -1;
        }
    private:
        using GenQueries = void (*)(GLsizei, GLuint*);
        using DeleteQueries = void (*)(GLsizei, GLuint const*);
        using BeginQuery = void (*)(GLenum, GLuint);
        using EndQuery = void (*)(GLenum);
        using GetQueryObjectuiv = void (*)(GLuint, GLenum, GLuint*);
        using GetQueryObjectui64v = void (*)(GLuint, GLenum, GLuint64*);
        void initialize() {
            if (m_checked) return;
            m_checked = true;
            auto const raw = reinterpret_cast<char const*>(glGetString(GL_EXTENSIONS));
            if (!raw || std::string_view(raw).find("GL_EXT_disjoint_timer_query") == std::string_view::npos) {
                log::info("[FrameGeneration][GPU] EXT_disjoint_timer_query unavailable; GPU timing disabled");
                return;
            }
            m_genQueries = reinterpret_cast<GenQueries>(eglGetProcAddress("glGenQueries" "EXT"));
            m_deleteQueries = reinterpret_cast<DeleteQueries>(eglGetProcAddress("glDeleteQueries" "EXT"));
            m_beginQuery = reinterpret_cast<BeginQuery>(eglGetProcAddress("glBeginQuery" "EXT"));
            m_endQuery = reinterpret_cast<EndQuery>(eglGetProcAddress("glEndQuery" "EXT"));
            m_getQueryObjectuiv = reinterpret_cast<GetQueryObjectuiv>(eglGetProcAddress("glGetQueryObjectuiv" "EXT"));
            m_getQueryObjectui64v = reinterpret_cast<GetQueryObjectui64v>(eglGetProcAddress("glGetQueryObjectui64v" "EXT"));
            if (!m_genQueries || !m_deleteQueries || !m_beginQuery || !m_endQuery ||
                !m_getQueryObjectuiv || !m_getQueryObjectui64v) {
                log::warn("[FrameGeneration][GPU] Timer-query entry points incomplete");
                return;
            }
            m_genQueries(static_cast<GLsizei>(m_queries.size()), m_queries.data());
            for (auto query : m_queries) {
                if (!query) {
                    if (m_queries[0]) m_deleteQueries(static_cast<GLsizei>(m_queries.size()), m_queries.data());
                    m_queries = {};
                    log::warn("[FrameGeneration][GPU] Unable to allocate timer queries");
                    return;
                }
            }
            m_supported = true;
            log::info("[FrameGeneration][GPU] Disjoint timer queries enabled");
        }
        void poll() {
            for (std::size_t i = 0; i < m_queries.size(); ++i) {
                if (!m_pending[i]) continue;
                GLuint available = GL_FALSE;
                m_getQueryObjectuiv(m_queries[i], 0x8867, &available);
                if (!available) continue;
                GLint disjoint = GL_FALSE;
                glGetIntegerv(0x8FBB, &disjoint);
                if (!disjoint) {
                    GLuint64 elapsedNs = 0;
                    m_getQueryObjectui64v(m_queries[i], 0x8866, &elapsedNs);
                    if (static_cast<int>(i) == m_probeQuery) {
                        m_probeQuery = -1;
                        if (elapsedNs > 4'000'000ULL) {
                            ++m_overBudgetCount;
                            m_interpolationAllowed = false;
                            if (m_overBudgetCount >= 2) {
                                m_permanentlyDisabled = true;
                                m_framesUntilProbe = 0;
                                log::warn("[FrameGeneration][GPU] disabled for this GL context after repeated over-budget probes ({} us)",
                                    elapsedNs / 1000);
                            }
                            else {
                                m_framesUntilProbe = 120;
                                log::warn("[FrameGeneration][GPU] over budget at {} us; one final probe after 120 frames",
                                    elapsedNs / 1000);
                            }
                        }
                        else {
                            m_overBudgetCount = 0;
                            m_totalNs = elapsedNs;
                            m_windowSamples = 1;
                        }
                    }
                    else if (m_interpolationAllowed) {
                        m_totalNs += elapsedNs;
                        ++m_windowSamples;
                        if (m_windowSamples >= 30) {
                            m_lastAverageNs = m_totalNs / m_windowSamples;
                            // A sustained over-budget average pauses interpolation.
                            // The next probe is allowed once; a second failure
                            // disables this expensive path until the GL context
                            // is recreated, preventing repeated GPU stalls.
                            if (m_lastAverageNs > 4'000'000ULL) {
                                ++m_overBudgetCount;
                                m_interpolationAllowed = false;
                                if (m_overBudgetCount >= 2) {
                                    m_permanentlyDisabled = true;
                                    m_framesUntilProbe = 0;
                                    log::warn("[FrameGeneration][GPU] disabled for this GL context after repeated over-budget averages ({} us)",
                                        m_lastAverageNs / 1000);
                                }
                                else {
                                    m_framesUntilProbe = 120;
                                    log::warn("[FrameGeneration][GPU] over budget at {} us; one final probe after 120 frames",
                                        m_lastAverageNs / 1000);
                                }
                            }
                            else {
                                m_overBudgetCount = 0;
                            }
                            m_totalNs = 0;
                            m_windowSamples = 0;
                        }
                    }
                }
                else if (static_cast<int>(i) == m_probeQuery) {
                    // A disjoint timer result is invalid; discard the probe and
                    // retry after the normal cooldown instead of trusting it.
                    m_probeQuery = -1;
                    m_interpolationAllowed = false;
                    m_framesUntilProbe = 120;
                }
                m_pending[i] = false;
            }
        }
        bool m_checked = false;
        bool m_supported = false;
        int m_active = -1;
        std::size_t m_next = 0;
        std::array<GLuint, 4> m_queries = {};
        std::array<bool, 4> m_pending = {};
        std::uint64_t m_totalNs = 0;
        std::uint32_t m_windowSamples = 0;
        std::uint64_t m_lastAverageNs = 0;
        std::uint32_t m_framesUntilProbe = 0;
        int m_probeQuery = -1;
        bool m_interpolationAllowed = true;
        std::uint32_t m_overBudgetCount = 0;
        bool m_permanentlyDisabled = false;
        GenQueries m_genQueries = nullptr;
        DeleteQueries m_deleteQueries = nullptr;
        BeginQuery m_beginQuery = nullptr;
        EndQuery m_endQuery = nullptr;
        GetQueryObjectuiv m_getQueryObjectuiv = nullptr;
        GetQueryObjectui64v m_getQueryObjectui64v = nullptr;
    };

    // Best-effort EGL_ANDROID_presentation_time scheduler. It estimates the
    // application's real-frame cadence and places a generated frame halfway
    // between real frames. If the extension is absent, normal EGL swap policy
    // remains the fallback; no CPU sleeps or glFinish calls are introduced.
    class AndroidPresentationScheduler final {
    public:
        void scheduleRealFrame(EGLDisplay display, EGLSurface surface, bool enabled) {
            if (!enabled || !initialize()) return;
            auto const now = std::chrono::steady_clock::now();
            if (display != m_display || surface != m_surface) {
                m_display = display;
                m_surface = surface;
                m_lastRealFrame = {};
                m_period = std::chrono::nanoseconds(16'666'667);
            }
            if (m_lastRealFrame != std::chrono::steady_clock::time_point{}) {
                auto const elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
                    now - m_lastRealFrame
                );
                if (elapsed >= std::chrono::milliseconds(5) &&
                    elapsed <= std::chrono::milliseconds(50)) {
                    m_period = (m_period * 7 + elapsed) / 8;
                }
            }
            // Keep the real-frame cadence on a gently advancing timestamp
            // timeline. A small bounded lead absorbs submission jitter without
            // queueing frames far into the future or sleeping the CPU.
            auto target = now + std::chrono::microseconds(500);
            if (m_realTarget != std::chrono::steady_clock::time_point{}) {
                auto const predicted = m_realTarget + m_period;
                auto const lead = predicted - now;
                if (lead > std::chrono::microseconds(200) &&
                    lead < std::chrono::milliseconds(2)) {
                    target = predicted;
                }
            }
            m_lastRealFrame = now;
            m_realTarget = target;
            submitTimestamp(display, surface, m_realTarget);
        }

        bool scheduleGeneratedFrame(EGLDisplay display, EGLSurface surface, bool enabled, float factor = 0.5f) {
            if (!enabled) return true;
            if (!m_presentationTime ||
                m_realTarget == std::chrono::steady_clock::time_point{}) return false;

            auto const clampedFactor = std::clamp(factor, 0.05f, 0.95f);
            auto const target = m_realTarget +
                std::chrono::duration_cast<std::chrono::steady_clock::duration>(m_period * clampedFactor);
            auto const earliest = std::chrono::steady_clock::now() +
                std::chrono::microseconds(500);
            // Never retime a late generated frame to an arbitrary later slot:
            // that creates uneven cadence and can collide with the next real frame.
            // Drop the generated frame instead; the already-swapped real frame wins.
            if (target <= earliest) return false;
            submitTimestamp(display, surface, target);
            return true;
        }

    private:
        using PresentationTime = EGLBoolean (EGLAPIENTRYP)(
            EGLDisplay, EGLSurface, EGLnsecsANDROID
        );

        bool initialize() {
            if (m_checked) return m_presentationTime != nullptr;
            m_checked = true;
            auto const display = eglGetCurrentDisplay();
            if (!supportsAndroidPresentationTime(display)) {
                log::warn("[Presentation] EGL_ANDROID_presentation_time unavailable; generated-frame presentation is disabled to protect real-frame pacing");
                return false;
            }
            m_presentationTime = reinterpret_cast<PresentationTime>(
                eglGetProcAddress("eglPresentationTimeANDROID")
            );
            if (!m_presentationTime) {
                log::warn("[Presentation] EGL presentation-time extension has no entry point");
                return false;
            }
            log::info("[Presentation] EGL presentation-time scheduler enabled");
            return true;
        }

        void submitTimestamp(
            EGLDisplay display, EGLSurface surface,
            std::chrono::steady_clock::time_point target
        ) {
            // Android's EGL extension uses CLOCK_MONOTONIC nanoseconds; Android
            // steady_clock is backed by the same monotonic clock.
            auto const timestamp = std::chrono::duration_cast<std::chrono::nanoseconds>(
                target.time_since_epoch()
            ).count();
            if (m_presentationTime(
                display, surface, static_cast<EGLnsecsANDROID>(timestamp)
            ) != EGL_TRUE && !m_warningLogged) {
                m_warningLogged = true;
                log::warn("[Presentation] eglPresentationTimeANDROID rejected a frame timestamp");
            }
        }

        bool m_checked = false;
        bool m_warningLogged = false;
        PresentationTime m_presentationTime = nullptr;
        EGLDisplay m_display = EGL_NO_DISPLAY;
        EGLSurface m_surface = EGL_NO_SURFACE;
        std::chrono::steady_clock::time_point m_lastRealFrame = {};
        std::chrono::steady_clock::time_point m_realTarget = {};
        std::chrono::nanoseconds m_period{16'666'667};
    };

    AndroidPresentationScheduler& androidPresentationScheduler() {
        static AndroidPresentationScheduler scheduler;
        return scheduler;
    }

    struct AndroidEglFenceApi {
        using CreateSync = EGLSyncKHR (EGLAPIENTRYP)(EGLDisplay, EGLenum, EGLint const*);
        using ClientWaitSync = EGLint (EGLAPIENTRYP)(EGLDisplay, EGLSyncKHR, EGLint, EGLTimeKHR);
        using DestroySync = EGLBoolean (EGLAPIENTRYP)(EGLDisplay, EGLSyncKHR);
        CreateSync createSync = nullptr;
        ClientWaitSync clientWaitSync = nullptr;
        DestroySync destroySync = nullptr;
        bool checked = false;
        void initialize() {
            if (checked) return;
            checked = true;
            auto const extensions = eglQueryString(eglGetCurrentDisplay(), EGL_EXTENSIONS);
            if (!extensions || !hasEglExtension(extensions, "EGL_KHR_fence_sync")) return;
            createSync = reinterpret_cast<CreateSync>(eglGetProcAddress("eglCreateSyncKHR"));
            clientWaitSync = reinterpret_cast<ClientWaitSync>(eglGetProcAddress("eglClientWaitSyncKHR"));
            destroySync = reinterpret_cast<DestroySync>(eglGetProcAddress("eglDestroySyncKHR"));
            if (!createSync || !clientWaitSync || !destroySync) {
                createSync = nullptr;
                clientWaitSync = nullptr;
                destroySync = nullptr;
            }
        }
    };
    AndroidEglFenceApi& androidEglFenceApi() {
        static AndroidEglFenceApi api;
        api.initialize();
        return api;
    }

    // Opt-in frame history keeps this experimental GPU path disabled by default.
    // Every real frame is submitted first; GLES FG 3.0 then inserts 1, 2, or 3
    // predictions for x2, x3, or x4 respectively. AFME remains a separate x2 path.
    class AndroidFrameHistory final {
    public:
        bool shouldGenerateOnThisInterval() const {
            // Stop frame capture as well as interpolation after repeated
            // over-budget probes; real-frame presentation then returns to the
            // ordinary EGL path with no extra copy workload.
            return !m_gpuTimer.permanentlyDisabled();
        }
        // Capture is intentionally limited to a GPU texture copy before the
        // real swap. Motion estimation and reconstruction run only afterwards.
        bool capture(EGLDisplay display, EGLSurface surface, EGLContext context) {
            if (context == EGL_NO_CONTEXT) return false;
            auto const cpuSubmitStart = std::chrono::steady_clock::now();

            EGLint width = 0;
            EGLint height = 0;
            if (eglQuerySurface(display, surface, EGL_WIDTH, &width) != EGL_TRUE ||
                eglQuerySurface(display, surface, EGL_HEIGHT, &height) != EGL_TRUE ||
                width <= 0 || height <= 0) {
                return false;
            }
            // A sync object from a lost context must not be polled through
            // the replacement display/context.
            if (m_context != EGL_NO_CONTEXT && m_context != context) {
                m_gpuFence = EGL_NO_SYNC_KHR;
            }
            if (!retirePreviousFence(display)) return false;

            if (m_context != context) {
                // GL names from a lost context are invalid in the new context.
                m_textures = {};
                m_width = 0;
                m_height = 0;
                m_writeIndex = 0;
                m_validFrames = 0;
                m_interpolator.abandonContext();
                g_motionVectorSidecar.abandonContext();
                m_gpuTimer.abandonContext();
                m_context = context;
                m_maxTextureSize = 0;
            }
            // GL_MAX_TEXTURE_SIZE is invariant for a live context; cache it
            // rather than issuing a synchronous driver query on every swap.
            if (m_maxTextureSize <= 0) {
                glGetIntegerv(GL_MAX_TEXTURE_SIZE, &m_maxTextureSize);
            }
            if (m_maxTextureSize <= 0 || width > m_maxTextureSize || height > m_maxTextureSize) {
                return false;
            }

            if (width != m_width || height != m_height) {
                if (m_textures[0] || m_textures[1]) {
                    glDeleteTextures(static_cast<GLsizei>(m_textures.size()), m_textures.data());
                }
                m_textures = {};
                m_width = 0;
                m_height = 0;
                m_writeIndex = 0;
                m_validFrames = 0;
                m_interpolator.reset();
            }

            GLint previousFramebuffer = 0;
            GLint previousActiveTexture = GL_TEXTURE0;
            glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previousFramebuffer);
            glGetIntegerv(GL_ACTIVE_TEXTURE, &previousActiveTexture);
            glActiveTexture(GL_TEXTURE0);
            GLint previousTexture = 0;
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);

            if (!m_textures[0] && !m_textures[1]) {
                glGenTextures(static_cast<GLsizei>(m_textures.size()), m_textures.data());
                if (!m_textures[0] || !m_textures[1]) {
                    if (m_textures[0] || m_textures[1]) {
                        glDeleteTextures(static_cast<GLsizei>(m_textures.size()), m_textures.data());
                    }
                    m_textures = {};
                }
                else {
                    for (auto texture : m_textures) {
                        glBindTexture(GL_TEXTURE_2D, texture);
                        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                        glTexImage2D(
                            GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0,
                            GL_RGBA, GL_UNSIGNED_BYTE, nullptr
                        );
                    }
                    m_width = width;
                    m_height = height;
                }
            }

            bool captured = false;
            if (m_textures[0] && m_textures[1] && m_width == width && m_height == height) {
                // The default framebuffer may be recycled by eglSwapBuffers,
                // so preserve the real frame before submitting that swap.
                glBindFramebuffer(GL_FRAMEBUFFER, 0);
                glBindTexture(GL_TEXTURE_2D, m_textures[m_writeIndex]);
                glCopyTexSubImage2D(
                    GL_TEXTURE_2D, 0, 0, 0, 0, 0, width, height
                );
                captured = true;
            }

            glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previousTexture));
            glActiveTexture(static_cast<GLenum>(previousActiveTexture));
            glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previousFramebuffer));

            if (captured) {
                m_writeIndex = 1 - m_writeIndex;
                m_previousIndex = m_writeIndex;
                m_currentIndex = 1 - m_writeIndex;
                if (m_validFrames < 2) ++m_validFrames;
            }

            ++m_profiledCaptures;
            auto const elapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - cpuSubmitStart
            ).count();
            m_cpuCaptureMicros += static_cast<std::uint64_t>(std::max<std::int64_t>(0, elapsedUs));
            if ((m_profiledCaptures % 120) == 0) {
                log::info(
                    "[FrameGeneration][CPU] avg pre-swap frame-copy overhead over 120 frames: {} us",
                    m_cpuCaptureMicros / 120
                );
                m_cpuCaptureMicros = 0;
            }
            return captured && m_validFrames == 2;
        }

        // Called only after the current real frame has successfully reached EGL.
        // This keeps the expensive motion search and reconstruction off the
        // critical path to the real-frame swap.
        bool generate(float factor = 0.5f) {
            if (m_validFrames < 2 || m_width <= 0 || m_height <= 0) return false;
            auto const cpuSubmitStart = std::chrono::steady_clock::now();
            m_gpuTimer.begin();

            bool generated = false;
            auto const previousIndex = m_writeIndex;
            auto const currentIndex = 1 - m_writeIndex;
            m_previousIndex = previousIndex;
            m_currentIndex = currentIndex;
            if (m_gpuTimer.shouldInterpolate() &&
                m_interpolator.prepare(m_width, m_height)) {
                // Build the sprite-motion sidecar after the real swap. Its CPU
                // vertices are streamed through a triple-buffered, fenced VBO;
                // unavailable vectors leave the image-based estimator as fallback.
                GLuint gameMotionTexture = 0;
                const bool armAsrOwnsMotionSidecar =
                    g_upscaleMethod.load(std::memory_order_relaxed) == UpscaleMethod::ArmAsr;
                if (!armAsrOwnsMotionSidecar &&
                    g_motionVectorSidecar.render(g_motionVectorHistory,
                        std::max<GLsizei>(1, m_width / 4), std::max<GLsizei>(1, m_height / 4)) &&
                    g_motionVectorSidecar.valid()) {
                    gameMotionTexture = g_motionVectorSidecar.texture();
                }
                if (m_interpolator.generate(
                    m_textures[previousIndex], m_textures[currentIndex], factor, gameMotionTexture
                )) {
                    generated = true;
                if (!m_pairLogged) {
                    m_pairLogged = true;
                    log::info("[FrameGeneration] Forward prediction generated after the real-frame swap");
                }
                }
                // The sidecar texture has been consumed by the interpolation
                // pass; it is rebuilt next frame, so its tile output is transient.
                if (!armAsrOwnsMotionSidecar) g_motionVectorSidecar.discardTransientOutput();
            }
            else if (!m_generationWarningLogged) {
                m_generationWarningLogged = true;
                log::warn("[FrameGeneration] Forward prediction skipped; the real frame has already been presented");
            }

            // Keep the GPU query open through the generated-frame draw;
            // otherwise the budget ignores the final presentation pass.
            if (!generated) m_gpuTimer.end();
            ++m_profiledGenerations;
            auto const elapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - cpuSubmitStart
            ).count();
            m_cpuGenerationMicros += static_cast<std::uint64_t>(std::max<std::int64_t>(0, elapsedUs));
            if ((m_profiledGenerations % 120) == 0) {
                log::info(
                    "[FrameGeneration][CPU] avg post-swap prediction submission over 120 frames: {} us",
                    m_cpuGenerationMicros / 120
                );
                m_cpuGenerationMicros = 0;
            }
            return generated;
        }

        bool presentAfmeFrame() {
            if (!g_qcomFrameExtrapolate || !m_textures[2] ||
                m_validFrames < 2 || m_width <= 0 || m_height <= 0 ||
                !m_interpolator.prepare(m_width, m_height)) return false;
            m_gpuTimer.begin();
            bool presented = false;
            {
                bv::render::GlStateGuard state;
                // AFME exposes a void entry point, so detect driver-side GL
                // failures before presenting its output texture. Otherwise a
                // failed extrapolation could display stale pixels as a frame.
                while (glGetError() != GL_NO_ERROR) {}
                g_qcomFrameExtrapolate(
                    m_textures[m_previousIndex], m_textures[m_currentIndex], m_textures[2],
                    0.5f // AFME 1.0 is fixed to one midpoint frame (x2).
                );
                auto const extrapolationError = glGetError();
                if (extrapolationError == GL_NO_ERROR) {
                    presented = m_interpolator.presentTexture(m_textures[2]);
                }
                else {
                    log::warn("[AFME 1.0] Qualcomm extrapolation failed with GL error 0x{:04x}",
                        static_cast<unsigned>(extrapolationError));
                }
            }
            m_gpuTimer.end();
            return presented;
        }

        bool presentGeneratedFrame() {
            auto const presented = m_interpolator.present();
            // Include the fullscreen presentation draw in the same measured
            // budget as motion estimation and reconstruction.
            m_gpuTimer.end();
            return presented;
        }
        void finishPresentation(EGLDisplay display) {
            createCompletionFence(display);
        }

    private:
        bool retirePreviousFence(EGLDisplay display) {
            if (m_gpuFence == EGL_NO_SYNC_KHR) return true;
            auto& api = androidEglFenceApi();
            if (!api.clientWaitSync || !api.destroySync) {
                m_gpuFence = EGL_NO_SYNC_KHR;
                return true;
            }
            auto const result = api.clientWaitSync(display, m_gpuFence, 0, 0);
            if (result == EGL_TIMEOUT_EXPIRED_KHR) return false;
            api.destroySync(display, m_gpuFence);
            m_gpuFence = EGL_NO_SYNC_KHR;
            if (result != EGL_CONDITION_SATISFIED_KHR) {
                log::warn("[FrameGeneration][Fence] Non-blocking poll failed; retaining same-context GL ordering");
            }
            return true;
        }
        void createCompletionFence(EGLDisplay display) {
            auto& api = androidEglFenceApi();
            if (!api.createSync) return;
            if (m_gpuFence != EGL_NO_SYNC_KHR && api.destroySync) {
                api.destroySync(display, m_gpuFence);
                m_gpuFence = EGL_NO_SYNC_KHR;
            }
            m_gpuFence = api.createSync(display, EGL_SYNC_FENCE_KHR, nullptr);
            if (m_gpuFence == EGL_NO_SYNC_KHR && !m_fenceWarningLogged) {
                m_fenceWarningLogged = true;
                log::warn("[FrameGeneration][Fence] Fence creation failed; no glFinish fallback will be used");
            }
        }
        std::uint64_t m_profiledCaptures = 0;
        std::uint64_t m_profiledGenerations = 0;
        std::uint64_t m_cpuCaptureMicros = 0;
        std::uint64_t m_cpuGenerationMicros = 0;
        std::array<GLuint, 3> m_textures = {};
        bv::render::FrameInterpolationRenderer m_interpolator;
        AndroidGpuTimer m_gpuTimer;
        EGLSyncKHR m_gpuFence = EGL_NO_SYNC_KHR;
        bool m_fenceWarningLogged = false;
        EGLContext m_context = EGL_NO_CONTEXT;
        EGLint m_width = 0;
        EGLint m_height = 0;
        GLint m_maxTextureSize = 0;
        std::size_t m_writeIndex = 0;
        std::size_t m_validFrames = 0;
        std::size_t m_previousIndex = 0;
        std::size_t m_currentIndex = 0;
        bool m_pairLogged = false;
        bool m_generationWarningLogged = false;
    };

        AndroidFrameHistory g_androidFrameHistory;
    EGLBoolean betterVisualsEglSwapBuffers(EGLDisplay display, EGLSurface surface) {
        // One-time, read-only capability probe for the experimental instancing path.
        // No renderer is enabled here; unsupported drivers remain on the stock Cocos path.
        static bool cpuLowOverheadProbeLogged = false;
        if (!cpuLowOverheadProbeLogged && eglGetCurrentContext() != EGL_NO_CONTEXT) {
            auto const caps = bv::render::probeCpuLowOverheadCapabilities();
            if (caps.checked) {
                cpuLowOverheadProbeLogged = true;
                log::info("[CPU Low Overhead] GLES3={}, instancedDraw={}, divisor={}, sync={}, EXT_buffer_storage={}, persistentMap={}, maxAttribs={}",
                    caps.gles3, caps.instancedDraw, caps.attributeDivisor, caps.syncObjects,
                    caps.extBufferStorage, caps.persistentMapping, caps.maxVertexAttributes);
                if (!caps.instancingReady()) {
                    log::warn("[CPU Low Overhead] Required instancing/sync entry points are unavailable; keeping Cocos rendering unchanged");
                }
            }
        }
        auto const context = eglGetCurrentContext();
        auto const currentDisplay = eglGetCurrentDisplay();
        auto const currentDrawSurface = eglGetCurrentSurface(EGL_DRAW);
        auto const isGamePresentationContext =
            context != EGL_NO_CONTEXT &&
            currentDisplay == display &&
            currentDrawSurface == surface;

        if (isGamePresentationContext) {
            applyAndroidSwapPolicy(display);
        }

        EGLBoolean result = EGL_FALSE;
        bool const glesRequested =
            isGamePresentationContext && g_glesFg3Enabled.load(std::memory_order_relaxed);
        // The two paths must never insert frames in the same swap interval.
        // Prefer GLES FG 3.0 when both toggles are enabled because it owns
        // the selectable x2/x3/x4 multiplier; AFME is the independent x2 fallback.
        bool const afmeRequested =
            isGamePresentationContext &&
            !glesRequested &&
            g_afmeEnabled.load(std::memory_order_relaxed) &&
            hasQcomFrameExtrapolation();
        bool const frameGenerationRequested =
            isGamePresentationContext &&
            (afmeRequested || glesRequested);
        bool const presentationTimeAvailable = supportsAndroidPresentationTime(display);
        bool const frameGenerationEnabled =
            frameGenerationRequested && presentationTimeAvailable &&
            g_androidFrameHistory.shouldGenerateOnThisInterval();
        if (frameGenerationRequested && !presentationTimeAvailable &&
            !g_eglPresentationTimeUnavailableLogged.exchange(true, std::memory_order_relaxed)) {
            log::error("[FrameGeneration] Cannot insert generated frames: EGL_ANDROID_presentation_time is unavailable on this display");
        }

        // The current real frame is always swapped first. Only after that
        // succeeds do we draw and swap the predicted frame. If prediction or
        // presentation fails, the real frame has already reached EGL and is
        // never delayed or replaced by a stale generated texture.
        bool const usePresentationScheduler =
            isGamePresentationContext &&
            ((g_smartFramePacingEnabled.load(std::memory_order_relaxed) &&
              !g_lowLatencyEnabled.load(std::memory_order_relaxed)) ||
             frameGenerationEnabled);

        if (frameGenerationEnabled) {
            bool const frameReady = g_androidFrameHistory.capture(display, surface, context);
            bool const generateOnThisInterval =
                g_androidFrameHistory.shouldGenerateOnThisInterval();
            androidPresentationScheduler().scheduleRealFrame(
                display, surface, usePresentationScheduler
            );

            // Submit the real frame first. GLES FG can then insert up to three
            // evenly spaced predictions: x2=1, x3=2, x4=3 synthetic frames.
            // AFME remains its independent single-frame x2 path.
            // TulipHook's ARM64 nested-call dispatch advances its per-thread chain index
            // so every generated swap reaches the next hook/original.
            EGLBoolean const realSwapResult = eglSwapBuffers(display, surface);
            result = realSwapResult;
            if (realSwapResult == EGL_TRUE && frameReady && generateOnThisInterval) {
                bool const useAfme = afmeRequested;
                int const requestedMultiplier = std::clamp(
                    g_glesMultiFgMultiplier.load(std::memory_order_relaxed), 2, 4);
                int const syntheticCount = useAfme ? 1 :
                    (glesRequested ? requestedMultiplier - 1 : 1);
                for (int i = 0; i < syntheticCount; ++i) {
                    // Distribute x4 at 0.25/0.50/0.75 (x3 at
                    // 0.333/0.667), keeping the real frame at factor 0.
                    float const factor = static_cast<float>(i + 1) /
                        static_cast<float>(syntheticCount + 1);
                    bool const generated = useAfme
                        ? g_androidFrameHistory.presentAfmeFrame()
                        : g_androidFrameHistory.generate(factor) &&
                          g_androidFrameHistory.presentGeneratedFrame();
                    if (!generated) {
                        log::warn("[FrameGeneration] Generated frame {} failed; keeping the already-presented real frame", i + 1);
                        break;
                    }
                    g_androidFrameHistory.finishPresentation(display);
                    if (!androidPresentationScheduler().scheduleGeneratedFrame(
                        display, surface, usePresentationScheduler, factor
                    )) {
                        log::warn("[FrameGeneration] Generated frame {} missed its presentation deadline", i + 1);
                        break;
                    }
                    EGLBoolean const generatedSwapResult = eglSwapBuffers(display, surface);
                    if (generatedSwapResult != EGL_TRUE) {
                        auto const error = eglGetError();
                        log::error("[FrameGeneration][Presentation] Generated buffer swap failed (EGL error 0x{:04x}); keeping the already-presented real frame",
                            static_cast<unsigned>(error));
                        break;
                    }
                    if (!g_generatedSwapAcceptedLogged.exchange(true, std::memory_order_relaxed)) {
                        log::info("[FrameGeneration][Presentation] EGL accepted the first generated-frame swap; physical display presentation still depends on SurfaceFlinger");
                    }
                }
            }
        }
        else {
            androidPresentationScheduler().scheduleRealFrame(
                display, surface, usePresentationScheduler
            );
            result = eglSwapBuffers(display, surface);
        }

        if (result == EGL_TRUE && isGamePresentationContext &&
            !g_eglSwapHookReached.exchange(true, std::memory_order_relaxed)) {
            log::info("[FrameGeneration] Android EGL swap reached on the active GL context");
        }
        if (result == EGL_TRUE && isGamePresentationContext) {
            logAndroidPresentationCapabilities(display);
        }
        if (result == EGL_TRUE && !isGamePresentationContext &&
            !g_eglSwapContextMismatchLogged.exchange(true, std::memory_order_relaxed)) {
            log::warn("[FrameGeneration] EGL swap observed without matching current GL context; frame processing remains disabled");
        }
        return result;
    }

    void installAndroidEglSwapHook() {
        auto const address = reinterpret_cast<void*>(eglSwapBuffers);
        if (!address) {
            log::warn("[FrameGeneration] eglSwapBuffers symbol is unavailable; presentation hook skipped");
            return;
        }

        auto result = Mod::get()->hook(
            address,
            &betterVisualsEglSwapBuffers,
            "Android eglSwapBuffers presentation probe",
            tulip::hook::TulipConvention::Cdecl
        );
        if (result.isErr()) {
            log::warn("[FrameGeneration] Unable to install EGL presentation hook: {}", result.unwrapErr());
            return;
        }
        log::info("[FrameGeneration] Android EGL presentation hook installed");
    }
}
#endif

$on_mod(Loaded) {
#ifdef GEODE_IS_ANDROID
    installAndroidEglSwapHook();
#endif
    bindBoolSetting("enabled", g_modEnabled);
    bindBoolSetting("enable-fun", g_funEnabled);
    bindBoolSetting("cpu-low-overhead-diagnostics", g_cpuAtlasDiagnosticsEnabled);
#ifdef GEODE_IS_ANDROID
    bindBoolSetting("afme-1-enabled", g_afmeEnabled);
    bindBoolSetting("gles-fg-3-enabled", g_glesFg3Enabled);
    bindStringSetting("gles-multi-fg", [](std::string_view value) {
        int const multiplier = value == "x4" ? 4 : (value == "x3" ? 3 : 2);
        g_glesMultiFgMultiplier.store(multiplier, std::memory_order_relaxed);
    });
    bindBoolSetting("fps-smooth-motion", g_fpsSmoothMotionEnabled);
    bindBoolSetting("camera-smooth-motion", g_cameraSmoothMotionEnabled);
    g_renderGpuProfiler.setEnabled(Mod::get()->getSettingValue<bool>("render-gpu-diagnostics"));
    listenForSettingChanges<bool>("render-gpu-diagnostics", [](bool enabled) {
        g_renderGpuProfiler.setEnabled(enabled);
    });
    bindBoolSetting("smart-frame-pacing-enabled", g_smartFramePacingEnabled);
    bindBoolSetting("low-latency-enabled", g_lowLatencyEnabled);
#endif

    auto applyFullScene = [](bool on) {
        g_fullSceneEnabled.store(on, std::memory_order_relaxed);
        if (g_sceneVisitHook) {
            (void)g_sceneVisitHook->toggle(on);
        }
        if (g_gameLayerVisitHook) {
            (void)g_gameLayerVisitHook->toggle(!on);
        }
    };
    applyFullScene(Mod::get()->getSettingValue<bool>("full-scene-effects"));
    listenForSettingChanges<bool>("full-scene-effects", applyFullScene);
    bindBoolSetting("upscaling-enabled", g_upscalingEnabled);
    bindDoubleSetting("render-scale", g_renderScale, 0.25f, 1.2f, 1.f);
    bindStringSetting("upscale-method", updateUpscaleMethod);
    bindStringSetting("upscale-quality-preset", updateUpscaleQualityPreset);
    bindBoolSetting("mwsr-chroma444", g_mwsrChroma444);
    bindStringSetting("sgsr-operation-mode", updateSgsrOperationMode);
    updateAntiAliasingMethod(Mod::get()->getSettingValue<std::string>("aa-method"));
    listenForSettingChanges<std::string>("aa-method", [](std::string value) {
        auto const wasSsaa = ssaaFactor(g_antiAliasingMethod.load(std::memory_order_relaxed)) > 1.f;
        updateAntiAliasingMethod(value);
        auto const isSsaa = ssaaFactor(g_antiAliasingMethod.load(std::memory_order_relaxed)) > 1.f;
        if (!wasSsaa && isSsaa) {
            showSsaaWarning();
        }
    });
    bindBoolSetting("cas-enabled", g_casEnabled);
    bindDoubleSetting("cas-sharpness", g_casSharpness, 0.f, 1.f, 0.f);
    bindDoubleSetting("upscale-sharpness", g_upscaleSharpness, 0.f, 1.f, 1.f);
    bindBoolSetting("bloom-enabled", g_bloomEnabled);
    bindDoubleSetting("bloom-threshold", g_bloomThreshold, 0.f, 1.f, 0.7f);
    bindDoubleSetting("bloom-intensity", g_bloomIntensity, 0.f, 1.5f, 0.3f);
    bindDoubleSetting("bloom-radius", g_bloomRadius, 0.f, 16.f, 8.f);
    bindBoolSetting("grayscale-enabled", g_grayscaleEnabled);
    bindBoolSetting("pixelate-enabled", g_pixelateEnabled);
    bindBoolSetting("invert-enabled", g_invertEnabled);
    bindBoolSetting("flip-enabled", g_flipEnabled);
    bindBoolSetting("dithering-enabled", g_ditheringEnabled);
    bindBoolSetting("vhs-enabled", g_vhsEnabled);
    bindBoolSetting("crt-enabled", g_crtEnabled);
}

class $modify(BetterVisualsDirectorHook, CCDirector) {
    void setProjection(ccDirectorProjection kProjection) {
        CCDirector::setProjection(kProjection);
        applyCaptureViewport();
    }

    void setViewport() {
        CCDirector::setViewport();
        applyCaptureViewport();
    }

};

#ifdef GEODE_IS_MOBILE
class $modify(BetterVisualsScissorHook, CCEGLViewProtocol) {
    void setFrameSize(float width, float height) {
        if (!g_applyingGameWindowFrameSize.load(std::memory_order_relaxed)) {
            auto const appliedScale = g_appliedGameWindowScale.load(std::memory_order_relaxed);
            auto const nativeWidth = g_nativeGameFrameWidth.load(std::memory_order_relaxed);
            auto const nativeHeight = g_nativeGameFrameHeight.load(std::memory_order_relaxed);
            auto const isScaledFrameEcho = appliedScale < 0.999f &&
                nativeWidth > 0.f && nativeHeight > 0.f &&
                std::abs(width - nativeWidth * appliedScale) <= 1.f &&
                std::abs(height - nativeHeight * appliedScale) <= 1.f;
            // Cocos or another hook may repeat the already-scaled frame size.
            // Do not mistake that echo for a new native size, or each resize
            // callback would multiply the scale again and progressively zoom.
            if (!isScaledFrameEcho) {
                g_nativeGameFrameWidth.store(width, std::memory_order_relaxed);
                g_nativeGameFrameHeight.store(height, std::memory_order_relaxed);
                g_appliedGameWindowScale.store(1.f, std::memory_order_relaxed);
                log::info("[RenderScale][GameWindow] native baseline updated={}x{}", width, height);
            }
            else {
                log::debug("[RenderScale][GameWindow] ignored scaled-frame echo={}x{} scale={:.3f}",
                    width, height, appliedScale);
            }
        }
        CCEGLViewProtocol::setFrameSize(width, height);
    }

    template <typename Handler>
    void dispatchScaledTouches(int num, int ids[], float xs[], float ys[], double timestamp, Handler&& handler) {
        if (num <= 0) {
            handler(num, ids, xs, ys, timestamp);
            return;
        }

        auto const frame = getFrameSize();
        auto const nativeWidth = g_nativeGameFrameWidth.load(std::memory_order_relaxed);
        auto const nativeHeight = g_nativeGameFrameHeight.load(std::memory_order_relaxed);
        auto const scaleX = nativeWidth > 0.f ? frame.width / nativeWidth : 1.f;
        auto const scaleY = nativeHeight > 0.f ? frame.height / nativeHeight : 1.f;

        if (std::abs(scaleX - 1.f) < 0.001f && std::abs(scaleY - 1.f) < 0.001f) {
            handler(num, ids, xs, ys, timestamp);
            return;
        }

        // Android reports touches in native surface coordinates, while
        // CCEGLViewProtocol divides by the now-scaled frame's scale factors.
        // Map each point into the scaled frame first so Cocos' normal
        // conversion produces the original logical UI coordinates.
        auto const viewport = getViewPortRect();
        std::vector<float> adjustedX(xs, xs + num);
        std::vector<float> adjustedY(ys, ys + num);
        for (int i = 0; i < num; ++i) {
            adjustedX[i] = viewport.origin.x + (xs[i] - viewport.origin.x) * scaleX;
            adjustedY[i] = viewport.origin.y + (ys[i] - viewport.origin.y) * scaleY;
        }
        handler(num, ids, adjustedX.data(), adjustedY.data(), timestamp);
    }

    void handleTouchesBegin(int num, int ids[], float xs[], float ys[], double timestamp) {
        dispatchScaledTouches(num, ids, xs, ys, timestamp,
            [this](int n, int* touchIds, float* touchX, float* touchY, double time) {
                CCEGLViewProtocol::handleTouchesBegin(n, touchIds, touchX, touchY, time);
            });
    }

    void handleTouchesMove(int num, int ids[], float xs[], float ys[], double timestamp) {
        dispatchScaledTouches(num, ids, xs, ys, timestamp,
            [this](int n, int* touchIds, float* touchX, float* touchY, double time) {
                CCEGLViewProtocol::handleTouchesMove(n, touchIds, touchX, touchY, time);
            });
    }

    void handleTouchesEnd(int num, int ids[], float xs[], float ys[], double timestamp) {
        dispatchScaledTouches(num, ids, xs, ys, timestamp,
            [this](int n, int* touchIds, float* touchX, float* touchY, double time) {
                CCEGLViewProtocol::handleTouchesEnd(n, touchIds, touchX, touchY, time);
            });
    }

    void handleTouchesCancel(int num, int ids[], float xs[], float ys[], double timestamp) {
        dispatchScaledTouches(num, ids, xs, ys, timestamp,
            [this](int n, int* touchIds, float* touchX, float* touchY, double time) {
                CCEGLViewProtocol::handleTouchesCancel(n, touchIds, touchX, touchY, time);
            });
    }

    void setScissorInPoints(float x, float y, float w, float h) {
        scaleCaptureScissor(x, y, w, h);
        CCEGLViewProtocol::setScissorInPoints(x, y, w, h);
    }
};
#endif

#ifdef GEODE_IS_WINDOWS
class $modify(BetterVisualsEGLViewHook, CCEGLView) {
    void setViewPortInPoints(float x, float y, float w, float h) {
        CCEGLView::setViewPortInPoints(x, y, w, h);
        applyCaptureViewport();
    }
};
#endif

class $modify(BetterVisualsGameLayer, GJBaseGameLayer) {
    static void onModify(auto& self) {
        if (!self.setHookPriorityPre("GJBaseGameLayer::visit", Priority::VeryLate)) {
            log::warn("Unable to set GJBaseGameLayer::visit hook priority");
        }
        if (auto hook = self.getHook("GJBaseGameLayer::visit")) {
            g_gameLayerVisitHook = hook.unwrap();
        }
    }

    void visit() {
        if (g_temporarilyDisabled.load(std::memory_order_relaxed) ||
            !g_modEnabled.load(std::memory_order_relaxed) ||
            g_fullSceneEnabled.load(std::memory_order_relaxed) || g_isSceneVisitActive ||
            static_cast<GJBaseGameLayer*>(this) != GJBaseGameLayer::get()) {
            teardownDisabledPostProcess();
            GJBaseGameLayer::visit();
            return;
        }

        g_isSceneVisitActive = true;
        renderSceneWithPostProcessing([this] {
            GJBaseGameLayer::visit();
        });
        g_isSceneVisitActive = false;
    }
};

class $modify(BetterVisualsPlayLayerCameraHook, PlayLayer) {
    void updateCamera(float dt) {
#ifdef GEODE_IS_ANDROID
        if (!g_cameraSmoothMotionEnabled.load(std::memory_order_relaxed) ||
            static_cast<GJBaseGameLayer*>(this) != GJBaseGameLayer::get()) {
            if (g_cameraSmoothLayer == this) {
                g_cameraSmoothLayer = nullptr;
                g_cameraSmoothInitialized = false;
            }
            PlayLayer::updateCamera(dt);
            return;
        }

        auto const target = m_gameState.m_cameraPosition;
        if (g_cameraSmoothLayer != this) {
            g_cameraSmoothLayer = this;
            g_cameraSmoothPosition = target;
            g_cameraSmoothInitialized = true;
        }
        if (!g_cameraSmoothInitialized) {
            g_cameraSmoothPosition = target;
            g_cameraSmoothInitialized = true;
        }
        // Exponential smoothing is frame-rate independent. The original target
        // is restored after updateCamera so triggers and gameplay state remain intact.
        float const alpha = 1.f - std::exp(-std::max(dt, 0.f) * 18.f);
        g_cameraSmoothPosition.x += (target.x - g_cameraSmoothPosition.x) * alpha;
        g_cameraSmoothPosition.y += (target.y - g_cameraSmoothPosition.y) * alpha;
        m_gameState.m_cameraPosition = g_cameraSmoothPosition;
        PlayLayer::updateCamera(dt);
        m_gameState.m_cameraPosition = target;
#else
        PlayLayer::updateCamera(dt);
#endif
    }

};
 
// CCSpriteBatchNode bypasses child visit() calls, and updateTransform()
// only recalculates dirty sprites. Walk its stable descendants list after the
// batch visit so unchanged sprites remain present in the per-frame history too.
// This is CPU-side bookkeeping only; it does not touch atlas data or GL state.
class $modify(BetterVisualsSpriteScreenHistoryHook, CCSprite) {
    void draw() {
        if (!g_motionHistoryFrameActive) {
            CCSprite::draw();
            return;
        }

        // Capture the active scene matrices before the engine draw call. Some
        // Cocos draw paths push/pop their own matrix stack before returning.
        kmMat4 modelView{};
        kmMat4 projection{};
        kmMat4 modelViewProjection{};
        kmGLGetMatrix(KM_GL_MODELVIEW, &modelView);
        kmGLGetMatrix(KM_GL_PROJECTION, &projection);
        kmMat4Multiply(&modelViewProjection, &projection, &modelView);

        CCSprite::draw();
        g_motionVectorHistory.recordScreen(this, modelViewProjection.mat);
        if (g_upscaleMethod.load(std::memory_order_relaxed) == UpscaleMethod::Sgsr2 ||
            g_upscaleMethod.load(std::memory_order_relaxed) == UpscaleMethod::ArmAsr) {
            g_depthProxyHistory.recordScreen(this, modelViewProjection.mat);
        }
    }
};

class $modify(BetterVisualsBatchNodeHistoryHook, CCSpriteBatchNode) {
    void draw() {
        if (!g_motionHistoryFrameActive) {
            bool const diagnose = g_cpuAtlasDiagnosticsEnabled.load(std::memory_order_relaxed);
            auto const started = diagnose ? std::chrono::steady_clock::now() :
                std::chrono::steady_clock::time_point{};
            CCSpriteBatchNode::draw();
            if (diagnose) recordCpuAtlasBatchSample(this, started);
            return;
        }

        // Preserve the parent scene MVP before the batch draw changes/restores
        // matrix state. Atlas vertices are already expressed in batch space.
        kmMat4 modelView{};
        kmMat4 projection{};
        kmMat4 modelViewProjection{};
        kmGLGetMatrix(KM_GL_MODELVIEW, &modelView);
        kmGLGetMatrix(KM_GL_PROJECTION, &projection);
        kmMat4Multiply(&modelViewProjection, &projection, &modelView);

        // Let Cocos refresh dirty atlas quads first, then sample their current
        // vertex positions using the saved parent MVP.
        bool const diagnose = g_cpuAtlasDiagnosticsEnabled.load(std::memory_order_relaxed);
        auto const batchStarted = diagnose ? std::chrono::steady_clock::now() :
            std::chrono::steady_clock::time_point{};
        CCSpriteBatchNode::draw();
        if (diagnose) recordCpuAtlasBatchSample(this, batchStarted);
        auto* descendants = getDescendants();
        if (!descendants) return;
        bool const captureDepth =
            g_upscaleMethod.load(std::memory_order_relaxed) == UpscaleMethod::Sgsr2 ||
            g_upscaleMethod.load(std::memory_order_relaxed) == UpscaleMethod::ArmAsr;
        auto& depthSprites = g_depthSpritesScratch;
        if (captureDepth) {
            depthSprites.clear();
            if (depthSprites.capacity() < descendants->count()) {
                depthSprites.reserve(descendants->count());
            }
        }
        for (unsigned int i = 0; i < descendants->count(); ++i) {
            if (auto* sprite = geode::cast::typeinfo_cast<CCSprite*>(descendants->objectAtIndex(i))) {
                g_motionVectorHistory.recordScreen(sprite, modelViewProjection.mat);
                if (captureDepth) depthSprites.push_back(sprite);
            }
        }
        if (captureDepth) {
            // Atlas indices are the batch's actual quad submission order. Keep this
            // depth-only ordering separate so motion-vector extraction is unchanged.
            std::sort(depthSprites.begin(), depthSprites.end(),
                [](CCSprite* a, CCSprite* b) {
                    return a->getAtlasIndex() < b->getAtlasIndex();
                });
            for (auto* sprite : depthSprites) {
                g_depthProxyHistory.recordScreen(sprite, modelViewProjection.mat);
            }
        }
    }
};

class $modify(BetterVisualsSceneVisitHook, CCNode) {
    static void onModify(auto& self) {
        if (!self.setHookPriorityPre("cocos2d::CCNode::visit", Priority::VeryLate)) {
            log::warn("Unable to set CCNode::visit hook priority");
        }
        if (auto hook = self.getHook("cocos2d::CCNode::visit")) {
            g_sceneVisitHook = hook.unwrap();
        }
    }

    void visit() {
        auto* director = CCDirector::get();
        bool const isRunningScene = director &&
            static_cast<CCNode*>(this) == director->getRunningScene();
        bool captureForFrameGeneration = false;
#ifdef GEODE_IS_ANDROID
        captureForFrameGeneration = g_glesFg3Enabled.load(std::memory_order_relaxed) &&
            g_upscaleMethod.load(std::memory_order_relaxed) != UpscaleMethod::ArmAsr;
#endif
        auto const selectedUpscaler = g_upscaleMethod.load(std::memory_order_relaxed);
        // Arm ASR caches a context-creation failure for the current dimensions.
        // Do not keep building motion/depth sidecars when no ASR dispatch can
        // consume them; retry automatically after a resize/reset clears failure.
        bool const captureDepthFrame =
            selectedUpscaler == UpscaleMethod::Sgsr2 ||
            (selectedUpscaler == UpscaleMethod::ArmAsr && !g_armAsrRuntime.failed());
        if (isRunningScene && g_upscaleMethod.load(std::memory_order_relaxed) == UpscaleMethod::ArmAsr) {
            auto const sceneToken = director->getRunningScene();
            if (sceneToken != g_armAsrSceneToken) {
                // Reset before beginFrame() so the first sprites in the new
                // scene can establish a valid first history frame.
                g_armAsrSceneToken = sceneToken;
                g_motionVectorHistory.reset();
                g_motionVectorSidecar.reset();
            }
        }
        g_depthProxyFrameActive = isRunningScene && captureDepthFrame;
        bool const captureMotionFrame = isRunningScene &&
            (captureDepthFrame || captureForFrameGeneration);
        if (captureMotionFrame) {
            g_motionVectorHistory.beginFrame();
            if (captureDepthFrame) g_depthProxyHistory.beginFrame();
            g_motionHistoryFrameActive = true;
        }
        auto finishMotionFrame = [captureMotionFrame, captureDepthFrame] {
            if (captureMotionFrame) {
                g_motionVectorHistory.endFrame();
                g_motionHistoryFrameActive = false;
                g_depthProxyFrameActive = false;


            }
        };

        if (!g_fullSceneEnabled.load(std::memory_order_relaxed) ||
            g_temporarilyDisabled.load(std::memory_order_relaxed) ||
            !g_modEnabled.load(std::memory_order_relaxed) || g_isSceneVisitActive ||
            !isRunningScene) {
            teardownDisabledPostProcess();
            CCNode::visit();
            finishMotionFrame();
            return;
        }

        g_isSceneVisitActive = true;
        renderSceneWithPostProcessing([this] {
            CCNode::visit();
        });
        g_isSceneVisitActive = false;
        finishMotionFrame();
    }

    void onExit() {
        g_motionVectorHistory.erase(this);
        CCNode::onExit();
    }
};

#ifdef GEODE_IS_WINDOWS
class $modify(BetterVisualsEGLView, CCEGLView) {
    void toggleFullScreen(bool value, bool borderless, bool fix) {
        if (!g_temporarilyDisabled.exchange(true)) {
            resetRenderResources();
        }
        CCEGLView::toggleFullScreen(value, borderless, fix);
    }
};
#endif

class $modify(BetterVisualsMenuLayer, MenuLayer) {
    bool init() {
        if (!MenuLayer::init()) return false;

        if (g_temporarilyDisabled.load(std::memory_order_relaxed) &&
            !g_disablePopupShown.exchange(true)) {
            queueInMainThread([] {
                createQuickPopup(
                    "Better Visuals and FPS",
                    "Better Visuals and FPS temporary disabled.\n"
                    " Please restart the game to keep fullscreen/windowed mode.\n"
                    "Sorry for the inconvenience!",
                    "OK",
                    nullptr,
                    [](FLAlertLayer*, bool) {}
                );
            });
        }
        return true;
    }
};

#ifdef GEODE_IS_MOBILE
class $modify(BetterVisualsAppDelegate, AppDelegate) {
    void applicationDidEnterBackground() {
        resetRenderResources();
        AppDelegate::applicationDidEnterBackground();
    }
};
#endif
