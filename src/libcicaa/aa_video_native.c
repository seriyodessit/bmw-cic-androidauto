/* v47 LIVE1 native backend: NO decoding and NO MMF inside HmiMain.
 * A thread drains the V13 adapter queue (avcC + length4 frames) into a
 * shared-memory ring; the separate process cicaalive feeds the DM642.
 * Producer never blocks on the reader: drops frames when full / no reader. */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <pthread.h>
#include <fcntl.h>
#include <time.h>
#include <sys/mman.h>
#include "aa_video.h"
#include "aa_ring.h"
#include <unistd.h>
#include <signal.h>
static struct {
    pthread_t thread; int live; aa_log_fn log; ring_hdr *r; int need_idr;
    unsigned long logged_drop;
} n;
static uint64_t now_us(void)
{
    struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);
    return (uint64_t)t.tv_sec*1000000u+(uint64_t)t.tv_nsec/1000u;
}
static int frame_is_idr(const unsigned char *d,size_t len)
{
    size_t o=0;
    while(o+4<len) {
        uint32_t l=((uint32_t)d[o]<<24)|((uint32_t)d[o+1]<<16)|((uint32_t)d[o+2]<<8)|d[o+3];
        if(o+4+l>len || !l) break;
        if((d[o+4]&31)==5) return 1;
        o+=4+l;
    }
    return 0;
}
/* returns 0 written, 1 dropped. Records 4-aligned; size multiple of 4.
 * Empty when wpos==rpos, so writer always keeps a 4-byte gap. */
static int ring_put(ring_hdr *r,const av_packet *p)
{
    ring_rec h; uint32_t need=(uint32_t)((sizeof h+p->size+3)&~3u), w=r->wpos, rd=r->rpos;
    unsigned char *data=(unsigned char *)(r+1);
    if(!r->reader_pid) return 1;                 /* nobody listening */
    if(need>r->size/2) return 1;
    if(w>=rd) {
        if(need+(rd==0?4u:0u)<=r->size-w) ;      /* fits at end */
        else if(need+4<=rd) {                     /* wrap to start */
            uint32_t m=REC_WRAP;memcpy(data+w,&m,4);w=0;
        } else return 1;
    } else if(need+4>rd-w) return 1;
    memset(&h,0,sizeof h);h.kind=REC_FRAME;h.len=(uint32_t)p->size;h.idr=frame_is_idr(p->data,p->size);
    h.pts_us=now_us();h.seq=p->seq;
    memcpy(data+w,&h,sizeof h);memcpy(data+w+sizeof h,p->data,p->size);
    __asm__ __volatile__("" ::: "memory");
    r->wpos=(w+need)%r->size;
    r->fc_put=p->seq;
    return 0;
}
static void *worker(void *u)
{
    av_packet p;(void)u;
    while(av_take(&p,1)) {
        ring_hdr *r=n.r;
        if(p.kind==AV_CONFIG) {
            if(p.size<=RING_CFGMAX){memcpy(r->cfg,p.data,p.size);r->cfg_len=(uint32_t)p.size;__asm__ __volatile__("" ::: "memory");r->cfg_gen++;}
            n.log("V47 ring: avcC %u bytes gen=%u",(unsigned)p.size,(unsigned)r->cfg_gen);
            n.need_idr=1;
        } else if(p.kind==AV_FRAME) {
            int idr=frame_is_idr(p.data,p.size);
            r->frames_in++;
            if(n.need_idr && !idr) {r->frames_drop++;r->fc_drop=p.seq;}
            else if(ring_put(r,&p)) {r->frames_drop++;r->fc_drop=p.seq;n.need_idr=1;
                if(r->reader_pid && r->frames_drop-n.logged_drop>=30){n.logged_drop=r->frames_drop;n.log("V47 ring: drops=%u (reader slow)",(unsigned)r->frames_drop);}}
            else n.need_idr=0;
        }
        av_packet_free(&p);
    }
    return 0;
}
int av_native_start(aa_log_fn log,unsigned w,unsigned h)
{
    int fd; void *m;
    if(n.live) return -1;
    n.log=log;
    if(!n.r) {
        fd=shm_open(RING_NAME,O_RDWR|O_CREAT,0666);
        if(fd<0){log("V47 ring shm_open failed");return -1;}
        if(ftruncate(fd,(long)RING_BYTES)){log("V47 ring ftruncate failed");close(fd);return -1;}
        m=mmap(0,RING_BYTES,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);close(fd);
        if(m==MAP_FAILED){log("V47 ring mmap failed");return -1;}
        n.r=m;
        if(n.r->magic!=RING_MAGIC){memset(n.r,0,sizeof *n.r);n.r->size=RING_DATA;n.r->magic=RING_MAGIC;}
    }
    n.r->width=w;n.r->height=h;n.r->cfg_len=0;n.need_idr=1;n.logged_drop=0;
    if(pthread_create(&n.thread,0,worker,0)) return -1;
    n.live=1;
    log("V47 LIVE1 ring %s %ux%u ready (reader pid=%u)",RING_NAME,w,h,(unsigned)n.r->reader_pid);
    return 0;
}
int av_native_stop(void)
{
    if(!n.live) return 0;
    if(pthread_join(n.thread,0)) return -1;   /* av_close() already woke av_take */
    n.live=0;
    if(n.r){n.r->cfg_len=0;n.r->cfg_gen++;}
    return 0;
}
/* v4: flow-control view for aa_core (session thread). active = a v4 cicaalive is attached
 * and reports which frames the DSP has shown; done = highest AA frame seq that needs no
 * more waiting (shown, discarded by cicaalive, or dropped here). */
void av_native_fc(uint32_t *done,uint32_t *dspq,uint32_t *fps10,int *active)
{
    ring_hdr *r=n.r; uint32_t a,b; static uint64_t last_chk; static int alive=1; uint64_t t;
    if(!r || !n.live || !r->reader_pid || r->fc_ver!=RING_FC_VER) {*active=0;*done=0;*dspq=0;*fps10=0;return;}
    t=now_us();
    if(t-last_chk>500000u) {last_chk=t;alive=kill((pid_t)r->reader_pid,0)==0;}   /* cicaalive crashed: never wait for it */
    if(!alive) {*active=0;*done=0;*dspq=0;*fps10=0;return;}
    /* v4.5 (ported from v4.4B): no "DSP shows nothing for 1 s -> ACK at once" (v4.1) any more.
       v4.3 car log: every genuine never-shows session had the phone at 27-32 fps into a DSP that
       showed nothing (cicaalive.log 129-131, 418-425, 877-925), and every session start got a
       ~1 s 30 fps burst. Now the K window + hold timeout always apply while a live cicaalive
       reports: a DSP that shows nothing gets at most one frame per hold_ms (150 ms). */
    a=r->fc_done;b=r->fc_drop;
    *done=(int32_t)(b-a)>0?b:a; *dspq=r->fc_dspq; *fps10=r->fc_shown_fps10; *active=1;
}
void av_native_request_idr(void) { if(n.r && n.r->reader_pid) n.r->want_idr=IDR_R_LOST; }
/* aa_core asks: should we poke the phone for a new IDR (reader attached late)? */
int av_native_want_idr(void)
{
    uint32_t w;
    if(!n.r || !(w=n.r->want_idr)) return 0;
    n.r->want_idr=0;return (int)(w<=IDR_R_LOST?w:IDR_R_LEGACY);   /* v4.5.2: reason code */
}
