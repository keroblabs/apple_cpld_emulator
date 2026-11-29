;****************************************
; SPI flash HDD Slot Rom
;****************************************

#define 		SYS_ADDR_PORT		$C049
#define 		SYS_DATA_PORT		$C04A
#define 		STACK_BASE			$0100
#define 		RTS_ROM_ADDR		$FF58
#define			IOSTB_DISABLE		$CFFF
#define			BOOT_ADDRESS		$0801

#define         HDD_BLOCK_OFFSET	$14
#define			VOLUME_SIZE_OFFSET  $0429

#define         SPI_FLASH_CS		$01

#define 		SPI_FLASH_READ		$03
#define 		SPI_FLASH_WRITE		$02
#define 		SPI_FLASH_WR_DIS    $04
#define 		SPI_FLASH_STATUS    $05
#define 		SPI_FLASH_WR_EN     $06
#define 		SPI_FLASH_ERASE4K	$20

#define         EXEC_READ_BITMASK   $EF
#define         EXC_WRITE_BITMASK   $E5
#define         EXC_STATUS_BITMASK  $26
#define         EXEC_ERASE_BITMASK  $01
#define 		EXC_WRCTRL_BITMASK  $00

#define         MLI_GET_STATUS      $00
#define         MLI_READ_BLOCK		$01
#define			MLI_WRITE_BLOCK		$02
#define  		MLI_BOOT			$0F

#define         SPI_CTRL_DATA		$00
#define         SPI_CTRL_CS			$02

#define 		EXECUTOR_SRAM_DATA  $04
#define 		EXECUTOR_SRAM_ADDR  $05
#define         EXECUTOR_READ		$06
#define         EXECUTOR_READ_SRAM	$07
#define         EXECUTOR_WRITE		$08
#define         EXECUTOR_WRITE_SRAM	$09
#define         EXECUTOR_ERASE		$08
#define         EXECUTOR_STATUS		$0A
#define         EXECUTOR_WREN		$0A
#define         EXECUTOR_WRDIS 		$0A

#define  		FLASH_UNIT_SIZE		$7C00

;-------------------------------------------
		.org $C000
;-------------------------------------------
		
		; disc id
		LDX   #$20
		LDY   #$00
		LDX   #$03
		STX   $3C
		
;-------------------------------------------
; Detect slot - not needed
;-------------------------------------------
		JSR   RTS_ROM_ADDR
		TSX   
		LDA   STACK_BASE,X
		ASL   
		ASL   
		ASL   
		ASL   
		TAX   
		
;-------------------------------------------
; Boot code
;-------------------------------------------
		STA   IOSTB_DISABLE				; clear IOSTB
		JSR   setup_boot_param

;-------------------------------------------
; Entry point
;-------------------------------------------
entry_point:
		JSR   sysctrl_mutex_lock

		LDA   $3E
		PHA
		LDA   $3F
		PHA

		STA   IOSTB_DISABLE				; clear IOSTB
		JSR   setup_block_addr

		LDA   $43						; only unit 0 is supported
		AND   #$80
		CMP   #$80
		BEQ   _exit_io_error

		LDA   $42						; select command

		CMP   #MLI_GET_STATUS
		BEQ   get_status

		CMP   #MLI_READ_BLOCK
		BEQ   read_block
		
		CMP   #MLI_WRITE_BLOCK
		BEQ   _exit_io_error
		
		CMP   #MLI_BOOT
		BEQ   read_block

		CMP   #$03
		BEQ   _exit_ok

;-------------------------------------------
; Exit with I/O error
;-------------------------------------------
_exit_io_error:		
		LDX   #$27
		BRA   _exit_common

;-------------------------------------------
; Exit with success
;-------------------------------------------
_exit_ok:
		LDX   #$00
		CLC

_exit_common:
		JSR   sysctrl_mutex_free

		PLA
		STA   $3F
		PLA
		STA   $3E

		TXA
		BEQ   _exit_good
		SEC   
_exit_good:
		RTS   

;-------------------------------------------
; Get unit size
;-------------------------------------------
get_status:
		STA   IOSTB_DISABLE				; clear IOSTB
		JSR   get_unit_size
		BRA   _exit_ok

;-------------------------------------------
; Read 512 bytes block from SPI. Boot if
; it's boot mode
;-------------------------------------------
read_block:
		STA   IOSTB_DISABLE				; clear IOSTB
		JSR   read_block_exp

		LDA   $42						; select command - 
										; boot jumps to $0801
		CMP   #MLI_BOOT
		BNE   _exit_ok

boot_code:
		PLA
		STA   $3F
		PLA
		STA   $3E

		JSR   sysctrl_mutex_free
		JMP   BOOT_ADDRESS

;-------------------------------------------
; 1) load the 4K sector to SRAM
; 2) erase the 4K sector
; 3) setup write executor, this will set
;    SRAM pointers. After that, 3E/3F are
;    no longer needed
; 4) load the block in the SRAM
; 5) write the 4K block to flash
;-------------------------------------------
write_block:
		STA   IOSTB_DISABLE				; clear IOSTB
		JSR   flash_write_enable 		; enable write
		JSR   read_4k_sector			; load block to sram
		JSR   erase_4k 					; erase block
		JSR   setup_write 				; setup executor

		LDA   $44						; get buffer address
		STA   $3E
		LDA   $45
		STA   $3F

		JSR   write_256_to_sram 		; load block to SRAM
		INC   $3F
		JSR   write_256_to_sram

		JSR   write_4k_sector
		JSR   flash_write_disabled 		; disable write
		BRA   _exit_ok

;-------------------------------------------
;-------------------------------------------

read_4k_sector_ex:
		STA   IOSTB_DISABLE				; clear IOSTB
		JMP   read_4k_sector

write_4k_sector_ex:
		STA   IOSTB_DISABLE				; clear IOSTB
		JSR   setup_write
		JSR   write_4k_sector
		RTS

load_from_sram:
		STA   IOSTB_DISABLE				; clear IOSTB
		JSR   setup_sram_port_xfer

		LDA   #$00
		STA   $3E

load_from_sram_loop_01:
		JSR   read_256_from_sram_port
		DEX
		BNE   load_from_sram_loop_01

		PLA
		STA   $3E
		RTS

store_to_sram:
		STA   IOSTB_DISABLE				; clear IOSTB
		JSR   setup_sram_port_xfer

		LDA   #$00
		STA   $3E

store_to_sram_loop_01:
		JSR   write_256_to_sram_port
		DEX
		BNE   store_to_sram_loop_01

		PLA
		STA   $3E
		RTS

flash_operation_ex:
		STA   IOSTB_DISABLE				; clear IOSTB
		JMP   flash_operation

undef:		
		RTS

;-------------------------------------------
; Reserved to Special Applications
; flash access:
; $3E = SPI address bit  8-15
; $3F = SPI address bit 23-16
; SRAM access:
; $3E = SRAM address bit 8-11
;       number of 256 pages (max 16)
; $3F = System RAM address bit  8-15
; flash operation, command in $3E
; #$00 = set write disabled
; #$01 = set write enabled
; #$02 = get status code
;-------------------------------------------		
		.org	$C0F0

		.byt	erase_4k   			& $ff;		$cxF0
		.byt	read_4k_sector_ex 	& $ff;		$cxF1
		.byt	write_4k_sector_ex 	& $ff;		$cxF2
		.byt	load_from_sram		& $ff;		$cxF3
		.byt	store_to_sram  		& $ff;		$cxF4
		.byt	flash_operation_ex	& $ff;		$cxF5
		.byt	undef  				& $ff;		$cxF6
		.byt	undef  				& $ff;		$cxF7

;-------------------------------------------
; Reserved to ProDOS
;-------------------------------------------		
		.org	$C0FB
		.byte   $A1
		.word	$00
		.byte 	$7F
		.byte	entry_point & $ff

;-------------------------------------------		
;
;-------------------------------------------		

		.org	$C800

;-------------------------------------------		
; System controller mutex
;-------------------------------------------		

sysctrl_mutex_lock:
		LDA   $C049
		CMP	  #$FF
		BNE	  sysctrl_mutex_lock		
		LDA   #$00
		STA   $C049
		RTS

sysctrl_mutex_free:
		LDA   #$FF
		STA   $C049
		RTS

;-------------------------------------------		
; Xfer data from flash to SRAM
;-------------------------------------------		

read_4k_sector:
		LDA   #EXECUTOR_READ			; select executer
		STA   SYS_ADDR_PORT

		LDA   #SPI_FLASH_CS				; select device
		STA   SYS_DATA_PORT

		LDA   #EXEC_READ_BITMASK		; set the read bitmask
		STA   SYS_DATA_PORT

		LDA   #SPI_FLASH_READ			; SPI read command
		STA   SYS_DATA_PORT		

		LDA   $3F						; send 3 bytes SPI address
		STA   SYS_DATA_PORT
		LDA   $3E
		STA   SYS_DATA_PORT
		LDA   #$00
		STA   SYS_DATA_PORT

loop_read_4k:
		LDA   SYS_DATA_PORT
		BPL   loop_read_4k

		RTS

;-------------------------------------------		
; Copy 256 bytes from SRAM - internal
;-------------------------------------------		

read_256_from_sram_internal:
		STA   SYS_ADDR_PORT

		LDY   #$00 						; reset 256 counter

read_loop_01:							; loop first 256
		LDA   SYS_DATA_PORT
		STA   ($3E),Y

		INY
		BNE   read_loop_01

		RTS

;-------------------------------------------		
; Copy 256 bytes from SRAM 
;-------------------------------------------		

read_256_from_sram:
		LDA   #EXECUTOR_READ_SRAM		; select port memory
		JMP   read_256_from_sram_internal

;-------------------------------------------		
; Copy 256 bytes from SRAM port
;-------------------------------------------		

read_256_from_sram_port:
		LDA   #EXECUTOR_SRAM_DATA		; select port memory
		JMP   read_256_from_sram_internal

;-------------------------------------------		
; Get flash status
;-------------------------------------------		

get_flash_status:
		LDA   #EXECUTOR_STATUS			; select executer
		STA   SYS_ADDR_PORT

		LDA   #SPI_FLASH_CS				; select device
		STA   SYS_DATA_PORT

		LDA   #EXC_STATUS_BITMASK		; set the status bitmask
		STA   SYS_DATA_PORT

		LDA   #SPI_FLASH_STATUS			; SPI status command
		STA   SYS_DATA_PORT		

		LDA   #$00						; send zero address
		STA   SYS_DATA_PORT
		STA   SYS_DATA_PORT
		STA   SYS_DATA_PORT

get_flash_status_loop_01:
		LDA   SYS_DATA_PORT
		BPL   get_flash_status_loop_01

		LDA   #$0D						; select 4K executer
		STA   SYS_ADDR_PORT

		LDA   SYS_DATA_PORT

		RTS

;-------------------------------------------		
; Set Write enabled
;-------------------------------------------		

flash_write_enable:
		LDA   #EXECUTOR_WREN			; select executer
		STA   SYS_ADDR_PORT

		LDA   #SPI_FLASH_CS				; select device
		STA   SYS_DATA_PORT

		LDA   #EXC_WRCTRL_BITMASK		; set the write en/dis bitmask
		STA   SYS_DATA_PORT

		LDA   #SPI_FLASH_WR_EN			; SPI command
		STA   SYS_DATA_PORT		

		LDA   #$00						; send zero address
		STA   SYS_DATA_PORT
		STA   SYS_DATA_PORT
		STA   SYS_DATA_PORT

flash_write_enable_loop_01:
		LDA   SYS_DATA_PORT
		BPL   flash_write_enable_loop_01

		RTS

;-------------------------------------------		
; Set Write disabled
;-------------------------------------------		

flash_write_disabled:
		LDA   #EXECUTOR_WRDIS			; select executer
		STA   SYS_ADDR_PORT

		LDA   #SPI_FLASH_CS				; select device
		STA   SYS_DATA_PORT

		LDA   #EXC_WRCTRL_BITMASK		; set the write en/dis bitmask
		STA   SYS_DATA_PORT

		LDA   #SPI_FLASH_WR_DIS			; SPI command
		STA   SYS_DATA_PORT		

		LDA   #$00						; send zero address
		STA   SYS_DATA_PORT
		STA   SYS_DATA_PORT
		STA   SYS_DATA_PORT

flash_write_disabled_loop_01:
		LDA   SYS_DATA_PORT
		BPL   flash_write_disabled_loop_01

		RTS

;-------------------------------------------		
; 
;-------------------------------------------		

write_256_to_sram_internal:
		STA   SYS_ADDR_PORT

		LDY   #$00 						; reset 256 counter

write_loop_01:							; loop first 256
		LDA   ($3E),Y
		STA   SYS_DATA_PORT

		INY
		BNE   write_loop_01

		RTS

write_256_to_sram:
		LDA   #EXECUTOR_WRITE_SRAM		; select sram port
		JMP   write_256_to_sram_internal

write_256_to_sram_port:
		LDA   #$04						; select sram port
		JMP   write_256_to_sram_internal

;-------------------------------------------		
;
;-------------------------------------------		

setup_write:
		LDA   #EXECUTOR_WRITE			; select executer
		STA   SYS_ADDR_PORT

		LDA   #SPI_FLASH_CS				; select device
		STA   SYS_DATA_PORT

		LDA   #EXC_WRITE_BITMASK		; set the write bitmask
		STA   SYS_DATA_PORT

		LDA   #SPI_FLASH_WRITE			; SPI write command
		STA   SYS_DATA_PORT		

		LDA   $3F						; send 3 bytes SPI address
		STA   SYS_DATA_PORT
		LDA   $3E
		STA   SYS_DATA_PORT
		LDA   #$00
		STA   SYS_DATA_PORT

		RTS

;-------------------------------------------		
;
;-------------------------------------------		

erase_4k:
		LDA   #EXECUTOR_ERASE			; select SPI CS address
		STA   SYS_ADDR_PORT

		LDA   #SPI_FLASH_CS				; select device
		STA   SYS_DATA_PORT

		LDA   #EXEC_ERASE_BITMASK		; set the erase bitmask
		STA   SYS_DATA_PORT

		LDA   #SPI_FLASH_ERASE4K		; SPI command
		STA   SYS_DATA_PORT		

		LDA   $3F						; send 3 bytes SPI address
		STA   SYS_DATA_PORT
		LDA   $3E
		STA   SYS_DATA_PORT
		LDA   #$00
		STA   SYS_DATA_PORT

erase_4k_loop_01:
		LDA   SYS_DATA_PORT
		BPL   erase_4k_loop_01

erase_4k_loop_02:

		JSR   get_flash_status
		AND   #$01
		BNE   erase_4k_loop_02

		RTS

;-------------------------------------------		
; Load Block and Write 4K
;-------------------------------------------		

progress_write_256:
		LDA   #EXECUTOR_WRITE
		STA   SYS_ADDR_PORT

progress_write_256_loop_01:
		LDA   SYS_DATA_PORT
		BPL   progress_write_256_loop_01

		RTS

write_4k_sector:
		LDY   #$00

progress_write_loop_01:
		JSR   progress_write_256

progress_write_loop_02:
		JSR   get_flash_status
		AND   #$01
		BNE   progress_write_loop_02

		INY
		CPY   #$10
		BNE   progress_write_loop_01

		RTS

;-------------------------------------------		
;
;-------------------------------------------		
setup_sram_port_xfer:
		LDA   #EXECUTOR_SRAM_ADDR		; point the SRAM
		STA   SYS_ADDR_PORT

		LDA   $3E
		PHA
		AND   #$0F
		STA   SYS_DATA_PORT

		LDA   $3E 						; get the xfer size
		LSR
		LSR
		LSR
		LSR
		AND   #$0F
		TAX
		INX 							; return in X

		RTS

;-------------------------------------------		
;
;-------------------------------------------		

flash_operation:
		LDA   $3E
		CMP   #$00
		BEQ   flash_operation_write_dis
		CMP   #$01
		BEQ   flash_operation_write_enable
		CMP   #$02
		BEQ   flash_operation_get_status

flash_operation_done:
		LDA   #$00
		RTS

flash_operation_write_dis:
		JSR   flash_write_disabled 		; disable write
		BRA   flash_operation_done

flash_operation_write_enable:
		JSR   flash_write_enable 		; enable write
		BRA   flash_operation_done

flash_operation_get_status:
		JSR   get_flash_status 			; status in A
		RTS

;-------------------------------------------		
;
;-------------------------------------------		
setup_boot_param:
		LDA   #MLI_BOOT
		STA   $42

		LDA   #$00
		STA   $43
		STA   $46
		STA   $47

		STA   $44

		LDA   #$08
		STA   $45
		RTS

;-------------------------------------------		
;
;-------------------------------------------		

setup_block_addr:
		LDA   $46						; get block number
		STA   $3E
		LDA   $47
		STA   $3F

		LDA   #HDD_BLOCK_OFFSET >> 1	; skip ROM space
		CLC 							; 0x04 will produce offset
		ADC   $3F 						; of 0x080000. Max flash
		STA   $3F 						; size is 16Mbytes. Max
										; HDD size is 15.5Mbytes
		CLC
		ROL   $3E
		ROL   $3F

		RTS

;-------------------------------------------		
; 
;-------------------------------------------		
select_spi_flash:
		PHA
		LDA     #SPI_CTRL_CS				; select SPI CS address
		STA     SYS_ADDR_PORT

		PLA									; select device
		STA     SYS_DATA_PORT

		LDA     #SPI_CTRL_DATA				; select data port
		STA     SYS_ADDR_PORT
		
		RTS

;-------------------------------------------		
;
;-------------------------------------------		
get_unit_size:
		LDA   #SPI_FLASH_READ			; enable flash
		JSR   select_spi_flash

		LDA   #SPI_FLASH_READ			; SPI read command
		STA   SYS_DATA_PORT		

		LDA   #HDD_BLOCK_OFFSET			; send 3 bytes SPI address
		STA   SYS_DATA_PORT
		LDA   #VOLUME_SIZE_OFFSET >> 8
		STA   SYS_DATA_PORT
		LDA   #VOLUME_SIZE_OFFSET & $ff
		STA   SYS_DATA_PORT

		LDA   #$00 						; read total of blocks
		STA   SYS_DATA_PORT 			; lower byte
		LDA   SYS_DATA_PORT
		TAX

		LDA   #$00 						; read total of blocks
		STA   SYS_DATA_PORT 			; higher byte
		LDA   SYS_DATA_PORT
		TAY

		LDA   #$00						; deselect flash
		JSR   select_spi_flash

		RTS

;-------------------------------------------		
;
;-------------------------------------------		
read_block_exp:
		JSR   read_4k_sector

		LDA   $44						; get buffer address
		STA   $3E
		LDA   $45
		STA   $3F

		JSR   read_256_from_sram
		INC   $3F
		JSR   read_256_from_sram

		RTS

;-------------------------------------------
; Memory limit
;-------------------------------------------		
		.org	$CEFF
		.byte 	$7F













