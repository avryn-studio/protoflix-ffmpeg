/*
 * Hostile bytes for protoflix_preroll_nonref (patch 0015): the packets and
 * the codec headers of a file, as the demuxer hands them over. Each buffer is
 * allocated at its exact size, so that AddressSanitizer catches a read past
 * its end.
 *
 *   gcc -O1 -g -fsanitize=address,undefined -I<ffmpeg source>/fftools \
 *       preroll_fuzz.c -o preroll_fuzz && ./preroll_fuzz [iterations] [seed]
 *
 * Also a libFuzzer target: clang -fsanitize=fuzzer,address -DLIBFUZZER ...
 * Input layout: byte 0 bit 0 = H.264, byte 1 = extradata length, then the
 * extradata, then the packet.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "protoflix_preroll.h"

static int run(const uint8_t *in, size_t len)
{
    if (len < 2)
        return 0;
    const int h264 = in[0] & 1;
    size_t ex = in[1];
    if (ex > len - 2)
        ex = len - 2;
    uint8_t *extra = ex ? malloc(ex) : NULL, *pkt = NULL;
    const size_t pl = len - 2 - ex;
    if (ex)
        memcpy(extra, in + 2, ex);
    if (pl) {
        pkt = malloc(pl);
        memcpy(pkt, in + 2 + ex, pl);
    }
    int r = protoflix_preroll_nonref(h264, extra, (int)ex, pkt, (int)pl);
    free(extra);
    free(pkt);
    return r;
}

#ifdef LIBFUZZER
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    run(data, size);
    return 0;
}
#else
static uint64_t state;
static uint32_t rnd(void)
{
    state = state * 6364136223846793005ULL + 1442695040888963407ULL;
    return (uint32_t)(state >> 33);
}

/* Mostly well-formed: avcC / hvcC headers, length-prefixed or Annex B NAL
 * units, with lengths that sometimes lie and bytes that sometimes flip. */
static size_t make(uint8_t *b, size_t cap)
{
    size_t n = 0;
    const int h264 = rnd() & 1;
    b[n++] = h264;
    const int annexb = rnd() % 4 == 0;
    size_t ex = annexb ? rnd() % 8 : (h264 ? 7 + rnd() % 20 : 23 + rnd() % 30);
    b[n++] = (uint8_t)ex;
    for (size_t i = 0; i < ex; i++)
        b[n++] = rnd();
    if (ex && !annexb && rnd() % 8)
        b[2] = 1;
    const int len_size = ex >= 23 && !h264 ? (b[2 + 21] & 3) + 1 : ex >= 7 && h264 ? (b[2 + 4] & 3) + 1 : 4;
    const int nals = rnd() % 6;
    for (int k = 0; k < nals && n + 64 < cap; k++) {
        size_t sz = rnd() % 48;
        if (annexb) {
            b[n++] = 0; b[n++] = 0; b[n++] = 1;
        } else {
            size_t said = rnd() % 10 ? sz : rnd() % 70;
            for (int i = len_size - 1; i >= 0; i--)
                b[n++] = (uint8_t)(said >> (8 * i));
        }
        for (size_t i = 0; i < sz && n < cap; i++)
            b[n++] = rnd();
    }
    for (int f = rnd() % 4; f > 0 && n > 2; f--)
        b[2 + rnd() % (n - 2)] ^= 1 << (rnd() % 8);
    if (rnd() % 16 == 0 && n > 3)
        n -= rnd() % 3; /* cut short */
    return n;
}

/* Known answers: a non-reference slice is left out, unless the same packet
 * carries parameter sets (D1 of PLAN-V2.md). Annex B, no extradata for H.264;
 * hvcC with one temporal layer and 4-byte lengths for HEVC. */
static int known(void)
{
    static const uint8_t h264_slice[] = { 0, 0, 0, 1, 0x01, 0x88, 0x84 };
    static const uint8_t h264_sps_slice[] = { 0, 0, 0, 1, 0x67, 0x64, 0x00, 0, 0, 0, 1, 0x01, 0x88, 0x84 };
    static const uint8_t h264_pps_slice[] = { 0, 0, 0, 1, 0x68, 0xee, 0x3c, 0, 0, 0, 1, 0x01, 0x88, 0x84 };
    uint8_t hvcc[23] = { 1 };
    hvcc[21] = (1 << 3) | 3;
    static const uint8_t hevc_slice[] = { 0, 0, 0, 3, 0x00, 0x01, 0xaf };           /* TRAIL_N */
    static const uint8_t hevc_pps_slice[] = { 0, 0, 0, 3, 0x44, 0x01, 0xc1,         /* PPS */
                                              0, 0, 0, 3, 0x00, 0x01, 0xaf };
    static const uint8_t hevc_sps_slice[] = { 0, 0, 0, 3, 0x42, 0x01, 0x01,
                                              0, 0, 0, 3, 0x00, 0x01, 0xaf };
    int bad = 0;
#define EXPECT(r, want) do { if ((r) != (want)) { fprintf(stderr, "known answer failed: %s\n", #r); bad = 1; } } while (0)
    EXPECT(protoflix_preroll_nonref(1, NULL, 0, h264_slice, sizeof(h264_slice)), 1);
    EXPECT(protoflix_preroll_nonref(1, NULL, 0, h264_sps_slice, sizeof(h264_sps_slice)), 0);
    EXPECT(protoflix_preroll_nonref(1, NULL, 0, h264_pps_slice, sizeof(h264_pps_slice)), 0);
    EXPECT(protoflix_preroll_nonref(0, hvcc, sizeof(hvcc), hevc_slice, sizeof(hevc_slice)), 1);
    EXPECT(protoflix_preroll_nonref(0, hvcc, sizeof(hvcc), hevc_pps_slice, sizeof(hevc_pps_slice)), 0);
    EXPECT(protoflix_preroll_nonref(0, hvcc, sizeof(hvcc), hevc_sps_slice, sizeof(hevc_sps_slice)), 0);
#undef EXPECT
    return bad;
}

int main(int argc, char **argv)
{
    if (known())
        return 1;
    const long iters = argc > 1 ? atol(argv[1]) : 10000000;
    state = argc > 2 ? strtoull(argv[2], NULL, 10) : 1;
    static uint8_t buf[1024];
    long hits = 0;
    for (long i = 0; i < iters; i++) {
        size_t n;
        if (i % 4 == 0) { /* plain random bytes */
            n = rnd() % 200;
            for (size_t k = 0; k < n; k++)
                buf[k] = rnd();
        } else {
            n = make(buf, sizeof(buf));
        }
        hits += run(buf, n);
    }
    printf("%ld inputs, %ld packets left out\n", iters, hits);
    return 0;
}
#endif
