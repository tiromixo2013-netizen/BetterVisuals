#include <Geode/Geode.hpp>
#include <Geode/modify/CCTexture2D.hpp>
#include <astcenc.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <string_view>
#include <thread>
#include <vector>

using namespace geode::prelude;

namespace astc_live {
constexpr GLenum kAstcRgba4x4 = 0x93B0; // GL_COMPRESSED_RGBA_ASTC_4x4_KHR
constexpr CCTexture2DPixelFormat kAstcPixelFormat = static_cast<CCTexture2DPixelFormat>(10);
constexpr size_t kMaxPixels = 2048u * 2048u;

struct Stats {
    std::atomic<uint64_t> inspected{0}, encoded{0}, uploaded{0}, failed{0}, skipped{0};
    std::atomic<uint64_t> cacheHits{0}, cacheMisses{0};
    std::atomic<uint64_t> sourceBytes{0}, astcBytes{0}, encodeNs{0};
} g_stats;

std::atomic<bool> g_enabled{false};
std::atomic<bool> g_report{true};
std::atomic<bool> g_workerBusy{false};
std::atomic<bool> g_cacheEnabled{true};

uint64_t cacheKey(std::vector<uint8_t> const& pixels, unsigned width, unsigned height) {
    // FNV-1a; include dimensions and a codec/config version in the key.
    uint64_t hash = 14695981039346656037ull;
    auto add = [&hash](uint8_t value) { hash ^= value; hash *= 1099511628211ull; };
    constexpr char version[] = "astcenc-5.4.0|ldr|4x4|pre-fastest|v1";
    for (char ch : version) add(static_cast<uint8_t>(ch));
    for (unsigned shift = 0; shift < 32; shift += 8) add(static_cast<uint8_t>(width >> shift));
    for (unsigned shift = 0; shift < 32; shift += 8) add(static_cast<uint8_t>(height >> shift));
    for (uint8_t value : pixels) add(value);
    return hash;
}

std::filesystem::path cachePath(std::string const& saveDir, uint64_t key) {
    std::ostringstream name;
    name << std::hex << std::setfill('0') << std::setw(16) << key << ".astc";
    return std::filesystem::path(saveDir) / "cache" / name.str();
}

bool readCache(std::filesystem::path const& path, size_t expected, std::vector<uint8_t>& data) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return false;
    auto const length = in.tellg();
    if (length < 0 || static_cast<uint64_t>(length) != expected) return false;
    data.resize(expected);
    in.seekg(0);
    return static_cast<bool>(in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(expected)));
}

void writeCache(std::filesystem::path const& path, std::vector<uint8_t> const& data) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) return;
    auto temp = path;
    temp += ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out || !out.write(reinterpret_cast<char const*>(data.data()), static_cast<std::streamsize>(data.size())))
            return;
    }
    std::filesystem::remove(path, ec);
    ec.clear();
    std::filesystem::rename(temp, path, ec);
    if (ec) {
        std::filesystem::remove(temp, ec);
    }
}

bool astcSupported() {
    // GLES2 extension-string query avoids conflicts with Cocos' Android GL remapping.
    auto const* extensions = reinterpret_cast<char const*>(glGetString(GL_EXTENSIONS));
    if (!extensions) return false;
    std::string_view list(extensions);
    constexpr std::string_view target = "GL_KHR_texture_compression_astc_ldr";
    size_t pos = 0;
    while ((pos = list.find(target, pos)) != std::string_view::npos) {
        bool const left = pos == 0 || list[pos - 1] == ' ';
        size_t const end = pos + target.size();
        bool const right = end == list.size() || list[end] == ' ';
        if (left && right) return true;
        pos = end;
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
    auto const inspected = g_stats.inspected.load();
    auto const encoded = g_stats.encoded.load();
    auto const uploaded = g_stats.uploaded.load();
    auto const failed = g_stats.failed.load();
    auto const skipped = g_stats.skipped.load();
    auto const hits = g_stats.cacheHits.load();
    auto const misses = g_stats.cacheMisses.load();
    auto const source = g_stats.sourceBytes.load();
    auto const compressed = g_stats.astcBytes.load();
    auto const elapsed = static_cast<double>(g_stats.encodeNs.load()) / 1'000'000.0;
    log::info("[ASTC] inspected={} encoded={} uploaded={} failed={} skipped={} cache-hit={} cache-miss={} src={}B astc={}B encode={}ms",
        inspected, encoded, uploaded, failed, skipped, hits, misses, source, compressed, elapsed);
    std::ostringstream out;
    out << "ASTC Live Converter report\n"
        << "inspected=" << inspected << "\nencoded=" << encoded
        << "\nuploaded=" << uploaded << "\nfailed=" << failed
        << "\nskipped=" << skipped << "\ncache_hits=" << hits
        << "\ncache_misses=" << misses << "\nsource_bytes=" << source
        << "\nastc_bytes=" << compressed << "\nencode_ms=" << elapsed << "\n";
    auto const reportPath = std::filesystem::path(Mod::get()->getSaveDir().string()) / "astc-report.txt";
    std::error_code ec;
    std::filesystem::create_directories(reportPath.parent_path(), ec);
    if (!ec) {
        std::ofstream file(reportPath, std::ios::trunc);
        if (file) file << out.str();
        else log::warn("[ASTC] Could not write report file.");
    }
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

        auto const saveDir = Mod::get()->getSaveDir().string();
        std::thread([retained = std::move(retained), pixels = std::move(pixels),
                     saveDir, width, height]() mutable {
            std::vector<uint8_t> astc;
            uint64_t elapsed = 0;
            auto const key = astc_live::cacheKey(pixels, width, height);
            auto const expectedBytes = ((width + 3u) / 4u) * ((height + 3u) / 4u) * 16u;
            auto const path = astc_live::cachePath(saveDir, key);
            if (astc_live::g_cacheEnabled.load() && astc_live::readCache(path, expectedBytes, astc)) {
                astc_live::g_stats.cacheHits.fetch_add(1);
            } else {
                if (astc_live::g_cacheEnabled.load()) astc_live::g_stats.cacheMisses.fetch_add(1);
                bool const encoded = astc_live::encodeRgba(pixels, width, height, astc, elapsed);
                astc_live::g_stats.encodeNs.fetch_add(elapsed);
                if (!encoded) {
                    astc_live::g_stats.failed.fetch_add(1);
                    astc_live::g_workerBusy.store(false);
                    return;
                }
                astc_live::g_stats.encoded.fetch_add(1);
                if (astc_live::g_cacheEnabled.load()) astc_live::writeCache(path, astc);
            }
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
                    // Cocos has no ASTC enum; expose a private sentinel through metadata accessors.
                    retained->m_ePixelFormat = astc_live::kAstcPixelFormat;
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
                    retained->m_ePixelFormat = kCCTexture2DPixelFormat_RGBA8888;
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

    unsigned int bitsPerPixelForFormat() {
        if (m_ePixelFormat == astc_live::kAstcPixelFormat) return 8;
        return CCTexture2D::bitsPerPixelForFormat();
    }

    unsigned int bitsPerPixelForFormat(CCTexture2DPixelFormat format) {
        if (format == astc_live::kAstcPixelFormat) return 8;
        return CCTexture2D::bitsPerPixelForFormat(format);
    }

    const char* stringForFormat() {
        if (m_ePixelFormat == astc_live::kAstcPixelFormat) return "ASTC 4x4 RGBA";
        return CCTexture2D::stringForFormat();
    }
};

$on_mod(Loaded) {
    astc_live::g_enabled.store(Mod::get()->getSettingValue<bool>("enabled"));
    astc_live::g_cacheEnabled.store(Mod::get()->getSettingValue<bool>("cache-enabled"));
    astc_live::g_report.store(Mod::get()->getSettingValue<bool>("report-enabled"));
    listenForSettingChanges<bool>("enabled", [](bool v) { astc_live::g_enabled.store(v, std::memory_order_release); });
    listenForSettingChanges<bool>("report-enabled", [](bool v) { astc_live::g_report.store(v, std::memory_order_release); });
    listenForSettingChanges<bool>("cache-enabled", [](bool v) { astc_live::g_cacheEnabled.store(v, std::memory_order_release); });
    log::info("[ASTC] CCTexture2D::initWithData hook active; conversion is OFF by default.");
}

$on_mod(DataSaved) {
    // Geode 5.x exposes DataSaved, not an Unloaded mod event.
    if (astc_live::g_report.load(std::memory_order_acquire)) astc_live::report();
}
