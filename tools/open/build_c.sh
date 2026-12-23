#!/bin/bash
# build_c.sh - build the C components of AAPlugin for the BMW CIC (QNX 6.3.2, SH4 LE) with the
# open toolchain (Ubuntu gcc-sh4-linux-gnu 13 + binutils, own crt/ldscripts/stubs from ~/bmw-e61/toolchain,
# hand-written QNX headers in tools/open/include). Outputs: out/open/{libcicaa.so,cicaalive,dspload}
# plus out/open/test/cicaa_probe. Static checks via toolchain/tools/verify.py at the end.
# Rebuilds everything from the current tree every run (src/dspload/dspload.c included).
set -euo pipefail
R=$(cd "$(dirname "$0")/../.." && pwd)            # repo root
T=${TOOLCHAIN:-$HOME/bmw-e61/toolchain}             # proven open toolchain (crt, ldscripts, stubs, tools)
CARLIB=${CARLIB:-$HOME/bmw-e61/port/fsx/740000/lib} # car libs (libdspipc.so) from the user's own dump
INC=$R/tools/open/include
O=$R/out/open; B=$O/build; mkdir -p "$O/test" "$B/obj" "$B/stubs" "$B/carlibs"
MB=${MBEDTLS_DIR:-$R/third_party/mbedtls}
MB_SHA=a7e8bcbec0e6f761b4af24f25677626b35f762f68eef79c08677a363212d11f6   # mbedtls-3.6.7.tar.bz2 (GitHub release)

# --- mbed TLS 3.6.7 source (Apache-2.0), fetched once, never modified in place
if [ ! -f "$MB/library/ssl_tls.c" ]; then
  tb=$B/mbedtls-3.6.7.tar.bz2
  [ -f "$tb" ] || curl -fsSL -o "$tb" https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.7/mbedtls-3.6.7.tar.bz2
  echo "$MB_SHA  $tb" | sha256sum -c -
  mkdir -p "$MB"
  python3 -I -c "import tarfile,sys; t=tarfile.open(sys.argv[1]); t.extractall(sys.argv[2], filter='data')" "$tb" "$B/mbx"
  cp -a "$B/mbx/mbedtls-3.6.7/." "$MB/"; rm -rf "$B/mbx"
fi
grep -q 'MBEDTLS_VERSION_STRING  *"3.6.7"' "$MB/include/mbedtls/build_info.h" || { echo "need mbed TLS 3.6.7"; exit 1; }

CC=sh4-linux-gnu-gcc; LD=sh4-linux-gnu-ld; STRIP=sh4-linux-gnu-strip
LIBGCC=$($CC -m4 -ml -print-libgcc-file-name)
GCCINC=$($CC -print-file-name=include)
# Same code-gen flags as the car-proven hello build, plus: QNX predefines instead of Linux ones,
# our QNX headers first, -Os like upstream.
CFLAGS="-m4 -ml -Os -Wall -nostdinc -I$INC -isystem $GCCINC -fno-stack-protector -U_FORTIFY_SOURCE \
 -fno-asynchronous-unwind-tables -fno-unwind-tables -matomic-model=none -fno-common \
 -U__linux__ -U__linux -Ulinux -U__gnu_linux__ -D__QNX__ -D__QNXNTO__ -D__SH__ -D__LITTLEENDIAN__ \
 -D_QNX_SOURCE -DCIC_NO_CLOCKCYCLES -Wa,--isa=sh4"
LDCOMMON="-EL -m shlelf_linux --hash-style=sysv -z now -z norelro -z nocombreloc --no-eh-frame-hdr \
 --build-id=none --export-dynamic-symbol=_btext -z noexecstack -z max-page-size=0x1000 -z common-page-size=0x1000 \
 --no-as-needed -L$B/stubs -L$T/stubs"
EXE_LD="$LDCOMMON -T $T/ldscripts/qnx_exec.x -dynamic-linker /usr/lib/ldqnx.so.2"
SO_LD="$LDCOMMON -T $T/ldscripts/qnx_shared.x -shared -z defs"

# --- crt (from the proven toolchain)
$CC $CFLAGS -c "$T/crt/crt1.S" -o "$B/crt1.o"
$CC $CFLAGS -fno-pie -c "$T/crt/crti.c" -o "$B/crti.o"
$CC $CFLAGS -fPIC -DQNX_SHARED -c "$T/crt/crti.c" -o "$B/crti_pic.o"

# --- link stub for the car's libdspipc.so (exports taken from the real library)
python3 -I "$T/tools/mkstub.py" "$CARLIB/libdspipc.so" "$B/stubs/libdspipc.so.s" >/dev/null
$CC -m4 -ml -c -Wa,--isa=sh4 "$B/stubs/libdspipc.so.s" -o "$B/stubs/libdspipc.o"
$LD -EL -m shlelf_linux -shared --hash-style=sysv -soname libdspipc.so -o "$B/stubs/libdspipc.so" "$B/stubs/libdspipc.o"
# car lib dir for verify.py = toolchain sysroot + libdspipc.so
for f in "$T"/sysroot/lib/*; do ln -sf "$f" "$B/carlibs/"; done
ln -sf "$CARLIB/libdspipc.so" "$B/carlibs/libdspipc.so"

fin() {  # fin <file> : strip + QNX normalisation (keeps .unstripped copy)
  cp "$1" "$1.unstripped"; $STRIP --strip-unneeded -R .comment "$1"; python3 -I "$T/tools/qnxfix.py" "$1"
}

# --- libcicaa.so = mbed TLS (patched x509.c) + src/libcicaa
python3 -I "$R/tools/open/patch_mbedtls.py" "$MB" "$B/patched" > "$B/patched.list"
objs=()
for f in "$MB"/library/*.c; do
  n=$(basename "$f" .c)
  case $n in net_sockets|timing) continue;; esac
  [ -f "$B/patched/library/$n.c" ] && f=$B/patched/library/$n.c
  o=$B/obj/mb_$n.o
  if [ ! -f "$o" ] || [ "$f" -nt "$o" ] || [ "$R/src/libcicaa/cicaa_config.h" -nt "$o" ] || [ "$INC" -nt "$o" ]; then
    $CC $CFLAGS -std=c99 -fPIC -I"$R/src/libcicaa" -I"$R/src/common" -I"$MB/include" -I"$MB/library" \
        '-DMBEDTLS_CONFIG_FILE=<cicaa_config.h>' -c "$f" -o "$o"
  fi
  objs+=("$o")
done
for n in aa_core aa_usb_qnx cicaa aa_video aa_video_native; do
  $CC $CFLAGS -std=c99 -fPIC -I"$R/src/libcicaa" -I"$R/src/common" -I"$MB/include" -I"$MB/library" \
      '-DMBEDTLS_CONFIG_FILE=<cicaa_config.h>' -c "$R/src/libcicaa/$n.c" -o "$B/obj/$n.o"
  objs+=("$B/obj/$n.o")
done
$LD $SO_LD -soname libcicaa.so -o "$O/libcicaa.so" "$B/crti_pic.o" "${objs[@]}" -lusbdi -lc "$LIBGCC"
fin "$O/libcicaa.so"

# --- cicaalive (exe, NEEDED libdspipc.so + libc.so.2)
$CC $CFLAGS -std=gnu99 -fno-pie -I"$R/src/libcicaa" -I"$R/src/common" -c "$R/src/cicaalive/cicaalive.c" -o "$B/cicaalive.o"
$LD $EXE_LD -o "$O/cicaalive" "$B/crt1.o" "$B/crti.o" "$B/cicaalive.o" -ldspipc -lc "$LIBGCC"
fin "$O/cicaalive"

# --- dspload (exe) - built from whatever src/dspload/dspload.c contains now
$CC $CFLAGS -std=c99 -fno-pie -I"$R/src/common" -c "$R/src/dspload/dspload.c" -o "$B/dspload.o"
$LD $EXE_LD -o "$O/dspload" "$B/crt1.o" "$B/crti.o" "$B/dspload.o" -lc "$LIBGCC"
fin "$O/dspload"

# --- aapnetd (v4.6-net): USB-Ethernet maintenance daemon. The patched driver it may load is
# shipped next to it; its sha256 is compiled in (aapnetd refuses any other file).
DRV=${ASIX_DRV:-$HOME/bmw-e61/net/re/ASIXR1.SO}
echo "fbbea50f1c002d2200fd6f023a9d9ccd  $DRV" | md5sum -c --quiet - || { echo "ASIXR1.SO md5 mismatch"; exit 1; }
cp "$DRV" "$O/devn-asix-r1.so"
DRV_SHA=$(sha256sum "$O/devn-asix-r1.so" | cut -d' ' -f1)
$CC $CFLAGS -std=gnu99 -fno-pie -Wextra -Wno-unused-parameter -I"$R/src/common" "-DAAPNET_DRV_SHA=\"$DRV_SHA\"" \
    -c "$R/src/aapnetd/aapnetd.c" -o "$B/aapnetd.o"
$LD $EXE_LD -o "$O/aapnetd" "$B/crt1.o" "$B/crti.o" "$B/aapnetd.o" -lsocket -lusbdi -lc "$LIBGCC"
fin "$O/aapnetd"

# --- read-only on-car probe: dlopen libcicaa.so, call only harmless functions
$CC $CFLAGS -std=gnu99 -fno-pie -I"$R/src/common" -c "$R/tools/open/cicaa_probe.c" -o "$B/cicaa_probe.o"
$LD $EXE_LD -o "$O/test/cicaa_probe" "$B/crt1.o" "$B/crti.o" "$B/cicaa_probe.o" -lc "$LIBGCC"
fin "$O/test/cicaa_probe"

# --- static checks
python3 -I "$T/tools/verify.py" "$B/carlibs" "$O/libcicaa.so" "$O/cicaalive" "$O/dspload" "$O/aapnetd" "$O/test/cicaa_probe" | tee "$O/verify.txt"
python3 -I "$R/tools/open/check_extra.py" "$O" | tee -a "$O/verify.txt"
( cd "$O" && sha256sum libcicaa.so cicaalive dspload aapnetd devn-asix-r1.so test/cicaa_probe > SHA256SUMS.txt )
