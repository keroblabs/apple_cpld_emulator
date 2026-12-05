# Synthesized bootstrap ROM and single-SRAM Phase 1

## Bootstrap ROM

The active `rtl_single/cpld_top.v` always instantiates the combinational
256-byte [`boot_direct_rom.v`](../rtl_single/boot_direct_rom.v). It drives
CPU reads at `$FF00–$FFFF` while `BOOT_ACTIVE` is set. The diagnostic displays
`BOOT STORAGE OK`, waits for a real keyboard event, executes the six-byte
SRAM handoff and continues through the Apple reset vector. A CPU write to
`$C046` masks that transfer and ends bootstrap; system reset re-enables the
ROM. Writes beneath the overlay still reach the selected physical SRAM.

## Single-SRAM Phase 1

Physical SRAM bank 7 (`$70000–$7FFFF`) stores the complete Apple ROM image and
the supported integrated slot ROM images. The existing `$C073`, language-card,
`RAMRD`/`RAMWR`, `ALTZP` and video-page logic remains the only CPU access path.
Logical AUX6 reaches bank 7 only while `BOOT_ACTIVE`; after `$C046`, AUX6 and
AUX7 alias AUX0. RTL owns ROM read selection, address translation and the
bank-7 write guard. The emulator models one physical SRAM and obeys the
sampled address, CE, shared strobes, CPU R/W and DATA pins.

For this phase, `memory_controller_init()` performs one isolated preload from
the existing canonical firmware preparation into bank 7 before CPU execution.
The copy does not participate in runtime reads or writes. Phase 2 removes
this preload when the production IOMEM firmware-download service is added.
No production downloader or new programming aperture is included here.

## Build and verification

Regenerate or check the source ROM with:

```sh
python3 tools/generate_boot_poc.py --check
bash emulator/onboard/verification/run_tests.sh
```

There is no `BOOT_STORAGE_POC` build switch: the direct ROM is present in the
Verilator and Quartus active designs. The Quartus project lists
`boot_direct_rom.v` explicitly. Run the actual `EPM570T100C5` fit with:

```sh
bash scripts/build-maxii.sh epm570
```

The original 32-byte `boot_rom.v`, `block_storage.v`, and related legacy
images remain disconnected. The inactive `block_storage.v` source is kept
for possible future use; it is not a Phase 1 dependency. See
[`ramworks-memory-map.md`](ramworks-memory-map.md) and the
[CPLD-HW-0010 evidence report](verification/CPLD-HW-0010/README.md).
