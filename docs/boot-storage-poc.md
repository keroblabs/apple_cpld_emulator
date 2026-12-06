# Synthesized IOMEM bootstrap ROM and single-SRAM boot

## Bootstrap ROM

The active `rtl_single/cpld_top.v` always instantiates the combinational
256-byte [`boot_direct_rom.v`](../rtl_single/boot_direct_rom.v). It drives
CPU reads at `$FF00–$FFFF` while `BOOT_ACTIVE` is set. The W65C02 firmware
requests IOMEM `$10` (`BOOT_DOWNLOAD`), checks its response, and copies the
approved page records into physical SRAM bank 7 through AUX6 and the language
card. After validating END, it restores MAIN and the language-card mapping,
copies a six-byte handoff routine to `$0800`, releases the overlay at `$C046`,
and jumps through the downloaded Apple reset vector. On any validation error
it keeps the overlay active. System reset re-enables the ROM. Writes beneath
the overlay still reach the selected physical SRAM.

## Single-SRAM Phase 1

Physical SRAM bank 7 (`$70000–$7FFFF`) stores the complete Apple ROM image and
the supported integrated slot ROM images. The existing `$C073`, language-card,
`RAMRD`/`RAMWR`, `ALTZP` and video-page logic remains the only CPU access path.
Logical AUX6 reaches bank 7 only while `BOOT_ACTIVE`; after `$C046`, AUX6 and
AUX7 alias AUX0. RTL owns ROM read selection, address translation and the
bank-7 write guard. The emulator models one physical SRAM and obeys the
sampled address, CE, shared strobes, CPU R/W and DATA pins.

## Production cold boot

The temporary Phase-1 preload has been removed. `memory_controller_init()`
now initializes every SRAM byte to the `0xA0` poison pattern. The host-side
`BOOT_DOWNLOAD` (`$10`) IOMEM service is registered in integrated and desktop
modes and streams the prepared Apple and XA slot images over the existing
mailbox. It never writes the SRAM model or fabricates mailbox state.

The 256-byte ROM is generated from the single authoritative
[`boot_download.asm`](../firmware/bootloader/boot_download.asm) source. The
controller-side `$10` service streams the six approved records from the
prepared firmware image through the existing SPI/IOMEM mailbox. It does not
translate destinations or write the modeled SRAM. The production W65C02
receiver performs all destination selection and SRAM writes through actual
CPU memory cycles.

The integrated cold-boot test starts from poisoned SRAM, verifies all 57,344
approved bank-7 image bytes against the controller image, checks the reserved
slot-3 range, and follows the downloaded Apple reset vector. It passes in both
integrated and desktop mode. Production boot, malformed stream and reset
recovery evidence is in the [CPLD-FW-0003 report](verification/CPLD-FW-0003/README.md).
Legacy ROM/MMU checks still use isolated fixtures that write through CPU-visible
switches, RTL cycles and modeled SRAM pins; production startup and boot
acceptance do not call them.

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
[`ramworks-memory-map.md`](ramworks-memory-map.md), the
[CPLD-FW-0003 verification report](verification/CPLD-FW-0003/README.md), and
the historical [CPLD-HW-0012](verification/CPLD-HW-0012/README.md) and
[CPLD-HW-0010](verification/CPLD-HW-0010/README.md) checkpoint reports.
