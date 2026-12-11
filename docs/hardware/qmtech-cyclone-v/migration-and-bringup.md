# Migration and bring-up — working proposal

Owner direction 2026-12-11: continue within keroblabs/apple_cpld_emulator; migrate to FPGA as primary target, import earlier Apple FPGA RTL next. New branch cyclonev-main based on 2989e699940fc581bcccb1f186c3acb37fd9f6c5 (latest MAX II review follow-up, not owner-accepted physical hardware baseline). Keep maxii-main and maxii-bus-work unchanged, no implied closure of HW-0016 or EM-0001. Preserve all historical evidence. External physical slots/desktop timing deferred for MAX II; virtual slots remain in FPGA. F01 proposal to move intensive diagnostics to dedicated RTL verification not yet implemented.

| Stage | Proposed deliverable / gate |
| --- | --- |
| 0 | Import existing Apple FPGA RTL without functional edits; inventory provenance, clocks, CPU core, SDRAM, VGA, QSF and existing tests; verify pin mating and device marking |
| 1 | Standalone clock/reset/LED and SDRAM tests; CPU/MMU/IOU integration, common synchronous handshake, initial ROM boot in isolated target |
| 2 | Full memory map/SDRAM arbitration; ROM protection, MAIN/AUX, language card, C073, virtual slots and IOMEM regression |
| 3 | Native VGA with existing video RTL; 40/80, lores/hires/DHGR, colour ramps and sustained memory traffic |
| 4 | RP2040 communication, USB host keyboard/mouse, paddle and RTC services |
| 5 | SD-backed block device, ProDOS boot, slot-independent firmware and media integrity |
| 6 | Ethernet MAC, PHY management, RP2040 network services; SNTP and remote storage after local boot is reliable |

These stages are a proposal, not developer dispatch or new tickets. Evaluate imported architecture before fixing scope; reuse rather than redesign working controllers. Maintain same core RTL in hardware and simulation, no host-side MMU/IOU correction. Existing CPLD regression and production read-hold mutations remain meaningful for MAX II; FPGA internal bus can use common clock enables and explicit valid/ready, with Apple-visible cycle timing preserved. Do not blindly transplant external SRAM timing, PH3 or tri-state pin semantics to an internal SDRAM interface. Verify CPU core instruction behavior and clock/cycle compatibility; no assertion that imported core is validated yet.

Before board programming: actual QSF verified against both schematics, power and reset safety, Quartus fit/STA with generated clocks and actual external constraints, staged bring-up. USB host power unresolved; no external card support needed for FPGA target. No existing RTL was inspected or transported by documentation commit.

## Platform migration follow-up

The multi-FPGA staging branch moves imported FPGA RTL to rtl/apple_fpga/rtl_archive and reserves rtl/apple_fpga/rtl_fpga for the production implementation. The consolidated MAX II reference becomes rtl/apple_fpga/rtl_single. Board diagnostics live in rtl/board_tests. See [platform layout](../../multi-fpga-layout.md). Historical stage descriptions above are retained as decisions at the time of original bring-up.
