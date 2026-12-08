import os
import shutil
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from check_bootimg import check  # noqa: E402

STOCK = os.path.expanduser("~/Desktop/LotusS3_backup_20261204/boot.bin")


class CheckBootimgTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()

    def tearDown(self):
        shutil.rmtree(self.tmp)

    def _copy(self, name="b.img"):
        p = os.path.join(self.tmp, name)
        shutil.copyfile(STOCK, p)
        return p

    def test_stock_boot_passes_with_stock_compat(self):
        self.assertEqual(check(STOCK, b"mediatek,MT6735"), [])

    def test_requires_lotus_dtb(self):
        problems = check(STOCK)
        self.assertTrue(any("vnpt,lotuss3" in p for p in problems), problems)

    def test_rejects_oversize(self):
        p = self._copy()
        with open(p, "r+b") as f:
            f.seek(16)  # ramdisk_size: header now describes an image > 16 MiB
            f.write(struct.pack("<I", 0x1000000))
        problems = check(p, b"mediatek,MT6735")
        self.assertTrue(any("16 MiB" in m for m in problems), problems)

    def test_rejects_bad_offsets(self):
        p = self._copy()
        with open(p, "r+b") as f:
            f.seek(12)
            f.write(struct.pack("<I", 0x10008000))
        problems = check(p, b"mediatek,MT6735")
        self.assertTrue(any("kernel_addr" in m for m in problems), problems)

    def test_requires_bootopt_64bit_kernel(self):
        # stock LK only switches to AArch64 when the header cmdline has bootopt=...,64N2
        p = self._copy()
        with open(p, "r+b") as f:
            f.seek(64)
            f.write(b"console=tty0".ljust(512, b"\0"))
        problems = check(p, b"mediatek,MT6735")
        self.assertTrue(any("bootopt" in m for m in problems), problems)

    def _bootimg_with_kernel(self, kernel):
        with open(STOCK, "rb") as f:
            hdr = bytearray(f.read(2048))
        struct.pack_into("<I", hdr, 8, len(kernel))   # kernel_size
        struct.pack_into("<I", hdr, 16, 0)            # ramdisk_size
        p = os.path.join(self.tmp, "z.img")
        with open(p, "wb") as f:
            f.write(bytes(hdr) + kernel)
        return p

    def _zimage64(self, dtb_payload):
        head = bytearray(64)
        struct.pack_into("<I", head, 0, 0xEA000012)   # aarch32 branch / aarch64 nop
        head[0x38:0x3C] = b"ARMd"
        return bytes(head) + b"\x55" * 256 + b"\xd0\x0d\xfe\xed" + dtb_payload

    def test_accepts_zimage64_kernel_with_lotus_dtb(self):
        p = self._bootimg_with_kernel(self._zimage64(b"vnpt,lotuss3\0"))
        self.assertEqual(check(p), [])

    def test_zimage64_requires_lotus_dtb(self):
        p = self._bootimg_with_kernel(self._zimage64(b"doogee,x5pro\0"))
        self.assertTrue(any("vnpt,lotuss3" in m for m in check(p)), check(p))


if __name__ == "__main__":
    unittest.main()
