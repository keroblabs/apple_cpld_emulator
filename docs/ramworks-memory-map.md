# Single-SRAM memory map

## Physical interface

The active CPLD design has one physical 512 KiB SRAM. `MEM_ADDR_OUT[18:8]`
drives SRAM address pins A18..A8, and CPU A7..A0 connect directly. The emulator
forms the physical byte address only from those pins:

```c
mem_address = (MEM_ADDR_OUT << 8) | (cpu_address & 0xFF);
```

RTL owns Apple IIe translation, ROM selection, bank aliases, physical write
protection, slot IOSEL/IOSTB offsets, and shared `BUS_RD_N`/`BUS_WR_N` strobes.
The emulator does not repair addresses or infer memory selection. An
unselected address is a don't-care.

| Physical SRAM bank | Meaning |
| --- | --- |
| 0 (`$00000–$0FFFF`) | MAIN |
| 1 (`$10000–$1FFFF`) | AUX0 |
| 2–6 (`$20000–$6FFFF`) | AUX1–AUX5 |
| 7 (`$70000–$7FFFF`) | Apple ROM and integrated slot ROM storage; CPU AUX6 only during bootstrap |

## `$C073` and bootstrap ownership

`$C073` is write-only. A granted CPU write captures data bits 2:0; upper bits
are ignored. MAIN cycles always select physical bank 0. AUX selections are:

| `$C073[2:0]` | While `BOOT_ACTIVE` | After `$C046` |
| --- | --- | --- |
| 0–5 | Physical banks 1–6 | Physical banks 1–6 |
| 6 | Physical bank 7 | Physical bank 1 (AUX0 alias) |
| 7 | Physical bank 1 (AUX0 alias) | Physical bank 1 (AUX0 alias) |

The selector resets to logical bank 0. `RAMRD` controls AUX reads, `RAMWR`
controls AUX writes, and `ALTZP` selects zero page and stack. `80STORE`,
`PAGE2`, and `HIRES` retain their existing page-selection priority. The
language-card state independently selects RAM reads and writes and the D-page
bank. The existing translation applies before the physical bank selection.

Logical Apple ROM reads and integrated slot ROM reads use physical bank 7.
The synthesized 256-byte bootstrap ROM directly drives reads at `$FF00–$FFFF`
while bootstrap is active. A CPU write to `$C046` ends bootstrap; RTL masks
that handoff cycle. Bank 7 then remains read-only through the ordinary CPU
memory map. Before handoff, bank 7 can be written only through the existing
AUX6 and language-card paths. The RTL suppresses physical `BUS_WR_N` for
bank 7 on all other cycles.

The 256-byte W65C02 ROM in `rtl_single/boot_direct_rom.v` is generated from
`firmware/bootloader/boot_download.asm`. It requests IOMEM `$10`, validates the
response envelope and six approved page records, writes the image to bank 7
through normal AUX6/language-card CPU accesses, consumes END, restores the
normal mapping, and uses the six-byte SRAM handoff at `$0800` to release the
overlay and enter the downloaded reset vector. Validation failures leave the
overlay active.

## Independent video observer

The C video mirror still observes the original CPU bus and keeps its own
`$C073` state. It mirrors MAIN and AUX0 writes only, including the AUX0 alias.
Logical AUX6 is visible to the video observer as AUX0 after `$C046`; the
extended banks remain isolated from the video mirror. Physical selection and
translation remain exclusively in RTL.

## Emulator initialization and ROM download

`memory_controller_init()` initializes the SRAM model with a deterministic
`0xA0` poison pattern. It does not prepare or copy ROM data. `rom_firmware_init()`
assembles the assigned slot firmware and publishes a controller-side image;
the `$10` `BOOT_DOWNLOAD` IOMEM service streams its six approved records from
that image in integrated and desktop modes. The service never translates
destinations or accesses modeled SRAM. The W65C02 receiver and poisoned-SRAM
boot acceptance are complete; see [CPLD-FW-0003 verification](verification/CPLD-FW-0003/README.md).

Legacy ROM and MMU regressions use explicitly isolated test fixtures that
program bank 7 through CPU-visible soft switches, RTL cycles and the modeled
physical bus; they are not used by production startup or the ROM-download
acceptance tests. See [CPLD-HW-0012 checkpoint evidence](verification/CPLD-HW-0012/README.md)
and the historical [CPLD-HW-0010 verification](verification/CPLD-HW-0010/README.md).
