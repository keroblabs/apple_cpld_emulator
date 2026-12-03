# CPLD-HW-0008 verification and review handoff

- Manual implementation by Codex began on 2026-12-02 at approximately 23:17 GMT.
- Source branch `maxii-desktop-work` started at `361a11841b07bedc50cc2abac9a62bc363a92e54`. Both that remote branch and `maxii-main` pointed at the approved HW-0007 R06 baseline when work began.
- The verified implementation commit is `cb3ccad63359443cbe9fba8ac56f15409d8c442c`. The regression was repeated from that commit. All 23 synthesis input hashes match the commit's active RTL and Quartus project. [Source and pin identity](source-pin-identity.log)
- The ticket and both attachments were verified at `a63858573a6de1dba4c248a21acf7e7cc0ab5928` on `factory-m1-apple-cpld`. [Approved ticket](https://github.com/keroblabs/ai-workforce/blob/a63858573a6de1dba4c248a21acf7e7cc0ab5928/engineering-tickets/projects/apple_cpld_emulator/db/CPLD-HW-0008.md)

## M01–M08 results

`bash emulator/onboard/verification/run_tests.sh` recorded **77,945 PASS, 0 FAIL, and 0 skipped simulator checks** across the common, raw-pin, fixture, and CPU suites below. Disk II media was present and its CPU scenario ran. The test oracle used the documented address and soft-switch sequence, sampled both PHI_0 phases, and checked actual selects separately from returned bytes. [Consolidated regression](consolidated-regression.log)

| Group | Integrated PASS | Desktop PASS | Shared PASS | Coverage |
| --- | ---: | ---: | ---: | --- |
| M01/M02 | 16,517 | 16,517 | — | Stable startup strap, reset, all AUX banks and aliases, language card, RAMRD/RAMWR/ALTZP, 80STORE/PAGE2/HIRES, late C073 data capture, R06 independent video shadow, internal Apple ROM bytes and reset vectors, keyboard, cassette, speaker, annunciators, three buttons and four paddle SPI timers. |
| M03 | 736 | 736 | — | 512 raw cycles per mode cover every C000–C0FF byte in both directions. 224 fixture checks per mode cover every offset of all six generic slots and the dedicated A2VGA registers. Counter changes, zero-valued responses and `$FF` readbacks establish driver and side-effect behavior. |
| M04 | 14,356 | 14,356 | — | 14,336 raw IOSEL cycles plus eight mapping writes per mode cover all 1,792 Cnxx bytes, both directions, and all four INTCXROM/SLOTC3ROM combinations. Twelve fixture checks per mode cover separate ROM images, empty slot 2, and Apple C3/C6 overrides. |
| M05 | 40 | 69 | — | C800/CFFF without a latch, CFFF read/write release, override toggles, DMA-denied Cx switch writes and latch changes. Desktop adds 29 card-owned C800 checks from slots 4, 6 and 7, including CFFF's last byte, a valid zero byte, card release under internal override, and reserved slot-3 exclusion. |
| M06 | 95 | 112 | — | Forty denied raw cases and 32 denied fixture cases per mode. Integrated adds 23 mailbox checks for DMA-denied aliases, pending and reset behavior. Desktop adds 40 mailbox checks including all C0Fx directions, SPI selectors 0/1/5, and direct reads of the Verilated mailbox storage and pending state. |
| M07 CPU | 136 | 15 | — | Integrated reset/autostart, ProDOS load and interactive commands, slot-7 and relocated slot-4 diagnostics, read/write and fault recovery. Desktop BASIC, slot-4 diagnostic and Disk II boot ran in separate fresh model processes. |
| Legacy integrated coverage | 14,215 | — | — | 13,861 slot ROM, export layout, and 13-bit mailbox checks plus 354 IOMEM HDD, filesystem, queue and keyboard checks. |
| M08 backing | — | — | 45 | Raw 128 KiB backing size, format, bounds and export checks. Build, model, fit and STA results are reported separately below. |

The old integrated C0EC floppy assertion used the reclaimed C0EX_N output. The replacement verifies idle integrated slot-6 I/O and runs the former floppy path through desktop slot-6 selects. The legacy nibblization and checked-filesystem tests still pass. Earlier bench runs found that the raw reset retained C00x mapping and that one CPU test inherited prior fixture switches. The directed tests now establish their mapping through CPU-visible switches and the CPU boot cases each use a fresh model where required. The final log also contains the expected syntax and transport-timeout diagnostics from deliberate fault tests.

### CPU observations

- Integrated power-on boot entered `$C700`, loaded all 512 bytes of block 0, and reached the ProDOS system entry at `$2000`. The driver ran STATUS, READ, WRITE and readback on a disposable image, including write protection and transport failures. The operator test navigated the actual ProDOS selector into `BASIC.SYSTEM`. `CATALOG /HDD/BASIC` consumed all 19 typed characters, displayed a fresh `BASIC.SYSTEM` entry and returned to the prompt. Typed `PR#7` reentered `$C700`, delivered block 0 and `X=$70`, and transferred execution to `$0801`.
- With only the A2VGA observer and configuration stand-in installed, desktop reset reached the 40-column Apple BASIC prompt. The controller queued no IOMEM poll or mailbox frame during boot. Typed `PRINT 6*7` displayed `42` and a new prompt. Typed `PR#3` accessed internal Apple C3 and C800 firmware and set 80-column mode in both the raw `$C01F` status and the independent observer.
- In a separate desktop boot, `CALL -15360` executed the independent slot-4 ROM. The fixture recorded 14 IOSEL reads, six IOSTB reads, one DEVSEL read, and one DEVSEL write. The CPU returned to BASIC with `$6000=$A5` from the card register and `$6001=$5A` from the expansion program.
- The external Disk II model cold-booted from its card-local ROM at `$C600` and returned `X=$60` at `$0801`. It drove 16,689 IOSEL reads and 415 `$C0EC` track reads. All 256 bytes at `$0800–$08FF` matched the original first sector from the disposable `solo-flight.dsk` copy. [Consolidated regression](consolidated-regression.log)

### Build and image results

| Check | Result |
| --- | --- |
| Hardware-top lint and production Verilator model | PASS. Verilator 5.045 devel `v5.044-96-g30e6cd909`. [Lint](verilator-lint.log) · [Model build](verilator-production-build.log) |
| Clean production CMake build | PASS. CMake 3.31.6 and GCC/G++ 15.2.1 linked `apple_cpld`, with existing XA warnings. [Build](cmake-build.log) |
| Production startup and `-w` | PASS. Default integrated, `--desktop` and `--desktop --disk-ii` each ran the SDL offscreen executable with disposable media. All three 131,072-byte exports matched with SHA-256 `5fd973147f31456b8ca034398d71a915a4b4fe0fdbc9146c3833c8611ebb0562`. [Startup](production-smoke.log) |
| HW-0007 raw export parity | PASS. The approved and current fixture exports matched byte for byte at 131,072 bytes, SHA-256 `338e268b322b6bc0253587dbfde74401dc7db53ceeaaa1a45625163244a9e184`. The consolidated ROM bus fixture also retained SHA-256 `742e9129a878e01e2e99ff4519d494e6e54ba2d261327e43b5d16e46698f9210`. [Fixture parity](rom-image-parity.log) |
| Clock and build-driver regression | PASS. Verilator exercised the hardware `/14` clock startup and both half-periods. Nine mock MAX II driver checks passed. [Clock](clock-block.log) · [Driver](maxii-mock.log) |

Write tests used disposable media copies. The tracked HDD SHA-256 before and after testing was `430e096513740a82382082af8216dd3e67369a550e3d555200317b92ebb943b4`, and its Git status was clean. The ignored original Disk II image retained `f5795b63863f8b20be3bd24267d63ff0d22d712043f293d5c8a64e5a4c5015c4`. [Media hashes and source status](source-pin-identity.log)

```bash
bash emulator/onboard/verification/run_tests.sh
bash tests/test_clock_block.sh
bash -n scripts/build-maxii.sh scripts/remote-fit-maxii.sh tests/test_remote_maxii_build.sh emulator/onboard/verification/run_tests.sh
bash tests/test_remote_maxii_build.sh
export VERILATOR_ROOT="$HOME/Tools/verilator"
verilator --lint-only -Wall -Wno-UNUSEDPARAM --pins-inout-enables --top-module cpld_top -Irtl_single rtl_single/*.v
(cd rtl_single && verilator --cc --build -j 2 -Wall -Wno-UNUSEDPARAM --pins-inout-enables -D_DEBUG_GPIO -DEXTERNAL_CPU -DVERILATOR_RUN -DEXTERNAL_MEMORY --top-module cpld_top -I. ./*.v)
cmake -S cmake -B cmake/build
cmake --build cmake/build --clean-first --parallel 2
bash scripts/build-maxii.sh epm570
```

The offscreen startup check used `SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy` and a five-second runtime limit for each invocation. ROM fixture parity used `test_rom_backing.c` compiled separately against `git archive` of the approved baseline and against the updated source, followed by `cmp`.

## EPM570T100C5 fit and timing

Quartus Prime Lite 25.1std.0 build 1129 completed synthesis, fitting, POF generation and timing analysis on `devel-rtl`. The fitter used **341/570 logic elements, 63/76 user pins, 0 virtual pins and 0/1 UFM**. That is 10 more logic elements and three fewer pins than the accepted 331 LE, 66-pin HW-0007 fit, leaving 13 spare user pins. The raw pin report shows `MEM_ADDR_OUT[18]` on 29 and `[17]` on 30, the four active peripheral selects and `DATA_EN_N`. The simulator exercised both high bank bits through SRAM address `$7FFFF`. The old dedicated slot-6 and paddle pins are absent. [Compile](epm570-fit/compile.log) · [Fitter summary](epm570-fit/cpld_top.fit.summary) · [Pin report](epm570-fit/cpld_top.pin)

The nine reported clock checks contain **6 PASS and 3 FAIL** under the tracked nominal constraints. Values below are slack in nanoseconds. [Timing summary](epm570-fit/cpld_top.sta.summary) · [Full STA](epm570-fit/cpld_top.sta.rpt)

| Clock | Setup | Hold | Minimum pulse width |
| --- | ---: | ---: | ---: |
| SPI_CLK | **−7.588** | +1.678 | +3,999.734 |
| PHI_0 | **−4.374** | **−2.247** | +488.621 |
| CLK_14M | +67.004 | +1.693 | +34.654 |

Quartus auto-placed all 63 used pins. The project lacks board I/O delays and TimeQuest reports 32 unconstrained input ports and 37 unconstrained output ports. The POF SHA-256 is `c72077e9dc6ce53192b52569c2a4da4f7e1f3d963d53c8102910e82664d4bd95`. The programming image is retained in ignored build output. [Source hashes](epm570-fit/sources.sha256) · [Tool versions](epm570-fit/toolchain.txt)

## Remaining limitations and untested scenarios

- Board pin placement, electrical behavior, address setup and hold at the SRAM/flash and cards, reset/DMA transitions on hardware and SPI/CPU CDC still require physical qualification. The nominal timing failures remain open.
- The CPLD still drives physical `DATA` during CPU reads. The model checks logical select and drive-valid overlap. Physical bus-driver resolution, real cards on a shared bus, and multi-card contention remain untested. The legacy core I/O path still has DMA limitations beyond the qualified expansion cycles.
- External DMA mastering, INH/IRQ/NMI, hot switching of `MODE_SEL`, and standalone A2VGA hardware were outside this run. The video observer and 40/80 column transition were verified in the emulator. The existing D01 `PR#0` behavior was outside the acceptance cases.
- Disk II ran through boot-sector load. Full application execution, drive 2, and floppy writes were outside this run.

Independent review and owner acceptance are pending. [Ownership rules and emulator invocation](../../peripheral-ownership.md)

## 2026-12-03 memory-strobe follow-up

Codex investigated the owner-reported integrated boot failure on `maxii-desktop-work` from `c2eddecb0e61c9059eed9d1c9dc11130176a76c8` with the owner's working-tree patch. The verified correction is `aefa8c18489d3aaa830bb36a9aa47003cb41fb7e`.

The isolated production SDL build reproduced `IOMEM transport fault (service-cycle timeout)` within the 20-second run. The directed test with the same production patch captured `$80` from RTL at `$C0F3` and `$69` at `$C0F2`, with `DATA_EN_N=0` and both shared memory strobes high. The memory controller returned `$00` for both because it required the shared memory read strobe for IOU data. The same gate suppressed keyboard and other system IOU reads. The targeted replay reported 30 failures and ran the raw pin and fixture suites. That replay omitted the longer CPU suite invocations. [Production reproduction](memory-strobes/repro-production.log) · [Directed reproduction](memory-strobes/repro-directed.log)

The correction retains the three-argument memory API and uses the sampled CE with `BUS_RD_N` for SRAM and flash reads and `BUS_WR_N` for SRAM writes. CPU R/W and `DATA_EN_N` independently select IOU data. Conflicting logical drivers, simultaneous memory strobes, and a selected flash during a write now report the sampled pins and abort. This check is local to the onboard emulator model. Four separately injected conflicting pin combinations exercised the diagnostic. [Conflict probe](memory-strobes/conflict-probe.log)

- The consolidated suite passed **78,050 checks with zero failures and zero skipped cases**. This includes 50 additional raw memory cycles per mode for MAIN SRAM, system flash, language-card read/write selection, PHI_0, reset and DMA. The tests also compare sampled IOU bytes, board readback, and idle memory pins. Integrated cold ProDOS boot, HDD READ/WRITE, typed `CATALOG` and `PR#7` passed. Desktop BASIC, `PR#3`, slot-4 execution and the Disk II sector read passed. [Consolidated regression](memory-strobes/consolidated-regression.log)
- Both production build directories linked `apple_cpld` with the existing XA warnings. The fixed production app ran offscreen for the same 20-second integrated limit and for five seconds in each desktop configuration. The three 131,072-byte exports matched the reproduction export with SHA-256 `5fd973147f31456b8ca034398d71a915a4b4fe0fdbc9146c3833c8611ebb0562`. The original HDD and local Disk II hashes matched before and after disposable-media tests. [Production build](memory-strobes/cmake-build.log) · [Production runs and hashes](memory-strobes/production-smoke.log)
- Hardware-top Verilator lint passed. The RTL and Quartus trees are byte-identical to the 63-pin, 341-LE fitted revision, with all 23 fit-input hashes checked. The existing three constrained STA failures still apply. Board I/O delays, hardware contention, and CDC were outside this run. The physical `DATA` assignment and legacy core I/O reset/DMA limits remain hardware work. [RTL and fit identity](memory-strobes/rtl-identity.log)

The commands above apply to the correction. The reproduction built the captured owner patch in an archived source tree, then used `SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy timeout -k 2 20 stdbuf -oL -eL ./cmake/build/apple_cpld -w <temporary-export>` from that tree with an isolated HDD image. The directed reproduction used the current test call sites against that same production patch and invoked the raw-pin and board-readback tests. The fixed production run repeated the same integrated procedure and compared exports with both desktop configurations.
