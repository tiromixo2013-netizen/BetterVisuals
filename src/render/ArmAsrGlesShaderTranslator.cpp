#include "ArmAsrGlesShaderTranslator.hpp"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <regex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace bv::render {
namespace {

std::string trim(std::string value) {
    auto const first = std::find_if_not(value.begin(), value.end(),
        [](unsigned char c) { return std::isspace(c) != 0; });
    auto const last = std::find_if_not(value.rbegin(), value.rend(),
        [](unsigned char c) { return std::isspace(c) != 0; }).base();
    if (first >= last) return {};
    return std::string(first, last);
}

bool hasToken(std::string_view source, std::string_view token) {
    return source.find(token) != std::string_view::npos;
}

bool lowerUnsignedBitfieldInsertWrapper(std::string& source) {
    // Arm's compatibility wrapper has exactly three arguments. GLES already
    // provides a four-argument bitfieldInsert built-in; calls such as the one
    // inside bitfieldInsertMask must remain untouched.
    const std::regex threeArgumentCall(
        R"((\b)bitfieldInsert(\s*\(\s*[^(),]+\s*,\s*[^(),]+\s*,\s*[^(),]+\s*\)))");
    auto const count = static_cast<std::size_t>(
        std::distance(
            std::sregex_iterator(source.begin(), source.end(), threeArgumentCall),
            std::sregex_iterator()));
    if (count == 0) return true;
    source = std::regex_replace(source, threeArgumentCall, "$1ffxmBitfieldInsert$2");
    return source.find("FfxUInt32 ffxmBitfieldInsert(") != std::string::npos &&
        source.find("FfxUInt32 bitfieldInsert(") == std::string::npos;
}

bool lowerUnsignedBitfieldExtractWrapper(std::string& source) {
    const std::regex wrapperDeclaration(
        R"(\bFfxUInt32\s+bitfieldExtract\s*\()");
    if (!std::regex_search(source, wrapperDeclaration)) return true;

    // Rename the Arm three-argument unsigned wrapper, but preserve the
    // four-argument GLSL ES built-in it delegates to. Match parameter names
    // rather than hard-coding src/off/bits: source formatting and identifiers
    // can vary between expanded include paths.
    const std::regex call(R"(\bbitfieldExtract\s*\()");
    source = std::regex_replace(source, call, "ffxmBitfieldExtract(");

    // Restore the built-in call inside the renamed wrapper without
    // assuming the exact spelling/casts of its three parameters. Upstream
    // revisions use both explicit FfxInt32 casts and equivalent aliases.
    const std::regex wrapperBody(
        R"((\bFfxUInt32\s+ffxmBitfieldExtract\s*\([^)]*\)\s*\{)([^}]*)(\}))");
    bool restored = false;
    for (std::sregex_iterator it(source.begin(), source.end(), wrapperBody), end;
         it != end; ++it) {
        auto const& match = *it;
        auto body = match[2].str();
        const std::regex delegatedCall(R"(\bffxmBitfieldExtract\s*\(([^;]*)\))");
        if (!std::regex_search(body, delegatedCall)) continue;
        body = std::regex_replace(body, delegatedCall, "bitfieldExtract($1)",
            std::regex_constants::format_first_only);
        auto replacementBody = match[1].str() + body + match[3].str();
        source.replace(static_cast<std::size_t>(match.position()),
            static_cast<std::size_t>(match.length()), replacementBody);
        restored = true;
        break;
    }
    return restored &&
        source.find("FfxUInt32 ffxmBitfieldExtract(") != std::string::npos &&
        source.find("FfxUInt32 bitfieldExtract(") == std::string::npos;
}

// GLSL ES does not implement token-pasting. Expanded Arm headers can carry
// HLSL-only typedef macros whose bodies span backslash-continued lines.
// Treat the entire logical #define as one unit so continuation lines are
// handled as well as the first physical line.
std::string neutralizeMacroTokenPasting(std::string source) {
    std::string output;
    output.reserve(source.size());
    std::size_t cursor = 0;
    bool inMacro = false;
    while (cursor < source.size()) {
        auto const end = source.find('\n', cursor);
        auto const length = end == std::string::npos
            ? source.size() - cursor : end - cursor;
        std::string line = source.substr(cursor, length);
        auto const first = line.find_first_not_of(" \t");
        bool const startsMacro = first != std::string::npos &&
            line.compare(first, 7, "#define") == 0;
        if (startsMacro) inMacro = true;
        if (inMacro) {
            std::size_t paste = 0;
            while ((paste = line.find("##", paste)) != std::string::npos) {
                line.replace(paste, 2, "__");
                paste += 2;
            }
        }
        auto const last = line.find_last_not_of(" \t\r");
        bool const continued = last != std::string::npos && line[last] == '\\';
        output += line;
        if (end != std::string::npos) output += '\n';
        inMacro = inMacro && continued;
        if (end == std::string::npos) break;
        cursor = end + 1;
    }
    return output;
}

// Remove Vulkan descriptor-set and binding qualifiers while retaining GLSL
// qualifiers such as location, std140, and image format qualifiers.
bool stripDescriptorLayouts(std::string& source) {
    std::string output;
    output.reserve(source.size());
    std::size_t cursor = 0;

    while (cursor < source.size()) {
        auto const layout = source.find("layout", cursor);
        if (layout == std::string::npos) {
            output.append(source, cursor, std::string::npos);
            break;
        }

        output.append(source, cursor, layout - cursor);
        auto open = layout + 6;
        while (open < source.size() &&
               std::isspace(static_cast<unsigned char>(source[open]))) ++open;
        if (open >= source.size() || source[open] != '(') {
            output.append("layout");
            cursor = layout + 6;
            continue;
        }

        auto const close = source.find(')', open + 1);
        if (close == std::string::npos) return false;

        std::string kept;
        std::size_t partStart = open + 1;
        while (partStart <= close) {
            auto const comma = source.find(',', partStart);
            auto const partEnd = comma == std::string::npos || comma > close
                ? close : comma;
            auto item = trim(source.substr(partStart, partEnd - partStart));
            auto const descriptorSet = std::regex_search(item,
                std::regex(R"(^set\s*=)"));
            auto const descriptorBinding = std::regex_search(item,
                std::regex(R"(^binding\s*=)"));
            if (!descriptorSet && !descriptorBinding && !item.empty()) {
                if (!kept.empty()) kept += ", ";
                kept += item;
            }
            if (partEnd == close) break;
            partStart = partEnd + 1;
        }

        if (!kept.empty()) output += "layout(" + kept + ")";
        cursor = close + 1;
    }

    source.swap(output);
    return true;
}

// The GLES 3.2 fallback is deliberately FP32: float16_t is an optional
// extension and must not leak into shaders selected for the baseline path.
void forceFp32Gles(std::string& source) {
    const std::regex halfDefine(
        R"(^[ \t]*#define[ \t]+FFXM_HALF(?:[ \t]+[01])?[ \t]*$)",
        std::regex_constants::multiline);
    if (std::regex_search(source, halfDefine)) {
        source = std::regex_replace(source, halfDefine, "#define FFXM_HALF 0");
        return;
    }
    const auto versionEnd = source.find('\n', source.find("#version 320 es"));
    if (versionEnd != std::string::npos)
        source.insert(versionEnd + 1, "#define FFXM_HALF 0\n");
}

void normalizeFsr2OptionMacroDefinitions(std::string& source) {
    // The expanded Arm headers can define these options more than once with
    // different replacement bodies. Keep one explicit GLES fallback value.
    static const std::regex optionDefine(
        R"(^[ \t]*#\s*define[ \t]+(FFXM_FSR2_OPTION_LOW_RESOLUTION_MOTION_VECTORS|FFXM_FSR2_OPTION_JITTERED_MOTION_VECTORS)\b[^\n]*(?:\n|$))",
        std::regex_constants::multiline);
    source = std::regex_replace(source, optionDefine, "");
    const auto versionEnd = source.find('\n', source.find("#version 320 es"));
    if (versionEnd == std::string::npos) return;
    source.insert(versionEnd + 1,
        "#ifndef FFXM_FSR2_OPTION_LOW_RESOLUTION_MOTION_VECTORS\n"
        "#define FFXM_FSR2_OPTION_LOW_RESOLUTION_MOTION_VECTORS 0\n"
        "#endif\n"
        "#ifndef FFXM_FSR2_OPTION_JITTERED_MOTION_VECTORS\n"
        "#define FFXM_FSR2_OPTION_JITTERED_MOTION_VECTORS 0\n"
        "#endif\n");
}

void hoistGlesExtensionDirectives(std::string& source) {
    // GLSL ES requires extension directives before non-preprocessor tokens.
    // Preserve each directive and its ordering, but place it directly after
    // #version so expanded headers cannot introduce a late directive.
    std::vector<std::string> directives;
    std::string output;
    output.reserve(source.size());
    // Preserve floating-point arithmetic in upstream Lanczos-style expressions
    // where a float ratio is followed by an integer literal (e.g. 25.0f / 16.0f - 1).
    const std::regex floatRatioMinusInteger(
        R"((\b[0-9]+\.0f?\s*/\s*[0-9]+\.0f?\s*-\s*)([0-9]+)(?![A-Za-z0-9_.]))");
    source = std::regex_replace(source, floatRatioMinusInteger, "$1$2.0");

    std::size_t cursor = 0;
    while (cursor < source.size()) {
        const auto end = source.find('\n', cursor);
        const auto length = end == std::string::npos ? source.size() - cursor : end - cursor;
        const auto line = source.substr(cursor, length);
        const auto first = line.find_first_not_of(" \t\r");
        if (first != std::string::npos && line.compare(first, 10, "#extension") == 0) {
            directives.push_back(line);
        } else {
            output += line;
            if (end != std::string::npos) output += '\n';
        }
        if (end == std::string::npos) break;
        cursor = end + 1;
    }
    source.swap(output);
    const auto versionEnd = source.find('\n', source.find("#version 320 es"));
    if (versionEnd == std::string::npos || directives.empty()) return;
    std::string block;
    for (const auto& directive : directives) block += directive + "\n";
    source.insert(versionEnd + 1, block);
}

void removeGlesIncompatibleExtensionDirectives(std::string& source) {
    std::string output;
    output.reserve(source.size());
    std::size_t cursor = 0;
    while (cursor < source.size()) {
        auto const end = source.find('\n', cursor);
        auto const length = end == std::string::npos ? source.size() - cursor : end - cursor;
        auto const line = source.substr(cursor, length);
        auto const first = line.find_first_not_of(" \t\r");
        // These are Vulkan/desktop-only requirements in the expanded FFXM
        // translation unit. GLES 3.2 has no matching extension; removing the
        // directive is safe only for feature branches that are not selected
        // by the GLES fallback macros. Unsupported operations are diagnosed
        // separately by the compiler and must not be emulated by a fake define.
        static constexpr std::string_view unsupported[] = {
            "GL_GOOGLE_include_directive",
            "GL_EXT_samplerless_texture_functions",
            "GL_EXT_shader_explicit_arithmetic_types",
            "GL_EXT_shader_16bit_storage",
            "GL_ARB_gpu_shader_int64",
            "GL_NV_shader_atomic_int64",
            "GL_KHR_shader_subgroup_arithmetic",
            "GL_KHR_shader_subgroup_ballot",
            "GL_KHR_shader_subgroup_quad",
            "GL_KHR_shader_subgroup_shuffle",
            "GL_EXT_shader_subgroup_extended_types_float16"
        };
        bool const isExtension = first != std::string::npos &&
            line.compare(first, 10, "#extension") == 0;
        bool incompatible = false;
        if (isExtension) {
            for (auto const extension : unsupported) {
                if (line.find(extension, first) != std::string::npos) {
                    incompatible = true;
                    break;
                }
            }
        }
        if (!incompatible) {
            output += line;
            if (end != std::string::npos) output += '\n';
        }
        if (end == std::string::npos) break;
        cursor = end + 1;
    }
    source.swap(output);
}

void normalizeRcasUnsignedZeroInitializers(std::string& source) {
    // FsrRcasCon writes a uint4 constant vector. GLES requires uint zero literals.
    const std::regex functionBody(
        R"((\bFsrRcasCon\s*\([^)]*\)\s*\{)([^}]*)(\}))");
    std::smatch match;
    if (!std::regex_search(source, match, functionBody)) return;
    auto body = match[2].str();
    const std::regex zeroAssignment(R"(\bcon\s*\[\s*[0-9]+\s*\]\s*=\s*0\s*;)");
    std::string rewritten;
    rewritten.reserve(body.size());
    std::size_t cursor = 0;
    for (std::sregex_iterator it(body.begin(), body.end(), zeroAssignment), end; it != end; ++it) {
        const auto& found = *it;
        const auto position = static_cast<std::size_t>(found.position());
        rewritten.append(body, cursor, position - cursor);
        auto statement = found.str();
        const auto zero = statement.rfind('0');
        statement.replace(zero, 1, "0u");
        rewritten += statement;
        cursor = position + static_cast<std::size_t>(found.length());
    }
    rewritten.append(body, cursor, std::string::npos);
    body.swap(rewritten);
    source.replace(static_cast<std::size_t>(match.position()),
        static_cast<std::size_t>(match.length()), match[1].str() + body + match[3].str());
}

void lowerVectorBraceInitializers(std::string& source) {
    // Desktop GLSL accepts C-style aggregate initialization for vectors in
    // some toolchains; GLSL ES 3.20 requires the vector constructor form.
    const std::regex initializer(
        R"(((Ffx(?:Float|Int|UInt)32x[234]|[biu]?vec[234])[ \t]+[A-Za-z_][A-Za-z0-9_]*[ \t]*=[ \t]*)\{([^{}]*)\}([ \t]*;))");
    source = std::regex_replace(source, initializer, "$1$2($3)$4");
}

void lowerSimpleArrayBraceInitializers(std::string& source) {
    const std::regex declaration(
        R"((^[ \t]*)([A-Za-z_][A-Za-z0-9_]*)[ \t]+([A-Za-z_][A-Za-z0-9_]*)[ \t]*\[[ \t]*([0-9]+)[ \t]*\][ \t]*=[ \t]*\{)",
        std::regex_constants::multiline);
    std::size_t cursor = 0;
    while (cursor < source.size()) {
        std::smatch match;
        std::string remaining = source.substr(cursor);
        if (!std::regex_search(remaining, match, declaration)) break;
        const auto start = cursor + static_cast<std::size_t>(match.position());
        const auto open = start + static_cast<std::size_t>(match.length()) - 1;
        const auto close = source.find('}', open + 1);
        if (close == std::string::npos) break;
        auto semicolon = close + 1;
        while (semicolon < source.size() &&
               (source[semicolon] == ' ' || source[semicolon] == '\t' ||
                source[semicolon] == '\r')) ++semicolon;
        if (semicolon >= source.size() || source[semicolon] != ';') {
            cursor = close + 1;
            continue;
        }

        std::vector<std::string> values;
        std::size_t valueStart = open + 1;
        int parenDepth = 0;
        int bracketDepth = 0;
        for (std::size_t i = open + 1; i < close; ++i) {
            if (source[i] == '(') ++parenDepth;
            else if (source[i] == ')') --parenDepth;
            else if (source[i] == '[') ++bracketDepth;
            else if (source[i] == ']') --bracketDepth;
            else if (source[i] == ',' && parenDepth == 0 && bracketDepth == 0) {
                values.push_back(trim(source.substr(valueStart, i - valueStart)));
                valueStart = i + 1;
            }
        }
        auto lastValue = trim(source.substr(valueStart, close - valueStart));
        if (!lastValue.empty()) values.push_back(std::move(lastValue));
        const auto declaredSize = static_cast<std::size_t>(std::stoul(match[4].str()));
        if (values.size() != declaredSize) {
            cursor = semicolon + 1;
            continue;
        }

        const auto indent = match[1].str();
        const auto type = match[2].str();
        const auto name = match[3].str();
        std::string replacement = indent + type + " " + name + "[" +
            std::to_string(declaredSize) + "];\n";
        for (std::size_t i = 0; i < values.size(); ++i)
            replacement += indent + name + "[" + std::to_string(i) +
                "] = " + values[i] + ";\n";
        auto end = semicolon + 1;
        if (end < source.size() && source[end] == '\n') ++end;
        source.replace(start, end - start, replacement);
        cursor = start + replacement.size();
    }
}

// The bundled EASU setup helper initializes a uint4 constant vector
// through a chained assignment. GLSL ES does not implicitly convert the
// integer literal 0 to uint, so retain the value with an unsigned suffix.
void normalizeUnsignedEasuZeroInitializer(std::string& source) {
    const std::regex chainedZero(
        R"(\bcon3\s*\[\s*2\s*\]\s*=\s*con3\s*\[\s*3\s*\]\s*=\s*0\s*;)");
    source = std::regex_replace(source, chainedZero,
        "con3[2] = con3[3] = 0u;");
}

// Arm's FSR2 compute callbacks use signed pixel coordinates while
// some helper call sites carry float viewport dimensions. Preserve the
// original coordinate math by converting only the dimension operand to the
// exact API type expected by ComputeNdc.
void normalizeFsr2ComputeArgumentTypes(std::string& source) {
    const std::regex computeNdcCall(
        R"(\bComputeNdc\s*\(\s*([A-Za-z_][A-Za-z0-9_]*)\s*,\s*([A-Za-z_][A-Za-z0-9_]*)\s*\))");
    source = std::regex_replace(source, computeNdcCall,
        "ComputeNdc(FfxFloat32x2($1), FfxInt32x2($2))");

    // SpdLoadSourceImage receives float pixel coordinates, whereas
    // RenderSize() returns signed integer dimensions in the GLES callbacks.
    const std::regex floatPixelBounds(
        R"(FFXM_LESS_THAN\s*\(\s*tex\s*,\s*RenderSize\s*\(\s*\)\s*\))");
    source = std::regex_replace(source, floatPixelBounds,
        "FFXM_LESS_THAN(tex, FfxFloat32x2(RenderSize()))");
}

void injectGlesSpdFallback(std::string& source) {
    // GLES 3.2 has workgroup barriers but not the optional subgroup quad
    // operations required by SPD's wave path. Upstream expanded headers may
    // define FFXM_GROUP_MEMORY_BARRIER as an object-like or incompatible
    // function-like macro. Remove every upstream definition (including
    // continued definitions), then force the exact GLES 3.2 fallback.
    auto stripMacro = [&](std::string_view macroName) {
        std::string output;
        output.reserve(source.size());
        std::size_t cursor = 0;
        bool skipping = false;
        while (cursor < source.size()) {
            auto const end = source.find('\n', cursor);
            auto const length = end == std::string::npos ? source.size() - cursor : end - cursor;
            auto const line = source.substr(cursor, length);
            auto const first = line.find_first_not_of(" \t");
            // Accept all legal preprocessor spacing forms (#define and
            // # define), and match the macro identifier rather than a
            // substring in an unrelated macro name.
            static const std::regex definePrefix(R"(^[ \\t]*#[ \\t]*define[ \\t]+)");
            std::smatch defineMatch;
            bool const startsDefine = std::regex_search(line, defineMatch, definePrefix);
            if (startsDefine) {
                auto nameStart = static_cast<std::size_t>(defineMatch.length());
                auto nameEnd = nameStart;
                while (nameEnd < line.size() &&
                    (std::isalnum(static_cast<unsigned char>(line[nameEnd])) ||
                     line[nameEnd] == '_')) ++nameEnd;
                if (line.substr(nameStart, nameEnd - nameStart) == macroName)
                    skipping = true;
            }
            if (!skipping) {
                output += line;
                if (end != std::string::npos) output += '\n';
            }
            auto const last = line.find_last_not_of(" \t\r");
            bool const continued = last != std::string::npos && line[last] == '\\';
            if (skipping && !continued) skipping = false;
            if (end == std::string::npos) break;
            cursor = end + 1;
        }
        source.swap(output);
    };
    stripMacro("FFXM_SPD_NO_WAVE_OPERATIONS");
    stripMacro("FFXM_GROUP_MEMORY_BARRIER");

    const auto versionEnd = source.find('\n', source.find("#version 320 es"));
    if (versionEnd == std::string::npos) return;
    source.insert(versionEnd + 1,
        "#undef FFXM_SPD_NO_WAVE_OPERATIONS\n"
        "#define FFXM_SPD_NO_WAVE_OPERATIONS 1\n"
        "#undef FFXM_GROUP_MEMORY_BARRIER\n"
        "#define FFXM_GROUP_MEMORY_BARRIER() barrier()\n");
}

void normalizeTexelFetchIntegerArguments(std::string& source) {
    // texelFetch requires integer texel coordinates and an integer LOD.
    // Earlier float-literal normalization can touch FfxInt32x2 constructors
    // in generated upstream code, so restore integer literals only inside
    // texelFetch's coordinate constructor and final LOD argument.
    const std::regex lod(
        R"((\btexelFetch\s*\([^;]*,\s*)([0-9]+)\.0f?(\s*\)))");
    source = std::regex_replace(source, lod, "$1$2$3");
    const std::regex integerCoord(
        R"((\bFfxInt32x2\s*\(\s*)([0-9]+)\.0f?(\s*,\s*)([0-9]+)\.0f?(\s*\)))");
    source = std::regex_replace(source, integerCoord, "$1$2$3$4$5");
}

void normalizeTextureGatherComponent(std::string& source) {
    // Parse balanced parentheses: texture coordinates may contain nested
    // calls, so a regex stopping at the first ')' misses the selector.
    std::size_t search = 0;
    while ((search = source.find("textureGather", search)) != std::string::npos) {
        const auto open = source.find('(', search + 13);
        if (open == std::string::npos) break;
        int depth = 1;
        std::size_t close = open + 1;
        for (; close < source.size() && depth > 0; ++close) {
            if (source[close] == '(') ++depth;
            else if (source[close] == ')') --depth;
        }
        if (depth != 0) break;
        const auto callEnd = close - 1;
        std::size_t lastComma = std::string::npos;
        int nested = 0;
        for (std::size_t i = open + 1; i < callEnd; ++i) {
            if (source[i] == '(' || source[i] == '[') ++nested;
            else if (source[i] == ')' || source[i] == ']') --nested;
            else if (source[i] == ',' && nested == 0) lastComma = i;
        }
        if (lastComma != std::string::npos) {
            auto first = lastComma + 1;
            while (first < callEnd && std::isspace(static_cast<unsigned char>(source[first]))) ++first;
            auto last = callEnd;
            while (last > first && std::isspace(static_cast<unsigned char>(source[last - 1]))) --last;
            const auto selector = source.substr(first, last - first);
            static const std::regex floatInteger(R"(^([0-9]+)\.0f?$)");
            std::smatch match;
            if (std::regex_match(selector, match, floatInteger))
                source.replace(first, last - first, match[1].str());
        }
        search = callEnd + 1;
    }
}

// GLSL ES textureLod takes a floating-point LOD even when the source
// Vulkan shader spells level zero as an integer literal. Parse the complete
// call so nested coordinate expressions do not confuse argument splitting.
void normalizeTextureLodLevel(std::string& source) {
    std::size_t search = 0;
    while ((search = source.find("textureLod", search)) != std::string::npos) {
        const auto open = source.find('(', search + 10);
        if (open == std::string::npos) break;
        int depth = 1;
        std::size_t close = open + 1;
        for (; close < source.size() && depth > 0; ++close) {
            if (source[close] == '(') ++depth;
            else if (source[close] == ')') --depth;
        }
        if (depth != 0) break;
        const auto callEnd = close - 1;
        std::size_t lastComma = std::string::npos;
        int nested = 0;
        for (std::size_t i = open + 1; i < callEnd; ++i) {
            if (source[i] == '(' || source[i] == '[') ++nested;
            else if (source[i] == ')' || source[i] == ']') --nested;
            else if (source[i] == ',' && nested == 0) lastComma = i;
        }
        if (lastComma != std::string::npos) {
            auto first = lastComma + 1;
            while (first < callEnd && std::isspace(static_cast<unsigned char>(source[first]))) ++first;
            auto last = callEnd;
            while (last > first && std::isspace(static_cast<unsigned char>(source[last - 1]))) --last;
            const auto level = source.substr(first, last - first);
            static const std::regex integerLevel(R"(^[0-9]+[uU]?$)");
            if (std::regex_match(level, integerLevel))
                source.replace(first, last - first, level + ".0");
        }
        search = callEnd + 1;
    }
}

// StoreNewLocks is declared with a float value parameter in Arm's GLSL
// callbacks. Keep the zero argument floating-point; GLES does not implicitly
// convert an integer literal to the scalar float parameter.
// The FSR2 luminance-pyramid callback consumes floating-point pixel
// coordinates, while the generic SPD reduction helper emits signed integers.
// Convert only the first argument of this callback to its declared type.
void normalizeSpdLoadSourceImageCoordinates(std::string& source) {
    std::size_t search = 0;
    while ((search = source.find("SpdLoadSourceImage", search)) != std::string::npos) {
        const auto open = source.find('(', search + 18);
        if (open == std::string::npos) break;
        std::size_t comma = std::string::npos;
        int depth = 0;
        for (std::size_t i = open + 1; i < source.size(); ++i) {
            if (source[i] == '(' || source[i] == '[') ++depth;
            else if (source[i] == ')' || source[i] == ']') {
                if (depth == 0) break;
                --depth;
            } else if (source[i] == ',' && depth == 0) {
                comma = i;
                break;
            }
        }
        if (comma == std::string::npos) break;
        auto first = open + 1;
        while (first < comma && std::isspace(static_cast<unsigned char>(source[first]))) ++first;
        auto last = comma;
        while (last > first && std::isspace(static_cast<unsigned char>(source[last - 1]))) --last;
        const std::string argument = source.substr(first, last - first);
        const std::string prefix = "FfxInt32x2(";
        if (argument.compare(0, prefix.size(), prefix) == 0 &&
            argument.back() == ')') {
            const std::string inner = argument.substr(prefix.size(),
                argument.size() - prefix.size() - 1);
            source.replace(first, last - first, "FfxFloat32x2(" + inner + ")");
            search = first + prefix.size() + inner.size() + 1;
        } else {
            search = comma + 1;
        }
    }
}

void normalizeStoreNewLocksValue(std::string& source) {
    std::size_t search = 0;
    while ((search = source.find("StoreNewLocks", search)) != std::string::npos) {
        const auto open = source.find('(', search + 13);
        if (open == std::string::npos) break;
        const auto comma = source.find(',', open + 1);
        const auto close = comma == std::string::npos ? std::string::npos :
            source.find(')', comma + 1);
        if (comma == std::string::npos || close == std::string::npos) break;
        auto valueStart = comma + 1;
        while (valueStart < close &&
               std::isspace(static_cast<unsigned char>(source[valueStart]))) ++valueStart;
        auto valueEnd = close;
        while (valueEnd > valueStart &&
               std::isspace(static_cast<unsigned char>(source[valueEnd - 1]))) --valueEnd;
        const auto value = source.substr(valueStart, valueEnd - valueStart);
        if (value == "0" || value == "0u" || value == "0U") {
            source.replace(valueStart, valueEnd - valueStart, "0.0");
            search = valueStart + 3;
        } else {
            search = close + 1;
        }
    }
}

void normalizeFfxFloat32IntegerLiterals(std::string& source) {
    // Normalize integer literals only inside known float-valued expressions.
    // Do not rewrite function signatures or unrelated integer assignments.
    const std::regex integerLiteral(R"((^|[^A-Za-z0-9_.])([0-9]+)(?![A-Za-z0-9_.]))");
    std::size_t cursor = 0;
    while (cursor < source.size()) {
        const auto end = source.find('\n', cursor);
        const auto length = end == std::string::npos ? source.size() - cursor : end - cursor;
        auto line = source.substr(cursor, length);
        const auto first = line.find_first_not_of(" \t");
        const bool floatDeclaration = first != std::string::npos &&
            line.compare(first, 10, "FfxFloat32") == 0;
        const bool floatLockAssignment = line.find("fLockStatus[") != std::string::npos &&
            line.find("= 0;") != std::string::npos;
        if (floatDeclaration) {
            const auto equal = line.find('=');
            const auto semicolon = line.find(';', equal == std::string::npos ? 0 : equal + 1);
            if (equal != std::string::npos && semicolon != std::string::npos) {
                auto rhs = line.substr(equal + 1, semicolon - equal - 1);
                // Array subscripts are integer expressions even when the
                // surrounding declaration is float-valued. Protect literal
                // indices before normalizing arithmetic operands.
                std::vector<std::string> arrayIndices;
                const std::regex arrayIndex(R"(\[([0-9]+)\])");
                std::string protectedRhs;
                std::size_t indexCursor = 0;
                for (std::sregex_iterator it(rhs.begin(), rhs.end(), arrayIndex), end;
                     it != end; ++it) {
                    const auto& match = *it;
                    const auto position = static_cast<std::size_t>(match.position());
                    protectedRhs.append(rhs, indexCursor, position - indexCursor);
                    const auto token = "__FFX_ARRAY_INDEX_" +
                        std::to_string(arrayIndices.size()) + "__";
                    arrayIndices.push_back(match.str());
                    protectedRhs += token;
                    indexCursor = position + static_cast<std::size_t>(match.length());
                }
                protectedRhs.append(rhs, indexCursor, std::string::npos);
                protectedRhs = std::regex_replace(protectedRhs, integerLiteral, "$1$2.0");
                for (std::size_t i = 0; i < arrayIndices.size(); ++i) {
                    const auto token = "__FFX_ARRAY_INDEX_" + std::to_string(i) + "__";
                    const auto position = protectedRhs.find(token);
                    if (position != std::string::npos)
                        protectedRhs.replace(position, token.size(), arrayIndices[i]);
                }
                line.replace(equal + 1, semicolon - equal - 1, protectedRhs);
            }
        } else if (floatLockAssignment) {
            const auto assignment = line.find("= 0;");
            line.replace(assignment, 4, "= 0.0;");
        }
        if (line.size() != length || line != source.substr(cursor, length))
            source.replace(cursor, length, line);
        if (end == std::string::npos) break;
        cursor += line.size() + 1;
    }
}

std::string makeUniformName(std::string_view texture, std::string_view sampler) {
    return "u_asr_" + std::string(texture) + "_" + std::string(sampler);
}

// GLSL ES requires const initializers to be compile-time constant expressions.
// Arm's portable FSR2 code has local const temporaries initialized from runtime
// values (for example ffxMax(v0, v1)). Removing const from initialized local
// declarations preserves their values while retaining global constants.
std::string removeLocalConstInitializers(std::string source) {
    static const std::regex localConstPrefix(R"(^([ \t]*)const([ \t]+))");
    std::string output;
    output.reserve(source.size());
    std::size_t lineStart = 0;
    int braceDepth = 0;
    bool inBlockComment = false;

    while (lineStart < source.size()) {
        auto const lineEnd = source.find('\n', lineStart);
        auto const length = lineEnd == std::string::npos
            ? source.size() - lineStart : lineEnd - lineStart;
        std::string line = source.substr(lineStart, length);

        if (braceDepth > 0 && line.find('=') != std::string::npos) {
            std::smatch match;
            if (std::regex_search(line, match, localConstPrefix)) {
                auto const constPosition = static_cast<std::size_t>(match.position(0)) +
                    static_cast<std::size_t>(match.length(1));
                line.erase(constPosition, 5);
            }
        }

        output += line;
        if (lineEnd != std::string::npos) output += '\n';

        for (std::size_t i = 0; i < line.size(); ++i) {
            if (inBlockComment) {
                if (line[i] == '*' && i + 1 < line.size() && line[i + 1] == '/') {
                    inBlockComment = false;
                    ++i;
                }
                continue;
            }
            if (line[i] == '/' && i + 1 < line.size()) {
                if (line[i + 1] == '/') break;
                if (line[i + 1] == '*') {
                    inBlockComment = true;
                    ++i;
                    continue;
                }
            }
            if (line[i] == '{') ++braceDepth;
            else if (line[i] == '}') braceDepth = std::max(0, braceDepth - 1);
        }

        if (lineEnd == std::string::npos) break;
        lineStart = lineEnd + 1;
    }
    return output;
}

} // namespace

ArmAsrGlesShaderTranslation ArmAsrGlesShaderTranslator::translateFragment(
    std::string_view vulkanGlsl) {
    ArmAsrGlesShaderTranslation result;
    if (vulkanGlsl.empty()) {
        result.error = "empty shader source";
        return result;
    }

    result.source.assign(vulkanGlsl);
    auto& source = result.source;

    if (source.find("#version 450") == std::string::npos) {
        result.error = "expected Arm Vulkan GLSL 450 source";
        return result;
    }
    if (hasToken(source, "#include")) {
        result.error = "shader must be include-expanded before GLES translation";
        return result;
    }
    // GLES 3.2 supports fragment-stage image load/store. Keep those
    // declarations intact after stripping Vulkan set/binding qualifiers;
    // the backend image binder supplies units and reflected format/access.
    // Compute invocation IDs and SSBOs remain outside this fragment path.
    if (hasToken(source, "gl_GlobalInvocationID") ||
        hasToken(source, "gl_LocalInvocationID") ||
        hasToken(source, "buffer ")) {
        result.error = "fragment translator does not accept compute-stage resources or storage buffers";
        return result;
    }

    // Convert only the known source dialect. Do not attempt broad textual
    // Vulkan-to-GLES substitutions that could silently change shader meaning.
    // GLSL ES preprocessors do not support token-pasting (##). Arm's FSR2
    // sample helper uses it only for the default Lanczos sampler selection.
    // Materialize that default permutation; non-default variants require a
    // separate explicit shader permutation before they can be enabled.
    const std::regex concatIdLine(
        R"(^[ \t]*#define[ \t]+FFXM_FSR2_CONCAT_ID[ \t]*\([ \t]*x[ \t]*,[ \t]*y[ \t]*\)[ \t]*x[ \t]*##[ \t]*y[ \t]*\r?\n?)",
        std::regex_constants::multiline);
    const std::regex concatLine(
        R"(^[ \t]*#define[ \t]+FFXM_FSR2_CONCAT[ \t]*\([ \t]*x[ \t]*,[ \t]*y[ \t]*\)[ \t]*FFXM_FSR2_CONCAT_ID[ \t]*\([ \t]*x[ \t]*,[ \t]*y[ \t]*\)[ \t]*\r?\n?)",
        std::regex_constants::multiline);
    const std::regex lanczosLine(
        R"(^[ \t]*#define[ \t]+FFXM_FSR2_GET_LANCZOS_SAMPLER1D[ \t]*\([ \t]*x[ \t]*\)[ \t]*FFXM_FSR2_CONCAT[ \t]*\([ \t]*FFXM_FSR2_SAMPLER_1D_[ \t]*,[ \t]*x[ \t]*\)[ \t]*$)",
        std::regex_constants::multiline);
    source = std::regex_replace(source, concatIdLine, "");
    source = std::regex_replace(source, concatLine, "");
    source = std::regex_replace(source, lanczosLine,
        "#define FFXM_FSR2_GET_LANCZOS_SAMPLER1D(x) Lanczos2");
    // The expanded common-types header also carries HLSL-only token-paste
    // macros (16-bit typedef construction) in preprocessor branches that are
    // inactive for GLES. glslang still rejects ## in an inactive macro body,
    // so neutralize only the remaining #define lines after lowering the one
    // active FSR2 Lanczos selector above.
    source = neutralizeMacroTokenPasting(std::move(source));
    if (!lowerUnsignedBitfieldExtractWrapper(source)) {
        result.error = "unable to lower Arm unsigned bitfieldExtract wrapper for GLES";
        return result;
    }
    if (!lowerUnsignedBitfieldInsertWrapper(source)) {
        result.error = "unable to lower Arm unsigned bitfieldInsert wrapper for GLES";
        return result;
    }
    const auto remainingPaste = source.find("##");
    if (remainingPaste != std::string::npos) {
        const auto lineStart = source.rfind(static_cast<char>(10), remainingPaste);
        const auto lineEnd = source.find(static_cast<char>(10), remainingPaste);
        const auto begin = lineStart == std::string::npos ? 0 : lineStart + 1;
        result.error = "GLSL ES fragment source still contains unsupported token-pasting: " +
            source.substr(begin, lineEnd == std::string::npos
                ? std::string::npos : lineEnd - begin);
        return result;
    }

    // Included upstream files may put comments or additional desktop
    // version directives before/after the entrypoint directive. GLES requires
    // exactly one #version at byte zero.
    std::regex const anyVersionDirective(
        R"(^[ \t]*#\s*version\b[^\n]*(?:\n|$))",
        std::regex_constants::multiline);
    source = std::regex_replace(source, anyVersionDirective, "");
    source.insert(0, "#version 320 es\n");
    forceFp32Gles(source);

    if (!stripDescriptorLayouts(source)) {
        result.error = "malformed layout qualifier";
        return result;
    }

    // These Vulkan-only extensions are no longer needed after includes and
    // separate texture/sampler expressions have been translated.
    removeGlesIncompatibleExtensionDirectives(source);
    normalizeFsr2OptionMacroDefinitions(source);
    hoistGlesExtensionDirectives(source);
    normalizeFfxFloat32IntegerLiterals(source);
    normalizeFsr2ComputeArgumentTypes(source);
    normalizeTexelFetchIntegerArguments(source);
    normalizeTextureGatherComponent(source);
    normalizeTextureLodLevel(source);
    normalizeSpdLoadSourceImageCoordinates(source);
    normalizeStoreNewLocksValue(source);
    normalizeUnsignedEasuZeroInitializer(source);
    lowerSimpleArrayBraceInitializers(source);
    lowerVectorBraceInitializers(source);
    normalizeRcasUnsignedZeroInitializers(source);
    if (!lowerUnsignedBitfieldExtractWrapper(source)) {
        result.error = "unable to lower Arm unsigned bitfieldExtract wrapper for GLES";
        return result;
    }
    if (!lowerUnsignedBitfieldInsertWrapper(source)) {
        result.error = "unable to lower Arm unsigned bitfieldInsert wrapper for GLES";
        return result;
    }

    std::unordered_map<std::string, std::string> textureTypes;
    std::regex const textureDeclaration(
        R"(uniform\s+((?:u|i)?texture2D)\s+([A-Za-z_][A-Za-z0-9_]*)\s*;)");
    for (std::sregex_iterator it(source.begin(), source.end(), textureDeclaration), end;
         it != end; ++it) {
        textureTypes.emplace((*it)[2].str(), (*it)[1].str());
    }
    source = std::regex_replace(source, textureDeclaration, "");

    // Vulkan's separate sampler objects become combined GLES sampler uniforms.
    std::regex const separateSamplerDeclaration(
        R"(uniform\s+sampler\s+[A-Za-z_][A-Za-z0-9_]*\s*;)");
    source = std::regex_replace(source, separateSamplerDeclaration, "");

    std::regex const constructor(
        R"(((?:u|i)?sampler2D)\s*\(\s*([A-Za-z_][A-Za-z0-9_]*)\s*,\s*([A-Za-z_][A-Za-z0-9_]*)\s*\))");
    std::unordered_map<std::string, std::size_t> pairIndices;
    auto ensurePair = [&](std::string const& samplerType,
                          std::string const& textureName,
                          std::string const& samplerName) -> std::string {
        auto const texture = textureTypes.find(textureName);
        if (texture == textureTypes.end()) {
            result.error = "sampler operation references an undeclared separate texture: " + textureName;
            return {};
        }

        std::string expectedType = "texture2D";
        if (samplerType == "usampler2D") expectedType = "utexture2D";
        else if (samplerType == "isampler2D") expectedType = "itexture2D";
        if (texture->second != expectedType) {
            result.error = "texture and sampler numeric types do not match: " + textureName;
            return {};
        }

        auto const uniformName = makeUniformName(textureName, samplerName);
        if (!pairIndices.contains(uniformName)) {
            auto const index = result.samplerPairs.size();
            pairIndices.emplace(uniformName, index);
            result.samplerPairs.push_back({
                textureName, samplerName, uniformName,
                static_cast<std::uint32_t>(index)
            });
        }
        return uniformName;
    };

    std::string rewritten;
    rewritten.reserve(source.size() + 1024);
    std::size_t cursor = 0;

    for (std::sregex_iterator it(source.begin(), source.end(), constructor), end;
         it != end; ++it) {
        auto const& match = *it;
        auto const position = static_cast<std::size_t>(match.position());
        rewritten.append(source, cursor, position - cursor);

        auto const uniformName = ensurePair(
            match[1].str(), match[2].str(), match[3].str());
        if (uniformName.empty()) return result;
        rewritten += uniformName;
        cursor = position + static_cast<std::size_t>(match.length());
    }
    rewritten.append(source, cursor, std::string::npos);
    source.swap(rewritten);

    // texelFetch/textureSize on Vulkan separate texture objects are samplerless.
    // GLES requires a combined sampler uniform even though texelFetch ignores
    // filtering; use the point-clamp sampler mapping for these operations.
    std::regex const samplerlessOperation(
        R"((\b(texelFetch|textureSize|textureQueryLevels|textureSamples|textureLod)\s*\(\s*)([A-Za-z_][A-Za-z0-9_]*)(\s*,))");
    rewritten.clear();
    cursor = 0;
    for (std::sregex_iterator it(source.begin(), source.end(), samplerlessOperation), end;
         it != end; ++it) {
        auto const& match = *it;
        auto const position = static_cast<std::size_t>(match.position());
        rewritten.append(source, cursor, position - cursor);
        auto const operation = match[2].str();
        auto const textureName = match[3].str();
        if (textureTypes.contains(textureName)) {
            auto const textureType = textureTypes.at(textureName);
            auto const samplerType = textureType == "utexture2D" ? "usampler2D" :
                textureType == "itexture2D" ? "isampler2D" : "sampler2D";
            // Explicit-LOD history sampling uses the linear-clamp sampler;
            // integer fetches and size queries retain the point-clamp mapping.
            auto const samplerName = operation == "textureLod" ? "s_LinearClamp" : "s_PointClamp";
            auto const uniformName = ensurePair(samplerType, textureName, samplerName);
            if (uniformName.empty()) return result;
            rewritten += match[1].str() + uniformName + match[4].str();
        } else {
            rewritten += match.str();
        }
        cursor = position + static_cast<std::size_t>(match.length());
    }
    rewritten.append(source, cursor, std::string::npos);
    source.swap(rewritten);

    if (!textureTypes.empty() && result.samplerPairs.empty()) {
        result.error = "separate texture declarations were found but no supported sampler constructors were translated";
        return result;
    }

    // Every declared separate texture must be consumed through an explicit
    // texture/sampler pair; direct texture-object use is not valid GLES syntax.
    for (auto const& [textureName, textureType] : textureTypes) {
        (void)textureType;
        bool used = false;
        for (auto const& pair : result.samplerPairs)
            used = used || pair.textureName == textureName;
        if (!used) {
            result.error = "separate texture has an unsupported direct use: " + textureName;
            return result;
        }
    }

    std::string declarations;
    for (auto const& pair : result.samplerPairs) {
        auto const type = textureTypes.at(pair.textureName);
        auto const samplerType = type == "utexture2D" ? "usampler2D" :
            type == "itexture2D" ? "isampler2D" : "sampler2D";
        declarations += "uniform ";
        declarations += samplerType;
        declarations += " ";
        declarations += pair.uniformName;
        declarations += ";\n";
    }

    auto const versionEnd = source.find('\n', source.find("#version 320 es"));
    if (versionEnd == std::string::npos) {
        result.error = "GLSL version directive must end with a newline";
        return result;
    }
    source.insert(versionEnd + 1,
        "#define FFXM_SHADER_PLATFORM_GLES_3_2 1\n"
        "#ifndef FFXM_HLSL_6_2\n#define FFXM_HLSL_6_2 0\n#endif\n"
        "#ifndef FFXM_FSR2_OPTION_INVERTED_DEPTH\n#define FFXM_FSR2_OPTION_INVERTED_DEPTH 0\n#endif\n"
        "#ifndef FFXM_FSR2_OPTION_HDR_COLOR_INPUT\n#define FFXM_FSR2_OPTION_HDR_COLOR_INPUT 0\n#endif\n"
        "#ifndef FFXM_FSR2_OPTION_LOW_RESOLUTION_MOTION_VECTORS\n#define FFXM_FSR2_OPTION_LOW_RESOLUTION_MOTION_VECTORS 0\n#endif\n"
        "#ifndef FFXM_FSR2_OPTION_JITTERED_MOTION_VECTORS\n#define FFXM_FSR2_OPTION_JITTERED_MOTION_VECTORS 0\n#endif\n"
        "#ifndef FFXM_FSR2_OPTION_APPLY_SHARPENING\n#define FFXM_FSR2_OPTION_APPLY_SHARPENING 0\n#endif\n"
        "#ifndef FFXM_FSR2_OPTION_SHADER_OPT_BALANCED\n#define FFXM_FSR2_OPTION_SHADER_OPT_BALANCED 0\n#endif\n"
        "precision highp float;\nprecision highp int;\n"
        "precision highp image2D;\nprecision highp uimage2D;\nprecision highp iimage2D;\n"
        "precision highp sampler2D;\nprecision highp usampler2D;\nprecision highp isampler2D;\n" + declarations);
    // Re-hoist after injected precision/uniform declarations; otherwise the
    // extension directives remain below ordinary GLSL tokens.
    hoistGlesExtensionDirectives(source);
    source = removeLocalConstInitializers(std::move(source));

    if (hasToken(source, "layout(set") || hasToken(source, "layout (set") ||
        hasToken(source, "uniform texture2D") || hasToken(source, "uniform sampler s_")) {
        result.error = "Vulkan descriptor or separate-sampler syntax remains after translation";
        return result;
    }

    return result;
}

ArmAsrGlesShaderTranslation ArmAsrGlesShaderTranslator::translateCompute(
    std::string_view vulkanGlsl) {
    ArmAsrGlesShaderTranslation result;
    if (vulkanGlsl.empty()) {
        result.error = "empty shader source";
        return result;
    }

    result.source.assign(vulkanGlsl);
    auto& source = result.source;
    if (source.find("#version 450") == std::string::npos) {
        result.error = "expected Arm Vulkan GLSL 450 source";
        return result;
    }
    if (hasToken(source, "#include")) {
        result.error = "compute shader must be include-expanded before GLES translation";
        return result;
    }
    // This first compute adapter intentionally supports image resources only.
    // Buffer objects and separate texture/sampler pairs need dedicated binding
    // and format handling and must not be silently rewritten.
    if (hasToken(source, "buffer ")) {
        result.error = "compute shader storage-buffer resources are not supported by this GLES adapter";
        return result;
    }
    if (!hasToken(source, "layout") || !hasToken(source, "local_size_")) {
        result.error = "compute shader is missing an explicit local workgroup layout";
        return result;
    }
    if (!hasToken(source, "void main")) {
        result.error = "compute shader has no main entrypoint";
        return result;
    }

    // Included upstream headers may contain their own desktop #version lines.
    // GLES requires exactly one version directive at byte zero, so normalize
    // the fully expanded translation unit instead of replacing only the first.
    const std::regex anyVersionDirective(
        R"(^[ \t]*#\s*version\b[^\n]*(?:\n|$))",
        std::regex_constants::multiline);
    source = std::regex_replace(source, anyVersionDirective, "");
    source.insert(0, "#version 320 es\n");
    forceFp32Gles(source);
    if (!stripDescriptorLayouts(source)) {
        result.error = "malformed compute layout qualifier";
        return result;
    }

    removeGlesIncompatibleExtensionDirectives(source);
    normalizeFsr2OptionMacroDefinitions(source);
    hoistGlesExtensionDirectives(source);
    normalizeFfxFloat32IntegerLiterals(source);
    normalizeFsr2ComputeArgumentTypes(source);
    normalizeSpdLoadSourceImageCoordinates(source);
    injectGlesSpdFallback(source);
    lowerSimpleArrayBraceInitializers(source);

    std::unordered_map<std::string, std::string> textureTypes;
    std::regex const textureDeclaration(
        R"(uniform\s+((?:u|i)?texture2D)\s+([A-Za-z_][A-Za-z0-9_]*)\s*;)");
    for (std::sregex_iterator it(source.begin(), source.end(), textureDeclaration), end;
         it != end; ++it) textureTypes.emplace((*it)[2].str(), (*it)[1].str());
    source = std::regex_replace(source, textureDeclaration, "");
    std::regex const separateSamplerDeclaration(
        R"(uniform\s+sampler\s+[A-Za-z_][A-Za-z0-9_]*\s*;)");
    source = std::regex_replace(source, separateSamplerDeclaration, "");

    std::regex const constructor(
        R"(((?:u|i)?sampler2D)\s*\(\s*([A-Za-z_][A-Za-z0-9_]*)\s*,\s*([A-Za-z_][A-Za-z0-9_]*)\s*\))");
    std::unordered_map<std::string, std::size_t> pairIndices;
    auto ensurePair = [&](std::string const& samplerType, std::string const& textureName,
                          std::string const& samplerName) -> std::string {
        const auto texture = textureTypes.find(textureName);
        if (texture == textureTypes.end()) {
            result.error = "compute sampler operation references undeclared texture: " + textureName;
            return {};
        }
        std::string expectedType = "texture2D";
        if (samplerType == "usampler2D") expectedType = "utexture2D";
        else if (samplerType == "isampler2D") expectedType = "itexture2D";
        if (texture->second != expectedType) {
            result.error = "compute texture and sampler numeric types do not match: " + textureName;
            return {};
        }
        const auto uniformName = makeUniformName(textureName, samplerName);
        if (!pairIndices.contains(uniformName)) {
            const auto index = result.samplerPairs.size();
            pairIndices.emplace(uniformName, index);
            result.samplerPairs.push_back({textureName, samplerName, uniformName,
                static_cast<std::uint32_t>(index)});
        }
        return uniformName;
    };

    std::string rewritten;
    rewritten.reserve(source.size() + 1024);
    std::size_t cursor = 0;
    for (std::sregex_iterator it(source.begin(), source.end(), constructor), end;
         it != end; ++it) {
        const auto& match = *it;
        const auto position = static_cast<std::size_t>(match.position());
        rewritten.append(source, cursor, position - cursor);
        const auto uniformName = ensurePair(match[1].str(), match[2].str(), match[3].str());
        if (uniformName.empty()) return result;
        rewritten += uniformName;
        cursor = position + static_cast<std::size_t>(match.length());
    }
    rewritten.append(source, cursor, std::string::npos);
    source.swap(rewritten);

    std::regex const samplerlessOperation(
        R"((\b(?:texelFetch|textureSize|textureQueryLevels|textureSamples)\s*\(\s*)([A-Za-z_][A-Za-z0-9_]*)(\s*,))");
    rewritten.clear();
    cursor = 0;
    for (std::sregex_iterator it(source.begin(), source.end(), samplerlessOperation), end;
         it != end; ++it) {
        const auto& match = *it;
        const auto position = static_cast<std::size_t>(match.position());
        rewritten.append(source, cursor, position - cursor);
        const auto textureName = match[2].str();
        if (textureTypes.contains(textureName)) {
            const auto type = textureTypes.at(textureName);
            const auto samplerType = type == "utexture2D" ? "usampler2D" :
                type == "itexture2D" ? "isampler2D" : "sampler2D";
            const auto uniformName = ensurePair(samplerType, textureName, "s_PointClamp");
            if (uniformName.empty()) return result;
            rewritten += match[1].str() + uniformName + match[3].str();
        } else rewritten += match.str();
        cursor = position + static_cast<std::size_t>(match.length());
    }
    rewritten.append(source, cursor, std::string::npos);
    source.swap(rewritten);

    for (const auto& [textureName, textureType] : textureTypes) {
        (void)textureType;
        const bool used = std::any_of(result.samplerPairs.begin(), result.samplerPairs.end(),
            [&](const auto& pair) { return pair.textureName == textureName; });
        if (!used) {
            result.error = "compute shader has unsupported direct separate-texture use: " + textureName;
            return result;
        }
    }

    std::string samplerDeclarations;
    for (const auto& pair : result.samplerPairs) {
        const auto type = textureTypes.at(pair.textureName);
        const auto samplerType = type == "utexture2D" ? "usampler2D" :
            type == "itexture2D" ? "isampler2D" : "sampler2D";
        samplerDeclarations += "uniform ";
        samplerDeclarations += samplerType;
        samplerDeclarations += " ";
        samplerDeclarations += pair.uniformName;
        samplerDeclarations += ";\n";
    }

    const auto versionEnd = source.find('\n', source.find("#version 320 es"));
    if (versionEnd == std::string::npos) {
        result.error = "GLSL version directive must end with a newline";
        return result;
    }
    source.insert(versionEnd + 1,
        "#define FFXM_SHADER_PLATFORM_GLES_3_2 1\n"
        "#ifndef FFXM_FSR2_OPTION_INVERTED_DEPTH\n#define FFXM_FSR2_OPTION_INVERTED_DEPTH 0\n#endif\n"
        "#ifndef FFXM_FSR2_OPTION_HDR_COLOR_INPUT\n#define FFXM_FSR2_OPTION_HDR_COLOR_INPUT 0\n#endif\n"
        "#ifndef FFXM_FSR2_OPTION_LOW_RESOLUTION_MOTION_VECTORS\n#define FFXM_FSR2_OPTION_LOW_RESOLUTION_MOTION_VECTORS 0\n#endif\n"
        "#ifndef FFXM_FSR2_OPTION_JITTERED_MOTION_VECTORS\n#define FFXM_FSR2_OPTION_JITTERED_MOTION_VECTORS 0\n#endif\n"
        "#ifndef FFXM_FSR2_OPTION_APPLY_SHARPENING\n#define FFXM_FSR2_OPTION_APPLY_SHARPENING 0\n#endif\n"
        "#ifndef FFXM_FSR2_OPTION_SHADER_OPT_BALANCED\n#define FFXM_FSR2_OPTION_SHADER_OPT_BALANCED 0\n#endif\n"
        "precision highp float;\nprecision highp int;\n"
        "precision highp image2D;\n"
        "precision highp uimage2D;\nprecision highp iimage2D;\n"
        "precision highp sampler2D;\nprecision highp usampler2D;\nprecision highp isampler2D;\n" +
        samplerDeclarations);
    // Re-hoist after injected precision/sampler declarations.
    hoistGlesExtensionDirectives(source);
    source = removeLocalConstInitializers(std::move(source));

    // Some FFXM source variants append or reintroduce SPD macro definitions
    // while the expanded translation unit is normalized. Install the GLES
    // workgroup-barrier fallback as the final source rewrite, after every
    // include/precision/sampler transformation, so the driver always sees
    // the function-like macro before ffxSpdWorkgroupShuffleBarrier().
    injectGlesSpdFallback(source);
    // Do not rely on the GLSL preprocessor to expand this upstream macro:
    // some Arm SPD header variants leave the call unresolved even after
    // the fallback definition is injected. Use the generic GLES memory barrier, followed by the workgroup rendezvous.
    // This is more conservative than memoryBarrierShared and avoids drivers
    // with incomplete shared-memory barrier parsing.
    static const std::regex unresolvedSpdBarrier(
        R"(\bFFXM_GROUP_MEMORY_BARRIER\s*\(\s*\)\s*;?)");
    source = std::regex_replace(source, unresolvedSpdBarrier,
        "memoryBarrier(); barrier();");

    if (hasToken(source, "layout(set") || hasToken(source, "layout (set") ||
        hasToken(source, "GL_GOOGLE_include_directive")) {
        result.error = "Vulkan descriptor or include syntax remains after compute translation";
        return result;
    }
    return result;
}
 
} // namespace bv::render
