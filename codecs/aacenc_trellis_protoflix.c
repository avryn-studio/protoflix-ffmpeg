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

/* The forward pass with the costs alone (2026-12-12): fwd_row below on x86,
 * nmr_trellis_fwd_neon on aarch64 (patch 0106). Only one path is ever walked
 * back, so the best predecessor of every candidate need not be kept: more than
 * half of the loop above. Without it the order of the minimum no longer
 * matters, and the loop can go over the predecessors op themselves: dpp[op]
 * spread over the vectors, plus the edge costs of sixteen candidates in a row,
 * which are contiguous once the costs of one phase of the step are put side by
 * side (edges out of reach are +inf, and never win). A real trellis is small,
 * 14 candidates a band: 14 turns, where the loop over k took 27, half of them
 * in its border. */
#define ROW_STEPS 8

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
TRELLIS(nmr_trellis_step_avx2, vf8, vi8, 8, 0, 1, 2, 3, 4, 5, 6, 7)
#ifdef __clang__
#pragma clang attribute pop
#else
#pragma GCC pop_options
#endif

/* The cheapest predecessor of nv vectors of candidates, side by side. */
static av_always_inline void row_block(vf4 *best, const float *dpp, const float *e,
                                       int op0, int op1, const int nv)
{
    typedef float VFU __attribute__((vector_size(16), aligned(4), may_alias));
    vf4 b0 = FLT_MAX - (vf4){ 0 }, b1 = b0, b2 = b0, b3 = b0;

    for (int op = op0; op <= op1; op++) {
        const vf4 d = dpp[op] - (vf4){ 0 };
        const float *p = e - op;
        b0 = _mm_min_ps(*(const VFU *)p + d, b0);
        if (nv > 1) b1 = _mm_min_ps(*(const VFU *)(p +  4) + d, b1);
        if (nv > 2) b2 = _mm_min_ps(*(const VFU *)(p +  8) + d, b2);
        if (nv > 3) b3 = _mm_min_ps(*(const VFU *)(p + 12) + d, b3);
    }
    best[0] = b0;
    if (nv > 1) best[1] = b1;
    if (nv > 2) best[2] = b2;
    if (nv > 3) best[3] = b3;
}

/* The loop over the predecessors, in vectors of four: only those that hold a
 * candidate are computed (one to four). Vectors of eight are 3 to 11 % slower
 * on the N100, whose cores split them in two, and up to 8 % faster on a Ryzen.
 * The cost kept for a candidate nothing reaches is FLT_MAX plus its node cost,
 * not FLT_MAX: neither is ever below FLT_MAX, so neither ever wins.
 * Every row of costs is kept, and every row of minimums. At the end the path
 * alone looks for its predecessors, from the first: the first op whose sum is
 * the minimum (the same addition, so the same bits) is the first of equals, as
 * in the loops above. bp is written on that path only, the only place where
 * nmr_solve reads it. Same paths as nmr_trellis_fwd_vec4 on 200 000 random
 * trellises, ties and unreachable candidates included. */
static av_always_inline int fwd_row(uint8_t *bp, const float *nd, const int *nb,
                                    const int *blo, const int *bnc, int step,
                                    const int *act, int nact, float lam,
                                    const float *lamsf, int mdiff)
{
    typedef float   VFU __attribute__((vector_size(16), aligned(4), may_alias));
    typedef int32_t VIU __attribute__((vector_size(16), aligned(4), may_alias));
    enum { NE = 2 * SCALE_MAX_DIFF + 1 + 2 * 16 };
    DECLARE_ALIGNED(16, float, rows)[128][NMR_NCAND];
    DECLARE_ALIGNED(16, float, mins)[128][NMR_NCAND];
    float edges[ROW_STEPS][NE];
    const vf4 lamv = lam - (vf4){ 0 }, inf = INFINITY - (vf4){ 0 };
    const int shift = ff_ctz(step), last = 2 * mdiff;
    int b = act[0], n_prev = bnc[b], beo = 0;
    unsigned have = 0;
    float bec = FLT_MAX, *dpp = rows[0];

    for (int o = 0; o < n_prev; o += 4)
        *(vf4 *)(dpp + o) = *(const VFU *)(nd + b * NMR_NCAND + o) +
            lamv * __builtin_convertvector(*(const VIU *)(nb + b * NMR_NCAND + o), vf4);

    for (int k = 1; k < nact; k++) {
        const int pb = b, n_cur = bnc[b = act[k]];
        const int base = blo[b] - blo[pb];
        const int dlo = (mdiff - base) >> shift, dhi = (mdiff + base) >> shift;
        const int phase = (base + mdiff) & (step - 1);
        const float *e0 = edges[phase] + 16 + dhi;
        float *dp = rows[k];
        if (!(have >> phase & 1)) {
            float *e = edges[phase];
            int n = 16;
            if (step == 1) {
                memcpy(e + n, lamsf, (last + 1) * sizeof(*e));
                n += last + 1;
            } else {
                for (int i = phase; i <= last; i += step)
                    e[n++] = lamsf[i];
            }
            for (int i = 0; i < 16; i += 4)
                *(VFU *)(e + i) = *(VFU *)(e + n + i) = inf;
            have |= 1u << phase;
        }
        for (int o0 = 0; o0 < n_cur; o0 += 16) {
            const int nv = FFMIN((n_cur - o0 + 3) >> 2, 4);
            /* the op that some candidate of the block can reach */
            const int op0 = FFMAX(o0 - dlo, 0);
            const int op1 = FFMIN(o0 + 4 * nv - 1 + dhi, n_prev - 1);
            vf4 best[4];
            switch (nv) {
            case 1:  row_block(best, dpp, e0 + o0, op0, op1, 1); break;
            case 2:  row_block(best, dpp, e0 + o0, op0, op1, 2); break;
            case 3:  row_block(best, dpp, e0 + o0, op0, op1, 3); break;
            default: row_block(best, dpp, e0 + o0, op0, op1, 4); break;
            }
            for (int j = 0; j < nv; j++) {
                const int o = o0 + j * 4;
                *(vf4 *)(mins[k] + o) = best[j];
                *(vf4 *)(dp + o) = best[j] + (*(const VFU *)(nd + b * NMR_NCAND + o) +
                    lamv * __builtin_convertvector(*(const VIU *)(nb + b * NMR_NCAND + o), vf4));
            }
        }
        dpp = dp;
        n_prev = n_cur;
    }

    for (int o = 0; o < n_prev; o++)
        if (dpp[o] < bec) { bec = dpp[o]; beo = o; }
    for (int k = nact - 1, o = beo; k > 0; k--) {
        const int pb = act[k - 1], base = blo[act[k]] - blo[pb];
        const int dlo = (mdiff - base) >> shift, dhi = (mdiff + base) >> shift;
        const int op0 = FFMAX(o - dlo, 0), op1 = FFMIN(o + dhi, bnc[pb] - 1);
        const float *prev = rows[k - 1];
        const float *e = edges[(base + mdiff) & (step - 1)] + 16 + dhi + o - 3;
        const __m128 min = _mm_load1_ps(&mins[k][o]);
        int best = 0;
        if (mins[k][o] < FLT_MAX) {
            for (int op = op0; op <= op1; op += 4) {
                const __m128 r = _mm_loadu_ps(e - op);
                const __m128 c = _mm_add_ps(_mm_loadu_ps(prev + op), _mm_shuffle_ps(r, r, 0x1b));
                const int eq = _mm_movemask_ps(_mm_cmpeq_ps(c, min));
                /* a lane past op1 may be equal too, but only after a real one */
                if (eq) {
                    best = op + ff_ctz(eq);
                    break;
                }
            }
        }
        o = bp[k * NMR_NCAND + o] = best;
    }
    return beo;
}

#define FWDROW(NAME)                                                             \
static int NAME(uint8_t *bp, const float *nd, const int *nb,                     \
                const int *blo, const int *bnc, int step,                        \
                const int *act, int nact, float lam,                             \
                const float *lamsf, int mdiff)                                   \
{                                                                                \
    if (step > ROW_STEPS || (step & (step - 1)) || mdiff > SCALE_MAX_DIFF)       \
        return nmr_trellis_fwd_vec4(bp, nd, nb, blo, bnc, step, act, nact, lam, lamsf, mdiff); \
    return fwd_row(bp, nd, nb, blo, bnc, step, act, nact, lam, lamsf, mdiff);    \
}
FWDROW(nmr_trellis_fwd_sse)
/* The same code; the compiler has the three-operand forms and the broadcast. */
__attribute__((target("avx2"))) FWDROW(nmr_trellis_fwd_avx2)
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
        s->nmr_trellis_fwd  = nmr_trellis_fwd_avx2;
    } else if (av_get_cpu_flags() & AV_CPU_FLAG_SSE2)
        s->nmr_trellis_fwd  = nmr_trellis_fwd_sse;
#endif
}
