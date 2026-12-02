# CPLD-HW-0007 review corrections R01–R04

- Ticket branch `factory-m1-apple-cpld` revision: `2617a3832bae103d72d9d1c34e5d632f26a4de31`
- Source branch: `maxii-mmu-work`
- Source rework baseline: `c27eb7b611e49517f18e844c0cf677c671e2fa74`
- Source correction commit: `8046d62df2bdf1196cc8f49d59db0aaa8a6a9dca` (`Fix C073 capture phase and strobe qualification`)

This handoff implements only the mandatory R01–R04 corrections. The initial architecture, physical mapping, ROM contract, and HDD behavior remain intact.

## Corrections

- **R01 — falling-edge capture:** The `$C073` selector captures `C073_BANK_DATA[2:0]` on `negedge PHI_0`, with reset priority and `DMA_N` grant qualification. The edge-triggered block does not use `bus_phase_valid`, which includes `PHI_0`.
- **R02 — phase-directed regression:** The test drives a stale byte before PHI_0 rises, changes to the valid byte while PHI_0 is high, and checks the translated bank on the following AUX cycle. It also covers the previous bank, reset, DMA denial, reads, back-to-back writes, and the logical-bank-7/AUX0 alias. The [rising-edge mutation log](c073-rising-edge-mutation-check.log) shows the regression fails both late-data and consecutive-write checks when the old positive-edge implementation is substituted.
- **R03 — qualified paddle strobe:** The `$C073` contribution to `PDL_STROBE_N` now requires reset deasserted and DMA granted. The existing `$C070` decode and paddle timer are unchanged. Tests confirm `$C070` still starts the paddle from idle; a granted `$C073` write starts it; and reads, reset-owned writes, and DMA-owned writes do not assert the new strobe or start an idle paddle.
- **R04 — repeated verification:** Consolidated regression, CMake production build, Verilator lint and production model build, ROM image parity, and the actual EPM570T100C5 Quartus synthesis/fit/timing flow were repeated. Logs and Quartus reports are included here.

## Regression and compatibility evidence

`bash emulator/onboard/verification/run_tests.sh` passed with **30,837 checks and zero failures**:

| Suite | Checks | Failures |
| --- | ---: | ---: |
| ROM backing | 45 | 0 |
| ROM bus and physical MMU | 30,312 | 0 |
| Slot-7 firmware CPU/RTL | 126 | 0 |
| HDD IOMEM | 354 | 0 |

The RamWorks-style scan found seven distinct AUX banks (candidate IDs `00`–`06`). The protected `images/harddrive/hdd_01.bin` SHA-256 was `430e096513740a82382082af8216dd3e67369a550e3d555200317b92ebb943b4` before and after the suite. The ROM bus fixture exported by the run had SHA-256 `742e9129a878e01e2e99ff4519d494e6e54ba2d261327e43b5d16e46698f9210`.

For ROM export parity, the deterministic slot fixture was built against the source baseline and the rework source. Both 131,072-byte exports were byte-identical with SHA-256 `338e268b322b6bc0253587dbfde74401dc7db53ceeaaa1a45625163244a9e184`. No Apple ROM image, slot-7 firmware, or video implementation was changed. The harness’s optional CATALOG and typed BASIC/PR#7 branches are conditional and are not claimed as separately exercised by this run.

## Build and lint

- `cmake -S cmake -B cmake/build && cmake --build cmake/build --clean-first --parallel 2` — PASS; `apple_cpld` linked. The build reports warnings in the existing embedded XA sources, which are outside this change.
- `VERILATOR_ROOT=/home/marcio/Tools/verilator verilator --lint-only -Wall -Wno-UNUSEDPARAM --pins-inout-enables --top-module cpld_top -Irtl_single rtl_single/*.v` — PASS with Verilator 5.045 devel (`v5.044-96-g30e6cd909`).
- Fresh production model build — PASS; 20 RTL modules compiled with Verilator 5.045 devel using `VERILATOR_ROOT=/home/marcio/Tools/verilator verilator --cc --build -j 2 -Wall -Wno-UNUSEDPARAM --pins-inout-enables -D_DEBUG_GPIO -DEXTERNAL_CPU -DVERILATOR_RUN -DEXTERNAL_MEMORY --top-module cpld_top --Mdir <fresh-temporary-directory> -Irtl_single rtl_single/*.v`.
- ROM parity: [`rom-image-parity.log`](rom-image-parity.log).
- Full logs: [`consolidated-regression.log`](consolidated-regression.log), [`cmake-build.log`](cmake-build.log), [`verilator-lint.log`](verilator-lint.log), and [`verilator-production-build.log`](verilator-production-build.log).

## EPM570 synthesis, fit, and timing

`bash scripts/build-maxii.sh epm570` completed successfully on `devel-rtl` for **EPM570T100C5** using Quartus Prime Lite `25.1std.0` build 1129. The Fitter reports 331/570 logic elements (58%), 66/76 user pins (87%), and 0/1 UFM. The generated POF SHA-256 is `0c6356a866f2862b7368bc38f1a747e03e6c75dfb2534e8f9b4c745167c90754`; the POF remains in ignored build output and is not included as a programming deliverable.

Timing analysis completed, but the current constraints do not meet all timing requirements:

| Check | Slack |
| --- | ---: |
| Setup `SPI_CLK` | −7.824 ns |
| Setup `PHI_0` | −3.688 ns |
| Setup `CLK_14M` | +66.989 ns |
| Hold `PHI_0` | −2.534 ns |
| Hold `CLK_14M` | +1.697 ns |
| Hold `SPI_CLK` | +1.898 ns |

Quartus auto-placed the used pins for this fit, but the project has no board-validated package pin assignments; the fitter marks each top-level port as missing a user location assignment. The project also has no board-specific input/output delays for `MEM_ADDR_OUT` or `BUS_WR_N`. This is synthesis, fit, and timing-analysis evidence only; it does not establish PCB timing closure, pin compatibility, CDC safety, electrical operation, or hardware behavior. R05 remains for subsequent hardware qualification; no SPI clock redesign or timing-path suppression was made.

Quartus command output is in [`epm570-fit.log`](epm570-fit.log). Retrieved source hashes, toolchain details, fitter reports, pin report, and timing reports are in [`epm570-fit/`](epm570-fit/).

## Scope boundary

D01 remains a nonblocking observation. This rework makes no ROM, slot-7 firmware, or video behavior changes. It does not begin CPLD-HW-0008 or CPLD-HW-0009, merge into `maxii-main`, or resolve CPLD-HW-0007. The source and evidence are submitted for independent review and owner acceptance.
