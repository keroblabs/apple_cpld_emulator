;****************************************
; FPGA Boot ROM
;****************************************

#define 		SYS_ADDR_PORT		$C049
#define 		SYS_DATA_PORT		$C04A

#define         SPI_FLASH_CS		$01

#define 		SPI_FLASH_READ		$03
#define 		SPI_FLASH_WRITE		$02
#define 		SPI_FLASH_WR_DIS    $04
#define 		SPI_FLASH_STATUS    $05
#define 		SPI_FLASH_WR_EN     $06
#define 		SPI_FLASH_ERASE4K	$20

#define         SPI_CTRL_DATA		$00
#define         SPI_CTRL_CS			$02

#define 		EXECUTOR_SRAM_DATA  $04
#define 		EXECUTOR_SRAM_ADDR  $05
#define         EXECUTOR_READ		$0C
#define         EXECUTOR_READ_SRAM	$0D
#define         EXECUTOR_WRITE		$08
#define         EXECUTOR_WRITE_SRAM	$09
#define         EXECUTOR_ERASE		$08
#define         EXECUTOR_STATUS		$0A
#define         EXECUTOR_WREN		$0A
#define         EXECUTOR_WRDIS 		$0A

#define         PAGE0_PARAM			$3A
#define			PAGE0_ADDR			$3D

#define         MEM_2ND_BOOT		$EC0000

#define         MEM_LOW_PAGE		$0800
#define         CALL_READ_PTR		$0810

;-------------------------------------------
		.org  $FF00
		JMP   boot_entry_point
;-------------------------------------------
copy_block_01:
		.byte $00, $60, $00 				; memory address destination
		.byte $00, $00, $00 				; SPI address source
		.byte $00, $10 						; size of copy

;-------------------------------------------		
; Load Address to PG0
;-------------------------------------------		
load_addr_pg0:
		LDY   #$00
		STA   PAGE0_PARAM,y
		TXA		
		INY
		STA   PAGE0_PARAM,y

		LDY   #$00

		LDA   (PAGE0_PARAM),y		
		STA   PAGE0_ADDR
		INY
		LDA   (PAGE0_PARAM),y		
		STA   PAGE0_ADDR+1
		INY
		LDA   (PAGE0_PARAM),y		
		STA   PAGE0_ADDR+2
		RTS

;-------------------------------------------		
; Load SPI block
;-------------------------------------------		
load_spi_block:
		SEP   #$30 							; 8bits mode

		JSR   load_addr_pg0

		LDA   #SPI_CTRL_CS			    ; select device
		STA   SYS_ADDR_PORT
		LDA   #SPI_FLASH_CS
		STA   SYS_DATA_PORT

		LDA   #SPI_CTRL_DATA		    ; select SPI port
		STA   SYS_ADDR_PORT

		LDA   #SPI_FLASH_READ			; SPI read command
		STA   SYS_DATA_PORT		

		LDY   #$05
		LDA   (PAGE0_PARAM),y		
		STA   SYS_DATA_PORT
		DEY
		LDA   (PAGE0_PARAM),y		
		STA   SYS_DATA_PORT
		DEY
		LDA   (PAGE0_PARAM),y		
		STA   SYS_DATA_PORT

load_memory_block
		LDY   #$06
		REP   #$30 						; A/X in 16-bits mode
		.xl
		LDA   (PAGE0_PARAM),y		
		TAX
		LDY   #$0000
		SEP   #$20 						; X in 16-bits mode

load_spi_block_loop_01:
		JSR   CALL_READ_PTR
		BCS   load_spi_block_loop_timeout

		STA   [PAGE0_ADDR],Y

		INY
		DEX
		BNE   load_spi_block_loop_01

load_spi_block_loop_timeout:

		LDA   #SPI_CTRL_CS			    ; deselect device
		STA   SYS_ADDR_PORT
		LDA   #$00
		STA   SYS_DATA_PORT

		SEP   #$30 						; Y in 8-bits mode
		RTS

;-------------------------------------------		
; read data from spi
;-------------------------------------------		

read_data_from_spi:
		LDA   #$00
		STA   SYS_DATA_PORT

		LDA   SYS_DATA_PORT
		CLC
		RTS

;-------------------------------------------		
; serial TX
;-------------------------------------------		

serial_tx_data:
		STA     $C0AB

serial_tx_data_wait:
        LDA     $C0AC
        BMI     serial_tx_data_wait
        RTS

;-------------------------------------------		
; wait for serial RX
;-------------------------------------------		

wait_read_serial:
		.xs
        LDX     #$30

wait_read_serial_loop:
        LDA     $C0AC
        ASL
        BMI     wait_read_serial_rx
       	DEX
       	BNE     wait_read_serial_loop
       	BRA     wait_read_serial_timeout

wait_read_serial_timeout:
		SEC
		RET

wait_read_serial_rx:
		CLC
		LDA    $C0AB
		RTS

;-------------------------------------------		
; setup reading call pointer 
;-------------------------------------------		

set_call_pointer:

		STA   CALL_READ_PTR + 1
		STX   CALL_READ_PTR + 2

		LDA   #$4C
		STA   CALL_READ_PTR

		RTS

;-------------------------------------------		
; store received data to ram 
;-------------------------------------------		

dfu_store_to_ram:
		SEP   #$30 							; 8bits mode

		.xs
		LDX   #((wait_read_serial >> 8) & $ff)
		LDA   #(wait_read_serial & $ff)
		JSR   set_call_pointer

		.xs
		LDX   #$00

dfu_store_to_ram_loop_rx:
		JSR   wait_read_serial
		BCS   dfu_store_to_ram_timeout
		STA   MEM_LOW_PAGE,X
		INX
		CPX   #$08
		BNE   dfu_store_to_ram_loop_rx

		.xs
		LDX   #((MEM_LOW_PAGE >> 8) & $ff)
		LDA   #(MEM_LOW_PAGE & $ff)
		JSR   load_addr_pg0
		JSR   load_memory_block
		JMP   [MEM_LOW_PAGE]

dfu_store_to_ram_timeout:
		RTS
	
;-------------------------------------------		
; Boot loader main function 
;-------------------------------------------		

boot_entry_point:
		CLC 								; native mode
		XCE

		.xs
		LDX   #$FF    
		TXS  

		LDA   #$6F
		JSR   serial_tx_data

        JSR   wait_read_serial
        BCS	  read_from_flash
		CMP   #$32
		BEQ   dfu_store_to_ram

read_from_flash:
		.xs
		LDX   #((read_data_from_spi >> 8) & $ff)
		LDA   #(read_data_from_spi & $ff)
		JSR   set_call_pointer

		.xs
		LDX   #((copy_block_01 >> 8) & $ff)
		LDA   #(copy_block_01 & $ff)
		JSR   load_spi_block

		JMP   [copy_block_01]



;-------------------------------------------
		.org $FFFA
;-------------------------------------------

		.word  boot_entry_point
		.word  boot_entry_point
		.word  boot_entry_point
