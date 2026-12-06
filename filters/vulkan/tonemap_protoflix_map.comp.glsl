/*
 * HDR10 or HLG to SDR through Vulkan, for ProtoFlix: tonemap_protoflix's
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
 * The CUDA kernel's steps (vf_tonemap_protoflix_cuda.cu), from the same
 * tables: one invocation per 2x2 block of P010 in, NV12 out. The images are
 * read and written as unsigned normalised values: P010 holds its ten bits in
 * the high bits of sixteen.
 */

#pragma shader_stage(compute)

#extension GL_EXT_shader_image_load_formatted : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_nonuniform_qualifier : require

layout (local_size_x_id = 253, local_size_y_id = 254, local_size_z_id = 255) in;

#define PQ_STEPS   8192
#define OOTF_STEPS 16384
#define OETF_STEPS 65536
#define PQ_AT      0
#define HLG_AT     (PQ_STEPS + 1)
#define OOTF_AT    (2 * (PQ_STEPS + 1))
#define OETF_AT    (OOTF_AT + OOTF_STEPS + 1)
#define MODE_HLG   1
#define MODE_DOVI  2

layout (set = 0, binding = 0) uniform readonly image2D in_img[];
layout (set = 0, binding = 1) uniform writeonly image2D out_img[];
layout (set = 0, binding = 2, scalar) readonly buffer tables_buf {
    float tables[];
};
/* The frame's Dolby Vision reshaping: DoviMap (vf_tonemap_protoflix_dovi.h),
 * field for field, its arrays flattened. Bound to something else, and not
 * read, when the frame is not profile 5. */
layout (set = 0, binding = 3, scalar) readonly buffer dovi_buf {
    float d_lo[3];
    float d_hi[3];
    int d_pieces[3];
    float d_pivot[27];     /* [3][9] */
    int d_method[24];      /* [3][8] */
    float d_poly[72];      /* [3][8][3] */
    int d_mmr_order[24];   /* [3][8] */
    float d_mmr_const[24]; /* [3][8] */
    float d_mmr[504];      /* [3][8][3][7] */
    float d_m[9];          /* [3][3] */
    float d_off[3];
    float d_lin[9];        /* [3][3] */
};

layout (push_constant, scalar) uniform pushConstants {
    float white;
    int mode;
    int width;
    int height;
    float lin;
    int chroma;
    int p010;
};

int index_of(float v, float steps)
{
    return int(clamp(v, 0.0, 1.0) * steps + 0.5);
}

/*
 * PQ to linear light (lin = 10000 nits: 100, or 100 * 100 / 203 with the
 * scene's peak, libplacebo's unit), and the output's 1/2.4 power,
 * computed rather than read from their tables: on an Intel N100's 24 cores,
 * reading a table at random costs more than two powers (2026-11-28,
 * engine/ffmpeg/README.md). The values are the tables' own, to their step.
 */
float pq_lin(float v)
{
    const float m1 = 0.1593017578125, m2 = 78.84375, c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
    const float p = pow(clamp(v, 0.0, 1.0), 1.0 / m2);
    return lin * pow(max(p - c1, 0.0) / (c2 - c3 * p), 1.0 / m1);
}

vec3 oetf(vec3 c)
{
    return pow(clamp(c, 0.0, 1.0), vec3(1.0 / 2.4));
}

float code10(float v)
{
    return float(uint(v * 65535.0 + 0.5) >> 6);
}

/*
 * Dolby Vision profile 5, as the processor's filter (its dovi()): the codes
 * reshaped by the RPU, each component by the piece of its curve it falls in,
 * a polynomial or an MMR, then to L'M'S'.
 */
vec3 dovi(float y, float cb, float cr)
{
    const float x[3] = float[3](clamp((y * 876.0 + 64.0) * (1.0 / 1024.0), d_lo[0], d_hi[0]),
                                clamp((cb * 896.0 + 512.0) * (1.0 / 1024.0), d_lo[1], d_hi[1]),
                                clamp((cr * 896.0 + 512.0) * (1.0 / 1024.0), d_lo[2], d_hi[2]));
    const float t[7] = float[7](x[0], x[1], x[2], x[0] * x[1], x[0] * x[2], x[1] * x[2], x[0] * x[1] * x[2]);
    float o[3];
    for (int c = 0; c < 3; c++) {
        int i = 0;
        for (int k = 1; k < d_pieces[c]; k++)
            i += x[c] >= d_pivot[c * 9 + k] ? 1 : 0;
        const int at = c * 8 + i;
        float r;
        if (d_method[at] == 0) {
            r = (d_poly[at * 3 + 2] * x[c] + d_poly[at * 3 + 1]) * x[c] + d_poly[at * 3];
        } else {
            float p[7] = t;
            r = d_mmr_const[at];
            for (int j = 0; j < d_mmr_order[at]; j++) {
                for (int k = 0; k < 7; k++)
                    r += d_mmr[(at * 3 + j) * 7 + k] * p[k];
                for (int k = 0; k < 7; k++)
                    p[k] *= t[k];
            }
        }
        o[c] = clamp(r, 0.0, 1.0);
    }
    return vec3(d_m[0] * o[0] + d_m[1] * o[1] + d_m[2] * o[2] - d_off[0],
                d_m[3] * o[0] + d_m[4] * o[1] + d_m[5] * o[2] - d_off[1],
                d_m[6] * o[0] + d_m[7] * o[1] + d_m[8] * o[2] - d_off[2]);
}

/* Normalised luma and chroma to tone-mapped linear BT.709 RGB in [0, 1]. */
vec3 map(float y, float cb, float cr)
{
    const float r_ = y + 1.4746 * cr, g_ = y - 0.164553 * cb - 0.571353 * cr, b_ = y + 1.8814 * cb;
    vec3 c;
    if (mode == MODE_DOVI) {
        /* Reshaped, to L'M'S', to linear LMS, to BT.2020 RGB. */
        const vec3 lms_ = dovi(y, cb, cr);
        const vec3 lms = vec3(pq_lin(lms_.x), pq_lin(lms_.y), pq_lin(lms_.z));
        c = max(vec3(d_lin[0] * lms.x + d_lin[1] * lms.y + d_lin[2] * lms.z,
                     d_lin[3] * lms.x + d_lin[4] * lms.y + d_lin[5] * lms.z,
                     d_lin[6] * lms.x + d_lin[7] * lms.y + d_lin[8] * lms.z), 0.0);
    } else if (mode == MODE_HLG) {
        c = vec3(tables[HLG_AT + index_of(r_, PQ_STEPS)], tables[HLG_AT + index_of(g_, PQ_STEPS)], tables[HLG_AT + index_of(b_, PQ_STEPS)]);
        c *= tables[OOTF_AT + index_of(0.2627 * c.r + 0.6780 * c.g + 0.0593 * c.b, OOTF_STEPS)];
    } else {
        c = vec3(pq_lin(r_), pq_lin(g_), pq_lin(b_));
    }
    const vec3 rgb = vec3( 1.660491 * c.r - 0.587641 * c.g - 0.072850 * c.b,
                          -0.124550 * c.r + 1.132900 * c.g - 0.008349 * c.b,
                          -0.018151 * c.r - 0.100579 * c.g + 1.118730 * c.b);
    const float sig = max(max(rgb.r, rgb.g), max(rgb.b, 1e-6));
    const float a = 0.15, b = 0.5, c_ = 0.1, d = 0.2, e = 0.02, f = 0.3;
    const float num = sig * (a * sig + c_ * b) + d * e;
    const float den = sig * (a * sig + b) + d * f;
    const float k = (num - (e / f) * den) / (den * white * sig);
    return clamp(rgb * k, 0.0, 1.0);
}

void main()
{
    const ivec2 blk = ivec2(gl_GlobalInvocationID.xy);
    const ivec2 p = 2 * blk;
    if (p.x >= width || p.y >= height)
        return;
    const ivec2 p1 = min(p + 1, ivec2(width - 1, height - 1));
    const vec2 uv = imageLoad(in_img[1], blk).rg;
    const float cb = (code10(uv.r) - 512.0) / 896.0, cr = (code10(uv.g) - 512.0) / 896.0;
    float pcb[4] = float[4](cb, cb, cb, cb), pcr[4] = float[4](cr, cr, cr, cr);
    if (chroma != 0) {
        /* As the processor's filter (PLAN-V2.md, Q-2): 4:2:0 sited left,
         * each row 3/4 of its chroma row and 1/4 of the one on its side, odd
         * pixels half way to the next sample, in integer codes first. */
        const ivec2 cmax = ivec2((width + 1) / 2 - 1, (height + 1) / 2 - 1);
        const int bx1 = min(blk.x + 1, cmax.x);
        for (int r = 0; r < 2; r++) {
            const int oy = r == 0 ? max(blk.y - 1, 0) : min(blk.y + 1, cmax.y);
            const vec2 m0 = imageLoad(in_img[1], blk).rg, m1 = imageLoad(in_img[1], ivec2(bx1, blk.y)).rg;
            const vec2 o0 = imageLoad(in_img[1], ivec2(blk.x, oy)).rg, o1 = imageLoad(in_img[1], ivec2(bx1, oy)).rg;
            const float su = 3.0 * code10(m0.r) + code10(o0.r), sv = 3.0 * code10(m0.g) + code10(o0.g);
            const float sun = 3.0 * code10(m1.r) + code10(o1.r), svn = 3.0 * code10(m1.g) + code10(o1.g);
            pcb[2 * r]     = (su - 2048.0) * (0.25 / 896.0);
            pcr[2 * r]     = (sv - 2048.0) * (0.25 / 896.0);
            pcb[2 * r + 1] = (su + sun - 4096.0) * (0.125 / 896.0);
            pcr[2 * r + 1] = (sv + svn - 4096.0) * (0.125 / 896.0);
        }
    }
    vec3 sum = vec3(0.0);
    for (int i = 0; i < 4; i++) {
        const ivec2 q = ivec2((i & 1) != 0 ? p1.x : p.x, (i & 2) != 0 ? p1.y : p.y);
        const float l = (code10(imageLoad(in_img[0], q).r) - 64.0) / 876.0;
        const vec3 c = oetf(map(l, pcb[i], pcr[i]));
        const float yv = dot(c, vec3(0.2126, 0.7152, 0.0722));
        if (p010 != 0) /* 10 bits in the high bits of 16 */
            imageStore(out_img[0], q, vec4(floor(64.5 + 876.0 * yv) * 64.0 / 65535.0));
        else
            imageStore(out_img[0], q, vec4(floor(16.5 + 219.0 * yv) / 255.0));
        if (chroma == 0 || (i & 1) == 0)
            sum += c;
    }
    const vec3 m = (chroma != 0 ? 0.5 : 0.25) * sum;
    const float yl = dot(m, vec3(0.2126, 0.7152, 0.0722));
    if (p010 != 0) {
        const float ocb = floor(clamp(512.5 + (896.0 / 1.8556) * (m.b - yl), 64.0, 960.99));
        const float ocr = floor(clamp(512.5 + (896.0 / 1.5748) * (m.r - yl), 64.0, 960.99));
        imageStore(out_img[1], blk, vec4(ocb * 64.0 / 65535.0, ocr * 64.0 / 65535.0, 0.0, 0.0));
    } else {
        const float ocb = floor(clamp(128.5 + (224.0 / 1.8556) * (m.b - yl), 16.0, 240.99));
        const float ocr = floor(clamp(128.5 + (224.0 / 1.5748) * (m.r - yl), 16.0, 240.99));
        imageStore(out_img[1], blk, vec4(ocb / 255.0, ocr / 255.0, 0.0, 0.0));
    }
}
