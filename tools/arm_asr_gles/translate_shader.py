#!/usr/bin/env python3
"""Strict first-pass Vulkan GLSL -> GLSL ES 3.20 resource-interface translator.

Input must be a fully preprocessed, include-expanded single shader translation
unit. Unsupported Vulkan constructs fail closed; this is not a general GLSL parser.
"""
from __future__ import annotations

import argparse
import ast
import json
import re
import sys
from pathlib import Path

class TranslationError(RuntimeError):
    pass

LAYOUT_RE = re.compile(r"layout\s*\(([^)]*)\)\s*uniform\s+(texture2D|utexture2D)\s+([A-Za-z_]\w*)\s*;")
SAMPLER_CALL_RE = re.compile(r"\b(u?sampler2D)\s*\(\s*([A-Za-z_]\w*)\s*,\s*(s_PointClamp|s_LinearClamp)\s*\)")
SAMPLER_DECL_RE = re.compile(r"layout\s*\(\s*set\s*=\s*0\s*,\s*binding\s*=\s*[01]\s*\)\s*uniform\s+sampler\s+s_(?:Point|Linear)Clamp\s*;")
UBO_RE = re.compile(r"layout\s*\(\s*set\s*=\s*0\s*,\s*binding\s*=\s*([^,]+?)\s*,\s*std140\s*\)")
IMAGE_LAYOUT_RE = re.compile(r"layout\s*\(\s*set\s*=\s*1\s*,\s*binding\s*=\s*([0-9]+)\s*,\s*([A-Za-z0-9_]+)\s*\)")
SET_BINDING_RE = re.compile(r"layout\s*\(\s*set\s*=\s*1\s*,\s*binding\s*=\s*([0-9]+)\s*\)")

def _integer_layout_value(expression: str) -> int:
    """Resolve a preprocessed integer layout expression without eval()."""
    try:
        node = ast.parse(expression.strip(), mode="eval").body
    except SyntaxError as error:
        raise TranslationError(f"invalid integer layout expression: {expression}") from error

    def visit(item):
        if isinstance(item, ast.Constant) and isinstance(item.value, int):
            return item.value
        if isinstance(item, ast.UnaryOp) and isinstance(item.op, (ast.UAdd, ast.USub)):
            value = visit(item.operand)
            return value if isinstance(item.op, ast.UAdd) else -value
        if isinstance(item, ast.BinOp) and isinstance(item.op, (ast.Add, ast.Sub, ast.Mult, ast.FloorDiv)):
            left, right = visit(item.left), visit(item.right)
            if isinstance(item.op, ast.Add):
                return left + right
            if isinstance(item.op, ast.Sub):
                return left - right
            if isinstance(item.op, ast.Mult):
                return left * right
            if right == 0:
                raise TranslationError("division by zero in integer layout expression")
            return left // right
        raise TranslationError(f"unsupported integer layout expression: {expression}")

    return visit(node)


def translate(source: str) -> tuple[str, dict]:
    if re.search(r"^\s*#\s*include\b", source, re.M):
        raise TranslationError("unexpanded #include remains; run expand_includes.py first")
    if re.search(r"^\s*#\s*if(?:n?def)?\b", source, re.M):
        raise TranslationError("conditional macros remain; preprocess the shader before translation")
    if re.search(r"^\s*#\s*extension\s+GL_EXT_samplerless_texture_functions\b", source, re.M):
        raise TranslationError("samplerless texture extension remains; source must be adapted explicitly")
    if re.search(r"^\s*#\s*extension\s+GL_EXT_shader_image_load_formatted\b", source, re.M):
        raise TranslationError("formatted image extension remains; source must be adapted explicitly")

    src = re.sub(r"^\s*#version\s+450\s*$", "#version 320 es", source, count=1, flags=re.M)
    if src == source and not re.search(r"^\s*#version\s+320\s+es\s*$", source, re.M):
        raise TranslationError("expected exactly one #version 450 or #version 320 es directive")
    src = re.sub(r"^\s*#extension\s+GL_GOOGLE_include_directive\s*:\s*(?:require|enable|warn|disable)\s*$", "", src, flags=re.M)

    # GLES 3.2 does not guarantee explicit float16 arithmetic types. Keep
    # Arm FSR2 half-pack/unpack semantics through packHalf2x16/unpackHalf2x16,
    # but use native float vectors for intermediate arithmetic on GLES.
    # Widening half arithmetic types can collapse overloads onto existing
    # 32-bit helpers. Remove every FFX helper whose parameter list uses a
    # half type, retaining its full-precision equivalent.
    def remove_half_helper_overloads(text):
        pattern = re.compile(r"\b([A-Za-z_]\w*)\s*\(([^)]*)\)\s*\{", re.S)
        removals = []
        half_type = re.compile(
            r"\b(?:Ffx(?:Float|Int|UInt)16(?:x[234])?|float16_t|int16_t|uint16_t|f16vec[234]|i16vec[234]|u16vec[234]|f16mat[234](?:x[234])?)\b"
        )
        for match in pattern.finditer(text):
            # Half-return helpers also collide after widening, even when their
            # arguments are full-width (for example ffxUnpackF16(uint)).
            prefix = text[:match.start()]
            return_type = re.search(r"([A-Za-z_]\w*)\s+$", prefix)
            return_is_half = bool(return_type and half_type.fullmatch(return_type.group(1)))
            if not return_is_half and not half_type.search(match.group(2)):
                continue
            # Remove the complete declaration, including its return type. A full-width
            # return with half arguments (for example ffxFloat16x4ToUint32x2)
            # would otherwise leave an orphan `uint`/`uvec2` token.
            start = return_type.start(1) if return_type else match.start()
            depth, cursor = 1, match.end()
            while cursor < len(text) and depth:
                if text[cursor] == "{":
                    depth += 1
                elif text[cursor] == "}":
                    depth -= 1
                cursor += 1
            if depth:
                raise TranslationError(f"unbalanced half helper body: {match.group(1)}")
            removals.append((start, cursor))
        for first, last in reversed(removals):
            text = text[:first] + text[last:]
        return text

    src = remove_half_helper_overloads(src)
    src = re.sub(r"\bfloat16_t\b", "float", src)
    # GLES 3.2 has no core 16-bit integer arithmetic types. Widen these
    # arithmetic types to 32-bit equivalents; packed storage is handled
    # separately by explicit pack/unpack operations.
    src = re.sub(r"\buint16_t\b", "uint", src)
    src = re.sub(r"\bint16_t\b", "int", src)
    src = re.sub(r"\bu16vec([234])\b", r"uvec\1", src)
    src = re.sub(r"\bi16vec([234])\b", r"ivec\1", src)
    src = re.sub(r"\bf16vec([234])\b", r"vec\1", src)
    src = re.sub(r"\bf16mat([234])(?:x([234]))?\b", lambda m: "mat" + m.group(1) + (("x" + m.group(2)) if m.group(2) else ""), src)

    # GLSL unpackFloat2x16/packFloat2x16 expose float16 arithmetic vectors;
    # GLES 3.2 core provides equivalent bit-preserving half pack/unpack ops.
    src = re.sub(r"\bunpackFloat2x16\b", "unpackHalf2x16", src)
    src = re.sub(r"\bpackFloat2x16\b", "packHalf2x16", src)

    # GLSL ES does not allow mixed floating-point and integer vector arithmetic.
    # FSR2 helpers express pixel coordinates as vec2 but keep resource sizes
    # as ivec2; make the conversion explicit before multiplication.
    src = re.sub(r"\b(fUv)\s*\*\s*(iTextureSize|iSize)\b",
                 lambda m: f"{m.group(1)} * vec2({m.group(2)})", src)
    # Pixel-center offsets are floating point, so convert integer pixel vectors
    # before adding the half-pixel offset.
    src = re.sub(r"\b(iPxPos|iPxHrPos)\s*\+\s*float\(\s*0\.5\s*\)",
                 lambda m: f"vec2({m.group(1)}) + vec2(0.5)", src)
    src = re.sub(r"\b(iPxPos|iPxHrPos)\s*\+\s*0\.5f\b",
                 lambda m: f"vec2({m.group(1)}) + vec2(0.5)", src)

    src = re.sub(r"(\s*/\s*)(iSize|iPxDepthSize)\b", r"\1vec2(\2)", src)

    # GLSL ES forbids const locals initialized from runtime expressions.
    # Arm helpers sometimes mark values const even when their initializer
    # calls an ffx* function that depends on function parameters.
    src = re.sub(
        r"\bconst\s+((?:float|int|uint|vec[234]|ivec[234]|uvec[234]))\s+(\w+)\s*=\s*(?=ffx[A-Za-z0-9_]*\s*\()",
        r"\1 \2 = ",
        src,
    )

    # GLSL ES does not implicitly compare float expressions with integer literals.
    # Normalize the zero test in Arm's MinDividedByMax helper.
    src = re.sub(r"(\breturn\s+m\s*!=\s*)0(\s*\?)([^;]*?:\s*)0(\s*;)", r"\g<1>0.0\2\3 0.0\4", src)

    # GLSL ES rejects integer literals in scalar float initializers.
    src = re.sub(r"(\bfloat\s+\w+\s*=\s*)(-?[0-9]+)(\s*;)",
                 lambda m: m.group(1) + m.group(2) + ".0" + m.group(3), src)

    # Arm ASR lock helpers assign integer zero to a float-vector component.
    # GLSL ES rejects the implicit int-to-float assignment accepted by some desktop compilers.
    src = re.sub(r"(\bfLockStatus\s*\[\s*[01]\s*\]\s*=\s*)0(\s*;)", r"\g<1>0.0\g<2>", src)

    # Arm's GLSL core header adds a uint overload named bitfieldExtract.
    # Give this wrapper a unique name while retaining its call to the GLSL
    # built-in, which uses signed offset/width parameters.
    uint_bitfield_wrapper = re.compile(
        r"(?:FfxUInt32|uint)\s+bitfieldExtract\s*\(\s*(?:FfxUInt32|uint)\s+src\s*,"
        r"\s*(?:FfxUInt32|uint)\s+off\s*,\s*(?:FfxUInt32|uint)\s+bits\s*\)"
        r"\s*\{\s*return\s+bitfieldExtract\s*\(\s*src\s*,"
        r"\s*(?:FfxInt32|int)\s*\(\s*off\s*\)\s*,"
        r"\s*(?:FfxInt32|int)\s*\(\s*bits\s*\)\s*\)\s*;\s*\}",
        re.S,
    )
    if uint_bitfield_wrapper.search(src):
        src = uint_bitfield_wrapper.sub(
            lambda m: m.group(0).replace("bitfieldExtract", "ffxBitfieldExtractU32", 1)
                .replace("bitfieldExtract(src,", "__GLSL_BITFIELD_EXTRACT__(src,"),
            src,
            count=1,
        )
        src = re.sub(r"\bbitfieldExtract\s*\(", "ffxBitfieldExtractU32(", src)
        src = src.replace("__GLSL_BITFIELD_EXTRACT__(", "bitfieldExtract(")

    # Arm's GLSL core header adds a three-uint helper named bitfieldInsert.
    # Rename its declaration and external calls, but preserve the helper body:
    # it calls the native four-argument GLSL built-in.
    uint_bitfield_insert_wrapper = re.compile(
        r"((?:FfxUInt32|uint)\s+bitfieldInsert\s*\(\s*"
        r"(?:FfxUInt32|uint)\s+\w+\s*,\s*"
        r"(?:FfxUInt32|uint)\s+\w+\s*,\s*"
        r"(?:FfxUInt32|uint)\s+\w+\s*\)\s*\{[^{}]*\})",
        re.S,
    )
    match = uint_bitfield_insert_wrapper.search(src)
    if match:
        helper = match.group(1).replace("bitfieldInsert", "ffxBitfieldInsertU32", 1)
        src = src[:match.start()] + "__FFXM_BITFIELD_INSERT_HELPER__" + src[match.end():]
        # Rename only three-argument calls. The upstream header also calls the
        # native four-argument GLSL bitfieldInsert from bitfieldInsertMask(),
        # with nested casts such as FfxInt32(bits); a flat regex misclassifies it.
        def rename_three_argument_calls(text):
            token = re.compile(r"\bbitfieldInsert\s*\(")
            pieces = []
            cursor = 0
            while True:
                call = token.search(text, cursor)
                if not call:
                    pieces.append(text[cursor:])
                    break
                open_paren = text.find("(", call.start())
                depth = 0
                commas = 0
                close_paren = None
                for index in range(open_paren, len(text)):
                    char = text[index]
                    if char == "(":
                        depth += 1
                    elif char == ")":
                        depth -= 1
                        if depth == 0:
                            close_paren = index
                            break
                    elif char == "," and depth == 1:
                        commas += 1
                if close_paren is None:
                    raise TranslationError("unbalanced bitfieldInsert call")
                pieces.append(text[cursor:call.start()])
                name = "ffxBitfieldInsertU32" if commas == 2 else "bitfieldInsert"
                pieces.append(name + text[open_paren:close_paren + 1])
                cursor = close_paren + 1
            return "".join(pieces)

        src = rename_three_argument_calls(src)
        src = src.replace("__FFXM_BITFIELD_INSERT_HELPER__", helper)

    # Arm FSR2 occasionally broadcasts a scalar parenthesized expression with .xxx.
    # Parse the immediately preceding balanced parentheses rather than using a
    # DOTALL regex: a regex can accidentally consume earlier function declarations.
    cursor = 0
    while True:
        swizzle = src.find(".xxx", cursor)
        if swizzle < 0:
            break
        close = swizzle - 1
        while close >= 0 and src[close].isspace():
            close -= 1
        if close < 0 or src[close] != ")":
            cursor = swizzle + 4
            continue
        depth = 0
        opening = -1
        for pos in range(close, -1, -1):
            if src[pos] == ")":
                depth += 1
            elif src[pos] == "(":
                depth -= 1
                if depth == 0:
                    opening = pos
                    break
        if opening < 0:
            raise TranslationError("unbalanced scalar .xxx broadcast expression")
        expression = src[opening + 1:close]
        # If the balanced parentheses belong to an ffxMax call, include
        # the function identifier even when its arguments contain nested
        # ffxMax calls. Otherwise this would produce ffxMaxvec3(...).
        prefix = re.search(r"\bffxMax\s*$", src[:opening])
        replace_start = opening
        if prefix:
            replace_start = prefix.start()
            expression = src[replace_start:close + 1]
        elif "ffxMax" not in expression:
            cursor = swizzle + 4
            continue
        replacement = "vec3(" + expression + ")"
        src = src[:replace_start] + replacement + src[swizzle + 4:]
        cursor = replace_start + len(replacement)

    textures = {}
    def texture_decl(match):
        layout, kind, name = match.groups()
        binding_match = re.search(r"\bbinding\s*=\s*([0-9]+)\b", layout)
        if not binding_match:
            raise TranslationError(f"{name}: descriptor binding must be a preprocessed integer")
        textures[name] = {"kind": "uint" if kind == "utexture2D" else "float",
                          "vk_binding": int(binding_match.group(1))}
        return ""
    src = LAYOUT_RE.sub(texture_decl, src)

    # Descriptor-set syntax on storage images is flattened to GLES image binding.
    src = IMAGE_LAYOUT_RE.sub(lambda m: f"layout(binding = {int(m.group(1))}, {m.group(2)})", src)
    # Uniform blocks retain their set-0 binding index; GLES has one binding namespace.
    src = UBO_RE.sub(lambda m: f"layout(std140, binding = {_integer_layout_value(m.group(1))})", src)
    src = SAMPLER_DECL_RE.sub("", src)
    remaining_layout = re.search(r"layout\s*\([^)]*\bset\s*=[^)]*\)", src)
    if remaining_layout:
        raise TranslationError(
            "unhandled descriptor-set layout remains: "
            + remaining_layout.group(0)
        )

    uses = {}
    def sampler_call(match):
        sampler_type, texture, state = match.groups()
        if texture not in textures:
            raise TranslationError(f"sampler constructor references undeclared texture {texture}")
        expected = "uint" if sampler_type.startswith("u") else "float"
        if textures[texture]["kind"] != expected:
            raise TranslationError(f"sampler numeric type mismatch for {texture}")
        variant = "point" if state == "s_PointClamp" else "linear"
        uses.setdefault(texture, set()).add(variant)
        return f"{texture}__{variant}"
    src = SAMPLER_CALL_RE.sub(sampler_call, src)

    # texelFetch/textureSize use the same image but do not depend on filtering.
    for texture, info in textures.items():
        direct = re.search(r"\b(?:texelFetch|textureSize|imageSize)\s*\(\s*" + re.escape(texture) + r"\s*(?:,|\))", src)
        if direct:
            uses.setdefault(texture, set()).add("point")

    next_unit = 0
    declarations = []
    reflection = {"textures": {}, "images": [], "uniform_blocks": []}
    for texture in sorted(uses):
        info = textures[texture]
        sampler_base = "usampler2D" if info["kind"] == "uint" else "sampler2D"
        variants = sorted(uses[texture], key=lambda variant: (variant != "point", variant))
        reflection["textures"][texture] = {}
        for variant in variants:
            uniform = f"{texture}__{variant}"
            declarations.append(f"layout(binding = {next_unit}) uniform {sampler_base} {uniform};")
            reflection["textures"][texture][variant] = {"uniform": uniform, "texture_unit": next_unit}
            # Replace raw texture argument in non-constructor fetch calls.
            src = re.sub(r"(\b(?:texelFetch|textureSize|imageSize)\s*\(\s*)" + re.escape(texture) + r"(\s*(?:,|\)))",
                         rf"\1{uniform}\2", src)
            src = re.sub(r"\bimageSize\s*\(\s*" + re.escape(uniform) + r"\s*\)",
                         f"textureSize({uniform}, 0)", src)
            next_unit += 1

    if declarations:
        version_end = re.search(r"^\s*#version[^\n]*\n", src, re.M)
        if not version_end:
            raise TranslationError("missing version directive after translation")
        src = src[:version_end.end()] + "precision highp float;\nprecision highp int;\nprecision highp sampler2D;\nprecision highp usampler2D;\nprecision highp image2D;\nprecision highp uimage2D;\n" + "\n".join(declarations) + "\n" + src[version_end.end():]
    elif not re.search(r"precision\s+(?:lowp|mediump|highp)\s+float", src):
        src = re.sub(r"(#version[^\n]*\n)", r"\1precision highp float;\nprecision highp int;\n", src, count=1)

    if re.search(r"\bgl_VertexIndex\b", src):
        src = re.sub(r"\bgl_VertexIndex\b", "gl_VertexID", src)
    if re.search(r"\b(?:texture2D|utexture2D)\b", src):
        raise TranslationError("untranslated separate texture type remains")
    if re.search(r"\bset\s*=", src):
        raise TranslationError("Vulkan descriptor-set qualifier remains")
    if "GL_GOOGLE_include_directive" in src:
        raise TranslationError("Google include extension remains")

    reflection["sampler_uniform_count"] = next_unit
    return src, reflection

def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("-o", "--output", type=Path, required=True)
    parser.add_argument("--reflection", type=Path, required=True)
    args = parser.parse_args()
    try:
        translated, reflection = translate(args.input.read_text(encoding="utf-8"))
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(translated, encoding="utf-8", newline="\n")
        args.reflection.write_text(json.dumps(reflection, indent=2, sort_keys=True) + "\n", encoding="utf-8", newline="\n")
    except (OSError, UnicodeError, TranslationError) as error:
        print(f"arm-asr-gles-translate: error: {error}", file=sys.stderr)
        return 2
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
