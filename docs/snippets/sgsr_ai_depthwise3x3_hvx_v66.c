/*
 * SGSR AI V66 HVX depthwise 3x3, single planar INT8-quantized luma plane.
 *
 * Each HVX 32-bit lane computes one output pixel. Four source taps are packed
 * into each lane and reduced with V66 vrmpy (unsigned activation x signed
 * scalar-byte weights). Three vrmpy accumulations cover all nine taps.
 *
 * Important trade-off: tap gathering/packing is scalar on the Hexagon DSP;
 * the nine-tap multiply/reduction is HVX. This is a correctness-first V66
 * kernel prototype, not an optimal sliding-window implementation. It avoids
 * ARM-side inference and avoids pretending the gather is vectorized.
 *
 * Input/output are planar. Border samples use input_zero_point. The bias is
 * corrected by -zero_point * sum(weights), so vrmpy can consume raw U8 bytes.
 */
#include <stdint.h>
#include <limits.h>
#include <hexagon_types.h>
#include <hexagon_protos.h>

#if !defined(__hexagon__)
#error "Compile this file with the Hexagon DSP compiler"
#endif

enum { SGSR_DW_PIXELS = 32, SGSR_DW_GROUPS = 3 };

static inline int32_t sgsr_dw_pack4(
    int8_t a, int8_t b, int8_t c, int8_t d
) {
    return (int32_t)((uint32_t)(uint8_t)a |
        ((uint32_t)(uint8_t)b << 8) |
        ((uint32_t)(uint8_t)c << 16) |
        ((uint32_t)(uint8_t)d << 24));
}

int sgsr_ai_depthwise3x3_v66_hvx(
    const uint8_t* input,
    int32_t* output,
    const int8_t weights[9],
    int32_t bias,
    uint32_t width,
    uint32_t height,
    uint32_t input_stride,
    uint32_t output_stride,
    uint8_t input_zero_point
) {
    if (!input || !output || !weights || width == 0 || height == 0 ||
        input_stride < width || output_stride < width ||
        width > INT_MAX || height > INT_MAX) {
        return -1;
    }

    int32_t weight_sum = 0;
    for (int k = 0; k < 9; ++k) weight_sum += weights[k];
    const int64_t corrected_bias64 =
        (int64_t)bias - (int64_t)input_zero_point * weight_sum;
    if (corrected_bias64 < INT32_MIN || corrected_bias64 > INT32_MAX)
        return -2;
    const int32_t corrected_bias = (int32_t)corrected_bias64;
    int64_t absolute_bound = corrected_bias < 0
        ? -(int64_t)corrected_bias : corrected_bias;
    const int32_t max_centered = input_zero_point > 255u - input_zero_point
        ? input_zero_point : 255 - input_zero_point;
    for (int k = 0; k < 9; ++k) {
        const int32_t wk = weights[k];
        absolute_bound += (int64_t)(wk < 0 ? -wk : wk) * max_centered;
    }
    if (absolute_bound > INT32_MAX) return -2;

    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x0 = 0; x0 < width; x0 += SGSR_DW_PIXELS) {
            __attribute__((aligned(128))) uint32_t packed[SGSR_DW_GROUPS][SGSR_DW_PIXELS];
            __attribute__((aligned(128))) int32_t result[SGSR_DW_PIXELS];

            for (uint32_t lane = 0; lane < SGSR_DW_PIXELS; ++lane) {
                const uint32_t x = x0 + lane;
                for (uint32_t group = 0; group < SGSR_DW_GROUPS; ++group) {
                    uint32_t word = 0;
                    for (uint32_t j = 0; j < 4; ++j) {
                        const uint32_t tap = group * 4 + j;
                        uint8_t sample = input_zero_point;
                        if (x < width && tap < 9) {
                            const int iy = (int)y + (int)(tap / 3) - 1;
                            const int ix = (int)x + (int)(tap % 3) - 1;
                            if (iy >= 0 && ix >= 0 &&
                                iy < (int)height && ix < (int)width) {
                                sample = input[(uint32_t)iy * input_stride + (uint32_t)ix];
                            }
                        }
                        word |= (uint32_t)sample << (8 * j);
                    }
                    packed[group][lane] = word;
                }
            }

            HVX_Vector acc = Q6_V_vsplat_R(corrected_bias);
            for (uint32_t group = 0; group < SGSR_DW_GROUPS; ++group) {
                const HVX_Vector vin = *(const HVX_Vector*)packed[group];
                const int32_t w4 = sgsr_dw_pack4(
                    weights[group * 4 + 0],
                    group * 4 + 1 < 9 ? weights[group * 4 + 1] : 0,
                    group * 4 + 2 < 9 ? weights[group * 4 + 2] : 0,
                    group * 4 + 3 < 9 ? weights[group * 4 + 3] : 0);
                acc = Q6_Vw_vrmpyacc_VwVubRb(acc, vin, w4);
            }
            *(HVX_Vector*)result = acc;

            const uint32_t valid = (width - x0 < SGSR_DW_PIXELS)
                ? width - x0 : SGSR_DW_PIXELS;
            for (uint32_t lane = 0; lane < valid; ++lane)
                output[y * output_stride + x0 + lane] = result[lane];
        }
    }
    return 0;
}
