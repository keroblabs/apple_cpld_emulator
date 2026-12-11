# Programmer setup and verification — 2026-12-11

Owner-reported physical evidence on the Fedora Tray (host). Cups are the VMs. Original USB-Blaster failed enumeration with USB descriptor error -110 even directly connected; replaced with existing DAOKAI FT232H, no USB passthrough, no IOMMU change. openFPGALoader v1.0.0; USB ID 0403:6014; cable ft232; board qmtechCycloneV_5ce523; installed bridge /usr/share/openFPGALoader/spiOverJtag_5ce523.rbf.gz. Normal-user access verified. Missing FTDI serial-number warning did not prevent tested operations.

## Wiring

| FT232H | J1 | Signal |
| --- | --- | --- |
| AD0 | 1 | TCK |
| AD1 | 9 | TDI |
| AD2 | 3 | TDO |
| AD3 | 5 | TMS |
| GND | 10 | GND |

Separate board power; J1 pin 4 reference left unconnected. Owner measured AD0 3.3 V; target pins 2 and 10 ground, pins 4/5/9 3.3 V, pin 1 0.8 V, remaining pins appeared floating. Short wires, connect with devices unpowered. Board silkscreen A7, JTAG detects A5; actual full package/speed marking still to confirm.

## Verified

    openFPGALoader -c ft232 -b qmtechCycloneV_5ce523 --freq 1000000 --detect

Repeated at 6000000, 12000000 (actual 10 MHz), 30000000. Each returned index 0, IDCODE 0x02B220DD, Altera Cyclone V 5CE*A5, IR length 10.

    openFPGALoader -c ft232 -b qmtechCycloneV_5ce523 --freq 6000000 -f --detect

SPI bridge loaded into SRAM; JEDEC 0x20BA18, Micron N25Q128_3V, 256 sectors, 128 Mbit. RDSR 0x00; WIP/WEL/BP/TB/SRWD all zero; RDNVCR cfef. No flash write was requested.

    openFPGALoader -c ft232 -b qmtechCycloneV_5ce523 --freq 6000000 --dump-flash --file-size 16777216 qmtech-original.bin
    openFPGALoader -c ft232 -b qmtechCycloneV_5ce523 --freq 30000000 --dump-flash --file-size 16777216 qmtech-original-30mhz.bin

Both exactly 16777216 bytes; nonempty programmed content visible from offset 0x80. Both SHA-256 de664c639da929a809d784c4464d4da0bbb263efa00b32c8991f1b6e19e69f4e; cmp VERIFIED; chmod a-w applied. Owner retains backups outside repo. No restore test. 30 MHz qualified for detection and read comparison, not yet for own RTL or writes.

## Pending

Exact device grade, own Quartus-generated RBF volatile test, physical pin/timing review, configuration flash write verification, autonomous cold boot and recovery qualification. See [remote build and Tray programming](../../remote-cyclonev-build.md).
