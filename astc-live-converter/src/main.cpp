#include <Geode/Geode.hpp>
#include <Geode/modify/CCTexture2D.hpp>
#include <astcenc.h>
#include <GLES3/gl3.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <thread>
#include <vector>

using namespace geode::prelude;

namespace astc_live {
constexpr GLenum kAstcRgba4x4 = 0x93B0; // GL_COMPRESSED_RGBA_ASTC_4x4_KHR
constexpr size_t kMaxPixels = 2048u * 2048u;

struct Stats {
    std::atomic<uint64_t> inspected{0}, encoded{0}, uploaded{0}, failed{0}, skipped{0};
    std::atomic<uint64_t> sourceBytes{0}, astcBytes{0}, encodeNs{0};
} g_stats;

std::atomic<bool> g_enabled{false};
std::atomic<bool> g_report{true};
std::atomic<bool> g_workerBusy{false};

bool astcSupported() {
    GLint count = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &count);
    for (GLint i = 0; i < count; ++i) {
        auto ext = reinterpret_cast<char const*>(glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(i)));
        if (ext && std::string_view(ext) == "GL_KHR_texture_compression_astc_ldr") return true;
    }
    return false;
}

bool encodeRgba(std::vector<uint8_t> const& rgba, unsigned width, unsigned height,
                std::vector<uint8_t>& output, uint64_t& elapsedNs) {
    astcenc_config config{};
    if (astcenc_config_init(ASTCENC_PRF_LDR, 4, 4, 1, ASTCENC_PRE_FASTEST, 0, &config) != ASTCENC_SUCCESS)
        return false;

    astcenc_context* context = nullptr;
    if (astcenc_context_alloc(&config, 1, &context, nullptr) != ASTCENC_SUCCESS || !context)
        return false;

    size_t const blocksX = (width + 3u) / 4u;
    size_t const blocksY = (height + 3u) / 4u;
    output.resize(blocksX * blocksY * 16u);

    void* slices[1] = { const_cast<uint8_t*>(rgba.data()) };
    astcenc_image image{};
    image.dim_x = width; image.dim_y = height; image.dim_z = 1;
    image.data_type = ASTCENC_TYPE_U8; image.data = slices;
    image.row_stride = static_cast<size_t>(width) * 4u;

    astcenc_swizzle swizzle{};
    swizzle.r = ASTCENC_SWZ_R; swizzle.g = ASTCENC_SWZ_G;
    swizzle.b = ASTCENC_SWZ_B; swizzle.a = ASTCENC_SWZ_A;

    auto const start = std::chrono::steady_clock::now();
    auto const result = astcenc_compress_image(context, &image, &swizzle,
                                                output.data(), output.size(), 0);
    elapsedNs = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now() - start).count());
    astcenc_context_free(context);
    if (result != ASTCENC_SUCCESS) { output.clear(); return false; }
    return true;
}

void report() {
    log::info("[ASTC] inspected={} encoded={} uploaded={} failed={} skipped={} src={}B astc={}B encode={}ms",
        g_stats.inspected.load(), g_stats.encoded.load(), g_stats.uploaded.load(),
        g_stats.failed.load(), g_stats.skipped.load(), g_stats.sourceBytes.load(),
        g_stats.astcBytes.load(), static_cast<double>(g_stats.encodeNs.load()) / 1'000'000.0);
}
}

struct $modify(ASTCLiveTexture2D, CCTexture2D) {
    bool initWithData(const void* data, CCTexture2DPixelFormat format,
                      unsigned int width, unsigned int height, const CCSize& contentSize) {
        // Preserve Cocos' original upload first. Any unsupported/failed path
        // leaves this uncompressed texture as the fallback.
        bool const ok = CCTexture2D::initWithData(data, format, width, height, contentSize);
        if (!ok || !data || !astc_live::g_enabled.load(std::memory_order_acquire)) return ok;

        if (format != kCCTexture2DPixelFormat_RGBA8888 || !width || !height ||
            static_cast<uint64_t>(width) * height > astc_live::kMaxPixels ||
            this->hasMipmaps() || !astc_live::astcSupported()) {
            astc_live::g_stats.skipped.fetch_add(1);
            return ok;
        }

        bool expected = false;
        if (!astc_live::g_workerBusy.compare_exchange_strong(expected, true)) {
            astc_live::g_stats.skipped.fetch_add(1);
            return ok;
        }

        size_t const byteCount = static_cast<size_t>(width) * height * 4u;
        std::vector<uint8_t> pixels(byteCount);
        std::memcpy(pixels.data(), data, byteCount);
        Ref<CCTexture2D> retained(this);
        astc_live::g_stats.inspected.fetch_add(1);
        astc_live::g_stats.sourceBytes.fetch_add(byteCount);

        std::thread([retained = std::move(retained), pixels = std::move(pixels), width, height]() mutable {
            std::vector<uint8_t> astc;
            uint64_t elapsed = 0;
            bool const encoded = astc_live::encodeRgba(pixels, width, height, astc, elapsed);
            astc_live::g_stats.encodeNs.fetch_add(elapsed);
            if (!encoded) {
                astc_live::g_stats.failed.fetch_add(1);
                astc_live::g_workerBusy.store(false);
                return;
            }
            astc_live::g_stats.encoded.fetch_add(1);
            astc_live::g_stats.astcBytes.fetch_add(astc.size());

            geode::queueInMainThread([retained = std::move(retained), astc = std::move(astc),
                                      pixels = std::move(pixels), width, height]() mutable {
                if (!astc_live::g_enabled.load(std::memory_order_acquire) ||
                    !retained || !astc_live::astcSupported()) {
                    astc_live::g_stats.skipped.fetch_add(1);
                    astc_live::g_workerBusy.store(false);
                    return;
                }

                GLint previous = 0;
                glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
                glBindTexture(GL_TEXTURE_2D, retained->getName());
                while (glGetError() != GL_NO_ERROR) {}
                glCompressedTexImage2D(GL_TEXTURE_2D, 0, astc_live::kAstcRgba4x4,
                    static_cast<GLsizei>(width), static_cast<GLsizei>(height), 0,
                    static_cast<GLsizei>(astc.size()), astc.data());
                GLenum const error = glGetError();
                glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previous));

                if (error == GL_NO_ERROR) {
                    astc_live::g_stats.uploaded.fetch_add(1);
                } else {
                    // Restore the original RGBA storage if the driver rejects ASTC.
                    // This keeps the original Cocos upload as the fallback path.
                    while (glGetError() != GL_NO_ERROR) {}
                    glBindTexture(GL_TEXTURE_2D, retained->getName());
                    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA,
                        static_cast<GLsizei>(width), static_cast<GLsizei>(height), 0,
                        GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
                    GLenum const restoreError = glGetError();
                    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previous));
                    astc_live::g_stats.failed.fetch_add(1);
                    if (restoreError != GL_NO_ERROR)
                        log::error("[ASTC] ASTC upload and RGBA restore both failed (GL error {}).", restoreError);
                }
                astc_live::g_workerBusy.store(false);
            });
        }).detach();
        return ok;
    }
};

$on_mod(Loaded) {
    astc_live::g_enabled.store(Mod::get()->getSettingValue<bool>("enabled"));
    astc_live::g_report.store(Mod::get()->getSettingValue<bool>("report-enabled"));
    listenForSettingChanges<bool>("enabled", [](bool v) { astc_live::g_enabled.store(v, std::memory_order_release); });
    listenForSettingChanges<bool>("report-enabled", [](bool v) { astc_live::g_report.store(v, std::memory_order_release); });
    log::info("[ASTC] CCTexture2D::initWithData hook active; conversion is OFF by default.");
}

$on_mod(Unloaded) {
    astc_live::g_enabled.store(false, std::memory_order_release);
    if (astc_live::g_report.load()) astc_live::report();
}
