/*
 * The AAC encoder's band cost when only the cost is asked (the nmr coder's
 * band curves), for ProtoFlix (patch 0034, engine/ffmpeg/README.md,
 * 2026-11-30). The same result as quantize_and_encode_band_cost_template
 * (aaccoder.c) to the bit: the same operations on the same operands, in the
 * same order, without contraction (the build has none).
 *
 * Books 1 to 6, every architecture: the template's general loop also sums
 * the energy of the quantized values, one addition per coefficient on a
 * chain that nobody reads when energy is NULL, and tests pb and out at every
 * coefficient. Here only the cost: d = t - val * IQ (t = in, or |in| for the
 * unsigned books 3 and 4), rd = 0 + d0^2 + d1^2 (+ d2^2 + d3^2), then
 * cost += rd * lambda + bits, stopping at uplim.
 *
 * Unsigned pair books (7 to 11, escape included), x86: the cost-only path of
 * the template, pair after pair, in vectors: four coefficients (SSE4.1) or
 * eight (AVX2) at a time, |in|, the book's value times IQ, the escape's
 * sqrtf(a * sqrtf(a)) + rounding (sqrtps rounds as sqrtss), its bits from
 * av_log2 (the exponent of the exact float of c | 1), d * d,
 * rd = d0^2 + d1^2 (0 + d0^2 is d0^2), rd * lambda + bits. Only the sum and
 * its stop at uplim go pair by pair, in order, as in the C. The tables are
 * read with plain loads: the AVX2 gathers were slower on the N100.
 * (aarch64 has its own, cost_pairs_neon in aaccoder.c, patch 0031.)
 *
 * Every book's values are checked against ff_aac_codebook_vectors at init:
 * if one differed, the C would stay. Checked against the C on every band
 * cost of the test clips (tens of millions, x86 SSE4.1 and AVX2, aarch64).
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

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "config.h"

#include "libavutil/attributes.h"
#include "libavutil/cpu.h"
#include "aactab.h"
#include "aacenc.h"

ff_aac_cost_pairs_func ff_aac_cost_pairs_protoflix;
ff_aac_cost_small_func ff_aac_cost_small_protoflix;

/* Books 1 to 6: range, offset of the signed levels */
static const uint8_t small_range[7] = { 0, 3, 3, 3, 3, 9, 9 };
static const uint8_t small_off[7]   = { 0, 1, 1, 0, 0, 4, 4 };
static float   small_vals[7][9];      ///< the value of level q, at q + off
static int32_t small_bits[7][81];     ///< the bits of each code

static float cost_small_c(const float *in, const int *qcoefs, int size, int cb,
                          float IQ, float lambda, float uplim, int *bits)
{
    const int range = small_range[cb], off = small_off[cb];
    const int sgn = cb != 3 && cb != 4, dim = cb < 5 ? 4 : 2;
    const float *vals = small_vals[cb];
    const int32_t *sb = small_bits[cb];
    float cost = 0.0f;
    int resbits = 0;

    for (int i = 0; i < size; i += dim) {
        const int *q = qcoefs + i;
        int curidx = 0, curbits;
        float rd = 0.0f;
        for (int j = 0; j < dim; j++)
            curidx = curidx * range + q[j] + off;
        curbits = sb[curidx];
        for (int j = 0; j < dim; j++) {
            const float t  = sgn ? in[i + j] : fabsf(in[i + j]);
            const float di = t - vals[q[j] + off] * IQ;
            if (!sgn)
                curbits += q[j] != 0;
            rd += di * di;
        }
        cost    += rd * lambda + curbits;
        resbits += curbits;
        if (cost >= uplim)
            return uplim;
    }
    if (bits)
        *bits = resbits;
    return cost;
}

static av_cold int small_init(void)
{
    for (int cb = 1; cb <= 6; cb++) {
        const int range = small_range[cb], dim = cb < 5 ? 4 : 2;
        const float *vec = ff_aac_codebook_vectors[cb - 1];
        int n = 1;
        for (int j = 0; j < dim; j++)
            n *= range;
        /* the value of each level: the last coordinate of the vectors 0..range-1 */
        for (int l = 0; l < range; l++)
            small_vals[cb][l] = vec[l * dim + dim - 1];
        for (int idx = 0; idx < n; idx++) {
            int r = idx;
            small_bits[cb][idx] = ff_aac_spectral_bits[cb - 1][idx];
            /* every vector is, coordinate by coordinate, these values */
            for (int j = dim - 1; j >= 0; j--) {
                const int l = r % range;
                r /= range;
                if (memcmp(&vec[idx * dim + j], &small_vals[cb][l], sizeof(float)))
                    return 0;
            }
        }
    }
    return 1;
}

#if ARCH_X86 && defined(__GNUC__)
#include <immintrin.h>

/* range of each book, as aac_cb_range */
static const uint8_t pair_range[12] = { 0, 0, 0, 0, 0, 0, 0, 8, 8, 13, 13, 17 };
/* the book's value of a magnitude q < 16 (16, the escape, is replaced) */
static DECLARE_ALIGNED(32, float, pair_vals)[12][16];
/* the bits of each pair's code, as ints */
static int32_t pair_bits[12][17 * 17];
static const float *esc_pow43_tab;

#define TGT_SSE  __attribute__((target("sse4.1")))
#define TGT_AVX2 __attribute__((target("avx2")))

/* Two pairs: their four coefficients' d^2 and per pair the bits; then the
 * sum goes on, pair by pair. Returns 1 when cost reached uplim. */
static av_always_inline TGT_SSE
int two_pairs_sse(const float *in, const int *qc, int esc, int range, const float *vals,
                  const int32_t *sb, float Q, float IQ, float clipped, float rounding,
                  float lambda, float uplim, float *cost, int *resbits)
{
    const __m128i q  = _mm_loadu_si128((const __m128i *)qc);
    const __m128 t   = _mm_andnot_ps(_mm_set1_ps(-0.0f), _mm_loadu_ps(in));
    const __m128 viq = _mm_set1_ps(IQ);
    __m128 quantized = _mm_mul_ps(_mm_setr_ps(vals[qc[0] & 15], vals[qc[1] & 15],
                                              vals[qc[2] & 15], vals[qc[3] & 15]), viq);
    /* one bit per non-zero value (its sign) */
    __m128i n = _mm_sub_epi32(_mm_setzero_si128(),
                              _mm_andnot_si128(_mm_cmpeq_epi32(q, _mm_setzero_si128()),
                                               _mm_set1_epi32(-1)));
    __m128 di, d2, term;
    __m128i cbits;
    float tm[4];
    int32_t cbi[4];

    if (esc) {
        const __m128i isesc = _mm_cmpeq_epi32(q, _mm_set1_epi32(16));
        if (_mm_movemask_ps(_mm_castsi128_ps(isesc))) {
            const __m128 a  = _mm_mul_ps(t, _mm_set1_ps(Q));
            const __m128 qf = _mm_add_ps(_mm_sqrt_ps(_mm_mul_ps(a, _mm_sqrt_ps(a))),
                                         _mm_set1_ps(rounding));
            /* (int) then av_clip_uintp2(, 13) */
            const __m128i c = _mm_min_epi32(_mm_max_epi32(_mm_cvttps_epi32(qf), _mm_setzero_si128()),
                                            _mm_set1_epi32((1 << 13) - 1));
            int32_t ci[4];
            __m128 pw, clip, ev;
            __m128i lg, eb;
            _mm_storeu_si128((__m128i *)ci, c);
            pw = _mm_setr_ps(esc_pow43_tab[ci[0]], esc_pow43_tab[ci[1]],
                             esc_pow43_tab[ci[2]], esc_pow43_tab[ci[3]]);
            clip = _mm_cmpge_ps(t, _mm_set1_ps(clipped));
            /* av_log2(c) (of c | 1: av_log2(0) is 0), exact from the float */
            lg = _mm_sub_epi32(_mm_srli_epi32(_mm_castps_si128(
                     _mm_cvtepi32_ps(_mm_or_si128(c, _mm_set1_epi32(1)))), 23), _mm_set1_epi32(127));
            /* clipped: 21 bits; else av_log2(c)*2 - 4 + 1 */
            eb = _mm_blendv_epi8(_mm_sub_epi32(_mm_add_epi32(lg, lg), _mm_set1_epi32(3)),
                                 _mm_set1_epi32(21), _mm_castps_si128(clip));
            ev = _mm_blendv_ps(_mm_mul_ps(pw, viq), _mm_set1_ps(clipped), clip);
            quantized = _mm_blendv_ps(quantized, ev, _mm_castsi128_ps(isesc));
            n = _mm_add_epi32(n, _mm_and_si128(isesc, eb));
        }
    }
    di = _mm_sub_ps(t, quantized);
    d2 = _mm_mul_ps(di, di);
    cbits = _mm_add_epi32(_mm_setr_epi32(sb[qc[0] * range + qc[1]], sb[qc[2] * range + qc[3]], 0, 0),
                          _mm_hadd_epi32(n, n));
    term = _mm_add_ps(_mm_mul_ps(_mm_hadd_ps(d2, d2), _mm_set1_ps(lambda)), _mm_cvtepi32_ps(cbits));
    _mm_storeu_ps(tm, term);
    _mm_storeu_si128((__m128i *)cbi, cbits);
    for (int p = 0; p < 2; p++) {
        *cost += tm[p];
        if (*cost >= uplim)
            return 1;
    }
    *resbits += cbi[0] + cbi[1];
    return 0;
}

static TGT_SSE
float cost_pairs_sse(const float *in, const int *qcoefs, int size, int esc, int cb,
                     float Q, float IQ, float clipped, float rounding,
                     float lambda, float uplim, int *bits)
{
    float cost = 0.0f;
    int resbits = 0;

    for (int i = 0; i < size; i += 4)
        if (two_pairs_sse(in + i, qcoefs + i, esc, pair_range[cb], pair_vals[cb], pair_bits[cb],
                          Q, IQ, clipped, rounding, lambda, uplim, &cost, &resbits))
            return uplim;
    if (bits)
        *bits = resbits;
    return cost;
}

/* eight coefficients, four pairs, at a time; the last four in SSE */
static TGT_AVX2
float cost_pairs_avx2(const float *in, const int *qcoefs, int size, int esc, int cb,
                      float Q, float IQ, float clipped, float rounding,
                      float lambda, float uplim, int *bits)
{
    const int range = pair_range[cb];
    const float *vals = pair_vals[cb];
    const int32_t *sb = pair_bits[cb];
    const __m256 viq  = _mm256_set1_ps(IQ);
    const __m256 vlo  = _mm256_load_ps(vals), vhi = _mm256_load_ps(vals + 8);
    const __m256i rmul = _mm256_setr_epi32(range, 1, range, 1, range, 1, range, 1);
    const __m128 vlam = _mm_set1_ps(lambda);
    float cost = 0.0f;
    int resbits = 0, i = 0;

    for (; i + 8 <= size; i += 8) {
        const __m256i q = _mm256_loadu_si256((const __m256i *)(qcoefs + i));
        const __m256 t  = _mm256_andnot_ps(_mm256_set1_ps(-0.0f), _mm256_loadu_ps(in + i));
        /* vals[q & 15]: the low 3 bits pick in each half, bit 3 the half */
        __m256 quantized = _mm256_mul_ps(_mm256_blendv_ps(_mm256_permutevar8x32_ps(vlo, q),
                                                          _mm256_permutevar8x32_ps(vhi, q),
                                                          _mm256_castsi256_ps(_mm256_slli_epi32(q, 28))),
                                         viq);
        __m256i n = _mm256_sub_epi32(_mm256_setzero_si256(),
                                     _mm256_andnot_si256(_mm256_cmpeq_epi32(q, _mm256_setzero_si256()),
                                                         _mm256_set1_epi32(-1)));
        __m256 di, d2;
        __m128 rd, term;
        __m128i idx, cbits, nbp;
        float tm[4];
        int32_t cbi[4], ix[4];

        if (esc) {
            const __m256i isesc = _mm256_cmpeq_epi32(q, _mm256_set1_epi32(16));
            if (_mm256_movemask_ps(_mm256_castsi256_ps(isesc))) {
                const __m256 a  = _mm256_mul_ps(t, _mm256_set1_ps(Q));
                const __m256 qf = _mm256_add_ps(_mm256_sqrt_ps(_mm256_mul_ps(a, _mm256_sqrt_ps(a))),
                                                _mm256_set1_ps(rounding));
                const __m256i c = _mm256_min_epi32(_mm256_max_epi32(_mm256_cvttps_epi32(qf),
                                                                    _mm256_setzero_si256()),
                                                   _mm256_set1_epi32((1 << 13) - 1));
                const __m256 clip = _mm256_cmp_ps(t, _mm256_set1_ps(clipped), _CMP_GE_OQ);
                const __m256i lg  = _mm256_sub_epi32(_mm256_srli_epi32(_mm256_castps_si256(
                                        _mm256_cvtepi32_ps(_mm256_or_si256(c, _mm256_set1_epi32(1)))), 23),
                                        _mm256_set1_epi32(127));
                const __m256i eb  = _mm256_blendv_epi8(_mm256_sub_epi32(_mm256_add_epi32(lg, lg),
                                                                        _mm256_set1_epi32(3)),
                                                       _mm256_set1_epi32(21), _mm256_castps_si256(clip));
                int32_t ci[8];
                __m256 pw, ev;
                _mm256_storeu_si256((__m256i *)ci, c);
                pw = _mm256_setr_ps(esc_pow43_tab[ci[0]], esc_pow43_tab[ci[1]], esc_pow43_tab[ci[2]],
                                    esc_pow43_tab[ci[3]], esc_pow43_tab[ci[4]], esc_pow43_tab[ci[5]],
                                    esc_pow43_tab[ci[6]], esc_pow43_tab[ci[7]]);
                ev = _mm256_blendv_ps(_mm256_mul_ps(pw, viq), _mm256_set1_ps(clipped), clip);
                quantized = _mm256_blendv_ps(quantized, ev, _mm256_castsi256_ps(isesc));
                n = _mm256_add_epi32(n, _mm256_and_si256(isesc, eb));
            }
        }
        di = _mm256_sub_ps(t, quantized);
        d2 = _mm256_mul_ps(di, di);
        /* the four pairs, in order: d0^2 + d1^2, code index q0*range + q1 */
        rd = _mm_hadd_ps(_mm256_castps256_ps128(d2), _mm256_extractf128_ps(d2, 1));
        {
            const __m256i qm = _mm256_mullo_epi32(q, rmul);
            idx = _mm_hadd_epi32(_mm256_castsi256_si128(qm), _mm256_extracti128_si256(qm, 1));
            nbp = _mm_hadd_epi32(_mm256_castsi256_si128(n), _mm256_extracti128_si256(n, 1));
        }
        _mm_storeu_si128((__m128i *)ix, idx);
        cbits = _mm_add_epi32(_mm_setr_epi32(sb[ix[0]], sb[ix[1]], sb[ix[2]], sb[ix[3]]), nbp);
        term  = _mm_add_ps(_mm_mul_ps(rd, vlam), _mm_cvtepi32_ps(cbits));
        _mm_storeu_ps(tm, term);
        _mm_storeu_si128((__m128i *)cbi, cbits);
        for (int p = 0; p < 4; p++) {
            cost += tm[p];
            if (cost >= uplim)
                return uplim;
        }
        resbits += cbi[0] + cbi[1] + cbi[2] + cbi[3];
    }
    if (i < size &&
        two_pairs_sse(in + i, qcoefs + i, esc, range, vals, sb,
                      Q, IQ, clipped, rounding, lambda, uplim, &cost, &resbits))
        return uplim;
    if (bits)
        *bits = resbits;
    return cost;
}

static av_cold int pairs_init(void)
{
    for (int cb = 7; cb <= 11; cb++) {
        const int range = pair_range[cb];
        const float *vec = ff_aac_codebook_vectors[cb - 1];
        for (int q = 0; q < range && q < 16; q++)
            pair_vals[cb][q] = vec[q * range * 2];
        for (int i = 0; i < range * range; i++) {
            pair_bits[cb][i] = ff_aac_spectral_bits[cb - 1][i];
            /* every pair's two values are the table's (the escape aside) */
            for (int j = 0; j < 2; j++) {
                const int q = j ? i % range : i / range;
                if (q < 16 && memcmp(&vec[i * 2 + j], &pair_vals[cb][q], sizeof(float)))
                    return 0;
            }
        }
    }
    return 1;
}
#endif

av_cold void ff_aac_cost_init_protoflix(const float *esc_pow43)
{
    if (small_init())
        ff_aac_cost_small_protoflix = cost_small_c;
#if ARCH_X86 && defined(__GNUC__)
    {
        const int flags = av_get_cpu_flags();
        if ((flags & AV_CPU_FLAG_SSE4) && pairs_init()) {
            esc_pow43_tab = esc_pow43;
            ff_aac_cost_pairs_protoflix = (flags & AV_CPU_FLAG_AVX2) ? cost_pairs_avx2 : cost_pairs_sse;
        }
    }
#endif
}
