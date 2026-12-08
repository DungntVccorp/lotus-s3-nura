#!/usr/bin/env python3
"""Rewrite an Android sparse image so it only uses RAW and DONT_CARE chunks
(old MediaTek LK fastboot rejects FILL/CRC chunks with 'Unknown chunk type').
Zero FILL chunks become DONT_CARE, other FILL chunks are expanded into RAW data. Usage: sparse_nofill.py in.img out.img [--stats]"""
import struct, sys
RAW, FILL, DONTCARE, CRC = 0xCAC1, 0xCAC2, 0xCAC3, 0xCAC4

def main(src, dst, stats_only=False):
    f = open(src, 'rb')
    hdr = f.read(28)
    magic, maj, mnr, fhs, chs, blk, total_blks, total_chunks, csum = struct.unpack('<IHHHHIIII', hdr)
    assert magic == 0xED26FF3A, 'not a sparse image'
    f.read(fhs - 28)
    out = None if stats_only else open(dst, 'wb')
    counts = {}
    chunks = []
    for _ in range(total_chunks):
        ctype, _r, nblk, tsz = struct.unpack('<HHII', f.read(12)); f.read(chs - 12)
        body = f.read(tsz - chs)
        counts[ctype] = counts.get(ctype, 0) + nblk
        if ctype == FILL and body[:4] == b'\0\0\0\0':
            chunks.append((DONTCARE, nblk, b''))  # zero fill -> skip (as make_ext4fs does)
        elif ctype == FILL:
            chunks.append((RAW, nblk, body[:4] * (nblk * blk // 4)))
        elif ctype == CRC:
            continue
        else:
            chunks.append((ctype, nblk, body))
    print({hex(k): v * blk for k, v in counts.items()})
    if stats_only:
        return
    out.write(struct.pack('<IHHHHIIII', magic, 1, 0, 28, 12, blk, total_blks, len(chunks), 0))
    for ctype, nblk, body in chunks:
        out.write(struct.pack('<HHII', ctype, 0, nblk, 12 + len(body)))
        out.write(body)
    out.close()

if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else None, '--stats' in sys.argv)
