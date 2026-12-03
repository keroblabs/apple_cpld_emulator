# CPLD-HW-0009 verification and review handoff

**Status:** Implementation and verification are complete on `maxii-bus-work`; independent review is requested. The ticket remains OPEN. No merge or ticket closure was performed.

## Pinned inputs

- Source branch: `maxii-bus-work`, created from approved source baseline `a05aeadcf3b22cfb07aa7ae8d3f25f005ec8d795`.
- Implementation commit and exact source tested: [`9bf07b4b68af5d432317ddfc3c6b3aa33ff88047`](https://github.com/keroblabs/apple_cpld_emulator/commit/9bf07b4b68af5d432317ddfc3c6b3aa33ff88047).
- Review follow-up source commits: [`8469908`](https://github.com/keroblabs/apple_cpld_emulator/commit/8469908) adds the denied-strobe guard and corrected conflict stimuli; `4c3191f` extends R02 coverage to both RD and WE; [`38e5054`](https://github.com/keroblabs/apple_cpld_emulator/commit/38e5054) applies the active-low toggle qualification and checks denied C030/C020 accesses separately. The refreshed regression and fit passed on the exact source tree at `38e5054`.
- Ticket repository branch: `factory-m1-apple-cpld`; approved ticket revision: `dbbd7695c9c274556ea9e2f1ee7df2177c57d863`.
- The ticket repository was left unchanged. The exact baseline regression completed before implementation; the final consolidated regression was repeated after the implementation commit.

The baseline run reported 46,963 common-core/pin/fixture checks, zero failures, and also passed ROM backing (45), slot-7 firmware (136), IOMEM HDD (354), desktop BASIC (6), card (5), and Disk II (4). The separate baseline probe confirmed the a05aead memory-controller conflict guards before edits.

See [source and ticket pinning](source-pin-identity.log), [baseline regression](baseline-regression.log), and [baseline conflict probes](baseline-guard-probe.log).

## Implementation summary

The active synthesizable `cpld_top` now drives `DATA[7:0]` only for a selected IOU read while `RESET` is released, `DMA_N` grants the CPU, and `PHI_0` is high. All other settled cases are high impedance. The same expression is used by the hardware top and Verilator top. No package pins were added.

The existing `DATA_EN_N` pin remains an active-low IOU access/transceiver qualifier. It is low during both IOU reads and writes, including the tested C0F1 write, so it cannot by itself represent output direction. The actual CPLD output-enable is the HDL `DATA` tri-state and is observed as Verilator's generated eight-bit `DATA__en` output; `DATA__out` is the value and `DATA` is the external input. C++ no longer writes the generated output-enable or filters it through `DATA_EN_N`.

This choice preserves the existing write-data path into the IOU and adds no transceiver direction pin. RTL pin semantics and split-inout polarity are verified. No board schematic or transceiver wiring drawing was supplied, so the external transceiver's physical enable/direction wiring remains for owner review and hardware confirmation.

The emulator still models physical RAM and flash from sampled CE/OE/WE pins, keeps `memory_controller_access(void *, cpu_address, data)` and its guarded OR accumulation, and runs the independent video observer and cooperative CPU/SPI state machines. It captures actual CPU, SRAM, flash, CPLD, and external-card driver validity and aborts before a transfer or storage mutation when ownership is invalid. A validated sole driver supplies the byte; zero-driver reads retain the documented deterministic host open-bus value `00`. No driver is prioritized to conceal contention.

The RTL also qualifies CPU-side I/O effects during DMA denial and reset where the existing state elements permit it: memory strobes, expansion selects, mailbox, keyboard/paddle access, soft-switch decoder access, and speaker/cassette toggles. C00x reset latch behavior is retained so reset can initialize its TTL latches on the normal edge. The emulator still calls the RTL and physical device models on denied cycles; it does not suppress a bad RTL output.

## Directed qualification B01–B08

| Group | Result | Evidence and limits |
| --- | --- | --- |
| B01 raw OE and polarity | **PASS at RTL pin level** | The generated model declares `DATA` input and `DATA__out`/`DATA__en` as 8-bit outputs. The raw probe sees OE `FF` for valid IOU reads including data `00` and `FF`, and `00` for low phase, release, IOU writes, C073 writes, memory/external/unowned reads, reset, and DMA denial. DATA_EN_N stays low on IOU writes while actual OE stays zero. Physical transceiver wiring is **NOT TESTED**. [Split-inout evidence](raw-probe/verilator-split-inout-interface.log) · [Raw mutation probe](raw-probe/old-unconditional-drive-mutation.log) |
| B02 physical memory | **PASS** | Existing MAIN/AUX, all seven AUX banks and alias, language-card, ROM, strobes, and address coverage passed. Seven injected select/strobe faults abort, including simultaneous CE with idle strobes, orphan RD/WR, both strobes, flash WE, and SRAM/flash plus IOU. Out-of-range SRAM read/write and flash read abort before indexing/return. An invalid simultaneous-CE write and R02 DMA-denied SRAM RD and WE both abort before access; the sentinel remains unchanged. Guarded OR and the three-argument API remain. |
| B03 actual driver exclusivity | **PASS** | 21 fail-fast abort checks: nine physical-driver pairs with same-byte and different-byte cases, two external-card collisions, and the old unconditional-output-enable collision with SRAM while DATA_EN_N is inactive. R03 separately checks all 20 input relations (18 pair cases plus two card collisions); each different-byte case now injects unequal values. Flash cases use the observed physical byte at `$0D123` (`41`), and SRAM cases initialize memory to the asserted value. Diagnostics include CPU and physical addresses, mode, phase, RESET/DMA, CE/strobes, DATA_EN_N, raw OE, owner IDs, validity flags, and values. Valid zero-byte external drivers, empty slots, unowned IOSTB, and sole-driver bytes are also covered. |
| B04 phase and turnaround | **PASS for settled digital cycles** | Raw low/high/release OE checks plus back-to-back SRAM read → CPU write → SRAM read, flash → IOU → flash, IOU read → write → read, external → onboard → external, C073 write → AUX read, and Cnxx/C800/CFFF release sequences passed. Late C073 write data, repeated cycles, reset/DMA-denied phases, and existing independent video observer behavior passed. Nanosecond setup/hold and electrical turnaround are **NOT TESTED**. |
| B05 denied-cycle side effects | **PASS for directed reset/DMA cases** | 21 core checks cover keyboard and aliases, mapping/Cx switches, annunciators, PAGE2/HIRES, speaker/cassette, language card, C073, paddle trigger, RAM writes and flash reads. The denied speaker and cassette accesses are checked separately after each access. Per-mode external fixtures add 32 reset/DMA-denied transactions. Denied RAM writes preserve a known byte; denied flash reads do not call the ROM reader. Intentional reset initialization is tested separately. No external DMA master or asynchronous reset scheduler was added. |
| B06 mode, peripheral, and CPU regression | **PASS in emulator** | Review follow-up run: 47,005 common-core/pin/fixture checks with zero failures; integrated slot-7 firmware 136; IOMEM HDD 354; desktop BASIC 6; desktop slot-4 card 5; desktop Disk II boot 4. ProDOS reached the prompt, typed `CATALOG /HDD/BASIC` and `PR#7` completed; desktop BASIC `PRINT 6*7` returned 42 and `PR#3` selected C3/C8 and 80-column mode; the separate slot-4 diagnostic and Disk II boot-sector comparison passed. External cards were simulation fixtures, not electrically attached hardware. |
| B07 mutation and negative proof | **PASS** | A disposable RTL copy restoring the old unconditional `CPU_RW ? dbus_out : Z` drive fails the raw test on seven reads, including an unowned read with DATA_EN_N high. The board check independently aborts on the injected CPLD+SRAM same-byte collision with DATA_EN_N high. Clean RTL passes; no production test switch or mutation remains. |
| B08 fit and repeatability | **FIT PASS; TIMING FAILURES REMAIN** | Clean CMake and Verilator production builds/lint, clock test, full regression, media hashes, byte-identical ROM export, 23/23 Quartus input hashes, refreshed EPM570T100C5 fit, STA, and pin report are retained. Setup fails on SPI_CLK and PHI_0; hold fails on PHI_0. I/O timing and physical hardware are **NOT TESTED**. |

The final suite reported zero failures. The Disk II image was present, so its test was run rather than skipped. [Final consolidated regression](final-regression.log) · [ROM export parity](rom-export-parity.log).

## Review notes R02 and R03

R02 adds a board-level assertion for active-low memory RD/WR strobes when `cpu_bus_valid` is false. It runs after physical signal validation and before the memory-model access. Directed tests assert SRAM RD and WE separately during DMA-denied cycles with no CPU data driver; each catches the abort and confirms the preloaded `$A5` byte remains unchanged. The suite reports ten B02/R02 select/strobe checks with zero failures.

R03 gives CPU, CPLD, and external drivers separate injected bytes, initializes SRAM with the value claimed for its driver, and reads the flash byte from the same physical address used by validation. The log prints and verifies all 20 same/different relations; in particular, it records non-equal pairs such as `BE/41` and the external-card case `35/CA`. All 21 expected contention aborts still occur.

The first rerun exposed an inverted RESET/DMA qualification at local commit `64e9c40`, causing 12 existing regression failures. An intermediate correction then used an active-high expression with the active-low `CS` pin; the combined denied C030/C020 test could let two erroneous toggles cancel. The final RTL uses the requested active-low qualification (`C02X | ~RESET | ~DMA_N` and `C03X | ~RESET | ~DMA_N`), and B05 now checks the outputs after each denied access separately. The refreshed regression passes with zero failures.

See [review follow-up regression](review-followup-regression.log) and the [current Quartus input hash check](review-followup-quartus-input-check.log).

## Physical signal contract and current wiring intent

This table documents the accepted interface and the current RTL intent. It is not a verified PCB netlist; the pin report uses Quartus automatic placement because the project has no board pin assignments.

| Signal or path | Polarity and intended connection |
| --- | --- |
| CPU `A[7:0]` | Non-inverted address bits connect directly to both SRAM and flash; they are also CPLD inputs. |
| CPLD `MEM_ADDR_OUT[18:8]` | Eleven non-inverted outputs connect to SRAM `A[18:8]`. The flash uses the low 17 address bits: CPU `A[7:0]`, CPLD `A[15:8]`, and `A16` held low for ROM reads; flash `A18/A17` are not connected. The upper ROM bank remains reserved. |
| `RAM_EN_N`, `ROM_EN_N` | Active-low SRAM and flash chip enables, respectively. Address decode may keep CE asserted outside the granted phase; OE/WE strobes determine device access. |
| `BUS_RD_N` | Active-low shared SRAM/flash output enable, qualified for a granted high-phase read. Only the selected memory device drives. |
| `BUS_WR_N` | Active-low SRAM write enable, qualified for a granted high-phase CPU write. Flash WE is held inactive; there is no in-system flash write. |
| Shared `DATA[7:0]` | CPU, SRAM, flash, CPLD, and selected card share the physical bus. CPU drives granted writes; RAM/flash drive granted selected reads; the CPLD drives only selected IOU reads; a card drives only its selected read. |
| `DATA_EN_N` | Active-low IOU access/transceiver qualifier; asserted for IOU read and write. It is not the CPLD pin's raw output-enable. For a write, the CPLD pin is Z while the CPU input is sampled. |
| `RESET`, `DMA_N`, `PHI_0`, `PHIO_0` | `RESET=0` means reset active; `DMA_N=1` grants CPU cycles and `0` denies them; `PHI_0` high is the granted transfer phase; `PHIO_0 = PHI_0 & DMA_N` is the CPU phase output. CPLD DATA OE and CPU-qualified selects/strobes require reset released and DMA granted. |
| `MODE_SEL` | Stable strap before reset: high integrated, low desktop. |
| `DEVSEL_N`, `IOSEL_N`, `IOSTB_N`, `C0BX_N` | Active-low external peripheral selects, valid in the granted high phase. The first three are generic slot selects; `C0BX_N` remains the dedicated A2VGA C0Bx select. |
| `CLK_14M`, `PHI_0`, `spi_clk` | Hardware `CLK_14M` is the nominal 14.318180 MHz input; the registered divide-by-14 block creates the about 1.02 MHz CPU `PHI_0`. `spi_clk` is an independent SPI clock (nominal 125 kHz in the tracked SDC). No asynchronous clock group or false path was added. |

The digital cycle contract presents CPU address/RW before the rising `PHI_0` edge and holds the transfer through the falling edge. Memory CE can be address-decoded earlier; active-low RD/WR strobes qualify the high phase. A SRAM write has CPU data and address stable before the active WE interval and through WE deassertion. A memory or IOU read releases on the falling edge; the CPLD DATA pin is high-Z outside its IOU-read phase. The C073 bank latch captures the valid late write data on the falling edge. These are logic-level relationships only: no device part numbers, PCB delays, or board setup/hold measurements were available to establish nanosecond limits.

## EPM570T100C5 fit, pins, and timing

Quartus Prime Lite **25.1std.0 Build 1129** completed the refreshed full compile, fit, POF generation, and final timing-model analysis on `devel-rtl` on 2026-12-03. The fitter used **344/570 logic elements (60%)**, **63/76 user pins (83%)**, **0 virtual pins**, and **0/1 UFM**, leaving 13 user pins unused. All 11 address outputs, four active peripheral selects, DATA_EN_N, and eight bidirectional DATA pins are in the fitted top. The fitter auto-placed pins; these package numbers are not an approved board pin map. The updated Quartus input manifest has **23/23 hashes matching** the exact implementation tree.

The POF was generated but is not included as a programming artifact. SHA-256: `777211f78fa77311bb89fba4aff7fb9c44d32de4cbba4e99c4761b47ea5cdf17`.

| Clock check | Setup slack | Hold slack | Minimum pulse-width slack |
| --- | ---: | ---: | ---: |
| `SPI_CLK` | **−7.671 ns** | +1.678 ns | +3999.734 ns |
| `PHI_0` | **−4.558 ns** | **−2.467 ns** | +488.621 ns |
| `CLK_14M` | +66.963 ns | +1.698 ns | +34.654 ns |

The worst SPI setup path is a PHI_0-domain IOMEM pending/data register into the SPI transmit shifter. The worst PHI_0 setup paths run from SPI receive shifter/bit-count state into IOMEM read/write state. The worst hold path runs from SPI keyboard data into the PHI_0-domain IOU data output register. Existing toggle/pending handshakes and transaction data stability pass the digital co-simulation tests, but the negative timing paths mean that simulation is not proof of CDC safety or metastability margin. No false paths or clock slowdowns were used to hide them.

TimeQuest reports **32 unconstrained input ports and 37 unconstrained output ports**. In particular, there are no input/output delay constraints for CPU address/data, SRAM/flash controls, DATA, or peripheral selects, so address/data setup and hold relative to SRAM WE and board bus turnaround cannot be assessed. The connected W65C02, SRAM, flash, transceiver, and PCB delay specifications were not supplied. A bounded CDC and board-I/O timing review against the actual schematic and device datasheets remains required before hardware connection or programming. The generated fit/POF is feasibility evidence only, not timing closure or programming approval.

## Repeatability and retained evidence

The baseline and final consolidated ROM fixture export both hash to `742e9129a878e01e2e99ff4519d494e6e54ba2d261327e43b5d16e46698f9210`. A separate `git archive` comparison of the approved baseline and implementation exports checked all **131,072 bytes** with `cmp`; both were identical at SHA-256 `338e268b322b6bc0253587dbfde74401dc7db53ceeaaa1a45625163244a9e184`.

Original media were not modified. The HDD image remained `430e096513740a82382082af8216dd3e67369a550e3d555200317b92ebb943b4`; the Disk II image remained `f5795b63863f8b20be3bd24267d63ff0d22d712043f293d5c8a64e5a4c5015c4` before and after the final suite.

| Check | Result and evidence |
| --- | --- |
| Exact baseline regression | PASS before edits on `a05aead`; [raw log](baseline-regression.log) and [negative guard probe](baseline-guard-probe.log). |
| Final regression | PASS on review follow-up source commit `38e5054`; `bash emulator/onboard/verification/run_tests.sh`. [Initial final log](final-regression.log) · [R02/R03 follow-up log](review-followup-regression.log). |
| Clean production CMake build | PASS with CMake 3.31.6 and GCC/G++ 15.2.1. [Configure](cmake-configure.log) · [Build](cmake-build.log). |
| Hardware-top lint and production Verilator model | PASS with Verilator 5.045 devel `v5.044-96-g30e6cd909`. [Lint](verilator-hardware-lint.log) · [Model](verilator-production-build.log). |
| Clock and MAX II build-driver checks | PASS. [Clock](clock-block.log) · [Mock driver](maxii-driver-mock.log). The mock is not Quartus evidence. |
| Final Quartus fit and pin/STA reports | [Fit summary](epm570-fit/cpld_top.fit.summary) · [Pin report](epm570-fit/cpld_top.pin) · [STA summary](epm570-fit/cpld_top.sta.summary) · [Full STA](epm570-fit/cpld_top.sta.rpt) · [Compile log](epm570-fit/compile.log) · [Input hashes](epm570-fit/sources.sha256) · [Hash verification](epm570-fit/source-identity-check.log) · [POF digest](epm570-fit/pof.sha256). |

The raw Quartus reports, project constraints, `configure.tcl`, tool versions, and all 23 input hashes are retained in [`epm570-fit/`](epm570-fit/). The original Disk II simulator scenario ran against a disposable copy. No physical board, SRAM/flash package, transceiver, or external card was connected. No additional peripheral work was started.
