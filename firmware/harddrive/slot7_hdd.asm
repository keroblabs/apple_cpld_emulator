; Slot 7 ProDOS block device, assembled by the embedded XA adapter.
; XA uses the C000 origin for the IOSEL page; the physical slot-7 address is
; C700, so IOSEL label calls add $0700. The C800 expansion is fixed-address.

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
#define TRANSPORT_LOCK  $A5
#define TRANSPORT_LOCK_INV $5A

#define ERR_IO          $27
#define ERR_NO_DEVICE   $28
#define ERR_WRITE_PROT  $2B

; The 65C02 begins at C700. These immediate operands are ProDOS' required
; C701/C703/C705 block-device signature bytes (20/00/03).
        .org $C000
boot_entry:
        LDX #$20
        LDY #$00
        LDX #$03
        CLD
        ; A cold Slot 7 boot is the firmware side of the coordinated
        ; controller restart and releases the persistent fail-closed guard.
        LDA #$00
        STA $3E
        STA $3F
        LDA #$70
        STA PRODOS_UNIT
        LDA #$00
        STA PRODOS_BLOCK
        STA PRODOS_BLOCK+1
        STA PRODOS_BUFFER
        LDA #$08
        STA PRODOS_BUFFER+1
        LDA #$01
        STA PRODOS_COMMAND
        JSR driver_entry+$0700
        BCS boot_failed
        LDX #$70
        JMP $0801
boot_failed:
        JMP boot_failed

; ProDOS finds the driver address from C7FF. This IOSEL trampoline calls the
; fixed C800 expansion code, returns to IOSEL, releases through CFFF, and only
; then returns to the ProDOS caller.
        .org $C040
driver_entry:
        JSR $C800
        PHP
        PHA
        LDA $CFFF
        PLA
        PLP
        RTS

; C7FC/C7FD = zero (dynamic count via STATUS), C7FE = one fixed, writable
; volume with STATUS/READ/WRITE and no FORMAT, C7FF = C740 low byte.
        .org $C0FC
        .word $0000
        .byte $07
        .byte driver_entry & $FF

; Everything below uses the fixed physical C800 expansion window.
        .org $C800
driver_body:
        CLD
        ; ProDOS disk drivers own $3A-$3F as scratch; these bytes are not
        ; restored by the MLI. $3E/$3F hold a two-byte lock only after an
        ; exchange becomes uncertain. A complete Slot 7 boot clears it.
        LDA $3E
        CMP #TRANSPORT_LOCK
        BNE check_unit
        LDA $3F
        CMP #TRANSPORT_LOCK_INV
        BNE check_unit
        JMP transport_locked
check_unit:
        LDA PRODOS_UNIT
        AND #$70
        CMP #$70
        BNE no_device
        LDA PRODOS_UNIT
        BMI no_device

        LDA PRODOS_COMMAND
        BEQ do_status
        CMP #$01
        BEQ do_read
        CMP #$02
        BEQ do_write
        JMP io_error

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
        LDA $3E
        BEQ status_response_ok
        JMP map_response_error
status_response_ok:
        LDA $3F
        BNE status_io_error
        LDA $3D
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
        LDA $3E
        BEQ read_response_ok
        JMP map_response_error
read_response_ok:
        LDA $3F
        CMP #$02
        BNE read_io_error
        LDA $3D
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
        LDA $3E
        BEQ write_response_ok
        JMP map_response_error
write_response_ok:
        LDA $3F
        ORA $3D
        BNE write_io_error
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
        STA $3E
        JSR rx_byte
        BCS receive_header_failed
        STA $3F
        JSR rx_byte
        BCS receive_header_failed
        STA $3D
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
        LDA $3F
        ORA $3D
        BNE transport_fault
        LDA $3E
        CMP #$01
        BEQ map_no_device
        CMP #$04
        BEQ map_write_protected
        CMP #$02
        BEQ io_error
        CMP #$03
        BEQ io_error
        CMP #$05
        BEQ io_error
        JMP transport_fault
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
; the single-byte mailbox may still contain part of the prior transaction.
; Return an error now and reject later calls before another opcode can be sent.
transport_fault:
        LDA #TRANSPORT_LOCK
        STA $3E
        LDA #TRANSPORT_LOCK_INV
        STA $3F
transport_locked:
        LDA #ERR_IO
        SEC
        RTS
