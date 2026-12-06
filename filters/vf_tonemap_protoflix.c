/*
 * HDR10 to SDR in one pass, for ProtoFlix.
 *
 * This file is part of FFmpeg.
 *
 * FFmpeg is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * FFmpeg is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with FFmpeg; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */

/**
 * @file
 * PQ- or HLG-coded BT.2020, or Dolby Vision profile 5, 4:2:0 in 10 bits, to
 * BT.709 4:2:0 in 8 bits, limited range.
 *
 * The same curve as ProtoFlix's tone table (server/internal/transcoding/
 * ffmpeg/tonetable.go): linear light with 1.0 at 100 nits, BT.2020 to BT.709
 * primaries, Hable on the strongest channel with the colour ratios kept,
 * white at the film's peak, then the inverse BT.1886 (gamma 2.4).
 *
 * HLG is brought to the same display light first, as BT.2100 has it for a
 * 1000-nit display: the inverse OETF per channel (scene light), then the
 * OOTF, the scene luminance to the power 0.2 (system gamma 1.2) scaling all
 * three. The rest is the PQ path's.
 *
 * Dolby Vision profile 5 carries no BT.2020 picture: its IPT signal is
 * reshaped by each frame's RPU first, as libplacebo does it (mpv's renderer,
 * the reference). Per component, the piece of the curve the sample falls in,
 * polynomial or MMR (the three components' cross terms, up to the third
 * order); then the RPU's own matrix to L'M'S', PQ to linear light, and its
 * LMS to BT.2020 RGB. The rest is the PQ path's, with the RPU's source peak.
 *
 * dynamic=1 (PQ): the white follows each scene's own peak instead of the
 * film's. Each frame, a sample of a sixteenth of its pixels gives the 99.9th
 * percentile of the strongest R'G'B' channel; that peak is smoothed over
 * about a second (in log2, 20 frames), and taken as it is at a cut, when the
 * picture's average jumps. Never under min_peak, 225 nits by default (a
 * night stays a night), never over the film's stated peak. Hable's input is
 * then in units of 203 nits (BT.2408's reference white), as libplacebo has
 * it, mpv's renderer, with its own peak detection and the same curve: in
 * units of 100 nits, the same scene peak gave a brighter picture, which a
 * floor of 300 nits hid only in scenes under it (engine/ffmpeg/README.md).
 *
 * What makes it fast: no RGB planes, no float frames, one pass over the
 * picture. Each 2x2 block shares its chroma sample: its four pixels are
 * mapped, and the output chroma is their average. A block's linear light is
 * computed first, then all its gammas in one run: the gamma was half the
 * time while each waited at the end of its own pixels' work. Eight lanes
 * (generic, AVX2) or sixteen (AVX-512), chosen at run time; the same picture
 * to the bit from AVX2 and AVX-512. Four on ARM (NEON): eight took two
 * registers each, and the block's work spilled to the stack. Four in SSE4.1,
 * on x86 without AVX2, the gamma from a table by exponent (oetf_sse4).
 */

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "config.h"
#include "libavutil/attributes.h"
#include "libavutil/cpu.h"
#include "libavutil/dict.h"
#include "libavutil/dovi_meta.h"
#include "libavutil/mastering_display_metadata.h"
#include "libavutil/mem.h"
#include "libavutil/opt.h"
#include "libavutil/pixdesc.h"

#include "avfilter.h"
#include "colorspace.h"
#include "filters.h"
#include "formats.h"
#include "video.h"

/* FFmpeg builds with -ffp-contract=off. Here, fused multiply-adds are allowed:
 * nothing depends on the last bit, and without them every a * b + c is two
 * instructions (profiled: 1300 separate multiplies and adds in the hot loop,
 * half the work). */
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize ("fp-contract=fast")
#elif defined(__clang__)
#pragma clang fp contract(fast)
#endif

#define PQ_STEPS   8192    /* PQ code value to linear light, by direct index: 32 KB, in the L1 cache */
#define OETF_STEPS 65536   /* linear light to gamma, by direct index */
#define DYN_DECAY  20.0    /* frames: the scene peak's smoothing */
#define DYN_CUT    0.08    /* PQ code: a jump in the average this large is a cut */
#define DYN_UNIT   203.0   /* nits at 1.0 in Hable's input with dynamic=1, else 100 */
#define OOTF_STEPS 16384   /* HLG scene luminance to the OOTF's factor */
#define HLG_PEAK   1000.0  /* nits: BT.2100's reference display for HLG */
#define MEASURE_JOBS 16    /* the peak's sample, in this many slices at most */
#define GAMMA_OCTAVES 32   /* SSE4.1 gamma table: octaves under 1.0 */
#define GAMMA_BITS 10      /* and mantissa bits of each */

enum { TRC_AUTO, TRC_PQ, TRC_HLG, TRC_DOVI };
enum { HK_TINY, HK_A, HK_CB, HK_DE, HK_B, HK_DF, HK_EF, HK_W, HK_NB };
/* MODE_PQC: PQ with curve=bt2390, where it is built as a path of its own. */
enum { MODE_PQ, MODE_HLG, MODE_DOVI, MODE_PQC };

/* DoviMap, read from each frame's RPU: shared with the card filters. */
#include "vf_tonemap_protoflix_dovi.h"
#include "vf_tonemap_protoflix_noise.h"

typedef struct TonemapProtoFlixContext {
    const AVClass *class;
    double peak;           /* nits; 0: the frame's own, else 1000 */
    float pq[PQ_STEPS + 1];
    float hlg[PQ_STEPS + 1];       /* HLG code value to scene light, [0, 1] */
    float ootf[OOTF_STEPS + 1];    /* 10 * Ys^0.2: display light, 1.0 at 100 nits */
    int trc;               /* TRC_AUTO: from each frame */
    int is_hlg;            /* this frame */
    int is_dovi;           /* this frame: Dolby Vision profile 5, reshaped */
    DoviMap dovi;
    float *oetf;
    float *gtab;           /* SSE4.1: the gamma by exponent and mantissa (oetf_sse4) */
    /* What is added before the 8-bit output is truncated, 64x64 and tiled:
     * 0.5 everywhere (rounding) without dither; with it, blue noise in ]0, 1[
     * (vf_tonemap_protoflix_noise.h), the same at every frame so that the
     * encoder does not pay for it twice (PLAN-V2.md, Q-1). */
    float *dtab;
    int dither;
    /* 1 (default since 2026-12-01): the chroma interpolated between its
     * samples at the input, across and down, and sited left at the output, as
     * HEVC and H.264 have it; 0: repeated, and boxed at the output, as before
     * (PLAN-V2.md, Q-2: +10.9 dB of luma on coloured edges, the films equal or
     * better, +2 to 6 % of the filter's time). */
    int chroma;
    float white;           /* hable(peak) */
    /* curve=bt2390 (PLAN-V2.md, Q-4): ITU-R BT.2390's EETF, in the PQ domain
     * where it is defined, on the strongest BT.2020 channel: gain[code] is the
     * ratio out / in for that channel's 13-bit PQ code, built when the peak
     * moves; the channels keep their ratios, as with Hable. PQ only: HLG and
     * Dolby Vision keep Hable. */
    int curve;
    float *gain;
    double gain_for;
    double built_for;      /* peak the white was computed for */
    int dynamic;           /* the white follows each scene's peak (PQ) */
    double min_peak;       /* nits: the scene peak's floor */
    double unit;           /* nits at 1.0 in the PQ table and in Hable's input */
    double built_unit;     /* unit the white was computed for */
    int dyn_started;
    double dyn_log;        /* smoothed scene peak, log2 of nits */
    double dyn_avg;        /* smoothed average PQ code of the strongest channel */
    int avx2;              /* AVX2 and FMA */
    int avx512;            /* AVX-512: 16 lanes, 32 registers */
    int simd;              /* 0: the generic code only, for comparisons */
    int use_avx512;        /* 0: AVX2 at most, for comparisons */
    int gather;            /* table lookups: -1 auto, 0 lane by lane, 1 hardware gathers */
    int hwgather;          /* this run: hardware gathers */
    int neon;              /* ARM: four lanes, one register each */
    int sse4;              /* x86 without AVX2: SSE4.1, four lanes */
    /* The peak's sample, a histogram per slice, added up after. */
    unsigned mhist[MEASURE_JOBS][1024];
    uint64_t msum[MEASURE_JOBS];
    unsigned mn[MEASURE_JOBS];
    /* SSE4.1: the Hable factor's constants and the white, four of each, read
     * from here (hable_k_sse4). */
    float hk[HK_NB][4] __attribute__((aligned(16)));
} TonemapProtoFlixContext;

typedef struct ThreadData {
    AVFrame *in, *out;
} ThreadData;

static double pq_to_linear(double v)
{
    const double m1 = 2610.0 / 16384, m2 = 2523.0 / 4096 * 128;
    const double c1 = 3424.0 / 4096, c2 = 2413.0 / 4096 * 32, c3 = 2392.0 / 4096 * 32;
    double p = pow(v, 1 / m2);
    return 100 * pow(FFMAX(p - c1, 0) / (c2 - c3 * p), 1 / m1);
}

/* BT.2100 HLG inverse OETF: code value to scene light in [0, 1]. */
static double hlg_to_scene(double v)
{
    const double a = 0.17883277, b = 1 - 4 * a, c = 0.5 - a * log(4 * a);
    return v <= 0.5 ? v * v / 3 : (exp((v - c) / a) + b) / 12;
}

static av_always_inline float hable(float x)
{
    const float a = 0.15f, b = 0.5f, c = 0.1f, d = 0.2f, e = 0.02f, f = 0.3f;
    return (x * (a * x + c * b) + d * e) / (x * (a * x + b) + d * f) - e / f;
}

/* PQ: linear nits to code value in [0, 1]. */
static double linear_to_pq(double nits)
{
    const double m1 = 2610.0 / 16384, m2 = 2523.0 / 4096 * 128;
    const double c1 = 3424.0 / 4096, c2 = 2413.0 / 4096 * 32, c3 = 2392.0 / 4096 * 32;
    double y = pow(FFMAX(nits, 0) / 10000, m1);
    return pow((c1 + c2 * y) / (1 + c3 * y), m2);
}

/*
 * ITU-R BT.2390-10, 5.4.1: the source's range [0, peak] onto the target's
 * [0, unit] (the white of the SDR picture: 100 nits, or 203 with the scene's
 * peak, as Hable's normalisation has it), in PQ code values, a Hermite spline
 * above the knee KS = 1.5 * maxLum - 0.5, the identity below it. No black
 * lift: both blacks are 0. gain[i] = L_out / L_in for PQ code i / PQ_STEPS.
 */
static void build_bt2390(TonemapProtoFlixContext *s, double peak)
{
    const double pw = linear_to_pq(peak), maxlum = linear_to_pq(s->unit) / pw;
    const double ks = 1.5 * maxlum - 0.5;
    for (int i = 0; i <= PQ_STEPS; i++) {
        const double e = (double)i / PQ_STEPS, lin = pq_to_linear(e);
        double e1 = e / pw, e2;
        if (lin <= 0) {
            s->gain[i] = i ? s->gain[i - 1] : 1;
            continue;
        }
        if (e1 >= 1) {
            e2 = maxlum;
        } else if (e1 < ks || ks >= 1) {
            e2 = e1;
        } else {
            const double t = (e1 - ks) / (1 - ks), t2 = t * t, t3 = t2 * t;
            e2 = (2 * t3 - 3 * t2 + 1) * ks + (t3 - 2 * t2 + t) * (1 - ks) + (-2 * t3 + 3 * t2) * maxlum;
        }
        s->gain[i] = pq_to_linear(e2 * pw) / lin;
    }
    s->gain_for = peak;
}

static av_cold int init(AVFilterContext *ctx)
{
    TonemapProtoFlixContext *s = ctx->priv;

    if (!(s->dtab = av_malloc_array(64 * 64, sizeof(*s->dtab))))
        return AVERROR(ENOMEM);
    if (s->curve && !(s->gain = av_malloc_array(PQ_STEPS + 1, sizeof(*s->gain))))
        return AVERROR(ENOMEM);
    for (int i = 0; i < 64 * 64; i++)
        s->dtab[i] = s->dither ? (tonemap_protoflix_noise[i] + 0.5f) / 4096 : 0.5f;
    s->oetf = av_malloc_array(OETF_STEPS + 1, sizeof(*s->oetf));
    if (!s->oetf)
        return AVERROR(ENOMEM);
    /* With the scene's peak, libplacebo's unit; with the film's, zscale's
     * (npl=100), as the server's chain and table have it. */
    s->unit = s->dynamic ? DYN_UNIT : 100;
    for (int i = 0; i <= PQ_STEPS; i++) {
        s->pq[i] = pq_to_linear((double)i / PQ_STEPS) * 100 / s->unit;
        s->hlg[i] = hlg_to_scene((double)i / PQ_STEPS);
    }
    for (int i = 0; i <= OOTF_STEPS; i++)
        s->ootf[i] = HLG_PEAK / 100 * pow((double)i / OOTF_STEPS, 0.2);
    for (int i = 0; i <= OETF_STEPS; i++)
        s->oetf[i] = pow((double)i / OETF_STEPS, 1 / 2.4);
#if ARCH_X86 && defined(__GNUC__)
    s->avx2 = s->simd && !!(av_get_cpu_flags() & AV_CPU_FLAG_AVX2);
    s->avx512 = s->avx2 && s->use_avx512 && !!(av_get_cpu_flags() & AV_CPU_FLAG_AVX512);
    /* Hardware gathers where they won (2026-11-12): AVX-512, 6 % faster than
     * lane by lane on a Xeon E-2386G even with the Downfall microcode. In AVX2
     * they lost everywhere measured: 38 % slower on that Xeon, 12 % on a
     * Ryzen 7 5700G, which Downfall does not touch. */
    s->hwgather = s->gather > 0 || (s->gather < 0 && s->avx512);
    s->sse4 = s->simd && !s->avx2 && !!(av_get_cpu_flags() & AV_CPU_FLAG_SSE4);
    if (s->sse4) {
        /* Entry k: x = (1 + m / 2^GAMMA_BITS) * 2^(e - GAMMA_OCTAVES), its gamma;
         * two more at 1.0 for the interpolation at white. */
        const int n = (GAMMA_OCTAVES << GAMMA_BITS) + 2;
        if (!(s->gtab = av_malloc_array(n, sizeof(*s->gtab))))
            return AVERROR(ENOMEM);
        for (int k = 0; k < n; k++) {
            const double x = ldexp(1.0 + (double)(k & ((1 << GAMMA_BITS) - 1)) / (1 << GAMMA_BITS),
                                   (k >> GAMMA_BITS) - GAMMA_OCTAVES);
            s->gtab[k] = pow(FFMIN(x, 1.0), 1 / 2.4);
        }
        /* Hable's constants as the generic code has them, products and
         * quotient in floats. */
        const float a = 0.15f, b = 0.5f, c = 0.1f, d = 0.2f, e = 0.02f, f = 0.3f;
        const float hk[HK_W] = { [HK_TINY] = 1e-6f, [HK_A] = a, [HK_CB] = c * b, [HK_DE] = d * e,
                                 [HK_B] = b, [HK_DF] = d * f, [HK_EF] = e / f };
        for (int k = 0; k < HK_W; k++)
            for (int l = 0; l < 4; l++)
                s->hk[k][l] = hk[k];
    }
#endif
#if ARCH_AARCH64 && defined(__GNUC__)
    s->neon = s->simd && !!(av_get_cpu_flags() & AV_CPU_FLAG_NEON);
#endif
    return 0;
}

static av_cold void uninit(AVFilterContext *ctx)
{
    TonemapProtoFlixContext *s = ctx->priv;
    av_freep(&s->oetf);
    av_freep(&s->gtab);
    av_freep(&s->dtab);
    av_freep(&s->gain);
}

static int query_formats(const AVFilterContext *ctx,
                         AVFilterFormatsConfig **cfg_in,
                         AVFilterFormatsConfig **cfg_out)
{
    static const enum AVPixelFormat in_fmts[] = { AV_PIX_FMT_YUV420P10, AV_PIX_FMT_P010, AV_PIX_FMT_NONE };
    /* NV12 for the encoders of cards (format=nv12,hwupload): the chroma
     * written interleaved, where a scaler after interleaved it in a pass of
     * its own. Same picture to the bit. */
    static const enum AVPixelFormat out_fmts[] = { AV_PIX_FMT_YUV420P, AV_PIX_FMT_NV12, AV_PIX_FMT_NONE };
    int ret;

    if ((ret = ff_formats_ref(ff_make_pixel_format_list(in_fmts), &cfg_in[0]->formats)) < 0 ||
        (ret = ff_formats_ref(ff_make_pixel_format_list(out_fmts), &cfg_out[0]->formats)) < 0)
        return ret;
    if ((ret = ff_formats_ref(ff_all_color_spaces(), &cfg_in[0]->color_spaces)) < 0 ||
        (ret = ff_formats_ref(ff_all_color_ranges(), &cfg_in[0]->color_ranges)) < 0)
        return ret;
    if ((ret = ff_formats_ref(ff_make_formats_list_singleton(AVCOL_SPC_BT709), &cfg_out[0]->color_spaces)) < 0 ||
        (ret = ff_formats_ref(ff_make_formats_list_singleton(AVCOL_RANGE_MPEG), &cfg_out[0]->color_ranges)) < 0)
        return ret;
    return 0;
}

/*
 * Eight pixels at a time, in GCC's vector types: SSE2 or NEON for any
 * processor. The row work is built a second time for AVX2 (FMA, and table
 * lookups as hardware gathers), chosen at run time.
 */
typedef float vf __attribute__((vector_size(32)));
typedef float vf4 __attribute__((vector_size(16)));
typedef int32_t vi __attribute__((vector_size(32)));
typedef uint16_t vu16 __attribute__((vector_size(16)));
typedef uint8_t vu8 __attribute__((vector_size(8)));
#define LANES 8

/* Lane-wise minimum and maximum, as single instructions: SSE2 on any x86-64,
 * NEON on ARM. Comparisons and masks instead cost three times as many. */
#if ARCH_X86
#include <emmintrin.h>
static av_always_inline vf vmin(vf a, vf b)
{
    vf4 a0 = __builtin_shufflevector(a, a, 0, 1, 2, 3), a1 = __builtin_shufflevector(a, a, 4, 5, 6, 7);
    vf4 b0 = __builtin_shufflevector(b, b, 0, 1, 2, 3), b1 = __builtin_shufflevector(b, b, 4, 5, 6, 7);
    vf4 lo = (vf4)_mm_min_ps((__m128)a0, (__m128)b0), hi = (vf4)_mm_min_ps((__m128)a1, (__m128)b1);
    return __builtin_shufflevector(lo, hi, 0, 1, 2, 3, 4, 5, 6, 7);
}

static av_always_inline vf vmax(vf a, vf b)
{
    vf4 a0 = __builtin_shufflevector(a, a, 0, 1, 2, 3), a1 = __builtin_shufflevector(a, a, 4, 5, 6, 7);
    vf4 b0 = __builtin_shufflevector(b, b, 0, 1, 2, 3), b1 = __builtin_shufflevector(b, b, 4, 5, 6, 7);
    vf4 lo = (vf4)_mm_max_ps((__m128)a0, (__m128)b0), hi = (vf4)_mm_max_ps((__m128)a1, (__m128)b1);
    return __builtin_shufflevector(lo, hi, 0, 1, 2, 3, 4, 5, 6, 7);
}
#elif ARCH_AARCH64
#include <arm_neon.h>
static av_always_inline vf vmin(vf a, vf b)
{
    vf4 a0 = __builtin_shufflevector(a, a, 0, 1, 2, 3), a1 = __builtin_shufflevector(a, a, 4, 5, 6, 7);
    vf4 b0 = __builtin_shufflevector(b, b, 0, 1, 2, 3), b1 = __builtin_shufflevector(b, b, 4, 5, 6, 7);
    vf4 lo = (vf4)vminq_f32((float32x4_t)a0, (float32x4_t)b0), hi = (vf4)vminq_f32((float32x4_t)a1, (float32x4_t)b1);
    return __builtin_shufflevector(lo, hi, 0, 1, 2, 3, 4, 5, 6, 7);
}

static av_always_inline vf vmax(vf a, vf b)
{
    vf4 a0 = __builtin_shufflevector(a, a, 0, 1, 2, 3), a1 = __builtin_shufflevector(a, a, 4, 5, 6, 7);
    vf4 b0 = __builtin_shufflevector(b, b, 0, 1, 2, 3), b1 = __builtin_shufflevector(b, b, 4, 5, 6, 7);
    vf4 lo = (vf4)vmaxq_f32((float32x4_t)a0, (float32x4_t)b0), hi = (vf4)vmaxq_f32((float32x4_t)a1, (float32x4_t)b1);
    return __builtin_shufflevector(lo, hi, 0, 1, 2, 3, 4, 5, 6, 7);
}
#else
static av_always_inline vf vmin(vf a, vf b)
{
    vi m = a < b;
    return (vf)(((vi)a & m) | ((vi)b & ~m));
}

static av_always_inline vf vmax(vf a, vf b)
{
    vi m = a > b;
    return (vf)(((vi)a & m) | ((vi)b & ~m));
}
#endif

static av_always_inline vf vclamp(vf x, float lo, float hi)
{
    const vf l = { lo, lo, lo, lo, lo, lo, lo, lo }, h = { hi, hi, hi, hi, hi, hi, hi, hi };
    return vmin(vmax(x, l), h);
}

static av_always_inline vf vclamp01(vf x)
{
    return vclamp(x, 0, 1);
}

/*
 * Table lookups, eight at a time. The indices go to memory in one vector
 * store (forwarded to the scalar loads that follow), the values come back
 * into a register lane by lane. Writing the values to memory one by one and
 * reading them back as a vector stalled on every lookup (store forwarding
 * fails from narrow stores to a wide load): 93 % of the time, profiled. The
 * hardware gather is slower still where the microcode against Downfall
 * (Gather Data Sampling) is loaded, as on most Intel processors of the 6th
 * to 11th generations.
 */
static av_always_inline vf gather1_c(const float *t, vi i)
{
    int32_t ix[LANES];
    memcpy(ix, &i, sizeof(i));
    vf o = { t[ix[0]], t[ix[1]], t[ix[2]], t[ix[3]], t[ix[4]], t[ix[5]], t[ix[6]], t[ix[7]] };
    return o;
}

static av_always_inline void gather3_c(const float *t, vi a, vi b, vi c, vf *x, vf *y, vf *z)
{
    *x = gather1_c(t, a);
    *y = gather1_c(t, b);
    *z = gather1_c(t, c);
}

/* Eight 32-bit values, already in [0, 255], to eight bytes. Converted lane
 * by lane, GCC builds them a byte at a time with shifts and ors. */
static av_always_inline void put8_c(uint8_t *dst, vi v)
{
#if ARCH_X86
    int32_t t[LANES];
    memcpy(t, &v, sizeof(v));
    __m128i a = _mm_loadu_si128((const __m128i *)t), b = _mm_loadu_si128((const __m128i *)(t + 4));
    __m128i w = _mm_packs_epi32(a, b);
    _mm_storel_epi64((__m128i *)dst, _mm_packus_epi16(w, w));
#else
    for (int k = 0; k < LANES; k++)
        dst[k] = v[k];
#endif
}

#define PUT8(dst, v) put8_c(dst, v)
/* Eight lanes, for the generic code and AVX2. */
#define VF vf
#define VI vi
#define VU16 vu16
#define VHALF vf4
#define DUPLO(v) __builtin_shufflevector(v, v, 0, 0, 1, 1, 2, 2, 3, 3)
#define DUPHI(v) __builtin_shufflevector(v, v, 4, 4, 5, 5, 6, 6, 7, 7)
#define INTERLO(a, b) __builtin_shufflevector(a, b, 0, 8, 1, 9, 2, 10, 3, 11)
#define INTERHI(a, b) __builtin_shufflevector(a, b, 4, 12, 5, 13, 6, 14, 7, 15)
#define EVEN(v) __builtin_shufflevector(v, v, 0, 2, 4, 6)
#define ODD(v) __builtin_shufflevector(v, v, 1, 3, 5, 7)
#define JOIN(a, b) __builtin_shufflevector(a, b, 0, 1, 2, 3, 4, 5, 6, 7)
#define PUTN(dst, v) PUT8(dst, v)
#define FUNC(name) name ## _c
#define GATHER3(t, a, b, c, x, y, z) gather3_c(t, a, b, c, x, y, z)
#define GATHER1(t, i) gather1_c(t, i)
#define DIV(a, b) ((a) / (b))
#define MINF(a, b) vmin(a, b)
#define MAXF(a, b) vmax(a, b)
#define TARGET
#include "vf_tonemap_protoflix_template.c"
#undef FUNC
#undef GATHER3
#undef GATHER1
#undef DIV
#undef MINF
#undef MAXF
#undef TARGET

#if ARCH_X86 && defined(__GNUC__)
#include <immintrin.h>

/*
 * Gamma, x^(1/2.4) = x^(5/12), computed in registers. x = m * 2^e: the
 * mantissa's power by a polynomial of degree 3 (within 8.5e-5, a
 * fiftieth of an 8-bit level), and 2^(5e/12) as 2^k * 2^(j/12) with
 * 5e = 12k + j, the twelve values of 2^(j/12) held in two registers and
 * picked by permutation. The split of e is done in floats: the integer multiplies it
 * took before cost 10 cycles each on Intel, and the gamma half the filter's
 * time (measured, 2026-11-11).
 */
__attribute__((target("avx2,fma")))
static av_always_inline vf oetf_avx2(vf v)
{
    const __m256 lo = _mm256_setr_ps(1.0f, 1.05946309f, 1.12246205f, 1.18920712f,
                                     1.25992105f, 1.33483985f, 1.41421356f, 1.49830708f);
    const __m256 hi = _mm256_setr_ps(1.58740105f, 1.68179283f, 1.78179744f, 1.88774863f, 0, 0, 0, 0);
    vf x = (vf)_mm256_max_ps((__m256)v, _mm256_set1_ps(1e-12f));
    vi bits = (vi)x;
    vf e = 5.0f * __builtin_convertvector((bits >> 23) - 127, vf); /* 5e, <= 0 for x <= 1 */
    vf t = (vf)((bits & 0x7fffff) | 0x3f800000) - 1.0f;
    vf p = 1.00008508f + t * (0.413557516f + t * (-0.103109821f + t * 0.0243921512f));
    vf kf = (vf)_mm256_floor_ps((__m256)(e * (1.0f / 12)));
    vi j = __builtin_convertvector(e - 12.0f * kf, vi);         /* exact: small integers */
    __m256 tl = _mm256_permutevar8x32_ps(lo, (__m256i)j);
    __m256 th = _mm256_permutevar8x32_ps(hi, (__m256i)(j - 8));
    vf two = (vf)_mm256_blendv_ps(tl, th, (__m256)(vi)(j > 7));
    vf out = p * two;
    /* The octave into the exponent: shifted unsigned, kf may be negative. */
    typedef uint32_t vu __attribute__((vector_size(32)));
    return (vf)((vi)out + (vi)((vu)__builtin_convertvector(kf, vi) << 23));
}

__attribute__((target("avx2,fma")))
static av_always_inline void put8_avx2(uint8_t *dst, vi v)
{
    __m256i x = (__m256i)v;
    __m128i w = _mm_packs_epi32(_mm256_castsi256_si128(x), _mm256_extracti128_si256(x, 1));
    _mm_storel_epi64((__m128i *)dst, _mm_packus_epi16(w, w));
}

#define OETF_CALC(v) oetf_avx2(v)
#undef PUT8
#define PUT8(dst, v) put8_avx2(dst, v)
#define FUNC(name) name ## _avx2
#define GATHER3(t, a, b, c, x, y, z) gather3_c(t, a, b, c, x, y, z)
#define GATHER1(t, i) gather1_c(t, i)
#define DIV(a, b) ((a) / (b))
#define MINF(a, b) ((vf)_mm256_min_ps((__m256)(a), (__m256)(b)))
#define MAXF(a, b) ((vf)_mm256_max_ps((__m256)(a), (__m256)(b)))
#define TARGET __attribute__((target("avx2,fma")))
#include "vf_tonemap_protoflix_template.c"
#undef FUNC
#undef GATHER3
#undef GATHER1
/* The same, the lookups as hardware gathers. */
__attribute__((target("avx2,fma")))
static av_always_inline vf gather1_avx2g(const float *t, vi i)
{
    return (vf)_mm256_i32gather_ps(t, (__m256i)i, 4);
}
#define FUNC(name) name ## _avx2g
#define GATHER3(t, a, b, c, x, y, z) (*(x) = gather1_avx2g(t, a), *(y) = gather1_avx2g(t, b), *(z) = gather1_avx2g(t, c))
#define GATHER1(t, i) gather1_avx2g(t, i)
#include "vf_tonemap_protoflix_template.c"
#undef FUNC
#undef GATHER3
#undef GATHER1
#undef DIV
#undef MINF
#undef MAXF
#undef TARGET
#undef OETF_CALC
#undef PUT8
#undef VF
#undef VI
#undef VU16
#undef VHALF
#undef DUPLO
#undef DUPHI
#undef INTERLO
#undef INTERHI
#undef EVEN
#undef ODD
#undef JOIN
#undef PUTN

/*
 * AVX-512: sixteen pixels a vector, and 32 registers, where AVX2's 16 made the
 * compiler spill the block's work to the stack (profiled). The same
 * arithmetic, so the same picture to the bit.
 */
typedef float vf16 __attribute__((vector_size(64)));
typedef int32_t vi16 __attribute__((vector_size(64)));
typedef uint16_t vu16x16 __attribute__((vector_size(32)));

__attribute__((target("avx512f,avx512bw,avx512vl,avx2,fma")))
static av_always_inline vf16 gather1_16(const float *t, vi16 i)
{
    int32_t ix[16];
    memcpy(ix, &i, sizeof(i));
    vf16 o = { t[ix[0]], t[ix[1]], t[ix[2]], t[ix[3]], t[ix[4]], t[ix[5]], t[ix[6]], t[ix[7]],
               t[ix[8]], t[ix[9]], t[ix[10]], t[ix[11]], t[ix[12]], t[ix[13]], t[ix[14]], t[ix[15]] };
    return o;
}

__attribute__((target("avx512f,avx512bw,avx512vl,avx2,fma")))
static av_always_inline void gather3_16(const float *t, vi16 a, vi16 b, vi16 c, vf16 *x, vf16 *y, vf16 *z)
{
    *x = gather1_16(t, a);
    *y = gather1_16(t, b);
    *z = gather1_16(t, c);
}

/* oetf_avx2 on sixteen lanes: the twelve powers of 2^(1/12) fit one register. */
__attribute__((target("avx512f,avx512bw,avx512vl,avx2,fma")))
static av_always_inline vf16 oetf_avx512(vf16 v)
{
    const __m512 pow2 = _mm512_setr_ps(1.0f, 1.05946309f, 1.12246205f, 1.18920712f,
                                       1.25992105f, 1.33483985f, 1.41421356f, 1.49830708f,
                                       1.58740105f, 1.68179283f, 1.78179744f, 1.88774863f, 0, 0, 0, 0);
    vf16 x = (vf16)_mm512_max_ps((__m512)v, _mm512_set1_ps(1e-12f));
    vi16 bits = (vi16)x;
    vf16 e = 5.0f * __builtin_convertvector((bits >> 23) - 127, vf16);
    vf16 t = (vf16)((bits & 0x7fffff) | 0x3f800000) - 1.0f;
    vf16 p = 1.00008508f + t * (0.413557516f + t * (-0.103109821f + t * 0.0243921512f));
    vf16 kf = (vf16)_mm512_roundscale_ps((__m512)(e * (1.0f / 12)), _MM_FROUND_TO_NEG_INF);
    vi16 j = __builtin_convertvector(e - 12.0f * kf, vi16);
    vf16 two = (vf16)_mm512_permutexvar_ps((__m512i)j, pow2);
    vf16 out = p * two;
    typedef uint32_t vu16x32 __attribute__((vector_size(64)));
    return (vf16)((vi16)out + (vi16)((vu16x32)__builtin_convertvector(kf, vi16) << 23));
}

/* Sixteen values in [0, 255] to sixteen bytes, in one instruction. */
__attribute__((target("avx512f,avx512bw,avx512vl,avx2,fma")))
static av_always_inline void put16_avx512(uint8_t *dst, vi16 v)
{
    _mm_storeu_si128((__m128i *)dst, _mm512_cvtusepi32_epi8((__m512i)v));
}

#define VF vf16
#define VI vi16
#define VU16 vu16x16
#define VHALF vf
#undef LANES
#define LANES 16
#define DUPLO(v) __builtin_shufflevector(v, v, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7)
#define DUPHI(v) __builtin_shufflevector(v, v, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14, 15, 15)
#define INTERLO(a, b) __builtin_shufflevector(a, b, 0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23)
#define INTERHI(a, b) __builtin_shufflevector(a, b, 8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31)
#define EVEN(v) __builtin_shufflevector(v, v, 0, 2, 4, 6, 8, 10, 12, 14)
#define ODD(v) __builtin_shufflevector(v, v, 1, 3, 5, 7, 9, 11, 13, 15)
#define JOIN(a, b) __builtin_shufflevector(a, b, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15)
#define PUTN(dst, v) put16_avx512(dst, v)
#define OETF_CALC(v) oetf_avx512(v)
#define FUNC(name) name ## _avx512
#define GATHER3(t, a, b, c, x, y, z) gather3_16(t, a, b, c, x, y, z)
#define GATHER1(t, i) gather1_16(t, i)
#define DIV(a, b) ((a) / (b))
#define MINF(a, b) ((vf16)_mm512_min_ps((__m512)(a), (__m512)(b)))
#define MAXF(a, b) ((vf16)_mm512_max_ps((__m512)(a), (__m512)(b)))
#define TARGET __attribute__((target("avx512f,avx512bw,avx512vl,avx2,fma")))
#include "vf_tonemap_protoflix_template.c"
#undef FUNC
#undef GATHER3
#undef GATHER1
__attribute__((target("avx512f,avx512bw,avx512vl,avx2,fma")))
static av_always_inline vf16 gather1_16g(const float *t, vi16 i)
{
    return (vf16)_mm512_i32gather_ps((__m512i)i, t, 4);
}
#define FUNC(name) name ## _avx512g
#define GATHER3(t, a, b, c, x, y, z) (*(x) = gather1_16g(t, a), *(y) = gather1_16g(t, b), *(z) = gather1_16g(t, c))
#define GATHER1(t, i) gather1_16g(t, i)
#include "vf_tonemap_protoflix_template.c"
#undef FUNC
#undef GATHER3
#undef GATHER1
#undef DIV
#undef MINF
#undef MAXF
#undef TARGET
#undef OETF_CALC
#undef PUTN
#undef LANES
#define LANES 8
#endif

#if ARCH_X86 && defined(__GNUC__)
/*
 * SSE4.1, for x86 processors without AVX2 (Intel before Haswell, the Atom,
 * Celeron and Pentium Silver up to Gemini Lake): four pixels a vector, one
 * register each, as NEON has them. The generic code's eight lanes took two
 * registers each, and its gamma read a 256 KB table, evenly spaced: coarse
 * near black, and out of the cache of such processors.
 */
#undef VF
#undef VI
#undef VU16
#undef VHALF
#undef DUPLO
#undef DUPHI
#undef INTERLO
#undef INTERHI
#undef EVEN
#undef ODD
#undef JOIN
#undef PUTN
#undef LANES
#include <smmintrin.h>
typedef int32_t vi4s __attribute__((vector_size(16)));
typedef uint16_t vu16x4s __attribute__((vector_size(8)));
typedef float vf2s __attribute__((vector_size(8)));

/*
 * Table lookups, four at a time. The indices go to memory in one store and
 * come back as plain loads: taken out of the register lane by lane (pextrd),
 * each cost two micro-operations on Sandy Bridge, one of them on its only
 * shuffle port, and the lookups were a third of the filter's time there
 * (Zetta, 2026-12-06). The empty asm keeps the compiler from reading them
 * back out of the register.
 */
__attribute__((target("sse4.1")))
static av_always_inline vf4 gather1_4s(const float *t, vi4s i)
{
    int32_t k[4] __attribute__((aligned(16)));
    memcpy(k, &i, sizeof(k));
    __asm__("" : "+m"(k));
    vf4 o = { t[k[0]], t[k[1]], t[k[2]], t[k[3]] };
    return o;
}

__attribute__((target("sse4.1")))
static av_always_inline void gather3_4s(const float *t, vi4s a, vi4s b, vi4s c, vf4 *x, vf4 *y, vf4 *z)
{
    *x = gather1_4s(t, a);
    *y = gather1_4s(t, b);
    *z = gather1_4s(t, c);
}

/* Two neighbouring floats into the low half of a register (movsd). */
__attribute__((target("sse4.1")))
static av_always_inline __m128 load2_sse4(const float *p)
{
    double d;
    memcpy(&d, p, sizeof(d));
    return _mm_castpd_ps(_mm_set_sd(d));
}

/*
 * The gamma, from a table indexed by the value's own bits: its exponent (the
 * 32 octaves under 1.0) and the top GAMMA_BITS bits of its mantissa, with a
 * linear interpolation on the rest. 128 KB, in the second-level cache; every
 * octave as finely sampled, near black as near white, where the generic
 * code's evenly spaced 256 KB table is coarse near black. Within a few units
 * of the last float bit of x^(1/2.4). On an i5 M 480 (Westmere), oetf_avx2's
 * arithmetic made this filter only a quarter faster than the generic code: its
 * twelve gammas a block were half of its time there.
 */
__attribute__((target("sse4.1")))
static av_always_inline vf4 oetf_sse4(const float *tab, vf4 v)
{
    const vi4s base = (vi4s){ 0 } + ((127 - GAMMA_OCTAVES) << 23);
    /* v is in [0, 1] (clamped by the caller): at most the entry of 1.0, with
     * no fraction. Under 2^-32 (or 0), the first entry with no fraction, as
     * 2^-32 itself: one maximum, where masks took three operations and a
     * minimum one more. */
    vi4s bits = (vi4s)_mm_max_ps((__m128)v, _mm_castsi128_ps((__m128i)base)), d = bits - base;
    vi4s i = (vi4s)_mm_srli_epi32((__m128i)d, 23 - GAMMA_BITS);
    vf4 f = __builtin_convertvector(d & ((1 << (23 - GAMMA_BITS)) - 1), vf4) * (1.0f / (1 << (23 - GAMMA_BITS)));
    /* Each lane's entry and the next in one 8-byte load, then split: four
     * loads and four shuffles, where two lookups took eight of each. The
     * indices through memory, as in gather1_4s. */
    int32_t k[4] __attribute__((aligned(16)));
    memcpy(k, &i, sizeof(k));
    __asm__("" : "+m"(k));
    __m128 p0 = load2_sse4(tab + k[0]), p1 = load2_sse4(tab + k[1]);
    __m128 p2 = load2_sse4(tab + k[2]), p3 = load2_sse4(tab + k[3]);
    __m128 l01 = _mm_unpacklo_ps(p0, p1), l23 = _mm_unpacklo_ps(p2, p3);
    vf4 a = (vf4)_mm_movelh_ps(l01, l23), b = (vf4)_mm_movehl_ps(l23, l01);
    return a + f * (b - a);
}

/* Four values in [0, 255] to four bytes. */
__attribute__((target("sse4.1")))
static av_always_inline void put4_sse4(uint8_t *dst, vi4s v)
{
    __m128i w = _mm_packs_epi32((__m128i)v, (__m128i)v);
    uint32_t b = _mm_cvtsi128_si32(_mm_packus_epi16(w, w));
    memcpy(dst, &b, sizeof(b));
}

/*
 * Four uint16 to four floats: widened (pmovzxwd), then converted (cvtdq2ps).
 * GCC converted them lane by lane, pextrw and cvtsi2ss for each, with a pxor
 * and the shuffles to put them back: about 19 micro-operations for four, 11
 * of them on Sandy Bridge's shuffle port; a block has twelve such conversions
 * with chroma=1. Exact either way.
 */
__attribute__((target("sse4.1")))
static av_always_inline vf4 u16tof_sse4(vu16x4s v)
{
    /* From memory as GCC sees it: folded into pmovzxwd's own load when v was
     * just read, no shuffle to widen it otherwise. */
    return (vf4)_mm_cvtepi32_ps(_mm_cvtepu16_epi32(_mm_loadl_epi64((const __m128i *)&v)));
}

/*
 * hable(sig) / white / sig, as the template computes it (the same operations
 * in the same order), its constants read from memory: GCC built each from a
 * scalar (movss and shufps), on the shuffle port, at every use.
 */
__attribute__((target("sse4.1")))
static av_always_inline vf4 hable_k_sse4(const TonemapProtoFlixContext *s, vf4 R, vf4 G, vf4 B)
{
    const vf4 *c = (const vf4 *)s->hk;
    const vf4 sig = (vf4)_mm_max_ps(_mm_max_ps((__m128)R, (__m128)G), _mm_max_ps((__m128)B, (__m128)c[HK_TINY]));
    const vf4 num = sig * (c[HK_A] * sig + c[HK_CB]) + c[HK_DE];
    const vf4 den = sig * (c[HK_A] * sig + c[HK_B]) + c[HK_DF];
    return (num - c[HK_EF] * den) / (den * c[HK_W] * sig);
}

#define U16TOF(v) u16tof_sse4(v)
/* The chroma's sums in 32-bit lanes, widened as they are read, and taken
 * modulo 2^16 as the uint16 lanes had them: the same for codes out of the
 * 10 bits too. */
#define CI vi4s
#define CI_LOAD(dst, p) ((dst) = (vi4s)_mm_cvtepu16_epi32(_mm_loadl_epi64((const __m128i *)(p))))
#define CI_TOF(v) ((vf4)_mm_cvtepi32_ps((__m128i)((v) & 0xffff)))
#define HABLE_K(s, R, G, B) hable_k_sse4(s, R, G, B)
/* The even lanes of a, then of b: one shufps. */
#define EVENJOIN(a, b) __builtin_shufflevector(a, b, 0, 2, 4, 6)
/* curve=bt2390 built apart: the Hable path keeps no indices for it. */
#define SPLIT_CURVE 1
#define CURVE(s) (mode == MODE_PQC)
#define VF vf4
#define VI vi4s
#define VU16 vu16x4s
#define VHALF vf2s
#define LANES 4
#define DUPLO(v) __builtin_shufflevector(v, v, 0, 0, 1, 1)
#define DUPHI(v) __builtin_shufflevector(v, v, 2, 2, 3, 3)
#define INTERLO(a, b) __builtin_shufflevector(a, b, 0, 4, 1, 5)
#define INTERHI(a, b) __builtin_shufflevector(a, b, 2, 6, 3, 7)
#define EVEN(v) __builtin_shufflevector(v, v, 0, 2)
#define ODD(v) __builtin_shufflevector(v, v, 1, 3)
#define JOIN(a, b) __builtin_shufflevector(a, b, 0, 1, 2, 3)
#define PUTN(dst, v) put4_sse4(dst, v)
#define OETF_CALC(v) oetf_sse4(s->gtab, v)
#define FUNC(name) name ## _sse4
#define GATHER3(t, a, b, c, x, y, z) gather3_4s(t, a, b, c, x, y, z)
#define GATHER1(t, i) gather1_4s(t, i)
#define DIV(a, b) ((a) / (b))
#define MINF(a, b) ((vf4)_mm_min_ps((__m128)(a), (__m128)(b)))
#define MAXF(a, b) ((vf4)_mm_max_ps((__m128)(a), (__m128)(b)))
#define TARGET __attribute__((target("sse4.1")))
#include "vf_tonemap_protoflix_template.c"
#undef FUNC
#undef GATHER3
#undef GATHER1
#undef DIV
#undef MINF
#undef MAXF
#undef TARGET
#undef OETF_CALC
#undef PUTN
#undef VF
#undef VI
#undef VU16
#undef VHALF
#undef DUPLO
#undef DUPHI
#undef INTERLO
#undef INTERHI
#undef EVEN
#undef ODD
#undef JOIN
#undef LANES
#define LANES 8
#endif

#if ARCH_AARCH64 && defined(__GNUC__)
/*
 * NEON: four pixels a vector, one register each. Eight, as in the generic
 * code, took two registers each, and the block's work spilled to the stack
 * (6000 stack accesses in the row function, and 21 images 1080p a second on
 * a Cortex-X1, measured on the Pixel 6, 2026-11-12).
 */
typedef int32_t vi4 __attribute__((vector_size(16)));
typedef uint16_t vu16x4 __attribute__((vector_size(8)));
typedef float vf2 __attribute__((vector_size(8)));

static av_always_inline vf4 gather1_4(const float *t, vi4 i)
{
    /* The indices out of the vector two at a time (umov x, v.d[n]), split
     * by a shift: half the moves from the vector registers, which held up
     * the loads (a quarter of the filter's samples on the Cortex-X1). The
     * indices are never negative. */
    const uint64x2_t q = vreinterpretq_u64_s32((int32x4_t)i);
    const uint64_t lo = vgetq_lane_u64(q, 0), hi = vgetq_lane_u64(q, 1);
    vf4 o = { t[(uint32_t)lo], t[lo >> 32], t[(uint32_t)hi], t[hi >> 32] };
    return o;
}

static av_always_inline void gather3_4(const float *t, vi4 a, vi4 b, vi4 c, vf4 *x, vf4 *y, vf4 *z)
{
    *x = gather1_4(t, a);
    *y = gather1_4(t, b);
    *z = gather1_4(t, c);
}

/* oetf_avx2's arithmetic: the twelve powers of 2^(1/12) are 48 bytes, three
 * registers, picked by a byte table lookup. No 256 KB table to read from. */
static const float pow2_12[12] = {
    1.0f, 1.05946309f, 1.12246205f, 1.18920712f, 1.25992105f, 1.33483985f,
    1.41421356f, 1.49830708f, 1.58740105f, 1.68179283f, 1.78179744f, 1.88774863f,
};

static av_always_inline vf4 oetf_neon(vf4 v)
{
    /* Loads of constants: taken out of the row loop by the compiler. */
    const uint8x16x3_t pow2 = { { vld1q_u8((const uint8_t *)pow2_12), vld1q_u8((const uint8_t *)pow2_12 + 16),
                                  vld1q_u8((const uint8_t *)pow2_12 + 32) } };
    vf4 x = (vf4)vmaxq_f32((float32x4_t)v, vdupq_n_f32(1e-12f));
    vi4 bits = (vi4)x;
    vf4 e = 5.0f * __builtin_convertvector((bits >> 23) - 127, vf4);
    vf4 t = (vf4)((bits & 0x7fffff) | 0x3f800000) - 1.0f;
    vf4 p = 1.00008508f + t * (0.413557516f + t * (-0.103109821f + t * 0.0243921512f));
    vf4 kf = (vf4)vrndmq_f32((float32x4_t)(e * (1.0f / 12)));
    vi4 j = __builtin_convertvector(e - 12.0f * kf, vi4);
    /* The four bytes of entry j, for each lane. */
    vi4 idx = j * 0x04040404 + 0x03020100;
    vf4 two = (vf4)vqtbl3q_u8(pow2, (uint8x16_t)idx);
    vf4 out = p * two;
    typedef uint32_t vu4 __attribute__((vector_size(16)));
    return (vf4)((vi4)out + (vi4)((vu4)__builtin_convertvector(kf, vi4) << 23));
}

/* Four uint16 to four floats in two instructions (uxtl, ucvtf), where GCC 12
 * converted them lane by lane (umov, ucvtf, ins: 240 of each in the row
 * function). Exact either way. */
#define U16TOF(v) ((vf4)vcvtq_f32_u32(vmovl_u16((uint16x4_t)(v))))

/* Four values in [0, 255] to four bytes. */
static av_always_inline void put4_neon(uint8_t *dst, vi4 v)
{
    uint16x4_t h = vqmovun_s32((int32x4_t)v);
    uint8x8_t b = vqmovn_u16(vcombine_u16(h, h));
    uint32_t w = vget_lane_u32(vreinterpret_u32_u8(b), 0);
    memcpy(dst, &w, sizeof(w));
}

/* The generic code's, still defined where there is no x86 section. */
#undef PUT8
#undef VF
#undef VI
#undef VU16
#undef VHALF
#undef DUPLO
#undef DUPHI
#undef INTERLO
#undef INTERHI
#undef EVEN
#undef ODD
#undef JOIN
#undef PUTN
#define VF vf4
#define VI vi4
#define VU16 vu16x4
#define VHALF vf2
#undef LANES
#define LANES 4
#define DUPLO(v) __builtin_shufflevector(v, v, 0, 0, 1, 1)
#define DUPHI(v) __builtin_shufflevector(v, v, 2, 2, 3, 3)
#define INTERLO(a, b) __builtin_shufflevector(a, b, 0, 4, 1, 5)
#define INTERHI(a, b) __builtin_shufflevector(a, b, 2, 6, 3, 7)
#define EVEN(v) __builtin_shufflevector(v, v, 0, 2)
#define ODD(v) __builtin_shufflevector(v, v, 1, 3)
#define JOIN(a, b) __builtin_shufflevector(a, b, 0, 1, 2, 3)
#define PUTN(dst, v) put4_neon(dst, v)
#define OETF_CALC(v) oetf_neon(v)
#define FUNC(name) name ## _neon
#define GATHER3(t, a, b, c, x, y, z) gather3_4(t, a, b, c, x, y, z)
#define GATHER1(t, i) gather1_4(t, i)
#define DIV(a, b) ((a) / (b))
#define MINF(a, b) ((vf4)vminq_f32((float32x4_t)(a), (float32x4_t)(b)))
#define MAXF(a, b) ((vf4)vmaxq_f32((float32x4_t)(a), (float32x4_t)(b)))
#define TARGET
#include "vf_tonemap_protoflix_template.c"
#undef FUNC
#undef GATHER3
#undef GATHER1
#undef DIV
#undef MINF
#undef MAXF
#undef TARGET
#undef OETF_CALC
#undef PUTN
#undef VF
#undef VI
#undef VU16
#undef VHALF
#undef DUPLO
#undef DUPHI
#undef INTERLO
#undef INTERHI
#undef EVEN
#undef ODD
#undef JOIN
#undef LANES
#define LANES 8
#endif

static int tonemap_slice(AVFilterContext *ctx, void *arg, int jobnr, int nb_jobs)
{
    const TonemapProtoFlixContext *s = ctx->priv;
    ThreadData *td = arg;
    const int ch = (td->in->height + 1) >> 1;
    const int start = ch * jobnr / nb_jobs, end = ch * (jobnr + 1) / nb_jobs;
    for (int cy = start; cy < end; cy++) {
#if ARCH_X86 && defined(__GNUC__)
        if (s->avx512) {
            if (s->hwgather)
                tonemap_rows_avx512g(s, td->in, td->out, cy);
            else
                tonemap_rows_avx512(s, td->in, td->out, cy);
            continue;
        }
        if (s->avx2) {
            if (s->hwgather)
                tonemap_rows_avx2g(s, td->in, td->out, cy);
            else
                tonemap_rows_avx2(s, td->in, td->out, cy);
            continue;
        }
        if (s->sse4) {
            tonemap_rows_sse4(s, td->in, td->out, cy);
            continue;
        }
#endif
#if ARCH_AARCH64 && defined(__GNUC__)
        if (s->neon) {
            tonemap_rows_neon(s, td->in, td->out, cy);
            continue;
        }
#endif
        tonemap_rows_c(s, td->in, td->out, cy);
    }
    return 0;
}

/* The peak a frame or its stream states (MaxCLL, else the mastering
 * display's), in nits; 0 when it states none. */
static double stated_peak(const AVFrame *in)
{
    const AVFrameSideData *sd = av_frame_get_side_data(in, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);
    if (sd && ((const AVContentLightMetadata *)sd->data)->MaxCLL)
        return ((const AVContentLightMetadata *)sd->data)->MaxCLL;
    sd = av_frame_get_side_data(in, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
    if (sd && ((const AVMasteringDisplayMetadata *)sd->data)->has_luminance)
        return av_q2d(((const AVMasteringDisplayMetadata *)sd->data)->max_luminance);
    return 0;
}

/*
 * This frame's peak and average, from one pixel in four of one row in four:
 * the 99.9th percentile of the strongest R'G'B' channel's PQ code (a speck
 * does not set the white), and that channel's mean code.
 */
/* One slice of the peak's sample: every fourth pixel of every fourth row. */
static int measure_slice(AVFilterContext *ctx, void *arg, int jobnr, int nb_jobs)
{
    TonemapProtoFlixContext *s = ctx->priv;
    const AVFrame *in = arg;
    const int semi = in->format == AV_PIX_FMT_P010, sh = semi ? 6 : 0;
    const int rows = (in->height + 3) / 4;
    unsigned *hist = s->mhist[jobnr];
    uint64_t sum = 0;
    unsigned n = 0;
    memset(hist, 0, sizeof(s->mhist[0]));
    for (int y = 4 * (rows * jobnr / nb_jobs); y < 4 * (rows * (jobnr + 1) / nb_jobs) && y < in->height; y += 4) {
        const uint16_t *l = (const uint16_t *)(in->data[0] + y * in->linesize[0]);
        const uint16_t *u = (const uint16_t *)(in->data[1] + (y >> 1) * in->linesize[1]);
        const uint16_t *v = semi ? NULL : (const uint16_t *)(in->data[2] + (y >> 1) * in->linesize[2]);
        int x = 0;
#if ARCH_X86
        /* Four samples at a time (SSE2, any x86-64): the same operations in
         * the same order, so the same codes, to the bit. The three divisions
         * of each sample were most of this function's time, one at a time. */
        for (; x + 12 < in->width; x += 16) {
            const int c = x >> 1;
            const __m128i yi = _mm_setr_epi32(l[x] >> sh, l[x + 4] >> sh, l[x + 8] >> sh, l[x + 12] >> sh);
            const __m128i ui = semi ? _mm_setr_epi32(u[2 * c] >> sh, u[2 * c + 4] >> sh, u[2 * c + 8] >> sh, u[2 * c + 12] >> sh)
                                    : _mm_setr_epi32(u[c], u[c + 2], u[c + 4], u[c + 6]);
            const __m128i vi = semi ? _mm_setr_epi32(u[2 * c + 1] >> sh, u[2 * c + 5] >> sh, u[2 * c + 9] >> sh, u[2 * c + 13] >> sh)
                                    : _mm_setr_epi32(v[c], v[c + 2], v[c + 4], v[c + 6]);
            const __m128 c512 = _mm_set1_ps(512 / 896.0f), d896 = _mm_set1_ps(896.0f);
            const __m128 Y  = _mm_div_ps(_mm_cvtepi32_ps(_mm_sub_epi32(yi, _mm_set1_epi32(64))), _mm_set1_ps(876.0f));
            const __m128 cb = _mm_sub_ps(_mm_div_ps(_mm_cvtepi32_ps(ui), d896), c512);
            const __m128 cr = _mm_sub_ps(_mm_div_ps(_mm_cvtepi32_ps(vi), d896), c512);
            const __m128 r = _mm_add_ps(Y, _mm_mul_ps(_mm_set1_ps(1.4746f), cr));
            const __m128 g = _mm_sub_ps(_mm_sub_ps(Y, _mm_mul_ps(_mm_set1_ps(0.164553f), cb)),
                                        _mm_mul_ps(_mm_set1_ps(0.571353f), cr));
            const __m128 b = _mm_add_ps(Y, _mm_mul_ps(_mm_set1_ps(1.8814f), cb));
            /* _mm_max_ps(a, b) is a > b ? a : b, as FFMAX. */
            const __m128 mx = _mm_max_ps(_mm_max_ps(r, g), b);
            int32_t m[4];
            _mm_storeu_si128((__m128i *)m, _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(mx, _mm_set1_ps(1023)), _mm_set1_ps(0.5f))));
            for (int k = 0; k < 4; k++) {
                const int mk = av_clip(m[k], 0, 1023);
                hist[mk]++;
                sum += mk;
            }
            n += 4;
        }
#endif
#if ARCH_AARCH64 && defined(__GNUC__)
        /* Eight samples at a time (NEON, any aarch64): every fourth sample
         * taken out by de-interleaving loads, then the scalar code's
         * operations in its order, which the compiler fuses as it fuses the
         * scalar ones (checked against the C path): the same codes, to the
         * bit. */
        for (; x + 32 <= in->width; x += 32) {
            const int c = x >> 1;
            const int16x8_t shr = vdupq_n_s16(-sh);
            const uint16x8_t yv = vshlq_u16(vld4q_u16(l + x).val[0], shr);
            uint16x8_t uv, vv;
            if (semi) {
                const uint16x8x4_t q = vld4q_u16(u + 2 * c);
                uv = vshlq_u16(q.val[0], shr);
                vv = vshlq_u16(q.val[1], shr);
            } else {
                uv = vld2q_u16(u + c).val[0];
                vv = vld2q_u16(v + c).val[0];
            }
            int32x4_t mi[2];
            for (int h = 0; h < 2; h++) {
                const uint16x4_t yh = h ? vget_high_u16(yv) : vget_low_u16(yv);
                const uint16x4_t uh = h ? vget_high_u16(uv) : vget_low_u16(uv);
                const uint16x4_t vh = h ? vget_high_u16(vv) : vget_low_u16(vv);
                const float32x4_t c512 = vdupq_n_f32(512 / 896.0f), d896 = vdupq_n_f32(896.0f);
                const float32x4_t Y = vdivq_f32(vcvtq_f32_s32(vsubq_s32(vreinterpretq_s32_u32(vmovl_u16(yh)), vdupq_n_s32(64))),
                                                vdupq_n_f32(876.0f));
                const float32x4_t cb = vsubq_f32(vdivq_f32(vcvtq_f32_u32(vmovl_u16(uh)), d896), c512);
                const float32x4_t cr = vsubq_f32(vdivq_f32(vcvtq_f32_u32(vmovl_u16(vh)), d896), c512);
                const float32x4_t r = vaddq_f32(Y, vmulq_n_f32(cr, 1.4746f));
                const float32x4_t g = vsubq_f32(vsubq_f32(Y, vmulq_n_f32(cb, 0.164553f)), vmulq_n_f32(cr, 0.571353f));
                const float32x4_t b = vaddq_f32(Y, vmulq_n_f32(cb, 1.8814f));
                /* vmaxq differs from FFMAX only on NaN (none here) and on the
                 * sign of a zero, which the code below does not keep. */
                const float32x4_t mx = vmaxq_f32(vmaxq_f32(r, g), b);
                const int32x4_t m = vcvtq_s32_f32(vaddq_f32(vmulq_n_f32(mx, 1023), vdupq_n_f32(0.5f)));
                mi[h] = vminq_s32(vmaxq_s32(m, vdupq_n_s32(0)), vdupq_n_s32(1023));
            }
            int32_t m[8];
            vst1q_s32(m, mi[0]);
            vst1q_s32(m + 4, mi[1]);
            for (int k = 0; k < 8; k++) {
                hist[m[k]]++;
                sum += m[k];
            }
            n += 8;
        }
#endif
        for (; x < in->width; x += 4) {
            const int c = x >> 1;
            const float Y = ((l[x] >> sh) - 64) / 876.0f;
            const float cb = ((semi ? u[2 * c] : u[c]) >> sh) / 896.0f - 512 / 896.0f;
            const float cr = ((semi ? u[2 * c + 1] : v[c]) >> sh) / 896.0f - 512 / 896.0f;
            const float r = Y + 1.4746f * cr, g = Y - 0.164553f * cb - 0.571353f * cr, b = Y + 1.8814f * cb;
            const int m = av_clip((int)(FFMAX(FFMAX(r, g), b) * 1023 + 0.5f), 0, 1023);
            hist[m]++;
            sum += m;
            n++;
        }
    }
    s->msum[jobnr] = sum;
    s->mn[jobnr] = n;
    return 0;
}

/* The 99.9th percentile of the strongest channel, and the average, as PQ
 * codes. In slices: alone, it held up every frame on one core. */
static void measure(AVFilterContext *ctx, const AVFrame *in, double *peak_code, double *avg_code)
{
    TonemapProtoFlixContext *s = ctx->priv;
    const int jobs = FFMIN3(MEASURE_JOBS, (in->height + 3) / 4, ff_filter_get_nb_threads(ctx));
    unsigned hist[1024] = { 0 };
    uint64_t sum = 0;
    unsigned n = 0;
    ff_filter_execute(ctx, measure_slice, (void *)in, NULL, jobs);
    for (int j = 0; j < jobs; j++) {
        for (int i = 0; i < 1024; i++)
            hist[i] += s->mhist[j][i];
        sum += s->msum[j];
        n += s->mn[j];
    }
    *avg_code = n ? sum / (1023.0 * n) : 0;
    *peak_code = 0;
    for (unsigned i = 1023, above = 0; n && i > 0; i--) {
        above += hist[i];
        if (above * 1000ull > n) {
            *peak_code = i / 1023.0;
            break;
        }
    }
}

/* The frame RPU (vf_tonemap_protoflix_dovi.h), and its source peak in nits. */
static int dovi_map(DoviMap *d, const AVDOVIMetadata *md, double *peak)
{
    double code;
    int ret = tonemap_protoflix_dovi_map(d, md, &code);
    if (ret >= 0)
        *peak = pq_to_linear(code) * 100;
    return ret;
}

static int filter_frame(AVFilterLink *link, AVFrame *in)
{
    AVFilterContext *ctx = link->dst;
    TonemapProtoFlixContext *s = ctx->priv;
    AVFilterLink *outlink = ctx->outputs[0];
    ThreadData td;
    AVFrame *out;
    double peak = s->peak;
    int ret;

    const AVFrameSideData *dv = av_frame_get_side_data(in, AV_FRAME_DATA_DOVI_METADATA);
    double dovi_peak = 0;
    s->is_hlg = s->trc == TRC_HLG || (s->trc == TRC_AUTO && in->color_trc == AVCOL_TRC_ARIB_STD_B67);
    /* Profile 5 only (tonemap_protoflix_is_dovi5); profile 8's BT.2020 base is HDR10. */
    s->is_dovi = !s->is_hlg && dv && (s->trc == TRC_DOVI || (s->trc == TRC_AUTO && tonemap_protoflix_is_dovi5(in)));
    if (s->trc == TRC_DOVI && !dv) {
        av_log(ctx, AV_LOG_ERROR, "trc=dovi on a frame without Dolby Vision metadata\n");
        av_frame_free(&in);
        return AVERROR_INVALIDDATA;
    }
    if (s->is_dovi && (ret = dovi_map(&s->dovi, (const AVDOVIMetadata *)dv->data, &dovi_peak)) < 0) {
        av_log(ctx, AV_LOG_ERROR, "unreadable Dolby Vision mapping\n");
        av_frame_free(&in);
        return ret;
    }
    if (!peak && s->is_dovi) {
        /* The RPU's source display. */
        peak = dovi_peak;
    } else if (!peak && s->is_hlg) {
        /* HLG states no mastering display: its reference display's peak. */
        peak = HLG_PEAK;
    } else if (!peak) {
        /* The frame's mastering data or light level, as FFmpeg's tonemap reads
         * them, in units of 100 nits; 10 (1000 nits) when it says nothing. */
        peak = ff_determine_signal_peak(in) * 100;
    }
    if (s->dynamic && s->is_dovi) {
        /* The RPU states each frame's own peak (level 1): smoothed as below. */
        const AVDOVIDmData *l1 = av_dovi_find_level((const AVDOVIMetadata *)dv->data, 1);
        const double top = s->peak ? s->peak : dovi_peak;
        if (l1) {
            const double lp = log2(FFMAX(pq_to_linear(l1->l1.max_pq / 4095.0) * 100, 1));
            const double avg = l1->l1.avg_pq / 4095.0;
            if (!s->dyn_started || fabs(avg - s->dyn_avg) > DYN_CUT) {
                s->dyn_log = lp;
                s->dyn_avg = avg;
                s->dyn_started = 1;
            } else {
                s->dyn_log += (lp - s->dyn_log) / DYN_DECAY;
                s->dyn_avg += (avg - s->dyn_avg) / DYN_DECAY;
            }
            peak = av_clipd(exp2(s->dyn_log), FFMIN(s->min_peak, top), top);
        }
    } else if (s->dynamic && !s->is_hlg) {
        /* Under the stated peak: the option, else the film's own, else PQ's. */
        const double top = s->peak ? s->peak : stated_peak(in) ? stated_peak(in) : 10000;
        double code, avg;
        measure(ctx, in, &code, &avg);
        const double lp = log2(FFMAX(pq_to_linear(code) * 100, 1));
        if (!s->dyn_started || fabs(avg - s->dyn_avg) > DYN_CUT) {
            s->dyn_log = lp;
            s->dyn_avg = avg;
            s->dyn_started = 1;
        } else {
            s->dyn_log += (lp - s->dyn_log) / DYN_DECAY;
            s->dyn_avg += (avg - s->dyn_avg) / DYN_DECAY;
        }
        peak = av_clipd(exp2(s->dyn_log), FFMIN(s->min_peak, top), top);
    }
    peak = av_clipd(peak, 100, 10000);
    {
        /* HLG reads its own tables, in units of 100 nits. */
        const double unit = s->is_hlg ? 100 : s->unit;
        if (peak != s->built_for || unit != s->built_unit) {
            s->white = hable(peak / unit);
            for (int l = 0; l < 4; l++)
                s->hk[HK_W][l] = s->white;
            s->built_for = peak;
            s->built_unit = unit;
        }
        /* The EETF's table, again when the peak has moved by 0.2 % or more:
         * 8193 entries of a few powers each, cheap against a frame. */
        if (s->curve && !s->is_hlg && !s->is_dovi &&
            (!s->gain_for || fabs(peak - s->gain_for) > 0.002 * s->gain_for))
            build_bt2390(s, peak);
    }

    out = ff_get_video_buffer(outlink, outlink->w, outlink->h);
    if (!out) {
        av_frame_free(&in);
        return AVERROR(ENOMEM);
    }
    if ((ret = av_frame_copy_props(out, in)) < 0) {
        av_frame_free(&in);
        av_frame_free(&out);
        return ret;
    }
    out->color_trc       = AVCOL_TRC_BT709;
    out->color_primaries = AVCOL_PRI_BT709;
    out->colorspace      = AVCOL_SPC_BT709;
    out->color_range     = AVCOL_RANGE_MPEG;
    av_frame_remove_side_data(out, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
    av_frame_remove_side_data(out, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);
    if (s->dynamic) {
        /* The white used, for diagnostics (metadata=print shows it). */
        char v[16];
        snprintf(v, sizeof(v), "%.0f", peak);
        av_dict_set(&out->metadata, "lavfi.tonemap_protoflix.peak", v, 0);
    }

    td.in = in;
    td.out = out;
    /* Six slices a thread, handed out as threads come free: on a processor
     * with big and little cores (the Pixel 6: Cortex-X1, A76, A55), one
     * slice a thread made every frame wait on the slowest core's. */
    ff_filter_execute(ctx, tonemap_slice, &td, NULL,
                      FFMIN((in->height + 1) / 2, 6 * ff_filter_get_nb_threads(ctx)));
    av_frame_free(&in);
    return ff_filter_frame(outlink, out);
}

#define OFFSET(x) offsetof(TonemapProtoFlixContext, x)
#define FLAGS AV_OPT_FLAG_VIDEO_PARAM | AV_OPT_FLAG_FILTERING_PARAM

static const AVOption tonemap_protoflix_options[] = {
    { "peak", "the film's peak in nits (0: from the frame)", OFFSET(peak), AV_OPT_TYPE_DOUBLE, {.dbl = 0}, 0, 10000, FLAGS },
    { "simd", "use the processor's vector extensions (0: generic code, for comparisons)", OFFSET(simd), AV_OPT_TYPE_BOOL, {.i64 = 1}, 0, 1, FLAGS },
    { "avx512", "use AVX-512 where the processor has it (0: AVX2 at most, for comparisons)", OFFSET(use_avx512), AV_OPT_TYPE_BOOL, {.i64 = 1}, 0, 1, FLAGS },
    { "gather", "table lookups by hardware gathers (x86; -1: auto)", OFFSET(gather), AV_OPT_TYPE_INT, {.i64 = -1}, -1, 1, FLAGS },
    { "dynamic", "white at each scene's measured peak, not the film's (PQ)", OFFSET(dynamic), AV_OPT_TYPE_BOOL, {.i64 = 0}, 0, 1, FLAGS },
    { "dither", "blue noise instead of rounding to 8 bits, against banding", OFFSET(dither), AV_OPT_TYPE_BOOL, {.i64 = 0}, 0, 1, FLAGS },
    { "curve", "the tone curve (PQ): hable, or ITU-R BT.2390's EETF", OFFSET(curve), AV_OPT_TYPE_INT, {.i64 = 0}, 0, 1, FLAGS, .unit = "curve" },
        { "hable",  "Hable's filmic curve", 0, AV_OPT_TYPE_CONST, {.i64 = 0}, 0, 0, FLAGS, .unit = "curve" },
        { "bt2390", "ITU-R BT.2390's EETF, in PQ", 0, AV_OPT_TYPE_CONST, {.i64 = 1}, 0, 0, FLAGS, .unit = "curve" },
    { "chroma", "chroma interpolated at the input and sited left at the output (0: repeated and boxed, as before)", OFFSET(chroma), AV_OPT_TYPE_BOOL, {.i64 = 1}, 0, 1, FLAGS },
    { "min_peak", "the lowest scene peak, in nits", OFFSET(min_peak), AV_OPT_TYPE_DOUBLE, {.dbl = 225}, 100, 10000, FLAGS },
    { "trc", "the input's transfer (auto: each frame's)", OFFSET(trc), AV_OPT_TYPE_INT, {.i64 = TRC_AUTO}, TRC_AUTO, TRC_DOVI, FLAGS, .unit = "trc" },
        { "auto", "each frame's: HLG when it says so, else PQ", 0, AV_OPT_TYPE_CONST, {.i64 = TRC_AUTO}, 0, 0, FLAGS, .unit = "trc" },
        { "pq",   "SMPTE ST 2084 (HDR10)",                      0, AV_OPT_TYPE_CONST, {.i64 = TRC_PQ},   0, 0, FLAGS, .unit = "trc" },
        { "hlg",  "ARIB STD-B67 (HLG)",                         0, AV_OPT_TYPE_CONST, {.i64 = TRC_HLG},  0, 0, FLAGS, .unit = "trc" },
        { "dovi", "Dolby Vision profile 5, reshaped by its RPU", 0, AV_OPT_TYPE_CONST, {.i64 = TRC_DOVI}, 0, 0, FLAGS, .unit = "trc" },
    { NULL }
};

AVFILTER_DEFINE_CLASS(tonemap_protoflix);

static const AVFilterPad tonemap_protoflix_inputs[] = {
    {
        .name         = "default",
        .type         = AVMEDIA_TYPE_VIDEO,
        .filter_frame = filter_frame,
    },
};

const FFFilter ff_vf_tonemap_protoflix = {
    .p.name        = "tonemap_protoflix",
    .p.description = NULL_IF_CONFIG_SMALL("HDR10, HLG or Dolby Vision 5 to SDR in one pass, ProtoFlix's curve."),
    .p.priv_class  = &tonemap_protoflix_class,
    .p.flags       = AVFILTER_FLAG_SLICE_THREADS,
    .init          = init,
    .uninit        = uninit,
    .priv_size     = sizeof(TonemapProtoFlixContext),
    FILTER_INPUTS(tonemap_protoflix_inputs),
    FILTER_OUTPUTS(ff_video_default_filterpad),
    FILTER_QUERY_FUNC2(query_formats),
};
