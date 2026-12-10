/*
 * HDR10 or HLG to SDR through Vulkan, for ProtoFlix.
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
 * tonemap_protoflix (vf_tonemap_protoflix.c) through Vulkan: P010 in, NV12
 * BT.709 limited range out, both as Vulkan frames, so that the card's
 * decoder, scale_vulkan, this and its encoder keep the picture in the card's
 * memory. As tonemap_protoflix_cuda: the same curve from the same tables, and
 * the same scene peak, each frame's sample counted on the card in 1024 bins,
 * read back, and the peak smoothed here. PQ, HLG, and Dolby Vision profile 5,
 * reshaped by each frame's RPU as the processor's filter does it, through a
 * table computed here from its curves (DoviBuf, within 58 dB of evaluating
 * them at each pixel), its peak the RPU's. The shaders are compiled to SPIR-V when
 * FFmpeg is built (vulkan/tonemap_protoflix_*.comp.glsl).
 *
 * On a laptop's AMD iGPU (Vega, Mesa's RADV), 4K HDR10 to 1080p: the
 * processor's filter took 22 s of processor a minute of film, and VA-API
 * frames cannot be shared with Vulkan there (engine/ffmpeg/README.md).
 */

#include <math.h>
#include <string.h>

#include "libavutil/common.h"
#include "libavutil/hwcontext.h"
#include "libavutil/hwcontext_vulkan.h"
#include "libavutil/dovi_meta.h"
#include "libavutil/mastering_display_metadata.h"
#include "libavutil/mem.h"
#include "libavutil/opt.h"
#include "libavutil/pixdesc.h"

#include "colorspace.h"
#include "filters.h"
#include "formats.h"
#include "video.h"
#include "vulkan_filter.h"
#include "vf_tonemap_protoflix_dovi.h"

extern const unsigned char ff_tonemap_protoflix_map_comp_spv_data[];
extern const unsigned int ff_tonemap_protoflix_map_comp_spv_len;
extern const unsigned char ff_tonemap_protoflix_measure_comp_spv_data[];
extern const unsigned int ff_tonemap_protoflix_measure_comp_spv_len;

#define PQ_STEPS   8192
#define OETF_STEPS 65536
#define OOTF_STEPS 16384
#define DYN_DECAY  20.0
#define DYN_CUT    0.08
#define DYN_UNIT   203.0   /* nits at 1.0 in Hable's input with dynamic=1, else 100 (as the CPU filter) */
#define HLG_PEAK   1000.0
#define BINS       1024

enum { TRC_AUTO, TRC_PQ, TRC_HLG, TRC_DOVI };
enum { MODE_PQ, MODE_HLG, MODE_DOVI };

/* The shaders' push constants: the same block in both. */
typedef struct PushConst {
    float white;
    int32_t mode;
    int32_t width;
    int32_t height;
    float lin;             /* pq_lin's value at 10000 nits: 100, or 100 * 100 / DYN_UNIT */
    int32_t chroma;        /* as the processor's filter: interpolated, sited left */
    int32_t p010;          /* 10-bit SDR out (PLAN-V2.md, Q-10) */
} PushConst;

typedef struct TonemapProtoFlixVulkanContext {
    FFVulkanContext vkctx; /* first: ff_vk_filter_* take the context as this */

    double peak;           /* nits; 0: the frame's own */
    int trc;
    int dynamic;
    double min_peak;
    double built_unit;     /* unit the white was computed for */
    int vaapi_out;
    int chroma;
    int p010;

    int initialized;
    FFVkExecPool e;
    AVVulkanDeviceQueueFamily *qf;
    FFVulkanShader map, measure;
    FFVkBuffer tables, hist[2];
    uint32_t *hist_mem[2]; /* sum, then the bins: mapped for good */
    /* The measure still running on the card, read with the next frame: each
     * frame takes the previous one's peak, already counted, rather than
     * waiting for its own (12 % of the whole chain on an Intel N100,
     * 2026-11-28). The peak is smoothed over some twenty frames anyway; a
     * cut is seen one frame late. */
    FFVkExecContext *pending;
    int pending_idx, next_idx;
    unsigned pending_n;
    /* The input's frames, held until the executions that still use some are
     * freed: the filter before may be freed first, its frames context with
     * it, and a frame given back after that crashed FFmpeg at the end. */
    AVBufferRef *in_frames;
    /* Each profile 5 frame's DoviMap, in a buffer of its own: the card may
     * still read the previous frame's while this one is written. */
    AVRefStructPool *dovi_pool;
    /* The buffer last filled, and the DoviMap it was filled from: a frame
     * whose reshaping is the same (most of a scene's) reads it again, its
     * table not computed twice. */
    FFVkBuffer *dovi_last;
    DoviMap dovi_last_map;
    /* vaapi_out: the frame written last, given on once the next one is on the
     * card, so that the card writes a frame while the decoder reads the next
     * one (waiting for each frame took 10 % of the chain on an Intel N100,
     * 2026-11-29). The same pictures, one frame later. */
    AVFrame *held;
    FFVkExecContext *held_exec;

    PushConst pc;
    double built_for;
    int dyn_started;
    double dyn_log, dyn_avg;
} TonemapProtoFlixVulkanContext;

/*
 * Dolby Vision profile 5's reshaping, as a table: the reshaped L'M'S' at
 * DOVI_LUT_N points of each component's range [lo, hi], computed here once
 * for each new RPU and read by the card with trilinear interpolation. The
 * curves evaluated at each pixel took an Intel N100's render engine a third
 * of the chain's time (6 s of 30 s of 4K60 film), whether their coefficients
 * were read from the buffer or from shared memory (2026-12-10,
 * engine/ffmpeg/README.md). It follows the DoviMap in the same buffer, as
 * vec4s.
 */
#define DOVI_LUT_N 33

typedef struct DoviBuf {
    DoviMap map;
    float lut[DOVI_LUT_N * DOVI_LUT_N * DOVI_LUT_N][4];
} DoviBuf;

/* The shader's former dovi(), in floats: reshaped code values x (each
 * within its [lo, hi]) to L'M'S'. */
static void dovi_eval(const DoviMap *d, const float x[3], float out[3])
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

static void dovi_fill(DoviBuf *b, const DoviMap *d)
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
                dovi_eval(d, x, v);
                v[3] = 0;
            }
}

static double pq_to_linear(double v)
{
    const double m1 = 2610.0 / 16384, m2 = 2523.0 / 4096 * 128;
    const double c1 = 3424.0 / 4096, c2 = 2413.0 / 4096 * 32, c3 = 2392.0 / 4096 * 32;
    double p = pow(v, 1 / m2);
    return 100 * pow(FFMAX(p - c1, 0) / (c2 - c3 * p), 1 / m1);
}

static double hlg_to_scene(double v)
{
    const double a = 0.17883277, b = 1 - 4 * a, c = 0.5 - a * log(4 * a);
    return v <= 0.5 ? v * v / 3 : (exp((v - c) / a) + b) / 12;
}

static float hable(float x)
{
    const float a = 0.15f, b = 0.5f, c = 0.1f, d = 0.2f, e = 0.02f, f = 0.3f;
    return (x * (a * x + c * b) + d * e) / (x * (a * x + b) + d * f) - e / f;
}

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
 * A buffer the processor writes or reads, in the card's own memory when the
 * processor can reach it (an iGPU's memory, or a card's resizable BAR), else
 * in the processor's.
 */
static int host_buffer(FFVulkanContext *vkctx, FFVkBuffer *buf, size_t size, uint8_t **mem)
{
    const VkMemoryPropertyFlagBits host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    int err = ff_vk_create_buf(vkctx, buf, size, NULL, NULL, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                               host | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (err < 0)
        err = ff_vk_create_buf(vkctx, buf, size, NULL, NULL, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, host);
    if (err < 0)
        return err;
    return ff_vk_map_buffer(vkctx, buf, mem, 0);
}

/* The processor's tables, written once. */
static int make_tables(AVFilterContext *ctx)
{
    TonemapProtoFlixVulkanContext *s = ctx->priv;
    const size_t npq = PQ_STEPS + 1, nootf = OOTF_STEPS + 1, noetf = OETF_STEPS + 1;
    uint8_t *mem;
    float *h;
    int err = host_buffer(&s->vkctx, &s->tables, (2 * npq + nootf + noetf) * sizeof(float), &mem);
    if (err < 0)
        return err;
    h = (float *)mem;
    for (size_t i = 0; i < npq; i++) {
        h[i] = pq_to_linear((double)i / PQ_STEPS);
        h[npq + i] = hlg_to_scene((double)i / PQ_STEPS);
    }
    for (size_t i = 0; i < nootf; i++)
        h[2 * npq + i] = HLG_PEAK / 100 * pow((double)i / OOTF_STEPS, 0.2);
    for (size_t i = 0; i < noetf; i++)
        h[2 * npq + nootf + i] = pow((double)i / OETF_STEPS, 1 / 2.4);
    return ff_vk_unmap_buffer(&s->vkctx, &s->tables, 1);
}

static int load_shader(AVFilterContext *ctx, FFVulkanShader *shd, const FFVulkanDescriptorSetBinding *desc, int nb,
                       const unsigned char *spv, unsigned int len)
{
    TonemapProtoFlixVulkanContext *s = ctx->priv;
    int err;
    ff_vk_shader_load(shd, VK_SHADER_STAGE_COMPUTE_BIT, NULL, (uint32_t[]) { 16, 16, 1 }, 0);
    ff_vk_shader_add_push_const(shd, 0, sizeof(PushConst), VK_SHADER_STAGE_COMPUTE_BIT);
    ff_vk_shader_add_descriptor_set(&s->vkctx, shd, desc, nb, 0);
    if ((err = ff_vk_shader_link(&s->vkctx, shd, spv, len, "main")) < 0)
        return err;
    return ff_vk_shader_register_exec(&s->vkctx, &s->e, shd);
}

static av_cold int init_filter(AVFilterContext *ctx)
{
    TonemapProtoFlixVulkanContext *s = ctx->priv;
    FFVulkanContext *vkctx = &s->vkctx;
    uint8_t *mem;
    int err;

    s->qf = ff_vk_qf_find(vkctx, VK_QUEUE_COMPUTE_BIT, 0);
    if (!s->qf) {
        av_log(ctx, AV_LOG_ERROR, "Device has no compute queues\n");
        return AVERROR(ENOTSUP);
    }
    RET(ff_vk_exec_pool_init(vkctx, s->qf, &s->e, s->qf->num * 4, 0, 0, 0, NULL));

    {
        const FFVulkanDescriptorSetBinding desc[] = {
            { .type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,  .stages = VK_SHADER_STAGE_COMPUTE_BIT, .elems = 2 }, /* in_img */
            { .type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,  .stages = VK_SHADER_STAGE_COMPUTE_BIT, .elems = 2 }, /* out_img */
            { .type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .stages = VK_SHADER_STAGE_COMPUTE_BIT },             /* tables */
            { .type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .stages = VK_SHADER_STAGE_COMPUTE_BIT },             /* dovi */
        };
        RET(load_shader(ctx, &s->map, desc, FF_ARRAY_ELEMS(desc), ff_tonemap_protoflix_map_comp_spv_data,
                        ff_tonemap_protoflix_map_comp_spv_len));
    }
    {
        const FFVulkanDescriptorSetBinding desc[] = {
            { .type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,  .stages = VK_SHADER_STAGE_COMPUTE_BIT, .elems = 2 }, /* in_img */
            { .type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .stages = VK_SHADER_STAGE_COMPUTE_BIT },             /* hist */
        };
        RET(load_shader(ctx, &s->measure, desc, FF_ARRAY_ELEMS(desc), ff_tonemap_protoflix_measure_comp_spv_data,
                        ff_tonemap_protoflix_measure_comp_spv_len));
    }
    RET(make_tables(ctx));
    for (int i = 0; i < 2; i++) {
        RET(host_buffer(vkctx, &s->hist[i], (1 + BINS) * sizeof(uint32_t), &mem));
        s->hist_mem[i] = (uint32_t *)mem;
        memset(s->hist_mem[i], 0, (1 + BINS) * sizeof(uint32_t));
    }
    s->initialized = 1;
    return 0;

fail:
    return err;
}

/* The input's views on a started execution, the input made readable by
 * shaders. Since FFmpeg 9.1, an execution is discarded (ff_vk_exec_discard)
 * only once started, and not after its submission failed: the callers start
 * it themselves. */
static int start(AVFilterContext *ctx, FFVkExecContext *exec, FFVulkanShader *shd, AVFrame *in,
                 VkImageMemoryBarrier2 *bar, int *nb_bar)
{
    TonemapProtoFlixVulkanContext *s = ctx->priv;
    VkImageView views[AV_NUM_DATA_POINTERS];
    int err;
    RET(ff_vk_exec_add_dep_frame(&s->vkctx, exec, in, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                 VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT));
    RET(ff_vk_create_imageviews(&s->vkctx, exec, views, in, FF_VK_REP_FLOAT));
    ff_vk_shader_update_img_array(&s->vkctx, exec, shd, in, views, 0, 0, VK_IMAGE_LAYOUT_GENERAL, VK_NULL_HANDLE);
    ff_vk_frame_barrier(&s->vkctx, exec, in, bar, nb_bar, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL,
                        VK_QUEUE_FAMILY_IGNORED);
    return 0;
fail:
    return err;
}

/* The measure of one frame's sample, read by measure_read: started on the
 * card into histogram idx, not waited for (pending). */
static int measure_start(AVFilterContext *ctx, AVFrame *in, int idx)
{
    TonemapProtoFlixVulkanContext *s = ctx->priv;
    FFVulkanContext *vkctx = &s->vkctx;
    FFVulkanFunctions *vk = &vkctx->vkfn;
    FFVkExecContext *exec = ff_vk_exec_get(vkctx, &s->e);
    FFVkBuffer *hist = &s->hist[idx];
    VkImageMemoryBarrier2 bar[8];
    VkBufferMemoryBarrier2 buf_bar;
    int nb_bar = 0, err;
    const int sx = (in->width + 3) / 4, sy = (in->height + 3) / 4;

    if ((err = ff_vk_exec_start(vkctx, exec)) < 0)
        return err;
    RET(start(ctx, exec, &s->measure, in, bar, &nb_bar));
    RET(ff_vk_shader_update_desc_buffer(vkctx, exec, &s->measure, 0, 1, 0, hist, 0, hist->size,
                                        VK_FORMAT_UNDEFINED));
    ff_vk_exec_bind_shader(vkctx, exec, &s->measure);
    ff_vk_shader_update_push_const(vkctx, exec, &s->measure, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(s->pc), &s->pc);
    vk->CmdPipelineBarrier2(exec->buf, &(VkDependencyInfo) {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .pImageMemoryBarriers = bar,
        .imageMemoryBarrierCount = nb_bar,
    });
    vk->CmdDispatch(exec->buf, FFALIGN(sx, s->measure.lg_size[0]) / s->measure.lg_size[0],
                    FFALIGN(sy, s->measure.lg_size[1]) / s->measure.lg_size[1], 1);
    ff_vk_buf_barrier(buf_bar, hist, COMPUTE_SHADER_BIT, SHADER_STORAGE_WRITE_BIT, NONE,
                      HOST_BIT, HOST_READ_BIT, NONE, 0, hist->size);
    vk->CmdPipelineBarrier2(exec->buf, &(VkDependencyInfo) {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .pBufferMemoryBarriers = &buf_bar,
        .bufferMemoryBarrierCount = 1,
    });
    if ((err = ff_vk_exec_submit(vkctx, exec)) < 0)
        return err;
    s->pending = exec;
    s->pending_idx = idx;
    s->pending_n = sx * sy;
    return 0;

fail:
    ff_vk_exec_discard(vkctx, exec);
    return err;
}

/* The pending measure's peak and average, as PQ codes: the 99.9th
 * percentile of the strongest channel over the sample, and its mean code.
 * Waits for the card if it has not finished. */
static void measure_read(AVFilterContext *ctx, double *peak_code, double *avg_code)
{
    TonemapProtoFlixVulkanContext *s = ctx->priv;
    uint32_t *h = s->hist_mem[s->pending_idx];
    const unsigned n = s->pending_n;

    ff_vk_exec_wait(&s->vkctx, s->pending);
    s->pending = NULL;
    *avg_code = n ? h[0] / (1023.0 * n) : 0;
    *peak_code = 0;
    for (unsigned i = BINS - 1, above = 0; n && i > 0; i--) {
        above += h[1 + i];
        if (above * 1000ull > n) {
            *peak_code = i / 1023.0;
            break;
        }
    }
    memset(h, 0, (1 + BINS) * sizeof(uint32_t));
}

/* dovi: this frame's DoviMap, NULL when it is not profile 5. *done: the
 * execution writing out, to wait for before VAAPI reads it (vaapi_out). */
static int map(AVFilterContext *ctx, AVFrame *out, AVFrame *in, const DoviMap *dovi, FFVkExecContext **done)
{
    TonemapProtoFlixVulkanContext *s = ctx->priv;
    FFVulkanContext *vkctx = &s->vkctx;
    FFVulkanFunctions *vk = &vkctx->vkfn;
    FFVkExecContext *exec = ff_vk_exec_get(vkctx, &s->e);
    VkImageView views[AV_NUM_DATA_POINTERS];
    VkImageMemoryBarrier2 bar[8];
    FFVkBuffer *dovi_ref = NULL;
    FFVkBuffer *dovi_buf = &s->tables; /* bound, not read, without profile 5 */
    int nb_bar = 0, err;

    if (dovi && s->dovi_last && !memcmp(dovi, &s->dovi_last_map, sizeof(*dovi))) {
        dovi_ref = av_refstruct_ref(s->dovi_last); /* the same reshaping: its table */
        dovi_buf = dovi_ref;
    } else if (dovi) {
        err = ff_vk_get_pooled_buffer(vkctx, &s->dovi_pool, &dovi_ref, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, NULL,
                                      sizeof(DoviBuf), VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                      VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (err < 0)
            return err;
        dovi_buf = dovi_ref;
        dovi_fill((DoviBuf *)dovi_buf->mapped_mem, dovi);
        /* Never written again: a buffer goes back to the pool once neither
         * this nor an execution holds it. */
        av_refstruct_unref(&s->dovi_last);
        s->dovi_last = av_refstruct_ref(dovi_ref);
        s->dovi_last_map = *dovi;
    }
    if ((err = ff_vk_exec_start(vkctx, exec)) < 0) {
        av_refstruct_unref(&dovi_ref);
        return err;
    }
    if (dovi_ref) {
        /* Given to the execution: given back to the pool when the card is
         * done with it. dovi_buf stays valid until then. */
        ff_vk_exec_move_dep_refstruct(vkctx, exec, &dovi_ref);
    }
    RET(start(ctx, exec, &s->map, in, bar, &nb_bar));
    RET(ff_vk_shader_update_desc_buffer(vkctx, exec, &s->map, 0, 3, 0, dovi_buf, 0, dovi ? sizeof(DoviBuf) : dovi_buf->size,
                                        VK_FORMAT_UNDEFINED));
    RET(ff_vk_exec_add_dep_frame(vkctx, exec, out, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                 VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT));
    RET(ff_vk_create_imageviews(vkctx, exec, views, out, FF_VK_REP_FLOAT));
    ff_vk_shader_update_img_array(vkctx, exec, &s->map, out, views, 0, 1, VK_IMAGE_LAYOUT_GENERAL, VK_NULL_HANDLE);
    RET(ff_vk_shader_update_desc_buffer(vkctx, exec, &s->map, 0, 2, 0, &s->tables, 0, s->tables.size,
                                        VK_FORMAT_UNDEFINED));
    ff_vk_exec_bind_shader(vkctx, exec, &s->map);
    ff_vk_shader_update_push_const(vkctx, exec, &s->map, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(s->pc), &s->pc);
    ff_vk_frame_barrier(vkctx, exec, out, bar, &nb_bar, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL,
                        VK_QUEUE_FAMILY_IGNORED);
    vk->CmdPipelineBarrier2(exec->buf, &(VkDependencyInfo) {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .pImageMemoryBarriers = bar,
        .imageMemoryBarrierCount = nb_bar,
    });
    vk->CmdDispatch(exec->buf, FFALIGN((in->width + 1) / 2, s->map.lg_size[0]) / s->map.lg_size[0],
                    FFALIGN((in->height + 1) / 2, s->map.lg_size[1]) / s->map.lg_size[1], 1);
    if ((err = ff_vk_exec_submit(vkctx, exec)) < 0)
        return err;
    /* vaapi_out: VAAPI's encoder reads the surface next, outside Vulkan's
     * own synchronisation: waited for before the frame is given on (hold). */
    *done = exec;
    return 0;

fail:
    ff_vk_exec_discard(vkctx, exec);
    return err;
}

/* vaapi_out: keeps out, and gives on the frame held before, its writing done. */
static int hold(AVFilterContext *ctx, AVFrame *out, FFVkExecContext *exec)
{
    TonemapProtoFlixVulkanContext *s = ctx->priv;
    AVFrame *prev = s->held;
    FFVkExecContext *prev_exec = s->held_exec;
    s->held = out;
    s->held_exec = exec;
    if (!prev)
        return 0;
    ff_vk_exec_wait(&s->vkctx, prev_exec);
    return ff_filter_frame(ctx->outputs[0], prev);
}

/* At the end of the input, the frame still held. */
static int request_frame(AVFilterLink *outlink)
{
    AVFilterContext *ctx = outlink->src;
    TonemapProtoFlixVulkanContext *s = ctx->priv;
    int ret = ff_request_frame(ctx->inputs[0]);
    if (ret == AVERROR_EOF && s->held) {
        AVFrame *last = s->held;
        int err;
        s->held = NULL;
        ff_vk_exec_wait(&s->vkctx, s->held_exec);
        if ((err = ff_filter_frame(outlink, last)) < 0)
            return err;
    }
    return ret;
}

static int filter_frame(AVFilterLink *link, AVFrame *in)
{
    AVFilterContext *ctx = link->dst;
    TonemapProtoFlixVulkanContext *s = ctx->priv;
    AVFilterLink *outlink = ctx->outputs[0];
    AVFrame *out = NULL;
    double peak = s->peak, dovi_peak = 0;
    FFVkExecContext *written = NULL;
    int is_hlg, is_dovi, err;
    DoviMap dovi;

    const AVFrameSideData *dv = av_frame_get_side_data(in, AV_FRAME_DATA_DOVI_METADATA);
    is_hlg = s->trc == TRC_HLG || (s->trc == TRC_AUTO && in->color_trc == AVCOL_TRC_ARIB_STD_B67);
    is_dovi = !is_hlg && dv && (s->trc == TRC_DOVI || (s->trc == TRC_AUTO && tonemap_protoflix_is_dovi5(in)));
    if (s->trc == TRC_DOVI && !dv) {
        av_log(ctx, AV_LOG_ERROR, "trc=dovi on a frame without Dolby Vision metadata\n");
        av_frame_free(&in);
        return AVERROR_INVALIDDATA;
    }
    if (is_dovi) {
        double code;
        if ((err = tonemap_protoflix_dovi_map(&dovi, (const AVDOVIMetadata *)dv->data, &code)) < 0) {
            av_log(ctx, AV_LOG_ERROR, "unreadable Dolby Vision mapping\n");
            goto fail;
        }
        dovi_peak = pq_to_linear(code) * 100;
    }
    if (!s->initialized)
        RET(init_filter(ctx));
    s->pc.mode = is_dovi ? MODE_DOVI : is_hlg ? MODE_HLG : MODE_PQ;
    s->pc.lin = 100 * 100 / (s->dynamic ? DYN_UNIT : 100);
    s->pc.chroma = s->chroma;
    s->pc.p010 = s->p010;
    s->pc.width = in->width;
    s->pc.height = in->height;

    if (!peak && is_dovi)
        peak = dovi_peak; /* the RPU's source display */
    else if (!peak && is_hlg)
        peak = HLG_PEAK;
    else if (!peak)
        peak = ff_determine_signal_peak(in) * 100;
    if (s->dynamic && is_dovi) {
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
    } else if (s->dynamic && !is_hlg) {
        const double top = s->peak ? s->peak : stated_peak(in) ? stated_peak(in) : 10000;
        double code, avg;
        const int had = s->pending != NULL;
        if (had)
            measure_read(ctx, &code, &avg); /* the previous frame's */
        RET(measure_start(ctx, in, s->next_idx));
        s->next_idx ^= 1;
        if (!had)
            measure_read(ctx, &code, &avg); /* the first frame waits for its own */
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
        /* HLG reads its own curve, in units of 100 nits; with the scene's peak,
         * PQ and Dolby Vision are in libplacebo's unit, as in the CPU filter. */
        const double unit = is_hlg || !s->dynamic ? 100 : DYN_UNIT;
        if (peak != s->built_for || unit != s->built_unit) {
            s->pc.white = hable(peak / unit);
            s->built_for = peak;
            s->built_unit = unit;
        }
    }

    out = ff_get_video_buffer(outlink, outlink->w, outlink->h);
    if (!out) {
        err = AVERROR(ENOMEM);
        goto fail;
    }
    RET(map(ctx, out, in, is_dovi ? &dovi : NULL, &written));
    RET(av_frame_copy_props(out, in));
    out->color_trc       = AVCOL_TRC_BT709;
    out->color_primaries = AVCOL_PRI_BT709;
    out->colorspace      = AVCOL_SPC_BT709;
    out->color_range     = AVCOL_RANGE_MPEG;
    av_frame_remove_side_data(out, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
    av_frame_remove_side_data(out, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);
    av_frame_remove_side_data(out, AV_FRAME_DATA_DOVI_METADATA);
    av_frame_remove_side_data(out, AV_FRAME_DATA_DOVI_RPU_BUFFER);
    if (s->dynamic) {
        char v[16];
        snprintf(v, sizeof(v), "%.0f", peak);
        av_dict_set(&out->metadata, "lavfi.tonemap_protoflix.peak", v, 0);
    }
    av_frame_free(&in);
    if (s->vaapi_out)
        return hold(ctx, out, written);
    return ff_filter_frame(outlink, out);

fail:
    av_frame_free(&in);
    av_frame_free(&out);
    return err;
}

/*
 * vaapi_out: the pictures are written into VAAPI surfaces, seen by Vulkan
 * (frames derived from a VAAPI frames context), so that hwmap gives VAAPI's
 * encoder the very surfaces, without the copy through memory: on an Intel
 * N100, the copy took a quarter of the chain's time (2026-11-28). The VAAPI
 * device is the one Vulkan was derived from.
 */
static void no_lock(AVHWFramesContext *fc, AVVkFrame *vkf)
{
}

static int config_vaapi_out(AVFilterLink *outlink)
{
    AVFilterContext *ctx = outlink->src;
    TonemapProtoFlixVulkanContext *s = ctx->priv;
    FilterLink *l = ff_filter_link(outlink);
    AVBufferRef *va_dev = NULL, *va_frames = NULL, *vk_frames = NULL;
    AVHWFramesContext *f;
    int err;

    {
        /* The VAAPI device under the input's Vulkan one (hwmap from VAAPI),
         * or under the filter's. */
        const AVHWFramesContext *in = (const AVHWFramesContext *)s->vkctx.input_frames_ref->data;
        AVBufferRef *cand[] = { in->device_ref, s->vkctx.device_ref, ctx->hw_device_ctx };
        err = AVERROR(ENODEV);
        for (int i = 0; i < FF_ARRAY_ELEMS(cand) && err < 0; i++)
            if (cand[i])
                err = av_hwdevice_ctx_create_derived(&va_dev, AV_HWDEVICE_TYPE_VAAPI, cand[i], 0);
        if (err < 0) {
            av_log(ctx, AV_LOG_ERROR, "vaapi_out: no VAAPI device under this Vulkan one\n");
            return err;
        }
    }
    va_frames = av_hwframe_ctx_alloc(va_dev);
    av_buffer_unref(&va_dev);
    if (!va_frames)
        return AVERROR(ENOMEM);
    f = (AVHWFramesContext *)va_frames->data;
    f->format = AV_PIX_FMT_VAAPI;
    f->sw_format = s->p010 ? AV_PIX_FMT_P010 : AV_PIX_FMT_NV12;
    f->width = outlink->w;
    f->height = outlink->h;
    if ((err = av_hwframe_ctx_init(va_frames)) < 0)
        goto fail;
    if ((err = av_hwframe_ctx_create_derived(&vk_frames, AV_PIX_FMT_VULKAN,
                                             ((AVHWFramesContext *)s->vkctx.input_frames_ref->data)->device_ref, va_frames,
                                             AV_HWFRAME_MAP_READ | AV_HWFRAME_MAP_WRITE)) < 0) {
        av_log(ctx, AV_LOG_ERROR, "vaapi_out: VAAPI surfaces cannot be seen by Vulkan here\n");
        goto fail;
    }
    av_buffer_unref(&va_frames);
    {
        /* FFmpeg's Vulkan helpers lock each frame through these: a frames
         * context derived from VAAPI's leaves them unset (a crash at the
         * first frame). This filter is the only user of these frames. */
        AVHWFramesContext *vf = (AVHWFramesContext *)vk_frames->data;
        AVVulkanFramesContext *vkfc = vf->hwctx;
        if (!vkfc->lock_frame)
            vkfc->lock_frame = no_lock;
        if (!vkfc->unlock_frame)
            vkfc->unlock_frame = no_lock;
    }
    av_buffer_unref(&l->hw_frames_ctx);
    l->hw_frames_ctx = vk_frames;
    return 0;

fail:
    av_buffer_unref(&va_frames);
    av_buffer_unref(&vk_frames);
    return err;
}

static int config_output(AVFilterLink *outlink)
{
    AVFilterContext *ctx = outlink->src;
    TonemapProtoFlixVulkanContext *s = ctx->priv;
    int err;
    if (s->vkctx.input_format != AV_PIX_FMT_P010) {
        av_log(ctx, AV_LOG_ERROR, "P010 expected, got %s\n", av_get_pix_fmt_name(s->vkctx.input_format));
        return AVERROR(EINVAL);
    }
    s->vkctx.output_format = s->p010 ? AV_PIX_FMT_P010 : AV_PIX_FMT_NV12;
    av_buffer_unref(&s->in_frames);
    s->in_frames = av_buffer_ref(s->vkctx.input_frames_ref);
    if (!s->in_frames)
        return AVERROR(ENOMEM);
    if ((err = ff_vk_filter_config_output(outlink)) < 0 || !s->vaapi_out)
        return err;
    /* The Vulkan context is ready: only the output's frames change. */
    return config_vaapi_out(outlink);
}

/*
 * Vulkan frames in and out, the output declared BT.709 limited range, as the
 * processor's filter declares it. With the pixel format alone, the output
 * link kept the input's BT.2020 and unknown range: a conversion after
 * hwdownload took our BT.709 pictures for BT.2020 ones and changed their
 * colours (502/512/600: 95/137/210 written, 102/132/210 after format=yuv420p,
 * 2026-11-30), and an encoder could tag them so.
 */
static int query_formats(const AVFilterContext *ctx, AVFilterFormatsConfig **cfg_in,
                         AVFilterFormatsConfig **cfg_out)
{
    int err;
    if ((err = ff_set_common_formats2(ctx, cfg_in, cfg_out, ff_make_formats_list_singleton(AV_PIX_FMT_VULKAN))) < 0)
        return err;
    if ((err = ff_formats_ref(ff_all_color_spaces(), &cfg_in[0]->color_spaces)) < 0 ||
        (err = ff_formats_ref(ff_all_color_ranges(), &cfg_in[0]->color_ranges)) < 0)
        return err;
    if ((err = ff_formats_ref(ff_make_formats_list_singleton(AVCOL_SPC_BT709), &cfg_out[0]->color_spaces)) < 0 ||
        (err = ff_formats_ref(ff_make_formats_list_singleton(AVCOL_RANGE_MPEG), &cfg_out[0]->color_ranges)) < 0)
        return err;
    return 0;
}

static av_cold void uninit(AVFilterContext *ctx)
{
    TonemapProtoFlixVulkanContext *s = ctx->priv;
    FFVulkanContext *vkctx = &s->vkctx;
    av_frame_free(&s->held);
    ff_vk_exec_pool_free(vkctx, &s->e);
    ff_vk_shader_free(vkctx, &s->map);
    ff_vk_shader_free(vkctx, &s->measure);
    for (int i = 0; i < 2; i++) {
        if (s->hist_mem[i])
            ff_vk_unmap_buffer(vkctx, &s->hist[i], 0);
        ff_vk_free_buf(vkctx, &s->hist[i]);
    }
    av_refstruct_unref(&s->dovi_last);
    av_refstruct_pool_uninit(&s->dovi_pool);
    ff_vk_free_buf(vkctx, &s->tables);
    ff_vk_uninit(vkctx);
    av_buffer_unref(&s->in_frames);
    s->initialized = 0;
}

#define OFFSET(x) offsetof(TonemapProtoFlixVulkanContext, x)
#define FLAGS AV_OPT_FLAG_VIDEO_PARAM | AV_OPT_FLAG_FILTERING_PARAM

static const AVOption tonemap_protoflix_vulkan_options[] = {
    { "peak", "signal peak, in nits (0: the frame's own)", OFFSET(peak), AV_OPT_TYPE_DOUBLE, {.dbl = 0}, 0, 10000, FLAGS },
    { "trc", "transfer of the input", OFFSET(trc), AV_OPT_TYPE_INT, {.i64 = TRC_AUTO}, TRC_AUTO, TRC_DOVI, FLAGS, .unit = "trc" },
        { "auto", "from each frame", 0, AV_OPT_TYPE_CONST, {.i64 = TRC_AUTO}, 0, 0, FLAGS, .unit = "trc" },
        { "pq",   "HDR10, PQ",       0, AV_OPT_TYPE_CONST, {.i64 = TRC_PQ},   0, 0, FLAGS, .unit = "trc" },
        { "hlg",  "HLG",             0, AV_OPT_TYPE_CONST, {.i64 = TRC_HLG},  0, 0, FLAGS, .unit = "trc" },
        { "dovi", "Dolby Vision profile 5, reshaped by its RPU", 0, AV_OPT_TYPE_CONST, {.i64 = TRC_DOVI}, 0, 0, FLAGS, .unit = "trc" },
    { "dynamic", "white at each scene's measured peak, not the film's (PQ)", OFFSET(dynamic), AV_OPT_TYPE_BOOL, {.i64 = 0}, 0, 1, FLAGS },
    { "chroma", "chroma interpolated at the input and sited left at the output (0: repeated and boxed, as before)", OFFSET(chroma), AV_OPT_TYPE_BOOL, {.i64 = 1}, 0, 1, FLAGS },
    { "min_peak", "the lowest scene peak, in nits", OFFSET(min_peak), AV_OPT_TYPE_DOUBLE, {.dbl = 225}, 100, 10000, FLAGS },
    { "vaapi_out", "write into VAAPI surfaces, for hwmap to VAAPI's encoder without a copy", OFFSET(vaapi_out), AV_OPT_TYPE_BOOL, {.i64 = 0}, 0, 1, FLAGS },
    { "p010", "10-bit SDR out (P010, for HEVC Main 10) instead of NV12", OFFSET(p010), AV_OPT_TYPE_BOOL, {.i64 = 0}, 0, 1, FLAGS },
    { NULL }
};

AVFILTER_DEFINE_CLASS(tonemap_protoflix_vulkan);

static const AVFilterPad tonemap_protoflix_vulkan_inputs[] = {
    {
        .name         = "default",
        .type         = AVMEDIA_TYPE_VIDEO,
        .filter_frame = filter_frame,
        .config_props = ff_vk_filter_config_input,
    },
};

static const AVFilterPad tonemap_protoflix_vulkan_outputs[] = {
    {
        .name         = "default",
        .type          = AVMEDIA_TYPE_VIDEO,
        .config_props  = config_output,
        .request_frame = request_frame,
    },
};

const FFFilter ff_vf_tonemap_protoflix_vulkan = {
    .p.name         = "tonemap_protoflix_vulkan",
    .p.description  = NULL_IF_CONFIG_SMALL("HDR10 or HLG to SDR through Vulkan, for ProtoFlix."),
    .p.priv_class   = &tonemap_protoflix_vulkan_class,
    .p.flags        = AVFILTER_FLAG_HWDEVICE,
    .priv_size      = sizeof(TonemapProtoFlixVulkanContext),
    .init           = ff_vk_filter_init,
    .uninit         = uninit,
    FILTER_INPUTS(tonemap_protoflix_vulkan_inputs),
    FILTER_OUTPUTS(tonemap_protoflix_vulkan_outputs),
    FILTER_QUERY_FUNC2(query_formats),
    .flags_internal = FF_FILTER_FLAG_HWFRAME_AWARE,
};
