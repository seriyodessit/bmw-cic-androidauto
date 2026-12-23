/* v3.1 MIC1: shared memory between libcicaa (HmiMain, AA session thread) and the helper
 * process "cicaalive mic" that owns the car's audio devices (so libasound never runs
 * inside HmiMain: a hang or crash there only ends the helper).
 *
 * Car audio, E61 CIC 4.6.11 (proven statically, see tools/openplugin/NOTES_B.md "v3.1"):
 *   io-audio -d hb_fpga (boot IFS etc/starter.cfg): card 0, capture device 0 FACBMIC
 *   (1 capture subchannel = one opener at a time), playback 1 FABSDS (speech prompts).
 *   FACBMIC raw params used by the CIC's own mic test (CicHighEceUsaSecond 0x0831ba14):
 *   11025 Hz, 4 voices, S16_LE (format 4), block mode, fragment 8192 bytes.
 *   The speech dialog (scp, SAIP) reads voice 2 of FACBMIC at 11025 Hz.
 * The helper turns that into what Android Auto wants: 16 kHz mono S16LE (one voice,
 * DC-blocked, resampled), written into the ring below. libcicaa sends 1024-byte packets.
 * The assistant's answer (AA channel 5, ring 1 of /cicaa_audio) is played by the helper
 * on FABSDS (22050 Hz mono, as the CIC's own prompter) while libcicaa sets want_play.
 *
 * Writers: libcicaa = want_*, quit, voice, gain; helper = everything else. All words are
 * single aligned 32-bit stores (SH4: atomic), no locks across processes. */
#ifndef AA_MIC_H
#define AA_MIC_H
#include <stdint.h>
#define MIC_NAME   "/cicaa_mic"
#define MIC_MAGIC  0x4d494331u        /* 'MIC1' */
#define MIC_RING   65536u             /* bytes of 16 kHz mono S16LE (2 s), power of two */
enum { MIC_IDLE = 0, MIC_OPENING = 1, MIC_RUNNING = 2, MIC_FAILED = 3 };
typedef struct {
    uint32_t magic, ring;
    volatile uint32_t want_cap;       /* libcicaa: 1 = capture FACBMIC now */
    volatile uint32_t want_play;      /* libcicaa: 1 = play AA speech (ch5) on FABSDS now */
    volatile uint32_t quit;           /* libcicaa: helper must exit */
    volatile uint32_t voice, gain;    /* libcicaa: FACBMIC voice 0..3, gain 1..16 */
    volatile uint32_t cap_state, play_state;   /* helper: MIC_* */
    volatile int32_t  cap_err, play_err;       /* helper: last libasound result (<0) */
    volatile uint32_t wpos;           /* helper: monotonic bytes written into the ring */
    volatile uint32_t beat;           /* helper: +1 every loop (alive) */
    volatile uint32_t rms[4];         /* helper: RMS of each FACBMIC voice, last ~1 s */
    volatile uint32_t cap_reads, cap_errs, play_frags, play_errs;
    volatile uint32_t helper_pid;
    volatile uint32_t dump;           /* v4.6.2 libcicaa: 1 = helper saves the 16 kHz stream (logs on) */
    volatile uint32_t peak[4];        /* v4.6.2 helper: peak |sample| of each voice, last ~1 s */
    volatile uint32_t nonzero;        /* v4.6.2 helper: frames with any voice != 0 since open */
    volatile uint32_t pb_navi;        /* mic-up1218 libcicaa: 1 = answer/prompt playback on FABNavi (device 0,
                                         under connection 0x58) instead of FABSDS; was pad[0] (size unchanged) */
} mic_hdr;
#define MIC_BYTES (sizeof(mic_hdr) + MIC_RING)
static inline uint8_t *mic_data(mic_hdr *h) { return (uint8_t *)(h + 1); }
#endif
