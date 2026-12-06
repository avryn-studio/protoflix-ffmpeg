/*
 * Turns a media file into a seed for FFmpeg's tools/target_dec_fuzzer.c: the
 * packets of its first stream of the wanted kind, separated by the
 * harness's FUZZ_TAG, then the stream's extradata, then the harness's
 * 1024-byte trailer (size, sample rate, channels, block align, codec tag,
 * every packet a key frame, no flush). The decoder starts from a valid
 * stream instead of nothing. Used by decoders.sh.
 *
 *   seed_dec <file> <seed> [a|v|s]
 *   seed_dec -blank <seed> <width> <height> <rate> <channels> <block align> [extradata size]
 *   seed_dec -dem <file> <seed>
 *
 * -blank: for a decoder no encoder can feed, a few zero packets and the
 * trailer only, so that the harness opens it with sane parameters.
 * -dem: a seed for tools/target_dem_fuzzer.c built for one demuxer (IO_FLAT
 * 0): the file (its first 256 KiB), then the harness's 2048-byte trailer:
 * 32 KiB reads, seekable, the true size, no interruption, no file name.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <libavformat/avformat.h>

#define MAX_PACKETS 40
#define MAX_BYTES (192 * 1024)

static void le(FILE *f, uint64_t v, int n)
{
    for (int i = 0; i < n; i++)
        fputc((int)(v >> (8 * i)) & 0xFF, f);
}

static void trailer(FILE *out, int w, int h, int64_t rate, int bpcs, int extradata,
                    int sample_rate, int channels, int block_align, uint32_t codec_tag)
{
    long pos = ftell(out);
    le(out, w, 4);
    le(out, h, 4);
    le(out, rate, 8);
    le(out, bpcs, 4);
    le(out, 0, 1);                              /* flags: no parser */
    le(out, extradata, 4);
    le(out, sample_rate, 4);
    le(out, channels, 4);
    le(out, block_align, 4);
    le(out, codec_tag, 4);
    le(out, 0xAAAAAAAAAAAAAAAAULL, 8);          /* keyframes: all key, none discarded */
    le(out, 0, 8);                              /* request_channel_layout */
    le(out, 0, 1);                              /* idct_algo */
    le(out, UINT64_MAX, 8);                     /* flushpattern: never flush */
    le(out, 254 - AVDISCARD_ALL, 1);            /* skip_frame = AVDISCARD_DEFAULT */
    le(out, 0, 8);                              /* flags64 */
    le(out, 0, 4);                              /* workaround_bugs */
    while (ftell(out) < pos + 1024)
        fputc(0, out);
}

int main(int argc, char **argv)
{
    static const uint64_t tag = 0x4741542D5A5A5546ULL; /* FUZZ_TAG */
    enum AVMediaType want = AVMEDIA_TYPE_UNKNOWN;
    AVFormatContext *fmt = NULL;
    AVPacket *pkt;
    FILE *out;
    int st = -1, n = 0;
    long bytes = 0;

    if ((argc == 8 || argc == 9) && !strcmp(argv[1], "-blank")) {
        int ba = atoi(argv[7]), ex = argc == 9 ? atoi(argv[8]) : 0;
        if (!(out = fopen(argv[2], "wb")))
            return 1;
        for (int i = 0; i < 4; i++) {
            if (i)
                le(out, tag, 8);
            for (int j = 0; j < (ba > 0 ? ba : 64); j++)
                fputc(0, out);
        }
        for (int j = 0; j < ex; j++)
            fputc(0, out);
        trailer(out, atoi(argv[3]), atoi(argv[4]), 0, 0, ex, atoi(argv[5]), atoi(argv[6]), ba, 0);
        fclose(out);
        return 0;
    }
    if (argc == 4 && !strcmp(argv[1], "-dem")) {
        static uint8_t buf[256 * 1024];
        FILE *in = fopen(argv[2], "rb");
        size_t len;
        if (!in || !(out = fopen(argv[3], "wb")))
            return 1;
        len = fread(buf, 1, sizeof(buf), in);
        fclose(in);
        fwrite(buf, 1, len, out);
        le(out, 32768, 4);                      /* io_buffer_size */
        le(out, 1, 1);                          /* flags: seekable */
        le(out, len, 8);                        /* filesize */
        le(out, 0x7FFFFFFF, 4);                 /* interrupt_counter */
        for (int i = 4 + 1 + 8 + 4; i < 2048; i++)
            fputc(0, out);
        fclose(out);
        return 0;
    }
    if (argc < 3) {
        fprintf(stderr, "usage: seed_dec <file> <seed> [a|v|s]\n");
        return 2;
    }
    if (argc > 3)
        want = argv[3][0] == 'a' ? AVMEDIA_TYPE_AUDIO : argv[3][0] == 'v' ? AVMEDIA_TYPE_VIDEO : AVMEDIA_TYPE_SUBTITLE;
    if (avformat_open_input(&fmt, argv[1], NULL, NULL) < 0 || avformat_find_stream_info(fmt, NULL) < 0) {
        fprintf(stderr, "seed_dec: cannot read %s\n", argv[1]);
        return 1;
    }
    for (unsigned i = 0; i < fmt->nb_streams && st < 0; i++)
        if (want == AVMEDIA_TYPE_UNKNOWN || fmt->streams[i]->codecpar->codec_type == want)
            st = i;
    if (st < 0) {
        fprintf(stderr, "seed_dec: no such stream in %s\n", argv[1]);
        return 1;
    }
    out = fopen(argv[2], "wb");
    pkt = av_packet_alloc();
    if (!out || !pkt)
        return 1;
    while (n < MAX_PACKETS && bytes < MAX_BYTES && av_read_frame(fmt, pkt) >= 0) {
        if (pkt->stream_index == st) {
            if (n++)
                le(out, tag, 8);
            fwrite(pkt->data, 1, pkt->size, out);
            bytes += pkt->size;
        }
        av_packet_unref(pkt);
    }
    AVCodecParameters *par = fmt->streams[st]->codecpar;
    if (par->extradata_size)
        fwrite(par->extradata, 1, par->extradata_size, out);
    trailer(out, par->width, par->height, par->bit_rate, par->bits_per_coded_sample, par->extradata_size,
            par->sample_rate, par->ch_layout.nb_channels, par->block_align, par->codec_tag);
    fclose(out);
    printf("%s: %d packets, %ld bytes, extradata %d\n", argv[2], n, bytes, par->extradata_size);
    av_packet_free(&pkt);
    avformat_close_input(&fmt);
    return n ? 0 : 1;
}
