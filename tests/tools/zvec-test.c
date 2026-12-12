/**
 * @file zvec-test.c
 * @brief Exhaustive unit test for src/zvec.h (runs both scalar and z13-z15
 *        hardware SIMD paths across alignments 0..15 and lengths 0..96).
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "zvec.h"

int main(void) {
    unsigned char buf[128];
    const unsigned char c4[4] = {'*', '?', '[', '('};
    const unsigned char c8[8] = {'\\', '*', '?', '[', '+', '@', '!', '!'};

    for (size_t align = 0; align < 16; align++) {
        for (size_t len = 0; len <= 96; len++) {
            char *p = (char *)(buf + align);
            memset(p, 'a', len);

            assert(zvec_find_any4(p, len, c4[0], c4[1], c4[2], c4[3]) == len);
            assert(!zvec_has_any4(p, len, c4[0], c4[1], c4[2], c4[3]));
            assert(zvec_find_any8(p, len, c8[0], c8[1], c8[2], c8[3], c8[4],
                                  c8[5], c8[6], c8[7]) == len);

            bool fa = true;
            bool fb = true;
            zvec_has_pair(buf + align, len, 0x15, 0x0a, &fa, &fb);
            assert(!fa && !fb);

            for (size_t pos = 0; pos < len; pos++) {
                p[pos] = (char)c4[pos & 3];
                assert(zvec_find_any4(p, len, c4[0], c4[1], c4[2], c4[3]) ==
                       pos);
                assert(zvec_has_any4(p, len, c4[0], c4[1], c4[2], c4[3]));
                p[pos] = 'a';

                p[pos] = (char)c8[pos & 7];
                assert(zvec_find_any8(p, len, c8[0], c8[1], c8[2], c8[3], c8[4],
                                      c8[5], c8[6], c8[7]) == pos);
                p[pos] = 'a';

                buf[align + pos] = 0x15;
                zvec_has_pair(buf + align, len, 0x15, 0x0a, &fa, &fb);
                assert(fa && !fb);

                buf[align + pos] = 0x0a;
                zvec_has_pair(buf + align, len, 0x15, 0x0a, &fa, &fb);
                assert(!fa && fb);

                if (pos + 1 < len) {
                    buf[align + pos + 1] = 0x15;
                    zvec_has_pair(buf + align, len, 0x15, 0x0a, &fa, &fb);
                    assert(fa && fb);
                    buf[align + pos + 1] = 'a';
                }
                buf[align + pos] = 'a';
            }
        }
    }
    printf("zvec-test: PASS (ZASH_HAS_ZVEC=%d)\n", ZASH_HAS_ZVEC);
    return 0;
}
