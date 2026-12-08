#!/bin/sh
# Build a zimage64-wrapped RAM-test boot.img for the Lotus S3.
# Usage (inside nura container): sh /work/scripts/mk_ramtest_z64.sh <out.img> [payload.bin]
set -e
OUT="$1"; PAYLOAD="$2"
R=/pmb/chroot_rootfs_vnpt-lotuss3
CMD="bootopt=64S3,32N2,64N2 console=tty0 ignore_loglevel clk_ignore_unused pd_ignore_unused regulator_ignore_unused PMOS_NO_OUTPUT_REDIRECT pmos.debug-shell"
sudo sh -c "gzip -dc $R/boot/vmlinuz > $R/tmp/Image"
PL=""
if [ -n "$PAYLOAD" ]; then sudo cp "$PAYLOAD" $R/tmp/payload.bin; PL="--payload /tmp/payload.bin"; fi
pmbootstrap -q chroot -r -- mkzimage64 /tmp/Image /tmp/zImage64 /boot/mt6753-vnpt-lotuss3.dtb $PL
sudo cp $R/tmp/zImage64 /pmb/zImage64; sudo cp $R/boot/initramfs /pmb/initramfs.cur
mkbootimg --kernel /pmb/zImage64 --ramdisk /pmb/initramfs.cur --cmdline "$CMD" \
  --base 0x40000000 --kernel_offset 0x00080000 --ramdisk_offset 0x04000000 \
  --second_offset 0x00f00000 --tags_offset 0x0e000000 --pagesize 2048 --header_version 0 -o "$OUT"
ls -la "$OUT"
