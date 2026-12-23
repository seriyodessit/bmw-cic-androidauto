#!/bin/bash
# build_plugin.sh - build AAPlugin.so for the BMW CIC (QNX 6.3.2, SH4 LE) with the open
# toolchain in ~/bmw-e61/toolchain (Ubuntu gcc-sh4-linux-gnu 13 + binutils 2.42, own crti,
# link-only stubs generated from the car's own libraries). No QNX Momentics.
# Output: <repo>/out/open/AAPlugin.so (+ AAPlugin.xml, AAPlugin.manifest from src/plugin).
# Then: static checks (toolchain/tools/verify.py against the car's libs), a check that
# every imported C++ name is exported by the car's libAppFramework/libCoreFramework, and
# the HmiMain profile emulation (port/tools/verify_profile.py) for the E61 4.6.11 profile.
set -euo pipefail
R=$(cd "$(dirname "$0")/../.." && pwd)                 # repo root (aap-port)
T=${TOOLCHAIN:-$HOME/bmw-e61/toolchain}
PORT=${PORT:-$HOME/bmw-e61/port}
HMI=${HMI:-$HOME/bmw-e61/probe/HmiMain}
O=$R/out/open; B=$O/build; mkdir -p "$B"
CC=sh4-linux-gnu-gcc; CXX=sh4-linux-gnu-g++; LD=sh4-linux-gnu-ld
LIBGCC=$($CC -m4 -ml -print-libgcc-file-name)
GCCINC=$($CC -print-file-name=include)
# same code-gen flags as toolchain/build_hello.sh (proven static ABI match), C++ as the
# toolchain's C++ test library; -Os like upstream build.py.
CFLAGS="-m4 -ml -Os -Wall -nostdinc -isystem $GCCINC -I$T/include -fno-stack-protector \
 -U_FORTIFY_SOURCE -fno-asynchronous-unwind-tables -fno-unwind-tables -matomic-model=none \
 -fno-common -ftls-model=global-dynamic -D__QNX__ -D__QNXNTO__ -D__SH__ -D__LITTLEENDIAN__ -Wa,--isa=sh4"
CXXFLAGS="$CFLAGS -fno-exceptions -fno-rtti -fno-threadsafe-statics -fcheck-new -nostdinc++ -fPIC -std=gnu++11 -fvisibility-inlines-hidden"
LDFLAGS="-EL -m shlelf_linux --hash-style=sysv -z now -z norelro -z nocombreloc --no-eh-frame-hdr \
 --build-id=none -z noexecstack -z max-page-size=0x1000 -z common-page-size=0x1000 --no-as-needed \
 -L$T/stubs -T $T/ldscripts/qnx_shared.x -shared -z defs"

$CC $CFLAGS -fPIC -DQNX_SHARED -c "$T/crt/crti.c" -o "$B/crti_pic.o"
$CXX $CXXFLAGS -I"$R/src/plugin" -I"$R/src/common" -c "$R/src/plugin/AAPlugin.cpp" -o "$B/AAPlugin.o"
# NEEDED order as the HmiMain loads them; all four are on the CIC (boot IFS / /lib/dll).
$LD $LDFLAGS -soname AAPlugin.so -o "$O/AAPlugin.so" "$B/crti_pic.o" "$B/AAPlugin.o" \
  -l:libAppFramework.A.so -l:libCoreFramework.A.so -l:libecpp-ne.so.4 -lc "$LIBGCC"
cp "$O/AAPlugin.so" "$B/AAPlugin.so.unstripped"
sh4-linux-gnu-strip --strip-unneeded -R .comment "$O/AAPlugin.so"
python3 -I "$T/tools/qnxfix.py" "$O/AAPlugin.so"
# v2: the E61 4.6.11 XML has no <terminalUI> (on this firmware it is the AUX page);
# XML=AAPlugin.xml builds with the upstream E9x XML.
cp "$R/src/plugin/${XML:-AAPlugin_e61.xml}" "$O/AAPlugin.xml"
cp "$R/src/plugin/AAPlugin.manifest" "$O/"

echo "== static checks (toolchain/tools/verify.py, car libs in $T/sysroot/lib)"
python3 -I "$T/tools/verify.py" "$T/sysroot/lib" "$O/AAPlugin.so" | tee "$B/verify.txt"
grep -q "ALL CHECKS PASSED" "$B/verify.txt"

echo "== imports vs. car exports (mangled names)"
python3 -I - "$O/AAPlugin.so" "$T/sysroot/lib" "$T/tools" > "$B/imports.txt" <<'PY'
import sys, os
sys.path.insert(0, sys.argv[3])
from elfq import Elf
so = Elf(sys.argv[1]); lib = sys.argv[2]
prov = {}
for n in so.needed:
    for name, s in Elf(os.path.join(lib, n)).defined().items(): prov.setdefault(name, n)
bad = 0
for s in so.syms:
    if s['shndx'] == 0 and s['name']:
        where = prov.get(s['name'])
        print('%-80s %s' % (s['name'], where or 'MISSING'))
        bad += where is None
banned = [s['name'] for s in so.syms if 'addHandlerWithMap' in s['name']]
print('addHandlerWithMap imported:', banned or 'no')
sys.exit(1 if bad or banned else 0)
PY
cat "$B/imports.txt"

echo "== E61 4.6.11 profile emulation (port/tools/verify_profile.py)"
awk '/^static const IbaXlat kXlatE61/,/^};/' "$R/src/plugin/iba_profiles.h" > "$B/profile_e61.txt"
awk '/^static const IbaSigFix kSigFixE61/,/^};/' "$R/src/plugin/iba_profiles.h" >> "$B/profile_e61.txt"
HMI_PROFILE_PY="$R/tools/hmi_profile.py" python3 -I "$PORT/tools/verify_profile.py" "$HMI" "$B/profile_e61.txt" | tee "$B/profile_check.txt"
sha256sum "$O/AAPlugin.so" "$O/AAPlugin.xml" "$O/AAPlugin.manifest" | tee "$O/SHA256SUMS.txt"
echo "== profile selection over all profiles (tools/openplugin/select_emul.py)"
python3 -I "$R/tools/openplugin/select_emul.py" "$HMI" | tee "$B/select.txt"
grep -q "E61 4.6.11) *MATCH" "$B/select.txt"
echo "== iDrive (CCS) / reverse-gear hook tables vs. HmiMain (tools/openplugin/check_zbe.py)"
python3 -I "$R/tools/openplugin/check_zbe.py" "$R/src/plugin/AAPlugin.cpp" "$HMI" "$T/tools" | tee "$B/zbe_check.txt"
echo "== v3.1 car microphone / voice key vs. HmiMain, boot IFS, CIC libs (tools/openplugin/check_mic.py)"
python3 -I "$R/tools/openplugin/check_mic.py" "$R" "$HMI" "${FS0:-$HOME/bmw-e61/probe/fs0.img}" "${FSX:-$PORT/fsx/740000}" "$T/tools" | tee "$B/mic_check.txt"
echo "== hud-send fingerprints vs. HmiMain and the navigation process"
python3 -I "$R/tools/open/test/hud_send_host_test.py" "$R" "$HMI" "${FSX:-$PORT/fsx/740000}/usr/HBproject/CicHighEceUsaSecond" | tee "$B/hud_send_check.txt"
python3 -I -c "import xml.dom.minidom,sys; xml.dom.minidom.parse(sys.argv[1])" "$O/AAPlugin.xml" && echo "XML well-formed: $O/AAPlugin.xml"
echo "BUILD OK: $O/AAPlugin.so"
