#include "ArmAsrGlesPipelineRegistry.hpp"
#include "GlStateGuard.hpp"

#include <limits>
#include <string>
#include <Geode/Geode.hpp>

using namespace geode::prelude;

#ifndef GL_COMPUTE_SHADER
#define GL_COMPUTE_SHADER 0x91B9
#endif
#ifndef GL_INVALID_INDEX
#define GL_INVALID_INDEX 0xFFFFFFFFu
#endif

namespace {

std::string shaderErrorContext(std::string_view source, std::string_view infoLog) {
    std::string context;
    std::size_t search = 0;
    while ((search = infoLog.find("ERROR: 0:", search)) != std::string_view::npos) {
        search += 9;
        std::size_t numberEnd = search;
        while (numberEnd < infoLog.size() &&
               infoLog[numberEnd] >= '0' && infoLog[numberEnd] <= '9') ++numberEnd;
        if (numberEnd == search) continue;
        std::size_t targetLine = 0;
        for (std::size_t i = search; i < numberEnd; ++i)
            targetLine = targetLine * 10 + static_cast<std::size_t>(infoLog[i] - '0');
        if (targetLine == 0) continue;

        std::size_t lineStart = 0;
        std::size_t currentLine = 1;
        while (currentLine < targetLine && lineStart < source.size()) {
            const auto next = source.find('\n', lineStart);
            if (next == std::string_view::npos) break;
            lineStart = next + 1;
            ++currentLine;
        }
        const auto firstLine = targetLine > 2 ? targetLine - 2 : 1;
        while (currentLine > firstLine && lineStart > 0) {
            const auto previous = source.rfind('\n', lineStart - 2);
            lineStart = previous == std::string_view::npos ? 0 : previous + 1;
            --currentLine;
        }
        const auto lastLine = targetLine + 2;
        for (; currentLine <= lastLine && lineStart < source.size(); ++currentLine) {
            const auto lineEnd = source.find('\n', lineStart);
            context += std::to_string(currentLine) + ": ";
            context.append(source.substr(lineStart,
                lineEnd == std::string_view::npos ? source.size() - lineStart : lineEnd - lineStart));
            context += "\n";
            if (lineEnd == std::string_view::npos) break;
            lineStart = lineEnd + 1;
        }
        if (context.size() > 5000) break;
    }
    return context;
}

GLuint compileStage(GLenum type, std::string_view source) {
    if (source.empty()) return 0;
    GLuint shader = glCreateShader(type);
    if (!shader) return 0;
    auto const* data = source.data();
    auto const length = static_cast<GLint>(source.size());
    glShaderSource(shader, 1, &data, &length);
    glCompileShader(shader);
    GLint compiled = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (compiled != GL_TRUE) {
        GLint infoLength = 0;
        glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &infoLength);
        std::string infoLog;
        if (infoLength > 1) {
            infoLog.resize(static_cast<std::size_t>(infoLength));
            GLsizei written = 0;
            glGetShaderInfoLog(shader, infoLength, &written, infoLog.data());
            if (written >= 0) infoLog.resize(static_cast<std::size_t>(written));
        }
        auto const sourceContext = shaderErrorContext(source, infoLog);
        log::error("[Arm ASR][GLES shader] compile failed: stage={} sourceBytes={} info={}",
            static_cast<unsigned int>(type), source.size(),
            infoLog.empty() ? "<driver returned no shader log>" : infoLog);
        if (!sourceContext.empty())
            log::error("[Arm ASR][GLES shader] source context:\n{}", sourceContext);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

} // namespace

namespace bv::render {

ArmAsrGlesPipelineRegistry::~ArmAsrGlesPipelineRegistry() {
    clear();
}

ArmAsrPipelineHandle ArmAsrGlesPipelineRegistry::nextHandle() {
    for (std::uint64_t attempts = 0;
         attempts < std::numeric_limits<ArmAsrPipelineHandle>::max(); ++attempts) {
        auto handle = m_nextHandle++;
        if (m_nextHandle == 0) m_nextHandle = 1;
        if (handle && !m_programs.contains(handle)) return handle;
    }
    return 0;
}

ArmAsrPipelineHandle ArmAsrGlesPipelineRegistry::create(
    const ArmAsrGlesPipelineDesc& desc
) {
    while (glGetError() != GL_NO_ERROR) {}
    GlStateGuard state;
    GLuint vertex = 0;
    GLuint fragment = 0;
    GLuint compute = 0;

    if (desc.stage == ArmAsrShaderStage::Graphics) {
        vertex = compileStage(GL_VERTEX_SHADER, desc.vertexSource);
        fragment = compileStage(GL_FRAGMENT_SHADER, desc.fragmentSource);
        if (!vertex || !fragment) {
            if (vertex) glDeleteShader(vertex);
            if (fragment) glDeleteShader(fragment);
            return 0;
        }
    } else {
        compute = compileStage(GL_COMPUTE_SHADER, desc.computeSource);
        if (!compute) return 0;
    }

    GLuint programObject = glCreateProgram();
    if (!programObject) {
        if (vertex) glDeleteShader(vertex);
        if (fragment) glDeleteShader(fragment);
        if (compute) glDeleteShader(compute);
        return 0;
    }
    if (vertex) glAttachShader(programObject, vertex);
    if (fragment) glAttachShader(programObject, fragment);
    if (compute) glAttachShader(programObject, compute);
    glLinkProgram(programObject);

    GLint linked = GL_FALSE;
    glGetProgramiv(programObject, GL_LINK_STATUS, &linked);
    if (vertex) glDeleteShader(vertex);
    if (fragment) glDeleteShader(fragment);
    if (compute) glDeleteShader(compute);
    const GLenum linkError = glGetError();
    if (linked != GL_TRUE || linkError != GL_NO_ERROR) {
        GLint infoLength = 0;
        glGetProgramiv(programObject, GL_INFO_LOG_LENGTH, &infoLength);
        std::string infoLog;
        if (infoLength > 1) {
            infoLog.resize(static_cast<std::size_t>(infoLength));
            GLsizei written = 0;
            glGetProgramInfoLog(programObject, infoLength, &written, infoLog.data());
            if (written >= 0) infoLog.resize(static_cast<std::size_t>(written));
        }
        log::error("[Arm ASR][GLES program] link failed: stage={} glError=0x{:04X} info={}",
            static_cast<unsigned int>(desc.stage), static_cast<unsigned int>(linkError),
            infoLog.empty() ? "<driver returned no program log>" : infoLog);
        glDeleteProgram(programObject);
        return 0;
    }

    for (auto const& sampler : desc.samplers) {
        if (sampler.name.empty() || sampler.textureUnit < 0) {
            glDeleteProgram(programObject);
            return 0;
        }
        std::string const samplerName(sampler.name);
        auto const location = glGetUniformLocation(programObject, samplerName.c_str());
        if (location < 0) {
            glDeleteProgram(programObject);
            return 0;
        }
        glUseProgram(programObject);
        glUniform1i(location, sampler.textureUnit);
    }

    if (!desc.uniformBlocks.empty() && !m_api.ready()) {
        glDeleteProgram(programObject);
        return 0;
    }
    for (auto const& block : desc.uniformBlocks) {
        if (block.name.empty()) {
            glDeleteProgram(programObject);
            return 0;
        }
        std::string const blockName(block.name);
        auto const index = m_api.getUniformBlockIndex(programObject, blockName.c_str());
        if (index == GL_INVALID_INDEX) {
            glDeleteProgram(programObject);
            return 0;
        }
        m_api.uniformBlockBinding(programObject, index, block.bindingPoint);
    }

    auto handle = nextHandle();
    if (!handle) {
        glDeleteProgram(programObject);
        return 0;
    }
    m_programs.emplace(handle, programObject);
    return handle;
}

GLuint ArmAsrGlesPipelineRegistry::program(ArmAsrPipelineHandle handle) const {
    auto const it = m_programs.find(handle);
    return it == m_programs.end() ? 0 : it->second;
}

bool ArmAsrGlesPipelineRegistry::bind(ArmAsrPipelineHandle handle) const {
    auto const object = program(handle);
    if (!object) return false;
    glUseProgram(object);
    return glGetError() == GL_NO_ERROR;
}

bool ArmAsrGlesPipelineRegistry::destroy(ArmAsrPipelineHandle handle) {
    auto const it = m_programs.find(handle);
    if (it == m_programs.end()) return false;
    glDeleteProgram(it->second);
    m_programs.erase(it);
    return true;
}

void ArmAsrGlesPipelineRegistry::clear() {
    for (auto const& [handle, object] : m_programs) {
        (void)handle;
        if (object) glDeleteProgram(object);
    }
    m_programs.clear();
}

} // namespace bv::render
