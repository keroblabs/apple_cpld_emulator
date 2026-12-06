# CPLD-HW-0013 — 256-byte Stage 1 service and MAIN relocation

**Status:** implementation and HW checkpoint verification complete; submitted
for owner review before proceeding to CPLD-FW-0004. No merge or ticket closure
is performed.

**Source branch:** `maxii-single-sram`

**Starting source revision:** `d781f45cc3501531318d8330f5fd39f5cf4a4b5c`

**Owner reset change:** `d759be6c55cd378ad7d6a8c1d4d06ad3bac55d62`

**Ticket branch:** `factory-m1-apple-cpld`

**Assignment prompt SHA-256:** `856868668714dfcd828ff3d01550b8342114784ee2be5f60cc2601dd968e418d`

**Date:** 2026-12-06

The exact source checkpoint commit and HW-0013 review status are in the
ticket's Commits table. This evidence is retained as the first committed
checkpoint before FW-0004 changes the active synthesised ROM.

## Implementation

`firmware/bootloader/boot_stage1.asm` is linked at `$0800` and pads the
generated image to exactly 256 bytes ending at `$08FF`. XA reports 237
code/data bytes and 19 padding bytes. The final six bytes are not a vector
table. The generator also checks linked code/data references, receive calls,
the video page, and the direct `JMP ($FFFC)` handoff. It emits
`firmware/bootloader/boot_stage1.hex` and
`emulator/onboard/boot_stage1_image.h` from that assembly source.

The relocated loader keeps the accepted downloader's validation and AUX6
mapping. It executes from MAIN SRAM while receiving the existing `$10`
BOOT_DOWNLOAD stream, then restores MMU state, performs `STZ $C046`, and jumps
directly through the downloaded Apple reset vector. It does not copy a ROM
trampoline into `$0800`.

The new host command is registered as `$11` BOOT_STAGE1 through the existing
IOMEM dispatcher in both integrated and desktop modes. A valid response is
ACK `$60`, status `$00`, big-endian length `$0100`, and exactly 256 bytes. An
unavailable or malformed image returns nonzero status and length zero. The
existing `$10` service and integrated-only HDD commands `$40`–`$42` are
unchanged. No mailbox registers or SPI protocol changes were made.

## Verification

| Command or scenario | Result |
| --- | --- |
| `python3 tools/generate_boot_poc.py --check` | PASS; existing direct ROM remains byte-identical and Stage 1 is 256 bytes at `$0800` with no vectors |
| `cmake -S cmake -B cmake/build && cmake --build cmake/build --parallel 4` | PASS; production `apple_cpld` target linked |
| `bash -n emulator/onboard/verification/run_tests.sh` | PASS |
| Targeted `ROM_BOOT_TEST_ONLY=1 bash emulator/onboard/verification/run_tests.sh` | PASS; Stage 1 and existing direct boot paths |
| `bash emulator/onboard/verification/run_tests.sh` | PASS; complete predecessor regression and existing single-stage boot |
| `git diff --check` | PASS |
| Starting-source full regression before implementation | PASS; complete baseline log is preserved |
| `bash tests/test_mailbox_cdc.sh` against current committed owner RTL | FAIL; stopped-clock reset assertion at `tests/mailbox_cdc_tb.v:47` |
| Same mailbox test against `d759be6^:rtl_single/spi_iface.v` | PASS; comparison build and run are preserved below |

The dedicated mailbox failure is the known reset-sensitivity regression from
the preserved owner commit `d759be6`. The changed RTL samples reset on SPI
clock edges instead of asynchronously asserting it, so stopped-SPI-clock
reset does not complete. The identical test passes with the parent version of
that file. No source workaround or reset edit was made in this checkpoint.
This is an explicit baseline limitation, not a Stage 1 test failure.

### Stage 1 results

- Stage 1 host and real SPI/IOMEM tests: **90 checks, 0 failures**.
- Generated artifact and C header parity: all **256** bytes match.
- Wire response: exactly **260** received bytes, including ACK and envelope;
  no trailing byte.
- Both integrated and desktop transfers pass. Repeated requests, error
  envelopes for missing/truncated images, reset during command/payload,
  delayed consumption, SPI queue backpressure, and duplicate opcode rejection
  pass.
- `$11` immediately followed by `$10` succeeds with ordinary readiness
  polling only. The boundary takes 59 controller service cycles and returns
  the first `$10` data byte without loss or duplication.
- The isolated test-only CPU bus fixture writes the generated Stage 1 page
  through actual SRAM pins, then executes it from `$0800`. It reaches Apple
  vector `$FA62` after 2,654,205 CPU cycles, consumes all 57,367 `$10` response
  bytes, writes nothing back into its own `$0800`–`$08FF` page, prints
  `1ST BOOT - WAIT`, and releases the overlay once. This fixture is permitted
  for the HW checkpoint and is not the final two-stage cold-boot acceptance.

### Preserved single-stage results

The existing 256-byte direct ROM remained active for this checkpoint. Its
integrated cold boot passes at 3,499,877 CPU cycles and its desktop cold boot
passes at 3,519,541 cycles. Both consume 57,367 response bytes and report
172,539 bank-7 writes. The full regression also passes the existing ROM
failure/reset cases, 47,081 ROM-bus/shared-core checks, the slot-7 firmware
suite (180 checks), and HDD IOMEM suite (354 checks), plus the listed physical
pin, MMU, desktop BASIC/card/Disk II and mutation coverage in the full log.

The source baseline regression passed before edits. Original media hashes are
unchanged:

- HDD image: `430e096513740a82382082af8216dd3e67369a550e3d555200317b92ebb943b4`
- Disk II image: `f5795b63863f8b20be3bd24267d63ff0d22d712043f293d5c8a64e5a4c5015c4`

## Evidence files

- [Complete final regression](logs/full-regression.log)
- [Stage 1 and direct-boot targeted run](logs/targeted-stage1-and-existing-boot.log)
- [Starting-source baseline regression](logs/baseline-regression.log)
- [Current owner RTL mailbox failure](logs/mailbox-cdc-current.log)
- [Parent RTL mailbox build](logs/mailbox-cdc-parent-build.log) and
  [passing run](logs/mailbox-cdc-parent-run.log)
- [CMake configure/build](logs/cmake-build.log),
  [generator check](logs/generation-check.log),
  [shell syntax](logs/shell-syntax.log), and
  [diff check](logs/diff-check.log)
- [Tool versions](logs/toolchain-versions.txt)
- [Firmware and media SHA-256](source-and-media.sha256)
- [Owner reset change](logs/owner-spi-reset-change.patch)

XA is `/usr/bin/xa` version 2.4.1. Verilator is 5.045 devel
(`v5.044-96-g30e6cd909`), CMake is 3.31.6, GCC/G++ are 15.2.1, and Python is
3.13.11. No Quartus fit or physical board test is claimed for this host-side
checkpoint.

The pre-existing owner files `docs/sdl_module_code_review_2026-03-14.md`,
`quartus/hardware/`, `quartus/maxii/cpld_top.pin`, and `rtl_uart/` were left
untouched and are not part of this checkpoint.

## FW-0004 integrated verification follow-up

After this HW-0013 checkpoint was committed, FW-0004 added the 64-byte
synthesized Stage 0 and completed the full two-stage production boot. The
integrated and desktop cold boots from poisoned SRAM consume exactly 57,627
mailbox bytes, write and verify all 256 Stage 1 bytes in MAIN, write and verify
all 57,344 ROM bytes in the approved physical bank-7 ranges, and reach the
downloaded Apple startup. Stage 0/Stage 1 faults and seven coordinated reset
points pass. The evidence, exact cycle counts, reset model correction, full
regression, and NOT TESTED Quartus attempt are in the
[CPLD-FW-0004 report](../CPLD-FW-0004/README.md).

The dedicated mailbox CDC test still fails the preserved owner reset change's
stopped-clock assertion; the parent RTL comparison passes. The Stage 0 work did
not modify the SPI reset synchronizer. The asynchronous 74LS259 clear model
change addresses the separate reset-state retention found during Stage 0 MAIN
SRAM recovery and is covered by the reset and MMU regressions.
