#!/bin/bash
# deploy_kernel.sh <pkgrel> — install linux-postmarketos-mediatek-mt6735-7.0.10-r<pkgrel> on the Lotus S3 and boot it.
#  EXTRA_APKS="name.apk ..."  more packages from the build volume, installed in the same apk add
#  (the header cmdline is printed for reference only: stock LK drops it, the kernel uses CONFIG_CMDLINE_FORCE)
#  1. copy the apk out of the build volume   2. scp + apk add on the phone (regenerates /boot/boot.img)
#  3. pull /boot/boot.img back, check it with check_bootimg.py   4. dd it to mmcblk0p7 (PARTNAME=boot), verify sha256
#  5. reboot, wait for SSH, print uname -v. Stops at the first failure. Fallback: fastboot flash boot out/boot-nura.img
set -eo pipefail
R=${1:?usage: deploy_kernel.sh <pkgrel>}
W=$HOME/nura-work; OUT=$W/out
[ -f "$W/site.env" ] && . "$W/site.env"   # PH_IP, ASKPASS_DIR (git-ignored; see site.env.example)
export PH_IP=${PH_IP:?set PH_IP or LAN_IP in site.env}
S=${ASKPASS_DIR:?set ASKPASS_DIR in site.env}
APK=linux-postmarketos-mediatek-mt6735-7.0.10-r$R.apk
scp_() { SSH_ASKPASS=$S/ap.sh SSH_ASKPASS_REQUIRE=force DISPLAY=x scp -F /dev/null -q -o ConnectTimeout=10 \
	-o ServerAliveInterval=5 -o UserKnownHostsFile=$S/known_hosts "$@" < /dev/null; }
die() { echo "deploy_kernel: $*" >&2; exit 1; }

echo "== 1. apk r$R ${EXTRA_APKS:++ $EXTRA_APKS}"
for a in $APK $EXTRA_APKS; do
	$W/nura.sh sh -c "cp /pmb/packages/edge/aarch64/$a /work/out/" || die "no $a in the build volume"
done

echo "== 2. install on $PH_IP"
TMPS=""
for a in $APK $EXTRA_APKS; do
	scp_ "$OUT/$a" "user@$PH_IP:/tmp/" || die "scp $a failed"; TMPS="$TMPS /tmp/$a"
done
$OUT/phsudo.sh "apk add --allow-untrusted$TMPS 2>&1 | tail -2" 120 | grep -v '^Connection'

echo "== 3. pull + check boot.img"
scp_ "user@$PH_IP:/boot/boot.img" "$OUT/boot-r$R.img" || scp_ "user@$PH_IP:/boot/boot.img" "$OUT/boot-r$R.img" \
	|| die "pull boot.img failed"
python3 -I $W/scripts/check_bootimg.py "$OUT/boot-r$R.img" || die "check_bootimg failed"
CMDLINE=$(dd if="$OUT/boot-r$R.img" bs=1 skip=64 count=512 2>/dev/null | tr -d '\0')
echo "header cmdline (ignored by LK): $CMDLINE"
SIZE=$(stat -f %z "$OUT/boot-r$R.img"); SHA=$(shasum -a 256 "$OUT/boot-r$R.img" | cut -c1-64)
echo "boot-r$R.img size=$SIZE sha256=${SHA:0:16}"

echo "== 4. dd to boot partition"
got=$($OUT/phsudo.sh "set -e; grep -q '^PARTNAME=boot\$' /sys/class/block/mmcblk0p7/uevent; [ \"\$(sha256sum /boot/boot.img | cut -c1-64)\" = $SHA ]; dd if=/boot/boot.img of=/dev/mmcblk0p7 bs=1M conv=fsync 2>/dev/null; head -c $SIZE /dev/mmcblk0p7 | sha256sum | cut -c1-64" 40 \
	| grep -oE '^[0-9a-f]{64}' || true)
[ "$got" = "$SHA" ] || die "partition sha mismatch (got '${got:0:16}') — do NOT reboot; reflash or fastboot boot-nura.img"
echo "partition sha256 ok ${got:0:16}"

echo "== 5. reboot"
$OUT/phsudo.sh 'sync; reboot' 5 >/dev/null 2>&1 || true
sleep 15
end=$(( $(date +%s) + 300 ))
until nc -z -G 2 "$PH_IP" 22 2>/dev/null; do [ $(date +%s) -lt $end ] || die "phone not back after 5 min"; sleep 3; done
sleep 3
$OUT/phssh.sh 'uname -v; uptime' 2>&1 | grep -v '^Connection'
