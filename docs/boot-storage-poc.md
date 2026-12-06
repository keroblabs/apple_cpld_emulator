# Synthesized bootstrap ROM and single-SRAM bootstrap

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

## CPLD-HW-0012 checkpoint

The temporary Phase-1 preload has been removed. `memory_controller_init()`
now initializes every SRAM byte to the `0xA0` poison pattern. The host-side
`BOOT_DOWNLOAD` (`$10`) IOMEM service is registered in integrated and desktop
modes and streams the prepared Apple and XA slot images over the existing
mailbox. It never writes the SRAM model or fabricates mailbox state.

The active 256-byte ROM remains the historical keyboard-triggered diagnostic,
so it does not yet request the image. Normal cold boot from blank SRAM is not
expected at this checkpoint. CPLD-FW-0003 replaces the diagnostic with the
W65C02 receiver and completes production startup. Isolated verification
fixtures still populate bank 7 for legacy ROM/MMU checks, using real CPU-visible
switches and RTL/SRAM cycles; production startup and ROM-download acceptance do
not call those fixtures. The optional `BOOT_STORAGE_POC=1` regression is a
historical diagnostic check, not evidence of a production cold boot.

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
for possible future use; it is not a production bootstrap dependency. See
[`ramworks-memory-map.md`](ramworks-memory-map.md) and the
[CPLD-HW-0012 evidence report](verification/CPLD-HW-0012/README.md), plus the
historical [CPLD-HW-0010 report](verification/CPLD-HW-0010/README.md).
