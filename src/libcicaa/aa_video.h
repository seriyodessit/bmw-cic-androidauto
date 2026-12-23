#ifndef AA_VIDEO_H
#define AA_VIDEO_H
#include <stddef.h>
#include <stdint.h>
#include "aa_core.h"
enum { AV_CONFIG=1, AV_FRAME=2 };
typedef struct { unsigned char *data; size_t size; uint64_t pts; int kind; uint32_t seq; } av_packet;
int av_open(aa_log_fn log,unsigned width,unsigned height);
int av_push(int id,const unsigned char *data,size_t size,uint32_t seq);   /* v4: seq = AA frame number */
void av_native_fc(uint32_t *done,uint32_t *dspq,uint32_t *fps10,int *active); /* v4 flow control state */
int av_take(av_packet *packet,int wait);
void av_packet_free(av_packet *packet);
void av_close(void);
int av_failed(void);
void av_fail(const char *reason);
int av_native_start(aa_log_fn log,unsigned width,unsigned height);
int av_native_stop(void);
int av_native_want_idr(void);           /* v4.5.2: 0 = no, else IDR_R_* reason (aa_ring.h) */
void av_native_request_idr(void);   /* v4.1: a video frame was lost */
#endif
