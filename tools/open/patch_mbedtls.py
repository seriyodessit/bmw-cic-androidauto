#!/usr/bin/env python3
"""patch_mbedtls.py <mbedtls_dir> <out_dir> - apply patches/mbedtls-*.patch to copies (same
algorithm as tools/build.py: each hunk's context must match exactly once). Prints the patched files."""
import sys
from pathlib import Path
root = Path(__file__).resolve().parents[2]
mb, out = Path(sys.argv[1]), Path(sys.argv[2])

def apply_patch(text, patch):
    hunks, cur = [], None
    for line in patch.splitlines():
        if line.startswith('@@'):
            cur = ([], []); hunks.append(cur)
        elif cur is not None and line[:1] in (' ', '-', '+', ''):
            tag, body = (line[:1] or ' '), line[1:]
            if tag in ' -': cur[0].append(body)
            if tag in ' +': cur[1].append(body)
    for old, new in hunks:
        o, n = '\n'.join(old) + '\n', '\n'.join(new) + '\n'
        if text.count(o) != 1:
            raise SystemExit('mbed TLS patch does not apply (need v3.6.7)')
        text = text.replace(o, n)
    return text

for pf in sorted((root / 'patches').glob('mbedtls-*.patch')):
    patch = pf.read_text()
    rel = patch.splitlines()[0].split()[1][2:]
    src = (mb / rel).read_bytes().decode('latin-1').replace('\r\n', '\n')
    dst = out / rel
    dst.parent.mkdir(parents=True, exist_ok=True)
    new = apply_patch(src, patch).encode('latin-1')
    if not dst.exists() or dst.read_bytes() != new:
        dst.write_bytes(new)
    print(dst)
