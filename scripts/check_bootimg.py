#!/usr/bin/env python3
"""Sanity-check an Android v0 boot.img for the VNPT Lotus S3 (MT6753, stock LK).

Usage: check_bootimg.py <boot.img> [expected-compatible]
Exit 0 when no problems are found.
"""
import struct
import sys
import zlib

MAX_SIZE = 0x1000000  # boot/recovery partition size (16 MiB)
EXPECT = {
    "kernel_addr": 0x40080000,
    "ramdisk_addr": 0x44000000,
    "tags_addr": 0x4E000000,
    "page_size": 2048,
}
FDT_MAGIC = b"\xd0\x0d\xfe\xed"


def check(path, expect_compatible=b"vnpt,lotuss3"):
    problems = []
    with open(path, "rb") as f:
        data = f.read()
    if data[:8] != b"ANDROID!":
        return problems + ["missing ANDROID! magic"]
    (kernel_size, kernel_addr, ramdisk_size, ramdisk_addr,
     _second_size, _second_addr, tags_addr, page_size) = struct.unpack_from("<8I", data, 8)
    if page_size in (2048, 4096):
        pages = lambda n: (n + page_size - 1) // page_size
        size = page_size * (1 + pages(kernel_size) + pages(ramdisk_size) + pages(_second_size))
        if size >= MAX_SIZE:
            problems.append("image content is %d bytes, must be < 16 MiB (0x%x)" % (size, MAX_SIZE))
    fields = {"kernel_addr": kernel_addr, "ramdisk_addr": ramdisk_addr,
              "tags_addr": tags_addr, "page_size": page_size}
    for name, want in EXPECT.items():
        if fields[name] != want:
            problems.append("%s is 0x%x, expected 0x%x" % (name, fields[name], want))
    cmdline = data[64:576].split(b"\0")[0]
    if b"bootopt=64S3,32N2,64N2" not in cmdline:
        problems.append("header cmdline lacks bootopt=64S3,32N2,64N2 (stock LK would enter the kernel in AArch32): %r" % cmdline[:80])
    if page_size not in (2048, 4096):
        return problems
    kernel = data[page_size:page_size + kernel_size]
    if kernel[0x38:0x3C] == b"ARMd" and kernel[:4] == b"\x12\x00\x00\xea":
        # zimage64 self-extracting kernel: DTB appended after the compressed payload
        i = kernel.rfind(FDT_MAGIC)
        if i < 0:
            problems.append("no DTB appended to the zimage64 kernel")
        elif expect_compatible not in kernel[i:]:
            problems.append("appended DTB does not contain compatible %r" % expect_compatible.decode())
        return problems
    if kernel[:2] != b"\x1f\x8b":
        return problems + ["kernel section is neither gzip (Image.gz + DTB) nor zimage64"]
    d = zlib.decompressobj(31)
    try:
        d.decompress(kernel)
    except zlib.error as e:
        return problems + ["kernel gzip stream broken: %s" % e]
    tail = d.unused_data
    i = tail.find(FDT_MAGIC)
    if i < 0:
        problems.append("no DTB appended after the gzip kernel")
    elif expect_compatible not in tail[i:]:
        problems.append("appended DTB does not contain compatible %r" % expect_compatible.decode())
    return problems


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    compat = argv[2].encode() if len(argv) > 2 else b"vnpt,lotuss3"
    problems = check(argv[1], compat)
    for p in problems:
        print("FAIL:", p)
    if not problems:
        print("OK:", argv[1])
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
