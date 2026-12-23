#!/usr/bin/env python3
"""v3.1: static checks for the car microphone / AA voice feature (E61 CIC 4.6.11).
usage: check_mic.py <repo> <HmiMain> <fs0.img> <fsx/740000> <toolchain/tools>
Every number the plugin, libcicaa and "cicaalive mic" rely on is re-derived from the car's
own binaries (user's HmiMain, flash dump fs0.img: boot IFS with io-audio/libasound, image 2
with the CIC's mic test and the speech PAL):
  PTT  vtable slot, handler code (incl. call literals) == kPttCode, called functions
       (valid/decode/notify), status type 12, getter prologue + field this+124, and that
       CSpeechActivationFilter::onMFLButton1 reads that getter (= the voice-control key).
  0x31 CSpeechActivationFilter::onISpeechDialogStatus builds connection 49 (0x31) with the
       same function the plugin's profile maps 0x08b9d308 (C4 request) to.
  io-audio  starter.cfg: hb_fpga, capture_devices=1, dindex 0 cap_name=FACBMIC, dindex 1
       play_name=FABSDS; the driver creates 1 capture subchannel per PCM.
  libasound exports every symbol mic.inc looks up; format 4 = "Signed 16-bit Little Endian".
  mic test (CicHighEceUsaSecond): /dev/snd/FACBMIC, capture mode 2, 11025 Hz, 4 voices,
       fragment 8192 - the values of mic.inc; speech PAL playback: special 0x201, start 2.
Not re-checked here (read from the disassembly, see NOTES_B.md): the hb_fpga driver gives each
PCM device at most one capture subchannel (ado_pcm_create cap_subchn = dindex < capture_devices)."""
import re, struct, sys, os
R, HMI, FS0, FSX, TT = sys.argv[1:6]
sys.path.insert(0, TT)
from elfq import Elf
bad = 0
def ok(cond, what):
    global bad
    print('%-4s %s' % ('OK' if cond else 'BAD', what)); bad += not cond
class Img:
    def __init__(s, path=None, data=None):
        s.d = data if data is not None else open(path, 'rb').read()
        ph, = struct.unpack_from('<I', s.d, 28); s.l = []
        for i in range(struct.unpack_from('<H', s.d, 44)[0]):
            p = struct.unpack_from('<8I', s.d, ph + 32 * i)
            if p[0] == 1: s.l.append((p[2], p[1], p[4]))
    def off(s, va):
        for v, o, n in s.l:
            if v <= va < v + n: return va - v + o
        raise KeyError(hex(va))
    def b(s, va, n): o = s.off(va); return s.d[o:o + n]
    def w(s, va): return struct.unpack('<I', s.b(va, 4))[0]
    def h(s, va): return struct.unpack('<H', s.b(va, 2))[0]
def calls(img, a0, a1):
    """bsrf targets of 'mov.l @(disp,pc),Rn ... bsrf Rn' in [a0,a1): [(pc, target, delay-slot insn)]"""
    lit = {}; out = []
    for pc in range(a0, a1, 2):
        i = img.h(pc)
        if i & 0xf000 == 0xd000: lit[(i >> 8) & 15] = img.w(((pc + 4) & ~3) + 4 * (i & 0xff))
        elif i & 0xf0ff == 0x0003 and (i >> 8) & 15 in lit:
            out.append((pc, (pc + 4 + lit[(i >> 8) & 15]) & 0xffffffff, img.h(pc + 2)))
    return out
src = open(os.path.join(R, 'src/plugin/AAPlugin.cpp')).read()
hm = Img(HMI); syms = Elf(HMI).defined()
def sv(n): s = syms.get(n); return s if isinstance(s, int) else s['value']
num = lambda name: int(re.search(name + r' = (0x[0-9a-f]+)UL', src).group(1), 16)
H, G, VAL, DEC = num('kPttHandler'), num('kPttGetter'), num('kPttValid'), num('kPttDecode')
print('== voice key (PTT), HmiMain')
vt = sv('_ZTVN22CPxyControlElementsMFL11CPTTButton1E')
ok(hm.w(vt + 32) == H, 'CPTTButton1 vtable %08x slot 6 = %08x (kPttHandler %08x)' % (vt, hm.w(vt + 32), H))
tab = [int(x, 16) for x in re.findall(r'0x([0-9a-f]{8})UL', src[src.index('kPttCode[53] = {'):src.index('};', src.index('kPttCode[53]'))])]
ok(len(tab) == 53 and list(struct.unpack('<53I', hm.b(H, 212))) == tab, 'kPttCode == HmiMain %08x..%08x (212 bytes)' % (H, H + 212))
cs = calls(hm, H, H + 0xa4)
tg = [t for _, t, _ in cs]
ok(tg.count(VAL) == 2 and DEC in tg and tg.count(0x088dd29c) == 2,
   'handler calls valid %08x x2, decode %08x, notify 088dd29c x2: %s' % (VAL, DEC, ' '.join('%08x' % t for t in tg)))
dcall = [c for c in cs if c[1] == DEC]
ok(dcall and dcall[0][2] == 0xe603, 'decode(msg, this+124, 3): delay slot "mov #3,r6"')
ok(b'\x0c\x88' in hm.b(H, 0x50), 'status message type: "cmp/eq #12,r0" on msg+8')
ok(hm.b(G, 12) == struct.pack('<3I', 0x2f962f86, 0x2fe62fc6, 0xc70e4f22), 'getter %08x prologue = kKeyGetterSig' % G)
gw = [hm.h(G + i) for i in range(0, 0x40, 2)]
ok(any(gw[i:i + 2] == [0x7140, 0x511f] for i in range(len(gw) - 1)), 'getter reads this+124 (add #64 ; mov.l @(60))')
mfl = sv('_ZN23CSpeechActivationFilter12onMFLButton1EP17CSvcFunctionProxy')
ok(G in [t for _, t, _ in calls(hm, mfl, mfl + 268)], 'CSpeechActivationFilter::onMFLButton1 (%08x) reads the PTT getter' % mfl)
mb = hm.b(mfl, 0x6c)
ok(b'\x01\x88' in mb, 'v4.6.2 cic path: onMFLButton1 starts the BMW voice activation only for value 1 ("cmp/eq #1,r0")')
nt = [hm.b(pc - 6, 12) for pc, t, _ in cs if t == 0x088dd29c]     # the code before / after each notify call
hook = src[src.index('static int ptt_hook('):src.index('static void ptt_install(void* self) {')]
ok(len(nt) == 2 and b'\x50\x74' in nt[0] and b'\x70\x74' in nt[1] and hook.count('orig(self, msg)') == 1 and 'zbe_push_notify(self);' in hook,
   'mic2: cic path does the handler\'s own two notify calls (this+80, this+112) and never passes the read message on')
ok('"_ZTVN22CPxyControlElementsMFL11CPTTButton1E"' in src and '84, 1' in src, 'plugin hooks CPTTButton1, sends KEYCODE_SEARCH 84')
print('== speech connection 0x31')
prof = open(os.path.join(R, 'src/plugin/iba_profiles.h')).read()
e61 = prof[prof.index('kXlatE61[] = {'):]
c4 = int(re.search(r'\{0x08b9d308UL, (0x[0-9a-f]+)UL\}', e61).group(1), 16)
rel = int(re.search(r'\{0x08b9d460UL, (0x[0-9a-f]+)UL\}', e61).group(1), 16)
sd = sv('_ZN23CSpeechActivationFilter21onISpeechDialogStatusEP17CSvcFunctionProxy')
ids = [(pc, ds) for pc, t, ds in calls(hm, sd, sd + 784) if t == c4]
ok(any(ds == 0xe631 for _, ds in ids), 'onISpeechDialogStatus %08x builds 0x31 via %08x (= profile C4 request): %s' %
   (sd, c4, ' '.join('%08x/%04x' % x for x in ids)))
ok('mr_issue(1, (unsigned short)g_mic_rid)' in src and src.count('mr_issue(0, (unsigned short)g_mic_rid)') == 2 and 'mr_issue(1, 0xc4)' in src and
   'g_mic_rid = tok(p, "rid=2c") ? 0x2c : 0x31;' in src and 'if (tok(p, "route=most")) g_mic_rid = 0x2e;' in src,
   'plugin requests/releases 0x31 (rid=2c: 0x2C, route=most/rid=2e: 0x2E), C4 again')
ok(any(ds == 0xe62c for _, ds in ids), 'onISpeechDialogStatus also builds 0x2C via the same function (rid=2c is a BMW id)')
ok(c4 == 0x0892074c and rel == 0x08920884, 'profile E61: request %08x release %08x' % (c4, rel))
print('== boot IFS (fs0.img): io-audio + libasound')
try:
    import lzo
except ImportError:
    lzo = None
ok(lzo is not None, 'python-lzo available')
fs = open(FS0, 'rb').read()
base = 0x280000
hd = struct.unpack_from('<IHBBHHIIIIIIIIIH', fs, base)
ok(hd[0] == 0x00ff7eeb and hd[2] & 0x1c == 0x08, 'startup header at 0x280000, LZO-compressed IFS')
p = base + hd[11]; ifs = bytearray()
while lzo:
    n = struct.unpack_from('>H', fs, p)[0]; p += 2
    if not n: break
    ifs += lzo.decompress(fs[p:p + n], False, 1 << 18); p += n
ifs = bytes(ifs)
def ifs_file(name):
    dir_off, = struct.unpack_from('<I', ifs, 16); q = dir_off
    while True:
        size, _, _, mode = struct.unpack_from('<HHII', ifs, q)
        if size < 24 or size > 1024: return None
        if mode & 0o170000 == 0o100000:
            off, fsz = struct.unpack_from('<II', ifs, q + 24)
            if ifs[q + 32:q + size].split(b'\0')[0].decode('latin1') == name: return ifs[off:off + fsz]
        q += size
st = ifs_file('etc/starter.cfg') or b''
args = re.search(rb'<Name>/sbin/io-audio</Name>\s*<Args>([^<]*)</Args>', st)
a = args.group(1).decode() if args else ''
ok('-d hb_fpga' in a and 'capture_devices=1' in a and 'dindex=0,cap_fpga_offset' in a and a.endswith('cap_name=FACBMIC'),
   'starter.cfg io-audio: capture device 0 = FACBMIC')
pl = re.findall(r'dindex=(\d),play_fpga_offset=[^,]+,play_dma_channel=\d,play_interrupt_vector=\d,play_name=(\w+)', a)
ok(('1', 'FABSDS') in pl, 'starter.cfg io-audio playback devices: %s' % pl)
asd = ifs_file('lib/libasound.so.2')
ok(asd is not None, 'lib/libasound.so.2 in the boot IFS (%d bytes)' % (len(asd or b'')))
if asd:
    tmp = os.path.join(R, 'out/open/build/libasound.so.2.car'); open(tmp, 'wb').write(asd)
    ex = Elf(tmp).defined()
    mic = open(os.path.join(R, 'src/cicaalive/mic.inc')).read()
    need = re.findall(r'SYM\(\w+, "(\w+)"\)', mic)
    ok(len(need) == 13 and all(n in ex for n in need), 'libasound exports all %d symbols mic.inc uses' % len(need))
    ai = Img(data=asd)
    f = ex['snd_pcm_get_format_name']; f = f if isinstance(f, int) else f['value']
    # prologue: mova L,r0 ; mov.l L,r12 ; add r0,r12 -> r12 = L + [L]; switch: mova T,r0 ; ... braf r1
    L = ((f + 6 + 4) & ~3) + 4 * (ai.h(f + 6) & 0xff); got = (L + ai.w(L)) & 0xffffffff
    tpc = next(pc for pc in range(f, f + 0x40, 2) if ai.h(pc) & 0xff00 == 0xc700 and pc > f + 8)
    T = ((tpc + 4) & ~3) + 4 * (ai.h(tpc) & 0xff)
    braf = next(pc for pc in range(tpc, tpc + 16, 2) if ai.h(pc) & 0xf0ff == 0x0023)
    case4 = braf + 4 + struct.unpack('<h', ai.b(T + 8, 2))[0]
    lit = ai.w(((case4 + 4) & ~3) + 4 * (ai.h(case4) & 0xff))
    s4 = ai.b((got + lit) & 0xffffffff, 28)
    ok(s4 == b'Signed 16-bit Little Endian\0', 'snd_pcm_get_format_name(4) = %r' % s4.split(b'\0')[0])
    hb = ifs_file('lib/dll/deva-ctrl-hb_fpga.so')
    ok(hb is not None and b'cap_fpga_offset' in hb and b'dindex' in hb, 'deva-ctrl-hb_fpga.so present (dindex/cap_ options)')
print('== CIC mic test / speech PAL (image 2)')
ci = Img(os.path.join(FSX, 'usr/HBproject/CicHighEceUsaSecond'))
ok(ci.b(0x0978ce88, 17) == b'/dev/snd/FACBMIC\0' and ci.w(0x0831bbc8) == 0x0978ce88, 'mic test opens "/dev/snd/FACBMIC"')
ok(ci.h(0x0831ba1c) == 0xe602, 'snd_pcm_open_name(..., 2 = capture)')
ok(ci.h(0x0831bbb2) == 11025 and ci.h(0x0831bbb6) == 8192 and ci.h(0x0831bbae) == 0x384 and ci.h(0x0831bbb0) == 0x2f0,
   'channel_params: rate 11025, fragment 8192, params struct 0x2f0 bytes')
ok(ci.h(0x0831ba9e) == 0xe104 and ci.h(0x0831baa2) == 0x1b19 and ci.h(0x0831bab2) == 0x1b17,
   'voices (@36) = 4, format (@28) = 4')
pa = Elf(os.path.join(FSX, 'usr/lib/libpal_audio.so')); pi = Img(os.path.join(FSX, 'usr/lib/libpal_audio.so'))
op = pa.defined()['StarRec_PAL_AudioOut_Open_Device']; op = op if isinstance(op, int) else op['value']
ok(op < 0x2580 < op + 0x400 and pi.h(0x2580) == 0x201 and pi.h(0x246e) == 0xe202, 'speech PAL playback: special 0x201, start mode 2')
m = open(os.path.join(R, 'src/cicaalive/mic.inc')).read()
ok('#define CAP_RATE 11025' in m and '#define CAP_VOICES 4' in m and '#define CAP_FRAG 8192' in m and
   'put32(p, P_FORMAT, 4)' in m and 'P_SPECIAL, 0x201' in m and 'put32(p, P_START, 2)' in m, 'mic.inc uses these values')
ok('P_START = 0x1d8' in m and 'P_FRAG = 0x1e8' in m and 'S_MIXGID = 0x268' in m, 'mic.inc params offsets = the BMW callers\' stores')
print('== v4.6.4: ConnectionMaster (CicHighEceUsaSecond): connID table, refusal code')
# CMConnectionIdTable: 98 records x 32 bytes at 0x097ad020: u16 connID, u32 src enum @4, u32 sink enum @8,
# MOST src FBlock/Inst/Nr @16..18, sink FBlock/Inst/Nr @19..21 (lookups 0x0838c8f4/0x0838c930 scan it)
def cmrec(cid):
    for i in range(98):
        r = ci.b(0x097ad020 + 32 * i, 32)
        if struct.unpack_from('<H', r)[0] == cid: return struct.unpack_from('<II', r, 4), tuple(r[16:22])
ok(ci.w(0x0838c92c) == 0x097ad020 and ci.w(0x0838c968) == 0x097ad020, 'getSource/getSink scan the table at 097ad020')
ok(cmrec(0x31) == ((30, 0), (0xce, 2, 1, 0x22, 1, 3)), '0x31 = eSRC_SDS (CE/02/01) -> eSNK_SPEAKERS (amp 22/01/03): speech prompt OUTPUT')
ok(cmrec(0x2e) == ((45, 1), (0x26, 0, 1, 0xce, 2, 1)), '0x2E = eSRC_MIC (MicrophoneInput 26/00/01) -> eSNK_SDS (CE/02/01): mic INTO the CIC speech input')
ok(cmrec(0x2c) == ((45, 2), (0x26, 0, 1, 0x11, 2, 1)), '0x2C = eSRC_MIC -> eSNK_SDS_BASIS (SpeechRecognition 11/02/01)')
ok(cmrec(0xc4) == ((60, 0), (0x24, 0x26, 1, 0x22, 1, 2)), '0xC4 = eSRC_IBA (AuxIn 24/26/01) -> speakers (22/01/02)')
ok(ci.b(0x0838f578, 2) == b'\x42\xe1' and ci.w(0x0838f618) == 0x097af44c and
   ci.b(0x097af44c, 29) == b'===> CM: sendErrorAck(built? ', 'CM sendErrorAck (0838f550) always sends ErrorCode 0x42 = 66 (our err=66)')
ok(ci.b(0x097a9a50, 46) == b'CMPluginHandler: canConnIDBeBuiltUp( 0x%02X ) ', 'refusal reason strings: canConnIDBeBuiltUp source/sink NOT ready')
ok(b'CMExtMicPlugin: coding value for fMIC_OVER_MOST' in ci.d and b'/dev/sysregs/MicMostEn' in ci.d, 'CMExtMicPlugin: MIC_OVER_MOST -> ext MIC (MicrophoneInput LogDev), /dev/sysregs/MicMostEn')
ok(b'[iSpeech] Building Highsyncconnection (ID 0x%x)' in hm.d and b'[iSpeech] Dialog start not allowed - (Forbidden by current language)' in hm.d,
   'HmiMain: the "3 extra id-49 calls" before the 0x31 build are 2 traces + a 5 s timer; BMW dialog start is gated by SVS language')
print('== mic-up1218: route=up (upstream 0x2E mic / 0x58 voice on FABNavi)')
ok(cmrec(0x58) == ((33, 0), (0x52, 0, 1, 0x22, 1, 4)), '0x58 = src enum 33 (FBlock 52/00/01) -> speakers (amp 22/01/04)')
# the enum name (upstream: eSRC_NAV_AUTO) is not re-derived here: no CM enum->name table found
ok(('0', 'FABNavi') in pl, 'starter.cfg io-audio: playback device 0 = FABNavi')
cfg = open(os.path.join(FSX, 'etc/sss/ru_RU/default.cfg'), 'rb').read()
ok(b'DeviceID_FABNavi  = PAL,1,FRAME,1024,22050,7,0,5,0' in cfg and b'DeviceID_FABSDS   = PAL,1,FRAME,1024,22050,7,0,5,0' in cfg,
   'etc/sss: FABNavi (AmxPrompting_2) has the same device line as FABSDS (22050 Hz mono frame 1024): same pb_open params')
ok('g_mic_rt == MRT_UP' in src and 'up_gate(0); break; }' in src and 'if (st == MR_HELD && g_up.conn == 0x58) up_gate(1);' in src and
   '(lvl == 2 && !g_mic_nofab) ? 0x58 : (lvl || early) ? 0x2e : 0' in src,
   'plugin route=up: 0x2E for mic/PTT, 0x58 for voice; FABNavi gate opens only on the 0x58 ACK, closes before its release')
mi = open(os.path.join(R, 'src/cicaalive/mic.inc')).read()
ok('"/dev/snd/FABNavi"' in mi and 'navi ? 0 : 1' in mi, 'helper: FABNavi = card 0 device 0 when pb_navi')
print('MIC CHECK:', 'OK' if not bad else '%d problems' % bad)
sys.exit(1 if bad else 0)
