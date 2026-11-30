/*
 * Host oracle for the V66 HVX byte-align operation used by SGSR AI's
 * depthwise sliding-window staging.
 *
 * This verifies the byte order documented for Q6_V_valign_VVR:
 * concatenate Vv || Vu, then select 128 bytes beginning at Rt.
 * It does NOT execute HVX and does NOT validate compiler intrinsic lowering.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

enum { VBYTES = 128, TILE = 3 * VBYTES };

static void model_valign(
    const uint8_t vu[VBYTES],
    const uint8_t vv[VBYTES],
    unsigned offset,
    uint8_t out[VBYTES]
) {
    if (offset >= VBYTES) {
        fprintf(stderr, "valign offset out of range: %u\n", offset);
        exit(EXIT_FAILURE);
    }
    for (unsigned i = 0; i < VBYTES; ++i) {
        const unsigned p = offset + i;
        out[i] = p < VBYTES ? vv[p] : vu[p - VBYTES];
    }
}

static uint8_t sample(const uint8_t *tile, int index) {
    if (index < 0 || index >= TILE) return 0x7d;
    return tile[index];
}

int main(void) {
    uint8_t tile[TILE];
    uint8_t left[VBYTES], center[VBYTES], right[VBYTES];
    uint8_t v0[VBYTES], v1[VBYTES], v2[VBYTES];

    for (unsigned i = 0; i < TILE; ++i)
        tile[i] = (uint8_t)((i * 37u + 11u) & 255u);

    for (unsigned i = 0; i < VBYTES; ++i) {
        v0[i] = tile[i];
        v1[i] = tile[VBYTES + i];
        v2[i] = tile[2 * VBYTES + i];
    }

    /* At the vector boundary, the adjacent aligned pair supplies a
       one-byte shifted window without scalar per-pixel tap gathering. */
    model_valign(v1, v0, 1, right);
    model_valign(v1, v0, 0, center);
    model_valign(v2, v1, 1, left);

    for (unsigned i = 0; i < VBYTES; ++i) {
        if (center[i] != tile[i] ||
            right[i] != tile[i + 1] ||
            left[i] != tile[VBYTES + i + 1]) {
            fprintf(stderr, "valign window mismatch at lane %u\n", i);
            return EXIT_FAILURE;
        }
    }

    puts("V66 valign byte-window oracle: PASS (128-byte vectors, offset 0/1)");
    puts("This validates documented byte alignment semantics only; no HVX executed.");
    return EXIT_SUCCESS;
}
