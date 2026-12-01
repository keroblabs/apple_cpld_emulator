; Slot-independent ProDOS block device, assembled by the embedded XA adapter.
; XA uses $C000 as the logical IOSEL origin; the Apple IIe supplies the
; physical Cn00 page. All absolute expansion/mailbox/system addresses below
; are common addresses. The source loader's table chooses the default slot.

#define HDD_TX_PORT     $C0F1
#define HDD_RX_PORT     $C0F2
#define HDD_RX_STATUS   $C0F3
#define HDD_TX_STATUS   $C0F1
#define PRODOS_COMMAND  $42
#define PRODOS_UNIT     $43
#define PRODOS_BUFFER   $44
#define PRODOS_BLOCK    $46

#define HDD_CMD_STATUS  $40
#define HDD_CMD_READ    $41
#define HDD_CMD_WRITE   $42
#define HDD_ACK         $60
#define SCREEN_HOLE_STATE_LO $0478
#define SCREEN_HOLE_STATE_HI $04F8
#define SCREEN_HOLE_CLEAR_LO $00
#define SCREEN_HOLE_CLEAR_HI $FF
#define SCREEN_HOLE_LOCK_LO  $A5
#define SCREEN_HOLE_LOCK_HI  $5A
#define APPLE_RESET_LO       $03F2
#define APPLE_RESET_HI       $03F3
#define APPLE_POWERUP_BYTE   $03F4
#define APPLE_POWERUP_VALUE  $45
#define APPLE_BASIC_RESET_HI $E0
#define APPLE_BASIC_WARM_LO  $03

#define ERR_IO          $27
#define ERR_NO_DEVICE   $28
#define ERR_WRITE_PROT  $2B

; The 65C02 begins at Cn00. These immediate operands are ProDOS' required
; Cn01/Cn03/Cn05 block-device signature bytes (20/00/03).
        .org $C000
boot_entry:
        LDX #$20
        LDY #$00
        LDX #$03
        ; Apple II autostart checks $Cn07=$3C before the ProDOS signature.
        ; Use an immediate operand here so the signature does not alter ZP.
        LDA #$3C
        CLD

        ; $FF58 is a fixed Apple ROM RTS. Its return address remains at
        ; $0100,X after RTS; read the high byte while executing in Cn00.
        ; Interrupts are masked during the stack inspection. Four shifts
        ; produce the ProDOS/I/O displacement n0; preserve raw n in $3A.
        PHP
        SEI
        JSR $FF58
        TSX
        LDA $0100,X
        CMP #$C1
        BCC boot_invalid_slot
        CMP #$C8
        BCS boot_invalid_slot
        AND #$0F
        BEQ boot_invalid_slot
        CMP #$03
        BEQ boot_invalid_slot
        STA $3A
        ASL
        ASL
        ASL
        ASL
        TAX
        STX $3B
        PLP
        ; The Apple IIe autostart ROM writes E000/45 to $03F2-$03F4 before
        ; scanning card ROMs on power-up. Initialize slot-owned state only in
        ; this cold-start window. Warm PR#n entries retain the fault lock.
        LDA $3A
        STA $3F
        JSR cold_start_state_init
        ; The initializer uses $3A/$3D/$3E as screen-hole scratch. Restore the
        ; detected raw slot for driver_body, which copies $3A into $3F.
        LDA $3F
        STA $3A
        LDA $3B
        STA PRODOS_UNIT
        LDA #$00
        STA PRODOS_BLOCK
        STA PRODOS_BLOCK+1
        STA PRODOS_BUFFER
        LDA #$08
        STA PRODOS_BUFFER+1
        LDA #$01
        STA PRODOS_COMMAND
        ; Keep the detected n0 on the stack across the common expansion call;
        ; ProDOS expects it in X when the boot sector starts at $0801.
        LDA $3B
        PHA
        JSR $C800
        PHP
        PHA
        LDA $CFFF
        PLA
        PLP
        BCS boot_failed
        PLA
        TAX
        JMP $0801
boot_failed:
        BRA boot_failed
boot_invalid_slot:
        PLP
        BRA boot_failed

; ProDOS finds the driver address from CnFF. This IOSEL trampoline calls the
; fixed C800 expansion code, returns to IOSEL, releases through CFFF, and only
; then returns to the ProDOS caller. Register and status preservation protects
; READ/WRITE inputs while runtime slot detection uses X and the stack.
        .org $C080
driver_entry:
        PHP
        PHA
        PHX
        PHY
        PHP
        SEI
        JSR $FF58
        TSX
        LDA $0100,X
        CMP #$C1
        BCC driver_bad_slot
        CMP #$C8
        BCS driver_bad_slot
        AND #$0F
        BEQ driver_bad_slot
        CMP #$03
        BEQ driver_bad_slot
        STA $3A
        ASL
        ASL
        ASL
        ASL
        TAX
        STX $3B
        PLP
        PLY
        PLX
        PLA
        PLP
        JSR $C800
        PHP
        PHA
        LDA $CFFF
        PLA
        PLP
        RTS
driver_bad_slot:
        PLP
        PLY
        PLX
        PLA
        PLP
        LDA #ERR_NO_DEVICE
        SEC
        RTS

; CnFC/CnFD = zero (dynamic count via STATUS), CnFE = one fixed, writable
; volume with STATUS/READ/WRITE and no FORMAT, CnFF = Cn80 low byte.
        .org $C0FC
        .word $0000
        .byte $07
        .byte driver_entry & $FF

; Everything below uses the fixed physical C800 expansion window. $3F is the
; transient detected raw slot; $3B is n<<4 until the request is validated.
        .org $C800
driver_body:
        CLD
        ; The IOSEL entry detected slot n and passed n in $3A and n<<4 in
        ; $3B. Persist an initialized two-byte state in canonical MAIN-bank
        ; screen holes $0478+n / $04F8+n. Only 00/FF is unlocked; every other
        ; value pair fails closed. Never persist shared ProDOS $3A-$3F scratch.
        LDA $3A
        STA $3F
        LDA PRODOS_UNIT
        AND #$70
        CMP $3B
        BNE no_device
        LDA PRODOS_UNIT
        BMI no_device

        LDA PRODOS_COMMAND
        BEQ begin_status
        CMP #$01
        BEQ begin_read
        CMP #$02
        BEQ begin_write
        JMP io_error

begin_status:
        JSR transport_begin
        BCC status_started
        JMP transport_locked
status_started:
        JMP do_status
begin_read:
        JSR transport_begin
        BCC read_started
        JMP transport_locked
read_started:
        JMP do_read
begin_write:
        JSR transport_begin
        BCC write_started
        JMP transport_locked
write_started:
        JMP do_write

no_device:
        LDA #ERR_NO_DEVICE
        SEC
        RTS

do_status:
        LDA #HDD_CMD_STATUS
        JSR send_command
        BCS status_io_error
        LDA #$00
        JSR tx_byte
        BCS status_io_error
        JSR receive_header
        BCS status_io_error
        LDA $3D
        BEQ status_response_ok
        JMP map_response_error
status_response_ok:
        LDA $3E
        BNE status_io_error
        LDA $3A
        CMP #$03
        BNE status_io_error
        JSR rx_byte
        BCS status_io_error
        STA $3B
        JSR rx_byte
        BCS status_io_error
        STA $3C
        JSR rx_byte
        BCS status_io_error
        AND #$FE
        BNE status_io_error
        LDX $3B
        LDY $3C
        LDA #$00
        JSR transport_end
        LDA #$00
        CLC
        RTS
status_io_error:
        JMP transport_fault

do_read:
        TXA
        PHA
        TYA
        PHA
        JSR read_block
        BCC read_success
        STA $3A
        PLA
        TAY
        PLA
        TAX
        LDA $3A
        SEC
        RTS
read_success:
        PLA
        TAY
        PLA
        TAX
        LDA #$00
        CLC
        RTS

do_write:
        TXA
        PHA
        TYA
        PHA
        JSR write_block
        BCC write_success
        STA $3A
        PLA
        TAY
        PLA
        TAX
        LDA $3A
        SEC
        RTS
write_success:
        PLA
        TAY
        PLA
        TAX
        LDA #$00
        CLC
        RTS

read_block:
        LDA #HDD_CMD_READ
        JSR send_command
        BCS read_io_error
        LDA #$00
        JSR tx_byte
        BCS read_io_error
        LDA PRODOS_BLOCK
        JSR tx_byte
        BCS read_io_error
        LDA PRODOS_BLOCK+1
        JSR tx_byte
        BCS read_io_error
        JSR receive_header
        BCS read_io_error
        LDA $3D
        BEQ read_response_ok
        JMP map_response_error
read_response_ok:
        LDA $3E
        CMP #$02
        BNE read_io_error
        LDA $3A
        BNE read_io_error

        LDA PRODOS_BUFFER
        STA $3B
        LDA PRODOS_BUFFER+1
        STA $3C
        LDA #$02
        STA $3D
        LDY #$00
read_data_loop:
        JSR rx_byte
        BCS read_io_error
        STA ($3B),Y
        INY
        BNE read_data_loop
        INC $3C
        DEC $3D
        BNE read_data_loop
        LDA #$00
        JSR transport_end
        LDA #$00
        CLC
        RTS
read_io_error:
        JMP transport_fault

write_block:
        LDA #HDD_CMD_WRITE
        JSR send_command
        BCS write_io_error
        LDA #$00
        JSR tx_byte
        BCS write_io_error
        LDA PRODOS_BLOCK
        JSR tx_byte
        BCS write_io_error
        LDA PRODOS_BLOCK+1
        JSR tx_byte
        BCS write_io_error
        LDA PRODOS_BUFFER
        STA $3B
        LDA PRODOS_BUFFER+1
        STA $3C
        LDA #$02
        STA $3D
        LDY #$00
write_data_loop:
        LDA ($3B),Y
        JSR tx_byte
        BCS write_io_error
        INY
        BNE write_data_loop
        INC $3C
        DEC $3D
        BNE write_data_loop
        JSR receive_header
        BCS write_io_error
        LDA $3D
        BEQ write_response_ok
        JMP map_response_error
write_response_ok:
        LDA $3E
        ORA $3A
        BNE write_io_error
        LDA #$00
        JSR transport_end
        LDA #$00
        CLC
        RTS
write_io_error:
        JMP transport_fault

; Send opcode, then require the accepted HDD v1 60 ACK before parameters.
; Carry is set on transport timeout or an invalid ACK.
send_command:
        JSR tx_byte
        BCS send_command_failed
        JSR rx_byte
        BCS send_command_failed
        CMP #HDD_ACK
        BNE send_command_failed
        CLC
        RTS
send_command_failed:
        SEC
        RTS

; Response is status, length high, length low. The protocol uses a 16-bit
; big-endian payload length; block number and count remain little-endian.
receive_header:
        JSR rx_byte
        BCS receive_header_failed
        STA $3D
        JSR rx_byte
        BCS receive_header_failed
        STA $3E
        JSR rx_byte
        BCS receive_header_failed
        STA $3A
        CLC
        RTS
receive_header_failed:
        SEC
        RTS

; One-byte mailbox send with a bounded 8,192-poll budget for both space and
; consumption. The busy loop costs about 11 CPU cycles per poll, so this
; remains below the IOMEM controller's 100,000 service-cycle phase deadline.
; Y is preserved for the caller's buffer loop; A is preserved in $3A while
; polling.
tx_byte:
        STA $3A
        PHY
        LDX #$00
        LDY #$20
tx_wait_space:
        LDA HDD_TX_STATUS
        BPL tx_write_byte
        DEX
        BNE tx_wait_space
        DEY
        BNE tx_wait_space
        PLY
        SEC
        RTS
tx_write_byte:
        LDA $3A
        STA HDD_TX_PORT
        LDX #$00
        LDY #$20
tx_wait_consumed:
        LDA HDD_TX_STATUS
        BPL tx_complete
        DEX
        BNE tx_wait_consumed
        DEY
        BNE tx_wait_consumed
        PLY
        SEC
        RTS
tx_complete:
        PLY
        CLC
        RTS

; One-byte mailbox receive with the same bounded budget; reading C0F2
; acknowledges it. Y remains the caller's page-crossing index.
rx_byte:
        PHY
        LDX #$00
        LDY #$20
rx_wait_pending:
        LDA HDD_RX_STATUS
        BMI rx_read_byte
        DEX
        BNE rx_wait_pending
        DEY
        BNE rx_wait_pending
        PLY
        SEC
        RTS
rx_read_byte:
        LDA HDD_RX_PORT
        PLY
        CLC
        RTS

map_response_error:
        ; Error replies are completely consumed only when their advertised
        ; payload is empty, as required by HDD v1.
        LDA $3E
        ORA $3A
        BNE transport_fault
        LDA $3D
        CMP #$01
        BCC transport_fault
        CMP #$06
        BCS transport_fault
        ; A valid, fully-consumed HDD v1 error is safe to retry. Release the
        ; slot's latch, then return the established ProDOS error mapping.
        LDA $3D
        PHA
        LDA #$00
        JSR transport_end
        PLA
        CMP #$01
        BEQ map_no_device
        CMP #$04
        BEQ map_write_protected
        JMP io_error
map_no_device:
        LDA #ERR_NO_DEVICE
        SEC
        RTS
map_write_protected:
        LDA #ERR_WRITE_PROT
        SEC
        RTS

io_error:
        LDA #ERR_IO
        SEC
        RTS

; A timeout, invalid ACK, incomplete header/payload, or malformed length means
; the shared mailbox may still contain part of the prior transaction. The
; latch was set before the first opcode, so it remains set on every fault.
transport_fault:
transport_locked:
        LDA #ERR_IO
        SEC
        RTS

; Begin only when the persistent slot-owned pair is clear. $3F always holds
; the detected raw slot; $3A-$3E are transient and may be reused by any later
; ProDOS call. Each two-byte transition fails closed when interrupted.
transport_begin:
        LDA #<SCREEN_HOLE_STATE_LO
        STA $3D
        LDA #>SCREEN_HOLE_STATE_LO
        STA $3E
        JSR screen_hole_get
        LDA $3D
        BNE transport_begin_locked
        LDA #<SCREEN_HOLE_STATE_HI
        STA $3D
        LDA #>SCREEN_HOLE_STATE_HI
        STA $3E
        JSR screen_hole_get
        LDA $3D
        CMP #SCREEN_HOLE_CLEAR_HI
        BNE transport_begin_locked
        LDA #<SCREEN_HOLE_STATE_LO
        STA $3D
        LDA #>SCREEN_HOLE_STATE_LO
        STA $3E
        LDA #SCREEN_HOLE_LOCK_LO
        JSR screen_hole_set
        LDA #<SCREEN_HOLE_STATE_HI
        STA $3D
        LDA #>SCREEN_HOLE_STATE_HI
        STA $3E
        LDA #SCREEN_HOLE_LOCK_HI
        JSR screen_hole_set
        CLC
        RTS
transport_begin_locked:
        SEC
        RTS

transport_end:
        ; Clear the low byte first; if interrupted the mixed pair is invalid
        ; and therefore remains locked. The final $00/$FF write completes the
        ; state transition only after the protocol response was fully consumed.
        LDA #<SCREEN_HOLE_STATE_LO
        STA $3D
        LDA #>SCREEN_HOLE_STATE_LO
        STA $3E
        LDA #SCREEN_HOLE_CLEAR_LO
        JSR screen_hole_set
        LDA #<SCREEN_HOLE_STATE_HI
        STA $3D
        LDA #>SCREEN_HOLE_STATE_HI
        STA $3E
        LDA #SCREEN_HOLE_CLEAR_HI
        JMP screen_hole_set

; Access a selected page-one screen-hole address via ($3D),Y. Callers set the
; common base to $0478 or $04F8 and this helper adds detected raw slot n in Y.
; MAIN/PAGE1 mapping is forced only for the byte access, then caller state is
; restored. $3D receives the loaded value; $3E remains transient pointer state.
screen_hole_get:
        PHA
        PHX
        PHY
        PHP
        SEI
        LDA $C018
        PHA
        LDA $C013
        PHA
        LDA $C014
        PHA
        LDA $C01C
        PHA
        STZ $C000
        STZ $C002
        STZ $C004
        LDX $3F
        TXA
        TAY
        LDA ($3D),Y
        STA $3D
        PLA
        BMI screen_get_page2_on
        STZ $C054
        BRA screen_get_ramwrt
screen_get_page2_on:
        STZ $C055
screen_get_ramwrt:
        PLA
        BMI screen_get_ramwrt_on
        STZ $C004
        BRA screen_get_ramrd
screen_get_ramwrt_on:
        STZ $C005
screen_get_ramrd:
        PLA
        BMI screen_get_ramrd_on
        STZ $C002
        BRA screen_get_80store
screen_get_ramrd_on:
        STZ $C003
screen_get_80store:
        PLA
        BMI screen_get_80store_on
        STZ $C000
        BRA screen_get_restore
screen_get_80store_on:
        STZ $C001
screen_get_restore:
        PLP
        PLY
        PLX
        PLA
        RTS

screen_hole_set:
        STA $3A
        PHA
        PHX
        PHY
        PHP
        SEI
        LDA $C018
        PHA
        LDA $C013
        PHA
        LDA $C014
        PHA
        LDA $C01C
        PHA
        STZ $C000
        STZ $C002
        STZ $C004
        LDX $3F
        TXA
        TAY
        LDA $3A
        STA ($3D),Y
        PLA
        BMI screen_set_page2_on
        STZ $C054
        BRA screen_set_ramwrt
screen_set_page2_on:
        STZ $C055
screen_set_ramwrt:
        PLA
        BMI screen_set_ramwrt_on
        STZ $C004
        BRA screen_set_ramrd
screen_set_ramwrt_on:
        STZ $C005
screen_set_ramrd:
        PLA
        BMI screen_set_ramrd_on
        STZ $C002
        BRA screen_set_80store
screen_set_ramrd_on:
        STZ $C003
screen_set_80store:
        PLA
        BMI screen_set_80store_on
        STZ $C000
        BRA screen_set_restore
screen_set_80store_on:
        STZ $C001
screen_set_restore:
        PLP
        PLY
        PLX
        PLA
        RTS

; Apple IIe cold-start state setup. The monitor's reset handler sets the
; Applesoft reset vector to $E000 with its $45 validity byte before scanning
; Cn07/Cn01/Cn03/Cn05. A genuine cold-start entry gets a coordinated machine
; power-up session and may initialize arbitrary RAM-resident screen holes;
; ordinary PR#n calls and warm resets do not match this signature. If the
; Open-Apple key is held, the monitor is performing a forced cold reset, not
; a power cycle, so preserve the fail-closed state.
cold_start_state_init:
        LDA APPLE_RESET_LO
        BNE cold_start_state_done
        LDA APPLE_RESET_HI
        CMP #APPLE_BASIC_RESET_HI
        BNE cold_start_state_done
        LDA APPLE_POWERUP_BYTE
        CMP #APPLE_POWERUP_VALUE
        BNE cold_start_state_done
        LDA $C061
        BMI cold_start_mark_consumed

        ; The real power-on path resets the Apple and shared transport
        ; together. Set the low state byte first and the clear signature last.
        LDA #<SCREEN_HOLE_STATE_LO
        STA $3D
        LDA #>SCREEN_HOLE_STATE_LO
        STA $3E
        LDA #SCREEN_HOLE_CLEAR_LO
        JSR screen_hole_set
        LDA #<SCREEN_HOLE_STATE_HI
        STA $3D
        LDA #>SCREEN_HOLE_STATE_HI
        STA $3E
        LDA #SCREEN_HOLE_CLEAR_HI
        JSR screen_hole_set
cold_start_mark_consumed:
        ; Consume the cold-start marker so a fault followed by warm PR#n cannot
        ; clear the lock. E003 is Apple's standard Applesoft warm-start vector;
        ; ProDOS may replace it with its own reset handler during startup.
        LDA #APPLE_BASIC_WARM_LO
        STA APPLE_RESET_LO
cold_start_state_done:
        RTS
