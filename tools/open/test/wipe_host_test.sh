#!/bin/bash
# mic2 host test: tools/update/wipe.sh on a temp log dir (path replaced): only mic16k.raw and part_* go, twice is fine.
set -euo pipefail
R=$(cd "$(dirname "$0")/../../.." && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
SH=$(command -v ksh || command -v sh); mkdir -p "$T/logs/part_dir"
sed "s#^L=.*#L=$T/logs#" "$R/tools/update/wipe.sh" > "$T/w.sh"
touch "$T"/logs/{mic16k.raw,part_cicaa,part_cicaalive,cicaa.log,cicaamic.log,plugin.log,xpart_a} "$T/mic.txt"
"$SH" "$T/w.sh" "$T" > "$T/out1"; "$SH" "$T/w.sh" "$T" > "$T/out2"
[ "$(cd "$T/logs" && echo *)" = "cicaa.log cicaamic.log part_dir plugin.log xpart_a" ] && [ -f "$T/mic.txt" ]
[ "$(grep -c '^DELETED ' "$T/out1")" = 3 ] && grep -q 'DELETED=3 ' "$T/out1" && grep -q 'DELETED=0 ' "$T/out2"
echo "WIPE HOST TEST: OK ($SH)"
