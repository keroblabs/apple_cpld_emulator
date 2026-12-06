# Two-stage IOMEM bootstrap and single-SRAM boot

## Bootstrap sequence

The active `rtl_single/cpld_top.v` instantiates the generated 64-byte
[`boot_stage0_rom.v`](../rtl_single/boot_stage0_rom.v) at `$FFC0–$FFFF` while
`BOOT_ACTIVE` is set. Its reset vector enters Stage 0 at `$FFC0`. Stage 0
requests IOMEM `$11` (`BOOT_STAGE1`), checks the ACK, status and exact length,
writes all 256 received bytes to MAIN SRAM `$0800–$08FF`, and jumps to Stage 1.
A failed or incomplete response leaves the overlay enabled and never executes
the partial SRAM image.

Stage 1 source is [`boot_stage1.asm`](../firmware/bootloader/boot_stage1.asm).
It initializes video and prints `1ST BOOT - WAIT`, then requests IOMEM `$10`
(`BOOT_DOWNLOAD`). It validates the existing ROM stream, writes the approved
page records into physical SRAM bank 7 through AUX6 and the language card,
restores MAIN and the language-card mapping, and jumps through the downloaded
Apple reset vector after releasing the overlay once through `$C046`. On any
validation error it leaves the overlay active. System reset re-enables Stage 0.
Writes beneath the overlay still reach the selected physical SRAM.

## Single-SRAM Phase 1

Physical SRAM bank 7 (`$70000–$7FFFF`) stores the complete Apple ROM image and
the supported integrated slot ROM images. The existing `$C073`, language-card,
`RAMRD`/`RAMWR`, `ALTZP` and video-page logic remains the only CPU access path.
Logical AUX6 reaches bank 7 only while `BOOT_ACTIVE`; after `$C046`, AUX6 and
AUX7 alias AUX0. RTL owns ROM read selection, address translation and the
bank-7 write guard. The emulator models one physical SRAM and obeys the
sampled address, CE, shared strobes, CPU R/W and DATA pins.

## Controller services and generated images

[`boot_stage0.asm`](../firmware/bootloader/boot_stage0.asm) generates the
64-byte ROM image at `$FFC0–$FFFF`, including NMI, reset and IRQ vectors.
[`boot_stage1.asm`](../firmware/bootloader/boot_stage1.asm) generates the
controller-side 256-byte image at `$0800–$08FF`, with no vector table. The
[`generate_boot_poc.py`](../tools/generate_boot_poc.py) command emits both
byte-oriented hex images, the Stage 0 Verilog ROM, and the Stage 1 C image used
by the controller.

The `$11` service emits the fixed Stage 1 image and `$10` streams the six
approved ROM records from the prepared firmware image. Neither service writes
the modeled SRAM. The production W65C02 receives both responses and performs
all physical writes through actual CPU memory cycles.

## Production cold boot

The cold-boot test starts from poisoned SRAM, verifies all 256 Stage 1 MAIN
bytes and all 57,344 approved bank-7 bytes against their controller images,
checks the reserved slot-3 range, and follows the downloaded Apple reset
vector. It passes in integrated and desktop mode. Detailed production, fault
and reset evidence is in the
[CPLD-FW-0004 report](verification/CPLD-FW-0004/README.md). The prior direct-ROM
implementation remains in the
[CPLD-FW-0003 report](verification/CPLD-FW-0003/README.md).

Legacy ROM/MMU checks still use isolated fixtures that write through CPU-visible
switches, RTL cycles and modeled SRAM pins; production startup and boot
acceptance do not call them.

## Build and verification

Regenerate or check the active images with:

```sh
python3 tools/generate_boot_poc.py
python3 tools/generate_boot_poc.py --check
bash emulator/onboard/verification/run_tests.sh
```

The active design contains only the 64-byte Stage 0 ROM. The Quartus project
lists `boot_stage0_rom.v`; the retired 256-byte direct ROM is kept outside the
active source set. Run the actual `EPM570T100C5` fit with:

```sh
bash scripts/build-maxii.sh epm570
```

The original 32-byte Stage 0 and storage proof-of-concept images remain
disconnected and are reproducible with `--legacy`. The archived direct ROM can
be checked with `--legacy-direct`. See
[`ramworks-memory-map.md`](ramworks-memory-map.md), the
[CPLD-FW-0004 verification report](verification/CPLD-FW-0004/README.md), and
the historical [CPLD-HW-0012](verification/CPLD-HW-0012/README.md) and
[CPLD-HW-0010](verification/CPLD-HW-0010/README.md) reports.
