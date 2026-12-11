# Configuration and boot

Core sheet 4 U7 N25Q128A, 128 Mbit (16 MiB). ASx1 strap diagram 10011, PS 10001 (MSEL[4:0]); JP2 mode selection, JP3 passive serial header, J1 JTAG, SW3 nCONFIG. Verify actual jumper position and programmer/device suffix before operations. Preserve known-good recovery bitstream; first FPGA bring-up via volatile JTAG .sof, only program flash after validation. Dedicated configuration flash is not ordinary user SPI flash: reserve configuration image space, consult device AS user-mode access mechanism, verify erase/program ranges and avoid overwriting bitstream. No final flash partition chosen.

Daughter RP2040 W25Q16 2 MiB independent firmware flash, BOOTSEL/RUN/SWD; RP2040 JTAG header may be connected via external cable to core JTAG, not asserted as already wired. No dependence on USB powering board.

Apple ROM/slot firmware: retain existing verified two-stage MAX II bootstrap and source as reference. FPGA options: initialized block RAM, external SDRAM loading via RP2040, or controlled flash access; choose after import review. Do not remove existing firmware or change slot ABI. Initial block-RAM boot is proposed, not mandatory. CPU reset held until required ROM/memory and device interfaces ready; preserve bank 7 protection and cold boot verification.
