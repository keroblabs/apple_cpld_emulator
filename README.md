# Multi-FPGA platform — migration staging

This branch prepares the original Apple CPLD Emulator project for a separate multi-machine FPGA repository. It preserves the original Git ancestry and verified RTL, and does not change cyclonev-main or maxii-main. The new repository name has not been selected yet.

- `rtl/`: project-specific FPGA/CPLD logic and standalone RTL verification; board diagnostics; generated RTL build outputs under ignored rtl/build.
- `timaos_v45/`: embedded firmware foundation (reserved; no RP2040 implementation imported).
- `host_common/`: shared host-side system, framework, drivers, graphics and SDL code.
- `emulators/`: machine-local hosted tools, emulator, target firmware, applications, disk images and assembler.
- Root `scripts/`, `quartus/`, `tools/`, `cmake/`, `tests/`, `docs/`: platform support, toolchains and historical evidence.

See [platform layout and migration acceptance](docs/multi-fpga-layout.md), [host build](docs/how-to-build.md), and [Cyclone V build/programming](docs/remote-cyclonev-build.md). The original VGA configuration flash must remain untouched until an explicitly accepted release. 
