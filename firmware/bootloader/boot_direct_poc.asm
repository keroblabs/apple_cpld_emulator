; Direct 256-byte ROM proof of concept, reset entry in its upper half.
; The generator places the existing RAM-linked diagnostic in the lower half.
; Copy the complete ROM page using CPU bus cycles, then execute it in RAM.
        * = $FF80

boot_entry_point:
        SEI
        CLD
        LDX #$00
boot_copy:
        LDA $FF00,X
        STA $0800,X
        INX
        BNE boot_copy
        JMP $0800

boot_failed:
        BRA boot_failed

boot_end:
        .dsb $FFFA-boot_end,$00
        .word boot_failed
        .word boot_entry_point
        .word boot_failed
