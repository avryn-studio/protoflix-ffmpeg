/*
 * HDR10 or HLG to SDR on an Nvidia card, for ProtoFlix: tonemap_protoflix's
 * curve, the picture never leaving the card.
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

/*
 * The same steps as the processor's filter (vf_tonemap_protoflix_template.c),
 * from the same tables: clang builds this without Nvidia's maths library, so
 * there is no pow() here, and the tables also give the processor's picture.
 * One thread per 2x2 block of P010 in, NV12 out.
 */

extern "C" {

#define PQ_STEPS   8192
#define OETF_STEPS 65536
#define OOTF_STEPS 16384

enum { MODE_PQ, MODE_HLG, MODE_DOVI };

/* DoviMap (vf_tonemap_protoflix_dovi.h), field for field. */
typedef struct DoviMap {
    float lo[3], hi[3];
    int pieces[3];
    float pivot[3][9];
    int method[3][8];
    float poly[3][8][3];
    int mmr_order[3][8];
    float mmr_const[3][8];
    float mmr[3][8][3][7];
    float m[3][3], off[3];
    float lin[3][3];
} DoviMap;

__device__ static inline float clampf(float x, float lo, float hi)
{
    return __builtin_fminf(__builtin_fmaxf(x, lo), hi);
}

__device__ static inline int index_of(float v, float steps)
{
    return (int)(clampf(v, 0.0f, 1.0f) * steps + 0.5f);
}

#define DOVI_LUT_N 33

/* DoviBuf (vf_tonemap_protoflix_dovi.h): the map, then its table. */
typedef struct DoviBuf {
    DoviMap map;
    float lut[DOVI_LUT_N * DOVI_LUT_N * DOVI_LUT_N][4];
} DoviBuf;

/*
 * Dolby Vision profile 5: the codes reshaped by the RPU, to L'M'S', read from
 * the frame's table (computed by the filter from the RPU's curves, as the
 * Vulkan filter) with trilinear interpolation, instead of evaluating each
 * component's polynomial or MMR at each pixel.
 */
__device__ static inline void dovi(const DoviBuf *b, float y, float cb, float cr, float *lo, float *mo, float *so)
{
    const DoviMap *d = &b->map;
    const float x[3] = {
        clampf((y * 876 + 64) * (1.0f / 1024), d->lo[0], d->hi[0]),
        clampf((cb * 896 + 512) * (1.0f / 1024), d->lo[1], d->hi[1]),
        clampf((cr * 896 + 512) * (1.0f / 1024), d->lo[2], d->hi[2]),
    };
    const int n = DOVI_LUT_N;
    int i[3];
    float w[3];
    for (int c = 0; c < 3; c++) {
        const float f = (x[c] - d->lo[c]) / __builtin_fmaxf(d->hi[c] - d->lo[c], 1e-6f) * (n - 1);
        i[c] = min((int)f, n - 2);
        w[c] = f - i[c];
    }
    const int at = (i[2] * n + i[1]) * n + i[0];
    float o[3];
    for (int c = 0; c < 3; c++) {
        const float c00 = b->lut[at][c] + (b->lut[at + 1][c] - b->lut[at][c]) * w[0];
        const float c10 = b->lut[at + n][c] + (b->lut[at + n + 1][c] - b->lut[at + n][c]) * w[0];
        const float c01 = b->lut[at + n * n][c] + (b->lut[at + n * n + 1][c] - b->lut[at + n * n][c]) * w[0];
        const float c11 = b->lut[at + n * n + n][c] + (b->lut[at + n * n + n + 1][c] - b->lut[at + n * n + n][c]) * w[0];
        const float c0 = c00 + (c10 - c00) * w[1], c1 = c01 + (c11 - c01) * w[1];
        o[c] = c0 + (c1 - c0) * w[2];
    }
    *lo = o[0];
    *mo = o[1];
    *so = o[2];
}

/* Normalised luma and chroma to tone-mapped linear BT.709 RGB in [0, 1]. */
__device__ static inline void map(float y, float cb, float cr, const float *pq, const float *hlg,
                                  const float *ootf, const DoviBuf *dv, float white, int mode,
                                  float *ro, float *go, float *bo)
{
    float r, g, b;
    const int ri = index_of(y + 1.4746f * cr, PQ_STEPS), gi = index_of(y - 0.164553f * cb - 0.571353f * cr, PQ_STEPS),
              bi = index_of(y + 1.8814f * cb, PQ_STEPS);
    if (mode == MODE_DOVI) {
        /* Reshaped, to L'M'S', to linear LMS, to BT.2020 RGB. */
        float l, m, s;
        dovi(dv, y, cb, cr, &l, &m, &s);
        l = pq[index_of(l, PQ_STEPS)];
        m = pq[index_of(m, PQ_STEPS)];
        s = pq[index_of(s, PQ_STEPS)];
        r = __builtin_fmaxf(dv->map.lin[0][0] * l + dv->map.lin[0][1] * m + dv->map.lin[0][2] * s, 0.0f);
        g = __builtin_fmaxf(dv->map.lin[1][0] * l + dv->map.lin[1][1] * m + dv->map.lin[1][2] * s, 0.0f);
        b = __builtin_fmaxf(dv->map.lin[2][0] * l + dv->map.lin[2][1] * m + dv->map.lin[2][2] * s, 0.0f);
    } else if (mode == MODE_HLG) {
        r = hlg[ri];
        g = hlg[gi];
        b = hlg[bi];
        const float f = ootf[index_of(0.2627f * r + 0.6780f * g + 0.0593f * b, OOTF_STEPS)];
        r *= f;
        g *= f;
        b *= f;
    } else {
        r = pq[ri];
        g = pq[gi];
        b = pq[bi];
    }
    const float R =  1.660491f * r - 0.587641f * g - 0.072850f * b;
    const float G = -0.124550f * r + 1.132900f * g - 0.008349f * b;
    const float B = -0.018151f * r - 0.100579f * g + 1.118730f * b;
    const float sig = __builtin_fmaxf(__builtin_fmaxf(R, G), __builtin_fmaxf(B, 1e-6f));
    const float a = 0.15f, b_ = 0.5f, c = 0.1f, d = 0.2f, e = 0.02f, f = 0.3f;
    const float num = sig * (a * sig + c * b_) + d * e;
    const float den = sig * (a * sig + b_) + d * f;
    const float k = (num - (e / f) * den) / (den * white * sig);
    *ro = clampf(R * k, 0.0f, 1.0f);
    *go = clampf(G * k, 0.0f, 1.0f);
    *bo = clampf(B * k, 0.0f, 1.0f);
}

/*
 * One 2x2 block: four luma samples and their chroma pair in (P010: the value
 * in the high ten bits), mapped, written as luma; the chroma of the block from
 * the average of its four colours, in gamma.
 * chroma (as the processor's filter, PLAN-V2.md Q-2): 4:2:0 sited left, each
 * row's chroma is 3/4 of its own sample row and 1/4 of the one on its side,
 * each odd pixel half way to the next sample, in integers first as the
 * processor computes it; the block's chroma is the even pixels' colour,
 * averaged over the two rows.
 */
__global__ void tonemap_protoflix_map(const unsigned short *ly, const unsigned short *luv, int ly_pitch, int luv_pitch,
                                      unsigned char *oy, unsigned char *ouv, int oy_pitch, int ouv_pitch,
                                      int width, int height, const float *pq, const float *hlg, const float *ootf,
                                      const float *oetf, const float *noise, const DoviBuf *dv, float white, int mode,
                                      int chroma, int p010, int dither)
{
    const int bx = blockIdx.x * blockDim.x + threadIdx.x, by = blockIdx.y * blockDim.y + threadIdx.y;
    const int x = 2 * bx, y = 2 * by;
    if (x >= width || y >= height)
        return;
    const int x1 = min(x + 1, width - 1), y1 = min(y + 1, height - 1);
    const float ys = 1.0f / 876, cs = 1.0f / 896;
    const unsigned short *c = luv + by * luv_pitch + 2 * bx;
    const float cb = ((float)(c[0] >> 6) - 512) * cs, cr = ((float)(c[1] >> 6) - 512) * cs;
    const float l[4] = {
        ((float)(ly[y * ly_pitch + x] >> 6) - 64) * ys,  ((float)(ly[y * ly_pitch + x1] >> 6) - 64) * ys,
        ((float)(ly[y1 * ly_pitch + x] >> 6) - 64) * ys, ((float)(ly[y1 * ly_pitch + x1] >> 6) - 64) * ys,
    };
    float pcb[4] = { cb, cb, cb, cb }, pcr[4] = { cr, cr, cr, cr };
    if (chroma) {
        const int cw = (width + 1) >> 1, ch = (height + 1) >> 1;
        const int bx1 = min(bx + 1, cw - 1), byp = max(by - 1, 0), byn = min(by + 1, ch - 1);
        const unsigned short *rows[3] = { luv + byp * luv_pitch, luv + by * luv_pitch, luv + byn * luv_pitch };
        for (int r = 0; r < 2; r++) {
            const unsigned short *o = rows[r ? 2 : 0], *m = rows[1];
            const int su  = 3 * (m[2 * bx] >> 6) + (o[2 * bx] >> 6),         sv  = 3 * (m[2 * bx + 1] >> 6) + (o[2 * bx + 1] >> 6);
            const int sun = 3 * (m[2 * bx1] >> 6) + (o[2 * bx1] >> 6),       svn = 3 * (m[2 * bx1 + 1] >> 6) + (o[2 * bx1 + 1] >> 6);
            pcb[2 * r]     = ((float)su - 2048) * (0.25f * cs);
            pcr[2 * r]     = ((float)sv - 2048) * (0.25f * cs);
            pcb[2 * r + 1] = ((float)(su + sun) - 4096) * (0.125f * cs);
            pcr[2 * r + 1] = ((float)(sv + svn) - 4096) * (0.125f * cs);
        }
    }
    float sr = 0, sg = 0, sb = 0;
    for (int i = 0; i < 4; i++) {
        float r, g, b;
        map(l[i], pcb[i], pcr[i], pq, hlg, ootf, dv, white, mode, &r, &g, &b);
        r = oetf[index_of(r, OETF_STEPS)];
        g = oetf[index_of(g, OETF_STEPS)];
        b = oetf[index_of(b, OETF_STEPS)];
        const int px = i & 1 ? x1 : x, py = i & 2 ? y1 : y;
        const float yv = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        if (p010) /* 10 bits in the high bits: no rounding to 8 bits, so no banding from it */
            ((unsigned short *)(oy + py * oy_pitch))[px] = (unsigned short)((int)(64.5f + 876 * yv) << 6);
        else
            /* dither: the processor's noise at the same place (its put_luma),
             * added before truncation instead of the 0.5 of rounding */
            oy[py * oy_pitch + px] = (unsigned char)(int)((dither ? 16.0f + noise[(py & 63) * 64 + (px & 63)] : 16.5f) + 219 * yv);
        if (!chroma || !(i & 1)) {
            sr += r;
            sg += g;
            sb += b;
        }
    }
    const float w = chroma ? 0.5f : 0.25f;
    const float mr = w * sr, mg = w * sg, mb = w * sb;
    const float yl = 0.2126f * mr + 0.7152f * mg + 0.0722f * mb;
    if (p010) {
        unsigned short *o = (unsigned short *)(ouv + by * ouv_pitch) + 2 * bx;
        o[0] = (unsigned short)((int)clampf(512.5f + (896 / 1.8556f) * (mb - yl), 64, 960.99f) << 6);
        o[1] = (unsigned short)((int)clampf(512.5f + (896 / 1.5748f) * (mr - yl), 64, 960.99f) << 6);
    } else {
        unsigned char *o = ouv + by * ouv_pitch + 2 * bx;
        /* U and V read the noise elsewhere, as the processor does, so that
         * the three planes' noises are not the same */
        const float nu = dither ? noise[((by + 32) & 63) * 64 + ((bx + 32) & 63)] : 0.5f;
        const float nv = dither ? noise[((by + 16) & 63) * 64 + ((bx + 48) & 63)] : 0.5f;
        o[0] = (unsigned char)(int)clampf((128.0f + nu) + (224 / 1.8556f) * (mb - yl), 16, 240.99f);
        o[1] = (unsigned char)(int)clampf((128.0f + nv) + (224 / 1.5748f) * (mr - yl), 16, 240.99f);
    }
}

/*
 * The scene peak's sample, as the processor's measure_slice: every fourth
 * pixel of every fourth row, the strongest R'G'B' channel's PQ code in 1024
 * bins. The sum of the codes, for the mean, is read from the bins on the
 * processor (the same integer): a 64-bit atomic add on one address became a
 * compare-and-swap loop every thread fought for with clang 17 and after on
 * sm_30 (RTX 3050, clang 21: 76 s for 48 4K frames instead of 0.34 s,
 * 2026-12-01).
 */
__global__ void tonemap_protoflix_measure(const unsigned short *ly, const unsigned short *luv, int ly_pitch, int luv_pitch,
                                          int width, int height, unsigned int *hist)
{
    const int x = 4 * (blockIdx.x * blockDim.x + threadIdx.x), y = 4 * (blockIdx.y * blockDim.y + threadIdx.y);
    if (x >= width || y >= height)
        return;
    const int ci = x >> 1;
    const float Y = ((ly[y * ly_pitch + x] >> 6) - 64) / 876.0f;
    const unsigned short *c = luv + (y >> 1) * luv_pitch + 2 * ci;
    const float cb = (c[0] >> 6) / 896.0f - 512 / 896.0f;
    const float cr = (c[1] >> 6) / 896.0f - 512 / 896.0f;
    const float r = Y + 1.4746f * cr, g = Y - 0.164553f * cb - 0.571353f * cr, b = Y + 1.8814f * cb;
    const int m = max(0, min(1023, (int)(__builtin_fmaxf(__builtin_fmaxf(r, g), b) * 1023 + 0.5f)));
    atomicAdd(&hist[m], 1u);
}

}
