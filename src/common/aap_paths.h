/* Shared paths and switches. Every component (plugin, libcicaa, cicaalive,
 * dspload) uses only these. Nothing under AAP_DIR is written at runtime except
 * logs (only while AAP_LOGS_ON exists, "Logging" button) and the small mode files of
 * the plugin's buttons (zoom.on / wide.on, later aaaudio.on). */
#ifndef AAP_PATHS_H
#define AAP_PATHS_H
#define AAP_VERSION   "4.7.0-e61-j1"
#define AAP_DIR       "/mnt/hbdebug/aap"            /* HDD: binaries + certificate (installer) */
#define AAP_PLUGIN_SO "/usr/Hmi/data/ro/Plugins/AAP/AAPlugin.so"   /* as in AAPlugin.manifest */
#define AAP_LOGS_ON   AAP_DIR "/logs.on"            /* exists = logging enabled */
#define AAP_LOGDIR    AAP_DIR "/logs"               /* log files (only when enabled) */
#define AAP_ZOOM_ON   AAP_DIR "/zoom.on"            /* screen mode Fullscreen (Zoom Mode button) */
#define AAP_WIDE_ON   AAP_DIR "/wide.on"            /* screen mode Stretched */
#define AAP_AAUDIO_ON AAP_DIR "/aaaudio.on"         /* exists = AA audio over USB; missing = BT audio */
#define AAP_LIB       AAP_DIR "/libcicaa.so"
#define AAP_LIVE      AAP_DIR "/cicaalive"
#define AAP_DSPLOAD   AAP_DIR "/dspload"
#define AAP_DSP_IMG   AAP_DIR "/dvd_dm642_aa.bin"   /* DSP image patched at install from the car's own copy */
#define AAP_DSP_ORIG  "/mnt/EFS_RO/DSP/DM642/dvd_dm642.bin"
#define AAP_STOP      "/dev/shmem/aap.stop"         /* RAM: asks cicaalive to stop */
#define AAP_SEED      "/dev/shmem/aap.seed"         /* RAM: entropy chaining (CIC has no /dev/random) */
/* Optional read-only overrides (never created by the plugin): */
#define AAP_KEYMAP    AAP_DIR "/keymap.txt"         /* lines "cic_key android_key" */
#define AAP_VLEAD_TXT AAP_DIR "/vlead_ms.txt"       /* video lead in ms */
/* Video layout requested from the phone: 800x480 stream, AA draws its UI in a 720x360
 * area. width/height margin shrink the UI area, ui_config.margins (bottom/right) place
 * it in the top-left corner, so the plugin crops exactly (0,0,720,360).
 * Why 720 wide: the DM642 DVD decoder outputs at most 720 columns; with 800 columns the
 * right 80 were cut off (and full 800-px decoding needs more DSP patches, tested: heavy
 * white/black line noise). 720x360 + the AA status bar at the side looked best in the
 * car (sharp, no letterbox); 640x320/640x400 variants were less sharp.
 * The source rectangle is scaled 4:3 horizontally to 960x480 so the picture is not
 * distorted on the 1280x480 (wide pixel) CIC display. */
#define AAP_MARGIN_W  80
#define AAP_MARGIN_H  120
#define AAP_DPI       140
#define AAP_UI_MARGIN_BOTTOM 120
#define AAP_UI_MARGIN_RIGHT  80
/* sx sy sw sh (crop in the 800x480 stream), dx dy dw dh (on the 1280x480 display).
 * x = 256 leaves the CIC's left arc/menu column visible and centres the picture. */
#define AAP_GEOM_NORMAL     {0, 0, 720, 360, 256, 0,  960, 480}
#define AAP_GEOM_FULLSCREEN {0, 0, 720, 360,   0, 0,  960, 480}   /* same size, no CIC menu */
#define AAP_GEOM_STRETCHED  {0, 0, 720, 360,   0, 0, 1280, 480}   /* full width, distorted */
/* Video lead: PTS = arrival + lead. Car tests: 50 ms gives clearly the most direct
 * response; 150/300 ms only add latency (the DSP shows frames in its own clock anyway).
 * vlead_ms.txt can still raise it. */
#define AAP_VLEAD_MS  50
/* cicaa_input(kind, code, value) kinds (plugin -> libcicaa queue) */
#define CICAA_IN_KEY      1   /* code = Android keycode, value 1 down / 0 up */
#define CICAA_IN_REL      2   /* rotary: code 65536, value = signed steps */
#define CICAA_IN_BYEBYE   7   /* Disconnect button: end the AA session properly */
#define CICAA_IN_LOCATION 9   /* code = latitude, value = longitude, CIC units (2^32 = 360 deg) */
#define AAP_GEOM_TXT  AAP_DIR "/geom.txt"           /* "sx sy sw sh dx dy dw dh": overrides the built-in geometry */
#define AAP_VIDEO_TXT AAP_DIR "/video.txt"          /* "margin_w margin_h [dpi]" asked from the phone */
#define AAP_DRIVER_TXT AAP_DIR "/driver.txt"        /* "left" (default) or "right": driver seat */
#define AAP_GPS_TXT   AAP_DIR "/gps.txt"            /* "off": do not send the CIC position to the phone */
#define AAP_DAYNIGHT_TXT AAP_DIR "/daynight.txt"    /* "day" / "night": fixed AA day/night (upstream-1218) */
#define AAP_IDR_TXT   AAP_DIR "/idr_s.txt"          /* E61 v3: IDR refresh period in s (3..120), 0 = off; default 10 (v4: 30, v4.1: 0 = off) */
/* E61 v4: video flow control "K hold_ms guard_ms" (default v4.1: 7 150 3000; v4 was 2 250), or "off" (v3.1: ACK at once).
 * K = frames the DSP may be behind before the phone's next frame is ACKed, hold_ms = longest
 * an ACK is held, guard_ms = cicaalive skips to a new IDR if the DSP is that far behind. */
#define AAP_VFC_TXT   AAP_DIR "/vfc.txt"
#define AAP_IDRIVE_TXT AAP_DIR "/idrive.txt"        /* E61 v2: "off" = no iDrive -> phone, "invert" = rotary direction swapped */
/* E61 v3.1: car microphone + Android Auto voice. OPT-IN: only when mic.txt starts with "on".
 * Tokens after "on" (optional): voice=N (0..3, FACBMIC voice sent to the phone, default 2),
 * gain=N (1..16, default 1), noreply (assistant answer not played on FABSDS), noroute (no
 * speech audio connection 0x31: diagnostics only). No file / anything else = v3 behaviour.
 * v4.6.2-mic (docs/V4.6.2-MIC.md): route=own|cic|auto|none (who builds 0x31; default own =
 * v3.1, now also at the PTT press), hold (FACBMIC open while AA is shown; implied by cic/auto),
 * stop=back|search|home|off (2nd PTT press while the assistant runs; default back), dump
 * (logs on: first 30 s sent to the phone -> logs/mic16k.raw). */
#define AAP_MIC_TXT   AAP_DIR "/mic.txt"
#define AAP_MIC_LOG   AAP_LOGDIR "/cicaamic.log"    /* helper "cicaalive mic" (only with logs.on) */
/* E61 v2 "Fullscreen": the phone draws its UI in 720x270 (8:3, the shape of the 1280x480
 * screen) in the top-left corner; it is scaled to the whole display with square pixels.
 * dpi 120 keeps the AA layout at 960x360 dp (the default 720x360 @140 dpi is 823x411 dp). */
#define AAP_WIDE_MARGIN_H 210
#define AAP_WIDE_DPI      120
#define AAP_GEOM_E61_NORMAL {0, 0, 720, 360, 160, 0,  960, 480}   /* centred, CIC menu hidden */
#define AAP_GEOM_E61_WIDE   {0, 0, 720, 270,   0, 0, 1280, 480}   /* 8:3 UI on the full screen */
/* Buffered logging (v2): lines are collected in RAM and written by a background thread
 * at most every AAP_LOG_FLUSH_MS, so a slow HDD write never blocks the HMI, the USB
 * reader or the DSP feeder. At most AAP_LOG_MAX_PER_S lines per second per component. */
#define AAP_LOG_FLUSH_MS   2000
#define AAP_LOG_MAX_PER_S  40
#define AAP_ALAT_TXT  AAP_DIR "/alat.txt"       /* v4.6.1: media audio latency "alead_ms [keep_ms [over_ms]]" (default 200 43 64) or "off" (= v4.6) */
#define AAP_DSPDBG_TXT AAP_DIR "/dspdbg.txt"     /* v4.5.2: "N" = DSP debug level N kept all session + classified DSP log (logs ON only); absent = v4.5.1 */
#define AAP_ANAMORPH_TXT AAP_DIR "/anamorph.txt" /* v4.6.2: "wide" | "normal" [dpi] [par=N]: anamorphic 720x480 UI (needs the matching geom.txt), absent = off */
#define AAP_VTRIM_TXT AAP_DIR "/vtrim.txt"       /* v4.6.1: "off" or margin ms (20..1000) for the video PTS trim; default 60 */
#define AAP_VSESS_TXT AAP_DIR "/vsess.txt"       /* v4.6.8: parked tests of the planned DSP session change "off" | "N" s, deleted when read (sesslim.h) */
/* v4.6-net: aapnetd = USB-Ethernet maintenance link (docs/NET.md). Started once per boot by the
 * plugin (detached, low priority) when AAP_NETD and AAP_NET_KEY exist and net.txt is not "off". */
#define AAP_NETD      AAP_DIR "/aapnetd"
#define AAP_NET_DRV   AAP_DIR "/devn-asix-r1.so"     /* patched devn-asix (AX88772B/C RX fix, md5 fbbea50f...) */
#define AAP_NET_KEY   AAP_DIR "/net.key"             /* shared secret, 32+ hex chars (stick: AANET.KEY) */
#define AAP_NET_TXT   AAP_DIR "/net.txt"             /* "off" = plugin does not start aapnetd */
#define AAP_NET_LOG   AAP_LOGDIR "/aapnetd.log"      /* only while logs.on exists (else RAM ring, LOG command) */
#define AAP_NET_IP    "192.168.77.1"                 /* CIC side; laptop = 192.168.77.2 */
#define AAP_NET_MASK  "255.255.255.0"
#define AAP_NET_PORT  7700
#endif
