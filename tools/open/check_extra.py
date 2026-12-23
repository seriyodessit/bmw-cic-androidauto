#!/usr/bin/env python3
"""check_extra.py <out/open> - extra static checks on top of toolchain/tools/verify.py:
 - list every undefined symbol per output and which car library provides it
 - libcicaa.so exports exactly what the plugin uses (cicaa_*) and the libdspipc imports of
   cicaalive are among the 10 known exports
 - no reference to symbols the car libc lacks (ClockCycles, __stack_chk_fail, explicit_bzero, ...)"""
import sys, os
sys.path.insert(0, os.path.expanduser('~/bmw-e61/toolchain/tools'))
from elfq import Elf
o = sys.argv[1]
cl = os.path.join(o, 'build', 'carlibs')
libs = {f: Elf(os.path.join(cl, f)) for f in os.listdir(cl)}
bad = 0
for name in ('libcicaa.so', 'cicaalive', 'dspload', 'aapnetd', 'test/cicaa_probe'):
    e = Elf(os.path.join(o, name))
    und = sorted(s['name'] for s in e.syms if s['shndx'] == 0 and s['name'])
    by = {}
    for u in und:
        src = [n for n in e.needed if n in libs and u in libs[n].defined()]
        by.setdefault(src[0] if src else 'MISSING', []).append(u)
    print('== %s NEEDED=%s' % (name, e.needed))
    for k, v in sorted(by.items()):
        print('   %-14s %3d: %s' % (k, len(v), ' '.join(v)))
        if k == 'MISSING': bad += 1
e = Elf(os.path.join(o, 'libcicaa.so'))
exp = {s['name'] for s in e.syms if s['shndx'] != 0 and s['name']}
need = {"cicaa_start", "cicaa_status", "cicaa_result", "cicaa_busy", "cicaa_input", "cicaa_projection", "cicaa_project", "cicaa_set_layout", "cicaa_layout", "cicaa_hud",
        "cicaa_mic_route", "cicaa_mic_routed", "cicaa_mic_allow", "cicaa_event", "cicaa_voice_active",
        "cicaa_speech_want", "cicaa_voice_conn", "cicaa_voice_busy"}
miss = need - exp
print('libcicaa exports plugin API:', 'OK' if not miss else 'MISSING %s' % miss)
bad += bool(miss)
dsp = {'dspipc_alloc', 'dspipc_closechannel', 'dspipc_create', 'dspipc_destroy', 'dspipc_drain', 'dspipc_free',
       'dspipc_opencommandchannel_prio', 'dspipc_openstreamchannel_prio', 'dspipc_senddata', 'dspipc_sendmessage'}
e = Elf(os.path.join(o, 'cicaalive'))
used = {s['name'] for s in e.syms if s['shndx'] == 0 and s['name'].startswith('dspipc_')}
real = libs['libdspipc.so'].defined()
print('cicaalive dspipc imports:', sorted(used), 'all in car libdspipc:', used <= set(real), 'subset of the 10:', used <= dsp)
bad += not (used <= set(real) and used <= dsp)
FORBID = ('ClockCycles', '__stack_chk_fail', '__stack_chk_guard', 'explicit_bzero', 'memset_s', 'getrandom',
          '__atomic_', '__sync_', '__tls_get_addr', '__cxa_guard_', '_Unwind_')
for name in ('libcicaa.so', 'cicaalive', 'dspload', 'aapnetd', 'test/cicaa_probe'):
    e = Elf(os.path.join(o, name))
    hit = [s['name'] for s in e.syms if s['shndx'] == 0 and s['name'].startswith(FORBID)]
    if hit: print('FORBIDDEN in %s: %s' % (name, hit)); bad += 1
print('EXTRA:', 'OK' if not bad else '%d problems' % bad)
sys.exit(1 if bad else 0)
