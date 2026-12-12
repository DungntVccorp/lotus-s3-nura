# VNPT Lotus S3 LTE (MT6753) — Nura/postmarketOS, mainline 7.0.10

Installed 2026-12-10. Headless (ui=none), OpenRC, SSH over USB.

## Access

- **Addresses** below and in `deploy/` are placeholders (`@LAN_IP@`, `@HOST_IP@`, `@IPHONE_IP@`, `@LAN_DNS@`);
  the real values live in the git-ignored `site.env` (template: `site.env.example`).
- **Home: USB port 1 of .205** (Armbian, `root@@HOST_IP@`), next to the iPhone. From the LAN:
  `ssh user@@LAN_IP@`. The password was set by the owner at install time.
- How it works (mirrors the iPhone, which is `usb0` / @IPHONE_IP@ on .205):
  - .205: udev `/etc/udev/rules.d/71-lotus-usb.rules` names the gadget (18d1:d001) `lotus0`; NM profile
    `lotus-usb` = static 172.16.43.2/30; `/etc/NetworkManager/dispatcher.d/51-lotus-usb` adds proxy ARP for
    @LAN_IP@ on eth0, a /32 route to the phone, FORWARD accept and NAT for 172.16.43.0/30.
  - phone: `/etc/local.d/lotus-usbnet.start` adds 172.16.43.1/30 + @LAN_IP@/32 on usb0, default route via
    172.16.43.2 (src .167) and restarts ntpd; `/etc/resolv.conf` = @LAN_DNS@;
    `/etc/conf.d/unudhcpd.usb0` hands 172.16.43.2 to a host that asks by DHCP (e.g. a Mac).
  - Copies of all these files: `deploy/host205/`, `deploy/lotus/`.
- On a Mac (rescue): the Mac gets 172.16.43.2 by DHCP, or keeps 172.16.42.2; the phone keeps the initramfs
  address 172.16.42.1/16 as well. For 172.16.42.1 use `ssh -F /dev/null user@172.16.42.1`, because
  `~/.ssh/orchard.conf` (included from `~/.ssh/config`) sends 172.16.42.1 through the `orchard` iPhone proxy.
- `out/phssh.sh '<cmd>'` / `out/phsudo.sh '<cmd>'` run commands (`PH_IP=@LAN_IP@` to use the LAN address).
  Their askpass helper lives in the session scratchpad and is gone after the session ends.
- **Clock:** no RTC driver for the MT6328 yet. `hwclock` was replaced by `swclock` (restores the last shutdown
  time at boot) and `ntpd` syncs once the route is up. With the clock at 1970, OpenRC ignored init.d scripts with
  "future" mtimes — that is why the network setup lives in `/etc/local.d`.

## What is on the phone

| Partition | Content |
|---|---|
| boot (mmcblk0p7) | kernel r17 `/boot/boot.img` (sha256 b49be102…; was `out/boot-nura.img` 28e1b606…) |
| userdata (mmcblk0p22) | `out/vnpt-lotuss3.img` (raw, GPT with pmOS_boot + pmOS_root; root grew to 24.8 G on first boot), sha256 acda7f8b… |
| recovery (mmcblk0p8) | stock (`LotusS3_backup_20261204/recovery.bin`, sha256 3cf92c69…) |
| everything else | untouched (system, cache, nvram, nvdata, lk, preloader, …) |

## Board quirks found during bring-up (read before changing anything)

1. **Stock LK loads the DTB from the `boot` partition only** (`bldr_load_dtb` in `platform_init`), even when
   booting recovery. A test image in `recovery` still gets the DTB of whatever is in `boot`.
2. **Stock LK drops the boot.img cmdline.** The kernel uses `CONFIG_CMDLINE_FORCE`:
   `console=tty0 clk_ignore_unused pd_ignore_unused regulator_ignore_unused PMOS_NO_OUTPUT_REDIRECT`.
   Without the `*_ignore_unused` options the panel and USB lose power about 30 s after boot.
   `deviceinfo_kernel_cmdline` is kept only for reference.
3. **Stock LK needs a gzip kernel** (zimage64 is not accepted) and `bootopt=64S3,32N2,64N2` in the header.
4. **Display:** the panel shows LK's OVL layer 3 at `0xff708000`, pitch **2880**. Layer 0 at `0xff370000`,
   pitch 2944, lies underneath. simple-framebuffer uses layer 3.
5. **USB:** the legacy `g_cdc` gadget (`CONFIG_USB_CDC_COMPOSITE`) must stay off, otherwise it takes the UDC
   before the initramfs configfs NCM gadget.
6. **LK fastboot accepts exactly one flash per fastboot entry.** After a flash, any further command
   (another flash, `reboot`, sometimes `getvar`) hangs. Power off and enter fastboot again for each partition.
   `fastboot reboot` does not work.
7. **LK fastboot rejects FILL sparse chunks.** `scripts/sparse_nofill.py` turns zero FILL into DONT_CARE.
   That leaves **old bytes** in those regions, so it is **unsafe for images that need zeroed areas**
   (it broke the GPT inside userdata). Write full images from a running Linux instead (see below).
8. Without the right DT, the CPUXGPT (the arch-timer source) is never enabled, every `udelay` spins forever,
   and the kernel hangs in the first initcall that waits (jitterentropy).

## Recovery Mode does not work while Nura is installed

`recovery` holds the stock image again, but LK gives it the DTB from `boot` (quirk 1), i.e. the mainline
Lotus DTB, which the stock 3.18 kernel cannot use. Use **Fastboot** mode (still works) or mtkclient instead.

## Screen and power key

- Short press on the power key toggles the LCD backlight (on ↔ off). Busybox `acpid` (default runlevel) runs
  `/etc/acpi/PWRF/00000080`, which we replaced (it was `poweroff`!) with `deploy/lotus/screen-toggle` (→ `display toggle`).
- Backlight = `gpio-backlight` on **GPIO69** (high = on): `/sys/class/backlight/backlight/bl_power` (0 on, 4 off).
  GPIO129 (DISP_PWM function) and GPIO61 do not affect it.
- **Status page:** `statusd` (Lotus port of Orchard's `examples/n61-home-server/statusd`, source in `statusd/`)
  draws time, network, CPU, RAM, disk and battery into `/dev/fb0`. Service `statusd` (default runlevel) unbinds
  fbcon at start (rebinds on stop), redraws every 5 s while the backlight is on, and turns the screen off 60 s
  after it came on (`--off-after N` in `/etc/init.d/statusd`, 0 = never). `display on|off|toggle|status`
  (`deploy/lotus/display`) is what the power key and statusd call. Built on the phone: `cargo build --release`
  in `~/statusd` (cargo from apk, ~1 min), binary copied to `/usr/local/sbin/statusd`.
- Power key = `mtk-pmic-keys` (`/dev/input/event0`). A long press is still handled by the PMIC itself
  (`mediatek,long-press-mode = <1>`).
- Kernel r21 is installed by `scripts/deploy_kernel.sh 21`: `apk add` on the phone regenerates `/boot/boot.img`, the
  script checks it with `scripts/check_bootimg.py` and `dd`s it to `mmcblk0p7` (sha256 9a0026c4…). Fallback: `out/boot-nura.img` via fastboot.
- **All 8 CPU cores** run (kernel r20+). The stock firmware's PSCI CPU_ON does not power the core, so the
  kernel uses its own enable-method `mediatek,mt6735-smp` (patch 0004, `smp/smp_mt6735.c`): PSCI CPU_ON, then
  the SPM power-on sequence of the vendor kernel. CPU hotplug works (`echo 0|1 > /sys/devices/system/cpu/cpuN/online`).
  Details, register baseline and test results: `docs/smp-notes.md`.
- **Battery/charger** (decided 2026-12-12): driver `mt6328-charger` (patch 0003, `charger/`) is **measure-only**.
  - It reports voltage, temperature, capacity and USB presence (`/sys/class/power_supply/{battery,usb}`).
  - `batterylog` writes one CSV line per minute to `/var/log/battery.csv`.
  - It does not drive the PMIC charger (no `mediatek,allow-charging` in the DT). The reason: on the .205 port
    the PMIC charger (200 mA) cannot keep up with the load, while a charging path outside its control keeps
    the battery full on its own.
  - That path holds 4.35–4.367 V and stops now and then; the battery then falls to about 4.21 V in roughly
    40 min, and charging starts again. Overnight log: `out/battery-r20-20261212.csv`, 30.7–33.5 °C.
  - So the battery sits at 95–100 %. Safe, but it ages faster than the 50–70 % band in
    `docs/specs/2026-12-10-lotus-s3-charger-design.md` would allow; the band cannot be reached this way.
  - Low battery (r21+), 3 readings in a row: power off cleanly at ≤ 3450 mV on battery, or at ≤ 3400 mV with
    USB present (supply too weak for the load). Booting on USB at 3400–3450 mV keeps running.

## Updating the system

- On .205 the phone has internet (NAT/proxy ARP through .205), so `sudo apk upgrade` works for normal packages.
- **Do not take `linux-postmarketos-mediatek-mt6735` from the upstream repo**: it lacks the Lotus DTB, the
  forced cmdline and the g_cdc fix. Always build it from the local pmaports branch `vnpt-lotuss3`.
- A new kernel/initramfs ends up in `/boot`, but LK boots the `boot` **partition**. After a kernel update,
  either flash the new `/boot/boot.img` from the phone (`sudo dd if=/boot/boot.img of=/dev/mmcblk0p7 bs=1M conv=fsync`),
  or rebuild with pmbootstrap and `fastboot flash boot` it (one flash per fastboot entry).
- Rebuilding: `~/nura-work/nura.sh pmbootstrap …` (Kiri container; `NURA_HOSTDEV=1` is needed for `install`,
  which makes loop partition nodes visible). `scripts/check_bootimg.py` must pass before flashing a boot.img.

## Writing a big image without fastboot

From the initramfs debug shell (telnet `nc 172.16.42.1 23`) or from SSH on the running system (as root):

    # Mac
    cd ~/nura-work/out && python3 -m http.server 8000 --bind 172.16.42.2
    # phone
    wget -q -O - http://172.16.42.2:8000/<image>.gz | gunzip | dd of=/dev/mmcblk0pN bs=1M conv=fsync

Check `PARTNAME` in `/sys/class/block/mmcblk0pN/uevent` first, then compare `head -c <size> /dev/mmcblk0pN | sha256sum`.
macOS `nc` as the sender closes early. Use http.server + wget.
Only `boot` (p7), `recovery` (p8) and `userdata` (p22) may be written.

## Rollback to stock Android 6.0

Backup: `~/Desktop/LotusS3_backup_20261204/` (SHA256SUMS inside). `system` and `cache` were never touched.

**Untested since the install.** `userdata_empty_lk.img` uses DONT_CARE for its zero regions (quirk 7), so
userdata must be **erased first**, otherwise Nura's bytes stay in those regions and corrupt the new ext4.

Option A — fastboot (Vol+ and power → Select Boot Mode → Fastboot), **one command per fastboot entry**:

1. `fastboot flash boot ~/Desktop/LotusS3_backup_20261204/boot.bin`, then power off and enter fastboot again.
2. `fastboot erase userdata`, then power off and enter fastboot again.
3. `fastboot flash userdata ~/Desktop/LotusS3_backup_20261204/userdata_empty_lk.img`
   (empty ext4, LK-compatible sparse; stock recovery cannot format userdata by itself), then power off.
4. Boot normally. Android starts with an empty /data.

Option B — mtkclient (several partitions in one session, needs the preloader window):

    cd ~/Desktop/mtkclient
    M="./mtk_venv/bin/python mtk.py --vid 0x0e8d --pid 0x2000"
    $M multi "w boot ~/Desktop/LotusS3_backup_20261204/boot.bin;e userdata;reset"
    # then flash userdata_empty_lk.img with fastboot as in step 3

If Android does not boot, also restore `system.bin` and `cache.bin` from the backup (mtkclient `w system,cache …`).

## Debug techniques that worked (no serial port)

- Framebuffer bands painted from the kernel (`out/0002-lotus-debug-fb-markers.patch.final`).
- The kernel log can be read after a hang: force a reset, catch the preloader with mtkclient and
  `da peek` `__log_buf` (physical address = 0x40080000 + (symbol − _text); no KASLR). DRAM survives a warm reset.
- `tools/mdump.c`: a freestanding aarch64 `/dev/mem` reader (send it to the phone with wget).
