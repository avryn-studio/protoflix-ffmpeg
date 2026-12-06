/*
 * Hostile temporal units for the AV1 readers of patch 0013 (av1_bigocean, the
 * Tensor G1's AV1 block): leb128, lire_hdr (HDR10 metadata OBUs) and obu_seq
 * (sequence header and temporal delimiter), taken from the patch itself
 * (extract.sh).
 *
 *   sh extract.sh ../patches/0013-*.patch leb128 lire_hdr >av1.inc
 *   sh extract.sh ../patches/0013-*.patch obu_seq >>av1.inc
 *   gcc -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -I. av1_fuzz.c -o av1_fuzz
 *   ./av1_fuzz [inputs] [seed]
 *
 * Input: the OBUs of one packet. Checked too: obu_seq's offset stays inside.
 *
 * Not covered here: the daemon's messages (traiter_message, sortir_image),
 * which need its socket and dma-bufs; their checks should be pure functions
 * this harness can take as well (audit V1, 12.4).
 */
#include <stdint.h>
#include <string.h>

#define AV_RB16(p) ((uint16_t)(((const uint8_t *)(p))[0] << 8 | ((const uint8_t *)(p))[1]))
#define AV_RB32(p) ((uint32_t)((const uint8_t *)(p))[0] << 24 | (uint32_t)((const uint8_t *)(p))[1] << 16 | \
                    (uint32_t)((const uint8_t *)(p))[2] << 8 | ((const uint8_t *)(p))[3])
/* the fields of patch 0013 */
typedef struct BOHdr {
    int mdcv, cll;
    uint16_t prim[3][2], blanc[2];
    uint32_t lum_max, lum_min;
    uint16_t max_cll, max_fall;
} BOHdr;

#include "av1.inc"
#include "fuzz_main.h"

static long long n_runs, n_seq, n_td, n_mdcv, n_cll;

static void run(const uint8_t *in, size_t len)
{
    BOHdr h = { 0 };
    int td = -1;
    const int seq = obu_seq(in, (int)len, &td);
    CHECK(td >= 0 && (size_t)td <= len);
    lire_hdr(&h, in, (int)len);
    n_runs++;
    n_seq += seq;
    n_td += td > 0;
    n_mdcv += h.mdcv;
    n_cll += h.cll;
}

/* leb128, with overlong extra bytes (0x80 ... 0x00) when asked */
static size_t leb(uint8_t *b, size_t n, uint64_t v, int overlong)
{
    for (;;) {
        const uint8_t c = v & 0x7f;
        v >>= 7;
        if (!v && overlong <= 0) {
            b[n++] = c;
            return n;
        }
        b[n++] = c | 0x80;
        if (!v)
            overlong--;
    }
}

static size_t make(uint8_t *b, size_t cap)
{
    size_t n = 0;
    const int obus = 1 + rnd() % 6;
    for (int k = 0; k < obus && n + 1024 < cap; k++) {
        static const int types[] = { 1, 2, 5, 5, 5, 6, 3, 4 };
        const int type = rnd() % 6 ? types[rnd() % 8] : rnd() % 16;
        const int ext = rnd() % 5 == 0, sized = rnd() % 8 != 0;
        b[n++] = type << 3 | ext << 2 | sized << 1;
        if (ext)
            b[n++] = rnd();
        uint8_t pay[600];
        size_t p = 0;
        if (type == 5) {
            const unsigned mt = rnd() % 4 ? 1 + rnd() % 2 : rnd() % 300;
            p = leb(pay, p, mt, rnd() % 10 == 0 ? rnd() % 9 : 0);
            const unsigned want = mt == 2 ? 24 : mt == 1 ? 4 : rnd() % 30;
            const unsigned real = rnd() % 4 ? want : rnd() % 30;
            for (unsigned i = 0; i < real; i++)
                pay[p++] = rnd();
        } else {
            for (unsigned i = rnd() % (rnd() % 8 ? 20 : 500); i > 0; i--)
                pay[p++] = rnd();
        }
        if (sized) {
            uint64_t said = p;
            if (rnd() % 6 == 0)
                said = rnd() % 8 ? p + rnd() % 40 : (uint64_t)rnd() << (rnd() % 32);
            n = leb(b, n, said, rnd() % 12 == 0 ? rnd() % 10 : 0);
        }
        memcpy(b + n, pay, p);
        n += p;
    }
    return n;
}

static void report(void)
{
    printf("%lld unités lues, %lld avec entête de séquence, %lld avec délimiteur en tête, "
           "%lld avec mastering display, %lld avec content light level\n",
           n_runs, n_seq, n_td, n_mdcv, n_cll);
}
