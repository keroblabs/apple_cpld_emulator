# CPLD-HW-0007 mandatory correction R06

- Ticket branch `factory-m1-apple-cpld` revision: `bf8baafd4529f59045bc12c3e3025ba8c388aec1`
- Source branch: `maxii-mmu-work`
- Source baseline: `462ee478d11317584bc001d73898d3ea3f15a91e`
- R06 implementation commit: `2572d60` (`CPLD-HW-0007 restore independent video observer`)
- Prior accepted R01–R04 implementation and EPM570 fit: `8046d62df2bdf1196cc8f49d59db0aaa8a6a9dca`

This change implements R06 only. It restores the independent CPU bus video observer and the `$C073` mirror using `sw_switch.c/.h`. The video controller accepts only the original three CPU bus arguments and has no dependency on physical MMU addresses or decoded CPLD bank data. The RTL and synthesis sources were not changed. R01–R04, ROM backing, and slot-independent HDD firmware behavior are preserved.

## R06 implementation

- Restored `mmu_controller_access(address, data, is_read)` and removed `physical_address` from the observer data and API.
- Restored the four original display write regions and their RAMWR, 80STORE, PAGE2, and HIRES priority rules. Main RAM is always mirrored; standard AUX0 is mirrored only when selected by the logical video mapping. Extended AUX1–AUX6 physical banks do not enter the video shadow. CPU reads do not write it.
- Added `SW_AUX_BANK` immediately before `SW_MAXINDEX`. The write-only `$C073` handler stores `data & 7` through the existing switch array and normalizes logical bank 7 to AUX0. Reads leave it unchanged. Existing switch initialization/reset sets the mirror to zero.
- The board service submits only completed CPU bus read/write transactions after the raw RESET and DMA_N pins qualify CPU ownership. It passes the original CPU address, data, and direction, with no translated address.
- Updated direct RTL test helpers to notify the observer for corresponding valid CPU writes. Reset/DMA-denied pin tests and the isolated HDD/IOMEM-only fixture are documented in the test source.

The current emulator schedules CPU bus cycles synchronously and does not model an autonomous DMA owner or asynchronous external reset scheduler. Raw RESET/DMA_N qualification is exercised at the completed-cycle boundary with directed pin tests. The startup reset path resets switch storage through `mmu_controller_init`/`sw_switch_init`; the direct runtime reset fixture uses `sw_switch_reset` and preserves video RAM. The fixture explicitly re-establishes physical TTL soft-switch state through CPU-visible writes because not every 74LS259 mapping latch is cleared by its reset pulse alone.

## Verification

`bash emulator/onboard/verification/run_tests.sh` passed with **30,886 checks and zero failures**:

| Suite | Checks | Failures |
| --- | ---: | ---: |
| ROM backing | 45 | 0 |
| ROM bus and physical MMU, including R06 | 30,361 | 0 |
| Slot-7 firmware CPU/RTL | 126 | 0 |
| HDD IOMEM | 354 | 0 |

The directed R06 cases report 46 video mapping/C073 checks and 3 production board-service/RTL readback checks, all passing. Coverage includes all four display regions, MAIN/AUX0 selection, extended AUX1–AUX6 exclusion, C073 bit masking and bank-7 alias, read-inert behavior, RAMRD/RAMWR differences, video mapping priorities, reset preservation, raw reset/DMA rejection, and a CPU program run through `board_service_cpu_cycle` with actual RTL reads compared against the independent shadow.

The protected `images/harddrive/hdd_01.bin` SHA-256 was `430e096513740a82382082af8216dd3e67369a550e3d555200317b92ebb943b4` before and after the suite. The consolidated ROM fixture export hash was `742e9129a878e01e2e99ff4519d494e6e54ba2d261327e43b5d16e46698f9210`.

ROM export parity was rerun against `462ee478d11317584bc001d73898d3ea3f15a91e`. Both 131,072-byte exports are byte-identical and have SHA-256 `338e268b322b6bc0253587dbfde74401dc7db53ceeaaa1a45625163244a9e184`.

The clean production build `cmake -S cmake -B cmake/build && cmake --build cmake/build --clean-first --parallel 2` passed and linked `apple_cpld`. The consolidated regression also built and ran the Verilator `cpld_top` integration executable.

Evidence files: [consolidated regression](consolidated-regression.log), [CMake production build](cmake-build.log), [ROM export parity](rom-image-parity.log), and [Quartus input identity](quartus-input-identity.log).

## Existing EPM570 fit reuse

No new Quartus fit was run. The tracked `rtl_single/` and `quartus/maxii/` Git trees have the same object IDs at the fitted `8046d62` commit and R06 baseline `462ee47`; the R06 working tree is also clean for both directories. This establishes that the EPM570 synthesis inputs are byte-identical to the previously fitted revision. The existing [R01–R04 verification report](../rework-R01-R04/README.md) contains the Quartus Prime Lite 25.1std.0 EPM570T100C5 synthesis, fitting, and timing reports.

The reused fit reports 331/570 logic elements and 66/76 user pins. Its timing analysis has setup slack of −7.824 ns on SPI_CLK and −3.688 ns on PHI_0, and hold slack of −2.534 ns on PHI_0. Pin assignments are not board-validated. R05 remains for hardware qualification; R06 does not change RTL or timing paths.

## Scope

No ROM, firmware, HDD, or RTL behavior was changed. D01 remains nonblocking. This submission does not merge into `maxii-main`, close CPLD-HW-0007, or start CPLD-HW-0008 or CPLD-HW-0009.
