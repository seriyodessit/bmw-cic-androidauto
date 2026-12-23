#!/bin/bash
# tools/dsp-re/mk.sh [dvd_dm642.bin] [workdir]: TI C64x disassembly of the CIC DSP image with real
# TI tooling semantics (GNU objdump --target tic6x, built from binutils-2.42 with
# --target=tic6x-elf, e.g. ~/tools/bu/b/binutils/objdump; Ubuntu's multiarch objdump lacks tic6x).
# Output: <workdir>/dsp/<addr>.dis per boot-table section, strings, mvk/mvkh constant xrefs.
# Then: python3 -I tools/dsp-re/ann.py <workdir> ADDR N   (annotated listing)
#       python3 -I tools/dsp-re/q.py <workdir> "string"|0xADDR   (who loads this address)
set -euo pipefail
IMG=${1:-$HOME/bmw-e61/probe/dvd_dm642.bin}; W=${2:-$PWD/dsp-re-out}; OD=${OBJDUMP_C6X:-$HOME/tools/bu/b/binutils/objdump}
D=$(cd "$(dirname "$0")" && pwd); mkdir -p "$W/dsp"
python3 -I "$D/dspmem.py" "$IMG" "$W"
for f in "$W"/dsp/*.bin; do a=$(basename "$f" .bin); "$OD" -D -b binary -m tic6x -EL --adjust-vma=0x$a "$f" > "$W/dsp/$a.dis"; done
python3 -I "$D/ann.py" "$W"
python3 -I "$D/xr2.py" "$W"
echo "done: $W"
