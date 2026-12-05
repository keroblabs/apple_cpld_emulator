; Direct 256-byte synthesised Boot ROM - executes at FF00.
; Only the six-byte overlay-release trampoline executes from SRAM.
        * = $FF00

boot_entry_point:
        SEI
        CLD
        LDX #$FF
        TXS

        BIT $C051          ; text mode
        BIT $C054          ; page 1
        STZ $C00C          ; 40 columns
        LDX #$00
print_message:
        LDA message,X
        ORA #$80
        STA $0400,X
        INX
        CPX #$0F
        BNE print_message
wait_key:
        BIT $C000
        BPL wait_key
        STZ $C010          ; acknowledge keyboard

        LDX #$05
copy_handoff:
        LDA boot_handoff,X
        STA $0800,X
        DEX
        BPL copy_handoff
        JMP $0800

; This position-independent routine must execute from MAIN SRAM.
boot_handoff:
        STZ $C046          ; release the overlay
        JMP ($FFFC)        ; original Apple reset vector

boot_failed:
        BRA boot_failed

message:
        .byt $42,$4F,$4F,$54,$20,$53,$54,$4F,$52,$41,$47,$45,$20,$4F,$4B

boot_end:
        .dsb $FFFA-boot_end,$00
        .word boot_failed
        .word boot_entry_point
        .word boot_failed
