# MicroSD interface

Source: daughter sheet 1 J9. All four data lines and command/clock are connected; 3.3 V supply, 4.7 k pullups on command/data. Card-detect contact shown without FPGA signal.

| SD signal | Daughterboard net |
| --- | --- |
| DAT0 | J3_IO10 |
| DAT1 | J3_IO9 |
| DAT2 | J3_IO14 |
| DAT3 | J3_IO13 |
| CMD | J3_IO12 |
| CLK | J3_IO11 |

SPI mode: CMD/MOSI, DAT0/MISO, DAT3/CS, CLK/SCLK; DAT1/2 unused but safe. Proposed first implementation: route RP2040 SPI through FPGA to SD, no full SD controller required. Confirm pin mux and direction, CS high, clock idle, no concurrent owners, no driven pins from FPGA until configuration/ownership valid. Use proper SD initialization clock/rate and voltage. No hot-plug detection assumption; firmware handles failures. Optional native 1/4-bit controller later. Preserve 512-byte block ABI and slot-independent firmware; raw disk image block 0 at offset 0, protect originals and test read/write/error recovery and media hashes. Filesystem/image management is RP2040 policy, not host-side Apple motherboard logic.
