# How to build the CPLD emulator

These instructions build the generated boot ROM, the complete Verilated
`cpld_top` RTL model, and the `apple_cpld` emulator from a clean checkout.
Run commands from the repository root unless a command changes directory.

## Prerequisites

- Python 3 and the standalone XA assembler (`xa`) on `PATH`. The ROM generator
  invokes `xa` to assemble the production bootloader.
- Verilator and its development headers. The local RTL script expects the
  Verilator executable on `PATH` and headers under
  `$HOME/Tools/verilator/include`.
- CMake 3.16 or newer, GNU Make, and a C/C++ compiler.
- SDL2 development headers and library (`pkg-config --modversion sdl2` can
  confirm that SDL2 is installed).

The current `cmake/CMakeLists.txt` contains developer-specific absolute paths
for the Verilator headers and an SDL build directory. On another machine,
update those paths or configure equivalent installed include and library
locations before building.

## Clean generated build directories

The following removes only generated Verilator and CMake outputs; it leaves
source files, ROM inputs, and Quartus reports under `build/rtl-maxii/` alone:

```sh
rm -rf rtl_single/obj_dir cmake/build
```

## Generate the two-stage bootstrap images

[`firmware/bootloader/boot_stage0.asm`](../firmware/bootloader/boot_stage0.asm)
is assembled into the active 64-byte ROM at `$FFC0–$FFFF`, including its six
interrupt and reset vector bytes. The controller-delivered Stage 1 source is
[`firmware/bootloader/boot_stage1.asm`](../firmware/bootloader/boot_stage1.asm);
it is assembled and padded to exactly 256 bytes for MAIN SRAM `$0800–$08FF`.
[`tools/generate_boot_poc.py`](../tools/generate_boot_poc.py) generates:

- `firmware/bootloader/boot_stage0.hex` and
  `rtl_single/boot_stage0_rom.v` for the synthesized Stage 0 ROM.
- `firmware/bootloader/boot_stage1.hex` and
  `emulator/onboard/boot_stage1_image.h` for the `$11` `BOOT_STAGE1` service.

Run the generator and verify its outputs:

```sh
python3 tools/generate_boot_poc.py
python3 tools/generate_boot_poc.py --check
```

Do not edit generated files by hand. Edit the XA source, then regenerate.
Quartus lists `rtl_single/boot_stage0_rom.v` and the RTL instantiates that ROM
only over `$FFC0–$FFFF`. Stage 1 is served by the existing IOMEM/SPI controller
and is never synthesized into the CPLD. The earlier direct single-stage ROM is
archived under `firmware/bootloader/legacy/` and `rtl_single/legacy/`;
`--legacy-direct` checks or regenerates those historical artifacts without
adding them to the active Quartus project.

## Build the Verilated RTL model

The current top module and source file are `cpld_top` and
`rtl_single/cpld_top.v`. There is no `rtl_single/cpld.v` in this checkout.
Also, `rtl_single/build.sh` forwards one file argument to Verilator and does
not change into `rtl_single` or expand the complete source list. Therefore,
the requested root-level command `./rtl_single/build.sh cpld.v` does not build
the active design from a clean checkout.

Use the source list in `quartus/maxii/cpld_top.qsf` to build the complete
Verilator model. This keeps the emulator's RTL inputs aligned with the
Quartus project and writes the generated model to `rtl_single/obj_dir`, where
CMake expects it:

```bash
(
  cd rtl_single
  mapfile -t rtl_sources < <(
    sed -n 's|^set_global_assignment -name VERILOG_FILE ../../rtl_single/||p' \
      ../quartus/maxii/cpld_top.qsf
  )
  verilator --cc --build --top-module cpld_top \
    -Wall -Wno-UNUSEDPARAM --pins-inout-enables \
    -D_DEBUG_GPIO -DEXTERNAL_CPU -DEXTERNAL_MEMORY \
    -I"$HOME/Tools/verilator/include" "${rtl_sources[@]}"
)
```

This step produces the `Vcpld_top` Verilator model in `rtl_single/obj_dir`.
The model always includes the physical `/14` clock divider. `PHI_0` is the
undelayed internal phase, `PHI2_O` is its DMA-qualified package output, and
`PH3` is the internal full-width phase delayed by one master-clock period.
The host observes these generated signals read-only; it does not supply a
second CPU clock.
The emulator's CMake target links that model; CMake does not invoke Verilator
or the boot ROM generator for you.

## Build the emulator

Configure and compile from the repository root after the Verilator model is
built:

```sh
cmake -S cmake -B cmake/build
cmake --build cmake/build --parallel 4
```

The executable is `cmake/build/apple_cpld`. To rebuild the CMake target from a
clean state without deleting its build directory, use:

```sh
cmake --build cmake/build --clean-first --parallel 4
```

## When changing the bootloader

After editing either active Stage 0 or Stage 1 assembly file, run the image
generator, rebuild the Verilator model, and rebuild the emulator in that order:

```sh
python3 tools/generate_boot_poc.py
python3 tools/generate_boot_poc.py --check
# Run the complete Verilator command from the previous section.
cmake --build cmake/build --parallel 4
```

`--check` verifies that both committed images, the embedded Stage 1 C array,
and Stage 0 Verilog match their XA sources; it does not regenerate outputs.

## Optional MAX II fit

The desktop emulator build above does not run Quartus. For an actual remote
MAX II compile/fit, the repository provides:

```sh
bash scripts/build-maxii.sh epm570
```

This requires the configured `devel-rtl` SSH host and Quartus Prime Lite on
that host. It creates local reports under `build/rtl-maxii/`. A successful
fit is logic feasibility evidence; it does not program a device or establish
board timing or physical qualification.
