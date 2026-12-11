# Ethernet interface

Source: daughter sheet 1 U6 RTL8211EG, P1 HR911130A, 25 MHz crystal. Strap annotations: PHY address 001b, AN=11b advertise all capabilities, SELRGV=1 3.3 V I/O, COL/Mode=0 GMII, RXDLY/TXDLY=2 ns (strap annotations, not a measured GMII timing guarantee).

| PHY signal | Daughterboard net |
| --- | --- |
| MDC | J3_IO16 |
| MDIO | J3_IO15 |
| GTX_CLK | J3_IO29 |
| TXEN | J3_IO28 |
| TXCLK | J3_IO22 |
| TXER | J3_IO17 |
| TXD0 | J3_IO27 |
| TXD1 | J3_IO25 |
| TXD2 | J3_IO24 |
| TXD3 | J3_IO23 |
| TXD4 | J3_IO21 |
| TXD5 | J3_IO20 |
| TXD6 | J3_IO19 |
| TXD7 | J3_IO18 |
| RXDV | J3_IO42 |
| RXCLK | J3_IO37 |
| RXER | J3_IO32 |
| RXD0 | J3_IO41 |
| RXD1 | J3_IO40 |
| RXD2 | J3_IO39 |
| RXD3 | J3_IO38 |
| RXD4 | J3_IO36 |
| RXD5 | J3_IO35 |
| RXD6 | J3_IO34 |
| RXD7 | J3_IO33 |
| COL | J3_IO31 |
| CRS | J3_IO30 |
| PHYRSTB | J3_IO26 |
| INTB | Not connected to FPGA (verify physical board) |

TXD/RXD indices above are individual schematic net labels; TXCLK from PHY at 10/100, GTX_CLK from MAC for gigabit per intended GMII operation; verify against exact PHY datasheet before implementation. Dedicated CLK125 not routed to FPGA; INTB pulled up, no FPGA net shown. Reset and MDIO management via FPGA. Do not treat PHY as MAC or SPI Ethernet controller.

Proposed FPGA MAC with frame FIFOs, CRC/FCS, RX/TX clock-domain crossings, MDIO and status/interrupt registers to RP2040. Start with 10/100 if negotiated/advertised configuration and MAC support match; do not transmit gigabit without appropriate clock/constraints. Verify PHY ID, reset straps, link speed/duplex, frame loopback, CRC, backpressure and overflow handling. RP2040 owns lwIP/network services; SNTP, remote block storage and serial/management are optional later services. Network unavailable must not prevent local SD/Apple boot. No claim of tested throughput or physical link.
