/*
 * SGSR AI depthwise 3x3 INT8 reference kernel (single-channel luma).
 *
 * NHWC is not used here: this primitive operates on one planar Y plane.
 * Input is unsigned INT8, weights signed INT8, bias/output INT32.
 * Padding is explicit zero-point padding supplied by the caller.
 *
 * This is the bit-exact scalar oracle for the future V66 HVX implementation,
 * not an HVX-offloaded kernel. No hidden CPU fallback is implied.
 */
#include <stdint.h>
#include <stddef.h>

int sgsr_ai_depthwise3x3_u8s8_ref(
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
        input_stride < width || output_stride < width) {
        return -1;
    }

    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            int64_t acc = bias;
            for (int ky = -1; ky <= 1; ++ky) {
                for (int kx = -1; kx <= 1; ++kx) {
                    const int iy = (int)y + ky;
                    const int ix = (int)x + kx;
                    uint8_t sample = input_zero_point;
                    if (iy >= 0 && ix >= 0 &&
                        iy < (int)height && ix < (int)width) {
                        sample = input[(uint32_t)iy * input_stride + (uint32_t)ix];
                    }
                    const int32_t centered = (int32_t)sample - input_zero_point;
                    acc += (int64_t)centered * (int32_t)weights[(ky + 1) * 3 + (kx + 1)];
                }
            }
            if (acc < INT32_MIN || acc > INT32_MAX) return -2;
            output[y * output_stride + x] = (int32_t)acc;
        }
    }
    return 0;
}
