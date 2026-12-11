; Synthesised 64-byte bootstrap: request Stage 1 and place it in MAIN SRAM.
; The image includes its NMI, RESET and IRQ vectors at $FFFA-$FFFF.

        * = $FFC0

stage0_entry_point:
        SEI
        CLD
        LDX #$FF
        TXS

        LDA #$11
        STA $C0F1          ; request BOOT_STAGE1

        JSR receive_byte
        CMP #$60
        BNE boot_failed

        JSR receive_byte
        BNE boot_failed   ; success status must be zero

        JSR receive_byte
        CMP #$01           ; big-endian length must be $0100
        BNE boot_failed

        JSR receive_byte
        BNE boot_failed

        INX                ; wrap $FF to destination offset zero
load_stage1:
        JSR receive_byte
        STA $0800,X
        INX
        BNE load_stage1

        JMP $0800

receive_byte:
wait_byte:
        BIT $C0F3          ; wait for actual mailbox RX-ready
        BPL wait_byte
        LDA $C0F2
        RTS

boot_failed:
        BRA boot_failed   ; keep the synthesised overlay active

        .word boot_failed ; NMI
        .word stage0_entry_point ; RESET
        .word boot_failed ; IRQ/BRK
