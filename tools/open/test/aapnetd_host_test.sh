#!/bin/bash
# v4.6-net host test: aapnetd server core (built for x86 with -DAAPNET_HOST, no network bring-up)
# + tools/aapnet.py client: auth, path confinement, size limits, hash checks, RUN-STAGED, LIST.
set -euo pipefail
R=$(cd "$(dirname "$0")/../../.." && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
gcc -std=gnu99 -O1 -Wall -Wextra -Werror -DAAPNET_HOST '-DAAPNET_DRV_SHA="host"' -I"$R/src/common" \
    -o "$T/aapnetd-host" "$R/src/aapnetd/aapnetd.c" -lpthread
python3 -I "$R/tools/open/test/aapnetd_host_test.py" "$T/aapnetd-host" "$R"
