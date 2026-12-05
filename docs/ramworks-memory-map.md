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

The diagnostic ROM remains in `rtl_single/boot_direct_rom.v`: it displays
`BOOT STORAGE OK`, waits for a real keyboard event, writes its six-byte SRAM
handoff and continues through the Apple reset vector.

## Independent video observer

The C video mirror still observes the original CPU bus and keeps its own
`$C073` state. It mirrors MAIN and AUX0 writes only, including the AUX0 alias.
Logical AUX6 is visible to the video observer as AUX0 after `$C046`; the
extended banks remain isolated from the video mirror. Physical selection and
translation remain exclusively in RTL.

## Phase 1 emulator initialization

For this phase, `memory_controller_init()` performs one temporary copy of the
canonical prepared firmware image into physical bank 7 before CPU execution.
Subsequent emulator bus cycles use only the sampled CE, address, read/write
strobes, CPU R/W and DATA ownership. No runtime access is redirected to a ROM
backing store. Phase 2 removes this preload when the production IOMEM loader
provides the board image. See [CPLD-HW-0010 verification](verification/CPLD-HW-0010/README.md).
