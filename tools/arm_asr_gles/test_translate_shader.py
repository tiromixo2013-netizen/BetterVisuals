import unittest
from translate_shader import TranslationError, translate

class TranslateShaderTests(unittest.TestCase):
    def test_half_ffx_fract_overloads_do_not_collide_after_widening(self):
        source = """#version 450
float ffxFract(float x) { return fract(x); }
float16_t ffxFract(float16_t x) { return fract(x); }
f16vec2 ffxFract(f16vec2 x) { return fract(x); }
void main() {}
"""
        out, _ = translate(source)
        self.assertEqual(out.count("ffxFract("), 1)
        self.assertIn("float ffxFract(float x)", out)

    def test_half_ffx_lerp_overloads_do_not_collide_after_widening(self):
        source = """#version 450
vec2 ffxLerp(vec2 a, vec2 b, float t) { return mix(a, b, t); }
f16vec2 ffxLerp(f16vec2 a, f16vec2 b, float16_t t) { return mix(a, b, t); }
void main() {}
"""
        out, _ = translate(source)
        self.assertEqual(out.count("ffxLerp("), 1)
        self.assertIn("vec2 ffxLerp(vec2 a, vec2 b, float t)", out)

    def test_half_ffx_saturate_overloads_do_not_collide_after_widening(self):
        source = """#version 450
float ffxSaturate(float x) { return clamp(x, 0.0, 1.0); }
f16vec2 ffxSaturate(f16vec2 x) { return clamp(x, 0.0, 1.0); }
void main() {}
"""
        out, _ = translate(source)
        self.assertEqual(out.count("ffxSaturate("), 1)
        self.assertIn("float ffxSaturate(float x)", out)

    def test_non_ffx_half_overload_is_removed_before_widening(self):
        source = """#version 450
void InitializeNewLockSample(float x) { }
void InitializeNewLockSample(FfxFloat16 x) { }
void main() { InitializeNewLockSample(1.0); }
"""
        out, _ = translate(source)
        self.assertEqual(out.count("InitializeNewLockSample("), 2)
        self.assertNotIn("FfxFloat16", out)

    def test_half_return_overload_removed_even_when_arguments_are_full_width(self):
        source = """#version 450
uint ffxUnpackF16(uint x) { return x; }
f16vec2 ffxUnpackF16(uint x) { return unpackFloat2x16(x); }
void main() {}
"""
        out, _ = translate(source)
        self.assertEqual(out.count("ffxUnpackF16("), 1)
        self.assertIn("uint ffxUnpackF16(uint x)", out)
        self.assertNotIn("vec2 ffxUnpackF16", out)

    def test_half_argument_helper_removal_keeps_no_orphan_return_type(self):
        source = """#version 450
uvec2 ffxFloat16x4ToUint32x2(f16vec4 x) { return uvec2(0u); }
void main() {}
"""
        out, _ = translate(source)
        self.assertNotIn("ffxFloat16x4ToUint32x2", out)
        self.assertNotRegex(out, r"(?m)^\\s*uvec2\\s*$")

    def test_int16_and_uint16_helper_overloads_do_not_collide_after_widening(self):
        source = """#version 450
int ffxMin(int x, int y) { return min(x, y); }
int16_t ffxMin(int16_t x, int16_t y) { return min(x, y); }
uint ffxMax(uint x, uint y) { return max(x, y); }
u16vec2 ffxMax(u16vec2 x, u16vec2 y) { return max(x, y); }
void main() {}
"""
        out, _ = translate(source)
        self.assertEqual(out.count("ffxMin("), 1)
        self.assertEqual(out.count("ffxMax("), 1)
        self.assertIn("int ffxMin(int x, int y)", out)
        self.assertIn("uint ffxMax(uint x, uint y)", out)

    def test_int16_arithmetic_types_lower_to_gles_32bit_types(self):
        source = """#version 450
int16_t a; uint16_t b;
i16vec2 c; u16vec4 d;
void main() {}
"""
        out, _ = translate(source)
        self.assertIn("int a", out)
        self.assertIn("uint b", out)
        self.assertIn("ivec2 c", out)
        self.assertIn("uvec4 d", out)
        for token in ("int16_t", "uint16_t", "i16vec", "u16vec"):
            self.assertNotIn(token, out)

    def test_float16_vectors_lower_to_gles_float_vectors(self):
        source = """#version 450\nf16vec2 a; f16vec4 b;\nvoid main() { vec2 c = vec2(a); }\n"""
        out, _ = translate(source)
        self.assertIn("vec2 a", out)
        self.assertIn("vec4 b", out)
        self.assertNotIn("f16vec", out)

    def test_float16_scalar_and_matrix_types_lower_for_gles(self):
        source = """#version 450
float16_t a;
f16mat3 b;
f16mat2x4 c;
void main() {}
"""
        out, _ = translate(source)
        self.assertIn("float a", out)
        self.assertIn("mat3 b", out)
        self.assertIn("mat2x4 c", out)
        self.assertNotIn("float16_t", out)
        self.assertNotIn("f16mat", out)

    def test_float16_pack_unpack_helpers_lower_to_gles_core(self):
        source = """#version 450
vec4 decode(uvec2 x) { return vec4(unpackFloat2x16(x.x), unpackFloat2x16(x.y)); }
uvec2 encode(vec4 x) { return uvec2(packFloat2x16(x.xy), packFloat2x16(x.zw)); }
void main() {}
"""
        out, _ = translate(source)
        self.assertIn("unpackHalf2x16(x.x)", out)
        self.assertIn("packHalf2x16(x.xy)", out)
        self.assertNotIn("unpackFloat2x16", out)
        self.assertNotIn("packFloat2x16", out)

    def test_float_zero_comparison_is_typed_for_gles(self):
        source = """#version 450
float MinDividedByMax(const float v0, const float v1) {
    float m = ffxMax(v0, v1);
    return m != 0 ? min(v0, v1) / m : 0;
}
void main() {}
"""
        out, _ = translate(source)
        self.assertIn("return m != 0.0 ?", out)
        self.assertRegex(out, r":\s+0\.0;")

    def test_float_local_integer_initializer_is_typed_for_gles(self):
        source = """#version 450
float RGBToPerceivedLuma(float x) { float perceived = 0; return perceived + x; }
void main() {}
"""
        out, _ = translate(source)
        self.assertIn("float perceived = 0.0;", out)

    def test_integer_resource_size_is_cast_before_float_vector_multiply(self):
        source = """#version 450
vec2 ClampUv(vec2 fUv, ivec2 iTextureSize) {
    const vec2 fSampleLocation = fUv * iTextureSize;
    return fSampleLocation;
}
void main() {}
"""
        out, _ = translate(source)
        self.assertIn("fUv * vec2(iTextureSize)", out)

    def test_integer_pixel_position_is_cast_before_half_pixel_offset(self):
        source = """#version 450
vec2 PixelUv(ivec2 iPxPos, ivec2 iSize) {
    vec2 fUv = (iPxPos + float(0.5)) / iSize;
    return fUv;
}
void main() {}
"""
        out, _ = translate(source)
        self.assertIn("(vec2(iPxPos) + vec2(0.5)) / vec2(iSize)", out)

    def test_runtime_ffx_initializer_is_not_const_in_gles(self):
        source = """#version 450
float ffxMax(float a, float b) { return max(a, b); }
float MinDividedByMax(const float v0, const float v1) {
    const float m = ffxMax(v0, v1);
    return m != 0.0 ? min(v0, v1) / m : 0.0;
}
void main() {}
"""
        out, _ = translate(source)
        self.assertIn("float m = ffxMax(v0, v1);", out)
        self.assertNotIn("const float m =", out)

    def test_arm_scalar_ffxmax_broadcast_lowers_for_gles(self):
        source = """#version 450
float ffxMax(float a, float b) { return max(a, b); }
vec3 Tonemap(vec3 color) {
    return color / (ffxMax(ffxMax(0.0, color.r), ffxMax(color.g, color.b)) + 1.0).xxx;
}
vec3 Contribution(float a, float b, float c) { return ffxMax(a, ffxMax(b, c)).xxx; }
void main() {}
"""
        out, _ = translate(source)
        self.assertIn("vec3(ffxMax(ffxMax(0.0, color.r), ffxMax(color.g, color.b)) + 1.0)", out)
        self.assertIn("vec3(ffxMax(a, ffxMax(b, c)))", out)
        self.assertNotIn(".xxx", out)

    def test_texture_sampler_and_ubo_conversion(self):
        source = """#version 450
layout(set = 0, binding = 2, std140) uniform Params { vec4 p; } cb;
layout(set = 0, binding = 0) uniform sampler s_PointClamp;
layout(set = 0, binding = 1) uniform sampler s_LinearClamp;
layout(set = 1, binding = 3) uniform texture2D colorTex;
void main() {
 vec4 a = textureLod(sampler2D(colorTex, s_LinearClamp), vec2(0.5), 0.0);
 vec4 b = texelFetch(colorTex, ivec2(0), 0);
}
"""
        out, meta = translate(source)
        self.assertIn("#version 320 es", out)
        self.assertIn("layout(std140, binding = 2)", out)
        self.assertIn("uniform sampler2D colorTex__linear", out)
        self.assertNotIn("sampler2D(colorTex__", out)
        self.assertIn("textureLod(colorTex__linear", out)
        self.assertIn("precision highp sampler2D;", out)
        self.assertIn("precision highp image2D;", out)
        self.assertIn("uniform sampler2D colorTex__point", out)
        self.assertIn("texelFetch(colorTex__point", out)
        self.assertEqual(meta["sampler_uniform_count"], 2)

    def test_arm_uint_bitfield_wrapper_avoids_builtin_overload_collision(self):
        source = """#version 450
FfxUInt32 bitfieldExtract(FfxUInt32 src, FfxUInt32 off, FfxUInt32 bits)
{
    return bitfieldExtract(src, FfxInt32(off), FfxInt32(bits));
}
void main() {
    uint value = bitfieldExtract(7u, 1u, 2u);
}
"""
        out, _ = translate(source)
        self.assertIn("FfxUInt32 ffxBitfieldExtractU32(", out)
        self.assertIn("return bitfieldExtract(src, FfxInt32(off), FfxInt32(bits));", out)
        self.assertIn("uint value = ffxBitfieldExtractU32(7u, 1u, 2u);", out)

    def test_preprocessed_uint_bitfield_wrapper_avoids_builtin_collision(self):
        source = """#version 450
uint bitfieldExtract(uint src, uint off, uint bits)
{
    return bitfieldExtract(src, int(off), int(bits));
}
void main() {
    uint value = bitfieldExtract(7u, 1u, 2u);
}
"""
        out, _ = translate(source)
        self.assertIn("uint ffxBitfieldExtractU32(", out)
        self.assertIn("return bitfieldExtract(src, int(off), int(bits));", out)
        self.assertIn("uint value = ffxBitfieldExtractU32(7u, 1u, 2u);", out)

    def test_arm_uint_bitfield_insert_helper_avoids_builtin_collision(self):
        source = """#version 450
FfxUInt32 bitfieldInsert(FfxUInt32 src, FfxUInt32 ins, FfxUInt32 mask)
{
    return bitfieldInsert(src, ins, int(findLSB(mask)), int(bitCount(mask)));
}
void main() {
    uint value = bitfieldInsert(7u, 1u, 2u);
}
"""
        out, _ = translate(source)
        self.assertIn("FfxUInt32 ffxBitfieldInsertU32(", out)
        self.assertIn("return bitfieldInsert(src, ins, int(findLSB(mask)), int(bitCount(mask)));", out)
        self.assertIn("uint value = ffxBitfieldInsertU32(7u, 1u, 2u);", out)

    def test_preprocessed_uint_bitfield_insert_helper_avoids_builtin_collision(self):
        source = """#version 450
uint bitfieldInsert(uint src, uint ins, uint mask)
{
    return bitfieldInsert(src, ins, int(findLSB(mask)), int(bitCount(mask)));
}
void main() {
    uint value = bitfieldInsert(7u, 1u, 2u);
}
"""
        out, _ = translate(source)
        self.assertIn("uint ffxBitfieldInsertU32(", out)
        self.assertIn("return bitfieldInsert(src, ins, int(findLSB(mask)), int(bitCount(mask)));", out)
        self.assertIn("uint value = ffxBitfieldInsertU32(7u, 1u, 2u);", out)

    def test_ubo_binding_arithmetic_expression(self):
        source = """#version 450
layout(set = 0, binding = 0 + 2, std140) uniform Params { vec4 p; } cb;
void main() {}
"""
        out, _ = translate(source)
        self.assertIn("layout(std140, binding = 2)", out)

    def test_integer_texture_uses_unsigned_sampler(self):
        source = """#version 450
layout(set = 1, binding = 0) uniform utexture2D depthTex;
void main() { uvec4 v = texelFetch(depthTex, ivec2(0), 0); }
"""
        out, meta = translate(source)
        self.assertIn("uniform usampler2D depthTex__point", out)
        self.assertEqual(meta["textures"]["depthTex"]["point"]["texture_unit"], 0)

    def test_image_size_uses_point_sampler_uniform(self):
        source = """#version 450\nlayout(set = 1, binding = 0) uniform texture2D inputTex;\nvoid main() { ivec2 s = imageSize(inputTex); }\n"""
        out, meta = translate(source)
        self.assertIn("uniform sampler2D inputTex__point", out)
        self.assertIn("textureSize(inputTex__point, 0)", out)

    def test_unexpanded_include_fails_closed(self):
        with self.assertRaisesRegex(TranslationError, "unexpanded"):
            translate('#version 450\n#include "x.glsl"\n')

    def test_unprocessed_conditionals_fail_closed(self):
        with self.assertRaisesRegex(TranslationError, "preprocess"):
            translate("#version 450\n#if FEATURE\nvoid main(){}\n#endif\n")

    def test_unknown_descriptor_layout_fails_closed(self):
        with self.assertRaisesRegex(TranslationError, "descriptor-set"):
            translate("#version 450\nlayout(set = 2, binding = 0) uniform sampler2D x;\n")

    def test_upstream_arm_bitfield_insert_mask_keeps_native_four_argument_call(self):
        source = """#version 450
FfxUInt32 bitfieldInsert(FfxUInt32 src, FfxUInt32 ins, FfxUInt32 mask)
{
    return (ins & mask) | (src & (~mask));
}
FfxUInt32 bitfieldInsertMask(FfxUInt32 src, FfxUInt32 ins, FfxUInt32 bits)
{
    return bitfieldInsert(src, ins, 0, FfxInt32(bits));
}
void main() {
    uint value = bitfieldInsert(7u, 1u, 2u);
}
"""
        out, _ = translate(source)
        self.assertIn("FfxUInt32 ffxBitfieldInsertU32(", out)
        self.assertIn("return bitfieldInsert(src, ins, 0, FfxInt32(bits));", out)
        self.assertIn("uint value = ffxBitfieldInsertU32(7u, 1u, 2u);", out)

if __name__ == "__main__":
    unittest.main()
