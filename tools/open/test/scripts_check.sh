#!/bin/bash
# v4.6-net: syntax check (ksh -n and sh -n) and LF-only line endings of every script that runs on the CIC.
set -euo pipefail
R=$(cd "$(dirname "$0")/../../.." && pwd)
for f in installer/copie_scr.plain.sh installer/loader/loader4.plain.sh tools/update/update.sh.in; do
  grep -q $'\r' "$R/$f" && { echo "CR in $f"; exit 1; }
  ksh -n "$R/$f"; sh -n "$R/$f"
  echo "ok   syntax $f"
done
bash -n "$R/tools/mk_update.sh" "$R/tools/stick/make_stick_net.sh"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
if [ -s "$R/out/open/aapnetd" ]; then
  bash "$R/tools/mk_update.sh" "$T/u" cicaalive >/dev/null
  ksh -n "$T/u/update.sh"; grep -q 'UPDATE 4\.[0-9]' "$T/u/update.sh"
  echo "ok   mk_update.sh output"
  # rc2: staged/ is emptied after a run (here: aborts at the first HDD copy on the host)
  mkdir -p "$T/aap/staged"; cp "$T/u/update.sh" "$T/u/cicaalive" "$T/aap/staged/"; echo old > "$T/aap/staged/AAPlugin.so"
  printf '#!/bin/sh\ncase "$1" in verify) cmp -s "$2" "$3";; *) exit 1;; esac\n' > "$T/aap/staged/dspload"
  ksh "$T/aap/staged/update.sh" "$T/aap/staged" > "$T/upd.out" 2>&1 || true
  grep -q STAGED_CLEANED "$T/upd.out" && [ "$(ls "$T/aap/staged")" = update.sh ] || { echo "staged/ not cleaned"; cat "$T/upd.out"; exit 1; }
  mkdir "$T/keep"; touch "$T/keep/x"
  ! bash "$R/tools/mk_update.sh" "$T/keep" cicaalive 2>/dev/null && [ -f "$T/keep/x" ] || { echo "mk_update.sh deleted a non-update dir"; exit 1; }
  echo "ok   update.sh empties staged/, mk_update.sh refuses a foreign outdir"
fi
echo "SCRIPTS OK"
