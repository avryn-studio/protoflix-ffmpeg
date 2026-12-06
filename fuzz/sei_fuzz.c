/*
 * Hostile packets for the HDR10 SEI reader of patch 0009 (v4l2m2m_dec: the
 * Pixel 6's MFC decoder): v4l2_hdr_scan_packet, v4l2_hdr_sei_nal and
 * v4l2_hdr_sei_payload, taken from the patch itself (extract.sh).
 *
 *   sh extract.sh ../patches/0009-*.patch v4l2_hdr_sei_payload v4l2_hdr_scan_packet >sei.inc
 *   gcc -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -I. sei_fuzz.c -o sei_fuzz
 *   ./sei_fuzz [inputs] [seed]
 *
 * Input: byte 0 bit 0 = HEVC (else H.264), then the packet (Annex B).
 */
#include <stdint.h>

#define AV_RB16(p) ((uint16_t)(((const uint8_t *)(p))[0] << 8 | ((const uint8_t *)(p))[1]))
#define AV_RB32(p) ((uint32_t)((const uint8_t *)(p))[0] << 24 | (uint32_t)((const uint8_t *)(p))[1] << 16 | \
                    (uint32_t)((const uint8_t *)(p))[2] << 8 | ((const uint8_t *)(p))[3])
enum AVCodecID { AV_CODEC_ID_NONE, AV_CODEC_ID_H264, AV_CODEC_ID_HEVC };
typedef struct AVCodecContext { enum AVCodecID codec_id; } AVCodecContext;
typedef struct AVPacket { uint8_t *data; int size; } AVPacket;
/* the fields of patch 0009 */
typedef struct V4L2m2mContext {
    int hdr_mdcv_present;
    uint16_t hdr_primaries[3][2];
    uint16_t hdr_white_point[2];
    uint32_t hdr_max_luma, hdr_min_luma;
    int hdr_clli_present;
    uint16_t hdr_max_cll, hdr_max_fall;
} V4L2m2mContext;

#include "sei.inc"
#include "fuzz_main.h"

static long long n_mdcv, n_clli, n_runs;

static void run(const uint8_t *in, size_t len)
{
    if (len < 1)
        return;
    AVCodecContext avctx = { in[0] & 1 ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264 };
    V4L2m2mContext s = { 0 };
    /* the packet alone, at its exact size (data NULL when empty, as FFmpeg) */
    uint8_t *data = len > 1 ? malloc(len - 1) : NULL;
    if (len > 1)
        memcpy(data, in + 1, len - 1);
    AVPacket pkt = { data, (int)(len - 1) };
    v4l2_hdr_scan_packet(&avctx, &s, &pkt);
    n_runs++;
    n_mdcv += s.hdr_mdcv_present;
    n_clli += s.hdr_clli_present;
    free(data);
}

/* one NAL of a SEI, with messages whose sizes sometimes lie */
static size_t sei_nal(uint8_t *b, size_t n, size_t cap, int hevc)
{
    if (hevc) {
        b[n++] = 39 << 1;           /* PREFIX_SEI */
        b[n++] = 1;
    } else {
        b[n++] = 6;
    }
    const int msgs = 1 + rnd() % 4;
    for (int m = 0; m < msgs && n + 600 < cap; m++) {
        const unsigned type = rnd() % 3 == 0 ? rnd() % 600 : (rnd() & 1 ? 137 : 144);
        unsigned size = type == 137 ? 24 : type == 144 ? 4 : rnd() % 300;
        if (rnd() % 6 == 0)
            size = rnd() % 520;     /* a size that lies */
        unsigned t = type;
        while (t >= 255) { b[n++] = 0xFF; t -= 255; }
        b[n++] = t;
        unsigned z = size;
        while (z >= 255) { b[n++] = 0xFF; z -= 255; }
        b[n++] = z;
        const unsigned real = rnd() % 5 ? size : rnd() % 40;
        for (unsigned k = 0; k < real; k++) {
            b[n++] = rnd() % 3 ? rnd() : 0;
            /* emulation prevention after two zeros, mostly */
            if (n >= 2 && !b[n - 1] && !b[n - 2] && rnd() % 4)
                b[n++] = 3;
        }
    }
    if (rnd() % 4)
        b[n++] = 0x80;              /* rbsp trailing bits */
    return n;
}

static size_t make(uint8_t *b, size_t cap)
{
    size_t n = 0;
    const int hevc = rnd() & 1;
    b[n++] = hevc;
    const int nals = 1 + rnd() % 6;
    for (int k = 0; k < nals && n + 4096 < cap; k++) {
        if (rnd() % 3 == 0)
            b[n++] = 0;             /* 4-byte start code */
        b[n++] = 0; b[n++] = 0; b[n++] = 1;
        const int r = rnd() % 8;
        if (r < 5) {
            n = sei_nal(b, n, cap, hevc);
        } else if (r < 7) {         /* parameter sets, AUD */
            b[n++] = hevc ? (32 + rnd() % 4) << 1 : (rnd() & 1 ? 7 : 9);
            if (hevc)
                b[n++] = 1;
            for (int i = rnd() % 20; i > 0; i--)
                b[n++] = rnd();
        } else {                    /* a slice: the reader stops there */
            b[n++] = hevc ? (rnd() % 22) << 1 : 1 + rnd() % 5;
            if (hevc)
                b[n++] = 1;
            for (int i = rnd() % 40; i > 0; i--)
                b[n++] = rnd();
        }
        for (int z = rnd() % 4 == 0 ? rnd() % 4 : 0; z > 0; z--)
            b[n++] = 0;             /* trailing zeros */
    }
    return n;
}

static void report(void)
{
    printf("%lld paquets lus, %lld avec mastering display, %lld avec content light level\n",
           n_runs, n_mdcv, n_clli);
}
