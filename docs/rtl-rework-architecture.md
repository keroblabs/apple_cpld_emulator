# RTL co-simulation rework (branch rtl-rework)

## Scope

The CPU/RTL/SPI co-simulation adapter described here remains the active
simulation architecture. Phase 1 changes the synthesizable memory map to the
single-SRAM design documented in [`ramworks-memory-map.md`](ramworks-memory-map.md);
it preserves this scheduler, state-machine ownership and independent C video
controller.

## Responsibilities

- `rtl_model.cpp`: reset, one Verilator `eval()` per `CLK_14M` tick, and the synchronous 65816-facing compatibility wrapper.
- `rtl_cpu_bus.cpp`: CPU address/data direction and read-data capture.
- `rtl_memory_bus.cpp`: CPU bus phases scheduled from the RTL-generated `PHI_0`.
- `clock_block.v`: physical 14.318180 MHz to `/14` CPU clock divider, shared by hardware and Verilator.
- `rtl_spi_slave.cpp`: host-side SPI master pin scheduler. The RTL synchronizes those pins into `CLK_14M`.
- `rtl_interconnect.cpp`: sample the Verilog testbench's MMU and IOU outputs into the emulator data structures.
- `spi_controller.c`: retain the existing request/response queue, consuming the new SPI state machine's DONE indication.

The CPU and physical MMU addresses must **never** share a field. A CPU request is scheduled around generated `PHI_0` low, high and falling phases. The caller's CPU model completes its bus operation only after the transaction's DONE state is observed. The host drives the oscillator into the same RTL instance used by hardware; it does not supply a second CPU clock.

The host models SPI as an independent external master. It sends five CS-high clocks, then the existing 13-bit transfer and optional trailing clock. It samples MISO in the low phase before the next rising edge. The current 6/7-`CLK_14M` half-period pattern averages about 1.15 MHz and stays below the documented 2.386 MHz wire limit. The RTL uses only `CLK_14M` for SPI state and synchronizes CS, SCLK and MOSI.

## Transitional limitation

The 65816 emulator presently exposes a synchronous bus-access API.
`rtl_model_iterate` internally runs the state machines to completion
for each access. This provides modularity without changing the
CPU emulator's execution/complete contract. A future independent
master-clock scheduler can use the same processors and implement
CPU wait states without rewriting their internals.

The `SPLIT_CPLD` build variant has not been converted. Use the
combined `VIOU_MMU_tb` model until separate Verilator chip modules
and their explicit pin-level interconnect are revisited.

## Verification required before merging

1. Build with the same Verilator-generated testbench used by main.
2. Boot the emulator and verify ROM fetch and normal RAM reads/writes.
3. Verify soft-switch MMU mappings, especially 80STORE/PAGE2/HIRES,
   auxiliary memory reads/writes, and language-card banks.
4. Exercise slot-6 I/O, C6xx ROM, C0xx device selection and speaker.
5. Run keyboard traffic through the SPI request/response queue; verify
   all 13 serial bits, including the final data bit, and back-to-back
   commands. Inspect the IOU SPI RTL's edge behaviour if results differ.
6. Compare boot execution and SPI transaction traces with main at
   common CPU-access boundaries.
7. Confirm no deadlock when the CPU enters its existing throttle/halt
   path. The adapter should not run the CPU's complete step early.

Current status: the generated-clock scheduler, oscillator-domain SPI and
paddle logic, and two-stage bootstrap have passed the local Verilator build and
onboard integration regression. HW-0014 and HW-0015 evidence is retained under
[`docs/verification/`](verification/CPLD-HW-0014/README.md); fit data does not
qualify package pins, board I/O timing or metastability behavior.
