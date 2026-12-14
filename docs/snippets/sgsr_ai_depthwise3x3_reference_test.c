#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

int sgsr_ai_depthwise3x3_u8s8_ref(
    const uint8_t*, int32_t*, const int8_t[9], int32_t,
    uint32_t, uint32_t, uint32_t, uint32_t, uint8_t);

int main(void) {
    const uint8_t input[25] = {
        10, 11, 12, 13, 14,
        15, 16, 17, 18, 19,
        20, 21, 22, 23, 24,
        25, 26, 27, 28, 29,
        30, 31, 32, 33, 34
    };
    const int8_t w[9] = {1, 0, -1, 1, 2, -1, 0, 1, 1};
    int32_t out[25] = {0};
    if (sgsr_ai_depthwise3x3_u8s8_ref(input, out, w, 7, 5, 5, 5, 5, 10) != 0)
        return EXIT_FAILURE;

    /* Independent scalar oracle, including zero-point padding. */
    for (int y = 0; y < 5; ++y) {
        for (int x = 0; x < 5; ++x) {
            int64_t expected = 7;
            for (int ky = -1; ky <= 1; ++ky) {
                for (int kx = -1; kx <= 1; ++kx) {
                    int iy = y + ky, ix = x + kx;
                    int sample = 10;
                    if (iy >= 0 && iy < 5 && ix >= 0 && ix < 5)
                        sample = input[iy * 5 + ix];
                    expected += (sample - 10) * w[(ky + 1) * 3 + kx + 1];
                }
            }
            if (out[y * 5 + x] != expected) {
                fprintf(stderr, "mismatch (%d,%d): %d != %lld\n",
                        x, y, out[y * 5 + x], (long long)expected);
                return EXIT_FAILURE;
            }
        }
    }
    puts("depthwise 3x3 zero-point/padding oracle: PASS (5x5)");
    puts("Scalar reference only; HVX implementation not yet built.");
    return EXIT_SUCCESS;
}
