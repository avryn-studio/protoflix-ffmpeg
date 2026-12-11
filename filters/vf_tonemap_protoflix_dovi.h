/*
 * Dolby Vision profile 5 for tonemap_protoflix and its card versions.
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
 * One frame's RPU, read once, for the processor's filter and for the cards':
 * the card filters send this very structure with each frame, and their
 * kernels declare it field for field (4-byte fields only: no padding, the
 * same layout in C, CUDA and GLSL's scalar layout).
 */

#ifndef AVFILTER_TONEMAP_PROTOFLIX_DOVI_H
#define AVFILTER_TONEMAP_PROTOFLIX_DOVI_H

#include <string.h>

#include "libavutil/common.h"
#include "libavutil/dovi_meta.h"
#include "libavutil/error.h"
#include "libavutil/frame.h"
#include "libavutil/rational.h"

/* One frame's Dolby Vision reshaping and matrices, in floats. */
typedef struct DoviMap {
    float lo[3], hi[3];          /* the curve's range, per component */
    int pieces[3];               /* num_pivots - 1 */
    float pivot[3][9];
    int method[3][8];            /* 0: polynomial, 1: MMR */
    float poly[3][8][3];
    int mmr_order[3][8];
    float mmr_const[3][8];
    float mmr[3][8][3][7];
    float m[3][3], off[3];       /* reshaped IPT to L'M'S': m * x - off */
    float lin[3][3];             /* linear LMS to BT.2020 RGB */
} DoviMap;

/*
 * The frame's RPU, as libplacebo maps FFmpeg's (pl_map_dovi_metadata):
 * pivots over 2^bl_bit_depth, coefficients over 2^coef_log2_denom, the
 * matrices as they are. LMS to BT.2020 RGB is libplacebo's dovi_lms2rgb
 * times the RPU's rgb_to_lms matrix. Its source peak, as a PQ code in [0, 1].
 */
static inline int tonemap_protoflix_dovi_map(DoviMap *d, const AVDOVIMetadata *md, double *peak_code)
{
    static const double lms2rgb[3][3] = {
        {  3.06441879, -2.16597676,  0.10155818 },
        { -0.65612108,  1.78554118, -0.12943749 },
        {  0.01736321, -0.04725154,  1.03004253 },
    };
    const AVDOVIRpuDataHeader *h = av_dovi_get_header(md);
    const AVDOVIDataMapping *map = av_dovi_get_mapping(md);
    const AVDOVIColorMetadata *col = av_dovi_get_color(md);
    const double ps = 1.0 / (1 << h->bl_bit_depth), cs = 1.0 / (1ll << h->coef_log2_denom);

    memset(d, 0, sizeof(*d));
    for (int c = 0; c < 3; c++) {
        const AVDOVIReshapingCurve *cv = &map->curves[c];
        if (cv->num_pivots < 2 || cv->num_pivots > 9)
            return AVERROR_INVALIDDATA;
        d->pieces[c] = cv->num_pivots - 1;
        for (int i = 0; i < cv->num_pivots; i++)
            d->pivot[c][i] = cv->pivots[i] * ps;
        d->lo[c] = d->pivot[c][0];
        d->hi[c] = d->pivot[c][cv->num_pivots - 1];
        for (int i = 0; i < d->pieces[c]; i++) {
            d->method[c][i] = cv->mapping_idc[i] == AV_DOVI_MAPPING_MMR;
            if (!d->method[c][i]) {
                for (int k = 0; k <= FFMIN(cv->poly_order[i], 2); k++)
                    d->poly[c][i][k] = cv->poly_coef[i][k] * cs;
            } else {
                d->mmr_order[c][i] = av_clip(cv->mmr_order[i], 1, 3);
                d->mmr_const[c][i] = cv->mmr_constant[i] * cs;
                for (int j = 0; j < d->mmr_order[c][i]; j++)
                    for (int k = 0; k < 7; k++)
                        d->mmr[c][i][j][k] = cv->mmr_coef[i][j][k] * cs;
            }
        }
    }
    for (int i = 0; i < 3; i++) {
        double off = 0;
        for (int j = 0; j < 3; j++) {
            d->m[i][j] = av_q2d(col->ycc_to_rgb_matrix[3 * i + j]);
            off += d->m[i][j] * av_q2d(col->ycc_to_rgb_offset[j]);
        }
        d->off[i] = off;
    }
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            double v = 0;
            for (int k = 0; k < 3; k++)
                v += lms2rgb[i][k] * av_q2d(col->rgb_to_lms_matrix[3 * k + j]);
            d->lin[i][j] = v;
        }
    *peak_code = col->source_max_pq / 4095.0;
    return 0;
}

/* Profile 5 says its picture is IPT, or nothing; profile 8's BT.2020 base is
 * HDR10, and is mapped as such. A picture that says nothing (a remux without
 * VUI) is profile 5 only if its RPU says so too: vdr_rpu_profile 0, as
 * FFmpeg's ff_dovi_guess_profile_hevc reads it; profiles 4, 7 and 8 (and
 * AV1's 10.1 and 10.4) have 1. */
static inline int tonemap_protoflix_is_dovi5(const AVFrame *in)
{
    const AVFrameSideData *sd = av_frame_get_side_data(in, AV_FRAME_DATA_DOVI_METADATA);
    if (!sd)
        return 0;
    if (in->colorspace == AVCOL_SPC_IPT_C2)
        return 1;
    return in->colorspace == AVCOL_SPC_UNSPECIFIED &&
           av_dovi_get_header((const AVDOVIMetadata *)sd->data)->vdr_rpu_profile == 0;
}

/*
 * Dolby Vision profile 5's reshaping, as a table: the reshaped L'M'S' at
 * DOVI_LUT_N points of each component's range [lo, hi], computed by the
 * filter once for each new RPU and read by the card with trilinear
 * interpolation (the Vulkan and CUDA filters). The curves evaluated at each
 * pixel took an Intel N100's render engine a third of the chain's time (6 s
 * of 30 s of 4K60 film), whether their coefficients were read from the
 * buffer or from shared memory (2026-12-10, engine/ffmpeg/README.md). It
 * follows the DoviMap in the same buffer, as vec4s.
 */
#define DOVI_LUT_N 33

typedef struct DoviBuf {
    DoviMap map;
    float lut[DOVI_LUT_N * DOVI_LUT_N * DOVI_LUT_N][4];
} DoviBuf;

/* The cards' former dovi(), in floats: reshaped code values x (each
 * within its [lo, hi]) to L'M'S'. */
static inline void tonemap_protoflix_dovi_eval(const DoviMap *d, const float x[3], float out[3])
{
    const float t[7] = { x[0], x[1], x[2], x[0] * x[1], x[0] * x[2], x[1] * x[2], x[0] * x[1] * x[2] };
    float o[3];
    for (int c = 0; c < 3; c++) {
        int i = 0;
        for (int k = 1; k < d->pieces[c]; k++)
            i += x[c] >= d->pivot[c][k];
        float r;
        if (!d->method[c][i]) {
            r = (d->poly[c][i][2] * x[c] + d->poly[c][i][1]) * x[c] + d->poly[c][i][0];
        } else {
            float pw[7];
            memcpy(pw, t, sizeof(pw));
            r = d->mmr_const[c][i];
            for (int j = 0; j < d->mmr_order[c][i]; j++) {
                for (int k = 0; k < 7; k++)
                    r += d->mmr[c][i][j][k] * pw[k];
                for (int k = 0; k < 7; k++)
                    pw[k] *= t[k];
            }
        }
        o[c] = av_clipf(r, 0.0f, 1.0f);
    }
    for (int i = 0; i < 3; i++)
        out[i] = d->m[i][0] * o[0] + d->m[i][1] * o[1] + d->m[i][2] * o[2] - d->off[i];
}

static inline void tonemap_protoflix_dovi_fill(DoviBuf *b, const DoviMap *d)
{
    const int n = DOVI_LUT_N;
    b->map = *d;
    for (int k2 = 0; k2 < n; k2++)
        for (int k1 = 0; k1 < n; k1++)
            for (int k0 = 0; k0 < n; k0++) {
                const float x[3] = {
                    d->lo[0] + (d->hi[0] - d->lo[0]) * k0 / (n - 1),
                    d->lo[1] + (d->hi[1] - d->lo[1]) * k1 / (n - 1),
                    d->lo[2] + (d->hi[2] - d->lo[2]) * k2 / (n - 1),
                };
                float *v = b->lut[(k2 * n + k1) * n + k0];
                tonemap_protoflix_dovi_eval(d, x, v);
                v[3] = 0;
            }
}

#endif /* AVFILTER_TONEMAP_PROTOFLIX_DOVI_H */
