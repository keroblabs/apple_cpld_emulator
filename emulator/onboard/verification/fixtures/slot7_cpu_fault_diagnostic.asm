; Test-only CPU client for the Slot 7 transport fail-closed policy.
; The harness first interrupts a WRITE after a short request prefix, then
; stalls a READ after its response header. The last entry checks that another
; invocation sends no opcode while IOMEM remains faulted.

#define PRODOS_COMMAND  $42
#define PRODOS_UNIT     $43
#define PRODOS_BUFFER   $44
#define PRODOS_BLOCK    $46

        .org $C000
fault_first_entry:
        CLD
        LDA #$02
        STA PRODOS_COMMAND
        LDA #$70
        STA PRODOS_UNIT
        LDA #$00
        STA PRODOS_BLOCK
        STA PRODOS_BLOCK+1
        STA PRODOS_BUFFER
        LDA #$10
        STA PRODOS_BUFFER+1
        JSR $C740
        STA $0320
        PHP
        PLA
        STA $0321
        LDA #$A5
        STA $0322
fault_first_halt:
        JMP fault_first_halt

        .org $C060
fault_stalled_read_entry:
        CLD
        LDA #$01
        STA PRODOS_COMMAND
        LDA #$70
        STA PRODOS_UNIT
        LDA #$00
        STA PRODOS_BLOCK
        STA PRODOS_BLOCK+1
        STA PRODOS_BUFFER
        LDA #$10
        STA PRODOS_BUFFER+1
        JSR $C740
        STA $0330
        PHP
        PLA
        STA $0331
        LDA #$5A
        STA $0332
fault_stalled_read_halt:
        JMP fault_stalled_read_halt

        .org $C0A0
fault_repeat_entry:
        CLD
        LDA #$00
        STA PRODOS_COMMAND
        LDA #$70
        STA PRODOS_UNIT
        JSR $C740
        STA $0323
        PHP
        PLA
        STA $0324
        LDA $C0F1
        AND #$80
        STA $0325
        LDA #$5A
        STA $0326
fault_repeat_halt:
        JMP fault_repeat_halt
