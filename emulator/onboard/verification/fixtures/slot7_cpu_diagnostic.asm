; CPU-executed RAM diagnostic client for the slot-7 HDD firmware.
; The test harness assembles this with embedded XA and loads it into RAM at
; $6000, keeping its full program inside ordinary main memory. It calls the
; production driver entry at C780, so all disk operations use
; the real 65C02, C0Fx mailbox, consolidated RTL and SPI controller path.

#define PRODOS_COMMAND  $42
#define PRODOS_UNIT     $43
#define PRODOS_BUFFER   $44
#define PRODOS_BLOCK    $46
#define DRIVER_ENTRY_PTR $03F0
#define DRIVER_UNIT      $03F2

        .org $6000
diag_entry:
        CLD

; STATUS for unit 0, dynamic 16-bit block count, and capability flags.
        LDA #$00
        STA PRODOS_COMMAND
        LDA DRIVER_UNIT
        STA PRODOS_UNIT
        JSR driver_call
        STA $0300
        STX $0301
        STY $0302
        PHP
        PLA
        STA $0303

; READ block 0 into a non-page-aligned buffer.
        LDA #$01
        STA PRODOS_COMMAND
        LDA #$00
        STA PRODOS_BLOCK
        STA PRODOS_BLOCK+1
        LDA #$01
        STA PRODOS_BUFFER
        LDA #$12
        STA PRODOS_BUFFER+1
        LDX #$5A
        LDY #$A5
        TSX
        STX $0318
        LDX #$5A
        LDY #$A5
        JSR driver_call
        STA $0304
        STX $0314
        STY $0315
        TSX
        STX $0319
        PHP
        PLA
        STA $0305

; Fill 512 bytes with two distinct page patterns, beginning at $1503.
        LDY #$00
        LDA #$A5
fill_first_page:
        STA $1503,Y
        INY
        BNE fill_first_page
        LDY #$00
        LDA #$5A
fill_second_page:
        STA $1603,Y
        INY
        BNE fill_second_page

; WRITE block $3FFF (last valid block) from $1503 on the disposable image.
        LDA #$02
        STA PRODOS_COMMAND
        LDA DRIVER_UNIT
        STA PRODOS_UNIT
        LDA #$FF
        STA PRODOS_BLOCK
        LDA #$3F
        STA PRODOS_BLOCK+1
        LDA #$03
        STA PRODOS_BUFFER
        LDA #$15
        STA PRODOS_BUFFER+1
        LDX #$69
        LDY #$96
        JSR driver_call
        STA $0306
        STX $0316
        STY $0317
        PHP
        PLA
        STA $0307

; READ the written block into a second nonaligned buffer for byte comparison.
        LDA #$01
        STA PRODOS_COMMAND
        LDA #$FF
        STA PRODOS_BLOCK
        LDA #$3F
        STA PRODOS_BLOCK+1
        LDA #$07
        STA PRODOS_BUFFER
        LDA #$18
        STA PRODOS_BUFFER+1
        JSR driver_call
        STA $0308
        PHP
        PLA
        STA $0309

; READ one past the end. The HDD service must return an I/O error.
        LDA #$01
        STA PRODOS_COMMAND
        LDA #$00
        STA PRODOS_BLOCK
        LDA #$40
        STA PRODOS_BLOCK+1
        LDA #$07
        STA PRODOS_BUFFER
        LDA #$1A
        STA PRODOS_BUFFER+1
        JSR driver_call
        STA $030A
        PHP
        PLA
        STA $030B

; A fully consumed out-of-range response must not poison the next operation.
        LDA #$00
        STA PRODOS_COMMAND
        LDA DRIVER_UNIT
        STA PRODOS_UNIT
        JSR driver_call
        STA $030C
        PHP
        PLA
        STA $030D

; Drive 2 in slot 7 is absent in HDD v1.
        LDA #$00
        STA PRODOS_COMMAND
        LDA DRIVER_UNIT
        ORA #$80
        STA PRODOS_UNIT
        JSR driver_call
        STA $030E
        PHP
        PLA
        STA $030F

; FORMAT is deliberately unsupported by the ProDOS block firmware.
        LDA #$03
        STA PRODOS_COMMAND
        LDA DRIVER_UNIT
        STA PRODOS_UNIT
        JSR driver_call
        STA $0310
        PHP
        PLA
        STA $0311

        LDA #$A5
        STA $0313
        JMP diag_halt
driver_call:
        JMP (DRIVER_ENTRY_PTR)
diag_halt:
        JMP diag_halt
