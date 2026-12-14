#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int sgsr_ai_depthwise3x3_u8s8_ref(
    const uint8_t*, int32_t*, const int8_t[9], int32_t,
    uint32_t, uint32_t, uint32_t, uint32_t, uint8_t);

static uint32_t rng = 0x71c3a5d9u;
static uint32_t next_u32(void) {
    rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
    return rng;
}
static int32_t s8(uint32_t x) {
    x &= 255u;
    return (x & 128u) ? (int32_t)x - 256 : (int32_t)x;
}

int main(void) {
    enum { W = 35, H = 7, IS = 40, OS = 38 };
    uint8_t input[H * IS];
    int32_t ref[H * OS], packed_result[H * OS];
    int8_t weights[9];
    const uint8_t zp = 113;
    const int32_t bias = -2301;

    memset(input, 0xA5, sizeof(input));
    memset(ref, 0, sizeof(ref));
    memset(packed_result, 0, sizeof(packed_result));
    for (uint32_t y = 0; y < H; ++y)
        for (uint32_t x = 0; x < W; ++x)
            input[y * IS + x] = (uint8_t)next_u32();
    for (int k = 0; k < 9; ++k)
        weights[k] = (int8_t)((int32_t)(next_u32() & 255u) - 128);

    if (sgsr_ai_depthwise3x3_u8s8_ref(input, ref, weights, bias,
                                      W, H, IS, OS, zp) != 0)
        return EXIT_FAILURE;

    int32_t wsum = 0;
    for (int k = 0; k < 9; ++k) wsum += weights[k];
    const int32_t adjusted_bias = bias - (int32_t)zp * wsum;

    /* Model the exact three packed vrmpy groups and unsigned-by-signed dot. */
    for (uint32_t y = 0; y < H; ++y) {
        for (uint32_t x = 0; x < W; ++x) {
            int64_t acc = adjusted_bias;
            for (uint32_t g = 0; g < 3; ++g) {
                uint32_t packed_x = 0, packed_w = 0;
                for (uint32_t j = 0; j < 4; ++j) {
                    const uint32_t tap = g * 4 + j;
                    uint8_t sample = zp;
                    int8_t weight = 0;
                    if (tap < 9) {
                        const int iy = (int)y + (int)(tap / 3) - 1;
                        const int ix = (int)x + (int)(tap % 3) - 1;
                        weight = weights[tap];
                        if (iy >= 0 && iy < H && ix >= 0 && ix < W)
                            sample = input[(uint32_t)iy * IS + (uint32_t)ix];
                    }
                    packed_x |= (uint32_t)sample << (8u * j);
                    packed_w |= (uint32_t)(uint8_t)weight << (8u * j);
                }
                for (uint32_t j = 0; j < 4; ++j)
                    acc += (int64_t)((packed_x >> (8u*j)) & 255u) *
                           s8(packed_w >> (8u*j));
            }
            packed_result[y * OS + x] = (int32_t)acc;
            if (packed_result[y * OS + x] != ref[y * OS + x]) {
                fprintf(stderr, "packed dot mismatch at (%u,%u): %d != %d\n",
                        x, y, packed_result[y * OS + x], ref[y * OS + x]);
                return EXIT_FAILURE;
            }
        }
    }

    puts("depthwise 3x3 packed-vrmpy arithmetic oracle: PASS (35x7, padded strides, edges)");
    puts("This models the HVX dot-product arithmetic; it does not execute HVX.");
    return EXIT_SUCCESS;
}
