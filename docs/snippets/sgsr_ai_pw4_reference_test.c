/*
 * SGSR AI pointwise INT8 reference test (host-side).
 *
 * This validates the packed tensor layout and integer arithmetic contract
 * independently of HVX. It does NOT compile or execute the V66 intrinsic.
 *
 * Build:
 *   cc -std=c11 -O2 -Wall -Wextra -Werror \
 *      docs/snippets/sgsr_ai_pw4_reference_test.c -o sgsr_ai_ref_test
 * Run:
 *   ./sgsr_ai_ref_test
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <limits.h>

enum { PIXELS = 64, GROUPS = 3, CHANNELS_PER_GROUP = 4 };

static int32_t signed_byte(uint32_t x) {
    x &= 0xffu;
    return (x & 0x80u) ? (int32_t)x - 256 : (int32_t)x;
}

static int32_t dot4_u8_s8(uint32_t packed_input, uint32_t packed_weights) {
    int32_t sum = 0;
    for (uint32_t c = 0; c < 4; ++c) {
        const uint32_t a = (packed_input >> (8u * c)) & 0xffu;
        const int32_t w = signed_byte(packed_weights >> (8u * c));
        sum += (int32_t)a * w;
    }
    return sum;
}

static void scalar_reference(
    const uint8_t* input,
    int32_t* output,
    const uint32_t* packed_weights,
    uint32_t groups,
    int32_t bias,
    uint32_t pixel_count
) {
    for (uint32_t p = 0; p < pixel_count; ++p) {
        int64_t acc = bias;
        for (uint32_t g = 0; g < groups; ++g) {
            const uint32_t offset = (g * pixel_count + p) * CHANNELS_PER_GROUP;
            uint32_t packed_input = 0;
            for (uint32_t c = 0; c < CHANNELS_PER_GROUP; ++c) {
                packed_input |= (uint32_t)input[offset + c] << (8u * c);
            }
            acc += dot4_u8_s8(packed_input, packed_weights[g]);
        }
        if (acc < INT32_MIN || acc > INT32_MAX) {
            fprintf(stderr, "reference accumulator overflow at pixel %u\n", p);
            exit(EXIT_FAILURE);
        }
        output[p] = (int32_t)acc;
    }
}

static uint32_t rng_state = 0x6d2b79f5u;
static uint32_t next_u32(void) {
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

static int run_case(const char* name, int boundary_case) {
    uint8_t input[GROUPS * PIXELS * CHANNELS_PER_GROUP];
    uint32_t weights[GROUPS];
    int32_t output[PIXELS];

    for (uint32_t g = 0; g < GROUPS; ++g) {
        uint32_t packed = 0;
        for (uint32_t c = 0; c < CHANNELS_PER_GROUP; ++c) {
            int32_t w;
            if (boundary_case) {
                static const int32_t edge_weights[4] = {-128, 127, -1, 1};
                w = edge_weights[(g + c) & 3u];
            } else {
                w = (int32_t)(next_u32() % 256u) - 128;
            }
            packed |= ((uint32_t)w & 0xffu) << (8u * c);
        }
        weights[g] = packed;
    }

    for (uint32_t g = 0; g < GROUPS; ++g) {
        for (uint32_t p = 0; p < PIXELS; ++p) {
            for (uint32_t c = 0; c < CHANNELS_PER_GROUP; ++c) {
                uint8_t value;
                if (boundary_case) {
                    static const uint8_t edges[4] = {0u, 1u, 127u, 255u};
                    value = edges[(p + g + c) & 3u];
                } else {
                    value = (uint8_t)next_u32();
                }
                input[(g * PIXELS + p) * CHANNELS_PER_GROUP + c] = value;
            }
        }
    }

    const int32_t bias = boundary_case ? -1234567 : (int32_t)(next_u32() & 0x1ffffu) - 0xffff;
    scalar_reference(input, output, weights, GROUPS, bias, PIXELS);

    /* Independent direct-channel oracle: do not reuse the packed dot helper. */
    for (uint32_t p = 0; p < PIXELS; ++p) {
        int64_t expected = bias;
        for (uint32_t g = 0; g < GROUPS; ++g) {
            for (uint32_t c = 0; c < CHANNELS_PER_GROUP; ++c) {
                const uint32_t in_index = (g * PIXELS + p) * CHANNELS_PER_GROUP + c;
                const int32_t w = signed_byte(weights[g] >> (8u * c));
                expected += (int32_t)input[in_index] * w;
            }
        }
        if (output[p] != (int32_t)expected) {
            fprintf(stderr, "%s: mismatch pixel=%u got=%d expected=%lld\n",
                    name, p, output[p], (long long)expected);
            return 0;
        }
    }
    printf("%s: PASS (%u pixels, %u input groups)\n", name, PIXELS, GROUPS);
    return 1;
}

int main(void) {
    if (!run_case("boundary-values", 1)) return EXIT_FAILURE;
    if (!run_case("deterministic-random", 0)) return EXIT_FAILURE;
    puts("Host reference checks passed; HVX execution remains untested.");
    return EXIT_SUCCESS;
}
