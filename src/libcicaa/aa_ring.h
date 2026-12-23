/* v47 LIVE1: shared-memory ring HmiMain(libcicaa) -> cicaalive (own DSP writer).
 * Single producer (libcicaa ring thread), single consumer (cicaalive).
 * Producer never blocks: drops when full and then waits for next IDR.
 * Latest avcC kept in header so a late reader can start without a config record. */
#ifndef AA_RING_H
#define AA_RING_H
#include <stdint.h>
#define RING_NAME   "/cicaa_live"
#define RING_MAGIC  0x4c495631u   /* 'LIV1' */
#define RING_DATA   (2u*1024u*1024u)
#define RING_CFGMAX 512u
#define REC_FRAME   2u
#define REC_WRAP    0xffffu
typedef struct {
    uint32_t magic, size;
    volatile uint32_t wpos, rpos;     /* byte offsets in data[] */
    volatile uint32_t reader_pid;     /* set by cicaalive while attached, 0 when gone */
    volatile uint32_t want_idr;       /* reader asks producer for a fresh IDR */
    volatile uint32_t cfg_gen, cfg_len;
    volatile uint32_t frames_in, frames_drop, width, height;
    uint8_t cfg[RING_CFGMAX];         /* avcC */
    /* v4 video flow control (was pad[8], same size). libcicaa holds the AA video ACK of a
       frame until the DSP has shown all but RING_FC_K of the frames before it, so the phone
       can never run ahead of the DSP (see aa_core.c on_video / fc_*).
       Frame seq numbers are global in HmiMain (never reset), so values survive sessions. */
    volatile uint32_t fc_ver;         /* cicaalive: RING_FC_VER while it reports progress, else 0 */
    volatile uint32_t fc_done;        /* cicaalive: highest frame seq shown on screen or discarded */
    volatile uint32_t fc_drop;        /* libcicaa worker: highest frame seq dropped before the ring */
    volatile uint32_t fc_dspq;        /* cicaalive: frames sent to the DSP and not shown yet (log) */
    volatile uint32_t fc_shown_fps10; /* cicaalive: frames shown per second x10, last second (log) */
    volatile uint32_t fc_put;         /* libcicaa worker: seq of the last frame written to the ring */
    volatile uint32_t fc_alive;       /* cicaalive: +1 per newly shown frame (v4.1) */
    uint32_t pad[1];
} ring_hdr;
#define RING_FC_VER 0x46433031u       /* 'FC01' */
/* v4.5.2: want_idr carries the reason (any non-zero value = IDR wanted, as before) */
#define IDR_R_LEGACY   1u   /* unknown / old reader */
#define IDR_R_SESSION  2u   /* cicaalive opened a DSP session (start / recovery / reboot) */
#define IDR_R_WAIT     3u   /* still waiting for an IDR, re-request every 3 s */
#define IDR_R_REFRESH  4u   /* periodic refresh (idr_s.txt, default off) */
#define IDR_R_DRAIN    5u   /* backlog drained after a resync / guard */
#define IDR_R_LOST     6u   /* libcicaa: a video message was lost (reassembly) */
typedef struct { uint32_t kind, len, idr, seq; uint64_t pts_us; } ring_rec; /* + len bytes, 4-aligned; seq = AA frame number (v4) */
#define RING_BYTES (sizeof(ring_hdr)+RING_DATA)
#endif
