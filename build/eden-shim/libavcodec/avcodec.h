// A stand-in for FFmpeg, which isn't built for the console: the names Eden's video decoding uses, and no decoding. Every
// function is in build/eden-shim/av_none.c and says "not there", so a game's films come out blank until a decoder is had.
#pragma once
#include <stddef.h>
#include <stdint.h>
enum AVPixelFormat { AV_PIX_FMT_NONE = -1, AV_PIX_FMT_YUV420P = 0, AV_PIX_FMT_NV12 = 23, AV_PIX_FMT_RGBA = 26, AV_PIX_FMT_BGRA = 28, AV_PIX_FMT_RGB0 = 119, AV_PIX_FMT_BGR0 = 121 };
enum AVCodecID { AV_CODEC_ID_NONE = 0, AV_CODEC_ID_H264 = 27, AV_CODEC_ID_VP8 = 139, AV_CODEC_ID_VP9 = 167 };
enum AVHWDeviceType { AV_HWDEVICE_TYPE_NONE, AV_HWDEVICE_TYPE_VDPAU, AV_HWDEVICE_TYPE_CUDA, AV_HWDEVICE_TYPE_VAAPI, AV_HWDEVICE_TYPE_DXVA2, AV_HWDEVICE_TYPE_QSV,
                      AV_HWDEVICE_TYPE_VIDEOTOOLBOX, AV_HWDEVICE_TYPE_D3D11VA, AV_HWDEVICE_TYPE_DRM, AV_HWDEVICE_TYPE_OPENCL, AV_HWDEVICE_TYPE_MEDIACODEC,
                      AV_HWDEVICE_TYPE_VULKAN, AV_HWDEVICE_TYPE_D3D12VA };
#define AV_INPUT_BUFFER_PADDING_SIZE 64
#define AV_CODEC_FLAG_LOW_DELAY (1 << 19)
#define AV_CODEC_FLAG2_FAST (1 << 0)
#define AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX 0x01
#define AV_FRAME_FLAG_INTERLACED (1 << 3)
#define AV_PIX_FMT_FLAG_HWACCEL (1 << 3)
#define AV_ERROR_MAX_STRING_SIZE 64
#define AVERROR(e) (-(e))
#define AVERROR_EOF (-0x20464F45)
#define AV_NUM_DATA_POINTERS 8
#define FF_THREAD_FRAME 1
#define FF_THREAD_SLICE 2
typedef struct AVBufferRef { uint8_t *data; size_t size; } AVBufferRef;
typedef struct AVCodec { const char *name; enum AVCodecID id; } AVCodec;
typedef struct AVCodecHWConfig { enum AVPixelFormat pix_fmt; int methods; enum AVHWDeviceType device_type; } AVCodecHWConfig;
typedef struct AVPacket { uint8_t *data; int size; int64_t pts, dts; int flags; } AVPacket;
typedef struct AVFrame {
    uint8_t *data[AV_NUM_DATA_POINTERS];
    int linesize[AV_NUM_DATA_POINTERS];
    int width, height, format, flags, interlaced_frame, key_frame;
    int64_t pts;
    AVBufferRef *hw_frames_ctx;
} AVFrame;
typedef struct AVCodecContext {
    void *priv_data;
    const struct AVCodec *codec;
    int width, height, flags, flags2, thread_count, thread_type, extradata_size, skip_frame, skip_loop_filter, skip_idct;
    uint8_t *extradata;
    enum AVPixelFormat pix_fmt, sw_pix_fmt;
    AVBufferRef *hw_device_ctx, *hw_frames_ctx;
    enum AVPixelFormat (*get_format)(struct AVCodecContext *, const enum AVPixelFormat *);
    void *opaque;
} AVCodecContext;
typedef struct AVPixFmtDescriptor { const char *name; uint64_t flags; } AVPixFmtDescriptor;
typedef struct AVHWDeviceContext { void *hwctx; enum AVHWDeviceType type; } AVHWDeviceContext;
typedef struct AVDictionary AVDictionary;
const AVCodec *avcodec_find_decoder(enum AVCodecID id);
const AVCodec *avcodec_find_decoder_by_name(const char *name);
AVCodecContext *avcodec_alloc_context3(const AVCodec *codec);
void avcodec_free_context(AVCodecContext **ctx);
int avcodec_open2(AVCodecContext *ctx, const AVCodec *codec, AVDictionary **options);
int avcodec_send_packet(AVCodecContext *ctx, const AVPacket *packet);
int avcodec_receive_frame(AVCodecContext *ctx, AVFrame *frame);
const AVCodecHWConfig *avcodec_get_hw_config(const AVCodec *codec, int index);
AVPacket *av_packet_alloc(void);
void av_packet_free(AVPacket **packet);
AVFrame *av_frame_alloc(void);
void av_frame_free(AVFrame **frame);
AVBufferRef *av_buffer_ref(const AVBufferRef *buffer);
void av_buffer_unref(AVBufferRef **buffer);
void *av_mallocz(size_t size);
void av_freep(void *pointer);
char *av_make_error_string(char *buffer, size_t size, int error);
int av_hwdevice_ctx_create(AVBufferRef **ctx, enum AVHWDeviceType type, const char *device, AVDictionary *options, int flags);
enum AVHWDeviceType av_hwdevice_iterate_types(enum AVHWDeviceType before);
const char *av_hwdevice_get_type_name(enum AVHWDeviceType type);
int av_hwframe_transfer_data(AVFrame *to, const AVFrame *from, int flags);
const AVPixFmtDescriptor *av_pix_fmt_desc_get(enum AVPixelFormat format);
int av_opt_set(void *object, const char *name, const char *value, int flags);
