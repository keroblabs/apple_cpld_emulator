; Test-only slot-1 ROM client for the production slot-7 write-protect path.
#define PRODOS_COMMAND  $42
#define PRODOS_UNIT     $43
#define PRODOS_BUFFER   $44
#define PRODOS_BLOCK    $46

        .org $C000
        CLD
        LDA #$02
        STA PRODOS_COMMAND
        LDA #$70
        STA PRODOS_UNIT
        LDA #$FF
        STA PRODOS_BLOCK
        LDA #$3F
        STA PRODOS_BLOCK+1
        LDA #$03
        STA PRODOS_BUFFER
        LDA #$15
        STA PRODOS_BUFFER+1
        JSR $C780
        STA $0312
        PHP
        PLA
        STA $0313
        LDA #$5A
        STA $0314
halt:
        JMP halt
