#!/usr/bin/env python3
"""dsp_patch_check.py dvd_dm642.bin [patched_out.bin]

Host-side check of the E61 4.6.11 DSP patch table (must match kPatch2 in
src/dspload/dspload.c). Prints size/CRC32/SHA-256, for every site the DSP
address (TI boot table), word before/after and C64x disassembly (if capstone
is installed). Refuses unknown images exactly like dspload. Never touches the car.
"""
import hashlib, struct, sys, zlib

IMG2_SIZE = 2026684
CRC_STOCK, CRC_PATCHED = 0x848a9de7, 0xd157ce3a
PATCH2 = [  # file offset, old word, new word (big-endian as in the file)
    (0x065874, 0x02016829, 0x02019029, "decoder setup width check 720 -> 800 (mvk 0x2d0,a4)"),
    (0x18dd9c, 0x02801728, 0x028019a8, "H.264 SPS width_in_mbs limit 46 -> 51 (mvk 0x2e,a5)"),
    (0x05d0b8, 0x00140274, 0x00000000, "skip-frame counter store stw a0,*a5 -> NOP (p-bit 0)"),
]

def sections(d):
    o, out = 4, []
    while o + 8 <= len(d):
        size, addr = struct.unpack_from(">II", d, o)
        if size == 0:
            break
        out.append((addr, size, o + 8))
        o += 8 + ((size + 3) & ~3)
    return out

def dsp_addr(secs, off):
    for a, s, fo in secs:
        if fo <= off < fo + s:
            return a + off - fo
    return None

def dis(word, addr):
    try:
        import capstone
    except ImportError:
        return "(capstone not installed)"
    md = capstone.Cs(capstone.CS_ARCH_TMS320C64X, capstone.CS_MODE_BIG_ENDIAN)
    ins = list(md.disasm(struct.pack(">I", word), addr or 0))
    p = " [p=1]" if word & 1 else ""
    return (ins[0].mnemonic + " " + ins[0].op_str if ins else "NOP/.word") + p

def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    d = bytearray(open(sys.argv[1], "rb").read())
    crc = zlib.crc32(d)
    print("size %d  crc32 0x%08x  sha256 %s" % (len(d), crc, hashlib.sha256(d).hexdigest()))
    if len(d) != IMG2_SIZE or crc not in (CRC_STOCK, CRC_PATCHED):
        sys.exit("UNKNOWN image: dspload would refuse it (want size %d, crc 0x%08x/0x%08x)"
                 % (IMG2_SIZE, CRC_STOCK, CRC_PATCHED))
    print("state: %s" % ("stock" if crc == CRC_STOCK else "already patched"))
    secs = sections(d)
    for off, old, new, what in PATCH2:
        w = struct.unpack_from(">I", d, off)[0]
        a = dsp_addr(secs, off)
        if w not in (old, new):
            sys.exit("site 0x%06x has 0x%08x, expected 0x%08x" % (off, w, old))
        print("file 0x%06x dsp 0x%08x  %s" % (off, a or 0, what))
        print("   before 0x%08x  %s" % (w, dis(w, a)))
        struct.pack_into(">I", d, off, new)
        print("   after  0x%08x  %s" % (new, dis(new, a)))
    c2 = zlib.crc32(d)
    print("patched crc32 0x%08x %s" % (c2, "OK" if c2 == CRC_PATCHED else "MISMATCH"))
    if len(sys.argv) > 2:
        open(sys.argv[2], "wb").write(d)
        print("written", sys.argv[2])
    sys.exit(0 if c2 == CRC_PATCHED else 1)

if __name__ == "__main__":
    main()
