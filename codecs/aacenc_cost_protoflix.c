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
 * x86-64 (2026-12-12): every book from a table per book, eight or sixteen
 * coefficients at a time (cost_pairs_tab, cost_quads_tab below). It replaced
 * an AVX2 version of the pairs, slower on the N100 and on a Ryzen alike.
 * 32-bit x86: the pairs in SSE4.1 (cost_pairs_sse), four coefficients at a
 * time: |in|, the book's value times IQ, the escape's sqrtf(a * sqrtf(a)) +
 * rounding (sqrtps rounds as sqrtss), its bits from av_log2 (the exponent of
 * the exact float of c | 1). In both, rd = d0^2 + d1^2 (0 + d0^2 is d0^2),
 * rd * lambda + bits, and only the sum and its stop at uplim go code by code,
 * in order, as in the C.
 * (aarch64 has its own, cost_pairs_neon in aaccoder.c, patch 0031.)
 *
 * Every book's values are checked against ff_aac_codebook_vectors at init:
 * if one differed, the C would stay. Checked against the C on every band
 * cost of the test clips (tens of millions, x86 SSE4.1, aarch64), the x86-64
 * tables against the C and SSE4.1 on millions of random bands.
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
float cost_pairs_sse(const float *in, const float *scaled, const int *qcoefs, int size, int esc,
                     int cb, float Q, float Q34, float IQ, float clipped, float rounding,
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
#if ARCH_X86_64
/* The same costs from one table per book (2026-12-12), indexed by the code:
 * the code's values and its bits, the signs of an unsigned book included, in
 * one 16-byte line (two for the books of four). The lines' offsets come from
 * one pmaddwd, already in bytes. No permute, no pmulld and no round trip
 * through memory, which are what the small Intel cores pay dearly. The bits
 * are summed as floats, exact for integers this small. Every float operation
 * is the one above, on the same operands; the sums go in the same order. */
static DECLARE_ALIGNED(16, float, pair_tab)[12][17 * 17][4];   ///< v0, v1, bits, 0
static DECLARE_ALIGNED(16, float, quad_tab)[5][81][4];         ///< books 1 to 4: the values
static float quad_bits[5][81];

static av_cold void tabs_init(void)
{
    for (int cb = 5; cb <= 11; cb++) {
        const int range = cb < 7 ? 9 : pair_range[cb];
        for (int i = 0; i < range * range; i++) {
            const int q0 = i / range, q1 = i % range;
            float *e = pair_tab[cb][i];
            e[0] = cb < 7 ? small_vals[cb][q0] : pair_vals[cb][q0 & 15];
            e[1] = cb < 7 ? small_vals[cb][q1] : pair_vals[cb][q1 & 15];
            e[2] = cb < 7 ? small_bits[cb][i] : pair_bits[cb][i] + (q0 != 0) + (q1 != 0);
            e[3] = 0.0f;
        }
    }
    for (int cb = 1; cb <= 4; cb++)
        for (int i = 0; i < 81; i++) {
            int bits = small_bits[cb][i];
            for (int j = 3, r = i; j >= 0; j--, r /= 3) {
                quad_tab[cb][i][j] = small_vals[cb][r % 3];
                bits += cb >= 3 && r % 3;
            }
            quad_bits[cb][i] = bits;
        }
}

/* cost += the four terms, in order; 1 when it reached uplim */
static av_always_inline TGT_SSE int sum4(__m128 *cost, __m128 term, float uplim, int limited)
{
    __m128 c = *cost;
    for (int p = 0; p < 4; p++) {
        c = _mm_add_ss(c, term);
        if (limited && _mm_cvtss_f32(c) >= uplim)
            return 1;
        term = _mm_shuffle_ps(term, term, _MM_SHUFFLE(0, 3, 2, 1));
    }
    *cost = c;
    return 0;
}

static av_always_inline TGT_SSE int hsum_bits(__m128 b)
{
    b = _mm_add_ps(b, _mm_movehl_ps(b, b));
    b = _mm_add_ss(b, _mm_shuffle_ps(b, b, 1));
    return _mm_cvttss_si32(b);
}

/* four values of book 11, those of mask m escapes: their quantized values in
 * quantized, their escape's bits in *eb (0 elsewhere), as two_pairs_sse does.
 * The level is (int)(sqrtf(a * sqrtf(a)) + rounding), a = t * Q: two square
 * roots one after the other, the longest wait of the whole cost. scaled * Q34
 * is the same number but for the roundings: at most 11 of 2^-24 each. So when
 * scaled * Q34 + rounding is further than 2^-19 of itself (three times that)
 * from an integer, both have the same integer part; else, the roots. */
static av_always_inline TGT_SSE
__m128 esc4(__m128 t, __m128 scaled, __m128 quantized, __m128 m, float Q, float Q34, __m128 viq,
            float clipped, float rounding, __m128 *eb)
{
    const __m128 x  = _mm_add_ps(_mm_mul_ps(scaled, _mm_set1_ps(Q34)), _mm_set1_ps(rounding));
    const __m128 g  = _mm_mul_ps(x, _mm_set1_ps(0x1p-19f));
    __m128i c       = _mm_cvttps_epi32(x);
    const __m128 fr = _mm_sub_ps(x, _mm_cvtepi32_ps(c));
    const __m128 ok = _mm_and_ps(_mm_cmpgt_ps(fr, g), _mm_cmplt_ps(_mm_add_ps(fr, g), _mm_set1_ps(1.0f)));
    if (__builtin_expect(_mm_movemask_ps(_mm_andnot_ps(ok, m)), 0)) {
        const __m128 a = _mm_mul_ps(t, _mm_set1_ps(Q));
        c = _mm_cvttps_epi32(_mm_add_ps(_mm_sqrt_ps(_mm_mul_ps(a, _mm_sqrt_ps(a))), _mm_set1_ps(rounding)));
    }
    c = _mm_min_epi32(_mm_max_epi32(c, _mm_setzero_si128()), _mm_set1_epi32((1 << 13) - 1));
    {
    const __m128 clip = _mm_cmpge_ps(t, _mm_set1_ps(clipped));
    const uint64_t lo = _mm_cvtsi128_si64(c), hi = _mm_cvtsi128_si64(_mm_unpackhi_epi64(c, c));
    const __m128 pw = _mm_movelh_ps(_mm_unpacklo_ps(_mm_load_ss(esc_pow43_tab + (uint32_t)lo),
                                                    _mm_load_ss(esc_pow43_tab + (lo >> 32))),
                                    _mm_unpacklo_ps(_mm_load_ss(esc_pow43_tab + (uint32_t)hi),
                                                    _mm_load_ss(esc_pow43_tab + (hi >> 32))));
    const __m128i lg = _mm_sub_epi32(_mm_srli_epi32(_mm_castps_si128(
                           _mm_cvtepi32_ps(_mm_or_si128(c, _mm_set1_epi32(1)))), 23), _mm_set1_epi32(127));
    __m128 bits = _mm_cvtepi32_ps(_mm_sub_epi32(_mm_add_epi32(lg, lg), _mm_set1_epi32(3)));
    __m128 ev   = _mm_mul_ps(pw, viq);

    if (_mm_movemask_ps(clip)) {
        bits = _mm_blendv_ps(bits, _mm_set1_ps(21.0f), clip);
        ev   = _mm_blendv_ps(ev, _mm_set1_ps(clipped), clip);
    }
    *eb = _mm_and_ps(bits, m);
    return _mm_or_ps(_mm_and_ps(m, ev), _mm_andnot_ps(m, quantized));
    }
}

/* pairs, unsigned (7 to 11) or signed (5, 6) */
static av_always_inline TGT_SSE
float cost_pairs_tab(const float *in, const float *scaled, const int *qcoefs, int size,
                     int esc, int cb, int sgn,
                     float Q, float Q34, float IQ, float clipped, float rounding,
                     float lambda, float uplim, int *bits, int limited)
{
    const int range = sgn ? 9 : pair_range[cb];
    const char *tab = (const char *)pair_tab[cb];
    const __m128 viq = _mm_set1_ps(IQ), vlam = _mm_set1_ps(lambda);
    /* an integer mask: under -fno-signed-zeros (FFmpeg's flags) GCC takes
     * sgn ? 0.0f : -0.0f for 0.0f, and the absolute value was lost */
    const __m128 abs = _mm_castsi128_ps(_mm_set1_epi32(sgn ? 0 : INT32_MIN));
    const __m128i mul = _mm_set1_epi32((16 << 16) | (16 * range)), off = _mm_set1_epi16(sgn ? 4 : 0);
    __m128 cost = _mm_setzero_ps(), nb = _mm_setzero_ps();

    for (int i = 0; i < size; i += 8) {
        /* the sizes are multiples of four: the last group may be a half, the
         * most common bands are nothing else */
        const int half = size - i < 8;
        const __m128i ql = _mm_loadu_si128((const __m128i *)(qcoefs + i));
        __m128i q = _mm_packs_epi32(ql, half ? _mm_setzero_si128()
                                             : _mm_loadu_si128((const __m128i *)(qcoefs + i + 4)));
        __m128 e0, e1, e2, e3, q0, q1, t0, t1, d0, d1, b, term;
        __m128 b0 = _mm_setzero_ps(), b1 = _mm_setzero_ps(), ev1 = b0, escm = b0;
        __m128i idx, isesc = _mm_setzero_si128();
        uint64_t lo, hi;
        if (esc)
            isesc = _mm_cmpeq_epi16(q, _mm_set1_epi16(16));
        if (sgn)
            q = _mm_add_epi16(q, off);
        idx = _mm_madd_epi16(q, mul);
        lo = _mm_cvtsi128_si64(idx);
        e0 = _mm_load_ps((const float *)(tab + (uint32_t)lo));
        e1 = _mm_load_ps((const float *)(tab + (lo >> 32)));
        t0 = _mm_andnot_ps(abs, _mm_loadu_ps(in + i));
        q0 = _mm_mul_ps(_mm_movelh_ps(e0, e1), viq);
        b  = _mm_unpackhi_ps(e0, e1);
        if (esc && _mm_movemask_epi8(isesc)) {
            const __m128 m0 = _mm_castsi128_ps(_mm_unpacklo_epi16(isesc, isesc));
            const __m128 m1 = _mm_castsi128_ps(_mm_unpackhi_epi16(isesc, isesc));
            if (_mm_movemask_ps(m0))
                q0 = esc4(t0, _mm_loadu_ps(scaled + i), q0, m0, Q, Q34, viq, clipped, rounding, &b0);
            if (!half && _mm_movemask_ps(m1)) {
                t1 = _mm_andnot_ps(abs, _mm_loadu_ps(in + i + 4));
                ev1 = esc4(t1, _mm_loadu_ps(scaled + i + 4), ev1, m1, Q, Q34, viq, clipped, rounding, &b1);
            }
            escm = m1;
        }
        d0 = _mm_sub_ps(t0, q0);
        d0 = _mm_mul_ps(d0, d0);
        if (half) {
            __m128 c;
            b    = _mm_add_ps(_mm_movelh_ps(b, _mm_setzero_ps()),
                              _mm_add_ps(_mm_shuffle_ps(b0, b1, _MM_SHUFFLE(2, 0, 2, 0)),
                                         _mm_shuffle_ps(b0, b1, _MM_SHUFFLE(3, 1, 3, 1))));
            term = _mm_add_ps(_mm_shuffle_ps(d0, d0, _MM_SHUFFLE(2, 0, 2, 0)),
                              _mm_shuffle_ps(d0, d0, _MM_SHUFFLE(3, 1, 3, 1)));
            term = _mm_add_ps(_mm_mul_ps(term, vlam), b);
            nb   = _mm_add_ps(nb, b);
            c    = _mm_add_ss(cost, term);
            if (limited && _mm_cvtss_f32(c) >= uplim)
                return uplim;
            cost = _mm_add_ss(c, _mm_shuffle_ps(term, term, 1));
            if (limited && _mm_cvtss_f32(cost) >= uplim)
                return uplim;
            break;
        }
        hi = _mm_cvtsi128_si64(_mm_unpackhi_epi64(idx, idx));
        e2 = _mm_load_ps((const float *)(tab + (uint32_t)hi));
        e3 = _mm_load_ps((const float *)(tab + (hi >> 32)));
        t1 = _mm_andnot_ps(abs, _mm_loadu_ps(in + i + 4));
        q1 = _mm_mul_ps(_mm_movelh_ps(e2, e3), viq);
        if (esc)
            q1 = _mm_or_ps(_mm_and_ps(escm, ev1), _mm_andnot_ps(escm, q1));
        b  = _mm_movelh_ps(b, _mm_unpackhi_ps(e2, e3));
        if (esc)
            b = _mm_add_ps(b, _mm_add_ps(_mm_shuffle_ps(b0, b1, _MM_SHUFFLE(2, 0, 2, 0)),
                                         _mm_shuffle_ps(b0, b1, _MM_SHUFFLE(3, 1, 3, 1))));
        d1 = _mm_sub_ps(t1, q1);
        d1 = _mm_mul_ps(d1, d1);
        /* d0^2 + d1^2 of each pair */
        term = _mm_add_ps(_mm_shuffle_ps(d0, d1, _MM_SHUFFLE(2, 0, 2, 0)),
                          _mm_shuffle_ps(d0, d1, _MM_SHUFFLE(3, 1, 3, 1)));
        term = _mm_add_ps(_mm_mul_ps(term, vlam), b);
        nb   = _mm_add_ps(nb, b);
        if (sum4(&cost, term, uplim, limited))
            return uplim;
    }
    if (bits)
        *bits = hsum_bits(nb);
    return _mm_cvtss_f32(cost);
}

static TGT_SSE
float cost_pairs_tab_sse(const float *in, const float *scaled, const int *qcoefs, int size, int esc,
                         int cb, float Q, float Q34, float IQ, float clipped, float rounding,
                         float lambda, float uplim, int *bits)
{
    const int lim = uplim != INFINITY;
    if (esc)
        return lim ? cost_pairs_tab(in, scaled, qcoefs, size, 1, 11, 0, Q, Q34, IQ, clipped, rounding, lambda, uplim, bits, 1)
                   : cost_pairs_tab(in, scaled, qcoefs, size, 1, 11, 0, Q, Q34, IQ, clipped, rounding, lambda, uplim, bits, 0);
    return lim ? cost_pairs_tab(in, NULL, qcoefs, size, 0, cb, 0, 0, 0, IQ, 0, 0, lambda, uplim, bits, 1)
               : cost_pairs_tab(in, NULL, qcoefs, size, 0, cb, 0, 0, 0, IQ, 0, 0, lambda, uplim, bits, 0);
}

/* books 1 to 4: four codes of four at a time, turned so that each code's
 * ((d0^2 + d1^2) + d2^2) + d3^2 keeps its order */
static av_always_inline TGT_SSE
float cost_quads_tab(const float *in, const int *qcoefs, int size, int cb,
                     float IQ, float lambda, float uplim, int *bits, int limited)
{
    const int sgn = cb < 3;
    const float (*tab)[4] = quad_tab[cb];
    const float *tb = quad_bits[cb];
    const __m128 viq = _mm_set1_ps(IQ), vlam = _mm_set1_ps(lambda);
    const __m128 abs = _mm_castsi128_ps(_mm_set1_epi32(sgn ? 0 : INT32_MIN));
    const __m128i off = _mm_set1_epi16(sgn ? 1 : 0);
    const __m128i mul = _mm_setr_epi16(27, 9, 3, 1, 27, 9, 3, 1);
    __m128 cost = _mm_setzero_ps(), nb = _mm_setzero_ps();
    int i = 0, resbits = 0;

    for (; i + 16 <= size; i += 16) {
        const __m128i qa = _mm_add_epi16(_mm_packs_epi32(_mm_loadu_si128((const __m128i *)(qcoefs + i)),
                                                         _mm_loadu_si128((const __m128i *)(qcoefs + i + 4))), off);
        const __m128i qb = _mm_add_epi16(_mm_packs_epi32(_mm_loadu_si128((const __m128i *)(qcoefs + i + 8)),
                                                         _mm_loadu_si128((const __m128i *)(qcoefs + i + 12))), off);
        const __m128i ix = _mm_hadd_epi32(_mm_madd_epi16(qa, mul), _mm_madd_epi16(qb, mul));
        const uint64_t lo = _mm_cvtsi128_si64(ix), hi = _mm_cvtsi128_si64(_mm_unpackhi_epi64(ix, ix));
        const int x[4] = { (uint32_t)lo, lo >> 32, (uint32_t)hi, hi >> 32 };
        __m128 d[4], rd, b;
        for (int j = 0; j < 4; j++) {
            d[j] = _mm_sub_ps(_mm_andnot_ps(abs, _mm_loadu_ps(in + i + 4 * j)),
                              _mm_mul_ps(_mm_load_ps(tab[x[j]]), viq));
            d[j] = _mm_mul_ps(d[j], d[j]);
        }
        _MM_TRANSPOSE4_PS(d[0], d[1], d[2], d[3]);
        rd = _mm_add_ps(_mm_add_ps(_mm_add_ps(d[0], d[1]), d[2]), d[3]);
        b  = _mm_setr_ps(tb[x[0]], tb[x[1]], tb[x[2]], tb[x[3]]);
        nb = _mm_add_ps(nb, b);
        if (sum4(&cost, _mm_add_ps(_mm_mul_ps(rd, vlam), b), uplim, limited))
            return uplim;
    }
    {
        float c = _mm_cvtss_f32(cost);
        for (; i < size; i += 4) {
            int x = 0;
            float rd = 0.0f;
            for (int j = 0; j < 4; j++)
                x = x * 3 + qcoefs[i + j] + sgn;
            for (int j = 0; j < 4; j++) {
                const float di = (sgn ? in[i + j] : fabsf(in[i + j])) - tab[x][j] * IQ;
                rd += di * di;
            }
            c += rd * lambda + tb[x];
            resbits += (int)tb[x];
            if (c >= uplim)
                return uplim;
        }
        cost = _mm_set_ss(c);
    }
    if (bits)
        *bits = resbits + hsum_bits(nb);
    return _mm_cvtss_f32(cost);
}

static TGT_SSE
float cost_small_tab_sse(const float *in, const int *qcoefs, int size, int cb,
                         float IQ, float lambda, float uplim, int *bits)
{
    const int lim = uplim != INFINITY;
    if (cb >= 5)
        return lim ? cost_pairs_tab(in, NULL, qcoefs, size, 0, cb, 1, 0, 0, IQ, 0, 0, lambda, uplim, bits, 1)
                   : cost_pairs_tab(in, NULL, qcoefs, size, 0, cb, 1, 0, 0, IQ, 0, 0, lambda, uplim, bits, 0);
    if (size < 16) /* not one group of four codes: the C is as fast */
        return cost_small_c(in, qcoefs, size, cb, IQ, lambda, uplim, bits);
    return lim ? cost_quads_tab(in, qcoefs, size, cb, IQ, lambda, uplim, bits, 1)
               : cost_quads_tab(in, qcoefs, size, cb, IQ, lambda, uplim, bits, 0);
}
#endif /* ARCH_X86_64 */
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
            ff_aac_cost_pairs_protoflix = cost_pairs_sse;
#if ARCH_X86_64
            if (ff_aac_cost_small_protoflix) {
                tabs_init();
                ff_aac_cost_pairs_protoflix = cost_pairs_tab_sse;
                ff_aac_cost_small_protoflix = cost_small_tab_sse;
            }
#endif
        }
    }
#endif
}
