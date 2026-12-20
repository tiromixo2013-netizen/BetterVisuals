#include <Geode/Geode.hpp>
#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>

#ifdef GEODE_IS_ANDROID
#include <GLES3/gl3.h>
#endif

using namespace geode::prelude;

namespace astc_live {

struct Report {
    std::atomic<std::uint64_t> inspected{0};
    std::atomic<std::uint64_t> converted{0};
    std::atomic<std::uint64_t> failed{0};
    std::atomic<std::uint64_t> fallback{0};
    std::atomic<std::uint64_t> sourceBytes{0};
    std::atomic<std::uint64_t> astcBytes{0};
    std::atomic<std::uint64_t> encodeNanoseconds{0};
};

static Report g_report;
static std::atomic<bool> g_astcSupported{false};
static std::atomic<bool> g_enabled{false};

bool hasExtension(std::string_view wanted) {
#ifdef GEODE_IS_ANDROID
    GLint count = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &count);
    for (GLint i = 0; i < count; ++i) {
        auto const* ext = reinterpret_cast<char const*>(glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(i)));
        if (ext && wanted == ext) return true;
    }
#else
    (void)wanted;
#endif
    return false;
}

void refreshCapabilities() {
    // ASTC LDR support is device/driver dependent; never assume support from
    // the GPU brand or Android version.
    g_astcSupported.store(
        hasExtension("GL_KHR_texture_compression_astc_ldr"),
        std::memory_order_release
    );
}

bool conversionMayRun() {
    return g_enabled.load(std::memory_order_acquire) &&
           g_astcSupported.load(std::memory_order_acquire);
}

void logReport() {
    auto const inspected = g_report.inspected.load();
    auto const converted = g_report.converted.load();
    auto const failed = g_report.failed.load();
    auto const fallback = g_report.fallback.load();
    auto const before = g_report.sourceBytes.load();
    auto const after = g_report.astcBytes.load();
    auto const ns = g_report.encodeNanoseconds.load();

    log::info(
        "[ASTC] inspected={}, converted={}, failed={}, fallback={}, "
        "source={} B, astc={} B, encode={} ms",
        inspected, converted, failed, fallback, before, after,
        static_cast<double>(ns) / 1'000'000.0
    );
}

} // namespace astc_live

$on_mod(Loaded) {
    astc_live::refreshCapabilities();
    astc_live::g_enabled.store(
        Mod::get()->getSettingValue<bool>("enabled"),
        std::memory_order_release
    );

    listenForSettingChanges<bool>("enabled", [](bool enabled) {
        astc_live::g_enabled.store(enabled, std::memory_order_release);
        if (!enabled) {
            // No texture mutation or persistent file changes are performed
            // by this foundation when the feature is disabled.
            astc_live::logReport();
        }
    });

    log::info(
        "[ASTC] runtime capability: {}",
        astc_live::g_astcSupported.load() ? "ASTC LDR supported" : "ASTC LDR unavailable"
    );
}
