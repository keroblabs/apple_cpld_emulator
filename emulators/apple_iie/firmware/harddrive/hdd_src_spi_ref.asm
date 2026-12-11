		.org $C000
		
		; disc id
		LDX   #$20
		LDY   #$00
		LDX   #$03
		STX   $3C
		
;-------------------------------------------
; Detect slot - not needed
;-------------------------------------------
		JSR   $FF58
		TSX   
		LDA   $0100,X
		ASL   
		ASL   
		ASL   
		ASL   
		STA   $2B
		TAX   
		
;-------------------------------------------
; Boot code
;-------------------------------------------

		LDA   #$0F
		STA   $42

		LDA   #$00
		STA   $43
		STA   $46
		STA   $47

		STA   $44

		LDA   #$08
		STA   $45

;-------------------------------------------
; Entry point
;-------------------------------------------
entry_point:

		LDA   $46						; get block number
		STA   $3A
		LDA   $47
		STA   $3B

		LDA   #$04 						; skip ROM space
		CLC 							; 0x04 will produce offset
		ADC   $3B 						; of 0x080000. Max flash
		STA   $3B 						; size is 16Mbytes. Max
										; HDD size is 15.5Mbytes
		CLC
		ROL   $3A
		ROL   $3B

		LDA   $43						; only unit 0 is supported
		AND   #$80
		CMP   #$80
		BEQ   _exit_io_error

		LDA   $42						; select command

		CMP   #$00
		BEQ   get_status

		CMP   #$01
		BEQ   read_block
		
		CMP   #$02
		BEQ   _exit_io_error
		
		CMP   #$0F
		BEQ   read_block

		CMP   #$03
		BEQ   _exit_ok
		
;-------------------------------------------
; Exit with I/O error
;-------------------------------------------
_exit_io_error:		
		LDA   #$27
		SEC   
		RTS   

;-------------------------------------------
; Exit with success
;-------------------------------------------
_exit_ok:
		LDA   #$00
		CLC   
		RTS   

;-------------------------------------------
; Get unit size
;-------------------------------------------
get_status:
		LDX   #$00
		LDY   #$7C
		BRA   _exit_ok

;-------------------------------------------
; Read 512 bytes block from SPI. Boot if
; it's boot mode
;-------------------------------------------
read_block:
		LDA   #$02						; select SPI CS address
		STA   $C049

		LDA   #$01						; select device
		STA   $C04A

		LDA   #$00 						; select SPI data address
		STA   $C049

		LDA   #$03						; SPI read command
		STA   $C04A		

		LDA   $3B						; send 3 bytes SPI address
		STA   $C04A
		LDA   $3A
		STA   $C04A
		LDA   #$00
		STA   $C04A

		LDA   $44						; get buffer address
		STA   $3A
		LDA   $45
		STA   $3B

		LDY   #$00 						; reset 256 counter

read_loop_01:							; loop first 256
		LDA   #$00
		STA   $C04A						; SPI transaction is done
										; under a 1MHz cycle   
		LDA   $C04A
		STA   ($3A),Y

		INY
		BNE   read_loop_01
		INC   $3B

read_loop_02:							; loop next 256
		LDA   #$00
		STA   $C04A						; SPI transaction is done 
										; under a 1MHz cycle   
		LDA   $C04A
		STA   ($3A),Y

		INY
		BNE   read_loop_02

deselect_spi:
		LDA   #$02						; select SPI CS address
		STA   $C049

		LDA   #$00						; select device
		STA   $C04A

		LDA   $42						; select command - boot jumps to $0801
		CMP   #$0F
		BNE   _exit_ok

boot_code:
		JMP   $0801

end_mem:
		nop
		
;-------------------------------------------
; Reserved to ProDOS
;-------------------------------------------		
		.org	$C0FC
		.word	$00
		.byte 	$7F
		.byte	entry_point & $ff





















