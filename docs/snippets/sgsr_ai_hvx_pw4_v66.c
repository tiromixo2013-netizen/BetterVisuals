/*
 * SGSR AI V66 HVX INT8 pointwise-convolution primitive.
 * One output channel, 32 pixels per 128-byte HVX vector.
 * Compile only with Qualcomm's Hexagon DSP compiler for V66/HVX 128-byte mode.
 * This is a low-level primitive, not a complete neural network or UDO package.
 */
#include <stdint.h>
#include <hexagon_types.h>
#include <hexagon_protos.h>

#if !defined(__hexagon__)
#error "Compile this file with the Hexagon DSP compiler, not the ARM host compiler"
#endif

enum { SGSR_HVX_BYTES = 128, SGSR_PIXELS_PER_VECTOR = 32, SGSR_INPUTS_PER_DOT = 4 };

/*
 * Packed input layout: [pixel][input_group][4], uint8 NHWC-like blocked layout.
 * Each group contains four consecutive input channels. This packing is required
 * so one 128-byte vector contains 32 pixels for the same group of four channels.
 *
 * packed_weights[g] contains four signed int8 weights, little-endian:
 *   byte0 | byte1<<8 | byte2<<16 | byte3<<24.
 *
 * output: one int32 accumulator per pixel; input/output must be 128-byte aligned.
 * pixel_count must be a multiple of 32. Pad edge tiles and provide the model's
 * exact quantized zero-point padding before calling.
 *
 * The caller applies the model-specific requantization, output zero-point,
 * saturation, activation, and residual path. No floating-point math is used here.
 */
void sgsr_ai_pw4_v66(
    const uint8_t* __restrict input,
    int32_t* __restrict output,
    const int32_t* __restrict packed_weights,
    uint32_t input_groups,
    int32_t bias,
    uint32_t pixel_count
) {
    const HVX_Vector vbias = Q6_V_vsplat_R(bias);
    for (uint32_t p = 0; p < pixel_count; p += SGSR_PIXELS_PER_VECTOR) {
        HVX_Vector vacc = vbias;
        for (uint32_t g = 0; g < input_groups; ++g) {
            const uint32_t input_offset = (p * input_groups + g) * SGSR_INPUTS_PER_DOT;
            const HVX_Vector vin = *(const HVX_Vector*)(input + input_offset);
            const int32_t w = packed_weights[g];
            const HVX_Vector vdot = Q6_Vw_vrmpy_VubRb(vin, w);
            vacc = Q6_Vw_vadd_VwVw(vacc, vdot);
        }
        *(HVX_Vector*)(output + p) = vacc;
    }
}
