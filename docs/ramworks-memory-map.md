# CPLD-HW-0007 memory interface and AUX bank map

## Physical address interface

The active consolidated design exports exactly eleven translated address bits as `MEM_ADDR_OUT[18:8]`. CPU address bits `A7..A0` connect directly to both memories. The emulator reconstructs the physical byte address only as:

```c
mem_address = (MEM_ADDR_OUT << 8) | (cpu_address & 0xFF);
```

RTL performs Apple IIe RAM translation, slot IOSEL/IOSTB offset selection and CFFF expansion ownership. The emulator does not mask invalid addresses or repair slot offsets. When no memory is selected, the address pins are don't-care; the RTL does not force them to zero.

The physical wiring is:

| Device pins | Source |
| --- | --- |
| SRAM `A18..A8` | CPLD `MEM_ADDR_OUT[18:8]` |
| SRAM `A7..A0` | CPU address `A7..A0` directly |
| Flash `A15..A8` | CPLD `MEM_ADDR_OUT[15:8]` |
| Flash `A7..A0` | CPU address `A7..A0` directly |
| Flash `A16` | Tied low on the board; no CPLD bank output reaches it |

Apple ROM remains at its CPU-relative physical offsets. In integrated mode, slot IOSEL uses `slot * 0x1000 + A7..A0` and IOSTB uses `slot * 0x1000 + A11..A0`. During flash reads, translation holds `MEM_ADDR_OUT[18:16]` low, so the reserved upper 64 KiB of the exported 128 KiB image is inaccessible. `ROM_EN_N` is the flash chip enable and `BUS_RD_N` is its shared read strobe. Desktop `IOSEL_N`, `IOSTB_N`, and `DEVSEL_N` select external cards using raw CPU address lines. [Peripheral ownership](peripheral-ownership.md)

## 512 KiB SRAM and `$C073`

SRAM contains eight physical 64 KiB banks:

| Physical bank | Meaning |
| --- | --- |
| 0 | MAIN |
| 1 | AUX logical bank 0 / standard AUX0 |
| 2–7 | AUX logical banks 1–6 |

`$C073` is write only. A granted CPU write captures data bits 2:0; bits 7:3 are ignored. Logical AUX values 0–6 select physical banks 1–7, and logical value 7 mirrors AUX0 at physical bank 1. MAIN cycles always use physical bank 0, regardless of `$C073`. Every AUX alias follows those same low three bits. Reads do not change the selector.

The selector is reset to logical bank 0. This intentionally differs from a RamWorks card's warm-reset retention behavior; reset-to-zero is the approved working policy for this CPLD. RTL accepts a selector update only with RESET deasserted, DMA granted and the CPU in a write phase.

Existing Apple IIe selection remains in force. `RAMRD` controls AUX reads, `RAMWR` controls AUX writes, `ALTZP` controls zero page and stack selection, and `80STORE`/`PAGE2`/`HIRES` retain their lores/hires priority. The language-card `A12` choice remains independent and is applied below the three physical bank bits. The selected extended bank is used only when the Apple IIe translation chooses AUX.

## RamWorks-style detection and paddle strobe

Applied Engineering's [RamWorks III and RamWorks basic User's Manual v1.41](https://mirrors.apple2.org.za/Apple%20II%20Documentation%20Project/Interface%20Cards/Apple%20IIe/AE%20RamWorks/Manuals/AE%20RamWorks%20III%20and%20RamWorks%20basic%20-%20User's%20Manual%20v1.41.pdf), chapter 7, describes the write-only bank register at `$C073`. Its memory-discovery routine writes candidate bank identifiers and their complements, then reads them back to discard aliases. The consolidated regression reproduces that pattern across candidates `$00..$7F`; it derives the seven unique AUX banks from readback instead of embedding expected candidate IDs. A MAIN zero-page sentinel verifies that the scan leaves MAIN untouched.

The manual also states that writing the bank register triggers the paddle strobe and recommends waiting at least 3 ms before reading paddles. Qualified writes to `$C073` and accesses to `$C070` assert the internal active-low paddle strobe. Read paddle status at `$C064–$C067`.

## Video observation

The C video mirror observes the original CPU bus and maintains its own soft switches and `$C073` selector. It shadows MAIN and AUX0 writes, including the logical AUX0 alias, in both modes. The CPLD handles physical SRAM translation independently.
