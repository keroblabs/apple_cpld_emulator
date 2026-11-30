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
        LDA #ERR_IO
        SEC
        RTS

do_read:
        TXA
        PHA
        TYA
        PHA
        JSR read_block
        BCC read_success
        STA $3F
        PLA
        TAY
        PLA
        TAX
        LDA $3F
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
        STA $3F
        PLA
        TAY
        PLA
        TAX
        LDA $3F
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
        LDA #ERR_IO
        SEC
        RTS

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
        LDA #ERR_IO
        SEC
        RTS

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

; One-byte mailbox send with a bounded wait for both space and consumption.
; A is preserved in $3A while the pending bit is polled.
tx_byte:
        STA $3A
        LDX #$00
tx_wait_space:
        LDA HDD_TX_STATUS
        BPL tx_write_byte
        DEX
        BNE tx_wait_space
        SEC
        RTS
tx_write_byte:
        LDA $3A
        STA HDD_TX_PORT
        LDX #$00
tx_wait_consumed:
        LDA HDD_TX_STATUS
        BPL tx_complete
        DEX
        BNE tx_wait_consumed
        SEC
        RTS
tx_complete:
        CLC
        RTS

; One-byte mailbox receive with a bounded wait; reading C0F2 acknowledges it.
rx_byte:
        LDX #$00
rx_wait_pending:
        LDA HDD_RX_STATUS
        BMI rx_read_byte
        DEX
        BNE rx_wait_pending
        SEC
        RTS
rx_read_byte:
        LDA HDD_RX_PORT
        CLC
        RTS

map_response_error:
        LDA $3E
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
