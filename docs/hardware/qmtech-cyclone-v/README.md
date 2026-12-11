# QMTECH Cyclone V hardware library

**Status:** schematic-derived working reference, 2026-12-11. Primary FPGA development platform within apple_cpld_emulator. Not an electrically qualified pinout or approved implementation specification.

Two original vendor PDFs are retained byte-for-byte; see [source register](schematics/README.md). All hardware facts below refer to these revisions, not other QMTECH variants.

| Reference | Purpose |
| --- | --- |
| [Hardware reference](hardware-reference.md) | Board inventory, power and boundaries |
| [FPGA pin mapping](fpga-pin-mapping.md) | Complete numbered-header map, provisional mating gate |
| [SDRAM interface](sdram-interface.md) | Memory geometry and bring-up |
| [RP2040 interface](rp2040-interface.md) | GPIO ownership, transport and development |
| [VGA interface](vga-interface.md) | RGB565 DAC and timing |
| [SD card interface](sd-card-interface.md) | Pinout, SPI routing and ownership |
| [USB host power](usb-host-power.md) | Missing VBUS, external power design |
| [Ethernet interface](ethernet-interface.md) | GMII PHY and MAC boundary |
| [Configuration and boot](configuration-and-boot.md) | FPGA/RP2040 nonvolatile resources |
| [Migration and bring-up](migration-and-bringup.md) | Staged integration and verification |

Do not generate a production QSF from candidate header mappings until actual mating and imported RTL constraints are reconciled. No RTL or tickets are modified by this documentation commit.
