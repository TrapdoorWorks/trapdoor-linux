# BL31 (Trusted Firmware-A)

`thea1200.patch` applies to TF-A v2.14.0 (commit 1d5aa93). TF-A is BSD-3-Clause and the patch keeps that licence.

This is exactly what runs on the board today, debug output included. It mixes fixes with traces:

| Change | Kind |
|---|---|
| map BL33 from a 2 MB aligned address (`THEA_BL33ALIGN`) | fix |
| do not mark the DMA channels non-secure (`THEA_NODMA`) | fix |
| do not read the device tree for a power chip (`THEA_NOFDT`, no `sunxi_pmic_setup`) | fix |
| `THEA_MARK`, `THEA_SRAMCHK`, `THEA_CPUON`, `THEA_TRACE`, `THEA_T3` | debug, to be removed and then tested |

Build: `make PLAT=sun50i_h6 DEBUG=0 SUNXI_SETUP_REGULATORS=0 PRELOADED_BL33_BASE=0x4a001000 LOG_LEVEL=40 bl31`
