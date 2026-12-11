; Permanent W65C02 Stage 0: exactly 32 bytes, including vectors.
; Common to the eventual MAX II, Verilator and FPGA implementations.
#define UFM_CTRL     $C044
#define UFM_DATA     $C045
#define BOOT_ADDRESS $0800

        .org $FFE0
boot_entry_point:
        SEI
        CLD
        LDX #$00
        STX UFM_CTRL       ; any write starts the sequential stream
boot_copy:
        BIT UFM_CTRL
        BPL boot_copy
        LDA UFM_DATA
        STA BOOT_ADDRESS,X
        INX
        BNE boot_copy
        JMP BOOT_ADDRESS
boot_failed:
        BRA boot_failed
        .org $FFFA
        .word boot_failed
        .word boot_entry_point
        .word boot_failed
