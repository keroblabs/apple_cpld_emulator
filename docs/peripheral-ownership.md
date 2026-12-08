# Integrated and desktop peripheral ownership

Set `MODE_SEL` before reset and keep the board strap stable during operation. High selects integrated mode. Low selects desktop mode. Both configurations use the same single-SRAM map and controller-side firmware images. `memory_controller_init()` leaves SRAM at its deterministic poison pattern. The synthesized 64-byte Stage 0 requests `$11` `BOOT_STAGE1`; Stage 1 runs from MAIN SRAM and requests `$10` `BOOT_DOWNLOAD`. Both streams pass through the existing IOMEM/SPI mailbox, and the production W65C02 writes the received bytes through CPU memory cycles. The controller never writes SRAM directly. Cold boot from poisoned SRAM passes in both modes; see [CPLD-FW-0004 verification](verification/CPLD-FW-0004/README.md).

| Address | Integrated | Desktop |
| --- | --- | --- |
| `$C000–C08F`, `$0000–BFFF`, `$D000–FFFF` | Core Apple IIe IOU, memory and firmware | Core Apple IIe IOU, memory and firmware |
| `$C090–C0AF`, `$C0C0–C0EF` | Expansion I/O idle | Generic `DEVSEL_N` for slots 1, 2, 4, 5, and 6 |
| `$C0B0–C0BF` | Dedicated `C0BX_N` for A2VGA | Dedicated `C0BX_N` for A2VGA |
| `$C0F0–C0FF` | IOMEM mailbox | IOMEM mailbox during bootstrap; generic slot-7 `DEVSEL_N` after `$C046` |
| `$C100–C7FF` with Apple ROM mapped | Apple ROM reads from SRAM bank 7 | Apple ROM reads from SRAM bank 7 |
| `$C100–C2FF`, `$C400–C7FF` with card ROM mapped | Integrated slot ROM reads from SRAM bank 7 | Generic `IOSEL_N` |
| `$C300–C3FF` with card ROM mapped | Integrated slot-3 ROM reads from SRAM bank 7 | Reserved slot with no logical responder |
| `$C800–CFFF` with Apple ROM mapped | Apple ROM reads from SRAM bank 7 | Apple ROM reads from SRAM bank 7 |
| `$C800–CFFF` with card ROM mapped | Integrated slot ROM reads from SRAM bank 7 while a slot owns the window | Generic `IOSTB_N`, including cycles with no card owner |

The active expansion outputs are `DEVSEL_N`, `IOSEL_N`, `IOSTB_N`, and `C0BX_N`. `C0EX_N`, `C6XX_N`, and the external paddle-strobe output were reclaimed. `PDL_STROBE_n` is internal. `DATA_EN_N`, `RAM_EN_N`, `BUS_RD_N`, `BUS_WR_N`, and `MEM_ADDR_OUT[18:8]` remain package signals. There is no physical parallel-flash select or active flash device model. CPU `A7..A0` connect directly to the SRAM. The independent video observer receives the original CPU bus and observes `$C073` and `$C046` itself.

The physical CPU clock output is `PHI2_O = PHI_0 & DMA_N`. Internal `PH3` is a full-width copy delayed by one `CLK_14M` period and is not a package pin. With `RESET` released and `DMA_N` granted, read strobes and read-side external selects remain active through PH3; write strobes and write-side external selects remain confined to the undelayed high `PHI_0`/PHI2 phase. The CPU presents address and R/W before the rising edge and guarantees address hold only for the W65C02S-specified interval after the falling edge; PH3 does not guarantee that the old address persists through its full tail. Cards identify their slot from raw `A6..A4` on `DEVSEL_N` or `A10..A8` on `IOSEL_N`. `BUS_RD_N` and `BUS_WR_N` qualify onboard SRAM. SRAM chip enables can remain address-decoded outside the transfer phase. Board-level setup, hold, and select skew require measurement with the actual parts and layout.

## C800 ownership and Apple ROM

`INTCXROM` (`$C006/$C007`) maps Apple ROM over both Cx windows with priority over peripheral mapping. With `INTCXROM` off and `SLOTC3ROM` off (`$C00A`), a C3 access maps Apple ROM at C3 and makes C3 the current slot for C800. Both CPU directions select the mapping. The two ROM switches require a CPU-granted write. Internal mapping suppresses external Cx selects even on writes.

The CPLD retains the accepted HW-0007 rule that the last granted Cnxx access determines the slot index, even during an internal override. A later Cnxx access replaces it. `SLOTC3ROM` changes the C800 mapping immediately if the last slot was 3. CFFF uses the current mapping for the transfer; RTL captures the CFFF release intent while the CPU address is valid and retires the index after the PH3 read sample. Reset clears the index and a denied DMA cycle leaves it alone. The legacy C00x soft-switch latches can retain their values on a raw reset. Apple firmware and directed tests set them through the ordinary soft-switch addresses. The Cnxx/CFFF sequence follows the legacy rule shown in figure 8-1. [Inside the Apple //e, chapter 8](https://vintageapple.org/apple_ii/pdf/Inside_The_Apple_IIe_1985.pdf#page=293)

Desktop cards latch expansion ownership from their own `IOSEL_N` transaction. `IOSTB_N` qualifies the expansion access, and only a locally enabled card drives the read. Each card observes raw `$CFFF` for release after the transfer, including when Apple ROM owns CFFF, and observes reset for release. Software must use CFFF before selecting a new expansion owner. Generic selects cannot arbitrate simultaneous owners. A peripheral C3 access cannot create a card latch.

## Emulator startup

From the repository root, run `./cmake/build/apple_cpld` for integrated HDD, or `./cmake/build/apple_cpld --desktop` for Apple ROM BASIC with the A2VGA video observer. Add `--disk-ii` to `--desktop` to mount the existing slot-6 Disk II model with `images/discs/solo-flight.dsk`. The card supplies its local Disk II boot ROM and uses the generic selects. `-w IMAGEFILE` exports the same raw ROM image in either mode.

Desktop bootstrap startup clears transport state and services keyboard and system SPI. During bootstrap, CPU `$C0Fx` routes to onboard IOMEM and suppresses slot-7 `DEVSEL_N`; `$C046` releases the bus to the desktop slot-7 owner. After handoff, CPU `$C0Fx` cycles have no onboard mailbox effects. SPI selectors 0 and 1 return an inert `$FF` payload and leave both mailbox pending bits clear. Selector 5 retains the keyboard status bit. Integrated startup registers and polls the existing HDD transport. Integrated Disk II glue is deferred.

The emulator uses sampled SRAM CE and the shared memory strobes for physical memory. The IOU returns data when sampled `DATA_EN_N` is low and CPU R/W indicates a read. Both memory strobes stay high during an IOU read, including mailbox status and reply reads. The model reports conflicting logical sources with the sampled pin levels.

The model tracks logical driver validity for external cycles. Physical `DATA` is still driven by the CPLD on CPU reads. Pin placement, external electrical connection, arbitration, and CDC qualification remain hardware work. Keep external physical cards disconnected until the bus-drive work is complete.
