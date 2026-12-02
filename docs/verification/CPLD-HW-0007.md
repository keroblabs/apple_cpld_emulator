# CPLD-HW-0007 verification evidence

This report covers only CPLD-HW-0007 on `maxii-mmu-work`. The ticket source is pinned at `d109d284156241ee2c53185fbb190dfa5aa56402`; the implementation baseline is `920cb35c4d080f2f25a40b2643702f192ceccabd`.

## Implementation

- `rtl_single` exports one 11-bit physical address interface, `MEM_ADDR_OUT[18:8]`. CPU `A7..A0` are concatenated directly in C++; slot offsets, RAM banking, flash chip select and read/write qualification are RTL-owned.
- SRAM modeling covers 512 KiB: MAIN at physical bank 0 and seven AUX banks at banks 1–7. `$C073` captures CPU data bits 2:0 on a granted write, maps logical 7 to AUX0, resets to logical 0, and does not respond to reads, RESET or DMA-owned writes.
- The C video observer receives the physical address and mirrors MAIN plus AUX0. Extended AUX writes do not change displayed text/hires memory.
- `ROM_EN_N` is the emulator's sole flash select. Flash writes remain disabled. The 128 KiB exported image layout and XA firmware sources are unchanged.
- The active consolidated build, scripts, and current documentation no longer use `FULL_MMU_ADDR`. Historical split RTL and older ticket records remain preserved.

## Commands and results

| Command | Result |
| --- | --- |
| `bash emulator/onboard/verification/run_tests.sh` | PASS: ROM backing 45 checks; ROM bus 30,298 checks; slot-7 firmware 126 checks; IOMEM/HDD 354 checks; 0 failures. Full output: [`consolidated-regression.log`](CPLD-HW-0007/consolidated-regression.log). |
| `bash tests/test_remote_maxii_build.sh` | PASS: all 9 mock build groups. This verifies script behavior only; it is not Quartus evidence. Full output: [`maxii-mock.log`](CPLD-HW-0007/maxii-mock.log). |
| Verilator `--lint-only -Wall -Wno-UNUSEDPARAM --pins-inout-enables --top-module cpld_top -Irtl_single rtl_single/*.v` | PASS; Verilator 5.045 devel (`v5.044-96-g30e6cd909`). |
| Production model and CMake build | PASS; `apple_cpld` linked. Toolchain: GCC/G++ 15.2.1. CMake reports existing warnings in embedded XA sources; clean build log: [`cmake-build.log`](CPLD-HW-0007/cmake-build.log). |
| `bash -n scripts/build-maxii.sh scripts/remote-fit-maxii.sh tests/test_remote_maxii_build.sh emulator/onboard/verification/run_tests.sh` | PASS. |
| `bash scripts/build-maxii.sh epm570` | PASS: full remote Quartus flow for `EPM570T100C5`; evidence copied into [`maxii-fit-20261202/`](CPLD-HW-0007/maxii-fit-20261202/). |

Production build commands:

```bash
VERILATOR_ROOT=/home/marcio/Tools/verilator verilator --cc --build -j 2 -Wall -Wno-UNUSEDPARAM --pins-inout-enables -D_DEBUG_GPIO -DEXTERNAL_CPU -DVERILATOR_RUN -DEXTERNAL_MEMORY --top-module cpld_top --Mdir rtl_single/obj_dir -Irtl_single rtl_single/*.v
cmake -S cmake -B cmake/build
cmake --build cmake/build --clean-first --parallel 2
```

The added tests sweep all 256 `$C073` data values, verify MAIN/AUX isolation and reset/read/DMA behavior, reproduce the RamWorks candidate/complement scan, confirm seven distinct AUX banks without hardcoded candidate IDs, exercise video observation and Apple IIe bank/language-card priorities, and read/write physical `$7FFFF`. The scan discovered candidate IDs `00..06` for physical banks 1–7; the MAIN sentinel remained intact.

ROM export parity was checked by compiling the same deterministic slot fixture against baseline and current `rom_backing.c`, then byte-comparing both 131,072-byte outputs. `cmp` passed; both SHA-256 values are `742e9129a878e01e2e99ff4519d494e6e54ba2d261327e43b5d16e46698f9210`. The ROM-backing test runner also verified its separate complete image fixture (`338e268b322b6bc0253587dbfde74401dc7db53ceeaaa1a45625163244a9e184`).

The protected `images/harddrive/hdd_01.bin` SHA-256 was `430e096513740a82382082af8216dd3e67369a550e3d555200317b92ebb943b4` both before and after the integration suite. The existing HDD/firmware regressions passed using disposable media.

## EPM570 fit and timing

Quartus Prime Lite 25.1std.0 build 1129 completed on `devel-rtl` for `EPM570T100C5`. The fit used 334/570 logic elements (59%), 66/76 user pins (87%), and 0/1 UFM. The POF was generated with SHA-256 `08106d047b93f7240e7faf9f999060a378c6d43fcbfcaf0dec282159b6c04c5c`; it is retained only in the ignored local build output and is not programming authorization.

Fitter output retains `MEM_ADDR_OUT[18]` and `[17]` as output ports. Functional RTL tests exercise all AUX banks and the highest SRAM address. Flash A16 is physically tied low; ROM reads keep the translated physical bank field zero.

Quartus reports timing requirements not met: setup slack is −7.316 ns on `SPI_CLK`, −3.356 ns on `PHI_0`, and +67.017 ns on `CLK_14M`; hold slack is −2.532 ns on `PHI_0`, +1.698 ns on `CLK_14M`, and +1.901 ns on `SPI_CLK`. There are no exact package-pin assignments for 66/66 pins. No input/output delays are assigned to `MEM_ADDR_OUT` or `BUS_WR_N`, so the fit cannot verify SRAM address setup before write termination. These results are logic-fit evidence only; they do not establish PCB timing, pin compatibility, CDC safety, electrical operation, or hardware behavior.

The source implementation commit SHA and final review branch head are recorded in the submission message after publishing this evidence. This handoff stops at independent review; it does not merge to `maxii-main` or close the ticket.
