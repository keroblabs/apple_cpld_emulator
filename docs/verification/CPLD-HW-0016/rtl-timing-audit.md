# CPLD-HW-0016 RTL timing audit

This audit applies to the active single-chip `rtl_single` project selected by
`quartus/maxii/cpld_top.qsf`. PHI2 is the undelayed internal `PHI_0` phase and
its DMA-qualified package output `PHI2_O`. PH3 is an internal full-width copy
delayed by one `CLK_14M` rising edge. Read-side ownership uses PH3 where
needed; write-side effects remain bounded by PHI2.

## Clock and bus paths

| RTL path | Phase or sampling point | Decision and reason | Evidence |
| --- | --- | --- | --- |
| `clock_block.v` | `PH3 <= PHI_0` on every `posedge CLK_14M` | Keep the /14 divider free running through reset and DMA. Initialize divider, PHI_0 and PH3 low. Sampling the old PHI_0 register delays both edges by exactly one master period and needs no package pin. | Clock test checks 140 master rising edges and both intervening falling edges; [clock VCD](traces/clock-phases.vcd). |
| `cpld_top.v` CPU clock | `PHI2_O = PHI_0 & DMA_N` | Keep the established physical CPU grant and internal free-running phase. PH3 is not DMA-qualified; all read/write access and DATA gates apply RESET and DMA_N. | Raw reset/DMA pin matrix and full regression. |
| `cpld_top.v` actual DATA driver | `CPU_RW & RESET & DMA_N & PH3 & ~DATA_EN_N` | Apply PH3 only to the real tri-state gate. Preserve `DATA_EN_N` as a logical-source indication; `DATA__en` is the physical driver observation. The same gate covers synthesized Stage 0 ROM reads. | Directed Stage 0 and IOU pin checks, physical DATA conflict matrix, and CPLD-OE / Stage-0 mutations. |
| `cpld_top.v` C046 handoff | Address-derived write intent, committed on `negedge PHI_0` | Keep the existing write-cycle handoff. C046 is a CPU write, so PH3 must not lengthen the exit or assert memory WE. Once `boot_active` clears, the address no longer selects the overlay. | Stage 0 register and production boot tests in the full regression. |
| `mmu_addr.v` SRAM reads and writes | `BUS_RD_N` uses PH3; `BUS_WR_N` uses PHI_0 | Separate the read and write apertures. Keep RAM CE and physical address continuously decoded; guard read and write strobes with RESET, DMA, direction and existing map/protection. PH3 never extends WE. | Directed SRAM edge/tail assertions; separate read-enable and late-WE mutations; bank 7 checks. |
| `mmu_addr.v` external IOSEL/IOSTB access | Read: PH3; write: PHI_0 | Extend only read selects for external cards. Writes stay in PHI2. Address remains live, so a CPU may change its next address/RW after its specified hold; PH3 does not promise old-address validity for its full width. | Integrated/desktop raw DEVSEL, C0BX, IOSEL and IOSTB matrix; slot and CFFF tests. |
| `mmu_addr.v` C073 bank data | `negedge PHI_0` | Keep the existing write-edge capture. CPU DATA is a write payload and has had the full PHI2 high interval to settle; the upcoming EM-0001 publication at +T precedes this edge. Do not defer bank-data sampling into PH3. | Directed C073 / AUX-bank tests, seven-bank scan and bank 7 protection. |
| `mmu_addr.v` physical bank 7 guard | Combinational final WE qualification | Keep ROM-bank protection in the physical write-strobe equation. A mistaken address translation cannot write bank 7 after boot. | Existing bank 7 CPU writer, protection checks and HW-0010 mutations. |
| `mmu_addr16.v` MAIN/AUX mapping | Existing `posedge PHI_0` register | Retain the registered mapping instead of converting the whole address path to a new combinational or bus-register design. It samples the address and soft-switch state at the CPU rising boundary; the resulting high address is paired with direct CPU A7..A0 as before. Physical SRAM setup/hold still requires part and board timing data. | MAIN/AUX, C073, language-card and bank 7 production regressions. |
| `memory_select.v` | Combinational decode plus `slot_control` state | Keep CE/address decode combinational. Read/write strobes provide the phase qualification. Do not globally replace PHI_0 or register the full CPU address bus. | Raw SRAM, slot, C800/CFFF and ROM protection checks. |
| `slot_control.v` Cnxx slot capture | Sample decoded slot intent on a `CLK_14M` edge after PHI_0 rises | Capture the slot while CPU address is valid; preserve the accepted “last granted Cnxx access” rule. DMA denial does not alter the remembered slot. | Integrated/desktop slot tests and denied-DMA cases. |
| `slot_control.v` CFFF release | Capture release intent at the sampled rise; clear slot state only at the PH3 falling boundary | Do not re-decode live CFFF/address during the tail. Keep the old integrated C800 mapping through the PHI2 falling edge and post-PHI2 sample. | CFFF raw pin tail assertions and targeted premature-release mutation. |
| `io_common.v` external device strobes | Reads use PH3; writes use PHI_0 | Keep DEVSEL_N and C0BX_N direction-aware, reset/DMA-qualified and decoded from live address. No external write select is lengthened. Do not treat PH3 as an address hold. | Full C0xx/device select sweep, desktop external card/Disk II runs and read-side mutation. |

## Data capture and stateful side effects

| RTL path | Sampling point | Decision and reason | Evidence |
| --- | --- | --- | --- |
| `iomem_block.v` C0F1 write payload | Capture `reg_out_x` at +2 master periods after PHI2 rises | The PHI0 rise is detected in the CLK_14M domain one edge after the generated output changes. `phi0_rise_d` adds a further edge, so the data capture is at +2T. This is after the emulator’s EM-0001 +T publication boundary. Do not capture address or data at PH3 fall. | Directed probe publishes `00` and `FF` at +T, verifies no capture at +T and capture at +2T; targeted +1T mutation fails. |
| `iomem_block.v` keyboard payload | Capture keyboard data with the +2T payload edge; retain last key after clear | Avoid sampling an asynchronous or already-cleared key on the PHI2 edge. Pending state still gates the live keyboard payload. | Keyboard/SPI regression and directed timing probe. |
| `iomem_block.v` reads | Combinational read mux; physical CPLD gate uses PH3 | Keep status/data selection live and avoid an extra address/data register. Read acknowledgements are requested at the sampled rise but the SPI mailbox does not commit them until the later PHI2 falling phase, preserving the byte through the post-PHI2 sample. | `00`/`FF`, keyboard, status, selector and IOMEM regression; read-side-effect mutation. |
| `spi_iface.v` CPU mailbox intent | Capture set/clear intent at sampled PHI0 rise; commit CPU-visible toggles in CLK_14M domain at sampled PHI0 fall | Keep request intent and byte payload separate. The payload is captured at +2T; the pending request is published later, so the request cannot expose an uncaptured byte. Preserve the existing SPI framing and synchronizers. | 162 mailbox/SPI checks, phase offsets, stopped-SCLK reset, full SPI/IOMEM/ROM-download regression. |
| `spi_iface.v` read acknowledgement and pending status | Status/pending outputs remain stable during PHI2 high; acknowledge after PHI2 fall | Keep the read value present at the post-PHI2 sample. Do not clear the flag or data source on PHI3 rise or at PHI2 fall itself. | Directed C0F2 data-hold assertion; intentional early-clear mutation fails that assertion. |
| `spi_iface.v` paddle/button publication | CLK_14M registers updated on the sampled PHI0 falling phase | Keep this unrelated to CPU write payload sampling. Staged SPI values publish outside the CPU read aperture; preserve the established coherent snapshot and paddle calibration. | 181,788 paddle timing/snapshot checks and mailbox CDC tests. |
| `TTL_ls259.v` C00x/C05x latches | Existing decoded E_N edge and asynchronous reset | No RTL change. Preserve accepted LS259 behaviour and qualified write semantics; do not move its state changes to PH3. | Existing soft-switch, keyboard/video and raw C0xx regressions. |
| `mem_exp16.v` language-card state | Existing `negedge PHI_0` state updates | No RTL change. Keep address-based bank/write-enable sequencing and two-access rules at the write termination edge, not the read tail. | Language-card read/write, protection and denied-cycle regressions. |
| `ff_toggle_d.v` speaker/cassette toggles | Existing `negedge PHI_0` access | No RTL change. Each qualified soft-switch write causes one edge-triggered effect; PH3 is not used to repeat the side effect. | C020/C030 output and reset/DMA tests. |
| `paddle_block.v` paddle trigger/comparator | CLK_14M state with sampled PHI0 phase enable | No RTL change. Preserve 182 master rising edges per paddle count step, coherent input snapshots and release behavior; this is not CPU write-data capture. | 181,788 paddle timing/snapshot checks and Apple status reads. |
| `memory_map.v`, `TTL_ls138*.v`, `TTL_ls251*.v`, `boot_stage0_rom.v` | Combinational decode/mux/ROM | Keep address decoding and data selection combinational. The final selected CPLD read is enabled physically only by the PH3-qualified top-level gate. | Stage 0, C0xx, slot, status and bus-ownership tests. |

## Inactive and physical timing scope

`block_storage.v`, `boot_rom.v`, and `boot_storage_image.v` are not included in
the active MAX II QSF source list and are not instantiated by `cpld_top`; they
remain out-of-scope prototypes. The timing test changes CPU address/RW only at
settled model boundaries, except for the direct late-data publication probe.
The emulator CPU model also holds address/RW for the full transaction. It does
not model nanosecond CPU output transitions.

At 14.318180 MHz, one PH3 offset is 69.841 ns and the PHI2 high/low phases are
approximately 488.889 ns. The PH3 clock is constrained as related to
CLK_14M; there are no new false paths or fabricated board I/O delays. Positive
internal TimeQuest slack does not cover CPU output skew, PCB delay, external
card propagation or SRAM access/hold. The exact SRAM part and speed grade, CPU
voltage/load, board skew and pin-level timing remain required inputs for
physical qualification.
