#pragma once

#include <stddef.h>
#include <stdint.h>

#define DISRUPTOR_HD_DECODER_ABI 1u

#ifdef __cplusplus
extern "C" {
#endif

typedef struct HdDecoderInfo {
    uint32_t width, height, frames, fps, codec;
} HdDecoderInfo;

enum { HD_CODEC_AV1 = 1, HD_CODEC_H264 = 2 };

typedef struct HdDecoder HdDecoder;
typedef struct HdDecoderApi {
    uint32_t abi;
    HdDecoder *(*open)(const char *path_utf8, const HdDecoderInfo *expected);
    int (*read)(HdDecoder *decoder, uint32_t frame, uint32_t *pixels, size_t capacity);
    void (*close)(HdDecoder *decoder);
} HdDecoderApi;

typedef const HdDecoderApi *(*HdDecoderEntry)(void);

#ifdef __cplusplus
}
#endif
