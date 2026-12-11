# Nura (postmarketOS) on the VNPT Lotus S3 LTE (MT6753)

Work files for running headless Nura edge with mainline Linux 7.0.10 on a VNPT Lotus S3 LTE
(MediaTek MT6753, MT6328 PMIC, 3 GB RAM), installed on eMMC and used as a small 24/7 server.
The device and kernel packages are in the `vnpt-lotuss3` branch of the pmaports fork; this repo
holds what goes around them.

- `NOTES.md`: board quirks, install, rollback, network setup. Start here.
- `smp/`, `docs/smp-notes.md`: all 8 CPU cores. The stock firmware's PSCI CPU_ON does not power
  the core, so the kernel uses its own `mediatek,mt6735-smp` enable-method.
- `charger/`, `tests/charger/`: MT6328 charger/battery driver. It is measure-only for now; see the
  design and plan in `docs/`.
- `statusd/`: status screen daemon (Rust).
- `scripts/`: build helpers (`ktree.sh`, kernel work tree ↔ pmaports patches), `deploy_kernel.sh`.
- `deploy/`: files installed on the phone and on the USB host. Addresses are `@NAME@`
  placeholders; see `site.env.example`.
- `nura.sh`, `Containerfile`, `entry.sh`: the pmbootstrap build container.

Everything here is specific to one device. Flashing a phone can brick it; read `NOTES.md` first.
