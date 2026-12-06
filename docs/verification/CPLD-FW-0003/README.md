# CPLD-FW-0003 — Production W65C02 IOMEM boot

**Status:** implementation and available verification complete; submitted for
review. No merge or ticket closure is performed.

**Source branch:** `maxii-single-sram`<br>
**Starting source revision:** `c326f4d6aecc60f869d1a39758b91632a9ed46bf` (HW-0012 host checkpoint)<br>
**Assignment prompt SHA-256:** `78a14358195ef13ca7fafce7cf9665b360b6a7fcced5eff868ed091cf4ddd811`<br>
**Date:** 2026-12-06

The final implementation revision and review status are recorded in the
Commits tables for [CPLD-FW-0003](https://github.com/keroblabs/ai-workforce/blob/factory-m1-apple-cpld/engineering-tickets/projects/apple_cpld_emulator/db/CPLD-FW-0003.md)
and [CPLD-HW-0012](https://github.com/keroblabs/ai-workforce/blob/factory-m1-apple-cpld/engineering-tickets/projects/apple_cpld_emulator/db/CPLD-HW-0012.md).

## Implementation

`firmware/bootloader/boot_download.asm` is the single production assembly
source. `python3 tools/generate_boot_poc.py` generates both
`firmware/bootloader/boot_production.hex` and
`rtl_single/boot_direct_rom.v`. The assembled image has **209 code/data bytes,
41 padding bytes, and six vector bytes** (256 bytes total). Reset is `$FF00`;
NMI and IRQ point to the safe boot-failed loop at `$FF3D`. The generated image
check passes byte-for-byte.

The generated RTL expresses the same 256-byte function as sixteen address
bit-plane lookup groups. This representation, together with Quartus
minimize-area register packing, permits the direct case ROM to fit the
EPM570. It does not use UFM or change the mailbox architecture.

The W65C02 initializes the Apple IIe soft switches, selects AUX6, and requests
`BOOT_DOWNLOAD` (`$10`) through `$C0F1`. It checks ACK `$60`, success status
`$00`, big-endian length `$E013`, each of the six exact record headers, and
the final END byte. It consumes bytes through `$C0F2` only when `$C0F3` reports
RX-ready. It writes all image bytes through normal AUX6/language-card CPU
accesses. On any error it remains in the synthesized ROM with the overlay
active. After valid END, it restores MAIN/LC state, copies the six-byte
`$0800` handoff routine, and enters the downloaded `$FFFC` vector through the
real `$C046` overlay release.

The controller-side service streams its prepared XA/Apple image over the
existing SPI/IOMEM mailbox. The service does not write SRAM or fabricate
mailbox state. Test fault injection is compiled only with
`IOMEM_CONTROLLER_TEST`; the cold-boot test uses the normal registered
controller service.

## Poisoned-SRAM cold boot

`emulator/onboard/verification/test_rom_bootloader.cpp` starts a real W65C02
core, the Verilated top-level RTL, the actual SPI/IOMEM controller, and the
physical SRAM model. It verifies `$A0` poison at the bank-7 reset-vector
locations before the CPU runs. There is no preloaded Apple ROM, manually
initialized reset vector, ROM responder fixture, or direct memory injection
in this acceptance path.

The CPU consumes **57,367** mailbox bytes: ACK, status, two length bytes, the
57,363-byte payload, and END. The controller payload consists of 57,344 image
bytes, 18 header bytes, and one END byte. The six verified physical bank-7
ranges are:

| Physical SRAM range | Image offset | Size |
| --- | ---: | ---: |
| `$71000–$71FFF` | `$01000` | 4 KiB |
| `$72000–$72FFF` | `$02000` | 4 KiB |
| `$74000–$77FFF` | `$04000` | 16 KiB |
| `$78000–$7BFFF` | `$08000` | 16 KiB |
| `$7C000–$7CFFF` | `$0C000` | 4 KiB |
| `$7D000–$7FFFF` | `$0D000` | 12 KiB |

All **57,344** downloaded bytes match the controller image. The reserved slot-3
range `$73000–$73FFF` remains poisoned. All bank-7 writes are confined to the
reserved bootstrap scratch page `$70000–$70FFF` and the six approved ranges;
the test observed 172,539 total pin-level bank-7 writes, including scratch
stack/zero-page traffic. The actual image ranges account for exactly 57,344
writes. No `$C046` write occurs until the full stream has passed validation.

| Mode | Cold-boot CPU cycles | Mailbox RX bytes | Image writes | Post-vector result |
| --- | ---: | ---: | ---: | --- |
| Integrated | 3,499,602 | 57,367 | 57,344 | Slot 7, HDD boot sector and ProDOS startup reached |
| Desktop | 3,519,538 | 57,367 | 57,344 | Applesoft BASIC prompt reached after 157,825 post-vector cycles |

The desktop cold boot also starts with all seven SPI queue slots occupied.
After 20,000 CPU cycles, the W65C02 is still waiting for the real IOMEM ACK
and has consumed no response byte. The queued transactions then complete and
the production boot continues. The integrated post-vector run reaches ProDOS
startup after 2,048,001 cycles.

### Failure and reset coverage

The actual CPU boot path was exercised with a wrong ACK, missing response,
error status, wrong length, unknown record command, invalid page count, early
END, and truncated payload. Every case leaves `$C046` unwritten and the
overlay enabled. The early-END fault is injected at payload offset 4,099; the
truncation case stops after payload offset 128.

Coordinated resets during command processing, response header, payload, and
immediately before handoff all restart the full transfer from retained SRAM
and reach the Apple reset vector. The full stream is consumed again after
each reset; partial image data never releases the overlay.

## Verification results

| Check | Result |
| --- | --- |
| `python3 tools/generate_boot_poc.py --check` | PASS; 209 code/data bytes, 256-byte generated image and RTL |
| Host ROM stream tests | PASS; 13 checks, 0 failures, 57,363 payload bytes |
| Real SPI/IOMEM/Verilated mailbox tests | PASS; 83 checks, 0 failures |
| Synthesized ROM register and ownership tests | PASS; 524 checks, 0 failures |
| Integrated poisoned-SRAM boot, faults and reset recovery | PASS; 99 checks, 0 failures |
| Desktop poisoned-SRAM boot with queue backpressure | PASS; 18 checks, 0 failures |
| Complete `bash emulator/onboard/verification/run_tests.sh` | PASS; full log below |
| Production CMake configure/build | PASS; production `apple_cpld` linked |
| `bash tests/test_remote_maxii_build.sh` | PASS; mock remote-driver path only |
| Shell syntax and `git diff --check` | PASS |
| Original HDD and Disk II images | Unchanged; hashes below |

The complete regression retained the existing ROM/MMU, physical DATA ownership,
video/AUX memory, slot-7 firmware, IOMEM HDD, keyboard, desktop peripheral,
card, and Disk II checks. It reported 47,081 shared ROM/bus/core checks,
16,547 integrated and 16,547 desktop core checks, 13,865 integrated legacy
ROM/mailbox checks, 180 slot-7 CPU/RTL checks, 354 HDD IOMEM checks, and
desktop BASIC/card/Disk II checks of 9/7/6. Desktop BASIC executes
`PRINT 6*7` and returns 42; typed `PR#3` accesses C3/C8 and enables 80-column
mode; typed `PR#0` returns to BASIC and preserves the active `$C307` output
vector. Existing negative and mutation tests continue to detect their
deliberately injected faults.

- HDD image: `430e096513740a82382082af8216dd3e67369a550e3d555200317b92ebb943b4`
- Disk II image: `f5795b63863f8b20be3bd24267d63ff0d22d712043f293d5c8a64e5a4c5015c4`

The standalone mailbox CDC script fails against the preserved uncommitted
owner edit in `rtl_single/spi_iface.v` at the stopped-clock reset assertion.
The same test passes against the committed file from the approved source
baseline. The owner edit is not part of the source changes or Quartus fit.
Logs: [dirty-worktree CDC run](logs/mailbox-cdc.log), [approved-baseline
build](logs/mailbox-cdc-approved-baseline-build.log), and
[approved-baseline run](logs/mailbox-cdc-approved-baseline-run.log).

## EPM570T100C5 fit and timing

An actual Quartus Prime Lite **25.1std.0 Build 1129** flow completed
analysis/map, minimize-area fitting, assembly/POF generation, and TimeQuest
analysis on **EPM570T100C5**. To exclude the preserved owner worktree edit,
the fit ran from a clean temporary copy of the candidate RTL with
`spi_iface.v` replaced only by the committed source version. All 27 source and
Quartus input hashes pass the retained manifest check.

| Resource | Measured result |
| --- | ---: |
| Logic elements | **548/570 (96%)**, 22 remaining |
| Owner-reported prior baseline | 468/570; current fit uses 80 additional LEs |
| User pins | **62/76 (82%)** |
| UFM | **0/1** |
| Fit / POF | PASS / generated; POF SHA-256 in `quartus/pof.sha256` |

Quartus assigned no exact package locations to 62/62 top-level pins. The
project has no board-approved pin map or input/output delay constraints.
TimeQuest reports 32 unconstrained input ports and 36 unconstrained output
ports (2,142 input-port paths and 550 output-port paths). The tracked SDC adds
no false paths or asynchronous clock groups; it retains the experimental
`CLK_14M`, derived `PHI_0`, and `SPI_CLK` constraints.

| Clock check | Slack |
| --- | ---: |
| Setup `SPI_CLK` | **−7.815 ns** |
| Setup `PHI_0` | **−5.223 ns** |
| Setup `CLK_14M` | +67.007 ns |
| Hold `PHI_0` | **−2.782 ns** |
| Hold `SPI_CLK` | +1.374 ns |
| Hold `CLK_14M` | +1.661 ns |

The worst reported SPI setup path is the IOMEM output register
`iomem_instance|reg_out_r[0]` to `spi_iface|tx_shifter_r[0]`. The worst hold
path is from SPI-domain paddle state `reg_paddle_3_int[2]` to
`paddle_value_3[2]` in the PHI_0 domain. These paths remain visible in the
retained STA report. Timing requirements are **not met**, and the unconstrained
board interfaces prevent timing signoff. The fit is logic feasibility
evidence only; physical pinout, PCB timing, CDC margin, and board operation
remain unverified.

Quartus artifacts are under [`quartus/`](quartus/): final map, fit, pin,
assembler and STA reports; individual logs; QSF/SDC; tool versions; input
hashes; and a POF digest. The POF itself is not included as a programming
artifact.

## Reproducible logs

- [Full onboard regression](logs/full-regression-final.log)
- [Dedicated cold-boot/fault/reset run](logs/rom-final-targeted.log)
- [Production CMake configure](logs/cmake-configure-final.log) and
  [build](logs/cmake-build-final.log)
- [Quartus remote flow](logs/quartus-final-clean-baseline.log)
- [MAX II remote-driver mock](logs/remote-build-mock.log)
- [Generated ROM check](logs/rom-generation.log)
- [Targeted desktop PR#0/PR#3 run](logs/pr0-desktop-check.log)
- [Toolchain versions](toolchain-versions.txt)
- [Source and firmware digests](source-and-firmware.sha256)

## Review boundary

Both CPLD-HW-0012 and CPLD-FW-0003 are submitted as `REVIEW`. The owner
controls acceptance, merge and closure. No physical board or external
hardware was tested; the negative STA slack and unconstrained board I/O are
explicit review items.
