// (a stand-in: see libavcodec/avcodec.h)
#pragma once
#include <libavcodec/avcodec.h>
#define SWS_FAST_BILINEAR 1
#define SWS_BILINEAR 2
typedef struct SwsContext SwsContext;
typedef struct SwsFilter SwsFilter;
SwsContext *sws_getContext(int w, int h, enum AVPixelFormat from, int to_w, int to_h, enum AVPixelFormat to, int flags, SwsFilter *a, SwsFilter *b, const double *param);
int sws_scale(SwsContext *c, const uint8_t *const from[], const int from_stride[], int y, int h, uint8_t *const to[], const int to_stride[]);
void sws_freeContext(SwsContext *c);
