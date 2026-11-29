#ifdef GEODE_IS_ANDROID
    // Geode's Android CCGL compatibility macros alias these three core names
    // to OES entry points. Temporarily remove those aliases while including
    // the GLES 3.1 declarations, then restore them for the rest of this TU.
    #pragma push_macro("glBindVertexArray")
    #pragma push_macro("glDeleteVertexArrays")
    #pragma push_macro("glGenVertexArrays")
    #undef glBindVertexArray
    #undef glDeleteVertexArrays
    #undef glGenVertexArrays
    #define glBindVertexArray glBindVertexArrayCoreDecl
    #define glDeleteVertexArrays glDeleteVertexArraysCoreDecl
    #define glGenVertexArrays glGenVertexArraysCoreDecl
    #include <GLES3/gl31.h>
    #pragma pop_macro("glGenVertexArrays")
    #pragma pop_macro("glDeleteVertexArrays")
    #pragma pop_macro("glBindVertexArray")
#endif

#include "NISRenderer.hpp"

#include "GlStateGuard.hpp"
#include "../shaders/PostProcessShaders.hpp"
#include "../shaders/upscale/NISScalerSource.hpp"
#include "../../third_party/NVIDIAImageScaling/NIS_Config.h"

#include <Geode/Geode.hpp>
#include <algorithm>
#include <array>
#include <string>
#include <string_view>

using namespace geode::prelude;

namespace {

    constexpr char kNisComputePrefix[] = R"glsl(#version 310 es
precision highp float;
precision highp int;

#define NIS_HLSL 0
#define NIS_GLSL 1
#define NIS_SCALER 1
#define NIS_HDR_MODE 0
#define NIS_USE_HALF_PRECISION 0
#define NIS_VIEWPORT_SUPPORT 0
#define NIS_NV12_SUPPORT 0
#define NIS_CLAMP_OUTPUT 1
#define NIS_BLOCK_WIDTH 32
#define NIS_BLOCK_HEIGHT 24
#define NIS_THREAD_GROUP_SIZE 128

layout(std140, binding = 0) uniform NISParams {
    float kDetectRatio;
    float kDetectThres;
    float kMinContrastRatio;
    float kRatioNorm;
    float kContrastBoost;
    float kEps;
    float kSharpStartY;
    float kSharpScaleY;
    float kSharpStrengthMin;
    float kSharpStrengthScale;
    float kSharpLimitMin;
    float kSharpLimitScale;
    float kScaleX;
    float kScaleY;
    float kDstNormX;
    float kDstNormY;
    float kSrcNormX;
    float kSrcNormY;
    uint kInputViewportOriginX;
    uint kInputViewportOriginY;
    uint kInputViewportWidth;
    uint kInputViewportHeight;
    uint kOutputViewportOriginX;
    uint kOutputViewportOriginY;
    uint kOutputViewportWidth;
    uint kOutputViewportHeight;
    float reserved0;
    float reserved1;
};

layout(binding = 0) uniform sampler2D in_texture;
layout(binding = 1) uniform sampler2D coef_scaler;
layout(binding = 2) uniform sampler2D coef_usm;
layout(rgba8, binding = 0) writeonly uniform highp image2D out_texture;

)glsl";

    constexpr char kNisComputeSuffix[] = R"glsl(
layout(local_size_x = 128, local_size_y = 1, local_size_z = 1) in;
void main() {
    NVScaler(gl_WorkGroupID.xy, gl_LocalInvocationID.x);
}
)glsl";

#ifdef GEODE_IS_ANDROID
    bool supportsGles31() {
        auto const raw = reinterpret_cast<char const*>(glGetString(GL_VERSION));
        if (!raw) return false;
        std::string_view version(raw);
        auto const marker = version.find("OpenGL ES ");
        if (marker == std::string_view::npos) return false;
        version.remove_prefix(marker + 10);
        if (version.size() < 3 || version[0] < '0' || version[0] > '9' ||
            version[1] != '.' || version[2] < '0' || version[2] > '9') {
            return false;
        }
        int const major = version[0] - '0';
        int const minor = version[2] - '0';
        return major > 3 || (major == 3 && minor >= 1);
    }

    GLuint compileComputeProgram(std::string const& source) {
        GLuint const shader = glCreateShader(GL_COMPUTE_SHADER);
        if (!shader) return 0;
        auto const* sourcePtr = source.c_str();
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
            log::error("[NVIDIA NIS] GLES compute shader compilation failed: {}", logText);
            glDeleteShader(shader);
            return 0;
        }

        GLuint const program = glCreateProgram();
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
            log::error("[NVIDIA NIS] GLES compute program link failed: {}", logText);
            glDeleteProgram(program);
            return 0;
        }
        return program;
    }
#endif

} // namespace

namespace bv::render {

    bool NISRenderer::initialize() {
        if (m_program) return true;
        if (m_attempted) return false;
        m_attempted = true;

#ifdef GEODE_IS_ANDROID
        if (!supportsGles31()) {
            log::warn("[NVIDIA NIS] OpenGL ES 3.1 compute is unavailable; using shared-sharpness fallback");
            return false;
        }
        GLint maxSharedBytes = 0;
        GLint maxInvocations = 0;
        glGetIntegerv(GL_MAX_COMPUTE_SHARED_MEMORY_SIZE, &maxSharedBytes);
        glGetIntegerv(GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS, &maxInvocations);
        // NVScaler's 32x24 tile uses about 21.3 KiB of shared storage in FP32.
        if (maxSharedBytes < 22 * 1024 || maxInvocations < 128) {
            log::warn("[NVIDIA NIS] Compute limits are below NVScaler requirements (shared={} bytes, invocations={}); using fallback",
                maxSharedBytes, maxInvocations);
            return false;
        }

        std::string computeSource;
        computeSource.reserve(
            sizeof(kNisComputePrefix) + sizeof(bv::shaders::nis::kNisScalerSource) +
            sizeof(kNisComputeSuffix)
        );
        computeSource += kNisComputePrefix;
        computeSource += bv::shaders::nis::kNisScalerSource;
        computeSource += kNisComputeSuffix;
        m_program = compileComputeProgram(computeSource);
        if (!m_program) return false;

        glGenBuffers(1, &m_configBuffer);
        glGenTextures(1, &m_scalerCoefficients);
        glGenTextures(1, &m_usmCoefficients);
        if (!m_configBuffer || !m_scalerCoefficients || !m_usmCoefficients) {
            destroyResources();
            return false;
        }

        auto createCoefficientTexture = [](GLuint texture, float const* values) {
            glBindTexture(GL_TEXTURE_2D, texture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(
                GL_TEXTURE_2D, 0, GL_RGBA32F, 2, 64, 0, GL_RGBA, GL_FLOAT, values
            );
        };
        createCoefficientTexture(m_scalerCoefficients, &coef_scale[0][0]);
        createCoefficientTexture(m_usmCoefficients, &coef_usm[0][0]);

        glBindBuffer(GL_UNIFORM_BUFFER, m_configBuffer);
        glBufferData(GL_UNIFORM_BUFFER, sizeof(NISConfig), nullptr, GL_DYNAMIC_DRAW);

        glUseProgram(m_program);
        m_inputUniform = glGetUniformLocation(m_program, "in_texture");
        m_scalerUniform = glGetUniformLocation(m_program, "coef_scaler");
        m_usmUniform = glGetUniformLocation(m_program, "coef_usm");
        auto const blockIndex = glGetUniformBlockIndex(m_program, "NISParams");
        if (m_inputUniform < 0 || m_scalerUniform < 0 || m_usmUniform < 0 ||
            blockIndex == GL_INVALID_INDEX) {
            log::error("[NVIDIA NIS] Required compute bindings are missing");
            destroyResources();
            return false;
        }
        glUniform1i(m_inputUniform, 0);
        glUniform1i(m_scalerUniform, 1);
        glUniform1i(m_usmUniform, 2);
        glUniformBlockBinding(m_program, blockIndex, 0);
        log::info("[NVIDIA NIS] GLES 3.1 NVScaler compute path initialized");
        return true;
#else
        log::warn("[NVIDIA NIS] This compute implementation is currently Android GLES 3.1 only");
        return false;
#endif
    }

    bool NISRenderer::prepare(GLsizei outputWidth, GLsizei outputHeight) {
        if (outputWidth <= 0 || outputHeight <= 0 || !initialize()) return false;
        if (outputWidth != m_outputWidth || outputHeight != m_outputHeight) {
#ifdef GEODE_IS_ANDROID
            if (!m_outputTexture) glGenTextures(1, &m_outputTexture);
            if (!m_outputTexture) return false;
            glBindTexture(GL_TEXTURE_2D, m_outputTexture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(
                GL_TEXTURE_2D, 0, GL_RGBA8, outputWidth, outputHeight, 0,
                GL_RGBA, GL_UNSIGNED_BYTE, nullptr
            );
            m_outputWidth = outputWidth;
            m_outputHeight = outputHeight;
#else
            return false;
#endif
        }
        return m_presentRenderer.prepare(
            bv::shaders::kRenderScaleShader, outputWidth, outputHeight
        );
    }

    bool NISRenderer::apply(
        GLuint inputTexture, GLsizei inputWidth, GLsizei inputHeight,
        GLsizei outputWidth, GLsizei outputHeight, GLfloat sharpness
    ) {
#ifdef GEODE_IS_ANDROID
        if (!inputTexture || inputWidth <= 0 || inputHeight <= 0 ||
            !prepare(outputWidth, outputHeight)) {
            return false;
        }

        NISConfig config{};
        if (!NVScalerUpdateConfig(
            config, std::clamp(sharpness, 0.f, 1.f),
            0, 0, static_cast<uint32_t>(inputWidth), static_cast<uint32_t>(inputHeight),
            static_cast<uint32_t>(inputWidth), static_cast<uint32_t>(inputHeight),
            0, 0, static_cast<uint32_t>(outputWidth), static_cast<uint32_t>(outputHeight),
            static_cast<uint32_t>(outputWidth), static_cast<uint32_t>(outputHeight),
            NISHDRMode::None
        )) {
            // NVIDIA NVScaler officially supports 1x to 2x upscaling.
            // Out-of-range render scales use the normal shared-sharpness fallback.
            return false;
        }

        GlStateGuard state;
        GLint previousImageName = 0;
        GLint previousImageLevel = 0;
        GLint previousImageLayered = 0;
        GLint previousImageLayer = 0;
        GLint previousImageAccess = GL_READ_ONLY;
        GLint previousImageFormat = GL_RGBA8;
        GLint previousIndexedUbo = 0;
        GLint previousGenericUbo = 0;
        glGetIntegeri_v(GL_IMAGE_BINDING_NAME, 0, &previousImageName);
        glGetIntegeri_v(GL_IMAGE_BINDING_LEVEL, 0, &previousImageLevel);
        glGetIntegeri_v(GL_IMAGE_BINDING_LAYERED, 0, &previousImageLayered);
        glGetIntegeri_v(GL_IMAGE_BINDING_LAYER, 0, &previousImageLayer);
        glGetIntegeri_v(GL_IMAGE_BINDING_ACCESS, 0, &previousImageAccess);
        glGetIntegeri_v(GL_IMAGE_BINDING_FORMAT, 0, &previousImageFormat);
        glGetIntegeri_v(GL_UNIFORM_BUFFER_BINDING, 0, &previousIndexedUbo);
        glGetIntegerv(GL_UNIFORM_BUFFER_BINDING, &previousGenericUbo);

        glBindBuffer(GL_UNIFORM_BUFFER, m_configBuffer);
        glBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof(NISConfig), &config);
        glBindBufferBase(GL_UNIFORM_BUFFER, 0, m_configBuffer);

        glUseProgram(m_program);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, inputTexture);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, m_scalerCoefficients);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, m_usmCoefficients);
        glBindImageTexture(0, m_outputTexture, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);

        constexpr GLuint blockWidth = 32;
        constexpr GLuint blockHeight = 24;
        glDispatchCompute(
            (static_cast<GLuint>(outputWidth) + blockWidth - 1) / blockWidth,
            (static_cast<GLuint>(outputHeight) + blockHeight - 1) / blockHeight,
            1
        );
        glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);

        if (previousImageName) {
            glBindImageTexture(
                0, static_cast<GLuint>(previousImageName), previousImageLevel,
                previousImageLayered ? GL_TRUE : GL_FALSE, previousImageLayer,
                previousImageAccess, static_cast<GLenum>(previousImageFormat)
            );
        } else {
            glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
        }
        glBindBufferBase(GL_UNIFORM_BUFFER, 0, static_cast<GLuint>(previousIndexedUbo));
        glBindBuffer(GL_UNIFORM_BUFFER, static_cast<GLuint>(previousGenericUbo));

        // Present the compute result through the existing premultiplied-alpha
        // fullscreen path. Sharpness is already part of NVScaler's config.
        m_presentRenderer.apply(m_outputTexture, 0.f);
        return true;
#else
        (void)inputTexture;
        (void)inputWidth;
        (void)inputHeight;
        (void)outputWidth;
        (void)outputHeight;
        (void)sharpness;
        return false;
#endif
    }

    void NISRenderer::destroyResources() {
#ifdef GEODE_IS_ANDROID
        if (m_outputTexture) glDeleteTextures(1, &m_outputTexture);
        if (m_usmCoefficients) glDeleteTextures(1, &m_usmCoefficients);
        if (m_scalerCoefficients) glDeleteTextures(1, &m_scalerCoefficients);
        if (m_configBuffer) glDeleteBuffers(1, &m_configBuffer);
        if (m_program) glDeleteProgram(m_program);
#endif
        m_outputTexture = 0;
        m_usmCoefficients = 0;
        m_scalerCoefficients = 0;
        m_configBuffer = 0;
        m_program = 0;
        m_inputUniform = -1;
        m_scalerUniform = -1;
        m_usmUniform = -1;
        m_outputWidth = 0;
        m_outputHeight = 0;
        m_attempted = false;
        m_presentRenderer.reset();
    }

    void NISRenderer::reset() {
        destroyResources();
    }

} // namespace bv::render
