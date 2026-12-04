# Sequential boot storage proof of concept

**Scope:** opt-in Verilator experiment on maxii-single-sram. The accepted
flash-backed architecture remains the default. This is not the final
single-SRAM implementation, and is not a native MAX II UFM build.

## Contract

- The permanent 32-byte W65C02 Boot ROM overlays reads at FFE0–FFFF after reset.
- Write any value to C044: restart the reader at offset zero, clear ready, start fetch.
- Read C044: only bit 7 reports ready; no side effects.
- Read C045 when ready: consume exactly one byte, clear ready, request next byte.
  Premature reads return zero and do not consume; writes to C045 are ignored.
- The POC finite 256-byte store stops at its final byte, rather than wrapping.
  Future UFM storage can stream 1024 bytes with the same firmware contract.
- C046 write is a **temporary POC overlay release**. It restores original flash
  vectors and disables C044/C045. A reset restarts the POC. This is not a
  finalized warm-reset or SRAM protection policy.
- The byte is held through the CPU read cycle; consumption/restart occurs at
  falling PHI_0. Delayed reads use three CPU cycles for this experiment, avoiding
  an unmodeled CLK_14M in the existing Verilator scheduler. Do not infer native
  UFM timing from this placeholder. Future native UFM needs its oscillator and
  a correctly synchronized CPU/backend handshake.
- The physical DATA driver and memory selects/strobes are qualified in RTL.
  Host memory controller and bus validation are unchanged. No SRAM preloading.

## Build and run

From the repository root, build the opt-in model with the existing toolchain:

    (cd rtl_single && BOOT_STORAGE_POC=1 bash build.sh cpld_top.v)

Then rebuild the emulator in the normal CMake build directory and start it in
integrated or desktop mode. The downloaded diagnostic prints BOOT STORAGE OK
at the top of text page 1 and waits for any keyboard key before releasing the
overlay and jumping via the original flash reset vector. To return to the
normal model, rebuild without BOOT_STORAGE_POC and relink the emulator.

Run the directed register and real-CPU verification (both modes):

    BOOT_STORAGE_POC=1 bash emulator/onboard/verification/run_tests.sh

Run the existing non-POC regression separately:

    bash emulator/onboard/verification/run_tests.sh

Neither test should write the original disk images. The POC uses no HDD
commands. The existing runner makes disposable fixtures and hashes originals.

## Images

The canonical sources are firmware/bootloader/boot_rom.asm and
boot_storage_poc.asm. Generated Verilog case tables and byte hex files are
committed to avoid a working-directory dependency at runtime.
The diagnostic image is padded with the byte offsets to make sequential
addressing defects observable.

    python3 tools/generate_boot_poc.py --xa xa --check

Omit --check to regenerate using a compatible XA executable. The initial
checked-in bytes were manually encoded; an XA parity run and actual Verilator
execution are still required. Do not interpret this note as passing evidence.

## Deferred

Native MAX II UFM primitive/MIF and fitting, Cyclone V embedded memory, a
proper backend boundary, the production UFM-resident IOMEM downloader and
controller commands, protected SRAM ROM bank and AUX map, desktop bootstrap
mailbox ownership, warm reset policy and removal of the physical flash.
