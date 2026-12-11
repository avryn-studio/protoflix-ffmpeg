/*
 * HDR10 or HLG to SDR on an Nvidia card, for ProtoFlix.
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
 * tonemap_protoflix (vf_tonemap_protoflix.c) on the card: P010 in, NV12
 * BT.709 limited range out, both as CUDA frames, so that NVDEC, scale_cuda,
 * this and NVENC keep the picture in the card's memory. The same curve from
 * the same tables, and the same scene peak: each frame's sample is counted
 * on the card, its 1024-bin histogram read back, and the peak smoothed here
 * as the processor's filter does it, one frame late (as the Vulkan filter):
 * each frame takes the previous frame's count, already done, so that the
 * card never waits for the processor. PQ, HLG, and Dolby Vision profile 5,
 * reshaped by each frame's RPU through the table computed here from its
 * curves, as the Vulkan filter (vf_tonemap_protoflix_dovi.h), its peak the
 * RPU's.
 *
 * On a laptop's RTX 3050, 4K HDR10 to 1080p: the processor's filter took most
 * of the conversion's processor time (engine/ffmpeg/README.md).
 */

#include <math.h>
#include <string.h>

#include "libavutil/common.h"
#include "libavutil/cuda_check.h"
#include "libavutil/dovi_meta.h"
#include "libavutil/hwcontext.h"
#include "libavutil/hwcontext_cuda_internal.h"
#include "libavutil/mastering_display_metadata.h"
#include "libavutil/mem.h"
#include "libavutil/opt.h"
#include "libavutil/pixdesc.h"

#include "avfilter.h"
#include "colorspace.h"
#include "filters.h"
#include "formats.h"

#include "cuda/load_helper.h"
#include "vf_tonemap_protoflix_dovi.h"
#include "vf_tonemap_protoflix_noise.h"

#define PQ_STEPS   8192
#define OETF_STEPS 65536
#define OOTF_STEPS 16384
#define DYN_DECAY  20.0
#define DYN_UNIT   203.0   /* nits at 1.0 in Hable's input with dynamic=1, else 100 (as the CPU filter) */
#define DYN_CUT    0.08
#define HLG_PEAK   1000.0

#define BLOCKX 32
#define BLOCKY 16
#define DIV_UP(a, b) (((a) + (b) - 1) / (b))
#define CHECK_CU(x) FF_CUDA_CHECK_DL(ctx, s->hwctx->internal->cuda_dl, x)

enum { TRC_AUTO, TRC_PQ, TRC_HLG, TRC_DOVI };
enum { MODE_PQ, MODE_HLG, MODE_DOVI };

typedef struct TonemapProtoFlixCUDAContext {
    const AVClass *class;
    double peak;           /* nits; 0: the frame's own */
    int trc;
    int dynamic;
    double min_peak;
    double built_unit;
    int chroma;            /* as the processor's filter: interpolated, sited left */
    int p010;              /* 10-bit SDR out (P010), for HEVC Main 10: no 8-bit rounding (PLAN-V2.md, Q-10) */
    int dither;            /* blue noise before the 8-bit truncation, as the processor's filter (Q-11 on NVENC) */

    AVCUDADeviceContext *hwctx;
    AVBufferRef *frames_ctx;
    CUmodule cu_module;
    CUfunction cu_map, cu_measure;
    /* The tables, then two histograms, in one allocation. Each histogram
     * follows an 8-byte slot (d_sum) that held the sum of the codes before
     * the processor read it from the bins: kept, the offsets stay as they were. */
    CUdeviceptr d_mem, d_pq, d_hlg, d_ootf, d_oetf, d_noise, d_hist[2], d_sum[2], d_dovi;
    DoviMap dovi;          /* this frame's, profile 5 */
    /* Its table, copied to d_dovi only when the reshaping changes (rarely
     * within a scene): 575 KB, the curves no longer evaluated at each pixel. */
    DoviBuf *dovi_buf;
    int dovi_sent;
    /* The measure still running on the card, read with the next frame
     * (PLAN-V2.md, D3: it waited for the card at every frame, 2026-12-01).
     * Its bins come back into page-locked memory, so that the copy
     * is truly asynchronous, and an event says when they are there. The
     * event blocks rather than spins: spinning, the wait took 4 s of
     * processor for 60 s of 4K on the RTX 3050, against 0.6 s before. */
    void *h_meas[2];
    CUevent ev[2];
    int pending, pending_idx, next_idx;
    unsigned pending_n;

    float white;
    double built_for;
    int dyn_started;
    double dyn_log, dyn_avg;
} TonemapProtoFlixCUDAContext;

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

static av_cold void uninit(AVFilterContext *ctx)
{
    TonemapProtoFlixCUDAContext *s = ctx->priv;
    av_freep(&s->dovi_buf);
    if (s->hwctx) {
        CudaFunctions *cu = s->hwctx->internal->cuda_dl;
        CUcontext dummy;
        CHECK_CU(cu->cuCtxPushCurrent(s->hwctx->cuda_ctx));
        if (s->pending)
            CHECK_CU(cu->cuEventSynchronize(s->ev[s->pending_idx]));
        for (int i = 0; i < 2; i++) {
            if (s->ev[i])
                CHECK_CU(cu->cuEventDestroy(s->ev[i]));
            if (s->h_meas[i])
                CHECK_CU(cu->cuMemFreeHost(s->h_meas[i]));
            s->ev[i] = NULL;
            s->h_meas[i] = NULL;
        }
        s->pending = 0;
        if (s->d_mem)
            CHECK_CU(cu->cuMemFree(s->d_mem));
        if (s->cu_module)
            CHECK_CU(cu->cuModuleUnload(s->cu_module));
        CHECK_CU(cu->cuCtxPopCurrent(&dummy));
        s->d_mem = 0;
        s->cu_module = NULL;
    }
    av_buffer_unref(&s->frames_ctx);
}

/* The processor's tables, uploaded once. */
static int upload_tables(AVFilterContext *ctx)
{
    TonemapProtoFlixCUDAContext *s = ctx->priv;
    CudaFunctions *cu = s->hwctx->internal->cuda_dl;
    const size_t npq = PQ_STEPS + 1, nootf = OOTF_STEPS + 1, noetf = OETF_STEPS + 1;
    /* The dither's 64x64 noise last, as the processor's dtab: (rank + 0.5) / 4096. */
    const size_t tables = (2 * npq + nootf + noetf + 64 * 64) * sizeof(float);
    const size_t meas = sizeof(unsigned long long) + 1024 * sizeof(unsigned); /* 4104: keeps 8-byte alignment */
    const size_t total = tables + 2 * meas + sizeof(DoviBuf);
    float *h = av_malloc(tables);
    int ret;
    if (!h)
        return AVERROR(ENOMEM);
    for (size_t i = 0; i < npq; i++) {
        h[i] = pq_to_linear((double)i / PQ_STEPS) * 100 / (s->dynamic ? DYN_UNIT : 100);
        h[npq + i] = hlg_to_scene((double)i / PQ_STEPS);
    }
    for (size_t i = 0; i < nootf; i++)
        h[2 * npq + i] = HLG_PEAK / 100 * pow((double)i / OOTF_STEPS, 0.2);
    for (size_t i = 0; i < noetf; i++)
        h[2 * npq + nootf + i] = pow((double)i / OETF_STEPS, 1 / 2.4);
    for (size_t i = 0; i < 64 * 64; i++)
        h[2 * npq + nootf + noetf + i] = (tonemap_protoflix_noise[i] + 0.5f) / 4096;
    ret = CHECK_CU(cu->cuMemAlloc(&s->d_mem, total));
    if (ret >= 0)
        ret = CHECK_CU(cu->cuMemcpyHtoD(s->d_mem, h, tables));
    av_free(h);
    if (ret < 0)
        return ret;
    s->d_pq = s->d_mem;
    s->d_hlg = s->d_pq + npq * sizeof(float);
    s->d_ootf = s->d_hlg + npq * sizeof(float);
    s->d_oetf = s->d_ootf + nootf * sizeof(float);
    s->d_noise = s->d_oetf + noetf * sizeof(float);
    for (int i = 0; i < 2; i++) {
        s->d_sum[i] = s->d_mem + tables + i * meas; /* 8-byte aligned: the tables take 409616 bytes */
        s->d_hist[i] = s->d_sum[i] + sizeof(unsigned long long);
        if ((ret = CHECK_CU(cu->cuMemHostAlloc(&s->h_meas[i], meas, 0))) < 0 ||
            (ret = CHECK_CU(cu->cuEventCreate(&s->ev[i], CU_EVENT_DISABLE_TIMING | CU_EVENT_BLOCKING_SYNC))) < 0)
            return ret;
    }
    s->d_dovi = s->d_mem + tables + 2 * meas;
    if (!(s->dovi_buf = av_mallocz(sizeof(*s->dovi_buf))))
        return AVERROR(ENOMEM);
    return 0;
}

static int config_props(AVFilterLink *outlink)
{
    AVFilterContext *ctx = outlink->src;
    AVFilterLink *inlink = ctx->inputs[0];
    FilterLink *inl = ff_filter_link(inlink), *outl = ff_filter_link(outlink);
    TonemapProtoFlixCUDAContext *s = ctx->priv;
    AVHWFramesContext *in_frames, *out_frames;
    CudaFunctions *cu;
    CUcontext dummy;
    int ret;
    extern const unsigned char ff_vf_tonemap_protoflix_cuda_ptx_data[];
    extern const unsigned int ff_vf_tonemap_protoflix_cuda_ptx_len;

    if (!inl->hw_frames_ctx) {
        av_log(ctx, AV_LOG_ERROR, "CUDA frames expected (scale_cuda=...:format=p010le before)\n");
        return AVERROR(EINVAL);
    }
    in_frames = (AVHWFramesContext *)inl->hw_frames_ctx->data;
    if (in_frames->sw_format != AV_PIX_FMT_P010) {
        av_log(ctx, AV_LOG_ERROR, "P010 expected, got %s\n", av_get_pix_fmt_name(in_frames->sw_format));
        return AVERROR(EINVAL);
    }
    s->hwctx = in_frames->device_ctx->hwctx;
    cu = s->hwctx->internal->cuda_dl;

    s->frames_ctx = av_hwframe_ctx_alloc(in_frames->device_ref);
    if (!s->frames_ctx)
        return AVERROR(ENOMEM);
    out_frames = (AVHWFramesContext *)s->frames_ctx->data;
    out_frames->format = AV_PIX_FMT_CUDA;
    out_frames->sw_format = s->p010 ? AV_PIX_FMT_P010 : AV_PIX_FMT_NV12;
    out_frames->width = inlink->w;
    out_frames->height = inlink->h;
    if ((ret = av_hwframe_ctx_init(s->frames_ctx)) < 0)
        return ret;
    outl->hw_frames_ctx = av_buffer_ref(s->frames_ctx);
    if (!outl->hw_frames_ctx)
        return AVERROR(ENOMEM);
    outlink->w = inlink->w;
    outlink->h = inlink->h;
    outlink->sample_aspect_ratio = inlink->sample_aspect_ratio;

    if ((ret = CHECK_CU(cu->cuCtxPushCurrent(s->hwctx->cuda_ctx))) < 0)
        return ret;
    ret = ff_cuda_load_module(ctx, s->hwctx, &s->cu_module, ff_vf_tonemap_protoflix_cuda_ptx_data,
                              ff_vf_tonemap_protoflix_cuda_ptx_len);
    if (ret >= 0)
        ret = CHECK_CU(cu->cuModuleGetFunction(&s->cu_map, s->cu_module, "tonemap_protoflix_map"));
    if (ret >= 0)
        ret = CHECK_CU(cu->cuModuleGetFunction(&s->cu_measure, s->cu_module, "tonemap_protoflix_measure"));
    if (ret >= 0)
        ret = upload_tables(ctx);
    CHECK_CU(cu->cuCtxPopCurrent(&dummy));
    return ret;
}

/* The measure of this frame's sample, into histogram idx: started on the
 * card, its result copied back after it, not waited for (measure_read). */
static int measure_start(AVFilterContext *ctx, AVFrame *in, int idx)
{
    TonemapProtoFlixCUDAContext *s = ctx->priv;
    CudaFunctions *cu = s->hwctx->internal->cuda_dl;
    const size_t meas = sizeof(unsigned long long) + 1024 * sizeof(unsigned);
    const int sx = (in->width + 3) / 4, sy = (in->height + 3) / 4;
    int ly = in->linesize[0] / 2, luv = in->linesize[1] / 2, w = in->width, h = in->height;
    void *args[] = { &in->data[0], &in->data[1], &ly, &luv, &w, &h, &s->d_hist[idx] };
    int ret;

    if ((ret = CHECK_CU(cu->cuMemsetD8Async(s->d_sum[idx], 0, meas, s->hwctx->stream))) < 0 ||
        (ret = CHECK_CU(cu->cuLaunchKernel(s->cu_measure, DIV_UP(sx, BLOCKX), DIV_UP(sy, BLOCKY), 1, BLOCKX, BLOCKY, 1,
                                           0, s->hwctx->stream, args, NULL))) < 0 ||
        (ret = CHECK_CU(cu->cuMemcpyDtoHAsync(s->h_meas[idx], s->d_sum[idx], meas, s->hwctx->stream))) < 0 ||
        (ret = CHECK_CU(cu->cuEventRecord(s->ev[idx], s->hwctx->stream))) < 0)
        return ret;
    s->pending = 1;
    s->pending_idx = idx;
    s->pending_n = sx * sy;
    return 0;
}

/* The pending measure's peak and average, as PQ codes: the 99.9th
 * percentile of the strongest channel over the sample, and its mean code.
 * By the next frame the card has long finished: the wait costs nothing. */
static int measure_read(AVFilterContext *ctx, double *peak_code, double *avg_code)
{
    TonemapProtoFlixCUDAContext *s = ctx->priv;
    CudaFunctions *cu = s->hwctx->internal->cuda_dl;
    const unsigned *hist = (const unsigned *)((const unsigned long long *)s->h_meas[s->pending_idx] + 1);
    unsigned long long sum = 0;
    const unsigned n = s->pending_n;
    int ret;

    s->pending = 0;
    if ((ret = CHECK_CU(cu->cuEventSynchronize(s->ev[s->pending_idx]))) < 0)
        return ret;
    /* The sum of the sample's codes, from its bins: the kernel no longer
     * adds them up (the .cu says why). The same integer, so the same mean. */
    for (unsigned i = 1; i < 1024; i++)
        sum += (unsigned long long)i * hist[i];
    *avg_code = n ? sum / (1023.0 * n) : 0;
    *peak_code = 0;
    for (unsigned i = 1023, above = 0; n && i > 0; i--) {
        above += hist[i];
        if (above * 1000ull > n) {
            *peak_code = i / 1023.0;
            break;
        }
    }
    return 0;
}

static int filter_frame(AVFilterLink *link, AVFrame *in)
{
    AVFilterContext *ctx = link->dst;
    TonemapProtoFlixCUDAContext *s = ctx->priv;
    AVFilterLink *outlink = ctx->outputs[0];
    CudaFunctions *cu = s->hwctx->internal->cuda_dl;
    CUcontext dummy;
    AVFrame *out = NULL;
    double peak = s->peak, dovi_peak = 0;
    int is_hlg, is_dovi, mode, ret;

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
        if ((ret = tonemap_protoflix_dovi_map(&s->dovi, (const AVDOVIMetadata *)dv->data, &code)) < 0) {
            av_log(ctx, AV_LOG_ERROR, "unreadable Dolby Vision mapping\n");
            av_frame_free(&in);
            return ret;
        }
        dovi_peak = pq_to_linear(code) * 100;
    }
    mode = is_dovi ? MODE_DOVI : is_hlg ? MODE_HLG : MODE_PQ;

    if ((ret = CHECK_CU(cu->cuCtxPushCurrent(s->hwctx->cuda_ctx))) < 0) {
        av_frame_free(&in);
        return ret;
    }
    /* Copied in the stream's order: the previous frame's kernel has read the
     * one before. From pageable memory, the call returns once it is staged. */
    if (is_dovi && (!s->dovi_sent || memcmp(&s->dovi, &s->dovi_buf->map, sizeof(s->dovi)))) {
        tonemap_protoflix_dovi_fill(s->dovi_buf, &s->dovi);
        if ((ret = CHECK_CU(cu->cuMemcpyHtoDAsync(s->d_dovi, s->dovi_buf, sizeof(*s->dovi_buf), s->hwctx->stream))) < 0) {
            s->dovi_sent = 0;
            goto fail;
        }
        s->dovi_sent = 1;
    }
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
        const int had = s->pending;
        /* The previous frame's count; the first frame waits for its own. */
        if (had && (ret = measure_read(ctx, &code, &avg)) < 0)
            goto fail;
        if ((ret = measure_start(ctx, in, s->next_idx)) < 0)
            goto fail;
        s->next_idx ^= 1;
        if (!had && (ret = measure_read(ctx, &code, &avg)) < 0)
            goto fail;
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
        const double unit = is_hlg || !s->dynamic ? 100 : DYN_UNIT;
        if (peak != s->built_for || unit != s->built_unit) {
            s->white = hable(peak / unit);
            s->built_for = peak;
            s->built_unit = unit;
        }
    }

    out = av_frame_alloc();
    if (!out) {
        ret = AVERROR(ENOMEM);
        goto fail;
    }
    if ((ret = av_hwframe_get_buffer(s->frames_ctx, out, 0)) < 0)
        goto fail;
    {
        int ly = in->linesize[0] / 2, luv = in->linesize[1] / 2, oy = out->linesize[0], ouv = out->linesize[1];
        int w = in->width, h = in->height, dither = s->dither && !s->p010;
        void *args[] = { &in->data[0], &in->data[1], &ly, &luv, &out->data[0], &out->data[1], &oy, &ouv, &w, &h,
                         &s->d_pq, &s->d_hlg, &s->d_ootf, &s->d_oetf, &s->d_noise, &s->d_dovi, &s->white, &mode, &s->chroma, &s->p010, &dither };
        if ((ret = CHECK_CU(cu->cuLaunchKernel(s->cu_map, DIV_UP((w + 1) / 2, BLOCKX), DIV_UP((h + 1) / 2, BLOCKY), 1,
                                               BLOCKX, BLOCKY, 1, 0, s->hwctx->stream, args, NULL))) < 0)
            goto fail;
    }
    CHECK_CU(cu->cuCtxPopCurrent(&dummy));

    if ((ret = av_frame_copy_props(out, in)) < 0) {
        av_frame_free(&in);
        av_frame_free(&out);
        return ret;
    }
    out->width = in->width;
    out->height = in->height;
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
    return ff_filter_frame(outlink, out);

fail:
    CHECK_CU(cu->cuCtxPopCurrent(&dummy));
    av_frame_free(&in);
    av_frame_free(&out);
    return ret;
}

#define OFFSET(x) offsetof(TonemapProtoFlixCUDAContext, x)
#define FLAGS AV_OPT_FLAG_VIDEO_PARAM | AV_OPT_FLAG_FILTERING_PARAM

static const AVOption tonemap_protoflix_cuda_options[] = {
    { "peak", "signal peak, in nits (0: the frame's own)", OFFSET(peak), AV_OPT_TYPE_DOUBLE, {.dbl = 0}, 0, 10000, FLAGS },
    { "trc", "transfer of the input", OFFSET(trc), AV_OPT_TYPE_INT, {.i64 = TRC_AUTO}, TRC_AUTO, TRC_DOVI, FLAGS, .unit = "trc" },
        { "auto", "from each frame", 0, AV_OPT_TYPE_CONST, {.i64 = TRC_AUTO}, 0, 0, FLAGS, .unit = "trc" },
        { "pq",   "HDR10, PQ",       0, AV_OPT_TYPE_CONST, {.i64 = TRC_PQ},   0, 0, FLAGS, .unit = "trc" },
        { "hlg",  "HLG",             0, AV_OPT_TYPE_CONST, {.i64 = TRC_HLG},  0, 0, FLAGS, .unit = "trc" },
        { "dovi", "Dolby Vision profile 5, reshaped by its RPU", 0, AV_OPT_TYPE_CONST, {.i64 = TRC_DOVI}, 0, 0, FLAGS, .unit = "trc" },
    { "dynamic", "white at each scene's measured peak, not the film's (PQ)", OFFSET(dynamic), AV_OPT_TYPE_BOOL, {.i64 = 0}, 0, 1, FLAGS },
    { "min_peak", "the lowest scene peak, in nits", OFFSET(min_peak), AV_OPT_TYPE_DOUBLE, {.dbl = 225}, 100, 10000, FLAGS },
    { "chroma", "chroma interpolated at the input and sited left at the output (0: repeated and boxed, as before)", OFFSET(chroma), AV_OPT_TYPE_BOOL, {.i64 = 1}, 0, 1, FLAGS },
    { "p010", "10-bit SDR out (P010, for HEVC Main 10) instead of NV12", OFFSET(p010), AV_OPT_TYPE_BOOL, {.i64 = 0}, 0, 1, FLAGS },
    { "dither", "blue noise instead of rounding to 8 bits, against banding (no effect with p010)", OFFSET(dither), AV_OPT_TYPE_BOOL, {.i64 = 0}, 0, 1, FLAGS },
    { NULL }
};

AVFILTER_DEFINE_CLASS(tonemap_protoflix_cuda);

/*
 * CUDA frames in and out, the output declared BT.709 limited range, as the
 * processor's filter declares it. With the pixel format alone, the output
 * link kept the input's BT.2020 and unknown range: a conversion after
 * hwdownload took our BT.709 pictures for BT.2020 ones and changed their
 * colours (tonemap_protoflix_vulkan, 502/512/600: 95/137/210 written,
 * 102/132/210 after format=yuv420p, 2026-11-30).
 */
static int query_formats(const AVFilterContext *ctx, AVFilterFormatsConfig **cfg_in,
                         AVFilterFormatsConfig **cfg_out)
{
    int err;
    if ((err = ff_set_common_formats2(ctx, cfg_in, cfg_out, ff_make_formats_list_singleton(AV_PIX_FMT_CUDA))) < 0)
        return err;
    if ((err = ff_formats_ref(ff_all_color_spaces(), &cfg_in[0]->color_spaces)) < 0 ||
        (err = ff_formats_ref(ff_all_color_ranges(), &cfg_in[0]->color_ranges)) < 0)
        return err;
    if ((err = ff_formats_ref(ff_make_formats_list_singleton(AVCOL_SPC_BT709), &cfg_out[0]->color_spaces)) < 0 ||
        (err = ff_formats_ref(ff_make_formats_list_singleton(AVCOL_RANGE_MPEG), &cfg_out[0]->color_ranges)) < 0)
        return err;
    return 0;
}

static const AVFilterPad tonemap_protoflix_cuda_inputs[] = {
    {
        .name         = "default",
        .type         = AVMEDIA_TYPE_VIDEO,
        .filter_frame = filter_frame,
    },
};

static const AVFilterPad tonemap_protoflix_cuda_outputs[] = {
    {
        .name         = "default",
        .type         = AVMEDIA_TYPE_VIDEO,
        .config_props = config_props,
    },
};

const FFFilter ff_vf_tonemap_protoflix_cuda = {
    .p.name         = "tonemap_protoflix_cuda",
    .p.description  = NULL_IF_CONFIG_SMALL("HDR10 or HLG to SDR on an Nvidia card, for ProtoFlix."),
    .p.priv_class   = &tonemap_protoflix_cuda_class,
    .priv_size      = sizeof(TonemapProtoFlixCUDAContext),
    .uninit         = uninit,
    FILTER_INPUTS(tonemap_protoflix_cuda_inputs),
    FILTER_OUTPUTS(tonemap_protoflix_cuda_outputs),
    FILTER_QUERY_FUNC2(query_formats),
    .flags_internal = FF_FILTER_FLAG_HWFRAME_AWARE,
};
