# MAX II build for the single physical MMU interface

This is the tracked Quartus flow for the active consolidated `rtl/apple_fpga/rtl_single/cpld_top.v` design. The physical interface has one address format: CPLD outputs `MEM_ADDR_OUT[18:8]`; CPU `A7..A0` connect directly to the single SRAM. The active design has no parallel-flash select or flash device model.

## Targets

| Command | Device | Use |
| --- | --- | --- |
| `bash scripts/build-maxii.sh epm570` | `EPM570T100C5` | Phase 1 single-SRAM implementation fit target |
| `bash scripts/build-maxii.sh epm240` | `EPM240T100C5` | Smaller-device feasibility comparison |
| `bash scripts/build-maxii.sh epm570t144` | `EPM570T144C5` | Higher-pin-count comparison |

The scripts transfer only `rtl/apple_fpga/rtl_single/*.v` and the tracked files in `quartus/maxii/` to an isolated remote work directory. They preserve reports and source hashes locally under ignored `rtl/build/rtl-maxii/` output. They make no board pin assignments and do not authorize programming a device.

## Reproducible commands

The remote host alias defaults to `devel-rtl` and can be set with `RTL_BUILD_HOST`.

```bash
ssh -o BatchMode=yes devel-rtl 'hostname; ~/Tools/intelFPGA_lite/25.1std/quartus/bin/quartus_sh --version'
command -v rsync
bash -n scripts/build-maxii.sh scripts/remote-fit-maxii.sh tests/test_remote_maxii_build.sh
bash tests/test_remote_maxii_build.sh
bash scripts/build-maxii.sh epm570
```

The mock test validates target selection, source transfer, configuration, failure propagation and report retrieval. It is not Quartus evidence. The real run must use `EPM570T100C5`, the current eleven address outputs, and the synthesized 64-byte Stage 0 ROM at `$FFC0–$FFFF`.

## Report review limits

Retain the exact `sources.sha256`, Quartus versions, compile log, map and fit reports, pin report, and timing report. Confirm the high SRAM address outputs remain functional, the fitted design contains only `boot_stage0_rom` for bootstrap, bank 7 is selected for logical ROM reads, and the physical SRAM address reaches `$7FFFF`. Stage 1 is controller firmware delivered through IOMEM and does not add a second synthesized ROM. Check the four active peripheral selects against the [ownership interface](peripheral-ownership.md).

The tracked SDC constrains `CLK_14M` and the related generated `PHI_0` and `PH3` phases only. It has no board-specific input/output delay, pin, voltage, reset, or PCB timing data. A successful fit and timing report therefore show implementation feasibility, not PCB timing closure, electrical compatibility, or hardware validation.

## Historical HW-0008 result (pre-Phase 1)

See the [current verification report](verification/CPLD-HW-0008/README.md) for the EPM570T100C5 fit, Quartus pin map, and timing margins.

## Initial HW-0007 result

The EPM570T100C5 full Quartus flow completed on `devel-rtl` on 2026-12-02, before the single-SRAM Phase 1 change. This is historical comparison evidence, not a fit of the active design. The exact retrieved reports and effective inputs are in [`docs/verification/CPLD-HW-0007/maxii-fit-20261202/`](verification/CPLD-HW-0007/maxii-fit-20261202/).

- Quartus Prime Lite `25.1std.0` build 1129; source-set hash list: `sources.sha256`.
- Fit: 334/570 logic elements (59%), 66/76 user pins (87%), 0/1 UFM. EPM570 fit and POF generation succeeded.
- `MEM_ADDR_OUT[18]` and `[17]` both remained output ports. That build used the prior flash architecture and does not establish Phase 1 ROM-bank behavior.
- Fitter warning: no exact pin locations were assigned to any of 66 pins. The package map is therefore not a board pinout.
- Timing models: setup slack is −7.316 ns on `SPI_CLK`, −3.356 ns on `PHI_0`, and +67.017 ns on `CLK_14M`; hold slack is −2.532 ns on `PHI_0`, +1.698 ns on `CLK_14M`, and +1.901 ns on `SPI_CLK`. Quartus reports timing requirements not met.
- No input/output delays are assigned to `MEM_ADDR_OUT` or `BUS_WR_N`. The reports do not establish SRAM address setup before write termination, package pin compatibility, PCB timing, CDC safety, or electrical operation. Do not treat the generated POF as programming authorization.
