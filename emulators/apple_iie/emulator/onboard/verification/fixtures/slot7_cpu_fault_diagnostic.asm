; Test-only CPU client for the Slot 7 transport fail-closed policy.
; The harness first interrupts a WRITE after a short request prefix, then
; stalls a READ after its response header. The last entry checks that another
; invocation sends no opcode while IOMEM remains faulted.

#define PRODOS_COMMAND  $42
#define PRODOS_UNIT     $43
#define PRODOS_BUFFER   $44
#define PRODOS_BLOCK    $46
#define DRIVER_ENTRY_PTR $03F0
#define DRIVER_UNIT      $03F2
#define DRIVER_RAW_SLOT  $03F3

        .org $6000
fault_first_entry:
        CLD
        LDA #$02
        STA PRODOS_COMMAND
        LDA DRIVER_UNIT
        STA PRODOS_UNIT
        LDA #$00
        STA PRODOS_BLOCK
        STA PRODOS_BLOCK+1
        STA PRODOS_BUFFER
        LDA #$10
        STA PRODOS_BUFFER+1
        JSR fault_driver_call
        STA $0320
        PHP
        PLA
        STA $0321
        LDA #$A5
        STA $0322
fault_first_halt:
        JMP fault_first_halt

        .org $6060
fault_stalled_read_entry:
        CLD
        LDA #$01
        STA PRODOS_COMMAND
        LDA DRIVER_UNIT
        STA PRODOS_UNIT
        LDA #$00
        STA PRODOS_BLOCK
        STA PRODOS_BLOCK+1
        STA PRODOS_BUFFER
        LDA #$10
        STA PRODOS_BUFFER+1
        JSR fault_driver_call
        STA $0330
        PHP
        PLA
        STA $0331
        LDA #$5A
        STA $0332
fault_stalled_read_halt:
        JMP fault_stalled_read_halt

        .org $60A0
fault_repeat_entry:
        CLD
        ; Simulate intervening ProDOS/clock-driver use of shared $3A-$3F.
        LDA #$16
        STA $3A
        LDA #$27
        STA $3B
        LDA #$38
        STA $3C
        LDA #$49
        STA $3D
        LDA #$5A
        STA $3E
        LDA #$6B
        STA $3F
        LDA #$00
        STA PRODOS_COMMAND
        LDA DRIVER_UNIT
        STA PRODOS_UNIT
        JSR fault_driver_call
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

; Call through a test parameter so this exact client can target C780 or C480.
fault_driver_call:
        JMP (DRIVER_ENTRY_PTR)

; Enter with 80STORE, RAMRD, RAMWRT and PAGE2 set to AUX/PAGE2. Production
; must inspect MAIN state, then restore all four caller soft switches.
        .org $6120
fault_aux_mapping_entry:
        CLD
        LDX DRIVER_RAW_SLOT
        LDA DRIVER_UNIT
        STA PRODOS_UNIT
        LDA #$00
        STA PRODOS_COMMAND
        STZ $C001
        STZ $C003
        STZ $C005
        STZ $C055
        ; This AUX/PAGE2 case cannot fetch a RAM-resident indirect target from
        ; MAIN zero page while RAMRD selects AUX. Dispatch by the slot captured
        ; before the mapping change and call the real IOSEL entry directly.
        CPX #$04
        BEQ fault_aux_mapping_slot4
        JSR $C780
        BRA fault_aux_mapping_returned
fault_aux_mapping_slot4:
        JSR $C480
fault_aux_mapping_returned:
        STA $0350
        PHP
        PLA
        STA $0351
        LDA $C018
        STA $0352
        LDA $C013
        STA $0353
        LDA $C014
        STA $0354
        LDA $C01C
        STA $0355
        ; Restore standard monitor MAIN/PAGE1 state for the next fixture.
        STZ $C000
        STZ $C002
        STZ $C004
        STZ $C054
        LDA #$A7
        STA $0357
fault_aux_mapping_halt:
        JMP fault_aux_mapping_halt

; Verification-only stand-in for the monitor recovery command; the harness
; supplies detected raw slot n in $03F3 after coordinated reset.
        .org $6180
fault_monitor_clear_entry:
        LDX DRIVER_RAW_SLOT
        LDA #$00
        STA $0478,X
        LDA #$FF
        STA $04F8,X
        LDA #$A6
        STA $035F
fault_monitor_clear_halt:
        JMP fault_monitor_clear_halt

; Invoke the independently callable driver with another slot's unit byte.
        .org $61A0
fault_wrong_unit_entry:
        LDA #$00
        STA PRODOS_COMMAND
        LDX DRIVER_RAW_SLOT
        TXA
        ASL
        ASL
        ASL
        ASL
        EOR #$10
        STA PRODOS_UNIT
        JSR fault_driver_call
        STA $0360
        PHP
        PLA
        STA $0361
        LDA #$A8
        STA $0362
fault_wrong_unit_halt:
        JMP fault_wrong_unit_halt
