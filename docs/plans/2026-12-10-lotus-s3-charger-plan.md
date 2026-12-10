# MT6328 Charger Driver (Lotus S3) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A kernel driver for the MT6328 PMIC linear charger that keeps the Lotus S3 battery between 50 % and 70 % while it is plugged into .205 around the clock. It is fail-safe (CHRWDT) and exposes `/sys/class/power_supply/{battery,usb}`.

**Architecture:**
- **Driver location:** one platform driver, `mt6328-charger`. It is an MFD cell of `mt6397-core` and uses the parent pwrap regmap, which has no cache.
- **Pure arithmetic in a header:** ADC scaling, NTC, OCV, register codes and the charge decision live in `mt6328-charger-calc.h`, so host tests run without a kernel.
- **Control loop:** a 10 s delayed work does measure → validate → decide → act → kick. The watchdog is kicked only after a fresh, valid measurement while charging.
- **Phase gate:** phase 1 measures only. Charging is enabled by a DT property and a writable module parameter, after the phase 1 gate.

**Tech Stack:**
- Linux 7.0.10 (pmaports `linux-postmarketos-mediatek-mt6735`, branch `vnpt-lotuss3`) and a C11 host test with clang.
- pmbootstrap in Kiri (`~/nura-work/nura.sh`).
- Deploy over SSH to `user@@LAN_IP@`.

**Spec:** `~/nura-work/docs/specs/2026-12-10-lotus-s3-charger-design.md` (approved 2026-12-10). Register facts come from `out/ref-vendor/` (BSP) and `out/stock_Image` (this phone).

## Global Constraints

- **Hard limits in code:** charge voltage ≤ **4200 mV**, charge current ≤ **450 mA**. Every sysfs write is clamped to these.
- **Defaults:** current **200 mA** (`CS_VTH` code 14); band **start 50 %, end 70 %** (≈ 3789 / 3954 mV from the stock OCV table); CV = OCV(end) + 100 mV, rounded down to a table step (4050 mV, code 5).
- **Temperature:** charging only within **0–45 °C**, with a **3 °C** hysteresis once blocked.
- **Programmed at probe, never inherited from LK:** `VBAT_OV_VTH` = 2 (4.3 V) with `VBAT_OV_EN` = 1; `VCDT_HV_VTH` = 10 (6.5 V) with `VCDT_HV_EN` = 1.
- **Fail closed:** any of the following means charging off and no CHRWDT kick: ADC timeout, VBAT outside 3000–4400 mV, NTC outside the table (−20..60 °C), battery absent (`RGS_BATON_UNDET`), charger > 6500 mV.
- **Low battery:** with charging allowed, VBAT ≤ **3450 mV** on 3 consecutive readings calls `orderly_poweroff(true)`.
- **Partitions:** only `boot` (mmcblk0p7) and `userdata` are written. Every `dd` checks `PARTNAME=boot` first and verifies sha256 afterwards. Fallback: `out/boot-nura.img` through fastboot.
- **Repositories:** commits go to `~/nura-work` and `~/nura-work/pmaports` only, never to the mtkclient repo. Every commit message ends with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.
- **Secrets:** the phone password must not appear in any file, log or commit.

## Register map (MT6328, pwrap regmap addresses; from `upmu_hw.h`, matches mainline `registers.h`)

| Field | Reg | Mask << shift |
|---|---|---|
| RGS_CHRDET / RG_CHR_EN / RG_CSDAC_EN / RG_VCDT_HV_EN / RGS_VCDT_HV_DET | 0x0f48 | 1<<5 / 1<<4 / 1<<3 / 1<<0 / 1<<7 |
| RG_VCDT_HV_VTH | 0x0f4a | 0xf<<4 |
| RG_CS_EN / RG_VBAT_CV_EN | 0x0f4c | 1<<3 / 1<<1 |
| RG_VBAT_CV_VTH | 0x0f4e | 0x1f<<0 |
| RG_CS_VTH | 0x0f50 | 0xf<<0 |
| RG_VBAT_OV_EN / RG_VBAT_OV_VTH / RGS_VBAT_OV_DET | 0x0f54 | 1<<0 / 7<<1 / 1<<6 |
| RG_BATON_EN / BATON_TDET_EN | 0x0f56 | 1<<0 / 1<<2 |
| RG_PCHR_FLAG_EN | 0x0f5c | 1<<4 |
| RG_CHRWDT_TD / RG_CHRWDT_EN / RG_CHRWDT_WR | 0x0f62 | 0xf<<0 / 1<<4 / 1<<8 |
| RG_CHRWDT_INT_EN / RG_CHRWDT_FLAG_WR / RGS_CHRWDT_OUT | 0x0f66 | 1<<0 / 1<<1 / 1<<2 |
| RG_CSDAC_STP_INC / RG_CSDAC_STP_DEC | 0x0f74 | 7<<0 / 7<<4 |
| RG_CSDAC_DLY / RG_CSDAC_STP | 0x0f76 | 7<<0 / 7<<4 |
| RG_ULC_DET_EN / RG_HWCV_EN / RG_CSDAC_MODE / RG_VCDT_MODE | 0x0f7a | 1<<7 / 1<<6 / 1<<2 / 1<<1 |
| RGS_BATON_UNDET | 0x0f9a | 1<<0 |
| AUXADC_CK_AON | 0x0e94 | 1<<15 |
| RG_VBUF_EN | 0x0eb0 | 1<<7 |
| RG_CLKSQ_EN_AUX_AP_MODE | 0x028a | 1<<8 |
| AUXADC_RQST0_SET (write 1<<ch) | 0x0e8a | |
| ADC out, CH0 BATSNS (by AP) / CH1 ISENSE (by AP) | 0x0e2e / 0x0e32 | 15-bit, RDY bit 15 |
| ADC out, CH2 VCDT / CH3 BATON / CH4 PMIC temp | 0x0e04 / 0x0e06 / 0x0e08 | 12-bit, RDY bit 15 |

**Enable sequence** (BSP `charging_enable(true)`), in this order:
1. `CSDAC_DLY`=4, `CSDAC_STP`=1, `CSDAC_STP_INC`=1, `CSDAC_STP_DEC`=2;
2. `CS_EN`=1, `HWCV_EN`=1, `VBAT_CV_EN`=1, `CSDAC_EN`=1, `PCHR_FLAG_EN`=1;
3. `CHR_EN`=1, `CSDAC_MODE`=1, `CSDAC_EN`=1.

**Disable sequence:** `CHRWDT_INT_EN`=0, `CHRWDT_EN`=0, `CHRWDT_FLAG_WR`=0, `CSDAC_EN`=0, `CHR_EN`=0, `HWCV_EN`=0.

**Kick** (BSP `charging_reset_watch_dog_timer`): `CHRWDT_TD`=td, `CHRWDT_WR`=1, `CHRWDT_INT_EN`=1, `CHRWDT_EN`=1, `CHRWDT_FLAG_WR`=1.

---

## Review Focus

1. **Booting with the battery already above `end`** (the stale reading was 4356 mV): nothing may charge, status reads "Not charging", and charging starts only once VBAT ≤ start. Covered by unit test `decide_idle_above_stop_stays_off` and the phase 2 on-device first boot.
2. **USB unplugged while charging:** state drops to off at once, no kick, `usb/online`=0; on replug it follows the band again. Covered by unit test `decide_no_vbus_is_off` and the Task 4 unplug test (done by the user, read back from `/var/log/battery.csv`).
3. **ADC never ready, or NTC open or shorted:** fail closed (off, no kick, health ≠ Good). Covered by unit tests `decide_adc_fail_is_invalid`, `ntc_out_of_table_false`; the driver must treat an RDY timeout as invalid.
4. **Out-of-range sysfs writes:** `end` ≤ `start` or > 100 returns -EINVAL; current 5000 mA reads back 450000 µA. Covered by unit tests `cs_code_clamps` and `cv_code_clamps`, plus the Task 4 sysfs step.
5. **Kernel hang while charging:** CHRWDT cuts charging within TD. Covered by the Task 4 `stop_kicking` test, which also measures TD.

---

### Task 1: Kernel work tree, patch generation and deploy script

**Files:**
- Create: `~/nura-work/scripts/ktree.sh`. It runs in the container through `nura.sh`, with the tree at `/pmb/ksrc/tree`. Subcommands:
  - `init`: extract `/pmb/cache_distfiles/linux-v7.0.10-mt6735.tar.gz`, `git init`, commit "base", then `git am` every `pmaports/device/testing/linux-postmarketos-mediatek-mt6735/0*.patch`;
  - `sync`: copy `charger/mt6328-charger.c` and `charger/mt6328-charger-calc.h` into `drivers/power/supply/`;
  - `patches`: `git format-patch base..HEAD -o <pkgdir>` (overwrites `0001`…, numbered in order).
- Create: `~/nura-work/scripts/deploy_kernel.sh <pkgrel>`. In order:
  1. copy the r`<pkgrel>` apk out of `/pmb/packages/edge/aarch64/`;
  2. scp it to the phone and `apk add --allow-untrusted`;
  3. scp `/boot/boot.img` back to `out/boot-r<pkgrel>.img` (retry once on failure);
  4. run `scripts/check_bootimg.py`;
  5. on the phone, check `PARTNAME=boot`, `dd … of=/dev/mmcblk0p7 conv=fsync`, and compare the sha256 of `head -c size`;
  6. reboot, wait for SSH, then print `uname -v` and `uptime`. Stop with a non-zero exit at the first failure.
- Uses: `out/phssh.sh`, `out/phsudo.sh` (`PH_IP=@LAN_IP@`).

**Interfaces:**
- Produces: `ktree.sh {init|sync|patches}` and `deploy_kernel.sh <pkgrel>`, used by Tasks 3 and 4.

- [ ] **Step 1:** Run `nura.sh sh /work/scripts/ktree.sh init`. Expected: `git log --oneline | wc -l` = 2 (base and the 0001 DTS patch).
- [ ] **Step 2:** Run `ktree.sh patches` on the unchanged tree, then `git -C pmaports diff --stat`. Expected: no change to the content of `0001` (only `From`/date header lines may differ; if so, keep the regenerated file and note it).
- [ ] **Step 3:** Dry-run the deploy with the current r17: `scripts/deploy_kernel.sh 17`. Expected: `check_bootimg OK`, sha `b49be102…` before and after the `dd`, phone back up with `#18` in `uname -v`.
- [ ] **Step 4:** Commit both scripts in `~/nura-work`: `git commit -m "scripts: kernel work tree + deploy_kernel"`.

### Task 2: Pure calculations and charge decision, with host tests

**Files:**
- Create: `~/nura-work/charger/mt6328-charger-calc.h`. Header only, `static inline`. Includes `<linux/types.h>` under `__KERNEL__`, otherwise `<stdbool.h>`/`<stdint.h>`. No allocation, no floating point.
- Create: `~/nura-work/tests/charger/test_calc.c` and `~/nura-work/tests/charger/run.sh`. The script runs `clang -std=c11 -Wall -Wextra -Werror -I charger tests/charger/test_calc.c -o /tmp/test_calc && /tmp/test_calc` inside `nura.sh`.

**Interfaces (all in `mt6328-charger-calc.h`):**
- `int mt6328_batsns_mv(unsigned raw15)` returns raw × 3 × 1800 / 32768.
- `int mt6328_adc12_mv(unsigned raw12)` returns raw × 1800 / 4096.
- `int mt6328_vcdt_charger_mv(int adc_mv)` returns adc_mv × 369 / 39 (R_CHARGER 330k/39k).
- `bool mt6328_ntc_temp_dc(int baton_mv, int *temp_dc)`:
  - R = 16900 × V / (1800 − V);
  - linear interpolation over the 10 k table (−20…60 °C, 5 °C steps, values from the spec);
  - the result is in tenths of °C;
  - returns false if V ≤ 0, V ≥ 1800, or R is outside [3014, 68237].
- `int mt6328_soc_to_mv(int soc)` and `int mt6328_mv_to_soc(int mv)`:
  - linear interpolation, clamped to 0..100;
  - table (soc, mV): (100,4286) (95,4218) (90,4159) (85,4105) (80,4051) (75,4010) (69,3943) (64,3907) (59,3857) (54,3813) (49,3783) (44,3761) (39,3742) (34,3728) (29,3712) (24,3693) (19,3675) (14,3646) (8,3626) (3,3578) (1,3477) (0,3403).
- `int mt6328_cv_code(int mv)`:
  - returns the index of the largest CV table entry ≤ min(mv, 4200);
  - CV table in mV, index order: 3775, 3800, 3850, 3900, 4000, 4050, 4100, 4125, 4137, 4150, 4162, 4175, 4187, 4200.
- `int mt6328_cs_code(int ma)`:
  - returns the code of the largest current ≤ min(ma, 450);
  - CS table in mA, code order: 2000, 1600, 1500, 1350, 1200, 1100, 1000, 900, 800, 700, 650, 550, 450, 300, 200, 70;
  - below 70 it returns code 15.
- `int mt6328_cs_ma(int code)` and `int mt6328_cv_mv(int code)` are the reverse lookups.
- Decision types:
  - `struct mt6328_chg_in { bool adc_ok, vbus, bat_present; int vbat_mv, temp_dc, charger_mv; }`
  - `struct mt6328_chg_cfg { int start_mv, stop_mv, tmin_dc, tmax_dc, thyst_dc, lowoff_mv; }`, with `lowoff_mv` 0 meaning disabled
  - `struct mt6328_chg_state { bool charging, temp_block; int low_count; }`
  - `enum mt6328_verdict { MT6328_OFF_INVALID, MT6328_OFF, MT6328_ON, MT6328_POWEROFF }`
- `enum mt6328_verdict mt6328_chg_decide(struct mt6328_chg_state *st, const struct mt6328_chg_in *in, const struct mt6328_chg_cfg *cfg)` updates `st->charging` to match the verdict. Rules, in this order:
  1. invalid (`!adc_ok`, VBAT outside 3000–4400, `!bat_present`, `charger_mv` > 6500) → `OFF_INVALID`;
  2. `lowoff_mv` > 0 and VBAT ≤ `lowoff_mv` on 3 consecutive calls → `POWEROFF`;
  3. `!vbus` → `OFF`;
  4. temperature block: set when temp < `tmin` or > `tmax`; clear only when `tmin + thyst` ≤ temp ≤ `tmax − thyst`; while blocked → `OFF`;
  5. charging and VBAT ≥ `stop` → `OFF`; not charging and VBAT ≤ `start` → `ON`; otherwise keep the current state.

- [ ] **Step 1: Write the failing tests** in `test_calc.c` (a tiny `CHECK(cond)` macro; exits non-zero on the first failure):
  - **ADC scaling:**
    - `batsns_mv(0x6741) == 4356`
    - `adc12_mv(0x53d) == 589`
    - `vcdt_charger_mv(589) == 5572`
  - **NTC:**
    - `ntc_temp_dc(669)` true, result within 245..255
    - `ntc_temp_dc(406)` true, result within 445..455
    - `ntc_out_of_table_false`: 0, 1800 and 1500 return false
  - **OCV:**
    - `soc_to_mv(70) == 3954`, `soc_to_mv(50) == 3789`, `soc_to_mv(100) == 4286`, `soc_to_mv(0) == 3403`
    - `mv_to_soc(3954) == 70`, `mv_to_soc(4300) == 100`, `mv_to_soc(3000) == 0`
  - **Register codes:**
    - `cv_code_clamps`: `cv_code(4050) == 5`, `cv_code(4049) == 4`, `cv_code(4300) == 13`
    - `cs_code_clamps`: `cs_code(200) == 14`, `cs_code(450) == 12`, `cs_code(2000) == 12`, `cs_code(100) == 15`
  - **Decision**, with cfg {3789, 3954, 0, 450, 30, 0} and valid inputs (vbus, present, temp 300, charger 5000), unless noted:
    - `decide_adc_fail_is_invalid`
    - `decide_no_vbus_is_off`
    - `decide_idle_above_stop_stays_off`: VBAT 4356, not charging → `OFF`
    - `decide_starts_at_start`: VBAT 3789 → `ON`
    - `decide_hysteresis_keeps_on`: charging, VBAT 3900 → `ON`
    - `decide_stops_at_stop`: charging, VBAT 3954 → `OFF`
    - `decide_hot_blocks_until_hyst`: 451 → `OFF`; 430 → still `OFF`; 419 → `ON` when VBAT ≤ start
    - `decide_charger_overvolt_invalid`: charger 6600
    - `decide_lowoff_after_3`: `lowoff_mv` 3450; VBAT 3440 three times → `POWEROFF` on the third call only
- [ ] **Step 2:** Run `tests/charger/run.sh`. Expected: compile error (header missing), i.e. FAIL.
- [ ] **Step 3:** Implement `mt6328-charger-calc.h` with the interfaces above.
- [ ] **Step 4:** Run `tests/charger/run.sh`. Expected: `all N checks passed`, exit 0.
- [ ] **Step 5:** Commit in `~/nura-work`: `git commit -m "charger: calc header (ADC/NTC/OCV/codes/decision) + host tests"`.

### Task 3: Driver phase 1 — measure only (no charger register writes), battery log

**Files:**
- Create: `~/nura-work/charger/mt6328-charger.c`, copied into the tree by `ktree.sh sync`.
- Modify (in `/pmb/ksrc/tree`, one commit each):
  - `drivers/mfd/mt6397-core.c`: add `{ .name = "mt6328-charger", .of_compatible = "mediatek,mt6328-charger" }` to `mt6328_devs[]`. Commit "mfd: mt6397: add mt6328-charger cell".
  - `drivers/power/supply/Kconfig`: `config CHARGER_MT6328` (tristate, depends on `MFD_MT6397`). `drivers/power/supply/Makefile`: `obj-$(CONFIG_CHARGER_MT6328) += mt6328-charger.o`. Commit "power: supply: add mt6328-charger" together with the two synced files.
  - DTS, amending the 0001 commit: under the `&pwrap` pmic node, `charger { compatible = "mediatek,mt6328-charger"; };`. There is no `mediatek,allow-charging` property yet.
- Modify (pmaports package):
  - `config-postmarketos-mediatek-mt6735.aarch64`: `CONFIG_CHARGER_MT6328=y`.
  - `APKBUILD`: add the regenerated patches to `source=`, `pkgrel=18`, then run `pmbootstrap checksum`.
- Create:
  - `~/nura-work/deploy/lotus/batterylog`: a sh loop that every 60 s appends `ISO-time,vbat_mv,temp_c,status,capacity,usb_online,usb_mv` to `/var/log/battery.csv`, writing the header once.
  - `~/nura-work/deploy/lotus/batterylog.initd`: OpenRC, `command_background`, after `local`.

**Interfaces:**
- Consumes: Task 2 header; `ktree.sh`, `deploy_kernel.sh`.
- Produces:
  - `struct mt6328_chg` (driver private data: regmap, cfg, state, last reading, mutex, delayed_work);
  - `int mt6328_adc_read(struct mt6328_chg *c, int ch, unsigned *raw)`: sets CK_AON/VBUF/CLKSQ, writes `RQST0_SET` = 1<<ch, polls RDY every 100 µs for up to 20 ms, returns -ETIMEDOUT otherwise;
  - `int mt6328_measure(struct mt6328_chg *c, struct mt6328_chg_in *in)`: CH0 averaged over 4 samples, CH3, CH2, plus `CHRDET` and `BATON_UNDET`;
  - power_supply `battery` (POWER_SUPPLY_TYPE_BATTERY): STATUS, PRESENT, HEALTH, VOLTAGE_NOW (µV), TEMP (0.1 °C), CAPACITY, CHARGE_CONTROL_START_THRESHOLD, CHARGE_CONTROL_END_THRESHOLD, CONSTANT_CHARGE_CURRENT (µA), CONSTANT_CHARGE_VOLTAGE (µV);
  - power_supply `usb` (POWER_SUPPLY_TYPE_USB): ONLINE, VOLTAGE_NOW;
  - module parameter `allow_charging` (bool, 0644), initialised from the DT property `mediatek,allow-charging`. In phase 1 the work calls `mt6328_chg_decide` but, when not allowed, performs no charger write and logs what it would have done.
- Every 10 s, and on every state change, the work logs one `dev_info` line: `vbat=… temp=… vcdt=… chrdet=… verdict=…`.

- [ ] **Step 1:** Write the driver, sync it, add the commits, regenerate the patches, set `pkgrel` and the config, run `pmbootstrap checksum` and `pmbootstrap build --force --arch aarch64 linux-postmarketos-mediatek-mt6735` (log in `out/build-r18.log`). Expected: `BUILD-OK`, no new warnings from `mt6328-charger.c`.
- [ ] **Step 2:** Run `scripts/deploy_kernel.sh 18`. Expected: the phone comes back and the probe log shows `mt6328-charger … registered`.
- [ ] **Step 3: Verify the phase 1 readings** on the phone, reading `/sys/class/power_supply/battery/*` and `usb/*`. Expected:
  - VBAT within 3400–4400 mV, and `capacity` consistent with `mv_to_soc`;
  - temperature within 15–45 °C, and rising ≥ 1 °C after 5 min of `yes > /dev/null`;
  - `usb/online` = 1;
  - `usb/voltage_now` within 4.5–5.6 V.

  Record the result, the raw values and the 4356 mV question in the ledger.
- [ ] **Step 4:** Confirm the driver wrote no charger register: `0f48` still has bit 4 = 0 and `0f4e`/`0f50` are unchanged since boot (regmap debugfs).
- [ ] **Step 5:** Install and start `batterylog`. Ask the user to unplug USB for about 60 s and replug. Expected in `battery.csv`: a row with `usb_online=0`, then rows with 1 again.
- [ ] **Step 6: Gate.** Report the numbers to the user. Continue only if VBAT and temperature are both plausible. If they are not, fix the scaling, rebuild as r18.x, and repeat.
- [ ] **Step 7:** Commit `~/nura-work` (charger, deploy) and `pmaports` (package): "linux-…: mt6328-charger phase 1 (measure only)".

### Task 4: Driver phase 2 — charging, limits, watchdog, sysfs, low-battery poweroff

**Files:**
- Modify: `~/nura-work/charger/mt6328-charger.c`; DTS (amend 0001): add `mediatek,allow-charging;` to the charger node; `APKBUILD` `pkgrel=19`.

**Interfaces:**
- Consumes: Task 3 driver.
- Produces:
  - `static void mt6328_hw_limits(struct mt6328_chg *c)`, run at probe before anything else: OV, VCDT_HV, `CS_VTH` = `cs_code(cfg current)`, `CV_VTH` = `cv_code(soc_to_mv(end)+100)`, `CHRWDT_TD` = `td`;
  - `static void mt6328_chg_enable(struct mt6328_chg *c, bool on)`: the sequences in the register map;
  - `static void mt6328_wdt_kick(struct mt6328_chg *c)`: the kick sequence; it is called only when the verdict is `MT6328_ON` from a measurement taken in this run;
  - module parameter `stop_kicking` (bool, 0644, debug);
  - module parameter `td` (uint, 0644, default 3; the value LK uses; the timeout is measured in Step 5);
  - writable: START/END thresholds (-EINVAL unless 0 ≤ start < end ≤ 100; writing recomputes `start_mv`/`stop_mv`/CV) and CONSTANT_CHARGE_CURRENT (clamped, rewrites `CS_VTH`);
  - `remove`/`shutdown` call `mt6328_chg_enable(false)`;
  - verdict `POWEROFF` calls `orderly_poweroff(true)` once (with `lowoff_mv` = 3450 only while `allow_charging` is set).

- [ ] **Step 1:** Implement, build r19 (`out/build-r19.log`), and run `deploy_kernel.sh 19`. Expected: boot succeeds; with the battery above `end`, status reads "Not charging" and `0f48` bit 4 = 0 (Review Focus 1).
- [ ] **Step 2:** Check that the limits were programmed: `0f50` & 0xf = 14, `0f4e` & 0x1f = 5, (`0f54`>>1) & 7 = 2, (`0f4a`>>4) & 0xf = 10.
- [ ] **Step 3: Band test.**
  1. Read the current SoC s.
  2. Write `end` = s + 3 and `start` = s + 1. Expected within one loop: Charging, `0f48` bit 4 = 1, VBAT rising in `battery.csv`.
  3. When VBAT ≥ stop: Not charging.
  4. Restore 50/70.
- [ ] **Step 4: sysfs clamps.**
  - `echo 5000000 > constant_charge_current`, then read back: 450000.
  - `echo 80 > charge_control_start_threshold` while `end` is 70: -EINVAL.
  - Restore 200000.
- [ ] **Step 5: Fail-safe test**, while charging (band as in Step 3):
  1. `echo 1 > /sys/module/mt6328_charger/parameters/stop_kicking`.
  2. Time how long until `0f48` bit 4 = 0 and `0f66` bit 2 = 1. Expected: well under 60 s. Record TD.
  3. If the timeout is not 20–40 s, set the `td` default that gives 30–40 s, rebuild, and repeat.
  4. `echo 0 > stop_kicking`: charging resumes.
- [ ] **Step 6:** Ask the user to unplug USB while it is charging, then replug (Review Focus 2). Expected in `battery.csv`/dmesg: an OFF verdict, `usb_online=0`, then a return to the band.
- [ ] **Step 7:** Commit both repos: "linux-…: mt6328-charger phase 2 (charging, CHRWDT, sysfs)".

### Task 5: Phase 3 soak (24 h), documentation

**Files:**
- Modify: `~/nura-work/NOTES.md` (charger section, sysfs, how to change the band; persist through a line in `/etc/local.d/charger.start`).
- Modify: the memory file `goal-postmarketos-lotus.md` and the ledger.

- [ ] **Step 1:** Leave the phone on .205 port 1 for 24 h with the default band.
- [ ] **Step 2:** Analyse `battery.csv`. Expected:
  - no downward trend in VBAT minima over 24 h;
  - count the charge ↔ idle transitions per day;
  - maximum temperature < 45 °C.

  If VBAT trends down, stop and ask the user about the .205 port, as the spec says.
- [ ] **Step 3:** Write the NOTES section and update memory and ledger. Commit "NOTES: charger".
- [ ] **Step 4:** Report the results to the user.
