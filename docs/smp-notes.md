# Lotus S3 (MT6753): secondary CPUs

## Why only cpu0 ran
The stock trusted firmware (tee partition) implements PSCI CPU_ON only in part. It records the entry
point but does not power the core. The vendor 3.18 kernel followed the SMC with an SPM (MTCMOS)
power-on of the core: `drivers/misc/mediatek/base/power/mt6735/mt_psci.c` and `mt_spm_mtcmos.c`.
The stock kernel image contains the strings for that path ("find SLEEP node failed",
"CPU%d may not have shut down cleanly"). The community shim gitlab.com/mt6735-mainline/mt6735-smp-fix
does the same before Linux starts, but only for cpu1–3 and only as a zimage64 payload, which this
phone's LK does not accept.

## What we do
- **Kernel:** enable-method `mediatek,mt6735-smp` (`arch/arm64/kernel/smp_mt6735.c`,
  pmaports patch 0004). It wraps the generic PSCI cpu_ops:
  - boot: PSCI CPU_ON, then the SPM power-on sequence;
  - kill: PSCI, then wait for WFI and run the SPM power-off sequence.
  - Every wait has a timeout (10 ms; 200 ms for WFI). A core that does not come up stays off and
    an error is logged.
  - Cluster 1 (cpu4–7, MPIDR 0x100–0x103, "CA15" in the SPM names): cluster top and L2 are powered
    on first.
  - Coherency (CCI-400) is left to the firmware, as on the stock kernel.
- **DTS:** cpu4–7 and cpu-map are added in the Lotus dts; every cpu uses the new method.
- **Config:** `CONFIG_NR_CPUS=8`.
- **Safety (planned, did not apply):** the idea was to boot with `maxcpus=1` and bring cores up from
  userspace. Stock LK drops the boot.img cmdline (NOTES quirk 2, `CONFIG_CMDLINE_FORCE`), so the
  option never reached the kernel, and the first r20 boot brought all 8 cores up directly. A future
  boot-time cmdline change must go into `CONFIG_CMDLINE`, not deviceinfo.

## SPM baseline (cpu0-only boot, 2026-12-11)
| Register | Value | Meaning |
|---|---|---|
| PWR_STATUS (0x1000660c) / 2ND | 0x0080a2ff | CA7_CPUTOP and CA7_CPU0 on, everything else off |
| CA7 CPU1–3 PWR_CON (0x218–0x220) | 0x32 | ISO, CLK_DIS, SRAM_CKISO set; reset asserted |
| CA7 CPU1–3 L1_PDN | 0x101 | powered down, ack set |
| CA15 CPU0–3 and CPUTOP PWR_CON | 0x32 | off |
| CA15 L1_PWR_CON | 0x000f000f | off |
| CA15 L2_PWR_CON | 0x11 | off |
| SLEEP_TIMER_STA (0x720) | 0x02fe0000 | WFI bits set for all cores except cpu0 |

## Results (r20, 2026-12-11)
- **Boot:** `smp: Brought up 1 node, 8 CPUs`. CPU4–7 report MPIDR 0x100–0x103. No mt6735-smp
  timeouts.
- **Coherency:** 3 rounds of 8 parallel `sha256sum` (one per core, `taskset`) over the same 64 MiB
  file. All matched the cpu0 result; about 5 s per round. Battery temperature 31.5 °C.
- **Hotplug:**
  - cpu4 offline: SPM status 0x9fbeff → 0x8fbeff (CA15_CPU0 off). Online: booted again.
  - cpu1 offline: 0x9fbeff → 0x9faeff (CA7_CPU1 off). Online: booted again.
- **Test scripts:** `smp/smp-stress.sh` (coherency and hotplug) and `smp/smp-test.sh` (one-by-one
  online).
  - Both run detached on the phone and log to `/var/log/smp-test.log`.
  - Both arm the hardware watchdog with busybox watchdog, 20 s (`CONFIG_WATCHDOG_NOWAYOUT` is off, so
    stopping it is safe).
- **Not done:** cpuidle and cpufreq do not exist. Idle cores sit in WFI with clusters powered, and
  the clock is whatever LK set.
