/*
 * SGSR AI V66 HVX micro-kernel prototype.
 * One 1x1 pointwise output channel, four input channels, 32 pixels per vector.
 * Build only with the Qualcomm Hexagon DSP toolchain for V66/HVX 128-byte mode.
 * This is a kernel primitive, not the complete QuickSRNet inference graph or UDO.
 */
#include <stdint.h>
#include <hexagon_types.h>
#include <hexagon_protos.h>

#if !defined(__hexagon__)
#error "This source must be compiled by the Hexagon DSP compiler"
#endif

enum { SGSR_HVX_BYTES = 128, SGSR_PIXELS_PER_VECTOR = 32 };

/*
 * input: 128-byte aligned NHWC tile, exactly 4 uint8 channels per pixel.
 * packed_weights: signed int8 weights packed little-endian as b0|b1<<8|b2<<16|b3<<24.
 * output: 128-byte aligned 32-bit accumulators, one per pixel.
 * pixel_count must be a multiple of 32; pad edge tiles before calling.
 * Accumulators are raw dot products plus bias. Requantization, output zero-point,
 * saturation, and residual handling belong to the model-specific epilogue.
 */
void sgsr_ai_pw4_u8s8_v66(
    const uint8_t* input,
    int32_t* output,
    int32_t packed_weights,
    int32_t bias,
    uint32_t pixel_count
) {
    const HVX_Vector vbias = Q6_V_vsplat_R(bias);
    for (uint32_t p = 0; p < pixel_count; p += SGSR_PIXELS_PER_VECTOR) {
        const HVX_Vector vin = *(const HVX_Vector*)(input + (p * 4));
        HVX_Vector vacc = Q6_Vw_vrmpy_VubRb(vin, packed_weights);
        vacc = Q6_Vw_vadd_VwVw(vacc, vbias);
        *(HVX_Vector*)(output + p) = vacc;
    }
}
