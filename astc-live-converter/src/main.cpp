#include <Geode/Geode.hpp>
// Alpha silhouette mesh candidate experiment: rendering remains opt-in and unchanged.
#include <Geode/modify/CCTexture2D.hpp>
#include <Geode/modify/CCTextureCache.hpp>
#include <Geode/modify/CCSprite.hpp>
#include <Geode/modify/CCTextureAtlas.hpp>
#include <Geode/cocos/CCDirector.h>
#include <Geode/cocos/platform/CCImage.h>
#include <Geode/cocos/shaders/CCGLProgram.h>
#include <Geode/cocos/shaders/CCShaderCache.h>
#include <Geode/cocos/shaders/ccGLStateCache.h>
#include <astcenc.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <memory>
#include <sstream>
#include <string_view>
#include <thread>
#include <array>
#include <algorithm>
#include <vector>
#include <unordered_map>
#include <cstddef>
#include <cmath>

using namespace geode::prelude;

namespace astc_live {
constexpr GLenum kAstcRgba4x4 = 0x93B0; // GL_COMPRESSED_RGBA_ASTC_4x4_KHR
constexpr GLenum kAstcRgba6x6 = 0x93B4; // GL_COMPRESSED_RGBA_ASTC_6x6_KHR
constexpr CCTexture2DPixelFormat kAstc4x4PixelFormat = static_cast<CCTexture2DPixelFormat>(10);
constexpr CCTexture2DPixelFormat kAstc6x6PixelFormat = static_cast<CCTexture2DPixelFormat>(11);
constexpr size_t kMaxPixels = 2048u * 2048u;
constexpr double kSixBySixMaxEdgeRatio = 0.010;

struct Stats {
    std::atomic<uint64_t> inspected{0}, encoded{0}, uploaded{0}, failed{0}, skipped{0};
    std::atomic<uint64_t> cacheHits{0}, cacheMisses{0};
    std::atomic<uint64_t> uploaded4x4{0}, uploaded6x6{0};
    std::atomic<uint64_t> rgbaFallback{0}, rgbaOriginal{0}, skippedMipmap{0}, unsupported{0};
    std::atomic<uint64_t> sourceBytes{0}, astcBytes{0}, encodeNs{0};
    std::atomic<uint64_t> uiImageCalls{0}, uiImagePixels{0}, uiImageEstimatedBytes{0};
    std::atomic<uint64_t> fileImageCalls{0};
    std::atomic<uint64_t> fileImageUniquePathHashSlots{0};
    std::atomic<uint64_t> rgbaInitCalls{0}, rgbaInputBytes{0};
    std::atomic<uint64_t> astcGpuBytes{0}, rgbaFallbackInputBytes{0};
    std::atomic<uint64_t> uiImageRetainedReleased{0}, uiImageRetainedReleasedBytes{0};
    std::atomic<uint64_t> spriteDrawCalls{0}, spriteDrawsCulled{0};
    std::atomic<uint64_t> alphaProbeTextures{0}, alphaProbePixels{0}, alphaZeroPixels{0};
    std::atomic<uint64_t> alphaPartialPixels{0}, alphaBoundsPixels{0}, alphaBoundsSavedPixels{0};
    std::atomic<uint64_t> alphaEmptyTiles8x8{0}, alphaTotalTiles8x8{0};
    std::array<std::atomic<uint64_t>, 1024> filePathHashBits{};
} g_stats;

std::atomic<bool> g_enabled{false};
std::atomic<bool> g_report{true};
std::atomic<bool> g_workerBusy{false};
std::atomic<bool> g_cacheEnabled{true};
std::atomic<bool> g_adaptiveBlocks{true};
std::atomic<bool> g_renderCullingEnabled{true};
std::atomic<bool> g_alphaProbeEnabled{false};
std::atomic<bool> g_alphaMeshProbeEnabled{false};
std::atomic<bool> g_alphaMeshRenderEnabled{false};

struct MeshRect { float x0, y0, x1, y1; };
std::mutex g_meshMutex;
std::unordered_map<CCTexture2D*, std::shared_ptr<const std::vector<MeshRect>>> g_textureMeshes;
std::unordered_map<CCTexture2D*, bool> g_textureOpaque;
std::atomic<uint64_t> g_opaqueFastPathCandidates{0}, g_opaqueFastPathDraws{0};
std::atomic<uint64_t> g_meshDraws{0}, g_meshFallbacks{0}, g_meshVertices{0};
std::atomic<uint64_t> g_meshNoMap{0}, g_meshInvalidInput{0}, g_meshBatchNode{0};
std::atomic<uint64_t> g_meshRotated{0}, g_meshFlipped{0}, g_meshVertexModified{0};
std::atomic<uint64_t> g_meshDontDraw{0}, g_meshTrimmedRect{0}, g_meshMissingShader{0};
std::atomic<uint64_t> g_meshCandidateRects{0}, g_meshCandidateTriangles{0}, g_meshCandidateSavedQuads{0};
std::atomic<uint64_t> g_meshGrid8Selected{0}, g_meshGrid16Selected{0};
std::atomic<uint64_t> g_meshGrid16AreaSavedPermille{0};
std::atomic<uint64_t> g_meshAtlasSubrectDraws{0};
std::atomic<uint64_t> g_batchMeshDraws{0}, g_batchMeshFallbacks{0};
std::atomic<uint64_t> g_batchMeshQuads{0}, g_batchMeshVertices{0};
std::atomic<uint64_t> g_batchMeshHookCalls{0}, g_batchMeshOffsetCalls{0};
std::atomic<uint64_t> g_batchMeshEmptySkips{0}, g_batchMeshQuadsSkipped{0};
std::atomic<uint64_t> g_batchMeshLowBenefitFallbacks{0};

bool isSpriteOutsideVisibleArea(CCSprite* sprite) {
    if (!sprite) return false;
    auto* director = CCDirector::sharedDirector();
    if (!director) return false;

    auto const origin = director->getVisibleOrigin();
    auto const size = director->getVisibleSize();
    auto const bounds = sprite->boundingBox();

    // Deliberately conservative: keep sprites near the viewport so glows,
    // shader fringes, and partially visible effects are not clipped.
    constexpr float margin = 256.0f;
    auto const minX = origin.x - margin;
    auto const minY = origin.y - margin;
    auto const maxX = origin.x + size.width + margin;
    auto const maxY = origin.y + size.height + margin;

    return bounds.getMaxX() < minX || bounds.getMinX() > maxX ||
           bounds.getMaxY() < minY || bounds.getMinY() > maxY;
}

uint64_t cacheKey(uint8_t const* pixels, size_t byteCount, unsigned width, unsigned height, unsigned blockSize) {
    // FNV-1a; include dimensions and a codec/config version in the key.
    uint64_t hash = 14695981039346656037ull;
    auto add = [&hash](uint8_t value) { hash ^= value; hash *= 1099511628211ull; };
    constexpr char version[] = "astcenc-5.4.0|ldr|adaptive-4x4-6x6|pre-fastest|v2";
    for (char ch : version) add(static_cast<uint8_t>(ch));
    for (unsigned shift = 0; shift < 32; shift += 8) add(static_cast<uint8_t>(width >> shift));
    for (unsigned shift = 0; shift < 32; shift += 8) add(static_cast<uint8_t>(height >> shift));
    add(static_cast<uint8_t>(blockSize));
    for (size_t i = 0; i < byteCount; ++i) add(pixels[i]);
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

void probeAlphaCoverage(uint8_t const* rgba, unsigned width, unsigned height) {
    if (!rgba || !width || !height) return;
    uint64_t zero = 0, partial = 0;
    unsigned minX = width, minY = height, maxX = 0, maxY = 0;
    bool anyVisible = false;
    std::array<uint8_t, 64> occupiedTiles{};
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            uint8_t const alpha = rgba[(static_cast<size_t>(y) * width + x) * 4u + 3u];
            if (alpha == 0) { ++zero; continue; }
            if (alpha < 255) ++partial;
            anyVisible = true;
            minX = std::min(minX, x); minY = std::min(minY, y);
            maxX = std::max(maxX, x); maxY = std::max(maxY, y);
            unsigned const tx = std::min(7u, (x * 8u) / width);
            unsigned const ty = std::min(7u, (y * 8u) / height);
            occupiedTiles[ty * 8u + tx] = 1;
        }
    }
    uint64_t const pixels = static_cast<uint64_t>(width) * height;
    uint64_t boundsPixels = anyVisible
        ? static_cast<uint64_t>(maxX - minX + 1u) * static_cast<uint64_t>(maxY - minY + 1u)
        : 0;
    uint64_t occupied = 0;
    for (uint8_t tile : occupiedTiles) occupied += tile ? 1u : 0u;
    g_stats.alphaProbeTextures.fetch_add(1, std::memory_order_relaxed);
    g_stats.alphaProbePixels.fetch_add(pixels, std::memory_order_relaxed);
    g_stats.alphaZeroPixels.fetch_add(zero, std::memory_order_relaxed);
    g_stats.alphaPartialPixels.fetch_add(partial, std::memory_order_relaxed);
    g_stats.alphaBoundsPixels.fetch_add(boundsPixels, std::memory_order_relaxed);
    g_stats.alphaBoundsSavedPixels.fetch_add(pixels - boundsPixels, std::memory_order_relaxed);
    g_stats.alphaEmptyTiles8x8.fetch_add(64u - occupied, std::memory_order_relaxed);
    g_stats.alphaTotalTiles8x8.fetch_add(64u, std::memory_order_relaxed);
}


void probeAlphaMeshCandidate(uint8_t const* rgba, unsigned width, unsigned height) {
    if (!rgba || !width || !height) return;
    // Conservative 8x8 occupancy mesh candidate. A tile is retained if ANY
    // texel has alpha > 0, preserving antialiasing and soft-glow texels.
    std::array<uint8_t, 64> occupied{};
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            if (rgba[(static_cast<size_t>(y) * width + x) * 4u + 3u] == 0) continue;
            unsigned const tx = std::min(7u, (x * 8u) / width);
            unsigned const ty = std::min(7u, (y * 8u) / height);
            occupied[ty * 8u + tx] = 1;
        }
    }
    // Greedy rectangle cover of occupied tiles. This is candidate topology
    // only; rendering is intentionally unchanged until atlas/transform paths
    // and Cocos vertex submission are validated on-device.
    unsigned rectangles = 0;
    for (unsigned y = 0; y < 8; ++y) for (unsigned x = 0; x < 8; ++x) {
        if (!occupied[y * 8u + x]) continue;
        unsigned right = x;
        while (right + 1u < 8u && occupied[y * 8u + right + 1u]) ++right;
        unsigned bottom = y;
        bool extend = true;
        while (extend && bottom + 1u < 8u) {
            for (unsigned xx = x; xx <= right; ++xx)
                if (!occupied[(bottom + 1u) * 8u + xx]) { extend = false; break; }
            if (extend) ++bottom;
        }
        for (unsigned yy = y; yy <= bottom; ++yy)
            for (unsigned xx = x; xx <= right; ++xx)
                occupied[yy * 8u + xx] = 0;
        ++rectangles;
    }
    g_meshCandidateRects.fetch_add(rectangles, std::memory_order_relaxed);
    g_meshCandidateTriangles.fetch_add(static_cast<uint64_t>(rectangles) * 2u, std::memory_order_relaxed);
    g_meshCandidateSavedQuads.fetch_add(rectangles < 32u ? 32u - rectangles : 0u, std::memory_order_relaxed);
}

bool isFullyOpaqueRgba(uint8_t const* rgba, unsigned width, unsigned height) {
    if (!rgba || !width || !height) return false;
    size_t const pixels = static_cast<size_t>(width) * height;
    for (size_t i = 0; i < pixels; ++i)
        if (rgba[i * 4u + 3u] != 255u) return false;
    return true;
}

std::vector<MeshRect> buildAlphaMesh(uint8_t const* rgba, unsigned width, unsigned height) {
    // Scan the source once at 16x16 resolution. The 8x8 occupancy map is
    // derived from it, so no alpha>0 texel can be lost by either candidate.
    std::array<uint8_t, 256> occupied16{};
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            if (rgba[(static_cast<size_t>(y) * width + x) * 4u + 3u] == 0) continue;
            unsigned const tx = std::min(15u, (x * 16u) / width);
            unsigned const ty = std::min(15u, (y * 16u) / height);
            occupied16[ty * 16u + tx] = 1;
        }
    }

    std::array<uint8_t, 64> occupied8{};
    for (unsigned y = 0; y < 8; ++y) for (unsigned x = 0; x < 8; ++x) {
        for (unsigned yy = 0; yy < 2; ++yy)
            for (unsigned xx = 0; xx < 2; ++xx)
                occupied8[y * 8u + x] |= occupied16[(y * 2u + yy) * 16u + x * 2u + xx];
    }

    auto buildGrid = [](auto occupied, unsigned gridSize, double& coveredArea) {
        std::vector<MeshRect> result;
        result.reserve(gridSize * 2u);
        uint64_t coveredCells = 0;
        for (unsigned y = 0; y < gridSize; ++y) for (unsigned x = 0; x < gridSize; ++x) {
            if (!occupied[y * gridSize + x]) continue;
            unsigned right = x;
            while (right + 1u < gridSize && occupied[y * gridSize + right + 1u]) ++right;
            unsigned bottom = y;
            bool extend = true;
            while (extend && bottom + 1u < gridSize) {
                for (unsigned xx = x; xx <= right; ++xx)
                    if (!occupied[(bottom + 1u) * gridSize + xx]) { extend = false; break; }
                if (extend) ++bottom;
            }
            for (unsigned yy = y; yy <= bottom; ++yy)
                for (unsigned xx = x; xx <= right; ++xx) occupied[yy * gridSize + xx] = 0;
            coveredCells += static_cast<uint64_t>(right - x + 1u) * (bottom - y + 1u);
            float const inv = 1.0f / static_cast<float>(gridSize);
            result.push_back({x * inv, 1.0f - (bottom + 1u) * inv,
                              (right + 1u) * inv, 1.0f - y * inv});
        }
        coveredArea = static_cast<double>(coveredCells) /
            static_cast<double>(gridSize * gridSize);
        return result;
    };

    double area8 = 0.0, area16 = 0.0;
    auto mesh8 = buildGrid(occupied8, 8u, area8);
    auto mesh16 = buildGrid(occupied16, 16u, area16);

    // Fully transparent texture: an empty mesh means the sprite can be skipped.
    if (mesh8.empty()) return {};
    // Use finer tile culling only when it reduces covered area without adding
    // rectangles. Keep geometry bounded: if the silhouette is fragmented,
    // submit one conservative alpha-bounds quad instead of dozens of triangles.
    std::vector<MeshRect> selected;
    if (mesh16.size() <= mesh8.size() && area16 < area8) {
        g_meshGrid16Selected.fetch_add(1, std::memory_order_relaxed);
        auto const saved = static_cast<uint64_t>(
            std::max(0.0, (area8 - area16) * 1000.0));
        g_meshGrid16AreaSavedPermille.fetch_add(saved, std::memory_order_relaxed);
        selected = std::move(mesh16);
    } else {
        g_meshGrid8Selected.fetch_add(1, std::memory_order_relaxed);
        selected = std::move(mesh8);
    }
    if (selected.size() > 8u) {
        float minX = 1.0f, minY = 1.0f, maxX = 0.0f, maxY = 0.0f;
        for (auto const& r : selected) {
            minX = std::min(minX, r.x0); minY = std::min(minY, r.y0);
            maxX = std::max(maxX, r.x1); maxY = std::max(maxY, r.y1);
        }
        selected.assign(1, MeshRect{minX, minY, maxX, maxY});
    }
    return selected;
}

ccV3F_C4B_T2F interpolateQuad(ccV3F_C4B_T2F_Quad const& q, float x, float y) {
    auto blend = [](float a, float b, float t) { return a + (b - a) * t; };
    auto bilerp = [&](float bl, float br, float tl, float tr) {
        return blend(blend(bl, br, x), blend(tl, tr, x), y);
    };
    ccV3F_C4B_T2F out{};
    out.vertices.x = bilerp(q.bl.vertices.x, q.br.vertices.x, q.tl.vertices.x, q.tr.vertices.x);
    out.vertices.y = bilerp(q.bl.vertices.y, q.br.vertices.y, q.tl.vertices.y, q.tr.vertices.y);
    out.vertices.z = bilerp(q.bl.vertices.z, q.br.vertices.z, q.tl.vertices.z, q.tr.vertices.z);
    out.texCoords.u = bilerp(q.bl.texCoords.u, q.br.texCoords.u, q.tl.texCoords.u, q.tr.texCoords.u);
    out.texCoords.v = bilerp(q.bl.texCoords.v, q.br.texCoords.v, q.tl.texCoords.v, q.tr.texCoords.v);
    auto channel = [&](GLubyte bl, GLubyte br, GLubyte tl, GLubyte tr) {
        return static_cast<GLubyte>(std::clamp(
            bilerp(bl, br, tl, tr), 0.0f, 255.0f));
    };
    out.colors.r = channel(q.bl.colors.r, q.br.colors.r, q.tl.colors.r, q.tr.colors.r);
    out.colors.g = channel(q.bl.colors.g, q.br.colors.g, q.tl.colors.g, q.tr.colors.g);
    out.colors.b = channel(q.bl.colors.b, q.br.colors.b, q.tl.colors.b, q.tr.colors.b);
    out.colors.a = channel(q.bl.colors.a, q.br.colors.a, q.tl.colors.a, q.tr.colors.a);
    return out;
}

bool drawAlphaMesh(CCSprite* sprite, std::vector<MeshRect> const& rects) {
    if (!sprite || !sprite->m_pobTexture) {
        g_meshInvalidInput.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    // Empty mesh is produced only by the full RGBA alpha scan proving that
    // every source texel is alpha==0. No GL state or draw call is needed.
    if (rects.empty()) {
        g_meshDraws.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    // Keep every unsupported Cocos sprite path on the original renderer.
    auto* texture = sprite->m_pobTexture;
    auto const& rect = sprite->m_obRect;
    auto const& size = texture->getContentSize();
    if (sprite->m_pobBatchNode) {
        g_meshBatchNode.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    if (sprite->m_bRectRotated) {
        g_meshRotated.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    if (sprite->m_bFlipX || sprite->m_bFlipY) {
        g_meshFlipped.fetch_add(1, std::memory_order_relaxed);
        return false;    }
    if (sprite->m_bUseVertexMod) {
        g_meshVertexModified.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    if (sprite->m_bDontDraw) {
        g_meshDontDraw.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    if (texture->getPixelsWide() == 0 || texture->getPixelsHigh() == 0 ||
        size.width <= 0.0f || size.height <= 0.0f ||
        rect.size.width <= 0.0f || rect.size.height <= 0.0f ||
        rect.origin.x < -0.01f || rect.origin.y < -0.01f ||
        rect.origin.x + rect.size.width > size.width + 0.5f ||
        rect.origin.y + rect.size.height > size.height + 0.5f) {
        g_meshTrimmedRect.fetch_add(1, std::memory_order_relaxed);
        return false;
    }

    // Non-rotated atlas frames are safe to clip against the full-texture
    // alpha mesh. BatchNode remains on Cocos' original batched path.
    auto* program = sprite->getShaderProgram();
    if (!program) {
        g_meshMissingShader.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    thread_local std::vector<ccV3F_C4B_T2F> vertices;
    vertices.clear();
    vertices.reserve(rects.size() * 6u);
    bool const isAtlasSubrect =
        std::abs(rect.origin.x) > 0.01f || std::abs(rect.origin.y) > 0.01f ||
        std::abs(rect.size.width - size.width) > 0.5f ||
        std::abs(rect.size.height - size.height) > 0.5f;
    auto const& q = sprite->m_sQuad;
    float const frameX0 = rect.origin.x / size.width;
    float const frameX1 = (rect.origin.x + rect.size.width) / size.width;
    float const frameY0 = rect.origin.y / size.height;
    float const frameY1 = (rect.origin.y + rect.size.height) / size.height;
    for (auto const& r : rects) {
        float const x0 = std::max(r.x0, frameX0);
        float const x1 = std::min(r.x1, frameX1);
        float const y0 = std::max(r.y0, frameY0);
        float const y1 = std::min(r.y1, frameY1);
        if (x1 <= x0 || y1 <= y0) continue;

        // Convert the intersected full-texture UV-space rectangle to the
        // sprite's local quad. Texture Y grows opposite to quad-local Y.
        float const localX0 = (x0 - frameX0) / (frameX1 - frameX0);
        float const localX1 = (x1 - frameX0) / (frameX1 - frameX0);
        float const localY0 = (frameY1 - y1) / (frameY1 - frameY0);
        float const localY1 = (frameY1 - y0) / (frameY1 - frameY0);
        auto bl = interpolateQuad(q, localX0, localY0);
        auto br = interpolateQuad(q, localX1, localY0);
        auto tl = interpolateQuad(q, localX0, localY1);
        auto tr = interpolateQuad(q, localX1, localY1);
        vertices.push_back(bl); vertices.push_back(br); vertices.push_back(tl);
        vertices.push_back(tl); vertices.push_back(br); vertices.push_back(tr);
    }
    // A fully transparent atlas frame has no intersecting occupied tiles.
    // It is safe to emit no geometry instead of the original full quad.
    if (vertices.empty()) {
        g_meshDraws.fetch_add(1, std::memory_order_relaxed);
        if (isAtlasSubrect) g_meshAtlasSubrectDraws.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    program->use();
    program->setUniformsForBuiltins();
    ccGLEnableVertexAttribs(kCCVertexAttribFlag_PosColorTex);
    ccGLBindTexture2D(texture->getName());
    ccGLBlendFunc(sprite->m_sBlendFunc.src, sprite->m_sBlendFunc.dst);
    GLint previousArrayBuffer = 0;
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &previousArrayBuffer);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    auto const stride = static_cast<GLsizei>(sizeof(ccV3F_C4B_T2F));
    auto const* base = reinterpret_cast<uint8_t const*>(vertices.data());
    glVertexAttribPointer(kCCVertexAttrib_Position, 3, GL_FLOAT, GL_FALSE, stride,
        base + offsetof(ccV3F_C4B_T2F, vertices));
    glVertexAttribPointer(kCCVertexAttrib_Color, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride,
        base + offsetof(ccV3F_C4B_T2F, colors));
    glVertexAttribPointer(kCCVertexAttrib_TexCoords, 2, GL_FLOAT, GL_FALSE, stride,
        base + offsetof(ccV3F_C4B_T2F, texCoords));
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(vertices.size()));
    glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(previousArrayBuffer));
    g_meshDraws.fetch_add(1, std::memory_order_relaxed);
    if (isAtlasSubrect) g_meshAtlasSubrectDraws.fetch_add(1, std::memory_order_relaxed);
    g_meshVertices.fetch_add(vertices.size(), std::memory_order_relaxed);
    return true;
}

unsigned chooseBlockSize(uint8_t const* rgba, unsigned width, unsigned height) {
    if (!g_adaptiveBlocks.load(std::memory_order_relaxed) || width < 64 || height < 64) return 4;
    uint64_t pairs = 0, edges = 0;
    auto edge = [&](size_t a, size_t b) {
        for (size_t c = 0; c < 4; ++c) {
            int d = static_cast<int>(rgba[a+c]) - static_cast<int>(rgba[b+c]);
            if (d >= 24 || d <= -24) return true;
        }
        return false;
    };
    for (unsigned y=0; y<height; ++y) for (unsigned x=0; x<width; ++x) {
        size_t p=(static_cast<size_t>(y)*width+x)*4u;
        if (x+1<width) { ++pairs; if (edge(p,p+4u)) ++edges; }
        if (y+1<height) { ++pairs; if (edge(p,p+static_cast<size_t>(width)*4u)) ++edges; }
    }
    double ratio = pairs ? static_cast<double>(edges)/static_cast<double>(pairs) : 1.0;
    return ratio <= kSixBySixMaxEdgeRatio ? 6u : 4u;
}

bool encodeRgba(uint8_t const* rgba, unsigned width, unsigned height,
                unsigned blockSize, std::vector<uint8_t>& output, uint64_t& elapsedNs) {
    astcenc_config config{};
    if (astcenc_config_init(ASTCENC_PRF_LDR, blockSize, blockSize, 1, ASTCENC_PRE_FASTEST, 0, &config) != ASTCENC_SUCCESS)
        return false;

    astcenc_context* context = nullptr;
    if (astcenc_context_alloc(&config, 1, &context, nullptr) != ASTCENC_SUCCESS || !context)
        return false;

    size_t const blocksX = (width + blockSize - 1u) / blockSize;
    size_t const blocksY = (height + blockSize - 1u) / blockSize;
    output.resize(blocksX * blocksY * 16u);

    void* slices[1] = { const_cast<uint8_t*>(rgba) };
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
    auto const uploaded4 = g_stats.uploaded4x4.load();
    auto const uploaded6 = g_stats.uploaded6x6.load();
    auto const rgbaFallback = g_stats.rgbaFallback.load();
    auto const rgbaOriginal = g_stats.rgbaOriginal.load();
    auto const skippedMipmap = g_stats.skippedMipmap.load();
    auto const unsupported = g_stats.unsupported.load();
    auto const elapsed = static_cast<double>(g_stats.encodeNs.load()) / 1'000'000.0;
    auto const uiCalls = g_stats.uiImageCalls.load();
    auto const uiPixels = g_stats.uiImagePixels.load();
    auto const uiBytes = g_stats.uiImageEstimatedBytes.load();
    auto const fileCalls = g_stats.fileImageCalls.load();
    auto const fileUniquePathHashSlots = g_stats.fileImageUniquePathHashSlots.load();
    auto const rgbaInitCalls = g_stats.rgbaInitCalls.load();
    auto const rgbaInputBytes = g_stats.rgbaInputBytes.load();
    auto const astcGpuBytes = g_stats.astcGpuBytes.load();
    auto const rgbaFallbackInputBytes = g_stats.rgbaFallbackInputBytes.load();
    auto const uiImageRetainedReleased = g_stats.uiImageRetainedReleased.load();
    auto const uiImageRetainedReleasedBytes = g_stats.uiImageRetainedReleasedBytes.load();
    auto const spriteDrawCalls = g_stats.spriteDrawCalls.load();
    auto const spriteDrawsCulled = g_stats.spriteDrawsCulled.load();
    auto const alphaProbeTextures = g_stats.alphaProbeTextures.load();
    auto const alphaProbePixels = g_stats.alphaProbePixels.load();
    auto const alphaZeroPixels = g_stats.alphaZeroPixels.load();
    auto const alphaPartialPixels = g_stats.alphaPartialPixels.load();
    auto const alphaBoundsPixels = g_stats.alphaBoundsPixels.load();
    auto const alphaBoundsSavedPixels = g_stats.alphaBoundsSavedPixels.load();
    auto const alphaEmptyTiles8x8 = g_stats.alphaEmptyTiles8x8.load();
    auto const alphaTotalTiles8x8 = g_stats.alphaTotalTiles8x8.load();
    log::info("[ASTC] inspected={} encoded={} uploaded={} failed={} skipped={} cache-hit={} cache-miss={} src={}B astc={}B encode={}ms",
        inspected, encoded, uploaded, failed, skipped, hits, misses, source, compressed, elapsed);
    std::ostringstream out;
    out << "ASTC Live Converter report\n"
        << "inspected=" << inspected << "\nencoded=" << encoded
        << "\nuploaded=" << uploaded << "\nfailed=" << failed
        << "\nskipped=" << skipped << "\ncache_hits=" << hits
        << "\ncache_misses=" << misses << "\nsource_bytes=" << source
        << "\nastc_bytes=" << compressed << "\nencode_ms=" << elapsed
        << "\nuploaded_4x4=" << uploaded4 << "\nuploaded_6x6=" << uploaded6
        << "\nastc_uploaded=" << uploaded
        << "\nrgba_fallback=" << rgbaFallback
        << "\nrgba_original=" << rgbaOriginal
        << "\nskipped_mipmap=" << skippedMipmap
        << "\nunsupported=" << unsupported
        << "\nui_image_success_calls=" << uiCalls
        << "\nui_image_pixels=" << uiPixels
        << "\nui_image_estimated_cpu_bytes=" << uiBytes
        << "\nfile_image_add_calls=" << fileCalls
        << "\nfile_image_unique_path_hash_slots=" << fileUniquePathHashSlots
        << "\nrgba_init_calls=" << rgbaInitCalls
        << "\nrgba_input_bytes=" << rgbaInputBytes
        << "\nastc_gpu_upload_bytes=" << astcGpuBytes
        << "\nrgba_fallback_input_bytes=" << rgbaFallbackInputBytes
        << "\nui_image_retained_released=" << uiImageRetainedReleased
        << "\nui_image_retained_released_estimated_bytes=" << uiImageRetainedReleasedBytes
        << "\nui_image_bytes_note=estimated retained CCImage bytes released only after ASTC upload; GPU-context reload fallback for these textures is disabled"
        << "\nsprite_draw_calls=" << spriteDrawCalls
        << "\nsprite_draws_culled=" << spriteDrawsCulled
        << "\nsprite_cull_margin_points=256"
        << "\nalpha_probe_textures=" << alphaProbeTextures
        << "\nalpha_probe_pixels=" << alphaProbePixels
        << "\nalpha_zero_pixels=" << alphaZeroPixels
        << "\nalpha_partial_pixels=" << alphaPartialPixels
        << "\nalpha_nonzero_bbox_pixels=" << alphaBoundsPixels
        << "\nalpha_bbox_omittable_pixels=" << alphaBoundsSavedPixels
        << "\nalpha_empty_tiles_8x8=" << alphaEmptyTiles8x8
        << "\nalpha_total_tiles_8x8=" << alphaTotalTiles8x8
        << "\nalpha_mesh_candidate_rectangles=" << g_meshCandidateRects.load()
        << "\nalpha_mesh_candidate_triangles=" << g_meshCandidateTriangles.load()
        << "\nalpha_mesh_candidate_saved_quads=" << g_meshCandidateSavedQuads.load()
        << "\nalpha_mesh_grid8_selected=" << g_meshGrid8Selected.load()
        << "\nalpha_mesh_grid16_selected=" << g_meshGrid16Selected.load()
        << "\nalpha_mesh_grid16_area_saved_permille_sum=" << g_meshGrid16AreaSavedPermille.load()
        << "\nopaque_fast_path_candidates=" << g_opaqueFastPathCandidates.load()
        << "\nopaque_fast_path_draws=" << g_opaqueFastPathDraws.load()
        << "\nalpha_mesh_draws=" << g_meshDraws.load()
        << "\nalpha_mesh_fallbacks=" << g_meshFallbacks.load()
        << "\nalpha_mesh_fallback_no_texture_mesh=" << g_meshNoMap.load()
        << "\nalpha_mesh_fallback_invalid_input=" << g_meshInvalidInput.load()        << "\nalpha_mesh_fallback_batch_node=" << g_meshBatchNode.load()
        << "\nalpha_mesh_fallback_rotated=" << g_meshRotated.load()
        << "\nalpha_mesh_fallback_flipped=" << g_meshFlipped.load()
        << "\nalpha_mesh_fallback_vertex_modified=" << g_meshVertexModified.load()
        << "\nalpha_mesh_fallback_dont_draw=" << g_meshDontDraw.load()
        << "\nalpha_mesh_fallback_trimmed_or_invalid_rect=" << g_meshTrimmedRect.load()
        << "\nalpha_mesh_atlas_subrect_draws=" << g_meshAtlasSubrectDraws.load()
        << "\nbatch_mesh_draws=" << g_batchMeshDraws.load()
        << "\nbatch_mesh_fallbacks=" << g_batchMeshFallbacks.load()
        << "\nbatch_mesh_quads=" << g_batchMeshQuads.load()
        << "\nbatch_mesh_vertices=" << g_batchMeshVertices.load()
        << "\nbatch_mesh_hook_calls=" << g_batchMeshHookCalls.load()
        << "\nbatch_mesh_offset_calls=" << g_batchMeshOffsetCalls.load()
        << "\nbatch_mesh_empty_skips=" << g_batchMeshEmptySkips.load()
        << "\nbatch_mesh_quads_skipped=" << g_batchMeshQuadsSkipped.load()
        << "\nbatch_mesh_low_benefit_fallbacks=" << g_batchMeshLowBenefitFallbacks.load()
        << "\nalpha_mesh_fallback_missing_shader=" << g_meshMissingShader.load()
        << "\nalpha_mesh_vertices=" << g_meshVertices.load()
        << "\nalpha_mesh_probe_note=8x8 greedy rectangle candidates; opt-in standalone sprite mesh rendering\n";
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

namespace astc_live {

// Batch atlas renderer: expand all eligible quads into one triangle stream.
// This keeps one GL draw call for the whole atlas. Any unsupported UV layout
// falls back for the ENTIRE batch, preserving Cocos' original ordering/state.
bool drawBatchAlphaMeshes(CCTextureAtlas* atlas, unsigned int quadCount,
                          unsigned int start, std::vector<MeshRect> const& rects) {
    if (!atlas || !quadCount) return false;
    auto* texture = atlas->getTexture();
    auto* quads = atlas->getQuads();
    auto const totalQuads = atlas->getTotalQuads();
    if (!texture || !quads || start > totalQuads || quadCount > totalQuads - start ||
        texture->getPixelsWide() == 0 || texture->getPixelsHigh() == 0) return false;
    if (rects.empty()) {
        // The ASTC source scan proved that every texel is fully transparent.
        // Skip this entire validated atlas submission without touching GL state.
        g_batchMeshEmptySkips.fetch_add(1, std::memory_order_relaxed);
        g_batchMeshQuadsSkipped.fetch_add(quadCount, std::memory_order_relaxed);
        g_batchMeshDraws.fetch_add(1, std::memory_order_relaxed);
        g_batchMeshQuads.fetch_add(quadCount, std::memory_order_relaxed);
        return true;
    }

    thread_local std::vector<ccV3F_C4B_T2F> vertices;
    vertices.clear();
    vertices.reserve(static_cast<size_t>(quadCount) * 12u);

    uint64_t skippedQuads = 0;
    for (unsigned int i = 0; i < quadCount; ++i) {
        size_t const verticesBeforeQuad = vertices.size();
        auto const& q = quads[start + i];
        float const uBL = q.bl.texCoords.u, uBR = q.br.texCoords.u;
        float const uTL = q.tl.texCoords.u, uTR = q.tr.texCoords.u;
        float const vBL = q.bl.texCoords.v, vBR = q.br.texCoords.v;
        float const vTL = q.tl.texCoords.v, vTR = q.tr.texCoords.v;
        constexpr float eps = 0.0005f;
        // Only axis-aligned UV quads are accepted. Rotated/warped atlas frames
        // keep the original Cocos path for the entire draw to preserve order.
        if (std::abs(uBL - uTL) > eps || std::abs(uBR - uTR) > eps ||
            std::abs(vBL - vBR) > eps || std::abs(vTL - vTR) > eps ||
            std::abs(uBR - uBL) < eps || std::abs(vTL - vBL) < eps) {
            vertices.clear();
            return false;
        }

        float const minU = std::min(uBL, uBR), maxU = std::max(uBL, uBR);
        float const minV = std::min(vBL, vTL), maxV = std::max(vBL, vTL);
        if (minU < -eps || minV < -eps || maxU > 1.0f + eps || maxV > 1.0f + eps) {
            vertices.clear();
            return false;
        }

        for (auto const& r : rects) {
            float const u0 = std::max(minU, r.x0);
            float const u1 = std::min(maxU, r.x1);
            float const v0 = std::max(minV, r.y0);
            float const v1 = std::min(maxV, r.y1);
            if (u1 <= u0 || v1 <= v0) continue;

            float const xa = (u0 - uBL) / (uBR - uBL);
            float const xb = (u1 - uBL) / (uBR - uBL);
            float const ya = (v0 - vBL) / (vTL - vBL);
            float const yb = (v1 - vBL) / (vTL - vBL);
            float const x0 = std::min(xa, xb), x1 = std::max(xa, xb);
            float const y0 = std::min(ya, yb), y1 = std::max(ya, yb);
            auto bl = interpolateQuad(q, x0, y0);
            auto br = interpolateQuad(q, x1, y0);
            auto tl = interpolateQuad(q, x0, y1);
            auto tr = interpolateQuad(q, x1, y1);
            vertices.push_back(bl); vertices.push_back(br); vertices.push_back(tl);
            vertices.push_back(tl); vertices.push_back(br); vertices.push_back(tr);
        }
        if (vertices.size() == verticesBeforeQuad) ++skippedQuads;
    }

    if (vertices.empty()) {
        // All quads in this atlas batch map only to transparent texels.
        g_batchMeshEmptySkips.fetch_add(1, std::memory_order_relaxed);
        g_batchMeshQuadsSkipped.fetch_add(quadCount, std::memory_order_relaxed);
        g_batchMeshDraws.fetch_add(1, std::memory_order_relaxed);
        g_batchMeshQuads.fetch_add(quadCount, std::memory_order_relaxed);
        return true;
    }

    ccGLEnableVertexAttribs(kCCVertexAttribFlag_PosColorTex);
    ccGLBindTexture2D(texture->getName());
    GLint previousArrayBuffer = 0;
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &previousArrayBuffer);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    auto const stride = static_cast<GLsizei>(sizeof(ccV3F_C4B_T2F));
    auto const* base = reinterpret_cast<uint8_t const*>(vertices.data());
    glVertexAttribPointer(kCCVertexAttrib_Position, 3, GL_FLOAT, GL_FALSE, stride,
        base + offsetof(ccV3F_C4B_T2F, vertices));
    glVertexAttribPointer(kCCVertexAttrib_Color, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride,
        base + offsetof(ccV3F_C4B_T2F, colors));
    glVertexAttribPointer(kCCVertexAttrib_TexCoords, 2, GL_FLOAT, GL_FALSE, stride,
        base + offsetof(ccV3F_C4B_T2F, texCoords));
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(vertices.size()));
    glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(previousArrayBuffer));

    g_batchMeshDraws.fetch_add(1, std::memory_order_relaxed);
    g_batchMeshQuads.fetch_add(quadCount, std::memory_order_relaxed);
    g_batchMeshQuadsSkipped.fetch_add(skippedQuads, std::memory_order_relaxed);
    g_batchMeshVertices.fetch_add(vertices.size(), std::memory_order_relaxed);
    return true;
}

bool tryDrawBatchAlphaMeshes(CCTextureAtlas* atlas, unsigned int quadCount, unsigned int start) {
    g_batchMeshHookCalls.fetch_add(1, std::memory_order_relaxed);
    if (start != 0) g_batchMeshOffsetCalls.fetch_add(1, std::memory_order_relaxed);
    if (!atlas) return false;
    auto* texture = atlas->getTexture();
    std::shared_ptr<const std::vector<MeshRect>> mesh;
    if (texture) {
        std::lock_guard<std::mutex> lock(g_meshMutex);
        auto it = g_textureMeshes.find(texture);
        if (it != g_textureMeshes.end()) mesh = it->second;
    }
    if (!mesh) return false;

    // A single near-full-texture rectangle cannot remove enough fragments to
    // justify rebuilding every atlas quad into a CPU-side triangle stream.
    // Let Cocos use its indexed batch path in that case.
    if (mesh->size() == 1u) {
        auto const& r = mesh->front();
        float const area = std::max(0.0f, r.x1 - r.x0) *
                           std::max(0.0f, r.y1 - r.y0);
        if (area >= 0.90f) {
            g_batchMeshLowBenefitFallbacks.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
    }
    return drawBatchAlphaMeshes(atlas, quadCount, start, *mesh);
}


constexpr char kAlphaDiscardVertexShader[] = R"GLSL(
attribute vec4 a_position;
attribute vec2 a_texCoord;
attribute vec4 a_color;
#ifdef GL_ES
varying lowp vec4 v_fragmentColor;
varying mediump vec2 v_texCoord;
#else
varying vec4 v_fragmentColor;
varying vec2 v_texCoord;
#endif
void main() {
    gl_Position = CC_MVPMatrix * a_position;
    v_fragmentColor = a_color;
    v_texCoord = a_texCoord;
}
)GLSL";

constexpr char kAlphaDiscardTextureColorFragment[] = R"GLSL(
#ifdef GL_ES
precision lowp float;
#endif
varying vec4 v_fragmentColor;
varying vec2 v_texCoord;
uniform sampler2D CC_Texture0;
void main() {
    vec4 texColor = texture2D(CC_Texture0, v_texCoord);
    if (texColor.a <= 0.0) discard;
    gl_FragColor = v_fragmentColor * texColor;
}
)GLSL";

constexpr char kAlphaDiscardTextureFragment[] = R"GLSL(
#ifdef GL_ES
precision lowp float;
#endif
varying vec2 v_texCoord;
uniform sampler2D CC_Texture0;
void main() {
    vec4 texColor = texture2D(CC_Texture0, v_texCoord);
    if (texColor.a <= 0.0) discard;
    gl_FragColor = texColor;
}
)GLSL";

bool installAlphaDiscardProgram(CCShaderCache* cache, char const* key, char const* fragment) {
    if (!cache) return false;
    auto* program = new CCGLProgram();
    bool ok = program->initWithVertexShaderByteArray(
        kAlphaDiscardVertexShader, fragment
    );
    if (ok) {
        program->addAttribute(kCCAttributeNamePosition, kCCVertexAttrib_Position);
        program->addAttribute(kCCAttributeNameColor, kCCVertexAttrib_Color);
        program->addAttribute(kCCAttributeNameTexCoord, kCCVertexAttrib_TexCoords);
        ok = program->link();
    }
    if (ok) {
        program->updateUniforms();
        cache->addProgram(program, key);
    } else {
        log::warn("[ASTC] Alpha-discard shader compile/link failed for '{}'; keeping Cocos default.", key);
    }
    program->release();
    return ok;
}

void installAlphaDiscardShaders(CCShaderCache* cache) {
    static std::atomic<bool> logged{false};
    bool const colorOk = installAlphaDiscardProgram(
        cache, kCCShader_PositionTextureColor, kAlphaDiscardTextureColorFragment
    );
    bool const textureOk = installAlphaDiscardProgram(
        cache, kCCShader_PositionTexture, kAlphaDiscardTextureFragment
    );
    if (colorOk && textureOk && !logged.exchange(true, std::memory_order_relaxed)) {
        log::info("[ASTC] Alpha-zero discard shaders installed for Sprite and Texture draw paths.");
    }
}

} // namespace astc_live

struct $modify(ASTCLiveAlphaDiscardShaderCache, CCShaderCache) {
    void loadDefaultShaders() {
        CCShaderCache::loadDefaultShaders();
        astc_live::installAlphaDiscardShaders(this);
    }

    void reloadDefaultShaders() {
        CCShaderCache::reloadDefaultShaders();
        astc_live::installAlphaDiscardShaders(this);
    }
};

// Cocos2d-x 2.2.3's drawQuads() delegates to the two-argument overload.
// Hook all public entry points; unsupported batches always use the original path.
struct $modify(ASTCLiveTextureAtlas, CCTextureAtlas) {
    void drawNumberOfQuads(unsigned int n) {
        if (!astc_live::g_alphaMeshRenderEnabled.load(std::memory_order_relaxed) ||
            !astc_live::tryDrawBatchAlphaMeshes(this, n, 0)) {
            if (astc_live::g_alphaMeshRenderEnabled.load(std::memory_order_relaxed))
                astc_live::g_batchMeshFallbacks.fetch_add(1, std::memory_order_relaxed);
            CCTextureAtlas::drawNumberOfQuads(n);
        }
    }

    void drawNumberOfQuads(unsigned int n, unsigned int start) {
        if (!astc_live::g_alphaMeshRenderEnabled.load(std::memory_order_relaxed) ||
            !astc_live::tryDrawBatchAlphaMeshes(this, n, start)) {
            if (astc_live::g_alphaMeshRenderEnabled.load(std::memory_order_relaxed))
                astc_live::g_batchMeshFallbacks.fetch_add(1, std::memory_order_relaxed);
            CCTextureAtlas::drawNumberOfQuads(n, start);
        }
    }

    void drawQuads() {
        auto const n = getTotalQuads();
        if (!astc_live::g_alphaMeshRenderEnabled.load(std::memory_order_relaxed) ||
            !astc_live::tryDrawBatchAlphaMeshes(this, n, 0)) {
            if (astc_live::g_alphaMeshRenderEnabled.load(std::memory_order_relaxed))
                astc_live::g_batchMeshFallbacks.fetch_add(1, std::memory_order_relaxed);
            CCTextureAtlas::drawQuads();
        }
    }
};

struct $modify(ASTCLiveSprite, CCSprite) {
    void draw() {
        astc_live::g_stats.spriteDrawCalls.fetch_add(1, std::memory_order_relaxed);
        if (astc_live::g_renderCullingEnabled.load(std::memory_order_relaxed) &&
            astc_live::isSpriteOutsideVisibleArea(this)) {
            astc_live::g_stats.spriteDrawsCulled.fetch_add(1, std::memory_order_relaxed);
            return;
        }        if (astc_live::g_alphaMeshRenderEnabled.load(std::memory_order_relaxed)) {
            // Snapshot immutable mesh data while holding the map lock, then
            // release it before any GL calls. This avoids serializing sprite
            // rendering behind texture-map lookups or other mesh draws.
            std::shared_ptr<const std::vector<astc_live::MeshRect>> mesh;
            {
                std::lock_guard<std::mutex> lock(astc_live::g_meshMutex);
                auto it = astc_live::g_textureMeshes.find(m_pobTexture);
                if (it != astc_live::g_textureMeshes.end()) mesh = it->second;
            }
            if (!mesh) {
                astc_live::g_meshNoMap.fetch_add(1, std::memory_order_relaxed);
                astc_live::g_meshFallbacks.fetch_add(1, std::memory_order_relaxed);
            } else if (!astc_live::drawAlphaMesh(this, *mesh)) {
                astc_live::g_meshFallbacks.fetch_add(1, std::memory_order_relaxed);
            } else {
                return;
            }
        }
        // Bypass source-over blending only for textures proven fully opaque.
        // Keep custom shaders, nonstandard blend modes, and vertex-alpha sprites untouched.
        bool opaqueTexture = false;
        {
            std::lock_guard<std::mutex> lock(astc_live::g_meshMutex);
            auto it = astc_live::g_textureOpaque.find(m_pobTexture);
            opaqueTexture = it != astc_live::g_textureOpaque.end() && it->second;
        }
        auto* stockProgram = CCShaderCache::sharedShaderCache()->programForKey(kCCShader_PositionTexture);
        bool const opaqueVertex = m_sQuad.bl.colors.a == 255 && m_sQuad.br.colors.a == 255 &&
                                  m_sQuad.tl.colors.a == 255 && m_sQuad.tr.colors.a == 255;
        bool const sourceOver =
            (m_sBlendFunc.src == GL_ONE && m_sBlendFunc.dst == GL_ONE_MINUS_SRC_ALPHA) ||
            (m_sBlendFunc.src == GL_SRC_ALPHA && m_sBlendFunc.dst == GL_ONE_MINUS_SRC_ALPHA);
        if (opaqueTexture && opaqueVertex && sourceOver && getShaderProgram() == stockProgram) {
            astc_live::g_opaqueFastPathCandidates.fetch_add(1, std::memory_order_relaxed);
            auto const oldSrc = m_sBlendFunc.src;
            auto const oldDst = m_sBlendFunc.dst;
            m_sBlendFunc.src = GL_ONE;
            m_sBlendFunc.dst = GL_ZERO;
            CCSprite::draw();
            m_sBlendFunc.src = oldSrc;
            m_sBlendFunc.dst = oldDst;
            astc_live::g_opaqueFastPathDraws.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        CCSprite::draw();
    }
};

struct $modify(ASTCLiveTextureCache, CCTextureCache) {
    CCTexture2D* addUIImage(CCImage* image, const char* key) {
        auto* texture = CCTextureCache::addUIImage(image, key);
        if (texture && image) {
            auto const width = static_cast<uint64_t>(image->getWidth());
            auto const height = static_cast<uint64_t>(image->getHeight());
            auto const componentBytes = static_cast<uint64_t>(
                (image->getBitsPerComponent() + 7) / 8);
            auto const channels = image->hasAlpha() ? 4ull : 3ull;
            auto const pixels = width * height;
            auto const estimatedBytes = pixels * componentBytes * channels;
            astc_live::g_stats.uiImageCalls.fetch_add(1);
            astc_live::g_stats.uiImagePixels.fetch_add(pixels);
            astc_live::g_stats.uiImageEstimatedBytes.fetch_add(estimatedBytes);
#if CC_ENABLE_CACHE_TEXTURE_DATA
            // VolatileTexture retains CCImage for GL context-loss recovery.
            // Release only the matching retained image after confirmed ASTC upload.
            auto const pixelFormat = texture->getPixelFormat();
            if (pixelFormat == astc_live::kAstc4x4PixelFormat ||
                pixelFormat == astc_live::kAstc6x6PixelFormat) {
                for (auto* volatileTexture : VolatileTexture::textures) {
                    if (volatileTexture && volatileTexture->texture == texture &&
                        volatileTexture->uiImage == image) {
                        volatileTexture->uiImage = nullptr;
                        volatileTexture->m_eCashedImageType =
                            static_cast<decltype(volatileTexture->m_eCashedImageType)>(0);
                        image->release();
                        astc_live::g_stats.uiImageRetainedReleased.fetch_add(1);
                        astc_live::g_stats.uiImageRetainedReleasedBytes.fetch_add(estimatedBytes);
                        log::info("[ASTC] Released retained RGBA CCImage after ASTC upload ({}x{}, estimated {} bytes); context-loss reload disabled for this texture.",
                            width, height, estimatedBytes);
                        break;
                    }
                }
            }
#endif
        }
        return texture;
    }

    CCTexture2D* addImage(const char* fileImage, bool skipSuffix) {
        auto* texture = CCTextureCache::addImage(fileImage, skipSuffix);
        if (texture) {
            astc_live::g_stats.fileImageCalls.fetch_add(1);
            if (fileImage) {
                uint64_t hash = 14695981039346656037ull;
                for (auto p = reinterpret_cast<unsigned char const*>(fileImage); *p; ++p) {
                    hash ^= *p;
                    hash *= 1099511628211ull;
                }
                auto const bitIndex = static_cast<size_t>(hash & 65535u);
                auto const wordIndex = bitIndex / 64u;
                auto const mask = 1ull << (bitIndex % 64u);
                auto const previous = astc_live::g_stats.filePathHashBits[wordIndex].fetch_or(mask);
                if ((previous & mask) == 0)
                    astc_live::g_stats.fileImageUniquePathHashSlots.fetch_add(1);
            }
        }
        return texture;
    }
};

struct $modify(ASTCLiveTexture2D, CCTexture2D) {
    bool initWithData(const void* data, CCTexture2DPixelFormat format,
                      unsigned int width, unsigned int height, const CCSize& contentSize) {
        // Count decoded RGBA input traffic independently of ASTC upload traffic.
        bool const isRgba8888 = format == kCCTexture2DPixelFormat_RGBA8888;
        if (isRgba8888 && data && width && height) {
            astc_live::g_stats.rgbaInitCalls.fetch_add(1);
            astc_live::g_stats.rgbaInputBytes.fetch_add(
                static_cast<uint64_t>(width) * height * 4u);
        }
        // Only the RGBA8888 path is converted. Unsupported formats retain the
        // exact original Cocos initialization path.
        if (!astc_live::g_enabled.load(std::memory_order_acquire) || !data ||
            format != kCCTexture2DPixelFormat_RGBA8888 || !width || !height ||
            static_cast<uint64_t>(width) * height > astc_live::kMaxPixels ||
            !astc_live::astcSupported()) {
            if (astc_live::g_enabled.load(std::memory_order_relaxed)) {
                astc_live::g_stats.skipped.fetch_add(1);
                astc_live::g_stats.unsupported.fetch_add(1);
                astc_live::g_stats.rgbaOriginal.fetch_add(1);
                if (isRgba8888 && data)
                    astc_live::g_stats.rgbaFallbackInputBytes.fetch_add(
                        static_cast<uint64_t>(width) * height * 4u);
            }
            return CCTexture2D::initWithData(data, format, width, height, contentSize);
        }

        // Encode directly from Cocos' decoded input buffer: do not allocate a
        // second full-size RGBA copy and do not upload RGBA before ASTC.
        auto const* rgba = static_cast<uint8_t const*>(data);
        bool const fullyOpaque = astc_live::isFullyOpaqueRgba(rgba, width, height);
        {
            std::lock_guard<std::mutex> lock(astc_live::g_meshMutex);
            astc_live::g_textureOpaque.erase(this);
        }
        if (astc_live::g_alphaProbeEnabled.load(std::memory_order_relaxed))
            astc_live::probeAlphaCoverage(rgba, width, height);
        if (astc_live::g_alphaMeshProbeEnabled.load(std::memory_order_relaxed))
            astc_live::probeAlphaMeshCandidate(rgba, width, height);
        size_t const byteCount = static_cast<size_t>(width) * height * 4u;
        astc_live::g_stats.inspected.fetch_add(1);
        astc_live::g_stats.sourceBytes.fetch_add(byteCount);

        unsigned const blockSize = astc_live::chooseBlockSize(rgba, width, height);
        auto const key = astc_live::cacheKey(rgba, byteCount, width, height, blockSize);
        size_t const expectedBytes =
            ((width + blockSize - 1u) / blockSize) *
            ((height + blockSize - 1u) / blockSize) * 16u;
        auto const path = astc_live::cachePath(Mod::get()->getSaveDir().string(), key);

        std::vector<uint8_t> astc;
        uint64_t elapsed = 0;
        if (astc_live::g_cacheEnabled.load(std::memory_order_relaxed) &&
            astc_live::readCache(path, expectedBytes, astc)) {
            astc_live::g_stats.cacheHits.fetch_add(1);
        } else {
            if (astc_live::g_cacheEnabled.load(std::memory_order_relaxed))
                astc_live::g_stats.cacheMisses.fetch_add(1);
            if (!astc_live::encodeRgba(rgba, width, height, blockSize, astc, elapsed)) {
                astc_live::g_stats.failed.fetch_add(1);
                astc_live::g_stats.rgbaFallback.fetch_add(1);
                astc_live::g_stats.rgbaOriginal.fetch_add(1);
                astc_live::g_stats.rgbaFallbackInputBytes.fetch_add(byteCount);
                return CCTexture2D::initWithData(data, format, width, height, contentSize);
            }
            astc_live::g_stats.encoded.fetch_add(1);
            astc_live::g_stats.encodeNs.fetch_add(elapsed);
            if (astc_live::g_cacheEnabled.load(std::memory_order_relaxed))
                astc_live::writeCache(path, astc);
        }
        astc_live::g_stats.astcBytes.fetch_add(astc.size());
        astc_live::g_stats.astcGpuBytes.fetch_add(astc.size());

        // Mirror the Cocos 2.2.3 initWithData setup, replacing only the
        // uncompressed glTexImage2D upload with the ASTC compressed upload.
        unsigned int const bytesPerRow = width * 4u;
        if (bytesPerRow % 8u == 0u) glPixelStorei(GL_UNPACK_ALIGNMENT, 8);
        else if (bytesPerRow % 4u == 0u) glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        else if (bytesPerRow % 2u == 0u) glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
        else glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

        glGenTextures(1, &m_uName);
        if (!m_uName) {
            astc_live::g_stats.failed.fetch_add(1);
            astc_live::g_stats.rgbaFallback.fetch_add(1);
            astc_live::g_stats.rgbaOriginal.fetch_add(1);
            astc_live::g_stats.rgbaFallbackInputBytes.fetch_add(byteCount);
            return CCTexture2D::initWithData(data, format, width, height, contentSize);
        }

        ccGLBindTexture2D(m_uName);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        while (glGetError() != GL_NO_ERROR) {}
        GLenum const astcFormat = blockSize == 6
            ? astc_live::kAstcRgba6x6 : astc_live::kAstcRgba4x4;
        glCompressedTexImage2D(GL_TEXTURE_2D, 0, astcFormat,
            static_cast<GLsizei>(width), static_cast<GLsizei>(height), 0,
            static_cast<GLsizei>(astc.size()), astc.data());
        GLenum const uploadError = glGetError();

        if (uploadError != GL_NO_ERROR) {
            ccGLDeleteTexture(m_uName);
            m_uName = 0;
            astc_live::g_stats.failed.fetch_add(1);
            astc_live::g_stats.rgbaFallback.fetch_add(1);
            astc_live::g_stats.rgbaOriginal.fetch_add(1);
            astc_live::g_stats.rgbaFallbackInputBytes.fetch_add(byteCount);
            log::warn("[ASTC] Direct compressed upload failed (GL error {}); using Cocos RGBA fallback.", uploadError);
            return CCTexture2D::initWithData(data, format, width, height, contentSize);
        }

        // Keep Cocos metadata consistent with its own initWithData routine.
        m_tContentSize = contentSize;
        m_uPixelsWide = width;
        m_uPixelsHigh = height;
        m_ePixelFormat = blockSize == 6
            ? astc_live::kAstc6x6PixelFormat : astc_live::kAstc4x4PixelFormat;
        m_fMaxS = contentSize.width / static_cast<float>(width);
        m_fMaxT = contentSize.height / static_cast<float>(height);
        m_bHasPremultipliedAlpha = false;
        m_bHasMipmaps = false;
        this->setShaderProgram(CCShaderCache::sharedShaderCache()->programForKey(kCCShader_PositionTexture));

        if (astc_live::g_alphaMeshRenderEnabled.load(std::memory_order_relaxed)) {
            auto mesh = astc_live::buildAlphaMesh(rgba, width, height);
            auto immutableMesh =
                std::make_shared<const std::vector<astc_live::MeshRect>>(std::move(mesh));
            std::lock_guard<std::mutex> lock(astc_live::g_meshMutex);
            astc_live::g_textureMeshes[this] = std::move(immutableMesh);
        }
        {
            std::lock_guard<std::mutex> lock(astc_live::g_meshMutex);
            astc_live::g_textureOpaque[this] = fullyOpaque;
        }
        astc_live::g_stats.uploaded.fetch_add(1);
        if (blockSize == 6) astc_live::g_stats.uploaded6x6.fetch_add(1);
        else astc_live::g_stats.uploaded4x4.fetch_add(1);
        return true;
    }

    unsigned int bitsPerPixelForFormat() {
        if (m_ePixelFormat == astc_live::kAstc4x4PixelFormat) return 8;
        if (m_ePixelFormat == astc_live::kAstc6x6PixelFormat) return 4;
        return CCTexture2D::bitsPerPixelForFormat();
    }

    unsigned int bitsPerPixelForFormat(CCTexture2DPixelFormat format) {
        if (format == astc_live::kAstc4x4PixelFormat) return 8;
        if (format == astc_live::kAstc6x6PixelFormat) return 4;
        return CCTexture2D::bitsPerPixelForFormat(format);
    }

    const char* stringForFormat() {
        if (m_ePixelFormat == astc_live::kAstc4x4PixelFormat) return "ASTC 4x4 RGBA";
        if (m_ePixelFormat == astc_live::kAstc6x6PixelFormat) return "ASTC 6x6 RGBA";
        return CCTexture2D::stringForFormat();
    }
};

$on_mod(Loaded) {
    astc_live::g_enabled.store(Mod::get()->getSettingValue<bool>("enabled"));
    astc_live::g_cacheEnabled.store(Mod::get()->getSettingValue<bool>("cache-enabled"));
    astc_live::g_adaptiveBlocks.store(Mod::get()->getSettingValue<bool>("adaptive-blocks"));
    astc_live::g_report.store(Mod::get()->getSettingValue<bool>("report-enabled"));
    astc_live::g_renderCullingEnabled.store(Mod::get()->getSettingValue<bool>("render-culling-enabled"));
    astc_live::g_alphaProbeEnabled.store(Mod::get()->getSettingValue<bool>("alpha-probe-enabled"));
    astc_live::g_alphaMeshProbeEnabled.store(Mod::get()->getSettingValue<bool>("alpha-mesh-probe-enabled"));
    astc_live::g_alphaMeshRenderEnabled.store(Mod::get()->getSettingValue<bool>("alpha-mesh-render-enabled"));
    listenForSettingChanges<bool>("enabled", [](bool v) { astc_live::g_enabled.store(v, std::memory_order_release); });
    listenForSettingChanges<bool>("report-enabled", [](bool v) { astc_live::g_report.store(v, std::memory_order_release); });
    listenForSettingChanges<bool>("cache-enabled", [](bool v) { astc_live::g_cacheEnabled.store(v, std::memory_order_release); });
    listenForSettingChanges<bool>("adaptive-blocks", [](bool v) { astc_live::g_adaptiveBlocks.store(v, std::memory_order_release); });
    listenForSettingChanges<bool>("render-culling-enabled", [](bool v) { astc_live::g_renderCullingEnabled.store(v, std::memory_order_release); });
    listenForSettingChanges<bool>("alpha-probe-enabled", [](bool v) { astc_live::g_alphaProbeEnabled.store(v, std::memory_order_release); });
    listenForSettingChanges<bool>("alpha-mesh-probe-enabled", [](bool v) { astc_live::g_alphaMeshProbeEnabled.store(v, std::memory_order_release); });
    listenForSettingChanges<bool>("alpha-mesh-render-enabled", [](bool v) {
        astc_live::g_alphaMeshRenderEnabled.store(v, std::memory_order_release);
    });
    log::info("[ASTC] Texture hook active; ASTC conversion is OFF by default; conservative sprite culling is {}.",
        astc_live::g_renderCullingEnabled.load() ? "ON" : "OFF");
}

$on_mod(DataSaved) {
    // Geode 5.x exposes DataSaved, not an Unloaded mod event.
    if (astc_live::g_report.load(std::memory_order_acquire)) astc_live::report();
}