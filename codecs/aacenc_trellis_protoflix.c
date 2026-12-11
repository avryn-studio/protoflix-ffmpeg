/*
 * The AAC encoder's nmr trellis step, several candidates at a time, for
 * ProtoFlix (engine/ffmpeg/README.md, 2026-11-29).
 *
 * nmr_trellis_step_c (aacencdsp.c) takes, for each candidate o of a band,
 * the cheapest candidate op of the band before: dpp[op] plus the edge cost
 * lamsf[edge - op*step]. That index is base + mdiff + (o - op)*step: it
 * depends only on k = o - op. So for each k the edge cost is one number for
 * every o, and o goes in vectors: eight lanes in AVX2, four in SSE2.
 * k runs from the largest to the smallest, which is op from the smallest,
 * and a candidate wins only when strictly cheaper: the first of equals wins,
 * as in the C. Outside dpp, a copy padded with +inf, which never wins. The
 * same additions on the same operands: the same result to the bit, on 3
 * million random cases, equal costs included. 1.4 times faster than the C
 * in SSE2, 3.6 in AVX2, and the nmr coder's search a fifth of the time
 * shorter.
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

#include <float.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "config.h"

#include "libavutil/attributes.h"
#include "libavutil/intmath.h"
#include "libavutil/cpu.h"
#include "aacencdsp.h"
#include "aacenc.h"

#if (ARCH_X86 || ARCH_AARCH64) && defined(__GNUC__)

#if ARCH_X86
#include <immintrin.h>
#else
#include <arm_neon.h>
#endif

/* floor(a / b), b > 0: FFUDIV's value. */
#define FLOORDIV(a, b) ((a) >= 0 ? (a) / (b) : -((-(a) + (b) - 1) / (b)))

#define TRELLIS(NAME, VF, VI, N, ...)                                            \
static void NAME(float *dp, uint8_t *bp, const float *dpp,                       \
                 const float *node, const float *lamsf,                          \
                 int n_cur, int n_prev, int base, int step, int mdiff)           \
{                                                                                \
    const int dlo = FLOORDIV(mdiff - base, step);                                \
    const int dhi = FLOORDIV(mdiff + base, step);                                \
    const VI lane = { __VA_ARGS__ };                                             \
    float pad[NMR_NCAND + 2 * (N)];                                              \
                                                                                 \
    for (int i = 0; i < (N); i++)                                                \
        pad[i] = INFINITY;                                                       \
    memcpy(pad + (N), dpp, n_prev * sizeof(float));                              \
    for (int i = (N) + n_prev; i < n_prev + 2 * (N); i++)                        \
        pad[i] = INFINITY;                                                       \
    for (int o0 = 0; o0 < n_cur; o0 += (N)) {                                    \
        VF bestc;                                                                \
        VI best;                                                                 \
        const VI ov = lane + o0;                                                 \
        /* k for which some lane's o - k is within dpp, and the window */        \
        const int khi = o0 + (N) - 1 < dlo ? o0 + (N) - 1 : dlo;                 \
        const int klo = o0 - n_prev + 1 > -dhi ? o0 - n_prev + 1 : -dhi;         \
                                                                                 \
        for (int j = 0; j < (N); j++) {                                          \
            bestc[j] = FLT_MAX;                                                  \
            best[j] = -1;                                                        \
        }                                                                        \
        for (int k = khi; k >= klo; k--) {                                       \
            VF d, c;                                                             \
            VI m;                                                                \
            memcpy(&d, pad + (N) + o0 - k, sizeof(d));                           \
            c = d + lamsf[base + mdiff + k * step];                              \
            m = c < bestc;                                                       \
            bestc = (VF)(((VI)c & m) | ((VI)bestc & ~m));                        \
            best = ((ov - k) & m) | (best & ~m);                                 \
        }                                                                        \
        for (int j = 0; j < (N) && o0 + j < n_cur; j++) {                        \
            bp[o0 + j] = best[j] < 0 ? 0 : best[j];                              \
            dp[o0 + j] = best[j] < 0 ? FLT_MAX : node[o0 + j] + bestc[j];        \
        }                                                                        \
    }                                                                            \
}

/* nmr_solve's whole forward pass (2026-11-29, 0025): the anchor band, then
 * every step above, at one lambda. The steps' own copies go away: dp and dpp
 * are two buffers that swap, each kept with its +inf border, so the padded
 * copy of dpp is no longer made at each band. The node costs are computed
 * in vectors, nd + lam * nb, the same two operations as in nmr_solve. The
 * winning k is kept instead of o - k (one addition per k instead of three),
 * and a candidate is reached exactly when its cost went below FLT_MAX, which
 * gives the -1 of the step without carrying it. The results are written a
 * whole vector at a time: the rows hold NMR_NCAND, a multiple of 8, so a
 * vector that starts below n_cur stays inside them; the lanes from n_cur on
 * are never read (the border is put back over them). Then the cheapest last
 * candidate, the first of equals, as nmr_solve's backtrack takes it. */
#define FWD(NAME, VF, VI, VB, N, MIN, ...)                                       \
static int NAME(uint8_t *bp, const float *nd, const int *nb,                     \
                const int *blo, const int *bnc, int step,                        \
                const int *act, int nact, float lam,                             \
                const float *lamsf, int mdiff)                                   \
{                                                                                \
    typedef float   VFU __attribute__((vector_size(sizeof(VF)), aligned(4), may_alias)); \
    typedef int32_t VIU __attribute__((vector_size(sizeof(VI)), aligned(4), may_alias)); \
    typedef uint8_t VBU __attribute__((vector_size(N), aligned(1), may_alias));  \
    float bufa[NMR_NCAND + 2 * (N)], bufb[NMR_NCAND + 2 * (N)];                  \
    float *dpp = bufa + (N), *dp = bufb + (N);                                   \
    const VI lane = { __VA_ARGS__ };                                             \
    const VF lamv = lam - (VF){ 0 };                                             \
    const VF fmax = FLT_MAX - (VF){ 0 };                                         \
    const int shift = (step & (step - 1)) ? -1 : ff_ctz(step);                   \
    int b = act[0], n_prev = bnc[b], beo = 0;                                    \
    float bec = FLT_MAX;                                                         \
                                                                                 \
    for (int i = 0; i < (N); i++)                                                \
        bufa[i] = bufb[i] = INFINITY;                                            \
    for (int o0 = 0; o0 < n_prev; o0 += (N))                                     \
        *(VFU *)(dpp + o0) = *(const VFU *)(nd + b * NMR_NCAND + o0) +           \
            lamv * __builtin_convertvector(*(const VIU *)(nb + b * NMR_NCAND + o0), VF); \
    for (int i = n_prev; i < n_prev + (N); i++)                                  \
        dpp[i] = INFINITY;                                                       \
                                                                                 \
    for (int k = 1; k < nact; k++) {                                             \
        const int pb = b, n_cur = bnc[b = act[k]];                               \
        const int base = blo[b] - blo[pb];                                       \
        /* FLOORDIV, by a shift for the steps nmr_solve uses (1 and 8) */        \
        const int dlo = shift >= 0 ? (mdiff - base) >> shift : FLOORDIV(mdiff - base, step); \
        const int dhi = shift >= 0 ? (mdiff + base) >> shift : FLOORDIV(mdiff + base, step); \
        const float *edge = lamsf + base + mdiff;                                \
        float *tmp;                                                              \
        for (int o0 = 0; o0 < n_cur; o0 += (N)) {                                \
            /* k = o - op <= o: no k above the last real lane of the vector */   \
            const int omax = (o0 + (N) < n_cur ? o0 + (N) : n_cur) - 1;          \
            const int khi = omax < dlo ? omax : dlo;                             \
            const int klo = o0 - n_prev + 1 > -dhi ? o0 - n_prev + 1 : -dhi;     \
            VF bestc = fmax, node;                                               \
            VI bestk = { 0 }, kv = khi - (VI){ 0 }, found, op;                   \
            for (int kk = khi; kk >= klo; kk--) {                                \
                const VF c = *(const VFU *)(dpp + o0 - kk) + edge[kk * step];    \
                const VI m = c < bestc;                                          \
                /* min(c, bestc) is c when c < bestc: the blend, off the chain */ \
                bestc = MIN(c, bestc);                                           \
                bestk = (kv & m) | (bestk & ~m);                                 \
                kv -= 1;                                                         \
            }                                                                    \
            node  = *(const VFU *)(nd + b * NMR_NCAND + o0) +                    \
                    lamv * __builtin_convertvector(*(const VIU *)(nb + b * NMR_NCAND + o0), VF); \
            found = bestc < fmax;                                                \
            op    = (lane + o0 - bestk) & found;                                 \
            *(VIU *)(dp + o0) = ((VI)(node + bestc) & found) | ((VI)fmax & ~found); \
            *(VBU *)(bp + k * NMR_NCAND + o0) = __builtin_convertvector(op, VB); \
        }                                                                        \
        for (int i = n_cur; i < n_cur + (N); i++)                                \
            dp[i] = INFINITY;                                                    \
        tmp = dpp; dpp = dp; dp = tmp;                                           \
        n_prev = n_cur;                                                          \
    }                                                                            \
                                                                                 \
    for (int o = 0; o < n_prev; o++)                                             \
        if (dpp[o] < bec) { bec = dpp[o]; beo = o; }                             \
    return beo;                                                                  \
}

typedef float vf4 __attribute__((vector_size(16)));
typedef int32_t vi4 __attribute__((vector_size(16)));
typedef uint8_t vb4 __attribute__((vector_size(4)));
#if ARCH_X86
#define MIN4 _mm_min_ps
#else
/* aarch64 (2026-11-29): fminnm. It is not _mm_min_ps to the bit, and it need
 * not be: bestc only goes into comparisons and into dp, never out of the
 * function, and the winner is chosen by the mask m (strict <, the first of
 * equals), not by the min. The two differ in two cases only. A NaN: fminnm
 * gives the number, _mm_min_ps its second operand; bestc starts at FLT_MAX
 * and is never NaN in either, so a NaN c gives bestc in both. Equal operands:
 * the same bits, except +0 against -0, and a zero of either sign compares and
 * adds the same (node + bestc, then dpp + edge with an edge >= +0). The +inf
 * border loses to everything in both. A comparison and a blend (fcmgt, bsl),
 * the x86 min to the bit, puts two instructions on the chain: the forward
 * pass 2.5 times slower on the X1 of the Pixel 6, twice on its A76, and 30 s
 * of 5.1 at 640 kb/s 13 % longer on one thread. Same output either way
 * (136 files of 136, and 300 000 random trellises, ties included). */
static av_always_inline vf4 min_vec4(vf4 a, vf4 b)
{
    return (vf4)vminnmq_f32((float32x4_t)a, (float32x4_t)b);
}
#define MIN4 min_vec4
#endif
TRELLIS(nmr_trellis_step_vec4, vf4, vi4, 4, 0, 1, 2, 3)
FWD(nmr_trellis_fwd_vec4, vf4, vi4, vb4, 4, MIN4, 0, 1, 2, 3)

#if ARCH_X86

/* clang ignores GCC's target pragma: its own form gives the same functions. */
#ifdef __clang__
#pragma clang attribute push (__attribute__((target("avx2"))), apply_to = function)
#else
#pragma GCC push_options
#pragma GCC target("avx2")
#endif
typedef float vf8 __attribute__((vector_size(32)));
typedef int32_t vi8 __attribute__((vector_size(32)));
typedef uint8_t vb8 __attribute__((vector_size(8)));
TRELLIS(nmr_trellis_step_avx2, vf8, vi8, 8, 0, 1, 2, 3, 4, 5, 6, 7)
FWD(nmr_trellis_fwd_avx2, vf8, vi8, vb8, 8, _mm256_min_ps, 0, 1, 2, 3, 4, 5, 6, 7)
#ifdef __clang__
#pragma clang attribute pop
#else
#pragma GCC pop_options
#endif

#include <cpuid.h>

/* An Intel processor made only of small cores (Atom: the N100's Gracemont,
 * 2026-12-11): there the four-lane forward pass is faster than the eight-lane
 * one, and the eight-lane one stays faster everywhere else. Gracemont does
 * AVX2 in two halves of 128 bits, and the loop over k is one chain of min and
 * blend. On the N100, 30 s of 5.1 at 640 kb/s on one thread: 1.36 s instead
 * of 1.46 (Heart), 1.30 instead of 1.42 (Interstellar); stereo at 192 kb/s
 * 5 to 6 % shorter. Same framemd5: each lane does the same operations in the
 * same order either way. On Zen the eight lanes stay (3.6 times the C,
 * against 1.4 for four). CPUID: leaf 0x1A gives the type of the core that
 * runs it (0x20, Atom), and leaf 7 says whether the chip mixes core types
 * (EDX bit 15): a hybrid chip keeps the eight lanes, since a thread moves
 * between its big and small cores. */
static int intel_small_cores_only(void)
{
    unsigned a, b, c, d;

    if (!__get_cpuid(0, &a, &b, &c, &d) || a < 0x1A ||
        b != 0x756e6547 || d != 0x49656e69 || c != 0x6c65746e) /* GenuineIntel */
        return 0;
    __cpuid_count(7, 0, a, b, c, d);
    if (d & (1u << 15))
        return 0;
    __cpuid_count(0x1A, 0, a, b, c, d);
    return (a >> 24) == 0x20;
}
#endif /* ARCH_X86 */

#endif

av_cold void ff_aacenc_dsp_init_protoflix(AACEncDSPContext *s)
{
#if (ARCH_X86 || ARCH_AARCH64) && defined(__GNUC__)
    /* aarch64: four lanes in NEON, always there (GCC's vectors) */
    s->nmr_trellis_step = nmr_trellis_step_vec4;
    s->nmr_trellis_fwd  = nmr_trellis_fwd_vec4;
#endif
#if ARCH_X86 && defined(__GNUC__)
    if (av_get_cpu_flags() & AV_CPU_FLAG_AVX2) {
        s->nmr_trellis_step = nmr_trellis_step_avx2;
        if (!intel_small_cores_only())
            s->nmr_trellis_fwd = nmr_trellis_fwd_avx2;
    }
#endif
}
