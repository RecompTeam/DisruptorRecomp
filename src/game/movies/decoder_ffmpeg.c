#include "decoder_api.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/mathematics.h>
#include <libavutil/mem.h>
#include <libswscale/swscale.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#define HD_EXPORT __declspec(dllexport)
#define hd_seek _fseeki64
#define hd_tell _ftelli64
#else
#define HD_EXPORT __attribute__((visibility("default")))
#define hd_seek fseeko
#define hd_tell ftello
#endif

struct HdDecoder {
    FILE *file;
    AVIOContext *io;
    AVFormatContext *format;
    AVCodecContext *codec;
    AVPacket *packet;
    AVFrame *frame;
    struct SwsContext *convert;
    HdDecoderInfo info;
    int64_t start_time, length;
    int stream, draining;
    uint32_t next;
};

static FILE *open_file(const char *path) {
#ifdef _WIN32
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    if (count <= 0) return NULL;
    wchar_t *wide = malloc((size_t)count * sizeof(wchar_t));
    if (!wide) return NULL;
    FILE *file = NULL;
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, count)) file = _wfopen(wide, L"rb");
    free(wide);
    return file;
#else
    return fopen(path, "rb");
#endif
}

static int read_bytes(void *opaque, uint8_t *buffer, int size) {
    HdDecoder *decoder = opaque;
    const size_t read = fread(buffer, 1, (size_t)size, decoder->file);
    if (read != 0) return (int)read;
    return ferror(decoder->file) ? AVERROR(EIO) : AVERROR_EOF;
}

static int64_t seek_bytes(void *opaque, int64_t offset, int whence) {
    HdDecoder *decoder = opaque;
    if (whence == AVSEEK_SIZE) return decoder->length;
    whence &= ~AVSEEK_FORCE;
    if (whence != SEEK_SET && whence != SEEK_CUR && whence != SEEK_END) return AVERROR(EINVAL);
    if (hd_seek(decoder->file, offset, whence)) return AVERROR(EIO);
    return hd_tell(decoder->file);
}

static void close_decoder(HdDecoder *decoder) {
    if (!decoder) return;
    sws_freeContext(decoder->convert);
    av_frame_free(&decoder->frame);
    av_packet_free(&decoder->packet);
    avcodec_free_context(&decoder->codec);
    avformat_close_input(&decoder->format);
    if (decoder->io) {
        av_freep(&decoder->io->buffer);
        avio_context_free(&decoder->io);
    }
    if (decoder->file) fclose(decoder->file);
    free(decoder);
}

static int square_pixels(AVRational ratio) {
    return ratio.num == 0 || (ratio.den > 0 && ratio.num == ratio.den);
}

static HdDecoder *open_decoder(const char *path, const HdDecoderInfo *expected) {
    if (!path || !expected || expected->width < 4 || expected->width > 1920 || !expected->height ||
        expected->height > 1440 || !expected->frames || expected->frames > 54000 ||
        (expected->fps != 25 && expected->fps != 30) ||
        (expected->codec != HD_CODEC_AV1 && expected->codec != HD_CODEC_H264)) return NULL;
    HdDecoder *decoder = calloc(1, sizeof(*decoder));
    if (!decoder) return NULL;
    decoder->info = *expected;
    decoder->file = open_file(path);
    if (!decoder->file || hd_seek(decoder->file, 0, SEEK_END)) goto failed;
    decoder->length = hd_tell(decoder->file);
    if (decoder->length <= 0 || hd_seek(decoder->file, 0, SEEK_SET)) goto failed;
    decoder->format = avformat_alloc_context();
    if (!decoder->format) goto failed;
    uint8_t *buffer = av_malloc(64u * 1024u);
    if (!buffer) goto failed;
    decoder->io = avio_alloc_context(buffer, 64u * 1024u, 0, decoder, read_bytes, NULL, seek_bytes);
    if (!decoder->io) { av_free(buffer); goto failed; }
    decoder->format->pb = decoder->io;
    decoder->format->flags |= AVFMT_FLAG_CUSTOM_IO;
    decoder->format->probesize = 2 * 1024 * 1024;
    decoder->format->max_analyze_duration = AV_TIME_BASE;
    decoder->format->max_streams = 1;
    const AVInputFormat *mov = av_find_input_format("mov");
    if (!mov || avformat_open_input(&decoder->format, NULL, mov, NULL) < 0 ||
        decoder->format->nb_streams != 1) goto failed;
    AVStream *stream = decoder->format->streams[0];
    const AVCodecParameters *parameters = stream->codecpar;
    const enum AVCodecID id = expected->codec == HD_CODEC_AV1 ? AV_CODEC_ID_AV1 : AV_CODEC_ID_H264;
    if (parameters->codec_type != AVMEDIA_TYPE_VIDEO || parameters->codec_id != id ||
        parameters->width != (int)expected->width || parameters->height != (int)expected->height ||
        stream->nb_frames != expected->frames || av_cmp_q(stream->avg_frame_rate, (AVRational){(int)expected->fps, 1}) != 0 ||
        !square_pixels(stream->sample_aspect_ratio) || !square_pixels(parameters->sample_aspect_ratio) ||
        av_packet_side_data_get(parameters->coded_side_data, parameters->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX) ||
        av_dict_get(stream->metadata, "rotate", NULL, 0) || stream->time_base.num <= 0 || stream->time_base.den <= 0)
        goto failed;
    const AVRational unit = {1, (int)expected->fps};
    const int64_t duration = av_rescale_q(expected->frames, unit, stream->time_base);
    decoder->start_time = stream->start_time == AV_NOPTS_VALUE ? 0 : stream->start_time;
    if (av_cmp_q(stream->time_base, unit) > 0 || duration <= 0 || decoder->start_time > INT64_MAX - duration)
        goto failed;
    const AVCodec *codec = avcodec_find_decoder_by_name(id == AV_CODEC_ID_AV1 ? "libdav1d" : "h264");
    if (!codec) goto failed;
    decoder->codec = avcodec_alloc_context3(codec);
    if (!decoder->codec || avcodec_parameters_to_context(decoder->codec, parameters) < 0) goto failed;
    decoder->codec->max_pixels = 1920 * 1440;
    decoder->codec->thread_count = 4;
    if (avcodec_open2(decoder->codec, codec, NULL) < 0) goto failed;
    decoder->packet = av_packet_alloc();
    decoder->frame = av_frame_alloc();
    if (!decoder->packet || !decoder->frame) goto failed;
    decoder->stream = 0;
    return decoder;
failed:
    close_decoder(decoder);
    return NULL;
}

static int next_frame(HdDecoder *decoder) {
    for (;;) {
        const int result = avcodec_receive_frame(decoder->codec, decoder->frame);
        if (result == 0) return 1;
        if (result != AVERROR(EAGAIN) || decoder->draining) return 0;
        const int packet = av_read_frame(decoder->format, decoder->packet);
        if (packet == AVERROR_EOF) {
            decoder->draining = 1;
            if (avcodec_send_packet(decoder->codec, NULL) < 0) return 0;
        } else if (packet < 0) return 0;
        else {
            const int sent = avcodec_send_packet(decoder->codec, decoder->packet);
            av_packet_unref(decoder->packet);
            if (sent < 0) return 0;
        }
    }
}

static int read_frame(HdDecoder *decoder, uint32_t index, uint32_t *pixels, size_t capacity) {
    if (!decoder || !pixels || index >= decoder->info.frames ||
        capacity < (size_t)decoder->info.width * decoder->info.height) return 0;
    const AVStream *stream = decoder->format->streams[decoder->stream];
    const AVRational frame_time = {1, (int)decoder->info.fps};
    if (index < decoder->next || index - decoder->next > 12) {
        const int64_t timestamp = decoder->start_time + av_rescale_q(index, frame_time, stream->time_base);
        if (av_seek_frame(decoder->format, decoder->stream, timestamp, AVSEEK_FLAG_BACKWARD) < 0) return 0;
        avcodec_flush_buffers(decoder->codec);
        decoder->draining = 0;
    }
    for (unsigned decoded = 0; decoded < 512 && next_frame(decoder); ++decoded) {
        const AVFrame *frame = decoder->frame;
        const int64_t pts = frame->best_effort_timestamp;
        if (pts == AV_NOPTS_VALUE || pts < decoder->start_time ||
            (decoder->start_time < 0 && pts > INT64_MAX + decoder->start_time)) return 0;
        const int64_t relative = pts - decoder->start_time;
        const int64_t number = av_rescale_q(relative, stream->time_base, frame_time);
        if (number < 0 || number >= decoder->info.frames ||
            relative != av_rescale_q(number, frame_time, stream->time_base) || !square_pixels(frame->sample_aspect_ratio) ||
            av_frame_get_side_data(frame, AV_FRAME_DATA_DISPLAYMATRIX)) return 0;
        if (number < index) { av_frame_unref(decoder->frame); continue; }
        if (number != index || frame->width != (int)decoder->info.width || frame->height != (int)decoder->info.height ||
            (frame->format != AV_PIX_FMT_YUV420P && frame->format != AV_PIX_FMT_YUV420P10LE &&
             frame->format != AV_PIX_FMT_YUVJ420P)) return 0;
        decoder->convert = sws_getCachedContext(decoder->convert, frame->width, frame->height, frame->format,
            frame->width, frame->height, AV_PIX_FMT_BGRA, SWS_BILINEAR, NULL, NULL, NULL);
        if (!decoder->convert) return 0;
        const int color = frame->colorspace == AVCOL_SPC_SMPTE170M || frame->colorspace == AVCOL_SPC_BT470BG
            ? SWS_CS_ITU601 : SWS_CS_ITU709;
        const int *coefficients = sws_getCoefficients(color);
        if (sws_setColorspaceDetails(decoder->convert, coefficients, frame->color_range == AVCOL_RANGE_JPEG,
                coefficients, 1, 0, 1 << 16, 1 << 16) < 0) return 0;
        uint8_t *destination[] = {(uint8_t *)pixels, NULL, NULL, NULL};
        int stride[] = {frame->width * 4, 0, 0, 0};
        const int rows = sws_scale(decoder->convert, (const uint8_t *const *)frame->data, frame->linesize,
                                   0, frame->height, destination, stride);
        av_frame_unref(decoder->frame);
        decoder->next = index + 1;
        return rows == (int)decoder->info.height;
    }
    return 0;
}

HD_EXPORT const HdDecoderApi *disruptor_hd_decoder(void) {
    static const HdDecoderApi api = {DISRUPTOR_HD_DECODER_ABI, open_decoder, read_frame, close_decoder};
    return &api;
}
