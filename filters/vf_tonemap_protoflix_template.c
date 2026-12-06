/*
 * The per-row work of vf_tonemap_protoflix.c, built once per vector width:
 * generic code (8 lanes, SSE2 or NEON), AVX2 (8 lanes) and AVX-512 (16 lanes).
 * Included with these defined:
 *   VF, VI, VU16, VHALF   float, int32, uint16 vectors of LANES lanes, and a
 *                         float vector of LANES / 2 lanes
 *   LANES                 8 or 16
 *   DUPLO(v), DUPHI(v)    each of the low, high half's lanes twice, in order
 *   EVEN(v), ODD(v)       the even, odd lanes, as a VHALF
 *   JOIN(a, b)            two VHALF, end to end
 *   FUNC(name), TARGET, GATHER1(table, i), GATHER3(table, i, j, k, &x, &y,
 *   &z), DIV(a, b), MINF(a, b), MAXF(a, b), PUTN(dst, vi), and optionally
 *   OETF_CALC(v), the gamma computed instead of read from the table, and
 *   U16TOF(v), a VU16 to a VF where the compiler's conversion is poor;
 *   CURVE(s) and SPLIT_CURVE, curve=bt2390 as a path of its own; HABLE_K(s,
 *   R, G, B), the Hable factor; EVENJOIN(a, b), the even lanes of a then b;
 *   CI, CI_LOAD(dst, p), CI_TOF(v), the chroma's integer sums.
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

/* uint16 lanes to floats; exact either way. */
#ifndef U16TOF
#define U16TOF(v) __builtin_convertvector(v, VF)
#endif
/* The chroma's integer sums (chroma=1): uint16 lanes by default. Wider
 * lanes must give the same: CI_TOF takes them modulo 2^16 (10-bit codes sum
 * to 8184 at most; codes out of the 10 bits wrap, as in uint16). */
#ifndef CI
#define CI VU16
#define CI_LOAD(dst, p) memcpy(&(dst), p, sizeof(dst))
#define CI_TOF(v) U16TOF(v)
#endif

/* curve=bt2390, read where it chooses the path; SPLIT_CURVE 1: built as a
 * path of its own (MODE_PQC), and CURVE(s) tells it by the mode. */
#ifndef CURVE
#define CURVE(s) ((s)->curve)
#endif
#ifndef SPLIT_CURVE
#define SPLIT_CURVE 0
#endif

TARGET static av_always_inline VF FUNC(tmax)(VF a, VF b)
{
    return MAXF(a, b);
}

TARGET static av_always_inline VF FUNC(tclamp)(VF x, float lo, float hi)
{
    const VF l = (VF){ 0 } + lo, h = (VF){ 0 } + hi;
    return MINF(MAXF(x, l), h);
}

/* Index of a PQ code value in [0, 1] in the PQ table (linear light, 1 =
 * 100 nits), 13 bits by direct index: finer than the 12 bits PQ was designed
 * for, for one load from a table that stays in the first-level cache. */
TARGET static av_always_inline VI FUNC(pq_index)(VF v)
{
    return __builtin_convertvector(FUNC(tclamp)(v, 0, 1) * (float)PQ_STEPS + 0.5f, VI);
}

/* Index of HLG scene luminance in [0, 1] in the OOTF table. */
TARGET static av_always_inline VI FUNC(ootf_index)(VF v)
{
    return __builtin_convertvector(FUNC(tclamp)(v, 0, 1) * (float)OOTF_STEPS + 0.5f, VI);
}

/* Index of linear light in [0, 1] in the gamma table, by direct index over
 * 65536 steps: half a level of 8-bit output at worst, in the deepest
 * shadows. */
TARGET static av_always_inline VI FUNC(oetf_index)(VF v)
{
    return __builtin_convertvector(FUNC(tclamp)(v, 0, 1) * (float)OETF_STEPS + 0.5f, VI);
}

/*
 * Dolby Vision: LANES pixels' codes, reshaped by the RPU one lane at a time
 * (each may fall in another piece of the curve), to L'M'S'.
 */
TARGET static av_always_inline void FUNC(dovi)(const TonemapProtoFlixContext *s, VF y, VF cb, VF cr,
                                               VF *lo, VF *mo, VF *so)
{
    const DoviMap *d = &s->dovi;
    /* Back to the codes, over 2^10, as the RPU's pivots are. */
    const VF x[3] = {
        FUNC(tclamp)((y * 876 + 64) * (1.0f / 1024), d->lo[0], d->hi[0]),
        FUNC(tclamp)((cb * 896 + 512) * (1.0f / 1024), d->lo[1], d->hi[1]),
        FUNC(tclamp)((cr * 896 + 512) * (1.0f / 1024), d->lo[2], d->hi[2]),
    };
    /* MMR's terms: x, y, z and their products. */
    const VF t[7] = { x[0], x[1], x[2], x[0] * x[1], x[0] * x[2], x[1] * x[2], x[0] * x[1] * x[2] };
    VF out[3];
    for (int c = 0; c < 3; c++) {
        /* Which piece each lane falls in: the inner pivots it reaches. */
        VI piece = (VI){ 0 };
        for (int i = 1; i < d->pieces[c]; i++)
            piece -= (VI)(x[c] >= d->pivot[c][i]);
        /* Every piece for all lanes, each lane keeping its own: a handful of
         * pieces, where picking coefficients lane by lane costs more. */
        VF r = (VF){ 0 };
        for (int i = 0; i < d->pieces[c]; i++) {
            VF ri;
            if (!d->method[c][i]) {
                ri = (d->poly[c][i][2] * x[c] + d->poly[c][i][1]) * x[c] + d->poly[c][i][0];
            } else {
                VF p[7];
                memcpy(p, t, sizeof(p));
                ri = (VF){ 0 } + d->mmr_const[c][i];
                for (int j = 0; j < d->mmr_order[c][i]; j++) {
                    for (int k = 0; k < 7; k++)
                        ri += d->mmr[c][i][j][k] * p[k];
                    for (int k = 0; k < 7; k++)
                        p[k] *= t[k];
                }
            }
            if (d->pieces[c] == 1) {
                r = ri;
            } else {
                const VI m = (VI)(piece == i);
                r = (VF)(((VI)ri & m) | ((VI)r & ~m));
            }
        }
        out[c] = FUNC(tclamp)(r, 0, 1);
    }
    const VF a = out[0], b = out[1], c = out[2];
    *lo = d->m[0][0] * a + d->m[0][1] * b + d->m[0][2] * c - d->off[0];
    *mo = d->m[1][0] * a + d->m[1][1] * b + d->m[1][2] * c - d->off[1];
    *so = d->m[2][0] * a + d->m[2][1] * b + d->m[2][2] * c - d->off[2];
}

/* Normalised luma and chroma of LANES pixels, to tone-mapped linear BT.709
 * RGB in [0, 1]. The gamma comes after, for a whole block at once. mode is a
 * constant where this is inlined: the PQ path is the code it was without it. */
TARGET static av_always_inline void FUNC(map)(const TonemapProtoFlixContext *s, VF y, VF cb, VF cr,
                                              VF *ro, VF *go, VF *bo, const int mode)
{
#ifndef HABLE_K
    const VF tiny = (VF){ 0 } + 1e-6f;
#endif
    VF r, g, b;
    VI mi = { 0 };
    /* BT.2020 non-constant luminance, to R'G'B', then linear light: the
     * three channels' lookups in one run. */
    if (mode == MODE_DOVI) {
        /* Reshaped, to L'M'S', to linear LMS, to BT.2020 RGB. */
        VF l, m, s_;
        FUNC(dovi)(s, y, cb, cr, &l, &m, &s_);
        GATHER3(s->pq, FUNC(pq_index)(l), FUNC(pq_index)(m), FUNC(pq_index)(s_), &l, &m, &s_);
        const DoviMap *d = &s->dovi;
        r = d->lin[0][0] * l + d->lin[0][1] * m + d->lin[0][2] * s_;
        g = d->lin[1][0] * l + d->lin[1][1] * m + d->lin[1][2] * s_;
        b = d->lin[2][0] * l + d->lin[2][1] * m + d->lin[2][2] * s_;
        r = FUNC(tmax)(r, (VF){ 0 });
        g = FUNC(tmax)(g, (VF){ 0 });
        b = FUNC(tmax)(b, (VF){ 0 });
    } else if (mode == MODE_HLG) {
        const VI ri = FUNC(pq_index)(y + 1.4746f * cr), gi = FUNC(pq_index)(y - 0.164553f * cb - 0.571353f * cr),
                 bi = FUNC(pq_index)(y + 1.8814f * cb);
        /* Scene light, then the OOTF on its luminance: display light. */
        GATHER3(s->hlg, ri, gi, bi, &r, &g, &b);
        VF f = GATHER1(s->ootf, FUNC(ootf_index)(0.2627f * r + 0.6780f * g + 0.0593f * b));
        r *= f;
        g *= f;
        b *= f;
    } else {
        const VI ri = FUNC(pq_index)(y + 1.4746f * cr), gi = FUNC(pq_index)(y - 0.164553f * cb - 0.571353f * cr),
                 bi = FUNC(pq_index)(y + 1.8814f * cb);
        GATHER3(s->pq, ri, gi, bi, &r, &g, &b);
        if (CURVE(s)) {
            const VI rg = (VI)(ri > gi);
            mi = (ri & rg) | (gi & ~rg);
            const VI mb = (VI)(mi > bi);
            mi = (mi & mb) | (bi & ~mb);
        }
    }
    /* BT.2020 to BT.709 primaries. */
    VF R =  1.660491f * r - 0.587641f * g - 0.072850f * b;
    VF G = -0.124550f * r + 1.132900f * g - 0.008349f * b;
    VF B = -0.018151f * r - 0.100579f * g + 1.118730f * b;
    VF k;
#if SPLIT_CURVE
    if (mode != MODE_HLG && mode != MODE_DOVI && CURVE(s)) {
#else
    if (mode == MODE_PQ && s->curve) {
#endif
        /* BT.2390, by the strongest BT.2020 channel's PQ code (gain). */
        k = GATHER1(s->gain, mi);
    } else {
#ifdef HABLE_K
        k = HABLE_K(s, R, G, B);
#else
        VF sig = FUNC(tmax)(FUNC(tmax)(R, G), FUNC(tmax)(B, tiny));
        /* hable(sig) / white / sig, in one division: cheaper than a lookup, whose
         * lanes must be taken out of the register and put back one by one. */
        const float a = 0.15f, b_ = 0.5f, c = 0.1f, d = 0.2f, e = 0.02f, f = 0.3f;
        VF num = sig * (a * sig + c * b_) + d * e;
        VF den = sig * (a * sig + b_) + d * f;
        k = DIV(num - (e / f) * den, den * s->white * sig);
#endif
    }
    /* Out of BT.709's gamut, each channel is clipped. Desaturating toward
     * the luminance instead was worse in dE ITP wherever colours left the
     * gamut (PLAN-V2.md, Q-3; engine/ffmpeg/README.md, lot 2). */
    *ro = FUNC(tclamp)(R * k, 0, 1);
    *go = FUNC(tclamp)(G * k, 0, 1);
    *bo = FUNC(tclamp)(B * k, 0, 1);
}

/* Linear light in [0, 1] to gamma. */
TARGET static av_always_inline VF FUNC(gamma)(const TonemapProtoFlixContext *s, VF v)
{
#ifdef OETF_CALC
    return OETF_CALC(v);
#else
    return GATHER1(s->oetf, FUNC(oetf_index)(v));
#endif
}

/* 8-bit luma of LANES pixels, limited range. d: the dither's noise, added
 * before truncation; NULL: rounding, written as it always was, so that the
 * compiler fuses it as before (with FMA, (16 + 0.5) + 219 * t is not
 * 16.5 + 219 * t to the bit). */
TARGET static av_always_inline void FUNC(put_luma)(uint8_t *dst, VF r, VF g, VF b, const float *d)
{
    VF y;
    if (d) {
        VF dv;
        memcpy(&dv, d, sizeof(dv));
        y = (16.0f + dv) + 219 * (0.2126f * r + 0.7152f * g + 0.0722f * b);
    } else {
        y = 16.5f + 219 * (0.2126f * r + 0.7152f * g + 0.0722f * b);
    }
    PUTN(dst, __builtin_convertvector(y, VI));
}

/* Sum of each pair of neighbours: LANES lanes to LANES / 2. */
TARGET static av_always_inline VHALF FUNC(pairs)(VF v)
{
    return EVEN(v) + ODD(v);
}

/*
 * 2 * LANES pixels of two rows, under LANES chroma samples: luma as floats,
 * normalised; chroma spread under its two pixels. Mapped, written as luma,
 * and the chroma of each 2x2 block taken from the average of its colours, in
 * gamma, as a scaler would average the four outputs.
 */
TARGET static av_always_inline void FUNC(block)(const TonemapProtoFlixContext *s,
                                                const uint16_t *l0, const uint16_t *l1,
                                                const uint16_t *uc, const uint16_t *vc,
                                                uint8_t *o0, uint8_t *o1, uint8_t *ou, uint8_t *ov,
                                                const float *d0, const float *d1, const float *du, const float *dv,
                                                const uint16_t *ucp, const uint16_t *vcp,
                                                const uint16_t *ucn, const uint16_t *vcn, const int mode)
{
    const float ys = 1.0f / 876, cs = 1.0f / 896;
    VU16 a, b, cu, cv;
    memcpy(&a, l0, sizeof(a));       memcpy(&b, l0 + LANES, sizeof(b));
    VF y0lo = (U16TOF(a) - 64) * ys, y0hi = (U16TOF(b) - 64) * ys;
    memcpy(&a, l1, sizeof(a));       memcpy(&b, l1 + LANES, sizeof(b));
    VF y1lo = (U16TOF(a) - 64) * ys, y1hi = (U16TOF(b) - 64) * ys;
    memcpy(&cu, uc, sizeof(cu));     memcpy(&cv, vc, sizeof(cv));
    VF cb = (U16TOF(cu) - 512) * cs, cr = (U16TOF(cv) - 512) * cs;
    /* Each row's chroma: [0] the upper row's, [1] the lower's. */
    VF cblo[2], cbhi[2], crlo[2], crhi[2];
    if (s->chroma) {
        /* 4:2:0 sited left: a chroma row lies half way between its two luma
         * rows, so each takes 3/4 of it and 1/4 of the chroma row on its own
         * side (ucp above, ucn below); a chroma sample lies on the even
         * pixel, so each odd pixel is half way to the next sample. Every row
         * here holds LANES + 1 samples, the last the next block's first. */
        /* In 16-bit integers first, then one conversion each: the row's
         * blend 3 * own + neighbour (at most 4092), and the even and odd
         * pixels' sums (at most 8184), exact; scaled after. */
        CI cu0, cu1, cv0, cv1;
        CI_LOAD(cu0, uc); CI_LOAD(cu1, uc + 1);
        CI_LOAD(cv0, vc); CI_LOAD(cv1, vc + 1);
        for (int r = 0; r < 2; r++) {
            const uint16_t *nu = r ? ucn : ucp, *nv = r ? vcn : vcp;
            CI a, b;
            CI_LOAD(a, nu); CI_LOAD(b, nu + 1);
            CI su = 3 * cu0 + a, sun = 3 * cu1 + b;
            CI_LOAD(a, nv); CI_LOAD(b, nv + 1);
            CI sv = 3 * cv0 + a, svn = 3 * cv1 + b;
            VF eb = (CI_TOF(su) - 2048) * (0.25f * cs);
            VF mb = (CI_TOF(su + sun) - 4096) * (0.125f * cs);
            VF er = (CI_TOF(sv) - 2048) * (0.25f * cs);
            VF mr = (CI_TOF(sv + svn) - 4096) * (0.125f * cs);
            cblo[r] = INTERLO(eb, mb); cbhi[r] = INTERHI(eb, mb);
            crlo[r] = INTERLO(er, mr); crhi[r] = INTERHI(er, mr);
        }
    } else {
        cblo[0] = cblo[1] = DUPLO(cb); cbhi[0] = cbhi[1] = DUPHI(cb);
        crlo[0] = crlo[1] = DUPLO(cr); crhi[0] = crhi[1] = DUPHI(cr);
    }
    /* The block's linear light first, then its twelve gammas in one run:
     * independent of one another, they keep the processor busy, where each
     * one at the end of its own pixels' work waited on it (and, with AVX2's
     * 16 registers, spilled it). */
    VF c[3][4];
    VHALF sr[2], sg[2], sb[2];

    FUNC(map)(s, y0lo, cblo[0], crlo[0], &c[0][0], &c[1][0], &c[2][0], mode);
    FUNC(map)(s, y1lo, cblo[1], crlo[1], &c[0][1], &c[1][1], &c[2][1], mode);
    FUNC(map)(s, y0hi, cbhi[0], crhi[0], &c[0][2], &c[1][2], &c[2][2], mode);
    FUNC(map)(s, y1hi, cbhi[1], crhi[1], &c[0][3], &c[1][3], &c[2][3], mode);
    for (int ch = 0; ch < 3; ch++)
        for (int q = 0; q < 4; q++)
            c[ch][q] = FUNC(gamma)(s, c[ch][q]);

    FUNC(put_luma)(o0, c[0][0], c[1][0], c[2][0], d0);
    FUNC(put_luma)(o1, c[0][1], c[1][1], c[2][1], d1);
    FUNC(put_luma)(o0 + LANES, c[0][2], c[1][2], c[2][2], d0 ? d0 + LANES : NULL);
    FUNC(put_luma)(o1 + LANES, c[0][3], c[1][3], c[2][3], d1 ? d1 + LANES : NULL);
#ifdef EVENJOIN
    VF mr, mg, mb;
    if (s->chroma) {
        /* As below, the even lanes of both halves taken in one shuffle. */
        mr = 0.25f * (2 * EVENJOIN(c[0][0] + c[0][1], c[0][2] + c[0][3]));
        mg = 0.25f * (2 * EVENJOIN(c[1][0] + c[1][1], c[1][2] + c[1][3]));
        mb = 0.25f * (2 * EVENJOIN(c[2][0] + c[2][1], c[2][2] + c[2][3]));
    } else {
        sr[0] = FUNC(pairs)(c[0][0] + c[0][1]); sg[0] = FUNC(pairs)(c[1][0] + c[1][1]); sb[0] = FUNC(pairs)(c[2][0] + c[2][1]);
        sr[1] = FUNC(pairs)(c[0][2] + c[0][3]); sg[1] = FUNC(pairs)(c[1][2] + c[1][3]); sb[1] = FUNC(pairs)(c[2][2] + c[2][3]);
        mr = 0.25f * JOIN(sr[0], sr[1]);
        mg = 0.25f * JOIN(sg[0], sg[1]);
        mb = 0.25f * JOIN(sb[0], sb[1]);
    }
#else
    if (s->chroma) {
        /* Sited left: the even pixel's colour, averaged over the two rows
         * (half the 2x2 box, times 2 so that the 0.25 below still holds).
         * The box's average sat a quarter of a sample to the right of it once
         * odd pixels are interpolated. */
        sr[0] = 2 * EVEN(c[0][0] + c[0][1]); sg[0] = 2 * EVEN(c[1][0] + c[1][1]); sb[0] = 2 * EVEN(c[2][0] + c[2][1]);
        sr[1] = 2 * EVEN(c[0][2] + c[0][3]); sg[1] = 2 * EVEN(c[1][2] + c[1][3]); sb[1] = 2 * EVEN(c[2][2] + c[2][3]);
    } else {
        sr[0] = FUNC(pairs)(c[0][0] + c[0][1]); sg[0] = FUNC(pairs)(c[1][0] + c[1][1]); sb[0] = FUNC(pairs)(c[2][0] + c[2][1]);
        sr[1] = FUNC(pairs)(c[0][2] + c[0][3]); sg[1] = FUNC(pairs)(c[1][2] + c[1][3]); sb[1] = FUNC(pairs)(c[2][2] + c[2][3]);
    }

    VF mr = 0.25f * JOIN(sr[0], sr[1]);
    VF mg = 0.25f * JOIN(sg[0], sg[1]);
    VF mb = 0.25f * JOIN(sb[0], sb[1]);
#endif
    VF yl = 0.2126f * mr + 0.7152f * mg + 0.0722f * mb;
    VF ub, vr;
    if (du) {
        VF ndu, ndv;
        memcpy(&ndu, du, sizeof(ndu));
        memcpy(&ndv, dv, sizeof(ndv));
        ub = (128.0f + ndu) + (224 / 1.8556f) * (mb - yl);
        vr = (128.0f + ndv) + (224 / 1.5748f) * (mr - yl);
    } else {
        ub = 128.5f + (224 / 1.8556f) * (mb - yl);
        vr = 128.5f + (224 / 1.5748f) * (mr - yl);
    }
    PUTN(ou, __builtin_convertvector(FUNC(tclamp)(ub, 16, 240.99f), VI));
    PUTN(ov, __builtin_convertvector(FUNC(tclamp)(vr, 16, 240.99f), VI));
}

/* The even, odd lanes of two VU16 end to end: P010's chroma pairs split.
 * UVPAIRS: LANES bytes of U and of V, interleaved as NV12 has them. */
#if LANES == 4
#define U16EVEN(a, b) __builtin_shufflevector(a, b, 0, 2, 4, 6)
#define U16ODD(a, b) __builtin_shufflevector(a, b, 1, 3, 5, 7)
#define UVPAIRS(a, b) __builtin_shufflevector(a, b, 0, 4, 1, 5, 2, 6, 3, 7)
#elif LANES == 8
#define U16EVEN(a, b) __builtin_shufflevector(a, b, 0, 2, 4, 6, 8, 10, 12, 14)
#define U16ODD(a, b) __builtin_shufflevector(a, b, 1, 3, 5, 7, 9, 11, 13, 15)
#define UVPAIRS(a, b) __builtin_shufflevector(a, b, 0, 8, 1, 9, 2, 10, 3, 11, 4, 12, 5, 13, 6, 14, 7, 15)
#else
#define U16EVEN(a, b) __builtin_shufflevector(a, b, 0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30)
#define U16ODD(a, b) __builtin_shufflevector(a, b, 1, 3, 5, 7, 9, 11, 13, 15, 17, 19, 21, 23, 25, 27, 29, 31)
#define UVPAIRS(a, b) __builtin_shufflevector(a, b, 0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23, \
                                              8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31)
#endif

/* NV12's chroma: n samples of U and V, interleaved. A whole block in one
 * shuffle, the row's end byte by byte. */
TARGET static av_always_inline void FUNC(put_uv)(uint8_t *dst, const uint8_t *u, const uint8_t *v, int n)
{
    if (n == LANES) {
        typedef uint8_t bn __attribute__((vector_size(LANES)));
        typedef uint8_t b2n __attribute__((vector_size(2 * LANES)));
        bn a, b;
        memcpy(&a, u, sizeof(a));
        memcpy(&b, v, sizeof(b));
        b2n o = UVPAIRS(a, b);
        memcpy(dst, &o, sizeof(o));
    } else {
        for (int k = 0; k < n; k++) {
            dst[2 * k]     = u[k];
            dst[2 * k + 1] = v[k];
        }
    }
}

/*
 * One pair of rows. Whole groups of 2 * LANES pixels are read and written in
 * place; the end of the row goes through small padded copies.
 */
TARGET static av_always_inline void FUNC(rows)(const TonemapProtoFlixContext *s, const AVFrame *in, AVFrame *out, int cy,
                                               const int mode)
{
    const int w = in->width, cw = (w + 1) >> 1;
    const int semi = in->format == AV_PIX_FMT_P010;
    const int y0 = cy * 2, y1 = FFMIN(y0 + 1, in->height - 1);
    const uint16_t *l0 = (const uint16_t *)(in->data[0] + y0 * in->linesize[0]);
    const uint16_t *l1 = (const uint16_t *)(in->data[0] + y1 * in->linesize[0]);
    const uint16_t *u = (const uint16_t *)(in->data[1] + cy * in->linesize[1]);
    const uint16_t *v = semi ? NULL : (const uint16_t *)(in->data[2] + cy * in->linesize[2]);
    /* chroma=1: the chroma rows above and below, the edge repeated. */
    const int ch = (in->height + 1) >> 1, cyp = FFMAX(cy - 1, 0), cyn = FFMIN(cy + 1, ch - 1);
    const uint16_t *cr3[2][3] = {
        { (const uint16_t *)(in->data[1] + cyp * in->linesize[1]), u, (const uint16_t *)(in->data[1] + cyn * in->linesize[1]) },
        { semi ? NULL : (const uint16_t *)(in->data[2] + cyp * in->linesize[2]), v,
          semi ? NULL : (const uint16_t *)(in->data[2] + cyn * in->linesize[2]) },
    };
    uint16_t n3[2][3][LANES + 1];
    uint8_t *o0 = out->data[0] + y0 * out->linesize[0];
    uint8_t *o1 = out->data[0] + y1 * out->linesize[0];
    /* NV12 (for an encoder on a card): U and V written together, from qu
     * and qv, where a filter after would have interleaved them in one more
     * pass over the picture. */
    const int nv12 = out->format == AV_PIX_FMT_NV12;
    uint8_t *ou = out->data[1] + cy * out->linesize[1];
    uint8_t *ov = nv12 ? NULL : out->data[2] + cy * out->linesize[2];
    /* P010 keeps its samples in the high bits, and chroma interleaved. */
    /* tu, tv: one more than a block, its right-hand neighbour (chroma=1). */
    uint16_t t0[2 * LANES], t1[2 * LANES], tu[LANES + 1], tv[LANES + 1];
    uint8_t q0[2 * LANES], q1[2 * LANES], qu[LANES], qv[LANES];
    /* The dither's rows: 64 wide, so that a block (2 * LANES pixels, at a
     * multiple of it) never runs past one. U and V read it elsewhere, so
     * that the three planes' noises are not the same. */
    const float *dr0 = s->dtab + (y0 & 63) * 64, *dr1 = s->dtab + (y1 & 63) * 64;
    const float *dru = s->dtab + ((cy + 32) & 63) * 64, *drv = s->dtab + ((cy + 16) & 63) * 64;

    for (int c = 0; c < cw; c += LANES) {
        const int x = 2 * c, whole = c + LANES <= cw && x + 2 * LANES <= w;
        const uint16_t *p0 = l0 + x, *p1 = l1 + x, *pu, *pv;
        if (semi && whole) {
            /* The common case of P010 (the G2D's, the cards'), in vectors:
             * shifts, and the chroma pairs split. 10 % faster in AVX-512
             * than lane by lane (measured, 2026-11-12). */
            VU16 a, b, e, o;
            memcpy(&a, l0 + x, sizeof(a)); memcpy(&b, l0 + x + LANES, sizeof(b));
            a = a >> 6; b = b >> 6;
            memcpy(t0, &a, sizeof(a)); memcpy(t0 + LANES, &b, sizeof(b));
            memcpy(&a, l1 + x, sizeof(a)); memcpy(&b, l1 + x + LANES, sizeof(b));
            a = a >> 6; b = b >> 6;
            memcpy(t1, &a, sizeof(a)); memcpy(t1 + LANES, &b, sizeof(b));
            memcpy(&a, u + 2 * c, sizeof(a)); memcpy(&b, u + 2 * c + LANES, sizeof(b));
            e = U16EVEN(a, b) >> 6; o = U16ODD(a, b) >> 6;
            memcpy(tu, &e, sizeof(e)); memcpy(tv, &o, sizeof(o));
            tu[LANES] = u[2 * FFMIN(c + LANES, cw - 1)] >> 6;
            tv[LANES] = u[2 * FFMIN(c + LANES, cw - 1) + 1] >> 6;
            p0 = t0; p1 = t1; pu = tu; pv = tv;
        } else if (semi || !whole || c + LANES >= cw) {
            for (int k = 0; k < 2 * LANES; k++) {
                const int xi = FFMIN(x + k, w - 1);
                t0[k] = semi ? l0[xi] >> 6 : l0[xi];
                t1[k] = semi ? l1[xi] >> 6 : l1[xi];
            }
            for (int k = 0; k <= LANES; k++) {
                const int ci = FFMIN(c + k, cw - 1);
                tu[k] = semi ? u[2 * ci] >> 6 : u[ci];
                tv[k] = semi ? u[2 * ci + 1] >> 6 : v[ci];
            }
            p0 = t0; p1 = t1; pu = tu; pv = tv;
        } else {
            pu = u + c; pv = v + c;
        }
        /* NULL without dither: plain rounding, as before (put_luma). */
        const float *d0 = s->dither ? dr0 + (x & 63) : NULL, *d1 = s->dither ? dr1 + (x & 63) : NULL;
        const float *du = s->dither ? dru + ((c + 32) & 63) : NULL, *dv = s->dither ? drv + ((c + 48) & 63) : NULL;
        const uint16_t *pup = NULL, *pvp = NULL, *pun = NULL, *pvn = NULL;
        if (s->chroma && !semi && whole && c + LANES < cw) {
            /* Planar, inside the row: the three rows are read in place, the
             * extra sample included (the server's processor chain). */
            pup = cr3[0][0] + c; pun = cr3[0][2] + c;
            pvp = cr3[1][0] + c; pvn = cr3[1][2] + c;
        } else if (s->chroma) {
            /* Three chroma rows of LANES + 1 samples each, lane by lane: P010
             * and the row's end. pu and pv point at the middle ones. */
            for (int r = 0; r < 3; r++)
                for (int k = 0; k <= LANES; k++) {
                    const int ci = FFMIN(c + k, cw - 1);
                    n3[0][r][k] = semi ? cr3[0][r][2 * ci] >> 6 : cr3[0][r][ci];
                    n3[1][r][k] = semi ? cr3[0][r][2 * ci + 1] >> 6 : cr3[1][r][ci];
                }
            pup = n3[0][0]; pu = n3[0][1]; pun = n3[0][2];
            pvp = n3[1][0]; pv = n3[1][1]; pvn = n3[1][2];
        }
        if (whole) {
            /* One call, NV12 or not: each inlined copy of the block may have
             * its multiplies and adds fused otherwise (FMA), and differ from
             * the other by a level here and there. */
            FUNC(block)(s, p0, p1, pu, pv, o0 + x, o1 + x, nv12 ? qu : ou + c, nv12 ? qv : ov + c,
                        d0, d1, du, dv, pup, pvp, pun, pvn, mode);
            if (nv12)
                FUNC(put_uv)(ou + 2 * c, qu, qv, LANES);
        } else {
            FUNC(block)(s, p0, p1, pu, pv, q0, q1, qu, qv, d0, d1, du, dv, pup, pvp, pun, pvn, mode);
            memcpy(o0 + x, q0, w - x);
            if (y1 != y0)
                memcpy(o1 + x, q1, w - x);
            if (nv12) {
                FUNC(put_uv)(ou + 2 * c, qu, qv, cw - c);
            } else {
                memcpy(ou + c, qu, cw - c);
                memcpy(ov + c, qv, cw - c);
            }
        }
    }
}

/* One pair of rows, PQ, HLG or Dolby Vision: each built apart, the choice made once. */
TARGET static void FUNC(tonemap_rows)(const TonemapProtoFlixContext *s, const AVFrame *in, AVFrame *out, int cy)
{
    if (s->is_dovi)
        FUNC(rows)(s, in, out, cy, MODE_DOVI);
    else if (s->is_hlg)
        FUNC(rows)(s, in, out, cy, MODE_HLG);
    else if (SPLIT_CURVE && s->curve)
        FUNC(rows)(s, in, out, cy, MODE_PQC);
    else
        FUNC(rows)(s, in, out, cy, MODE_PQ);
}

#undef U16EVEN
#undef U16ODD
#undef UVPAIRS
#undef U16TOF
#undef CI
#undef CI_LOAD
#undef CI_TOF
#undef CURVE
#undef SPLIT_CURVE
#undef HABLE_K
#undef EVENJOIN
