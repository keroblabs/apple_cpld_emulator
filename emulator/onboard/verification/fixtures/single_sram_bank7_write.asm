
        .org $0000
entry:
        CLD
        LDA #$00
        STA $C000
        LDA #$01
        STA $C005
        STA $C009
        LDA #$06
        STA $C073

        LDA #$00
        STA $F0
        LDA #$02
        STA $F1
        STA $F2
        LDX #$BE
ram_page:
        LDY #$00
ram_byte:
        TYA
        EOR $F2
        STA ($F0),Y
        INY
        BNE ram_byte
        INC $F1
        INC $F2
        DEX
        BNE ram_page

        LDA #$00
        STA $C089
        STA $C089
        STA $F0
        LDA #$D0
        STA $F1
        STA $F2
        LDX #$10
lc_bank1_page:
        LDY #$00
lc_bank1_byte:
        TYA
        EOR $F2
        STA ($F0),Y
        INY
        BNE lc_bank1_byte
        INC $F1
        INC $F2
        DEX
        BNE lc_bank1_page

        LDA #$00
        STA $C081
        STA $C081
        STA $F0
        LDA #$D0
        STA $F1
        STA $F2
        LDX #$10
lc_bank2_page:
        LDY #$00
lc_bank2_byte:
        TYA
        EOR $F2
        STA ($F0),Y
        INY
        BNE lc_bank2_byte
        INC $F1
        INC $F2
        DEX
        BNE lc_bank2_page

        LDA #$00
        STA $F0
        LDA #$E0
        STA $F1
        STA $F2
        LDX #$20
lc_upper_page:
        LDY #$00
lc_upper_byte:
        TYA
        EOR $F2
        STA ($F0),Y
        INY
        BNE lc_upper_byte
        INC $F1
        INC $F2
        DEX
        BNE lc_upper_page

        LDX #$00
zp_page0:
        TXA
        STA $0000,X
        INX
        BNE zp_page0
        LDX #$00
zp_page1:
        TXA
        EOR #$01
        STA $0100,X
        INX
        BNE zp_page1

        LDA #$00
        STA $0000
        LDA #$FF
        STA $01FF
        LDA #$01
        STA $0200
        LDA #$02
        STA $0FFF
        LDA #$04
        STA $1000
        LDA #$08
        STA $BFFF
        LDA #$00
        STA $C089
        STA $C089
        LDA #$10
        STA $D000
        LDA #$20
        STA $DFFF
        LDA #$00
        STA $C081
        STA $C081
        LDA #$40
        STA $D000
        LDA #$80
        STA $DFFF
        LDA #$01
        STA $E000
        LDA #$80
        STA $FEFF
        LDA #$AA
        STA $FF00
        LDA #$00
        STA $FFFA
        LDA #$FF
        STA $FFFB
        LDA #$01
        STA $FFFC
        LDA #$02
        STA $FFFD
        LDA #$04
        STA $FFFE
        LDA #$08
        STA $FFFF

        LDA $FFFC

        LDA #$00
        STA $C082
        STA $C082
        LDA #$55
        STA $D123

        STA $C004
        LDA #$5A
        STA $02FE
        STA $C046

        LDA #$00
        STA $C081
        STA $C081
        LDA #$AA
        STA $D123
        LDA #$01
        STA $C005
        LDA #$BB
        STA $0200
        LDA #$07
        STA $C073
        LDA #$CC
        STA $0201
        STA $C004
        LDA #$A5
        STA $02FE
halt:
        BRA halt
