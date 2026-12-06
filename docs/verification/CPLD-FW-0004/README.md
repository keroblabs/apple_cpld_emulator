# CPLD-FW-0004 — 64-byte synthesised Stage 0 bootstrap

**Status:** implementation and host verification complete; submitted for owner
review. The Quartus fit is **NOT TESTED** because the configured remote host
could not be reached from this environment.

**Source branch:** `maxii-single-sram`

**FW-0004 starting source checkpoint:**
`68be2ee72afde0244f3f7aee7fbf4dd3c0fffa6e` (HW-0013)

**Owner SPI reset change preserved:**
`d759be6c55cd378ad7d6a8c1d4d06ad3bac55d62`

**Assignment prompt SHA-256:**
`856868668714dfcd828ff3d01550b8342114784ee2be5f60cc2601dd968e418d`

**Date:** 2026-12-06

The exact FW implementation commit and final source SHA are in the FW-0004
Commits table and the sequential ticket update. No merge, acceptance, or ticket
closure is performed here.

## Implementation

The active synthesized bootstrap is now a 64-byte ROM at `$FFC0–$FFFF`.
[`boot_stage0.asm`](../../../firmware/bootloader/boot_stage0.asm) assembles to
58 code/failure-loop bytes plus the six NMI, reset, and IRQ vector bytes. Its
reset vector points to `$FFC0`, with NMI and IRQ/BRK routed to the safe loop at
`$FFF8`. The generator emits the byte image and six-bit address ROM and checks
the image size, code placement, and vector values.

Stage 0 requests `$11` `BOOT_STAGE1`, validates ACK `$60`, status `$00`, and
length `$0100`, receives exactly 256 bytes, writes each byte through CPU SRAM
cycles into MAIN `$0800–$08FF`, and jumps to `$0800` only after the complete
transfer. It prints no message and performs no host-side memory or CPU setup.
Invalid or absent response data leaves the synthesized overlay enabled and
does not execute the partial page.

[`boot_stage1.asm`](../../../firmware/bootloader/boot_stage1.asm) assembles to
237 code/data bytes and 19 padding bytes. Its exact 256-byte generated image is
served from the existing controller over the real SPI/IOMEM mailbox; it has
no interrupt vector table. Stage 1 prints `1ST BOOT - WAIT`, requests the
existing `$10` `BOOT_DOWNLOAD` stream, and continues executing from MAIN while
the actual CPU writes ROM bytes to physical bank 7 through AUX6 and the
language card. It restores the MMU, releases the overlay once through `$C046`
after successful validation, and jumps directly through the downloaded reset
vector.

The previous single-stage direct ROM is retired from the active Quartus and
Verilator source sets. Its assembly, hex image, and Verilog remain reproducible
under `firmware/bootloader/legacy/` and `rtl_single/legacy/` with
`--legacy-direct`.

The coordinated reset tests exposed a related RTL model issue: `TTL_ls259.v`
only cleared its switch latches on a write-enable edge, although the physical
74LS259 clear is asynchronous. Stage 1 leaves RAMWR on AUX6; without the
asynchronous clear, a later Stage 0 could load its page into AUX0. The RTL model
now responds directly to active-low clear, and the existing C073 reset test
reselects RAMRD AUX before checking the reset bank. The 74LS259 change matches
its reset pin behavior; it does not change pins or MMU mapping.

## Verification results

| Command or scenario | Result |
| --- | --- |
| `python3 tools/generate_boot_poc.py --check` | PASS; Stage 0 is 64 bytes (58 code plus six vectors), Stage 1 is 256 bytes (237 used, 19 padded), no Stage 1 vectors |
| `python3 tools/generate_boot_poc.py --legacy-direct --check` | PASS; archived direct ROM is byte-reproducible |
| `python3 tools/generate_boot_poc.py --legacy --check` | PASS; original 32-byte/256-byte storage POC remains reproducible |
| Verilator build from the active Quartus QSF file list | PASS; 21 modules, no lint errors |
| Production CMake configure/build | PASS; `apple_cpld` built |
| `ROM_BOOT_TEST_ONLY=1 bash emulator/onboard/verification/run_tests.sh` | PASS; both production cold-boot modes, faults and reset recovery |
| `bash emulator/onboard/verification/run_tests.sh` | PASS (exit 0); complete available system regression and mutation suite |
| `bash tests/test_remote_maxii_build.sh` | PASS; mock build-path, source-filter, artifact, and failure checks; no Quartus compile |
| `bash tests/test_mailbox_cdc.sh` on current source | FAIL; known stopped-SPI-clock reset assertion at `tests/mailbox_cdc_tb.v:47` |
| `bash scripts/build-maxii.sh epm570` | NOT TESTED; SSH rejected `/etc/ssh/ssh_config.d/20-systemd-ssh-proxy.conf` for bad owner/permissions; direct user-config retry could not resolve `devel-rtl` |
| Physical board timing/operation | NOT TESTED |

The current mailbox CDC failure is the known limitation from preserved owner
commit `d759be6`: reset sampled only on SPI clock edges does not complete while
SPI clock is stopped. The same test passed against the parent `spi_iface.v`
comparison preserved in the HW-0013 evidence. The owner reset change was not
reverted, masked, or compensated for in emulator code. Owner review should
decide the SPI reset assertion/release correction that satisfies the stopped
clock reset contract.

No EPM570 fit, LE count, Stage 0 resource use, timing result, or resource saving
is claimed. The owner and previous developer reference fits remain 557/570 and
548/570 LEs respectively, with a 468/570 pre-production baseline; they are not
measurements of this source. The optimisation objective cannot be quantified
until an actual fit runs on the exact final source.

## Two-stage production cold boot

The acceptance run starts the real CPU at the synthesized reset vector with
MAIN `$0800–$08FF` and physical ROM bank 7 poisoned. The integrated and desktop
paths use the production controller, W65C02, Verilated RTL, SPI/IOMEM mailbox,
and physical SRAM bus. There is no production PC preload or SRAM injection.

| Measurement | Integrated | Desktop |
| --- | ---: | ---: |
| Requests | `$11`, then `$10` | `$11`, then `$10` |
| Mailbox bytes received | 57,627 | 57,627 |
| Stage 1 response | 260 bytes including ACK/envelope | 260 bytes including ACK/envelope |
| ROM response | 57,367 bytes including ACK/envelope | 57,367 bytes including ACK/envelope |
| Stage 1 CPU writes into MAIN | 256 | 256 |
| Stage 1 MAIN instruction/data reads during ROM transfer | 2,559,824 | 2,559,824 |
| Cold boot to downloaded Apple vector | 3,515,951 CPU cycles | 3,535,671 CPU cycles |
| Post-vector startup | ProDOS reached in 2,076,673 cycles | Applesoft BASIC prompt reached in 157,825 cycles |

All 256 Stage 1 bytes in the `$11` response and physical MAIN page match the
generated XA image. The CPU enters `$0800` only after the final write. Stage 1
does not overwrite itself during `$10`. Pin-level writes cover exactly 57,344
ROM data bytes in the six approved ranges; every destination byte matches the
controller image, and the reserved slot-3 area remains poisoned. The overlay
is released once after complete END validation, and the downloaded reset
vector is executed.

The integrated run delays the first Stage 1 response by 256 IOMEM service
cycles. Desktop starts with all seven SPI queue slots occupied; queued work is
reaped before Stage 0 resumes. Both modes then complete the full cold boot.

## Fault and reset behavior

Stage 0 failure tests start from the real synthesized reset vector. Wrong ACK,
missing response, nonzero status, wrong high or low length, and an image
truncated after 32 payload bytes all pass. The CPU consumes respectively 1,
1, 2, 3, 4, and 36 mailbox bytes; it makes no Stage 1 fetch, never writes
`$C046`, and keeps the synthesized reset vector active. The truncated case
writes only the 32-byte prefix into MAIN and never executes it.

The existing Stage 1 `$10` failure suite also passes against the actual CPU:
missing response (261 total bytes), error status (262), wrong length (264),
unknown record (265), invalid page count (267), early END (4,364), and
truncation (392). Each leaves the overlay active and the downloaded Apple
reset vector invalid.

Seven coordinated reset points pass: before the Stage 1 request, during its
response header, during its payload, after all 256 bytes before execution,
during Stage 1 execution, during the Apple ROM stream, and immediately before
overlay release. Every recovery consumes fresh Stage 1 and ROM streams (57,627
mailbox bytes total), writes `$C046` once only after validation, and reaches the
downloaded Apple vector. Reset recovery totals 63 checks with zero failures.

## Full regression and media integrity

The full run includes 47,081 ROM-bus/shared-core checks, the Stage 1 host and
real SPI suite (90 checks), synthesized ROM boundary tests (144 checks),
integrated/desktop MMU and pin checks, DATA ownership/contention, slot-7
firmware (180 checks), HDD IOMEM (354 checks), BASIC, external slot-card,
Disk II, and the existing mutation tests. The run exits 0. Expected negative
mutation fixtures print their deliberate failure signatures and are detected
by their parent checks.

The original HDD SHA-256 remains
`430e096513740a82382082af8216dd3e67369a550e3d555200317b92ebb943b4`; the
original Disk II image remains
`f5795b63863f8b20be3bd24267d63ff0d22d712043f293d5c8a64e5a4c5015c4`.

## Evidence files

- [Two-stage production boot, fault, and reset log](logs/two-stage-production-boot.log)
- [Complete full regression log](logs/full-regression.log)
- [Current mailbox CDC failure](logs/mailbox-cdc-current.log)
- [Generation check](logs/generation-check.log) and
  [archived direct-ROM check](logs/legacy-direct-generation-check.log) and
  [archived storage POC check](logs/legacy-poc-generation-check.log)
- [Verilator and CMake build](logs/verilator-cmake-build.log)
- [Remote build mock tests](logs/remote-fit-mock.log)
- [Attempted Quartus build](logs/quartus-build-attempt.log)
- [Commands and overall status](logs/commands-and-status.txt)
- [Tool versions](logs/toolchain-versions.txt)
- [Firmware and media hashes](source-and-media.sha256)

XA is 2.4.1, Verilator is 5.045 devel (`v5.044-96-g30e6cd909`), CMake is
3.31.6, GCC is 15.2.1, and Python is 3.13.11.
