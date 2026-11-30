/*
 * SGSR AI V66 HVX INT8 pointwise-convolution tile: 4 output channels.
 *
 * Reuses each 128-byte input vector across four output-channel accumulators.
 * Input layout:   [input_group][tile_pixel][4] (unsigned INT8 activations)
 * Weight layout:  [output_channel][input_group] (packed signed INT8 x4)
 * Output layout:  [output_channel][tile_pixel] (INT32 accumulators)
 *
 * tile_pixels must be a multiple of 32. Input, weights, bias and output
 * pointers must satisfy the alignment required by the caller/UDO allocator;
 * input and output storage must not overlap. The caller performs model-specific
 * requantization, zero-point addition, activation and saturation.
 *
 * This is a HVX kernel primitive, not a complete convolution graph or UDO.
 */
#include <stdint.h>
#include <hexagon_types.h>
#include <hexagon_protos.h>

#if !defined(__hexagon__)
#error "Compile this file with the Hexagon DSP compiler"
#endif

enum { SGSR_HVX_BYTES_4X = 128, SGSR_PIXELS_4X = 32, SGSR_INPUTS_4X = 4,
       SGSR_OUTPUTS_4X = 4 };

void sgsr_ai_pw4x4_v66(
    const uint8_t* __restrict input,
    int32_t* __restrict output,
    const int32_t* __restrict packed_weights,
    const int32_t* __restrict biases,
    uint32_t input_groups,
    uint32_t tile_pixels
) {
    if (!input || !output || !packed_weights || !biases ||
        tile_pixels == 0 || (tile_pixels % SGSR_PIXELS_4X) != 0) {
        return;
    }

    for (uint32_t p = 0; p < tile_pixels; p += SGSR_PIXELS_4X) {
        HVX_Vector acc0 = Q6_V_vsplat_R(biases[0]);
        HVX_Vector acc1 = Q6_V_vsplat_R(biases[1]);
        HVX_Vector acc2 = Q6_V_vsplat_R(biases[2]);
        HVX_Vector acc3 = Q6_V_vsplat_R(biases[3]);

        for (uint32_t g = 0; g < input_groups; ++g) {
            const uint32_t input_offset =
                (g * tile_pixels + p) * SGSR_INPUTS_4X;
            const HVX_Vector vin =
                *(const HVX_Vector*)(input + input_offset);

            acc0 = Q6_Vw_vrmpyacc_VwVubRb(
                acc0, vin, packed_weights[0 * input_groups + g]);
            acc1 = Q6_Vw_vrmpyacc_VwVubRb(
                acc1, vin, packed_weights[1 * input_groups + g]);
            acc2 = Q6_Vw_vrmpyacc_VwVubRb(
                acc2, vin, packed_weights[2 * input_groups + g]);
            acc3 = Q6_Vw_vrmpyacc_VwVubRb(
                acc3, vin, packed_weights[3 * input_groups + g]);
        }

        *(HVX_Vector*)(output + 0 * tile_pixels + p) = acc0;
        *(HVX_Vector*)(output + 1 * tile_pixels + p) = acc1;
        *(HVX_Vector*)(output + 2 * tile_pixels + p) = acc2;
        *(HVX_Vector*)(output + 3 * tile_pixels + p) = acc3;
    }
}
