#pragma once

#include <Geode/cocos/platform/CCGL.h>

#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace bv::render {

using ArmAsrPipelineHandle = std::uint32_t;

enum class ArmAsrShaderStage : std::uint8_t {
    Graphics,
    Compute,
};

struct ArmAsrSamplerBinding {
    std::string_view name;
    GLint textureUnit = 0;
};

struct ArmAsrUniformBlockBinding {
    std::string_view name;
    GLuint bindingPoint = 0;
};

struct ArmAsrGlesPipelineDesc {
    ArmAsrShaderStage stage = ArmAsrShaderStage::Graphics;
    std::string_view vertexSource;
    std::string_view fragmentSource;
    std::string_view computeSource;
    std::vector<ArmAsrSamplerBinding> samplers;
    std::vector<ArmAsrUniformBlockBinding> uniformBlocks;
};

class ArmAsrGlesPipelineRegistry final {
public:
    ArmAsrGlesPipelineRegistry() = default;
    ArmAsrGlesPipelineRegistry(ArmAsrGlesPipelineRegistry const&) = delete;
    ArmAsrGlesPipelineRegistry& operator=(ArmAsrGlesPipelineRegistry const&) = delete;
    ~ArmAsrGlesPipelineRegistry();

    ArmAsrPipelineHandle create(const ArmAsrGlesPipelineDesc& desc);
    GLuint program(ArmAsrPipelineHandle handle) const;
    bool bind(ArmAsrPipelineHandle handle) const;
    bool destroy(ArmAsrPipelineHandle handle);
    void clear();

private:
    ArmAsrPipelineHandle nextHandle();
    std::unordered_map<ArmAsrPipelineHandle, GLuint> m_programs;
    ArmAsrPipelineHandle m_nextHandle = 1;
};

} // namespace bv::render
