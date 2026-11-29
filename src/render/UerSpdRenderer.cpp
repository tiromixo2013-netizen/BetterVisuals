#include "UerSpdRenderer.hpp"

#include "FullscreenQuad.hpp"
#include "GlStateGuard.hpp"
#include "ShaderProgram.hpp"

#include <Geode/Geode.hpp>
#include <algorithm>
#include <array>
#include <string>
#include <string_view>

#ifdef GEODE_IS_ANDROID
    #include <EGL/egl.h>
#endif

using namespace geode::prelude;

namespace {

#ifdef GEODE_IS_ANDROID
    constexpr GLenum kGlComputeShader = 0x91B9;
    constexpr GLenum kGlRgba8 = 0x8058;
    constexpr GLenum kGlWriteOnly = 0x88B9;
    constexpr GLenum kGlReadOnly = 0x88B8;
    constexpr GLenum kGlImageBindingName = 0x8F3A;
    constexpr GLenum kGlImageBindingLevel = 0x8F3B;
    constexpr GLenum kGlImageBindingLayered = 0x8F3C;
    constexpr GLenum kGlImageBindingLayer = 0x8F3D;
    constexpr GLenum kGlImageBindingAccess = 0x8F3E;
    constexpr GLenum kGlImageBindingFormat = 0x906E;
    constexpr GLenum kGlMaxComputeSharedMemorySize = 0x8262;
    constexpr GLenum kGlMaxComputeWorkGroupInvocations = 0x90EB;
    constexpr GLenum kGlMaxComputeWorkGroupSize = 0x91BF;
    constexpr GLenum kGlMaxImageUnits = 0x8F38;
    constexpr GLenum kGlTextureBaseLevel = 0x813C;
    constexpr GLenum kGlTextureMaxLevel = 0x813D;
    constexpr GLbitfield kGlShaderImageAccessBarrierBit = 0x00000020;
    constexpr GLbitfield kGlTextureFetchBarrierBit = 0x00000008;
    constexpr GLuint kGlInvalidIndex = 0xFFFFFFFFu;

    struct Gles31Api {
        using GetIntegeri = void (*)(GLenum, GLuint, GLint*);
        using BindImageTexture = void (*)(GLuint, GLuint, GLint, GLboolean, GLint, GLenum, GLenum);
        using DispatchCompute = void (*)(GLuint, GLuint, GLuint);
        using MemoryBarrier = void (*)(GLbitfield);

        GetIntegeri getIntegeri = nullptr;
        BindImageTexture bindImageTexture = nullptr;
        DispatchCompute dispatchCompute = nullptr;
        MemoryBarrier memoryBarrier = nullptr;
        bool attempted = false;
        bool ready = false;

        template <class T>
        static T load(char const* name) {
            return reinterpret_cast<T>(eglGetProcAddress(name));
        }

        bool initialize() {
            if (attempted) return ready;
            attempted = true;
            getIntegeri = load<GetIntegeri>("glGetIntegeri_v");
            bindImageTexture = load<BindImageTexture>("glBindImageTexture");
            dispatchCompute = load<DispatchCompute>("glDispatchCompute");
            memoryBarrier = load<MemoryBarrier>("glMemoryBarrier");
            ready = getIntegeri && bindImageTexture && dispatchCompute && memoryBarrier;
            return ready;
        }
    };

    Gles31Api& gles31Api() {
        static Gles31Api api;
        return api;
    }

    struct ImageBinding {
        GLint texture = 0;
        GLint level = 0;
        GLint layered = 0;
        GLint layer = 0;
        GLint access = static_cast<GLint>(kGlReadOnly);
        GLint format = static_cast<GLint>(kGlRgba8);
    };

    GLuint compileComputeProgram(std::string_view source) {
        GLuint shader = glCreateShader(kGlComputeShader);
        if (!shader) return 0;
        auto const* sourcePtr = source.data();
        GLint const sourceLength = static_cast<GLint>(source.size());
        glShaderSource(shader, 1, &sourcePtr, &sourceLength);
        glCompileShader(shader);

        GLint compiled = GL_FALSE;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
        if (compiled != GL_TRUE) {
            GLint logLength = 0;
            glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &logLength);
            std::string logText(static_cast<std::size_t>(std::max(logLength, 1)), '\0');
            glGetShaderInfoLog(shader, logLength, nullptr, logText.data());
            log::error("[UltraScale UER SPD] Compute shader compilation failed: {}", logText);
            glDeleteShader(shader);
            return 0;
        }

        GLuint program = glCreateProgram();
        if (!program) {
            glDeleteShader(shader);
            return 0;
        }
        glAttachShader(program, shader);
        glLinkProgram(program);
        glDeleteShader(shader);

        GLint linked = GL_FALSE;
        glGetProgramiv(program, GL_LINK_STATUS, &linked);
        if (linked != GL_TRUE) {
            GLint logLength = 0;
            glGetProgramiv(program, GL_INFO_LOG_LENGTH, &logLength);
            std::string logText(static_cast<std::size_t>(std::max(logLength, 1)), '\0');
            glGetProgramInfoLog(program, logLength, nullptr, logText.data());
            log::error("[UltraScale UER SPD] Compute program link failed: {}", logText);
            glDeleteProgram(program);
            return 0;
        }
        return program;
    }

    constexpr char kUerSpdComputeSource[] = R"glsl(#version 310 es
precision highp float;
precision highp int;

layout(local_size_x = 16, local_size_y = 16, local_size_z = 1) in;
uniform sampler2D u_source;
layout(rgba8, binding = 0) writeonly uniform highp image2D u_mip1;
layout(rgba8, binding = 1) writeonly uniform highp image2D u_mip2;
layout(rgba8, binding = 2) writeonly uniform highp image2D u_mip3;

shared vec4 s0[256];
shared vec4 s1[64];
shared vec4 s2[16];
shared vec4 s3[4];

void main() {
    int index = int(gl_LocalInvocationIndex);
    ivec2 sourceSize = textureSize(u_source, 0);
    ivec2 sourceCoord = ivec2(gl_WorkGroupID.xy) * 16 + ivec2(gl_LocalInvocationID.xy);
    s0[index] = texelFetch(u_source, clamp(sourceCoord, ivec2(0), sourceSize - 1), 0);
    barrier();

    if (index < 64) {
        int x = index & 7;
        int y = index >> 3;
        int p = (y * 2) * 16 + x * 2;
        s1[index] = (s0[p] + s0[p + 1] + s0[p + 16] + s0[p + 17]) * 0.25;
    }
    barrier();

    if (index < 16) {
        int x = index & 3;
        int y = index >> 2;
        int p = (y * 2) * 8 + x * 2;
        s2[index] = (s1[p] + s1[p + 1] + s1[p + 8] + s1[p + 9]) * 0.25;
    }
    barrier();

    if (index < 4) {
        int x = index & 1;
        int y = index >> 1;
        int p = (y * 2) * 4 + x * 2;
        s3[index] = (s2[p] + s2[p + 1] + s2[p + 4] + s2[p + 5]) * 0.25;
    }
    barrier();

    if (index < 64) {
        ivec2 dst = ivec2(gl_WorkGroupID.xy) * 8 + ivec2(index & 7, index >> 3);
        if (all(lessThan(dst, imageSize(u_mip1)))) imageStore(u_mip1, dst, s1[index]);
    }
    if (index < 16) {
        ivec2 dst = ivec2(gl_WorkGroupID.xy) * 4 + ivec2(index & 3, index >> 2);
        if (all(lessThan(dst, imageSize(u_mip2)))) imageStore(u_mip2, dst, s2[index]);
    }
    if (index < 4) {
        ivec2 dst = ivec2(gl_WorkGroupID.xy) * 2 + ivec2(index & 1, index >> 1);
        if (all(lessThan(dst, imageSize(u_mip3)))) imageStore(u_mip3, dst, s3[index]);
    }
}
)glsl";

    constexpr char kUerSpdVertexSource[] = R"glsl(#version 310 es
precision highp float;
in vec2 a_position;
in vec2 a_texCoord;
out vec2 v_texCoord;
void main() {
    v_texCoord = a_texCoord;
    gl_Position = vec4(a_position, 0.0, 1.0);
}
)glsl";

    constexpr char kUerSpdFragmentSource[] = R"glsl(#version 310 es
precision highp float;
in vec2 v_texCoord;
layout(location = 0) out vec4 fragColor;
uniform sampler2D u_texture;
uniform sampler2D u_mipPyramid;
uniform vec2 u_invResolution;
uniform float u_sharpness;

float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }

void main() {
    vec2 px = u_invResolution;
    vec4 c = texture(u_texture, v_texCoord);
    vec4 n = texture(u_texture, v_texCoord + vec2(0.0, -px.y));
    vec4 s = texture(u_texture, v_texCoord + vec2(0.0,  px.y));
    vec4 w = texture(u_texture, v_texCoord + vec2(-px.x, 0.0));
    vec4 e = texture(u_texture, v_texCoord + vec2( px.x, 0.0));
    vec4 nw = texture(u_texture, v_texCoord + vec2(-px.x, -px.y));
    vec4 ne = texture(u_texture, v_texCoord + vec2( px.x, -px.y));
    vec4 sw = texture(u_texture, v_texCoord + vec2(-px.x,  px.y));
    vec4 se = texture(u_texture, v_texCoord + vec2( px.x,  px.y));

    float gx = abs(luma(e.rgb) - luma(w.rgb));
    float gy = abs(luma(s.rgb) - luma(n.rgb));
    float g1 = abs(luma(se.rgb) - luma(nw.rgb));
    float g2 = abs(luma(sw.rgb) - luma(ne.rgb));

    vec3 a, b, da, db;
    if (gx <= gy && gx <= g1 && gx <= g2) {
        a = w.rgb; b = e.rgb; da = nw.rgb; db = se.rgb;
    } else if (gy <= g1 && gy <= g2) {
        a = n.rgb; b = s.rgb; da = ne.rgb; db = sw.rgb;
    } else if (g1 <= g2) {
        a = nw.rgb; b = se.rgb; da = n.rgb; db = s.rgb;
    } else {
        a = ne.rgb; b = sw.rgb; da = n.rgb; db = s.rgb;
    }

    float m1x = abs(luma(textureLod(u_mipPyramid, v_texCoord + vec2(px.x * 2.0, 0.0), 1.0).rgb) -
                    luma(textureLod(u_mipPyramid, v_texCoord - vec2(px.x * 2.0, 0.0), 1.0).rgb));
    float m1y = abs(luma(textureLod(u_mipPyramid, v_texCoord + vec2(0.0, px.y * 2.0), 1.0).rgb) -
                    luma(textureLod(u_mipPyramid, v_texCoord - vec2(0.0, px.y * 2.0), 1.0).rgb));
    float m2x = abs(luma(textureLod(u_mipPyramid, v_texCoord + vec2(px.x * 4.0, 0.0), 2.0).rgb) -
                    luma(textureLod(u_mipPyramid, v_texCoord - vec2(px.x * 4.0, 0.0), 2.0).rgb));
    float m2y = abs(luma(textureLod(u_mipPyramid, v_texCoord + vec2(0.0, px.y * 4.0), 2.0).rgb) -
                    luma(textureLod(u_mipPyramid, v_texCoord - vec2(0.0, px.y * 4.0), 2.0).rgb));
    float m3x = abs(luma(textureLod(u_mipPyramid, v_texCoord + vec2(px.x * 8.0, 0.0), 3.0).rgb) -
                    luma(textureLod(u_mipPyramid, v_texCoord - vec2(px.x * 8.0, 0.0), 3.0).rgb));
    float m3y = abs(luma(textureLod(u_mipPyramid, v_texCoord + vec2(0.0, px.y * 8.0), 3.0).rgb) -
                    luma(textureLod(u_mipPyramid, v_texCoord - vec2(0.0, px.y * 8.0), 3.0).rgb));
    float coarseEdge = max(max(m1x, m1y), max(max(m2x, m2y), max(m3x, m3y)));
    float localEdge = max(max(gx, gy), max(g1, g2));
    float edgeSignal = max(localEdge, coarseEdge * 0.82);
    float edge = smoothstep(0.008, 0.12, edgeSignal);
    float scaleSupport = smoothstep(0.004, 0.07, coarseEdge);
    float bilateralStrength = mix(0.72, 1.0, scaleSupport);

    float lc = luma(c.rgb);
    float edgeWeight = 18.0 + coarseEdge * 28.0;
    float wa = exp(-abs(luma(a) - lc) * edgeWeight);
    float wb = exp(-abs(luma(b) - lc) * edgeWeight);
    float wd0 = exp(-abs(luma(da) - lc) * (edgeWeight + 6.0)) * 0.35;
    float wd1 = exp(-abs(luma(db) - lc) * (edgeWeight + 6.0)) * 0.35;
    vec3 bilateral = (c.rgb + wa * a + wb * b + wd0 * da + wd1 * db) /
        (1.0 + wa + wb + wd0 + wd1);

    vec3 lo = min(c.rgb, min(min(n.rgb, s.rgb), min(min(w.rgb, e.rgb), min(min(nw.rgb, ne.rgb), min(sw.rgb, se.rgb)))));
    vec3 hi = max(c.rgb, max(max(n.rgb, s.rgb), max(max(w.rgb, e.rgb), max(max(nw.rgb, ne.rgb), max(sw.rgb, se.rgb)))));
    bilateral = clamp(bilateral, lo, hi);

    float sharp = clamp(u_sharpness, 0.0, 1.0);
    vec3 sharpened = bilateral + (bilateral - c.rgb) * (0.20 * edge * sharp * bilateralStrength);
    vec3 result = mix(c.rgb, clamp(sharpened, lo, hi), edge * sharp * bilateralStrength);
    float alpha = c.a;
    result = min(result, vec3(alpha));
    fragColor = vec4(result, alpha);
}
)glsl";
#endif

} // namespace

namespace bv::render {

    bool UerSpdRenderer::initialize() {
        if (m_computeProgram && m_graphicsProgram) return true;
        if (m_attempted) return false;
        m_attempted = true;

#ifdef GEODE_IS_ANDROID
        auto const versionRaw = reinterpret_cast<char const*>(glGetString(GL_VERSION));
        if (!versionRaw) return false;
        std::string_view version(versionRaw);
        auto const marker = version.find("OpenGL ES ");
        if (marker == std::string_view::npos) return false;
        version.remove_prefix(marker + 10);
        if (version.size() < 3 || version[0] < '0' || version[0] > '9' ||
            version[1] != '.' || version[2] < '0' || version[2] > '9') {
            return false;
        }
        int const major = version[0] - '0';
        int const minor = version[2] - '0';
        if (major < 3 || (major == 3 && minor < 1)) {
            log::info("[UltraScale UER SPD] GLES 3.1 unavailable; legacy UER remains the fallback");
            return false;
        }

        auto& api = gles31Api();
        if (!api.initialize()) {
            log::warn("[UltraScale UER SPD] Required GLES 3.1 compute entry points are unavailable");
            return false;
        }

        GLint sharedBytes = 0;
        GLint invocations = 0;
        GLint maxX = 0;
        GLint maxY = 0;
        GLint imageUnits = 0;
        glGetIntegerv(kGlMaxComputeSharedMemorySize, &sharedBytes);
        glGetIntegerv(kGlMaxComputeWorkGroupInvocations, &invocations);
        glGetIntegerv(kGlMaxImageUnits, &imageUnits);
        api.getIntegeri(kGlMaxComputeWorkGroupSize, 0, &maxX);
        api.getIntegeri(kGlMaxComputeWorkGroupSize, 1, &maxY);
        if (sharedBytes < 6 * 1024 || invocations < 256 || maxX < 16 || maxY < 16 || imageUnits < 3) {
            log::warn("[UltraScale UER SPD] GLES compute limits are insufficient (shared={}B, invocations={}, group={}x{}, image units={})",
                sharedBytes, invocations, maxX, maxY, imageUnits);
            return false;
        }

        m_computeProgram = compileComputeProgram(kUerSpdComputeSource);
        if (!m_computeProgram) return false;

        std::array<std::string_view const, 1> vertexSources{kUerSpdVertexSource};
        std::array<std::string_view const, 1> fragmentSources{kUerSpdFragmentSource};
        m_graphicsProgram = compileShaderProgram("UltraScale UER 2.0 SPD Multi-Scale",
            vertexSources, fragmentSources);
        if (!m_graphicsProgram) {
            destroyResources();
            return false;
        }

        glUseProgram(m_computeProgram);
        m_sourceUniform = glGetUniformLocation(m_computeProgram, "u_source");
        GLint const mip1 = glGetUniformLocation(m_computeProgram, "u_mip1");
        GLint const mip2 = glGetUniformLocation(m_computeProgram, "u_mip2");
        GLint const mip3 = glGetUniformLocation(m_computeProgram, "u_mip3");
        if (m_sourceUniform < 0 || mip1 < 0 || mip2 < 0 || mip3 < 0) {
            log::error("[UltraScale UER SPD] Compute shader bindings are incomplete");
            destroyResources();
            return false;
        }
        glUniform1i(m_sourceUniform, 0);
        // Image uniforms use layout(binding=...) and do not need glUniform calls.

        glUseProgram(m_graphicsProgram);
        GLint const source = glGetUniformLocation(m_graphicsProgram, "u_texture");
        m_pyramidUniform = glGetUniformLocation(m_graphicsProgram, "u_mipPyramid");
        m_invResolutionUniform = glGetUniformLocation(m_graphicsProgram, "u_invResolution");
        m_sharpnessUniform = glGetUniformLocation(m_graphicsProgram, "u_sharpness");
        if (source < 0 || m_pyramidUniform < 0 || m_invResolutionUniform < 0 || m_sharpnessUniform < 0) {
            log::error("[UltraScale UER SPD] Graphics shader bindings are incomplete");
            destroyResources();
            return false;
        }
        glUniform1i(source, 0);
        glUniform1i(m_pyramidUniform, 1);
        log::info("[UltraScale UER SPD] GLES 3.1 single-dispatch multi-scale path initialized");
        return true;
#else
        return false;
#endif
    }

    bool UerSpdRenderer::prepare(GLsizei inputWidth, GLsizei inputHeight) {
#ifdef GEODE_IS_ANDROID
        if (inputWidth < 16 || inputHeight < 16 || !initialize()) return false;
        if (inputWidth != m_width || inputHeight != m_height) {
            if (!m_mipTexture) glGenTextures(1, &m_mipTexture);
            if (!m_mipTexture) return false;

            GlStateGuard state;
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, m_mipTexture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, kGlTextureBaseLevel, 0);
            glTexParameteri(GL_TEXTURE_2D, kGlTextureMaxLevel, 3);
            for (GLint level = 0; level <= 3; ++level) {
                auto const width = std::max<GLsizei>(1, inputWidth >> level);
                auto const height = std::max<GLsizei>(1, inputHeight >> level);
                glTexImage2D(GL_TEXTURE_2D, level, kGlRgba8, width, height, 0,
                    GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            }
            m_width = inputWidth;
            m_height = inputHeight;
        }
        return true;
#else
        (void)inputWidth;
        (void)inputHeight;
        return false;
#endif
    }

    bool UerSpdRenderer::apply(
        GLuint inputTexture, GLsizei inputWidth, GLsizei inputHeight, GLfloat sharpness
    ) {
#ifdef GEODE_IS_ANDROID
        if (!inputTexture || !prepare(inputWidth, inputHeight)) return false;
        GlStateGuard state;
        auto& api = gles31Api();

        std::array<ImageBinding, 3> previous{};
        for (GLuint unit = 0; unit < previous.size(); ++unit) {
            api.getIntegeri(kGlImageBindingName, unit, &previous[unit].texture);
            api.getIntegeri(kGlImageBindingLevel, unit, &previous[unit].level);
            api.getIntegeri(kGlImageBindingLayered, unit, &previous[unit].layered);
            api.getIntegeri(kGlImageBindingLayer, unit, &previous[unit].layer);
            api.getIntegeri(kGlImageBindingAccess, unit, &previous[unit].access);
            api.getIntegeri(kGlImageBindingFormat, unit, &previous[unit].format);
        }

        glUseProgram(m_computeProgram);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, inputTexture);
        api.bindImageTexture(0, m_mipTexture, 1, GL_FALSE, 0, kGlWriteOnly, kGlRgba8);
        api.bindImageTexture(1, m_mipTexture, 2, GL_FALSE, 0, kGlWriteOnly, kGlRgba8);
        api.bindImageTexture(2, m_mipTexture, 3, GL_FALSE, 0, kGlWriteOnly, kGlRgba8);
        api.dispatchCompute(
            (static_cast<GLuint>(inputWidth) + 15u) / 16u,
            (static_cast<GLuint>(inputHeight) + 15u) / 16u,
            1
        );
        api.memoryBarrier(kGlShaderImageAccessBarrierBit | kGlTextureFetchBarrierBit);

        for (GLuint unit = 0; unit < previous.size(); ++unit) {
            auto const& binding = previous[unit];
            if (binding.texture) {
                api.bindImageTexture(unit, static_cast<GLuint>(binding.texture), binding.level,
                    binding.layered ? GL_TRUE : GL_FALSE, binding.layer,
                    static_cast<GLenum>(binding.access), static_cast<GLenum>(binding.format));
            } else {
                api.bindImageTexture(unit, 0, 0, GL_FALSE, 0, kGlReadOnly, kGlRgba8);
            }
        }

        glUseProgram(m_graphicsProgram);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, inputTexture);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, m_mipTexture);
        glUniform2f(m_invResolutionUniform, 1.f / static_cast<GLfloat>(inputWidth),
            1.f / static_cast<GLfloat>(inputHeight));
        glUniform1f(m_sharpnessUniform, std::clamp(sharpness, 0.f, 1.f));
        glActiveTexture(GL_TEXTURE0);
        FullscreenQuad::draw();
        return true;
#else
        (void)inputTexture;
        (void)inputWidth;
        (void)inputHeight;
        (void)sharpness;
        return false;
#endif
    }

    void UerSpdRenderer::destroyResources() {
#ifdef GEODE_IS_ANDROID
        if (m_mipTexture) glDeleteTextures(1, &m_mipTexture);
        if (m_graphicsProgram) glDeleteProgram(m_graphicsProgram);
        if (m_computeProgram) glDeleteProgram(m_computeProgram);
#endif
        m_mipTexture = 0;
        m_graphicsProgram = 0;
        m_computeProgram = 0;
        m_sourceUniform = -1;
        m_pyramidUniform = -1;
        m_invResolutionUniform = -1;
        m_sharpnessUniform = -1;
        m_width = 0;
        m_height = 0;
        m_attempted = false;
    }

    void UerSpdRenderer::reset() {
        destroyResources();
    }

} // namespace bv::render
