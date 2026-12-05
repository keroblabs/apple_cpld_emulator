; Temporary Stage 1 diagnostic, NOT the production IOMEM downloader.
; Executed from MAIN SRAM after the permanent bootstrap copies 256 bytes.
        .org $0800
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
        STZ $C046          ; POC-only overlay release (write any value)
        JMP ($FFFC)        ; original parallel Apple ROM vector
message:
        .byt $42,$4F,$4F,$54,$20,$53,$54,$4F,$52,$41,$47,$45,$20,$4F,$4B
