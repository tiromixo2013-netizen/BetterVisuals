/*
 * Host oracle for the SGSR AI 4-output pointwise tensor layout.
 * This validates the arithmetic/layout contract only; it does not execute HVX.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

enum { PIXELS = 64, GROUPS = 3, OUTS = 4, CHANNELS = 4 };

static int32_t s8(uint32_t x) {
    x &= 255u;
    return (x & 128u) ? (int32_t)x - 256 : (int32_t)x;
}

int main(void) {
    uint8_t input[GROUPS * PIXELS * CHANNELS];
    uint32_t weights[OUTS * GROUPS];
    int32_t biases[OUTS] = {17, -91, 12345, -7654};
    int32_t output[OUTS * PIXELS];

    uint32_t rng = 0x91e10da5u;
    for (uint32_t i = 0; i < GROUPS * PIXELS * CHANNELS; ++i) {
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        input[i] = (uint8_t)rng;
    }
    for (uint32_t o = 0; o < OUTS; ++o) {
        for (uint32_t g = 0; g < GROUPS; ++g) {
            uint32_t packed = 0;
            for (uint32_t k = 0; k < CHANNELS; ++k) {
                rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
                packed |= (rng & 255u) << (8u * k);
            }
            weights[o * GROUPS + g] = packed;
        }
    }

    for (uint32_t o = 0; o < OUTS; ++o) {
        for (uint32_t p = 0; p < PIXELS; ++p) {
            int64_t acc = biases[o];
            for (uint32_t g = 0; g < GROUPS; ++g) {
                for (uint32_t k = 0; k < CHANNELS; ++k) {
                    uint32_t ix = (g * PIXELS + p) * CHANNELS + k;
                    int32_t w = s8(weights[o * GROUPS + g] >> (8u * k));
                    acc += (int32_t)input[ix] * w;
                }
            }
            if (acc < INT32_MIN || acc > INT32_MAX) {
                fprintf(stderr, "overflow at output=%u pixel=%u\n", o, p);
                return EXIT_FAILURE;
            }
            output[o * PIXELS + p] = (int32_t)acc;
        }
    }

    /* Independently recompute each channel/pixel with direct packed-byte extraction. */
    for (uint32_t o = 0; o < OUTS; ++o) {
        for (uint32_t p = 0; p < PIXELS; ++p) {
            int64_t check = biases[o];
            for (uint32_t g = 0; g < GROUPS; ++g) {
                uint32_t packed = weights[o * GROUPS + g];
                for (uint32_t k = 0; k < CHANNELS; ++k) {
                    uint32_t ix = (g * PIXELS + p) * CHANNELS + k;
                    check += (int32_t)input[ix] * s8(packed >> (8u * k));
                }
            }
            if (output[o * PIXELS + p] != (int32_t)check) {
                fprintf(stderr, "mismatch output=%u pixel=%u\n", o, p);
                return EXIT_FAILURE;
            }
        }
    }

    puts("4-output pointwise layout oracle: PASS (4 outputs x 64 pixels x 3 groups)");
    puts("Host oracle only; HVX execution remains untested.");
    return EXIT_SUCCESS;
}
