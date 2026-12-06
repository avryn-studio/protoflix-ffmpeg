/*
 * Hostile packets for the start-code search of patch 0006 (v4l2m2m_enc: the
 * parameter sets an encoder's first packet carries, made the global header):
 * v4l2_is_param_set and v4l2_extract_param_sets, taken from the patch itself
 * (extract.sh). Its output buffer is allocated at the size the patch
 * promises to be enough (2 x the packet), not more.
 *
 *   sh extract.sh ../patches/0006-*.patch v4l2_is_param_set v4l2_extract_param_sets >startcode.inc
 *   gcc -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -I. startcode_fuzz.c -o startcode_fuzz
 *   ./startcode_fuzz [inputs] [seed]
 *
 * Input: byte 0 bit 0 = HEVC (else H.264), then the packet (Annex B).
 * Checked too: what comes out is only parameter sets, each behind
 * 00 00 00 01, none ending with a zero.
 */
#include <stdint.h>
#include <string.h>

#define AV_WB32(p, v) do { uint32_t v_ = (v); uint8_t *p_ = (uint8_t *)(p); \
                           p_[0] = v_ >> 24; p_[1] = v_ >> 16; p_[2] = v_ >> 8; p_[3] = v_; } while (0)
enum AVCodecID { AV_CODEC_ID_NONE, AV_CODEC_ID_H264, AV_CODEC_ID_HEVC };

#include "startcode.inc"
#include "fuzz_main.h"

static long long n_runs, n_found, n_sets;

static void run(const uint8_t *in, size_t len)
{
    if (len < 1)
        return;
    const enum AVCodecID id = in[0] & 1 ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264;
    const int size = (int)(len - 1);
    uint8_t *p = malloc(size ? size : 1), *dst = malloc(2 * size ? 2 * size : 1);
    memcpy(p, in + 1, size);
    const int n = v4l2_extract_param_sets(id, p, size, dst);
    CHECK(n >= 0 && n <= 2 * size);
    /* units: 00 00 00 01, a parameter set, up to the next 00 00 00 01 */
    for (int k = 0; k < n;) {
        CHECK(n - k > 4 && !dst[k] && !dst[k + 1] && !dst[k + 2] && dst[k + 3] == 1);
        CHECK(v4l2_is_param_set(id, dst[k + 4]));
        int e = k + 5;
        while (e + 3 < n && !(!dst[e] && !dst[e + 1] && !dst[e + 2] && dst[e + 3] == 1))
            e++;
        if (e + 3 >= n)
            e = n;
        CHECK(dst[e - 1] != 0);
        n_sets++;
        k = e;
    }
    n_runs++;
    n_found += n > 0;
    free(p);
    free(dst);
}

static size_t make(uint8_t *b, size_t cap)
{
    size_t n = 0;
    const int hevc = rnd() & 1;
    b[n++] = hevc;
    const int nals = rnd() % 8;
    for (int k = 0; k < nals && n + 512 < cap; k++) {
        if (rnd() % 3 == 0)
            b[n++] = 0;
        b[n++] = 0; b[n++] = 0; b[n++] = 1;
        if (rnd() % 10 == 0)
            continue;               /* a start code and nothing */
        const int ps = rnd() % 2;
        if (hevc) {
            b[n++] = (ps ? 32 + rnd() % 3 : rnd() % 64) << 1;
            b[n++] = 1;
        } else {
            b[n++] = ps ? (rnd() & 1 ? 7 : 8) : rnd() % 32;
        }
        for (int i = rnd() % (rnd() % 8 ? 30 : 300); i > 0; i--)
            b[n++] = rnd() % 4 ? rnd() : 0;
        for (int z = rnd() % 3 == 0 ? rnd() % 5 : 0; z > 0; z--)
            b[n++] = 0;
    }
    return n;
}

static void report(void)
{
    printf("%lld paquets lus, %lld avec des ensembles de paramètres, %lld ensembles vérifiés\n",
           n_runs, n_found, n_sets);
}
