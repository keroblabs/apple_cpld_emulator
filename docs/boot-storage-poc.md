# Direct 256-byte boot ROM proof of concept

**Scope:** maxii-single-sram. The native UFM is deferred until fitting results
justify it. Parallel flash is retained temporarily for diagnostic handoff.

## Active experiment

- A single combinational ROM overlays CPU reads at FF00–FFFF during bootstrap.
- The diagnostic executes directly from FF00, prints BOOT STORAGE OK,
  and waits for a keyboard key. Unused ROM bytes are zero-filled; vectors
  are at FFFA–FFFF and the reset vector is FF00.
- Only after a keypress does the CPU copy the six-byte trampoline to
  MAIN SRAM 0800–0805. It releases the overlay with a write to C046
  and jumps via the original flash vector at FFFC, both from SRAM.
  A reset re-enables the overlay.
  C046 is provisional; warm-reset retention is deferred.
- C044/C045 are not decoded by the bootstrap. No sequential storage
  controller, latency counter, or second ROM is instantiated in cpld_top.
- The physical DATA driver and memory selects/strobes are qualified in RTL.
  The host memory controller and bus validation are unchanged. No SRAM
  preloading, CPU changes, or new pins.

## Build and run

From repository root:

    python3 tools/generate_boot_poc.py --check
    (cd rtl_single && BOOT_STORAGE_POC=1 bash build.sh cpld_top.v)

Then rebuild the emulator in the usual CMake build directory and start it
in integrated or desktop mode. Expect BOOT STORAGE OK; press a key to
continue normal Apple ROM startup.

    BOOT_STORAGE_POC=1 bash emulator/onboard/verification/run_tests.sh

The directed tests check every ROM byte and actual bus ownership, absence
of the old register decoding, direct ROM execution without an SRAM page
copy, screen output, SPI keyboard input and the six-byte SRAM handoff in
both modes. The remainder of the SRAM page must be unchanged.

The non-POC Verilator regression remains available without the macro:

    bash emulator/onboard/verification/run_tests.sh

The tracked MAX II QSF now enables BOOT_STORAGE_POC and explicitly lists
only boot_direct_rom.v as the bootstrap ROM dependency. Run the normal
MAX II fitter, e.g. bash scripts/build-maxii.sh epm570. The physical flash
and SRAM map are unchanged for this experiment.

## Image generation

The default generator assembles only boot_storage_poc.asm, including the
diagnostic, handoff trampoline, padding and vectors. It generates
boot_direct_poc.hex and rtl_single/boot_direct_rom.v. Remove --check to
regenerate. Standalone XA syntax normalization is applied in a temporary
source copy, not to the canonical files.

The earlier 32-byte boot_rom.asm, boot_rom.v, block_storage.v,
boot_storage_image.v and legacy hex images remain untouched as a fallback.
The original SRAM-linked diagnostic is archived in legacy/boot_storage_poc.asm.
Use python3 tools/generate_boot_poc.py --legacy to regenerate those images;
they are not connected to the active top. See commit cf63324 for the old
top-level wiring and sequential experiment.

The new direct ROM bytes were manually encoded; local XA parity, Verilator
execution, and Quartus fitting are required before claiming verification.

## Deferred

Native MAX II UFM, Cyclone V memory backend, protected SRAM ROM bank and AUX
map, production IOMEM bootloader/download service, desktop bootstrap mailbox
ownership, warm reset policy, and physical flash removal.
